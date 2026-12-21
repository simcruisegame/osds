// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "UObject/StrongObjectPtr.h"
#include "OsdsWorldBuildView.generated.h"

class AActor;
class AOsdsWorldTile;
class UMaterialInterface;
class UMaterialInstanceDynamic;

/** The layers a place is made of, in the order the world build view shows them. */
enum class EOsdsBuildLayer : uint8 { Ground, Photo, Roads, Buildings, Trees, SmallThings, Life, Count };

namespace OsdsWorldBuild
{
	inline constexpr int32 LayerCount = static_cast<int32>(EOsdsBuildLayer::Count);
	/** How many layers show this long after the film began (s): one from the start, one more every StepS. */
	OSDS_API int32 LayersAt(double ClockS, double StepS);
	/** What the layer is, and where its data comes from (data-sources.md). */
	OSDS_API const TCHAR* Title(EOsdsBuildLayer Layer);
	OSDS_API const TCHAR* Source(EOsdsBuildLayer Layer);
}

/**
 * The world build view, for filming: a place appears layer by layer from the data it is really built from. Nothing
 * is built for it: the finished place is loaded, and its own layers are hidden and then shown again in turn.
 *
 * osds.World.BuildLayers N shows the first N layers (7, the default: everything, and this does nothing).
 * -OsdsWorldBuild=S adds a layer every S seconds of a film (scripts/film.ps1 -WorldBuild S).
 * Development only: the hiding material is made by the editor binaries, as the film tool runs.
 */
UCLASS()
class OSDS_API UOsdsWorldBuildView : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	/** The layers shown now. */
	static int32 Shown();

private:
	void Apply(int32 Layers);
	UMaterialInterface* Hidden();
	UMaterialInterface* Relief();

	TStrongObjectPtr<UMaterialInterface> HiddenMaterial;
	TStrongObjectPtr<UMaterialInterface> ReliefMaterial;
	TWeakObjectPtr<UMaterialInterface> LandMaterial;
	int32 Applied = OsdsWorldBuild::LayerCount;
	double SinceApplyS = 0.0;
	double FilmStepS = -1.0;
};
