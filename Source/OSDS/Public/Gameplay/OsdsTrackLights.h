// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "OsdsTrackLights.generated.h"

class USpotLightComponent;

/** Where an oval's floodlights stand and what light they give (no engine objects, so a test can check it). */
namespace OsdsTrackLights
{
	/** A lamp cluster: where it stands and the point of the track's middle it is aimed at (local m), and its height over the track there. */
	struct FLamp
	{
		FVector2d AtM = FVector2d::ZeroVector;
		FVector2d AimM = FVector2d::ZeroVector;
	};

	/**
	 * As tall and as far out as the masts OsdsScenery draws round an oval (27 m, 5 m outside the road's edge), but not at the
	 * same places: those stand every 110 m along each road, where there is room. Every 60 m is what lights the road evenly,
	 * so most of the light comes from a spot between two drawn masts.
	 */
	constexpr double HeightM = 26.0;
	constexpr double OutsideM = 5.0;
	constexpr double SpacingM = 60.0;
	/** One cluster's peak (cd): about what a 1500 W metal halide sports floodlight throws (estimate). */
	constexpr double PeakCandela = 300000.0;
	constexpr double InnerHalfDeg = 40.0;
	constexpr double OuterHalfDeg = 72.0;
	constexpr double ReachM = 110.0;
	/** What the driver's eye takes the lit track for, lux: a little under the mean on the road, about 240 (OSDS.Gameplay.TrackLights). */
	constexpr double AdaptLux = 200.0;

	/** Lamps round a closed loop (local m, x east, y north), on its outside. */
	TArray<FLamp> Place(const TArray<FVector2d>& Loop, double WidthM);
	/** The light on a level road at a point (lux), summed over the lamps with the engine's own fall-off. */
	double LuxAt(const TArray<FLamp>& Lamps, const FVector2d& PointM);
}

/**
 * The floodlights of an oval in a night race. Real ovals that race at night are lit all round, and their cars have no
 * lamps at all: painted-on headlights. The game lights every oval, also those that have no lights in reality. Without this only the cars' own low beams lit the track, a hand's width from the
 * car ahead, and burnt its tail to white while everything else stayed black.
 */
UCLASS(NotBlueprintable, Transient)
class AOsdsTrackLights : public AActor
{
	GENERATED_BODY()

public:
	AOsdsTrackLights();

	/** Ground: the road under a local point (world cm), false where it is not loaded yet. */
	void Init(TArray<OsdsTrackLights::FLamp>&& InLamps, TFunction<bool(const FVector2d&, FVector&)>&& InGround);
	/** The light at the camera's car, lux: 0 by day, switched off, or where no lamp is up yet. */
	double GetLux(const FVector& NearCm) const;

	virtual void Tick(float DeltaSeconds) override;

private:
	bool IsWanted() const;

	TArray<OsdsTrackLights::FLamp> Lamps;
	TFunction<bool(const FVector2d&, FVector&)> Ground;
	/** One for each lamp that stands on loaded ground; null until then. */
	UPROPERTY(Transient)
	TArray<TObjectPtr<USpotLightComponent>> Lights;
	int32 NextToTry = 0;
	bool bLit = false;
};
