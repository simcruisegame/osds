// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * "Tyre Rally": the small bat-and-ball game on the loading screen (AOsdsHUD::DrawLoading).
 * A top-down strip of asphalt, two cars as bats (the player on the left, a simple driver on the
 * right) and a tyre as the ball. First to 5 points, then it starts again.
 *
 * A pure model: no engine objects, no allocation, a fixed 120 Hz step behind an accumulator
 * (a frame adds at most 0.1 s), so the same play gives the same result at any frame rate and
 * its cost is a few hundred multiplications a frame. All sizes are game design, not realism:
 * the court is 16 x 9 units.
 */
struct OSDS_API FOsdsLoadingRally
{
	static constexpr double StepS = 1.0 / 120.0;
	static constexpr double MaxFrameS = 0.1;
	static constexpr double HalfLengthM = 8.0;     // the court, along X (player at -X)
	static constexpr double HalfWidthM = 4.5;      // across, along Y
	static constexpr double BatXM = 7.0;           // a car's middle from the centre line
	static constexpr double BatHalfLengthM = 1.0;  // the car, along Y
	static constexpr double BatHalfWidthM = 0.4;   // the car, along X
	static constexpr double BallRadiusM = 0.3;
	static constexpr double ServeSpeedMps = 7.0;
	static constexpr double MaxSpeedMps = 16.0;
	static constexpr double HitSpeedGain = 1.10;   // the tyre is 10 % faster after each car
	static constexpr double MaxBounceDeg = 55.0;   // off the end of a car
	static constexpr double PlayerSpeedMps = 9.0;
	static constexpr double AiSpeedMps = 4.2;      // slower than a steep fast tyre: it can be beaten
	static constexpr double AiAimShare = 0.9;      // a self-driving car meets the tyre up to this share of its half length off its middle
	static constexpr double ServeDelayS = 0.8;
	static constexpr double MatchDelayS = 2.0;
	static constexpr double AttractAfterS = 2.0;   // no input for this long: the player's car drives itself
	static constexpr double InputDeadZone = 0.2;
	static constexpr int32 WinScore = 5;

	/** A new match: 0-0, cars in the middle, a serve after ServeDelayS. */
	void Reset(uint32 InSeed = 1u);

	/**
	 * One frame. PlayerAxis is -1 (down, -Y) to +1 (up, +Y); inside the dead zone counts as no
	 * input. Returns the number of fixed steps it ran (0 to 12).
	 */
	int32 Advance(double FrameS, double PlayerAxis);

	FVector2d Ball() const { return FVector2d(BallX, BallY); }
	FVector2d BallVelocity() const { return FVector2d(VelX, VelY); }
	double BallSpeed() const { return FMath::Sqrt(VelX * VelX + VelY * VelY); }
	/** The ball is in play (not waiting for a serve). */
	bool IsInPlay() const { return WaitS <= 0.0; }
	double PlayerY() const { return PlayerYM; }
	double AiY() const { return AiYM; }
	int32 PlayerScore() const { return ScorePlayer; }
	int32 AiScore() const { return ScoreAi; }
	/** The player's car drives itself (no input for AttractAfterS). */
	bool IsAttract() const { return IdleS >= AttractAfterS; }
	/** Points and matches since Reset, and car hits in the current rally (for tests and the HUD). */
	int32 PointsPlayed() const { return Points; }
	int32 PlayerPoints() const { return PointsToPlayer; }
	int32 MatchesPlayed() const { return Matches; }
	int32 RallyHits() const { return Hits; }
	int64 StepsRun() const { return Steps; }
	/** +1 the player won the last match, -1 the other car, 0 none yet; shown during MatchDelayS. */
	int32 LastMatchWinner() const { return LastWinner; }
	bool IsBetweenMatches() const { return bMatchOver; }

private:
	void Step(double Axis);
	void Serve(int32 TowardSign);
	void Point(bool bToPlayer);
	double NextUnit();
	/** Where a self-driving car wants to be: the tyre's Y plus its own aim, or the middle when the tyre leaves. */
	static double Follow(double Y, double TargetY, double SpeedMps);

	double BallX = 0.0, BallY = 0.0, VelX = 0.0, VelY = 0.0;
	double PlayerYM = 0.0, AiYM = 0.0;
	double AiAimM = 0.0, PlayerAimM = 0.0;
	// Nobody has played yet: the player's car drives itself from the first frame.
	double WaitS = ServeDelayS, IdleS = AttractAfterS, AccumulatorS = 0.0;
	int64 Steps = 0;
	int32 ScorePlayer = 0, ScoreAi = 0, Points = 0, PointsToPlayer = 0, Matches = 0, Hits = 0, LastWinner = 0, ServeSign = 1;
	uint32 Seed = 1u;
	bool bMatchOver = false;
};
