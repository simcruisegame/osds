// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsViewCheck.h"
#include "World/OsdsHitch.h"

#include "CollisionQueryParams.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Gameplay/OsdsDriveTest.h"
#include "Gameplay/OsdsGameMode.h"
#include "HAL/FileManager.h"
#include "ImageUtils.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Presentation/OsdsCarPresentationComponent.h"
#include "ProceduralMeshComponent.h"
#include "ShaderCompiler.h"
#include "UnrealClient.h"
#include "World/OsdsBridges.h"
#include "World/OsdsGuardRails.h"
#include "World/OsdsRegionalTerrain.h"
#include "World/OsdsSignals.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTracks.h"
#include "World/OsdsTraffic.h"
#include "World/OsdsTrees.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldTile.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsViewCheck, Log, All);

namespace
{
	constexpr int32 GridX = 48;
	constexpr int32 GridY = 27;
	constexpr double RangeCm = 200000.0;
	/** A ray counts as below the horizon when it points more than about 1 deg down. */
	constexpr double BelowHorizonZ = -0.02;
	/** Wait at most this long (s) for the car, the tiles and the shaders. */
	constexpr double ReadyTimeoutS = 600.0;
	constexpr double ShotTimeoutS = 15.0;

	/** The class of one actor, or Count when it is none of the known kinds. */
	EOsdsViewHit ClassifyActor(const AActor* Actor)
	{
		if (Actor->IsA<AOsdsCarPresentationActor>() || Actor->IsA<AOsdsTrafficCar>()) return EOsdsViewHit::Car;
		if (Actor->IsA<AOsdsRegionalTerrain>()) return EOsdsViewHit::Ground;
		if (Actor->IsA<AOsdsTrees>()) return EOsdsViewHit::Tree;
		if (Actor->IsA<AOsdsBridges>() || Actor->IsA<AOsdsGuardRails>() || Actor->IsA<AOsdsSignals>()) return EOsdsViewHit::Props;
		return EOsdsViewHit::Count;
	}

	EOsdsViewHit Classify(const FHitResult& Hit)
	{
		const AActor* Actor = Hit.GetActor();
		if (!Actor)
		{
			return EOsdsViewHit::Other;
		}
		if (const AOsdsWorldTile* Tile = Cast<AOsdsWorldTile>(Actor))
		{
			const UPrimitiveComponent* Component = Hit.GetComponent();
			if (Component && Component == Tile->Mesh.Get())
			{
				switch (Tile->LayerAtFace(Hit.FaceIndex))
				{
				case EOsdsTileLayer::Terrain: return EOsdsViewHit::Ground;
				case EOsdsTileLayer::Asphalt:
				case EOsdsTileLayer::Concrete: return EOsdsViewHit::Road;
				case EOsdsTileLayer::Building: return EOsdsViewHit::Building;
				case EOsdsTileLayer::Props: return EOsdsViewHit::Props;
				default: return EOsdsViewHit::Other;
				}
			}
			// The tile's palms are instanced components.
			return Component && Component->IsA<UInstancedStaticMeshComponent>() ? EOsdsViewHit::Tree : EOsdsViewHit::Props;
		}
		// A car's parts can be actors attached to the car.
		for (const AActor* Each = Actor; Each; Each = Each->GetAttachParentActor())
		{
			const EOsdsViewHit Kind = ClassifyActor(Each);
			if (Kind != EOsdsViewHit::Count) return Kind;
			if (Each->IsA<AOsdsWorldTile>()) break;
		}
		return EOsdsViewHit::Other;
	}
}

float FOsdsViewStats::WorldPercent() const
{
	return Get(EOsdsViewHit::Road) + Get(EOsdsViewHit::Building) + Get(EOsdsViewHit::Ground)
		+ Get(EOsdsViewHit::Tree) + Get(EOsdsViewHit::Car) + Get(EOsdsViewHit::Props);
}

namespace OsdsViewCheckRules
{
	const TCHAR* Name(EOsdsViewHit Hit)
	{
		switch (Hit)
		{
		case EOsdsViewHit::Road: return TEXT("road");
		case EOsdsViewHit::Building: return TEXT("building");
		case EOsdsViewHit::Ground: return TEXT("ground");
		case EOsdsViewHit::Tree: return TEXT("tree");
		case EOsdsViewHit::Car: return TEXT("car");
		case EOsdsViewHit::Props: return TEXT("props");
		case EOsdsViewHit::Other: return TEXT("other");
		case EOsdsViewHit::Empty: return TEXT("empty");
		default: return TEXT("?");
		}
	}

	FString Judge(const FOsdsViewStats& Stats)
	{
		TArray<FString> Reasons;
		if (Stats.RaysBelowHorizon == 0)
		{
			Reasons.Add(TEXT("no-rays-below-horizon"));
		}
		else if (Stats.WorldPercent() < MinWorldPercent)
		{
			Reasons.Add(FString::Printf(TEXT("world-%.0f%%-below-%.0f%%"), Stats.WorldPercent(), MinWorldPercent));
		}
		if (Stats.bPlaceHasRoads && (Stats.NearestRoadM < 0.f || Stats.NearestRoadM > MaxRoadDistanceM))
		{
			Reasons.Add(FString::Printf(TEXT("no-road-within-%.0fm"), MaxRoadDistanceM));
		}
		if (Stats.bPlaceHasBuildings && Stats.BuildingCells == 0)
		{
			Reasons.Add(TEXT("no-building-in-view"));
		}
		if (!Stats.bHasImage)
		{
			Reasons.Add(TEXT("no-screenshot"));
		}
		else if (Stats.Edges < MinEdges)
		{
			Reasons.Add(FString::Printf(TEXT("flat-image-edges-%.2f-below-%.2f"), Stats.Edges, MinEdges));
		}
		return FString::Join(Reasons, TEXT(","));
	}

	void MeasureImage(int32 Width, int32 Height, const TArray<FColor>& Pixels, FOsdsViewStats& Stats)
	{
		Stats.bHasImage = false;
		if (Width < 2 || Height < 2 || Pixels.Num() < Width * Height)
		{
			return;
		}
		const int32 Y0 = FMath::FloorToInt32(Height * 0.4f);
		const int32 Rows = Height - Y0;
		TArray<float> Luma;
		Luma.SetNumUninitialized(Width * Rows);
		constexpr int32 HueBinCount = 36;
		int32 Hues[HueBinCount] = {};
		double Sum = 0.0;
		for (int32 Y = 0; Y < Rows; ++Y)
		{
			for (int32 X = 0; X < Width; ++X)
			{
				const FColor& C = Pixels[(Y0 + Y) * Width + X];
				const float L = 0.2126f * C.R + 0.7152f * C.G + 0.0722f * C.B;
				Luma[Y * Width + X] = L;
				Sum += L;
				const int32 Max = FMath::Max3(C.R, C.G, C.B);
				const int32 Min = FMath::Min3(C.R, C.G, C.B);
				// Coloured pixels only: grey, black and white have no hue.
				if (Max > 38 && (Max - Min) > 0.2f * Max)
				{
					const float D = static_cast<float>(Max - Min);
					float Hue = 0.f;
					if (Max == C.R) Hue = 60.f * FMath::Fmod((C.G - C.B) / D + 6.f, 6.f);
					else if (Max == C.G) Hue = 60.f * ((C.B - C.R) / D + 2.f);
					else Hue = 60.f * ((C.R - C.G) / D + 4.f);
					++Hues[FMath::Clamp(FMath::FloorToInt32(Hue / 10.f), 0, HueBinCount - 1)];
				}
			}
		}
		const double Count = static_cast<double>(Width) * Rows;
		const double Mean = Sum / Count;
		double Var = 0.0;
		double Gradient = 0.0;
		int64 GradientCount = 0;
		for (int32 Y = 0; Y < Rows; ++Y)
		{
			for (int32 X = 0; X < Width; ++X)
			{
				const float L = Luma[Y * Width + X];
				Var += FMath::Square(L - Mean);
				if (X + 1 < Width && Y + 1 < Rows)
				{
					Gradient += FMath::Abs(Luma[Y * Width + X + 1] - L) + FMath::Abs(Luma[(Y + 1) * Width + X] - L);
					++GradientCount;
				}
			}
		}
		Stats.LumaStdDev = static_cast<float>(FMath::Sqrt(Var / Count));
		Stats.Edges = GradientCount > 0 ? static_cast<float>(Gradient / GradientCount) : 0.f;
		Stats.HueBins = 0;
		for (int32 Bin = 0; Bin < HueBinCount; ++Bin)
		{
			Stats.HueBins += Hues[Bin] > Count * 0.005 ? 1 : 0;
		}
		Stats.bHasImage = true;
	}

	FString Slug(const FString& Title)
	{
		FString Out;
		bool bDash = false;
		for (const TCHAR Ch : Title.ToLower())
		{
			if (FChar::IsAlnum(Ch) && Ch < 128)
			{
				if (bDash && !Out.IsEmpty()) Out.AppendChar(TEXT('-'));
				Out.AppendChar(Ch);
				bDash = false;
			}
			else
			{
				bDash = true;
			}
		}
		Out.LeftInline(48);
		return Out.IsEmpty() ? FString(TEXT("place")) : Out;
	}
}

AOsdsViewCheck::AOsdsViewCheck()
{
	PrimaryActorTick.bCanEverTick = true;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

bool AOsdsViewCheck::IsRequested(const TCHAR* CommandLine)
{
	float Ignored = 0.f;
	return FParse::Param(CommandLine, TEXT("OsdsViewCheck")) || FParse::Value(CommandLine, TEXT("OsdsViewCheck="), Ignored);
}

void AOsdsViewCheck::BeginPlay()
{
	Super::BeginPlay();
	const TCHAR* Cmd = FCommandLine::Get();
	FParse::Value(Cmd, TEXT("OsdsViewCheck="), DelaySeconds);
	DelaySeconds = FMath::Max(0.f, DelaySeconds);
	bWantPad = FParse::Param(Cmd, TEXT("OsdsDriveTestPad"));
	bQuit = FParse::Param(Cmd, TEXT("OsdsViewCheckQuit"));
	Started = FPlatformTime::Seconds();
	StageStarted = Started;
	UE_LOG(LogOsdsViewCheck, Display, TEXT("View check: %.0f s after the car is placed and the tiles are built%s"),
		DelaySeconds, bWantPad ? TEXT(" (on the drive robot's test pad)") : TEXT(""));
}

void AOsdsViewCheck::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (ShotHandle.IsValid())
	{
		UGameViewportClient::OnScreenshotCaptured().Remove(ShotHandle);
		ShotHandle.Reset();
	}
	Super::EndPlay(EndPlayReason);
}

void AOsdsViewCheck::Tick(float DeltaSeconds)
{
	OSDS_HITCH_SCOPE("tick: view check (tests only)");
	Super::Tick(DeltaSeconds);
	const double Now = FPlatformTime::Seconds();
	APlayerController* Player = UGameplayStatics::GetPlayerController(this, 0);
	const APawn* Pawn = Player ? Player->GetPawn() : nullptr;
	const AOsdsGameMode* Mode = GetWorld()->GetAuthGameMode<AOsdsGameMode>();
	const AOsdsWorldStreamer* Stream = Mode ? Mode->GetStreamer() : nullptr;
	const bool bShadersBusy = GShaderCompilingManager && GShaderCompilingManager->GetNumRemainingJobs() > 0;
	const bool bTiles = !Stream || (Pawn && Stream->AreTilesReadyAround(Pawn->GetActorLocation(), 1));
	const bool bPlaced = Pawn && (Mode ? Mode->IsDriveReady() : true);
	const bool bReady = bPlaced && bTiles && !bShadersBusy && (!bWantPad || OsdsTestPad::Find(GetWorld()));

	switch (Stage)
	{
	case EStage::WaitReady:
		if (bReady || Now - Started > ReadyTimeoutS)
		{
			if (!bReady)
			{
				UE_LOG(LogOsdsViewCheck, Warning, TEXT("View check: not ready after %.0f s; looking anyway"), ReadyTimeoutS);
			}
			Stage = EStage::Delay;
			StageStarted = Now;
		}
		break;
	case EStage::Delay:
		// A tile build or a shader compile restarts the wait (unless it waited too long already).
		if (!bReady && Now - Started < ReadyTimeoutS)
		{
			StageStarted = Now;
			break;
		}
		if (Now - StageStarted >= DelaySeconds && Player)
		{
			LastWorkFrame = GFrameCounter;
			TraceView(Player);
			PlaceTitle = Mode ? Mode->GetPlace().Title : FString();
			const FString Dir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("ViewCheck")));
			IFileManager::Get().MakeDirectory(*Dir, true);
			ShotFile = FPaths::Combine(Dir, FString::Printf(TEXT("%s-%s.png"), *OsdsViewCheckRules::Slug(PlaceTitle),
				*FDateTime::Now().ToString(TEXT("%Y%m%d-%H%M%S"))));
			// With the delegate bound, the engine hands over the pixels and saves nothing itself.
			ShotHandle = UGameViewportClient::OnScreenshotCaptured().AddUObject(this, &AOsdsViewCheck::OnScreenshot);
			// Read the viewport directly. A partially offscreen Slate window can give D3D12 a negative source rect.
			FScreenshotRequest::RequestScreenshot(ShotFile, false, false);
			Stage = EStage::WaitShot;
			StageStarted = Now;
		}
		break;
	case EStage::WaitShot:
		LastWorkFrame = GFrameCounter;
		if (bShotDone || Now - StageStarted > ShotTimeoutS)
		{
			Report();
			Stage = EStage::Done;
			if (bQuit)
			{
				if (Player)
				{
					Player->ConsoleCommand(TEXT("quit"));
				}
				else
				{
					FPlatformMisc::RequestExit(false);
				}
			}
		}
		break;
	default:
		break;
	}
}

void AOsdsViewCheck::TraceView(APlayerController* Player)
{
	Stats = FOsdsViewStats();
	int32 SizeX = 0, SizeY = 0;
	Player->GetViewportSize(SizeX, SizeY);
	if (SizeX <= 0 || SizeY <= 0)
	{
		SizeX = 1280;
		SizeY = 720;
	}
	const APawn* Pawn = Player->GetPawn();
	FCollisionQueryParams Params(SCENE_QUERY_STAT(OsdsViewCheck), true);
	Params.bReturnFaceIndex = true;
	if (Pawn)
	{
		Params.AddIgnoredActor(Pawn);
		TArray<AActor*> Attached;
		Pawn->GetAttachedActors(Attached, true, true);
		Params.AddIgnoredActors(Attached);
	}
	const FVector CarCm = Pawn ? Pawn->GetActorLocation() : Player->PlayerCameraManager->GetCameraLocation();
	int32 Counts[static_cast<int32>(EOsdsViewHit::Count)] = {};
	TSet<FIntVector> BuildingCells;
	float NearestRoadCm = TNumericLimits<float>::Max();
	for (int32 J = 0; J < GridY; ++J)
	{
		for (int32 I = 0; I < GridX; ++I)
		{
			const FVector2D Screen((I + 0.5) / GridX * SizeX, (J + 0.5) / GridY * SizeY);
			FVector Origin, Direction;
			if (!UGameplayStatics::DeprojectScreenToWorld(Player, Screen, Origin, Direction))
			{
				continue;
			}
			FHitResult Hit;
			const bool bHit = GetWorld()->LineTraceSingleByChannel(Hit, Origin, Origin + Direction * RangeCm, ECC_Visibility, Params);
			const EOsdsViewHit Kind = bHit ? Classify(Hit) : EOsdsViewHit::Empty;
			if (Direction.Z < BelowHorizonZ)
			{
				++Stats.RaysBelowHorizon;
				++Counts[static_cast<int32>(Kind)];
			}
			if (Kind == EOsdsViewHit::Road)
			{
				NearestRoadCm = FMath::Min(NearestRoadCm, static_cast<float>(FVector::Dist(Hit.ImpactPoint, CarCm)));
			}
			else if (Kind == EOsdsViewHit::Building)
			{
				BuildingCells.Add(FIntVector(FMath::FloorToInt32(Hit.ImpactPoint.X / 1000.0), FMath::FloorToInt32(Hit.ImpactPoint.Y / 1000.0),
					FMath::FloorToInt32(Hit.ImpactPoint.Z / 1000.0)));
			}
		}
	}
	for (int32 K = 0; K < static_cast<int32>(EOsdsViewHit::Count); ++K)
	{
		Stats.Percent[K] = Stats.RaysBelowHorizon > 0 ? 100.f * Counts[K] / Stats.RaysBelowHorizon : 0.f;
	}
	Stats.NearestRoadM = NearestRoadCm < TNumericLimits<float>::Max() ? NearestRoadCm / 100.f : -1.f;
	Stats.BuildingCells = BuildingCells.Num();

	// What the map holds round the car: a place without roads or buildings is not judged on them.
	const AOsdsGameMode* Mode = GetWorld()->GetAuthGameMode<AOsdsGameMode>();
	if (const AOsdsWorldStreamer* Stream = Mode ? Mode->GetStreamer() : nullptr)
	{
		const FIntPoint Here = Stream->GetFrame().TileAtWorldCm(CarCm);
		for (int32 DX = -1; DX <= 1; ++DX)
		{
			for (int32 DY = -1; DY <= 1; ++DY)
			{
				const AOsdsWorldTile* Tile = Stream->GetTile(Here + FIntPoint(DX, DY));
				const FOsdsTileBuild* Build = Tile ? Tile->GetBuild() : nullptr;
				if (!Build) continue;
				Stats.bPlaceHasRoads |= Build->Roads.Ribbons.Num() > 0;
				Stats.PlaceBuildings += Build->Buildings;
			}
		}
		FString TrackId;
		const FOsdsTrack* Track = FParse::Value(FCommandLine::Get(), TEXT("OsdsTrack="), TrackId) ? OsdsTracks::Find(TrackId) : nullptr;
		// The bank and catch fence can fill an oval driver's view even when the surrounding Tiles have buildings.
		const bool bOvalView = Track && Track->Kind == EOsdsTrackKind::Oval;
		Stats.bPlaceHasBuildings = !bOvalView && Stats.PlaceBuildings >= OsdsViewCheckRules::MinPlaceBuildings;
	}
}

void AOsdsViewCheck::OnScreenshot(int32 Width, int32 Height, const TArray<FColor>& Pixels)
{
	if (ShotHandle.IsValid())
	{
		UGameViewportClient::OnScreenshotCaptured().Remove(ShotHandle);
		ShotHandle.Reset();
	}
	OsdsViewCheckRules::MeasureImage(Width, Height, Pixels, Stats);
	TArray64<uint8> Png;
	FImageUtils::PNGCompressImageArray(Width, Height, TArrayView64<const FColor>(Pixels.GetData(), Pixels.Num()), Png);
	if (Png.IsEmpty() || !FFileHelper::SaveArrayToFile(Png, *ShotFile))
	{
		UE_LOG(LogOsdsViewCheck, Warning, TEXT("View check: could not save %s"), *ShotFile);
	}
	bShotDone = true;
}

void AOsdsViewCheck::Report()
{
	using namespace OsdsViewCheckRules;
	Reasons = Judge(Stats);
	const bool bPass = Reasons.IsEmpty();
	bPassed = bPass;
	FString Classes;
	FString JsonClasses;
	for (int32 K = 0; K < static_cast<int32>(EOsdsViewHit::Count); ++K)
	{
		const TCHAR* N = Name(static_cast<EOsdsViewHit>(K));
		Classes += FString::Printf(TEXT(" %s=%.0f%%"), N, Stats.Percent[K]);
		JsonClasses += FString::Printf(TEXT("%s\"%s\": %.1f"), K > 0 ? TEXT(", ") : TEXT(""), N, Stats.Percent[K]);
	}
	const FString Shot = Stats.bHasImage ? ShotFile : FString(TEXT("none"));
	UE_LOG(LogOsdsViewCheck, Display,
		TEXT("VIEWCHECK %s place=\"%s\"%s world=%.0f%% road_near=%.0fm building_cells=%d edges=%.2f lumsd=%.1f hues=%d shot=%s reason=%s"),
		bPass ? TEXT("PASS") : TEXT("FAIL"), *PlaceTitle, *Classes, Stats.WorldPercent(), Stats.NearestRoadM, Stats.BuildingCells,
		Stats.Edges, Stats.LumaStdDev, Stats.HueBins, *Shot, bPass ? TEXT("ok") : *Reasons);

	const FString JsonFile = FPaths::ChangeExtension(ShotFile, TEXT("json"));
	const FString Json = FString::Printf(
		TEXT("{\n  \"result\": \"%s\",\n  \"place\": \"%s\",\n  \"test_pad\": %s,\n  \"rays_below_horizon\": %d,\n  \"percent\": {%s},\n")
		TEXT("  \"world_percent\": %.1f,\n  \"nearest_road_m\": %.1f,\n  \"building_cells\": %d,\n  \"place_has_roads\": %s,\n  \"place_has_buildings\": %s,\n  \"place_buildings\": %d,\n")
		TEXT("  \"edges\": %.3f,\n  \"luma_sd\": %.2f,\n  \"hue_bins\": %d,\n  \"screenshot\": \"%s\",\n  \"reason\": \"%s\",\n")
		TEXT("  \"thresholds\": {\"min_world_percent\": %.0f, \"max_road_distance_m\": %.0f, \"min_edges\": %.2f}\n}\n"),
		bPass ? TEXT("PASS") : TEXT("FAIL"), *PlaceTitle.ReplaceCharWithEscapedChar(), bWantPad ? TEXT("true") : TEXT("false"), Stats.RaysBelowHorizon, *JsonClasses,
		Stats.WorldPercent(), Stats.NearestRoadM, Stats.BuildingCells, Stats.bPlaceHasRoads ? TEXT("true") : TEXT("false"),
		Stats.bPlaceHasBuildings ? TEXT("true") : TEXT("false"), Stats.PlaceBuildings, Stats.Edges, Stats.LumaStdDev, Stats.HueBins,
		*Shot.Replace(TEXT("\\"), TEXT("/")), bPass ? TEXT("ok") : *Reasons, MinWorldPercent, MaxRoadDistanceM, MinEdges);
	if (!ShotFile.IsEmpty())
	{
		FFileHelper::SaveStringToFile(Json, *JsonFile, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	}
}
