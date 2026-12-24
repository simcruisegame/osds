// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Templates/Function.h"
#include "Vehicle/OsdsTyreHeat.h"
#include "Vehicle/CarDefinition.h"
#include "Vehicle/OsdsDifferential.h"

/**
 * OSDS vehicle dynamics, independent of any engine object.
 *
 * A faithful port of godot-final:game/Powertrain.gd (contacts, springs, dampers, anti-roll
 * bars, relaxed slip angles, combined-slip slip-ratio tyres, engine, clutch,
 * gearbox, differentials, brakes with ABS, traction control, aero and rolling
 * resistance) and godot-final:game/CarSuspension.gd. Everything is SI, in Unreal's axes:
 * X forward, Y right, Z up. A positive steer turns right.
 *
 * One Step() is one rigid-body interval: contact geometry, loads and slip
 * angles are evaluated once, then wheel spin, driveline and longitudinal tyre
 * force are integrated over Substeps equal sub-intervals, and the mean force
 * is returned for the interval. Godot ran this at 60 Hz with 6 substeps; the
 * Chaos adapter runs it on the physics thread at a fixed rate (see
 * docs/unreal-architecture.md, "Vehicle physics core").
 */

/** Driver inputs, already in pedal/stick fractions. */
struct FOsdsVehicleControls
{
	/** Accelerator, 0..1. In automatic it also selects drive near standstill. */
	double Throttle = 0.0;
	/** Brake pedal, 0..1. In automatic, below 0.45 m/s it selects reverse and drives. */
	double Brake = 0.0;
	/** Steering request, -1..1, positive right. A thumbstick is shaped by the vehicle. */
	double Steer = 0.0;
	/** Clutch pedal, 0..1 (manual gearbox only). */
	double Clutch = 0.0;
	/** The steering request comes from a thumbstick (Godot's pad steering). */
	bool bThumbstickSteer = false;
	/** Rear parking brake (lever). */
	bool bHandbrake = false;
	/** Full service brake held (Godot's "handbrake" action on Space). */
	bool bFullBrake = false;
	/**
	 * The driving shell has already shaped the steering (rates, speed cap,
	 * countersteer allowance) into a rack angle: apply RackAngleRad as it is,
	 * limited only by the car's lock, instead of Steer.
	 */
	bool bDirectRack = false;
	/** Mean front road-wheel angle, radians, positive right (with bDirectRack). */
	double RackAngleRad = 0.0;
};

/** Rigid-body state at the start of an interval (SI, world frame, Unreal axes). */
struct FOsdsBodyState
{
	/** Body (root component) origin. */
	FVector3d PositionM = FVector3d::ZeroVector;
	FQuat4d Rotation = FQuat4d::Identity;
	FVector3d CenterOfMassM = FVector3d::ZeroVector;
	/** Velocity of the centre of mass. */
	FVector3d LinearVelocityMps = FVector3d::ZeroVector;
	FVector3d AngularVelocityRadPerSecond = FVector3d::ZeroVector;
};

/** What a suspension ray found. */
struct FOsdsGroundHit
{
	FVector3d PointM = FVector3d::ZeroVector;
	FVector3d NormalM = FVector3d::UnitZ();
	/** Grip of this surface relative to dry asphalt. */
	double SurfaceGrip = 1.0;
	/** The lake or river over this ground (m deep), 0 on land. */
	double WaterDepthM = 0.0;
	/** The puddle on this paved road (m deep; OsdsPuddles). Apart from WaterDepthM: it holds a tyre back, not the body. */
	double PuddleM = 0.0;
	/** EOsdsSurfaceKind of the face hit, and whether the tyre stands on a kerb (a step carried
	 *  it, or the steep part of a kerb's concrete). */
	uint8 SurfaceKind = 0;
	bool bKerb = false;
	/**
	 * The surface in detail (EOsdsSurfaceType, OsdsSurfaces): with it the sim works out the grip (SurfaceGrip is then
	 * only a further multiplier, 1 on a world tile), the sliding friction, the rolling resistance and the wet loss at
	 * the tyre's speed. A thin strip (paint, crack seal) under StripShare of the footprint, the share of the wet-road
	 * loss (0 dry), and a race track's rubber and marbles under the tyre (0-1).
	 */
	uint8 SurfaceType = 0;
	uint8 StripType = 0;
	double StripShare = 0.0;
	double WetShare = 0.0;
	double Rubber = 0.0;
	double Marbles = 0.0;
	/** Set by the sim before the query: the radius (m) of the tread footprint one ray stands for. */
	double FootprintM = 0.0;
	/** Road roughness under the tyre (m, + raises the road) and its rate (m/s). */
	double RoadProfileM = 0.0;
	double RoadProfileRateMps = 0.0;
};

/** Segment query against drivable collision: true and a hit when the segment Start->End meets ground. */
using FOsdsGroundQuery = TFunctionRef<bool(const FVector3d& StartM, const FVector3d& EndM, FOsdsGroundHit& OutHit)>;

/** Wheel order everywhere: 0 front left, 1 front right, 2 rear left, 3 rear right. */
struct FOsdsWheelState
{
	double AngularSpeedRadPerSecond = 0.0;
	/** Rolling (relaxed) slip-angle state. */
	double RollingSlipAngleRad = 0.0;
	/** Slip angle the last interval's lateral force used. */
	double SlipAngleRad = 0.0;
	double SlipRatio = 0.0;
	double TractionControlSlip = 0.0;
	double GripUse = 0.0;
	double AbsRelease = 1.0;
	double PeakSlip = 0.1;
	/** Normal (spring, damper, bump stop and anti-roll bar) load. */
	double LoadN = 0.0;
	double SuspensionLengthM = 0.0;
	/** Road-wheel steer angle, positive right (toe included). */
	double SteerAngleRad = 0.0;
	/** Wheel lean, positive with its top to the car's right (camber and caster). */
	double InclinationRad = 0.0;
	double FrictionCoefficient = 0.0;
	/** The tyre model's peak force along and across the wheel at this load (N), and the slip angle of the side peak; for telemetry. */
	double LimitForwardN = 0.0;
	double LimitSideN = 0.0;
	double PeakSlipAngleRad = 0.14;
	double SurfaceGrip = 1.0;
	uint8 SurfaceKind = 0;
	bool bKerb = false;
	/** The lake, river or puddle over the ground under this wheel (m deep). For telemetry: the forces use the hit's own. */
	double WaterDepthM = 0.0;
	/** The puddle alone (m, the mean over the tread) and what it holds this wheel back with (N). */
	double PuddleM = 0.0;
	double PuddleDragN = 0.0;
	/** The surface in detail (EOsdsSurfaceType), the strip under the tread and its share, the surface's sliding
	 *  friction against the tyre data's, its rolling resistance scale and soft-bed drag (g), rubber and marbles. */
	uint8 SurfaceType = 0;
	uint8 StripType = 0;
	double StripShare = 0.0;
	double SurfaceSlide = 1.0;
	double SurfaceCrr = 1.0;
	double SurfaceDragG = 0.0;
	double Rubber = 0.0;
	double Marbles = 0.0;
	double ForwardSpeedMps = 0.0;
	double LateralSpeedMps = 0.0;
	/** Interval-mean tyre forces in the wheel's ground frame. */
	double LongitudinalForceN = 0.0;
	double LateralForceN = 0.0;
	/** Torque about the steering axis from the tyre (pneumatic plus caster trail), + steering the wheel to the right. */
	double AligningTorqueNm = 0.0;
	/** Accumulated rotation for presentation. */
	double SpinAngleRad = 0.0;
	bool bContact = false;
	FVector3d ContactPointM = FVector3d::ZeroVector;
	FVector3d ContactNormal = FVector3d::UnitZ();
	/** Tread, carcass, inflation air and brake disc temperatures (OsdsTyreHeat). */
	FOsdsWheelHeat Heat;
	/** Gauge pressure now (psi): the cold fill pressure warmed with the air inside. */
	double TyrePressurePsi = 0.0;
	/** The tread's grip at its temperature (1 at the best) and the brake's share left at the disc's. */
	double HeatGrip = 1.0;
	double BrakeFade = 1.0;
};

struct FOsdsVehicleSimState
{
	FOsdsWheelState Wheels[4];
	double EngineRpm = 850.0;
	double EngineOmegaRadPerSecond = 89.0;
	/** Fuel aboard (kg); the car's mass follows it (FOsdsVehicleSim::GetMassKg). */
	double FuelKg = 0.0;
	/** Each axle's downforce against its static-height value (ride-height aero; 1 when off). */
	double AeroHeightGain[2] = { 1.0, 1.0 };
	/** The turbo's boost now (psi over the air outside, 0..the car's TurboBoostPsi), and the manifold
	 *  pressure a boost gauge reads (psi, below 0 is vacuum: about -10 psi at a closed throttle). */
	double BoostPsi = 0.0;
	double ManifoldGaugePsi = 0.0;
	/** Forward gear index (0 = first). */
	int32 Gear = 0;
	bool bInReverse = false;
	bool bManual = false;
	/** -1 reverse, 0 neutral, 1.. forward (manual selection). */
	int32 SelectedGear = 1;
	double ClutchPedal = 0.0;
	bool bStalled = false;
	/** Launch control: armed (brake and full accelerator at a standstill) and launching. */
	bool bLaunchArmed = false;
	bool bLaunching = false;
	/** osds.Vehicle.LaunchFoot: the throttle is being fed in off the line. */
	bool bLaunchFoot = false;
	/** Load a solid rear axle's propeller shaft moves to the left rear (and to the right front), N. */
	double ShaftTransferN = 0.0;
	/** The air's push on the car's flank, to the car's right, N (osds.Vehicle.BodyAir). */
	double SideAirN = 0.0;
	double TcCut = 0.0;
	double TcIntegral = 0.0;
	double TcSlip = 0.0;
	double TcSlipFiltered = 0.0;
	/** Stability control: the yaw rate the steering asks for and the car's own (rad/s, + turning right),
	 *  the filtered oversteer and understeer past the dead bands (rad/s), the brake torque it adds at
	 *  each wheel (N m), its engine torque cut (0-1), and how long its dash light stays lit (s). */
	double EscReferenceYawRadPerS = 0.0;
	double EscYawRadPerS = 0.0;
	double EscOversteer = 0.0;
	double EscUndersteer = 0.0;
	double EscBrakeNm[4] = { 0.0, 0.0, 0.0, 0.0 };
	double EscCut = 0.0;
	/** The share of an electric car's coasting regeneration it takes away in a slide (0-1). */
	double EscRegenCut = 0.0;
	double EscLightS = 0.0;
	/** Braking a wheel or cutting the engine this step (the light stays on EscLightHoldS longer). */
	bool bEscActing = false;
	/** How far the handbrake is applied (0-1): it builds over HandbrakeApplyS as a hand pulls a lever. */
	double HandbrakeAmount = 0.0;
	/** True while stability control brakes a wheel or cuts the engine. */
	bool IsEscActive() const { return EscLightS > 0.0; }
	bool bClutchSaturated = false;
	double ShiftTimeS = 0.0;
	/** The automatic's last change (+1 up, -1 down) and the time since it: no change back the
	 *  other way within 2 s (no hunting). */
	int32 LastShiftDirection = 0;
	double SinceShiftS = 100.0;
	/** The pedal as the automatic's change down reads it (OsdsDynamics::StepHeldPedal). */
	double HeldPedal = 0.0;
	/** How long a hand-shifted car has sat on its fuel cut with its tyres spinning, waiting to change up. */
	double SpinHoldS = 0.0;
	/** Steering input fraction (-1..1, + right) and the rack angle it gives. */
	double SteeringInput = 0.0;
	double SteeringRad = 0.0;
	bool bServiceBrake = false;
	double BrakeAmount = 0.0;
	double PedalThrottle = 0.0;
	double ForwardSpeedMps = 0.0;
	double ClutchTorqueNm = 0.0;
	/** Both front tyres' aligning torque about the steering axes (N m, + steering right). */
	double RackAligningTorqueNm = 0.0;
	int32 WheelContactCount = 0;
	bool bRoofDown = false;
	double FlippedSeconds = 0.0;
	double StuckSeconds = 0.0;
	double StrandedSeconds = 0.0;
	double SoundThrottle = 0.0;
	double SoundCombustion = 0.0;
	double SoundShaftLoad = 0.0;
};

/** Mean force over the interval and its torque about the centre of mass (SI, world). */
struct FOsdsBodyForces
{
	FVector3d ForceN = FVector3d::ZeroVector;
	FVector3d TorqueNm = FVector3d::ZeroVector;
	FVector3d WheelPointM[4] = { FVector3d::ZeroVector, FVector3d::ZeroVector, FVector3d::ZeroVector, FVector3d::ZeroVector };
	FVector3d WheelForceN[4] = { FVector3d::ZeroVector, FVector3d::ZeroVector, FVector3d::ZeroVector, FVector3d::ZeroVector };
	bool bWheelActive[4] = { false, false, false, false };
	/** Parts of ForceN, for telemetry: the air's drag, and the downforce at the front and rear axle (+ down). */
	FVector3d DragN = FVector3d::ZeroVector;
	double DownforceN[2] = { 0.0, 0.0 };
	/** Each axle's downforce against its static-height value (ride-height aero; 1 when off). */
	double AeroHeightGain[2] = { 1.0, 1.0 };
};

class OSDS_API FOsdsVehicleSim
{
public:
	FOsdsVehicleSim();

	/** Install a car. Resets the state as Powertrain.gd's use_spec does. */
	void Initialize(const FOsdsCarDefinition& InCar);
	const FOsdsCarDefinition& GetCar() const { return Car; }

	/** Powertrain.gd restart(): wheels stopped, idle, first (or neutral in manual). */
	void ResetState();
	/** After ResetState: the wheels roll at this road speed (m/s) and the automatic holds the gear for it. */
	void SetRolling(double SpeedMps);

	/** Advance one interval and return the forces to apply over it. */
	void Step(double DeltaTimeS, int32 Substeps, const FOsdsVehicleControls& Controls,
		const FOsdsBodyState& Body, FOsdsGroundQuery Ground, FOsdsBodyForces& OutForces);

	// Gearbox (Powertrain.gd set_manual, change_gear, start_engine, select_ratio).
	void SetManual(bool bEnabled, double BodySpeedMps);
	/** Manual only: returns "" on success, or why the change was refused. */
	FString ChangeGear(int32 GearStep, double ForwardSpeedMps);
	/** Queue one manual shift so the clutch can finish its current input ramp. */
	void QueueManualGearChange(int32 GearStep);
	/** An H shifter's lever: straight to this gear (-1 reverse, 0 neutral, 1..), not through the ones between. */
	void QueueManualGear(int32 Gear);
	/** Return and clear the result of the most recently processed queued shift. */
	FString ConsumeGearChangeMessage();
	/** Restart a stalled engine: in neutral, with the clutch down, or in gear with the automatic clutch
	 *  (it presses the clutch). With the driver's own clutch up in gear it refuses and says why. */
	void StartEngine();
	void SelectRatio(int32 Ratio);
	FString GetGearText() const;
	bool IsElectric() const;

	// Geometry in the body (root component) frame, Unreal axes, metres.
	FVector3d GetMountLocalM(int32 WheelIndex) const { return MountsLocalM[WheelIndex]; }
	/** The centre of mass now: the full car's, moved as the tank empties. */
	FVector3d GetCenterOfMassLocalM() const;
	/** The car's mass now: the file's, with the fuel burned (or added) since the start. */
	double GetMassKg() const;
	/** Godot's car origin: the ground plane at static ride height. */
	FVector3d GetReferenceOriginLocalM() const { return ReferenceOriginLocalM; }
	/** Principal moments about the centre of mass, Unreal axes (roll, pitch, yaw). */
	FVector3d GetPrincipalInertiaKgM2() const;
	double GetTireRadiusM() const { return TireRadiusM; }
	double GetMaximumSuspensionLengthM() const { return RestLengthM; }

	// Steering map (Powertrain.gd).
	double AvailableSteeringRad(double SpeedMps, bool bAssisted) const;
	double KeyRackRateRadPerSecond(double SpeedMps) const;
	double ThumbstickCommand(double Stick, double SpeedMps) const;
	static double AdvanceSteering(double Current, double Target, double DeltaTimeS, double ApplyRate, double ReturnRate);

	/** Mean driven-wheel speed as the propeller shaft sees it. */
	double DrivenOmega() const;

	/** Everything that evolves; benches and telemetry read it directly. */
	FOsdsVehicleSimState State;

	/** Assisted steering (a person on keys or a stick); Direct for benches and real wheels. */
	bool bSteeringAssist = true;

	/** Manual gearbox with an automatic clutch (the pad player's default): a shift request presses the
	 *  clutch, lifts the throttle, changes gear, blips the throttle on a downshift to match the engine
	 *  to the lower gear, and lets the clutch out. At a crawl in gear it holds the clutch in so the engine
	 *  does not stall, and slips it to pull away. The driver's own clutch (Controls.Clutch) still works on
	 *  top. Off for benches; the movement component sets it from osds.Gearbox.AutoClutch. */
	bool bAutoClutch = false;
	/** The driver's stability control switch (on by default, as a real car starts). It only acts on a car
	 *  that has stability control (CarDefinition::bStabilityControlEnabled); the movement component sets it
	 *  from osds.Assists.StabilityControl. */
	bool bStabilityControlSwitch = true;
	/** The automatic's selector: no change up past this gear (1 is first; 0 is D, every gear). For a bench's test
	 *  driver, who holds a gear while he feeds the throttle; the game leaves it at 0. */
	int32 AutomaticGearLimit = 0;
	/** True while the automatic clutch works through a shift. */
	bool IsAutoShifting() const { return AutoPhase != 0; }

	/** The air the car drives through: density (kg/m3; ISA sea level by default) and the wind
	 *  at the car's height (m/s, world axes). Drag acts on the car's speed through the air. */
	double AirDensityKgPerM3 = 1.225;
	/** Another car's wake (OsdsSlipstream.h): shares of the drag and of each axle's downforce, 1 in clean air. */
	double DragShare = 1.0;
	double DownforceShare[2] = { 1.0, 1.0 };
	/** A car alongside pulls this one toward it: side force per unit of dynamic pressure, m2, + to the right. */
	double SideDraftM2 = 0.0;
	/** Slip angle of the side force's peak for a car on the older tyre law (found once per car). */
	double OlderTyrePeakSlipAngleRad = 0.14;
	FVector3d WindMps = FVector3d::ZeroVector;
	/** The air's temperature (C): the tyres and brakes cool toward it. */
	double AirTemperatureC = 20.0;
	/** Water on the road (0 dry to 1 soaked): cools the tyres. */
	double RoadWetness = 0.0;
	/** The sun on the road (OsdsSurfaces::SunShare, 0 at night): each surface warms over the air by what its albedo
	 *  takes in (OsdsSurfaces::RoadTemperatureFromSun); the tyres trade heat with it and hot asphalt binder grips less. */
	double SunShare = 0.0;
	/** A fixed road temperature (C) for benches, over the sun's; below -500: none. */
	double RoadTemperatureC = -1000.0;
	/** Years since the race track under the car was laid (negative: none or not known). */
	double TrackAgeYears = -1.0;
	/** Tyre and brake heat on (the default). Initialize starts every wheel warm, as the measured car
	 *  was; the game parks a new car at the air's temperature (SetWheelHeat). */
	bool bTyreHeat = true;
	/** One ground ray under each tyre's centre instead of the car file's three across the tread (a far race car, osds.Vehicle.FarRays 1). */
	bool bCentreRayOnly = false;
	void SetWheelHeat(const FOsdsWheelHeat& Heat);
	/** More fuel in the tank (kg, up to the start fuel): the share it holds then, -1 for a car without fuel in its file. The mass follows. */
	double AddFuel(double Kg);

private:
	double MotorTorqueNm(double Throttle, double Ratio, double SignDirection, double SpeedMps);

	FOsdsCarDefinition Car;
	FOsdsDifferential Differential;
	FVector3d MountsLocalM[4];
	FVector3d CenterOfMassLocalM = FVector3d::ZeroVector;
	FVector3d ReferenceOriginLocalM = FVector3d::ZeroVector;
	double TireRadiusM = 0.3;
	double WheelInertiaKgM2 = 1.0;
	double RestLengthM = 0.3;
	double AntiRollRateNPerM[2] = { 0.0, 0.0 };
	double ParkingRackRad = 0.0;
	double RoadReferenceRad = 0.0;
	double LimitSlipSurplusRad = 0.0;
	double KeyRackRateParkingRadPerSecond = 0.0;
	int32 PendingManualGearStep = 0;
	/** The waiting step is taken in one move (an H shifter). */
	bool bPendingDirectGear = false;
	double PendingManualGearAgeS = 0.0;
	FString GearChangeMessage;
	// Automatic clutch: 0 idle, 1 pressing, 2 held (gear changed, blip), 3 letting out.
	int32 AutoPhase = 0;
	double AutoPhaseTimeS = 0.0;
	double SinceGearStepS = 10.0;
	double RearLockHoldS = 0.0;
	bool bAutoBlip = false;
	bool bAutoDownshift = false;
	bool bAutoFromNeutral = false;
	double AutoBlipTargetRpm = 0.0;
	void ResetShiftQueue();
};
