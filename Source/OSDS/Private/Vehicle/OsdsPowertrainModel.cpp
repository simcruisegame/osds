// Copyright OSDS contributors. All Rights Reserved.

#include "Vehicle/OsdsVehicleDynamics.h"
#include "Vehicle/OsdsDifferential.h"

#include "HAL/IConsoleManager.h"
#include "Math/UnrealMathUtility.h"

// On by default: at full pedal and on a closed pedal it changes nothing, so only the hunting at part pedal goes.
static TAutoConsoleVariable<int32> CVarSteadyShifts(TEXT("osds.Vehicle.SteadyShifts"), 1,
	TEXT("The automatic changes down on part pedal only when the pedal is held, one gear a second, and into a gear that a small lift does not undo. 0: as in 4.2."));

namespace OsdsDynamics
{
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
