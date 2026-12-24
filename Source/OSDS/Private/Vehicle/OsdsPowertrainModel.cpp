// Copyright OSDS contributors. All Rights Reserved.

#include "Vehicle/OsdsVehicleDynamics.h"
#include "Vehicle/OsdsDifferential.h"

#include "HAL/IConsoleManager.h"
#include "Math/UnrealMathUtility.h"

// On by default: at full pedal and on a closed pedal it changes nothing, so only the hunting at part pedal goes.
static TAutoConsoleVariable<int32> CVarSteadyShifts(TEXT("osds.Vehicle.SteadyShifts"), 1,
	TEXT("The automatic changes down on part pedal only when the pedal is held, one gear a second, and into a gear that a small lift does not undo. 0: as in 4.2."));

static TAutoConsoleVariable<int32> CVarEngineBrakeLosses(TEXT("osds.Vehicle.EngineBrakeLosses"), 1,
	TEXT("The driveline's losses add to engine braking instead of taking from it. 0: as in 4.3."));
// Off for 4.4: with it on the open-wheel car missed its lap goal at COTA by 0.2 % more (0.23 s slower), and the robot in the
// newer stock car put a wheel 2.1 m off the track (OSDS.Vehicle.RobotLap, 2026-12-22). Turn it on once the driver allows for it.
static TAutoConsoleVariable<int32> CVarRollingByLoad(TEXT("osds.Vehicle.RollingByLoad"), 0,
	TEXT("Rolling resistance follows the load on each tyre, so downforce and banking add to it and a lifted wheel has none. 0: the car's weight only, as in 4.3."));
static TAutoConsoleVariable<int32> CVarRoadLoad(TEXT("osds.Vehicle.RoadLoad"), 1,
	TEXT("Cars with road_load_crr or road_load_n_per_mps in their file roll as their maker certified. 0: rolling_resistance only, as in 4.3."));
static TAutoConsoleVariable<int32> CVarBodyAir(TEXT("osds.Vehicle.BodyAir"), 1,
	TEXT("Race cars: the drag pulls at its own height (drag_height_m) and a car that slides sideways is pushed by the air on its flank (side_area_m2). 0: drag at the centre of mass and no side push, as in 4.3."));
static TAutoConsoleVariable<int32> CVarSolidAxle(TEXT("osds.Vehicle.SolidAxle"), 1,
	TEXT("Cars with solid_rear_axle: both rear tyres lean with the axle, not with the body, and the propeller shaft's torque takes load off the right rear. 0: two free wheels, as in 4.3."));
static TAutoConsoleVariable<int32> CVarRaceLinks(TEXT("osds.Vehicle.RaceLinks"), 1,
	TEXT("Race cars: roll centres (race_roll_centre_m) and the pitch their links carry (race_anti_dive, race_anti_squat). 0: all of it through the springs, as in 4.3."));
static TAutoConsoleVariable<int32> CVarAxleTyres(TEXT("osds.Vehicle.AxleTyres"), 1,
	TEXT("Cars with tire_width_by_axle_m: front and rear tyres of their own width on the road and in the heat sums. 0: one width for all four, as in 4.3."));
static TAutoConsoleVariable<int32> CVarLaunchFoot(TEXT("osds.Vehicle.LaunchFoot"), 1,
	TEXT("Cars with launch_foot: from a standstill at full pedal the throttle is fed in as a race driver does, near the tyres' best slip. A lift hands the pedal back. 0: the pedal as it is, as in 4.3."));
static TAutoConsoleVariable<int32> CVarRaceBrakes(TEXT("osds.Vehicle.RaceBrakes"), 2,
	TEXT("2 (default): a race car without ABS has at least as much of its brake torque at the front as its weight there at the tyres' limit (weight split, centre of mass height, wheelbase), so that its rear tyres never lock first. 1: only the cars with race_brake_front_share, as in 4.4. Read when a car is loaded: change it, then pick the car again. 0: the file's brake_front_nm and brake_rear_nm, as in 4.3."));
static TAutoConsoleVariable<int32> CVarSideDraft(TEXT("osds.Race.SideDraft"), 1,
	TEXT("A car with its nose beside another's rear quarter slows that car and pulls at it (side draft). 0: cars side by side do nothing to each other's air, as in 4.3."));

namespace OsdsDynamics
{
	bool EngineBrakeLossesOn()
	{
		return CVarEngineBrakeLosses.GetValueOnAnyThread() != 0;
	}

	bool RollingByLoadOn()
	{
		return CVarRollingByLoad.GetValueOnAnyThread() != 0;
	}

	bool RoadLoadOn()
	{
		return CVarRoadLoad.GetValueOnAnyThread() != 0;
	}

	bool BodyAirOn()
	{
		return CVarBodyAir.GetValueOnAnyThread() != 0;
	}

	bool SolidAxleOn()
	{
		return CVarSolidAxle.GetValueOnAnyThread() != 0;
	}

	bool RaceLinksOn()
	{
		return CVarRaceLinks.GetValueOnAnyThread() != 0;
	}

	bool LaunchFootOn()
	{
		return CVarLaunchFoot.GetValueOnAnyThread() != 0;
	}

	/** Brake share kept over the load's, for the bumps and the curb inside a bend (estimate). */
	constexpr double RaceBrakeMargin = 0.02;

	void UseRaceBrakes(FOsdsCarDefinition& Car)
	{
		const int32 How = CVarRaceBrakes.GetValueOnAnyThread();
		const double Both = Car.FrontBrakeTorqueNm + Car.RearBrakeTorqueNm;
		if (How == 0 || Both <= 0.0) return;
		double Front = Car.RaceBrakeFrontShare;
		if (How > 1 && !Car.bAbsEnabled && Car.RaceAntiDiveFractionByAxle.Num() > 0)
		{
			// The load on the front tyres at a stop of a g: weight share + a h / L. Brakes with less there lock the rear tyres first, which
			// turns the car round; more only runs it wide. The 4.4 shares were right for a stop of 1.1 to 1.4 g and left nothing for a bend.
			const double AtLimit = Car.FrontWeightFraction + Car.MaximumFrictionCoefficient * Car.CenterOfGravityHeightM / FMath::Max(Car.WheelbaseM, 1.0) + RaceBrakeMargin;
			Front = FMath::Clamp(FMath::Max3(Front, AtLimit, Car.FrontBrakeTorqueNm / Both), 0.4, 0.9);
		}
		if (Front <= 0.0) return;
		Car.FrontBrakeTorqueNm = Both * Front;
		Car.RearBrakeTorqueNm = Both - Car.FrontBrakeTorqueNm;
	}

	double SideDraftNow(double Sum)
	{
		return CVarSideDraft.GetValueOnAnyThread() != 0 ? FMath::Clamp(Sum, -1.0, 1.0) : 0.0;
	}

	double TyreWidthM(const FOsdsCarDefinition& Car, int32 Axle)
	{
		return Car.TireWidthMByAxle.IsValidIndex(Axle) && CVarAxleTyres.GetValueOnAnyThread() != 0 ? Car.TireWidthMByAxle[Axle] : Car.TireSectionWidthM;
	}

	double DrivelineGain(const FOsdsCarDefinition& Car, bool bOverrun)
	{
		// A certified road load is a coastdown in neutral, so it holds the gears' and bearings' spin losses already.
		// driveline_efficiency holds them too, about half of its loss (estimate), so on these cars only the other half is taken here.
		const double Efficiency = Car.RoadLoadNPerMps > 0.0 && RoadLoadOn()
			? 1.0 - 0.5 * (1.0 - Car.DrivelineEfficiencyFraction) : Car.DrivelineEfficiencyFraction;
		return bOverrun && EngineBrakeLossesOn() ? 1.0 / Efficiency : Efficiency;
	}

	double RollingCoefficient(const FOsdsCarDefinition& Car)
	{
		return Car.RoadLoadRollingCoefficient > 0.0 && RoadLoadOn() ? Car.RoadLoadRollingCoefficient : Car.RollingResistanceCoefficient;
	}

	double SpeedDragN(const FOsdsCarDefinition& Car, double SpeedMps)
	{
		return Car.RoadLoadNPerMps > 0.0 && RoadLoadOn() ? Car.RoadLoadNPerMps * FMath::Abs(SpeedMps) : 0.0;
	}

	bool SteadyShiftsOn()
	{
		return CVarSteadyShifts.GetValueOnAnyThread() != 0;
	}

	double StepHeldPedal(double HeldPedal, double Pedal, double DeltaTimeS)
	{
		if (Pedal <= HeldPedal || Pedal >= KickdownPedal || !SteadyShiftsOn())
		{
			return Pedal;
		}
		return HeldPedal + (Pedal - HeldPedal) * FMath::Clamp(DeltaTimeS / HeldPedalTimeS, 0.0, 1.0);
	}

	bool IsShiftTooSoon(const FOsdsCarDefinition& Car, int32 Direction, int32 LastDirection, double SinceShiftS,
		double RoadRpm, double Pedal, bool bAtLimit)
	{
		// No change back the other way within 2 s of the last one (the Dragon's D5-D4-D2-D4 and
		// 1-2-1-2 hunting as the pedal moved), unless the engine is at its limiter.
		if (Direction == -LastDirection && SinceShiftS < 2.0 && !bAtLimit)
		{
			return true;
		}
		// One gear at a time on the way up: no second upshift within 0.7 s of the last, unless the engine
		// is at its limiter (the Corvette went from 1st straight to 3rd on a hard launch, its spinning
		// rears reading over 2nd's upshift point as soon as the first change ended).
		if (Direction > 0)
		{
			return LastDirection > 0 && SinceShiftS < 0.7 && !(bAtLimit && SinceShiftS >= 0.4);
		}
		// On the way down one gear a second, unless the driver floors it or the engine lugs (braking to a stop).
		return SteadyShiftsOn() && Pedal < KickdownPedal && SinceShiftS < PartPedalDownshiftGapS &&
			RoadRpm >= GetAutomaticShiftPoints(Car, 0.0).DownshiftRpm;
	}

	FShiftPoints GetAutomaticShiftPoints(const FOsdsCarDefinition& Car, double PedalFraction)
	{
		const double FullUp = Car.AutomaticUpshiftSpeedRpm;
		const double LightUp = Car.AutomaticLightUpshiftSpeedRpm > 0.0
			? Car.AutomaticLightUpshiftSpeedRpm
			: FMath::Min(FullUp, FMath::Max(Car.IdleSpeedRpm * 2.5, FullUp * 0.36));
		const double MidDown = Car.AutomaticDownshiftSpeedRpm;
		const double LightDown = Car.AutomaticLightDownshiftSpeedRpm > 0.0
			? Car.AutomaticLightDownshiftSpeedRpm
			: FMath::Min(MidDown, FMath::Max(Car.IdleSpeedRpm * 1.5, FullUp * 0.19));
		const double Kickdown = Car.AutomaticKickdownSpeedRpm > 0.0 ? Car.AutomaticKickdownSpeedRpm : FMath::Max(MidDown, FullUp * 0.62);

		// The first 8 % of travel is slack; the map then rises a little faster
		// than linearly, so half throttle still changes up well short of the redline.
		const double Pedal = FMath::Clamp(PedalFraction, 0.0, 1.0);
		const double Demand = FMath::Pow(FMath::Clamp((Pedal - 0.08) / 0.84, 0.0, 1.0), 1.4);

		FShiftPoints Points;
		Points.UpshiftRpm = FMath::Lerp(LightUp, FullUp, Demand);
		Points.DownshiftRpm = Demand < 0.5
			? FMath::Lerp(LightDown, MidDown, Demand / 0.5)
			: FMath::Lerp(MidDown, Kickdown, (Demand - 0.5) / 0.5);
		return Points;
	}

	int32 SelectAutomaticGear(const FOsdsCarDefinition& Car, int32 Gear, double EngineRpm,
		double WheelEngineOmegaRadPerSecond, double PedalFraction, bool bBraking, double LateralG, double HeldPedalFraction)
	{
		const TArray<double>& Ratios = Car.ForwardGearRatios;
		if (!Ratios.IsValidIndex(Gear) || Ratios[Gear] <= 0.0)
		{
			return Gear;
		}
		constexpr double RpmPerRadPerSecond = 60.0 / UE_DOUBLE_TWO_PI;
		FShiftPoints Points = GetAutomaticShiftPoints(Car, PedalFraction);
		// The most the engine may turn after a change down.
		double LandingRpm = Points.UpshiftRpm * 0.92;
		if (PedalFraction < KickdownPedal && SteadyShiftsOn())
		{
			// Part pedal: the lower gear must still be wanted after a small lift. A stock car went from 4th at
			// 57 mph to 1st at 7900 rpm in 1.3 s, then 3-2-1 at a steady 47 mph, as the pedal moved.
			const double Held = HeldPedalFraction >= 0.0 ? HeldPedalFraction : PedalFraction;
			Points.DownshiftRpm = GetAutomaticShiftPoints(Car, Held).DownshiftRpm;
			LandingRpm = GetAutomaticShiftPoints(Car, Held - PedalHysteresis).UpshiftRpm * 0.92;
		}
		if (FMath::Abs(LateralG) > 0.3)
		{
			// Corner hold: only the limits move it.
			Points.UpshiftRpm = FMath::Max(Points.UpshiftRpm, FMath::Min(Car.AutomaticUpshiftSpeedRpm, Car.FuelCutSpeedRpm * 0.97));
			Points.DownshiftRpm = FMath::Min(Points.DownshiftRpm, GetAutomaticShiftPoints(Car, 0.0).DownshiftRpm);
			LandingRpm = Points.UpshiftRpm * 0.92;
		}
		const double WheelRpm = FMath::Abs(WheelEngineOmegaRadPerSecond) * RpmPerRadPerSecond;
		// The road speed must carry the engine nearly to the shift point (no
		// change on a slipping launch), scaled from the car's full-throttle guard.
		const double UpshiftGuardRpm = Car.AutomaticUpshiftMinimumEngineSpeedRadPerSecond * RpmPerRadPerSecond *
			Points.UpshiftRpm / FMath::Max(Car.AutomaticUpshiftSpeedRpm, 1.0);
		if (!bBraking && Gear < Ratios.Num() - 1 && EngineRpm > Points.UpshiftRpm && WheelRpm > UpshiftGuardRpm)
		{
			return Gear + 1;
		}
		if (Gear > 0 && EngineRpm < Points.DownshiftRpm &&
			WheelRpm * Ratios[Gear - 1] / Ratios[Gear] < LandingRpm)
		{
			return Gear - 1;
		}
		return Gear;
	}

	double SampleEngineTorqueNm(const FOsdsCarDefinition& Car, double EngineSpeedRpm)
	{
		const TArray<FOsdsTorqueCurvePoint>& Curve = Car.EngineTorqueCurve;
		for (int32 Index = 1; Index < Curve.Num(); ++Index)
		{
			if (EngineSpeedRpm <= Curve[Index].EngineSpeedRpm)
			{
				const FOsdsTorqueCurvePoint& Lower = Curve[Index - 1];
				const FOsdsTorqueCurvePoint& Upper = Curve[Index];
				const double Range = Upper.EngineSpeedRpm - Lower.EngineSpeedRpm;
				const double Alpha = Range > UE_DOUBLE_SMALL_NUMBER
					? FMath::Clamp((EngineSpeedRpm - Lower.EngineSpeedRpm) / Range, 0.0, 1.0)
					: 0.0;
				return FMath::Lerp(Lower.EngineTorqueNm, Upper.EngineTorqueNm, Alpha) * Car.EngineTorqueScale;
			}
		}
		return Car.TorquePastCurveNm * Car.EngineTorqueScale;
	}

	double PeakEngineTorqueNm(const FOsdsCarDefinition& Car)
	{
		double Peak = 0.0;
		for (const FOsdsTorqueCurvePoint& Point : Car.EngineTorqueCurve)
		{
			Peak = FMath::Max(Peak, Point.EngineTorqueNm);
		}
		return FMath::Max(Peak * Car.EngineTorqueScale, 1.0);
	}

	void SplitDriveTorqueToWheels(
		const FOsdsCarDefinition& Car,
		double AxleTorqueNm,
		const double WheelAngularSpeedsRadPerSecond[4],
		double DeltaTimeS,
		bool bIsDriveTorque,
		double OutWheelTorquesNm[4])
	{
		if (WheelAngularSpeedsRadPerSecond == nullptr)
		{
			for (int32 Index = 0; Index < 4; ++Index)
			{
				OutWheelTorquesNm[Index] = 0.0;
			}
			return;
		}
		FOsdsDifferential Differential;
		Differential.Configure(Car);
		FOsdsDifferentialInput Input;
		Input.AxleTorqueNm = AxleTorqueNm;
		for (int32 Index = 0; Index < 4; ++Index)
		{
			Input.WheelOmegaRadPerSecond[Index] = WheelAngularSpeedsRadPerSecond[Index];
		}
		Input.DeltaTimeS = DeltaTimeS;
		Input.bDrive = bIsDriveTorque;
		FOsdsDifferentialOutput Output;
		Differential.Step(Input, Output);
		for (int32 Index = 0; Index < 4; ++Index)
		{
			OutWheelTorquesNm[Index] = Output.WheelTorqueNm[Index];
		}
	}

	TArray<double> SplitDriveTorqueToWheels(
		const FOsdsCarDefinition& Car,
		double AxleTorqueNm,
		const double WheelAngularSpeedsRadPerSecond[4],
		double DeltaTimeS,
		bool bIsDriveTorque)
	{
		double Torques[4];
		SplitDriveTorqueToWheels(Car, AxleTorqueNm, WheelAngularSpeedsRadPerSecond, DeltaTimeS, bIsDriveTorque, Torques);
		return TArray<double>(Torques, 4);
	}
}
