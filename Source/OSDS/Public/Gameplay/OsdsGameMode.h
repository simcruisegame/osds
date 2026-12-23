// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "Gameplay/OsdsLoadingSteps.h"
#include "Gameplay/OsdsPlaces.h"
#include "Gameplay/OsdsStartSettle.h"
#include "Gameplay/OsdsStartWait.h"
#include "Math/RandomStream.h"
#include "OsdsGameMode.generated.h"

class APlayerController;
class AOsdsRegionalTerrain;
class AOsdsTrees;
class AOsdsWorldStreamer;

/**
 * The drivable loop. By default it is a drive on the real place: it starts
 * the world stream at the bundled Miami Beach start (Ocean Drive, offline),
 * waits until the tiles around the start are built and their collision is in
 * the physics scene, then puts the player's car in the right-hand lane of the
 * start road, facing the direction of travel, with the OSDS controller,
 * camera manager and HUD. Each frame it hands the car's position to the world
 * stream and moves the car with the floating origin.
 *
 * The pawn class comes from config so the vehicle stream can plug its own in
 * without touching the shell:
 *   [/Script/OSDS.OsdsGameMode]
 *   VehiclePawnClass=/Script/OSDS.OsdsVehicle
 * Any pawn that implements IOsdsVehicleControl works; without one the
 * placeholder single-track car is used.
 *
 * Command line:
 *   -OsdsCar=<id>             car file under data/cars (default StartCarId)
 *   -OsdsStart=lat,lon        start elsewhere (needs the atlas helper); nearest road
 *   -OsdsRandomStart          a random start-pool road (the default of a normal drive)
 *   -OsdsBundledStart         the bundled Ocean Drive start (the default of checks and captures)
 *   -OsdsStartSeed=<n>        repeat a random start sequence
 *   -OsdsStartRoad=<name>     the road to start on near the start point
 *   -OsdsNoWorld              drive the loaded map instead (its player start)
 *   -OsdsFreezeReport=<file>  write the start report (the longest freezes and their causes) as JSON; works in the packaged game
 *   -OsdsDriveCapture         documentation captures (see AOsdsDriveCapture)
 */
UCLASS(config = Game)
class OSDS_API AOsdsGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AOsdsGameMode();

	virtual UClass* GetDefaultPawnClassForController_Implementation(AController* InController) override;
	virtual void InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage) override;
	virtual void StartPlay() override;
	virtual void RestartPlayer(AController* NewPlayer) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	/** Put the player's car back upright at rest: on the nearest road when the
	 *  real place is streamed, otherwise on the ground below it. */
	/** Puts the car on the nearest road. bFar: however far that is (out of a lake), and nothing is said. */
	void RecoverVehicle(APlayerController* Player, bool bFar = false);
	/** How deep (m) the car stands in a lake or a river; 0 on land, on a road and on a bridge. */
	double WaterDepthAt(const APawn& Pawn) const;
	/** Tests only (-OsdsDunkAt=): puts the car in the nearest water deep enough to drown in, within 1 km. */
	bool PlaceInWater(APlayerController* Player);

	/**
	 * Put the player's car at rest at this pose (ground point and heading), as a restart does. False, with
	 * nothing moved, when the ground there is not built (the place is too far from the car).
	 */
	bool PlaceCarAt(APlayerController* Player, const FVector& GroundCm, const FRotator& Heading);
	/** Back to where the car was first placed for this drive (the start of the place): false when that is not loaded now. */
	bool ReturnToDriveStart(APlayerController* Player);
	bool HasDriveStart() const { return bHasDriveStart; }

	/** True while the real place streams around the car. */
	bool IsWorldDrive() const { return bWorldDrive; }
	AOsdsWorldStreamer* GetStreamer() const;
	/** The car is on the road, the loading screen is gone and the player drives it. */
	bool IsDriveReady() const { return bCarPlaced && !Settle.IsOn(); }
	/** The car is placed but the loading screen still covers its first long frames: the car stands on its brakes. */
	bool IsSettling() const { return bCarPlaced && Settle.IsOn(); }
	/**
	 * The start screen closed and the world is drawn for the first time since: with the car already placed, the
	 * loading screen covers these frames too (its first wait ran behind the menu, on frames without a world).
	 */
	void CoverFirstView();

	/** What the loading screen shows: the roads first, then the AI sharpening of the ground photographs. */
	struct FLoading
	{
		/** 0 to 1 over both. */
		float Fraction = 0.f;
		int32 Photos = 0, PhotosTotal = 0;
		/** Seconds to go, below 0 while not known. */
		double SecondsLeft = -1.0;
		/** The roads are there: the player may drive now and let the rest come in later. */
		bool bCanDrive = false;
		/** What the car waits for, counted (osds.Start.HonestBar); no totals with the switch off. */
		FOsdsStartParts Parts;
		/** The same wait in the order it is built, for the loading screen of 4.4 (osds.Loading.Look). */
		OsdsLoadingSteps::FSteps Steps;
		bool bJet = false;
		/** Above 0: no road at the place itself, the search has gone this many steps outwards. */
		int32 RoadHuntStep = 0;
	};
	FLoading GetLoading() const;
	/** The point the start tiles lie round (a road hunt moves it), and how many tiles each way the start waits for. */
	const FVector& GetStartCm() const { return StartCm; }
	int32 GetStartRadius() const { return bSportJet ? 0 : 1; }
	/** The longest wait for the sharpening once the roads are there (s); what is left then comes in while driving. */
	static constexpr double MaxSharpenSeconds = 60.0;
	/** The ground pictures at four times the size have their own limit (osds.Ground.UpscaleSeconds, a little more for the last one's packing). */
	static double SharpenCapSeconds();

	/**
	 * Go to a place (place search, presets, Surprise me, the road atlas): the
	 * world restarts there, the car waits until the road under it is built,
	 * then starts on the place's street (or the nearest road), facing its
	 * bearing on a two-way road. A place that does not load (no network, no
	 * road) falls back to the bundled Miami Beach streets, which work offline.
	 */
	void TravelTo(const FOsdsPlace& Place);
	void StartSportJet();

	/** A random start-pool road other than this place, with up to Retries more behind it. Returns false without a pool. */
	bool SurpriseMe();

	/** Where this drive is (the place last chosen). */
	const FOsdsPlace& GetPlace() const { return CurrentPlace; }
	/** The car was placed by the nearest-road rule because the start pick found no start (a start fault for the release judge). */
	bool StartedByNearestRoad() const { return bStartByNearestRoad; }

	/** Latitude and longitude of a world position (false before the world starts). */
	bool WorldToLonLat(const FVector& WorldCm, double& OutLon, double& OutLat) const;

	/** The next drivable car, at the same spot and heading (the atlas car button). */
	void CycleCar(APlayerController* Player);
	/** The player's car again, at rest where it stands, from the current car files (hot reload, input replay);
	 *  a NewCarId drives that car instead. */
	void RespawnCar(APlayerController* Player, const FString& NewCarId = FString());
	const FString& GetCarId() const { return CarId; }
	/** This launch opens on the start screen (OsdsStartScreen::WantsNow, decided once). */
	bool HasStartScreen() const { return bStartScreen; }
	/** The place loading or loaded is where the last drive ended (the start screen's Continue). */
	bool IsContinuing() const { return bContinuing; }

	UPROPERTY(config, EditAnywhere, Category = "OSDS")
	FSoftClassPath VehiclePawnClass;

	/** The car a drive starts in (data/cars/<id>.json). */
	UPROPERTY(config, EditAnywhere, Category = "OSDS")
	FString StartCarId = TEXT("nb2001_lowered");

	/** Road the bundled start puts the car on (Godot StartPool FALLBACK: Ocean Drive). */
	UPROPERTY(config, EditAnywhere, Category = "OSDS")
	FString StartRoad = TEXT("Ocean Drive");

	/** A normal drive starts on a random start-pool road (Godot's launch); checks and captures start on Ocean Drive. */
	UPROPERTY(config, EditAnywhere, Category = "OSDS")
	bool bRandomStart = true;

	/** Seconds to wait for the start tiles before placing the car on whatever is there. */
	UPROPERTY(config, EditAnywhere, Category = "OSDS")
	float StartTimeoutSeconds = 180.f;

private:
	void BeginWorldDrive();
	bool TryPlacePendingPlayers();
	/** Starts the search for the start place on a worker (StartSearch). False: not possible here, search on the game thread. */
	bool LaunchStartSearch(const AOsdsWorldStreamer& Stream, double NamedRadiusM, double AnyRadiusM, double PreferredYawDeg);
	bool TryPlaceSportJet(AOsdsWorldStreamer& Stream);
	APawn* SpawnVehicleAt(AController* Player, const FVector& GroundCm, const FRotator& Heading,
		const FVector& GroundNormal = FVector::UpVector);
	void HandleRebased(const FVector& OffsetCm);
	void UpdateLoadingMessage();
	/** What the start waits for, counted: its tiles, the car's model and the traffic models not built before it. */
	FOsdsStartParts CountStartParts() const;
	OsdsLoadingSteps::FSteps CountStartSteps() const;
	/** Prints the start's gates and every phase's longest freeze with its cause, and writes them to -OsdsFreezeReport=. */
	void ReportStart(const TCHAR* When) const;
	/** The place did not load: the next place of the chain, else the bundled place. */
	void TravelFailed(const FString& Reason);
	/** Hold the players' cars (destroyed) until the next place is built. */
	void HoldPlayers();
	/** Point the world at a place (restarting it when asked) and wait for its tiles; keeps any start chain. */
	void BeginTravel(const FOsdsPlace& Place, bool bRestartWorld);

	/**
	 * A ground trace at a start: down onto the road at its own height (within 8 cm) under the
	 * car's middle and corners (FOsdsStartPose::CheckCm). Return the centre height and the
	 * surface plane from the confirmed hits.
	 */
	bool GroundTraceOnRoad(const TArray<FVector>& PointsCm, double& OutCentreZ, FVector& OutNormal, FString& OutWhy) const;

	bool bWorldDrive = false;
	bool bStartScreen = false;
	bool bContinuing = false;
	bool bCarPlaced = false;
	/** After the first placement, and after the start screen: the loading screen stays until the frames are calm. */
	FOsdsStartSettle Settle;
	/** The search for the start place on a worker, from the frame the start tiles are ready until its result is used. */
	struct FStartSearch;
	TSharedPtr<FStartSearch, ESPMode::ThreadSafe> StartSearch;
	bool bSportJet = false;
	bool bStartByNearestRoad = false;
	/** The player's car model was built while the start tiles loaded (once per place). */
	bool bStartCarBuilt = false;
	/** The player's car's pictures still to load while the start tiles load. */
	struct FCarPicture
	{
		FString File;
		bool bSRGB = true;
		bool bNormalMap = false;
	};
	TArray<FCarPicture> StartPictures;
	/** Traffic and parked-car models built so far while the start tiles load. */
	int32 PrebuiltModels = 0;
	/** The same when this place's wait began. */
	int32 PrebuiltAtStart = 0;
	/** When each thing the start waits for was ready. */
	FOsdsStartWait StartWait;
	FVector StartCm = FVector::ZeroVector;
	/** Where the car was first placed for this place (moves with the floating origin): Restart goes back here. */
	FVector DriveStartCm = FVector::ZeroVector;
	FRotator DriveStartHeading = FRotator::ZeroRotator;
	bool bHasDriveStart = false;
	/**
	 * A start point with no road in its tiles (the sea off a beach, back country): the start
	 * steps outwards in rings of tiles until one has a road (RoadHuntStep steps so far, from
	 * the point the player chose, kept as longitude and latitude: the floating origin moves
	 * with the focus, so a world position goes stale after the first step).
	 */
	int32 RoadHuntStep = 0;
	FVector2d RoadHuntOriginLonLat = FVector2d::ZeroVector;
	FString StartRoadName;
	FString CarId;
	double WaitStartedSeconds = 0.0;
	/** When the roads were ready and only the sharpening was left (0: not yet), and the photographs done when this wait began (-1: not begun). */
	double SharpenSinceSeconds = 0.0;
	int32 PhotosBefore = INDEX_NONE;
	/** The roads are there and the start still holds for the photographs: Enter or A drives now (OsdsPhotoWait). */
	bool bWaitsForPhotos = false;
	double LastMessageSeconds = -100.0;
	TArray<TWeakObjectPtr<AController>> PendingPlayers;
	TWeakObjectPtr<AOsdsWorldStreamer> Streamer;
	TWeakObjectPtr<AOsdsTrees> StartTrees;
	TWeakObjectPtr<AOsdsRegionalTerrain> StartLand;

	FOsdsPlace CurrentPlace;
	/** Places to try, in order, when the current one does not load (StartPool RETRIES). */
	TArray<FOsdsPlace> StartChain;
	/** The game's first place: past the chain it drives the bundled place rather than give up. */
	bool bStartLaunch = false;
	FString StartNote;
	TArray<FOsdsPlace> StartPool;
	FRandomStream StartRng;
};
