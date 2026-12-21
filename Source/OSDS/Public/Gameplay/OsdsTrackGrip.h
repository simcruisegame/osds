// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsRacingLine.h"
#include "Subsystems/WorldSubsystem.h"
#include "World/OsdsGeo.h"

#include "OsdsTrackGrip.generated.h"

struct FOsdsTrack;

/**
 * Where a race track's rubber lies, from its racing line (OsdsTrackRubber: the grip a car uses, spread along and
 * across the line; marbles outside the corner exits), in metres about the track's start (+X east, +Y north, the lap
 * timer's frame). One per track, the same for the tyres (OsdsVehicleMovementComponent) and the drawn groove
 * (OsdsTileBuilder: the asphalt's VC.b, marbles in VC.g), so what is seen is what grips. Any thread once built.
 */
struct OSDS_API FOsdsTrackRubberMap
{
	FString TrackId;
	bool bConcrete = false;
	double Lon0 = 0.0, Lat0 = 0.0, MetresPerDegLon = 1.0, MetresPerDegLat = 1.0;
	double HalfWidthM = 7.0;
	FOsdsRacingLine Line;
	/** OsdsTrackRubber::Along: the rubber laid along the line (0-1, 1 at the most). */
	TArray<double> Along;
	/** The drawn groove (OsdsTileBuilder, the asphalt's VC.g): the offset from the line, +-GrooveRangeM over 0-1. */
	static constexpr double GrooveRangeM = 32.0;
	/** The drawn marbles (VC.r on a track ribbon): at most this, below the gravel flag's 0.5. */
	static constexpr double MarblesColour = 0.45;
	/** Line points by 16 m cell of the local frame. */
	TMap<FIntPoint, TArray<int32>> Grid;

	static constexpr double GridM = 16.0;

	FVector2d ToLocal(double Lon, double Lat) const { return FVector2d((Lon - Lon0) * MetresPerDegLon, (Lat - Lat0) * MetresPerDegLat); }
	/** The racing line's point nearest a place and the place's offset across from it (m, + to the line's left); false off the track. */
	bool Nearest(double Lon, double Lat, int32& OutIndex, double& OutOffsetM) const;
	/** The line's rubber (0-1) and marbles (0-1) at a place, as laid down over a full weekend; false off the track. */
	bool Sample(double Lon, double Lat, double& OutRubber, double& OutMarbles, double AcrossScale = 1.0) const;
	/** From a track's course (false when it has none or the line does not build). */
	static TSharedPtr<const FOsdsTrackRubberMap, ESPMode::ThreadSafe> Build(const FOsdsTrack& Track);
};

/** The track the player is on now and how much rubber its session has laid (published by UOsdsTrackGripSubsystem). */
struct OSDS_API FOsdsTrackSession
{
	TSharedPtr<const FOsdsTrackRubberMap, ESPMode::ThreadSafe> Map;
	/** The world frame when published (world cm to lon, lat on the physics thread). */
	FOsdsWorldFrame Frame;
	/** The session's rubber: green (surfaces.json rubber.green) after a rain or at the start, 1 after a weekend's laps. */
	double Level = 0.3;
	/** Years since the surface was laid (negative: not known). */
	double AgeYears = -1.0;
};

namespace OsdsTrackGrip
{
	/** The rubber map of a track, built once and kept (thread-safe; the tile builder's workers ask too). */
	OSDS_API TSharedPtr<const FOsdsTrackRubberMap, ESPMode::ThreadSafe> MapFor(const FOsdsTrack& Track);

	OSDS_API void Publish(TSharedPtr<const FOsdsTrackSession, ESPMode::ThreadSafe> Session);
	OSDS_API TSharedPtr<const FOsdsTrackSession, ESPMode::ThreadSafe> Current();

	/** Rubber (the session's level in it) and marbles under a world point (cm); false off the track. */
	OSDS_API bool At(const FOsdsTrackSession& Session, const FVector& WorldCm, double& OutRubber, double& OutMarbles);

	/**
	 * The session's rubber after Dt seconds: CarLaps (laps driven by all cars on the track in that time) lay it down
	 * (surfaces.json rubber: full after car_laps_to_full; concrete builds concrete_build times faster), a caution on
	 * concrete picks it back up (concrete_wipe), rain washes it back to green (about 10 minutes soaked, estimate).
	 */
	OSDS_API double StepLevel(double Level, double CarLaps, double WetShare, double DtS, bool bConcrete, bool bCaution);
}

/**
 * The race track the player is on: publishes its session (OsdsTrackGrip::Current) for the tyres, lays rubber as the
 * cars lap it, washes it off in the rain, and tells the asphalt material how rubbered the groove is (TrackRubber).
 */
UCLASS()
class OSDS_API UOsdsTrackGripSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

	/** The session's rubber now (0-1; green at the start), -1 off a track. */
	double GetLevel() const { return TrackId.IsEmpty() ? -1.0 : Level; }
	/** Sets the session's rubber (osds.Track.Rubber; tests). */
	void SetLevel(double InLevel);

private:
	void PushMaterial();

	FString TrackId;
	double Level = 0.3;
	double AgeYears = -1.0;
	double SinceCheckS = 0.0;
	double PushedLevel = -1.0;
	TSharedPtr<const FOsdsTrackRubberMap, ESPMode::ThreadSafe> Map;
	FOsdsWorldFrame PublishedFrame;
};
