// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Components/SynthComponent.h"
#include "OsdsJetEngineSynth.generated.h"

/**
 * A small turbofan heard from the chase camera, made in code (no recordings):
 * the fan's blade-passing whine and its shaft tones, the jet's broadband roar,
 * a low rumble and the rush of the air past the airframe. Stereo, 48 kHz.
 */
class OSDS_API FOsdsJetEngineSynth
{
public:
	static constexpr int32 SampleRate = 48000;

	struct FInputs
	{
		/** Fan speed as a fraction of its maximum (idle is about 0.22). */
		double N1 = 0.0;
		/** True airspeed, m/s. */
		double AirspeedMps = 0.0;
		/** The engine runs (false after a crash). */
		bool bRunning = true;
	};

	/** Fan blade-passing frequency at full N1: 22 blades at 17,000 rpm. */
	static constexpr double FanBladePassHz = 22.0 * 17000.0 / 60.0;

	/** Interleaved stereo. The inputs glide over the block, so a jump in N1 makes no click. */
	void Render(float* Out, int32 Frames, const FInputs& In);
	/** The loudness of each layer for these inputs (tests). */
	static double RoarLevel(double N1) { return FMath::Pow(FMath::Clamp(N1, 0.0, 1.0), 3.0); }
	static double WhineLevel(double N1) { return 0.25 + 0.75 * FMath::Clamp(N1, 0.0, 1.0); }

private:
	struct FFilter
	{
		double B0 = 1, B1 = 0, B2 = 0, A1 = 0, A2 = 0, X1 = 0, X2 = 0, Y1 = 0, Y2 = 0;
		void Set(int32 Kind, double Hz, double Q);
		double Run(double X);
	};

	double Noise();
	uint32 Seed = 0x2545F491u;
	double N1 = 0.0, Air = 0.0, Run = 0.0;
	double FanPhase = 0.0, ShaftPhase = 0.0, Wobble = 0.0;
	double Turbulence = 0.0;
	FFilter RoarLow[2], RoarHigh[2], Rumble[2], Rush[2], FanBand[2];
	int32 RetuneCount = 0;
};

/** Plays FOsdsJetEngineSynth for the player's jet (not placed in the world: the camera follows it). */
UCLASS(ClassGroup = OSDS)
class OSDS_API UOsdsJetEngineSoundComponent : public USynthComponent
{
	GENERATED_BODY()

public:
	UOsdsJetEngineSoundComponent(const FObjectInitializer& ObjectInitializer);
	/** Game thread: the latest engine state. */
	void SetState(const FOsdsJetEngineSynth::FInputs& Inputs);

protected:
	virtual bool Init(int32& SampleRate) override;
	virtual int32 OnGenerateAudio(float* OutAudio, int32 NumSamples) override;

private:
	FOsdsJetEngineSynth Synth;
	FCriticalSection InputsLock;
	FOsdsJetEngineSynth::FInputs Latest;
};
