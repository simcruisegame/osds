// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsWorldStreamer.h"
#include "World/OsdsBrush.h"
#include "HAL/PlatformMemory.h"
#include "World/OsdsHitch.h"
#include "World/OsdsStreetProps.h"
#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/CollisionProfile.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "HAL/IConsoleManager.h"

#include "Live/OsdsAerialEye.h"
#include "Live/OsdsNeuralDetail.h"
#include "Live/OsdsSavedPlaces.h"
#include "World/OsdsTraffic.h"
#include "World/OsdsTracks.h"
#include "World/OsdsStartPick.h"
#include "Misc/App.h"

#include "Async/Async.h"
#include "Atlas/OsdsAtlasClient.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/SpotLightComponent.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsEnvironmentSubsystem.h"
#include "Environment/OsdsHaze.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "IImageWrapperModule.h"
#include "Modules/ModuleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/Paths.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsRoadMemory.h"
#include "World/OsdsGroundSkin.h"
#include "World/OsdsTileData.h"
#include "World/OsdsWorldResources.h"
#include "World/OsdsWorldTile.h"
#include "World/OsdsGroundLots.h"
#include "World/OsdsGroundUpscale.h"
#include "World/OsdsStatePhotos.h"
#include "World/OsdsSavedTiles.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsWorld, Log, All);

// The ground draws each tile's own zoom-16 photograph (1024 px, about 0.5 m a pixel, USGS public
// domain, the helper's aerial16 command) instead of a quarter of the zoom-14 one (about 2 m a pixel).
// 1024 px with mips is 5.6 MB of video memory a tile (estimate from the size). 0 off.
static TAutoConsoleVariable<int32> CVarKeepTiles(TEXT("osds.World.KeepTiles"), -1,
	TEXT("Finished map tiles kept after the car leaves them: -1 (default) by the PC's memory (4, 12 or 24), 0 none. Read at the start of a place."));
static TAutoConsoleVariable<float> CVarStartInstallMs(TEXT("osds.Start.InstallMs"), 20.f,
	TEXT("Milliseconds a frame for putting finished tiles in while the loading screen is up, their props in parts (estimate: 20). 0: as in 4.3, 6 ms and each tile's props all at once."));
static TAutoConsoleVariable<int32> CVarRoadAhead(TEXT("osds.World.RoadAhead"), 1,
	TEXT("1: map tiles are built first along the road the car is on, round its bends, and one that failed there is asked for again every 15 s; 0: along a straight line from the car, a failed one after 15, 30, 60 s and so on."));
static TAutoConsoleVariable<int32> CVarPhoto16(TEXT("osds.World.Photo16"), 1,
	TEXT("1: the ground uses each tile's zoom-16 aerial photograph (about 0.5 m a pixel) where the helper has it. 0: the zoom-14 one."));

// 2048 px with mips is 22 MB of video memory a tile (estimate from the size) against 5.6 MB.
static TAutoConsoleVariable<int32> CVarRoofPhoto(TEXT("osds.World.RoofPhoto"), 1,
	TEXT("1: roof colours are read from the sharp source photograph when it is here as a tile is built; 0: from the blurred one, as in 4.2. Tiles built after the change."));
static TAutoConsoleVariable<int32> CVarPhoto16Sharp(TEXT("osds.World.Photo16Sharp"), 1,
	TEXT("1: the AI detail engine sharpens each tile's zoom-16 photograph to 2048 px, once per place, in the background. 0: as fetched."));

static TAutoConsoleVariable<int32> CVarBuildingFacts(
	TEXT("osds.World.BuildingFacts"), 1,
	TEXT("1 (default): each tile's buildings take measured heights, use, storeys and mapped finishes from the helper (Overture, USACE NSI), and the tile gains the buildings OpenStreetMap lacks (Microsoft ML outlines via Overture); 0: the tile's rows only."));

/** Read by the loading screen too (OsdsLoadingScreen::IsOn). */
static TAutoConsoleVariable<int32> CVarLoadingLook(TEXT("osds.Loading.Look"), 1,
	TEXT("1: the loading screen of 4.4: the place's name, six steps counted from what the workers have really done, a map of the roads as they come in, and driving tips. 0: the bar of 4.3."));

/**
 * -OsdsSlowPicturesMs=5000: a test's slow picture server. Every zoom-14 and zoom-16 photograph a tile takes from the helper or
 * its cache comes that much later. Bundled photographs, the sharp ones (OsdsGroundSkin) and the road's history are not held.
 */
namespace OsdsSlowPictures
{
	static int32 HeldMs()
	{
		static const int32 Ms = []()
		{
			int32 Asked = 0;
			FParse::Value(FCommandLine::Get(), TEXT("OsdsSlowPicturesMs="), Asked);
			return FMath::Clamp(Asked, 0, 60000);
		}();
		return Ms;
	}
	/** On the tile's worker; ends early when the world closes. */
	static void Hold(const std::atomic<bool>& bClosed)
	{
		if (HeldMs() == 0) return;
		const double Until = FPlatformTime::Seconds() + HeldMs() / 1000.0;
		while (!bClosed && FPlatformTime::Seconds() < Until) FPlatformProcess::Sleep(0.02f);
	}
}

namespace OsdsNightLamps
{
	static bool WantShadows()
	{
		static const IConsoleVariable* Mega = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Look.MegaLights"));
		static const IConsoleVariable* Rays = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Lumen.HardwareRayTracing"));
		return Mega && Mega->GetInt() != 0 && Rays && Rays->GetInt() != 0;
	}
}

AOsdsWorldStreamer::AOsdsWorldStreamer()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PrePhysics;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

void AOsdsWorldStreamer::BeginPlay()
{
	Super::BeginPlay();
	// -OsdsScanView writes PNGs from the tile workers: load the image module here, on the game thread.
	if (FParse::Param(FCommandLine::Get(), TEXT("OsdsScanView"))) FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
	{
		FString Fail;
		// The whole list up to the next space: Windows drops the quotes, and the default parse stops at the first comma.
		if (FParse::Value(FCommandLine::Get(), TEXT("OsdsFailTiles="), Fail, false))
		{
			TArray<FString> Parts;
			Fail.ParseIntoArray(Parts, TEXT(","));
			for (const FString& P : Parts)
			{
				FString X, Y;
				if (P.TrimQuotes().Split(TEXT("_"), &X, &Y))
				{
					ForcedFailures.Add(FIntPoint(FCString::Atoi(*X), FCString::Atoi(*Y)));
					UE_LOG(LogOsdsWorld, Display, TEXT("Forced tile failure: %s_%s (-OsdsFailTiles)"), *X, *Y);
				}
			}
			UE_LOG(LogOsdsWorld, Display, TEXT("Forced tile failures: %d (-OsdsFailTiles)"), ForcedFailures.Num());
		}
	}
	UE_CLOG(OsdsSlowPictures::HeldMs() > 0, LogOsdsWorld, Display, TEXT("Picture answers held back %d ms each (-OsdsSlowPicturesMs)"), OsdsSlowPictures::HeldMs());
	Resources = NewObject<UOsdsWorldResources>(this);
	{
		OSDS_HITCH_SCOPE("world materials");
		Resources->Initialise();
	}
	// Street furniture models (hydrants, benches, bins, bollards, mailboxes): loaded and checked
	// here, on the game thread, before the first tile is built on a worker.
	if (FApp::CanEverRender())
	{
		OSDS_HITCH_SCOPE("street furniture models");
		OsdsStreetProps::Warm();
	}
	FOsdsAtlasConfig Config = FOsdsAtlasConfig::ResolveDefault();
	Config.MaxConcurrent = FMath::Max(1, MaxConcurrentBuilds);
	Atlas = MakeShared<FOsdsAtlasClient, ESPMode::ThreadSafe>(Config);
	OsdsSavedTiles::Start();
	Inbox = MakeShared<FInbox, ESPMode::ThreadSafe>();
	// Moving traffic: scenery and obstacles, so drawn runs only (headless checks keep the roads empty).
	// Out of the game for now: no traffic actor, no traffic cars, no cost per frame.
	if (AOsdsTraffic::IsEnabled() && FApp::CanEverRender() && GetWorld())
	{
		FActorSpawnParameters Params;
		Params.ObjectFlags |= RF_Transient;
		Traffic = GetWorld()->SpawnActor<AOsdsTraffic>(Params);
		if (Traffic) Traffic->Streamer = this;
	}
	UE_LOG(LogOsdsWorld, Display, TEXT("World streamer ready; helper: %s; cache: %s"),
		Config.IsConfigured() ? *Config.Executable : TEXT("(none: bundled tiles only)"), *Config.CacheDir);
}

void AOsdsWorldStreamer::EndPlay(const EEndPlayReason::Type Reason)
{
	if (Inbox.IsValid())
	{
		Inbox->bClosed = true;
	}
	if (Atlas.IsValid())
	{
		Atlas->CancelAll();
	}
	Super::EndPlay(Reason);
}

void AOsdsWorldStreamer::StartAt(double LonDeg, double LatDeg, const FString& InTitle)
{
	OSDS_HITCH_SCOPE("last place cleared away");
	for (auto& Pair : Tiles) if (Pair.Value) Pair.Value->Destroy();
	Tiles.Reset();
	OsdsStatePhotos::Leave();
	PhotosWay = StartHeading = FVector2d::ZeroVector;
	PhotosWantedAt = 0.0;
	RoadAskedAt = 0.0;
	for (auto& Pair : FallbackGround) if (Pair.Value) Pair.Value->DestroyComponent();
	FallbackGround.Reset();
	LaunchedAt.Reset();
	if (Atlas.IsValid()) Atlas->CancelAll();
	Frame = FOsdsWorldFrame::ForPlace(LonDeg, LatDeg);
	// One tile size for a whole town, and a track's own wherever at the track the drive starts: finished tiles are kept
	// on the disk in the size they were built in (OsdsSavedTiles).
	const FOsdsTrack* AtTrack = OsdsTracks::Near(LonDeg, LatDeg);
	Frame.TileSizeM = AtTrack ? OsdsGeo::TileSizeMetres(AtTrack->StartLat) : OsdsGeo::DriveTileSizeMetres(LatDeg);
	Title = InTitle;
	Manager.RingRadius = RingRadius;
	Manager.MaxInFlight = FMath::Max(1, MaxConcurrentBuilds);
	// More memory, more road remembered (estimates; osds.World.KeepTiles sets it by hand).
	const int32 AskedKeep = CVarKeepTiles.GetValueOnGameThread();
	const uint32 RamGB = FPlatformMemory::GetConstants().TotalPhysicalGB;
	Manager.KeepTiles = AskedKeep >= 0 ? AskedKeep : RamGB >= 30 ? 24 : RamGB >= 15 ? 12 : 4;
	// The helper runs as many tiles at once as the manager may start (the road ahead's extra slot too).
	if (Atlas.IsValid()) Atlas->SetMaxConcurrent(Manager.MaxJobs());
	Manager.Reset();
	HeldTrackId.Reset();
	bStartPending = true; // until the car or the jet is placed (SetStartBoost(false))
	TilesFailed = 0;
	StartBook = CVarLoadingLook.GetValueOnGameThread() != 0 ? OsdsStartProgress::FBookPtr(MakeShared<OsdsStartProgress::FBook, ESPMode::ThreadSafe>()) : nullptr;
	// Cars of the last place drive on its roads: they go with it.
	if (Traffic) Traffic->ClearCars();
	FocusCm = Frame.LonLatToWorldCm(LonDeg, LatDeg);
	FocusVelocity = FVector::ZeroVector;
	bHasFocus = true;
	bStarted = true;
	UE_LOG(LogOsdsWorld, Display, TEXT("Drive at %s (%.5f, %.5f): origin tile %s, tile %.2f m, generation %u"),
		*Title, LatDeg, LonDeg, *OsdsTileName(Frame.OriginTile), Frame.TileSizeM, Manager.GetGeneration());
}

void AOsdsWorldStreamer::SetStartBoost(bool bOn)
{
	// The road faces each build keeps for the start pick (2-3 MB a tile) are not needed once the
	// car stands on the road: freed now, and on every tile installed until the next start.
	bStartPending = bOn;
	if (!bOn)
	{
		for (const TPair<FIntPoint, TObjectPtr<AOsdsWorldTile>>& Pair : Tiles) if (Pair.Value) Pair.Value->DropRoadTops();
	}
	const int32 Builds = bOn ? FMath::Max(MaxConcurrentBuilds, StartConcurrentBuilds) : FMath::Max(1, MaxConcurrentBuilds);
	if (Manager.MaxInFlight == Builds) return;
	Manager.MaxInFlight = Builds;
	if (Atlas.IsValid()) Atlas->SetMaxConcurrent(Manager.MaxJobs());
}

void AOsdsWorldStreamer::SetFocus(const FVector& WorldCm, const FVector& VelocityCmPerSecond)
{
	FocusCm = WorldCm;
	FocusVelocity = VelocityCmPerSecond;
	bHasFocus = true;
}

FVector AOsdsWorldStreamer::CurrentFocus(FVector& OutVelocity) const
{
	OutVelocity = FocusVelocity;
	if (bHasFocus)
	{
		return FocusCm;
	}
	if (const APlayerCameraManager* Camera = UGameplayStatics::GetPlayerCameraManager(this, 0))
	{
		return Camera->GetCameraLocation();
	}
	return FVector::ZeroVector;
}

AOsdsWorldTile* AOsdsWorldStreamer::GetTile(const FIntPoint& Tile) const
{
	const TObjectPtr<AOsdsWorldTile>* Found = Tiles.Find(Tile);
	return Found ? Found->Get() : nullptr;
}

bool AOsdsWorldStreamer::IntersectsBuilding(const FVector& BaseCm, double RadiusM, double HeightM) const
{
	const FIntPoint Here = Frame.TileAtWorldCm(BaseCm);
	const double BaseM = BaseCm.Z * 0.01;
	// A building belongs to its centre tile but its walls can extend across a tile boundary.
	for (int32 DY = -1; DY <= 1; ++DY)
	for (int32 DX = -1; DX <= 1; ++DX)
	{
		const FIntPoint Id = Here + FIntPoint(DX, DY);
		const AOsdsWorldTile* Tile = GetTile(Id);
		const FOsdsTileBuild* Build = Tile ? Tile->GetBuild() : nullptr;
		if (!Build) continue;
		const FVector LocalCm = BaseCm - Tile->GetActorLocation();
		if (Build->IntersectsBuilding(FVector2d(LocalCm.X, LocalCm.Y) * 0.01, RadiusM, BaseM, BaseM + HeightM)) return true;
	}
	return false;
}

bool AOsdsWorldStreamer::IsBusy() const
{
	return Manager.NumInFlight() > 0;
}

bool AOsdsWorldStreamer::IsGroundReady(const FIntPoint& T) const
{
	const AOsdsWorldTile* Tile = GetTile(T);
	return Tile && Tile->IsCollisionReady() && !FallbackGround.Contains(T);
}

bool AOsdsWorldStreamer::AreTilesReadyAround(const FVector& WorldCm, int32 Radius, bool bWhole) const
{
	if (!Frame.IsValid()) return false;
	bWhole |= bStartPending;
	const FIntPoint Centre = Frame.TileAtWorldCm(WorldCm);
	for (int32 dy = -Radius; dy <= Radius; ++dy)
	for (int32 dx = -Radius; dx <= Radius; ++dx)
	{
		const FIntPoint T = Centre + FIntPoint(dx, dy);
		if (!IsGroundReady(T) || (bWhole && GetTile(T)->HasPendingInstall())) return false;
	}
	return true;
}

void AOsdsWorldStreamer::HoldTrack(const FString& TrackId)
{
	if (TrackId == HeldTrackId || !bStarted) return;
	HeldTrackId = TrackId;
	const FOsdsTrack* Track = TrackId.IsEmpty() ? nullptr : OsdsTracks::Find(TrackId);
	Manager.SetHeld(Track && Track->IsRaceway() ? OsdsTracks::CourseTiles(*Track) : TSet<FIntPoint>());
	if (Manager.GetHeld().Num() > 0)
		UE_LOG(LogOsdsWorld, Display, TEXT("Track %s: its whole course is held, %d tiles"), *TrackId, Manager.GetHeld().Num());
}

int32 AOsdsWorldStreamer::NumHeldMissing() const
{
	int32 Missing = 0;
	for (const FIntPoint& T : Manager.GetHeld())
	{
		Missing += IsGroundReady(T) && !(bStartPending && GetTile(T)->HasPendingInstall()) ? 0 : 1;
	}
	return Missing;
}

double AOsdsWorldStreamer::StartInstallMs()
{
	return FMath::Clamp(static_cast<double>(CVarStartInstallMs.GetValueOnGameThread()), 0.0, 100.0);
}

void AOsdsWorldStreamer::CountStartTiles(const FVector& WorldCm, int32 Radius, int32& OutReady, int32& OutTotal) const
{
	const OsdsStartProgress::FCount Count = CountStartStages(WorldCm, Radius);
	OutReady = Count.Whole;
	OutTotal = Count.Total;
}

TSet<FIntPoint> AOsdsWorldStreamer::StartTiles(const FVector& WorldCm, int32 Radius) const
{
	TSet<FIntPoint> Wanted;
	if (!Frame.IsValid()) return Wanted;
	Wanted = Manager.GetHeld();
	const FIntPoint Centre = Frame.TileAtWorldCm(WorldCm);
	for (int32 dy = -Radius; dy <= Radius; ++dy)
	for (int32 dx = -Radius; dx <= Radius; ++dx)
	{
		Wanted.Add(Centre + FIntPoint(dx, dy));
	}
	return Wanted;
}

OsdsStartProgress::FCount AOsdsWorldStreamer::CountStartStages(const FVector& WorldCm, int32 Radius) const
{
	using OsdsStartProgress::EStage;
	OsdsStartProgress::FCount Count;
	for (const FIntPoint& T : StartTiles(WorldCm, Radius))
	{
		const AOsdsWorldTile* Tile = GetTile(T);
		// A tile in the world is built, whatever the book has.
		const EStage Stage = Tile ? EStage::Buildings : StartBook.IsValid() ? StartBook->StageOf(T) : EStage::None;
		Count.Add(Stage, IsGroundReady(T) && !Tile->HasPendingInstall());
	}
	return Count;
}

bool AOsdsWorldStreamer::AreHeldTilesReady() const
{
	return NumHeldMissing() == 0;
}

bool AOsdsWorldStreamer::SurfaceHeightAt(const FVector& WorldCm, double& OutZCm) const
{
	if (!Frame.IsValid()) return false;
	const FIntPoint TileId = Frame.TileAtWorldCm(WorldCm);
	const AOsdsWorldTile* Tile = GetTile(TileId);
	if (!Tile) return false;
	const FVector Local = (WorldCm - Tile->GetActorLocation()) / 100.0;
	OutZCm = Tile->GetActorLocation().Z + Tile->SurfaceHeightAt(FVector2d(Local.X, Local.Y)) * 100.0;
	return true;
}

bool AOsdsWorldStreamer::FindRoadPose(const FString& RoadName, const FVector& NearWorldCm, double SearchRadiusM, FVector& OutLocationCm, FRotator& OutRotation) const
{
	return FindRoadPoseFacing(RoadName, NearWorldCm, SearchRadiusM, TNumericLimits<double>::Max(), OutLocationCm, OutRotation);
}

TArray<FOsdsStartPose> AOsdsWorldStreamer::FindStartCandidates(const FString& RoadName, const FVector& NearWorldCm, double SearchRadiusM, double PreferredYawDeg, FString* OutWhyNone) const
{
	TArray<FOsdsStartTile> Built;
	for (const auto& Pair : Tiles)
	{
		const AOsdsWorldTile* Tile = Pair.Value;
		if (Tile && Tile->GetBuild()) Built.Add({ Tile->GetActorLocation(), Tile->GetBuild() });
	}
	return OsdsStartPick::Candidates(Built, RoadName, NearWorldCm, SearchRadiusM, PreferredYawDeg, 24, OutWhyNone);
}

bool AOsdsWorldStreamer::ShareStartTiles(TArray<FOsdsStartTile>& OutTiles, TArray<TSharedPtr<FOsdsTileBuild>>& OutKeep) const
{
	OutTiles.Reset();
	OutKeep.Reset();
	// The same tiles in the same order as FindStartCandidates: equal scores keep their order, so the pick is the same.
	for (const auto& Pair : Tiles)
	{
		const AOsdsWorldTile* Tile = Pair.Value;
		if (!Tile || !Tile->GetBuild()) continue;
		if (!Tile->GetBuild()->RoadTops.IsValid()) return false;
		OutKeep.Add(Tile->ShareBuild());
		OutTiles.Add({ Tile->GetActorLocation(), Tile->GetBuild() });
	}
	return !OutTiles.IsEmpty();
}

bool AOsdsWorldStreamer::FindRoadPoseFacing(const FString& RoadName, const FVector& NearWorldCm, double SearchRadiusM, double PreferredYawDeg, FVector& OutLocationCm, FRotator& OutRotation, bool bSkipStartRules) const
{
	// The start rules (OsdsStartPick): mid-block, inside the tile, straight, the footprint on
	// the carriageway, a road going on ahead. The old nearest-station rule below only where none
	// passes (a place with no such road near).
	const TArray<FOsdsStartPose> Picks = bSkipStartRules ? TArray<FOsdsStartPose>() : FindStartCandidates(RoadName, NearWorldCm, SearchRadiusM, PreferredYawDeg);
	if (Picks.Num() > 0)
	{
		OutLocationCm = Picks[0].LocationCm;
		OutRotation = Picks[0].Rotation;
		return true;
	}
	const bool bPreferred = PreferredYawDeg < 1e9;
	const FVector2d Wanted = bPreferred
		? FVector2d(FMath::Cos(FMath::DegreesToRadians(PreferredYawDeg)), FMath::Sin(FMath::DegreesToRadians(PreferredYawDeg)))
		: FVector2d::ZeroVector;
	double Best = SearchRadiusM * 100.0;
	bool bFound = false;
	for (const auto& Pair : Tiles)
	{
		const AOsdsWorldTile* Tile = Pair.Value;
		if (!Tile || !Tile->GetBuild()) continue;
		const FVector Origin = Tile->GetActorLocation();
		for (const FOsdsRibbon& Ribbon : Tile->GetBuild()->Roads.Ribbons)
		{
			// No name: any public road (service ways are driveways and parking aisles).
			if (RoadName.IsEmpty() ? Ribbon.Class == TEXT("service") : !Ribbon.Name.Equals(RoadName, ESearchCase::IgnoreCase)) continue;
			// Not in or next to a junction: a start there faces the crossing road (and the cars
			// parked along its far side).
			TArray<uint8> NearJunction;
			NearJunction.Init(0, Ribbon.St.Num());
			const TArray<uint8> Cuts = OsdsStartPick::JunctionCuts(Ribbon);
			for (int32 j = 0; j < Ribbon.St.Num(); ++j)
			{
				if (!Cuts[j]) continue;
				for (int32 k = 0; k < Ribbon.St.Num(); ++k)
				{
					if (FMath::Abs(Ribbon.St[k].S - Ribbon.St[j].S) < 15.0) NearJunction[k] = 1;
				}
			}
			for (int32 i = 1; i + 1 < Ribbon.St.Num(); ++i)
			{
				const FOsdsRibbonStation& St = Ribbon.St[i];
				if (NearJunction[i]) continue;
				const FVector C = Origin + FVector(St.C.X * 100.0, St.C.Y * 100.0, 0.0);
				const double D = FVector::Dist2D(C, NearWorldCm);
				if (D >= Best) continue;
				// Facing the way traffic goes; on a two-way street, the way with more room before
				// the next junction or the street's end (at least 25 m).
				int32 Way = St.Travel < 0 ? -1 : 1;
				bool bEnd = false;
				double Room = FMath::Abs(OsdsTrafficModel::NextDecisionS(Ribbon, Way, St.S, -1e9, bEnd) - St.S);
				if (St.Travel == 0)
				{
					const double Back = FMath::Abs(OsdsTrafficModel::NextDecisionS(Ribbon, -Way, St.S, -1e9, bEnd) - St.S);
					// A requested heading picks the way when that way has room; else the way with more room.
					bool bFlip = Back > Room;
					if (bPreferred)
					{
						const bool bWantBack = FVector2d::DotProduct(St.T * static_cast<double>(Way), Wanted) < 0.0;
						bFlip = bWantBack ? (Back >= 25.0 || Back > Room) : (Room < 25.0 && Back > Room);
					}
					if (bFlip) { Way = -Way; Room = Back; }
				}
				if (Room < 25.0) continue;
				const FVector2d Dir = St.T * static_cast<double>(Way);
				// The lane the traffic drives in this direction, between the lines the markings draw.
				const double L = OsdsTrafficModel::LaneOffsetM(Ribbon, i, Way);
				const FVector2d P = St.C + St.R * L;
				const double H = Ribbon.CarriagewayHeight(i, L);
				OutLocationCm = Origin + FVector(P.X * 100.0, P.Y * 100.0, H * 100.0);
				OutRotation = FRotator(0.0, FMath::RadiansToDegrees(FMath::Atan2(Dir.Y, Dir.X)), 0.0);
				Best = D;
				bFound = true;
			}
		}
	}
	return bFound;
}

void AOsdsWorldStreamer::Launch(const FOsdsTileJobTicket& Ticket)
{
	OSDS_HITCH_SCOPE("tile asked for");
	const double AskedAt = FPlatformTime::Seconds();
	LaunchedAt.Add(Ticket.Serial, AskedAt);
	if (ForcedFailures.Contains(Ticket.Tile) && Inbox.IsValid())
	{
		TSharedPtr<FResult, ESPMode::ThreadSafe> Result = MakeShared<FResult, ESPMode::ThreadSafe>();
		Result->Ticket = Ticket;
		Result->Error = TEXT("forced failure (-OsdsFailTiles)");
		Result->FinishedAt = FPlatformTime::Seconds();
		Inbox->Queue.Enqueue(Result);
		return;
	}
	TSharedPtr<FInbox, ESPMode::ThreadSafe> Box = Inbox;
	TSharedPtr<FOsdsAtlasClient, ESPMode::ThreadSafe> Client = bUseHelper ? Atlas : nullptr;
	const double TileSizeM = Frame.TileSizeM;
	TSet<FString> KnownAerials;
	for (const auto& Pair : Resources->Aerials) KnownAerials.Add(Pair.Key);

	// Seam contracts of the resident neighbours: this tile meets the roads they already built.
	TArray<FOsdsSeamEnd> Contracts = OsdsTileBuilder::NeighbourContracts(Ticket.Tile, TileSizeM, [this](const FIntPoint& T) -> const FOsdsTileBuild*
	{
		const AOsdsWorldTile* Tile = GetTile(T);
		return Tile ? Tile->GetBuild() : nullptr;
	});

	// The road's real history (OsdsRoadMemory) is asked for now and read when the tile is otherwise built.
	const TSharedPtr<OsdsRoadMemory::FJob, ESPMode::ThreadSafe> Memory = Client.IsValid() && Client->GetConfig().IsConfigured()
		? OsdsRoadMemory::Begin(Ticket.Tile, Client->GetConfig().CacheDir) : nullptr;
	// So is the ground's 0.3-0.6 m source photograph (OsdsGroundSkin).
	const TSharedPtr<OsdsGroundSkin::FJob, ESPMode::ThreadSafe> Skin = Client.IsValid() && Client->GetConfig().IsConfigured()
		? OsdsGroundSkin::Begin(Ticket.Tile, Client->GetConfig().CacheDir) : nullptr;

	// Only a start is watched: the tiles of the drive are nobody's wait.
	const OsdsStartProgress::FBookPtr Book = bStartPending ? StartBook : nullptr;
	// The finished tile of an earlier visit (OsdsSavedTiles), where it is kept.
	const bool bSaves = OsdsSavedTiles::IsOn();
	const FString Look = bSaves ? OsdsSavedTiles::Look() : FString();
	/** Kept: the tile as it was read from the disk; Data then holds its place, its photograph's name and its roads as drawn. */
	auto BuildFrom = [Box, Ticket, TileSizeM, KnownAerials, Client, Contracts, Memory, Skin, Book, bSaves, Look](FOsdsTileData&& Data, const FOsdsTileTimes& TimesSoFar, const TSharedPtr<FOsdsTileBuild>& Kept)
	{
		TSharedPtr<FResult, ESPMode::ThreadSafe> Result = MakeShared<FResult, ESPMode::ThreadSafe>();
		Result->Ticket = Ticket;
		FOsdsTileTimes& Times = Result->Times;
		Times = TimesSoFar;
		if (Box->bClosed) return;
		if (Book.IsValid()) Book->NoteMap(Data, TileSizeM);
		// The photograph, when it is on disk already (bundled, or fetched for a neighbour of the same
		// zoom-14 cell): the build reads roof colours from it; otherwise the rules colour the roofs.
		TSharedPtr<const FOsdsAerialImage, ESPMode::ThreadSafe> Photo;
		OsdsSavedTiles::FMade Made;
		if (!Data.AerialKey.IsEmpty())
		{
			FString Known = OsdsTileData::BundledAerialPath(Data.AerialKey);
			if (Known.IsEmpty() && Client.IsValid())
			{
				const FString Cached = FPaths::Combine(Client->GetConfig().CacheDir, Data.AerialKey);
				if (IFileManager::Get().FileExists(*Cached)) Known = Cached;
			}
			Times.Rest();
			Made.bPhoto = !Known.IsEmpty();
			Photo = OsdsAerialCache::Load(Data.AerialKey, Known);
			Times.bPhoto = Photo.IsValid();
			Times.Lap(EOsdsTilePart::Pictures);
		}
		// The buildings' measured heights, use, storeys and mapped finishes (helper `buildings`: Overture,
		// the USACE National Structure Inventory). The helper caches the reply a week per tile; a first
		// visit waits at most a few seconds (on this worker, never the game thread), then builds without.
		if (!Kept.IsValid() && Client.IsValid() && Client->GetConfig().IsConfigured() && CVarBuildingFacts.GetValueOnAnyThread() != 0)
		{
			FOsdsAtlasRequest Request;
			Request.Command = TEXT("buildings");
			Request.Args = { FString::FromInt(Data.Id.X), FString::FromInt(Data.Id.Y) };
			Request.TimeoutSeconds = 12.0;
			const FOsdsAtlasResult Facts = FOsdsAtlasClient::RunBlocking(Client->GetConfig(), Request, &Box->bClosed);
			Data.bPartial |= !Facts.IsOk();
			if (Facts.IsOk() && Facts.Json.IsValid() && Facts.Json->Type == EJson::Object)
			{
				for (const TCHAR* Part : { TEXT("status"), TEXT("usesStatus") })
				{
					FString Status;
					Data.bPartial |= Facts.Json->AsObject()->TryGetStringField(Part, Status) && Status == TEXT("unavailable");
				}
				const FOsdsBuildingFactsCount Count = OsdsTileData::ApplyBuildingFacts(Data, Facts.Json->AsObject());
				UE_LOG(LogOsdsWorld, Log, TEXT("Tile %s buildings: %d measured heights, %d uses, %d mapped finishes, %d added outlines (of %d)"),
					*OsdsTileName(Data.Id), Count.Heights, Count.Uses, Count.Finishes, Count.Additions, Data.Buildings.Num());
			}
			Times.Lap(EOsdsTilePart::Facts);
		}
		// The roofs' colours from the sharp photograph where it has come by now (it was asked for before the helper's
		// answers above, and round the car before that). One that comes later sharpens the
		// ground only, and the roofs keep what they were built with until the tile is built again.
		TOptional<FOsdsAerialImage> RoofPhoto;
		// The paved lots are read from it too (OsdsGroundLots), and without it a store stands in grass: a first visit waits a
		// moment for it here (the 3 s it used to wait at the end of the build).
		const bool bLots = OsdsGroundLots::IsOn();
		if (!Kept.IsValid() && Skin.IsValid() && bLots)
		{
			const double Until = FPlatformTime::Seconds() + 3.0;
			while (!OsdsGroundSkin::HasPicture(*Skin) && OsdsGroundSkin::CanCome(*Skin) && !Box->bClosed && FPlatformTime::Seconds() < Until) FPlatformProcess::Sleep(0.02f);
			Times.Lap(EOsdsTilePart::PhotoWait);
		}
		if (!Kept.IsValid() && Skin.IsValid() && (bLots || CVarRoofPhoto.GetValueOnAnyThread() != 0))
		{
			const bool bHere = OsdsGroundSkin::HasPicture(*Skin);
			FOsdsAerialImage Sharp;
			int32 Size = 0;
			if (OsdsGroundSkin::ReadNow(*Skin, Sharp.Pixels, Size)) { Sharp.Width = Sharp.Height = Size; RoofPhoto = MoveTemp(Sharp); }
			UE_LOG(LogOsdsWorld, Log, TEXT("Tile %s roofs: %s"), *OsdsTileName(Data.Id), RoofPhoto.IsSet() ? *FString::Printf(TEXT("sharp photograph, %d px"), Size) : TEXT("basemap photograph"));
			// One that is there and is no photograph is as good as it gets.
			Made.SharpPx = RoofPhoto.IsSet() ? Size : bHere ? -1 : 0;
			Times.Lap(EOsdsTilePart::Pictures);
		}
		if (Kept.IsValid())
		{
			Result->Build = Kept;
			if (Book.IsValid()) Book->Note(Ticket.Tile, OsdsStartProgress::EStage::Buildings);
		}
		else
		{
			const OsdsStartProgress::FScope Watched(Book, Ticket.Tile);
			Result->Build = OsdsTileBuilder::Build(Data, TileSizeM, Contracts, Photo.Get(), RoofPhoto.GetPtrOrNull());
		}
		Times.Lap(EOsdsTilePart::Build);
		if (Result->Build.IsValid()) Times.BuildParts = Result->Build->Parts;
		if (bSaves && !Kept.IsValid() && Result->Build.IsValid() && !Box->bClosed)
		{
			// Now, before the road's history and the Brush: they run on a kept tile too.
			Made.AerialKey = Data.AerialKey;
			Made.bPartial = Data.bPartial;
			Made.Area = OsdsSavedTiles::AreaStamp(Ticket.Tile);
			Made.Utc = FDateTime::UtcNow();
			Made.Contracts = Contracts;
			OsdsSavedTiles::SaveLater(OsdsSavedTiles::FileOf(Ticket.Tile, TileSizeM, Look), *Result->Build, Made);
			Times.Rest();
		}
		Result->AerialKey = Data.AerialKey;
		if (!Data.AerialKey.IsEmpty() && !KnownAerials.Contains(Data.AerialKey))
		{
			FString Path = OsdsTileData::BundledAerialPath(Data.AerialKey);
			if (Path.IsEmpty() && Client.IsValid())
			{
				const FString Cached = FPaths::Combine(Client->GetConfig().CacheDir, Data.AerialKey);
				// The tile command never fetches the photograph; the aerial command does (Drive.gd photo job).
				// Tiles of one zoom-14 photograph often build together: one worker fetches, the others wait for it.
				bool bClaimed = false;
				Times.bFirst |= !IFileManager::Get().FileExists(*Cached);
				while (!Box->bClosed && !IFileManager::Get().FileExists(*Cached))
				{
					{
						FScopeLock Guard(&Box->AerialLock);
						if (!Box->AerialsFetching.Contains(Data.AerialKey))
						{
							Box->AerialsFetching.Add(Data.AerialKey);
							bClaimed = true;
						}
					}
					if (bClaimed) break;
					FPlatformProcess::Sleep(0.05f);
				}
				if (bClaimed)
				{
					if (!IFileManager::Get().FileExists(*Cached))
					{
						const FIntPoint A = OsdsGeo::AerialTileOf(Data.Id);
						FOsdsAtlasRequest Request;
						Request.Command = TEXT("aerial");
						Request.Args = { FString::FromInt(A.X), FString::FromInt(A.Y) };
						Request.TimeoutSeconds = 60.0;
						FOsdsAtlasClient::RunBlocking(Client->GetConfig(), Request, &Box->bClosed);
					}
					FScopeLock Guard(&Box->AerialLock);
					Box->AerialsFetching.Remove(Data.AerialKey);
				}
				OsdsSlowPictures::Hold(Box->bClosed);
				if (IFileManager::Get().FileExists(*Cached)) Path = Cached;
				Times.Lap(EOsdsTilePart::A14);
			}
			if (Photo.IsValid() && Photo->Key == Data.AerialKey)
			{
				// Decoded before the build already (roof colours): copied, not decoded again.
				Result->AerialPixels = Photo->Pixels;
				Result->AerialWidth = Photo->Width;
				Result->AerialHeight = Photo->Height;
			}
			else
			{
				UOsdsWorldResources::DecodeImageFile(Path, Result->AerialPixels, Result->AerialWidth, Result->AerialHeight);
				OsdsAerialCache::Put(Data.AerialKey, Result->AerialWidth, Result->AerialHeight, Result->AerialPixels); // before the AI sharpening
			}
			// The local AI detail engine (Live/OsdsNeuralDetail): its cached sharper photograph, or queued for it.
			FOsdsNeuralDetail::Get().EnhanceAerial(Path, Result->AerialPixels, Result->AerialWidth, Result->AerialHeight);
			UOsdsWorldResources::BuildMipChain(Result->AerialPixels, Result->AerialWidth, Result->AerialHeight, true, Result->AerialMips);
			Times.Lap(EOsdsTilePart::Pictures);
		}
		// The tile's own zoom-16 photograph, four times the detail of its quarter of the zoom-14 one.
		if (!Data.AerialKey.IsEmpty() && Client.IsValid() && Client->GetConfig().IsConfigured() && CVarPhoto16.GetValueOnAnyThread() > 0 && !Box->bClosed)
		{
			const FString Key = FString::Printf(TEXT("a16-%d-%d.jpg"), Data.Id.X, Data.Id.Y);
			const FString Cached = FPaths::Combine(Client->GetConfig().CacheDir, Key);
			Times.Rest();
			if (!IFileManager::Get().FileExists(*Cached))
			{
				Times.bFirst = true;
				FOsdsAtlasRequest Request;
				Request.Command = TEXT("aerial16");
				Request.Args = { FString::FromInt(Data.Id.X), FString::FromInt(Data.Id.Y) };
				Request.TimeoutSeconds = 60.0;
				FOsdsAtlasClient::RunBlocking(Client->GetConfig(), Request, &Box->bClosed);
			}
			OsdsSlowPictures::Hold(Box->bClosed);
			Times.Lap(EOsdsTilePart::A16);
			TArray<FColor> Pixels;
			int32 W = 0, H = 0;
			if (IFileManager::Get().FileExists(*Cached) && UOsdsWorldResources::DecodeImageFile(Cached, Pixels, W, H) && W == H && W >= 256)
			{
				OsdsSavedPlaces::Touch(Cached);
				// The AI detail engine doubles this one too (0.25 m a pixel): cached, or queued and faded in later.
				// The source photograph where there is one; a late one fades in when it is here.
				const TArray<FColor> Base = Skin.IsValid() ? Pixels : TArray<FColor>();
				const int32 BaseSize = W;
				Times.Lap(EOsdsTilePart::Pictures);
				const int32 Drawn = Skin.IsValid() ? OsdsGroundSkin::Finish(*Skin, 3.0, Pixels, W, H) : 0;
				Times.Lap(EOsdsTilePart::Sharp);
				// The lots lose the photographed cars, in whichever picture is drawn.
				TArray<uint8> Lot;
				if (bLots && Result->Build.IsValid()) OsdsGroundLots::FromMask(Result->Build->Mask, Lot);
				if (!Lot.Contains(1)) Lot.Empty();
				const double LotPxM = TileSizeM / OsdsGroundLots::Size;
				// Four times as sharp (OsdsGroundUpscale): kept from the last visit, or made when its turn comes.
				TFunction<void()> Offer;
				if (Skin.IsValid() && OsdsGroundUpscale::IsOn())
				{
					OsdsGroundUpscale::FSource Job;
					Job.Tile = Data.Id;
					Job.Key = Key;
					Job.Small = OsdsGroundSkin::FileOf(*Skin, 1);
					Job.Sharp = OsdsGroundSkin::FileOf(*Skin, 2);
					Job.SideM = TileSizeM;
					if (OsdsGroundUpscale::LoadSaved(Job, Result->Photo16Mips, Result->Photo16Size))
					{
						OsdsGroundSkin::Upscaled(*Skin);
						Result->Photo16Key = Key;
					}
					else
					{
						Job.Base = Base;
						Job.BaseSize = BaseSize;
						Job.Lot = Lot;
						if (Result->Build.IsValid()) Job.Bays = Result->Build->ParkingRings;
						Job.OnDrawn = [Weak = TWeakPtr<OsdsGroundSkin::FJob, ESPMode::ThreadSafe>(Skin)]() { if (const auto Held = Weak.Pin()) OsdsGroundSkin::Upscaled(*Held); };
						Job.Wanted = [Weak = TWeakPtr<OsdsGroundSkin::FJob, ESPMode::ThreadSafe>(Skin)]() { const auto Held = Weak.Pin(); return !Held.IsValid() || OsdsGroundSkin::DrawnRank(*Held) < 4; };
						Offer = [Job]() { OsdsGroundUpscale::FSource Copy = Job; OsdsGroundUpscale::Offer(MoveTemp(Copy)); };
					}
				}
				const bool bKept = Result->Photo16Mips.Num() > 0;
				if (!bKept && Drawn > 0 && Lot.Num() > 0) OsdsGroundLots::FadeCars(Pixels, W, Lot, LotPxM);
				// Whatever is better than what was drawn, here by now or still to come.
				if (!bKept && Skin.IsValid() && Drawn < 2)
				{
					OsdsGroundSkin::WhenHere(Skin, Key, Base, BaseSize, Drawn, [Lot, LotPxM, Offer, Drawn, Tile = Data.Id](TArray<FColor>& Late, int32 LateSize)
					{
						if (Lot.Num() > 0) OsdsGroundLots::FadeCars(Late, LateSize, Lot, LotPxM);
						if (Drawn == 0 && Offer && !OsdsStatePhotos::Holds(Tile)) Offer(); // this tile's first picture: only now is there something to sharpen
					});
				}
				if (!bKept && Drawn > 0 && Offer) Offer();
				// The place's own photograph, where it gives a sharper one away (OsdsStatePhotos), fades in over all of these. The
				// sharpening does not wait for it (the graphics card is free only while the place loads) and never covers it. Asked
				// for last: what is above sets the tile's rank and its place in the queue.
				if (Skin.IsValid())
				{
					OsdsStatePhotos::FOffer Ask;
					Ask.Tile = Data.Id;
					Ask.Key = Key;
					Ask.BaseFile = Cached;
					Ask.Skin = Skin;
					Ask.Lot = Lot;
					if (Result->Build.IsValid()) Ask.Bays = Result->Build->ParkingRings;
					Ask.SideM = TileSizeM;
					OsdsStatePhotos::Offer(MoveTemp(Ask), Client->GetConfig());
				}
				if (!bKept && Drawn == 0 && (!Skin.IsValid() || OsdsGroundSkin::GoesWithout(*Skin)) && CVarPhoto16Sharp.GetValueOnAnyThread() > 0)
				{
					// Only over the basemap picture itself: a photograph that came meanwhile stays.
					FOsdsNeuralDetail::Get().EnhanceAerial(Cached, Pixels, W, H, [Weak = TWeakPtr<OsdsGroundSkin::FJob, ESPMode::ThreadSafe>(Skin)]()
					{
						const auto Held = Weak.Pin();
						return !Held.IsValid() || OsdsGroundSkin::DrawnRank(*Held) == 0;
					});
				}
				if (!bKept)
				{
					UOsdsWorldResources::BuildMipChain(Pixels, W, H, true, Result->Photo16Mips);
					OsdsGroundSkin::Pack(Result->Photo16Mips, W, H);
					Result->Photo16Key = Key;
					Result->Photo16Size = W;
				}
			}
			Times.Lap(EOsdsTilePart::Pictures);
		}
		// The scan engine's aerial eye reads this tile's part of the photograph on its own CPU thread.
		if (!Data.AerialKey.IsEmpty() && FOsdsAerialEye::Get().IsReady())
		{
			FString EyePath = OsdsTileData::BundledAerialPath(Data.AerialKey);
			if (EyePath.IsEmpty() && Client.IsValid()) EyePath = FPaths::Combine(Client->GetConfig().CacheDir, Data.AerialKey);
			// With the helper the eye also fetches each tile's zoom-16 photograph (clean photo albedo).
			if (Client.IsValid() && Client->GetConfig().IsConfigured()) FOsdsAerialEye::SetAtlas(Client->GetConfig());
			if (IFileManager::Get().FileExists(*EyePath)) FOsdsAerialEye::Get().Request(Data.Id, EyePath);
		}
		Times.Rest();
		if (Memory.IsValid() && Result->Build.IsValid() && !Box->bClosed)
		{
			// The build took seconds, so the answer is nearly always here; a slow service holds a tile 3 s at most.
			TArray<OsdsRoadMemory::FRecord> Records;
			TArray<FColor> Map;
			if (OsdsRoadMemory::Finish(*Memory, 3.0, Records) && OsdsRoadMemory::Draw(Records, TileSizeM, FDateTime::UtcNow().GetYear(), Map))
			{
				UE_LOG(LogOsdsWorld, Log, TEXT("Tile %s road memory: %d surveyed pieces"), *OsdsTileName(Ticket.Tile), Records.Num());
				Result->Build->RoadMemoryMips.Add(MoveTemp(Map));
			}
			Times.Lap(EOsdsTilePart::History);
		}
		// The Brush (OsdsBrush): a few marks where they belong, picked once here on the worker, after the road memory it reads.
		if (Result->Build.IsValid() && !Box->bClosed)
		{
			OsdsBrush::FPaintOptions Brush;
			Brush.Families = OsdsBrush::Families();
			Brush.Density = OsdsBrush::Density();
			Brush.Photo = Photo.Get();
			Brush.bRenderData = FApp::CanEverRender();
			OsdsBrush::Paint(*Result->Build, Brush);
			Times.Lap(EOsdsTilePart::Wear);
		}
		Result->FinishedAt = FPlatformTime::Seconds();
		if (!Box->bClosed) Box->Queue.Enqueue(Result);
	};
	auto Fail = [Box, Ticket](const FString& Error)
	{
		TSharedPtr<FResult, ESPMode::ThreadSafe> Result = MakeShared<FResult, ESPMode::ThreadSafe>();
		Result->Ticket = Ticket;
		Result->Error = Error;
		Result->FinishedAt = FPlatformTime::Seconds();
		if (!Box->bClosed) Box->Queue.Enqueue(Result);
	};

	// From the map data: bundled, or by the helper. Any thread.
	auto Ask = [Ticket, Client, BuildFrom, Fail, AskedAt]()
	{
	if (OsdsTileData::HasBundledTile(Ticket.Tile))
	{
		const FString Path = OsdsTileData::BundledTilePath(Ticket.Tile);
		Async(EAsyncExecution::ThreadPool, [Path, BuildFrom, Fail, AskedAt]()
		{
			FOsdsTileTimes Times;
			Times.Start(AskedAt);
			Times.Lap(EOsdsTilePart::Queue);
			FOsdsTileData Data;
			FString Error;
			if (!OsdsTileData::LoadFile(Path, Data, Error)) { Fail(Error); return; }
			Times.Lap(EOsdsTilePart::Parse);
			BuildFrom(MoveTemp(Data), Times, nullptr);
		});
		return;
	}
	if (!Client.IsValid() || !Client->GetConfig().IsConfigured())
	{
		Fail(TEXT("no bundled tile and no atlas helper"));
		return;
	}
	TSharedRef<FOsdsAtlasJob, ESPMode::ThreadSafe> Job = Client->RequestTile(Ticket.Tile);
	// The continuation runs where the promise is fulfilled: the helper's worker thread, under
	// the client's lock for a cancel, or right here on the game thread if the job already
	// finished. Parsing and the multi-second build therefore go to the thread pool.
	const bool bRanAtOnce = Client->NumQueued() == 0;
	Job->Future.Next([BuildFrom, Fail, AskedAt, bRanAtOnce](FOsdsAtlasResult Result)
	{
		if (!Result.IsOk() || !Result.Json.IsValid() || Result.Json->Type != EJson::Object)
		{
			Fail(Result.Describe());
			return;
		}
		// The helper's run is timed by the client. After it the client reads the answer's text as JSON: when the job never
		// stood in the helper's queue, that is the rest. When it did, the two cannot be told apart here and count as the queue.
		FOsdsTileTimes Asked;
		Asked.Start(AskedAt);
		Asked.Lap(EOsdsTilePart::Queue);
		Asked.Move(EOsdsTilePart::Queue, EOsdsTilePart::Helper, Result.Seconds * 1000.0);
		if (bRanAtOnce) Asked.Move(EOsdsTilePart::Queue, EOsdsTilePart::Parse, Asked.Of(EOsdsTilePart::Queue));
		Async(EAsyncExecution::ThreadPool, [BuildFrom, Fail, Asked, Json = MoveTemp(Result.Json)]()
		{
			FOsdsTileTimes Times = Asked;
			Times.Lap(EOsdsTilePart::Queue);
			FOsdsTileData Data;
			FString Error;
			if (!OsdsTileData::ParseObject(Json->AsObject(), Data, Error)) { Fail(Error); return; }
			Times.Lap(EOsdsTilePart::Parse);
			BuildFrom(MoveTemp(Data), Times, nullptr);
		});
	});
	};
	if (!bSaves) { Ask(); return; }
	Async(EAsyncExecution::ThreadPool, [Ask, BuildFrom, Box, Ticket, TileSizeM, Contracts, Client, Skin, Look, AskedAt]()
	{
		if (Box->bClosed) return;
		FOsdsTileTimes Times;
		Times.Start(AskedAt);
		Times.Lap(EOsdsTilePart::Queue);
		auto PhotoHere = [&Client](const FString& Key)
		{
			return !Key.IsEmpty() && (!OsdsTileData::BundledAerialPath(Key).IsEmpty() || (Client.IsValid() && IFileManager::Get().FileExists(*FPaths::Combine(Client->GetConfig().CacheDir, Key))));
		};
		const bool bSharp = Skin.IsValid() && (OsdsGroundLots::IsOn() || CVarRoofPhoto.GetValueOnAnyThread() != 0) && OsdsGroundSkin::HasPicture(*Skin);
		OsdsSavedTiles::FMade Made;
		FString Why;
		const TSharedPtr<FOsdsTileBuild> Kept = OsdsSavedTiles::Load(OsdsSavedTiles::FileOf(Ticket.Tile, TileSizeM, Look), Contracts, PhotoHere, bSharp, Made, Why);
		if (!Kept.IsValid())
		{
			if (!Why.IsEmpty()) UE_LOG(LogOsdsWorld, Display, TEXT("Tile %s is built again: %s"), *OsdsTileName(Ticket.Tile), *Why);
			Ask();
			return;
		}
		Times.bSaved = true;
		Times.Lap(EOsdsTilePart::Build);
		FOsdsTileData Data;
		Data.Id = Ticket.Tile;
		Data.AerialKey = Made.AerialKey;
		// For the loading screen's map.
		for (const FOsdsRibbon& Ribbon : Kept->Roads.Ribbons)
		{
			FOsdsRoadRow& Row = Data.Roads.AddDefaulted_GetRef();
			Row.Class = Ribbon.Class;
			for (const FOsdsRibbonStation& At : Ribbon.St) Row.Points.Add(At.C / TileSizeM);
		}
		BuildFrom(MoveTemp(Data), Times, Kept);
	});
}

void AOsdsWorldStreamer::GatherVisibleTerrainTiles(TArray<FIntPoint>& Out) const
{
	Out.Reset(Tiles.Num());
	for (const auto& Pair : Tiles)
	{
		if (Pair.Value && Pair.Value->HasVisibleTerrain()) Out.Add(Pair.Key);
	}
}

void AOsdsWorldStreamer::RemoveTile(const FIntPoint& Tile)
{
	TObjectPtr<AOsdsWorldTile> Actor;
	if (Tiles.RemoveAndCopyValue(Tile, Actor) && Actor)
	{
		// The tile's own zoom-16 photograph has no other user.
		if (Resources) Resources->ForgetAerial(FString::Printf(TEXT("a16-%d-%d.jpg"), Tile.X, Tile.Y));
		OsdsStatePhotos::Drop(Tile);
		Actor->Destroy();
	}
}

void AOsdsWorldStreamer::Rebase(const FIntPoint& NewOrigin)
{
	OSDS_HITCH_SCOPE("floating origin moved");
	const FVector Offset = Frame.RebaseTo(NewOrigin);
	for (auto& Pair : Tiles)
	{
		if (Pair.Value)
		{
			Pair.Value->SetActorLocation(Frame.TileOriginCm(Pair.Key), false, nullptr, ETeleportType::TeleportPhysics);
		}
	}
	for (auto& Pair : FallbackGround)
	{
		if (Pair.Value) Pair.Value->SetWorldLocation(Pair.Value->GetComponentLocation() + Offset, false, nullptr, ETeleportType::TeleportPhysics);
	}
	FocusCm += Offset;
	UE_LOG(LogOsdsWorld, Display, TEXT("Floating origin moved to tile %s (offset %.0f, %.0f m)"), *OsdsTileName(NewOrigin), Offset.X / 100.0, Offset.Y / 100.0);
	OnRebased.Broadcast(Offset);
}

void AOsdsWorldStreamer::Tick(float DeltaSeconds)
{
	OSDS_HITCH_SCOPE("tick: streaming");
	Super::Tick(DeltaSeconds);
	TickStreaming(DeltaSeconds);
	UpdateNightLighting(DeltaSeconds);
	UpdateHorizonGround(DeltaSeconds);
	// Parked cars, three a frame across the tiles.
	int32 Budget = 3;
	OSDS_HITCH_SCOPE("parked cars");
	for (const TPair<FIntPoint, TObjectPtr<AOsdsWorldTile>>& Pair : Tiles)
	{
		if (Budget <= 0) break;
		if (Pair.Value) Budget -= Pair.Value->PlaceParkedCars(Budget);
	}
}

void AOsdsWorldStreamer::UpdateHorizonGround(float DeltaSeconds)
{
	OSDS_HITCH_SCOPE("far ground");
	static IConsoleVariable* Enabled = IConsoleManager::Get().RegisterConsoleVariable(TEXT("osds.World.HorizonGround"), 1,
		TEXT("1 (default): a far ground below the built tiles, so unbuilt distance shows hazy land, not the planet's dark surface; 0: off."), ECVF_Default);
	if (!HorizonGround)
	{
		UStaticMesh* Plane = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
		UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
		if (!Plane || !Base) return;
		HorizonGround = NewObject<UStaticMeshComponent>(this, TEXT("HorizonGround"));
		HorizonGround->SetStaticMesh(Plane);
		HorizonGround->SetMobility(EComponentMobility::Movable);
		HorizonGround->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		HorizonGround->SetCastShadow(false);
		HorizonGround->bAffectDistanceFieldLighting = false;
		HorizonGround->SetupAttachment(RootComponent);
		// Distant land and sea both read as a dim blue-grey through 10-40 km of air; the
		// atmosphere's aerial perspective does the rest.
		UMaterialInstanceDynamic* Look = UMaterialInstanceDynamic::Create(Base, this);
		Look->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.075f, 0.085f, 0.08f));
		HorizonGround->SetMaterial(0, Look);
		// The engine plane is 1 m square: 80 km across reaches past the horizon a driver sees.
		HorizonGround->SetWorldScale3D(FVector(800.0, 800.0, 1.0));
		HorizonGround->RegisterComponent();
	}
	HorizonGround->SetVisibility(Enabled->GetInt() != 0);
	FVector Velocity;
	const FVector Focus = CurrentFocus(Velocity);
	HorizonGroundClock -= DeltaSeconds;
	if (HorizonGroundClock <= 0.f)
	{
		// Just under the lowest ground of the built tiles, so it never shows through them.
		HorizonGroundClock = 2.f;
		double Lowest = TNumericLimits<double>::Max();
		for (const TPair<FIntPoint, TObjectPtr<AOsdsWorldTile>>& Pair : Tiles)
		{
			if (!Pair.Value) continue;
			const FBox Box = Pair.Value->GetComponentsBoundingBox(false);
			if (Box.IsValid) Lowest = FMath::Min(Lowest, Box.Min.Z);
		}
		HorizonGroundZ = Lowest < TNumericLimits<double>::Max() ? Lowest - 300.0 : Focus.Z - 5000.0;
	}
	HorizonGround->SetWorldLocation(FVector(Focus.X, Focus.Y, HorizonGroundZ));
}

void AOsdsWorldStreamer::UpdateNightLighting(float DeltaSeconds)
{
	NightLightingClock -= DeltaSeconds;
	if (NightLightingClock > 0.f)
	{
		return;
	}
	NightLightingClock = 0.25f;
	OSDS_HITCH_SCOPE("night lighting");

	float SunElevationDeg = 45.f;
	float Day = 1.f;
	if (UOsdsEnvironmentSubsystem* Subsystem = UOsdsEnvironmentSubsystem::Get(GetWorld()))
	{
		if (AOsdsEnvironment* Environment = Subsystem->GetEnvironment())
		{
			SunElevationDeg = static_cast<float>(Environment->GetSunPosition().ApparentElevationDeg);
			// Rooms behind glass follow the daylight; 90 klx is full sun, 0.2 the shop's own lamps (estimates).
			Day = FMath::Clamp(static_cast<float>(Environment->GetNaturalGroundIlluminanceLux() / 90000.0), 0.2f, 1.f);
			// Sky glow from the lit streets around: a built-up ring of tiles (Miami Beach has about
			// 300 street lights in its nine) glows about 0.06 cd/m2 at the horizon, the bright end
			// of measured big-city horizons; open country, none.
			int32 Lamps = 0;
			for (const TPair<FIntPoint, TObjectPtr<AOsdsWorldTile>>& Pair : Tiles)
			{
				if (const FOsdsTileBuild* Build = Pair.Value ? Pair.Value->GetBuild() : nullptr)
				{
					Lamps += Build->LampPointsCm.Num();
				}
			}
			Environment->SetSkyGlowLuminance(0.06 * FMath::Clamp(Lamps / 300.0, 0.0, 1.0));
		}
	}
	// Photocells switch street lights at about 10-35 lx, near sunset; windows light through dusk.
	const float Target = FMath::SmoothStep(0.f, 1.f, FMath::Clamp((2.f - SunElevationDeg) / 6.f, 0.f, 1.f));
	LightsOn = Target;
	for (const TPair<FIntPoint, TObjectPtr<AOsdsWorldTile>>& Pair : Tiles)
	{
		if (Pair.Value)
		{
			Pair.Value->SetLightsOn(LightsOn, Day);
		}
	}

	// The light pool: the nearest lamp heads to the car light the road (no shadows; LED cobra
	// heads of about 9000 lm put roughly 1800 cd straight down, 3000 K in Miami Beach).
	if (StreetLightPool.Num() != StreetLightPoolSize)
	{
		for (USpotLightComponent* Light : StreetLightPool)
		{
			if (Light) Light->DestroyComponent();
		}
		StreetLightPool.Reset();
		if (!GetRootComponent())
		{
			USceneComponent* Root = NewObject<USceneComponent>(this, TEXT("Root"));
			Root->SetMobility(EComponentMobility::Movable);
			SetRootComponent(Root);
			Root->RegisterComponent();
		}
		for (int32 i = 0; i < StreetLightPoolSize; ++i)
		{
			USpotLightComponent* Light = NewObject<USpotLightComponent>(this, *FString::Printf(TEXT("StreetLight%d"), i));
			Light->SetMobility(EComponentMobility::Movable);
			Light->SetupAttachment(GetRootComponent());
			Light->SetIntensityUnits(ELightUnits::Candelas);
			Light->SetIntensity(1800.f);
			Light->SetInnerConeAngle(50.f);
			Light->SetOuterConeAngle(74.f);
			Light->SetAttenuationRadius(3200.f);
			Light->SetSourceRadius(15.f);
			Light->SetUseTemperature(true);
			Light->SetTemperature(3000.f);
			Light->SetCastShadows(false);
			Light->SetVisibility(false);
			Light->RegisterComponent();
			AddInstanceComponent(Light);
			StreetLightPool.Add(Light);
		}
	}
	TArray<TPair<double, FVector>> Near;
	if (LightsOn > 0.01f)
	{
		FVector Velocity;
		const FVector Focus = CurrentFocus(Velocity);
		for (const TPair<FIntPoint, TObjectPtr<AOsdsWorldTile>>& Pair : Tiles)
		{
			const AOsdsWorldTile* Tile = Pair.Value;
			const FOsdsTileBuild* Build = Tile ? Tile->GetBuild() : nullptr;
			if (!Build) continue;
			const FVector Origin = Tile->GetActorLocation();
			for (const FVector& P : Build->LampPointsCm)
			{
				const FVector W = Origin + P;
				const double D = FVector::DistSquared2D(W, Focus);
				if (D < FMath::Square(250.0 * 100.0)) Near.Add({ D, W });
			}
		}
		Near.Sort([](const TPair<double, FVector>& A, const TPair<double, FVector>& B) { return A.Key < B.Key; });
	}
	for (int32 i = 0; i < StreetLightPool.Num(); ++i)
	{
		USpotLightComponent* Light = StreetLightPool[i];
		if (!Light) continue;
		const bool bUse = i < Near.Num();
		Light->SetVisibility(bUse);
		// Lamps cast shadows where MegaLights draws them all together (osds.Look.MegaLights); else they would cost too much.
		const bool bShadows = OsdsNightLamps::WantShadows();
		if (static_cast<bool>(Light->CastShadows) != bShadows) Light->SetCastShadows(bShadows);
		if (bUse)
		{
			Light->SetWorldLocationAndRotation(Near[i].Value, FRotator(-90.0, 0.0, 0.0));
			Light->SetIntensity(1800.f * LightsOn);
			Light->SetVolumetricScatteringIntensity(FOsdsHaze::LampScatter());
		}
	}
}

TArray<OsdsStatePhotos::FVisit> AOsdsWorldStreamer::WayAhead(const FVector& Focus, const FVector2d& FocusTile, double SpeedMps, const FVector2d& Ahead) const
{
	// Estimates: the loading screen's time left (Indianapolis took 31 s), a lap at 100 mph, a road at the start pick's 13 m/s,
	// and three pictures' time of road.
	constexpr double LoadingSeconds = 20.0, LapMps = 45.0, RoadMps = 13.0, AheadSeconds = 45.0;
	const double StartsIn = bStartPending ? LoadingSeconds : 0.0;
	const FVector2d Way = PhotosWay.IsNearlyZero() || (bStartPending && !StartHeading.IsNearlyZero()) ? StartHeading : PhotosWay;
	if (const FOsdsTrack* Track = HeldTrackId.IsEmpty() ? nullptr : OsdsTracks::Find(HeldTrackId))
	{
		TArray<FVector2d> Course;
		Course.Reserve(Track->CourseLonLat.Num());
		for (const FVector2d& P : Track->CourseLonLat) Course.Add(OsdsGeo::LonLatToTile(P.X, P.Y));
		const TArray<FVector2d> Lap = OsdsStatePhotos::LapAhead(Course, FocusTile, Way);
		if (Lap.Num() > 0) return OsdsStatePhotos::Visits(Lap, FMath::Max(SpeedMps, LapMps) / Frame.TileSizeM, StartsIn);
	}
	// The tiles that are built anyway on the line ahead (one, for a car that stands).
	const double Mps = FMath::Max(SpeedMps, RoadMps);
	TArray<OsdsStatePhotos::FVisit> Out = OsdsStatePhotos::Visits({ FocusTile, SpeedMps > 2.0 ? Ahead : FocusTile + Way }, Mps / Frame.TileSizeM, StartsIn);
	Out.RemoveAll([this](const OsdsStatePhotos::FVisit& V) { return !Manager.IsWanted(V.Tile, 0); });
	// And the road itself round its bends, as far as it is built.
	const TArray<FVector2d> Road = RoadAhead(Focus, Way, FMath::Min(Mps * AheadSeconds, 5.0 * Frame.TileSizeM));
	if (!Road.IsEmpty()) Out.Append(OsdsStatePhotos::Visits(Road, Mps / Frame.TileSizeM, StartsIn));
	return Out;
}

TArray<FVector2d> AOsdsWorldStreamer::RoadAhead(const FVector& Focus, const FVector2d& Way, double LengthM, double StepM) const
{
	// The way the drive robot would follow it.
	TArray<FVector2d> Road;
	const FIntPoint Here = Frame.TileAtWorldCm(Focus);
	const AOsdsWorldTile* Tile = GetTile(Here);
	if (!Tile || !Tile->GetBuild() || Way.IsNearlyZero()) return Road;
	TArray<FOsdsStartTile> Built;
	Built.Add({ Tile->GetActorLocation(), Tile->GetBuild() });
	FOsdsStartPose Pose;
	Pose.Tile = 0;
	if (OsdsStartPick::JudgePastEdgeM(Built, Focus, FMath::RadiansToDegrees(FMath::Atan2(Way.Y, Way.X)), nullptr, &Pose.Ribbon) > 10.0 || Pose.Ribbon == INDEX_NONE) return Road;
	for (const auto& Pair : Tiles) if (Pair.Key != Here && Pair.Value && Pair.Value->GetBuild()) Built.Add({ Pair.Value->GetActorLocation(), Pair.Value->GetBuild() });
	const TArray<FOsdsRibbonStation>& St = Tile->GetBuild()->Roads.Ribbons[Pose.Ribbon].St;
	const FVector2d At = FVector2d(Focus.X - Tile->GetActorLocation().X, Focus.Y - Tile->GetActorLocation().Y) / 100.0;
	Pose.Station = 0;
	for (int32 i = 1; i < St.Num(); ++i) if (FVector2d::DistSquared(St[i].C, At) < FVector2d::DistSquared(St[Pose.Station].C, At)) Pose.Station = i;
	Pose.Dir = FVector2d::DotProduct(St[Pose.Station].T, Way) < 0.0 ? -1 : 1;
	for (const OsdsStartPick::FRouteSample& P : OsdsStartPick::RouteSamples(Built, Pose, LengthM, StepM))
	{
		Road.Add(Frame.WorldCmToTileCoord(FVector2d(P.LaneCm.X, P.LaneCm.Y)));
	}
	return Road;
}

void AOsdsWorldStreamer::TickStreaming(float DeltaSeconds)
{
	if (!bStarted || !Frame.IsValid() || !Inbox.IsValid())
	{
		return;
	}
	// What has no name of its own below; the named parts keep theirs.
	OSDS_HITCH_SCOPE("tile streaming, the rest");
	FVector Velocity;
	FVector Focus = CurrentFocus(Velocity);

	// The origin is a tile corner, so a rebase distance under a tile diagonal would ask
	// for the tile the origin is already on: never broadcast a zero offset.
	if (FVector::Dist2D(Focus, FVector::ZeroVector) > RebaseDistanceM * 100.0 && Frame.TileAtWorldCm(Focus) != Frame.OriginTile)
	{
		Rebase(Frame.TileAtWorldCm(Focus));
		Focus = CurrentFocus(Velocity);
	}

	const FVector2d FocusTile = Frame.WorldCmToTileCoord(FVector2d(Focus.X, Focus.Y));
	// Where the car will be when a tile asked for now is ready with 4 s to spare, after waiting
	// for one load slot (2 x load + 4 s; at least 5 s, as before). The tile manager follows the
	// line out to MaxRouteReach tiles, so the faster the car, the farther ahead tiles start.
	// Blend in the distance floor once velocity gives a stable heading.
	const double SpeedCm = Velocity.Size2D();
	const double AheadS = SpeedCm > 1.0 ? FOsdsTileManager::LookAheadM(SpeedCm * 0.01, LoadSecondsMean, LookAheadMarginSeconds) * 100.0 / SpeedCm : 0.0;
	const FVector2d Ahead = Frame.WorldCmToTileCoord(FVector2d(Focus.X + Velocity.X * AheadS, Focus.Y + Velocity.Y * AheadS));
	const bool bRoadAhead = CVarRoadAhead.GetValueOnGameThread() != 0;
	Manager.bRetryRouteSoon = bRoadAhead;
	if (const double Clock = FPlatformTime::Seconds(); Clock >= RoadAskedAt)
	{
		// Once a second: at 320 km/h that is a fifth of a tile. Under 2 m/s the car has no way yet.
		OSDS_HITCH_SCOPE("road ahead followed");
		RoadAskedAt = Clock + 1.0;
		Manager.SetRoad(bRoadAhead && SpeedCm > 200.0
			? RoadAhead(Focus, FVector2d(Velocity.X, Velocity.Y) / SpeedCm, (Manager.MaxRouteReach + 2) * Frame.TileSizeM) : TArray<FVector2d>());
	}
	Manager.SetFocus(FocusTile, Ahead);
	// A standing car is about to drive the way it faces.
	OsdsGroundUpscale::SetFocus(FocusTile, SpeedCm > 1.0 ? Ahead : FocusTile + 2.0 * StartHeading);
	OsdsStatePhotos::SetFocus(FocusTile);

	// The ground photographs are asked for before the tiles are built, those ahead of the car first.
	if (bUseHelper && Atlas.IsValid() && Atlas->GetConfig().IsConfigured())
	{
		OSDS_HITCH_SCOPE("ground photographs asked for");
		const TPair<FIntPoint, FIntPoint> At(FIntPoint(FMath::FloorToInt(FocusTile.X), FMath::FloorToInt(FocusTile.Y)),
			FIntPoint(FMath::FloorToInt(Ahead.X), FMath::FloorToInt(Ahead.Y)));
		if (At != PhotosAskedAt)
		{
			PhotosAskedAt = At;
			TArray<FIntPoint> Photos = OsdsGroundSkin::Around(FocusTile, Ahead);
			for (const FIntPoint& Tile : Manager.GetHeld()) Photos.AddUnique(Tile);
			OsdsGroundSkin::Want(Photos, Atlas->GetConfig().CacheDir);
		}
		// The states' own take their servers 10 to 18 s each: along the whole way the car is about to drive, once a second.
		if (SpeedCm > 200.0) PhotosWay = FVector2d(Velocity.X, Velocity.Y) / SpeedCm;
		if (const double Clock = FPlatformTime::Seconds(); OsdsStatePhotos::IsOn() && Clock >= PhotosWantedAt)
		{
			PhotosWantedAt = Clock + 1.0;
			OsdsStatePhotos::Want(WayAhead(Focus, FocusTile, SpeedCm * 0.01, Ahead), Atlas->GetConfig());
		}
	}

	for (const FIntPoint& Tile : Manager.TakeEvictions())
	{
		OSDS_HITCH_SCOPE("tiles evicted");
		RemoveTile(Tile);
	}
	const double Now = FPlatformTime::Seconds();
	for (const FOsdsTileJobTicket& Ticket : Manager.TakeRequests(Now))
	{
		Launch(Ticket);
	}

	// Install at most one finished tile per frame (mesh sections and collision are game-thread work).
	TSharedPtr<FResult, ESPMode::ThreadSafe> Result;
	int32 Installed = 0;
	auto NextResult = [this](TSharedPtr<FResult, ESPMode::ThreadSafe>& Out)
	{
		if (Deferred.IsValid()) { Out = MoveTemp(Deferred); Deferred.Reset(); return true; }
		return Inbox->Queue.Dequeue(Out);
	};
	// The tiles' remaining install steps, about 6 ms a frame (at least one step). While a start waits nobody drives and a
	// frame behind the loading screen is long anyway (55 to 62 ms in Kansas, 2026-12-22): more of each frame goes to them.
	double InstallBudget = bStartPending ? FMath::Max(StartInstallMs(), 6.0) : 6.0;
	for (const TPair<FIntPoint, TObjectPtr<AOsdsWorldTile>>& Pair : Tiles)
	{
		if (InstallBudget <= 0.0) break;
		if (Pair.Value && Pair.Value->HasPendingInstall()) InstallBudget -= FMath::Max(Pair.Value->ContinueInstall(InstallBudget), 0.01);
	}
	// One line for each tile a car can now stand on and that looks finished: where its time went.
	for (const TPair<FIntPoint, TObjectPtr<AOsdsWorldTile>>& Pair : Tiles)
	{
		FOsdsTileTimes Done;
		if (Pair.Value && Pair.Value->TakeTimes(Done)) UE_LOG(LogOsdsWorld, Display, TEXT("%s"), *Done.Line(OsdsTileName(Pair.Key)));
	}
	// A tile still finishing its install steps holds the next one back: one at a time. One that only waits for its models does not.
	bool bBusy = false;
	for (const TPair<FIntPoint, TObjectPtr<AOsdsWorldTile>>& Pair : Tiles) bBusy |= Pair.Value && Pair.Value->HasInstallWork();
	while (!bBusy && Installed < 1 && NextResult(Result))
	{
		if (!Result.IsValid()) continue;
		if (const double* Started = LaunchedAt.Find(Result->Ticket.Serial))
		{
			// A running mean of the load time (helper fetch, worker build; not the install queue),
			// 0.5-20 s (the look-ahead caps at one tile past the ring anyway).
			if (Result->FinishedAt > *Started) LoadSecondsMean = FMath::Clamp(0.8 * LoadSecondsMean + 0.2 * (Result->FinishedAt - *Started), 0.5, 20.0);
			LaunchedAt.Remove(Result->Ticket.Serial);
		}
		if (Result->AerialPixels.Num() > 0 && !Resources->FindAerial(Result->AerialKey))
		{
			OSDS_HITCH_SCOPE("tile photograph upload");
			// The photograph gets a frame of its own (its upload); the tile installs next frame.
			if (Result->AerialMips.Num() > 0)
			{
				Resources->AddAerialMips(Result->AerialKey, MoveTemp(Result->AerialMips), Result->AerialWidth, Result->AerialHeight);
			}
			else
			{
				Resources->AddAerial(Result->AerialKey, Result->AerialPixels, Result->AerialWidth, Result->AerialHeight);
			}
			Result->AerialPixels.Empty();
			Deferred = Result;
			break;
		}
		if (Result->Photo16Mips.Num() > 0 && !Resources->FindAerial(Result->Photo16Key))
		{
			OSDS_HITCH_SCOPE("tile photograph upload");
			// Its own upload frame too.
			Resources->AddAerialMips(Result->Photo16Key, MoveTemp(Result->Photo16Mips), Result->Photo16Size, Result->Photo16Size);
			Result->Photo16Mips.Empty();
			Deferred = Result;
			break;
		}
		const bool bOk = Result->Build.IsValid() && Result->Error.IsEmpty();
		if (!Manager.Complete(Result->Ticket, bOk, Now))
		{
			if (bOk) ++ResultsRejected;
			else
			{
				if (Result->Ticket.Generation == Manager.GetGeneration()) ++TilesFailed;
				UE_LOG(LogOsdsWorld, Warning, TEXT("Tile %s failed: %s"), *OsdsTileName(Result->Ticket.Tile), *Result->Error);
			}
			continue;
		}
		const FIntPoint TileId = Result->Ticket.Tile;
		Result->Times.Lap(EOsdsTilePart::Inbox);
		Result->Times.Triangles = Result->Build->NumTriangles();
		FActorSpawnParameters Params;
		Params.Owner = this;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AOsdsWorldTile* Tile = GetWorld()->SpawnActor<AOsdsWorldTile>(AOsdsWorldTile::StaticClass(), Frame.TileOriginCm(TileId), FRotator::ZeroRotator, Params);
		if (!Tile) continue;
#if WITH_EDITOR
		Tile->SetActorLabel(FString::Printf(TEXT("Tile_%s"), *OsdsTileName(TileId)));
#endif
		UTexture2D* Aerial = Resources->FindAerial(Result->AerialKey);
		UTexture2D* Photo16 = Result->Photo16Key.IsEmpty() ? nullptr : Resources->FindAerial(Result->Photo16Key);
		const FOsdsTileBuild& B = *Result->Build;
		UE_LOG(LogOsdsWorld, Display, TEXT("Tile %s: %d ribbons, %d stations, %d markings, %d stop signs, %d triangles, %d ground vertices conditioned, heights %.2f..%.2f m, built in %.0f ms%s"),
			*OsdsTileName(TileId), B.Roads.Ribbons.Num(), B.Roads.NumStations(), B.MarkingQuads, B.StopSigns, B.NumTriangles(), B.ConditionedVertices,
			B.MinHeightM, B.MaxHeightM, B.BuildMs, Photo16 ? (Photo16->GetSizeX() > 1024 ? TEXT(", ground skin") : TEXT(", aerial 0.5 m")) : (Aerial ? TEXT(", aerial") : TEXT("")));
		Tile->KeepTimes(Result->Times);
		Tile->Install(Result->Build.ToSharedRef(), Resources, Aerial, true, Photo16);
		if (!bStartPending) Tile->DropRoadTops();
		Tiles.Add(TileId, Tile);
		// The finished roads against the finished tiles beside this one, however each was built (#290).
		for (const FIntPoint Step : { FIntPoint(1, 0), FIntPoint(-1, 0), FIntPoint(0, 1), FIntPoint(0, -1) })
		{
			const AOsdsWorldTile* Beside = GetTile(TileId + Step);
			if (!Beside || !Beside->GetBuild()) continue;
			OSDS_HITCH_SCOPE("tile edges compared");
			const FOsdsBorderCheck Seam = OsdsTileBuilder::CheckBorder(B, *Beside->GetBuild());
			if (Seam.Ends.Met + Seam.Alone + Seam.Over == 0) continue;
			const FString Line = FString::Printf(TEXT("Tile %s seams with %s: %d roads meet, worst step %.1f cm at (%.0f, %.0f) m, width %.2f m apart; %d road ends with no road across and %d edges of roads along it, worst %.1f cm at (%.0f, %.0f) m; ground apart by up to %.1f cm at (%.0f, %.0f) m; sideways: middles up to %.1f cm apart, paved edges up to %.1f cm at (%.0f, %.0f) m"),
				*OsdsTileName(TileId), *OsdsTileName(TileId + Step), Seam.Ends.Met, Seam.Ends.WorstStepM * 100.0, Seam.Ends.WorstP.X, Seam.Ends.WorstP.Y, Seam.Ends.WorstWidthM,
				Seam.Alone, Seam.Over, Seam.WorstLooseM * 100.0, Seam.WorstLooseP.X, Seam.WorstLooseP.Y,
				Seam.WorstGroundM * 100.0, Seam.WorstGroundP.X, Seam.WorstGroundP.Y,
				Seam.WorstMiddleM * 100.0, Seam.WorstSideM * 100.0, Seam.WorstSideP.X, Seam.WorstSideP.Y);
			// The road docs' limit (paved_joins, max_step_m): no step over 2 cm.
			if (Seam.WorstM() > 0.02)
			{
				UE_LOG(LogOsdsWorld, Warning, TEXT("%s"), *Line);
			}
			else
			{
				UE_LOG(LogOsdsWorld, Display, TEXT("%s"), *Line);
			}
		}
		if (B.Buildings > 0)
		{
			for (int32 DY = -1; DY <= 1; ++DY)
			for (int32 DX = -1; DX <= 1; ++DX)
			{
				if (DX == 0 && DY == 0) continue;
				if (AOsdsWorldTile* Neighbour = GetTile(TileId + FIntPoint(DX, DY))) Neighbour->CullPalmsAgainst(B);
			}
		}
		++TilesInstalled;
		++Installed;
	}

	UpdateFallbackGround(Focus);

	// Photographs no tile uses any more are released.
	if (Installed > 0)
	{
		OSDS_HITCH_SCOPE("photographs let go");
		TSet<FString> Keep;
		for (const auto& Pair : Tiles)
		{
			if (!Pair.Value || !Pair.Value->GetBuild()) continue;
			Keep.Add(Pair.Value->GetBuild()->AerialKey);
			// The tile's own photograph too: let go here, a sharper one that came later found nothing to replace.
			Keep.Add(FString::Printf(TEXT("a16-%d-%d.jpg"), Pair.Key.X, Pair.Key.Y));
		}
		Resources->TrimAerials(Keep);
	}
}

void AOsdsWorldStreamer::UpdateFallbackGround(const FVector& AtCm)
{
	// Every tile of the ring round the car with no collision yet (loading, or its load failed)
	// gets a flat slab, so the car never falls through a hole; it goes when the tile's own
	// collision is ready (OsdsFallbackGround). Collision only: nothing is drawn.
	OSDS_HITCH_SCOPE("fallback ground");
	const FIntPoint Here = Frame.TileAtWorldCm(AtCm);
	const int32 R = FMath::Max(1, RingRadius);
	// The tile's own collision, not IsGroundReady: that waits for the slab to go, which is done here.
	auto Ready = [this](const FIntPoint& T) -> const FOsdsTileBuild*
	{
		const AOsdsWorldTile* Tile = GetTile(T);
		return Tile && Tile->IsCollisionReady() ? Tile->GetBuild() : nullptr;
	};
	TSet<FIntPoint> Need;
	for (int32 dy = -R; dy <= R; ++dy)
	for (int32 dx = -R; dx <= R; ++dx)
	{
		const FIntPoint T = Here + FIntPoint(dx, dy);
		if (!Ready(T)) Need.Add(T);
	}
	for (auto It = FallbackGround.CreateIterator(); It; ++It)
	{
		if (Need.Contains(It.Key())) continue;
		if (It.Value()) It.Value()->DestroyComponent();
		It.RemoveCurrent();
	}
	const double HalfCm = Frame.TileSizeM * 50.0;
	for (const FIntPoint& T : Need)
	{
		if (TObjectPtr<UBoxComponent>* Existing = FallbackGround.Find(T))
		{
			// Neighbours built since: the slab takes their edge height, but never moves under the car.
			if (*Existing && T != Here)
			{
				const double H = OsdsFallbackGround::HeightM(T, Ready, AtCm.Z / 100.0 - 0.5);
				const FVector L = (*Existing)->GetComponentLocation();
				if (FMath::Abs(H * 100.0 - 100.0 - L.Z) > 25.0) (*Existing)->SetWorldLocation(FVector(L.X, L.Y, H * 100.0 - 100.0));
			}
			continue;
		}
		int32 Neighbours = 0;
		// Without a built neighbour: half a metre under the car (it stands on the start tile's slab).
		const double HeightM = OsdsFallbackGround::HeightM(T, Ready, AtCm.Z / 100.0 - 0.5, &Neighbours);
		UBoxComponent* Slab = NewObject<UBoxComponent>(this);
		Slab->SetMobility(EComponentMobility::Movable);
		Slab->SetBoxExtent(FVector(HalfCm, HalfCm, 100.0));
		Slab->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
		Slab->SetHiddenInGame(true);
		Slab->RegisterComponent();
		const FVector O = Frame.TileOriginCm(T);
		Slab->SetWorldLocation(FVector(O.X + HalfCm, O.Y + HalfCm, HeightM * 100.0 - 100.0));
		FallbackGround.Add(T, Slab);
		UE_LOG(LogOsdsWorld, Display, TEXT("Fallback ground under tile %s at %.2f m (%d built neighbours)"), *OsdsTileName(T), HeightM, Neighbours);
	}
}
