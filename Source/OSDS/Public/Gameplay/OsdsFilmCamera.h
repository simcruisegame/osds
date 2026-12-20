// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

struct FMinimalViewInfo;

/**
 * Cameras for the intro film (scripts/film.ps1), never in a player's drive: -OsdsFilm=0,1,4 cuts through these angles every
 * -OsdsFilmCut= seconds. -OsdsFilmFrom= and -OsdsFilmFor= record every frame at an even 60 a second, from that
 * many seconds after the car first moves, then close the game. -OsdsFilmPack films the car in the thick of a race.
 */
class OSDS_API FOsdsFilmCamera
{
public:
	enum class EAngle : uint8 { Trackside, Wheel, Nose, Helicopter, LowChase, FlyOver, Count };

	/** Asked for on the command line? */
	static bool IsOn();
	/** Moves the view; Body at the ground under the car, forward X. */
	void Update(const UWorld& World, const AActor& Car, const FTransform& Body, const FVector& VelocityMps, double Dt, double Aspect, FMinimalViewInfo& View);
	/** Width of view (deg across) that shows a 5 m car over Share of the picture from DistanceM away. */
	static double FovFor(double DistanceM, double Share);

private:
	void Read();
	void Record(double SpeedMps, double Dt);

	TArray<EAngle> Angles;
	double CutS = 2.5, FromS = -1.0, ForS = 0.0;
	double MovedS = 0.0, ShotS = 0.0;
	int32 Shot = 0;
	bool bRead = false, bNewShot = true, bRecording = false;
	FVector Stand = FVector::ZeroVector;
	double Side = 1.0;
	bool bPack = false;
	TWeakObjectPtr<const AActor> Star;
};
