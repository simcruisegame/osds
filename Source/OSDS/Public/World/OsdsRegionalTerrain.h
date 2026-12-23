// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "OsdsRegionalTerrain.generated.h"

class AOsdsWorldStreamer;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class UProceduralMeshComponent;
class UTexture2D;
struct FOsdsTileBuild;
struct FOsdsWorldFrame;

/**
 * The land to the horizon: mountains, buttes, ridges and valleys 45 km round
 * the car, past the streamed driving tiles (godot-final:game/RegionalTerrain.gd).
 *
 * The atlas helper's `landscape <rx> <ry>` command (helper/regional-terrain.mjs)
 * builds a simplified triangle mesh of USGS 3DEP elevation (about 20 m
 * tolerance) for a region of 8 x 8 zoom-16 tiles and a 512 px aerial
 * photograph over the 90 km square, plus a 1536 px photograph over the middle
 * 13 km. Display only: no collision. The material sinks the mesh 65 m under
 * the driving tiles near the camera and bends it with the Earth's curvature,
 * as the Godot shader did; the height fog gives the haze.
 */
UCLASS(NotPlaceable, Transient)
class OSDS_API AOsdsRegionalTerrain : public AActor
{
	GENERATED_BODY()

public:
	AOsdsRegionalTerrain();

	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

	TWeakObjectPtr<AOsdsWorldStreamer> Streamer;

	/** Region shown now (zoom-16 tile / 8), or (-1,-1). */
	FIntPoint GetShownRegion() const { return Shown; }
	int32 NumTriangles() const { return Triangles; }

	/** The material (built from code in editor builds; saved by the OsdsBuildWorldMaterials commandlet for packaged ones). */
	static UMaterial* BuildMaterial(UObject* Outer, FName Name, EObjectFlags Flags, bool bGeometryAperture = false);
	static FString MaterialPath(bool bGeometryAperture = false);

	/** Radius of the helper's landscape (RegionalTerrain.gd RADIUS_M). */
	static constexpr double RadiusM = 45000.0;

	/**
	 * Heights no land has: a vertex whose height is further from the median of the vertices
	 * within 600 m (more where the mesh is coarse) than max(100 m, 4 x their interquartile
	 * range), with under 15 % of them within that limit of its own height (a plateau's corner
	 * has its own ground round it), takes that median (up to three passes, so a ripple's
	 * shoulders go too). Where the
	 * neighbourhood is that flat, a vertex 100 m off it would stand on a 50 degree wall to its
	 * 88 m neighbours. A corrupt elevation source pixel otherwise rings into a spike of hundreds
	 * of metres in flat country or at sea
	 * (Stonington, Maine: a 1438 m peak beside a -314 m pit on a coast at sea level). Real
	 * mountains and cliffs keep their relief: their neighbourhood's spread raises the limit.
	 * Positions in cm (x, y across, z up). Returns the number of vertices changed.
	 */
	static int32 RejectHeightOutliers(TArray<FVector>& PositionsCm);

	/** Removes regional triangles inside the footprint of installed driving terrain. */
	/** Hangs a wall DepthCm down from every edge the cut tiles left, so no sky shows between the far land and the near. Returns the walls added. */
	static int32 AddApertureSkirts(TConstArrayView<FIntPoint> Tiles, const FIntPoint& RegionCentre, double TileSideCm, double DepthCm,
		TArray<FVector>& Positions, TArray<FVector>& Normals, TArray<int32>& Indices);
	static void CutTileFootprint(const FBox2d& Footprint, TArray<FVector>& Positions, TArray<FVector>& Normals, TArray<int32>& Indices);
	static void CutVisibleTileFootprints(TConstArrayView<FIntPoint> SortedTiles, const FIntPoint& RegionCentre, double TileSideCm,
		TArray<FVector>& Positions, TArray<FVector>& Normals, TArray<int32>& Indices);

	/**
	 * The land drawn in the square of a driving tile that is not there yet (still loading, or its load failed). The far
	 * land is coarse (up to 46 m off in the Rockies), so beside a built tile it stood as a cliff or lay as a pit right
	 * across the road. Each of the Missing squares gets a grid of its own: the far land's shape, moved up or down so it
	 * starts at the built tile's edge (its ground, or its water where that is higher) and is the far land's own height
	 * again at the other side. Two squares side by side meet too; beside one left out the step to the far land stays.
	 * Ready: the tiles that are drawn; Find gives their builds. LandPositions, LandIndices: the far land before any cut.
	 * Adds to the lists and names the squares it filled in OutTiles; a square the far land does not cover is left out.
	 */
	static void AddStandIns(TConstArrayView<FIntPoint> Missing, TConstArrayView<FIntPoint> Ready, TFunctionRef<const FOsdsTileBuild*(const FIntPoint&)> Find,
		const FIntPoint& RegionCentre, double TileSideCm, TConstArrayView<FVector> LandPositions, TConstArrayView<int32> LandIndices,
		TArray<FIntPoint>& OutTiles, TArray<FVector>& Positions, TArray<FVector>& Normals, TArray<int32>& Indices);
	/** Cells along a stand-in's side: about 20 m each (estimate: finer than the far land, coarse enough to be free). */
	static constexpr int32 StandInCells = 20;
	/**
	 * The missing squares worth a stand-in, of those that touch a built tile: the ones near the car's way, a hole in the
	 * built tiles (two or more of its sides are built) and the ones beside a hole. The plain outer ring is left to the
	 * far land as before: nothing is wrong there, and all of it was up to 19,200 triangles round 5 x 5 tiles.
	 */
	static TArray<FIntPoint> StandInSquares(TConstArrayView<FIntPoint> Ready, TFunctionRef<bool(const FIntPoint&)> IsNearWay);
	/** Near the car's way: within this many tiles of it, about 200 m (estimate). */
	static constexpr double StandInWayTiles = 0.5;

private:
	struct FJob;
	void StartJob(const FIntPoint& Region);
	void Install(FJob& Job);
	/** The sharp photographs (the helper's landscape-photos), swapped in once the hills stand; missing ones are asked for again. */
	struct FSharpJob;
	void StartSharpPhotos();
	void InstallSharpPhotos(FSharpJob& Done);
	TSharedPtr<FSharpJob, ESPMode::ThreadSafe> SharpJob;
	int32 SharpWanted = 0, SharpTries = 0;
	double NextSharp = 0.0;
	void UpdateAperture(const FOsdsWorldFrame& Frame, const FIntPoint& FocusTile);
	void SetTerrainVisibility(bool bVisible);

	UPROPERTY(Transient)
	TObjectPtr<UProceduralMeshComponent> Mesh;

	UPROPERTY(Transient)
	TObjectPtr<UProceduralMeshComponent> ApertureMesh;
	TArray<FVector> AperturePositions;
	TArray<FVector> ApertureNormals;
	TArray<int32> ApertureIndices;
	TArray<FIntPoint> ApertureTiles;
	TArray<FIntPoint> ApertureCandidates;
	bool bGeometryAperture = true;
	bool bApertureInstalled = false;
	bool bApertureMeets = false; // built with osds.World.FarLandMeets on
	/** The squares asked for in the aperture that is up (one the far land does not cover stays empty), and when to look again. */
	TArray<FIntPoint> ApertureSquares;
	double NextStandIns = 0.0;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> Material;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> BaseMaterial;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UTexture2D>> Textures;

	TSharedPtr<FJob, ESPMode::ThreadSafe> Job;
	FIntPoint Requested = FIntPoint(-1, -1);
	FIntPoint Shown = FIntPoint(-1, -1);
	FIntPoint Failed = FIntPoint(-1, -1);
	double RetryAt = 0.0;
	double NextPoll = 0.0;
	int32 Triangles = 0;
	/** The snow mask of the region shown (256 px over the 90 km square), for the ground of the driving tiles. */
	TArray<FColor> SnowMask;
	int32 SnowMaskSize = 0;
	double NextSnowGround = 0.0;
	void ApplySnowToTiles();
	uint32 SeenGeneration = 0;
	FString SeenTitle;
};
