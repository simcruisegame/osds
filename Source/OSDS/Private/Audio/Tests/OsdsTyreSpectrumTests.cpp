// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"
#include "Audio/OsdsRoadNoiseSynth.h"

#if WITH_DEV_AUTOMATION_TESTS

// The 4.3 tyre sound against measured tyre/road noise (docs/research/tyre-road-noise.md): the octave-band
// shape in the cabin and outside at 100 km/h on asphalt, concrete louder than asphalt, a squeal that only
// starts near the grip limit and stands as a tone, and the 4.2 sound still there behind osds.Audio.TyreSound 0.
namespace OsdsTyreSpectrumTests
{
	using FRoad = FOsdsRoadNoiseSynth;
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter;

	double Db(double Power) { return 10.0 * FMath::LogX(10.0, FMath::Max(Power, 1e-30)); }

	/** Power at one frequency (Goertzel). */
	double Power(const TArray<float>& X, double Hz)
	{
		const double W = UE_DOUBLE_TWO_PI * Hz / FRoad::SampleRate, C = 2.0 * FMath::Cos(W);
		double S1 = 0.0, S2 = 0.0;
		for (const float V : X)
		{
			const double S = V + C * S1 - S2;
			S2 = S1;
			S1 = S;
		}
		return FMath::Max(S1 * S1 + S2 * S2 - C * S1 * S2, 0.0) / FMath::Square(static_cast<double>(X.Num()));
	}

	/** An octave band's power: the mean of 48 log-spaced bins times the band's width. */
	double Octave(const TArray<float>& X, double Centre)
	{
		double Sum = 0.0;
		for (int32 K = 0; K < 48; ++K) Sum += Power(X, Centre * FMath::Pow(2.0, (K + .5) / 48.0 - .5));
		return Sum / 48.0 * Centre * .7071;
	}

	/** Two seconds of the mix (left ear) after one to settle. */
	TArray<float> Listen(const FRoad::FInputs& In, double Seconds = 2.0)
	{
		FRoad Synth;
		TArray<float> Buf, Left;
		Buf.SetNumZeroed(512 * 2);
		const int32 Settle = FRoad::SampleRate, Frames = static_cast<int32>(Seconds * FRoad::SampleRate);
		for (int32 At = 0; At < Settle + Frames; At += 512)
		{
			Synth.Render(Buf.GetData(), 512, In);
			if (At >= Settle) for (int32 I = 0; I < 512; ++I) Left.Add(Buf[I * 2]);
		}
		return Left;
	}

	FRoad::FInputs Asphalt(double Kmh, bool bCabin)
	{
		FRoad::FInputs In;
		In.SpeedMps = Kmh / 3.6;
		In.bCabin = bCabin;
		In.AirSpeedMps = 0.0; // tyres and road only: no wind
		return In;
	}
}

using namespace OsdsTyreSpectrumTests;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTyreSpectrumTest, "OSDS.Audio.TyreSpectrum", OsdsTyreSpectrumTests::Flags)
bool FOsdsTyreSpectrumTest::RunTest(const FString& Parameters)
{
	auto Shape = [this](const TCHAR* Name, const TArray<float>& X, const TArray<double>& Centres, const TArray<double>& Reference,
		double RefCentre, double Tolerance)
	{
		const double Base = Octave(X, RefCentre);
		FString Line;
		for (int32 I = 0; I < Centres.Num(); ++I)
		{
			const double Ours = Db(Octave(X, Centres[I]) / Base);
			Line += FString::Printf(TEXT(" %g:%+.1f(%+.0f)"), Centres[I], Ours, Reference[I]);
			TestTrue(FString::Printf(TEXT("%s: the %g Hz octave %.1f dB, measured %.0f (within %.0f)"), Name, Centres[I], Ours, Reference[I], Tolerance),
				FMath::Abs(Ours - Reference[I]) <= Tolerance);
		}
		AddInfo(FString::Printf(TEXT("%s, octave bands against %g Hz (measured in brackets):%s"), Name, RefCentre, *Line));
	};

	// In the cabin at 100 km/h: the floor's roar near 63 Hz leads, the tread falls about 4 dB an octave above
	// 500 Hz (Bederna and Saemann 2009, Fig. 1, converted to unweighted octaves: an estimate). The 4 kHz value
	// is extrapolated from the figure, so it gets a wider margin.
	Shape(TEXT("cabin 100 km/h"), Listen(Asphalt(100.0, true)), { 31.5, 125.0, 250.0, 500.0, 1000.0, 2000.0 },
		{ -4.0, -8.0, -15.0, -23.0, -27.0, -31.0 }, 63.0, 4.0);
	Shape(TEXT("cabin 100 km/h, 4 kHz"), Listen(Asphalt(100.0, true)), { 4000.0 }, { -36.0 }, 63.0, 6.0);
	// Outside, next to the tyre at 97 km/h on dense asphalt: a peak at 800-1000 Hz, 11 dB down at 2 kHz and 19
	// at 4 kHz (OBSI, Donavan 2006, NITE study, appendix tables; unweighted octaves).
	Shape(TEXT("outside 100 km/h"), Listen(Asphalt(100.0, false)), { 500.0, 2000.0, 4000.0 }, { -2.0, -11.0, -19.0 }, 1000.0, 4.0);

	// Speed: about 32 dB a decade outside (OBSI at 35 and 60 mph, Donavan 2006): 50 to 100 km/h is 9.6 dB.
	{
		auto Total = [](const TArray<float>& X) { double E = 0.0; for (const float V : X) E += V * V; return E; };
		const double Rise = Db(Total(Listen(Asphalt(100.0, false))) / Total(Listen(Asphalt(50.0, false))));
		AddInfo(FString::Printf(TEXT("outside, all bands, 50 to 100 km/h: +%.1f dB (measured about +9.6)"), Rise));
		TestTrue(TEXT("tyre noise rises 7-12 dB from 50 to 100 km/h"), Rise > 7.0 && Rise < 12.0);
	}
	// Concrete is louder than dense asphalt (tined concrete 3.4-7 dB in OBSI, Donavan 2006).
	{
		FRoad::FInputs C = Asphalt(100.0, false);
		C.ConcreteShare = 1.0;
		const double Gain = Db(Octave(Listen(C), 1000.0) / Octave(Listen(Asphalt(100.0, false)), 1000.0));
		AddInfo(FString::Printf(TEXT("concrete over asphalt at 1 kHz: +%.1f dB"), Gain));
		TestTrue(TEXT("concrete 2-7 dB louder at 1 kHz"), Gain > 2.0 && Gain < 7.0);
	}
	// The tread is noise with texture, not a line: no narrow peak stands 10 dB over its third octave (the 4.3
	// tread first rang at v / 5 mm, from three block pitches on a common grid).
	{
		const TArray<float> X = Listen(Asphalt(100.0, false), 1.0);
		double Worst = 0.0, WorstHz = 0.0;
		for (double Hz = 400.0; Hz <= 6000.0; Hz *= 1.01)
		{
			double Around = 0.0;
			for (int32 K = -6; K <= 6; ++K) if (FMath::Abs(K) > 2) Around += Power(X, Hz * FMath::Pow(2.0, K / 36.0));
			const double Ratio = Db(Power(X, Hz) / (Around / 8.0));
			if (Ratio > Worst) { Worst = Ratio; WorstHz = Hz; }
		}
		AddInfo(FString::Printf(TEXT("tread: the strongest narrow peak %.1f dB over its neighbours at %.0f Hz"), Worst, WorstHz));
		TestTrue(TEXT("no tread line 12 dB over its neighbours"), Worst < 12.0);
	}

	// Cornering at 60 km/h: below the limit the tyres add little; past it a tonal squeal.
	{
		auto Corner = [](double S)
		{
			FRoad::FInputs In = Asphalt(60.0, false);
			In.bTyres = true;
			for (int32 W = 0; W < 4; ++W)
			{
				In.Tyres[W].S = S * ((W % 2) ? 1.0 : .8);
				In.Tyres[W].Load = (W % 2) ? 1.4 : .6;
				In.Tyres[W].Slide = In.SpeedMps * .14 * In.Tyres[W].S;
			}
			return In;
		};
		auto Total = [](const TArray<float>& X) { double E = 0.0; for (const float V : X) E += V * V; return E / FMath::Max(X.Num(), 1); };
		const double Straight = Total(Listen(Asphalt(60.0, false)));
		const double Near = Total(Listen(Corner(.85)));
		const double Past = Total(Listen(Corner(1.3)));
		AddInfo(FString::Printf(TEXT("cornering at 60 km/h: s 0.85 %+.1f dB, s 1.3 %+.1f dB over straight"), Db(Near / Straight), Db(Past / Straight)));
		TestTrue(TEXT("at 85 % of the limit the tyres add under 3 dB"), Db(Near / Straight) < 3.0);
		TestTrue(TEXT("past the limit they add 10 dB or more"), Db(Past / Straight) > 10.0);
		// The squeal: a line 10 dB or more over its third octave, its fundamental within 500-1500 Hz
		// (Kitazaki et al., US7672772; squeal peaks 500-1500 Hz), and a harmonic near twice it.
		const TArray<float> X = Listen(Corner(1.3));
		double Best = 0.0, BestHz = 0.0;
		for (double Hz = 400.0; Hz <= 1600.0; Hz += 2.0)
		{
			const double P = Power(X, Hz);
			if (P > Best) { Best = P; BestHz = Hz; }
		}
		double Around = 0.0;
		for (int32 K = -6; K <= 6; ++K) if (FMath::Abs(K) > 2) Around += Power(X, BestHz * FMath::Pow(2.0, K / 36.0));
		const double Tonal = Db(Best / (Around / 8.0));
		double Second = 0.0;
		for (double Hz = 1.9 * BestHz; Hz <= 2.1 * BestHz; Hz += 2.0) Second = FMath::Max(Second, Power(X, Hz));
		double Floor = 0.0;
		for (int32 K = -6; K <= 6; ++K) if (FMath::Abs(K) > 2) Floor += Power(X, 2.0 * BestHz * FMath::Pow(2.0, K / 36.0));
		AddInfo(FString::Printf(TEXT("squeal at %.0f Hz, %.1f dB over its neighbours; second harmonic %.1f dB over its own"), BestHz, Tonal, Db(Second / (Floor / 8.0))));
		TestTrue(TEXT("the squeal sits within 500-1500 Hz"), BestHz >= 500.0 && BestHz <= 1500.0);
		TestTrue(TEXT("the squeal is a tone (10 dB over its neighbours)"), Tonal > 10.0);
		TestTrue(TEXT("with a second harmonic (6 dB over its neighbours)"), Second > 4.0 * Floor / 8.0);
	}

	// The switch: osds.Audio.TyreSound 0 is the 4.2 sound, whose outside tread band is flat to 8 kHz.
	{
		FRoad::FInputs Old = Asphalt(100.0, false);
		Old.Model = 0;
		const TArray<float> X = Listen(Old);
		const double Fall = Db(Octave(X, 4000.0) / Octave(X, 1000.0));
		AddInfo(FString::Printf(TEXT("4.2 sound outside: 4 kHz octave %+.1f dB against 1 kHz"), Fall));
		TestTrue(TEXT("model 0 is still the 4.2 sound (4 kHz within 8 dB of 1 kHz)"), Fall > -8.0);
	}
	return true;
}

#endif
