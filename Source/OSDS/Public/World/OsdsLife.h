// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "InstanceDataTypes.h"
#include "World/OsdsBeingBrain.h"
#include "World/OsdsTileBuilder.h"
#include "OsdsLife.generated.h"

class AOsdsTrees;
class AOsdsWorldStreamer;
class UBoxComponent;
class UInstancedStaticMeshComponent;
struct FOsdsCarlaEntry;

namespace OsdsLife
{
	/** An animal wakes when the player's car is this near (m): it gets a mind and its material may move it. Farther ones cost nothing. */
	constexpr double WakeM = 130.0;
	/** A slow car stops at a cow that stands in its way (m/s, 11 mph; estimate). A faster one: the cow is gone before it comes, one way or the other. */
	constexpr double StopMps = 5.0;
	/** Half the side of the invisible stop round it (m): a little more than the cow's circle in the brain, so the car never gets into that. */
	constexpr double StopHalfM = 1.25;

	/** osds.Life.Brain. */
	OSDS_API bool IsBrainOn();
	/** Catalogue kinds (FOsdsCarlaEntry::Kind) that are alive: pasture_cow, yard_dog. Any thread. */
	OSDS_API bool IsAnimal(const FString& Kind);
	OSDS_API OsdsBeings::EKind KindOf(const FString& Kind);
	/** The ground it needs whichever way it turns (m). */
	OSDS_API double RadiusM(const FOsdsCarlaEntry& Entry);
	/** The start that puts a loop at Phase (0-1) now, when the material reads frac(time * Rate + Start): a change of speed makes no jump. */
	OSDS_API float LoopStart(double Phase, double Rate, double TimeS);
	/** The way a being goes, as the tilt of its body forward and to its right (degrees). */
	OSDS_API FRotator Turned(const OsdsBeings::FLook& Look);
}

/**
 * The mind of the people and animals beside the road, in the game: feeds World/OsdsBeingBrain.h the cars every frame, moves the
 * tiles' cows and dogs (AOsdsWorldTile::Herds), and answers AOsdsPeople for its people, who tick after it. Plain rules, no AI
 * model. Nobody has collision: they keep clear of the cars by themselves; only a cow that stands in a slow car's way gets an
 * invisible stop, so the car halts and nothing is touched. osds.Life.Brain 0: animals stand, people fade when a car comes near.
 */
UCLASS(NotPlaceable, Transient)
class OSDS_API AOsdsLife : public AActor
{
	GENERATED_BODY()

public:
	AOsdsLife();
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

	TWeakObjectPtr<AOsdsWorldStreamer> Streamer;

	// ---- For AOsdsPeople. The brain's ground is in metres from this actor, so the floating origin does not move it.
	OsdsBeings::FBrain& Brain() { return Mind; }
	/** Whether the brain ran in this frame. */
	bool IsAwake() const { return bAwake; }
	/** Looks different since the last frame (or is new). */
	bool HasChanged(int32 Id) const { return ChangedAt.IsValidIndex(Id) && ChangedAt[Id] == Frame; }
	OsdsBeings::Vec ToBrain(const FVector& WorldCm) const;
	FVector2D FromBrain(const OsdsBeings::Vec& P) const;
	double ZToBrain(double WorldCm) const { return (WorldCm - GetActorLocation().Z) * 0.01; }
	/** A tile's room round a place, on the brain's ground. The trees the canopy map planted there are cut out of it (none asked for with Trees null). */
	OsdsBeings::FRoom RoomAt(const OsdsBeings::FRoom& TileRoom, const FVector& TileCornerCm, double BeingM, const AOsdsTrees* Trees = nullptr) const;

	int32 NumAnimals() const { return Animals.Num(); }

private:
	struct FAnimal
	{
		TWeakObjectPtr<const class AOsdsWorldTile> Tile;
		TWeakObjectPtr<UInstancedStaticMeshComponent> Body, Shadow;
		FPrimitiveInstanceId BodyId, ShadowId;
		FTransform Place;            // as it was put down, from its tile
		FTransform Now;
		FOsdsBeingRoom Room;
		int32 Entry = INDEX_NONE;
		int32 Being = INDEX_NONE;    // in the brain while the car is near
		uint32 Seed = 1;
		double RadiusM = 1.0, Phase = 0.0;
		OsdsBeings::EKind Kind = OsdsBeings::EKind::Cow;
		bool bMoved = false;         // in the last frame: its motion vectors must be put to rest
	};
	struct FRoadUser
	{
		TWeakObjectPtr<AActor> Actor;
		double YawDeg = 0.0, YawRate = 0.0, Mps = 0.0, SlowMps2 = 0.0;
		bool bTraffic = false, bSeen = false;
	};

	void Adopt(const FVector& CarCm);
	void Wake(const FVector& CarCm);
	void GatherCars(float DeltaSeconds, const FVector& CarCm, const FVector& CarVel);
	void Draw(FAnimal& A, bool bChanged, double TimeS, double Dt);
	void Stops();
	void Sleep(FAnimal& A);
	/** Forgets the animals whose tile is gone, with their minds and stops. */
	void DropGone();
	void Rest();
	bool IsAlive(const FAnimal& A) const;

	OsdsBeings::FBrain Mind;
	TArray<FAnimal> Animals;
	TArray<FRoadUser> Users;
	TArray<OsdsBeings::FCar> Cars;
	TArray<uint32> ChangedAt;
	TSet<TWeakObjectPtr<UInstancedStaticMeshComponent>> Known;
	uint32 Frame = 1;
	double NextScanS = 0.0, NextUsersS = 0.0, PlayerLoud = 0.0;
	double ReportS = 0.0, StepMs = 0.0, WorstMs = 0.0;
	int32 StepFrames = 0;
	bool bAwake = false, bWasOn = false;
	FDelegateHandle RebaseHandle;

	/** Invisible stops, one for each cow a slow car is at. */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UBoxComponent>> StopBoxes;
	int32 StopFor[3] = { INDEX_NONE, INDEX_NONE, INDEX_NONE }; // beings
};
