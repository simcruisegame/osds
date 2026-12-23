// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Vehicle/OsdsSurfaceKind.h"
#include "OsdsTyreEffects.generated.h"

class AOsdsTrafficCar;
class AOsdsVehicle;
class AOsdsWorldStreamer;
class UMaterialInterface;
class UProceduralMeshComponent;
struct FOsdsWheelTelemetry;

/** What a tyre throws up, from the tyre's own state. Pure rules, 0 (nothing) to 1 (all it can). */
namespace OsdsTyreFx
{
	enum class EKind : uint8 { Spray, Smoke, Dust, Splash, Drip };

	/** How fast the rubber slides over the road (m/s): the spin or the lock along the wheel, and the slide across it. */
	OSDS_API double SlideMps(const FOsdsWheelTelemetry& Wheel, double ForwardMps, double TyreRadiusM);

	/** Water thrown off a wet paved road: none on a damp one, rising with the film and the speed. */
	OSDS_API double Spray(double Wet, double SpeedMps);

	/** Rubber smoke: a tyre past its grip peak that burns enough power in the patch; a hot tread smokes sooner, a wet road not at all. */
	OSDS_API double Smoke(const FOsdsWheelTelemetry& Wheel, double SpeedMps, double SlidingMps, double Wet);

	/** Dust off loose ground: gravel and dirt, little off grass, none once rain has wetted it. */
	OSDS_API double Dust(EOsdsSurfaceKind Kind, double SpeedMps, double SlidingMps, double Wet);

	/** Water thrown up by a wheel in a lake or stream DepthM deep, at the faster of the car's speed and the tread's
	 *  slide. None from a wheel wholly under water. */
	OSDS_API double Splash(double DepthM, double BusyMps);

	/** Whether a move is farther than the speed explains: a reset or a respawn, not driving. */
	OSDS_API bool WasPlaced(const FVector& From, const FVector& To, const FVector& VelocityCm, double DeltaS);

	/** The water a tyre still carries out of a lake or stream. Zero is a dry tyre. Changes nothing but the picture. */
	struct OSDS_API FTyreWater
	{
		/** How long it drips (s) and over how much tread it still sprays (m, about five turns of the wheel). Both are
		 *  estimates: no measurement was found. */
		static constexpr double DripS = 4.0;
		static constexpr double CarryM = 10.0;

		double LeftS = 0.0;
		double LeftM = 0.0;

		bool IsWet() const { return LeftS > 0.0; }
		/** 1 as it leaves the water, 0 once dry: the drips by time, the spray by tread rolled. */
		double DripShare() const { return LeftS / DripS; }
		double CarryShare() const { return LeftM / CarryM; }
		/** One frame: filled in water, else TreadM of tread and DeltaS of time drier. */
		void Step(double DepthM, double TreadM, double DeltaS);
	};

	/** What one tyre on the ground throws up now: one kind, how much of it, and how many puffs a second. */
	struct FThrown
	{
		EKind Kind = EKind::Dust;
		double Strength = 0.0;
		double PerSecond = 0.0;
	};

	/** Picks it: water in a lake or stream (never dust), then what the tyre carried out, then the road's own spray,
	 *  rubber smoke or dust. Reads the osds.Fx switches; game thread. */
	OSDS_API FThrown Thrown(const FOsdsWheelTelemetry& Wheel, double SpeedMps, double SlidingMps, double RoadWet, const FTyreWater& Water);

	/** How much to shrink every puff so that together they cover at most Budget full screens (1: as they are). */
	OSDS_API double CoverageScale(double CoveredScreens, double Budget);

	/** The share of the screen a puff SizeM across covers at DistanceM (at most one whole screen). */
	OSDS_API double ScreenShare(double SizeM, double DistanceM, double TanHalfFovX, double TanHalfFovY);
}

/**
 * Spray, smoke and dust behind every tyre near the camera: the player's, the rivals' and the traffic's. One soft
 * translucent mesh holds a fixed pool of puffs, so the cost has a ceiling: how many cars, how far, how many puffs and
 * how much of the screen they may cover (osds.Fx.*). Nothing here touches the physics.
 *
 * Not Niagara: rain, tyre marks and jet trails already use this way (a procedural mesh and a material built in code,
 * saved for a packaged game by OsdsBuildWorldMaterials). A Niagara system is an asset made in the editor; a few hundred
 * puffs do not need its GPU simulation, and these rules run in a headless test.
 */
UCLASS()
class OSDS_API UOsdsTyreEffects : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

	static const TCHAR* MaterialPath();
	static UMaterialInterface* GetMaterial();

	int32 NumPuffs() const { return Puffs.Num(); }

	struct FPuff
	{
		FVector AtCm = FVector::ZeroVector;
		FVector VelocityCm = FVector::ZeroVector;
		FLinearColor Colour = FLinearColor::White;
		float AgeS = 0.f;
		float LifeS = 1.f;
		float StartM = 0.3f;
		float EndM = 2.f;
		float Opacity = 0.f;
		/** Share of the speed over the air lost per second (1/s). */
		float DragPerS = 2.f;
		uint8 Seed = 0;

		float SizeM() const;
		float Alpha() const;
		/** One step through air that moves at WindCm. */
		void Step(float DeltaS, const FVector& WindCm);
	};

	/** A new puff of a kind: its size, life, colour and start speed from the car's own velocity. */
	static FPuff Make(OsdsTyreFx::EKind Kind, EOsdsSurfaceKind Ground, double Strength, const FVector& AtCm, const FVector& CarVelocityCm, FRandomStream& Random);

private:
	struct FTrace
	{
		FVector At = FVector::ZeroVector;
		double Owed = 0.0;
		double DripsOwed = 0.0;
		OsdsTyreFx::FTyreWater Water;
		bool bHas = false;
	};
	struct FSource
	{
		TWeakObjectPtr<AOsdsVehicle> Vehicle;
		TWeakObjectPtr<AOsdsTrafficCar> Traffic;
		FTrace Wheels[4];
		/** Where the car was last frame: a reset is seen even while its tyres are in the air. */
		FVector CarAt = FVector::ZeroVector;
		double DistanceCm = 0.0;
		AActor* Actor() const;
	};

	bool EnsureMesh();
	void ScanCars();
	/** One tyre this frame: lays the puffs it owes since its last place. */
	void Feed(FTrace& Trace, const FVector& At, const FVector& VelocityCm, OsdsTyreFx::EKind Kind, EOsdsSurfaceKind Ground, double Strength, double PerSecond, double DeltaS);
	void FeedCar(FSource& Source, const AOsdsVehicle& Vehicle, double Wet, double Rate, double DeltaS);
	void FeedTraffic(FSource& Source, const AOsdsTrafficCar& Car, double Wet, double Rate, double DeltaS);
	void Draw(const FVector& Eye, const FVector& Forward, double TanHalfFovX, double TanHalfFovY);

	UPROPERTY(Transient)
	TObjectPtr<UProceduralMeshComponent> Mesh;

	TWeakObjectPtr<AOsdsWorldStreamer> Streamer;
	FDelegateHandle RebaseHandle;
	TArray<FSource> Sources;
	TArray<FPuff> Puffs;
	TArray<FVector> Positions;
	TArray<FVector> Normals;
	TArray<FVector2D> Uv;
	TArray<FLinearColor> Colours;
	TArray<TPair<double, int32>> Order;
	FRandomStream Random{ 4711 };
	double SinceCarScan = 1.0;
	int32 Capacity = 0;
	bool bNoMaterial = false;
	bool bAnnounced = false;
	/** Smoke puffs laid since the last log line, from the player's car and from the others (rivals, AI). */
	int32 SmokeFromPlayer = 0;
	int32 SmokeFromOthers = 0;
	double SinceSmokeLog = 0.0;
};
