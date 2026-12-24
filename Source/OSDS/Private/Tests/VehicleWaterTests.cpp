// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsRaceDriver.h"
#include "Gameplay/OsdsRacingLine.h"
#include "Misc/AutomationTest.h"
#include "Tests/RealLaps.h"
#include "Tests/VehicleBenches.h"
#include "Tests/VehicleBenchWorld.h"
#include "Vehicle/CarDefinition.h"
#include "Vehicle/OsdsSurfaces.h"
#include "Vehicle/OsdsVehicleSim.h"
#include "World/OsdsPuddles.h"
#include "World/OsdsTracks.h"
#include "Vehicle/OsdsWaterForces.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVehicleWaterTest, "OSDS.Vehicle.Water",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsVehicleWaterTest::RunTest(const FString& Parameters)
{
	using namespace OsdsWaterForces;
	TestNearlyEqual(TEXT("32 psi rides up at 58.5 mph (NASA TN D-2056)"), AquaplaneSpeedMps(32.0) / 0.44704, 58.5, 0.1);
	TestEqual(TEXT("a dry road: nothing changes at any speed"), AquaplaneGrip(80.0, 32.0, 0.0, false), 1.0);
	TestEqual(TEXT("a damp road: the tread clears it"), AquaplaneGrip(40.0, 32.0, 0.5, false), 1.0);
	TestEqual(TEXT("soaked at 40 mph: holds"), AquaplaneGrip(40.0 * 0.44704, 32.0, 1.0, false), 1.0);
	const double Fast = AquaplaneGrip(80.0 * 0.44704, 32.0, 1.0, false);
	TestTrue(FString::Printf(TEXT("soaked at 80 mph: much is gone (%.2f left)"), Fast), Fast < 0.65 && Fast > 0.5);
	TestTrue(TEXT("soft tyres go first"), AquaplaneGrip(27.0, 22.0, 1.0, false) < AquaplaneGrip(27.0, 36.0, 1.0, false));
	TestTrue(TEXT("the fronts go before the rears"), Fast < AquaplaneGrip(80.0 * 0.44704, 32.0, 1.0, true));

	TestTrue(TEXT("no water, no force"), DragN(FVector3d(20.0, 0.0, 0.0), 0.0, 1200.0, 0.01).IsZero() && LiftN(0.0, 1200.0) == 0.0);
	// Into a lake 0.6 m deep at 20 m/s: down to a crawl within a few seconds and some tens of metres, never backwards.
	double V = 20.0, X = 0.0;
	for (int32 I = 0; I < 300; ++I)
	{
		V += DragN(FVector3d(V, 0.0, 0.0), 0.6, 1200.0, 0.01).X / 1200.0 * 0.01;
		X += V * 0.01;
		if (V < 0.0) break;
	}
	TestTrue(FString::Printf(TEXT("a lake stops a car (%.1f m/s after 3 s, %.1f m)"), V, X), V > 0.0 && V < 2.0 && X < 15.0);
	const FVector3d Hard = DragN(FVector3d(80.0, 0.0, 0.0), 1.4, 1200.0, 1.0 / 60.0);
	TestTrue(TEXT("a slow frame at full speed stays stable"), -Hard.X / 1200.0 / 60.0 <= 40.0 + 1e-6);
	TestTrue(TEXT("the water never carries the whole car"), LiftN(3.0, 1200.0) <= 0.5 * 1200.0 * 9.81 + 1e-6);
	return true;
}

namespace
{
	/** A flat soaked road with a puddle under the wheels on one side (Y < 0 is the left) or all of them. */
	struct FPuddleRoad
	{
		double LeftM = 0.0, RightM = 0.0;
		bool operator()(const FVector3d& StartM, const FVector3d& EndM, FOsdsGroundHit& OutHit) const
		{
			if (StartM.Z < 0.0 || EndM.Z > 0.0) return false;
			OutHit.PointM = FMath::Lerp(StartM, EndM, StartM.Z / (StartM.Z - EndM.Z));
			OutHit.NormalM = FVector3d::UnitZ();
			OutHit.SurfaceType = static_cast<uint8>(EOsdsSurfaceType::DenseAsphalt);
			OutHit.SurfaceKind = static_cast<uint8>(OsdsSurfaces::FamilyOf(EOsdsSurfaceType::DenseAsphalt));
			OutHit.WetShare = 1.0;
			OutHit.PuddleM = OutHit.PointM.Y < 0.0 ? LeftM : RightM;
			return true;
		}
	};

	/** The mean force ahead (N) and turning moment (N m, + right) of the car held rolling at SpeedMps. */
	void Rolls(const FOsdsCarDefinition& Car, const FPuddleRoad& Road, double SpeedMps, double& OutAheadN, double& OutTurnNm, double& OutGrip)
	{
		FOsdsVehicleSim Sim;
		Sim.Initialize(Car);
		Sim.bSteeringAssist = false;
		Sim.ResetState();
		Sim.SetManual(true, 0.0);
		Sim.SetRolling(SpeedMps);
		FOsdsBodyForces Forces;
		const FOsdsVehicleControls Controls;
		OutAheadN = OutTurnNm = 0.0;
		for (int32 I = 0; I < 720; ++I)
		{
			FOsdsBodyState Body;
			Body.PositionM = -Sim.GetReferenceOriginLocalM();
			Body.CenterOfMassM = Body.PositionM + Sim.GetCenterOfMassLocalM();
			Body.LinearVelocityMps = FVector3d(SpeedMps, 0.0, 0.0);
			Sim.Step(1.0 / 360.0, 1, Controls, Body, Road, Forces);
			if (I >= 360) { OutAheadN += Forces.ForceN.X / 360.0; OutTurnNm += Forces.TorqueNm.Z / 360.0; }
		}
		OutGrip = Sim.State.Wheels[0].SurfaceGrip;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPuddleTest, "OSDS.Vehicle.Puddles",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsPuddleTest::RunTest(const FString& Parameters)
{
	// Where: none on a damp road, more in the wheel paths than between them, none on a slope, millimetres deep.
	int32 InRut = 0, Between = 0, All = 0;
	double Deepest = 0.0, Sum = 0.0;
	for (double X = 0.0; X < 400.0; X += 1.3) for (double Y = 0.0; Y < 100.0; Y += 1.7)
	{
		const FVector2d M(X, Y);
		const double Rut = OsdsPuddles::DepthM(M, 1.0, 1.0, 0.0), Flat = OsdsPuddles::DepthM(M, 0.0, 1.0, 0.0);
		++All;
		InRut += Rut > 0.0;
		Between += Flat > 0.0;
		Deepest = FMath::Max(Deepest, Rut);
		Sum += Flat;
		if (OsdsPuddles::DepthM(M, 1.0, 0.35, 0.0) > 0.0 || OsdsPuddles::DepthM(M, 1.0, 1.0, 0.13) > 0.0) { AddError(TEXT("water on a damp or a steep road")); return false; }
	}
	AddInfo(FString::Printf(TEXT("PUDDLES on a soaked level road: %.0f %% of the wheel paths, %.0f %% between them, deepest %.1f mm"), 100.0 * InRut / All, 100.0 * Between / All, 1000.0 * Deepest));
	TestTrue(TEXT("more in the wheel paths"), InRut > 1.2 * Between && Between > 0);
	TestTrue(TEXT("not everywhere"), InRut < 0.8 * All);
	TestTrue(TEXT("millimetres"), Deepest > 0.003 && Deepest <= 0.0081);
	TestTrue(TEXT("the pattern meets itself after its period"), FMath::IsNearlyEqual(OsdsPuddles::Low(FVector2d(12.3, 45.6)), OsdsPuddles::Low(FVector2d(12.3 + 1664.0, 45.6 - 1664.0)), 1.0e-6));
	TestTrue(TEXT("wheel paths 0.85 m from the lane's middle"), OsdsPuddles::Rut(1.825 + 0.85, 3.65) > 0.99 && OsdsPuddles::Rut(1.825, 3.65) < 0.01);

	using namespace OsdsWaterForces;
	const double Mph = PuddleAquaplaneMps(32.0, 5.0, 5.55) / 0.44704;
	TestTrue(FString::Printf(TEXT("FHWA-RD-79-31 at 32 psi, 7/32 in and 5 mm: %.1f mph"), Mph), Mph > 50.0 && Mph < 58.0);
	TestEqual(TEXT("slow: nothing lost"), PuddleGrip(15.0, 32.0, 6.0, 5.5), 1.0);
	TestTrue(TEXT("faster is worse"), PuddleGrip(35.0, 32.0, 6.0, 5.5) < PuddleGrip(27.0, 32.0, 6.0, 5.5));
	TestTrue(TEXT("deeper is worse"), PuddleGrip(32.0, 32.0, 6.0, 5.5) < PuddleGrip(32.0, 32.0, 2.5, 5.5));
	TestTrue(TEXT("a worn tyre is worse"), PuddleGrip(29.0, 32.0, 3.0, 1.6) < PuddleGrip(29.0, 32.0, 3.0, 8.0));

	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("nb2001"), Car)) return false;
	double Wet[3], Both[3], Left[3];
	Rolls(Car, { 0.0, 0.0 }, 25.0, Wet[0], Wet[1], Wet[2]);
	Rolls(Car, { 0.005, 0.005 }, 25.0, Both[0], Both[1], Both[2]);
	Rolls(Car, { 0.005, 0.0 }, 25.0, Left[0], Left[1], Left[2]);
	AddInfo(FString::Printf(TEXT("PUDDLEDRAG nb2001 at 25 m/s in 5 mm: %.0f N more on four wheels (%.3f g), %.0f N on the left two, which turn it with %.0f N m; front grip %.2f from %.2f"),
		Wet[0] - Both[0], (Wet[0] - Both[0]) / (Car.MassKg * 9.80665), Wet[0] - Left[0], Left[1] - Wet[1], Both[2], Wet[2]));
	TestTrue(TEXT("water holds the car back a little"), Wet[0] - Both[0] > 300.0 && Wet[0] - Both[0] < 0.15 * Car.MassKg * 9.80665);
	TestTrue(TEXT("half the wheels, half the drag"), FMath::IsNearlyEqual((Wet[0] - Left[0]) / (Wet[0] - Both[0]), 0.5, 0.08));
	TestTrue(TEXT("and it pulls to the side in the water"), Left[1] - Wet[1] < -100.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWetRaceTest, "OSDS.Gameplay.RacingLine.WetLap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsWetRaceTest::RunTest(const FString& Parameters)
{
	const FOsdsTrack* Place = OsdsTracks::All().FindByPredicate([](const FOsdsTrack& X) { return X.Id == TEXT("lagunaseca"); });
	FOsdsCarDefinition Def;
	if (!TestNotNull(TEXT("the track"), Place) || !OsdsLoadBenchCar(*this, TEXT("gt1"), Def)) return false;
	OsdsQualifyingFuel(Def);
	TArray<FVector2d> Loop;
	FVector2d Dir;
	if (!TestTrue(TEXT("a course"), OsdsCourseM(*Place, Loop, Dir))) return false;
	const FOsdsLineCar Car = FOsdsLineCar::FromCar(Def);
	FOsdsRacingLine Line;
	if (!TestTrue(TEXT("a line"), Line.Build(Loop, Place->WidthM, FVector2d::ZeroVector, Dir, Car))) return false;
	auto LapS = [&Line](const TArray<double>& Plan) { double T = 0.0; for (int32 i = 0; i < Plan.Num(); ++i) T += FVector2d::Distance(Line.Line[i], Line.Line[Line.Wrap(i + 1)]) / FMath::Max(Plan[i], 1.0); return T; };
	FOsdsRaceDriver Driver;
	Driver.Init(&Line, Car, FOsdsRaceSkill::ForLevel(5), Def.WheelbaseM, FMath::DegreesToRadians(Def.ParkingRackAngleDeg), 5u);
	const double Dry = LapS(Driver.GetPlan());
	TestFalse(TEXT("a drop changes nothing"), Driver.SetWet(0.05, 0.05));
	TestTrue(TEXT("half wet: a new plan"), Driver.SetWet(0.5, 0.5));
	const double Damp = LapS(Driver.GetPlan());
	TestTrue(TEXT("soaked: another"), Driver.SetWet(1.0, 1.0));
	const double Soaked = LapS(Driver.GetPlan());
	TestTrue(TEXT("dry again"), Driver.SetWet(0.0, 0.0));
	AddInfo(FString::Printf(TEXT("WETLAP gt1 at Laguna Seca, planned: %.1f s dry, %.1f s half wet, %.1f s soaked (%.0f %% more)"), Dry, Damp, Soaked, 100.0 * (Soaked / Dry - 1.0)));
	TestTrue(TEXT("wetter is slower"), Damp > 1.03 * Dry && Soaked > 1.03 * Damp && Soaked < 2.0 * Dry);
	TestTrue(TEXT("and a dried track is as fast as before"), FMath::IsNearlyEqual(LapS(Driver.GetPlan()), Dry, 0.01));
	return true;
}

#endif
