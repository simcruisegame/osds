// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Audio/OsdsRoadNoiseSynth.h"
#include "Components/SynthComponent.h"
#include "Subsystems/WorldSubsystem.h"
#include "OsdsPassByNoise.generated.h"

/**
 * What another car sounds like on the road, without its engine: the tyres' rush and the air it pushes. Above town
 * speed this is most of a passing car (tyre noise leads the engine from about 35-50 km/h: Sandberg, "Tyre/road
 * noise - myths and realities", 2001), and all of an electric one. Mono: the engine places it in the world.
 * Pure DSP: no engine, no device, any thread.
 */
class OSDS_API FOsdsPassBySynth
{
public:
	static constexpr int32 SampleRate = 22050;

	struct FInputs
	{
		double SpeedMps = 0.0;
		/** How fast the gap to the ear closes (m/s, + coming): the pitch. */
		double ClosingMps = 0.0;
		/** Road water 0..1. */
		double Wet = 0.0;
		/** Heard from a closed car. */
		bool bCabin = false;
		/** The voice is wanted (off: it fades out). */
		bool bOn = true;
		/** The tyre sound model (osds.Audio.TyreSound): 1 the 4.3 tread shape (falls about 10 dB an octave
		 * above 1 kHz, as measured); 0 the 4.2 band-pass, sample for sample. */
		int32 Model = 1;
	};

	void Render(float* Out, int32 Frames, const FInputs& In);

	/** The whole sound's pitch against a standing car's (343 m/s, air at 20 C). */
	static double Doppler(double ClosingMps);

private:
	int64 Random = 15485863;
	double Hiss = 0.0, Air = 0.0, Water = 0.0;
	double Hz = 900.0;
	double Band = 0.0, Low = 0.0, AirA = 0.0, AirB = 0.0, WaterLow = 0.0, TreadA = 0.0, TreadB = 0.0;
	FOsdsCabinFilter Cabin;
	bool bCabinSet = false;
};

/** Plays FOsdsPassBySynth (mono, placed in the world). */
UCLASS()
class OSDS_API UOsdsPassByComponent : public USynthComponent
{
	GENERATED_BODY()

public:
	UOsdsPassByComponent(const FObjectInitializer& ObjectInitializer);

	/** Game thread: the latest state (read by the next audio buffer). */
	void SetPassByState(const FOsdsPassBySynth::FInputs& Inputs);

protected:
	virtual bool Init(int32& SampleRate) override;
	virtual int32 OnGenerateAudio(float* OutAudio, int32 NumSamples) override;

private:
	FOsdsPassBySynth Synth;
	FCriticalSection InputsLock;
	FOsdsPassBySynth::FInputs Latest;
};

/** Gives the nearest few moving cars, rivals and traffic, their tyre and air noise (osds.Audio.PassBy). */
UCLASS()
class OSDS_API UOsdsPassByNoise : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	struct FCar
	{
		TWeakObjectPtr<AActor> Actor;
		TWeakObjectPtr<UOsdsPassByComponent> Voice;
		double DistanceM = -1.0;
		double ClosingMps = 0.0;
		double SpeedMps = 0.0;
		double OffS = 0.0;
	};
	void Scan();
	void SilenceAll();

	TArray<FCar> Cars;
	double SinceScan = 1.0;
};
