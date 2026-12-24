// Copyright OSDS contributors. All Rights Reserved.

#include "Vehicle/OsdsVehicleSim.h"
#include "Gameplay/OsdsHaptics.h"
#include "Vehicle/OsdsWaterForces.h"
#include "Vehicle/OsdsSurfaceKind.h"
#include "Vehicle/OsdsSurfaces.h"

#include "Vehicle/OsdsVehicleDynamics.h"
#include "Vehicle/OsdsUnits.h"

namespace
{
	using OsdsDynamics::MoveToward;
	using OsdsDynamics::SmoothStep;

	constexpr double Tau = 2.0 * UE_DOUBLE_PI;
	constexpr double LockBlendRad = 3.0 * UE_DOUBLE_PI / 180.0;
	constexpr double KeyRackRateHighwayRadPerSecond = 12.0 * UE_DOUBLE_PI / 180.0;
	constexpr double KeyReturnRateMinimumRadPerSecond = 24.0 * UE_DOUBLE_PI / 180.0;
	constexpr double KeyReturnFactor = 1.6;
	constexpr double SteerDeadBand = 0.01;
	// Brake-based differential lock (estimates; no maker publishes its calibration). It works up to
	// 80 km/h, past 1 m/s of wheel surface speed over the partner, up to half the wheel's brake.
	constexpr double BrakeLockMaxSpeedMps = 22.2;
	constexpr double BrakeLockDeadBandMps = 1.0;
	constexpr double BrakeLockGainNmPerMps = 300.0;
	constexpr double BrakeLockMaxShare = 0.5;
	constexpr double ManualShiftClutchBufferS = 0.12;
	// Automatic clutch timing: a quick road-car shift (the pedal down in about 55 ms at the press rate,
	// a short hold, the clutch out over 0.2 s up and 0.25 s down), a blip of at most 0.15 s, and gear
	// steps of a multi-gear request 80 ms apart.
	constexpr double AutoClutchHoldS = 0.04;
	constexpr double AutoClutchUpReleaseS = 0.20;
	constexpr double AutoClutchLaunchSlip = 0.5;
	constexpr double AutoClutchLaunchReleaseS = 0.45; // out of neutral with the gas on
	constexpr double AutoClutchDownReleaseS = 0.25;
	constexpr double AutoClutchBlipMaxS = 0.15;
	constexpr double AutoClutchBlipBandRpm = 150.0;
	constexpr double ManualGearStepGapS = 0.08;
	constexpr int32 ManualShiftQueueMax = 3;
	// A planetary automatic's change up under power (bShiftUnderPower). First the drive moves over to the next gear's
	// clutch at the old speeds, then the engine comes down. The numbers are estimates (lab/cars/straight_line.py has them too).
	constexpr double PowerShiftTorquePhase = 0.3;   // the first phase's share of shift_seconds
	constexpr double PowerShiftSlowsEngine = 0.25;  // the next clutch carries at least this much of the engine's own drag over what it makes
	constexpr double PowerShiftWaitS = 1.0;         // the change waits for the engine no longer than this after it began

	// Traction control (Powertrain.gd): the slip read through a 20 ms low-pass
	// and a slew limit, proportional plus integral on the error, harder cut on
	// a large overshoot, cut changed no faster than an engine can.
	constexpr double TcFilterS = 0.02;
	/** Where the launch foot ends: 65 mph (estimate; past it these cars have more grip than power). */
	constexpr double LaunchFootEndMps = 29.0;
	constexpr double TcSlipSlewPerSecond = 100.0;
	constexpr double TcProportional = 0.15;
	constexpr double TcOvershoot = 0.05;
	constexpr double TcCutRateUp = 20.0;
	constexpr double TcCutRateDown = 6.0;

	// ABS modulator: integral gain on the slip error (1/s), a proportional dump
	// past the peak, and the slip it aims at relative to the peak.
	constexpr double AbsGainPerSecond = 20.0;
	constexpr double AbsProportional = 0.3;
	constexpr double AbsTargetOverPeak = 1.0;
	// The front wheels a little short of their peak braking slip, as ABS keeps them so the car still
	// steers: at the peak a TMeasy tyre has almost no side force left (a C8 at full lock under full
	// braking turned at 1-4 deg/s on Tail of the Dragon).
	constexpr double AbsFrontTargetOverPeak = 0.85;

	// Stability control (ESC), after van Zanten (Bosch ESP, SAE 2000-01-1633): it compares the car's
	// yaw rate with the one the steering asks for (a linear single-track model, held to what the tyres'
	// grip allows at this speed) and the body's side slip with a limit; past dead bands that leave
	// ordinary driving alone it brakes one wheel (the outer front against oversteer, the inner rear
	// against understeer) and cuts engine torque. The numbers are ours, not a maker's calibration.
	constexpr double EscFadeInLowMps = 3.0;          // active from about 11 km/h ...
	constexpr double EscFadeInHighMps = 6.0;         // ... fully from about 22 km/h
	constexpr double EscFrictionMargin = 1.1;        // the reference yaw rate stays within 1.1 mu g / v
	constexpr double EscYawDeadbandRadPerS = 0.05;   // oversteer dead band: 0.05 rad/s ...
	constexpr double EscYawDeadbandFraction = 0.15;  // ... plus 15 % of the reference
	constexpr double EscUnderDeadbandRadPerS = 0.10; // understeer: wider, it must not drag in a normal bend
	constexpr double EscUnderDeadbandFraction = 0.30;
	constexpr double EscBetaLowSpeedDeg = 8.0;       // side-slip limit at the CG, 8 deg slow ...
	constexpr double EscBetaHighSpeedDeg = 4.0;      // ... 4 deg at speed (ordinary cornering stays under 3)
	constexpr double EscBetaGainPerS = 2.0;          // rad/s of yaw error per rad of side slip past the limit
	constexpr double EscFilterS = 0.02;
	// The reference follows the steering with part of the lag of a car's yaw response (step-steer t90
	// about 0.2 s), so a quick turn-in is not read as understeer before the car has turned.
	constexpr double EscReferenceLagS = 0.06;
	// What counts as acting (and lights the lamp): a real brake pulse or a real engine cut.
	constexpr double EscActingBrakeNm = 100.0;
	constexpr double EscActingCut = 0.1;
	constexpr double EscOverGainNmPerRadPerS = 4000.0;
	constexpr double EscUnderGainNmPerRadPerS = 2500.0;
	constexpr double EscFrontBrakeShare = 0.7;       // at most this share of a wheel's full brake
	constexpr double EscRearBrakeShare = 0.5;
	constexpr double EscBuildS = 0.2;                // pump pressure up from nothing to the cap
	constexpr double EscReleaseS = 0.1;
	constexpr double EscCutPerOverRadPerS = 3.0;
	constexpr double EscCutPerUnderRadPerS = 1.5;
	constexpr double EscCutMax = 0.9;
	constexpr double EscRegenCutPerOverRadPerS = 10.0;
	constexpr double EscCutRisePerS = 5.0;
	constexpr double EscCutFallPerS = 2.0;
	constexpr double EscLightHoldS = 0.6;

	// Handbrake: a hand pulls the lever up in about 0.15 s and lets it drop in 0.1 s, to the car's own
	// parking-brake torque (parking_brake_nm: enough to lock the rear wheels for a handbrake turn).
	constexpr double HandbrakeApplyS = 0.15;
	constexpr double HandbrakeReleaseS = 0.1;

	// Godot ran the driveline at 60 Hz with 6 substeps; the cars' launches were calibrated there.
	constexpr double ClutchCalibrationSubstepS = 1.0 / 360.0;

	double SmoothMin(double A, double B, double K)
	{
		const double H = FMath::Clamp(0.5 + 0.5 * (B - A) / K, 0.0, 1.0);
		return FMath::Lerp(B, A, H) - K * H * (1.0 - H);
	}

	/** A per-wheel value [FL, FR, RL, RR]; 0 when the list is not four long. */
	double WheelValue(const TArray<double>& Values, int32 WheelIndex)
	{
		return Values.Num() == 4 && Values.IsValidIndex(WheelIndex) ? Values[WheelIndex] : 0.0;
	}

	double AxleValue(const TArray<double>& Values, int32 Axle, double Fallback = 0.0)
	{
		return Values.IsValidIndex(Axle) ? Values[Axle] : Fallback;
	}
}

FOsdsVehicleSim::FOsdsVehicleSim()
{
	Initialize(FOsdsCarDefinition());
}

void FOsdsVehicleSim::SetWheelHeat(const FOsdsWheelHeat& Heat)
{
	for (FOsdsWheelState& Wheel : State.Wheels)
	{
		Wheel.Heat = Heat;
	}
}

void FOsdsVehicleSim::Initialize(const FOsdsCarDefinition& InCar)
{
	Car = InCar;
	OlderTyrePeakSlipAngleRad = OsdsHaptics::PlateauSlipAngleRad(Car);
	Differential.Configure(Car);
	TireRadiusM = Car.TireFreeRadiusM();
	WheelInertiaKgM2 = FMath::Max(Car.WheelRotationalInertiaKgM2, UE_DOUBLE_SMALL_NUMBER);
	RestLengthM = Car.MaximumSuspensionTravelM;
	ParkingRackRad = OsdsUnits::ToRadians(Car.ParkingRackAngleDeg);
	RoadReferenceRad = OsdsUnits::ToRadians(Car.RoadReferenceSteerAngleDeg);
	LimitSlipSurplusRad = OsdsUnits::ToRadians(Car.SteeringSlipLimitSurplusDeg);
	KeyRackRateParkingRadPerSecond = 2.75 * ParkingRackRad;
	AntiRollRateNPerM[0] = OsdsDynamics::GetAntiRollBarRateNPerM(Car, 0);
	AntiRollRateNPerM[1] = OsdsDynamics::GetAntiRollBarRateNPerM(Car, 1);
	UE_LOG(LogTemp, Verbose, TEXT("OSDS vehicle %s: wheel rates %.0f/%.0f N/m, anti-roll %.0f/%.0f N/m"), *Car.Id,
		OsdsDynamics::GetWheelSpringRateNPerM(Car, 0), OsdsDynamics::GetWheelSpringRateNPerM(Car, 1),
		AntiRollRateNPerM[0], AntiRollRateNPerM[1]);

	// Godot's car origin sits at the ground at ride height; the body (the root
	// collision box) is centred collision_box_y above it.
	ReferenceOriginLocalM = FVector3d(0.0, 0.0, -Car.CollisionShapeCenterYM);
	const double HalfWheelbase = Car.WheelbaseM * 0.5;
	const double MountZ = Car.SuspensionMountHeightM - Car.CollisionShapeCenterYM;
	// Tuning's front/rear ride height moves each axle's mounts (SuspensionMountOffsetMByAxle, 0 stock).
	const double MountZFront = MountZ + AxleValue(Car.SuspensionMountOffsetMByAxle, 0);
	const double MountZRear = MountZ + AxleValue(Car.SuspensionMountOffsetMByAxle, 1);
	MountsLocalM[0] = FVector3d(HalfWheelbase, -Car.FrontTrackM * 0.5, MountZFront);
	MountsLocalM[1] = FVector3d(HalfWheelbase, Car.FrontTrackM * 0.5, MountZFront);
	MountsLocalM[2] = FVector3d(-HalfWheelbase, -Car.RearTrackM * 0.5, MountZRear);
	MountsLocalM[3] = FVector3d(-HalfWheelbase, Car.RearTrackM * 0.5, MountZRear);
	CenterOfMassLocalM = FVector3d((Car.FrontWeightFraction - 0.5) * Car.WheelbaseM, 0.0,
		Car.CenterOfGravityHeightM - Car.CollisionShapeCenterYM);

	State = FOsdsVehicleSimState();
	State.FuelKg = Car.FuelStartKg;
	SetWheelHeat(OsdsTyreHeat::Warm(Car));
	ResetShiftQueue();
	State.EngineRpm = Car.IdleSpeedRpm;
	State.EngineOmegaRadPerSecond = Car.RestartEngineSpeedRadPerSecond;
	for (FOsdsWheelState& Wheel : State.Wheels)
	{
		Wheel.SuspensionLengthM = RestLengthM;
	}
}

FVector3d FOsdsVehicleSim::GetPrincipalInertiaKgM2() const
{
	FVector3d I = OsdsUnits::GodotInertiaToUnrealAxes(Car.InertiaKgM2);
	// Fuel taken out (or put in) as a point mass at the tank: the parallel-axis terms about the
	// full car's centre and the move of the centre itself (pitch and yaw only; the tank sits on the
	// centreline).
	const double Burned = Car.FuelStartKg > 0.0 ? Car.FuelStartKg - State.FuelKg : 0.0;
	if (Burned != 0.0)
	{
		const double Rest = FMath::Max(Car.MassKg - Car.FuelInMassKg + Car.FuelStartKg - Burned, 1.0);
		const double Shift = -Burned * Car.FuelTankXM / Rest;
		const double Change = -Burned * Car.FuelTankXM * Car.FuelTankXM - Rest * Shift * Shift;
		I.Y = FMath::Max(I.Y + Change, 0.5 * I.Y);
		I.Z = FMath::Max(I.Z + Change, 0.5 * I.Z);
	}
	return I;
}

double FOsdsVehicleSim::GetMassKg() const
{
	// The file's mass holds FuelInMassKg of fuel; the car carries FuelKg now.
	return Car.FuelStartKg > 0.0 ? FMath::Max(Car.MassKg - Car.FuelInMassKg + State.FuelKg, 1.0) : Car.MassKg;
}

FVector3d FOsdsVehicleSim::GetCenterOfMassLocalM() const
{
	if (!(Car.FuelStartKg > 0.0)) return CenterOfMassLocalM;
	// CenterOfMassLocalM is the car with its start fuel; fuel burned moves the centre away from the tank.
	const double Full = FMath::Max(Car.MassKg - Car.FuelInMassKg + Car.FuelStartKg, 1.0);
	const double Burned = Car.FuelStartKg - State.FuelKg;
	return CenterOfMassLocalM - FVector3d(Burned * Car.FuelTankXM / FMath::Max(Full - Burned, 1.0), 0.0, 0.0);
}

double FOsdsVehicleSim::AddFuel(double Kg)
{
	if (!(Car.FuelStartKg > 0.0)) return -1.0;
	State.FuelKg = FMath::Min(State.FuelKg + FMath::Max(Kg, 0.0), Car.FuelStartKg);
	return State.FuelKg / Car.FuelStartKg;
}

void FOsdsVehicleSim::ResetShiftQueue()
{
	PendingManualGearStep = 0;
	bPendingDirectGear = false;
	PendingManualGearAgeS = 0.0;
	GearChangeMessage.Reset();
	AutoPhase = 0;
	AutoPhaseTimeS = 0.0;
	SinceGearStepS = 10.0;
	RearLockHoldS = 0.0;
	bAutoBlip = false;
	bAutoDownshift = false;
}

void FOsdsVehicleSim::ResetState()
{
	ResetShiftQueue();
	for (FOsdsWheelState& Wheel : State.Wheels)
	{
		Wheel.RollingSlipAngleRad = 0.0;
		Wheel.AngularSpeedRadPerSecond = 0.0;
	}
	State.SoundThrottle = 0.0;
	State.SoundCombustion = 0.0;
	State.SoundShaftLoad = 0.0;
	State.SelectedGear = State.bManual ? 0 : 1;
	State.ClutchPedal = 0.0;
	State.bStalled = false;
	State.bRoofDown = false;
	State.FlippedSeconds = 0.0;
	State.StuckSeconds = 0.0;
	State.StrandedSeconds = 0.0;
	State.Gear = 0;
	State.bInReverse = false;
	State.ShiftTimeS = 0.0;
	State.HeldPedal = 0.0;
	State.SteeringRad = 0.0;
	State.SteeringInput = 0.0;
	State.bServiceBrake = false;
	State.HandbrakeAmount = 0.0;
	State.EscReferenceYawRadPerS = 0.0;
	State.EscOversteer = 0.0;
	State.EscUndersteer = 0.0;
	State.EscCut = 0.0;
	State.EscRegenCut = 0.0;
	State.EscLightS = 0.0;
	for (double& Nm : State.EscBrakeNm) Nm = 0.0;
	State.EngineRpm = Car.IdleSpeedRpm;
	State.EngineOmegaRadPerSecond = State.EngineRpm * Tau / 60.0;
}

void FOsdsVehicleSim::SetRolling(double SpeedMps)
{
	const double Speed = FMath::Max(SpeedMps, 0.0);
	if (Speed <= 0.0 || TireRadiusM <= 0.0) return;
	const double WheelOmega = Speed / TireRadiusM;
	for (FOsdsWheelState& Wheel : State.Wheels) Wheel.AngularSpeedRadPerSecond = WheelOmega;
	if (Car.ForwardGearRatios.Num() == 0) return;
	// The gear for this speed, manual or automatic (a manual car put on the road at 45 mph stayed in neutral): the lowest that keeps the engine under four fifths of its limit.
	int32 Gear = Car.ForwardGearRatios.Num() - 1;
	for (int32 g = 0; g < Car.ForwardGearRatios.Num(); ++g)
	{
		if (WheelOmega * Car.ForwardGearRatios[g] * Car.FinalDriveRatio * 60.0 / Tau < 0.8 * Car.MaximumGearSpeedRpm) { Gear = g; break; }
	}
	State.Gear = Gear;
	const double RoadRpm = WheelOmega * Car.ForwardGearRatios[Gear] * Car.FinalDriveRatio * 60.0 / Tau;
	// Too slow for the engine to turn in first: a manual car stays in neutral, or it would stall.
	if (State.bManual && RoadRpm < Car.IdleSpeedRpm) return;
	State.SelectedGear = Gear + 1;
	State.EngineRpm = FMath::Max(Car.IdleSpeedRpm, RoadRpm);
	State.EngineOmegaRadPerSecond = State.EngineRpm * Tau / 60.0;
}

bool FOsdsVehicleSim::IsElectric() const
{
	return Car.EngineKind == TEXT("electric");
}

void FOsdsVehicleSim::SetManual(bool bEnabled, double BodySpeedMps)
{
	if (IsElectric())
	{
		bEnabled = false;
	}
	ResetShiftQueue();
	State.bManual = bEnabled;
	State.ClutchPedal = 0.0;
	State.bStalled = false;
	State.SelectedGear = State.bInReverse ? -1 : State.Gear + 1;
	State.EngineOmegaRadPerSecond = FMath::Max(State.EngineOmegaRadPerSecond, Car.RestartEngineSpeedRadPerSecond);
	if (State.bManual && BodySpeedMps < 1.0)
	{
		SelectRatio(0);
	}
}

void FOsdsVehicleSim::SelectRatio(int32 Ratio)
{
	State.SelectedGear = Ratio;
	State.bInReverse = Ratio == -1;
	State.Gear = FMath::Clamp(Ratio - 1, 0, FMath::Max(Car.ForwardGearRatios.Num() - 1, 0));
}

FString FOsdsVehicleSim::ChangeGear(int32 GearStep, double ForwardSpeedMps)
{
	if (!State.bManual)
	{
		return FString();
	}
	const int32 Proposed = FMath::Clamp(State.SelectedGear + GearStep, -1, Car.ForwardGearRatios.Num());
	if (Proposed == State.SelectedGear)
	{
		return FString();
	}
	if (State.ClutchPedal < 0.75)
	{
		return TEXT("Hold the clutch to change gear");
	}
	if ((Proposed == -1 && ForwardSpeedMps > 1.0) || (Proposed > 0 && ForwardSpeedMps < -1.0))
	{
		return TEXT("Stop before changing direction");
	}
	if (Proposed > 0 && FMath::Abs(ForwardSpeedMps) / TireRadiusM * Car.ForwardGearRatios[Proposed - 1] *
		Car.FinalDriveRatio * 60.0 / Tau > Car.MaximumGearSpeedRpm)
	{
		// Say the speed the gear can take, so the driver knows how far to slow.
		const double MaxMps = Car.MaximumGearSpeedRpm * Tau / 60.0 / (Car.ForwardGearRatios[Proposed - 1] * Car.FinalDriveRatio) * TireRadiusM;
		static const TCHAR* Ordinals[] = { TEXT("1st"), TEXT("2nd"), TEXT("3rd"), TEXT("4th"), TEXT("5th"), TEXT("6th"), TEXT("7th"), TEXT("8th"), TEXT("9th"), TEXT("10th") };
		return FString::Printf(TEXT("Too fast for %s: below %.0f mph (%.0f km/h)"), Ordinals[FMath::Clamp(Proposed - 1, 0, 9)],
			FMath::FloorToDouble(MaxMps * 2.23694), FMath::FloorToDouble(MaxMps * 3.6));
	}
	SelectRatio(Proposed);
	return FString();
}

void FOsdsVehicleSim::QueueManualGearChange(int32 GearStep)
{
	if (!State.bManual || GearStep == 0)
	{
		return;
	}
	const int32 Direction = GearStep > 0 ? 1 : -1;
	// A paddle takes over from a lever's change that still waits.
	if (bPendingDirectGear)
	{
		PendingManualGearStep = 0;
		bPendingDirectGear = false;
	}
	// Presses add up (a quick double tap of the down button drops two gears); a press the other
	// way replaces what is still waiting.
	if (PendingManualGearStep == 0 || (PendingManualGearStep > 0) != (Direction > 0))
	{
		PendingManualGearStep = Direction;
		PendingManualGearAgeS = 0.0;
	}
	else
	{
		PendingManualGearStep = FMath::Clamp(PendingManualGearStep + Direction, -ManualShiftQueueMax, ManualShiftQueueMax);
	}
	GearChangeMessage.Reset();
}

void FOsdsVehicleSim::QueueManualGear(int32 Gear)
{
	if (!State.bManual)
	{
		return;
	}
	const int32 Step = FMath::Clamp(Gear, -1, Car.ForwardGearRatios.Num()) - State.SelectedGear;
	if (Step == PendingManualGearStep && bPendingDirectGear)
	{
		return;
	}
	PendingManualGearStep = Step;
	PendingManualGearAgeS = 0.0;
	bPendingDirectGear = Step != 0;
	GearChangeMessage.Reset();
}

FString FOsdsVehicleSim::ConsumeGearChangeMessage()
{
	FString Message = MoveTemp(GearChangeMessage);
	GearChangeMessage.Reset();
	return Message;
}

void FOsdsVehicleSim::StartEngine()
{
	if (!State.bManual || !State.bStalled)
	{
		return;
	}
	// In gear with the game working the clutch, the game presses it for the start too (it then
	// holds it in at a crawl, so the engine does not stall again). With the driver's own clutch
	// the start needs neutral or the pedal down, as in the car.
	const bool bInGear = State.SelectedGear != 0;
	if (bInGear && State.ClutchPedal <= 0.75 && !bAutoClutch)
	{
		GearChangeMessage = TEXT("Hold the clutch to start the engine");
		return;
	}
	if (bInGear && bAutoClutch)
	{
		State.ClutchPedal = 1.0;
	}
	State.EngineOmegaRadPerSecond = Car.RestartEngineSpeedRadPerSecond;
	State.EngineRpm = Car.IdleSpeedRpm;
	State.bStalled = false;
}

FString FOsdsVehicleSim::GetGearText() const
{
	if (IsElectric())
	{
		return State.bInReverse ? TEXT("R") : TEXT("D");
	}
	if (State.bManual)
	{
		if (State.SelectedGear == 0)
		{
			return TEXT("N");
		}
		return State.SelectedGear == -1 ? FString(TEXT("R")) : FString::FromInt(State.SelectedGear);
	}
	return State.bInReverse ? FString(TEXT("R")) : FString::FromInt(State.Gear + 1);
}

double FOsdsVehicleSim::AvailableSteeringRad(double SpeedMps, bool bAssisted) const
{
	const double Speed = FMath::Abs(SpeedMps);
	if (!bAssisted)
	{
		const double RoadAngle = RoadReferenceRad / (1.0 + Speed * 0.044);
		return FMath::Lerp(ParkingRackRad, RoadAngle, SmoothStep(2.0, 6.0, Speed));
	}
	// The Ackermann angle for the assist's lateral acceleration plus the slip
	// surplus this tyre model carries at the limit, never more than the lock. As the player's
	// shaper (OsdsShaping::AvailableSteeringRad): the surplus tapers as 1/speed above 20 m/s and a
	// downforce car's g grows with 0.75 of the air's load (both estimates, fitted on the
	// OSDS.Vehicle.HighSpeed benches).
	const double Weight = Car.StartMassKg() * OsdsDynamics::GravityMps2;
	double DownforceArea = 0.0;
	for (const double Area : Car.DownforceAreaM2ByAxle) DownforceArea += FMath::Max(Area, 0.0);
	const double AeroLoad = 0.5 * AirDensityKgPerM3 * Speed * Speed * DownforceArea;
	const double LimitG = Car.SteeringAssistLateralG * (Weight > 1.0 ? 1.0 + 0.75 * AeroLoad / Weight : 1.0);
	const double LimitAngle = FMath::Atan(Car.WheelbaseM * LimitG * OsdsDynamics::GravityMps2 /
		FMath::Max(Speed * Speed, 0.01)) + LimitSlipSurplusRad * FMath::Min(1.0, 20.0 / FMath::Max(Speed, 0.01));
	return SmoothMin(ParkingRackRad, LimitAngle, LockBlendRad);
}

double FOsdsVehicleSim::KeyRackRateRadPerSecond(double SpeedMps) const
{
	// A key reaches the assisted range in no less than 0.5 s at speed (as the player's shaper).
	return FMath::Min(FMath::Lerp(KeyRackRateParkingRadPerSecond, KeyRackRateHighwayRadPerSecond,
		SmoothStep(5.0, 25.0, FMath::Abs(SpeedMps))), AvailableSteeringRad(SpeedMps, true) / 0.5);
}

double FOsdsVehicleSim::ThumbstickCommand(double Stick, double SpeedMps) const
{
	// A stick has a few millimetres of travel: give its centre to lane
	// corrections and keep full available steering at either end.
	Stick = FMath::Clamp(Stick, -1.0, 1.0);
	const double SpeedSquared = FMath::Max(SpeedMps * SpeedMps, 0.01);
	const double AngleForCornering = FMath::Atan(Car.WheelbaseM * 0.89 * OsdsDynamics::GravityMps2 / SpeedSquared);
	const double CenterGain = FMath::Clamp(AngleForCornering / AvailableSteeringRad(SpeedMps, bSteeringAssist), 0.16, 1.0);
	return Stick * (CenterGain + (1.0 - CenterGain) * Stick * Stick);
}

double FOsdsVehicleSim::AdvanceSteering(double Current, double Target, double DeltaTimeS, double ApplyRate, double ReturnRate)
{
	// Spend the actual fraction of this interval returning through centre; a
	// correction beyond centre releases the lock as promptly as letting go.
	const double UnwindTarget = Current * Target < 0.0 ? 0.0 : Target;
	if (FMath::Abs(UnwindTarget) < FMath::Abs(Current))
	{
		const double UnwindSeconds = FMath::Abs(Current - UnwindTarget) / ReturnRate;
		Current = MoveToward(Current, UnwindTarget, DeltaTimeS * ReturnRate);
		DeltaTimeS = FMath::Max(0.0, DeltaTimeS - UnwindSeconds);
	}
	return MoveToward(Current, Target, DeltaTimeS * ApplyRate);
}

double FOsdsVehicleSim::DrivenOmega() const
{
	double WheelOmegas[4];
	for (int32 WheelIndex = 0; WheelIndex < 4; ++WheelIndex)
	{
		WheelOmegas[WheelIndex] = State.Wheels[WheelIndex].AngularSpeedRadPerSecond;
	}
	return Differential.DrivenOmega(WheelOmegas);
}

double FOsdsVehicleSim::MotorTorqueNm(double Throttle, double Ratio, double SignDirection, double SpeedMps)
{
	// Constant torque to the base speed, constant power above it, nothing past
	// the motor's top speed; light regeneration when coasting.
	const double MotorOmega = DrivenOmega() * SignDirection * Ratio;
	double Available = FMath::Min(Car.ElectricMotorPeakTorqueNm, Car.ElectricMotorPeakPowerW / FMath::Max(FMath::Abs(MotorOmega), 1.0)) * Car.EngineTorqueScale;
	if (FMath::Abs(MotorOmega) * 60.0 / Tau > Car.ElectricMotorMaximumSpeedRpm)
	{
		Available = 0.0;
	}
	double Torque = Available * Throttle;
	if (Throttle < 0.01 && FMath::Abs(SpeedMps) > 1.0)
	{
		// Stability control takes the regeneration off in a slide: it brakes the driven axle, and on a
		// rear-drive car that keeps the tail out.
		Torque = -Car.ElectricRegenerativeTorqueNm * SmoothStep(1.0, 5.0, FMath::Abs(SpeedMps)) * FMath::Sign(MotorOmega) * (1.0 - State.EscRegenCut);
	}
	State.EngineOmegaRadPerSecond = FMath::Abs(MotorOmega);
	return Torque;
}

void FOsdsVehicleSim::Step(double DeltaTimeS, int32 Substeps, const FOsdsVehicleControls& Controls,
	const FOsdsBodyState& Body, FOsdsGroundQuery Ground, FOsdsBodyForces& OutForces)
{
	OutForces = FOsdsBodyForces();
	if (DeltaTimeS <= 0.0)
	{
		return;
	}
	Substeps = FMath::Max(Substeps, 1);
	const double Dt = DeltaTimeS;
	const double R = TireRadiusM;
	// Stagger: each tyre's radius with its offset (an oval car's bigger right-side tyres).
	auto WheelR = [this, R](int32 WheelIndex) { return R + WheelValue(Car.TyreRadiusOffsetMPerWheel, WheelIndex); };
	const double I = WheelInertiaKgM2;
	const double MassKg = GetMassKg();

	const FVector3d Forward = Body.Rotation.RotateVector(FVector3d::UnitX());
	const FVector3d Right = Body.Rotation.RotateVector(FVector3d::UnitY());
	const FVector3d Up = Body.Rotation.RotateVector(FVector3d::UnitZ());
	const FVector3d Velocity = Body.LinearVelocityMps;
	const FVector3d Omega = Body.AngularVelocityRadPerSecond;
	const double Speed = Velocity.Dot(Forward);
	State.ForwardSpeedMps = Speed;

	// Pedals. The automatic changes direction only near standstill, like a
	// real selector's reverse inhibitor: a pedal below the brake threshold
	// while rolling the other way coasts instead of engaging the other gear.
	const double Gas = FMath::Clamp(Controls.Throttle, 0.0, 1.0);
	const double Back = FMath::Clamp(Controls.Brake, 0.0, 1.0);
	const bool bFoot = Controls.bFullBrake;
	double Throttle = 0.0;
	State.bServiceBrake = bFoot || (Back > 0.01 && Speed > 0.45) || (Gas > 0.01 && Speed < -0.45);
	if (!State.bServiceBrake && !State.bManual)
	{
		if (Gas > 0.0 && Speed > -0.45)
		{
			State.bInReverse = false;
			Throttle = Gas;
		}
		else if (Back > 0.0 && Speed < 0.45)
		{
			State.bInReverse = true;
			Throttle = Back;
		}
	}
	double BrakeAmount = bFoot ? 1.0 : (State.bServiceBrake ? FMath::Max(Back, Gas) : 0.0);
	// Launch control: the brake (or the full service brake) and the full accelerator together
	// at a standstill arm it; letting go of the brake launches from its engine speed until the
	// accelerator lifts or the car passes 15 m/s.
	if (Car.LaunchControlRpm > 0.0 && !State.bManual && !IsElectric())
	{
		const bool bHolding = (bFoot || Back > 0.5) && Gas > 0.8 && FMath::Abs(Speed) < 0.45;
		if (bHolding)
		{
			State.bLaunchArmed = true;
			State.bLaunching = false;
		}
		else if (State.bLaunchArmed)
		{
			State.bLaunchArmed = false;
			State.bLaunching = Gas > 0.8 && Back < 0.1 && !bFoot;
		}
		if (State.bLaunching && (Gas < 0.5 || Speed > 15.0))
		{
			State.bLaunching = false;
		}
		if (State.bLaunchArmed)
		{
			State.bInReverse = false;
			State.bServiceBrake = true;
			BrakeAmount = 1.0;
			Throttle = Gas;
		}
	}
	else
	{
		State.bLaunchArmed = false;
		State.bLaunching = false;
	}
	if (State.bManual)
	{
		Throttle = Gas;
		State.bServiceBrake = bFoot || Back > 0.01;
		BrakeAmount = FMath::Max(Back, bFoot ? 1.0 : 0.0);
		State.bInReverse = State.SelectedGear == -1;
		double Pedal = FMath::Clamp(Controls.Clutch, 0.0, 1.0);
		double ReleaseRate = 2.8;
		if (bAutoClutch && !IsElectric())
		{
			// A pulled handbrake at speed: the left foot goes down, as a driver's does for a handbrake
			// turn, so the engine does not fight the locked rear wheels (or stall).
			if (Controls.bHandbrake && FMath::Abs(Speed) > 2.0 && Car.ParkingBrakeType != TEXT("electric"))
			{
				Pedal = 1.0;
			}
			// The automatic clutch: a pedal of its own under the driver's, and the throttle while it shifts.
			AutoPhaseTimeS += Dt;
			double AutoPedal = 0.0;
			if (AutoPhase == 0 && PendingManualGearStep != 0)
			{
				AutoPhase = 1;
				AutoPhaseTimeS = 0.0;
				// Out of neutral near a standstill it is a launch, not a shift: the right foot stays where the driver has it.
				bAutoFromNeutral = State.SelectedGear == 0 && FMath::Abs(Speed) < 3.0;
			}
			if (AutoPhase == 1)
			{
				AutoPedal = 1.0;
				Throttle = bAutoFromNeutral ? Gas : 0.0;
			}
			else if (AutoPhase == 2)
			{
				AutoPedal = 1.0;
				Throttle = bAutoFromNeutral ? Gas : 0.0;
				if (bAutoBlip)
				{
					Throttle = 1.0;
					if (State.EngineRpm >= AutoBlipTargetRpm - AutoClutchBlipBandRpm || AutoPhaseTimeS >= AutoClutchBlipMaxS)
					{
						bAutoBlip = false;
						Throttle = 0.0;
					}
				}
				if (PendingManualGearStep != 0)
				{
					AutoPhaseTimeS = 0.0;
				}
				else if (!bAutoBlip && AutoPhaseTimeS >= AutoClutchHoldS)
				{
					AutoPhase = 3;
					AutoPhaseTimeS = 0.0;
				}
			}
			else if (AutoPhase == 3)
			{
				const double Release = bAutoFromNeutral ? AutoClutchLaunchReleaseS : bAutoDownshift ? AutoClutchDownReleaseS : AutoClutchUpReleaseS;
				const double Progress = FMath::Clamp(AutoPhaseTimeS / Release, 0.0, 1.0);
				AutoPedal = 1.0 - Progress;
				Throttle = bAutoFromNeutral ? Gas : Gas * Progress;
				ReleaseRate = 1.2 / Release;
				if (PendingManualGearStep != 0)
				{
					AutoPhase = 1;
					AutoPhaseTimeS = 0.0;
				}
				else if (Progress >= 1.0)
				{
					AutoPhase = 0;
				}
			}
			// In gear at a crawl (the road turns the engine near or under idle) the clutch slips as a
			// driver's left foot would: in at idle so the engine never stalls, out as the throttle raises
			// the revs, so the car pulls away from a stop on the throttle alone.
			if (State.SelectedGear != 0 && !State.bStalled)
			{
				const int32 Index = FMath::Clamp(State.SelectedGear - 1, 0, FMath::Max(Car.ForwardGearRatios.Num() - 1, 0));
				const double GearRatio = (State.SelectedGear == -1 ? Car.ReverseGearRatio : Car.ForwardGearRatios[Index]) * Car.FinalDriveRatio;
				const double RoadRpm = FMath::Abs(DrivenOmega()) * GearRatio * 60.0 / Tau;
				// The bite follows the throttle, as a driver's launch revs do: the clutch held in at idle
				// with no throttle (no stall), biting from about 2100 rpm at a third of the pedal; it is
				// fully out once the road turns the engine at that speed.
				const double LaunchRpm = FMath::Min(Car.IdleSpeedRpm + 400.0 + 2500.0 * Gas, Car.FuelCutSpeedRpm * 0.55);
				if (RoadRpm < LaunchRpm + 100.0)
				{
					double Hold = (1.0 - SmoothStep(LaunchRpm - 450.0, LaunchRpm + 250.0, State.EngineRpm))
						* (1.0 - SmoothStep(LaunchRpm - 300.0, LaunchRpm + 100.0, RoadRpm));
					// Launched out of neutral on the gas: the clutch slips on; letting it all the way out of the bite would drop the drive.
					if (bAutoFromNeutral && Gas > 0.2)
					{
						Hold = FMath::Min(Hold, FMath::Lerp(1.0, AutoClutchLaunchSlip, SmoothStep(Car.IdleSpeedRpm + 200.0, Car.IdleSpeedRpm + 900.0, State.EngineRpm)));
					}
					AutoPedal = FMath::Max(AutoPedal, Hold);
					ReleaseRate = FMath::Max(ReleaseRate, 4.0);
				}
				else if (AutoPhase == 0)
				{
					bAutoFromNeutral = false;
				}
			}
			Pedal = FMath::Max(Pedal, AutoPedal);
		}
		State.ClutchPedal = MoveToward(State.ClutchPedal, Pedal, Dt * (Pedal > State.ClutchPedal ? 14.0 : ReleaseRate));
	}
	else
	{
		AutoPhase = 0;
	}
	State.BrakeAmount = BrakeAmount;

	// Steering rack.
	const double Cap = AvailableSteeringRad(Speed, bSteeringAssist);
	double Turn = Controls.bThumbstickSteer ? ThumbstickCommand(Controls.Steer, Speed) : FMath::Clamp(Controls.Steer, -1.0, 1.0);
	if (FMath::Abs(Turn) < SteerDeadBand)
	{
		Turn = 0.0;
	}
	if (Controls.bDirectRack)
	{
		// The shell's shaper owns rates and caps; the rack only stops at the lock.
		State.SteeringRad = FMath::Clamp(Controls.RackAngleRad, -ParkingRackRad, ParkingRackRad);
		State.SteeringInput = Cap > 1.0e-6 ? FMath::Clamp(State.SteeringRad / Cap, -1.0, 1.0) : 0.0;
	}
	else if (Controls.bThumbstickSteer)
	{
		State.SteeringInput = AdvanceSteering(State.SteeringInput, Turn, Dt, 2.75, 4.4);
	}
	else if (bSteeringAssist)
	{
		// Key rates are set in rack angle, so the same key moves the wheel more
		// slowly as the cap closes with speed. Releasing or countersteering unwinds first.
		const double Apply = KeyRackRateRadPerSecond(Speed) / Cap;
		const double ReturnRate = FMath::Max(Apply * KeyReturnFactor, KeyReturnRateMinimumRadPerSecond / Cap);
		State.SteeringInput = AdvanceSteering(State.SteeringInput, Turn, Dt, Apply, ReturnRate);
	}
	else
	{
		State.SteeringInput = MoveToward(State.SteeringInput, Turn, Dt * (Turn != 0.0 ? 2.75 : 4.4));
	}
	if (!Controls.bDirectRack)
	{
		State.SteeringRad = State.SteeringInput * Cap;
	}
	// Steering compliance: the front tyres' aligning torque (last step's) winds the column,
	// rack mounts and tie rods, so the road wheels turn a little less than the rack asks.
	// It is a real share of a road car's understeer (often a quarter to a half of it).
	const double Steering = Car.SteeringStiffnessNmPerDeg > 0.0
		? State.SteeringRad + State.RackAligningTorqueNm / OsdsUnits::ToDegrees(1.0) / Car.SteeringStiffnessNmPerDeg
		: State.SteeringRad;

	State.bRoofDown = Up.Dot(FVector3d::UnitZ()) < 0.2;
	State.FlippedSeconds = State.bRoofDown ? State.FlippedSeconds + Dt : 0.0;

	// Ackermann: the inner wheel turns more, by ackermann_blend of the full geometry.
	const double HalfTrack = Car.FrontTrackM * 0.5;
	const double Blend = Car.AckermannBlendFraction;
	const double Rack = FMath::Abs(Steering);
	// In the exact form (tan of each wheel's angle = L tan(rack) / (L -+ half track tan(rack))), which is
	// continuous through straight ahead. The old form floored tan(rack) at 0.001, so any rack off zero
	// put both wheels at least 0.028 deg off straight: the car could not hold the 0.015 deg a road's
	// crown asks for and hunted left and right of it (the owner: "the car is all over the road").
	const double TanRack = FMath::Tan(Rack);
	const double InnerAngle = FMath::Lerp(Rack, FMath::Atan2(Car.WheelbaseM * TanRack, FMath::Max(Car.WheelbaseM - HalfTrack * TanRack, 0.2 * TanRack)), Blend);
	const double OuterAngle = FMath::Lerp(Rack, FMath::Atan2(Car.WheelbaseM * TanRack, Car.WheelbaseM + HalfTrack * TanRack), Blend);
	const double ToeRad = OsdsUnits::ToRadians(Car.ToeAngleDegPerWheel);
	const double CasterRad = OsdsUnits::ToRadians(Car.CasterAngleDeg);

	struct FContactRow
	{
		bool bValid = false;
		FVector3d Point = FVector3d::ZeroVector;
		FVector3d Normal = FVector3d::UnitZ();
		double Load = 0.0;
		FVector3d WheelForward = FVector3d::UnitX();
		FVector3d WheelRight = FVector3d::UnitY();
		double ForwardSpeed = 0.0;
		double LateralSpeed = 0.0;
		double Mu = 0.0;
		double SideForce = 0.0;
		/** TMeasy: tan(relaxed slip angle) and surface times axle grip. */
		double SlipY = 0.0;
		double GripScale = 1.0;
		double MeanLateral = 0.0;
		double MeanLongitudinal = 0.0;
	};
	double WaterDepthM = 0.0; // the mean over the four wheels
	FContactRow Rows[4];
	// What each tyre's tread stands on (OsdsSurfaces): the mean over its rays of the sliding ratio, rolling resistance
	// scale and soft-bed drag. The wet loss is taken at the tyre's speed of the last step.
	auto RoadCOf = [this](uint8 Type)
	{
		return RoadTemperatureC > -500.0 ? RoadTemperatureC
			: OsdsSurfaces::RoadTemperatureFromSun(AirTemperatureC, SunShare, OsdsSurfaces::Row(static_cast<EOsdsSurfaceType>(Type)).Albedo, RoadWetness);
	};
	auto SurfaceOf = [this, &RoadCOf](const FOsdsGroundHit& Probe, double SpeedMps)
	{
		const double RoadC = RoadCOf(Probe.SurfaceType);
		FOsdsSurfaceInput In;
		In.Type = static_cast<EOsdsSurfaceType>(Probe.SurfaceType);
		In.Strip = static_cast<EOsdsSurfaceType>(Probe.StripType);
		In.StripShare = Probe.StripShare;
		In.WetShare = Probe.WetShare;
		In.SpeedMps = SpeedMps;
		In.RoadC = RoadC;
		In.TrackAgeYears = TrackAgeYears;
		In.Rubber = Probe.Rubber;
		In.Marbles = Probe.Marbles;
		return OsdsSurfaces::Evaluate(In);
	};
	double SurfaceSlide[4] = { 1.0, 1.0, 1.0, 1.0 }, SurfaceCrr[4] = { 1.0, 1.0, 1.0, 1.0 }, SurfaceDrag[4] = { 0.0, 0.0, 0.0, 0.0 };
	double Lengths[4] = { RestLengthM, RestLengthM, RestLengthM, RestLengthM };
	State.WheelContactCount = 0;

	for (int32 WheelIndex = 0; WheelIndex < 4; ++WheelIndex)
	{
		FOsdsWheelState& Wheel = State.Wheels[WheelIndex];
		const FVector3d Source = Body.PositionM + Body.Rotation.RotateVector(MountsLocalM[WheelIndex]);
		FOsdsGroundHit Hit;
		Wheel.bContact = false;
		// The tyre is a tread, not a point: rays at its centre and near both shoulders. The
		// highest one carries the wheel (a kerb edge under one shoulder lifts it, a pothole
		// narrower than the tread does not drop it), and the grip is the tread's mean.
		bool bHit = false;
		{
			const double TreadM = OsdsDynamics::TyreWidthM(Car, WheelIndex < 2 ? 0 : 1);
			const double Shoulder = 0.4 * TreadM;
			const FVector3d Offsets[3] = { FVector3d::ZeroVector, Right * Shoulder, Right * -Shoulder };
			double GripSum = 0.0, SlideSum = 0.0, CrrSum = 0.0, DragSum = 0.0, PuddleSum = 0.0;
			int32 GripCount = 0;
			const double TyreSpeed = FMath::Abs(Wheel.ForwardSpeedMps);
			double Best = -1.0e9;
			double CentreHeight = -1.0e9;
			const int32 Rays = Car.ContactRays >= 3 && !bCentreRayOnly ? 3 : 1;
			for (int32 Ray = 0; Ray < Rays; ++Ray)
			{
				FOsdsGroundHit Probe;
				// Three rays across the tread: each stands for a third of its width.
				Probe.FootprintM = TreadM / (Rays == 3 ? 6.0 : 2.0);
				const FVector3d From = Source + Offsets[Ray];
				if (Ground(From, From - Up * (RestLengthM + WheelR(WheelIndex)), Probe) && Probe.NormalM.Dot(Up) > 0.33)
				{
					const FOsdsSurfaceGrip Surface = SurfaceOf(Probe, TyreSpeed);
					GripSum += Probe.SurfaceGrip * Surface.Peak;
					SlideSum += Surface.SlideRatio;
					CrrSum += Surface.Crr;
					DragSum += Surface.DragG;
					PuddleSum += Probe.PuddleM;
					++GripCount;
					const double Height = (Probe.PointM - Source).Dot(Up) + Probe.RoadProfileM;
					if (Ray == 0)
					{
						CentreHeight = Height;
						Best = Height;
						Hit = Probe;
						bHit = true;
					}
					else if (Height > Best + 0.01)
					{
						// A step under a shoulder (a kerb, a pothole's edge) carries the tyre. The
						// contact stays under the wheel's centre: on even ground, and as the body
						// rolls, the shoulders must not widen the track.
						Best = Height;
						if (!bHit || CentreHeight < -1.0e8)
						{
							Hit = Probe;
							bHit = true;
						}
						else
						{
							Hit.PointM += Up * (Height - (Hit.PointM - Source).Dot(Up) - Hit.RoadProfileM);
							// The tyre rolls over a small step (a seam or a junction lip of a centimetre
							// or three) on its tread: the contact rises but the road under the centre still
							// sets the normal. Taking the step's own face normal (up to 70 deg) pushed the
							// tyre sideways by load x sin(tilt) at every 1 cm lip and steered the car.
							// A real kerb (over 3 cm) tilts the tread's envelope: atan(step / half the
							// tread), at most 30 deg, pushing the tyre away from the high side.
							const double StepM = Height - CentreHeight;
							if (StepM > 0.03)
							{
								const FVector3d SideDir = Offsets[Ray].GetSafeNormal();
								const double Tilt = FMath::Min(FMath::Atan(StepM / FMath::Max(Shoulder, 0.02)), UE_DOUBLE_PI / 6.0);
								Hit.NormalM = (Hit.NormalM * FMath::Cos(Tilt) - SideDir * FMath::Sin(Tilt)).GetSafeNormal();
							}
						}
						// A step of more than 3 cm under a shoulder: the tyre is on a kerb.
						if (Height > CentreHeight + 0.03 && CentreHeight > -1.0e8) Hit.bKerb = true;
					}
				}
			}
			if (bHit)
			{
				Hit.SurfaceGrip = GripSum / GripCount;
				SurfaceSlide[WheelIndex] = SlideSum / GripCount;
				SurfaceCrr[WheelIndex] = CrrSum / GripCount;
				SurfaceDrag[WheelIndex] = DragSum / GripCount;
				Hit.PuddleM = PuddleSum / GripCount;
			}
		}
		// A tyre does not stand on a wall: a surface more than 75 deg from level (a bank the car slid
		// into, the ground of a car on its side or roof) gives the wheel no contact; the body's own
		// collision meets it. Such hits once drove the suspension into huge loads, and the car off
		// in a spin at hundreds of m/s.
		if (bHit && Hit.NormalM.Dot(Up) < 0.25)
		{
			bHit = false;
		}
		if (bHit)
		{
			FContactRow& Row = Rows[WheelIndex];
			const int32 Axle = WheelIndex < 2 ? 0 : 1;
			const double Length = FMath::Clamp((Source - Hit.PointM).Dot(Up) - WheelR(WheelIndex) - Hit.RoadProfileM,
				Car.MinimumSuspensionTravelM, RestLengthM);
			Lengths[WheelIndex] = Length;
			const FVector3d Arm = Hit.PointM - Body.CenterOfMassM;
			const FVector3d PointVelocity = Velocity + Omega.Cross(Arm);
			// At most ten times the corner's static share: a hard bump-stop hit is three to five, and
			// a step past ten is a landing the integration cannot carry in one substep.
			// A raised spring perch preloads its corner as if the spring were that much shorter (wedge).
			const double Load = FMath::Min(OsdsDynamics::ComputeSuspensionLoadN(Car, Axle, Length - WheelValue(Car.SpringPerchOffsetMPerWheel, WheelIndex),
				PointVelocity.Dot(Hit.NormalM) - Hit.RoadProfileRateMps), 10.0 * 0.25 * Car.MassKg * OsdsDynamics::GravityMps2);

			// Road-wheel angle, positive right; the inner wheel is the right one
			// in a right turn. Toe-in turns each wheel toward the centreline.
			const double Side = (WheelIndex % 2 == 0) ? -1.0 : 1.0;
			double Angle = 0.0;
			if (WheelIndex < 2)
			{
				const bool bInner = (WheelIndex == 1 && Steering > 0.0) || (WheelIndex == 0 && Steering < 0.0);
				Angle = FMath::Sign(Steering) * (bInner ? InnerAngle : OuterAngle);
			}
			// Tuning may set toe per axle (ToeAngleDegByAxle); else the car file's one toe for all four.
			Angle -= Side * (Car.ToeAngleDegByAxle.Num() == 2 ? OsdsUnits::ToRadians(Car.ToeAngleDegByAxle[Axle]) : ToeRad);
			// Bump steer: the toe changes with the travel from static.
			Angle -= Side * OsdsUnits::ToRadians((Car.StaticSuspensionLengthM - Length) * AxleValue(Car.BumpSteerDegPerMByAxle, Axle));
			const double CamberDeg = AxleValue(Car.StaticCamberDegByAxle, Axle) + WheelValue(Car.CamberOffsetDegPerWheel, WheelIndex) -
				(Car.StaticSuspensionLengthM - Length) * AxleValue(Car.CamberGainDegPerMByAxle, Axle);
			double Inclination = Side * OsdsUnits::ToRadians(CamberDeg);
			if (WheelIndex < 2)
			{
				Inclination += FMath::Sin(Angle) * CasterRad;
			}
			Wheel.InclinationRad = Inclination;
			Wheel.SteerAngleRad = Angle;

			FVector3d WheelForward = Forward * FMath::Cos(Angle) + Right * FMath::Sin(Angle);
			WheelForward = (WheelForward - Hit.NormalM * WheelForward.Dot(Hit.NormalM)).GetSafeNormal();
			const FVector3d WheelRight = Hit.NormalM.Cross(WheelForward).GetSafeNormal();

			Row.bValid = true;
			Row.Point = Hit.PointM;
			Row.Normal = Hit.NormalM;
			Row.Load = Load;
			Row.WheelForward = WheelForward;
			Row.WheelRight = WheelRight;
			Row.ForwardSpeed = PointVelocity.Dot(WheelForward);
			Row.LateralSpeed = PointVelocity.Dot(WheelRight);
			Wheel.bContact = true;
			Wheel.ContactPointM = Hit.PointM;
			Wheel.ContactNormal = Hit.NormalM;
			Wheel.SurfaceGrip = Hit.SurfaceGrip;
			Wheel.SurfaceKind = Hit.SurfaceKind;
			Wheel.SurfaceType = Hit.SurfaceType;
			Wheel.StripType = Hit.StripType;
			Wheel.StripShare = Hit.StripShare;
			Wheel.SurfaceSlide = SurfaceSlide[WheelIndex];
			Wheel.SurfaceCrr = SurfaceCrr[WheelIndex];
			Wheel.SurfaceDragG = SurfaceDrag[WheelIndex];
			Wheel.Rubber = Hit.Rubber;
			Wheel.Marbles = Hit.Marbles;
			Wheel.WaterDepthM = FMath::Max(Hit.WaterDepthM, Hit.PuddleM);
			Wheel.PuddleM = Hit.PuddleM;
			WaterDepthM += 0.25 * Hit.WaterDepthM;
			// A soaked paved road at speed: the tyre rides up on the water. How deep the film stands depends on the
			// surface's texture and the road's cross slope (Gallaway 1979, OsdsSurfaces::AquaplaneWetness).
			if (RoadWetness > 0.5 && (Hit.SurfaceKind == static_cast<uint8>(EOsdsSurfaceKind::Asphalt) || Hit.SurfaceKind == static_cast<uint8>(EOsdsSurfaceKind::Concrete)))
			{
				const double Nz = FMath::Clamp(Hit.NormalM.Dot(Up), 0.2, 1.0);
				const double CrossSlope = FMath::Sqrt(FMath::Max(1.0 - Nz * Nz, 0.0)) / Nz;
				const double Soaked = Hit.SurfaceType != 0
					? OsdsSurfaces::AquaplaneWetness(static_cast<EOsdsSurfaceType>(Hit.SurfaceType), RoadWetness, FMath::Max(CrossSlope, OsdsSurfaces::Model().FilmCrossSlope * 0.5))
					: RoadWetness;
				const double Psi = AxleValue(Car.TyrePressurePsiByAxle, WheelIndex < 2 ? 0 : 1, 32.0);
				double Holds = OsdsWaterForces::AquaplaneGrip(Row.ForwardSpeed, Psi, Soaked, WheelIndex > 1);
				if (Hit.PuddleM > 0.0) Holds = FMath::Min(Holds, OsdsWaterForces::PuddleGrip(Row.ForwardSpeed, Psi, 1000.0 * Hit.PuddleM, Car.TyreTreadMm));
				Wheel.SurfaceGrip *= Holds;
			}
			// The kerb's own slope (gutter edge, face, batter) also counts, past about 18 deg.
			Wheel.bKerb = Hit.bKerb || (Hit.SurfaceKind == static_cast<uint8>(EOsdsSurfaceKind::Concrete) && Hit.NormalM.Dot(Up) < 0.95);
			Wheel.ForwardSpeedMps = Row.ForwardSpeed;
			Wheel.LateralSpeedMps = Row.LateralSpeed;
			++State.WheelContactCount;
		}
		Wheel.SuspensionLengthM = Lengths[WheelIndex];
	}

	// Stranded: roof down for 1.5 s, or no wheel touching for 2 s while nearly still.
	State.StuckSeconds = (State.WheelContactCount == 0 && Velocity.Size() < 1.0) ? State.StuckSeconds + Dt : 0.0;
	State.StrandedSeconds = (State.FlippedSeconds > 1.5 || State.StuckSeconds > 2.0) ? State.StrandedSeconds + Dt : 0.0;

	// Anti-roll bars move load from the extended to the compressed side.
	for (int32 WheelIndex = 0; WheelIndex < 4; ++WheelIndex)
	{
		if (Rows[WheelIndex].bValid)
		{
			Rows[WheelIndex].Load = FMath::Max(0.0, Rows[WheelIndex].Load +
				(Lengths[WheelIndex ^ 1] - Lengths[WheelIndex]) * AntiRollRateNPerM[WheelIndex < 2 ? 0 : 1]);
		}
	}

	// A solid rear axle: the propeller shaft turns the axle about its own length (its torque is the wheels' over the
	// final drive). The axle pushes the left rear tyre down and lifts the right one, and the engine's mounts roll the body
	// the other way. The rear springs give their share of that roll back to the axle, so the load that moves is
	// torque / track times the front axle's share of the roll stiffness, and the front takes the opposite.
	const bool bSolidAxle = Car.bSolidRearAxle && OsdsDynamics::SolidAxleOn();
	State.ShaftTransferN = 0.0;
	if (bSolidAxle && Rows[0].bValid && Rows[1].bValid && Rows[2].bValid && Rows[3].bValid)
	{
		double RollRate[2];
		for (int32 Axle = 0; Axle < 2; ++Axle)
		{
			const double Track = Axle == 0 ? Car.FrontTrackM : Car.RearTrackM;
			RollRate[Axle] = (0.5 * OsdsDynamics::GetWheelSpringRateNPerM(Car, Axle) + AntiRollRateNPerM[Axle]) * Track * Track;
		}
		const double Gear = State.bInReverse ? -Car.ReverseGearRatio : Car.ForwardGearRatios[FMath::Clamp(State.Gear, 0, Car.ForwardGearRatios.Num() - 1)];
		const double Moved = State.ClutchTorqueNm * Gear / FMath::Max(Car.RearTrackM, 0.5) * RollRate[0] / FMath::Max(RollRate[0] + RollRate[1], 1.0);
		State.ShaftTransferN = FMath::Clamp(Moved, -FMath::Min(Rows[0].Load, FMath::Min(Rows[1].Load, Rows[2].Load)),
			FMath::Min(Rows[0].Load, FMath::Min(Rows[1].Load, Rows[3].Load)));
		Rows[2].Load += State.ShaftTransferN;
		Rows[3].Load -= State.ShaftTransferN;
		Rows[0].Load -= State.ShaftTransferN;
		Rows[1].Load += State.ShaftTransferN;
	}

	// Roll centres: the links carry the axle's side force at the roll centre's height straight to
	// the outer tyre (F h_rc / track, the geometric load transfer), at once and without rolling the
	// body; the springs carry only the rest. The body's forces are unchanged in sum. From the
	// last substep's side forces (positive to the right moves load to the left, even, wheel).
	const bool bRaceLinks = OsdsDynamics::RaceLinksOn();
	const TArray<double>& RollCentres = bRaceLinks && Car.RaceRollCentreHeightMByAxle.Num() == 2 ? Car.RaceRollCentreHeightMByAxle : Car.RollCentreHeightMByAxle;
	const TArray<double>& AntiDive = bRaceLinks && Car.RaceAntiDiveFractionByAxle.Num() == 2 ? Car.RaceAntiDiveFractionByAxle : Car.AntiDiveFractionByAxle;
	const TArray<double>& AntiSquat = bRaceLinks && Car.RaceAntiSquatFractionByAxle.Num() == 2 ? Car.RaceAntiSquatFractionByAxle : Car.AntiSquatFractionByAxle;
	for (int32 Axle = 0; Axle < 2; ++Axle)
	{
		const double Height = AxleValue(RollCentres, Axle);
		const int32 Left = Axle * 2;
		if (Height <= 0.0 || !Rows[Left].bValid || !Rows[Left + 1].bValid)
		{
			continue;
		}
		const double Track = Axle == 0 ? Car.FrontTrackM : Car.RearTrackM;
		const double Side = State.Wheels[Left].LateralForceN + State.Wheels[Left + 1].LateralForceN;
		const double Transfer = FMath::Clamp(Side * Height / FMath::Max(Track, 0.5),
			-Rows[Left].Load, Rows[Left + 1].Load);
		Rows[Left].Load += Transfer;
		Rows[Left + 1].Load -= Transfer;
	}

	// Anti-dive and anti-squat: the links carry part of the pitch moment of the tyres' drive and
	// brake forces (F h_cg / wheelbase) straight between the axles, without pitching the body; the
	// springs carry only the rest. From the last substep's forces (positive forward).
	{
		double ToRear = 0.0;
		for (int32 WheelIndex = 0; WheelIndex < 4; ++WheelIndex)
		{
			const double Force = State.Wheels[WheelIndex].LongitudinalForceN;
			const TArray<double>& Share = Force < 0.0 ? AntiDive : AntiSquat;
			ToRear += Force * FMath::Clamp(AxleValue(Share, WheelIndex < 2 ? 0 : 1), 0.0, 1.0);
		}
		ToRear *= Car.CenterOfGravityHeightM / FMath::Max(Car.WheelbaseM, 1.0);
		if (ToRear != 0.0 && Rows[0].bValid && Rows[1].bValid && Rows[2].bValid && Rows[3].bValid)
		{
			const double PerSide = FMath::Clamp(0.5 * ToRear,
				-FMath::Min(Rows[2].Load, Rows[3].Load), FMath::Min(Rows[0].Load, Rows[1].Load));
			Rows[0].Load -= PerSide;
			Rows[1].Load -= PerSide;
			Rows[2].Load += PerSide;
			Rows[3].Load += PerSide;
		}
	}

	// Gear selection.
	SinceGearStepS += Dt;
	if (State.bManual && PendingManualGearStep != 0)
	{
		PendingManualGearAgeS += Dt;
		const bool bAuto = bAutoClutch && !IsElectric();
		const bool bReady = State.ClutchPedal >= 0.75 && SinceGearStepS >= ManualGearStepGapS;
		// With the automatic clutch the request waits for its own pedal (there in about 55 ms); with
		// the driver's clutch it waits a short buffer, then reports the refusal.
		const bool bTimedOut = PendingManualGearAgeS >= (bAuto ? 0.6 : ManualShiftClutchBufferS);
		if (bReady || bTimedOut)
		{
			const int32 Direction = bPendingDirectGear ? PendingManualGearStep : PendingManualGearStep > 0 ? 1 : -1;
			const int32 Before = State.SelectedGear;
			GearChangeMessage = ChangeGear(Direction, Speed);
			if (GearChangeMessage.IsEmpty() && State.SelectedGear != Before)
			{
				PendingManualGearStep -= Direction;
				PendingManualGearAgeS = 0.0;
				SinceGearStepS = 0.0;
				if (bAuto)
				{
					AutoPhase = 2;
					AutoPhaseTimeS = 0.0;
					bAutoDownshift = Direction < 0;
					// Blip on a downshift into a forward gear: the throttle opens until the engine
					// reaches the speed the road turns it at in the new gear.
					bAutoBlip = false;
					// A lever comes from neutral, where the engine has dropped to idle: it needs the blip on the way up too.
					if ((Direction < 0 || bPendingDirectGear) && State.SelectedGear > 0)
					{
						const double NewRatio = Car.ForwardGearRatios[State.SelectedGear - 1] * Car.FinalDriveRatio;
						AutoBlipTargetRpm = FMath::Abs(DrivenOmega()) * NewRatio * 60.0 / Tau;
						bAutoBlip = AutoBlipTargetRpm > State.EngineRpm + AutoClutchBlipBandRpm;
					}
				}
			}
			else
			{
				bPendingDirectGear = false;
				// Refused, or already at the end of the box: drop what is waiting.
				PendingManualGearStep = 0;
				PendingManualGearAgeS = 0.0;
				if (bAuto && AutoPhase != 0)
				{
					AutoPhase = 3;
					AutoPhaseTimeS = 0.0;
					bAutoBlip = false;
				}
			}
		}
	}
	else if (!State.bManual)
	{
		PendingManualGearStep = 0;
		PendingManualGearAgeS = 0.0;
	}
	double ForwardRatio = (State.bInReverse ? Car.ReverseGearRatio : Car.ForwardGearRatios[State.Gear]) * Car.FinalDriveRatio;
	const double SignDirection = State.bInReverse ? -1.0 : 1.0;
	State.ShiftTimeS = FMath::Max(0.0, State.ShiftTimeS - Dt);
	State.SinceShiftS += Dt;
	State.HeldPedal = OsdsDynamics::StepHeldPedal(State.HeldPedal, Throttle, Dt);
	// A mechanical handbrake can stop a driven rear axle while the car is still moving.
	// Ignore its shift signal through lever release and briefly while the tyres spin back up.
	// End the hold as soon as the axle catches up, at walking pace or after 250 ms.
	if (State.bManual || State.bInReverse || Velocity.SizeSquared2D() <= 4.0)
	{
		RearLockHoldS = 0.0;
	}
	else if ((Controls.bHandbrake || State.HandbrakeAmount > 0.0) &&
		Car.ParkingBrakeType != TEXT("electric") && Car.IsDrivenWheel(2))
	{
		RearLockHoldS = 0.25;
	}
	else if (RearLockHoldS > 0.0)
	{
		RearLockHoldS = FMath::Abs(DrivenOmega()) * TireRadiusM >= 0.8 * FMath::Abs(Speed)
			? 0.0 : FMath::Max(0.0, RearLockHoldS - Dt);
	}
	if (!State.bManual && State.ShiftTimeS <= 0.0 && !State.bInReverse && RearLockHoldS <= 0.0)
	{
		// The shift map follows the pedal (Throttle is the driver's pedal here,
		// before traction control trims it). It reads the road speed, as a gearbox's
		// controller reads its output shaft, not the engine's speed: through a shift and
		// with the clutch slipping the engine runs apart from the road (it dropped to idle
		// and called down shift after shift: 19 mph in first at 851 rpm on the Dragon).
		// Both inputs below use the output shaft once the rear axle is rolling again.
		const double RoadRpm = FMath::Abs(DrivenOmega()) * ForwardRatio * 60.0 / Tau;
		const int32 Next = OsdsDynamics::SelectAutomaticGear(Car, State.Gear, RoadRpm,
			// Both the shift point and its guard read the output shaft (a gearbox changes up on its output
			// speed, spinning tyres or not): reading the car's own speed kept the Mustang in 1st on its fuel
			// cut with the rears spinning, 5000 rpm from 16 to 24 mph on the Dragon.
			FMath::Abs(DrivenOmega()) * ForwardRatio, Throttle, State.bServiceBrake || BrakeAmount > 0.01,
			Speed * Omega.Z / OsdsDynamics::GravityMps2, State.HeldPedal);
		int32 NextGear = Next;
		// At the limiter, change up: a driven tyre's slip at speed (a few percent) keeps the road's
		// speed under the upshift point while the engine sits on its fuel cut (the C8 held 5th at
		// 6619 rpm and 153 mph, its road speed reading 6350).
		if (NextGear == State.Gear && State.Gear < Car.ForwardGearRatios.Num() - 1 && !(State.bServiceBrake || BrakeAmount > 0.01) &&
			State.EngineRpm >= Car.FuelCutSpeedRpm * 0.98 && RoadRpm > Car.AutomaticUpshiftSpeedRpm * 0.85)
		{
			NextGear = State.Gear + 1;
		}
		// A gear lever is moved by a driver, who does not change up because the tyres spin: not until the car
		// itself does 0.6 of the speed its driven wheels show (estimate). The turbo Miata went to 2nd at 12 mph
		// and 3rd at 18 mph on a full-throttle launch, then back down to 2nd. Nor does he sit on the fuel cut: after
		// 0.25 s of it he changes up anyway (estimate).
		// The time on the cut runs from its first touch, also before the shift point is reached; the engine bounces on it.
		State.SpinHoldS = State.EngineRpm < Car.FuelCutSpeedRpm * 0.9 ? 0.0
			: State.SpinHoldS + (State.SpinHoldS > 0.0 || State.EngineRpm >= Car.FuelCutSpeedRpm * 0.98 ? Dt : 0.0);
		if (NextGear > State.Gear && Car.TransmissionKind == TEXT("manual") && State.SpinHoldS < 0.25 &&
			FMath::Abs(Speed) < 0.6 * FMath::Abs(DrivenOmega()) * TireRadiusM)
		{
			NextGear = State.Gear;
		}
		// Up one gear at a time (a kickdown may still drop two).
		NextGear = FMath::Min(NextGear, State.Gear + 1);
		if (AutomaticGearLimit > 0)
		{
			NextGear = FMath::Min(NextGear, FMath::Max(AutomaticGearLimit - 1, State.Gear));
		}
		const int32 Direction = NextGear > State.Gear ? 1 : NextGear < State.Gear ? -1 : 0;
		const bool bAtLimit = Direction > 0 && State.EngineRpm >= Car.FuelCutSpeedRpm * 0.98;
		if (Direction != 0 && !OsdsDynamics::IsShiftTooSoon(Car, Direction, State.LastShiftDirection, State.SinceShiftS, RoadRpm, Throttle, bAtLimit))
		{
			State.Gear = NextGear;
			State.ShiftTimeS = Car.GearShiftDurationS;
			State.LastShiftDirection = Direction;
			State.SinceShiftS = 0.0;
			State.SpinHoldS = 0.0;
			ForwardRatio = Car.ForwardGearRatios[State.Gear] * Car.FinalDriveRatio;
		}
	}

	// Lateral force per contact from this interval's relaxed slip angle.
	for (int32 WheelIndex = 0; WheelIndex < 4; ++WheelIndex)
	{
		FOsdsWheelState& Wheel = State.Wheels[WheelIndex];
		FContactRow& Row = Rows[WheelIndex];
		if (!Row.bValid)
		{
			Wheel.LoadN = 0.0;
			Wheel.RollingSlipAngleRad = 0.0;
			Wheel.SlipAngleRad = 0.0;
			Wheel.LongitudinalForceN = 0.0;
			Wheel.LateralForceN = 0.0;
			Wheel.LimitForwardN = 0.0;
			Wheel.LimitSideN = 0.0;
			continue;
		}
		const double Fz = Row.Load;
		Wheel.LoadN = Fz;
		double SlipAngle = 0.0;
		if (Fz > 0.0)
		{
			SlipAngle = OsdsDynamics::ComputeRelaxedSlipAngleRad(Car, Row.ForwardSpeed, Row.LateralSpeed, Dt, Fz,
				Wheel.RollingSlipAngleRad);
		}
		else
		{
			Wheel.RollingSlipAngleRad = 0.0;
		}
		Wheel.SlipAngleRad = SlipAngle;
		const int32 Axle = WheelIndex < 2 ? 0 : 1;
		// The tyre's pressure moves its peak grip (MF-Tyre 6.1 pressure term), on every surface.
		// The set (cold) pressure against the placard's moves the grip; the heat's own pressure rise is
		// part of the tyre's temperature curve (measured on a tyre filled to its placard), so it is not
		// counted twice. The pressure the tyre runs at now is shown.
		const double ColdPsi = AxleValue(Car.TyrePressurePsiByAxle, Axle, 32.0);
		const double RefColdPsi = AxleValue(Car.TyrePressureRefPsiByAxle, Axle, 32.0);
		Wheel.TyrePressurePsi = OsdsTyreHeat::HotPressurePsi(ColdPsi, Wheel.Heat.GasC);
		Wheel.HeatGrip = bTyreHeat ? OsdsTyreHeat::GripScale(Car, Wheel.Heat) : 1.0;
		const double PressureGrip = OsdsDynamics::TyrePressureGripScale(ColdPsi, RefColdPsi) * Wheel.HeatGrip;
		Row.Mu = OsdsDynamics::ComputeFrictionCoefficient(Car, Axle, Fz, Wheel.SurfaceGrip * PressureGrip);
		Wheel.FrictionCoefficient = Row.Mu;
		double RoadLean = FMath::Asin(FMath::Clamp(Right.Dot(Row.Normal), -1.0, 1.0));
		// A beam axle stands on its two tyres: whatever the body rolls, the axle does not, so its tyres stay as upright on
		// a flat road as they were set, and a bump under one wheel leans both.
		if (bSolidAxle && Axle == 1)
		{
			RoadLean += FMath::Atan((Lengths[2] - Lengths[3]) / FMath::Max(Car.RearTrackM, 0.5));
		}
		if (OsdsDynamics::UsesTmeasy(Car))
		{
			// The slip force comes from the combined TMeasy curve in each substep; here only
			// the camber thrust (the same term the legacy law adds).
			// A stiffer (wider) axle's tyres reach the same force at a smaller slip angle.
			const double SlipScale = FMath::Max(AxleValue(Car.AxleSlipStiffness, Axle, 1.0), 0.1);
			Row.SlipY = FMath::Tan(FMath::Clamp(SlipAngle, -1.4, 1.4)) * SlipScale;
			Row.GripScale = FMath::Max(Wheel.SurfaceGrip, 0.0) * AxleValue(Car.AxleGripMultiplier, Axle, 1.0) * PressureGrip;
			OsdsDynamics::FTmeasyCurve CurveX, CurveY;
			OsdsDynamics::GetTmeasyCurves(Car, Fz, Row.GripScale, CurveX, CurveY, Wheel.SurfaceSlide);
			Row.Mu = Fz > 1.0 ? CurveY.PeakForce / Fz : 0.0;
			Wheel.FrictionCoefficient = Row.Mu;
			Wheel.LimitForwardN = CurveX.PeakForce;
			Wheel.LimitSideN = CurveY.PeakForce;
			Wheel.PeakSlipAngleRad = FMath::Atan(CurveY.PeakSlip / SlipScale);
			Row.SideForce = OsdsDynamics::ComputeLateralForceN(Car, Fz, Row.Mu, 0.0,
				Wheel.InclinationRad - RoadLean, Row.ForwardSpeed);
		}
		else
		{
			Wheel.LimitForwardN = Fz * Row.Mu;
			Wheel.LimitSideN = Fz * Row.Mu * Car.LateralGripScale;
			Wheel.PeakSlipAngleRad = OlderTyrePeakSlipAngleRad;
			Row.SideForce = OsdsDynamics::ComputeLateralForceN(Car, Fz, Row.Mu, SlipAngle,
				Wheel.InclinationRad - RoadLean, Row.ForwardSpeed);
		}
	}

	// Stability control (see the Esc constants): once per step, from the body's motion and the rack.
	{
		double MuSum = 0.0;
		int32 MuCount = 0;
		for (int32 WheelIndex = 0; WheelIndex < 4; ++WheelIndex)
		{
			if (Rows[WheelIndex].bValid)
			{
				MuSum += State.Wheels[WheelIndex].FrictionCoefficient;
				++MuCount;
			}
		}
		// d(Forward)/dt = Omega x Forward: its share along Right is the yaw rate, + turning right.
		const double YawRate = Omega.Cross(Forward).Dot(Right);
		State.EscYawRadPerS = YawRate;
		const double Presence = SmoothStep(EscFadeInLowMps, EscFadeInHighMps, Speed);
		const bool bHandbrakeTurn = State.HandbrakeAmount > 0.3 && Car.ParkingBrakeType != TEXT("electric");
		const bool bEsc = Car.bStabilityControlEnabled && bStabilityControlSwitch && !State.bInReverse && !bHandbrakeTurn &&
			Presence > 0.0 && MuCount >= 3 && !State.bRoofDown;
		double Over = 0.0;
		double Under = 0.0;
		double TurnSign = 0.0;
		double RefSign = 0.0;
		if (bEsc)
		{
			const double G = OsdsDynamics::GravityMps2;
			// Tuning's ESC level widens the dead bands (Sport); 1 is the maker's calibration.
			const double EscBand = FMath::Max(Car.StabilityControlDeadbandScale, 0.1);
			const double K = OsdsUnits::ToRadians(Car.StabilityControlUndersteerDegPerG) / G;
			const double FrictionYaw = EscFrictionMargin * (MuSum / MuCount) * G / Speed;
			const double SteadyRef = FMath::Clamp(Speed * Steering / (Car.WheelbaseM + K * Speed * Speed), -FrictionYaw, FrictionYaw);
			State.EscReferenceYawRadPerS += (SteadyRef - State.EscReferenceYawRadPerS) * (1.0 - FMath::Exp(-Dt / EscReferenceLagS));
			const double RefYaw = State.EscReferenceYawRadPerS;
			// Oversteer: the car turns further than the steering asks, or the other way to it (a slide the
			// driver is already countersteering).
			TurnSign = FMath::Abs(YawRate) > 0.02 ? FMath::Sign(YawRate) : 0.0;
			const double Excess = TurnSign * (YawRate - RefYaw);
			Over = FMath::Max(Excess - EscBand * (EscYawDeadbandRadPerS + EscYawDeadbandFraction * FMath::Abs(RefYaw)), 0.0);
			// Side slip at the CG with the tail out (turning right, the velocity points left of the nose).
			const double Beta = FMath::Atan2(Velocity.Dot(Right), FMath::Max(Speed, 1.0));
			const double BetaLimit = EscBand * OsdsUnits::ToRadians(FMath::Lerp(EscBetaLowSpeedDeg, EscBetaHighSpeedDeg, SmoothStep(10.0, 30.0, Speed)));
			Over += EscBetaGainPerS * FMath::Max(-TurnSign * Beta - BetaLimit, 0.0);
			// Understeer: the car turns less than the steering asks (and the tyres could give).
			RefSign = FMath::Abs(RefYaw) > 0.02 ? FMath::Sign(RefYaw) : 0.0;
			const double Short = RefSign * (RefYaw - YawRate);
			Under = Over > 0.0 ? 0.0 : FMath::Max(Short - EscBand * (EscUnderDeadbandRadPerS + EscUnderDeadbandFraction * FMath::Abs(RefYaw)), 0.0);
			Over *= Presence;
			Under *= Presence;
		}
		else
		{
			State.EscReferenceYawRadPerS = 0.0;
		}
		const double Filter = 1.0 - FMath::Exp(-Dt / EscFilterS);
		State.EscOversteer += (Over - State.EscOversteer) * Filter;
		State.EscUndersteer += (Under - State.EscUndersteer) * Filter;
		double Target[4] = { 0.0, 0.0, 0.0, 0.0 };
		if (bEsc && TurnSign != 0.0 && State.EscOversteer > 1.0e-3)
		{
			// Brake the outer front: turning right, the left front (wheel 0).
			Target[TurnSign > 0.0 ? 0 : 1] = FMath::Min(EscOverGainNmPerRadPerS * State.EscOversteer, EscFrontBrakeShare * Car.FrontBrakeTorqueNm);
		}
		if (bEsc && RefSign != 0.0 && State.EscUndersteer > 1.0e-3)
		{
			// Brake the inner rear: turning right, the right rear (wheel 3).
			Target[RefSign > 0.0 ? 3 : 2] = FMath::Min(EscUnderGainNmPerRadPerS * State.EscUndersteer, EscRearBrakeShare * Car.RearBrakeTorqueNm);
		}
		bool bActing = false;
		for (int32 WheelIndex = 0; WheelIndex < 4; ++WheelIndex)
		{
			const double Full = WheelIndex < 2 ? EscFrontBrakeShare * Car.FrontBrakeTorqueNm : EscRearBrakeShare * Car.RearBrakeTorqueNm;
			double& Nm = State.EscBrakeNm[WheelIndex];
			Nm = MoveToward(Nm, Target[WheelIndex], Dt * Full / (Target[WheelIndex] > Nm ? EscBuildS : EscReleaseS));
			bActing |= Nm > EscActingBrakeNm;
		}
		const double CutTarget = bEsc ? FMath::Clamp(EscCutPerOverRadPerS * State.EscOversteer + EscCutPerUnderRadPerS * State.EscUndersteer, 0.0, EscCutMax) : 0.0;
		State.EscCut = MoveToward(State.EscCut, CutTarget, Dt * (CutTarget > State.EscCut ? EscCutRisePerS : EscCutFallPerS));
		bActing |= State.EscCut > EscActingCut;
		// Regeneration off as soon as the car oversteers (a tenth of a rad/s past the dead band takes it all).
		const double RegenTarget = bEsc ? FMath::Clamp(EscRegenCutPerOverRadPerS * State.EscOversteer, 0.0, 1.0) : 0.0;
		State.EscRegenCut = MoveToward(State.EscRegenCut, RegenTarget, Dt * (RegenTarget > State.EscRegenCut ? EscCutRisePerS : EscCutFallPerS));
		State.EscLightS = bActing ? EscLightHoldS : FMath::Max(0.0, State.EscLightS - Dt);
		State.bEscActing = bActing;
	}

	// A race driver without traction control does not hold the pedal down on spinning tyres: off the line he feeds the
	// throttle in and keeps the tyres near their best slip. A key or a trigger cannot, so from a standstill at full pedal
	// the same torque loop as traction control's stands for his foot, until 65 mph or the first lift.
	if (!Car.bLaunchFoot || !OsdsDynamics::LaunchFootOn() || Throttle < 0.8 || BrakeAmount > 0.1 || FMath::Abs(Speed) > LaunchFootEndMps)
	{
		State.bLaunchFoot = false;
	}
	else if (FMath::Abs(Speed) < 2.0)
	{
		State.bLaunchFoot = true;
	}
	const bool bThrottleAid = Car.bTractionControlEnabled || State.bLaunchFoot;
	if (!bThrottleAid || Throttle <= 0.0)
	{
		State.TcCut = 0.0;
		State.TcIntegral = 0.0;
		State.TcSlip = 0.0;
		State.TcSlipFiltered = 0.0;
	}
	const double PedalThrottle = Throttle;
	State.PedalThrottle = PedalThrottle;
	State.SoundThrottle = Throttle;
	State.SoundCombustion = 0.0;
	State.SoundShaftLoad = 0.0;
	const bool bElectric = IsElectric();
	const double SoundPeakTorqueNm = OsdsDynamics::PeakEngineTorqueNm(Car);
	const double Ds = Dt / Substeps;
	const double SubstepWeight = 1.0 / Substeps;
	// Mean brake power at each disc over the step (W), for the heat.
	double BrakePowerW[4] = { 0.0, 0.0, 0.0, 0.0 };
	State.HandbrakeAmount = MoveToward(State.HandbrakeAmount, Controls.bHandbrake ? 1.0 : 0.0,
		Dt / (Controls.bHandbrake ? HandbrakeApplyS : HandbrakeReleaseS));
	// An electric parking brake at speed brakes all four wheels through ABS (and ESC), as the C8's and
	// Model 3's do when the switch is held; parked (under 2 m/s) it holds the rears as a lever does.
	const bool bElectricPark = Car.ParkingBrakeType == TEXT("electric") && FMath::Abs(Speed) > 2.0;
	if (bElectricPark && State.HandbrakeAmount > 0.0)
	{
		BrakeAmount = FMath::Max(BrakeAmount, 0.6 * State.HandbrakeAmount);
	}
	const double ParkingBrakeNm = bElectricPark ? 0.0
		: State.HandbrakeAmount * Car.ParkingBrakeTorqueNm;
	double AxleSpeed = 0.0;
	const bool bPowerShift = !bElectric && State.ShiftTimeS > 0.0 && Car.bShiftUnderPower && !State.bManual && !State.bInReverse &&
		Car.TransmissionKind == TEXT("automatic") && State.LastShiftDirection > 0 && State.Gear > 0 && !State.bLaunchArmed;
	// How long the change waited in this step for the engine to come down.
	double ShiftHeldS = 0.0;

	for (int32 Substep = 0; Substep < Substeps; ++Substep)
	{
		// Traction control: torque reduction from how far the most-slipping
		// driven wheel is past its target slip.
		if (bThrottleAid && PedalThrottle > 0.0)
		{
			double Ratio = 0.0;
			for (int32 WheelIndex = 0; WheelIndex < 4; ++WheelIndex)
			{
				const FOsdsWheelState& Wheel = State.Wheels[WheelIndex];
				if (!Car.IsDrivenWheel(WheelIndex)) continue;
				if (Wheel.LoadN > 0.0)
				{
					Ratio = FMath::Max(Ratio, Wheel.TractionControlSlip * SignDirection /
						FMath::Max(FMath::Max(Car.TractionControlTargetSlipRatio, Wheel.PeakSlip), 0.01));
				}
				else
				{
					// A driven wheel off the ground (the Corvette beached on a wall end at Doraville,
					// rear wheels free: 6600 rpm in first at 0 mph, full pedal). The real system reads
					// wheel-speed sensors, not tyre force: a wheel turning faster than the car moves
					// is slip, with or without load (3 m/s floor, as a sensor's reference speed).
					const double Surface = Wheel.AngularSpeedRadPerSecond * TireRadiusM * SignDirection;
					const double Ground = Wheel.ForwardSpeedMps * SignDirection;
					const double FreeSlip = (Surface - Ground) / FMath::Max(FMath::Abs(Ground), 3.0);
					Ratio = FMath::Max(Ratio, FreeSlip / FMath::Max(Car.TractionControlTargetSlipRatio, 0.01));
				}
			}
			State.TcSlipFiltered += (Ratio - State.TcSlipFiltered) * (1.0 - FMath::Exp(-Ds / TcFilterS));
			State.TcSlip = MoveToward(State.TcSlip, State.TcSlipFiltered, TcSlipSlewPerSecond * Ds);
			const double Excess = State.TcSlip - 1.0;
			if (State.ShiftTimeS <= 0.0)
			{
				// While the clutch slips at its capacity the wheels take the
				// flywheel, not the throttle: cutting harder would not help.
				const double IntegralStep = Ds * Car.TractionControlIntegralGainPerSecond * FMath::Clamp(Excess, -1.0, 0.5);
				if (!State.bClutchSaturated || IntegralStep < 0.0)
				{
					State.TcIntegral = FMath::Clamp(State.TcIntegral + IntegralStep, 0.0, 0.9);
				}
				const double Wanted = FMath::Clamp(State.TcIntegral + TcProportional * FMath::Clamp(Excess, -1.0, 2.0) +
					TcOvershoot * FMath::Max(Excess - 1.0, 0.0), 0.0, 0.9);
				State.TcCut = FMath::Clamp(Wanted, State.TcCut - TcCutRateDown * Ds,
					State.TcCut + (State.bClutchSaturated ? 0.0 : TcCutRateUp * Ds));
			}
			Throttle = PedalThrottle * (1.0 - State.TcCut);
		}
		// Stability control's engine cut, on top of traction control's.
		if (State.EscCut > 0.0)
		{
			Throttle = PedalThrottle * (1.0 - (bThrottleAid && PedalThrottle > 0.0 ? State.TcCut : 0.0)) * (1.0 - State.EscCut);
		}

		double ClutchLoad = 0.0;
		// Torque the gearbox input receives: the clutch's, multiplied by a slipping torque converter.
		double OutputLoad = 0.0;
		// The gearbox's input shaft turns at InputRatio times the axle, and the axle gets TorqueRatio times its torque.
		// Both are the gear, except in a change up under power: there the torque goes over to the next gear first, so the
		// push drops by the step between the gears, and then the speed. The converter slips in between all the while.
		double InputRatio = ForwardRatio, TorqueRatio = ForwardRatio;
		const double OldRatio = bPowerShift ? Car.ForwardGearRatios[State.Gear - 1] * Car.FinalDriveRatio : ForwardRatio;
		if (bPowerShift)
		{
			const double LeftS = State.ShiftTimeS + ShiftHeldS - Substep * Ds;
			const double Done = FMath::Clamp(1.0 - LeftS / FMath::Max(Car.GearShiftDurationS, Dt), 0.0, 1.0);
			TorqueRatio = FMath::Lerp(OldRatio, ForwardRatio, FMath::Min(Done / PowerShiftTorquePhase, 1.0));
			InputRatio = FMath::Lerp(OldRatio, ForwardRatio, FMath::Max((Done - PowerShiftTorquePhase) / (1.0 - PowerShiftTorquePhase), 0.0));
		}
		if (bElectric)
		{
			ClutchLoad = MotorTorqueNm(Throttle, ForwardRatio, SignDirection, Speed);
			State.SoundCombustion += FMath::Abs(ClutchLoad) / (Substeps * FMath::Max(Car.ElectricMotorPeakTorqueNm, 1.0));
			State.SoundShaftLoad += ClutchLoad / (Substeps * FMath::Max(Car.ElectricMotorPeakTorqueNm, 1.0));
		}
		else
		{
			State.EngineRpm = State.EngineOmegaRadPerSecond * 60.0 / Tau;
			const double Rpm = State.EngineRpm;
			// The pedal opens the throttle plate; the cylinders fill by how much air that opening
			// passes against what the engine draws at this speed (OsdsDynamics::EngineLoad).
			// Traction and stability control cut torque (spark and fuel), not air: their cut scales the
			// load the plate gives, so a 30 % cut takes 30 % of the torque at any pedal.
			const double Cut = PedalThrottle > 1.0e-6 ? FMath::Clamp(Throttle / PedalThrottle, 0.0, 1.0) : 1.0;
			// The air the plate passes; the cut does not shut the plate.
			const double PlateLoad = OsdsDynamics::EngineLoad(Car, PedalThrottle, Rpm);
			// The cylinders burn the air they take in: a naturally aspirated engine's indicated torque
			// (the published brake torque plus its friction) follows the air's density, against the
			// 1.225 kg/m3 the cars are calibrated in. Denver's 1600 m takes about 15 % (the rule of
			// thumb, about 3 % per 1000 ft); a turbo holds its boost.
			const double AirCharge = Car.bTurbocharged ? 1.0 : FMath::Clamp(AirDensityKgPerM3 / 1.225, 0.5, 1.2);
			// The turbo: its boost builds with the engine's speed and an open throttle, behind its lag, and
			// vents at once when the throttle shuts (the blow-off valve). The torque curve is the engine at
			// full boost; with less, the cylinders take less air in proportion to the manifold pressure.
			double BoostScale = 1.0;
			if (Car.TurboBoostPsi > 0.0)
			{
				const double Spool = SmoothStep(Car.TurboOnsetRpm, Car.TurboFullBoostRpm, Rpm);
				// The boost follows the plate, not the torque: a traction control cut leaves the plate
				// open and the turbo spooled, so the boost is there when the cut lets go.
				const double Open = FMath::Clamp((PlateLoad - 0.6) / 0.35, 0.0, 1.0);
				const double Target = Car.TurboBoostPsi * Spool * Open;
				const double Tc = Target > State.BoostPsi ? Car.TurboLagS : 0.12;
				State.BoostPsi += (Target - State.BoostPsi) * FMath::Min(Ds / Tc, 1.0);
				const double AtmPsi = 14.696;
				const double Eta = (1.0 / FMath::Clamp(Car.TurboOffBoostFraction, 0.2, 1.0) - 1.0) * AtmPsi / Car.TurboBoostPsi;
				BoostScale = (AtmPsi + Eta * State.BoostPsi) / (AtmPsi + Eta * Car.TurboBoostPsi);
				// The gauge: boost, or the manifold's vacuum behind a part-closed plate (about -10 psi, 20 inHg, shut).
				State.ManifoldGaugePsi = State.BoostPsi - 9.8 * (1.0 - PlateLoad);
			}
			// What the engine makes and what it loses at a speed, on this pedal and this boost.
			auto EngineAt = [&](double AtRpm, double AtPlateLoad, double& OutTorque, double& OutDrag)
			{
				const double Friction = Car.EngineFrictionTorqueNm + Car.EngineFrictionTorqueNmPerRpm * AtRpm;
				const double Load = AtPlateLoad * Cut;
				OutTorque = AtRpm < Car.FuelCutSpeedRpm ? (OsdsDynamics::SampleEngineTorqueNm(Car, AtRpm) * BoostScale + Friction) * AirCharge * Load : 0.0;
				OutDrag = Friction * (AtRpm > Car.IdleSpeedRpm ? 1.0 : 0.5);
				// A closed throttle also pumps against manifold vacuum; at full throttle that loss is
				// already in the published curve.
				if (AtRpm > Car.IdleSpeedRpm)
				{
					OutDrag += (Car.EnginePumpingTorqueNm + Car.EnginePumpingTorqueNmPerRpm * AtRpm) * (1.0 - Load);
				}
			};
			double Torque = 0.0, Drag = 0.0;
			EngineAt(Rpm, PlateLoad, Torque, Drag);
			double Governor = FMath::Clamp((Car.GovernorSpeedRpm - Rpm) * 0.8, 0.0, 100.0);
			AxleSpeed = DrivenOmega() * SignDirection;
			// The clutch (or converter, dual clutch) couples engine and driven
			// wheels in proportion to their speed difference, never harder than
			// the torque that closes the gap in one substep. In low gears that cap
			// binds below clutch_stiffness, so it is part of each car's
			// calibrated launch: it is evaluated at the substep the cars were
			// calibrated with (Godot's 1/360 s), not the actual one, which keeps
			// the clutch the same at every physics rate and is stable for any
			// substep up to that length.
			// On the overrun the driveline's losses work the other way, so the same clutch torque moves the wheels more.
			auto CouplingCap = [&](bool bOverrun)
			{
				const double Reflected = InputRatio * InputRatio * OsdsDynamics::DrivelineGain(Car, bOverrun) /
					(I * Differential.DrivenWheelCount());
				return 1.0 / (FMath::Max(Ds, ClutchCalibrationSubstepS) * (1.0 / Car.EngineRotationalInertiaKgM2 + Reflected));
			};
			const double Coupling = FMath::Min(Car.ClutchCouplingNmPerRadPerSecond,
				CouplingCap(State.EngineOmegaRadPerSecond < AxleSpeed * InputRatio));
			ClutchLoad = FMath::Clamp((State.EngineOmegaRadPerSecond - AxleSpeed * InputRatio) * Coupling,
				-Car.ClutchBackTorqueNm, Car.ClutchCapacityNm);
			// The launch speed follows the pedal, not the torque traction control leaves.
			const double LaunchTargetRpm = State.bLaunching ? Car.LaunchControlRpm
				: Car.LaunchSpeedRpm + PedalThrottle * Car.LaunchSpeedRpmPerThrottleFraction;
			if (State.bManual)
			{
				const double Capacity = Car.ClutchCapacityNm * (1.0 - SmoothStep(0.16, 0.88, State.ClutchPedal));
				// A dry clutch with the pedal up locks: below its capacity it carries whatever torque
				// keeps engine and gearbox together. That stiffness is the most a substep can take
				// without overshooting (the 1/(dt I) cap the automatic's coupling uses); slipping
				// with the pedal part-way down it stays the calibrated viscous coupling.
				const double Engaged = 1.0 - SmoothStep(0.02, 0.16, State.ClutchPedal);
				// Locked, the clutch also carries this substep's engine torque, so engine and
				// gearbox end the substep at one speed instead of slipping by torque / stiffness.
				// A stalled engine makes no torque and has no governor: settle that first, so the
				// locked clutch does not carry torque the engine no longer makes.
				if (State.bStalled)
				{
					Torque = 0.0;
					Governor = 0.0;
					Drag = FMath::Min(26.0, State.EngineOmegaRadPerSecond * 0.85);
				}
				const double Gap = State.EngineOmegaRadPerSecond - AxleSpeed * ForwardRatio;
				const double EngineAhead = Engaged * (Torque + Governor - Drag) * Ds / Car.EngineRotationalInertiaKgM2;
				const double LockCoupling = CouplingCap(Gap + EngineAhead < 0.0);
				const double ManualCoupling = FMath::Lerp(FMath::Min(Car.ManualClutchCouplingNmPerRadPerSecond, LockCoupling), LockCoupling, Engaged);
				ClutchLoad = State.SelectedGear == 0 ? 0.0 : FMath::Clamp((Gap + EngineAhead) * ManualCoupling, -Capacity, Capacity);
			}
			// Pulling away the clutch slips to hold the launch speed: in first (and reverse) only,
			// unless a torque converter does it (it slips in any gear). It held every gear: in 3rd at
			// 36 mph the Mustang's clutch slipped its engine to 4672 rpm against the road's 1900.
			else if ((State.Gear == 0 || State.bInReverse || Car.TransmissionKind == TEXT("automatic")) &&
				AxleSpeed * InputRatio * 60.0 / Tau < LaunchTargetRpm && ClutchLoad > 0.0)
			{
				ClutchLoad = FMath::Min(ClutchLoad, FMath::Max(0.0, Torque - Drag + (Rpm - LaunchTargetRpm) * 0.16));
			}
			// Launch control armed: the clutch is open and the engine is held at its launch speed.
			if (State.bLaunchArmed)
			{
				ClutchLoad = 0.0;
				if (Rpm > Car.LaunchControlRpm)
				{
					Torque = 0.0;
				}
			}
			// A torque converter (automatics only, not in manual mode) multiplies the torque it
			// passes while the turbine runs slower than the engine: stall_ratio at a standstill,
			// falling linearly to 1 at the coupling point (typical 1.8-2.4 and 0.85-0.9).
			double ConverterGain = 1.0;
			if (!State.bManual && Car.TransmissionKind == TEXT("automatic") && Car.TorqueConverterStallRatio > 1.0)
			{
				const double SpeedRatio = FMath::Clamp(AxleSpeed * InputRatio / FMath::Max(State.EngineOmegaRadPerSecond, 1.0), 0.0, 1.0);
				const double CouplingPoint = FMath::Max(Car.TorqueConverterCouplingSpeedRatio, 0.1);
				ConverterGain = 1.0 + (Car.TorqueConverterStallRatio - 1.0) * FMath::Max(0.0, 1.0 - SpeedRatio / CouplingPoint);
			}
			bool bShiftWaits = false;
			if (bPowerShift && InputRatio < OldRatio && State.SinceShiftS < PowerShiftWaitS)
			{
				// The engine gives up its spin as it slows. The next clutch gives the axle no more of that than the old
				// gear's push on this pedal, but always enough more than the engine makes to slow it, so the change ends.
				double OldTorque = 0.0, OldDrag = 0.0;
				const double OldRpm = FMath::Clamp(AxleSpeed * OldRatio * 60.0 / Tau, 0.0, Car.FuelCutSpeedRpm - 1.0);
				EngineAt(OldRpm, OsdsDynamics::EngineLoad(Car, PedalThrottle, OldRpm), OldTorque, OldDrag);
				const double MostNm = FMath::Max3((OldTorque - OldDrag) * OldRatio / (ForwardRatio * ConverterGain),
					Torque + Governor - Drag + PowerShiftSlowsEngine * Drag, 0.0);
				if (ClutchLoad > MostNm)
				{
					ClutchLoad = MostNm;
					bShiftWaits = true;
				}
			}
			// Any other gear change interrupts the drive, except on a dual clutch.
			if (State.ShiftTimeS > 0.0 && !bPowerShift && Car.TransmissionKind != TEXT("dct"))
			{
				ClutchLoad = 0.0;
				Torque *= 0.12;
			}
			if (!State.bManual && Throttle < 0.01 && Rpm < Car.IdleSpeedRpm + 200.0 && FMath::Abs(Speed) < 3.0)
			{
				ClutchLoad = 0.0;
			}
			// An automatic with the handbrake pulled at speed: the torque converter slips (the engine at idle
			// cannot hold the locked rear wheels round), as the auto clutch opens in manual mode.
			if (!State.bManual && State.HandbrakeAmount > 0.3 && FMath::Abs(Speed) > 2.0 && Car.ParkingBrakeType != TEXT("electric"))
			{
				ClutchLoad = 0.0;
				bShiftWaits = false;
			}
			if (bShiftWaits)
			{
				ShiftHeldS += Ds;
			}
			OutputLoad = ClutchLoad > 0.0 ? ClutchLoad * ConverterGain : ClutchLoad;
			// The sound's load is the torque against this car's own peak. It was a fixed 180 N m (the
			// Miata's), so the 637 N m Corvette reached full sound load at 28 % of its torque.
			State.SoundCombustion += (Torque + Governor) / (Substeps * SoundPeakTorqueNm);
			State.SoundShaftLoad += ClutchLoad / (Substeps * SoundPeakTorqueNm);
			// Fuel: the cylinders' work burns IsfcGPerKWh, never faster than a fuel-flow rule allows;
			// an empty tank makes no torque.
			if (Car.FuelStartKg > 0.0)
			{
				if (State.FuelKg <= 0.0)
				{
					Torque = 0.0;
					Governor = 0.0;
				}
				double FlowKgPerS = FMath::Max(Torque + Governor, 0.0) * State.EngineOmegaRadPerSecond * Car.IsfcGPerKWh / 3.6e9;
				if (Car.FuelFlowLimitKgPerH > 0.0)
				{
					FlowKgPerS = FMath::Min(FlowKgPerS, Car.FuelFlowLimitKgPerH / 3600.0);
				}
				State.FuelKg = FMath::Max(State.FuelKg - FlowKgPerS * Ds, 0.0);
			}
			State.EngineOmegaRadPerSecond = FMath::Clamp(
				State.EngineOmegaRadPerSecond + (Torque + Governor - Drag - ClutchLoad) * Ds / Car.EngineRotationalInertiaKgM2,
				State.bManual ? 0.0 : Car.MinimumAutomaticEngineSpeedRadPerSecond,
				Car.MaximumEngineSpeedRadPerSecond);
			if (State.bManual && !State.bStalled && State.EngineOmegaRadPerSecond < Car.StallEngineSpeedRadPerSecond)
			{
				State.bStalled = true;
			}
		}
		State.bClutchSaturated = !bElectric && ClutchLoad >= Car.ClutchCapacityNm * 0.98;
		State.ClutchTorqueNm = ClutchLoad;

		if (bElectric)
		{
			OutputLoad = ClutchLoad;
		}
		// Engines only: a motor's regeneration (regen_torque_nm) keeps the 4.3 sum until its numbers are checked against it.
		const double AxleTorque = OutputLoad * TorqueRatio * OsdsDynamics::DrivelineGain(Car, OutputLoad < 0.0 && !bElectric) * SignDirection;
		FOsdsDifferentialInput DiffInput;
		DiffInput.AxleTorqueNm = AxleTorque;
		for (int32 WheelIndex = 0; WheelIndex < 4; ++WheelIndex)
		{
			DiffInput.WheelOmegaRadPerSecond[WheelIndex] = State.Wheels[WheelIndex].AngularSpeedRadPerSecond;
		}
		DiffInput.DeltaTimeS = Ds;
		DiffInput.bDrive = bElectric ? FMath::Abs(ClutchLoad) > 0.0 : ClutchLoad > 0.0;
		DiffInput.Vehicle.Throttle = Throttle;
		DiffInput.Vehicle.SpeedMps = Speed;
		DiffInput.Vehicle.YawRateRadPerSecond = State.EscYawRadPerS;
		DiffInput.Vehicle.LateralAccelMps2 = Speed * State.EscYawRadPerS;
		DiffInput.Vehicle.SteerRackRad = Steering;
		FOsdsDifferentialOutput DiffOutput;
		Differential.Step(DiffInput, DiffOutput);
		const double* DriveTorque = DiffOutput.WheelTorqueNm;

		for (int32 WheelIndex = 0; WheelIndex < 4; ++WheelIndex)
		{
			FOsdsWheelState& Wheel = State.Wheels[WheelIndex];
			FContactRow& Row = Rows[WheelIndex];
			const double RearPedal = OsdsDynamics::RearBrakePedal(Car, BrakeAmount);
			double BrakeNm = WheelIndex < 2 ? BrakeAmount * Car.FrontBrakeTorqueNm : RearPedal * Car.RearBrakeTorqueNm;
			// A hot disc: the pads' friction falls and the same pedal stops less.
			Wheel.BrakeFade = bTyreHeat ? OsdsTyreHeat::BrakeFadeScale(Car, Wheel.Heat.BrakeC) : 1.0;
			BrakeNm *= Wheel.BrakeFade;
			// Stability control's pump adds pressure at one wheel, up to that wheel's full brake; ABS
			// below still keeps the wheel from locking.
			BrakeNm = FMath::Min(BrakeNm + State.EscBrakeNm[WheelIndex], WheelIndex < 2 ? Car.FrontBrakeTorqueNm : Car.RearBrakeTorqueNm);
			// Brake-based differential lock: a driven wheel outrunning its partner (beyond what the
			// corner asks) is braked, so the open differential's other side keeps pulling.
			if (Car.bBrakeDifferentialLock && BrakeAmount <= 0.0 && Throttle > 0.0 && FMath::Abs(Speed) < BrakeLockMaxSpeedMps &&
				Car.IsDrivenWheel(WheelIndex))
			{
				const double Track = WheelIndex < 2 ? Car.FrontTrackM : Car.RearTrackM;
				const double Excess = (FMath::Abs(Wheel.AngularSpeedRadPerSecond) -
					FMath::Abs(State.Wheels[WheelIndex ^ 1].AngularSpeedRadPerSecond)) * R - FMath::Abs(State.EscYawRadPerS) * Track;
				BrakeNm += FMath::Clamp((Excess - BrakeLockDeadBandMps) * BrakeLockGainNmPerMps, 0.0,
					BrakeLockMaxShare * (WheelIndex < 2 ? Car.FrontBrakeTorqueNm : Car.RearBrakeTorqueNm));
			}
			const double RowSpeed = Row.bValid ? Row.ForwardSpeed : 0.0;
			// ABS: a per-wheel pressure modulator cycling each tyre about its peak slip.
			if (Car.bAbsEnabled && BrakeNm > 0.0 && FMath::Abs(RowSpeed) > 1.5)
			{
				const double Target = Wheel.PeakSlip * (WheelIndex < 2 ? AbsFrontTargetOverPeak : AbsTargetOverPeak);
				// Braking slip is positive as the wheel turns slower than the road
				// in the direction of travel, forwards or in reverse.
				const double BrakingSlip = -Wheel.SlipRatio * FMath::Sign(RowSpeed);
				const double SlipError = (Target - BrakingSlip) / Target;
				Wheel.AbsRelease = FMath::Clamp(Wheel.AbsRelease + Ds * AbsGainPerSecond * FMath::Clamp(SlipError, -3.0, 1.0), 0.05, 1.0);
				BrakeNm *= FMath::Clamp(Wheel.AbsRelease + AbsProportional * FMath::Clamp(SlipError, -1.0, 0.0), 0.0, 1.0);
			}
			else
			{
				Wheel.AbsRelease = 1.0;
			}
			if (WheelIndex > 1)
			{
				BrakeNm = FMath::Max(BrakeNm, ParkingBrakeNm);
			}
			const double Spin = MoveToward(Wheel.AngularSpeedRadPerSecond + DriveTorque[WheelIndex] * Ds / I, 0.0, BrakeNm * Ds / I);
			if (!Row.bValid)
			{
				BrakePowerW[WheelIndex] += BrakeNm * 0.5 * FMath::Abs(Wheel.AngularSpeedRadPerSecond + Spin) * SubstepWeight;
				Wheel.AngularSpeedRadPerSecond = Spin;
				continue;
			}

			FOsdsLongitudinalSubstepInput Sub;
			Sub.NormalLoadN = Row.Load;
			Sub.FrictionCoefficient = Row.Mu;
			Sub.ForwardSpeedMps = Row.ForwardSpeed;
			Sub.LateralSpeedMps = Row.LateralSpeed;
			Sub.LateralForceN = Row.SideForce;
			Sub.StartAngularSpeedRadPerSecond = Wheel.AngularSpeedRadPerSecond;
			Sub.SpinAfterTorqueRadPerSecond = Spin;
			Sub.BrakeTorqueNm = BrakeNm;
			Sub.TireRadiusM = WheelR(WheelIndex);
			Sub.WheelInertiaKgM2 = I;
			Sub.SubstepS = Ds;
			Sub.LateralSlip = Row.SlipY;
			Sub.GripScale = Row.GripScale;
			Sub.SlideScale = Wheel.SurfaceSlide;
			const FOsdsLongitudinalSubstepOutput Out = OsdsDynamics::SolveLongitudinalSubstep(Car, Sub);
			Wheel.SlipRatio = Out.SlipRatio;
			Wheel.TractionControlSlip = Out.TractionControlSlip;
			Wheel.PeakSlip = Out.PeakSlipRatio;
			Wheel.GripUse = Out.GripUseFraction;
			BrakePowerW[WheelIndex] += BrakeNm * 0.5 * FMath::Abs(Wheel.AngularSpeedRadPerSecond + Out.EndAngularSpeedRadPerSecond) * SubstepWeight;
			Wheel.AngularSpeedRadPerSecond = Out.EndAngularSpeedRadPerSecond;
			Row.MeanLongitudinal += Out.LongitudinalForceN * SubstepWeight;
			Row.MeanLateral += Out.LateralForceN * SubstepWeight;
		}
	}

	State.ShiftTimeS += ShiftHeldS;

	// Forces at each contact patch, then aero and rolling resistance at the
	// centre of mass.
	State.RackAligningTorqueNm = 0.0;
	for (int32 WheelIndex = 0; WheelIndex < 4; ++WheelIndex)
	{
		FOsdsWheelState& Wheel = State.Wheels[WheelIndex];
		Wheel.SpinAngleRad = FMath::Fmod(Wheel.SpinAngleRad + Wheel.AngularSpeedRadPerSecond * Dt, Tau);
		const FContactRow& Row = Rows[WheelIndex];
		if (!Row.bValid)
		{
			Wheel.AligningTorqueNm = 0.0;
			continue;
		}
		Wheel.LongitudinalForceN = Row.MeanLongitudinal;
		Wheel.LateralForceN = Row.MeanLateral;
		// Aligning torque: the side force acts a trail behind the steering axis (the tyre's
		// pneumatic trail plus the caster's R sin(caster)); a force to the right steers the
		// wheel to the left. Fades in from walking pace, where the trail has no meaning.
		{
			const double Trail = OsdsDynamics::TmeasyPneumaticTrailM(Car, Row.Load, FMath::Tan(FMath::Clamp(Wheel.SlipAngleRad, -1.4, 1.4)))
				+ (WheelIndex < 2 ? R * FMath::Sin(CasterRad) : 0.0);
			Wheel.AligningTorqueNm = -Trail * Row.MeanLateral * SmoothStep(0.5, 3.0, FMath::Abs(Row.ForwardSpeed));
			if (WheelIndex < 2)
			{
				State.RackAligningTorqueNm += Wheel.AligningTorqueNm;
			}
		}
		FVector3d Force = Row.Normal * Row.Load + Row.WheelForward * Row.MeanLongitudinal + Row.WheelRight * Row.MeanLateral;
		// A puddle holds back the wheel that is in it: one side in water pulls the car to that side.
		Wheel.PuddleDragN = 0.0;
		if (Wheel.PuddleM > 0.0)
		{
			const int32 Axle = WheelIndex < 2 ? 0 : 1;
			const FVector3d Over = Row.WheelForward * Row.ForwardSpeed + Row.WheelRight * Row.LateralSpeed;
			const FVector3d Drag = OsdsWaterForces::PuddleDragN(Over, Wheel.PuddleM, OsdsDynamics::TyreWidthM(Car, Axle), AxleValue(Car.TyrePressurePsiByAxle, Axle, 32.0), MassKg, Dt);
			Wheel.PuddleDragN = Drag.Size();
			Force += Drag;
		}
		OutForces.bWheelActive[WheelIndex] = true;
		OutForces.WheelPointM[WheelIndex] = Row.Point;
		OutForces.WheelForceN[WheelIndex] = Force;
		OutForces.ForceN += Force;
		OutForces.TorqueNm += (Row.Point - Body.CenterOfMassM).Cross(Force);
	}
	// In a lake or a river: the water holds the car back and takes some of its weight.
	if (WaterDepthM > 0.0)
	{
		OutForces.ForceN += OsdsWaterForces::DragN(Velocity, WaterDepthM, MassKg, Dt) + FVector3d::UnitZ() * OsdsWaterForces::LiftN(WaterDepthM, MassKg);
	}
	// Drag on the speed through the air: a headwind adds to it, a tailwind takes from it, a
	// crosswind pushes the car sideways (at the centre of mass; no yaw moment from it yet).
	const FVector3d AirVelocity = Velocity - WindMps;
	const double AirSpeed = AirVelocity.Size();
	if (AirSpeed > 0.02)
	{
		OutForces.DragN = -AirVelocity / AirSpeed * 0.5 * AirDensityKgPerM3 * Car.DragAreaM2 * DragShare * AirSpeed * AirSpeed;
		OutForces.ForceN += OutForces.DragN;
		if (Car.DragHeightM > 0.0 && OsdsDynamics::BodyAirOn())
		{
			// The drag of a tall wing and cabin pulls above the centre of mass: load goes from the front tyres to the rear ones.
			OutForces.TorqueNm += (Up * (Car.DragHeightM - Car.CenterOfGravityHeightM)).Cross(OutForces.DragN);
		}
		// Downforce at each axle (a wing over the rear axle, a splitter at the front), on the speed along the car.
		if (Car.DownforceAreaM2ByAxle.Num() == 2 && (Car.DownforceAreaM2ByAxle[0] != 0.0 || Car.DownforceAreaM2ByAxle[1] != 0.0))
		{
			const double Along = FMath::Max(AirVelocity.Dot(Forward), 0.0);
			const double Q = 0.5 * AirDensityKgPerM3 * Along * Along;
			const double ToFront = Car.WheelbaseM * (1.0 - Car.FrontWeightFraction);
			const double ToRear = -Car.WheelbaseM * Car.FrontWeightFraction;
			for (int32 Axle = 0; Axle < 2; ++Axle)
			{
				// Ground effect: the axle's downforce against its ride height now (pitch moves the two apart).
				double HeightGain = 1.0;
				const double H0 = AxleValue(Car.AeroRideHeightM, Axle, 0.0);
				const double N = AxleValue(Car.AeroRideHeightExponent, Axle, 0.0);
				if (H0 > 0.0 && N != 0.0)
				{
					const double Travel = 0.5 * (Lengths[2 * Axle] + Lengths[2 * Axle + 1]) - Car.StaticSuspensionLengthM;
					const double Height = FMath::Max(H0 + Travel, 0.0);
					HeightGain = FMath::Clamp(FMath::Pow(H0 / FMath::Max(Height, 0.25 * H0), N), 0.5, 1.6);
					if (Car.AeroStallHeightM > 0.0 && Height < Car.AeroStallHeightM)
					{
						HeightGain *= 1.0 - FMath::Clamp(Car.AeroStallLoss, 0.0, 1.0) * FMath::Clamp((Car.AeroStallHeightM - Height) / Car.AeroStallHeightM, 0.0, 1.0);
					}
				}
				OutForces.AeroHeightGain[Axle] = HeightGain;
				State.AeroHeightGain[Axle] = HeightGain;
				OutForces.DownforceN[Axle] = Q * Car.DownforceAreaM2ByAxle[Axle] * DownforceShare[Axle] * HeightGain;
				const FVector3d Down = -Up * OutForces.DownforceN[Axle];
				const FVector3d Arm = Forward * (Axle == 0 ? ToFront : ToRear);
				OutForces.ForceN += Down;
				OutForces.TorqueNm += Arm.Cross(Down);
			}
		}
	}
	State.SideAirN = 0.0;
	if (Car.SideAreaM2 > 0.0 && AirSpeed > 1.0 && OsdsDynamics::BodyAirOn())
	{
		// A car that slides at speed shows the air its flank. The push grows with the slip angle, most at 45 deg
		// (sin 2b / 2: the slope at small angles, none when broadside or backwards as this simple form has it), and
		// acts behind the centre of mass on a race car, so it turns the car back into the wind of its own travel.
		const double Along = AirVelocity.Dot(Forward), Across = AirVelocity.Dot(Right);
		State.SideAirN = -0.5 * AirDensityKgPerM3 * Car.SideAreaM2 * FMath::Max(Along, 0.0) * Across;
		const FVector3d Push = Right * State.SideAirN;
		OutForces.ForceN += Push;
		OutForces.TorqueNm += (Forward * Car.SideCentreXM).Cross(Push);
	}
	if (SideDraftM2 != 0.0)
	{
		// The fast air between two cars side by side pulls at the leading one's rear quarter, a quarter wheelbase back (estimate).
		const FVector3d Pull = Right * (0.5 * AirDensityKgPerM3 * SideDraftM2 * FMath::Square(FMath::Max(AirVelocity.Dot(Forward), 0.0)));
		OutForces.ForceN += Pull;
		OutForces.TorqueNm += (Forward * (-0.25 * Car.WheelbaseM)).Cross(Pull);
	}
	const double SpeedMagnitude = Velocity.Size();
	if (SpeedMagnitude > 0.02)
	{
		const FVector3d Rolling(Velocity.X, Velocity.Y, 0.0);
		const double RollingSpeed = Rolling.Size();
		if (RollingSpeed > 0.01 && State.WheelContactCount > 0)
		{
			// The surface sets it (OsdsSurfaces: coarse texture rolls harder, soil about 5 times, Wong t1.2), and a
			// gravel bed ploughs each wheel in it (about 0.3 g for the whole car, Ambroz et al. 2020).
			// Each tyre rolls against the load it carries: downforce and banking add to it, a wheel in the air has none.
			const bool bByLoad = OsdsDynamics::RollingByLoadOn();
			double CrrScale = 0.0, PloughG = 0.0, CrrLoadN = 0.0;
			int32 Touching = 0;
			for (int32 WheelIndex = 0; WheelIndex < 4; ++WheelIndex)
			{
				if (!Rows[WheelIndex].bValid) continue;
				CrrScale += State.Wheels[WheelIndex].SurfaceCrr;
				CrrLoadN += State.Wheels[WheelIndex].SurfaceCrr * FMath::Max(Rows[WheelIndex].Load, 0.0);
				PloughG += 0.25 * State.Wheels[WheelIndex].SurfaceDragG;
				++Touching;
			}
			CrrScale = Touching > 0 ? CrrScale / Touching : 1.0;
			if (!bByLoad) CrrLoadN = MassKg * OsdsDynamics::GravityMps2 * CrrScale;
			OutForces.ForceN += -Rolling / RollingSpeed *
				FMath::Min(RollingSpeed * MassKg / Dt, OsdsDynamics::RollingCoefficient(Car) * CrrLoadN +
					MassKg * OsdsDynamics::GravityMps2 * PloughG + OsdsDynamics::SpeedDragN(Car, RollingSpeed));
		}
	}
	State.EngineRpm = State.EngineOmegaRadPerSecond * 60.0 / Tau;

	// Heat: the tyres from the power their forces spend sliding and rolling, the discs from the brakes.
	if (bTyreHeat)
	{
		for (int32 WheelIndex = 0; WheelIndex < 4; ++WheelIndex)
		{
			FOsdsWheelState& Wheel = State.Wheels[WheelIndex];
			const FContactRow& Row = Rows[WheelIndex];
			OsdsTyreHeat::FInput In;
			In.AirC = AirTemperatureC;
			In.RoadC = RoadCOf(Wheel.SurfaceType);
			In.bFront = WheelIndex < 2;
			In.bContact = Row.bValid && Row.Load > 0.0;
			In.SpeedMps = Row.bValid ? FVector2d(Row.ForwardSpeed, Row.LateralSpeed).Size() : FMath::Abs(Wheel.AngularSpeedRadPerSecond) * WheelR(WheelIndex);
			In.LoadN = Row.bValid ? Row.Load : 0.0;
			if (In.bContact)
			{
				const double SlideX = Wheel.AngularSpeedRadPerSecond * WheelR(WheelIndex) - Row.ForwardSpeed;
				In.SlidePowerW = FMath::Abs(Row.MeanLongitudinal * SlideX) + FMath::Abs(Row.MeanLateral * Row.LateralSpeed);
			}
			In.BrakePowerW = BrakePowerW[WheelIndex];
			const int32 Axle = WheelIndex < 2 ? 0 : 1;
			const double RefPsi = AxleValue(Car.TyrePressureRefPsiByAxle, Axle, 32.0);
			In.PressureRatio = RefPsi > 0.0 ? AxleValue(Car.TyrePressurePsiByAxle, Axle, 32.0) / RefPsi : 1.0;
			In.Wetness = RoadWetness;
			OsdsTyreHeat::Step(Wheel.Heat, Car, In, Dt);
		}
	}
}
