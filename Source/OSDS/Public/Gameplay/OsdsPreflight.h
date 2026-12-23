// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Async/Future.h"
#include "Gameplay/OsdsReview.h"
#include "OsdsPreflight.generated.h"

class APawn;
class APlayerController;
class AOsdsPlayerController;
class AOsdsWorldStreamer;
struct FOsdsRibbon;
struct FOsdsPreflightReadback;
enum class EOsdsView : uint8;

/** One view of a drive in the player's views (-OsdsPlayerViews): when the drive uses it, and what its frames took. */
struct OSDS_API FOsdsViewLeg
{
	/** Short name in the log, the reasons and preflight.json: far, high, seat. */
	FString Name;
	EOsdsView View{};
	/** The share of the drive (0 to 1) at which this view ends. */
	float EndShare = 1.f;
	int32 TimedFrames = 0;
	float FrameP95Ms = 0.f;
	float WorstFrameMs = 0.f;
	int32 Hitches = 0;
};

/** What one pre-flight run measured. */
struct OSDS_API FOsdsPreflightStats
{
	// The drive.
	float DriveSeconds = 0.f;
	float DistanceM = 0.f;
	float MeanSpeedMps = 0.f;
	/** Longest time (s) without a road surface under the car. */
	float OffRoadSeconds = 0.f;
	/** The start fell back to the bundled place (the requested place did not load). */
	bool bFellBack = false;
	/** The start pick found no start and the nearest-road rule placed the car ("OSDS START FALLBACK" in the log). */
	bool bStartByNearestRoad = false;
	/** The start's VIEWCHECK (when it ran). */
	bool bViewCheckRan = false;
	bool bViewCheckPassed = false;
	FString ViewCheckReasons;

	// White sky: of the frame pixels where a view ray hits nothing, the percent that is near white.
	int32 SkySamples = 0;
	float SkyWhitePercent = 0.f;
	float ReferenceEV100 = 0.f;

	// Pop-in: tiles installed, or cars appearing, within the pop-in range in front of the camera.
	int32 TilePopIns = 0;
	int32 CarPopIns = 0;
	/** Frames whose picture changed much more than the drive's usual change, with the camera steady. */
	int32 FlashFrames = 0;
	float MedianFrameDiff = 0.f;

	// Road seams, from the road surface under the path.
	int32 RoadSteps = 0;
	float MaxStepCm = 0.f;
	int32 RoadGaps = 0;
	/**
	 * Edge lip (#127): the road surface at the ribbon's paved edge minus the ground 1 m beyond it, in cm,
	 * sampled each 0.5 m along the path on both sides. Positive = the road stands proud of the ground
	 * (the "raised slab" look); negative = a drop-off. Sides next to another road or a bridge deck are skipped.
	 */
	int32 EdgeLipSamples = 0;
	float EdgeLipMeanCm = 0.f;
	float EdgeLipP95Cm = 0.f;
	float EdgeLipMaxCm = 0.f;
	float EdgeLipMinCm = 0.f;
	/**
	 * Edge jaggedness (#127): where the road mesh really ends across the ribbon's edge, minus the ribbon
	 * edge, per 0.5 m station on both sides (cm), about each side's own mean line (the mean itself is EdgeJagOffsetCm). RMS and largest deviation, and the direction reversals
	 * (steps of 2 cm or more) per 10 m of edge: a stair-step or zig-zag edge scores high, a clean one near 0.
	 */
	int32 EdgeJagSamples = 0;
	float EdgeJagRmsCm = 0.f;
	float EdgeJagMaxCm = 0.f;
	float EdgeJagReversalsPer10m = 0.f;
	/** Mean distance of the mesh edge outside the ribbon edge (cm): the paved shoulder and skirt, not jaggedness. */
	float EdgeJagOffsetCm = 0.f;
	/** Vertical body jolts, and those near a tile border. */
	int32 Jolts = 0;
	int32 BorderJolts = 0;

	// Traffic.
	int32 StuckTraffic = 0;
	/** Traffic cars that came into our path within one car length ahead while we drove (crossing or from the side). */
	int32 TrafficCutIns = 0;
	/** Traffic cars whose body went into our car's body (drove through it). */
	int32 TrafficOverlaps = 0;
	/** Traffic cars that turned round (more than TurnRoundDeg of heading in TurnRoundWindowS). */
	int32 TrafficTurnRounds = 0;
	/** Traffic cars on a motorway ribbon that crossed our road at our level. */
	int32 TrafficAtGrade = 0;
	/** -OsdsPreflightStopAtJunction=N: the seconds asked for, and the seconds held at the stop line. */
	float JunctionHoldAskedS = 0.f;
	float JunctionHoldS = 0.f;

	int32 Frames = 0;

	// Car control: a spin, a slide backwards, a run-off.
	/** Peak slip angle of the rear axle (deg, above 5 m/s): the drive robot's spin measure. */
	float PeakRearSlipDeg = 0.f;
	float PeakYawDps = 0.f;
	/** Longest time (s) the car slid backwards faster than 2 m/s. */
	float ReversedSeconds = 0.f;
	/** Farthest the car's centre went past the paved edge of the road ribbon (m), and the longest time (s) more than MaxOffRibbonM past it. */
	float MaxOffRibbonM = 0.f;
	float OffRibbonSeconds = 0.f;
	/** Longest time (s) with fewer than three wheels on the ground above 5 m/s (a fall through, a launch). */
	float AirborneSeconds = 0.f;
	/** Longest time (s) rolled or pitched past 60 deg (on its side or roof). */
	float FlippedSeconds = 0.f;
	/** Stability control on a straight road (above 15 m/s, steering under 5 %): total and longest (s). */
	float EscStraightSeconds = 0.f;
	float EscStraightLongestS = 0.f;
	/** Stability control acting anywhere (s): how often it works on this road. */
	float EscSeconds = 0.f;
	/** -OsdsPreflightForceSpin: the negative test yanked the stick with the handbrake on. */
	bool bForcedSpin = false;

	// Frame times. The 95th percentiles are of the frames after the warm-up (TimedFrames of them); the rest
	// counts from the first moment the player can drive. Every frame counts, the ones the robot's own
	// screenshots slow down too: a watching player sees those stalls (issue #69: leaving them out left 0 timed frames).
	// Before the drive only the frames in which a start check works are left out (IsCheckFrame).
	int32 TimedFrames = 0;
	float FrameP95Ms = 0.f;
	/** The median: on a refresh of the screen when the screen, not the game, set the pace (scripts/ScreenInfo.ps1). */
	float FrameP50Ms = 0.f;
	/** The 95th percentile game-thread time, and the longest total frame. */
	float GameP95Ms = 0.f;
	float WorstFrameMs = 0.f;
	/** Frames over 50 ms, and over 100 ms (hitches a player sees). */
	int32 SlowFrames = 0;
	int32 Hitches = 0;
	/** How many of Hitches came before the warm-up ended. */
	int32 WarmupHitches = 0;
	/** Each hitch: X the drive second (below 0 before the robot drives off), Y its length (ms). */
	TArray<FVector2f> HitchTimes;
	/** Frames over HitchMs while the loading screen was up: reported, not judged. X: seconds before it went (0 or less), Y the length (ms). */
	TArray<FVector2f> LoadingHitchTimes;
	/** What each of HitchTimes and LoadingHitchTimes spent its time on (OsdsHitch::Cause; empty when not known). */
	TArray<FString> HitchCauses;
	TArray<FString> LoadingHitchCauses;

	/** Photo scans the game opens that are not in data/art/cc0 (issue #264): the walls and the lawn are then not the product's. */
	int32 MissingScans = 0;
	/** Wall and roof scan sets with a map the game could not read (a damaged file is there, so MissingScans does not see it). */
	int32 ScansNotLoaded = 0;

	/** -OsdsPlayerViews: the drive's views in order, each with its own frame times. Empty in a drive from one view. */
	TArray<FOsdsViewLeg> Views;
};

/**
 * The frame times of a drive: one Record per frame with the total (wall) and game-thread time.
 * Every frame is judged for freezes; those after FrameWarmupS of driving also count for the 95th
 * percentile. None is left out, whatever the robot did that frame.
 */
struct OSDS_API FOsdsFrameTimes
{
	/** A frame drawn with the loading screen up, at NowS (any steady clock, s); the last one is the end of the loading screen. */
	void RecordLoading(double NowS, float TotalMs, const FString& Cause = FString());
	/**
	 * A frame in which the player can drive but the robot has not started yet, at NowS on any steady clock (s).
	 * The last one is the start of the drive, so a wait with breaks in it keeps its times right.
	 */
	void RecordBeforeDrive(double NowS, float TotalMs, const FString& Cause = FString());
	/** Leg: the index in Stats.Views of the view that drew the frame, or INDEX_NONE. */
	void Record(float DriveSeconds, float TotalMs, float GameMs, int32 Leg = INDEX_NONE, const FString& Cause = FString());
	/** Fills TimedFrames, the percentiles, WorstFrameMs, SlowFrames and the hitches of Stats, and the times of each of its Views. */
	void Fill(FOsdsPreflightStats& Stats) const;
	int32 AllFrames() const { return AllTotalMs.Num(); }

private:
	void Keep(double Seconds, float TotalMs, const FString& Cause);

	TArray<FVector2d> LoadingHitches;
	/** One for each of LoadingHitches and Hitches. */
	TArray<FString> LoadingCauses;
	TArray<FString> Causes;
	double LoadingEndS = 0.0;
	TArray<float> AllTotalMs;
	/** Frames over HitchMs: the second and the length. The first BeforeDrive of them are on the clock of RecordBeforeDrive. */
	TArray<FVector2d> Hitches;
	int32 BeforeDrive = 0;
	double DriveStartS = 0.0;
	TArray<float> TimedTotalMs;
	TArray<float> TimedGameMs;
	TArray<int32> TimedLeg;
};

namespace OsdsPreflightText
{
	/** The freezes First to Last (not included) as JSON objects: when, how long, and why where it is known. */
	OSDS_API FString Freezes(const TArray<FVector2f>& Times, const TArray<FString>& Causes, int32 First, int32 Last);
	/** The longest freeze in words with its cause; empty without one. */
	OSDS_API FString Longest(const TArray<FVector2f>& Times, const TArray<FString>& Causes);
}

/** The pass rules and the measurements that need no world, kept apart for the tests. */
namespace OsdsPreflightRules
{
	constexpr float MinMeanSpeedMps = 3.3f; // the old 200 m in 60 s, as a simulated-time speed
	/** Off the road surface longer than this is a run-off (a crack under the wheels takes about 0.1 s). */
	constexpr float MaxOffRoadSeconds = 1.f;
	/** A spin: the rear axle slips past 15 deg (the drive robot's SPUN line), or the car slides backwards. */
	constexpr float MaxRearSlipDeg = 15.f;
	constexpr float MaxReversedSeconds = 0.3f;
	/** A fall or a launch: fewer than three wheels down for more than this above 5 m/s. */
	constexpr float MaxAirborneSeconds = 0.5f;
	/** On its side or roof for more than this. */
	constexpr float MaxFlippedSeconds = 1.f;
	/** Stability control on a straight road for this long at once means it misreads ordinary driving. */
	constexpr float MaxEscStraightS = 0.3f;
	/** A run-off: the car's centre more than 2 m past the paved edge for more than 0.5 s. */
	constexpr float MaxOffRibbonM = 2.f;
	constexpr float MaxOffRibbonSeconds = 0.5f;
	/** Slow frames: the 95th percentile frame time after FrameWarmupS of driving. The warm-up excuses no freeze. */
	constexpr float FrameWarmupS = 5.f;
	constexpr float MaxFrameP95Ms = 33.3f; // 30 frames a second; scripts/ReviewLib.ps1 has the same two limits
	/** Not one freeze: a frame over 100 ms fails the drive, from the first moment the player can drive. */
	constexpr float HitchMs = 100.f;
	constexpr int32 MaxHitches = 0;
	/** The p95 rule applies only with at least this many timed frames. */
	constexpr int32 MinTimedFrames = 100;
	constexpr float MaxSkyWhitePercent = 25.f;
	/** Luminance (0-255) from which a sky pixel counts as near white. */
	constexpr float WhiteLuma = 245.f;
	constexpr float PopInRangeM = 150.f;
	constexpr int32 MaxCarPopIns = 2;
	constexpr int32 MaxFlashFrames = 2;
	constexpr float StepCm = 5.f;
	constexpr float JoltMps2 = 8.f;

	// Traffic behaviour, measured ten times a second on each traffic car in our car's frame
	// (Along: m ahead of our centre, Side: m to the side, both centre to centre).
	/** A turn round: the heading changes by at least TurnRoundDeg within TurnRoundWindowS. */
	constexpr double TurnRoundDeg = 150.0;
	constexpr double TurnRoundWindowS = 3.0;
	/** One car length (m): the room a cut-in leaves in front of our bumper at most. */
	constexpr double CarLengthM = 4.5;
	/** Half the length and half the width of our car (m), for the bumper gap and the overlap. */
	constexpr double OwnHalfLengthM = 2.2;
	constexpr double OwnHalfWidthM = 0.9;
	/** No cut-in is counted below this speed of our car (m/s): at a stop line the crossing traffic has priority. */
	constexpr double CutInMinSpeedMps = 2.0;

	/** Samples (time s, yaw deg) in time order: true when the heading turned round within the window. */
	OSDS_API bool IsTurnRound(const TArray<FVector2d>& TimeYawDeg);
	/**
	 * A cut-in: our car drives (CutInMinSpeedMps or more), the other car is in our lane
	 * (|Side| < 1.8 m) with at most one car length from our front bumper to its rear, and
	 * it came across (heading more than 30 deg from ours) or from the side (last sample
	 * |PrevSide| > 2.5 m).
	 */
	OSDS_API bool IsCutIn(double AlongM, double SideM, double PrevSideM, double RelHeadingDeg, double OurSpeedMps, double TheirLengthM);
	/** The two bodies overlap (a car drove into or through ours). */
	OSDS_API bool Overlaps(double AlongM, double SideM, double TheirLengthM);
	/** A motorway car crossing our road (45 to 135 deg) on it (|Side| < 8 m, -10 to 60 m ahead) at our level (|Dz| < 2.5 m). */
	OSDS_API bool IsAtGradeMotorway(const FString& TheirClass, double AlongM, double SideM, double DzM, double RelHeadingDeg);

	/** The photo scans the game opens, relative to data/art/cc0: the lawn's and five maps for each cell of the wall atlas. */
	OSDS_API TArray<FString> RequiredScans();
	/** How many of RequiredScans are not under Root/data/art/cc0, or are empty files. */
	OSDS_API int32 CountMissingScans(const FString& Root);

	/**
	 * The views of a review drive that shows what players see (issue #285): two fifths from far behind, two fifths
	 * from above, and the last fifth from the seat (estimates: each long enough to time, the seat for a few frames).
	 */
	OSDS_API TArray<FOsdsViewLeg> PlayerViews();
	/** The leg of the drive at a time, INDEX_NONE with no legs. */
	OSDS_API int32 LegAt(const TArray<FOsdsViewLeg>& Views, float DriveS, float DriveLengthS);
	/**
	 * Is a picture due on this tick? Not on one that changed the view: that frame is drawn from the new view, while
	 * the camera's place and the sky rays the robot can read are still the old view's. The next tick takes it.
	 */
	OSDS_API bool IsPictureDue(float SinceLastS, float EveryS, bool bNewView);

	/** Empty when the run passes, else the reasons (comma-separated). */
	OSDS_API FString Judge(const FOsdsPreflightStats& Stats);

	/** Fills the frame-time fields of Stats (p95, frames over 50 and 100 ms) from these frames (ms). */
	OSDS_API void MeasureFrames(const TArray<float>& TimedMs, FOsdsPreflightStats& Stats);

	/**
	 * In engine frame Frame, was the frame before it one in which a start check worked? LastCheckFrame is the last
	 * such frame, 0 for none. Actors tick in any order, so the frame just before the check's work can go with it.
	 */
	OSDS_API bool IsCheckFrame(uint64 Frame, uint64 LastCheckFrame);

	/** The 95th percentile (nearest rank) of Ms; 0 for none. */
	OSDS_API float Percentile95(const TArray<float>& Ms);

	/**
	 * Height steps along a path: samples (distance m, height m) in path order. A step is a
	 * sample further than StepCm from the line through its neighbours, all within MaxGapM.
	 */
	OSDS_API int32 CountSteps(const TArray<FVector2f>& DistanceHeight, float& OutMaxStepCm, float MaxGapM = 1.f, TArray<int32>* OutIndices = nullptr);

	/** A step in the edge line of at least this many cm counts toward a direction reversal. */
	constexpr float ReversalCm = 2.f;
	/** Edge jaggedness from the left and right deviation series (path m, cm). */
	OSDS_API void SummariseEdgeJag(const TArray<FVector2f>& Left, const TArray<FVector2f>& Right, FOsdsPreflightStats& Stats);

	/** Mean, 95th percentile (of the absolute lip), largest and smallest of the edge-lip samples (cm). */
	OSDS_API void SummariseEdgeLip(const TArray<float>& LipsCm, FOsdsPreflightStats& Stats);

	/**
	 * Frames whose change (the percent of the picture that changed by more than 40 of 255) is above
	 * max(Floor, Factor x the median), skipping those marked turning.
	 */
	OSDS_API int32 CountFlashes(const TArray<float>& Diffs, const TArray<bool>& Turning, float& OutMedian, float Factor = 3.f, float Floor = 50.f);
}

/**
 * The pre-flight robot (-OsdsPreflight): it drives the real road for 60 s
 * (-OsdsPreflightSeconds=N) through the real input stack, keeping to the
 * right lane of the road ribbon under it near the road's speed limit, slowing
 * for curves and for cars ahead. It records the view at 10 frames a second as
 * JPEG frames, and measures white sky, pop-in, road seams and jolts, and stuck
 * traffic. When -OsdsViewCheck is on, it drives after the VIEWCHECK line.
 *
 * Output: -OsdsPreflightOut=DIR (default Saved/Preflight/manual-<time>)
 * holds frames/00000.jpg ... and preflight.json, and the log has one line
 * PREFLIGHT PASS|FAIL road=<-OsdsPreflightRoad=> car=<id> reasons=<...>.
 * It quits the game when done (-OsdsKeepOpen keeps it).
 */
UCLASS()
class OSDS_API AOsdsPreflight : public AActor
{
	GENERATED_BODY()

public:
	AOsdsPreflight();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	enum class EStage : uint8 { WaitReady, Settle, Drive, DrainReadback, Done };

	/** A road centreline in world cm, one per tile ribbon. */
	struct FLine
	{
		TArray<FVector2d> P;
		TArray<double> HalfW;
		FString Class;
		int8 Travel = 0;
		/** The tile's ribbon (alive while the tile is; the lines are gathered again each frame). */
		const FOsdsRibbon* Ribbon = nullptr;
	};
	/** A place on a line, walking in Dir (+1 along the stations, -1 against). */
	struct FCursor
	{
		int32 Line = INDEX_NONE;
		int32 Seg = 0;
		double T = 0.0;
		int32 Dir = 1;
		bool IsValid() const { return Line != INDEX_NONE; }
	};

	void GatherLines(const AOsdsWorldStreamer* Stream, const FVector& CarCm);
	FCursor FindCursor(const FVector2d& CarXY, const FVector2d& Forward) const;
	/** Walk DistanceCm along the road; false at a dead end (the cursor stops at the end). */
	bool Walk(FCursor& Cursor, double DistanceCm) const;
	/** When Walk last logged a dead end (the log is kept to one every 5 s). */
	mutable double DeadEndLoggedAt = -100.0;
	FVector2d PointAt(const FCursor& Cursor) const;
	FVector2d TangentAt(const FCursor& Cursor) const;

	/** Judges the frame that just ended for a freeze, once the player can drive and before the robot does. */
	void RecordFrameBeforeDrive(double Now);
	void DriveTick(AOsdsPlayerController* Player, float DeltaSeconds);
	void MeasureTick(AOsdsPlayerController* Player, float DeltaSeconds);
	/** -OsdsPreflightSmokeShow: overrides the robot's pedals in turn, so the tyres smoke as they would for a driver. */
	void SmokeShowTick(AOsdsPlayerController* Player, APawn* Pawn, float DeltaSeconds);
	void RequestFrame(APlayerController* Player);
	void OnFrame(int32 Width, int32 Height, const TArray<FColor>& Pixels);
	void StoreFrame(int32 Width, int32 Height, const TArray<FColor>& Pixels,
		const TArray<FVector2D>& Sky, const FRotator& Rotation, FOsdsReviewRecorder::FShot Shot, int32 FrameLeg);
	/** -OsdsPlayerViews: puts the camera in the view of this part of the drive. */
	/** True when it changed the view: this frame is the first one drawn from it. */
	bool UpdateLeg(AOsdsPlayerController* Player);
	void StartReadback();
	void PollReadback();
	void StopReadback(const FString& Failure);
	void CollectJpegs(bool bWait);
	void OnRebased(const FVector& OffsetCm);
	void Finish();

	EStage Stage = EStage::WaitReady;
	double StageStarted = 0.0;
	double Started = 0.0;
	float DriveSeconds = 60.f;
	FString OutputDir;
	FString RoadName;
	FString CarId;
	bool bRequestedStart = false;
	double RequestedLat = 0.0, RequestedLon = 0.0;
	TOptional<FVector2d> DriveStartLonLat;
	double DriveStartHeadingDeg = 0.0;

	TArray<FLine> Lines;
	FCursor Last;
	/** The ribbon the robot followed last frame (compared, never read: its tile can be gone) and
	 *  whether it was a race track's racing surface: FindCursor keeps to it over a parallel neighbour. */
	const FOsdsRibbon* FollowedRibbon = nullptr;
	bool bFollowingTrack = false;
	float Stick = 0.f;
	float SteerIntegral = 0.f;
	double LastYawDeg = 0.0;
	float JoltCooldown = 0.f;

	// Recording.
	float FrameClock = 0.f;
	bool bFramePending = false;
	/** -OsdsPreflightNoFrames: no screenshots, so the frame times are the game's own. */
	bool bNoFrames = false;
	/** -OsdsPreflightKmh=: drive at this speed (slower only for curves and cars), not the road's limit. */
	double SpeedOverrideMps = 0.0;
	bool bKeen = false;
	float TelemetryClock = 0.f;
	/** The robot holds the car on the parking brake while it waits (the brake trigger at rest selects reverse). */
	bool bHoldingParkingBrake = false;
	/** The robot's felt yaw rate (low-passed) and its last stick, for a smooth hand. */
	double SmoothedYawRate = 0.0;
	float LastStick = 0.f;
	float LastThrottle = 0.f;
	/** Every frame the player can drive in: total and game-thread time. */
	FOsdsFrameTimes FrameTimes;
	/** When the player could first drive (real time, s), or below 0: loading, or an editor shader compile runs. */
	double PlayerCanDriveSince = -1.0;
	/** The loading screen was gone at the last tick (WaitReady). */
	bool bWasPlaced = false;
	/** Every drive frame's real time (ms), for the log summary. */
	TArray<float> FrameMs;
	/** -OsdsPreflightForceSpin: the negative test. */
	bool bForceSpin = false;
	float ForceSpinClock = 0.f;
	bool bForceSpinBrake = false;
	/** -OsdsPreflightSmokeShow: the robot stops, does a burnout and a launch, locks the brakes from speed, then spins. */
	bool bSmokeShow = false;
	int32 SmokePhase = 0;
	float SmokeClock = 0.f;
	bool bSmokeHandbrake = false;
	/** The smoke show's review frames already taken, one bit each. */
	uint8 SmokeShots = 0;
	float ReverseNow = 0.f;
	float AirborneNow = 0.f;
	float FlippedNow = 0.f;
	float EscStraightNow = 0.f;
	/** The car has been above 5 m/s once in this drive. */
	bool bHasDriven = false;
	float OffRibbonNow = 0.f;
	/** The next pose log time (index into the pose times). */
	int32 PoseLogNext = 0;
	FDelegateHandle FrameHandle;
	/** The drive's sound is being recorded (StartRecordingOutput), saved as audio.wav at the end. */
	bool bAudioRecording = false;
	TSharedPtr<FOsdsPreflightReadback, ESPMode::ThreadSafe> AsyncCapture;
	int32 FrameIndex = 0;
	TArray<FVector2D> PendingSky;
	FRotator PendingRotation = FRotator::ZeroRotator;
	/** The view leg now, of the frame asked for, and of the last frame stored. */
	int32 Leg = INDEX_NONE;
	int32 PendingLeg = INDEX_NONE;
	int32 LastFrameLeg = INDEX_NONE;
	FOsdsReviewRecorder::FShot PendingShot;
	FString CaptureFailure;
	FRotator LastFrameRotation = FRotator::ZeroRotator;
	TArray<float> LastThumb;
	TArray<float> FrameDiffs;
	TArray<bool> FrameTurning;
	int32 SkyWhite = 0;

	// Measurements.
	FOsdsPreflightStats Stats;
	/** -OsdsReview: frames, sidecars and close-ups for a person to look at. */
	FOsdsReviewRecorder Review;
	/** Frames still being written as JPEG on worker threads. */
	TArray<TSharedFuture<bool>> JpegJobs;
	double SpeedSum = 0.0;
	int32 SpeedSamples = 0;
	FVector LastCarCm = FVector::ZeroVector;
	bool bHasLastCar = false;
	double PathM = 0.0;
	TArray<FVector2f> Surface;
	TArray<uint8> SurfaceIsRoad;
	/** Where each surface sample was (lat, lon), so a step can be found again. */
	TArray<FVector2d> SurfaceLatLon;
	/** Edge-lip samples (cm) and the path distance of the last one (#127). */
	TArray<float> EdgeLips;
	bool bEdgeProfiles = false;
	double LargestProfileLipCm = 0.0;
	TArray<FVector2f> EdgeDevLeft, EdgeDevRight;
	double LastEdgeSampleM = -1.0;
	int32 EdgeSkipNoRoad = 0, EdgeSkipBesideRoad = 0, EdgeSkipNoGround = 0, EdgeSkipNoCursor = 0;
	float OffRoadNow = 0.f;
	double LastVz = 0.0;
	FVector2d LastLevelMps = FVector2d::ZeroVector;
	bool bHasLastVz = false;
	float PopClock = 0.f;
	TSet<FIntPoint> KnownTiles;
	TMap<TWeakObjectPtr<AActor>, FVector> KnownCars;
	TSet<TWeakObjectPtr<AActor>> StuckCars;

	/** What the traffic checks keep per traffic car between samples. */
	struct FTrafficWatch
	{
		TArray<FVector2d> TimeYaw;
		FVector LastCm = FVector::ZeroVector;
		double PrevSideM = 0.0;
		double LastCutInS = -100.0;
		bool bHasPrev = false;
		bool bTurnRoundCounted = false;
		bool bOverlapCounted = false;
		bool bAtGradeCounted = false;
	};
	TMap<TWeakObjectPtr<AActor>, FTrafficWatch> TrafficWatch;
	void WatchTraffic(const AOsdsWorldStreamer* Stream, APawn* Pawn, const FVector& CarCm, const FVector& Forward, double Speed);

	/** -OsdsPreflightStopAtJunction=N: stop at the first stop line ahead and hold N s, then go. */
	float StopAtJunctionS = 0.f;
	/** -OsdsPreflightStopAtM=N: the driver brakes to a stop N metres into the drive and stays there (the start box's test). */
	double StopAtPathM = 0.0;
	double JunctionHeldS = 0.0;
	bool bJunctionDone = false;
	FString JunctionCrossName;
	/** Metres from the car to the stop line of the first road ahead that this road stops for (within 60 m), or -1. */
	double DistanceToStopLine(const FCursor& Here, FString& OutCrossName) const;
	FDelegateHandle RebaseHandle;
	TWeakObjectPtr<AOsdsWorldStreamer> RebaseStream;
};
