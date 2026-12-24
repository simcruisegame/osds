// Copyright OSDS contributors. All Rights Reserved.

// A race on the HUD: the place and lap card under the lap timer, the start lights and the results.

#include "Gameplay/OsdsDriveHud.h"

#include "Engine/Canvas.h"
#include "Engine/World.h"
#include "Gameplay/OsdsHUD.h"
#include "Gameplay/OsdsLapTimer.h"
#include "Gameplay/OsdsPlayerController.h"
#include "Gameplay/OsdsRaceMenu.h"
#include "Gameplay/OsdsRaceSubsystem.h"
#include "HAL/IConsoleManager.h"

using namespace OsdsTheme;

namespace
{
	TAutoConsoleVariable<int32> CVarHudRaceWhy(TEXT("osds.Hud.RaceWhy"), 1, TEXT("1: under a caution the race card says why and in how many laps it goes on. 0: only what to do, as 4.3."));

	FString GapText(double S)
	{
		return FString::Printf(TEXT("%.1f s"), FMath::Max(S, 0.0));
	}

	/** The flag beside the lap: white on the last lap, chequered at the finish. */
	enum class ERaceFlag : uint8 { None, White, Chequered, Yellow };
	/** Race control's flags are drawn as Kind = ControlFlagBase + EOsdsFlag. */
	constexpr int32 ControlFlagBase = 100;

	/** The words for race control's flag on the race card. */
	const TCHAR* ControlFlagText(EOsdsFlag F, bool bSafetyCar)
	{
		switch (F)
		{
		case EOsdsFlag::Yellow: return bSafetyCar ? TEXT("SAFETY CAR") : TEXT("CAUTION");
		case EOsdsFlag::SafetyCar: return TEXT("SAFETY CAR");
		case EOsdsFlag::Vsc: return TEXT("VSC");
		case EOsdsFlag::LocalYellow: return TEXT("YELLOW · NO PASSING");
		case EOsdsFlag::DoubleYellow: return TEXT("DOUBLE YELLOW · SLOW");
		case EOsdsFlag::Red: return TEXT("RED FLAG");
		case EOsdsFlag::Blue: return TEXT("BLUE · LET IT BY");
		case EOsdsFlag::BlueCourtesy: return TEXT("FASTER CAR BEHIND");
		case EOsdsFlag::Black: return TEXT("BLACK FLAG · PENALTY");
		case EOsdsFlag::BlackOrange: return TEXT("MECHANICAL · SLOW");
		case EOsdsFlag::BlackWhite: return TEXT("WARNING");
		case EOsdsFlag::Surface: return TEXT("SLIPPERY");
		case EOsdsFlag::WhiteSlow: return TEXT("SLOW CAR AHEAD");
		case EOsdsFlag::StageEnd: return TEXT("STAGE END");
		case EOsdsFlag::Green: return TEXT("GREEN");
		default: return TEXT("");
		}
	}

	/** The fastest lap of the race (the purple of a best sector, lighter for text on glass). */
	FLinearColor FastestLapText() { return FLinearColor(0.72f, 0.52f, 1.f, 1.f); }
}

void FOsdsDriveHud::DrawRaceFlag(int32 Kind, float X, float Y, float W, float H)
{
	if (Kind >= ControlFlagBase)
	{
		const FLinearColor Yellow(1.f, 0.82f, 0.f, 1.f), Red(0.85f, 0.05f, 0.03f, 1.f), Blue(0.05f, 0.3f, 0.9f, 1.f), Black(0.02f, 0.02f, 0.02f, 1.f),
			Green(0.05f, 0.65f, 0.15f, 1.f), Orange(1.f, 0.45f, 0.f, 1.f);
		switch (EOsdsFlag(Kind - ControlFlagBase))
		{
		case EOsdsFlag::Red: RoundRect(X, Y, W, H, P(2.f), Red); return;
		case EOsdsFlag::Green: RoundRect(X, Y, W, H, P(2.f), Green); return;
		case EOsdsFlag::Blue: RoundRect(X, Y, W, H, P(2.f), Blue); return;
		case EOsdsFlag::BlueCourtesy:
			// Blue with a yellow stripe (GCR 6.1.1 C).
			RoundRect(X, Y, W, H, P(2.f), Blue);
			RoundRect(X, Y + 0.4f * H, W, 0.2f * H, 0.f, Yellow);
			return;
		case EOsdsFlag::Black: RoundRect(X, Y, W, H, P(2.f), Black); return;
		case EOsdsFlag::BlackOrange:
			RoundRect(X, Y, W, H, P(2.f), Black);
			RoundRect(X + 0.3f * W, Y + 0.2f * H, 0.4f * W, 0.6f * H, P(4.f), Orange);
			return;
		case EOsdsFlag::BlackWhite:
			RoundRect(X, Y, W, H, P(2.f), White());
			RoundRect(X, Y, 0.5f * W, H, 0.f, Black);
			return;
		case EOsdsFlag::WhiteSlow: RoundRect(X, Y, W, H, P(2.f), White()); return;
		case EOsdsFlag::Surface:
			// Yellow with red stripes (Appendix H 2.5.5 d).
			RoundRect(X, Y, W, H, P(2.f), Yellow);
			for (int32 i = 0; i < 3; ++i) RoundRect(X + (0.1f + 0.3f * i) * W, Y, 0.12f * W, H, 0.f, Red);
			return;
		case EOsdsFlag::StageEnd:
			// Green and white checkered (NASCAR's stage end).
			RoundRect(X, Y, W, H, P(2.f), White());
			for (int32 r = 0; r < 3; ++r) for (int32 c = 0; c < 4; ++c) if ((r + c) % 2 == 1) RoundRect(X + c * W / 4, Y + r * H / 3, W / 4, H / 3, 0.f, Green);
			return;
		default: RoundRect(X, Y, W, H, P(2.f), Yellow); return;
		}
	}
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

	FString Big, Small, Note, Why;
	const bool bSayWhy = CVarHudRaceWhy.GetValueOnGameThread() != 0;
	int32 FlagKind = 0;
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
			Small = Race->GetControl().IsTimed() ? FString::Printf(TEXT("%s · %s"), *FOsdsLapTimer::Format(Race->GetControl().GetLength().TimeLimitS), FOsdsRaceSkill::Name(Race->GetLevel()))
				: FString::Printf(TEXT("%d LAPS · %s"), Race->GetLaps(), FOsdsRaceSkill::Name(Race->GetLevel()));
		}
		else if (Phase == EOsdsRacePhase::Pacing)
		{
			// Behind the pace car: the pace to hold, then the green to wait for.
			Small = Race->GetRollPhase() == EOsdsRollPhase::Pace
				? FString::Printf(TEXT("PACE LAP · %.0f MPH · HOLD YOUR PLACE"), Race->GetStartPlan().PaceMps / OsdsRaceStart::MphToMps)
				: FString(TEXT("PACE CAR IN · GREEN IN THE ZONE"));
			Note = Race->GetSteadyLine();
			if (Race->GetPlayerFlag() == EOsdsFlag::Yellow)
			{
				Small = TEXT("YELLOW FLAG · ONE MORE PACE LAP");
				FlagKind = ControlFlagBase + int32(EOsdsFlag::Yellow);
				if (bSayWhy) Why = TEXT("Cars crashed. The green comes after one more lap.");
			}
		}
		else if (Phase == EOsdsRacePhase::Finished)
		{
			Small = TEXT("FINISHED");
			Flag = ERaceFlag::Chequered;
			if (Pos > 0)
			{
				const FString Down = OsdsRaceRules::LapsDownText(All[Pos - 1].LapsDown);
				Note = Down.IsEmpty() ? FOsdsLapTimer::Format(All[Pos - 1].FinishS) : Down;
				if (Race->GetPenaltyS() > 0.0) Note += FString::Printf(TEXT(" (with %s s penalty)"), *FOsdsRaceControl::SecondsText(Race->GetPenaltyS()));
			}
		}
		else
		{
			const FOsdsRaceControl& Rc = Race->GetControl();
			const int32 Lap = Pos > 0 ? FMath::Clamp(All[Pos - 1].LapsDone + 1, 1, Race->GetLaps()) : 1;
			// The lap, or the time left in a race to a time; overtime and the stage when they apply.
			FString LapText = Rc.IsTimed() && !Rc.IsTimeUp()
				? FString::Printf(TEXT("LAP %d · %s LEFT"), Lap, *FOsdsLapTimer::Format(Rc.GetTimeLeftS(Race->GetRaceTimeS())))
				: FString::Printf(TEXT("LAP %d/%d"), Lap, Race->GetLaps());
			if (Rc.IsOvertime()) LapText += TEXT(" · OVERTIME");
			else if (Rc.GetStages() > 0) LapText += FString::Printf(TEXT(" · STAGE %d"), FMath::Min(Rc.GetStage() + 1, Rc.GetStages()));
			const EOsdsFlag Seen = Race->GetPlayerFlag();
			if (Rc.IsNeutral())
			{
				// A caution, safety car, VSC or red flag: the flag, and what comes next.
				const TCHAR* What = Rc.GetNeutral() == EOsdsNeutral::Red ? TEXT("RED FLAG") : Rc.GetNeutral() == EOsdsNeutral::Vsc ? TEXT("VSC")
					: Rc.IsLastLap() ? (Rc.IsSafetyCar() ? TEXT("SC IN THIS LAP") : TEXT("ONE TO GO")) : Rc.IsSafetyCar() ? TEXT("SAFETY CAR") : TEXT("CAUTION");
				Small = FString::Printf(TEXT("%s · %s"), What, *LapText);
				FlagKind = ControlFlagBase + int32(Seen == EOsdsFlag::None ? EOsdsFlag::Yellow : Seen);
				if (bSayWhy) Why = Rc.GetNeutralText();
			}
			else if (Seen != EOsdsFlag::None && Seen != EOsdsFlag::Green && !Race->IsPlayerOnLastLap())
			{
				Small = FString::Printf(TEXT("%s · %s"), ControlFlagText(Seen, false), *LapText);
				FlagKind = ControlFlagBase + int32(Seen);
			}
			else if (Race->IsPlayerOnLastLap())
			{
				Small = TEXT("LAST LAP");
				// FIA races show no white flag for the last lap (Appendix H 2.5.5 f: white means a slow car).
				Flag = Race->IsFlagOut() ? ERaceFlag::Chequered : Race->GetControl().GetRules().bWhiteFlagLastLap ? ERaceFlag::White : ERaceFlag::None;
			}
			else
			{
				Small = LapText;
			}
			TArray<FString> Gaps;
			if (Race->GetGapAheadS() >= 0.0 && Pos > 1) Gaps.Add(FString::Printf(TEXT("%s ahead %s"), *All[Pos - 2].Name, *GapText(Race->GetGapAheadS())));
			if (Race->GetGapBehindS() >= 0.0 && Pos < Count) Gaps.Add(FString::Printf(TEXT("%s behind %s"), *All[Pos].Name, *GapText(Race->GetGapBehindS())));
			if (Race->GetPlayerTow() > 0.25) Gaps.Add(TEXT("DRAFT"));
			if (Race->GetPenaltyS() > 0.0) Gaps.Add(FString::Printf(TEXT("+%s s penalty"), *FOsdsRaceControl::SecondsText(Race->GetPenaltyS())));
			Note = FString::Join(Gaps, TEXT("  ·  "));
			// No passing: the car to follow, steady, instead of gaps no one may close.
			if (const FString Steady = Race->GetSteadyLine(); !Steady.IsEmpty())
			{
				Note = Steady;
				if (Race->GetPenaltyS() > 0.0) Note += FString::Printf(TEXT("  ·  +%s s penalty"), *FOsdsRaceControl::SecondsText(Race->GetPenaltyS()));
			}
		}
	}
	// With a manual gearbox the start says the gear, and says it plainly when there is none.
	if (Hud.bManual && (Phase == EOsdsRacePhase::Countdown || Phase == EOsdsRacePhase::Pacing))
	{
		Small += Hud.Gear == 0 ? FString(TEXT(" · IN NEUTRAL")) : FString::Printf(TEXT(" · GEAR %s"), *OsdsHudRules::GearText(Hud.Gear, true));
	}
	// Measured as it is drawn (digits of one width): "P12/12" is drawn wider than its plain text and ran into the next.
	const FVector2D BigSize = MeasureTabular(Big, EWeight::Black, 40.f);
	const FVector2D SmallSize = MeasureTabular(Small, EWeight::Bold, 26.f);
	const FVector2D NoteSize = Note.IsEmpty() ? FVector2D::ZeroVector : MeasureTabular(Note, EWeight::SemiBold, 22.f);
	const FVector2D WhySize = Why.IsEmpty() ? FVector2D::ZeroVector : MeasureTabular(Why, EWeight::SemiBold, 22.f);
	const float RowH = P(58.f);
	const float FlagW = P(33.f), FlagH = P(24.f);
	if (FlagKind == 0 && Flag != ERaceFlag::None) FlagKind = int32(Flag);
	const float FlagRoom = FlagKind == 0 ? 0.f : FlagW + P(14.f);
	const float W = FMath::Max(float(BigSize.X) + P(18.f) + float(SmallSize.X) + FlagRoom, float(FMath::Max(NoteSize.X, WhySize.X))) + P(36.f);
	const float H = RowH + (Note.IsEmpty() ? 0.f : NoteSize.Y + P(12.f)) + (Why.IsEmpty() ? 0.f : float(WhySize.Y) + P(Note.IsEmpty() ? 12.f : 2.f));
	// From the driver's seat the rear-view mirror hangs under the lap card: the race card goes beside
	// the lap card, to its left, not under it (a two-line lap card pushed it onto the mirror).
	const bool bBeside = IsCockpitView(Hud) && Top > 0.f && LapCardLeftX > 0.f;
	const float X = bBeside ? LapCardLeftX - P(12.f) - W : Canvas->ClipX - P(32.f) - W;
	const float Y = bBeside || Top <= 0.f ? P(28.f) : Top + P(12.f);
	Panel(X, Y, W, H, P(14.f));
	TextAt(Big, EWeight::Black, 40.f, X + P(18.f), Y + (RowH - BigSize.Y) * 0.5f, White(), 0, true);
	TextAt(Small, EWeight::Bold, 26.f, X + P(18.f) + BigSize.X + P(18.f), Y + (RowH - SmallSize.Y) * 0.5f, White(), 0, true);
	if (FlagKind != 0) DrawRaceFlag(FlagKind, X + P(18.f) + BigSize.X + P(18.f) + SmallSize.X + P(14.f), Y + (RowH - FlagH) * 0.5f, FlagW, FlagH);
	if (!Note.IsEmpty()) TextAt(Note, EWeight::SemiBold, 22.f, X + P(18.f), Y + RowH - P(4.f), White(), 0, true, false);
	if (!Why.IsEmpty()) TextAt(Why, EWeight::SemiBold, 22.f, X + P(18.f), Y + RowH - P(4.f) + (Note.IsEmpty() ? 0.f : float(NoteSize.Y) + P(2.f)), White(), 0, true, false);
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

	// The results, from the player's flag until the player opens the choices (osds.Race.ResultsStay 0: half a minute): every
	// car, its time or how far it was behind. An open menu has them itself, or covers them; once seen there they are in the
	// menu (its Race row), out of the driver's view.
	const bool bStay = Race->DoResultsStay();
	const AOsdsPlayerController* Driver = Cast<AOsdsPlayerController>(Hud.PlayerOwner);
	if (Phase != EOsdsRacePhase::Finished || Race->GetStandings().Num() == 0 || (!bStay && Race->GetFinishedForS() > 30.0)
		|| (bStay && Driver && (Driver->IsOverlayOpen() || Driver->WereResultsOpened()))) return;
	const TArray<FOsdsRaceStanding>& All = Race->GetStandings();
	const double Winner = All[0].FinishS;
	const float RowH = P(40.f), Px = 26.f;
	// Wide enough for the track's whole name beside the flag, and for the fastest lap beside the winner's time.
	const FString ResultTitle = FString::Printf(TEXT("Result: %s"), *Race->GetTrackName());
	const FString Next = !bStay ? FString() : OsdsRaceMenu::ChoicesHint(IsPadInUse());
	const float NextH = Next.IsEmpty() ? 0.f : P(40.f);
	const float W = FMath::Max3(P(640.f), float(Measure(ResultTitle, EWeight::Black, 30.f).X) + P(110.f), Next.IsEmpty() ? 0.f : float(Measure(Next, EWeight::SemiBold, 22.f).X) + P(44.f));
	const float H = P(70.f) + All.Num() * RowH + P(16.f) + NextH;
	const float X = (Canvas->ClipX - W) * 0.5f, Y = P(150.f);
	Panel(X, Y, W, H, P(16.f));
	TextAt(ResultTitle, EWeight::Black, 30.f, X + P(22.f), Y + P(18.f), White());
	if (!Next.IsEmpty()) TextAt(Next, EWeight::SemiBold, 22.f, X + P(22.f), Y + H - P(12.f) - P(32.f), White());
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
