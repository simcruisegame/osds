// Copyright OSDS contributors. All Rights Reserved.

#include "OsdsThin.h"

#include <atomic>

#include "HAL/IConsoleManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/App.h"
#include "OsdsVenueMeshes.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "World/OsdsTileBuilder.h"

#if WITH_EDITOR
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionPixelDepth.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionVertexColor.h"
#include "Materials/MaterialExpressionVertexNormalWS.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogOsdsThin, Log, All);

namespace
{
	TAutoConsoleVariable<int32> CVarThinFade(TEXT("osds.World.ThinFade"), 1,
		TEXT("Fences' wire mesh, fence cables and overhead wires fade to an even veil when thinner than a pixel, in new tiles: 1 on, 0 off (they break into dots)."), ECVF_Default);

	/** A drawn game without the material (a package saved before it): the old geometry stays. */
	std::atomic<bool> bNoMaterial{ false };

	constexpr float KindWire = 0.f, KindMesh = 1.f; // UV1.x

	int32 AddVertex(FOsdsMeshData& Out, const FVector3d& P, const FVector& N, const FLinearColor& C, const FVector2D& UV0, const FVector2D& UV1, const FVector2D& UV2)
	{
		const int32 I = Out.Add(FVector(P * 100.0), N, C, UV0, UV1);
		Out.UV2.Add(UV2);
		return I;
	}

#if WITH_EDITOR
	template <typename T>
	T* AddExpression(UMaterial* Material)
	{
		T* Expression = NewObject<T>(Material);
		Material->GetExpressionCollection().AddExpression(Expression);
		return Expression;
	}
	void AddInput(UMaterialExpressionCustom* Custom, const TCHAR* Name, UMaterialExpression* Expression, int32 OutputIndex = 0)
	{
		FCustomInput Input;
		Input.InputName = Name;
		Input.Input.Connect(OutputIndex, Expression);
		Custom->Inputs.Add(Input);
	}
	UMaterialExpression* TexCoord(UMaterial* Material, int32 Index)
	{
		UMaterialExpressionTextureCoordinate* T = AddExpression<UMaterialExpressionTextureCoordinate>(Material);
		T->CoordinateIndex = Index;
		return T;
	}
	UMaterialExpression* CameraRelative(UMaterial* Material, EWorldPositionIncludedOffsets Offsets)
	{
		UMaterialExpressionWorldPosition* P = AddExpression<UMaterialExpressionWorldPosition>(Material);
		P->WorldPositionShaderOffset = Offsets;
		return P;
	}

	// A wire's ribbon: its middle moved to face the camera, as wide as the wire and a pixel more to each side. UV0.y is the
	// side (-1, 1), UV1.y half the wire's thickness in metres; the normal lies flat, square to the wire. Centimetres.
	// A fence's mesh (UV1.y its draw distance, UV0.y the height in metres) stands still, and folds down to its foot 12 m past
	// that distance: no pixels to shade, and no triangle reaches back to where any of it shows (a panel's diagonal is under 8 m).
	const TCHAR* WidenCode = TEXT(R"HLSL(
if (UV1.x > 0.5)
{
	float gone = UV1.y * ViewScale * 100.0 + 1200.0;
	return float3(0.0, 0.0, length(P - ResolvedView.TranslatedWorldCameraOrigin) > gone ? -UV0.y * 100.0 : 0.0);
}
float side = UV0.y, hw = UV1.y * 100.0;
float3 mid = P - ResolvedView.TranslatedWorldCameraOrigin - float3(0.0, 0.0, side * hw);
float px = max(dot(mid, ResolvedView.ViewForward), 10.0) * 2.0 * ResolvedView.ClipToView[1][1] * ResolvedView.ViewSizeAndInvSize.w;
float3 along = cross(N, float3(0.0, 0.0, 1.0));
float3 across = cross(along, mid);
float len = length(across);
across = len > 1e-3 * length(mid) ? across / len : float3(0.0, 0.0, 1.0);
return across * (side * (hw + px)) - float3(0.0, 0.0, side * hw);
)HLSL");

	// The share of the pixel the wire or the mesh covers (WireShare, MeshShare, SlantWidth and DrawnShare say the same in C++).
	const TCHAR* ShareCode = TEXT(R"HLSL(
if (UV1.x < 0.5)
{
	float hw = UV1.y * 100.0;
	float px = max(Depth, 10.0) * 2.0 * ResolvedView.ClipToView[1][1] * ResolvedView.ViewSizeAndInvSize.w;
	float off = abs(UV0.y) * (hw + px) / px, h = hw / px;
	return saturate(min(h, off + 0.5) - max(-h, off - 0.5));
}
float3 v = P - ResolvedView.TranslatedWorldCameraOrigin;
float drawn = saturate((UV1.y * ViewScale * 100.0 - length(v)) / 3000.0); // FadeM
v = normalize(v);
float3 n = normalize(N);
float into = max(abs(dot(v, n)), 0.02);
float2 lean = float2(dot(v, normalize(cross(n, float3(0.0, 0.0, 1.0)))), v.z) / into;
float2 slant = float2(lean.x + lean.y, lean.x - lean.y) * 0.70710678;
float2 w = saturate(UV2.y / UV2.x * sqrt(1.0 + slant * slant));
float2 g = float2(UV0.x + UV0.y, UV0.x - UV0.y) * 0.70710678 / UV2.x;
float2 gx = ddx(g), gy = ddy(g);
float2 f = max(sqrt(gx * gx + gy * gy), 1e-4);
float2 a = g - 0.5 * f, b = g + 0.5 * f;
float2 share = ((floor(b) * w + min(frac(b), w)) - (floor(a) * w + min(frac(a), w))) / f;
share = lerp(share, w, smoothstep(0.25, 0.5, f));
return drawn * (1.0 - (1.0 - share.x) * (1.0 - share.y));
)HLSL");

	UMaterial* BuildMaterial()
	{
		UMaterial* Material = NewObject<UMaterial>(GetTransientPackage(), TEXT("M_OsdsThinBuild"), RF_Transient);
		Material->BlendMode = BLEND_Translucent;
		Material->SetShadingModel(MSM_DefaultLit);
		Material->TranslucencyLightingMode = TLM_VolumetricNonDirectional; // as the tyre smoke: one look-up, sun, sky and lamps
		Material->TranslucencyPass = MTP_BeforeDOF; // in the picture before any upscaler sees it
		Material->TwoSided = true;
		UMaterialExpressionVertexColor* Colour = AddExpression<UMaterialExpressionVertexColor>(Material);
		UMaterialExpression* Normal = AddExpression<UMaterialExpressionVertexNormalWS>(Material);
		UMaterialExpression* UV0 = TexCoord(Material, 0);
		UMaterialExpression* UV1 = TexCoord(Material, 1);
		UMaterialExpressionScalarParameter* ViewScale = AddExpression<UMaterialExpressionScalarParameter>(Material);
		ViewScale->ParameterName = OsdsThin::ViewScaleName;
		ViewScale->DefaultValue = 1.f;
		UMaterialExpressionCustom* Widen = AddExpression<UMaterialExpressionCustom>(Material);
		Widen->Description = TEXT("OSDS thin things: width");
		Widen->OutputType = CMOT_Float3;
		Widen->Inputs.Reset();
		Widen->Code = WidenCode;
		AddInput(Widen, TEXT("P"), CameraRelative(Material, WPT_CameraRelativeNoOffsets));
		AddInput(Widen, TEXT("N"), Normal);
		AddInput(Widen, TEXT("UV0"), UV0);
		AddInput(Widen, TEXT("UV1"), UV1);
		AddInput(Widen, TEXT("ViewScale"), ViewScale);
		UMaterialExpressionCustom* Share = AddExpression<UMaterialExpressionCustom>(Material);
		Share->Description = TEXT("OSDS thin things: share of the pixel");
		Share->OutputType = CMOT_Float1;
		Share->Inputs.Reset();
		Share->Code = ShareCode;
		AddInput(Share, TEXT("P"), CameraRelative(Material, WPT_CameraRelative));
		AddInput(Share, TEXT("N"), Normal);
		AddInput(Share, TEXT("UV0"), UV0);
		AddInput(Share, TEXT("UV1"), UV1);
		AddInput(Share, TEXT("ViewScale"), ViewScale);
		AddInput(Share, TEXT("UV2"), TexCoord(Material, 2));
		AddInput(Share, TEXT("Depth"), AddExpression<UMaterialExpressionPixelDepth>(Material));
		UMaterialEditorOnlyData* Data = Material->GetEditorOnlyData();
		Data->BaseColor.Connect(0, Colour);
		Data->Opacity.Connect(0, Share);
		Data->WorldPositionOffset.Connect(0, Widen);
		Material->PostEditChange();
		return Material;
	}
#endif
}

bool OsdsThin::IsOn()
{
	return CVarThinFade.GetValueOnAnyThread() != 0 && !bNoMaterial.load(std::memory_order_relaxed);
}

const TCHAR* OsdsThin::MaterialPath()
{
	return TEXT("/Game/World/Materials/M_OsdsThin.M_OsdsThin");
}

UMaterialInterface* OsdsThin::Material()
{
	static TStrongObjectPtr<UMaterialInterface> Cached;
	if (!Cached.IsValid())
	{
#if WITH_EDITOR
		Cached.Reset(BuildMaterial());
#else
		Cached.Reset(LoadObject<UMaterialInterface>(nullptr, MaterialPath(), nullptr, LOAD_NoWarn | LOAD_Quiet));
#endif
	}
	return Cached.Get();
}

UMaterialInterface* OsdsThin::DrawnMaterial()
{
	static TStrongObjectPtr<UMaterialInstanceDynamic> Drawn;
	if (!Drawn.IsValid())
	{
		UMaterialInterface* Base = Material();
		if (!Base) return nullptr;
		Drawn.Reset(UMaterialInstanceDynamic::Create(Base, GetTransientPackage()));
		IConsoleVariable* Scale = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ViewDistanceScale"));
		if (Drawn.IsValid() && Scale)
		{
			// The engine scales the posts' distance by it; the graphics menu changes it while driving.
			auto Take = [](IConsoleVariable* Var) { if (Drawn.IsValid()) Drawn->SetScalarParameterValue(ViewScaleName, FMath::Max(Var->GetFloat(), 0.f)); };
			Take(Scale);
			Scale->OnChangedDelegate().AddLambda(Take);
		}
	}
	return Drawn.Get();
}

void OsdsThin::Warm()
{
	if (!FApp::CanEverRender()) return;
	const bool bMissing = Material() == nullptr;
	bNoMaterial.store(bMissing, std::memory_order_relaxed);
	UE_CLOG(bMissing, LogOsdsThin, Error, TEXT("No material for thin things (run the OsdsBuildWorldMaterials commandlet): fences and wires are drawn the old way"));
}

void OsdsThin::AddWire(FOsdsMeshData& Out, const FVector3d& A, const FVector3d& B, double ThickM, const FLinearColor& Colour)
{
	const FVector2d T = FVector2d(B.X - A.X, B.Y - A.Y).GetSafeNormal();
	if (T.IsNearlyZero()) return; // straight up: none of ours are, and the ribbon needs a way along
	const FVector N(-T.Y, T.X, 0.0);
	const FVector3d Half(0.0, 0.0, 0.5 * ThickM);
	const double L = FVector3d::Dist(A, B);
	const FVector2D Kind(KindWire, 0.5 * ThickM), None(1.0, 0.0);
	const int32 I0 = AddVertex(Out, A - Half, N, Colour, FVector2D(0.0, -1.0), Kind, None), I1 = AddVertex(Out, B - Half, N, Colour, FVector2D(L, -1.0), Kind, None);
	const int32 I2 = AddVertex(Out, B + Half, N, Colour, FVector2D(L, 1.0), Kind, None), I3 = AddVertex(Out, A + Half, N, Colour, FVector2D(0.0, 1.0), Kind, None);
	Out.Quad(I0, I1, I2, I3, N);
}

void OsdsThin::AddMesh(FOsdsMeshData& Out, const FVector3d& Foot0, const FVector3d& Foot1, const FVector3d& Up, double DrawM, const FLinearColor& Colour)
{
	const FVector2d T = FVector2d(Foot1.X - Foot0.X, Foot1.Y - Foot0.Y).GetSafeNormal();
	if (T.IsNearlyZero()) return;
	const FVector N(-T.Y, T.X, 0.0);
	const double L = FVector3d::Dist(Foot0, Foot1), H = Up.Size();
	const FVector2D Kind(KindMesh, DrawM), Weave(MeshPitchM, MeshWireM);
	const int32 I0 = AddVertex(Out, Foot0, N, Colour, FVector2D(0.0, 0.0), Kind, Weave), I1 = AddVertex(Out, Foot1, N, Colour, FVector2D(L, 0.0), Kind, Weave);
	const int32 I2 = AddVertex(Out, Foot1 + Up, N, Colour, FVector2D(L, H), Kind, Weave), I3 = AddVertex(Out, Foot0 + Up, N, Colour, FVector2D(0.0, H), Kind, Weave);
	Out.Quad(I0, I1, I2, I3, N);
}

void OsdsThin::AddFencePanels(FOsdsTileBuild& Build)
{
	const FLinearColor Galvanised = OsdsVenueMeshes::Rgb(134, 138, 140); // as the fence models' wire
	for (const FOsdsVenueInstance& I : Build.VenueInstances)
	{
		const bool bCatch = I.Kind == EOsdsVenueMesh::CatchFence;
		if (!bCatch && I.Kind != EOsdsVenueMesh::LowFence) continue;
		// The panel's own corners, placed as AOsdsWorldTile places the instance.
		const FTransform At(FRotator(I.PitchDeg, I.YawDeg, 0.0), I.LocationCm, FVector(I.Scale));
		const double HalfCm = 50.0 * (bCatch ? OsdsVenueMeshes::FencePanelM : OsdsVenueMeshes::LowFencePanelM);
		const double TopCm = 100.0 * (bCatch ? OsdsVenueMeshes::CatchFenceM : OsdsVenueMeshes::LowFenceM);
		const FVector3d F0 = At.TransformPosition(FVector(-HalfCm, 0.0, 0.0)) / 100.0, F1 = At.TransformPosition(FVector(HalfCm, 0.0, 0.0)) / 100.0;
		const FVector3d T0 = At.TransformPosition(FVector(-HalfCm, 0.0, TopCm)) / 100.0;
		AddMesh(Build.Thin, F0, F1, T0 - F0, OsdsVenueMeshes::Info(I.Kind).CullM, Galvanised);
	}
}

TArray<int32> OsdsThin::DrawnTriangles(const FOsdsMeshData& Props)
{
	TArray<int32> Out;
	Out.Reserve(Props.Indices.Num());
	for (int32 I = 0; I + 2 < Props.Indices.Num(); I += 3)
	{
		const int32 V = Props.Indices[I];
		if (Props.UV1.IsValidIndex(V) && Props.UV1[V].X == SolidOnly) continue;
		Out.Append(&Props.Indices[I], 3);
	}
	return Out;
}

double OsdsThin::WireShare(double Off, double Wide)
{
	const double X = FMath::Abs(Off), H = 0.5 * Wide;
	return FMath::Clamp(FMath::Min(H, X + 0.5) - FMath::Max(-H, X - 0.5), 0.0, 1.0);
}

double OsdsThin::MeshShare(double U, double F, double W)
{
	const double Px = FMath::Max(F, 1e-4);
	auto Sum = [W](double X) { return FMath::FloorToDouble(X) * W + FMath::Min(X - FMath::FloorToDouble(X), W); };
	const double Share = (Sum(U + 0.5 * Px) - Sum(U - 0.5 * Px)) / Px;
	return FMath::Lerp(Share, W, FMath::SmoothStep(0.25, 0.5, F));
}

double OsdsThin::DrawnShare(double DistanceM, double DrawM, double ViewScale)
{
	return FMath::Clamp((DrawM * ViewScale - DistanceM) / FadeM, 0.0, 1.0);
}

double OsdsThin::SlantWidth(double Slant)
{
	return FMath::Sqrt(1.0 + Slant * Slant);
}
