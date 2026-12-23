// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsStartScreen.h"

#include "Gameplay/OsdsPreferences.h"
#include "Gameplay/OsdsQuickRace.h"
#include "Gameplay/OsdsRaceSeason.h"
#include "Gameplay/OsdsRaceSeries.h"
#include "Gameplay/OsdsRaceSubsystem.h"
#include "Gameplay/OsdsUpdateMenu.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "World/OsdsTracks.h"

namespace OsdsStartScreen
{
	bool WantsFor(const FString& CommandLine)
	{
		// What only scripts and test runs pass. A prefix: -ExecCmds=..., -testexit=...
		static const TCHAR* ScriptFlags[] = {
			TEXT("osds"), TEXT("unattended"), TEXT("nullrhi"), TEXT("renderoffscreen"), TEXT("execcmds"), TEXT("testexit"),
			TEXT("run="), TEXT("benchmark"), TEXT("dumpmovie"), TEXT("dpcvars"), TEXT("nopause"), TEXT("server"), TEXT("buildmachine"),
			TEXT("trace"), TEXT("deterministic"), TEXT("usefixedtimestep"), TEXT("gauntlet"), TEXT("stdout"),
		};
		const FString Line = CommandLine.ToLower();
		for (int32 i = 0; i < Line.Len(); ++i)
		{
			const TCHAR Before = i > 0 ? Line[i - 1] : TEXT(' ');
			// A flag starts a word (a quote may stand before it); a dash inside a path or a name is not one.
			if (Line[i] == TEXT('-') && (FChar::IsWhitespace(Before) || Before == TEXT('"') || Before == TEXT('\'')))
			{
				int32 At = i + 1;
				while (At < Line.Len() && Line[At] == TEXT('-')) ++At;
				const FStringView Rest = FStringView(Line).RightChop(At);
				for (const TCHAR* Flag : ScriptFlags) if (Rest.StartsWith(Flag)) return false;
			}
			// "/Engine/Maps/Entry?game=...": another game mode or options asked for.
			else if (Line[i] == TEXT('?')) return false;
		}
		return true;
	}

	bool WantsNow()
	{
		// -OsdsStartScreen: show it whatever else is on the command line (captures of the menu).
		if (!GIsAutomationTesting && !GIsEditor && FApp::CanEverRender() && FParse::Param(FCommandLine::Get(), TEXT("OsdsStartScreen"))) return true;
		return !GIsAutomationTesting && !GIsEditor && !IsRunningCommandlet() && !FApp::IsUnattended() && FApp::CanEverRender()
			&& WantsFor(FCommandLine::Get()) && IsEnabled();
	}

	bool IsEnabled()
	{
		return OsdsPreferences::GetBool(TEXT("start_screen"), true);
	}

	void SetEnabled(bool bEnabled)
	{
		OsdsPreferences::SetBool(TEXT("start_screen"), bEnabled);
	}

	TArray<FRow> Rows(const FString& LastPlace, const FString& CarName, const FString& UpdateNotice)
	{
		TArray<FRow> Out;
		auto Add = [&Out](EOsdsStartRow Row, OsdsTheme::EIcon Icon, const TCHAR* Title, const FString& Note)
		{
			FRow R;
			R.Row = Row;
			R.Item.Icon = Icon;
			R.Item.Title = Title;
			R.Item.Note = Note;
			Out.Add(R);
		};
		const bool bLast = !LastPlace.IsEmpty();
		const FString In = CarName.IsEmpty() ? FString() : FString::Printf(TEXT(" · %s"), *CarName);
		Add(EOsdsStartRow::Continue, OsdsTheme::EIcon::Drive, bLast ? TEXT("Continue") : TEXT("Drive"), (bLast ? LastPlace : FString(TEXT("Start on a road somewhere in the US"))) + In);
		if (!UpdateNotice.IsEmpty()) Add(EOsdsStartRow::Update, OsdsTheme::EIcon::Star, TEXT("Update OSDS"), UpdateNotice);
		Add(EOsdsStartRow::Race, OsdsTheme::EIcon::Flag, TEXT("Race"), TEXT("You choose the track, the laps and the other cars"));
		if (OsdsQuickRace::All().Num() > 0)
		{
			const FOsdsQuickRace& Quick = OsdsQuickRace::All()[0];
			if (const FOsdsTrack* Track = OsdsTracks::Find(Quick.TrackId))
			{
				// With the laps it has now: the player's, once they chose.
				const int32 Laps = UOsdsRaceSubsystem::LengthFor(*Track, Quick.CarId, Quick.Id, nullptr).Laps;
				Add(EOsdsStartRow::QuickRace, OsdsTheme::EIcon::Flag, *Quick.TitleAt(Laps), Quick.Note(Track->Name, Laps));
			}
		}
		if (OsdsRaceSeason::IsOn() && OsdsRaceSeason::All().Num() > 0)
		{
			const FOsdsSeasonBook& Book = FOsdsSeasonBook::Get();
			const FOsdsSeasonPlan* Season = OsdsRaceSeason::Find(Book.GetCurrent());
			const int32 Next = Season ? Book.Next(*Season) : 0;
			Add(EOsdsStartRow::Season, OsdsTheme::EIcon::Flag, TEXT("Season"), !Season || Next == 0 ? FString(TEXT("A set of races with a points table"))
				: Season->Races.IsValidIndex(Next) ? FString::Printf(TEXT("%s · next: race %d of %d"), *Season->Title, Next + 1, Season->Races.Num())
				: FString::Printf(TEXT("%s · finished"), *Season->Title));
		}
		Add(EOsdsStartRow::FreeDrive, OsdsTheme::EIcon::Search, TEXT("Free drive"), TEXT("Pick any place and drive there"));
		Add(EOsdsStartRow::RaceTracks, OsdsTheme::EIcon::Flag, TEXT("Race tracks"), TEXT("Ovals and road courses across the US"));
		Add(EOsdsStartRow::RoadTrip, OsdsTheme::EIcon::Map, TEXT("Road trip"), TEXT("Drive to a place you pick, or to a surprise town"));
		Add(EOsdsStartRow::Logbook, OsdsTheme::EIcon::Star, TEXT("Logbook"), TEXT("How far you have driven, and your medals"));
		Add(EOsdsStartRow::Settings, OsdsTheme::EIcon::Wrench, TEXT("Settings"), TEXT("Sound, screen, controls and graphics"));
		Add(EOsdsStartRow::Credits, OsdsTheme::EIcon::Star, TEXT("Credits and legal"), TEXT("Who made it, privacy and safety"));
		Add(EOsdsStartRow::Quit, OsdsTheme::EIcon::Back, TEXT("Quit"), TEXT("Back to the desktop"));
		return Out;
	}

	TSharedRef<SOsdsListMenu> Build(const TArray<FRow>& Rows, EOsdsStartRow Selected, bool bPad,
		TFunction<void(EOsdsStartRow)> OnChoose, TFunction<void()> OnBack)
	{
		TArray<SOsdsListMenu::FItem> Items;
		TArray<EOsdsStartRow> Ids;
		for (const FRow& R : Rows)
		{
			Items.Add(R.Item);
			Ids.Add(R.Row);
		}
		return SNew(SOsdsListMenu)
			.Title(TEXT("OSDS"))
			.Help(TEXT("Where do you want to drive?"))
			.Footer(OsdsUpdateMenu::VersionText())
			.Items(Items)
			.Row(FMath::Max(Ids.Find(Selected), 0))
			.Backdrop(0.62f)
			.bPad(bPad)
			.OnChoose_Lambda([Ids, OnChoose = MoveTemp(OnChoose)](int32 Index) { if (Ids.IsValidIndex(Index)) OnChoose(Ids[Index]); })
			.OnBack_Lambda([OnBack = MoveTemp(OnBack)]() { OnBack(); });
	}
}
