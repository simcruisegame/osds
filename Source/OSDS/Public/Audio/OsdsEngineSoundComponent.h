// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Components/SynthComponent.h"
#include "Audio/OsdsInlineFourSynth.h"
#include "Audio/OsdsEngineVoice.h"
#include "Audio/OsdsRoadNoiseSynth.h"
#include "Audio/OsdsCarAcoustics.h"
#include "OsdsEngineSoundComponent.generated.h"

/**
 * Plays the car's FOsdsEngineVoice (recorded loops, the synth for its layout, or the
 * electric motor, with a turbo on top): the game thread sets the engine's state each frame
 * (SetEngineState), the audio render thread pulls samples (mono, 22.05 kHz for the synth,
 * 44.1 kHz for recordings and the motor). Not spatialised: the pickup (cabin or outside) is
 * a choice of recording or filter.
 */
/**
 * The engine's speed between game frames. The game sets the engine state once a frame (every
 * 15 to 300 ms) and the audio renders every 11.6 ms: played as it came, the pitch jumps at each
 * frame and holds between (a staircase you hear as a stepped, synthetic rev). This plays the
 * speed one frame late and glides it from the last frame's value to this frame's over the time
 * the frame took, so it moves as smoothly as the real shaft. Plain data, any thread.
 */
struct OSDS_API FOsdsEngineInputGlide
{
	/** A new engine state from the game at time Now (seconds). */
	void Push(const FOsdsInlineFourSynth::FInputs& In, double Now);
	/** The state to play at time Now: the newest, with its speeds glided from the one before. */
	FOsdsInlineFourSynth::FInputs At(double Now) const;

private:
	FOsdsInlineFourSynth::FInputs Prev, Latest;
	double LatestTime = 0.0, Interval = 0.05;
	bool bHasPrev = false, bHasLatest = false;
};

UCLASS(ClassGroup = OSDS, meta = (BlueprintSpawnableComponent))
class OSDS_API UOsdsEngineSoundComponent : public USynthComponent
{
	GENERATED_BODY()

public:
	UOsdsEngineSoundComponent(const FObjectInitializer& ObjectInitializer);

	/** Game thread: the latest engine state (read by the next audio buffer). */
	void SetEngineState(const FOsdsInlineFourSynth::FInputs& Inputs);

	/** Before Start: the car's voice (layout, tone, turbo, motor, recording). */
	void ConfigureVoice(const FOsdsEngineVoiceSpec& Spec) { Voice.Configure(Spec); }
	const FOsdsEngineVoice& GetVoice() const { return Voice; }

	/**
	 * Before Start: play in stereo through the car's acoustics (FOsdsCarAcoustics: the road's
	 * reflection outside, the cabin's glass and short echo inside). For the player's car; a
	 * traffic car stays mono and the engine places it in the world.
	 */
	bool bStereoSpace = false;

protected:
	virtual bool Init(int32& SampleRate) override;
	virtual int32 OnGenerateAudio(float* OutAudio, int32 NumSamples) override;

private:
	FOsdsEngineVoice Voice;
	/** The cabin's 2.4 kHz low-pass, which the engine passes through as the road does. */
	void RenderMono(float* OutAudio, int32 NumSamples, const FOsdsInlineFourSynth::FInputs& Inputs);

	FOsdsCabinFilter Cabin;
	bool bCabinSet = false;
	FOsdsCarAcoustics Space;
	TArray<float> Mono;
	FCriticalSection InputsLock;
	FOsdsEngineInputGlide Glide;
};

/** Plays FOsdsRoadNoiseSynth (stereo, 22.05 kHz): tyres, road and wind. */
UCLASS(ClassGroup = OSDS, meta = (BlueprintSpawnableComponent))
class OSDS_API UOsdsRoadNoiseComponent : public USynthComponent
{
	GENERATED_BODY()

public:
	UOsdsRoadNoiseComponent(const FObjectInitializer& ObjectInitializer);

	/** Game thread: the latest road state (read by the next audio buffer). */
	void SetRoadState(const FOsdsRoadNoiseSynth::FInputs& Inputs);

protected:
	virtual bool Init(int32& SampleRate) override;
	virtual int32 OnGenerateAudio(float* OutAudio, int32 NumSamples) override;

private:
	FOsdsRoadNoiseSynth Synth;
	FCriticalSection InputsLock;
	FOsdsRoadNoiseSynth::FInputs Latest;
};
