// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsBrush.h"
#include "OsdsWorldTile.generated.h"

class UProceduralMeshComponent;
class UInstancedStaticMeshComponent;
class UTextRenderComponent;
class UStaticMeshComponent;
class UMaterialInstanceDynamic;
class UTexture2D;
class UPrimitiveComponent;
class UOsdsWorldResources;

/**
 * One streamed zoom-16 tile: terrain, road ribbons, curbs, markings and water
 * in one procedural mesh (one section per layer). Terrain, asphalt and
 * concrete carry collision (complex as simple), so the car's wheels meet the
 * same triangles that are drawn. The actor sits at the tile's north-west
 * corner in the drive's local frame.
 */
/** The cars that park (and drive): which model a random byte picks, and which body colour. */
namespace OsdsParkedCars
{
	OSDS_API const TCHAR* CarFor(uint8 Pick);
	/** Every model a parked or traffic car can be (to build them all before the drive). */
	OSDS_API TArray<FString> AllCarIds();
	OSDS_API FLinearColor ColourFor(uint8 Byte);
	/** Whether the pictures of all these models are here (or cannot be read); starts what is missing. For the loading screen, once the models are built. */
	OSDS_API bool ArePicturesReady();
	/** Whether a car that appears here now would be seen to pop in, or stand on the player: in view within 160 m, or within 25 m on any side. */
	OSDS_API bool WouldPopIn(const FVector& PlaceCm, const FVector& CameraCm, const FVector& CameraForward);
}

UCLASS(NotPlaceable, Transient)
class OSDS_API AOsdsWorldTile : public AActor
{
	GENERATED_BODY()

public:
	AOsdsWorldTile();

	/** Create the mesh sections, collision and per-tile materials (game thread). */
	/** Photo16: the tile's own zoom-16 photograph, drawn on the ground instead of its quarter of Aerial. */
	void Install(const TSharedRef<FOsdsTileBuild>& InBuild, UOsdsWorldResources* Resources, UTexture2D* Aerial, bool bAsyncCollision, UTexture2D* Photo16 = nullptr);

	FIntPoint GetTileId() const { return TileId; }
	const FOsdsTileBuild* GetBuild() const { return Build.Get(); }
	/** The build to hold on a worker thread: its roads, ground heights and grass map do not change once installed. */
	TSharedPtr<FOsdsTileBuild> ShareBuild() const { return Build; }
	/** A newly streamed neighbour can bring walls that extend into this tile. */
	void CullPalmsAgainst(const FOsdsTileBuild& Neighbour);
	/** Frees the road faces kept for the start pick (FOsdsTileBuild::RoadTops) once the car is placed. */
	void DropRoadTops() { if (Build.IsValid()) Build->RoadTops.Reset(); }
	/** The named places' lettering on this tile. */
	const TArray<TObjectPtr<UTextRenderComponent>>& GetSigns() const { return SignComponents; }

	/** Drivable surface height (m) at tile metres: the carriageway where there is one, else the ground. */
	double SurfaceHeightAt(const FVector2d& TileMetres) const;

	/**
	 * The physics scene holds the tile's collision. With asynchronous cooking a
	 * tile is drawn a few frames before its triangles can be hit; a car placed
	 * in that window would fall through. Probed with a trace through the tile
	 * centre (terrain covers the whole tile), remembered once true.
	 */
	bool IsCollisionReady() const;
	bool HasVisibleTerrain() const;

	/**
	 * Places up to Budget of the tile's waiting parked cars (game thread, a few a frame so
	 * a tile streaming in does not hitch); returns how many it placed. A stall whose car's pictures
	 * are not here yet is held, and filled later where the player does not see it happen.
	 */
	int32 PlaceParkedCars(int32 Budget);
	/** The stalls to fill (Install calls it with the build's). */
	void QueueParkedCars(TArray<FOsdsParkedCar>&& Stalls);

	/**
	 * The rest of the install, spread over frames: the ground mask, one collision section at
	 * a time, the palms, the signs. Runs steps until BudgetMs is spent (at least one); returns
	 * the milliseconds used. The tile is not collision-ready until its collision step has run.
	 */
	double ContinueInstall(double BudgetMs);
	bool HasPendingInstall() const { return PendingSteps.Num() > 0; }
	/** False too when all that is left is one step that waits for its models: the next tile can go in meanwhile. */
	bool HasInstallWork() const { return PendingSteps.Num() > (bStepWaits ? 1 : 0); }
	/** Adds a step after the ones queued now. It returns false while it waits for something: it is run again later. */
	void AddInstallStep(TFunction<bool()> Step);
	/** The tile's times so far (OsdsTileTimes.h); the tile adds its install. Called just before Install. */
	void KeepTimes(const FOsdsTileTimes& InTimes);
	/** True once, when the last step has run and the collision is ready: the whole times. Asked every frame. */
	bool TakeTimes(FOsdsTileTimes& Out);

	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	/**
	 * Dry grip of the surface under a collision face, as a multiplier on dry asphalt
	 * (FHitResult::FaceIndex of a trace with bReturnFaceIndex), and how much rain takes
	 * from it when soaked (0..1). Safe to call from the physics thread.
	 */
	void SurfaceGripAtFace(int32 FaceIndex, float& OutDryGrip, float& OutWetLoss) const;
	/** The same, with what the face is (EOsdsSurfaceKind). */
	void SurfaceAtFace(int32 FaceIndex, float& OutDryGrip, float& OutWetLoss, uint8& OutKind) const;
	/**
	 * What a tyre stands on in detail (EOsdsSurfaceType) under a collision face, and the thin strip under a tread
	 * footprint RadiusM about a ground point (world cm): painted lines and sealed cracks, with the share of the
	 * footprint on it (OsdsSurfaceStrips). Safe to call from the physics thread.
	 */
	void SurfaceTypeAt(int32 FaceIndex, const FVector& GroundCm, double RadiusM, uint8& OutType, uint8& OutStrip, float& OutStripShare) const;
	/** How deep (m) drawn water stands over a point of the ground (world cm), 0 on land. Any thread. */
	double WaterDepthM(const FVector& GroundCm) const;
	/** How far down (m) the road is at a point (world cm) in a pothole the Brush painted (OsdsBrush::DipM), 0 elsewhere. Any thread. */
	double BrushDipM(const FVector& GroundCm) const;
	/** The puddle over a face of a paved road (m deep; OsdsPuddles), with the environment's road water 0-1. Any thread. */
	double PuddleDepthM(int32 FaceIndex, const FVector& GroundCm, const FVector& Normal, double Wetness) const;
	/** Whether the Brush painted this tile when it was built. */
	bool HasBrushPaint() const { return bBrushPainted; }
	/** osds.Brush and its families again: the marks, the things and the old shader layers they replace. */
	void ApplyBrushSwitches();

	/** The layer of a collision face (FHitResult::FaceIndex of a complex trace on Mesh); Count when it is not known. */
	EOsdsTileLayer LayerAtFace(int32 FaceIndex) const;

	/**
	 * The world build view (UOsdsWorldBuildView): draws only the first Shown of EOsdsBuildLayer, the rest in
	 * Hidden and the ground in Bare while it has no photograph yet. All layers: the tile's own materials again.
	 */
	void ShowBuildLayers(int32 Shown, UMaterialInterface* Hidden, UMaterialInterface* Bare);

	/** Night lighting of the tile's materials, 0..1: lit windows and street-light lenses (neon brightens). */
	void SetLightsOn(float Amount, float Day = 1.f); // Day: outdoor light, 1 in full sun
	float GetLightsOn() const { return LightsOn; }

	UPROPERTY(VisibleAnywhere, Category = "OSDS|World")
	TObjectPtr<UProceduralMeshComponent> Mesh;

	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> MaskTexture;
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> RecipeTexture; // the ground recipe (OsdsGroundRecipe), or null
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> RoadMemoryTexture; // the road's surveyed age, cracks and traffic (OsdsRoadMemory), or null
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> ScanMatTexture; // the material map (scan classes as kit slices), or null

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> Materials;

	/** What is drawn: the tile's layers as one static mesh (null in headless runs). */
	UPROPERTY(Transient)
	TObjectPtr<UStaticMeshComponent> RenderMesh;

	/** Its fence mesh, cables and overhead wires (OsdsThin), or null. */
	UPROPERTY(Transient)
	TObjectPtr<UStaticMeshComponent> ThinMesh;

	/** Its lakes, rivers and sea when they are see-through (OsdsRealWater), or null: apart, so the engine's water passes run only in view of it. */
	UPROPERTY(Transient)
	TObjectPtr<UStaticMeshComponent> WaterMesh;
	/** The material of WaterMesh, or null. */
	UMaterialInstanceDynamic* GetRealWater() const;

	/** The tile's palms, one instanced component per shared palm mesh. */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UInstancedStaticMeshComponent>> PalmComponents;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UInstancedStaticMeshComponent>> PropComponents;

	/** The cows or dogs of one model on this tile, in PropComponents too. AOsdsLife moves them. */
	struct FHerd
	{
		int32 Entry = INDEX_NONE;
		TWeakObjectPtr<UInstancedStaticMeshComponent> Body, Shadow; // Shadow: throws the near shadow, or null
		TArray<FPrimitiveInstanceId> BodyIds, ShadowIds;
		TArray<FTransform> Places;   // as they were put down
		TArray<int32> Spots;         // FOsdsTileBuild::Animals
	};
	TArray<FHerd> Herds;

	/** The tile's parked cars (attached, so they move with the floating origin). */
	/** The named places' lettering (FOsdsTileBuild::Signs). */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UTextRenderComponent>> SignComponents;

	UPROPERTY(Transient)
	TArray<TObjectPtr<AActor>> ParkedCars;

	/** The Brush's marks (cut-out pieces) and things (one instanced component per mesh, distance and family). */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UPrimitiveComponent>> BrushComponents;

private:
	FIntPoint TileId = FIntPoint::ZeroValue;
	TSharedPtr<FOsdsTileBuild> Build;
	mutable bool bCollisionReady = false;
	/** The step that cooks all of the tile's collision has run (the cook itself may still be under way). */
	bool bCollisionAsked = false;
	float LightsOn = 0.f;
	bool bBrushPainted = false;
	/** Per BrushComponents entry: its family (OsdsBrush::EFamily), or 0xFF for a piece of marks. */
	TArray<uint8> BrushFamilies;
	/** Whether the build view shows the small things (ShowBuildLayers). */
	bool bBrushShown = true;
	float DayLevel = 1.f;
	TArray<FOsdsParkedCar> ParkedWaiting;
	/** Stalls whose car had no pictures yet when their turn came, and the next one to look at. */
	TArray<FOsdsParkedCar> ParkedHeld;
	int32 HeldNext = 0;
	/** The next stall to fill now; false when none can be. */
	bool NextParkedCar(FOsdsParkedCar& Out);
	/** Static mesh slot -> tile layer. */
	TArray<int32> RenderSlots;
	/** Install steps not run yet, in order (ContinueInstall). */
	TArray<TFunction<void()>> PendingSteps;
	/** The last step run must run again (its models are still loading); it is the last in PendingSteps then. */
	bool bStepWaits = false;
	/** The times for the tile's log line, and how far they are: none kept, its steps still run, only the collision is waited for, told. */
	FOsdsTileTimes Times;
	enum class ETimes : uint8 { None, Installing, Collision, Told };
	ETimes TimesAt = ETimes::None;
	/** Mesh sections that get collision once they are all in. */
	TArray<int32> CollisionSections;

	/** Collision faces in section order: where each layer's faces start, and which asphalt faces are gravel. */
	struct FSurfaceMap
	{
		TArray<int32> FirstFace;
		TArray<uint8> Layer;
		int32 AsphaltFirstFace = -1;
		TBitArray<> GravelAsphalt;
		/** EOsdsSurfaceType per face of the asphalt and concrete layers (FOsdsTileBuild::AsphaltSurface, ConcreteSurface). */
		TArray<uint8> AsphaltType;
		int32 ConcreteFirstFace = -1;
		TArray<uint8> ConcreteType;
		/** The painted lines (the Paint layer's triangles, tile metres) for the tread, and the texture anchor (m) the
		 *  asphalt shader draws its sealed cracks about. */
		TSharedPtr<const struct FOsdsPaintGrid, ESPMode::ThreadSafe> Paint;
		FVector2d AnchorM = FVector2d::ZeroVector;
		/** FOsdsTileBuild::WaterLevels. */
		TArray<float> WaterLevels;
		int32 WaterCells = 0;
		double TileSizeM = 0.0;
		/** FOsdsBrushPaint::Bumps. */
		TArray<FOsdsBrushBump> Bumps;
		/** The asphalt layer for its wheel paths: a vertex's x, y (tile metres), metres from the centre line and half width; three a face. */
		TArray<FVector4f> RoadAcross;
		TArray<int32> RoadFaces;
	};
	TSharedPtr<const FSurfaceMap, ESPMode::ThreadSafe> SurfaceMap;
	mutable FCriticalSection SurfaceLock;
};
