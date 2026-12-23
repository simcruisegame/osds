// Copyright OSDS contributors. All Rights Reserved.

// Losing the car at speed (4.3, #277). Every car, on the flat pad at 60, 100 and 150 mph (the formula car
// also at 190), is given the largest input each device can make, with the assists as the player has them:
//  - devices: a key (through the shaper), a full stick (through the shaper), a wheel's rim turned
//    RimTurnDeg at RimRateDegPerS (1:1 to the rack);
//  - moves: Hold (2 s, then let go), Lift (the throttle shut 1 s in), Brake (the full pedal 1 s in, for
//    2 s), Power (the full throttle 1 s in, for 1 s), Flick (1 s right, 1 s left, then let go).
// Each move runs on tyres as the game parks them ("cold") and at their best temperature ("warm"), and a car
// with ride-height aero runs once more with the aero balance fixed ("fixed aero"). So the log can part the
// suspects: a fault only in "cold" is the tyre heat; one only without "fixed aero" is the balance moving;
// one in "warm" Hold is the steering range; one in Brake with a locked axle is the brakes.
//
// It reports and does not gate: the pass mark of #277 (body slip under PassBetaDeg and back in line within
// PassBackS, both estimates) is printed as "ok" or "OVER" for every run and counted at the end. A run that
// had already lost the test speed when the input came is counted apart: it was an easier test.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsDriverShaping.h"
#include "HAL/IConsoleManager.h"
#include "Presentation/OsdsPresentationProfile.h"
#include "Tests/VehicleBenchWorld.h"
#include "Tests/VehicleBenches.h"
#include "Vehicle/OsdsSteeringGeometry.h"
#include "Vehicle/OsdsTyreHeat.h"
#include "Vehicle/OsdsUnits.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleDynamics.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"

#include <atomic>

namespace OsdsInputSweep
{
	constexpr EAutomationTestFlags SweepFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;
	constexpr double SweepMphToMps = 0.44704;
	constexpr double PassBetaDeg = 10.0;     // estimate, the ticket's mark
	constexpr double PassBackS = 2.0;        // estimate, the ticket's mark
	constexpr double InLineBetaDeg = 2.0;    // "in line": less body slip and yaw rate than this (estimate)
	constexpr double InLineYawDegS = 3.0;
	constexpr double RimTurnDeg = 90.0;      // a quarter turn of the rim (estimate)
	constexpr double RimRateDegPerS = 500.0; // a fast hand (estimate; test drivers reached 963, see OsdsDriverShaping.h)
	constexpr double FootSeconds = 0.1;      // a trigger or pedal to its end (estimate)
	constexpr double HeldSpeedShare = 0.97;  // of the test speed, at the first input (estimate)
	constexpr double SettleS = 0.5;
	constexpr double RollS = 1.5;
	constexpr double MoveS = 1.0;            // when the second input comes
	constexpr double SteerS = 2.0;           // when the steering is let go
	constexpr double BrakeEndS = 3.0;
	constexpr double WatchS = 3.0;           // watched after the last input

	enum class EDevice : uint8 { Key, Pad, Wheel };
	enum class EMove : uint8 { Hold, Lift, Brake, Power, Flick };
	enum class ESetup : uint8 { Cold, Warm, FixedAero };

	const TCHAR* Name(EDevice D) { return D == EDevice::Key ? TEXT("key") : D == EDevice::Pad ? TEXT("pad") : TEXT("wheel"); }
	const TCHAR* Name(ESetup S) { return S == ESetup::Cold ? TEXT("cold") : S == ESetup::Warm ? TEXT("warm") : TEXT("fixed aero (cold)"); }
	const TCHAR* Name(EMove M)
	{
		switch (M)
		{
		case EMove::Hold: return TEXT("hold");
		case EMove::Lift: return TEXT("lift");
		case EMove::Brake: return TEXT("brake");
		case EMove::Power: return TEXT("power");
		default: return TEXT("flick");
		}
	}

	double Toward(double From, double To, double Delta)
	{
		return FMath::Abs(To - From) <= Delta ? To : From + FMath::Sign(To - From) * Delta;
	}

	struct FSweepResult
	{
		bool bCompleted = false;
		double StartMph = 0.0;
		double EndMph = 0.0;
		double PeakBetaDeg = 0.0;
		double PeakBetaAtS = 0.0;
		double PeakYawDegS = 0.0;
		double PeakRackDeg = 0.0;
		/** Seconds from the last input to back in line; negative: not back when the watch ended. */
		double BackS = -1.0;
		/** Per axle [front, rear]: tread C (0.7 skin + 0.3 core) at the first input and at its hottest, the least heat
		 *  grip, the most grip used (load-weighted, 1 = the tyre's peak), and when that first passed 0.98 and a wheel locked. */
		double StartTreadC[2] = { 0.0, 0.0 };
		double MaxTreadC[2] = { -1000.0, -1000.0 };
		double LeastHeatGrip[2] = { 1.0, 1.0 };
		double GripUse[2] = { 0.0, 0.0 };
		double FullGripAtS[2] = { -1.0, -1.0 };
		double LockAtS[2] = { -1.0, -1.0 };
		/** The front axle's share of the downforce, least and most (0 without downforce). */
		double AeroFrontMin = 1.0;
		double AeroFrontMax = 0.0;
		double EscS = 0.0;

		bool Passes() const { return bCompleted && PeakBetaDeg < PassBetaDeg && BackS >= 0.0 && BackS <= PassBackS; }
		bool HeldSpeed(double Mph) const { return StartMph >= HeldSpeedShare * Mph; }
	};

	/** A car's count of runs, without the ones that had lost the test speed before the input. */
	struct FSweepTotal
	{
		int32 Runs = 0;
		int32 Good = 0;
		int32 TooSlow = 0;

		void Add(const FSweepResult& R, double Mph)
		{
			if (!R.HeldSpeed(Mph)) { ++TooSlow; return; }
			++Runs;
			Good += R.Passes() ? 1 : 0;
		}
	};

	struct FSweepDriver
	{
		EDevice Device = EDevice::Key;
		EMove Move = EMove::Hold;
		ESetup Tyres = ESetup::Cold;
		double Dt = 1.0 / 360.0;
		double TargetMps = 0.0;
		FOsdsVehicleSetup Setup;
		FOsdsDriverShaper Shaper;
		int32 Phase = 0;
		double T = 0.0;
		double SpeedI = 0.0;
		double Gas = 0.0;
		double RimDeg = 0.0;
		double Foot = 0.0;
		double LastOutS = 0.0;
		std::atomic<bool> bDone{ false };
		FSweepResult Result;

		void Step(FOsdsVehicleDriverContext& C)
		{
			C.Controls = FOsdsVehicleControls();
			C.Controls.bDirectRack = true;
			if (bDone) return;
			T += Dt;
			C.Sim.bStabilityControlSwitch = true;
			const FVector3d Forward = C.Body.Rotation.RotateVector(FVector3d::UnitX());
			const FVector3d Right = C.Body.Rotation.RotateVector(FVector3d::UnitY());
			const double Speed = C.Body.LinearVelocityMps.Dot(Forward);
			const double Lateral = C.Body.LinearVelocityMps.Dot(Right);
			if (Phase == 0)
			{
				if (T >= SettleS) { StartRolling(C, Forward); Phase = 1; T = 0.0; }
				return;
			}
			if (Phase == 1)
			{
				SpeedI = FMath::Clamp(SpeedI + (TargetMps - Speed) * Dt * 0.3, 0.0, 0.9);
				Gas = FMath::Clamp((TargetMps - Speed) * 0.65 + SpeedI, 0.0, 1.0);
				C.Controls.Throttle = Gas;
				if (T >= RollS)
				{
					Phase = 2;
					T = 0.0;
					Result.StartMph = Speed / SweepMphToMps;
					for (int32 Axle = 0; Axle < 2; ++Axle) Result.StartTreadC[Axle] = TreadC(C, Axle);
				}
				return;
			}
			Drive(C);
			Measure(C, Speed, Lateral);
		}

		/** Roll at the test speed in the lowest gear under the upshift point, on the tyres asked for. */
		void StartRolling(FOsdsVehicleDriverContext& C, const FVector3d& Forward) const
		{
			const FOsdsCarDefinition& Car = C.Sim.GetCar();
			C.Body.LinearVelocityMps = Forward * TargetMps;
			C.bBodyStateChanged = true;
			const double WheelOmega = TargetMps / C.Sim.GetTireRadiusM();
			for (FOsdsWheelState& Wheel : C.Sim.State.Wheels) Wheel.AngularSpeedRadPerSecond = WheelOmega;
			constexpr double RpmPerRadS = 60.0 / (2.0 * UE_DOUBLE_PI);
			int32 Gear = Car.ForwardGearRatios.Num() - 1;
			for (int32 G = 0; G < Car.ForwardGearRatios.Num(); ++G)
			{
				if (WheelOmega * Car.ForwardGearRatios[G] * Car.FinalDriveRatio * RpmPerRadS < 0.92 * Car.AutomaticUpshiftSpeedRpm)
				{
					Gear = G;
					break;
				}
			}
			C.Sim.State.Gear = Gear;
			C.Sim.State.EngineOmegaRadPerSecond = WheelOmega * Car.ForwardGearRatios[Gear] * Car.FinalDriveRatio;
			C.Sim.State.EngineRpm = C.Sim.State.EngineOmegaRadPerSecond * RpmPerRadS;
			C.Sim.SetWheelHeat(Tyres == ESetup::Warm ? OsdsTyreHeat::Warm(Car) : OsdsTyreHeat::Parked(Car, 20.0));
		}

		void Drive(FOsdsVehicleDriverContext& C)
		{
			const double Steer = T >= SteerS ? 0.0 : Move == EMove::Flick && T >= MoveS ? -1.0 : 1.0;
			const bool bBrake = Move == EMove::Brake && T >= MoveS && T < BrakeEndS;
			const bool bPower = Move == EMove::Power && T >= MoveS && T < SteerS;
			Foot = Toward(Foot, bBrake || bPower ? 1.0 : 0.0, Dt / FootSeconds);

			FOsdsDriveTelemetry Tel;
			Tel.BodyVelocityMps = FVector(C.Body.Rotation.UnrotateVector(C.Body.LinearVelocityMps));
			Tel.BodyAngularVelocityRadPerS = FVector(C.Body.Rotation.UnrotateVector(C.Body.AngularVelocityRadPerSecond));
			FOsdsRawControls Raw;
			switch (Device)
			{
			case EDevice::Key:
				Raw.KeySteer = Steer;
				Raw.bKeyBrake = bBrake;
				Raw.bKeyThrottle = bPower;
				break;
			case EDevice::Pad:
				Raw.PadSteer = Steer;
				(Move == EMove::Power ? Raw.PadThrottle : Raw.PadBrake) = Foot;
				break;
			default:
				RimDeg = Toward(RimDeg, Steer * RimTurnDeg, RimRateDegPerS * Dt);
				Raw.bWheel = true;
				Raw.WheelRackRad = OsdsSteering::RackRadForHandWheel(FMath::DegreesToRadians(RimDeg), Setup.SteeringRatio,
					Setup.ParkingRackAngleRad, Setup.SteeringLockTurns);
				(Move == EMove::Power ? Raw.WheelThrottle : Raw.WheelBrake) = Foot;
				break;
			}
			const FOsdsDriverCommand Command = Shaper.Update(Setup, Tel, Raw, Dt);
			C.Controls.RackAngleRad = Command.RackAngleRad;
			// Stopped: off the pedal, as the automatic would take it for reverse.
			C.Controls.Brake = Tel.BodyVelocityMps.X > 1.0 ? Command.Brake : 0.f;
			// The throttle stays where it held the speed until the driver lifts or brakes.
			const bool bLifted = (Move == EMove::Lift || Move == EMove::Brake) && T >= MoveS;
			C.Controls.Throttle = bLifted ? 0.0 : FMath::Max(Gas, static_cast<double>(Command.Throttle));
			Result.PeakRackDeg = FMath::Max(Result.PeakRackDeg, FMath::Abs(FMath::RadiansToDegrees(Command.RackAngleRad)));
		}

		static double TreadC(const FOsdsVehicleDriverContext& C, int32 Axle)
		{
			double Sum = 0.0;
			for (int32 I = 2 * Axle; I < 2 * Axle + 2; ++I)
			{
				Sum += 0.5 * (0.7 * C.Sim.State.Wheels[I].Heat.SurfaceC + 0.3 * C.Sim.State.Wheels[I].Heat.CoreC);
			}
			return Sum;
		}

		void Measure(const FOsdsVehicleDriverContext& C, double Speed, double Lateral)
		{
			const double ReleaseS = Move == EMove::Brake ? BrakeEndS : SteerS;
			// Under 5 m/s the slip angle is noise: a car braked to a stop counts as in line unless it slid there.
			const bool bMoving = FMath::Sqrt(Speed * Speed + Lateral * Lateral) > 5.0;
			const double Beta = bMoving ? FMath::RadiansToDegrees(FMath::Atan2(Lateral, Speed)) : 0.0;
			const double Yaw = FMath::RadiansToDegrees(C.Body.AngularVelocityRadPerSecond.Z);
			if (FMath::Abs(Beta) > Result.PeakBetaDeg)
			{
				Result.PeakBetaDeg = FMath::Abs(Beta);
				Result.PeakBetaAtS = T;
			}
			Result.PeakYawDegS = FMath::Max(Result.PeakYawDegS, FMath::Abs(Yaw));
			if (FMath::Abs(Beta) > InLineBetaDeg || FMath::Abs(Yaw) > InLineYawDegS) LastOutS = T;
			if (C.Sim.State.bEscActing) Result.EscS += Dt;

			for (int32 Axle = 0; Axle < 2; ++Axle)
			{
				double Use = 0.0;
				double Load = 0.0;
				for (int32 I = 2 * Axle; I < 2 * Axle + 2; ++I)
				{
					const FOsdsWheelState& W = C.Sim.State.Wheels[I];
					if (!W.bContact) continue;
					const double X = W.LongitudinalForceN / FMath::Max(W.LimitForwardN, 1.0);
					const double Y = W.LateralForceN / FMath::Max(W.LimitSideN, 1.0);
					Use += W.LoadN * FMath::Sqrt(X * X + Y * Y);
					Load += W.LoadN;
					Result.LeastHeatGrip[Axle] = FMath::Min(Result.LeastHeatGrip[Axle], W.HeatGrip);
					if (bMoving && Speed > 5.0 && W.SlipRatio < -0.7 && Result.LockAtS[Axle] < 0.0) Result.LockAtS[Axle] = T;
				}
				Use = Load > 1.0 ? Use / Load : 0.0;
				Result.GripUse[Axle] = FMath::Max(Result.GripUse[Axle], Use);
				if (Use > 0.98 && Result.FullGripAtS[Axle] < 0.0) Result.FullGripAtS[Axle] = T;
				Result.MaxTreadC[Axle] = FMath::Max(Result.MaxTreadC[Axle], TreadC(C, Axle));
			}
			const TArray<double>& Area = C.Sim.GetCar().DownforceAreaM2ByAxle;
			if (Area.Num() >= 2 && Area[0] > 0.0 && Area[1] > 0.0)
			{
				const double Front = Area[0] * C.Sim.State.AeroHeightGain[0];
				const double Share = Front / FMath::Max(Front + Area[1] * C.Sim.State.AeroHeightGain[1], 1e-9);
				Result.AeroFrontMin = FMath::Min(Result.AeroFrontMin, Share);
				Result.AeroFrontMax = FMath::Max(Result.AeroFrontMax, Share);
			}

			const bool bSpun = FMath::Abs(Beta) > 60.0;
			const bool bSettled = T > ReleaseS && T - FMath::Max(LastOutS, ReleaseS) > 1.0;
			if (bSpun || bSettled || T >= ReleaseS + WatchS)
			{
				Result.EndMph = Speed / SweepMphToMps;
				if (bSettled) Result.BackS = FMath::Max(LastOutS - ReleaseS, 0.0);
				Result.bCompleted = true;
				bDone = true;
			}
		}
	};

	/** The shaper's view of the car, as AOsdsVehicle::GetVehicleSetup gives the player. */
	void SweepSetup(FAutomationTestBase& Test, const FString& CarId, const FOsdsCarDefinition& Car, FOsdsVehicleSetup& Out)
	{
		Out.WheelbaseM = Car.WheelbaseM;
		Out.CenterOfMassToFrontAxleM = Car.WheelbaseM * (1.0 - Car.FrontWeightFraction);
		Out.ParkingRackAngleRad = FMath::DegreesToRadians(Car.ParkingRackAngleDeg);
		Out.SteeringAssistLateralG = Car.SteeringAssistLateralG;
		Out.SteeringSlipLimitSurplusRad = FMath::DegreesToRadians(Car.SteeringSlipLimitSurplusDeg);
		Out.MassKg = Car.StartMassKg();
		for (const double Area : Car.DownforceAreaM2ByAxle) Out.DownforceAreaM2 += FMath::Max(Area, 0.0);
		FOsdsCarPresentationProfile Profile;
		FString Error;
		if (OsdsPresentationProfiles::Load(CarId, Profile, Error))
		{
			Out.SteeringRatio = Profile.SteeringRatio;
		}
		else
		{
			// A bench car with no model to show (audittt, meridian_z).
			Out.SteeringRatio = 15.0;
			Test.AddInfo(FString::Printf(TEXT("INPUTSWEEP %s has no presentation profile: steering ratio 15:1 (estimate)"), *CarId));
		}
		Out.SteeringLockTurns = Car.SteeringLockTurns;
	}

	FSweepResult Run(const FOsdsCarDefinition& Car, const FOsdsVehicleSetup& Setup, double Mph, EDevice Device, EMove Move, ESetup Tyres)
	{
		TSharedRef<FSweepDriver> Driver = MakeShared<FSweepDriver>();
		Driver->Device = Device;
		Driver->Move = Move;
		Driver->Tyres = Tyres;
		Driver->Dt = OsdsShippingFixedStepS;
		Driver->TargetMps = Mph * SweepMphToMps;
		Driver->Setup = Setup;
		FOsdsCarDefinition Used = Car;
		if (Tyres == ESetup::FixedAero)
		{
			for (double& Exponent : Used.AeroRideHeightExponent) Exponent = 0.0;
			Used.AeroStallHeightM = 0.0;
		}
		FOsdsVehicleBenchWorld World(OsdsShippingFixedStepS);
		if (!World.IsValid() || World.SpawnVehicle(Used, FVector3d(0.0, 0.0, 0.15), [Driver](FOsdsVehicleDriverContext& C) { Driver->Step(C); }) == nullptr)
		{
			return Driver->Result;
		}
		World.RunUntil([&Driver]() { return Driver->bDone.load(); }, 15.0);
		return Driver->Result;
	}

	bool Sweep(FAutomationTestBase& Test, const TCHAR* CarId)
	{
		FOsdsCarDefinition Car;
		FOsdsVehicleSetup Setup;
		if (!OsdsLoadBenchCar(Test, CarId, Car)) return false;
		SweepSetup(Test, CarId, Car, Setup);
		TArray<double> Speeds = { 60.0, 100.0, 150.0 };
		if (FString(CarId) == TEXT("formulacar")) Speeds.Add(190.0);
		TArray<ESetup> Setups = { ESetup::Cold, ESetup::Warm };
		if (Car.AeroRideHeightExponent.ContainsByPredicate([](double N) { return N != 0.0; })) Setups.Add(ESetup::FixedAero);

		FSweepTotal Count;
		for (const double Mph : Speeds)
		{
			for (const EDevice Device : { EDevice::Key, EDevice::Pad, EDevice::Wheel })
			{
				for (const EMove Move : { EMove::Hold, EMove::Lift, EMove::Brake, EMove::Power, EMove::Flick })
				{
					for (const ESetup Tyres : Setups)
					{
						const FSweepResult R = Run(Car, Setup, Mph, Device, Move, Tyres);
						const FString Label = FString::Printf(TEXT("%s %.0f mph %s %s, %s"), CarId, Mph, Name(Device), Name(Move), Name(Tyres));
						Test.TestTrue(*FString::Printf(TEXT("%s: the run completed"), *Label), R.bCompleted);
						if (!R.bCompleted) continue;
						Count.Add(R, Mph);
						const FString Line = FString::Printf(TEXT("INPUTSWEEP %s: %s | beta %.1f deg at %.2f s, yaw %.1f deg/s, rack %.2f deg, back %s, %.0f to %.0f mph%s")
							TEXT(" | tread C F %.0f>%.0f R %.0f>%.0f, heat grip F %.3f R %.3f | grip used F %.2f R %.2f, full at F %.2f R %.2f s, locked at F %.2f R %.2f s | aero front %.2f-%.2f | ESC %.2f s"),
							*Label, R.Passes() ? TEXT("ok") : TEXT("OVER"), R.PeakBetaDeg, R.PeakBetaAtS, R.PeakYawDegS, R.PeakRackDeg,
							R.BackS >= 0.0 ? *FString::Printf(TEXT("%.2f s"), R.BackS) : TEXT("never"), R.StartMph, R.EndMph,
							R.HeldSpeed(Mph) ? TEXT("") : TEXT(" (cannot hold this speed, not in the total)"),
							R.StartTreadC[0], R.MaxTreadC[0], R.StartTreadC[1], R.MaxTreadC[1], R.LeastHeatGrip[0], R.LeastHeatGrip[1],
							R.GripUse[0], R.GripUse[1], R.FullGripAtS[0], R.FullGripAtS[1], R.LockAtS[0], R.LockAtS[1],
							R.AeroFrontMax > 0.0 ? R.AeroFrontMin : 0.0, R.AeroFrontMax, R.EscS);
						Test.AddInfo(Line);
						UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
					}
				}
			}
		}
		// scripts\check.ps1 -CVars osds.Steer.CatchTaper=0 runs the sweep with the old opposite lock.
		const IConsoleVariable* Taper = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Steer.CatchTaper"));
		const FString Total = FString::Printf(TEXT("INPUTSWEEP %s total (CatchTaper %d): %d of %d runs in the mark (body slip under %.0f deg, back in line within %.0f s; both estimates); %d runs could not hold the speed and are left out"),
			CarId, Taper ? Taper->GetInt() : -1, Count.Good, Count.Runs, PassBetaDeg, PassBackS, Count.TooSlow);
		Test.AddInfo(Total);
		UE_LOG(LogTemp, Display, TEXT("%s"), *Total);
		return true;
	}
}

// The total counts only runs at the speed it names.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsInputSweepTotalTest, "OSDS.Vehicle.InputSweepTotal", OsdsInputSweep::SweepFlags)
bool FOsdsInputSweepTotalTest::RunTest(const FString&)
{
	OsdsInputSweep::FSweepResult Run;
	Run.bCompleted = true;
	Run.PeakBetaDeg = 3.0;
	Run.BackS = 0.5;
	OsdsInputSweep::FSweepTotal Count;
	Run.StartMph = 149.0;
	Count.Add(Run, 150.0);
	Run.StartMph = 140.0; // slowed to 140 mph before the input: a good result, but not at 150
	Count.Add(Run, 150.0);
	Run.StartMph = 150.0;
	Run.PeakBetaDeg = 40.0;
	Count.Add(Run, 150.0);
	TestEqual(TEXT("two runs at the test speed"), Count.Runs, 2);
	TestEqual(TEXT("one of them in the mark"), Count.Good, 1);
	TestEqual(TEXT("one run too slow, counted apart"), Count.TooSlow, 1);
	return true;
}

#define OSDS_INPUT_SWEEP(CarIdent) \
	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsInputSweep_##CarIdent, "OSDS.Vehicle.InputSweep." #CarIdent, OsdsInputSweep::SweepFlags) \
	bool FOsdsInputSweep_##CarIdent::RunTest(const FString&) { return OsdsInputSweep::Sweep(*this, TEXT(#CarIdent)); }

OSDS_INPUT_SWEEP(carboncoupe)
OSDS_INPUT_SWEEP(audittt)
OSDS_INPUT_SWEEP(camaro87)
OSDS_INPUT_SWEEP(crv25)
OSDS_INPUT_SWEEP(formulacar)
OSDS_INPUT_SWEEP(gt1)
OSDS_INPUT_SWEEP(meridian_z)
OSDS_INPUT_SWEEP(mini15s)
OSDS_INPUT_SWEEP(model3)
OSDS_INPUT_SWEEP(mustang65)
OSDS_INPUT_SWEEP(nb1999)
OSDS_INPUT_SWEEP(nb2001)
OSDS_INPUT_SWEEP(nb2001_lowered)
OSDS_INPUT_SWEEP(nextgenstock)
OSDS_INPUT_SWEEP(odyssey18)
OSDS_INPUT_SWEEP(ovalcar)
OSDS_INPUT_SWEEP(porsche992)
OSDS_INPUT_SWEEP(prototype)
OSDS_INPUT_SWEEP(stockcar)

#undef OSDS_INPUT_SWEEP

#endif
