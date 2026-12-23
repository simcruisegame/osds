// Copyright OSDS contributors. All Rights Reserved.

#include "Environment/OsdsHaze.h"

#include "Environment/OsdsDaylightModel.h"
#include "Environment/OsdsWeather.h"
#include "HAL/IConsoleManager.h"
#include "Materials/Material.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UnrealType.h"

#if WITH_EDITOR
#include "Materials/MaterialExpressionCameraVectorWS.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#endif

static TAutoConsoleVariable<int32> CVarHaze(
	TEXT("osds.Look.Haze"), 1,
	TEXT("1: haze by climate and humidity, morning mist, low-sun rays, glowing lamps in fog and rain, and a shaped overcast sky. 0: the air and rain sky before 4.4."), ECVF_Default);

namespace
{
	double HazeRamp(double From, double To, double Value)
	{
		return FMath::SmoothStep(0.0, 1.0, FMath::Clamp((Value - From) / (To - From), 0.0, 1.0));
	}

	constexpr double HazeLn2 = 0.69314718055994531;

	float GLampScatter = 1.0f; // game thread only
}

bool FOsdsHaze::IsOn()
{
	return CVarHaze.GetValueOnAnyThread() != 0;
}

double FOsdsHaze::DryClimate(double LatitudeDeg, double LongitudeDeg)
{
	if (LatitudeDeg > 50.0 || LongitudeDeg < -130.0) return 0.0; // Alaska, Hawaii
	// The humid East ends near the 100th meridian; the coast north of San Francisco and west of the Cascades is damp again.
	const double West = HazeRamp(-96.0, -104.0, LongitudeDeg);
	const double NorthwestCoast = HazeRamp(-120.8, -122.0, LongitudeDeg) * HazeRamp(37.5, 39.5, LatitudeDeg);
	return West * (1.0 - NorthwestCoast);
}

double FOsdsHaze::UsualHumidityPct(double LatitudeDeg, double LongitudeDeg, double SunElevationDeg)
{
	const double Dry = DryClimate(LatitudeDeg, LongitudeDeg);
	const double Low = 1.0 - HazeRamp(5.0, 40.0, SunElevationDeg);
	return FMath::Lerp(FMath::Lerp(60.0, 25.0, Dry), FMath::Lerp(90.0, 45.0, Dry), Low);
}

double FOsdsHaze::HumidityGrowth(double HumidityPct)
{
	// The shape of the IMPROVE network's growth curve for sulfate haze, as one power law (estimate).
	const double Rh = FMath::Clamp(HumidityPct, 40.0, 97.0) / 100.0;
	return FMath::Pow((1.0 - Rh) / 0.6, -0.8);
}

FOsdsHaze::FAir FOsdsHaze::Air(double VisibilityKm, double HumidityPct, double OpticalDepth, double LatitudeDeg, double LongitudeDeg, double SunElevationDeg)
{
	FAir Out;
	const double Rh = HumidityPct > 0.0 ? HumidityPct : UsualHumidityPct(LatitudeDeg, LongitudeDeg, SunElevationDeg);
	// Dry haze that gives the average views the EPA reports for national parks: about 110 km in the East and 190 km in the
	// West (Report on the Environment, regional haze), on top of clean air's own 0.0116 per km.
	double Climate = FMath::Lerp(0.020, 0.007, DryClimate(LatitudeDeg, LongitudeDeg)) * HumidityGrowth(Rh);
	// Smoke and dust the airport's 10 mile cap hides: the column spread over a mixed layer of 2 km (estimate).
	if (OpticalDepth > 0.0) Climate = FMath::Max(Climate, OpticalDepth / 2.0);
	// Between 25 and 40 km one eases into the other, so a view that closes in has no step.
	const double Unknown = HazeRamp(25.0, 40.0, VisibilityKm);
	const double Measured = FOsdsDaylightModel::AerosolExtinctionPerKm(FMath::Min(VisibilityKm, 40.0));
	Out.SurfacePerKm = FMath::Max(FMath::Lerp(Measured, Climate, Unknown), 1.0e-4);
	// Without a measured column: the one the sky's blue was fitted with (0.039, 2026-12-06).
	Out.ScaleHeightKm = FMath::Clamp(FMath::Max(OpticalDepth, 0.039) / Out.SurfacePerKm, 0.45, 2.0);
	Out.Angstrom = FMath::Lerp(1.3, 0.6, HazeRamp(60.0, 95.0, Rh));
	return Out;
}

double FOsdsHaze::MorningMist(double HumidityPct, double WindMs, double CloudCover, bool bFalling, double SunElevationDeg, double SunAzimuthDeg)
{
	if (bFalling || SunAzimuthDeg > 180.0) return 0.0;
	// Radiation fog forms in the last hours of a calm, clear, damp night and burns off a few hours after sunrise. The limits are estimates.
	return HazeRamp(88.0, 97.0, HumidityPct) * (1.0 - HazeRamp(1.5, 3.5, WindMs)) * (1.0 - HazeRamp(0.45, 0.8, CloudCover))
		* HazeRamp(-10.0, -4.0, SunElevationDeg) * (1.0 - HazeRamp(8.0, 22.0, SunElevationDeg));
}

bool FOsdsHaze::IsClosedDeck(const FOsdsWeatherConditions& Weather)
{
	return Weather.CloudCover >= 0.9f;
}

double FOsdsHaze::OvercastLuminance(double GroundLux, double ElevationDeg)
{
	const double Zenith = GroundLux * 9.0 / (7.0 * UE_DOUBLE_PI);
	return Zenith * (1.0 + 2.0 * FMath::Sin(FMath::DegreesToRadians(FMath::Clamp(ElevationDeg, 0.0, 90.0)))) / 3.0;
}

float FOsdsHaze::FogDensity(double ExtinctionPerKm)
{
	// HeightFogCommon.ush leaves exp2(-density / 1000 * ln 2 * cm) of the light: ln 2 comes in twice. (The volumetric fog
	// matches it with its factor 0.5.) The density / 100 used before 4.4 drew half the fog that was asked for.
	return static_cast<float>(ExtinctionPerKm / 100.0 / FMath::Square(HazeLn2));
}

float FOsdsHaze::FogFalloff(double ScaleHeightM)
{
	// The density halves every 1000 / falloff cm.
	return static_cast<float>(FMath::Clamp(10.0 / (HazeLn2 * FMath::Max(ScaleHeightM, 1.0)), 0.0, 2.0));
}

float FOsdsHaze::RayStrength(double SunElevationDeg, double HumidityPct, double ClosedDeck)
{
	const double Low = HazeRamp(-0.5, 3.0, SunElevationDeg) * (1.0 - HazeRamp(18.0, 32.0, SunElevationDeg));
	const double Damp = FMath::Lerp(0.4, 1.0, HazeRamp(40.0, 90.0, HumidityPct));
	// Steps: each change rebuilds the sun light and with it every cached shadow page.
	return static_cast<float>(0.02 * FMath::RoundToDouble(6.0 * Low * Damp * (1.0 - FMath::Clamp(ClosedDeck, 0.0, 1.0))));
}

float FOsdsHaze::LampScatter()
{
	return GLampScatter;
}

void FOsdsHaze::SetLampScatter(float Value)
{
	GLampScatter = Value;
}

#if WITH_EDITOR
namespace
{
	// The overcast sky: the CIE luminance by height, with a layer of cloud over it drawn from noise on a flat deck 1 km up,
	// so its rolls shrink and close up toward the horizon as real ones do. Relief: how far bulges and gaps stand from the
	// mean (0.3, estimate). Scud: the dark torn shreds under a rain cloud. Share mixes it over the open sky.
	const TCHAR* OvercastCode = TEXT(R"HLSL(
struct FDeck
{
	float Hash(float2 p)
	{
		float3 q = frac(p.xyx * 0.1031);
		q += dot(q, q.yzx + 33.33);
		return frac((q.x + q.y) * q.z);
	}
	float Noise(float2 p)
	{
		float2 i = floor(p), f = p - i;
		f = f * f * (3.0 - 2.0 * f);
		return lerp(lerp(Hash(i), Hash(i + float2(1, 0)), f.x), lerp(Hash(i + float2(0, 1)), Hash(i + float2(1, 1)), f.x), f.y);
	}
	float Rolls(float2 p)
	{
		return 0.5 * Noise(p) + 0.27 * Noise(p * 2.13 + 7.1) + 0.15 * Noise(p * 4.37 + 3.7) + 0.08 * Noise(p * 9.1 + 1.3);
	}
};
FDeck deck;
float3 dir = -ToCamera;
float up = saturate(dir.z);
float cie = (1.0 + 2.0 * up) / 3.0;
float2 p = dir.xy / (up + 0.1);
float2 at = p + Drift.xy;
float warp = deck.Noise(at * 0.35);
float rolls = smoothstep(0.28, 0.72, deck.Rolls(at * float2(0.55, 0.75) + warp * 1.6)) * 2.0 - 1.0;
float shreds = smoothstep(0.52, 0.72, deck.Rolls(at * float2(1.1, 1.5) + Drift.xy * 0.5 + 31.0));
float above = saturate(up * 7.0);
float light = cie * (1.0 + Relief * rolls * above) * (1.0 - 0.2 * Scud * shreds * above);
float3 tint = lerp(float3(0.96, 1.0, 1.06), float3(1.02, 1.0, 0.97), saturate(rolls * 0.5 + 0.5));
float3 sky = Zenith * light * tint + Glow.rgb * (1.0 + 0.5 * Relief * rolls * above);
float3 land = Zenith * 0.12 + Glow.rgb * 0.3;
sky = lerp(sky, land, smoothstep(0.0, 0.15, -dir.z));
return lerp(Open, sky, Share);
)HLSL");
}
#endif

const TCHAR* OsdsOvercast::MaterialPath()
{
	return TEXT("/Game/World/Materials/M_OsdsOvercast.M_OsdsOvercast");
}

UMaterialInterface* OsdsOvercast::GetMaterial()
{
#if WITH_EDITOR
	static TStrongObjectPtr<UMaterial> Cached;
	if (!Cached.IsValid())
	{
		UMaterial* Material = NewObject<UMaterial>(GetTransientPackage(), TEXT("M_OsdsOvercastPreview"), RF_Transient);
		Material->BlendMode = BLEND_Opaque;
		Material->SetShadingModel(MSM_Unlit);
		Material->TwoSided = true;
		Material->bIsSky = true;

		auto Add = [Material](auto* Expression)
		{
			Material->GetExpressionCollection().AddExpression(Expression);
			return Expression;
		};
		auto* Open = Add(NewObject<UMaterialExpressionCustom>(Material));
		Open->OutputType = CMOT_Float3;
		Open->Description = TEXT("OSDS open sky, sun and moon");
		Open->Code = TEXT("return Sky + SunDisk + MoonDisk;");
		auto* Custom = Add(NewObject<UMaterialExpressionCustom>(Material));
		Custom->OutputType = CMOT_Float3;
		Custom->Description = TEXT("OSDS overcast sky");
		Custom->Code = OvercastCode;
		Open->Inputs.Reset();
		Custom->Inputs.Reset();
		auto Input = [](UMaterialExpressionCustom* To, const TCHAR* Name, UMaterialExpression* From)
		{
			FCustomInput In;
			In.InputName = Name;
			In.Input.Connect(0, From);
			To->Inputs.Add(In);
		};
		auto Scalar = [&](const TCHAR* Name, float Value)
		{
			auto* P = Add(NewObject<UMaterialExpressionScalarParameter>(Material));
			P->ParameterName = Name;
			P->DefaultValue = Value;
			Input(Custom, Name, P);
		};
		auto Vector = [&](const TCHAR* Name)
		{
			auto* P = Add(NewObject<UMaterialExpressionVectorParameter>(Material));
			P->ParameterName = Name;
			P->DefaultValue = FLinearColor(0.0f, 0.0f, 0.0f, 0.0f);
			Input(Custom, Name, P);
		};
		// By name: the engine does not export these two classes to other modules.
		auto Engine = [&](const TCHAR* Name, const TCHAR* ClassPath, int32 Light)
		{
			UClass* Class = FindObject<UClass>(nullptr, ClassPath);
			if (!ensureMsgf(Class, TEXT("%s is missing"), ClassPath)) return;
			UMaterialExpression* Node = Add(NewObject<UMaterialExpression>(Material, Class));
			if (const FIntProperty* Index = FindFProperty<FIntProperty>(Class, TEXT("LightIndex"))) Index->SetPropertyValue_InContainer(Node, Light);
			Input(Open, Name, Node);
		};
		Engine(TEXT("Sky"), TEXT("/Script/Engine.MaterialExpressionSkyAtmosphereViewLuminance"), 0);
		// Both: a sky material takes the place of the engine's own sky, and the moon would go out at the deck's first shred.
		Engine(TEXT("SunDisk"), TEXT("/Script/Engine.MaterialExpressionSkyAtmosphereLightDiskLuminance"), 0);
		Engine(TEXT("MoonDisk"), TEXT("/Script/Engine.MaterialExpressionSkyAtmosphereLightDiskLuminance"), 1);
		Input(Custom, TEXT("ToCamera"), Add(NewObject<UMaterialExpressionCameraVectorWS>(Material)));
		Input(Custom, TEXT("Open"), Open);
		Scalar(TEXT("Zenith"), 4000.0f);
		Scalar(TEXT("Share"), 1.0f);
		Scalar(TEXT("Relief"), 0.3f);
		Scalar(TEXT("Scud"), 0.0f);
		Vector(TEXT("Drift"));
		Vector(TEXT("Glow"));
		Material->GetEditorOnlyData()->EmissiveColor.Connect(0, Custom);
		Material->PostEditChange();
		Cached.Reset(Material);
	}
	return Cached.Get();
#else
	static const TStrongObjectPtr<UMaterialInterface> Material(LoadObject<UMaterialInterface>(nullptr, MaterialPath()));
	return Material.Get();
#endif
}
