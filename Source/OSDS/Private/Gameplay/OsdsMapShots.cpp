// Copyright OSDS contributors. All Rights Reserved.

// -OsdsMapShots=<folder> [-OsdsMapShotsTag=<name>]: the round map's names at every zoom step, for the
// map-names review (issue #172). It waits for the drive, puts the map on Always (not remembered), then
// from the chase view and from the driver's seat, at zoom 0 to 4, takes one shot and measures the cost:
// the frame time with the names on and with them off (osds.Hud.MapLabels), and what the names' own
// gather, layout and drawing take. One MAPSHOT line per shot goes to the log; MAPSHOTS DONE ends the run.
// It quits when done, or after 400 s whatever happened.

#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Gameplay/OsdsDriveHud.h"
#include "Gameplay/OsdsGameMode.h"
#include "Gameplay/OsdsHUD.h"
#include "Gameplay/OsdsPlayerCameraManager.h"
#include "Gameplay/OsdsPlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsMapShots, Log, All);

namespace
{
	struct FMapShots
	{
		FString Dir;
		FString Tag;
		double Clock = 0.0;
		double StepAt = 0.0;
		int32 Step = 0;
		int32 Pass = 0;      // 0 chase view, 1 driver's seat
		int32 Zoom = 0;
		int32 Frames = 0;
		double FrameSum = 0.0;
		double OnMs = 0.0;

		static AOsdsPlayerController* Controller()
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

		static void Labels(bool bOn)
		{
			if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Hud.MapLabels"))) Var->Set(bOn ? 1 : 0, ECVF_SetByCode);
		}

		void Next(double Wait) { ++Step; StepAt = Clock + Wait; }

		FString ViewName() const { return Pass == 0 ? TEXT("chase") : TEXT("cockpit"); }

		bool Tick(float DeltaTime)
		{
			Clock += DeltaTime;
			if (Clock > 400.0)
			{
				UE_LOG(LogOsdsMapShots, Warning, TEXT("MAPSHOTS TIMED OUT at step %d"), Step);
				Labels(true);
				FPlatformMisc::RequestExit(false);
				return false;
			}
			if (Clock < StepAt) return true;
			AOsdsPlayerController* PC = Controller();
			UWorld* World = PC ? PC->GetWorld() : nullptr;
			const AOsdsGameMode* Mode = World ? World->GetAuthGameMode<AOsdsGameMode>() : nullptr;
			AOsdsHUD* Hud = PC ? Cast<AOsdsHUD>(PC->GetHUD()) : nullptr;
			if (!PC || !Mode || !Hud) return true;
			switch (Step)
			{
			case 0: // the road is built and the car is on it
				if (Mode->IsDriveReady() && PC->HasVehicle()) Next(10.0);
				break;
			case 1:
				FOsdsDriveHud::SetMapAlways(true, false);
				Labels(true);
				if (AOsdsPlayerCameraManager* Camera = Cast<AOsdsPlayerCameraManager>(PC->PlayerCameraManager))
				{
					Camera->SetView(Pass == 0 ? EOsdsView::Chase : EOsdsView::Driver);
				}
				Hud->ZoomMinimap(-4);
				Zoom = 0;
				Next(3.0);
				break;
			case 2: // one zoom step: the picture
				FScreenshotRequest::RequestScreenshot(FPaths::Combine(Dir, FString::Printf(TEXT("map-%s-%s-zoom%d.png"), *Tag, *ViewName(), Zoom)), true, false);
				Frames = 0;
				FrameSum = 0.0;
				if (TSharedPtr<FOsdsDriveHud> Drive = Hud->GetDriveHud()) Drive->EditMapLabelStats().Reset();
				Next(1.0);
				break;
			case 3: // the frame time with the names on
				FrameSum += DeltaTime;
				if (++Frames >= 90)
				{
					OnMs = FrameSum / Frames * 1000.0;
					Labels(false);
					Frames = 0;
					FrameSum = 0.0;
					Next(0.5);
				}
				break;
			case 4: // and without
				FrameSum += DeltaTime;
				if (++Frames >= 90)
				{
					const double OffMs = FrameSum / Frames * 1000.0;
					Labels(true);
					FString Texts, Road;
					double AvgMs = 0.0, MaxMs = 0.0;
					int32 Count = 0, Candidates = 0;
					if (TSharedPtr<FOsdsDriveHud> Drive = Hud->GetDriveHud())
					{
						const FOsdsDriveHud::FMapLabelStats& Stats = Drive->GetMapLabelStats();
						AvgMs = Stats.AverageMs();
						MaxMs = Stats.MaxMs;
						Count = Stats.Labels;
						Candidates = Stats.Candidates;
						for (const OsdsMapLabels::FPlaced& L : Drive->GetPlacedLabels()) Texts += FString::Printf(TEXT("[%s] "), *L.Text);
						Road = FString::Printf(TEXT("%s|%s"), *Drive->GetRoadHere().Name, *Drive->GetRoadHere().Ref);
					}
					UE_LOG(LogOsdsMapShots, Display, TEXT("MAPSHOT tag=%s view=%s zoom=%d labels=%d candidates=%d label_ms_avg=%.3f label_ms_max=%.3f frame_ms_with=%.2f frame_ms_without=%.2f road=\"%s\" names=%s"),
						*Tag, *ViewName(), Zoom, Count, Candidates, AvgMs, MaxMs, OnMs, OffMs, *Road, *Texts);
					Frames = 0;
					FrameSum = 0.0;
					if (Zoom < 4)
					{
						++Zoom;
						Hud->ZoomMinimap(1);
						Step = 2;
						StepAt = Clock + 2.0;
					}
					else if (Pass == 0)
					{
						Pass = 1;
						Step = 1;
						StepAt = Clock + 1.0;
					}
					else
					{
						Next(0.5);
					}
				}
				break;
			case 5:
				UE_LOG(LogOsdsMapShots, Display, TEXT("MAPSHOTS DONE in %s"), *Dir);
				FPlatformMisc::RequestExit(false);
				return false;
			default: break;
			}
			return true;
		}
	};

	struct FMapShotsStarter
	{
		FMapShotsStarter()
		{
			FCoreDelegates::GetOnPostEngineInit().AddLambda([]()
			{
				FString Dir;
				if (!FParse::Value(FCommandLine::Get(), TEXT("OsdsMapShots="), Dir)) return;
				TSharedRef<FMapShots> Shots = MakeShared<FMapShots>();
				Shots->Dir = FPaths::ConvertRelativePathToFull(Dir);
				Shots->Tag = TEXT("place");
				FParse::Value(FCommandLine::Get(), TEXT("OsdsMapShotsTag="), Shots->Tag);
				FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Shots](float Dt) { return Shots->Tick(Dt); }));
			});
		}
	};
	FMapShotsStarter MapShotsStarter;
}
