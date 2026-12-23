// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include <atomic>
#include "GameFramework/Actor.h"
#include "OsdsGrassField.generated.h"

class AOsdsWorldStreamer;
class AOsdsWorldTile;
class UInstancedStaticMeshComponent;
class UMaterial;
class UTexture2D;
class UMaterialInstanceDynamic;

/**
 * Grass blades round the camera (OsdsGrass): each tile's grass map says which grass grows where (lawn, field grass
 * and tall fescue, cured grass, bunchgrass on dry land and ridges); this actor grows tufts of real blades from it in
 * 8 m cells out to each kind's radius (228 m plus a 24 m warmup), thinner and wider with distance, and drops cells the
 * camera has left. A few cells a frame, so nothing hitches; the blades shrink into the ground over the last 30 % of
 * the radius, so the ring's edge never pops. The ground's own texture carries the grass's colour beyond.
 * Where each tuft stands is worked out once, on worker threads, and remembered (FBaked): a cell the camera nears gets more
 * tufts added to those it has, and a cell driven past again comes back from memory.
 * osds.World.Grass 0 turns it off; osds.World.GrassDensity scales it.
 */
UCLASS(NotPlaceable, Transient)
class OSDS_API AOsdsGrassField : public AActor
{
	GENERATED_BODY()

public:
	AOsdsGrassField();

	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

	TWeakObjectPtr<AOsdsWorldStreamer> Streamer;

	/** The blade material (built from code in editor builds; saved by the commandlet for packaged ones). */
	static UMaterial* BuildMaterial(UObject* Outer, FName Name, EObjectFlags Flags, bool bCards = false);
	static FString MaterialPath(bool bCards = false);

	int32 NumTufts() const { return Tufts; }
	int32 NumCells() const { return Cells.Num(); }

private:
	/** Every tuft of a cell, by kind and rank (OsdsGrassField.cpp). */
	struct FBaked;
	struct FCell
	{
		TWeakObjectPtr<AOsdsWorldTile> Tile;
		/** One component a kind (by its number), or none. */
		TArray<TObjectPtr<UInstancedStaticMeshComponent>> Parts;
		int32 Tufts = 0;
		/** The share of the full density grown (1 at the camera): a cell the camera comes near gets more tufts. */
		float Share = 0.f;
		/** The nearest parts cast a shadow. */
		bool bShadow = false;
		/** The frame it was last within reach: past cells stay planted, so a second lap has nothing to grow. */
		uint64 LastNear = 0;
		TSharedPtr<FBaked, ESPMode::ThreadSafe> From;
	};
	/** Key: tile x, tile y, cell x, cell y. */
	TMap<FIntVector4, FCell> Cells;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> Materials;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UInstancedStaticMeshComponent>> Pool;
	TMap<FIntVector4, TSharedPtr<FBaked, ESPMode::ThreadSafe>> Baked;
	int64 BakedBytes = 0;
	uint64 FrameNo = 0;
	TSharedPtr<std::atomic<int32>, ESPMode::ThreadSafe> BakesRunning;
	/** The plant sheet (data/art/plants/grass-cards.png) on its way in from a worker thread. */
	struct FPlantSheet
	{
		TArray<TArray<FColor>> Mips;
		int32 W = 0, H = 0;
		std::atomic<bool> bDone{ false };
	};
	TSharedPtr<FPlantSheet, ESPMode::ThreadSafe> PlantSheet;
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> Plants;
	bool bCards = false;
	bool bMaterialsTried = false;
	int32 Tufts = 0;
	double NextStatusS = 0.0;
	FLinearColor AppliedWind = FLinearColor(0, 0, 0, -1);
	int32 AppliedLeafLight = -1;
	/** How far ahead the grass is full because of the speed (m), and the value the materials have. */
	float GrowLeadM = 0.f, AppliedLeadM = -1.f;

	bool EnsureMaterials();
	/** A cell's tufts as remembered, or null while a worker places them (a job is added to Jobs when none does). */
	TSharedPtr<FBaked, ESPMode::ThreadSafe> FindBaked(const FIntVector4& Key, AOsdsWorldTile* Tile, float Share, float Density, TArray<TFunction<void()>>& Jobs);
	void ForgetOldest();
	void GrowCell(const FIntVector4& Key, AOsdsWorldTile* Tile, double DistM, float Share, float BladeShare, const TSharedPtr<FBaked, ESPMode::ThreadSafe>& From);
	void DropCell(FCell& Cell);
	UInstancedStaticMeshComponent* TakeComponent(AOsdsWorldTile* Tile);
};
