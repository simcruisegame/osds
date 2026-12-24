// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsGameMode.h"
#include "Gameplay/OsdsRaceSubsystem.h"

#include "World/OsdsTracks.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsEnvironmentSubsystem.h"
#include "Flight/OsdsSportJetPawn.h"
#include "GameFramework/Pawn.h"
#include "Gameplay/OsdsDriveCapture.h"
#include "Gameplay/OsdsDriveTest.h"
#include "Gameplay/OsdsHUD.h"
#include "Gameplay/OsdsLatencyProbe.h"
#include "Gameplay/OsdsSoak.h"
#include "Gameplay/OsdsPlaceholderVehicle.h"
#include "Gameplay/OsdsPlayerCameraManager.h"
#include "Gameplay/OsdsPlayerController.h"
#include "Gameplay/OsdsPreferences.h"
#include "Gameplay/OsdsLogbook.h"
#include "Gameplay/OsdsStartScreen.h"
#include "Gameplay/OsdsPreflight.h"
#include "Gameplay/OsdsCarParade.h"
#include "Gameplay/OsdsCockpitTest.h"
#include "Gameplay/OsdsPadReview.h"
#include "Gameplay/OsdsVehicleControl.h"
#include "Gameplay/OsdsViewCheck.h"
#include "Live/OsdsNeuralDetail.h"
#include "World/OsdsGroundUpscale.h"
#include "Live/OsdsSavedPlaces.h"
#include "Async/Async.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "HAL/IConsoleManager.h"
#include "Vehicle/OsdsCarPicker.h"
#include "Misc/Parse.h"
#include "OsdsGameInstance.h"
#include "Vehicle/CarDefinitionLoader.h"
#include "Vehicle/OsdsUnits.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"
#include "Misc/App.h"
#include "Presentation/OsdsCarAssets.h"
#include "Presentation/OsdsCarMirror.h"
#include "Presentation/OsdsGlassRain.h"
#include "Presentation/OsdsCarClock.h"
#include "Presentation/OsdsCarMaterialLibrary.h"
#include "Presentation/OsdsCarTextures.h"
#include "Presentation/OsdsLowBeamPattern.h"
#include "World/OsdsWorldTile.h"
#include "World/OsdsBridges.h"
#include "World/OsdsGuardRails.h"
#include "World/OsdsLife.h"
#include "World/OsdsPeople.h"
#include "World/OsdsHitch.h"
#include "World/OsdsMemoryLine.h"
#include "World/OsdsRegionalTerrain.h"
#include "World/OsdsSignals.h"
#include "World/OsdsStartPick.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTrees.h"
#include "World/OsdsGrassField.h"
#include "Presentation/OsdsCarAssets.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldSubsystem.h"

#include <atomic>

DEFINE_LOG_CATEGORY_STATIC(LogOsdsDrive, Log, All);

namespace
{
	/** How far from the start point the start road may be. */
	constexpr double StartSearchRadiusM = 900.0;
	/** How far a recover looks for a road. */
	constexpr double RecoverSearchRadiusM = 250.0;
	/** The car is placed this far above the road and settles onto its springs. */
	constexpr double SpawnLiftCm = 3.0;

	bool ParseLatLon(const FString& Text, double& OutLat, double& OutLon)
	{
		TArray<FString> Parts;
		Text.ParseIntoArray(Parts, TEXT(","));
		if (Parts.Num() != 2 || !Parts[0].IsNumeric() || !Parts[1].IsNumeric())
		{
			return false;
		}
		OutLat = FCString::Atod(*Parts[0]);
		OutLon = FCString::Atod(*Parts[1]);
		return true;
	}

	/** The bundled offline place (its tiles ship in data/tiles). */
	bool IsBundledPlace(const FOsdsPlace& Place)
	{
		const FOsdsPlace Bundled = OsdsPlaces::Fallback();
		return FMath::Abs(Place.Lat - Bundled.Lat) < 1e-4 && FMath::Abs(Place.Lon - Bundled.Lon) < 1e-4;
	}

	/** A normal drive starts on a random pool road; checks, captures and previews start on the bundled streets. */
	bool WantsRandomStart(const TCHAR* Cmd, bool bConfigDefault)
	{
		if (FParse::Param(Cmd, TEXT("OsdsRandomStart"))) return true;
		static const TCHAR* BundledFlags[] = {
			TEXT("OsdsBundledStart"), TEXT("OsdsDriveCapture"), TEXT("OsdsDriveTest"), TEXT("OsdsShellSelfTest"),
			TEXT("OsdsShellCapture"), TEXT("OsdsLab"), TEXT("OsdsLatencyProbe"),
		};
		for (const TCHAR* Flag : BundledFlags)
		{
			if (FParse::Param(Cmd, Flag)) return false;
		}
		FString Ignored;
		if (FParse::Value(Cmd, TEXT("OsdsPreview="), Ignored) || FParse::Value(Cmd, TEXT("OsdsDrivePerf="), Ignored)) return false;
		return bConfigDefault && !GIsAutomationTesting;
	}
}

static TAutoConsoleVariable<int32> CVarStartReport(TEXT("osds.Start.Report"), 1,
	TEXT("1: when the loading screen goes and when a drive ends, the log says what the start waited for and the longest freeze of each phase with its cause; 0: not."));
static TAutoConsoleVariable<int32> CVarHonestBar(TEXT("osds.Start.HonestBar"), 1,
	TEXT("1: the loading bar counts only what the car waits for (its tiles, the car models); 0: every tile that stands, as in 4.3."));

/** One search for the start place: what it reads, then what it found (read only once bDone). */
struct AOsdsGameMode::FStartSearch
{
	TArray<TSharedPtr<FOsdsTileBuild>> Keep;
	TArray<FOsdsStartTile> Tiles;
	FString RoadName;
	FVector NearCm = FVector::ZeroVector;
	double NamedRadiusM = 0.0, AnyRadiusM = 0.0, PreferredYawDeg = 0.0;

	/** On the named road (bNamed), and on any road (bAny): searched when there is no name or nothing on it. */
	bool bNamed = false, bAny = false;
	TArray<FOsdsStartPose> Named, Any;
	FString WhyNoneNamed, WhyNoneAny;
	double Ms = 0.0;
	/** How far the world's origin moved since the search began (game thread only): added to what it found. */
	FVector MovedCm = FVector::ZeroVector;
	std::atomic<bool> bDone{ false };
};

AOsdsGameMode::AOsdsGameMode()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PrePhysics;
	DefaultPawnClass = AOsdsPlaceholderVehicle::StaticClass();
	PlayerControllerClass = AOsdsPlayerController::StaticClass();
	HUDClass = AOsdsHUD::StaticClass();
}

UClass* AOsdsGameMode::GetDefaultPawnClassForController_Implementation(AController* InController)
{
	if (VehiclePawnClass.IsValid())
	{
		UClass* Loaded = VehiclePawnClass.TryLoadClass<APawn>();
		if (Loaded && Loaded->ImplementsInterface(UOsdsVehicleControl::StaticClass()))
		{
			return Loaded;
		}
		UE_LOG(LogOsdsDrive, Warning, TEXT("OSDS VehiclePawnClass %s is not a pawn implementing IOsdsVehicleControl; using the placeholder."),
			*VehiclePawnClass.ToString());
	}
	return Super::GetDefaultPawnClassForController_Implementation(InController);
}

AOsdsWorldStreamer* AOsdsGameMode::GetStreamer() const
{
	return Streamer.Get();
}

void AOsdsGameMode::InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage)
{
	Super::InitGame(MapName, Options, ErrorMessage);
	OsdsSavedPlaces::Start();
	// Decided here, not in StartPlay: the local player logs in (PostLogin ->
	// RestartPlayer) while the map loads, before StartPlay, and a world drive
	// must hold that player until the road under the car exists.
	const TCHAR* Cmd = FCommandLine::Get();
	// The car driven last (DrivingPreferences.gd "car") counts only while it is Drivable (ADR 0001);
	// -OsdsCar= reaches any Car file (tests and Benches).
	FString Override;
	FParse::Value(Cmd, TEXT("OsdsCar="), Override);
	const UOsdsGameInstance* Garage = GetGameInstance<UOsdsGameInstance>();
	CarId = OsdsCarPicker::ChooseStartCar(OsdsPreferences::GetString(TEXT("car"), FString()),
		Garage ? Garage->GetAvailableCarIds() : TArray<FString>(), Override, StartCarId);
	// The lighting lab builds its own street, and -OsdsNoWorld drives the loaded map.
	bWorldDrive = GetWorld() && GetWorld()->IsGameWorld()
		&& !FParse::Param(Cmd, TEXT("OsdsNoWorld")) && !FParse::Param(Cmd, TEXT("OsdsLab"));
	bStartScreen = bWorldDrive && GetWorld()->WorldType == EWorldType::Game && OsdsStartScreen::WantsNow();
}

void AOsdsGameMode::StartPlay()
{
	OsdsFramePacing::Apply();
	if (bWorldDrive)
	{
		BeginWorldDrive();
	}
	Super::StartPlay();
	if (!bWorldDrive && !PendingPlayers.IsEmpty())
	{
		// The world could not start: the held players drive the loaded map instead.
		TArray<TWeakObjectPtr<AController>> Held = MoveTemp(PendingPlayers);
		for (const TWeakObjectPtr<AController>& Weak : Held)
		{
			if (AController* Player = Weak.Get())
			{
				Super::RestartPlayer(Player);
			}
		}
	}
}

void AOsdsGameMode::BeginWorldDrive()
{
	UWorld* World = GetWorld();
	UOsdsWorldSubsystem* Worlds = World->GetSubsystem<UOsdsWorldSubsystem>();
	if (!Worlds)
	{
		bWorldDrive = false;
		return;
	}
	const TCHAR* Cmd = FCommandLine::Get();

	// Where this drive begins (Drive.gd plan_start): a chosen point, else a seeded random
	// start-pool road in normal play, else the bundled place, which checks and captures use
	// so their runs repeat.
	int32 Seed = 0;
	if (FParse::Value(Cmd, TEXT("OsdsStartSeed="), Seed)) StartRng.Initialize(Seed);
	else StartRng.GenerateNewSeed();
	FOsdsPlace First = OsdsPlaces::Fallback();
	First.Street = StartRoad;
	FString Mode = TEXT("bundled");
	FString Start;
	double Lat = 0.0, Lon = 0.0;
	// -OsdsStart=lat,lon[,bearing]: a third field faces the car that way (degrees from north), for
	// captures that must repeat a framing (lab/look: the matched chase frames).
	double StartBearing = -1.0;
	if (FParse::Value(Cmd, TEXT("OsdsStart="), Start, /*bShouldStopOnSeparator=*/ false))
	{
		TArray<FString> Parts;
		Start.ParseIntoArray(Parts, TEXT(","));
		if (Parts.Num() == 3 && Parts[2].IsNumeric())
		{
			StartBearing = FMath::Fmod(FCString::Atod(*Parts[2]) + 360.0, 360.0);
			Start = Parts[0] + TEXT(",") + Parts[1];
		}
	}
	if (!Start.IsEmpty() && ParseLatLon(Start, Lat, Lon))
	{
		First = FOsdsPlace::Make(Lon, Lat, FString::Printf(TEXT("%.5f, %.5f"), Lat, Lon), FString(), StartBearing);
		Mode = TEXT("chosen");
	}
	else if (WantsRandomStart(Cmd, bRandomStart))
	{
		StartPool = OsdsPlaces::LoadStartPool();
		StartChain = OsdsPlaces::Sequence(StartPool, StartRng, 1 + OsdsPlaces::Retries);
		if (!StartChain.IsEmpty())
		{
			First = StartChain[0];
			StartChain.RemoveAt(0);
			bStartLaunch = true;
			Mode = TEXT("random");
		}
		// With the start screen: where the last drive ended loads behind it, so Continue waits no longer than a
		// random start. The random roads stay behind it, in case it does not load.
		const TOptional<FOsdsLastPlace>& Last = FOsdsLogbook::Get().GetLastPlace();
		if (bStartScreen && Last.IsSet())
		{
			if (bStartLaunch) StartChain.Insert(First, 0);
			const FOsdsTrack* LastTrack = Last->TrackId.IsEmpty() ? nullptr : OsdsTracks::Find(Last->TrackId);
			if (LastTrack)
			{
				First = OsdsTracks::ToPlace(*LastTrack);
				OsdsTracks::SetChosen(LastTrack->Id);
			}
			else First = FOsdsPlace::Make(Last->Lon, Last->Lat, Last->Title.IsEmpty() ? FString(TEXT("Where you stopped")) : Last->Title, FString(), FMath::Fmod(Last->BearingDeg + 360.0, 360.0));
			bStartLaunch = true;
			bContinuing = true;
			Mode = TEXT("continue");
		}
	}
	// A race track by its id in data/tracks/tracks.json (-OsdsTrack=daytona): its start/finish line,
	// facing the racing direction, as the pause menu's Race tracks list starts it.
	FString TrackId;
	if (FParse::Value(Cmd, TEXT("OsdsTrack="), TrackId))
	{
		const FOsdsTrack* Track = OsdsTracks::Find(TrackId);
		if (Track)
		{
			// -OsdsTrackAt=M starts M metres round the course from the line, facing along it (a corner
			// for a matched capture; the course runs in the racing direction).
			FOsdsTrack At = *Track;
			double AheadM = 0.0;
			if (FParse::Value(Cmd, TEXT("OsdsTrackAt="), AheadM) && AheadM > 0.0 && Track->CourseLonLat.Num() > 2)
			{
				const TArray<FVector2d>& C = Track->CourseLonLat;
				const double MPerLat = 110540.0, MPerLon = 111320.0 * FMath::Cos(FMath::DegreesToRadians(Track->StartLat));
				auto Metres = [&](const FVector2d& A, const FVector2d& B) { return FVector2d((B.X - A.X) * MPerLon, (B.Y - A.Y) * MPerLat); };
				int32 I = 0;
				double Best = TNumericLimits<double>::Max();
				for (int32 k = 0; k < C.Num(); ++k)
				{
					const double D = Metres(FVector2d(Track->StartLon, Track->StartLat), C[k]).SquaredLength();
					if (D < Best) { Best = D; I = k; }
				}
				double Left = AheadM;
				for (int32 Step = 0; Step < C.Num(); ++Step)
				{
					const FVector2d& A = C[I];
					const FVector2d& B = C[(I + 1) % C.Num()];
					const FVector2d Seg = Metres(A, B);
					const double Len = Seg.Length();
					if (Len > 1e-3 && Left <= Len)
					{
						const FVector2d P = A + (B - A) * (Left / Len);
						At.StartLon = P.X;
						At.StartLat = P.Y;
						At.bHasBearing = true;
						At.BearingDeg = FMath::Fmod(FMath::RadiansToDegrees(FMath::Atan2(Seg.X, Seg.Y)) + 360.0, 360.0);
						break;
					}
					Left -= Len;
					I = (I + 1) % C.Num();
				}
				UE_LOG(LogOsdsDrive, Display, TEXT("Track start %.0f m round the course: %.6f,%.6f bearing %.0f"), AheadM, At.StartLat, At.StartLon, At.BearingDeg);
			}
			First = OsdsTracks::ToPlace(At);
			OsdsTracks::SetChosen(Track->Id);
			Mode = TEXT("track");
		}
		else UE_LOG(LogOsdsDrive, Warning, TEXT("No race track '%s' in %s"), *TrackId, *OsdsTracks::DataPath());
	}
	FString Road;
	if (FParse::Param(Cmd, TEXT("OsdsSportJet")))
	{
		bSportJet = true;
		bStartLaunch = false;
		StartChain.Reset();
		First = FOsdsPlace::Make(AOsdsSportJetPawn::StartLongitude, AOsdsSportJetPawn::StartLatitude, TEXT("Salina Regional Airport, Kansas"));
		Mode = TEXT("sport-jet");
	}
	if (FParse::Value(Cmd, TEXT("OsdsStartRoad="), Road))
	{
		First.Street = Road;
	}
	// Checks parse this line (Drive.gd: "START <mode> seed=<n> <title>").
	UE_LOG(LogOsdsDrive, Display, TEXT("START %s seed=%d %s"), *Mode, StartRng.GetInitialSeed(), *First.Title);

	// The world subsystem may already have started a place from the command line.
	AOsdsWorldStreamer* Existing = Worlds->GetStreamer();
	const bool bSamePlace = Existing && Existing->GetFrame().IsValid()
		&& Existing->GetFrame().OriginTile == FOsdsWorldFrame::ForPlace(First.Lon, First.Lat).OriginTile;
	Streamer = Existing ? Existing : Worlds->StartDrive(First.Lon, First.Lat, First.Title);
	if (!Streamer.IsValid())
	{
		UE_LOG(LogOsdsDrive, Error, TEXT("Could not start the world stream; driving the loaded map."));
		bWorldDrive = false;
		return;
	}
	Streamer->OnRebased.AddUObject(this, &AOsdsGameMode::HandleRebased);
	BeginTravel(First, Existing != nullptr && !bSamePlace);

	// The land to the horizon round wherever the car is (needs the helper; drawn runs only).
	if (FApp::CanEverRender() && !FParse::Param(Cmd, TEXT("OsdsNoLandscape")))
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		if (AOsdsRegionalTerrain* Land = World->SpawnActor<AOsdsRegionalTerrain>(AOsdsRegionalTerrain::StaticClass(), FTransform::Identity, Params))
		{
			Land->Streamer = Streamer;
			StartLand = Land;
			Land->AddTickPrerequisiteActor(Streamer.Get());
		}
	}
	// Trees anywhere, from the canopy height map (needs the helper; drawn runs only).
	if (FApp::CanEverRender() && !FParse::Param(Cmd, TEXT("OsdsNoTrees")))
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		if (AOsdsTrees* Trees = World->SpawnActor<AOsdsTrees>(AOsdsTrees::StaticClass(), FTransform::Identity, Params))
		{
			Trees->Streamer = Streamer;
			StartTrees = Trees;
		}
	}
	// Grass blades round the camera, the kind each place grows (OsdsGrass; drawn runs only).
	if (FApp::CanEverRender() && !FParse::Param(Cmd, TEXT("OsdsNoGrass")))
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		if (AOsdsGrassField* Grass = World->SpawnActor<AOsdsGrassField>(AOsdsGrassField::StaticClass(), FTransform::Identity, Params))
		{
			Grass->Streamer = Streamer;
		}
	}
	// The minds of people and animals (osds.Life.Brain); people tick after it.
	AOsdsLife* Life = nullptr;
	if (FApp::CanEverRender())
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Life = World->SpawnActor<AOsdsLife>(AOsdsLife::StaticClass(), FTransform::Identity, Params);
		if (Life) Life->Streamer = Streamer;
	}
	// People on busy sidewalks and at race tracks (drawn runs only).
	if (FApp::CanEverRender() && !FParse::Param(Cmd, TEXT("OsdsNoPeople")))
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		if (AOsdsPeople* People = World->SpawnActor<AOsdsPeople>(AOsdsPeople::StaticClass(), FTransform::Identity, Params))
		{
			People->Streamer = Streamer;
			People->Life = Life;
			if (Life) People->AddTickPrerequisiteActor(Life);
		}
	}
	// Guard rails where the ground falls away beside the road (AASHTO warrant).
	if (!FParse::Param(Cmd, TEXT("OsdsNoGuardRails")))
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		if (AOsdsGuardRails* Rails = World->SpawnActor<AOsdsGuardRails>(AOsdsGuardRails::StaticClass(), FTransform::Identity, Params))
		{
			Rails->Streamer = Streamer;
		}
	}
	// Traffic signals where two through roads cross.
	if (!FParse::Param(Cmd, TEXT("OsdsNoSignals")))
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		if (AOsdsSignals* Signals = World->SpawnActor<AOsdsSignals>(AOsdsSignals::StaticClass(), FTransform::Identity, Params))
		{
			Signals->Streamer = Streamer;
		}
	}
	// The structure under the mapped bridges: deck, parapets, piers.
	if (!FParse::Param(Cmd, TEXT("OsdsNoBridgeDecks")))
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		if (AOsdsBridges* Bridges = World->SpawnActor<AOsdsBridges>(AOsdsBridges::StaticClass(), FTransform::Identity, Params))
		{
			Bridges->Streamer = Streamer;
		}
	}

	if (FParse::Param(Cmd, TEXT("OsdsDriveCapture")))
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		World->SpawnActor<AOsdsDriveCapture>(AOsdsDriveCapture::StaticClass(), FTransform::Identity, Params);
	}
	if (FParse::Param(Cmd, TEXT("OsdsDriveTest")) || FParse::Param(Cmd, TEXT("OsdsDriveLog")))
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		World->SpawnActor<AOsdsDriveTest>(AOsdsDriveTest::StaticClass(), FTransform::Identity, Params);
	}
	FString PadReviewDir;
	if (FParse::Value(Cmd, TEXT("OsdsPadReview="), PadReviewDir) || FParse::Param(Cmd, TEXT("OsdsPadReview")))
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		World->SpawnActor<AOsdsPadReview>(AOsdsPadReview::StaticClass(), FTransform::Identity, Params);
	}
	OsdsCarParade::StartIfAsked(World);
	if (FParse::Param(Cmd, TEXT("OsdsCockpitTest")))
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		World->SpawnActor<AOsdsCockpitTest>(AOsdsCockpitTest::StaticClass(), FTransform::Identity, Params);
	}
	if (FParse::Param(Cmd, TEXT("OsdsPreflight")))
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		World->SpawnActor<AOsdsPreflight>(AOsdsPreflight::StaticClass(), FTransform::Identity, Params);
	}
	if (AOsdsViewCheck::IsRequested(Cmd))
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		World->SpawnActor<AOsdsViewCheck>(AOsdsViewCheck::StaticClass(), FTransform::Identity, Params);
	}
	if (FParse::Param(Cmd, TEXT("OsdsLatencyProbe")))
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		World->SpawnActor<AOsdsLatencyProbe>(AOsdsLatencyProbe::StaticClass(), FTransform::Identity, Params);
	}
	FString SoakMinutes;
	if (FParse::Value(Cmd, TEXT("OsdsSoak="), SoakMinutes))
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		World->SpawnActor<AOsdsSoak>(AOsdsSoak::StaticClass(), FTransform::Identity, Params);
	}
	UE_LOG(LogOsdsDrive, Display, TEXT("Drive at %s in %s: waiting for the tiles around the start"), *First.Title, *CarId);
}

void AOsdsGameMode::BeginTravel(const FOsdsPlace& Place, bool bRestartWorld)
{
	AOsdsWorldStreamer* Stream = Streamer.Get();
	if (!Stream)
	{
		return;
	}
	OsdsMemory::Ended(GetWorld()); // while the old drive's world still stands; nothing without a drive
	CurrentPlace = Place;
	StartRoadName = Place.Street;
	bCarPlaced = false;
	bWaitsForPhotos = false;
	Settle.Cancel();
	StartSearch.Reset(); // a search under way ends on its own copy of the old tiles
	bHasDriveStart = false;
	if (bRestartWorld) bContinuing = false;
	if (bRestartWorld)
	{
		Stream->StartAt(Place.Lon, Place.Lat, Place.Title);
	}
	StartCm = Stream->GetFrame().LonLatToWorldCm(Place.Lon, Place.Lat);
	RoadHuntOriginLonLat = FVector2d(Place.Lon, Place.Lat);
	RoadHuntStep = 0;
	Stream->SetFocus(StartCm, FVector::ZeroVector);
	WaitStartedSeconds = FPlatformTime::Seconds();
	LastMessageSeconds = -100.0;
	bStartCarBuilt = false;
	PrebuiltAtStart = PrebuiltModels;
	StartWait.Begin(WaitStartedSeconds);
	// A place that failed and the next one it tries are one wait for the player: only a drive ends a ledger.
	if (OsdsHitch::GetPhase() != OsdsHitch::EPhase::Loading)
	{
		if (OsdsHitch::GetPhase() == OsdsHitch::EPhase::Driving) ReportStart(TEXT("the drive ended"));
		OsdsHitch::Ledger().Reset();
	}
	OsdsHitch::SetPhase(OsdsHitch::EPhase::Loading);
	// The car's model and the traffic models start on worker threads now (glTF and rig, most of a
	// heavy model's time: the Miata's took 27.7 s on the game thread at Welch); the meshes are built
	// on the game thread later, while the start tiles load.
	OsdsCarAssets::PrepareAsync(CarId);
	for (const FString& Model : OsdsParkedCars::AllCarIds()) OsdsCarAssets::PrepareAsync(Model);

	// The sun and sky follow the place (unless the command line placed the observer).
	double CommandLineLat = 0.0;
	if (!FParse::Value(FCommandLine::Get(), TEXT("OsdsLat="), CommandLineLat))
	{
		if (UOsdsEnvironmentSubsystem* Environments = UOsdsEnvironmentSubsystem::Get(GetWorld()))
		{
			if (AOsdsEnvironment* Environment = Environments->GetEnvironment())
			{
				Environment->SetPlace(Place.Lat, Place.Lon, Environment->ElevationM);
			}
		}
	}
}

void AOsdsGameMode::HoldPlayers()
{
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		APlayerController* Player = It->Get();
		if (!Player) continue;
		if (APawn* Pawn = Player->GetPawn())
		{
			Player->UnPossess();
			Pawn->Destroy();
		}
		PendingPlayers.AddUnique(Player);
	}
	bCarPlaced = false;
	Settle.Cancel();
}

void AOsdsGameMode::TravelTo(const FOsdsPlace& Place)
{
	if (!bWorldDrive || !Streamer.IsValid() || !Place.IsValid())
	{
		return;
	}
	// A chosen place ends any start sequence (Drive.gd choose_place).
	StartChain.Reset();
	bStartLaunch = false;
	StartNote.Reset();
	bSportJet = false;
	HoldPlayers();
	UE_LOG(LogOsdsDrive, Display, TEXT("Travel to %s (%.5f, %.5f)%s"), *Place.Title, Place.Lat, Place.Lon,
		Place.Street.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" on %s"), *Place.Street));
	BeginTravel(Place, true);
	UpdateLoadingMessage();
}

void AOsdsGameMode::StartSportJet()
{
	const FOsdsPlace Airport = FOsdsPlace::Make(AOsdsSportJetPawn::StartLongitude, AOsdsSportJetPawn::StartLatitude, TEXT("Salina Regional Airport, Kansas"));
	if (!bWorldDrive || !Streamer.IsValid()) return;
	TravelTo(Airport);
	bSportJet = true;
}

bool AOsdsGameMode::SurpriseMe()
{
	if (StartPool.IsEmpty())
	{
		StartPool = OsdsPlaces::LoadStartPool();
	}
	TArray<FOsdsPlace> Picks = OsdsPlaces::Sequence(StartPool, StartRng, 1 + OsdsPlaces::Retries, CurrentPlace.Title);
	if (Picks.IsEmpty())
	{
		return false;
	}
	const FOsdsPlace First = Picks[0];
	Picks.RemoveAt(0);
	TravelTo(First);
	StartChain = MoveTemp(Picks);
	return true;
}

void AOsdsGameMode::TravelFailed(const FString& Reason)
{
	UE_LOG(LogOsdsDrive, Warning, TEXT("%s did not load: %s"), *CurrentPlace.Title, *Reason);
	if (!StartChain.IsEmpty())
	{
		const FOsdsPlace Next = StartChain[0];
		StartChain.RemoveAt(0);
		BeginTravel(Next, true);
		return;
	}
	StartNote = bStartLaunch
		? FString(TEXT("No random road loaded · starting in bundled Miami Beach (works offline)"))
		: FString::Printf(TEXT("%s did not load · back in bundled Miami Beach (works offline)"), *CurrentPlace.Title);
	bStartLaunch = false;
	bSportJet = false;
	UE_LOG(LogOsdsDrive, Display, TEXT("START fallback after: %s"), *Reason);
	FOsdsPlace Fallback = OsdsPlaces::Fallback();
	Fallback.Street = StartRoad;
	BeginTravel(Fallback, true);
}

bool AOsdsGameMode::WorldToLonLat(const FVector& WorldCm, double& OutLon, double& OutLat) const
{
	const AOsdsWorldStreamer* Stream = Streamer.Get();
	if (!Stream || !Stream->GetFrame().IsValid())
	{
		return false;
	}
	Stream->GetFrame().WorldCmToLonLat(WorldCm, OutLon, OutLat);
	return true;
}

void AOsdsGameMode::CycleCar(APlayerController* Player)
{
	APawn* Pawn = Player ? Player->GetPawn() : nullptr;
	const UOsdsGameInstance* GameInstance = GetGameInstance<UOsdsGameInstance>();
	if (!Pawn || !GameInstance || !bCarPlaced)
	{
		return;
	}
	const TArray<FString> Ids = GameInstance->GetAvailableCarIds(); // Drivable, in picker order
	if (Ids.Num() < 2)
	{
		return;
	}
	const int32 Index = Ids.IndexOfByKey(CarId);
	CarId = Ids[(Index + 1) % Ids.Num()];
	OsdsPreferences::SetString(TEXT("car"), CarId);
	RespawnCar(Player);
	if (AOsdsPlayerController* SimPlayer = Cast<AOsdsPlayerController>(Player))
	{
		const FOsdsCarDefinition* Car = GameInstance->FindCarDefinition(CarId);
		SimPlayer->ShowMessage(FString::Printf(TEXT("Car · %s"), Car ? *Car->Name : *CarId), 3.f);
	}
}

void AOsdsGameMode::RespawnCar(APlayerController* Player, const FString& NewCarId)
{
	APawn* Pawn = Player ? Player->GetPawn() : nullptr;
	if (!Pawn || !bCarPlaced)
	{
		return;
	}
	if (!NewCarId.IsEmpty())
	{
		CarId = NewCarId;
	}
	// The new car starts at rest where the old one stood, facing the same way.
	FVector Ground = Pawn->GetActorLocation();
	const FRotator Heading(0.0, Pawn->GetActorRotation().Yaw, 0.0);
	double Z = 0.0;
	if (const AOsdsVehicle* Vehicle = Cast<AOsdsVehicle>(Pawn); Vehicle && Vehicle->GetVehicleMovement())
	{
		// The ground under the body box, whatever it stands on (a road, the drive robot's pad).
		Ground -= Vehicle->GetActorQuat().RotateVector(FVector(0.0, 0.0,
			OsdsUnits::ToUnrealLength(Vehicle->GetVehicleMovement()->GetCarDefinition().CollisionShapeCenterYM)));
	}
	else if (AOsdsWorldStreamer* Stream = Streamer.Get(); Stream && Stream->SurfaceHeightAt(Ground, Z))
	{
		Ground.Z = Z;
	}
	Player->UnPossess();
	Pawn->Destroy();
	SpawnVehicleAt(Player, Ground, Heading);
}

void AOsdsGameMode::RestartPlayer(AController* NewPlayer)
{
	if (!bWorldDrive || !NewPlayer)
	{
		Super::RestartPlayer(NewPlayer);
		return;
	}
	if (bCarPlaced && NewPlayer->GetPawn())
	{
		return;
	}
	// The car waits until the road under it exists.
	PendingPlayers.AddUnique(NewPlayer);
	if (bCarPlaced)
	{
		TryPlacePendingPlayers();
	}
}

FOsdsStartParts AOsdsGameMode::CountStartParts() const
{
	FOsdsStartParts Parts;
	if (const AOsdsWorldStreamer* Stream = Streamer.Get()) Stream->CountStartTiles(StartCm, 1, Parts.Tiles, Parts.TilesTotal);
	Parts.ModelsTotal = 1 + FMath::Max(OsdsParkedCars::AllCarIds().Num() - PrebuiltAtStart, 0);
	Parts.Models = FMath::Min((bStartCarBuilt ? 1 : 0) + FMath::Max(PrebuiltModels - PrebuiltAtStart, 0), Parts.ModelsTotal);
	return Parts;
}

OsdsLoadingSteps::FSteps AOsdsGameMode::CountStartSteps() const
{
	OsdsStartProgress::FCount Tiles;
	if (const AOsdsWorldStreamer* Stream = Streamer.Get()) Tiles = Stream->CountStartStages(StartCm, GetStartRadius());
	OsdsLoadingSteps::FCarParts Car;
	if (!bSportJet)
	{
		const FOsdsStartParts Parts = CountStartParts();
		Car.Models = Parts.Models;
		Car.ModelsTotal = Parts.ModelsTotal;
		Car.bPictures = bStartCarBuilt && StartPictures.IsEmpty() && OsdsParkedCars::ArePicturesReady();
	}
	Car.bPlaced = bCarPlaced;
	return OsdsLoadingSteps::From(Tiles, bSportJet || !StartTrees.IsValid() ? -1 : StartTrees->AreModelsBuilt() ? 1 : 0, Car);
}

void AOsdsGameMode::ReportStart(const TCHAR* When) const
{
	if (CVarStartReport.GetValueOnGameThread() == 0) return;
	const OsdsHitch::FLedger& Ledger = OsdsHitch::Ledger();
	const AOsdsRegionalTerrain* Land = StartLand.Get();
	const bool bLandIn = Land && Land->GetShownRegion().X >= 0;
	UE_LOG(LogOsdsDrive, Display, TEXT("START REPORT (%s) %s: ready after %s; the land far away is %s"), When, *CurrentPlace.Title, *StartWait.Text(),
		bLandIn ? TEXT("there") : TEXT("NOT there yet"));
	for (const FString& Line : Ledger.Lines()) UE_LOG(LogOsdsDrive, Display, TEXT("START REPORT   %s"), *Line);
	if (const FString Text = OsdsHitch::FreezesText(); !Text.IsEmpty()) UE_LOG(LogOsdsDrive, Display, TEXT("START REPORT   %s"), *Text);
	FString File;
	if (!FParse::Value(FCommandLine::Get(), TEXT("OsdsFreezeReport="), File) || File.IsEmpty()) return;
	double AloneS = 0.0;
	const FOsdsStartWait::EGate Slowest = StartWait.Last(AloneS);
	int32 NoCause = 0;
	const FString Freezes = OsdsHitch::FreezesJson(NoCause);
	const FString Json = FString::Printf(
		TEXT("{\n  \"when\": \"%s\", \"place\": \"%s\", \"car\": \"%s\",\n  \"ready_s\": %s,\n  \"last\": \"%s\", \"last_alone_s\": %.2f, \"land_there\": %s,\n  \"phases\": %s,\n  \"freezes_without_cause\": %d, \"freezes\": %s\n}\n"),
		When, *OsdsHitch::JsonText(CurrentPlace.Title), *OsdsHitch::JsonText(CarId), *StartWait.Json(),
		Slowest == FOsdsStartWait::EGate::Count ? TEXT("") : FOsdsStartWait::Name(Slowest), AloneS, bLandIn ? TEXT("true") : TEXT("false"), *Ledger.Json(), NoCause, *Freezes);
	FFileHelper::SaveStringToFile(Json, *File, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
}

void AOsdsGameMode::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (bWorldDrive)
	{
		OsdsMemory::Ended(GetWorld());
		OsdsHitch::SaveFreezes(); // here and now: a worker may be stopped while the game closes
	}
	if (bWorldDrive && OsdsHitch::GetPhase() != OsdsHitch::EPhase::Off) ReportStart(TEXT("the game closed"));
	OsdsHitch::SetPhase(OsdsHitch::EPhase::Off);
	Super::EndPlay(EndPlayReason);
}

AOsdsGameMode::FLoading AOsdsGameMode::GetLoading() const
{
	FLoading L;
	L.Steps = CountStartSteps();
	L.bJet = bSportJet;
	L.RoadHuntStep = bCarPlaced ? 0 : RoadHuntStep;
	if (IsSettling())
	{
		L.Fraction = 1.f;
		if (CVarHonestBar.GetValueOnGameThread() != 0) L.Parts = CountStartParts();
		return L;
	}
	FOsdsNeuralDetail& Neural = FOsdsNeuralDetail::Get();
	const int32 Tiles = Streamer.IsValid() ? Streamer->NumTiles() : 0, Missing = Streamer.IsValid() ? Streamer->NumHeldMissing() : 0;
	float Roads = FMath::Clamp(static_cast<float>(Tiles) / FMath::Max(9, Tiles + Missing), 0.f, 1.f);
	if (CVarHonestBar.GetValueOnGameThread() != 0)
	{
		// Every tile that stood counted before, those further out too: the bar was full and its total grew while the start
		// still waited for a tile beside the car (the Miami causeway, about 42 s; "63 of 70, then 71 of 77").
		L.Parts = CountStartParts();
		Roads = L.Parts.Fraction();
	}
	if (!Neural.HasGpu())
	{
		L.Fraction = Roads;
		return L;
	}
	const int32 Waiting = Neural.NumWaiting() + OsdsGroundUpscale::NumWaiting();
	L.Photos = PhotosBefore == INDEX_NONE ? 0 : FMath::Max(0, Neural.NumDone() + OsdsGroundUpscale::NumDone() - PhotosBefore);
	L.PhotosTotal = L.Photos + Waiting;
	// The gate itself says it: after a sharpening at the place before this one the screen said "drive now" while the roads were still to come.
	L.bCanDrive = OsdsPhotoWait::OffersDrive(CVarHonestBar.GetValueOnGameThread() != 0, bWaitsForPhotos, SharpenSinceSeconds > 0.0);
	const float Sharp = L.PhotosTotal > 0 ? static_cast<float>(L.Photos) / L.PhotosTotal : 0.f;
	L.Fraction = L.bCanDrive ? 0.5f + 0.5f * Sharp : 0.5f * Roads;
	if (L.bCanDrive)
	{
		const double Cap = SharpenCapSeconds() - (FPlatformTime::Seconds() - SharpenSinceSeconds);
		L.SecondsLeft = FMath::Max(0.0, FMath::Min(Cap, Neural.NumWaiting() * Neural.SecondsEach() + OsdsGroundUpscale::NumWaiting() * OsdsGroundUpscale::SecondsEach()));
	}
	return L;
}

void AOsdsGameMode::UpdateLoadingMessage()
{
	const double Now = FPlatformTime::Seconds();
	if (Now - LastMessageSeconds < 2.0)
	{
		return;
	}
	LastMessageSeconds = Now;
	for (const TWeakObjectPtr<AController>& Weak : PendingPlayers)
	{
		if (AOsdsPlayerController* Player = Cast<AOsdsPlayerController>(Weak.Get()))
		{
			int32 Tiles = Streamer.IsValid() ? Streamer->NumTiles() : 0;
			const int32 Missing = Streamer.IsValid() ? Streamer->NumHeldMissing() : 0;
			int32 Total = FMath::Max(9, Tiles + Missing);
			if (const FOsdsStartParts Parts = CountStartParts(); CVarHonestBar.GetValueOnGameThread() != 0 && Parts.TilesTotal > 0)
			{
				Tiles = Parts.Tiles;
				Total = Parts.TilesTotal;
			}
			Player->ShowMessage(FString::Printf(TEXT("Building %s · %d of %d tiles"),
				Streamer.IsValid() ? *Streamer->GetTitle() : TEXT("the place"), FMath::Min(Tiles, Total), Total), 2.5f);
		}
	}
}

bool AOsdsGameMode::LaunchStartSearch(const AOsdsWorldStreamer& Stream, double NamedRadiusM, double AnyRadiusM, double PreferredYawDeg)
{
	const TSharedPtr<FStartSearch, ESPMode::ThreadSafe> Search = MakeShared<FStartSearch, ESPMode::ThreadSafe>();
	if (!GThreadPool || !Stream.ShareStartTiles(Search->Tiles, Search->Keep)) return false;
	Search->RoadName = StartRoadName;
	Search->NearCm = StartCm;
	Search->NamedRadiusM = NamedRadiusM;
	Search->AnyRadiusM = AnyRadiusM;
	Search->PreferredYawDeg = PreferredYawDeg;
	StartSearch = Search;
	// First in the queue: tiles further out may still be building.
	AsyncPool(*GThreadPool, [Search]()
	{
		const double Before = FPlatformTime::Seconds();
		FStartSearch& S = *Search;
		if (!S.RoadName.IsEmpty())
		{
			S.Named = OsdsStartPick::Candidates(S.Tiles, S.RoadName, S.NearCm, S.NamedRadiusM, S.PreferredYawDeg, 24, &S.WhyNoneNamed);
			S.bNamed = true;
		}
		if (S.Named.IsEmpty())
		{
			S.Any = OsdsStartPick::Candidates(S.Tiles, FString(), S.NearCm, S.AnyRadiusM, S.PreferredYawDeg, 24, &S.WhyNoneAny);
			S.bAny = true;
		}
		S.Ms = (FPlatformTime::Seconds() - Before) * 1000.0;
		S.bDone.store(true, std::memory_order_release);
	}, nullptr, EQueuedWorkPriority::Highest);
	return true;
}

bool AOsdsGameMode::TryPlacePendingPlayers()
{
	bWaitsForPhotos = false; // the gate below says it again on every frame that it holds
	PendingPlayers.RemoveAll([](const TWeakObjectPtr<AController>& Weak) { return !Weak.IsValid(); });
	if (PendingPlayers.IsEmpty())
	{
		return true;
	}
	AOsdsWorldStreamer* Stream = Streamer.Get();
	if (!Stream)
	{
		return false;
	}
	if (bSportJet)
	{
		return TryPlaceSportJet(*Stream);
	}
	const bool bFirstPlacement = !bCarPlaced;
	if (bFirstPlacement && PhotosBefore == INDEX_NONE) PhotosBefore = FOsdsNeuralDetail::Get().NumDone() + OsdsGroundUpscale::NumDone();
	Stream->HoldRoadTops();
	// Once the search for the start place runs, the wait for the tiles is over.
	if (bFirstPlacement && !StartSearch.IsValid())
	{
		Stream->SetFocus(StartCm, FVector::ZeroVector);
		if (CurrentPlace.bHasBearing) Stream->StartHeading = FVector2d(FMath::Sin(FMath::DegreesToRadians(CurrentPlace.BearingDeg)), -FMath::Cos(FMath::DegreesToRadians(CurrentPlace.BearingDeg)));
		// The start tiles first and together (the start tile and its corners at once); while they
		// are fetched and built, the player's car model, then the traffic and parked-car models
		// (one a frame): building a model holds the game thread (30 s for the Miatas' 38 MB on a
		// busy PC), and after the tiles it added all of that to the start (Detroit and Doraville,
		// 2026-11-14: placed after 98-100 s); the 1999 Miata also froze a packaged drive for 3.3 s
		// when its first car appeared. Background cars never take an unbuilt heavy model
		// (OsdsParkedCars::CarFor), so the list holds light models only.
		Stream->SetStartBoost(true);
		const bool bTilesUnderWay = Stream->NumTilesInFlight() >= 3 || FPlatformTime::Seconds() - WaitStartedSeconds > 4.0;
		bool bModelsReady = true;
		if (bStartCarBuilt)
		{
			// Every material a car can need, now and not at the first car that needs it: in the editor build making one redraws
			// the whole world (the first Model 3 in traffic made the mirror's and froze Daytona for 0.3 to 0.4 s, trace of 2026-12-21, #280).
			OSDS_HITCH_SCOPE("car materials and pictures");
			for (const EOsdsCarMaster Master : { EOsdsCarMaster::Opaque, EOsdsCarMaster::Masked, EOsdsCarMaster::Glass, EOsdsCarMaster::Ghost }) OsdsCarMaterials::GetMaster(Master);
			OsdsCarMirror::Get();
			OsdsGlassRain::GetMaterial();
			OsdsCarClock::Get();
			OsdsCarScreen::Get();
			const TArray<FString> Models = OsdsParkedCars::AllCarIds();
			// Each model only once its worker-thread part is done: Get would otherwise wait for it on
			// the game thread (the Miata: 29 s with the window not answering).
			if (PrebuiltModels < Models.Num() && OsdsCarAssets::IsReadyToGet(Models[PrebuiltModels]))
			{
				OSDS_HITCH_SCOPE("traffic model");
				const double ModelStart = FPlatformTime::Seconds();
				FString ModelError;
				OsdsCarAssets::Get(Models[PrebuiltModels], ModelError);
				UE_LOG(LogOsdsDrive, Display, TEXT("Traffic model %s built before the drive in %.2f s%s"), *Models[PrebuiltModels],
					FPlatformTime::Seconds() - ModelStart, ModelError.IsEmpty() ? TEXT("") : *(TEXT(": ") + ModelError));
				++PrebuiltModels;
			}
			// The player's car's pictures, about 8 ms a frame (at least one): the car took 85 to 116 ms for 12 of them in the frame
			// that placed it (the ovals of 2026-12-22).
			for (const double PicturesStart = FPlatformTime::Seconds(); !StartPictures.IsEmpty() && FPlatformTime::Seconds() - PicturesStart < 0.008; )
			{
				const FCarPicture Next = StartPictures.Pop();
				OsdsCarMaterials::LoadTexture(Next.File, Next.bSRGB, Next.bNormalMap);
			}
			bModelsReady = PrebuiltModels >= Models.Num() && OsdsParkedCars::ArePicturesReady() && StartPictures.IsEmpty();
		}
		else
		{
			bModelsReady = false;
		}
		const double Waited = FPlatformTime::Seconds() - WaitStartedSeconds;
		// The player's car once its worker-thread part (glTF and rig) is done; until then the loading
		// screen keeps drawing. Every Miata start froze the game for about 29 s here (Get waited on
		// the worker from the game thread), long enough for Windows to call it Not Responding.
		// Past the start timeout it is taken as it is.
		if (!bStartCarBuilt && (CarId.IsEmpty() || bTilesUnderWay) &&
			(OsdsCarAssets::IsReadyToGet(CarId) || FPlatformTime::Seconds() - WaitStartedSeconds > StartTimeoutSeconds))
		{
			bStartCarBuilt = true;
			OSDS_HITCH_SCOPE("the car's meshes");
			const double Before = FPlatformTime::Seconds();
			FString Error;
			const TSharedPtr<FOsdsBuiltCar> StartCar = CarId.IsEmpty() ? nullptr : OsdsCarAssets::Get(CarId, Error);
			// What attaching the car would load in the frame that places it: its pictures (a few a frame, above), and the
			// low beams' pattern, a material that the editor build makes, which redraws the whole world.
			StartPictures.Reset();
			if (StartCar.IsValid())
			{
				for (const OsdsCarTextures::FWanted& Picture : OsdsCarTextures::PicturesOf(*StartCar))
				{
					StartPictures.Add({ Picture.File, Picture.Kind == OsdsCarTextures::EKind::Colour, Picture.Kind == OsdsCarTextures::EKind::Normal });
				}
			}
			OsdsLowBeamPattern::Get();
			UE_LOG(LogOsdsDrive, Display, TEXT("The car's model (%s) built while %d start tiles load: %.1f s"), *CarId, Stream->NumTilesInFlight(), FPlatformTime::Seconds() - Before);
		}
		// A race track: its whole course, so no lap runs off the end of the built ground.
		Stream->HoldTrack(StartRoadName == OsdsTracks::RacewayStreet ? OsdsTracks::Chosen() : FString());
		const bool bStartTiles = Stream->AreTilesReadyAround(StartCm, 1), bTrackTiles = Stream->AreHeldTilesReady();
		const bool bTreeModels = !StartTrees.IsValid() || StartTrees->AreModelsBuilt();
		const bool bReady = bStartTiles && bTrackTiles && bModelsReady && bTreeModels;
		{
			using EGate = FOsdsStartWait::EGate;
			const double Now = FPlatformTime::Seconds();
			StartWait.Step(EGate::Tiles, bStartTiles, Now);
			if (Stream->NumHeld() > 0) StartWait.Step(EGate::Track, bTrackTiles, Now);
			StartWait.Step(EGate::CarModel, bStartCarBuilt, Now);
			StartWait.Step(EGate::TrafficModels, bStartCarBuilt && PrebuiltModels >= OsdsParkedCars::AllCarIds().Num(), Now);
			StartWait.Step(EGate::Pictures, bStartCarBuilt && StartPictures.IsEmpty() && OsdsParkedCars::ArePicturesReady(), Now);
			if (StartTrees.IsValid()) StartWait.Step(EGate::Trees, bTreeModels, Now);
		}
		const bool bTimedOut = Waited > StartTimeoutSeconds;
		// Tiles that cannot load (offline, no helper, nothing there): the next place, else the
		// bundled one (Drive.gd start_next). The bundled place itself loads from disk. A failed
		// tile is retried after 15 s, so one passing failure (a busy cache file, a slow server)
		// must not give the place up: offline, all nine fail at once.
		const int32 Failed = Stream->NumTilesFailed();
		if (!bReady && (Failed >= 4 || (Failed >= 1 && Waited > 90.0)) && !IsBundledPlace(CurrentPlace))
		{
			TravelFailed(FString::Printf(TEXT("%d tiles failed to load"), Failed));
			return false;
		}
		if (!bReady && !bTimedOut)
		{
			UpdateLoadingMessage();
			return false;
		}
		// The roads are there. The AI sharpening of the ground photographs finishes first while it has the
		// whole graphics card (about a second each; saved, so only a place's first visit waits): driving and
		// the AI would share the card. Enter or A drives at once.
		// The ground pictures at four times the size (OsdsGroundUpscale) have their own clock, osds.Ground.UpscaleSeconds, from here.
		if (bReady && SharpenSinceSeconds <= 0.0 && FOsdsNeuralDetail::Get().HasGpu()) OsdsGroundUpscale::StartClock();
		if (bReady && FOsdsNeuralDetail::Get().HasGpu() && FOsdsNeuralDetail::Get().NumWaiting() + OsdsGroundUpscale::NumWaiting() > 0)
		{
			const double Now = FPlatformTime::Seconds();
			if (SharpenSinceSeconds <= 0.0) SharpenSinceSeconds = Now;
			bool bDriveNow = false;
			for (const TWeakObjectPtr<AController>& Weak : PendingPlayers)
			{
				const APlayerController* Player = Cast<APlayerController>(Weak.Get());
				bDriveNow |= Player && (Player->WasInputKeyJustPressed(EKeys::Enter) || Player->WasInputKeyJustPressed(EKeys::Gamepad_FaceButton_Bottom));
			}
			bWaitsForPhotos = OsdsPhotoWait::Holds(bReady, FOsdsNeuralDetail::Get().NumWaiting() + OsdsGroundUpscale::NumWaiting(), Now - SharpenSinceSeconds, SharpenCapSeconds(), bDriveNow);
			if (bWaitsForPhotos) return false;
			UE_LOG(LogOsdsDrive, Display, TEXT("Driving with %d photographs still to sharpen (%s)"), FOsdsNeuralDetail::Get().NumWaiting() + OsdsGroundUpscale::NumWaiting(), bDriveNow ? TEXT("the player chose to") : TEXT("time is up"));
		}
		if (SharpenSinceSeconds > 0.0)
		{
			StartWait.Step(FOsdsStartWait::EGate::Sharpening, true, FPlatformTime::Seconds());
			UE_LOG(LogOsdsDrive, Display, TEXT("The ground photographs were sharpened before the drive in %.1f s (%d done)"), FPlatformTime::Seconds() - SharpenSinceSeconds, FOsdsNeuralDetail::Get().NumDone() + OsdsGroundUpscale::NumDone() - PhotosBefore);
		}
		if (!bReady)
		{
			UE_LOG(LogOsdsDrive, Warning, TEXT("The start tiles were not all ready after %.0f s; placing the car on what is there."), StartTimeoutSeconds);
		}
	}

	// On the place's street (a start-pool point is a node on it), facing its bearing on a two-way
	// road; else the nearest public road. A pool point takes the road under it only within 30 m
	// (Drive.gd: named street within 125 m, loose fallback main road within 30 m).
	const double PreferredYaw = CurrentPlace.bHasBearing ? OsdsPlaces::BearingToYawDeg(CurrentPlace.BearingDeg) : TNumericLimits<double>::Max();
	const double NamedRadiusM = CurrentPlace.bLoose ? 125.0 : StartSearchRadiusM;
	const double AnyRadiusM = CurrentPlace.bLoose ? 30.0 : StartSearchRadiusM;
	// The search for the start place takes up to half a second in a city: on a worker, on the tiles of this frame, while the
	// loading screen goes on drawing. The car is placed in the frame its result is there.
	TSharedPtr<FStartSearch, ESPMode::ThreadSafe> Search;
	if (bFirstPlacement)
	{
		if (!StartSearch.IsValid())
		{
			if (LaunchStartSearch(*Stream, NamedRadiusM, AnyRadiusM, PreferredYaw)) return false;
		}
		else if (!StartSearch->bDone.load(std::memory_order_acquire))
		{
			UpdateLoadingMessage();
			return false;
		}
		else
		{
			Search = StartSearch;
			StartSearch.Reset();
			StartWait.Step(FOsdsStartWait::EGate::Search, true, FPlatformTime::Seconds());
			for (TArray<FOsdsStartPose>* List : { &Search->Named, &Search->Any })
			{
				for (FOsdsStartPose& Pose : *List)
				{
					Pose.LocationCm += Search->MovedCm;
					for (FVector& Check : Pose.CheckCm) Check += Search->MovedCm;
				}
			}
			UE_LOG(LogOsdsDrive, Display, TEXT("Start pick: %d tiles searched on a worker in %.0f ms"), Search->Tiles.Num(), Search->Ms);
		}
	}
	FVector Ground = StartCm;
	FVector GroundNormal = FVector::UpVector;
	FRotator Heading = CurrentPlace.bHasBearing ? FRotator(0.0, PreferredYaw, 0.0) : FRotator::ZeroRotator;
	// The start places by the general rules (OsdsStartPick: mid-block, inside its tile,
	// straight, on the carriageway, a road going on ahead), best first; the first one a ground
	// trace confirms (the road surface is there, at the road's height, nothing above it). Where
	// none passes, the nearest-road rule as before.
	auto PickStart = [&](const FString& Name, double RadiusM) -> bool
	{
		OSDS_HITCH_SCOPE("start pick");
		bStartByNearestRoad = false;
		FString WhyNone;
		const bool bSearched = Search.IsValid() && (Name.IsEmpty() ? Search->bAny : Search->bNamed);
		if (bSearched) WhyNone = Name.IsEmpty() ? Search->WhyNoneAny : Search->WhyNoneNamed;
		const TArray<FOsdsStartPose> Picks = bSearched ? (Name.IsEmpty() ? Search->Any : Search->Named)
			: Stream->FindStartCandidates(Name, StartCm, RadiusM, PreferredYaw, &WhyNone);
		// Never silent: a start by the old nearest-road rule is the fault the release test sees
		// (Welch, WV, nose at the bank, when the pick saw no road faces on installed tiles).
		if (Picks.IsEmpty())
		{
			// One fixed string the release judge fails on: "OSDS START FALLBACK: start pick found no candidate".
			UE_LOG(LogOsdsDrive, Warning, TEXT("OSDS START FALLBACK: start pick found no candidate%s within %.0f m (%s); the nearest-road rule places the car"),
				Name.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" on %s"), *Name), RadiusM, *WhyNone);
		}
		for (const FOsdsStartPose& Pick : Picks)
		{
			FString Why;
			double CentreZ = 0.0;
			FVector RoadNormal;
			if (!GroundTraceOnRoad(Pick.CheckCm, CentreZ, RoadNormal, Why))
			{
				UE_LOG(LogOsdsDrive, Display, TEXT("Start candidate at %s left out: %s"), *Pick.LocationCm.ToString(), *Why);
				continue;
			}
			Ground = Pick.LocationCm;
			Heading = Pick.Rotation;
			// On a banked track, starting level can leave both downhill tyres out of reach.
			if (Name == OsdsTracks::RacewayStreet)
			{
				Ground.Z = CentreZ;
				GroundNormal = RoadNormal;
			}
			UE_LOG(LogOsdsDrive, Display, TEXT("Start: %.0f m from the start point, %.0f m of road ahead"), Pick.DistanceM, Pick.AheadM);
			return true;
		}
		bStartByNearestRoad = true;
		if (!Picks.IsEmpty())
		{
			UE_LOG(LogOsdsDrive, Warning, TEXT("OSDS START FALLBACK: start pick found no candidate the ground trace confirms (%d left out); the nearest-road rule places the car"), Picks.Num());
			// What FindRoadPoseFacing would answer after the same search again: its first pick.
			Ground = Picks[0].LocationCm;
			Heading = Picks[0].Rotation;
			return true;
		}
		// The start rules have just answered with nothing: straight to the nearest station.
		return Stream->FindRoadPoseFacing(Name, StartCm, RadiusM, PreferredYaw, Ground, Heading, true);
	};
	bStartByNearestRoad = false;
	const bool bNamed = !StartRoadName.IsEmpty() && PickStart(StartRoadName, NamedRadiusM);
	if (!bNamed && !StartRoadName.IsEmpty())
	{
		UE_LOG(LogOsdsDrive, Warning, TEXT("No room to start on %s within %.0f m of the start; starting on the nearest road."), *StartRoadName, NamedRadiusM);
	}
	const bool bOnRoad = bNamed || PickStart(FString(), AnyRadiusM);
	if (!bOnRoad)
	{
		if (bFirstPlacement && (!StartChain.IsEmpty() || bStartLaunch))
		{
			TravelFailed(TEXT("no road near the start point"));
			return false;
		}
		// No road in the start tiles: look further out, nearest ring first. Ring R moves the start
		// 3 R tiles in each of eight directions (a 3 x 3 block of tiles is new ground each time);
		// six rings reach about 18 tiles (8 km at 40 deg N), about 3 s a step on empty tiles.
		// Overnight QA 2026-11-17: points in the sea off New Jersey (shore about 5 km away) and
		// in Colorado back country left the car on the water or the slope, every car "moved 0 m".
		constexpr int32 HuntRings = 6;
		if (bFirstPlacement && RoadHuntStep < HuntRings * 8 && Stream->GetFrame().IsValid())
		{
			static const FIntPoint Directions[8] = { {1, 0}, {0, 1}, {-1, 0}, {0, -1}, {1, 1}, {-1, 1}, {-1, -1}, {1, -1} };
			const int32 Ring = 1 + RoadHuntStep / 8;
			const FIntPoint Step = Directions[RoadHuntStep % 8] * (3 * Ring);
			++RoadHuntStep;
			const double TileCm = Stream->GetFrame().TileSizeCm();
			const FVector OriginCm = Stream->GetFrame().LonLatToWorldCm(RoadHuntOriginLonLat.X, RoadHuntOriginLonLat.Y);
			StartCm = OriginCm + FVector(Step.X * TileCm, Step.Y * TileCm, 0.0);
			Stream->SetFocus(StartCm, FVector::ZeroVector);
			WaitStartedSeconds = FPlatformTime::Seconds();
			UE_LOG(LogOsdsDrive, Display, TEXT("No road within %.0f m of the start; looking %.1f km away (step %d)"),
				AnyRadiusM, FVector::Dist2D(StartCm, OriginCm) / 100000.0, RoadHuntStep);
			for (const TWeakObjectPtr<AController>& Weak : PendingPlayers)
			{
				if (AOsdsPlayerController* SimPlayer = Cast<AOsdsPlayerController>(Weak.Get()))
				{
					SimPlayer->ShowMessage(TEXT("No road here: looking for the nearest one"), 3.f);
				}
			}
			return false;
		}
		double Z = 0.0;
		if (Stream->SurfaceHeightAt(StartCm, Z))
		{
			Ground.Z = Z;
		}
		UE_LOG(LogOsdsDrive, Warning, TEXT("No road within %.0f m of the start; the car starts on the ground."), AnyRadiusM);
	}
	for (const TWeakObjectPtr<AController>& Weak : PendingPlayers)
	{
		if (AController* Player = Weak.Get())
		{
			if (APawn* Pawn = SpawnVehicleAt(Player, Ground, Heading, GroundNormal))
			{
				DriveStartCm = Ground;
				DriveStartHeading = Heading;
				bHasDriveStart = true;
				UE_LOG(LogOsdsDrive, Display, TEXT("Car placed%s at %s heading %.1f deg after %.1f s"),
					bOnRoad ? *FString::Printf(TEXT(" on %s"), bNamed ? *StartRoadName : TEXT("the nearest road")) : TEXT(""),
					*Ground.ToString(), Heading.Yaw, FPlatformTime::Seconds() - WaitStartedSeconds);
				if (AOsdsPlayerController* SimPlayer = Cast<AOsdsPlayerController>(Player))
				{
					SimPlayer->ShowMessage(!StartNote.IsEmpty() ? StartNote
						: FString::Printf(TEXT("%s  ·  %s"), *CurrentPlace.Title, *SimPlayer->GetDriveOffHint()), 6.f);
				}
				(void)Pawn;
			}
		}
	}
	PendingPlayers.Reset();
	bCarPlaced = true;
	if (bFirstPlacement)
	{
		Settle.Begin();
		OsdsHitch::SetPhase(OsdsHitch::EPhase::Covered);
	}
	Stream->SetStartBoost(false);
	StartChain.Reset();
	bStartLaunch = false;
	StartNote.Reset();

	return true;
}

bool AOsdsGameMode::GroundTraceOnRoad(const TArray<FVector>& PointsCm, double& OutCentreZ, FVector& OutNormal, FString& OutWhy) const
{
	FVector Hits[5];
	if (PointsCm.Num() != UE_ARRAY_COUNT(Hits))
	{
		OutWhy = TEXT("expected a centre point and four corners");
		return false;
	}
	const FCollisionObjectQueryParams Objects(ECC_WorldStatic);
	const FCollisionQueryParams Params(SCENE_QUERY_STAT(OsdsStartTrace), true);
	// Under the car's middle and its four corners, the first thing down from 5 m is the road at
	// its own height (within 8 cm): a kerb or a sidewalk (15 cm), a bank, a building or a hole fails.
	for (int32 i = 0; i < PointsCm.Num(); ++i)
	{
		const FVector& At = PointsCm[i];
		FHitResult Hit;
		if (!GetWorld()->LineTraceSingleByObjectType(Hit, At + FVector(0.0, 0.0, 500.0), At - FVector(0.0, 0.0, 500.0), Objects, Params))
		{
			OutWhy = FString::Printf(TEXT("no ground under point %d"), i);
			return false;
		}
		const double Off = Hit.ImpactPoint.Z - At.Z;
		if (FMath::Abs(Off) > 8.0)
		{
			OutWhy = FString::Printf(TEXT("the ground under point %d is %+.0f cm off the road's height"), i, Off);
			return false;
		}
		Hits[i] = Hit.ImpactPoint;
	}

	// CheckCm orders the corners front-right, front-left, rear-right, rear-left.
	const FVector Along = (Hits[1] - Hits[3]) + (Hits[2] - Hits[4]);
	const FVector Across = (Hits[1] - Hits[2]) + (Hits[3] - Hits[4]);
	OutCentreZ = Hits[0].Z;
	OutNormal = FVector::CrossProduct(Along, Across).GetSafeNormal(UE_DOUBLE_SMALL_NUMBER, FVector::UpVector);
	return true;
}

bool AOsdsGameMode::TryPlaceSportJet(AOsdsWorldStreamer& Stream)
{
	double GroundZ = 0.0;
	if (!Stream.AreTilesReadyAround(StartCm, 0) || !Stream.SurfaceHeightAt(StartCm, GroundZ))
	{
		UpdateLoadingMessage();
		if (FPlatformTime::Seconds() - WaitStartedSeconds > 90.0)
		{
			TravelFailed(TEXT("the runway surface could not load"));
		}
		return false;
	}
	const FVector End = Stream.GetFrame().LonLatToWorldCm(AOsdsSportJetPawn::RunwayEndLongitude, AOsdsSportJetPawn::RunwayEndLatitude);
	const FRotator Heading = (End - StartCm).GetSafeNormal2D().Rotation();
	const FVector Pad(StartCm.X, StartCm.Y, GroundZ + AOsdsSportJetPawn::GroundClearanceCm);
	for (const TWeakObjectPtr<AController>& Weak : PendingPlayers)
	{
		AController* Player = Weak.Get();
		if (!Player) continue;
		AOsdsSportJetPawn* Jet = GetWorld()->SpawnActor<AOsdsSportJetPawn>(Pad, Heading);
		if (!Jet) return false;
		Jet->StartOnRunway(Stream);
		Player->SetControlRotation(Heading);
		Player->Possess(Jet);
		FinishRestartPlayer(Player, Heading);
	}
	PendingPlayers.Reset();
	bCarPlaced = true;
	Stream.SetStartBoost(false);
	ReportStart(TEXT("the jet stands ready"));
	OsdsHitch::SetPhase(OsdsHitch::EPhase::Driving);
	OsdsMemory::Loaded(GetWorld());
	UE_LOG(LogOsdsDrive, Display, TEXT("SPORT JET READY at Salina runway 17, ground %.2f m, heading %.2f"), GroundZ * 0.01, Heading.Yaw);
	return true;
}

APawn* AOsdsGameMode::SpawnVehicleAt(AController* Player, const FVector& GroundCm, const FRotator& Heading, const FVector& GroundNormal)
{
	UWorld* World = GetWorld();
	UClass* PawnClass = GetDefaultPawnClassForController(Player);
	APawn* Pawn = nullptr;
	if (PawnClass && PawnClass->IsChildOf(AOsdsVehicle::StaticClass()))
	{
		FOsdsCarDefinition Car;
		const UOsdsGameInstance* GameInstance = GetGameInstance<UOsdsGameInstance>();
		const FOsdsCarDefinition* Known = GameInstance ? GameInstance->FindCarDefinition(CarId) : nullptr;
		FString Error;
		if (Known)
		{
			Car = *Known;
		}
		else if (!FOsdsCarDefinitionLoader::LoadById(CarId, Car, Error))
		{
			UE_LOG(LogOsdsDrive, Error, TEXT("Car %s: %s; using nb1999"), *CarId, *Error);
			FOsdsCarDefinitionLoader::LoadById(TEXT("nb1999"), Car, Error);
		}
		AOsdsVehicle* Vehicle = World->SpawnActorDeferred<AOsdsVehicle>(PawnClass, FTransform(Heading, GroundCm), nullptr, nullptr,
			ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
		if (!Vehicle)
		{
			return nullptr;
		}
		{
			OSDS_HITCH_SCOPE("car spawn");
			Vehicle->SetCarDefinition(Car);
			Vehicle->FinishSpawning(Vehicle->BodyTransformForGroundPose(GroundCm + FVector(0.0, 0.0, SpawnLiftCm),
				static_cast<float>(Heading.Yaw), GroundNormal));
		}
		{
			OSDS_HITCH_SCOPE("car model");
			Vehicle->AttachCarModel();
		}
		Pawn = Vehicle;
	}
	else if (PawnClass)
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Pawn = World->SpawnActor<APawn>(PawnClass, FTransform(Heading, GroundCm + FVector(0.0, 0.0, 5.0)), Params);
	}
	if (Pawn)
	{
		OSDS_HITCH_SCOPE("car possess");
		Player->SetControlRotation(Heading);
		Player->Possess(Pawn);
		FinishRestartPlayer(Player, Heading);
	}
	return Pawn;
}

void AOsdsGameMode::CoverFirstView()
{
	// The sport jet has no loading screen; without a placed car the placement starts the wait itself.
	if (!bWorldDrive || !bCarPlaced || bSportJet) return;
	Settle.Begin();
	OsdsHitch::SetPhase(OsdsHitch::EPhase::Covered);
	UE_LOG(LogOsdsDrive, Display, TEXT("The start screen closed: the loading screen covers the first frames of the world"));
}

void AOsdsGameMode::Tick(float DeltaSeconds)
{
	OSDS_HITCH_SCOPE("tick: game mode");
	Super::Tick(DeltaSeconds);
	if (!bWorldDrive)
	{
		return;
	}
	const APlayerController* FirstPlayer = GetWorld()->GetFirstPlayerController();
	const APawn* FirstPawn = FirstPlayer ? FirstPlayer->GetPawn() : nullptr;
	OsdsHitch::SetDrive(FirstPawn ? FirstPawn->GetVelocity().Size() * 0.036 : 0.0, Streamer.IsValid() ? Streamer->NumTilesInFlight() : 0);
	OsdsMemory::Tick(GetWorld());
	const UGameViewportClient* Viewport = GetWorld()->GetGameViewport();
	FOsdsNeuralDetail::Get().bFrameIsFree = !bCarPlaced || (Viewport && Viewport->bDisableWorldRendering);
	if (Settle.Step(FPlatformTime::Seconds()))
	{
		UE_LOG(LogOsdsDrive, Display, TEXT("The loading screen went %.2f s after the car was placed or the start screen closed: %d frames, the longest %.0f ms, %s"),
			Settle.WaitedS(), Settle.Frames, Settle.LongestMs, Settle.IsCalm() ? TEXT("then calm") : TEXT("still not calm (the cap)"));
		ReportStart(TEXT("the loading screen went"));
		OsdsHitch::SetPhase(OsdsHitch::EPhase::Driving);
		OsdsMemory::Loaded(GetWorld());
	}
	if (!PendingPlayers.IsEmpty())
	{
		TryPlacePendingPlayers();
		return;
	}
	AOsdsWorldStreamer* Stream = Streamer.Get();
	if (!Stream)
	{
		return;
	}
	// The world streams around the first player's car, or around the camera it views through when that
	// is not the car (the realism and bake poses: a camera far from the hidden car).
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		if (const APlayerController* Player = It->Get())
		{
			if (const APawn* Pawn = Player->GetPawn())
			{
				const AActor* View = Player->GetViewTarget();
				if (View && View != Pawn && Pawn->IsHidden()) { Stream->SetFocus(View->GetActorLocation(), FVector::ZeroVector); break; }
				Stream->SetFocus(Pawn->GetActorLocation(), Pawn->GetVelocity());
				break;
			}
		}
	}
}

void AOsdsGameMode::HandleRebased(const FVector& OffsetCm)
{
	StartCm += OffsetCm;
	if (StartSearch.IsValid()) StartSearch->MovedCm += OffsetCm;
	DriveStartCm += OffsetCm;
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		APlayerController* Player = It->Get();
		if (APawn* Pawn = Player ? Player->GetPawn() : nullptr)
		{
			// Teleport keeps the body's velocity: the car drives on across the shift.
			Pawn->AddActorWorldOffset(OffsetCm, false, nullptr, ETeleportType::TeleportPhysics);
			UE_LOG(LogTemp, Display, TEXT("PLAYER MOVE rebase: the world shifted by X=%.1f Y=%.1f Z=%.1f cm (the car keeps its place in the world)"), OffsetCm.X, OffsetCm.Y, OffsetCm.Z);
		}
		if (AOsdsPlayerCameraManager* Camera = Player ? Cast<AOsdsPlayerCameraManager>(Player->PlayerCameraManager) : nullptr)
		{
			Camera->SnapNextFrame();
		}
	}
}

bool AOsdsGameMode::PlaceCarAt(APlayerController* Player, const FVector& GroundCm, const FRotator& Heading)
{
	APawn* Pawn = Player ? Player->GetPawn() : nullptr;
	IOsdsVehicleControl* Vehicle = Cast<IOsdsVehicleControl>(Pawn);
	const AOsdsWorldStreamer* Stream = Streamer.Get();
	if (!Vehicle || !bCarPlaced || (Stream && !Stream->AreTilesReadyAround(GroundCm, 0)))
	{
		return false;
	}
	Vehicle->ResetVehicle(FTransform(FRotator(0.0, Heading.Yaw, 0.0), GroundCm + FVector(0.0, 0.0, SpawnLiftCm)));
	if (AOsdsPlayerCameraManager* Camera = Cast<AOsdsPlayerCameraManager>(Player->PlayerCameraManager))
	{
		Camera->SnapNextFrame();
	}
	return true;
}

bool AOsdsGameMode::ReturnToDriveStart(APlayerController* Player)
{
	return bHasDriveStart && PlaceCarAt(Player, DriveStartCm, DriveStartHeading);
}

double AOsdsGameMode::WaterDepthAt(const APawn& Pawn) const
{
	const AOsdsWorldStreamer* Stream = Streamer.Get();
	if (!Stream) return 0.0;
	const FVector Location = Pawn.GetActorLocation();
	const AOsdsWorldTile* Tile = Stream->GetTile(Stream->GetFrame().TileAtWorldCm(Location));
	// Cheap first: no water anywhere near this height, no probe.
	if (!Tile || Tile->WaterDepthM(Location - FVector(0.0, 0.0, 200.0)) <= 0.0) return 0.0;
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(OsdsWaterDepth), true, &Pawn);
	Params.bReturnFaceIndex = true; // the face tells the bed from a bridge
	if (!GetWorld()->LineTraceSingleByChannel(Hit, Location + FVector(0.0, 0.0, 50.0), Location - FVector(0.0, 0.0, 500.0), ECC_Visibility, Params)) return 0.0;
	const AOsdsWorldTile* Under = Cast<AOsdsWorldTile>(Hit.GetActor());
	return Under && Under->LayerAtFace(Hit.FaceIndex) == EOsdsTileLayer::Terrain ? Under->WaterDepthM(Hit.ImpactPoint) : 0.0;
}

bool AOsdsGameMode::PlaceInWater(APlayerController* Player)
{
	APawn* Pawn = Player ? Player->GetPawn() : nullptr;
	if (!Pawn) return false;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(OsdsWaterFind), true, Pawn);
	Params.bReturnFaceIndex = true;
	for (double RadiusM = 20.0; RadiusM <= 1000.0; RadiusM += 10.0)
	for (int32 k = 0; k < 24; ++k)
	{
		const double Angle = k * UE_DOUBLE_PI / 12.0;
		const FVector At = Pawn->GetActorLocation() + FVector(FMath::Cos(Angle), FMath::Sin(Angle), 0.0) * RadiusM * 100.0;
		FHitResult Hit;
		if (!GetWorld()->LineTraceSingleByChannel(Hit, At + FVector(0.0, 0.0, 10000.0), At - FVector(0.0, 0.0, 20000.0), ECC_Visibility, Params)) continue;
		const AOsdsWorldTile* Tile = Cast<AOsdsWorldTile>(Hit.GetActor());
		if (!Tile || Tile->LayerAtFace(Hit.FaceIndex) != EOsdsTileLayer::Terrain || Tile->WaterDepthM(Hit.ImpactPoint) < 0.55) continue;
		UE_LOG(LogTemp, Display, TEXT("Dunk test: water %.2f m deep, %.0f m away"), Tile->WaterDepthM(Hit.ImpactPoint), RadiusM);
		return PlaceCarAt(Player, Hit.ImpactPoint, Pawn->GetActorRotation());
	}
	UE_LOG(LogTemp, Display, TEXT("Dunk test: no deep water within 1 km"));
	return false;
}

void AOsdsGameMode::RecoverVehicle(APlayerController* Player, bool bFar)
{
	APawn* Pawn = Player ? Player->GetPawn() : nullptr;
	IOsdsVehicleControl* Vehicle = Cast<IOsdsVehicleControl>(Pawn);
	if (!Vehicle)
	{
		return;
	}
	// In a race: back on the racing line where the car is along the track, facing the race's way.
	if (UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(GetWorld()); Race && Race->IsOn() && Race->PutPlayerBackOnTrack())
	{
		if (AOsdsPlayerController* Controller = Cast<AOsdsPlayerController>(Player))
		{
			Controller->ShowMessage(TEXT("Back on the track"), 3.f);
		}
		return;
	}
	const FVector Location = Pawn->GetActorLocation();
	FVector Ground = Location;
	FRotator Heading(0.0, Pawn->GetActorRotation().Yaw, 0.0);
	bool bOnRoad = false;
	if (AOsdsWorldStreamer* Stream = Streamer.Get())
	{
		FVector RoadGround;
		FRotator RoadHeading;
		bool bFound = false;
		for (double RadiusM = RecoverSearchRadiusM; !bFound && RadiusM <= (bFar ? 4.0 : 1.0) * RecoverSearchRadiusM; RadiusM *= 2.0)
		{
			bFound = Stream->FindRoadPose(FString(), Location, RadiusM, RoadGround, RoadHeading);
		}
		if (bFound)
		{
			Ground = RoadGround;
			Heading = RoadHeading;
			bOnRoad = true;
		}
	}
	if (!bOnRoad)
	{
		FHitResult Hit;
		FCollisionQueryParams Params(SCENE_QUERY_STAT(OsdsRecover), false, Pawn);
		// Probe from just above the car (3 m) first: under an overpass or a canopy
		// a high start would land the car on the deck above. Only a car that has
		// fallen below the surface needs the probe from high above.
		if (GetWorld()->LineTraceSingleByChannel(Hit, Location + FVector(0.0, 0.0, 300.0), Location - FVector(0.0, 0.0, 20000.0), ECC_Visibility, Params)
			|| GetWorld()->LineTraceSingleByChannel(Hit, Location + FVector(0.0, 0.0, 20000.0), Location - FVector(0.0, 0.0, 20000.0), ECC_Visibility, Params))
		{
			Ground = Hit.ImpactPoint;
		}
	}
	// Out on the sea or a great lake with no road near: where this drive began.
	if (bFar && !bOnRoad && ReturnToDriveStart(Player)) return;
	Vehicle->ResetVehicle(FTransform(Heading, Ground + FVector(0.0, 0.0, SpawnLiftCm)));
	if (AOsdsPlayerController* Controller = bFar ? nullptr : Cast<AOsdsPlayerController>(Player))
	{
		Controller->ShowMessage(bOnRoad ? TEXT("Back on the road") : TEXT("Recovered upright"), 3.f);
	}
}

double AOsdsGameMode::SharpenCapSeconds()
{
	return OsdsGroundUpscale::IsOn() ? OsdsGroundUpscale::LimitSeconds() + 2.0 : MaxSharpenSeconds;
}
