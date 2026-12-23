// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "OsdsSignals.generated.h"

class AOsdsWorldStreamer;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class UProceduralMeshComponent;
class UInstancedStaticMeshComponent;
class UStaticMesh;

/** One signalised junction: where it is and the two directions its phases serve. */
struct FOsdsSignalJunction
{
	FVector CentreCm = FVector::ZeroVector;
	/** Unit directions of the two crossing roads (world frame); phase 0 serves Axis[0] both ways. */
	FVector2D Axis[2] = { FVector2D(1, 0), FVector2D(0, 1) };
	/** Half widths of the two roads (m), for the stop lines. */
	double HalfW[2] = { 4.0, 4.0 };
	/** Seconds into the cycle at time zero (junctions are not all in step). */
	double Offset = 0.0;
};

/** What a signal shows an approach. */
enum class EOsdsSignalAspect : uint8 { Green, Yellow, Red };

/**
 * Traffic signals at the junctions of arterial roads (godot-final:game/SignalControls.gd
 * placed them from mapped highway=traffic_signals nodes; the helper only has those
 * with an operator's own Overpass server, so here they follow the US practice the
 * MUTCD warrants describe: where two through roads of collector class or above
 * cross, the junction is signalised). Each approach gets a pole on the far right
 * corner with a three-lamp head 5.2 m up facing the oncoming traffic, cycling
 * green 26 s, yellow 4 s (35 mph clearance), all-red 2 s, per axis.
 * IsStopFor answers whether a car heading a given way must stop, for traffic.
 * -OsdsNoSignals turns them off.
 */
UCLASS(NotPlaceable, Transient)
class OSDS_API AOsdsSignals : public AActor
{
	GENERATED_BODY()

public:
	AOsdsSignals();
	virtual void Tick(float DeltaSeconds) override;

	TWeakObjectPtr<AOsdsWorldStreamer> Streamer;

	static AOsdsSignals* Find(const UWorld* World);

	/** The aspect an approach heading Dir (unit, world) sees at a junction now. */
	EOsdsSignalAspect AspectFor(const FOsdsSignalJunction& J, const FVector2D& Dir) const;

	/**
	 * Whether a car at PositionCm heading Dir must stop for a signal within LookAheadM:
	 * true with the stop line (world cm) when the next signalised junction ahead shows red,
	 * or yellow while the car is still more than YellowCommitM from the line.
	 */
	bool IsStopFor(const FVector& PositionCm, const FVector2D& Dir, double LookAheadM, FVector& OutStopLineCm) const;

	const TArray<FOsdsSignalJunction>& GetJunctions() const { return Junctions; }

	/** The signalised junctions of one built tile (centres in world cm from the tile's Origin, Z not set), added to InOut unless one is known within 25 m. */
	static void AddJunctionsOf(const struct FOsdsTileBuild& Build, const FVector& Origin, TArray<FOsdsSignalJunction>& InOut);
	/** Where the signal pole of one approach stands (world m): Axis 0 or 1, Way -1 or +1. */
	static FVector2D PoleXYM(const FOsdsSignalJunction& J, int32 Axis, int32 Way);
	/** The pole's spot off every carriageway (CanStand: world m), from PoleXYM outward; false: no spot, no mast. */
	static bool PlacePole(const FOsdsSignalJunction& J, int32 Axis, int32 Way, TFunctionRef<bool(const FVector2D&)> CanStand, FVector2D& OutXYM);

	/** Phase of a cycle: 0..1 green on axis 0, then yellow, all red, axis 1 ... (seconds). */
	static EOsdsSignalAspect AspectAt(double CycleSeconds, int32 Axis);
	static constexpr double GreenS = 26.0;
	static constexpr double YellowS = 4.0;
	static constexpr double AllRedS = 2.0;
	static constexpr double CycleS = 2.0 * (GreenS + YellowS + AllRedS);

	static UMaterial* BuildMaterial(UObject* Outer, FName Name, EObjectFlags Flags);
	static FString MaterialPath();

private:
	void Rebuild();
	void UpdateLamps();

	TArray<FOsdsSignalJunction> Junctions;

	UPROPERTY(Transient)
	TObjectPtr<UProceduralMeshComponent> Mesh;

	/** 0 housing and poles; per axis three lamps lit or dark: 1..6 = axis 0 R,Y,G, axis 1 R,Y,G. */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> Materials;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> BaseMaterial;

	/** CARLA's signal pole, its base and the mast arms of three reaches (CC-BY 4.0, Content/Carla): drawn
	 *  instead of the boxes when the art is fetched (scripts/fetch-carla.ps1). [0] base, [1] pole, [2..4]
	 *  arms of 3.9, 5.6 and 8.1 m. */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UInstancedStaticMeshComponent>> CarlaParts;
	bool bCarlaTried = false;
	bool HasCarlaParts();
public:
	/** The mast models were loaded, or tried: behind the loading screen, not in the frame that places the car. */
	bool ArePartsLoaded() const { return bCarlaTried; }
	/** The CARLA meshes the signals use (for the cook list). */
	static TArray<FString> CarlaMeshPaths();
	/** The poles' and arms' maps (colour, normal, ORM) for OsdsStreetProps::OwnMaterial: CARLA's M_TrafficLight has no instancing flag and would draw grey. */
	static TArray<FString> CarlaMaps();

	TSet<FIntPoint> ShownTiles;
	FIntPoint ShownOrigin = FIntPoint(MAX_int32, MAX_int32);
	double Clock = 0.0;
	EOsdsSignalAspect Shown[2] = { EOsdsSignalAspect::Red, EOsdsSignalAspect::Red };
};
