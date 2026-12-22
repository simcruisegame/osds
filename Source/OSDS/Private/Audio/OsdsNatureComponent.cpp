// Copyright OSDS contributors. All Rights Reserved.

#include "Audio/OsdsNatureComponent.h"

#include "Engine/World.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsEnvironmentSubsystem.h"
#include "HAL/IConsoleManager.h"
#include "Knowledge/OsdsClimate.h"
#include "Misc/ScopeLock.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "World/OsdsCellContext.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldSubsystem.h"
#include "World/OsdsWorldTile.h"

namespace
{
	TAutoConsoleVariable<int32> CVarNature(TEXT("osds.Audio.Nature"), 1,
		TEXT("1: birds by day, crickets, katydids and frogs on warm nights, and wind in the leaves, by place, season and weather; 0: silent."));

	/** Drawn fresh water within Reach metres of a point (tile metres) on its own tile. */
	bool IsFreshWaterNear(const FOsdsTileBuild& Build, const FVector2d& P, double Reach)
	{
		const int32 N = Build.WaterCells;
		if (N <= 0 || Build.TileSizeM <= 0.0 || Build.WaterLevels.Num() < N * N) return false;
		const double Cell = Build.TileSizeM / N;
		const int32 I0 = FMath::Clamp(FMath::FloorToInt32((P.X - Reach) / Cell), 0, N - 1), I1 = FMath::Clamp(FMath::FloorToInt32((P.X + Reach) / Cell), 0, N - 1);
		const int32 J0 = FMath::Clamp(FMath::FloorToInt32((P.Y - Reach) / Cell), 0, N - 1), J1 = FMath::Clamp(FMath::FloorToInt32((P.Y + Reach) / Cell), 0, N - 1);
		for (int32 J = J0; J <= J1; ++J)
		{
			for (int32 I = I0; I <= I1; ++I)
			{
				// Over 1.5 m above sea level: a pond, not the sea or a salt marsh (estimate).
				if (Build.WaterLevels[J * N + I] > 1.5f) return true;
			}
		}
		return false;
	}
}

UOsdsNatureComponent::UOsdsNatureComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	NumChannels = 2;
	bAllowSpatialization = false;
	bAutoActivate = false;
}

bool UOsdsNatureComponent::IsWanted() { return CVarNature.GetValueOnGameThread() != 0; }

OsdsNature::FConditions UOsdsNatureComponent::ReadConditions(const FVector& EarCm)
{
	OsdsNature::FConditions Out;
	const UWorld* World = GetWorld();
	const UOsdsEnvironmentSubsystem* Environments = UOsdsEnvironmentSubsystem::Get(World);
	const AOsdsEnvironment* Environment = Environments ? Environments->GetEnvironment() : nullptr;
	const UOsdsWorldSubsystem* Worlds = World ? World->GetSubsystem<UOsdsWorldSubsystem>() : nullptr;
	const AOsdsWorldStreamer* Streamer = Worlds ? Worlds->GetStreamer() : nullptr;
	if (!Environment || !Streamer || !Streamer->GetFrame().IsValid()) return Out;
	const FOsdsWorldFrame& Frame = Streamer->GetFrame();
	const FIntPoint TileId = Frame.TileAtWorldCm(EarCm);
	const AOsdsWorldTile* Tile = Streamer->GetTile(TileId);
	const FOsdsTileBuild* Build = Tile ? Tile->GetBuild() : nullptr;
	if (!Build || Build->TileSizeM <= 0.0) return Out;

	Frame.WorldCmToLonLat(EarCm, Out.LongitudeDeg, Out.LatitudeDeg);
	const FOsdsSkyPosition& Sun = Environment->GetSunPosition();
	Out.SunElevationDeg = Sun.ApparentElevationDeg;
	Out.SunDeclinationDeg = Sun.DeclinationDeg;
	Out.SunHourAngleDeg = Sun.HourAngleDeg;
	const FOsdsWeatherConditions& Weather = Environment->GetWeather();
	Out.TemperatureC = Weather.TemperatureC;
	Out.WindMps = Weather.WindSpeedMs;
	Out.bRaining = Weather.bRaining;
	Out.bSnowing = Weather.bSnowing;

	if (Build != BuiltOf || TileId != BuiltTile)
	{
		// The tile's own ground under buildings: a park in a city stays a park.
		BuiltOf = Build;
		BuiltTile = TileId;
		double Area = 0.0;
		Build->ForEachBuildingFootprint([&Area](const TArray<FVector2d>& Ring)
		{
			double Twice = 0.0;
			for (int32 I = 0, J = Ring.Num() - 1; I < Ring.Num(); J = I++) Twice += Ring[J].X * Ring[I].Y - Ring[I].X * Ring[J].Y;
			Area += .5 * FMath::Abs(Twice);
		});
		BuiltShare = Area / (Build->TileSizeM * Build->TileSizeM);
	}
	// Farms have under 50 buildings a km2, suburbs over 300; dense blocks have a third and more of the ground built on (estimates).
	const double PerKm2 = Build->BuildingCount / (Build->TileSizeM * Build->TileSizeM * 1e-6);
	Out.Town = FMath::SmoothStep(50.0, 300.0, PerKm2);
	Out.City = FMath::SmoothStep(.18, .4, BuiltShare);
	int32 Month = 0;
	uint8 Koppen = 0;
	if (const FOsdsTileContext* Context = Build->Context.Get())
	{
		// The season and the climate the tile was built with: what the trees and the grass show.
		Month = Context->Month;
		Koppen = Context->Koppen;
	}
	Out.Month = Month >= 1 && Month <= 12 ? Month : OsdsCellContext::CurrentMonth();
	Out.Arid = Koppen == 4 || Koppen == 5 ? 1.0 : Koppen == 6 || Koppen == 7 ? .5 : 0.0; // Beck: 4-5 desert, 6-7 steppe
	Out.LeafOff = OsdsClimate::LeafOffShare(Koppen, NAME_None, Out.LatitudeDeg, Out.Month);
	const FVector CornerCm = Frame.TileOriginCm(TileId);
	Out.bWaterNear = IsFreshWaterNear(*Build, FVector2d(EarCm.X - CornerCm.X, EarCm.Y - CornerCm.Y) / 100.0, 120.0);
	Out.bKnown = true;
	return Out;
}

void UOsdsNatureComponent::UpdateNature(const FVector& EarCm, double ViewYawDeg, double HeadingYawDeg, double SpeedMps, double EngineShare, bool bCabin)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(OsdsNature);
	const double Now = FPlatformTime::Seconds();
	if (Now >= NextReadAt)
	{
		NextReadAt = Now + 1.0;
		Levels = OsdsNature::LevelsFor(ReadConditions(EarCm));
	}
	FOsdsNatureSynth::FInputs In;
	In.Levels = Levels;
	In.EarM = FVector2d(EarCm.X, EarCm.Y) / 100.0;
	In.ViewRad = FMath::DegreesToRadians(ViewYawDeg);
	In.HeadingRad = FMath::DegreesToRadians(HeadingYawDeg);
	In.SpeedMps = SpeedMps;
	In.EngineShare = EngineShare;
	In.bCabin = bCabin;
	FScopeLock Lock(&InputsLock);
	Latest = In;
}

bool UOsdsNatureComponent::Init(int32& SampleRate)
{
	SampleRate = FOsdsNatureSynth::SampleRate;
	NumChannels = 2;
	return true;
}

int32 UOsdsNatureComponent::OnGenerateAudio(float* OutAudio, int32 NumSamples)
{
	FOsdsNatureSynth::FInputs Inputs;
	{
		FScopeLock Lock(&InputsLock);
		Inputs = Latest;
	}
	// NumSamples counts both channels.
	Synth.Render(OutAudio, NumSamples / 2, Inputs);
	return NumSamples;
}
