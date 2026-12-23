// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "HAL/CriticalSection.h"
#include "HAL/IConsoleManager.h"
#include "Misc/OutputDevice.h"
#include "Misc/OutputDeviceRedirector.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Misc/ScopeLock.h"
#include "Tests/VehicleBenchWorld.h"
#include "Tests/VehicleBenches.h"
#include "Vehicle/OsdsVehicle.h"

namespace
{
	/** Keeps the log's PHYSICSCARS lines. */
	class FPhysicsLineCatcher : public FOutputDevice
	{
	public:
		using FOutputDevice::Serialize;
		virtual void Serialize(const TCHAR* V, ELogVerbosity::Type Verbosity, const FName& Category) override
		{
			if (!FCString::Strstr(V, TEXT("PHYSICSCARS "))) return;
			FScopeLock Lock(&Guard);
			Lines.Emplace(V);
		}
		// Called at once, on the thread that logs.
		virtual bool CanBeUsedOnAnyThread() const override { return true; }
		virtual bool CanBeUsedOnMultipleThreads() const override { return true; }

		TArray<FString> GetLines()
		{
			FScopeLock Lock(&Guard);
			return Lines;
		}

	private:
		FCriticalSection Guard;
		TArray<FString> Lines;
	};
}

/**
 * The line that says what the physics cost in a race (PHYSICSCARS) is really logged, with physics= and models= in it:
 * a player's car and two others, on the same code the game runs. The first line comes 20 s in: the first 10 s only
 * take the cars' counts to begin from.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPhysicsLineTest, "OSDS.Vehicle.PhysicsLine", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsPhysicsLineTest::RunTest(const FString& Parameters)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("nb2001"), Car)) return false;
	FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0);
	if (!TestTrue(TEXT("bench world"), Bench.IsValid())) return false;
	// The player's car films its mirrors, which nobody sees here: this world is never drawn.
	IConsoleVariable* Mirrors = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Mirrors"));
	if (!TestNotNull(TEXT("osds.Mirrors"), Mirrors)) return false;
	const int32 MirrorsBefore = Mirrors->GetInt();
	Mirrors->Set(0, ECVF_SetByCode);
	ON_SCOPE_EXIT
	{
		Mirrors->Set(MirrorsBefore, ECVF_SetByCode);
	};
	const auto Parked = [](FOsdsVehicleDriverContext& C) { C.Controls = FOsdsVehicleControls(); };
	AOsdsVehicle* Mine = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.03), Parked);
	// Far apart: these two may run at the lower rate.
	AOsdsVehicle* Other = Bench.SpawnVehicle(Car, FVector3d(0.0, 200.0, 0.03), Parked);
	AOsdsVehicle* Third = Bench.SpawnVehicle(Car, FVector3d(0.0, 400.0, 0.03), Parked);
	APlayerController* Player = Bench.GetWorld()->SpawnActor<APlayerController>();
	if (!TestTrue(TEXT("cars and player"), Mine && Other && Third && Player && Player->PlayerState)) return false;
	// The player's car by its player state alone: no screen, no input.
	Player->SetActorTickEnabled(false);
	Mine->SetPlayerState(Player->PlayerState);
	if (!TestTrue(TEXT("the first car is the player's"), Mine->IsPlayerControlled() && !Other->IsPlayerControlled())) return false;

	FPhysicsLineCatcher Catcher;
	GLog->AddOutputDevice(&Catcher);
	ON_SCOPE_EXIT
	{
		GLog->RemoveOutputDevice(&Catcher);
	};
	Bench.RunUntil([&Catcher]() { return Catcher.GetLines().Num() > 0; }, 21.0);
	const TArray<FString> Lines = Catcher.GetLines();
	if (!TestTrue(TEXT("a PHYSICSCARS line within 21 s"), Lines.Num() > 0)) return false;
	AddInfo(Lines[0]);
	int32 Cars = 0;
	double Physics = 0.0, Models = 0.0;
	TestTrue(TEXT("cars="), FParse::Value(*Lines[0], TEXT("cars="), Cars));
	TestEqual(TEXT("all three cars counted"), Cars, 3);
	TestTrue(TEXT("far_now="), Lines[0].Contains(TEXT(" far_now=")));
	TestTrue(TEXT("physics= is there and over 0"), FParse::Value(*Lines[0], TEXT("physics="), Physics) && Physics > 0.0);
	TestTrue(TEXT("models= is there and over 0"), FParse::Value(*Lines[0], TEXT("models="), Models) && Models > 0.0);
	TestTrue(FString::Printf(TEXT("the cars' models are a part of the physics (%.3f of %.3f)"), Models, Physics), Models <= Physics);
	return true;
}

#endif
