// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsUiPanel.h"

#include "Gameplay/OsdsUiTheme.h"

#include "CanvasItem.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/App.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

#if WITH_EDITOR
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionVertexColor.h"
#endif

namespace
{
	// UV runs 0 to 1 over the panel, so its size in pixels is one over the slope of UV. Sty: 0 carbon, 1 aluminium,
	// 2 smoked. Rad, Scl: the corner radius and the size of a 1080p pixel, in pixels. The look is our own drawing:
	// a 2x2 twill whose tows shine along or across the light, long grain in the metal, a chamfer lit from above.
	const TCHAR* PanelCode = TEXT(R"HLSL(
float2 sizePx = 1.0 / max(float2(length(float2(ddx(UV.x), ddy(UV.x))), length(float2(ddx(UV.y), ddy(UV.y)))), 1e-5);
float2 p = UV * sizePx;
float2 at = p / Scl;
float2 halfPx = 0.5 * sizePx;
float r = min(Rad, min(halfPx.x, halfPx.y));
float2 q = abs(p - halfPx) - (halfPx - r);
float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
// Twill: each tow passes over two and under two, one step on in the next row.
const float T = 6.0;
float2 cell = floor(at / T);
float2 f = at / T - cell - 0.5;
bool warp = fmod(cell.x + cell.y, 4.0) < 2.0;
float across = warp ? f.x : f.y;
float along = (warp ? fmod(at.y / T + cell.x, 4.0) : fmod(at.x / T + cell.y + 2.0, 4.0)) * 0.5 - 0.5;
float light = dot(at, float2(0.55, 0.83)) / 420.0 * 2.1 + 0.4;
float shine = warp ? sin(light) * 0.5 + 0.5 : cos(light) * 0.5 + 0.5;
float tow = saturate((1.0 - 3.0 * across * across) * (0.75 + 0.25 * cos(along * 3.14159)));
float carbon = 0.012 + 0.056 * shine * tow;
// Brushed metal: long grain along the panel.
float row = floor(at.y);
float g1 = frac(sin(row * 12.9898) * 43758.5453);
float g2 = frac(sin(row * 78.233 + floor(at.x / 90.0) * 37.719) * 24634.6345);
float grain = 0.6 * g1 + 0.4 * g2 - 0.5;
float b1 = (UV.x - 0.22 - 0.25 * UV.y) / 0.16, b2 = (UV.x - 0.78 - 0.25 * UV.y) / 0.10;
float metal = 0.50 + 0.07 * grain + 0.22 * exp(-b1 * b1) + 0.12 * exp(-b2 * b2) + (0.5 - UV.y) * 0.14;
// Clear coat: a soft light from above and the edge of a reflected sky.
float c1 = UV.y / 0.42;
float coat = 0.030 * exp(-c1 * c1) + 0.010 * smoothstep(0.012, -0.012, UV.y - 0.46 + 0.10 * UV.x);
float3 col;
float a;
if (Sty < 0.5) { col = (carbon + coat) * float3(0.96, 1.0, 1.05); a = 0.92; }
else if (Sty < 1.5) { col = metal * float3(0.985, 1.0, 1.02) * Tint.rgb; a = 0.95; }
else { col = (carbon * 0.42 + 0.011 + 0.010 * grain + coat * 0.7) * float3(0.95, 1.0, 1.06); a = 0.86; }
bool isMetal = Sty > 0.5 && Sty < 1.5;
// The milled edge, and the thin groove inside it.
float edge = saturate(1.0 - abs(d + 1.6 * Scl) / (1.6 * Scl));
float lit = saturate(1.0 - UV.y);
float e1 = (UV.x - 0.25) / 0.22;
float edgeLum = (isMetal ? 0.30 + 0.75 * lit : 0.12 + 0.62 * lit * lit) * (0.75 + 0.5 * exp(-e1 * e1));
float groove = saturate(1.0 - abs(d + 4.2 * Scl) / (1.2 * Scl)) * (isMetal ? 0.25 : 0.45);
col *= 1.0 - groove;
col = lerp(col, min(edgeLum, 1.0) * float3(0.97, 1.0, 1.03), edge);
a = max(a, edge * 0.95);
Opa = saturate(0.5 - d) * a * Fade;
col = saturate(col);
if (Gam > 0.5) col = col < 0.0031308 ? col * 12.92 : 1.055 * pow(max(col, 1e-5), 1.0 / 2.4) - 0.055;
return col;
)HLSL");

	UMaterialInstanceDynamic* Instance(OsdsUiPanel::EStyle Style, float RadiusPx, float Scale, const FLinearColor& Tint, bool bCanvas)
	{
		using FKey = TTuple<uint8, int32, int32, uint32, bool>;
		static TMap<FKey, TStrongObjectPtr<UMaterialInstanceDynamic>>* Made = new TMap<FKey, TStrongObjectPtr<UMaterialInstanceDynamic>>();
		const FKey Key(static_cast<uint8>(Style), FMath::RoundToInt(RadiusPx * 2.f), FMath::RoundToInt(Scale * 100.f), Tint.ToFColor(true).DWColor(), bCanvas);
		if (const TStrongObjectPtr<UMaterialInstanceDynamic>* Found = Made->Find(Key)) return Found->Get();
		UMaterialInterface* Parent = OsdsUiPanel::GetMaterial();
		if (!Parent) return nullptr;
		UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(Parent, GetTransientPackage());
		M->SetScalarParameterValue(TEXT("Style"), static_cast<float>(Style));
		M->SetScalarParameterValue(TEXT("Radius"), RadiusPx);
		M->SetScalarParameterValue(TEXT("PixelScale"), FMath::Max(Scale, 0.25f));
		M->SetScalarParameterValue(TEXT("EncodeSrgb"), bCanvas ? 1.f : 0.f);
		M->SetVectorParameterValue(TEXT("Tint"), Tint);
		Made->Add(Key, TStrongObjectPtr<UMaterialInstanceDynamic>(M));
		return M;
	}

	/** Window pixels for one pixel at 1080p (the menus are laid out at 1080p and scaled to the window). */
	float WindowScale()
	{
		FVector2D Size(1920.0, 1080.0);
		if (GEngine && GEngine->GameViewport) GEngine->GameViewport->GetViewportSize(Size);
		return Size.Y > 1.0 ? static_cast<float>(Size.Y / 1080.0) : 1.f;
	}
}

namespace OsdsUiPanel
{
	UMaterialInterface* GetMaterial()
	{
		static TStrongObjectPtr<UMaterialInterface> Cached;
		if (Cached.IsValid()) return Cached.Get();
		UMaterialInterface* Material = nullptr;
		// Editor builds make it from the code; packaged builds load the copy the OsdsBuildWorldMaterials commandlet saved.
#if !WITH_EDITOR
		Material = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/World/Materials/M_OsdsUiPanel.M_OsdsUiPanel"), nullptr, LOAD_NoWarn | LOAD_Quiet);
#else
		if (FApp::CanEverRender() || IsRunningCommandlet())
		{
			UMaterial* Built = NewObject<UMaterial>(GetTransientPackage(), TEXT("M_OsdsUiPanel"), RF_Transient);
			Built->MaterialDomain = MD_UI;
			Built->BlendMode = BLEND_Translucent;
			auto Add = [&](auto* Expression) { Built->GetExpressionCollection().AddExpression(Expression); return Expression; };
			UMaterialExpressionCustom* Custom = Add(NewObject<UMaterialExpressionCustom>(Built));
			Custom->OutputType = CMOT_Float3;
			Custom->Description = TEXT("OSDS cockpit panel");
			Custom->Code = PanelCode;
			Custom->Inputs.Reset();
			Custom->AdditionalOutputs.Add({ FName(TEXT("Opa")), CMOT_Float1 });
			auto Input = [&](const TCHAR* Name, UMaterialExpression* Expression, int32 Output = 0)
			{
				FCustomInput In;
				In.InputName = Name;
				In.Input.Connect(Output, Expression);
				Custom->Inputs.Add(In);
			};
			auto Scalar = [&](const TCHAR* Name, float Value)
			{
				UMaterialExpressionScalarParameter* Parameter = Add(NewObject<UMaterialExpressionScalarParameter>(Built));
				Parameter->ParameterName = Name;
				Parameter->DefaultValue = Value;
				return Parameter;
			};
			UMaterialExpressionVectorParameter* Tint = Add(NewObject<UMaterialExpressionVectorParameter>(Built));
			Tint->ParameterName = TEXT("Tint");
			Tint->DefaultValue = FLinearColor::White;
			Input(TEXT("UV"), Add(NewObject<UMaterialExpressionTextureCoordinate>(Built)));
			Input(TEXT("Sty"), Scalar(TEXT("Style"), 0.f));
			Input(TEXT("Rad"), Scalar(TEXT("Radius"), 12.f));
			Input(TEXT("Scl"), Scalar(TEXT("PixelScale"), 1.f));
			Input(TEXT("Gam"), Scalar(TEXT("EncodeSrgb"), 0.f));
			Input(TEXT("Tint"), Tint);
			Input(TEXT("Fade"), Add(NewObject<UMaterialExpressionVertexColor>(Built)), 4);
			Custom->RebuildOutputs();
			Built->GetEditorOnlyData()->EmissiveColor.Connect(0, Custom);
			Built->GetEditorOnlyData()->Opacity.Connect(1, Custom);
			Built->PreEditChange(nullptr);
			Built->PostEditChange();
			Material = Built;
		}
#endif
		if (Material) Cached.Reset(Material);
		return Material;
	}

	const FSlateBrush* Brush(EStyle Style, float Radius, const FLinearColor& Tint)
	{
		const float Scale = WindowScale();
		UMaterialInstanceDynamic* M = FApp::CanEverRender() ? Instance(Style, Radius * Scale, Scale, Tint, false) : nullptr;
		if (!M)
		{
			return OsdsTheme::RoundedBrush(Style == EStyle::Aluminium ? FLinearColor(0.55f, 0.56f, 0.57f) * Tint : OsdsTheme::Glass(Style == EStyle::Carbon ? 0.92f : 0.78f), Radius);
		}
		static TMap<UMaterialInstanceDynamic*, TSharedPtr<FSlateBrush>>* Brushes = new TMap<UMaterialInstanceDynamic*, TSharedPtr<FSlateBrush>>();
		TSharedPtr<FSlateBrush>& Made = Brushes->FindOrAdd(M);
		if (!Made.IsValid())
		{
			Made = MakeShared<FSlateBrush>();
			Made->SetResourceObject(M);
			Made->DrawAs = ESlateBrushDrawType::Image;
			Made->ImageSize = FVector2D(32.0, 32.0);
		}
		return Made.Get();
	}

	TAttribute<const FSlateBrush*> Attr(EStyle Style, float Radius)
	{
		return TAttribute<const FSlateBrush*>::CreateLambda([Style, Radius]() { return Brush(Style, Radius); });
	}

	bool Draw(UCanvas* Canvas, EStyle Style, float X, float Y, float W, float H, float Radius, float Alpha, float Scale)
	{
		UMaterialInstanceDynamic* M = Canvas && FApp::CanEverRender() ? Instance(Style, Radius, Scale, FLinearColor::White, true) : nullptr;
		if (!M) return false;
		FCanvasTileItem Tile(FVector2D(X, Y), M->GetRenderProxy(), FVector2D(W, H));
		Tile.SetColor(FLinearColor(1.f, 1.f, 1.f, Alpha));
		Tile.BlendMode = SE_BLEND_Translucent;
		Canvas->DrawItem(Tile);
		return true;
	}
}
