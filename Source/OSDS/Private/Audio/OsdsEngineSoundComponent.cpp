// Copyright OSDS contributors. All Rights Reserved.

#include "Audio/OsdsEngineSoundComponent.h"

#include "Misc/ScopeLock.h"

UOsdsEngineSoundComponent::UOsdsEngineSoundComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	NumChannels = 1;
	bAllowSpatialization = false;
	bAutoActivate = false;
}

void UOsdsEngineSoundComponent::SetEngineState(const FOsdsInlineFourSynth::FInputs& Inputs)
{
	FScopeLock Lock(&InputsLock);
	Latest = Inputs;
}

bool UOsdsEngineSoundComponent::Init(int32& SampleRate)
{
	SampleRate = Voice.GetSampleRate();
	NumChannels = bStereoSpace ? 2 : 1;
	if (bStereoSpace) Space.Configure(SampleRate);
	return true;
}

int32 UOsdsEngineSoundComponent::OnGenerateAudio(float* OutAudio, int32 NumSamples)
{
	FOsdsInlineFourSynth::FInputs Inputs;
	{
		FScopeLock Lock(&InputsLock);
		Inputs = Latest;
	}
	if (bStereoSpace)
	{
		// NumSamples counts both channels: the voice renders mono, the acoustics spread it.
		const int32 Frames = NumSamples / 2;
		Mono.SetNumUninitialized(Frames, EAllowShrinking::No);
		RenderMono(Mono.GetData(), Frames, Inputs);
		Space.Process(Mono.GetData(), OutAudio, Frames, Inputs.bCabin);
		return NumSamples;
	}
	RenderMono(OutAudio, NumSamples, Inputs);
	return NumSamples;
}

void UOsdsEngineSoundComponent::RenderMono(float* OutAudio, int32 NumSamples, const FOsdsInlineFourSynth::FInputs& Inputs)
{
	Voice.Render(OutAudio, NumSamples, Inputs);
	if (!bCabinSet)
	{
		Cabin.Set(FOsdsRoadNoiseSynth::CabinCutoffHz, Voice.GetSampleRate());
		bCabinSet = true;
	}
	// A recording made in the cabin already is the cabin; anything else passes the cabin's low-pass.
	const bool bFilter = Voice.NeedsCabinFilter();
	for (int32 I = 0; I < NumSamples; ++I)
	{
		const float Filtered = Cabin.Process(OutAudio[I]);
		if (Inputs.bCabin && bFilter) OutAudio[I] = Filtered;
	}
}

UOsdsRoadNoiseComponent::UOsdsRoadNoiseComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	NumChannels = 2;
	bAllowSpatialization = false;
	bAutoActivate = false;
}

void UOsdsRoadNoiseComponent::SetRoadState(const FOsdsRoadNoiseSynth::FInputs& Inputs)
{
	FScopeLock Lock(&InputsLock);
	Latest = Inputs;
}

bool UOsdsRoadNoiseComponent::Init(int32& SampleRate)
{
	SampleRate = FOsdsRoadNoiseSynth::SampleRate;
	NumChannels = 2;
	return true;
}

int32 UOsdsRoadNoiseComponent::OnGenerateAudio(float* OutAudio, int32 NumSamples)
{
	FOsdsRoadNoiseSynth::FInputs Inputs;
	{
		FScopeLock Lock(&InputsLock);
		Inputs = Latest;
	}
	// NumSamples counts every channel's samples.
	Synth.Render(OutAudio, NumSamples / 2, Inputs);
	return NumSamples;
}
