// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsWind.h"

#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "Environment/OsdsWeather.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "SceneTypes.h"
#include "World/OsdsGeo.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsWind, Log, All);

namespace OsdsWindImpl
{
	TAutoConsoleVariable<int32> CVarWind(TEXT("osds.World.Wind"), 1,
		TEXT("Wind in trees, shrubs, grass and palms. 1: gusts that travel, by the live weather; far trees stand still and tree shadows are those of the still tree. 2: tree shadows move too (dear). 0: the sway as before. Live."));
	TAutoConsoleVariable<float> CVarWindFar(TEXT("osds.World.WindFar"), 240.f,
		TEXT("Trees farther than this (m, on Ultra; less on lower settings) stand still; the sway goes to nothing over the last 40 % before it. 40 to 500. Live."));
	TAutoConsoleVariable<int32> CVarLeafLight(TEXT("osds.World.LeafLight"), 1,
		TEXT("1: sunlight through leaves by measured leaf values, by kind and season, and lost inside the crown; 0: as before. Live."));

	/** The wind changes over about this long (s, estimate). */
	constexpr float EaseS = 20.f;
	constexpr float StepS = 1.f;

	OsdsWind::FState State;
	TWeakObjectPtr<UWorld> StateWorld;
	FIntPoint StateOrigin = FIntPoint(MAX_int32, MAX_int32);
	double SteppedAt = 0.0;
	int32 SentMode = -1;
	TArray<TWeakObjectPtr<UMaterialInstanceDynamic>> Followers;

	void Send(UMaterialInstanceDynamic& M)
	{
		const int32 Mode = OsdsWind::Mode();
		M.SetVectorParameterValue(TEXT("WindNow"), State.Now(Mode));
		if (Mode == 0) return;
		M.SetVectorParameterValue(TEXT("WindField"), State.Field());
		M.SetVectorParameterValue(TEXT("WindFrame"), State.Frame());
		M.SetVectorParameterValue(TEXT("WindBend"), State.Bend(Mode));
	}

	float Smooth(float A, float B, float X)
	{
		const float T = FMath::Clamp((X - A) / FMath::Max(B - A, 1e-3f), 0.f, 1.f);
		return T * T * (3.f - 2.f * T);
	}
}

namespace OsdsWind
{
	using namespace OsdsWindImpl;

	int32 Mode() { return FMath::Clamp(CVarWind.GetValueOnGameThread(), 0, 2); }
	bool LeafLight() { return CVarLeafLight.GetValueOnGameThread() != 0; }

	int32 Beaufort(float SpeedMs)
	{
		return FMath::Clamp(FMath::RoundToInt(FMath::Pow(FMath::Max(SpeedMs, 0.f) / 0.836f, 2.f / 3.f)), 0, 12);
	}

	// The Beaufort scale on land (NWS, WMO): 2 (1.6 m/s) leaves rustle; 3 (3.4) leaves and small twigs in constant motion;
	// 4 (5.5) small branches move; 5 (8.0) small trees in leaf begin to sway; 6 (10.8) large branches in motion;
	// 7 (13.9) whole trees in motion. The sizes that follow are estimates that keep that order. Drag grows with the
	// square of the wind, and more slowly once the leaves fold and the crown streams.
	float LeanShare(float SpeedMs) { return 1.2e-4f * SpeedMs * SpeedMs / (1.f + SpeedMs / 12.f); }
	float LimbCm(float SpeedMs) { return FMath::Min(0.09f * SpeedMs * SpeedMs, 10.f); }
	float FlutterCm(float SpeedMs) { return FMath::Min(0.35f * SpeedMs * FMath::Min(1.f, SpeedMs / 1.6f), 3.f); }

	// Moore and Maguire 2004 (602 trees of 8 kinds): 0.0948 + 3.4317 D / H^2 Hz, D the trunk at breast height in cm, H in m.
	// Our trunks are a sixtieth of the height, so D = 1.667 H. Bushes: no faster than 1.2 Hz (estimate).
	float SwayHz(float HeightM) { return FMath::Min(0.0948f + 5.72f / FMath::Max(HeightM, 0.1f), 1.2f); }

	bool FState::Step(const FVector2f& ToDir, float ToSpeedMs, float ToGustMs, double NowS, float DeltaS)
	{
		const FVector2f Was = Dir * SpeedMs;
		const FVector2f To = ToDir * ToSpeedMs;
		const float Share = bSet ? 1.f - FMath::Exp(-DeltaS / EaseS) : 1.f;
		FVector2f New = FMath::Lerp(Was, To, Share);
		float NewGust = FMath::Lerp(GustMs, ToGustMs, Share);
		if ((New - To).Size() < 0.02f && FMath::Abs(NewGust - ToGustMs) < 0.02f)
		{
			New = To;
			NewGust = ToGustMs;
		}
		if (bSet && New.Equals(Was, 1e-4f) && FMath::IsNearlyEqual(NewGust, GustMs, 1e-4f)) return false;
		SpeedMs = New.Size();
		if (SpeedMs > 1e-3f) Dir = New / SpeedMs;
		else if (!bSet) Dir = ToDir;
		GustMs = NewGust;
		// Gusts are carried by the wind (Taylor's frozen field). In still air the field creeps.
		const FVector2d NewVelocity = FVector2d(Dir) * 100.0 * FMath::Clamp(SpeedMs, 1.f, 25.f);
		if (bSet) Offset += (Velocity - NewVelocity) * NowS; // the field stands where it stood, and goes on from there
		Velocity = NewVelocity;
		bSet = true;
		return true;
	}

	void FState::Rebase(const FVector2d& ByCm)
	{
		// A jump to another place, not a drive: start afresh, as a float would lose the metres.
		constexpr double Most = 2.0e7;
		if ((Moved + ByCm).GetAbsMax() > Most) { Moved = FVector2d::ZeroVector; return; }
		Moved += ByCm;
		Offset += ByCm;
	}

	FLinearColor FState::Bend(int32 WindMode) const
	{
		const float Steady = LeanShare(0.8f * SpeedMs);
		const float InGust = FMath::Max(LeanShare(FMath::Clamp(GustMs, 1.3f * SpeedMs, 2.2f * SpeedMs)) - Steady, 0.f);
		// Trees are little damped (under 0.05 of critical, Moore and Maguire 2004): they swing on about the lean (0.35: estimate).
		return FLinearColor(Steady, InGust, 0.35f * InGust, WindMode >= 2 ? 1.f : 0.f);
	}

	float FState::Gust(const FVector2d& AtCm, double TimeS) const
	{
		const FVector2d P = AtCm - Offset - Velocity * TimeS;
		double G = 0.5;
		for (int32 i = 0; i < 3; ++i) G += WaveShare[i] * FMath::Sin(P.X * WaveX[i] + P.Y * WaveY[i]);
		return static_cast<float>(G);
	}

	FVector2f FState::Top(const FVector2d& AtCm, float HeightM, float DistanceCm, const FVector2f& Reach, double TimeS, int32 WindMode, bool bShadow) const
	{
		const FLinearColor B = Bend(WindMode);
		const float Live = bShadow ? B.A : 1.f;
		const float Fade = 1.f - Smooth(Reach.X, Reach.Y, DistanceCm);
		const float G = Gust(AtCm, TimeS);
		const double Turn = FMath::Frac((AtCm.X - Moved.X) * PhaseX + (AtCm.Y - Moved.Y) * PhaseY);
		const double Ph = 6.2832 * Turn;
		const double W = 6.2832 * SwayHz(HeightM) * (0.9 + 0.025 * FMath::FloorToDouble(8.0 * FMath::Frac(Turn * 7.31))) * TimeS;
		const float Swing = Live * Fade * B.B * (0.35f + 0.65f * G);
		const float Along = B.R * (Live > 0.5f ? Fade : 1.f) + Live * Fade * B.G * G + Swing * static_cast<float>(FMath::Sin(W + Ph));
		const float Across = 0.5f * Swing * static_cast<float>(FMath::Sin(1.13 * W + 2.1 * Ph));
		const float Stiff = FMath::Lerp(3.f, 1.f, FMath::Clamp(HeightM / 6.f, 0.f, 1.f));
		const FVector2f Off = (Dir * Along + FVector2f(-Dir.Y, Dir.X) * Across) * (100.f * HeightM * Stiff);
		return Off * FMath::Min(1.f, MaxTopCm / FMath::Max(Off.Size(), 1.f));
	}

	float FState::ShadowPushCm(float HeightM, float Away) const
	{
		const FLinearColor B = Bend(1);
		const float Stiff = FMath::Lerp(3.f, 1.f, FMath::Clamp(HeightM / 6.f, 0.f, 1.f));
		return FMath::Min((Away > 0.f ? Away * (B.G + B.B) : -Away * B.B) * 100.f * HeightM * Stiff, MaxPushCm);
	}

	void Update(UWorld* World, const FOsdsWeatherConditions& Weather, double NorthYawDeg, const FOsdsWorldFrame& Frame)
	{
		if (!World) return;
		const double NowS = World->GetTimeSeconds();
		if (StateWorld != World)
		{
			StateWorld = World;
			State = FState();
			StateOrigin = Frame.OriginTile;
			SteppedAt = NowS;
		}
		bool bChanged = false;
		if (Frame.OriginTile != StateOrigin)
		{
			// As FOsdsWorldFrame::RebaseTo moves everything that stands.
			State.Rebase(FVector2d(static_cast<double>(StateOrigin.X - Frame.OriginTile.X), static_cast<double>(StateOrigin.Y - Frame.OriginTile.Y)) * Frame.TileSizeCm());
			StateOrigin = Frame.OriginTile;
			bChanged = true;
		}
		if (!State.bSet || NowS - SteppedAt >= StepS || NowS < SteppedAt)
		{
			const double Downwind = FMath::DegreesToRadians(Weather.WindFromDeg + NorthYawDeg + 180.0);
			const float Speed = FMath::Clamp(Weather.WindSpeedMs, 0.0f, 30.0f);
			// No gusts in the report: 1.6 times the wind (estimate, open country).
			const float Gust = FMath::Clamp(Weather.WindGustMs <= Speed ? 1.6f * Speed : Weather.WindGustMs, 0.0f, 45.0f);
			const bool bFirst = !State.bSet;
			bChanged |= State.Step(FVector2f(static_cast<float>(FMath::Sin(Downwind)), static_cast<float>(-FMath::Cos(Downwind))), Speed, Gust, NowS, static_cast<float>(FMath::Max(NowS - SteppedAt, 0.0)));
			SteppedAt = NowS;
			UE_CLOG(bFirst, LogOsdsWind, Display, TEXT("Wind %.1f m/s (Beaufort %d), gusts %.1f; osds.World.Wind %d"), Speed, Beaufort(Speed), Gust, Mode());
		}
		if (!bChanged && SentMode == Mode()) return;
		SentMode = Mode();
		for (int32 i = Followers.Num() - 1; i >= 0; --i)
		{
			if (UMaterialInstanceDynamic* M = Followers[i].Get()) Send(*M);
			else Followers.RemoveAtSwap(i);
		}
	}

	void Follow(UMaterialInstanceDynamic* Material)
	{
		if (!Material) return;
		Followers.AddUnique(Material);
		if (State.bSet) Send(*Material);
	}

	bool Knows(const UMaterialInstanceDynamic* Material)
	{
		FLinearColor Value;
		return Material && Material->GetVectorParameterValue(FMaterialParameterInfo(TEXT("WindNow")), Value);
	}

	FVector2f ReachCm(float ViewScale, bool bShrub)
	{
		const float Preset = FMath::Clamp(ViewScale / 0.85f, 0.5f, 1.f); // as the trees' own distances
		// A bush's few centimetres are under a pixel at 90 m (1080p, 90 degrees across: a pixel is 9 cm there).
		const float End = 100.f * Preset * (bShrub ? 90.f : FMath::Clamp(CVarWindFar.GetValueOnGameThread(), 40.f, 500.f));
		return FVector2f(0.6f * End, End);
	}

	void Apply(UStaticMeshComponent* Component, const FVector2f& Reach, float ViewScale, int32 WindMode)
	{
		if (!Component) return;
		// The engine measures to the crown's middle, the shader to the foot, and multiplies its distance by the view
		// distance setting: 30 m to spare, so it stops only trees that stand still already.
		const int32 Stop = WindMode == 0 ? 0 : FMath::CeilToInt((Reach.Y + 3000.f) / FMath::Max(ViewScale, 0.05f));
		const EShadowCacheInvalidationBehavior Shadow = WindMode == 1 ? EShadowCacheInvalidationBehavior::Rigid : EShadowCacheInvalidationBehavior::Auto;
		if (Component->ShadowCacheInvalidationBehavior == Shadow && Component->WorldPositionOffsetDisableDistance == Stop) return;
		Component->SetWorldPositionOffsetDisableDistance(Stop);
		Component->ShadowCacheInvalidationBehavior = Shadow;
		// The setter reaches only Nanite proxies (FStaticMeshSceneProxy keeps the distance it was made with, UE 5.8), and
		// our trees are not Nanite: a new proxy for either change.
		Component->MarkRenderStateDirty();
	}

	// Leaf transmittance over reflectance in the visible, measured (Majasalmi and Bright 2019, GMD 12, 3923, temperate):
	// broadleaf 0.06 / 0.08, needles 0.04 / 0.08; grass has CLM5's 0.05 / 0.11 (its transmittance was not measured there).
	// How that splits over red, green and blue is an estimate that keeps the mean: chlorophyll and carotenoids take the
	// blue twice on the way through, so the light comes out yellow-green.
	FLinearColor LeafThrough(ELeaf Kind, float Turning, bool bYoung, bool bOn)
	{
		if (!bOn) return FLinearColor(0.f, 0.f, 0.f, 0.f);
		FLinearColor T;
		switch (Kind)
		{
		case ELeaf::Broadleaf: T = FLinearColor(0.70f, 0.90f, 0.30f); break;
		case ELeaf::Needle: T = FLinearColor(0.45f, 0.60f, 0.25f); break;
		case ELeaf::Sage: T = FLinearColor(0.30f, 0.36f, 0.20f); break; // thick and felted (estimate)
		case ELeaf::Grass: T = FLinearColor(0.42f, 0.54f, 0.18f); break;
		default: return FLinearColor(0.f, 0.f, 0.f, 1.f); // twigs let nothing through
		}
		if (Kind == ELeaf::Broadleaf)
		{
			// An old leaf loses its chlorophyll first and lets red through (yellow); a young one is thin and pale (estimates).
			const FLinearColor To = bYoung ? FLinearColor(0.95f, 1.25f, 0.35f) : FLinearColor(1.60f, 1.10f, 0.30f);
			T = FMath::Lerp(T, To, FMath::Clamp(Turning, 0.f, 1.f));
		}
		// The engine's two-sided foliage light sends on two thirds of the colour it is given (its lobe over the half
		// sphere): 1.5 makes it whole. A card is a clump, light meets more than one leaf in it: 0.6 (estimate).
		const float Lobe = 1.5f, Clump = 0.6f;
		T *= Lobe * Clump;
		T.A = 1.f;
		return T;
	}

	// Beer's law: leaves turned every way (0.5) times leaf area a cubic metre of crown (0.5 broadleaf, 0.8 conifer: estimates,
	// from a leaf area index near 5 over a crown 6 to 10 m deep).
	float CrownLossPerM(ELeaf Kind)
	{
		switch (Kind)
		{
		case ELeaf::Broadleaf: return 0.25f;
		case ELeaf::Needle: return 0.40f;
		default: return 0.f;
		}
	}

	FString GustCode()
	{
		return FString::Printf(TEXT(R"HLSL(
float2 gp = OriginWS.xy - Field.xy - Field.zw * T;
float g = 0.5 + %.3f * sin(dot(gp, float2(%.6f, %.6f))) + %.3f * sin(dot(gp, float2(%.6f, %.6f))) + %.3f * sin(dot(gp, float2(%.6f, %.6f)));
)HLSL"), WaveShare[0], WaveX[0], WaveY[0], WaveShare[1], WaveX[1], WaveY[1], WaveShare[2], WaveX[2], WaveY[2]);
	}

	// The light that shines: the sun, or the moon when that is the brighter or the sun is down. A light that is switched
	// off leaves "straight up" in its place (the sun below -18 degrees, OsdsEnvironment), so its height alone will not do.
	static const TCHAR* LightCode = TEXT(R"HLSL(
float3 sun = ResolvedView.AtmosphereLightDirection[0].xyz;
if (sun.z < -0.02 || dot(ResolvedView.AtmosphereLightIlluminanceOnGroundPostTransmittance[1].rgb, float3(1.0, 1.0, 1.0)) > dot(ResolvedView.AtmosphereLightIlluminanceOnGroundPostTransmittance[0].rgb, float3(1.0, 1.0, 1.0)))
	sun = ResolvedView.AtmosphereLightDirection[1].xyz;
)HLSL");

	// FState::Top is the same sum for a tree's top: keep the two equal. The whole tree (wood and leaves alike) bends with
	// the square of its height; limbs move more the farther out they reach; only leaf cards flutter (Leaf 1).
	// Up: the tree's own height as a vector. Live: 1 in the picture, WindBend.w in the shadow pass; at 0 a shadow is
	// that of the tree at its steady lean, which only the weather changes. That still tree is moved along the light by as
	// much as a gust can move the real one away from it (FState::ShadowPushCm): its shadow falls on the same ground, and
	// the leaves a gust pushes back do not go dark behind their own still shadow.
	// A tree's rate is one of eight steps: at a rate taken from its place as it is, the last digit of that place would
	// be worth radians after an hour, and every tree would jump when the floating origin moves.
	FString TreeCode()
	{
		const FString Sway = FString::Printf(TEXT(R"HLSL(
float d = length(OriginWS - Cam);
float fade = 1.0 - smoothstep(Reach.x, max(Reach.y, Reach.x + 1.0), d);
float moving = Live * fade;
float hcm = max(length(Up), 1.0);
float hm = hcm * 0.01;
float turn = frac(dot(OriginWS.xy - Frame.xy, float2(%.5f, %.5f)));
float ph = 6.2832 * turn;
float w = 6.2832 * min(0.0948 + 5.72 / max(hm, 0.1), 1.2) * (0.9 + 0.025 * floor(8.0 * frac(turn * 7.31))) * T;
float swing = moving * Bend.z * (0.35 + 0.65 * g);
float along = Bend.x * (Live > 0.5 ? fade : 1.0) + moving * Bend.y * g + swing * sin(w + ph);
float across = 0.5 * swing * sin(1.13 * w + 2.1 * ph);
float give = hcm * lerp(3.0, 1.0, saturate(hm / 6.0));
float2 top = (Now.xy * along + float2(-Now.y, Now.x) * across) * give;
top *= min(1.0, %.1f / max(length(top), 1.0));
float h = saturate(Rel.z / hcm);
float3 off = float3(top * (h * h), 0.0);
)HLSL"), PhaseX, PhaseY, MaxTopCm);
		const FString Push = FString::Printf(TEXT(R"HLSL(
	float away = -dot(Now.xy, sun.xy);
	float push = give * h * h * (away > 0.0 ? away * (Bend.y + Bend.z) : -away * Bend.z);
	push += 0.5 * h * (Frame.z * min(length(Rel.xy) * 0.005, 2.0) + Leaf * Reach.z * Frame.w);
	off -= sun * min(push, %.1f);
}
)HLSL"), MaxPushCm);
		return FString(TEXT("if (Now.w > 0.5) {\n")) + GustCode() + Sway + TEXT("if (Live < 0.5)\n{") + LightCode + Push + TEXT(R"HLSL(
float limb = Live * Frame.z * (1.0 - smoothstep(4000.0, 9000.0, d));
BRANCH
if (limb > 0.0)
{
	float reach = min(length(Rel.xy) * 0.005, 2.0) * h; // 1 for 2 m out
	float lp = ph + dot(Rel, float3(0.011, 0.013, 0.009));
	float s1 = sin(T * 6.9 + lp), s2 = sin(T * 5.3 + 1.7 * lp);
	off += float3(Now.xy * s1, 0.7 * s2) * (limb * reach * (0.3 + 0.7 * g));
	float leaf = Leaf * Reach.z * Live * Frame.w * (1.0 - smoothstep(2500.0, 5500.0, d)) * (0.4 + 0.6 * g);
	float fp = 3.0 * ph + dot(Rel, float3(0.050, 0.043, 0.061));
	float f1 = sin(T * 19.0 + fp), f2 = sin(T * 23.0 + 1.6 * fp);
	off += float3(f1, f2, f1 * f2) * (leaf * h);
}
return off;
}
)HLSL");
	}

	// The crown is an ellipsoid of leaves (CrownCentre, CrownRadii, the mesh's own cm). From this vertex to where the sun's
	// ray leaves it, light is lost by Beer's law. AX, AY, AZ: one mesh cm along each axis, in the world (turned and scaled,
	// never sheared), so the sun's way per world cm in mesh cm is dot(sun, axis) / axis squared.
	// Where the tree's own shadow is drawn it takes most of that light already: only 0.4 of the loss is left (estimate).
	FString CrownLightCode()
	{
		return FString(TEXT("if (Through.w < 0.5 || Shade.x <= 0.0 || CrownRadii.x > 1.0e5) return 1.0;\n")) + LightCode + TEXT(R"HLSL(
float3 s = float3(dot(sun, AX) / max(dot(AX, AX), 1.0e-6), dot(sun, AY) / max(dot(AY, AY), 1.0e-6), dot(sun, AZ) / max(dot(AZ, AZ), 1.0e-6));
float3 q = (LP - CrownCentre.xyz) / max(CrownRadii.xyz, 1.0);
float3 k = s / max(CrownRadii.xyz, 1.0);
float a = max(dot(k, k), 1.0e-12), b = dot(q, k), c = dot(q, q) - 1.0;
float disc = b * b - a * c;
if (disc <= 0.0) return 1.0;
float way = max((sqrt(disc) - b) / a, 0.0) * 0.01;
float own = lerp(0.4, 1.0, smoothstep(0.6 * Shade.y, max(Shade.y, 1.0), Dist));
return exp(-Shade.x * way * own);
)HLSL");
	}
}
