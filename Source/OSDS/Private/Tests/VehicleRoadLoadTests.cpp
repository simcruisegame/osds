// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/IConsoleManager.h"
#include "Misc/ScopeExit.h"
#include "Tests/VehicleBenchWorld.h"
#include "Vehicle/CarDefinition.h"
#include "Vehicle/OsdsSurfaces.h"
#include "Vehicle/OsdsVehicleDynamics.h"
#include "Vehicle/OsdsVehicleSim.h"

namespace
{
	constexpr EAutomationTestFlags RoadLoadTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	/** A flat, dense asphalt road at Z = 0, or only its left half (the right wheels then hang in the air). */
	struct FRoadLoadGround
	{
		bool bLeftOnly = false;
		bool operator()(const FVector3d& StartM, const FVector3d& EndM, FOsdsGroundHit& OutHit) const
		{
			if (StartM.Z < 0.0 || EndM.Z > 0.0) return false;
			const double Along = StartM.Z / FMath::Max(StartM.Z - EndM.Z, 1.0e-9);
			OutHit.PointM = StartM + (EndM - StartM) * Along;
			if (bLeftOnly && OutHit.PointM.Y > 0.0) return false;
			OutHit.NormalM = FVector3d::UnitZ();
			OutHit.SurfaceType = static_cast<uint8>(EOsdsSurfaceType::DenseAsphalt);
			OutHit.SurfaceKind = static_cast<uint8>(OsdsSurfaces::FamilyOf(EOsdsSurfaceType::DenseAsphalt));
			return true;
		}
	};

	struct FHeld
	{
		/** The mean force against the motion over the last half second, and the tyres' load then (N). */
		double SlowingN = 0.0;
		double LoadN = 0.0;
	};

	/**
	 * Holds the car, foot off, at one speed and one height for a second and a half. At a steady speed the wheels' own
	 * inertia plays no part. Gear 0 is neutral. LowerM presses the body down, as downforce would.
	 */
	FHeld Hold(const FOsdsCarDefinition& Car, double SpeedMps, int32 Gear, double LowerM = 0.0, bool bLeftOnly = false)
	{
		FOsdsVehicleSim Sim;
		Sim.Initialize(Car);
		Sim.bSteeringAssist = false;
		Sim.ResetState();
		Sim.SetManual(true, 0.0);
		if (Gear > 0) Sim.SelectRatio(Gear);
		Sim.SetRolling(SpeedMps);
		if (Gear > 0)
		{
			Sim.State.EngineOmegaRadPerSecond = SpeedMps / Sim.GetTireRadiusM() * Car.ForwardGearRatios[Gear - 1] * Car.FinalDriveRatio;
			Sim.State.EngineRpm = Sim.State.EngineOmegaRadPerSecond * 60.0 / UE_DOUBLE_TWO_PI;
		}
		FRoadLoadGround Road;
		Road.bLeftOnly = bLeftOnly;
		FOsdsBodyForces Forces;
		const FOsdsVehicleControls Controls;
		FOsdsBodyState Body;
		Body.PositionM = -Sim.GetReferenceOriginLocalM() - FVector3d(0.0, 0.0, LowerM);
		Body.CenterOfMassM = Body.PositionM + Sim.GetCenterOfMassLocalM();
		Body.LinearVelocityMps = FVector3d(SpeedMps, 0.0, 0.0);
		constexpr int32 Steps = 540, From = 360;
		FHeld Out;
		for (int32 Step = 0; Step < Steps; ++Step)
		{
			Sim.Step(1.0 / 360.0, 1, Controls, Body, Road, Forces);
			if (Step < From) continue;
			Out.SlowingN += -Forces.ForceN.X / (Steps - From);
			for (const FOsdsWheelState& Wheel : Sim.State.Wheels) Out.LoadN += Wheel.LoadN / (Steps - From);
		}
		return Out;
	}

	/** The switch, or null after a test error. */
	IConsoleVariable* Switch(FAutomationTestBase& Test, const TCHAR* Name)
	{
		IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name);
		Test.TestNotNull(FString::Printf(TEXT("%s exists"), Name), Var);
		return Var;
	}
}

// The road load that the makers certified with the EPA (test car lists 2018 and 2020: A lbf, B lbf/mph, C lbf/mph2). In
// 4.3 the 911 rolled 23 % too freely at 100 km/h and the Mini 10 %, for want of the part that grows with speed.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoadLoadCertifiedTest, "OSDS.Vehicle.RoadLoad.Certified", RoadLoadTestFlags)
bool FOsdsRoadLoadCertifiedTest::RunTest(const FString& Parameters)
{
	struct FRow { const TCHAR* Car; double A, B, C, WeightLb; };
	// The test weights are worked back from rounded figures (estimate); they move the result by the rolling part only.
	static const FRow Rows[] = {
		{ TEXT("mini15s"), 26.7, 0.358, 0.0179, 3125.0 },
		{ TEXT("porsche992"), 47.21, 0.7236, 0.01415, 3875.0 },
		// EPA test car lists 2015 and 2016 (lab/cars/carboncoupe-research.md names the row); the weight is the listed equivalent test weight.
		{ TEXT("carboncoupe"), 37.63, 0.034, 0.01891, 2750.0 },
	};
	IConsoleVariable* Var = Switch(*this, TEXT("osds.Vehicle.RoadLoad"));
	if (!Var) return false;
	const int32 Before = Var->GetInt();
	ON_SCOPE_EXIT { Var->Set(Before, ECVF_SetByCode); };
	Var->Set(1, ECVF_SetByCode);
	for (const FRow& Row : Rows)
	{
		FOsdsCarDefinition Car;
		if (!OsdsLoadBenchCar(*this, Row.Car, Car)) return false;
		for (const double Kmh : { 50.0, 100.0 })
		{
			const double Mph = Kmh / 1.609344;
			const double RealN = (Row.A + Row.B * Mph + Row.C * Mph * Mph) * 4.4482216;
			const FHeld Held = Hold(Car, Kmh / 3.6, 0);
			// Ours at the weight the maker tested.
			const double OursN = Held.SlowingN + OsdsDynamics::RollingCoefficient(Car) * (Row.WeightLb * 0.45359237 * OsdsDynamics::GravityMps2 - Held.LoadN);
			AddInfo(FString::Printf(TEXT("ROADLOAD %s %.0f km/h in neutral: %.0f N, certified %.0f N"), Row.Car, Kmh, OursN, RealN));
			TestTrue(FString::Printf(TEXT("%s at %.0f km/h: within 6 %% of the certified road load"), Row.Car, Kmh), FMath::Abs(OursN / RealN - 1.0) < 0.06);
		}
	}
	return true;
}

// Off the pedal in gear the wheels turn the engine through the driveline, and its losses slow the car too. 4.3 took them
// off the engine's drag instead, so engine braking was the efficiency squared of what it should be (0.80 on the roadster).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsEngineBrakeLossesTest, "OSDS.Vehicle.RoadLoad.EngineBrake", RoadLoadTestFlags)
bool FOsdsEngineBrakeLossesTest::RunTest(const FString& Parameters)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("nb1999"), Car)) return false;
	IConsoleVariable* Var = Switch(*this, TEXT("osds.Vehicle.EngineBrakeLosses"));
	if (!Var) return false;
	const int32 Before = Var->GetInt();
	ON_SCOPE_EXIT { Var->Set(Before, ECVF_SetByCode); };
	const double Speed = 80.0 / 3.6;
	const double NeutralN = Hold(Car, Speed, 0).SlowingN;
	Var->Set(0, ECVF_SetByCode);
	const double OldN = Hold(Car, Speed, 3).SlowingN - NeutralN;
	Var->Set(1, ECVF_SetByCode);
	const double NewN = Hold(Car, Speed, 3).SlowingN - NeutralN;
	// The engine's drag at the wheel, from the car file alone.
	const double Ratio = Car.ForwardGearRatios[2] * Car.FinalDriveRatio;
	FOsdsVehicleSim Sim;
	Sim.Initialize(Car);
	const double WheelR = Sim.GetTireRadiusM();
	const double Rpm = Speed / WheelR * Ratio * 60.0 / UE_DOUBLE_TWO_PI;
	const double DragNm = Car.EngineFrictionTorqueNm + Car.EngineFrictionTorqueNmPerRpm * Rpm + Car.EnginePumpingTorqueNm + Car.EnginePumpingTorqueNmPerRpm * Rpm;
	const double WantN = DragNm * Ratio / WheelR / Car.DrivelineEfficiencyFraction;
	AddInfo(FString::Printf(TEXT("ENGINEBRAKE nb1999, 3rd at 80 km/h (%.0f rpm): %.0f N as in 4.3, %.0f N now, %.0f N from the engine's drag"), Rpm, OldN, NewN, WantN));
	TestTrue(TEXT("within 5 % of the engine's drag plus the driveline's losses"), FMath::Abs(NewN / WantN - 1.0) < 0.05);
	const double Squared = Car.DrivelineEfficiencyFraction * Car.DrivelineEfficiencyFraction;
	TestTrue(TEXT("off: 4.3's engine braking"), FMath::Abs(OldN / (WantN * Squared) - 1.0) < 0.05);
	return true;
}

// Rolling resistance is the tyres' load times a coefficient. 4.3 used the car's weight whatever the tyres carried.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRollingByLoadTest, "OSDS.Vehicle.RoadLoad.ByLoad", RoadLoadTestFlags)
bool FOsdsRollingByLoadTest::RunTest(const FString& Parameters)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("nb1999"), Car)) return false;
	IConsoleVariable* Var = Switch(*this, TEXT("osds.Vehicle.RollingByLoad"));
	if (!Var) return false;
	const int32 Before = Var->GetInt();
	ON_SCOPE_EXIT { Var->Set(Before, ECVF_SetByCode); };
	Var->Set(1, ECVF_SetByCode);
	const FHeld Plain = Hold(Car, 10.0, 0);
	const FHeld Pressed = Hold(Car, 10.0, 0, 0.02);
	const FHeld Half = Hold(Car, 10.0, 0, 0.0, true);
	const double Crr = OsdsDynamics::RollingCoefficient(Car);
	AddInfo(FString::Printf(TEXT("ROLLING nb1999 at 10 m/s: %.1f N on %.0f N of load; pressed down 20 mm %.1f N on %.0f N; two wheels off the road %.1f N on %.0f N"),
		Plain.SlowingN, Plain.LoadN, Pressed.SlowingN, Pressed.LoadN, Half.SlowingN, Half.LoadN));
	if (!TestTrue(TEXT("20 mm lower puts more load on the tyres"), Pressed.LoadN > 1.1 * Plain.LoadN)) return false;
	TestEqual(TEXT("more load, more rolling resistance (N)"), Pressed.SlowingN - Plain.SlowingN, Crr * (Pressed.LoadN - Plain.LoadN), 3.0);
	TestEqual(TEXT("wheels in the air roll against nothing (N)"), Plain.SlowingN - Half.SlowingN, Crr * (Plain.LoadN - Half.LoadN), 3.0);
	return true;
}

#endif
