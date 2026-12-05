// Copyright OSDS contributors. All Rights Reserved.

#include "Audio/OsdsRoadNoiseSynth.h"

namespace
{
	double SmoothStep(double A, double B, double X)
	{
		const double T = FMath::Clamp((X - A) / (B - A), 0.0, 1.0);
		return T * T * (3.0 - 2.0 * T);
	}

	/** The Godot LCG: next state and white noise in -1..1. */
	double Next(int64& State)
	{
		State = (State * 1664525 + 1013904223) & 0x7fffffff;
		return static_cast<double>(State) / 1073741824.0 - 1.0;
	}

	// Layer gains (RoadNoise.gd, set by checks/RoadNoiseCheck.gd).
	constexpr double HissGain = .72, CrunchGain = .55, RumbleGain = 9.0, WindGain = 2.7;
	constexpr double PavedGrip = .92, GravelGrip = .70;
	constexpr double ScrubFromS = .6, SquealFullS = 1.4, SkidFullS = 2.5;
	constexpr double SquealBaseHz = 550.0, SquealHzPerMps = 15.0; // the owner heard 700 + 25/(m/s) as too high (estimate)
	constexpr double ScrubGain = 1.0, SquealGain = 1.6, SkidGain = .3; // squeal 2.0 at Q 8; a wider band passes more noise
	constexpr double TyreLooseGrip = .80, TyrePavedGrip = .95;
}

void FOsdsCabinFilter::Set(double CutoffHz, double Rate, double Q)
{
	const double W0 = UE_DOUBLE_TWO_PI * CutoffHz / Rate, C = FMath::Cos(W0), Alpha = FMath::Sin(W0) / (2.0 * Q);
	const double A0 = 1.0 + Alpha;
	B0 = (1.0 - C) * 0.5 / A0;
	B1 = (1.0 - C) / A0;
	B2 = B0;
	A1 = -2.0 * C / A0;
	A2 = (1.0 - Alpha) / A0;
}

float FOsdsCabinFilter::Process(float X)
{
	const double Y = B0 * X + B1 * X1 + B2 * X2 - A1 * Y1 - A2 * Y2;
	X2 = X1;
	X1 = X;
	Y2 = Y1;
	Y1 = Y;
	return static_cast<float>(Y);
}

FOsdsRoadNoiseSynth::FOsdsRoadNoiseSynth() = default;

void FOsdsRoadNoiseSynth::Render(float* Out, int32 Frames, const FInputs& In)
{
	if (Frames < 1) return;
	if (!bCabinFilterSet)
	{
		Cabin[0].Set(CabinCutoffHz, SampleRate);
		Cabin[1].Set(CabinCutoffHz, SampleRate);
		bCabinFilterSet = true;
	}
	RoadScratch.SetNumUninitialized(Frames * 2, EAllowShrinking::No);
	WindScratch.SetNumUninitialized(Frames * 2, EAllowShrinking::No);
	RenderRoad(RoadScratch.GetData(), Frames, In);
	RenderWind(WindScratch.GetData(), Frames, In.AirSpeedMps >= 0.0 ? In.AirSpeedMps : In.SpeedMps);
	for (int32 I = 0; I < Frames * 2; ++I)
	{
		const float Mixed = static_cast<float>(RoadScratch[I] * RoadBus + WindScratch[I] * WindBus);
		// The filter runs always (so switching view does not click on stale state).
		const float Filtered = Cabin[I & 1].Process(Mixed);
		Out[I] = In.bCabin ? Filtered : Mixed;
	}
}

void FOsdsRoadNoiseSynth::RenderRoad(float* Out, int32 Frames, const FInputs& In)
{
	if (Frames < 1) return;
	FMemory::Memzero(Out, sizeof(float) * Frames * 2);
	const double Speed = FMath::Abs(In.SpeedMps);
	const double Grip = In.Grip, Contact = In.Contact;
	const double Paved = SmoothStep(GravelGrip, PavedGrip, Grip);
	const bool bTyre = In.bTyres && RenderTyres(Out, Frames, In.Tyres, SmoothStep(TyreLooseGrip, TyrePavedGrip, Grip) * Contact);
	const double Loose = 1.0 - Paved;
	const double Offroad = 1.0 - SmoothStep(.62, GravelGrip, Grip);
	const double Pace = FMath::Clamp(Speed / 35.0, 0.0, 1.3);
	// Pass-by tyre noise rises about 30 dB per decade of speed: amplitude ~ v^1.5.
	// Concrete rolls louder and brighter than asphalt: tined concrete measures about 3-5 dB over
	// dense-graded asphalt at the tyre (FHWA on-board sound intensity studies); +3 dB here, the
	// low end, for any concrete under the tyres.
	const double Concrete = FMath::Clamp(In.ConcreteShare, 0.0, 1.0);
	// The cabin hears the tread's airborne hiss through glass and seals, 12 dB down (estimate): inside, the
	// structure-borne roar near 100 Hz leads (arXiv 2207.02120), not a 1-2 kHz hiss.
	const double HissTarget = (.04 + .96 * FMath::Pow(Pace, 1.5)) * (1.0 - .45 * Loose) * (1.0 + .41 * Concrete) * Contact * (In.bCabin ? .25 : 1.0);
	const double CrunchTarget = SmoothStep(.5, 8.0, Speed) * (.35 + .65 * FMath::Clamp(Speed / 22.0, 0.0, 1.0)) * Loose * Contact;
	const double RumbleTarget = FMath::Clamp(.28 * Offroad * SmoothStep(.5, 6.0, Speed) + 1.2 * In.Bump, 0.0, 1.0) * Contact;
	const double CutoffTarget = (400.0 + 5.0 * Speed) * (1.0 - .35 * Loose) * (1.0 + .15 * Concrete);
	HissCutoff += (CutoffTarget - HissCutoff) * .3;
	const double F = 2.0 * FMath::Sin(UE_DOUBLE_PI * HissCutoff / SampleRate);
	const double Smoothing = 1.0 - FMath::Exp(-1.0 / (SampleRate * .04));
	const double CrunchDecay = FMath::Exp(-1.0 / (SampleRate * .0055));
	// The structure-borne layers (levels are estimates; the cabin hears them most, the outside a little).
	const double Pickup = In.bCabin ? 1.0 : 0.45;
	const double Sealed = Paved * Contact;
	const double CavityTarget = .08 * Pickup * FMath::Pow(Pace, 1.3) * Sealed;
	const double RoarTarget = .40 * Pickup * FMath::Pow(Pace, 1.5) * (.6 + .4 * FMath::Max(Concrete, In.Bump)) * Contact;
	auto BandPass = [](double Hz, double Q, double* C)
	{
		const double W = UE_DOUBLE_TWO_PI * Hz / SampleRate, A = FMath::Sin(W) / (2.0 * Q), N = 1.0 + A;
		C[0] = A / N; C[1] = -2.0 * FMath::Cos(W) / N; C[2] = (1.0 - A) / N;
	};
	// The cavity mode splits a little as the tyre turns (the forward and backward waves), two narrow peaks.
	const double CavityBase = CavityHz(In.TyreRadiusM);
	double CavC[2][3], RoarC[3];
	BandPass(CavityBase * (1.0 - .004 * Speed / 10.0), 14.0, CavC[0]);
	BandPass(CavityBase * (1.0 + .004 * Speed / 10.0), 14.0, CavC[1]);
	BandPass(85.0, .8, RoarC);
	auto Run = [](double X, const double* C, double* Z)
	{
		// Z: x1, x2, y1, y2 (band-pass: b0 = a, b1 = 0, b2 = -a).
		const double Y = C[0] * (X - Z[1]) - C[1] * Z[2] - C[2] * Z[3];
		Z[1] = Z[0]; Z[0] = X; Z[3] = Z[2]; Z[2] = Y;
		return Y;
	};
	// Concrete joints: each axle thumps as it crosses one (a 70 Hz knock with a short click).
	const bool bJoints = Concrete > .5 && Contact > .5 && Speed > 2.0;
	const double ThumpDecay = FMath::Exp(-1.0 / (SampleRate * .035));
	const double ThumpLevel = .5 * Pickup * FMath::Pow(FMath::Clamp(Speed / 30.0, 0.0, 1.3), .8);
	const double Wheelbase = FMath::Clamp(In.WheelbaseM, 1.5, 4.0);
	const double WheelHz = Speed / (UE_DOUBLE_TWO_PI * FMath::Clamp(In.TyreRadiusM, 0.2, 0.5));
	const int64 EventThreshold = static_cast<int64>((25.0 + 4.5 * Speed) / SampleRate * 2147483647.0);
	for (int32 I = 0; I < Frames; ++I)
	{
		Hiss += (HissTarget - Hiss) * Smoothing;
		Crunch += (CrunchTarget - Crunch) * Smoothing;
		Rumble += (RumbleTarget - Rumble) * Smoothing;
		Cavity += (CavityTarget - Cavity) * Smoothing;
		Roar += (RoarTarget - Roar) * Smoothing;
		Travelled += Speed / SampleRate;
		if (!bJoints) { NextJoint = Travelled + SlabM * .5; RearJoint = -1.0; }
		else
		{
			if (Travelled >= NextJoint) { ThumpEnv = ThumpLevel; ThumpPhase = 0.0; RearJoint = NextJoint + Wheelbase; NextJoint += SlabM; }
			if (RearJoint > 0.0 && Travelled >= RearJoint) { ThumpEnv = ThumpLevel * .85; ThumpPhase = 0.0; RearJoint = -1.0; }
		}
		ThumpPhase += 70.0 / SampleRate;
		ThumpEnv *= ThumpDecay;
		const double Thump = ThumpEnv * (FMath::Sin(UE_DOUBLE_TWO_PI * ThumpPhase) + (ThumpPhase < .15 ? .3 * Next(RoadRandom) : 0.0));
		WheelPhase = FMath::Fmod(WheelPhase + WheelHz / SampleRate, 1.0);
		const double Turn = 1.0 + .06 * FMath::Sin(UE_DOUBLE_TWO_PI * WheelPhase);
		const double Hum = 6.0 * Cavity * (Run(Next(RoadRandom), CavC[0], CavityZ[0]) + Run(Next(RoadRandom), CavC[1], CavityZ[1]));
		const double Low = 2.5 * Roar * Run(Next(RoadRandom), RoarC, RoarZ);
		const double Wl = Next(RoadRandom);
		const double Wr = Next(RoadRandom);
		// Independent left and right white noise through a broad state-variable band-pass (Q about 0.6).
		BandLLow += F * BandL; BandL += F * (Wl - BandLLow - 1.6 * BandL);
		BandRLow += F * BandR; BandR += F * (Wr - BandRLow - 1.6 * BandR);
		// Gravel: Poisson bursts of low-passed noise.
		Next(RoadRandom);
		if (RoadRandom < EventThreshold)
		{
			CrunchEnv = FMath::Max(CrunchEnv, .35 + .65 * static_cast<double>(RoadRandom) / static_cast<double>(FMath::Max<int64>(EventThreshold, 1)));
		}
		CrunchEnv *= CrunchDecay;
		const double Grain = Next(RoadRandom) * CrunchEnv;
		CrunchLow += .33 * (Grain - CrunchLow);
		// Rumble: white noise through two one-pole low-passes at 60 Hz.
		RumbleA += .0171 * (Next(RoadRandom) - RumbleA);
		RumbleB += .0171 * (RumbleA - RumbleB);
		const double Shared = CrunchLow * Crunch * CrunchGain + RumbleB * Rumble * RumbleGain + Hum + Low + Thump;
		double L = BandL * Hiss * HissGain * Turn + Shared;
		double R = BandR * Hiss * HissGain * Turn + Shared;
		if (bTyre)
		{
			L += Out[I * 2];
			R += Out[I * 2 + 1];
		}
		Out[I * 2] = static_cast<float>(.9 * FMath::Tanh(L / .9));
		Out[I * 2 + 1] = static_cast<float>(.9 * FMath::Tanh(R / .9));
	}
}

bool FOsdsRoadNoiseSynth::RenderTyres(float* Out, int32 Frames, const FTyre* Tyres, double Paved)
{
	double SideScrub[2] = {}, SideSqueal[2] = {}, SideSkid[2] = {};
	double HzSum = 0.0, HzWeight = 0.0, SlideSum = 0.0, SlideWeight = 0.0;
	for (int32 W = 0; W < 4; ++W)
	{
		const double S = Tyres[W].S, Load = FMath::Clamp(Tyres[W].Load, 0.0, 2.0), Slide = Tyres[W].Slide;
		const double A = SmoothStep(ScrubFromS, 1.0, S) * Load * SmoothStep(.3, 2.0, Slide) * Paved;
		if (A <= 0.0) continue;
		const double Tone = SmoothStep(1.0, SquealFullS, S);
		const double Skid = SmoothStep(SquealFullS, SkidFullS, S);
		SideScrub[W % 2] += A * (1.0 - .6 * Tone) * .5;
		SideSqueal[W % 2] += A * Tone * .5;
		SideSkid[W % 2] += A * Skid * .5;
		HzSum += A * Tone * (SquealBaseHz + SquealHzPerMps * Slide);
		HzWeight += A * Tone;
		SlideSum += A * Slide;
		SlideWeight += A;
	}
	// Each side's tyres in their channel, half their level in the other.
	const double TargetScrub[2] = { (SideScrub[0] + .5 * SideScrub[1]) / 1.5, (SideScrub[1] + .5 * SideScrub[0]) / 1.5 };
	const double TargetSqueal[2] = { (SideSqueal[0] + .5 * SideSqueal[1]) / 1.5, (SideSqueal[1] + .5 * SideSqueal[0]) / 1.5 };
	const double TargetSkid[2] = { (SideSkid[0] + .5 * SideSkid[1]) / 1.5, (SideSkid[1] + .5 * SideSkid[0]) / 1.5 };
	double Loudest = 0.0, Ringing = 0.0;
	for (int32 C = 0; C < 2; ++C)
	{
		Loudest = FMath::Max(Loudest, FMath::Max3(TargetScrub[C], TargetSqueal[C], TargetSkid[C]));
		Ringing = FMath::Max(Ringing, FMath::Max3(ScrubLevel[C], SquealLevel[C], SkidLevel[C]));
	}
	if (Loudest <= 0.0 && Ringing < 1e-4)
	{
		return false;
	}
	if (HzWeight > 0.0) SquealHz += (FMath::Clamp(HzSum / HzWeight, 500.0, 1300.0) - SquealHz) * .3;
	if (SlideWeight > 0.0) ScrubHz += (480.0 + 12.0 * FMath::Clamp(SlideSum / SlideWeight, 0.0, 40.0) - ScrubHz) * .3;
	const double Fs = 2.0 * FMath::Sin(UE_DOUBLE_PI * ScrubHz / SampleRate), Qs = 1.0 / 1.4;
	const double Fq = 2.0 * FMath::Sin(UE_DOUBLE_PI * SquealHz / SampleRate), Qq = 1.0 / 5.0;
	// A noise-excited band-pass passes energy in proportion to its bandwidth (frequency at fixed Q).
	const double GainSqueal = FMath::Sqrt(1000.0 / SquealHz) * SquealGain;
	const double Hp = FMath::Exp(-UE_DOUBLE_TWO_PI * 1000.0 / SampleRate);
	const double Smoothing = 1.0 - FMath::Exp(-1.0 / (SampleRate * .015));
	for (int32 C = 0; C < 2; ++C)
	{
		int64 State = TyreRandom;
		for (int32 I = 0; I < Frames; ++I)
		{
			ScrubLevel[C] += (TargetScrub[C] - ScrubLevel[C]) * Smoothing;
			SquealLevel[C] += (TargetSqueal[C] - SquealLevel[C]) * Smoothing;
			SkidLevel[C] += (TargetSkid[C] - SkidLevel[C]) * Smoothing;
			const double N = Next(State);
			ScrubLow[C] += Fs * ScrubBand[C]; ScrubBand[C] += Fs * (Qs * N - ScrubLow[C] - Qs * ScrubBand[C]);
			SquealLow[C] += Fq * SquealBand[C]; SquealBand[C] += Fq * (Qq * N - SquealLow[C] - Qq * SquealBand[C]);
			SkidLow[C] = N + (SkidLow[C] - N) * Hp;
			Out[I * 2 + C] = static_cast<float>(ScrubBand[C] * ScrubLevel[C] * ScrubGain + SquealBand[C] * SquealLevel[C] * GainSqueal + (N - SkidLow[C]) * SkidLevel[C] * SkidGain);
		}
		TyreRandom = State;
	}
	return true;
}

void FOsdsRoadNoiseSynth::RenderWind(float* Out, int32 Frames, double SpeedMps)
{
	if (Frames < 1) return;
	const double Speed = FMath::Abs(SpeedMps);
	// Wind noise is aerodynamic dipole sound (flow over the mirrors, pillars and seals): its power
	// rises with the sixth power of the air speed (Curle, 1955), so its pressure with the cube. It
	// is faint in town and grows fast on the highway. Same level as before at 40 m/s.
	const double LevelTarget = FMath::Clamp(FMath::Pow(Speed / 40.0, 3.0), 0.0, 1.4);
	// A soft rush: two poles above 300 Hz + 8 Hz per m/s (540 Hz at 108 km/h; 700 Hz was still a little high to the owner), so its treble falls
	// 12 dB per octave, and one pole below 150 Hz. Cabin wind noise lies mostly in 100-2500 Hz
	// (Acta Acustica 5, 2021); the 2.x wind had one pole (6 dB per octave) and a hard saturation.
	WindCutoff += ((300.0 + 8.0 * Speed) - WindCutoff) * .3;
	const double A = 1.0 - FMath::Exp(-UE_DOUBLE_TWO_PI * WindCutoff / SampleRate);
	const double HighPass = 1.0 - FMath::Exp(-UE_DOUBLE_TWO_PI * 150.0 / SampleRate);
	const double Slow = UE_DOUBLE_TWO_PI * 1.2 / SampleRate;
	const double Smoothing = 1.0 - FMath::Exp(-1.0 / (SampleRate * .04));
	// Two poles keep less of the noise's power than one: make it up (about 1.4x at these cutoffs).
	const double Makeup = 1.4;
	for (int32 I = 0; I < Frames; ++I)
	{
		Wind += (LevelTarget - Wind) * Smoothing;
		// Half the noise is the same in both ears (the flow over the whole glasshouse), half each side's own:
		// a left/right correlation of about 0.5. The gusts are the car's, so both ears share them.
		const double Both = Next(WindRandom);
		const double Wl = .7071 * (Both + Next(WindRandom));
		const double Wr = .7071 * (Both + Next(WindRandom));
		GustL += Slow * (Both - GustL);
		WindL += A * (Wl - WindL); WindR += A * (Wr - WindR);
		WindL2 += A * (WindL - WindL2); WindR2 += A * (WindR - WindR2);
		WindLowL += HighPass * (WindL2 - WindLowL); WindLowR += HighPass * (WindR2 - WindLowR);
		const double Gust = 1.0 + FMath::Clamp(GustL * 40.0, -.15, .15);
		const double L = Makeup * (WindL2 - WindLowL) * Wind * WindGain * Gust;
		const double R = Makeup * (WindR2 - WindLowR) * Wind * WindGain * Gust;
		// Linear in its range; only a peak past 0.6 is softly limited (below .85 as before).
		auto Soft = [](double X) { const double M = FMath::Abs(X); return M <= .6 ? X : FMath::Sign(X) * (.6 + .25 * FMath::Tanh((M - .6) / .25)); };
		Out[I * 2] = static_cast<float>(Soft(L));
		Out[I * 2 + 1] = static_cast<float>(Soft(R));
	}
}
