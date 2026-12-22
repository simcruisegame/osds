// Copyright OSDS contributors. All Rights Reserved.

// Cornering at speed (4.3, the owner: "the cars at speed lost control easily, especially the Formula 1
// cars"). Three benches on the flat pad, each at a set speed:
//  - Ramp: the road wheels turned slowly (1 deg/s) holding the speed, to the grip limit. The peak
//    lateral g, and how the limit ends (the rear lets go first: a spin; the front: a plough).
//  - Step: the wheels stepped in 0.15 s to the angle the ramp needed for half its peak, held 3 s.
//  - Keys: the right-arrow key held 2 s through the player's shaper, then let go.
// Every run logs per-axle load, slip angle and the aero load that reaches the tyres.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsDriverShaping.h"
#include "Tests/VehicleBenchWorld.h"
#include "Tests/VehicleBenches.h"
#include "Vehicle/OsdsTyreHeat.h"
#include "Vehicle/OsdsUnits.h"
#include "Vehicle/OsdsVehicleDynamics.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"

#include <atomic>

namespace
{
	constexpr EAutomationTestFlags HighSpeedFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;
	constexpr double Gravity = OsdsUnits::StandardGravityMps2;
	constexpr double Tau = 2.0 * UE_DOUBLE_PI;
	constexpr double MphToMps = 0.44704;

	double MoveToward(double From, double To, double Delta)
	{
		return FMath::Abs(To - From) <= Delta ? To : From + FMath::Sign(To - From) * Delta;
	}

	enum class ECornerMode : uint8 { Ramp, Step, Keys, Warm };

	struct FCornerResult
	{
		bool bCompleted = false;
		bool bSpun = false;
		/** Ramp: the best 0.5 s mean lateral g, and the speed, rack and state there. */
		double PeakG = 0.0;
		double SpeedAtPeakMps = 0.0;
		double RackAtPeakDeg = 0.0;
		double RackAtHalfDeg = 0.0;
		double RackAt90Deg = 0.0;
		/** Warm: the four treads' mean working temperature (C, 0.7 skin + 0.3 core, as the grip weighs it)
		 *  every 30 s, and the least heat grip at the end. */
		TArray<double> TreadC;
		double EndHeatGrip = 1.0;
		double EndTreadWear = 0.0;
		FString WarmTrace;
		double FrontSlipDeg = 0.0;
		double RearSlipDeg = 0.0;
		double FrontLoadN = 0.0;
		double RearLoadN = 0.0;
		double OuterRearLoadN = 0.0;
		double AeroOnTyresN = 0.0;
		/** How the ramp ended: "spin" (the rear let go first), "plough" (the front) or "rack". */
		FString End;
		/** Step and keys. */
		double PeakBetaDeg = 0.0;
		double PeakYawDegS = 0.0;
		double SteadyYawDegS = 0.0;
		double YawOvershoot = 0.0;
		double FinalBetaDeg = 0.0;
		double FinalYawDegS = 0.0;
	};

	struct FCornerDriver
	{
		double TractionPedal = 1.0;
		ECornerMode Mode = ECornerMode::Ramp;
		bool bEscOff = false;
		double Dt = 1.0 / 360.0;
		double TargetSpeed = 44.7;
		double StepRackRad = 0.0;
		FOsdsVehicleSetup Setup;
		FOsdsDriverShaper Shaper;
		int32 State = 0;
		double T = 0.0;
		double SpeedI = 0.0;
		double Gas = 0.0;
		double RackRad = 0.0;
		FVector3d LastVelocity = FVector3d::ZeroVector;
		struct FSample { double T, LatG, Speed, Rack, Beta, FrontSlip, RearSlip, FrontLoad, RearLoad, OuterRear, Aero, Yaw; };
		TArray<FSample> Samples;
		std::atomic<bool> bDone{ false };
		FCornerResult Result;

		void Step(FOsdsVehicleDriverContext& C)
		{
			C.Controls = FOsdsVehicleControls();
			if (bDone) return;
			T += Dt;
			// The ramp measures the bare tyres; the step and the keys drive as the player does, with the
			// stability switch on (it acts only on a car that has stability control).
			C.Sim.bStabilityControlSwitch = Mode != ECornerMode::Ramp && !bEscOff;
			const FOsdsCarDefinition& Car = C.Sim.GetCar();
			const FVector3d Forward = C.Body.Rotation.RotateVector(FVector3d::UnitX());
			const FVector3d Right = C.Body.Rotation.RotateVector(FVector3d::UnitY());
			const double Speed = C.Body.LinearVelocityMps.Dot(Forward);
			const double Lateral = C.Body.LinearVelocityMps.Dot(Right);
			C.Controls.bDirectRack = true;
			C.Controls.RackAngleRad = 0.0;
			auto HoldSpeed = [&](double Want)
			{
				SpeedI = FMath::Clamp(SpeedI + (Want - Speed) * Dt * 0.3, 0.0, 0.9);
				Gas = FMath::Clamp((Want - Speed) * 0.65 + SpeedI, 0.0, 1.0);
				C.Controls.Throttle = Gas;
				C.Controls.Brake = FMath::Clamp((Speed - Want - 1.0) * 0.2, 0.0, 0.5);
			};
			switch (State)
			{
			case 0:
				// Settle, then roll at the test speed in the lowest gear under the upshift point.
				if (T >= 0.5)
				{
					C.Body.LinearVelocityMps = Forward * TargetSpeed;
					C.bBodyStateChanged = true;
					for (FOsdsWheelState& Wheel : C.Sim.State.Wheels) Wheel.AngularSpeedRadPerSecond = TargetSpeed / C.Sim.GetTireRadiusM();
					int32 Gear = Car.ForwardGearRatios.Num() - 1;
					for (int32 G = 0; G < Car.ForwardGearRatios.Num(); ++G)
					{
						if (TargetSpeed / C.Sim.GetTireRadiusM() * Car.ForwardGearRatios[G] * Car.FinalDriveRatio * 60.0 / Tau < 0.92 * Car.AutomaticUpshiftSpeedRpm)
						{
							Gear = G;
							break;
						}
					}
					C.Sim.State.Gear = Gear;
					C.Sim.State.EngineOmegaRadPerSecond = TargetSpeed / C.Sim.GetTireRadiusM() * Car.ForwardGearRatios[Gear] * Car.FinalDriveRatio;
					C.Sim.State.EngineRpm = C.Sim.State.EngineOmegaRadPerSecond * 60.0 / Tau;
					// The warm-up starts as the game does: parked at the air's 20 C, tyres on their blankets if any.
					if (Mode == ECornerMode::Warm) C.Sim.SetWheelHeat(OsdsTyreHeat::Parked(Car, 20.0));
					State = 1;
					T = 0.0;
				}
				break;
			case 1:
				HoldSpeed(TargetSpeed);
				if (T >= 2.0) { State = 2; T = 0.0; }
				break;
			case 2:
			{
				const double Beta = OsdsUnits::ToDegrees(FMath::Atan2(Lateral, FMath::Max(FMath::Abs(Speed), 0.5)));
				const double Yaw = OsdsUnits::ToDegrees(C.Body.AngularVelocityRadPerSecond.Z);
				// Right turns (a positive rack): Unreal's yaw rate is positive turning right.
				if (Mode == ECornerMode::Ramp)
				{
					HoldSpeed(TargetSpeed);
					RackRad = OsdsUnits::ToRadians(1.0) * T;
					C.Controls.RackAngleRad = RackRad;
				}
				else if (Mode == ECornerMode::Step)
				{
					C.Controls.Throttle = Gas;
					RackRad = StepRackRad * FMath::Clamp(T / 0.15, 0.0, 1.0);
					C.Controls.RackAngleRad = RackRad;
				}
				else if (Mode == ECornerMode::Warm)
				{
					// A pushing lap in miniature: 6 s in a corner at 90 % of the limit, then the straight:
					// a hard stop to 60 % of the speed (half pedal), then back up to speed.
					const double LapT = FMath::Fmod(T, 12.0);
					const bool bCorner = LapT < 6.0;
					const bool bBraking = LapT >= 6.6 && LapT < 8.1 && Speed > 0.6 * TargetSpeed;  // after the rack is back to centre
					HoldSpeed(bBraking ? 0.6 * TargetSpeed : TargetSpeed);
					// A driver feeds the throttle in out of the slow part (no traction control): back off as the
					// rears pass about 8 % slip, come back at 1 pedal per second (as the CarTrack launch).
					{
						const double RearSlip = FMath::Max(C.Sim.State.Wheels[2].SlipRatio, C.Sim.State.Wheels[3].SlipRatio);
						TractionPedal = FMath::Clamp(TractionPedal + Dt * (RearSlip > 0.08 ? -4.0 : 1.0), 0.2, 1.0);
						C.Controls.Throttle = FMath::Min(C.Controls.Throttle, TractionPedal);
					}
					if (bBraking)
					{
						C.Controls.Throttle = 0.0;
						C.Controls.Brake = 0.5;
					}
					RackRad = MoveToward(RackRad, bCorner ? StepRackRad : 0.0, OsdsUnits::ToRadians(10.0) * Dt);
					C.Controls.RackAngleRad = RackRad;
					if (FMath::Fmod(T + 0.5 * Dt, 30.0) < Dt)
					{
						double Sum = 0.0;
						for (const FOsdsWheelState& W : C.Sim.State.Wheels) Sum += 0.7 * W.Heat.SurfaceC + 0.3 * W.Heat.CoreC;
						Result.TreadC.Add(Sum / 4.0);
						double Skin = 0.0, Core = 0.0;
						for (const FOsdsWheelState& W : C.Sim.State.Wheels) { Skin += W.Heat.SurfaceC / 4.0; Core += W.Heat.CoreC / 4.0; }
						double MeanG = 0.0;
						const int32 Count = FMath::Min(Samples.Num(), FMath::RoundToInt32(12.0 / Dt));
						for (int32 I = Samples.Num() - Count; I < Samples.Num(); ++I) MeanG += FMath::Abs(Samples[I].LatG) / FMath::Max(Count, 1);
						Result.WarmTrace += FString::Printf(TEXT(" [t %.0f v %.1f g12 %.2f skin %.0f core %.0f]"), T, Speed, MeanG, Skin, Core);
					}
					Result.EndHeatGrip = 1.0;
					for (const FOsdsWheelState& W : C.Sim.State.Wheels) Result.EndHeatGrip = FMath::Min(Result.EndHeatGrip, W.HeatGrip);
					Result.EndTreadWear = 0.0;
					for (const FOsdsWheelState& W : C.Sim.State.Wheels) Result.EndTreadWear = FMath::Max(Result.EndTreadWear, W.Heat.TreadWear);
				}
				else
				{
					// The player: the throttle held where it was, the right key held 2 s, then let go.
					C.Controls.Throttle = Gas;
					FOsdsDriveTelemetry Tel;
					Tel.BodyVelocityMps = FVector(C.Body.Rotation.UnrotateVector(C.Body.LinearVelocityMps));
					Tel.BodyAngularVelocityRadPerS = FVector(C.Body.Rotation.UnrotateVector(C.Body.AngularVelocityRadPerSecond));
					FOsdsRawControls Raw;
					Raw.KeySteer = T < 2.0 ? 1.0 : 0.0;
					RackRad = Shaper.Update(Setup, Tel, Raw, Dt).RackAngleRad;
					C.Controls.RackAngleRad = RackRad;
				}
				FSample S;
				S.T = T;
				S.Speed = Speed;
				// The body's acceleration across the car (positive toward the right, the inside of the turn).
				S.LatG = Samples.Num() > 0 ? (C.Body.LinearVelocityMps - LastVelocity).Dot(Right) / Dt / Gravity : 0.0;
				LastVelocity = C.Body.LinearVelocityMps;
				S.Rack = OsdsUnits::ToDegrees(RackRad);
				S.Beta = Beta;
				S.Yaw = Yaw;
				const FOsdsWheelState* W = C.Sim.State.Wheels;
				S.FrontSlip = OsdsUnits::ToDegrees(0.5 * (FMath::Abs(W[0].SlipAngleRad) + FMath::Abs(W[1].SlipAngleRad)));
				S.RearSlip = OsdsUnits::ToDegrees(0.5 * (FMath::Abs(W[2].SlipAngleRad) + FMath::Abs(W[3].SlipAngleRad)));
				S.FrontLoad = W[0].LoadN + W[1].LoadN;
				S.RearLoad = W[2].LoadN + W[3].LoadN;
				S.OuterRear = FMath::Max(W[2].LoadN, W[3].LoadN);
				S.Aero = S.FrontLoad + S.RearLoad - Car.MassKg * Gravity;
				Samples.Add(S);
				Result.PeakBetaDeg = FMath::Max(Result.PeakBetaDeg, FMath::Abs(Beta));
				Result.PeakYawDegS = FMath::Max(Result.PeakYawDegS, FMath::Abs(Yaw));
				if (FMath::Abs(Beta) > 15.0) Result.bSpun = true;
				const bool bEnd = Mode == ECornerMode::Ramp
					? (FMath::Abs(Beta) > 10.0 || RackRad > OsdsUnits::ToRadians(25.0) || Speed < 0.7 * TargetSpeed)
					: Mode == ECornerMode::Warm ? (T >= 180.0 || FMath::Abs(Beta) > 30.0)
					: (T >= (Mode == ECornerMode::Step ? 3.5 : 5.0) || FMath::Abs(Beta) > 30.0);
				if (bEnd)
				{
					if (Mode == ECornerMode::Warm && T < 180.0)
					{
						const FOsdsWheelState* EW = C.Sim.State.Wheels;
						Result.WarmTrace += FString::Printf(TEXT(" [END t %.2f lap %.2f v %.1f beta %.1f rack %.2f deg gas %.2f brake %.2f slip ratio %.2f %.2f %.2f %.2f, slip angle F %.1f R %.1f deg]"),
							T, FMath::Fmod(T, 12.0), Speed, Beta, OsdsUnits::ToDegrees(RackRad), C.Controls.Throttle, C.Controls.Brake,
							EW[0].SlipRatio, EW[1].SlipRatio, EW[2].SlipRatio, EW[3].SlipRatio,
							OsdsUnits::ToDegrees(0.5 * (FMath::Abs(EW[0].SlipAngleRad) + FMath::Abs(EW[1].SlipAngleRad))),
							OsdsUnits::ToDegrees(0.5 * (FMath::Abs(EW[2].SlipAngleRad) + FMath::Abs(EW[3].SlipAngleRad))));
					}
					Finish(Beta, Yaw);
					return;
				}
				break;
			}
			default:
				break;
			}
		}

		void Finish(double Beta, double Yaw)
		{
			Result.FinalBetaDeg = Beta;
			Result.FinalYawDegS = Yaw;
			const int32 Window = FMath::Max(1, FMath::RoundToInt32(0.5 / Dt));
			if (Mode == ECornerMode::Ramp)
			{
				int32 PeakIndex = -1;
				double Sum = 0.0;
				for (int32 I = 0; I < Samples.Num(); ++I)
				{
					Sum += Samples[I].LatG;
					if (I >= Window) Sum -= Samples[I - Window].LatG;
					// Only while the car still runs near the test speed and has not begun to slide.
					if (I >= Window - 1 && FMath::Abs(Samples[I].Beta) < 6.0 && Samples[I].Speed > 0.9 * TargetSpeed && Sum / Window > Result.PeakG)
					{
						Result.PeakG = Sum / Window;
						PeakIndex = I;
					}
				}
				if (PeakIndex >= 0)
				{
					const FSample& P = Samples[PeakIndex];
					Result.SpeedAtPeakMps = P.Speed;
					Result.RackAtPeakDeg = P.Rack;
					Result.FrontSlipDeg = P.FrontSlip;
					Result.RearSlipDeg = P.RearSlip;
					Result.FrontLoadN = P.FrontLoad;
					Result.RearLoadN = P.RearLoad;
					Result.OuterRearLoadN = P.OuterRear;
					Result.AeroOnTyresN = P.Aero;
					for (const FSample& S : Samples)
					{
						if (S.LatG >= 0.5 * Result.PeakG) { Result.RackAtHalfDeg = S.Rack; break; }
					}
					for (const FSample& S : Samples)
					{
						if (S.LatG >= 0.9 * Result.PeakG) { Result.RackAt90Deg = S.Rack; break; }
					}
				}
				// Past the peak: the car turning in (beta toward the inside, positive in a right turn
				// is the nose in) with the rear sliding more than the front is a spin.
				const FSample& L = Samples.Last();
				Result.End = FMath::Abs(L.Beta) > 10.0 ? (L.RearSlip > L.FrontSlip ? TEXT("spin") : TEXT("plough"))
					: (L.Speed < 0.7 * TargetSpeed ? TEXT("slowed") : TEXT("rack"));
				Result.bSpun = Result.End == TEXT("spin");
			}
			else
			{
				double Steady = 0.0;
				int32 N = 0;
				for (const FSample& S : Samples)
				{
					if (Mode == ECornerMode::Step ? S.T >= 2.5 : (S.T >= 1.5 && S.T < 2.0)) { Steady += S.Yaw; ++N; }
				}
				Result.SteadyYawDegS = N > 0 ? Steady / N : 0.0;
				Result.YawOvershoot = FMath::Abs(Result.SteadyYawDegS) > 0.1 ? Result.PeakYawDegS / FMath::Abs(Result.SteadyYawDegS) - 1.0 : 0.0;
			}
			Result.bCompleted = Samples.Num() > Window;
			bDone = true;
		}
	};

	FOsdsVehicleSetup SetupFor(const FOsdsCarDefinition& Car)
	{
		FOsdsVehicleSetup Setup;
		Setup.WheelbaseM = Car.WheelbaseM;
		Setup.CenterOfMassToFrontAxleM = Car.WheelbaseM * (1.0 - Car.FrontWeightFraction);
		Setup.ParkingRackAngleRad = FMath::DegreesToRadians(Car.ParkingRackAngleDeg);
		Setup.SteeringAssistLateralG = Car.SteeringAssistLateralG;
		Setup.SteeringSlipLimitSurplusRad = FMath::DegreesToRadians(Car.SteeringSlipLimitSurplusDeg);
		Setup.MassKg = Car.StartMassKg(); // with the start fuel, as AOsdsVehicle gives the player's shaper
		for (const double Area : Car.DownforceAreaM2ByAxle) Setup.DownforceAreaM2 += FMath::Max(Area, 0.0);
		return Setup;
	}

	FCornerResult RunCorner(const FOsdsCarDefinition& Car, ECornerMode Mode, double SpeedMps, double StepRackDeg = 0.0, bool bEscOff = false)
	{
		TSharedRef<FCornerDriver> Driver = MakeShared<FCornerDriver>();
		Driver->Mode = Mode;
		Driver->bEscOff = bEscOff;
		Driver->Dt = OsdsShippingFixedStepS;
		Driver->TargetSpeed = SpeedMps;
		Driver->StepRackRad = OsdsUnits::ToRadians(StepRackDeg);
		Driver->Setup = SetupFor(Car);
		FOsdsVehicleBenchWorld World(OsdsShippingFixedStepS);
		if (!World.IsValid() || World.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.15), [Driver](FOsdsVehicleDriverContext& C) { Driver->Step(C); }) == nullptr)
		{
			return Driver->Result;
		}
		World.RunUntil([&Driver]() { return Driver->bDone.load(); }, Mode == ECornerMode::Warm ? 200.0 : 60.0);
		return Driver->Result;
	}

	struct FCornerCase
	{
		const TCHAR* CarId;
		double Mph;
		/** Published (or estimated, as named) lateral g band at this speed. */
		double MinG;
		double MaxG;
	};

	bool RunCornerCase(FAutomationTestBase& Test, const FCornerCase& Case)
	{
		FOsdsCarDefinition Car;
		if (!OsdsLoadBenchCar(Test, Case.CarId, Car)) return false;
		const double Speed = Case.Mph * MphToMps;
		const FCornerResult Ramp = RunCorner(Car, ECornerMode::Ramp, Speed);
		const FCornerResult Step = Ramp.RackAtHalfDeg > 0.0 ? RunCorner(Car, ECornerMode::Step, Speed, Ramp.RackAtHalfDeg) : FCornerResult();
		const FCornerResult Keys = RunCorner(Car, ECornerMode::Keys, Speed);
		Test.AddInfo(FString::Printf(TEXT("HIGHSPEED %s %.0f mph ramp: peak %.2f g at %.0f mph rack %.2f deg slip F %.2f R %.2f deg, load F %.0f R %.0f outer-rear %.0f N, aero on tyres %.0f N, end %s"),
			Case.CarId, Case.Mph, Ramp.PeakG, Ramp.SpeedAtPeakMps / MphToMps, Ramp.RackAtPeakDeg, Ramp.FrontSlipDeg, Ramp.RearSlipDeg,
			Ramp.FrontLoadN, Ramp.RearLoadN, Ramp.OuterRearLoadN, Ramp.AeroOnTyresN, *Ramp.End));
		Test.AddInfo(FString::Printf(TEXT("HIGHSPEED %s %.0f mph step %.2f deg: yaw %.1f deg/s steady, overshoot %.2f, peak beta %.1f deg, spun %d"),
			Case.CarId, Case.Mph, Ramp.RackAtHalfDeg, Step.SteadyYawDegS, Step.YawOvershoot, Step.PeakBetaDeg, Step.bSpun ? 1 : 0));
		Test.AddInfo(FString::Printf(TEXT("HIGHSPEED %s %.0f mph keys held 2 s: yaw %.1f deg/s, peak beta %.1f deg, end beta %.1f yaw %.1f, spun %d"),
			Case.CarId, Case.Mph, Keys.SteadyYawDegS, Keys.PeakBetaDeg, Keys.FinalBetaDeg, Keys.FinalYawDegS, Keys.bSpun ? 1 : 0));
		Test.TestTrue(FString::Printf(TEXT("%s ramp at %.0f mph completed"), Case.CarId, Case.Mph), Ramp.bCompleted && Ramp.PeakG > 0.0);
		Test.TestTrue(FString::Printf(TEXT("%s holds %.2f-%.2f g at %.0f mph (%.2f)"), Case.CarId, Case.MinG, Case.MaxG, Case.Mph, Ramp.PeakG),
			Ramp.PeakG >= Case.MinG && Ramp.PeakG <= Case.MaxG);
		Test.TestTrue(FString::Printf(TEXT("%s step steer at %.0f mph does not spin (peak beta %.1f)"), Case.CarId, Case.Mph, Step.PeakBetaDeg),
			Step.bCompleted && !Step.bSpun && Step.PeakBetaDeg < 5.0);
		Test.TestTrue(FString::Printf(TEXT("%s full key at %.0f mph does not spin (peak beta %.1f)"), Case.CarId, Case.Mph, Keys.PeakBetaDeg),
			Keys.bCompleted && !Keys.bSpun && Keys.PeakBetaDeg < 10.0 && FMath::Abs(Keys.FinalYawDegS) < 3.0);
		return true;
	}
}

// Bands. Formula car: about 4-5 g in fast corners and up to 6 g at the fastest (formula1.com, "How much
// g-force do F1 drivers experience?", secondary); the model's downforce is an estimate, so the low end is
// wide. Oval and prototype cars: published peaks of 3-4 g (estimate from series reports). GT and stock
// cars: about 1.4-2.5 g (estimate). Road cars without aero: their skidpad g, a little less at speed.
#define OSDS_HIGHSPEED_CASE(CarIdent, Mph, MinG, MaxG) \
	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsHighSpeed_##CarIdent##_##Mph, "OSDS.Vehicle.HighSpeed." #CarIdent "." #Mph, HighSpeedFlags) \
	bool FOsdsHighSpeed_##CarIdent##_##Mph::RunTest(const FString&) { return RunCornerCase(*this, { TEXT(#CarIdent), Mph, MinG, MaxG }); }

OSDS_HIGHSPEED_CASE(formulacar, 100, 2.2, 3.4)
OSDS_HIGHSPEED_CASE(formulacar, 150, 3.0, 4.6)
OSDS_HIGHSPEED_CASE(formulacar, 200, 3.8, 5.6)
OSDS_HIGHSPEED_CASE(ovalcar, 150, 2.8, 4.4)
OSDS_HIGHSPEED_CASE(prototype, 150, 2.2, 3.4)
OSDS_HIGHSPEED_CASE(gt1, 150, 1.8, 2.8)
OSDS_HIGHSPEED_CASE(nextgenstock, 150, 1.7, 2.6)
OSDS_HIGHSPEED_CASE(porsche992, 100, 0.85, 1.15)
OSDS_HIGHSPEED_CASE(porsche992, 150, 0.85, 1.15)
OSDS_HIGHSPEED_CASE(model3, 100, 0.7, 1.0)

// The benches' full key asks for the player's steering range: the air's load is shared over the car's weight with
// its start fuel, which the race cars' files keep apart from the mass (formulacar 798 kg dry, 908 kg at the start).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsHighSpeedSetupWeight, "OSDS.Vehicle.HighSpeed.SetupWeight", HighSpeedFlags)
bool FOsdsHighSpeedSetupWeight::RunTest(const FString&)
{
	for (const TCHAR* CarId : { TEXT("formulacar"), TEXT("ovalcar"), TEXT("stockcar"), TEXT("porsche992") })
	{
		FOsdsCarDefinition Car;
		if (!OsdsLoadBenchCar(*this, CarId, Car)) return false;
		TestEqual(FString::Printf(TEXT("%s: the shaper gets the start weight"), CarId), SetupFor(Car).MassKg, Car.StartMassKg());
	}
	return true;
}

// Staggered tyres (the 911's 245 front, 305 rear) keep a rear-heavy car stable at speed with stability
// control off: a step to half the limit at 150 mph settles without a slide.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsHighSpeedNoEsc992, "OSDS.Vehicle.HighSpeed.NoEsc.porsche992", HighSpeedFlags)
bool FOsdsHighSpeedNoEsc992::RunTest(const FString&)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("porsche992"), Car)) return false;
	for (const double Mph : { 100.0, 150.0 })
	{
		const double Speed = Mph * MphToMps;
		const FCornerResult Ramp = RunCorner(Car, ECornerMode::Ramp, Speed);
		const FCornerResult Step = RunCorner(Car, ECornerMode::Step, Speed, Ramp.RackAtHalfDeg, true);
		AddInfo(FString::Printf(TEXT("HIGHSPEED porsche992 no ESC %.0f mph: ramp %.2f g end %s; step %.2f deg: yaw %.1f deg/s, overshoot %.2f, peak beta %.1f deg"),
			Mph, Ramp.PeakG, *Ramp.End, Ramp.RackAtHalfDeg, Step.SteadyYawDegS, Step.YawOvershoot, Step.PeakBetaDeg));
		TestTrue(*FString::Printf(TEXT("no-ESC step at %.0f mph settles (peak beta %.1f)"), Mph, Step.PeakBetaDeg),
			Step.bCompleted && !Step.bSpun && Step.PeakBetaDeg < 5.0);
	}
	return true;
}

// Tyre heat when pushing, in the formula car: off its 70 C blankets (2022 F1 rule), 6 s in a corner at 90 % of its
// grip, 6 s straight, for 3 min at 120 mph. With the 3 deg slick the side slide power is small (side force x speed
// x sin of the slip angle), and the air takes h = 5.9 + 3.7 v W/(m2 K) off the band (the forced-convection fit used
// in tyre thermal models; ours gives 190 at 54 m/s), so cornering alone lets the treads cool. A real lap's braking
// and traction slip are not here. The test holds the model to what is sound: no runaway heat, and the grip lost
// to a cooling tyre stays under 15 %. The temperatures are logged for the 4.4 thermal work.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsHighSpeedTyreWarmup, "OSDS.Vehicle.HighSpeed.TyreWarmup.formulacar", HighSpeedFlags)
bool FOsdsHighSpeedTyreWarmup::RunTest(const FString&)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("formulacar"), Car)) return false;
	const double Speed = 120.0 * MphToMps;
	const FCornerResult Ramp = RunCorner(Car, ECornerMode::Ramp, Speed);
	const FCornerResult Warm = RunCorner(Car, ECornerMode::Warm, Speed, Ramp.RackAt90Deg);
	FString Trace;
	for (const double C : Warm.TreadC) Trace += FString::Printf(TEXT(" %.0f"), C);
	AddInfo(FString::Printf(TEXT("HIGHSPEED formulacar warm-up at 120 mph, %.2f deg rack (90 %% of %.2f g): tread C every 30 s:%s; least heat grip %.3f; spun %d"),
		Ramp.RackAt90Deg, Ramp.PeakG, *Trace, Warm.EndHeatGrip, Warm.bSpun ? 1 : 0));
	AddInfo(FString::Printf(TEXT("HIGHSPEED warm trace%s"), *Warm.WarmTrace));
	TestTrue(TEXT("warm-up completed"), Warm.bCompleted && Warm.TreadC.Num() >= 6 && !Warm.bSpun);
	TestTrue(TEXT("treads stay under the window's top"), Warm.TreadC.Num() >= 6 && Warm.TreadC.Last() <= Car.TyreBestTempC + Car.TyreWindowHalfC);
	TestTrue(TEXT("a pushing driver keeps 85 % or more of the grip"), Warm.EndHeatGrip >= 0.85);
	// Wear: three minutes of pushing is about two laps of a stint of about 20-40 (estimate), so some
	// tread goes but well under a quarter of it.
	AddInfo(FString::Printf(TEXT("HIGHSPEED formulacar tread worn in 180 s: %.4f of the usable tread (most worn tyre)"), Warm.EndTreadWear));
	TestTrue(TEXT("pushing wears the tread"), Warm.EndTreadWear > 0.0);
	TestTrue(TEXT("three minutes use under a quarter of the tread"), Warm.EndTreadWear < 0.25);
	return true;
}

// Wear law and grip: the friction energy fills the tread's budget; a worn tread grips TyreWornGripLoss less.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTyreWearLaw, "OSDS.Vehicle.HighSpeed.TyreWearLaw", HighSpeedFlags)
bool FOsdsTyreWearLaw::RunTest(const FString&)
{
	FOsdsCarDefinition Car;
	Car.TyreTreadEnergyMJ = 10.0;
	Car.TyreWornGripLoss = 0.05;
	FOsdsWheelHeat Heat = OsdsTyreHeat::Warm(Car);
	OsdsTyreHeat::FInput In;
	In.SlidePowerW = 10000.0;
	In.SpeedMps = 50.0;
	In.LoadN = 4000.0;
	In.bContact = true;
	for (int32 I = 0; I < 500; ++I) OsdsTyreHeat::Step(Heat, Car, In, 0.1);  // 50 s at 10 kW = 0.5 MJ
	TestTrue(TEXT("0.5 MJ of a 10 MJ tread is 5 % worn"), FMath::IsNearlyEqual(Heat.TreadWear, 0.05, 1.0e-9));
	TestTrue(TEXT("new tread keeps full grip"), FMath::IsNearlyEqual(OsdsTyreHeat::WearGripScale(Car, 0.0), 1.0));
	TestTrue(TEXT("worn tread loses its stated grip"), FMath::IsNearlyEqual(OsdsTyreHeat::WearGripScale(Car, 1.0), 0.95));
	TestTrue(TEXT("on the cords grip falls fast"), OsdsTyreHeat::WearGripScale(Car, 1.2) < 0.86);
	TestTrue(TEXT("grip never falls under half"), OsdsTyreHeat::WearGripScale(Car, 5.0) >= 0.5);
	return true;
}

#endif
