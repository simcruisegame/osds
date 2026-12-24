// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsDunk.h"
#include "Gameplay/OsdsDriveHints.h"
#include "GameFramework/PlayerController.h"
#include "Gameplay/OsdsDriverShaping.h"
#include "Gameplay/OsdsHaptics.h"
#include "Gameplay/OsdsHoldRestart.h"
#include "Gameplay/OsdsRaceMessages.h"
#include "Gameplay/OsdsVehicleControl.h"
#include "Gameplay/OsdsWheelDevice.h"
#include "OsdsPlayerController.generated.h"

class UOsdsInputConfig;
class SOsdsPlaceSearch;
class SOsdsRoadAtlas;
class SWidget;
struct FOsdsPlace;
struct FOsdsAtlasView;
class AOsdsHUD;
class FOsdsInputTapeDriver;
class AOsdsPlayerCameraManager;
class SOsdsPauseMenu;
class SOsdsRoutePlanner;
struct FOsdsMenuState;
enum class EOsdsMenuRow : uint8;
enum class EOsdsStartRow : uint8;
enum class EOsdsUpdateRow : uint8;

/**
 * The driver. Reads the Enhanced Input actions built in code, shapes them into
 * pedal positions and a rack angle (FOsdsDriverShaper), hands them to the
 * possessed IOsdsVehicleControl pawn every frame, and drives the pad's
 * rumble from the tyres' state. Discrete controls map to Godot's: C/Y camera,
 * F2/L3 HUD, T/B gearbox, E,Q/RB,X shifts, R/View recover, Tab/Menu atlas.
 */
UCLASS()
class OSDS_API AOsdsPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	AOsdsPlayerController();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void SetupInputComponent() override;
	virtual void PlayerTick(float DeltaTime) override;
	virtual void OnPossess(APawn* InPawn) override;
	virtual void OnUnPossess() override;

	bool HasVehicle() const { return GetVehicle() != nullptr; }
	IOsdsVehicleControl* GetVehicle() const;
	const FOsdsDriveTelemetry& GetTelemetry() const { return Telemetry; }
	const FOsdsVehicleSetup& GetCachedVehicleSetup() const { return Setup; }
	const FOsdsDriverCommand& GetLastCommand() const { return LastCommand; }
	const FOsdsDriverShaper& GetShaper() const { return Shaper; }
	const FOsdsRumble& GetLastRumble() const { return LastRumble; }
	/** Pad record and replay (-OsdsRecordInput, F9, -OsdsReplayInput=FILE). */
	const FOsdsInputTapeDriver* GetInputTape() const { return InputTape.Get(); }
	bool IsAbsActive() const { return Haptics.IsAbsActive(); }
	bool IsUsingGamepad() const { return bUsingGamepad; }
	UOsdsInputConfig* GetInputConfig() const { return InputConfig; }
	EOsdsRumbleBackend GetRumbleBackend() const { return RumbleBackend; }

	void ShowMessage(const FString& Text, float Seconds = 3.f);
	/** A race message, which waits its turn on the HUD (AOsdsHUD::ShowRaceMessage), and none left of a race. */
	void ShowRaceMessage(EOsdsRaceMessage Kind, const FString& Text, float Seconds, float ExpireS = 0.f);
	void ClearRaceMessages();
	/** The gearbox refused a shift: the pad buzzes twice. */
	void NotifyShiftRefused() { Haptics.NotifyShiftRefused(); }

	/** Scripted end-to-end check of the input routing, like Godot's
	 *  checks/PadSteer.gd: injects stick, key and trigger events through the
	 *  real Enhanced Input stack and logs OSDS SHELL SELF-TEST PASSED/FAILED.
	 *  With Quit=1 the game exits afterwards: exit code 0 when it passes,
	 *  1 (a forced exit after the log is flushed) when it fails. */
	UFUNCTION(Exec)
	void OsdsShellSelfTest(int32 Quit = 0);

	/** Scripted drive for documentation captures: accelerate, corner, brake,
	 *  and screenshot each view and HUD level into Saved/Screenshots. */
	UFUNCTION(Exec)
	void OsdsShellCapture(int32 Quit = 0);

	/** The place search (/ key; X in the atlas): the game pauses while it is open.
	 *  From the atlas, B goes back to the atlas. */
	void OpenPlaceSearch(bool bGamepad, bool bFromAtlas = false);
	/** The same search, for the place a road trip goes to. */
	void OpenTripPlaceSearch();
	/** The road atlas (Tab, Menu). */
	void OpenRoadAtlas();
	/** Close the search or the atlas and give the drive back. */
	void CloseOverlays();
	bool IsOverlayOpen() const { return OverlayWidget.IsValid(); }
	/** The first drive's card is up: the HUD's messages wait for the player behind it. */
	bool IsFirstDriveCardOpen() const { return ListPanel.IsValid() && FirstDriveCard.Pin() == ListPanel; }
	TSharedPtr<SOsdsRoadAtlas> GetRoadAtlas() const { return AtlasPanel; }
	TSharedPtr<SOsdsPlaceSearch> GetPlaceSearch() const { return SearchPanel; }

	/** Simulated key and axis events through the real Enhanced Input stack (scripts and captures). */
	void InjectKey(const FKey& Key, bool bPressed);
	void InjectAxis(const FKey& Key, float Value);

private:
	FOsdsRawControls ReadRawControls() const;
	/** The car is placed but the loading screen still covers it (AOsdsGameMode::IsSettling). */
	bool IsBehindLoading() const;
	void UpdateRumble(float DeltaTime);
	void StopRumble();
	void ShowMenuHint();
	/** Says once where daylight is, when the player's clock makes the drive dark (OsdsTimeOfDay::NightHint). */
	void UpdateNightHint();
	/** The distance driven since the last frame and the state the car is in, into the logbook. */
	void UpdateLogbook();
	/** The planned lap the medals use: the stock car at the track (0: none). */
	double MedalLineS(const FString& TrackId, const FString& CarId) const;
	void TickSelfTest(float DeltaTime);
	void TickCapture(float DeltaTime);
	AOsdsHUD* GetSimHUD() const;
	void ShowOverlay(const TSharedRef<SWidget>& Widget, const TSharedPtr<SWidget>& Focus, bool bPause = true);
	void StartMenuInput();
	void StopMenuInput();
	void ChoosePlace(const FOsdsPlace& Place);
	/** The atlas's cockpit settings: 0 sound, 1 HUD level, 2 head motion, 3 rumble strength. */
	void ChangeSetting(int32 Index);
	/** Automatic, manual, or manual with the driver's own clutch (OsdsDriveHintText::EGearbox): set at once, saved, and said. */
	void SetGearbox(int32 Gearbox);
	int32 GetGearbox() const;
	/** The three gearbox choices in a short list, each with this device's buttons. */
	void OpenGearbox();
	bool SurpriseMe();
	FOsdsAtlasView AtlasView() const;
	AOsdsPlayerCameraManager* GetSimCamera() const;

public:
	void OnToggleTransmission();
private:
	void OnShiftUp();
	void OnShiftDown();
	void OnStartEngine();
	void OnCycleCamera();
	void OnCycleHud();
	void OnToggleAtlas();
	void OnFindPlace();
	void OnRecover();
	/** Recover went down / came up: a tap recovers, a hold restarts (FOsdsHoldRestart). */
	void OnRecoverPressed();
	void OnRecoverReleased();
	void OnToggleSound();
	/** D-pad Right / F4: the tuning menu, standing still. */
	void OnTuning();

public:
	/** Open the tuning menu for the car being driven (tests call it directly). */
	void OpenTuning();
	TSharedPtr<class SOsdsTuningMenu> GetTuningMenu() const { return TuningPanel; }
	/** Open the seat and view menu over the live driver's view. */
	void OpenSeatMenu();
	TSharedPtr<class SOsdsSeatMenu> GetSeatMenu() const { return SeatPanel; }

	/** The pause menu (Menu, Tab) and the GPS screens: OsdsPlayerControllerMenu.cpp. */
	void OpenPauseMenu(int32 Page = 0, int32 Row = 0);
	/** The page the Menu button opens the pause menu on, every time: Drive, on its first row. */
	static constexpr int32 PauseMenuOpenPage = 0;
	/** How far the hold of Recover (View, R) has come toward a restart, 0 to 1: the HUD's ring. */
	float GetRestartHoldFraction() const;
	/** The game has put the car down somewhere else (a reset): the pedals, the rumble and the camera start afresh there. */
	void OnCarPlaced();
	/** Leave a screen the pause menu opened: B goes back to the menu, on the row that opened it;
	 *  Menu (Start), or a screen opened from the drive, goes back to the drive. */
	void LeaveSubScreen();
	/** The last input was the pad (true) or the keyboard and mouse (false): the hints and the
	 *  mouse cursor follow it (the menu input watcher calls it). */
	void NotePadUse(bool bPad);
	/** Pad focus back onto the open screen when it was lost (the menu input watcher calls it). */
	void RefocusOverlay();
	/** Is the pad's Menu (Start) button down now? */
	bool IsMenuButtonDown() const;
	void OpenRoutePlanner();
	void OpenFamousRoads();
	/** To the road's start; its route, and with it the clock, comes when the road is ready. */
	void GoToFamousRoad(const struct FOsdsFamousRoad& Road);
	/** Race tracks: Oval tracks or Road courses, then the track (OsdsTracks). */
	void OpenRaceTracks();
	void OpenTrackList(bool bOvals);
	/** Each car's best lap at each track (the lap book); choosing one starts at that track. */
	void OpenBestLaps();
	/** The start screen, over the start place while it loads; the car is held until a drive begins. */
	void OpenStartScreen(EOsdsStartRow Row);
	void OpenStartScreen();
	/** A road trip: a surprise town or a place of your own. Problem: why the last try gave no trip. */
	void OpenRoadTrip(const FString& Problem = FString());
	/** While the town and the way to it are looked for. */
	void OpenTripSearch();
	/** The end of a road trip: time, distance, average speed, again. */
	void OpenTripCard();
	/** What has been driven: distance, time, states, medals, each car (FOsdsLogbook). */
	void OpenLogbook();
	/** Credits, the not-affiliated line, safety and privacy (OsdsLegal). */
	void OpenCredits();
	/** The game's version, the check for a new one, and the update from its download to its install (OsdsUpdateMenu). */
	void OpenUpdate();
	void ChooseUpdate(EOsdsUpdateRow Row);
	/** Settings > Controls: what every button does, and the place to change them. bPadView: opens on the controller's side. */
	void OpenControls(bool bPadView);
	/** Settings > Steering wheel, and osds.Wheel.Setup: asks for each movement in turn and remembers which axis made it. */
	void StartWheelSetup();
	/** The first drive's card with the main controls. bFromPage: asked for on the Controls page, and back there after it. */
	void OpenControlsCard(bool bFromPage);
	/** The track menu of the start box: a hot lap against the ghost, or a race (cars, drivers, laps). Row: the row chosen when it opens. */
	void OpenTrackStart(int32 Row = 0);
	/** The race set-up, from anywhere: start, track, cars, drivers, length (OsdsRaceMenu). Row: the row chosen when it opens. */
	void OpenRaceSetup(int32 Row = 0);
	/** The set-up's track: every track a race can start at. */
	void OpenRaceTrackPick();
	/** A quick race (OsdsQuickRace) before it starts: start, laps, drivers. */
	void OpenQuickRace(const FString& QuickId, int32 Row = 0);
	/** The season the player is in (OsdsRaceSeason): its next race, the laps, the points table. With none yet, the list of seasons. */
	void OpenSeason(int32 Row = 0);
	void OpenSeasonList();
	/** "Start over?" for the season: its points go. */
	void OpenSeasonRestart();
	/** The laps of a race here and now, as its menu shows them. */
	struct FLapsNow
	{
		int32 Laps = 0, Full = 0, Usual = 0;
		double Minutes = 0.0;
		/** OsdsRaceMenu::LapsNote and "20 laps · about 16 min". */
		FString Note, Value;
	};
	/** QuickId: a quick race or a race of a season; empty: the player's own race there. */
	FLapsNow LapsNow(const FString& TrackId, const FString& CarId, const FString& QuickId) const;
	/** One choice up (Dir 1) or down (-1), remembered for that race. bRound: from the full distance to 1 lap. */
	void StepLaps(const FString& TrackId, const FString& CarId, const FString& QuickId, int32 Dir, bool bRound);
	/** Goes to the set-up's track (unless the car is at it) and starts the race there. QuickId: a quick race (OsdsQuickRace)
	 *  instead of the set-up's, whose choices stay saved as they are. Level 0: the drivers the player chose. */
	void StartRaceAt(const FString& TrackId, const FString& QuickId = FString(), int32 Level = 0);
	/** After the player's flag: the results and what next. Paused if the car still moves; else the world runs on and the car is held. */
	void OpenRaceResults(int32 Row = 0);
	/** This race's results were opened: the drive's screen no longer shows them. */
	bool WereResultsOpened() const { return bResultsOpened; }
	/** What the driver drives with now, for the hints' words. */
	EOsdsDriveDevice GetDriveDevice() const;
	/** Under a new place's name: how to go, and how to go elsewhere, for this device. */
	FString GetDriveOffHint() const;
	/** Add your car: the model files found, the cars already added. Problem: why the last try gave no car. */
	void OpenAddCar(const FString& Problem = FString());
	/** Every drivable car by name; only the chosen one is loaded. */
	void OpenCarList();
	/**
	 * Change the car without a stop: the present car drives on while the new one loads on workers and in small steps, then
	 * they swap where the car is. The last one asked for counts. A race start, leaving the place or another car change
	 * gives it up. bRemember: the next start uses it too.
	 */
	void SwitchCar(const FString& CarId, bool bRemember = true);
	/** The car SwitchCar is loading; empty when none. */
	const FString& GetCarLoading() const { return CarLoading; }
	/** Which game car the new one drives like. */
	void OpenAddCarDrives(const FString& File);
	/** One added car: drive it, turn it round, stand it up, remove it. */
	void OpenAddedCar(const FString& CarId);
	void OpenRemoveCar(const FString& CarId);
	void OpenWhereTo();
	/** Restart: the same race again from the grid; at a race track, the start box; anywhere else, where this drive began. */
	void RestartDrive();
	/** Restart, asked for: in a race that is on, the question first (a yes restarts it); else RestartDrive at once.
	 *  bFromMenu: "no" goes back to the pause menu. */
	void AskRestart(bool bFromMenu);
	/** A race is on that a restart would throw away (from the grid to the flag). */
	bool IsInRace() const;
	/** "Quit the game?": Keep driving (first, so a stray A keeps you driving) or Quit to the desktop; B goes back. */
	void OpenQuitConfirm();
	TSharedPtr<SOsdsPauseMenu> GetPauseMenu() const { return PausePanel; }
	TSharedPtr<SOsdsRoutePlanner> GetRoutePlanner() const { return PlannerPanel; }
	/** What a pause menu row does (Dir 0 choose, -1 / +1 change, 2 back to stock). */
	void MenuAction(EOsdsMenuRow Row, int32 Dir);
	FOsdsMenuState MenuState() const;
	/** "Clear saved places" was pressed once: until then a second press clears (s). */
	double ClearPlacesUntil = 0.0;

	/** Engine sound on (M toggles it). */
	bool IsSoundOn() const { return bSoundOn; }

protected:
	void OnToggleLights();
	void OnCycleWipers();
	void StepWipers(int32 Dir);
	void OnCycleLens();
	void OnToggleStats();
	void OnTogglePhysics();

	UPROPERTY(Transient)
	TObjectPtr<UOsdsInputConfig> InputConfig;

	FOsdsDriverShaper Shaper;
	TSharedPtr<FOsdsInputTapeDriver> InputTape;
	FOsdsHapticsModel Haptics;
	/** A USB racing wheel, read each frame (nothing happens without one). */
	FOsdsWheelDevice WheelDevice;
	/** Read the wheel into Raw and drive its force feedback from the last frame's telemetry. */
	void UpdateWheel(FOsdsRawControls& Raw, float DeltaTime);
	/** An H shifter's lever: asks the car for the gear it is in. */
	void UpdatePatternShifter(const FOsdsWheelReading& Wheel, float DeltaTime);
	bool bWheelSeen = false;
	FOsdsPatternShifter PatternShifter;
	FOsdsWheelSetup WheelSetup;
	/** One frame of the wheel's setup: it holds the car and shows what to do next. */
	void UpdateWheelSetup(FOsdsRawControls& Raw, float DeltaTime);
	/** The setup ended without a new profile: osds.Wheel.DirectInput goes back to what it was, and the screen says why. */
	void EndWheelSetup();
	float WheelPromptS = 0.f;
	/** osds.Wheel.DirectInput before the setup turned it on. */
	int32 WheelDirectBefore = 0;
	/** A wheel is connected now, and where its rim was: a wheel takes the hints back from the pad only when it is used. */
	bool bWheelNow = false;
	double LastWheelRim = 0.0;
	FOsdsVehicleSetup Setup;
	FOsdsDriveTelemetry Telemetry;
	FOsdsDriverCommand LastCommand;
	FOsdsRumble LastRumble;
	EOsdsRumbleBackend RumbleBackend = EOsdsRumbleBackend::XInput;
	uint64 RumbleHandles[4] = {0, 0, 0, 0};
	bool bUsingGamepad = false;
	/** The set-up's track. */
	FString RaceTrackId;
	/** Back from a race's menu: to the results when one has just finished, else where it was opened from. */
	void LeaveRaceMenu();
	/** The results menu, the finishers it shows, and whether this race's was opened. */
	TWeakPtr<class SOsdsListMenu> ResultsList;
	int32 ResultsFinished = -1;
	bool bResultsOpened = false;
	double ResultsStoppedS = 0.0;
	bool IsResultsOpen() const;
	void UpdateRaceResults(float DeltaTime);
	bool bSoundOn = true;
	bool bLightsOn = false;
	bool bStatsShown = false;
	bool bPreferencesApplied = false;
	TSharedPtr<SWidget> OverlayWidget;
	TWeakPtr<SWidget> OverlayFocus;
	/** Watches every pad, key and mouse event before the screens get it (OsdsPlayerControllerMenu.cpp). */
	TSharedPtr<class FOsdsMenuInput> MenuInput;
	/** The pause menu page and row that opened the screen now on show, -1 for none (opened from the drive). */
	int32 ReturnPage = -1;
	int32 ReturnRow = 0;
	TSharedPtr<SOsdsPlaceSearch> SearchPanel;
	TSharedPtr<SOsdsRoadAtlas> AtlasPanel;
	TSharedPtr<class SOsdsTuningMenu> TuningPanel;
	TSharedPtr<class SOsdsSeatMenu> SeatPanel;
	/** A tuning saved on the move, waiting for the stop. */
	bool bTuningWaits = false;
	bool bMenuHintShown = false;
	bool bNightHintShown = false;
	/** The car whose seat the camera has (reloaded when the car changes). */
	FString SeatCarId;
	TSharedPtr<SOsdsPauseMenu> PausePanel;
	TSharedPtr<SOsdsRoutePlanner> PlannerPanel;
	/** The start screen, or a screen opened from it, is up: no drive has begun. The world keeps loading under it. */
	bool bAtStart = false;
	bool bStartScreenChecked = false;
	/** The first-drive card was looked at once the car stood on its road; asked once a level. */
	bool bControlsCardChecked = false;
	void UpdateFirstDriveCard();
	TWeakPtr<SWidget> FirstDriveCard;
	/** Is a key that opens the menu still held from a press that a screen took? Its repeats must not open the menu again. */
	bool IsMenuKeyStillHeld() const;
	/** The drawn drive behind the start screen (OsdsMenuScene.h). While it is up the world is neither drawn nor heard. */
	TSharedPtr<SWidget> StartScene;
	void ShowStartScene(bool bShow);
	/** The start screen's row to come back to. */
	EOsdsStartRow StartRow{};
	/** The update went a step on, or the check has its answer: the screen that shows it is made again. */
	void OnUpdateChanged();
	/** Says once that the update is ready or has stopped, as soon as no race and no menu is in the way. */
	void TellUpdateNews();
	TWeakPtr<SWidget> UpdatePanel;
	TArray<EOsdsUpdateRow> UpdateRows;
	/** The step and the answer that screen was made for. */
	int32 UpdateShown = -1;
	TArray<EOsdsStartRow> StartRows;
	/** The update's line that the start screen was made with. */
	FString StartNotice;
	/** The start screen itself, and whether it was offering the last place. */
	TWeakPtr<SWidget> StartPanel;
	bool bStartContinuing = false;
	double LastPlaceNotedS = 0.0;
	/** Follow the road trip's planning and finish with its screens. */
	void UpdateTrip();
	/** The search screen of a road trip is up. */
	bool bTripSearch = false;
	/** Where B goes from Best laps. */
	bool bBestLapsFromLogbook = false;
	/** Make the car away from the game thread, then drive it. */
	void StartAddCar(const FString& File, const FString& BaseCarId);
	void StandCarUp(const FString& CarId);
	void DriveAddedCar(const FString& CarId);
	TSharedRef<SWidget> ShowCarBusy(const FString& Title, const FString& Help);
	bool bAddingCar = false;
	FString CarLoading;
	/** That car is ready and only waits for the menu to close. */
	bool bCarReady = false;
	/** Counts the calls of SwitchCar: an older one's ticker stops itself. */
	int32 CarSwitchSerial = 0;
	void StopCarSwitch();
	/** Famous roads, and what to do with a found place. */
	TSharedPtr<SWidget> ListPanel;
	FOsdsHoldRestart RestartHold;
	/** The car in a lake: cars don't swim. */
	FOsdsDunk Dunk;
	/** "Engine stalled: press I" and "Stuck? Press R" when the car will not go. */
	FOsdsDriveHints DriveHints;
	void UpdateDriveHints(const FOsdsRawControls& Raw, float DeltaTime);
	float DunkAtS = -1.f; // -OsdsDunkAt=: captures only
	FString PendingMessage;
	float PendingMessageSeconds = 0.f;

	// Self-test state.
	int32 SelfTestStage = -1;
	float SelfTestClock = 0.f;
	bool bSelfTestQuit = false;
	FString SelfTestFailure;
	int32 SelfTestViewBefore = 0;
	int32 SelfTestHudBefore = 0;

	// Capture script state.
	float CaptureClock = -1.f;
	int32 CaptureShot = 0;
	int32 CaptureTraceTick = -1;
	bool bCaptureQuit = false;
	bool bCaptureParkingBrake = false;
};
