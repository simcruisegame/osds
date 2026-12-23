// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsTrees.h"
#include "World/OsdsHitch.h"
#include "World/OsdsWind.h"
#include "Rendering/OsdsShaderSafety.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsEnvironmentSubsystem.h"
#include "Environment/OsdsGraphics.h"
#include "HAL/IConsoleManager.h"

#include "Async/Async.h"
#include "Atlas/OsdsAtlasClient.h"
#include "Components/CapsuleComponent.h"
#include "Engine/CollisionProfile.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/PlayerController.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionLocalPosition.h"
#include "Materials/MaterialExpressionTransform.h"
#include "Materials/MaterialExpressionCameraPositionWS.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#include "Materials/MaterialExpressionShadowReplace.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionTime.h"
#include "Materials/MaterialExpressionTransformPosition.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionVertexInterpolator.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/App.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Presentation/OsdsGltfModel.h"
#include "Knowledge/OsdsClimate.h"
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsCellContext.h"
#include "World/OsdsGeo.h"
#include "World/OsdsLots.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTileDetail.h"
#include "World/OsdsWorldResources.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldTile.h"
#include <atomic>

DEFINE_LOG_CATEGORY_STATIC(LogOsdsTrees, Log, All);

namespace
{
	/**
	 * Where a tree changes detail level (cm from the camera), and the cross-fade band either side.
	 * Outside the bands one level draws; inside, the two levels dither into each other. The
	 * distance is the tree's (its bounds centre, the point the GPU's per-instance draw distances
	 * test), the same for both levels, so a ring ends exactly where its fade does.
	 */
	constexpr float LodSwitchCm[2] = { 3300.f, 9200.f };
	constexpr float LodBandCm[2] = { 200.f, 400.f };

	TAutoConsoleVariable<float> CVarTreeDetail(TEXT("osds.Trees.Detail"), 0.5f, // 1 cost 2.4 ms p95 on the Dragon at High and looked the same
		TEXT("Scales the distances (33 m, 92 m) at which tree crowns change to fewer leaf cards; below 1 draws fewer triangles. 0.3 to 1.5, read when the trees load."));

	TAutoConsoleVariable<int32> CVarTreeSteps(TEXT("osds.Start.TreeSteps"), 1,
		TEXT("1: a place's near tree models load off the game thread and are built one a frame, and the start waits for them; 0: all in one frame, as in 4.3. Read at the start of a place."));
	TAutoConsoleVariable<int32> CVarTreeModels(TEXT("osds.Trees.Models"), 2,
		TEXT("CARLA tree models as the near trees: 0 none (our own trees only), 1 in place of the nearest level (about 16 m), 2 (default) of the two nearest (about 46 m). Read when the trees load."));

	TAutoConsoleVariable<int32> CVarOne(TEXT("osds.Trees.One"), 1,
		TEXT("1: a tree is one shape, our far crown, at every distance: it never changes on the way to it. 2: the same with the leaves as large and the trunk as thin as our far trees always had, about half the triangles (to compare the cost). 0: a near model or nearer levels take over close by (osds.Trees.Models, Detail, WholeFade, StickyM and StickyOutM only matter then). Read when the trees load."));

	TAutoConsoleVariable<int32> CVarFarShadows(TEXT("osds.Trees.FarShadows"), 1,
		TEXT("1 (default): trees past 92 m cast shadows on the Ultra preset; 0: never (read when the trees load)."));

	/** How often the trees look round (s). */
	constexpr float TreeTickS = 0.5f;
	TAutoConsoleVariable<int32> CVarWholeFade(TEXT("osds.Trees.WholeFade"), 1,
		TEXT("1: when a tree changes to its nearer or farther level, one of the two is always drawn whole; 0: they share the pixels, and the tree is half see-through on the way. Read when the trees load."));

	TAutoConsoleVariable<int32> CVarSticky(TEXT("osds.Trees.Sticky"), 1,
		TEXT("1: trees stay: both levels keep the same distances at every view distance setting, a tree changes farther out going away than coming near, and new neighbours do not rebuild trees that stay the same; 0: as before. Read when the trees load."));
	TAutoConsoleVariable<float> CVarStickyM(TEXT("osds.Trees.StickyM"), 6.f,
		TEXT("How far the eye moves (m) before any tree may change back: 0 none. 0 to 20, read when the trees load (osds.Trees.Sticky)."));
	TAutoConsoleVariable<float> CVarStickyOutM(TEXT("osds.Trees.StickyOutM"), 5.f,
		TEXT("How much farther out (m) trees change with osds.Trees.Sticky. 5: coming near, they take their near shape where they did before; more: farther off, and dearer; 0 is the cheapest. 0 to 20, read when the trees load."));

	/** r.ViewDistanceScale as the engine takes it: every instance draw distance is multiplied by it (Ultra 0.85, High 0.8, Medium 0.6, Low 0.4). */
	float ViewScaleNow()
	{
		static const IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ViewDistanceScale"));
		return Var ? Var->GetFloat() : 1.f;
	}
}

namespace
{
	// The detail levels cross-fade over a band of distance instead of switching: a level fades
	// out (pixel shown while n < w) as the next fades in (shown while 1 - n < w) with the same
	// screen noise n. With osds.Trees.WholeFade the next level is whole before the old one starts to go
	// (AOsdsTrees::LevelFade sets the two bands); at 0 every pixel shows exactly one level. Depth is the tree's distance (one
	// value for the whole tree and both levels), not the pixel's, and measured from the kept eye
	// (AOsdsTrees::FollowEye). Shadows keep the whole mask
	// (the rings' own draw distances switch them).
	const TCHAR* FadeCode = TEXT(R"HLSL(
float fin = FadeIn > 0.0 ? saturate((Depth - (FadeIn - BandIn)) / max(2.0 * BandIn, 1.0)) : 1.0;
float fout = saturate(((FadeOut + BandOut) - Depth) / max(2.0 * BandOut, 1.0));
float2 sp = Parameters.SvPosition.xy + float2(View.StateFrameIndexMod8 * 7.0, View.StateFrameIndexMod8 * 3.0);
float n = frac(52.9829189 * frac(dot(sp, float2(0.06711056, 0.00583715)))); // interleaved gradient noise
float keep = ((1.0 - n) < fin ? 1.0 : 0.0) * (n < fout ? 1.0 : 0.0);
)HLSL");

	// The leaf cards' albedo is the cluster photograph's alpha-weighted mean (computed 2026-12-01:
	// broadleaf 0.064, 0.087, 0.020; pine 0.038, 0.066, 0.024) times this tint: linear luminance
	// 0.092 broadleaf and 0.068 pine, was 0.051 and 0.038 with the earlier (0.62, 0.68, 0.55),
	// which drew shaded foliage near black. A single leaf's visible reflectance is about 0.05 at
	// 450 and 670 nm and 0.12 at 550 nm (estimate after PROSPECT / USGS leaf spectra); blue is
	// raised most because the photographed cluster has almost none.
	// data/knowledge/materials.json surface:leaf_broadleaf is (0.07, 0.12, 0.03), which this agrees with;
	// #178 should read it from there.
	const FLinearColor LeafTint(1.1f, 1.2f, 1.3f); // blue 1.7 drew the sunlit crowns grey-green (4.1)
	// Big sagebrush and rabbitbrush are grey-green and lighter (estimate: about 0.12).
	const FLinearColor SageTint(1.5f, 1.5f, 3.4f);

	// Crown: the tree's own colour, a multiplier on the species' tint (per-instance data 0-2, set
	// from the aerial photograph at the crown and a per-tree jitter; 1 where an instance has none).
	// Leaves deep inside the crown see less sky: up to 40 % darker at the crown's middle, from the
	// leaf's place in the crown's box (CrownCentre, CrownRadii: the level's leaf bounds, mesh space).
	const TCHAR* LeafCode = TEXT(R"HLSL(
float4 t = Texture2DSample(Foliage, FoliageSampler, UV);
RawMask = t.a;
// A card seen nearly edge-on draws its leaves as long smooth strokes: it is faded out instead (its own face, not
// the clump's normal, which the pixel's place gives).
float3 face = normalize(cross(ddx(Parameters.WorldPosition_CamRelative), ddy(Parameters.WorldPosition_CamRelative)));
Mask = t.a * keep * smoothstep(0.1, 0.45, abs(dot(face, Parameters.CameraVector)));
float3 q = (LP - CrownCentre.xyz) / max(CrownRadii.xyz, 1.0);
float shell = saturate(length(q));
float3 c = t.rgb * Tint.rgb * Crown * lerp(1.0 - Inner, 1.0, shell * shell);
// A whole crown is greyer than the one leaf its colour was measured on: the cuticles mirror the pale sky, and twigs,
// dust and old leaves mix in. A sixth less colour (estimate, by eye; a crown measured 0.65 saturated on the screen).
c = lerp(dot(c, float3(0.2126, 0.7152, 0.0722)).xxx, c, 0.83);
Sss = c * (Through.w > 0.5 ? Through.rgb * Lit : float3(0.56, 0.62, 0.32)); // light through a leaf (OsdsWind::LeafThrough); 0: as before, an estimate
// Under its own crown a leaf still sees a good part of the sky through the gaps; the screen-space light pass
// takes the crown for a solid and left it black (Tail of the Dragon, 2026-12-15). A share of the sky light
// itself, so it is blue by day, warm at dusk and dark at night.
SkyFill = c * MaterialExpressionSkyLightEnvMapSample(float3(0.0, 0.0, 1.0), 1.0) * SkyShare * lerp(0.55, 1.0, shell);
Roughness = 0.8;
// A two-sided surface turns its normal to face the eye; a leaf card's normals are its clump's (lit as a rounded mass),
// so they are turned back: without this every card seen from behind was lit from inside the crown.
Nrm = float3(0.0, 0.0, Parameters.TwoSidedSign);
return c;
)HLSL");

	// Rel: the pixel's place from the tree's foot (world cm; the foot stands 10 cm into the ground).
	// The bark is darker at the ground: soil splash and damp, 35 % at the foot, gone 30 cm up.
	const TCHAR* BarkCode = TEXT(R"HLSL(
Mask = keep;
// The wood models carry no texture coordinates (every vertex of wood-*-0.glb and crown-*-1.glb is at 0, 0), so
// the whole trunk drew one texel of the bark: a smooth flat olive-grey tube that read as a metal column beside
// the road (Tail of the Dragon playtest, 2026-12-13). The bark wraps the tree by the pixel's own place: once
// round its axis and once every 2 m up (512 px over 2 m, so its moss and lichen patches still show at 15-30 m).
// Explicit gradients: atan2 jumps at the back of the trunk and would draw a line of the smallest mip there.
float2 buv = float2(atan2(Rel.y, Rel.x) / 6.2832, Rel.z / 200.0);
float2 bdx = float2(length(ddx(Rel.xy)) / 100.0, ddx(Rel.z) / 200.0);
float2 bdy = float2(length(ddy(Rel.xy)) / 100.0, ddy(Rel.z) / 200.0);
float3 b = Texture2DSampleGrad(Bark, BarkSampler, buv, bdx, bdy).rgb;
b *= lerp(1.0 - Foot, 1.0, saturate((Rel.z - 10.0) / 30.0));
// Under a crown a trunk still sees sky from the side and the lit ground; the screen-space light pass left shaded
// trunks black (4.0). The same share of the sky light itself as the leaves take, so it follows the time of day.
SkyFill = b * MaterialExpressionSkyLightEnvMapSample(float3(0.0, 0.0, 1.0), 1.0) * SkyShare;
Roughness = 0.95;
return b;
)HLSL");

	// The CARLA tree models' leaves and bark (CC-BY 4.0): textures sampled by the graph (a Nanite pass has no screen
	// derivatives in a custom node), the same fade, crown colour, sky share and wind as our own trees, so a model and
	// the far tree that takes over from it match in colour. T: the leaf picture. The leaf normals lean out from the
	// crown's middle (OutW, world) as our crowns' do, so both are lit as one rounded mass.
	const TCHAR* ModelLeafCode = TEXT(R"HLSL(
RawMask = T.a;
Mask = T.a * keep;
float3 q = (LP - CrownCentre.xyz) / max(CrownRadii.xyz, 1.0);
float shell = saturate(length(q));
// Mean: the leaves' mean colour once tinted. The ash's cut-out has a near-white rim (five times the leaf's
// brightness), which drew every leaf as a wire outline: no texel is over 1.5 times the mean, and the rest keeps
// two thirds of its contrast (estimates, by eye).
const float3 LumaW = float3(0.2126, 0.7152, 0.0722);
float3 leaf = T.rgb * Tint.rgb;
leaf *= min(1.0, 1.5 * dot(Mean.rgb, LumaW) / max(dot(leaf, LumaW), 0.0001));
float3 c = lerp(Mean.rgb, leaf, 0.67) * Crown * lerp(1.0 - Inner, 1.0, shell * shell);
c = lerp(dot(c, LumaW).xxx, c, 0.83);
Sss = c * (Through.w > 0.5 ? Through.rgb * Lit : float3(0.56, 0.62, 0.32));
SkyFill = c * MaterialExpressionSkyLightEnvMapSample(float3(0.0, 0.0, 1.0), 1.0) * SkyShare * lerp(0.55, 1.0, shell);
Roughness = 0.8;
float3 outw = OutW / max(length(OutW), 0.001);
Nrm = normalize(lerp(float3(0.0, 0.0, 1.0), mul(Parameters.TangentToWorld, outw), 0.55)) * Parameters.TwoSidedSign;
return c;
)HLSL");

	const TCHAR* ModelBarkCode = TEXT(R"HLSL(
Mask = keep;
float3 b = T.rgb * Tint.rgb;
b *= lerp(1.0 - Foot, 1.0, saturate((Rel.z - 10.0) / 30.0)); // soil splash at the foot, as BarkCode
SkyFill = b * MaterialExpressionSkyLightEnvMapSample(float3(0.0, 0.0, 1.0), 1.0) * SkyShare;
Roughness = 0.95;
return b;
)HLSL");

#if WITH_EDITOR
	// Material graph building is editor-only; a packaged game loads the saved materials.
	template <typename T>
	T* AddExpression(UMaterial* Material)
	{
		T* Expression = NewObject<T>(Material);
		Material->GetExpressionCollection().AddExpression(Expression);
		return Expression;
	}

	void AddInput(UMaterialExpressionCustom* Custom, const TCHAR* Name, UMaterialExpression* From, int32 Output = 0)
	{
		FCustomInput Input;
		Input.InputName = Name;
		Input.Input.Connect(Output, From);
		Custom->Inputs.Add(Input);
	}

	UMaterialExpression* ScalarParam(UMaterial* Material, const TCHAR* Name, float Default)
	{
		UMaterialExpressionScalarParameter* P = AddExpression<UMaterialExpressionScalarParameter>(Material);
		P->ParameterName = Name;
		P->DefaultValue = Default;
		return P;
	}

	/** One value for ordinary meshes, another in Nanite's passes. The engine's node class is not exported: made by name (as InstanceColour). */
	UMaterialExpression* NaniteOr(UMaterial* Material, UMaterialExpression* Ordinary, UMaterialExpression* Nanite)
	{
		UClass* Class = FindObject<UClass>(nullptr, TEXT("/Script/Engine.MaterialExpressionNaniteReplace"));
		FStructProperty* To[2] = { Class ? FindFProperty<FStructProperty>(Class, TEXT("Default")) : nullptr, Class ? FindFProperty<FStructProperty>(Class, TEXT("Nanite")) : nullptr };
		if (!To[0] || !To[1])
		{
			UE_LOG(LogOsdsTrees, Error, TEXT("No Nanite switch node: the Nanite tree models will not draw"));
			return Ordinary;
		}
		UMaterialExpression* E = NewObject<UMaterialExpression>(Material, Class);
		Material->GetExpressionCollection().AddExpression(E);
		To[0]->ContainerPtrToValuePtr<FExpressionInput>(E)->Connect(0, Ordinary);
		To[1]->ContainerPtrToValuePtr<FExpressionInput>(E)->Connect(0, Nanite);
		return E;
	}

	/** The cross-fade's inputs: the tree's distance (returned) and the level's band (cm; FadeIn 0: no fade in). */
	UMaterialExpression* AddFadeInputs(UMaterial* Material, UMaterialExpressionCustom* Custom, bool bModel)
	{
		// The tree's distance from the camera: its bounds centre (FadeCentre, in the mesh's own
		// space, the same for all three levels of a species) to the camera, radial, as the GPU's
		// per-instance draw distances measure it. Worked out per vertex (the instance's transform
		// is there) and passed on, constant over the tree. bModel: a Nanite mesh gets no value
		// through the interpolator and drew only its shadow, so its passes work it out at the pixel; there the other
		// meshes have no instance transform, so each kind keeps its own way (2026-12-20).
		UMaterialExpressionVectorParameter* Centre = AddExpression<UMaterialExpressionVectorParameter>(Material);
		Centre->ParameterName = TEXT("FadeCentre");
		Centre->DefaultValue = FLinearColor(0.f, 0.f, 0.f, 0.f);
		UMaterialExpressionTransformPosition* ToWorld = AddExpression<UMaterialExpressionTransformPosition>(Material);
		ToWorld->TransformSourceType = TRANSFORMPOSSOURCE_Local;
		ToWorld->TransformType = TRANSFORMPOSSOURCE_World;
		ToWorld->Input.Connect(0, Centre);
		// KeptEye: from the camera to the point the levels are measured from (cm; 0: the camera itself).
		UMaterialExpressionVectorParameter* Kept = AddExpression<UMaterialExpressionVectorParameter>(Material);
		Kept->ParameterName = TEXT("KeptEye");
		Kept->DefaultValue = FLinearColor(0.f, 0.f, 0.f, 0.f);
		UMaterialExpressionCustom* Dist = AddExpression<UMaterialExpressionCustom>(Material);
		Dist->Description = TEXT("Tree distance");
		Dist->Inputs.Reset();
		Dist->OutputType = CMOT_Float1;
		Dist->Code = TEXT("return length(Tree - Eye - Kept);");
		AddInput(Dist, TEXT("Tree"), ToWorld);
		AddInput(Dist, TEXT("Eye"), AddExpression<UMaterialExpressionCameraPositionWS>(Material));
		AddInput(Dist, TEXT("Kept"), Kept);
		Dist->RebuildOutputs();
		UMaterialExpressionVertexInterpolator* PerTree = AddExpression<UMaterialExpressionVertexInterpolator>(Material);
		PerTree->Input.Connect(0, Dist);
		AddInput(Custom, TEXT("Depth"), bModel ? NaniteOr(Material, PerTree, Dist) : PerTree);
		AddInput(Custom, TEXT("FadeIn"), ScalarParam(Material, TEXT("FadeIn"), 0.f));
		AddInput(Custom, TEXT("BandIn"), ScalarParam(Material, TEXT("BandIn"), 0.f));
		AddInput(Custom, TEXT("FadeOut"), ScalarParam(Material, TEXT("FadeOut"), 1.0e9f));
		AddInput(Custom, TEXT("BandOut"), ScalarParam(Material, TEXT("BandOut"), 1.f));
		return Dist;
	}

	/** Main passes take the faded mask, shadow passes the whole one. */
	UMaterialExpression* FadeOrShadow(UMaterial* Material, UMaterialExpression* From, int32 Faded, UMaterialExpression* Whole, int32 WholeOut)
	{
		UMaterialExpressionShadowReplace* S = AddExpression<UMaterialExpressionShadowReplace>(Material);
		S->Default.Connect(Faded, From);
		if (Whole) S->Shadow.Connect(WholeOut, Whole);
		else
		{
			UMaterialExpressionConstant* One = AddExpression<UMaterialExpressionConstant>(Material);
			One->R = 1.f;
			S->Shadow.Connect(0, One);
		}
		return S;
	}

	/**
	 * The instance's own colour (per-instance data 0-2), white without any. The engine's node class
	 * is not exported to other modules, so it is made by name and its settings set by reflection;
	 * without it (an engine that renamed it) the trees keep their species' colour.
	 */
	UMaterialExpression* InstanceColour(UMaterial* Material)
	{
		UClass* Class = FindObject<UClass>(nullptr, TEXT("/Script/Engine.MaterialExpressionPerInstanceCustomData3Vector"));
		if (Class)
		{
			UMaterialExpression* E = NewObject<UMaterialExpression>(Material, Class);
			Material->GetExpressionCollection().AddExpression(E);
			if (FStructProperty* P = FindFProperty<FStructProperty>(Class, TEXT("ConstDefaultValue")))
			{
				*P->ContainerPtrToValuePtr<FLinearColor>(E) = FLinearColor::White;
			}
			if (FUInt32Property* I = FindFProperty<FUInt32Property>(Class, TEXT("DataIndex")))
			{
				I->SetPropertyValue_InContainer(E, 0u);
			}
			return E;
		}
		UE_LOG(LogOsdsTrees, Warning, TEXT("No per-instance colour node: trees keep their species' colour"));
		UMaterialExpressionConstant3Vector* White = AddExpression<UMaterialExpressionConstant3Vector>(Material);
		White->Constant = FLinearColor::White;
		return White;
	}

	/**
	 * The pixel's place from the instance's origin (world-space cm, the tree's foot): its local
	 * position turned and scaled by the instance's transform (a vector, so no large world numbers).
	 */
	UMaterialExpression* FromOrigin(UMaterial* Material)
	{
		UMaterialExpressionTransform* ToWorld = AddExpression<UMaterialExpressionTransform>(Material);
		ToWorld->TransformSourceType = TRANSFORMSOURCE_Local;
		ToWorld->TransformType = TRANSFORM_World;
		ToWorld->Input.Connect(0, AddExpression<UMaterialExpressionLocalPosition>(Material));
		return ToWorld;
	}

	/** A vector of the mesh's own space, turned and scaled as the tree is. */
	UMaterialExpression* AxisInWorld(UMaterial* Material, UMaterialExpression* Axis)
	{
		UMaterialExpressionTransform* ToWorld = AddExpression<UMaterialExpressionTransform>(Material);
		ToWorld->TransformSourceType = TRANSFORMSOURCE_Local;
		ToWorld->TransformType = TRANSFORM_World;
		ToWorld->Input.Connect(0, Axis);
		return ToWorld;
	}

	UMaterialExpression* AxisInWorld(UMaterial* Material, const FLinearColor& Axis)
	{
		UMaterialExpressionConstant3Vector* C = AddExpression<UMaterialExpressionConstant3Vector>(Material);
		C->Constant = Axis;
		return AxisInWorld(Material, C);
	}

	// The wind of OsdsWind (WindNow.w over 0); at 0 the sway as before. Every figure in the old part is a look-development estimate, not a
	// measurement of tree motion: full bend at 8.5 m above the foot, growing with height squared; bend
	// 0.66 cm per (m/s)^2 of wind, at most 55 cm; gusts at 1.55 and 3.3 rad/s, out of step from tree to tree.
	void AddWindOffset(UMaterial* Material, bool bLeaf)
	{
		auto* Wind = AddExpression<UMaterialExpressionVectorParameter>(Material);
		Wind->ParameterName = TEXT("TreeWind");
		Wind->DefaultValue = FLinearColor::Transparent;
		auto* Origin = AddExpression<UMaterialExpressionConstant3Vector>(Material);
		Origin->Constant = FLinearColor::Black;
		auto* OriginWorld = AddExpression<UMaterialExpressionTransformPosition>(Material);
		OriginWorld->TransformSourceType = TRANSFORMPOSSOURCE_Local;
		OriginWorld->TransformType = TRANSFORMPOSSOURCE_World;
		OriginWorld->Input.Connect(0, Origin);
		auto* Offset = AddExpression<UMaterialExpressionCustom>(Material);
		Offset->Description = TEXT("Tree wind");
		Offset->OutputType = CMOT_Float3;
		Offset->Code = OsdsWind::TreeCode() + TEXT(R"HLSL(
float h = saturate(Rel.z / 850.0);
float phase = dot(OriginWS.xy, float2(0.0017, 0.0023));
float gust = 0.64 + 0.26 * sin(T * 1.55 + phase) + 0.10 * sin(T * 3.3 - phase);
float bend = min(Wind.z * Wind.z * 0.66, 55.0) * h * h * gust;
return float3(Wind.xy * bend, 0.0);
)HLSL");
		Offset->Inputs.Reset();
		AddInput(Offset, TEXT("Wind"), Wind);
		AddInput(Offset, TEXT("OriginWS"), OriginWorld);
		AddInput(Offset, TEXT("Rel"), FromOrigin(Material));
		AddInput(Offset, TEXT("T"), AddExpression<UMaterialExpressionTime>(Material));
		auto Vector = [Material](const TCHAR* Name, const FLinearColor& Default)
		{
			auto* P = AddExpression<UMaterialExpressionVectorParameter>(Material);
			P->ParameterName = Name;
			P->DefaultValue = Default;
			return P;
		};
		AddInput(Offset, TEXT("Now"), Vector(TEXT("WindNow"), FLinearColor::Transparent), 5); // rgba
		AddInput(Offset, TEXT("Field"), Vector(TEXT("WindField"), FLinearColor::Transparent), 5);
		AddInput(Offset, TEXT("Frame"), Vector(TEXT("WindFrame"), FLinearColor::Transparent), 5);
		auto* Bend = Vector(TEXT("WindBend"), FLinearColor::Transparent);
		AddInput(Offset, TEXT("Bend"), Bend, 5);
		AddInput(Offset, TEXT("Reach"), Vector(TEXT("WindReach"), FLinearColor(14400.f, 24000.f, 1.f, 0.f)));
		AddInput(Offset, TEXT("Cam"), AddExpression<UMaterialExpressionCameraPositionWS>(Material));
		AddInput(Offset, TEXT("Up"), AxisInWorld(Material, Vector(TEXT("TreeUnit"), FLinearColor(0.f, 0.f, 100.f, 0.f))));
		auto* Leaf = AddExpression<UMaterialExpressionConstant>(Material);
		Leaf->R = bLeaf ? 1.f : 0.f;
		AddInput(Offset, TEXT("Leaf"), Leaf);
		// 1 in the picture; in the shadow pass WindBend.w.
		auto* One = AddExpression<UMaterialExpressionConstant>(Material);
		One->R = 1.f;
		auto* Live = AddExpression<UMaterialExpressionShadowReplace>(Material);
		Live->Default.Connect(0, One);
		Live->Shadow.Connect(4, Bend);
		AddInput(Offset, TEXT("Live"), Live);
		Offset->RebuildOutputs();
		Material->MaxWorldPositionOffsetDisplacement = OsdsWind::MaxOffsetCm;
		Material->GetEditorOnlyData()->WorldPositionOffset.Connect(0, Offset);
	}

	UMaterialExpression* TextureParam(UMaterial* Material, const TCHAR* Name)
	{
		UMaterialExpressionTextureObjectParameter* P = AddExpression<UMaterialExpressionTextureObjectParameter>(Material);
		P->ParameterName = Name;
		P->Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
		P->SamplerType = SAMPLERTYPE_Color;
		return P;
	}

	UMaterialExpression* SampleParam(UMaterial* Material, const TCHAR* Name, bool bNormal)
	{
		UMaterialExpressionTextureSampleParameter2D* P = AddExpression<UMaterialExpressionTextureSampleParameter2D>(Material);
		P->ParameterName = Name;
		P->Texture = LoadObject<UTexture>(nullptr, bNormal ? TEXT("/Engine/EngineMaterials/DefaultNormal.DefaultNormal") : TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
		P->SamplerType = bNormal ? SAMPLERTYPE_Normal : SAMPLERTYPE_Color;
		P->SamplerSource = SSM_Wrap_WorldGroupSettings;
		return P;
	}

	UMaterialExpression* VectorParam(UMaterial* Material, const TCHAR* Name, const FLinearColor& Default)
	{
		UMaterialExpressionVectorParameter* P = AddExpression<UMaterialExpressionVectorParameter>(Material);
		P->ParameterName = Name;
		P->DefaultValue = Default;
		return P;
	}
#endif

	FString TreeArt(const FString& File)
	{
		return FPaths::Combine(OsdsTileData::RepositoryRoot(), TEXT("data"), TEXT("art"), TEXT("trees"), File);
	}

	/** One glTF primitive as mesh buffers: Godot's Y-up metres to Unreal's Z-up centimetres. */
	void AppendPrimitive(const FOsdsGltfPrimitive& P, FOsdsMeshData& Out)
	{
		const int32 Base = Out.Positions.Num();
		for (int32 i = 0; i < P.Positions.Num(); ++i)
		{
			const FVector3f& V = P.Positions[i];
			const FVector3f N = P.Normals.IsValidIndex(i) ? P.Normals[i] : FVector3f::UpVector;
			const FVector2f UV = P.UV0.IsValidIndex(i) ? P.UV0[i] : FVector2f::ZeroVector;
			Out.Add(FVector(V.X, V.Z, V.Y) * 100.0, FVector(N.X, N.Z, N.Y), FLinearColor::White, FVector2D(UV), FVector2D::ZeroVector);
		}
		for (int32 i = 0; i + 2 < P.Indices.Num(); i += 3)
		{
			// The Y/Z swap mirrors the mesh: swap two corners to keep the winding.
			Out.Indices.Add(Base + static_cast<int32>(P.Indices[i]));
			Out.Indices.Add(Base + static_cast<int32>(P.Indices[i + 2]));
			Out.Indices.Add(Base + static_cast<int32>(P.Indices[i + 1]));
		}
	}

	/**
	 * The leaf cards' mip chain. The PNGs are black where they are transparent, so a plain box
	 * filter (and the bilinear lookup at the cut edge) mixes black into every leaf edge: the
	 * crowns darken into flat dark blobs with distance. Here the transparent texels take the
	 * mean leaf colour, each mip averages colour weighted by alpha, and each mip's alpha is
	 * scaled so the share of texels above the clip value stays that of the full-size image
	 * (a box-filtered alpha grows the clusters: 46 % to 53 % covered by the 96 px mip).
	 * All of it on the CPU at load: no cost on the GPU.
	 */
	void LeafMipChain(TArray<FColor> Pixels, int32 Width, int32 Height, float Clip, TArray<TArray<FColor>>& Out)
	{
		Out.Reset();
		FLinearColor Mean(0, 0, 0, 0);
		double MeanW = 0.0;
		for (const FColor& C : Pixels)
		{
			const float A = C.A / 255.f;
			Mean += FLinearColor(C) * A;
			MeanW += A;
		}
		const FColor Fill = MeanW > 0.0 ? (Mean * static_cast<float>(1.0 / MeanW)).ToFColor(true) : FColor::Black;
		for (FColor& C : Pixels)
		{
			if (C.A == 0) { C.R = Fill.R; C.G = Fill.G; C.B = Fill.B; }
		}
		const uint8 Cut = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(Clip * 255.f), 1, 254));
		auto Covered = [Cut](const TArray<FColor>& L, float Scale)
		{
			int64 N = 0;
			for (const FColor& C : L) N += FMath::Min(C.A * Scale, 255.f) > Cut ? 1 : 0;
			return static_cast<double>(N) / FMath::Max(1, L.Num());
		};
		const double Target = Covered(Pixels, 1.f);
		Out.Add(MoveTemp(Pixels));
		int32 W = Width, H = Height;
		while (W > 1 || H > 1)
		{
			const TArray<FColor>& Level = Out.Last();
			const int32 NW = FMath::Max(1, W / 2), NH = FMath::Max(1, H / 2);
			TArray<FColor> Next;
			Next.SetNumUninitialized(NW * NH);
			for (int32 y = 0; y < NH; ++y)
			for (int32 x = 0; x < NW; ++x)
			{
				FLinearColor Sum(0, 0, 0, 0), Plain(0, 0, 0, 0);
				float A = 0.f;
				for (int32 dy = 0; dy < 2; ++dy)
				for (int32 dx = 0; dx < 2; ++dx)
				{
					const FColor& C = Level[FMath::Min(2 * y + dy, H - 1) * W + FMath::Min(2 * x + dx, W - 1)];
					const FLinearColor L(C);
					Sum += L * (C.A / 255.f);
					Plain += L;
					A += C.A / 255.f;
				}
				FColor C = (A > 1e-4f ? Sum * (1.f / A) : Plain * 0.25f).ToFColor(true);
				C.A = static_cast<uint8>(FMath::RoundToInt(A * 0.25f * 255.f));
				Next[y * NW + x] = C;
			}
			// The alpha scale that keeps the coverage (bisection; coverage grows with the scale).
			if (Target > 0.0 && Next.Num() >= 16)
			{
				float Lo = 0.25f, Hi = 4.f;
				for (int32 i = 0; i < 16; ++i)
				{
					const float Mid = 0.5f * (Lo + Hi);
					(Covered(Next, Mid) > Target ? Hi : Lo) = Mid;
				}
				const float Scale = 0.5f * (Lo + Hi);
				for (FColor& C : Next) C.A = static_cast<uint8>(FMath::Min(FMath::RoundToInt(C.A * Scale), 255));
			}
			Out.Add(MoveTemp(Next));
			W = NW;
			H = NH;
		}
	}

	uint32 Hash2(int32 A, int32 B)
	{
		uint32 H = static_cast<uint32>(A) * 73856093u ^ static_cast<uint32>(B) * 19349663u;
		H ^= H >> 13; H *= 0x5bd1e995u; H ^= H >> 15;
		return H;
	}
}

struct AOsdsTrees::FShrubFetch
{
	std::atomic<bool> bDone{ false };
	TArray<FColor> Pixels;
};

struct AOsdsTrees::FFetch
{
	std::atomic<bool> bDone{ false };
	bool bOk = false;
	TArray<FOsdsTreeRow> Rows;
	FString Why;
};

FString AOsdsTrees::LeafMaterialPath(bool bModel) { return bModel ? TEXT("/Game/World/Materials/M_OsdsTreeModelLeaf.M_OsdsTreeModelLeaf") : TEXT("/Game/World/Materials/M_OsdsTreeLeaf.M_OsdsTreeLeaf"); }
FString AOsdsTrees::BarkMaterialPath(bool bModel) { return bModel ? TEXT("/Game/World/Materials/M_OsdsTreeModelBark.M_OsdsTreeModelBark") : TEXT("/Game/World/Materials/M_OsdsTreeBark.M_OsdsTreeBark"); }

UMaterial* AOsdsTrees::BuildLeafMaterial(UObject* Outer, FName Name, EObjectFlags Flags, bool bModel)
{
#if WITH_EDITOR
	UMaterial* Material = NewObject<UMaterial>(Outer, Name, Flags);
	Material->BlendMode = BLEND_Masked;
	Material->OpacityMaskClipValue = 0.3f;
	Material->TwoSided = true;
	Material->SetShadingModel(MSM_TwoSidedFoliage);
	Material->SetUsageByFlag(MATUSAGE_InstancedStaticMeshes, true);
	UMaterialExpressionCustom* Custom = AddExpression<UMaterialExpressionCustom>(Material);
	Custom->Inputs.Reset();
	Custom->OutputType = CMOT_Float3;
	if (bModel) Material->SetUsageByFlag(MATUSAGE_Nanite, true);
	Custom->Code = FString(FadeCode) + (bModel ? ModelLeafCode : LeafCode);
	Custom->AdditionalOutputs.Add({ FName(TEXT("Mask")), CMOT_Float1 });
	Custom->AdditionalOutputs.Add({ FName(TEXT("Sss")), CMOT_Float3 });
	Custom->AdditionalOutputs.Add({ FName(TEXT("Roughness")), CMOT_Float1 });
	Custom->AdditionalOutputs.Add({ FName(TEXT("RawMask")), CMOT_Float1 });
	Custom->AdditionalOutputs.Add({ FName(TEXT("SkyFill")), CMOT_Float3 });
	Custom->AdditionalOutputs.Add({ FName(TEXT("Nrm")), CMOT_Float3 });
	UMaterialExpression* TreeDist = AddFadeInputs(Material, Custom, bModel);
	AddInput(Custom, TEXT("UV"), AddExpression<UMaterialExpressionTextureCoordinate>(Material));
	if (bModel) AddInput(Custom, TEXT("T"), SampleParam(Material, TEXT("Foliage"), false), 5); // RGBA
	else AddInput(Custom, TEXT("Foliage"), TextureParam(Material, TEXT("Foliage")));
	UMaterialExpressionVectorParameter* Tint = AddExpression<UMaterialExpressionVectorParameter>(Material);
	Tint->ParameterName = TEXT("Tint");
	Tint->DefaultValue = LeafTint;
	AddInput(Custom, TEXT("Tint"), Tint);
	AddInput(Custom, TEXT("Crown"), InstanceColour(Material));
	AddInput(Custom, TEXT("LP"), AddExpression<UMaterialExpressionLocalPosition>(Material));
	UMaterialExpressionVectorParameter* CrownCentre = AddExpression<UMaterialExpressionVectorParameter>(Material);
	CrownCentre->ParameterName = TEXT("CrownCentre");
	CrownCentre->DefaultValue = FLinearColor(0.f, 0.f, 0.f, 0.f);
	AddInput(Custom, TEXT("CrownCentre"), CrownCentre);
	UMaterialExpressionVectorParameter* CrownRadii = AddExpression<UMaterialExpressionVectorParameter>(Material);
	CrownRadii->ParameterName = TEXT("CrownRadii");
	CrownRadii->DefaultValue = FLinearColor(1.0e6f, 1.0e6f, 1.0e6f, 0.f); // no box: no darkening
	AddInput(Custom, TEXT("CrownRadii"), CrownRadii);
	{
		// How much of the sun is left here in the crown, a vertex at a time.
		UMaterialExpressionVectorParameter* Through = AddExpression<UMaterialExpressionVectorParameter>(Material);
		Through->ParameterName = TEXT("LeafThrough");
		Through->DefaultValue = FLinearColor::Transparent;
		UMaterialExpressionVectorParameter* Shade = AddExpression<UMaterialExpressionVectorParameter>(Material);
		Shade->ParameterName = TEXT("LeafShade");
		Shade->DefaultValue = FLinearColor::Transparent;
		UMaterialExpressionCustom* Lit = AddExpression<UMaterialExpressionCustom>(Material);
		Lit->Description = TEXT("Sun left in the crown");
		Lit->Inputs.Reset();
		Lit->OutputType = CMOT_Float1;
		Lit->Code = OsdsWind::CrownLightCode();
		AddInput(Lit, TEXT("Through"), Through, 5);
		AddInput(Lit, TEXT("Shade"), Shade);
		AddInput(Lit, TEXT("LP"), AddExpression<UMaterialExpressionLocalPosition>(Material));
		AddInput(Lit, TEXT("CrownCentre"), CrownCentre);
		AddInput(Lit, TEXT("CrownRadii"), CrownRadii);
		AddInput(Lit, TEXT("AX"), AxisInWorld(Material, FLinearColor(1.f, 0.f, 0.f)));
		AddInput(Lit, TEXT("AY"), AxisInWorld(Material, FLinearColor(0.f, 1.f, 0.f)));
		AddInput(Lit, TEXT("AZ"), AxisInWorld(Material, FLinearColor(0.f, 0.f, 1.f)));
		AddInput(Lit, TEXT("Dist"), TreeDist);
		Lit->RebuildOutputs();
		UMaterialExpressionVertexInterpolator* PerVertex = AddExpression<UMaterialExpressionVertexInterpolator>(Material);
		PerVertex->Input.Connect(0, Lit);
		AddInput(Custom, TEXT("Lit"), bModel ? NaniteOr(Material, PerVertex, Lit) : PerVertex); // as the distance
		AddInput(Custom, TEXT("Through"), Through, 5);
	}
	if (bModel)
	{
		// Out from the crown's middle, in the world: the gradient of the crown's ellipsoid.
		UMaterialExpressionCustom* Out = AddExpression<UMaterialExpressionCustom>(Material);
		Out->Description = TEXT("Out of the crown");
		Out->Inputs.Reset();
		Out->OutputType = CMOT_Float3;
		Out->Code = TEXT("return (LP - CrownCentre.xyz) / max(CrownRadii.xyz * CrownRadii.xyz, 1.0) * 1000.0;");
		AddInput(Out, TEXT("LP"), AddExpression<UMaterialExpressionLocalPosition>(Material));
		AddInput(Out, TEXT("CrownCentre"), CrownCentre);
		AddInput(Out, TEXT("CrownRadii"), CrownRadii);
		Out->RebuildOutputs();
		UMaterialExpressionTransform* ToWorld = AddExpression<UMaterialExpressionTransform>(Material);
		ToWorld->TransformSourceType = TRANSFORMSOURCE_Local;
		ToWorld->TransformType = TRANSFORM_World;
		ToWorld->Input.Connect(0, Out);
		AddInput(Custom, TEXT("OutW"), ToWorld);
		AddInput(Custom, TEXT("Mean"), VectorParam(Material, TEXT("Mean"), FLinearColor(0.06f, 0.08f, 0.02f)));
	}
	AddInput(Custom, TEXT("Inner"), ScalarParam(Material, TEXT("Inner"), 0.4f));
	AddInput(Custom, TEXT("SkyShare"), ScalarParam(Material, TEXT("SkyShare"), 0.2f)); // how much of the sky a leaf in the shade sees (estimate)
	Custom->RebuildOutputs();
	Material->GetEditorOnlyData()->BaseColor.Connect(0, Custom);
	Material->GetEditorOnlyData()->OpacityMask.Connect(0, FadeOrShadow(Material, Custom, 1, Custom, 4));
	Material->GetEditorOnlyData()->SubsurfaceColor.Connect(2, Custom);
	Material->GetEditorOnlyData()->Roughness.Connect(3, Custom);
	Material->GetEditorOnlyData()->EmissiveColor.Connect(5, Custom);
	Material->GetEditorOnlyData()->Normal.Connect(6, Custom);
	// A crown mirrors little of the sky: its leaves face every way and shade each other. At the default (0.5) the
	// sunward clumps turned pale grey (Tail of the Dragon, 2026-12-16).
	UMaterialExpressionConstant* Spec = AddExpression<UMaterialExpressionConstant>(Material);
	Spec->R = 0.15f;
	Material->GetEditorOnlyData()->Specular.Connect(0, Spec);
	AddWindOffset(Material, true);
	Material->PreEditChange(nullptr);
	OsdsShaderSafety::PatchForRayTracing(Material);
	Material->PostEditChange();
	return Material;
#else
	return nullptr;
#endif
}

UMaterial* AOsdsTrees::BuildBarkMaterial(UObject* Outer, FName Name, EObjectFlags Flags, bool bModel)
{
#if WITH_EDITOR
	UMaterial* Material = NewObject<UMaterial>(Outer, Name, Flags);
	Material->TwoSided = true;
	// Masked only for the detail levels' cross-fade (dithered, never translucent).
	Material->BlendMode = BLEND_Masked;
	Material->OpacityMaskClipValue = 0.5f;
	Material->SetUsageByFlag(MATUSAGE_InstancedStaticMeshes, true);
	UMaterialExpressionCustom* Custom = AddExpression<UMaterialExpressionCustom>(Material);
	Custom->Inputs.Reset();
	Custom->OutputType = CMOT_Float3;
	if (bModel) Material->SetUsageByFlag(MATUSAGE_Nanite, true);
	Custom->Code = FString(FadeCode) + (bModel ? ModelBarkCode : BarkCode);
	Custom->AdditionalOutputs.Add({ FName(TEXT("Roughness")), CMOT_Float1 });
	Custom->AdditionalOutputs.Add({ FName(TEXT("Mask")), CMOT_Float1 });
	Custom->AdditionalOutputs.Add({ FName(TEXT("SkyFill")), CMOT_Float3 });
	AddFadeInputs(Material, Custom, bModel);
	AddInput(Custom, TEXT("UV"), AddExpression<UMaterialExpressionTextureCoordinate>(Material));
	if (bModel)
	{
		AddInput(Custom, TEXT("T"), SampleParam(Material, TEXT("Bark"), false));
		AddInput(Custom, TEXT("Tint"), VectorParam(Material, TEXT("Tint"), FLinearColor::White));
		Material->GetEditorOnlyData()->Normal.Connect(0, SampleParam(Material, TEXT("BarkNormal"), true));
	}
	else AddInput(Custom, TEXT("Bark"), TextureParam(Material, TEXT("Bark")));
	AddInput(Custom, TEXT("SkyShare"), ScalarParam(Material, TEXT("SkyShare"), 0.3f)); // estimate
	UMaterialExpression* Rel = FromOrigin(Material);
	if (!bModel)
	{
		// The place on the still tree, from the vertex: the pixel's own has the sway in it, and the bark, wrapped round
		// the still axis, slid over a trunk that had left it. (The models' bark reads only its height.)
		UMaterialExpressionVertexInterpolator* Still = AddExpression<UMaterialExpressionVertexInterpolator>(Material);
		Still->Input.Connect(0, Rel);
		Rel = Still;
	}
	AddInput(Custom, TEXT("Rel"), Rel);
	AddInput(Custom, TEXT("Foot"), ScalarParam(Material, TEXT("Foot"), 0.35f));
	Custom->RebuildOutputs();
	Material->GetEditorOnlyData()->BaseColor.Connect(0, Custom);
	Material->GetEditorOnlyData()->Roughness.Connect(1, Custom);
	Material->GetEditorOnlyData()->OpacityMask.Connect(0, FadeOrShadow(Material, Custom, 2, nullptr, 0));
	Material->GetEditorOnlyData()->EmissiveColor.Connect(3, Custom);
	AddWindOffset(Material, false);
	Material->PreEditChange(nullptr);
	OsdsShaderSafety::PatchForRayTracing(Material);
	Material->PostEditChange();
	return Material;
#else
	return nullptr;
#endif
}

TArray<FOsdsTreeRow> AOsdsTrees::ParseCanopy(const TSharedPtr<FJsonValue>& Json)
{
	TArray<FOsdsTreeRow> Rows;
	const TSharedPtr<FJsonObject>* Doc = nullptr;
	const TArray<TSharedPtr<FJsonValue>>* Trees = nullptr;
	if (!Json.IsValid() || !Json->TryGetObject(Doc) || !(*Doc)->TryGetArrayField(TEXT("trees"), Trees))
	{
		return Rows;
	}
	// With `--segment` the helper adds "shapes", one per segmented crown, in the order of the
	// first rows of "trees" (rows a city inventory adds after them have none): the 8 reaches and
	// the crown base.
	const TArray<TSharedPtr<FJsonValue>>* Shapes = nullptr;
	if (!(*Doc)->TryGetArrayField(TEXT("shapes"), Shapes)) Shapes = nullptr;
	for (int32 i = 0; i < Trees->Num(); ++i)
	{
		const TSharedPtr<FJsonValue>& T = (*Trees)[i];
		const TArray<TSharedPtr<FJsonValue>>* R = nullptr;
		if (!T.IsValid() || !T->TryGetArray(R) || R->Num() < 4) continue;
		FOsdsTreeRow Row;
		Row.TileUV = FVector2D((*R)[0]->AsNumber(), (*R)[1]->AsNumber());
		Row.HeightM = (*R)[2]->AsNumber();
		Row.CrownM = (*R)[3]->AsNumber();
		// Peaks under 3 m are shrubs; the map tops out near 60 m.
		if (Row.HeightM < 3.0 || Row.HeightM > 70.0 || Row.CrownM <= 0.0) continue;
		if (Row.TileUV.X < 0.0 || Row.TileUV.Y < 0.0 || Row.TileUV.X > 1.0 || Row.TileUV.Y > 1.0) continue;
		const TArray<TSharedPtr<FJsonValue>>* Shape = nullptr;
		if (Shapes && Shapes->IsValidIndex(i) && (*Shapes)[i].IsValid() && (*Shapes)[i]->TryGetArray(Shape) && Shape->Num() >= 9)
		{
			bool bOk = true;
			for (int32 k = 0; k < 8; ++k)
			{
				Row.RadiiM[k] = static_cast<float>((*Shape)[k]->AsNumber());
				bOk &= Row.RadiiM[k] > 0.f && Row.RadiiM[k] < 30.f;
			}
			Row.CrownBaseM = static_cast<float>(FMath::Clamp((*Shape)[8]->AsNumber(), 0.0, Row.HeightM));
			Row.bShape = bOk;
		}
		Rows.Add(Row);
	}
	return Rows;
}

FOsdsCrownFit AOsdsTrees::FitCrown(const FOsdsTreeRow& Row)
{
	FOsdsCrownFit Fit;
	Fit.LongM = Fit.ShortM = Row.CrownM;
	if (!Row.bShape) return Fit;
	// Directions k * 45 degrees anticlockwise from east (north up); the reach r_k from the top.
	// The crown's middle: opposite reaches differ by twice the offset along their axis, and the
	// four axes 45 degrees apart give o = 1/2 sum_k (r_k - r_k+4) / 2 * dir_k.
	FVector2D East(0.0, 0.0); // x east, y north
	double Half[4];
	for (int32 k = 0; k < 4; ++k)
	{
		const double A = k * UE_DOUBLE_PI / 4.0;
		const double D = 0.5 * (Row.RadiiM[k] - Row.RadiiM[k + 4]);
		East += 0.5 * D * FVector2D(FMath::Cos(A), FMath::Sin(A));
		Half[k] = FMath::Max(0.25, 0.5 * (Row.RadiiM[k] + Row.RadiiM[k + 4]));
	}
	Fit.OffsetM = FVector2D(East.X, -East.Y); // tile axes: y south
	// An ellipse's 1/r^2 = P + Q cos 2t + R sin 2t (semi-axes a >= b at angle f: P = (1/a^2 +
	// 1/b^2) / 2, (Q, R) = (1/a^2 - 1/b^2) / 2 (cos 2f, sin 2f)): fitted from the four axes' half
	// widths. The long axis is where 1/r^2 is least.
	double Inv[4];
	for (int32 k = 0; k < 4; ++k) Inv[k] = 1.0 / (Half[k] * Half[k]);
	const double P = 0.25 * (Inv[0] + Inv[1] + Inv[2] + Inv[3]);
	const double Q = 0.5 * (Inv[0] - Inv[2]), R = 0.5 * (Inv[1] - Inv[3]);
	const double Amp = FMath::Min(FMath::Sqrt(Q * Q + R * R), 0.9 * P);
	const double LongAngle = 0.5 * FMath::Atan2(-R, -Q); // anticlockwise from east, north up
	Fit.LongM = 2.0 / FMath::Sqrt(P - Amp);
	Fit.ShortM = 2.0 / FMath::Sqrt(P + Amp);
	Fit.YawDeg = FMath::RadiansToDegrees(-LongAngle); // tile axes (y south): clockwise from above
	return Fit;
}

double AOsdsTrees::ConiferShare(double LatDeg, double LonDeg, double ElevationM)
{
	// US forest regions (USDA Forest Service forest-type groups), broadly: the Pacific
	// Northwest and the western mountains are conifer forests, the north woods mixed,
	// the south-east coastal plain loblolly and longleaf pine with hardwoods, the rest
	// of the east mostly broadleaf.
	if (LonDeg < -117.0 && LatDeg > 40.0) return 0.9;
	// The low deserts (Phoenix, Tucson, Las Vegas) below the pinyon-juniper belt: mesquite, palo
	// verde and ironwood, small broadleaf trees.
	if (LonDeg < -102.0 && LonDeg > -118.5 && LatDeg < 37.5 && ElevationM < 1200.0) return 0.1;
	if (LonDeg < -102.0) return ElevationM > 1500.0 ? 0.9 : 0.5;
	if (LatDeg > 44.0) return 0.55;
	if (LatDeg < 34.5 && LonDeg > -97.0) return 0.45;
	if (ElevationM > 1100.0) return 0.5;
	return 0.15;
}

AOsdsTrees::AOsdsTrees()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickInterval = TreeTickS;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

void AOsdsTrees::BeginPlay()
{
	Super::BeginPlay();
	PostTickHandle = FWorldDelegates::OnWorldPostActorTick.AddUObject(this, &AOsdsTrees::KeepEye);
}

void AOsdsTrees::EndPlay(const EEndPlayReason::Type Reason)
{
	Fetches.Reset();
	FWorldDelegates::OnWorldPostActorTick.Remove(PostTickHandle);
	Super::EndPlay(Reason);
}

bool AOsdsTrees::BuildMeshes()
{
	OSDS_HITCH_SCOPE("tree meshes");
	bMeshesTried = true;
	Levels = MakeLevels(CVarTreeDetail.GetValueOnGameThread(), ViewScaleNow(), CVarStickyM.GetValueOnGameThread(), CVarStickyOutM.GetValueOnGameThread(), CVarWholeFade.GetValueOnGameThread() != 0, CVarSticky.GetValueOnGameThread() != 0, CVarOne.GetValueOnGameThread() != 0);
	UMaterialInterface* LeafBase = nullptr;
	UMaterialInterface* BarkBase = nullptr;
#if WITH_EDITOR
	LeafBase = BuildLeafMaterial(this, TEXT("M_OsdsTreeLeaf"), RF_Transient);
	BarkBase = BuildBarkMaterial(this, TEXT("M_OsdsTreeBark"), RF_Transient);
#else
	LeafBase = LoadObject<UMaterialInterface>(nullptr, *LeafMaterialPath(), nullptr, LOAD_NoWarn | LOAD_Quiet);
	BarkBase = LoadObject<UMaterialInterface>(nullptr, *BarkMaterialPath(), nullptr, LOAD_NoWarn | LOAD_Quiet);
#endif
	if (!LeafBase || !BarkBase)
	{
		UE_LOG(LogOsdsTrees, Error, TEXT("No tree materials (run the OsdsBuildWorldMaterials commandlet)"));
		return false;
	}
	// -OsdsOldTreeMips: the plain box-filtered leaf mips (for an A/B).
	const bool bLeafMips = !FParse::Param(FCommandLine::Get(), TEXT("OsdsOldTreeMips"));
	// -OsdsOldTreeLook: no colour per crown, no rounded crown light, no darker inside or foot (for an A/B).
	bCrownLook = !FParse::Param(FCommandLine::Get(), TEXT("OsdsOldTreeLook"));
	auto Texture = [this, bLeafMips](const TCHAR* File) -> UTexture2D*
	{
		TArray<FColor> Pixels;
		int32 W = 0, H = 0;
		if (!UOsdsWorldResources::DecodeImageFile(TreeArt(File), Pixels, W, H)) return nullptr;
		const FName Name(*FString::Printf(TEXT("T_OsdsTree_%s"), *FPaths::GetBaseFilename(File)));
		UTexture2D* T = nullptr;
		if (bLeafMips && FPaths::GetExtension(File) == TEXT("png"))
		{
			TArray<TArray<FColor>> Mips;
			LeafMipChain(MoveTemp(Pixels), W, H, 0.3f, Mips); // 0.3: the leaf material's clip value
			T = UOsdsWorldResources::CreateTextureFromMips(this, Name, MoveTemp(Mips), W, H, true, true);
		}
		else
		{
			T = UOsdsWorldResources::CreateTexture(this, Name, Pixels, W, H, true, true);
		}
		Textures.Add(T);
		return T;
	};
	auto Leaf = [&](const TCHAR* File)
	{
		UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(LeafBase, this);
		if (UTexture2D* T = Texture(File)) M->SetTextureParameterValue(TEXT("Foliage"), T);
		Materials.Add(M);
		return M;
	};
	UMaterialInstanceDynamic* Bark = UMaterialInstanceDynamic::Create(BarkBase, this);
	if (UTexture2D* T = Texture(TEXT("tree-bark.jpg"))) Bark->SetTextureParameterValue(TEXT("Bark"), T);
	Materials.Add(Bark);

	// The season (generative-realism loop 2): in a leaf-off month deciduous broadleaves are twigs,
	// grey-brown with the sky through them, not green crowns.
	{
		double Lon = 0.0, Lat = 0.0;
		if (const AOsdsWorldStreamer* Stream = Streamer.Get()) Stream->GetFrame().WorldCmToLonLat(FVector::ZeroVector, Lon, Lat);
		int32 Force = -1;
		FParse::Value(FCommandLine::Get(), TEXT("OsdsLeafOff="), Force);
		const float Share = OsdsClimate::LeafOffShare(OsdsClimate::KoppenAt(Lat, Lon), OsdsClimate::LatitudeBandFact(Lat), Lat, OsdsCellContext::CurrentMonth());
		bLeafOff = Force >= 0 ? Force > 0 : Share >= 0.5f;
		LeafTurning = bLeafOff ? 0.f : FMath::Clamp(2.f * Share, 0.f, 1.f); // half the leaves gone: those that hang are all old, or all new
		bLeafYoung = (Lat >= 0.0) == (OsdsCellContext::CurrentMonth() <= 6);
		UE_LOG(LogOsdsTrees, Display, TEXT("Broadleaf leaf-off share %.2f at %.3f, %.3f month %d: %s"), Share, Lat, Lon, OsdsCellContext::CurrentMonth(), bLeafOff ? TEXT("bare") : TEXT("in leaf"));
	}
	// The leaf normals lean out from the crown's middle (35 % of the way, on top of each clump's own rounding), so a
	// crown is lit as one mass of clumps, brighter on its sunny side and darker under it, not as flat cards each lit alike.
	// Leaves are every part after the wood; their box is returned.
	auto LeanOut = [](TArray<FOsdsMeshData>& Parts) -> FBox
	{
		FBox Box(ForceInit);
		for (int32 p = 1; p < Parts.Num(); ++p) for (const FVector& P : Parts[p].Positions) Box += P;
		if (!Box.IsValid) return Box;
		const FVector Mid = Box.GetCenter(), Half = Box.GetExtent().ComponentMax(FVector(1.0));
		for (int32 p = 1; p < Parts.Num(); ++p)
		{
			FOsdsMeshData& Leaves = Parts[p];
			for (int32 v = 0; v < Leaves.Positions.Num(); ++v)
			{
				const FVector Out = ((Leaves.Positions[v] - Mid) / (Half * Half)).GetSafeNormal(); // the box's ellipsoid
				if (Out.IsNearlyZero() || !Leaves.Normals.IsValidIndex(v)) continue;
				// The cards' own normals round each clump of leaves (lab/tree_crowns.py); part of the way out from the crown.
				Leaves.Normals[v] = FMath::Lerp(Leaves.Normals[v], Out, 0.35).GetSafeNormal();
			}
		}
		return Box;
	};
	const TCHAR* Species[2] = { TEXT("leaf"), TEXT("pine") };
	const TCHAR* Art[2] = { bLeafOff ? TEXT("twig") : TEXT("leaf"), TEXT("pine") };
	for (int32 S = 0; S < 2; ++S)
	{
		UMaterialInstanceDynamic* Crown = Leaf(*FString::Printf(TEXT("cluster-%s.png"), Art[S]));
		if (S == 0 && bLeafOff) Crown->SetVectorParameterValue(TEXT("Tint"), FLinearColor(1.f, 1.f, 1.05f));
		{
			// The species' leaf colour as drawn: its cluster texture's mean (alpha weighted, linear) times the tint.
			TArray<FColor> Px;
			int32 W = 0, H = 0;
			if (UOsdsWorldResources::DecodeImageFile(TreeArt(FString::Printf(TEXT("cluster-%s.png"), Art[S])), Px, W, H))
			{
				FLinearColor Sum(0, 0, 0, 0);
				double Wt = 0.0;
				for (const FColor& C : Px) { const float A = C.A / 255.f; Sum += FLinearColor::FromSRGBColor(C) * A; Wt += A; }
				if (Wt > 0.0) LeafMean[S] = Sum * static_cast<float>(1.0 / Wt) * LeafTint;
			}
		}
		UMaterialInstanceDynamic* Spray = Levels.bOne ? nullptr : Leaf(*FString::Printf(TEXT("spray-%s.png"), Art[S])); // the nearest level's only
		if (Spray && S == 0 && bLeafOff) Spray->SetVectorParameterValue(TEXT("Tint"), FLinearColor(1.f, 1.f, 1.05f));
		for (int32 V = 0; V < CrownShapes; ++V)
		{
			const TCHAR* Shape = V == 0 ? TEXT("") : TEXT("-b");
			UStaticMesh* LevelMeshes[3] = { nullptr, nullptr, nullptr };
			TArray<UMaterialInstanceDynamic*> LevelMaterials;
			for (int32 Level = 0; Level < 3; ++Level)
			{
				if (Levels.bOne && Level < 2)
				{
					Meshes.Add(nullptr);
					continue;
				}
				// Level 0: the wood with its sprays plus the crown clusters; levels 1 and 2: one mesh of bark and crown.
				TArray<FOsdsMeshData> Parts;
				TArray<UMaterialInterface*> Slots;
				auto LoadInto = [&](const FString& File) -> bool
				{
					FOsdsGltfModel Model;
					FString Error;
					if (!OsdsGltf::Load(TreeArt(File), Model, Error))
					{
						UE_LOG(LogOsdsTrees, Error, TEXT("%s"), *Error);
						return false;
					}
					for (const FOsdsGltfPrimitive& P : Model.Primitives)
					{
						AppendPrimitive(P, Parts.AddDefaulted_GetRef());
					}
					return true;
				};
				if (Level == 0)
				{
					if (!LoadInto(FString::Printf(TEXT("wood-%s-0.glb"), Species[S])) || !LoadInto(FString::Printf(TEXT("crown-%s%s-0.glb"), Species[S], Shape))) return false;
					Slots = { Bark, Spray, Crown };
				}
				else
				{
					// One shape: the far level's crown with leaves and a trunk that can stand beside the car; a bare broadleaf
					// has limbs of its own, as whole twig pictures read as round discs close by (lab/tree_crowns.py).
					const FString One = FString::Printf(TEXT("crown-%s%s-%s.glb"), Species[S], Shape, S == 0 && bLeafOff ? TEXT("bare") : TEXT("one"));
					const bool bOneFile = Levels.bOne && CVarOne.GetValueOnGameThread() != 2 && FPaths::FileExists(TreeArt(One));
					if (!LoadInto(bOneFile ? One : FString::Printf(TEXT("crown-%s%s-%d.glb"), Species[S], Shape, Level))) return false;
					Slots = { Bark, Crown };
				}
				// This level's own instances of the materials: ApplyDraw gives them its cross-fade (FadeCode).
				for (UMaterialInterface*& M : Slots)
				{
					// From the base material with the slot's overrides copied (its leaf texture and
					// tint): an instance parented to another dynamic instance drew with the default
					// texture and a solid mask (grey shards in the Dragon capture, 2026-11-14).
					UMaterialInstanceDynamic* Src = Cast<UMaterialInstanceDynamic>(M);
					UMaterialInstanceDynamic* L = UMaterialInstanceDynamic::Create(Src ? Src->GetMaterial() : M, this);
					if (Src) L->CopyParameterOverrides(Src);
					Materials.Add(L);
					M = L;
				}
				Parts.SetNum(Slots.Num());
				// The crown's box also darkens the leaves inside it (CrownCentre, CrownRadii).
				const FBox CrownBox = bCrownLook ? LeanOut(Parts) : FBox(ForceInit);
				if (CrownBox.IsValid)
				{
					const FVector Mid = CrownBox.GetCenter(), Half = CrownBox.GetExtent().ComponentMax(FVector(1.0));
					for (UMaterialInterface* M : Slots)
					{
						UMaterialInstanceDynamic* L = Cast<UMaterialInstanceDynamic>(M);
						if (!L || M == Slots[0]) continue;
						L->SetVectorParameterValue(TEXT("CrownCentre"), FLinearColor(Mid.X, Mid.Y, Mid.Z, 0.f));
						L->SetVectorParameterValue(TEXT("CrownRadii"), FLinearColor(Half.X, Half.Y, Half.Z, 0.f));
					}
				}
				if (!bCrownLook)
				{
					for (UMaterialInterface* M : Slots)
					{
						if (UMaterialInstanceDynamic* L = Cast<UMaterialInstanceDynamic>(M))
						{
							L->SetScalarParameterValue(TEXT("Inner"), 0.f);
							L->SetScalarParameterValue(TEXT("Foot"), 0.f);
						}
					}
				}
				TArray<const FOsdsMeshData*> Ptrs;
				for (const FOsdsMeshData& P : Parts) Ptrs.Add(&P);
				UStaticMesh* Mesh = OsdsWorldMaterials::BuildRuntimeMesh(*FString::Printf(TEXT("SM_OsdsTree_%s%d_%d"), Species[S], Level, V), Ptrs, true, false);
				if (!Mesh) return false;
				TArray<FStaticMaterial>& StaticSlots = Mesh->GetStaticMaterials();
				StaticSlots.SetNum(Slots.Num());
				for (int32 i = 0; i < Slots.Num(); ++i) StaticSlots[i].MaterialInterface = Slots[i];
				Meshes.Add(Mesh);
				LevelMeshes[Level] = Mesh;
				for (UMaterialInterface* M : Slots) LevelMaterials.Add(Cast<UMaterialInstanceDynamic>(M));
			}
			// One bounds box for the species' three levels (their union), so a tree has one centre
			// and one distance in every level: the GPU's draw distances and the materials' fade
			// (FadeCentre) both measure from it, and the two levels in a band add up to one tree.
			FBox Union(ForceInit);
			for (UStaticMesh* M : LevelMeshes) if (M) Union += M->GetBoundingBox();
			for (UStaticMesh* M : LevelMeshes)
			{
				if (!M) continue;
				const FBox Own = M->GetBoundingBox();
				M->SetPositiveBoundsExtension(Union.Max - Own.Max);
				M->SetNegativeBoundsExtension(Own.Min - Union.Min);
				M->CalculateExtendedBounds();
			}
			const FVector Centre = Union.GetCenter();
			for (UMaterialInstanceDynamic* M : LevelMaterials)
			{
				if (M) M->SetVectorParameterValue(TEXT("FadeCentre"), FLinearColor(Centre.X, Centre.Y, Centre.Z, 0.f));
			}
			for (int32 Level = 0; Level < 3; ++Level)
			{
				if (!LevelMeshes[Level])
				{
					Rings.Add(nullptr);
					continue;
				}
				UHierarchicalInstancedStaticMeshComponent* Ring = NewObject<UHierarchicalInstancedStaticMeshComponent>(this);
				Ring->SetStaticMesh(LevelMeshes[Level]);
				Ring->NumCustomDataFloats = bCrownLook ? 3 : 0; // the crown's colour
				Ring->SetMobility(EComponentMobility::Movable);
				Ring->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				Ring->SetupAttachment(RootComponent);
				// The crowns' detail by distance: the full tree to 33 m, the cluster crown to 92 m, the low
				// crown to 600 m (Grove.gd's distances; 45 and 130 m were tried and cost frame time). SetCullDistances is where a ring
				// ends; its near limit is InstanceMinDrawDistance. Without one every ring drew from the
				// camera out, so near the car all three crowns stood on top of each other (three times
				// the triangles, and the blobby low crown over the detailed one). Each ring starts where
				// its fade in starts and ends where its fade out ends (one tree distance for both, see
				// FadeCentre), so outside the bands one level draws (LevelDraw).
				ApplyDraw(Ring, LevelDraw(Level, 0, Levels));
				KeepMaterials(Ring);
				SetUpWind(Ring, S == 1 ? 1 : 0, 100.f);
				// The far ring (92 m to the horizon) casts shadows on Ultra: without them shadows switched
				// on under the trees ahead as they crossed 92 m (a light pop), and the far forest stood on
				// the ground with none. osds.Trees.FarShadows 0 turns them off.
				const bool bFarShadows = CVarFarShadows.GetValueOnGameThread() != 0 && FOsdsGraphics::Current() == EOsdsGraphicsPreset::Ultra;
				Ring->SetCastShadow(Level < 2 || bFarShadows);
				Ring->bAffectDistanceFieldLighting = false;
				Ring->RegisterComponent();
				Rings.Add(Ring);
				if (Levels.bOne && !bFarShadows)
				{
					// Far trees cast no shadow here, near ones must: a second copy of the near trees that is drawn into the shadows only.
					UHierarchicalInstancedStaticMeshComponent* Shadow = NewObject<UHierarchicalInstancedStaticMeshComponent>(this);
					Shadow->SetStaticMesh(LevelMeshes[Level]);
					Shadow->SetMobility(EComponentMobility::Movable);
					Shadow->SetCollisionEnabled(ECollisionEnabled::NoCollision);
					Shadow->SetupAttachment(RootComponent);
					Shadow->SetRenderInMainPass(false);
					Shadow->SetRenderInDepthPass(false); // on by itself, it would still be drawn into the picture's depth
					Shadow->SetCastShadow(true);
					Shadow->SetVisibleInRayTracing(false);
					Shadow->bAffectDistanceFieldLighting = false;
					Shadow->SetCullDistances(NearShadowTo(Levels), NearShadowTo(Levels));
					OsdsWind::Apply(Shadow, OsdsWind::ReachCm(Levels.ViewScale, false), Levels.ViewScale, WindMode());
					Shadow->RegisterComponent();
					ShadowRings.Add(Shadow);
				}
			}
		}
	}
	// The near trees as CARLA models, where the art is there. Each ring's distance is measured from the same point of
	// the tree as our own levels' (their bounds' centre, a share of the crown's width and height).
	{
		FVector Centre = FVector::ZeroVector;
		for (int32 i = 0; i < Meshes.Num(); i += 3) if (Meshes[i]) Centre += Meshes[i]->GetExtendedBounds().Origin / (Meshes.Num() / 3);
		FLinearColor BarkMean(0.109f, 0.085f, 0.049f); // tree-bark.jpg's mean, linear
		UMaterialInterface* ModelLeaf = nullptr;
		UMaterialInterface* ModelBark = nullptr;
		ModelLevels = Levels.bOne ? 0 : FMath::Clamp(CVarTreeModels.GetValueOnGameThread(), 0, 2);
		if (ModelLevels > 0)
		{
#if WITH_EDITOR
			ModelLeaf = BuildLeafMaterial(this, TEXT("M_OsdsTreeModelLeaf"), RF_Transient, true);
			ModelBark = BuildBarkMaterial(this, TEXT("M_OsdsTreeModelBark"), RF_Transient, true);
#else
			ModelLeaf = LoadObject<UMaterialInterface>(nullptr, *LeafMaterialPath(true), nullptr, LOAD_NoWarn | LOAD_Quiet);
			ModelBark = LoadObject<UMaterialInterface>(nullptr, *BarkMaterialPath(true), nullptr, LOAD_NoWarn | LOAD_Quiet);
#endif
			if (ModelLeaf && ModelBark) BuildModels(ModelLeaf, ModelBark, BarkMean, Centre / 100.0);
			else ModelLevels = 0;
		}
	}
	// Shrubs: the low-detail broadleaf crown, small and sage-green (big sagebrush, rabbitbrush).
	{
		UMaterialInstanceDynamic* Sage = Leaf(TEXT("cluster-leaf.png"));
		Sage->SetVectorParameterValue(TEXT("Tint"), SageTint);
		ShrubRing = NewObject<UHierarchicalInstancedStaticMeshComponent>(this);
		// With one shape Meshes[2] stands beside the car, or is bare: the shrubs, thousands a tile, keep the far crown.
		UStaticMesh* ShrubMesh = Meshes[2];
		if (Levels.bOne)
		{
			FOsdsGltfModel Model;
			FString Error;
			if (OsdsGltf::Load(TreeArt(TEXT("crown-leaf-2.glb")), Model, Error) && Model.Primitives.Num() == 2)
			{
				TArray<FOsdsMeshData> Parts;
				for (const FOsdsGltfPrimitive& P : Model.Primitives) AppendPrimitive(P, Parts.AddDefaulted_GetRef());
				if (bCrownLook) LeanOut(Parts);
				if (UStaticMesh* Own = OsdsWorldMaterials::BuildRuntimeMesh(TEXT("SM_OsdsShrub"), { &Parts[0], &Parts[1] }, true, false)) ShrubMesh = Own;
			}
		}
		ShrubRing->SetStaticMesh(ShrubMesh);
		// Fade wood and leaves together over the last 100 m before the 450 m hard cull.
		UMaterialInstanceDynamic* ShrubBark = UMaterialInstanceDynamic::Create(BarkBase, this);
		ShrubBark->CopyParameterOverrides(Bark);
		Materials.Add(ShrubBark);
		ShrubRing->SetMaterial(0, ShrubBark);
		ShrubRing->SetMaterial(1, Sage);
		ShrubRing->SetMobility(EComponentMobility::Movable);
		ShrubRing->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		ShrubRing->SetupAttachment(RootComponent);
		ApplyDraw(ShrubRing, ShrubDraw(Levels)); // 450 m (estimate) to reduce pop-in on open land
		SetUpWind(ShrubRing, 2, 100.f);
		ShrubRing->SetCastShadow(true);
		ShrubRing->bAffectDistanceFieldLighting = false;
		ShrubRing->RegisterComponent();
	}
	for (int32 i = 0; i < 32; ++i)
	{
		UCapsuleComponent* Trunk = NewObject<UCapsuleComponent>(this);
		Trunk->SetupAttachment(RootComponent);
		Trunk->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
		Trunk->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Trunk->SetHiddenInGame(true);
		Trunk->SetMobility(EComponentMobility::Movable);
		Trunk->RegisterComponent();
		Trunks.Add(Trunk);
	}
	int32 Built = 0;
	for (const UStaticMesh* M : Meshes) Built += M ? 1 : 0;
	UE_LOG(LogOsdsTrees, Display, TEXT("Built %d tree meshes%s"), Built, !Levels.bOne ? TEXT("") : ShadowRings.IsEmpty() ? TEXT(": one shape at every distance") : TEXT(": one shape at every distance, with near shadows only"));
	AppliedWindKey = -1;
	ApplyWind();
	return true;
}

int32 AOsdsTrees::WindMode() const
{
	// Materials saved before the new wind know nothing of it (run OsdsBuildWorldMaterials): with still shadows their old
	// sway would leave torn ones.
	return bWindKnown ? OsdsWind::Mode() : 0;
}

void AOsdsTrees::SetUpWind(UHierarchicalInstancedStaticMeshComponent* Ring, int32 Kind, float UnitCm)
{
	WindRings.Add({ Ring, Kind });
	for (int32 i = 0; i < Ring->GetNumMaterials(); ++i)
	{
		UMaterialInstanceDynamic* M = Cast<UMaterialInstanceDynamic>(Ring->GetMaterial(i));
		if (!M) continue;
		bWindKnown = OsdsWind::Knows(M);
		M->SetVectorParameterValue(TEXT("TreeUnit"), FLinearColor(0.f, 0.f, UnitCm, 0.f));
		OsdsWind::Follow(M);
	}
	AppliedWindKey = -1;
}

void AOsdsTrees::ApplyWind()
{
	const int32 Mode = WindMode();
	const FVector2f Reach = OsdsWind::ReachCm(Levels.ViewScale, false), ShrubReach = OsdsWind::ReachCm(Levels.ViewScale, true);
	const bool bLight = OsdsWind::LeafLight();
	const int32 Key = Mode + (bLight ? 4 : 0) + 8 * FMath::RoundToInt(Reach.Y);
	if (Key == AppliedWindKey) return;
	AppliedWindKey = Key;
	for (const FWindRing& W : WindRings)
	{
		UHierarchicalInstancedStaticMeshComponent* Ring = W.Ring.Get();
		if (!Ring) continue;
		const FVector2f& R = W.Kind == 2 ? ShrubReach : Reach;
		OsdsWind::Apply(Ring, R, Levels.ViewScale, Mode);
		const OsdsWind::ELeaf Leaf = W.Kind == 2 ? OsdsWind::ELeaf::Sage : W.Kind == 1 ? OsdsWind::ELeaf::Needle : bLeafOff ? OsdsWind::ELeaf::Bare : OsdsWind::ELeaf::Broadleaf;
		// Past the distance where a tree's own shadow ends, its crown's loss is worked out in full (CrownLightCode). None is far where all cast one.
		const float ShadowEnd = Levels.bOne && ShadowRings.IsEmpty() ? 1.0e7f : NearShadowTo(Levels) * Levels.ViewScale;
		for (int32 i = 0; i < Ring->GetNumMaterials(); ++i)
		{
			UMaterialInstanceDynamic* M = Cast<UMaterialInstanceDynamic>(Ring->GetMaterial(i));
			if (!M) continue;
			// z: bare twigs are stiff and catch little wind, they hardly flutter beside their limbs (0.2: estimate).
			M->SetVectorParameterValue(TEXT("WindReach"), FLinearColor(R.X, R.Y, Leaf == OsdsWind::ELeaf::Bare ? 0.2f : 1.f, 0.f));
			M->SetVectorParameterValue(TEXT("LeafThrough"), OsdsWind::LeafThrough(Leaf, LeafTurning, bLeafYoung, bLight));
			M->SetVectorParameterValue(TEXT("LeafShade"), FLinearColor(OsdsWind::CrownLossPerM(Leaf), ShadowEnd, 0.f, 0.f));
		}
	}
	for (UHierarchicalInstancedStaticMeshComponent* Ring : ShadowRings) OsdsWind::Apply(Ring, Reach, Levels.ViewScale, Mode);
	for (TPair<FIntPoint, FTileTrees>& Pair : TileTrees)
	{
		for (int32 i = 0; i < Pair.Value.Parts.Num(); ++i)
		{
			const UHierarchicalInstancedStaticMeshComponent* Ring = Pair.Value.PartRings[i].Get();
			if (Ring && !PalmRings.ContainsByPredicate([Ring](const UHierarchicalInstancedStaticMeshComponent* Palm) { return Palm == Ring; })) OsdsWind::Apply(Pair.Value.Parts[i].Get(), Ring == ShrubRing.Get() ? ShrubReach : Reach, Levels.ViewScale, Mode);
		}
	}
}

void AOsdsTrees::BuildModels(UMaterialInterface* LeafBase, UMaterialInterface* BarkBase, const FLinearColor& BarkMean, const FVector& FadeCentre)
{
	double Lon = 0.0, Lat = 0.0;
	if (const AOsdsWorldStreamer* Stream = Streamer.Get()) Stream->GetFrame().WorldCmToLonLat(FVector::ZeroVector, Lon, Lat);
	const FString Band = OsdsCarlaCatalog::BandAt(Lat, Lon);
	ModelLeafBase = LeafBase;
	ModelBarkBase = BarkBase;
	ModelBarkMean = BarkMean;
	ModelFadeCentre = FadeCentre;
	ModelQueue.Reset();
	// The model rings stand in species order: every broadleaf model, then the conifers.
	for (int32 S = 0; S < 2; ++S)
	{
		// The winter rule: where broadleaves are bare, only bare models stand in for them.
		const TCHAR* Kind = S == 1 ? TEXT("tree_pine") : bLeafOff ? TEXT("tree_bare") : TEXT("tree_leaf");
		for (const int32 Index : OsdsCarlaCatalog::Find(Kind, Band)) ModelQueue.Add({ S, Index });
	}
	if (ModelQueue.IsEmpty() || CVarTreeSteps.GetValueOnGameThread() == 0)
	{
		StepModels(true);
		if (ModelRings.IsEmpty()) ModelLevels = 0;
		return;
	}
	// All of them in one frame held the loading screen for 2.1 of the 3.5 s of its longest frame (Daytona, 2026-12-22):
	// each package was read, and its mesh and materials waited for, on the game thread.
	ModelsLoading = MakeShared<int32>(0);
	ModelsUntil = FPlatformTime::Seconds() + ModelWaitS;
	for (const FModelWanted& Wanted : ModelQueue)
	{
		const FString& Path = OsdsCarlaCatalog::Entries()[Wanted.Index].Path;
		if (Path.EndsWith(TEXT(".glb")) || FSoftObjectPath(Path).ResolveObject()) continue;
		++*ModelsLoading;
		LoadPackageAsync(FPackageName::ObjectPathToPackageName(Path), FLoadPackageAsyncDelegate::CreateLambda(
			[Loading = ModelsLoading, Index = Wanted.Index](const FName&, UPackage*, EAsyncLoadingResult::Type)
		{
			OsdsCarlaCatalog::Mesh(Index); // in memory now: this keeps it
			--*Loading;
		}));
	}
	SetActorTickInterval(0.f); // a model a frame; StepModels sets the usual pace again
}

bool AOsdsTrees::StepModels(bool bAll)
{
	if (ModelQueue.IsEmpty()) return true;
	while (!ModelQueue.IsEmpty())
	{
		const FModelWanted Next = ModelQueue[0];
		if (!bAll)
		{
			const double Now = FPlatformTime::Seconds();
			const int32 Loading = ModelsLoading.IsValid() ? *ModelsLoading : 0;
			if (!MayBuildModel(Loading, false, Now, ModelsUntil)) return false;
			const UStaticMesh* Mesh = OsdsCarlaCatalog::Mesh(Next.Index);
			if (!MayBuildModel(Loading, Mesh && Mesh->IsCompiling(), Now, ModelsUntil)) return false;
		}
		ModelQueue.RemoveAt(0);
		BuildModel(Next.Species, Next.Index);
		AppliedWind = FLinearColor(0.0f, 0.0f, -1.0f, 0.0f); // its new materials need the wind too
		if (!bAll && !ModelQueue.IsEmpty()) return false;
	}
	if (ModelRings.IsEmpty()) ModelLevels = 0;
	SetActorTickInterval(TreeTickS);
	return true;
}

void AOsdsTrees::BuildModel(int32 S, int32 Index)
{
	OSDS_HITCH_SCOPE("tree model");
	UMaterialInterface* const LeafBase = ModelLeafBase;
	UMaterialInterface* const BarkBase = ModelBarkBase;
	const FLinearColor BarkMean = ModelBarkMean;
	const FVector FadeCentre = ModelFadeCentre;
	auto Ratio = [](const FLinearColor& Want, const FLinearColor& Have)
	{
		// At most four times a channel: the oak leaf's picture has next to no blue.
		return FLinearColor(FMath::Clamp(Want.R / FMath::Max(Have.R, 1e-3f), 0.15f, 4.f), FMath::Clamp(Want.G / FMath::Max(Have.G, 1e-3f), 0.15f, 4.f), FMath::Clamp(Want.B / FMath::Max(Have.B, 1e-3f), 0.15f, 4.f));
	};
	const FOsdsCarlaEntry& E = OsdsCarlaCatalog::Entries()[Index];
	UStaticMesh* Mesh = OsdsCarlaCatalog::Mesh(Index);
	if (!Mesh) return;
	const FBox Box = Mesh->GetBoundingBox();
	const FVector Size = Box.GetSize();
	if (Size.GetMin() < 1.0) return;
	UHierarchicalInstancedStaticMeshComponent* Ring = NewObject<UHierarchicalInstancedStaticMeshComponent>(this);
	Ring->SetStaticMesh(Mesh);
	FLinearColor Leaf(0.f, 0.f, 0.f);
	for (const auto& M : E.LeafMaps) if (M.Value.G > Leaf.G) Leaf = M.Value;
	const FLinearColor LeafTo = Ratio(LeafMean[S], Leaf);
	const TArray<FStaticMaterial>& Slots = Mesh->GetStaticMaterials();
	for (int32 i = 0; i < Slots.Num(); ++i)
	{
		UTexture* Colour = nullptr;
		UTexture* Normal = nullptr;
		if (UMaterialInterface* Source = Slots[i].MaterialInterface)
		{
			TArray<FMaterialParameterInfo> Infos;
			TArray<FGuid> Ids;
			Source->GetAllTextureParameterInfo(Infos, Ids);
			for (const FMaterialParameterInfo& Info : Infos)
			{
				UTexture* T = nullptr;
				if (!Source->GetTextureParameterValue(Info, T) || !T) continue;
				if (E.LeafMaps.Contains(T->GetName()) || E.BarkMaps.Contains(T->GetName())) Colour = T;
				else if (T->GetName().EndsWith(TEXT("_n"))) Normal = T;
			}
		}
		const bool bLeaf = Colour && E.LeafMaps.Contains(Colour->GetName());
		UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(bLeaf ? LeafBase : BarkBase, this);
		if (bLeaf)
		{
			M->SetTextureParameterValue(TEXT("Foliage"), Colour);
			M->SetVectorParameterValue(TEXT("Tint"), LeafTo);
			M->SetVectorParameterValue(TEXT("Mean"), LeafMean[S]);
		}
		else
		{
			if (Colour) M->SetTextureParameterValue(TEXT("Bark"), Colour);
			if (Normal) M->SetTextureParameterValue(TEXT("BarkNormal"), Normal);
			M->SetVectorParameterValue(TEXT("Tint"), Colour ? Ratio(BarkMean, E.BarkMaps[Colour->GetName()]) : BarkMean);
		}
		const FVector Centre = FadeCentre * Size; // FadeCentre: shares of our one-metre tree
		M->SetVectorParameterValue(TEXT("FadeCentre"), FLinearColor(Centre.X, Centre.Y, Centre.Z, 0.f));
		// The crown: the model's box above its lowest fifth.
		const FVector Mid(Box.GetCenter().X, Box.GetCenter().Y, Box.Min.Z + 0.6 * Size.Z), Half(0.5 * Size.X, 0.5 * Size.Y, 0.4 * Size.Z);
		M->SetVectorParameterValue(TEXT("CrownCentre"), FLinearColor(Mid.X, Mid.Y, Mid.Z, 0.f));
		M->SetVectorParameterValue(TEXT("CrownRadii"), FLinearColor(Half.X, Half.Y, Half.Z, 0.f));
		Materials.Add(M);
		Ring->SetMaterial(i, M);
	}
	if (E.Lod > 0)
	{
		// A least level, not a forced one: forcing it turns off the distance cull, and every ash of nine tiles
		// was drawn (2026-12-20: +60 ms a frame at a 30 W cap). The scale keeps the last level, a flat picture, away.
		Ring->bOverrideMinLOD = true;
		Ring->MinLOD = E.Lod;
		Ring->SetLODDistanceScale(10.f);
	}
	Ring->NumCustomDataFloats = 3;
	Ring->SetMobility(EComponentMobility::Movable);
	Ring->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Ring->SetupAttachment(RootComponent);
	// The GPU measures its draw distance from the model's own middle, the fade from our tree's: spare for the difference.
	ApplyDraw(Ring, LevelDraw(ModelLevels - 1, ModelLevels, Levels));
	KeepMaterials(Ring);
	SetUpWind(Ring, S == 1 ? 1 : 0, static_cast<float>(Size.Z));
	Ring->SetCastShadow(true);
	Ring->bAffectDistanceFieldLighting = false;
	Ring->SetVisibleInRayTracing(false); // up to a million triangles a model, at every distance (culling does not reach the ray tracing scene)
	Ring->RegisterComponent();
	ModelRings.Add(Ring);
	Models[S].Add({ Size / 100.0 });
	UE_LOG(LogOsdsTrees, Display, TEXT("Near tree model %s (%s), %.1f x %.1f x %.1f m"), *E.Key, S == 1 ? TEXT("conifer") : bLeafOff ? TEXT("bare broadleaf") : TEXT("broadleaf"), Size.X / 100.0, Size.Y / 100.0, Size.Z / 100.0);
}

AOsdsTrees::FLevelFade AOsdsTrees::LevelFade(float SwitchCm, float BandCm, bool bWhole)
{
	if (!bWhole) return { SwitchCm, BandCm, SwitchCm, BandCm };
	const float Half = 0.5f * BandCm;
	return { SwitchCm - Half, Half, SwitchCm + Half, Half };
}

AOsdsTrees::FLevels AOsdsTrees::MakeLevels(float Detail, float ViewScale, float SlackM, float OutM, bool bWhole, bool bSticky, bool bOne)
{
	FLevels L;
	L.bWhole = bWhole;
	L.bOne = bOne;
	bSticky |= bOne; // one shape is sticky: the fade ends at the engine's cut, and trees that stay are not rebuilt
	if (bOne) SlackM = 0.f; // nothing to change back to: no kept eye
	L.bSticky = bSticky;
	L.ViewScale = FMath::Max(ViewScale, 0.05f);
	L.SlackCm = bSticky ? 100.f * FMath::Clamp(SlackM, 0.f, 20.f) : 0.f;
	L.OutCm = bSticky ? 100.f * FMath::Clamp(OutM, 0.f, 20.f) : 0.f;
	L.Detail = Detail;
	// The lower presets change nearer (they drew their models to 32 and 21 m until now): fewer models to draw.
	const float Preset = bSticky ? FMath::Clamp(L.ViewScale / 0.85f, 0.5f, 1.f) : 1.f;
	for (int32 i = 0; i < 2; ++i)
	{
		L.SwitchCm[i] = Preset * (LodSwitchCm[i] * FMath::Clamp(Detail, 0.3f, 1.5f) + L.OutCm);
		L.BandCm[i] = LodBandCm[i] + (bSticky ? 200.f : 0.f); // a change takes a little longer (estimate)
	}
	return L;
}

AOsdsTrees::FLevelDraw AOsdsTrees::LevelDraw(int32 Level, int32 InPlaceOf, const FLevels& L)
{
	const bool bModel = InPlaceOf > 0;
	FLevelDraw D;
	if (L.bOne && !bModel)
	{
		FarEnd(D, 60000.f, 55000.f, 5000.f, L); // whole from the camera to the far end
		return D;
	}
	// The engine multiplies its distances by the view distance setting and the materials know nothing of it: the near
	// model was cut off before the far one had come (see-through from 42 to 46 m at High, no tree at all from 32 to 42 m at Medium).
	const float Engine = L.bSticky ? 1.f / L.ViewScale : 1.f;
	// The engine measures from the camera, the fade from the kept eye, up to SlackCm away.
	const float Spare = L.SlackCm + (bModel ? 300.f : 50.f);
	if (Level > 0 && !bModel)
	{
		const FLevelFade In = LevelFade(L.SwitchCm[Level - 1], L.BandCm[Level - 1], L.bWhole);
		D.FadeIn = In.InAt;
		D.BandIn = In.InBand;
		D.EngineFrom = FMath::FloorToInt(FMath::Max(0.f, L.SwitchCm[Level - 1] - L.BandCm[Level - 1] - Spare) * Engine);
	}
	if (Level < 2)
	{
		const FLevelFade Out = LevelFade(L.SwitchCm[Level], L.BandCm[Level], L.bWhole);
		D.FadeOut = Out.OutAt;
		D.BandOut = Out.OutBand;
		D.EngineTo = FMath::CeilToInt((L.SwitchCm[Level] + L.BandCm[Level] + Spare) * Engine);
	}
	else FarEnd(D, 60000.f, 55000.f, 5000.f, L);
	return D;
}

AOsdsTrees::FLevelDraw AOsdsTrees::ShrubDraw(const FLevels& L)
{
	FLevelDraw D;
	FLevels Own = L;
	Own.SlackCm = 0.f; // shrubs have one level: nothing to change back to, so no kept eye
	FarEnd(D, 45000.f, 40000.f, 5000.f, Own);
	return D;
}

void AOsdsTrees::FarEnd(FLevelDraw& D, float EngineCm, float OldFadeCm, float OldBandCm, const FLevels& L)
{
	D.EngineTo = FMath::RoundToInt(EngineCm);
	D.FadeOut = OldFadeCm;
	D.BandOut = OldBandCm;
	if (!L.bSticky) return;
	// The far end follows the view distance setting (its cost does): the fade ends just before the engine's cut, and is
	// short, so that few trees stand half drawn at any time.
	D.BandOut = FarBandCm;
	D.FadeOut = EngineCm * L.ViewScale - L.SlackCm - 50.f - FarBandCm;
}

FVector AOsdsTrees::FollowEye(const FVector& Kept, const FVector& Moved, double SlackCm)
{
	if (SlackCm <= 0.0) return FVector::ZeroVector;
	if (Moved.SizeSquared() > FMath::Square(3000.0)) return Kept;
	return (Kept - Moved).GetClampedToMaxSize(SlackCm);
}

void AOsdsTrees::KeepEye(UWorld* World, ELevelTick, float)
{
	if (World != GetWorld() || Levels.SlackCm <= 0.f || KeptMaterials.IsEmpty()) return;
	const APlayerController* Player = World->GetFirstPlayerController();
	if (!Player || !Player->PlayerCameraManager) return;
	MoveEye(Player->PlayerCameraManager->GetCameraLocation());
}

void AOsdsTrees::MoveEye(const FVector& Eye)
{
	KeptEye = FollowEye(KeptEye, Eye - LastEye, Levels.SlackCm);
	LastEye = Eye;
	// On a straight road the kept eye trails the camera by the same vector: nothing to send. In a bend it turns: a new
	// value for every material only each 25 cm (a 24th of a change's depth at most), inside LevelDraw's spare.
	if (FVector::DistSquared(KeptEye, SentEye) < FMath::Square(25.0)) return;
	SentEye = KeptEye;
	for (UMaterialInstanceDynamic* M : KeptMaterials) M->SetVectorParameterValue(TEXT("KeptEye"), FLinearColor(KeptEye.X, KeptEye.Y, KeptEye.Z, 0.f));
}

void AOsdsTrees::KeepMaterials(UHierarchicalInstancedStaticMeshComponent* Ring)
{
	for (int32 i = 0; i < Ring->GetNumMaterials(); ++i)
	{
		UMaterialInstanceDynamic* M = Cast<UMaterialInstanceDynamic>(Ring->GetMaterial(i));
		if (!M) continue;
		KeptMaterials.AddUnique(M);
		M->SetVectorParameterValue(TEXT("KeptEye"), FLinearColor(SentEye.X, SentEye.Y, SentEye.Z, 0.f));
	}
}

void AOsdsTrees::ApplyDraw(UHierarchicalInstancedStaticMeshComponent* Ring, const FLevelDraw& Draw)
{
	Ring->InstanceMinDrawDistance = Draw.EngineFrom;
	Ring->SetCullDistances(Draw.EngineTo, Draw.EngineTo);
	for (int32 i = 0; i < Ring->GetNumMaterials(); ++i)
	{
		UMaterialInstanceDynamic* M = Cast<UMaterialInstanceDynamic>(Ring->GetMaterial(i));
		if (!M) continue;
		M->SetScalarParameterValue(TEXT("FadeIn"), Draw.FadeIn);
		M->SetScalarParameterValue(TEXT("BandIn"), Draw.BandIn);
		M->SetScalarParameterValue(TEXT("FadeOut"), Draw.FadeOut);
		M->SetScalarParameterValue(TEXT("BandOut"), Draw.BandOut);
	}
}

void AOsdsTrees::FollowViewScale()
{
	const float Scale = FMath::Max(ViewScaleNow(), 0.05f);
	if (!Levels.bSticky || FMath::IsNearlyEqual(Scale, Levels.ViewScale, 0.001f)) return;
	Levels = MakeLevels(Levels.Detail, Scale, 0.01f * Levels.SlackCm, 0.01f * Levels.OutCm, Levels.bWhole, true, Levels.bOne);
	for (int32 i = 0; i < Rings.Num(); ++i) if (Rings[i]) ApplyDraw(Rings[i], LevelDraw(i % 3, 0, Levels));
	for (UHierarchicalInstancedStaticMeshComponent* Ring : ModelRings) ApplyDraw(Ring, LevelDraw(ModelLevels - 1, ModelLevels, Levels));
	for (UHierarchicalInstancedStaticMeshComponent* Ring : ShadowRings) Ring->SetCullDistances(NearShadowTo(Levels), NearShadowTo(Levels));
	if (ShrubRing) ApplyDraw(ShrubRing, ShrubDraw(Levels));
	AppliedWindKey = -1; // the wind's reach follows the setting too (ApplyWind)
	// The tiles' copies share the rings' materials; their distances are their own.
	for (TPair<FIntPoint, FTileTrees>& Pair : TileTrees)
	{
		for (int32 i = 0; i < Pair.Value.Parts.Num(); ++i)
		{
			UHierarchicalInstancedStaticMeshComponent* Part = Pair.Value.Parts[i].Get();
			const UHierarchicalInstancedStaticMeshComponent* Ring = Pair.Value.PartRings[i].Get();
			if (!Part || !Ring) continue;
			const bool bFrom = Part->InstanceMinDrawDistance != Ring->InstanceMinDrawDistance;
			Part->InstanceMinDrawDistance = Ring->InstanceMinDrawDistance;
			Part->SetCullDistances(Ring->InstanceStartCullDistance, Ring->InstanceEndCullDistance);
			if (bFrom) Part->MarkRenderStateDirty();
		}
	}
}

bool AOsdsTrees::SameTrees(const TArray<FTransform>& A, const TArray<FTransform>& B)
{
	if (A.Num() != B.Num()) return false;
	for (int32 i = 0; i < A.Num(); ++i) if (!A[i].Equals(B[i], 0.05)) return false;
	return true;
}

bool AOsdsTrees::SameTrees(const FTileTrees& A, const FTileTrees& B)
{
	auto SameColours = [](const TArray<float>& X, const TArray<float>& Y)
	{
		if (X.Num() != Y.Num()) return false;
		for (int32 i = 0; i < X.Num(); ++i) if (!FMath::IsNearlyEqual(X[i], Y[i], 0.02f)) return false;
		return true;
	};
	if (A.Palms.Num() != B.Palms.Num() || A.Models.Num() != B.Models.Num() || !SameTrees(A.Shrubs, B.Shrubs)) return false;
	for (int32 i = 0; i < RingCount; ++i) if (!SameTrees(A.Lists[i], B.Lists[i]) || !SameColours(A.Colours[i], B.Colours[i])) return false;
	for (int32 i = 0; i < A.Palms.Num(); ++i) if (!SameTrees(A.Palms[i], B.Palms[i])) return false;
	for (int32 i = 0; i < A.Models.Num(); ++i) if (!SameTrees(A.Models[i], B.Models[i]) || !SameColours(A.ModelColours[i], B.ModelColours[i])) return false;
	return true;
}

int32 AOsdsTrees::PickModel(const TArray<FTreeModel>& From, double LongM, double ShortM, double HeightM, uint32 Hash, FVector& OutScale)
{
	TArray<int32, TInlineAllocator<8>> Fits;
	auto Scale = [&](const FTreeModel& M) -> FVector
	{
		const double Up = HeightM / FMath::Max(M.SizeM.Z, 0.1);
		auto Across = [&](double Want, double Own) { return FMath::Clamp(Want / FMath::Max(Own, 0.1), Up / ModelStretchMax, Up * ModelStretchMax); };
		return FVector(Across(LongM, M.SizeM.X), Across(ShortM, M.SizeM.Y), Up);
	};
	for (int32 i = 0; i < From.Num(); ++i)
	{
		const FVector S = Scale(From[i]);
		const double WideX = S.X * From[i].SizeM.X / FMath::Max(LongM, 0.1), WideY = S.Y * From[i].SizeM.Y / FMath::Max(ShortM, 0.1);
		if (FMath::Max(WideX, WideY) <= ModelWidenMax && FMath::Min(WideX, WideY) >= 1.0 / ModelWidenMax) Fits.Add(i);
	}
	if (Fits.IsEmpty()) return INDEX_NONE;
	const int32 Pick = Fits[static_cast<int32>((Hash >> 5) % static_cast<uint32>(Fits.Num()))];
	OutScale = Scale(From[Pick]);
	return Pick;
}

TArray<FOsdsTreeRow> AOsdsTrees::WithStreetTrees(const TArray<FOsdsTreeRow>& Measured, const TArray<FOsdsStreetTree>& Streets, double SideM)
{
	constexpr double ApartM = 6.0; // a measured tree this near is the row's own tree, or shades it out (estimate)
	TArray<FOsdsTreeRow> Out = Measured;
	Out.Reserve(Measured.Num() + Streets.Num());
	for (const FOsdsStreetTree& T : Streets)
	{
		if (Out.Num() >= MaxWithStreetTrees) break; // they come biggest street first
		const FVector2D P(T.P.X, T.P.Y);
		if (Measured.ContainsByPredicate([&](const FOsdsTreeRow& M) { return FVector2D::Distance(M.TileUV * SideM, P) < FMath::Max(ApartM, 0.5 * (M.CrownM + T.CrownM)); })) continue;
		FOsdsTreeRow& Row = Out.AddDefaulted_GetRef();
		Row.TileUV = P / SideM;
		Row.HeightM = T.HeightM;
		Row.CrownM = T.CrownM;
		Row.bStreet = true;
	}
	return Out;
}

void AOsdsTrees::PlantTile(const FIntPoint& Id, FTileTrees& Out)
{
	OSDS_HITCH_SCOPE("trees plant");
	AOsdsWorldStreamer* Stream = Streamer.Get();
	const FOsdsWorldFrame& Frame = Stream->GetFrame();
	const double Side = Frame.TileSizeM;
	Out.Palms.SetNum(PalmRings.Num());
	Out.Models.SetNum(ModelRings.Num());
	Out.ModelColours.SetNum(ModelRings.Num());
	auto BlockedByBuilding = [&](const FVector& BaseCm, double RadiusM, double HeightM)
	{
		if (!Stream->IntersectsBuilding(BaseCm, RadiusM, HeightM)) return false;
		++Out.Conflicts;
		return true;
	};
	const AOsdsWorldTile* Tile = Stream->GetTile(Id);
	const TArray<FOsdsTreeRow>* Measured = Canopy.Find(Id);
	if (!Tile || !Measured || !Tile->GetBuild()) return;
	const TArray<FOsdsTreeRow> WithStreets = WithStreetTrees(*Measured, Tile->GetBuild()->StreetTrees, Side);
	const TArray<FOsdsTreeRow>* Rows = &WithStreets;
	const FVector Origin = Tile->GetActorLocation();
	double Lon = 0.0, Lat = 0.0;
	Frame.WorldCmToLonLat(Origin, Lon, Lat);
	const double Conifers = ConiferShare(Lat, Lon, Tile->GetBuild()->MinHeightM);
	const bool bPalms = PalmRings.Num() > 0 && OsdsTileDetail::IsCoconutPalmRegion(Lat, Lon);
	TMap<uint32, bool>* Species = Levels.bSticky ? &KeptSpecies.FindOrAdd(Id) : nullptr;
	FVector Driving;
	const FVector Car = Stream->CurrentFocus(Driving);
	const TArray<FColor>& Mask = Tile->GetBuild()->Mask;

	// Roads keep clear: a coarse grid of the carriageway's centre points and half widths.
	TMultiMap<FIntPoint, FVector3d> RoadCells;
	for (const FOsdsRibbon& Ribbon : Tile->GetBuild()->Roads.Ribbons)
	{
		for (const FOsdsRibbonStation& St : Ribbon.St)
		{
			RoadCells.Add(FIntPoint(FMath::FloorToInt(St.C.X / 20.0), FMath::FloorToInt(St.C.Y / 20.0)), FVector3d(St.C.X, St.C.Y, St.HalfW));
		}
	}
	// Each crown's colour in the aerial photograph (the middle of the crown, its sunlit top),
	// and the tile's crowns as a whole: a crown takes its difference from the tile's (the
	// photograph's own exposure and white balance cancel out) and half the tile's hue against
	// the species' leaf colour (dry olive crowns in the west, blue-green in the north woods).
	TArray<FLinearColor> Seen;
	Seen.Init(FLinearColor::Transparent, Rows->Num());
	FLinearColor TileHue = FLinearColor::White;
	if (bCrownLook)
	{
		const TSharedPtr<const FOsdsAerialImage, ESPMode::ThreadSafe> Photo = OsdsAerialCache::Find(Tile->GetBuild()->AerialKey);
		Out.bPhoto = Photo.IsValid();
		if (Photo.IsValid() && Photo->Width > 0 && Photo->Pixels.Num() == Photo->Width * Photo->Height)
		{
			const FIntPoint Z14 = OsdsGeo::AerialTileOf(Id);
			const FVector2D CellUnit(Id.X - Z14.X * 4, Id.Y - Z14.Y * 4);
			const double PxM = Side * 4.0 / Photo->Width;
			TArray<float> Rs, Gs, Bs;
			for (int32 r = 0; r < Rows->Num(); ++r)
			{
				const FOsdsTreeRow& Row = (*Rows)[r];
				const FOsdsCrownFit Fit = FitCrown(Row);
				const FVector2D Mid = Row.TileUV * Side + Fit.OffsetM;
				const double Reach = FMath::Max(0.25 * FMath::Min(Fit.LongM, Fit.ShortM), 0.6 * PxM);
				const int32 Cx = FMath::FloorToInt((Mid.X / Side + CellUnit.X) / 4.0 * Photo->Width);
				const int32 Cy = FMath::FloorToInt((Mid.Y / Side + CellUnit.Y) / 4.0 * Photo->Height);
				const int32 Rp = FMath::Clamp(FMath::FloorToInt(Reach / PxM), 0, 6);
				FLinearColor Sum(0, 0, 0, 0);
				int32 N = 0;
				for (int32 dy = -Rp; dy <= Rp; ++dy)
				for (int32 dx = -Rp; dx <= Rp; ++dx)
				{
					if (dx * dx + dy * dy > Rp * Rp) continue;
					const int32 X = Cx + dx, Y = Cy + dy;
					if (X < 0 || Y < 0 || X >= Photo->Width || Y >= Photo->Height) continue;
					Sum += FLinearColor::FromSRGBColor(Photo->Pixels[Y * Photo->Width + X]);
					++N;
				}
				if (N == 0) continue;
				const FLinearColor C = Sum / static_cast<float>(N);
				// Leaves only: roofs, roads and bare ground under a mapped crown (the canopy map is
				// from another year than the photograph) and deep shadow say nothing about them.
				if (C.G < 0.85f * FMath::Max(C.R, C.B) || C.G < 0.008f) continue;
				Seen[r] = FLinearColor(C.R, C.G, C.B, 1.f);
				Rs.Add(C.R); Gs.Add(C.G); Bs.Add(C.B);
			}
			if (Rs.Num() >= 8)
			{
				Rs.Sort(); Gs.Sort(); Bs.Sort();
				const FLinearColor Median(Rs[Rs.Num() / 2], Gs[Gs.Num() / 2], Bs[Bs.Num() / 2], 1.f);
				for (FLinearColor& S : Seen) if (S.A > 0.f) S = FLinearColor(S.R / FMath::Max(Median.R, 1e-4f), S.G / FMath::Max(Median.G, 1e-4f), S.B / FMath::Max(Median.B, 1e-4f), 1.f);
				// The tile's hue (chroma at equal brightness) against the broadleaf leaf colour's.
				auto Chroma = [](const FLinearColor& C) { const float L = FMath::Max(0.2126f * C.R + 0.7152f * C.G + 0.0722f * C.B, 1e-4f); return FLinearColor(C.R / L, C.G / L, C.B / L, 1.f); };
				const FLinearColor Want = Chroma(Median), Have = Chroma(LeafMean[0]);
				TileHue = FLinearColor(
					FMath::Clamp(FMath::Sqrt(Want.R / FMath::Max(Have.R, 1e-3f)), 0.8f, 1.25f),
					FMath::Clamp(FMath::Sqrt(Want.G / FMath::Max(Have.G, 1e-3f)), 0.8f, 1.25f),
					FMath::Clamp(FMath::Sqrt(Want.B / FMath::Max(Have.B, 1e-3f)), 0.8f, 1.25f), 1.f);
			}
			else
			{
				for (FLinearColor& S : Seen) S = FLinearColor::Transparent;
			}
		}
	}
	const OsdsLots::FTrunkRoom SenseRoom(*Tile->GetBuild());
	for (int32 RowIndex = 0; RowIndex < Rows->Num(); ++RowIndex)
	{
		const FOsdsTreeRow& Row = (*Rows)[RowIndex];
		// A segmented crown stands at its own middle (its top is where the canopy is highest,
		// which for a one-sided or leaning crown is off the middle), turned to its long axis.
		const FOsdsCrownFit Fit = FitCrown(Row);
		FVector2D Local = Row.TileUV * Side + Fit.OffsetM;
		// World Sense stood its fences and sheds before the canopy map was read: the trunk steps aside (a street tree knew of them).
		if (!Row.bStreet)
		{
			FVector2d Trunk(Local.X, Local.Y);
			const int32 Way = SenseRoom.Clear(Trunk);
			if (Way < 0) { ++Out.SenseSkipped; continue; }
			if (Way > 0) { ++Out.SenseMoved; Local = FVector2D(Trunk.X, Trunk.Y); }
		}
		const double Clear = FMath::Max(1.5, Row.CrownM * 0.3);
		bool bOnRoad = false;
		const FIntPoint Cell(FMath::FloorToInt(Local.X / 20.0), FMath::FloorToInt(Local.Y / 20.0));
		// (A street tree belongs 1.4 m from the lanes, behind the kerb: CanStandAt below is its test.)
		for (int32 dx = -1; dx <= 1 && !bOnRoad && !Row.bStreet; ++dx)
		for (int32 dy = -1; dy <= 1 && !bOnRoad; ++dy)
		{
			TArray<FVector3d> Points;
			RoadCells.MultiFind(Cell + FIntPoint(dx, dy), Points);
			for (const FVector3d& P : Points)
			{
				if (FVector2D::Distance(Local, FVector2D(P.X, P.Y)) < P.Z + Clear) { bOnRoad = true; break; }
			}
		}
		// The grid knows station centres only: junction pads and a ribbon's wide ends are asked of the network.
		if (bOnRoad || !Tile->GetBuild()->Roads.CanStandAt(FVector2d(Local.X, Local.Y), 1.0, false)) continue;
		FVector At = Origin + FVector(Local.X * 100.0, Local.Y * 100.0, 0.0);
		double Z = 0.0;
		if (!Stream->SurfaceHeightAt(At, Z)) continue;
		At.Z = Z - 10.0;
		const uint32 H = Hash2(FMath::RoundToInt(Local.X * 10.0) + Id.X * 7919, FMath::RoundToInt(Local.Y * 10.0) + Id.Y * 104729);
		if (bPalms)
		{
			// Lawns and parks have the tile's own palms; elsewhere half the crowns are coconut palms
			// (variants 8.7 to 15.3 m tall: the nearest to the measured height, scaled to it).
			const int32 MaskSize = OsdsGroundMask::Size;
			const int32 Mx = FMath::Clamp(FMath::FloorToInt(Local.X / Side * MaskSize), 0, MaskSize - 1);
			const int32 My = FMath::Clamp(FMath::FloorToInt(Local.Y / Side * MaskSize), 0, MaskSize - 1);
			if (Mask.Num() == MaskSize * MaskSize && LeavesToPalms(Row, Mask[My * MaskSize + Mx])) continue;
			if ((H >> 7) % 2 == 0)
			{
				const int32 Variants = PalmRings.Num();
				const int32 V = FMath::Clamp(FMath::RoundToInt((Row.HeightM - 8.0) / 8.0 * Variants - 0.5), 0, Variants - 1);
				const double Nominal = 8.0 + 8.0 * (V + 0.5) / Variants;
				const double Scale = FMath::Clamp(Row.HeightM / Nominal, 0.6, 1.5);
				const OsdsTileDetail::FPalmDimensions Space = OsdsTileDetail::PalmDimensions(V, Scale);
				if (!Stream->IntersectsBuilding(At, Space.RadiusM, Space.HeightM))
				{
					Out.Palms[V].Add(FTransform(FRotator(0.0, (H >> 10) % 360, 0.0), At - Origin, FVector(Scale)));
					++Out.Placed;
					continue;
				}
				// A broadleaf can fit the measured spot when the palm's lean and span cannot.
			}
		}
		// The species from the aerial reading: the region gives the share of conifers, and each
		// crown's own look moves its odds. Conifer crowns photograph darker than broadleaf ones
		// (needles, deep self-shadowed crowns) and stand taller for their width, so a crown darker
		// than the tile's median, or slender for its measured height, leans pine; a bright, wide
		// crown leans broadleaf. Without a photograph or a measured shape, the share alone decides.
		double PineShare = Conifers;
		if (PineShare > 0.0 && PineShare < 1.0)
		{
			double Logit = FMath::Loge(FMath::Clamp(PineShare, 0.02, 0.98) / (1.0 - FMath::Clamp(PineShare, 0.02, 0.98)));
			const FLinearColor& Look = Seen.IsValidIndex(RowIndex) ? Seen[RowIndex] : FLinearColor::Transparent;
			if (Look.A > 0.f)
			{
				const double Luma = FMath::Max(0.2126 * Look.R + 0.7152 * Look.G + 0.0722 * Look.B, 0.05);
				Logit -= 3.0 * FMath::Clamp(FMath::Loge(Luma), -1.0, 1.0);
			}
			if (Row.bShape && Fit.LongM > 0.5)
			{
				Logit += 1.5 * FMath::Clamp(FMath::Loge(Row.HeightM / FMath::Max(Fit.LongM, 1.0) / 1.6), -1.0, 1.0);
			}
			PineShare = 1.0 / (1.0 + FMath::Exp(-Logit));
		}
		bool bPine = !bPalms && !Row.bStreet && (H % 1000) < PineShare * 1000.0;
		// A photograph that comes later may colour a tree near the car, not turn an oak into a pine before the driver's eyes.
		if (Species && !bPalms && !Row.bStreet)
		{
			bool& bKept = Species->FindOrAdd(H, bPine);
			if (TakesNewSpecies(Out.bPhoto, Stream->IsStartPending(), FVector::Dist2D(At, Car))) bKept = bPine;
			bPine = bKept;
		}
		const int32 FirstRing = ((bPine ? CrownShapes : 0) + static_cast<int32>((H >> 13) % CrownShapes)) * 3;
		// A conifer's crown is narrower than the canopy peak's footprint suggests; a segmented
		// crown is its own measured width (a conifer's mesh a little inside it).
		const double Narrow = Row.bShape ? (bPine ? 0.85 : 1.0) : (bPine ? 0.75 : 1.0);
		double Long = FMath::Clamp(Fit.LongM * Narrow, 1.5, Row.HeightM * 0.95);
		double Short = FMath::Clamp(Fit.ShortM * Narrow, 1.5, Row.HeightM * 0.95);
		// The leaf cards extend a little outside their nominal one-metre crown.
		const double RadiusM = 0.65 * FMath::Max(Long, Short);
		const double HeightM = 1.05 * Row.HeightM;
		if (Stream->IntersectsBuilding(At, RadiusM, HeightM))
		{
			// Keep a smaller crown in a tight verge when it still has enough clear space.
			constexpr double Trim = 0.6;
			if (BlockedByBuilding(At, RadiusM * Trim, HeightM)) continue;
			Long *= Trim;
			Short *= Trim;
			++Out.Trimmed;
		}
		// A round crown (within 15 %) keeps a random turn, so the meshes do not all face one way.
		const double Yaw = Row.bShape && Fit.LongM > 1.15 * Fit.ShortM ? Fit.YawDeg : (H >> 10) % 360;
		const FTransform Xf(FRotator(0.0, Yaw, 0.0), At - Origin, FVector(Long, Short, Row.HeightM));
		// The crown's colour: its own difference from the tile's crowns in the photograph (softened
		// to 70 %, at most -30 %/+35 % a channel), the tile's hue, and a jitter of its own: hue
		// +-8 % (red against blue) and brightness +-15 %.
		// A bare broadleaf takes nothing from the (summer) aerial photograph's green.
		const bool bBare = bLeafOff && !bPine;
		FLinearColor Own = bBare ? FLinearColor::White : TileHue;
		if (!bBare && Seen[RowIndex].A > 0.f)
		{
			const FLinearColor& S = Seen[RowIndex];
			Own *= FLinearColor(FMath::Clamp(FMath::Pow(S.R, 0.7f), 0.7f, 1.35f), FMath::Clamp(FMath::Pow(S.G, 0.7f), 0.7f, 1.35f), FMath::Clamp(FMath::Pow(S.B, 0.7f), 0.7f, 1.35f), 1.f);
		}
		const float HueJ = ((H >> 16) & 255) / 255.f * 2.f - 1.f, LumJ = ((H >> 24) & 255) / 255.f * 2.f - 1.f;
		Own *= FLinearColor(1.f + 0.08f * HueJ, 1.f, 1.f - 0.08f * HueJ, 1.f) * (1.f + 0.15f * LumJ);
		// The near tree as a CARLA model that fits it; the levels past it are our own.
		int32 FirstLevel = Levels.bOne ? 2 : 0;
		if (ModelLevels > 0)
		{
			const int32 S = bPine ? 1 : 0;
			FVector Scale;
			const int32 Model = PickModel(Models[S], Long, Short, Row.HeightM, H, Scale);
			// A model a little wider than the measured crown must clear the buildings too.
			if (Model != INDEX_NONE && !Stream->IntersectsBuilding(At, 0.5 * FMath::Max(Scale.X * Models[S][Model].SizeM.X, Scale.Y * Models[S][Model].SizeM.Y), HeightM))
			{
				const int32 Ring = (S == 1 ? Models[0].Num() : 0) + Model;
				Out.Models[Ring].Add(FTransform(FRotator(0.0, Yaw, 0.0), At - Origin, Scale));
				Out.ModelColours[Ring].Append({ Own.R, Own.G, Own.B });
				++Out.Modelled;
				FirstLevel = ModelLevels;
			}
		}
		for (int32 Level = FirstLevel; Level < 3; ++Level)
		{
			Out.Lists[FirstRing + Level].Add(Xf);
			Out.Colours[FirstRing + Level].Append({ Own.R, Own.G, Own.B });
		}
		// Trunk about a sixtieth of the height across (Grove.gd row[4]), 8 to 45 cm radius.
		Out.Feet.Add(FVector4(At.X - Origin.X, At.Y - Origin.Y, At.Z - Origin.Z, FMath::Clamp(Row.HeightM * 100.0 / 120.0, 8.0, 45.0)));
		++Out.Placed;
	}
}

// Shrubs: each 34 m cell of the zoom-12 shrub map holds its cover fraction of crowns of its
// height (crown about 2.2 times as wide as tall), at most sixteen drawn per cell.
void AOsdsTrees::PlantShrubs(const FIntPoint& Id, FTileTrees& Out)
{
	OSDS_HITCH_SCOPE("trees plant shrubs");
	AOsdsWorldStreamer* Stream = Streamer.Get();
	const double Side = Stream->GetFrame().TileSizeM;
	const AOsdsWorldTile* Tile = Stream->GetTile(Id);
	const TArray<FColor>* Mask = ShrubMasks.Find(FIntPoint(Id.X >> 4, Id.Y >> 4));
	if (!Tile || !Tile->GetBuild() || !Mask || Mask->Num() != 256 * 256) return;
	Out.bShrubs = true;
	const FVector Origin = Tile->GetActorLocation();
	const double Px = Side / 16.0;
	TMultiMap<FIntPoint, FVector3d> RoadCells;
	for (const FOsdsRibbon& Ribbon : Tile->GetBuild()->Roads.Ribbons)
		for (const FOsdsRibbonStation& St : Ribbon.St)
			RoadCells.Add(FIntPoint(FMath::FloorToInt(St.C.X / 20.0), FMath::FloorToInt(St.C.Y / 20.0)), FVector3d(St.C.X, St.C.Y, St.HalfW));
	for (int32 j = 0; j < 16; ++j)
	for (int32 i = 0; i < 16; ++i)
	{
		const FColor C = (*Mask)[((Id.Y & 15) * 16 + j) * 256 + (Id.X & 15) * 16 + i];
		const double Cover = C.R / 100.0, HeightM = C.G / 100.0;
		if (Cover <= 0.03 || HeightM < 0.08) continue;
		const double Crown = FMath::Clamp(HeightM * 2.2, 0.5, 3.0);
		const int32 Count = FMath::Min(16, FMath::RoundToInt(Cover * Px * Px / (Crown * Crown) * 0.15));
		for (int32 n = 0; n < Count; ++n)
		{
			const uint32 H = Hash2(Id.X * 4099 + i * 131 + n, Id.Y * 7919 + j * 197 + n * 31);
			const FVector2D Local((i + (H & 1023) / 1024.0) * Px, (j + ((H >> 10) & 1023) / 1024.0) * Px);
			bool bOnRoad = false;
			const FIntPoint Cell(FMath::FloorToInt(Local.X / 20.0), FMath::FloorToInt(Local.Y / 20.0));
			for (int32 dx = -1; dx <= 1 && !bOnRoad; ++dx)
			for (int32 dy = -1; dy <= 1 && !bOnRoad; ++dy)
			{
				TArray<FVector3d> Points;
				RoadCells.MultiFind(Cell + FIntPoint(dx, dy), Points);
				for (const FVector3d& P : Points) if (FVector2D::Distance(Local, FVector2D(P.X, P.Y)) < P.Z + 2.0) { bOnRoad = true; break; }
			}
			if (bOnRoad) continue;
			FVector At = Origin + FVector(Local.X * 100.0, Local.Y * 100.0, 0.0);
			double Z = 0.0;
			if (!Stream->SurfaceHeightAt(At, Z)) continue;
			At.Z = Z - 5.0;
			const double Vary = 0.7 + ((H >> 20) & 255) / 255.0 * 0.6;
			if (Stream->IntersectsBuilding(At, 0.65 * Crown * Vary, 1.4 * HeightM * Vary)) { ++Out.Conflicts; continue; }
			Out.Shrubs.Add(FTransform(FRotator(0.0, (H >> 3) % 360, 0.0), At - Origin, FVector(Crown * Vary, Crown * Vary, HeightM * Vary * 1.3)));
		}
	}
}

void AOsdsTrees::DropTileComponents(FTileTrees& Trees)
{
	OSDS_HITCH_SCOPE("trees drop");
	for (const TWeakObjectPtr<UHierarchicalInstancedStaticMeshComponent>& Part : Trees.Parts)
	{
		if (UHierarchicalInstancedStaticMeshComponent* Component = Part.Get()) Component->DestroyComponent();
	}
	Trees.Parts.Reset();
	Trees.PartRings.Reset();
	Trees.bInstalled = false;
}

void AOsdsTrees::AddPart(FTileTrees& Trees, const FVector& Origin, UHierarchicalInstancedStaticMeshComponent* Ring, const TArray<FTransform>& List, const TArray<float>* Colours)
{
	// A copy of the ring (its mesh, materials, draw distances, shadows and collision), at the tile's
	// corner, with the tile's instances. Its cluster tree is built now, not on a worker: an async build
	// draws nothing until it finishes (one frame of bare hills, Tail of the Dragon pre-flight 2026-11-13).
	if (!Ring || List.Num() == 0) return;
	UHierarchicalInstancedStaticMeshComponent* Part = NewObject<UHierarchicalInstancedStaticMeshComponent>(this, NAME_None, RF_Transient, Ring);
	Part->ClearInstances();
	Part->SetupAttachment(RootComponent);
	Part->RegisterComponent();
	Part->SetWorldLocation(Origin);
	Part->AddInstances(List, false, false, false);
	if (Colours && Part->NumCustomDataFloats == 3 && Colours->Num() == 3 * List.Num())
	{
		// One instance at a time: the hierarchical component's own SetCustomData keeps its
		// instance order (it hides the engine's range form).
		for (int32 n = 0; n < List.Num(); ++n)
		{
			Part->SetCustomData(n, TArrayView<const float>(Colours->GetData() + 3 * n, 3), false);
		}
	}
	Part->BuildTreeIfOutdated(false, true);
	Trees.Parts.Add(Part);
	Trees.PartRings.Add(Ring);
}

void AOsdsTrees::InstallTile(FTileTrees& Trees, const FVector& Origin)
{
	OSDS_HITCH_SCOPE("trees install");
	DropTileComponents(Trees);
	auto Add = [&](UHierarchicalInstancedStaticMeshComponent* Ring, const TArray<FTransform>& List, const TArray<float>* Colours) { AddPart(Trees, Origin, Ring, List, Colours); };
	for (int32 i = 0; i < RingCount && i < Rings.Num(); ++i) Add(Rings[i], Trees.Lists[i], &Trees.Colours[i]);
	for (int32 i = 0; i < ShadowRings.Num(); ++i) Add(ShadowRings[i], Trees.Lists[3 * i + 2], nullptr);
	for (int32 i = 0; i < ModelRings.Num() && i < Trees.Models.Num(); ++i) Add(ModelRings[i], Trees.Models[i], &Trees.ModelColours[i]);
	for (int32 i = 0; i < PalmRings.Num() && i < Trees.Palms.Num(); ++i) Add(PalmRings[i], Trees.Palms[i], nullptr);
	Add(ShrubRing, Trees.Shrubs, nullptr);
	Trees.bInstalled = true;
	Trees.InstalledAt = Origin;
	Trees.InstalledShrubs = Trees.Shrubs.Num();
}

void AOsdsTrees::Refresh()
{
	OSDS_HITCH_SCOPE("trees refresh");
	AOsdsWorldStreamer* Stream = Streamer.Get();
	if (!Stream || Rings.Num() != RingCount) return;
	const double StartS = FPlatformTime::Seconds();
	// The palm variants the tiles plant on lawns, for the measured trees where palms grow.
	if (PalmRings.Num() == 0 && Stream->Resources && Stream->Resources->PalmMeshes.Num() > 0)
	{
		for (UStaticMesh* Palm : Stream->Resources->PalmMeshes)
		{
			UHierarchicalInstancedStaticMeshComponent* Ring = NewObject<UHierarchicalInstancedStaticMeshComponent>(this);
			Ring->SetStaticMesh(Palm);
			Ring->SetMobility(EComponentMobility::Movable);
			Ring->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
			Ring->SetupAttachment(RootComponent);
			Ring->SetCullDistances(0, 60000);
			Ring->bAffectDistanceFieldLighting = false;
			Ring->RegisterComponent();
			PalmRings.Add(Ring);
		}
	}
	// Each tile's trees are planted once and kept (FTileTrees); a new tile plants only its own, and
	// a tile whose neighbour got a new build (its walls may cross the edge) plants again, one a refresh.
	int32 NewTiles = 0;
	bool bReplanted = false;
	bStaleTrees = false;
	for (const FIntPoint& Id : Shown)
	{
		const AOsdsWorldTile* Tile = Stream->GetTile(Id);
		if (!Tile || !Tile->GetBuild() || !Canopy.Contains(Id)) continue;
		FTileTrees* Trees = TileTrees.Find(Id);
		// Planted before its photograph came: the crowns take their colours from it now.
		if (Trees && bCrownLook && !Trees->bPhoto && OsdsAerialCache::Find(Tile->GetBuild()->AerialKey).IsValid()) StaleTiles.Add(Id);
		const bool bStale = Trees && StaleTiles.Contains(Id);
		if (!Trees || Trees->Palms.Num() != PalmRings.Num() || (bStale && !bReplanted))
		{
			bReplanted |= bStale;
			StaleTiles.Remove(Id);
			FTileTrees Fresh;
			PlantTile(Id, Fresh);
			if (Trees && Trees->bShrubs && ShrubRing) PlantShrubs(Id, Fresh);
			++NewTiles;
			if (Levels.bSticky && Trees && Trees->bInstalled && SameTrees(*Trees, Fresh))
			{
				Trees->bPhoto = Fresh.bPhoto; // nothing changed: the trees that stand stay
			}
			else
			{
				if (Trees) DropTileComponents(*Trees);
				Trees = &TileTrees.Add(Id, MoveTemp(Fresh));
			}
		}
		else if (bStale)
		{
			bStaleTrees = true;
		}
		if (!Trees->bShrubs && ShrubRing) PlantShrubs(Id, *Trees);
	}
	const double PlantedS = FPlatformTime::Seconds();

	// Each shown tile draws its trees with components of its own (copies of the rings, at the tile's
	// corner), so a new tile builds only its own clusters: building every ring again took 35-45 ms
	// a tile (Dragon pre-flight, 2026-12-12). The trees' feet, for the trunk pool, are gathered from all.
	int32 BuildingConflicts = 0;
	int32 CrownsTrimmed = 0;
	int32 SenseMoved = 0, SenseSkipped = 0;
	int32 ShrubCount = 0;
	Placed = 0;
	int32 Modelled = 0;
	Feet.Reset();
	LastTrunkFocus = FVector(1e30);
	for (TPair<FIntPoint, FTileTrees>& Pair : TileTrees)
	{
		if (!Shown.Contains(Pair.Key)) DropTileComponents(Pair.Value);
	}
	for (const FIntPoint& Id : Shown)
	{
		const AOsdsWorldTile* Tile = Stream->GetTile(Id);
		FTileTrees* Trees = TileTrees.Find(Id);
		if (!Tile || !Trees || !Tile->GetBuild() || !Canopy.Contains(Id)) continue;
		const FVector Origin = Tile->GetActorLocation();
		if (Levels.bSticky && Trees->bInstalled && Trees->InstalledShrubs == 0 && Trees->Shrubs.Num() > 0)
		{
			// The shrub map came after the trees: they stay as they stand.
			AddPart(*Trees, Trees->InstalledAt, ShrubRing, Trees->Shrubs, nullptr);
			Trees->InstalledShrubs = Trees->Shrubs.Num();
		}
		if (!Trees->bInstalled || Trees->InstalledShrubs != Trees->Shrubs.Num())
		{
			InstallTile(*Trees, Origin);
		}
		else if (!Trees->InstalledAt.Equals(Origin, 1.0))
		{
			for (const TWeakObjectPtr<UHierarchicalInstancedStaticMeshComponent>& Part : Trees->Parts)
			{
				if (UHierarchicalInstancedStaticMeshComponent* Component = Part.Get()) Component->SetWorldLocation(Origin);
			}
			Trees->InstalledAt = Origin;
		}
		for (const FVector4& F : Trees->Feet) Feet.Add(FVector4(F.X + Origin.X, F.Y + Origin.Y, F.Z + Origin.Z, F.W));
		Placed += Trees->Placed;
		Modelled += Trees->Modelled;
		ShrubCount += Trees->Shrubs.Num();
		BuildingConflicts += Trees->Conflicts;
		CrownsTrimmed += Trees->Trimmed;
		SenseMoved += Trees->SenseMoved;
		SenseSkipped += Trees->SenseSkipped;
	}
	// Far tiles' trees go (they plant again if the car comes back).
	if (TileTrees.Num() > 4 * FMath::Max(Shown.Num(), 9))
	{
		for (auto It = TileTrees.CreateIterator(); It; ++It) if (!Shown.Contains(It.Key())) It.RemoveCurrent();
		for (auto It = KeptSpecies.CreateIterator(); It; ++It) if (!TileTrees.Contains(It.Key())) It.RemoveCurrent();
	}
	Shrubs = ShrubCount;
	const double DoneS = FPlatformTime::Seconds();
	UE_LOG(LogOsdsTrees, Display, TEXT("%d trees and %d shrubs on %d tiles (%d planted now; %d building overlaps removed, %d crowns trimmed; %d with a near model; %.0f ms planting, %.0f ms installing)"),
		Placed, Shrubs, Shown.Num(), NewTiles, BuildingConflicts, CrownsTrimmed, Modelled, (PlantedS - StartS) * 1000.0, (DoneS - PlantedS) * 1000.0);
	UE_CLOG(SenseMoved + SenseSkipped > 0, LogOsdsTrees, Display, TEXT("World sense: %d trunks moved off a guessed fence or yard thing, %d left out"), SenseMoved, SenseSkipped);
}

void AOsdsTrees::Tick(float DeltaSeconds)
{
	OSDS_HITCH_SCOPE("tick: trees");
	Super::Tick(DeltaSeconds);
	AOsdsWorldStreamer* Stream = Streamer.Get();
	if (!Stream || !Stream->GetFrame().IsValid()) return;
	if (!bMeshesTried && !BuildMeshes())
	{
		SetActorTickEnabled(false);
		return;
	}
	if (Rings.Num() != RingCount) return;
	const bool bModelsBuilt = StepModels(false);
	FollowViewScale();
	ApplyWind();
	if (const UOsdsEnvironmentSubsystem* Subsystem = UOsdsEnvironmentSubsystem::Get(GetWorld()))
	{
		if (const AOsdsEnvironment* Environment = Subsystem->GetEnvironment())
		{
			const FOsdsWeatherConditions& Weather = Environment->GetWeather();
			OsdsWind::Update(GetWorld(), Weather, Environment->NorthYawDeg, Stream->GetFrame());
			const double Downwind = FMath::DegreesToRadians(Weather.WindFromDeg + Environment->NorthYawDeg + 180.0);
			const float Speed = FMath::Clamp(Weather.WindSpeedMs, 0.0f, 30.0f); // to 30 m/s (estimate)
			const FLinearColor Wind(FMath::Sin(Downwind), -FMath::Cos(Downwind), Speed, 0.0f);
			if (!AppliedWind.Equals(Wind))
			{
				AppliedWind = Wind;
				for (UMaterialInterface* Material : Materials)
				{
					if (UMaterialInstanceDynamic* Instance = Cast<UMaterialInstanceDynamic>(Material))
					{
						Instance->SetVectorParameterValue(TEXT("TreeWind"), Wind);
					}
				}
			}
		}
	}
	if (Stream->GetTitle() != SeenTitle)
	{
		SeenTitle = Stream->GetTitle();
		Canopy.Reset();
		// Keep outstanding jobs counted across jumps. Canopy data is keyed by global tile ID.
		RetryAt.Reset();
		Shown.Reset();
		for (TPair<FIntPoint, FTileTrees>& Pair : TileTrees) DropTileComponents(Pair.Value);
		TileTrees.Reset();
		KeptSpecies.Reset();
		SeenBuilds.Reset();
		StaleTiles.Reset();
		bStaleTrees = false;
		for (UHierarchicalInstancedStaticMeshComponent* Ring : Rings) if (Ring) Ring->ClearInstances();
		Placed = 0;
	}
	const FOsdsWorldFrame& Frame = Stream->GetFrame();
	const double Now = FPlatformTime::Seconds();
	const FOsdsAtlasConfig Config = FOsdsAtlasConfig::ResolveDefault();

	// Canopy requests only need a global tile ID. Overlap the inner ring with terrain
	// builds, but never plant until the tile is installed. Re-rank each tick, no backlog.
	TSet<FIntPoint> Present;
	struct FCanopyCandidate { FIntPoint Id; double Score; };
	TArray<FCanopyCandidate, TInlineAllocator<49>> Candidates;
	// Start workers while the drive is still loading. There may be no pawn yet.
	FVector Velocity;
	const FVector Here = Stream->CurrentFocus(Velocity);
	const FIntPoint Center = Frame.TileAtWorldCm(Here);
	{
		const FVector Ahead = Here + Velocity * 4.0;
		const FVector2d Focus = Frame.WorldCmToTileCoord(FVector2d(Here.X, Here.Y));
		const FVector2d Lead = (Frame.WorldCmToTileCoord(FVector2d(Ahead.X, Ahead.Y)) - Focus).GetClampedToMaxSize(0.75);
		for (int32 dx = -3; dx <= 3; ++dx)
		for (int32 dy = -3; dy <= 3; ++dy)
		{
			const FIntPoint Id = Center + FIntPoint(dx, dy);
			const AOsdsWorldTile* Tile = Stream->GetTile(Id);
			if (Tile && Tile->GetBuild()) Present.Add(Id);
			else if (FMath::Max(FMath::Abs(dx), FMath::Abs(dy)) > FMath::Min(1, Stream->RingRadius)) continue;
			if (Canopy.Contains(Id) || Fetches.Contains(Id) || !Config.IsConfigured()) continue;
			if (const double* Retry = RetryAt.Find(Id); Retry && *Retry > Now) continue;
			const FVector2d Offset = FVector2d(Id.X + 0.5, Id.Y + 0.5) - Focus;
			Candidates.Add({ Id, Id == Center ? -1.0 : (Offset - Lead).SizeSquared() });
		}
	}
	Candidates.Sort([](const FCanopyCandidate& A, const FCanopyCandidate& B) { return A.Score < B.Score; });
	for (const FCanopyCandidate& Candidate : Candidates)
	{
		if (Fetches.Num() >= 2) break;
		const FIntPoint Id = Candidate.Id;
		TSharedPtr<FFetch, ESPMode::ThreadSafe> Job = MakeShared<FFetch, ESPMode::ThreadSafe>();
		Fetches.Add(Id, Job);
		Async(EAsyncExecution::ThreadPool, [Job, Config, Id]()
		{
			FOsdsAtlasRequest Request;
			Request.Command = TEXT("canopy");
			Request.Args = { FString::FromInt(Id.X), FString::FromInt(Id.Y) };
			// Crowns segmented from the canopy height grid (helper/crown-segments.mjs); the old
			// peak finder with -OsdsOldCrowns (for an A/B).
			static const bool bOldCrowns = FParse::Param(FCommandLine::Get(), TEXT("OsdsOldCrowns"));
			if (!bOldCrowns) Request.Args.Add(TEXT("--segment"));
			Request.TimeoutSeconds = 90.0;
			const FOsdsAtlasResult Result = FOsdsAtlasClient::RunBlocking(Config, Request, nullptr);
			if (Result.IsOk())
			{
				Job->Rows = ParseCanopy(Result.Json);
				Job->bOk = true;
			}
			else
			{
				Job->Why = Result.Describe();
			}
			Job->bDone = true;
		});
	}
	for (auto It = Fetches.CreateIterator(); It; ++It)
	{
		if (!It.Value()->bDone) continue;
		if (It.Value()->bOk)
		{
			Canopy.Add(It.Key(), MoveTemp(It.Value()->Rows));
		}
		else
		{
			UE_LOG(LogOsdsTrees, Warning, TEXT("Trees of tile %d_%d unavailable: %s"), It.Key().X, It.Key().Y, *It.Value()->Why);
			RetryAt.Add(It.Key(), Now + 60.0);
		}
		It.RemoveCurrent();
	}

	if (const APlayerController* Player = GetWorld()->GetFirstPlayerController(); Player && Player->GetPawn())
	{
		UpdateTrunks(Player->GetPawn()->GetActorLocation());
	}

	// Shrub maps for the districts under the tiles (one fetch at a time; outside the
	// helper's continental range the answer is "unsupported" and no shrubs are drawn).
	for (auto It = ShrubFetches.CreateIterator(); It; ++It)
	{
		if (!It.Value()->bDone) continue;
		ShrubMasks.Add(It.Key(), MoveTemp(It.Value()->Pixels));
		It.RemoveCurrent();
		ShownOrigin = FIntPoint(MAX_int32, MAX_int32); // place them
	}
	if (ShrubFetches.Num() == 0 && Config.IsConfigured())
	{
		// The district under the car goes first, including while the tiles are being built.
		TArray<FIntPoint, TInlineAllocator<32>> DistrictTiles;
		DistrictTiles.Add(Center);
		for (const FIntPoint& TileId : Present) if (TileId != Center) DistrictTiles.Add(TileId);
		for (const FIntPoint& Id : DistrictTiles)
		{
			const FIntPoint District(Id.X >> 4, Id.Y >> 4);
			if (ShrubMasks.Contains(District)) continue;
			TSharedPtr<FShrubFetch, ESPMode::ThreadSafe> Job = MakeShared<FShrubFetch, ESPMode::ThreadSafe>();
			ShrubFetches.Add(District, Job);
			Async(EAsyncExecution::ThreadPool, [Job, Config, District]()
			{
				FOsdsAtlasRequest Request;
				Request.Command = TEXT("shrub-cover");
				Request.Args = { FString::FromInt(District.X), FString::FromInt(District.Y) };
				Request.TimeoutSeconds = 90.0;
				const FOsdsAtlasResult Result = FOsdsAtlasClient::RunBlocking(Config, Request, nullptr);
				FString Status, Png;
				const TSharedPtr<FJsonObject> Doc = Result.IsOk() && Result.Json->Type == EJson::Object ? Result.Json->AsObject() : nullptr;
				int32 W = 0, H = 0;
				if (Doc && Doc->TryGetStringField(TEXT("status"), Status) && Status == TEXT("available") && Doc->TryGetStringField(TEXT("png"), Png)
					&& UOsdsWorldResources::DecodeImageFile(FPaths::Combine(Config.CacheDir, Png), Job->Pixels, W, H) && W == 256 && H == 256)
				{
				}
				else
				{
					Job->Pixels.Reset();
				}
				Job->bDone = true;
			});
			break;
		}
	}

	// A building may arrive from a neighbour after the canopy on this tile was placed: a tile with a
	// new build plants its own trees again, and its neighbours' (its walls can cross the edge).
	TSet<FIntPoint> Ready;
	for (const FIntPoint& Id : Present) if (Canopy.Contains(Id)) Ready.Add(Id);
	bool bBuildingsChanged = false;
	if (ShownTilesInstalled != Stream->TilesInstalled)
	{
		ShownTilesInstalled = Stream->TilesInstalled;
		for (const FIntPoint& Id : Present)
		{
			const AOsdsWorldTile* Tile = Stream->GetTile(Id);
			const FOsdsTileBuild* Build = Tile ? Tile->GetBuild() : nullptr;
			const FOsdsTileBuild** Seen = SeenBuilds.Find(Id);
			if (!Build || (Seen && *Seen == Build)) continue;
			const bool bRebuilt = Seen != nullptr;
			SeenBuilds.Add(Id, Build);
			if (FTileTrees* Old = bRebuilt ? TileTrees.Find(Id) : nullptr)
			{
				DropTileComponents(*Old);
				TileTrees.Remove(Id);
				bBuildingsChanged |= Shown.Contains(Id);
			}
			for (int32 dx = -1; dx <= 1; ++dx)
			for (int32 dy = -1; dy <= 1; ++dy)
			{
				const FIntPoint Near = Id + FIntPoint(dx, dy);
				if ((dx || dy) && TileTrees.Contains(Near))
				{
					StaleTiles.Add(Near);
					bBuildingsChanged |= Shown.Contains(Near);
				}
			}
		}
	}
	// Builds of tiles far behind are forgotten (a tile seen again counts as new, its neighbours replant).
	if (SeenBuilds.Num() > 200)
	{
		for (auto It = SeenBuilds.CreateIterator(); It; ++It) if (!Present.Contains(It.Key())) It.RemoveCurrent();
	}
	// Stale tiles plant again one a refresh, at most twice a second.
	if (bStaleTrees && Now >= ReplantAt)
	{
		bBuildingsChanged = true;
	}
	// A planted tile keeps one list a model ring: none before all the rings stand.
	if (!bModelsBuilt) return;
	if (Ready.Num() != Shown.Num() || !Ready.Includes(Shown) || Frame.OriginTile != ShownOrigin || bBuildingsChanged)
	{
		Shown = MoveTemp(Ready);
		ShownOrigin = Frame.OriginTile;
		ReplantAt = Now + 0.5;
		Refresh();
	}
}

void AOsdsTrees::UpdateTrunks(const FVector& CarCm)
{
	if (FVector::Dist2D(CarCm, LastTrunkFocus) < 400.0) return;
	LastTrunkFocus = CarCm;
	TArray<TPair<double, int32>> Near;
	for (int32 i = 0; i < Feet.Num(); ++i)
	{
		const double D = FVector2D::DistSquared(FVector2D(Feet[i].X, Feet[i].Y), FVector2D(CarCm.X, CarCm.Y));
		if (D < 3500.0 * 3500.0) Near.Emplace(D, i);
	}
	Near.Sort([](const TPair<double, int32>& A, const TPair<double, int32>& B) { return A.Key < B.Key; });
	for (int32 i = 0; i < Trunks.Num(); ++i)
	{
		UCapsuleComponent* Trunk = Trunks[i];
		if (!Near.IsValidIndex(i))
		{
			Trunk->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			continue;
		}
		const FVector4& F = Feet[Near[i].Value];
		const float Radius = static_cast<float>(F.W);
		Trunk->SetCapsuleSize(Radius, 250.f);
		Trunk->SetWorldLocation(FVector(F.X, F.Y, F.Z + 240.0));
		Trunk->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	}
}
