// Copyright OSDS contributors. All Rights Reserved.

#include "Audio/OsdsCarAcoustics.h"

#include <algorithm>
#include <cmath>

namespace
{
	constexpr double AcousticsPi = 3.14159265358979323846;
	double AcousticsOnePole(double Hz, double Fs) { return 1.0 - std::exp(-2.0 * AcousticsPi * Hz / Fs); }
}

float FOsdsCarAcoustics::FLine::Read(int Delay) const
{
	const int N = static_cast<int>(Buf.size());
	int I = Write - 1 - std::clamp(Delay, 0, N - 2);
	if (I < 0) I += N;
	return Buf[I];
}

void FOsdsCarAcoustics::Configure(int InRate)
{
	Rate = std::max(InRate, 8000);
	const double Fs = Rate;
	auto Samples = [Fs](double Ms) { return std::max(1, static_cast<int>(std::lround(Ms * 0.001 * Fs))); };

	// Outside: the road's reflection. Its roughness takes off the top (estimate, 8 kHz).
	GroundSamples = Samples(GroundDelayMs);
	GroundCoef = AcousticsOnePole(8000.0, Fs);
	GroundLow = 0.0;
	ExteriorNorm = 1.0 / (1.0 + GroundGain);

	// The cabin's first reflections at the driver's ears (left-hand drive): extra path = twice
	// the distance to the surface; glass reflects more than the headliner and seats (estimates).
	Taps = {
		{ 1.46, 0.45, 0.20 },  // driver's side glass, 0.25 m
		{ 1.75, 0.30, 0.30 },  // headliner, 0.3 m (absorbent)
		{ 3.90, 0.45, 0.40 },  // windscreen, 0.67 m (not 3 x the side glass: their notches met at 340 Hz)
		{ 5.20, 0.30, 0.30 },  // rear bulkhead and glass, 0.9 m
		{ 6.70, 0.20, 0.45 },  // passenger's side glass, 1.15 m
	};
	// The engine reaches the cabin through its panels, from all round (a diffuse source, not one
	// point): the glass's specular reflections are weak against it. At full strength they cut a
	// fixed 13-15 dB notch near 340 Hz at both ears, right on the engine's firing orders.
	for (FTap& T : Taps) { T.Left *= TapScale; T.Right *= TapScale; }
	TapSamples.clear();
	double TapEnergy = 0.0;
	for (const FTap& T : Taps)
	{
		TapSamples.push_back(Samples(T.Ms));
		TapEnergy += 0.5 * (T.Left * T.Left + T.Right * T.Right);
	}

	// The diffuse tail: delays of a few cabin crossings, each line's gain set for the RT60.
	const double TailMs[4] = { 3.1, 4.3, 5.9, 7.7 };
	double TailEnergy = 0.0;
	for (int K = 0; K < 4; ++K)
	{
		TailSamples[K] = Samples(TailMs[K]);
		TailGain[K] = std::pow(10.0, -3.0 * (TailSamples[K] / Fs) / CabinRt60);
		Tail[K].Init(TailSamples[K] + 4);
		TailLow[K] = 0.0;
		TailEnergy += TailFeed * TailFeed / std::max(1e-3, 1.0 - TailGain[K] * TailGain[K]) / 4.0;
	}
	// Soft trim, the seats and carpet absorb the high frequencies first (estimate, 4 kHz).
	TailCoef = AcousticsOnePole(4000.0, Fs);
	// Keep the cabin's loudness: the reflections add power, so take it out again.
	CabinNorm = 1.0 / std::sqrt(1.0 + TapEnergy + TailEnergy);

	int MaxDelay = GroundSamples;
	for (int S : TapSamples) MaxDelay = std::max(MaxDelay, S);
	Input.Init(MaxDelay + 4);
	CabinCoef = AcousticsOnePole(1.0 / (2.0 * AcousticsPi * 0.05), Fs);
	bStarted = false;
}

void FOsdsCarAcoustics::Process(const float* In, float* Out, int Frames, bool bCabin)
{
	if (Input.Buf.empty()) Configure(Rate);
	if (!bStarted)
	{
		Cabin = bCabin ? 1.0 : 0.0;
		bStarted = true;
	}
	const double Target = bCabin ? 1.0 : 0.0;
	for (int I = 0; I < Frames; ++I)
	{
		const float X = In[I];
		Input.Push(X);
		Cabin += (Target - Cabin) * CabinCoef;

		// Outside: direct and the road's reflection, the same at both ears.
		GroundLow += GroundCoef * (Input.Read(GroundSamples) - GroundLow);
		const double Outside = (X + GroundGain * GroundLow) * ExteriorNorm;

		double Left = Outside, Right = Outside;
		if (Cabin > 1e-4)
		{
			double CabL = X, CabR = X;
			for (size_t K = 0; K < Taps.size(); ++K)
			{
				const double R = Input.Read(TapSamples[K]);
				CabL += Taps[K].Left * R;
				CabR += Taps[K].Right * R;
			}
			// The tail: four lines out, mixed (Householder: each minus half the sum), damped, fed back.
			double Y[4], Sum = 0.0;
			for (int K = 0; K < 4; ++K)
			{
				TailLow[K] += TailCoef * (Tail[K].Read(TailSamples[K] - 1) - TailLow[K]);
				Y[K] = TailLow[K];
				Sum += Y[K];
			}
			for (int K = 0; K < 4; ++K)
			{
				const double Feed = (Y[K] - 0.5 * Sum) * TailGain[K] + TailFeed * ((K & 1) ? -X : X);
				Tail[K].Push(static_cast<float>(Feed));
			}
			CabL += Y[0] - Y[2];
			CabR += Y[1] - Y[3];
			Left += (CabL * CabinNorm - Left) * Cabin;
			Right += (CabR * CabinNorm - Right) * Cabin;
		}
		else
		{
			for (int K = 0; K < 4; ++K) Tail[K].Push(0.0f);
		}
		Out[2 * I] = static_cast<float>(Left);
		Out[2 * I + 1] = static_cast<float>(Right);
	}
}
