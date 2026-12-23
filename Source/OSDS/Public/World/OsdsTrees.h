// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Engine/EngineBaseTypes.h"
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
 * Godot client's broadleaf and conifer crowns: one shape at every distance
 * (osds.Trees.One), or with 0 three detail levels and near models. Trees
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

	/** The two material fades (cm: the middle and half width of each) with which one level gives way to the next. */
	struct FLevelFade
	{
		float InAt = 0.f, InBand = 0.f;   // the farther level comes (FadeIn, BandIn)
		float OutAt = 0.f, OutBand = 0.f; // the nearer level goes (FadeOut, BandOut)
		/** The share of its pixels a level shows at DistanceCm, as the material works it out (FadeCode). */
		float InShare(float DistanceCm) const { return FMath::Clamp((DistanceCm - (InAt - InBand)) / FMath::Max(2.f * InBand, 1.f), 0.f, 1.f); }
		float OutShare(float DistanceCm) const { return FMath::Clamp((OutAt + OutBand - DistanceCm) / FMath::Max(2.f * OutBand, 1.f), 0.f, 1.f); }
	};
	/**
	 * How levels change round SwitchCm, over BandCm either side. bWhole: the next level comes in fully over the near half
	 * of the band, and only then the old one goes, over the far half, so one whole tree always stands there. Without it
	 * the two share the pixels between them, and as two crowns never have their leaves in the same places, the sky
	 * showed through both half way.
	 */
	static FLevelFade LevelFade(float SwitchCm, float BandCm, bool bWhole);

	/** What the levels are drawn by: distances in cm as they look in the picture. */
	struct FLevels
	{
		float SwitchCm[2] = { 0.f, 0.f };
		float BandCm[2] = { 0.f, 0.f };
		/** How far the kept eye may be from the camera. */
		float SlackCm = 0.f;
		/** How much farther out the changes happen (osds.Trees.StickyOutM), before the preset's share. */
		float OutCm = 0.f;
		/** r.ViewDistanceScale. */
		float ViewScale = 1.f;
		/** osds.Trees.Detail. */
		float Detail = 0.5f;
		bool bWhole = true;
		bool bSticky = true;
		/** osds.Trees.One: our far shape from the bumper to the far end, and no other. */
		bool bOne = false;
	};
	/** One level's fade (the materials' numbers) and the engine's own near and far limits, before it multiplies them by the view distance setting. */
	struct FLevelDraw
	{
		float FadeIn = 0.f, BandIn = 0.f, FadeOut = 0.f, BandOut = 0.f;
		int32 EngineFrom = 0, EngineTo = 0;
		/** The share of its pixels drawn at EyeCm from the kept eye and CameraCm from the camera. The near limit is left out: only Nanite meshes have one, and it lies outside the fade. */
		float Share(float EyeCm, float CameraCm, float ViewScale) const
		{
			if (CameraCm > EngineTo * ViewScale) return 0.f;
			const float In = FadeIn > 0.f ? FMath::Clamp((EyeCm - (FadeIn - BandIn)) / FMath::Max(2.f * BandIn, 1.f), 0.f, 1.f) : 1.f;
			return FMath::Min(In, FMath::Clamp((FadeOut + BandOut - EyeCm) / FMath::Max(2.f * BandOut, 1.f), 0.f, 1.f));
		}
	};
	/** Half the depth of the fade at the far end (cm, estimate): under half a second at 80 mph. */
	static constexpr float FarBandCm = 750.f;
	static FLevels MakeLevels(float Detail, float ViewScale, float SlackM, float OutM, bool bWhole, bool bSticky, bool bOne = false);
	/** Our own level (0 to 2), or with InPlaceOf the model that stands in for that many of them (Level: the last of those). */
	static FLevelDraw LevelDraw(int32 Level, int32 InPlaceOf, const FLevels& L);
	static FLevelDraw ShrubDraw(const FLevels& L);
	/** With one shape, where far trees cast no shadow (below Ultra): the engine's limit for the near trees' shadows, as far as the near models had theirs. */
	static int32 NearShadowTo(const FLevels& L) { return LevelDraw(1, 2, L).EngineTo; }
	/**
	 * The point the levels are measured from trails the camera and moves only when the camera pulls it, so a camera that
	 * sways, steps from the seat to the chase view or rolls back changes no tree. Kept: from the camera to that point (cm);
	 * Moved: the camera's move since. A move over 30 m is a cut or a new origin, not a drive: the vector stays.
	 */
	static FVector FollowEye(const FVector& Kept, const FVector& Moved, double SlackCm);
	/** The same trees, to half a millimetre in place: nothing to build again. */
	static bool SameTrees(const TArray<FTransform>& A, const TArray<FTransform>& B);
	/** Nearer the car than this a standing tree keeps its species when the photograph comes late (cm, estimate). */
	static constexpr double KeepSpeciesCm = 20000.0;
	/** May the photograph's reading replace the region's guess for this tree? Behind the loading picture, or far from the car. */
	static bool TakesNewSpecies(bool bPhoto, bool bLoading, double FromCarCm) { return bPhoto && (bLoading || FromCarCm > KeepSpeciesCm); }

	/** Whether a planted tree's trunk stands within MarginCm of a place (world cm, across the ground). */
	bool HasTrunkNear(const FVector& WorldCm, double MarginCm) const
	{
		for (const FVector4& F : Feet) if (FMath::Square(F.X - WorldCm.X) + FMath::Square(F.Y - WorldCm.Y) < FMath::Square(F.W + MarginCm)) return true;
		return false;
	}

	/** Every planted trunk within ReachCm of a place: its foot (world cm) and radius (cm). */
	void ForTrunksNear(const FVector& WorldCm, double ReachCm, TFunctionRef<void(const FVector&, double)> Each) const
	{
		for (const FVector4& F : Feet) if (FMath::Square(F.X - WorldCm.X) + FMath::Square(F.Y - WorldCm.Y) < FMath::Square(ReachCm + F.W)) Each(FVector(F.X, F.Y, F.Z), F.W);
	}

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

	/** The tree models stand ready, or this place gets none: the start waits for it, so no tree changes its shape in view. */
	bool AreModelsBuilt() const { return !IsActorTickEnabled() || (bMeshesTried && ModelQueue.IsEmpty()); }
	/** May the next model be built now? Not while packages load or its mesh compiles (editor), but never later than UntilS. */
	static bool MayBuildModel(int32 PackagesLoading, bool bMeshCompiling, double NowS, double UntilS)
	{
		return NowS >= UntilS || (PackagesLoading <= 0 && !bMeshCompiling);
	}
	/** The longest wait for the models' packages (s, estimate: they took 2.1 s on the game thread at Daytona, 2026-12-22). */
	static constexpr double ModelWaitS = 10.0;

private:
	friend struct FOsdsTreesTestAccess;
	struct FFetch;
	bool BuildMeshes();
	void Refresh();

	/** [(species * CrownShapes + shape) * 3 + level]. With osds.Trees.One only level 2 is there, the others are null (as in Meshes). */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>> Rings;

	/** osds.Trees.One below Ultra: for each level 2 ring one that draws nothing but the near trees' shadows. */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>> ShadowRings;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMesh>> Meshes;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInterface>> Materials;

	FLinearColor AppliedWind = FLinearColor(0.0f, 0.0f, -1.0f, 0.0f);

	/** The rings OsdsWind moves and lights. Kind: 0 broadleaf, 1 conifer, 2 shrub. */
	struct FWindRing
	{
		TWeakObjectPtr<UHierarchicalInstancedStaticMeshComponent> Ring;
		int32 Kind = 0;
	};
	TArray<FWindRing> WindRings;
	/** UnitCm: the mesh's own height. */
	void SetUpWind(UHierarchicalInstancedStaticMeshComponent* Ring, int32 Kind, float UnitCm);
	/** Gives every ring and standing tree the wind's switches when one of them changed. */
	void ApplyWind();
	int32 WindMode() const;
	int32 AppliedWindKey = -1;
	bool bWindKnown = true;
	/** How far the leaves are from full summer (0 to 1), and whether they are new or old ones. */
	float LeafTurning = 0.f;
	bool bLeafYoung = false;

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
		/** Trunks moved clear of World Sense's fences and yard things, and left out where there was no room. */
		int32 SenseMoved = 0;
		int32 SenseSkipped = 0;
		/** The components that draw this tile's trees (copies of the rings), where they stand, and the shrubs they hold. */
		TArray<TWeakObjectPtr<UHierarchicalInstancedStaticMeshComponent>> Parts;
		bool bInstalled = false;
		FVector InstalledAt = FVector::ZeroVector;
		int32 InstalledShrubs = 0;
		/** The ring each of Parts was copied from. */
		TArray<TWeakObjectPtr<UHierarchicalInstancedStaticMeshComponent>> PartRings;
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
	/** One model's ring, after every ring before it (Species: 0 broadleaf, 1 conifer; Index: the catalogue's). */
	void BuildModel(int32 Species, int32 Index);
	/** Builds the next model once it is in memory (bAll: all of them now). True when none is left. */
	bool StepModels(bool bAll);
	struct FModelWanted
	{
		int32 Species = 0;
		int32 Index = INDEX_NONE;
	};
	/** The models still to build, in ring order; no tree is planted before it is empty. */
	TArray<FModelWanted> ModelQueue;
	/** The packages still on their way, and until when they are waited for (then they load on the game thread, as in 4.3). */
	TSharedPtr<int32> ModelsLoading;
	double ModelsUntil = 0.0;
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> ModelLeafBase;
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> ModelBarkBase;
	FLinearColor ModelBarkMean = FLinearColor::Black;
	FVector ModelFadeCentre = FVector::ZeroVector;
	TArray<FTreeModel> Models[2];
	UPROPERTY(Transient)
	TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>> ModelRings;
	/** How many of our own three levels the models stand in for (osds.Trees.Models; 0: none). */
	int32 ModelLevels = 0;
	void PlantTile(const FIntPoint& Id, FTileTrees& Out);
	void PlantShrubs(const FIntPoint& Id, FTileTrees& Out);
	void InstallTile(FTileTrees& Trees, const FVector& Origin);
	void DropTileComponents(FTileTrees& Trees);
	void AddPart(FTileTrees& Trees, const FVector& Origin, UHierarchicalInstancedStaticMeshComponent* Ring, const TArray<FTransform>& List, const TArray<float>* Colours);
	static bool SameTrees(const FTileTrees& A, const FTileTrees& B);
	static void FarEnd(FLevelDraw& D, float EngineCm, float OldFadeCm, float OldBandCm, const FLevels& L);

	/** osds.Trees.Sticky: how the levels are drawn at this place. */
	FLevels Levels;
	static void ApplyDraw(UHierarchicalInstancedStaticMeshComponent* Ring, const FLevelDraw& Draw);
	/** The ring's materials measure their fade from the kept eye. */
	void KeepMaterials(UHierarchicalInstancedStaticMeshComponent* Ring);
	/** The graphics menu changed the view distance: every ring and copy takes the new numbers. */
	void FollowViewScale();
	/** Once a frame, after the camera has moved. */
	void KeepEye(UWorld* World, ELevelTick TickType, float DeltaSeconds);
	/** The camera stands at Eye now (world cm): the kept eye follows, and the materials learn of it. */
	void MoveEye(const FVector& Eye);
	FDelegateHandle PostTickHandle;
	FVector KeptEye = FVector::ZeroVector, SentEye = FVector::ZeroVector, LastEye = FVector::ZeroVector;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> KeptMaterials;
	/** Which trees of a tile (by their hash) are conifers, once decided (TakesNewSpecies). */
	TMap<FIntPoint, TMap<uint32, bool>> KeptSpecies;
};
