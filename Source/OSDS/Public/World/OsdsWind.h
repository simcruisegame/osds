// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class UMaterialInstanceDynamic;
class UStaticMeshComponent;
class UWorld;
struct FOsdsWeatherConditions;
struct FOsdsWorldFrame;

/**
 * The one wind of trees, shrubs, grass and palms (osds.World.Wind), and the light that comes through their leaves
 * (osds.World.LeafLight). The weather's wind is eased here and handed to the materials as a few numbers; each
 * material works its own bend out from them in the vertex shader. Gusts are one field over the ground that travels
 * downwind, so a gust runs through a wood and bends the grass under it.
 *
 * The field's place is Offset + Velocity * time, never speed * time: when the wind changes, Offset takes up the
 * difference and no plant jumps. The engine draws the frame before with the same numbers and the time before, so
 * the motion vectors are the plants' own movement.
 */
namespace OsdsWind
{
	/** osds.World.Wind: 0 as before, 1 the new wind with shadows of the still trees, 2 their shadows move too. */
	OSDS_API int32 Mode();
	OSDS_API bool LeafLight();

	/** The Beaufort force of a wind at 10 m (WMO: v = 0.836 B^1.5 m/s). */
	OSDS_API int32 Beaufort(float SpeedMs);
	/** How far a tree's top leans in a steady wind, as a share of its height. */
	OSDS_API float LeanShare(float SpeedMs);
	/** How far a limb 2 m long moves either way (cm), and one leaf cluster. */
	OSDS_API float LimbCm(float SpeedMs);
	OSDS_API float FlutterCm(float SpeedMs);
	/** Times a second a tree this tall sways. */
	OSDS_API float SwayHz(float HeightM);

	/** The most a tree's top is moved by the bend (cm), and the most any vertex may move: what the engine adds to the bounds. */
	constexpr float MaxTopCm = 75.f;
	constexpr float MaxOffsetCm = 110.f;
	/** The most the still tree is moved along the light in the shadow pass (cm). */
	constexpr float MaxPushCm = 60.f;
	/** The gust field's three waves (radians a cm): 80 to 150 m long, across each other (estimate). */
	constexpr float WaveX[3] = { 0.00052f, -0.00031f, 0.00061f };
	constexpr float WaveY[3] = { 0.00033f, 0.00052f, -0.00049f };
	constexpr float WaveShare[3] = { 0.22f, 0.16f, 0.12f };
	/** A tree's own beat comes from where it stands (turns a cm): 4 m on, it is somewhere else in its sway. */
	constexpr float PhaseX = 0.0073f, PhaseY = 0.0119f;

	/** What the materials get. */
	struct OSDS_API FState
	{
		FVector2f Dir = FVector2f(1.f, 0.f);
		float SpeedMs = 0.f, GustMs = 0.f;
		/** The gust field: where it is at time 0 (cm) and how it moves (cm/s). */
		FVector2d Offset = FVector2d::ZeroVector, Velocity = FVector2d::ZeroVector;
		/** How far the world's origin has moved, so that a tree keeps its beat (cm). */
		FVector2d Moved = FVector2d::ZeroVector;
		bool bSet = false;

		/** Goes DeltaS towards the weather's wind; the first time at once. True when the numbers changed. */
		bool Step(const FVector2f& ToDir, float ToSpeedMs, float ToGustMs, double NowS, float DeltaS);
		/** Every plant moved by ByCm (the floating origin). */
		void Rebase(const FVector2d& ByCm);

		FLinearColor Now(int32 WindMode) const { return FLinearColor(Dir.X, Dir.Y, SpeedMs, static_cast<float>(WindMode)); }
		FLinearColor Field() const { return FLinearColor(Offset.X, Offset.Y, Velocity.X, Velocity.Y); }
		FLinearColor Frame() const { return FLinearColor(Moved.X, Moved.Y, LimbCm(SpeedMs), FlutterCm(SpeedMs)); }
		/** The top's steady lean, what a full gust adds and the sway about it, as shares of the height; w: shadows move. */
		FLinearColor Bend(int32 WindMode) const;

		/** The gust (0 to 1) at a place, as the shader works it out. */
		float Gust(const FVector2d& AtCm, double TimeS) const;
		/** Where the top of a tree stands from its still place (cm), as the shader works it out. bShadow: in the shadow pass. */
		FVector2f Top(const FVector2d& AtCm, float HeightM, float DistanceCm, const FVector2f& Reach, double TimeS, int32 WindMode, bool bShadow) const;
		/**
		 * How far along the light the still tree's top is moved in the shadow pass (cm; mode 1), so that no gust puts the
		 * tree behind its own shadow. Away: how much of the wind blows away from the light (-1 to 1).
		 */
		float ShadowPushCm(float HeightM, float Away) const;
	};

	/** Takes the weather's wind (each tick of any plant; it does its work once a second) and tells the materials. */
	OSDS_API void Update(UWorld* World, const FOsdsWeatherConditions& Weather, double NorthYawDeg, const FOsdsWorldFrame& Frame);
	/** This material follows the wind from now on. */
	OSDS_API void Follow(UMaterialInstanceDynamic* Material);
	/** Its saved copy knows the new wind; one from before does not, and keeps the old sway. */
	OSDS_API bool Knows(const UMaterialInstanceDynamic* Material);

	/** From where to where (cm) the bend goes to nothing. */
	OSDS_API FVector2f ReachCm(float ViewScale, bool bShrub);
	/**
	 * The engine's side of it for a component of trees: past the reach it does not work the wind out at all, and with
	 * still shadows a tree does not make its cached shadow pages stale each frame. bOn false: as before.
	 */
	OSDS_API void Apply(UStaticMeshComponent* Component, const FVector2f& Reach, float ViewScale, int32 WindMode);

	enum class ELeaf : uint8 { Broadleaf, Needle, Sage, Grass, Bare };
	/**
	 * The light a leaf lets through as a multiple of what it reflects (rgb), for the materials' "LeafThrough"; a: on.
	 * Turning: 0 in full leaf, 1 with every leaf old (autumn) or just out (bYoung).
	 */
	OSDS_API FLinearColor LeafThrough(ELeaf Kind, float Turning, bool bYoung, bool bOn);
	/** How fast light is lost on its way through a crown (a metre). */
	OSDS_API float CrownLossPerM(ELeaf Kind);

	/** For the materials' custom nodes: the lines that set the gust g from OriginWS, Field and T. */
	OSDS_API FString GustCode();
	/** The trees' offset: returns it when WindNow.w is on, else goes on with what follows. */
	OSDS_API FString TreeCode();
	/** The share of the sun left at this place in the crown (custom node, a vertex at a time). */
	OSDS_API FString CrownLightCode();
}
