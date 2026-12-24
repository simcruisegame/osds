// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsPlayerController.h"
#include "World/OsdsHitch.h"

#include "AudioDevice.h"
#include "Gameplay/OsdsControls.h"
#include "Gameplay/OsdsMenuScene.h"
#include "Gameplay/OsdsLapBook.h"
#include "Gameplay/OsdsLogbook.h"
#include "Gameplay/OsdsRaceSubsystem.h"
#include "Gameplay/OsdsVersionCheck.h"
#include "World/OsdsTracks.h"
#include "Vehicle/OsdsSteeringGeometry.h"

#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "EnhancedPlayerInput.h"
#include "Engine/LocalPlayer.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsEnvironmentSubsystem.h"
#include "Environment/OsdsTimeOfDay.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Engine.h"
#include "Framework/Application/SlateApplication.h"
#include "Gameplay/OsdsAtlasUI.h"
#include "Gameplay/OsdsDriveHud.h"
#include "Gameplay/OsdsPauseMenu.h"
#include "Gameplay/OsdsPhysicsView.h"
#include "Gameplay/OsdsFeatures.h"
#include "Gameplay/OsdsSeatUI.h"
#include "Gameplay/OsdsTuningUI.h"
#include "Gameplay/OsdsGameMode.h"
#include "Gameplay/OsdsPreferences.h"
#include "OsdsGameInstance.h"
#include "World/OsdsWorldStreamer.h"
#include "Gameplay/OsdsHUD.h"
#include "Gameplay/OsdsInputConfig.h"
#include "Gameplay/OsdsInputTape.h"
#include "Gameplay/OsdsPlayerCameraManager.h"
#include "HAL/IConsoleManager.h"
#include "InputAction.h"
#include "InputKeyEventArgs.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/Parse.h"
#include "Modules/ModuleManager.h"
#include "UnrealClient.h"
#include "Vehicle/OsdsVehicle.h"
#include "Presentation/OsdsCarPresentationComponent.h"
#include "Presentation/OsdsGlassRain.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsShell, Log, All);

namespace
{
	float OsdsSettingValue(const TCHAR* Name)
	{
		const IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name);
		return Var ? Var->GetFloat() : 1.f;
	}
}

static TAutoConsoleVariable<float> CVarRumbleStrength(
	TEXT("osds.Rumble.Strength"), 1.f,
	TEXT("Pad rumble strength 0..1 (0 turns it off). Rumble reads tyre slip, ABS and road texture; it adds no force."));

static TAutoConsoleVariable<float> CVarWheelMaxTorque(
	TEXT("osds.Wheel.MaxTorqueNm"), 2.5f,
	TEXT("The steering wheel's peak force-feedback torque, N m (2.2-2.5 for Logitech G29/G923, 5-25 for direct-drive bases): scales the force curve before compression."));

static TAutoConsoleVariable<int32> CVarWheelForceSign(
	TEXT("osds.Wheel.ForceSign"), 1,
	TEXT("1 or -1: flips the force-feedback direction for a wheel whose driver reports force the other way round (untested hardware)."));

static TAutoConsoleVariable<float> CVarWheelForce(
	TEXT("osds.Wheel.Force"), 0.6f,
	TEXT("USB steering wheel force-feedback strength 0..1 (0 turns it off)."));

static TAutoConsoleVariable<int32> CVarWheelShifter(
	TEXT("osds.Wheel.Shifter"), 1,
	TEXT("An H shifter's lever chooses the gear in manual mode. 0: it does nothing, as in 4.3."));

static FAutoConsoleCommandWithWorldAndArgs GOsdsWheelSetupCommand(
	TEXT("osds.Wheel.Setup"),
	TEXT("Set up a USB steering wheel, pedals and shifter: asks for each movement in turn. Turns osds.Wheel.DirectInput on."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* World)
	{
		if (AOsdsPlayerController* Player = World ? Cast<AOsdsPlayerController>(World->GetFirstPlayerController()) : nullptr) Player->StartWheelSetup();
	}));

AOsdsPlayerController::AOsdsPlayerController()
{
	PlayerCameraManagerClass = AOsdsPlayerCameraManager::StaticClass();
	bShowMouseCursor = false;
	bForceFeedbackEnabled = true;
}

void AOsdsPlayerController::BeginPlay()
{
	Super::BeginPlay();
	// The GameInput plugin is loaded for racing wheels only (Config/Windows/WindowsInput.ini turns
	// its pad processing off), so pads, and their rumble, stay on XInput.
	RumbleBackend = EOsdsRumbleBackend::XInput;
	if (IsLocalController())
	{
		SetInputMode(FInputModeGameOnly());
		if (FParse::Param(FCommandLine::Get(), TEXT("OsdsShellSelfTest")))
		{
			OsdsShellSelfTest(1);
		}
		if (FParse::Param(FCommandLine::Get(), TEXT("OsdsShellCapture")))
		{
			OsdsShellCapture(1);
		}
		InputTape = MakeShared<FOsdsInputTapeDriver>();
		InputTape->Begin(*this);
		StartMenuInput();
		if (const UGameInstance* Instance = GetGameInstance())
		{
			if (UOsdsVersionSubsystem* Version = Instance->GetSubsystem<UOsdsVersionSubsystem>()) Version->OnChanged.AddUObject(this, &AOsdsPlayerController::OnUpdateChanged);
		}
	}
}

void AOsdsPlayerController::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	++CarSwitchSerial; // a car still loading is given up
	CloseOverlays();
	ShowStartScene(false);
	StopMenuInput();
	StopRumble();
	UpdateLogbook();
	FOsdsLogbook::Get().Flush();
	FOsdsLapBook::Flush();
	if (InputTape)
	{
		InputTape->End();
	}
	Super::EndPlay(EndPlayReason);
}

void AOsdsPlayerController::SetupInputComponent()
{
	Super::SetupInputComponent();
	if (!InputConfig)
	{
		InputConfig = UOsdsInputConfig::Create(this);
	}
	if (ULocalPlayer* Local = GetLocalPlayer())
	{
		if (UEnhancedInputLocalPlayerSubsystem* Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(Local))
		{
			Subsystem->AddMappingContext(InputConfig->DrivingContext, 0);
			// Esc opens the menu too, whatever keys the player chose. Not in a scripted run, where nothing should open it.
			if (!OsdsControls::IsTestCommandLine(FCommandLine::Get())) Subsystem->AddMappingContext(InputConfig->EscapeContext, 0);
		}
	}
	UEnhancedInputComponent* Input = Cast<UEnhancedInputComponent>(InputComponent);
	if (!Input)
	{
		UE_LOG(LogOsdsShell, Error, TEXT("OSDS needs Enhanced Input (DefaultInputComponentClass)."));
		return;
	}
	Input->BindAction(InputConfig->ToggleTransmission, ETriggerEvent::Started, this, &AOsdsPlayerController::OnToggleTransmission);
	Input->BindAction(InputConfig->ShiftUp, ETriggerEvent::Started, this, &AOsdsPlayerController::OnShiftUp);
	Input->BindAction(InputConfig->ShiftDown, ETriggerEvent::Started, this, &AOsdsPlayerController::OnShiftDown);
	Input->BindAction(InputConfig->StartEngine, ETriggerEvent::Started, this, &AOsdsPlayerController::OnStartEngine);
	Input->BindAction(InputConfig->CycleCamera, ETriggerEvent::Started, this, &AOsdsPlayerController::OnCycleCamera);
	Input->BindAction(InputConfig->CycleHud, ETriggerEvent::Started, this, &AOsdsPlayerController::OnCycleHud);
	Input->BindAction(InputConfig->ToggleAtlas, ETriggerEvent::Started, this, &AOsdsPlayerController::OnToggleAtlas);
	Input->BindAction(InputConfig->Tuning, ETriggerEvent::Started, this, &AOsdsPlayerController::OnTuning);
	Input->BindAction(InputConfig->FindPlace, ETriggerEvent::Started, this, &AOsdsPlayerController::OnFindPlace);
	// A tap recovers the car (on release); held 0.4 s it restarts the drive.
	Input->BindAction(InputConfig->Recover, ETriggerEvent::Started, this, &AOsdsPlayerController::OnRecoverPressed);
	Input->BindAction(InputConfig->Recover, ETriggerEvent::Completed, this, &AOsdsPlayerController::OnRecoverReleased);
	Input->BindAction(InputConfig->Recover, ETriggerEvent::Canceled, this, &AOsdsPlayerController::OnRecoverReleased);
	Input->BindActionValueLambda(InputConfig->MinimapIn, ETriggerEvent::Started, [this](const FInputActionValue&) { if (AOsdsHUD* Hud = GetSimHUD()) Hud->ZoomMinimap(-1); });
	Input->BindActionValueLambda(InputConfig->MinimapOut, ETriggerEvent::Started, [this](const FInputActionValue&) { if (AOsdsHUD* Hud = GetSimHUD()) Hud->ZoomMinimap(1); });
	Input->BindAction(InputConfig->ToggleSound, ETriggerEvent::Started, this, &AOsdsPlayerController::OnToggleSound);
	Input->BindAction(InputConfig->ToggleLights, ETriggerEvent::Started, this, &AOsdsPlayerController::OnToggleLights);
	Input->BindAction(InputConfig->CycleWipers, ETriggerEvent::Started, this, &AOsdsPlayerController::OnCycleWipers);
	Input->BindAction(InputConfig->CycleLens, ETriggerEvent::Started, this, &AOsdsPlayerController::OnCycleLens);
	Input->BindAction(InputConfig->ToggleStats, ETriggerEvent::Started, this, &AOsdsPlayerController::OnToggleStats);
	Input->BindAction(InputConfig->TogglePhysics, ETriggerEvent::Started, this, &AOsdsPlayerController::OnTogglePhysics);
}

void AOsdsPlayerController::OnPossess(APawn* InPawn)
{
	Super::OnPossess(InPawn);
	Shaper.Reset();
	Haptics.Quiet();
	if (InPawn)
	{
		// The command written this frame must reach the vehicle before it steps.
		InPawn->AddTickPrerequisiteActor(this);
	}
	// The driver's own setup for this car (checks and captures drive the real car).
	if (AOsdsVehicle* Tunable = Cast<AOsdsVehicle>(InPawn))
	{
		if (!FParse::Param(FCommandLine::Get(), TEXT("OsdsRealCar")) && !FParse::Param(FCommandLine::Get(), TEXT("OsdsDriveTest"))
			&& !FParse::Param(FCommandLine::Get(), TEXT("OsdsDriveCapture")) && !GIsAutomationTesting)
		{
			Tunable->LoadSavedTuning();
		}
	}
	// The first hints come before the first frame's reading: is there a wheel?
	FOsdsWheelReading FirstReading;
	bWheelNow = WheelDevice.Poll(FirstReading);
	LastWheelRim = FirstReading.Wheel;
	// Where the car's own menus are, once a session (the 2.0.0 playtest could not find them).
	if (!bAtStart && Cast<AOsdsVehicle>(InPawn)) ShowMenuHint();
	if (IOsdsVehicleControl* Vehicle = GetVehicle())
	{
		Setup = Vehicle->GetVehicleSetup();
		// The remembered gearbox (DrivingPreferences.gd "manual").
		if (OsdsPreferences::GetBool(TEXT("manual"), false))
		{
			Vehicle->SetManualTransmission(true);
		}
	}
	if (AOsdsPlayerCameraManager* Camera = GetSimCamera())
	{
		Camera->SnapNextFrame();
	}
}

void AOsdsPlayerController::ShowMenuHint()
{
	if (bMenuHintShown) return;
	bMenuHintShown = true;
	ShowMessage(OsdsDriveHintText::Menus(GetDriveDevice()), 9.f);
}

void AOsdsPlayerController::UpdateNightHint()
{
	// Once a session, in a quiet moment of a player's own drive: an evening player should learn that he can have daylight.
	if (bNightHintShown || bAtStart || IsOverlayOpen() || IsInRace() || !Cast<AOsdsVehicle>(GetPawn())) return;
	const AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	const AOsdsHUD* Hud = GetSimHUD();
	if (!Mode || !Mode->IsDriveReady() || !Hud || !Hud->GetMessage().IsEmpty()) return;
	const UOsdsEnvironmentSubsystem* Environments = UOsdsEnvironmentSubsystem::Get(GetWorld());
	const AOsdsEnvironment* Sky = Environments ? Environments->GetEnvironment() : nullptr;
	if (!Sky || !Sky->IsFromSettings()) return;
	const FString Hint = OsdsTimeOfDay::NightHint(Sky->GetTimeChoice(), Sky->GetSunPosition().ApparentElevationDeg);
	if (Hint.IsEmpty()) return;
	bNightHintShown = true;
	ShowMessage(Hint, 7.f);
}

EOsdsDriveDevice AOsdsPlayerController::GetDriveDevice() const
{
	return bUsingGamepad ? EOsdsDriveDevice::Pad : bWheelNow ? EOsdsDriveDevice::Wheel : EOsdsDriveDevice::Keyboard;
}

FString AOsdsPlayerController::GetDriveOffHint() const
{
	return OsdsDriveHintText::DriveOff(GetDriveDevice());
}

void AOsdsPlayerController::OnUnPossess()
{
	// The released pawn no longer waits for this controller's command.
	if (APawn* Previous = GetPawn())
	{
		Previous->RemoveTickPrerequisiteActor(this);
	}
	StopRumble();
	Super::OnUnPossess();
}

IOsdsVehicleControl* AOsdsPlayerController::GetVehicle() const
{
	return Cast<IOsdsVehicleControl>(GetPawn());
}

AOsdsHUD* AOsdsPlayerController::GetSimHUD() const
{
	return Cast<AOsdsHUD>(MyHUD);
}

AOsdsPlayerCameraManager* AOsdsPlayerController::GetSimCamera() const
{
	return Cast<AOsdsPlayerCameraManager>(PlayerCameraManager);
}

void AOsdsPlayerController::ShowMessage(const FString& Text, float Seconds)
{
	UE_LOG(LogOsdsShell, Display, TEXT("%s"), *Text);
	if (AOsdsHUD* Hud = GetSimHUD())
	{
		Hud->ShowMessage(Text, Seconds);
	}
	else
	{
		// The HUD arrives after BeginPlay; the start hint waits for it.
		PendingMessage = Text;
		PendingMessageSeconds = Seconds;
	}
}

void AOsdsPlayerController::ShowRaceMessage(EOsdsRaceMessage Kind, const FString& Text, float Seconds, float ExpireS)
{
	UE_LOG(LogOsdsShell, Display, TEXT("%s"), *Text);
	if (AOsdsHUD* Hud = GetSimHUD()) Hud->ShowRaceMessage(Kind, Text, Seconds, ExpireS);
}

void AOsdsPlayerController::ClearRaceMessages()
{
	if (AOsdsHUD* Hud = GetSimHUD()) Hud->ClearRaceMessages();
}

bool AOsdsPlayerController::IsBehindLoading() const
{
	const AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	return Mode && Mode->IsSettling();
}

FOsdsRawControls AOsdsPlayerController::ReadRawControls() const
{
	FOsdsRawControls Raw;
	const UEnhancedPlayerInput* Input = Cast<UEnhancedPlayerInput>(PlayerInput);
	if (!Input || !InputConfig)
	{
		return Raw;
	}
	auto Axis = [Input](const UInputAction* Action) { return static_cast<double>(Input->GetActionValue(Action).Get<float>()); };
	auto Held = [Input](const UInputAction* Action) { return Input->GetActionValue(Action).Get<bool>(); };
	Raw.PadSteer = Axis(InputConfig->SteerPad);
	Raw.KeySteer = FMath::Clamp(Axis(InputConfig->SteerKey), -1.0, 1.0);
	Raw.PadThrottle = FMath::Clamp(Axis(InputConfig->ThrottlePad), 0.0, 1.0);
	Raw.PadBrake = FMath::Clamp(Axis(InputConfig->BrakePad), 0.0, 1.0);
	Raw.bKeyThrottle = Held(InputConfig->ThrottleKey);
	Raw.bKeyBrake = Held(InputConfig->BrakeKey);
	Raw.bFullServiceBrake = Held(InputConfig->FullBrake);
	Raw.bParkingBrake = Held(InputConfig->ParkingBrake);
	// Parked with the seat menu open: held on the brakes (after the key read, which would undo it).
	// The same under the start screen and the road trip search, where the world runs on while it loads.
	// And under a race's results, which are only up unpaused when the car had stopped (OsdsRaceMenu::PausesAt).
	if (SeatPanel.IsValid() || bAtStart || bTripSearch || (IsResultsOpen() && !IsPaused()))
	{
		Raw.bFullServiceBrake = true;
		Raw.bParkingBrake = true;
	}
	Raw.bClutch = Held(InputConfig->Clutch);
	return Raw;
}

void AOsdsPlayerController::PlayerTick(float DeltaTime)
{
	OSDS_HITCH_SCOPE("tick: player and menus");
	Super::PlayerTick(DeltaTime);
	TellUpdateNews();
	if (RestartHold.IsHeld())
	{
		// A menu over the drive takes the button: the hold is dropped.
		if (IsOverlayOpen()) RestartHold.Cancel();
		else if (RestartHold.Tick(FPlatformTime::Seconds()) == FOsdsHoldRestart::EResult::Restart) AskRestart(false);
	}
	if (AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr)
	{
		const AOsdsVehicle* Car = Cast<AOsdsVehicle>(GetPawn());
		if (static bool bRead = false; !bRead) { bRead = true; FParse::Value(FCommandLine::Get(), TEXT("OsdsDunkAt="), DunkAtS); }
		if (DunkAtS >= 0.f && Car && Car->GetVelocity().Size() > 300.0 && (DunkAtS -= DeltaTime) < 0.f && !Mode->PlaceInWater(this)) Dunk.Sink();
		// A race's reset may leave the car in the water while it waits for a gap: it does not sink again meanwhile.
		const UOsdsRaceSubsystem* RaceNow = UOsdsRaceSubsystem::Get(GetWorld());
		const bool bResetWaits = RaceNow && RaceNow->IsResetWaiting();
		const FOsdsDunk::EEvent Event = Dunk.Step(Car && !IsOverlayOpen() && !bResetWaits ? Mode->WaterDepthAt(*Car) : 0.0, DeltaTime);
		if (Event == FOsdsDunk::EEvent::Sank) ShowMessage(TEXT("Silly, cars don't swim"), 6.f);
		else if (Event == FOsdsDunk::EEvent::PutBack)
		{
			UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(GetWorld());
			if (!Race || !Race->AskPlayerReset())
			{
				Mode->RecoverVehicle(this, true);
				OnCarPlaced();
			}
		}
		Dunk.Show(*this);
	}
	if (!bPreferencesApplied)
	{
		AOsdsHUD* Hud = GetSimHUD();
		AOsdsPlayerCameraManager* Camera = GetSimCamera();
		if (Hud && Camera)
		{
			// The remembered HUD level, lens and sound (DrivingPreferences.gd).
			bPreferencesApplied = true;
			bSoundOn = OsdsPreferences::GetBool(TEXT("sound"), bSoundOn);
			OsdsSpeedUnits::LoadPreference();
			Hud->SetLevel(static_cast<EOsdsHudLevel>(OsdsPreferences::GetInt(TEXT("hud_level"), static_cast<int32>(Hud->GetLevel()), 0, 2)));
			const int32 Lens = OsdsPreferences::GetInt(TEXT("lens_v3"), static_cast<int32>(Camera->GetLens()), 0, 2);
			using FPref = TPair<const TCHAR*, const TCHAR*>;
			for (const FPref& Pref : { FPref(TEXT("head_motion"), TEXT("osds.Camera.HeadMotion")), FPref(TEXT("rumble"), TEXT("osds.Rumble.Strength")),
				FPref(TEXT("pad_steer_speed"), TEXT("osds.Pad.SteerSpeed")), FPref(TEXT("pad_steer_linearity"), TEXT("osds.Pad.SteerLinearity")),
				FPref(TEXT("pad_steer_dead_zone"), TEXT("osds.Pad.SteerDeadZone")), FPref(TEXT("trigger_gamma"), TEXT("osds.TriggerGamma")),
				FPref(TEXT("auto_clutch"), TEXT("osds.Gearbox.AutoClutch")), FPref(TEXT("stability_control"), TEXT("osds.Assists.StabilityControl")),
				FPref(TEXT("master_volume"), TEXT("osds.Audio.MasterVolume")), FPref(TEXT("engine_volume"), TEXT("osds.Audio.EngineVolume")),
				FPref(TEXT("world_volume"), TEXT("osds.Audio.WorldVolume")), FPref(TEXT("wheel_direct_input"), TEXT("osds.Wheel.DirectInput")) })
			{
				// Stored as hundredths (the throttle curve's 1.8 as 180).
				const int32 Percent = OsdsPreferences::GetInt(Pref.Key, -1, -1, 300);
				IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Pref.Value);
				if (Percent >= 0 && Var) Var->Set(Percent / 100.f, ECVF_SetByCode);
			}
			for (int32 i = 0; i < 3 && static_cast<int32>(Camera->GetLens()) != Lens; ++i) Camera->CycleLens();
			// Other cars: Reduced (half) until the player picks another (the Owner, 2026-12-19: "so its not hard to drive").
			const int32 TrafficPercent = OsdsPreferences::GetInt(TEXT("traffic_percent"), 50, 0, 100);
			if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Traffic.Share"))) Var->Set(TrafficPercent / 100.f, ECVF_SetByCode);
			// The round map: with a route only (the default) or always.
			FOsdsDriveHud::SetMapAlways(OsdsPreferences::GetBool(TEXT("hud_map_always"), false), false);
			// The turn helpers at a track: none (the default), the corner card, or the card and the line.
			FOsdsDriveHud::SetTrackHelpers(OsdsPreferences::GetInt(TEXT("track_helpers"), 0, 0, 2), false);
			// The forces drawn over the car (off by default).
			FOsdsPhysicsView::SetOn(OsdsPreferences::GetInt(TEXT("physics_view"), 0, 0, 1) != 0, false);
			// The screen the true-FOV lens is computed for: diagonal in tenths of an inch, eye distance in cm.
			const int32 Tenths = OsdsPreferences::GetInt(TEXT("screen_tenths_inch"), -1, -1, 1000);
			const int32 Distance = OsdsPreferences::GetInt(TEXT("view_distance_cm"), -1, -1, 400);
			if (Tenths > 0) if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Lens.ScreenInches"))) Var->Set(Tenths / 10.f, ECVF_SetByCode);
			if (Distance > 0) if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Lens.ViewDistanceCm"))) Var->Set(static_cast<float>(Distance), ECVF_SetByCode);
		}
	}
	if (bAtStart != StartScene.IsValid()) ShowStartScene(bAtStart);
	if (!bStartScreenChecked)
	{
		bStartScreenChecked = true;
		const AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
		if (Mode && Mode->HasStartScreen()) OpenStartScreen();
	}
	else if (bAtStart && !IsOverlayOpen())
	{
		// The last of the start's screens closed: the drive begins.
		bAtStart = false;
		if (Cast<AOsdsVehicle>(GetPawn())) ShowMenuHint();
	}
	else if (bAtStart && bStartContinuing && StartPanel.IsValid() && StartPanel.Pin() == ListPanel)
	{
		// The last place did not load and another road is loading: the first row says so.
		const AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
		if (Mode && !Mode->IsContinuing()) OpenStartScreen();
	}
	UpdateFirstDriveCard();
	UpdateNightHint();
	UpdateTrip();
	UpdateRaceResults(DeltaTime);
	if (!PendingMessage.IsEmpty())
	{
		if (AOsdsHUD* Hud = GetSimHUD())
		{
			Hud->ShowMessage(PendingMessage, PendingMessageSeconds);
			PendingMessage.Reset();
		}
	}

	IOsdsVehicleControl* Vehicle = GetVehicle();
	if (!Vehicle)
	{
		StopRumble();
		TickSelfTest(DeltaTime);
		return;
	}
	Vehicle->GetVehicleTelemetry(Telemetry);
	UpdateLogbook();
	// A setup saved on the move went on at the stop: take its steering ratio and limits.
	if (bTuningWaits)
	{
		const AOsdsVehicle* Tuned = Cast<AOsdsVehicle>(GetPawn());
		if (!Tuned || !Tuned->HasPendingTuning())
		{
			bTuningWaits = false;
			Setup = Vehicle->GetVehicleSetup();
			if (Tuned)
			{
				ShowMessage(TEXT("New setup on"), 2.f);
			}
		}
	}
	// Free look on the stick that does not steer (the right one, unless the player swapped them): a small dead zone, then
	// the head turns toward it; nothing while a menu has the pad.
	if (AOsdsPlayerCameraManager* LookCamera = GetSimCamera())
	{
		const bool bLookLeft = OsdsControls::RowOfKey(EKeys::Gamepad_RightX) != INDEX_NONE;
		FVector2D Stick(GetInputAnalogKeyState(bLookLeft ? EKeys::Gamepad_LeftX : EKeys::Gamepad_RightX),
			GetInputAnalogKeyState(bLookLeft ? EKeys::Gamepad_LeftY : EKeys::Gamepad_RightY));
		if (IsOverlayOpen() || Stick.Size() < 0.18) Stick = FVector2D::ZeroVector;
		LookCamera->SetLookInput(Stick);
	}
	// This car's seat and view, as the driver left them.
	if (const AOsdsVehicle* Seated = Cast<AOsdsVehicle>(GetPawn()))
	{
		if (Seated->GetRealCar().Id != SeatCarId)
		{
			SeatCarId = Seated->GetRealCar().Id;
			if (AOsdsPlayerCameraManager* Camera = GetSimCamera())
			{
				Camera->Seat = FOsdsSeat::Load(SeatCarId);
			}
		}
	}
	FOsdsRawControls Raw = ReadRawControls();
	UpdateWheel(Raw, DeltaTime);
	if (InputTape)
	{
		// Records these controls, or replaces them with a recording's.
		InputTape->Process(*this, Raw, DeltaTime);
	}
	if (IsBehindLoading())
	{
		// Nobody sees the car yet: it stands on its brakes, whatever is held (W and the stick still play the loading screen's game).
		Raw = FOsdsRawControls();
		Raw.bFullServiceBrake = true;
		Raw.bParkingBrake = true;
	}
	if (FMath::Abs(Raw.PadSteer) > 0.0 || Raw.PadThrottle > 0.0 || Raw.PadBrake > 0.0)
	{
		bUsingGamepad = true;
	}
	else if (Raw.KeySteer != 0.0 || Raw.bKeyThrottle || Raw.bKeyBrake)
	{
		bUsingGamepad = false;
	}
	UpdateDriveHints(Raw, DeltaTime);
	LastCommand = Shaper.Update(Setup, Telemetry, Raw, DeltaTime);
	// In a race with the bot at the wheel (osds.Race.Bot, test drives), the race drives this car.
	const UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(GetWorld());
	if (!Race || !Race->IsDrivingPlayer()) Vehicle->ApplyDriverCommand(LastCommand);
	UpdateRumble(DeltaTime);
	TickSelfTest(DeltaTime);
	TickCapture(DeltaTime);
}

void AOsdsPlayerController::UpdateWheel(FOsdsRawControls& Raw, float DeltaTime)
{
	FOsdsWheelReading Wheel;
	const FString LastName = WheelDevice.GetName();
	bWheelNow = WheelDevice.Poll(Wheel);
	if (WheelSetup.IsRunning())
	{
		UpdateWheelSetup(Raw, DeltaTime);
		return;
	}
	if (!bWheelNow)
	{
		if (bWheelSeen)
		{
			// Say so, and greet it again when it is back.
			bWheelSeen = false;
			PatternShifter = FOsdsPatternShifter();
			ShowMessage(FString::Printf(TEXT("Steering wheel unplugged: %s"), *LastName), 5.f);
		}
		return;
	}
	if (!bWheelSeen)
	{
		bWheelSeen = true;
		ShowMessage(FString::Printf(TEXT("Steering wheel: %s"), *WheelDevice.GetName()), 5.f);
	}
	// The rim angle through the car's steering ratio (the cockpit wheel's, tuned or real), 1:1.
	double Ratio = 15.0;
	if (const APawn* Car = GetPawn())
	{
		if (const UOsdsCarPresentationComponent* Model = Car->FindComponentByClass<UOsdsCarPresentationComponent>())
		{
			Ratio = FMath::Max(Model->GetWheelSteeringRatio(), 1.0);
		}
	}
	const double RimRad = FMath::DegreesToRadians(Wheel.Wheel * Wheel.HalfRotationDeg);
	Raw.bWheel = true;
	// Through the column as the cockpit rim turns: the ratio on centre, quickening toward lock.
	const FOsdsVehicleSetup& CarSetup = GetCachedVehicleSetup();
	Raw.WheelRackRad = CarSetup.SteeringRatio > 0.0
		? OsdsSteering::RackRadForHandWheel(RimRad, CarSetup.SteeringRatio, CarSetup.ParkingRackAngleRad, CarSetup.SteeringLockTurns)
		: RimRad / Ratio;
	Raw.WheelThrottle = Wheel.Throttle;
	Raw.WheelBrake = Wheel.Brake;
	Raw.bWheelClutch = Wheel.bHasClutch;
	Raw.WheelClutch = Wheel.Clutch;
	Raw.bParkingBrake = Raw.bParkingBrake || Wheel.Handbrake > 0.5;
	if (Wheel.bNextGear) OnShiftUp();
	if (Wheel.bPreviousGear) OnShiftDown();
	UpdatePatternShifter(Wheel, DeltaTime);
	// In use (a wheel that only lies there leaves the pad its hints).
	if (FMath::Abs(Wheel.Wheel - LastWheelRim) > 0.005 || Wheel.Throttle > 0.1 || Wheel.Brake > 0.1 || Wheel.bNextGear || Wheel.bPreviousGear) bUsingGamepad = false;
	LastWheelRim = Wheel.Wheel;

	// Force feedback: what the column carries in the real car. The tyres' aligning torque about
	// the steering axes reaches the rim divided by the steering ratio (+ turns the wheels right),
	// so the rim goes light as the fronts pass their peak and slide. A light spring holds the rim
	// at rest and the column damps it; both stay small beside the tyre torque.
	const float Strength = FMath::Clamp(CVarWheelForce.GetValueOnGameThread(), 0.f, 1.f);
	if (IsPaused() || Strength <= 0.f)
	{
		WheelDevice.Stop();
		return;
	}
	const double RimTorqueNm = Telemetry.RackAligningTorqueNm / Ratio;
	const double MaxTorqueNm = FMath::Max(static_cast<double>(CVarWheelMaxTorque.GetValueOnGameThread()), 0.1);
	const double Sign = CVarWheelForceSign.GetValueOnGameThread() < 0 ? -1.0 : 1.0;
	const double Constant = Sign * OsdsWheelForce(RimTorqueNm, MaxTorqueNm) * Strength;
	const double Speed = FMath::Abs(Telemetry.BodyVelocityMps.X);
	const double Spring = 0.06 * Strength;
	const double Damper = (0.18 - 0.08 * FMath::Clamp(Speed / 25.0, 0.0, 1.0)) * Strength;
	WheelDevice.SetForces(Spring, Damper, Constant);
}

void AOsdsPlayerController::UpdatePatternShifter(const FOsdsWheelReading& Wheel, float DeltaTime)
{
	if (!Wheel.bHasPatternShifter || CVarWheelShifter.GetValueOnGameThread() == 0 || (InputTape && InputTape->IsReplaying())) return;
	if (Wheel.bNextGear || Wheel.bPreviousGear) PatternShifter.Yield();
	// The clutch as the gearbox asks for it (0.75, FOsdsVehicleSim::ChangeGear), or the automatic one.
	const bool bCanShift = Telemetry.bManualTransmission && (OsdsSettingValue(TEXT("osds.Gearbox.AutoClutch")) > 0.5f || Wheel.Clutch >= 0.75);
	if (!PatternShifter.Update(Wheel.PatternShifterGear, Telemetry.Gear, bCanShift, DeltaTime)) return;
	if (IOsdsVehicleControl* Vehicle = GetVehicle())
	{
		const FString Reply = Vehicle->RequestGear(Wheel.PatternShifterGear);
		if (!Reply.IsEmpty()) ShowMessage(Reply, 2.f);
	}
}

void AOsdsPlayerController::StartWheelSetup()
{
	// Asked for again (the console): the one that runs goes on.
	if (WheelSetup.IsRunning()) return;
	if (FMath::Abs(Telemetry.BodyVelocityMps.X) > 1.0)
	{
		ShowMessage(TEXT("Stop the car to set up the wheel"), 2.f);
		return;
	}
	if (IConsoleVariable* Direct = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Wheel.DirectInput")))
	{
		WheelDirectBefore = Direct->GetInt();
		// As the console, so that a 0 typed there does not keep it off.
		if (WheelDirectBefore == 0) Direct->Set(1, ECVF_SetByConsole);
	}
	WheelDevice.Stop();
	WheelSetup.Start(WheelDevice.GetProfile(), WheelDevice.HasGameInputWheel());
	WheelPromptS = 0.f;
}

void AOsdsPlayerController::EndWheelSetup()
{
	IConsoleVariable* Direct = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Wheel.DirectInput"));
	if (Direct && WheelDirectBefore == 0) Direct->Set(0, ECVF_SetByConsole);
	ShowMessage(WheelSetup.GetPrompt(), 5.f);
}

void AOsdsPlayerController::UpdateWheelSetup(FOsdsRawControls& Raw, float DeltaTime)
{
	// The car stays where it is while the pedals are tried.
	Raw.bWheel = false;
	Raw.bParkingBrake = true;
	const bool bStepped = WheelSetup.Update(WheelDevice.GetUsbDevices(), DeltaTime);
	WheelPromptS -= DeltaTime;
	if (!WheelSetup.IsRunning() && WheelSetup.GetStep() != EOsdsWheelStep::Done)
	{
		EndWheelSetup();
		return;
	}
	if (bStepped || WheelPromptS <= 0.f)
	{
		// The words stay up: said again before they fade.
		WheelPromptS = 4.f;
		ShowMessage(WheelSetup.IsRunning() ? WheelSetup.GetPrompt() + TEXT(" (Esc stops)") : WheelSetup.GetPrompt(), 5.f);
	}
	if (WheelSetup.GetStep() == EOsdsWheelStep::Done)
	{
		WheelDevice.SetProfile(WheelSetup.GetProfile());
		OsdsPreferences::SetInt(TEXT("wheel_direct_input"), 100);
	}
}

void AOsdsPlayerController::UpdateRumble(float DeltaTime)
{
	const float Strength = FMath::Clamp(CVarRumbleStrength.GetValueOnGameThread(), 0.f, 1.f);
	if (IsPaused() || Strength <= 0.f)
	{
		Haptics.Quiet();
		StopRumble();
		return;
	}
	LastRumble = Haptics.Sample(Telemetry, LastCommand.Throttle, LastCommand.Brake, DeltaTime);
	const FForceFeedbackValues Values = OsdsHaptics::ToChannels(LastRumble, RumbleBackend);
	const float Channel[4] = {Values.LeftLarge, Values.LeftSmall, Values.RightLarge, Values.RightSmall};
	for (int32 I = 0; I < 4; ++I)
	{
		const float Intensity = Channel[I] * Strength;
		const bool LL = I == 0, LS = I == 1, RL = I == 2, RS = I == 3;
		if (Intensity > 0.001f)
		{
			RumbleHandles[I] = RumbleHandles[I] == 0
				? PlayDynamicForceFeedback(Intensity, -1.f, LL, LS, RL, RS, EDynamicForceFeedbackAction::Start)
				: PlayDynamicForceFeedback(Intensity, -1.f, LL, LS, RL, RS, EDynamicForceFeedbackAction::Update, RumbleHandles[I]);
		}
		else if (RumbleHandles[I] != 0)
		{
			PlayDynamicForceFeedback(0.f, 0.f, LL, LS, RL, RS, EDynamicForceFeedbackAction::Stop, RumbleHandles[I]);
			RumbleHandles[I] = 0;
		}
	}
}

void AOsdsPlayerController::StopRumble()
{
	for (int32 I = 0; I < 4; ++I)
	{
		if (RumbleHandles[I] != 0)
		{
			PlayDynamicForceFeedback(0.f, 0.f, I == 0, I == 1, I == 2, I == 3, EDynamicForceFeedbackAction::Stop, RumbleHandles[I]);
			RumbleHandles[I] = 0;
		}
	}
	LastRumble = FOsdsRumble();
}

void AOsdsPlayerController::OnToggleTransmission()
{
	// The button turns between automatic and the manual the driver uses; the clutch stays as it is set.
	const bool bAutoClutch = OsdsSettingValue(TEXT("osds.Gearbox.AutoClutch")) > 0.5f;
	SetGearbox(Telemetry.bManualTransmission ? int32(OsdsDriveHintText::Automatic) : OsdsDriveHintText::GearboxOf(true, bAutoClutch));
}

int32 AOsdsPlayerController::GetGearbox() const
{
	// No car yet (the start screen): what the next one gets.
	const bool bManual = GetVehicle() ? Telemetry.bManualTransmission : OsdsPreferences::GetBool(TEXT("manual"), false);
	return OsdsDriveHintText::GearboxOf(bManual, OsdsSettingValue(TEXT("osds.Gearbox.AutoClutch")) > 0.5f);
}

void AOsdsPlayerController::SetGearbox(int32 Gearbox)
{
	const bool bManual = Gearbox != OsdsDriveHintText::Automatic;
	if (bManual)
	{
		// Automatic leaves the clutch as it was: the gearbox button brings the same manual back.
		const bool bAutoClutch = Gearbox == OsdsDriveHintText::ManualAutoClutch;
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Gearbox.AutoClutch"))) Var->Set(bAutoClutch ? 1.f : 0.f, ECVF_SetByCode);
		OsdsPreferences::SetInt(TEXT("auto_clutch"), bAutoClutch ? 100 : 0);
	}
	if (IOsdsVehicleControl* Vehicle = GetVehicle()) Vehicle->SetManualTransmission(bManual);
	// The car takes it at its next physics step, and there is none while a menu pauses the game: reading it back here gave
	// the old gearbox, so a second press chose the same one again and "with your clutch" was out of reach (4.5).
	Telemetry.bManualTransmission = bManual;
	OsdsPreferences::SetBool(TEXT("manual"), bManual);
	ShowMessage(!bManual ? FString(TEXT("Automatic shifting")) : OsdsDriveHintText::Manual(GetDriveDevice(), Gearbox == OsdsDriveHintText::ManualAutoClutch), 4.f);
}

void AOsdsPlayerController::OnShiftUp()
{
	if (IOsdsVehicleControl* Vehicle = GetVehicle())
	{
		if (InputTape && InputTape->IsReplaying()) { return; }
		if (InputTape) { InputTape->NoteShift(1); }
		const FString Reply = Vehicle->RequestGearChange(1);
		if (!Reply.IsEmpty()) { ShowMessage(Reply, 2.f); }
	}
}

void AOsdsPlayerController::OnShiftDown()
{
	if (IOsdsVehicleControl* Vehicle = GetVehicle())
	{
		if (InputTape && InputTape->IsReplaying()) { return; }
		if (InputTape) { InputTape->NoteShift(-1); }
		const FString Reply = Vehicle->RequestGearChange(-1);
		if (!Reply.IsEmpty()) { ShowMessage(Reply, 2.f); }
	}
}

void AOsdsPlayerController::UpdateDriveHints(const FOsdsRawControls& Raw, float DeltaTime)
{
	const APawn* Car = GetPawn();
	const UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(GetWorld());
	// Nothing counts under a menu, while a recording drives, or while a reset asked for waits for its gap (R again would
	// cancel it). On the grid before the lights go out only a stall does.
	const bool bQuiet = !Car || IsOverlayOpen() || bAtStart || IsBehindLoading() || (InputTape && InputTape->IsReplaying())
		|| (Race && (Race->IsDrivingPlayer() || Race->IsResetWaiting()));
	const bool bOnGrid = Race && (Race->GetPhase() == EOsdsRacePhase::Waiting || Race->GetPhase() == EOsdsRacePhase::Countdown);
	const double Throttle = FMath::Max3(Raw.PadThrottle, Raw.bKeyThrottle ? 1.0 : 0.0, Raw.bWheel ? Raw.WheelThrottle : 0.0);
	const FOsdsDriveHints::EHint Hint = DriveHints.Step(DeltaTime, bQuiet, Telemetry.bEngineStalled,
		Car ? Car->GetVelocity().Size() / 100.0 : 0.0, Throttle, Car ? Car->GetActorUpVector().Z : 1.0, bOnGrid);
	if (Hint == FOsdsDriveHints::EHint::Stalled)
	{
		// With the driver's own clutch in gear the start needs the clutch down too.
		const IConsoleVariable* AutoClutch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Gearbox.AutoClutch"));
		const bool bHoldClutch = Telemetry.Gear != 0 && AutoClutch && AutoClutch->GetInt() == 0;
		ShowMessage(OsdsDriveHintText::Stalled(GetDriveDevice(), bHoldClutch), 3.5f);
	}
	else if (Hint == FOsdsDriveHints::EHint::Stuck)
	{
		ShowMessage(OsdsDriveHintText::Stuck(GetDriveDevice(), Race && Race->IsOn()), 3.5f);
	}
}

void AOsdsPlayerController::OnStartEngine()
{
	if (IOsdsVehicleControl* Vehicle = GetVehicle())
	{
		Vehicle->RequestEngineStart();
	}
}

void AOsdsPlayerController::OnCycleCamera()
{
	if (AOsdsPlayerCameraManager* Camera = GetSimCamera())
	{
		Camera->CycleView();
		ShowMessage(AOsdsPlayerCameraManager::ViewName(Camera->GetView()), 1.5f);
	}
}

void AOsdsPlayerController::OnCycleHud()
{
	if (AOsdsHUD* Hud = GetSimHUD())
	{
		Hud->CycleLevel();
		OsdsPreferences::SetInt(TEXT("hud_level"), static_cast<int32>(Hud->GetLevel()));
	}
}

void AOsdsPlayerController::OnToggleAtlas()
{
	if (IsOverlayOpen())
	{
		CloseOverlays();
		return;
	}
	// The menu key gets the driver out of the wheel's setup, which holds the car.
	if (WheelSetup.IsRunning())
	{
		WheelSetup.Stop();
		EndWheelSetup();
		return;
	}
	// Esc held on after it closed a screen: the engine makes a new press of its first repeat.
	if (IsMenuKeyStillHeld()) return;
	ReturnPage = -1;
	// After the flag: the race's results and what next, once; then the menu as always.
	const UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(GetWorld());
	if (Race && Race->GetPhase() == EOsdsRacePhase::Finished && Race->DoResultsStay() && !bResultsOpened)
	{
		OpenRaceResults();
		return;
	}
	// Always the Drive page, first row: Menu, Down, A is Restart every time (the page used last is not kept).
	OpenPauseMenu(PauseMenuOpenPage);
}

void AOsdsPlayerController::OnTuning()
{
	if (IsOverlayOpen())
	{
		// The menu itself handles its keys; from another screen the key just closes it.
		CloseOverlays();
		return;
	}
	// Open anywhere (the car waits while you choose); a setup saved on the move goes on at the next stop.
	ReturnPage = -1;
	OpenTuning();
}

void AOsdsPlayerController::OpenTuning()
{
	AOsdsVehicle* Car = Cast<AOsdsVehicle>(GetPawn());
	if (!Car)
	{
		return;
	}
	CloseOverlays();
	TuningPanel = SNew(SOsdsTuningMenu)
		.Vehicle(Car)
		.OnClose_Lambda([this]()
		{
			const SOsdsTuningMenu::ETuningResult Result = TuningPanel.IsValid() ? TuningPanel->GetResult() : SOsdsTuningMenu::ETuningResult::Cancelled;
			// Back to the pause menu when it opened the tuning, else to the drive.
			LeaveSubScreen();
			// The rebuilt car reports its new ratio and limits.
			if (IOsdsVehicleControl* Vehicle = GetVehicle())
			{
				Setup = Vehicle->GetVehicleSetup();
			}
			const AOsdsVehicle* Tuned = Cast<AOsdsVehicle>(GetPawn());
			if (Result == SOsdsTuningMenu::ETuningResult::Saved && Tuned && Tuned->HasPendingTuning())
			{
				bTuningWaits = true;
				ShowMessage(TEXT("Setup saved: it goes on when you stop"), 3.f);
			}
			else if (Result == SOsdsTuningMenu::ETuningResult::Saved)
			{
				ShowMessage(TEXT("Setup saved for this car"), 2.f);
			}
			else if (Result == SOsdsTuningMenu::ETuningResult::SaveFailed)
			{
				ShowMessage(TEXT("Setup applied, but it could not be saved"), 3.f);
			}
			else
			{
				ShowMessage(TEXT("Setup unchanged"), 1.5f);
			}
		});
	ShowOverlay(TuningPanel.ToSharedRef(), TuningPanel);
}

void AOsdsPlayerController::OpenSeatMenu()
{
	AOsdsVehicle* Car = Cast<AOsdsVehicle>(GetPawn());
	AOsdsPlayerCameraManager* Camera = GetSimCamera();
	if (!Car || !Camera)
	{
		return;
	}
	// A seat is set parked: the menu keeps the world running and the car on its brakes.
	if (FMath::Abs(Telemetry.BodyVelocityMps.X) > 1.0)
	{
		CloseOverlays();
		ShowMessage(TEXT("Stop the car to set your seat"), 2.f);
		return;
	}
	CloseOverlays();
	// The seat is set from the seat: the driver's view while the menu is open.
	const EOsdsView Before = Camera->GetView();
	Camera->SetView(EOsdsView::Driver);
	SeatPanel = SNew(SOsdsSeatMenu)
		.Camera(Camera)
		.CarId(Car->GetRealCar().Id)
		.CarName(Car->GetRealCar().Name)
		.OnClose_Lambda([this, Before]()
		{
			const bool bSaved = SeatPanel.IsValid() && SeatPanel->WasSaved();
			LeaveSubScreen();
			if (AOsdsPlayerCameraManager* Cam = GetSimCamera())
			{
				Cam->SetView(Before);
			}
			ShowMessage(bSaved ? TEXT("Seat and view saved for this car") : TEXT("Seat and view unchanged"), 2.f);
		});
	ShowOverlay(SeatPanel.ToSharedRef(), SeatPanel, false);
}

void AOsdsPlayerController::OnFindPlace()
{
	if (IsOverlayOpen())
	{
		CloseOverlays();
		return;
	}
	ReturnPage = -1;
	OpenPlaceSearch(false);
}

FOsdsAtlasView AOsdsPlayerController::AtlasView() const
{
	FOsdsAtlasView View;
	const AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	if (!Mode)
	{
		return View;
	}
	if (AOsdsWorldStreamer* Stream = Mode->GetStreamer())
	{
		View.Frame = Stream->GetFrame();
		View.Streamer = Stream;
	}
	View.Title = Mode->GetPlace().Title;
	if (const APawn* Car = GetPawn())
	{
		View.CarCm = Car->GetActorLocation();
		View.CarYawDeg = Car->GetActorRotation().Yaw;
		View.bHasCar = true;
	}
	else
	{
		View.CarCm = View.Frame.IsValid() ? View.Frame.LonLatToWorldCm(Mode->GetPlace().Lon, Mode->GetPlace().Lat) : FVector::ZeroVector;
	}
	const UOsdsGameInstance* GameInstance = GetGameInstance<UOsdsGameInstance>();
	const FOsdsCarDefinition* CarDef = GameInstance ? GameInstance->FindCarDefinition(Mode->GetCarId()) : nullptr;
	View.CarName = CarDef ? CarDef->Name : Mode->GetCarId();
	View.Transmission = OsdsDriveHintText::GearboxName(GetGearbox());
	const AOsdsHUD* Hud = GetSimHUD();
	static const TCHAR* HudNames[] = { TEXT("Off"), TEXT("Glance"), TEXT("Full") };
	View.Settings = {
		FString::Printf(TEXT("Sound · %s"), bSoundOn ? TEXT("On") : TEXT("Off")),
		FString::Printf(TEXT("HUD · %s"), Hud ? HudNames[FMath::Clamp(static_cast<int32>(Hud->GetLevel()), 0, 2)] : TEXT("Glance")),
		FString::Printf(TEXT("Head motion · %d%%"), FMath::RoundToInt(100.f * OsdsSettingValue(TEXT("osds.Camera.HeadMotion")))),
		FString::Printf(TEXT("Rumble · %d%%"), FMath::RoundToInt(100.f * OsdsSettingValue(TEXT("osds.Rumble.Strength")))),
		FString::Printf(TEXT("View · %s"), GetSimCamera() && GetSimCamera()->GetLens() == EOsdsLens::Screen ? TEXT("True FOV")
			: GetSimCamera() && GetSimCamera()->GetLens() == EOsdsLens::Wide ? TEXT("Wide") : TEXT("Natural")),
		FString::Printf(TEXT("Screen · %.1f in"), OsdsSettingValue(TEXT("osds.Lens.ScreenInches"))),
		FString::Printf(TEXT("Eye to screen · %.0f cm"), OsdsSettingValue(TEXT("osds.Lens.ViewDistanceCm"))),
		FString::Printf(TEXT("Stick steering speed · %d%%"), FMath::RoundToInt(100.f * OsdsSettingValue(TEXT("osds.Pad.SteerSpeed")))),
		FString::Printf(TEXT("Stick response · %s"), OsdsSettingValue(TEXT("osds.Pad.SteerLinearity")) > 0.75f ? TEXT("Linear")
			: OsdsSettingValue(TEXT("osds.Pad.SteerLinearity")) > 0.25f ? TEXT("Between") : TEXT("Fine centre")),
		// The total: the input's fixed 12 % plus the player's extra over the rest of the travel.
		FString::Printf(TEXT("Stick dead zone · %d%%"), FMath::RoundToInt(100.f * (0.12f + 0.88f * OsdsSettingValue(TEXT("osds.Pad.SteerDeadZone"))))),
		FString::Printf(TEXT("Throttle trigger · %s"), OsdsSettingValue(TEXT("osds.TriggerGamma")) < 1.2f ? TEXT("Linear")
			: OsdsSettingValue(TEXT("osds.TriggerGamma")) < 1.6f ? TEXT("Gentle") : OsdsSettingValue(TEXT("osds.TriggerGamma")) < 2.1f ? TEXT("Progressive")
			: TEXT("Very progressive")),
		TEXT("Tune car..."),
		TEXT("Seat & view..."),
		FString::Printf(TEXT("Traffic · %s"), OsdsSettingValue(TEXT("osds.Traffic.Share")) < 0.01f ? TEXT("Off")
			: OsdsSettingValue(TEXT("osds.Traffic.Share")) < 0.75f ? TEXT("Reduced") : TEXT("Full")),
		FString::Printf(TEXT("Clutch · %s"), OsdsSettingValue(TEXT("osds.Gearbox.AutoClutch")) > 0.5f ? TEXT("Automatic") : *FString::Printf(TEXT("Yours (hold %s)"),
			*OsdsControls::Name(TEXT("Clutch"), bUsingGamepad ? OsdsControls::EDevice::Pad : OsdsControls::EDevice::Keyboard))),
		FString::Printf(TEXT("Stability control · %s"), CarDef && !CarDef->bStabilityControlEnabled ? TEXT("Not on this car")
			: OsdsSettingValue(TEXT("osds.Assists.StabilityControl")) > 0.5f ? TEXT("On") : TEXT("Off")),
	};
	return View;
}

void AOsdsPlayerController::ShowOverlay(const TSharedRef<SWidget>& Widget, const TSharedPtr<SWidget>& Focus, bool bPause)
{
	if (!GEngine || !GEngine->GameViewport)
	{
		return;
	}
	if (OverlayWidget.IsValid())
	{
		GEngine->GameViewport->RemoveViewportWidgetContent(OverlayWidget.ToSharedRef());
	}
	OverlayWidget = Widget;
	GEngine->GameViewport->AddViewportWidgetContent(Widget, 50);
	// The car waits while you choose (Drive.gd froze it with a menu open); pad and keys go to the screen.
	// The seat menu keeps the world running (a paused frame smears in the temporal filters) and holds
	// the parked car on its brakes instead.
	// At the start screen nothing is driven yet and the place must go on loading: never paused.
	SetPause(bPause && !bAtStart);
	const TSharedPtr<SWidget> Target = Focus.IsValid() ? Focus : TSharedPtr<SWidget>(Widget);
	OverlayFocus = Target;
	FInputModeUIOnly Mode;
	Mode.SetWidgetToFocus(Target);
	Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
	SetInputMode(Mode);
	// Every Slate user, not only this player's: a pad in any slot reaches the screen.
	FSlateApplication::Get().SetAllUserFocus(Target, EFocusCause::SetDirectly);
	// The cursor shows for the mouse and hides while the pad drives the menus.
	bShowMouseCursor = !bUsingGamepad;
	StopRumble();
	Haptics.Quiet();
}

void AOsdsPlayerController::OpenPlaceSearch(bool bGamepad, bool bFromAtlas)
{
	CloseOverlays();
	SearchPanel = SNew(SOsdsPlaceSearch)
		.OnChoose_Lambda([this](const FOsdsPlace& Place) { ChoosePlace(Place); })
		.OnSurprise_Lambda([this]() { return SurpriseMe(); })
		// B goes back one screen: to the atlas that opened it, else as any screen the menu opened.
		.OnClose_Lambda([this, bFromAtlas]() { if (bFromAtlas && !IsMenuButtonDown()) OpenRoadAtlas(); else LeaveSubScreen(); });
	ShowOverlay(SearchPanel.ToSharedRef(), SearchPanel->FocusTarget(bGamepad));
}

void AOsdsPlayerController::OpenRoadAtlas()
{
	CloseOverlays();
	AtlasPanel = SNew(SOsdsRoadAtlas)
		.GetView_Lambda([this]() { return AtlasView(); })
		.OnChoose_Lambda([this](const FOsdsPlace& Place) { ChoosePlace(Place); })
		.OnSurprise_Lambda([this]() { return SurpriseMe(); })
		.OnFindPlace_Lambda([this]() { OpenPlaceSearch(bUsingGamepad, true); })
		.OnCycleCar_Lambda([this]() { OpenCarList(); })
		.OnToggleTransmission_Lambda([this]() { OnToggleTransmission(); })
		.OnSetting_Lambda([this](int32 Index) { ChangeSetting(Index); })
		.OnClose_Lambda([this]() { LeaveSubScreen(); });
	ShowOverlay(AtlasPanel.ToSharedRef(), AtlasPanel);
}

void AOsdsPlayerController::ChangeSetting(int32 Index)
{
	// The atlas's cockpit settings, remembered (Hud.gd, DrivingPreferences.gd).
	auto Step = [](const TCHAR* Name, std::initializer_list<float> Ladder, const TCHAR* Key)
	{
		const float Now = OsdsSettingValue(Name);
		float Next = *Ladder.begin();
		for (auto It = Ladder.begin(); It != Ladder.end(); ++It)
		{
			if (FMath::IsNearlyEqual(*It, Now, 0.01f)) { Next = (It + 1 != Ladder.end()) ? *(It + 1) : *Ladder.begin(); break; }
		}
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name)) Var->Set(Next, ECVF_SetByCode);
		OsdsPreferences::SetInt(Key, FMath::RoundToInt(Next * 100.f));
	};
	switch (Index)
	{
	case 0: OnToggleSound(); break;
	case 1: OnCycleHud(); break;
	case 2: Step(TEXT("osds.Camera.HeadMotion"), { 1.f, 0.5f, 0.f }, TEXT("head_motion")); break;
	case 3: Step(TEXT("osds.Rumble.Strength"), { 1.f, 0.6f, 0.3f, 0.f }, TEXT("rumble")); break;
	case 4: OnCycleLens(); break;
	case 5:
	{
		// Common laptop and monitor diagonals.
		static const float Sizes[] = { 13.3f, 14.f, 15.6f, 17.3f, 24.f, 27.f, 32.f, 43.f, 55.f, 65.f };
		const float Now = OsdsSettingValue(TEXT("osds.Lens.ScreenInches"));
		float Next = Sizes[0];
		for (int32 i = 0; i < UE_ARRAY_COUNT(Sizes); ++i) if (Sizes[i] > Now + 0.05f) { Next = Sizes[i]; break; }
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Lens.ScreenInches"))) Var->Set(Next, ECVF_SetByCode);
		OsdsPreferences::SetInt(TEXT("screen_tenths_inch"), FMath::RoundToInt(Next * 10.f));
		break;
	}
	case 6:
	{
		static const float Distances[] = { 40.f, 50.f, 60.f, 70.f, 80.f, 100.f, 150.f, 200.f, 250.f };
		const float Now = OsdsSettingValue(TEXT("osds.Lens.ViewDistanceCm"));
		float Next = Distances[0];
		for (int32 i = 0; i < UE_ARRAY_COUNT(Distances); ++i) if (Distances[i] > Now + 0.5f) { Next = Distances[i]; break; }
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Lens.ViewDistanceCm"))) Var->Set(Next, ECVF_SetByCode);
		OsdsPreferences::SetInt(TEXT("view_distance_cm"), FMath::RoundToInt(Next));
		break;
	}
	case 7: Step(TEXT("osds.Pad.SteerSpeed"), { 1.f, 1.25f, 1.5f, 0.6f, 0.8f }, TEXT("pad_steer_speed")); break;
	case 8: Step(TEXT("osds.Pad.SteerLinearity"), { 0.f, 0.5f, 1.f }, TEXT("pad_steer_linearity")); break;
	case 9: Step(TEXT("osds.Pad.SteerDeadZone"), { 0.f, 0.05f, 0.1f, 0.15f }, TEXT("pad_steer_dead_zone")); break;
	case 10: Step(TEXT("osds.TriggerGamma"), { 1.8f, 2.4f, 1.f, 1.4f }, TEXT("trigger_gamma")); break;
	// The atlas closes and the menu opens in its place.
	case 11: OpenTuning(); break;
	case 12: OpenSeatMenu(); break;
	case 14: Step(TEXT("osds.Gearbox.AutoClutch"), { 1.f, 0.f }, TEXT("auto_clutch")); break;
	case 15: Step(TEXT("osds.Assists.StabilityControl"), { 1.f, 0.f }, TEXT("stability_control")); break;
	case 13:
	{
		// Traffic off for the release (OsdsFeatures): the atlas hides the button; nothing changes.
		if (!OsdsFeatures::IsTrafficEnabled()) break;
		// Off, Reduced (half) or Full, in that order; remembered as a percentage.
		const float Now = OsdsSettingValue(TEXT("osds.Traffic.Share"));
		const int32 Next = Now < 0.01f ? 50 : Now < 0.75f ? 100 : 0;
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Traffic.Share"))) Var->Set(Next / 100.f, ECVF_SetByCode);
		OsdsPreferences::SetInt(TEXT("traffic_percent"), Next);
		break;
	}
	default: break;
	}
}

void AOsdsPlayerController::ShowStartScene(bool bShow)
{
	UGameViewportClient* Viewport = GEngine ? GEngine->GameViewport.Get() : nullptr;
	if (!Viewport || bShow == StartScene.IsValid()) return;
	if (bShow)
	{
		StartScene = OsdsMenuScene::Make();
		Viewport->AddViewportWidgetContent(StartScene.ToSharedRef(), 40);  // under the menus (50)
	}
	else
	{
		Viewport->RemoveViewportWidgetContent(StartScene.ToSharedRef());
		StartScene.Reset();
	}
	// The place goes on loading, but the graphics card draws only the menu and the parked car is silent.
	Viewport->bDisableWorldRendering = bShow;
	if (UWorld* World = GetWorld())
	{
		if (FAudioDeviceHandle Audio = World->GetAudioDevice()) Audio->SetTransientPrimaryVolume(bShow ? 0.f : 1.f);
		// Here and not in the game mode's tick: that may run before this one, and one bare frame would show.
		AOsdsGameMode* Mode = bShow ? nullptr : World->GetAuthGameMode<AOsdsGameMode>();
		if (Mode && !IsActorBeingDestroyed()) Mode->CoverFirstView();
	}
}

void AOsdsPlayerController::CloseOverlays()
{
	if (OverlayWidget.IsValid() && GEngine && GEngine->GameViewport)
	{
		GEngine->GameViewport->RemoveViewportWidgetContent(OverlayWidget.ToSharedRef());
	}
	const bool bWasOpen = OverlayWidget.IsValid();
	OverlayWidget.Reset();
	SearchPanel.Reset();
	AtlasPanel.Reset();
	TuningPanel.Reset();
	SeatPanel.Reset();
	PausePanel.Reset();
	PlannerPanel.Reset();
	ListPanel.Reset();
	if (bWasOpen)
	{
		SetPause(false);
		SetInputMode(FInputModeGameOnly());
		bShowMouseCursor = false;
		Shaper.Reset();
	}
}

void AOsdsPlayerController::ChoosePlace(const FOsdsPlace& Place)
{
	CloseOverlays();
	OsdsTracks::SetChosen(Place.TrackId);  // a race track, or none
	if (AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr)
	{
		Mode->TravelTo(Place);
	}
}

bool AOsdsPlayerController::SurpriseMe()
{
	AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	if (!Mode || !Mode->SurpriseMe())
	{
		return false;
	}
	OsdsTracks::SetChosen(FString());  // no longer at the track chosen before (a race asked for there is off)
	CloseOverlays();
	return true;
}

void AOsdsPlayerController::OnRecoverPressed()
{
	if (!IsOverlayOpen()) RestartHold.Press(FPlatformTime::Seconds(), IsInRace() ? FOsdsHoldRestart::RaceHoldSeconds : FOsdsHoldRestart::HoldSeconds);
}

void AOsdsPlayerController::OnRecoverReleased()
{
	switch (RestartHold.Release(FPlatformTime::Seconds()))
	{
	case FOsdsHoldRestart::EResult::Recover: OnRecover(); break;
	case FOsdsHoldRestart::EResult::Restart: AskRestart(false); break;
	default: break;
	}
}

float AOsdsPlayerController::GetRestartHoldFraction() const
{
	return RestartHold.Fraction(FPlatformTime::Seconds());
}

void AOsdsPlayerController::OnCarPlaced()
{
	Shaper.Reset();
	Haptics.Quiet();
	Dunk.CarPlaced();
	if (AOsdsPlayerCameraManager* Camera = GetSimCamera()) Camera->SnapNextFrame();
}

bool AOsdsPlayerController::IsInRace() const
{
	const UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(GetWorld());
	return Race && Race->IsOn() && Race->GetPhase() != EOsdsRacePhase::Finished;
}

void AOsdsPlayerController::OnRecover()
{
	// In a race: back at the track's inside edge once there is a gap (the race puts the car there and calls OnCarPlaced).
	// Pressed again while it waits: cancelled.
	if (UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(GetWorld()); Race && Race->AskPlayerReset(true)) return;
	if (AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr)
	{
		Mode->RecoverVehicle(this);
		OnCarPlaced();
	}
}

void AOsdsPlayerController::OnToggleSound()
{
	bSoundOn = !bSoundOn;
	OsdsPreferences::SetBool(TEXT("sound"), bSoundOn);
	ShowMessage(bSoundOn ? TEXT("Sound on") : TEXT("Sound off"), 2.f);
}

void AOsdsPlayerController::OnToggleLights()
{
	bLightsOn = !bLightsOn;
	if (AOsdsVehicle* Car = Cast<AOsdsVehicle>(GetPawn()))
	{
		// Off returns the lamps to following the sun.
		Car->bLampsOn = bLightsOn;
	}
	// At night they stay on: "Lights off" was wrong there.
	const AOsdsVehicle* Lit = Cast<AOsdsVehicle>(GetPawn());
	ShowMessage(bLightsOn ? TEXT("Lights on") : Lit && Lit->AreLampsLit() ? TEXT("Lights automatic: on, it is dark") : TEXT("Lights automatic: off by day"), 2.f);
}

void AOsdsPlayerController::OnCycleWipers()
{
	StepWipers(1);
}

void AOsdsPlayerController::StepWipers(int32 Dir)
{
	const int32 Count = static_cast<int32>(EOsdsWipers::Count);
	const EOsdsWipers Mode = static_cast<EOsdsWipers>((static_cast<int32>(OsdsGlassRain::Wipers()) + (Dir < 0 ? Count - 1 : 1)) % Count);
	OsdsGlassRain::SetWipers(Mode);
	ShowMessage(Mode == EOsdsWipers::Auto ? FString(TEXT("Wipers automatic: they follow the rain"))
		: FString::Printf(TEXT("Wipers %s"), *FString(OsdsGlassRain::WiperWords(Mode)).ToLower()), 2.f);
}

void AOsdsPlayerController::OnCycleLens()
{
	if (AOsdsPlayerCameraManager* Camera = GetSimCamera())
	{
		Camera->CycleLens();
		OsdsPreferences::SetInt(TEXT("lens_v3"), static_cast<int32>(Camera->GetLens()));
		ShowMessage(FString::Printf(TEXT("Lens · %s"), OsdsLens::Label(Camera->GetLens())), 2.f);
	}
}

void AOsdsPlayerController::OnTogglePhysics()
{
	FOsdsPhysicsView::SetOn(!FOsdsPhysicsView::IsOn());
	ShowMessage(FOsdsPhysicsView::IsOn() ? TEXT("Physics view: on") : TEXT("Physics view: off"), 2.f);
}

void AOsdsPlayerController::OnToggleStats()
{
	bStatsShown = !bStatsShown;
	ConsoleCommand(TEXT("stat fps"));
	ConsoleCommand(TEXT("stat unit"));
}

// --- Self-test -------------------------------------------------------------

void AOsdsPlayerController::OsdsShellSelfTest(int32 Quit)
{
	SelfTestStage = 0;
	SelfTestClock = 0.f;
	bSelfTestQuit = Quit != 0;
	SelfTestFailure.Reset();
	UE_LOG(LogOsdsShell, Display, TEXT("OSDS shell self-test started"));
}

void AOsdsPlayerController::InjectKey(const FKey& Key, bool bPressed)
{
	InputKey(FInputKeyEventArgs::CreateSimulated(Key, bPressed ? IE_Pressed : IE_Released, bPressed ? 1.f : 0.f));
}

void AOsdsPlayerController::InjectAxis(const FKey& Key, float Value)
{
	InputKey(FInputKeyEventArgs::CreateSimulated(Key, IE_Axis, Value));
}

void AOsdsPlayerController::TickSelfTest(float DeltaTime)
{
	if (SelfTestStage < 0)
	{
		return;
	}
	SelfTestClock += DeltaTime;
	const double Rack = Shaper.GetRackAngleRad();
	AOsdsPlayerCameraManager* Camera = GetSimCamera();
	AOsdsHUD* Hud = GetSimHUD();
	auto Fail = [this](const FString& Why) { SelfTestFailure = Why; SelfTestStage = 100; };
	auto Next = [this]() { ++SelfTestStage; SelfTestClock = 0.f; };

	switch (SelfTestStage)
	{
	case 0: // settle; the vehicle must exist (a drive on the real place places it once the road is built)
		if (SelfTestClock > 0.5f && HasVehicle() && !IsBehindLoading())
		{
			Next();
		}
		else if (SelfTestClock > 300.f)
		{
			Fail(TEXT("no IOsdsVehicleControl pawn possessed"));
		}
		break;
	case 1: // left stick, a third to the left
		InjectAxis(EKeys::Gamepad_LeftX, -0.30f);
		if (SelfTestClock > 0.5f)
		{
			if (!(Rack < 0.0) || !Shaper.IsUsingThumbstick()) { Fail(FString::Printf(TEXT("left stick routing: rack %.4f"), Rack)); break; }
			Next();
		}
		break;
	case 2:
		InjectAxis(EKeys::Gamepad_LeftX, 0.30f);
		if (SelfTestClock > 0.6f)
		{
			if (!(Rack > 0.0)) { Fail(FString::Printf(TEXT("right stick direction: rack %.4f"), Rack)); break; }
			Next();
		}
		break;
	case 3:
		InjectAxis(EKeys::Gamepad_LeftX, 0.f);
		if (SelfTestClock > 0.6f)
		{
			if (FMath::Abs(Rack) > 1e-4) { Fail(FString::Printf(TEXT("stick did not centre: rack %.5f"), Rack)); break; }
			InjectKey(EKeys::A, true);
			Next();
		}
		break;
	case 4: // A held: full left lock at standstill
		if (SelfTestClock > 1.6f)
		{
			const double Range = OsdsShaping::AvailableSteeringRad(Setup, Telemetry.BodyVelocityMps.X);
			if (Rack > -0.95 * Range) { Fail(FString::Printf(TEXT("keyboard full lock: rack %.4f of %.4f"), Rack, Range)); break; }
			InjectKey(EKeys::A, false);
			Next();
		}
		break;
	case 5:
		// The wheel unwinds at a hand's rate through the car's own steering ratio (a slow rack takes
		// over a second from full lock); it must be dead centre within 3 s.
		if (SelfTestClock > 1.0f && (FMath::Abs(Rack) <= 1e-4 || SelfTestClock > 3.0f))
		{
			if (FMath::Abs(Rack) > 1e-4) { Fail(FString::Printf(TEXT("key release did not centre in 3 s: rack %.5f"), Rack)); break; }
			SelfTestViewBefore = Camera ? static_cast<int32>(Camera->GetView()) : -1;
			SelfTestHudBefore = Hud ? static_cast<int32>(Hud->GetLevel()) : -1;
			InjectKey(EKeys::Gamepad_FaceButton_Top, true);
			InjectKey(EKeys::Gamepad_FaceButton_Left, true);
			Next();
		}
		break;
	case 6: // Y cycles the camera, X the HUD
		if (SelfTestClock > 0.05f && SelfTestClock - DeltaTime <= 0.05f)
		{
			InjectKey(EKeys::Gamepad_FaceButton_Top, false);
			InjectKey(EKeys::Gamepad_FaceButton_Left, false);
		}
		if (SelfTestClock > 0.2f)
		{
			const int32 ViewNow = Camera ? static_cast<int32>(Camera->GetView()) : -1;
			const int32 HudNow = Hud ? static_cast<int32>(Hud->GetLevel()) : -1;
			if (ViewNow != (SelfTestViewBefore + 1) % OsdsViewCount) { Fail(TEXT("Y did not cycle the camera")); break; }
			if (HudNow != (SelfTestHudBefore + 1) % 3) { Fail(TEXT("X did not cycle the HUD")); break; }
			InjectKey(EKeys::C, true);
			InjectKey(EKeys::F2, true);
			Next();
		}
		break;
	case 7: // C and F2 do the same from the keyboard
		if (SelfTestClock > 0.05f && SelfTestClock - DeltaTime <= 0.05f)
		{
			InjectKey(EKeys::C, false);
			InjectKey(EKeys::F2, false);
		}
		if (SelfTestClock > 0.2f)
		{
			const int32 ViewNow = Camera ? static_cast<int32>(Camera->GetView()) : -1;
			const int32 HudNow = Hud ? static_cast<int32>(Hud->GetLevel()) : -1;
			if (ViewNow != (SelfTestViewBefore + 2) % OsdsViewCount) { Fail(TEXT("C did not cycle the camera")); break; }
			if (HudNow != (SelfTestHudBefore + 2) % 3) { Fail(TEXT("F2 did not cycle the HUD")); break; }
			Next();
		}
		break;
	case 8: // right trigger: full throttle, linear (one axis sample per frame)
		if (SelfTestClock > 0.25f)
		{
			if (LastCommand.Throttle < 0.99f) { Fail(FString::Printf(TEXT("right trigger throttle %.3f"), LastCommand.Throttle)); break; }
			Next();
		}
		InjectAxis(EKeys::Gamepad_RightTriggerAxis, SelfTestStage == 8 ? 1.f : 0.f);
		break;
	case 9: // trigger released: the pedal returns at once
		InjectAxis(EKeys::Gamepad_RightTriggerAxis, 0.f);
		if (SelfTestClock > 0.2f)
		{
			if (LastCommand.Throttle > 0.f) { Fail(FString::Printf(TEXT("right trigger release %.3f"), LastCommand.Throttle)); break; }
			InjectKey(EKeys::W, true);
			Next();
		}
		break;
	case 10: // W: compare each sample with the pedal position at that tick's elapsed time.
	{
		const double Expected = FMath::Min(1.0, OsdsShaping::KeyThrottleRisePerS * SelfTestClock);
		if (FMath::Abs(LastCommand.Throttle - Expected) > 0.03)
		{
			InjectKey(EKeys::W, false);
			Fail(FString::Printf(TEXT("W ramp at %.3f s: %.3f, expected %.3f"), SelfTestClock, LastCommand.Throttle, Expected));
			break;
		}
		if (SelfTestClock >= 0.30f)
		{
			InjectKey(EKeys::W, false);
			Next();
		}
		break;
	}
	case 11: // left trigger half way: brake past the dead zone
		if (SelfTestClock > 0.25f)
		{
			// Past the dead zone, through the brake trigger's curve (osds.BrakeTriggerGamma).
			static IConsoleVariable* BrakeGamma = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.BrakeTriggerGamma"));
			const float Expected = FMath::Pow((0.5f - 0.04f) / 0.96f, BrakeGamma ? BrakeGamma->GetFloat() : 1.f);
			if (FMath::Abs(LastCommand.Brake - Expected) > 0.03f) { Fail(FString::Printf(TEXT("left trigger brake %.3f, expected %.3f"), LastCommand.Brake, Expected)); break; }
			Next();
		}
		InjectAxis(EKeys::Gamepad_LeftTriggerAxis, SelfTestStage == 11 ? 0.5f : 0.f);
		break;
	case 12:
		InjectAxis(EKeys::Gamepad_LeftTriggerAxis, 0.f);
		if (SelfTestClock > 0.2f)
		{
			if (Camera) { Camera->SetView(EOsdsView::Driver); }
			if (Hud) { Hud->SetLevel(EOsdsHudLevel::Glance); }
			SelfTestStage = 100;
		}
		break;
	default:
		break;
	}

	if (SelfTestStage == 100)
	{
		const bool bPassed = SelfTestFailure.IsEmpty();
		UE_LOG(LogOsdsShell, Display, TEXT("OSDS SHELL SELF-TEST %s %s"), bPassed ? TEXT("PASSED") : TEXT("FAILED"),
			bPassed ? TEXT("stick both ways, exact centre, key full lock, Y/X/C/F2, RT linear, W ramp, LT dead zone") : *SelfTestFailure);
		// Shipping writes no log: the result also goes to Saved/SelfTest.txt (release.ps1 prints it).
		FFileHelper::SaveStringToFile(FString::Printf(TEXT("OSDS SHELL SELF-TEST %s %s"), bPassed ? TEXT("PASSED") : TEXT("FAILED"), bPassed ? TEXT("") : *SelfTestFailure),
			*FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("SelfTest.txt")));
		SelfTestStage = -1;
		if (bSelfTestQuit)
		{
			// A graceful exit always returns 0 on Windows (the code given to
			// PostQuitMessage is dropped), so a failure exits forcibly with 1,
			// as the automation command line does, after flushing the log.
			if (bPassed)
			{
				FPlatformMisc::RequestExit(false, TEXT("OsdsShellSelfTest"));
			}
			else
			{
				FPlatformMisc::RequestExitWithStatus(true, 1, TEXT("OsdsShellSelfTest"));
			}
		}
	}
}

// --- Documentation capture ---------------------------------------------------

void AOsdsPlayerController::OsdsShellCapture(int32 Quit)
{
	CaptureClock = 0.f;
	CaptureShot = 0;
	CaptureTraceTick = -1;
	bCaptureQuit = Quit != 0;
	UE_LOG(LogOsdsShell, Display, TEXT("OSDS shell capture started"));
}

void AOsdsPlayerController::TickCapture(float DeltaTime)
{
	if (CaptureClock < 0.f || !HasVehicle())
	{
		// The timeline starts when the car is on the road.
		return;
	}
	CaptureClock += DeltaTime;
	const float T = CaptureClock;
	AOsdsPlayerCameraManager* Camera = GetSimCamera();
	AOsdsHUD* Hud = GetSimHUD();

	// Timeline (s after Settle): 0-6 full throttle; 6-11 three-quarter throttle
	// with the stick 60 % right; 11-11.3 lift, stick half right and a 0.3 s
	// pull of the parking brake (A) to step the rear out; 11.3-12.5 answer
	// the slide by aiming the front wheels along the front axle's travel
	// beta_f (stick = beta_f / (|beta_f| + surplus); the countersteer
	// allowance lets the rack follow past the speed cap); 12.5-16 hard
	// braking until stopped. The 10 Hz slide trace records what happened.
	const float Settle = 10.f;
	const float S = T - Settle;
	float Throttle = 0.f;
	float Steer = 0.f;
	float Brake = 0.f;
	const double BetaFront = OsdsShaping::FrontAxleSlipAngleRad(Setup, Telemetry.BodyVelocityMps.X, Telemetry.BodyVelocityMps.Y, Telemetry.BodyAngularVelocityRadPerS.Z);
	if (S > 0.f && S <= 6.f) { Throttle = 1.f; }
	if (S > 6.f && S <= 11.f) { Throttle = 0.75f; Steer = 0.6f; }
	if (S > 11.f && S <= 11.3f) { Steer = 0.5f; }
	if (S > 11.3f && S <= 12.5f) { Steer = static_cast<float>(BetaFront / (FMath::Abs(BetaFront) + Setup.SteeringSlipLimitSurplusRad)); }
	// A 10 Hz trace of the slide and its catch, for the record.
	const int32 TraceTick = FMath::FloorToInt(S * 10.f);
	if (S > 10.9f && S <= 13.5f && TraceTick != CaptureTraceTick)
	{
		CaptureTraceTick = TraceTick;
		UE_LOG(LogOsdsShell, Display, TEXT("Slide trace t %.1f s: %.1f mph, stick %.2f, rack %.2f deg (range L %.2f R %.2f), front-axle slip %.1f deg, yaw rate %.1f deg/s"),
			S, Telemetry.BodyVelocityMps.X * 2.236936, Steer, FMath::RadiansToDegrees(Shaper.GetRackAngleRad()),
			FMath::RadiansToDegrees(Shaper.GetRangeLeftRad()), FMath::RadiansToDegrees(Shaper.GetRangeRightRad()),
			FMath::RadiansToDegrees(BetaFront), FMath::RadiansToDegrees(Telemetry.BodyAngularVelocityRadPerS.Z));
	}
	// Stop whichever way the car is rolling: in automatic, LT brakes forward
	// motion and RT brakes backward motion (Powertrain.drive semantics).
	if (S > 12.5f && S <= 16.f && Telemetry.BodyVelocityMps.X > 0.5) { Brake = 1.f; }
	if (S > 12.5f && S <= 16.f && Telemetry.BodyVelocityMps.X < -0.5) { Throttle = 1.f; }
	InjectAxis(EKeys::Gamepad_RightTriggerAxis, Throttle);
	InjectAxis(EKeys::Gamepad_LeftTriggerAxis, Brake);
	InjectAxis(EKeys::Gamepad_LeftX, Steer);
	const bool bParkingBrake = S > 11.f && S <= 11.3f;
	if (bParkingBrake != bCaptureParkingBrake)
	{
		InjectKey(EKeys::Gamepad_FaceButton_Right, bParkingBrake);
		bCaptureParkingBrake = bParkingBrake;
	}

	struct FShot { float Time; EOsdsView View; EOsdsHudLevel Level; const TCHAR* Name; };
	static const FShot Shots[] = {
		{Settle - 1.0f, EOsdsView::Driver, EOsdsHudLevel::Glance, TEXT("shell-driver-parked")},
		{Settle + 5.5f, EOsdsView::Driver, EOsdsHudLevel::Glance, TEXT("shell-driver-accelerating")},
		{Settle + 9.5f, EOsdsView::Chase, EOsdsHudLevel::Glance, TEXT("shell-chase-cornering")},
		{Settle + 11.6f, EOsdsView::Chase, EOsdsHudLevel::Full, TEXT("shell-chase-sliding")},
		{Settle + 13.5f, EOsdsView::Driver, EOsdsHudLevel::Full, TEXT("shell-driver-braking")},
		{Settle + 17.5f, EOsdsView::Scenic, EOsdsHudLevel::Off, TEXT("shell-scenic-stopped")},
	};
	constexpr int32 ShotCount = UE_ARRAY_COUNT(Shots);
	if (CaptureShot < ShotCount)
	{
		const FShot& Shot = Shots[CaptureShot];
		// Switch the view a little early so the camera's lags settle.
		if (T > Shot.Time - 1.5f && Camera && Camera->GetView() != Shot.View) { Camera->SetView(Shot.View); }
		if (T > Shot.Time - 1.5f && Hud && Hud->GetLevel() != Shot.Level) { Hud->SetLevel(Shot.Level); }
		if (T >= Shot.Time)
		{
			FScreenshotRequest::RequestScreenshot(FString(Shot.Name), true, false);
			UE_LOG(LogOsdsShell, Display, TEXT("Capture %s at %.1f mph, rack %.2f deg (range L %.2f R %.2f), body slip %.1f deg, front-axle slip %.1f deg, chase swing %.1f deg, rumble low %.2f high %.2f LT %.2f RT %.2f"), Shot.Name,
				Telemetry.BodyVelocityMps.X * 2.236936, FMath::RadiansToDegrees(Shaper.GetRackAngleRad()),
				FMath::RadiansToDegrees(Shaper.GetRangeLeftRad()), FMath::RadiansToDegrees(Shaper.GetRangeRightRad()),
				FMath::RadiansToDegrees(FMath::Atan2(Telemetry.BodyVelocityMps.Y, FMath::Abs(Telemetry.BodyVelocityMps.X) + 0.01)),
				FMath::RadiansToDegrees(BetaFront),
				Camera ? FMath::RadiansToDegrees(Camera->GetChaseFrame().GetSwingRad()) : 0.0,
				LastRumble.LowFrequency, LastRumble.HighFrequency, LastRumble.LeftTrigger, LastRumble.RightTrigger);
			++CaptureShot;
		}
	}
	else if (T > Settle + 19.f)
	{
		CaptureClock = -1.f;
		UE_LOG(LogOsdsShell, Display, TEXT("OSDS shell capture finished"));
		if (bCaptureQuit)
		{
			FPlatformMisc::RequestExit(false);
		}
	}
}
