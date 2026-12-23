// Copyright OSDS contributors. All Rights Reserved.

#include "Presentation/OsdsGlassRain.h"

#include "HAL/IConsoleManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/App.h"
#include "Presentation/OsdsCarModelRig.h"
#include "Rendering/OsdsShaderSafety.h"
#include "UObject/StrongObjectPtr.h"

#if WITH_EDITOR
#include "Materials/MaterialExpressionCameraVectorWS.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionLocalPosition.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionSceneColor.h"
#include "Materials/MaterialExpressionTransform.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionVertexNormalWS.h"
#endif

static TAutoConsoleVariable<int32> CVarGlassRain(
	TEXT("osds.Rain.Glass"), 1,
	TEXT("1: from the driver's seat rain lands on the windshield and the wipers clear it. 0: dry glass, as in 4.3."));
static TAutoConsoleVariable<int32> CVarGlassRainQuality(
	TEXT("osds.Rain.GlassQuality"), 1,
	TEXT("0: standing drops on the windshield. 1: and water that runs. 2: and drops on the side windows. Set by the graphics preset."));
static TAutoConsoleVariable<int32> CVarWipers(
	TEXT("osds.Car.Wipers"), 0,
	TEXT("The wipers: 0 automatic (they follow the rain), 1 off, 2 low, 3 high. The B key steps through them."));

namespace
{
	/**
	 * Everything in cm on the glass: x to the right, y up the windscreen from its lower edge (side windows: x forward,
	 * y up). Out: Shade (float3) times the picture behind at Uv, seen through Mask.
	 */
	const TCHAR* GlassRainCode = TEXT(R"HLSL(
struct FOsdsGlass
{
	float4 Frame, Up, Wiper, Arc, Stroke, Rain, Run;
	float H(float2 p) { float3 q = frac(p.xyx * 0.1031); q += dot(q, q.yzx + 33.33); return frac((q.x + q.y) * q.z); }
	float3 H3(float2 p) { float3 q = frac(p.xyx * float3(0.1031, 0.1030, 0.0973)); q += dot(q, q.yxz + 33.33); return frac((q.xxy + q.yzz) * q.zyx); }
	// Place in blade K's sweep: x its share of the angle, y the distance from the pivot.
	float2 Sweep(float2 g, float Pivot)
	{
		float2 d = float2(g.x * Wiper.w - Pivot, g.y - Wiper.z);
		return float2((atan2(d.y, d.x) - Arc.x) / (Arc.y - Arc.x), length(d));
	}
	float Since(float2 s, float Reach)
	{
		if (s.x <= 0.0 || s.x >= 1.0 || s.y < Arc.z || s.y > Reach) return 1e5;
		float Out = acos(1.0 - 2.0 * s.x) * 0.15915494;
		if (Stroke.x > Stroke.y * (1.0 - Out)) return Stroke.x - Stroke.y * (1.0 - Out);
		if (Stroke.x > Stroke.y * Out) return Stroke.x - Stroke.y * Out;
		return Stroke.z - Stroke.w * (1.0 - Out);
	}
	// The blade as a dark bar, smeared by its own way during half an exposure of 1/120 s (estimate).
	float Blade(float2 s, float Reach, float Px)
	{
		if (Stroke.x >= Stroke.y || s.y > Reach) return 0.0;
		float Turn = 6.2831853 * Stroke.x / Stroke.y;
		float Off = abs(s.x - 0.5 + 0.5 * cos(Turn)) * abs(Arc.y - Arc.x) * s.y;
		float Smear = abs(sin(Turn)) * 3.1415927 / Stroke.y * abs(Arc.y - Arc.x) * s.y * 0.0042;
		const float Half = 0.45;
		return saturate((Half + Smear - Off) / max(Px, 2.0 * min(Smear, Half)) + 0.5 * step(Smear, Px)) * min(1.0, Half / max(Smear, Half));
	}
	// One drop a cell. Share: the cell's part of the drops a cm2 catches. D: from the drop's middle, z its radius.
	float Drops(float2 g, float Cell, float Share, float2 Size, float Fresh, float Salt, float Px, out float3 D)
	{
		// Each column of cells starts at its own height, so no rows show.
		g.y += H(float2(floor(g.x / Cell), Salt)) * Cell;
		float2 c = floor(g / Cell);
		float K = Cell * Cell * Share;
		float Count = Rain.x * K + H(c + Salt) * 1.0;
		float3 h = H3(c + Salt + floor(Count) * 7.31);
		float r = lerp(Size.x, Size.y, h.z * h.z);
		r *= saturate(Run.z * 1.4 - 0.4 * h.x);
		float2 Middle = (c + 0.5) * Cell + (h.xy - 0.5) * (Cell - 2.0 * Size.y);
		float2 d = g - Middle;
		// Not round: a drop's edge catches on the glass.
		float a = atan2(d.y, d.x);
		r *= 1.0 + 0.10 * sin(2.0 * a + h.x * 6.28) + 0.06 * sin(3.0 * a + h.y * 6.28);
		D = float3(d, r);
		return frac(Count) < Fresh * K ? saturate((r - length(d)) / Px + 0.5) * saturate(r / Px) : 0.0;
	}
};
FOsdsGlass G;
G.Frame = Frame; G.Up = Up; G.Wiper = Wiper; G.Arc = Arc; G.Stroke = Stroke; G.Rain = Rain; G.Run = Run;
Mask = 0.0;
Uv = GetViewportUV(Parameters);
float3 Px3 = ddx(P), Py3 = ddy(P);
bool Front = abs(NL.x) > 0.22 && P.x > Up.z;
// Below the sill, or the face of a two-faced pane that looks away: nothing (each drop is drawn once).
if (P.z < Up.w || (Arc.w > 0.5 && dot(Nw, V) < 0.0) || (!Front && Run.w < 1.5)) return float3(0, 0, 0);
float2 AcrossRow = Front || abs(NL.y) < 0.6 ? float2(0.0, 1.0) : float2(1.0, 0.0);
float2 RiseRow = Front ? Up.xy : float2(0.0, 1.0);
#define OSDS_ON_GLASS(v) float2(dot((v).xy, AcrossRow), dot((v).xz, RiseRow))
float2 g = OSDS_ON_GLASS(P) - (Front ? Frame.xy : float2(0.0, 0.0));
float2 gx = OSDS_ON_GLASS(Px3), gy = OSDS_ON_GLASS(Py3);
#undef OSDS_ON_GLASS
float Px = max(max(length(gx), length(gy)), 1e-4);
float Fresh = Rain.z;
float Bar = 0.0;
if (Front)
{
	float2 s0 = G.Sweep(g, Wiper.x), s1 = G.Sweep(g, Wiper.y);
	float Since = min(G.Since(s0, Frame.z), G.Since(s1, Frame.w));
	Fresh = min(Fresh, max(Since - Rain.w, 0.0) * Rain.y);
	Bar = max(G.Blade(s0, Frame.z, Px), G.Blade(s1, Frame.w, Px));
}
else
{
	Fresh *= 0.25; // a side window stands along the wind and catches little (estimate)
}
float3 D, Best;
float M = G.Drops(g, 0.55, 0.7, float2(0.05, 0.14), Fresh, 3.0, Px, Best);
float Big = G.Drops(g + 0.37, 1.25, 0.3, float2(0.13, 0.33), Fresh, 41.0, Px, D);
if (Big > M) { M = Big; Best = D; }
if (Front && Run.w > 0.5)
{
	// Water that runs: a drop that has gathered enough lets go, takes a crooked way and leaves a wet track.
	const float Lane = 1.9, Gap = 17.0;
	float Way = sin(g.y * 0.9) * 0.16 + sin(g.y * 0.31 + 1.7) * 0.3;
	float x = g.x + Way;
	float c = floor(x / Lane);
	float3 h = G.H3(float2(c, 5.0));
	float y = (g.y - Run.x * (0.6 + 0.8 * h.y)) / Gap + h.z * 7.0;
	float Id = G.H(float2(c, floor(y) + 23.0));
	float Ready = saturate((Fresh * 1.1 - 0.35 - Id * 1.6) * 5.0) * saturate(abs(Run.y) * 3.0) * saturate(Run.z * 3.0 - 1.0);
	if (Ready > 0.0)
	{
		float Behind = (frac(y) - 0.5) * Gap * (Run.y > 0.0 ? -1.0 : 1.0);
		float2 d = float2(x - (c + 0.3 + 0.4 * h.x) * Lane, Behind);
		float Tail = saturate(Behind / 1.2) * saturate(1.0 - Behind / (7.5 * abs(Run.y)));
		float Wide = 0.17 * Tail;
		float Track = step(0.0, Behind) * saturate((Wide - abs(d.x)) / Px + 0.5) * saturate(Wide / Px) * Ready;
		M *= 1.0 - Ready * saturate((0.3 * Tail - abs(d.x)) / 0.1);
		if (Track * 0.7 > M) { M = Track * 0.7; Best = float3(d.x, 0.0, max(Wide, 1e-3)); }
		float r = 0.2 + 0.13 * Id;
		d.y *= 0.72;
		float Head = saturate((r - length(d)) / Px + 0.5) * Ready;
		if (Head > M) { M = Head; Best = float3(d.x, d.y / 0.72, r); }
	}
}
// A drop is a strong little lens: it shows the wide view behind it upside down, darker toward its rim.
float Det = gx.x * gy.y - gx.y * gy.x;
float2 InPixels = float2(Best.x * gy.y - Best.y * gy.x, gx.x * Best.y - gx.y * Best.x) / (abs(Det) > 1e-9 ? Det : 1e-9);
float q = saturate(length(Best.xy) / max(Best.z, 1e-3));
float2 Bend = -InPixels * ResolvedView.ViewSizeAndInvSize.zw * (16.0 + 16.0 * q * q);
Uv = clamp(Uv + clamp(Bend, -0.35, 0.35), 0.004, 0.996);
float Rim = smoothstep(0.55, 1.0, q);
Mask = max(M, Bar);
return lerp(lerp(1.04, 0.45, Rim * Rim), 0.0, Bar).xxx;
)HLSL");
}

double FOsdsGlassRain::CaughtMmPerH(double RainMmPerH, double SpeedMps)
{
	// Glass raked at 30 degrees over the ground (estimate): cos 30 of the falling water, sin 30 of what the car drives
	// into, against a fall of 6.5 m/s (a 2 mm drop, Gunn and Kinzer 1949).
	return FMath::Max(RainMmPerH, 0.0) * (0.866 + 0.5 * FMath::Abs(SpeedMps) / 6.5);
}

double FOsdsGlassRain::DropsPerCm2S(double RainMmPerH, double SpeedMps)
{
	if (RainMmPerH <= 0.0) return 0.0;
	// Drops over 0.5 mm in the size spread of Marshall and Palmer (1948: 8000 per m3 and mm, slope 4.1 R^-0.21), falling
	// at about 4 m/s: 0.13, 0.23 and 0.39 on a level cm2 each second at 1.5, 4 and 10 mm/h, which 0.1 R^0.6 follows.
	return 0.1 * FMath::Pow(RainMmPerH, 0.6) * (0.866 + 0.5 * FMath::Abs(SpeedMps) / 4.0);
}

double FOsdsGlassRain::WiperPeriodS(EOsdsWipers Mode, double CaughtMmPerH, double& OutStrokeS)
{
	constexpr double LowS = 60.0 / 45.0, HighS = 60.0 / 65.0;
	OutStrokeS = LowS;
	switch (Mode)
	{
	case EOsdsWipers::Off: return 0.0;
	case EOsdsWipers::Low: return LowS;
	case EOsdsWipers::High: OutStrokeS = HighS; return HighS;
	default: break;
	}
	if (CaughtMmPerH <= 0.05) return 0.0;
	if (CaughtMmPerH < 1.7) return 5.0;
	if (CaughtMmPerH < 5.0) return 2.5;
	if (CaughtMmPerH < 14.0) return LowS;
	OutStrokeS = HighS;
	return HighS;
}

double FOsdsGlassRain::RunCmPerS(double SpeedMps)
{
	const double Push = FMath::Square(SpeedMps / 22.0) - 1.0;
	return Push < 0.0 ? 7.0 * Push : FMath::Min(14.0 * Push, 30.0);
}

double FOsdsGlassRain::BladeShare(double TimeS, double StrokeS)
{
	return 0.5 - 0.5 * FMath::Cos(UE_DOUBLE_TWO_PI * FMath::Clamp(TimeS / FMath::Max(StrokeS, 1e-3), 0.0, 1.0));
}

double FOsdsGlassRain::SinceWipeS(double Share) const
{
	const double Out = FMath::Acos(1.0 - 2.0 * FMath::Clamp(Share, 0.0, 1.0)) / UE_DOUBLE_TWO_PI;
	if (StrokeTimeS > StrokeS * (1.0 - Out)) return StrokeTimeS - StrokeS * (1.0 - Out);
	if (StrokeTimeS > StrokeS * Out) return StrokeTimeS - StrokeS * Out;
	return LastStrokeTimeS - LastStrokeS * (1.0 - Out);
}

void FOsdsGlassRain::Step(double DeltaS, double RainMmPerH, double SpeedMps, EOsdsWipers Mode)
{
	DeltaS = FMath::Clamp(DeltaS, 0.0, 1.0);
	if (RainMmPerH > 0.0)
	{
		if (SinceRainS > 0.0)
		{
			// It rains again: the dry minutes do not count as drops on the places a blade cleared before them.
			StrokeTimeS = FMath::Max(StrokeTimeS - SinceRainS, FMath::Min(StrokeTimeS, StrokeS));
			SinceRainS = 0.0;
		}
		DropRate = DropsPerCm2S(RainMmPerH, SpeedMps);
		Caught = FMath::Fmod(Caught + DropRate * DeltaS, 4096.0);
		CaughtSinceDry = FMath::Min(CaughtSinceDry + DropRate * DeltaS, 1.0e4);
		Wet = CaughtSinceDry <= DropRate * DeltaS ? 1.0 : FMath::Min(Wet + 0.5 * DeltaS, 1.0);
	}
	else if (Wet > 0.0)
	{
		// Drops of a few mm dry in about 4 minutes on a standing car, in under one in a 110 km/h wind (estimate).
		SinceRainS += DeltaS;
		Wet = FMath::Max(Wet - DeltaS * (1.0 / 240.0 + FMath::Abs(SpeedMps) / 30.0 / 60.0), 0.0);
		if (Wet <= 0.0) CaughtSinceDry = 0.0;
	}
	RunSpeed = RunCmPerS(SpeedMps);
	RunCm = FMath::Fmod(RunCm + RunSpeed * DeltaS, 65536.0); // starts over after half an hour or more: the tracks jump once

	StrokeTimeS = FMath::Min(StrokeTimeS + DeltaS, 1.0e4);
	LastStrokeTimeS = FMath::Min(LastStrokeTimeS + DeltaS, 1.0e4);
	// Automatic: a last stroke or two after the rain, then rest.
	const double Seen = RainMmPerH > 0.0 ? CaughtMmPerH(RainMmPerH, SpeedMps) : Wet > 0.0 && SinceRainS < 5.0 ? 4.0 : 0.0;
	double NextStrokeS = StrokeS;
	const double Period = WiperPeriodS(Mode, Seen, NextStrokeS);
	if (Period > 0.0 && StrokeTimeS >= FMath::Max(Period, StrokeS))
	{
		LastStrokeTimeS = StrokeTimeS;
		LastStrokeS = StrokeS;
		StrokeTimeS = FMath::Clamp(StrokeTimeS - FMath::Max(Period, StrokeS), 0.0, DeltaS);
		StrokeS = NextStrokeS;
	}
}

void FOsdsGlassRain::Apply(UMaterialInstanceDynamic& Material, const FOsdsWindscreen& Screen, double EyeYCm, int32 Quality) const
{
	// Two blades side by side, as on most cars here: each parks along the cowl toward the passenger and swings up toward
	// the driver's pillar, the driver's from near that pillar, the other from the middle (mirrored for a driver on the
	// right). Pivots 5 cm under the glass, so the parked blades lie out of sight (sizes: estimates from the glass).
	const double Half = Screen.WidthCm * 0.5, Side = EyeYCm - Screen.BaseCm.Y > 5.0 ? -1.0 : 1.0;
	const double Reach = FMath::Min(Screen.HeightCm * 0.94 + 5.0, Half * 1.1);
	auto Set = [&Material](const TCHAR* Name, double X, double Y, double Z, double W)
	{
		Material.SetVectorParameterValue(Name, FLinearColor(static_cast<float>(X), static_cast<float>(Y), static_cast<float>(Z), static_cast<float>(W)));
	};
	const double RiseX = -Screen.Normal.Z, RiseZ = Screen.Normal.X;
	Set(TEXT("Frame"), Screen.BaseCm.Y, Screen.BaseCm.X * RiseX + Screen.BaseCm.Z * RiseZ, Reach, FMath::Min(Reach, Half * 0.92));
	Set(TEXT("Up"), RiseX, RiseZ, Screen.FrontOfCm, Screen.SillCm);
	Set(TEXT("Wiper"), -0.72 * Half, 0.02 * Half, -5.0, Side);
	Set(TEXT("Arc"), FMath::DegreesToRadians(4.0), FMath::DegreesToRadians(99.0), 9.0, Screen.bTwoFaces ? 1.0 : 0.0);
	Set(TEXT("Stroke"), StrokeTimeS, StrokeS, LastStrokeTimeS, LastStrokeS);
	Set(TEXT("Rain"), Caught, DropRate, CaughtSinceDry, SinceRainS);
	Set(TEXT("Run"), RunCm, FMath::Clamp(RunSpeed / 6.0, -1.0, 1.0), Wet, Quality);
}

const TCHAR* OsdsGlassRain::MaterialPath()
{
	return TEXT("/Game/Vehicle/Materials/M_OsdsGlassRain.M_OsdsGlassRain");
}

bool OsdsGlassRain::IsOn() { return CVarGlassRain.GetValueOnGameThread() != 0; }
int32 OsdsGlassRain::Quality() { return FMath::Clamp(CVarGlassRainQuality.GetValueOnGameThread(), 0, 2); }
EOsdsWipers OsdsGlassRain::Wipers() { return static_cast<EOsdsWipers>(FMath::Clamp(CVarWipers.GetValueOnGameThread(), 0, static_cast<int32>(EOsdsWipers::Count) - 1)); }
void OsdsGlassRain::SetWipers(EOsdsWipers Mode) { CVarWipers->Set(static_cast<int32>(Mode), ECVF_SetByConsole); }

const TCHAR* OsdsGlassRain::WiperWords(EOsdsWipers Mode)
{
	switch (Mode)
	{
	case EOsdsWipers::Off: return TEXT("Off");
	case EOsdsWipers::Low: return TEXT("Low");
	case EOsdsWipers::High: return TEXT("High");
	default: return TEXT("Auto");
	}
}

UMaterialInterface* OsdsGlassRain::GetMaterial()
{
	static TStrongObjectPtr<UMaterialInterface> Cached;
	if (Cached.IsValid())
	{
		return Cached.Get();
	}
	UMaterialInterface* Material = nullptr;
#if !WITH_EDITOR
	Material = LoadObject<UMaterialInterface>(nullptr, MaterialPath(), nullptr, LOAD_NoWarn | LOAD_Quiet);
#else
	if (FApp::CanEverRender() || IsRunningCommandlet())
	{
		UMaterial* Built = NewObject<UMaterial>(GetTransientPackage(), TEXT("M_OsdsGlassRain"), RF_Transient);
		Built->BlendMode = BLEND_Translucent;
		Built->SetShadingModel(MSM_Unlit);
		Built->TwoSided = true;
		Built->SetUsageByFlag(MATUSAGE_StaticLighting, false);
		// The drops stand still on the glass while the street runs behind them: they give their own velocity, or the
		// upscaler would smear them along with the street.
		Built->bOutputTranslucentVelocity = true;
		Built->OpacityMaskClipValue = 0.35f;
		auto Add = [Built](auto* Expression)
		{
			Built->GetExpressionCollection().AddExpression(Expression);
			return Expression;
		};
		UMaterialExpressionCustom* Drops = Add(NewObject<UMaterialExpressionCustom>(Built));
		Drops->Description = TEXT("OSDS rain on glass");
		Drops->Code = GlassRainCode;
		Drops->OutputType = CMOT_Float3;
		Drops->Inputs.Reset();
		auto Input = [Drops](const TCHAR* Name, UMaterialExpression* From, int32 OutputIndex = 0)
		{
			FCustomInput& In = Drops->Inputs.AddDefaulted_GetRef();
			In.InputName = Name;
			In.Input.Connect(OutputIndex, From);
		};
		UMaterialExpressionVertexNormalWS* Normal = Add(NewObject<UMaterialExpressionVertexNormalWS>(Built));
		UMaterialExpressionTransform* NormalLocal = Add(NewObject<UMaterialExpressionTransform>(Built));
		NormalLocal->TransformSourceType = TRANSFORMSOURCE_World;
		NormalLocal->TransformType = TRANSFORM_Local;
		NormalLocal->Input.Connect(0, Normal);
		Input(TEXT("P"), Add(NewObject<UMaterialExpressionLocalPosition>(Built)));
		Input(TEXT("NL"), NormalLocal);
		Input(TEXT("Nw"), Normal);
		Input(TEXT("V"), Add(NewObject<UMaterialExpressionCameraVectorWS>(Built)));
		for (const TCHAR* Name : {TEXT("Frame"), TEXT("Up"), TEXT("Wiper"), TEXT("Arc"), TEXT("Stroke"), TEXT("Rain"), TEXT("Run")})
		{
			UMaterialExpressionVectorParameter* Parameter = Add(NewObject<UMaterialExpressionVectorParameter>(Built));
			Parameter->ParameterName = Name;
			// Dry until the car says otherwise.
			Parameter->DefaultValue = FLinearColor(0.f, 1.f, 0.f, 1.f);
			Input(Name, Parameter, 5);
		}
		for (const TPair<const TCHAR*, ECustomMaterialOutputType>& Named : {TPair<const TCHAR*, ECustomMaterialOutputType>(TEXT("Mask"), CMOT_Float1), TPair<const TCHAR*, ECustomMaterialOutputType>(TEXT("Uv"), CMOT_Float2)})
		{
			FCustomOutput& Output = Drops->AdditionalOutputs.AddDefaulted_GetRef();
			Output.OutputName = Named.Key;
			Output.OutputType = Named.Value;
		}
		Drops->RebuildOutputs();
		// The engine does not export this class's StaticClass: it is found by name, as the instance data nodes are.
		UClass* SceneClass = FindObject<UClass>(nullptr, TEXT("/Script/Engine.MaterialExpressionSceneColor"));
		if (SceneClass)
		{
			UMaterialExpression* Made = Add(NewObject<UMaterialExpression>(Built, SceneClass));
			UMaterialExpressionSceneColor* Scene = static_cast<UMaterialExpressionSceneColor*>(Made);
			Scene->InputMode = EMaterialSceneAttributeInputMode::Coordinates;
			Scene->Input.Connect(2, Drops);
			UMaterialExpressionMultiply* Seen = Add(NewObject<UMaterialExpressionMultiply>(Built));
			Seen->A.Connect(0, Scene);
			Seen->B.Connect(0, Drops);
			Built->GetEditorOnlyData()->EmissiveColor.Connect(0, Seen);
		}
		Built->GetEditorOnlyData()->Opacity.Connect(1, Drops);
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
