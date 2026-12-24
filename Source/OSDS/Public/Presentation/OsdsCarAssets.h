// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Presentation/OsdsCarMaterialRoles.h"
#include "Presentation/OsdsCarModelRig.h"
#include "Presentation/OsdsGltfModel.h"
#include "Presentation/OsdsPresentationProfile.h"
#include "UObject/StrongObjectPtr.h"

class UStaticMesh;
struct FOsdsRigPart;
struct FOsdsRigSection;

/** A rigged part turned into render meshes: opaque/masked surfaces and, separately, glass and lenses. */
struct FOsdsBuiltPart
{
	FName Name;
	FTransform PartToVehicle = FTransform::Identity;
	TStrongObjectPtr<UStaticMesh> Mesh;
	/** glTF material index for each material slot of Mesh. */
	TArray<int32> MeshMaterials;
	TStrongObjectPtr<UStaticMesh> Glass;
	TArray<int32> GlassMaterials;
	int32 Triangles = 0;
	bool bNanite = false;
};

/** One paint of a race field: row N of the liveries.json beside the model (the pictures: OsdsCarTextures::LiveryFile). */
struct FOsdsCarLivery
{
	/** The number on the car and the colour's word, as the race board has them. */
	int32 Number = 0;
	FString Colour;
	/** Plain surfaces it paints, by the model's material name (linear). */
	TMap<FString, FLinearColor> Materials;

	/** The colour it gives a material, or null. A part split off a material ("name#role") goes with it. */
	OSDS_API const FLinearColor* Find(const FString& Material) const;
};

/**
 * One car's presentation assets, built once per process from its glTF and
 * shared by every instance of the car (materials are per instance so lamps
 * can light independently).
 */
struct FOsdsBuiltCar
{
	FString CarId;
	FOsdsCarPresentationProfile Profile;
	/** The model's materials and image paths (geometry is dropped after the build). */
	FOsdsGltfModel Model;
	TMap<int32, EOsdsCarMaterialRole> Roles;
	/** For each of Model.ImageFiles, the metres of car that one width of the picture covers (0: not known): how sharp a background car needs it. */
	TArray<double> ImageSpanM;
	/** Its race paints; empty for most cars. */
	TArray<FOsdsCarLivery> Liveries;
	FOsdsBuiltPart Body;
	FOsdsBuiltPart Wheels[4];
	FOsdsBuiltPart Uprights[4];
	FOsdsBuiltPart SteeringWheel;
	bool bHasSteeringWheel = false;
	FVector HubsCm[4];
	/** The tyres' loaded radius (cm): the ground is this far under the hubs. */
	double TyreRadiusCm = 30.0;
	FVector DriverEyeCm = FVector::ZeroVector;
	/** Head-lamp beam origins, vehicle frame, cm, left then right (empty when unknown). */
	TArray<FVector> HeadLampsCm;
	/** Mirror glass centres: left door, rear-view, right door (W = 0 where the model has none). */
	TArray<FVector4> MirrorsCm;
	/** Where rain lands and wipers sweep (not valid in an open car). */
	FOsdsWindscreen Windscreen;
	/** Dials to draw live (vehicle frame, cm), each with its index in Profile.Dials, and their face discs. */
	TArray<FOsdsRiggedCar::FDial> Dials;
	TArray<FOsdsBuiltPart> DialParts;
	/** Each dial's needle: a pointer along the part's +X (12 o'clock), turned about its +Z (toward the driver). */
	TArray<FOsdsBuiltPart> NeedleParts;
	double SteeringRatio = 15.0;
	TArray<FString> Log;
	double BuildSeconds = 0.0;

	EOsdsCarMaterialRole RoleOf(int32 MaterialIndex) const
	{
		const EOsdsCarMaterialRole* Role = Roles.Find(MaterialIndex);
		return Role ? *Role : EOsdsCarMaterialRole::Authored;
	}
};

namespace OsdsCarAssets
{
	/** The material slot index a dial's face disc uses (below any model material: one live face each). */
	inline int32 DialMaterialIndex(int32 Dial) { return -1000 - Dial; }
	/** The slot a dial's needle uses. */
	inline int32 NeedleMaterialIndex(int32 Dial) { return -2000 - Dial; }

	/**
	 * The built car for an id (data/cars/<id>.json + its presentation
	 * profile), from the cache or built now. Editor builds use the full mesh
	 * build (Nanite for big parts, cached in the DDC); cooked games use the
	 * fast runtime path.
	 */
	OSDS_API TSharedPtr<FOsdsBuiltCar> Get(const FString& CarId, FString& OutError);

	OSDS_API void ClearCache();
	/** Drop one car, so the next Get reads its files again (a player car that changed). Game thread only. */
	OSDS_API void Forget(const FString& CarId);

	/**
	 * Start a car's CPU work (its glTF, its rig, its meshes' descriptions) on a worker thread;
	 * Get then only builds the meshes, side by side, and waits for them. Game thread only.
	 */
	OSDS_API void PrepareAsync(const FString& CarId);
	/** Wait for unused preparations and release their futures before engine shutdown. Game thread only. */
	OSDS_API void DrainPreparations();

	/**
	 * Whether Get would not wait on the worker thread: the car is built, or its CPU work is done.
	 * A car never started is started here (PrepareAsync) and is not ready yet. Game thread only.
	 */
	OSDS_API bool IsReadyToGet(const FString& CarId);

	/**
	 * A car's build without a wait: call it every frame until it is true; Get then returns at once (or says what is
	 * wrong). It starts the CPU work, then makes the meshes in small steps of about BudgetMs a call; the long parts run
	 * on workers. Get in between finishes the rest itself. Game thread only.
	 */
	OSDS_API bool StepBuild(const FString& CarId, double BudgetMs);

	/** Whether the car is built already (Get returns it at once). */
	OSDS_API bool IsBuilt(const FString& CarId);

	/**
	 * The size of the car model's geometry on disk (the glTF buffers beside its scene file),
	 * known before it is built; 0 when the car or its model is unknown. Building takes about a
	 * second per 2-3 MB on the game thread (the Miatas' 38 MB: 11-30 s).
	 */
	OSDS_API int64 ModelBytes(const FString& CarId);

	/**
	 * Models heavier than this are never built for a background car (parked, traffic): only once
	 * something else (the player's choice) has built them. A stand-in parks or drives instead.
	 */
	constexpr int64 BackgroundModelMaxBytes = 20 * 1024 * 1024;

	/** Build a transient static mesh from rig sections (one material slot per section). */
	OSDS_API UStaticMesh* BuildStaticMesh(const FString& Name, const TArray<const FOsdsRigSection*>& Sections, bool bNanite, bool bFullPrecisionUVs = false);

	/** Triangle count from which a part is drawn with Nanite (editor builds). */
	constexpr int32 NaniteMinTriangles = 20000;
}
