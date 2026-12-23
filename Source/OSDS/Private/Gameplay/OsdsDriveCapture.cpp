// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsDriveCapture.h"
#include "World/OsdsHitch.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsEnvironmentSubsystem.h"
#include "Environment/OsdsGraphics.h"
#include "Environment/OsdsPerfSampler.h"
#include "Environment/OsdsSeatExposure.h"
#include "GameFramework/Pawn.h"
#include "Gameplay/OsdsGameMode.h"
#include "Gameplay/OsdsHUD.h"
#include "Gameplay/OsdsPlayerCameraManager.h"
#include "Gameplay/OsdsPlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "InputCoreTypes.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "ShaderCompiler.h"
#include "UnrealClient.h"
#include "World/OsdsWorldStreamer.h"
#include "Presentation/OsdsCarPresentationComponent.h"
#include "Vehicle/OsdsVehicle.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsDriveCapture, Log, All);

AOsdsDriveCapture::AOsdsDriveCapture()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostPhysics;
	// The menus pause the game; their shots still need this clock.
	PrimaryActorTick.bTickEvenWhenPaused = true;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

void AOsdsDriveCapture::BeginPlay()
{
	Super::BeginPlay();
	OutputDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("OSDS"), TEXT("Drive"));
	FParse::Value(FCommandLine::Get(), TEXT("OsdsDriveCaptureOut="), OutputDir);
	IFileManager::Get().MakeDirectory(*OutputDir, true);
	StageStarted = FPlatformTime::Seconds();
	FString Presets;
	if (FParse::Value(FCommandLine::Get(), TEXT("OsdsDrivePerf="), Presets, false))
	{
		TArray<FString> Names;
		Presets.ParseIntoArray(Names, TEXT(","));
		for (const FString& Name : Names)
		{
			PerfSteps.Add(Name + TEXT(":driver"));
			PerfSteps.Add(Name + TEXT(":chase"));
		}
	}
	FString ABFile;
	if (FParse::Value(FCommandLine::Get(), TEXT("OsdsDriveAB="), ABFile))
	{
		TArray<FString> Lines;
		if (!FFileHelper::LoadFileToStringArray(Lines, *ABFile))
		{
			UE_LOG(LogOsdsDriveCapture, Error, TEXT("-OsdsDriveAB: cannot read '%s'"), *ABFile);
		}
		for (const FString& Line : Lines)
		{
			FString Name, Commands;
			if (!Line.Split(TEXT("="), &Name, &Commands)) { continue; }
			TArray<FString> Cmds;
			Commands.ParseIntoArray(Cmds, TEXT(";"));
			ABVariants.Emplace(Name.TrimStartAndEnd(), Cmds);
			// -OsdsDriveABPreset=high takes the variants on another preset (default ultra).
			FString ABPreset = TEXT("ultra");
			FParse::Value(FCommandLine::Get(), TEXT("OsdsDriveABPreset="), ABPreset);
			PerfSteps.Add(ABPreset + TEXT(":driver"));
		}
	}
	FString PoseText;
	if (FParse::Value(FCommandLine::Get(), TEXT("OsdsRealismPose="), PoseText, false))
	{
		TArray<FString> Entries;
		PoseText.ParseIntoArray(Entries, TEXT("+"));
		for (const FString& Entry : Entries)
		{
			TArray<FString> Fields;
			Entry.ParseIntoArray(Fields, TEXT(","));
			if (Fields.Num() < 5 || Fields.Num() > 9)
			{
				UE_LOG(LogOsdsDriveCapture, Error, TEXT("Realism pose '%s' is not name,lat,lon,heading,hfov[,road|-][,pitch][,turn][,height m]"), *Entry);
				continue;
			}
			FRealismPose Pose;
			Pose.Name = Fields[0];
			Pose.LatDeg = FCString::Atod(*Fields[1]);
			Pose.LonDeg = FCString::Atod(*Fields[2]);
			Pose.HeadingDeg = FCString::Atod(*Fields[3]);
			Pose.HorizontalFovDeg = FMath::Clamp(FCString::Atof(*Fields[4]), 5.f, 170.f);
			Pose.bSnapToRoad = Fields.Num() > 5 && Fields[5].Equals(TEXT("road"), ESearchCase::IgnoreCase);
			Pose.TurnDeg = Fields.Num() > 7 ? FCString::Atod(*Fields[7]) : 0.0;
			Pose.EyeHeightM = Fields.Num() > 8 ? FMath::Clamp(FCString::Atod(*Fields[8]), 0.3, 3000.0) : 1.65;
			const float PitchLimit = Pose.EyeHeightM > 10.0 ? 90.f : 60.f;
			Pose.PitchDeg = Fields.Num() > 6 ? FMath::Clamp(FCString::Atof(*Fields[6]), -PitchLimit, PitchLimit) : 0.f;
			RealismPoses.Add(Pose);
		}
	}
	UE_LOG(LogOsdsDriveCapture, Display, TEXT("Drive capture: waiting for the car -> %s (%d realism poses)"), *OutputDir, RealismPoses.Num());
}

AOsdsPlayerController* AOsdsDriveCapture::GetPlayer() const
{
	return Cast<AOsdsPlayerController>(UGameplayStatics::GetPlayerController(this, 0));
}

void AOsdsDriveCapture::Shoot(const FString& Name, bool bWithHud)
{
	const FString File = FPaths::Combine(OutputDir, Name + TEXT(".png"));
	FScreenshotRequest::RequestScreenshot(File, bWithHud, false);
	FString Sky;
	if (const UOsdsEnvironmentSubsystem* Environments = UOsdsEnvironmentSubsystem::Get(GetWorld()))
	{
		if (const AOsdsEnvironment* Environment = Environments->GetEnvironment())
		{
			Sky = Environment->Describe();
			// What the camera did, for the matched views of #286 (scripts/seat-exposure.ps1 reads this line).
			OsdsSeatExposure::FReading Exposure;
			if (OsdsSeatExposure::Read(GetPlayer(), *Environment, Exposure))
			{
				UE_LOG(LogOsdsDriveCapture, Display, TEXT("EXPOSURE %s: %s"), *Name, *OsdsSeatExposure::Line(Exposure));
			}
		}
	}
	const AOsdsPlayerController* Player = GetPlayer();
	const FOsdsDriveTelemetry* T = Player ? &Player->GetTelemetry() : nullptr;
	int32 Contacts = 0;
	if (T)
	{
		for (const FOsdsDriveWheelTelemetry& W : T->Wheels)
		{
			Contacts += W.bContact ? 1 : 0;
		}
	}
	const APawn* Pawn = Player ? Player->GetPawn() : nullptr;
	if (Player && Player->PlayerCameraManager)
	{
		// The camera of the shot, so a later step can repeat the framing (lab/look matched frames).
		const FVector Eye = Player->PlayerCameraManager->GetCameraLocation();
		const FRotator Look = Player->PlayerCameraManager->GetCameraRotation();
		double Lon = 0.0, Lat = 0.0;
		FString FrameLine = TEXT("frame none");
		const AOsdsGameMode* Mode = GetWorld()->GetAuthGameMode<AOsdsGameMode>();
		if (const AOsdsWorldStreamer* Stream = Mode ? Mode->GetStreamer() : nullptr; Stream && Stream->GetFrame().IsValid())
		{
			Stream->GetFrame().WorldCmToLonLat(Eye, Lon, Lat);
			// World cm = (zoom-16 tile coordinate - origin tile) x tile size: the bake projects views with it.
			FrameLine = FString::Printf(TEXT("frame origin tile %d %d size m %.6f"),
				Stream->GetFrame().OriginTile.X, Stream->GetFrame().OriginTile.Y, Stream->GetFrame().TileSizeM);
		}
		FFileHelper::SaveStringToFile(FString::Printf(
			TEXT("camera world cm %s\ncamera lat %.7f lon %.7f\nheading (deg from north) %.2f pitch %.2f roll %.2f\ncamera yaw %.4f pitch %.4f roll %.4f\n%s\nhorizontal fov %.2f\ncar %s yaw %.2f\n%s\n"),
			*Eye.ToString(), Lat, Lon, FMath::Fmod(Look.Yaw + 90.0 + 360.0, 360.0), Look.Pitch, Look.Roll,
			Look.Yaw, Look.Pitch, Look.Roll, *FrameLine,
			Player->PlayerCameraManager->GetFOVAngle(), Pawn ? *Pawn->GetActorLocation().ToString() : TEXT("-"),
			Pawn ? Pawn->GetActorRotation().Yaw : 0.0, *Sky), *FPaths::ChangeExtension(File, TEXT("txt")));
	}
	UE_LOG(LogOsdsDriveCapture, Display, TEXT("SHOT %s -> %s: %.1f mph, gear %d, %.0f rpm, %d wheels on the ground, car at %s yaw %.1f; %s"),
		*Name, *File, T ? T->BodyVelocityMps.X * 2.236936 : 0.0, T ? T->Gear : 0, T ? T->EngineSpeedRpm : 0.0, Contacts,
		Pawn ? *Pawn->GetActorLocation().ToString() : TEXT("-"), Pawn ? Pawn->GetActorRotation().Yaw : 0.0, *Sky);
}

void AOsdsDriveCapture::ApplyABVariant(int32 Index)
{
	for (const TPair<FString, FString>& Old : ABRestore)
	{
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(*Old.Key)) { Var->Set(*Old.Value, ECVF_SetByConsole); }
	}
	ABRestore.Reset();
	for (const FString& Cmd : ABVariants[Index].Value)
	{
		FString Name = Cmd.TrimStartAndEnd(), Value;
		if (!Name.Split(TEXT(" "), &Name, &Value)) { continue; }
		IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(*Name);
		if (!Var)
		{
			// Not a console variable: run it as a command (OSDS.Env.Look Name Value). Commands are not
			// restored, so each variant states every look knob it relies on.
			if (APlayerController* Player = GetPlayer())
			{
				Player->ConsoleCommand(Cmd.TrimStartAndEnd());
				continue;
			}
			UE_LOG(LogOsdsDriveCapture, Warning, TEXT("-OsdsDriveAB %s: no console variable '%s'"), *ABVariants[Index].Key, *Name);
			continue;
		}
		if (!ABRestore.Contains(Name)) { ABRestore.Add(Name, Var->GetString()); }
		Var->Set(*Value.TrimStartAndEnd(), ECVF_SetByConsole);
	}
}

void AOsdsDriveCapture::Finish()
{
	Stage = EStage::Done;
	UE_LOG(LogOsdsDriveCapture, Display, TEXT("Drive capture finished"));
	if (FParse::Param(FCommandLine::Get(), TEXT("OsdsKeepOpen")))
	{
		return;
	}
	if (APlayerController* Player = GetPlayer())
	{
		Player->ConsoleCommand(TEXT("quit"));
	}
	else
	{
		FPlatformMisc::RequestExit(false);
	}
}

void AOsdsDriveCapture::Tick(float DeltaSeconds)
{
	OSDS_HITCH_SCOPE("tick: drive capture (tests only)");
	Super::Tick(DeltaSeconds);
	AOsdsPlayerController* Player = GetPlayer();
	APawn* Pawn = Player ? Player->GetPawn() : nullptr;
	const double Now = FPlatformTime::Seconds();
	const bool bShadersBusy = GShaderCompilingManager && GShaderCompilingManager->GetNumRemainingJobs() > 0;
	// -OsdsSeat=up,forward,pitch,fov (cm, cm, deg, deg tall; 0 = the lens): a seat to check.
	FString SeatText;
	if (Player && FParse::Value(FCommandLine::Get(), TEXT("OsdsSeat="), SeatText, false))
	{
		TArray<FString> Parts;
		SeatText.ParseIntoArray(Parts, TEXT(","));
		if (AOsdsPlayerCameraManager* SeatCamera = Cast<AOsdsPlayerCameraManager>(Player->PlayerCameraManager); SeatCamera && Parts.Num() == 4)
		{
			SeatCamera->Seat.UpCm = FCString::Atod(*Parts[0]);
			SeatCamera->Seat.ForwardCm = FCString::Atod(*Parts[1]);
			SeatCamera->Seat.PitchDeg = FCString::Atod(*Parts[2]);
			SeatCamera->Seat.FovDeg = FCString::Atod(*Parts[3]);
			SeatCamera->Seat.Clamp();
		}
	}

	switch (Stage)
	{
	case EStage::WaitCar:
	{
		const AOsdsGameMode* Mode = GetWorld()->GetAuthGameMode<AOsdsGameMode>();
		const bool bPlaced = Mode ? Mode->IsDriveReady() : Pawn != nullptr;
		const AOsdsWorldStreamer* Stream = Mode ? Mode->GetStreamer() : nullptr;
		const bool bTiles = !Stream || (Pawn && Stream->AreTilesReadyAround(Pawn->GetActorLocation(), 1));
		if ((Pawn && bPlaced && bTiles) || Now - StageStarted > 400.0)
		{
			// -OsdsPaint=RRGGBB (sRGB hex): repaint the player's car, for captures that must match a framing.
			FString PaintHex;
			if (FParse::Value(FCommandLine::Get(), TEXT("OsdsPaint="), PaintHex))
			{
				if (const AOsdsVehicle* Car = Cast<AOsdsVehicle>(Pawn); Car && Car->GetCarModel())
				{
					Car->GetCarModel()->SetPaintColor(FLinearColor(FColor::FromHex(PaintHex)));
				}
			}
			// -OsdsSunAt=ahead|behind: the time of the sky's day when the sun stands nearest to the car's nose, or tail.
			FString SunAt;
			if (Pawn && Stream && FParse::Value(FCommandLine::Get(), TEXT("OsdsSunAt="), SunAt))
			{
				const UOsdsEnvironmentSubsystem* Environments = UOsdsEnvironmentSubsystem::Get(GetWorld());
				if (AOsdsEnvironment* Environment = Environments ? Environments->GetEnvironment() : nullptr)
				{
					double Lon = 0.0, Lat = 0.0;
					Stream->GetFrame().WorldCmToLonLat(Pawn->GetActorLocation(), Lon, Lat);
					Environment->SetUtcTime(OsdsSeatExposure::SunTime(Lat, Lon, Environment->GetUtcTime(), Pawn->GetActorRotation().Yaw + 90.0, SunAt == TEXT("ahead")));
				}
			}
			Stage = EStage::Settle;
			StageStarted = Now;
			SettleFrames = 0;
		}
		break;
	}
	case EStage::Settle:
		// The car settles on its springs; exposure, TSR, Lumen and virtual shadow pages converge.
		if (bShadersBusy)
		{
			StageStarted = Now;
			SettleFrames = 0;
			break;
		}
		if (SettleFrames > 90 && Now - StageStarted > 8.0 && !RealismPoses.IsEmpty())
		{
			Stage = EStage::Realism;
			RealismIndex = 0;
			RealismFrames = 0;
			StageStarted = Now;
			break;
		}
		if (++SettleFrames > 90 && Now - StageStarted > 8.0 && !PerfSteps.IsEmpty())
		{
			Stage = EStage::Perf;
			PerfIndex = 0;
			bPerfSampling = false;
			StageStarted = Now;
			break;
		}
		if (++SettleFrames > 90 && Now - StageStarted > 8.0)
		{
			Stage = EStage::Shots;
			Clock = 0.f;
			NextShot = 0;
		}
		break;
	case EStage::Shots:
	{
		if (!Player || !Pawn)
		{
			Finish();
			break;
		}
		const float Before = Clock;
		Clock += DeltaSeconds;
		auto Crossed = [Before, this](float T) { return Before < T && Clock >= T; };
		AOsdsPlayerCameraManager* Camera = Cast<AOsdsPlayerCameraManager>(Player->PlayerCameraManager);
		AOsdsHUD* Hud = Cast<AOsdsHUD>(Player->GetHUD());

		// Pedals through the real input stack, as a pad would press them.
		const float Speed = static_cast<float>(Player->GetTelemetry().BodyVelocityMps.X);
		float Throttle = 0.f;
		float Brake = 0.f;
		// -OsdsDriveCaptureThrottle=0..1 drives harder for shots at speed (the HUD at 40-60 mph).
		float CruiseThrottle = 0.45f;
		FParse::Value(FCommandLine::Get(), TEXT("OsdsDriveCaptureThrottle="), CruiseThrottle);
		if (Clock > 7.6f && Clock <= 17.2f) { Throttle = FMath::Clamp(CruiseThrottle, 0.f, 1.f); }
		if (Clock > 17.2f && Speed > 0.3f) { Brake = 0.55f; }
		Player->InjectAxis(EKeys::Gamepad_RightTriggerAxis, Throttle);
		Player->InjectAxis(EKeys::Gamepad_LeftTriggerAxis, Brake);
		Player->InjectAxis(EKeys::Gamepad_LeftX, 0.f);

		if (Crossed(0.01f))
		{
			if (Camera) { Camera->SetView(EOsdsView::Driver); }
			if (Hud) { Hud->SetLevel(EOsdsHudLevel::Off); }
		}
		if (Crossed(2.0f)) { Shoot(TEXT("drive-cockpit"), false); }
		if (Crossed(2.2f) && Camera) { Camera->SetView(EOsdsView::Chase); }
		if (Crossed(4.6f)) { Shoot(TEXT("drive-chase"), false); }
		if (Crossed(4.8f))
		{
			// Straight down on the road, the car's nose to the top of the picture.
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			const FVector Over = Pawn->GetActorLocation() + FVector(0.0, 0.0, 3500.0);
			TopCamera = GetWorld()->SpawnActor<ACameraActor>(ACameraActor::StaticClass(), FTransform(FRotator(-90.0, Pawn->GetActorRotation().Yaw, 0.0), Over), Params);
			if (TopCamera)
			{
				TopCamera->GetCameraComponent()->SetFieldOfView(60.f);
				TopCamera->GetCameraComponent()->bConstrainAspectRatio = false;
				Player->SetViewTarget(TopCamera);
			}
		}
		if (Crossed(7.3f)) { Shoot(TEXT("drive-top"), false); }
		if (Crossed(7.5f))
		{
			Player->SetViewTarget(Pawn);
			if (Camera) { Camera->SetView(EOsdsView::Driver); Camera->SnapNextFrame(); }
			if (TopCamera) { TopCamera->Destroy(); TopCamera = nullptr; }
		}
		if (Crossed(14.3f) && Hud) { Hud->SetLevel(EOsdsHudLevel::Glance); }
		if (Hud && (Crossed(14.95f) || Crossed(16.55f)))
		{
			// What the HUD shows against the car: the speed along the body and the engine rpm.
			const FOsdsHudReadout& Shown = Hud->GetReadout();
			const FOsdsDriveTelemetry& T = Player->GetTelemetry();
			UE_LOG(LogOsdsDriveCapture, Display, TEXT("DRIVECAPTURE HUD shows %d %s and %d rpm; the car: %.2f %s, engine %.0f rpm"),
				Shown.Speed, OsdsSpeedUnits::Label(Shown.Units), Shown.Rpm,
				FMath::Abs(OsdsSpeedUnits::FromMps(T.BodyVelocityMps.X, Shown.Units)), OsdsSpeedUnits::Label(Shown.Units), T.EngineSpeedRpm);
		}
		if (Crossed(15.0f)) { Shoot(TEXT("drive-cockpit-moving"), true); }
		if (Crossed(15.1f) && Camera) { Camera->SetView(EOsdsView::Hood); }
		if (Crossed(15.6f)) { Shoot(TEXT("drive-hood-moving"), true); }
		if (Crossed(15.7f) && Camera) { Camera->SetView(EOsdsView::Chase); }
		if (Crossed(16.6f)) { Shoot(TEXT("drive-chase-moving"), true); }
		if (Crossed(16.7f) && Camera) { Camera->SetView(EOsdsView::FarChase); }
		if (Crossed(17.15f)) { Shoot(TEXT("drive-farchase-moving"), true); }
		// -OsdsShowMenus: once stopped, the seat & view menu over the live view, then the atlas.
		if (MenusAt > 0.f)
		{
			if (Crossed(MenusAt + 1.5f)) { Shoot(TEXT("drive-seat-menu"), true); }
			if (Crossed(MenusAt + 1.6f)) { Player->OpenPauseMenu(3); }
			if (Crossed(MenusAt + 2.6f)) { Shoot(TEXT("drive-settings-menu"), true); }
			if (Crossed(MenusAt + 2.8f)) { Player->CloseOverlays(); Player->OpenRoadAtlas(); }
			if (Crossed(MenusAt + 5.0f)) { Shoot(TEXT("drive-atlas"), true); }
			if (Clock > MenusAt + 5.5f) { Player->CloseOverlays(); Finish(); }
			break;
		}
		if (Clock > 18.0f && FMath::Abs(Speed) < 0.3f && FParse::Param(FCommandLine::Get(), TEXT("OsdsShowMenus")))
		{
			Player->InjectAxis(EKeys::Gamepad_LeftTriggerAxis, 0.f);
			if (Camera) { Camera->SetView(EOsdsView::Driver); }
			Player->OpenSeatMenu();
			MenusAt = Clock;
			break;
		}
		if (Clock > 18.0f && FMath::Abs(Speed) < 0.3f)
		{
			Player->InjectAxis(EKeys::Gamepad_LeftTriggerAxis, 0.f);
			UE_LOG(LogOsdsDriveCapture, Display, TEXT("Stopped %.1f s after braking began"), Clock - 17.2f);
			if (Camera) { Camera->SetView(EOsdsView::Driver); }
			Finish();
		}
		else if (Clock > 40.0f)
		{
			Finish();
		}
		break;
	}
	case EStage::Realism:
		TickRealism(DeltaSeconds, Player, Pawn, bShadersBusy);
		break;
	case EStage::Perf:
	{
		// Each step: apply the preset and view, let shaders, exposure and Lumen settle 6 s
		// (longer while shaders compile), then sample 10 s. One "OsdsPerf:" line each.
		if (bPerfSampling)
		{
			break;
		}
		if (PerfIndex >= PerfSteps.Num() || !Player)
		{
			Finish();
			break;
		}
		FString PresetName, View;
		PerfSteps[PerfIndex].Split(TEXT(":"), &PresetName, &View);
		AOsdsPlayerCameraManager* Camera = Cast<AOsdsPlayerCameraManager>(Player->PlayerCameraManager);
		if (Clock == 0.f)
		{
			EOsdsGraphicsPreset Preset;
			if (FOsdsGraphics::Parse(PresetName, Preset) && FOsdsGraphics::Current() != Preset)
			{
				FOsdsGraphics::Apply(Preset);
			}
			// -OsdsPerfCmds="r.X 1;r.Y 0": console commands run after the preset, for A/B timing of one setting.
			FString PerfCmds;
			if (FParse::Value(FCommandLine::Get(), TEXT("OsdsPerfCmds="), PerfCmds, false))
			{
				TArray<FString> Cmds;
				PerfCmds.ParseIntoArray(Cmds, TEXT(";"));
				for (const FString& Cmd : Cmds) { Player->ConsoleCommand(Cmd); }
			}
			// The A/B steps follow any -OsdsDrivePerf preset steps.
			if (const int32 AB = PerfIndex - (PerfSteps.Num() - ABVariants.Num()); ABVariants.IsValidIndex(AB))
			{
				ApplyABVariant(AB);
				// Held on the parking brake, so every variant photographs the same spot.
				Player->InjectKey(EKeys::Gamepad_FaceButton_Right, true);
			}
			// -OsdsDriveABView=chase takes the A/B variants from the chase camera (default the driver's seat).
			if (const int32 AB = PerfIndex - (PerfSteps.Num() - ABVariants.Num()); ABVariants.IsValidIndex(AB))
			{
				FString ABView;
				if (FParse::Value(FCommandLine::Get(), TEXT("OsdsDriveABView="), ABView)) { View = ABView; }
			}
			if (Camera) { Camera->SetView(View == TEXT("chase") ? EOsdsView::Chase : EOsdsView::Driver); }
			if (AOsdsHUD* Hud = Cast<AOsdsHUD>(Player->GetHUD())) { Hud->SetLevel(EOsdsHudLevel::Off); }
		}
		Clock += DeltaSeconds;
		if (bShadersBusy)
		{
			Clock = FMath::Min(Clock, 0.01f);
			break;
		}
		// -OsdsDriveABSettle=<s>: longer than the 6 s (from the seat the eye takes about 20 s to arrive).
		float SettleS = 6.f;
		FParse::Value(FCommandLine::Get(), TEXT("OsdsDriveABSettle="), SettleS);
		if (Clock > FMath::Max(SettleS, 6.f))
		{
			bPerfSampling = true;
			FString Label = FString::Printf(TEXT("drive_%s_%s"), *PresetName, *View);
			if (const int32 AB = PerfIndex - (PerfSteps.Num() - ABVariants.Num()); ABVariants.IsValidIndex(AB))
			{
				Shoot(TEXT("ab-") + ABVariants[AB].Key, false);
				Label = TEXT("ab_") + ABVariants[AB].Key;
			}
			FOsdsPerfSampler::Start(Label, 10.f,
				[WeakThis = TWeakObjectPtr<AOsdsDriveCapture>(this)](const FOsdsPerfStats&)
				{
					if (AOsdsDriveCapture* Self = WeakThis.Get())
					{
						// -OsdsDrivePerfProfile: a GPU pass breakdown of the frame after each window.
						if (FParse::Param(FCommandLine::Get(), TEXT("OsdsDrivePerfProfile")))
						{
							if (APlayerController* P = Self->GetPlayer()) { P->ConsoleCommand(TEXT("ProfileGPU")); }
						}
						Self->bPerfSampling = false;
						Self->Clock = 0.f;
						++Self->PerfIndex;
					}
				});
		}
		break;
	}
	default:
		break;
	}
}

void AOsdsDriveCapture::TickRealism(float DeltaSeconds, AOsdsPlayerController* Player, APawn* Pawn, bool bShadersBusy)
{
	const double Now = FPlatformTime::Seconds();
	const AOsdsGameMode* Mode = GetWorld()->GetAuthGameMode<AOsdsGameMode>();
	const AOsdsWorldStreamer* Stream = Mode ? Mode->GetStreamer() : nullptr;
	if (!Player || !Stream || !Stream->GetFrame().IsValid() || RealismIndex >= RealismPoses.Num())
	{
		if (Pawn) { Pawn->SetActorHiddenInGame(false); }
		if (Player && Pawn) { Player->SetViewTarget(Pawn); }
		if (PoseCamera) { PoseCamera->Destroy(); PoseCamera = nullptr; }
		if (!Stream) { UE_LOG(LogOsdsDriveCapture, Error, TEXT("Realism poses need the streamed world (-OsdsWorld or -OsdsStart)")); }
		Finish();
		return;
	}
	const FRealismPose& Pose = RealismPoses[RealismIndex];

	// Placed again every frame from the world frame, so a floating-origin rebase cannot move it.
	FVector Eye = Stream->GetFrame().LonLatToWorldCm(Pose.LonDeg, Pose.LatDeg);
	double Yaw = Pose.HeadingDeg - 90.0;
	if (Pose.bSnapToRoad)
	{
		FVector OnRoad;
		FRotator Along;
		if (Stream->FindRoadPoseFacing(FString(), Eye, 60.0, Yaw, OnRoad, Along))
		{
			Eye = OnRoad;
			Yaw = Along.Yaw;
		}
	}
	Yaw += Pose.TurnDeg; // after the road snap: look across the street at the facades
	double GroundCm = 0.0;
	const bool bGround = Stream->SurfaceHeightAt(Eye, GroundCm);
	Eye.Z = GroundCm + Pose.EyeHeightM * 100.0;
	if (!PoseCamera)
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		PoseCamera = GetWorld()->SpawnActor<ACameraActor>(ACameraActor::StaticClass(), FTransform::Identity, Params);
		if (!PoseCamera) { Finish(); return; }
		PoseCamera->GetCameraComponent()->bConstrainAspectRatio = false;
		if (Pawn) { Pawn->SetActorHiddenInGame(true); }
		if (AOsdsHUD* Hud = Cast<AOsdsHUD>(Player->GetHUD())) { Hud->SetLevel(EOsdsHudLevel::Off); }
		Player->SetViewTarget(PoseCamera);
	}
	// Compass heading (0 north, clockwise) to yaw: the world's X runs east and Y south.
	PoseCamera->SetActorLocationAndRotation(Eye, FRotator(Pose.PitchDeg, Yaw, 0.0));
	PoseCamera->GetCameraComponent()->SetFieldOfView(Pose.HorizontalFovDeg);
	// -OsdsRealismPerf=<s>: after the picture, frame and GPU time at the same view (an A/B of two runs).
	if (bPerfSampling)
	{
		return;
	}
	// Wait for the ground and tiles at the pose, compiled shaders, then 4 s and 120 frames for
	// exposure, TSR, Lumen and virtual shadow pages; give up on a pose after 300 s.
	const bool bReady = bGround && Stream->AreTilesReadyAround(Eye, 1, true) && !bShadersBusy;
	if (!bReady)
	{
		RealismFrames = 0;
		Clock = 0.f;
		if (Now - StageStarted > 300.0)
		{
			UE_LOG(LogOsdsDriveCapture, Error, TEXT("REALISM %s: the world never loaded at %.6f,%.6f; skipped"), *Pose.Name, Pose.LatDeg, Pose.LonDeg);
			++RealismIndex;
			StageStarted = Now;
		}
		return;
	}
	// -OsdsRealismDump (the bake, lab/look/baked-ai-detail.md): the buffers of the shot (HighResShot with
	// r.BufferVisualizationDumpFrames: base colour, depth, normals as EXR), then the same view in the id
	// view, then the next pose. Ten frames between steps let a toggle reach the renderer.
	static const bool bRealismDump = FParse::Param(FCommandLine::Get(), TEXT("OsdsRealismDump"));
	if (bRealismDump && DumpStage > 0)
	{
		if (++DumpWait < 10) { return; }
		DumpWait = 0;
		if (DumpStage == 1) { Player->ConsoleCommand(TEXT("osds.Look.IdView 1")); DumpStage = 2; return; }
		if (DumpStage == 2) { Player->ConsoleCommand(TEXT("HighResShot 1")); DumpStage = 3; return; }
		Player->ConsoleCommand(TEXT("osds.Look.IdView 0"));
		DumpStage = 0;
		++RealismIndex;
		RealismFrames = 0;
		Clock = 0.f;
		StageStarted = Now;
		return;
	}
	Clock += DeltaSeconds;
	if (++RealismFrames >= 120 && Clock > 4.f)
	{
		Shoot(TEXT("realism-") + Pose.Name, false);
		if (bRealismDump)
		{
			Player->ConsoleCommand(TEXT("r.BufferVisualizationDumpFrames 1"));
			Player->ConsoleCommand(TEXT("r.BufferVisualizationDumpFramesAsHDR 1"));
			Player->ConsoleCommand(TEXT("HighResShot 1"));
			UE_LOG(LogOsdsDriveCapture, Display, TEXT("REALISM %s: buffers dumped (then the id view)"), *Pose.Name);
			DumpStage = 1;
			DumpWait = 0;
			return;
		}
		UE_LOG(LogOsdsDriveCapture, Display, TEXT("REALISM %s: lat %.7f lon %.7f heading %.1f hfov %.1f eye %s ground %.2f m"),
			*Pose.Name, Pose.LatDeg, Pose.LonDeg, Pose.HeadingDeg, Pose.HorizontalFovDeg, *Eye.ToString(), GroundCm / 100.0);
		RealismFrames = 0;
		Clock = 0.f;
		float PerfSeconds = 0.f;
		if (FParse::Value(FCommandLine::Get(), TEXT("OsdsRealismPerf="), PerfSeconds) && PerfSeconds > 0.f)
		{
			bPerfSampling = true;
			FOsdsPerfSampler::Start(TEXT("realism_") + Pose.Name, PerfSeconds,
				[WeakThis = TWeakObjectPtr<AOsdsDriveCapture>(this)](const FOsdsPerfStats&)
				{
					if (AOsdsDriveCapture* Self = WeakThis.Get())
					{
						Self->bPerfSampling = false;
						++Self->RealismIndex;
						Self->RealismFrames = 0;
						Self->Clock = 0.f;
						Self->StageStarted = FPlatformTime::Seconds();
					}
				});
			return;
		}
		++RealismIndex;
		StageStarted = Now;
	}
}
