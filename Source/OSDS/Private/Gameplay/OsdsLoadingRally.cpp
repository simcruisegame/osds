// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsLoadingRally.h"

void FOsdsLoadingRally::Reset(uint32 InSeed)
{
	*this = FOsdsLoadingRally();
	Seed = InSeed ? InSeed : 1u;
}

double FOsdsLoadingRally::NextUnit()
{
	// A 32-bit linear congruential step (Numerical Recipes constants): -1 to +1.
	Seed = Seed * 1664525u + 1013904223u;
	return static_cast<double>(Seed >> 8) / 8388608.0 - 1.0;
}

void FOsdsLoadingRally::Serve(int32 TowardSign)
{
	BallX = 0.0;
	BallY = 0.0;
	const double Angle = FMath::DegreesToRadians(25.0) * NextUnit();
	VelX = TowardSign * ServeSpeedMps * FMath::Cos(Angle);
	VelY = ServeSpeedMps * FMath::Sin(Angle);
	Hits = 0;
	AiAimM = AiAimShare * BatHalfLengthM * NextUnit();
	PlayerAimM = AiAimShare * BatHalfLengthM * NextUnit();
}

void FOsdsLoadingRally::Point(bool bToPlayer)
{
	++Points;
	if (bToPlayer) { ++ScorePlayer; ++PointsToPlayer; }
	else { ++ScoreAi; }
	BallX = BallY = VelX = VelY = 0.0;
	// The next serve goes to the car that lost the point.
	ServeSign = bToPlayer ? 1 : -1;
	WaitS = ServeDelayS;
	if (ScorePlayer >= WinScore || ScoreAi >= WinScore)
	{
		LastWinner = ScorePlayer > ScoreAi ? 1 : -1;
		++Matches;
		bMatchOver = true;
		WaitS = MatchDelayS;
	}
}

double FOsdsLoadingRally::Follow(double Y, double TargetY, double SpeedMps)
{
	const double Limit = HalfWidthM - BatHalfLengthM;
	const double Move = FMath::Clamp(TargetY - Y, -SpeedMps * StepS, SpeedMps * StepS);
	return FMath::Clamp(Y + Move, -Limit, Limit);
}

void FOsdsLoadingRally::Step(double Axis)
{
	++Steps;
	const bool bInput = FMath::Abs(Axis) > InputDeadZone;
	IdleS = bInput ? 0.0 : FMath::Min(IdleS + StepS, AttractAfterS);
	const bool bPlay = WaitS <= 0.0;

	// The cars. A self-driving car goes for the tyre while it comes, and back to the middle when it leaves.
	if (bInput)
	{
		PlayerYM = Follow(PlayerYM, PlayerYM + FMath::Clamp(Axis, -1.0, 1.0), PlayerSpeedMps * FMath::Abs(FMath::Clamp(Axis, -1.0, 1.0)));
	}
	else if (IsAttract())
	{
		PlayerYM = Follow(PlayerYM, bPlay && VelX < 0.0 ? BallY + PlayerAimM : 0.0, AiSpeedMps);
	}
	AiYM = Follow(AiYM, bPlay && VelX > 0.0 ? BallY + AiAimM : 0.0, AiSpeedMps);

	if (!bPlay)
	{
		WaitS -= StepS;
		if (WaitS <= 0.0)
		{
			WaitS = 0.0;
			if (bMatchOver)
			{
				bMatchOver = false;
				ScorePlayer = ScoreAi = 0;
			}
			Serve(ServeSign);
		}
		return;
	}

	BallX += VelX * StepS;
	BallY += VelY * StepS;

	// The kerbs.
	const double WallY = HalfWidthM - BallRadiusM;
	if (BallY > WallY && VelY > 0.0) { BallY = 2.0 * WallY - BallY; VelY = -VelY; }
	else if (BallY < -WallY && VelY < 0.0) { BallY = -2.0 * WallY - BallY; VelY = -VelY; }

	// The cars: the tyre leaves at an angle set by where it met the car, a little faster each time.
	for (const int32 Side : { -1, 1 })
	{
		if (VelX * Side <= 0.0) continue;
		const double BatY = Side < 0 ? PlayerYM : AiYM;
		const double Face = BatXM - BatHalfWidthM - BallRadiusM;
		const double Along = BallX * Side;
		if (Along < Face || Along > BatXM + BatHalfWidthM) continue;
		const double Off = (BallY - BatY) / (BatHalfLengthM + BallRadiusM);
		if (FMath::Abs(Off) > 1.0) continue;
		const double Speed = FMath::Min(BallSpeed() * HitSpeedGain, MaxSpeedMps);
		const double Angle = FMath::DegreesToRadians(MaxBounceDeg) * Off;
		VelX = -Side * Speed * FMath::Cos(Angle);
		VelY = Speed * FMath::Sin(Angle);
		BallX = Side * Face;
		++Hits;
		// The self-driving cars pick a new spot on the car to meet the next tyre with.
		if (Side > 0) AiAimM = AiAimShare * BatHalfLengthM * NextUnit();
		else PlayerAimM = AiAimShare * BatHalfLengthM * NextUnit();
	}

	if (BallX < -HalfLengthM) Point(false);
	else if (BallX > HalfLengthM) Point(true);
}

int32 FOsdsLoadingRally::Advance(double FrameS, double PlayerAxis)
{
	if (!(FrameS > 0.0)) return 0;
	AccumulatorS += FMath::Min(FrameS, MaxFrameS);
	int32 Ran = 0;
	// Half a step of slack: 1/30 s is four steps, whatever its last bit says.
	while (AccumulatorS >= StepS * 0.5 && Ran < 12)
	{
		Step(PlayerAxis);
		AccumulatorS -= StepS;
		++Ran;
	}
	if (Ran == 12) AccumulatorS = FMath::Min(AccumulatorS, 0.0);
	return Ran;
}
