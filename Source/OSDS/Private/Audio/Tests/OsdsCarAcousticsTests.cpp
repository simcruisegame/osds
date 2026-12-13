// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"
#include "Audio/OsdsCarAcoustics.h"

#if WITH_DEV_AUTOMATION_TESTS

// FOsdsCarAcoustics: outside, the road's reflection (level kept at low frequency, its first dip
// near 1 kHz, the same at both ears); in the cabin, stereo reflections and a tail that dies
// within about 0.1 s, at the dry voice's loudness.
namespace OsdsCarAcousticsTests
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter;
	constexpr int32 Rate = 44100;

	/** Runs In through fresh acoustics in 512-frame blocks; returns interleaved stereo. */
	TArray<float> Run(const TArray<float>& In, bool bCabin)
	{
		FOsdsCarAcoustics Space;
		Space.Configure(Rate);
		TArray<float> Out;
		Out.SetNumZeroed(In.Num() * 2);
		for (int32 At = 0; At < In.Num(); At += 512)
		{
			const int32 N = FMath::Min(512, In.Num() - At);
			Space.Process(In.GetData() + At, Out.GetData() + 2 * At, N, bCabin);
		}
		return Out;
	}

	/** Level (dB) of a sine of Hz in one channel, after the first 0.2 s. */
	double SineDb(const TArray<float>& Stereo, int32 Channel, double Hz)
	{
		const double W = UE_DOUBLE_TWO_PI * Hz / Rate, C = 2.0 * FMath::Cos(W);
		double S1 = 0.0, S2 = 0.0;
		int32 Count = 0;
		for (int32 I = Rate / 5; I < Stereo.Num() / 2; ++I, ++Count)
		{
			const double S = Stereo[2 * I + Channel] + C * S1 - S2;
			S2 = S1;
			S1 = S;
		}
		const double Mag = 2.0 * FMath::Sqrt(FMath::Max(S1 * S1 + S2 * S2 - C * S1 * S2, 0.0)) / Count;
		return 20.0 * FMath::LogX(10.0, FMath::Max(Mag, 1e-12));
	}

	TArray<float> Sine(double Hz, double Seconds = 1.0)
	{
		TArray<float> X;
		X.SetNumUninitialized(static_cast<int32>(Seconds * Rate));
		for (int32 I = 0; I < X.Num(); ++I) X[I] = static_cast<float>(FMath::Sin(UE_DOUBLE_TWO_PI * Hz * I / Rate));
		return X;
	}

	TArray<float> WhiteNoise(double Seconds = 1.0)
	{
		FRandomStream R(17);
		TArray<float> X;
		X.SetNumUninitialized(static_cast<int32>(Seconds * Rate));
		for (float& V : X) V = R.FRandRange(-0.5f, 0.5f);
		return X;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarAcousticsOutsideTest, "OSDS.Audio.Acoustics.Outside", OsdsCarAcousticsTests::Flags)
bool FOsdsCarAcousticsOutsideTest::RunTest(const FString& Parameters)
{
	using namespace OsdsCarAcousticsTests;
	const TArray<float> Low = Run(Sine(100.0), false);
	const TArray<float> Dip = Run(Sine(1000.0), false);
	TestTrue(TEXT("100 Hz keeps its level outside (within 1 dB)"), FMath::Abs(SineDb(Low, 0, 100.0)) < 1.0);
	TestTrue(TEXT("the road's reflection makes a dip near 1 kHz (8 dB or more)"), SineDb(Dip, 0, 1000.0) < -8.0);
	bool bSame = true;
	for (int32 I = 0; I < Low.Num(); I += 2) bSame &= Low[I] == Low[I + 1];
	TestTrue(TEXT("outside, both ears hear the same (the tailpipes are straight ahead of the chase camera)"), bSame);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarAcousticsCabinTest, "OSDS.Audio.Acoustics.Cabin", OsdsCarAcousticsTests::Flags)
bool FOsdsCarAcousticsCabinTest::RunTest(const FString& Parameters)
{
	using namespace OsdsCarAcousticsTests;
	// The impulse response: early energy against the energy after 80 ms.
	TArray<float> Click;
	Click.SetNumZeroed(Rate / 2);
	Click[100] = 1.0f;
	const TArray<float> Ir = Run(Click, true);
	double Early = 0.0, Late = 0.0;
	for (int32 I = 0; I < Ir.Num() / 2; ++I)
	{
		const double E = Ir[2 * I] * Ir[2 * I] + Ir[2 * I + 1] * Ir[2 * I + 1];
		const int32 After = I - 100;
		if (After >= 0 && After < Rate / 50) Early += E;
		else if (After >= Rate * 80 / 1000) Late += E;
	}
	const double DecayDb = 10.0 * FMath::LogX(10.0, FMath::Max(Late, 1e-30) / FMath::Max(Early, 1e-30));
	AddInfo(FString::Printf(TEXT("cabin: energy after 80 ms is %.0f dB below the first 20 ms"), DecayDb));
	TestTrue(TEXT("the cabin's echo dies out (energy after 80 ms 40 dB or more below the first 20 ms)"), DecayDb < -40.0);
	TestTrue(TEXT("the cabin's echo is there (the late energy is not zero)"), Late > 0.0);

	// Noise: the two ears differ, but not by much, and the loudness stays.
	const TArray<float> In = WhiteNoise();
	const TArray<float> Out = Run(In, true);
	double Sl = 0, Sr = 0, Slr = 0, Sin = 0, Peak = 0;
	bool bFinite = true;
	for (int32 I = Rate / 5; I < In.Num(); ++I)
	{
		const double L = Out[2 * I], R = Out[2 * I + 1];
		bFinite &= FMath::IsFinite(L) && FMath::IsFinite(R);
		Sl += L * L; Sr += R * R; Slr += L * R; Sin += In[I] * In[I];
		Peak = FMath::Max(Peak, FMath::Max(FMath::Abs(L), FMath::Abs(R)));
	}
	const double Corr = Slr / FMath::Sqrt(Sl * Sr);
	const double GainDb = 10.0 * FMath::LogX(10.0, 0.5 * (Sl + Sr) / Sin);
	AddInfo(FString::Printf(TEXT("cabin: L/R correlation %.2f, level %+.1f dB, peak %.2f"), Corr, GainDb, Peak));
	TestTrue(TEXT("finite"), bFinite);
	TestTrue(TEXT("the ears hear the cabin differently (correlation below 0.98)"), Corr < 0.98);
	TestTrue(TEXT("but the same engine (correlation above 0.5)"), Corr > 0.5);
	TestTrue(TEXT("the cabin keeps the voice's loudness (within 3 dB)"), FMath::Abs(GainDb) < 3.0);
	TestTrue(TEXT("no clipping (peak below 1)"), Peak < 1.0);
	return true;
}

#endif
