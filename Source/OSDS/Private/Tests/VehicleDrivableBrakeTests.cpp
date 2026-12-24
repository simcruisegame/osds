// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Tests/VehicleBenchWorld.h"
#include "Tests/VehicleBenches.h"
#include "HAL/IConsoleManager.h"
#include "Vehicle/CarDefinition.h"

IMPLEMENT_COMPLEX_AUTOMATION_TEST(FOsdsDrivableBrakeTest, "OSDS.Vehicle.DrivableBrakeInTurn",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

void FOsdsDrivableBrakeTest::GetTests(TArray<FString>& OutBeautifiedNames, TArray<FString>& OutTestCommands) const
{
	for (const TCHAR* Id : { TEXT("nb2001_lowered"), TEXT("mini15s"), TEXT("porsche992"), TEXT("carboncoupe"), TEXT("stockcar"), TEXT("nextgenstock"),
		TEXT("ovalcar"), TEXT("prototype"), TEXT("gt1"), TEXT("formulacar") })
	{
		OutBeautifiedNames.Add(Id);
		OutTestCommands.Add(Id);
	}
}

bool FOsdsDrivableBrakeTest::RunTest(const FString& Parameters)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, Parameters, Car)) return false;
	TestTrue(TEXT("Drivable car"), Car.bDrivable);

	const TArray<double> Pedals = { 0.30, 0.60 };
	const FOsdsLiftOffResult Result = OsdsRunBrakeInTurn(Car, OsdsShippingFixedStepS, Pedals, 0.5);
	TestTrue(TEXT("Brake-in-turn bench completed"), Result.bCompleted);
	if (!TestEqual(TEXT("Both pedal cases returned"), Result.Cases.Num(), Pedals.Num())) return false;

	for (int32 Index = 0; Index < Pedals.Num(); ++Index)
	{
		const FOsdsLiftOffCase& Trial = Result.Cases[Index];
		const FString Label = FString::Printf(TEXT("%s pedal %.0f%%"), *Parameters, Pedals[Index] * 100.0);
		TestTrue(Label + TEXT(" requested brake applied"), Trial.bBrake && Trial.BrakePedal == Pedals[Index]);
		if (!TestTrue(Label + TEXT(" established steady circle"), Trial.bSteady)) continue;

		// A fixed pedal can exceed combined grip. Record rotation without treating every spin
		// as a defect or assuming twice the pedal always gives more deceleration.
		const FString Line = FString::Printf(TEXT("DRIVABLEBRAKE %s steady %.3f g decel %.3f g peak sideslip %.2f deg spin %s"),
			*Label, Trial.SteadyLateralG, Trial.DecelG, Trial.PeakBetaDeg, Trial.bSpun ? TEXT("yes") : TEXT("no"));
		UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
		AddInfo(Line);
		TestTrue(Label + TEXT(" loses speed under braking"), FMath::IsFinite(Trial.DecelG) && Trial.DecelG > 0.0);
		TestTrue(Label + TEXT(" finite peak sideslip"), FMath::IsFinite(Trial.PeakBetaDeg));
		TestFalse(Label + TEXT(" reverse engaged at speed"), Trial.bReverseAtSpeed);
		// The race cars with a front share of their own (osds.Vehicle.RaceBrakes) must stay under control: with the 4.3 split
		// the GT car turned 23 degrees here at 60 % pedal.
		if (Car.RaceBrakeFrontShare > 0.0)
		{
			TestTrue(FString::Printf(TEXT("%s stays in line (%.1f deg)"), *Label, Trial.PeakBetaDeg), !Trial.bSpun && FMath::Abs(Trial.PeakBetaDeg) < 5.0);
		}
	}
	return true;
}

/** Hard braking in a hard bend, with the 4.4 brakes (osds.Vehicle.RaceBrakes 1) and now (2). */
IMPLEMENT_COMPLEX_AUTOMATION_TEST(FOsdsRaceBrakeBalanceTest, "OSDS.Vehicle.RaceBrakeBalance",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

void FOsdsRaceBrakeBalanceTest::GetTests(TArray<FString>& OutBeautifiedNames, TArray<FString>& OutTestCommands) const
{
	for (const TCHAR* Id : { TEXT("gt1"), TEXT("stockcar"), TEXT("nextgenstock"), TEXT("ovalcar"), TEXT("prototype"), TEXT("formulacar") })
	{
		OutBeautifiedNames.Add(Id);
		OutTestCommands.Add(Id);
	}
}

bool FOsdsRaceBrakeBalanceTest::RunTest(const FString& Parameters)
{
	IConsoleVariable* How = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Vehicle.RaceBrakes"));
	if (!TestNotNull(TEXT("osds.Vehicle.RaceBrakes"), How)) return false;
	const int32 Was = How->GetInt();
	ON_SCOPE_EXIT { How->Set(Was, ECVF_SetByCode); };
	const TArray<double> Pedals = { 0.45, 0.60, 0.75, 1.00 };
	int32 Spins[2] = { 0, 0 };
	double Worst[2] = { 0.0, 0.0 };
	for (int32 Now = 0; Now < 2; ++Now)
	{
		How->Set(Now + 1, ECVF_SetByCode);
		FOsdsCarDefinition Car;
		if (!OsdsLoadBenchCar(*this, Parameters, Car)) return false;
		const double Front = Car.FrontBrakeTorqueNm / (Car.FrontBrakeTorqueNm + Car.RearBrakeTorqueNm);
		for (const double G : { 0.5, 0.8 })
		{
			const FOsdsLiftOffResult Result = OsdsRunBrakeInTurn(Car, OsdsShippingFixedStepS, Pedals, G);
			for (const FOsdsLiftOffCase& C : Result.Cases)
			{
				if (!C.bSteady) continue;
				Spins[Now] += C.bSpun;
				Worst[Now] = FMath::Max(Worst[Now], FMath::Abs(C.PeakBetaDeg));
				AddInfo(FString::Printf(TEXT("RACEBRAKE %s %s front %.3f: %.1f g bend, pedal %.0f %%: %.2f g, %.1f deg%s, first lock %s"), *Parameters, Now ? TEXT("4.5") : TEXT("4.4"), Front,
					G, 100.0 * C.BrakePedal, C.DecelG, C.PeakBetaDeg, C.bSpun ? TEXT(", spun") : TEXT(""), C.FirstLockAxle < 0 ? TEXT("none") : C.FirstLockAxle == 0 ? TEXT("front") : TEXT("rear")));
			}
		}
	}
	AddInfo(FString::Printf(TEXT("RACEBRAKE %s: spins %d before, %d now; most sideslip %.1f and %.1f deg"), *Parameters, Spins[0], Spins[1], Worst[0], Worst[1]));
	TestEqual(TEXT("braking in a bend never spins it"), Spins[1], 0);
	return true;
}

#endif
