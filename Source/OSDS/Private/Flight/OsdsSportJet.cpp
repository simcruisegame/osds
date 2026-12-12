// Copyright OSDS contributors. All Rights Reserved.

#include "Flight/OsdsSportJet.h"

namespace
{
	constexpr double MassKg = 4900.0;
	constexpr double WingAreaM2 = 29.0;
	/** Two small turbofans, 12 kN (2,700 lbf) each at sea level and rest. */
	constexpr double MaxThrustN = 24000.0;
	constexpr double SeaLevelDensity = 1.225;
	constexpr double GravityMps2 = 9.80665;
	constexpr double RotationSpeedMps = 43.0;
}

double FOsdsSportJet::WeightN() const
{
	return MassKg * GravityMps2;
}

FOsdsJetStep FOsdsSportJet::Step(const FOsdsJetControls& Controls, bool bOnRunway, double AirDensityKgM3, const FVector& WindMps, double Dt)
{
	const FVector Air = VelocityMps - WindMps;
	const FVector LocalAir = Attitude.UnrotateVector(Air);
	const double Alpha = FMath::Atan2(-LocalAir.Z, FMath::Max(LocalAir.X, 1.0));
	const double Beta = FMath::Atan2(LocalAir.Y, FMath::Max(LocalAir.X, 1.0));
	const double Airspeed = Air.Size();
	const double AirAuthority = FMath::Clamp(Airspeed / 70.0, 0.0, 1.0);
	const double PitchAuthority = bOnRunway ? FMath::GetMappedRangeValueClamped(
		FVector2D(RotationSpeedMps - 5.0, RotationSpeedMps + 12.0), FVector2D(0.0, 1.0), LocalAir.X) : AirAuthority;

	const double PitchRate = 28.0 * Controls.Pitch * PitchAuthority - 0.52 * FMath::RadiansToDegrees(Alpha) * AirAuthority;
	const double RollRate = bOnRunway ? 0.0 : 95.0 * Controls.Roll * AirAuthority;
	const double YawRate = bOnRunway
		? 35.0 * Controls.Yaw / (1.0 + VelocityMps.Size() / 8.0)
		: (26.0 * Controls.Yaw + 0.8 * FMath::RadiansToDegrees(Beta)) * AirAuthority;
	Attitude = (Attitude * FRotator(PitchRate * Dt, YawRate * Dt, RollRate * Dt).Quaternion()).GetNormalized();

	// Linear lift near trim, then a smooth transition to much lower lift and higher drag in the stall.
	const double StallAngle = FMath::GetMappedRangeValueClamped(FVector2D(14.0, 31.0), FVector2D(0.0, 1.0),
		FMath::Abs(FMath::RadiansToDegrees(Alpha)));
	const double Stall = StallAngle * StallAngle * (3.0 - 2.0 * StallAngle);
	const double AttachedLift = FMath::Clamp(0.20 + 5.4 * Alpha, -1.25, 1.48);
	const double LiftCoefficient = FMath::Lerp(AttachedLift, FMath::Sign(Alpha) * 0.30, Stall);
	const double PressureArea = 0.5 * FMath::Max(AirDensityKgM3, 0.0) * Airspeed * Airspeed * WingAreaM2;
	const double ForwardFlow = FMath::Clamp(LocalAir.X / 15.0, 0.0, 1.0);
	const double Lift = PressureArea * LiftCoefficient * ForwardFlow;
	// Wave drag above the critical Mach number (0.72): the drag rise that limits cruise to about Mach 0.78.
	const double Mach = Airspeed / FMath::Max(SpeedOfSoundMps, 1.0);
	const double Wave = Mach > 0.72 ? 20.0 * FMath::Pow(Mach - 0.72, 4.0) + 0.9 * FMath::Square(FMath::Max(Mach - 0.80, 0.0)) : 0.0;
	const double Drag = PressureArea * (0.027 + 0.066 * FMath::Square(LiftCoefficient) + 0.33 * Stall + 0.35 * FMath::Square(Beta) + Wave + 0.014 * FMath::Clamp(Controls.GearDown, 0.0, 1.0));

	const FVector AirDirection = Air.GetSafeNormal();
	const FVector Up = Attitude.GetUpVector();
	const FVector LiftDirection = (Up - AirDirection * Up.Dot(AirDirection)).GetSafeNormal();
	const FVector Forward = Attitude.GetForwardVector();
	Engine += (FMath::Clamp(Controls.Throttle, 0.0, 1.0) - Engine) * (1.0 - FMath::Exp(-Dt / 1.15));
	// A turbofan's thrust falls with the air density (about density ratio ^ 0.7) and a little with Mach number.
	const double DensityLapse = FMath::Pow(FMath::Clamp(AirDensityKgM3 / SeaLevelDensity, 0.0, 1.2), 0.7);
	const double Thrust = Engine * MaxThrustN * DensityLapse * FMath::Clamp(1.0 - 0.25 * Mach, 0.6, 1.0);
	FVector Acceleration = (Forward * Thrust + LiftDirection * Lift - AirDirection * Drag) / MassKg;
	Acceleration.Z -= GravityMps2;

	if (bOnRunway && Acceleration.Z <= 0.0)
	{
		VelocityMps.Z = 0.0;
		const FVector Along = Forward.GetSafeNormal2D();
		const double AlongSpeed = FMath::Max(VelocityMps.Dot(Along), 0.0);
		const double BrakeDeceleration = Controls.bBrake ? 4.8 : 0.16;
		const double NewSpeed = FMath::Max(AlongSpeed + (Acceleration.Dot(Along) - BrakeDeceleration) * Dt, 0.0);
		const FVector Sideslip = VelocityMps - Along * VelocityMps.Dot(Along);
		VelocityMps = Along * NewSpeed + Sideslip * FMath::Exp(-4.0 * Dt);
	}
	else
	{
		VelocityMps += Acceleration * Dt;
	}
	FOsdsJetStep Out;
	Out.AirspeedMps = Airspeed;
	Out.LiftN = Lift;
	Out.DragN = Drag;
	Out.AlphaRad = Alpha;
	Out.BetaRad = Beta;
	Out.Stall = Stall;
	Out.Mach = Mach;
	Out.ThrustN = Thrust;
	return Out;
}
