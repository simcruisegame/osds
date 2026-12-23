// Copyright OSDS contributors. All Rights Reserved.

#include "Presentation/OsdsCarMirror.h"
#include "Environment/OsdsDaylightModel.h"
#include "Rendering/OsdsShaderSafety.h"

#include "Materials/Material.h"
#include "UObject/StrongObjectPtr.h"

#if WITH_EDITOR
#include "Materials/MaterialExpressionCameraVectorWS.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionVertexNormalWS.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#endif

namespace
{
	// V: from the surface toward the eye; P: the pixel (world, cm). C0..C2: the mirrors'
	// centres (world, cm; far away for a mirror the car lacks); N0..N2: the normal each
	// mirror is set to (aimed from the driver's seat); K0..K2: 1 / radius of a convex glass
	// (1/cm), 0 flat.
	// The pixel belongs to the nearest mirror; the glass is that plane (or sphere), not the
	// model's own surface, so the view is the one a driver who set the mirrors sees.
	// Fwd/Right/Up: the capture camera's axes; TanHalf: tan of half its horizontal field of
	// view; Aspect: width / height. Silvering about 85 % behind glass; shown at 70 % (the main view is
	// exposed for the cabin, so the glass read too bright: release review 2026-11-14).
	const TCHAR* MirrorCode = TEXT(R"HLSL(
float3 n = normalize(N);
if (dot(n, V) < 0.0) n = -n;
float best = 1e7;
float3 cs[3] = { C0.xyz, C1.xyz, C2.xyz };
float3 ns[3] = { N0.xyz, N1.xyz, N2.xyz };
float ks[3] = { K0, K1, K2 };
for (int i = 0; i < 3; ++i)
{
	float d = length(P - cs[i]);
	if (d < best)
	{
		best = d;
		n = normalize(ns[i] + (P - cs[i]) * ks[i]);
	}
}
float3 r = reflect(-normalize(V), n);
float z = dot(r, Fwd.xyz);
float3 col = HasCapture > 0.5 ? float3(0, 0, 0) : Fallback.rgb;
if (HasCapture > 0.5 && z > 0.05)
{
	float2 uv = float2(dot(r, Right.xyz), dot(r, Up.xyz)) / (z * TanHalf);
	uv = float2(0.5 + 0.5 * uv.x, 0.5 - 0.5 * uv.y * Aspect);
	if (all(uv > 0.0) && all(uv < 1.0))
	{
		// The full-resolution level: the hardware's mip choice inside this branch is undefined
		// (derivatives in divergent flow) and picked coarse levels, a blocky mirror (2.1 owner
		// screenshot). The glass magnifies the capture at every size it is seen, so level 0 is right.
		float4 seen = Texture2DSampleLevel(Tex, TexSampler, uv, 0.0);
		// The capture has no clouds: its street is dimmed to the light under them, its sky covered with their grey.
		// Alpha is the depth in cm. Only the sky lies past 10 000 km (the engine gives it 1e13 cm); hills far off are ground.
		// Four depths judged one by one and then mixed: a mixed depth would count every edge as sky.
		float2 size;
		Tex.GetDimensions(size.x, size.y);
		float2 part = frac(uv * size - 0.5);
		float4 skies = step(1e9, Tex.GatherAlpha(TexSampler, uv));
		float open = lerp(lerp(skies.w, skies.z, part.x), lerp(skies.x, skies.y, part.x), part.y);
		col = lerp(seen.rgb * Sky.x, lerp(seen.rgb, Sky.yyy * float3(0.97, 1.0, 1.04), Sky.z), open);
	}
}
return col * 0.7; // silvered glass about 85 %, and a driver adapted to the shaded cabin
)HLSL");
}

namespace OsdsCarMirror
{
	FSky SkyFor(double SunElevationDeg, double CloudCover, double ClosedDeck)
	{
		FSky Out;
		if (SunElevationDeg <= 0.0) return Out; // no sun to take away; the night's lamps stay as they are
		const double Sky = FOsdsDaylightModel::DiffuseHorizontalLux(SunElevationDeg, CloudCover);
		const double ClearSun = FOsdsDaylightModel::HorizontalIlluminanceLux(SunElevationDeg, 0.0) - FOsdsDaylightModel::DiffuseHorizontalLux(SunElevationDeg, 0.0);
		const double Open = 1.0 - FMath::Clamp(ClosedDeck, 0.0, 1.0);
		const double Ground = FOsdsDaylightModel::HorizontalIlluminanceLux(SunElevationDeg, CloudCover) / FMath::Max(ClearSun * Open + Sky, 1.0);
		// In the last degrees before sunset the sun is a small part of the light: ease the change in, so no step shows.
		const double Day = FMath::SmoothStep(0.0, 3.0, SunElevationDeg);
		Out.Ground = static_cast<float>(FMath::Lerp(1.0, FMath::Clamp(Ground, 0.05, 1.0), Day));
		Out.CloudNits = static_cast<float>(Sky / UE_DOUBLE_PI);
		Out.CloudShare = static_cast<float>(Open * Day * FMath::SmoothStep(0.4, 1.0, CloudCover));
		return Out;
	}

	UMaterialInterface* Get()
	{
		static TStrongObjectPtr<UMaterialInterface> Cached;
		if (Cached.IsValid())
		{
			return Cached.Get();
		}
		// Editor builds make it from the code (a saved copy would hide a change); packaged
		// builds load the copy the OsdsBuildWorldMaterials commandlet saved.
		UMaterialInterface* Material = nullptr;
#if !WITH_EDITOR
		Material = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Vehicle/Materials/M_OsdsCarMirror.M_OsdsCarMirror"), nullptr, LOAD_NoWarn | LOAD_Quiet);
#endif
#if WITH_EDITOR
		if (!Material && (FApp::CanEverRender() || IsRunningCommandlet()))
		{
			UMaterial* Built = NewObject<UMaterial>(GetTransientPackage(), TEXT("M_OsdsCarMirror"), RF_Transient);
			// Mirror glass is a section of Nanite body and cabin parts.
			Built->SetUsageByFlag(MATUSAGE_Nanite, true);
			UMaterialExpressionCustom* Custom = NewObject<UMaterialExpressionCustom>(Built);
			Built->GetExpressionCollection().AddExpression(Custom);
			Custom->OutputType = CMOT_Float3;
			Custom->Description = TEXT("OSDS car mirror");
			Custom->Code = MirrorCode;
			Custom->Inputs.Reset();
			auto Add = [&](auto* Expression) { Built->GetExpressionCollection().AddExpression(Expression); return Expression; };
			auto Input = [&](const TCHAR* Name, UMaterialExpression* Expression)
			{
				FCustomInput In;
				In.InputName = Name;
				In.Input.Connect(0, Expression);
				Custom->Inputs.Add(In);
			};
			auto Scalar = [&](const TCHAR* Name, float Value)
			{
				UMaterialExpressionScalarParameter* P = Add(NewObject<UMaterialExpressionScalarParameter>(Built));
				P->ParameterName = Name;
				P->DefaultValue = Value;
				return P;
			};
			auto Vector = [&](const TCHAR* Name, const FLinearColor& Value)
			{
				UMaterialExpressionVectorParameter* P = Add(NewObject<UMaterialExpressionVectorParameter>(Built));
				P->ParameterName = Name;
				P->DefaultValue = Value;
				return P;
			};
			UMaterialExpressionTextureObjectParameter* Tex = Add(NewObject<UMaterialExpressionTextureObjectParameter>(Built));
			Tex->ParameterName = TEXT("Capture");
			Tex->Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
			Input(TEXT("Tex"), Tex);
			Input(TEXT("V"), Add(NewObject<UMaterialExpressionCameraVectorWS>(Built)));
			Input(TEXT("N"), Add(NewObject<UMaterialExpressionVertexNormalWS>(Built)));
			Input(TEXT("P"), Add(NewObject<UMaterialExpressionWorldPosition>(Built)));
			for (int32 I = 0; I < 3; ++I)
			{
				Input(*FString::Printf(TEXT("C%d"), I), Vector(*FString::Printf(TEXT("C%d"), I), FLinearColor(1e9f, 1e9f, 1e9f, 0)));
				Input(*FString::Printf(TEXT("N%d"), I), Vector(*FString::Printf(TEXT("N%d"), I), FLinearColor(-1, 0, 0, 0)));
				Input(*FString::Printf(TEXT("K%d"), I), Scalar(*FString::Printf(TEXT("K%d"), I), 0.f));
			}
			Input(TEXT("Fwd"), Vector(TEXT("Fwd"), FLinearColor(-1, 0, 0, 0)));
			Input(TEXT("Right"), Vector(TEXT("Right"), FLinearColor(0, -1, 0, 0)));
			Input(TEXT("Up"), Vector(TEXT("Up"), FLinearColor(0, 0, 1, 0)));
			Input(TEXT("TanHalf"), Scalar(TEXT("TanHalf"), 1.73f));
			Input(TEXT("Aspect"), Scalar(TEXT("Aspect"), 2.f));
			Input(TEXT("HasCapture"), Scalar(TEXT("HasCapture"), 0.f));
			Input(TEXT("Sky"), Vector(TEXT("Sky"), FLinearColor(1.f, 0.f, 0.f, 0.f)));
			Input(TEXT("Fallback"), Vector(TEXT("Fallback"), FLinearColor(300.f, 330.f, 360.f, 0.f)));
			Custom->RebuildOutputs();
			// The reflection is light leaving the glass, independent of the light on it.
			Built->GetEditorOnlyData()->BaseColor.Connect(0, Scalar(TEXT("Black"), 0.f));
			Built->GetEditorOnlyData()->Roughness.Connect(0, Scalar(TEXT("Roughness"), 1.f));
			Built->GetEditorOnlyData()->Specular.Connect(0, Scalar(TEXT("Specular"), 0.f));
			Built->GetEditorOnlyData()->EmissiveColor.Connect(0, Custom);
			Built->PreEditChange(nullptr);
			OsdsShaderSafety::PatchForRayTracing(Built);
			Built->PostEditChange();
			Material = Built;
		}
#endif
		if (Material)
		{
			Cached.Reset(Material);
		}
		return Material;
	}
}
