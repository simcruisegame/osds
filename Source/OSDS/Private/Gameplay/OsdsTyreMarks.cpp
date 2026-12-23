// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsTyreMarks.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "Materials/Material.h"
#include "ProceduralMeshComponent.h"
#include "UObject/StrongObjectPtr.h"
#include "Vehicle/OsdsSurfaceKind.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleDynamics.h"
#include "Vehicle/OsdsVehicleTelemetry.h"
#include "World/OsdsWorldStreamer.h"

#include "World/OsdsHitch.h"
#if WITH_EDITOR
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionLinearInterpolate.h"
#include "Materials/MaterialExpressionVertexColor.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogOsdsTyreMarks, Log, All);

namespace
{
	// 40 pieces of 96 strips at 0.3 m or more: over a kilometre of one tyre's sliding before the oldest goes.
	constexpr int32 PieceCount = 40;
	constexpr int32 StripsPerPiece = 96;
	constexpr int32 VertsPerStrip = 8;
	constexpr double StripMinCm = 30.0;
	/** A tyre that moved farther than this between frames was placed, not driven. */
	constexpr double JumpCm = 600.0;
	/** Height over the road: clears the depth buffer without a visible step (estimate). */
	constexpr double LiftCm = 0.8;
	/** The slip angle where a road tyre's side force peaks (deg, estimate: 6 to 10). */
	constexpr double PeakSlipAngleDeg = 8.0;

	const FOsdsCarDefinition& CarOf(const AOsdsVehicle& Vehicle) { return Vehicle.GetRealCar(); }
}

double UOsdsTyreMarks::Darkness(const FOsdsWheelTelemetry& Wheel, double SpeedMps)
{
	if (!Wheel.bContact || Wheel.LoadN < 200.0) return 0.0;
	const EOsdsSurfaceKind Kind = static_cast<EOsdsSurfaceKind>(Wheel.SurfaceKind);
	if (Kind != EOsdsSurfaceKind::Asphalt && Kind != EOsdsSurfaceKind::Concrete) return 0.0;
	// A standing car's slip numbers are noise; a burnout is not (the ratio is then far past its peak).
	if (SpeedMps < 1.0 && FMath::Abs(Wheel.SlipRatio) < 0.5) return 0.0;
	const double Long = Wheel.SlipRatio / FMath::Max(Wheel.PeakSlipRatio, 0.02);
	const double Side = Wheel.SlipAngleDeg / PeakSlipAngleDeg;
	const double Slip = FMath::Sqrt(Long * Long + Side * Side);
	// Nothing until a little past the peak, full at about three times it; a lightly loaded tyre marks less.
	const double Slide = FMath::SmoothStep(1.15, 3.0, Slip);
	return Slide * FMath::Clamp(0.35 + Wheel.LoadN / 6000.0, 0.0, 1.0);
}

const TCHAR* UOsdsTyreMarks::MaterialPath()
{
	return TEXT("/Game/World/Materials/M_OsdsTyreMark.M_OsdsTyreMark");
}

UMaterialInterface* UOsdsTyreMarks::GetMaterial()
{
#if WITH_EDITOR
	// The mark multiplies the road already in the picture (1 = untouched), so it is right in sun, shade, rain
	// and at night with no lighting of its own.
	static TStrongObjectPtr<UMaterial> Cached;
	if (!Cached.IsValid())
	{
		UMaterial* Material = NewObject<UMaterial>(GetTransientPackage(), TEXT("M_OsdsTyreMarkPreview"), RF_Transient);
		Material->BlendMode = BLEND_Modulate;
		Material->SetShadingModel(MSM_Unlit);
		Material->TwoSided = true;
		auto Add = [Material](auto* Expression)
		{
			Material->GetExpressionCollection().AddExpression(Expression);
			return Expression;
		};
		auto* Colour = Add(NewObject<UMaterialExpressionVertexColor>(Material));
		auto* One = Add(NewObject<UMaterialExpressionConstant>(Material));
		One->R = 1.0f;
		auto* Rubber = Add(NewObject<UMaterialExpressionConstant>(Material));
		Rubber->R = 0.38f; // what a full mark leaves of the road's light: rubber about 0.03 on asphalt about 0.08 (estimate)
		auto* Mix = Add(NewObject<UMaterialExpressionLinearInterpolate>(Material));
		Mix->A.Connect(0, One);
		Mix->B.Connect(0, Rubber);
		Mix->Alpha.Connect(4, Colour);
		Material->GetEditorOnlyData()->EmissiveColor.Connect(0, Mix);
		Material->PostEditChange();
		Cached.Reset(Material);
	}
	return Cached.Get();
#else
	static const TStrongObjectPtr<UMaterialInterface> Material(LoadObject<UMaterialInterface>(nullptr, MaterialPath()));
	return Material.Get();
#endif
}

bool UOsdsTyreMarks::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UOsdsTyreMarks::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UOsdsTyreMarks, STATGROUP_Tickables);
}

void UOsdsTyreMarks::Deinitialize()
{
	if (AOsdsWorldStreamer* Stream = Streamer.Get()) Stream->OnRebased.Remove(RebaseHandle);
	Mesh = nullptr;
	Cars.Reset();
	Pieces.Reset();
	Super::Deinitialize();
}

bool UOsdsTyreMarks::EnsureMesh()
{
	if (Mesh) return true;
	AOsdsWorldStreamer* Stream = Streamer.Get();
	if (!Stream || !Stream->GetRootComponent()) return false;
	UMaterialInterface* Material = GetMaterial();
	if (!Material) return false;
	Mesh = NewObject<UProceduralMeshComponent>(Stream, TEXT("TyreMarks"));
	Mesh->SetUsingAbsoluteLocation(true);
	Mesh->SetUsingAbsoluteRotation(true);
	Mesh->SetUsingAbsoluteScale(true);
	Mesh->SetupAttachment(Stream->GetRootComponent());
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetCastShadow(false);
	Mesh->SetVisibleInRayTracing(false);
	Mesh->RegisterComponent();
	Mesh->SetWorldTransform(FTransform(OriginCm));
	Pieces.SetNum(PieceCount);
	return true;
}

void UOsdsTyreMarks::LayStrip(const FTrace& From, const FVector& A, const FVector& B, const FVector& Normal, double Dark)
{
	if (!EnsureMesh()) return;
	if (Pieces[Current].Strips >= StripsPerPiece)
	{
		Current = (Current + 1) % PieceCount;
		Pieces[Current].Strips = 0;
	}
	FPiece& Piece = Pieces[Current];
	const bool bNew = Piece.Positions.Num() == 0;
	const FVector Lift = Normal * LiftCm;
	if (Piece.Strips == 0)
	{
		// Unused strips wait collapsed at the first point, so the piece keeps one size and its bounds stay near.
		const int32 N = StripsPerPiece * VertsPerStrip;
		Piece.Positions.Init(From.EdgeA + Lift - OriginCm, N);
		Piece.Normals.Init(Normal, N);
		Piece.Uv.Init(FVector2D::ZeroVector, N);
		Piece.Colours.Init(FLinearColor(0.f, 0.f, 0.f, 0.f), N);
	}
	// Four points across: the tread's full width with soft shoulders.
	const int32 V = Piece.Strips * VertsPerStrip;
	static const double Across[4] = { 0.0, 0.14, 0.86, 1.0 };
	for (int32 k = 0; k < 4; ++k)
	{
		Piece.Positions[V + k] = FMath::Lerp(From.EdgeA, From.EdgeB, Across[k]) + Lift - OriginCm;
		Piece.Positions[V + 4 + k] = FMath::Lerp(A, B, Across[k]) + Lift - OriginCm;
		const float Inner = k == 1 || k == 2 ? 1.f : 0.f;
		Piece.Colours[V + k] = FLinearColor(0.f, 0.f, 0.f, Inner * static_cast<float>(From.Dark));
		Piece.Colours[V + 4 + k] = FLinearColor(0.f, 0.f, 0.f, Inner * static_cast<float>(Dark));
	}
	++Piece.Strips;
	++Laid;
	if (bNew)
	{
		TArray<int32> Triangles;
		Triangles.Reserve(StripsPerPiece * 18);
		for (int32 s = 0; s < StripsPerPiece; ++s)
		{
			for (int32 k = 0; k < 3; ++k)
			{
				const int32 F = s * VertsPerStrip + k;
				Triangles.Append({ F, F + 4, F + 1, F + 1, F + 4, F + 5 });
			}
		}
		Mesh->CreateMeshSection_LinearColor(Current, Piece.Positions, Triangles, Piece.Normals, Piece.Uv, Piece.Colours, TArray<FProcMeshTangent>(), false, false);
		Mesh->SetMaterial(Current, GetMaterial());
	}
	else
	{
		Mesh->UpdateMeshSection_LinearColor(Current, Piece.Positions, Piece.Normals, Piece.Uv, Piece.Colours, TArray<FProcMeshTangent>(), false);
	}
	if (Laid == 1) UE_LOG(LogOsdsTyreMarks, Display, TEXT("First tyre mark laid"));
}

void UOsdsTyreMarks::Tick(float DeltaTime)
{
	OSDS_HITCH_SCOPE("tick: tyre marks");
	Super::Tick(DeltaTime);
	if (!FApp::CanEverRender()) return;
	UWorld* World = GetWorld();
	SinceCarScan += DeltaTime;
	if (SinceCarScan >= 1.0)
	{
		SinceCarScan = 0.0;
		if (!Streamer.IsValid())
		{
			TActorIterator<AOsdsWorldStreamer> It(World);
			if (It)
			{
				Streamer = *It;
				RebaseHandle = It->OnRebased.AddWeakLambda(this, [this](const FVector& OffsetCm)
				{
					OriginCm += OffsetCm;
					if (Mesh) Mesh->SetWorldLocation(OriginCm);
					for (FCar& Car : Cars)
					{
						for (FTrace& T : Car.Wheels) { T.EdgeA += OffsetCm; T.EdgeB += OffsetCm; T.At += OffsetCm; }
					}
				});
			}
		}
		Cars.RemoveAllSwap([](const FCar& Car) { return !Car.Vehicle.IsValid(); });
		for (TActorIterator<AOsdsVehicle> It(World); It; ++It)
		{
			AOsdsVehicle* Vehicle = *It;
			if (!Cars.ContainsByPredicate([Vehicle](const FCar& Car) { return Car.Vehicle == Vehicle; })) Cars.AddDefaulted_GetRef().Vehicle = Vehicle;
		}
	}
	if (!Streamer.IsValid()) return;
	EnsureMesh(); // before the first mark: making the material in the middle of a drive froze it for a third of a second
	for (FCar& Car : Cars)
	{
		const AOsdsVehicle* Vehicle = Car.Vehicle.Get();
		if (!Vehicle) continue;
		const FOsdsVehicleTelemetry Telemetry = Vehicle->GetVehicleTelemetry();
		const double Speed = FMath::Abs(Telemetry.ForwardSpeedMps);
		Car.Wheels.SetNum(Telemetry.Wheels.Num());
		for (int32 w = 0; w < Telemetry.Wheels.Num(); ++w)
		{
			const FOsdsWheelTelemetry& Wheel = Telemetry.Wheels[w];
			FTrace& T = Car.Wheels[w];
			const double Dark = Darkness(Wheel, Speed);
			const double HalfCm = 50.0 * OsdsDynamics::TyreWidthM(CarOf(*Vehicle), w < 2 ? 0 : 1);
			const FVector At = Wheel.ContactPointCm;
			if ((Dark <= 0.02 && !T.bOpen) || !Wheel.bContact)
			{
				T.bOpen = T.bEdges = false;
				continue;
			}
			if (!T.bOpen)
			{
				// The first point: its edges wait until the tyre has moved and its heading over the road is known.
				T.bOpen = true;
				T.bEdges = false;
				T.At = At;
				T.Dark = 0.0;
				continue;
			}
			const FVector Move = At - T.At;
			const double Dist = Move.Size();
			if (Dist > JumpCm) { T.bOpen = T.bEdges = false; continue; }
			if (Dist < FMath::Max(StripMinCm, Speed * 1.5)) continue;
			const FVector Normal = Wheel.ContactNormal.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
			const FVector Side = FVector::CrossProduct(Normal, Move).GetSafeNormal() * HalfCm;
			if (!T.bEdges)
			{
				T.EdgeA = T.At - Side;
				T.EdgeB = T.At + Side;
				T.bEdges = true;
			}
			const FVector A = At - Side, B = At + Side;
			LayStrip(T, A, B, Normal, Dark);
			T.EdgeA = A;
			T.EdgeB = B;
			T.At = At;
			T.Dark = Dark;
			if (Dark <= 0.02) T.bOpen = T.bEdges = false;
		}
	}
}
