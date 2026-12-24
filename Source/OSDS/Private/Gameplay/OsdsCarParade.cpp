// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsCarParade.h"

#include "Components/StaticMeshComponent.h"
#include "Containers/Ticker.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "Gameplay/OsdsDriverShaping.h"
#include "Gameplay/OsdsDriveTest.h"
#include "Gameplay/OsdsGameMode.h"
#include "Gameplay/OsdsPlayerCameraManager.h"
#include "Gameplay/OsdsPlayerController.h"
#include "HAL/FileManager.h"
#include "InputCoreTypes.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "OsdsGameInstance.h"
#include "Presentation/OsdsCarPresentationComponent.h"
#include "UnrealClient.h"
#include "Vehicle/OsdsVehicle.h"
#include "World/OsdsWorldStreamer.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsParade, Log, All);

namespace
{
	constexpr double SwitchS = 120.0;	// at most, for the car to load while the present one stands
	constexpr double LoadS = 25.0;	// at most, for the model to show
	constexpr double SeatS = 5.0;	// moving, then the picture from the seat
	constexpr double BehindS = 7.5;	// the picture from behind
	constexpr double DriveS = 8.0;
	constexpr double StopS = 11.0;

	struct FParade
	{
		TWeakObjectPtr<UWorld> World;
		FString Dir;
		TArray<FString> Ids;
		int32 Index = -1;
		double Since = 0.0, WaitMs = 0.0, LongestMs = 0.0, LastTick = 0.0, ShownS = 0.0, TopMph = 0.0, DialMph = 0.0;
		int32 Meshes = 0, Shots = 0;
		bool bShown = false, bSwitched = false;
		/** Every car starts here: found once, and again if the world's origin moves. */
		FVector StartCm = FVector::ZeroVector;
		FRotator StartHeading = FRotator::ZeroRotator;
		TOptional<FIntPoint> StartOrigin;
		/** The road from there, in its lane (world cm), and how far along it the car looks. */
		TArray<FVector2d> Road;
		int32 RoadAt = 0;
		float Stick = 0.f;

		/** Back on the road, facing along it, as the player's reset (R) does. */
		bool PutOnRoad(AOsdsPlayerController& Player, AOsdsGameMode& Mode)
		{
			const AOsdsWorldStreamer* Stream = Mode.GetStreamer();
			if (!Stream || !Player.GetPawn()) return false;
			const FIntPoint Origin = Stream->GetFrame().OriginTile;
			if (!StartOrigin.IsSet() || StartOrigin.GetValue() != Origin)
			{
				if (!Stream->FindRoadPose(FString(), Player.GetPawn()->GetActorLocation(), 900.0, StartCm, StartHeading)) return false;
				StartOrigin = Origin;
				Road.Reset();
				const FVector Way = FRotator(0.0, StartHeading.Yaw, 0.0).Vector();
				for (const FVector2d& P : Stream->RoadAhead(StartCm, FVector2d(Way.X, Way.Y), 400.0, 4.0)) Road.Add(Stream->GetFrame().TileCoordToWorldCm(P));
				UE_LOG(LogOsdsParade, Display, TEXT("PARADE road: %d points ahead"), Road.Num());
			}
			// The road's first points may lie behind the car.
			const FVector Facing = FRotator(0.0, StartHeading.Yaw, 0.0).Vector();
			for (RoadAt = 0; RoadAt + 1 < FMath::Min(Road.Num(), 16); ++RoadAt)
			{
				if ((Road[RoadAt].X - StartCm.X) * Facing.X + (Road[RoadAt].Y - StartCm.Y) * Facing.Y > 0.0) break;
			}
			Stick = 0.f;
			return Mode.PlaceCarAt(&Player, StartCm, StartHeading);
		}

		/** Steers to the lane ahead (pure pursuit, as the drive robot); returns the speed the curve allows (mph). */
		double Steer(AOsdsPlayerController& Player, float DeltaS)
		{
			const APawn* Pawn = Player.GetPawn();
			const IOsdsVehicleControl* Control = Cast<IOsdsVehicleControl>(Pawn);
			if (!Control || Road.Num() < 2) return 0.0; // no road: stand
			const double Speed = Player.GetTelemetry().BodyVelocityMps.X;
			const double LookM = FMath::Clamp(6.0 + 0.8 * FMath::Max(Speed, 0.0), 8.0, 30.0);
			const FVector2d Car(Pawn->GetActorLocation().X, Pawn->GetActorLocation().Y);
			while (RoadAt + 1 < Road.Num() && FVector2d::Distance(Road[RoadAt], Car) < LookM * 100.0) ++RoadAt;
			const FVector2d Forward = FVector2d(Pawn->GetActorForwardVector().X, Pawn->GetActorForwardVector().Y).GetSafeNormal();
			const FVector2d To = Road[RoadAt] - Car;
			const double Alpha = FMath::Atan2(Forward.X * To.Y - Forward.Y * To.X, FVector2d::DotProduct(Forward, To));
			const double Curvature = 2.0 * FMath::Sin(Alpha) / LookM;
			const FOsdsVehicleSetup Setup = Control->GetVehicleSetup();
			const double WheelRad = FMath::Atan(Curvature * Setup.WheelbaseM);
			const double Range = FMath::Abs(WheelRad >= 0.0 ? Player.GetShaper().GetRangeRightRad() : Player.GetShaper().GetRangeLeftRad());
			const double Command = FMath::Clamp(WheelRad / FMath::Max(Range > 0.01 ? Range : Setup.ParkingRackAngleRad, 0.05), -1.0, 1.0);
			const float Want = static_cast<float>(OsdsShaping::PadStickForCommand(Setup, Command, Speed));
			const float Step = 4.f * FMath::Max(DeltaS, 0.f);
			Stick += FMath::Clamp(Want - Stick, -Step, Step);
			Player.InjectAxis(EKeys::Gamepad_LeftX, Stick);
			// The road's end is where it stops; else 3 m/s2 sideways at most (estimate: an easy driver).
			if (RoadAt + 1 >= Road.Num()) return 0.0;
			return FMath::Min(32.0, FMath::Sqrt(3.0 / FMath::Max(FMath::Abs(Curvature), 1e-3)) * 2.23694);
		}

		static int32 CountMeshes(const AOsdsVehicle* Car)
		{
			TArray<USceneComponent*> Parts;
			if (Car && Car->GetCarModel()) Car->GetCarModel()->GetChildrenComponents(true, Parts);
			int32 N = 0;
			for (const USceneComponent* P : Parts)
			{
				const UStaticMeshComponent* Mesh = Cast<UStaticMeshComponent>(P);
				N += Mesh && Mesh->GetStaticMesh() && Mesh->IsVisible() ? 1 : 0;
			}
			return N;
		}

		void Shot(const TCHAR* What)
		{
			FScreenshotRequest::RequestScreenshot(FPaths::Combine(Dir, FString::Printf(TEXT("%02d-%s-%s.png"), Index, *Ids[Index], What)), true, false);
			++Shots;
		}

		bool Tick(float DeltaS)
		{
			UWorld* W = World.Get();
			AOsdsPlayerController* Player = W ? Cast<AOsdsPlayerController>(UGameplayStatics::GetPlayerController(W, 0)) : nullptr;
			AOsdsGameMode* Mode = W ? W->GetAuthGameMode<AOsdsGameMode>() : nullptr;
			if (!Player || !Mode) return W != nullptr;
			const double Now = FPlatformTime::Seconds();
			AOsdsPlayerCameraManager* Camera = Cast<AOsdsPlayerCameraManager>(Player->PlayerCameraManager);
			if (Index < 0)
			{
				if (!Player->GetPawn() || !Mode->IsDriveReady() || !OsdsDriveRobot::IsReadyToDrive(W, Player->GetPawn())) return true;
				if (const UOsdsGameInstance* Instance = W->GetGameInstance<UOsdsGameInstance>()) Ids = Instance->GetAvailableCarIds();
				return Next(*Player, *Mode, Now);
			}
			const double FrameMs = (Now - LastTick) * 1000.0;
			LastTick = Now;
			// The frames from the pick to one second after the new car shows.
			if (!bShown || Now - Since < 1.0) LongestMs = FMath::Max(LongestMs, FrameMs);
			if (!bSwitched)
			{
				if (!Player->GetCarLoading().IsEmpty() && Now - Since < SwitchS) return true;
				bSwitched = true;
				WaitMs = (Now - Since) * 1000.0;
				Since = Now;
				if (Mode->GetCarId() != Ids[Index]) UE_LOG(LogOsdsParade, Warning, TEXT("PARADE %s did not load"), *Ids[Index]);
			}
			AOsdsVehicle* Car = Cast<AOsdsVehicle>(Player->GetPawn());
			if (!bShown)
			{
				Meshes = CountMeshes(Car);
				if (Meshes == 0 && Now - Since < LoadS) return true;
				bShown = true;
				ShownS = Now - Since;
				Since = Now;
				if (Camera) Camera->SetView(static_cast<EOsdsView>(0));
				if (!PutOnRoad(*Player, *Mode)) UE_LOG(LogOsdsParade, Warning, TEXT("PARADE %s: no road to stand on"), *Ids[Index]);
			}
			const double T = Now - Since;
			const double Mph = Player->GetTelemetry().BodyVelocityMps.X * 2.23694;
			TopMph = FMath::Max(TopMph, Mph);
			const double RoadMph = Steer(*Player, DeltaS);
			const bool bDrive = T < DriveS && RoadMph > 1.0 && Mph < RoadMph + 5.0;
			Player->InjectAxis(EKeys::Gamepad_RightTriggerAxis, bDrive ? static_cast<float>(FMath::Clamp(0.1 * (RoadMph - Mph), 0.0, 0.8)) : 0.f);
			Player->InjectAxis(EKeys::Gamepad_LeftTriggerAxis, bDrive ? 0.f : 0.8f);
			if (Shots == 0 && T > SeatS)
			{
				const double Dial = Car && Car->GetCarModel() ? Car->GetCarModel()->GetDialValue(TEXT("speed_mph")) : NAN;
				DialMph = FMath::IsFinite(Dial) ? Dial : -1.0;
				Shot(TEXT("seat"));
			}
			else if (Shots == 1 && T > SeatS + 0.6)
			{
				if (Camera) Camera->SetView(static_cast<EOsdsView>(3));
				++Shots;
			}
			else if (Shots == 2 && T > BehindS) Shot(TEXT("behind"));
			if (T < StopS) return true;
			UE_LOG(LogOsdsParade, Display, TEXT("PARADE %s %s wait_ms=%.0f longest_frame_ms=%.0f shown_s=%.1f meshes=%d top_mph=%.0f dial_mph=%.0f"),
				Meshes > 3 && TopMph > 10.0 && Mode->GetCarId() == Ids[Index] ? TEXT("OK") : TEXT("BAD"), *Ids[Index], WaitMs, LongestMs, ShownS, Meshes, TopMph, DialMph);
			return Next(*Player, *Mode, Now);
		}

		bool Next(AOsdsPlayerController& Player, AOsdsGameMode& Mode, double Now)
		{
			if (++Index >= Ids.Num())
			{
				Player.InjectAxis(EKeys::Gamepad_LeftTriggerAxis, 0.f);
				UE_LOG(LogOsdsParade, Display, TEXT("PARADE DONE %d cars"), Ids.Num());
				Player.ConsoleCommand(TEXT("quit"));
				return false;
			}
			Player.InjectAxis(EKeys::Gamepad_LeftTriggerAxis, 0.f);
			Player.InjectAxis(EKeys::Gamepad_LeftX, 0.f);
			// The same way as a pick in the car list, but not remembered. The car already driven stays.
			Player.CloseOverlays();
			Player.SwitchCar(Ids[Index], false);
			Since = LastTick = Now;
			LongestMs = 0.0;
			bSwitched = false;
			TopMph = 0.0;
			Shots = 0;
			bShown = false;
			return true;
		}
	};
}

void OsdsCarParade::StartIfAsked(UWorld* World)
{
	const TCHAR* Cmd = FCommandLine::Get();
	FString Dir;
	if (!World || (!FParse::Value(Cmd, TEXT("OsdsCarParade="), Dir) && !FParse::Param(Cmd, TEXT("OsdsCarParade")))) return;
	TSharedRef<FParade> Parade = MakeShared<FParade>();
	Parade->World = World;
	Parade->Dir = FPaths::ConvertRelativePathToFull(Dir.IsEmpty() ? FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Review"), TEXT("parade")) : Dir);
	IFileManager::Get().MakeDirectory(*Parade->Dir, true);
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Parade](float Dt) { return Parade->Tick(Dt); }));
	UE_LOG(LogOsdsParade, Display, TEXT("Car parade -> %s"), *Parade->Dir);
}
