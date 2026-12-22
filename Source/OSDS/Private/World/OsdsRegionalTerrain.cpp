// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsRegionalTerrain.h"
#include "Rendering/OsdsShaderSafety.h"
#include "Knowledge/OsdsClimate.h"
#include "World/OsdsCellContext.h"
#include "World/OsdsGeo.h"
#include "World/OsdsGroundSkin.h"
#include "World/OsdsHitch.h"

#include "Async/Async.h"
#include "Atlas/OsdsAtlasClient.h"
#include "Dom/JsonObject.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionLocalPosition.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionVertexNormalWS.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#include "Materials/MaterialExpressionCameraPositionWS.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/App.h"
#include "Misc/Base64.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "ProceduralMeshComponent.h"
#include "World/OsdsWorldResources.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldTile.h"
#include <atomic>

DEFINE_LOG_CATEGORY_STATIC(LogOsdsLandscape, Log, All);

namespace
{
	const TCHAR* const SharpKeys[3] = { TEXT("middle"), TEXT("ring"), TEXT("aerial") };
	constexpr double LandscapeVisibilityRadiusCm = 1200000.0;
	// The ready ring can extend two zoom-16 tile widths past the car (under 1.3 km).
	constexpr double AperturePartitionCm = LandscapeVisibilityRadiusCm + 200000.0;

	FBox2d TriangleBounds(const FVector& A, const FVector& B, const FVector& C)
	{
		FBox2d Bounds(ForceInit);
		Bounds += FVector2d(A.X, A.Y);
		Bounds += FVector2d(B.X, B.Y);
		Bounds += FVector2d(C.X, C.Y);
		return Bounds;
	}

	const TCHAR* LandscapeColour = TEXT(R"HLSL(
float2 uv = LP.xy / (2.0 * RadiusCm) + 0.5;
// Without a photograph: grass and soil tones of the season (green canopy 0.04-0.10, cured grass 0.25-0.35, USGS
// Spectral Library, darkened for shade; estimate), never plain grey.
float3 c = HasPhoto > 0.5 ? Texture2DSample(Photo, PhotoSampler, uv).rgb : lerp(float3(0.085, 0.105, 0.050), float3(0.200, 0.165, 0.105), saturate(max(GrassDry, Dormant)));
// The 30 km round the region at 10 m a pixel.
float2 rt = (uv - 0.5) * (2.0 * RadiusCm / 3000000.0) + 0.5;
float redge = min(min(rt.x, 1.0 - rt.x), min(rt.y, 1.0 - rt.y));
if (HasRing > 0.5 && redge > 0.0)
{
	c = lerp(c, Texture2DSample(Ring, RingSampler, rt).rgb, smoothstep(0.0, 0.065, redge));
}
// The middle 13 km have a sharper photograph (RegionalTerrain.gdshader).
float2 st = (uv - 0.5) * (2.0 * RadiusCm / 1300000.0) + 0.5;
float edge = min(min(st.x, 1.0 - st.x), min(st.y, 1.0 - st.y));
if (HasMiddle > 0.5 && edge > 0.0)
{
	c = lerp(c, Texture2DSample(Middle, MiddleSampler, st).rgb, smoothstep(0.0, 0.065, edge));
}
// The grass field on hillsides (docs/research/world-detail-methods.md): the ground's meso layer
// (FGF, UOsdsWorldResources::GrassFieldHlsl) at 25 times a lawn's sizes: clumps about 11 m,
// patches of yellower or bluer grass about 125 m, dry patches about 175 m, which turn straw-gold
// with GrassDry. Only where the photograph shows plants: not rock or sand (bright and grey),
// water (bluer than green) or today's snow. No micro texture or blades: past 550 m a pixel
// covers metres of hill. Each part fades out before a pixel is wide enough to alias it.
float fpx = length(fwidth(LP.xy)) * 0.01; // metres per pixel, outside the branch
const float K = 25.0;
float2 p = LP.xy * 0.01 / K;
p -= floor(p / 4096.0) * 4096.0; // one seam per 100 km, beyond the landscape's edge
float2 dpx = ddx(p), dpy = ddy(p); // for the field noise's fetches (outside the branch)
if (GrassField > 0.5)
{
	const float3 W = float3(0.2126, 0.7152, 0.0722);
	float L = max(dot(c, W), 1e-4);
	float sat = (max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b))) / L;
	float herb = saturate((sat - 0.12) * 5.0) * saturate((0.45 - L) * 5.0) * saturate((c.g - c.b) / L * 4.0 + 0.2);
	if (herb > 0.01)
	{
		FGF gf;
		float clump, dr;
		float3 meso = gf.Meso(FieldNoise, FieldNoiseSampler, p, dpx, dpy, GrassDry, saturate(2.0 - fpx / (0.1 * K)), saturate(2.0 - fpx / (1.5 * K)), clump, dr);
		float ml = clamp(dot(meso, W), 0.6, 1.6);
		c *= lerp(1.0, ml, 0.5 * herb) * lerp(float3(1, 1, 1), meso / ml, 0.25 * herb);
		// cured grass: the same brightness, straw hue, a little lighter (dry blades reflect more)
		// In a dormant winter 85 % of it is straw (estimate), the hue of the near ground's DormantGrassTint at
		// 1.6x the luminance.
		c = lerp(c, dot(c, W) * lerp(float3(1.45, 1.05, 0.55) * 1.3, float3(1.2, 0.98, 0.66) * 1.6, Dormant), herb * max(dr * 0.7, Dormant * 0.85));
	}
}// Today's snow (MODIS Terra NDSI snow cover, 500 m): the photograph may be from summer.
if (HasSnow > 0.5)
{
	float snow = smoothstep(0.38, 0.76, Texture2DSample(Snow, SnowSampler, uv).r);
	c = lerp(c, float3(0.80, 0.84, 0.88), snow * 0.95);
}
// Green ground keeps a plant's saturation (0.55 at most) and albedo (luminance 0.2 at most):
// a summer photograph's greens never read neon (realtime-context.md, item 4).
{
	const float3 W2 = float3(0.2126, 0.7152, 0.0722);
	float L2 = max(dot(c, W2), 1e-4);
	float mx = max(c.r, max(c.g, c.b)), mn = min(c.r, min(c.g, c.b));
	float green = saturate((c.g - max(c.r, c.b)) / L2 * 4.0);
	float s2 = (mx - mn) / max(mx, 1e-4), sMax = lerp(1.0, 0.55, green);
	float den = (mx - mn) - sMax * (mx - L2);
	c = L2 + (c - L2) * (s2 > sMax && den > 1e-5 ? saturate(sMax * L2 / den) : 1.0);
	c *= min(1.0, lerp(1.0, 0.2, green) / L2);
}
// Slopes in shade when the photograph was taken came out near black and blue. They are conifers or rock, not darker
// than about 0.035 (closed conifer canopy 0.03-0.05 visible; estimate). Level dark ground is left alone: lakes.
{
	float L3 = dot(c, float3(0.2126, 0.7152, 0.0722));
	float shade = saturate((0.050 - L3) / 0.035) * saturate((0.995 - Nrm.z) * 60.0);
	c = lerp(c, float3(0.030, 0.038, 0.022) * (0.75 + 12.0 * L3), shade * 0.75);
}
// An orthophoto is taken from above with some shading in it; seen from the ground across many
// kilometres its tones read a little lighter and flatter.
return c * 0.92;
)HLSL");

	// Earth curvature, and a gradual underlap beneath the detailed driving tiles (RegionalTerrain.gdshader).
	const TCHAR* LandscapeOffset = TEXT(R"HLSL(
float2 delta = (WP.xy - Cam.xy) * 0.01;
float d = length(delta);
float drop = dot(delta, delta) / 12742000.0 + lerp(65.0, 0.0, smoothstep(600.0, 3000.0, d));
return float3(0.0, 0.0, -drop * 100.0);
)HLSL");

	// Not drawn within 550 m of the camera: the driving tiles are the ground there.
	const TCHAR* LandscapeMask = TEXT(R"HLSL(
return length(WP.xy - Cam.xy) > 55000.0 ? 1.0 : 0.0;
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

	UMaterialExpressionCustom* Custom(UMaterial* Material, const TCHAR* Code, ECustomMaterialOutputType Type)
	{
		UMaterialExpressionCustom* Node = AddExpression<UMaterialExpressionCustom>(Material);
		Node->OutputType = Type;
		Node->Inputs.Reset();
		Node->Code = Code;
		return Node;
	}
#endif

	bool ReadGrid(const FString& Path, TArray<FVector>& OutPositions, TArray<int32>& OutIndices)
	{
		TArray<uint8> Bytes;
		if (!FFileHelper::LoadFileToArray(Bytes, *Path) || Bytes.Num() < 8 || Bytes.Num() > 5000000)
		{
			return false;
		}
		uint32 VertexCount = 0, IndexCount = 0;
		FMemory::Memcpy(&VertexCount, Bytes.GetData(), 4);
		FMemory::Memcpy(&IndexCount, Bytes.GetData() + 4, 4);
		if (VertexCount < 3 || VertexCount > 250000 || IndexCount < 3 || IndexCount > 440000 || IndexCount % 3 != 0
			|| static_cast<int64>(Bytes.Num()) != 8 + static_cast<int64>(VertexCount) * 12 + static_cast<int64>(IndexCount) * 4)
		{
			return false;
		}
		const float* P = reinterpret_cast<const float*>(Bytes.GetData() + 8);
		OutPositions.SetNumUninitialized(VertexCount);
		for (uint32 i = 0; i < VertexCount; ++i)
		{
			// Godot's east / up / south metres to Unreal's east / south / up centimetres.
			OutPositions[i] = FVector(P[i * 3 + 0] * 100.0, P[i * 3 + 2] * 100.0, P[i * 3 + 1] * 100.0);
		}
		const int32* I = reinterpret_cast<const int32*>(Bytes.GetData() + 8 + VertexCount * 12);
		OutIndices.SetNumUninitialized(IndexCount);
		for (uint32 i = 0; i < IndexCount; i += 3)
		{
			if (I[i] < 0 || I[i + 1] < 0 || I[i + 2] < 0 || I[i] >= static_cast<int32>(VertexCount)
				|| I[i + 1] >= static_cast<int32>(VertexCount) || I[i + 2] >= static_cast<int32>(VertexCount))
			{
				return false;
			}
			// The axis swap mirrors the mesh, and Unreal's front faces wind the other way: the two cancel.
			OutIndices[i] = I[i];
			OutIndices[i + 1] = I[i + 1];
			OutIndices[i + 2] = I[i + 2];
		}
		return true;
	}
}

struct AOsdsRegionalTerrain::FSharpJob
{
	FIntPoint Region = FIntPoint(-1, -1);
	std::atomic<bool> bDone{ false };
	/** Middle (13 km), ring (30 km), all (90 km): packed mip chains, empty where the service gave none. */
	TArray<TArray<FColor>> Mips[3];
	int32 W[3] = {}, H[3] = {};
};

struct AOsdsRegionalTerrain::FJob
{
	FIntPoint Region = FIntPoint(-1, -1);
	std::atomic<bool> bDone{ false };
	bool bOk = false;
	FString Why;
	int32 Requests = 0;
	TArray<FVector> Positions;
	TArray<int32> Indices;
	TArray<FVector> Normals;
	TArray<FVector> AperturePositions, ApertureNormals;
	TArray<int32> ApertureIndices;
	int32 InputTriangles = 0;
	TArray<FColor> Photo, Middle, Snow;
	/** The textures' mip chains, built on the worker: on the game thread they cost tens of ms a picture (one long frame as the landscape arrived). */
	TArray<TArray<FColor>> PhotoMips, MiddleMips, SnowMips;
	int32 PhotoW = 0, PhotoH = 0, MiddleW = 0, MiddleH = 0, SnowW = 0, SnowH = 0;
	FString SnowDate;
	double MaxErrorM = 0.0;
	int32 Outliers = 0;
};

int32 AOsdsRegionalTerrain::RejectHeightOutliers(TArray<FVector>& PositionsCm)
{
	const int32 N = PositionsCm.Num();
	if (N < 16) return 0;
	constexpr double CellCm = 60000.0; // the 600 m neighbourhood
	auto Key = [](double X, double Y) { return FIntPoint(FMath::FloorToInt(X / CellCm), FMath::FloorToInt(Y / CellCm)); };
	TMultiMap<FIntPoint, int32> Grid;
	for (int32 i = 0; i < N; ++i) Grid.Add(Key(PositionsCm[i].X, PositionsCm[i].Y), i);
	int32 Changed = 0;
	TArray<double> Z;
	TArray<int32> Near;
	for (int32 Pass = 0; Pass < 3; ++Pass)
	{
		TArray<double> NewZ;
		NewZ.SetNumUninitialized(N);
		for (int32 i = 0; i < N; ++i) NewZ[i] = PositionsCm[i].Z;
		int32 ChangedThisPass = 0;
		for (int32 i = 0; i < N; ++i)
		{
			const FVector& P = PositionsCm[i];
			const FIntPoint C = Key(P.X, P.Y);
			// The vertices within 600 m; where the simplified mesh is coarse (far away, flat), within
			// 1.2 or 2.4 km, so there are at least 12 to judge by.
			Z.Reset();
			for (int32 Reach = 1; Reach <= 4 && Z.Num() < 12; Reach *= 2)
			{
				Z.Reset();
				const double R2 = FMath::Square(CellCm * Reach);
				for (int32 Dy = -Reach; Dy <= Reach; ++Dy)
				for (int32 Dx = -Reach; Dx <= Reach; ++Dx)
				{
					Near.Reset();
					Grid.MultiFind(C + FIntPoint(Dx, Dy), Near);
					for (const int32 k : Near)
					{
						if (k != i && FVector2D::DistSquared(FVector2D(P), FVector2D(PositionsCm[k])) <= R2) Z.Add(PositionsCm[k].Z);
					}
				}
			}
			if (Z.Num() < 6) continue;
			Z.Sort();
			const double Median = Z[Z.Num() / 2];
			const double Iqr = Z[(3 * Z.Num()) / 4] - Z[Z.Num() / 4];
			const double Limit = FMath::Max(10000.0, 4.0 * Iqr); // cm
			// An outlier stands alone: under 15 % of its neighbourhood lies within 100 m of its
			// height (a plateau's corner or a cliff's top has its own ground round it; a corrupt
			// pixel's ripple has at most its own row).
			int32 Support = 0;
			for (const double Other : Z) Support += FMath::Abs(Other - P.Z) <= 10000.0 ? 1 : 0;
			if (FMath::Abs(P.Z - Median) > Limit && Support < 0.15 * Z.Num())
			{
				NewZ[i] = Median;
				++ChangedThisPass;
			}
		}
		for (int32 i = 0; i < N; ++i) PositionsCm[i].Z = NewZ[i];
		Changed += ChangedThisPass;
		if (ChangedThisPass == 0) break;
	}
	return Changed;
}

FString AOsdsRegionalTerrain::MaterialPath(bool bGeometryAperture)
{
	return bGeometryAperture
		? TEXT("/Game/World/Materials/M_OsdsLandscapeAperture.M_OsdsLandscapeAperture")
		: TEXT("/Game/World/Materials/M_OsdsLandscape.M_OsdsLandscape");
}

UMaterial* AOsdsRegionalTerrain::BuildMaterial(UObject* Outer, FName Name, EObjectFlags Flags, bool bGeometryAperture)
{
#if WITH_EDITOR
	UTexture* DefaultTexture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
	UMaterial* Material = NewObject<UMaterial>(Outer, Name, Flags);
	Material->TwoSided = true;
	Material->BlendMode = bGeometryAperture ? BLEND_Opaque : BLEND_Masked;
	Material->SetUsageByFlag(MATUSAGE_StaticLighting, false);

	UMaterialExpressionLocalPosition* LP = AddExpression<UMaterialExpressionLocalPosition>(Material);
	LP->IncludedOffsets = EPositionIncludedOffsets::ExcludeOffsets;

	auto TextureParam = [Material, DefaultTexture](const TCHAR* ParamName)
	{
		UMaterialExpressionTextureObjectParameter* P = AddExpression<UMaterialExpressionTextureObjectParameter>(Material);
		P->ParameterName = ParamName;
		P->Texture = DefaultTexture;
		P->SamplerType = SAMPLERTYPE_Color;
		return P;
	};
	auto ScalarParam = [Material](const TCHAR* ParamName, float Default)
	{
		UMaterialExpressionScalarParameter* P = AddExpression<UMaterialExpressionScalarParameter>(Material);
		P->ParameterName = ParamName;
		P->DefaultValue = Default;
		return P;
	};

	UMaterialExpressionCustom* Colour = Custom(Material, *(FString(UOsdsWorldResources::GrassFieldHlsl()) + LandscapeColour), CMOT_Float3);
	AddInput(Colour, TEXT("LP"), LP);
	AddInput(Colour, TEXT("Nrm"), AddExpression<UMaterialExpressionVertexNormalWS>(Material));
	AddInput(Colour, TEXT("RadiusCm"), ScalarParam(TEXT("RadiusCm"), static_cast<float>(RadiusM * 100.0)));
	AddInput(Colour, TEXT("HasPhoto"), ScalarParam(TEXT("HasPhoto"), 0.f));
	AddInput(Colour, TEXT("HasMiddle"), ScalarParam(TEXT("HasMiddle"), 0.f));
	AddInput(Colour, TEXT("HasRing"), ScalarParam(TEXT("HasRing"), 0.f));
	AddInput(Colour, TEXT("Ring"), TextureParam(TEXT("Ring")));
	AddInput(Colour, TEXT("HasSnow"), ScalarParam(TEXT("HasSnow"), 0.f));
	AddInput(Colour, TEXT("Snow"), TextureParam(TEXT("Snow")));
	AddInput(Colour, TEXT("Photo"), TextureParam(TEXT("Photo")));
	AddInput(Colour, TEXT("Middle"), TextureParam(TEXT("Middle")));
	AddInput(Colour, TEXT("GrassField"), ScalarParam(TEXT("GrassField"), 0.f));
	AddInput(Colour, TEXT("GrassDry"), ScalarParam(TEXT("GrassDry"), 0.f));
	AddInput(Colour, TEXT("Dormant"), ScalarParam(TEXT("Dormant"), 0.f));
	AddInput(Colour, TEXT("FieldNoise"), TextureParam(TEXT("FieldNoise")));

	UMaterialExpressionConstant* Rough = AddExpression<UMaterialExpressionConstant>(Material);
	Rough->R = 0.95f;
	UMaterialExpressionConstant* Spec = AddExpression<UMaterialExpressionConstant>(Material);
	// None: the photograph already holds all the light the land sends back, and trees and scree shade their own glints.
	// At 0.3 the sky's reflection (4 % and more at a low angle) outshone dark forest (2-4 %) and turned shaded hills grey.
	Spec->R = 0.f;

	Material->GetEditorOnlyData()->BaseColor.Connect(0, Colour);
	Material->GetEditorOnlyData()->Roughness.Connect(0, Rough);
	Material->GetEditorOnlyData()->Specular.Connect(0, Spec);
	if (!bGeometryAperture)
	{
		UMaterialExpressionWorldPosition* WP = AddExpression<UMaterialExpressionWorldPosition>(Material);
		WP->WorldPositionShaderOffset = WPT_ExcludeAllShaderOffsets;
		UMaterialExpressionCameraPositionWS* Cam = AddExpression<UMaterialExpressionCameraPositionWS>(Material);
		UMaterialExpressionCustom* Offset = Custom(Material, LandscapeOffset, CMOT_Float3);
		AddInput(Offset, TEXT("WP"), WP);
		AddInput(Offset, TEXT("Cam"), Cam);
		UMaterialExpressionCustom* Mask = Custom(Material, LandscapeMask, CMOT_Float1);
		AddInput(Mask, TEXT("WP"), WP);
		AddInput(Mask, TEXT("Cam"), Cam);
		Material->GetEditorOnlyData()->WorldPositionOffset.Connect(0, Offset);
		Material->GetEditorOnlyData()->OpacityMask.Connect(0, Mask);
	}
	Material->PreEditChange(nullptr);
	OsdsShaderSafety::PatchForRayTracing(Material);
	Material->PostEditChange();
	return Material;
#else
	return nullptr;
#endif
}

void AOsdsRegionalTerrain::CutTileFootprint(const FBox2d& Footprint, TArray<FVector>& Positions, TArray<FVector>& Normals, TArray<int32>& Indices)
{
	struct FVertex { FVector Position; FVector Normal; };
	using FPolygon = TArray<FVertex, TInlineAllocator<8>>;
	struct FPlane { int32 Axis; double Coordinate; double Sign; };
	const FPlane Planes[] = {
		{0, Footprint.Min.X, 1.0}, {0, Footprint.Max.X, -1.0},
		{1, Footprint.Min.Y, 1.0}, {1, Footprint.Max.Y, -1.0},
	};
	TArray<int32> CutIndices;
	CutIndices.Reserve(Indices.Num());
	for (int32 I = 0; I < Indices.Num(); I += 3)
	{
		const int32 IA = Indices[I], IB = Indices[I + 1], IC = Indices[I + 2];
		const FBox2d Bounds = TriangleBounds(Positions[IA], Positions[IB], Positions[IC]);
		if (Bounds.Max.X <= Footprint.Min.X || Bounds.Min.X >= Footprint.Max.X
			|| Bounds.Max.Y <= Footprint.Min.Y || Bounds.Min.Y >= Footprint.Max.Y)
		{
			CutIndices.Append(Indices.GetData() + I, 3);
			continue;
		}
		if (Footprint.IsInsideOrOn(Bounds.Min) && Footprint.IsInsideOrOn(Bounds.Max)) continue;

		// Each plane emits the exterior portion. Only the remainder needs the next plane.
		FPolygon Candidate = {{Positions[IA], Normals[IA]}, {Positions[IB], Normals[IB]}, {Positions[IC], Normals[IC]}};
		for (const FPlane& Plane : Planes)
		{
			if (Candidate.IsEmpty()) break;
			FPolygon Inside, Outside;
			auto Distance = [&Plane](const FVertex& Vertex) { return (Vertex.Position[Plane.Axis] - Plane.Coordinate) * Plane.Sign; };
			FVertex Prev = Candidate.Last();
			double PrevDist = Distance(Prev);
			for (const FVertex& Current : Candidate)
			{
				const double Dist = Distance(Current);
				if ((PrevDist >= 0.0) != (Dist >= 0.0))
				{
					const double T = PrevDist / (PrevDist - Dist);
					FVertex Split{FMath::Lerp(Prev.Position, Current.Position, T), FMath::Lerp(Prev.Normal, Current.Normal, T)};
					Split.Position[Plane.Axis] = Plane.Coordinate;
					Inside.Add(Split);
					Outside.Add(Split);
				}
				(Dist >= 0.0 ? Inside : Outside).Add(Current);
				Prev = Current;
				PrevDist = Dist;
			}
			if (Outside.Num() >= 3)
			{
				const int32 Base = Positions.Num();
				for (const FVertex& Vertex : Outside)
				{
					Positions.Add(Vertex.Position);
					Normals.Add(Vertex.Normal.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector));
				}
				for (int32 J = 1; J + 1 < Outside.Num(); ++J)
				{
					const FVector Cross = FVector::CrossProduct(Positions[Base + J] - Positions[Base], Positions[Base + J + 1] - Positions[Base]);
					if (FMath::Abs(Cross.Z) > UE_DOUBLE_SMALL_NUMBER)
					{
						CutIndices.Add(Base);
						CutIndices.Add(Base + J);
						CutIndices.Add(Base + J + 1);
					}
				}
			}
			Candidate = MoveTemp(Inside);
		}
	}
	Indices = MoveTemp(CutIndices);
}

int32 AOsdsRegionalTerrain::AddApertureSkirts(TConstArrayView<FIntPoint> Tiles, const FIntPoint& RegionCentre, double TileSideCm, double DepthCm,
	TArray<FVector>& Positions, TArray<FVector>& Normals, TArray<int32>& Indices)
{
	TSet<FIntPoint> Cut(Tiles);
	const double Eps = 1e-6 * TileSideCm;
	// The tile line an edge lies on along an axis, if it does.
	auto OnLine = [&](double A, double B, int32& Line)
	{
		Line = FMath::RoundToInt32(A / TileSideCm);
		return FMath::Abs(A - Line * TileSideCm) <= Eps && FMath::Abs(B - Line * TileSideCm) <= Eps;
	};
	const int32 Count = Indices.Num();
	int32 Added = 0;
	for (int32 I = 0; I < Count; I += 3)
	{
		for (int32 E = 0; E < 3; ++E)
		{
			const int32 IA = Indices[I + E], IB = Indices[I + (E + 1) % 3];
			const FVector A = Positions[IA], B = Positions[IB], C = Positions[Indices[I + (E + 2) % 3]];
			for (int32 Axis = 0; Axis < 2; ++Axis)
			{
				int32 Line = 0;
				if (!OnLine(A[Axis], B[Axis], Line)) continue;
				// Across the edge from this triangle: an edge may run past several tiles, some cut out and some not.
				const int32 Along = 1 - Axis;
				const double From = A[Along] / TileSideCm, To = B[Along] / TileSideCm;
				if (FMath::Abs(To - From) <= 1e-6) continue;
				FIntPoint Id;
				Id[Axis] = C[Axis] < Line * TileSideCm ? Line : Line - 1;
				const int32 First = FMath::FloorToInt32(FMath::Min(From, To) + 1e-6), Last = FMath::CeilToInt32(FMath::Max(From, To) - 1e-6) - 1;
				for (Id[Along] = First; Id[Along] <= Last; ++Id[Along])
				{
					if (!Cut.Contains(Id + RegionCentre)) continue;
					const double T0 = FMath::Clamp(((From < To ? Id[Along] : Id[Along] + 1) - From) / (To - From), 0.0, 1.0);
					const double T1 = FMath::Clamp(((From < To ? Id[Along] + 1 : Id[Along]) - From) / (To - From), 0.0, 1.0);
					const FVector P = FMath::Lerp(A, B, T0), Q = FMath::Lerp(A, B, T1), Down(0, 0, DepthCm);
					const FVector NP = FMath::Lerp(Normals[IA], Normals[IB], T0), NQ = FMath::Lerp(Normals[IA], Normals[IB], T1);
					const int32 Base = Positions.Num();
					Positions.Append({ P, Q, Q - Down, P - Down });
					Normals.Append({ NP, NQ, NQ, NP });
					Indices.Append({ Base, Base + 2, Base + 1, Base, Base + 3, Base + 2 });
					++Added;
				}
			}
		}
	}
	return Added;
}

AOsdsRegionalTerrain::AOsdsRegionalTerrain()
{
	PrimaryActorTick.bCanEverTick = true;
	Mesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("Landscape"));
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetCastShadow(false);
#if !UE_BUILD_SHIPPING
	// Compare the same visible terrain with and without its ray-tracing geometry.
	if (!IsTemplate() && FCommandLine::IsInitialized())
	{
		const TCHAR* Cmd = FCommandLine::Get();
		bGeometryAperture = !FParse::Param(Cmd, TEXT("OsdsLandscapeMaskedFallback"));
		if (FParse::Param(Cmd, TEXT("OsdsLandscapeNoRayTracing"))) Mesh->SetVisibleInRayTracing(false);
	}
#endif
	Mesh->bUseAsyncCooking = true;
	Mesh->SetMobility(EComponentMobility::Movable);
	Mesh->SetVisibility(false);
	// 45 km of land: never culled by its own bounds as the camera turns.
	Mesh->BoundsScale = 1.1f;
	RootComponent = Mesh;
}

void AOsdsRegionalTerrain::EndPlay(const EEndPlayReason::Type Reason)
{
	Job.Reset();
	Super::EndPlay(Reason);
}

void AOsdsRegionalTerrain::StartJob(const FIntPoint& Region)
{
#if !WITH_EDITOR
	if (!BaseMaterial)
	{
		BaseMaterial = LoadObject<UMaterialInterface>(nullptr, *MaterialPath(bGeometryAperture), nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (!BaseMaterial && bGeometryAperture)
		{
			// Select the matching mesh before starting the worker.
			UE_LOG(LogOsdsLandscape, Warning, TEXT("Cooked landscape aperture material unavailable; using the masked terrain"));
			bGeometryAperture = false;
			BaseMaterial = LoadObject<UMaterialInterface>(nullptr, *MaterialPath(), nullptr, LOAD_NoWarn | LOAD_Quiet);
		}
		if (!BaseMaterial)
		{
			Failed = Region;
			RetryAt = FPlatformTime::Seconds() + 300.0;
			return;
		}
	}
#endif
	const FOsdsAtlasConfig Config = FOsdsAtlasConfig::ResolveDefault();
	if (!Config.IsConfigured())
	{
		Failed = Region;
		RetryAt = FPlatformTime::Seconds() + 300.0;
		return;
	}
	Requested = Region;
	TSharedPtr<FJob, ESPMode::ThreadSafe> NewJob = MakeShared<FJob, ESPMode::ThreadSafe>();
	NewJob->Region = Region;
	Job = NewJob;
	Async(EAsyncExecution::ThreadPool, [NewJob, Config, bPhysicalAperture = bGeometryAperture]()
	{
		FJob& J = *NewJob;
		FOsdsAtlasRequest Request;
		Request.Command = TEXT("landscape");
		Request.Args = { FString::FromInt(J.Region.X), FString::FromInt(J.Region.Y) };
		Request.TimeoutSeconds = 180.0;
		const FOsdsAtlasResult Result = FOsdsAtlasClient::RunBlocking(Config, Request, nullptr);
		const TSharedPtr<FJsonObject> Doc = Result.IsOk() && Result.Json->Type == EJson::Object ? Result.Json->AsObject() : nullptr;
		FString Status, Grid, Aerial, MiddleName;
		double Radius = 0.0;
		if (!Doc.IsValid() || !Doc->TryGetStringField(TEXT("status"), Status) || Status != TEXT("available")
			|| !Doc->TryGetStringField(TEXT("grid"), Grid) || !Doc->TryGetNumberField(TEXT("radius"), Radius) || !FMath::IsNearlyEqual(Radius, RadiusM))
		{
			J.Why = Result.IsOk() ? FString::Printf(TEXT("status %s"), *Status) : Result.Describe();
			J.bDone = true;
			return;
		}
		Doc->TryGetNumberField(TEXT("requests"), J.Requests);
		Doc->TryGetNumberField(TEXT("maxError"), J.MaxErrorM);
		if (Grid != FString::Printf(TEXT("relief-tin-v4-%d-%d.bin"), J.Region.X, J.Region.Y)
			|| !ReadGrid(FPaths::Combine(Config.CacheDir, Grid), J.Positions, J.Indices))
		{
			J.Why = TEXT("bad grid file");
			J.bDone = true;
			return;
		}
		J.Outliers = RejectHeightOutliers(J.Positions);
		J.InputTriangles = J.Indices.Num() / 3;
		if (bPhysicalAperture)
		{
			// Twice Earth's radius in centimetres. Keep both render passes on the same surface.
			for (FVector& P : J.Positions) P.Z -= (P.X * P.X + P.Y * P.Y) / 1274200000.0;
		}
		// Smooth normals from the faces round each vertex.
		J.Normals.Init(FVector::ZeroVector, J.Positions.Num());
		for (int32 i = 0; i + 2 < J.Indices.Num(); i += 3)
		{
			const FVector& A = J.Positions[J.Indices[i]];
			const FVector& B = J.Positions[J.Indices[i + 1]];
			const FVector& C = J.Positions[J.Indices[i + 2]];
			FVector N = FVector::CrossProduct(C - A, B - A);
			if (N.Z < 0.0) N = -N;
			J.Normals[J.Indices[i]] += N;
			J.Normals[J.Indices[i + 1]] += N;
			J.Normals[J.Indices[i + 2]] += N;
		}
		for (FVector& N : J.Normals) N = N.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
		if (bPhysicalAperture)
		{
			const FBox2d LocalBounds(FVector2d(-AperturePartitionCm), FVector2d(AperturePartitionCm));
			TArray<int32> FarIndices;
			TArray<int32> LocalIndex;
			LocalIndex.Init(INDEX_NONE, J.Positions.Num());
			for (int32 I = 0; I < J.Indices.Num(); I += 3)
			{
				const int32* Face = J.Indices.GetData() + I;
				const FBox2d Bounds = TriangleBounds(J.Positions[Face[0]], J.Positions[Face[1]], J.Positions[Face[2]]);
				if (!LocalBounds.Intersect(Bounds))
				{
					FarIndices.Append(Face, 3);
					continue;
				}
				for (int32 Corner = 0; Corner < 3; ++Corner)
				{
					const int32 Vertex = Face[Corner];
					int32& Mapped = LocalIndex[Vertex];
					if (Mapped == INDEX_NONE)
					{
						Mapped = J.AperturePositions.Add(J.Positions[Vertex]);
						J.ApertureNormals.Add(J.Normals[Vertex]);
					}
					J.ApertureIndices.Add(Mapped);
				}
			}
			J.Indices = MoveTemp(FarIndices);
		}
		if (Doc->TryGetStringField(TEXT("aerial"), Aerial) && Aerial == FString::Printf(TEXT("relief-aerial-v1-%d-%d.jpg"), J.Region.X, J.Region.Y))
		{
			UOsdsWorldResources::DecodeImageFile(FPaths::Combine(Config.CacheDir, Aerial), J.Photo, J.PhotoW, J.PhotoH);
			UOsdsWorldResources::BuildMipChain(J.Photo, J.PhotoW, J.PhotoH, true, J.PhotoMips);
		}
		if (Doc->TryGetStringField(TEXT("middle"), MiddleName) && MiddleName == FString::Printf(TEXT("relief-middle-v1-%d-%d.jpg"), J.Region.X, J.Region.Y))
		{
			UOsdsWorldResources::DecodeImageFile(FPaths::Combine(Config.CacheDir, MiddleName), J.Middle, J.MiddleW, J.MiddleH);
			UOsdsWorldResources::BuildMipChain(J.Middle, J.MiddleW, J.MiddleH, true, J.MiddleMips);
		}
		// Snow on the ground now (RegionalSnow.gd): the helper's `snow` reads a day's MODIS snow
		// cover over the same 90 km square as a 256 px mask. NASA GIBS publishes a day two to
		// four days late, so the newest day it has within a week.
		for (int32 DaysBack = 1; DaysBack <= 7; ++DaysBack)
		{
			FOsdsAtlasRequest Snow;
			Snow.Command = TEXT("snow");
			const FString Date = (FDateTime::UtcNow() - FTimespan::FromDays(DaysBack)).ToString(TEXT("%Y-%m-%d"));
			Snow.Args = { FString::FromInt(J.Region.X), FString::FromInt(J.Region.Y), Date };
			Snow.TimeoutSeconds = 60.0;
			const FOsdsAtlasResult SnowResult = FOsdsAtlasClient::RunBlocking(Config, Snow, nullptr);
			const TSharedPtr<FJsonObject> SnowDoc = SnowResult.IsOk() && SnowResult.Json->Type == EJson::Object ? SnowResult.Json->AsObject() : nullptr;
			FString SnowStatus, Mask;
			if (!SnowDoc || !SnowDoc->TryGetStringField(TEXT("status"), SnowStatus) || SnowStatus != TEXT("available")) continue;
			J.SnowDate = Date;
			TArray<uint8> Png;
			if (SnowDoc->TryGetStringField(TEXT("mask"), Mask) && FBase64::Decode(Mask, Png))
			{
				const FString File = FPaths::Combine(Config.CacheDir, FString::Printf(TEXT("relief-snow-%d-%d-%s.png"), J.Region.X, J.Region.Y, *Date));
				if (FFileHelper::SaveArrayToFile(Png, *File))
				{
					UOsdsWorldResources::DecodeImageFile(File, J.Snow, J.SnowW, J.SnowH);
					UOsdsWorldResources::BuildMipChain(J.Snow, J.SnowW, J.SnowH, false, J.SnowMips);
				}
			}
			break;
		}
		J.bOk = true;
		J.bDone = true;
	});
}

void AOsdsRegionalTerrain::StartSharpPhotos()
{
	const FOsdsAtlasConfig Config = FOsdsAtlasConfig::ResolveDefault();
	if (!Config.IsConfigured() || SharpWanted == 0) return;
	TSharedPtr<FSharpJob, ESPMode::ThreadSafe> New = MakeShared<FSharpJob, ESPMode::ThreadSafe>();
	New->Region = Shown;
	SharpJob = New;
	--SharpTries;
	Async(EAsyncExecution::ThreadPool, [New, Config, Wanted = SharpWanted]()
	{
		FOsdsAtlasRequest Request;
		Request.Command = TEXT("landscape-photos");
		Request.Args = { FString::FromInt(New->Region.X), FString::FromInt(New->Region.Y) };
		Request.TimeoutSeconds = 170.0;
		const FOsdsAtlasResult Result = FOsdsAtlasClient::RunBlocking(Config, Request, nullptr);
		const TSharedPtr<FJsonObject> Doc = Result.IsOk() && Result.Json->Type == EJson::Object ? Result.Json->AsObject() : nullptr;
		for (int32 i = 0; Doc.IsValid() && i < 3 && !IsEngineExitRequested(); ++i)
		{
			FString Name;
			if (!(Wanted & (1 << i)) || !Doc->TryGetStringField(SharpKeys[i], Name)
				|| Name != FString::Printf(TEXT("relief-sharp-v1-%s-%d-%d.jpg"), SharpKeys[i], New->Region.X, New->Region.Y)) continue;
			TArray<FColor> Pixels;
			if (!UOsdsWorldResources::DecodeImageFile(FPaths::Combine(Config.CacheDir, Name), Pixels, New->W[i], New->H[i])) continue;
			UOsdsWorldResources::BuildMipChain(Pixels, New->W[i], New->H[i], true, New->Mips[i]);
			OsdsGroundSkin::Pack(New->Mips[i], New->W[i], New->H[i]);
		}
		New->bDone = true;
	});
}

void AOsdsRegionalTerrain::InstallSharpPhotos(FSharpJob& Done)
{
	OSDS_HITCH_SCOPE("landscape");
	if (Done.Region != Shown || !Material) return;
	static const TCHAR* Names[3] = { TEXT("Middle"), TEXT("Ring"), TEXT("Photo") };
	for (int32 i = 0; i < 3; ++i)
	{
		if (Done.Mips[i].IsEmpty()) continue;
		UTexture2D* Texture = UOsdsWorldResources::CreateTextureFromMips(this, MakeUniqueObjectName(this, UTexture2D::StaticClass(), TEXT("T_OsdsLandscapeSharp")),
			MoveTemp(Done.Mips[i]), Done.W[i], Done.H[i], true, false);
		if (!Texture) continue;
		Textures.Add(Texture);
		Material->SetTextureParameterValue(Names[i], Texture);
		Material->SetScalarParameterValue(*(FString(TEXT("Has")) + Names[i]), 1.f);
		SharpWanted &= ~(1 << i);
	}
	UE_LOG(LogOsdsLandscape, Display, TEXT("Landscape %d_%d sharp photographs: middle %s, ring %s, all %s"), Shown.X, Shown.Y,
		SharpWanted & 1 ? TEXT("no") : TEXT("yes"), SharpWanted & 2 ? TEXT("no") : TEXT("yes"), SharpWanted & 4 ? TEXT("no") : TEXT("yes"));
}

void AOsdsRegionalTerrain::Install(FJob& Done)
{
	OSDS_HITCH_SCOPE("landscape");
#if WITH_EDITOR
	if (!BaseMaterial)
	{
		if (FApp::CanEverRender())
		{
			BaseMaterial = BuildMaterial(this, TEXT("M_OsdsLandscape"), RF_Transient, bGeometryAperture);
		}
	}
#endif
	const double InstallBegin = FPlatformTime::Seconds();
	TArray<FVector2D> UV;
	UV.SetNumUninitialized(Done.Positions.Num());
	for (int32 i = 0; i < Done.Positions.Num(); ++i)
	{
		UV[i] = FVector2D(Done.Positions[i].X, Done.Positions[i].Y) / (2.0 * RadiusM * 100.0) + FVector2D(0.5, 0.5);
	}
	Mesh->ClearAllMeshSections();
	Mesh->CreateMeshSection(0, Done.Positions, Done.Indices, Done.Normals, UV, TArray<FColor>(), TArray<FProcMeshTangent>(), false);
	const double MeshMs = (FPlatformTime::Seconds() - InstallBegin) * 1000.0;
	Textures.Reset();
	if (BaseMaterial)
	{
		Material = UMaterialInstanceDynamic::Create(BaseMaterial, this);
		Material->SetScalarParameterValue(TEXT("RadiusCm"), static_cast<float>(RadiusM * 100.0));
		// The grass field (world-detail-methods.md), as on the ground tiles: on unless
		// -OsdsNoGrassField; the dry share from -OsdsGrassDry=0..1, else the climate and month.
		static const bool bGrassField = !FParse::Param(FCommandLine::Get(), TEXT("OsdsNoGrassField"));
		float GrassDry = 0.f, Dormant = 0.f;
		const bool bDryOverride = FParse::Value(FCommandLine::Get(), TEXT("OsdsGrassDry="), GrassDry);
		if (bDryOverride)
		{
			Dormant = OsdsClimate::DormantShareOfDry(FMath::Clamp(GrassDry, 0.f, 1.f));
		}
		else if (Streamer.IsValid() && Streamer->GetFrame().IsValid())
		{
			// The region's climate class and the month, as the tiles' context records take them.
			double Lon = 0.0, Lat = 0.0;
			Streamer->GetFrame().WorldCmToLonLat(FVector::ZeroVector, Lon, Lat);
			const uint8 Koppen = OsdsClimate::KoppenAt(Lat, Lon);
			GrassDry = OsdsClimate::GrassDry(Koppen, NAME_None, Lat, OsdsCellContext::CurrentMonth());
			Dormant = OsdsClimate::DormantShare(Koppen, NAME_None, Lat, OsdsCellContext::CurrentMonth());
		}
		// The field noise the grass field reads; without it (no streamer yet) the grass field stays off.
		const AOsdsWorldStreamer* NoiseFrom = Streamer.Get();
		UTexture2D* Noise = NoiseFrom && NoiseFrom->Resources ? NoiseFrom->Resources->FieldNoiseTexture.Get() : nullptr;
		if (Noise) Material->SetTextureParameterValue(TEXT("FieldNoise"), Noise);
		Material->SetScalarParameterValue(TEXT("GrassField"), bGrassField && Noise ? 1.f : 0.f);
		Material->SetScalarParameterValue(TEXT("GrassDry"), FMath::Clamp(GrassDry, 0.f, 1.f));
		Material->SetScalarParameterValue(TEXT("Dormant"), Dormant);
		if (Done.PhotoMips.Num() > 0)
		{
			UTexture2D* Photo = UOsdsWorldResources::CreateTextureFromMips(this, TEXT("T_OsdsLandscapePhoto"), MoveTemp(Done.PhotoMips), Done.PhotoW, Done.PhotoH, true, false);
			Textures.Add(Photo);
			Material->SetTextureParameterValue(TEXT("Photo"), Photo);
			Material->SetScalarParameterValue(TEXT("HasPhoto"), 1.f);
		}
		if (Done.MiddleMips.Num() > 0)
		{
			UTexture2D* MiddlePhoto = UOsdsWorldResources::CreateTextureFromMips(this, TEXT("T_OsdsLandscapeMiddle"), MoveTemp(Done.MiddleMips), Done.MiddleW, Done.MiddleH, true, false);
			Textures.Add(MiddlePhoto);
			Material->SetTextureParameterValue(TEXT("Middle"), MiddlePhoto);
			Material->SetScalarParameterValue(TEXT("HasMiddle"), 1.f);
		}
		SnowMask = Done.Snow;
		SnowMaskSize = Done.Snow.Num() > 0 ? Done.SnowW : 0;
		NextSnowGround = 0.0;
		if (Done.SnowMips.Num() > 0)
		{
			UTexture2D* SnowTexture = UOsdsWorldResources::CreateTextureFromMips(this, TEXT("T_OsdsLandscapeSnow"), MoveTemp(Done.SnowMips), Done.SnowW, Done.SnowH, false, false);
			Textures.Add(SnowTexture);
			Material->SetTextureParameterValue(TEXT("Snow"), SnowTexture);
			Material->SetScalarParameterValue(TEXT("HasSnow"), 1.f);
		}
		Mesh->SetMaterial(0, Material);
	}
	if (bGeometryAperture)
	{
		if (!ApertureMesh)
		{
			ApertureMesh = NewObject<UProceduralMeshComponent>(this, TEXT("LandscapeLocal"));
			ApertureMesh->SetupAttachment(Mesh);
			ApertureMesh->SetMobility(EComponentMobility::Movable);
			ApertureMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			ApertureMesh->SetCastShadow(false);
			ApertureMesh->SetVisibleInRayTracing(Mesh->bVisibleInRayTracing);
			AddInstanceComponent(ApertureMesh);
			ApertureMesh->RegisterComponent();
		}
		ApertureMesh->SetMaterial(0, Material);
		AperturePositions = MoveTemp(Done.AperturePositions);
		ApertureNormals = MoveTemp(Done.ApertureNormals);
		ApertureIndices = MoveTemp(Done.ApertureIndices);
		bApertureInstalled = false;
	}
	Triangles = Done.InputTriangles;
	Shown = Done.Region;
	SharpJob.Reset();
	SharpWanted = 7;
	SharpTries = 5;
	NextSharp = 0.0;
	Failed = FIntPoint(-1, -1);
	UE_LOG(LogOsdsLandscape, Display, TEXT("Landscape %d_%d: %d triangles to %.0f km, %.0f m tolerance, photo %s, middle %s, snow of %s %s, %d requests, install %.1f ms on the game thread (mesh %.1f ms, photo %dx%d, middle %dx%d)"),
		Shown.X, Shown.Y, Triangles, RadiusM / 1000.0, Done.MaxErrorM, Done.Photo.Num() ? TEXT("yes") : TEXT("no"), Done.Middle.Num() ? TEXT("yes") : TEXT("no"),
		*Done.SnowDate, Done.Snow.Num() ? TEXT("seen") : TEXT("none"), Done.Requests,
		(FPlatformTime::Seconds() - InstallBegin) * 1000.0, MeshMs, Done.PhotoW, Done.PhotoH, Done.MiddleW, Done.MiddleH);
#if !UE_BUILD_SHIPPING
	UE_LOG(LogOsdsLandscape, Display, TEXT("LANDSCAPE_RENDER region=%d_%d ray_tracing_visible=%d main_pass=%d"),
		Shown.X, Shown.Y, Mesh->bVisibleInRayTracing, Mesh->bRenderInMainPass);
#endif
}

void AOsdsRegionalTerrain::CutVisibleTileFootprints(TConstArrayView<FIntPoint> SortedTiles, const FIntPoint& RegionCentre, double TileSideCm,
	TArray<FVector>& Positions, TArray<FVector>& Normals, TArray<int32>& Indices)
{
	// Cut rectangles of adjoining tiles together. Keep uncovered cells between installed tiles.
	TSet<FIntPoint> Remaining;
	for (const FIntPoint& Id : SortedTiles) Remaining.Add(Id);
	for (const FIntPoint& Id : SortedTiles)
	{
		if (!Remaining.Contains(Id)) continue;
		int32 EndX = Id.X + 1;
		while (Remaining.Contains(FIntPoint(EndX, Id.Y))) ++EndX;
		int32 EndY = Id.Y + 1;
		for (;; ++EndY)
		{
			bool bCompleteRow = true;
			for (int32 X = Id.X; X < EndX && bCompleteRow; ++X)
				bCompleteRow = Remaining.Contains(FIntPoint(X, EndY));
			if (!bCompleteRow) break;
		}
		for (int32 Y = Id.Y; Y < EndY; ++Y)
		for (int32 X = Id.X; X < EndX; ++X)
			Remaining.Remove(FIntPoint(X, Y));
		const FVector2d Min = FVector2d(Id - RegionCentre) * TileSideCm;
		const FVector2d Max = FVector2d(FIntPoint(EndX, EndY) - RegionCentre) * TileSideCm;
		CutTileFootprint(FBox2d(Min, Max), Positions, Normals, Indices);
	}
}

void AOsdsRegionalTerrain::UpdateAperture(const FOsdsWorldFrame& Frame, const FIntPoint& FocusTile)
{
	const FIntPoint RegionCentre = Shown * 8 + FIntPoint(4, 4);
	const double Side = Frame.TileSizeCm();
	const FBox2d Partition(FVector2d(-AperturePartitionCm), FVector2d(AperturePartitionCm));
	TArray<FIntPoint>& Ready = ApertureCandidates;
	Streamer->GatherVisibleTerrainTiles(Ready);
	Ready.RemoveAll([&](const FIntPoint& Id)
	{
		const FVector2d Min = FVector2d(Id - RegionCentre) * Side;
		return !Partition.Intersect(FBox2d(Min, Min + FVector2d(Side)));
	});
	Ready.Sort([](const FIntPoint& A, const FIntPoint& B) { return A.Y == B.Y ? A.X < B.X : A.Y < B.Y; });
	if (bApertureInstalled && Ready == ApertureTiles) return;

	const double Begin = FPlatformTime::Seconds();
	TArray<FVector> Positions = AperturePositions;
	TArray<FVector> Normals = ApertureNormals;
	TArray<int32> Indices = ApertureIndices;
	CutVisibleTileFootprints(Ready, RegionCentre, Side, Positions, Normals, Indices);
	// The far land is coarse (up to 46 m off in the Rockies): where it stands above the driving tiles' edge, the sky
	// showed in between. It hangs down to close that (150 m: three times the worst error).
	AddApertureSkirts(Ready, RegionCentre, Side, 15000.0, Positions, Normals, Indices);
	const double ClipMs = (FPlatformTime::Seconds() - Begin) * 1000.0;
	if (Indices.IsEmpty()) ApertureMesh->ClearMeshSection(0);
	else ApertureMesh->CreateMeshSection(0, Positions, Indices, Normals, TArray<FVector2D>(), TArray<FColor>(), TArray<FProcMeshTangent>(), false);
	Swap(ApertureTiles, ApertureCandidates);
	bApertureInstalled = true;
	const IConsoleVariable* HardwareLumen = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Lumen.HardwareRayTracing"));
	UE_LOG(LogOsdsLandscape, Display, TEXT("LANDSCAPE_APERTURE region=%d_%d focus=%d_%d ready_tiles=%d far_tris=%d local_tris=%d clip_ms=%.2f total_ms=%.2f far_rt=%d local_rt=%d hardware_lumen=%d"),
		Shown.X, Shown.Y, FocusTile.X, FocusTile.Y, ApertureTiles.Num(), Triangles - ApertureIndices.Num() / 3, Indices.Num() / 3,
		ClipMs, (FPlatformTime::Seconds() - Begin) * 1000.0, Mesh->bVisibleInRayTracing, ApertureMesh->bVisibleInRayTracing, HardwareLumen ? HardwareLumen->GetInt() : -1);
}

void AOsdsRegionalTerrain::SetTerrainVisibility(bool bVisible)
{
	// Propagating visibility dirties child render state even when the flags already match.
	Mesh->SetVisibility(bVisible, false);
	if (ApertureMesh) ApertureMesh->SetVisibility(bVisible, false);
}

void AOsdsRegionalTerrain::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	OSDS_HITCH_SCOPE("landscape");
	AOsdsWorldStreamer* Stream = Streamer.Get();
	const APlayerController* Player = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	const APawn* Car = Player ? Player->GetPawn() : nullptr;
	if (!Stream || !Stream->GetFrame().IsValid())
	{
		SetTerrainVisibility(false);
		return;
	}
	const FOsdsWorldFrame& Frame = Stream->GetFrame();
	// A new place: the old land goes at once.
	if (Stream->GetTitle() != SeenTitle)
	{
		SeenTitle = Stream->GetTitle();
		Shown = FIntPoint(-1, -1);
		Requested = FIntPoint(-1, -1);
		SetTerrainVisibility(false);
		// The land's material now, behind the loading screen: its first photographs may arrive while driving (#278).
		if (!BaseMaterial && FApp::CanEverRender())
		{
#if WITH_EDITOR
			BaseMaterial = BuildMaterial(this, TEXT("M_OsdsLandscape"), RF_Transient, bGeometryAperture);
#else
			BaseMaterial = LoadObject<UMaterialInterface>(nullptr, *MaterialPath(bGeometryAperture), nullptr, LOAD_NoWarn | LOAD_Quiet); // missing: StartJob falls back
#endif
		}
	}
	const double Now = FPlatformTime::Seconds();
	if (Job.IsValid() && Job->bDone)
	{
		const TSharedPtr<FJob, ESPMode::ThreadSafe> Done = Job;
		Job.Reset();
		if (Done->bOk && Done->Region == Requested)
		{
			Install(*Done);
		}
		else if (!Done->bOk)
		{
			UE_LOG(LogOsdsLandscape, Warning, TEXT("Landscape %d_%d unavailable: %s"), Done->Region.X, Done->Region.Y, *Done->Why);
			Failed = Done->Region;
			RetryAt = Now + 45.0;
		}
	}
	if (!Car)
	{
		SetTerrainVisibility(false);
		return;
	}
	const FIntPoint Tile = Frame.TileAtWorldCm(Car->GetActorLocation());
	const FIntPoint Here(FMath::FloorToInt(Tile.X / 8.0), FMath::FloorToInt(Tile.Y / 8.0));
	if (Shown.X >= 0)
	{
		// The mesh's centre is the north-west corner of the region's middle tile.
		const FVector Centre = Frame.TileOriginCm(Shown * 8 + FIntPoint(4, 4));
		const FVector Position(Centre.X, Centre.Y, 0.0);
		if (GetActorLocation() != Position) SetActorLocation(Position);
		const bool bNear = FVector::Dist2D(Centre, Car->GetActorLocation()) < LandscapeVisibilityRadiusCm;
		if (bNear && ApertureMesh) UpdateAperture(Frame, Tile);
		SetTerrainVisibility(bNear);
	}
	if (SharpJob.IsValid() && SharpJob->bDone)
	{
		const TSharedPtr<FSharpJob, ESPMode::ThreadSafe> Done = SharpJob;
		SharpJob.Reset();
		InstallSharpPhotos(*Done);
		NextSharp = Now + 60.0; // what the service did not give, again in a minute
	}
	else if (!SharpJob.IsValid() && !Job.IsValid() && Shown == Here && SharpWanted != 0 && SharpTries > 0 && Now >= NextSharp)
	{
		StartSharpPhotos();
	}
	if (Now >= NextSnowGround)
	{
		NextSnowGround = Now + 2.0;
		ApplySnowToTiles();
	}
	if (Shown == Here || Job.IsValid() || (Failed == Here && Now < RetryAt) || Now < NextPoll)
	{
		return;
	}
	NextPoll = Now + 0.9;
	// Wait for the driving tiles first: they matter more (RegionalTerrain.gd: 4 tiles).
	if (Stream->NumTiles() < 4)
	{
		return;
	}
	StartJob(Here);
}

void AOsdsRegionalTerrain::ApplySnowToTiles()
{
	// Snow on the near ground too (RegionalSnow.gd): each driving tile's ground takes the
	// snow cover the 500 m mask has under its middle.
	AOsdsWorldStreamer* Stream = Streamer.Get();
	if (!Stream || Shown.X < 0) return;
	const FOsdsWorldFrame& Frame = Stream->GetFrame();
	const FVector Centre = Frame.TileOriginCm(Shown * 8 + FIntPoint(4, 4));
	for (int32 X = Shown.X * 8 - 8; X < Shown.X * 8 + 16; ++X)
	for (int32 Y = Shown.Y * 8 - 8; Y < Shown.Y * 8 + 16; ++Y)
	{
		AOsdsWorldTile* Tile = Stream->GetTile(FIntPoint(X, Y));
		if (!Tile) continue;
		const int32 Terrain = static_cast<int32>(EOsdsTileLayer::Terrain);
		UMaterialInstanceDynamic* Ground = Tile->Materials.IsValidIndex(Terrain) ? Tile->Materials[Terrain].Get() : nullptr;
		if (!Ground) continue;
		double Cover = 0.0;
		if (SnowMaskSize > 0)
		{
			const FVector Mid = Tile->GetActorLocation() + FVector(Frame.TileSizeCm() * 0.5, Frame.TileSizeCm() * 0.5, 0.0) - Centre;
			const FVector2D UV = FVector2D(Mid.X, Mid.Y) / (2.0 * RadiusM * 100.0) + FVector2D(0.5, 0.5);
			const int32 Px = FMath::Clamp(FMath::FloorToInt(UV.X * SnowMaskSize), 0, SnowMaskSize - 1);
			const int32 Py = FMath::Clamp(FMath::FloorToInt(UV.Y * SnowMaskSize), 0, SnowMaskSize - 1);
			Cover = FMath::SmoothStep(0.38, 0.76, SnowMask[Py * SnowMaskSize + Px].R / 255.0);
		}
		Ground->SetScalarParameterValue(TEXT("SnowCover"), static_cast<float>(Cover));
	}
}
