// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class UMaterial;
class UMaterialInterface;
class UStaticMesh;

/**
 * Street furniture drawn as models (hydrants, benches, litter bins, bollards, utility cabinets,
 * curbside mailboxes) instead of the code-built boxes of OsdsStreetFurniture: the catalogue
 * entries (data/carla/props.json) marked "furniture", placed as instances on the same spots by the
 * same rules. Each model is drawn with the game's own prop material (M_OsdsStreetProp) fed with
 * the model's textures, so a place's colour (a hydrant:yellow fact, an object's OSM colour) tints
 * it per instance. A model that does not load, whose textures cannot be read, or that has no
 * entry, leaves its kind to the code-built version (the fallback): the world never shows a
 * default-grey prop or a hole.
 *
 * Warm runs on the game thread before the first tile is built; the tile workers then ask EntryFor.
 * Until Warm has run (or with osds.World.FurnitureModels 0), EntryFor answers INDEX_NONE.
 */
namespace OsdsStreetProps
{
	/** Per-instance data the prop material reads (ISM custom data floats). */
	constexpr int32 NumCustomFloats = 8;
	/** An animal's (OsdsLife::IsAnimal): those, then where its stride is, strides a second, how much of a stride, the head's turn, the way it goes against its body, how much of it shows. */
	constexpr int32 NumAnimalFloats = NumCustomFloats + 6;

	/** Load and check every furniture model, make its materials (game thread; once per session). */
	OSDS_API void Warm();
	/** Forget the state (tests): the next Warm checks again. */
	OSDS_API void ResetForTests();
	/** The catalogue entry to place for a furniture kind (hydrant, bench, bin, bollard, utility_box, mailbox); INDEX_NONE: build the code version. Any thread. */
	OSDS_API int32 EntryFor(const FString& Kind, uint32 Hash);
	/** How far to raise an entry's instance so the model's bottom meets the ground (cm; a little sunk). Any thread, after Warm. */
	OSDS_API double BaseOffsetCm(int32 Entry);
	/** Why an entry is not drawn as a model (empty when it is), after Warm. */
	OSDS_API FString Problem(int32 Entry);
	/** The material for an entry's slot (null: keep the mesh's own). Game thread, after Warm. */
	OSDS_API UMaterialInterface* Material(int32 Entry, int32 Slot);
	/**
	 * The prop material with maps named by path (colour, normal, ORM; the last two may be missing), for a model
	 * whose own CARLA material cannot draw as instances (no instancing flag, or it does not compile) and would
	 * draw the engine's grey. One per set of maps. bOnGround false: no splash dirt at its foot. Null when the
	 * colour map does not load. Game thread.
	 */
	OSDS_API UMaterialInterface* OwnMaterial(const TArray<FString>& Textures, double Rough, double Metal, bool bOnGround = true);
	/** A model that comes without simple collision gets its bounding box, so a car stops at it. Game thread, before a component of it registers. */
	OSDS_API void GiveCollision(UStaticMesh* Mesh);
	/** The mesh of a model that is not a cooked asset (data/art/props/*.glb), built once. Game thread. */
	OSDS_API UStaticMesh* LoadModelMesh(const FString& Path);

	/**
	 * A late entry (FOsdsCarlaEntry::bLate): its files are read on a worker, its pictures packed there too (OsdsCarTextures),
	 * and its mesh is built here, at most one a frame. Ask again until it is Ready or Failed. bNow: all of it here and now
	 * (tests, runs that draw nothing). Game thread, after Warm.
	 */
	enum class ELoad : uint8 { Waiting, Ready, Failed };
	OSDS_API ELoad Want(int32 Entry, bool bNow = false);
	/** The mesh of a late entry: loads it at once when Want has not. Game thread. */
	OSDS_API UStaticMesh* LateMesh(int32 Entry);

	/**
	 * The per-instance floats: tint 1 (linear RGB) and its amount, tint 2 and its amount.
	 * An amount of 0 keeps the model's own colour.
	 */
	OSDS_API void PackTint(const FLinearColor& Tint1, float Amount1, const FLinearColor& Tint2, float Amount2, float Out[NumCustomFloats]);

	/** The saved prop material (packaged builds); the editor builds it in code. */
	OSDS_API FString MaterialPath(bool bAnimal = false);
	/** bAnimal: the same with legs that swing, a head that turns and a fade (OsdsBendShader.h), for the animals alone: nothing else pays for it. */
	OSDS_API UMaterial* BuildMaterial(UObject* Outer, FName Name, EObjectFlags Flags, bool bAnimal = false);
	/** Whether an animal's material can move its legs; without it the animal must not travel. Game thread. */
	OSDS_API bool CanBend();
	/** The textures of the furniture models above this size are capped at it when the materials are saved (installer size). */
	constexpr int32 MaxTexturePx = 1024;
	/** The furniture models' textures found by Warm. Game thread. */
	OSDS_API TArray<FString> TexturePaths();
	/**
	 * Editor (OsdsBuildWorldMaterials): save the prop material and its default texture under
	 * /Game/World/Materials, and cap the furniture models' textures at MaxTexturePx in the fetched
	 * Content/Carla copy (a model's 2048 px maps would add some 30 MB to the installer).
	 */
	OSDS_API bool SaveAssets(FString& OutReport);
}
