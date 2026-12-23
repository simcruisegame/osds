// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "UObject/Object.h"
#include "World/OsdsTileBuilder.h"
#include "OsdsWorldResources.generated.h"

class UMaterialInterface;
class UMaterial;
class UTexture2D;
class UStaticMesh;
class UMaterialInstanceDynamic;

/** The open water: its level (the tide) and its swell. */
struct FOsdsSeaSurface
{
	float LevelCm = 0.0f;
	float WaveScale = 1.0f;
	FLinearColor WaveDir = FLinearColor(1.f, 0.f, 0.f, 0.f);
	bool operator==(const FOsdsSeaSurface& O) const { return LevelCm == O.LevelCm && WaveScale == O.WaveScale && WaveDir == O.WaveDir; }
};

/** What the live weather and the tide do to the world's surfaces. Unset: the materials keep their own values. */
struct FOsdsSurfaceWeather
{
	/** Road water 0..1 ("Wet"). */
	TOptional<float> Wet;
	TOptional<FOsdsSeaSurface> Sea;
	bool operator==(const FOsdsSurfaceWeather& O) const { return Wet == O.Wet && Sea == O.Sea; }
};

/**
 * Materials and shared textures of the streamed world.
 *
 * Materials are defined in code (OsdsWorldMaterials::BuildMaterial):
 * one HLSL node per surface (ground, asphalt, concrete, paint, water) reading
 * the photograph, the land-cover mask and CC0 detail photographs, with
 * world-anchored texture coordinates so detail runs on across tile seams.
 * The commandlet OsdsBuildWorldMaterials saves them as assets under
 * /Game/World/Materials for cooked builds; an editor build creates them in
 * memory when the assets are absent, so a fresh checkout runs without them.
 *
 * Detail textures are the repository's licensed photographs (Credits.txt):
 * data/art/ground/asphalt.jpg (Poly Haven Asphalt Floor, CC0), data/art/ground/grass-detail.jpg
 * and data/art/ground/mineral-ground.png (Poly Haven Sandy Gravel 02, CC0).
 */
UCLASS()
class OSDS_API UOsdsWorldResources : public UObject
{
	GENERATED_BODY()

public:
	/** Load materials and detail textures (game thread). */
	void Initialise();

	UMaterialInterface* GetLayerMaterial(EOsdsTileLayer Layer) const;

	/**
	 * A tile's own instance of a layer material: it is kept in a list (weakly), and takes the weather of now.
	 * The list is what the rain, the tide, the track's rubber and a sharper photograph go through. A search of every object in the game
	 * for them cost 57 to 145 ms every 3 s in Chicago, more with each tile (2026-12-23).
	 */
	void AddLayerInstance(EOsdsTileLayer Layer, UMaterialInstanceDynamic* Instance);
	/** Every living instance of a layer (game thread). */
	void ForEachLayerInstance(EOsdsTileLayer Layer, TFunctionRef<void(UMaterialInstanceDynamic&)> Do);
	/** The rain, tide and waves on every layer instance, now and later ones. Returns how many it wrote to: 0 when nothing changed. */
	int32 SetSurfaceWeather(const FOsdsSurfaceWeather& Weather);

	/** A cached aerial photograph by key, or null. */
	UTexture2D* FindAerial(const FString& Key) const;
	/** Forgets a photograph only one tile used (a zoom-16 one) when that tile unloads, so its memory is freed. */
	void ForgetAerial(const FString& Key) { Aerials.Remove(Key); }
	/** Create and cache an aerial texture from decoded pixels (game thread). */
	UTexture2D* AddAerial(const FString& Key, const TArray<FColor>& Pixels, int32 Width, int32 Height);
	void TrimAerials(const TSet<FString>& Keep);
	/** Swaps an aerial for a new image (the AI detail engine's result); returns the old texture, or null. */
	UTexture2D* ReplaceAerial(const FString& Key, const TArray<FColor>& Pixels, int32 Width, int32 Height, UTexture2D*& OutNew);
	/** As AddAerial and ReplaceAerial, from a mip chain built off the game thread (BuildMipChain). */
	UTexture2D* AddAerialMips(const FString& Key, TArray<TArray<FColor>>&& Mips, int32 Width, int32 Height);
	UTexture2D* ReplaceAerialMips(const FString& Key, TArray<TArray<FColor>>&& Mips, int32 Width, int32 Height, UTexture2D*& OutNew);

	/**
	 * The box-filtered mip chain of an image (in sRGB-decoded space for colour images), level 0
	 * first. Pure: any thread. A 2048 px photograph's chain costs about 80 ms, too much for a frame.
	 */
	static void BuildMipChain(const TArray<FColor>& Pixels, int32 Width, int32 Height, bool bSRGB, TArray<TArray<FColor>>& OutMips);
	/** A texture from a mip chain (game thread; only copies). */
	static UTexture2D* CreateTextureFromMips(UObject* Outer, FName Name, TArray<TArray<FColor>>&& Mips, int32 Width, int32 Height, bool bSRGB, bool bWrap);

	UPROPERTY()
	TArray<TObjectPtr<UMaterialInterface>> LayerMaterials;

	UPROPERTY()
	TObjectPtr<UTexture2D> AsphaltTexture;
	UPROPERTY()
	TObjectPtr<UTexture2D> GrassTexture;
	UPROPERTY()
	TObjectPtr<UTexture2D> SandTexture;
	UPROPERTY()
	TObjectPtr<UTexture2D> BlankTexture;

	FLinearColor AsphaltMean = FLinearColor(0.2f, 0.2f, 0.2f);
	FLinearColor GrassMean = FLinearColor(0.2f, 0.2f, 0.2f);
	FLinearColor SandMean = FLinearColor(0.2f, 0.2f, 0.2f);

	UPROPERTY()
	TMap<FString, TObjectPtr<UTexture2D>> Aerials;

	/**
	 * The palm variants every tile instances (OsdsTileDetail::BuildPalmVariant):
	 * static meshes built once at start, drawn through the static path so their virtual
	 * shadow pages stay cached; a capsule round the bole is their collision.
	 */
	UPROPERTY()
	TArray<TObjectPtr<UStaticMesh>> PalmMeshes;

	/** The building material with the shared detail textures, for the palm trunks. */
	/** The AI detail kit's two atlases (albedo ratio, normal), data/art/detail-kit. */
	UPROPERTY()
	TObjectPtr<UTexture2D> DetailAlbTexture;
	/** AI-painted rooms behind the windows (lab/rooms); null when the art is missing. */
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> RoomsTexture;
	/** AI-painted wear for walls, roads and ground (lab/surfaces); null when the art is missing. */
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> WearTexture;
	UPROPERTY()
	TObjectPtr<UTexture2D> DetailNrmTexture;

	/**
	 * The Material layer's textures (issue #178, World/OsdsMaterialLayer.h): the knowledge table as texels,
	 * and two atlases of CC0 scans (albedo as a ratio over each scan's mean, and normal, roughness ratio and
	 * height). Set as "MatTab", "AtlasAlb" and "AtlasDat" on the building material. Null when the layer is
	 * off; the atlases alone are null when data/art/cc0 is not fetched (scripts/fetch-cc0.ps1), and then the
	 * building shader keeps the knowledge's numbers and the drawn coursing without the scans' detail.
	 */
	UPROPERTY()
	TObjectPtr<UTexture2D> MaterialTableTexture;
	UPROPERTY()
	TObjectPtr<UTexture2D> MaterialAlbedoAtlas;
	UPROPERTY()
	TObjectPtr<UTexture2D> MaterialDataAtlas;
	/** How many of the atlases' scan sets lack a map that could be read (0 when the layer is off). The pre-flight fails on it. */
	int32 MaterialScansNotLoaded = 0;

	/** The field noise (FieldNoiseSize square, wrapping): see MakeFieldNoise. Set as "FieldNoise" on the ground and the landscape. */
	UPROPERTY()
	TObjectPtr<UTexture2D> FieldNoiseTexture;

	UPROPERTY()
	TObjectPtr<UMaterialInstanceDynamic> PalmBarkMaterial;
	/** The fronds of every palm: the palm meshes carry it, so the live wind ("WindMs", "WindDir") is set once, here. */
	UPROPERTY()
	TObjectPtr<UMaterialInstanceDynamic> PalmFrondMaterial;

	static constexpr int32 FieldNoiseSize = 1024;
	/**
	 * The grass field's and the steep ground's noise, made once instead of hashed per pixel:
	 * four independent channels of three-octave value noise (256, 512 and 1024 cells a repeat,
	 * weights 0.571, 0.286, 0.143, smooth-step interpolation), periodic over the texture, in
	 * [0, 1]. RGB is stored sRGB-encoded (so a colour sampler returns the value), A linear.
	 */
	static void MakeFieldNoise(int32 Size, TArray<FColor>& OutPixels);
	/** One channel's value at texel (X, Y) of MakeFieldNoise, before encoding (for the tests). */
	static float FieldNoiseValue(int32 Size, int32 Channel, int32 X, int32 Y);

	/** Decode a JPEG or PNG file to BGRA8 (any thread). */
	static bool DecodeImageFile(const FString& Path, TArray<FColor>& OutPixels, int32& OutWidth, int32& OutHeight);

	/** A texture with a full box-filtered mip chain (game thread). */
	static UTexture2D* CreateTexture(UObject* Outer, FName Name, const TArray<FColor>& Pixels, int32 Width, int32 Height, bool bSRGB, bool bWrap);

	/** A race venue's mesh with its levels of detail (OsdsVenueMeshes), built when a tile first needs it (game thread). */
	UStaticMesh* VenueMesh(EOsdsVenueMesh Kind);
	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMesh>> VenueMeshes;

	/** Builds PalmMeshes (game thread, after the materials and textures). */
	void BuildPalmMeshes();

	/** Mean linear colour of sRGB pixels. */
	static FLinearColor MeanLinear(const TArray<FColor>& Pixels);

	/** Builds MaterialTableTexture and the two atlases (the Material layer). */
	void BuildMaterialLayerTextures();

#if WITH_EDITOR
	/** HLSL shared by the ground and the regional landscape: struct FGF (hashes, the field noise's fetch, the grass field's meso layer). Prepend it to a Custom node's code; the node needs a "FieldNoise" texture input. */
	static const TCHAR* GrassFieldHlsl();
#endif

private:
	static bool ApplySurfaceWeather(const FOsdsSurfaceWeather& Weather, EOsdsTileLayer Layer, UMaterialInstanceDynamic& Instance);

	TArray<TWeakObjectPtr<UMaterialInstanceDynamic>> LayerInstances[static_cast<int32>(EOsdsTileLayer::Count)];
	FOsdsSurfaceWeather SurfaceWeather;
};

struct FMeshDescription;

namespace OsdsWorldMaterials
{
	/**
	 * A runtime static mesh from tile mesh buffers (positions cm, normals, colours, two UV
	 * sets), one material slot per buffer. Editor builds run the full build (tangents,
	 * a mesh distance field for Lumen), asynchronously unless bWaitForCompile; other builds
	 * the fast build. Null if the build fails.
	 */
	/** A one-material mesh with a level of detail per entry, for instancing (game thread; no ray tracing, no distance field). */
	OSDS_API UStaticMesh* BuildRuntimeLods(const FName Name, const TArray<FOsdsMeshData>& Lods);
	/** The same in two parts: the slow one (tangents) on any thread, then the mesh on the game thread. */
	OSDS_API void DescribeLods(const TArray<FOsdsMeshData>& Lods, TArray<TUniquePtr<FMeshDescription>>& Out);
	OSDS_API UStaticMesh* BuildRuntimeLods(const FName Name, const TArray<TUniquePtr<FMeshDescription>>& Lods);
	OSDS_API UStaticMesh* BuildRuntimeMesh(const FName Name, const TArray<const FOsdsMeshData*>& Parts, bool bWaitForCompile, bool bFullBuild = true);

	/** Asset path of a layer's material (/Game/World/Materials/M_OSDS<Layer>). */
	OSDS_API FString AssetPath(EOsdsTileLayer Layer);
	OSDS_API FString LayerName(EOsdsTileLayer Layer);

#if WITH_EDITOR
	/** Build a layer's material in code (editor builds). */
	OSDS_API UMaterial* BuildMaterial(UObject* Outer, FName Name, EOsdsTileLayer Layer, EObjectFlags Flags);
#endif
}
