// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * One button, two jobs: a tap of Recover (the pad's View button, R) puts the car back on the road as
 * before; held for HoldSeconds it restarts the drive (the same race again, the track's start box, or
 * where the drive began: AOsdsPlayerController::RestartDrive). Pure C++, no world: the caller gives
 * the time (real seconds) and does what comes back.
 *
 * In a race the hold is RaceHoldSeconds, and the caller asks before it restarts (AOsdsPlayerController::AskRestart):
 * a press let go between the two times does nothing.
 *
 * A tap recovers when the button is released, not when it goes down: a hold must not move the car
 * twice.
 */
struct OSDS_API FOsdsHoldRestart
{
	/** Hold this long to restart (s). Estimate: long enough that a tap never restarts, short enough to do in a braking zone. */
	static constexpr double HoldSeconds = 0.4;
	/** The same in a race (s, estimate): a slow press on Recover must not cost the race. */
	static constexpr double RaceHoldSeconds = 1.0;

	enum class EResult : uint8 { None, Recover, Restart };

	void Press(double NowS, double InHoldS = HoldSeconds)
	{
		HoldS = FMath::Max(InHoldS, HoldSeconds);
		bHeld = true;
		bFired = false;
		PressedAtS = NowS;
	}
	/** The button came up: a tap recovers; after a restart nothing more happens. */
	EResult Release(double NowS)
	{
		const bool bTap = bHeld && !bFired && NowS - PressedAtS < HoldSeconds;
		const bool bLateHold = bHeld && !bFired && NowS - PressedAtS >= HoldS;
		bHeld = false;
		// Held long enough but no Tick came in between (one very long frame): still a restart.
		if (bLateHold)
		{
			bFired = true;
			return EResult::Restart;
		}
		return bTap ? EResult::Recover : EResult::None;
	}
	/** Each frame while the game runs: Restart once, when the hold is long enough. */
	EResult Tick(double NowS)
	{
		if (!bHeld || bFired || NowS - PressedAtS < HoldS) return EResult::None;
		bFired = true;
		return EResult::Restart;
	}
	/** The hold is dropped with nothing done (a menu opened over it). */
	void Cancel() { bHeld = false; bFired = false; }
	/** How full the HUD's ring is: 0 with the button up or after the restart, rising to 1 over the hold. */
	float Fraction(double NowS) const
	{
		return bHeld && !bFired ? float(FMath::Clamp((NowS - PressedAtS) / HoldS, 0.0, 1.0)) : 0.f;
	}
	bool IsHeld() const { return bHeld; }

private:
	bool bHeld = false;
	bool bFired = false;
	double PressedAtS = 0.0;
	double HoldS = HoldSeconds;
};
