// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Async/TaskGraphInterfaces.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Tests/VehicleBenchWorld.h"
#include "Tests/VehicleBenches.h"
#include "World/OsdsTraffic.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldSubsystem.h"

/**
 * Traffic deadlock soak: 40 cars drive the bundled Miami Beach streets for four minutes
 * of game time with no player in the way. Before the gridlock rules, a ring of cars at a
 * junction (each waiting for the next) stood for good within minutes, with a queue behind
 * it; with them, no car may stand longer than 40 s (a long red-free wait at a stop is
 * seconds, a queue behind a car that stands for good turns off after 25 s).
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTrafficSoakTest, "OSDS.World.TrafficSoak",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsTrafficSoakTest::RunTest(const FString& Parameters)
{
	FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 0.5, false);
	if (!TestTrue(TEXT("bench world"), Bench.IsValid()))
	{
		return false;
	}
	AOsdsWorldStreamer* Streamer = Bench.GetWorld()->SpawnActor<AOsdsWorldStreamer>();
	Streamer->bUseHelper = false;
	Streamer->StartAt(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat, TEXT("traffic soak"));
	const FVector Start = Streamer->GetFrame().LonLatToWorldCm(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat);
	const double Began = FPlatformTime::Seconds();
	Bench.RunUntil([&]()
	{
		FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
		FPlatformProcess::Sleep(0.002f);
		return Streamer->AreTilesReadyAround(Start, 1) || FPlatformTime::Seconds() - Began > 240.0;
	}, 1.0e6);
	if (!TestTrue(TEXT("the start tiles stream"), Streamer->AreTilesReadyAround(Start, 1)))
	{
		return false;
	}

	IConsoleVariable* CarsVar = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Traffic.Cars"));
	IConsoleVariable* SoundVar = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Traffic.Sound"));
	const int32 OldCars = CarsVar ? CarsVar->GetInt() : 20;
	const int32 OldSound = SoundVar ? SoundVar->GetInt() : 1;
	if (CarsVar) CarsVar->Set(40, ECVF_SetByCode);
	if (SoundVar) SoundVar->Set(0, ECVF_SetByCode);

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AOsdsTraffic* Traffic = Bench.GetWorld()->SpawnActor<AOsdsTraffic>(Params);
	Traffic->Streamer = Streamer;
	Traffic->bTestFocus = true;
	Traffic->TestFocusCm = Start;

	// A car's body turns only as fast as its wheels take it round: no tighter than 4 m radius (a car's
	// smallest is about 5.5 m, estimate), and never while it stands.
	struct FSeen { FVector At; double Yaw; };
	TMap<TWeakObjectPtr<AOsdsTrafficCar>, FSeen> Seen;
	int64 Moves = 0, Spins = 0;
	double WorstDeg = 0.0, WorstDistM = 0.0;
	int32 WorstStuck = 0, WrongWay = 0;
	int32 MaxCars = 0;
	double Clock = 0.0;
	bool bPlaced = false;
	int32 NearAfterPlace = -1;
	Bench.RunUntil([&]()
	{
		Clock += 1.0 / 60.0;
		MaxCars = FMath::Max(MaxCars, Traffic->NumCars());
		WrongWay = FMath::Max(WrongWay, Traffic->CountWrongWay());
		for (TActorIterator<AOsdsTrafficCar> It(Bench.GetWorld()); It; ++It)
		{
			const FVector At = It->GetActorLocation();
			const double Yaw = It->GetActorRotation().Yaw;
			if (const FSeen* Was = Seen.Find(*It))
			{
				const double DistM = FVector::Dist2D(At, Was->At) / 100.0, Deg = FMath::Abs(FRotator::NormalizeAxis(Yaw - Was->Yaw));
				++Moves;
				if (Deg > FMath::RadiansToDegrees(DistM / 4.0) + 0.3)
				{
					++Spins;
					if (Deg > 3.0 || Spins % 40 == 1)
					{
						UE_LOG(LogTemp, Display, TEXT("SPIN t %.2f %s %.1f deg in %.2f m, v %.1f, turning %d (%.1f of %.1f m, min radius %.1f), lane change %.1f of %.1f m, blend %.1f deg, ribbon %d of %d_%d S %.1f dir %d lane %d"),
							Clock, *It->GetName(), Deg, DistM, It->Speed, It->bTurning ? 1 : 0, It->TurnM, It->Turn.LengthM, It->Turn.MinRadiusM, It->LaneTravelM, It->LaneLengthM, It->BlendYawDeg,
							It->Ribbon, It->Tile.X, It->Tile.Y, It->S, It->Dir, It->Lane);
					}
					if (Deg > WorstDeg) { WorstDeg = Deg; WorstDistM = DistM; }
				}
			}
			Seen.Add(*It, { At, Yaw });
		}
		// At 120 s the "player" is placed right where a traffic car stands (a new start or
		// Drive here): a frame later no car may stand within 15 m of it.
		if (!bPlaced && Clock > 120.0)
		{
			for (TActorIterator<AOsdsTrafficCar> It(Bench.GetWorld()); It; ++It)
			{
				Traffic->TestFocusCm = It->GetActorLocation() + FVector(150.0, 0.0, 0.0);
				bPlaced = true;
				break;
			}
		}
		else if (bPlaced && NearAfterPlace < 0)
		{
			NearAfterPlace = 0;
			for (TActorIterator<AOsdsTrafficCar> It(Bench.GetWorld()); It; ++It)
			{
				NearAfterPlace += FVector::Dist(It->GetActorLocation(), Traffic->TestFocusCm) < 1500.0 ? 1 : 0;
			}
		}
		if (Clock > 60.0)
		{
			WorstStuck = FMath::Max(WorstStuck, Traffic->CountStuckCars(40.0));
		}
		return Clock >= 240.0;
	}, 260.0);

	if (CarsVar) CarsVar->Set(OldCars, ECVF_SetByCode);
	if (SoundVar) SoundVar->Set(OldSound, ECVF_SetByCode);
	AddInfo(FString::Printf(TEXT("TRAFFIC soak: up to %d cars over 240 s; most standing over 40 s at once: %d; %d left a standing queue"),
		MaxCars, WorstStuck, Traffic->GetQueueGiveUps()));
	AddInfo(FString::Printf(TEXT("TRAFFIC turning: %lld of %lld car-frames turned tighter than a car can; worst %.1f deg in %.2f m"), Spins, Moves, WorstDeg, WorstDistM));
	TestTrue(TEXT("cars are driven round, not spun (under 1 car-frame in 10,000)"), Moves > 0 && Spins * 10000 < Moves);
	TestEqual(TEXT("no car drives a one-way road the wrong way"), WrongWay, 0);
	TestTrue(TEXT("traffic runs (at least 20 cars)"), MaxCars >= 20);
	AddInfo(FString::Printf(TEXT("TRAFFIC placement: %d cars cleared, %d within 15 m a frame later"), Traffic->GetPlacementClears(), NearAfterPlace));
	TestTrue(TEXT("placing the player on a traffic car clears it"), bPlaced && Traffic->GetPlacementClears() >= 1);
	TestEqual(TEXT("no traffic car within 15 m of a newly placed player"), NearAfterPlace, 0);
	TestEqual(TEXT("no car stands for more than 40 s (no gridlock)"), WorstStuck, 0);
	return true;
}

#endif
