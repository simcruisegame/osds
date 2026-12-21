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

	/** Xorshift white noise in -1..1 for the 4.3 layers: the LCG's successive draws fall on a lattice, and drawn
	 * several times a sample they rang as lines (20 dB tones at 1.7-5.7 kHz in the tread noise). */
	double NextX(int64& State)
	{
		uint32 X = static_cast<uint32>(State) | 1u;
		X ^= X << 13; X ^= X >> 17; X ^= X << 5;
		State = X;
		return static_cast<double>(X) / 2147483648.0 - 1.0;
	}

	// Layer gains (RoadNoise.gd, set by checks/RoadNoiseCheck.gd).
	constexpr double HissGain = .72, CrunchGain = .55, RumbleGain = 9.0, WindGain = 2.7;
	constexpr double PavedGrip = .92, GravelGrip = .70;
	constexpr double ScrubFromS = .6, SquealFullS = 1.4, SkidFullS = 2.5;
	constexpr double SquealBaseHz = 550.0, SquealHzPerMps = 15.0; // the owner heard 700 + 25/(m/s) as too high (estimate)
	constexpr double ScrubGain = 1.0, SquealGain = 1.6, SkidGain = .3; // squeal 2.0 at Q 8; a wider band passes more noise
	constexpr double TyreLooseGrip = .80, TyrePavedGrip = .95;

	// The 4.3 model (Model 1). Shapes and levels fitted to measured spectra: see docs/research/tyre-road-noise.md.
	constexpr double KmhRef = 100.0 / 3.6;            // the levels below are at 100 km/h
	constexpr double TreadPeakHz = 1000.0;            // outside, the tread noise peaks at 800-1000 Hz (OBSI, Donavan 2006)
	constexpr double TreadPeakExp = .1;               // and hardly moves with speed (800-1000 Hz at 56 and 97 km/h, Donavan 2006)
	constexpr double TreadGain = .70, TreadSpeedExp = 1.6; // amplitude ~ v^1.6: 32 dB a decade (OBSI 35 vs 60 mph, Donavan 2006)
	constexpr double TreadGrain = .5;                 // share of the tread's power in block impacts; the rest air pumping
	constexpr double OutsideBody = .03;               // outside, the floor's roar is all but gone (estimate)
	constexpr double CabinTread = .045;               // airborne tread noise through the body, -15 dB (estimate)
	constexpr double BodyGain = .48, BodySpeedExp = 1.5; // structure-borne roar, amplitude ~ v^1.5, 30 dB a decade (estimate)
	constexpr double BodyHz = 60.0, BodyLowHz = 28.0;     // its band: 28-60 Hz (two poles above, one below): the 63 Hz octave leads inside
	constexpr double BoomHz = 50.0, BoomQ = 2.0, BoomShare = .8; // the body's boom mode (estimate)
	constexpr double WanderHz = .6, WanderDepth = 3.0;  // the road's texture changes from patch to patch: about +-1 dB (estimate)
	constexpr double ScrubOnS = .8, ScrubFullS = 1.1, ToneOnS = 1.0, ToneFullS = 1.3, SkidOnS = 1.5; // squeal near the peak slip (US7672772: heard from about 3 deg, clear at 6 deg)
	constexpr double ScrubGain43 = .2, SquealGain43 = .55, SkidGain43 = .8;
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
		Cabin43[0].Set(Cabin43CutoffHz, SampleRate);
		Cabin43[1].Set(Cabin43CutoffHz, SampleRate);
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
		const float Filtered = In.Model >= 1 ? Cabin43[I & 1].Process(Mixed) : Cabin[I & 1].Process(Mixed);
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
	const double Film = FMath::Clamp(2.0 * In.Wet, 0.0, 1.0);
	// Water between the rubber and the road stops most of the stick-slip that squeals (estimate: 85 % less when soaked).
	SquealShare = 1.0 - .85 * Film;
	const bool bNew = In.Model >= 1;
	bTyresInCabin = In.bCabin;
	const double TyrePaved = SmoothStep(TyreLooseGrip, TyrePavedGrip, Grip) * Contact;
	const bool bTyre = In.bTyres && (bNew ? RenderTyres43(Out, Frames, In.Tyres, TyrePaved) : RenderTyres(Out, Frames, In.Tyres, TyrePaved));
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
	// Wet roads are louder above about 1.5 kHz, where the tread sheds its water; half of it reaches the cabin, through
	// the floor and the arches (level and share are estimates).
	const double WetTarget = .10 * Film * FMath::Pow(Pace, 1.5) * Paved * Contact * (In.bCabin ? .5 : 1.0);
	const double WetPole = 1.0 - FMath::Exp(-UE_DOUBLE_TWO_PI * 1500.0 / SampleRate);
	const double CrunchTarget = SmoothStep(.5, 8.0, Speed) * (.35 + .65 * FMath::Clamp(Speed / 22.0, 0.0, 1.0)) * Loose * Contact;
	const double RumbleTarget = FMath::Clamp(.28 * Offroad * SmoothStep(.5, 6.0, Speed) + 1.2 * In.Bump, 0.0, 1.0) * Contact;
	const double CutoffTarget = (400.0 + 5.0 * Speed) * (1.0 - .35 * Loose) * (1.0 + .15 * Concrete);
	HissCutoff += (CutoffTarget - HissCutoff) * .3;
	const double F = 2.0 * FMath::Sin(UE_DOUBLE_PI * HissCutoff / SampleRate);
	const double Smoothing = 1.0 - FMath::Exp(-1.0 / (SampleRate * .04));
	const double CrunchDecay = FMath::Exp(-1.0 / (SampleRate * .0055));
	// The structure-borne layers (levels are estimates; the cabin hears them most, the outside a little).
	const double Pickup = In.bCabin ? 1.0 : (bNew ? .2 : 0.45);
	const double Sealed = Paved * Contact;
	const double CavityTarget = (bNew ? .09 : .08) * Pickup * FMath::Pow(Pace, 1.3) * Sealed;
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
	// 4.3: the tread's airborne noise (block impacts and air pumping, one-pole high-pass, two low-passes)
	// and the structure-borne roar through the suspension and floor.
	const double Ratio = Speed / KmhRef;
	const double TreadTarget = bNew ? TreadGain * FMath::Pow(FMath::Min(Ratio, 1.8), TreadSpeedExp) * (1.0 - .45 * Loose)
		* (1.0 + .41 * Concrete) * Contact * (In.bCabin ? CabinTread : 1.0) : 0.0;
	const double BodyTarget = bNew ? BodyGain * (In.bCabin ? 1.0 : OutsideBody) * FMath::Pow(FMath::Min(Ratio, 1.8), BodySpeedExp)
		* (1.0 + .4 * Concrete + .8 * In.Bump) * Contact : 0.0;
	const double PeakHz = TreadPeakHz * FMath::Pow(FMath::Clamp(Ratio, .15, 1.8), TreadPeakExp) * (1.0 + .12 * Concrete) * (1.0 - .3 * Loose);
	auto Pole = [](double Hz) { return 1.0 - FMath::Exp(-UE_DOUBLE_TWO_PI * Hz / SampleRate); };
	const double TreadHpA = Pole(.6 * PeakHz), TreadLpA = Pole(.8 * PeakHz), TreadTopA = Pole((In.bCabin ? 3.0 : 1.0) * PeakHz);
	const double BodyA1 = Pole(BodyHz), BodyLowA = Pole(BodyLowHz), WanderA1 = Pole(WanderHz);
	double BoomC[3];
	BandPass(BoomHz, BoomQ, BoomC);
	// A block strikes every pitch: the samples between impacts, and the impulse that keeps its power at one.
	const double SamplesPerM = Speed > .5 ? SampleRate / Speed : 0.0;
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
		double L, R;
		if (!bNew)
		{
			L = BandL * Hiss * HissGain * Turn + Shared;
			R = BandR * Hiss * HissGain * Turn + Shared;
		}
		else
		{
			Tread += (TreadTarget - Tread) * Smoothing;
			Body += (BodyTarget - Body) * Smoothing;
			WanderA += WanderA1 * (NextX(TreadRandom) - WanderA);
			WanderB += WanderA1 * (WanderA - WanderB);
			const double Wander = FMath::Clamp(1.0 + WanderDepth * 8.0 * WanderB, .7, 1.35);
			double Ear[2];
			for (int32 C = 0; C < 2; ++C)
			{
				// Block impacts: a random pitch each, a random strength; between them only the air pumping.
				double Hit = 0.0;
				if (SamplesPerM > 0.0 && (TreadCount[C] -= 1.0) <= 0.0)
				{
					const double U = .5 * (NextX(TreadRandom) + 1.0);
					// Each block also lands a little early or late (the rubber and the road's stones): without it the
					// three pitches share a 5 mm grid and ring at v / 5 mm (5.5 kHz at 100 km/h).
					const double Gap = SamplesPerM * TreadPitchM[FMath::Min(static_cast<int32>(U * 3.0), 2)] * (1.0 + .15 * NextX(TreadRandom));
					TreadCount[C] += Gap;
					Hit = (.55 + .9 * .5 * (NextX(TreadRandom) + 1.0)) * FMath::Sqrt(Gap / 1.08);
				}
				const double X = FMath::Sqrt(TreadGrain) * Hit + FMath::Sqrt(3.0 * (1.0 - TreadGrain)) * NextX(TreadRandom);
				TreadHp[C] += TreadHpA * (X - TreadHp[C]);
				TreadLp1[C] += TreadLpA * ((X - TreadHp[C]) - TreadLp1[C]);
				TreadLp2[C] += TreadTopA * (TreadLp1[C] - TreadLp2[C]);
				TreadMid[C] += TreadTopA * (TreadLp2[C] - TreadMid[C]);
				Ear[C] = TreadMid[C];
			}
			// The roar: shared by both ears (the floor and the roof move as one at these lengths).
			const double Wn = NextX(TreadRandom);
			BodyA += BodyA1 * (Wn - BodyA);
			BodyB += BodyA1 * (BodyA - BodyB);
			BodyHp += BodyLowA * (BodyB - BodyHp);
			const double Roar43 = Body * Wander * ((BodyB - BodyHp) * 4.0 + BoomShare * 6.0 * Run(BodyA, BoomC, Boom));
			const double Shared43 = CrunchLow * Crunch * CrunchGain + RumbleB * Rumble * RumbleGain + Hum + Roar43 + Thump;
			L = Ear[0] * Tread * Wander * Turn + Shared43;
			R = Ear[1] * Tread * Wander * Turn + Shared43;
		}
		if (WetTarget > 0.0 || WetHiss > 1e-6)
		{
			WetHiss += (WetTarget - WetHiss) * Smoothing;
			const double Nl = Next(WetRandom), Nr = Next(WetRandom);
			WetLow[0] += WetPole * (Nl - WetLow[0]);
			WetLow[1] += WetPole * (Nr - WetLow[1]);
			L += (Nl - WetLow[0]) * WetHiss;
			R += (Nr - WetLow[1]) * WetHiss;
		}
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
		SideSqueal[W % 2] += A * Tone * .5 * SquealShare;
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

bool FOsdsRoadNoiseSynth::RenderTyres43(float* Out, int32 Frames, const FTyre* Tyres, double Paved)
{
	// Near the limit the tread scrubs: the rolling roar grows rougher and louder (broadband). Past the
	// peak the rubber sticks and slips: a squeal, tonal but rough, its pitch wavering and its level in
	// bursts. Far past it the slide hisses. (See docs/research/tyre-road-noise.md.)
	double SideScrub[2] = {}, SideSqueal[2] = {}, SideSkid[2] = {};
	double HzSum = 0.0, HzWeight = 0.0;
	for (int32 W = 0; W < 4; ++W)
	{
		const double S = Tyres[W].S, Load = FMath::Clamp(Tyres[W].Load, 0.0, 2.0), Slide = Tyres[W].Slide;
		const double A = SmoothStep(ScrubOnS, ScrubFullS, S) * Load * SmoothStep(.3, 2.0, Slide) * Paved;
		if (A <= 0.0) continue;
		const double Tone = SmoothStep(ToneOnS, ToneFullS, S);
		const double Skid = SmoothStep(SkidOnS, SkidFullS, S);
		SideScrub[W % 2] += A * (1.0 - .5 * Tone) * .5;
		SideSqueal[W % 2] += A * Tone * (1.0 - .7 * Skid) * .5 * SquealShare;
		SideSkid[W % 2] += A * Skid * .5;
		HzSum += A * Tone * (SquealBaseHz + SquealHzPerMps * Slide);
		HzWeight += A * Tone;
	}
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
	auto Pole = [](double Hz) { return 1.0 - FMath::Exp(-UE_DOUBLE_TWO_PI * Hz / SampleRate); };
	const double ScrubHpA = Pole(700.0), ScrubLpA = Pole(3000.0), ScrubTopA = Pole(6000.0);
	const double WobbleA = Pole(5.0), StickA = Pole(18.0);
	const double Hp = FMath::Exp(-UE_DOUBLE_TWO_PI * 1000.0 / SampleRate);
	const double Smoothing = 1.0 - FMath::Exp(-1.0 / (SampleRate * .015));
	for (int32 C = 0; C < 2; ++C)
	{
		// Each side's tyres squeal at their own pitch, a few per cent apart: the two beat.
		const double Hz = SquealHz * (C == 0 ? .985 : 1.015);
		int64 State = C == 0 ? TyreRandom : SquealRandom;
		for (int32 I = 0; I < Frames; ++I)
		{
			ScrubLevel[C] += (TargetScrub[C] - ScrubLevel[C]) * Smoothing;
			SquealLevel[C] += (TargetSqueal[C] - SquealLevel[C]) * Smoothing;
			SkidLevel[C] += (TargetSkid[C] - SkidLevel[C]) * Smoothing;
			const double N = NextX(State);
			ScrubHp[C] += ScrubHpA * (N - ScrubHp[C]);
			ScrubLp[C] += ScrubLpA * ((N - ScrubHp[C]) - ScrubLp[C]);
			ScrubLp2[C] += ScrubTopA * (ScrubLp[C] - ScrubLp2[C]);
			// Stick-slip: the pitch wanders a few per cent; the level comes in bursts (squared slow noise).
			SqWobble[C] += WobbleA * (NextX(State) - SqWobble[C]);
			SqStick[C] += StickA * (NextX(State) - SqStick[C]);
			SqStick2[C] += StickA * (SqStick[C] - SqStick2[C]);
			const double Burst = FMath::Clamp(.35 + 14.0 * FMath::Abs(SqStick2[C]), 0.0, 1.6);
			// A little phase noise each sample roughens the line into a narrow band (a few tens of Hz).
			SqPhase[C] = FMath::Fmod(SqPhase[C] + Hz * (1.0 + .9 * SqWobble[C]) / SampleRate + .004 * N, 1.0);
			const double P = UE_DOUBLE_TWO_PI * SqPhase[C];
			const double Tone = FMath::Sin(P) + .45 * FMath::Sin(2.0 * P + .5) + .2 * FMath::Sin(3.0 * P + 1.1);
			SkidLow[C] = N + (SkidLow[C] - N) * Hp;
			Out[I * 2 + C] = static_cast<float>(ScrubLp2[C] * ScrubLevel[C] * ScrubGain43 * (bTyresInCabin ? 1.0 : 3.0)
				+ Tone * Burst * SquealLevel[C] * SquealGain43 + (N - SkidLow[C]) * SkidLevel[C] * SkidGain43);
		}
		(C == 0 ? TyreRandom : SquealRandom) = State;
	}
	return true;
}
