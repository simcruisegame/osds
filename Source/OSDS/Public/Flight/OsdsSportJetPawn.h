// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Flight/OsdsSportJet.h"
#include "GameFramework/Pawn.h"
#include "OsdsSportJetPawn.generated.h"

class AOsdsWorldStreamer;
class USphereComponent;

UCLASS()
class OSDS_API AOsdsSportJetPawn : public APawn
{
	GENERATED_BODY()

public:
	AOsdsSportJetPawn();
	void StartOnRunway(AOsdsWorldStreamer& InStreamer);
	FVector GetVelocity() const override { return Jet.VelocityMps * 100.0; }
	void CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult) override;
	double AirspeedKnots() const { return Flight.AirspeedMps * 1.943844; }
	double AltitudeFeet() const { return GetActorLocation().Z * 0.0328084; }
	int32 ThrottlePercent() const { return FMath::RoundToInt(Throttle * 100.0); }
	bool IsOnGround() const { return bOnGround; }
	bool HasCrashed() const { return bCrashed; }

	// Runway 17/35 centreline, OpenStreetMap way 34893265. Start 120 m inside its north end.
	static constexpr double StartLongitude = -97.645938;
	static constexpr double StartLatitude = 38.80930;
	static constexpr double RunwayEndLongitude = -97.6458517;
	static constexpr double RunwayEndLatitude = 38.7766267;
	static constexpr double GroundClearanceCm = 145.0;

protected:
	void BeginPlay() override;
	void Tick(float DeltaSeconds) override;

private:
	void BuildAirframe();
	void StepFlight(const FOsdsJetControls& Controls, double Dt);
	void CheckTakeoff();

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USphereComponent> Body;
	TWeakObjectPtr<AOsdsWorldStreamer> Streamer;
	FOsdsSportJet Jet;
	FOsdsJetStep Flight;
	double Throttle = 0.0;
	double Accumulator = 0.0;
	double TakeoffTestTime = 0.0;
	double RunwayHeightCm = 0.0;
	uint64 TakeoffShotFrame = 0;
	FString TakeoffShotPath;
	bool bTakeoffTest = false;
	bool bOnGround = true;
	bool bCrashed = false;
};
