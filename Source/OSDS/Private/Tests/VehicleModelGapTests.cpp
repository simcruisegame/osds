// Copyright OSDS contributors. All Rights Reserved.

// The 4.3 car-model gaps (the car audit's list): fuel burn, cold carbon brakes, ride-height aero and
// the oval setup. Each bench drives straight on the flat pad at a set speed and reads the sim.

#include "Misc/AutomationTest.h"
#include "Tests/VehicleBenchWorld.h"
#include "Tests/VehicleBenches.h"
#include "Vehicle/OsdsTyreHeat.h"
#include "Vehicle/OsdsUnits.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"
#include <atomic>

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags ModelGapFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;
	constexpr double MphToMps = 0.44704;

	struct FStraightResult
	{
		bool bCompleted = false;
		double StartFuelKg = 0.0;
		double EndFuelKg = 0.0;
		double EndMassKg = 0.0;
		FVector3d StartComM = FVector3d::ZeroVector;
		FVector3d EndComM = FVector3d::ZeroVector;
		double LateralM = 0.0;
		double MinGain[2] = { 10.0, 10.0 };
		double MaxGain[2] = { 0.0, 0.0 };
		double StaticLoadN[4] = { 0.0, 0.0, 0.0, 0.0 };
		double EndSpeedMps = 0.0;
	};

	/** Settle 0.5 s (the static loads), then launch at SpeedMps and drive straight with the rack centred
	 *  for Seconds at Throttle (0: hold the speed). */
	struct FStraightDriver
	{
		double Dt = 1.0 / 360.0;
		double SpeedMps = 40.0;
		double Seconds = 5.0;
		double Throttle = 0.0;
		double T = 0.0;
		double SpeedI = 0.0;
		int32 State = 0;
		FVector3d Origin = FVector3d::ZeroVector;
		FVector3d Forward0 = FVector3d::UnitX();
		FStraightResult Result;
		std::atomic<bool> bDone{ false };

		void Step(FOsdsVehicleDriverContext& C)
		{
			if (bDone) return;
			T += Dt;
			const FOsdsCarDefinition& Car = C.Sim.GetCar();
			const FVector3d Forward = C.Body.Rotation.RotateVector(FVector3d::UnitX());
			const double Speed = C.Body.LinearVelocityMps.Dot(Forward);
			C.Controls.RackAngleRad = 0.0;
			if (State == 0)
			{
				C.Controls.Throttle = 0.0;
				C.Controls.Brake = 0.3;
				if (T >= 0.5)
				{
					for (int32 I = 0; I < 4; ++I) Result.StaticLoadN[I] = C.Sim.State.Wheels[I].LoadN;
					C.Body.LinearVelocityMps = Forward * SpeedMps;
					C.bBodyStateChanged = true;
					const double R = C.Sim.GetTireRadiusM();
					for (FOsdsWheelState& Wheel : C.Sim.State.Wheels) Wheel.AngularSpeedRadPerSecond = SpeedMps / R;
					int32 Gear = Car.ForwardGearRatios.Num() - 1;
					for (int32 G = 0; G < Car.ForwardGearRatios.Num(); ++G)
					{
						if (SpeedMps / R * Car.ForwardGearRatios[G] * Car.FinalDriveRatio * 60.0 / UE_DOUBLE_TWO_PI < 0.92 * Car.AutomaticUpshiftSpeedRpm)
						{
							Gear = G;
							break;
						}
					}
					C.Sim.State.Gear = Gear;
					C.Sim.State.EngineOmegaRadPerSecond = SpeedMps / R * Car.ForwardGearRatios[Gear] * Car.FinalDriveRatio;
					Origin = C.Body.PositionM;
					Forward0 = Forward;
					Result.StartFuelKg = C.Sim.State.FuelKg;
					Result.StartComM = C.Sim.GetCenterOfMassLocalM();
					State = 1;
					T = 0.0;
				}
				return;
			}
			C.Controls.Brake = 0.0;
			if (Throttle > 0.0)
			{
				C.Controls.Throttle = Throttle;
			}
			else
			{
				SpeedI = FMath::Clamp(SpeedI + (SpeedMps - Speed) * Dt * 0.3, 0.0, 0.9);
				C.Controls.Throttle = FMath::Clamp((SpeedMps - Speed) * 0.65 + SpeedI, 0.0, 1.0);
			}
			if (T > Seconds - 1.0)
			{
				for (int32 Axle = 0; Axle < 2; ++Axle)
				{
					Result.MinGain[Axle] = FMath::Min(Result.MinGain[Axle], C.Sim.State.AeroHeightGain[Axle]);
					Result.MaxGain[Axle] = FMath::Max(Result.MaxGain[Axle], C.Sim.State.AeroHeightGain[Axle]);
				}
			}
			if (T >= Seconds)
			{
				const FVector3d Right0 = FVector3d::UnitZ().Cross(Forward0).GetSafeNormal();
				Result.LateralM = (C.Body.PositionM - Origin).Dot(Right0);
				Result.EndFuelKg = C.Sim.State.FuelKg;
				Result.EndMassKg = C.Sim.GetMassKg();
				Result.EndComM = C.Sim.GetCenterOfMassLocalM();
				Result.EndSpeedMps = Speed;
				Result.bCompleted = true;
				bDone = true;
			}
		}
	};

	FStraightResult RunStraight(const FOsdsCarDefinition& Car, double SpeedMps, double Seconds, double Throttle = 0.0)
	{
		TSharedRef<FStraightDriver> Driver = MakeShared<FStraightDriver>();
		Driver->Dt = OsdsShippingFixedStepS;
		Driver->SpeedMps = SpeedMps;
		Driver->Seconds = Seconds;
		Driver->Throttle = Throttle;
		FOsdsVehicleBenchWorld World(OsdsShippingFixedStepS);
		if (!World.IsValid() || World.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.15), [Driver](FOsdsVehicleDriverContext& C) { Driver->Step(C); }) == nullptr)
		{
			return Driver->Result;
		}
		World.RunUntil([&Driver]() { return Driver->bDone.load(); }, Seconds + 5.0);
		return Driver->Result;
	}
}

// Fuel: 20 s flat out burns fuel at no more than the rule's 100 kg/h, the mass falls with it, and the
// centre of mass moves away from the tank.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsModelGapFuelBurn, "OSDS.Vehicle.ModelGap.FuelBurn.formulacar", ModelGapFlags)
bool FOsdsModelGapFuelBurn::RunTest(const FString&)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("formulacar"), Car)) return false;
	TestTrue(TEXT("the formula car carries fuel"), Car.FuelStartKg > 0.0);
	const FStraightResult R = RunStraight(Car, 30.0, 20.0, 1.0);
	const double Burned = R.StartFuelKg - R.EndFuelKg;
	const double ComMoveM = R.EndComM.X - R.StartComM.X;
	AddInfo(FString::Printf(TEXT("MODELGAP fuel formulacar: %.2f kg burned in 20 s flat out (rule cap %.2f kg), mass %.1f kg, centre moved %.1f mm, end %.0f mph"),
		Burned, Car.FuelFlowLimitKgPerH / 3600.0 * 20.0, R.EndMassKg, ComMoveM * 1000.0, R.EndSpeedMps / MphToMps));
	TestTrue(TEXT("bench completed"), R.bCompleted);
	TestTrue(TEXT("full throttle burns fuel"), Burned > 0.05);
	TestTrue(TEXT("never faster than the fuel-flow rule"), Car.FuelFlowLimitKgPerH <= 0.0 || Burned <= Car.FuelFlowLimitKgPerH / 3600.0 * 20.0 + 1.0e-6);
	TestTrue(TEXT("the mass follows the fuel"), FMath::IsNearlyEqual(R.EndMassKg, Car.MassKg - Car.FuelInMassKg + R.EndFuelKg, 1.0e-6));
	TestTrue(TEXT("the centre moves away from the tank"), Car.FuelTankXM == 0.0 || ComMoveM * Car.FuelTankXM < 0.0);
	return true;
}

// Cold carbon: a cold disc grips at the stated share, a working one fully.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsModelGapColdCarbon, "OSDS.Vehicle.ModelGap.ColdCarbon", ModelGapFlags)
bool FOsdsModelGapColdCarbon::RunTest(const FString&)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("formulacar"), Car)) return false;
	TestTrue(TEXT("carbon has a cold range"), Car.BrakeColdFullC > 20.0 && Car.BrakeColdScale < 1.0);
	TestTrue(TEXT("cold disc at its stated share"), FMath::IsNearlyEqual(OsdsTyreHeat::BrakeFadeScale(Car, 20.0), Car.BrakeColdScale, 1.0e-9));
	TestTrue(TEXT("working disc full"), FMath::IsNearlyEqual(OsdsTyreHeat::BrakeFadeScale(Car, Car.BrakeColdFullC + 50.0), 1.0, 1.0e-9));
	TestTrue(TEXT("the measured car's discs were working"), OsdsTyreHeat::Warm(Car).BrakeC >= Car.BrakeColdFullC);
	FOsdsCarDefinition Iron;
	TestTrue(TEXT("iron brakes have no cold range"), FMath::IsNearlyEqual(OsdsTyreHeat::BrakeFadeScale(Iron, 20.0), 1.0, 1.0e-9));
	return true;
}

// Ride-height aero: at 180 mph the car squats under its downforce, so the floor works harder (gain
// over 1), and it settles without porpoising (the gain steady over the last second).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsModelGapRideHeightAero, "OSDS.Vehicle.ModelGap.RideHeightAero.formulacar", ModelGapFlags)
bool FOsdsModelGapRideHeightAero::RunTest(const FString&)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("formulacar"), Car)) return false;
	TestTrue(TEXT("the formula car's floor is height-sensitive"), Car.AeroRideHeightM.Num() == 2 && Car.AeroRideHeightM[1] > 0.0);
	const FStraightResult R = RunStraight(Car, 180.0 * MphToMps, 5.0);
	AddInfo(FString::Printf(TEXT("MODELGAP ride-height aero formulacar at 180 mph: gain front %.3f-%.3f, rear %.3f-%.3f over the last second"),
		R.MinGain[0], R.MaxGain[0], R.MinGain[1], R.MaxGain[1]));
	TestTrue(TEXT("bench completed"), R.bCompleted);
	for (int32 Axle = 0; Axle < 2; ++Axle)
	{
		TestTrue(TEXT("squat adds downforce, inside the clamp"), R.MinGain[Axle] >= 1.0 && R.MaxGain[Axle] <= 1.6);
		TestTrue(TEXT("no porpoising: steady within 0.05"), R.MaxGain[Axle] - R.MinGain[Axle] < 0.05);
	}
	return true;
}

// Oval setup: stagger, left-turn camber and cross-weight make an oval car pull left on a straight,
// and the cross-weight (right front plus left rear) rises.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsModelGapOvalSetup, "OSDS.Vehicle.ModelGap.OvalSetup.stockcar", ModelGapFlags)
bool FOsdsModelGapOvalSetup::RunTest(const FString&)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("stockcar"), Car)) return false;
	TestTrue(TEXT("the stock car has an oval setup"), Car.HasOvalSetup());
	const FStraightResult Plain = RunStraight(Car, 40.0, 4.0);
	const FStraightResult Oval = RunStraight(Car.WithOvalSetup(), 40.0, 4.0);
	auto Cross = [](const FStraightResult& R)
	{
		const double Sum = R.StaticLoadN[0] + R.StaticLoadN[1] + R.StaticLoadN[2] + R.StaticLoadN[3];
		return Sum > 0.0 ? (R.StaticLoadN[1] + R.StaticLoadN[2]) / Sum : 0.0;
	};
	AddInfo(FString::Printf(TEXT("MODELGAP oval setup stockcar at 40 m/s, rack centred 4 s: drift %.2f m (plain %.2f m; + right), cross-weight %.1f %% (plain %.1f %%)"),
		Oval.LateralM, Plain.LateralM, 100.0 * Cross(Oval), 100.0 * Cross(Plain)));
	TestTrue(TEXT("both benches completed"), Plain.bCompleted && Oval.bCompleted);
	TestTrue(TEXT("the oval car pulls left"), Oval.LateralM < Plain.LateralM - 0.2);
	TestTrue(TEXT("the oval car's cross-weight is higher"), Cross(Oval) > Cross(Plain) + 0.005);
	return true;
}

#endif
