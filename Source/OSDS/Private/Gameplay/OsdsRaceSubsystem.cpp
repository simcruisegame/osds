// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsRaceSubsystem.h"

#include <limits>

#include "Algo/BinarySearch.h"
#include "Async/Async.h"
#include "CollisionQueryParams.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsEnvironmentSubsystem.h"
#include "Environment/OsdsWeather.h"
#include "GameFramework/PlayerController.h"
#include "Gameplay/OsdsGameMode.h"
#include "Gameplay/OsdsPlayerController.h"
#include "Gameplay/OsdsMedals.h"
#include "Gameplay/OsdsPreferences.h"
#include "Gameplay/OsdsQuickRace.h"
#include "Gameplay/OsdsRaceCare.h"
#include "Gameplay/OsdsRaceLaps.h"
#include "Gameplay/OsdsRaceSeason.h"
#include "Gameplay/OsdsRaceSeries.h"
#include "Gameplay/OsdsTrackLights.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Presentation/OsdsCarAssets.h"
#include "Presentation/OsdsCarPresentationComponent.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleDynamics.h"
#include "Components/PointLightComponent.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"
#include "Vehicle/OsdsVehicleSim.h"
#include "World/OsdsHitch.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTracks.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldTile.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsRace, Log, All);

namespace
{
	TAutoConsoleVariable<int32> CVarRaceWet(TEXT("osds.Race.WetDrivers"), 1, TEXT("1: race drivers plan their speed for the water on the track, anew when it gets wetter or drier. 0: they drive a dry plan on a wet track."));

	/** The car as its driver finds it on the grid: with the grip its tyres have on a wet track (FOsdsLineCar::WetHold). */
	FOsdsLineCar CarOnTheRoad(const FOsdsLineCar& Dry, const UWorld* World)
	{
		const UOsdsEnvironmentSubsystem* Environments = CVarRaceWet.GetValueOnGameThread() != 0 ? UOsdsEnvironmentSubsystem::Get(World) : nullptr;
		const AOsdsEnvironment* Environment = Environments ? Environments->GetEnvironment() : nullptr;
		return Environment ? Dry.InRain(FOsdsWeather::WetGripShare(Environment->GetRoadWetness()), Environment->GetRoadWetness()) : Dry;
	}

	TAutoConsoleVariable<int32> CVarRaceCars(TEXT("osds.Race.Cars"), 5, TEXT("Race cars against the player (0-11; 0 a lap alone)."));
	TAutoConsoleVariable<float> CVarRaceLog(TEXT("osds.Race.Log"), 0.f, TEXT("> 0: log each race car's driving every this many seconds (RACELOG lines: place, speed, plan, pedals, rack, yaw rate, slip)."));
	TAutoConsoleVariable<int32> CVarRaceBot(TEXT("osds.Race.Bot"), 0, TEXT("1: an Ace driver drives the player's car in a race (test drives at race pace)."));
	TAutoConsoleVariable<int32> CVarRaceStart(TEXT("osds.Race.Start"), 0, TEXT("The start of a race: 0 as the series does at this kind of track (ovals roll, road courses stand), 1 standing, 2 rolling. An oval always rolls."));
	TAutoConsoleVariable<int32> CVarRaceSeed(TEXT("osds.Race.Seed"), 0, TEXT("The seed of a race's dice (lights out, where the leader goes at the start and at restarts). 0: a new one each race. Another number: every race from then on has that same start. The log has each race's own (RACE seed=). Read when a race is chosen. Command line -OsdsRaceSeed=N."));
	TAutoConsoleVariable<float> CVarRaceCautionAt(TEXT("osds.Race.CautionAt"), 0.f, TEXT("Test drives: a caution at this race time (s) as if a car had stopped; 0 none. Command line -OsdsRaceCautionAt=S."));
	TAutoConsoleVariable<int32> CVarRaceLaps(TEXT("osds.Race.Laps"), 20, TEXT("Laps of a race of one's own length (1-1000; used when osds.Race.Length is 0)."));
	TAutoConsoleVariable<int32> CVarRaceLength(TEXT("osds.Race.Length"), 10, TEXT("A race's length: the share (%) of the full race at the track for the car's race style (5, 10, 25, 50, 100), or 0 for osds.Race.Laps. Command line -OsdsRaceLength=P."));
	/** What the game itself last gave those two: another value came from the console or the command line, and wins over the remembered laps. */
	int32 OurRaceLaps = 20, OurRaceLength = 10;
	bool AreLapsForced()
	{
		return CVarRaceLaps.GetValueOnGameThread() != OurRaceLaps || CVarRaceLength.GetValueOnGameThread() != OurRaceLength;
	}
	/** The race robot measures a race as it ships, whatever this PC's player chose. */
	bool IsRaceRobotRun()
	{
		int32 Races = 0;
		return FParse::Value(FCommandLine::Get(), TEXT("OsdsRaceRepeat="), Races) && Races > 0;
	}

	TAutoConsoleVariable<float> CVarRaceScAt(TEXT("osds.Race.SafetyCarAt"), 0.f, TEXT("Test drives: the safety car at this race time (s); 0 none. -OsdsRaceScAt=S."));
	TAutoConsoleVariable<float> CVarRaceVscAt(TEXT("osds.Race.VscAt"), 0.f, TEXT("Test drives: the virtual safety car at this race time (s); 0 none. -OsdsRaceVscAt=S."));
	TAutoConsoleVariable<float> CVarRaceRedAt(TEXT("osds.Race.RedAt"), 0.f, TEXT("Test drives: the red flag at this race time (s); 0 none. -OsdsRaceRedAt=S."));
	TAutoConsoleVariable<float> CVarRaceMechanicalAt(TEXT("osds.Race.MechanicalAt"), 0.f, TEXT("Test drives: the player's car shown the black flag with an orange disc at this race time (s); 0 none."));

	TAutoConsoleVariable<int32> CVarRaceSafeReset(TEXT("osds.Race.SafeReset"), 1, TEXT("1: a car put back on the track in a race waits for a gap (up to 8 s) and goes to the inside edge. 0: at once, on the racing line."));

	TAutoConsoleVariable<int32> CVarRaceResultsStay(TEXT("osds.Race.ResultsStay"), 1, TEXT("1: a race's results stay until the player chooses (race again, change race, free drive). 0: they go after 30 s and the race stays on."));
	TAutoConsoleVariable<int32> CVarRacePassAnySpeed(TEXT("osds.Race.PassAnySpeed"), 1, TEXT("1: race cars follow close enough to pass at any speed, look for room along the track and leave a car alongside its room. 0: the rule before 4.3 (passes only flat out)."));

	// How race cars keep out of trouble (FOsdsRaceCare, 4.4). Each for itself, to compare.
	TAutoConsoleVariable<int32> CVarRacePaceLane(TEXT("osds.Race.PaceLane"), 1, TEXT("1: behind the pace car each race car plans its speed for the bends of its own lane, gently, and brakes with the car ahead. 0: as 4.3 (the racing line's speed in every lane; the car ahead is seen from 3 m)."));
	TAutoConsoleVariable<int32> CVarRaceSeeTrouble(TEXT("osds.Race.SeeTrouble"), 1, TEXT("1: race cars see a spun or stopped car from as far as they need to stop and go round it, and follow a braking car by the braking the road leaves. 0: as 4.3 (sight 80 m, no way round under a yellow)."));
	TAutoConsoleVariable<int32> CVarRaceSpinCare(TEXT("osds.Race.SpinCare"), 1, TEXT("1: a race driver who has lost the car stands on the brakes, then turns round with little throttle once no car comes. 0: as 4.3 (rolls on, then full throttle)."));
	TAutoConsoleVariable<int32> CVarRaceSafeRejoin(TEXT("osds.Race.SafeRejoin"), 1, TEXT("1: a race car off the road drives gently on the grass and comes back at the edge when no car comes, and looks behind before it changes lanes. 0: as 4.3 (straight back to the line at racing speed)."));
	TAutoConsoleVariable<int32> CVarRaceSteadyHands(TEXT("osds.Race.SteadyHands"), 1, TEXT("1: a race driver's wander stays on the track and stops beside another car. 0: as 4.3."));
	TAutoConsoleVariable<int32> CVarRaceUntangle(TEXT("osds.Race.Untangle"), 1, TEXT("1: two race cars that hang on each other brake, and the upper one is put back on the track after 2 s. 0: as 4.3 (up to 15 s, or they drive on)."));
	TAutoConsoleVariable<int32> CVarRaceSmallMistakes(TEXT("osds.Race.SmallMistakes"), 1, TEXT("1: with no car near, a Rookie (and less often an Amateur) now and then runs a little wide in a bend and waits with the throttle. 0: never. Needs osds.Race.SteadyHands."));

	// Races that run from the green to the end (4.4).
	TAutoConsoleVariable<int32> CVarRaceCoolDown(TEXT("osds.Race.CoolDown"), 1, TEXT("1: after the flag the race cars slow down, drive one lap at the inside edge and are taken away out of sight. 0: as 4.3 (they race on for good)."));
	TAutoConsoleVariable<int32> CVarRaceStartWaveOff(TEXT("osds.Race.StartWaveOff"), 1, TEXT("1: a crash on the pace lap brings the yellow flag and one more pace lap (two at most), and a stuck car is put back. 0: as 4.3 (the green falls all the same)."));
	TAutoConsoleVariable<int32> CVarRaceCautionCare(TEXT("osds.Race.CautionCare"), 1, TEXT("1: before a restart the cars that drop back do so before the line goes two by two, only for the cars of their own lane, and a second caution takes the pace car that is still near. 0: as 4.3."));
	TAutoConsoleVariable<int32> CVarRaceFuel(TEXT("osds.Race.Fuel"), 1, TEXT("1: in a race a car with under a tenth of its fuel is filled up as it drives (there are no pit stops). 0: it runs dry and stops."));

	/** Off the track or on its side: what a race car's reset goes by (race control: FOsdsCaution::IsPastEdge alone). */
	bool IsOffTrack(const AOsdsVehicle& Car, double FromCentreM, double TrackWidthM)
	{
		return FOsdsCaution::IsPastEdge(FromCentreM, TrackWidthM) || Car.GetActorUpVector().Z < 0.4;
	}

	/** A start/finish line this far from the car counts as the track the car is at. */
	constexpr double TrackReachM = 2500.0;
	/** The grid: the first car this far behind the line, then one every SlotM, two abreast (estimates). */
	constexpr double GridFirstM = 10.0;
	constexpr double GridSlotM = 8.0;
	/** A car's length for the gap to the car ahead (m, estimate: a small sports car). */
	constexpr double CarLengthM = 4.2;
	/** Two cars this far apart sideways (m) or more pass side by side. */
	constexpr double SideBySideM = 2.4;
	/** How far a car moves over to pass (m beside the car ahead) and how close it may go to the edge (m). */
	constexpr double PassOffsetM = 2.8;
	constexpr double EdgeMarginM = 1.3;
	/** A rolling start: the pace car this far ahead of the front row (m, estimate: about four car lengths). */
	constexpr double PaceAheadM = 20.0;
	/** The pace car's amber light (cd, estimate: a warning beacon is some hundreds of candela) and its flash (s on, s off). */
	constexpr float PaceLightCd = 400.f;
	constexpr double PaceFlashS = 0.25;

	/**
	 * The field's numbers, paints (linear) and the colours in words. A race car's liveries (liveries.json and the pictures
	 * beside its model) are in this order, so a rival wears what the race board shows. The pairs of number and colour are our own: keep clear of the ones real teams are known by.
	 */
	const int32 Numbers[] = { 7, 12, 23, 31, 44, 58, 66, 88, 9, 17, 71, 52 };
	const FLinearColor Paints[] = {
		FLinearColor(0.571f, 0.337f, 0.138f), FLinearColor(0.004f, 0.195f, 0.040f), FLinearColor(0.905f, 0.565f, 0.004f),
		FLinearColor(0.009f, 0.009f, 0.012f), FLinearColor(0.855f, 0.855f, 0.823f), FLinearColor(0.011f, 0.175f, 0.723f),
		FLinearColor(0.216f, 0.238f, 0.266f), FLinearColor(0.863f, 0.150f, 0.006f), FLinearColor(0.117f, 0.019f, 0.305f),
		FLinearColor(0.003f, 0.283f, 0.305f), FLinearColor(0.546f, 0.007f, 0.012f), FLinearColor(0.888f, 0.184f, 0.423f),
	};
	const TCHAR* const PaintNames[] = { TEXT("tan"), TEXT("green"), TEXT("yellow"), TEXT("black"), TEXT("white"), TEXT("blue"), TEXT("grey"), TEXT("orange"), TEXT("purple"), TEXT("teal"), TEXT("red"), TEXT("pink") };
	static_assert(UE_ARRAY_COUNT(Numbers) == UE_ARRAY_COUNT(Paints) && UE_ARRAY_COUNT(Numbers) == UE_ARRAY_COUNT(PaintNames), "one of each for every rival");
}

UOsdsRaceSubsystem* UOsdsRaceSubsystem::Get(const UWorld* World)
{
	return World ? World->GetSubsystem<UOsdsRaceSubsystem>() : nullptr;
}

bool UOsdsRaceSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UOsdsRaceSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UOsdsRaceSubsystem, STATGROUP_Tickables);
}

int32 UOsdsRaceSubsystem::GetChosenLevel()
{
	return OsdsPreferences::GetInt(TEXT("race_level"), 3, 1, 5);
}

void UOsdsRaceSubsystem::SetChosenLevel(int32 InLevel)
{
	OsdsPreferences::SetInt(TEXT("race_level"), FMath::Clamp(InLevel, 1, 5));
}

int32 UOsdsRaceSubsystem::GetChosenCars()
{
	return FMath::Clamp(CVarRaceCars.GetValueOnGameThread(), 0, 11);
}

TConstArrayView<int32> UOsdsRaceSubsystem::FieldNumbers() { return Numbers; }
TConstArrayView<FLinearColor> UOsdsRaceSubsystem::FieldPaints() { return Paints; }
TConstArrayView<const TCHAR*> UOsdsRaceSubsystem::FieldColours() { return PaintNames; }

void UOsdsRaceSubsystem::SetChosenCars(int32 InCars)
{
	const int32 Cars = FMath::Clamp(InCars, 1, 11);
	CVarRaceCars->Set(Cars, ECVF_SetByConsole);
	OsdsPreferences::SetInt(TEXT("race_cars"), Cars);
}

int32 UOsdsRaceSubsystem::GetChosenLaps()
{
	return FMath::Clamp(CVarRaceLaps.GetValueOnGameThread(), 1, 1000);
}

int32 UOsdsRaceSubsystem::GetChosenLength()
{
	return FMath::Clamp(CVarRaceLength.GetValueOnGameThread(), 0, 100);
}

void UOsdsRaceSubsystem::SetChosenLength(int32 InPercent)
{
	const int32 P = FMath::Clamp(InPercent, 0, 100);
	CVarRaceLength->Set(P, ECVF_SetByConsole);
	OurRaceLength = P;
	OsdsPreferences::SetInt(TEXT("race_length"), P);
}

FOsdsRaceLength UOsdsRaceSubsystem::LengthAt(const FOsdsTrack& Track, const FString& CarId)
{
	const FOsdsSeriesRules& Rules = OsdsRaceSeries::RulesFor(OsdsRaceStart::ClassOf(CarId));
	return OsdsRaceSeries::Length(Rules, OsdsRaceSeries::EventsAt(Track.Id), OsdsRaceSeries::ReferenceOrder(), Track.Kind == EOsdsTrackKind::Oval,
		Track.LengthMi * 1.609344, GetChosenLength(), GetChosenLaps());
}

void UOsdsRaceSubsystem::SetChosenLaps(int32 InLaps)
{
	const int32 Laps = FMath::Clamp(InLaps, 1, 1000);
	CVarRaceLaps->Set(Laps, ECVF_SetByConsole);
	OurRaceLaps = Laps;
	OsdsPreferences::SetInt(TEXT("race_laps"), Laps);
}

FOsdsRaceLength UOsdsRaceSubsystem::LengthFor(const FOsdsTrack& Track, const FString& CarId, const FString& InQuickId, const FOsdsCarDefinition* StockCar)
{
	FOsdsRaceLength Out = LengthAt(Track, CarId);
	const FOsdsQuickRace* Quick = OsdsQuickRace::Find(InQuickId);
	if (!OsdsRaceLaps::IsFirst())
	{
		if (Quick) Quick->ApplyTo(Out);
		return Out;
	}
	const bool bForced = AreLapsForced();
	// A length asked for on the command line is that length: a test of a race to a time stays one.
	if (bForced && !Quick) return Out;
	// The full distance of a race to a time, in laps.
	if (Out.FullLaps <= 0 && Out.FullHours > 0.0)
	{
		const double PlannedS = OsdsMedals::LineTimeS(Track.Id, StockCar);
		if (PlannedS > 0.0) Out.FullLaps = OsdsRaceLaps::FullLaps(Out, PlannedS);
	}
	int32 Laps = 0;
	if (Quick && bForced && GetChosenLength() == 0) Laps = GetChosenLaps();
	else if (!IsRaceRobotRun()) Laps = OsdsRaceLaps::Remembered(Quick ? Quick->Id : Track.Id, 0);
	OsdsRaceLaps::Apply(Out, Laps, Quick);
	return Out;
}

void UOsdsRaceSubsystem::SetLapsFor(const FString& AtTrackId, const FString& InQuickId, int32 InLaps)
{
	// For this race only: osds.Race.Laps and osds.Race.Length count at every track, so they stay as they are.
	OsdsRaceLaps::Remember(InQuickId.IsEmpty() ? AtTrackId : InQuickId, InLaps);
	// A value from the console or the command line no longer wins: the player has chosen since.
	OurRaceLaps = CVarRaceLaps.GetValueOnGameThread();
	OurRaceLength = CVarRaceLength.GetValueOnGameThread();
}

int32 UOsdsRaceSubsystem::GetChosenStart()
{
	return FMath::Clamp(CVarRaceStart.GetValueOnGameThread(), 0, 2);
}

void UOsdsRaceSubsystem::SetChosenStart(int32 InStart)
{
	const int32 Start = FMath::Clamp(InStart, 0, 2);
	CVarRaceStart->Set(Start, ECVF_SetByConsole);
	OsdsPreferences::SetInt(TEXT("race_start"), Start);
}

void UOsdsRaceSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	// The driver's last choice in the track menu (the command line below wins for a run).
	// At a game setting's priority, under the command line's (a value set by code would refuse -OsdsRaceCars).
	CVarRaceCars->Set(OsdsPreferences::GetInt(TEXT("race_cars"), 5, 1, 11), ECVF_SetByGameSetting);
	CVarRaceLaps->Set(OsdsPreferences::GetInt(TEXT("race_laps"), 20, 1, 1000), ECVF_SetByGameSetting);
	CVarRaceLength->Set(OsdsPreferences::GetInt(TEXT("race_length"), 10, 0, 100), ECVF_SetByGameSetting);
	// Once a run: later worlds keep what the player chose since.
	static bool bLengthRead = false;
	const bool bFirstWorld = !bLengthRead;
	bLengthRead = true;
	if (bFirstWorld)
	{
		OurRaceLaps = OsdsPreferences::GetInt(TEXT("race_laps"), 20, 1, 1000);
		OurRaceLength = OsdsPreferences::GetInt(TEXT("race_length"), 10, 0, 100);
	}
	int32 LapsAs = 0;
	// -OsdsRaceLaps=N: N laps (a length of one's own); -OsdsRaceLength=P: P % of the real race.
	if (FParse::Value(FCommandLine::Get(), TEXT("OsdsRaceLaps="), LapsAs) && LapsAs > 0)
	{
		CVarRaceLaps->Set(FMath::Clamp(LapsAs, 1, 1000), ECVF_SetByCommandline);
		CVarRaceLength->Set(0, ECVF_SetByCommandline);
		if (bFirstWorld) OurRaceLaps = INDEX_NONE;  // forced, even where it asks for what was saved
	}
	int32 LengthAs = -1;
	if (FParse::Value(FCommandLine::Get(), TEXT("OsdsRaceLength="), LengthAs) && LengthAs >= 0)
	{
		CVarRaceLength->Set(FMath::Clamp(LengthAs, 0, 100), ECVF_SetByCommandline);
		if (bFirstWorld) OurRaceLength = INDEX_NONE;
	}
	float TestAt = 0.f;
	if (FParse::Value(FCommandLine::Get(), TEXT("OsdsRaceScAt="), TestAt)) CVarRaceScAt->Set(TestAt, ECVF_SetByCommandline);
	if (FParse::Value(FCommandLine::Get(), TEXT("OsdsRaceVscAt="), TestAt)) CVarRaceVscAt->Set(TestAt, ECVF_SetByCommandline);
	if (FParse::Value(FCommandLine::Get(), TEXT("OsdsRaceRedAt="), TestAt)) CVarRaceRedAt->Set(TestAt, ECVF_SetByCommandline);
	CVarRaceStart->Set(OsdsPreferences::GetInt(TEXT("race_start"), 0, 0, 2), ECVF_SetByGameSetting);
	float CautionAt = 0.f;
	if (FParse::Value(FCommandLine::Get(), TEXT("OsdsRaceCautionAt="), CautionAt)) CVarRaceCautionAt->Set(CautionAt, ECVF_SetByCommandline);
	int32 SeedAs = 0;
	if (FParse::Value(FCommandLine::Get(), TEXT("OsdsRaceSeed="), SeedAs)) CVarRaceSeed->Set(SeedAs, ECVF_SetByCommandline);
	int32 StartAs = -1;
	if (FParse::Value(FCommandLine::Get(), TEXT("OsdsRaceStart="), StartAs)) CVarRaceStart->Set(FMath::Clamp(StartAs, 0, 2), ECVF_SetByCommandline);
	// -OsdsRace=N: a race at level N as soon as the player is at a track and the ground is in (test drives).
	FParse::Value(FCommandLine::Get(), TEXT("OsdsRace="), AutoStartLevel);
	AutoStartLevel = AutoStartLevel > 0 ? FMath::Clamp(AutoStartLevel, 1, 5) : 0;
	// -OsdsRaceBot: the bot drives the player's car too.
	if (FParse::Param(FCommandLine::Get(), TEXT("OsdsRaceBot"))) CVarRaceBot->Set(1, ECVF_SetByCommandline);
	float LogEvery = 0.f;
	if (FParse::Value(FCommandLine::Get(), TEXT("OsdsRaceLog="), LogEvery)) CVarRaceLog->Set(LogEvery, ECVF_SetByCommandline);
	int32 Cars = -1;
	if (FParse::Value(FCommandLine::Get(), TEXT("OsdsRaceCars="), Cars)) CVarRaceCars->Set(FMath::Clamp(Cars, 0, 11), ECVF_SetByCommandline);
}

void UOsdsRaceSubsystem::Deinitialize()
{
	ClearCars();
	Super::Deinitialize();
}

AOsdsVehicle* UOsdsRaceSubsystem::PlayerCar() const
{
	const APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	return PC ? Cast<AOsdsVehicle>(PC->GetPawn()) : nullptr;
}

AOsdsWorldStreamer* UOsdsRaceSubsystem::Streamer() const
{
	const AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	// A test world has no game mode of ours: the streamer the race was given.
	return Mode ? Mode->GetStreamer() : BoundStreamer.Get();
}

FVector2d UOsdsRaceSubsystem::ToLocal(const FVector& WorldCm) const
{
	const AOsdsWorldStreamer* Stream = Streamer();
	if (!Stream) return FVector2d::ZeroVector;
	double Lon = 0.0, Lat = 0.0;
	Stream->GetFrame().WorldCmToLonLat(WorldCm, Lon, Lat);
	return FVector2d((Lon - OriginLon) * Kx, (Lat - OriginLat) * Ky);
}

FVector UOsdsRaceSubsystem::ToWorld(const FVector2d& LocalM, double ZCm) const
{
	const AOsdsWorldStreamer* Stream = Streamer();
	if (!Stream) return FVector::ZeroVector;
	FVector W = Stream->GetFrame().LonLatToWorldCm(OriginLon + LocalM.X / Kx, OriginLat + LocalM.Y / Ky, 0.0);
	W.Z = ZCm;
	return W;
}

int32 UOsdsRaceSubsystem::IndexAtS(double S) const
{
	const double L = Line.LengthM;
	S = FMath::Fmod(S, L);
	if (S < 0.0) S += L;
	const int32 i = Algo::UpperBound(Line.S, S) - 1;
	return FMath::Clamp(i, 0, Line.Line.Num() - 1);
}

void UOsdsRaceSubsystem::PoseAt(double S, double LateralM, bool bFromLine, FVector2d& OutPos, FVector2d& OutDir) const
{
	const int32 i = IndexAtS(S);
	const int32 j = Line.Wrap(i + 1);
	const double Si = Line.S[i];
	const double Sj = j == 0 ? Line.LengthM : Line.S[j];
	double Sw = FMath::Fmod(S, Line.LengthM);
	if (Sw < 0.0) Sw += Line.LengthM;
	const double F = FMath::Clamp((Sw - Si) / FMath::Max(Sj - Si, 1.0e-3), 0.0, 1.0);
	const TArray<FVector2d>& Base = bFromLine ? Line.Line : Line.Centre;
	const FVector2d Left = FMath::Lerp(Line.Left[i], Line.Left[j], F).GetSafeNormal();
	OutPos = FMath::Lerp(Base[i], Base[j], F) + Left * LateralM;
	OutDir = (Line.Line[j] - Line.Line[i]).GetSafeNormal();
}

bool UOsdsRaceSubsystem::GroundAt(const FVector2d& LocalM, double NearZCm, FVector& OutCm, FVector& OutNormal) const
{
	const AOsdsWorldStreamer* Stream = Streamer();
	UWorld* World = GetWorld();
	if (!Stream || !World) return false;
	FVector At = ToWorld(LocalM, NearZCm);
	if (!Stream->AreTilesReadyAround(At, 0)) return false;
	double Z = NearZCm;
	if (Stream->SurfaceHeightAt(At, Z)) At.Z = Z;
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(OsdsRaceGround), false);
	if (World->LineTraceSingleByObjectType(Hit, At + FVector(0.0, 0.0, 400.0), At - FVector(0.0, 0.0, 1200.0), FCollisionObjectQueryParams(ECC_WorldStatic), Params))
	{
		OutCm = Hit.ImpactPoint;
		OutNormal = Hit.ImpactNormal;
		return true;
	}
	return false;
}

bool UOsdsRaceSubsystem::PlaceCar(AOsdsVehicle& Car, const FVector2d& LocalM, const FVector2d& Dir, double NearZCm, double SpeedMps, double* OutZCm) const
{
	FVector Ground, Normal;
	if (!GroundAt(LocalM, NearZCm, Ground, Normal)) return false;
	const FVector Ahead = ToWorld(LocalM + Dir * 10.0, Ground.Z) - ToWorld(LocalM, Ground.Z);
	const float Yaw = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(Ahead.Y, Ahead.X)));
	const FTransform Body = Car.BodyTransformForGroundPose(Ground + FVector(0.0, 0.0, 3.0), Yaw, Normal);
	Car.GetVehicleMovement()->ResetVehicleRolling(Body, SpeedMps);
	Car.SetActorTransform(Body, false, nullptr, ETeleportType::TeleportPhysics);
	if (OutZCm) *OutZCm = Ground.Z;
	return true;
}

bool UOsdsRaceSubsystem::StartRace(int32 InLevel, FString* OutWhyNot, const FString& InQuickId)
{
	auto Fail = [OutWhyNot](const FString& Why) { if (OutWhyNot) *OutWhyNot = Why; UE_LOG(LogOsdsRace, Display, TEXT("RACE not started: %s"), *Why); return false; };
	AOsdsVehicle* Player = PlayerCar();
	AOsdsWorldStreamer* Stream = Streamer();
	if (!Player || !Stream || !Stream->GetFrame().IsValid()) return Fail(TEXT("No car on the road yet"));
	double Lon = 0.0, Lat = 0.0;
	Stream->GetFrame().WorldCmToLonLat(Player->GetActorLocation(), Lon, Lat);

	// The track: the chosen one if it is in reach, else the nearest start/finish line in reach.
	const FOsdsTrack* Best = nullptr;
	double BestScore = TNumericLimits<double>::Max();
	OsdsTracks::ForEachRaceTrack([&](const FOsdsTrack& T)
	{
		if (!T.IsRaceway() || !T.bHasBearing || T.CourseLonLat.Num() < 8) return;
		const double M = FVector2d((Lon - T.StartLon) * 111320.0 * FMath::Cos(FMath::DegreesToRadians(T.StartLat)), (Lat - T.StartLat) * 110574.0).Size();
		if (M > TrackReachM) return;
		const double Score = M - (T.Id == OsdsTracks::Chosen() ? 1.0e7 : 0.0);
		if (Score < BestScore) { Best = &T; BestScore = Score; }
	});
	if (!Best) return Fail(TEXT("There is no race track here: the race menu takes you to one"));

	AskedTrackId.Reset();
	ClearCars();
	ClearMessages();
	TrackId = Best->Id;
	TrackName = Best->Name;
	OriginLon = Best->StartLon;
	OriginLat = Best->StartLat;
	Kx = 111320.0 * FMath::Cos(FMath::DegreesToRadians(OriginLat));
	Ky = 110574.0;
	WidthM = Best->WidthM;
	TrackKind = Best->Kind;
	TrackLengthMi = Best->LengthMi;
	TArray<FVector2d> Loop;
	for (const FVector2d& LL : Best->CourseLonLat) Loop.Add(FVector2d((LL.X - OriginLon) * Kx, (LL.Y - OriginLat) * Ky));
	const double B = FMath::DegreesToRadians(Best->BearingDeg);
	LineCar = FOsdsLineCar::FromCar(Player->GetVehicleMovement()->GetCarDefinition());
	Line = FOsdsRacingLine();
	Grades.Reset();
	bLineReady = false;
	// A banked oval's road (its banking and slopes from the track data), made here on the game thread and
	// only read by the worker.
	FOsdsLineSurface Road;
	const bool bRoad = FOsdsLineSurface::ForTrack(*Best, Road);
	LineJob = Async(EAsyncExecution::ThreadPool, [Loop = MoveTemp(Loop), Width = WidthM, Dir = FVector2d(FMath::Sin(B), FMath::Cos(B)), Car = LineCar, Road, bRoad, bLanes = CVarRacePaceLane.GetValueOnGameThread() != 0]()
	{
		TSharedPtr<FOsdsRacingLine> Built = MakeShared<FOsdsRacingLine>();
		if (!Built->Build(Loop, Width, FVector2d::ZeroVector, Dir, Car, bRoad ? &Road : nullptr)) Built.Reset();
		else if (bLanes) Built->SmoothLanes();
		return Built;
	});

	Level = FMath::Clamp(InLevel, 1, 5);
	Length = LengthFor(*Best, Player->GetVehicleMovement()->GetCarDefinition().Id, InQuickId, &Player->GetRealCar());
	FieldCars = GetChosenCars();
	QuickId = InQuickId;
	StuckResets = OffResets = 0;
	if (const FOsdsQuickRace* Quick = OsdsQuickRace::Find(QuickId))
	{
		FieldCars = Quick->Cars;
	}
	// A season counts its next race only: one driven again changes nothing.
	SeasonRace = INDEX_NONE;
	if (OsdsRaceSeason::IsOn())
	{
		int32 Race = INDEX_NONE;
		const FOsdsSeasonPlan* Season = OsdsRaceSeason::PlanOf(QuickId, Race);
		if (Season && FOsdsSeasonBook::Get().Next(*Season) == Race) SeasonRace = Race;
	}
	RaceLaps = Length.IsTimed() ? 100000 : FMath::Max(Length.Laps, 1);
	bRollUsed = false;
	bJumpStart = false;
	Board.Reset();
	Phase = EOsdsRacePhase::Waiting;
	WaitS = 0.0;
	GridMade = -1;
	RaceClock = 0.0;
	WhiteFlagAtS = -1.0;
	bFlagOut = false;
	FlagForS = 0.0;
	StartWatch = FOsdsStartWatch();
	RollOrder.Reset();
	PacingS = 0.0;
	bStartYellow = false;
	bLineFormed = false;
	GreenAtS = -1.0;
	bPaceOut = false;
	StartPlan = FOsdsStartPlan();
	const FOsdsSeriesRules& Rules = OsdsRaceSeries::RulesFor(CarClass());
	FString Stages;
	for (const int32 S : Length.StageEnds) Stages += FString::Printf(TEXT(" %d"), S);
	UE_LOG(LogOsdsRace, Display, TEXT("RACE %s: %s, %s against %d cars with %s drivers: %s, %s (%s)%s%s"), *TrackId, *Rules.Name,
		Length.IsTimed() ? *FString::Printf(TEXT("%.0f min"), Length.TimeLimitS / 60.0) : *FString::Printf(TEXT("%d laps"), RaceLaps),
		FieldCars, FOsdsRaceSkill::Name(Level),
		Length.Share > 0.0 ? *FString::Printf(TEXT("%.0f %%"), 100.0 * Length.Share) : TEXT("laps of one's own"), *Length.EventName, *Length.Why,
		Stages.IsEmpty() ? TEXT("") : TEXT(", stages end on laps"), *Stages);
	const int32 AskedSeed = CVarRaceSeed.GetValueOnGameThread();
	RaceDice.Start(AskedSeed, FMath::Rand32());
	UE_LOG(LogOsdsRace, Display, TEXT("RACE seed=%d (%s)"), RaceDice.GetSeed(), AskedSeed != 0 ? TEXT("asked for") : TEXT("new"));
	return true;
}

void UOsdsRaceSubsystem::EndRace()
{
	if (Phase != EOsdsRacePhase::Off) UE_LOG(LogOsdsRace, Display, TEXT("RACE ended"));
	ClearMessages();
	ClearCars();
	Phase = EOsdsRacePhase::Off;
	Standings.Reset();
	PlayerPosition = 0;
}

void UOsdsRaceSubsystem::AskRace(const FString& AtTrackId, int32 InLevel, const FString& InQuickId)
{
	AskedTrackId = AtTrackId;
	AskedLevel = FMath::Clamp(InLevel, 1, 5);
	AskedReadyS = 0.0;
	AskedQuickId = InQuickId;
	bQuickCarGiven = false;
	// Its model loads during the trip.
	if (const FOsdsQuickRace* Quick = OsdsQuickRace::Find(InQuickId)) OsdsCarAssets::PrepareAsync(Quick->CarId);
}

bool UOsdsRaceSubsystem::GiveQuickCar()
{
	const FOsdsQuickRace* Quick = OsdsQuickRace::Find(AskedQuickId);
	const AOsdsVehicle* Player = PlayerCar();
	if (!Quick || bQuickCarGiven || !Player || Player->GetVehicleMovement()->GetCarDefinition().Id == Quick->CarId) return true;
	if (!OsdsCarAssets::IsReadyToGet(Quick->CarId)) return false;
	AOsdsGameMode* Mode = GetWorld()->GetAuthGameMode<AOsdsGameMode>();
	if (!Mode) return true;
	bQuickCarGiven = true;
	// The saved car stays the player's own: the next launch starts in it.
	Mode->RespawnCar(Cast<APlayerController>(Player->GetController()), Quick->CarId);
	UE_LOG(LogOsdsRace, Display, TEXT("RACE %s: the player drives %s"), *Quick->Id, *Quick->CarId);
	AskedReadyS = 0.0;  // the new car settles first
	return false;
}

int32 UOsdsRaceSubsystem::GetPlayerGridPlace() const
{
	const FRacer* Me = Racers.FindByPredicate([](const FRacer& R) { return R.bPlayer; });
	return Me ? Me->StartIndex + 1 : 0;
}

bool UOsdsRaceSubsystem::DoResultsStay() const
{
	return CVarRaceResultsStay.GetValueOnGameThread() != 0 && !IsDrivingPlayer();
}

EOsdsRaceCarClass UOsdsRaceSubsystem::CarClass() const
{
	const AOsdsVehicle* Player = PlayerCar();
	return Player ? OsdsRaceStart::ClassOf(Player->GetVehicleMovement()->GetCarDefinition().Id) : EOsdsRaceCarClass::Road;
}

void UOsdsRaceSubsystem::UpdateAir(float Dt)
{
	const double L = Line.LengthM;
	for (FRacer& R : Racers)
	{
		AOsdsVehicle* Car = R.Car.Get();
		if (!Car || R.bVirtual) continue;
		double Wake = 0.0, Push = 0.0, Side = 0.0;
		for (const FRacer& O : Racers)
		{
			if (&O == &R || O.bVirtual || !O.Car.IsValid() || O.SpeedMps < 15.0) continue;
			const double A = Line.Ahead(R.S, O.S);
			const double Along = A > 0.5 * L ? A - L : A;
			if (FMath::Abs(Along) > 70.0) continue;
			const double Gap = FMath::Max(FMath::Abs(Along) - CarLengthM, 0.0), Across = O.LateralM - R.LateralM;
			// Side draft: a car on each side pulls this one nowhere.
			Side += OsdsSlipstream::SideDraft(Along, Across, CarLengthM);
			// Cars side by side are in neither's wake.
			if (Along > 0.5 * CarLengthM) Wake = FMath::Max(Wake, OsdsSlipstream::Wake(Gap, Across, CarLengthM));
			else if (Along < -0.5 * CarLengthM) Push = FMath::Max(Push, OsdsSlipstream::Push(Gap, Across, CarLengthM));
		}
		// The air takes a moment to change as a car pulls out or tucks in (0.25 s, estimate).
		const double Blend = 1.0 - FMath::Exp(-Dt / 0.25);
		R.WakeNow += Blend * (Wake - R.WakeNow);
		R.PushNow += Blend * (Push - R.PushNow);
		R.SideNow += Blend * (OsdsDynamics::SideDraftNow(Side) - R.SideNow);
		R.Air = OsdsSlipstream::Share(R.WakeNow, R.PushNow);
		OsdsSlipstream::AddSideDraft(R.Air, R.SideNow);
		Car->GetVehicleMovement()->SetAeroShare(R.Air);
		if (R.bPlayer) PlayerTow = R.WakeNow;
	}
}

void UOsdsRaceSubsystem::ClearCars()
{
	for (FRacer& R : Racers)
	{
		AOsdsVehicle* Car = R.Car.Get();
		if (!Car) continue;
		if (R.bPlayer) Car->GetVehicleMovement()->SetAeroShare(FOsdsAeroShare());
		else Car->Destroy();
	}
	if (AOsdsVehicle* Player = PlayerCar()) Player->SetTrackLight(0.0, false);
	if (AOsdsTrackLights* Lit = TrackLights.Get()) Lit->Destroy();
	TrackLights.Reset();
	PlayerTow = 0.0;
	PlayerReset.Cancel();
	Racers.Reset();
	RemovePaceCar();
	if (AOsdsWorldStreamer* Stream = BoundStreamer.Get()) Stream->OnRebased.Remove(RebaseHandle);
	BoundStreamer.Reset();
	RebaseHandle.Reset();
}

void UOsdsRaceSubsystem::HandleRebased(const FVector& OffsetCm)
{
	// The player's car moves with the world (AOsdsGameMode); the race cars move here.
	for (FRacer& R : Racers)
	{
		if (R.bPlayer) continue;
		if (AOsdsVehicle* Car = R.Car.Get()) Car->AddActorWorldOffset(OffsetCm, false, nullptr, ETeleportType::TeleportPhysics);
		R.LastZCm += OffsetCm.Z;
		R.ParkTransform.AddToTranslation(OffsetCm);
	}
	if (AOsdsVehicle* Car = Pace.Car.Get())
	{
		Car->AddActorWorldOffset(OffsetCm, false, nullptr, ETeleportType::TeleportPhysics);
		Pace.LastZCm += OffsetCm.Z;
		Pace.ParkTransform.AddToTranslation(OffsetCm);
	}
	PlayerGridCm += OffsetCm;
	if (AOsdsTrackLights* Lit = TrackLights.Get()) Lit->AddActorWorldOffset(OffsetCm);
}

void UOsdsRaceSubsystem::MakeTrackLights()
{
	UWorld* World = GetWorld();
	if (!IsOval() || TrackLights.IsValid() || !World) return;
	TArray<OsdsTrackLights::FLamp> Lamps = OsdsTrackLights::Place(Line.Centre, WidthM);
	if (Lamps.IsEmpty()) return;
	FActorSpawnParameters How;
	How.ObjectFlags |= RF_Transient;
	AOsdsTrackLights* Lit = World->SpawnActor<AOsdsTrackLights>(How);
	if (!Lit) return;
	const TWeakObjectPtr<UOsdsRaceSubsystem> Me(this);
	Lit->Init(MoveTemp(Lamps), [Me](const FVector2d& AtM, FVector& OutCm)
	{
		const UOsdsRaceSubsystem* Race = Me.Get();
		const AOsdsVehicle* Player = Race ? Race->PlayerCar() : nullptr;
		FVector Normal;
		return Player && Race->GroundAt(AtM, Player->GetActorLocation().Z, OutCm, Normal);
	});
	TrackLights = Lit;
}

void UOsdsRaceSubsystem::UpdateTrackLights()
{
	const AOsdsTrackLights* Lit = TrackLights.Get();
	AOsdsVehicle* Player = PlayerCar();
	if (!Lit || !Player) return;
	const double Lux = Lit->GetLux(Player->GetActorLocation());
	// Stock cars and open-wheel cars have no lamps (a stock car's are painted on); a sports car or a road car keeps its own.
	const EOsdsRaceCarClass Class = CarClass();
	const bool bNoLamps = Lux > 0.0 && (Class == EOsdsRaceCarClass::StockCar || Class == EOsdsRaceCarClass::OvalOpenWheel || Class == EOsdsRaceCarClass::Formula);
	Player->SetTrackLight(Lux, bNoLamps);
	for (FRacer& R : Racers)
	{
		if (AOsdsVehicle* Car = R.Car.Get(); Car && !R.bPlayer) Car->SetTrackLight(Lux, bNoLamps);
	}
}

bool UOsdsRaceSubsystem::IsDrivingPlayer() const
{
	if (CVarRaceBot.GetValueOnGameThread() == 0) return false;
	if (Phase != EOsdsRacePhase::Countdown && Phase != EOsdsRacePhase::Pacing && Phase != EOsdsRacePhase::Racing && Phase != EOsdsRacePhase::Finished) return false;
	return Racers.ContainsByPredicate([](const FRacer& R) { return R.bPlayer && R.Driver.IsReady(); });
}

double UOsdsRaceSubsystem::GetPenaltyS() const
{
	const FRacer* Me = Racers.FindByPredicate([](const FRacer& R) { return R.bPlayer; });
	return Me ? Me->PenaltyS + Me->Limits.GetPenaltyS() : 0.0;
}

double UOsdsRaceSubsystem::GetTrackLimitPenaltyS() const
{
	const FRacer* Me = Racers.FindByPredicate([](const FRacer& R) { return R.bPlayer; });
	return Me ? Me->Limits.GetPenaltyS() : 0.0;
}

bool UOsdsRaceSubsystem::IsPlayerOnLastLap() const
{
	if (Phase != EOsdsRacePhase::Racing) return false;
	const FRacer* Me = Racers.FindByPredicate([](const FRacer& R) { return R.bPlayer; });
	return Me && Me->FinishS == 0.0 && OsdsRaceRules::IsOnLastLap(Me->Laps, RaceLaps, Me->LapStartS, WhiteFlagAtS, bFlagOut);
}

void UOsdsRaceSubsystem::Tell(const FRacer& R, const FString& Text, float Seconds) const
{
	const AOsdsVehicle* Car = R.Car.Get();
	if (AOsdsPlayerController* PC = Car ? Cast<AOsdsPlayerController>(Car->GetController()) : nullptr) PC->ShowMessage(Text, Seconds);
}

void UOsdsRaceSubsystem::Tell(const FRacer& R, EOsdsRaceMessage Kind, const FString& Text, float Seconds, float ExpireS) const
{
	const AOsdsVehicle* Car = R.Car.Get();
	if (AOsdsPlayerController* PC = Car ? Cast<AOsdsPlayerController>(Car->GetController()) : nullptr) PC->ShowRaceMessage(Kind, Text, Seconds, ExpireS);
}

void UOsdsRaceSubsystem::ClearMessages() const
{
	const AOsdsVehicle* Car = PlayerCar();
	if (AOsdsPlayerController* PC = Car ? Cast<AOsdsPlayerController>(Car->GetController()) : nullptr) PC->ClearRaceMessages();
}

FString UOsdsRaceSubsystem::FollowName() const
{
	const FRacer* Me = Racers.FindByPredicate([](const FRacer& R) { return R.bPlayer; });
	// A rolling start's rows are the start order; after it, race control's line.
	int32 Ahead = INDEX_NONE;
	if (Me && Phase == EOsdsRacePhase::Pacing)
	{
		// (After a crash on the pace lap the rows are the ones formed again behind the pace car.)
		const int32 Mine = RollOrder.Num() > 0 ? RollOrder.Find(Me->StartIndex) : Me->StartIndex;
		Ahead = Mine - FMath::Max(StartPlan.Abreast, 1);
		if (RollOrder.Num() > 0) Ahead = RollOrder.IsValidIndex(Ahead) ? RollOrder[Ahead] : INDEX_NONE;
	}
	else if (Me)
	{
		Ahead = Control.CarToFollow(Me->StartIndex);
	}
	const FRacer* It = Ahead >= 0 ? Racers.FindByPredicate([Ahead](const FRacer& R) { return R.StartIndex == Ahead; }) : nullptr;
	if (!It) return FString::Printf(TEXT("the %s"), Control.IsSafetyCar() ? TEXT("safety car") : *Control.GetRules().SafetyCarName);
	const FString Number = It->Name.Replace(TEXT("#"), TEXT(""));
	return It->Colour.IsEmpty() ? FString::Printf(TEXT("car %s"), *Number) : FString::Printf(TEXT("the %s %s"), *It->Colour, *Number);
}

FString UOsdsRaceSubsystem::GetSteadyLine() const
{
	if (PlayerReset.IsWaiting()) return TEXT("Waiting for a gap");
	if (Phase == EOsdsRacePhase::Pacing) return FString::Printf(TEXT("Follow %s. Do not pass."), *FollowName());
	if (Phase != EOsdsRacePhase::Racing || bFlagOut) return FString();
	const FRacer* Me = Racers.FindByPredicate([](const FRacer& R) { return R.bPlayer; });
	if (!Me || !Control.IsNeutral()) return FString();
	if (Control.GetNeutral() == EOsdsNeutral::Vsc) return TEXT("Slow pace. Do not pass.");
	if (Control.GetNeutral() == EOsdsNeutral::Red)
	{
		return Control.GetStep() == EOsdsNeutralStep::Held ? FString(TEXT("Stay stopped. Wait for the restart.")) : FString::Printf(TEXT("Follow %s. Stop at the line."), *FollowName());
	}
	if (!Control.IsLastLap()) return FString::Printf(TEXT("Follow %s. Do not pass."), *FollowName());
	// One to go: the lane too, and the leader once the pace car has gone.
	if (Control.CarToFollow(Me->StartIndex) == INDEX_NONE && (bPaceOut || !Pace.Car.IsValid())) return TEXT("Hold pace speed until the green");
	const FOsdsRcSlot* Slot = Control.GetLineup().FindByPredicate([Me](const FOsdsRcSlot& S) { return S.Car == Me->StartIndex; });
	const TCHAR* Lane = !Slot || Control.GetLineAbreast() < 2 ? TEXT("") : Slot->Lane == 0 ? TEXT(" Inside lane.") : TEXT(" Outside lane.");
	return FString::Printf(TEXT("Follow %s.%s Do not pass."), *FollowName(), Lane);
}

void UOsdsRaceSubsystem::UpdateTrackLimits(FRacer& R, float Dt)
{
	const double ProgressM = R.Laps * Line.LengthM + R.S;
	const double RoundM = ProgressM - R.LastProgressM;
	R.LastProgressM = ProgressM;
	// A car moved by the game (back on the road) jumps: not a cut.
	if (R.FinishS > 0.0 || FMath::Abs(RoundM) > 100.0) return;
	// Wholly off: no part of the car within a kerb of the map's racing surface (the curated course line is too
	// coarse to judge it: its points lie up to a kilometre apart). Unknown ground counts as on.
	const AOsdsVehicle* Car = R.Car.Get();
	const AOsdsWorldStreamer* Stream = Streamer();
	if (Car && Stream && Clock - R.SurfaceCheckedAt >= 0.1)
	{
		R.SurfaceCheckedAt = Clock;
		bool bKnown = false;
		const bool bOn = IsOnRacingSurface(*Stream, Car->GetActorLocation(), FOsdsTrackLimits::KerbM + FOsdsTrackLimits::HalfCarM, &bKnown);
		R.bWhollyOff = bKnown && !bOn;
	}
	switch (R.Limits.Update(RoundM, FMath::Abs(R.SpeedMps) * Dt, R.bWhollyOff))
	{
	case EOsdsLimitsEvent::Warning:
		Tell(R, EOsdsRaceMessage::Order, FString::Printf(TEXT("Track limits: corner cut, warning %d"), R.Limits.GetStrikes()), 3.f);
		break;
	case EOsdsLimitsEvent::LastWarning:
		Tell(R, EOsdsRaceMessage::Order, TEXT("Black and white flag: the next cut costs 5 s"), 4.f);
		break;
	case EOsdsLimitsEvent::Penalty:
		Tell(R, EOsdsRaceMessage::Order, FString::Printf(TEXT("Track limits: 5 s added (%.0f s in all)"), GetPenaltyS()), 4.f);
		break;
	default:
		return;
	}
	UE_LOG(LogOsdsRace, Display, TEXT("RACE track limits: %s offence %d at %.0f m, penalties %.0f s"), *R.Name, R.Limits.GetStrikes(), R.S, GetPenaltyS());
}

bool UOsdsRaceSubsystem::IsOnRacingSurface(const AOsdsWorldStreamer& Stream, const FVector& WorldCm, double MarginM, bool* bOutKnown)
{
	bool bKnown = false, bOn = false;
	const FIntPoint Here = Stream.GetFrame().TileAtWorldCm(WorldCm);
	for (int32 dx = -1; dx <= 1 && !bOn; ++dx)
	{
		for (int32 dy = -1; dy <= 1 && !bOn; ++dy)
		{
			const AOsdsWorldTile* Tile = Stream.GetTile(Here + FIntPoint(dx, dy));
			const FOsdsTileBuild* Build = Tile ? Tile->GetBuild() : nullptr;
			if (!Build) continue;
			bKnown = true;
			const FVector2d P = FVector2d(WorldCm.X - Tile->GetActorLocation().X, WorldCm.Y - Tile->GetActorLocation().Y) / 100.0;
			FOsdsRoadHit Hit;
			if (Build->Roads.FindCarriageway(P, Hit, INDEX_NONE, MarginM) && Build->Roads.Ribbons.IsValidIndex(Hit.Ribbon))
			{
				bOn = Build->Roads.Ribbons[Hit.Ribbon].bTrack;
			}
			// The highest surface there can be a paved pad over the track's ribbon (an infield apron, an
			// airfield's concrete at Sebring): the racing surface under it still counts.
			FOsdsRoadHit Near;
			if (!bOn && Build->Roads.FindNearest(P, 30.0, Near) && Build->Roads.Ribbons.IsValidIndex(Near.Ribbon))
			{
				bOn = Build->Roads.Ribbons[Near.Ribbon].bTrack && FMath::Abs(Near.Lateral) <= Near.HalfW + MarginM;
			}
		}
	}
	if (bOutKnown) *bOutKnown = bKnown;
	return bOn;
}

int32 UOsdsRaceSubsystem::GetLightsLit() const
{
	if (Phase != EOsdsRacePhase::Countdown) return 0;
	return FMath::Clamp(FMath::FloorToInt(CountdownS), 0, 5);
}

void UOsdsRaceSubsystem::Tick(float DeltaTime)
{
	OSDS_HITCH_SCOPE("tick: race");
	Super::Tick(DeltaTime);
	Clock += DeltaTime;
	if (AutoStartLevel > 0 && Phase == EOsdsRacePhase::Off)
	{
		// A test drive's race: once the player has stood on loaded ground for three seconds.
		const AOsdsVehicle* Player = PlayerCar();
		const AOsdsWorldStreamer* Stream = Streamer();
		const AOsdsGameMode* StartMode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
		const bool bReady = Player && Stream && !(StartMode && StartMode->IsSettling()) && Stream->AreTilesReadyAround(Player->GetActorLocation(), 1);
		AutoStartReadyS = bReady ? AutoStartReadyS + DeltaTime : 0.0;
		if (AutoStartReadyS > 3.0)
		{
			StartRace(AutoStartLevel);
			AutoStartLevel = 0;
		}
	}
	if (IsRaceAsked() && Phase == EOsdsRacePhase::Off)
	{
		const AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
		const AOsdsVehicle* Player = PlayerCar();
		const AOsdsWorldStreamer* Stream = Streamer();
		if (OsdsTracks::Chosen() != AskedTrackId)
		{
			UE_LOG(LogOsdsRace, Display, TEXT("RACE asked for at %s: off, another place was chosen"), *AskedTrackId);
			AskedTrackId.Reset();
		}
		else
		{
			const bool bReady = Mode && Mode->IsDriveReady() && Player && Stream && Stream->AreTilesReadyAround(Player->GetActorLocation(), 0);
			AskedReadyS = bReady ? AskedReadyS + DeltaTime : 0.0;
			if (AskedReadyS > 0.5 && GiveQuickCar())
			{
				AskedTrackId.Reset();
				// A track that did not load leaves the player elsewhere: the game mode has said so already.
				StartRace(AskedLevel, nullptr, AskedQuickId);
			}
		}
	}
	UpdateTrackLights();
	switch (Phase)
	{
	case EOsdsRacePhase::Waiting:
		// No grid and no lights behind the loading screen (a race started from the start screen's menus).
		if (const AOsdsGameMode* CoverMode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr; CoverMode && CoverMode->IsSettling()) break;
		WaitS += DeltaTime;
		if (!bLineReady)
		{
			if (!LineJob.IsValid() || !LineJob.IsReady()) break;
			const TSharedPtr<FOsdsRacingLine> Built = LineJob.Get();
			if (!Built.IsValid())
			{
				if (AOsdsVehicle* Player = PlayerCar())
				{
					if (AOsdsPlayerController* PC = Cast<AOsdsPlayerController>(Player->GetController())) PC->ShowMessage(TEXT("This track's course did not make a racing line"), 4.f);
				}
				UE_LOG(LogOsdsRace, Display, TEXT("RACE not started: no racing line for %s"), *TrackId);
				EndRace();
				break;
			}
			Line = MoveTemp(*Built);
			Grades.Init(std::numeric_limits<double>::quiet_NaN(), Line.Line.Num());
			bLineReady = true;
			MakeTrackLights();
			// The start, as the series does it at this kind of track. To do: the car's class from its data, when the race cars are in.
			StartPlan = OsdsRaceStart::Plan(TrackKind, CarClass(), EOsdsStartChoice(GetChosenStart()), Line.LengthM, TrackLengthMi, TrackId);
			UE_LOG(LogOsdsRace, Display, TEXT("RACE %s: line %.0f m, planned lap %.1f s, ready after %.2f s"), *TrackId, Line.LengthM, Line.LapTimeS(), WaitS);
		}
		TryPlaceGrid();
		break;
	case EOsdsRacePhase::Countdown: TickCountdown(DeltaTime); break;
	case EOsdsRacePhase::Pacing: TickPacing(DeltaTime); break;
	case EOsdsRacePhase::Racing:
	case EOsdsRacePhase::Finished: TickRacing(DeltaTime); break;
	default: break;
	}
}

AOsdsVehicle* UOsdsRaceSubsystem::MakeCar(const FVector2d& LocalM, const FVector2d& Dir, double NearZCm, double SpeedMps, double* OutZCm)
{
	AOsdsVehicle* Player = PlayerCar();
	UWorld* World = GetWorld();
	FVector G, Nrm;
	if (!Player || !World || !GroundAt(LocalM, NearZCm, G, Nrm)) return nullptr;
	const FVector Ahead = ToWorld(LocalM + Dir * 10.0, G.Z) - ToWorld(LocalM, G.Z);
	const float Yaw = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(Ahead.Y, Ahead.X)));
	AOsdsVehicle* Car = World->SpawnActorDeferred<AOsdsVehicle>(Player->GetClass(), FTransform(FRotator(0.f, Yaw, 0.f), G), nullptr, nullptr,
		ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!Car) return nullptr;
	Car->SetCarDefinition(Player->GetVehicleMovement()->GetCarDefinition());
	Car->FinishSpawning(Car->BodyTransformForGroundPose(G + FVector(0.0, 0.0, 3.0), Yaw, Nrm));
	Car->AttachCarModel();
	Car->GetVehicleMovement()->SetManualTransmission(false);
	if (SpeedMps > 0.0) Car->GetVehicleMovement()->ResetVehicleRolling(Car->GetActorTransform(), SpeedMps);
	if (OutZCm) *OutZCm = G.Z;
	return Car;
}

void UOsdsRaceSubsystem::TryPlaceGrid()
{
	AOsdsVehicle* Player = PlayerCar();
	UWorld* World = GetWorld();
	AOsdsWorldStreamer* Stream = Streamer();
	if (!Player || !World || !Stream)
	{
		EndRace();
		return;
	}
	const int32 N = FieldCars;
	const bool bRolling = StartPlan.Type == EOsdsStartType::Rolling;
	const int32 Abreast = FMath::Max(StartPlan.Abreast, 1);
	const double Side = Abreast > 2 ? FMath::Min(0.3 * WidthM, 3.6) : FMath::Min(0.25 * WidthM, 3.0);
	const double NearZ = Player->GetActorLocation().Z;
	// A rolling start: the front row this far before the line, the whole field and the pace car past the line
	// behind it (a car that began before the line would cross it twice before its first lap).
	double FieldM = 0.0;
	int32 LastLane = 0;
	OsdsRaceStart::FormationSlot(N, Abreast, FieldM, LastLane);
	RollFromM = FMath::Clamp(StartPlan.PaceDistanceM, 0.0, FMath::Max(Line.LengthM - FieldM - 30.0, 0.0));
	// Every slot's ground first: the race waits (up to half a minute) for the grid's tiles. Slot N is the
	// player's (the back of the field); slot N + 1 the pace car's.
	TArray<FVector2d> Pos, Dir;
	TArray<double> Lateral;
	const int32 Slots = N + 1 + (bRolling ? 1 : 0);
	for (int32 k = 0; k < Slots; ++k)
	{
		FVector2d P, D;
		double Lat = 0.0;
		if (!bRolling)
		{
			Lat = (k % 2 == 0 ? 1.0 : -1.0) * Side;
			PoseAt(Line.LengthM - (GridFirstM + GridSlotM * k), Lat, false, P, D);
		}
		else if (k <= N)
		{
			// The pole on the inside (the left: every oval here turns left; estimate for a road course).
			double Behind = 0.0;
			int32 Lane = 0;
			OsdsRaceStart::FormationSlot(k, Abreast, Behind, Lane);
			Lat = Abreast > 1 ? Side * (1.0 - 2.0 * Lane / double(Abreast - 1)) : 0.0;
			PoseAt(Line.LengthM - RollFromM - Behind, Lat, false, P, D);
		}
		else
		{
			PoseAt(Line.LengthM - RollFromM + PaceAheadM, 0.0, false, P, D);
		}
		FVector G, Nrm;
		if (!GroundAt(P, NearZ, G, Nrm))
		{
			if (WaitS > 30.0)
			{
				if (AOsdsPlayerController* PC = Cast<AOsdsPlayerController>(Player->GetController())) PC->ShowMessage(TEXT("The race could not start: the grid's ground did not load"), 4.f);
				UE_LOG(LogOsdsRace, Warning, TEXT("RACE %s: no ground at grid slot %d after %.0f s"), *TrackId, k + 1, WaitS);
				EndRace();
			}
			return;
		}
		Pos.Add(P);
		Dir.Add(D);
		Lateral.Add(Lat);
	}

	const FOsdsCarDefinition& Def = Player->GetVehicleMovement()->GetCarDefinition();
	const double Lock = FMath::DegreesToRadians(Def.ParkingRackAngleDeg);
	// One step a frame: making every car in one frame was a 144 ms frame for five cars. The player goes
	// to the back of the grid first (the start box can lie on a slot: a car made there would hit it).
	if (GridMade < 0)
	{
		GridPlayerZ = NearZ;
		PlaceCar(*Player, Pos[N], Dir[N], NearZ, 0.0, &GridPlayerZ);
		GridMade = 0;
		if (N > 0 || bRolling) return;
	}
	if (GridMade < N)
	{
		const int32 k = GridMade++;
		double Z = NearZ;
		AOsdsVehicle* Car = MakeCar(Pos[k], Dir[k], NearZ, 0.0, &Z);
		if (!Car) return;
		FRacer& R = Racers.AddDefaulted_GetRef();
		R.Car = Car;
		R.StartIndex = k;
		R.FormLateralM = Lateral[k];
		R.Paint = Paints[k % UE_ARRAY_COUNT(Paints)];
		R.Name = FString::Printf(TEXT("#%d"), Numbers[k % UE_ARRAY_COUNT(Numbers)]);
		if (UOsdsCarPresentationComponent* Model = Car->GetCarModel())
		{
			// Livery k carries Numbers[k]: the car wears the number the race board shows.
			if (!Model->SetLivery(k % UE_ARRAY_COUNT(Numbers))) Model->SetPaintColor(R.Paint, true);
			R.Colour = PaintNames[k % UE_ARRAY_COUNT(PaintNames)];
		}
		// Each driver a shade different within the level (a hundredth of the grip either way), so the field spreads.
		FOsdsRaceSkill Skill = FOsdsRaceSkill::ForLevel(Level);
		const double Shade = 0.012 * ((k % 3) - 1);
		Skill.GripShare = FMath::Min(Skill.GripShare + Shade, 0.995);
		Skill.BrakeShare = FMath::Min(Skill.BrakeShare + Shade, 0.995);
		R.Driver.Init(&Line, CarOnTheRoad(LineCar, GetWorld()), Skill, Def.WheelbaseM, Lock, 17u + 31u * k);
		R.Driver.SetGrades(&Grades);
		R.LastZCm = Z;
		if (GridMade < N || bRolling) return;
	}
	if (bRolling && !Pace.Car.IsValid())
	{
		MakePaceCar(Pos[N + 1], Dir[N + 1], NearZ, 0.0);
		return;
	}
	// The player at the back of the grid.
	FRacer& Me = Racers.AddDefaulted_GetRef();
	Me.Car = Player;
	Me.bPlayer = true;
	Me.Name = TEXT("You");
	Me.StartIndex = N;
	Me.FormLateralM = Lateral[N];
	const double PlayerZ = GridPlayerZ;
	if (CVarRaceBot.GetValueOnGameThread() != 0)
	{
		// The bot at the player's wheel: an Ace, in the automatic.
		Me.Driver.Init(&Line, CarOnTheRoad(LineCar, GetWorld()), FOsdsRaceSkill::ForLevel(5), Def.WheelbaseM, Lock, 5u);
		Me.Driver.SetGrades(&Grades);
		Player->GetVehicleMovement()->SetManualTransmission(false);
	}
	PlayerGridCm = ToWorld(Pos[N], PlayerZ);
	if (bRolling)
	{
		// Every car rolling at pace speed, in its row, in the same frame.
		for (FRacer& R : Racers)
		{
			if (AOsdsVehicle* Car = R.Car.Get()) PlaceCar(*Car, Pos[R.StartIndex], Dir[R.StartIndex], NearZ, StartPlan.PaceMps, &R.LastZCm);
			R.LaneM = R.FormLateralM;
			R.Driver.SetSpeedCapMps(StartPlan.PaceMps);
		}
		if (AOsdsVehicle* Car = Pace.Car.Get()) PlaceCar(*Car, Pos[N + 1], Dir[N + 1], NearZ, StartPlan.PaceMps, &Pace.LastZCm);
		Pace.Driver.SetSpeedCapMps(StartPlan.PaceMps);
		Pace.Laps = -1;
		Pace.S = Pace.LastS = 0.5 * Line.LengthM;
		UpdateRacerPlace(Pace);
	}
	for (FRacer& R : Racers)
	{
		R.Laps = -1;
		// On the grid the car is just behind the line; rolling, anywhere round the lap (no crossing is read from the first place).
		R.S = R.LastS = bRolling ? 0.5 * Line.LengthM : Line.LengthM - 1.0;
		UpdateRacerPlace(R);
		R.LastS = R.S;
		R.Trace.Reset(-Line.LengthM);
		R.Trace.Note(R.Laps * Line.LengthM + R.S, 0.0);
		R.LastProgressM = R.Laps * Line.LengthM + R.S;
		R.Limits.Reset();
	}
	BoundStreamer = Stream;
	RebaseHandle = Stream->OnRebased.AddUObject(this, &UOsdsRaceSubsystem::HandleRebased);
	// The race card counts the cars through the countdown (it read "P1/0").
	UpdateStandings();
	AOsdsPlayerController* PC = Cast<AOsdsPlayerController>(Player->GetController());
	// Race control by the series' rules (data/racing/series.json), the cars counted by their start order.
	{
		TArray<int32> StartOrder;
		for (const FRacer& R : Racers) StartOrder.Add(R.StartIndex);
		StartOrder.Sort();
		Control.Reset(OsdsRaceSeries::RulesFor(CarClass()), Length, TrackKind == EOsdsTrackKind::Oval, Line.LengthM, StartOrder, PitLossS());
	}
	RestartPlan = OsdsRaceStart::RestartPlan(StartPlan, CarClass(), Line.LengthM);
	RestartPlan.Abreast = FMath::Max(Control.GetRules().RestartAbreast, 1);
	PlayerStoppedS = 0.0;
	AiPasses = 0;
	bRestartSet = false;
	bRedStopped = false;
	const FString RaceText = FString::Printf(TEXT("%s · %s"), *TrackName, Length.IsTimed() ? *FString::Printf(TEXT("%.0f min"), Length.TimeLimitS / 60.0)
		: *FString::Printf(TEXT("%d %s"), RaceLaps, RaceLaps == 1 ? TEXT("lap") : TEXT("laps")));
	const FString FieldText = FString::Printf(TEXT("%d %s, %s drivers · %s rules"), N, N == 1 ? TEXT("car") : TEXT("cars"), FOsdsRaceSkill::Name(Level), *Control.GetRules().Short);
	if (bRolling)
	{
		Phase = EOsdsRacePhase::Pacing;
		Roll.Reset(StartPlan);
		bRollUsed = true;
		bLightsOff = false;
		LeaderGoAtM = RaceDice.ThrowLeaderGoAtM(StartPlan);
		if (PC)
		{
			// (The race card has the car to follow and the pace.)
			PC->ShowRaceMessage(EOsdsRaceMessage::Order, TEXT("Rolling start. Hold your place until the green."), 5.f);
			PC->ShowRaceMessage(EOsdsRaceMessage::News, RaceText, 5.f);
			PC->ShowRaceMessage(EOsdsRaceMessage::News, FieldText, 4.f);
		}
		UE_LOG(LogOsdsRace, Display, TEXT("RACE rolling start: %d cars %d abreast behind the pace car at %.1f m/s, %.0f m before the line; lights off at %.0f m, zone %.0f to %.0f m, the leader goes at %.2f m"),
			N + 1, Abreast, StartPlan.PaceMps, RollFromM, StartPlan.LightsOffM, StartPlan.ZoneFromM, StartPlan.ZoneToM, LeaderGoAtM);
		return;
	}
	Phase = EOsdsRacePhase::Countdown;
	CountdownS = 0.0;
	LightsOutAtS = RaceDice.ThrowLightsOutAtS();
	if (PC)
	{
		PC->ShowRaceMessage(EOsdsRaceMessage::Order, TEXT("Go when the lights go out"), 5.f);
		PC->ShowRaceMessage(EOsdsRaceMessage::News, RaceText, 5.f);
	}
	UE_LOG(LogOsdsRace, Display, TEXT("RACE grid: %d cars placed, the player in slot %d"), N, N + 1);
}

bool UOsdsRaceSubsystem::MakePaceCar(const FVector2d& LocalM, const FVector2d& Dir, double NearZCm, double SpeedMps)
{
	// The pace car: the player's kind of car in white, an amber light flashing on its roof.
	AOsdsVehicle* Player = PlayerCar();
	if (!Player) return false;
	double Z = NearZCm;
	AOsdsVehicle* Car = MakeCar(LocalM, Dir, NearZCm, SpeedMps, &Z);
	if (!Car) return false;
	const FOsdsCarDefinition& Def = Player->GetVehicleMovement()->GetCarDefinition();
	Pace = FRacer();
	Pace.Car = Car;
	Pace.bPace = true;
	Pace.Name = TEXT("Pace car");
	Pace.Paint = FLinearColor(0.8f, 0.8f, 0.8f);
	if (UOsdsCarPresentationComponent* Model = Car->GetCarModel()) Model->SetPaintColor(Pace.Paint, true);
	Pace.Driver.Init(&Line, CarOnTheRoad(LineCar, GetWorld()), FOsdsRaceSkill::ForLevel(3), Def.WheelbaseM, FMath::DegreesToRadians(Def.ParkingRackAngleDeg), 3u);
	Pace.Driver.SetGrades(&Grades);
	Pace.LastZCm = Z;
	UPointLightComponent* Light = NewObject<UPointLightComponent>(Car, TEXT("PaceLight"));
	Light->SetupAttachment(Car->GetRootComponent());
	Light->SetRelativeLocation(FVector(0.0, 0.0, 150.0));
	Light->SetIntensityUnits(ELightUnits::Candelas);
	Light->SetIntensity(PaceLightCd);
	Light->SetLightColor(FLinearColor(1.f, 0.55f, 0.05f));
	Light->SetAttenuationRadius(2500.f);
	Light->SetCastShadows(false);
	Light->RegisterComponent();
	PaceLight = Light;
	bPaceOut = false;
	return true;
}

void UOsdsRaceSubsystem::RemovePaceCar()
{
	if (AOsdsVehicle* Car = Pace.Car.Get()) Car->Destroy();
	Pace = FRacer();
	PaceLight.Reset();
}

void UOsdsRaceSubsystem::WarmTyres()
{
	// The pace or formation laps have warmed every car's tyres, the player's too. On cold ones (about 15 % less grip,
	// OsdsTyreHeat::GripScale) the field ran wide into the wall at Daytona's first turn (2026-12-15).
	for (FRacer& R : Racers)
	{
		if (AOsdsVehicle* Car = R.Car.Get()) Car->GetVehicleMovement()->StartWarm();
	}
}

void UOsdsRaceSubsystem::GoGreen()
{
	Phase = EOsdsRacePhase::Racing;
	WarmTyres();
	RaceClock = 0.0;
	GreenAtS = Clock;
	const double L = Line.LengthM;
	// Read before the laps are counted again below.
	const FRacer* Front = RollLeader();
	const double GreenToLineM = Front ? -(Front->Laps * L + Front->S) : 0.0;
	if (const FRacer* First = StartWatch.Times > 0 ? Front : nullptr)
	{
		// The pace laps count for nobody: a car that lost ground in the crash is behind the leader, not a lap down.
		const double FirstS = First->S;
		const int32 FirstLaps = First->Laps;
		for (FRacer& R : Racers) R.Laps = FOsdsStartWatch::LapsAtGreen(R.S, FirstS, FirstLaps, L);
	}
	bStartYellow = false;
	for (FRacer& R : Racers)
	{
		R.Driver.SetSpeedCapMps(1.0e9);
		R.GreenLaps = R.Laps;
		R.Trace.Reset(-L);
		R.Trace.Note(R.Laps * L + R.S, 0.0);
		if (R.bPlayer) Tell(R, EOsdsRaceMessage::Flag, StartPlan.bPassAtGreen ? TEXT("Green flag") : TEXT("Green flag. No passing before the line."), 3.f);
	}
	Pace.Driver.SetSpeedCapMps(1.0e9);
	UE_LOG(LogOsdsRace, Display, TEXT("RACE green flag, %.1f m before the line"), GreenToLineM);
}

void UOsdsRaceSubsystem::TickPacing(float Dt)
{
	const double L = Line.LengthM;
	for (FRacer& R : Racers) UpdateRacerPlace(R);
	if (Pace.Car.IsValid()) UpdateRacerPlace(Pace);
	TickPlayerReset(Dt);
	UpdateAir(Dt);
	FRacer* Leader = RollLeader();
	if (!Leader)
	{
		EndRace();
		return;
	}
	auto Progress = [L](const FRacer& R) { return R.Laps * L + R.S; };
	const double LeaderM = Progress(*Leader);
	const double ToLineM = -LeaderM;  // Laps is -1 until the line (one less for each extra pace lap)
	ReadRoll(*Leader, ToLineM, Dt);
	if (bLightsOff && !bPaceOut)
	{
		// At the start the pace car leaves as its lights go off: it draws away along the inside.
		bPaceOut = true;
		Pace.Driver.SetSpeedCapMps(1.0e9);
	}
	if (UPointLightComponent* Light = PaceLight.Get())
	{
		if (!bLightsOff) Light->SetVisibility(FMath::Fmod(Clock, 2.0 * PaceFlashS) < PaceFlashS);
	}
	// Each car holds its row behind the leader; in the zone the leader goes.
	TArray<FRacer*> Order;
	for (FRacer& R : Racers) Order.Add(&R);
	auto Row = [this](const FRacer& R) { const int32 i = RollOrder.Find(R.StartIndex); return i == INDEX_NONE ? 1000 + R.StartIndex : i; };
	Order.Sort([&Row](const FRacer& A, const FRacer& B) { return Row(A) < Row(B); });
	const bool bLeaderGoes = Roll.GetPhase() == EOsdsRollPhase::Zone && ToLineM <= LeaderGoAtM;
	// (Formed again after a crash: new rows, and more speed to close up.)
	const bool bAgain = RollOrder.Num() > 0;
	HoldFormation(Order, StartPlan.Abreast, bAgain ? 1.6 : 1.25, bLeaderGoes ? 1.0e9 : StartPlan.PaceMps, bAgain);
	UpdateSlowCars(Dt);
	for (FRacer& R : Racers)
	{
		if (!R.bPlayer || IsDrivingPlayer()) DriveRacer(R, Dt);
	}
	if (Pace.Car.IsValid()) DriveRacer(Pace, Dt);
	TickControl(Dt);
	StepStartWatch(Dt);
	Racers.RemoveAll([](const FRacer& R) { return !R.Car.IsValid(); });
	UpdateStandings();
	if (!Racers.ContainsByPredicate([](const FRacer& R) { return R.bPlayer; }))
	{
		EndRace();  // the player's car is gone
		return;
	}
	if (Roll.IsGreen()) GoGreen();
}

UOsdsRaceSubsystem::FRacer* UOsdsRaceSubsystem::RollLeader()
{
	// The first car of the rows that is still there.
	for (const int32 Id : RollOrder)
	{
		if (FRacer* R = RacerById(Id)) return R;
	}
	return RacerById(0);
}

void UOsdsRaceSubsystem::StepStartWatch(float Dt)
{
	PacingS += Dt;
	if (CVarRaceStartWaveOff.GetValueOnGameThread() == 0) return;
	// A race car that is turned round or stands in the rows. (A person who parks does not hold up the start.)
	const bool bBot = IsDrivingPlayer();
	const bool bWreck = Racers.ContainsByPredicate([this, bBot](const FRacer& R) { return (!R.bPlayer || bBot) && IsInTrouble(R); });
	if (!Roll.ArePaceLightsOn()) bStartYellow = false;
	// (Laps -2 is the rest of a lap already waved off: a call there added a second one before the first had begun.)
	const FRacer* First = RollLeader();
	const bool bMayCall = PacingS > FOsdsStartWatch::FormingS && Roll.ArePaceLightsOn() && First && First->Laps >= -1;
	if (StartWatch.Step(bWreck, bMayCall, Dt)) WaveOffStart();
}

void UOsdsRaceSubsystem::WaveOffStart()
{
	// The rows form again as the cars run behind the pace car, the crashed ones at the back.
	const FRacer* First = RollLeader();
	const double FromS = Pace.Car.IsValid() ? Pace.S : First ? First->S + 1.0 : 0.0;
	TArray<FOsdsStartWatch::FRow> Rows;
	for (const FRacer& R : Racers) Rows.Add({ R.StartIndex, Line.Ahead(R.S, FromS), IsInTrouble(R) });
	RollOrder = FOsdsStartWatch::NewOrder(Rows);
	for (FRacer& R : Racers) --R.Laps;
	Roll.Reset(StartPlan);
	bLightsOff = false;
	bStartYellow = true;
	// Race control watches for passes in the order of the rows: the new one.
	Control.Reset(OsdsRaceSeries::RulesFor(CarClass()), Length, TrackKind == EOsdsTrackKind::Oval, Line.LengthM, RollOrder, PitLossS());
	UE_LOG(LogOsdsRace, Display, TEXT("RACE start waved off (%d): a crash on the pace lap, one more lap behind the pace car"), StartWatch.Times);
	if (const FRacer* Me = Racers.FindByPredicate([](const FRacer& R) { return R.bPlayer; }))
	{
		Tell(*Me, EOsdsRaceMessage::Flag, TEXT("Crash on the pace lap. One more lap before the green."), 5.f);
	}
}

void UOsdsRaceSubsystem::ReadRoll(FRacer& Leader, double ToLineM, float Dt)
{
	const EOsdsRollFault Fault = Roll.Update(ToLineM, Leader.SpeedMps, Dt);
	if (Fault == EOsdsRollFault::WentEarly)
	{
		// Any leader, a race car's too (INDYCAR 7.7.1.3; the series' penalty for jumping a start).
		Control.PenaliseNow(Leader.StartIndex, Control.GetRules().RestartJump, TEXT("went before the restart zone"));
		UE_LOG(LogOsdsRace, Display, TEXT("RACE start fault: %s went %.0f m before the line (zone from %.0f m)"), *Leader.Name, ToLineM, StartPlan.ZoneFromM);
	}
	if (Leader.bPlayer && !IsDrivingPlayer())
	{
		if (Fault == EOsdsRollFault::TooSlow)
		{
			Tell(Leader, EOsdsRaceMessage::Order, TEXT("Hold pace speed to the restart zone"), 3.f);
		}
	}
	if (!Roll.ArePaceLightsOn() && !bLightsOff)
	{
		bLightsOff = true;
		if (UPointLightComponent* Light = PaceLight.Get()) Light->SetVisibility(false);
		for (const FRacer& R : Racers)
		{
			if (R.bPlayer) Tell(R, EOsdsRaceMessage::Order, TEXT("Pace car lights off. Get ready for the green."), 4.f, float(FOsdsRaceMessages::MomentS));
		}
		UE_LOG(LogOsdsRace, Display, TEXT("RACE pace car lights off, %.0f m before the line"), ToLineM);
	}
}

void UOsdsRaceSubsystem::HoldFormation(const TArray<FRacer*>& Order, int32 Abreast, double MaxShare, double LeaderCapMps, bool bSetLanes)
{
	TArray<double> Behind;
	TArray<int32> Lane;
	for (int32 k = 0; k < Order.Num(); ++k)
	{
		double B = 0.0;
		int32 Ln = 0;
		OsdsRaceStart::FormationSlot(k, FMath::Max(Abreast, 1), B, Ln);
		Behind.Add(B);
		Lane.Add(Ln);
	}
	HoldSlots(Order, Behind, Lane, Abreast, MaxShare, LeaderCapMps, bSetLanes);
}

void UOsdsRaceSubsystem::HoldSlots(const TArray<FRacer*>& Order, const TArray<double>& BehindM, const TArray<int32>& LaneOf, int32 Abreast, double MaxShare, double LeaderCapMps, bool bSetLanes)
{
	if (Order.Num() == 0) return;
	const double PaceMps = StartPlan.PaceMps;
	const int32 Wide = FMath::Max(Abreast, 1);
	const double Side = Wide > 2 ? FMath::Min(0.3 * WidthM, 3.6) : FMath::Min(0.25 * WidthM, 3.0);
	const FRacer& Leader = *Order[0];
	for (int32 k = 0; k < Order.Num(); ++k)
	{
		FRacer& R = *Order[k];
		const int32 Lane = LaneOf.IsValidIndex(k) ? LaneOf[k] : 0;
		if (bSetLanes) R.FormLateralM = Wide > 1 ? Side * (1.0 - 2.0 * Lane / double(Wide - 1)) : 0.0;
		double Cap;
		if (k == 0)
		{
			// The leader: its gap to the pace car while the lights are on, then the speed it is given.
			const bool bBehindPace = Pace.Car.IsValid() && !bPaceOut;
			Cap = bBehindPace ? PaceMps * FMath::Clamp(1.0 + 0.02 * (Line.Ahead(R.S, Pace.S) - PaceAheadM), 0.7, MaxShare) : LeaderCapMps;
			if (LeaderCapMps <= 0.0) Cap = 0.0;
		}
		else
		{
			// The rest: its slot's distance behind the leader, along the track (a car far back closes up).
			const double Gap = Line.Ahead(R.S, Leader.S);
			const double Slot = (BehindM.IsValidIndex(k) ? BehindM[k] : 0.0) - BehindM[0];
			Cap = PaceMps * FMath::Clamp(1.0 + 0.02 * (Gap - Slot), 0.7, MaxShare);
		}
		R.Driver.SetSpeedCapMps(Cap);
	}
}


TArray<UOsdsRaceSubsystem::FRacer*> UOsdsRaceSubsystem::TrackOrder()
{
	TArray<FRacer*> Order;
	const double L = Line.LengthM;
	FRacer* Leader = nullptr;
	for (FRacer& R : Racers)
	{
		if (!Leader || R.Laps * L + R.S > Leader->Laps * L + Leader->S) Leader = &R;
	}
	if (!Leader) return Order;
	for (FRacer& R : Racers) Order.Add(&R);
	// From the leader back round the track: a lapped car just ahead of the leader is last, and closes up to
	// the tail at speed (the wave-by of a real caution).
	Order.Sort([this, Leader](const FRacer& A, const FRacer& B)
	{
		if (&A == Leader) return &B != Leader;
		if (&B == Leader) return false;
		return Line.Ahead(A.S, Leader->S) < Line.Ahead(B.S, Leader->S);
	});
	return Order;
}

UOsdsRaceSubsystem::FRacer* UOsdsRaceSubsystem::RacerById(int32 Id)
{
	return Racers.FindByPredicate([Id](const FRacer& R) { return R.StartIndex == Id; });
}

double UOsdsRaceSubsystem::PitLossS() const
{
	// No pit lane in the track data: a pit road of a fifth of the lap, 300 to 650 m (estimate), driven at the pace car's
	// speed (pit road speed is 35 to 55 mph, Wikipedia "Pit stop") instead of at the lap's average, and 4 s to slow for it
	// and speed up again (estimate). Bristol: about 14 s, about a lap there.
	const double L = FMath::Max(Line.LengthM, 1.0);
	const double PitM = FMath::Clamp(0.2 * L, 300.0, 650.0);
	double Sum = 0.0;
	int32 N = 0;
	if (Racers.Num() > 0)
	{
		for (const double V : Racers[0].Driver.GetPlan()) { Sum += V; ++N; }
	}
	const double AvgMps = N > 0 ? FMath::Max(Sum / N, StartPlan.PaceMps + 1.0) : 50.0;
	return PitM / FMath::Max(StartPlan.PaceMps, 10.0) - PitM / AvgMps + 4.0;
}

TArray<FOsdsRcCar> UOsdsRaceSubsystem::ControlCars() const
{
	int32 MaxId = -1;
	for (const FRacer& R : Racers) MaxId = FMath::Max(MaxId, R.StartIndex);
	TArray<FOsdsRcCar> Cars;
	Cars.SetNum(MaxId + 1);
	for (FOsdsRcCar& C : Cars) C.bRetired = true; // Preserve unused slots so the remaining start indices stay stable.
	for (const FRacer& R : Racers)
	{
		FOsdsRcCar& C = Cars[R.StartIndex];
		C.Laps = R.Laps;
		C.S = R.S;
		C.SpeedMps = R.SpeedMps;
		const TArray<double>& Plan = R.Driver.GetPlan();
		const int32 At = IndexAtS(R.S);
		C.PlanMps = Plan.IsValidIndex(At) ? Plan[At] : 0.0;
		C.bPlayer = R.bPlayer;
		C.bFinished = R.FinishS > 0.0;
		C.bRetired = false;
		const bool bHuman = R.bPlayer && !IsDrivingPlayer();
		C.bStopped = (bHuman ? PlayerStoppedS : R.StuckS) > FOsdsCaution::StoppedS;
		C.bOff = R.PastEdgeS > FOsdsCaution::OffSeenS;
		C.bRejoining = R.RejoinS >= 0.0;
		// Not yet allowed to pass: before the green, and on a road course until past the line (INDYCAR 7.7.1.3, FIA B5.10.9 b).
		C.bPassLocked = Phase == EOsdsRacePhase::Pacing || (bRollUsed && !Roll.MayPass(R.Laps > R.GreenLaps));
		C.Name = R.Name;
	}
	return Cars;
}

EOsdsFlag UOsdsRaceSubsystem::GetPlayerFlag() const
{
	if (Phase != EOsdsRacePhase::Racing && Phase != EOsdsRacePhase::Pacing) return EOsdsFlag::None;
	if (Phase == EOsdsRacePhase::Pacing && bStartYellow) return EOsdsFlag::Yellow;
	const FRacer* Me = Racers.FindByPredicate([](const FRacer& R) { return R.bPlayer; });
	return Me ? Control.FlagFor(Me->StartIndex) : EOsdsFlag::None;
}

void UOsdsRaceSubsystem::BringOutPaceCar(const FRacer& Leader)
{
	const double L = Line.LengthM;
	for (const double Ahead : { 40.0, 70.0, 100.0 })
	{
		const double S = FMath::Fmod(Leader.S + Ahead, L);
		bool bRoom = true;
		for (const FRacer& R : Racers)
		{
			if (FMath::Abs(FMath::Fmod(R.S - S + 1.5 * L, L) - 0.5 * L) < 15.0) { bRoom = false; break; }
		}
		FVector2d P, D;
		PoseAt(S, 0.0, false, P, D);
		if (bRoom && MakePaceCar(P, D, Leader.LastZCm, FMath::Max(Leader.SpeedMps, StartPlan.PaceMps)))
		{
			Pace.Driver.SetSpeedCapMps(StartPlan.PaceMps);
			Pace.FormLateralM = 0.0;
			Pace.S = Pace.LastS = S;
			UpdateRacerPlace(Pace);
			UE_LOG(LogOsdsRace, Display, TEXT("RACE %s out %.0f m ahead of %s"), Control.IsSafetyCar() ? TEXT("safety car") : TEXT("pace car"), Ahead, *Leader.Name);
			return;
		}
	}
}

void UOsdsRaceSubsystem::HoldLineup(double MaxShare, double LeaderCapMps, bool bSetLanes)
{
	TArray<FRacer*> Order;
	TArray<double> Behind;
	TArray<int32> Lane;
	int32 Abreast = 1;
	for (const FOsdsRcSlot& S : Control.GetLineup())
	{
		FRacer* R = RacerById(S.Car);
		if (!R || R->FinishS > 0.0) continue;
		Order.Add(R);
		Behind.Add(S.BehindM);
		Lane.Add(S.Lane);
		Abreast = FMath::Max(Abreast, S.Lane + 1);
	}
	if (Order.Num() == 0) return;
	if (CVarRaceCautionCare.GetValueOnGameThread() != 0 && Abreast > 1)
	{
		// One to go: a car on its way back uses the outside lane, slower, and stood in the way of that lane's cars. The line
		// stays single file until nobody has to drop back, or the restart is near; then it goes two by two and stays so.
		const bool bBack = Order.ContainsByPredicate([this](const FRacer* R) { return Control.ShouldDropBackInLane(R->StartIndex); });
		bLineFormed |= !FOsdsRaceCare::StaysSingle(bBack, Line.LengthM - Order[0]->S, Line.LengthM);
		if (!bLineFormed)
		{
			Abreast = 1;
			for (int32 k = 0; k < Order.Num(); ++k)
			{
				Behind[k] = k * FOsdsRaceControl::RowGapM;
				Lane[k] = 0;
			}
		}
	}
	HoldSlots(Order, Behind, Lane, Abreast, MaxShare, LeaderCapMps, bSetLanes);
	// A car ahead of its slot drops back on the outside, slower, and the line passes it (estimate: 80 % of pace).
	const double Side = FMath::Min(0.25 * WidthM, 3.0);
	const bool bOwnLane = CVarRaceCautionCare.GetValueOnGameThread() != 0;
	for (int32 k = 1; k < Order.Num(); ++k)
	{
		FRacer& R = *Order[k];
		if (!(bOwnLane ? Control.ShouldDropBackInLane(R.StartIndex) : Control.ShouldDropBack(R.StartIndex))) continue;
		R.FormLateralM = -Side;
		R.Driver.SetSpeedCapMps(FMath::Min(R.Driver.GetSpeedCapMps(), 0.8 * StartPlan.PaceMps));
	}
}

void UOsdsRaceSubsystem::TickControl(float Dt)
{
	const double L = Line.LengthM;
	FRacer* Me = Racers.FindByPredicate([](const FRacer& R) { return R.bPlayer; });
	if (Phase == EOsdsRacePhase::Racing && Me && !IsDrivingPlayer()) PlayerStoppedS = (Me->SpeedMps < 2.0 && RaceClock > 6.0 && Me->FinishS == 0.0) ? PlayerStoppedS + Dt : 0.0;
	TArray<FOsdsRcCar> Cars = ControlCars();

	// Test drives call a neutralisation at a set race time, the last car taken as the cause.
	if (Phase == EOsdsRacePhase::Racing && !bFlagOut)
	{
		auto Now = [this, Dt](float T) { return T > 0.f && RaceClock >= T && RaceClock - Dt < T; };
		TArray<FRacer*> Order = TrackOrder();
		const int32 Last = Order.Num() > 0 ? Order.Last()->StartIndex : INDEX_NONE;
		if (Now(CVarRaceCautionAt.GetValueOnGameThread())) Control.ForceNeutral(EOsdsNeutral::Caution, false, Cars, Last);
		if (Now(CVarRaceScAt.GetValueOnGameThread())) Control.ForceNeutral(EOsdsNeutral::Caution, true, Cars, Last);
		if (Now(CVarRaceVscAt.GetValueOnGameThread())) Control.ForceNeutral(EOsdsNeutral::Vsc, false, Cars, Last);
		if (Now(CVarRaceRedAt.GetValueOnGameThread())) Control.ForceNeutral(EOsdsNeutral::Red, false, Cars, Last);
		if (Now(CVarRaceMechanicalAt.GetValueOnGameThread()) && Me) Control.SetMechanical(Me->StartIndex, true);
	}
	// A wet track: the slippery surface flag (estimate: half wet; FIA Appendix H 2.5.5 d, GCR 6.1.1 D).
	const UOsdsEnvironmentSubsystem* Environments = UOsdsEnvironmentSubsystem::Get(GetWorld());
	const AOsdsEnvironment* Environment = Environments ? Environments->GetEnvironment() : nullptr;
	Control.SetSurface(Environment && Environment->GetRoadWetness() > 0.5f);
	if (Environment && CVarRaceWet.GetValueOnGameThread() != 0)
	{
		// The rain came or went: one driver a frame makes a new plan.
		const double Water = Environment->GetRoadWetness(), Share = FOsdsWeather::WetGripShare(Environment->GetRoadWetness());
		for (FRacer& R : Racers) if ((!R.bPlayer || CVarRaceBot.GetValueOnGameThread() != 0) && R.Driver.SetWet(Share, Water)) break;
	}

	Control.Update(RaceClock, Dt, Cars);
	for (FOsdsRcEvent& E : Control.TakeEvents())
	{
		if (E.Text.Contains(TEXT("{car}"))) E.Text = E.Text.Replace(TEXT("{car}"), *FollowName());
		FRacer* R = RacerById(E.Car);
		switch (E.Kind)
		{
		case FOsdsRcEvent::EKind::Message:
			Board.Add(TPair<double, FString>(RaceClock, E.Text));
			UE_LOG(LogOsdsRace, Display, TEXT("RACE control: %s"), *E.Text);
			if (Me && (E.Car == INDEX_NONE || E.Car == Me->StartIndex)) Tell(*Me, E.Say, E.Text, E.Seconds, E.ExpireS);
			break;
		case FOsdsRcEvent::EKind::Penalty:
			if (R) R->PenaltyS += E.AddS;
			Board.Add(TPair<double, FString>(RaceClock, E.Text));
			UE_LOG(LogOsdsRace, Display, TEXT("RACE penalty: %s (+%.1f s; %s now %.1f s)"), *E.Text, E.AddS, R ? *R->Name : TEXT("?"), R ? R->PenaltyS : 0.0);
			if (R && R->bPlayer) Tell(*R, E.Say, E.Text, E.Seconds);
			break;
		case FOsdsRcEvent::EKind::LapCredit:
			if (R)
			{
				++R->Laps;
				UE_LOG(LogOsdsRace, Display, TEXT("RACE %s given a lap back (now %d laps)"), *R->Name, R->Laps);
			}
			break;
		}
	}
	while (Board.Num() > 8) Board.RemoveAt(0);
	if (RaceLaps != Control.GetRaceLaps())
	{
		RaceLaps = Control.GetRaceLaps();
		UE_LOG(LogOsdsRace, Display, TEXT("RACE now %d laps"), RaceLaps);
		// A race to a time whose time is up: the leader is already on its last lap.
		const TArray<FRacer*> Order = TrackOrder();
		if (WhiteFlagAtS < 0.0 && Order.Num() > 0 && Order[0]->Laps == RaceLaps - 1) WhiteFlagAtS = RaceClock;
	}
	if (Phase != EOsdsRacePhase::Racing) return;

	if (bFlagOut)
	{
		// The race is over (under caution or not): the cars run on at their own speed.
		for (FRacer& R : Racers) R.Driver.SetSpeedCapMps(1.0e9);
		if (Pace.Car.IsValid() && !bPaceOut)
		{
			bPaceOut = true;
			Pace.Driver.SetSpeedCapMps(1.0e9);
		}
		return;
	}
	if (!Control.IsPaceCarOut())
	{
		bRestartSet = false;
		bRedStopped = false;
		return;
	}
	const bool bCare = CVarRaceCautionCare.GetValueOnGameThread() != 0;
	// (A red flag on the restart lap left the old restart set up: the next one had no pace car and an old green.)
	if (bCare && !Control.IsLastLap()) bRestartSet = false;
	TArray<FRacer*> Order = TrackOrder();
	if (Order.Num() == 0) return;
	FRacer* Front = Control.GetLineup().Num() > 0 ? RacerById(Control.GetLineup()[0].Car) : nullptr;
	FRacer& Leader = Front && Front->FinishS == 0.0 ? *Front : *Order[0];

	if (bCare && Pace.Car.IsValid() && bPaceOut && !bRestartSet)
	{
		// A caution soon after a green: the pace car is still on its way out, and no other came. It leads again where it is
		// just ahead; else it goes and a new one comes out.
		if (!Pace.bVirtual && FOsdsRaceCare::LeadsAgain(Line.Ahead(Leader.S, Pace.S)))
		{
			bPaceOut = false;
			Pace.FormLateralM = 0.0;
			Pace.Driver.SetSpeedCapMps(StartPlan.PaceMps);
		}
		else
		{
			RemovePaceCar();
		}
	}
	if (!Pace.Car.IsValid() && !bRestartSet && !Leader.bVirtual) BringOutPaceCar(Leader);
	if (UPointLightComponent* Light = PaceLight.Get())
	{
		if (!bRestartSet) Light->SetVisibility(FMath::Fmod(Clock, 2.0 * PaceFlashS) < PaceFlashS);
	}

	if (Control.GetNeutral() == EOsdsNeutral::Red)
	{
		// The red flag: behind the pace car at caution speed, then stopped in line at the start/finish line.
		const double ToLineM = L - Leader.S;
		if (!bRedStopped && ToLineM < 60.0 && Leader.SpeedMps < 1.3 * StartPlan.PaceMps)
		{
			bRedStopped = true;
			UE_LOG(LogOsdsRace, Display, TEXT("RACE red flag: the line stops %.0f m before the line"), ToLineM);
		}
		if (bRedStopped)
		{
			HoldLineup(1.0, 0.0, true);
			for (FRacer& R : Racers) R.Driver.SetSpeedCapMps(0.0);
			Pace.Driver.SetSpeedCapMps(0.0);
		}
		else
		{
			HoldLineup(1.6, StartPlan.PaceMps, true);
		}
		return;
	}
	if (bRedStopped)
	{
		// Resumed: the pace car leads off again.
		bRedStopped = false;
		Pace.Driver.SetSpeedCapMps(StartPlan.PaceMps);
	}
	if (!Control.IsLastLap() || Control.EndsUnderCaution())
	{
		// Single file behind the pace car, closing up; or the race ending behind it.
		HoldLineup(1.6, StartPlan.PaceMps, true);
		return;
	}
	if (!bRestartSet)
	{
		// One to go: the lights off as the leader takes the signal, the line as race control set it, the restart at the line.
		bRestartSet = true;
		bLineFormed = false;
		int32 Abreast = 1;
		for (const FOsdsRcSlot& S : Control.GetLineup()) Abreast = FMath::Max(Abreast, S.Lane + 1);
		RestartPlan.Abreast = Abreast;
		Roll.Reset(RestartPlan);
		bRollUsed = true;
		bLightsOff = false;
		bPaceOut = false;
		LeaderGoAtM = RaceDice.ThrowLeaderGoAtM(RestartPlan);
		HoldLineup(1.6, StartPlan.PaceMps, true);
		UE_LOG(LogOsdsRace, Display, TEXT("RACE one to go, %d abreast, %s first, it goes at %.2f m"), Abreast, *Leader.Name, LeaderGoAtM);
		return;
	}
	const double ToLineM = L - Leader.S;
	ReadRoll(Leader, ToLineM, Dt);
	// The pace car holds pace until near the end of the lap, then turns off along the inside (estimate: where a pit road would take it).
	if (Pace.Car.IsValid() && !bPaceOut && ToLineM <= RestartPlan.ZoneFromM + 150.0)
	{
		bPaceOut = true;
		Pace.Driver.SetSpeedCapMps(1.0e9);
	}
	const bool bLeaderGoes = Roll.GetPhase() == EOsdsRollPhase::Zone && ToLineM <= LeaderGoAtM;
	// (The lanes each frame: a car that had dropped back kept the outside one for good.)
	HoldLineup(1.6, bLeaderGoes ? 1.0e9 : StartPlan.PaceMps, bCare);
	if (Roll.IsGreen())
	{
		Control.Green(RaceClock);
		GreenAtS = Clock;
		for (FRacer& R : Racers)
		{
			R.Driver.SetSpeedCapMps(1.0e9);
			R.GreenLaps = R.Laps;
		}
		Pace.Driver.SetSpeedCapMps(1.0e9);
		bPaceOut = true;
		bRestartSet = false;
		UE_LOG(LogOsdsRace, Display, TEXT("RACE restart: green flag, %.0f m before the line"), ToLineM);
	}
}


void UOsdsRaceSubsystem::TickCountdown(float Dt)
{
	CountdownS += Dt;
	// The race cars wait on the brakes; a player who rolls before the lights go out takes 5 s.
	for (FRacer& R : Racers)
	{
		AOsdsVehicle* Car = R.Car.Get();
		if (!Car) continue;
		if (R.bPlayer && !IsDrivingPlayer())
		{
			if (!bJumpStart && FVector::Dist2D(Car->GetActorLocation(), PlayerGridCm) > 150.0)
			{
				bJumpStart = true;
				// FIA B5.11: a false start, the lightest of its penalties.
				Control.PenaliseNow(R.StartIndex, EOsdsPenalty::Time5, TEXT("jumped the start"));
				TickControl(0.f);
				UE_LOG(LogOsdsRace, Display, TEXT("RACE jump start by the player"));
			}
			continue;
		}
		FOsdsVehicleControls C;
		C.bFullBrake = true;
		C.bDirectRack = true;
		Car->GetVehicleMovement()->SetDriverControls(C);
	}
	if (CountdownS >= LightsOutAtS)
	{
		Phase = EOsdsRacePhase::Racing;
		WarmTyres();
		RaceClock = 0.0;
		UE_LOG(LogOsdsRace, Display, TEXT("RACE lights out after %.2f s"), LightsOutAtS);
	}
}

void UOsdsRaceSubsystem::UpdateRacerPlace(FRacer& R)
{
	if (!R.bVirtual)
	{
		const AOsdsVehicle* Car = R.Car.Get();
		if (!Car) return;
		const FVector2d P = ToLocal(Car->GetActorLocation());
		int32 At = Line.Nearest(P, R.Hint);
		if (FVector2d::Distance(P, Line.Line[At]) > 40.0) At = Line.Nearest(P);
		R.Hint = At;
		R.S = Line.ProjectS(P, At);
		R.LateralM = (P - Line.Line[At]) | Line.Left[At];
		R.SpeedMps = Car->GetVehicleMovement()->GetForwardSpeedMps();
		R.TravelMps = Car->GetVelocity().Size2D() / 100.0;
		R.Facing = (ToLocal(Car->GetActorLocation() + Car->GetActorForwardVector() * 100.0) - P).GetSafeNormal() | FVector2d(Line.Left[At].Y, -Line.Left[At].X);
		// The slope of the track here, from the way the car travels (not its pitch, which dives under the
		// brakes), for every driver's braking: learnt where a car has been.
		const FVector Vel = Car->GetVelocity();
		const FVector2d LineDir(Line.Left[At].Y, -Line.Left[At].X);
		if (Vel.Size() > 300.0 && Grades.IsValidIndex(At)
			&& ((ToLocal(Car->GetActorLocation() + Vel.GetSafeNormal2D() * 100.0) - P).GetSafeNormal() | LineDir) > 0.95)
		{
			const double Gr = FMath::Asin(FMath::Clamp(Vel.Z / Vel.Size(), -1.0, 1.0));
			for (int32 d = -2; d <= 2; ++d)
			{
				double& Slot = Grades[Line.Wrap(At + d)];
				if (FMath::IsNaN(Slot)) Slot = Gr;
				else if (d == 0) Slot = FMath::Lerp(Slot, Gr, 0.3);
			}
		}
	}
	// Laps: across the line forward one more, backward one less.
	const double L = Line.LengthM;
	// Laps count for the race once it is on, and never for the pace car.
	const bool bRaceOn = Phase != EOsdsRacePhase::Countdown && Phase != EOsdsRacePhase::Pacing && !R.bPace;
	if (R.FinishS > 0.0)
	{
		// Finished: its result is frozen at the flag (the laps it drives on do not count; they changed the order).
		R.LastS = R.S;
		return;
	}
	if (R.LastS > 0.75 * L && R.S < 0.25 * L)
	{
		++R.Laps;
		// A rolling start: the first lap is timed from the line, not from the green before it.
		if (R.Laps == 0 && bRaceOn && StartPlan.Type == EOsdsStartType::Rolling) R.LapStartS = RaceClock;
		if (R.Laps >= 1 && R.FinishS == 0.0 && bRaceOn)
		{
			const double LapS = RaceClock - R.LapStartS;
			R.BestLapS = R.BestLapS > 0.0 ? FMath::Min(R.BestLapS, LapS) : LapS;
			R.LapStartS = RaceClock;
			// The first car home brings out the chequered flag; after it, every car finishes at its next crossing.
			if (OsdsRaceRules::FinishesAtCrossing(R.Laps, RaceLaps, bFlagOut))
			{
				R.FinishS = RaceClock + R.PenaltyS + (R.bPlayer ? R.Limits.GetPenaltyS() : 0.0);
				if (!bFlagOut) UE_LOG(LogOsdsRace, Display, TEXT("RACE chequered flag: %s wins"), *R.Name);
				bFlagOut = true;
				UE_LOG(LogOsdsRace, Display, TEXT("RACE %s finished in %.2f s, %d laps (best lap %.2f s)"), *R.Name, R.FinishS, R.Laps, R.BestLapS);
			}
			else
			{
				UE_LOG(LogOsdsRace, Display, TEXT("RACE %s lap %d: %.2f s"), *R.Name, R.Laps, LapS);
			}
		}
		// The leader beginning the last lap brings out the white flag (a one-lap race: at the start).
		if (R.FinishS == 0.0 && WhiteFlagAtS < 0.0 && R.Laps == RaceLaps - 1 && bRaceOn)
		{
			WhiteFlagAtS = RaceClock;
			UE_LOG(LogOsdsRace, Display, TEXT("RACE white flag: %s begins the last lap"), *R.Name);
		}
		if (R.bPlayer && R.FinishS == 0.0 && !R.bToldLastLap && bRaceOn
			&& OsdsRaceRules::IsOnLastLap(R.Laps, RaceLaps, R.LapStartS, WhiteFlagAtS, bFlagOut))
		{
			R.bToldLastLap = true;
			// An order, not a flag: it does not change the track's state, so it may not drop a yellow that still waits.
			Tell(R, EOsdsRaceMessage::Order, Control.GetRules().bWhiteFlagLastLap ? TEXT("White flag: last lap") : TEXT("Last lap"), 3.f);
		}
	}
	else if (R.LastS < 0.25 * L && R.S > 0.75 * L)
	{
		--R.Laps;
	}
	R.LastS = R.S;
}

void UOsdsRaceSubsystem::TickRacing(float Dt)
{
	RaceClock += Dt;
	const bool bFlagWasOut = bFlagOut;
	for (FRacer& R : Racers)
	{
		UpdateRacerPlace(R);
		R.Trace.Note(R.Laps * Line.LengthM + R.S, RaceClock);
		if (R.bPlayer) UpdateTrackLimits(R, Dt);
		// Race control must know which cars are off the track, a person's too.
		const int32 Here = R.Hint != INDEX_NONE ? R.Hint : IndexAtS(R.S);
		const double FromCentreM = (Line.Offset.IsValidIndex(Here) ? Line.Offset[Here] : 0.0) + R.LateralM;
		R.PastEdgeS = !R.bVirtual && FOsdsCaution::IsPastEdge(FromCentreM, WidthM) ? R.PastEdgeS + Dt : 0.0;
		// Put back on the track: slow until half its plan's speed here, 20 s at most (estimates).
		if (R.RejoinS >= 0.0)
		{
			const TArray<double>& Plan = R.Driver.GetPlan();
			const int32 At = IndexAtS(R.S);
			R.RejoinS += Dt;
			if (R.RejoinS > 20.0 || R.SpeedMps > 0.5 * (Plan.IsValidIndex(At) ? Plan[At] : 40.0)) R.RejoinS = -1.0;
		}
	}
	TickPlayerReset(Dt);
	if (bFlagOut && !bFlagWasOut)
	{
		// The flag fell for another car while the player is still out: the player's next crossing ends it.
		for (FRacer& R : Racers)
		{
			if (R.bPlayer && R.FinishS == 0.0)
			{
				R.bToldLastLap = true;
				Tell(R, EOsdsRaceMessage::Flag, TEXT("Chequered flag: your race ends at the line"), 4.f);
			}
		}
	}
	if (Pace.Car.IsValid()) UpdateRacerPlace(Pace);
	TickControl(Dt);
	TickCoolDown(Dt);
	TickFuel(Dt);
	UpdateSlowCars(Dt);
	UpdateAir(Dt);
	for (FRacer& R : Racers)
	{
		if (!R.bPlayer || IsDrivingPlayer()) DriveRacer(R, Dt);
	}
	if (Pace.Car.IsValid())
	{
		// The pace car leads a caution; after the green it runs on ahead along the inside and is taken off the
		// track once it is well clear (there is no pit road in the track data yet for it to turn into).
		DriveRacer(Pace, Dt);
		const AOsdsVehicle* Player = PlayerCar();
		const bool bClear = Player && Pace.Car.IsValid() && FVector::Dist(Player->GetActorLocation(), Pace.Car->GetActorLocation()) > 40000.0;
		// (A race that ends under a caution never sees the green: there it goes once it is clear.)
		const bool bEnded = bFlagOut && CVarRaceCoolDown.GetValueOnGameThread() != 0;
		if ((!Control.IsPaceCarOut() && (bClear || Pace.bVirtual || Clock - GreenAtS > 20.0)) || (bEnded && (bClear || Pace.bVirtual))) RemovePaceCar();
	}
	Racers.RemoveAll([](const FRacer& R) { return !R.bHome && !R.Car.IsValid(); });
	UpdateStandings();
	const FRacer* Me = Racers.FindByPredicate([](const FRacer& R) { return R.bPlayer; });
	if (!Me)
	{
		EndRace();  // the player's car is gone (a car change, a new place)
		return;
	}
	if (Phase == EOsdsRacePhase::Racing && Me->FinishS > 0.0)
	{
		Phase = EOsdsRacePhase::Finished;
		FinishedAtS = Clock;
		if (AOsdsPlayerController* PC = Cast<AOsdsPlayerController>(Me->Car->GetController()))
		{
			PC->ShowMessage(FString(), 0.f); // the results box says it; the note lay over its title
		}
	}
	if (Phase == EOsdsRacePhase::Finished) NoteSeasonResult();
}

void UOsdsRaceSubsystem::TickCoolDown(float Dt)
{
	if (!bFlagOut || CVarRaceCoolDown.GetValueOnGameThread() == 0) return;
	FlagForS += Dt;
	const bool bBot = IsDrivingPlayer();
	const AOsdsVehicle* Player = PlayerCar();
	const double L = Line.LengthM;
	for (FRacer& R : Racers)
	{
		if (R.bHome || (R.bPlayer && !bBot)) continue;
		const bool bFinished = R.FinishS > 0.0;
		if (R.CoolMps <= 0.0)
		{
			double Sum = 0.0;
			const TArray<double>& Plan = R.Driver.GetPlan();
			for (const double V : Plan) Sum += V;
			R.CoolMps = FOsdsCoolDown::SteadyMps(Plan.Num() > 0 ? Sum / Plan.Num() : 0.0);
		}
		if (bFinished)
		{
			if (R.CoolS < 0.0)
			{
				R.CoolS = 0.0;
				R.CoolFromMps = R.SpeedMps;
			}
			R.CoolS += Dt;
			R.CoolM += FMath::Max(R.SpeedMps, 0.0) * Dt;
			R.Driver.SetSpeedCapMps(FOsdsCoolDown::CapMps(R.CoolS, R.CoolFromMps, R.CoolMps));
		}
		else
		{
			// Still on its last lap: at its own speed, or in line to the flag when the race ended under a caution.
			R.Driver.SetSpeedCapMps(Control.EndsUnderCaution() ? StartPlan.PaceMps : 1.0e9);
		}
		if (R.bPlayer || !FOsdsCoolDown::WantsHome(bFinished, R.CoolM, bFinished ? R.CoolS : FlagForS, L, R.CoolMps)) continue;
		// Its lap is done: it goes where nobody looks.
		R.HomeWaitS += Dt;
		const AOsdsVehicle* Car = R.Car.Get();
		const bool bSeen = Car && Player && !R.bVirtual && FVector::Dist(Player->GetActorLocation(), Car->GetActorLocation()) < 100.0 * FOsdsCoolDown::SeenM
			&& Car->WasRecentlyRendered(1.f);
		if (FOsdsCoolDown::GoesHome(bSeen, R.HomeWaitS)) SendHome(R);
	}
}

void UOsdsRaceSubsystem::SendHome(FRacer& R)
{
	// The car goes; its place in the results stays (as an unseen car it is in nobody's way).
	if (AOsdsVehicle* Car = R.Car.Get()) Car->Destroy();
	R.Car.Reset();
	R.bHome = R.bVirtual = true;
	R.SpeedMps = R.TravelMps = 0.0;
	R.StuckS = R.OffS = R.PastEdgeS = R.TangledS = R.SlowS = 0.0;
	UE_LOG(LogOsdsRace, Display, TEXT("RACE %s leaves the track %.0f s after the flag (%.0f m driven since its finish)"), *R.Name, FlagForS, R.CoolM);
}

void UOsdsRaceSubsystem::TickFuel(float Dt)
{
	// There is no pit road and no fuel stop: a stock car's 57 kg last for about half an hour flat out (estimate), so the whole
	// field of a long race stopped with dry tanks. Looked at once a second.
	FuelS += Dt;
	if (FuelS < 1.0) return;
	const double Kg = FOsdsRaceFuel::KgPerS * FuelS;
	FuelS = 0.0;
	if (CVarRaceFuel.GetValueOnGameThread() == 0) return;
	for (FRacer& R : Racers)
	{
		AOsdsVehicle* Car = R.Car.Get();
		if (!Car || R.bVirtual) continue;
		const bool bWas = R.bFilling;
		R.bFilling = FOsdsRaceFuel::Fills(R.bFilling, Car->GetVehicleMovement()->AddFuel(R.bFilling ? Kg : 0.0));
		if (R.bFilling && !bWas)
		{
			UE_LOG(LogOsdsRace, Display, TEXT("RACE %s is low on fuel: filled up as it drives"), *R.Name);
			if (R.bPlayer && Phase == EOsdsRacePhase::Racing) Tell(R, EOsdsRaceMessage::News, TEXT("Low fuel. The game fills your tank as you drive."), 4.f);
		}
	}
}

void UOsdsRaceSubsystem::NoteSeasonResult()
{
	// Never the bot's drives.
	if (SeasonRace == INDEX_NONE || IsDrivingPlayer()) return;
	int32 Race = INDEX_NONE;
	const FOsdsSeasonPlan* Season = OsdsRaceSeason::PlanOf(QuickId, Race);
	if (!Season || Race != SeasonRace) return;
	FOsdsSeasonResult Result;
	Result.TrackId = TrackId;
	Result.Laps = RaceLaps;
	for (const FOsdsRaceStanding& S : Standings) Result.Order.Add(S.bPlayer ? FString(OsdsRaceSeason::PlayerName) : S.Name);
	if (FOsdsSeasonBook::Get().SetResult(*Season, SeasonRace, Result))
	{
		UE_LOG(LogOsdsRace, Display, TEXT("RACE season %s: race %d of %d, the player P%d"), *Season->Id, SeasonRace + 1, Season->Races.Num(), PlayerPosition);
	}
}

double UOsdsRaceSubsystem::RefMps(const FRacer& R) const
{
	const int32 At = IndexAtS(R.S);
	const TArray<double>& Plan = R.Driver.GetPlan();
	// (A person's car has no driver of ours and so no plan: the line's own speed.)
	const double Ref = Plan.IsValidIndex(At) ? Plan[At] : Line.Speed.IsValidIndex(At) ? Line.Speed[At] : 20.0;
	return FMath::Min(Ref, R.Driver.GetSpeedCapMps());
}

bool UOsdsRaceSubsystem::IsInLine() const
{
	return Phase == EOsdsRacePhase::Pacing || (Phase == EOsdsRacePhase::Racing && !bFlagOut && Control.IsPaceCarOut());
}

void UOsdsRaceSubsystem::UpdateSlowCars(float Dt)
{
	const double L = Line.LengthM;
	const bool bInLine = IsInLine();
	for (FRacer& R : Racers)
	{
		const double Ref = RefMps(R);
		const bool bSlow = !R.bVirtual && FOsdsRaceCare::IsSlow(R.SpeedMps, Ref);
		bool bQueues = false;
		// (15 m, centre to centre: two rows of the line, estimate.)
		if (bSlow) for (const FRacer& O : Racers)
		{
			if (&O == &R || O.bVirtual || O.Facing < 0.7) continue;
			const double Ahead = Line.Ahead(R.S, O.S);
			bQueues |= Ahead > 0.0 && Ahead < 15.0 && Ahead < 0.5 * L && FMath::Abs(O.LateralM - R.LateralM) < SideBySideM
				&& FOsdsRaceCare::IsSlow(O.SpeedMps, RefMps(O)) && !FOsdsRaceCare::SlowCounts(O.SlowS, bInLine);
		}
		FOsdsRaceCare::StepSlow(R.SlowS, bSlow, Ref < 1.0, bQueues, bInLine, Dt);
	}
}

bool UOsdsRaceSubsystem::IsInTrouble(const FRacer& R) const
{
	if (R.bVirtual || R.bPace || !R.Car.IsValid()) return false;
	// Everybody is slow for some seconds after the lights or a green flag: then only a car turned round counts.
	const bool bGettingGoing = Phase == EOsdsRacePhase::Racing && (RaceClock < 6.0 || (GreenAtS >= 0.0 && Clock - GreenAtS < 6.0));
	// In line behind the pace car, and as a red flag's line pulls away, slow cars are a queue: only one slow for longer counts
	// (every car took the ones before it for wrecks and pulled out round them).
	const bool bExcused = bGettingGoing || !FOsdsRaceCare::SlowCounts(R.SlowS, IsInLine());
	return FOsdsRaceCare::IsTrouble(R.Facing, R.SpeedMps, bExcused ? 0.0 : RefMps(R));
}

void UOsdsRaceSubsystem::DriveRacer(FRacer& R, float Dt)
{
	AOsdsVehicle* Car = R.Car.Get();
	AOsdsWorldStreamer* Stream = Streamer();
	if (!Car || !Stream) return;
	UOsdsVehicleMovementComponent* Move = Car->GetVehicleMovement();
	const double L = Line.LengthM;
	const TArray<double>& Plan = R.Driver.GetPlan();

	if (R.bVirtual && !R.bPlayer)
	{
		// Unseen: on along its own plan, the car parked where it left the loaded ground.
		const int32 At = IndexAtS(R.S);
		R.SpeedMps = FMath::Min(Plan.IsValidIndex(At) ? Plan[At] : 20.0, R.Driver.GetSpeedCapMps());
		R.S = FMath::Fmod(R.S + R.SpeedMps * Dt, L);
		R.LateralM = R.LaneM;
		Move->ResetVehicle(R.ParkTransform);
		// Back on the road, rolling, where the ground is in, with room round it.
		FVector2d P, D;
		PoseAt(R.S, R.LaneM, true, P, D);
		FVector2d P2, D2;
		PoseAt(R.S + 60.0, 0.0, true, P2, D2);
		FVector G, N;
		if (!GroundAt(P, R.LastZCm, G, N) || !GroundAt(P2, G.Z, G, N)) return;
		for (const FRacer& O : Racers)
		{
			if (&O != &R && !O.bVirtual && FMath::Abs(FMath::Fmod(O.S - R.S + 1.5 * L, L) - 0.5 * L) < 15.0) return;
		}
		if (PlaceCar(*Car, P, D, R.LastZCm, 0.95 * R.SpeedMps, &R.LastZCm))
		{
			R.bVirtual = false;
			R.Hint = INDEX_NONE;
			R.Driver.ResetHint();
			Car->SetActorHiddenInGame(false);
			UE_LOG(LogOsdsRace, Display, TEXT("RACE %s back on the road at %.0f m, %.0f km/h"), *R.Name, R.S, R.SpeedMps * 3.6);
		}
		return;
	}

	// Off the loaded ground: unseen until the ground is in again.
	if (!R.bPlayer && !Stream->AreTilesReadyAround(Car->GetActorLocation(), 0))
	{
		R.bVirtual = true;
		R.bHoldCentre = false;
		R.LastZCm = Car->GetActorLocation().Z;
		R.ParkTransform = Car->GetActorTransform();
		Car->SetActorHiddenInGame(true);
		Move->ResetVehicle(R.ParkTransform);
		UE_LOG(LogOsdsRace, Display, TEXT("RACE %s runs on unseen at %.0f m (no ground loaded)"), *R.Name, R.S);
		return;
	}
	R.LastZCm = Car->GetActorLocation().Z;

	// The car ahead in this car's lane, and the cars round it.
	// Nose to tail with the car's own length (the Formula car is 5.6 m long; it was taken as 4.2 m like every car).
	const double LengthM = FMath::Max(CarLengthM, Move->GetCarDefinition().CollisionBoxSizeM.Z);
	double GapM = -1.0, LeaderMps = 0.0, LeaderLateral = 0.0;
	bool bCarNear = false;
	int32 LeaderId = INDEX_NONE;
	const bool bAnySpeed = CVarRacePassAnySpeed.GetValueOnGameThread() != 0;
	const bool bSeeTrouble = CVarRaceSeeTrouble.GetValueOnGameThread() != 0;
	const bool bSpinCare = CVarRaceSpinCare.GetValueOnGameThread() != 0;
	const bool bSafeRejoin = CVarRaceSafeRejoin.GetValueOnGameThread() != 0;
	const double CarWidthM = FMath::Max(Move->GetCarDefinition().CollisionBoxSizeM.X, 1.5);
	TArray<FOsdsRacePass::FOther> Around;
	TArray<FOsdsTroubleCar> Troubles;
	TArray<const FRacer*> TroubleCars;
	bool bTrafficComes = false, bTangled = false, bOnTop = false, bStayOut = false;
	// Its race is over: it slows down and keeps to the inside edge (osds.Race.CoolDown).
	const bool bCooling = R.CoolS > FOsdsCoolDown::StraightS && R.FinishS > 0.0 && CVarRaceCoolDown.GetValueOnGameThread() != 0;
	TArray<FVector2d> Beside; // for the cool-down: metres along, metres left of the line
	for (const FRacer& O : Racers)
	{
		if (&O == &R || O.bHome) continue;
		const double Ahead = Line.Ahead(R.S, O.S);
		const double Signed = Ahead > 0.5 * L ? Ahead - L : Ahead;
		if (bCooling && !O.bVirtual)
		{
			Beside.Add(FVector2d(Signed, O.LateralM));
			// One still on its last lap comes at full speed: this car goes across after it.
			bStayOut |= FOsdsCoolDown::WaitsFor(Signed, FMath::Max(R.SpeedMps * R.Facing, 0.0), O.SpeedMps, LengthM);
		}
		if (!O.bVirtual)
		{
			if (FOsdsRaceCare::ComesUp(Signed, FMath::Max(R.SpeedMps * R.Facing, 0.0), O.SpeedMps, LengthM)) bTrafficComes = true;
			if (const AOsdsVehicle* Other = O.Car.Get())
			{
				const FVector Rel = (Other->GetActorLocation() - Car->GetActorLocation()) / 100.0;
				const double UpM = Rel | Car->GetActorUpVector();
				if (FOsdsRaceCare::IsTangled(UpM, Rel | Car->GetActorForwardVector(), Rel | Car->GetActorRightVector(),
					Car->GetActorForwardVector() | Other->GetActorForwardVector(), LengthM, CarWidthM))
				{
					bTangled = true;
					bOnTop |= Rel.Z < 0.0;
				}
			}
			// A wreck ahead is looked at by itself, below: from further off, and as wide as it lies across the track.
			if (bSeeTrouble && Signed > 0.0 && Signed < FOsdsRaceCare::SightM(R.SpeedMps) && IsInTrouble(O))
			{
				const int32 There = IndexAtS(O.S);
				const double OffThere = Line.Offset.IsValidIndex(There) ? Line.Offset[There] : 0.0;
				Troubles.Add({ Signed, OffThere + O.LateralM, FOsdsRaceCare::HalfAcrossM(O.Facing, LengthM, CarWidthM), OffThere + R.LaneM });
				TroubleCars.Add(&O);
				if (Signed > LengthM + 2.0) continue;
			}
		}
		if (FOsdsRaceDriver::KeepsOut(Signed, R.SpeedMps, O.SpeedMps)) bCarNear = true;
		if (FMath::Abs(Signed) < 100.0) Around.Add({ Signed, O.LateralM, O.SpeedMps, Signed > 0.0 ? R.Driver.FreeMpsAhead(Signed) : 0.0 });
		if (Signed > 0.0 && Signed < 80.0 && FMath::Abs(O.LateralM - R.LateralM) < SideBySideM && (GapM < 0.0 || Signed - LengthM < GapM))
		{
			GapM = FMath::Max(Signed - LengthM, 0.0);
			LeaderMps = O.SpeedMps;
			LeaderLateral = O.LateralM;
			LeaderId = O.StartIndex;
		}
	}
	// Passing: a slower car close ahead, move over beside it, to the side with room on the track.
	const int32 At = R.Hint != INDEX_NONE ? R.Hint : IndexAtS(R.S);
	const double LineOff = Line.Offset.IsValidIndex(At) ? Line.Offset[At] : 0.0;
	const double Edge = 0.5 * WidthM - EdgeMarginM;
	// From holding a place across the track back to a lane beside the line: from where the car is now.
	const double FromCentreM = LineOff + R.LateralM;
	const bool bPaceLane = CVarRacePaceLane.GetValueOnGameThread() != 0;
	const bool bOffRoad = bSafeRejoin && !R.bPace && FMath::Abs(FromCentreM) > 0.5 * WidthM + 0.5;
	const bool bWasHolding = R.bHoldCentre;
	double WantLane = R.LaneM;
	bool bAsked = true; // the race sets the lane: the formation, the pace car, a blue flag
	// A rolling start: in its row of the formation behind the pace car; after the green no passing until it is
	// allowed (an oval: from the green; a road course: past the line).
	const bool bNeutral = Phase == EOsdsRacePhase::Racing && !bFlagOut && Control.IsPaceCarOut();
	const bool bFormation = (Phase == EOsdsRacePhase::Pacing || bNeutral) && !(R.bPace && bPaceOut);
	const bool bMayPass = (Phase != EOsdsRacePhase::Pacing && !bNeutral && (R.bPace || Control.MayPass(R.StartIndex)) && (!bRollUsed || Roll.MayPass(R.Laps > R.GreenLaps)))
		// (After the flag nobody holds a line any more: a race that ended under a caution kept its ban on passing for good.)
		|| (bFlagOut && !R.bPace && CVarRaceCoolDown.GetValueOnGameThread() != 0);
	// Race control under green: a local yellow or the VSC slows the car; a blue flag moves it aside (and, as an order, lifts).
	const int32 BlueBy = R.bPace || bFormation || R.FinishS > 0.0 ? INDEX_NONE : Control.BlueFor(R.StartIndex);
	if (!bFormation && !R.bPace && Phase == EOsdsRacePhase::Racing && !bFlagOut)
	{
		const int32 Here = IndexAtS(R.S);
		const double PlanHere = Plan.IsValidIndex(Here) ? Plan[Here] : 30.0;
		double Cap = 1.0e9;
		const double Share = Control.SpeedShareFor(R.StartIndex);
		if (Share < 1.0) Cap = Share * PlanHere;
		// Letting a lapping car by: about 7 % off on the straight (estimate).
		if (BlueBy != INDEX_NONE && Control.IsBlueOrder(R.StartIndex)) Cap = FMath::Min(Cap, 0.93 * PlanHere);
		if (Control.GetNeutral() == EOsdsNeutral::Vsc || Share < 1.0 || BlueBy != INDEX_NONE || R.Driver.GetSpeedCapMps() < 1.0e8) R.Driver.SetSpeedCapMps(Cap);
	}
	if (bFormation)
	{
		WantLane = R.FormLateralM - LineOff;
	}
	else if (R.bPace)
	{
		WantLane = Edge - LineOff;  // the pace car leaves along the inside
	}
	else if (const FRacer* By = BlueBy != INDEX_NONE ? Racers.FindByPredicate([BlueBy](const FRacer& O) { return O.StartIndex == BlueBy; }) : nullptr)
	{
		// Blue flag: off the line, away from the car lapping it.
		const double Away = By->LateralM >= R.LateralM ? -1.0 : 1.0;
		WantLane = FMath::Clamp(Away * PassOffsetM, -Edge - LineOff, Edge - LineOff);
	}
	else if (bAnySpeed)
	{
		bAsked = false; // the driver chooses it (FOsdsRacePass, below)
	}
	else if (bMayPass && GapM >= 0.0 && GapM < 25.0 && LeaderMps < R.Driver.GetTargetMps() - 1.0)
	{
		const double First = R.LateralM >= LeaderLateral ? 1.0 : -1.0;
		for (const double Side : { First, -First })
		{
			const double Lane = LeaderLateral + Side * PassOffsetM;
			if (FMath::Abs(LineOff + Lane) > Edge) continue;
			// Look before pulling out: the lane must be free beside this car and the one it passes. Without
			// this, cars two abreast steered into each other at Daytona's first turn and spun (2026-12-15).
			bool bFree = true;
			for (const FRacer& O : Racers)
			{
				if (&O == &R || O.bHome) continue;
				const double A = Line.Ahead(R.S, O.S);
				const double Along = A > 0.5 * L ? A - L : A;
				bFree &= !(Along > -LengthM - 6.0 && Along < GapM + 2.0 * LengthM && FMath::Abs(O.LateralM - Lane) < SideBySideM);
			}
			if (bFree) { WantLane = Lane; break; }
		}
	}
	else if (!bCarNear)
	{
		WantLane = 0.0;  // back to the line when no car is beside it
	}
	// A place across the track to hold, whatever the line does: its lane in the formation, or the edge it comes back at from the grass.
	TOptional<double> HoldM;
	double HoldRate = FOsdsRaceCare::HoldMps;
	if (bOffRoad)
	{
		// Along the edge outside while cars come by, then onto the edge; from there the lanes' own rule takes it back to the line.
		HoldM = (FromCentreM >= 0.0 ? 1.0 : -1.0) * (bTrafficComes ? 0.5 * WidthM + 1.5 : Edge);
	}
	else if (bFormation && bPaceLane)
	{
		HoldM = FMath::Clamp(R.FormLateralM, -Edge, Edge);
	}
	else if (bCooling)
	{
		// The inside edge of an oval; on a road course 3 m to that side (nearer to the edge a hairpin is tighter than a car turns).
		const double InsideM = InsideEdgeM(), WantM = TrackKind == EOsdsTrackKind::Oval ? InsideM : FMath::Clamp(InsideM, -3.0, 3.0);
		for (FVector2d& B : Beside) B.Y += LineOff;
		const double NowM = R.bHoldCentre ? R.HoldCentreM : FromCentreM;
		HoldM = bStayOut ? NowM : FOsdsCoolDown::LaneM(NowM, WantM, LengthM, Beside);
	}
	const bool bRoundOff = HoldM.IsSet() && !bOffRoad;
	if (bWasHolding && !HoldM.IsSet()) R.LaneM = R.LateralM;
	FOsdsLanePath Path;
	if (HoldM.IsSet())
	{
		WantLane = R.LaneM; // set below, with the way round a wreck
	}
	else if (bAnySpeed && !bFormation)
	{
		FOsdsRacePass::FMe Me;
		Me.At = At;
		Me.LateralM = R.LateralM;
		Me.SpeedMps = R.SpeedMps;
		Me.LaneM = R.LaneM;
		Me.FollowGapM = R.Driver.FollowGapM(R.SpeedMps);
		Me.LengthM = LengthM;
		Me.EdgeM = Edge;
		Me.bMayPass = bMayPass;
		Me.bLookBehind = bSafeRejoin;
		if (bAsked) Me.AskedLaneM = WantLane;
		R.LaneM = WantLane = FOsdsRacePass::Lane(Line, Me, Around, Dt, &Path);
	}
	// A car alongside closer than a car's width and a hand: give it room (2.7 m centre to centre, estimate).
	else if (!bFormation)
	{
		for (const FRacer& O : Racers)
		{
			if (&O == &R || O.bHome) continue;
			const double A = Line.Ahead(R.S, O.S);
			const double Along = A > 0.5 * L ? A - L : A;
			const double Across = R.LateralM - O.LateralM;
			if (FMath::Abs(Along) < LengthM + 1.0 && FMath::Abs(Across) < 2.7)
			{
				WantLane = R.LateralM + (Across >= 0.0 ? 1.0 : -1.0) * (2.7 - FMath::Abs(Across) + 0.5);
				break;
			}
		}
	}
	R.LaneM += FMath::Clamp(WantLane - R.LaneM, -1.5 * Dt, 1.5 * Dt);
	// Always on the track: a lane is kept relative to the line, and the line swings across the track (to the
	// wall at a corner's exit), so a lane held from the formation or a pass could put the car into the wall.
	R.LaneM = FMath::Clamp(R.LaneM, -Edge - LineOff, Edge - LineOff);
	// Round a wreck: allowed under any flag, and in the formation too (the marshals wave the cars past it).
	if (HoldM.IsSet()) for (FOsdsTroubleCar& T : Troubles) T.PlannedM = HoldM.GetValue();
	bool bDodges = false;
	if (Troubles.Num() > 0 && !bOffRoad)
	{
		const bool bShares = !HoldM.IsSet() && Path.bOn;
		const TOptional<double> Round = FOsdsRaceCare::WayRound(Troubles, FromCentreM,
			bShares ? Path.RightM : -Edge, bShares ? Path.LeftM : Edge, R.SpeedMps);
		if (Round.IsSet())
		{
			HoldM = Round;
			bDodges = true;
			HoldRate = FOsdsRaceCare::DodgeMps;
			if (!R.bToldDodge) UE_LOG(LogOsdsRace, Display, TEXT("RACE AVOID: %s goes round %s at %.0f m, seen %.0f m ahead at %.0f km/h"), *R.Name, *TroubleCars[0]->Name, TroubleCars[0]->S, Troubles[0].AlongM, R.SpeedMps * 3.6);
			R.bToldDodge = true;
		}
	}
	else
	{
		R.bToldDodge = false;
	}
	if (HoldM.IsSet())
	{
		if (!R.bHoldCentre) R.HoldCentreM = FromCentreM;
		R.HoldCentreM += FMath::Clamp(HoldM.GetValue() - R.HoldCentreM, -HoldRate * Dt, HoldRate * Dt);
		R.LaneM = R.HoldCentreM - LineOff;
		Path = FOsdsRaceCare::CentreLane(R.HoldCentreM, LineOff, R.LateralM, bRoundOff && !bDodges ? Edge : 0.0);
	}
	R.bHoldCentre = HoldM.IsSet();
	// And if it is still in the way there, or too near to be clear of it in time: it is the car ahead, and it stands.
	for (int32 k = 0; k < Troubles.Num(); ++k)
	{
		const double Gap = FMath::Max(Troubles[k].AlongM - LengthM, 0.0);
		if ((GapM >= 0.0 && Gap >= GapM) || !FOsdsRaceCare::Blocks(Troubles[k], FromCentreM, HoldM.IsSet() ? HoldM.GetValue() : Troubles[k].PlannedM, R.SpeedMps)) continue;
		GapM = Gap;
		LeaderMps = TroubleCars[k]->Facing < 0.7 ? 0.0 : FMath::Max(TroubleCars[k]->SpeedMps, 0.0);
		LeaderId = TroubleCars[k]->StartIndex;
	}
	if (Path.bOn) R.Driver.SetLanePath(Path);
	else R.Driver.SetLaneOffsetM(R.LaneM);

	FOsdsRaceDriverView View;
	const FVector Loc = Car->GetActorLocation();
	View.PosM = ToLocal(Loc);
	View.Forward = (ToLocal(Loc + Car->GetActorForwardVector() * 100.0) - View.PosM).GetSafeNormal();
	View.SpeedMps = R.SpeedMps;
	View.bWheelLocked = Move->IsWheelLocked();
	const FVector VelCm = Car->GetVelocity();
	if (VelCm.Size2D() > 200.0) View.VelocityDir = (ToLocal(Loc + VelCm.GetSafeNormal2D() * 100.0) - View.PosM).GetSafeNormal();
	View.GradeRad = VelCm.Size() > 200.0 ? FMath::Asin(FMath::Clamp(VelCm.Z / VelCm.Size(), -1.0, 1.0))
		: FMath::Asin(FMath::Clamp(Car->GetActorForwardVector().Z, -1.0, 1.0));
	// In the formation the rows ride 8 m apart (closer than the driver's racing gap): only a car about to be hit counts.
	// (osds.Race.PaceLane: the car ahead always counts, with a gap of 2 m kept, more at speed. Seen only from 3 m, a row ran into
	// the one that braked for a hairpin before it, and the whole field when a caution came out at full speed.)
	View.LeaderGapM = bFormation && !bPaceLane && GapM >= 3.0 ? -1.0 : GapM;
	View.bGentle = (bFormation && bPaceLane) || bCooling;
	if (View.bGentle) View.KeepM = 2.0 + 0.1 * FMath::Max(R.SpeedMps - 25.0, 0.0);
	View.bSpinCare = bSpinCare;
	View.TravelMps = R.TravelMps;
	View.bTrafficComes = bTrafficComes;
	View.bOffRoad = bOffRoad;
	View.bBrakeByRoad = bSeeTrouble;
	// (Whoever holds a place across the track, round a wreck above all, does not wander off it: a Rookie's 0.9 m took it into the wreck.)
	if (CVarRaceSteadyHands.GetValueOnGameThread() != 0 || HoldM.IsSet()) View.EdgeM = Edge;
	const bool bUntangle = CVarRaceUntangle.GetValueOnGameThread() != 0 && !R.bPace;
	View.bTangled = bUntangle && bTangled;
	// Small mistakes only where nobody pays for them: racing, on its own line, no car near or coming.
	View.bMayErr = CVarRaceSmallMistakes.GetValueOnGameThread() != 0 && Phase == EOsdsRacePhase::Racing && bMayPass && !R.bPace && !R.bPlayer
		&& !HoldM.IsSet() && !Path.bOn && !bOffRoad && !bTangled && !bCarNear && !bTrafficComes && Troubles.Num() == 0 && (GapM < 0.0 || GapM > 40.0);
	R.TangledS = bUntangle && bTangled && bOnTop ? R.TangledS + Dt : 0.0;
	View.LeaderSpeedMps = LeaderMps;
	View.DragShare = R.Air.Drag;
	View.DownforceShare = FMath::Min(R.Air.Front, R.Air.Rear);
	View.bMayDraft = bMayPass && !R.bPace;
	View.bFollowClose = bAnySpeed && View.bMayDraft;
	// A pass on the track, for the log: the car it ran up to is now a car's length behind it, and still racing.
	if (!bMayPass || R.bPace)
	{
		R.Chased = INDEX_NONE;
	}
	else
	{
		if (const FRacer* Was = R.Chased != INDEX_NONE ? RacerById(R.Chased) : nullptr)
		{
			const double A = Line.Ahead(R.S, Was->S), Along = A > 0.5 * L ? A - L : A;
			if (Along < -LengthM && Along > -80.0 && !Was->bVirtual && Was->FinishS == 0.0 && Was->SpeedMps > 0.5 * R.SpeedMps)
			{
				// Only a car on the same lap is passed for the place; one a lap down or up is logged apart and not counted.
				if (FOsdsRacePass::IsForPlace(R.Laps * L + R.S, Was->Laps * L + Was->S, L))
				{
					++AiPasses;
					UE_LOG(LogOsdsRace, Display, TEXT("RACE PASS %d: %s passes %s at %.0f m, %.0f km/h to %.0f, %.1f m apart"), AiPasses, *R.Name, *Was->Name, R.S, R.SpeedMps * 3.6, Was->SpeedMps * 3.6,
						FMath::Abs(R.LateralM - Was->LateralM));
				}
				else
				{
					UE_LOG(LogOsdsRace, Display, TEXT("RACE LAPPING: %s (lap %d) goes past %s (lap %d) at %.0f m"), *R.Name, R.Laps, *Was->Name, Was->Laps, R.S);
				}
			}
			if (Along < -LengthM || Along > 80.0) R.Chased = INDEX_NONE;
		}
		if (R.Chased == INDEX_NONE && GapM >= 0.0 && GapM < 25.0) R.Chased = LeaderId;
	}
	const FOsdsRaceDriverControls Out = R.Driver.Drive(View, Dt);
	if (R.Driver.IsSpun() && !R.bToldSpin)
	{
		UE_LOG(LogOsdsRace, Display, TEXT("RACE SPIN: %s at %.0f m, %.0f km/h, %.1f m left of the centre"), *R.Name, R.S, R.TravelMps * 3.6, FromCentreM);
	}
	R.bToldSpin = R.Driver.IsSpun() || (R.bToldSpin && R.Driver.IsTurningRound());
	FOsdsVehicleControls C;
	C.bDirectRack = true;
	C.RackAngleRad = Out.RackRad;
	C.Throttle = Out.Throttle;
	C.Brake = Out.Brake;
	// Held still: the full brake, not the pedal (the automatic would take the pedal at rest for reverse).
	if (Out.Brake > 0.f && R.SpeedMps < 0.6)
	{
		C.Brake = 0.0;
		C.bFullBrake = true;
	}
	Move->SetDriverControls(C);

	// The driving log (osds.Race.Log): what the driver saw and did, and how the car answered.
	const float LogEvery = CVarRaceLog.GetValueOnGameThread();
	if (LogEvery > 0.f && FMath::FloorToInt(RaceClock / LogEvery) != FMath::FloorToInt((RaceClock - Dt) / LogEvery))
	{
		const FVector Vel = Car->GetVelocity() / 100.0;
		const double Slip = Vel.Size2D() > 2.0 ? FMath::RadiansToDegrees(FMath::Atan2(Vel | Car->GetActorRightVector(), Vel | Car->GetActorForwardVector())) : 0.0;
		const double YawRate = FMath::RadiansToDegrees(Car->GetRootComponent()->GetComponentTransform().InverseTransformVectorNoScale(
			Cast<UPrimitiveComponent>(Car->GetRootComponent()) ? Cast<UPrimitiveComponent>(Car->GetRootComponent())->GetPhysicsAngularVelocityInRadians() : FVector::ZeroVector).Z);
		const double Grade = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(Car->GetActorForwardVector().Z, -1.0, 1.0)));
		const int32 Ix = IndexAtS(R.S);
		UE_LOG(LogOsdsRace, Display, TEXT("RACELOG t=%.2f car=%s s=%.1f lat=%.2f v=%.2f plan=%.2f want=%.2f thr=%.2f brk=%.2f full=%d felt=%.2f rack=%.2f kappa=%.4f yawrate=%.1f slip=%.1f grade=%.1f gap=%.1f lane=%.2f"),
			RaceClock, *R.Name, R.S, R.LateralM, R.SpeedMps, Plan.IsValidIndex(Ix) ? Plan[Ix] : 0.0, R.Driver.GetTargetMps(), C.Throttle, C.Brake, C.bFullBrake ? 1 : 0, R.Driver.GetBrakeFelt(),
			FMath::RadiansToDegrees(C.RackAngleRad), Line.Kappa.IsValidIndex(Ix) ? Line.Kappa[Ix] : 0.0, YawRate, Slip, Grade, GapM, R.LaneM);
	}

	// Stuck or off: back on the line after a while, out of the other cars' way.
	// Held up behind a car close ahead counts as stuck too, only later: two cars locked together
	// would otherwise hold each other there for good.
	StepRaceCarReset(R, LineOff, GapM >= 0.0 && GapM < 12.0, Dt);
}

void UOsdsRaceSubsystem::StepRaceCarReset(FRacer& R, double LineOff, bool bHeld, float Dt)
{
	AOsdsVehicle* Car = R.Car.Get();
	if (!Car) return;
	const double L = Line.LengthM;
	// A car held still by the red flag is not stuck.
	// (Nor is one whose rows still form at a rolling start; later on the pace lap it is.)
	const bool bPacing = Phase == EOsdsRacePhase::Pacing;
	const bool bCounts = bPacing ? PacingS > FOsdsStartWatch::FormingS && CVarRaceStartWaveOff.GetValueOnGameThread() != 0 : RaceClock > 6.0;
	R.StuckS = (R.SpeedMps < 2.0 && bCounts && R.Driver.GetSpeedCapMps() > 0.0) ? R.StuckS + Dt : 0.0;
	R.OffS = IsOffTrack(*Car, LineOff + R.LateralM, WidthM) ? R.OffS + Dt : 0.0;
	// One that lies on another car goes back after 2 s, stopped or carried along (osds.Race.Untangle; TangledS stays 0 without it).
	const bool bLies = R.TangledS > FOsdsRaceCare::LiesS;
	if (bLies || FOsdsSafeReset::IsRaceCarDue(R.StuckS, R.OffS, bHeld, R.ResetWaitS))
	{
		const bool bSafe = CVarRaceSafeReset.GetValueOnGameThread() != 0;
		double PutS = R.S;
		if (bSafe)
		{
			// The same check as the player's reset: a gap, or RaceCarWaitS of waiting for one; then the inside edge.
			const TArray<FOsdsResetCar> Others = ResetCars(R);
			// The car under it is always near: it waits only for cars that move. ClearSpot finds a place behind the ones that stand.
			const TArray<FOsdsResetCar> WaitFor = bLies ? Others.FilterByPredicate([](const FOsdsResetCar& C) { return C.SpeedMps > 2.0; }) : Others;
			if (!FOsdsSafeReset::StepRaceCar(Dt, R.ResetWaitS, R.S, L, WaitFor)) return;
			PutS = FOsdsSafeReset::ClearSpot(R.S, InsideEdgeM(), L, Others);
		}
		else
		{
			for (const FRacer& O : Racers)
			{
				if (&O != &R && FMath::Abs(FMath::Fmod(O.S - R.S + 1.5 * L, L) - 0.5 * L) < 12.0) return;
			}
		}
		FVector2d P, D;
		PoseAt(PutS, bSafe ? InsideEdgeM() : 0.0, !bSafe, P, D);
		if (PlaceCar(*Car, P, D, R.LastZCm, 6.0))
		{
			const bool bStuck = bLies || FOsdsSafeReset::WasStuck(R.StuckS);
			UE_LOG(LogOsdsRace, Display, TEXT("RACE %s put back on the track at %.0f m (%s)"), *R.Name, R.S, bLies ? TEXT("lay on another car") : bStuck ? TEXT("stuck") : TEXT("off"));
			++(bStuck ? StuckResets : OffResets);
			R.StuckS = R.OffS = R.PastEdgeS = 0.0;
			R.ResetWaitS = 0.0;
			R.RejoinS = bSafe ? 0.0 : -1.0;
			// It drives off along the edge and goes back to the line as it does after a pass.
			const int32 PutAt = IndexAtS(PutS);
			R.LaneM = bSafe ? InsideEdgeM() - (Line.Offset.IsValidIndex(PutAt) ? Line.Offset[PutAt] : 0.0) : 0.0;
			R.Hint = INDEX_NONE;
			R.Driver.ResetHint();
			R.bHoldCentre = false;
			R.TangledS = 0.0;
		}
	}
}

TArray<FOsdsResetCar> UOsdsRaceSubsystem::ResetCars(const FRacer& R) const
{
	TArray<FOsdsResetCar> Out;
	auto Add = [this, &Out](const FRacer& O)
	{
		FOsdsResetCar C;
		const int32 At = IndexAtS(O.S);
		C.S = O.S;
		C.LateralM = O.LateralM + (Line.Offset.IsValidIndex(At) ? Line.Offset[At] : 0.0);
		C.SpeedMps = O.SpeedMps;
		Out.Add(C);
	};
	for (const FRacer& O : Racers) if (&O != &R && !O.bHome) Add(O);
	if (Pace.Car.IsValid()) Add(Pace);
	return Out;
}

double UOsdsRaceSubsystem::InsideEdgeM() const
{
	double Area = 0.0;
	const TArray<FVector2d>& C = Line.Centre;
	for (int32 i = 0, j = C.Num() - 1; i < C.Num(); j = i++) Area += C[j].X * C[i].Y - C[i].X * C[j].Y;
	return (Area >= 0.0 ? 1.0 : -1.0) * FMath::Max(0.5 * WidthM - EdgeMarginM, 0.0);
}

bool UOsdsRaceSubsystem::PlacePlayer(FRacer& Me, double S, double LateralM, bool bFromLine)
{
	AOsdsVehicle* Car = Me.Car.Get();
	if (!Car) return false;
	FVector2d P, D;
	PoseAt(S, LateralM, bFromLine, P, D);
	if (!PlaceCar(*Car, P, D, Me.LastZCm != 0.0 ? Me.LastZCm : Car->GetActorLocation().Z, 0.0)) return false;
	UE_LOG(LogOsdsRace, Display, TEXT("RACE %s put back on the track at %.0f m after %.1f s (the player asked)"), *Me.Name, S, PlayerReset.GetWaitedS());
	Me.StuckS = Me.OffS = Me.PastEdgeS = 0.0;
	PlayerStoppedS = 0.0;
	Me.Hint = INDEX_NONE;
	Me.Driver.ResetHint();
	if (AOsdsPlayerController* PC = Cast<AOsdsPlayerController>(Car->GetController())) PC->OnCarPlaced();
	Tell(Me, TEXT("Back on the track"), 3.f);
	return true;
}

bool UOsdsRaceSubsystem::AskPlayerReset(bool bButton)
{
	if (!IsOn() || !Line.IsValid()) return false;
	FRacer* Me = Racers.FindByPredicate([](const FRacer& R) { return R.bPlayer; });
	const AOsdsVehicle* Car = Me ? Me->Car.Get() : nullptr;
	if (!Car) return false;
	if (Phase == EOsdsRacePhase::Countdown)
	{
		// Already where it belongs: moved now it would jump the start.
		Tell(*Me, TEXT("You are on the grid: wait for the lights"), 2.f);
		return true;
	}
	if (CVarRaceSafeReset.GetValueOnGameThread() == 0) return PlacePlayer(*Me, Me->S, 0.0, true);
	if (PlayerReset.IsWaiting())
	{
		if (bButton)
		{
			PlayerReset.Cancel();
			Tell(*Me, TEXT("Reset cancelled"), 2.f);
		}
		return true;
	}
	FVector2d P, D;
	PoseAt(Me->S, InsideEdgeM(), false, P, D);
	FVector Ground, Normal;
	if (!GroundAt(P, Me->LastZCm != 0.0 ? Me->LastZCm : Car->GetActorLocation().Z, Ground, Normal)) return false;
	PlayerReset.Ask();
	TickPlayerReset(0.f);
	if (PlayerReset.IsWaiting()) Tell(*Me, TEXT("Waiting for a gap"), float(FOsdsSafeReset::MaxWaitS));
	return true;
}

void UOsdsRaceSubsystem::TickPlayerReset(float Dt)
{
	if (!PlayerReset.IsWaiting()) return;
	FRacer* Me = Racers.FindByPredicate([](const FRacer& R) { return R.bPlayer; });
	if (!Me || !Me->Car.IsValid())
	{
		PlayerReset.Cancel();
		return;
	}
	// The player got going again: no reset.
	const AOsdsVehicle* Car = Me->Car.Get();
	const FVector At = Car->GetActorLocation(), Ahead = Car->GetActorForwardVector();
	FVector2d P, D;
	PoseAt(Me->S, 0.0, true, P, D);
	const int32 i = IndexAtS(Me->S);
	const double AcrossM = Me->LateralM + (Line.Offset.IsValidIndex(i) ? Line.Offset[i] : 0.0);
	const bool bOnTrack = FMath::Abs(AcrossM) <= 0.5 * WidthM && Car->GetActorUpVector().Z > 0.7
		&& ((ToLocal(At + Ahead * 100.0) - ToLocal(At)).GetSafeNormal() | D) > 0.7;
	if (PlayerReset.DroveOn(Dt, Me->SpeedMps, bOnTrack))
	{
		Tell(*Me, TEXT("You are moving: reset cancelled"), 2.f);
		return;
	}
	const TArray<FOsdsResetCar> Others = ResetCars(*Me);
	if (!PlayerReset.Step(Dt, Me->S, Line.LengthM, Others)) return;
	const double Edge = InsideEdgeM();
	if (PlacePlayer(*Me, FOsdsSafeReset::ClearSpot(Me->S, Edge, Line.LengthM, Others), Edge, false)) Me->RejoinS = 0.0;
	else Tell(*Me, TEXT("No ground there yet: try again"), 3.f);
}

bool UOsdsRaceSubsystem::PutPlayerBackOnTrack()
{
	return AskPlayerReset();
}

void UOsdsRaceSubsystem::UpdateStandings()
{
	const double L = Line.LengthM;
	TArray<int32> Order;
	for (int32 i = 0; i < Racers.Num(); ++i) Order.Add(i);
	auto Progress = [this, L](const FRacer& R) { return R.Laps * L + R.S; };
	auto Entry = [&Progress](const FRacer& R)
	{
		OsdsRaceRules::FEntry E;
		E.Laps = R.Laps;
		E.ProgressM = Progress(R);
		E.FinishS = R.FinishS;
		return E;
	};
	// More laps first, then time at the flag, then distance (OsdsRaceRules::IsAhead).
	Order.StableSort([this, &Entry](int32 A, int32 B) { return OsdsRaceRules::IsAhead(Entry(Racers[A]), Entry(Racers[B]), bFlagOut); });
	// Under a caution or a red flag the order is the one at its start (NASCAR rule 8.5.3.3.2, INDYCAR 7.1.3.3, FIA B5.15.1 b),
	// and a race that ends under one is classified in it.
	const TArray<int32>& Frozen = Control.GetFrozenOrder();
	if (Frozen.Num() > 0 && (Control.IsNeutral() || Control.EndsUnderCaution()))
	{
		auto Rank = [&Frozen](const FRacer& R) { const int32 i = Frozen.IndexOfByKey(R.StartIndex); return i == INDEX_NONE ? 1000 : i; };
		Order.StableSort([this, &Rank](int32 A, int32 B) { return Rank(Racers[A]) < Rank(Racers[B]); });
	}
	Standings.Reset();
	PlayerPosition = 0;
	GapAheadS = GapBehindS = -1.0;
	for (int32 k = 0; k < Order.Num(); ++k)
	{
		const FRacer& R = Racers[Order[k]];
		FOsdsRaceStanding& S = Standings.AddDefaulted_GetRef();
		S.Name = R.Name;
		S.bPlayer = R.bPlayer;
		S.ProgressM = Progress(R);
		S.LapsDone = FMath::Clamp(R.Laps, 0, RaceLaps);
		S.FinishS = R.FinishS;
		S.BestLapS = R.BestLapS;
		S.Paint = R.Paint;
		S.LapsDown = Order.Num() > 0 ? FMath::Max(OsdsRaceRules::FinalLaps(Entry(Racers[Order[0]]), bFlagOut) - OsdsRaceRules::FinalLaps(Entry(R), bFlagOut), 0) : 0;
		if (R.bPlayer) PlayerPosition = k + 1;
	}
	TArray<double> Best;
	for (const FOsdsRaceStanding& S : Standings) Best.Add(S.BestLapS);
	const int32 Fastest = OsdsRaceRules::FastestLap(Best);
	if (Fastest != INDEX_NONE) Standings[Fastest].bFastestLap = true;
	const FRacer* MeR = Racers.FindByPredicate([](const FRacer& R) { return R.bPlayer; });
	if (PlayerPosition > 0 && MeR && MeR->FinishS == 0.0)
	{
		// A gap is time on the clock: since the car ahead was where the player is, and since the player
		// was where the car behind is. Short of the leading car's grid slot (road it never drove) it is
		// the time since that car pulled away, plus the run up to its slot at the chasing car's speed.
		auto GridGap = [this](const FRacer& Lead, double ChaserM, double ChaserMps)
		{
			const double Left = Lead.Trace.LeftStartAt();
			return (Left >= 0.0 ? FMath::Max(RaceClock - Left, 0.0) : 0.0) + FMath::Max(Lead.Trace.GetStartM() - ChaserM, 0.0) / FMath::Max(ChaserMps, 10.0);
		};
		const double MeM = Progress(*MeR);
		if (PlayerPosition > 1)
		{
			const FRacer& Ahead = Racers[Order[PlayerPosition - 2]];
			if (Ahead.FinishS == 0.0)
			{
				const double T = Ahead.Trace.TimeAt(MeM);
				GapAheadS = T >= 0.0 ? FMath::Max(RaceClock - T, 0.0) : GridGap(Ahead, MeM, MeR->SpeedMps);
			}
		}
		if (PlayerPosition < Order.Num())
		{
			const FRacer& Behind = Racers[Order[PlayerPosition]];
			const double T = MeR->Trace.TimeAt(Progress(Behind));
			GapBehindS = T >= 0.0 ? FMath::Max(RaceClock - T, 0.0) : GridGap(*MeR, Progress(Behind), Behind.SpeedMps);
		}
	}
}

void FOsdsRaceTrace::Note(double ProgressM, double ClockS)
{
	const int32 Step = FMath::Max(FMath::FloorToInt32((ProgressM - BaseM) / StepM), 0);
	if (Times.Num() == 0)
	{
		// Where it starts: nothing before this was ever driven.
		First = Step;
		StartM = ProgressM;
		Times.Init(-1.f, Step + 1);
		Times[Step] = float(ClockS);
		return;
	}
	const int32 Last = Times.Num() - 1;
	if (Step <= Last) return;
	if (Step - Last > 4000) return; // a jump of 100 km is a fault, not a drive
	const float T0 = Times[Last];
	Times.SetNumUninitialized(Step + 1);
	for (int32 i = Last + 1; i <= Step; ++i) Times[i] = float(FMath::Lerp(double(T0), ClockS, double(i - Last) / double(Step - Last)));
}

double FOsdsRaceTrace::TimeAt(double ProgressM) const
{
	const double F = (ProgressM - BaseM) / StepM;
	const int32 i = FMath::FloorToInt32(F);
	if (First == INDEX_NONE || i < First || i >= Times.Num()) return -1.0;
	if (i + 1 >= Times.Num()) return Times[i];
	return FMath::Lerp(double(Times[i]), double(Times[i + 1]), F - i);
}
