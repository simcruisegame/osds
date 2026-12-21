// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsTrackGrip.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsEnvironmentSubsystem.h"
#include "GameFramework/PlayerController.h"
#include "Gameplay/OsdsRaceSubsystem.h"
#include "Gameplay/OsdsTrackRubber.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/DateTime.h"
#include "Misc/ScopeLock.h"
#include "UObject/UObjectIterator.h"
#include "Vehicle/OsdsSurfaces.h"
#include "Vehicle/OsdsVehicle.h"
#include "World/OsdsTracks.h"
#include "World/OsdsWorldResources.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldSubsystem.h"

namespace
{
	// How rubbered a track is when the player arrives (-1: green, as after a rain or before a weekend's running).
	TAutoConsoleVariable<float> CVarTrackRubber(TEXT("osds.Track.Rubber"), -1.f,
		TEXT("A race track's rubber (0 green .. 1 a weekend's laps; -1 green at arrival, then laid by the laps driven)."));

	FCriticalSection& MapsLock()
	{
		static FCriticalSection Lock;
		return Lock;
	}

	TMap<FString, TSharedPtr<const FOsdsTrackRubberMap, ESPMode::ThreadSafe>>& Maps()
	{
		static TMap<FString, TSharedPtr<const FOsdsTrackRubberMap, ESPMode::ThreadSafe>> All;
		return All;
	}

	FCriticalSection& SessionLock()
	{
		static FCriticalSection Lock;
		return Lock;
	}

	TSharedPtr<const FOsdsTrackSession, ESPMode::ThreadSafe>& SessionSlot()
	{
		static TSharedPtr<const FOsdsTrackSession, ESPMode::ThreadSafe> Slot;
		return Slot;
	}

	FIntPoint CellOf(const FVector2d& P)
	{
		return FIntPoint(FMath::FloorToInt32(P.X / FOsdsTrackRubberMap::GridM), FMath::FloorToInt32(P.Y / FOsdsTrackRubberMap::GridM));
	}
}

bool FOsdsTrackRubberMap::Nearest(double Lon, double Lat, int32& OutIndex, double& OutOffsetM) const
{
	OutIndex = INDEX_NONE;
	OutOffsetM = 0.0;
	if (!Line.IsValid() || Along.Num() != Line.Line.Num()) return false;
	const FVector2d P = ToLocal(Lon, Lat);
	const FIntPoint C = CellOf(P);
	double BestD2 = TNumericLimits<double>::Max();
	for (int32 Y = C.Y - 1; Y <= C.Y + 1; ++Y)
	{
		for (int32 X = C.X - 1; X <= C.X + 1; ++X)
		{
			const TArray<int32>* In = Grid.Find(FIntPoint(X, Y));
			if (!In) continue;
			for (const int32 I : *In)
			{
				const double D2 = FVector2d::DistSquared(P, Line.Line[I]);
				if (D2 < BestD2) { BestD2 = D2; OutIndex = I; }
			}
		}
	}
	if (OutIndex == INDEX_NONE) return false;
	const FVector2d Left = Line.Left.IsValidIndex(OutIndex) ? Line.Left[OutIndex] : FVector2d(0.0, 1.0);
	OutOffsetM = FVector2d::DotProduct(P - Line.Line[OutIndex], Left);
	// Off the track: the line lies inside the edges, so the far edge is at most the width away.
	return FMath::Abs(OutOffsetM) <= 2.0 * HalfWidthM + 4.0;
}

bool FOsdsTrackRubberMap::Sample(double Lon, double Lat, double& OutRubber, double& OutMarbles, double AcrossScale) const
{
	OutRubber = OutMarbles = 0.0;
	int32 I = INDEX_NONE;
	double Offset = 0.0;
	if (!Nearest(Lon, Lat, I, Offset)) return false;
	OutRubber = Along[I] * OsdsTrackRubber::Across(Offset / FMath::Max(AcrossScale, 0.1));
	OutMarbles = OsdsTrackRubber::Marbles(Line, Along, I, Offset);
	return true;
}

TSharedPtr<const FOsdsTrackRubberMap, ESPMode::ThreadSafe> FOsdsTrackRubberMap::Build(const FOsdsTrack& Track)
{
	if (Track.CourseLonLat.Num() < 8 || !Track.IsRaceway()) return nullptr;
	TSharedPtr<FOsdsTrackRubberMap, ESPMode::ThreadSafe> Map = MakeShared<FOsdsTrackRubberMap, ESPMode::ThreadSafe>();
	Map->TrackId = Track.Id;
	Map->bConcrete = Track.bConcrete;
	Map->Lon0 = Track.StartLon;
	Map->Lat0 = Track.StartLat;
	// WGS 84 degree lengths at the start (as the lap timer's frame).
	const double Phi = FMath::DegreesToRadians(Track.StartLat);
	Map->MetresPerDegLat = 111132.92 - 559.82 * FMath::Cos(2.0 * Phi) + 1.175 * FMath::Cos(4.0 * Phi);
	Map->MetresPerDegLon = 111412.84 * FMath::Cos(Phi) - 93.5 * FMath::Cos(3.0 * Phi);
	Map->HalfWidthM = 0.5 * FMath::Max(Track.WidthM, 8.0);
	TArray<FVector2d> Loop;
	for (const FVector2d& LL : Track.CourseLonLat) Loop.Add(Map->ToLocal(LL.X, LL.Y));
	FVector2d Dir = (Loop[1] - Loop[0]).GetSafeNormal();
	if (Track.bHasBearing)
	{
		const double B = FMath::DegreesToRadians(Track.BearingDeg);
		Dir = FVector2d(FMath::Sin(B), FMath::Cos(B));
	}
	// The field that lays the rubber: a racing car of about 1.3 g on any track (estimate; the shape of the rubber
	// follows the corners, not the car, once normalised to its peak).
	FOsdsLineCar Car;
	Car.GripG = 1.3;
	Car.BrakeG = 1.3;
	Car.MassKg = 1400.0;
	Car.WheelPowerW = 400000.0;
	Car.TopSpeedMps = 85.0;
	FOsdsLineSurface Road;
	const bool bRoad = FOsdsLineSurface::ForTrack(Track, Road);
	if (!Map->Line.Build(Loop, FMath::Max(Track.WidthM, 8.0), FVector2d::ZeroVector, Dir, Car, bRoad ? &Road : nullptr)) return nullptr;
	OsdsTrackRubber::Along(Map->Line, Map->Line.Speed, Car.GripG, Map->Along);
	if (Map->Along.Num() != Map->Line.Line.Num()) return nullptr;
	for (int32 I = 0; I < Map->Line.Line.Num(); ++I) Map->Grid.FindOrAdd(CellOf(Map->Line.Line[I])).Add(I);
	return Map;
}

TSharedPtr<const FOsdsTrackRubberMap, ESPMode::ThreadSafe> OsdsTrackGrip::MapFor(const FOsdsTrack& Track)
{
	FScopeLock Lock(&MapsLock());
	if (const TSharedPtr<const FOsdsTrackRubberMap, ESPMode::ThreadSafe>* Found = Maps().Find(Track.Id)) return *Found;
	TSharedPtr<const FOsdsTrackRubberMap, ESPMode::ThreadSafe> Map = FOsdsTrackRubberMap::Build(Track);
	Maps().Add(Track.Id, Map);
	if (Map.IsValid())
	{
		UE_LOG(LogTemp, Display, TEXT("TRACK RUBBER %s: %d line points, %.0f m"), *Track.Id, Map->Line.Line.Num(), Map->Line.LengthM);
	}
	return Map;
}

void OsdsTrackGrip::Publish(TSharedPtr<const FOsdsTrackSession, ESPMode::ThreadSafe> Session)
{
	FScopeLock Lock(&SessionLock());
	SessionSlot() = MoveTemp(Session);
}

TSharedPtr<const FOsdsTrackSession, ESPMode::ThreadSafe> OsdsTrackGrip::Current()
{
	FScopeLock Lock(&SessionLock());
	return SessionSlot();
}

bool OsdsTrackGrip::At(const FOsdsTrackSession& Session, const FVector& WorldCm, double& OutRubber, double& OutMarbles)
{
	OutRubber = OutMarbles = 0.0;
	if (!Session.Map.IsValid() || !Session.Frame.IsValid()) return false;
	double Lon = 0.0, Lat = 0.0;
	Session.Frame.WorldCmToLonLat(WorldCm, Lon, Lat);
	if (!Session.Map->Sample(Lon, Lat, OutRubber, OutMarbles)) return false;
	OutRubber *= FMath::Clamp(Session.Level, 0.0, 1.0);
	OutMarbles *= FMath::Clamp(Session.Level, 0.0, 1.0);
	return true;
}

double OsdsTrackGrip::StepLevel(double Level, double CarLaps, double WetShare, double DtS, bool bConcrete, bool bCaution)
{
	const FOsdsSurfaceModel& M = OsdsSurfaces::Model();
	const double Green = FMath::Clamp(M.RubberGreen, 0.0, 1.0);
	double Built = (Level - Green) / FMath::Max(1.0 - Green, 1.0e-3);
	const double PerLap = 1.0 / FMath::Max(M.CarLapsToFull, 1.0);
	if (bCaution)
	{
		// Slow cars under yellow lay nothing; on concrete their tyres pick the rubber back up.
		if (bConcrete) Built -= FMath::Max(CarLaps, 0.0) * PerLap * M.ConcreteWipe;
	}
	else
	{
		Built += FMath::Max(CarLaps, 0.0) * PerLap * (bConcrete ? M.ConcreteBuild : 1.0);
	}
	// Rain washes the line: about ten minutes of a soaked track takes it back to green (estimate).
	Built *= FMath::Exp(-FMath::Clamp(WetShare, 0.0, 1.0) * FMath::Max(DtS, 0.0) / 600.0);
	return Green + (1.0 - Green) * FMath::Clamp(Built, 0.0, 1.0);
}

void UOsdsTrackGripSubsystem::Deinitialize()
{
	OsdsTrackGrip::Publish(nullptr);
	Super::Deinitialize();
}

bool UOsdsTrackGripSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UOsdsTrackGripSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UOsdsTrackGripSubsystem, STATGROUP_Tickables);
}

void UOsdsTrackGripSubsystem::SetLevel(double InLevel)
{
	Level = FMath::Clamp(InLevel, 0.0, 1.0);
}

void UOsdsTrackGripSubsystem::Tick(float DeltaTime)
{
	UWorld* World = GetWorld();
	const UOsdsWorldSubsystem* WorldSubsystem = World ? World->GetSubsystem<UOsdsWorldSubsystem>() : nullptr;
	const AOsdsWorldStreamer* Streamer = WorldSubsystem ? WorldSubsystem->GetStreamer() : nullptr;
	const APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
	const APawn* Player = PC ? PC->GetPawn() : nullptr;
	if (!Streamer || !Streamer->GetFrame().IsValid() || !Player) return;
	const FOsdsWorldFrame& Frame = Streamer->GetFrame();

	// Which track: checked every 2 s (the nearest track's centre within reach, OsdsTracks::Near).
	SinceCheckS += DeltaTime;
	if (SinceCheckS > 2.0 || (TrackId.IsEmpty() && SinceCheckS > 0.5))
	{
		SinceCheckS = 0.0;
		double Lon = 0.0, Lat = 0.0;
		Frame.WorldCmToLonLat(Player->GetActorLocation(), Lon, Lat);
		const FOsdsTrack* Track = OsdsTracks::Near(Lon, Lat);
		const FString Id = Track ? Track->Id : FString();
		if (Id != TrackId)
		{
			TrackId = Id;
			Map = Track ? OsdsTrackGrip::MapFor(*Track) : nullptr;
			AgeYears = Track ? Track->SurfaceAgeYears(FDateTime::UtcNow().GetYear()) : -1.0;
			const float Asked = CVarTrackRubber.GetValueOnGameThread();
			Level = Asked >= 0.f ? FMath::Clamp<double>(Asked, 0.0, 1.0) : OsdsSurfaces::Model().RubberGreen;
			PublishedFrame = FOsdsWorldFrame();
			if (!Map.IsValid()) TrackId.Reset();
		}
	}
	if (TrackId.IsEmpty() || !Map.IsValid())
	{
		if (OsdsTrackGrip::Current().IsValid()) OsdsTrackGrip::Publish(nullptr);
		PushedLevel = -1.0;
		return;
	}

	// The laps driven now: every car on the track, its speed over the lap's length.
	double CarLaps = 0.0;
	for (TActorIterator<AOsdsVehicle> It(World); It; ++It)
	{
		double Lon = 0.0, Lat = 0.0, Rubber = 0.0, Marbles = 0.0;
		Frame.WorldCmToLonLat(It->GetActorLocation(), Lon, Lat);
		if (!Map->Sample(Lon, Lat, Rubber, Marbles)) continue;
		CarLaps += It->GetVelocity().Size() / 100.0 * DeltaTime / FMath::Max(Map->Line.LengthM, 100.0);
	}
	const UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(World);
	const bool bCaution = Race && Race->GetPhase() == EOsdsRacePhase::Racing && Race->GetControl().IsNeutral();
	double Wet = 0.0;
	if (const UOsdsEnvironmentSubsystem* Environments = UOsdsEnvironmentSubsystem::Get(World))
	{
		if (const AOsdsEnvironment* Environment = Environments->GetEnvironment()) Wet = Environment->GetRoadWetness();
	}
	const float Asked = CVarTrackRubber.GetValueOnGameThread();
	Level = Asked >= 0.f ? FMath::Clamp<double>(Asked, 0.0, 1.0)
		: OsdsTrackGrip::StepLevel(Level, CarLaps, Wet, DeltaTime, Map->bConcrete, bCaution);

	// Publish for the physics thread: a new one when the frame moved (origin rebase) or the rubber changed.
	const TSharedPtr<const FOsdsTrackSession, ESPMode::ThreadSafe> Now = OsdsTrackGrip::Current();
	if (!Now.IsValid() || Now->Map != Map || PublishedFrame.OriginTile != Frame.OriginTile || FMath::Abs(Now->Level - Level) > 0.002)
	{
		TSharedPtr<FOsdsTrackSession, ESPMode::ThreadSafe> Session = MakeShared<FOsdsTrackSession, ESPMode::ThreadSafe>();
		Session->Map = Map;
		Session->Frame = Frame;
		Session->Level = Level;
		Session->AgeYears = AgeYears;
		OsdsTrackGrip::Publish(Session);
		PublishedFrame = Frame;
	}
	if (FMath::Abs(PushedLevel - Level) > 0.02) PushMaterial();
}

void UOsdsTrackGripSubsystem::PushMaterial()
{
	UWorld* World = GetWorld();
	const UOsdsWorldSubsystem* WorldSubsystem = World ? World->GetSubsystem<UOsdsWorldSubsystem>() : nullptr;
	const AOsdsWorldStreamer* Streamer = WorldSubsystem ? WorldSubsystem->GetStreamer() : nullptr;
	const UMaterialInterface* Asphalt = Streamer && Streamer->GetResources() ? Streamer->GetResources()->GetLayerMaterial(EOsdsTileLayer::Asphalt) : nullptr;
	if (!Asphalt) return;
	for (TObjectIterator<UMaterialInstanceDynamic> It; It; ++It)
	{
		if (It->GetWorld() == World && It->Parent == Asphalt) It->SetScalarParameterValue(TEXT("TrackRubber"), static_cast<float>(Level));
	}
	PushedLevel = Level;
}
