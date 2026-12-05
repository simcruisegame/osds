// Copyright OSDS contributors. All Rights Reserved.

#pragma once

// Plain C++ (no engine types) so the same file builds in the game and in the lab renderer
// (lab/sound/render-engine.cpp), which renders sweeps without the editor.
#include <cstdint>
#include <string>
#include <vector>

#ifndef OSDS_API
#define OSDS_API
#endif

/**
 * A physically informed engine voice (docs/engine-sound.md, "Pulse model"). It does not play a
 * fixed harmonic table. It builds the sound from what an engine does:
 *
 * - Each cylinder's exhaust valve opens about 130 crank degrees after its firing and lets out a
 *   blowdown pulse. The pulse's height follows the cylinder's pressure (load), it changes from
 *   cycle to cycle (combustion variation), and its width is partly fixed in time (choked flow),
 *   so the timbre does not simply scale with rpm like a sped-up recording.
 * - The pulses travel through the header, the pipe to the muffler, the muffler and the tailpipe.
 *   Each pipe is a resonator at fixed frequencies (quarter waves of its length at the gas's
 *   speed of sound, which rises with exhaust temperature). The firing orders sweep through these
 *   fixed resonances, as in a real car.
 * - The gas jet behind each pulse is turbulent noise, shaped by the same pipes (the rasp).
 * - The intake: each intake stroke pulls a suction pulse through the runner and the plenum's
 *   Helmholtz resonance; a closed throttle at speed whistles.
 * - Mechanical sound: combustion knock through the block, direct-injection ticks, valve closing.
 * - Radiation from the tailpipe is the rate of change of the flow (a monopole), which tilts the
 *   spectrum up as a real exhaust does.
 *
 * The cabin pickup hears the exhaust through the body (low-passed), the structure-borne boom,
 * the intake by its distance from the ear, and the block. All values are estimates unless a
 * car's voice file names a source. Pure DSP, any thread, any sample rate.
 */
struct OSDS_API FOsdsPulseEngineSpec
{
	/** Crank angle (degrees, 0-720) of each firing in firing order, and the exhaust bank of each. */
	std::vector<double> FireDeg;
	std::vector<int> Bank;
	/** Each bank has its own muffler and tailpipe (a V8 with dual exhausts); else the banks join. */
	bool bSeparateBanks = false;
	/** Separate banks: the level of the nearer and the farther tip, and the farther tip's extra delay. */
	double NearGain = 1.0;
	double FarGain = 0.75;
	double FarDelayMs = 1.2;
	/** Separate banks: the near bank's share in the cabin (0.5: the driver sits between the banks). */
	double CabinNearShare = 0.7;
	/** Flow noise where the gas leaves the tailpipe, after the muffler: it grows with load and flow speed (estimate). */
	double TipJet = 0.5;

	/** Pipe lengths, metres: header (valve to collector), collector to muffler, tailpipe. */
	double HeaderM = 0.6;
	/** How much the header lengths differ between cylinders (fraction): unequal headers rumble. */
	double HeaderSpread = 0.06;
	double PipeM = 2.2;
	double TailM = 0.5;
	/** Muffler: the chamber's low-pass, how much passes straight through (sports mufflers), the chamber length. */
	double MufflerHz = 450.0;
	double MufflerQ = 0.8;
	double Straight = 0.35;
	double ChamberM = 0.35;
	/** The muffler shell's body resonance and the pipe's rasp (band resonances). */
	double BodyHz = 180.0;
	double BodyQ = 1.5;
	double BodyGain = 0.6;
	double RaspHz = 1900.0;
	double RaspGain = 1.0;
	/** A turbine in the exhaust (0 none, 1 a single turbo): it smooths the pulses. */
	double Turbine = 0.0;

	/** Intake: the plenum's Helmholtz frequency, the runner length, the level. */
	double PlenumHz = 160.0;
	double RunnerM = 0.35;
	double IntakeGain = 1.0;

	/** Mechanical: direct-injection ticks, valve train, combustion knock through the block. */
	double DiTick = 0.0;
	double Valvetrain = 0.5;
	double BlockHz = 2300.0;
	double BlockGain = 0.5;

	/** Cycle-to-cycle variation of the pulse (coefficient of variation), and a lumpy cam's extra at idle. */
	double Cov = 0.04;
	/** How much each cylinder's pulse differs from the others for good (fixed pattern, 0..0.4). */
	double CylinderSpread = 0.08;
	double Lope = 0.0;
	/** The car's overall level and the cabin's share of the exhaust (body transmission). */
	double Gain = 1.0;
	double CabinExhaust = 1.0;
	/** The engine's distance from the ear in the cabin pickup: the intake and block are louder when close. */
	double CabinMech = 0.45;

	/** Even firing: Events per 720 degrees, banks given per event (empty: one bank). */
	static FOsdsPulseEngineSpec EvenFiring(int Events, const std::vector<int>& BankOfEvent);
	int Events() const { return static_cast<int>(FireDeg.size()); }
	/** "" when it makes sense, else what is wrong. */
	std::string Check() const;
};

class OSDS_API FOsdsPulseEngineSynth
{
public:
	struct FInputs
	{
		double Rpm = 0.0;
		/** Delivered combustion torque, 0..1 of peak: the cylinder pressure at the exhaust valve. */
		double Load = 0.0;
		/** -1..1: + driving the car, - overrun. */
		double ShaftLoad = 0.0;
		double Pedal = 0.0;
		bool bStalled = false;
		bool bCabin = true;
		double LimiterRpm = 6950.0;
		/** The intake's level in the cabin (0.5 for an engine ahead of the dash). */
		double CabinInletGain = 0.5;
		/** Overrun pops, 0..1. */
		double PopAmount = 0.0;
	};

	/**
	 * The voice renders 8 dB under its spec's gain, and the mixer gives the 8 dB back
	 * (FOsdsEngineVoice::LevelTrim). At the old level the loudest pulses ran into the output's
	 * soft limit: full-load peaks lost up to 3 dB, the sound got flat with revs and buzzy.
	 */
	static constexpr double Headroom = 0.4;

	void Configure(const FOsdsPulseEngineSpec& InSpec, int InRate);
	const FOsdsPulseEngineSpec& GetSpec() const { return Spec; }
	int GetRate() const { return Rate; }

	/** Mono samples into Out (overwrites), within +-0.94. Inputs are smoothed over 25 ms. */
	void Render(float* Out, int Frames, const FInputs& In);

	/** Biquad, public for the tests. */
	struct FBiquad
	{
		double B0 = 1, B1 = 0, B2 = 0, A1 = 0, A2 = 0, X1 = 0, X2 = 0, Y1 = 0, Y2 = 0;
		void LowPass(double Hz, double Q, double Fs);
		void HighPass(double Hz, double Q, double Fs);
		void BandPass(double Hz, double Q, double Fs);
		double Run(double X);
	};

private:
	/** A resonant tube: y = x + G * lowpass(y delayed by the round trip). */
	struct FTube
	{
		std::vector<double> Buf;
		int Write = 0;
		double Low = 0.0, LowCoef = 0.5, Gain = -0.5;
		void Init(double MaxSeconds, int Fs);
		double Run(double X, double RoundTripSamples);
	};
	struct FDelay
	{
		std::vector<double> Buf;
		int Write = 0;
		void Init(double MaxSeconds, int Fs);
		double Run(double X, double Samples);
	};
	enum class EKind : uint8_t { Exhaust, Intake, Knock, Tick, Valve };
	struct FEvent { double Deg; EKind Kind; int Cyl; };
	struct FPulse { EKind Kind; int Bank; double T; double Width; double Amp; };

	double Noise();
	double Gauss() { return (Noise() + Noise() + Noise()); }
	void Fire(const FEvent& E, double SamplesAgo);

	FOsdsPulseEngineSpec Spec;
	int Rate = 44100;
	std::vector<FEvent> Events;
	std::vector<double> HeaderDelay;  // per cylinder, samples
	std::vector<FPulse> Pulses;
	size_t NextEvent = 0;
	double Crank = 0.0, Rpm = 0.0, Load = 0.0, Pedal = 0.0, Pull = 0.0, Overrun = 0.0, Gain = 0.0;
	bool bStarted = false;
	uint32_t Random = 0x9E3779B9u;
	double LimiterPhase = 0.0, LimiterRate = 14.0, LimiterDuty = 0.42;
	bool bCutCycle = false;
	double OverrunAge = 0.0, PopAmount = 0.0, DcState = 0.0;

	// Per bank (two at most).
	FTube Header[2], Pipe[2], Tail[2];
	FDelay Chamber[2], Far;
	FBiquad Muffler[2], Body[2], Rasp[2], Jet[2], JetLow[2], TipHigh[2], TipLow[2], Packing[2], Radiate[2];
	double TurbineLow[2] = { 0, 0 }, Prev[2] = { 0, 0 };
	// Intake and mechanical.
	FTube Runner;
	FBiquad Plenum, Airbox, Whistle, BlockRes, TickRes, ValveHp, BodyLow, BodyLow2, BoomLow, Firewall;
	double IntakePrev = 0.0, Boom = 0.0;
	double Cabin = 0.0;
};
