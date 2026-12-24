// Copyright OSDS contributors. All Rights Reserved.

#include "Vehicle/OsdsVehicleMovementComponent.h"

#include "Chaos/SimCallbackObject.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "Environment/OsdsWeather.h"
#include "Gameplay/OsdsTrackGrip.h"
#include "GameFramework/Actor.h"
#include "HAL/CriticalSection.h"
#include "HAL/PlatformTime.h"
#include "Misc/ScopeLock.h"
#include "PBDRigidsSolver.h"
#include "Physics/Experimental/PhysScene_Chaos.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsProxy/SingleParticlePhysicsProxy.h"
#include "Vehicle/CarDefinitionLoader.h"
#include "Vehicle/OsdsSurfaceKind.h"
#include "Vehicle/OsdsSurfaces.h"
#include "Vehicle/OsdsUnits.h"
#include "Vehicle/OsdsVehicleDynamics.h"
#include "World/OsdsTracks.h"
#include "World/OsdsPuddles.h"
#include "World/OsdsWorldTile.h"
#include "HAL/IConsoleManager.h"

static TAutoConsoleVariable<int32> CVarGearboxAutoClutch(
	TEXT("osds.Gearbox.AutoClutch"), 1,
	TEXT("Manual gearbox: 1 (default) the game works the clutch for you (shift with RB/LB or E/Q, a throttle blip on downshifts, no stall at a stop); 0 you hold the clutch (A or Shift) to shift."));

// The knock budget's size and refill. Shipped: 4 m/s and 1.5 rad/s, refilled at 1 m/s and 0.5 rad/s a second.
// The Codex review (2026-12-21) asked for an emergency cap only; 8 m/s and 3 rad/s refilled within a second
// passed the momentum tests (OSDS.Vehicle.CarContact.Momentum) but is not yet tried in a race: off for 4.3.
static TAutoConsoleVariable<float> CVarKnockMps(
	TEXT("osds.Vehicle.KnockMps"), 4.f, TEXT("The contact guard's knock budget: speed a hit may add at once (m/s)."));
static TAutoConsoleVariable<float> CVarKnockRadPerS(
	TEXT("osds.Vehicle.KnockRadPerS"), 1.5f, TEXT("The contact guard's knock budget: spin a hit may add at once (rad/s)."));
static TAutoConsoleVariable<float> CVarKnockRefillMps(
	TEXT("osds.Vehicle.KnockRefillMps"), 1.f, TEXT("The knock budget's speed refill (m/s each second)."));
static TAutoConsoleVariable<float> CVarKnockRefillRadPerS(
	TEXT("osds.Vehicle.KnockRefillRadPerS"), 0.5f, TEXT("The knock budget's spin refill (rad/s each second)."));
static TAutoConsoleVariable<int32> CVarKnockBudget(
	TEXT("osds.Vehicle.KnockBudget"), 1,
	TEXT("Contact guard: 1 (default) a hit may add up to 4 m/s and 1.5 rad/s at once (a car tapped from behind pulls away); 0 the old 3 g cap only (for A/B)."));

static TAutoConsoleVariable<int32> CVarTyreSkipsWalls(
	TEXT("osds.Vehicle.TyreSkipsWalls"), 1,
	TEXT("Suspension rays: 1 (default) a face steeper than about 78 degrees (a wall) or another car is not ground; 0 any face is (for A/B)."));

static TAutoConsoleVariable<int32> CVarTyreHeat(
	TEXT("osds.Vehicle.TyreHeat"), 1,
	TEXT("Tyre and brake heat: 1 (default) the grip follows the tread's temperature and hot discs fade; 0 off (grip as measured, for A/B)."));

static TAutoConsoleVariable<int32> CVarStabilityControl(
	TEXT("osds.Assists.StabilityControl"), 1,
	TEXT("Stability control (ESC) on the cars that have it in real life: 1 (default) on, as the real car starts; 0 off."));

static TAutoConsoleVariable<int32> CVarFarPhysics(
	TEXT("osds.Vehicle.FarPhysics"), 1,
	TEXT("Race cars with no car or wall near run their tyres, springs and engine 120 times a second instead of 360 (the body stays at 360): 1 (default) on; 0 off; 2 every car, the player's and touching ones too (tests only)."));

static TAutoConsoleVariable<int32> CVarFarRays(
	TEXT("osds.Vehicle.FarRays"), 3,
	TEXT("Ground rays under each tyre of a car that osds.Vehicle.FarPhysics runs less often: 3 (default) across the tread, as near cars; 1 under its centre, and across the tread 30 times a second to find kerbs."));

DEFINE_LOG_CATEGORY_STATIC(LogOsdsVehicle, Log, All);

/** Everything the physics thread owns for one vehicle; shared with the game thread under Mutex. */
struct FOsdsVehiclePhysicsState
{
	mutable FCriticalSection Mutex;
	FOsdsVehicleSim Sim;
	FOsdsVehicleControls Controls;
	int32 PendingShift = 0;
	/** The gear an H shifter's lever asks for; MIN_int32 none. */
	int32 PendingGear = MIN_int32;
	int32 PendingManual = -1;
	bool bPendingToggleManual = false;
	bool bPendingEngineStart = false;
	bool bPendingReset = false;
	FTransform PendingResetTransform = FTransform::Identity;
	/** Speed along the nose the reset car keeps (m/s, its wheels rolling with it). */
	double PendingResetSpeedMps = 0.0;
	FString LastGearMessage;
	FOsdsVehicleTelemetry Telemetry;
	TFunction<void(FOsdsVehicleDriverContext&)> Driver;
	Chaos::FSingleParticlePhysicsProxy* Proxy = nullptr;
	TWeakObjectPtr<UWorld> World;
	ECollisionChannel Channel = ECC_Visibility;
	FCollisionQueryParams QueryParams;
	double MaxWheelSubstepSeconds = 1.0 / 360.0;
	double SimTimeS = 0.0;
	int64 Steps = 0;
	double StepSecondsTotal = 0.0;
	/** Far cars (OsdsFarPhysics): what the game last said, and the force of the last model run with the steps it
	 *  still stands for. */
	OsdsFarPhysics::EMode FarMode = OsdsFarPhysics::EMode::Near;
	int32 HeldLeft = 0;
	FOsdsBodyForces HeldForces;
	int64 ModelRuns = 0;
	/** The velocity the body has after this step if nothing touches it, and full rate until this physics time after a touch. */
	bool bHaveExpected = false;
	FVector3d ExpectedVelocityMps = FVector3d::ZeroVector;
	double FullRateUntilS = 0.0;
	/** The body on each step since the game last took them (the lap clock), when asked for. */
	bool bTracePoses = false;
	TArray<FOsdsStepPose> PoseTrace;
	/** The body was put somewhere on this step (a reset): its next pose says so. */
	bool bMarkReset = false;
	/** Driven since the game last took it (the logbook). */
	FOsdsOdometer Driven;
	bool bActive = false;
	/** The car's mass properties in Chaos units (kg, cm, kg cm^2), principal axes = body axes. */
	double MassKg = 1.0;
	FVector3d CenterOfMassCm = FVector3d::ZeroVector;
	FVector3d InertiaKgCm2 = FVector3d::OneVector;
	/** Times the physics thread put back mass properties the game thread had recomputed. */
	int32 MassPropertyRestores = 0;
	/** The last step's body velocity, for the contact guard; the number of steps it held. */
	bool bHaveLastVelocity = false;
	FVector3d LastVelocityMps = FVector3d::ZeroVector;
	FVector3d LastAngularRadPerSecond = FVector3d::ZeroVector;
	int32 VelocityClamps = 0;
	int32 ClampRunSteps = 0;
	double ClampHeldMps = 0.0;
	/** What a real knock may add at once (m/s, rad/s): spent by a hit, refilled slowly. */
	double KnockBudgetMps = 0.0;
	double KnockBudgetRadPerSecond = 0.0;
	/** Water on the road, 0 dry .. 1 soaked (the environment's live rain), set from the game thread. */
	float RoadWetness = 0.f;
	/** The air: density (kg/m3) and wind at the car's height (m/s, world axes). */
	double AirDensity = 1.225;
	FOsdsAeroShare AeroShare;
	FVector3d WindMps = FVector3d::ZeroVector;
	/** The air's temperature (C), once the weather has told it, and a new car still to park at it. */
	double AirTemperatureC = 20.0;
	bool bAirTemperatureKnown = false;
	/** The sun on the road (OsdsSurfaces::SunShare): set from the sky by the car. */
	double SunShare = 0.0;
	bool bParkHeatPending = true;
	double ParkHeatWaitS = 0.0;

	FOsdsVehiclePhysicsState()
	{
		Telemetry.Wheels.SetNum(4);
	}
};

namespace
{
	FOsdsBodyState ReadBody(const Chaos::FRigidBodyHandle_Internal& Handle)
	{
		FOsdsBodyState Body;
		const FVector3d X = Handle.X();
		const FQuat4d R = Handle.R();
		Body.PositionM = OsdsUnits::ToSILength(X);
		Body.Rotation = R;
		Body.CenterOfMassM = OsdsUnits::ToSILength(X + R.RotateVector(FVector3d(Handle.CenterOfMass())));
		Body.LinearVelocityMps = OsdsUnits::ToSIVelocity(FVector3d(Handle.V()));
		Body.AngularVelocityRadPerSecond = FVector3d(Handle.W());
		return Body;
	}

	void WriteBody(Chaos::FRigidBodyHandle_Internal& Handle, const FOsdsBodyState& Body)
	{
		Handle.SetX(OsdsUnits::ToUnrealLength(Body.PositionM));
		Handle.SetR(Body.Rotation);
		Handle.SetV(OsdsUnits::ToUnrealVelocity(Body.LinearVelocityMps));
		Handle.SetW(Body.AngularVelocityRadPerSecond);
	}

	void FillTelemetry(FOsdsVehiclePhysicsState& S, const FOsdsBodyState& Body, const FOsdsBodyForces& Forces, double DeltaTimeS)
	{
		const FOsdsVehicleSimState& St = S.Sim.State;
		FOsdsVehicleTelemetry& T = S.Telemetry;
		T.ForwardSpeedMps = St.ForwardSpeedMps;
		T.SpeedMps = Body.LinearVelocityMps.Size();
		T.SpeedKph = T.SpeedMps * 3.6;
		T.SpeedMph = OsdsUnits::MpsToMph(T.SpeedMps);
		T.BodyVelocityLocalMps = Body.Rotation.UnrotateVector(Body.LinearVelocityMps);
		T.BodyAngularVelocityLocalRadPerSecond = Body.Rotation.UnrotateVector(Body.AngularVelocityRadPerSecond);
		T.EngineRpm = St.EngineRpm;
		T.ManifoldGaugePsi = St.ManifoldGaugePsi;
		T.MaxBoostPsi = S.Sim.GetCar().TurboBoostPsi;
		T.Gear = St.bManual ? St.SelectedGear : (St.bInReverse ? -1 : St.Gear + 1);
		T.GearText = S.Sim.GetGearText();
		T.bManual = St.bManual;
		T.bInReverse = St.bInReverse;
		T.bStalled = St.bStalled;
		T.bShifting = St.ShiftTimeS > 0.0;
		T.bServiceBrake = St.bServiceBrake;
		T.bRoofDown = St.bRoofDown;
		T.StrandedSeconds = St.StrandedSeconds;
		T.SteeringInput = St.SteeringInput;
		T.SteeringAngleDeg = OsdsUnits::ToDegrees(St.SteeringRad);
		T.ClutchPedal = St.ClutchPedal;
		T.Throttle = St.PedalThrottle * (1.0 - St.TcCut);
		T.BrakeAmount = St.BrakeAmount;
		T.TractionControlCut = St.TcCut;
		T.bStabilityControlActive = St.IsEscActive();
		T.bStabilityControlActing = St.bEscActing;
		T.EscYawRadPerS = St.EscYawRadPerS;
		T.EscReferenceYawRadPerS = St.EscReferenceYawRadPerS;
		T.EscOversteer = St.EscOversteer;
		T.EscUndersteer = St.EscUndersteer;
		T.WheelContactCount = St.WheelContactCount;
		T.SoundThrottle = St.SoundThrottle;
		T.SoundCombustion = St.SoundCombustion;
		T.SoundShaftLoad = St.SoundShaftLoad;
		T.ClutchTorqueNm = St.ClutchTorqueNm;
		T.RackAligningTorqueNm = St.RackAligningTorqueNm;
		T.TotalForceN = Forces.ForceN - FVector3d::UnitZ() * (S.MassKg * OsdsDynamics::GravityMps2);
		T.DragForceN = Forces.DragN;
		T.DownforceFrontN = Forces.DownforceN[0];
		T.DownforceRearN = Forces.DownforceN[1];
		T.DragShare = S.Sim.DragShare;
		T.SimTimeS = S.SimTimeS;
		T.PhysicsSteps = S.Steps;
		T.FixedStepSeconds = DeltaTimeS;
		T.MeanStepMicroseconds = S.Steps > 0 ? S.StepSecondsTotal / S.Steps * 1.0e6 : 0.0;
		T.StepSecondsTotal = S.StepSecondsTotal;
		T.ModelRuns = S.ModelRuns;
		T.bFarPhysics = S.HeldLeft > 0;
		T.FuelKg = St.FuelKg;
		T.LastGearMessage = S.LastGearMessage;
	T.MassPropertyRestores = S.MassPropertyRestores;
		T.bAbsActive = false;
		T.Wheels.SetNum(4);
		for (int32 Index = 0; Index < 4; ++Index)
		{
			const FOsdsWheelState& W = St.Wheels[Index];
			FOsdsWheelTelemetry& Out = T.Wheels[Index];
			Out.bContact = W.bContact;
			Out.LoadN = W.LoadN;
			Out.SlipRatio = W.SlipRatio;
			Out.PeakSlipRatio = W.PeakSlip;
			Out.SlipAngleDeg = OsdsUnits::ToDegrees(W.SlipAngleRad);
			Out.GripUse = W.GripUse;
			const double Limit = FMath::Max(W.LoadN * W.FrictionCoefficient, 1.0);
			const double LateralScale = FMath::Max(S.Sim.GetCar().LateralGripScale, UE_DOUBLE_SMALL_NUMBER);
			Out.CombinedGripUse = W.bContact
				? FMath::Sqrt(FMath::Square(W.LongitudinalForceN) + FMath::Square(W.LateralForceN / LateralScale)) / Limit
				: 0.0;
			Out.AngularSpeedRadPerSecond = W.AngularSpeedRadPerSecond;
			Out.SpinAngleDeg = OsdsUnits::ToDegrees(W.SpinAngleRad);
			Out.SuspensionLengthCm = OsdsUnits::ToUnrealLength(W.SuspensionLengthM);
			Out.SteerAngleDeg = OsdsUnits::ToDegrees(W.SteerAngleRad);
			Out.InclinationDeg = OsdsUnits::ToDegrees(W.InclinationRad);
			Out.LongitudinalForceN = W.LongitudinalForceN;
			Out.LateralForceN = W.LateralForceN;
			Out.AligningTorqueNm = W.AligningTorqueNm;
			Out.LimitForwardN = W.LimitForwardN;
			Out.LimitSideN = W.LimitSideN;
			Out.PeakSlipAngleDeg = OsdsUnits::ToDegrees(W.PeakSlipAngleRad);
			Out.SurfaceGrip = W.SurfaceGrip;
			Out.SurfaceKind = W.bContact ? W.SurfaceKind : 0;
			Out.SurfaceType = W.bContact ? W.SurfaceType : 0;
			Out.WaterDepthM = W.bContact ? W.WaterDepthM : 0.0;
			Out.bKerb = W.bContact && W.bKerb;
			Out.AbsRelease = W.AbsRelease;
			Out.TreadC = W.Heat.SurfaceC;
			Out.CarcassC = W.Heat.CoreC;
			Out.PressurePsi = W.TyrePressurePsi;
			Out.BrakeC = W.Heat.BrakeC;
			Out.HeatGrip = W.HeatGrip;
			Out.BrakeFade = W.BrakeFade;
			Out.ContactPointCm = OsdsUnits::ToUnrealLength(W.ContactPointM);
			Out.ContactNormal = W.ContactNormal;
			T.bAbsActive |= W.AbsRelease < 0.999;
		}
	}
}

/** May this car's model run over several steps now? Asked when the last run's steps are used up. */
static bool IsFarNow(const FOsdsVehiclePhysicsState& S, double SimTimeS)
{
	const int32 Switch = CVarFarPhysics.GetValueOnAnyThread();
	if (Switch == 0 || (Switch != 2 && S.FarMode == OsdsFarPhysics::EMode::Near))
	{
		return false;
	}
	if (S.FarMode == OsdsFarPhysics::EMode::Unseen)
	{
		return true;
	}
	const FOsdsVehicleSimState& St = S.Sim.State;
	if (SimTimeS < S.FullRateUntilS || S.bParkHeatPending || St.WheelContactCount < 4 || St.bRoofDown ||
		FMath::Abs(St.ForwardSpeedMps) < OsdsFarPhysics::MinSpeedMps)
	{
		return false;
	}
	// A kerb is short: at 120 a second a car at speed could step over its edge.
	for (const FOsdsWheelState& Wheel : St.Wheels)
	{
		if (Wheel.bKerb) return false;
	}
	return true;
}

/** Physics-thread step for one vehicle, at the solver's fixed asynchronous interval. */
static void StepVehicleOnPhysicsThread(FOsdsVehiclePhysicsState& S, double DeltaTimeS, double SimTimeS)
{
	FScopeLock Lock(&S.Mutex);
	if (!S.bActive || S.Proxy == nullptr || DeltaTimeS <= 0.0)
	{
		return;
	}
	Chaos::FRigidBodyHandle_Internal* Handle = S.Proxy->GetPhysicsThreadAPI();
	if (Handle == nullptr)
	{
		return;
	}
	if (Handle->ObjectState() == Chaos::EObjectStateType::Sleeping)
	{
		Handle->SetObjectState(Chaos::EObjectStateType::Dynamic);
	}
	if (Handle->ObjectState() != Chaos::EObjectStateType::Dynamic)
	{
		return;
	}

	const double StartSeconds = FPlatformTime::Seconds();

	// The car file owns the body's mass properties. Anything that makes the
	// game thread recompute them (welding an attached collider, rescaling the
	// body, a mass override or physical material change) would otherwise
	// silently swap in a uniform box's mass, centre and inertia.
	// Fuel burned: the sim's mass, centre and inertia move; the body follows (not a restore).
	bool bFuelMassUpdate = false;
	{
		const double SimMassKg = S.Sim.GetMassKg();
		if (FMath::Abs(SimMassKg - S.MassKg) > 0.05)
		{
			S.MassKg = SimMassKg;
			S.CenterOfMassCm = OsdsUnits::ToUnrealLength(S.Sim.GetCenterOfMassLocalM());
			S.InertiaKgCm2 = S.Sim.GetPrincipalInertiaKgM2() * (OsdsUnits::CentimetresPerMetre * OsdsUnits::CentimetresPerMetre);
			bFuelMassUpdate = true;
		}
	}
	{
		const Chaos::TVec3<Chaos::FRealSingle> CurrentI = Handle->I();
		const FVector3d Inertia(CurrentI.X, CurrentI.Y, CurrentI.Z);
		if (!FMath::IsNearlyEqual(static_cast<double>(Handle->M()), S.MassKg, S.MassKg * 1.0e-6) ||
			!FVector3d(Handle->CenterOfMass()).Equals(S.CenterOfMassCm, 1.0e-3) ||
			!Inertia.Equals(S.InertiaKgCm2, S.InertiaKgCm2.GetMax() * 1.0e-5) ||
			!FQuat4d(Handle->RotationOfMass()).Equals(FQuat4d::Identity, 1.0e-6))
		{
			if (!bFuelMassUpdate && S.MassPropertyRestores++ == 0)
			{
				UE_LOG(LogOsdsVehicle, Warning,
					TEXT("%s: the vehicle body's mass properties were changed outside the vehicle (mass %.1f kg, expected %.1f); restoring the car's."),
					*S.Sim.GetCar().Id, static_cast<double>(Handle->M()), S.MassKg);
			}
			Handle->SetM(S.MassKg);
			Handle->SetInvM(1.0 / S.MassKg);
			Handle->SetI(Chaos::TVec3<Chaos::FRealSingle>(S.InertiaKgCm2.X, S.InertiaKgCm2.Y, S.InertiaKgCm2.Z));
			Handle->SetInvI(Chaos::TVec3<Chaos::FRealSingle>(1.0 / S.InertiaKgCm2.X, 1.0 / S.InertiaKgCm2.Y, 1.0 / S.InertiaKgCm2.Z));
			Handle->SetCenterOfMass(S.CenterOfMassCm);
			Handle->SetRotationOfMass(FQuat4d::Identity);
		}
	}

	if (S.bPendingReset)
	{
		Handle->SetX(S.PendingResetTransform.GetLocation());
		Handle->SetR(S.PendingResetTransform.GetRotation());
		Handle->SetV(S.PendingResetTransform.GetRotation().GetForwardVector() * (S.PendingResetSpeedMps * 100.0));
		Handle->SetW(FVector3d::ZeroVector);
		S.Sim.ResetState();
		S.Sim.SetRolling(S.PendingResetSpeedMps);
		S.PendingResetSpeedMps = 0.0;
		S.bPendingReset = false;
		S.bMarkReset = true;
		S.bHaveLastVelocity = false;
		S.HeldLeft = 0;
		S.bHaveExpected = false;
	}

	FOsdsBodyState Body = ReadBody(*Handle);
	// A contact the solver resolves badly (the body box pressed into another car's, or a traffic
	// car driving into a parked one) can hand the car speed no collision gives: 21 mph to 249 mph.
	// Speed may fall as fast as it likes (a crash), but it may rise no faster than a car can make
	// it: 3 g in all (the tyres' grip, a steep slope, a margin), with no free allowance per step
	// (a fixed 0.5 m/s a step let a sustained push add 180 m/s^2). Spin may rise at 40 rad/s^2, to
	// at most 12 rad/s. Each clamped run of steps is logged with what it held back.
	// A real knock does add speed at once: a car tapped from behind takes about half the closing
	// speed. So a hit may spend a budget (osds.Vehicle.Knock*: 4 m/s and 1.5 rad/s shipped, refilled at 1 m/s
	// and 0.5 rad/s a second; 8 m/s and 3 rad/s refilled within a second under test):
	// without it the tapped car could not pull away and the two stayed pressed together (the
	// Owner's "cars stuck to each other", 2026-12-20). The guard is an emergency cap against the
	// solver's blow-ups (tens of m/s in a step), not a damper: the Codex review (2026-12-21) found
	// the old 4 m/s budget, refilled at 1 m/s a second, ate the momentum of a second tap close
	// behind the first. A runaway contact still gains at most the budget and then 0.1 g more than
	// the cap.
	if (S.bHaveLastVelocity)
	{
		const double Dt = FMath::Max(DeltaTimeS, 1e-4);
		const bool bKnocks = CVarKnockBudget.GetValueOnAnyThread() != 0;
		const double KnockMps = FMath::Max(0.0, static_cast<double>(CVarKnockMps.GetValueOnAnyThread()));
		const double KnockRad = FMath::Max(0.0, static_cast<double>(CVarKnockRadPerS.GetValueOnAnyThread()));
		S.KnockBudgetMps = bKnocks ? FMath::Min(S.KnockBudgetMps + CVarKnockRefillMps.GetValueOnAnyThread() * Dt, KnockMps) : 0.0;
		S.KnockBudgetRadPerSecond = bKnocks ? FMath::Min(S.KnockBudgetRadPerSecond + CVarKnockRefillRadPerS.GetValueOnAnyThread() * Dt, KnockRad) : 0.0;
		const double Speed = Body.LinearVelocityMps.Size();
		const double Spin = Body.AngularVelocityRadPerSecond.Size();
		double MaxSpeed = S.LastVelocityMps.Size() + 3.0 * 9.80665 * Dt;
		if (Speed > MaxSpeed)
		{
			const double Knock = FMath::Min(Speed - MaxSpeed, S.KnockBudgetMps);
			S.KnockBudgetMps -= Knock;
			MaxSpeed += Knock;
		}
		double MaxSpin = S.LastAngularRadPerSecond.Size() + 40.0 * Dt;
		if (Spin > MaxSpin)
		{
			const double Knock = FMath::Min(Spin - MaxSpin, S.KnockBudgetRadPerSecond);
			S.KnockBudgetRadPerSecond -= Knock;
			MaxSpin += Knock;
		}
		MaxSpin = FMath::Min(MaxSpin, 12.0);
		bool bClamped = false;
		if (Speed > MaxSpeed)
		{
			S.ClampHeldMps += Speed - MaxSpeed;
			Body.LinearVelocityMps *= MaxSpeed / Speed;
			bClamped = true;
		}
		if (Spin > MaxSpin)
		{
			Body.AngularVelocityRadPerSecond *= MaxSpin / Spin;
			bClamped = true;
		}
		// Roll and pitch take no knock: a hit may turn a car about its vertical axis at once, but
		// tipping it stays at 40 rad/s^2 (a real side hit rolls a car slowly, on its springs; a
		// wall caught by a box edge gave up to 10 rad/s in one step, 2026-12-20).
		{
			const FVector3d Local = Body.Rotation.UnrotateVector(Body.AngularVelocityRadPerSecond);
			const FVector3d LastLocal = Body.Rotation.UnrotateVector(S.LastAngularRadPerSecond);
			const double Tilt = FVector2d(Local.X, Local.Y).Size();
			const double MaxTilt = FMath::Min(FVector2d(LastLocal.X, LastLocal.Y).Size() + 40.0 * Dt, 12.0);
			if (Tilt > MaxTilt)
			{
				const double Keep = MaxTilt / Tilt;
				Body.AngularVelocityRadPerSecond = Body.Rotation.RotateVector(FVector3d(Local.X * Keep, Local.Y * Keep, Local.Z));
				bClamped = true;
			}
		}
		if (bClamped)
		{
			WriteBody(*Handle, Body);
			++S.VelocityClamps;
			if (S.ClampRunSteps++ == 0)
			{
				UE_LOG(LogOsdsVehicle, Warning, TEXT("%s: contact guard on at %.1f s: the solver gave %.1f m/s, %.1f rad/s; held to %.1f m/s, %.1f rad/s"),
					*S.Sim.GetCar().Id, SimTimeS, Speed, Spin, Body.LinearVelocityMps.Size(), Body.AngularVelocityRadPerSecond.Size());
			}
		}
		else if (S.ClampRunSteps > 0)
		{
			UE_LOG(LogOsdsVehicle, Warning, TEXT("%s: contact guard off at %.1f s after %d steps; %.1f m/s of speed held back in all"),
				*S.Sim.GetCar().Id, SimTimeS, S.ClampRunSteps, S.ClampHeldMps);
			S.ClampRunSteps = 0;
			S.ClampHeldMps = 0.0;
		}
	}
	S.bHaveLastVelocity = true;
	S.LastVelocityMps = Body.LinearVelocityMps;
	S.LastAngularRadPerSecond = Body.AngularVelocityRadPerSecond;

	// A touch the game did not see coming (a thin post, a curb end): the car's speed is not what its own forces gave.
	if (S.bHaveExpected && OsdsFarPhysics::WasTouched(S.ExpectedVelocityMps, Body.LinearVelocityMps, DeltaTimeS))
	{
		S.FullRateUntilS = SimTimeS + OsdsFarPhysics::SettleS;
	}
	S.bHaveExpected = false;

	// What every step ends with, whether the car's model ran on it or an earlier run's force is held.
	auto EndStep = [&S, Handle, DeltaTimeS, SimTimeS](const FOsdsBodyState& Now, const FOsdsBodyForces& Push)
	{
		Handle->AddForce(OsdsUnits::ToUnrealForce(Push.ForceN));
		Handle->AddTorque(OsdsUnits::ToUnrealTorque(Push.TorqueNm));
		S.bHaveExpected = true;
		S.ExpectedVelocityMps = Now.LinearVelocityMps + (Push.ForceN / S.MassKg - FVector3d::UnitZ() * OsdsDynamics::GravityMps2) * DeltaTimeS;
		++S.Steps;
		{
			int32 Down = 0;
			for (int32 i = 0; i < 4; ++i) Down += S.Sim.State.Wheels[i].bContact ? 1 : 0;
			S.Driven.Step(Down, FVector2d(Now.LinearVelocityMps.X, Now.LinearVelocityMps.Y).Size(), DeltaTimeS);
		}
		S.SimTimeS = SimTimeS + DeltaTimeS;
		if (S.bTracePoses)
		{
			// Nobody took them for a long time (a stall of 5.7 s at 360 steps a second): the oldest half goes,
			// and the lap clock sees the hole (the lap timer's rule 8).
			if (S.PoseTrace.Num() >= UOsdsVehicleMovementComponent::PoseTraceCapacity) S.PoseTrace.RemoveAt(0, UOsdsVehicleMovementComponent::PoseTraceCapacity / 2, EAllowShrinking::No);
			// Where the body was when this step began (what Now was read as), on this step's count.
			FOsdsStepPose& Pose = S.PoseTrace.AddDefaulted_GetRef();
			Pose.Step = S.Steps;
			Pose.StepS = DeltaTimeS;
			Pose.PositionM = Now.PositionM;
			Pose.ForwardSpeedMps = S.Sim.State.ForwardSpeedMps;
			Pose.bReset = S.bMarkReset;
		}
		S.bMarkReset = false;
	};
	if (S.HeldLeft > 0)
	{
		// The last run of the model stands for this step too: its tyres, heat and fuel already cover it.
		--S.HeldLeft;
		EndStep(Body, S.HeldForces);
		S.StepSecondsTotal += FPlatformTime::Seconds() - StartSeconds;
		FOsdsVehicleTelemetry& T = S.Telemetry;
		T.SpeedMps = Body.LinearVelocityMps.Size();
		T.SpeedKph = T.SpeedMps * 3.6;
		T.SpeedMph = OsdsUnits::MpsToMph(T.SpeedMps);
		T.BodyVelocityLocalMps = Body.Rotation.UnrotateVector(Body.LinearVelocityMps);
		T.BodyAngularVelocityLocalRadPerSecond = Body.Rotation.UnrotateVector(Body.AngularVelocityRadPerSecond);
		T.SimTimeS = S.SimTimeS;
		T.PhysicsSteps = S.Steps;
		T.StepSecondsTotal = S.StepSecondsTotal;
		T.MeanStepMicroseconds = S.StepSecondsTotal / S.Steps * 1.0e6;
		return;
	}
	const int32 Hold = IsFarNow(S, SimTimeS) ? OsdsFarPhysics::HoldSteps : 1;
	const double ModelTimeS = DeltaTimeS * Hold;
	if (S.PendingManual >= 0)
	{
		S.Sim.SetManual(S.PendingManual == 1, Body.LinearVelocityMps.Size());
		S.PendingManual = -1;
	}
	if (S.bPendingToggleManual)
	{
		S.Sim.SetManual(!S.Sim.State.bManual, Body.LinearVelocityMps.Size());
		S.bPendingToggleManual = false;
	}
	S.Sim.bAutoClutch = CVarGearboxAutoClutch.GetValueOnAnyThread() != 0;
	S.Sim.bStabilityControlSwitch = CVarStabilityControl.GetValueOnAnyThread() != 0;
	S.Sim.bTyreHeat = CVarTyreHeat.GetValueOnAnyThread() != 0;
	while (S.PendingShift != 0)
	{
		const int32 Direction = S.PendingShift > 0 ? 1 : -1;
		S.Sim.QueueManualGearChange(Direction);
		S.PendingShift -= Direction;
	}
	if (S.PendingGear != MIN_int32)
	{
		S.Sim.QueueManualGear(S.PendingGear);
		S.PendingGear = MIN_int32;
	}
	if (S.bPendingEngineStart)
	{
		S.Sim.StartEngine();
		S.bPendingEngineStart = false;
	}

	FOsdsVehicleControls Controls = S.Controls;
	if (S.Driver)
	{
		FOsdsVehicleDriverContext Context{ S.Sim, Body, Controls, ModelTimeS, SimTimeS, S.Steps };
		S.Driver(Context);
		if (Context.bBodyStateChanged)
		{
			WriteBody(*Handle, Body);
			// A bench or test that sets the speed is not a contact.
			S.LastVelocityMps = Body.LinearVelocityMps;
			S.LastAngularRadPerSecond = Body.AngularVelocityRadPerSecond;
			Body.CenterOfMassM = Body.PositionM + Body.Rotation.RotateVector(OsdsUnits::ToSILength(FVector3d(Handle->CenterOfMass())));
		}
	}

	UWorld* World = S.World.Get();
	const ECollisionChannel Channel = S.Channel;
	const FCollisionQueryParams& QueryParams = S.QueryParams;
	const float Wetness = FMath::Clamp(S.RoadWetness, 0.f, 1.f);
	S.Sim.AirDensityKgPerM3 = S.AirDensity;
	S.Sim.DragShare = S.AeroShare.Drag;
	S.Sim.DownforceShare[0] = S.AeroShare.Front;
	S.Sim.DownforceShare[1] = S.AeroShare.Rear;
	S.Sim.SideDraftM2 = S.AeroShare.SideM2;
	S.Sim.WindMps = S.WindMps;
	S.Sim.AirTemperatureC = S.AirTemperatureC;
	S.Sim.RoadWetness = Wetness;
	S.Sim.SunShare = S.SunShare;
	// A race track's session: its rubber and marbles under each tyre, and how old its surface is.
	const TSharedPtr<const FOsdsTrackSession, ESPMode::ThreadSafe> Track = OsdsTrackGrip::Current();
	S.Sim.TrackAgeYears = Track.IsValid() ? Track->AgeYears : -1.0;
	// A new car stands at the air's temperature, tyres and brakes cold. Wait a moment for the
	// weather's temperature; without weather (a bench world), 20 C.
	if (S.bParkHeatPending)
	{
		S.ParkHeatWaitS += ModelTimeS;
		if (S.bAirTemperatureKnown || S.ParkHeatWaitS > 2.0)
		{
			S.Sim.SetWheelHeat(OsdsTyreHeat::Parked(S.Sim.GetCar(), S.AirTemperatureC));
			S.bParkHeatPending = false;
		}
	}
	const float WetShare = FOsdsWeather::WetGripShare(Wetness);
	const bool bPuddles = Wetness > 0.4f && OsdsPuddles::IsOn();
	auto Ground = [World, Channel, &QueryParams, WetShare, Wetness, bPuddles, &Track](const FVector3d& StartM, const FVector3d& EndM, FOsdsGroundHit& OutHit)
	{
		if (World == nullptr)
		{
			return false;
		}
		FHitResult Hit;
		if (!World->LineTraceSingleByChannel(Hit, OsdsUnits::ToUnrealLength(StartM), OsdsUnits::ToUnrealLength(EndM),
			Channel, QueryParams) || Hit.bStartPenetrating)
		{
			return false;
		}
		// A tyre stands on the road, never on another car: a wheel over a car it touches would hold
		// the two together with the tyre's grip. Look past cars (two at most, a pile-up).
		for (int32 Past = 0; Past < 2 && CVarTyreSkipsWalls.GetValueOnAnyThread() != 0; ++Past)
		{
			const UPrimitiveComponent* Other = Hit.GetComponent();
			if (!Other || Other->GetCollisionObjectType() != ECC_Vehicle)
			{
				break;
			}
			FCollisionQueryParams PastCars = QueryParams;
			PastCars.AddIgnoredComponent(Other);
			if (!World->LineTraceSingleByChannel(Hit, OsdsUnits::ToUnrealLength(StartM), OsdsUnits::ToUnrealLength(EndM),
				Channel, PastCars) || Hit.bStartPenetrating)
			{
				return false;
			}
		}
		if (const UPrimitiveComponent* Other = Hit.GetComponent(); Other && Other->GetCollisionObjectType() == ECC_Vehicle && CVarTyreSkipsWalls.GetValueOnAnyThread() != 0)
		{
			return false;
		}
		// Nor on a wall: on a banking the wheel's ray leans out toward the outside wall (26 degrees at
		// Bristol), and a car scraping the wall found the barrier's face with its outer tyres, stood
		// on it and rolled over (the Owner, 2026-12-20). A face steeper than about 78 degrees is not
		// ground; the tyre has none under it there.
		if (Hit.ImpactNormal.Z < 0.2 && CVarTyreSkipsWalls.GetValueOnAnyThread() != 0)
		{
			return false;
		}
		OutHit.PointM = OsdsUnits::ToSILength(FVector3d(Hit.ImpactPoint));
		OutHit.NormalM = FVector3d(Hit.ImpactNormal).GetSafeNormal();
		// The surface under the tyre (OsdsSurfaces: the kind of asphalt, concrete or ground, and a paint line or a
		// sealed crack under this part of the tread), and the rain on it. The sim works out the grip from the type.
		const AOsdsWorldTile* Tile = Cast<AOsdsWorldTile>(Hit.GetActor());
		uint8 Type = 0, Strip = 0;
		float StripShare = 0.f;
		if (Tile)
		{
			Tile->SurfaceTypeAt(Hit.FaceIndex, Hit.ImpactPoint, OutHit.FootprintM, Type, Strip, StripShare);
			// A pothole the Brush painted (osds.Brush.Bumps): a smooth bowl no deeper than the tyre can sink, at most 38 mm.
			if (OsdsSurfaces::FamilyOf(static_cast<EOsdsSurfaceType>(Type)) == EOsdsSurfaceKind::Asphalt && OsdsBrush::BumpsOn())
			{
				OutHit.PointM.Z -= Tile->BrushDipM(Hit.ImpactPoint);
			}
		}
		else
		{
			Type = static_cast<uint8>(EOsdsSurfaceType::DenseAsphalt); // a bench floor or a placed mesh: plain road
		}
		OutHit.SurfaceType = Type;
		OutHit.StripType = Strip;
		OutHit.StripShare = StripShare;
		OutHit.SurfaceKind = static_cast<uint8>(OsdsSurfaces::FamilyOf(static_cast<EOsdsSurfaceType>(Type)));
		// The bed of a lake or a river: wet ground under water (never a road or a bridge beside it).
		if (Tile && OutHit.SurfaceKind == static_cast<uint8>(EOsdsSurfaceKind::Grass))
		{
			OutHit.WaterDepthM = Tile->WaterDepthM(Hit.ImpactPoint);
		}
		if (Tile && bPuddles && (OutHit.SurfaceKind == static_cast<uint8>(EOsdsSurfaceKind::Asphalt) || OutHit.SurfaceKind == static_cast<uint8>(EOsdsSurfaceKind::Concrete)))
		{
			OutHit.PuddleM = Tile->PuddleDepthM(Hit.FaceIndex, Hit.ImpactPoint, Hit.ImpactNormal, Wetness);
		}
		OutHit.WetShare = OutHit.WaterDepthM > 0.0 || OutHit.PuddleM > 0.0005 ? 1.0 : WetShare;
		OutHit.SurfaceGrip = 1.0;
		// A race track: the rubbered line, the marbles beside it.
		if (Track.IsValid() && (Type == static_cast<uint8>(EOsdsSurfaceType::TrackAsphalt) || Type == static_cast<uint8>(EOsdsSurfaceType::TrackConcrete)))
		{
			OsdsTrackGrip::At(*Track, Hit.ImpactPoint, OutHit.Rubber, OutHit.Marbles);
		}
		return true;
	};

	const int32 Substeps = FMath::Max(1, FMath::CeilToInt32(ModelTimeS / FMath::Max(S.MaxWheelSubstepSeconds, 1.0e-5) - 1.0e-6));
	FOsdsBodyForces Forces;
	S.Sim.bCentreRayOnly = Hold > 1 && CVarFarRays.GetValueOnAnyThread() == 1 && S.ModelRuns % OsdsFarPhysics::WholeTreadEvery != 0;
	S.Sim.Step(ModelTimeS, Substeps, Controls, Body, Ground, Forces);
	++S.ModelRuns;
	S.HeldLeft = Hold - 1;
	S.HeldForces = Forces;
	const FString GearMessage = S.Sim.ConsumeGearChangeMessage();
	if (!GearMessage.IsEmpty())
	{
		S.LastGearMessage = GearMessage;
	}
	EndStep(Body, Forces);
	S.StepSecondsTotal += FPlatformTime::Seconds() - StartSeconds;
	FillTelemetry(S, Body, Forces, DeltaTimeS);
}

/** Registered with the world's Chaos solver; runs before every fixed physics step. */
class FOsdsVehicleSimCallback : public Chaos::TSimCallbackObject<>
{
public:
	explicit FOsdsVehicleSimCallback(TSharedPtr<FOsdsVehiclePhysicsState, ESPMode::ThreadSafe> InState)
		: State(MoveTemp(InState))
	{
	}

	virtual FName GetFNameForStatId() const override
	{
		const static FLazyName StaticName("FOsdsVehicleSimCallback");
		return StaticName;
	}

	virtual void OnPreSimulate_Internal() override
	{
		if (State.IsValid())
		{
			StepVehicleOnPhysicsThread(*State, GetDeltaTime_Internal(), GetSimTime_Internal());
		}
	}

private:
	TSharedPtr<FOsdsVehiclePhysicsState, ESPMode::ThreadSafe> State;
};

UOsdsVehicleMovementComponent::UOsdsVehicleMovementComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	PhysicsState = MakeShared<FOsdsVehiclePhysicsState, ESPMode::ThreadSafe>();
}

void UOsdsVehicleMovementComponent::SetCarDefinition(const FOsdsCarDefinition& InCar)
{
	// At an oval the car runs its oval setup (left-turn camber, cross-weight, stagger) if its file has one.
	const FOsdsTrack* Chosen = OsdsTracks::Chosen().IsEmpty() ? nullptr : OsdsTracks::Find(OsdsTracks::Chosen());
	const bool bOval = Chosen && Chosen->Kind == EOsdsTrackKind::Oval && InCar.HasOvalSetup();
	const FOsdsCarDefinition Car = bOval ? InCar.WithOvalSetup() : InCar;
	if (bOval)
	{
		UE_LOG(LogOsdsVehicle, Display, TEXT("%s: oval setup on for %s"), *Car.Id, *Chosen->Id);
	}
	{
		FScopeLock Lock(&PhysicsState->Mutex);
		// The same car with a new setup keeps its tyres' and brakes' heat; a new car starts parked
		// (Initialize starts the wheels warm, as the measured car was).
		const bool bSameCar = PhysicsState->Sim.GetCar().Id == Car.Id && !PhysicsState->bParkHeatPending;
		FOsdsWheelHeat Kept[4];
		for (int32 i = 0; i < 4; ++i) Kept[i] = PhysicsState->Sim.State.Wheels[i].Heat;
		PhysicsState->Sim.Initialize(Car);
		PhysicsState->HeldLeft = 0;
		if (bSameCar)
		{
			for (int32 i = 0; i < 4; ++i) PhysicsState->Sim.State.Wheels[i].Heat = Kept[i];
		}
		else
		{
			PhysicsState->bParkHeatPending = true;
			PhysicsState->ParkHeatWaitS = 0.0;
		}
		PhysicsState->Sim.bSteeringAssist = bSteeringAssist;
		if (bStartManual)
		{
			PhysicsState->Sim.SetManual(true, 0.0);
		}
		PhysicsState->Sim.ResetState();
	}
	if (HasBegunPlay())
	{
		ConfigureBody();
	}
}

const FOsdsCarDefinition& UOsdsVehicleMovementComponent::GetCarDefinition() const
{
	return PhysicsState->Sim.GetCar();
}

bool UOsdsVehicleMovementComponent::LoadCarById(const FString& CarId)
{
	FOsdsCarDefinition Car;
	FString Error;
	if (!FOsdsCarDefinitionLoader::LoadById(CarId, Car, Error))
	{
		UE_LOG(LogOsdsVehicle, Error, TEXT("Could not load car %s: %s"), *CarId, *Error);
		return false;
	}
	SetCarDefinition(Car);
	return true;
}

UPrimitiveComponent* UOsdsVehicleMovementComponent::GetBodyComponent() const
{
	const AActor* Owner = GetOwner();
	return Owner ? Cast<UPrimitiveComponent>(Owner->GetRootComponent()) : nullptr;
}

void UOsdsVehicleMovementComponent::ConfigureBody()
{
	UPrimitiveComponent* Body = GetBodyComponent();
	if (Body == nullptr)
	{
		UE_LOG(LogOsdsVehicle, Error, TEXT("%s: the vehicle's root component must be a simulating primitive."), *GetPathName());
		return;
	}
	FBodyInstance* BodyInstance = Body->GetBodyInstance();
	if (BodyInstance == nullptr || !BodyInstance->IsValidBodyInstance())
	{
		UE_LOG(LogOsdsVehicle, Error, TEXT("%s: the vehicle body has no physics state."), *GetPathName());
		return;
	}

	FOsdsVehiclePhysicsState& S = *PhysicsState;
	FScopeLock Lock(&S.Mutex);
	const FOsdsCarDefinition& Car = S.Sim.GetCar();

	// Chaos's defaults are tuned for stability, not fidelity: no inertia
	// conditioning (it inflates inertia), Godot's damping, never sleep.
	BodyInstance->SetInertiaConditioningEnabled(false);
	Body->SetLinearDamping(0.0f);
	Body->SetAngularDamping(static_cast<float>(Car.AngularDampingPerSecond));
	Body->SetEnableGravity(true);
	BodyInstance->SetMassOverride(static_cast<float>(S.Sim.GetMassKg()), true);

	Chaos::FSingleParticlePhysicsProxy* Proxy = BodyInstance->GetPhysicsActorHandle();
	if (Proxy == nullptr)
	{
		UE_LOG(LogOsdsVehicle, Error, TEXT("%s: the vehicle body has no Chaos particle."), *GetPathName());
		return;
	}
	Chaos::FRigidBodyHandle_External& External = Proxy->GetGameThreadAPI();
	const FVector3d InertiaKgCm2 = S.Sim.GetPrincipalInertiaKgM2() * (OsdsUnits::CentimetresPerMetre * OsdsUnits::CentimetresPerMetre);
	S.MassKg = S.Sim.GetMassKg();
	S.CenterOfMassCm = OsdsUnits::ToUnrealLength(S.Sim.GetCenterOfMassLocalM());
	S.InertiaKgCm2 = InertiaKgCm2;
	External.SetM(S.MassKg);
	External.SetInvM(1.0 / S.MassKg);
	External.SetI(Chaos::TVec3<Chaos::FRealSingle>(InertiaKgCm2.X, InertiaKgCm2.Y, InertiaKgCm2.Z));
	External.SetInvI(Chaos::TVec3<Chaos::FRealSingle>(1.0 / InertiaKgCm2.X, 1.0 / InertiaKgCm2.Y, 1.0 / InertiaKgCm2.Z));
	External.SetCenterOfMass(S.CenterOfMassCm);
	External.SetRotationOfMass(FQuat::Identity);
	External.SetInertiaConditioningEnabled(false);
	External.SetSleepType(Chaos::ESleepType::NeverSleep);

	S.Proxy = Proxy;
	S.bHaveExpected = false;
	S.World = GetWorld();
	S.Channel = GroundTraceChannel;
	S.QueryParams = FCollisionQueryParams(SCENE_QUERY_STAT(OsdsSuspension), false, GetOwner());
	S.QueryParams.bReturnFaceIndex = true;
	S.MaxWheelSubstepSeconds = MaxWheelSubstepSeconds;
	S.Sim.bSteeringAssist = bSteeringAssist;
	S.bActive = true;
}

void UOsdsVehicleMovementComponent::BeginPlay()
{
	Super::BeginPlay();
	ConfigureBody();
	if (UPrimitiveComponent* Body = GetBodyComponent())
	{
		Body->OnComponentPhysicsStateChanged.AddUniqueDynamic(this, &UOsdsVehicleMovementComponent::HandleBodyPhysicsStateChanged);
		BoundBody = Body;
	}

	UWorld* World = GetWorld();
	FPhysScene* Scene = World ? World->GetPhysicsScene() : nullptr;
	Chaos::FPhysicsSolver* Solver = Scene ? Scene->GetSolver() : nullptr;
	if (Solver == nullptr)
	{
		UE_LOG(LogOsdsVehicle, Error, TEXT("%s: no Chaos solver; the vehicle will not drive."), *GetPathName());
		return;
	}
	SimCallback = Solver->CreateAndRegisterSimCallbackObject_External<FOsdsVehicleSimCallback>(PhysicsState);
	if (!Solver->IsUsingAsyncResults())
	{
		UE_LOG(LogOsdsVehicle, Warning,
			TEXT("%s: physics is not ticking asynchronously at a fixed step; enable bTickPhysicsAsync for a deterministic vehicle."),
			*GetPathName());
	}
}

void UOsdsVehicleMovementComponent::HandleBodyPhysicsStateChanged(UPrimitiveComponent* ChangedComponent,
	EComponentPhysicsStateChange StateChange)
{
	if (StateChange == EComponentPhysicsStateChange::Destroyed)
	{
		// The old particle is queued for deletion on the physics thread: stop
		// stepping it before the next push reaches that thread.
		FScopeLock Lock(&PhysicsState->Mutex);
		PhysicsState->bActive = false;
		PhysicsState->Proxy = nullptr;
	}
	else if (HasBegunPlay() && ChangedComponent == GetBodyComponent())
	{
		ConfigureBody();
	}
}

void UOsdsVehicleMovementComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (UPrimitiveComponent* Body = BoundBody.Get())
	{
		Body->OnComponentPhysicsStateChanged.RemoveDynamic(this, &UOsdsVehicleMovementComponent::HandleBodyPhysicsStateChanged);
	}
	BoundBody.Reset();
	{
		FScopeLock Lock(&PhysicsState->Mutex);
		PhysicsState->bActive = false;
		PhysicsState->Proxy = nullptr;
		PhysicsState->Driver = nullptr;
	}
	if (SimCallback != nullptr)
	{
		UWorld* World = GetWorld();
		FPhysScene* Scene = World ? World->GetPhysicsScene() : nullptr;
		if (Chaos::FPhysicsSolver* Solver = Scene ? Scene->GetSolver() : nullptr)
		{
			Solver->UnregisterAndFreeSimCallbackObject_External(SimCallback);
		}
		SimCallback = nullptr;
	}
	Super::EndPlay(EndPlayReason);
}

void UOsdsVehicleMovementComponent::SetThrottle(float Value)
{
	FScopeLock Lock(&PhysicsState->Mutex);
	PhysicsState->Controls.Throttle = FMath::Clamp(Value, 0.0f, 1.0f);
}

void UOsdsVehicleMovementComponent::SetBrake(float Value)
{
	FScopeLock Lock(&PhysicsState->Mutex);
	PhysicsState->Controls.Brake = FMath::Clamp(Value, 0.0f, 1.0f);
}

void UOsdsVehicleMovementComponent::SetSteer(float Value, bool bFromThumbstick)
{
	FScopeLock Lock(&PhysicsState->Mutex);
	PhysicsState->Controls.Steer = FMath::Clamp(Value, -1.0f, 1.0f);
	PhysicsState->Controls.bThumbstickSteer = bFromThumbstick;
}

void UOsdsVehicleMovementComponent::SetDriverControls(const FOsdsVehicleControls& Controls)
{
	FScopeLock Lock(&PhysicsState->Mutex);
	PhysicsState->Controls = Controls;
}

void UOsdsVehicleMovementComponent::SetHandbrake(bool bEngaged)
{
	FScopeLock Lock(&PhysicsState->Mutex);
	PhysicsState->Controls.bHandbrake = bEngaged;
}

void UOsdsVehicleMovementComponent::SetFullBrake(bool bEngaged)
{
	FScopeLock Lock(&PhysicsState->Mutex);
	PhysicsState->Controls.bFullBrake = bEngaged;
}

void UOsdsVehicleMovementComponent::SetClutch(float Value)
{
	FScopeLock Lock(&PhysicsState->Mutex);
	PhysicsState->Controls.Clutch = FMath::Clamp(Value, 0.0f, 1.0f);
}

void UOsdsVehicleMovementComponent::ShiftUp()
{
	FScopeLock Lock(&PhysicsState->Mutex);
	PhysicsState->LastGearMessage.Reset();
	++PhysicsState->PendingShift;
}

void UOsdsVehicleMovementComponent::ShiftDown()
{
	FScopeLock Lock(&PhysicsState->Mutex);
	PhysicsState->LastGearMessage.Reset();
	--PhysicsState->PendingShift;
}

void UOsdsVehicleMovementComponent::SelectGear(int32 Gear)
{
	FScopeLock Lock(&PhysicsState->Mutex);
	PhysicsState->LastGearMessage.Reset();
	PhysicsState->PendingGear = Gear;
}

void UOsdsVehicleMovementComponent::ToggleManual()
{
	FScopeLock Lock(&PhysicsState->Mutex);
	PhysicsState->bPendingToggleManual = !PhysicsState->bPendingToggleManual;
}

void UOsdsVehicleMovementComponent::SetManualTransmission(bool bManual)
{
	FScopeLock Lock(&PhysicsState->Mutex);
	PhysicsState->PendingManual = bManual ? 1 : 0;
	PhysicsState->bPendingToggleManual = false;
}

void UOsdsVehicleMovementComponent::RequestEngineStart()
{
	FScopeLock Lock(&PhysicsState->Mutex);
	PhysicsState->bPendingEngineStart = true;
}

void UOsdsVehicleMovementComponent::StartWarm()
{
	FScopeLock Lock(&PhysicsState->Mutex);
	PhysicsState->Sim.SetWheelHeat(OsdsTyreHeat::Warm(PhysicsState->Sim.GetCar()));
	PhysicsState->bParkHeatPending = false;
}

double UOsdsVehicleMovementComponent::AddFuel(double Kg)
{
	FScopeLock Lock(&PhysicsState->Mutex);
	return PhysicsState->Sim.AddFuel(Kg);
}

void UOsdsVehicleMovementComponent::SetAeroShare(const FOsdsAeroShare& Share)
{
	FScopeLock Lock(&PhysicsState->Mutex);
	PhysicsState->AeroShare.Drag = FMath::Clamp(Share.Drag, 0.5, 1.2);
	PhysicsState->AeroShare.Front = FMath::Clamp(Share.Front, 0.4, 1.2);
	PhysicsState->AeroShare.Rear = FMath::Clamp(Share.Rear, 0.4, 1.2);
	PhysicsState->AeroShare.SideM2 = FMath::Clamp(Share.SideM2, -0.5, 0.5);
}

void UOsdsVehicleMovementComponent::SetAir(double DensityKgPerM3, const FVector& WindMps, double TemperatureC)
{
	FScopeLock Lock(&PhysicsState->Mutex);
	PhysicsState->AirDensity = FMath::Clamp(DensityKgPerM3, 0.5, 1.6);
	PhysicsState->WindMps = FVector3d(WindMps);
	if (TemperatureC > -100.0)
	{
		PhysicsState->AirTemperatureC = FMath::Clamp(TemperatureC, -50.0, 60.0);
		PhysicsState->bAirTemperatureKnown = true;
	}
}

void UOsdsVehicleMovementComponent::SetRoadWetness(float Wetness)
{
	FScopeLock Lock(&PhysicsState->Mutex);
	PhysicsState->RoadWetness = FMath::Clamp(Wetness, 0.f, 1.f);
}

void UOsdsVehicleMovementComponent::SetSunOnRoad(double SunShare)
{
	FScopeLock Lock(&PhysicsState->Mutex);
	PhysicsState->SunShare = FMath::Clamp(SunShare, 0.0, 1.0);
}

void UOsdsVehicleMovementComponent::SetSteeringAssist(bool bAssist)
{
	bSteeringAssist = bAssist;
	FScopeLock Lock(&PhysicsState->Mutex);
	PhysicsState->Sim.bSteeringAssist = bAssist;
}

void UOsdsVehicleMovementComponent::ResetVehicle(const FTransform& BodyTransform)
{
	ResetVehicleRolling(BodyTransform, 0.0);
}

void UOsdsVehicleMovementComponent::ResetVehicleRolling(const FTransform& BodyTransform, double ForwardSpeedMps)
{
	FScopeLock Lock(&PhysicsState->Mutex);
	PhysicsState->PendingResetTransform = BodyTransform;
	PhysicsState->PendingResetSpeedMps = FMath::Max(ForwardSpeedMps, 0.0);
	PhysicsState->bPendingReset = true;
}

void UOsdsVehicleMovementComponent::SetPoseTrace(bool bOn) const
{
	FScopeLock Lock(&PhysicsState->Mutex);
	if (PhysicsState->bTracePoses == bOn) return;
	PhysicsState->bTracePoses = bOn;
	PhysicsState->PoseTrace.Reset();
	if (bOn) PhysicsState->PoseTrace.Reserve(PoseTraceCapacity);
}

void UOsdsVehicleMovementComponent::TakeStepPoses(TArray<FOsdsStepPose>& Out) const
{
	Out.Reset();
	FScopeLock Lock(&PhysicsState->Mutex);
	Out.Append(PhysicsState->PoseTrace);
	PhysicsState->PoseTrace.Reset();
}

FOsdsOdometer UOsdsVehicleMovementComponent::TakeDriven() const
{
	FScopeLock Lock(&PhysicsState->Mutex);
	const FOsdsOdometer Out = PhysicsState->Driven;
	PhysicsState->Driven = FOsdsOdometer();
	return Out;
}

FOsdsVehicleTelemetry UOsdsVehicleMovementComponent::GetTelemetry() const
{
	FOsdsVehicleTelemetry Copy;
	CopyTelemetry(Copy);
	return Copy;
}

void UOsdsVehicleMovementComponent::CopyTelemetry(FOsdsVehicleTelemetry& OutTelemetry) const
{
	FScopeLock Lock(&PhysicsState->Mutex);
	OutTelemetry = PhysicsState->Telemetry;
}

float UOsdsVehicleMovementComponent::GetForwardSpeedMps() const
{
	FScopeLock Lock(&PhysicsState->Mutex);
	return static_cast<float>(PhysicsState->Telemetry.ForwardSpeedMps);
}

bool UOsdsVehicleMovementComponent::IsWheelLocked() const
{
	FScopeLock Lock(&PhysicsState->Mutex);
	const FOsdsVehicleTelemetry& T = PhysicsState->Telemetry;
	return T.ForwardSpeedMps > 5.0 && T.Wheels.ContainsByPredicate([](const FOsdsWheelTelemetry& W) { return W.bContact && W.SlipRatio < -0.4; });
}

float UOsdsVehicleMovementComponent::GetEngineRpm() const
{
	FScopeLock Lock(&PhysicsState->Mutex);
	return static_cast<float>(PhysicsState->Telemetry.EngineRpm);
}

FString UOsdsVehicleMovementComponent::GetGearText() const
{
	FScopeLock Lock(&PhysicsState->Mutex);
	return PhysicsState->Telemetry.GearText;
}

float UOsdsVehicleMovementComponent::GetSteeringAngleDeg() const
{
	FScopeLock Lock(&PhysicsState->Mutex);
	return static_cast<float>(PhysicsState->Telemetry.SteeringAngleDeg);
}

void UOsdsVehicleMovementComponent::SetPhysicsThreadDriver(TFunction<void(FOsdsVehicleDriverContext&)> Driver)
{
	FScopeLock Lock(&PhysicsState->Mutex);
	PhysicsState->Driver = MoveTemp(Driver);
}

void UOsdsVehicleMovementComponent::SetFarPhysics(OsdsFarPhysics::EMode Mode)
{
	FScopeLock Lock(&PhysicsState->Mutex);
	PhysicsState->FarMode = Mode;
}

void UOsdsVehicleMovementComponent::ReadPhysicsState(TFunctionRef<void(const FOsdsVehicleSim&)> Reader) const
{
	FScopeLock Lock(&PhysicsState->Mutex);
	Reader(PhysicsState->Sim);
}
