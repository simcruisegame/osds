// Copyright OSDS contributors. All Rights Reserved.

#include "Flight/OsdsSportJetPawn.h"

#include "Components/StaticMeshComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Presentation/OsdsCarMaterialLibrary.h"
#include "World/OsdsWorldResources.h"

namespace
{
	struct FRing
	{
		double X;
		double Width;
		double Height;
		double Z = 0.0;
	};

	void Tube(FOsdsMeshData& Mesh, TConstArrayView<FRing> Rings, double OffsetY)
	{
		constexpr int32 Sides = 24;
		const int32 First = Mesh.Positions.Num();
		for (const FRing& Ring : Rings)
		{
			for (int32 Side = 0; Side < Sides; ++Side)
			{
				const double Angle = 2.0 * UE_DOUBLE_PI * Side / Sides;
				const FVector Radial(0.0, FMath::Cos(Angle), FMath::Sin(Angle));
				Mesh.Add(FVector(Ring.X, OffsetY + Ring.Width * Radial.Y, Ring.Z + Ring.Height * Radial.Z), Radial);
			}
		}
		for (int32 Ring = 0; Ring + 1 < Rings.Num(); ++Ring)
		{
			for (int32 Side = 0; Side < Sides; ++Side)
			{
				const int32 A = First + Ring * Sides + Side;
				const int32 B = First + Ring * Sides + (Side + 1) % Sides;
				Mesh.Quad(A, B, B + Sides, A + Sides, Mesh.Normals[A] + Mesh.Normals[B]);
			}
		}
	}

	void Surface(FOsdsMeshData& Mesh, const FVector& A, const FVector& B, const FVector& C, const FVector& D, const FVector& Normal)
	{
		const int32 Start = Mesh.Positions.Num();
		for (const FVector& Point : { A, B, C, D }) Mesh.Add(Point, Normal);
		Mesh.Quad(Start, Start + 1, Start + 2, Start + 3, Normal);
	}
}

void AOsdsSportJetPawn::BuildAirframe()
{
	FOsdsMeshData Shell, Accent, Canopy, Intake;
	const FRing Fuselage[] = { { -605, 1, 1, 45 }, { -515, 37, 47, 33 }, { -367, 68, 75, 10 },
		{ -220, 89, 91 }, { 200, 89, 91 }, { 345, 74, 78 }, { 450, 43, 46, -16 }, { 531, 1, 1, -23 } };
	Tube(Shell, Fuselage, 0.0);
	const FRing Glass[] = { { 34, 8, 12, 83 }, { 120, 71, 59, 77 }, { 227, 73, 57, 70 }, { 349, 9, 8, 49 } };
	Tube(Canopy, Glass, 0.0);

	for (double Side : { -1.0, 1.0 })
	{
		const FVector RootFront(153, Side * 81, -29), RootBack(-217, Side * 81, -35);
		const FVector TipFront(-168, Side * 509, 18), TipBack(-254, Side * 510, 16);
		const FVector Ridge(-56, Side * 95, 5), TipRidge(-190, Side * 509, 24);
		Surface(Shell, RootFront, TipFront, TipRidge, Ridge, FVector::UpVector);
		Surface(Shell, Ridge, TipRidge, TipBack, RootBack, FVector::UpVector);
		Surface(Shell, RootBack, TipBack, TipFront, RootFront, FVector::DownVector);
		Surface(Accent, TipFront, TipBack, FVector(-277, Side * 549, 99), FVector(-231, Side * 546, 107), FVector(0, Side, 0.15));
		Surface(Accent, TipBack, TipFront, FVector(-231, Side * 546, 107), FVector(-277, Side * 549, 99), FVector(0, -Side, -0.15));
		const FRing Nacelle[] = { { -499, 37, 39, 32 }, { -431, 59, 60, 48 }, { -266, 59, 60, 52 }, { -205, 48, 49, 53 } };
		const FRing Inlet[] = { { -251, 1, 1, 53 }, { -205, 48, 49, 53 }, { -202, 40, 40, 53 } };
		Tube(Shell, Nacelle, Side * 124);
		Tube(Intake, Inlet, Side * 124);
		const FRing Gear[] = { { -160, 1, 1, -113 }, { -152, 22, 32, -113 }, { -103, 22, 32, -113 }, { -96, 1, 1, -113 } };
		Tube(Intake, Gear, Side * 80);
		Surface(Shell, FVector(-425, 0, 235), FVector(-520, Side * 193, 249), FVector(-575, Side * 190, 246), FVector(-577, 0, 234), FVector::UpVector);
		Surface(Shell, FVector(-577, 0, 234), FVector(-575, Side * 190, 246), FVector(-520, Side * 193, 249), FVector(-425, 0, 235), FVector::DownVector);
	}
	Surface(Accent, FVector(-326, 0, 41), FVector(-425, 0, 237), FVector(-573, 0, 235), FVector(-590, 0, 41), FVector::RightVector);
	Surface(Accent, FVector(-590, 0, 41), FVector(-573, 0, 235), FVector(-425, 0, 237), FVector(-326, 0, 41), -FVector::RightVector);
	const FRing NoseGear[] = { { 261, 1, 1, -119 }, { 268, 15, 26, -119 }, { 312, 15, 26, -119 }, { 318, 1, 1, -119 } };
	Tube(Intake, NoseGear, 0.0);

	UStaticMesh* Mesh = OsdsWorldMaterials::BuildRuntimeMesh(TEXT("SportJetAirframe"), { &Shell, &Accent, &Canopy, &Intake }, true, false);
	if (!Mesh) return;
	UStaticMeshComponent* Airframe = NewObject<UStaticMeshComponent>(this, TEXT("Airframe"));
	Airframe->SetupAttachment(GetRootComponent());
	Airframe->SetStaticMesh(Mesh);
	Airframe->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	const FLinearColor Colors[] = { FLinearColor(0.79, 0.83, 0.81), FLinearColor(0.035, 0.33, 0.73),
		FLinearColor(0.016, 0.041, 0.062), FLinearColor(0.023, 0.025, 0.031) };
	if (UMaterialInterface* Master = OsdsCarMaterials::GetMaster(EOsdsCarMaster::Opaque))
	{
		for (int32 Slot = 0; Slot < UE_ARRAY_COUNT(Colors); ++Slot)
		{
			UMaterialInstanceDynamic* Material = UMaterialInstanceDynamic::Create(Master, Airframe);
			Material->SetVectorParameterValue(TEXT("BaseColor"), Colors[Slot]);
			Material->SetVectorParameterValue(TEXT("Surface"), FLinearColor(0.f, Slot == 2 ? 0.14f : 0.38f, 1.f, 0.f));
			Material->SetVectorParameterValue(TEXT("TextureFlags"), FLinearColor::Transparent);
			Airframe->SetMaterial(Slot, Material);
		}
	}
	Airframe->RegisterComponent();
}
