// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "OsdsTrees.generated.h"

class AOsdsWorldStreamer;
class UHierarchicalInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class UStaticMesh;
class UTexture2D;

/** One measured tree: where it stands in its tile, how tall and how wide its crown is. */
struct FOsdsTreeRow
{
	FVector2D TileUV = FVector2D::ZeroVector;
	double HeightM = 0.0;
	double CrownM = 0.0;
	/**
	 * The crown's segmented shape (helper/crown-segments.mjs, `canopy --segment`), when there is
	 * one: its reach from the top in 8 directions (east first, anticlockwise, metres) and the
	 * crown base height. bShape false: a round crown of CrownM.
	 */
	bool bShape = false;
	float RadiiM[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
	float CrownBaseM = 0.f;
};

/** A crown grown to its segmented shape: the ellipse the 8 reaches fit. */
struct FOsdsCrownFit
{
	/** Where the crown's middle is, from the top (metres, x east, y south: tile axes). */
	FVector2D OffsetM = FVector2D::ZeroVector;
	/** The ellipse's long and short widths (metres) and the long axis' yaw (degrees, tile axes: from x towards y). */
	double LongM = 0.0, ShortM = 0.0, YawDeg = 0.0;
};

/**
 * Trees anywhere (godot-final:game/Grove.gd): every tree the WRI / Meta canopy
 * height map v2 sees round the car (the atlas helper's `canopy x y`: one crown
 * per local height peak, with its height and crown width), drawn with the
 * Godot client's broadleaf and conifer meshes at three detail levels. Trees
 * on roads are left out; the species follows the region (conifers in the
 * north, the western mountains and the Pacific Northwest, mixed pine in the
 * south-east). Where coconut palms grow (South Florida, Hawaii) half of the trees
 * off the lawns are palms (the lawns get OsdsTileDetail's). The 32
 * trees nearest the car have solid trunks.
 */
UCLASS(NotPlaceable, Transient)
class OSDS_API AOsdsTrees : public AActor
{
	GENERATED_BODY()

public:
	AOsdsTrees();

	virtual void Tick(float DeltaSeconds) override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

	TWeakObjectPtr<AOsdsWorldStreamer> Streamer;

	int32 NumTrees() const { return Placed; }

	/** The leaf and bark materials (built from code in editor builds; saved by the commandlet for packaged ones). */
	static UMaterial* BuildLeafMaterial(UObject* Outer, FName Name, EObjectFlags Flags);
	static UMaterial* BuildBarkMaterial(UObject* Outer, FName Name, EObjectFlags Flags);
	static FString LeafMaterialPath();
	static FString BarkMaterialPath();

	/** The helper's canopy document: trees [[u, v, height m, crown m], ...]. */
	static TArray<FOsdsTreeRow> ParseCanopy(const TSharedPtr<class FJsonValue>& Json);
	/** The ellipse a segmented crown's 8 reaches fit (its middle, widths and long axis). */
	static FOsdsCrownFit FitCrown(const FOsdsTreeRow& Row);

	/** Share of conifers at a place (0..1). */
	static double ConiferShare(double LatDeg, double LonDeg, double ElevationM);

private:
	struct FFetch;
	bool BuildMeshes();
	void Refresh();

	/** [species * 3 + level]: 0..2 broadleaf, 3..5 conifer. */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>> Rings;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMesh>> Meshes;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInterface>> Materials;

	FLinearColor AppliedWind = FLinearColor(0.0f, 0.0f, -1.0f, 0.0f);

	UPROPERTY(Transient)
	TArray<TObjectPtr<UTexture2D>> Textures;

	/** Coconut palms for the measured trees where palms grow (the shared palm variants of UOsdsWorldResources). */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>> PalmRings;

	/** Low shrubs (sagebrush, rangeland scrub) from the USDA RAP shrub cover and RCMAP shrub height. */
	UPROPERTY(Transient)
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> ShrubRing;
	struct FShrubFetch;
	/** Zoom-12 districts: 256 x 256 px, R cover %, G height cm (the helper's shrub-cover). */
	TMap<FIntPoint, TArray<FColor>> ShrubMasks;
	TMap<FIntPoint, TSharedPtr<FShrubFetch, ESPMode::ThreadSafe>> ShrubFetches;
	int32 Shrubs = 0;

	/** Solid trunks for the nearest trees (Grove.gd: 32 pooled trunk bodies). */
	UPROPERTY(Transient)
	TArray<TObjectPtr<class UCapsuleComponent>> Trunks;

	/** Every placed tree's foot (world cm) and trunk radius (cm), for the trunk pool. */
	TArray<FVector4> Feet;
	FVector LastTrunkFocus = FVector(1e30);
	void UpdateTrunks(const FVector& CarCm);

	TMap<FIntPoint, TArray<FOsdsTreeRow>> Canopy;
	TMap<FIntPoint, TSharedPtr<FFetch, ESPMode::ThreadSafe>> Fetches;
	TMap<FIntPoint, double> RetryAt;
	TSet<FIntPoint> Shown;
	/**
	 * Where one tile's trees stand, worked out once (its crowns against the photograph, the roads, the
	 * ground and the buildings) and kept while the tile is shown: a new tile's canopy no longer plants
	 * every other tile again (Tail of the Dragon: 12,000 trees re-planted on each arrival, a frame of
	 * 90 to 100 ms each time, 2026-12-06). Places are relative to the tile, so a rebase keeps them.
	 */
	struct FTilePlan
	{
		/** What the plan was made from: the tile's build, its photograph, palms, and which neighbours had buildings. */
		const void* Build = nullptr;
		uint16 Around = 0xFFFF;
		TArray<FTransform> Trees;
		TArray<FLinearColor> Colours;
		TArray<bool> Pine;
		TArray<FTransform> Palms;
		TArray<int32> PalmVariant;
		int32 Conflicts = 0, Trimmed = 0;
	};
	TMap<FIntPoint, FTilePlan> Plans;
	/**
	 * The crowns to draw, one ring (a species at one distance) a frame: filling all six in one frame
	 * was 62 to 70 ms for 10,000 trees (measured on Tail of the Dragon, 2026-12-06), a stall on every
	 * arriving tile. A ring is cleared and filled within its frame, so no frame is bare. After a
	 * rebase all six go at once (the old places are wrong).
	 */
	TArray<TArray<FTransform>> PendingLists;
	TArray<TArray<float>> PendingColours;
	int32 PendingRing = INDEX_NONE;
	void DrawRing(int32 Ring);
	/** What the rings hold (or are being filled with): a refresh that would draw the same again is skipped. */
	TSet<FIntPoint> Drawn;
	FIntPoint DrawnOrigin = FIntPoint(MAX_int32, MAX_int32);
	FIntPoint ShownOrigin = FIntPoint(MAX_int32, MAX_int32);
	int32 ShownTilesInstalled = 0;
	FString SeenTitle;
	bool bMeshesTried = false;
	bool bDirty = false;
	/** Colour per crown, rounded crown light, darker crown inside and trunk foot (off: -OsdsOldTreeLook). */
	bool bCrownLook = true;
	/** Broadleaf crowns drawn bare (twigs) for the season at the start place (-OsdsLeafOff=0|1 forces it). */
	bool bLeafOff = false;
	/** Each species' leaf colour (its cluster texture's mean, linear, times its tint): the colour per crown is relative to it. */
	FLinearColor LeafMean[2] = { FLinearColor(0.12f, 0.16f, 0.06f), FLinearColor(0.08f, 0.11f, 0.06f) };
	int32 Placed = 0;
};
