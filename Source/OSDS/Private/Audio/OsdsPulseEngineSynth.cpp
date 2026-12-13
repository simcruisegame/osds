// Copyright OSDS contributors. All Rights Reserved.

#include "Audio/OsdsPulseEngineSynth.h"

#include <algorithm>
#include <cmath>

namespace
{
	constexpr double Pi = 3.14159265358979323846;

	double Clamp(double X, double A, double B) { return X < A ? A : (X > B ? B : X); }

	double SmoothStep(double A, double B, double X)
	{
		const double T = Clamp((X - A) / (B - A), 0.0, 1.0);
		return T * T * (3.0 - 2.0 * T);
	}

	/** One-pole low-pass coefficient for a corner frequency. */
	double OnePole(double Hz, double Fs) { return 1.0 - std::exp(-2.0 * Pi * Hz / Fs); }

	/** Speed of sound in exhaust gas (air-like, gamma 1.35, R 287): 20.05 * sqrt(T in K) within 1 %. */
	double SoundSpeed(double Kelvin) { return 20.05 * std::sqrt(Kelvin); }

	/** A fixed pattern (-1..1) for the header lengths: each cylinder's pipe a little different. */
	constexpr double SpreadPattern[16] = { 0.1, -0.9, 0.6, -0.3, 0.9, -0.6, 0.3, -0.1, 0.5, -0.7, 0.8, -0.4, 0.2, -0.8, 0.7, -0.2 };
}

// --- Spec ---------------------------------------------------------------------

FOsdsPulseEngineSpec FOsdsPulseEngineSpec::EvenFiring(int Events, const std::vector<int>& BankOfEvent)
{
	FOsdsPulseEngineSpec S;
	for (int K = 0; K < Events; ++K)
	{
		S.FireDeg.push_back(720.0 * K / Events);
		S.Bank.push_back(K < static_cast<int>(BankOfEvent.size()) ? (BankOfEvent[K] != 0 ? 1 : 0) : 0);
	}
	return S;
}

std::string FOsdsPulseEngineSpec::Check() const
{
	if (FireDeg.size() < 1 || FireDeg.size() > 16 || Bank.size() != FireDeg.size()) return "1 to 16 firing events, a bank for each";
	for (double D : FireDeg) if (D < 0.0 || D >= 720.0) return "firing angles 0 to 720 degrees";
	if (HeaderM < 0.1 || HeaderM > 3.0 || PipeM < 0.2 || PipeM > 6.0 || TailM < 0.05 || TailM > 2.0 || ChamberM < 0.05 || ChamberM > 1.5)
		return "pipes: header 0.1-3 m, pipe 0.2-6 m, tail 0.05-2 m, chamber 0.05-1.5 m";
	if (MufflerHz < 80.0 || MufflerHz > 4000.0 || Straight < 0.0 || Straight > 1.0 || Turbine < 0.0 || Turbine > 2.0)
		return "muffler_hz 80-4000, straight 0-1, turbine 0-2";
	if (BodyHz < 40.0 || BodyHz > 1000.0 || RaspHz < 300.0 || RaspHz > 8000.0 || PlenumHz < 40.0 || PlenumHz > 800.0 || BlockHz < 500.0 || BlockHz > 8000.0)
		return "body_hz 40-1000, rasp_hz 300-8000, plenum_hz 40-800, block_hz 500-8000";
	if (Cov < 0.0 || Cov > 0.3 || CylinderSpread < 0.0 || CylinderSpread > 0.4 || Lope < 0.0 || Lope > 0.5 || HeaderSpread < 0.0 || HeaderSpread > 0.5) return "cov 0-0.3, cylinder_spread 0-0.4, lope 0-0.5, header_spread 0-0.5";
	if (CabinNearShare < 0.0 || CabinNearShare > 1.0 || TipJet < 0.0 || TipJet > 3.0) return "cabin_near_share 0-1, tip_jet 0-3";
	return "";
}

// --- Building blocks ------------------------------------------------------------

void FOsdsPulseEngineSynth::FBiquad::LowPass(double Hz, double Q, double Fs)
{
	const double W = 2.0 * Pi * Clamp(Hz, 10.0, 0.45 * Fs) / Fs, C = std::cos(W), A = std::sin(W) / (2.0 * Q), N = 1.0 + A;
	B0 = (1.0 - C) * 0.5 / N; B1 = (1.0 - C) / N; B2 = B0; A1 = -2.0 * C / N; A2 = (1.0 - A) / N;
}

void FOsdsPulseEngineSynth::FBiquad::HighPass(double Hz, double Q, double Fs)
{
	const double W = 2.0 * Pi * Clamp(Hz, 10.0, 0.45 * Fs) / Fs, C = std::cos(W), A = std::sin(W) / (2.0 * Q), N = 1.0 + A;
	B0 = (1.0 + C) * 0.5 / N; B1 = -(1.0 + C) / N; B2 = B0; A1 = -2.0 * C / N; A2 = (1.0 - A) / N;
}

void FOsdsPulseEngineSynth::FBiquad::BandPass(double Hz, double Q, double Fs)
{
	// Constant 0 dB peak gain.
	const double W = 2.0 * Pi * Clamp(Hz, 10.0, 0.45 * Fs) / Fs, C = std::cos(W), A = std::sin(W) / (2.0 * Q), N = 1.0 + A;
	B0 = A / N; B1 = 0.0; B2 = -A / N; A1 = -2.0 * C / N; A2 = (1.0 - A) / N;
}

double FOsdsPulseEngineSynth::FBiquad::Run(double X)
{
	const double Y = B0 * X + B1 * X1 + B2 * X2 - A1 * Y1 - A2 * Y2;
	X2 = X1; X1 = X; Y2 = Y1; Y1 = Y;
	return Y;
}

void FOsdsPulseEngineSynth::FTube::Init(double MaxSeconds, int Fs)
{
	Buf.assign(static_cast<size_t>(MaxSeconds * Fs) + 4, 0.0);
	Write = 0;
	Low = 0.0;
}

double FOsdsPulseEngineSynth::FTube::Run(double X, double RoundTrip)
{
	const int N = static_cast<int>(Buf.size());
	const double D = Clamp(RoundTrip, 1.0, N - 2.0);
	double ReadPos = Write - D;
	if (ReadPos < 0.0) ReadPos += N;
	const int I = static_cast<int>(ReadPos);
	const double F = ReadPos - I;
	const double Back = Buf[I] + (Buf[(I + 1) % N] - Buf[I]) * F;
	// The far end reflects with this gain; its losses rise with frequency (the low-pass).
	Low += LowCoef * (Back - Low);
	const double Y = X + Gain * Low;
	Buf[Write] = Y;
	if (++Write == N) Write = 0;
	return Y;
}

void FOsdsPulseEngineSynth::FDelay::Init(double MaxSeconds, int Fs)
{
	Buf.assign(static_cast<size_t>(MaxSeconds * Fs) + 4, 0.0);
	Write = 0;
}

double FOsdsPulseEngineSynth::FDelay::Run(double X, double Samples)
{
	const int N = static_cast<int>(Buf.size());
	Buf[Write] = X;
	const double D = Clamp(Samples, 0.0, N - 2.0);
	double ReadPos = Write - D;
	if (ReadPos < 0.0) ReadPos += N;
	const int I = static_cast<int>(ReadPos);
	const double F = ReadPos - I;
	const double Y = Buf[I] + (Buf[(I + 1) % N] - Buf[I]) * F;
	if (++Write == N) Write = 0;
	return Y;
}

double FOsdsPulseEngineSynth::Noise()
{
	// xorshift32: white noise in -1..1.
	Random ^= Random << 13;
	Random ^= Random >> 17;
	Random ^= Random << 5;
	return static_cast<double>(Random) / 2147483648.0 - 1.0;
}

// --- Configure ----------------------------------------------------------------

void FOsdsPulseEngineSynth::Configure(const FOsdsPulseEngineSpec& InSpec, int InRate)
{
	Spec = InSpec;
	Rate = std::max(InRate, 8000);
	const double Fs = Rate;
	if (Spec.FireDeg.empty()) Spec = FOsdsPulseEngineSpec::EvenFiring(4, {});
	Events.clear();
	const int N = Spec.Events();
	for (int K = 0; K < N; ++K)
	{
		const double F = Spec.FireDeg[K];
		auto Add = [this, K](double Deg, EKind Kind) { Events.push_back({ std::fmod(Deg + 720.0, 720.0), Kind, K }); };
		// Exhaust valve opening about 50 degrees before bottom dead centre: 130 after firing.
		Add(F + 130.0, EKind::Exhaust);
		// The intake stroke's suction (intake valve opens near 360 after firing).
		Add(F + 375.0, EKind::Intake);
		Add(F + 2.0, EKind::Knock);
		// Direct injection during the intake stroke.
		if (Spec.DiTick > 0.0) Add(F + 430.0, EKind::Tick);
		// Exhaust valve closing and intake valve closing.
		if (Spec.Valvetrain > 0.0) { Add(F + 370.0, EKind::Valve); Add(F + 590.0, EKind::Valve); }
	}
	std::sort(Events.begin(), Events.end(), [](const FEvent& A, const FEvent& B) { return A.Deg < B.Deg; });
	HeaderDelay.assign(N, 0.0);
	for (int K = 0; K < N; ++K)
	{
		// The extra path of each cylinder's header at about 620 m/s.
		const double Extra = Spec.HeaderM * Spec.HeaderSpread * (1.0 + SpreadPattern[K % 16]);
		HeaderDelay[K] = Extra / 620.0 * Fs;
	}
	Pulses.clear();
	Pulses.reserve(64);
	NextEvent = 0;
	Crank = 0.0;
	bStarted = false;
	for (int B = 0; B < 2; ++B)
	{
		Header[B].Init(0.02, Rate); Header[B].Gain = -0.38; Header[B].LowCoef = OnePole(4000.0, Fs);
		Pipe[B].Init(0.03, Rate); Pipe[B].Gain = -0.35; Pipe[B].LowCoef = OnePole(2200.0, Fs);
		Tail[B].Init(0.02, Rate); Tail[B].Gain = -0.5; Tail[B].LowCoef = OnePole(1600.0, Fs);
		Chamber[B].Init(0.02, Rate);
		Muffler[B].LowPass(Spec.MufflerHz, Spec.MufflerQ, Fs);
		Body[B].BandPass(Spec.BodyHz, Spec.BodyQ, Fs);
		Rasp[B].BandPass(Spec.RaspHz, 1.2, Fs);
		Jet[B].HighPass(900.0, 0.7, Fs);
		JetLow[B].LowPass(3000.0, 0.7, Fs);
		TipHigh[B].HighPass(500.0, 0.7, Fs);
		TipLow[B].LowPass(4000.0, 0.7, Fs);
		Packing[B].LowPass(2800.0, 0.6, Fs);
		Radiate[B].LowPass(7000.0, 0.7, Fs);
		TurbineLow[B] = Prev[B] = 0.0;
	}
	Far.Init(0.01, Rate);
	Runner.Init(0.02, Rate); Runner.Gain = -0.6; Runner.LowCoef = OnePole(3000.0, Fs);
	Plenum.BandPass(Spec.PlenumHz, 2.5, Fs);
	Airbox.LowPass(1400.0, 0.7, Fs);
	Whistle.BandPass(3200.0, 5.0, Fs);
	BlockRes.BandPass(Spec.BlockHz, 2.5, Fs);
	TickRes.BandPass(6500.0, 4.0, Fs);
	ValveHp.HighPass(4000.0, 0.7, Fs);
	// The body passes the exhaust's firing orders up to about 800 Hz (estimate), so a V8's C8 survives high revs.
	BodyLow.LowPass(800.0, 0.7, Fs);
	BodyLow2.LowPass(800.0, 0.7, Fs);
	// The firewall and dash: the intake reaches the cabin below about 700 Hz (estimate; intake roughness sits at 200-800 Hz).
	Firewall.LowPass(700.0, 0.7, Fs);
	BoomLow.LowPass(110.0, 0.9, Fs);
}

// --- Events -------------------------------------------------------------------

void FOsdsPulseEngineSynth::Fire(const FEvent& E, double SamplesAgo)
{
	const double Fs = Rate;
	const double DegSeconds = 1.0 / std::max(Rpm * 6.0, 1.0);
	// The gas each pulse carries is about the same at any speed (the cylinder's charge), but it
	// leaves in a shorter time at higher revs, so the pulse's flow grows with rpm and the engine
	// gets louder as it revs: about 6 to 12 dB from 1500 to 6000 rpm at full load. (The 0.35
	// power before gave only 2 to 3 dB for the C8 and the 911: flat, like a recording sped up.)
	// Below 1500 rpm the old, gentler slope keeps the idle where it was tuned.
	const double R = Clamp(Rpm / 3000.0, 0.15, 3.0);
	const double Flow = R >= 0.5 ? std::pow(R, 0.7) : std::pow(0.5, 0.7) * std::pow(R / 0.5, 0.35);
	// Over the limiter whole cycles are cut (no fuel): the cylinder only pumps.
	const bool bCut = bCutCycle;
	const double Comb = bCut ? 0.0 : Load;
	if (Pulses.size() >= 60) return;
	switch (E.Kind)
	{
	case EKind::Exhaust:
	{
		// The cylinder's pressure at the exhaust valve: motoring only without fuel, full under load.
		const double Pressure = 0.25 + 0.75 * Comb;
		// Combustion varies from cycle to cycle, most at light load (and a lumpy cam at idle).
		const double Idle = 1.0 - SmoothStep(900.0, 2500.0, Rpm);
		const double Var = Spec.Cov * (1.0 + 2.0 * (1.0 - Comb)) + Spec.Lope * (1.0 - Comb) * Idle + (Comb < 0.02 ? 0.12 : 0.0);
		// Each cylinder a little different for good (fill, injector, spark): the engine's half orders.
		const double Own = 1.0 + Spec.CylinderSpread * SpreadPattern[(E.Cyl * 5 + 3) % 16];
		const double Amp = std::max(0.0, Pressure * Flow * Own * (1.0 + Var * Gauss()));
		// The blowdown lasts about 30 crank degrees but never shorter or longer than choked flow allows.
		const double Width = Clamp(25.0 * DegSeconds, 0.0005, 0.0035) * Fs;
		const double Jitter = 0.3 * DegSeconds * Fs * Noise();
		Pulses.push_back({ EKind::Exhaust, Spec.Bank[E.Cyl], SamplesAgo - HeaderDelay[E.Cyl] + Jitter, Width, Amp });
		// Overrun pops: unburnt fuel lights in the hot pipe, likeliest just after the throttle closes.
		if (Spec.Events() > 0 && Comb < 0.05 && Overrun > 0.25 && Rpm > 3000.0 && PopAmount > 0.0)
		{
			const double Chance = 0.10 * PopAmount * Overrun * SmoothStep(3000.0, 4200.0, Rpm) * std::exp(-OverrunAge / 1.2);
			if (0.5 + 0.5 * Noise() < Chance)
			{
				Pulses.push_back({ EKind::Exhaust, Spec.Bank[E.Cyl], SamplesAgo - 0.002 * Fs, 0.0003 * Fs, 2.5 * (0.6 + 0.4 * std::fabs(Noise())) });
			}
		}
		break;
	}
	case EKind::Intake:
	{
		const double Throttle = std::max(Pedal, 0.8 * Comb);
		const double Amp = (0.08 + 0.92 * Throttle) * Flow;
		const double Width = Clamp(60.0 * DegSeconds, 0.001, 0.009) * Fs;
		Pulses.push_back({ EKind::Intake, 0, SamplesAgo, Width, Amp * (1.0 + 0.03 * Gauss()) });
		break;
	}
	case EKind::Knock:
		// Combustion knock with load; piston slap and friction with speed even without fuel.
		Pulses.push_back({ EKind::Knock, 0, SamplesAgo, 0.0005 * Fs, (0.35 + 0.65 * Comb) * std::pow(Clamp(Rpm / 3000.0, 0.2, 2.5), 0.7) * (1.0 + 0.15 * Gauss()) });
		break;
	case EKind::Tick:
		Pulses.push_back({ EKind::Tick, 0, SamplesAgo, 0.00012 * Fs, bCut ? 0.0 : 1.0 });
		break;
	case EKind::Valve:
		Pulses.push_back({ EKind::Valve, 0, SamplesAgo, 0.00025 * Fs, Clamp(Rpm / 7000.0, 0.15, 1.0) * (1.0 + 0.2 * Gauss()) });
		break;
	}
}

// --- Render -------------------------------------------------------------------

void FOsdsPulseEngineSynth::Render(float* Out, int Frames, const FInputs& In)
{
	if (Frames < 1) return;
	const double Fs = Rate;
	if (In.bStalled && Gain < 3e-5)
	{
		std::fill(Out, Out + Frames, 0.0f);
		Rpm = 0.0;
		return;
	}
	const double TargetRpm = Clamp(In.Rpm, 0.0, In.LimiterRpm + 200.0);
	if (!bStarted)
	{
		Rpm = TargetRpm;
		Load = Clamp(In.Load, 0.0, 1.0);
		Pedal = Clamp(In.Pedal, 0.0, 1.0);
		Cabin = In.bCabin ? 1.0 : 0.0;
		bStarted = true;
	}
	PopAmount = Clamp(In.PopAmount, 0.0, 1.0);
	const double RpmStep = (TargetRpm - Rpm) / Frames;
	const double Smoothing = OnePole(1.0 / (2.0 * Pi * 0.025), Fs);
	const double MicSmoothing = OnePole(1.0 / (2.0 * Pi * 0.05), Fs);
	const double TargetLoad = In.bStalled ? 0.0 : Clamp(In.Load, 0.0, 1.0);
	const double TargetPedal = Clamp(In.Pedal, 0.0, 1.0);
	const double TargetPull = Clamp(In.ShaftLoad, 0.0, 1.0);
	const double TargetOverrun = Clamp(-In.ShaftLoad, 0.0, 1.0) * SmoothStep(1150.0, 2300.0, TargetRpm) * (1.0 - TargetLoad);
	const bool bLimiting = TargetRpm > In.LimiterRpm && TargetPedal > 0.35 && !In.bStalled;
	if (TargetOverrun > 0.25 && TargetRpm > 3000.0) OverrunAge += static_cast<double>(Frames) / Fs;
	else OverrunAge = 0.0;

	// The gas's temperature sets the pipes' tuning: hotter (faster sound) under load.
	const double HeaderTrip = 2.0 * Spec.HeaderM / SoundSpeed(900.0 + 250.0 * Load) * Fs;
	const double PipeTrip = 2.0 * Spec.PipeM / SoundSpeed(750.0 + 250.0 * Load) * Fs;
	const double TailTrip = 2.0 * Spec.TailM / SoundSpeed(600.0 + 200.0 * Load) * Fs;
	const double ChamberTrip = 2.0 * Spec.ChamberM / SoundSpeed(650.0 + 200.0 * Load) * Fs;
	const double RunnerTrip = 2.0 * Spec.RunnerM / 343.0 * Fs;
	const double FarSamples = Spec.FarDelayMs * 0.001 * Fs;
	const double TurbineCoef = OnePole(650.0, Fs);
	// Radiation: near the tip the pressure follows the flow; further out its rate of change (scaled to unity at 600 Hz) adds a rising tilt.
	const double RadiateScale = Fs / (2.0 * Pi * 600.0);
	const double IntakeScale = Fs / (2.0 * Pi * 400.0);
	const bool bTwoBanks = std::any_of(Spec.Bank.begin(), Spec.Bank.end(), [](int B) { return B != 0; });
	const bool bSeparate = bTwoBanks && Spec.bSeparateBanks;
	const double DcCoef = OnePole(18.0, Fs);
	const double RiseCoef = 1.0 / (0.00012 * Fs);

	for (int I = 0; I < Frames; ++I)
	{
		Rpm += RpmStep;
		Load += (TargetLoad - Load) * Smoothing;
		Pedal += (TargetPedal - Pedal) * Smoothing;
		Pull += (TargetPull - Pull) * Smoothing;
		Overrun += (TargetOverrun - Overrun) * Smoothing;
		Gain += ((In.bStalled ? 0.0 : 1.0) - Gain) * Smoothing;
		Cabin += ((In.bCabin ? 1.0 : 0.0) - Cabin) * MicSmoothing;

		// The limiter: fuel cut on and off at about 14 Hz while the pedal stays down. The ECU cuts
		// when the engine crosses its limit and restores fuel when it falls back, so each cut and
		// each burst is a little different (a fixed 14 Hz square sounded like a buzzer).
		if (bLimiting)
		{
			LimiterPhase += LimiterRate / Fs;
			if (LimiterPhase >= 1.0)
			{
				LimiterPhase -= 1.0;
				LimiterRate = 14.0 * (1.0 + 0.18 * Noise());
				LimiterDuty = 0.42 + 0.08 * Noise();
			}
			bCutCycle = LimiterPhase < LimiterDuty;
		}
		else
		{
			bCutCycle = false;
		}

		// The crank turns; every valve event it passes starts its pulse (sub-sample timing).
		const double Step = Rpm * 6.0 / Fs;
		if (Step > 0.0 && !Events.empty())
		{
			Crank += Step;
			int Guard = 0;
			while (Crank >= Events[NextEvent].Deg && Guard++ < 64)
			{
				Fire(Events[NextEvent], (Crank - Events[NextEvent].Deg) / Step);
				if (++NextEvent == Events.size())
				{
					NextEvent = 0;
					Crank -= 720.0;
				}
			}
		}

		// Sum the live pulses into the sources.
		double Src[2] = { 0.0, 0.0 }, JetEnv[2] = { 0.0, 0.0 };
		double IntakeIn = 0.0, Knock = 0.0, Tick = 0.0, Valve = 0.0;
		for (size_t P = 0; P < Pulses.size();)
		{
			FPulse& Pu = Pulses[P];
			const double T = Pu.T;
			Pu.T += 1.0;
			if (T < 0.0) { ++P; continue; }
			const double U = T / Pu.Width;
			bool bDone = false;
			switch (Pu.Kind)
			{
			case EKind::Exhaust:
			{
				// A steep rise (the valve's opening, choked flow: about 0.12 ms) and an exponential blowdown.
				const double G = (1.0 - std::exp(-T * RiseCoef)) * std::exp(-U);
				Src[Pu.Bank] += Pu.Amp * G;
				JetEnv[Pu.Bank] += Pu.Amp * G * G;
				bDone = U > 12.0;
				break;
			}
			case EKind::Intake:
			{
				const double G = U * std::exp(1.0 - U);
				IntakeIn -= Pu.Amp * G;
				bDone = U > 12.0;
				break;
			}
			case EKind::Knock: Knock += Pu.Amp * std::exp(-U); bDone = U > 9.0; break;
			case EKind::Tick: Tick += Pu.Amp * std::exp(-U); bDone = U > 9.0; break;
			case EKind::Valve: Valve += Pu.Amp * std::exp(-U); bDone = U > 9.0; break;
			}
			if (bDone) { Pulses[P] = Pulses.back(); Pulses.pop_back(); }
			else ++P;
		}

		// The exhaust: source, jet noise, turbine, header per bank; then one pipe or one per bank.
		const double JetLevel = 0.35 * (0.3 + 0.7 * Clamp(Rpm / 6000.0, 0.0, 1.3));
		double Banked[2] = { 0.0, 0.0 };
		for (int B = 0; B < (bTwoBanks ? 2 : 1); ++B)
		{
			double X = Src[B] + JetLevel * JetLow[B].Run(Jet[B].Run(JetEnv[B] * Noise()));
			if (Spec.Turbine > 0.0)
			{
				TurbineLow[B] += TurbineCoef * (X - TurbineLow[B]);
				// Past full boost the wastegate opens and more of the gas goes round the turbine,
				// so its pulses reach the pipe less smoothed: the engine grows louder with revs.
				const double Bypass = 0.6 * Load * SmoothStep(2500.0, 6000.0, Rpm);
				const double T = Clamp(Spec.Turbine, 0.0, 1.0) * (1.0 - Bypass);
				X = (1.0 - T) * X + T * 0.85 * TurbineLow[B];
			}
			Banked[B] = Header[B].Run(X, HeaderTrip);
		}
		const int Lines = bSeparate ? 2 : 1;
		if (!bSeparate) Banked[0] += Banked[1];
		double Radiated[2] = { 0.0, 0.0 };
		// The gas leaves the tip fast and turbulent: its rush, after the muffler, so the muffler does not take it away.
		const double TipFlow = Spec.TipJet * Load * std::pow(Clamp(Rpm / 6000.0, 0.1, 1.3), 1.5);
		for (int B = 0; B < Lines; ++B)
		{
			const double P = Pipe[B].Run(Banked[B], PipeTrip);
			double M = Spec.Straight * Packing[B].Run(P) + (1.0 - Spec.Straight) * Muffler[B].Run(P);
			M = 0.5 * (M + Chamber[B].Run(M, ChamberTrip));
			M += Spec.BodyGain * (0.6 + 0.4 * Load) * Body[B].Run(P); // the shell rings at light load too (a cruise keeps its timbre; estimate)
			M += 0.4 * Spec.RaspGain * (0.15 + 0.85 * Load) * Rasp[B].Run(P);
			const double Gas = bSeparate ? Src[B] : Src[0] + Src[1];
			M += TipFlow * TipLow[B].Run(TipHigh[B].Run(Gas * Noise()));
			const double Tp = Tail[B].Run(M, TailTrip);
			Radiated[B] = Radiate[B].Run(Tp + 0.35 * (Tp - Prev[B]) * RadiateScale);
			Prev[B] = Tp;
		}
		double Exterior, Through;
		if (bSeparate)
		{
			Exterior = Spec.NearGain * Radiated[0] + Spec.FarGain * Far.Run(Radiated[1], FarSamples);
			// The cabin hears both banks from about the same distance (a mid-engine V8 sits right behind the seats).
			Through = Spec.CabinNearShare * Radiated[0] + (1.0 - Spec.CabinNearShare) * Radiated[1];
		}
		else
		{
			Exterior = Through = Radiated[0];
		}

		// The intake: suction pulses with a little roar, the runner, the plenum, the airbox.
		const double Throttle = std::max(Pedal, 0.8 * Load);
		// Turbulence on the pulses: some keeps each cycle its own; 0.25 made a wall of noise over the orders in the cabin.
		IntakeIn += 0.18 * IntakeIn * Noise();
		const double R = Runner.Run(IntakeIn, RunnerTrip);
		const double Box = Airbox.Run(0.35 * R + 1.6 * Plenum.Run(R));
		double IntakeOut = (Box - IntakePrev) * IntakeScale;
		IntakePrev = Box;
		// A nearly closed throttle at speed whistles.
		const double Vacuum = (1.0 - Throttle) * SmoothStep(1500.0, 5000.0, Rpm);
		IntakeOut += 0.02 * Vacuum * Whistle.Run(Noise());

		// Mechanical: knock through the block, injector ticks, valves seating.
		const double Mech = Spec.BlockGain * BlockRes.Run(Knock * Noise()) + Spec.DiTick * 0.5 * TickRes.Run(Tick * Noise())
			+ Spec.Valvetrain * 0.15 * ValveHp.Run(Valve * Noise());

		// The two pickups (always run, so a camera change does not click).
		const double Outside = Exterior + 0.45 * Spec.IntakeGain * IntakeOut + 0.35 * Mech;
		const double Body2 = BodyLow2.Run(BodyLow.Run(Through));
		Boom = BoomLow.Run(Src[0] + 0.5 * Src[1]);
		const double Inside = Spec.CabinExhaust * (0.55 * Body2 + 0.06 * Through) + 0.5 * Boom
			+ Spec.IntakeGain * Clamp(In.CabinInletGain, 0.0, 1.0) * Firewall.Run(IntakeOut) + Spec.CabinMech * (0.3 + 0.7 * Load) * Mech;
		double Y = (Outside + (Inside - Outside) * Cabin) * Spec.Gain * Gain * Headroom;
		// No DC (all exhaust pulses push outwards).
		DcState += DcCoef * (Y - DcState);
		Y -= DcState;
		Out[I] = static_cast<float>(0.94 * std::tanh(Y / 0.94));
	}
}
