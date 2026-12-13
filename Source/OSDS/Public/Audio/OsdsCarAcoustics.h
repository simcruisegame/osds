// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include <cstdint>
#include <vector>

#ifndef OSDS_API
#define OSDS_API
#endif

/**
 * The space around the player's ears, after the engine voice (plain C++, so the lab renderer
 * can build it). The voice is one dry signal; a real car is heard in a place:
 *
 * - Outside (chase camera about 6 m behind, 1.8 m up; tailpipes 0.3 m up): the direct sound and
 *   its reflection from the road, 0.17 m longer (0.5 ms later). Asphalt reflects almost all of
 *   it, so the two make a comb with its first dip near 1 kHz. Level unchanged at low frequency.
 * - In the cabin: the reflections from the side glass, roof, windscreen and rear bulkhead (1.5 to
 *   7 ms after the direct sound, each louder at the ear on its side), then a short diffuse tail
 *   (RT60 about 70 ms: a car cabin is a small, heavily damped room). Stereo, so the sound is
 *   around the head, not in it.
 *
 * Distances and gains are estimates from a small car's cabin (about 1.4 m wide, 1.1 m high).
 */
class OSDS_API FOsdsCarAcoustics
{
public:
	void Configure(int InRate);

	/** Mono In to interleaved stereo Out (2 * Frames). The pickup crossfades over 50 ms. */
	void Process(const float* In, float* Out, int Frames, bool bCabin);

	/** For the tests and the lab. */
	static constexpr double GroundDelayMs = 0.5;
	static constexpr double GroundGain = 0.6;
	/** The cabin's first reflections against the engine's diffuse sound (estimate). */
	static constexpr double TapScale = 0.3;
	/** How much of the engine feeds the diffuse tail: it, not the first reflections, makes the two ears differ (estimate). */
	static constexpr double TailFeed = 0.2;
	static constexpr double CabinRt60 = 0.07;

private:
	struct FTap { double Ms; double Left; double Right; };
	struct FLine
	{
		std::vector<float> Buf;
		int Write = 0;
		void Init(int Samples) { Buf.assign(static_cast<size_t>(Samples) + 2, 0.0f); Write = 0; }
		float Read(int Delay) const;
		void Push(float X) { Buf[Write] = X; if (++Write == static_cast<int>(Buf.size())) Write = 0; }
	};

	int Rate = 44100;
	FLine Input;
	int GroundSamples = 22;
	double GroundLow = 0.0, GroundCoef = 0.5;
	std::vector<int> TapSamples;
	std::vector<FTap> Taps;
	double CabinNorm = 1.0, ExteriorNorm = 1.0;
	// The diffuse tail: four delay lines, a Householder mix, damped.
	FLine Tail[4];
	int TailSamples[4] = { 0, 0, 0, 0 };
	double TailGain[4] = { 0, 0, 0, 0 };
	double TailLow[4] = { 0, 0, 0, 0 };
	double TailCoef = 0.5;
	double Cabin = 0.0, CabinCoef = 0.001;
	bool bStarted = false;
};
