// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsTrackLights.h"
#include "World/OsdsHitch.h"

#include "Components/SceneComponent.h"
#include "Components/SpotLightComponent.h"
#include "Engine/World.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsEnvironmentSubsystem.h"
#include "HAL/IConsoleManager.h"

static TAutoConsoleVariable<int32> CVarTrackLights(TEXT("osds.Race.TrackLights"), 1,
	TEXT("1: an oval's night race runs under floodlights, and stock cars and open-wheel cars run without lamps there. 0: the cars' own low beams alone light the track, as in 4.3."));

namespace OsdsTrackLights
{
	TArray<FLamp> Place(const TArray<FVector2d>& Loop, double WidthM)
	{
		TArray<FLamp> Out;
		const int32 N = Loop.Num();
		if (N < 3) return Out;
		double Area = 0.0, Length = 0.0;
		for (int32 i = 0; i < N; ++i)
		{
			const FVector2d& A = Loop[i];
			const FVector2d& B = Loop[(i + 1) % N];
			Area += 0.5 * (A.X * B.Y - A.Y * B.X);
			Length += FVector2d::Distance(A, B);
		}
		if (Length < 200.0) return Out;
		// Round a loop driven counterclockwise (every US oval) the outside is on the right.
		const double Right = Area > 0.0 ? 1.0 : -1.0;
		const int32 Count = FMath::Max(FMath::RoundToInt32(Length / SpacingM), 3);
		const double Step = Length / Count;
		double Done = 0.0, Next = 0.5 * Step;
		for (int32 i = 0; i < N && Out.Num() < Count; ++i)
		{
			const FVector2d& A = Loop[i];
			const FVector2d& B = Loop[(i + 1) % N];
			const double Piece = FVector2d::Distance(A, B);
			if (Piece < 1.0e-6) continue;
			const FVector2d Along = (B - A) / Piece;
			for (; Next <= Done + Piece && Out.Num() < Count; Next += Step)
			{
				FLamp Lamp;
				Lamp.AimM = A + Along * (Next - Done);
				Lamp.AtM = Lamp.AimM + FVector2d(Along.Y, -Along.X) * (Right * (0.5 * WidthM + OutsideM));
				Out.Add(Lamp);
			}
			Done += Piece;
		}
		return Out;
	}

	double LuxAt(const TArray<FLamp>& Lamps, const FVector2d& PointM)
	{
		const double CosIn = FMath::Cos(FMath::DegreesToRadians(InnerHalfDeg)), CosOut = FMath::Cos(FMath::DegreesToRadians(OuterHalfDeg));
		double Lux = 0.0;
		for (const FLamp& Lamp : Lamps)
		{
			const FVector3d From(Lamp.AtM.X, Lamp.AtM.Y, HeightM);
			const FVector3d Aim = (FVector3d(Lamp.AimM.X, Lamp.AimM.Y, 0.0) - From).GetSafeNormal();
			const FVector3d To = FVector3d(PointM.X, PointM.Y, 0.0) - From;
			const double D = To.Size();
			if (D >= ReachM) continue;
			const double Cone = FMath::Square(FMath::Clamp((To.Dot(Aim) / D - CosOut) / (CosIn - CosOut), 0.0, 1.0));
			const double Fade = FMath::Square(FMath::Clamp(1.0 - FMath::Pow(D / ReachM, 4.0), 0.0, 1.0));
			Lux += PeakCandela * Cone * Fade * HeightM / (D * D * D);
		}
		return Lux;
	}
}

AOsdsTrackLights::AOsdsTrackLights()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickInterval = 0.1f;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent->SetMobility(EComponentMobility::Movable);
}

void AOsdsTrackLights::Init(TArray<OsdsTrackLights::FLamp>&& InLamps, TFunction<bool(const FVector2d&, FVector&)>&& InGround)
{
	Lamps = MoveTemp(InLamps);
	Ground = MoveTemp(InGround);
	Lights.Init(nullptr, Lamps.Num());
}

bool AOsdsTrackLights::IsWanted() const
{
	if (CVarTrackLights.GetValueOnGameThread() == 0) return false;
	const UOsdsEnvironmentSubsystem* Environments = UOsdsEnvironmentSubsystem::Get(GetWorld());
	const AOsdsEnvironment* Environment = Environments ? Environments->GetEnvironment() : nullptr;
	// As the cars' lamps: from just after sunset.
	return Environment && Environment->GetSunPosition().ApparentElevationDeg < -1.0;
}

double AOsdsTrackLights::GetLux(const FVector& NearCm) const
{
	if (!bLit) return 0.0;
	for (const TObjectPtr<USpotLightComponent>& Light : Lights)
	{
		if (Light && FVector::DistSquared(Light->GetComponentLocation(), NearCm) < FMath::Square(8000.0)) return OsdsTrackLights::AdaptLux;
	}
	return 0.0;
}

void AOsdsTrackLights::Tick(float DeltaSeconds)
{
	OSDS_HITCH_SCOPE("tick: track lights");
	Super::Tick(DeltaSeconds);
	const bool bWant = IsWanted();
	if (bWant != bLit)
	{
		bLit = bWant;
		for (USpotLightComponent* Light : Lights)
		{
			if (Light) Light->SetVisibility(bLit);
		}
	}
	if (!bLit || !Ground) return;
	// Two masts a turn, so a long oval's ground questions never make a long frame.
	for (int32 Try = 0; Try < FMath::Min(2, Lamps.Num()); ++Try)
	{
		const int32 i = NextToTry;
		NextToTry = (NextToTry + 1) % Lamps.Num();
		FVector Road = FVector::ZeroVector, Foot = FVector::ZeroVector;
		if (Lights[i] || !Ground(Lamps[i].AimM, Road) || !Ground(Lamps[i].AtM, Foot)) continue;
		// The height is over the road, as the mast's: the ground outside a banked turn may lie far below it.
		const FVector At(Foot.X, Foot.Y, Road.Z + 100.0 * OsdsTrackLights::HeightM);
		USpotLightComponent* Light = NewObject<USpotLightComponent>(this);
		Light->SetMobility(EComponentMobility::Movable);
		Light->SetupAttachment(RootComponent);
		Light->SetWorldLocationAndRotation(At, (Road - At).Rotation());
		Light->SetIntensityUnits(ELightUnits::Candelas);
		Light->SetIntensity(static_cast<float>(OsdsTrackLights::PeakCandela));
		Light->SetInnerConeAngle(static_cast<float>(OsdsTrackLights::InnerHalfDeg));
		Light->SetOuterConeAngle(static_cast<float>(OsdsTrackLights::OuterHalfDeg));
		Light->SetAttenuationRadius(static_cast<float>(100.0 * OsdsTrackLights::ReachM));
		Light->SetSourceRadius(60.f);
		Light->SetUseTemperature(true);
		Light->SetTemperature(5000.f);
		// Without shadows: lamps from many sides leave a car only a faint shadow, and a shadow map each would cost too much.
		Light->SetCastShadows(false);
		Light->SetVolumetricScatteringIntensity(0.f);
		// Only the lamps near the camera are drawn; the others fade in over a hundred metres.
		Light->SetMaxDrawDistance(45000.f);
		Light->SetMaxDistanceFadeRange(10000.f);
		Light->RegisterComponent();
		AddInstanceComponent(Light);
		Lights[i] = Light;
	}
}
