// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsUpdateMenu.h"

#include "Gameplay/OsdsVersionCheck.h"

FString OsdsUpdateMenu::Notice(const FString& Latest, const FString& Current)
{
	return FString::Printf(TEXT("OSDS %s is ready. You have %s."), *Latest, *Current);
}

FString OsdsUpdateMenu::StartNote(EOsdsUpdateStep Step, const FString& Version, const FString& Offered)
{
	switch (Step)
	{
	case EOsdsUpdateStep::Downloading:
	case EOsdsUpdateStep::Waiting:
	case EOsdsUpdateStep::Checking: return FString::Printf(TEXT("OSDS %s is downloading."), *Version);
	case EOsdsUpdateStep::Ready: return FString::Printf(TEXT("OSDS %s is downloaded. Install it here."), *Version);
	case EOsdsUpdateStep::Failed: return TEXT("The update stopped. See why here.");
	default: return Offered;
	}
}

FString OsdsUpdateMenu::News(EOsdsUpdateStep Step, const FString& Version)
{
	if (Step == EOsdsUpdateStep::Ready) return FString::Printf(TEXT("OSDS %s is downloaded. Install it from the menu when you like."), *Version);
	return Step == EOsdsUpdateStep::Failed ? FString(TEXT("The update stopped. The menu says why.")) : FString();
}

FString OsdsUpdateMenu::VersionText()
{
	return TEXT("OSDS ") + UOsdsVersionSubsystem::CurrentVersion();
}

OsdsUpdateMenu::FPage OsdsUpdateMenu::Make(const FView& V)
{
	using EIcon = OsdsTheme::EIcon;
	FPage P;
	FString Card, CardTitle;
	auto Add = [&P](EOsdsUpdateRow Row, EIcon Icon, const TCHAR* Title, const FString& Note)
	{
		FRow R;
		R.Row = Row;
		R.Item.Icon = Icon;
		R.Item.Title = Title;
		R.Item.Note = Note;
		P.Rows.Add(R);
	};
	if (V.State != EOsdsVersionState::Newer)
	{
		P.Title = TEXT("OSDS ") + V.Current;
		CardTitle = P.Title;
		switch (V.State)
		{
		case EOsdsVersionState::Asking: P.Help = TEXT("Asking GitHub for the newest version."); break;
		case EOsdsVersionState::UpToDate: P.Help = TEXT("You have the newest version."); break;
		case EOsdsVersionState::NoAnswer: P.Help = TEXT("GitHub did not answer. The game works without it."); break;
		default: P.Help = TEXT("The game has not looked for a new version."); break;
		}
		Card = TEXT("This is the version you have. A check sends one question to GitHub and nothing about you.");
		Add(EOsdsUpdateRow::Back, EIcon::Back, TEXT("Back"), TEXT("Back to the menu"));
		if (V.State != EOsdsVersionState::Asking) Add(EOsdsUpdateRow::CheckNow, EIcon::Search, TEXT("Check now"), TEXT("Ask GitHub for the newest version"));
		Add(EOsdsUpdateRow::WhatsNew, EIcon::Star, TEXT("Release page"), TEXT("Opens in your web browser"));
	}
	else
	{
		CardTitle = TEXT("OSDS ") + V.Offer.Version;
		const FString News = V.Offer.WhatsNew.IsEmpty() ? FString() : TEXT("New: ") + V.Offer.WhatsNew + TEXT("\n\n");
		const FString Size = OsdsUpdate::SizeText(V.Offer.Size);
		P.Title = FString::Printf(TEXT("OSDS %s is ready"), *V.Offer.Version);
		P.Help = FString::Printf(TEXT("You have %s."), *V.Current);
		if (V.Step == EOsdsUpdateStep::Ready || V.Step == EOsdsUpdateStep::Started)
		{
			P.Title = FString::Printf(TEXT("Install OSDS %s now?"), *V.Offer.Version);
			P.Help = !V.Problem.IsEmpty() ? FString(TEXT("The update did not start.")) : V.bInRace ? FString(TEXT("This closes the game and ends your race.")) : FString(TEXT("This closes the game for a few minutes."));
			Card = (V.Problem.IsEmpty() ? News : V.Problem + TEXT("\n\n"))
				+ TEXT("The game closes, the setup puts the new version in the same folder, and the game starts again. Your settings, lap times and cars stay. Windows may ask for permission for a Microsoft part.");
			// First, so that a stray A closes nothing.
			Add(EOsdsUpdateRow::Later, EIcon::Drive, TEXT("Later"), TEXT("Keep the download and play on"));
			if (V.Step == EOsdsUpdateStep::Ready) Add(EOsdsUpdateRow::Install, EIcon::Star, TEXT("Close and install"), TEXT("The game starts again after it"));
			Add(EOsdsUpdateRow::Cancel, EIcon::Back, TEXT("Delete the download"), TEXT("Stay on the version you have"));
		}
		else if (V.Step == EOsdsUpdateStep::Downloading || V.Step == EOsdsUpdateStep::Waiting || V.Step == EOsdsUpdateStep::Checking)
		{
			P.Title = FString::Printf(TEXT("Getting OSDS %s"), *V.Offer.Version);
			Card = News + TEXT("It goes on while you play. When it is done, the game asks you before it installs anything.");
			Add(EOsdsUpdateRow::KeepPlaying, EIcon::Drive, TEXT("Keep playing"), TEXT("The download goes on"));
			Add(EOsdsUpdateRow::Cancel, EIcon::Back, TEXT("Cancel"), TEXT("Stop, and delete what is here"));
		}
		else if (V.bCanUpdate)
		{
			const bool bFailed = V.Step == EOsdsUpdateStep::Failed;
			if (bFailed) P.Help += TEXT(" The update stopped.");
			else P.Help += FString::Printf(TEXT(" The download is %s."), *Size);
			Card = (V.Problem.IsEmpty() ? FString() : V.Problem + TEXT("\n\n")) + News
				+ FString::Printf(TEXT("Update now downloads the setup from GitHub (%s) and checks it. The game asks you before it closes and installs it. Your settings, lap times and cars stay."), *Size);
			Add(EOsdsUpdateRow::Update, EIcon::Star, bFailed ? TEXT("Try again") : TEXT("Update now"), FString::Printf(TEXT("Download %s, while you play"), *Size));
			Add(EOsdsUpdateRow::Later, EIcon::Drive, TEXT("Later"), TEXT("It stays in Settings, Game version"));
			if (bFailed) Add(EOsdsUpdateRow::Cancel, EIcon::Back, TEXT("Delete the download"), TEXT("What has come so far"));
		}
		else
		{
			const FString Advice = OsdsUpdate::Advice(V.Kind);
			Card = News + (Advice.IsEmpty() ? FString(TEXT("The game cannot get this one by itself. Open the download page, get the setup and run it. It updates this copy.")) : Advice);
			Add(EOsdsUpdateRow::Page, EIcon::Star, TEXT("Open the download page"), TEXT("In your web browser"));
			Add(EOsdsUpdateRow::Later, EIcon::Drive, TEXT("Later"), TEXT("It stays in Settings, Game version"));
		}
		if (P.Rows[0].Row != EOsdsUpdateRow::Page) Add(EOsdsUpdateRow::WhatsNew, EIcon::Star, TEXT("See what's new"), TEXT("Opens the release page in your web browser"));
	}
	// One card for every row: the screen is about one thing.
	for (FRow& R : P.Rows)
	{
		R.Item.Detail = Card;
		R.Item.DetailTitle = CardTitle;
	}
	return P;
}
