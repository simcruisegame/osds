// Copyright OSDS contributors. All Rights Reserved.

// The turn helpers at a race track: the racing line drawn on the road and the next-corner card.

#include "Gameplay/OsdsDriveHud.h"

#include "Camera/PlayerCameraManager.h"
#include "CanvasItem.h"
#include "CanvasTypes.h"
#include "ProceduralMeshComponent.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "World/OsdsSignals.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsWorldResources.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Gameplay/OsdsGameMode.h"
#include "Gameplay/OsdsHUD.h"
#include "Gameplay/OsdsPreferences.h"
#include "Gameplay/OsdsRoute.h"
#include "Gameplay/OsdsSpeedUnits.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"
#include "World/OsdsTracks.h"
#include "World/OsdsWorldStreamer.h"

using namespace OsdsTheme;

DEFINE_LOG_CATEGORY_STATIC(LogOsdsLine, Log, All);

static TAutoConsoleVariable<int32> CVarLapHelpers(
	TEXT("osds.Lap.Helpers"), 0,
	TEXT("Turn helpers at a race track. 0: none, 1: the next corner (where to brake, the speed to carry), 2: that and the racing line on the road."));

namespace
{
	/** The line is drawn from this far ahead of the car to this far (m). */
	constexpr double LineAheadM = 220.0;
	constexpr double LineFromOutsideM = 4.0;
	/** Half the drawn line's width (m) and its height over the road (cm, clear of the surface's bumps). */
	constexpr double LineHalfWidthM = 0.2;
	constexpr double LineLiftCm = 3.0;
	/** The road height under the line ahead is traced again this often (s). */
	constexpr double LineTraceEveryS = 0.25;
	/** Further than this from the line (m), the car is not on the track (the paddock, the pits): no helpers. */
	constexpr double LineReachM = 40.0;

	/** Green: the planned speed is above the car's; amber: lift or brake soon; red: brake now (the line games'
	 *  convention). Paint albedos (linear), no brighter than road paint (white line paint about 0.6). */
	FLinearColor LineGo() { return FLinearColor(0.04f, 0.32f, 0.08f, 1.f); }
	FLinearColor LineEase() { return FLinearColor(0.55f, 0.32f, 0.02f, 1.f); }
	FLinearColor LineBrake() { return FLinearColor(0.5f, 0.03f, 0.02f, 1.f); }
}

int32 FOsdsDriveHud::GetTrackHelpers()
{
	return FMath::Clamp(CVarLapHelpers.GetValueOnGameThread(), 0, 2);
}

void FOsdsDriveHud::SetTrackHelpers(int32 Level, bool bRemember)
{
	// -OsdsHelpers=N on the command line wins over the remembered choice (the review drives set it).
	int32 FromLine = -1;
	if (!bRemember && FParse::Value(FCommandLine::Get(), TEXT("-OsdsHelpers="), FromLine)) Level = FromLine;
	CVarLapHelpers->Set(FMath::Clamp(Level, 0, 2), ECVF_SetByCode);
	if (bRemember) OsdsPreferences::SetInt(TEXT("track_helpers"), FMath::Clamp(Level, 0, 2));
}

void FOsdsDriveHud::UpdateTrackLine(AOsdsHUD& Hud)
{
	TrackLineAt = INDEX_NONE;
	if (GetTrackHelpers() == 0 || !LapTimer.HasGate() || LapCarId.IsEmpty()) return;
	UWorld* World = Hud.GetWorld();
	const AOsdsGameMode* Mode = World ? World->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	const AOsdsWorldStreamer* Stream = Mode ? Mode->GetStreamer() : nullptr;
	const APawn* Car = Hud.GetOwningPawn();
	if (!Stream || !Car || !Stream->GetFrame().IsValid()) return;
	const FOsdsWorldFrame& Frame = Stream->GetFrame();

	// A new track or car: its line, once (a few milliseconds).
	const FOsdsLapGate& Gate = LapTimer.GetGate();
	const FString Key = Gate.TrackId + TEXT("|") + LapCarId;
	if (Key != TrackLineKey)
	{
		TrackLineKey = Key;
		TrackLine = FOsdsRacingLine();
		TrackLineCm.Reset();
		TrackLineHint = INDEX_NONE;
		TrackLineTracedAt = -100.0;
		const FOsdsTrack* Track = OsdsTracks::Find(Gate.TrackId);
		const AOsdsVehicle* Vehicle = Cast<AOsdsVehicle>(Car);
		const UOsdsVehicleMovementComponent* Movement = Vehicle ? Vehicle->GetVehicleMovement() : nullptr;
		TrackLineCar = Movement ? FOsdsLineCar::FromCar(Movement->GetCarDefinition()) : FOsdsLineCar();
		if (!Track || Track->CourseLonLat.Num() < 8)
		{
			UE_LOG(LogOsdsLine, Display, TEXT("LINE %s: no course in the track data (no turn helpers here)"), *Gate.TrackId);
			return;
		}
		TArray<FVector2d> Loop;
		Loop.Reserve(Track->CourseLonLat.Num());
		for (const FVector2d& LL : Track->CourseLonLat) Loop.Add(LapTimer.ToLocal(LL.X, LL.Y));
		const double B = FMath::DegreesToRadians(Gate.BearingDeg);
		const double Start = FPlatformTime::Seconds();
		// A banked oval's line is planned on its banking and slopes (the track data); a road course's on its surveyed crossfall.
		FOsdsLineSurface Road;
		const bool bRoad = FOsdsLineSurface::ForTrack(*Track, Road);
		if (!TrackLine.Build(Loop, Track->WidthM, FVector2d::ZeroVector, FVector2d(FMath::Sin(B), FMath::Cos(B)), TrackLineCar, bRoad ? &Road : nullptr))
		{
			UE_LOG(LogOsdsLine, Warning, TEXT("LINE %s: the course did not make a line"), *Gate.TrackId);
			return;
		}
		TrackLineCm.SetNum(TrackLine.Line.Num());
		TrackLineUp.Init(FVector::UpVector, TrackLine.Line.Num());
		for (int32 i = 0; i < TrackLine.Line.Num(); ++i)
		{
			const FVector2d LL = LapTimer.ToLonLat(TrackLine.Line[i]);
			TrackLineCm[i] = Frame.LonLatToWorldCm(LL.X, LL.Y, 0.0);
			TrackLineCm[i].Z = TNumericLimits<double>::Lowest();
		}
		TrackLineOriginLonLat = LapTimer.ToLonLat(TrackLine.Line[0]);
		TrackLineOriginCm = Frame.LonLatToWorldCm(TrackLineOriginLonLat.X, TrackLineOriginLonLat.Y, 0.0);
		const double Lap = TrackLine.LapTimeS();
		UE_LOG(LogOsdsLine, Display, TEXT("LINE %s|%s: %d points, %.0f m, %d corners, planned lap %d:%04.1f (grip %.2f g, %.0f kW at the wheels), %.1f ms"),
			*Gate.TrackId, *LapCarId, TrackLine.Line.Num(), TrackLine.LengthM, TrackLine.Corners.Num(), FMath::FloorToInt(Lap / 60.0), FMath::Fmod(Lap, 60.0),
			TrackLineCar.GripG, TrackLineCar.WheelPowerW / 1000.0, (FPlatformTime::Seconds() - Start) * 1000.0);
		for (const FOsdsLineCorner& C : TrackLine.Corners)
		{
			UE_LOG(LogOsdsLine, Display, TEXT("LINE   T%d %s %.0f deg: brake at %.0f m (%.0f mph), apex at %.0f m (%.0f mph)"), C.Number,
				C.Direction > 0 ? TEXT("left") : TEXT("right"), C.AngleDeg, C.BrakeS, C.EntrySpeedMps * 2.23694, C.ApexS, C.ApexSpeedMps * 2.23694);
		}
	}
	if (!TrackLine.IsValid() || TrackLineCm.Num() != TrackLine.Line.Num()) return;
	// The world origin moved (a rebase, every 2 km of driving): move the laid line with it, by whole tiles in
	// the plane, and trace its height again. Without this the strip lay where the track had been, out of sight.
	{
		const FVector Now = Frame.LonLatToWorldCm(TrackLineOriginLonLat.X, TrackLineOriginLonLat.Y, 0.0);
		const FVector Shift(Now.X - TrackLineOriginCm.X, Now.Y - TrackLineOriginCm.Y, 0.0);
		if (Shift.SizeSquared() > 1.0)
		{
			for (FVector& W : TrackLineCm) { W.X += Shift.X; W.Y += Shift.Y; W.Z = TNumericLimits<double>::Lowest(); }
			TrackLineOriginCm = Now;
			TrackLineTracedFrom = INDEX_NONE;
			UE_LOG(LogOsdsLine, Display, TEXT("LINE moved with the world origin by (%.0f, %.0f) m"), Shift.X / 100.0, Shift.Y / 100.0);
		}
	}

	// The car on the line.
	const FVector CarCm = Car->GetActorLocation();
	double Lon = 0.0, Lat = 0.0;
	Frame.WorldCmToLonLat(CarCm, Lon, Lat);
	const FVector2d P = LapTimer.ToLocal(Lon, Lat);
	const int32 At = TrackLine.Nearest(P, TrackLineHint);
	TrackLineHint = At;
	if (FVector2d::Distance(P, TrackLine.Line[At]) > LineReachM)
	{
		TrackLineHint = INDEX_NONE;  // searched in full again next frame
		return;
	}
	TrackLineAt = At;
	TrackLineS = TrackLine.ProjectS(P, At);
	TrackLineSpeedMps = FVector::DotProduct(Car->GetVelocity(), Car->GetActorForwardVector()) / 100.0;

	// The road's height under the line ahead: down from a little over the point before it (the line climbs
	// and falls with the track, a few metres between points), under any tree's crown.
	if (GetTrackHelpers() < 2 || (Clock - TrackLineTracedAt < LineTraceEveryS && TrackLineTracedFrom == At)) return;
	TrackLineTracedAt = Clock;
	TrackLineTracedFrom = At;
	// The ground only (the world's static geometry): never a car's roof, the player's, a race car's or the ghost's.
	FCollisionQueryParams Query(SCENE_QUERY_STAT(OsdsTrackLine), false, Car);
	const FCollisionObjectQueryParams Ground(ECC_WorldStatic);
	double Z = CarCm.Z;
	const int32 Count = FMath::CeilToInt(LineAheadM / FOsdsRacingLine::StepM) + 2;
	for (int32 k = -1; k <= Count; ++k)
	{
		FVector& W = TrackLineCm[TrackLine.Wrap(At + k)];
		FHitResult Hit;
		if (World->LineTraceSingleByObjectType(Hit, FVector(W.X, W.Y, Z + 400.0), FVector(W.X, W.Y, Z - 2500.0), Ground, Query))
		{
			Z = Hit.ImpactPoint.Z;
			W.Z = Z;
			TrackLineUp[TrackLine.Wrap(At + k)] = Hit.ImpactNormal;
		}
		else if (W.Z == TNumericLimits<double>::Lowest())
		{
			continue;  // no ground yet (a tile still building): not drawn
		}
		else
		{
			Z = W.Z;
		}
	}
}

UMaterialInterface* FOsdsDriveHud::LinePaintMaterial()
{
	static TStrongObjectPtr<UMaterialInterface> Cached;
	if (Cached.IsValid()) return Cached.Get();
	UMaterialInterface* Material = nullptr;
#if WITH_EDITOR
	Material = AOsdsSignals::BuildMaterial(GetTransientPackage(), TEXT("M_OsdsLinePaint"), RF_Transient);
#else
	Material = LoadObject<UMaterialInterface>(nullptr, *AOsdsSignals::MaterialPath(), nullptr, LOAD_NoWarn | LOAD_Quiet);
#endif
	if (Material) Cached.Reset(Material);
	return Material;
}

UMaterialInterface* FOsdsDriveHud::LinePaintBase(UOsdsWorldResources* Resources)
{
	UMaterialInterface* Base = LinePaintMaterial();
	if (!Base && Resources) Base = Resources->GetLayerMaterial(EOsdsTileLayer::Paint);
	return Base;
}

void FOsdsDriveHud::DrawTrackLine(AOsdsHUD& Hud, bool bVisible)
{
	// A strip of road paint laid on the road ahead, 0.4 m wide, in the world: lit by the sun as the lane lines
	// are, under the other cars and hidden by the car's own bonnet and dash. Its colour is the braking it asks
	// for at the car's speed.
	UWorld* World = Hud.GetWorld();
	UProceduralMeshComponent* Mesh = TrackLineMesh.Get();
	const bool bWant = bVisible && TrackLineAt != INDEX_NONE && GetTrackHelpers() >= 2 && World;
	if (!bWant)
	{
		if (Mesh) Mesh->SetVisibility(false);
		return;
	}
	if (!Mesh)
	{
		const AOsdsGameMode* Mode = World->GetAuthGameMode<AOsdsGameMode>();
		const AOsdsWorldStreamer* Stream = Mode ? Mode->GetStreamer() : nullptr;
		UOsdsWorldResources* Resources = Stream ? Stream->GetResources() : nullptr;
		if (!Resources) return;
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Params.ObjectFlags |= RF_Transient;
		AActor* Holder = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
		if (!Holder) return;
		Mesh = NewObject<UProceduralMeshComponent>(Holder, TEXT("RacingLine"));
		Mesh->SetMobility(EComponentMobility::Movable);
		Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Mesh->SetCastShadow(false);
		Mesh->bUseAsyncCooking = true;
		Holder->SetRootComponent(Mesh);
		Mesh->RegisterComponent();
		// Three bands of paint, one section each (go, ease off, brake), on the signal-lamp material: lit, its
		// colour a parameter, and drawn on a procedural mesh (the signals use it so). The tile road-paint
		// material drew nothing on this strip (2026-12-05, Laguna Seca: built and placed, not one pixel, also
		// as an instance set up as the tiles set theirs), and the engine's vertex-colour materials came out
		// black (unlit, far under the daylight exposure).
		UMaterialInterface* Base = LinePaintBase(Resources);
		const FLinearColor Bands[3] = { LineGo(), LineEase(), LineBrake() };
		for (int32 b = 0; b < 3; ++b)
		{
			UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(Base, Mesh);
			M->SetVectorParameterValue(TEXT("Colour"), Bands[b]);
			Mesh->SetMaterial(b, M);
		}
		TrackLineActor = Holder;
		TrackLineMesh = Mesh;
		TrackLineMeshPoints = 0;
	}

	const double V = FMath::Max(TrackLineSpeedMps, 0.0);
	const double BrakeA = FMath::Max(TrackLineCar.BrakeG, 0.3) * 9.80665;
	const int32 Count = FMath::CeilToInt(LineAheadM / FOsdsRacingLine::StepM) + 2;
	// The points drawn: the strip's two edges and the band (0 go, 1 ease off, 2 brake).
	TArray<FVector> Left, Right, Ups;
	TArray<int32> Band, LinePoint;
	for (int32 k = 0; k <= Count; ++k)
	{
		const int32 i = TrackLine.Wrap(TrackLineAt + k), j = TrackLine.Wrap(i + 1);
		const double D = TrackLine.Ahead(TrackLineS, TrackLine.S[i]);
		if (D > TrackLine.LengthM * 0.5 || D < LineFromOutsideM) continue;  // behind the car, or under it
		if (D > LineAheadM) break;
		const FVector& A = TrackLineCm[i];
		if (A.Z == TNumericLimits<double>::Lowest()) break;  // no ground traced yet: the strip ends here
		// The braking this point asks for at the car's speed: v^2 - v_plan^2 over twice the distance to it, as a
		// share of the car's brakes. Red from three quarters (brake now), amber from a third (ease off).
		const double Vp = TrackLine.Speed[i];
		const double Need = V > Vp ? (V * V - Vp * Vp) / (2.0 * FMath::Max(D, 1.0)) / BrakeA : 0.0;
		// Across the road under the point (on a banked turn the strip lies on the banking), a little over the
		// surface (clear of its bumps; higher further away, for the depth buffer's precision); narrowing over the
		// last 30 m so it does not stop in a hard edge.
		const FVector Up = TrackLineUp.IsValidIndex(i) ? TrackLineUp[i] : FVector::UpVector;
		const FVector Along = (TrackLineCm[j].Z == TNumericLimits<double>::Lowest() ? A - TrackLineCm[TrackLine.Wrap(i - 1)] : TrackLineCm[j] - A).GetSafeNormal();
		const FVector Across = FVector::CrossProduct(Up, Along).GetSafeNormal();
		const double Half = LineHalfWidthM * 100.0 * FMath::Clamp((LineAheadM - D) / 30.0, 0.15, 1.0);
		const FVector C = A + Up * (LineLiftCm + 0.02 * D);
		Left.Add(C - Across * Half);
		Right.Add(C + Across * Half);
		Ups.Add(Up);
		Band.Add(TrackLineBand(Need));
		LinePoint.Add(i);
	}
	const int32 Points = Left.Num();
	if (Points < 2)
	{
		Mesh->SetVisibility(false);
		return;
	}
	Mesh->SetVisibility(true);
	// A fixed number of quads in each band's section, those of the other bands (and past the drawn end)
	// folded to a point: the sections are made once and then only updated.
	const int32 Quads = Count;
	for (int32 b = 0; b < 3; ++b)
	{
		TArray<FVector> Verts, Normals;
		TArray<FVector2D> UVs;
		Verts.Reserve(4 * Quads);
		for (int32 q = 0; q < Quads; ++q)
		{
			// The brake band is dashes and the ease-off band has gaps (TrackLineQuadDrawn): shape, not only colour.
			const bool bHere = q + 1 < Points && Band[q] == b && TrackLineQuadDrawn(b, LinePoint[q]);
			const int32 p0 = FMath::Min(q, Points - 1), p1 = FMath::Min(q + 1, Points - 1);
			if (bHere && b == 2)
			{
				// A wide bar across the path.
				const FVector M0 = (Left[p0] + Right[p0]) * 0.5, M1 = (Left[p1] + Right[p1]) * 0.5;
				const FVector H0 = (Right[p0] - Left[p0]) * 0.5 * TrackLineBrakeWiden, H1 = (Right[p1] - Left[p1]) * 0.5 * TrackLineBrakeWiden;
				Verts.Append({ M0 - H0, M0 + H0, M1 - H1, M1 + H1 });
			}
			else if (bHere)
			{
				Verts.Append({ Left[p0], Right[p0], Left[p1], Right[p1] });
			}
			else
			{
				Verts.Append({ Left[p0], Left[p0], Left[p0], Left[p0] });
			}
			Normals.Append({ Ups[p0], Ups[p0], Ups[p1], Ups[p1] });
			UVs.Append({ FVector2D(0.0, q), FVector2D(1.0, q), FVector2D(0.0, q + 1), FVector2D(1.0, q + 1) });
		}
		if (TrackLineMeshPoints != Quads)
		{
			TArray<int32> Tris;
			Tris.Reserve(6 * Quads);
			for (int32 q = 0; q < Quads; ++q)
			{
				const int32 a = 4 * q;
				Tris.Append({ a, a + 1, a + 2, a + 1, a + 3, a + 2 });  // wound so the face looks up (one-sided materials cull it otherwise)
			}
			Mesh->CreateMeshSection(b, Verts, Tris, Normals, UVs, TArray<FColor>(), TArray<FProcMeshTangent>(), false);
		}
		else
		{
			Mesh->UpdateMeshSection(b, Verts, Normals, UVs, TArray<FColor>(), TArray<FProcMeshTangent>());
		}
	}
	if (TrackLineMeshPoints != Quads)
	{
		UE_LOG(LogOsdsLine, Verbose, TEXT("LINE strip shown: %d points drawn of %d"), Points, Quads + 1);
		TrackLineMeshPoints = Quads;
	}
}

void FOsdsDriveHud::DrawCornerCard(AOsdsHUD& Hud)
{
	if (TrackLineAt == INDEX_NONE || GetTrackHelpers() < 1 || !Canvas) return;
	const FOsdsLineCorner* C = TrackLine.NextCorner(TrackLineS);
	if (!C) return;
	const double ToBrake = TrackLine.Ahead(TrackLineS, C->BrakeS);
	const double ToApex = TrackLine.Ahead(TrackLineS, C->ApexS);
	const bool bBrakeAhead = ToBrake < ToApex;
	const double V = FMath::Max(TrackLineSpeedMps, 0.0);
	const bool bMph = Hud.GetReadout().Units == EOsdsSpeedUnits::Mph;
	const int32 Target = FMath::RoundToInt(C->ApexSpeedMps * (bMph ? 2.23694 : 3.6));
	// Distances in feet with mph (to 10 ft), else metres (to 5 m).
	auto Dist = [bMph](double M)
	{
		return bMph ? FString::Printf(TEXT("%d ft"), FMath::RoundToInt(M * 3.28084 / 10.0) * 10) : FString::Printf(TEXT("%d m"), FMath::RoundToInt(M / 5.0) * 5);
	};
	// Brake now: past the brake point and faster than the corner's speed; soon: the brake point within 1.5 s.
	const bool bBrakeNow = !bBrakeAhead && V > C->ApexSpeedMps + 1.5;
	const bool bSoon = bBrakeAhead && ToBrake < FMath::Max(V * 1.5, 20.0);
	const FString Line2 = bBrakeNow ? FString(TEXT("BRAKE"))
		: bBrakeAhead ? FString::Printf(TEXT("Brake in %s"), *Dist(ToBrake))
		: FString::Printf(TEXT("Apex in %s"), *Dist(ToApex));
	const FString Line1 = FString::Printf(TEXT("T%d"), C->Number);
	const FString Speed = FString::Printf(TEXT("%d %s"), Target, bMph ? TEXT("mph") : TEXT("km/h"));

	const float H = P(104.f), ArrowBox = P(80.f);
	const FVector2D S1 = Measure(Line1, EWeight::Black, 40.f);
	const FVector2D S2 = Measure(Line2, EWeight::Bold, 26.f);
	const FVector2D S3 = Measure(Speed, EWeight::Bold, 34.f);
	const float W = P(20.f) + ArrowBox + P(14.f) + FMath::Max(float(S1.X) + P(18.f) + float(S3.X), float(S2.X)) + P(24.f);
	const float X = (Canvas->ClipX - W) * 0.5f, Y = P(28.f);
	const FLinearColor Fill = bBrakeNow ? FLinearColor(0.75f, 0.08f, 0.06f, 0.92f) : bSoon ? FLinearColor(0.85f, 0.55f, 0.05f, 0.92f) : Glass(0.9f);
	if (bBrakeNow || bSoon) RoundRect(X, Y, W, H, P(14.f), Fill);
	else Panel(X, Y, W, H, P(14.f));
	// The arrow: how far the corner turns, as a guide sign's arrow.
	const bool bLeft = C->Direction > 0;
	const EOsdsTurn Turn = C->AngleDeg < 45.0 ? (bLeft ? EOsdsTurn::SlightLeft : EOsdsTurn::SlightRight)
		: C->AngleDeg < 120.0 ? (bLeft ? EOsdsTurn::Left : EOsdsTurn::Right)
		: (bLeft ? EOsdsTurn::SharpLeft : EOsdsTurn::SharpRight);
	TArray<TArray<FVector2D>> Arrow;
	TurnStrokes(Turn, Arrow);
	Strokes(Arrow, FVector2D(X + P(20.f), Y + (H - ArrowBox) * 0.5f), ArrowBox, White(), P(9.f));
	const float TX = X + P(20.f) + ArrowBox + P(14.f);
	TextAt(Line1, EWeight::Black, 40.f, TX, Y + P(8.f), White());
	TextAt(Speed, EWeight::Bold, 34.f, TX + S1.X + P(18.f), Y + P(8.f) + (S1.Y - S3.Y) * 0.5f, White(), 0, true);
	TextAt(Line2, EWeight::Bold, 26.f, TX, Y + H - P(12.f) - S2.Y, White(), 0, true);
}
