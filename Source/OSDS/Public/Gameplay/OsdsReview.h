// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Async/Future.h"

class AOsdsPlayerController;
struct FOsdsCarPresentationProfile;

/** Steering and gauge measurements that need no world, kept apart for the tests. */
namespace OsdsReviewRules
{
	/** Median of |rim| / |road wheel| over the samples where the road wheel is turned more than MinWheelDeg (0 when none). */
	OSDS_API double SteeringRatio(const TArray<FVector2D>& RimDegWheelDeg, double MinWheelDeg = 2.0);
	/** Steering-wheel turns from full lock to full lock: 2 x the road wheel's full lock x the ratio, over 360. */
	OSDS_API double LockToLockTurns(double FullLockRoadWheelDeg, double Ratio);
	/** A gauge reads wrong when it is off the true value by more than this share of it, or this many units at low values. */
	constexpr double MaxGaugeErrorShare = 0.05;
	constexpr double MaxGaugeErrorFloor = 2.0;
	OSDS_API bool GaugeIsWrong(double Needle, double True);
	/**
	 * The tachometer is checked only while the engine speed is steady. Its needle follows with a 0.04 s lag on purpose, so
	 * a free-revving engine puts it off by 0.04 s x the rate, which is no fault. 500 rpm/s (estimate) keeps that lag to 20 rpm.
	 */
	constexpr double MaxSteadyRpmRate = 500.0;
	OSDS_API bool RpmIsSteady(double Rpm, double LastRpm, double DeltaSeconds);
	/** The tachometer reads wrong when it is off by more than 5 % or 150 rpm, whichever is more. */
	OSDS_API bool RpmGaugeIsWrong(double NeedleRpm, double TrueRpm);
	/**
	 * Does the car have the instrument at all (its data, not what the rig built)? A 1965 Mustang has no tachometer, a stock
	 * car no speedometer. A screen with more than the speed counts for both, though the review cannot read its tachometer.
	 */
	OSDS_API bool HasSpeedometer(const FOsdsCarPresentationProfile& Profile);
	OSDS_API bool HasTachometer(const FOsdsCarPresentationProfile& Profile);
}

/**
 * Evidence for a person to review (-OsdsReview), recorded by the pre-flight robot while it
 * drives: full-size PNG frames at the start, every 5 s and at each event (a pre-flight flag, a
 * spin, a run-off, a hitch over 100 ms, a tile built, a place card shown), each with a JSON
 * sidecar: the true speed and engine speed next to what the speedometer and tachometer needles
 * show, the stick, the rack, the road wheels' drawn steer and the steering wheel's drawn angle,
 * and screen boxes for close-ups (steering wheel, instrument cluster, mirrors, windscreen).
 * At the end, review.json gives the steering ratio the wheel is drawn with (rim degrees per
 * road-wheel degree), lock-to-lock turns, the fastest rim speed, and the gauge errors.
 * Output: <dir>/review/NNN-<seconds>s-<event>.png and .json, <dir>/review.json.
 */
class OSDS_API FOsdsReviewRecorder
{
public:
	void Begin(const FString& InOutputDir);
	/** Guard the scripted drive and sample its renderer without taking any pictures. */
	void BeginTiming(const FString& InOutputDir);
	bool IsOn() const { return bOn; }

	/** Each drive frame: the steering and gauge samples, the place card, and the timed shots. */
	void Tick(AOsdsPlayerController& Player, float DriveSeconds, float DeltaSeconds, float Stick);
	/** Something worth a picture happened; at most one event shot a second. */
	void Event(const FString& Name, float DriveSeconds);

	struct FShot
	{
		FString Name;
		FString Sidecar;
	};

	/** At the screenshot request: the car's state and the close-up boxes for this frame. */
	FShot PrepareShot(AOsdsPlayerController& Player, float DriveSeconds);
	/** The screenshot's pixels: saves the PNG and its sidecar when a shot was prepared. */
	void OnFrame(FShot Shot, int32 Width, int32 Height, const TArray<FColor>& Pixels);

	/** review.json: steering, gauges, events and shots. */
	void Finish(const FString& Verdict, const FString& Reasons);

	/** Stop input guarding and finish pending writes, including when a drive is interrupted. */
	void EndCapture();

	/**
	 * The graphics the engine really has now, as one "REVIEW SETTINGS" log line and JSON: preset,
	 * sg.* levels, output resolution, r.ScreenPercentage, dynamic resolution and the mean actual
	 * screen percentage sampled during the drive. valid=yes only at the top preset, every sg.*
	 * group at the preset's level or higher, the screen's own resolution (-OsdsNativeRes=WxH,
	 * else the primary display) and a screen percentage not below the preset's.
	 */
	FString SettingsJson(bool bLog, bool bGameplay = false);

	/** Where the car is now (the pre-flight sets it each frame): written into each frame's sidecar. */
	void SetPosition(double Lat, double Lon, double HeadingDeg, double PathM) { PosLat = Lat; PosLon = Lon; PosHeadingDeg = HeadingDeg; PosPathM = PathM; }

private:
	double PosLat = 0.0, PosLon = 0.0, PosHeadingDeg = 0.0, PosPathM = 0.0;
	/** A watched run (-OsdsReview): the viewer's input is blocked (Esc passes) and logged, focus changes are logged. */
	void StartGuard();
	void StopGuard();
	TSharedPtr<class IInputProcessor> Guard;
	FDelegateHandle FocusHandle;
	/** The frame pacing each second of the drive (REVIEW PACE lines). */
	int32 PaceFrames = 0;
	float PaceMaxMs = 0.f;
	float NextPaceS = 1.f;
	void SampleResolution();
	double ResFractionSum = 0.0;
	int32 ResFractionSamples = 0;
	float ResFractionMin = 0.f;
	float ResFractionMax = 0.f;
	bool bOn = false;
	bool bTimingOnly = false;
	FString OutputDir;
	float NextTimedS = 0.f;
	float LastEventS = -10.f;
	int32 ShotIndex = 0;
	FString PendingName;
	FString LastPlaceCard;
	float PlaceClock = 0.f;
	/** The stick the driver (the robot) gives now, -1..1. */
	float StickNow = 0.f;

	// Steering.
	TArray<FVector2D> RimWheel;
	double LastRimDeg = 0.0;
	bool bHasRim = false;
	double MaxRimRateDps = 0.0;
	double MaxRimDeg = 0.0;
	double MaxWheelDeg = 0.0;
	double FullLockDeg = 0.0;
	double ProfileRatio = 0.0;
	FString CarId;

	// Gauges.
	/** True until the car's data says it has no such dial, so a dial that was never checked is not taken for a missing one. */
	bool bHasSpeedometer = true;
	bool bHasTachometer = true;
	FString SpeedUnit;
	TArray<double> SpeedErrors;
	TArray<double> RpmErrors;
	int32 SpeedWrongSamples = 0;
	int32 RpmWrongSamples = 0;
	int32 GaugeSamples = 0;
	/** Of the gauge samples, those with a steady engine speed, where the tachometer is checked. */
	int32 RpmGaugeSamples = 0;
	double LastSpeedMps = 0.0;
	double LastRpm = 0.0;
	/** Driven wheels past the slip where their tyre grips best, while the speed is steady: samples, and the largest slip ratio. */
	int32 WheelspinSamples = 0;
	double MaxDrivenSlipRatio = 0.0;

	TArray<FString> Events;
	static constexpr int32 MaxPendingShots = 4;
	TArray<TSharedFuture<FString>> ShotJobs;
	void CollectShots(bool bWait);
	TArray<FString> Shots;
};
