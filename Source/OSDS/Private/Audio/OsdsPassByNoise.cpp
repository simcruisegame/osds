// Copyright OSDS contributors. All Rights Reserved.

#include "Audio/OsdsPassByNoise.h"

#include "Audio/OsdsAudioMix.h"
#include "AudioDevice.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsEnvironmentSubsystem.h"
#include "Gameplay/OsdsPlayerCameraManager.h"
#include "Gameplay/OsdsPlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Misc/ScopeLock.h"
#include "Vehicle/OsdsVehicle.h"
#include "World/OsdsHitch.h"
#include "World/OsdsTraffic.h"

namespace
{
	TAutoConsoleVariable<int32> CVarPassBy(TEXT("osds.Audio.PassBy"), 1,
		TEXT("1: other cars are heard on their tyres and in the air they push, not only by their engines."));

	/** Heard to this far, full within a car's width, the nearest four (each is a synthesis of its own; estimates). */
	constexpr double RangeM = 90.0, NearM = 3.0;
	constexpr int32 MaxVoices = 4;
	/** Level at the near distance, beside the traffic's engines at 0.25 (estimate, to be judged by ear). */
	constexpr float VoiceLevel = 0.3f;

	/** White noise in -1..1 (the road synth's generator). */
	double Next(int64& State)
	{
		State = (State * 1664525 + 1013904223) & 0x7fffffff;
		return static_cast<double>(State) / 1073741824.0 - 1.0;
	}
}

double FOsdsPassBySynth::Doppler(double ClosingMps)
{
	return 343.0 / (343.0 - FMath::Clamp(ClosingMps, -120.0, 120.0));
}

void FOsdsPassBySynth::Render(float* Out, int32 Frames, const FInputs& In)
{
	if (Frames < 1) return;
	if (!bCabinSet)
	{
		Cabin.Set(FOsdsRoadNoiseSynth::CabinCutoffHz, SampleRate);
		bCabinSet = true;
	}
	const double Speed = In.bOn ? FMath::Abs(In.SpeedMps) : 0.0;
	const double Pitch = Doppler(In.ClosingMps);
	// Tyre noise passing by rises about 30 dB per decade of speed (amplitude ~ v^1.5, as the road layer), the air's
	// as flow noise with the cube (as the wind layer); the air is 12 dB under the tyres at 30 m/s (estimate).
	const double Pace = FMath::Min(Speed / 30.0, 2.0);
	const double HissTarget = FMath::Pow(Pace, 1.5);
	const double AirTarget = 0.25 * FMath::Pow(Pace, 3.0);
	// Wet roads add a hiss above about 1.5 kHz, some 6 dB on the whole at town speed (estimate).
	const double WaterTarget = HissTarget * FMath::Clamp(2.0 * In.Wet, 0.0, 1.0);
	// Car tyres are loudest near 800-1000 Hz outside (the "multi-coincidence peak", Sandberg 2003).
	Hz += (900.0 * Pitch - Hz) * 0.5;
	const double F = 2.0 * FMath::Sin(UE_DOUBLE_PI * Hz / SampleRate);
	const double AirPole = 1.0 - FMath::Exp(-UE_DOUBLE_TWO_PI * 220.0 * Pitch / SampleRate);
	const double WaterPole = 1.0 - FMath::Exp(-UE_DOUBLE_TWO_PI * 1800.0 * Pitch / SampleRate);
	const double Smoothing = 1.0 - FMath::Exp(-1.0 / (SampleRate * 0.04));
	const double Inside = In.bCabin ? 0.5 : 1.0;
	// 4.3: two poles at 1 kHz over the band-pass give the measured fall above the peak (about -7 dB at 2 kHz,
	// -19 at 4 kHz, octave bands; OBSI on dense asphalt, Donavan 2006: -11 and -19); 9.4 dB of make-up keeps its dB(A).
	const bool bTread = In.Model >= 1;
	const double TreadPole = 1.0 - FMath::Exp(-UE_DOUBLE_TWO_PI * 1000.0 * Pitch / SampleRate);
	for (int32 I = 0; I < Frames; ++I)
	{
		Hiss += (HissTarget - Hiss) * Smoothing;
		Air += (AirTarget - Air) * Smoothing;
		Water += (WaterTarget - Water) * Smoothing;
		const double N = Next(Random);
		Low += F * Band;
		Band += F * (N - Low - 1.3 * Band);
		AirA += AirPole * (Next(Random) - AirA);
		AirB += AirPole * (AirA - AirB);
		const double W = Next(Random);
		WaterLow += WaterPole * (W - WaterLow);
		TreadA += TreadPole * (Band - TreadA);
		TreadB += TreadPole * (TreadA - TreadB);
		const double Tyre = bTread ? 2.95 * TreadB : Band;
		const double X = 0.45 * Tyre * Hiss + 2.2 * AirB * Air + 0.16 * (W - WaterLow) * Water;
		const float Dry = static_cast<float>(0.9 * FMath::Tanh(X / 0.9));
		// The filter runs always, so a change of view does not click.
		const float Muffled = Cabin.Process(Dry);
		Out[I] = static_cast<float>(Inside * (In.bCabin ? Muffled : Dry));
	}
}

UOsdsPassByComponent::UOsdsPassByComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	NumChannels = 1;
	bAutoActivate = false;
	bAllowSpatialization = true;
	bOverrideAttenuation = true;
	AttenuationOverrides.bAttenuate = true;
	AttenuationOverrides.bSpatialize = true;
	AttenuationOverrides.DistanceAlgorithm = EAttenuationDistanceModel::NaturalSound;
	AttenuationOverrides.AttenuationShapeExtents = FVector(static_cast<float>(NearM * 100.0), 0.f, 0.f);
	AttenuationOverrides.FalloffDistance = static_cast<float>((RangeM - NearM) * 100.0);
}

void UOsdsPassByComponent::SetPassByState(const FOsdsPassBySynth::FInputs& Inputs)
{
	FScopeLock Lock(&InputsLock);
	Latest = Inputs;
}

bool UOsdsPassByComponent::Init(int32& SampleRate)
{
	SampleRate = FOsdsPassBySynth::SampleRate;
	NumChannels = 1;
	return true;
}

int32 UOsdsPassByComponent::OnGenerateAudio(float* OutAudio, int32 NumSamples)
{
	FOsdsPassBySynth::FInputs Inputs;
	{
		FScopeLock Lock(&InputsLock);
		Inputs = Latest;
	}
	Synth.Render(OutAudio, NumSamples, Inputs);
	return NumSamples;
}

bool UOsdsPassByNoise::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UOsdsPassByNoise::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UOsdsPassByNoise, STATGROUP_Tickables);
}

void UOsdsPassByNoise::Deinitialize()
{
	SilenceAll();
	Cars.Reset();
	Super::Deinitialize();
}

void UOsdsPassByNoise::SilenceAll()
{
	for (FCar& Car : Cars)
	{
		if (UOsdsPassByComponent* Voice = Car.Voice.Get(); Voice && Voice->IsPlaying()) Voice->Stop();
	}
}

void UOsdsPassByNoise::Scan()
{
	Cars.RemoveAllSwap([](const FCar& Car) { return !Car.Actor.IsValid(); });
	TSet<const AActor*> Known;
	for (const FCar& Car : Cars) Known.Add(Car.Actor.Get());
	for (TActorIterator<AOsdsVehicle> It(GetWorld()); It; ++It)
	{
		if (!Known.Contains(*It)) Cars.AddDefaulted_GetRef().Actor = *It;
	}
	for (TActorIterator<AOsdsTrafficCar> It(GetWorld()); It; ++It)
	{
		if (!Known.Contains(*It)) Cars.AddDefaulted_GetRef().Actor = *It;
	}
}

void UOsdsPassByNoise::Tick(float DeltaTime)
{
	OSDS_HITCH_SCOPE("tick: pass-by noise");
	Super::Tick(DeltaTime);
	UWorld* World = GetWorld();
	const AOsdsPlayerController* Player = Cast<AOsdsPlayerController>(World->GetFirstPlayerController());
	if (CVarPassBy.GetValueOnGameThread() == 0 || !Player || !Player->PlayerCameraManager || !Player->IsSoundOn() || !World->GetAudioDevice().IsValid())
	{
		SilenceAll();
		return;
	}
	SinceScan += DeltaTime;
	if (SinceScan >= 1.0)
	{
		SinceScan = 0.0;
		Scan();
	}
	const FVector Ear = Player->PlayerCameraManager->GetCameraLocation();
	const AOsdsPlayerCameraManager* View = Cast<AOsdsPlayerCameraManager>(Player->PlayerCameraManager);
	const bool bCabin = View && View->GetShownView() == EOsdsView::Driver;
	const double Dt = FMath::Max(static_cast<double>(DeltaTime), 1.0 / 240.0);
	double Wet = 0.0;
	if (const UOsdsEnvironmentSubsystem* Environments = UOsdsEnvironmentSubsystem::Get(World))
	{
		if (const AOsdsEnvironment* Environment = Environments->GetEnvironment()) Wet = Environment->GetRoadWetness();
	}
	for (FCar& Car : Cars)
	{
		const AActor* Actor = Car.Actor.Get();
		if (!Actor) continue;
		const double D = FVector::Dist(Ear, Actor->GetActorLocation()) / 100.0;
		// Smoothed; a camera cut or a car put somewhere else is not a speed.
		const double Closing = Car.DistanceM >= 0.0 ? (Car.DistanceM - D) / Dt : 0.0;
		if (FMath::Abs(Closing) < 150.0) Car.ClosingMps += (Closing - Car.ClosingMps) * (1.0 - FMath::Exp(-Dt / 0.06));
		Car.DistanceM = D;
		const AOsdsTrafficCar* Traffic = Cast<AOsdsTrafficCar>(Actor);
		Car.SpeedMps = Traffic ? Traffic->Speed : Actor->GetVelocity().Size() / 100.0;
	}
	Cars.Sort([](const FCar& A, const FCar& B) { return A.DistanceM < B.DistanceM; });
	int32 Given = 0;
	for (FCar& Car : Cars)
	{
		AActor* Actor = Car.Actor.Get();
		if (!Actor) continue;
		// The player's own tyres are the road noise's.
		const APawn* Pawn = Cast<APawn>(Actor);
		const bool bOwn = Pawn && Pawn->GetController() == Player;
		const bool bWant = !bOwn && Car.DistanceM < RangeM && Car.SpeedMps > 2.0 && Given < MaxVoices;
		UOsdsPassByComponent* Voice = Car.Voice.Get();
		const bool bPlaying = Voice && Voice->IsPlaying();
		if (bWant) ++Given;
		Car.OffS = bWant ? 0.0 : Car.OffS + Dt;
		if (!bWant && !bPlaying) continue;
		if (!bWant && Car.OffS > 0.3)
		{
			Voice->Stop();
			continue;
		}
		if (!Voice)
		{
			Voice = NewObject<UOsdsPassByComponent>(Actor, TEXT("PassByNoise"));
			Voice->SetupAttachment(Actor->GetRootComponent());
			Voice->RegisterComponent();
			Car.Voice = Voice;
		}
		FOsdsPassBySynth::FInputs In;
		In.SpeedMps = Car.SpeedMps;
		In.ClosingMps = Car.ClosingMps;
		In.Wet = Wet;
		In.bCabin = bCabin;
		In.bOn = bWant;
		In.Model = OsdsAudioMix::TyreSoundModel();
		Voice->SetVolumeMultiplier(VoiceLevel * OsdsAudioMix::World());
		Voice->SetPassByState(In);
		if (!bPlaying) Voice->Start();
	}
}
