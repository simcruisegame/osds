// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Presentation/OsdsCarMaterialRoles.h"

class UMaterial;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UTexture2D;
struct FOsdsGltfMaterial;
struct FOsdsGltfModel;
struct FOsdsCarPresentationProfile;

/** The three shared master materials every car surface is an instance of. */
enum class EOsdsCarMaster : uint8
{
	/** Clear-coat lit, opaque, two-sided, world-space normal with procedural surface detail. */
	Opaque,
	/** As Opaque but alpha-masked (grilles, meshes with cut-outs). */
	Masked,
	/** Thin translucent glass and lamp lenses: coloured transmittance and Fresnel reflection. */
	Glass,
	/** The lap ghost: one pale colour, dithered to about a third covered (temporal AA resolves it to a see-through car). */
	Ghost,
};

/**
 * Builds and caches the car master materials and makes role instances.
 *
 * The masters are generated from C++ (a material graph around two HLSL
 * custom nodes) so they merge like code: in editor builds they are built in
 * memory on first use; cooked games load the saved copies under
 * /Game/Vehicles/Materials (OSDS.SaveCarMaterials writes them).
 *
 * Surface detail is procedural in each part's local space (centimetres):
 * paint flakes and orange peel under/over the clear coat, pebble grain on
 * plastics, leather grain, cloth weave, brushed metal, lathe marks on brake
 * discs, tyre rubber. Every detail fades into roughness as it shrinks below
 * a pixel, so distant panels stay clean instead of shimmering.
 */
namespace OsdsCarMaterials
{
	OSDS_API UMaterialInterface* GetMaster(EOsdsCarMaster Master);

	/** The master a role draws with (glass, lamps and dark glass use Glass). */
	OSDS_API EOsdsCarMaster MasterFor(EOsdsCarMaterialRole Role, const FOsdsGltfMaterial* Author);

	/**
	 * A material instance for one author material in its role. Textures are
	 * loaded from the glTF's image files (sRGB for colour, linear for normal
	 * and metallic-roughness maps) and cached by path. bTrafficPictures: it takes
	 * the packed pictures of the background cars (OsdsCarTextures), which must be
	 * ready, and reads no file.
	 */
	OSDS_API UMaterialInstanceDynamic* MakeInstance(UObject* Outer, EOsdsCarMaterialRole Role,
		const FOsdsGltfModel& Model, int32 MaterialIndex, const FOsdsCarPresentationProfile& Profile, bool bTrafficPictures = false);

	/** Turn a rear-lamp (or any lamp) instance on: 0 off, 1 tail lamp, 2 brake lamp. */
	OSDS_API void SetLampLevel(UMaterialInstanceDynamic* Lamp, EOsdsCarMaterialRole Role, float Level);

	/** Load an image file as a texture (editor: with mips and compression; game: transient). */
	OSDS_API UTexture2D* LoadTexture(const FString& File, bool bSRGB, bool bNormalMap);
	/** Reads and unpacks the file on a worker, so a later LoadTexture only makes the texture. Game thread only. */
	OSDS_API void ReadTextureAsync(const FString& File, bool bSRGB, bool bNormalMap);
	/** LoadTexture would not read the file on the game thread: it is loaded, or ReadTextureAsync is done with it. */
	OSDS_API bool IsTextureRead(const FString& File, bool bSRGB, bool bNormalMap);
	/** Waits for the workers and drops what they read: before exit. Game thread only. */
	OSDS_API void DrainPictures();

#if WITH_EDITOR
	/** Save the generated masters as assets under /Game/Vehicles/Materials for cooking. */
	OSDS_API bool SaveMasters(FString& OutReport);
	/** Readies a duplicate of a code-built material for saving: no transient flag on it or anything inside it. */
	OSDS_API void PrepareSavedCopy(UMaterial* Saved);
#endif
}
