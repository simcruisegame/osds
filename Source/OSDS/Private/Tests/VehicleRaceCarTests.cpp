// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/IConsoleManager.h"
#include "Misc/ScopeExit.h"
#include "Tests/VehicleBenchWorld.h"
#include "Vehicle/CarDefinition.h"
#include "Vehicle/OsdsSlipstream.h"
#include "Vehicle/OsdsVehicleDynamics.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleSim.h"

#include <atomic>

namespace
{
	constexpr EAutomationTestFlags RaceCarTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	/** A flat dry road at Z = 0 that remembers how wide a tread asked for it, front and rear. */
	struct FRaceCarGround
	{
		mutable double WidestM[2] = { 0.0, 0.0 };
		bool operator()(const FVector3d& StartM, const FVector3d& EndM, FOsdsGroundHit& OutHit) const
		{
			if (StartM.Z < 0.0 || EndM.Z > 0.0) return false;
			OutHit.PointM = StartM + (EndM - StartM) * (StartM.Z / FMath::Max(StartM.Z - EndM.Z, 1.0e-9));
			OutHit.NormalM = FVector3d::UnitZ();
			double& Widest = WidestM[StartM.X > 0.0 ? 0 : 1];
			Widest = FMath::Max(Widest, OutHit.FootprintM);
			return true;
		}
	};

	struct FRaceCarHold
	{
		double SpeedMps = 60.0;
		/** The car slides this many degrees to its right. */
		double SlideDeg = 0.0;
		/** The body leans this many degrees to its right. */
		double RollDeg = 0.0;
		double SideDraftM2 = 0.0;
	};

	struct FRaceCarHeld
	{
		FOsdsBodyForces Forces;
		FOsdsVehicleSimState State;
		double WidestM[2] = { 0.0, 0.0 };
	};

	/** Holds the body still in one attitude at one speed, foot off and in neutral, for a second, and gives the last step. */
	FRaceCarHeld Hold(const FOsdsCarDefinition& Car, const FRaceCarHold& How)
	{
		FOsdsVehicleSim Sim;
		Sim.Initialize(Car);
		Sim.bSteeringAssist = false;
		Sim.ResetState();
		Sim.SetManual(true, 0.0);
		Sim.SetRolling(How.SpeedMps);
		Sim.SideDraftM2 = How.SideDraftM2;
		FRaceCarGround Road;
		FRaceCarHeld Out;
		const FOsdsVehicleControls Controls;
		FOsdsBodyState Body;
		Body.PositionM = -Sim.GetReferenceOriginLocalM();
		// Turned about its length: its up axis goes to its right side.
		Body.Rotation = FQuat4d(FVector3d::UnitX(), -FMath::DegreesToRadians(How.RollDeg));
		if (Body.Rotation.RotateVector(FVector3d::UnitZ()).Y * How.RollDeg < 0.0) Body.Rotation = Body.Rotation.Inverse();
		Body.CenterOfMassM = Body.PositionM + Sim.GetCenterOfMassLocalM();
		const double Slide = FMath::DegreesToRadians(How.SlideDeg);
		Body.LinearVelocityMps = FVector3d(FMath::Cos(Slide), FMath::Sin(Slide), 0.0) * How.SpeedMps;
		for (int32 Step = 0; Step < 360; ++Step) Sim.Step(1.0 / 360.0, 1, Controls, Body, Road, Out.Forces);
		Out.State = Sim.State;
		Out.WidestM[0] = Road.WidestM[0];
		Out.WidestM[1] = Road.WidestM[1];
		return Out;
	}

	/**
	 * A driver who catches a slide: the car runs at 45 m/s with its tail out by so many degrees and still turning. He sees
	 * it 0.15 s late, steers into it at up to 40 deg of road wheel a second and holds a quarter throttle.
	 */
	struct FSlideDriver
	{
		double TailOutDeg = 8.0;
		double Dt = 1.0 / 360.0;
		double T = 0.0;
		double RackDeg = 0.0;
		bool bSliding = false;
		TArray<double> Seen;
		double WorstDeg = 0.0;
		/** When the slip angle was last over 2 deg (s after the start). */
		double CaughtS = 0.0;
		std::atomic<bool> bDone{ false };

		void Step(FOsdsVehicleDriverContext& C)
		{
			C.Controls = FOsdsVehicleControls();
			if (bDone) return;
			T += Dt;
			C.Controls.bDirectRack = true;
			const FVector3d Forward = C.Body.Rotation.RotateVector(FVector3d::UnitX());
			const FVector3d Right = C.Body.Rotation.RotateVector(FVector3d::UnitY());
			if (!bSliding)
			{
				if (T < 1.0) return;
				const FOsdsCarDefinition& Car = C.Sim.GetCar();
				const double Slide = FMath::DegreesToRadians(TailOutDeg);
				constexpr double SpeedMps = 45.0;
				// The tail is out to the left: the car travels to the left of its nose and turns right.
				C.Body.LinearVelocityMps = (Forward * FMath::Cos(Slide) - Right * FMath::Sin(Slide)) * SpeedMps;
				C.Body.AngularVelocityRadPerSecond = FVector3d(0.0, 0.0, FMath::DegreesToRadians(15.0));
				C.bBodyStateChanged = true;
				int32 Gear = 0;
				while (Gear + 1 < Car.ForwardGearRatios.Num() &&
					SpeedMps / C.Sim.GetTireRadiusM() * Car.ForwardGearRatios[Gear] * Car.FinalDriveRatio * 60.0 / UE_DOUBLE_TWO_PI > 0.85 * Car.AutomaticUpshiftSpeedRpm) ++Gear;
				for (FOsdsWheelState& Wheel : C.Sim.State.Wheels) Wheel.AngularSpeedRadPerSecond = SpeedMps / C.Sim.GetTireRadiusM();
				C.Sim.State.Gear = Gear;
				C.Sim.State.EngineOmegaRadPerSecond = SpeedMps / C.Sim.GetTireRadiusM() * Car.ForwardGearRatios[Gear] * Car.FinalDriveRatio;
				C.Sim.State.EngineRpm = C.Sim.State.EngineOmegaRadPerSecond * 60.0 / UE_DOUBLE_TWO_PI;
				bSliding = true;
				T = 0.0;
				return;
			}
			const double Beta = FMath::RadiansToDegrees(FMath::Atan2(C.Body.LinearVelocityMps.Dot(Right), FMath::Max(FMath::Abs(C.Body.LinearVelocityMps.Dot(Forward)), 0.5)));
			WorstDeg = FMath::Max(WorstDeg, FMath::Abs(Beta));
			if (FMath::Abs(Beta) > 2.0) CaughtS = T;
			Seen.Add(0.8 * Beta - 0.05 * FMath::RadiansToDegrees(C.Body.AngularVelocityRadPerSecond.Z));
			const double Want = FMath::Clamp(Seen[FMath::Max(Seen.Num() - 55, 0)], -20.0, 20.0);
			RackDeg += FMath::Clamp((T < 0.15 ? 0.0 : Want) - RackDeg, -40.0 * Dt, 40.0 * Dt);
			C.Controls.RackAngleRad = FMath::DegreesToRadians(RackDeg);
			C.Controls.Throttle = 0.25;
			if (T > 4.0 || WorstDeg > 60.0) bDone = true;
		}
	};

	/** The worst slip angle (deg) and when it was caught (s). */
	TPair<double, double> CatchSlide(const FOsdsCarDefinition& Car, double TailOutDeg)
	{
		FOsdsVehicleBenchWorld World(1.0 / 360.0);
		const TSharedRef<FSlideDriver> Driver = MakeShared<FSlideDriver>();
		Driver->TailOutDeg = TailOutDeg;
		World.SpawnVehicle(Car, FVector3d::ZeroVector, [Driver](FOsdsVehicleDriverContext& C) { Driver->Step(C); });
		World.RunUntil([Driver]() { return Driver->bDone.load(); }, 8.0);
		return TPair<double, double>(Driver->WorstDeg, Driver->CaughtS);
	}

	/** The switch, or null after a test error. */
	IConsoleVariable* RaceCarSwitch(FAutomationTestBase& Test, const TCHAR* Name)
	{
		IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name);
		Test.TestNotNull(FString::Printf(TEXT("%s exists"), Name), Var);
		return Var;
	}
}

// A coastdown in neutral holds the gears' spin losses, and driveline_efficiency held them again: from the certified road
// load on, the 2015 hatchback and the 911 were 0.15 s late to 60 mph and the hatchback 7 mph short of its top speed.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceCarLossesOnceTest, "OSDS.Vehicle.RaceCars.LossesOnce", RaceCarTestFlags)
bool FOsdsRaceCarLossesOnceTest::RunTest(const FString& Parameters)
{
	IConsoleVariable* Var = RaceCarSwitch(*this, TEXT("osds.Vehicle.RoadLoad"));
	if (!Var) return false;
	const int32 Was = Var->GetInt();
	ON_SCOPE_EXIT { Var->Set(Was); };
	FOsdsCarDefinition Car;
	Car.DrivelineEfficiencyFraction = 0.9;
	Car.RoadLoadNPerMps = 2.0;
	Var->Set(1);
	TestTrue(TEXT("a certified car's drive loses the gears' load part alone"), FMath::IsNearlyEqual(OsdsDynamics::DrivelineGain(Car, false), 0.95, 1.0e-9));
	Var->Set(0);
	TestTrue(TEXT("switched off it is as in 4.3"), FMath::IsNearlyEqual(OsdsDynamics::DrivelineGain(Car, false), 0.9, 1.0e-9));
	Var->Set(1);
	Car.RoadLoadNPerMps = 0.0;
	TestTrue(TEXT("a car with no certified road load is untouched"), FMath::IsNearlyEqual(OsdsDynamics::DrivelineGain(Car, false), 0.9, 1.0e-9));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceCarBodyAirTest, "OSDS.Vehicle.RaceCars.BodyAir", RaceCarTestFlags)
bool FOsdsRaceCarBodyAirTest::RunTest(const FString& Parameters)
{
	IConsoleVariable* Var = RaceCarSwitch(*this, TEXT("osds.Vehicle.BodyAir"));
	if (!Var) return false;
	const int32 Was = Var->GetInt();
	ON_SCOPE_EXIT { Var->Set(Was); };
	for (const TCHAR* Id : { TEXT("stockcar"), TEXT("nextgenstock"), TEXT("ovalcar"), TEXT("prototype"), TEXT("gt1"), TEXT("formulacar") })
	{
		FOsdsCarDefinition Car;
		if (!OsdsLoadBenchCar(*this, Id, Car)) continue;
		Var->Set(1);
		const FRaceCarHeld On = Hold(Car, FRaceCarHold()), Slides = Hold(Car, { 60.0, 5.0 });
		Var->Set(0);
		const FRaceCarHeld Off = Hold(Car, FRaceCarHold()), SlidesOff = Hold(Car, { 60.0, 5.0 });
		// Nose up is a negative turn about the car's right axis.
		const double NoseUpNm = Off.Forces.TorqueNm.Y - On.Forces.TorqueNm.Y;
		const double WantedNm = On.Forces.DragN.Size() * (Car.DragHeightM - Car.CenterOfGravityHeightM);
		TestTrue(FString::Printf(TEXT("%s: the drag lifts the nose by its height over the centre of mass (%.0f of %.0f N m)"), Id, NoseUpNm, WantedNm),
			WantedNm > 50.0 && FMath::IsNearlyEqual(NoseUpNm, WantedNm, 1.0));
		const double PushN = Slides.Forces.ForceN.Y - SlidesOff.Forces.ForceN.Y;
		TestTrue(FString::Printf(TEXT("%s: sliding right at 5 deg and 134 mph the air pushes it left (%.0f N)"), Id, PushN), PushN < -300.0 && PushN > -2000.0);
		// The nose must turn right, into the slide.
		const double TurnNm = Slides.Forces.TorqueNm.Z - SlidesOff.Forces.TorqueNm.Z;
		TestTrue(FString::Printf(TEXT("%s: and turns its nose into the slide (%.0f N m)"), Id, TurnNm), TurnNm > 20.0);
		TestTrue(FString::Printf(TEXT("%s: driven straight nothing pushes it"), Id), FMath::Abs(On.State.SideAirN) < 1.0e-6);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceCarSolidAxleTest, "OSDS.Vehicle.RaceCars.SolidAxle", RaceCarTestFlags)
bool FOsdsRaceCarSolidAxleTest::RunTest(const FString& Parameters)
{
	IConsoleVariable* Var = RaceCarSwitch(*this, TEXT("osds.Vehicle.SolidAxle"));
	if (!Var) return false;
	const int32 Was = Var->GetInt();
	ON_SCOPE_EXIT { Var->Set(Was); };
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("stockcar"), Car)) return false;
	TestTrue(TEXT("the stock car has a solid rear axle"), Car.bSolidRearAxle);
	// The side push of the rear tyres' lean, over their load, with the body upright and leaning 2 deg.
	auto Lean = [&Car](double RollDeg, int32 Wheel)
	{
		const FRaceCarHeld Held = Hold(Car, { 40.0, 0.0, RollDeg });
		return Held.State.Wheels[Wheel].LateralForceN / FMath::Max(Held.State.Wheels[Wheel].LoadN, 1.0);
	};
	for (int32 Wheel = 2; Wheel < 4; ++Wheel)
	{
		Var->Set(1);
		const double On = FMath::Abs(Lean(2.0, Wheel) - Lean(0.0, Wheel));
		Var->Set(0);
		const double Off = FMath::Abs(Lean(2.0, Wheel) - Lean(0.0, Wheel));
		TestTrue(FString::Printf(TEXT("rear tyre %d stays upright as the body leans (%.4f against %.4f of its load)"), Wheel, On, Off), Off > 0.01 && On < 0.15 * Off);
	}

	// Pulling away in first, the propeller shaft presses the left rear down and lifts the right one.
	auto Pull = [&Car]()
	{
		FOsdsVehicleSim Sim;
		Sim.Initialize(Car);
		Sim.ResetState();
		Sim.SetRolling(10.0);
		FRaceCarGround Road;
		FOsdsBodyForces Forces;
		FOsdsVehicleControls Controls;
		Controls.Throttle = 1.0;
		FOsdsBodyState Body;
		Body.PositionM = -Sim.GetReferenceOriginLocalM();
		Body.CenterOfMassM = Body.PositionM + Sim.GetCenterOfMassLocalM();
		Body.LinearVelocityMps = FVector3d(10.0, 0.0, 0.0);
		for (int32 Step = 0; Step < 60; ++Step) Sim.Step(1.0 / 360.0, 1, Controls, Body, Road, Forces);
		return Sim.State;
	};
	Var->Set(1);
	const FOsdsVehicleSimState On = Pull();
	Var->Set(0);
	const FOsdsVehicleSimState Off = Pull();
	const double Moved = On.Wheels[2].LoadN - On.Wheels[3].LoadN;
	TestTrue(FString::Printf(TEXT("under power the left rear carries more (%.0f N)"), Moved), Moved > 400.0 && Moved < 4000.0);
	TestTrue(FString::Printf(TEXT("and the right front as much more than the left front (%.0f of %.0f N)"), On.Wheels[1].LoadN - On.Wheels[0].LoadN, Moved), FMath::IsNearlyEqual(On.Wheels[1].LoadN - On.Wheels[0].LoadN, Moved, 60.0));
	TestTrue(TEXT("switched off both rear tyres carry the same"), FMath::Abs(Off.Wheels[2].LoadN - Off.Wheels[3].LoadN) < 1.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceCarLinksTest, "OSDS.Vehicle.RaceCars.Links", RaceCarTestFlags)
bool FOsdsRaceCarLinksTest::RunTest(const FString& Parameters)
{
	IConsoleVariable* Var = RaceCarSwitch(*this, TEXT("osds.Vehicle.RaceLinks"));
	if (!Var) return false;
	const int32 Was = Var->GetInt();
	ON_SCOPE_EXIT { Var->Set(Was); };
	for (const TCHAR* Id : { TEXT("nextgenstock"), TEXT("ovalcar"), TEXT("prototype"), TEXT("gt1"), TEXT("formulacar") })
	{
		FOsdsCarDefinition Car;
		if (!OsdsLoadBenchCar(*this, Id, Car)) continue;
		// Held level and sliding right the springs are even left to right: what moves load is the links.
		Var->Set(1);
		const FRaceCarHeld On = Hold(Car, { 40.0, 3.0 });
		Var->Set(0);
		const FRaceCarHeld Off = Hold(Car, { 40.0, 3.0 });
		for (int32 Axle = 0; Axle < 2; ++Axle)
		{
			const double Moved = FMath::Abs(On.State.Wheels[2 * Axle].LoadN - On.State.Wheels[2 * Axle + 1].LoadN);
			const double Before = FMath::Abs(Off.State.Wheels[2 * Axle].LoadN - Off.State.Wheels[2 * Axle + 1].LoadN);
			TestTrue(FString::Printf(TEXT("%s axle %d: the links carry part of the corner at once (%.0f N, off %.0f N)"), Id, Axle, Moved, Before), Moved > 50.0 && Before < 1.0);
		}
		TestTrue(FString::Printf(TEXT("%s: the rear roll centre is over the front one"), Id), Car.RaceRollCentreHeightMByAxle.Num() == 2 && Car.RaceRollCentreHeightMByAxle[1] > Car.RaceRollCentreHeightMByAxle[0]);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceCarTyreWidthsTest, "OSDS.Vehicle.RaceCars.TyreWidths", RaceCarTestFlags)
bool FOsdsRaceCarTyreWidthsTest::RunTest(const FString& Parameters)
{
	IConsoleVariable* Var = RaceCarSwitch(*this, TEXT("osds.Vehicle.AxleTyres"));
	if (!Var) return false;
	const int32 Was = Var->GetInt();
	ON_SCOPE_EXIT { Var->Set(Was); };
	struct FRow { const TCHAR* Id; double FrontM, RearM; };
	for (const FRow& Row : { FRow{ TEXT("formulacar"), 0.305, 0.405 }, FRow{ TEXT("ovalcar"), 0.254, 0.368 }, FRow{ TEXT("porsche992"), 0.245, 0.305 } })
	{
		FOsdsCarDefinition Car;
		if (!OsdsLoadBenchCar(*this, Row.Id, Car)) continue;
		Var->Set(1);
		TestTrue(FString::Printf(TEXT("%s has its published widths"), Row.Id), OsdsDynamics::TyreWidthM(Car, 0) == Row.FrontM && OsdsDynamics::TyreWidthM(Car, 1) == Row.RearM);
		const FRaceCarHeld On = Hold(Car, FRaceCarHold());
		TestTrue(FString::Printf(TEXT("%s: the road is felt over each tyre's own width"), Row.Id), FMath::IsNearlyEqual(On.WidestM[1] / On.WidestM[0], Row.RearM / Row.FrontM, 1.0e-6));
		Var->Set(0);
		const FRaceCarHeld Off = Hold(Car, FRaceCarHold());
		TestTrue(FString::Printf(TEXT("%s: switched off all four are one width"), Row.Id), FMath::IsNearlyEqual(Off.WidestM[0], Off.WidestM[1], 1.0e-9));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceCarSlideCatchTest, "OSDS.Vehicle.RaceCars.SlideCatch", RaceCarTestFlags)
bool FOsdsRaceCarSlideCatchTest::RunTest(const FString& Parameters)
{
	IConsoleVariable* Var = RaceCarSwitch(*this, TEXT("osds.Vehicle.BodyAir"));
	if (!Var) return false;
	const int32 Was = Var->GetInt();
	ON_SCOPE_EXIT { Var->Set(Was); };
	double WithS = 0.0, WithoutS = 0.0;
	for (const TCHAR* Id : { TEXT("stockcar"), TEXT("nextgenstock"), TEXT("ovalcar"), TEXT("prototype"), TEXT("gt1"), TEXT("formulacar") })
	{
		FOsdsCarDefinition Car;
		if (!OsdsLoadBenchCar(*this, Id, Car)) continue;
		Var->Set(1);
		const TPair<double, double> On = CatchSlide(Car, 8.0);
		Var->Set(0);
		const TPair<double, double> Off = CatchSlide(Car, 8.0);
		WithS += On.Value;
		WithoutS += Off.Value;
		AddInfo(FString::Printf(TEXT("SLIDECATCH %s, tail out 8 deg at 100 mph: worst %.1f deg, caught after %.2f s (without the air's push %.1f deg, %.2f s)"), Id, On.Key, On.Value, Off.Key, Off.Value));
		TestTrue(FString::Printf(TEXT("%s: a slide of 8 deg at 100 mph is caught within 2 s"), Id), On.Key < 12.0 && On.Value < 2.0);
	}
	TestTrue(FString::Printf(TEXT("the air on the flank helps the driver (all six %.2f s, without it %.2f s)"), WithS, WithoutS), WithS < 0.97 * WithoutS);
	return true;
}

// How quick the launch is, is OSDS.Vehicle.CarTrack's to say (the 2022 open-wheel car: about 2.6 s, and 3.3 s without this).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceCarLaunchFootTest, "OSDS.Vehicle.RaceCars.LaunchFoot", RaceCarTestFlags)
bool FOsdsRaceCarLaunchFootTest::RunTest(const FString& Parameters)
{
	IConsoleVariable* Var = RaceCarSwitch(*this, TEXT("osds.Vehicle.LaunchFoot"));
	if (!Var) return false;
	const int32 Was = Var->GetInt();
	ON_SCOPE_EXIT { Var->Set(Was); };
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("formulacar"), Car)) return false;
	auto Run = [&Car](double StartMps, double LiftTo, double EndMps)
	{
		FOsdsVehicleSim Sim;
		Sim.Initialize(Car);
		Sim.ResetState();
		if (StartMps > 0.0) Sim.SetRolling(StartMps);
		FRaceCarGround Road;
		FOsdsBodyForces Forces;
		FOsdsVehicleControls Controls;
		FOsdsBodyState Body;
		Body.PositionM = -Sim.GetReferenceOriginLocalM();
		Body.CenterOfMassM = Body.PositionM + Sim.GetCenterOfMassLocalM();
		for (int32 Step = 0; Step < 180; ++Step)
		{
			Controls.Throttle = Step < 120 ? 1.0 : LiftTo;
			Body.LinearVelocityMps = FVector3d(FMath::Lerp(StartMps, EndMps, Step / 179.0), 0.0, 0.0);
			Sim.Step(1.0 / 360.0, 1, Controls, Body, Road, Forces);
		}
		return Sim.State.bLaunchFoot;
	};
	Var->Set(1);
	TestTrue(TEXT("full pedal from a standstill: the foot works"), Run(0.0, 1.0, 15.0));
	TestFalse(TEXT("a lift hands the pedal back"), Run(0.0, 0.5, 15.0));
	TestFalse(TEXT("over 65 mph it is done"), Run(0.0, 1.0, 35.0));
	TestFalse(TEXT("on the move it never starts: a full pedal out of a bend can still spin the car"), Run(15.0, 1.0, 20.0));
	Var->Set(0);
	TestFalse(TEXT("switched off the pedal is the pedal"), Run(0.0, 1.0, 15.0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceCarSideDraftTest, "OSDS.Vehicle.RaceCars.SideDraft", RaceCarTestFlags)
bool FOsdsRaceCarSideDraftTest::RunTest(const FString& Parameters)
{
	const double Len = 4.9;
	const double Best = OsdsSlipstream::SideDraft(-0.6 * Len, 2.4, Len);
	TestTrue(TEXT("a nose at the left rear quarter: full, from the left"), Best > 0.99);
	TestTrue(TEXT("and from the right the other way"), OsdsSlipstream::SideDraft(-0.6 * Len, -2.4, Len) < -0.99);
	TestEqual(TEXT("level cars do nothing"), OsdsSlipstream::SideDraft(0.0, 2.4, Len), 0.0);
	TestEqual(TEXT("the car behind is not slowed"), OsdsSlipstream::SideDraft(0.6 * Len, 2.4, Len), 0.0);
	TestEqual(TEXT("nor is one a lane away"), OsdsSlipstream::SideDraft(-0.6 * Len, 3.7, Len), 0.0);
	TestEqual(TEXT("nor one in line"), OsdsSlipstream::SideDraft(-0.6 * Len, 0.5, Len), 0.0);
	FOsdsAeroShare Air = OsdsSlipstream::Share(0.0, 0.0);
	IConsoleVariable* Var = RaceCarSwitch(*this, TEXT("osds.Race.SideDraft"));
	if (!Var) return false;
	const int32 Was = Var->GetInt();
	ON_SCOPE_EXIT { Var->Set(Was); };
	Var->Set(0);
	TestEqual(TEXT("switched off there is none"), OsdsDynamics::SideDraftNow(Best), 0.0);
	Var->Set(1);
	TestEqual(TEXT("two cars on one side count once"), OsdsDynamics::SideDraftNow(2.0 * Best), 1.0);
	OsdsSlipstream::AddSideDraft(Air, OsdsDynamics::SideDraftNow(Best));
	TestTrue(TEXT("it costs the leader drag and pulls it left"), Air.Drag > 1.05 && Air.Drag <= 1.2 && Air.SideM2 < -0.1);

	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("stockcar"), Car)) return false;
	const FRaceCarHeld Clean = Hold(Car, { 80.0 }), Pulled = Hold(Car, { 80.0, 0.0, 0.0, Air.SideM2 });
	const double PullN = Pulled.Forces.ForceN.Y - Clean.Forces.ForceN.Y;
	TestTrue(FString::Printf(TEXT("at 180 mph the stock car feels the pull (%.0f N)"), PullN), PullN < -300.0 && PullN > -1000.0);
	return true;
}

#endif
