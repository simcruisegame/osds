// Copyright OSDS contributors. All Rights Reserved.

#include "Audio/OsdsNatureComponent.h"

#include "Async/Async.h"
#include "Engine/World.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsEnvironmentSubsystem.h"
#include "Environment/OsdsWeather.h"
#include "HAL/IConsoleManager.h"
#include "Knowledge/OsdsClimate.h"
#include "Misc/ScopeLock.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "World/OsdsCellContext.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldSubsystem.h"
#include "World/OsdsWorldTile.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsNature, Log, All);

namespace
{
	TAutoConsoleVariable<int32> CVarNature(TEXT("osds.Audio.Nature"), 1,
		TEXT("1: birds by day, crickets, katydids and frogs on warm nights, and wind in the leaves, by place, season and weather; 0: silent."));
	TAutoConsoleVariable<int32> CVarRecordings(TEXT("osds.Audio.NatureRecordings"), 1,
		TEXT("1: real recordings of birds, frogs, wind, rain, surf, streams and thunder join the code-made nature sounds; 2: the same with rare calls 20 times as often, for listening; 0: code only."));
	TAutoConsoleVariable<float> CVarRecordingsDb(TEXT("osds.Audio.NatureRecordingsDb"), 0.f,
		TEXT("Decibels added to the nature recordings (-40 to 12)."));

	/** One bank for the game, read once on a worker and kept: the audio thread holds a bare pointer to it. Game thread. */
	const FOsdsNatureBank* NatureBank()
	{
		static bool bAsked = false;
		static TFuture<const FOsdsNatureBank*>& Loading = *new TFuture<const FOsdsNatureBank*>();
		static const FOsdsNatureBank* Bank = nullptr;
		if (!bAsked)
		{
			bAsked = true;
			Loading = Async(EAsyncExecution::ThreadPool, [Dir = FOsdsNatureBank::DefaultDir()]() -> const FOsdsNatureBank*
			{
				FOsdsNatureBank* Read = new FOsdsNatureBank();
				FString Error;
				if (Read->Load(Dir, true, Error))
				{
					UE_LOG(LogOsdsNature, Display, TEXT("Nature recordings: %d files, %d rules, %.1f MB"), Read->Sounds.Num(), Read->Rules.Num(), Read->NumBytes() / 1048576.0);
					return Read;
				}
				UE_LOG(LogOsdsNature, Warning, TEXT("Nature recordings are off: %s"), *Error);
				delete Read;
				return nullptr;
			});
		}
		else if (Loading.IsValid() && Loading.IsReady())
		{
			Bank = Loading.Get();
			Loading.Reset();
		}
		return Bank;
	}

	/** FOsdsTileBuild::WaterKinds. */
	constexpr uint8 SeaWater = 1, StreamWater = 2;

	/** Drawn fresh water within Reach metres of a point (tile metres) on its own tile. */
	bool IsFreshWaterNear(const FOsdsTileBuild& Build, const FVector2d& P, double Reach)
	{
		const int32 N = Build.WaterCells;
		if (N <= 0 || Build.TileSizeM <= 0.0 || Build.WaterLevels.Num() < N * N) return false;
		const double Cell = Build.TileSizeM / N;
		const bool bKinds = Build.WaterKinds.Num() == N * N;
		const int32 I0 = FMath::Clamp(FMath::FloorToInt32((P.X - Reach) / Cell), 0, N - 1), I1 = FMath::Clamp(FMath::FloorToInt32((P.X + Reach) / Cell), 0, N - 1);
		const int32 J0 = FMath::Clamp(FMath::FloorToInt32((P.Y - Reach) / Cell), 0, N - 1), J1 = FMath::Clamp(FMath::FloorToInt32((P.Y + Reach) / Cell), 0, N - 1);
		for (int32 J = J0; J <= J1; ++J)
		{
			for (int32 I = I0; I <= I1; ++I)
			{
				// Over 1.5 m above sea level: a pond, not the sea or a salt marsh (estimate).
				const float Level = Build.WaterLevels[J * N + I];
				// Where the map says it is not the sea, lower ponds count too: the Everglades.
				if (Level > 1.5f || (bKinds && Level > .3f && Build.WaterKinds[J * N + I] > SeaWater)) return true;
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

void UOsdsNatureComponent::ReadWater(const AOsdsWorldStreamer& Streamer, const FOsdsWorldFrame& Frame, const FVector& EarCm, OsdsNature::FConditions& Out)
{
	const double SideM = Frame.TileSizeM;
	const FVector2d Ear(EarCm.X / 100.0, EarCm.Y / 100.0);
	/** Calls Visit(near corner, far corner, kind, the ground it stands for) for the drawn water squares within Reach of P, each StepM or more apart. World metres. */
	auto Squares = [&](const FVector2d& P, double Reach, double StepM, auto&& Visit)
	{
		const FIntPoint Middle = Frame.TileAtWorldCm(FVector(P.X * 100.0, P.Y * 100.0, 0.0));
		for (int32 Dy = -1; Dy <= 1; ++Dy)
		for (int32 Dx = -1; Dx <= 1; ++Dx)
		{
			const FIntPoint Id(Middle.X + Dx, Middle.Y + Dy);
			const AOsdsWorldTile* Tile = Streamer.GetTile(Id);
			const FOsdsTileBuild* Build = Tile ? Tile->GetBuild() : nullptr;
			const int32 N = Build ? Build->WaterCells : 0;
			if (N <= 0 || Build->WaterKinds.Num() != N * N) continue;
			const FVector CornerCm = Frame.TileOriginCm(Id);
			const FVector2d Corner(CornerCm.X / 100.0, CornerCm.Y / 100.0);
			const FVector2d Local = P - Corner;
			if (Local.X < -Reach || Local.Y < -Reach || Local.X > SideM + Reach || Local.Y > SideM + Reach) continue;
			const double Cell = SideM / N;
			const int32 Skip = FMath::Max(1, FMath::FloorToInt32(StepM / Cell));
			const double AreaM2 = FMath::Square(Skip * Cell);
			const int32 I0 = FMath::Clamp(FMath::FloorToInt32((Local.X - Reach) / Cell), 0, N - 1), I1 = FMath::Clamp(FMath::FloorToInt32((Local.X + Reach) / Cell), 0, N - 1);
			const int32 J0 = FMath::Clamp(FMath::FloorToInt32((Local.Y - Reach) / Cell), 0, N - 1), J1 = FMath::Clamp(FMath::FloorToInt32((Local.Y + Reach) / Cell), 0, N - 1);
			for (int32 J = J0; J <= J1; J += Skip)
			for (int32 I = I0; I <= I1; I += Skip)
			{
				Visit(Corner + FVector2d(I * Cell, J * Cell), Corner + FVector2d((I + 1) * Cell, (J + 1) * Cell), Build->WaterKinds[J * N + I], AreaM2);
			}
		}
	};
	constexpr double SeaReachM = 400.0, StreamReachM = 60.0;
	double SeaD2 = SeaReachM * SeaReachM, StreamD2 = StreamReachM * StreamReachM;
	auto Nearest = [&Ear](const FVector2d& Low, const FVector2d& High) { return FVector2d(FMath::Clamp(Ear.X, Low.X, High.X), FMath::Clamp(Ear.Y, Low.Y, High.Y)); };
	Squares(Ear, SeaReachM, 8.0, [&](const FVector2d& Low, const FVector2d& High, uint8 Kind, double)
	{
		if (Kind != SeaWater) return;
		const FVector2d At = Nearest(Low, High);
		const double D2 = FVector2d::DistSquared(At, Ear);
		if (D2 >= SeaD2) return;
		SeaD2 = D2;
		Recordings.ShoreM = At;
		Out.bSeaNear = true;
	});
	Squares(Ear, StreamReachM, 0.0, [&](const FVector2d& Low, const FVector2d& High, uint8 Kind, double)
	{
		if (Kind != StreamWater) return;
		const FVector2d At = Nearest(Low, High);
		const double D2 = FVector2d::DistSquared(At, Ear);
		if (D2 >= StreamD2) return;
		StreamD2 = D2;
		Recordings.StreamM = At;
		Out.bRunningWater = true;
	});
	if (Out.bSeaNear)
	{
		// The share of sea in the 400 m round that point: a canal has an eighth and no surf, a straight coast about a half (estimates).
		double SeaM2 = 0.0;
		Squares(Recordings.ShoreM, 200.0, 8.0, [&](const FVector2d&, const FVector2d&, uint8 Kind, double AreaM2) { SeaM2 += Kind == SeaWater ? AreaM2 : 0.0; });
		const double Share = SeaM2 / (400.0 * 400.0);
		Out.SeaOpen = Share < .15 ? 0.0 : FMath::SmoothStep(.15, .4, Share);
	}
}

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
	Out.RainMmPerH = FOsdsWeather::RainRateMmPerH(Weather);
	Out.bThunder = Weather.bThunder;
	Out.bStopped = EarSpeedMps < 2.0;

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
	const FVector2d OnTile = FVector2d(EarCm.X - CornerCm.X, EarCm.Y - CornerCm.Y) / 100.0;
	Out.bWaterNear = IsFreshWaterNear(*Build, OnTile, 120.0);
	const int32 SquareX = FMath::Clamp(FMath::FloorToInt32(OnTile.X / Build->TileSizeM * 4.0), 0, 3), SquareY = FMath::Clamp(FMath::FloorToInt32(OnTile.Y / Build->TileSizeM * 4.0), 0, 3);
	Out.bOpenField = ((Build->FieldSquares >> (SquareY * 4 + SquareX)) & 1) != 0;
	if (CVarRecordings.GetValueOnGameThread() != 0) ReadWater(*Streamer, Frame, EarCm, Out);
	Out.bKnown = true;
	return Out;
}

void UOsdsNatureComponent::UpdateNature(const FVector& EarCm, double ViewYawDeg, double HeadingYawDeg, double SpeedMps, double EngineShare, bool bCabin)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(OsdsNature);
	const double Now = FPlatformTime::Seconds();
	const FVector2d EarM = FVector2d(EarCm.X, EarCm.Y) / 100.0;
	// Over 50 m in a frame is a moved origin or a reset: the shore's place is then an old one.
	const bool bJumped = FVector2d::DistSquared(EarM, LastEarM) > 50.0 * 50.0;
	LastEarM = EarM;
	EarSpeedMps = FMath::Abs(SpeedMps);
	if (Now >= NextReadAt || bJumped)
	{
		NextReadAt = Now + 1.0;
		const OsdsNature::FConditions Here = ReadConditions(EarCm);
		Levels = OsdsNature::LevelsFor(Here);
		const int32 Wanted = CVarRecordings.GetValueOnGameThread();
		if (Wanted != 0) Recordings.Bank = NatureBank();
		Recordings.bOn = Wanted != 0;
		Recordings.Hurry = Wanted == 2 ? 20.0 : 1.0;
		Recordings.Gain = FMath::Pow(10.0, FMath::Clamp(static_cast<double>(CVarRecordingsDb.GetValueOnGameThread()), -40.0, 12.0) / 20.0);
		if (Recordings.Bank && Recordings.bOn)
		{
			Recordings.Bank->LevelsFor(Here, OsdsNature::BasesFor(Here), Recordings.Level);
			Recordings.Bank->ShareWith(Levels, Recordings.Level);
		}
	}
	FOsdsNatureSynth::FInputs In;
	In.Levels = Levels;
	In.EarM = EarM;
	In.Recordings = Recordings;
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
