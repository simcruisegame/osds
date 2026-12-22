// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

struct FMinimalViewInfo;

/**
 * Cameras for the intro film (scripts/film.ps1), never in a player's drive: -OsdsFilm=0,1,4 cuts through these angles every
 * -OsdsFilmCut= seconds. -OsdsFilmFrom= and -OsdsFilmFor= record every frame at an even 60 a second, from that
 * many seconds after the car first moves, then close the game. -OsdsFilmPack films the car in the thick of a race.
 * -OsdsFilmStill counts from the moment the place is loaded, not from the car's first move (the car stands).
 * -OsdsFilmPlayer records what a player sees, with the gauges: the numbers are then the player's cameras (EOsdsView).
 */
class OSDS_API FOsdsFilmCamera
{
public:
	enum class EAngle : uint8 { Trackside, Wheel, Nose, Helicopter, LowChase, FlyOver, BuildFlight, Stands, Overhead, Count };

	/** Asked for on the command line? */
	static bool IsOn();
	/** The player's own cameras and gauges, not the film angles? */
	static bool IsPlayerView();
	/** This frame is the first of a new angle: the last picture must not bleed into it. */
	bool IsCut() const { return bCut; }
	/** Film seconds: 0 at the first recorded frame, below 0 before it. */
	static double ClockS();
	/** The part of a texture this big that one picture takes: the largest middle part in Shot's shape (all of it with no Shot yet), or nothing from a minimized window's. */
	static FIntRect GrabRect(const FIntPoint& Shot, const FIntPoint& Texture);
	/** Counts and records for IsPlayerView; the number of the camera to show now. */
	int32 UpdatePlayerView(double SpeedMps, double Dt);
	/** Moves the view; Body at the ground under the car, forward X. */
	void Update(const UWorld& World, const AActor& Car, const FTransform& Body, const FVector& VelocityMps, double Dt, double Aspect, FMinimalViewInfo& View);
	/** Width of view (deg across) that shows a 5 m car over Share of the picture from DistanceM away. */
	static double FovFor(double DistanceM, double Share);

private:
	void Read();
	void Record(double SpeedMps, double Dt, bool bReady = false);

	TArray<EAngle> Angles;
	TArray<int32> Views;
	double CutS = 2.5, FromS = -1.0, ForS = 0.0;
	double MovedS = 0.0, ShotS = 0.0;
	int32 Shot = 0;
	bool bRead = false, bNewShot = true, bRecording = false;
	FVector Stand = FVector::ZeroVector;
	double Side = 1.0;
	bool bPack = false, bStill = false, bCut = false;
	/** BuildFlight: where the car stood and looked when the flight began. */
	FVector PlaceAt = FVector::ZeroVector, PlaceAhead = FVector::ForwardVector;
	TWeakObjectPtr<const AActor> Star;
};
