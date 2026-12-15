// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsTrip.h"
#include "Subsystems/WorldSubsystem.h"
#include "OsdsTripSubsystem.generated.h"

/**
 * The road trip of one drive: finds a town when the player wants a surprise, asks the GPS
 * (UOsdsRouteSubsystem) for the way, times the trip and writes it in the logbook. The screens are the
 * player controller's, which watches GetStage().
 */
UCLASS()
class OSDS_API UOsdsTripSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	enum class EStage : uint8
	{
		None,
		/** Waiting for the road, a town or the route. */
		Planning,
		/** No trip could be made: GetProblem() says why in one sentence. */
		Failed,
		/** On the way. */
		Driving,
		/** At the end: GetTrip() has the numbers. */
		Finished,
	};

	static UOsdsTripSubsystem* Get(const UWorld* World);

	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual bool IsTickableWhenPaused() const override { return true; }

	void PlanTo(const FOsdsRouteStop& To);
	/** A town 15 to 60 km away by road. */
	void PlanSurprise();
	/** Stop looking, or end the trip, without a card; a trip's route goes with it. */
	void Cancel();
	/** The finish or the problem has been shown. */
	void Dismiss();

	EStage GetStage() const { return Stage; }
	const FString& GetProblem() const { return Problem; }
	const FOsdsTrip& GetTrip() const { return Trip; }
	/** What the car has driven (the odometer), from the controller each frame. */
	void AddDriven(double Metres) { DrivenM += Metres; }

private:
	struct FTownJob;
	void Start();
	void Fail(const FString& Why);
	void TickPlanning();
	void TickDriving(float DeltaTime);
	void NextCandidate();
	bool CarLonLat(double& OutLon, double& OutLat) const;

	EStage Stage = EStage::None;
	FOsdsTrip Trip;
	FString Problem;
	TArray<FOsdsRouteStop> Candidates;
	TSharedPtr<FTownJob, ESPMode::ThreadSafe> Towns;
	bool bSurprise = false;
	/** The GPS has been asked for the way to Candidates[0]. */
	bool bAsked = false;
	double PlanStartS = 0.0;
	double DrivenM = 0.0;
	double LastLon = 0.0;
	double LastLat = 0.0;
};
