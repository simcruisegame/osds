// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "InstanceDataTypes.h"
#include "World/OsdsTileBuilder.h"
#include "OsdsPeople.generated.h"

class AOsdsLife;
class AOsdsTrees;
class AOsdsWorldStreamer;
class UInstancedStaticMeshComponent;
class UMaterial;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class UStaticMesh;
class UTexture2D;

/** The rules of the people beside the road: pure, any thread. The numbers are estimates. */
namespace OsdsPeople
{
	/** Most people drawn at once: on sidewalks, at a race venue, walking, and with the near model (2,000 triangles; the far one has 600). */
	constexpr int32 MaxStreet = 40, MaxVenue = 110, MaxWalkers = 32, MaxNear = 16;
	/** Drawn this far (m); a new one may come into view from here on; the near model to here. */
	constexpr double DrawM = 120.0, AppearM = 45.0, NearM = 25.0;
	/** To here a person has a shadow on the ground (m): without one he seems to float. At most so many beside the near ones. */
	constexpr double ShadowM = 60.0;
	constexpr int32 MaxFarShadows = 32;
	/** Most places a tile holds. */
	constexpr int32 MaxStreetSpots = 160, MaxWalkSpots = 60, MaxVenueSpots = 1500;
	/** Room between two who walk one behind the other (m), and nobody has a twin nearer than this (m). */
	constexpr double BehindM = 1.0, TwinM = 14.0;
	/** The pace of all who go round one way (m/s). */
	constexpr double LoopMps = 1.18;
	/** The nearest a person stands to the kerb's face (m). */
	constexpr double BehindKerbM = 1.3;

	/**
	 * The share of the places on a street in use at an hour of the day (0-24), 1 at noon and at 5 pm. The two peaks are those of
	 * city counts (Vancouver 2002: near noon and 4-5 pm; Winnipeg: 11 am-1 pm); the values between and at night are estimates.
	 */
	OSDS_API double HourShare(double Hour);
	/** The same for a race track's watchers: all by day and under the lights, none late at night. */
	OSDS_API double VenueHourShare(double Hour);
	/** The same for rain (mm/h): fewer in light rain, none in heavy rain. */
	OSDS_API double RainShare(double MmPerH);
	/** The same for a street's place type (OsdsAssetDressing::PlaceType): a downtown is full, a street of homes has one now and then (estimates). */
	OSDS_API double PlaceShare(const FString& Place);
	/**
	 * A closed way a metre a step from one line and the way back (metres), both in walking order: every step is the same length,
	 * so the feet hold the ground round the ends too. The last point is the first. Empty: too short. OutStepM: the step (about 1).
	 */
	OSDS_API TArray<FVector2d> LoopWay(TConstArrayView<FVector2d> Out, TConstArrayView<FVector2d> Back, double& OutStepM);
	/** Whether a car at CarM with this speed (m/s) is at a person now, or will be in the next 0.6 s as it goes. */
	OSDS_API bool InCarReach(const FVector2d& PersonM, const FVector2d& CarM, const FVector2d& VelocityMps);
	/** Whether a person may begin to show: far off, out of the picture, or while everything is new (a start). */
	OSDS_API bool MayAppear(double DistM, bool bInView, bool bFresh);
	/** osds.World.People. */
	OSDS_API bool IsOn();
}

/**
 * People on the sidewalks of busy streets and at race venues: Microsoft Rocketbox avatars (MIT) with cheering, clapping and
 * walking loops kept in textures that the vertex shader reads, so a person costs no skeleton and no game-thread work while
 * standing. Each tile plans its places on its worker (FOsdsTileBuild::PeopleSpots); this actor shows the nearest ones, up to
 * the caps above, fading them in far off. Nobody collides with anything: a person a car comes near is taken away.
 * osds.World.People 0 or -OsdsNoPeople: none.
 */
UCLASS(NotPlaceable, Transient)
class OSDS_API AOsdsPeople : public AActor
{
	GENERATED_BODY()

public:
	AOsdsPeople();
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

	TWeakObjectPtr<AOsdsWorldStreamer> Streamer;
	/** Their minds: who steps back, runs, looks and cheers. Without it (or osds.Life.Brain 0) they fade when a car comes near. */
	TWeakObjectPtr<AOsdsLife> Life;

	static UMaterial* BuildMaterial(UObject* Outer, FName Name, EObjectFlags Flags);
	static FString MaterialPath();

	/** The people drawn now. */
	int32 NumShown() const { return Shown.Num(); }

	struct FJob;

private:
	struct FShown
	{
		FIntVector Key = FIntVector::ZeroValue; // tile x, tile y, place
		FVector FeetCm = FVector::ZeroVector;   // from this actor
		FVector TileCm = FVector::ZeroVector;   // the tile's corner, from this actor (the path's frame)
		TArray<FVector3f> PathCm;               // a walker's way
		double AlongCm = 0.0, PauseS = 0.0;
		float YawDeg = 0.f, WantYawDeg = 0.f, Scale = 1.f;
		float Fade = 0.f, Weight = 0.f, Phase = 0.f, Rate = 1.f, Loop = 0.f, Shade = 1.f;
		int32 Way = 1;
		int32 Model = 0, Level = 2;             // 0: the near model, 1: the far one with a shadow, 2: the far one
		bool bLoop = false;                     // PathCm ends where it began: round and round
		float StepCm = 100.f;                   // the length of one of its steps
		bool bStreet = true, bLeaving = false, bHurry = false;
		FPrimitiveInstanceId Id;

		// ---- With a mind (AOsdsLife).
		int32 Being = INDEX_NONE;
		FVector HomeCm = FVector::ZeroVector;   // its place, from this actor
		float HomeYawDeg = 0.f, OwnLoop = 0.f, OwnRate = 1.f, OwnWeight = 0.f, OwnPhase = 0.f;
		FOsdsBeingRoom Room;                    // of the tile; a walker's PathRooms, one for each point of its way
		TArray<FOsdsBeingRoom> PathRooms;
		int32 Point = INDEX_NONE;               // the point of its way its room is round
		FVector OffCm = FVector::ZeroVector;    // back from a car, not quite on its way yet
		float HeadYaw = 0.f, MoveYaw = 0.f, Show = 1.f;
		FTransform At, Was;                     // as drawn, now and a frame ago
		uint32 Seed = 1;
		bool bStand = false;
		bool bAway = false;                     // a walker that got out of a car's way
		bool bMovedLast = false;
	};

	bool Load(bool bLoadingScreen);
	bool InstallNext();
	void Scan(const FVector& Eye, const FVector& Look, const FVector& CarCm, const FVector& CarVel);
	void Add(FShown& P);
	void Draw(FShown& P);
	void Walk(FShown& P, float Dt, double Now);
	bool IsBehindOne(const FShown& P) const;
	void Join(FShown& P, AOsdsLife& Mind);
	void Leave(FShown& P);
	void Follow(FShown& P, AOsdsLife& Mind, float Dt, double Now);
	void Take(int32 Index);
	void Clear();
	UInstancedStaticMeshComponent* Part(const FShown& P) const;

	TArray<FShown> Shown;
	TSharedPtr<FJob, ESPMode::ThreadSafe> Job;
	int32 Installed = 0;
	bool bReady = false, bFailed = false;
	double NextScanS = 0.0, FreshUntilS = 0.0;
	FVector LastEye = FVector(1e30);
	FDelegateHandle RebaseHandle;
	TWeakObjectPtr<const AOsdsTrees> Trees;

	/** Three for each person: the near model, the far one with a shadow, the far one. */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UInstancedStaticMeshComponent>> Parts;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UTexture2D>> Textures;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> Material;
};
