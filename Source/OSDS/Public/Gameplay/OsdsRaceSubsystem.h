// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Async/Future.h"
#include "Gameplay/OsdsRaceDriver.h"
#include "Gameplay/OsdsRaceRules.h"
#include "Gameplay/OsdsRaceStart.h"
#include "Gameplay/OsdsRacingLine.h"
#include "Vehicle/OsdsSlipstream.h"
#include "Subsystems/WorldSubsystem.h"
#include "OsdsRaceSubsystem.generated.h"

class AOsdsVehicle;
class AOsdsWorldStreamer;
class UPointLightComponent;

enum class EOsdsRacePhase : uint8
{
	Off,
	/** Asked for: waiting for the ground under the grid to load. */
	Waiting,
	/** On the grid: the five red lights come on one a second, then go out. */
	Countdown,
	/** A rolling start: the field goes round behind the pace car until the green. */
	Pacing,
	Racing,
	/** The player has taken the flag (the others still finish their last lap). */
	Finished,
};

/** One car of the race as the HUD shows it. */
struct OSDS_API FOsdsRaceStanding
{
	/** "You" or the car's number, "#7". */
	FString Name;
	bool bPlayer = false;
	/** Distance raced from the start line (m): laps done times the lap, plus the way round this lap. */
	double ProgressM = 0.0;
	/** Laps completed (0 on the first lap). */
	int32 LapsDone = 0;
	/** Race time at the flag (s), 0 while still racing. */
	double FinishS = 0.0;
	double BestLapS = 0.0;
	FLinearColor Paint = FLinearColor::White;
	/** Laps behind the winner at the flag (0 on the lead lap; read once the flag is out). */
	int32 LapsDown = 0;
	/** The fastest lap of the race so far is this car's. */
	bool bFastestLap = false;
};

/**
 * A race at a real track against cars driven by FOsdsRaceDriver: the same car as the player's, on the
 * same physics, driven only through the pedals and the wheel (no extra grip, no catch-up). Five levels,
 * Rookie to Ace. The cars line up on a grid behind the start/finish line, the player at the back, five
 * red lights come on one a second and go out, and the race runs for osds.Race.Laps laps.
 *
 * The world loads only round the player (OsdsWorldStreamer): a race car beyond the loaded ground runs on
 * along its own speed plan, unseen, and comes back on the road, rolling, where the ground is ready.
 */
/**
 * When a car first reached each 25 m of its race (metres from the grid, laps included): what a timing
 * gap is read from. The gap to the car ahead is the time since it passed where the player is now, as a
 * pit board shows it, not the distance over the player's speed (which reads half a minute behind a car
 * 300 m up the road while the player crawls).
 */
struct OSDS_API FOsdsRaceTrace
{
	static constexpr double StepM = 25.0;

	void Reset(double InBaseM) { BaseM = InBaseM; StartM = 0.0; First = INDEX_NONE; Times.Reset(); }
	/** The car is at ProgressM at ClockS: fills every step it has passed since the last call. */
	void Note(double ProgressM, double ClockS);
	/** The clock when the car first reached ProgressM (between two steps: in proportion), or -1 when it never has or started beyond it. */
	double TimeAt(double ProgressM) const;

	/** Where it started (m), or 0 before the first note. */
	double GetStartM() const { return StartM; }
	/** The clock when it left the 25 m it started in (about when it pulled away), or -1 while it has not. */
	double LeftStartAt() const { return Times.IsValidIndex(First + 1) ? double(Times[First + 1]) : -1.0; }

private:
	double BaseM = 0.0, StartM = 0.0;
	int32 First = INDEX_NONE;
	TArray<float> Times;
};

UCLASS()
class OSDS_API UOsdsRaceSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	static UOsdsRaceSubsystem* Get(const UWorld* World);

	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

	/** Starts a race at the track the player is at (the nearest start/finish line within reach): false and why not, when none. */
	bool StartRace(int32 Level, FString* OutWhyNot = nullptr);
	/** Ends the race: the race cars go. */
	void EndRace();

	EOsdsRacePhase GetPhase() const { return Phase; }
	bool IsOn() const { return Phase != EOsdsRacePhase::Off; }
	int32 GetLevel() const { return Level; }
	int32 GetLaps() const { return RaceLaps; }
	const FString& GetTrackName() const { return TrackName; }
	/** The start of this race (standing or rolling, the pace speed, the restart zone). */
	const FOsdsStartPlan& GetStartPlan() const { return StartPlan; }
	/** A rolling start's phase (read while GetPhase() is Pacing). */
	EOsdsRollPhase GetRollPhase() const { return Roll.GetPhase(); }
	/** A caution on an oval: Green when there is none. */
	EOsdsCautionPhase GetCautionPhase() const { return Caution.GetPhase(); }
	/** The start the menu offers (0 as the series does, 1 standing, 2 rolling; saved). -OsdsRaceStart wins for a run. */
	static int32 GetChosenStart();
	static void SetChosenStart(int32 InStart);
	/** Red lights lit on the gantry (0..5) during the countdown. */
	int32 GetLightsLit() const;
	/** Seconds since the lights went out (0 before). */
	double GetRaceTimeS() const { return RaceClock; }
	/** Seconds since the player took the flag (0 before). */
	double GetFinishedForS() const { return Phase == EOsdsRacePhase::Finished ? Clock - FinishedAtS : 0.0; }
	/** All the cars, the leader first. */
	const TArray<FOsdsRaceStanding>& GetStandings() const { return Standings; }
	/** The player's place (1 the leader), 0 off. */
	int32 GetPlayerPosition() const { return PlayerPosition; }
	/** How much of another car's tow the player has (0..1). */
	double GetPlayerTow() const { return PlayerTow; }
	/** Seconds to the car ahead and to the car behind (< 0 none): time on the clock (FOsdsRaceTrace). */
	double GetGapAheadS() const { return GapAheadS; }
	double GetGapBehindS() const { return GapBehindS; }
	/** The bot drives the player's car (osds.Race.Bot, -OsdsRaceBot: test drives at race pace). */
	bool IsDrivingPlayer() const;
	/** The player's time penalties (s): a jump start (5 s) and track limits (5 s from the fourth offence). */
	double GetPenaltyS() const;
	/** The player's track limits offences so far (the third is the black and white flag). */
	int32 GetTrackLimitStrikes() const;
	/** The chequered flag is out: the first car has finished, and every car finishes at its next crossing. */
	bool IsFlagOut() const { return bFlagOut; }
	/** The player is on the last lap (the white flag): the flag falls for them at their next crossing. */
	bool IsPlayerOnLastLap() const;

	/**
	 * Whether a point is on a race track's surface as the map draws it (a raceway ribbon of the loaded tiles),
	 * up to MarginM past its edge: what the lap timer's track limits and a race's read. False where no tile
	 * round the point is built (bOutKnown false then).
	 */
	static bool IsOnRacingSurface(const AOsdsWorldStreamer& Stream, const FVector& WorldCm, double MarginM, bool* bOutKnown = nullptr);

	/** The level the menu offers (1..5, saved). */
	static int32 GetChosenLevel();
	static void SetChosenLevel(int32 InLevel);
	/** The race cars against the player the menu offers (1..11, saved) and the laps (1..50, saved); -OsdsRaceCars wins for a run. */
	static int32 GetChosenCars();
	static void SetChosenCars(int32 InCars);
	static int32 GetChosenLaps();
	static void SetChosenLaps(int32 InLaps);

private:
	struct FRacer
	{
		TWeakObjectPtr<AOsdsVehicle> Car;
		FOsdsRaceDriver Driver;
		FString Name;
		FLinearColor Paint = FLinearColor::White;
		bool bPlayer = false;
		/** The pace car: it leads a rolling start and is in no classification. */
		bool bPace = false;
		/** Its place in the start order (0 the pole) and where it rides in the formation: metres left of the track's centre. */
		int32 StartIndex = 0;
		double FormLateralM = 0.0;
		int32 Hint = INDEX_NONE;
		/** Where it is round the lap (m from the line), last frame's, and laps crossed (-1 on the grid behind the line). */
		double S = 0.0, LastS = 0.0;
		int32 Laps = -1;
		/** Metres left of the line (+) and speed (m/s) this frame. */
		double LateralM = 0.0, SpeedMps = 0.0;
		/** Running on along its plan, unseen (no ground loaded where it is). */
		bool bVirtual = false;
		double LastZCm = 0.0;
		double StuckS = 0.0, OffS = 0.0;
		double LaneM = 0.0;
		/** The wake it drives in and the push from the car behind (0..1), and its air from them (OsdsSlipstream.h). */
		double WakeNow = 0.0, PushNow = 0.0;
		FOsdsAeroShare Air;
		double LapStartS = 0.0, BestLapS = 0.0, FinishS = 0.0;
		/** Track limits (the player's only: the race cars drive the line). */
		FOsdsTrackLimits Limits;
		double LastProgressM = 0.0;
		/** The whole car off the racing surface, checked ten times a second. */
		bool bWhollyOff = false;
		double SurfaceCheckedAt = -1.0;
		bool bToldLastLap = false;
		FOsdsRaceTrace Trace;
		/** Where an unseen car's body waits. */
		FTransform ParkTransform;
	};

	void TryPlaceGrid();
	void TickCountdown(float Dt);
	void TickPacing(float Dt);
	/** Makes one race car at a local point (rolling at SpeedMps), or null. */
	AOsdsVehicle* MakeCar(const FVector2d& LocalM, const FVector2d& Dir, double NearZCm, double SpeedMps, double* OutZCm);
	/** The rolling start is over: the green. */
	void GoGreen();
	void WarmTyres();
	void RemovePaceCar();
	/** A player who gains a place before passing is allowed takes 5 s (once). */
	void CheckStartPass();
	/** Makes the pace car at a local point, rolling, its amber light on. */
	bool MakePaceCar(const FVector2d& LocalM, const FVector2d& Dir, double NearZCm, double SpeedMps);
	/** Sets each car's speed cap and lane to hold its place in a formation behind the pace car: Order[0] leads,
	 *  the rest ride FormationSlot's distance behind it. The leader keeps PaceAheadM behind the pace car while
	 *  its lights are on, then holds LeaderCapMps. MaxShare: how much faster than pace a car may close up. */
	void HoldFormation(const TArray<FRacer*>& Order, int32 Abreast, double MaxShare, double LeaderCapMps, bool bSetLanes);
	/** The rolling start's rule for one step, with the leader's faults told to the player when the player leads. */
	void ReadRoll(FRacer& Leader, double ToLineM, float Dt);
	/** Cautions on an oval: a stopped car brings out the pace car, the field closes up, one to go, the restart. */
	void TickCaution(float Dt);
	/** The race's cars in order on the track from the leader (the most laps and metres) back. */
	TArray<FRacer*> TrackOrder();
	void TickRacing(float Dt);
	void DriveRacer(FRacer& R, float Dt);
	void UpdateRacerPlace(FRacer& R);
	/** The player's track limits this frame (after UpdateRacerPlace). */
	void UpdateTrackLimits(FRacer& R, float Dt);
	void Tell(const FRacer& R, const FString& Text, float Seconds) const;
	void UpdateStandings();
	/** Each car's air: the tow behind another car, and the push of one behind. */
	void UpdateAir(float Dt);
	/** The player's car's class: which series' start and restart rules the race follows. */
	EOsdsRaceCarClass CarClass() const;
	void ClearCars();
	void HandleRebased(const FVector& OffsetCm);

	AOsdsVehicle* PlayerCar() const;
	AOsdsWorldStreamer* Streamer() const;
	FVector2d ToLocal(const FVector& WorldCm) const;
	FVector ToWorld(const FVector2d& LocalM, double ZCm) const;
	/** The point (local m) and racing direction at distance S round the lap, Lateral m left of the centre line (or of the racing line). */
	void PoseAt(double S, double LateralM, bool bFromLine, FVector2d& OutPos, FVector2d& OutDir) const;
	/** The ground under a local point: false where it is not loaded. */
	bool GroundAt(const FVector2d& LocalM, double NearZCm, FVector& OutCm, FVector& OutNormal) const;
	/** Puts a car on the road at a local point, facing Dir, rolling at the speed given. */
	bool PlaceCar(AOsdsVehicle& Car, const FVector2d& LocalM, const FVector2d& Dir, double NearZCm, double SpeedMps, double* OutZCm = nullptr) const;
	int32 IndexAtS(double S) const;

	EOsdsRacePhase Phase = EOsdsRacePhase::Off;
	int32 Level = 3;
	int32 RaceLaps = 3;
	int32 AutoStartLevel = 0;
	double AutoStartReadyS = 0.0;
	FString TrackId, TrackName;
	double OriginLon = 0.0, OriginLat = 0.0, Kx = 1.0, Ky = 1.0;
	double WidthM = 12.0;
	FOsdsRacingLine Line;
	/** The line is built on a worker (about 150 ms for a 6 km track: one long frame when it was built in StartRace); the race waits for it. */
	TFuture<TSharedPtr<FOsdsRacingLine>> LineJob;
	bool bLineReady = false;
	/** The slope along the line at each point (rad, + uphill), learnt as the cars drive it (NaN not yet). */
	TArray<double> Grades;
	FOsdsLineCar LineCar;
	TArray<FRacer> Racers;
	/** The start, the rolling start's rule, and the pace car (outside Racers: it is not in the race). */
	FOsdsStartPlan StartPlan;
	FOsdsRollingStart Roll;
	FRacer Pace;
	bool bPaceOut = false;
	/** The front row starts this far before the line (m), where the leader goes in the zone (m to the line), and when the green fell (Clock). */
	double RollFromM = 0.0, LeaderGoAtM = 0.0, GreenAtS = -1.0;
	bool bPassPenalty = false;
	/** The caution rule, the restart's plan, the player's time stopped, the cars ahead of the player when the caution came out. */
	FOsdsCaution Caution;
	FOsdsStartPlan RestartPlan;
	double PlayerStoppedS = 0.0;
	TArray<FString> AheadAtCaution;
	bool bCautionPassPenalty = false;
	bool bRestartToldOne = false;
	/** The pace car's lights went off for this start or restart (told once). */
	bool bLightsOff = false;
	EOsdsTrackKind TrackKind = EOsdsTrackKind::Road;
	double TrackLengthMi = 0.0;
	TWeakObjectPtr<UPointLightComponent> PaceLight;
	TArray<FOsdsRaceStanding> Standings;
	int32 PlayerPosition = 0;
	double PlayerTow = 0.0;
	double GapAheadS = -1.0, GapBehindS = -1.0;
	double Clock = 0.0, WaitS = 0.0, CountdownS = 0.0, LightsOutAtS = 5.0, RaceClock = 0.0, PenaltyS = 0.0, FinishedAtS = 0.0;
	/** Race time the leader began the last lap (the white flag), < 0 not yet; the chequered flag is out. */
	double WhiteFlagAtS = -1.0;
	bool bFlagOut = false;
	FVector PlayerGridCm = FVector::ZeroVector;
	/** The grid is made over several frames (one car a frame): how many slots are done, and the player's ground height there. */
	int32 GridMade = -1;
	double GridPlayerZ = 0.0;
	FDelegateHandle RebaseHandle;
	TWeakObjectPtr<AOsdsWorldStreamer> BoundStreamer;
};
