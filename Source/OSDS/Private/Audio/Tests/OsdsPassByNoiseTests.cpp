// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Audio/OsdsPassByNoise.h"
#include "Audio/OsdsRoadNoiseSynth.h"

namespace
{
	constexpr EAutomationTestFlags PassByFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter;

	double Rms(const TArray<float>& X)
	{
		double Sum = 0.0;
		for (const float V : X) Sum += static_cast<double>(V) * V;
		return FMath::Sqrt(Sum / FMath::Max(X.Num(), 1));
	}

	/** The share of the energy that jumps from one sample to the next: higher is a brighter sound. */
	double Brightness(const TArray<float>& X)
	{
		double Sum = 0.0;
		for (int32 I = 1; I < X.Num(); ++I) Sum += FMath::Square(static_cast<double>(X[I]) - X[I - 1]);
		return FMath::Sqrt(Sum / FMath::Max(X.Num(), 1)) / FMath::Max(Rms(X), 1e-9);
	}

	TArray<float> PassBy(const FOsdsPassBySynth::FInputs& In)
	{
		FOsdsPassBySynth Synth;
		TArray<float> Out;
		Out.SetNumZeroed(FOsdsPassBySynth::SampleRate);
		Synth.Render(Out.GetData(), Out.Num(), In); // settle
		Synth.Render(Out.GetData(), Out.Num(), In);
		return Out;
	}

	TArray<float> Road(const FOsdsRoadNoiseSynth::FInputs& In)
	{
		FOsdsRoadNoiseSynth Synth;
		TArray<float> Out;
		Out.SetNumZeroed(FOsdsRoadNoiseSynth::SampleRate * 2);
		Synth.RenderRoad(Out.GetData(), FOsdsRoadNoiseSynth::SampleRate, In);
		Synth.RenderRoad(Out.GetData(), FOsdsRoadNoiseSynth::SampleRate, In);
		return Out;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPassByNoiseTest, "OSDS.Audio.PassBy", PassByFlags)
bool FOsdsPassByNoiseTest::RunTest(const FString&)
{
	FOsdsPassBySynth::FInputs In;
	TestTrue(TEXT("a standing car is silent"), Rms(PassBy(In)) < 1e-6);
	double Last = 0.0;
	for (const double Speed : { 8.0, 15.0, 30.0, 60.0 })
	{
		In.SpeedMps = Speed;
		const TArray<float> X = PassBy(In);
		float Peak = 0.f;
		for (const float V : X) Peak = FMath::Max(Peak, FMath::Abs(V));
		AddInfo(FString::Printf(TEXT("pass-by %2.0f m/s: rms %.4f peak %.3f"), Speed, Rms(X), Peak));
		TestTrue(TEXT("louder with speed"), Rms(X) > Last);
		TestTrue(TEXT("headroom"), FMath::IsFinite(Peak) && Peak < 0.95f);
		Last = Rms(X);
	}
	In.SpeedMps = 25.0;
	const TArray<float> Dry = PassBy(In);
	In.ClosingMps = 25.0;
	const TArray<float> Coming = PassBy(In);
	In.ClosingMps = -25.0;
	const TArray<float> Going = PassBy(In);
	TestTrue(TEXT("coming is higher than going"), Brightness(Coming) > Brightness(Going));
	TestTrue(TEXT("Doppler at 25 m/s is 8 %"), FMath::IsNearlyEqual(FOsdsPassBySynth::Doppler(25.0), 1.0786, 1e-3));
	In.ClosingMps = 0.0;
	In.Wet = 1.0;
	const TArray<float> Wet = PassBy(In);
	TestTrue(TEXT("a wet road is louder"), Rms(Wet) > Rms(Dry));
	TestTrue(TEXT("and hisses"), Brightness(Wet) > Brightness(Dry));
	In.Wet = 0.0;
	In.bCabin = true;
	TestTrue(TEXT("a closed car muffles it"), Rms(PassBy(In)) < 0.6 * Rms(Dry));
	In.bOn = false;
	TestTrue(TEXT("switched off it fades out"), Rms(PassBy(In)) < 1e-6);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWetRoadSoundTest, "OSDS.Audio.WetRoad", PassByFlags)
bool FOsdsWetRoadSoundTest::RunTest(const FString&)
{
	FOsdsRoadNoiseSynth::FInputs In;
	In.SpeedMps = 25.0;
	const TArray<float> Dry = Road(In);
	In.Wet = 1.0;
	const TArray<float> Wet = Road(In);
	// Louder where the water acts, above about 1 kHz (the first difference's level): since 4.3 the cabin's
	// level is mostly the floor's roar below 100 Hz, which water does not change.
	const double WetHigh = Brightness(Wet) * Rms(Wet), DryHigh = Brightness(Dry) * Rms(Dry);
	TestTrue(FString::Printf(TEXT("a wet road is louder in the cabin above 1 kHz (%.5f, dry %.5f)"), WetHigh, DryHigh), WetHigh > 1.02 * DryHigh);
	TestTrue(TEXT("and brighter"), Brightness(Wet) > 1.1 * Brightness(Dry));
	In.SpeedMps = 0.0;
	const TArray<float> StandingWet = Road(In);
	In.Wet = 0.0;
	const TArray<float> Standing = Road(In);
	TestTrue(TEXT("standing on a wet road adds nothing"), FMath::Abs(Rms(StandingWet) - Rms(Standing)) < 1e-6);

	// The same slide squeals on a dry road and hardly on a wet one.
	FOsdsRoadNoiseSynth::FInputs Slide;
	Slide.SpeedMps = 12.0;
	Slide.bTyres = true;
	for (FOsdsRoadNoiseSynth::FTyre& T : Slide.Tyres) { T.S = 1.5; T.Load = 1.0; T.Slide = 6.0; }
	const double Squeal = Rms(Road(Slide));
	Slide.Wet = 1.0;
	const double Slither = Rms(Road(Slide));
	TestTrue(FString::Printf(TEXT("little squeal in the wet (%.4f, dry %.4f)"), Slither, Squeal), Slither < 0.6 * Squeal);
	return true;
}

#endif
