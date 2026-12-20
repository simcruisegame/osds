// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsFilmCamera.h"

#include "Camera/CameraTypes.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "UnrealClient.h"
#include "Vehicle/OsdsVehicle.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsFilm, Log, All);

bool FOsdsFilmCamera::IsOn()
{
	static const bool bOn = [] { FString S; return FParse::Value(FCommandLine::Get(), TEXT("OsdsFilm="), S, false); }();
	return bOn;
}

double FOsdsFilmCamera::FovFor(double DistanceM, double Share)
{
	return FMath::Clamp(FMath::RadiansToDegrees(2.0 * FMath::Atan(0.5 * 5.0 / FMath::Max(Share, 0.05) / FMath::Max(DistanceM, 1.0))), 9.0, 75.0);
}

void FOsdsFilmCamera::Read()
{
	bRead = true;
	FString List;
	FParse::Value(FCommandLine::Get(), TEXT("OsdsFilm="), List, false);
	TArray<FString> Parts;
	List.ParseIntoArray(Parts, TEXT(","));
	for (const FString& P : Parts) Angles.Add(static_cast<EAngle>(FMath::Clamp(FCString::Atoi(*P), 0, static_cast<int32>(EAngle::Count) - 1)));
	if (Angles.IsEmpty()) Angles.Add(EAngle::Trackside);
	FParse::Value(FCommandLine::Get(), TEXT("OsdsFilmCut="), CutS);
	bPack = FParse::Param(FCommandLine::Get(), TEXT("OsdsFilmPack"));
	FParse::Value(FCommandLine::Get(), TEXT("OsdsFilmFrom="), FromS);
	FParse::Value(FCommandLine::Get(), TEXT("OsdsFilmFor="), ForS);
}

void FOsdsFilmCamera::Record(double SpeedMps, double Dt)
{
	if (MovedS > 0.0 || SpeedMps > 2.0) MovedS += Dt;
	if (FromS < 0.0 || ForS <= 0.0) return;
	if (!bRecording && MovedS >= FMath::Max(FromS, 0.01))
	{
		bRecording = true;
		Shot = 0;
		ShotS = 0.0;
		bNewShot = true;
		FApp::SetUseFixedTimeStep(true);
		FApp::SetFixedDeltaTime(1.0 / 60.0);
		GIsDumpingMovie = FMath::RoundToInt32(ForS * 60.0);
		UE_LOG(LogOsdsFilm, Display, TEXT("FILM START %d frames"), GIsDumpingMovie);
	}
	else if (bRecording && GIsDumpingMovie == 0)
	{
		UE_LOG(LogOsdsFilm, Display, TEXT("FILM DONE"));
		ForS = 0.0;
		FPlatformMisc::RequestExit(false, TEXT("OsdsFilm"));
	}
}

void FOsdsFilmCamera::Update(const UWorld& World, const AActor& PlayerCar, const FTransform& PlayerBody, const FVector& PlayerVelocityMps, double Dt, double Aspect, FMinimalViewInfo& View)
{
	if (!bRead) Read();
	Record(PlayerVelocityMps.Size(), Dt);
	ShotS += Dt;
	if (ShotS >= CutS) { ShotS = 0.0; ++Shot; bNewShot = true; }
	const EAngle Angle = Angles[Shot % Angles.Num()];
	if (bPack && (bNewShot || !Star.IsValid()))
	{
		// The car with the most others close to it: 35 m, the nearer the better.
		double Best = 0.0;
		for (TActorIterator<AOsdsVehicle> It(&World); It; ++It)
		{
			double Company = 0.0;
			for (TActorIterator<AOsdsVehicle> Other(&World); Other; ++Other)
			{
				if (*Other != *It) Company += FMath::Max(0.0, 1.0 - FVector::Dist(It->GetActorLocation(), Other->GetActorLocation()) / 3500.0);
			}
			if (Company > Best) { Best = Company; Star = *It; }
		}
	}
	const AActor& Car = Star.IsValid() ? *Star.Get() : PlayerCar;
	const FTransform Body = Star.IsValid() ? Car.GetActorTransform() : PlayerBody;
	FVector VelocityMps = PlayerVelocityMps;
	if (const AOsdsVehicle* Vehicle = Cast<AOsdsVehicle>(Star.Get()))
	{
		FOsdsDriveTelemetry Telemetry;
		Vehicle->GetVehicleTelemetry(Telemetry);
		VelocityMps = Body.GetRotation().RotateVector(Telemetry.BodyVelocityMps);
	}
	const FVector At = Body.GetLocation();
	const FVector Ahead = Body.GetRotation().GetForwardVector().GetSafeNormal2D(), Right(-Ahead.Y, Ahead.X, 0.0);
	const double Speed = VelocityMps.Size();
	// Mounted on the car the camera shakes a little with speed (up to 1.2 cm; estimate by eye).
	const double T = World.GetTimeSeconds(), Shake = 1.2 * FMath::Clamp(Speed / 60.0, 0.0, 1.0);
	const FVector Rattle(0.0, Shake * FMath::PerlinNoise1D(T * 17.0), Shake * FMath::PerlinNoise1D(T * 23.0 + 40.0));
	FVector Eye, Look;
	double Fov = 60.0, Roll = 0.0;
	switch (Angle)
	{
	case EAngle::Wheel:
		Eye = Body.TransformPosition(FVector(-70.0, -165.0, 48.0) + Rattle);
		Look = Body.TransformPosition(FVector(420.0, -85.0, 45.0));
		Fov = 82.0;
		Roll = -4.0;
		break;
	case EAngle::Nose:
		Eye = Body.TransformPosition(FVector(560.0, 120.0, 52.0) + Rattle);
		Look = Body.TransformPosition(FVector(0.0, -10.0, 62.0));
		Fov = 58.0;
		Roll = 3.0;
		break;
	case EAngle::LowChase:
		Eye = Body.TransformPosition(FVector(-560.0, 130.0, 62.0) + Rattle);
		Look = Body.TransformPosition(FVector(700.0, -20.0, 95.0));
		Fov = 84.0;
		break;
	case EAngle::Helicopter:
	{
		const double A = FMath::DegreesToRadians(150.0 + 14.0 * ShotS);
		Eye = At + (Ahead * FMath::Cos(A) + Right * FMath::Sin(A)) * 2600.0 + FVector(0.0, 0.0, 1300.0);
		Look = At + Ahead * 500.0;
		Fov = 48.0;
		break;
	}
	case EAngle::FlyOver:
	{
		const double U = FMath::Clamp(ShotS / FMath::Max(CutS, 0.1), 0.0, 1.0);
		Eye = At + Ahead * FMath::Lerp(2200.0, -900.0, U) + Right * FMath::Lerp(500.0, -250.0, U) + FVector(0.0, 0.0, FMath::Lerp(160.0, 420.0, U));
		Look = At + FVector(0.0, 0.0, 70.0);
		Fov = 62.0;
		Roll = FMath::Lerp(-7.0, 7.0, U);
		break;
	}
	default:
	{
		// Beside the road where the car will be a second from now; a new stand once it is well past.
		if (bNewShot || FVector::DotProduct(Stand - At, Ahead) < -4500.0)
		{
			// In a race always the inside of the oval, on the left; a shorter lead there, so the stand is beside the curve too.
			Side = bPack ? -1.0 : (bNewShot ? Side : -Side);
			Stand = At + Ahead * (Speed * 100.0 * (bPack ? 0.5 : 1.1) + 1200.0) + Right * Side * 750.0;
			FHitResult Hit;
			FCollisionQueryParams Params(SCENE_QUERY_STAT(OsdsFilm), false, &Car);
			if (World.LineTraceSingleByChannel(Hit, Stand + FVector(0.0, 0.0, 400.0), Stand - FVector(0.0, 0.0, 1500.0), ECC_Visibility, Params)) Stand = Hit.ImpactPoint;
			Stand.Z += bPack ? 120.0 : 75.0;
			// On this side of a wall or a house: 1.2 m before whatever stands between the road and the camera.
			const FVector Road = FVector(Stand.X, Stand.Y, At.Z) - Right * Side * 750.0 + FVector(0.0, 0.0, 120.0);
			const FVector To = Stand + FVector(0.0, 0.0, 45.0);
			if (World.LineTraceSingleByObjectType(Hit, Road, To, FCollisionObjectQueryParams(ECC_WorldStatic), Params)) Stand = Hit.ImpactPoint - (To - Road).GetSafeNormal() * 120.0 - FVector(0.0, 0.0, 45.0);
		}
		Eye = Stand;
		Look = At + FVector(0.0, 0.0, 65.0);
		Fov = FovFor(FVector::Dist(Eye, Look) / 100.0, 0.42);
		break;
	}
	}
	// Never in the ground.
	{
		FHitResult Hit;
		FCollisionQueryParams Params(SCENE_QUERY_STAT(OsdsFilmGround), false, &Car);
		if (World.LineTraceSingleByChannel(Hit, Eye + FVector(0.0, 0.0, 200.0), Eye - FVector(0.0, 0.0, 300.0), ECC_Visibility, Params)) Eye.Z = FMath::Max(Eye.Z, Hit.ImpactPoint.Z + 25.0);
	}
	bNewShot = false;
	View.Location = Eye;
	View.Rotation = (Look - Eye).Rotation();
	View.Rotation.Roll = Roll;
	View.FOV = static_cast<float>(Fov);
}
