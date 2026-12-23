// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Vehicle/CarDefinition.h"

/** Per-contact inputs to the SI-unit tire model. Wheel torques are applied
 *  before tire forces, matching the existing Godot simulation's integration. */
struct FOsdsTireContactInput
{
	double NormalLoadN = 0.0;
	double ForwardSpeedMps = 0.0;
	double LateralSpeedMps = 0.0;
	double WheelAngularSpeedRadPerSecond = 0.0;
	double DriveTorqueNm = 0.0;
	double BrakeTorqueNm = 0.0;
	double TireRadiusM = 0.0;
	double WheelInertiaKgM2 = 0.0;
	double SurfaceGripMultiplier = 1.0;
	/** Godot's sign: positive leans the wheel top to the car's left. */
	double CamberAngleRad = 0.0;
	double RoadLeanAngleRad = 0.0;
	double DeltaTimeS = 0.0;
};

struct FOsdsTireContactOutput
{
	double LongitudinalForceN = 0.0;
	double LateralForceN = 0.0;
	double EndWheelAngularSpeedRadPerSecond = 0.0;
	double LongitudinalSlipRatio = 0.0;
	double PeakSlipRatio = 0.0;
	double RelaxedSlipAngleRad = 0.0;
	double GripUseFraction = 0.0;
};

/** One wheel-inertia substep of the longitudinal tyre law (Powertrain.gd's
 *  inner loop), after drive and brake torque have been applied to the spin. */
struct FOsdsLongitudinalSubstepInput
{
	double NormalLoadN = 0.0;
	/** Load-sensitive friction coefficient of this contact (surface and axle grip included). */
	double FrictionCoefficient = 0.0;
	double ForwardSpeedMps = 0.0;
	double LateralSpeedMps = 0.0;
	/** Relaxed lateral force from this tick's slip angle (N, + to the wheel's right). */
	double LateralForceN = 0.0;
	/** Wheel speed at the end of the previous substep (sets the slip ratio). */
	double StartAngularSpeedRadPerSecond = 0.0;
	/** Wheel speed after this substep's drive and brake torque. */
	double SpinAfterTorqueRadPerSecond = 0.0;
	double BrakeTorqueNm = 0.0;
	double TireRadiusM = 0.0;
	double WheelInertiaKgM2 = 0.0;
	double SubstepS = 0.0;
	/** TMeasy only: lateral slip tan(relaxed slip angle), + contact sliding to the wheel's right,
	 *  and surface times axle grip. LateralForceN then carries only the camber thrust. */
	double LateralSlip = 0.0;
	double GripScale = 1.0;
	/** The road surface's sliding friction over its peak, against the tyre data's own (OsdsSurfaces; 1: as measured). */
	double SlideScale = 1.0;
};

struct FOsdsLongitudinalSubstepOutput
{
	double LongitudinalForceN = 0.0;
	double LateralForceN = 0.0;
	double EndAngularSpeedRadPerSecond = 0.0;
	/** Slip ratio over max(|v|, 5 m/s), as the slip-ratio curve reads it. */
	double SlipRatio = 0.0;
	/** Slip ratio over max(|v|, 1.5 m/s), as traction control reads it. */
	double TractionControlSlip = 0.0;
	double PeakSlipRatio = 0.0;
	double GripUseFraction = 0.0;
};

/** Deterministic vehicle model helpers. All inputs and outputs use SI units;
 *  conversion to Unreal's centimeter-based force boundary belongs in the
 *  Chaos adapter that consumes these functions (OsdsUnits.h). */
namespace OsdsDynamics
{
	inline constexpr double GravityMps2 = 9.80665;

	/** Godot's smoothstep (equal edges step at the edge). */
	double SmoothStep(double Edge0, double Edge1, double Value);
	/** Godot's move_toward. */
	double MoveToward(double Current, double Target, double MaxDelta);

	double GetWheelSpringRateNPerM(const FOsdsCarDefinition& Car, int32 AxleIndex);
	double GetAntiRollBarRateNPerM(const FOsdsCarDefinition& Car, int32 AxleIndex);
	/**
	 * Engine load (the share of full-throttle torque, 0..1) for an accelerator pedal at an engine
	 * speed. The throttle plate's flow saturates against what the engine draws: at low speed a
	 * small opening already fills the cylinders, at high speed the response is nearly linear.
	 * Load = (1 - e^(-k p)) / (1 - e^(-k)), k = ThrottleProgression x 3000 / rpm (0 = linear).
	 */
	double EngineLoad(const FOsdsCarDefinition& Car, double Pedal, double EngineRpm);
	/** The pedal that gives Load at this engine speed (EngineLoad inverted): for drivers that think in torque. */
	double PedalForLoad(const FOsdsCarDefinition& Car, double Load, double EngineRpm);
	/** The rear brakes' share of the pedal (0..1) after the proportioning valve. */
	double RearBrakePedal(const FOsdsCarDefinition& Car, double Pedal);
	double ComputeSuspensionLoadN(
		const FOsdsCarDefinition& Car,
		int32 AxleIndex,
		double SuspensionTravelM,
		double SuspensionVelocityMps);

	/** Powertrain.gd contact_slip: the slip angle this interval sees through the
	 *  rolling relaxation length, advancing the rolling slip state. */
	double ComputeRelaxedSlipAngleRad(
		const FOsdsCarDefinition& Car,
		double ForwardSpeedMps,
		double LateralSpeedMps,
		double DeltaTimeS,
		double NormalLoadN,
		double& InOutRollingSlipAngleRad);

	/** Load-sensitive peak friction times surface and axle grip. */
	/** Peak grip at a tyre pressure against the pressure it was measured at: MF-Tyre 6.1's pressure term,
	 *  mu x (1 + PPY3 dpi + PPY4 dpi^2), dpi = (p - p0) / p0, with the TNO example tyre's PPY3 -0.1677 and
	 *  PPY4 0.2811 (Besselink, Schmeitz and Pacejka, VSD 48, 2010; one passenger tyre's values). Lower
	 *  pressure, a longer contact patch, a little more grip; held to 0.85-1.10. */
	OSDS_API double TyrePressureGripScale(double Psi, double RefPsi);

	double ComputeFrictionCoefficient(
		const FOsdsCarDefinition& Car,
		int32 AxleIndex,
		double NormalLoadN,
		double SurfaceGripMultiplier);

	/** Saturating slip-angle curve plus camber thrust. InclinationRad is the
	 *  wheel's lean relative to the road, positive with the top toward the
	 *  wheel's right; the force is positive toward the wheel's right. */
	double ComputeLateralForceN(
		const FOsdsCarDefinition& Car,
		double NormalLoadN,
		double FrictionCoefficient,
		double SlipAngleRad,
		double InclinationRad,
		double ForwardSpeedMps);

	/** One TMeasy direction at a load: initial stiffness (N per unit slip), peak force and
	 *  slip, full-slide force and slip. */
	struct FTmeasyCurve
	{
		double Stiffness = 0.0;
		double PeakForce = 0.0;
		double PeakSlip = 0.1;
		double SlideForce = 0.0;
		double SlideSlip = 0.5;
	};

	bool UsesTmeasy(const FOsdsCarDefinition& Car);

	/** The car's TMeasy curves at this load (interpolated between the nominal load and
	 *  twice it as Chrono's ChTMeasyTire does: forces quadratically, slips linearly), the
	 *  forces and slips scaled by GripScale. */
	void GetTmeasyCurves(const FOsdsCarDefinition& Car, double NormalLoadN, double GripScale,
		FTmeasyCurve& OutX, FTmeasyCurve& OutY, double SlideScale = 1.0);

	/** Contact patch length (m) of a tyre under this load: 2 sqrt(R d), d = load / vertical stiffness. */
	double ContactPatchLengthM(const FOsdsCarDefinition& Car, double NormalLoadN);

	/** Pneumatic trail (m, + behind the contact centre) at this load and lateral slip tan(alpha):
	 *  TMeasy's lever over the patch length, falling through zero past the peak (Chrono AlignmentTorque). */
	double TmeasyPneumaticTrailM(const FOsdsCarDefinition& Car, double NormalLoadN, double LateralSlip);

	/** TMeasy's force over combined slip s along one curve (Rill; Chrono tmxy_combined). */
	double TmeasyForce(double Slip, const FTmeasyCurve& Curve);

	/** Combined TMeasy force F along the slip direction (SlipX, SlipY), and the secant F/s. */
	double TmeasyCombined(const FOsdsCarDefinition& Car, double NormalLoadN, double GripScale,
		double SlipX, double SlipY, double& OutSecantPerSlip, double& OutPeakSlipX, double SlideScale = 1.0);

	FOsdsLongitudinalSubstepOutput SolveLongitudinalSubstep(
		const FOsdsCarDefinition& Car,
		const FOsdsLongitudinalSubstepInput& Input);

	/** One complete contact evaluation (relaxation + one longitudinal substep). */
	FOsdsTireContactOutput SolveTireContact(
		const FOsdsCarDefinition& Car,
		int32 AxleIndex,
		const FOsdsTireContactInput& Input,
		double& InOutRollingSlipAngleRad);

	/** Engine speeds at which the automatic changes gear for one pedal position. */
	struct FShiftPoints
	{
		double UpshiftRpm = 0.0;
		double DownshiftRpm = 0.0;
	};

	/**
	 * The automatic's shift map, as a real transmission controller's: a light
	 * pedal changes up early (about 2400 rpm in the roadster) and lets the
	 * engine lug down before changing down; a deeper pedal holds each gear
	 * longer; the floor runs to upshift_rpm and kicks down a gear whenever the
	 * lower gear fits under it. PedalFraction is 0..1.
	 */
	FShiftPoints GetAutomaticShiftPoints(const FOsdsCarDefinition& Car, double PedalFraction);

	/**
	 * The gear the automatic wants next (0-based). WheelEngineOmega is the
	 * engine speed the driven wheels imply in the current gear, so a slipping
	 * launch or a locked wheel never triggers a change; no upshift while braking.
	 * The downshift must land below 92 % of the upshift point. Below KickdownPedal (osds.Vehicle.SteadyShifts)
	 * that is the point for a pedal PedalHysteresis lighter, and the wish to change down reads HeldPedalFraction
	 * (StepHeldPedal; below 0: the pedal itself), so a pedal that moves a little never hunts.
	 * LateralG holds the gear through a corner, as real controllers do (a shift's
	 * torque step mid-corner unsettles the car): above 0.3 g it changes only to
	 * save the engine from the fuel cut or from lugging below the light-pedal point.
	 */
	int32 SelectAutomaticGear(const FOsdsCarDefinition& Car, int32 Gear, double EngineRpm,
		double WheelEngineOmegaRadPerSecond, double PedalFraction, bool bBraking, double LateralG = 0.0, double HeldPedalFraction = -1.0);

	/** At or past this pedal the driver floors it: kickdown at once, as many gears as fit (estimate). */
	inline constexpr double KickdownPedal = 0.95;
	/** After a part-pedal change down the pedal can come back this far before the box changes up again (estimate). */
	inline constexpr double PedalHysteresis = 0.2;
	/** How soon a deeper part pedal counts for a change down (time constant, s; estimate). */
	inline constexpr double HeldPedalTimeS = 0.4;
	/** The least time between a change and a part-pedal change down (s; estimate). */
	inline constexpr double PartPedalDownshiftGapS = 1.0;

	/** osds.Vehicle.SteadyShifts. */
	bool SteadyShiftsOn();

	/** osds.Vehicle.EngineBrakeLosses: when the wheels turn the engine, the driveline's losses slow the car too. */
	bool EngineBrakeLossesOn();
	/** osds.Vehicle.RollingByLoad: each tyre rolls against the load on it, downforce included. */
	bool RollingByLoadOn();
	/** osds.Vehicle.RoadLoad: the rolling and speed terms fitted to a maker's certified road load, on the cars that have them. */
	bool RoadLoadOn();
	/** osds.Vehicle.BodyAir: the race cars' drag at its own height and the air's push on a sliding car's flank. */
	bool BodyAirOn();
	/** osds.Vehicle.SolidAxle: a solid rear axle's lean and its propeller shaft's torque reaction. */
	bool SolidAxleOn();
	/** osds.Vehicle.RaceLinks: the race cars' roll centres and anti-dive and anti-squat links. */
	bool RaceLinksOn();
	/** osds.Vehicle.LaunchFoot: a race driver's throttle foot off the line, on the cars that have launch_foot. */
	bool LaunchFootOn();
	/** osds.Vehicle.RaceBrakes: shares a car's brake torque out by its race_brake_front_share. Once, as the car is loaded. */
	OSDS_API void UseRaceBrakes(FOsdsCarDefinition& Car);
	/** osds.Race.SideDraft: the side draft of all cars beside this one, -1 to 1 (OsdsSlipstream::SideDraft); 0 when it is off. */
	OSDS_API double SideDraftNow(double Sum);
	/** Tyre width on an axle (0 front, 1 rear), m (osds.Vehicle.AxleTyres). */
	double TyreWidthM(const FOsdsCarDefinition& Car, int32 Axle);

	/**
	 * The axle's torque for a torque at the gearbox (times the ratio). The driveline always loses: driving, the axle gets
	 * the efficiency's share; on the overrun it takes 1 / efficiency of the engine's drag to turn the engine.
	 */
	double DrivelineGain(const FOsdsCarDefinition& Car, bool bOverrun);
	/** Rolling resistance coefficient of the tyres on dense asphalt. */
	double RollingCoefficient(const FOsdsCarDefinition& Car);
	/** The part of the road load that grows with speed (N at SpeedMps): tyres, bearings, dragging pads and gears. */
	double SpeedDragN(const FOsdsCarDefinition& Car, double SpeedMps);

	/** The pedal as the change down reads it, one step on: a lift or the floor counts at once, a deeper part pedal once held. */
	double StepHeldPedal(double HeldPedal, double Pedal, double DeltaTimeS);

	/** Whether a change in Direction (+1, -1) comes too soon after the last one (LastDirection, SinceShiftS ago). */
	bool IsShiftTooSoon(const FOsdsCarDefinition& Car, int32 Direction, int32 LastDirection, double SinceShiftS,
		double RoadRpm, double Pedal, bool bAtLimit);

	/** Full-load crank torque from the car's curve (N·m). */
	double SampleEngineTorqueNm(const FOsdsCarDefinition& Car, double EngineSpeedRpm);

	/**
	 * The largest full-load crank torque on the car's curve (N m, at least 1). A turbo car's curve is
	 * the engine at full boost, so this is its peak with boost. The engine sound's load is the torque
	 * the engine makes now against this, so every car reaches full sound load at its own full torque.
	 */
	double PeakEngineTorqueNm(const FOsdsCarDefinition& Car);

	void SplitDriveTorqueToWheels(
		const FOsdsCarDefinition& Car,
		double AxleTorqueNm,
		const double WheelAngularSpeedsRadPerSecond[4],
		double DeltaTimeS,
		bool bIsDriveTorque,
		double OutWheelTorquesNm[4]);

	TArray<double> SplitDriveTorqueToWheels(
		const FOsdsCarDefinition& Car,
		double AxleTorqueNm,
		const double WheelAngularSpeedsRadPerSecond[4],
		double DeltaTimeS,
		bool bIsDriveTorque);
}
