// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsTripSubsystem.h"

#include "Async/Async.h"
#include "Atlas/OsdsAtlasClient.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Gameplay/OsdsGameMode.h"
#include "Gameplay/OsdsLogbook.h"
#include "Gameplay/OsdsRouteSubsystem.h"
#include "HAL/PlatformTime.h"
#include "World/OsdsHitch.h"
#include <atomic>

DEFINE_LOG_CATEGORY_STATIC(LogOsdsTrip, Log, All);

struct UOsdsTripSubsystem::FTownJob
{
	std::atomic<bool> bDone{ false };
	std::atomic<bool> bCancel{ false };
	FOsdsAtlasResult Result;
};

UOsdsTripSubsystem* UOsdsTripSubsystem::Get(const UWorld* World)
{
	return World ? World->GetSubsystem<UOsdsTripSubsystem>() : nullptr;
}

bool UOsdsTripSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UOsdsTripSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UOsdsTripSubsystem, STATGROUP_Tickables);
}

void UOsdsTripSubsystem::Deinitialize()
{
	if (Towns.IsValid()) Towns->bCancel = true;
	Towns.Reset();
	Super::Deinitialize();
}

bool UOsdsTripSubsystem::CarLonLat(double& OutLon, double& OutLat) const
{
	const AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	const APlayerController* Controller = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	const APawn* Car = Controller ? Controller->GetPawn() : nullptr;
	return Mode && Car && Mode->IsDriveReady() && Mode->WorldToLonLat(Car->GetActorLocation(), OutLon, OutLat);
}

void UOsdsTripSubsystem::Start()
{
	Cancel();
	if (UOsdsRouteSubsystem* Gps = UOsdsRouteSubsystem::Get(GetWorld())) Gps->ClearRoute();
	Stage = EStage::Planning;
	PlanStartS = FPlatformTime::Seconds();
}

void UOsdsTripSubsystem::PlanTo(const FOsdsRouteStop& To)
{
	const FOsdsRouteStop Stop = To;  // it may be this trip's own stop ("again")
	Start();
	bSurprise = false;
	Candidates = { Stop };
}

void UOsdsTripSubsystem::PlanSurprise()
{
	Start();
	bSurprise = true;
}

void UOsdsTripSubsystem::Cancel()
{
	if (Stage == EStage::Planning || Stage == EStage::Driving)
	{
		if (UOsdsRouteSubsystem* Gps = UOsdsRouteSubsystem::Get(GetWorld())) Gps->ClearRoute();
	}
	if (Towns.IsValid()) Towns->bCancel = true;
	Towns.Reset();
	Candidates.Reset();
	bAsked = false;
	Trip.Cancel();
	Problem.Reset();
	Stage = EStage::None;
}

void UOsdsTripSubsystem::Dismiss()
{
	if (Stage == EStage::Finished || Stage == EStage::Failed) Stage = EStage::None;
}

void UOsdsTripSubsystem::Fail(const FString& Why)
{
	Cancel();
	UE_LOG(LogOsdsTrip, Display, TEXT("No road trip: %s"), *Why);
	Problem = Why;
	Stage = EStage::Failed;
}

void UOsdsTripSubsystem::Tick(float DeltaTime)
{
	OSDS_HITCH_SCOPE("tick: trip");
	Super::Tick(DeltaTime);
	if (Stage == EStage::Planning) TickPlanning();
	else if (Stage == EStage::Driving && GetWorld() && !GetWorld()->IsPaused())
	{
		// A trip planned on the start screen: its clock waits for the loading screen, and that wait does not end it.
		const AOsdsGameMode* Mode = GetWorld()->GetAuthGameMode<AOsdsGameMode>();
		if (!Mode || !Mode->IsSettling()) TickDriving(DeltaTime);
	}
}

void UOsdsTripSubsystem::NextCandidate()
{
	Candidates.RemoveAt(0);
	bAsked = false;
	if (Candidates.Num() == 0) Fail(TEXT("No road to a town near here was found. Try again, or pick a place."));
}

void UOsdsTripSubsystem::TickPlanning()
{
	const double WaitedS = FPlatformTime::Seconds() - PlanStartS;
	double Lon = 0.0, Lat = 0.0;
	// A moment first: a journey asked for just now still shows the old place as ready.
	if (WaitedS < 1.0) return;
	if (!CarLonLat(Lon, Lat))
	{
		if (WaitedS > 120.0) Fail(TEXT("The road did not load, so there is no trip. Check your internet and try again."));
		return;
	}
	if (bSurprise && Candidates.Num() == 0)
	{
		if (!Towns.IsValid())
		{
			static const FOsdsAtlasConfig Config = FOsdsAtlasConfig::ResolveDefault();
			if (!Config.IsConfigured())
			{
				Fail(TEXT("The map helper is not installed, so there is no trip."));
				return;
			}
			Towns = MakeShared<FTownJob, ESPMode::ThreadSafe>();
			FOsdsAtlasRequest Request;
			Request.Command = TEXT("towns");
			Request.Args = { FString::Printf(TEXT("%.6f"), Lon), FString::Printf(TEXT("%.6f"), Lat) };
			Request.TimeoutSeconds = 30.0;
			Async(EAsyncExecution::ThreadPool, [Job = Towns, Conf = Config, Request]()
			{
				Job->Result = FOsdsAtlasClient::RunBlocking(Conf, Request, &Job->bCancel);
				Job->bDone = true;
			});
			return;
		}
		if (!Towns->bDone) return;
		const TSharedPtr<FTownJob, ESPMode::ThreadSafe> Done = Towns;
		Towns.Reset();
		if (!Done->Result.IsOk())
		{
			UE_LOG(LogOsdsTrip, Warning, TEXT("Towns: %s"), *Done->Result.Describe());
			Fail(TEXT("No town could be found. Check your internet and try again."));
			return;
		}
		FRandomStream Rng(static_cast<int32>(FPlatformTime::Cycles()));
		Candidates = FOsdsTrip::Shortlist(FOsdsTrip::ParseTowns(Done->Result.Stdout), Lon, Lat, Rng);
		if (Candidates.Num() == 0)
		{
			Fail(TEXT("There is no town at the right distance from here. Pick a place."));
			return;
		}
	}
	UOsdsRouteSubsystem* Gps = UOsdsRouteSubsystem::Get(GetWorld());
	if (!Gps || Candidates.Num() == 0)
	{
		Fail(TEXT("There is no trip from here."));
		return;
	}
	if (!bAsked)
	{
		bAsked = true;
		Gps->ClearRoute();
		Gps->StartRoute({ Candidates[0] });
		return;
	}
	if (Gps->IsBusy()) return;
	const FOsdsRoute& Route = Gps->GetRoute();
	const bool bRoute = Gps->HasRoute() && Route.GetLegs().Last().LonLat.Num() > 0;
	if (!bRoute && !bSurprise)
	{
		Fail(FString::Printf(TEXT("No road to %s was found. Pick a nearer place, or check your internet."), *Candidates[0].Title));
		return;
	}
	if (!bRoute || bSurprise && !FOsdsTrip::IsSurpriseLength(Route.TotalLengthM()))
	{
		Gps->ClearRoute();
		NextCandidate();
		return;
	}
	// The end is where the road ends: a town's own point may be well off the road.
	FOsdsRouteStop From, To = Candidates[0];
	const FVector2D End = Route.GetLegs().Last().LonLat.Last();
	To.Lon = End.X;
	To.Lat = End.Y;
	From.Title = GetWorld()->GetAuthGameMode<AOsdsGameMode>()->GetPlace().Title;
	From.Lon = Lon;
	From.Lat = Lat;
	Trip.Begin(From, To);
	DrivenM = 0.0;
	LastLon = Lon;
	LastLat = Lat;
	Candidates.Reset();
	bAsked = false;
	Stage = EStage::Driving;
	UE_LOG(LogOsdsTrip, Display, TEXT("Road trip to %s, %.0f m"), *To.Title, Route.TotalLengthM());
}

void UOsdsTripSubsystem::TickDriving(float DeltaTime)
{
	UOsdsRouteSubsystem* Gps = UOsdsRouteSubsystem::Get(GetWorld());
	double Lon = 0.0, Lat = 0.0;
	if (!CarLonLat(Lon, Lat))
	{
		// Another place is loading: the trip is over.
		Cancel();
		return;
	}
	// A journey to another place is not driving there; the player may also have ended the route.
	const bool bJumped = FOsdsTrip::DistanceM(LastLon, LastLat, Lon, Lat) > 500.0;
	LastLon = Lon;
	LastLat = Lat;
	if (bJumped || !Gps || !Gps->HasRoute() && !Gps->IsBusy())
	{
		Cancel();
		return;
	}
	const double Metres = DrivenM;
	DrivenM = 0.0;
	if (!Trip.Update(Lon, Lat, Metres, DeltaTime)) return;
	FOsdsLogbook::Get().AddTrip({ Trip.GetFrom().Title, Trip.GetTo().Title, Trip.GetDistanceM(), Trip.GetTimeS(), FDateTime::UtcNow().ToIso8601() });
	Gps->ClearRoute();
	Stage = EStage::Finished;
	UE_LOG(LogOsdsTrip, Display, TEXT("Road trip finished: %.0f m in %.0f s"), Trip.GetDistanceM(), Trip.GetTimeS());
}
