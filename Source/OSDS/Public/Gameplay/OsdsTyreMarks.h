// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "OsdsTyreMarks.generated.h"

class AOsdsVehicle;
class AOsdsWorldStreamer;
class UMaterialInterface;
class UProceduralMeshComponent;
struct FOsdsWheelTelemetry;

/**
 * The rubber cars leave on the road while you watch: each tyre that slides past its grip peak lays a dark
 * strip where it touches. One mesh holds them all as a ring of fixed-size pieces, so the oldest marks go
 * when it is full and the cost never grows. Nothing here touches the physics.
 */
UCLASS()
class OSDS_API UOsdsTyreMarks : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

	/**
	 * How dark a mark this tyre leaves now, 0 (rolling) to 1 (a locked or spinning tyre under load): nothing up
	 * to its grip peak, in paved contact only.
	 */
	static double Darkness(const FOsdsWheelTelemetry& Wheel, double SpeedMps);

	static const TCHAR* MaterialPath();
	static UMaterialInterface* GetMaterial();

	/** Strips laid since the world started (tests, logs). */
	int32 NumStrips() const { return Laid; }

private:
	struct FPiece
	{
		TArray<FVector> Positions;
		TArray<FVector> Normals;
		TArray<FVector2D> Uv;
		TArray<FLinearColor> Colours;
		int32 Strips = 0;
	};
	struct FTrace
	{
		FVector EdgeA = FVector::ZeroVector;
		FVector EdgeB = FVector::ZeroVector;
		FVector At = FVector::ZeroVector;
		double Dark = 0.0;
		bool bOpen = false;
		bool bEdges = false;
	};
	struct FCar
	{
		TWeakObjectPtr<AOsdsVehicle> Vehicle;
		TArray<FTrace> Wheels;
	};

	bool EnsureMesh();
	void LayStrip(const FTrace& From, const FVector& A, const FVector& B, const FVector& Normal, double Dark);

	UPROPERTY(Transient)
	TObjectPtr<UProceduralMeshComponent> Mesh;

	TWeakObjectPtr<AOsdsWorldStreamer> Streamer;
	FDelegateHandle RebaseHandle;
	/** World position of the mesh's own origin: a floating-origin move shifts this alone. */
	FVector OriginCm = FVector::ZeroVector;
	TArray<FPiece> Pieces;
	TArray<FCar> Cars;
	int32 Current = 0;
	int32 Laid = 0;
	double SinceCarScan = 1.0;
};
