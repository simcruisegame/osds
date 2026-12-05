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

void FOsdsEngineInputGlide::Push(const FOsdsInlineFourSynth::FInputs& In, double Now)
{
	if (bHasLatest)
	{
		// Where the glide is now becomes the start of the next, so a late frame does not jump back;
		// the next glide takes as long as this frame did.
		Prev = At(Now);
		Interval = Now - LatestTime;
		bHasPrev = true;
	}
	Latest = In;
	LatestTime = Now;
	bHasLatest = true;
}

FOsdsInlineFourSynth::FInputs FOsdsEngineInputGlide::At(double Now) const
{
	if (!bHasPrev) return Latest;
	FOsdsInlineFourSynth::FInputs Out = Latest;
	// Over as long as the last frame took (15 to 250 ms), from the last value to the newest.
	const double Span = FMath::Clamp(Interval, 0.015, 0.25);
	const double A = FMath::Clamp((Now - LatestTime) / Span, 0.0, 1.0);
	Out.Rpm = FMath::Lerp(Prev.Rpm, Latest.Rpm, A);
	Out.MotorRpm = FMath::Lerp(Prev.MotorRpm, Latest.MotorRpm, A);
	return Out;
}

void UOsdsEngineSoundComponent::SetEngineState(const FOsdsInlineFourSynth::FInputs& Inputs)
{
	FScopeLock Lock(&InputsLock);
	Glide.Push(Inputs, FPlatformTime::Seconds());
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
		Inputs = Glide.At(FPlatformTime::Seconds());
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
