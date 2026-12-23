// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsCameraModels.h"

#include "Gameplay/OsdsDriverShaping.h"

namespace
{
	constexpr double G = OsdsShaping::StandardGravity;

	double Approach(double DeltaTimeS, double TimeConstantS)
	{
		return 1.0 - FMath::Exp(-DeltaTimeS / TimeConstantS);
	}
}

namespace OsdsLens
{
	double VerticalFovDeg(EOsdsLens Lens, double ScreenHeightCm, double ViewDistanceCm)
	{
		switch (Lens)
		{
		case EOsdsLens::Screen:
			if (ScreenHeightCm <= 1.0)
			{
				return NaturalVerticalDeg;
			}
			return FMath::Clamp(FMath::RadiansToDegrees(2.0 * FMath::Atan(ScreenHeightCm * 0.5 / FMath::Max(ViewDistanceCm, 20.0))), 10.0, 90.0);
		case EOsdsLens::Wide:
			return WideVerticalDeg;
		default:
			return NaturalVerticalDeg;
		}
	}

	double ScreenHeightCm(double DiagonalInches, double AspectRatio)
	{
		return DiagonalInches * 2.54 / FMath::Sqrt(1.0 + FMath::Square(FMath::Max(AspectRatio, 0.1)));
	}

	double TrueHorizontalFovDeg(double DiagonalInches, double AspectRatio, double ViewDistanceCm)
	{
		const double Width = ScreenHeightCm(DiagonalInches, AspectRatio) * FMath::Max(AspectRatio, 0.1);
		return FMath::RadiansToDegrees(2.0 * FMath::Atan(Width * 0.5 / FMath::Max(ViewDistanceCm, 20.0)));
	}

	double HorizontalFromVerticalDeg(double VerticalDeg, double AspectRatio)
	{
		const double HalfV = FMath::DegreesToRadians(VerticalDeg) * 0.5;
		return FMath::RadiansToDegrees(2.0 * FMath::Atan(FMath::Tan(HalfV) * FMath::Max(AspectRatio, 0.1)));
	}

	const TCHAR* Label(EOsdsLens Lens)
	{
		switch (Lens)
		{
		case EOsdsLens::Screen: return TEXT("true FOV (as your eye sees the screen)");
		case EOsdsLens::Wide: return TEXT("wide (67°)");
		default: return TEXT("natural (45°)");
		}
	}
}

FRotator FOsdsEyePose::ToRotator() const
{
	return FRotationMatrix::MakeFromXZ(Forward, Up).Rotator();
}

FOsdsHeadModel::FOsdsHeadModel()
	: Rng(4181)
{
}

namespace OsdsCameraModels
{
	/**
	 * The acceleration between two velocity samples. With a physics time on both
	 * (the vehicle's asynchronous 360 Hz step), the difference is over that time:
	 * a 60 fps frame holds 5, 6 or 7 steps, so dividing by the frame time alone
	 * gives a +/-17 % jitter. A frame with no new physics result keeps the last
	 * acceleration. Without a physics time, the frame time is used.
	 */
	FVector Acceleration(const FVector& Velocity, FVector& PreviousVelocity, double SimTimeS, double& PreviousSimTimeS, double FrameS,
		FVector& LastAcceleration)
	{
		if (SimTimeS > 0.0 && PreviousSimTimeS > 0.0)
		{
			const double StepS = SimTimeS - PreviousSimTimeS;
			if (StepS <= 1e-6)
			{
				return LastAcceleration;
			}
			LastAcceleration = (Velocity - PreviousVelocity) / StepS;
		}
		else
		{
			LastAcceleration = (Velocity - PreviousVelocity) / FrameS;
		}
		PreviousVelocity = Velocity;
		PreviousSimTimeS = SimTimeS;
		return LastAcceleration;
	}
}

void FOsdsHeadModel::Reset()
{
	HeadOffset = FVector::ZeroVector;
	HeadVelocity = FVector::ZeroVector;
	Felt = FVector::ZeroVector;
	Vibration = FVector::ZeroVector;
	TravelSlow = 0.0;
	Roughness = 0.0;
	Gaze = 0.0;
	BrakePitch = 0.0;
	Tilt = 0.0;
	IdleS = 0.0;
	IdleM = FVector::ZeroVector;
	IdleDeg = FVector::ZeroVector;
	bStarted = false;
}

FOsdsEyePose FOsdsHeadModel::Update(const FTransform& Body, const FVector& WorldVelocityMps, const FOsdsVehicleSetup& Setup,
	const FOsdsDriveTelemetry& Telemetry, double DeltaTimeS)
{
	// Differentiate over the frame's real duration (a clamped step would
	// misstate the acceleration above 240 or below 20 fps); integrate the
	// spring and filters over a clamped step so a hitch cannot destabilise them.
	const double FrameS = FMath::Max(DeltaTimeS, 1e-4);
	const double Dt = FMath::Clamp(DeltaTimeS, 1.0 / 240.0, 1.0 / 20.0);
	if (!bStarted || FVector::Dist(WorldVelocityMps, PreviousVelocity) > 25.0)
	{
		PreviousVelocity = WorldVelocityMps;
		PreviousSimTimeS = Telemetry.SimTimeS;
		LastAcceleration = FVector::ZeroVector;
		bStarted = true;
		for (int32 I = 0; I < 4; ++I)
		{
			Travel[I] = Telemetry.Wheels[I].SuspensionTravelM;
		}
	}
	const FVector Raw = OsdsCameraModels::Acceleration(WorldVelocityMps, PreviousVelocity, Telemetry.SimTimeS, PreviousSimTimeS,
		FrameS, LastAcceleration);

	// Specific force the seat applies, in body axes: acceleration minus gravity.
	// Contact and tile-seam spikes are clamped before the filter.
	FVector Specific = Body.GetRotation().UnrotateVector(Raw + FVector(0.0, 0.0, G));
	Specific = Specific.BoundToCube(20.0);
	Felt += (Specific - Felt) * Approach(Dt, AccelFilterS);

	// Critically damped spring toward the steady offset, opposite to the felt force.
	const FVector Target(
		FMath::Clamp(-Felt.X / G * LongitudinalMPerG, -LongitudinalMaxM, LongitudinalMaxM),
		FMath::Clamp(-Felt.Y / G * LateralMPerG, -LateralMaxM, LateralMaxM),
		FMath::Clamp(-(Felt.Z / G - 1.0) * VerticalMPerG, -VerticalMaxM, VerticalMaxM));
	const FVector Spring = HeadOmega * HeadOmega * (Target - HeadOffset) - 2.0 * HeadOmega * HeadVelocity;
	HeadVelocity += Spring * Dt;
	HeadOffset += HeadVelocity * Dt;
	HeadOffset.X = FMath::Clamp(HeadOffset.X, -LongitudinalMaxM, LongitudinalMaxM);
	HeadOffset.Y = FMath::Clamp(HeadOffset.Y, -LateralMaxM, LateralMaxM);
	HeadOffset.Z = FMath::Clamp(HeadOffset.Z, -VerticalMaxM, VerticalMaxM);
	Tilt += (FMath::Clamp(-Felt.Y / G * TiltDegPerG, -TiltMaxDeg, TiltMaxDeg) - Tilt) * Approach(Dt, 0.25);

	// The driver's own life. Each axis is three slow waves whose periods share no common multiple, so it never
	// visibly repeats; the clock is the frame's real time, so it is the same at any frame rate.
	IdleS += FMath::Min(FrameS, 0.1);
	auto Wave = [this](double Hz, double Phase) { return FMath::Sin(UE_DOUBLE_TWO_PI * (Hz * IdleS + Phase)); };
	auto Slow = [&Wave](double Hz, double Phase) { return 0.5 * Wave(Hz, Phase) + 0.3 * Wave(Hz * 1.618, Phase * 2.3 + 0.21) + 0.2 * Wave(Hz * 2.732, Phase * 3.7 + 0.47); };
	const double Breath = Wave(BreathHz, 0.0);
	IdleM = FVector(0.5 * SwayM * Slow(0.11, 0.37), SwayM * Slow(0.13, 0.11), BreathM * Breath + 0.3 * SwayM * Slow(0.17, 0.63));
	IdleDeg = FVector(0.5 * WanderDeg * Slow(0.09, 0.83) + 0.10 * Breath, WanderDeg * Slow(0.07, 0.29), 0.6 * WanderDeg * Slow(0.12, 0.53));

	// Braking (the seat belt pulling back, felt X negative) dips the gaze.
	BrakePitch += (FMath::Clamp(-Felt.X / G, 0.0, 1.0) * BrakePitchDeg - BrakePitch) * Approach(Dt, 0.12);

	// Gaze lead, positive right: the eyes look into a corner, not into a lane correction. Below
	// 0.15 g there is no lead, and it builds to full at 0.5 g over 0.8 s. The rack term and the
	// 0.25 s filter turned the view with every small correction, more and sooner than the car
	// turned, which invites over-correction on a straight.
	const double ForwardSpeed = Telemetry.BodyVelocityMps.X;
	const double Ay = Felt.Y / G;
	const double Lead = FMath::Sign(Ay) * FMath::Clamp((FMath::Abs(Ay) - 0.15) / 0.35, 0.0, 1.0) * FMath::SmoothStep(3.0, 14.0, FMath::Abs(ForwardSpeed));
	Gaze += (Lead * GazeLeadDeg - Gaze) * Approach(Dt, 0.8);

	// Road roughness from the suspension travel rate, high-passed so steady
	// roll or dive does not shake the view.
	double Rate = 0.0;
	for (int32 I = 0; I < 4; ++I)
	{
		const double Y = Telemetry.Wheels[I].SuspensionTravelM;
		Rate += FMath::Min(1.5, FMath::Abs(Y - Travel[I]) / FrameS);
		Travel[I] = Y;
	}
	Rate *= 0.25;
	TravelSlow += (Rate - TravelSlow) * Approach(Dt, 0.5);
	Roughness += (FMath::Clamp((Rate - TravelSlow) / 0.35, 0.0, 1.0) - Roughness) * Approach(Dt, 0.1);
	const double Amplitude = VibrationM * (0.25 + 0.75 * FMath::Clamp(FMath::Abs(ForwardSpeed) / 30.0, 0.0, 1.0)) * (0.35 + 0.65 * Roughness);
	const FVector Shake = FVector(0.4 * Rng.FRandRange(-1.0, 1.0), Rng.FRandRange(-1.0, 1.0), Rng.FRandRange(-1.0, 1.0)) * Amplitude;
	Vibration += (Shake - Vibration) * (1.0 - FMath::Exp(-Dt * 30.0));

	const double Scale = FMath::Clamp(HeadMotion, 0.0, 1.0);
	const FVector EyeLocal = Setup.DriverEyeLocalCm + (HeadOffset + Vibration + IdleM) * Scale * 100.0;
	const FVector LookLocal = FRotator((IdleDeg.X - BrakePitch) * Scale, (Gaze + IdleDeg.Y) * Scale, 0.0).RotateVector(Setup.DriverSightLocalDirection.GetSafeNormal());

	const FVector BodyUp = Body.GetRotation().GetUpVector();
	const FQuat Level = FQuat::FindBetweenNormals(BodyUp, FVector::UpVector);
	FVector Up = FQuat::Slerp(FQuat::Identity, Level, 1.0 - HorizonFollow).RotateVector(BodyUp);
	if (Up.SizeSquared() < 0.25)
	{
		Up = BodyUp;
	}

	FOsdsEyePose Pose;
	Pose.Location = Body.TransformPosition(EyeLocal);
	Pose.Forward = Body.TransformVectorNoScale(LookLocal).GetSafeNormal();
	Up = Up.RotateAngleAxis((Tilt + IdleDeg.Z) * Scale, Pose.Forward);
	Pose.Up = Up.GetSafeNormal();
	return Pose;
}

double FOsdsChaseFrame::TargetSwingRad(const FVector& BodyVelocityMps, bool& bOutHold)
{
	bOutHold = false;
	const double Vx = BodyVelocityMps.X;
	const double Vy = BodyVelocityMps.Y;
	if (Vx < 0.0)
	{
		// Reversing: no swing. Travelling more sideways than backwards is a spin: hold.
		bOutHold = FMath::Abs(Vy) > FMath::Abs(Vx) && FMath::Sqrt(Vx * Vx + Vy * Vy) > 2.0;
		return 0.0;
	}
	const double Beta = FMath::Clamp(FMath::Atan2(Vy, FMath::Abs(Vx)), -MaxBetaRad, MaxBetaRad);
	return ChaseSlipShare * Beta * FMath::SmoothStep(2.0, 8.0, Vx);
}

void FOsdsChaseFrame::Reset()
{
	Swing = 0.0;
	bHasLocation = false;
}

void FOsdsChaseFrame::Update(EOsdsView View, const FTransform& Body, const FVector& BodyVelocityMps, double DeltaTimeS, bool bSnap,
	FVector& OutLocation, FVector& OutLookAt)
{
	const double Dt = FMath::Clamp(DeltaTimeS, 0.0, 0.1);
	bool bHold = false;
	const double TargetSwing = TargetSwingRad(BodyVelocityMps, bHold);
	if (bSnap)
	{
		Swing = bHold ? Swing : TargetSwing;
	}
	else if (!bHold)
	{
		Swing += (TargetSwing - Swing) * (1.0 - FMath::Exp(-Dt / LagS));
	}

	FVector Forward = Body.GetRotation().GetForwardVector();
	Forward.Z = 0.0;
	const double HeadingRad = Forward.SizeSquared() > 1e-6 ? FMath::Atan2(Forward.Y, Forward.X) : 0.0;
	const FRotator Frame(0.0, FMath::RadiansToDegrees(HeadingRad + Swing), 0.0);

	const double Speed = FMath::Abs(BodyVelocityMps.X);
	FVector Offset;
	FVector Look;
	if (View == EOsdsView::FarChase)
	{
		// Twice as far and higher: the car small in its road, the road ahead seen.
		Offset = FVector(-1050.0, 90.0 * FMath::Max(0.18, 1.0 - Speed / 14.0), 330.0);
		Look = FVector(520.0, 0.0, 60.0);
	}
	else if (View == EOsdsView::Scenic)
	{
		Offset = FVector(-720.0, 490.0, 345.0);
		Look = FVector(65.0, 0.0, 56.0);
	}
	else
	{
		Offset = FVector(-580.0, 192.0 * FMath::Max(0.18, 1.0 - Speed / 14.0), 194.0);
		Look = FVector(390.0, 0.0, 70.0);
	}
	const FVector Pivot = Body.GetLocation();
	const FVector Goal = Pivot + Frame.RotateVector(Offset);
	OutLookAt = Pivot + Frame.RotateVector(Look);

	// The lag acts on the camera's offset from the car, not on its world
	// position: it softens turns and swings without letting the camera fall
	// further behind as speed rises (a world-space lag trails v / rate metres).
	if (bSnap || !bHasLocation)
	{
		SmoothedOffset = Goal - Pivot;
		bHasLocation = true;
	}
	else
	{
		SmoothedOffset = FMath::Lerp(SmoothedOffset, Goal - Pivot, 1.0 - FMath::Exp(-PositionRate * Dt));
	}
	LastPivot = Pivot;
	OutLocation = Pivot + SmoothedOffset;
}

namespace
{
	/** One step of a critically damped spring toward Target (semi-implicit Euler). */
	void CriticalStep(double& X, double& V, double Target, double Omega, double Dt)
	{
		V += (Omega * Omega * (Target - X) - 2.0 * Omega * V) * Dt;
		X += V * Dt;
	}
}

void FOsdsDroneFrame::Update(const FTransform& Body, const FVector& WorldVelocityMps, double DeltaTimeS, double Motion, bool bSnap,
	FVector& OutLocation, FVector& OutLookAt, double& OutBankDeg)
{
	const double Dt = FMath::Clamp(DeltaTimeS, 0.0, 0.1);
	const double M = FMath::Clamp(Motion, 0.0, 1.0);
	FVector Forward = Body.GetRotation().GetForwardVector();
	Forward.Z = 0.0;
	const double Heading = Forward.SizeSquared() > 1e-6 ? FMath::Atan2(Forward.Y, Forward.X) : YawRad;

	if (bSnap || !bStarted)
	{
		YawRad = Heading;
		YawRate = SprungX = SprungY = SprungVX = SprungVY = BankDeg = BankRate = 0.0;
		LastVelocity = WorldVelocityMps;
		bStarted = true;
	}
	else if (Dt > 0.0)
	{
		// The acceleration in the yaw frame (X forward, Y right in Unreal's left-handed frame).
		const FVector Accel = (WorldVelocityMps - LastVelocity) / Dt;
		LastVelocity = WorldVelocityMps;
		const double C = FMath::Cos(YawRad), S = FMath::Sin(YawRad);
		const double AFwd = Accel.X * C + Accel.Y * S;
		const double ARight = -Accel.X * S + Accel.Y * C;
		// The camera hangs back from the push: braking (AFwd < 0) moves it forward, toward the car.
		FVector2D Target(-AFwd * SprungPerMps2, -ARight * SprungPerMps2);
		Target *= M;
		if (Target.Size() > MaxSprungM * M) Target = Target.GetSafeNormal() * MaxSprungM * M;
		const double BankTarget = FMath::Clamp(ARight / 9.80665 * BankPerG, -MaxBankDeg, MaxBankDeg) * M;

		const int32 Steps = FMath::Max(1, FMath::CeilToInt(Dt / MaxStepS));
		const double H = Dt / Steps;
		for (int32 k = 0; k < Steps; ++k)
		{
			// The yaw spring acts on the wrapped error, so it never takes the long way round.
			const double Target2 = YawRad + FMath::FindDeltaAngleRadians(YawRad, Heading);
			CriticalStep(YawRad, YawRate, Target2, YawOmega, H);
			CriticalStep(SprungX, SprungVX, Target.X, SprungOmega, H);
			CriticalStep(SprungY, SprungVY, Target.Y, SprungOmega, H);
			CriticalStep(BankDeg, BankRate, BankTarget, BankOmega, H);
		}
		YawRad = FMath::UnwindRadians(YawRad);
		// The springs are critically damped, but a step change of the target mid-flight can carry
		// them a hair past it: hold the limits.
		const FVector2D Sprung(SprungX, SprungY);
		if (Sprung.Size() > MaxSprungM * M)
		{
			const FVector2D Held = M > 0.0 ? Sprung.GetSafeNormal() * MaxSprungM * M : FVector2D::ZeroVector;
			SprungX = Held.X; SprungY = Held.Y;
		}
		BankDeg = FMath::Clamp(BankDeg, -MaxBankDeg * M, MaxBankDeg * M);
	}

	const double Speed = FVector2D(WorldVelocityMps.X, WorldVelocityMps.Y).Size();
	const double Back = FMath::Lerp(BackRestM, BackFastM, FMath::Clamp(Speed / FastMps, 0.0, 1.0));
	const FRotator Frame(0.0, FMath::RadiansToDegrees(YawRad), 0.0);
	const FVector Pivot = Body.GetLocation();
	OutLocation = Pivot + Frame.RotateVector(FVector((-Back + SprungX) * 100.0, SprungY * 100.0, UpM * 100.0));
	OutLookAt = Pivot + Frame.RotateVector(FVector(LookAheadM * 100.0, 0.0, LookUpM * 100.0));
	OutBankDeg = BankDeg;
}

double OsdsCameraGround::EyeZ(double EyeZCm, const double* GroundAtEye, double CarZCm, const double* GroundAtCar, double ClearCm)
{
	constexpr double UnderCm = 200.0; // a car this far under the land is in a tunnel, not in a dip of the grid (estimate)
	if (!GroundAtEye || (GroundAtCar && *GroundAtCar - CarZCm > UnderCm)) return EyeZCm;
	return FMath::Max(EyeZCm, *GroundAtEye + ClearCm);
}

FVector2D FOsdsGMeter::Update(const FTransform& Body, const FVector& WorldVelocityMps, double DeltaTimeS, double SimTimeS)
{
	if (DeltaTimeS <= 0.0)
	{
		return Value;   // paused: hold the reading
	}
	const double FrameS = FMath::Max(DeltaTimeS, 1e-4);
	const double Dt = FMath::Clamp(DeltaTimeS, 1.0 / 240.0, 1.0 / 20.0);
	if (!bStarted || FVector::Dist(WorldVelocityMps, PreviousVelocity) > 25.0)
	{
		PreviousVelocity = WorldVelocityMps;
		PreviousSimTimeS = SimTimeS;
		LastAcceleration = FVector::ZeroVector;
		bStarted = true;
	}
	const FVector Raw = OsdsCameraModels::Acceleration(WorldVelocityMps, PreviousVelocity, SimTimeS, PreviousSimTimeS, FrameS, LastAcceleration);
	const FVector Specific = Body.GetRotation().UnrotateVector(Raw + FVector(0.0, 0.0, G)).BoundToCube(30.0);
	const FVector2D Sample(Specific.X / G, Specific.Y / G);
	Value += (Sample - Value) * Approach(Dt, 0.15);
	return Value;
}
