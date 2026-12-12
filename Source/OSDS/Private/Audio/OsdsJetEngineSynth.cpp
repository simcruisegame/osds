// Copyright OSDS contributors. All Rights Reserved.

#include "Audio/OsdsJetEngineSynth.h"

namespace
{
	constexpr double Fs = FOsdsJetEngineSynth::SampleRate;
	/** The inputs glide to a new value over about 60 ms. */
	const double Glide = 1.0 - FMath::Exp(-1.0 / (0.06 * Fs));
}

void FOsdsJetEngineSynth::FFilter::Set(int32 Kind, double Hz, double Q)
{
	// The RBJ audio-EQ cookbook: 0 low-pass, 1 high-pass, 2 band-pass (0 dB peak).
	const double W = 2.0 * UE_DOUBLE_PI * FMath::Clamp(Hz, 10.0, Fs * 0.45) / Fs;
	const double Alpha = FMath::Sin(W) / (2.0 * Q);
	const double Cw = FMath::Cos(W);
	const double A0 = 1.0 + Alpha;
	switch (Kind)
	{
	case 0: B0 = (1.0 - Cw) * 0.5; B1 = 1.0 - Cw; B2 = B0; break;
	case 1: B0 = (1.0 + Cw) * 0.5; B1 = -(1.0 + Cw); B2 = B0; break;
	default: B0 = Alpha; B1 = 0.0; B2 = -Alpha; break;
	}
	B0 /= A0; B1 /= A0; B2 /= A0;
	A1 = -2.0 * Cw / A0;
	A2 = (1.0 - Alpha) / A0;
}

double FOsdsJetEngineSynth::FFilter::Run(double X)
{
	const double Y = B0 * X + B1 * X1 + B2 * X2 - A1 * Y1 - A2 * Y2;
	X2 = X1; X1 = X; Y2 = Y1; Y1 = Y;
	return Y;
}

double FOsdsJetEngineSynth::Noise()
{
	// xorshift32: white noise in [-1, 1].
	Seed ^= Seed << 13;
	Seed ^= Seed >> 17;
	Seed ^= Seed << 5;
	return Seed * (2.0 / 4294967295.0) - 1.0;
}

void FOsdsJetEngineSynth::Render(float* Out, int32 Frames, const FInputs& In)
{
	const double TargetN1 = In.bRunning ? FMath::Clamp(In.N1, 0.0, 1.05) : 0.0;
	const double TargetAir = FMath::Max(In.AirspeedMps, 0.0);
	const double TargetRun = In.bRunning ? 1.0 : 0.0;
	for (int32 I = 0; I < Frames; ++I)
	{
		N1 += (TargetN1 - N1) * Glide;
		Air += (TargetAir - Air) * Glide;
		Run += (TargetRun - Run) * Glide * 0.1;
		if (RetuneCount-- <= 0)
		{
			RetuneCount = 64;
			for (int32 C = 0; C < 2; ++C)
			{
				RoarHigh[C].Set(1, 110.0, 0.7);
				RoarLow[C].Set(0, 450.0 + 3600.0 * N1 * N1, 0.6);
				Rumble[C].Set(0, 70.0 + 50.0 * N1, 0.9);
				Rush[C].Set(2, 900.0 + 6.0 * Air, 0.5);
				FanBand[C].Set(2, FMath::Max(FanBladePassHz * N1, 200.0), 9.0);
			}
		}
		// Slow turbulence in the jet: the roar breathes by about a quarter.
		Turbulence += (Noise() - Turbulence) * 0.0004;
		Wobble += 2.0 * UE_DOUBLE_PI * 0.37 / Fs;
		const double FanHz = FanBladePassHz * N1 * (1.0 + 0.0025 * FMath::Sin(Wobble));
		FanPhase = FMath::Fmod(FanPhase + FanHz / Fs, 1.0);
		ShaftPhase = FMath::Fmod(ShaftPhase + FanHz / 22.0 / Fs, 1.0);

		const double Roar = RoarLevel(N1) * (1.0 + 2.0 * Turbulence) * 0.55;
		const double Whine = WhineLevel(N1) * 0.045 * FMath::SmoothStep(0.05, 0.2, N1);
		// The buzz-saw tones: the fan tips go supersonic near full power.
		const double Buzz = 0.035 * FMath::SmoothStep(0.80, 0.98, N1);
		const double RushLevel = 0.30 * FMath::Square(FMath::Min(Air / 160.0, 1.3));
		const double Tone = Whine * (FMath::Sin(2.0 * UE_DOUBLE_PI * FanPhase) + 0.3 * FMath::Sin(4.0 * UE_DOUBLE_PI * FanPhase));
		double ShaftTone = 0.0;
		for (int32 H = 1; H <= 5; ++H) ShaftTone += FMath::Sin(2.0 * UE_DOUBLE_PI * H * ShaftPhase) / H;
		for (int32 C = 0; C < 2; ++C)
		{
			const double Roared = RoarLow[C].Run(RoarHigh[C].Run(Noise())) * Roar;
			const double Rumbled = Rumble[C].Run(Noise()) * (0.08 + 1.6 * N1 * N1) * 1.4;
			const double Tonal = Tone + FanBand[C].Run(Noise()) * Whine * 2.5 + Buzz * ShaftTone;
			const double Rushed = Rush[C].Run(Noise()) * RushLevel;
			const double Mix = (Roared + Rumbled + Tonal + Rushed) * Run;
			Out[I * 2 + C] = static_cast<float>(FMath::Clamp(Mix / (1.0 + FMath::Abs(Mix)) * 1.4, -1.0, 1.0));
		}
	}
}

UOsdsJetEngineSoundComponent::UOsdsJetEngineSoundComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	NumChannels = 2;
	bAllowSpatialization = false;
	bAutoActivate = false;
}

void UOsdsJetEngineSoundComponent::SetState(const FOsdsJetEngineSynth::FInputs& Inputs)
{
	FScopeLock Lock(&InputsLock);
	Latest = Inputs;
}

bool UOsdsJetEngineSoundComponent::Init(int32& SampleRate)
{
	SampleRate = FOsdsJetEngineSynth::SampleRate;
	NumChannels = 2;
	return true;
}

int32 UOsdsJetEngineSoundComponent::OnGenerateAudio(float* OutAudio, int32 NumSamples)
{
	FOsdsJetEngineSynth::FInputs In;
	{
		FScopeLock Lock(&InputsLock);
		In = Latest;
	}
	Synth.Render(OutAudio, NumSamples / 2, In);
	return NumSamples;
}
