// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Async/Future.h"
#include "Gameplay/OsdsRaceCare.h"
#include "Gameplay/OsdsRaceControl.h"
#include "Gameplay/OsdsRaceDice.h"
#include "Gameplay/OsdsRaceDriver.h"
#include "Gameplay/OsdsRaceReset.h"
#include "Gameplay/OsdsRaceRules.h"
#include "Gameplay/OsdsRaceStart.h"
#include "Gameplay/OsdsRacingLine.h"
#include "Vehicle/OsdsSlipstream.h"
#include "Subsystems/WorldSubsystem.h"
#include "OsdsRaceSubsystem.generated.h"

class AOsdsTrackLights;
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

	/** Starts a race at the track the player is at (the nearest start/finish line within reach): false and why not, when none.
	 *  InQuickId: a quick race (OsdsQuickRace), whose laps, field and stages replace the player's choices for this race only. */
	bool StartRace(int32 Level, FString* OutWhyNot = nullptr, const FString& InQuickId = FString());
	/** Ends the race: the race cars go. */
	void EndRace();
	/** A race at this track (the chosen one, OsdsTracks::Chosen) as soon as the player's car stands on it. Off again when another place is chosen first. */
	void AskRace(const FString& AtTrackId, int32 InLevel, const FString& InQuickId = FString());
	bool IsRaceAsked() const { return !AskedTrackId.IsEmpty(); }

	EOsdsRacePhase GetPhase() const { return Phase; }
	bool IsOn() const { return Phase != EOsdsRacePhase::Off; }
	int32 GetLevel() const { return Level; }
	/** The quick race this race is, kept after it ends ("Race again" is the same race); empty for a race of the player's own. */
	const FString& GetQuickId() const { return QuickId; }
	/** How often this race's cars were put back on the track: standing still, and off it. */
	void GetCarResets(int32& OutStuck, int32& OutOff) const { OutStuck = StuckResets; OutOff = OffResets; }
	int32 GetLaps() const { return RaceLaps; }
	const FString& GetTrackName() const { return TrackName; }
	const FString& GetTrackId() const { return TrackId; }
	bool IsOval() const { return TrackKind == EOsdsTrackKind::Oval; }
	/** Where the player started (1 the pole), 0 with no race. */
	int32 GetPlayerGridPlace() const;
	/** osds.Race.ResultsStay: the results stay until the player chooses (else 30 s, as before 4.3). Never for the bot's drives. */
	bool DoResultsStay() const;
	/** The start of this race (standing or rolling, the pace speed, the restart zone). */
	const FOsdsStartPlan& GetStartPlan() const { return StartPlan; }
	/** A rolling start's phase (read while GetPhase() is Pacing). */
	EOsdsRollPhase GetRollPhase() const { return Roll.GetPhase(); }
	/** Race control: the series' rules, the flags, stages, overtime, the cautions and the penalties. */
	const FOsdsRaceControl& GetControl() const { return Control; }
	/** The flag the player sees now (race control's; the white and checkered flags are the HUD's own). */
	EOsdsFlag GetPlayerFlag() const;
	/** One steady line for the race card while the player may not pass: which car to follow, or what a reset waits for. Else empty. */
	FString GetSteadyLine() const;
	/** Race control's messages, the newest last, with the race time each came (the board on the HUD). */
	const TArray<TPair<double, FString>>& GetBoard() const { return Board; }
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
	/** The player's time penalties (s): race control's (a jump start, passing under yellow, a black flag served as time) and track limits. */
	double GetPenaltyS() const;
	/** The part of GetPenaltyS that track limits gave (s): none for the first three offences. */
	double GetTrackLimitPenaltyS() const;
	/** The Recover button in a race: the player's car goes back where it is along the track, at the inside edge, stopped and
	 *  facing the race's way, once there is a gap (FOsdsSafeReset: at most 8 s; the player is told). It tells the player's
	 *  controller when the car is down (OnCarPlaced). False when there is no race or the ground there is not loaded.
	 *  The wait is off once the car drives on by itself, or with bButton (the driver's own button) when asked again. */
	bool AskPlayerReset(bool bButton = false);
	/** As AskPlayerReset; with osds.Race.SafeReset 0, at once and on the racing line, as before 4.3. */
	bool PutPlayerBackOnTrack();
	/** The player's reset waits for a gap. */
	bool IsResetWaiting() const { return PlayerReset.IsWaiting(); }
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
	/** The race cars against the player the menu offers (1..11, saved); -OsdsRaceCars wins for a run. */
	static int32 GetChosenCars();
	/** The field's numbers, colours and their words: rival k has entry k of each, and livery k of its car (FOsdsCarLivery) shows them. */
	static TConstArrayView<int32> FieldNumbers();
	static TConstArrayView<FLinearColor> FieldPaints();
	static TConstArrayView<const TCHAR*> FieldColours();
	static void SetChosenCars(int32 InCars);
	/** The race's length: a share of the real race at the track (5, 10, 25, 50, 100 %; saved) or 0 for the laps set below. */
	static int32 GetChosenLength();
	static void SetChosenLength(int32 InPercent);
	/** The laps of a race of one's own length (1..1000, saved). */
	static int32 GetChosenLaps();
	static void SetChosenLaps(int32 InLaps);
	/** What the chosen length comes to at a track for a car (laps or time, and the real race it is a share of). */
	static FOsdsRaceLength LengthAt(const FOsdsTrack& Track, const FString& CarId);
	/**
	 * The length a race has when it starts now: the one rule for the menus and for StartRace. The laps the player chose for
	 * this race (OsdsRaceLaps: a quick race's or a season race's by InQuickId, else the track's), else the race's own; at most
	 * the full distance. osds.Race.Laps and osds.Race.Length set from the console or the command line win.
	 * StockCar: for its planned lap where the real race runs to a time (may be null: that race stays one to a time).
	 */
	static FOsdsRaceLength LengthFor(const FOsdsTrack& Track, const FString& CarId, const FString& InQuickId, const FOsdsCarDefinition* StockCar);
	/** The player chose these laps for this race: remembered for it alone. The other tracks, and the menus of 4.3 (osds.Race.LapsFirst 0), keep their length. */
	static void SetLapsFor(const FString& AtTrackId, const FString& InQuickId, int32 InLaps);
	/** This race's result goes into the season the player is in (it was the season's next race when it started). */
	bool DoesCountForSeason() const { return SeasonRace != INDEX_NONE; }

private:
	/** The tests put cars on a small made-up lap and step the reset (OsdsRaceResetTests.cpp). */
	friend struct FOsdsRaceResetTestAccess;
	/** And in a queue after a red flag (OsdsRaceCareTests.cpp). */
	friend struct FOsdsRaceCareTestAccess;

	struct FRacer
	{
		TWeakObjectPtr<AOsdsVehicle> Car;
		FOsdsRaceDriver Driver;
		FString Name;
		FLinearColor Paint = FLinearColor::White;
		/** What the player calls the colour it wears ("blue"). */
		FString Colour;
		bool bPlayer = false;
		/** Time added by race control's penalties (s). */
		double PenaltyS = 0.0;
		/** Laps it had at the last green: a restart on a road course lets it pass once it is past the line. */
		int32 GreenLaps = -1;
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
		/** How far its nose is off the track's way (cosine, 1 along it) and its speed over the ground, sliding too (m/s). */
		double Facing = 1.0, TravelMps = 0.0;
		/** It holds a place across the track, not beside the line (metres left of the centre): a formation, round a wreck, back from the grass. */
		bool bHoldCentre = false;
		double HoldCentreM = 0.0;
		/** Seconds with another car on top of it or under it. */
		double TangledS = 0.0;
		/** Seconds far under the speed its place asks (< 0: just let go by an order; FOsdsRaceCare::StepSlow). */
		double SlowS = 0.0;
		/** It goes round a wreck or has stopped behind one, or is lost itself (told once in the log). */
		bool bToldDodge = false, bToldSpin = false;
		/** Running on along its plan, unseen (no ground loaded where it is). */
		bool bVirtual = false;
		double LastZCm = 0.0;
		double StuckS = 0.0, OffS = 0.0;
		/** Past the track's edge for this long (s): what race control goes by. OffS counts a car on its side too, for the reset. */
		double PastEdgeS = 0.0;
		/** How long it has waited for a gap to be put back in (s), and the time since it was (s), < 0 once it is up to speed. */
		double ResetWaitS = 0.0, RejoinS = -1.0;
		double LaneM = 0.0;
		/** The car it is running up to (its StartIndex): once that is behind, a pass (the log's count). */
		int32 Chased = INDEX_NONE;
		/** The wake it drives in and the push from the car behind (0..1), and its air from them (OsdsSlipstream.h). */
		double WakeNow = 0.0, PushNow = 0.0, SideNow = 0.0;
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
		/** After its flag (osds.Race.CoolDown): seconds since (< 0 not yet), metres since, its speed at the flag, the speed it
		 *  slows to, and how long it has waited to be out of sight. */
		double CoolS = -1.0, CoolM = 0.0, CoolFromMps = 0.0, CoolMps = 0.0, HomeWaitS = 0.0;
		/** It has left the track: no car any more, only its place in the results. */
		bool bHome = false;
		/** Its tank is being filled (osds.Race.Fuel). */
		bool bFilling = false;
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
	/** Makes the pace car at a local point, rolling, its amber light on. */
	bool MakePaceCar(const FVector2d& LocalM, const FVector2d& Dir, double NearZCm, double SpeedMps);
	/** Sets each car's speed cap and lane to hold its place in a formation behind the pace car: Order[0] leads,
	 *  the rest ride FormationSlot's distance behind it. The leader keeps PaceAheadM behind the pace car while
	 *  its lights are on, then holds LeaderCapMps. MaxShare: how much faster than pace a car may close up. */
	void HoldFormation(const TArray<FRacer*>& Order, int32 Abreast, double MaxShare, double LeaderCapMps, bool bSetLanes);
	/** As HoldFormation, from explicit slots: Order[k] rides BehindM[k] behind Order[0], in lane Lane[k] of Abreast. */
	void HoldSlots(const TArray<FRacer*>& Order, const TArray<double>& BehindM, const TArray<int32>& Lane, int32 Abreast, double MaxShare, double LeaderCapMps, bool bSetLanes);
	/** The rolling start's rule for one step, with the leader's faults told to the player when the player leads. */
	void ReadRoll(FRacer& Leader, double ToLineM, float Dt);
	/** Race control each frame: the cars' state in, its calls out (the pace car, the line up, the restart, penalties, messages). */
	void TickControl(float Dt);
	/** The cars as race control sees them, indexed by StartIndex. */
	TArray<FOsdsRcCar> ControlCars() const;
	/** The racer with this StartIndex, or null. */
	FRacer* RacerById(int32 Id);
	/** Brings the pace car out just ahead of the leader where there is room. */
	void BringOutPaceCar(const FRacer& Leader);
	/** Sets each car's cap and lane for race control's line (the slots behind the first car). */
	void HoldLineup(double MaxShare, double LeaderCapMps, bool bSetLanes);
	/** What a drive-through costs at this track with no pit lane (s, estimate). */
	double PitLossS() const;
	/** The race's cars in order on the track from the leader (the most laps and metres) back. */
	TArray<FRacer*> TrackOrder();
	void TickRacing(float Dt);
	/** After the flag: each finished car's speed, and the cars that are done with their lap leave (FOsdsCoolDown). */
	void TickCoolDown(float Dt);
	void SendHome(FRacer& R);
	/** Fills up the cars that are nearly dry (FOsdsRaceFuel). */
	void TickFuel(float Dt);
	/** The car that leads the rows of a rolling start, or null. */
	FRacer* RollLeader();
	/** Watches the pace lap for a crash (FOsdsStartWatch), and the yellow and one more lap when there is one. */
	void StepStartWatch(float Dt);
	void WaveOffStart();
	void DriveRacer(FRacer& R, float Dt);
	/** Is this car one the others must go round (FOsdsRaceCare::IsTrouble), at its own place on the track. */
	bool IsInTrouble(const FRacer& R) const;
	/** The speed its place asks of a car (m/s): its plan, or its speed limit where that is less. */
	double RefMps(const FRacer& R) const;
	/** The field is in line behind the pace car: a rolling start, a caution, a red flag and its restart. */
	bool IsInLine() const;
	/** How long each car has been slow without an excuse, each frame before they drive. */
	void UpdateSlowCars(float Dt);
	void UpdateRacerPlace(FRacer& R);
	/** The player's track limits this frame (after UpdateRacerPlace). */
	void UpdateTrackLimits(FRacer& R, float Dt);
	/** Shown at once: the answer to the driver's own button. */
	void Tell(const FRacer& R, const FString& Text, float Seconds) const;
	/** A race message: it waits its turn (ExpireS: FOsdsRaceMessages::Add). */
	void Tell(const FRacer& R, EOsdsRaceMessage Kind, const FString& Text, float Seconds, float ExpireS = 0.f) const;
	void ClearMessages() const;
	/** "the blue 12", or "the pace car": what the player follows in the line. */
	FString FollowName() const;
	/** A race car stuck or off the track: its timers this frame, its wait for a gap, and the car put back on the track.
	 *  LineOff: the line's distance left of the track's centre here (m); bHeld: a car close ahead holds it up. */
	void StepRaceCarReset(FRacer& R, double LineOff, bool bHeld, float Dt);
	/** The other cars and the pace car, for a reset of R's car. */
	TArray<FOsdsResetCar> ResetCars(const FRacer& R) const;
	/** The track's inside edge, a car's half width in: metres left of its centre (the infield's side: left on a lap run anticlockwise). */
	double InsideEdgeM() const;
	/** Puts the player's car down at S, stopped, and tells its controller. */
	bool PlacePlayer(FRacer& Me, double S, double LateralM, bool bFromLine);
	/** The player's reset waiting for its gap. */
	void TickPlayerReset(float Dt);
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
	/** The race asked for from a menu, its level, and how long the player's car has stood ready (s). */
	FString AskedTrackId;
	int32 AskedLevel = 3;
	FString AskedQuickId;
	/** The quick race's car has been given (once: a car that cannot load does not loop). */
	bool bQuickCarGiven = false;
	FString QuickId;
	/** Which race of its season this one is, or INDEX_NONE when it counts for none. */
	int32 SeasonRace = INDEX_NONE;
	/** Puts the order so far into the season book, once the player has the flag; again when a car that finishes later changes it. */
	void NoteSeasonResult();
	/** The race cars against the player in this race. */
	int32 FieldCars = 5;
	int32 StuckResets = 0, OffResets = 0;
	/** Puts the player in the quick race's car; false while it still loads. */
	bool GiveQuickCar();
	double AskedReadyS = 0.0;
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
	/** All that this race leaves to chance (osds.Race.Seed; the RACE seed= line). */
	FOsdsRaceDice RaceDice;
	/** Race control, the restart's plan, the player's time stopped. */
	FOsdsRaceControl Control;
	FOsdsRaceLength Length;
	FOsdsStartPlan RestartPlan;
	double PlayerStoppedS = 0.0;
	/** Passes on the track by the race cars since the start (RACE PASS lines). */
	int32 AiPasses = 0;
	FOsdsSafeReset PlayerReset;
	/** The restart under way (the one-to-go lap's roll has been set up). */
	bool bRestartSet = false;
	/** The red flag's line has stopped at the line. */
	bool bRedStopped = false;
	/** The rolling start's rule has been used (a rolling start or a restart): its passing rule applies. */
	bool bRollUsed = false;
	/** The pace lap: how long it has lasted (s), the watch for a crash, the rows formed again after one (StartIndex, the first
	 *  first; empty: the grid's own), and the yellow shown until the pace car's lights go off. */
	double PacingS = 0.0;
	FOsdsStartWatch StartWatch;
	TArray<int32> RollOrder;
	bool bStartYellow = false;
	/** The line of this restart has gone two by two. */
	bool bLineFormed = false;
	/** Seconds since the chequered flag came out, and since the tanks were looked at. */
	double FlagForS = 0.0, FuelS = 0.0;
	bool bJumpStart = false;
	TArray<TPair<double, FString>> Board;
	/** The pace car's lights went off for this start or restart (told once). */
	bool bLightsOff = false;
	EOsdsTrackKind TrackKind = EOsdsTrackKind::Road;
	double TrackLengthMi = 0.0;
	TWeakObjectPtr<UPointLightComponent> PaceLight;
	TArray<FOsdsRaceStanding> Standings;
	int32 PlayerPosition = 0;
	double PlayerTow = 0.0;
	double GapAheadS = -1.0, GapBehindS = -1.0;
	double Clock = 0.0, WaitS = 0.0, CountdownS = 0.0, LightsOutAtS = 5.0, RaceClock = 0.0, FinishedAtS = 0.0;
	/** Race time the leader began the last lap (the white flag), < 0 not yet; the chequered flag is out. */
	double WhiteFlagAtS = -1.0;
	bool bFlagOut = false;
	FVector PlayerGridCm = FVector::ZeroVector;
	/** The grid is made over several frames (one car a frame): how many slots are done, and the player's ground height there. */
	int32 GridMade = -1;
	double GridPlayerZ = 0.0;
	FDelegateHandle RebaseHandle;
	TWeakObjectPtr<AOsdsWorldStreamer> BoundStreamer;
	/** An oval's floodlights, for this race (osds.Race.TrackLights). The world owns them. */
	TWeakObjectPtr<AOsdsTrackLights> TrackLights;
	void MakeTrackLights();
	void UpdateTrackLights();
};
