// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsFilmCamera.h"

#include "Environment/OsdsPerfSampler.h"
#include "Camera/CameraTypes.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "Gameplay/OsdsCameraModels.h"
#include "Gameplay/OsdsDriveTest.h"
#include "HAL/IConsoleManager.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "RenderingThread.h"
#include "RHICommandList.h"
#include "UnrealClient.h"
#include "Vehicle/OsdsVehicle.h"
#include "World/OsdsWorldStreamer.h"

static TAutoConsoleVariable<int32> CVarFilmOnLand(TEXT("osds.Film.OnLand"), 1,
	TEXT("1: a film camera beside the road stands on the land, however high the bank; 0: only a probe from 2 m above it, which stays inside a higher one."));

DEFINE_LOG_CATEGORY_STATIC(LogOsdsFilm, Log, All);

static double GFilmClockS = -1.0e6;
// Pictures still to take, pictures taken, and the picture's size: the first real back buffer's (zero until then).
static int32 GFilmFramesLeft = 0;
static int32 GFilmFrames = 0;
static FIntPoint GFilmSize = FIntPoint::ZeroValue;
static bool GFilmHeld = false;
// Real seconds since the last picture (each frame counts for a second at most: a long hitch is not a hold), and the clock at the last look.
static double GFilmWaitS = 0.0;
static double GFilmLookedAtS = 0.0;
static constexpr double FilmMaxWaitS = 15.0;  // estimate: time to bring a minimized window back; the lock on the graphics card is not held for longer
static FDelegateHandle GFilmGrab;

FIntRect FOsdsFilmCamera::GrabRect(const FIntPoint& Shot, const FIntPoint& Texture)
{
	if (Texture.X <= 8 || Texture.Y <= 8) return FIntRect();
	FIntPoint Size = Texture;
	if (Shot.X > 0 && Shot.Y > 0)
	{
		// As much as fits in the shot's shape: scaled to the shot's size, nothing is stretched.
		const double Scale = FMath::Min(static_cast<double>(Texture.X) / Shot.X, static_cast<double>(Texture.Y) / Shot.Y);
		Size.X = FMath::Clamp(FMath::RoundToInt32(Shot.X * Scale), 1, Texture.X);
		Size.Y = FMath::Clamp(FMath::RoundToInt32(Shot.Y * Scale), 1, Texture.Y);
	}
	const FIntPoint Min = (Texture - Size) / 2;
	return FIntRect(Min, Min + Size);
}

/**
 * One picture of the frame just drawn. The engine's own movie dump (GIsDumpingMovie) copies the size the game thread
 * thinks the window has; the window can already be smaller on the render thread, and the copy then runs past the back
 * buffer (D3D12 CopyBox assert, 2026-12-21: 1408x858 against 1920x1080). Here the size is read from the texture itself,
 * on the render thread, in the command that copies it; a window of another size is scaled to the shot's.
 */
static void GrabFilmFrame(FViewport* Viewport)
{
	if (GFilmFramesLeft <= 0 || !Viewport || !GEngine || !GEngine->GameViewport || Viewport != GEngine->GameViewport->Viewport) return;
	TArray<FColor> Pixels;
	FIntPoint Real = FIntPoint::ZeroValue;
	FIntRect Rect;
	ENQUEUE_RENDER_COMMAND(OsdsFilmGrab)([Viewport, &Pixels, &Real, &Rect, Shot = GFilmSize](FRHICommandListImmediate& RHICmdList)
	{
		FRHITexture* Texture = Viewport->GetShaderResourceTexture();
		if (!Texture) return;
		Real = Texture->GetDesc().Extent;
		Rect = FOsdsFilmCamera::GrabRect(Shot, Real);
		if (!Rect.IsEmpty()) RHICmdList.ReadSurfaceData(Texture, Rect, Pixels, FReadSurfaceDataFlags());
	});
	FlushRenderingCommands();
	const bool bGot = !Rect.IsEmpty() && Pixels.Num() == Rect.Area();
	if (bGot == GFilmHeld)
	{
		GFilmHeld = !bGot;
		if (bGot)
		{
			UE_LOG(LogOsdsFilm, Display, TEXT("FILM RESUMED: %d frames"), GFilmFramesLeft);
		}
		else
		{
			UE_LOG(LogOsdsFilm, Warning, TEXT("FILM HELD: the back buffer is %dx%d (minimized?); %d frames wait"), Real.X, Real.Y, GFilmFramesLeft);
		}
	}
	if (!bGot) return;
	GFilmWaitS = 0.0;
	if (GFilmSize == FIntPoint::ZeroValue)
	{
		GFilmSize = Rect.Size();
		UE_LOG(LogOsdsFilm, Display, TEXT("FILM SIZE %dx%d"), GFilmSize.X, GFilmSize.Y);
	}
	for (FColor& Pixel : Pixels) Pixel.A = 255;
	FImageView Picture(Pixels.GetData(), Rect.Width(), Rect.Height());
	FImage Scaled;
	if (Rect.Size() != GFilmSize)
	{
		FImageCore::ResizeImageAllocDest(Picture, Scaled, GFilmSize.X, GFilmSize.Y);
		Picture = Scaled;
	}
	const FString File = FPaths::Combine(FPaths::ScreenShotDir(), FString::Printf(TEXT("MovieFrame%05d.png"), GFilmFrames));
	if (!FImageUtils::SaveImageByExtension(*File, Picture)) UE_LOG(LogOsdsFilm, Error, TEXT("FILM picture not written: %s"), *File);
	++GFilmFrames;
	--GFilmFramesLeft;
}

double FOsdsFilmCamera::ClockS() { return GFilmClockS; }

bool FOsdsFilmCamera::IsOn()
{
	static const bool bOn = [] { FString S; return FParse::Value(FCommandLine::Get(), TEXT("OsdsFilm="), S, false); }();
	return bOn;
}

bool FOsdsFilmCamera::IsPlayerView()
{
	static const bool bOn = IsOn() && FParse::Param(FCommandLine::Get(), TEXT("OsdsFilmPlayer"));
	return bOn;
}

int32 FOsdsFilmCamera::UpdatePlayerView(double SpeedMps, double Dt)
{
	if (!bRead) Read();
	Record(SpeedMps, Dt);
	ShotS += Dt;
	if (ShotS >= CutS) { ShotS = 0.0; ++Shot; }
	return Views[Shot % Views.Num()];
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
	for (const FString& P : Parts)
	{
		Views.Add(FCString::Atoi(*P));
		Angles.Add(static_cast<EAngle>(FMath::Clamp(Views.Last(), 0, static_cast<int32>(EAngle::Count) - 1)));
	}
	if (Angles.IsEmpty()) { Angles.Add(EAngle::Trackside); Views.Add(0); }
	FParse::Value(FCommandLine::Get(), TEXT("OsdsFilmCut="), CutS);
	bStill = FParse::Param(FCommandLine::Get(), TEXT("OsdsFilmStill"));
	bPack = FParse::Param(FCommandLine::Get(), TEXT("OsdsFilmPack"));
	FParse::Value(FCommandLine::Get(), TEXT("OsdsFilmFrom="), FromS);
	FParse::Value(FCommandLine::Get(), TEXT("OsdsFilmFor="), ForS);
}

void FOsdsFilmCamera::Record(double SpeedMps, double Dt, bool bReady)
{
	if (MovedS > 0.0 || (bStill ? bReady : SpeedMps > 2.0)) MovedS += Dt;
	// The even step from the first move on, not only while recording: on a slow machine the robot drivers would
	// otherwise steer at a dozen frames a second up to the shot (-OsdsFilmRealTime keeps the real clock).
	if (MovedS > 0.0 && ForS > 0.0 && !bRecording && !FApp::UseFixedTimeStep() && !FParse::Param(FCommandLine::Get(), TEXT("OsdsFilmRealTime")))
	{
		FApp::SetUseFixedTimeStep(true);
		FApp::SetFixedDeltaTime(1.0 / 60.0);
	}
	if (FromS >= 0.0 && MovedS > 0.0) GFilmClockS = MovedS - FromS;
	if (FromS < 0.0 || ForS <= 0.0) return;
	if (!bRecording && MovedS >= FMath::Max(FromS, 0.01))
	{
		bRecording = true;
		Shot = 0;
		ShotS = 0.0;
		bNewShot = true;
		FApp::SetUseFixedTimeStep(true);
		FApp::SetFixedDeltaTime(1.0 / 60.0);
		GFilmFramesLeft = FMath::RoundToInt32(ForS * 60.0);
		GFilmFrames = 0;
		GFilmHeld = false;
		GFilmSize = FIntPoint::ZeroValue;
		GFilmWaitS = 0.0;
		GFilmLookedAtS = FPlatformTime::Seconds();
		GAreScreenMessagesEnabled = false;
		GFilmGrab = UGameViewportClient::OnViewportRendered().AddStatic(&GrabFilmFrame);
		UE_LOG(LogOsdsFilm, Display, TEXT("FILM START %d frames"), GFilmFramesLeft);
		// -OsdsFilmPerf: the GPU's time over the shot itself (an OsdsPerf line), for an A/B of what is in view.
		if (FParse::Param(FCommandLine::Get(), TEXT("OsdsFilmPerf"))) FOsdsPerfSampler::Start(TEXT("film"), static_cast<float>(FMath::Max(ForS - 0.2, 0.5)));
	}
	else if (bRecording)
	{
		// Counted here, not where the picture is taken: a minimized window may draw nothing at all.
		const double NowS = FPlatformTime::Seconds();
		GFilmWaitS += FMath::Min(NowS - GFilmLookedAtS, 1.0);
		GFilmLookedAtS = NowS;
		const bool bFailed = GFilmFramesLeft > 0 && GFilmWaitS > FilmMaxWaitS;
		if (GFilmFramesLeft > 0 && !bFailed) return;
		if (bFailed)
		{
			UE_LOG(LogOsdsFilm, Error, TEXT("FILM FAILED: no picture for %.0f s (window minimized?); %d taken, %d missing"), GFilmWaitS, GFilmFrames, GFilmFramesLeft);
		}
		else
		{
			UE_LOG(LogOsdsFilm, Display, TEXT("FILM DONE"));
		}
		GFilmFramesLeft = 0;
		UGameViewportClient::OnViewportRendered().Remove(GFilmGrab);
		ForS = 0.0;
		FPlatformMisc::RequestExit(false, TEXT("OsdsFilm"));
	}
}

void FOsdsFilmCamera::Update(const UWorld& World, const AActor& PlayerCar, const FTransform& PlayerBody, const FVector& PlayerVelocityMps, double Dt, double Aspect, FMinimalViewInfo& View)
{
	if (!bRead) Read();
	Record(PlayerVelocityMps.Size(), Dt, bStill && OsdsDriveRobot::IsReadyToDrive(&World, Cast<APawn>(&PlayerCar)));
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
	case EAngle::Stands:
	{
		// From the inside of the turn, chest high, across the car to the stands outside it (a race runs anticlockwise:
		// the outside is on the right).
		Eye = At - Right * 1800.0 - Ahead * 600.0 + FVector(0.0, 0.0, 160.0);
		Look = At + Right * 5000.0 + Ahead * 2500.0 + FVector(0.0, 0.0, 1400.0);
		Fov = 70.0;
		break;
	}
	case EAngle::Overhead:
	{
		// Straight down, the direction of travel up in the picture: how the pieces of paving meet.
		// -OsdsFilmHeight=600,250,90: metres above the car, one for each cut.
		static const TArray<double> Heights = []
		{
			FString List;
			TArray<FString> Parts;
			TArray<double> Out;
			FParse::Value(FCommandLine::Get(), TEXT("OsdsFilmHeight="), List, false);
			List.ParseIntoArray(Parts, TEXT(","));
			for (const FString& P : Parts) Out.Add(FMath::Clamp(FCString::Atod(*P), 20.0, 1500.0));
			if (Out.IsEmpty()) Out.Add(120.0);
			return Out;
		}();
		Eye = At + FVector(0.0, 0.0, Heights[Shot % Heights.Num()] * 100.0);
		Look = At + Ahead * 100.0;
		Fov = 60.0;
		break;
	}
	case EAngle::BuildFlight:
	{
		// High over the street behind the car, slowly down and along it; the car itself stands still.
		if (!bRecording || PlaceAt.IsZero()) { PlaceAt = At; PlaceAhead = Ahead; }
		const double U = bRecording ? FMath::Clamp(ShotS / FMath::Max(CutS, 0.1), 0.0, 1.0) : 0.0, E = U * U * (3.0 - 2.0 * U) * 0.5 + U * 0.5;
		const FVector Across(-PlaceAhead.Y, PlaceAhead.X, 0.0);
		Eye = PlaceAt - PlaceAhead * FMath::Lerp(9500.0, 5200.0, E) + Across * FMath::Lerp(2800.0, 0.0, E) + FVector(0.0, 0.0, FMath::Lerp(6500.0, 3000.0, E));
		Look = PlaceAt + PlaceAhead * FMath::Lerp(5000.0, 4500.0, E);
		Fov = 62.0;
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
		if (CVarFilmOnLand.GetValueOnGameThread() != 0)
		{
			for (TActorIterator<AOsdsWorldStreamer> It(&World); It; ++It)
			{
				double AtEye = 0.0, AtCar = 0.0;
				const bool bEye = It->SurfaceHeightAt(Eye, AtEye), bCar = It->SurfaceHeightAt(At, AtCar);
				Eye.Z = OsdsCameraGround::EyeZ(Eye.Z, bEye ? &AtEye : nullptr, At.Z, bCar ? &AtCar : nullptr, 25.0);
				break;
			}
		}
	}
	bCut = bNewShot;
	bNewShot = false;
	View.Location = Eye;
	View.Rotation = (Look - Eye).Rotation();
	View.Rotation.Roll = Roll;
	View.FOV = static_cast<float>(Fov);
}
