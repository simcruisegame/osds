// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "OsdsGuardRails.generated.h"

class AOsdsWorldStreamer;
class UMaterialInterface;
class UProceduralMeshComponent;

/**
 * Guard rails where a road engineer would put them (godot-final:game/GuardRails.gd,
 * the inferred half): the AASHTO Roadside Design Guide warrants a barrier where
 * the ground beside the travelled way falls away steeply. For each road ribbon
 * every station's shoulder is compared with the ground 8 m farther out; a drop
 * of more than 3 m (steeper than a 1:3 non-recoverable slope) is a hazard.
 * Hazards shorter than 12 m are ignored, runs start 8 m before and end 8 m
 * after, and close runs merge. Each run is a galvanised W-beam (310 mm deep,
 * top 0.79 m above the shoulder) on posts every 1.905 m, 0.35 m outside the
 * paved edge, and it is solid: a car is caught, not launched.
 * -OsdsNoGuardRails turns them off.
 */
UCLASS(NotPlaceable, Transient)
class OSDS_API AOsdsGuardRails : public AActor
{
	GENERATED_BODY()

public:
	AOsdsGuardRails();
	virtual void Tick(float DeltaSeconds) override;

	TWeakObjectPtr<AOsdsWorldStreamer> Streamer;

	static UMaterial* BuildMaterial(UObject* Outer, FName Name, EObjectFlags Flags);
	static FString MaterialPath();

	/** Rails built on the tiles round the car (metres of rail). */
	double MetresOfRail() const { return RailM; }

	/** One side of one ribbon: which stations need a rail, given the drop at each (m). Returns [first, last] station pairs. */
	static TArray<FIntPoint> HazardRuns(const TArray<double>& StationS, const TArray<double>& DropM);

	/**
	 * A rail drawn as pieces of a model (CARLA's W-beam: two posts and blocks a piece, its beam along +X, the road on
	 * its +Y side): one instance a piece along the line (cm), end to end, each about two US post spacings long.
	 * Side: +1 when the road is on the line's left (the rail stands on its right), -1 the other way.
	 */
	static TArray<FTransform> ModelPieces(const TArray<FVector>& LineCm, int32 Side, const FBox& Model);

private:
	void BuildTile(const FIntPoint& Id);

	UPROPERTY(Transient)
	TMap<FIntPoint, TObjectPtr<UProceduralMeshComponent>> Built;

	UPROPERTY(Transient)
	TMap<FIntPoint, TObjectPtr<class UHierarchicalInstancedStaticMeshComponent>> BuiltModels;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> Material;

	/** The rail model (null without the CARLA art, or with osds.World.RailModels 0: the plain beam is drawn). */
	UPROPERTY(Transient)
	TObjectPtr<class UStaticMesh> Model;

	FString SeenTitle;
	double RailM = 0.0;
};
