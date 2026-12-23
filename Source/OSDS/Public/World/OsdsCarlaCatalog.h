// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class UStaticMesh;

/**
 * The CARLA art OSDS places (CC-BY 4.0, CARLA Team; fetched into Content/Carla by
 * scripts/fetch-carla.ps1): data/carla/props.json names each model, what it is (grass, bush, tree,
 * crop, prop), the climate bands it belongs in, how far it is drawn, and whether it casts shadows or
 * stops the car. The tile builder picks entries by rule on its worker (Entries, Find); the tile
 * loads the meshes on the game thread (Mesh). Without the art every lookup is empty and the world
 * is built as before.
 */
struct OSDS_API FOsdsCarlaEntry
{
	FString Key;
	/** The asset, /Game/Carla/Static/..., or a model file under data/ (data/art/props/*.glb). */
	FString Path;
	/** grass, bush, tree, crop, prop */
	FString Kind;
	/** Climate bands (north, south, wet, dry, tropic) it belongs in; empty: all. */
	TArray<FString> Bands;
	double CullM = 120.0;
	bool bShadow = false;
	bool bCollide = false;
	double MinScale = 0.85;
	double MaxScale = 1.15;
	/** Street furniture (OsdsStreetProps) rather than a plant placed by OsdsTileDetail. */
	bool bFurniture = false;
	/** Turn that brings the model's front (+X: toward the road) round, degrees. */
	double YawDeg = 0.0;
	/** How a place's colour paints it: none, saturated (the coloured parts), all. */
	FString Tint;
	/** The model's own main colour (linear), to keep its light and dark when tinted. */
	FLinearColor Native = FLinearColor(0.2f, 0.2f, 0.2f);
	/** Roughness and metalness where the model has no usable ORM map. */
	double Rough = 0.6;
	double Metal = 0.0;
	/** The model's maps by path (colour, normal, ORM), when its CARLA material cannot draw as instances: it takes the game's own prop material (OsdsStreetProps::OwnMaterial). Empty: the CARLA material. */
	TArray<FString> Textures;
	/** Shadows only within this distance (m); 0: as far as it is drawn. */
	double ShadowM = 0.0;
	/** Furniture: a per-axis size factor on every instance (props.json "scale_xyz"), to bring a model to the real object's size; each use names its source. */
	FVector ScaleXYZ = FVector::OneVector;
	/** Over 0: the model is scaled so its largest extent is this many metres (times the instance's scale); props.json "size_m". */
	double SizeM = 0.0;
	/** A tree (kinds tree_leaf, tree_bare, tree_pine; AOsdsTrees): its leaf and bark colour maps by name, each with its mean colour (linear; a leaf map's over its leaves), and the level of detail to draw (0 for a Nanite mesh). */
	TMap<FString, FLinearColor> LeafMaps;
	TMap<FString, FLinearColor> BarkMaps;
	int32 Lod = 0;

	// ---- From the asset knowledge map (data/knowledge/assets/carla.json, docs/asset-map.md); empty for props.json rows.
	/** Where a builder stands it: sidewalk, verge, roadside, lot, roof, work_zone, fence_line, yard, park, pit_lane, paddock, spectator. */
	FString Where;
	/** Place types it belongs in (downtown, main_street, suburb, rural, highway, industrial, park, race_venue); empty: any. */
	TArray<FString> Places;
	/** OpenStreetMap tags it stands for ("amenity=bench"), for builders that place mapped things. */
	TArray<FString> Osm;
	/** Install tier: light (in every installer) or full (the Full installer's extra chunk). */
	FString Tier;
	/** Groups per 100 m of road side (or per building for lot and roof), before the place's facts. */
	double Per100m = 0.0;
	/** Least distance between two groups of this kind, m. */
	double SpacingM = 0.0;
	/** From the kerb face (sidewalk), the paved edge (verge, roadside) or the wall (lot), m. */
	double SetbackM = 0.0;
	/** How deep it is across the walk, m; 0: twice its radius (a bench is 1.8 m long but 0.64 m deep). */
	double DepthM = 0.0;
	/** Extra setback drawn per group: SetbackM + [0, SetbackSpanM]. */
	double SetbackSpanM = 0.0;
	/** Pieces per group, and how far they spread, m. */
	int32 ClusterMin = 1;
	int32 ClusterMax = 1;
	double ClusterRM = 0.0;
	/** road (front toward the road), along (parallel to it), away, random. */
	FString Facing;
	/** Random turn added to the facing, degrees either way. */
	double YawJitterDeg = 0.0;
	/** Place facts that multiply its density (region:south 1.6, season:winter 0.3 ...), like yard-objects.json. */
	TMap<FName, double> Facts;
	/** Seasons it shows in (summer, autumn, winter, spring); empty: all. */
	TArray<FString> Seasons;
	/** Half its footprint, m: what must be clear of roads, buildings and other pieces. */
	double RadiusM = 0.5;
	/** For linear kinds (fence_line, work_zone barriers): the model's length along X, m. */
	double LengthM = 0.0;
	/** Raise (+) or sink (-) the model from the ground it stands on, m (a gutter grate sits flush). */
	double ZOffsetM = 0.0;
	/** 0 or more: a group is one row of the same model along the street with this much air between two pieces, m (bollards, a scaffold); below 0: strewn within ClusterRM. */
	double RowGapM = -1.0;
	/** Over 0: only within this distance of a shop, restaurant or hotel on the map, m (cafe tables). */
	double NearTradeM = 0.0;
	/** A row of data/knowledge/assets/more.json (4.4): FindWhere leaves it out while osds.World.AssetDressing.More is 0. */
	bool bMore = false;

	// ---- A row of data/knowledge/assets/world-props.json (4.4).
	/** Left out while osds.World.WorldProps is 0, and loaded in steps when a tile first needs it (OsdsStreetProps::Want), not at the start. */
	bool bLate = false;
	/** Its coarser meshes: file and the distance they start at, m, near first. */
	TArray<TPair<FString, double>> Lods;
	/** What a car hits: centre and size, cm, in the model's own frame. Empty: its bounding box. */
	TArray<TPair<FVector, FVector>> BoxesCm;
};

namespace OsdsCarlaCatalog
{
	/** The catalogue (read once; empty when the art or the file is missing). Safe on any thread. */
	OSDS_API const TArray<FOsdsCarlaEntry>& Entries();
	/** The entries of a props.json text whose model is in this build (the others are left out). */
	OSDS_API TArray<FOsdsCarlaEntry> Parse(const FString& JsonText);
	/** The entries of a kind that belong in a climate band. */
	OSDS_API TArray<int32> Find(const FString& Kind, const FString& Band);
	/** The mesh of an entry, loaded once and kept (game thread); null when it does not load. */
	OSDS_API UStaticMesh* Mesh(int32 Index);
	/** The climate band at a place (the same rough bands the building materials use). */
	OSDS_API FString BandAt(double LatDeg, double LonDeg);
	/** The entries a builder may place for a "where", at a place type and climate band (Light-only installs drop the Full rows: they are not in the build). */
	OSDS_API TArray<int32> FindWhere(const FString& Where, const FString& Place, const FString& Band);
	/** How many entries came from the asset knowledge map (data/knowledge/assets/carla.json). */
	OSDS_API int32 MapEntries();
	/** osds.World.AssetDressing.More: the rows of data/knowledge/assets/more.json, the walls the map has and a paddock's barriers are placed. Any thread. */
	OSDS_API bool MoreOn();
	/** osds.World.WorldProps: the rows of data/knowledge/assets/world-props.json are placed. Any thread. */
	OSDS_API bool WorldPropsOn();
}
