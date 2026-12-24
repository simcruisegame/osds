// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsLife.h"

#include "Components/BoxComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/App.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsHitch.h"
#include "World/OsdsStreetProps.h"
#include "World/OsdsTraffic.h"
#include "World/OsdsTrees.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldTile.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsLife, Log, All);

static TAutoConsoleVariable<int32> CVarLifeBrain(TEXT("osds.Life.Brain"), 1,
	TEXT("1 (default): the people and animals beside the road see the cars: they look, step back, walk off, run and come back. 0: animals stand, people fade when a car comes near."));
static TAutoConsoleVariable<int32> CVarLifeReport(TEXT("osds.Life.Report"), 0,
	TEXT("1: every 5 s a log line with how many people and animals think and move, and what it costs."));

namespace OsdsLife
{
	bool IsBrainOn() { return CVarLifeBrain.GetValueOnAnyThread() != 0; }

	bool IsAnimal(const FString& Kind) { return Kind == TEXT("pasture_cow") || Kind == TEXT("yard_dog"); }

	OsdsBeings::EKind KindOf(const FString& Kind) { return Kind == TEXT("yard_dog") ? OsdsBeings::EKind::Dog : OsdsBeings::EKind::Cow; }

	double RadiusM(const FOsdsCarlaEntry& Entry)
	{
		// Half its length, as it may turn. The beagle is 0.67 m long, the shepherd 1.41 m (world-props.json).
		if (KindOf(Entry.Kind) == OsdsBeings::EKind::Cow) return 1.2;
		return !Entry.BoxesCm.IsEmpty() ? FMath::Clamp(Entry.BoxesCm[0].Value.X * 0.005, 0.3, 0.8) : 0.7;
	}

	float LoopStart(double Phase, double Rate, double TimeS)
	{
		return static_cast<float>(FMath::Frac(Phase - FMath::Frac(TimeS * Rate)));
	}

	FRotator Turned(const OsdsBeings::FLook& Look)
	{
		// Forward is a negative pitch, to the right a positive roll.
		const double Lean = FMath::RadiansToDegrees(static_cast<double>(Look.Lean));
		return FRotator(-Lean * FMath::Cos(Look.MoveYaw), FMath::RadiansToDegrees(Look.Yaw), Lean * FMath::Sin(Look.MoveYaw));
	}
}

AOsdsLife::AOsdsLife()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostUpdateWork; // the cars are where they will be drawn
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent->SetMobility(EComponentMobility::Movable);
}

void AOsdsLife::EndPlay(const EEndPlayReason::Type Reason)
{
	if (AOsdsWorldStreamer* Stream = Streamer.Get()) Stream->OnRebased.Remove(RebaseHandle);
	Super::EndPlay(Reason);
}

OsdsBeings::Vec AOsdsLife::ToBrain(const FVector& WorldCm) const
{
	const FVector D = WorldCm - GetActorLocation();
	return { D.X * 0.01, D.Y * 0.01 };
}

FVector2D AOsdsLife::FromBrain(const OsdsBeings::Vec& P) const
{
	const FVector Here = GetActorLocation();
	return FVector2D(Here.X + P.X * 100.0, Here.Y + P.Y * 100.0);
}

OsdsBeings::FRoom AOsdsLife::RoomAt(const OsdsBeings::FRoom& TileRoom, const FVector& TileCornerCm, double BeingM, const AOsdsTrees* Trees) const
{
	OsdsBeings::FRoom R = TileRoom;
	R.Home = R.Home + ToBrain(TileCornerCm);
	if (Trees)
	{
		const FVector2D Home = FromBrain(R.Home);
		Trees->ForTrunksNear(FVector(Home.X, Home.Y, 0.0), 255.0 * R.UnitM * 100.0, [&](const FVector& TrunkCm, double TrunkRadiusCm)
		{
			const OsdsBeings::Vec P = ToBrain(TrunkCm);
			R.Cut(P, P, TrunkRadiusCm * 0.01 + BeingM);
		});
	}
	return R;
}

bool AOsdsLife::IsAlive(const FAnimal& A) const
{
	const UInstancedStaticMeshComponent* C = A.Body.Get();
	return C && A.Tile.IsValid() && C->IsRegistered();
}

void AOsdsLife::DropGone()
{
	for (int32 i = Animals.Num() - 1; i >= 0; --i)
	{
		if (IsAlive(Animals[i])) continue;
		if (const int32 Being = Animals[i].Being; Being != INDEX_NONE)
		{
			// Its number may be another one's in this same frame: the stop goes now.
			for (int32 k = 0; k < StopBoxes.Num(); ++k)
			{
				if (StopFor[k] != Being) continue;
				StopFor[k] = INDEX_NONE;
				StopBoxes[k]->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			}
			Mind.Remove(Being);
		}
		Animals.RemoveAtSwap(i);
	}
}

/** Takes over the animals of tiles that are new. */
void AOsdsLife::Adopt(const FVector& CarCm)
{
	for (auto It = Known.CreateIterator(); It; ++It) if (!It->IsValid()) It.RemoveCurrent();

	AOsdsWorldStreamer* Stream = Streamer.Get();
	const FIntPoint Middle = Stream->GetFrame().TileAtWorldCm(CarCm);
	for (int32 dy = -1; dy <= 1; ++dy)
	for (int32 dx = -1; dx <= 1; ++dx)
	{
		const AOsdsWorldTile* Tile = Stream->GetTile(FIntPoint(Middle.X + dx, Middle.Y + dy));
		const FOsdsTileBuild* Build = Tile ? Tile->GetBuild() : nullptr;
		if (!Build) continue;
		for (const AOsdsWorldTile::FHerd& Herd : Tile->Herds)
		{
			UInstancedStaticMeshComponent* Body = Herd.Body.Get();
			if (!Body || Known.Contains(Herd.Body)) continue;
			Known.Add(Herd.Body);
			Body->SetCollisionEnabled(ECollisionEnabled::NoCollision); // they keep clear by themselves, and moving bodies would cost
			const FOsdsCarlaEntry& Entry = OsdsCarlaCatalog::Entries()[Herd.Entry];
			for (int32 k = 0; k < Herd.BodyIds.Num(); ++k)
			{
				FAnimal& A = Animals.AddDefaulted_GetRef();
				A.Tile = Tile;
				A.Body = Herd.Body;
				A.Shadow = Herd.Shadow;
				A.BodyId = Herd.BodyIds[k];
				if (Herd.ShadowIds.IsValidIndex(k)) A.ShadowId = Herd.ShadowIds[k];
				A.Place = A.Now = Herd.Places[k];
				A.Entry = Herd.Entry;
				A.Kind = OsdsLife::KindOf(Entry.Kind);
				A.RadiusM = OsdsLife::RadiusM(Entry);
				A.Seed = HashCombine(GetTypeHash(Tile->GetTileId()), static_cast<uint32>(k) * 977u + static_cast<uint32>(Herd.Entry) + 1u);
				if (Build->Animals.IsValidIndex(Herd.Spots[k])) A.Room = Build->Animals[Herd.Spots[k]].Room;
				else A.Room.Room.Home = { A.Place.GetLocation().X * 0.01, A.Place.GetLocation().Y * 0.01 };
			}
		}
	}
}

/** Those the car comes near to get a mind; the trees round them stand by then. */
void AOsdsLife::Wake(const FVector& CarCm)
{
	const AOsdsTrees* Trees = nullptr;
	bool bAsked = false;
	for (FAnimal& A : Animals)
	{
		const FVector AtCm = A.Body->GetComponentTransform().TransformPosition(A.Now.GetLocation());
		const double D2 = FVector::DistSquaredXY(AtCm, CarCm);
		if (A.Being != INDEX_NONE || D2 > FMath::Square(OsdsLife::WakeM * 100.0)) continue;
		if (!bAsked)
		{
			bAsked = true;
			if (TActorIterator<AOsdsTrees> It(GetWorld()); It) Trees = *It;
		}
		OsdsBeings::FSpawn S;
		S.Kind = A.Kind;
		S.Legs = OsdsStreetProps::CanBend() ? OsdsBeings::ELegs::Moving : OsdsBeings::ELegs::Frozen;
		S.Room = RoomAt(A.Room.Room, A.Body->GetComponentLocation(), A.RadiusM, Trees);
		S.Yaw = FMath::DegreesToRadians(A.Place.Rotator().Yaw - OsdsCarlaCatalog::Entries()[A.Entry].YawDeg);
		S.RadiusM = A.RadiusM;
		S.Seed = A.Seed;
		S.Z = ZToBrain(AtCm.Z);
		A.Being = Mind.Add(S);
	}
}

void AOsdsLife::GatherCars(float DeltaSeconds, const FVector& CarCm, const FVector& CarVel)
{
	const APlayerController* Player = GetWorld()->GetFirstPlayerController();
	APawn* Pawn = Player ? Player->GetPawn() : nullptr;
	const double Now = GetWorld()->GetTimeSeconds();
	if (Now >= NextUsersS || Now < NextUsersS - 2.0)
	{
		NextUsersS = Now + 0.5;
		Users.RemoveAllSwap([](const FRoadUser& U) { return !U.Actor.IsValid(); });
		auto Add = [this](AActor* Actor, bool bTraffic)
		{
			if (Users.ContainsByPredicate([Actor](const FRoadUser& U) { return U.Actor == Actor; })) return;
			FRoadUser& U = Users.AddDefaulted_GetRef();
			U.Actor = Actor;
			U.bTraffic = bTraffic;
		};
		for (TActorIterator<AOsdsVehicle> It(GetWorld()); It; ++It) Add(*It, false);
		for (TActorIterator<AOsdsTrafficCar> It(GetWorld()); It; ++It) Add(*It, true);
		// How loud each engine is, a rival's as the player's: 0 at 1,000 rpm, 1 at 7,000 (estimate). Traffic has no engine speed: 0.
		for (FRoadUser& U : Users)
		{
			const AOsdsVehicle* Car = U.bTraffic ? nullptr : static_cast<const AOsdsVehicle*>(U.Actor.Get());
			U.Loud = Car ? FMath::Clamp((Car->GetVehicleMovement()->GetEngineRpm() - 1000.0) / 6000.0, 0.0, 1.0) : 0.0;
		}
	}

	Cars.Reset();
	OsdsBeings::FCar& First = Cars.AddDefaulted_GetRef(); // the player's, whatever it is
	First.P = ToBrain(CarCm);
	First.V = { CarVel.X * 0.01, CarVel.Y * 0.01 };
	First.Z = ZToBrain(CarCm.Z);
	if (Pawn) { const FVector F = Pawn->GetActorForwardVector(); First.Face = OsdsBeings::Unit({ F.X, F.Y }); }

	for (FRoadUser& U : Users)
	{
		AActor* Actor = U.Actor.Get();
		if (!Actor) continue;
		const FVector At = Actor->GetActorLocation();
		const bool bPlayer = Actor == Pawn;
		if (!bPlayer && (Actor->IsHidden() || FVector::DistSquaredXY(At, CarCm) > FMath::Square(14000.0))) { U.bSeen = false; continue; }
		const FRotator Turn = Actor->GetActorRotation();
		const bool bKnown = U.bSeen;
		if (DeltaSeconds > 0.001f)
		{
			const double Rate = FMath::DegreesToRadians(FMath::FindDeltaAngleDegrees(U.YawDeg, Turn.Yaw)) / DeltaSeconds;
			// A car that was put somewhere else has not turned.
			U.YawRate = U.bSeen && FMath::Abs(Rate) < 6.0 ? FMath::Lerp(U.YawRate, Rate, 0.4) : 0.0;
		}
		U.YawDeg = Turn.Yaw;
		U.bSeen = true;
		OsdsBeings::FCar& C = bPlayer ? Cars[0] : Cars.AddDefaulted_GetRef();
		const UBoxComponent* Box = nullptr;
		const FVector Forward = Turn.Vector();
		if (const AOsdsTrafficCar* Other = U.bTraffic ? static_cast<const AOsdsTrafficCar*>(Actor) : nullptr)
		{
			Box = Other->Collision;
			C.V = { Forward.X * Other->Speed, Forward.Y * Other->Speed };
			C.bTraffic = true;
		}
		else
		{
			Box = static_cast<const AOsdsVehicle*>(Actor)->GetBody();
			const FVector V = Actor->GetVelocity();
			C.V = { V.X * 0.01, V.Y * 0.01 };
		}
		C.Face = OsdsBeings::Unit({ Forward.X, Forward.Y });
		C.YawRate = U.YawRate;
		C.Loud = U.Loud;
		const double Mps = OsdsBeings::Length(C.V);
		if (DeltaSeconds > 0.001f) U.SlowMps2 = bKnown ? FMath::Lerp(U.SlowMps2, FMath::Clamp((U.Mps - Mps) / DeltaSeconds, 0.0, 11.0), 0.2) : 0.0;
		U.Mps = Mps;
		C.SlowMps2 = U.SlowMps2;
		const FVector Middle = Box ? Box->GetComponentLocation() : At;
		C.P = ToBrain(Middle);
		C.Z = ZToBrain(Middle.Z);
		if (Box)
		{
			const FVector Half = Box->GetScaledBoxExtent();
			C.HalfLenM = FMath::Clamp(Half.X * 0.01, 1.0, 9.0);
			C.HalfWidM = FMath::Clamp(Half.Y * 0.01, 0.5, 2.0);
		}
	}
}

void AOsdsLife::Draw(FAnimal& A, bool bChanged, double TimeS, double Dt)
{
	if (!bChanged && !A.bMoved) return;
	UInstancedStaticMeshComponent* Body = A.Body.Get();
	const OsdsBeings::FLook& L = Mind.Get(A.Being);
	const FTransform Was = A.Now;
	if (bChanged)
	{
		const FVector Corner = Body->GetComponentLocation();
		const FVector2D P = FromBrain(L.P) - FVector2D(Corner.X, Corner.Y);
		const AOsdsWorldTile* Tile = A.Tile.Get();
		const FOsdsTileBuild* Build = Tile ? Tile->GetBuild() : nullptr;
		double Z = A.Place.GetLocation().Z;
		const FVector2d Gone(P.X - A.Place.GetLocation().X, P.Y - A.Place.GetLocation().Y);
		if (Build && Build->TerrainN > 0 && Gone.SizeSquared() > 1.0)
		{
			// Its lowest foot decides, as when it was put down (OsdsWorldProps); the change is spread over its first two metres.
			const FVector2d M = FVector2d(P.X, P.Y) * 0.01, F(FMath::Cos(L.Yaw), FMath::Sin(L.Yaw)), S(-F.Y, F.X);
			const double X = 0.62 * A.RadiusM, Y = 0.18 * A.RadiusM;
			double Ground = Build->TerrainHeightAt(M);
			for (const double Fx : { -X, X }) for (const double Fy : { -Y, Y }) Ground = FMath::Min(Ground, Build->TerrainHeightAt(M + F * Fx + S * Fy));
			Z = FMath::Lerp(Z, Ground * 100.0 - 1.0, FMath::Clamp(Gone.Size() / 200.0, 0.0, 1.0));
		}
		FRotator Turn(0.0, FMath::RadiansToDegrees(L.Yaw) + OsdsCarlaCatalog::Entries()[A.Entry].YawDeg, 0.0);
		A.Now = FTransform(Turn, FVector(P.X, P.Y, Z + L.BobM * 100.0), A.Place.GetScale3D());

		double Phase = L.StridePhase / UE_DOUBLE_TWO_PI, Rate = 0.0;
		if (L.Stride > 0.f && Dt > 0.0)
		{
			Rate = Phase - A.Phase;
			if (Rate < -0.5) Rate += 1.0;
			Rate = FMath::Clamp(Rate, 0.0, 0.5) / Dt;
		}
		A.Phase = Phase;
		float Data[OsdsStreetProps::NumAnimalFloats] = {};
		float* Own = Data + OsdsStreetProps::NumCustomFloats;
		Own[0] = OsdsLife::LoopStart(Phase, Rate, TimeS);
		Own[1] = static_cast<float>(Rate);
		Own[2] = L.Stride;
		Own[3] = L.HeadYaw;
		Own[4] = L.MoveYaw;
		Own[5] = L.Show;
		Body->SetCustomDataById(A.BodyId, TConstArrayView<float>(Data, OsdsStreetProps::NumAnimalFloats));
		if (UInstancedStaticMeshComponent* Shadow = A.Shadow.Get()) Shadow->SetCustomDataById(A.ShadowId, TConstArrayView<float>(Data, OsdsStreetProps::NumAnimalFloats));
	}
	const bool bMoves = !A.Now.Equals(Was, 0.0001);
	if (!bMoves && !A.bMoved) return; // only its head
	// Where it was a frame ago goes with it, and once more when it has stopped, or it would smear for ever.
	auto Move = [&](UInstancedStaticMeshComponent* C, FPrimitiveInstanceId Id)
	{
		if (!C) return;
		C->UpdateInstanceTransformById(Id, A.Now);
		C->SetPreviousTransformById(Id, Was);
	};
	Move(Body, A.BodyId);
	Move(A.Shadow.Get(), A.ShadowId);
	A.bMoved = bMoves;
}

/** A slow car and a cow that stands: a box nobody sees, never put down where the car already is. */
void AOsdsLife::Stops()
{
	constexpr int32 Most = UE_ARRAY_COUNT(StopFor);
	auto Free = [this](int32 k)
	{
		for (const FAnimal& A : Animals) if (A.Being == StopFor[k]) Mind.SetHeld(A.Being, false);
		StopFor[k] = INDEX_NONE;
		StopBoxes[k]->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	};
	const OsdsBeings::FCar& Car = Cars[0];
	const double Speed = OsdsBeings::Length(Car.V);
	auto Wants = [&](const FAnimal& A)
	{
		if (A.Being == INDEX_NONE || A.Kind != OsdsBeings::EKind::Cow || Speed > OsdsLife::StopMps) return false;
		const OsdsBeings::FLook& L = Mind.Get(A.Being);
		return L.SpeedMps == 0.f && L.Show >= 1.f && FMath::Abs(Car.Z - ZToBrain(A.Body->GetComponentLocation().Z + A.Now.GetLocation().Z)) < 3.0
			&& OsdsBeings::BodyGap(Car, L.P, OsdsLife::StopHalfM) < 6.0;
	};
	for (int32 k = 0; k < StopBoxes.Num(); ++k)
	{
		if (StopFor[k] == INDEX_NONE) continue;
		const FAnimal* A = Animals.FindByPredicate([&](const FAnimal& B) { return B.Being == StopFor[k]; });
		if (!A || !Wants(*A)) Free(k);
	}
	if (Speed > OsdsLife::StopMps) return;
	for (const FAnimal& A : Animals)
	{
		if (!Wants(A)) continue;
		int32 Slot = INDEX_NONE;
		bool bHas = false;
		for (int32 k = 0; k < Most; ++k) { bHas |= StopFor[k] == A.Being; if (StopFor[k] == INDEX_NONE && Slot == INDEX_NONE) Slot = k; }
		// The square's corner reaches 1.41 times its half side: no overlap whichever way the car stands, so nothing is thrown.
		const OsdsBeings::Vec P = Mind.Get(A.Being).P;
		bool bRoom = true;
		for (const OsdsBeings::FCar& C : Cars) bRoom &= OsdsBeings::BodyGap(C, P, OsdsLife::StopHalfM * UE_DOUBLE_SQRT_2) > 0.05;
		if (bHas || Slot == INDEX_NONE || !bRoom) continue;
		while (StopBoxes.Num() <= Slot)
		{
			UBoxComponent* Box = NewObject<UBoxComponent>(this);
			Box->SetMobility(EComponentMobility::Movable);
			Box->SetupAttachment(RootComponent);
			Box->InitBoxExtent(FVector(OsdsLife::StopHalfM * 100.0, OsdsLife::StopHalfM * 100.0, 100.0));
			Box->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
			Box->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
			Box->SetGenerateOverlapEvents(false);
			Box->SetCanEverAffectNavigation(false);
			Box->SetHiddenInGame(true);
			Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Box->RegisterComponent();
			StopBoxes.Add(Box);
		}
		const FVector2D At = FromBrain(P);
		StopBoxes[Slot]->SetWorldLocation(FVector(At.X, At.Y, A.Body->GetComponentLocation().Z + A.Now.GetLocation().Z + 80.0), false, nullptr, ETeleportType::TeleportPhysics);
		StopBoxes[Slot]->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		StopFor[Slot] = A.Being;
		Mind.SetHeld(A.Being, true);
	}
}

/** Back to its place, as it was put down, and a car stops at it again. */
void AOsdsLife::Sleep(FAnimal& A)
{
	if (A.Being != INDEX_NONE) Mind.Remove(A.Being);
	A.Being = INDEX_NONE;
	UInstancedStaticMeshComponent* Body = A.Body.Get();
	if (!Body) return;
	A.Now = A.Place;
	A.bMoved = false;
	A.Phase = 0.0;
	float Data[OsdsStreetProps::NumAnimalFloats] = {};
	Data[OsdsStreetProps::NumAnimalFloats - 1] = 1.f;
	auto Put = [&](UInstancedStaticMeshComponent* C, FPrimitiveInstanceId Id)
	{
		if (!C) return;
		C->UpdateInstanceTransformById(Id, A.Place, false, true);
		C->SetPreviousTransformById(Id, A.Place);
		C->SetCustomDataById(Id, TConstArrayView<float>(Data, OsdsStreetProps::NumAnimalFloats));
	};
	Put(Body, A.BodyId);
	Put(A.Shadow.Get(), A.ShadowId);
	if (OsdsCarlaCatalog::Entries()[A.Entry].bCollide) Body->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
}

void AOsdsLife::Rest()
{
	for (FAnimal& A : Animals) Sleep(A);
	Animals.Reset();
	Known.Reset();
	for (int32 k = 0; k < StopBoxes.Num(); ++k)
	{
		StopFor[k] = INDEX_NONE;
		StopBoxes[k]->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
}

void AOsdsLife::Tick(float DeltaSeconds)
{
	OSDS_HITCH_SCOPE("tick: life");
	Super::Tick(DeltaSeconds);
	bAwake = false;
	++Frame;
	AOsdsWorldStreamer* Stream = Streamer.Get();
	if (!Stream || !Stream->GetFrame().IsValid() || !FApp::CanEverRender()) return;
	if (!RebaseHandle.IsValid())
	{
		RebaseHandle = Stream->OnRebased.AddWeakLambda(this, [this](const FVector& OffsetCm)
		{
			SetActorLocation(GetActorLocation() + OffsetCm, false, nullptr, ETeleportType::TeleportPhysics);
		});
	}
	const bool bOn = OsdsLife::IsBrainOn();
	if (!bOn)
	{
		if (bWasOn) Rest();
		bWasOn = false;
		return;
	}
	bWasOn = true;
	const double Started = FPlatformTime::Seconds();
	FVector CarVel = FVector::ZeroVector;
	const FVector CarCm = Stream->CurrentFocus(CarVel);
	const double Now = GetWorld()->GetTimeSeconds();
	DropGone(); // a tile may go in any frame, and its animals with it
	if (Now >= NextScanS || Now < NextScanS - 1.0)
	{
		NextScanS = Now + 0.25;
		Adopt(CarCm);
		Wake(CarCm);
	}
	GatherCars(DeltaSeconds, CarCm, CarVel);
	const double Dt = FMath::Min(DeltaSeconds, 0.1f); // as the brain takes it
	Mind.Step(DeltaSeconds, Cars.GetData(), Cars.Num());
	bAwake = true;
	for (const int Id : Mind.GetChanged())
	{
		if (Id >= ChangedAt.Num()) ChangedAt.SetNumZeroed(Id + 64);
		ChangedAt[Id] = Frame;
	}
	for (FAnimal& A : Animals) if (A.Being != INDEX_NONE) Draw(A, HasChanged(A.Being), Now, Dt);
	Stops();

	const double Ms = (FPlatformTime::Seconds() - Started) * 1000.0;
	StepMs += Ms;
	WorstMs = FMath::Max(WorstMs, Ms);
	++StepFrames;
	if (Now >= ReportS || Now < ReportS - 6.0)
	{
		if (CVarLifeReport.GetValueOnGameThread() != 0 && StepFrames > 0)
		{
			const OsdsBeings::FStats& S = Mind.GetStats();
			UE_LOG(LogOsdsLife, Display, TEXT("Life: %d near, %d moving, %d animals on the tiles here; %.3f ms a frame, worst %.3f ms; since the start %d slid aside, %d faded"),
				S.Active, S.Moving, Animals.Num(), StepMs / StepFrames, WorstMs, S.Slides, S.Ghosts);
		}
		ReportS = Now + 5.0;
		StepMs = WorstMs = 0.0;
		StepFrames = 0;
	}
}
