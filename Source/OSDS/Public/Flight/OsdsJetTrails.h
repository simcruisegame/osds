// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "OsdsJetTrails.generated.h"

class UMaterialInstanceDynamic;
class UProceduralMeshComponent;

/** One trail behind the jet: points left in the air that widen and fade with age. */
struct OSDS_API FOsdsJetTrail
{
	struct FPoint
	{
		FVector Cm = FVector::ZeroVector;
		double Born = 0.0;
		/** 0-1: how dense the trail was when the point was left (it scales the width). */
		double Strength = 0.0;
		/** The first point after a gap. */
		bool bStart = false;
	};

	/** Where the trail leaves the airframe, in the jet's local space (cm). */
	FVector Emitter = FVector::ZeroVector;
	double LifeS = 10.0;
	double WidthStartCm = 100.0;
	double WidthEndCm = 400.0;
	/** Younger parts are not drawn: water vapour needs a moment to condense (contrails). */
	double HiddenS = 0.0;
	/** The trail sinks (wingtip vortices go down), cm/s. */
	double SinkCmS = 0.0;
	double SpacingCm = 1500.0;
	/** The most cover, young and dense (0-1), and the colour (sunlit white; it is lit by the sky). */
	double Opacity = 0.8;
	FLinearColor Colour = FLinearColor(0.92f, 0.93f, 0.95f, 1.f);
	TArray<FPoint> Points;

	/** Leave a point (Strength > 0) or end the trail here (Strength 0), and drop old points. */
	void Update(const FVector& EmitterCm, double Strength, double Now, double DeltaS);
	/** The world moved under the jet (floating origin). */
	void Shift(const FVector& OffsetCm);
	double WidthAt(double AgeS, double Strength) const;
};

/**
 * The jet's trails: contrails from the engines high up, wingtip vortices in a hard pull,
 * and the air-show smoke. Camera-facing ribbons in a procedural mesh, one section for
 * each age band so that the old parts are thinner (the Ghost master's dither).
 */
UCLASS(ClassGroup = OSDS)
class OSDS_API UOsdsJetTrails : public UActorComponent
{
	GENERATED_BODY()

public:
	enum ETrail : int32 { ContrailLeft, ContrailRight, TipLeft, TipRight, Smoke, Count };

	UOsdsJetTrails();
	/** Strengths 0-1 for this frame; the camera to face. */
	void Step(const FTransform& Jet, const double Strength[Count], const FVector& CameraCm, double DeltaS);
	void ShiftWorld(const FVector& OffsetCm);
	void Clear();
	int32 NumPoints() const;

protected:
	void BeginPlay() override;
	void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	FOsdsJetTrail Trails[Count];
	UPROPERTY(Transient)
	TObjectPtr<UProceduralMeshComponent> Mesh;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> Materials;
	double Clock = 0.0;
};
