// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsRaceMenu.h"

#include "Gameplay/OsdsControls.h"
#include "Gameplay/OsdsLapTimer.h"
#include "Gameplay/OsdsRaceControl.h"
#include "Gameplay/OsdsRaceDriver.h"
#include "Gameplay/OsdsRaceSeries.h"
#include "World/OsdsTracks.h"

namespace
{
	SOsdsListMenu::FItem MenuItem(OsdsTheme::EIcon Icon, const FString& Title, const FString& Note, const FString& Value = FString())
	{
		SOsdsListMenu::FItem Item;
		Item.Icon = Icon;
		Item.Title = Title;
		Item.Note = Note;
		Item.Value = Value;
		return Item;
	}

	SOsdsListMenu::FItem DriversItem(int32 Level)
	{
		return MenuItem(OsdsTheme::EIcon::Star, TEXT("Drivers"), TEXT("How good the other drivers are, Rookie to Ace. Choose it to change it."), FOsdsRaceSkill::Name(Level));
	}
}

TArray<SOsdsListMenu::FItem> OsdsRaceMenu::SetupItems(const FSetup& S)
{
	using OsdsTheme::EIcon;
	TArray<SOsdsListMenu::FItem> Items;
	for (const ESetupRow Row : SetupRows(S.bLapsFirst))
	{
		switch (Row)
		{
		case ESetupRow::Start:
			Items.Add(MenuItem(EIcon::Flag, TEXT("Start the race"), FString::Printf(TEXT("%d %s like yours at %s. You start last."), S.Cars, S.Cars == 1 ? TEXT("car") : TEXT("cars"), *S.Track), S.RaceValue));
			break;
		case ESetupRow::Track: Items.Add(MenuItem(EIcon::Map, TEXT("Track"), S.Place, S.Track)); break;
		case ESetupRow::Cars: Items.Add(MenuItem(EIcon::Star, TEXT("Cars"), TEXT("How many cars race against you (1 to 11). Choose it to change it."), FString::FromInt(S.Cars))); break;
		case ESetupRow::Drivers: Items.Add(DriversItem(S.Level)); break;
		case ESetupRow::Length: Items.Add(MenuItem(EIcon::Star, TEXT("Length"), S.LengthNote, S.LengthValue)); break;
		case ESetupRow::Laps:
			Items.Add(S.bLapsFirst ? LapsItem(S.LengthNote, S.RaceValue)
				: MenuItem(EIcon::Star, TEXT("Own laps"), TEXT("Laps of a race of your own length (the Length row on Own laps). Choose it to change it."), FString::FromInt(S.Laps)));
			break;
		}
	}
	return Items;
}

TArray<OsdsRaceMenu::ESetupRow> OsdsRaceMenu::SetupRows(bool bLapsFirst)
{
	if (bLapsFirst) return { ESetupRow::Start, ESetupRow::Laps, ESetupRow::Track, ESetupRow::Cars, ESetupRow::Drivers };
	return { ESetupRow::Start, ESetupRow::Track, ESetupRow::Cars, ESetupRow::Drivers, ESetupRow::Length, ESetupRow::Laps };
}

int32 OsdsRaceMenu::SetupRowAt(bool bLapsFirst, ESetupRow Row)
{
	return FMath::Max(SetupRows(bLapsFirst).Find(Row), 0);
}

SOsdsListMenu::FItem OsdsRaceMenu::LapsItem(const FString& Note, const FString& Value)
{
	return MenuItem(OsdsTheme::EIcon::Star, TEXT("How many laps"), Note, Value);
}

FString OsdsRaceMenu::LapsNote(const FOsdsRaceLength& Length, int32 Full)
{
	if (Length.IsTimed()) return TEXT("A race to a time. Left or right: laps instead.");
	const FString Stages = FString::JoinBy(Length.StageEnds, TEXT(" and "), [](int32 S) { return FString::FromInt(S); });
	// Short: the row has the laps and the minutes at its right, and the hints below say how to change them.
	if (Stages.IsEmpty()) return FString::Printf(TEXT("Left or right: 1 to %d, the full race"), Full);
	return FString::Printf(TEXT("Full race: %d. %s %s"), Full, Length.StageEnds.Num() == 1 ? TEXT("A stage ends on lap") : TEXT("Stages end on laps"), *Stages);
}

TArray<SOsdsListMenu::FItem> OsdsRaceMenu::QuickItems(const FString& StartNote, int32 Level, const FString& LapsNote, const FString& LapsValue)
{
	return { MenuItem(OsdsTheme::EIcon::Flag, TEXT("Start the race"), StartNote, LapsValue), LapsItem(LapsNote, LapsValue), DriversItem(Level) };
}

TArray<OsdsRaceMenu::ESeasonRow> OsdsRaceMenu::SeasonRows(const FSeason& S)
{
	TArray<ESeasonRow> Rows;
	if (!S.RaceTitle.IsEmpty()) Rows = { ESeasonRow::Race, ESeasonRow::Laps, ESeasonRow::Drivers };
	if (S.bBegun) Rows.Add(ESeasonRow::Restart);
	if (S.bOthers) Rows.Add(ESeasonRow::Others);
	return Rows;
}

TArray<SOsdsListMenu::FItem> OsdsRaceMenu::SeasonItems(const FSeason& S)
{
	using OsdsTheme::EIcon;
	TArray<SOsdsListMenu::FItem> Items;
	for (const ESeasonRow Row : SeasonRows(S))
	{
		switch (Row)
		{
		case ESeasonRow::Race: Items.Add(MenuItem(EIcon::Flag, S.RaceTitle, S.RaceNote)); break;
		case ESeasonRow::Laps: Items.Add(LapsItem(S.LapsNote, S.LapsValue)); break;
		case ESeasonRow::Drivers: Items.Add(MenuItem(EIcon::Star, TEXT("Drivers"), TEXT("Rookie to Ace"), FOsdsRaceSkill::Name(S.Level))); break;
		case ESeasonRow::Restart: Items.Add(MenuItem(EIcon::Star, TEXT("Start over"), TEXT("The season again from its first race"))); break;
		case ESeasonRow::Others: Items.Add(MenuItem(EIcon::Map, TEXT("Other seasons"), TEXT("Each keeps its own points"))); break;
		}
	}
	for (SOsdsListMenu::FItem& I : Items)
	{
		I.DetailTitle = S.TableTitle;
		I.Detail = S.Table;
	}
	return Items;
}

FString OsdsRaceMenu::LengthText(const FOsdsRaceLength& Length, double LapS)
{
	if (Length.IsTimed()) return FString::Printf(TEXT("%.0f min"), Length.TimeLimitS / 60.0);
	const FString Laps = FString::Printf(TEXT("%d %s"), Length.Laps, Length.Laps == 1 ? TEXT("lap") : TEXT("laps"));
	return LapS > 0.0 ? FString::Printf(TEXT("%s · about %d min"), *Laps, FMath::Max(FMath::RoundToInt32(Length.Laps * LapS / 60.0), 1)) : Laps;
}

bool OsdsRaceMenu::CanRaceAt(const FOsdsTrack& Track)
{
	return Track.IsRaceway() && Track.bHasBearing && Track.CourseLonLat.Num() >= 8;
}

const FOsdsTrack* OsdsRaceMenu::TrackToOffer(const FString& ChosenId, const FString& LastId, double Lon, double Lat)
{
	for (const FString& Id : { ChosenId, LastId })
	{
		const FOsdsTrack* T = Id.IsEmpty() ? nullptr : OsdsTracks::Find(Id);
		if (T && CanRaceAt(*T)) return T;
	}
	// The curated tracks only: their widths, banking and lines are checked.
	const FOsdsTrack* Best = nullptr;
	double BestD2 = TNumericLimits<double>::Max();
	const double Kx = FMath::Cos(FMath::DegreesToRadians(Lat));
	for (const FOsdsTrack& T : OsdsTracks::All())
	{
		if (!CanRaceAt(T)) continue;
		const double D2 = FVector2d((T.StartLon - Lon) * Kx, T.StartLat - Lat).SizeSquared();
		if (D2 < BestD2) { BestD2 = D2; Best = &T; }
	}
	return Best;
}

int32 OsdsRaceMenu::PlacesGained(const FResult& R)
{
	return R.Place > 0 && R.GridPlace > 0 ? R.GridPlace - R.Place : 0;
}

FString OsdsRaceMenu::Headline(const FResult& R)
{
	FString Out = FString::Printf(TEXT("P%d of %d"), FMath::Max(R.Place, 1), FMath::Max(R.Cars, 1));
	if (R.BestLapS > 0.0) Out += FString::Printf(TEXT(" · best lap %s"), *FOsdsLapTimer::Format(R.BestLapS));
	if (const int32 Gained = PlacesGained(R); Gained != 0)
	{
		const int32 N = FMath::Abs(Gained);
		Out += FString::Printf(TEXT(" · %d %s %s"), N, N == 1 ? TEXT("place") : TEXT("places"), Gained > 0 ? TEXT("gained") : TEXT("lost"));
	}
	return Out;
}

FString OsdsRaceMenu::Tip(const FResult& R)
{
	// What cost the most first: penalties, laps, pace, then the drivers' level.
	if (R.PenaltyS > 0.0)
	{
		// Named by the larger share: a cut corner that only brought a warning cost no time.
		return R.LimitsS >= R.PenaltyS - R.LimitsS
			? FString::Printf(TEXT("Tip: penalties cost you %s s. Keep two wheels on the track."), *FOsdsRaceControl::SecondsText(R.PenaltyS))
			: FString::Printf(TEXT("Tip: penalties cost you %s s. Hold your place until the green, and under yellow."), *FOsdsRaceControl::SecondsText(R.PenaltyS));
	}
	if (R.LapsDown > 0) return R.Level > 1 ? TEXT("Tip: choose easier drivers in Change race, and build up from there.") : TEXT("Tip: do a few hot laps alone first, from the start box.");
	if (R.Place == 1) return R.Level < 5 ? TEXT("Tip: you won. Choose better drivers in Change race.") : TEXT("Tip: you beat the best drivers. Try a longer race, or more cars.");
	if (R.BestLapS > 0.0 && R.FastestLapS > 0.0 && R.BestLapS > 1.01 * R.FastestLapS)
	{
		return FString::Printf(TEXT("Tip: your best lap was %.1f s off the fastest. %s"), R.BestLapS - R.FastestLapS,
			R.bOval ? TEXT("Turn smoothly and use the whole track out of the turn.") : TEXT("Brake in a straight line, then use the whole track out of the corner."));
	}
	return R.bOval ? TEXT("Tip: your pace is there. Follow close to use the draft, then pull out to pass.") : TEXT("Tip: your pace is there. Stay close out of the corner and pass on the straight.");
}

bool OsdsRaceMenu::PausesAt(double SpeedMps)
{
	constexpr double HeldUnderMps = 2.0; // a walk (estimate): the brakes stop it within a car's length
	return SpeedMps > HeldUnderMps;
}

FString OsdsRaceMenu::ChoicesHint(bool bPad)
{
	return FString::Printf(TEXT("Stop, or press %s: race again, change race, free drive"),
		*OsdsControls::Name(TEXT("ToggleAtlas"), bPad ? OsdsControls::EDevice::Pad : OsdsControls::EDevice::Keyboard));
}

FString OsdsRaceMenu::ClosedHint(bool bPad)
{
	return FString::Printf(TEXT("Results and race again: %s, then Race"),
		*OsdsControls::Name(TEXT("ToggleAtlas"), bPad ? OsdsControls::EDevice::Pad : OsdsControls::EDevice::Keyboard));
}

TArray<SOsdsListMenu::FItem> OsdsRaceMenu::ResultItems(const FString& TrackName, const FString& Table, bool bSeason)
{
	using OsdsTheme::EIcon;
	TArray<SOsdsListMenu::FItem> Items = {
		bSeason ? MenuItem(EIcon::Flag, TEXT("On with the season"), TEXT("The points table and the next race")) : MenuItem(EIcon::Flag, TEXT("Race again"), TEXT("The same race, from the grid")),
		MenuItem(EIcon::Star, TEXT("Change race"), TEXT("Another track, other cars or another length")),
		MenuItem(EIcon::Drive, TEXT("Free drive"), TEXT("The race cars go. The start box works again.")) };
	for (SOsdsListMenu::FItem& I : Items)
	{
		I.DetailTitle = TrackName;
		I.Detail = Table;
	}
	return Items;
}
