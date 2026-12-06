// Copyright OSDS contributors. All Rights Reserved.

// The start box at a race track: the painted bay behind the start/finish line, its marker over the
// road, and the stop in it that opens the track menu (the rule is FOsdsStartBox).

#include "Gameplay/OsdsDriveHud.h"

#include "Camera/PlayerCameraManager.h"
#include "Engine/Canvas.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Gameplay/OsdsGameMode.h"
#include "Gameplay/OsdsHUD.h"
#include "Gameplay/OsdsPlayerController.h"
#include "Gameplay/OsdsRaceSubsystem.h"
#include "Gameplay/OsdsSpeedUnits.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "ProceduralMeshComponent.h"
#include "World/OsdsTracks.h"
#include "World/OsdsWorldResources.h"
#include "World/OsdsWorldStreamer.h"

using namespace OsdsTheme;

DEFINE_LOG_CATEGORY_STATIC(LogOsdsStartBox, Log, All);

static TAutoConsoleVariable<int32> CVarStartBox(
	TEXT("osds.Track.StartBox"), 1,
	TEXT("1: a start box is painted behind the start/finish line of a race track; a stop in it opens the track menu (hot lap or race). 0: none."));

static TAutoConsoleVariable<float> CVarStartBoxAt(
	TEXT("osds.Track.StartBoxAtM"), 0.f,
	TEXT("Test drives (-OsdsStartBoxAt=N): not 0 puts the start box's centre this many metres past the line (negative: behind it) instead of 60 m behind it."));

namespace
{
	/** The paint is laid when the car is within this of the box (m), and the marker shows from this far. */
	constexpr double BoxLayWithinM = 400.0;
	constexpr double BoxMarkerFromM = 400.0;
	/** Nearer than this the marker goes (the paint itself is in view, m). */
	constexpr double BoxMarkerUntilM = 14.0;
	/** The marker floats this high over the box (cm). */
	constexpr double BoxMarkerHighCm = 260.0;
	/** Painted line width (m) and the paint's height over the road (cm), as the racing line's. */
	constexpr double BoxLineM = 0.25;
	constexpr double BoxLiftCm = 3.0;
	/** The chequered band across the front of the box: square size (m) and rows. */
	constexpr double BoxSquareM = 0.5;
	constexpr int32 BoxSquareRows = 2;

	/** White road paint (line paint albedo about 0.6, linear). */
	FLinearColor BoxPaint() { return FLinearColor(0.6f, 0.6f, 0.6f, 1.f); }
}

void FOsdsDriveHud::UpdateStartBox(AOsdsHUD& Hud, float DeltaS)
{
	StartBoxDistM = -1.0;
	bInStartBox = false;
	UWorld* World = Hud.GetWorld();
	const AOsdsGameMode* Mode = World ? World->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	const AOsdsWorldStreamer* Stream = Mode ? Mode->GetStreamer() : nullptr;
	const APawn* Car = Hud.GetOwningPawn();
	UProceduralMeshComponent* Mesh = StartBoxMesh.Get();
	if (CVarStartBox.GetValueOnGameThread() == 0 || !LapTimer.HasGate() || !Stream || !Car || !Stream->GetFrame().IsValid())
	{
		if (Mesh) Mesh->SetVisibility(false);
		StartBoxKey.Reset();
		return;
	}
	const FOsdsWorldFrame& Frame = Stream->GetFrame();
	const FOsdsLapGate& Gate = LapTimer.GetGate();

	static bool bParsed = false;
	if (!bParsed)
	{
		bParsed = true;
		float At = 0.f;
		if (FParse::Value(FCommandLine::Get(), TEXT("-OsdsStartBoxAt="), At)) CVarStartBoxAt->Set(At, ECVF_SetByCommandline);
	}
	const double TestAt = CVarStartBoxAt.GetValueOnGameThread();
	const double CentreAlong = FMath::Abs(TestAt) > 0.01 ? TestAt : -FOsdsStartBox::BehindLineM;
	const FString Key = FString::Printf(TEXT("%s|%.1f"), *Gate.TrackId, CentreAlong);
	if (Key != StartBoxKey)
	{
		StartBoxKey = Key;
		// The box's own frame: positions the rule gets are metres along and across from the box's centre.
		StartBox.Set(2.0 * Gate.HalfWidthM, 0.0);
		// Where the box is: this far round the track's course from the line (a start straight is seldom straight:
		// Laguna Seca's bends 12 m in 90 m), or along the line's bearing for a track with no course in its data.
		const double B = FMath::DegreesToRadians(Gate.BearingDeg);
		StartBoxDir = FVector2d(FMath::Sin(B), FMath::Cos(B));
		StartBoxCentreM = StartBoxDir * CentreAlong;
		const FOsdsTrack* Track = OsdsTracks::All().FindByPredicate([&Gate](const FOsdsTrack& T) { return T.Id == Gate.TrackId; });
		if (Track && Track->CourseLonLat.Num() >= 8)
		{
			TArray<FVector2d> Course;
			for (const FVector2d& LL : Track->CourseLonLat) Course.Add(LapTimer.ToLocal(LL.X, LL.Y));
			if (Course.Num() > 1 && Course.Last().Equals(Course[0], 0.01)) Course.Pop();
			const int32 N = Course.Num();
			int32 Near = 0;
			for (int32 i = 1; i < N; ++i) if (Course[i].SizeSquared() < Course[Near].SizeSquared()) Near = i;
			// The way round: the course's own order, or against it when it runs against the racing direction.
			const int32 Way = FVector2d::DotProduct(Course[(Near + 1) % N] - Course[Near], StartBoxDir) >= 0.0 ? 1 : -1;
			const int32 Step = CentreAlong >= 0.0 ? Way : -Way;
			// From the line itself (the nearest course point is up to a point's spacing off it).
			double Left = FMath::Abs(CentreAlong) + (CentreAlong >= 0.0 ? -1.0 : 1.0) * FVector2d::DotProduct(Course[Near], StartBoxDir);
			int32 i = Near;
			for (int32 Guard = 0; Guard < N; ++Guard)
			{
				const int32 j = ((i + Step) % N + N) % N;
				const double Seg = FVector2d::Distance(Course[i], Course[j]);
				if (Seg > Left || Guard == N - 1)
				{
					const FVector2d Along = (Course[j] - Course[i]).GetSafeNormal();
					StartBoxCentreM = Course[i] + Along * FMath::Max(Left, 0.0);
					StartBoxDir = Step == Way ? Along : -Along;
					break;
				}
				Left -= Seg;
				i = j;
			}
		}
		bStartBoxLaid = false;
		StartBoxTriedAt = -100.0;
		if (Mesh) Mesh->SetVisibility(false);
	}

	// The line's frame: metres east and north of the line's centre; Dir the racing direction, Right its right.
	const FVector2d Dir = StartBoxDir, Right(StartBoxDir.Y, -StartBoxDir.X);
	const FVector CarCm = Car->GetActorLocation();
	double Lon = 0.0, Lat = 0.0;
	Frame.WorldCmToLonLat(CarCm, Lon, Lat);
	const FVector2d P = LapTimer.ToLocal(Lon, Lat);
	const FVector2d CentreM = StartBoxCentreM;
	const double Along = FVector2d::DotProduct(P - CentreM, Dir), Across = FVector2d::DotProduct(P - CentreM, Right);
	StartBoxDistM = FVector2d::Distance(P, CentreM);
	const FVector2d CentreLL = LapTimer.ToLonLat(CentreM);
	const FVector CentreCm = Frame.LonLatToWorldCm(CentreLL.X, CentreLL.Y, 0.0);

	if (bStartBoxLaid)
	{
		// The world origin moved (a rebase): the paint moves with it, in the plane.
		const FVector Shift(CentreCm.X - StartBoxCentreCm.X, CentreCm.Y - StartBoxCentreCm.Y, 0.0);
		if (Shift.SizeSquared() > 1.0)
		{
			if (AActor* Holder = StartBoxActor.Get()) Holder->AddActorWorldOffset(Shift);
			StartBoxCentreCm.X = CentreCm.X;
			StartBoxCentreCm.Y = CentreCm.Y;
		}
	}
	else if (StartBoxDistM < BoxLayWithinM && Clock - StartBoxTriedAt >= 0.5)
	{
		StartBoxTriedAt = Clock;
		LayStartBox(Hud, CentreM, Dir, Right);
	}
	if (!bStartBoxLaid) StartBoxCentreCm = FVector(CentreCm.X, CentreCm.Y, CarCm.Z);

	// The rule: a stop in the box opens the track menu. Not on the test pad, with a menu open, or in a race.
	AOsdsPlayerController* Driver = Cast<AOsdsPlayerController>(Hud.PlayerOwner);
	const UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(World);
	const bool bBlocked = !Driver || Driver->IsOverlayOpen() || (Race && Race->IsOn());
	const double Speed = Car->GetVelocity().Size() / 100.0;
	if (StartBox.Update(Along, Across, Speed, DeltaS, bBlocked))
	{
		UE_LOG(LogOsdsStartBox, Display, TEXT("START BOX %s: the car stopped in the box (%.1f m along, %.1f m across): the track menu opens"), *Gate.TrackId, Along, Across);
		Driver->OpenTrackStart();
		return;
	}
	bInStartBox = !bBlocked && StartBox.IsArmed() && StartBox.IsInside(Along, Across);
	// A stop near the box that is not in it, once a stop: where the car is (a driver who missed the box, a test).
	const bool bStoppedNear = Speed < FOsdsStartBox::StopSpeedMps && StartBoxDistM < 40.0 && !StartBox.IsInside(Along, Across);
	if (bStoppedNear && !bStartBoxMissLogged)
	{
		UE_LOG(LogOsdsStartBox, Display, TEXT("START BOX %s: the car stopped near the box and not in it: %.1f m along from its centre (box %.1f each way), %.1f m across (box %.1f each side)"),
			*Gate.TrackId, Along, FOsdsStartBox::HalfLengthM, Across, StartBox.GetHalfWidthM());
	}
	bStartBoxMissLogged = bStoppedNear;
}

void FOsdsDriveHud::LayStartBox(AOsdsHUD& Hud, const FVector2d& CentreM, const FVector2d& Dir, const FVector2d& Right)
{
	UWorld* World = Hud.GetWorld();
	const AOsdsGameMode* Mode = World ? World->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	const AOsdsWorldStreamer* Stream = Mode ? Mode->GetStreamer() : nullptr;
	const APawn* Car = Hud.GetOwningPawn();
	UOsdsWorldResources* Resources = Stream ? Stream->GetResources() : nullptr;
	if (!Stream || !Car || !Resources) return;
	const FOsdsWorldFrame& Frame = Stream->GetFrame();
	const FVector2d CentreLL = LapTimer.ToLonLat(CentreM);
	const FVector Origin = Frame.LonLatToWorldCm(CentreLL.X, CentreLL.Y, 0.0);

	// The ground only (the world's static geometry), from a little over the height last found: the first
	// from over the car, each next from over the one before it (the track climbs, falls and banks).
	FCollisionQueryParams Query(SCENE_QUERY_STAT(OsdsStartBox), false, Car);
	const FCollisionObjectQueryParams Ground(ECC_WorldStatic);
	double Z = Car->GetActorLocation().Z;
	bool bGround = true;
	auto At = [&](double A, double C)
	{
		const FVector2d LL = LapTimer.ToLonLat(CentreM + Dir * A + Right * C);
		FVector W = Frame.LonLatToWorldCm(LL.X, LL.Y, 0.0);
		FHitResult Hit;
		if (World->LineTraceSingleByObjectType(Hit, FVector(W.X, W.Y, Z + 600.0), FVector(W.X, W.Y, Z - 4000.0), Ground, Query))
		{
			Z = Hit.ImpactPoint.Z;
		}
		else
		{
			bGround = false;
		}
		W.Z = Z + BoxLiftCm;
		return W - FVector(Origin.X, Origin.Y, 0.0);
	};

	TArray<FVector> Verts, Normals;
	TArray<FVector2D> UVs;
	TArray<int32> Tris;
	// A painted rectangle (box metres: A along, C across), in cells of a metre at most so it lies on the road.
	// Both faces: the paint shows whichever way the material culls.
	auto Rect = [&](double A0, double A1, double C0, double C1)
	{
		const int32 NA = FMath::Max(1, FMath::CeilToInt(A1 - A0)), NC = FMath::Max(1, FMath::CeilToInt(C1 - C0));
		for (int32 i = 0; i < NA; ++i)
		{
			for (int32 j = 0; j < NC; ++j)
			{
				const double a0 = FMath::Lerp(A0, A1, double(i) / NA), a1 = FMath::Lerp(A0, A1, double(i + 1) / NA);
				const double c0 = FMath::Lerp(C0, C1, double(j) / NC), c1 = FMath::Lerp(C0, C1, double(j + 1) / NC);
				const int32 V = Verts.Num();
				Verts.Append({ At(a0, c0), At(a0, c1), At(a1, c0), At(a1, c1) });
				Normals.Append({ FVector::UpVector, FVector::UpVector, FVector::UpVector, FVector::UpVector });
				UVs.Append({ FVector2D(0, 0), FVector2D(1, 0), FVector2D(0, 1), FVector2D(1, 1) });
				Tris.Append({ V, V + 1, V + 2, V + 1, V + 3, V + 2, V, V + 2, V + 1, V + 1, V + 2, V + 3 });
			}
		}
	};
	const double HL = FOsdsStartBox::HalfLengthM, HW = StartBox.GetHalfWidthM();
	// The outline.
	Rect(-HL, HL, -HW, -HW + BoxLineM);
	Rect(-HL, HL, HW - BoxLineM, HW);
	Rect(-HL, -HL + BoxLineM, -HW + BoxLineM, HW - BoxLineM);
	Rect(HL - BoxLineM, HL, -HW + BoxLineM, HW - BoxLineM);
	// The chequered band inside the front edge: the box is where a start is made.
	const int32 Columns = FMath::FloorToInt((2.0 * HW - 2.0 * BoxLineM) / BoxSquareM);
	const double Left = -0.5 * Columns * BoxSquareM, Front = HL - BoxLineM;
	for (int32 r = 0; r < BoxSquareRows; ++r)
	{
		for (int32 c = 0; c < Columns; ++c)
		{
			if ((r + c) % 2 != 0) continue;
			Rect(Front - (r + 1) * BoxSquareM, Front - r * BoxSquareM, Left + c * BoxSquareM, Left + (c + 1) * BoxSquareM);
		}
	}
	if (!bGround) return;  // a tile under the box is still building: tried again in half a second

	UProceduralMeshComponent* Mesh = StartBoxMesh.Get();
	if (!Mesh)
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Params.ObjectFlags |= RF_Transient;
		AActor* Holder = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
		if (!Holder) return;
		Mesh = NewObject<UProceduralMeshComponent>(Holder, TEXT("StartBox"));
		Mesh->SetMobility(EComponentMobility::Movable);
		Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Mesh->SetCastShadow(false);
		Holder->SetRootComponent(Mesh);
		Mesh->RegisterComponent();
		if (UMaterialInterface* Base = LinePaintBase(Mesh, Resources))
		{
			UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(Base, Mesh);
			M->SetVectorParameterValue(TEXT("Colour"), BoxPaint());
			Mesh->SetMaterial(0, M);
		}
		StartBoxActor = Holder;
		StartBoxMesh = Mesh;
	}
	if (AActor* Holder = StartBoxActor.Get()) Holder->SetActorLocation(FVector(Origin.X, Origin.Y, 0.0));
	Mesh->ClearAllMeshSections();
	Mesh->CreateMeshSection(0, Verts, Tris, Normals, UVs, TArray<FColor>(), TArray<FProcMeshTangent>(), false);
	Mesh->SetVisibility(true);
	bStartBoxLaid = true;
	StartBoxCentreCm = FVector(Origin.X, Origin.Y, Z);
	UE_LOG(LogOsdsStartBox, Display, TEXT("START BOX %s: laid %.0f m %s the line, %.1f m wide and %.0f m long (%d quads), ground at %.1f m"),
		*LapTimer.GetGate().TrackId, CentreM.Size(), FVector2d::DotProduct(CentreM, Dir) < 0.0 ? TEXT("behind") : TEXT("past"),
		2.0 * HW, 2.0 * HL, Verts.Num() / 4, Z / 100.0);
}

void FOsdsDriveHud::DrawStartBox(AOsdsHUD& Hud)
{
	if (StartBoxDistM < 0.0 || !Canvas) return;
	const AOsdsPlayerController* Driver = Cast<AOsdsPlayerController>(Hud.PlayerOwner);
	if (Driver && Driver->IsOverlayOpen()) return;
	const UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(Hud.GetWorld());
	if (Race && Race->IsOn()) return;

	// In the box and still rolling: what a stop does.
	if (bInStartBox)
	{
		const FString Text = TEXT("Stop here for the track menu");
		const FVector2D Size = Measure(Text, EWeight::Bold, 28.f);
		const float W = Size.X + P(44.f), H = P(56.f);
		const float X = (Canvas->ClipX - W) * 0.5f, Y = Canvas->ClipY * 0.62f;
		RoundRect(X, Y, W, H, P(14.f), Glass(0.9f));
		TextAt(Text, EWeight::Bold, 28.f, X + P(22.f), Y + (H - Size.Y) * 0.5f, White(), 0, false, false);
		return;
	}
	if (StartBoxDistM > BoxMarkerFromM || StartBoxDistM < BoxMarkerUntilM) return;

	// The marker over the box: a label with the distance, where the box is on the screen.
	const APlayerCameraManager* Camera = Hud.PlayerOwner ? Hud.PlayerOwner->PlayerCameraManager : nullptr;
	if (!Camera) return;
	const FVector Over = StartBoxCentreCm + FVector(0.0, 0.0, BoxMarkerHighCm);
	if (FVector::DotProduct(Over - Camera->GetCameraLocation(), Camera->GetCameraRotation().Vector()) < 200.0) return;  // behind the driver
	const FVector Screen = Canvas->Project(Over, false);
	if (Screen.X < P(60.f) || Screen.X > Canvas->ClipX - P(60.f) || Screen.Y < P(40.f) || Screen.Y > Canvas->ClipY - P(40.f)) return;
	const bool bMph = Hud.GetReadout().Units == EOsdsSpeedUnits::Mph;
	const FString Dist = bMph ? FString::Printf(TEXT("%d ft"), FMath::RoundToInt(StartBoxDistM * 3.28084 / 10.0) * 10)
		: FString::Printf(TEXT("%d m"), FMath::RoundToInt(StartBoxDistM / 5.0) * 5);
	const FString Title = TEXT("START BOX");
	const FVector2D S1 = Measure(Title, EWeight::Black, 22.f), S2 = Measure(Dist, EWeight::Bold, 22.f);
	const float W = S1.X + P(12.f) + S2.X + P(32.f), H = P(42.f);
	const float X = Screen.X - W * 0.5f, Y = Screen.Y - H - P(14.f);
	RoundRect(X, Y, W, H, P(10.f), Glass(0.9f));
	TextAt(Title, EWeight::Black, 22.f, X + P(16.f), Y + (H - S1.Y) * 0.5f, White(), 0, false, false);
	TextAt(Dist, EWeight::Bold, 22.f, X + P(16.f) + S1.X + P(12.f), Y + (H - S2.Y) * 0.5f, Amber(), 0, true, false);
	// The pointer down to the box.
	Quad(FVector2D(Screen.X - P(9.f), Y + H - P(1.f)), FVector2D(Screen.X + P(9.f), Y + H - P(1.f)), FVector2D(Screen.X, Y + H + P(12.f)), FVector2D(Screen.X, Y + H + P(12.f)), Glass(0.9f));
}
