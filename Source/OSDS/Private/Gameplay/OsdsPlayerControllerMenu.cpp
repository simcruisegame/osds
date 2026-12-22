// Copyright OSDS contributors. All Rights Reserved.

// The pause menu and the GPS screens of AOsdsPlayerController (2.0.2). The
// rows call the controller's own settings, with the same console variables and
// preference keys as the road atlas's settings.

#include "Gameplay/OsdsPlayerController.h"

#include "Containers/Ticker.h"
#include "Live/OsdsSavedPlaces.h"
#include "Gameplay/OsdsControls.h"
#include "Gameplay/OsdsControlsUI.h"
#include "Gameplay/OsdsLapBook.h"
#include "Gameplay/OsdsLegal.h"
#include "Gameplay/OsdsLogbook.h"
#include "Gameplay/OsdsMedals.h"
#include "Gameplay/OsdsStartScreen.h"
#include "Gameplay/OsdsTripSubsystem.h"
#include "OsdsGameInstance.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"

#include "Engine/World.h"
#include "Environment/OsdsGraphics.h"
#include "OsdsUpscaler.h"
#include "Framework/Application/IInputProcessor.h"
#include "Framework/Application/SlateApplication.h"
#include "Gameplay/OsdsAtlasUI.h"
#include "Gameplay/OsdsDriveHud.h"
#include "Gameplay/OsdsPhysicsView.h"
#include "Gameplay/OsdsFamousRoads.h"
#include "World/OsdsTracks.h"
#include "Gameplay/OsdsFeatures.h"
#include "Gameplay/OsdsGameMode.h"
#include "Gameplay/OsdsHUD.h"
#include "Gameplay/OsdsPauseMenu.h"
#include "Gameplay/OsdsPlayerCameraManager.h"
#include "World/OsdsCellContext.h"
#include "Gameplay/OsdsPreferences.h"
#include "Gameplay/OsdsQuickRace.h"
#include "Gameplay/OsdsRaceMenu.h"
#include "Gameplay/OsdsRaceSubsystem.h"
#include "Gameplay/OsdsRaceSeries.h"
#include "Gameplay/OsdsRoutePlanner.h"
#include "Gameplay/OsdsRouteSubsystem.h"
#include "Gameplay/OsdsVersionCheck.h"
#include "Gameplay/OsdsInputTape.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Live/OsdsLiveWorldSubsystem.h"
#include "Vehicle/OsdsVehicle.h"

namespace
{
	bool MenuAutoClutchOn()
	{
		const IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Gearbox.AutoClutch"));
		return !Var || Var->GetInt() != 0;
	}

	/** The driving update's traffic switch (ChangeSetting 13) and seat menu (OpenSeatMenu) are on main. */
	constexpr bool bTrafficSettingReady() { return true; }
	constexpr bool bSeatMenuReady() { return true; }

	float MenuVar(const TCHAR* Name, float Default = 1.f)
	{
		const IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name);
		return Var ? Var->GetFloat() : Default;
	}

	/** One step up or down a ladder of values (no wrap), remembered under the atlas's key. */
	void StepLadder(const TCHAR* Name, const TArray<float>& Ladder, int32 Dir, float Stock, const TCHAR* Key, float PrefScale)
	{
		const float Now = MenuVar(Name);
		int32 Index = 0;
		for (int32 i = 0; i < Ladder.Num(); ++i) if (FMath::Abs(Ladder[i] - Now) < FMath::Abs(Ladder[Index] - Now)) Index = i;
		float Next = Ladder[FMath::Clamp(Index + (Dir > 0 ? 1 : Dir < 0 ? -1 : 0), 0, Ladder.Num() - 1)];
		if (Dir == 2 && Stock >= 0.f) Next = Stock;
		if (Dir == 0) Next = Ladder[(Index + 1) % Ladder.Num()];
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name)) Var->Set(Next, ECVF_SetByCode);
		OsdsPreferences::SetInt(Key, FMath::RoundToInt(Next * PrefScale));
	}

	float Along(const TArray<float>& Ladder, float Value)
	{
		return Ladder.Num() > 1 ? FMath::Clamp((Value - Ladder[0]) / (Ladder.Last() - Ladder[0]), 0.f, 1.f) : 0.f;
	}

	const TArray<float>& HeadLadder() { static const TArray<float> L = { 0.f, 0.25f, 0.5f, 0.75f, 1.f }; return L; }
	const TArray<float>& VolumeLadder() { static const TArray<float> L = { 0.f, 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f, 1.f }; return L; }
	const TArray<float>& RumbleLadder() { static const TArray<float> L = { 0.f, 0.3f, 0.6f, 1.f }; return L; }
	const TArray<float>& SteerLadder() { static const TArray<float> L = { 0.6f, 0.8f, 1.f, 1.25f, 1.5f }; return L; }
	const TArray<float>& DeadLadder() { static const TArray<float> L = { 0.f, 0.05f, 0.1f, 0.15f }; return L; }
	const TArray<float>& ScreenLadder() { static const TArray<float> L = { 13.3f, 14.f, 15.6f, 17.3f, 24.f, 27.f, 32.f, 43.f, 55.f, 65.f }; return L; }
	const TArray<float>& EyeLadder() { static const TArray<float> L = { 40.f, 50.f, 60.f, 70.f, 80.f, 100.f, 150.f, 200.f, 250.f }; return L; }

	float LadderFraction(const TArray<float>& Ladder, float Value)
	{
		// Even steps along the track, whatever the values.
		int32 Index = 0;
		for (int32 i = 0; i < Ladder.Num(); ++i) if (FMath::Abs(Ladder[i] - Value) < FMath::Abs(Ladder[Index] - Value)) Index = i;
		return Ladder.Num() > 1 ? static_cast<float>(Index) / (Ladder.Num() - 1) : 0.f;
	}
}

/**
 * Sees every pad, key and mouse event before Slate routes it: which device the player
 * uses now (the hints and the mouse cursor follow it), whether the pad's Menu button
 * is down (Menu closes every screen, B goes back one), and, while a screen is open,
 * puts the pad's focus back on it if it was lost, so a pad press always reaches it.
 * It never takes an event.
 */
class FOsdsMenuInput : public IInputProcessor
{
public:
	explicit FOsdsMenuInput(AOsdsPlayerController* InOwner) : Owner(InOwner) {}

	bool bMenuDown = false;
	/** Keys pressed, or held on, while a screen was open, and not let go since. */
	TSet<FKey> HeldFromScreen;

	virtual void Tick(const float DeltaTime, FSlateApplication& SlateApp, TSharedRef<ICursor> Cursor) override {}

	virtual bool HandleKeyDownEvent(FSlateApplication& SlateApp, const FKeyEvent& InKeyEvent) override
	{
		AOsdsPlayerController* PC = Owner.Get();
		if (!PC) return false;
		const bool bPad = InKeyEvent.GetKey().IsGamepadKey();
		if (InKeyEvent.GetKey() == EKeys::Gamepad_Special_Right) bMenuDown = true;
		if (PC->IsOverlayOpen()) HeldFromScreen.Add(InKeyEvent.GetKey());
		// A new press in the drive: also forgets a key whose release another window got.
		else if (!InKeyEvent.IsRepeat()) HeldFromScreen.Reset();
		PC->NotePadUse(bPad);
		if (bPad && PC->IsOverlayOpen()) PC->RefocusOverlay();
		return false;
	}

	virtual bool HandleKeyUpEvent(FSlateApplication& SlateApp, const FKeyEvent& InKeyEvent) override
	{
		if (InKeyEvent.GetKey() == EKeys::Gamepad_Special_Right) bMenuDown = false;
		HeldFromScreen.Remove(InKeyEvent.GetKey());
		return false;
	}

	virtual bool HandleAnalogInputEvent(FSlateApplication& SlateApp, const FAnalogInputEvent& InAnalogInputEvent) override
	{
		AOsdsPlayerController* PC = Owner.Get();
		if (PC && FMath::Abs(InAnalogInputEvent.GetAnalogValue()) > 0.5f && InAnalogInputEvent.GetKey().IsGamepadKey())
		{
			PC->NotePadUse(true);
			if (PC->IsOverlayOpen()) PC->RefocusOverlay();
		}
		return false;
	}

	virtual bool HandleMouseMoveEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent) override
	{
		AOsdsPlayerController* PC = Owner.Get();
		if (PC && OsdsTheme::IsRealMouseMove(MouseEvent)) PC->NotePadUse(false);
		return false;
	}

	virtual bool HandleMouseButtonDownEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent) override
	{
		if (AOsdsPlayerController* PC = Owner.Get()) PC->NotePadUse(false);
		return false;
	}

	virtual const TCHAR* GetDebugName() const override { return TEXT("OsdsMenuInput"); }

private:
	TWeakObjectPtr<AOsdsPlayerController> Owner;
};

void AOsdsPlayerController::StartMenuInput()
{
	OsdsTheme::EnsurePadWatcher();
	if (MenuInput.IsValid() || !FSlateApplication::IsInitialized()) return;
	MenuInput = MakeShared<FOsdsMenuInput>(this);
	FSlateApplication::Get().RegisterInputPreProcessor(MenuInput);
}

void AOsdsPlayerController::StopMenuInput()
{
	if (MenuInput.IsValid() && FSlateApplication::IsInitialized()) FSlateApplication::Get().UnregisterInputPreProcessor(MenuInput);
	MenuInput.Reset();
}

bool AOsdsPlayerController::IsMenuButtonDown() const
{
	return MenuInput.IsValid() && MenuInput->bMenuDown;
}

bool AOsdsPlayerController::IsMenuKeyStillHeld() const
{
	if (!MenuInput.IsValid()) return false;
	for (const FKey& Key : MenuInput->HeldFromScreen)
	{
		const int32 Does = OsdsControls::RowOfKey(Key);
		if (Key == EKeys::Escape || (Does != INDEX_NONE && OsdsControls::Rows()[Does].Action == FName(TEXT("ToggleAtlas")))) return true;
	}
	return false;
}

void AOsdsPlayerController::NotePadUse(bool bPad)
{
	bUsingGamepad = bPad;
	OsdsTheme::SetPadInUse(bPad);
	// The cursor shows for the mouse and hides while the pad drives the screens.
	if (IsOverlayOpen()) bShowMouseCursor = !bPad;
}

void AOsdsPlayerController::RefocusOverlay()
{
	const TSharedPtr<SWidget> Overlay = OverlayWidget;
	if (!Overlay.IsValid() || !FSlateApplication::IsInitialized()) return;
	FSlateApplication& App = FSlateApplication::Get();
	const TSharedPtr<SWidget> Focused = App.GetUserFocusedWidget(0);
	// Still on the screen (the screen itself or a widget in it): nothing to do.
	if (Focused.IsValid() && (Focused == Overlay || Overlay->HasFocusedDescendants() || Overlay->HasAnyUserFocus().IsSet())) return;
	const TSharedPtr<SWidget> Target = OverlayFocus.IsValid() ? OverlayFocus.Pin() : Overlay;
	OsdsTheme::FocusPad(Target);
}

void AOsdsPlayerController::LeaveSubScreen()
{
	const int32 Page = ReturnPage, Row = ReturnRow;
	ReturnPage = -1;
	if (Page >= 0 && !IsMenuButtonDown())
	{
		OpenPauseMenu(Page, Row);
		return;
	}
	if (bAtStart)
	{
		OpenStartScreen(StartRow);
		return;
	}
	CloseOverlays();
}

FOsdsMenuState AOsdsPlayerController::MenuState() const
{
	FOsdsMenuState State;
	State.bPad = bUsingGamepad;
	const FOsdsAtlasView View = AtlasView();
	const AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	const FOsdsPlace Place = Mode ? Mode->GetPlace() : FOsdsPlace();
	// "Ocean Drive, Miami Beach · Art Deco District": the name before the dot, the rest after it.
	FString Name = Place.Title, Rest;
	if (!Place.Title.Split(TEXT(" · "), &Name, &Rest)) Rest.Reset();
	State.Place = Name;
	double Lon = Place.Lon, Lat = Place.Lat;
	if (View.bHasCar && View.Frame.IsValid()) View.Frame.WorldCmToLonLat(View.CarCm, Lon, Lat);
	FString Where = OsdsRouteText::Clock(FOsdsDriveHud::LocalTime(GetWorld(), Lon));
	if (const UOsdsLiveWorldSubsystem* Live = UOsdsLiveWorldSubsystem::Get(GetWorld()))
	{
		if (Live->GetWeather().bValid) Where += FString::Printf(TEXT(", %d F"), FMath::RoundToInt(Live->GetWeather().TemperatureC * 9.f / 5.f + 32.f));
	}
	State.Where = Rest.IsEmpty() ? Where : Rest + TEXT(", ") + Where;
	if (const UGameInstance* Instance = GetGameInstance())
	{
		if (const UOsdsVersionSubsystem* Version = Instance->GetSubsystem<UOsdsVersionSubsystem>()) State.NewVersion = Version->GetMenuLine();
	}

	auto Set = [&State](EOsdsMenuRow Row, const FString& Text, const FString& Unit = FString(), float Fraction = 0.f, float Stock = -1.f)
	{
		FOsdsMenuValue& V = State.Values.Add(Row);
		V.Text = Text; V.Unit = Unit; V.Fraction = Fraction; V.Stock = Stock;
		return &V;
	};
	// The atlas's settings text is "Name · Value".
	auto AfterDot = [&View](int32 Index) { FString L, R; return View.Settings.IsValidIndex(Index) && View.Settings[Index].Split(TEXT(" · "), &L, &R) ? R : FString(); };

	const float TrafficShare = MenuVar(TEXT("osds.Traffic.Share"), 1.f);
	// The driving update brings the traffic switch (ChangeSetting 13); until then the row says so.
	Set(EOsdsMenuRow::Traffic, TrafficShare < 0.01f ? TEXT("Off") : TrafficShare < 0.75f ? TEXT("Reduced") : TEXT("Full"))->bUnavailable = !bTrafficSettingReady();
	{
		const UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(GetWorld());
		// What Restart does here (RestartDrive): the race, the start box, or the drive's start.
		const AOsdsHUD* Hud = Cast<AOsdsHUD>(GetHUD());
		const TSharedPtr<FOsdsDriveHud> Drive = Hud ? Hud->GetDriveHud() : nullptr;
		Set(EOsdsMenuRow::Restart, Race && Race->IsOn() ? TEXT("Race")
			: Drive.IsValid() && Drive->GetLapTimer().HasTrackGate() ? TEXT("Start box") : TEXT("Drive start"));
		Set(EOsdsMenuRow::Race, Race && Race->GetPhase() == EOsdsRacePhase::Finished ? FString(TEXT("Results")) : Race && Race->IsOn() ? FString::Printf(TEXT("On · %s"), FOsdsRaceSkill::Name(Race->GetLevel())) : FString(FOsdsRaceSkill::Name(UOsdsRaceSubsystem::GetChosenLevel())));
	}
	Set(EOsdsMenuRow::Car, View.CarName);
	Set(EOsdsMenuRow::Transmission, View.Transmission);
	Set(EOsdsMenuRow::Stability, AfterDot(15));
	Set(EOsdsMenuRow::Lights, bLightsOn ? TEXT("On") : TEXT("Auto"));
	const AOsdsPlayerCameraManager* Camera = Cast<AOsdsPlayerCameraManager>(PlayerCameraManager);
	FOsdsMenuValue* Lens = Set(EOsdsMenuRow::Lens, AfterDot(4));
	Lens->Chosen = !Camera ? 0 : Camera->GetLens() == EOsdsLens::Screen ? 1 : Camera->GetLens() == EOsdsLens::Wide ? 2 : 0;
	const float Head = MenuVar(TEXT("osds.Camera.HeadMotion"));
	Set(EOsdsMenuRow::HeadMotion, FString::FromInt(FMath::RoundToInt(Head * 100.f)), TEXT("%"), Along(HeadLadder(), Head), 1.f);
	const float Screen = MenuVar(TEXT("osds.Lens.ScreenInches"), 15.6f);
	Set(EOsdsMenuRow::ScreenSize, FString::Printf(TEXT("%.1f"), Screen), TEXT("in"), LadderFraction(ScreenLadder(), Screen));
	const float Eye = MenuVar(TEXT("osds.Lens.ViewDistanceCm"), 60.f);
	Set(EOsdsMenuRow::EyeDistance, FString::FromInt(FMath::RoundToInt(Eye)), TEXT("cm"), LadderFraction(EyeLadder(), Eye));
	Set(EOsdsMenuRow::Seat, FString())->bUnavailable = !bSeatMenuReady();
	Set(EOsdsMenuRow::Sound, bSoundOn ? TEXT("On") : TEXT("Off"));
	for (const TPair<EOsdsMenuRow, const TCHAR*>& V : { TPair<EOsdsMenuRow, const TCHAR*>(EOsdsMenuRow::MasterVolume, TEXT("osds.Audio.MasterVolume")),
		TPair<EOsdsMenuRow, const TCHAR*>(EOsdsMenuRow::EngineVolume, TEXT("osds.Audio.EngineVolume")), TPair<EOsdsMenuRow, const TCHAR*>(EOsdsMenuRow::WorldVolume, TEXT("osds.Audio.WorldVolume")) })
	{
		const float Level = MenuVar(V.Value, 1.f);
		Set(V.Key, FString::FromInt(FMath::RoundToInt(Level * 100.f)), TEXT("%"), Along(VolumeLadder(), Level), 1.f);
	}
	Set(EOsdsMenuRow::HudLevel, AfterDot(1));
	Set(EOsdsMenuRow::HudMap, FOsdsDriveHud::IsMapAlways() ? TEXT("Always") : TEXT("With route"));
	{
		const int32 Helpers = FOsdsDriveHud::GetTrackHelpers();
		Set(EOsdsMenuRow::TrackHelpers, Helpers == 0 ? TEXT("Off") : Helpers == 1 ? TEXT("Corners") : TEXT("Corners and line"));
	}
	Set(EOsdsMenuRow::PhysicsView, FOsdsPhysicsView::IsOn() ? TEXT("On") : TEXT("Off"));
	Set(EOsdsMenuRow::SpeedUnits, OsdsSpeedUnits::Label(OsdsSpeedUnits::Get()))->Chosen = OsdsSpeedUnits::Get() == EOsdsSpeedUnits::Kmh ? 1 : 0;
	const float Rumble = MenuVar(TEXT("osds.Rumble.Strength"));
	Set(EOsdsMenuRow::Rumble, FString::FromInt(FMath::RoundToInt(Rumble * 100.f)), TEXT("%"), Along(RumbleLadder(), Rumble), 1.f);
	const float Steer = MenuVar(TEXT("osds.Pad.SteerSpeed"));
	Set(EOsdsMenuRow::StickSpeed, FString::FromInt(FMath::RoundToInt(Steer * 100.f)), TEXT("%"), Along(SteerLadder(), Steer), Along(SteerLadder(), 1.f));
	Set(EOsdsMenuRow::StickResponse, AfterDot(8));
	const float Dead = MenuVar(TEXT("osds.Pad.SteerDeadZone"), 0.f);
	Set(EOsdsMenuRow::StickDeadZone, FString::FromInt(FMath::RoundToInt(100.f * (0.12f + 0.88f * Dead))), TEXT("%"), Along(DeadLadder(), Dead), 0.f);
	Set(EOsdsMenuRow::Trigger, AfterDot(10));
	FOsdsMenuValue* Graphics = Set(EOsdsMenuRow::Graphics, FOsdsGraphics::ChoiceDisplay());
	Graphics->Chosen = static_cast<int32>(FOsdsGraphics::SavedChoice());
	const EOsdsUpscalerChoice Upscaler = FOsdsGraphics::UpscalerChoice();
	Set(EOsdsMenuRow::Upscaler, FOsdsGraphics::UpscalerName(Upscaler).ToUpper())->Chosen = static_cast<int32>(Upscaler);
	Set(EOsdsMenuRow::FrameGen, OsdsUpscaler::WantsFrameGen() ? TEXT("On") : TEXT("Off"))->Chosen = OsdsUpscaler::WantsFrameGen() ? 1 : 0;
	Set(EOsdsMenuRow::Season, OsdsSeason::Name(OsdsSeason::Get()))->Chosen = OsdsSeason::Get();
	Set(EOsdsMenuRow::KeepPlaces, OsdsSavedPlaces::KeepName(OsdsSavedPlaces::GetKeepChoice()))->Chosen = OsdsSavedPlaces::GetKeepChoice();
	Set(EOsdsMenuRow::PlacesSpace, FString::Printf(TEXT("%d GB"), OsdsSavedPlaces::SpaceGB(OsdsSavedPlaces::GetSpaceChoice())))->Chosen = OsdsSavedPlaces::GetSpaceChoice();
	if (OsdsSavedPlaces::SizeText().IsEmpty()) { static bool bAsked = false; if (!bAsked) { bAsked = true; OsdsSavedPlaces::RefreshSize(); } }
	Set(EOsdsMenuRow::ClearPlaces, FPlatformTime::Seconds() < ClearPlacesUntil ? FString(TEXT("Press again")) : OsdsSavedPlaces::SizeText());
	Set(EOsdsMenuRow::UpdateCheck, UOsdsVersionSubsystem::IsCheckEnabled() ? TEXT("On") : TEXT("Off"))->Chosen = UOsdsVersionSubsystem::IsCheckEnabled() ? 0 : 1;

	Set(EOsdsMenuRow::StartScreen, OsdsStartScreen::IsEnabled() ? TEXT("On") : TEXT("Off"))->Chosen = OsdsStartScreen::IsEnabled() ? 0 : 1;

	if (const UOsdsRouteSubsystem* Gps = UOsdsRouteSubsystem::Get(GetWorld()); Gps && Gps->HasRoute())
	{
		const FOsdsRoute& Route = Gps->GetRoute();
		State.bRoute = true;
		const TArray<FOsdsRouteStop>& Stops = Route.GetStops();
		const FString First = Stops.Num() > 1 ? Stops[1].Title : FString();
		State.RouteTitle = Stops.Num() > 2 ? FString::Printf(TEXT("%s to %s"), *First, *Stops.Last().Title) : FString::Printf(TEXT("To %s"), *First);
		double Left = Route.GetProgress().LegRemainingM, LeftS = Route.GetProgress().LegRemainingS;
		for (int32 i = Route.GetActiveLeg() + 1; i < Route.GetLegs().Num(); ++i) { Left += Route.GetLegs()[i].LengthM; LeftS += Route.GetLegs()[i].DurationS; }
		const int32 StopsLeft = Stops.Num() - 1 - Route.GetActiveLeg();
		State.RouteSummary = FString::Printf(TEXT("%s, %s, %d %s to go"), *OsdsRouteText::Distance(Left), *OsdsRouteText::Duration(LeftS), StopsLeft, StopsLeft == 1 ? TEXT("stop") : TEXT("stops"));
		for (int32 i = Route.GetActiveLeg(); i < Route.GetLegs().Num(); ++i)
		{
			State.RouteLegs.Add(Route.GetLegs()[i].M);
			if (Route.GetLegs()[i].M.Num()) State.RouteStops.Add(Route.GetLegs()[i].M.Last());
		}
		Gps->GetCarM(State.CarM);
	}
	return State;
}

void AOsdsPlayerController::MenuAction(EOsdsMenuRow Row, int32 Dir)
{
	AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	UOsdsRouteSubsystem* Gps = UOsdsRouteSubsystem::Get(GetWorld());
	// A screen this row opens comes back here with B.
	if (Dir == 0 && PausePanel.IsValid())
	{
		ReturnPage = PausePanel->GetPage();
		ReturnRow = PausePanel->GetSelected();
	}
	switch (Row)
	{
	case EOsdsMenuRow::Continue: CloseOverlays(); break;
	case EOsdsMenuRow::Restart: AskRestart(true); break;
	case EOsdsMenuRow::WhereTo: OpenWhereTo(); break;
	case EOsdsMenuRow::PlanRoute: OpenRoutePlanner(); break;
	case EOsdsMenuRow::FamousRoads: OpenFamousRoads(); break;
	case EOsdsMenuRow::RaceTracks: OpenRaceTracks(); break;
	case EOsdsMenuRow::Logbook: OpenLogbook(); break;
	case EOsdsMenuRow::CreditsLegal: OpenCredits(); break;
	case EOsdsMenuRow::Controls: OpenControls(bUsingGamepad); break;
	case EOsdsMenuRow::Race:
		if (UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(GetWorld()))
		{
			// Left and right choose the drivers' level; A starts a race, or ends the one that is on.
			if (Dir != 0)
			{
				if (!Race->IsOn()) UOsdsRaceSubsystem::SetChosenLevel(UOsdsRaceSubsystem::GetChosenLevel() + Dir);
			}
			else if (Race->GetPhase() == EOsdsRacePhase::Finished && Race->DoResultsStay()) OpenRaceResults();
			else if (Race->IsOn())
			{
				Race->EndRace();
				ShowMessage(TEXT("Race ended"), 2.f);
			}
			else
			{
				FString Why;
				if (Race->StartRace(UOsdsRaceSubsystem::GetChosenLevel(), &Why)) CloseOverlays();
				else OpenRaceSetup();  // not at a track: pick one
			}
		}
		break;
	case EOsdsMenuRow::SportJet:
		if (Mode)
		{
			CloseOverlays();
			Mode->StartSportJet();
		}
		break;
	case EOsdsMenuRow::Atlas: OpenRoadAtlas(); break;
	case EOsdsMenuRow::GetUpdate:
		if (const UGameInstance* Instance = GetGameInstance())
		{
			const UOsdsVersionSubsystem* Version = Instance->GetSubsystem<UOsdsVersionSubsystem>();
			ShowMessage(Version && Version->OpenReleasePage() ? TEXT("The download page is open in your web browser") : TEXT("The download page did not open"), 3.f);
		}
		break;
	case EOsdsMenuRow::Quit: OpenQuitConfirm(); break;
	case EOsdsMenuRow::EndRoute:
		if (Gps) Gps->ClearRoute();
		ShowMessage(TEXT("Route ended"), 2.f);
		break;
	case EOsdsMenuRow::Traffic:
		// The row is hidden while traffic is off for the release (OsdsFeatures).
		if (!OsdsFeatures::IsTrafficEnabled()) break;
		if (bTrafficSettingReady()) ChangeSetting(13);
		else ShowMessage(TEXT("The traffic setting comes with the next driving update"), 3.f);
		break;
	case EOsdsMenuRow::Car: if (Mode) Mode->CycleCar(this); break;
	case EOsdsMenuRow::AddCar:
		if (FMath::Abs(Telemetry.BodyVelocityMps.X) > 1.0) ShowMessage(TEXT("Stop the car to add one"), 2.f);
		else OpenAddCar();
		break;
	case EOsdsMenuRow::Transmission:
		// Automatic -> Manual with the automatic clutch -> Manual with your clutch -> Automatic.
		if (Telemetry.bManualTransmission && MenuAutoClutchOn())
		{
			ChangeSetting(14);
			ShowMessage(OsdsDriveHintText::Manual(GetDriveDevice(), false), 4.f);
		}
		else
		{
			if (!Telemetry.bManualTransmission && !MenuAutoClutchOn())
			{
				ChangeSetting(14);
			}
			OnToggleTransmission();
		}
		break;
	case EOsdsMenuRow::Stability:
		ChangeSetting(15);
		ShowMessage(MenuVar(TEXT("osds.Assists.StabilityControl")) > 0.5f ? TEXT("Stability control on") : TEXT("Stability control off · you catch the slides"), 3.f);
		break;
	case EOsdsMenuRow::Lights: OnToggleLights(); break;
	case EOsdsMenuRow::Tune:
		if (FMath::Abs(Telemetry.BodyVelocityMps.X) > 1.0) ShowMessage(TEXT("Stop the car to tune it"), 2.f);
		else OpenTuning();
		break;
	case EOsdsMenuRow::Seat:
		OpenSeatMenu();
		break;
	case EOsdsMenuRow::Lens:
	{
		AOsdsPlayerCameraManager* Camera = GetSimCamera();
		if (!Camera) break;
		const int32 Now = Camera->GetLens() == EOsdsLens::Screen ? 1 : Camera->GetLens() == EOsdsLens::Wide ? 2 : 0;
		const int32 Want = Dir < 0 ? FMath::Max(Now - 1, 0) : Dir > 0 ? FMath::Min(Now + 1, 2) : (Now + 1) % 3;
		// The camera cycles Natural, True FOV, Wide.
		for (int32 i = 0; i < 3; ++i)
		{
			const int32 Lens = Camera->GetLens() == EOsdsLens::Screen ? 1 : Camera->GetLens() == EOsdsLens::Wide ? 2 : 0;
			if (Lens == Want) break;
			Camera->CycleLens();
		}
		OsdsPreferences::SetInt(TEXT("lens_v3"), static_cast<int32>(Camera->GetLens()));
		break;
	}
	case EOsdsMenuRow::HeadMotion: StepLadder(TEXT("osds.Camera.HeadMotion"), HeadLadder(), Dir, 1.f, TEXT("head_motion"), 100.f); break;
	case EOsdsMenuRow::ScreenSize: StepLadder(TEXT("osds.Lens.ScreenInches"), ScreenLadder(), Dir, -1.f, TEXT("screen_tenths_inch"), 10.f); break;
	case EOsdsMenuRow::EyeDistance: StepLadder(TEXT("osds.Lens.ViewDistanceCm"), EyeLadder(), Dir, -1.f, TEXT("view_distance_cm"), 1.f); break;
	case EOsdsMenuRow::Sound: OnToggleSound(); break;
	case EOsdsMenuRow::MasterVolume: StepLadder(TEXT("osds.Audio.MasterVolume"), VolumeLadder(), Dir, 1.f, TEXT("master_volume"), 100.f); break;
	case EOsdsMenuRow::EngineVolume: StepLadder(TEXT("osds.Audio.EngineVolume"), VolumeLadder(), Dir, 1.f, TEXT("engine_volume"), 100.f); break;
	case EOsdsMenuRow::WorldVolume: StepLadder(TEXT("osds.Audio.WorldVolume"), VolumeLadder(), Dir, 1.f, TEXT("world_volume"), 100.f); break;
	case EOsdsMenuRow::HudLevel: OnCycleHud(); break;
	case EOsdsMenuRow::HudMap:
		// Two values: left is With route, right is Always, A switches.
		if ((Dir < 0 && !FOsdsDriveHud::IsMapAlways()) || (Dir > 0 && FOsdsDriveHud::IsMapAlways())) break;
		FOsdsDriveHud::SetMapAlways(!FOsdsDriveHud::IsMapAlways());
		break;
	case EOsdsMenuRow::TrackHelpers:
	{
		// Off, Corners, Corners and line: left and right step, A goes round.
		const int32 Now = FOsdsDriveHud::GetTrackHelpers();
		const int32 Want = Dir < 0 ? FMath::Max(Now - 1, 0) : Dir > 0 ? FMath::Min(Now + 1, 2) : (Now + 1) % 3;
		if (Want != Now) FOsdsDriveHud::SetTrackHelpers(Want);
		break;
	}
	case EOsdsMenuRow::PhysicsView:
		// Two values: left is Off, right is On, A switches.
		if ((Dir < 0 && !FOsdsPhysicsView::IsOn()) || (Dir > 0 && FOsdsPhysicsView::IsOn())) break;
		FOsdsPhysicsView::SetOn(!FOsdsPhysicsView::IsOn());
		break;
	case EOsdsMenuRow::SpeedUnits:
		// Left picks mph, right km/h, A switches.
		if ((Dir < 0 && OsdsSpeedUnits::Get() == EOsdsSpeedUnits::Mph) || (Dir > 0 && OsdsSpeedUnits::Get() == EOsdsSpeedUnits::Kmh)) break;
		OsdsSpeedUnits::Toggle();
		ShowMessage(FString::Printf(TEXT("Speed in %s"), OsdsSpeedUnits::Label(OsdsSpeedUnits::Get())), 2.f);
		break;
	case EOsdsMenuRow::Rumble: StepLadder(TEXT("osds.Rumble.Strength"), RumbleLadder(), Dir, 1.f, TEXT("rumble"), 100.f); break;
	case EOsdsMenuRow::StickSpeed: StepLadder(TEXT("osds.Pad.SteerSpeed"), SteerLadder(), Dir, 1.f, TEXT("pad_steer_speed"), 100.f); break;
	case EOsdsMenuRow::StickDeadZone: StepLadder(TEXT("osds.Pad.SteerDeadZone"), DeadLadder(), Dir, 0.f, TEXT("pad_steer_dead_zone"), 100.f); break;
	case EOsdsMenuRow::StickResponse: ChangeSetting(8); break;
	case EOsdsMenuRow::Trigger: ChangeSetting(10); break;
	case EOsdsMenuRow::Graphics: FOsdsGraphics::ChooseQuality(Dir); break;
	case EOsdsMenuRow::Upscaler:
	{
		constexpr int32 Choices = static_cast<int32>(EOsdsUpscalerChoice::Count);
		const EOsdsUpscalerChoice Next = static_cast<EOsdsUpscalerChoice>((static_cast<int32>(FOsdsGraphics::UpscalerChoice()) + (Dir < 0 ? Choices - 1 : 1)) % Choices);
		FOsdsGraphics::SetUpscalerChoice(Next);
		ShowMessage(Next == EOsdsUpscalerChoice::Dlss && !OsdsUpscaler::IsDlssAvailable() ? FString(TEXT("DLSS is not installed on this PC: TSR upscales"))
			: Next == EOsdsUpscalerChoice::Fsr && !FOsdsGraphics::IsFsrAvailable() ? FString(TEXT("FSR needs DirectX 12: TSR upscales"))
			: FString::Printf(TEXT("Upscaler: %s"), *FOsdsGraphics::UpscalerName(Next).ToUpper()), 2.f);
		break;
	}
	case EOsdsMenuRow::FrameGen:
		if ((Dir < 0) == !OsdsUpscaler::WantsFrameGen()) break;
		FOsdsGraphics::SetWantsFrameGen(Dir > 0);
		ShowMessage(!OsdsUpscaler::WantsFrameGen() ? TEXT("Frame generation: off")
			: !OsdsUpscaler::IsFrameGenAvailable() ? TEXT("Frame generation needs the FSR plugin and DirectX 12: off")
			: OsdsUpscaler::IsFrameGenPaced() ? TEXT("Frame generation: on") : TEXT("Frame generation: on (smoother after a restart)"), 3.f);
		break;
	case EOsdsMenuRow::Season:
		OsdsSeason::Set((OsdsSeason::Get() + (Dir < 0 ? OsdsSeason::Count - 1 : 1)) % OsdsSeason::Count);
		ShowMessage(FString::Printf(TEXT("Season: %s, from the next place you go to"), OsdsSeason::Name(OsdsSeason::Get())), 3.f);
		break;
	case EOsdsMenuRow::KeepPlaces:
		OsdsSavedPlaces::SetKeepChoice((OsdsSavedPlaces::GetKeepChoice() + (Dir < 0 ? OsdsSavedPlaces::NumKeepChoices - 1 : 1)) % OsdsSavedPlaces::NumKeepChoices);
		ShowMessage(FString::Printf(TEXT("Places are kept: %s"), OsdsSavedPlaces::KeepName(OsdsSavedPlaces::GetKeepChoice())), 3.f);
		break;
	case EOsdsMenuRow::PlacesSpace:
		OsdsSavedPlaces::SetSpaceChoice((OsdsSavedPlaces::GetSpaceChoice() + (Dir < 0 ? OsdsSavedPlaces::NumSpaceChoices - 1 : 1)) % OsdsSavedPlaces::NumSpaceChoices);
		ShowMessage(FString::Printf(TEXT("Saved maps may use %d GB"), OsdsSavedPlaces::SpaceGB(OsdsSavedPlaces::GetSpaceChoice())), 3.f);
		break;
	case EOsdsMenuRow::ClearPlaces:
		// Only A (not left or right), and twice within four seconds.
		if (Dir != 0) break;
		if (FPlatformTime::Seconds() < ClearPlacesUntil)
		{
			ClearPlacesUntil = 0.0;
			OsdsSavedPlaces::ClearAll();
			ShowMessage(TEXT("Saved places cleared. Your lap times and settings are still here."), 4.f);
		}
		else
		{
			ClearPlacesUntil = FPlatformTime::Seconds() + 4.0;
		}
		break;
	case EOsdsMenuRow::UpdateCheck:
	{
		// Left picks On, right Off, A switches.
		const bool bNow = UOsdsVersionSubsystem::IsCheckEnabled();
		const bool bWant = Dir < 0 ? true : Dir > 0 ? false : !bNow;
		if (bWant == bNow) break;
		UOsdsVersionSubsystem::SetCheckEnabled(bWant);
		ShowMessage(bWant ? TEXT("The game checks for updates at the next start") : TEXT("No update check from the next start"), 3.f);
		break;
	}
	case EOsdsMenuRow::StartScreen:
		// Left picks On, right Off, A switches; it counts from the next launch.
		OsdsStartScreen::SetEnabled(Dir < 0 ? true : Dir > 0 ? false : !OsdsStartScreen::IsEnabled());
		break;
	default: break;
	}
}

void AOsdsPlayerController::OpenStartScreen()
{
	OpenStartScreen(EOsdsStartRow::Continue);
}

void AOsdsPlayerController::OpenStartScreen(EOsdsStartRow Row)
{
	CloseOverlays();
	bAtStart = true;
	ReturnPage = -1;
	StartRow = Row;
	const AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	const UOsdsGameInstance* Instance = Cast<UOsdsGameInstance>(GetGameInstance());
	const FOsdsCarDefinition* Car = Instance && Mode ? Instance->FindCarDefinition(Mode->GetCarId()) : nullptr;
	const TSharedRef<SOsdsListMenu> Screen = OsdsStartScreen::Build(
		OsdsStartScreen::Rows(Mode && Mode->IsContinuing() ? Mode->GetPlace().Title : FString(), Car ? Car->Name : FString()), Row, bUsingGamepad,
		[this](EOsdsStartRow Chosen)
		{
			StartRow = Chosen;
			switch (Chosen)
			{
			case EOsdsStartRow::Continue: CloseOverlays(); break;  // the place is loading, or loaded, already
			case EOsdsStartRow::Race: OpenRaceSetup(); break;
			case EOsdsStartRow::QuickRace:
				if (OsdsQuickRace::All().Num() > 0) StartRaceAt(OsdsQuickRace::All()[0].TrackId, OsdsQuickRace::All()[0].Id);
				break;
			case EOsdsStartRow::FreeDrive: OpenPlaceSearch(bUsingGamepad); break;
			case EOsdsStartRow::RaceTracks: OpenRaceTracks(); break;
			case EOsdsStartRow::RoadTrip: OpenRoadTrip(); break;
			case EOsdsStartRow::Logbook: OpenLogbook(); break;
			case EOsdsStartRow::Settings: OpenPauseMenu(3); break;
			case EOsdsStartRow::Credits: OpenCredits(); break;
			case EOsdsStartRow::Quit: OpenQuitConfirm(); break;
			default: break;
			}
		},
		[this]() { StartRow = EOsdsStartRow::Quit; OpenQuitConfirm(); });
	ListPanel = Screen;
	StartPanel = Screen;
	bStartContinuing = Mode && Mode->IsContinuing();
	ShowOverlay(Screen, Screen);
}

void AOsdsPlayerController::OpenPauseMenu(int32 Page, int32 Row)
{
	CloseOverlays();
	{
		const UGameInstance* Instance = GetGameInstance();
		const UOsdsVersionSubsystem* Version = Instance ? Instance->GetSubsystem<UOsdsVersionSubsystem>() : nullptr;
		SOsdsPauseMenu::SetUpdateOffered(Version && !Version->GetMenuLine().IsEmpty() && !Version->GetReleasePage().IsEmpty());
	}
	PausePanel = SNew(SOsdsPauseMenu)
		.Page(Page)
		.Row(Row)
		.GetState_Lambda([this]() { return MenuState(); })
		.OnAction_Lambda([this](EOsdsMenuRow Row, int32 Dir) { MenuAction(Row, Dir); })
		.OnPage_Lambda([this](int32 P)
		{
			// Seat & view keeps the world running so the view can be judged.
			if (PausePanel.IsValid()) SetPause(P != 2 && !bAtStart);
		})
		.OnClose_Lambda([this]()
		{
			ReturnPage = -1;
			if (bAtStart) OpenStartScreen(StartRow);
			else CloseOverlays();
		});
	ShowOverlay(PausePanel.ToSharedRef(), PausePanel);
	SetPause(Page != 2 && !bAtStart);
}

void AOsdsPlayerController::OpenRoutePlanner()
{
	CloseOverlays();
	PlannerPanel = SNew(SOsdsRoutePlanner)
		.GetView_Lambda([this]() { return AtlasView(); })
		.Gps(UOsdsRouteSubsystem::Get(GetWorld()))
		.bPad(bUsingGamepad)
		.OnStart_Lambda([this]()
		{
			UOsdsRouteSubsystem* Gps = UOsdsRouteSubsystem::Get(GetWorld());
			if (!Gps || Gps->DraftStops.Num() == 0)
			{
				ShowMessage(TEXT("Add a stop first"), 2.f);
				return;
			}
			const TArray<FOsdsRouteStop> Stops = Gps->DraftStops;
			CloseOverlays();
			Gps->StartRoute(Stops);
		})
		.OnBack_Lambda([this]() { LeaveSubScreen(); });
	ShowOverlay(PlannerPanel.ToSharedRef(), PlannerPanel);
}

void AOsdsPlayerController::GoToFamousRoad(const FOsdsFamousRoad& Road)
{
	ChoosePlace(Road.Start);
	if (UOsdsRouteSubsystem* Gps = UOsdsRouteSubsystem::Get(GetWorld())) Gps->StartRouteAfterTravel(Road.Stops);
}

void AOsdsPlayerController::OpenFamousRoads()
{
	CloseOverlays();
	TArray<SOsdsListMenu::FItem> Items;
	for (const FOsdsFamousRoad& Road : OsdsFamousRoads::All())
	{
		SOsdsListMenu::FItem Item;
		Item.Icon = OsdsTheme::EIcon::Star;
		Item.Title = Road.Title;
		Item.Note = Road.Note;
		Item.Value = OsdsRouteText::Distance(Road.LengthMi * 1609.344);
		// The best time in any car, on this game's car physics.
		double BestS = 0.0;
		for (const FOsdsLapRecord& R : FOsdsLapBook::Get().Records())
		{
			if (R.TrackId == Road.Id && !R.IsOlder() && (BestS <= 0.0 || R.LapS < BestS)) BestS = R.LapS;
		}
		if (BestS > 0.0) Item.Note += FString::Printf(TEXT(" · Best %s"), *FOsdsLapTimer::Format(BestS));
		Items.Add(Item);
	}
	TSharedRef<SOsdsListMenu> List = SNew(SOsdsListMenu)
		.Title(TEXT("Famous roads"))
		.Help(TEXT("Go to the start. The clock runs from the start of the road to its end, against your own best run. Kept on this PC only."))
		.Items(Items)
		.bPad(bUsingGamepad)
		.OnChoose_Lambda([this](int32 Index)
		{
			const TArray<FOsdsFamousRoad>& All = OsdsFamousRoads::All();
			if (!All.IsValidIndex(Index)) return;
			GoToFamousRoad(All[Index]);
		})
		.OnBack_Lambda([this]() { LeaveSubScreen(); });
	ListPanel = List;
	ShowOverlay(List, List);
}

namespace
{
	/** The tracks of one menu group, in list order: ovals, or road and street circuits. */
	TArray<const FOsdsTrack*> TrackGroup(bool bOvals)
	{
		TArray<const FOsdsTrack*> Out;
		for (const FOsdsTrack& T : OsdsTracks::All()) if ((T.Kind == EOsdsTrackKind::Oval) == bOvals) Out.Add(&T);
		return Out;
	}
}

void AOsdsPlayerController::OpenRaceTracks()
{
	CloseOverlays();
	TArray<SOsdsListMenu::FItem> Items;
	{
		SOsdsListMenu::FItem Item;
		Item.Icon = OsdsTheme::EIcon::Flag;
		Item.Title = TEXT("Race");
		Item.Note = TEXT("Against cars like yours: pick the track, the drivers and the length");
		Items.Add(Item);
	}
	for (const bool bOvals : { true, false })
	{
		SOsdsListMenu::FItem Item;
		Item.Icon = OsdsTheme::EIcon::Flag;
		Item.Title = bOvals ? TEXT("Oval tracks") : TEXT("Road courses");
		Item.Note = bOvals ? TEXT("Long ovals, mile ovals and short tracks, banked as built")
			: TEXT("Natural-terrain circuits, two inside ovals, and city streets");
		Item.Value = FString::Printf(TEXT("%d"), TrackGroup(bOvals).Num());
		Items.Add(Item);
	}
	{
		SOsdsListMenu::FItem Item;
		Item.Icon = OsdsTheme::EIcon::Star;
		Item.Title = TEXT("Best laps");
		Item.Note = TEXT("Each car's fastest valid lap at each track and run on each famous road");
		Item.Value = FString::Printf(TEXT("%d"), FOsdsLapBook::Get().Records().Num());
		Items.Add(Item);
	}
	TSharedRef<SOsdsListMenu> List = SNew(SOsdsListMenu)
		.Title(TEXT("Race tracks"))
		.Help(TEXT("Start on the start/finish straight, facing the way the races run."))
		.Footer(OsdsTracks::Disclaimer)
		.Items(Items)
		.bPad(bUsingGamepad)
		.OnChoose_Lambda([this](int32 Index)
		{
			if (Index == 0) OpenRaceSetup();
			else if (Index == 3) { bBestLapsFromLogbook = false; OpenBestLaps(); }
			else OpenTrackList(Index == 1);
		})
		.OnBack_Lambda([this]() { LeaveSubScreen(); });
	ListPanel = List;
	ShowOverlay(List, List);
}

void AOsdsPlayerController::OpenTrackList(bool bOvals)
{
	CloseOverlays();
	TArray<SOsdsListMenu::FItem> Items;
	for (const FOsdsTrack* T : TrackGroup(bOvals))
	{
		SOsdsListMenu::FItem Item;
		Item.Icon = OsdsTheme::EIcon::Flag;
		Item.Title = T->Name;
		Item.Note = OsdsTracks::Detail(*T);
		Item.Value = OsdsRouteText::Distance(T->LengthMi * 1609.344);
		// The best medal of any car here.
		EOsdsMedal Best = EOsdsMedal::None;
		for (const FOsdsLapRecord& R : FOsdsLapBook::Get().Records())
		{
			if (R.TrackId == T->Id && !R.IsOlder()) Best = FMath::Max(Best, OsdsMedals::Of(R.LapS, MedalLineS(R.TrackId, R.CarId)));
		}
		if (Best != EOsdsMedal::None) Item.Note += FString::Printf(TEXT(" · %s"), *OsdsMedals::Name(Best));
		Items.Add(Item);
	}
	TSharedRef<SOsdsListMenu> List = SNew(SOsdsListMenu)
		.Title(bOvals ? TEXT("Oval tracks") : TEXT("Road courses"))
		.Help(TEXT("Lengths and banking as published by each track. You start alone: stop in the start box for a hot lap or a race."))
		.Footer(OsdsTracks::Disclaimer)
		.Items(Items)
		.bPad(bUsingGamepad)
		.OnChoose_Lambda([this, bOvals](int32 Index)
		{
			const TArray<const FOsdsTrack*> Group = TrackGroup(bOvals);
			if (!Group.IsValidIndex(Index)) return;
			ChoosePlace(OsdsTracks::ToPlace(*Group[Index]));
			OsdsTracks::SetChosen(Group[Index]->Id);
		})
		.OnBack_Lambda([this]() { OpenRaceTracks(); });
	ListPanel = List;
	ShowOverlay(List, List);
}

void AOsdsPlayerController::OpenBestLaps()
{
	CloseOverlays();
	// Track by track in the menu's order, the fastest car first, laps on older car physics after the rest.
	TArray<FOsdsLapRecord> Recs = FOsdsLapBook::Get().Records();
	auto Order = [](const FString& Id)
	{
		const int32 i = OsdsTracks::All().IndexOfByPredicate([&](const FOsdsTrack& T) { return T.Id == Id; });
		return i == INDEX_NONE ? MAX_int32 : i;
	};
	Recs.Sort([&](const FOsdsLapRecord& A, const FOsdsLapRecord& B)
	{
		const int32 OA = Order(A.TrackId), OB = Order(B.TrackId);
		return OA != OB ? OA < OB : A.TrackId != B.TrackId ? A.TrackId < B.TrackId : A.IsOlder() != B.IsOlder() ? B.IsOlder() : A.LapS < B.LapS;
	});
	TArray<SOsdsListMenu::FItem> Items;
	for (const FOsdsLapRecord& R : Recs)
	{
		const FOsdsTrack* Track = OsdsTracks::All().FindByPredicate([&](const FOsdsTrack& T) { return T.Id == R.TrackId; });
		SOsdsListMenu::FItem Item;
		Item.Icon = OsdsTheme::EIcon::Flag;
		const FOsdsFamousRoad* Road = Track ? nullptr : OsdsFamousRoads::Find(R.TrackId);
		Item.Title = Track ? Track->Name : Road ? Road->Title : R.TrackId;
		FString Note = R.CarName.IsEmpty() ? R.CarId : R.CarName;
		const FString Medal = R.IsOlder() ? FString(TEXT("older, not compared")) : OsdsMedals::Name(OsdsMedals::Of(R.LapS, MedalLineS(R.TrackId, R.CarId)));
		if (!Medal.IsEmpty()) Note += FString::Printf(TEXT(" · %s"), *Medal);
		if (R.SectorS[0] > 0.0 && R.SectorS[1] > 0.0 && R.SectorS[2] > 0.0)
		{
			Note += FString::Printf(TEXT(" · %s / %s / %s"), *FOsdsLapTimer::Format(R.SectorS[0]), *FOsdsLapTimer::Format(R.SectorS[1]),
				*FOsdsLapTimer::Format(R.SectorS[2]));
		}
		if (R.Date.Len() >= 10) Note += FString::Printf(TEXT(" · %s"), *R.Date.Left(10));
		Item.Note = Note;
		Item.Value = FOsdsLapTimer::Format(R.LapS);
		Items.Add(Item);
	}
	TSharedRef<SOsdsListMenu> List = SNew(SOsdsListMenu)
		.Title(TEXT("Best laps"))
		.Help(Items.Num() > 0 ? TEXT("Choose one to go there.") : TEXT("No times yet: a valid lap at any race track, or a run on a famous road, is kept here."))
		.Footer(OsdsTracks::Disclaimer)
		.Items(Items)
		.bPad(bUsingGamepad)
		.OnChoose_Lambda([this, Recs](int32 Index)
		{
			if (!Recs.IsValidIndex(Index)) return;
			if (const FOsdsFamousRoad* Road = OsdsFamousRoads::Find(Recs[Index].TrackId)) { GoToFamousRoad(*Road); return; }
			const FOsdsTrack* Track = OsdsTracks::All().FindByPredicate([&](const FOsdsTrack& T) { return T.Id == Recs[Index].TrackId; });
			if (!Track) return;
			ChoosePlace(OsdsTracks::ToPlace(*Track));
			OsdsTracks::SetChosen(Track->Id);
		})
		.OnBack_Lambda([this]() { if (bBestLapsFromLogbook) OpenLogbook(); else OpenRaceTracks(); });
	ListPanel = List;
	ShowOverlay(List, List);
}

double AOsdsPlayerController::MedalLineS(const FString& TrackId, const FString& CarId) const
{
	const UOsdsGameInstance* Instance = Cast<UOsdsGameInstance>(GetGameInstance());
	return OsdsMedals::LineTimeS(TrackId, Instance ? Instance->FindCarDefinition(CarId) : nullptr);
}

void AOsdsPlayerController::UpdateLogbook()
{
	const AOsdsVehicle* Car = Cast<AOsdsVehicle>(GetPawn());
	const UOsdsVehicleMovementComponent* Movement = Car ? Car->GetVehicleMovement() : nullptr;
	if (!Movement) return;
	FOsdsLogbook& Book = FOsdsLogbook::Get();
	const FOsdsOdometer Driven = Movement->TakeDriven();
	if (Driven.DistanceM > 0.0)
	{
		if (UOsdsTripSubsystem* Trip = UOsdsTripSubsystem::Get(GetWorld())) Trip->AddDriven(Driven.DistanceM);
		Book.AddDriving(Car->GetRealCar().Id, Car->GetRealCar().Name, Driven.DistanceM, Driven.TimeS);
		// A state counts when the car drives in it.
		if (const UOsdsLiveWorldSubsystem* Live = UOsdsLiveWorldSubsystem::Get(GetWorld())) Book.AddState(Live->GetStateCode());
	}
	const double Now = FPlatformTime::Seconds();
	const AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	double Lon = 0.0, Lat = 0.0;
	if (!bAtStart && Mode && Mode->IsDriveReady() && Now - LastPlaceNotedS >= 1.0 && Mode->WorldToLonLat(Car->GetActorLocation(), Lon, Lat))
	{
		// Where Continue starts the next time: here, or this race track's line.
		LastPlaceNotedS = Now;
		const FOsdsPlace& Place = Mode->GetPlace();
		const double AwayM = FVector2d((Lon - Place.Lon) * 111320.0 * FMath::Cos(FMath::DegreesToRadians(Lat)), (Lat - Place.Lat) * 110574.0).Size();
		FOsdsLastPlace Last;
		const bool bNear = AwayM < 8000.0;
		Last.Title = bNear ? Place.Title : FString(TEXT("Where you stopped"));
		Last.TrackId = bNear ? OsdsTracks::Chosen() : FString();
		Last.Lon = Lon;
		Last.Lat = Lat;
		Last.BearingDeg = OsdsPlaces::YawToBearingDeg(Car->GetActorRotation().Yaw);
		Book.SetLastPlace(Last);
	}
	Book.Tick(Now);
}

namespace
{
	SOsdsListMenu::FItem TripItem(OsdsTheme::EIcon Icon, const FString& Title, const FString& Note, const FString& Value = FString())
	{
		SOsdsListMenu::FItem Item;
		Item.Icon = Icon;
		Item.Title = Title;
		Item.Note = Note;
		Item.Value = Value;
		return Item;
	}
}

void AOsdsPlayerController::OpenRoadTrip(const FString& Problem)
{
	CloseOverlays();
	const TSharedRef<SOsdsListMenu> List = SNew(SOsdsListMenu)
		.Title(TEXT("Road trip"))
		.Help(Problem.IsEmpty() ? FString(TEXT("Drive to another town. The signs show you the way.")) : Problem)
		.Items({
			TripItem(OsdsTheme::EIcon::Star, TEXT("Surprise me"), TEXT("A town 9 to 37 miles (15 to 60 km) away by road")),
			TripItem(OsdsTheme::EIcon::Search, TEXT("Pick a place"), TEXT("Anywhere up to about 12 miles (20 km) away")) })
		.bPad(bUsingGamepad)
		.OnChoose_Lambda([this](int32 Index)
		{
			if (Index == 1) { OpenTripPlaceSearch(); return; }
			if (UOsdsTripSubsystem* Trip = UOsdsTripSubsystem::Get(GetWorld())) { Trip->PlanSurprise(); OpenTripSearch(); }
		})
		.OnBack_Lambda([this]() { LeaveSubScreen(); });
	ListPanel = List;
	ShowOverlay(List, List);
}

void AOsdsPlayerController::OpenTripPlaceSearch()
{
	CloseOverlays();
	SearchPanel = SNew(SOsdsPlaceSearch)
		.OnChoose_Lambda([this](const FOsdsPlace& Place)
		{
			if (UOsdsTripSubsystem* Trip = UOsdsTripSubsystem::Get(GetWorld())) { Trip->PlanTo({ Place.Title, Place.Lon, Place.Lat }); OpenTripSearch(); }
		})
		.OnSurprise_Lambda([this]()
		{
			UOsdsTripSubsystem* Trip = UOsdsTripSubsystem::Get(GetWorld());
			if (!Trip) return false;
			Trip->PlanSurprise();
			OpenTripSearch();
			return true;
		})
		.OnClose_Lambda([this]() { OpenRoadTrip(); });
	ShowOverlay(SearchPanel.ToSharedRef(), SearchPanel->FocusTarget(bUsingGamepad));
}

void AOsdsPlayerController::OpenTripSearch()
{
	CloseOverlays();
	auto Stop = [this]()
	{
		bTripSearch = false;
		if (UOsdsTripSubsystem* Trip = UOsdsTripSubsystem::Get(GetWorld())) Trip->Cancel();
		OpenRoadTrip();
	};
	const TSharedRef<SOsdsListMenu> List = SNew(SOsdsListMenu)
		.Title(TEXT("Road trip"))
		.Help(TEXT("Looking for the way. This can take a minute."))
		.Items({ TripItem(OsdsTheme::EIcon::Back, TEXT("Stop"), TEXT("Back to Road trip")) })
		.bPad(bUsingGamepad)
		.OnChoose_Lambda([Stop](int32) { Stop(); })
		.OnBack_Lambda([Stop]() { Stop(); });
	ListPanel = List;
	bTripSearch = true;
	// The road may still be loading, so the world is not paused.
	ShowOverlay(List, List, false);
}

void AOsdsPlayerController::OpenTripCard()
{
	UOsdsTripSubsystem* Trips = UOsdsTripSubsystem::Get(GetWorld());
	if (!Trips) return;
	CloseOverlays();
	const FOsdsTrip Trip = Trips->GetTrip();
	const EOsdsSpeedUnits Units = OsdsSpeedUnits::Get();
	const TSharedRef<SOsdsListMenu> List = SNew(SOsdsListMenu)
		.Title(FString::Printf(TEXT("You made it to %s"), *Trip.GetTo().Title))
		.Help(FString::Printf(TEXT("Time %s  ·  Distance %s  ·  Average speed %d %s"), *FOsdsLogbook::TimeText(Trip.GetTimeS()),
			*OsdsRouteText::Distance(Trip.GetDistanceM()), OsdsSpeedUnits::Shown(Trip.GetAverageMps(), Units), OsdsSpeedUnits::Label(Units)))
		.Items({
			TripItem(OsdsTheme::EIcon::Drive, TEXT("Keep driving"), TEXT("Stay here")),
			TripItem(OsdsTheme::EIcon::Flag, TEXT("Again"), TEXT("The same trip from its start")),
			TripItem(OsdsTheme::EIcon::Map, TEXT("Another trip"), TEXT("A new trip from here")) })
		.bPad(bUsingGamepad)
		.OnChoose_Lambda([this, Trip](int32 Index)
		{
			if (Index == 0) { CloseOverlays(); return; }
			if (Index == 2) { ReturnPage = -1; OpenRoadTrip(); return; }
			const FOsdsRouteStop From = Trip.GetFrom(), To = Trip.GetTo();  // the list, and this with it, closes next
			ChoosePlace(FOsdsPlace::Make(From.Lon, From.Lat, From.Title));
			if (UOsdsTripSubsystem* Next = UOsdsTripSubsystem::Get(GetWorld())) { Next->PlanTo(To); OpenTripSearch(); }
		})
		.OnBack_Lambda([this]() { CloseOverlays(); });
	ListPanel = List;
	ShowOverlay(List, List);
}

void AOsdsPlayerController::UpdateTrip()
{
	UOsdsTripSubsystem* Trip = UOsdsTripSubsystem::Get(GetWorld());
	if (!Trip) return;
	using EStage = UOsdsTripSubsystem::EStage;
	const EStage Stage = Trip->GetStage();
	if (bTripSearch)
	{
		if (Stage == EStage::Planning) return;
		bTripSearch = false;
		if (Stage == EStage::Failed)
		{
			const FString Why = Trip->GetProblem();
			Trip->Dismiss();
			OpenRoadTrip(Why);
			return;
		}
		CloseOverlays();
		if (Stage != EStage::Driving) return;
		bAtStart = false;  // here, so that the menu hint does not cover this message
		ShowMessage(FString::Printf(TEXT("Road trip to %s. Follow the signs."), *Trip->GetTrip().GetTo().Title), 6.f);
	}
	else if (Stage == EStage::Finished && !IsOverlayOpen())
	{
		Trip->Dismiss();
		OpenTripCard();
	}
}

void AOsdsPlayerController::OpenCredits()
{
	CloseOverlays();
	const TSharedRef<SOsdsListMenu> Page = OsdsLegal::Build(bUsingGamepad, [this]() { LeaveSubScreen(); });
	ListPanel = Page;
	ShowOverlay(Page, Page);
}

void AOsdsPlayerController::OpenControls(bool bPadView)
{
	CloseOverlays();
	const TSharedRef<SOsdsControlsPage> Page = SNew(SOsdsControlsPage)
		.bPad(bPadView)
		.OnBack_Lambda([this]() { LeaveSubScreen(); })
		.OnShowCard_Lambda([this]() { OpenControlsCard(true); });
	ListPanel = Page;
	ShowOverlay(Page, Page);
}

void AOsdsPlayerController::OpenControlsCard(bool bFromPage)
{
	CloseOverlays();
	const TSharedRef<SOsdsControlsCard> Card = SNew(SOsdsControlsCard)
		.bWheel(GetDriveDevice() == EOsdsDriveDevice::Wheel)
		.bFromPage(bFromPage)
		.OnClose_Lambda([this, bFromPage]()
		{
			if (bFromPage)
			{
				OpenControls(bUsingGamepad);
				return;
			}
			if (!OsdsControls::IsCardForced()) OsdsControls::MarkCardShown();
			CloseOverlays();
		});
	// The game is paused under it: the car stands, and no race, trip or lap clock runs.
	ListPanel = Card;
	if (!bFromPage) FirstDriveCard = Card;
	ShowOverlay(Card, Card);
	if (bFromPage || !OsdsControls::IsCardForced()) return;
	// Only a capture asks for it on the command line, and nobody may be there to close it.
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateWeakLambda(this, [this, Shown = TWeakPtr<SWidget>(Card)](float)
	{
		if (Shown.IsValid() && ListPanel == Shown.Pin()) CloseOverlays();
		return false;
	}), 20.f);
}

void AOsdsPlayerController::UpdateFirstDriveCard()
{
	// The start screen's scene goes one frame after the start screen: only then can the loading screen come back over the first view.
	if (bControlsCardChecked || bAtStart || StartScene.IsValid() || bTripSearch || IsOverlayOpen() || !Cast<AOsdsVehicle>(GetPawn())) return;
	const AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	if (!Mode || !Mode->IsDriveReady() || (InputTape && InputTape->IsReplaying())) return;
	bControlsCardChecked = true;
	if (OsdsControls::WantsCardNow()) OpenControlsCard(false);
}

void AOsdsPlayerController::OpenLogbook()
{
	CloseOverlays();
	const FOsdsLogbook& Book = FOsdsLogbook::Get();
	TArray<SOsdsListMenu::FItem> Items;
	auto Add = [&Items](OsdsTheme::EIcon Icon, const FString& Title, const FString& Note, const FString& Value)
	{
		SOsdsListMenu::FItem Item;
		Item.Icon = Icon;
		Item.Title = Title;
		Item.Note = Note;
		Item.Value = Value;
		Items.Add(Item);
	};
	Add(OsdsTheme::EIcon::Drive, TEXT("Distance"), TEXT("In every car"), OsdsRouteText::Distance(Book.TotalDistanceM()));
	Add(OsdsTheme::EIcon::Drive, TEXT("Time driven"), TEXT("While the car moves"), FOsdsLogbook::TimeText(Book.TotalTimeS()));
	TArray<FString> States = Book.States();
	States.Sort();
	Add(OsdsTheme::EIcon::Map, TEXT("States"), States.Num() ? FString::Join(States, TEXT(" ")) : FString(TEXT("Drive in a state to add it")), FString::FromInt(States.Num()));
	int32 Medals[4] = {0, 0, 0, 0};
	for (const FOsdsLapRecord& R : FOsdsLapBook::Get().Records()) if (!R.IsOlder()) ++Medals[static_cast<int32>(OsdsMedals::Of(R.LapS, MedalLineS(R.TrackId, R.CarId)))];
	const int32 MedalRow = Items.Num();
	Add(OsdsTheme::EIcon::Flag, TEXT("Medals"), FString::Printf(TEXT("Gold %d · Silver %d · Bronze %d. Choose to see your best laps."), Medals[3], Medals[2], Medals[1]),
		FString::FromInt(Medals[1] + Medals[2] + Medals[3]));
	const FString LastTrip = Book.Trips().Num() ? FString::Printf(TEXT("Last: %s"), *Book.Trips().Last().To) : FString(TEXT("Drive a road trip to the end to add it"));
	Add(OsdsTheme::EIcon::Map, TEXT("Road trips"), LastTrip, FString::FromInt(Book.TripCount()));
	// Each car, the one driven most first.
	TArray<FOsdsLogbookCar> Cars = Book.Cars();
	Cars.Sort([](const FOsdsLogbookCar& A, const FOsdsLogbookCar& B) { return A.DistanceM > B.DistanceM; });
	for (const FOsdsLogbookCar& C : Cars)
	{
		Add(OsdsTheme::EIcon::Car, C.CarName.IsEmpty() ? C.CarId : C.CarName, FOsdsLogbook::TimeText(C.TimeS), OsdsRouteText::Distance(C.DistanceM));
	}
	TSharedRef<SOsdsListMenu> List = SNew(SOsdsListMenu)
		.Title(TEXT("Logbook"))
		.Help(TEXT("What you have driven so far. It is kept on this PC only."))
		.Items(Items)
		.bPad(bUsingGamepad)
		.OnChoose_Lambda([this, MedalRow](int32 Index) { if (Index == MedalRow) { bBestLapsFromLogbook = true; OpenBestLaps(); } })
		.OnBack_Lambda([this]() { LeaveSubScreen(); });
	ListPanel = List;
	ShowOverlay(List, List);
}

namespace
{
	// 1, 3, 5, 7, 9, 11, then 1 again (and any other number set on the console goes to the next of these).
	void StepRaceCars()
	{
		const int32 Now = UOsdsRaceSubsystem::GetChosenCars();
		UOsdsRaceSubsystem::SetChosenCars(Now >= 11 ? 1 : FMath::Min(Now % 2 == 0 ? Now + 1 : Now + 2, 11));
	}

	void StepRaceDrivers()
	{
		const int32 Now = UOsdsRaceSubsystem::GetChosenLevel();
		UOsdsRaceSubsystem::SetChosenLevel(Now >= 5 ? 1 : Now + 1);
	}

	// 5, 10, 25, 50, 100 % of the real race, then laps of one's own.
	void StepRaceLength()
	{
		const int32 Now = UOsdsRaceSubsystem::GetChosenLength();
		const TArray<int32> Presets = OsdsRaceSeries::Presets();
		int32 Next = 0;
		for (const int32 P : Presets) if (P > Now) { Next = P; break; }
		if (Now == 0) Next = Presets.Num() ? Presets[0] : 10;
		UOsdsRaceSubsystem::SetChosenLength(Next);
	}

	void StepRaceLaps()
	{
		const int32 Now = UOsdsRaceSubsystem::GetChosenLaps();
		UOsdsRaceSubsystem::SetChosenLaps(Now < 5 ? 5 : Now < 10 ? 10 : Now < 20 ? 20 : Now < 50 ? 50 : Now < 100 ? 100 : Now < 200 ? 200 : Now < 500 ? 500 : 1);
		UOsdsRaceSubsystem::SetChosenLength(0);
	}
}

void AOsdsPlayerController::OpenTrackStart(int32 Row)
{
	CloseOverlays();
	UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(GetWorld());
	if (!Race) return;
	const int32 Cars = FMath::Max(UOsdsRaceSubsystem::GetChosenCars(), 1), Laps = UOsdsRaceSubsystem::GetChosenLaps(), Level = UOsdsRaceSubsystem::GetChosenLevel();
	enum { RowHotLap, RowRace, RowCars, RowDrivers, RowLength, RowLaps, RowDrive };
	// The race's length here: a share of the full race of the car's style at this track (data/racing), or laps of one's own.
	const int32 Percent = UOsdsRaceSubsystem::GetChosenLength();
	FString LengthValue = Percent > 0 ? FString::Printf(TEXT("%d%%"), Percent) : FString(TEXT("Own laps")), LengthNote = TEXT("A share of the full race here. Choose it to change it."), RaceValue;
	{
		const AOsdsVehicle* Mine = Cast<AOsdsVehicle>(GetPawn());
		const AOsdsHUD* LenHud = Cast<AOsdsHUD>(GetHUD());
		const TSharedPtr<FOsdsDriveHud> LenDrive = LenHud ? LenHud->GetDriveHud() : nullptr;
		const FString TrackHere = LenDrive.IsValid() && LenDrive->GetLapTimer().HasTrackGate() ? LenDrive->GetLapTimer().GetGate().TrackId : OsdsTracks::Chosen();
		const FOsdsTrack* Track = OsdsTracks::Find(TrackHere);
		if (Mine && Track)
		{
			const FString CarId = Mine->GetVehicleMovement()->GetCarDefinition().Id;
			const FOsdsRaceLength Len = UOsdsRaceSubsystem::LengthAt(*Track, CarId);
			RaceValue = OsdsRaceMenu::LengthText(Len, MedalLineS(Track->Id, CarId));
			LengthNote = OsdsRaceSeries::MenuNote(OsdsRaceSeries::RulesFor(OsdsRaceStart::ClassOf(CarId)), Len);
		}
	}
	if (RaceValue.IsEmpty()) RaceValue = FString::Printf(TEXT("%d %s"), Laps, Laps == 1 ? TEXT("lap") : TEXT("laps"));
	TArray<SOsdsListMenu::FItem> Items;
	auto Add = [&Items](OsdsTheme::EIcon Icon, const FString& Title, const FString& Note, const FString& Value = FString())
	{
		SOsdsListMenu::FItem Item;
		Item.Icon = Icon;
		Item.Title = Title;
		Item.Note = Note;
		Item.Value = Value;
		Items.Add(Item);
	};
	FString HotLapNote = TEXT("Alone on the track, against the ghost of this car's best lap here");
	if (const AOsdsVehicle* Mine = Cast<AOsdsVehicle>(GetPawn()))
	{
		const AOsdsHUD* Hud = Cast<AOsdsHUD>(GetHUD());
		const TSharedPtr<FOsdsDriveHud> Drive = Hud ? Hud->GetDriveHud() : nullptr;
		const FString Targets = Drive.IsValid() && Drive->GetLapTimer().HasTrackGate()
			? OsdsMedals::TargetsText(OsdsMedals::LineTimeS(Drive->GetLapTimer().GetGate().TrackId, &Mine->GetRealCar())) : FString();
		if (!Targets.IsEmpty()) HotLapNote = Targets;
	}
	Add(OsdsTheme::EIcon::Flag, TEXT("Hot lap"), HotLapNote);
	Add(OsdsTheme::EIcon::Flag, TEXT("Race"), FString::Printf(TEXT("%d %s like yours on the same physics, from the back of the grid"), Cars, Cars == 1 ? TEXT("car") : TEXT("cars")),
		RaceValue);
	Add(OsdsTheme::EIcon::Star, TEXT("Cars"), TEXT("How many cars race against you (1 to 11). Choose it to change it."), FString::FromInt(Cars));
	Add(OsdsTheme::EIcon::Star, TEXT("Drivers"), TEXT("How good the other drivers are, Rookie to Ace. Choose it to change it."), FOsdsRaceSkill::Name(Level));
	Add(OsdsTheme::EIcon::Star, TEXT("Length"), LengthNote, LengthValue);
	Add(OsdsTheme::EIcon::Star, TEXT("Own laps"), TEXT("Laps of a race of your own length (the Length row on Own laps). Choose it to change it."), FString::FromInt(Laps));
	Add(OsdsTheme::EIcon::Drive, TEXT("Keep driving"), TEXT("Close this menu. Leave the box and stop in it again to open it."));
	auto Choose = [this](int32 Index)
		{
			UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(GetWorld());
			if (!Race) return;
			switch (Index)
			{
			case RowHotLap:
				if (IConsoleVariable* Ghost = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Lap.Ghost"))) Ghost->Set(1, ECVF_SetByConsole);
				CloseOverlays();
				if (Race->IsOn()) Race->EndRace();
				ShowMessage(TEXT("Hot lap: the clock runs from the line. Your best valid lap is the ghost you race."), 5.f);
				break;
			case RowRace:
			{
				// The number the row shows (a console's 0 cars is 1 here).
				UOsdsRaceSubsystem::SetChosenCars(UOsdsRaceSubsystem::GetChosenCars());
				FString Why;
				if (Race->StartRace(UOsdsRaceSubsystem::GetChosenLevel(), &Why)) CloseOverlays();
				else ShowMessage(Why, 3.f);
				break;
			}
			case RowCars: StepRaceCars(); OpenTrackStart(RowCars); break;
			case RowDrivers: StepRaceDrivers(); OpenTrackStart(RowDrivers); break;
			case RowLength: StepRaceLength(); OpenTrackStart(RowLength); break;
			case RowLaps: StepRaceLaps(); OpenTrackStart(RowLaps); break;
			default: CloseOverlays(); break;
			}
		};
	TSharedRef<SOsdsListMenu> List = SNew(SOsdsListMenu)
		.Title(TEXT("At the start box"))
		.Help(TEXT("Set a lap time alone, or race other cars. The lap times, the place and the tyres show by themselves."))
		.Footer(OsdsTracks::Disclaimer)
		.Items(Items)
		.Row(Row)
		.bPad(bUsingGamepad)
		.OnChoose_Lambda(Choose)
		.OnBack_Lambda([this]() { CloseOverlays(); });
	ListPanel = List;
	// A review drive (-OsdsPreflight) keeps running under the menu, so its frames show it.
	ShowOverlay(List, List, !FParse::Param(FCommandLine::Get(), TEXT("OsdsPreflight")));
	// A review drive can choose a row itself, 3 s after the menu opens (once): -OsdsTrackMenuPick=race or hotlap.
	static bool bPicked = false;
	FString Pick;
	if (!bPicked && FParse::Param(FCommandLine::Get(), TEXT("OsdsPreflight")) && FParse::Value(FCommandLine::Get(), TEXT("OsdsTrackMenuPick="), Pick))
	{
		bPicked = true;
		const int32 PickRow = Pick.Equals(TEXT("race"), ESearchCase::IgnoreCase) ? int32(RowRace) : int32(RowHotLap);
		FTimerHandle Handle;
		GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [Choose, PickRow, Pick]()
		{
			UE_LOG(LogTemp, Display, TEXT("TRACK MENU: the review drive chooses '%s'"), *Pick);
			Choose(PickRow);
		}), 3.f, false);
	}
}

void AOsdsPlayerController::OpenRaceSetup(int32 Row)
{
	using OsdsRaceMenu::ESetupRow;
	const AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	if (!Mode) return;
	const FOsdsTrack* Track = RaceTrackId.IsEmpty() ? nullptr : OsdsTracks::Find(RaceTrackId);
	if (!Track) Track = OsdsRaceMenu::TrackToOffer(OsdsTracks::Chosen(), OsdsPreferences::GetString(TEXT("race_track"), FString()), Mode->GetPlace().Lon, Mode->GetPlace().Lat);
	if (!Track)
	{
		ShowMessage(TEXT("No race track in the game's data"), 3.f);
		return;
	}
	RaceTrackId = Track->Id;
	const AOsdsVehicle* Mine = Cast<AOsdsVehicle>(GetPawn());
	const FString CarId = Mine ? Mine->GetVehicleMovement()->GetCarDefinition().Id : Mode->GetCarId();
	const FOsdsRaceLength Length = UOsdsRaceSubsystem::LengthAt(*Track, CarId);
	const int32 Percent = UOsdsRaceSubsystem::GetChosenLength();
	OsdsRaceMenu::FSetup Offer;
	Offer.Track = Track->Name;
	Offer.Place = FString::Printf(TEXT("%s · %s. Choose it to change it."), *OsdsTracks::Detail(*Track), *OsdsRouteText::Distance(Track->LengthMi * 1609.344));
	Offer.Cars = FMath::Max(UOsdsRaceSubsystem::GetChosenCars(), 1);
	Offer.Level = UOsdsRaceSubsystem::GetChosenLevel();
	Offer.Laps = UOsdsRaceSubsystem::GetChosenLaps();
	Offer.RaceValue = OsdsRaceMenu::LengthText(Length, MedalLineS(Track->Id, CarId));
	Offer.LengthNote = OsdsRaceSeries::MenuNote(OsdsRaceSeries::RulesFor(OsdsRaceStart::ClassOf(CarId)), Length);
	Offer.LengthValue = Percent > 0 ? FString::Printf(TEXT("%d%%"), Percent) : FString(TEXT("Own laps"));
	CloseOverlays();
	TSharedRef<SOsdsListMenu> List = SNew(SOsdsListMenu)
		.Title(TEXT("Race"))
		.Help(TEXT("Cars like yours on the same physics. The first visit to a track takes a while to load."))
		.Footer(OsdsTracks::Disclaimer)
		.Items(OsdsRaceMenu::SetupItems(Offer))
		.Row(Row)
		.bPad(bUsingGamepad)
		.OnChoose_Lambda([this](int32 Index)
		{
			switch (static_cast<ESetupRow>(Index))
			{
			case ESetupRow::Start: StartRaceAt(FString(RaceTrackId)); break;
			case ESetupRow::Track: OpenRaceTrackPick(); break;
			case ESetupRow::Cars: StepRaceCars(); OpenRaceSetup(Index); break;
			case ESetupRow::Drivers: StepRaceDrivers(); OpenRaceSetup(Index); break;
			case ESetupRow::Length: StepRaceLength(); OpenRaceSetup(Index); break;
			case ESetupRow::Laps: StepRaceLaps(); OpenRaceSetup(Index); break;
			default: break;
			}
		})
		.OnBack_Lambda([this]()
		{
			// The track offered next time is worked out afresh.
			RaceTrackId.Reset();
			const UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(GetWorld());
			if (Race && Race->GetPhase() == EOsdsRacePhase::Finished && Race->DoResultsStay() && !IsMenuButtonDown()) OpenRaceResults(static_cast<int32>(OsdsRaceMenu::EResultRow::Change));
			else LeaveSubScreen();
		});
	ListPanel = List;
	ShowOverlay(List, List);
}

void AOsdsPlayerController::OpenRaceTrackPick()
{
	CloseOverlays();
	TArray<SOsdsListMenu::FItem> Items;
	TArray<FString> Ids;
	for (const bool bOvals : { true, false })
	{
		for (const FOsdsTrack* T : TrackGroup(bOvals))
		{
			if (!OsdsRaceMenu::CanRaceAt(*T)) continue;
			SOsdsListMenu::FItem Item;
			Item.Icon = OsdsTheme::EIcon::Flag;
			Item.Title = T->Name;
			Item.Note = OsdsTracks::Detail(*T);
			Item.Value = OsdsRouteText::Distance(T->LengthMi * 1609.344);
			Items.Add(Item);
			Ids.Add(T->Id);
		}
	}
	const int32 Now = FMath::Max(Ids.Find(RaceTrackId), 0);
	const int32 TrackRow = static_cast<int32>(OsdsRaceMenu::ESetupRow::Track);
	TSharedRef<SOsdsListMenu> List = SNew(SOsdsListMenu)
		.Title(TEXT("Pick a track"))
		.Help(TEXT("Ovals first, then road courses."))
		.Footer(OsdsTracks::Disclaimer)
		.Items(Items)
		.Row(Now)
		.bPad(bUsingGamepad)
		.OnChoose_Lambda([this, Ids](int32 Index)
		{
			if (!Ids.IsValidIndex(Index)) return;
			RaceTrackId = Ids[Index];
			OpenRaceSetup();  // on the start row: one more press races
		})
		.OnBack_Lambda([this, TrackRow]() { OpenRaceSetup(TrackRow); });
	ListPanel = List;
	ShowOverlay(List, List);
}

void AOsdsPlayerController::StartRaceAt(const FString& TrackId, const FString& QuickId, int32 Level)
{
	const FOsdsTrack* Track = OsdsTracks::Find(TrackId);
	UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(GetWorld());
	const AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	if (!Track || !Race || !Mode) return;
	if (Race->IsOn()) Race->EndRace();
	if (QuickId.IsEmpty())
	{
		// The number the row shows (a console's 0 cars is 1 here).
		UOsdsRaceSubsystem::SetChosenCars(UOsdsRaceSubsystem::GetChosenCars());
		OsdsPreferences::SetString(TEXT("race_track"), Track->Id);
	}
	RaceTrackId.Reset();
	ReturnPage = -1;
	// Already there, or on the way (Continue at this track loads behind the start screen): no new trip.
	auto AwayM = [Track](double Lon, double Lat)
	{
		return FVector2d((Lon - Track->StartLon) * 111320.0 * FMath::Cos(FMath::DegreesToRadians(Track->StartLat)), (Lat - Track->StartLat) * 110574.0).Size();
	};
	bool bHere = OsdsTracks::Chosen() == Track->Id && AwayM(Mode->GetPlace().Lon, Mode->GetPlace().Lat) < 50.0;
	double Lon = 0.0, Lat = 0.0;
	if (bHere && GetPawn()) bHere = Mode->WorldToLonLat(GetPawn()->GetActorLocation(), Lon, Lat) && AwayM(Lon, Lat) < 2000.0;
	if (bHere) CloseOverlays();
	else
	{
		ChoosePlace(OsdsTracks::ToPlace(*Track));
		OsdsTracks::SetChosen(Track->Id);
	}
	Race->AskRace(Track->Id, Level > 0 ? Level : UOsdsRaceSubsystem::GetChosenLevel(), QuickId);
	UE_LOG(LogTemp, Display, TEXT("RACE asked for at %s (%s)"), *Track->Id, bHere ? TEXT("already there") : TEXT("going there"));
}

void AOsdsPlayerController::OpenRaceResults(int32 Row)
{
	const UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(GetWorld());
	if (!Race || Race->GetPhase() != EOsdsRacePhase::Finished || Race->GetStandings().IsEmpty()) return;
	const TArray<FOsdsRaceStanding>& All = Race->GetStandings();
	OsdsRaceMenu::FResult Result;
	Result.Place = Race->GetPlayerPosition();
	Result.Cars = All.Num();
	Result.GridPlace = Race->GetPlayerGridPlace();
	Result.PenaltyS = Race->GetPenaltyS();
	Result.LimitsS = Race->GetTrackLimitPenaltyS();
	Result.Level = Race->GetLevel();
	Result.bOval = Race->IsOval();
	FString Table;
	ResultsFinished = 0;
	for (int32 i = 0; i < All.Num(); ++i)
	{
		const FOsdsRaceStanding& S = All[i];
		if (S.bPlayer) { Result.BestLapS = S.BestLapS; Result.LapsDown = S.LapsDown; }
		if (S.BestLapS > 0.0 && (Result.FastestLapS <= 0.0 || S.BestLapS < Result.FastestLapS)) Result.FastestLapS = S.BestLapS;
		if (S.FinishS > 0.0) ++ResultsFinished;
		const FString Down = OsdsRaceRules::LapsDownText(S.LapsDown);
		const FString Time = S.FinishS <= 0.0 ? FString(TEXT("last lap")) : i == 0 ? FOsdsLapTimer::Format(S.FinishS) : !Down.IsEmpty() ? Down : FString::Printf(TEXT("+%.3f"), S.FinishS - All[0].FinishS);
		Table += FString::Printf(TEXT("%s%d.  %s   %s"), i > 0 ? TEXT("\n") : TEXT(""), i + 1, *S.Name, *Time);
	}
	// Opened on the move, the world waits; on a car that has stopped it runs on, so the others finish and the table follows
	// them. A table made again for a new finisher keeps what the first one did.
	const bool bPause = IsResultsOpen() ? IsPaused() : OsdsRaceMenu::PausesAt(GetPawn() ? GetPawn()->GetVelocity().Size() / 100.0 : 0.0);
	CloseOverlays();
	ReturnPage = -1;
	bResultsOpened = true;
	TSharedRef<SOsdsListMenu> List = SNew(SOsdsListMenu)
		.Title(TEXT("Race finished"))
		.Help(OsdsRaceMenu::Headline(Result))
		.Footer(OsdsRaceMenu::Tip(Result))
		.Items(OsdsRaceMenu::ResultItems(Race->GetTrackName(), Table))
		.Row(Row)
		.bPad(bUsingGamepad)
		.bChooseWithCard(true)
		.OnChoose_Lambda([this](int32 Index)
		{
			UOsdsRaceSubsystem* Now = UOsdsRaceSubsystem::Get(GetWorld());
			switch (static_cast<OsdsRaceMenu::EResultRow>(Index))
			{
			case OsdsRaceMenu::EResultRow::Again: RestartDrive(); break;
			case OsdsRaceMenu::EResultRow::Change:
				RaceTrackId = Now ? Now->GetTrackId() : FString();
				OpenRaceSetup();
				break;
			case OsdsRaceMenu::EResultRow::FreeDrive:
				if (Now) Now->EndRace();
				CloseOverlays();
				ShowMessage(TEXT("Free drive. Stop in the start box for a hot lap or another race."), 4.f);
				break;
			default: break;
			}
		})
		// Back: the drive, with a clear view. The menu's Race row brings the results and the choices back.
		.OnBack_Lambda([this]()
		{
			CloseOverlays();
			ShowMessage(OsdsRaceMenu::ClosedHint(bUsingGamepad), 6.f);
		});
	ListPanel = List;
	ResultsList = List;
	ShowOverlay(List, List, bPause);
}

bool AOsdsPlayerController::IsResultsOpen() const
{
	const TSharedPtr<SOsdsListMenu> Results = ResultsList.Pin();
	return Results.IsValid() && OverlayWidget.Get() == Results.Get();
}

void AOsdsPlayerController::UpdateRaceResults(float DeltaTime)
{
	const UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(GetWorld());
	if (!Race || Race->GetPhase() != EOsdsRacePhase::Finished)
	{
		// A race that ended by itself (the car changed, a new place) takes its results away.
		if (IsResultsOpen()) CloseOverlays();
		bResultsOpened = false;
		ResultsStoppedS = 0.0;
		return;
	}
	if (IsResultsOpen())
	{
		int32 Finished = 0;
		for (const FOsdsRaceStanding& S : Race->GetStandings()) if (S.FinishS > 0.0) ++Finished;
		if (Finished != ResultsFinished) OpenRaceResults(ResultsList.Pin()->GetSelected());
		return;
	}
	if (bResultsOpened || !Race->DoResultsStay() || IsOverlayOpen() || (InputTape && InputTape->IsReplaying())) return;
	const APawn* Car = GetPawn();
	ResultsStoppedS = Car && Car->GetVelocity().Size() < 50.0 ? ResultsStoppedS + DeltaTime : 0.0;
	if (ResultsStoppedS > 1.0) OpenRaceResults();
}

void AOsdsPlayerController::AskRestart(bool bFromMenu)
{
	if (!IsInRace())
	{
		RestartDrive();
		return;
	}
	RestartHold.Cancel();
	CloseOverlays();
	// "No" goes back to the pause menu only when the question came from it.
	if (!bFromMenu) ReturnPage = -1;
	TArray<SOsdsListMenu::FItem> Items;
	SOsdsListMenu::FItem Stay;
	Stay.Icon = OsdsTheme::EIcon::Drive;
	Stay.Title = TEXT("Keep racing");
	Stay.Note = TEXT("Nothing changes");
	Items.Add(Stay);
	SOsdsListMenu::FItem Again;
	Again.Icon = OsdsTheme::EIcon::Flag;
	Again.Title = TEXT("Restart the race");
	Again.Note = TEXT("From the grid. This race is lost.");
	Items.Add(Again);
	TSharedRef<SOsdsListMenu> Confirm = SNew(SOsdsListMenu)
		.Title(TEXT("Restart the race?"))
		.Help(TEXT("The race waits while you choose."))
		.Items(Items)
		.bPad(bUsingGamepad)
		.OnChoose_Lambda([this](int32 Index)
		{
			if (Index == 1) RestartDrive();
			else LeaveSubScreen();
		})
		.OnBack_Lambda([this]() { LeaveSubScreen(); });
	ListPanel = Confirm;
	ShowOverlay(Confirm, Confirm);
}

void AOsdsPlayerController::RestartDrive()
{
	UWorld* World = GetWorld();
	AOsdsGameMode* Mode = World ? World->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	if (!Mode) return;
	// A race: the same race again, from the back of the grid.
	if (UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(World); Race && Race->IsOn())
	{
		const int32 Level = Race->GetLevel();
		const FString QuickId = Race->GetQuickId();
		Race->EndRace();
		FString Why;
		CloseOverlays();
		if (Race->StartRace(Level, &Why, QuickId))
		{
			UE_LOG(LogTemp, Display, TEXT("RESTART race at %s (level %d)"), *Race->GetTrackName(), Level);
			ShowMessage(TEXT("Race restarted"), 2.f);
		}
		else
		{
			ShowMessage(Why, 3.f);
		}
		return;
	}
	// At a race track: back to the start box, stopped, and the lap that ran is dropped.
	const AOsdsHUD* Hud = Cast<AOsdsHUD>(GetHUD());
	const TSharedPtr<FOsdsDriveHud> Drive = Hud ? Hud->GetDriveHud() : nullptr;
	FVector Ground;
	FRotator Heading;
	if (Drive.IsValid() && Drive->GetStartBoxPose(World, Ground, Heading) && Mode->PlaceCarAt(this, Ground, Heading))
	{
		Drive->AbandonLap();
		CloseOverlays();
		UE_LOG(LogTemp, Display, TEXT("RESTART at the start box of %s"), *Drive->GetLapTimer().GetGate().TrackId);
		ShowMessage(TEXT("Back at the start box: the clock starts at the line"), 3.f);
		return;
	}
	if (Mode->ReturnToDriveStart(this))
	{
		CloseOverlays();
		UE_LOG(LogTemp, Display, TEXT("RESTART at the start of the drive"));
		ShowMessage(TEXT("Back where this drive began"), 3.f);
		return;
	}
	ShowMessage(Mode->HasDriveStart() ? TEXT("The start is too far away now: use Where to? to go somewhere new") : TEXT("Nothing to restart yet"), 3.f);
}

void AOsdsPlayerController::OpenQuitConfirm()
{
	CloseOverlays();
	TArray<SOsdsListMenu::FItem> Items;
	SOsdsListMenu::FItem Stay;
	Stay.Icon = OsdsTheme::EIcon::Drive;
	Stay.Title = bAtStart ? TEXT("Stay") : TEXT("Keep driving");
	Stay.Note = bAtStart ? TEXT("Back to the start screen") : TEXT("Back to the menu");
	Items.Add(Stay);
	SOsdsListMenu::FItem Quit;
	Quit.Icon = OsdsTheme::EIcon::Back;
	Quit.Title = TEXT("Quit to the desktop");
	Quit.Note = TEXT("Close the game");
	Items.Add(Quit);
	TSharedRef<SOsdsListMenu> Confirm = SNew(SOsdsListMenu)
		.Title(TEXT("Quit the game?"))
		.Help(TEXT("Your settings and car setups are already saved."))
		.Items(Items)
		.bPad(bUsingGamepad)
		.OnChoose_Lambda([this](int32 Index)
		{
			if (Index == 1)
			{
				UE_LOG(LogTemp, Display, TEXT("Quit to the desktop from the pause menu"));
				UKismetSystemLibrary::QuitGame(this, this, EQuitPreference::Quit, false);
				return;
			}
			LeaveSubScreen();
		})
		.OnBack_Lambda([this]() { LeaveSubScreen(); });
	ListPanel = Confirm;
	ShowOverlay(Confirm, Confirm);
}

void AOsdsPlayerController::OpenWhereTo()
{
	CloseOverlays();
	SearchPanel = SNew(SOsdsPlaceSearch)
		.OnChoose_Lambda([this](const FOsdsPlace& Place)
		{
			// Go there now, or make it the GPS's stop.
			const FOsdsPlace Found = Place;
			const TSharedPtr<SWidget> Focused = FSlateApplication::Get().GetUserFocusedWidget(0);
			const TWeakPtr<SWidget> ResultFocus = SearchPanel->GetChoiceButtons().Contains(Focused)
				? Focused : SearchPanel->FocusTarget(bUsingGamepad);
			TArray<SOsdsListMenu::FItem> Items;
			SOsdsListMenu::FItem Go;
			Go.Icon = OsdsTheme::EIcon::Map;
			Go.Title = TEXT("Go there now");
			Go.Note = TEXT("Jump to the place and drive from there");
			Items.Add(Go);
			SOsdsListMenu::FItem Stop;
			Stop.Icon = OsdsTheme::EIcon::Route;
			Stop.Title = TEXT("Make it your stop");
			Stop.Note = TEXT("The GPS takes you there on the roads");
			Stop.bCourse = true;
			Items.Add(Stop);
			TSharedRef<SOsdsListMenu> Choice = SNew(SOsdsListMenu)
				.Title(Found.Title)
				.Help(FString::Printf(TEXT("%.5f, %.5f"), Found.Lat, Found.Lon))
				.Items(Items)
				.bPad(bUsingGamepad)
				.OnChoose_Lambda([this, Found](int32 Index)
				{
					if (Index == 0) { ChoosePlace(Found); return; }
					CloseOverlays();
					FOsdsRouteStop Stop;
					Stop.Title = Found.Title;
					// A track keeps its whole name: the state, and which of two tracks in one place.
					if (const FOsdsTrack* Track = Found.TrackId.IsEmpty() ? nullptr : OsdsTracks::Find(Found.TrackId)) Stop.Title = Track->Name;
					else Found.Title.Split(TEXT(","), &Stop.Title, nullptr);
					Stop.Lon = Found.Lon;
					Stop.Lat = Found.Lat;
					if (UOsdsRouteSubsystem* Gps = UOsdsRouteSubsystem::Get(GetWorld())) Gps->StartRoute({ Stop });
				})
				.OnBack_Lambda([this, ResultFocus]()
				{
					if (IsMenuButtonDown())
					{
						CloseOverlays();
						return;
					}
					ShowOverlay(SearchPanel.ToSharedRef(), ResultFocus.Pin());
					ListPanel.Reset();
				});
			ListPanel = Choice;
			ShowOverlay(Choice, Choice);
		})
		.OnSurprise_Lambda([this]() { return SurpriseMe(); })
		.OnClose_Lambda([this]() { LeaveSubScreen(); });
	ShowOverlay(SearchPanel.ToSharedRef(), SearchPanel->FocusTarget(bUsingGamepad));
}
