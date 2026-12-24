// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

/** One published or estimated engine curve sample. */
struct FOsdsTorqueCurvePoint
{
	double EngineSpeedRpm = 0.0;
	double EngineTorqueNm = 0.0;
};

/** Damper dyno data in its source units: shaft speed in/s, force lbf. */
struct FOsdsDamperDynoPoint
{
	double ShaftSpeedInPerSecond = 0.0;
	double CompressionForceLbf = 0.0;
	double ReboundForceLbf = 0.0;
};

/**
 * Complete native representation of data/cars/*.json.
 *
 * Field names carry their physical units. The original JSON text and parsed
 * document remain attached so source notes, future fields, numeric spelling,
 * and calibration metadata are never lost when Unreal consumes the spec.
 * Values from Godot's CarSpec defaults are the fallback for omitted keys.
 */
struct FOsdsCarDefinition
{
	// Identity and presentation.
	FString Id = TEXT("nb1999");
	FString Name = TEXT("1999 Roadster Sport");
	FString Make;
	FString Body = TEXT("roadster");
	FString ModelScene;
	/** Drivable cars (ADR 0001) are the ones the car picker offers; every other Car file is a Traffic car (data/cars `drivable`). */
	bool bDrivable = false;
	/** Position in the car picker, 1 first (data/cars `picker_order`); Drivable cars only. */
	int32 PickerOrder = 0;
	/** Loaded from the player cars folder (OsdsPlayerCars), not from data/cars. Set by the loader, not by the file. */
	bool bPlayerCar = false;
	bool bModelRigFit = false;
	bool bModelRigFlip = false;
	int32 SeatCount = 2;
	FVector3d DriverEyeM = FVector3d(-0.347, 1.009, 0.503);

	// Sprung mass and rigid-body geometry.
	double MassKg = 1043.0;
	double FrontWeightFraction = 0.515;
	double CenterOfGravityHeightM = 0.435;
	FVector3d InertiaKgM2 = FVector3d(1130.0, 1260.0, 370.0);
	FVector3d CollisionBoxSizeM = FVector3d(1.56, 0.49, 3.65);
	double CollisionShapeCenterYM = 0.46;
	double AngularDampingPerSecond = 0.02;

	// Wheel and tire geometry.
	double WheelbaseM = 2.266;
	double FrontTrackM = 1.414;
	double RearTrackM = 1.44;
	double SuspensionMountHeightM = 0.51;
	/** How far tuning raised the body over the road, m (negative lowers it); the CG height above stays the stock one in the body. */
	double RideHeightOffsetM = 0.0;
	double VisualHubDropM = 0.205;
	double TireSectionWidthM = 0.195;
	/** Front and rear tyre width, m, where they differ (empty: TireSectionWidthM on both). Read it with OsdsDynamics::TyreWidthM. */
	TArray<double> TireWidthMByAxle;
	/** Tread depth (mm) for standing water: 5.5, a tyre at a third of its wear (new 8, the legal end 1.6; estimate). */
	double TyreTreadMm = 5.5;
	double TireAspectRatio = 0.50;
	double RimDiameterIn = 15.0;

	// Tire force and transient parameters.
	double PeakLongitudinalFrictionCoefficient = 0.963;
	double LateralGripScale = 1.105;
	double TireLoadSensitivityFraction = 0.095;
	double ReferenceCornerLoadN = 2557.0;
	TArray<double> AxleGripMultiplier = {1.0, 1.0};
	/** TMeasy: each axle's slip angles scaled by this before the force curve (front, rear): above 1 a
	 *  stiffer tyre that reaches its peak sooner. Staggered tyres (a wide rear) set the narrow axle below 1. */
	TArray<double> AxleSlipStiffness = {1.0, 1.0};
	/** Cold tyre pressure (psi) per axle [front, rear] and the pressure the grip was measured at (the door
	 *  placard, from the car file's tyre_pressure_psi). Tuning moves the first; the grip follows
	 *  OsdsDynamics::TyrePressureGripScale. */
	TArray<double> TyrePressurePsiByAxle = {32.0, 32.0};
	TArray<double> TyrePressureRefPsiByAxle = {32.0, 32.0};
	/** Heat (OsdsTyreHeat): the middle of the tread's working window (C), its half width (full grip
	 *  within it), and how far below and above the window the grip is 10 % less. A summer road tyre
	 *  works from about 50 C to 90 C (estimate; car file tyre_best_temp_c, tyre_window_half_c,
	 *  tyre_cold_window_c, tyre_hot_window_c). Fitted so the benches' skidpad (outer front about
	 *  90 C at the peak) keeps its measured grip, as the magazine's warm tyres had. */
	double TyreBestTempC = 70.0;
	double TyreWindowHalfC = 15.0;
	double TyreColdWindowC = 50.0;
	double TyreHotWindowC = 50.0;
	/** Tyre blankets: a parked race car's tyres start at this tread and carcass temperature (C) when it is
	 *  above the air's (car file tyre_blanket_c; 0: no blankets). */
	double TyreBlanketC = 0.0;
	/** Friction energy (MJ) one tyre spends sliding before its usable tread is gone. Tread volume
	 *  worn grows with the friction energy (Schallamach and Turner; Grosch's "abradability"), so a
	 *  tyre's life is an energy budget. 300 MJ is a road tyre (estimate: a 60,000 km life at a mean
	 *  sliding power of about 100 W at 60 km/h). */
	double TyreTreadEnergyMJ = 300.0;
	/** Grip lost when the tread is used up (fraction); past that the tyre is on its cords and loses
	 *  grip fast. 0.05 (estimate: a slick's few-percent drop over a stint, read from lap-time loss). */
	double TyreWornGripLoss = 0.05;
	/** Fuel (4.3). Fuel aboard at the start (kg; 0: no fuel model), the part of MassKg that is fuel
	 *  already (a published weight "with fuel"), the tank's centre ahead (+) of the car's centre of
	 *  mass (m), the fuel the cylinders' work burns (g/kWh) and a rule's fuel-flow limit (kg/h, 0: none). */
	double FuelStartKg = 0.0;
	double FuelInMassKg = 0.0;
	double FuelTankXM = 0.0;
	/** 220 g/kWh of indicated work (estimate: Heywood, Internal Combustion Engine Fundamentals, gives
	 *  about 250 g/kWh best brake-specific consumption for a spark-ignition engine; indicated work is
	 *  about 10-15 % more than brake work). */
	double IsfcGPerKWh = 220.0;
	double FuelFlowLimitKgPerH = 0.0;
	/** Cold carbon brakes: below BrakeColdFullC (C) the pad and disc grip less, down to BrakeColdScale
	 *  of full torque at 20 C (off when BrakeColdFullC is 20 or less). */
	double BrakeColdFullC = 0.0;
	double BrakeColdScale = 1.0;
	/** Aero that changes with ride height [front, rear]: static ride height at each axle's aero
	 *  device (m; 0: off) and the exponent n of downforce ~ (h0 / h)^n; under AeroStallHeightM the
	 *  floor's flow separates and AeroStallLoss of the axle's downforce is lost at zero height
	 *  (Zhang, Toet and Zerihan, "Ground effect aerodynamics of race cars", Applied Mechanics Reviews
	 *  59 (2006): downforce grows as the gap closes, then falls past a critical height). */
	TArray<double> AeroRideHeightM = {0.0, 0.0};
	TArray<double> AeroRideHeightExponent = {0.0, 0.0};
	double AeroStallHeightM = 0.0;
	double AeroStallLoss = 0.0;
	/** Oval setup per wheel [FL, FR, RL, RR] (empty: none): camber added to the axle's static camber
	 *  (deg, negative tops the wheel in), spring perch offsets (m, + preloads that corner: wedge or
	 *  cross-weight), and tyre radius offsets (m, + a bigger tyre: stagger). */
	TArray<double> CamberOffsetDegPerWheel;
	TArray<double> SpringPerchOffsetMPerWheel;
	TArray<double> TyreRadiusOffsetMPerWheel;
	/** The car file's "oval_setup" (the same three lists), put on when the chosen track is an oval:
	 *  left-turn camber, cross-weight and stagger. */
	TArray<double> OvalCamberOffsetDegPerWheel;
	TArray<double> OvalSpringPerchOffsetMPerWheel;
	TArray<double> OvalTyreRadiusOffsetMPerWheel;
	bool HasOvalSetup() const
	{
		return OvalCamberOffsetDegPerWheel.Num() == 4 || OvalSpringPerchOffsetMPerWheel.Num() == 4 || OvalTyreRadiusOffsetMPerWheel.Num() == 4;
	}
	/** This car with its oval setup on (unchanged when it has none). */
	FOsdsCarDefinition WithOvalSetup() const
	{
		FOsdsCarDefinition Out = *this;
		if (OvalCamberOffsetDegPerWheel.Num() == 4) Out.CamberOffsetDegPerWheel = OvalCamberOffsetDegPerWheel;
		if (OvalSpringPerchOffsetMPerWheel.Num() == 4) Out.SpringPerchOffsetMPerWheel = OvalSpringPerchOffsetMPerWheel;
		if (OvalTyreRadiusOffsetMPerWheel.Num() == 4) Out.TyreRadiusOffsetMPerWheel = OvalTyreRadiusOffsetMPerWheel;
		return Out;
	}
	/** Brake discs per wheel (kg of cast iron; estimate: a 300 mm vented disc is 8-9 kg) and the pad's
	 *  fade: full torque to BrakeFadeStartC, BrakeFadeFloor of it from BrakeFadeEndC (C; estimate for
	 *  road pads, which start to fade near 400-500 C). */
	double FrontBrakeDiscKg = 8.0;
	double RearBrakeDiscKg = 6.0;
	/** The discs' heat capacity (J/(kg K); 460 is cast iron, handbook; carbon holds over three times that when hot), and the
	 *  area each gives to the air (m2, faces and vents; 0: from its weight, as a vented iron disc's, OsdsTyreHeat). */
	double BrakeDiscHeatJPerKgK = 460.0;
	double FrontBrakeDiscAreaM2 = 0.0;
	double RearBrakeDiscAreaM2 = 0.0;
	double BrakeFadeStartC = 450.0;
	double BrakeFadeEndC = 750.0;
	double BrakeFadeFloor = 0.6;
	double MinimumFrictionCoefficient = 0.7;
	double MaximumFrictionCoefficient = 1.16;
	double SlipAngleStiffnessPerRad = 10.8;
	double SlipAngleFalloffFraction = 0.13;
	double SlipAngleFalloffStartRad = 0.18;
	double SlipAngleFalloffEndRad = 0.65;
	double CamberThrustCoefficientPerRad = 0.48;
	double LongitudinalSlipStiffness = 12.0;
	double TireRelaxationLengthM = 0.35;
	double PeakSlipRatio = 0.10;
	double SlipRatioFalloffFraction = 0.0;
	double RelaxationLoadExponent = 0.5;

	/**
	 * Tyre force law: "legacy" (the tanh curve and friction ellipse above) or "tmeasy"
	 * (G. Rill's TMeasy: one force-over-slip curve per direction, from the initial
	 * stiffness dF0, the peak FM at sM and the sliding force FS from sS, each given at
	 * the nominal load and at twice it, combined along the slip direction). The
	 * default shape is Project Chrono's GuessPassCar70Par set (BSD-3) for a 70-series
	 * passenger tyre; the four grip levels below scale it to the car's tyre.
	 */
	FString TyreModel = TEXT("legacy");
	/** TMeasy grip at the nominal load: peak and full-slide friction, longitudinal and lateral. */
	double TmeasyPeakMuX = 1.1292;
	double TmeasySlideMuX = 0.80149;
	double TmeasyPeakMuY = 1.0009;
	double TmeasySlideMuY = 0.8336;
	/** Initial slip stiffness over load (per unit slip) and the slips of peak and full slide. */
	double TmeasyStiffnessX = 18.3741;
	double TmeasyStiffnessY = 15.9826;
	double TmeasyPeakSlipX = 0.13913;
	double TmeasyPeakSlipY = 0.14852;
	double TmeasySlideSlipX = 0.66667;
	double TmeasySlideSlipY = 0.96524;
	/** At twice the nominal load, each value over its nominal-load value (Chrono's 2 pn set). */
	double TmeasyStiffnessX2Ratio = 19.4669 / 18.3741;
	double TmeasyStiffnessY2Ratio = 12.8509 / 15.9826;
	double TmeasyPeakMuX2Ratio = 1.0896 / 1.1292;
	double TmeasyPeakMuY2Ratio = 0.91367 / 1.0009;
	double TmeasySlideMuX2Ratio = 0.76917 / 0.80149;
	double TmeasySlideMuY2Ratio = 0.77336 / 0.8336;
	double TmeasyPeakSlipY2Ratio = 0.18504 / 0.14852;
	double TmeasySlideSlipY2Ratio = 1.0714 / 0.96524;
	/**
	 * TMeasy aligning torque: the pneumatic trail is TrailFraction of the contact patch length
	 * at no slip, falls to zero at TrailZeroSlip and back to zero at TrailEndSlip (Chrono's
	 * nL0, sq0, sqe; GuessPassCar70Par, with their values at twice the load as ratios). The
	 * patch length is 2 sqrt(R d), d the tyre's deflection under load at its vertical stiffness.
	 */
	double TmeasyTrailFraction = 0.178;
	double TmeasyTrailFraction2Ratio = 0.19 / 0.178;
	double TmeasyTrailZeroSlip = 0.16337;
	double TmeasyTrailZeroSlip2Ratio = 0.20355 / 0.16337;
	double TmeasyTrailEndSlip = 0.96524;
	double TmeasyTrailEndSlip2Ratio = 1.0714 / 0.96524;
	/** Ground rays per tyre: 3 (the centre and both shoulders) or 1 (the centre only, as Godot did). */
	int32 ContactRays = 3;
	/** Tyre vertical stiffness (N/m); a 195/50R15 at 30 psi is about 200 kN/m (estimate). */
	double TireVerticalStiffnessNPerM = 200000.0;
	/**
	 * Steering system torsional stiffness at the road wheels (N m per degree, both fronts):
	 * the aligning torque turns the wheels back by torque / stiffness. 0 is a rigid rack.
	 * 400 is an estimate: with the NB's trails it adds about 0.7 deg/g of understeer, the share
	 * the handling texts' worked examples give steering compliance.
	 */
	double SteeringStiffnessNmPerDeg = 400.0;
	bool bAbsEnabled = false;
	double WheelRotationalInertiaKgM2 = 1.05;
	double RollingResistanceCoefficient = 0.012;
	/**
	 * Fitted to the road load the maker certified (lab/cars/road_load.py): the rolling coefficient, and what grows with
	 * speed (N per m/s: tyres, bearings, pads, gears turning in neutral). 0: not known, RollingResistanceCoefficient alone.
	 */
	double RoadLoadRollingCoefficient = 0.0;
	double RoadLoadNPerMps = 0.0;

	// Steering geometry and driver assists.
	double ParkingRackAngleDeg = 36.6;
	/** Hand-wheel turns lock to lock (0: unknown, the ratio is taken as constant); see OsdsSteeringGeometry.h. */
	double SteeringLockTurns = 0.0;
	double RoadReferenceSteerAngleDeg = 35.5;
	double AckermannBlendFraction = 0.49;
	double SteeringAssistLateralG = 0.95;
	double SteeringSlipLimitSurplusDeg = 5.0;

	// Brake torque at each wheel.
	double FrontBrakeTorqueNm = 1150.0;
	double RearBrakeTorqueNm = 650.0;
	/** The front's share of both torques on a race car, 0 to 1 (0: as the two above are). OsdsDynamics::UseRaceBrakes. */
	double RaceBrakeFrontShare = 0.0;
	/** Rear proportioning valve: above this pedal fraction the rear pressure rises at
	 *  RearBrakeSlopeAboveKnee of the pedal's. 1 / 1 is no valve. */
	double RearBrakeKneeFraction = 1.0;
	double RearBrakeSlopeAboveKnee = 1.0;
	double ParkingBrakeTorqueNm = 900.0;
	/** "lever" (a cable to the rear brakes: locks the rears, the handbrake turn) or "electric" (the
	 *  C8's and Model 3's switch: at speed it brakes all four wheels through ABS and ESC, no turn). */
	FString ParkingBrakeType = TEXT("lever");
	/** Overrun pops and crackle in the engine sound, 0..1 (0: a stock exhaust that does not pop). */
	double ExhaustPopAmount = 1.0;

	// Aerodynamic body drag, Cd multiplied by frontal area.
	double DragAreaM2 = 0.65;
	/** Height above the road where the drag pulls, m (0: at the centre of mass). Above it, speed takes load off the front tyres. */
	double DragHeightM = 0.0;
	/** Side force of the air per unit of slip angle and of dynamic pressure, m2 (0: none), and where it acts,
	 *  m ahead of the centre of mass (negative: behind it, so the air turns a sliding car straight again). */
	double SideAreaM2 = 0.0;
	double SideCentreXM = 0.0;

	// Combustion engine and electric motor data.
	FString EngineKind = TEXT("combustion");
	TArray<FOsdsTorqueCurvePoint> EngineTorqueCurve = {
		{800.0, 94.0}, {1750.0, 127.0}, {3000.0, 146.0}, {4150.0, 151.0},
		{5000.0, 161.0}, {5900.0, 156.0}, {6500.0, 153.0}, {7000.0, 137.0}
	};
	double TorquePastCurveNm = 120.0;
	double IdleSpeedRpm = 850.0;
	double RestartEngineSpeedRadPerSecond = 89.0;
	double GovernorSpeedRpm = 875.0;
	double FuelCutSpeedRpm = 7040.0;
	double MaximumGearSpeedRpm = 7200.0;
	double EngineRotationalInertiaKgM2 = 0.18;
	double EngineFrictionTorqueNm = 10.0;
	double EngineFrictionTorqueNmPerRpm = 0.002;
	/** Closed-throttle pumping loss above idle (scaled by 1 - throttle), N m and N m per rpm. */
	double EnginePumpingTorqueNm = 0.0;
	double EnginePumpingTorqueNmPerRpm = 0.0;
	/** How fast the throttle plate's flow saturates (OsdsDynamics::EngineLoad): 0 = pedal is load; 3 = a light pedal gives 70 % load at 1500 rpm, 35 % at 6000. */
	// 1.5 (estimate): a 45 % trigger (pedal 0.24 through the 1.8 trigger curve) gives about half load at
	// 1500 rpm, so a light squeeze pulls the car away as a real light pedal does (issue 206: at 0, the
	// linear pedal, the Miata stayed at 0 mph on a 45 % trigger); 70 % trigger gives about 83 % there,
	// short of the 96 % that made turning launches spin at 3 (2.0.1).
	double ThrottleProgression = 1.5;
	double MinimumAutomaticEngineSpeedRadPerSecond = 78.0;
	double MaximumEngineSpeedRadPerSecond = 750.0;
	double StallEngineSpeedRadPerSecond = 35.0;
	double ElectricMotorPeakTorqueNm = 0.0;
	double ElectricMotorPeakPowerW = 0.0;
	double ElectricMotorMaximumSpeedRpm = 0.0;
	double ElectricRegenerativeTorqueNm = 0.0;

	// Clutch, gearbox, differential and driven-axle selection.
	TArray<double> ForwardGearRatios = {3.136, 1.888, 1.330, 1.0, 0.814};
	double ReverseGearRatio = 3.758;
	double FinalDriveRatio = 4.30;
	double DrivelineEfficiencyFraction = 0.895;
	double GearShiftDurationS = 0.21;
	/** An "automatic" with clutches and bands on planetary gears: a change up under power passes the drive from one
	 *  gear's band or clutch to the next (GM's US patent 5,046,383: in the torque phase "the axle torque drops to a
	 *  value determined by the speed ratios", and in the inertia phase the oncoming clutch carries the engine's torque).
	 *  The converter slips all the while, and the change waits for the engine if slowing it in time would shove the car.
	 *  False: the change interrupts the drive, as the other cars' 0-60 were calibrated. */
	bool bShiftUnderPower = false;
	double AutomaticUpshiftSpeedRpm = 6700.0;
	double AutomaticUpshiftMinimumEngineSpeedRadPerSecond = 590.0;
	double AutomaticDownshiftSpeedRpm = 2100.0;
	/** Shift map at a light pedal (0 = derived from upshift_rpm and the idle). */
	double AutomaticLightUpshiftSpeedRpm = 0.0;
	double AutomaticLightDownshiftSpeedRpm = 0.0;
	/** Pedal-to-the-floor downshift threshold (0 = 62 % of upshift_rpm). */
	double AutomaticKickdownSpeedRpm = 0.0;
	double ClutchCouplingNmPerRadPerSecond = 12.0;
	double ClutchCapacityNm = 210.0;
	double ClutchBackTorqueNm = 200.0;
	double LaunchSpeedRpm = 1000.0;
	double LaunchSpeedRpmPerThrottleFraction = 2250.0;
	/**
	 * Torque converter of an "automatic": output over input torque at stall (speed ratio 0),
	 * falling linearly to 1 at the coupling point. 1 (the default) is no converter.
	 */
	double TorqueConverterStallRatio = 1.0;
	/** Turbine over impeller speed where the converter stops multiplying and couples. */
	double TorqueConverterCouplingSpeedRatio = 0.85;
	/**
	 * Launch control (0 = none): with the brake and the full accelerator held at a standstill
	 * the engine is held at this speed, and on letting go of the brake the clutch launches the
	 * car from it, as a magazine's launch-control run does.
	 */
	double LaunchControlRpm = 0.0;
	/** "aspiration": "turbo" (else natural). A naturally aspirated engine's torque follows the air's
	 *  density (thin air at altitude, hot air); a turbo's wastegate holds its boost, so it does not. */
	bool bTurbocharged = false;
	/**
	 * A turbo's boost (0 = none modelled: the torque curve is the engine at every load). With boost, the
	 * torque curve is the engine at full boost, and the torque follows the manifold pressure the turbo
	 * makes now: none off the throttle or below the spool, full from TurboFullBoostRpm, rising with the
	 * turbo's lag and falling at once when the blow-off valve vents (OsdsDynamics::TurboBoostStep).
	 */
	double TurboBoostPsi = 0.0;
	/** Engine speed where the turbo starts to make boost, and where it makes full boost at full throttle. */
	double TurboOnsetRpm = 2500.0;
	double TurboFullBoostRpm = 4000.0;
	/** Time constant of the boost rising (s): the turbo's lag. */
	double TurboLagS = 0.5;
	/** The engine's torque with no boost as a share of its full-boost torque (the engine breathing as
	 *  a naturally aspirated engine of its compression). */
	double TurboOffBoostFraction = 0.5;
	/** Downforce: lift coefficient times area per axle [front, rear] (m2, + presses down): a wing, a
	 *  splitter. 0.5 rho ClA v^2 at each axle. */
	TArray<double> DownforceAreaM2ByAxle = {0.0, 0.0};
	double ManualClutchCouplingNmPerRadPerSecond = 10.0;
	FString TransmissionKind = TEXT("manual");
	FString DrivetrainLayout = TEXT("rwd");
	double AwdFrontTorqueShareFraction = 0.5;
	double FrontDifferentialBiasRatio = 1.0;
	double RearDifferentialBiasRatio = 2.0;
	/** The rear differential's bias under engine braking (1 = open on the coast side, the default). */
	double RearDifferentialCoastBiasRatio = 1.0;
	/** Maximum rear electronic clutch breakaway torque. Zero selects the passive differential. */
	double RearDifferentialActiveLockNm = 0.0;
	double CenterDifferentialBiasRatio = 1.0;
	bool bTractionControlEnabled = false;
	/** A race car without traction control whose full pedal spins the tyres: off the line the throttle is fed in as its driver does. */
	bool bLaunchFoot = false;
	/** Brakes a spinning driven wheel of an open differential (MINI's EDLC and its like). */
	bool bBrakeDifferentialLock = false;
	double TractionControlTargetSlipRatio = 0.0;
	double TractionControlIntegralGainPerSecond = 3.0;
	/** Electronic stability control (ESC: Bosch ESP, GM StabiliTrak, Ford AdvanceTrac, Honda VSA), as the
	 *  real car has it. Standard on every US car from model year 2012 (FMVSS 126); not on a 2001 Miata or
	 *  a 1965 Mustang. */
	bool bStabilityControlEnabled = false;
	/** The linear understeer gradient the ESC's reference yaw rate uses (deg/g), as a maker calibrates it
	 *  to the car: this car's own, measured on the 80 km/h step-steer bench. */
	double StabilityControlUndersteerDegPerG = 1.5;

	// Springs and anti-roll bars, indexed [front, rear].
	TArray<double> CoilSpringRateLbfPerInByAxle = {168.0, 130.0};
	TArray<double> SpringLeverRatioByAxle = {0.68, 0.77};
	TArray<double> WheelSpringRateNPerMByAxle = {0.0, 0.0};
	TArray<double> AntiRollBarDiameterMByAxle = {0.022, 0.011};
	TArray<double> AntiRollBarTorsionLengthMByAxle = {0.822, 0.813};
	TArray<double> AntiRollBarArmLengthMByAxle = {0.216, 0.122};
	TArray<double> AntiRollBarLeverRatioByAxle = {0.548, 0.586};
	TArray<double> AntiRollBarRateNmPerMByAxle = {0.0, 0.0};
	/** Driver tuning on top of the real car (FOsdsTuning; never read from the car file):
	 *  anti-roll bar rate and damper force multipliers, and an engine torque multiplier. */
	TArray<double> AntiRollBarScaleByAxle = {1.0, 1.0};
	double DamperScale = 1.0;
	double EngineTorqueScale = 1.0;
	// Tuning hooks (FOsdsTuning, 2.2; never read from the car file). Each default is the car as before.
	/** Extra suspension mount height per axle [front, rear], m (+ mounts higher in the body: that end sits lower). */
	TArray<double> SuspensionMountOffsetMByAxle = {0.0, 0.0};
	/** Toe per wheel per axle [front, rear], deg (+ toe-in); empty: ToeAngleDegPerWheel on all four wheels. */
	TArray<double> ToeAngleDegByAxle;
	/** Stability control's dead bands and side-slip limit times this (1 = the maker's calibration, 2 = a Sport mode). */
	double StabilityControlDeadbandScale = 1.0;
	double StaticSuspensionLengthM = 0.217;
	double MinimumSuspensionTravelM = 0.074;
	double MaximumSuspensionTravelM = 0.315;
	double BumpStopGapM = 0.054;
	double BumpStopStiffnessNPerM2 = 800000.0;
	double MaximumTireContactLoadN = 14200.0;
	TArray<double> StaticCamberDegByAxle = {-0.53, -1.10};
	TArray<double> CamberGainDegPerMByAxle = {23.0, 25.0};
	/** Roll-centre height above the ground per axle, m (0 = at the ground: all load transfer through the springs). */
	TArray<double> RollCentreHeightMByAxle = {0.0, 0.0};
	/**
	 * The share of each axle's braking force whose pitch moment the links carry [front anti-dive,
	 * rear anti-lift], 0 to 1 (0 = all through the springs).
	 */
	TArray<double> AntiDiveFractionByAxle = {0.0, 0.0};
	/** The same under drive [front anti-lift, rear anti-squat], 0 to 1. */
	TArray<double> AntiSquatFractionByAxle = {0.0, 0.0};
	/** The race cars' own three (4.4, osds.Vehicle.RaceLinks); each is used in place of the one above when the file has it. */
	TArray<double> RaceRollCentreHeightMByAxle;
	TArray<double> RaceAntiDiveFractionByAxle;
	TArray<double> RaceAntiSquatFractionByAxle;
	/** One beam joins the rear wheels (osds.Vehicle.SolidAxle). */
	bool bSolidRearAxle = false;
	/** Toe change with suspension compression from static [front, rear], deg per m (+ toe-in in bump). */
	TArray<double> BumpSteerDegPerMByAxle = {0.0, 0.0};
	double CasterAngleDeg = 6.0;
	double ToeAngleDegPerWheel = 0.15;
	double UnsprungMassKgPerCorner = 23.0;
	TArray<FString> DamperModeByAxle = {TEXT("ratio"), TEXT("dyno")};
	TArray<double> DamperReboundCriticalFractionByAxle = {0.56, 0.56};
	TArray<double> DamperCompressionCriticalFractionByAxle = {0.33, 0.33};
	TArray<double> DamperKneeSpeedMPerSecondByAxle = {0.12, 0.12};
	TArray<double> DamperKneeSlopeByAxle = {0.48, 0.48};
	TArray<TArray<FOsdsDamperDynoPoint>> DamperDynoByAxle = {
		{},
		{{0.0, 0.0, 0.0}, {1.0, 42.0, 73.0}, {1.1, 45.0, 80.0},
		 {2.0, 56.0, 127.0}, {3.0, 66.0, 146.0}, {4.0, 72.0, 160.0},
		 {6.0, 87.0, 183.0}, {8.0, 100.0, 206.0}, {9.98, 112.0, 224.0}}
	};

	// Published/calibration targets retain their original units.
	double TargetZeroToSixtySeconds = 7.97;
	/** False: the three targets are estimates (no instrumented test of such a car is published), so meeting them proves nothing. */
	bool bTargetsMeasured = true;
	/** The 0-60 target is a magazine time with a 1 ft rollout (Car and Driver, Motor Trend): compare the bench's rollout time. */
	bool bTargetZeroToSixtyWithRollout = false;
	/** The published 0-60 was driven feeding the throttle in to hold the driven tyres near their peak slip
	 *  (a car without traction control that can spin its tyres to 60 mph): the bench drives it that way. */
	bool bTargetZeroToSixtyThrottleFeed = false;
	double TargetSeventyToZeroFeet = 173.0;
	double TargetSkidpadG = 0.89;

	// Source evidence is retained as a nested object and as the original text.
	FString CalibrationOpen;
	FString SourcesEstimates;
	/** Unreal calibration overlay applied on top of the canonical file (Content/Vehicle/Calibration). */
	FString CalibrationOverlayPath;
	FString CalibrationOverlayChanges;
	FString CalibrationOverlayNote;
	TSharedPtr<FJsonObject> SourceAnnotations;
	TSharedPtr<FJsonObject> ModelRigOptions;
	TSharedPtr<FJsonObject> OriginalDocument;
	FString OriginalJson;

	double TireFreeRadiusM() const;
	/** The mass on the wheels at the start (kg): MassKg with the start fuel in place of the fuel it counts. */
	double StartMassKg() const;
	bool IsDrivenWheel(int32 WheelIndex) const;
};
