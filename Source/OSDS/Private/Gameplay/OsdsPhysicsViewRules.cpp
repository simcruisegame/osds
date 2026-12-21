// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsPhysicsViewRules.h"

namespace OsdsPhysicsViewRules
{
	double LimitToward(double Along, double Across, double LimitForwardN, double LimitSideN)
	{
		const double Size = FMath::Sqrt(Along * Along + Across * Across);
		if (Size < 1.0e-9) return FMath::Min(LimitForwardN, LimitSideN);
		return FMath::Sqrt(FMath::Square(LimitForwardN * Along / Size) + FMath::Square(LimitSideN * Across / Size));
	}

	double LimitShare(double ForwardN, double SideN, double LimitForwardN, double LimitSideN,
		double SlipRatio, double PeakSlipRatio, double SlipAngleDeg, double PeakSlipAngleDeg)
	{
		const double Limit = LimitToward(ForwardN, SideN, LimitForwardN, LimitSideN);
		if (Limit < 1.0) return 0.0;
		const double X = SlipRatio / FMath::Max(PeakSlipRatio, 0.001);
		const double Y = FMath::Tan(FMath::DegreesToRadians(FMath::Min(FMath::Abs(SlipAngleDeg), 80.0)))
			/ FMath::Max(FMath::Tan(FMath::DegreesToRadians(PeakSlipAngleDeg)), 0.001);
		if (X * X + Y * Y >= 1.0) return 1.0;
		return FMath::Clamp(FMath::Sqrt(ForwardN * ForwardN + SideN * SideN) / Limit, 0.0, 1.0);
	}

	FLinearColor LaneAmber() { return FLinearColor(FColor(0xF5, 0xB5, 0x3F)); }
	FLinearColor EdgeLine() { return FLinearColor(FColor(0xF4, 0xEF, 0xE4)); }
	FLinearColor SkyBlue() { return FLinearColor(FColor(0x4E, 0x9B, 0xE6)); }
	FLinearColor LimitRed() { return FLinearColor(FColor(0xE0, 0x3C, 0x31)); }

	FLinearColor ShareColor(double Share)
	{
		if (Share >= AtLimit) return LimitRed();
		return FMath::Lerp(SkyBlue(), LaneAmber(), static_cast<float>(FMath::SmoothStep(0.45, 0.8, Share)));
	}

	double ReferenceLoadN(double MassKg, double DownforceAreaM2)
	{
		return FMath::Max(0.25 * (MassKg * 9.80665 + 0.5 * 0.5 * 1.225 * 70.0 * 70.0 * FMath::Max(DownforceAreaM2, 0.0)), 500.0);
	}

	double Follow(double Now, double Target, double Dt, double TimeConstantS)
	{
		return Now + (Target - Now) * (1.0 - FMath::Exp(-FMath::Max(Dt, 0.0) / FMath::Max(TimeConstantS, 1.0e-4)));
	}

	FString ForceText(double ForceN, EOsdsSpeedUnits Units)
	{
		const bool bMph = Units == EOsdsSpeedUnits::Mph;
		const int32 Tens = FMath::RoundToInt32(FMath::Abs(ForceN) / (bMph ? 4.4482216 : 9.80665) / 10.0);
		return FString::Printf(TEXT("%d %s"), Tens * 10, bMph ? TEXT("lb") : TEXT("kg"));
	}

	FString TempText(double Celsius, EOsdsSpeedUnits Units)
	{
		return Units == EOsdsSpeedUnits::Mph
			? FString::Printf(TEXT("%d\u00B0F"), FMath::RoundToInt32((Celsius * 1.8 + 32.0) / 5.0) * 5)
			: FString::Printf(TEXT("%d\u00B0C"), FMath::RoundToInt32(Celsius / 2.0) * 2);
	}

	FString SlipText(double SlipAngleDeg)
	{
		const double Slip = FMath::Abs(SlipAngleDeg);
		return Slip < 2.0 ? FString() : FString::Printf(TEXT("SLIP %d\u00B0"), FMath::RoundToInt32(FMath::Min(Slip, 90.0)));
	}

	FString TotalText(double ForceN, double MassKg)
	{
		return FString::Printf(TEXT("FORCE %.1f g"), FMath::Abs(ForceN) / FMath::Max(MassKg * 9.80665, 1.0));
	}

	FString WakeText(double DragShare)
	{
		const double Less = 1.0 - DragShare;
		return Less < WakeShare ? FString() : FString::Printf(TEXT("SLIPSTREAM %d%% LESS DRAG"), FMath::RoundToInt32(Less * 100.0));
	}
}
