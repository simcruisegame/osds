// Copyright OSDS contributors. All Rights Reserved.

#include "Vehicle/OsdsDifferential.h"

#include "Math/UnrealMathUtility.h"

namespace
{
	/** Torque-sensing limited slip between two wheels (bias 1 = open). */
	TPair<double, double> SplitAxleTorque(
		double AxleTorqueNm,
		double LeftWheelAngularSpeed,
		double RightWheelAngularSpeed,
		double WheelInertiaKgM2,
		double DeltaTimeS,
		bool bIsDriveTorque,
		double BiasRatio)
	{
		const double HalfTorqueNm = AxleTorqueNm * 0.5;
		// The caller passes the drive or the coast bias: a torque-sensing (Torsen) differential biases
		// engine braking as well as drive.
		if (DeltaTimeS <= 0.0 || BiasRatio <= 1.0)
		{
			return TPair<double, double>(HalfTorqueNm, HalfTorqueNm);
		}

		const double TransferLimitNm = FMath::Abs(HalfTorqueNm) * (BiasRatio - 1.0) / (BiasRatio + 1.0);
		const double EqualizingTorqueNm = (RightWheelAngularSpeed - LeftWheelAngularSpeed) *
			WheelInertiaKgM2 / (2.0 * DeltaTimeS);
		const double TransferNm = FMath::Clamp(EqualizingTorqueNm, -TransferLimitNm, TransferLimitNm);
		return TPair<double, double>(HalfTorqueNm + TransferNm, HalfTorqueNm - TransferNm);
	}
}

void FOsdsDifferential::Configure(const FOsdsCarDefinition& Car)
{
	Layout = Car.DrivetrainLayout == TEXT("fwd") ? ELayout::Fwd
		: Car.DrivetrainLayout == TEXT("awd") ? ELayout::Awd : ELayout::Rwd;
	WheelInertiaKgM2 = Car.WheelRotationalInertiaKgM2;
	AwdFrontShare = Car.AwdFrontTorqueShareFraction;
	FrontBias = Car.FrontDifferentialBiasRatio;
	RearBias = Car.RearDifferentialBiasRatio;
	RearCoastBias = Car.RearDifferentialCoastBiasRatio;
	RearActiveLockNm = FMath::Max(Car.RearDifferentialActiveLockNm, 0.0);
	RearTrackOverTireRadius = RearActiveLockNm > 0.0 ? Car.RearTrackM / FMath::Max(Car.TireFreeRadiusM(), 0.01) : 0.0;
	CenterBias = Car.CenterDifferentialBiasRatio;
	Reset();
}

void FOsdsDifferential::Reset()
{
	ActiveLockFraction = 0.0;
}

void FOsdsDifferential::Step(const FOsdsDifferentialInput& Input, FOsdsDifferentialOutput& Output)
{
	for (int32 Index = 0; Index < 4; ++Index)
	{
		Output.WheelTorqueNm[Index] = 0.0;
		Output.WheelBrakeNm[Index] = 0.0;
	}
	const double* W = Input.WheelOmegaRadPerSecond;
	const double AxleTorqueNm = Input.AxleTorqueNm;
	const double DeltaTimeS = Input.DeltaTimeS;
	const bool bIsDriveTorque = Input.bDrive;
	const double I = WheelInertiaKgM2;

	if (Layout == ELayout::Fwd)
	{
		const TPair<double, double> Front = SplitAxleTorque(AxleTorqueNm, W[0], W[1], I, DeltaTimeS, bIsDriveTorque,
			bIsDriveTorque ? FrontBias : 1.0);
		Output.WheelTorqueNm[0] = Front.Key;
		Output.WheelTorqueNm[1] = Front.Value;
		return;
	}

	double RearTorqueNm = AxleTorqueNm;
	if (Layout == ELayout::Awd)
	{
		double FrontTorqueNm = AxleTorqueNm * AwdFrontShare;
		RearTorqueNm = AxleTorqueNm * (1.0 - AwdFrontShare);
		if (bIsDriveTorque && DeltaTimeS > 0.0 && CenterBias > 1.0)
		{
			// Limited-slip centre: torque moves toward the slower axle within the bias.
			const double TransferLimitNm = FMath::Abs(AxleTorqueNm) * 0.5 *
				(CenterBias - 1.0) / (CenterBias + 1.0);
			const double AxleSpeedDifference = (W[2] + W[3] - W[0] - W[1]) * I / DeltaTimeS;
			const double TransferNm = FMath::Clamp(AxleSpeedDifference, -TransferLimitNm, TransferLimitNm);
			FrontTorqueNm += TransferNm;
			RearTorqueNm -= TransferNm;
		}

		const TPair<double, double> Front = SplitAxleTorque(FrontTorqueNm, W[0], W[1], I, DeltaTimeS, bIsDriveTorque,
			bIsDriveTorque ? FrontBias : 1.0);
		Output.WheelTorqueNm[0] = Front.Key;
		Output.WheelTorqueNm[1] = Front.Value;
	}

	if (RearActiveLockNm > 0.0 && DeltaTimeS > 0.0)
	{
		// A right turn naturally makes the right wheel slower. The clutch only reacts to
		// excess speed difference when its friction could reduce that difference.
		const double WheelDelta = W[3] - W[2];
		const double ExcessDelta = WheelDelta + Input.Vehicle.YawRateRadPerSecond * RearTrackOverTireRadius;
		const bool bCanCorrectSlip = bIsDriveTorque && WheelDelta * ExcessDelta > 0.0;
		// The response curve and time constants are estimates. Chevrolet publishes the hardware limit.
		const double Target = bCanCorrectSlip ?
			FMath::Clamp((FMath::Abs(ExcessDelta) - 1.5) / 18.0, 0.0, 1.0) * FMath::Clamp(Input.Vehicle.Throttle, 0.0, 1.0) : 0.0;
		const double TimeConstantS = Target > ActiveLockFraction ? 0.08 : 0.04;
		ActiveLockFraction = FMath::Lerp(ActiveLockFraction, Target, 1.0 - FMath::Exp(-DeltaTimeS / TimeConstantS));
		if (bIsDriveTorque)
		{
			// Keep the garage's power-lock setting as the axle torque-transfer ceiling.
			const double Bias = FMath::Max(RearBias, 1.0);
			const double PowerLimitNm = 0.5 * FMath::Abs(RearTorqueNm) * (Bias - 1.0) / (Bias + 1.0);
			const double LimitNm = FMath::Min(RearActiveLockNm * ActiveLockFraction, PowerLimitNm);
			const double TransferNm = bCanCorrectSlip ? FMath::Clamp(ExcessDelta * I / (2.0 * DeltaTimeS), -LimitNm, LimitNm) : 0.0;
			Output.WheelTorqueNm[2] = 0.5 * RearTorqueNm + TransferNm;
			Output.WheelTorqueNm[3] = 0.5 * RearTorqueNm - TransferNm;
			return;
		}
	}
	const TPair<double, double> Rear = SplitAxleTorque(RearTorqueNm, W[2], W[3], I, DeltaTimeS, bIsDriveTorque,
		bIsDriveTorque ? RearBias : RearCoastBias);
	Output.WheelTorqueNm[2] = Rear.Key;
	Output.WheelTorqueNm[3] = Rear.Value;
}

double FOsdsDifferential::DrivenOmega(const double W[4]) const
{
	if (Layout == ELayout::Fwd)
	{
		return (W[0] + W[1]) * 0.5;
	}
	if (Layout == ELayout::Awd)
	{
		const double Share = AwdFrontShare;
		return Share * (W[0] + W[1]) * 0.5 + (1.0 - Share) * (W[2] + W[3]) * 0.5;
	}
	return (W[2] + W[3]) * 0.5;
}
