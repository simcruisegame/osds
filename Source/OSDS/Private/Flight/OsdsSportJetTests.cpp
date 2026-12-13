// Copyright OSDS contributors. All Rights Reserved.

#include "Audio/OsdsJetEngineSynth.h"
#include "Flight/OsdsJetNav.h"
#include "Flight/OsdsSportJet.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

namespace
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;
	constexpr double Dt = 1.0 / 120.0;
	constexpr double SeaLevelDensity = 1.225;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsJetGroundRollTest, "OSDS.Flight.SportJet.GroundRoll", Flags)
bool FOsdsJetGroundRollTest::RunTest(const FString&)
{
	FOsdsSportJet Jet;
	FOsdsJetControls Controls;
	const FOsdsJetStep AtRest = Jet.Step(Controls, true, SeaLevelDensity, FVector::ZeroVector, Dt);
	TestEqual(TEXT("a stationary jet has no lift"), AtRest.LiftN, 0.0);
	TestTrue(TEXT("the runway supports the aircraft at rest"), Jet.VelocityMps.IsNearlyZero());

	Controls.Throttle = 1.0;
	Controls.Pitch = 0.7;
	bool bLifted = false;
	double RunM = 0.0;
	double RotationSpeed = 0.0;
	for (int32 I = 0; I < 120 * 32; ++I)
	{
		const FOsdsJetStep Step = Jet.Step(Controls, !bLifted, SeaLevelDensity, FVector::ZeroVector, Dt);
		RunM += Jet.VelocityMps.X * Dt;
		if (Step.LiftN > Jet.WeightN())
		{
			bLifted = true;
			RotationSpeed = Step.AirspeedMps;
			break;
		}
	}
	TestTrue(TEXT("the jet rotates and lifts off with a positive pitch command"), bLifted);
	TestTrue(TEXT("rotation speed is consistent with a light jet"), RotationSpeed > 40.0 && RotationSpeed < 90.0);
	TestTrue(TEXT("takeoff is well inside the runway length"), RunM < 1800.0);

	FOsdsSportJet Landing;
	Landing.VelocityMps = FVector(58.0, 0.0, 0.0);
	FOsdsSportJet Unbraked = Landing;
	Controls = {};
	for (int32 I = 0; I < 120 * 5; ++I)
	{
		Controls.bBrake = true;
		Landing.Step(Controls, true, SeaLevelDensity, FVector::ZeroVector, Dt);
		Controls.bBrake = false;
		Unbraked.Step(Controls, true, SeaLevelDensity, FVector::ZeroVector, Dt);
	}
	TestTrue(TEXT("wheel braking slows a landing rollout"), Landing.VelocityMps.X < Unbraked.VelocityMps.X - 8.0);
	TestTrue(TEXT("braking cannot reverse the jet"), Landing.VelocityMps.X >= 0.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsJetAerodynamicsTest, "OSDS.Flight.SportJet.Aerodynamics", Flags)
bool FOsdsJetAerodynamicsTest::RunTest(const FString&)
{
	FOsdsSportJet Jet;
	Jet.VelocityMps = FVector(68.0, 0.0, 0.0);
	Jet.Attitude = FRotator(8.0, 0.0, 0.0).Quaternion();
	FOsdsSportJet Stalled = Jet;
	Stalled.Attitude = FRotator(35.0, 0.0, 0.0).Quaternion();
	const FOsdsJetStep Flying = Jet.Step({}, false, SeaLevelDensity, FVector::ZeroVector, Dt);
	const FOsdsJetStep DeepStall = Stalled.Step({}, false, SeaLevelDensity, FVector::ZeroVector, Dt);
	TestTrue(TEXT("a normal angle of attack produces lift"), Flying.LiftN > Jet.WeightN());
	TestTrue(TEXT("deep stall loses lift"), DeepStall.LiftN < Flying.LiftN * 0.6);
	TestTrue(TEXT("deep stall has more drag"), DeepStall.DragN > Flying.DragN);

	FOsdsSportJet Headwind;
	Headwind.VelocityMps = FVector(90.0, 0.0, 0.0);
	const FOsdsJetStep Wind = Headwind.Step({}, false, SeaLevelDensity, FVector(-15.0, 0.0, 0.0), Dt);
	TestTrue(TEXT("airspeed is relative to wind"), FMath::IsNearlyEqual(Wind.AirspeedMps, 105.0));

	FOsdsSportJet Cruise;
	Cruise.VelocityMps = FVector(130.0, 0.0, 0.0);
	FOsdsJetControls Controls;
	Controls.Throttle = 1.0;
	Controls.GearDown = 0.0;
	for (int32 I = 0; I < 120 * 20; ++I)
	{
		Cruise.Step(Controls, false, SeaLevelDensity, FVector::ZeroVector, Dt);
	}
	TestTrue(TEXT("the jet accelerates beyond 150 m/s"), Cruise.VelocityMps.X > 150.0);
	TestTrue(TEXT("sustained flight keeps finite velocity"), !Cruise.VelocityMps.ContainsNaN());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsJetNavTest, "OSDS.Flight.SportJet.Navigation", Flags)
bool FOsdsJetNavTest::RunTest(const FString&)
{
	// World +X is east and +Y is south.
	TestEqual(TEXT("north is 0"), OsdsJetNav::CompassDeg(FVector(0, -1, 0)), 0.0, 1e-6);
	TestEqual(TEXT("east is 90"), OsdsJetNav::CompassDeg(FVector(1, 0, 0)), 90.0, 1e-6);
	TestEqual(TEXT("south is 180"), OsdsJetNav::CompassDeg(FVector(0, 1, 0)), 180.0, 1e-6);
	TestEqual(TEXT("west is 270"), OsdsJetNav::CompassDeg(FVector(-1, 0, 0)), 270.0, 1e-6);
	TestEqual(TEXT("wrap to -180..180"), OsdsJetNav::Wrap180(350.0), -10.0, 1e-9);

	// Runway heading 180 (lands to the south); the touchdown point at the origin.
	const FVector Touchdown(0, 0, 0);
	const double TenKmCm = 10000.0 * 100.0;
	const double OnPathZ = FMath::Tan(FMath::DegreesToRadians(3.0)) * TenKmCm;
	const OsdsJetNav::FApproach OnPath = OsdsJetNav::Approach(Touchdown, 180.0, FVector(0, -TenKmCm, OnPathZ));
	TestTrue(TEXT("10 km north is on the approach side"), OnPath.bOnApproachSide);
	TestEqual(TEXT("on the centreline"), OnPath.CourseErrorDeg, 0.0, 1e-6);
	TestEqual(TEXT("on the 3 degree glide path"), OnPath.GlideErrorDeg, 0.0, 1e-6);
	// Facing south, east is the pilot's left.
	const OsdsJetNav::FApproach East = OsdsJetNav::Approach(Touchdown, 180.0, FVector(TenKmCm * 0.05, -TenKmCm, OnPathZ * 2.0));
	TestTrue(TEXT("east of the centreline shows left"), East.CourseErrorDeg < -2.0);
	TestTrue(TEXT("twice as high is above the path"), East.GlideErrorDeg > 2.5);
	TestFalse(TEXT("south of the runway is the wrong side"), OsdsJetNav::Approach(Touchdown, 180.0, FVector(0, TenKmCm, 0)).bOnApproachSide);

	TestEqual(TEXT("indicated equals true at sea level"), OsdsJetNav::IndicatedFromTrue(100.0, 1.225), 100.0, 1e-9);
	TestTrue(TEXT("indicated is lower up high"), OsdsJetNav::IndicatedFromTrue(100.0, 0.9) < 90.0);

	FOsdsJetRoute Route = FOsdsJetRoute::SalinaCircuit();
	TestTrue(TEXT("the route ends on the runway"), Route.Points.Num() >= 2 && Route.Points.Last().bRunway);
	TestFalse(TEXT("far from a point the route holds"), Route.Update(5000.0));
	TestTrue(TEXT("inside 1 nm the route moves on"), Route.Update(1000.0) && Route.Active == 1);
	Route.Active = Route.Points.Num() - 1;
	TestTrue(TEXT("the last point is the final"), Route.IsOnFinal());
	TestFalse(TEXT("the route stops at the runway"), Route.Update(10.0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsJetSoundTest, "OSDS.Flight.SportJet.EngineSound", Flags)
bool FOsdsJetSoundTest::RunTest(const FString&)
{
	auto Rms = [](double N1, double Air, bool bRunning)
	{
		FOsdsJetEngineSynth Synth;
		FOsdsJetEngineSynth::FInputs In;
		In.N1 = N1;
		In.AirspeedMps = Air;
		In.bRunning = bRunning;
		TArray<float> Buffer;
		Buffer.SetNumZeroed(2 * 4800);
		double Sum = 0.0;
		bool bFinite = true;
		for (int32 Block = 0; Block < 10; ++Block)
		{
			Synth.Render(Buffer.GetData(), 4800, In);
			if (Block < 5) continue; // after the glide
			for (float V : Buffer) { Sum += V * V; bFinite &= FMath::IsFinite(V) && FMath::Abs(V) <= 1.f; }
		}
		return bFinite ? FMath::Sqrt(Sum / (5 * Buffer.Num())) : -1.0;
	};
	const double Idle = Rms(0.22, 0.0, true), Full = Rms(1.0, 0.0, true), Fast = Rms(0.22, 150.0, true), Off = Rms(1.0, 150.0, false);
	TestTrue(TEXT("samples are finite and inside -1..1"), Idle >= 0.0 && Full >= 0.0 && Fast >= 0.0 && Off >= 0.0);
	TestTrue(TEXT("idle is heard"), Idle > 0.005);
	TestTrue(TEXT("full power is at least twice as loud as idle"), Full > Idle * 2.0);
	TestTrue(TEXT("the air rush adds to idle at speed"), Fast > Idle * 1.2);
	TestTrue(TEXT("a stopped engine fades out"), Off < Idle);
	return true;
}

namespace
{
	/** Flies the jet model in the standard atmosphere with a simple autopilot: pitch holds a speed or a height. */
	struct FPerfSim
	{
		FOsdsSportJet Jet;
		double AltM = 400.0;
		double Time = 0.0;
		void Run(double Seconds, TFunctionRef<FOsdsJetControls(const FOsdsSportJet&, double AltM, const OsdsJetNav::FAtmosphere&)> Pilot)
		{
			constexpr double Step = 1.0 / 60.0;
			for (double T = 0.0; T < Seconds; T += Step)
			{
				const OsdsJetNav::FAtmosphere Air = OsdsJetNav::StandardAtmosphere(AltM);
				Jet.SpeedOfSoundMps = Air.SpeedOfSoundMps;
				Jet.Step(Pilot(Jet, AltM, Air), false, Air.DensityKgM3, FVector::ZeroVector, Step);
				AltM += Jet.VelocityMps.Z * Step;
				Time += Step;
			}
		}
	};
	double PitchDeg(const FOsdsSportJet& Jet) { return Jet.Attitude.Rotator().Pitch; }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsJetPerformanceTest, "OSDS.Flight.SportJet.Performance", Flags)
bool FOsdsJetPerformanceTest::RunTest(const FString&)
{
	// The standard atmosphere at 30,000 ft (9,144 m): -44.4 C, 0.458 kg/m3, 303 m/s.
	const OsdsJetNav::FAtmosphere Fl300 = OsdsJetNav::StandardAtmosphere(9144.0);
	TestEqual(TEXT("ISA temperature at FL300"), Fl300.TempK - 273.15, -44.4, 0.2);
	TestEqual(TEXT("ISA density at FL300"), Fl300.DensityKgM3, 0.4583, 0.003);
	TestEqual(TEXT("ISA speed of sound at FL300"), Fl300.SpeedOfSoundMps, 303.2, 0.5);
	TestEqual(TEXT("ISA in the stratosphere is -56.5 C"), OsdsJetNav::StandardAtmosphere(12000.0).TempK - 273.15, -56.5, 0.05);

	// Climb: full power, 250 kt indicated to 10,000 ft, then 270 kt indicated / Mach 0.62.
	FPerfSim Climb;
	Climb.Jet.VelocityMps = FVector(128.0, 0.0, 0.0);
	double ClimbTo30k = -1.0;
	for (int32 Minute = 0; Minute < 40 && ClimbTo30k < 0.0; ++Minute)
	{
		Climb.Run(60.0, [](const FOsdsSportJet& Jet, double AltM, const OsdsJetNav::FAtmosphere& Air)
		{
			const double Tas = Jet.VelocityMps.Size();
			const double Ias = OsdsJetNav::IndicatedFromTrue(Tas, Air.DensityKgM3) * 1.943844;
			const double Target = AltM < 3048.0 ? 250.0 : FMath::Min(270.0, 0.62 * Air.SpeedOfSoundMps / Tas * Ias);
			FOsdsJetControls C;
			C.Throttle = 1.0;
			C.GearDown = 0.0;
			// Too fast: raise the nose.
			const double WantPitch = FMath::Clamp(PitchDeg(Jet) + (Ias - Target) * 0.15, -5.0, 25.0);
			C.Pitch = FMath::Clamp((WantPitch - PitchDeg(Jet)) * 0.3, -1.0, 1.0);
			return C;
		});
		if (Climb.AltM >= 9144.0) ClimbTo30k = Climb.Time;
	}
	AddInfo(FString::Printf(TEXT("Time to climb from 1,300 ft to 30,000 ft: %.1f min"), ClimbTo30k / 60.0));
	TestTrue(TEXT("the jet reaches 30,000 ft"), ClimbTo30k > 0.0);
	TestTrue(TEXT("climb to 30,000 ft takes 6-20 min (a light jet: about 10-15)"), ClimbTo30k > 6.0 * 60.0 && ClimbTo30k < 20.0 * 60.0);

	// Level at 30,000 ft, full power: the top speed.
	FPerfSim Level;
	Level.AltM = 9144.0;
	Level.Jet.VelocityMps = FVector(200.0, 0.0, 0.0);
	Level.Jet.Attitude = FRotator(2.0, 0.0, 0.0).Quaternion();
	Level.Run(420.0, [](const FOsdsSportJet& Jet, double AltM, const OsdsJetNav::FAtmosphere&)
	{
		FOsdsJetControls C;
		C.Throttle = 1.0;
		C.GearDown = 0.0;
		const double WantClimb = FMath::Clamp((9144.0 - AltM) * 0.05, -10.0, 10.0);
		const double WantPitch = PitchDeg(Jet) + (WantClimb - Jet.VelocityMps.Z) * 0.2;
		C.Pitch = FMath::Clamp((WantPitch - PitchDeg(Jet)) * 0.4, -1.0, 1.0);
		return C;
	});
	const OsdsJetNav::FAtmosphere Air = OsdsJetNav::StandardAtmosphere(Level.AltM);
	const double TasKt = Level.Jet.VelocityMps.Size() * 1.943844;
	const double IasKt = OsdsJetNav::IndicatedFromTrue(Level.Jet.VelocityMps.Size(), Air.DensityKgM3) * 1.943844;
	const double Mach = Level.Jet.VelocityMps.Size() / Air.SpeedOfSoundMps;
	AddInfo(FString::Printf(TEXT("Top speed level at %.0f ft: %.0f kt true, %.0f kt indicated, Mach %.2f"), Level.AltM * 3.28084, TasKt, IasKt, Mach));
	TestTrue(TEXT("held near 30,000 ft"), FMath::Abs(Level.AltM - 9144.0) < 150.0);
	TestTrue(TEXT("top speed at FL300 is 400-480 kt true (a Citation CJ4 cruises at 451)"), TasKt > 400.0 && TasKt < 480.0);
	TestTrue(TEXT("up high the true airspeed is far above the indicated (about 1.6x at FL300)"), TasKt / IasKt > 1.5 && TasKt / IasKt < 1.75);
	TestTrue(TEXT("wave drag holds it under Mach 0.82"), Mach < 0.82);
	return true;
}

#endif