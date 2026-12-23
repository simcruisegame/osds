// Copyright OSDS contributors. All Rights Reserved.

// -OsdsUiShots=<folder>: screenshots of the 2.0.2 screens for the docs and the
// release notes. It waits for the Ocean Drive start, starts a route, and takes the
// HUD with the route, the pause menu, the route planner with two stops, Tune car and
// Seat & view, then quits. It always ends: after 300 s it quits whatever happened.
// With -OsdsUiShotsCar=<file.glb> it tries Add your car instead, with the player's own keys.

#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "Gameplay/OsdsGameMode.h"
#include "Gameplay/OsdsPauseMenu.h"
#include "Gameplay/OsdsPlayerCameraManager.h"
#include "Gameplay/OsdsPlayerController.h"
#include "Gameplay/OsdsRouteSubsystem.h"
#include "Gameplay/OsdsUpdateMenu.h"
#include "HAL/PlatformMisc.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"
#include "Vehicle/OsdsCarImport.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsUiShots, Log, All);

namespace
{
	struct FUiShots
	{
		FString Dir;
		double Clock = 0.0;
		double StepAt = 0.0;
		int32 Step = 0;

		static FOsdsRouteStop Stop(const TCHAR* Title, double Lon, double Lat)
		{
			FOsdsRouteStop S;
			S.Title = Title;
			S.Lon = Lon;
			S.Lat = Lat;
			return S;
		}

		AOsdsPlayerController* Controller() const
		{
			if (!GEngine) return nullptr;
			for (const FWorldContext& Context : GEngine->GetWorldContexts())
			{
				UWorld* World = Context.World();
				if (World && World->IsGameWorld())
				{
					if (AOsdsPlayerController* PC = Cast<AOsdsPlayerController>(World->GetFirstPlayerController())) return PC;
				}
			}
			return nullptr;
		}

		void Shot(const TCHAR* Name)
		{
			const FString Path = FPaths::Combine(Dir, Name);
			FScreenshotRequest::RequestScreenshot(Path, true, false);
			UE_LOG(LogOsdsUiShots, Display, TEXT("UISHOT %s"), *Path);
		}

		/** A key as the player presses it: the menus get it through Slate, the car through the input stack. */
		static void Key(const FKey& K, bool bDown = true, bool bUp = true)
		{
			const FKeyEvent Event(K, FModifierKeysState(), 0, false, 0, 0);
			if (bDown) FSlateApplication::Get().ProcessKeyDownEvent(Event);
			if (bUp) FSlateApplication::Get().ProcessKeyUpEvent(Event);
		}

		/** -OsdsUiShotsCar=<file.glb>: adds that car through the menus, drives it, turns it round and removes it. */
		FString CarFile;
		void CarStep(AOsdsPlayerController* PC, const AOsdsGameMode* Mode)
		{
			const TArray<FString> Mine = OsdsCarImport::ImportedIds();
			const bool bInMine = Mine.Contains(Mode->GetCarId());
			const int32 MineRow = 1 + OsdsCarImport::FindModels(5).Num(); // the list: Choose a file, the downloads, then the player's cars
			switch (Step)
			{
			case 30:
				if (!Mine.IsEmpty()) { UE_LOG(LogOsdsUiShots, Error, TEXT("ADDCAR FAIL: a car is there already")); Next(0.0); Step = 60; break; }
				PC->OpenAddCarDrives(CarFile); Next(1.5); break;
			case 31: Key(EKeys::Enter); Next(0.5); break;
			case 32: Shot(TEXT("1-busy.png")); Next(1.0); break;
			case 33: if (bInMine) { UE_LOG(LogOsdsUiShots, Display, TEXT("ADDCAR added and driven: %s"), *Mode->GetCarId()); Next(4.0); } break;
			case 34: Shot(TEXT("2-added.png")); Next(1.0); break;
			case 35: Key(EKeys::W, true, false); Next(5.0); break;
			case 36: Shot(TEXT("3-driving.png")); Next(0.5); break;
			case 37: Key(EKeys::D, true, false); Next(0.8); break;
			case 38: Shot(TEXT("4-steering.png")); Next(0.3); break;
			case 39: Key(EKeys::D, false, true); Key(EKeys::W, false, true); Key(EKeys::S, true, false); Next(4.0); break;
			case 40: Key(EKeys::S, false, true); if (AOsdsPlayerCameraManager* Camera = Cast<AOsdsPlayerCameraManager>(PC->PlayerCameraManager)) Camera->SetView(EOsdsView::Driver); Next(1.5); break;
			case 41: Shot(TEXT("5-driver-view.png")); Next(0.5); break;
			case 42: PC->OpenAddCar(); Next(1.5); break;
			case 43: for (int32 i = 0; i < MineRow; ++i) Key(EKeys::Down); Next(0.5); break;
			case 44: Shot(TEXT("6-in-the-list.png")); Next(0.5); break;
			case 45: Key(EKeys::Enter); Next(1.0); break;
			case 46: Key(EKeys::Down); Shot(TEXT("7-its-menu.png")); Next(0.5); break;
			case 47: Key(EKeys::Enter); Next(8.0); break;
			case 48: Shot(TEXT("8-turned-round.png")); Next(0.5); break;
			case 49: PC->OpenAddCar(); Next(1.5); break;
			case 50: for (int32 i = 0; i < MineRow; ++i) Key(EKeys::Down); Key(EKeys::Enter); Next(1.0); break;
			case 51: for (int32 i = 0; i < 3; ++i) Key(EKeys::Down); Key(EKeys::Enter); Next(1.0); break;
			case 52: Key(EKeys::Down); Shot(TEXT("9-remove.png")); Next(0.5); break;
			case 53: Key(EKeys::Enter); Next(5.0); break;
			case 54:
				Shot(TEXT("10-removed.png"));
				UE_LOG(LogOsdsUiShots, Display, TEXT("ADDCAR %s: %d cars left, now in %s"), Mine.IsEmpty() && !bInMine ? TEXT("PASS") : TEXT("FAIL"), Mine.Num(), *Mode->GetCarId());
				Next(1.0);
				break;
			default: Step = 24; break;
			}
		}

		int32 LoadingShots = 0;
		void Next(double Wait) { ++Step; StepAt = Clock + Wait; }

		bool Tick(float DeltaTime)
		{
			Clock += DeltaTime;
			if (Clock > 300.0)
			{
				UE_LOG(LogOsdsUiShots, Warning, TEXT("UISHOTS TIMED OUT at step %d"), Step);
				FPlatformMisc::RequestExit(false);
				return false;
			}
			if (Clock < StepAt) return true;
			AOsdsPlayerController* PC = Controller();
			UWorld* World = PC ? PC->GetWorld() : nullptr;
			const AOsdsGameMode* Mode = World ? World->GetAuthGameMode<AOsdsGameMode>() : nullptr;
			UOsdsRouteSubsystem* Gps = UOsdsRouteSubsystem::Get(World);
			if (!PC || !Mode || !Gps) return true;
			if (Step >= 30 && Step < 70) { CarStep(PC, Mode); return true; }
			switch (Step)
			{
			case 0: // the road is built and the car is on it
				if (Mode->IsDriveReady() && PC->HasVehicle())
				{
					Next(12.0);
					if (FParse::Value(FCommandLine::Get(), TEXT("OsdsUiShotsCar="), CarFile)) Step = 30;
				}
				else if (Mode->IsWorldDrive() && !Mode->IsDriveReady() && LoadingShots < 12)
				{
					// The loading screen, every other second while it lasts.
					Shot(*FString::Printf(TEXT("loading-%02d.png"), ++LoadingShots));
					StepAt = Clock + 2.0;
				}
				break;
			case 1:
				Gps->StartRoute({ Stop(TEXT("5th Street"), -80.1336, 25.7739), Stop(TEXT("Collins Park"), -80.1290, 25.7930) });
				Next(1.0);
				break;
			case 2: // wait for the route, then let the HUD fade it in
				if (Gps->HasRoute()) Next(3.0);
				else if (!Gps->IsBusy() && Clock - StepAt > 40.0) { UE_LOG(LogOsdsUiShots, Warning, TEXT("No route: %s"), *Gps->GetStatus()); Next(0.0); }
				break;
			case 3: Shot(TEXT("hud-route-ocean-drive.png")); Next(2.0); break;
			case 4: PC->OpenPauseMenu(0); Next(2.5); break;
			case 5: Shot(TEXT("pause-menu-drive.png")); Next(1.0); break;
			case 6:
				Gps->DraftStops = { Stop(TEXT("Lummus Park"), -80.1300, 25.7810), Stop(TEXT("Collins Park"), -80.1290, 25.7930) };
				PC->OpenRoutePlanner();
				Gps->RequestPreview(Gps->DraftStops);
				Next(10.0);
				break;
			case 7: Shot(TEXT("route-planner-2-stops.png")); Next(1.0); break;
			case 8: PC->OpenTuning(); Next(2.5); break;
			case 9: Shot(TEXT("tune-car.png")); Next(1.0); break;
			case 10: PC->OpenPauseMenu(2); Next(3.0); break;
			case 11: Shot(TEXT("seat-and-view.png")); Next(2.0); break;
			case 12: PC->OpenStartScreen(); Next(2.5); break;
			case 13: Shot(TEXT("start-screen.png")); Next(1.0); break;
			case 14: PC->OpenLogbook(); Next(2.5); break;
			case 15: Shot(TEXT("logbook.png")); Next(1.0); break;
			case 16: PC->OpenBestLaps(); Next(2.5); break;
			case 17: Shot(TEXT("best-laps.png")); Next(1.0); break;
			case 18: PC->OpenPauseMenu(3); Next(2.5); break;
			case 19: Shot(TEXT("settings.png")); Next(1.0); break;
			case 20: PC->OpenAddCar(); Next(2.5); break;
			case 21: Shot(TEXT("add-your-car.png")); Next(1.0); break;
			case 22: PC->OpenAddCarDrives(TEXT("C:/Meshy_AI_Red_Coupe_0512_texture.glb")); Next(2.5); break;
			case 23: Shot(TEXT("add-your-car-drives.png")); Next(1.0); break;
			case 24: PC->OpenCredits(); Next(2.5); break;
			case 25: Shot(TEXT("credits-and-legal.png")); Next(1.0); break;
			case 26: Step = 70; break; // 30 and on are the added car's
			case 70: PC->OpenControls(true); Next(2.5); break;
			case 71: Shot(TEXT("controls-controller.png")); Next(1.0); break;
			case 72: PC->OpenControls(false); Next(2.5); break;
			case 73: Shot(TEXT("controls-keyboard.png")); Next(1.0); break;
			case 74: PC->OpenControlsCard(false); Next(2.5); break;
			case 75: Shot(TEXT("controls-start-card.png")); Next(1.0); break;
			case 76: PC->OpenUpdate(); Next(2.5); break; // with -OsdsLatestVersion=9.9.9: the offer
			case 77: Shot(TEXT("update.png")); Next(1.0); break;
			case 78:
#if !UE_BUILD_SHIPPING
				// Acted out (OsdsUpdateFake.h): nothing is downloaded. In the shipped game no command line starts an update.
				PC->ChooseUpdate(EOsdsUpdateRow::Update);
#endif
				Next(6.0);
				break;
			case 79: Shot(TEXT("update-download.png")); Next(20.0); break;
			case 80: Shot(TEXT("update-install.png")); Next(1.0); break;
			case 81:
				PC->CloseOverlays();
				UE_LOG(LogOsdsUiShots, Display, TEXT("UISHOTS DONE in %s"), *Dir);
				FPlatformMisc::RequestExit(false);
				return false;
			default: break;
			}
			return true;
		}
	};

	struct FUiShotsStarter
	{
		FUiShotsStarter()
		{
			FCoreDelegates::OnPostEngineInit.AddLambda([]()
			{
				FString Dir;
				if (!FParse::Value(FCommandLine::Get(), TEXT("OsdsUiShots="), Dir)) return;
				TSharedRef<FUiShots> Shots = MakeShared<FUiShots>();
				Shots->Dir = FPaths::ConvertRelativePathToFull(Dir);
				FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Shots](float Dt) { return Shots->Tick(Dt); }));
			});
		}
	};
	FUiShotsStarter Starter;
}
