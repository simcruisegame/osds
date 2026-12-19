// Copyright OSDS contributors. All Rights Reserved.

// A race on the HUD: the place and lap card under the lap timer, the start lights and the results.

#include "Gameplay/OsdsDriveHud.h"

#include "Engine/Canvas.h"
#include "Engine/World.h"
#include "Gameplay/OsdsHUD.h"
#include "Gameplay/OsdsLapTimer.h"
#include "Gameplay/OsdsRaceSubsystem.h"

using namespace OsdsTheme;

namespace
{
	FString GapText(double S)
	{
		return FString::Printf(TEXT("%.1f s"), FMath::Max(S, 0.0));
	}

	/** The flag beside the lap: white on the last lap, chequered at the finish. */
	enum class ERaceFlag : uint8 { None, White, Chequered, Yellow };

	/** The fastest lap of the race (the purple of a best sector, lighter for text on glass). */
	FLinearColor FastestLapText() { return FLinearColor(0.72f, 0.52f, 1.f, 1.f); }
}

void FOsdsDriveHud::DrawRaceFlag(int32 Kind, float X, float Y, float W, float H)
{
	if (Kind == int32(ERaceFlag::White))
	{
		RoundRect(X, Y, W, H, P(2.f), White());
		return;
	}
	if (Kind == int32(ERaceFlag::Yellow))
	{
		RoundRect(X, Y, W, H, P(2.f), FLinearColor(1.f, 0.82f, 0.f, 1.f));
		return;
	}
	// Four by three squares, black and white.
	const int32 Cols = 4, Rows = 3;
	const float Cw = W / Cols, Ch = H / Rows;
	RoundRect(X, Y, W, H, P(2.f), White());
	for (int32 r = 0; r < Rows; ++r)
	{
		for (int32 c = 0; c < Cols; ++c)
		{
			if ((r + c) % 2 == 1) RoundRect(X + c * Cw, Y + r * Ch, Cw, Ch, 0.f, FLinearColor(0.02f, 0.02f, 0.02f, 1.f));
		}
	}
}

float FOsdsDriveHud::DrawRaceCard(AOsdsHUD& Hud, float Top)
{
	const UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(Hud.GetWorld());
	if (!Race || !Race->IsOn() || !Canvas) return Top;
	const EOsdsRacePhase Phase = Race->GetPhase();
	const TArray<FOsdsRaceStanding>& All = Race->GetStandings();
	const int32 Pos = Race->GetPlayerPosition();
	const int32 Count = All.Num();

	FString Big, Small, Note;
	ERaceFlag Flag = ERaceFlag::None;
	if (Phase == EOsdsRacePhase::Waiting)
	{
		Big = TEXT("RACE");
		Small = FString::Printf(TEXT("%s · lining up"), FOsdsRaceSkill::Name(Race->GetLevel()));
	}
	else
	{
		Big = FString::Printf(TEXT("P%d/%d"), FMath::Max(Pos, 1), Count);
		if (Phase == EOsdsRacePhase::Countdown)
		{
			Small = FString::Printf(TEXT("%d LAPS · %s"), Race->GetLaps(), FOsdsRaceSkill::Name(Race->GetLevel()));
		}
		else if (Phase == EOsdsRacePhase::Pacing)
		{
			// Behind the pace car: the pace to hold, then the green to wait for.
			Small = Race->GetRollPhase() == EOsdsRollPhase::Pace
				? FString::Printf(TEXT("PACE LAP · %.0f MPH · HOLD YOUR PLACE"), Race->GetStartPlan().PaceMps / OsdsRaceStart::MphToMps)
				: FString(TEXT("PACE CAR IN · GREEN IN THE ZONE"));
		}
		else if (Phase == EOsdsRacePhase::Finished)
		{
			Small = TEXT("FINISHED");
			Flag = ERaceFlag::Chequered;
			if (Pos > 0)
			{
				const FString Down = OsdsRaceRules::LapsDownText(All[Pos - 1].LapsDown);
				Note = Down.IsEmpty() ? FOsdsLapTimer::Format(All[Pos - 1].FinishS) : Down;
				if (Race->GetPenaltyS() > 0.0) Note += FString::Printf(TEXT(" (with %.0f s penalty)"), Race->GetPenaltyS());
			}
		}
		else
		{
			const int32 Lap = Pos > 0 ? FMath::Clamp(All[Pos - 1].LapsDone + 1, 1, Race->GetLaps()) : 1;
			if (Race->GetCautionPhase() != EOsdsCautionPhase::Green)
			{
				// A caution: the yellow flag, and what comes next.
				Small = Race->GetCautionPhase() == EOsdsCautionPhase::OneToGo ? FString::Printf(TEXT("ONE TO GO · LAP %d/%d"), Lap, Race->GetLaps())
					: FString::Printf(TEXT("CAUTION · LAP %d/%d"), Lap, Race->GetLaps());
				Flag = ERaceFlag::Yellow;
			}
			else if (Race->IsPlayerOnLastLap())
			{
				Small = TEXT("LAST LAP");
				Flag = Race->IsFlagOut() ? ERaceFlag::Chequered : ERaceFlag::White;
			}
			else
			{
				Small = FString::Printf(TEXT("LAP %d/%d"), Lap, Race->GetLaps());
			}
			TArray<FString> Gaps;
			if (Race->GetGapAheadS() >= 0.0 && Pos > 1) Gaps.Add(FString::Printf(TEXT("%s ahead %s"), *All[Pos - 2].Name, *GapText(Race->GetGapAheadS())));
			if (Race->GetGapBehindS() >= 0.0 && Pos < Count) Gaps.Add(FString::Printf(TEXT("%s behind %s"), *All[Pos].Name, *GapText(Race->GetGapBehindS())));
			if (Race->GetPlayerTow() > 0.25) Gaps.Add(TEXT("DRAFT"));
			if (Race->GetPenaltyS() > 0.0) Gaps.Add(FString::Printf(TEXT("+%.0f s pen."), Race->GetPenaltyS()));
			Note = FString::Join(Gaps, TEXT("   "));
		}
	}
	const FVector2D BigSize = Measure(Big, EWeight::Black, 40.f);
	const FVector2D SmallSize = Measure(Small, EWeight::Bold, 26.f);
	const FVector2D NoteSize = Note.IsEmpty() ? FVector2D::ZeroVector : Measure(Note, EWeight::SemiBold, 22.f);
	const float RowH = P(58.f);
	const float FlagW = P(33.f), FlagH = P(24.f);
	const float FlagRoom = Flag == ERaceFlag::None ? 0.f : FlagW + P(14.f);
	const float W = FMath::Max(float(BigSize.X) + P(18.f) + float(SmallSize.X) + FlagRoom, float(NoteSize.X)) + P(36.f);
	const float H = RowH + (Note.IsEmpty() ? 0.f : NoteSize.Y + P(12.f));
	// From the driver's seat the rear-view mirror hangs under the lap card: the race card goes beside
	// the lap card, to its left, not under it (a two-line lap card pushed it onto the mirror).
	const bool bBeside = IsCockpitView(Hud) && Top > 0.f && LapCardLeftX > 0.f;
	const float X = bBeside ? LapCardLeftX - P(12.f) - W : Canvas->ClipX - P(32.f) - W;
	const float Y = bBeside || Top <= 0.f ? P(28.f) : Top + P(12.f);
	RoundRect(X, Y, W, H, P(14.f), Glass(0.9f));
	TextAt(Big, EWeight::Black, 40.f, X + P(18.f), Y + (RowH - BigSize.Y) * 0.5f, White(), 0, true);
	TextAt(Small, EWeight::Bold, 26.f, X + P(18.f) + BigSize.X + P(18.f), Y + (RowH - SmallSize.Y) * 0.5f, White(), 0, true);
	if (Flag != ERaceFlag::None) DrawRaceFlag(int32(Flag), X + P(18.f) + BigSize.X + P(18.f) + SmallSize.X + P(14.f), Y + (RowH - FlagH) * 0.5f, FlagW, FlagH);
	if (!Note.IsEmpty()) TextAt(Note, EWeight::SemiBold, 22.f, X + P(18.f), Y + RowH - P(4.f), White(), 0, true, false);
	return FMath::Max(Top, Y + H);
}

void FOsdsDriveHud::DrawRaceCentre(AOsdsHUD& Hud)
{
	const UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(Hud.GetWorld());
	if (!Race || !Race->IsOn() || !Canvas) return;
	const EOsdsRacePhase Phase = Race->GetPhase();

	// The start: five red lights on a dark gantry, lit one a second, all out for the start; "GO" for a moment after.
	const bool bGo = Phase == EOsdsRacePhase::Racing && Race->GetRaceTimeS() < 1.5 && Race->GetStartPlan().Type == EOsdsStartType::Standing;
	if (Phase == EOsdsRacePhase::Countdown || bGo)
	{
		const int32 Lit = Race->GetLightsLit();
		const float R = P(26.f), Gap = P(16.f);
		const float W = 5.f * 2.f * R + 4.f * Gap + P(40.f), H = 2.f * R + P(36.f);
		const float X = (Canvas->ClipX - W) * 0.5f, Y = P(150.f);
		RoundRect(X, Y, W, H, P(16.f), FLinearColor(0.02f, 0.02f, 0.02f, 0.92f));
		for (int32 i = 0; i < 5; ++i)
		{
			const FVector2D C(X + P(20.f) + R + i * (2.f * R + Gap), Y + H * 0.5f);
			const FLinearColor Fill = bGo ? FLinearColor(0.05f, 0.8f, 0.2f, 1.f) : i < Lit ? FLinearColor(1.f, 0.05f, 0.03f, 1.f) : FLinearColor(0.12f, 0.03f, 0.03f, 1.f);
			Disc(C, R, Fill);
		}
		return;
	}

	// The results, for half a minute after the player's flag: every car, its time or how far it was behind.
	if (Phase != EOsdsRacePhase::Finished || Race->GetFinishedForS() > 30.0 || Race->GetStandings().Num() == 0) return;
	const TArray<FOsdsRaceStanding>& All = Race->GetStandings();
	const double Winner = All[0].FinishS;
	const float RowH = P(40.f), Px = 26.f;
	// Wide enough for the track's whole name beside the flag, and for the fastest lap beside the winner's time.
	const FString ResultTitle = FString::Printf(TEXT("Result: %s"), *Race->GetTrackName());
	const float W = FMath::Max(P(640.f), Measure(ResultTitle, EWeight::Black, 30.f).X + P(110.f));
	const float H = P(70.f) + All.Num() * RowH + P(16.f);
	const float X = (Canvas->ClipX - W) * 0.5f, Y = P(150.f);
	RoundRect(X, Y, W, H, P(16.f), Glass(0.92f));
	TextAt(ResultTitle, EWeight::Black, 30.f, X + P(22.f), Y + P(18.f), White());
	DrawRaceFlag(int32(ERaceFlag::Chequered), X + W - P(22.f) - P(44.f), Y + P(20.f), P(44.f), P(30.f));
	for (int32 i = 0; i < All.Num(); ++i)
	{
		const FOsdsRaceStanding& S = All[i];
		const float RY = Y + P(70.f) + i * RowH;
		if (S.bPlayer) RoundRect(X + P(10.f), RY - P(2.f), W - P(20.f), RowH, P(8.f), FLinearColor(1.f, 1.f, 1.f, 0.12f));
		RoundRect(X + P(64.f), RY + P(9.f), P(18.f), P(18.f), P(4.f), S.bPlayer ? White() : S.Paint);
		TextAt(FString::Printf(TEXT("%d"), i + 1), EWeight::Bold, Px, X + P(22.f), RY + P(4.f), White(), 0, true);
		TextAt(S.Name, S.bPlayer ? EWeight::Black : EWeight::SemiBold, Px, X + P(96.f), RY + P(4.f), White());
		// The winner's time; on the winner's lap, the time behind; a lap or more down, the laps; still out on its last lap, "last lap".
		const FString Down = OsdsRaceRules::LapsDownText(S.LapsDown);
		const FString Time = S.FinishS > 0.0 ? (i == 0 ? FOsdsLapTimer::Format(S.FinishS) : !Down.IsEmpty() ? Down : FString::Printf(TEXT("+%.3f"), S.FinishS - Winner))
			: Race->IsFlagOut() ? TEXT("last lap") : TEXT("racing");
		TextAt(Time, EWeight::Bold, Px, X + W - P(22.f), RY + P(4.f), White(), 2, true);
		if (S.BestLapS > 0.0)
		{
			TextAt(FString::Printf(TEXT("%s %s"), S.bFastestLap ? TEXT("fastest") : TEXT("best"), *FOsdsLapTimer::Format(S.BestLapS)), S.bFastestLap ? EWeight::Bold : EWeight::SemiBold, 20.f,
				X + P(240.f), RY + P(8.f), S.bFastestLap ? FastestLapText() : FLinearColor(0.8f, 0.8f, 0.8f, 1.f), 0, true);
		}
	}
}
