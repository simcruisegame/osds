// Copyright OSDS contributors. All Rights Reserved.

#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsEnvironmentSubsystem.h"
#include "Misc/AutomationTest.h"
#include "Presentation/OsdsCarAssets.h"
#include "Presentation/OsdsCarPresentationComponent.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsPresentationComponentTests
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter;
}

using namespace OsdsPresentationComponentTests;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCabinFillTest, "OSDS.Presentation.Component.CabinFill", Flags)
bool FOsdsCabinFillTest::RunTest(const FString&)
{
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("OsdsCabinFillTest"));
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	UOsdsEnvironmentSubsystem* Subsystem = UOsdsEnvironmentSubsystem::Get(World);
	Subsystem->OnWorldBeginPlay(*World);
	AOsdsEnvironment* Environment = Subsystem->GetEnvironment();
	AOsdsCarPresentationActor* Actor = World->SpawnActor<AOsdsCarPresentationActor>();
	if (TestNotNull(TEXT("environment"), Environment) && TestNotNull(TEXT("uninitialised presentation actor has no clock material"), Actor))
	{
		UOsdsCarPresentationComponent* Car = Actor->Presentation;
		Environment->SetPlace(25.78, -80.13);
		Environment->SetUtcTime(FDateTime(2026, 11, 12, 6, 0));
		const FVector Eye(10.0, -30.0, 108.0);
		Car->SetCabinFillLive(true, Car, Eye);
		Car->SetMirrorsLive(false);
		UPointLightComponent* Fill = Actor->FindComponentByClass<UPointLightComponent>();
		if (TestNotNull(TEXT("cabin fill works with mirrors off"), Fill))
		{
			const float Night = Fill->Intensity;
			TestTrue(TEXT("the dash glows at night: the cabin is not black"), Night >= 0.5f);
			Environment->SetUtcTime(FDateTime(2026, 11, 12, 17, 0));
			Car->TickComponent(1.1f, LEVELTICK_All, &Car->PrimaryComponentTick);
			TestTrue(TEXT("sky updates the fill on a car without a clock"), Fill->Intensity > Night + 100.f);
			Environment->SetUtcTime(FDateTime(2026, 11, 12, 6, 0));
			Environment->SetArtificialIlluminanceLux(80.0);
			Car->TickComponent(1.1f, LEVELTICK_All, &Car->PrimaryComponentTick);
			TestNearlyEqual(TEXT("headlights do not light the cabin"), Fill->Intensity, Night, 0.001f);
		}
		Car->SetCabinFillLive(false);
		TestNull(TEXT("leaving the driver's seat removes the fill"), Actor->FindComponentByClass<UPointLightComponent>());
	}
	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPresentationConventionsTest, "OSDS.Presentation.Component.Conventions", Flags)
bool FOsdsPresentationConventionsTest::RunTest(const FString& Parameters)
{
	using C = UOsdsCarPresentationComponent;
	const FVector Hub(113.3, -70.0, 29.3);

	// A left steer (positive) points the wheel's front toward -Y (left).
	FOsdsWheelVisualState Wheel;
	Wheel.SteerAngleRad = 0.3f;
	Wheel.SuspensionTravelCm = 2.5f;
	FTransform Knuckle = C::KnuckleTransform(Hub, Wheel, true);
	TestTrue(TEXT("left steer turns the wheel's front to -Y"), Knuckle.TransformVectorNoScale(FVector::ForwardVector).Y < -0.25);
	TestNearlyEqual(TEXT("steer angle kept"), FMath::Acos(Knuckle.TransformVectorNoScale(FVector::ForwardVector).X), 0.3, 1e-4);
	TestNearlyEqual(TEXT("bump raises the hub"), Knuckle.GetLocation().Z, Hub.Z + 2.5, 1e-4);

	// Positive camber leans the top of the wheel outboard on either side.
	Wheel = FOsdsWheelVisualState();
	Wheel.CamberRad = 0.05f;
	TestTrue(TEXT("left wheel camber: top leans to -Y"), C::KnuckleTransform(Hub, Wheel, true).TransformVectorNoScale(FVector::UpVector).Y < -0.04);
	TestTrue(TEXT("right wheel camber: top leans to +Y"), C::KnuckleTransform(FVector(Hub.X, -Hub.Y, Hub.Z), Wheel, false).TransformVectorNoScale(FVector::UpVector).Y > 0.04);

	// Rolling forward carries the top of the tyre forward.
	const FVector Top = C::SpinRotation(0.2f).RotateVector(FVector(0.0, 0.0, 30.0));
	TestTrue(TEXT("forward roll moves the top of the wheel forward"), Top.X > 5.0);

	// The steering wheel turns by the mean front angle times the ratio, and a
	// left turn turns its top to the driver's left.
	TestNearlyEqual(TEXT("steering wheel angle = mean road angle x ratio"), C::SteeringWheelAngleFor(0.10, 0.08, 15.0), 1.35, 1e-9);
	const FVector RimTop = C::SteeringWheelTurn(0.5).RotateVector(FVector::UpVector);
	TestTrue(TEXT("left turn carries the rim's top to the driver's left (-Y)"), RimTop.Y < -0.4);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPresentationComponentBuildTest, "OSDS.Presentation.Component.BuildsAndPoses", Flags)
bool FOsdsPresentationComponentBuildTest::RunTest(const FString& Parameters)
{
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("OsdsPresentationTest"));
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());

	AOsdsCarPresentationActor* Actor = World->SpawnActor<AOsdsCarPresentationActor>();
	UOsdsCarPresentationComponent* Car = Actor ? Actor->Presentation.Get() : nullptr;
	if (TestNotNull(TEXT("presentation actor"), Car) && TestTrue(TEXT("porsche992 builds: ") + (Car ? Car->GetLastError() : FString()), Car->InitializeForCar(TEXT("porsche992"))))
	{
		TArray<UStaticMeshComponent*> Meshes;
		Actor->GetComponents<UStaticMeshComponent>(Meshes);
		// Body, body glass, 4 wheels, 4 calipers, steering wheel.
		TestTrue(FString::Printf(TEXT("at least 11 mesh parts (%d)"), Meshes.Num()), Meshes.Num() >= 11);
		TestTrue(TEXT("steering wheel present"), Car->HasSteeringWheel());
		TestNearlyEqual(TEXT("steering ratio from the profile"), Car->GetSteeringRatio(), 15.0, 1e-9);
		// Tune car's ratio turns the cockpit wheel; the real car's stays the stock one.
		Car->SetTunedSteeringRatio(12.0);
		TestNearlyEqual(TEXT("the cockpit wheel turns at the tuned ratio"), Car->GetWheelSteeringRatio(), 12.0, 1e-9);
		TestNearlyEqual(TEXT("the stock ratio is kept"), Car->GetSteeringRatio(), 15.0, 1e-9);
		Car->SetTunedSteeringRatio(0.0);
		TestNearlyEqual(TEXT("untuned: the real ratio"), Car->GetWheelSteeringRatio(), 15.0, 1e-9);

		FOsdsCarVisualState State;
		State.Wheels[0].SteerAngleRad = 0.1f;
		State.Wheels[1].SteerAngleRad = 0.1f;
		State.Wheels[2].SpinAngleRad = 1.0f;
		State.Wheels[3].SuspensionTravelCm = 3.0f;
		State.bBrake = true;
		Car->ApplyVisualState(State);
		TestNearlyEqual(TEXT("steering wheel shows 0.1 rad x 15.0"), Car->GetSteeringWheelAngleRad(), 1.5, 1e-6);

		// The steering-wheel MESH really turns (#43): its orientation is the rest pose turned by
		// road-wheel angle x 15.0 about the column axis (the part's local X), and the column
		// itself does not move.
		UStaticMeshComponent* WheelMesh = nullptr;
		for (UStaticMeshComponent* Mesh : Meshes)
		{
			if (Mesh->GetName().StartsWith(TEXT("steering_wheel")) && !Mesh->GetName().Contains(TEXT("glass"))) { WheelMesh = Mesh; }
		}
		if (TestNotNull(TEXT("steering wheel mesh component"), WheelMesh))
		{
			const FTransform Rest = Car->GetSteeringWheelRestTransform();
			const FVector Column = Rest.GetUnitAxis(EAxis::X);
			const FQuat Turned = WheelMesh->GetRelativeRotation().Quaternion();
			const FQuat Delta = Rest.GetRotation().Inverse() * Turned;
			FVector TurnAxis;
			float TurnAngle = 0.f;
			Delta.ToAxisAndAngle(TurnAxis, TurnAngle);
			TestNearlyEqual(TEXT("the wheel mesh turns 1.5 rad (0.1 x 15.0)"), static_cast<double>(TurnAngle), 1.5, 1e-4);
			TestTrue(TEXT("the wheel mesh turns about the column axis"), FMath::Abs(FVector::DotProduct(TurnAxis, FVector::ForwardVector)) > 0.9999);
			const FVector ColumnNow = WheelMesh->GetRelativeRotation().Quaternion().RotateVector(FVector::ForwardVector);
			TestTrue(TEXT("the column axis stays put"), ColumnNow.Equals(Rest.GetRotation().RotateVector(FVector::ForwardVector), 1e-4));
			TestTrue(TEXT("the mesh stays on the column centre"), WheelMesh->GetRelativeLocation().Equals(Rest.GetLocation(), 0.01));
			TestTrue(TEXT("column axis points forward"), Column.X > 0.5);
		}

		// The wheel meshes sit on knuckles at the hubs.
		int32 OnHubs = 0;
		for (UStaticMeshComponent* Mesh : Meshes)
		{
			if (Mesh->GetName().StartsWith(TEXT("wheel_rr")) && !Mesh->GetName().Contains(TEXT("upright")))
			{
				const FVector Expected = Car->GetStaticHubLocation(3) + FVector(0, 0, 3.0);
				TestTrue(TEXT("rear-right wheel follows suspension travel"), Mesh->GetComponentLocation().Equals(Expected, 0.01));
				++OnHubs;
			}
		}
		TestEqual(TEXT("rear-right wheel mesh found"), OnHubs, 1);
		FString Error;
		const TSharedPtr<FOsdsBuiltCar> Built = OsdsCarAssets::Get(TEXT("porsche992"), Error);
		TestTrue(TEXT("big parts use Nanite in editor builds"), Built.IsValid() && (!WITH_EDITOR || Built->Body.bNanite));
	}
	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(false);
	return true;
}

/**
 * Parked cars share their materials. Two cars of one model and one paint draw every part with the same
 * material objects, so 550 parked cars cost the renderer one set of materials for each model and colour
 * (Ocean Drive, 2026-12-05: one material per surface per car took 2 ms a frame in Nanite's base pass).
 * Another paint gets its own paint material; a car without shared materials keeps its own set.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPresentationSharedMaterialsTest, "OSDS.Presentation.Component.ParkedCarsShareMaterials", Flags)
bool FOsdsPresentationSharedMaterialsTest::RunTest(const FString& Parameters)
{
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("OsdsSharedMaterialsTest"));
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());

	const FLinearColor White(0.8f, 0.8f, 0.75f), Red(0.3f, 0.01f, 0.01f);
	auto Park = [this, World](const TCHAR* Id, const FLinearColor* Paint) -> AOsdsCarPresentationActor*
	{
		AOsdsCarPresentationActor* Actor = World->SpawnActor<AOsdsCarPresentationActor>();
		if (!TestNotNull(TEXT("presentation actor"), Actor)) return nullptr;
		if (Paint) Actor->Presentation->UseSharedMaterials(*Paint);
		if (!TestTrue(FString(Id) + TEXT(" builds: ") + Actor->Presentation->GetLastError(), Actor->Presentation->InitializeForCar(Id))) return nullptr;
		Actor->Presentation->SetParked();
		return Actor;
	};
	auto MaterialsOf = [](AOsdsCarPresentationActor* Actor)
	{
		TSet<UMaterialInterface*> Set;
		TArray<UStaticMeshComponent*> Meshes;
		Actor->GetComponents<UStaticMeshComponent>(Meshes);
		for (UStaticMeshComponent* Mesh : Meshes)
		{
			for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot)
			{
				if (UMaterialInterface* Material = Mesh->GetMaterial(Slot)) Set.Add(Material);
			}
		}
		return Set;
	};
	AOsdsCarPresentationActor* A = Park(TEXT("porsche992"), &White);
	AOsdsCarPresentationActor* B = Park(TEXT("porsche992"), &White);
	AOsdsCarPresentationActor* C = Park(TEXT("porsche992"), &Red);
	AOsdsCarPresentationActor* Own = Park(TEXT("porsche992"), nullptr);
	if (A && B && C && Own)
	{
		const TSet<UMaterialInterface*> SetA = MaterialsOf(A), SetB = MaterialsOf(B), SetC = MaterialsOf(C), SetOwn = MaterialsOf(Own);
		AddInfo(FString::Printf(TEXT("porsche992 parked: %d materials a car; two white cars %d together, white and red %d, shared and own %d"),
			SetA.Num(), SetA.Union(SetB).Num(), SetA.Union(SetC).Num(), SetA.Union(SetOwn).Num()));
		TestTrue(TEXT("a car has materials"), SetA.Num() > 3);
		// All but the surfaces a car draws on itself (its dial faces): at most a tenth of them.
		const int32 OwnOfB = SetB.Difference(SetA).Num();
		TestTrue(FString::Printf(TEXT("two cars of one model and paint draw with the same materials (%d of %d are the car's own)"), OwnOfB, SetB.Num()), OwnOfB * 10 <= SetB.Num());
		// The red car against a second red car: what those two share and the white car does not have is the paint.
		AOsdsCarPresentationActor* C2 = Park(TEXT("porsche992"), &Red);
		const TSet<UMaterialInterface*> RedPaint = C2 ? SetC.Intersect(MaterialsOf(C2)).Difference(SetA) : TSet<UMaterialInterface*>();
		const int32 OnlyRed = RedPaint.Num();
		TestTrue(FString::Printf(TEXT("another paint has its own paint materials only (%d of %d differ)"), OnlyRed, SetC.Num()), OnlyRed >= 1 && OnlyRed * 4 < SetC.Num());
		for (UMaterialInterface* Material : RedPaint)
		{
			FLinearColor Base = FLinearColor::Black;
			Material->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("BaseColor")), Base);
			TestTrue(FString::Printf(TEXT("%s is red (%s)"), *Material->GetName(), *Base.ToString()), Base.Equals(Red, 0.01f));
		}
		// No lamp of a parked car is lit: nothing shared glows as a lit lamp does (a tail lamp is 300 nits, a dial's marks 250 on the car's own material).
		for (UMaterialInterface* Material : SetA.Intersect(SetB))
		{
			FLinearColor Emissive = FLinearColor::Black;
			Material->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("Emissive")), Emissive);
			TestTrue(FString::Printf(TEXT("%s is not lit (%.0f nits)"), *Material->GetName(), Emissive.A), Emissive.A < 100.f);
		}
		TestEqual(TEXT("a car without shared materials shares none"), SetA.Intersect(SetOwn).Num(), 0);
		TestFalse(TEXT("a shared car keeps its paint"), A->Presentation->SetPaintColor(Red));
		TestTrue(TEXT("a car with its own materials takes paint"), Own->Presentation->SetPaintColor(Red));
	}
	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(false);
	return true;
}

#endif
