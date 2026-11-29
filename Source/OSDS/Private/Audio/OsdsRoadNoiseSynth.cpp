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
	constexpr double SquealBaseHz = 700.0, SquealHzPerMps = 25.0;
	constexpr double ScrubGain = 1.0, SquealGain = 2.0, SkidGain = .3;
	constexpr double TyreLooseGrip = .80, TyrePavedGrip = .95;

	struct FRollingTexture
	{
		double Loose, Offroad, Concrete;
	};

	FRollingTexture RollingTexture(const FOsdsRoadNoiseSynth::FInputs& In, const FOsdsRoadNoiseSynth::FTyre& Tyre)
	{
		if (In.bWheelContacts)
		{
			switch (Tyre.Surface)
			{
			case EOsdsSurfaceKind::Asphalt: return { 0.0, 0.0, 0.0 };
			case EOsdsSurfaceKind::Concrete: return { 0.0, 0.0, 1.0 };
			case EOsdsSurfaceKind::Gravel: return { 1.0, 0.0, 0.0 };
			case EOsdsSurfaceKind::Grass:
			case EOsdsSurfaceKind::Dirt: return { 1.0, 1.0, 0.0 };
			default:
				return { 1.0 - SmoothStep(GravelGrip, PavedGrip, Tyre.Grip),
					1.0 - SmoothStep(.62, GravelGrip, Tyre.Grip), 0.0 };
			}
		}
		return { 1.0 - SmoothStep(GravelGrip, PavedGrip, In.Grip),
			1.0 - SmoothStep(.62, GravelGrip, In.Grip), FMath::Clamp(In.ConcreteShare, 0.0, 1.0) };
	}

	// Estimate: nominal 35 mm block pitch with a different pitch for each successive block.
	constexpr double TreadPitchM = .035;

	// FL, FR, RL, RR. Each axle has a different stereo spread (estimate).
	constexpr double RollingPan[4][2] = { { .62, .24 }, { .24, .62 }, { .70, .32 }, { .32, .70 } };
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

double FOsdsRoadNoiseSynth::TreadFrequencyHz(double SpeedMps, double PitchLengthM)
{
	return PitchLengthM > 0.0 ? FMath::Abs(SpeedMps) / PitchLengthM : 0.0;
}

void FOsdsRoadNoiseSynth::RenderRoad(float* Out, int32 Frames, const FInputs& In)
{
	if (Frames < 1) return;
	FMemory::Memzero(Out, sizeof(float) * Frames * 2);
	const double Speed = FMath::Abs(In.SpeedMps);
	const double Pace = FMath::Clamp(Speed / 35.0, 0.0, 1.3);
	const double RollingSpeedLevel = (.04 + .96 * FMath::Pow(Pace, 1.5)) * SmoothStep(0.0, 1.5, Speed);
	const double WidthGain = FMath::Sqrt(FMath::Clamp(In.TyreWidthM / .195, .5, 2.0)); // estimate
	const double Smoothing = 1.0 - FMath::Exp(-1.0 / (SampleRate * .04));
	const double TreadStep = FMath::Min(TreadFrequencyHz(Speed, TreadPitchM), 4500.0) / SampleRate;
	double LooseContact = 0.0, OffroadContact = 0.0, Contact = 0.0, ContactGrip = 0.0;
	for (int32 W = 0; W < 4; ++W)
	{
		const FTyre& Tyre = In.Tyres[W];
		const double OnGround = In.bWheelContacts ? (Tyre.bContact ? 1.0 : 0.0) : In.Contact;
		const FRollingTexture Texture = RollingTexture(In, Tyre);
		Contact += OnGround * .25;
		ContactGrip += (In.bWheelContacts ? Tyre.Grip : In.Grip) * OnGround * .25;
		LooseContact += Texture.Loose * OnGround * .25;
		OffroadContact += Texture.Offroad * OnGround * .25;
		// FHWA on-board sound intensity studies: tined concrete is about 3-5 dB above
		// dense-graded asphalt. Use the low end here and a brighter band (estimate).
		const double HissTarget = RollingSpeedLevel * WidthGain * (1.0 - .45 * Texture.Loose)
			* (1.0 + .41 * Texture.Concrete) * OnGround;
		const double CutoffTarget = (850.0 + 9.0 * Speed) * (1.0 - .35 * Texture.Loose)
			* (1.0 + .15 * Texture.Concrete);
		const double TreadTarget = HissTarget * (1.0 - Texture.Loose) * (.035 + .035 * Texture.Concrete); // estimate
		FRollingVoice& Voice = Rolling[W];
		Voice.CutoffHz += (FMath::Min(CutoffTarget, 3300.0) - Voice.CutoffHz) * .3;
		const double F = 2.0 * FMath::Sin(UE_DOUBLE_PI * Voice.CutoffHz / SampleRate);
		for (int32 I = 0; I < Frames; ++I)
		{
			Voice.Level += (HissTarget - Voice.Level) * Smoothing;
			Voice.TreadLevel += (TreadTarget - Voice.TreadLevel) * Smoothing;
			const double Noise = Next(Voice.Random);
			Voice.Low += F * Voice.Band;
			Voice.Band += F * (Noise - Voice.Low - .9 * Voice.Band);
			Voice.TreadPhase += TreadStep * Voice.PitchScale;
			if (Voice.TreadPhase >= 1.0)
			{
				Voice.TreadPhase -= 1.0;
				Voice.PitchScale = 1.0 + .12 * Noise; // estimate
			}
			const double Sample = Voice.Band * Voice.Level * HissGain
				+ FMath::Sin(UE_DOUBLE_TWO_PI * Voice.TreadPhase) * Voice.TreadLevel;
			Out[I * 2] += static_cast<float>(Sample * RollingPan[W][0]);
			Out[I * 2 + 1] += static_cast<float>(Sample * RollingPan[W][1]);
		}
	}
	const double Grip = Contact > 0.0 ? ContactGrip / Contact : 1.0;
	const double CrunchTarget = SmoothStep(.5, 8.0, Speed)
		* (.35 + .65 * FMath::Clamp(Speed / 22.0, 0.0, 1.0)) * LooseContact;
	const double RumbleTarget = FMath::Clamp(.28 * OffroadContact * SmoothStep(.5, 6.0, Speed)
		+ 1.2 * In.Bump * Contact, 0.0, Contact);
	const double CrunchDecay = FMath::Exp(-1.0 / (SampleRate * .0055));
	const int64 EventThreshold = static_cast<int64>((25.0 + 4.5 * Speed) / SampleRate * 2147483647.0);
	if (In.bTyres) TyreScratch.SetNumUninitialized(Frames * 2, EAllowShrinking::No);
	const bool bTyre = In.bTyres && RenderTyres(TyreScratch.GetData(), Frames, In.Tyres,
		SmoothStep(TyreLooseGrip, TyrePavedGrip, Grip) * Contact);
	for (int32 I = 0; I < Frames; ++I)
	{
		Crunch += (CrunchTarget - Crunch) * Smoothing;
		Rumble += (RumbleTarget - Rumble) * Smoothing;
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
		const double Shared = CrunchLow * Crunch * CrunchGain + RumbleB * Rumble * RumbleGain;
		for (int32 C = 0; C < 2; ++C)
		{
			const int32 Index = I * 2 + C;
			const double Sample = Out[Index] + Shared + (bTyre ? TyreScratch[Index] : 0.0);
			Out[Index] = static_cast<float>(.9 * FMath::Tanh(Sample / .9));
		}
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
	if (HzWeight > 0.0) SquealHz += (FMath::Clamp(HzSum / HzWeight, 600.0, 1600.0) - SquealHz) * .3;
	if (SlideWeight > 0.0) ScrubHz += (480.0 + 12.0 * FMath::Clamp(SlideSum / SlideWeight, 0.0, 40.0) - ScrubHz) * .3;
	const double Fs = 2.0 * FMath::Sin(UE_DOUBLE_PI * ScrubHz / SampleRate), Qs = 1.0 / 1.4;
	const double Fq = 2.0 * FMath::Sin(UE_DOUBLE_PI * SquealHz / SampleRate), Qq = 1.0 / 8.0;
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
	const double LevelTarget = FMath::Clamp(Speed * Speed / 1600.0, 0.0, 1.4);
	WindCutoff += ((160.0 + 7.0 * Speed) - WindCutoff) * .3;
	const double A = 1.0 - FMath::Exp(-UE_DOUBLE_TWO_PI * WindCutoff / SampleRate);
	const double Slow = UE_DOUBLE_TWO_PI * 1.2 / SampleRate;
	const double Smoothing = 1.0 - FMath::Exp(-1.0 / (SampleRate * .04));
	for (int32 I = 0; I < Frames; ++I)
	{
		Wind += (LevelTarget - Wind) * Smoothing;
		const double Wl = Next(WindRandom);
		const double Wr = Next(WindRandom);
		GustL += Slow * (Wl - GustL); GustR += Slow * (Wr - GustR);
		WindL += A * (Wl - WindL); WindR += A * (Wr - WindR);
		const double L = WindL * Wind * WindGain * (1.0 + FMath::Clamp(GustL * 40.0, -.35, .35));
		const double R = WindR * Wind * WindGain * (1.0 + FMath::Clamp(GustR * 40.0, -.35, .35));
		Out[I * 2] = static_cast<float>(.85 * FMath::Tanh(L / .85));
		Out[I * 2 + 1] = static_cast<float>(.85 * FMath::Tanh(R / .85));
	}
}
