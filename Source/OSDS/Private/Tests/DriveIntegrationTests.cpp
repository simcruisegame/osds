// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Async/TaskGraphInterfaces.h"
#include "Components/BoxComponent.h"
#include "Components/SpotLightComponent.h"
#include "Engine/World.h"
#include "Environment/OsdsDaylightModel.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsEnvironmentSubsystem.h"
#include "Gameplay/OsdsVehicleControl.h"
#include "Presentation/OsdsCarPresentationComponent.h"
#include "Tests/VehicleBenchWorld.h"
#include "Tests/VehicleBenches.h"
#include "Vehicle/OsdsUnits.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldSubsystem.h"

/**
 * The streams joined up: the driving shell's interface on the real vehicle,
 * the car model's pose from the vehicle's telemetry, and the car on the
 * streamed Ocean Drive tiles.
 */
namespace OsdsDriveTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	/** Run the bench for Seconds of physics time. */
	void WaitSim(FOsdsVehicleBenchWorld& Bench, UOsdsVehicleMovementComponent* Movement, double Seconds)
	{
		const double Until = Movement->GetTelemetry().SimTimeS + Seconds;
		Bench.RunUntil([Movement, Until]()
		{
			FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
			return Movement->GetTelemetry().SimTimeS >= Until;
		}, Seconds * 4.0 + 2.0);
	}
}

using namespace OsdsDriveTest;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsDriveMappingTest, "OSDS.Drive.Mapping", OsdsDriveTest::Flags)
bool FOsdsDriveMappingTest::RunTest(const FString& Parameters)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("nb1999"), Car))
	{
		return false;
	}
	FOsdsVehicleTelemetry In;
	In.Wheels.SetNum(4);
	In.Gear = 2;
	In.bManual = true;
	In.bServiceBrake = true;
	In.SteeringAngleDeg = 5.0;
	In.BodyVelocityLocalMps = FVector(12.0, -0.5, 0.0);
	In.BodyAngularVelocityLocalRadPerSecond = FVector(0.0, 0.0, 0.3);
	for (int32 I = 0; I < 4; ++I)
	{
		FOsdsWheelTelemetry& W = In.Wheels[I];
		W.bContact = true;
		W.SteerAngleDeg = I < 2 ? 5.0 : 0.0;
		W.InclinationDeg = 2.0;
		W.SpinAngleDeg = 725.0;
		W.SlipAngleDeg = -3.0;
		W.SuspensionLengthCm = Car.StaticSuspensionLengthM * 100.0 - 1.5;
		W.AbsRelease = I == 0 ? 0.5 : 1.0;
		W.LoadN = 2500.0;
	}

	FOsdsCarVisualState Visual;
	AOsdsVehicle::ToVisualState(Car, In, Visual);
	TestTrue(TEXT("a right turn shows as a negative (rightward) model steer"), Visual.Wheels[0].SteerAngleRad < 0.f && FMath::IsNearlyEqual(Visual.Wheels[0].SteerAngleRad, -FMath::DegreesToRadians(5.f), 1e-5f));
	TestTrue(TEXT("lean to the right is negative camber on the left wheel"), Visual.Wheels[0].CamberRad < 0.f);
	TestTrue(TEXT("lean to the right is positive camber on the right wheel"), Visual.Wheels[1].CamberRad > 0.f);
	TestTrue(TEXT("spin wrapped to one turn"), FMath::IsNearlyEqual(Visual.Wheels[2].SpinAngleRad, FMath::DegreesToRadians(5.f), 1e-4f));
	TestTrue(TEXT("a strut 1.5 cm short of static ride is 1.5 cm of bump"), FMath::IsNearlyEqual(Visual.Wheels[3].SuspensionTravelCm, 1.5f, 1e-3f));
	TestTrue(TEXT("brake lamps follow the service brake"), Visual.bBrake);

	FOsdsDriveTelemetry Drive;
	AOsdsVehicle::ToDriveTelemetry(Car, In, Drive);
	TestEqual(TEXT("gear"), Drive.Gear, 2);
	TestTrue(TEXT("manual"), Drive.bManualTransmission);
	TestTrue(TEXT("body velocity in the body frame"), Drive.BodyVelocityMps.Equals(FVector(12.0, -0.5, 0.0)));
	TestTrue(TEXT("yaw rate positive turning right"), FMath::IsNearlyEqual(Drive.BodyAngularVelocityRadPerS.Z, 0.3));
	TestTrue(TEXT("rack angle in radians"), FMath::IsNearlyEqual(Drive.RackAngleRad, FMath::DegreesToRadians(5.0), 1e-9));
	TestTrue(TEXT("slip angle in radians, sign kept"), FMath::IsNearlyEqual(Drive.Wheels[0].SlipAngleRad, FMath::DegreesToRadians(-3.0), 1e-9));
	TestTrue(TEXT("ABS on the releasing wheel only"), Drive.Wheels[0].bAbsActive && !Drive.Wheels[1].bAbsActive);
	TestTrue(TEXT("rear wheels driven (the roadster)"), Drive.Wheels[2].bDriven && !Drive.Wheels[0].bDriven);
	TestTrue(TEXT("suspension travel from full droop"), FMath::IsNearlyEqual(Drive.Wheels[0].SuspensionTravelM,
		Car.MaximumSuspensionTravelM - (Car.StaticSuspensionLengthM - 0.015), 1e-6));
	TestTrue(TEXT("the tyre's plateau slip angle is known"), Drive.Wheels[0].PeakSlipAngleRad > 0.02);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsDriveShellControlTest, "OSDS.Drive.ShellControl", OsdsDriveTest::Flags)
bool FOsdsDriveShellControlTest::RunTest(const FString& Parameters)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("nb1999"), Car))
	{
		return false;
	}
	FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0, false);
	AOsdsVehicle* Vehicle = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.03), nullptr, true);
	if (!TestNotNull(TEXT("vehicle"), Vehicle))
	{
		return false;
	}
	UOsdsVehicleMovementComponent* Movement = Vehicle->GetVehicleMovement();
	IOsdsVehicleControl* Control = Cast<IOsdsVehicleControl>(Vehicle);
	if (!TestNotNull(TEXT("the vehicle is the shell's IOsdsVehicleControl"), Control))
	{
		return false;
	}

	// The driver's eye sits in the cabin: inside the body's footprint, left of centre, above the body centre.
	const FOsdsVehicleSetup Setup = Control->GetVehicleSetup();
	const FVector Extent = Vehicle->GetBody()->GetUnscaledBoxExtent();
	AddInfo(FString::Printf(TEXT("DRIVE eye %s (body half size %s)"), *Setup.DriverEyeLocalCm.ToString(), *Extent.ToString()));
	TestTrue(TEXT("eye within the body's length and width"), FMath::Abs(Setup.DriverEyeLocalCm.X) < Extent.X && FMath::Abs(Setup.DriverEyeLocalCm.Y) < Extent.Y);
	TestTrue(TEXT("left-hand drive: the eye is left of centre"), Setup.DriverEyeLocalCm.Y < -20.0);
	TestTrue(TEXT("eye above the body centre"), Setup.DriverEyeLocalCm.Z > 20.0);
	TestEqual(TEXT("car id"), Setup.CarId, FString(TEXT("nb1999")));

	WaitSim(Bench, Movement, 1.0);
	FOsdsDriveTelemetry T;
	Control->GetVehicleTelemetry(T);
	int32 Contacts = 0;
	for (const FOsdsDriveWheelTelemetry& W : T.Wheels) { Contacts += W.bContact ? 1 : 0; }
	TestEqual(TEXT("four tyres on the ground"), Contacts, 4);
	TestTrue(TEXT("parked"), FMath::Abs(T.BodyVelocityMps.X) < 0.05);

	// The shell's shaped command: throttle, then a rack angle applied as given.
	FOsdsDriverCommand Command;
	Command.Throttle = 1.f;
	for (int32 Frame = 0; Frame < 4; ++Frame)
	{
		Control->ApplyDriverCommand(Command);
		WaitSim(Bench, Movement, 1.0);
	}
	Control->GetVehicleTelemetry(T);
	AddInfo(FString::Printf(TEXT("DRIVE after 4 s of throttle through the shell interface: %.1f m/s, gear %d"), T.BodyVelocityMps.X, T.Gear));
	TestTrue(TEXT("the shell's throttle drives the car"), T.BodyVelocityMps.X > 15.0);
	TestTrue(TEXT("telemetry agrees with the vehicle's own speed"), FMath::IsNearlyEqual(T.BodyVelocityMps.X, Movement->GetTelemetry().ForwardSpeedMps, 0.2));

	Command.Throttle = 0.3f;
	Command.RackAngleRad = FMath::DegreesToRadians(1.5);
	Control->ApplyDriverCommand(Command);
	WaitSim(Bench, Movement, 1.0);
	Control->GetVehicleTelemetry(T);
	TestTrue(FString::Printf(TEXT("the rack takes the shaped angle as given (%.3f deg)"), FMath::RadiansToDegrees(T.RackAngleRad)),
		FMath::IsNearlyEqual(T.RackAngleRad, FMath::DegreesToRadians(1.5), 1e-4));
	TestTrue(TEXT("the car yaws right"), T.BodyAngularVelocityRadPerS.Z > 0.02);

	// Past the lock the rack stops at the car's parking lock.
	Command.RackAngleRad = FMath::DegreesToRadians(90.0);
	Command.Throttle = 0.f;
	Command.Brake = 1.f;
	Control->ApplyDriverCommand(Command);
	WaitSim(Bench, Movement, 0.5);
	Control->GetVehicleTelemetry(T);
	TestTrue(TEXT("rack limited to the lock"), FMath::IsNearlyEqual(FMath::RadiansToDegrees(T.RackAngleRad), Car.ParkingRackAngleDeg, 0.01));
	TestTrue(TEXT("brake lamps"), T.bServiceBrakeOn);

	// Recover: a ground pose puts the car on its wheels there.
	Command = FOsdsDriverCommand();
	Control->ApplyDriverCommand(Command);
	Control->ResetVehicle(FTransform(FRotator(0.0, 45.0, 0.0), FVector(2000.0, 0.0, 0.0)));
	WaitSim(Bench, Movement, 1.0);
	const double ExpectedZ = OsdsUnits::ToUnrealLength(Car.CollisionShapeCenterYM);
	TestTrue(FString::Printf(TEXT("reset body height %.1f cm over the ground (expected about %.1f)"), Vehicle->GetActorLocation().Z, ExpectedZ),
		FMath::Abs(Vehicle->GetActorLocation().Z - ExpectedZ) < 3.0);
	TestEqual(TEXT("reset heading"), Vehicle->GetActorRotation().Yaw, 45.0, 1.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsDriveStartTransformTest, "OSDS.Drive.StartTransform", OsdsDriveTest::Flags)
bool FOsdsDriveStartTransformTest::RunTest(const FString&)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("meridian_z"), Car))
	{
		return false;
	}
	FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 0.5, false);
	AOsdsVehicle* Vehicle = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.03), nullptr, true);
	if (!TestNotNull(TEXT("the C8 vehicle"), Vehicle))
	{
		return false;
	}

	constexpr float Yaw = 129.9f;
	const FVector Ground(9267.595, 29534.432, 1113.021);
	const FVector Lifted = Ground + FVector(0.0, 0.0, 3.0);
	const FRotator Heading(0.0, Yaw, 0.0);
	const FVector Normal = FVector::UpVector.RotateAngleAxis(18.0, Heading.Vector());
	const FTransform Banked = Vehicle->BodyTransformForGroundPose(Lifted, Yaw, Normal);
	const double CentreCm = OsdsUnits::ToUnrealLength(Car.CollisionShapeCenterYM);

	TestTrue(TEXT("the chassis stands normal to the 18-degree bank"), Banked.GetUnitAxis(EAxis::Z).Equals(Normal, 1e-6));
	TestTrue(TEXT("the horizontal bank keeps the requested heading"), Banked.GetUnitAxis(EAxis::X).Equals(Heading.Vector(), 1e-6));
	TestTrue(TEXT("banked body centre is offset above the lifted road point"),
		Banked.GetLocation().Equals(Lifted + Normal * CentreCm, 1e-6));

	const double ReachCm = OsdsUnits::ToUnrealLength(Car.MaximumSuspensionTravelM + Car.TireFreeRadiusM());
	const FVector Mount(OsdsUnits::ToUnrealLength(Car.WheelbaseM * 0.5), OsdsUnits::ToUnrealLength(-Car.FrontTrackM * 0.5),
		OsdsUnits::ToUnrealLength(Car.SuspensionMountHeightM - Car.CollisionShapeCenterYM));
	const FVector Up = Banked.GetUnitAxis(EAxis::Z);
	const double DownhillRayCm = FVector::DotProduct(Banked.TransformPosition(Mount) - Ground, Normal)
		/ FVector::DotProduct(Up, Normal);
	TestTrue(TEXT("the downhill tire can reach the bank at spawn"), DownhillRayCm > 0.0 && DownhillRayCm <= ReachCm);

	const FTransform Flat = Vehicle->BodyTransformForGroundPose(Lifted, Yaw);
	TestTrue(TEXT("flat start keeps the yaw-only rotation"), Flat.GetRotation().Equals(Heading.Quaternion(), 1e-6));
	TestTrue(TEXT("flat start keeps its original height and position"),
		Flat.GetLocation().Equals(Lifted + FVector::UpVector * CentreCm, 1e-6));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsDriveOceanDriveTest, "OSDS.Drive.OceanDrive", OsdsDriveTest::Flags)
bool FOsdsDriveOceanDriveTest::RunTest(const FString& Parameters)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("nb1999"), Car))
	{
		return false;
	}
	// A tiny bench pad at the origin; the car drives on the streamed tiles.
	FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 0.5, false);
	if (!TestTrue(TEXT("bench world"), Bench.IsValid()))
	{
		return false;
	}
	AOsdsWorldStreamer* Streamer = Bench.GetWorld()->SpawnActor<AOsdsWorldStreamer>();
	Streamer->bUseHelper = false;
	Streamer->StartAt(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat, TEXT("test"));
	const FVector Start = Streamer->GetFrame().LonLatToWorldCm(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat);
	const double Began = FPlatformTime::Seconds();
	Bench.RunUntil([&]()
	{
		FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
		FPlatformProcess::Sleep(0.002f);
		return Streamer->AreTilesReadyAround(Start, 1) || FPlatformTime::Seconds() - Began > 240.0;
	}, 1.0e6);
	AddInfo(FString::Printf(TEXT("DRIVE the 3 x 3 start ring was ready in %.1f s"), FPlatformTime::Seconds() - Began));
	if (!TestTrue(TEXT("the start tiles stream with collision"), Streamer->AreTilesReadyAround(Start, 1)))
	{
		return false;
	}

	FVector Road;
	FRotator Heading;
	if (!TestTrue(TEXT("Ocean Drive near the start"), Streamer->FindRoadPose(TEXT("Ocean Drive"), Start, 900.0, Road, Heading)))
	{
		return false;
	}
	AOsdsVehicle* Vehicle = Bench.SpawnVehicle(Car, OsdsUnits::ToSILength(FVector3d(Road)) + FVector3d(0.0, 0.0, 0.03), nullptr, true);
	if (!TestNotNull(TEXT("vehicle"), Vehicle))
	{
		return false;
	}
	UOsdsVehicleMovementComponent* Movement = Vehicle->GetVehicleMovement();
	Movement->ResetVehicle(Vehicle->BodyTransformForGroundPose(Road + FVector(0.0, 0.0, 3.0), static_cast<float>(Heading.Yaw)));
	IOsdsVehicleControl* Control = Cast<IOsdsVehicleControl>(Vehicle);

	WaitSim(Bench, Movement, 2.0);
	FOsdsVehicleTelemetry T = Movement->GetTelemetry();
	const double BodyOverRoadCm = Vehicle->GetActorLocation().Z - Road.Z;
	AddInfo(FString::Printf(TEXT("DRIVE parked on Ocean Drive: %d wheels down, body centre %.1f cm over the road (static %.1f), %.2f m/s"),
		T.WheelContactCount, BodyOverRoadCm, Car.CollisionShapeCenterYM * 100.0, T.SpeedMps));
	TestEqual(TEXT("four wheels on the streamed road"), T.WheelContactCount, 4);
	TestTrue(TEXT("resting at ride height on the road (within 4 cm)"), FMath::Abs(BodyOverRoadCm - Car.CollisionShapeCenterYM * 100.0) < 4.0);
	TestTrue(TEXT("at rest"), T.SpeedMps < 0.1);

	// Drive off along the lane through the shell's interface.
	const FVector From = Vehicle->GetActorLocation();
	const FVector Ahead = Heading.Vector();
	FOsdsDriverCommand Command;
	Command.Throttle = 0.4f;
	int32 MinContacts = 4;
	for (int32 Step = 0; Step < 25; ++Step)
	{
		Control->ApplyDriverCommand(Command);
		WaitSim(Bench, Movement, 0.2);
		MinContacts = FMath::Min(MinContacts, Movement->GetTelemetry().WheelContactCount);
	}
	T = Movement->GetTelemetry();
	const FVector Moved = Vehicle->GetActorLocation() - From;
	const double Along = FVector::DotProduct(Moved, Ahead) / 100.0;
	const double Across = FVector::CrossProduct(Ahead, Moved).Z / 100.0;
	AddInfo(FString::Printf(TEXT("DRIVE 5 s at 40 %% throttle on Ocean Drive: %.1f m along, %.2f m across, %.1f m/s, fewest wheels down %d"),
		Along, Across, T.ForwardSpeedMps, MinContacts));
	// 40 % load nets about 40 N m once friction and closed-throttle pumping are taken off (about
	// 0.1 g): this checks the car moves off along the road, not how fast.
	TestTrue(TEXT("drives forward along the lane"), Along > 10.0);
	TestTrue(TEXT("stays in its lane with the wheel straight (under 0.6 m drift)"), FMath::Abs(Across) < 0.6);
	TestTrue(TEXT("tyres stay on the road surface"), MinContacts >= 3);

	double SurfaceZ = 0.0;
	TestTrue(TEXT("still over a streamed tile"), Streamer->SurfaceHeightAt(Vehicle->GetActorLocation(), SurfaceZ));
	TestTrue(FString::Printf(TEXT("still on the surface (body %.1f cm over it)"), Vehicle->GetActorLocation().Z - SurfaceZ),
		FMath::Abs(Vehicle->GetActorLocation().Z - SurfaceZ - Car.CollisionShapeCenterYM * 100.0) < 10.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsDriveLowBeamsTest, "OSDS.Drive.LowBeams", OsdsDriveTest::Flags)
bool FOsdsDriveLowBeamsTest::RunTest(const FString& Parameters)
{
	// The exposure a driver adapts to at night: starlight alone, then the road lit by the
	// car's own low beams (0.5 cd/m2, inside the 0.4-2 cd/m2 of real lamp-lit asphalt).
	const double Dark = FOsdsDaylightModel::ReferenceEV100(-25.0, 0.1, 0.0);
	const double BeamLux = AOsdsVehicle::NightAdaptationLux;
	const double Lit = FOsdsDaylightModel::ReferenceEV100(-25.0, 0.1, BeamLux);
	const double Noon = FOsdsDaylightModel::ReferenceEV100(60.0, 0.1, 0.0);
	const double NoonLit = FOsdsDaylightModel::ReferenceEV100(60.0, 0.1, BeamLux);
	AddInfo(FString::Printf(TEXT("DRIVE night EV100 %.1f; adapted to the lamp-lit road (%.2f cd/m2, %.1f lx on grey) %.1f; noon %.2f -> %.2f"),
		Dark, AOsdsVehicle::NightAdaptationLuminanceCdM2, BeamLux, Lit, Noon, NoonLit));
	TestTrue(TEXT("a moonless night is far below the lamp-lit road"), Dark < -5.0);
	TestTrue(TEXT("adapted to a 0.4-2 cd/m2 lamp-lit road (EV100 1.7..3.7)"), Lit > 1.6 && Lit < 3.7);
	TestTrue(TEXT("lamps make no difference by day"), FMath::Abs(NoonLit - Noon) < 0.01);

	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("nb1999"), Car))
	{
		return false;
	}
	FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0, false);
	AOsdsVehicle* Vehicle = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.03), nullptr, true);
	if (!TestNotNull(TEXT("vehicle"), Vehicle) || !TestTrue(TEXT("the car model builds"), Vehicle->AttachCarModel()))
	{
		return false;
	}
	const TArray<TObjectPtr<USpotLightComponent>>& Beams = Vehicle->GetHeadLampLights();
	if (!TestEqual(TEXT("two low beams"), Beams.Num(), 2))
	{
		return false;
	}
	const FVector FrontHub = Vehicle->GetCarModel()->GetStaticHubLocation(0);
	for (int32 I = 0; I < 2; ++I)
	{
		const USpotLightComponent* Beam = Beams[I];
		const FTransform ToVehicle = Beam->GetComponentTransform().GetRelativeTransform(Vehicle->GetCarModel()->GetComponentTransform());
		const FVector At = ToVehicle.GetLocation();
		const FVector Axis = ToVehicle.GetUnitAxis(EAxis::X);
		AddInfo(FString::Printf(TEXT("DRIVE low beam %d at %s cm, axis %s"), I, *At.ToString(), *Axis.ToString()));
		TestTrue(TEXT("beam leaves ahead of the front hubs"), At.X > FrontHub.X + 40.0);
		TestTrue(TEXT("left beam on the left, right on the right"), I == 0 ? At.Y < -25.0 : At.Y > 25.0);
		TestTrue(TEXT("beam aimed forward and slightly down"), Axis.X > 0.99 && Axis.Z < 0.0 && Axis.Z > -0.05);
		TestEqual(TEXT("photometric units"), Beam->IntensityUnits, ELightUnits::Candelas);
	}
	// The lamps follow the sun unless switched on: the bench world has the
	// game's real sky, so pin its clock (Miami Beach, 11 November 2026).
	AOsdsEnvironment* Sky = nullptr;
	if (UOsdsEnvironmentSubsystem* Environments = UOsdsEnvironmentSubsystem::Get(Bench.GetWorld()))
	{
		Sky = Environments->GetEnvironment();
	}
	auto At = [&](const TCHAR* IsoUtc, bool bSwitch)
	{
		if (Sky)
		{
			FDateTime Utc;
			FDateTime::ParseIso8601(IsoUtc, Utc);
			Sky->SetPlace(25.78, -80.13);
			Sky->SetUtcTime(Utc);
		}
		Vehicle->bLampsOn = bSwitch;
		WaitSim(Bench, Vehicle->GetVehicleMovement(), 0.1);
		return Beams[0]->IsVisible() && Beams[1]->IsVisible();
	};
	TestFalse(TEXT("beams dark by day with the switch off"), At(TEXT("2026-11-11T17:00:00Z"), false));
	TestTrue(TEXT("beams lit by day with the switch on"), At(TEXT("2026-11-11T17:00:00Z"), true));
	if (Sky)
	{
		TestTrue(TEXT("beams follow the sun: lit at night with the switch off"), At(TEXT("2026-11-11T05:00:00Z"), false));
		// Nobody drives this car: it is a rival, and a field of rivals must not cast two shadows each.
		IConsoleVariable* Rivals = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Lamps.RivalBeamsM"));
		if (TestNotNull(TEXT("osds.Lamps.RivalBeamsM"), Rivals))
		{
			TestFalse(TEXT("a rival's beams cast no shadows"), Beams[0]->CastShadows);
			TestTrue(TEXT("a near rival lights the road"), AOsdsVehicle::RivalBeamsReach(119.0, 120.0, false));
			TestFalse(TEXT("a far one does not"), AOsdsVehicle::RivalBeamsReach(121.0, 120.0, false));
			TestTrue(TEXT("lit beams stay on a little further"), AOsdsVehicle::RivalBeamsReach(131.0, 120.0, true));
			TestFalse(TEXT("and then go out"), AOsdsVehicle::RivalBeamsReach(133.0, 120.0, true));
			const float Before = Rivals->GetFloat();
			Rivals->Set(0.f, ECVF_SetByCode);
			WaitSim(Bench, Vehicle->GetVehicleMovement(), 0.1);
			TestTrue(TEXT("switched off, every car's beams cast shadows as in 4.3"), Beams[0]->CastShadows && Beams[0]->IsVisible());
			Rivals->Set(Before, ECVF_SetByCode);
		}
	}
	return true;
}

#endif
