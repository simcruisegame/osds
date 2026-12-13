// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Flight/OsdsJetNav.h"
#include "Flight/OsdsSportJet.h"
#include "GameFramework/Pawn.h"
#include "OsdsSportJetPawn.generated.h"

class AOsdsWorldStreamer;
class USphereComponent;
class UOsdsJetEngineSoundComponent;
class UOsdsJetTrails;
class UMaterialInstanceDynamic;
class UStaticMeshComponent;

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

	// The instruments (FOsdsJetHud) read these.
	const FOsdsSportJet& GetJet() const { return Jet; }
	const FOsdsJetStep& GetFlight() const { return Flight; }
	/** Indicated airspeed, knots: the true airspeed corrected for the thinner air up high. */
	double IndicatedKnots() const { return OsdsJetNav::IndicatedFromTrue(Flight.AirspeedMps, AirDensity) * 1.943844; }
	double GroundSpeedKnots() const { return Jet.VelocityMps.Size2D() * 1.943844; }
	double VerticalSpeedFpm() const { return Jet.VelocityMps.Z * 196.8504; }
	/** The load factor in g, smoothed over about 0.15 s. */
	double LoadFactor() const { return SmoothedG; }
	/** Height above the ground under the jet, feet (radio altitude); negative when unknown. */
	double RadioAltitudeFeet() const { return RadioAltitudeFt; }
	double CompassHeading() const { return OsdsJetNav::CompassDeg(GetActorForwardVector()); }
	/** The ground track (where the jet goes, with sideslip and wind). */
	double TrackHeading() const { return OsdsJetNav::CompassDeg(Jet.VelocityMps); }
	bool IsStallWarning() const { return !bOnGround && !bCrashed && (Flight.Stall > 0.05 || (IndicatedKnots() < 95.0 && FMath::RadiansToDegrees(Flight.AlphaRad) > 11.0)); }
	/** Descending into the ground: less than 8 s to impact, or under 60 m and falling fast. */
	bool IsPullUpWarning() const { return bPullUp; }
	const FOsdsJetRoute& GetRoute() const { return Route; }
	/** World position of a route point (the world origin moves, so this is worked out each time). */
	FVector RoutePointCm(int32 Index) const;
	/** The touchdown point and the runway heading. */
	FVector RunwayTouchdownCm() const;
	double RunwayHeading() const;
	AOsdsWorldStreamer* GetStreamer() const { return Streamer.Get(); }
	int32 GetMapRange() const { return MapRange; }
	bool IsBraking() const { return bBraking; }
	bool IsSmokeOn() const { return bSmoke; }
	/** 1 down and locked, 0 up; the gear takes 6 s to move. */
	double GearState() const { return Gear; }
	bool IsHelpShown() const { return bHelp || HelpTimer > 0.0; }
	/** Outside air temperature, Celsius (the standard atmosphere). */
	double OutsideAirTempC() const { return OsdsJetNav::StandardAtmosphere(GetActorLocation().Z * 0.01).TempK - 273.15; }
	double MachNumber() const { return Flight.Mach; }
	const UOsdsJetTrails* GetTrails() const { return Trails; }

	// Runway 17/35 centreline, OpenStreetMap way 34893265. Start 120 m inside its north end.
	static constexpr double StartLongitude = -97.645938;
	static constexpr double StartLatitude = 38.80930;
	static constexpr double RunwayEndLongitude = -97.6458517;
	static constexpr double RunwayEndLatitude = 38.7766267;
	static constexpr double GroundClearanceCm = 145.0;

protected:
	void BeginPlay() override;
	void EndPlay(const EEndPlayReason::Type Reason) override;
	void Tick(float DeltaSeconds) override;

private:
	void BuildAirframe();
	void StepFlight(const FOsdsJetControls& Controls, double Dt);
	void CheckTakeoff();
	void UpdateNavigation(double DeltaSeconds);
	void UpdateSound();
	void UpdateEffects(double DeltaSeconds);
	/** -OsdsJetDemo=<folder>: a scripted flight for a review (take-off, route, smoke, a hard turn) with a frame every 6 s. */
	FOsdsJetControls DemoControls(double DeltaSeconds);

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USphereComponent> Body;
	UPROPERTY(Transient)
	TObjectPtr<UOsdsJetEngineSoundComponent> EngineSound;
	UPROPERTY(Transient)
	TObjectPtr<UOsdsJetTrails> Trails;
	/** The condensation sheet over the wings in a hard pull. */
	UPROPERTY(Transient)
	TObjectPtr<UStaticMeshComponent> WingVapour;
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> WingVapourMaterial;
	FDelegateHandle RebaseHandle;
	bool bSmoke = false;
	bool bGearDown = true;
	double Gear = 1.0;
	bool bHelp = false;
	double HelpTimer = 12.0;
	/** -1: the circuit; else FOsdsJetRoute::Places(). */
	int32 PlaceIndex = -1;
	UPROPERTY(Transient)
	TObjectPtr<UStaticMeshComponent> GearMesh;
	/** Nav lights: red left tip, green right tip, white tail; then the two white strobes. */
	UPROPERTY(Transient)
	TArray<TObjectPtr<class UPointLightComponent>> NavLights;
	double NavClock = 0.0;
	/** Demo: hold this height (ft) when started high in the air; 0 follows the route. */
	double DemoHoldFt = 0.0;
	bool bDemo = false;
	FString DemoFolder;
	double DemoTime = 0.0;
	int32 DemoShots = 0;
	double VapourShown = -1.0;
	TWeakObjectPtr<AOsdsWorldStreamer> Streamer;
	FOsdsSportJet Jet;
	FOsdsJetStep Flight;
	FOsdsJetRoute Route = FOsdsJetRoute::SalinaCircuit();
	FVector LastVelocityMps = FVector::ZeroVector;
	double SmoothedG = 1.0;
	double AirDensity = 1.225;
	double RadioAltitudeFt = -1.0;
	bool bPullUp = false;
	bool bBraking = false;
	int32 MapRange = 2;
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
