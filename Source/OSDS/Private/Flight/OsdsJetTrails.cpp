// Copyright OSDS contributors. All Rights Reserved.

#include "Flight/OsdsJetTrails.h"

#include "Flight/OsdsJetMaterials.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Presentation/OsdsCarMaterialLibrary.h"
#include "ProceduralMeshComponent.h"

void FOsdsJetTrail::Update(const FVector& EmitterCm, double Strength, double Now, double DeltaS)
{
	for (FPoint& Point : Points) Point.Cm.Z -= SinkCmS * DeltaS;
	int32 Old = 0;
	while (Old < Points.Num() && Now - Points[Old].Born > LifeS) ++Old;
	if (Old > 0)
	{
		Points.RemoveAt(0, Old, EAllowShrinking::No);
		if (Points.Num() > 0) Points[0].bStart = true;
	}
	if (Strength <= 0.01)
	{
		// A gap: the next point starts a new piece.
		if (Points.Num() > 0 && Points.Last().Strength > 0.0)
		{
			FPoint End = Points.Last();
			End.Cm = EmitterCm;
			End.Born = Now;
			End.Strength = 0.0;
			End.bStart = false;
			Points.Add(End);
		}
		return;
	}
	const bool bStart = Points.Num() == 0 || Points.Last().Strength <= 0.0;
	// The newest point rides with the emitter until the jet is SpacingCm past the one before it.
	if (!bStart && Points.Num() >= 2 && !Points.Last().bStart && FVector::Dist(Points[Points.Num() - 2].Cm, EmitterCm) < SpacingCm)
	{
		FPoint& Head = Points.Last();
		Head.Cm = EmitterCm;
		Head.Born = Now;
		Head.Strength = Strength;
		return;
	}
	FPoint Point;
	Point.Cm = EmitterCm;
	Point.Born = Now;
	Point.Strength = Strength;
	Point.bStart = bStart;
	Points.Add(Point);
	if (bStart)
	{
		// A second point to ride with the emitter.
		Point.bStart = false;
		Points.Add(Point);
	}
}

void FOsdsJetTrail::Shift(const FVector& OffsetCm)
{
	for (FPoint& Point : Points) Point.Cm += OffsetCm;
}

double FOsdsJetTrail::WidthAt(double AgeS, double Strength) const
{
	// Spreads like a diffusing plume: with the square root of age.
	const double T = FMath::Clamp(AgeS / FMath::Max(LifeS, 0.01), 0.0, 1.0);
	return FMath::Lerp(WidthStartCm, WidthEndCm, FMath::Sqrt(T)) * (0.35 + 0.65 * FMath::Clamp(Strength, 0.0, 1.0));
}

UOsdsJetTrails::UOsdsJetTrails()
{
	PrimaryComponentTick.bCanEverTick = false;
	// Engines (nacelle tail cones), wing tips and the tail cone, in the airframe's local cm.
	for (int32 Side = 0; Side < 2; ++Side)
	{
		const double Y = Side == 0 ? -124.0 : 124.0;
		FOsdsJetTrail& Con = Trails[ContrailLeft + Side];
		Con.Emitter = FVector(-520.0, Y, 32.0);
		Con.LifeS = 45.0;
		Con.WidthStartCm = 90.0;
		Con.WidthEndCm = 2600.0;
		Con.HiddenS = 0.35;
		Con.SpacingCm = 2500.0;
		FOsdsJetTrail& Tip = Trails[TipLeft + Side];
		Tip.Emitter = FVector(-262.0, Side == 0 ? -540.0 : 540.0, 30.0);
		Tip.LifeS = 2.2;
		Tip.WidthStartCm = 14.0;
		Tip.WidthEndCm = 70.0;
		Tip.SinkCmS = 150.0;
		Tip.SpacingCm = 600.0;
	}
	FOsdsJetTrail& Smoke = Trails[ETrail::Smoke];
	Smoke.Emitter = FVector(-610.0, 0.0, 45.0);
	Smoke.LifeS = 22.0;
	Smoke.WidthStartCm = 110.0;
	Smoke.WidthEndCm = 1300.0;
	Smoke.SinkCmS = 20.0;
	Smoke.SpacingCm = 1200.0;
	Smoke.Opacity = 0.85;
	for (int32 Side = 0; Side < 2; ++Side)
	{
		Trails[ContrailLeft + Side].Opacity = 0.9;
		Trails[TipLeft + Side].Opacity = 0.55;
	}
}

void UOsdsJetTrails::BeginPlay()
{
	Super::BeginPlay();
	Mesh = NewObject<UProceduralMeshComponent>(GetOwner(), TEXT("JetTrailsMesh"));
	Mesh->SetUsingAbsoluteLocation(true);
	Mesh->SetUsingAbsoluteRotation(true);
	Mesh->SetUsingAbsoluteScale(true);
	Mesh->SetupAttachment(GetOwner()->GetRootComponent());
	Mesh->SetWorldTransform(FTransform::Identity);
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetCastShadow(false);
	Mesh->bUseAsyncCooking = true;
	Mesh->RegisterComponent();
	if (UMaterialInterface* Soft = OsdsJetMaterials::GetVapour())
	{
		UMaterialInstanceDynamic* Material = UMaterialInstanceDynamic::Create(Soft, this);
		// The ghost fallback has no vertex alpha: a fixed thin cover.
		Material->SetVectorParameterValue(TEXT("GhostColor"), FLinearColor(0.93f, 0.94f, 0.95f, 0.4f));
		Materials.Add(Material);
	}
}

void UOsdsJetTrails::EndPlay(const EEndPlayReason::Type Reason)
{
	if (Mesh) Mesh->DestroyComponent();
	Super::EndPlay(Reason);
}

void UOsdsJetTrails::Clear()
{
	for (FOsdsJetTrail& Trail : Trails) Trail.Points.Reset();
	if (Mesh) Mesh->ClearAllMeshSections();
}

void UOsdsJetTrails::ShiftWorld(const FVector& OffsetCm)
{
	for (FOsdsJetTrail& Trail : Trails) Trail.Shift(OffsetCm);
}

int32 UOsdsJetTrails::NumPoints() const
{
	int32 N = 0;
	for (const FOsdsJetTrail& Trail : Trails) N += Trail.Points.Num();
	return N;
}

void UOsdsJetTrails::Step(const FTransform& Jet, const double Strength[Count], const FVector& CameraCm, double DeltaS)
{
	if (!Mesh) return;
	Clock += DeltaS;
	TArray<FVector> Positions, Normals;
	TArray<int32> Triangles;
	TArray<FVector2D> Uv;
	TArray<FLinearColor> Colours;
	for (int32 Index = 0; Index < Count; ++Index)
	{
		FOsdsJetTrail& Trail = Trails[Index];
		Trail.Update(Jet.TransformPosition(Trail.Emitter), Strength[Index], Clock, DeltaS);
		const TArray<FOsdsJetTrail::FPoint>& P = Trail.Points;
		double AlongCm = 0.0;
		for (int32 i = 0; i + 1 < P.Num(); ++i)
		{
			const FOsdsJetTrail::FPoint& A = P[i];
			const FOsdsJetTrail::FPoint& B = P[i + 1];
			const double Seg = FVector::Dist(A.Cm, B.Cm);
			const double V0 = AlongCm / 2000.0, V1 = (AlongCm + Seg) / 2000.0;
			AlongCm += Seg;
			if (B.bStart || (A.Strength <= 0.0 && B.Strength <= 0.0)) continue;
			const double AgeA = Clock - A.Born, AgeB = Clock - B.Born;
			if (AgeA < Trail.HiddenS) continue;
			const FVector Along = (B.Cm - A.Cm).GetSafeNormal();
			if (Along.IsNearlyZero()) continue;
			auto Side = [&](const FVector& At)
			{
				return FVector::CrossProduct(Along, (CameraCm - At).GetSafeNormal()).GetSafeNormal();
			};
			// Opacity: dense when young, thinning as it spreads; a contrail eases in from where it condenses.
			auto Alpha = [&](double Age, double S)
			{
				const double T = FMath::Clamp(Age / FMath::Max(Trail.LifeS, 0.01), 0.0, 1.0);
				const double In = Trail.HiddenS > 0.0 ? FMath::Clamp((Age - Trail.HiddenS) / 0.6, 0.0, 1.0) : FMath::Clamp(Age / 0.08, 0.0, 1.0);
				return static_cast<float>(FMath::Clamp(S, 0.0, 1.0) * In * FMath::Pow(1.0 - T, 1.6) * Trail.Opacity);
			};
			const FVector SideA = Side(A.Cm) * (0.5 * Trail.WidthAt(AgeA, FMath::Max(A.Strength, 0.3)));
			const FVector SideB = Side(B.Cm) * (0.5 * Trail.WidthAt(AgeB, FMath::Max(B.Strength, 0.3)));
			const int32 First = Positions.Num();
			Positions.Append({ A.Cm - SideA, A.Cm + SideA, B.Cm - SideB, B.Cm + SideB });
			const FVector Normal = (CameraCm - 0.5 * (A.Cm + B.Cm)).GetSafeNormal();
			Normals.Append({ Normal, Normal, Normal, Normal });
			Uv.Append({ FVector2D(0, V0), FVector2D(1, V0), FVector2D(0, V1), FVector2D(1, V1) });
			const FLinearColor Ca(Trail.Colour.R, Trail.Colour.G, Trail.Colour.B, Alpha(AgeA, A.Strength));
			const FLinearColor Cb(Trail.Colour.R, Trail.Colour.G, Trail.Colour.B, Alpha(AgeB, B.Strength));
			Colours.Append({ Ca, Ca, Cb, Cb });
			Triangles.Append({ First, First + 2, First + 1, First + 1, First + 2, First + 3 });
		}
	}
	if (Triangles.Num() == 0)
	{
		Mesh->ClearMeshSection(0);
		return;
	}
	// The material is two-sided; the vertex colours carry the opacity.
	Mesh->CreateMeshSection_LinearColor(0, Positions, Triangles, Normals, Uv, Colours, TArray<FProcMeshTangent>(), false);
	if (Materials.Num() > 0 && Materials[0]) Mesh->SetMaterial(0, Materials[0]);
}