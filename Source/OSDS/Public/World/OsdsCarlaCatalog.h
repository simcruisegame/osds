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
	/** Shadows only within this distance (m); 0: as far as it is drawn. */
	double ShadowM = 0.0;
	/** Furniture: a per-axis size factor on every instance (props.json "scale_xyz"), to bring a model to the real object's size; each use names its source. */
	FVector ScaleXYZ = FVector::OneVector;
	/** Over 0: the model is scaled so its largest extent is this many metres (times the instance's scale); props.json "size_m". */
	double SizeM = 0.0;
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
}
