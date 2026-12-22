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
struct FOsdsStreetTree;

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
	/** Placed by rule behind a kerb (FOsdsStreetTree), not measured: its spot and crown are chosen clear of the lanes and the wall. */
	bool bStreet = false;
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
	static UMaterial* BuildLeafMaterial(UObject* Outer, FName Name, EObjectFlags Flags, bool bModel = false);
	static UMaterial* BuildBarkMaterial(UObject* Outer, FName Name, EObjectFlags Flags, bool bModel = false);
	/** bModel: the versions for the CARLA tree models (their own texture coordinates and normal maps; Nanite). */
	static FString LeafMaterialPath(bool bModel = false);
	static FString BarkMaterialPath(bool bModel = false);

	/** A CARLA tree model as a near tree: its size (m). */
	struct FTreeModel
	{
		FVector SizeM = FVector::OneVector;
	};
	/** The most a model's crown is drawn wider or narrower than its height's scale: past it, leaves and trunk look pulled (estimate, by eye). */
	static constexpr double ModelStretchMax = 1.6;
	/** The most a near model may be wider than the measured crown (estimate): a little fuller beside the far tree does not show in the cross-fade. */
	static constexpr double ModelWidenMax = 1.3;
	/**
	 * The model for a tree of this height and crown (metres), and its instance scale: one of those that fit without
	 * pulling them out of shape, by the tree's hash. INDEX_NONE when none does (the tree keeps our own mesh).
	 */
	static int32 PickModel(const TArray<FTreeModel>& From, double LongM, double ShortM, double HeightM, uint32 Hash, FVector& OutScale);

	/** The helper's canopy document: trees [[u, v, height m, crown m], ...]. */
	static TArray<FOsdsTreeRow> ParseCanopy(const TSharedPtr<class FJsonValue>& Json);
	/** Trees a tile holds with its street trees: the rule fills up to this and never past it (estimate: Chicago's tiles have 140 measured ones on average). */
	static constexpr int32 MaxWithStreetTrees = 160;
	/** The measured trees and, where none of them stands near, the street trees by rule (tile metres; SideM the tile's side). */
	static TArray<FOsdsTreeRow> WithStreetTrees(const TArray<FOsdsTreeRow>& Measured, const TArray<FOsdsStreetTree>& Streets, double SideM);
	/** Where coconut palms grow, a measured crown on a lawn is one of the tile's own palms there. A street tree is not: a planted median has no other. */
	static bool LeavesToPalms(const FOsdsTreeRow& Row, const FColor& Ground) { return !Row.bStreet && Ground.R > 128; }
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

	/** Crown shapes a species (lab/tree_crowns.py), and the rings: broadleaf and pine x shape x three detail levels. */
	static constexpr int32 CrownShapes = 2;
	static constexpr int32 RingCount = 2 * CrownShapes * 3;

	/**
	 * One tile's planted trees, kept so that a new tile does not plant all the others again
	 * (planting every shown tile on each arrival stalled the game thread 100-150 ms, Tail of the
	 * Dragon pre-flight 2026-12-12). Positions are from the tile's corner (cm): a rebase keeps them.
	 */
	struct FTileTrees
	{
		TArray<FTransform> Lists[RingCount];
		TArray<float> Colours[RingCount];
		TArray<TArray<FTransform>> Palms;
		/** The near trees drawn as CARLA models (one list a model ring) and their crown colours. */
		TArray<TArray<FTransform>> Models;
		TArray<TArray<float>> ModelColours;
		TArray<FVector4> Feet;
		TArray<FTransform> Shrubs;
		bool bShrubs = false;
		/** Planted with the aerial photograph (crown colours); planted before it arrived, the tile plants again once it has. */
		bool bPhoto = false;
		int32 Placed = 0;
		int32 Modelled = 0;
		int32 Conflicts = 0;
		int32 Trimmed = 0;
		/** The components that draw this tile's trees (copies of the rings), where they stand, and the shrubs they hold. */
		TArray<TWeakObjectPtr<UHierarchicalInstancedStaticMeshComponent>> Parts;
		bool bInstalled = false;
		FVector InstalledAt = FVector::ZeroVector;
		int32 InstalledShrubs = 0;
	};
	TMap<FIntPoint, FTileTrees> TileTrees;
	/** The build each tile had when last seen: a new build there plants its trees and its neighbours' again. */
	TMap<FIntPoint, const struct FOsdsTileBuild*> SeenBuilds;
	/** Tiles whose neighbour got a new build: they plant again, one a refresh. */
	TSet<FIntPoint> StaleTiles;
	bool bStaleTrees = false;
	double ReplantAt = 0.0;
	/** The CARLA trees of this place (broadleaf, leafy or bare by season; conifer) as near trees: one ring each, after Rings' species order. */
	void BuildModels(UMaterialInterface* LeafBase, UMaterialInterface* BarkBase, const FLinearColor& BarkMean, const FVector& FadeCentre);
	TArray<FTreeModel> Models[2];
	UPROPERTY(Transient)
	TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>> ModelRings;
	/** How many of our own three levels the models stand in for (osds.Trees.Models; 0: none). */
	int32 ModelLevels = 0;
	void PlantTile(const FIntPoint& Id, FTileTrees& Out);
	void PlantShrubs(const FIntPoint& Id, FTileTrees& Out);
	void InstallTile(FTileTrees& Trees, const FVector& Origin);
	void DropTileComponents(FTileTrees& Trees);
};
