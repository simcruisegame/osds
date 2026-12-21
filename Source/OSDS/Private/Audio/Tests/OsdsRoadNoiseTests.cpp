// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"
#include "Audio/OsdsRoadNoiseSynth.h"

#if WITH_DEV_AUTOMATION_TESTS

// godot-final checks/RoadNoiseCheck.gd, ported: headroom, levels rising with speed, the
// tyre layer's onset, loudness and squeal band, no tyre sound on gravel, the road
// unchanged while no tyre slips, and the cabin filter.
namespace OsdsRoadNoiseTests
{
	using FRoad = FOsdsRoadNoiseSynth;
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter;

	struct FStats { double Peak = 0.0, Rms = 0.0; bool bFinite = true; };

	/** One second, in the 367/368-frame chunks the Godot check used; stereo. */
	template <typename RenderFn>
	FStats Measure(RenderFn Render, int32 Frames = 22050)
	{
		FStats Out;
		TArray<float> Buffer;
		double Energy = 0.0;
		int32 Done = 0, Chunk = 0;
		while (Done < Frames)
		{
			const int32 N = FMath::Min(Chunk++ % 2 == 0 ? 368 : 367, Frames - Done);
			Buffer.SetNumZeroed(N * 2);
			Render(Buffer.GetData(), N);
			for (const float V : Buffer)
			{
				if (!FMath::IsFinite(V)) { Out.bFinite = false; continue; }
				Out.Peak = FMath::Max(Out.Peak, static_cast<double>(FMath::Abs(V)));
				Energy += V * V;
			}
			Done += N;
		}
		Out.Rms = FMath::Sqrt(Energy / (2.0 * Frames));
		return Out;
	}

	double Db(double Rms) { return 20.0 * FMath::LogX(10.0, FMath::Max(Rms, 1e-9)); }

	/** Amplitude of one frequency (Goertzel). */
	double Magnitude(const TArray<float>& X, double Hz)
	{
		const double W = UE_DOUBLE_TWO_PI * Hz / FRoad::SampleRate, C = 2.0 * FMath::Cos(W);
		double S1 = 0.0, S2 = 0.0;
		for (const float V : X)
		{
			const double S = V + C * S1 - S2;
			S2 = S1;
			S1 = S;
		}
		return FMath::Sqrt(FMath::Max(S1 * S1 + S2 * S2 - C * S1 * S2, 0.0)) / X.Num();
	}

	FRoad::FInputs Road(double Speed, double Grip, double Bump, double Contact = 1.0)
	{
		FRoad::FInputs In;
		In.SpeedMps = Speed;
		In.Grip = Grip;
		In.Bump = Bump;
		In.Contact = Contact;
		return In;
	}

	void SetTyres(FRoad::FInputs& In, double S, double Slide, double Load = 1.0)
	{
		In.bTyres = true;
		for (FRoad::FTyre& T : In.Tyres) { T.S = S; T.Load = Load; T.Slide = Slide; }
	}
}

using namespace OsdsRoadNoiseTests;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoadNoiseTest, "OSDS.Audio.RoadNoise", OsdsRoadNoiseTests::Flags)
bool FOsdsRoadNoiseTest::RunTest(const FString& Parameters)
{
	auto Report = [this](const FString& Name, const FStats& S)
	{
		AddInfo(FString::Printf(TEXT("%-28s peak %.3f rms %.4f (%.1f dBFS)"), *Name, S.Peak, S.Rms, Db(S.Rms)));
		TestTrue(Name + TEXT(": finite samples"), S.bFinite);
		TestTrue(FString::Printf(TEXT("%s: headroom (peak %.3f under .95)"), *Name, S.Peak), S.Peak < .95);
	};

	// The road on asphalt rises with speed; in the cabin at 30 m/s it sits near -26 dBFS before its bus
	// (the 2.x level was -16: a 1-2 kHz tyre hiss at full level inside; now the hiss is 9 dB down and
	// the low roar leads, as in a real cabin).
	// The 4.3 sound (osds.Audio.TyreSound 1) carries the floor's roar below 100 Hz, as a real cabin: about
	// -19 dBFS unweighted at 30 m/s, while in dB(A) it sits 3-4 dB under the 4.2 level (OSDS.Audio.TyreSpectrum checks its shape).
	for (const int32 Model : { 0, 1 })
	{
		FRoad Noise;
		double Last = -1.0;
		for (const double Speed : { 0.0, 10.0, 20.0, 30.0, 45.0 })
		{
			FRoad::FInputs In = Road(Speed, 1.0, 0.0);
			In.Model = Model;
			const FStats S = Measure([&](float* B, int32 N) { Noise.RenderRoad(B, N, In); });
			Report(FString::Printf(TEXT("road asphalt %2.0f m/s, model %d"), Speed, Model), S);
			TestTrue(FString::Printf(TEXT("asphalt louder at %.0f m/s"), Speed), S.Rms > Last);
			Last = S.Rms;
			if (Speed == 30.0)
			{
				const double Want = Model == 0 ? -26.0 : -19.0;
				TestTrue(FString::Printf(TEXT("asphalt at 30 m/s in the cabin near %.0f dBFS (%.1f)"), Want, Db(S.Rms)), FMath::Abs(Db(S.Rms) - Want) < 3.0);
			}
			if (Speed == 45.0)
			{
				TestTrue(FString::Printf(TEXT("asphalt at 45 m/s clear of the limiter (peak %.3f under .6)"), S.Peak), S.Peak < .6);
			}
		}
		Report(TEXT("road gravel 20 m/s"), Measure([&](float* B, int32 N) { Noise.RenderRoad(B, N, Road(20.0, .76, .2)); }));
		Report(TEXT("road verge 45 m/s bump 1"), Measure([&](float* B, int32 N) { Noise.RenderRoad(B, N, Road(45.0, .65, 1.0)); }));
		Report(TEXT("road airborne 30 m/s"), Measure([&](float* B, int32 N) { Noise.RenderRoad(B, N, Road(30.0, 1.0, 0.0, 0.0)); }));
	}

	// The tyre layer: silent below the scrub onset, at least -22 dBFS just past the plateau,
	// louder as slip grows; a squeal in the 500-1300 Hz band.
	{
		FRoad Noise;
		TArray<double> Levels;
		for (const double S : { .5, .8, 1.0, 1.1, 1.5, 2.0 })
		{
			FRoad::FInputs In;
			SetTyres(In, S, 3.0 + 6.0 * FMath::Max(S - 1.0, 0.0));
			const FStats St = Measure([&](float* B, int32 N) { Noise.RenderTyres(B, N, In.Tyres, 1.0); });
			Report(FString::Printf(TEXT("tyres s %.1f"), S), St);
			Levels.Add(St.Rms);
		}
		TestTrue(FString::Printf(TEXT("tyres silent at s 0.5 (%.1f dBFS)"), Db(Levels[0])), Db(Levels[0]) < -40.0);
		TestTrue(FString::Printf(TEXT("tyres at least -22 dBFS at s 1.1 (%.1f)"), Db(Levels[3])), Db(Levels[3]) >= -22.0);
		for (int32 I = 1; I < Levels.Num(); ++I)
		{
			TestTrue(FString::Printf(TEXT("tyres not quieter at the larger slip %d"), I), Levels[I] >= Levels[I - 1] * .97);
		}
		FRoad::FInputs Squeal;
		SetTyres(Squeal, 1.5, 8.0);
		TArray<float> Buf;
		Buf.SetNumZeroed(8192 * 2);
		Noise.RenderTyres(Buf.GetData(), 8192, Squeal.Tyres, 1.0);
		Noise.RenderTyres(Buf.GetData(), 8192, Squeal.Tyres, 1.0);
		TArray<float> Left;
		for (int32 I = 0; I < 8192; ++I) Left.Add(Buf[I * 2]);
		double Best = 0.0, BestHz = 0.0;
		for (double Hz = 100.0; Hz <= 4000.0; Hz += 25.0)
		{
			const double M = Magnitude(Left, Hz);
			if (M > Best) { Best = M; BestHz = Hz; }
		}
		AddInfo(FString::Printf(TEXT("squeal spectral peak %.0f Hz at s 1.5, 8 m/s sliding"), BestHz));
		TestTrue(TEXT("squeal peak within 500-1300 Hz"), BestHz >= 500.0 && BestHz <= 1300.0);
	}

	// No tyre sound on gravel; with no tyre slipping, the road is sample for sample the same.
	{
		FRoad WithTyres, Without;
		FRoad::FInputs Loose = Road(20.0, .76, .2);
		SetTyres(Loose, 2.0, 8.0);
		const FStats A = Measure([&](float* B, int32 N) { WithTyres.RenderRoad(B, N, Loose); });
		const FStats Bs = Measure([&](float* B, int32 N) { Without.RenderRoad(B, N, Road(20.0, .76, .2)); });
		TestTrue(FString::Printf(TEXT("no tyre layer on gravel (%.5f vs %.5f)"), A.Rms, Bs.Rms), FMath::Abs(A.Rms - Bs.Rms) < 1e-6);
		FRoad P, Q;
		FRoad::FInputs Gripping = Road(30.0, 1.0, .1);
		SetTyres(Gripping, .3, 1.0);
		bool bSame = true;
		TArray<float> X, Y;
		for (int32 Chunk = 0; Chunk < 12; ++Chunk)
		{
			X.SetNumZeroed(368 * 2);
			Y.SetNumZeroed(368 * 2);
			P.RenderRoad(X.GetData(), 368, Gripping);
			Q.RenderRoad(Y.GetData(), 368, Road(30.0, 1.0, .1));
			bSame &= X == Y;
		}
		TestTrue(TEXT("the road is unchanged while no tyre is past its scrub onset"), bSame);
	}

	// Wind rises with speed, limited below .85.
	{
		FRoad Noise;
		double Last = -1.0;
		for (const double Speed : { 0.0, 15.0, 30.0, 45.0 })
		{
			const FStats S = Measure([&](float* B, int32 N) { Noise.RenderWind(B, N, Speed); });
			Report(FString::Printf(TEXT("wind %2.0f m/s"), Speed), S);
			TestTrue(FString::Printf(TEXT("wind louder at %.0f m/s"), Speed), S.Rms > Last);
			Last = S.Rms;
		}
	}

	// Wind is a soft rush, not a hiss: at 108 km/h its 2.5-4 kHz band is 20 dB or more below its
	// 100-400 Hz band (the 2.x wind was about 17 dB: harsh on the ears). Cabin wind noise does
	// reach about 2.5 kHz (Acta Acustica 5, 2021), so not darker than that.
	{
		FRoad Noise;
		TArray<float> Stereo, Left;
		Stereo.SetNumZeroed(22050 * 2);
		Noise.RenderWind(Stereo.GetData(), 11025, 30.0);  // settle
		Noise.RenderWind(Stereo.GetData(), 22050, 30.0);
		for (int32 I = 0; I < 22050; ++I) Left.Add(Stereo[2 * I]);
		auto Band = [&Left](double From, double To, double Step)
		{
			double Sum = 0.0;
			int32 N = 0;
			for (double Hz = From; Hz <= To; Hz += Step, ++N) Sum += FMath::Square(Magnitude(Left, Hz));
			return Sum / FMath::Max(N, 1);
		};
		const double TrebleDb = 10.0 * FMath::LogX(10.0, Band(2500.0, 4000.0, 75.0) / FMath::Max(Band(100.0, 400.0, 15.0), 1e-20));
		AddInfo(FString::Printf(TEXT("wind at 30 m/s: 2.5-4 kHz is %.0f dB below 100-400 Hz"), -TrebleDb));
		TestTrue(TEXT("wind treble 20 dB or more below its body"), TrebleDb < -20.0);
	}

	// The mix: the cabin takes the treble off, outside keeps it; road and wind together stay
	// within the Godot level plan (road .358 + wind .019 at their peaks).
	{
		FRoad Inside, Outside;
		FRoad::FInputs In = Road(30.0, 1.0, 0.0);
		In.bCabin = true;
		FRoad::FInputs Out = In;
		Out.bCabin = false;
		TArray<float> A, B;
		A.SetNumZeroed(22050 * 2);
		B.SetNumZeroed(22050 * 2);
		Inside.Render(A.GetData(), 22050, In);
		Outside.Render(B.GetData(), 22050, Out);
		TArray<float> AL, BL;
		for (int32 I = 0; I < 22050; ++I) { AL.Add(A[I * 2]); BL.Add(B[I * 2]); }
		const double Ratio = Magnitude(AL, 5000.0) / FMath::Max(Magnitude(BL, 5000.0), 1e-12);
		AddInfo(FString::Printf(TEXT("cabin / outside at 5 kHz: %.1f dB"), Db(Ratio)));
		TestTrue(TEXT("the cabin is at least 12 dB down at 5 kHz"), Db(Ratio) < -12.0);
		float Peak = 0.f;
		for (const float V : B) Peak = FMath::Max(Peak, FMath::Abs(V));
		TestTrue(FString::Printf(TEXT("the mixed road and wind stay under .40 (%.3f)"), Peak), Peak < .40f);
	}
	// The structure-borne layers: the tyre cavity's hum in the cabin, and the joints of a concrete road.
	{
		auto Left = [](FRoad::FInputs In, int32 Frames)
		{
			FRoad Synth;
			TArray<float> Buf, L;
			Buf.SetNumZeroed(Frames * 2);
			for (int32 At = 0; At < Frames; At += 368) Synth.Render(Buf.GetData() + At * 2, FMath::Min(368, Frames - At), In);
			for (int32 I = Frames / 4; I < Frames; ++I) L.Add(Buf[I * 2]);
			return L;
		};
		FRoad::FInputs In = Road(25.0, 1.0, 0.0);
		In.bCabin = true;
		In.TyreRadiusM = 0.3;
		const double Hz = FRoad::CavityHz(0.3);
		const TArray<float> X = Left(In, 44100);
		double Side = 0.0;
		for (const double D : { -70.0, -50.0, 50.0, 70.0 }) Side += 0.25 * Magnitude(X, Hz + D);
		double Peak = 0.0;
		for (double F = Hz - 8.0; F <= Hz + 8.0; F += 2.0) Peak = FMath::Max(Peak, Magnitude(X, F));
		AddInfo(FString::Printf(TEXT("cabin at 25 m/s: the tyre cavity at %.0f Hz %.1f dB over its sides"), Hz, Db(Peak / FMath::Max(Side, 1e-12))));
		TestTrue(TEXT("the tyre cavity's hum stands 6 dB over its sides in the cabin"), Peak > 2.0 * Side);

		FRoad::FInputs Concrete = Road(20.0, 1.0, 0.0);
		Concrete.bCabin = true;
		Concrete.ConcreteShare = 1.0;
		Concrete.WheelbaseM = 2.3;
		FRoad::FInputs Asphalt = Concrete;
		Asphalt.ConcreteShare = 0.0;
		const TArray<float> C = Left(Concrete, 88200), A = Left(Asphalt, 88200);
		AddInfo(FString::Printf(TEXT("concrete / asphalt at 70 Hz (the joints' knock): %.1f dB"), Db(Magnitude(C, 70.0) / FMath::Max(Magnitude(A, 70.0), 1e-12))));
		TestTrue(TEXT("concrete joints knock (6 dB more at 70 Hz than asphalt)"), Magnitude(C, 70.0) > 2.0 * Magnitude(A, 70.0));
	}
	return true;
}

#endif
