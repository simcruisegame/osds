// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * A two-pole low-pass (RBJ biquad) for one channel: the cabin with the soft top up loses
 * the outside's treble above 2.4 kHz (godot-final:game/RoadNoise.gd CABIN_CUTOFF_HZ).
 */
struct OSDS_API FOsdsCabinFilter
{
	void Set(double CutoffHz, double SampleRate, double Q = 0.7071);
	float Process(float X);

	double B0 = 1.0, B1 = 0.0, B2 = 0.0, A1 = 0.0, A2 = 0.0;
	double X1 = 0.0, X2 = 0.0, Y1 = 0.0, Y2 = 0.0;
};

/**
 * Procedural tyre, road and wind noise (godot-final:game/RoadNoise.gd with the
 * feel/slip-haptics-audio tyre layer and the audio/no-wind level, ported): no sample files.
 *
 * Road layer (stereo): tyre hiss whose amplitude rises with speed^1.5 through a band-pass
 * at 400 Hz + 5 Hz per m/s (12 dB down in the cabin), with a faint once-a-wheel-turn swell; the tyre's air cavity ring
 * mode (about 230 Hz, a narrow hum strongest in the cabin); the road's low roar (60-120 Hz,
 * structure-borne); on concrete, a thump from each joint, front axle then rear; gravel crunch as Poisson bursts (25 + 4.5 v stones a second),
 * a 60 Hz rumble off the pavement and over rough road, and each tyre's scrub (near its
 * limit), squeal (past it: a resonant 550 Hz + 15 Hz per m/s of sliding, Q 5) and skid hiss,
 * all through a tanh limiter below 0.90. Wind: level ~ v^3, 150 Hz to a cutoff rising with speed,
 * half shared by both ears, shared slow buffeting, limited below 0.85.
 *
 * The mix is the Godot bus plan: road -8 dB, wind -33 dB (3 dB under the plan) (the owner's request of
 * 10 November 2026: wind only a faint hiss at highway speed), and in the driver's seat a
 * 2.4 kHz low-pass over both. Pure DSP: no engine, no device, any thread.
 */
class OSDS_API FOsdsRoadNoiseSynth
{
public:
	static constexpr int32 SampleRate = 22050;
	static constexpr double RoadBus = 0.39810717; // -8 dB
	static constexpr double WindBus = 0.022387211; // -33 dB (-30 dB was still a touch too strong to the owner; estimate)
	static constexpr double CabinCutoffHz = 2400.0;
	/** The 4.3 model's cabin: measured interior road noise falls only about 4 dB an octave from 1 to 4 kHz
	 * (Bederna and Saemann 2009, Fig. 1), so its low-pass sits higher; the tread's own shape does the rest. */
	static constexpr double Cabin43CutoffHz = 3500.0;

	struct FTyre
	{
		/** Normalised slip: 1 = the end of the full-grip plateau (OsdsHaptics::NormalizedSlip). */
		double S = 0.0;
		/** Normal load over the car's reference corner load. */
		double Load = 0.0;
		/** Contact-patch sliding speed, m/s. */
		double Slide = 0.0;
	};

	struct FInputs
	{
		double SpeedMps = 0.0;
		/** Mean surface grip under the tyres: 1 paved, about 0.76 gravel, 0.65 verge. */
		double Grip = 1.0;
		/** Road roughness 0..1 (high-passed suspension travel rate). */
		double Bump = 0.0;
		/** Fraction of wheels touching the ground. */
		double Contact = 1.0;
		/** FL, FR, RL, RR; without them the tyre layer is silent. */
		FTyre Tyres[4];
		bool bTyres = false;
		bool bCabin = true;
		/** Share of the tyres in contact on concrete (EOsdsSurfaceKind::Concrete), 0..1. */
		double ConcreteShare = 0.0;
		/** Air speed past the car, m/s (the wind noise); below 0 the road speed stands in. */
		double AirSpeedMps = -1.0;
		/** The tyre's radius (its air cavity's ring mode) and the wheelbase (the rear axle meets a joint after the front). */
		double TyreRadiusM = 0.3;
		double WheelbaseM = 2.4;
		/** Road water 0..1: the tread throws it off with a hiss, and a sliding tyre squeals less on it. */
		double Wet = 0.0;
		/**
		 * The tyre sound model (osds.Audio.TyreSound): 1 the 4.3 model fitted to measured spectra (tread blocks,
		 * structure-borne roar, a rough squeal near the limit); 0 the 4.2 sound, sample for sample.
		 */
		int32 Model = 1;
	};

	/** The tyre's air cavity ring mode: sound speed over the cavity's mean circumference (the cavity's mean radius is about 0.8 of the tyre's). */
	static double CavityHz(double TyreRadiusM) { return 343.0 / (UE_DOUBLE_TWO_PI * 0.8 * FMath::Clamp(TyreRadiusM, 0.2, 0.5)); }
	/** Joints in a jointed concrete road, metres apart (FHWA: 4.6 m, 15 ft, is common for jointed plain concrete). */
	static constexpr double SlabM = 4.6;

	FOsdsRoadNoiseSynth();

	/** The mixed stereo output (interleaved L, R), bus gains and cabin filter applied. */
	void Render(float* OutInterleaved, int32 Frames, const FInputs& In);

	/** The road layer alone before its bus (interleaved L, R), as RoadNoise.render_road. */
	void RenderRoad(float* OutInterleaved, int32 Frames, const FInputs& In);
	/** The wind layer alone before its bus (interleaved L, R), as RoadNoise.render_wind. */
	void RenderWind(float* OutInterleaved, int32 Frames, double SpeedMps);

	/**
	 * The tyre layer alone (scrub, squeal, skid) written into Out (interleaved), before the
	 * road limiter; false (Out untouched) while it is silent. Paved: 1 sealed .. 0 loose.
	 */
	bool RenderTyres(float* OutInterleaved, int32 Frames, const FTyre* Tyres, double Paved);
	/** The 4.3 tyre layer (Model 1): broadband scrub near the limit, a rough, wavering squeal past it, skid hiss. */
	bool RenderTyres43(float* OutInterleaved, int32 Frames, const FTyre* Tyres, double Paved);

	/** Tread blocks, metres apart: three pitches in a random sequence, as tyre makers spread the tread's whine (estimate). */
	static constexpr double TreadPitchM[3] = { 0.024, 0.029, 0.034 };

private:
	/** The 4.3 road layer (Model 1). */
	void RenderRoad43(float* OutInterleaved, int32 Frames, const FInputs& In);

	/** The wet road's hiss, with a random sequence of its own: a dry road sounds sample for sample as before. */
	int64 WetRandom = 32452843;
	double WetHiss = 0.0, WetLow[2] = {};
	/** Share of the squeal the road leaves (1 dry). */
	double SquealShare = 1.0;
	int64 RoadRandom = 7919, WindRandom = 7919, TyreRandom = 104729;
	double Hiss = 0.0, Crunch = 0.0, Rumble = 0.0, HissCutoff = 900.0;
	double BandL = 0.0, BandLLow = 0.0, BandR = 0.0, BandRLow = 0.0;
	double CrunchEnv = 0.0, CrunchLow = 0.0, RumbleA = 0.0, RumbleB = 0.0;
	double Wind = 0.0, WindCutoff = 250.0, WindL = 0.0, WindR = 0.0, WindL2 = 0.0, WindR2 = 0.0, WindLowL = 0.0, WindLowR = 0.0, GustL = 0.0, GustR = 0.0;
	double ScrubHz = 500.0, SquealHz = 650.0;
	/** Structure-borne layers: the tyre cavity's hum, the road's low roar, concrete joints, the wheels' turn. */
	double CavityZ[2][4] = {}, RoarZ[4] = {}, Cavity = 0.0, Roar = 0.0;
	double Travelled = 0.0, NextJoint = SlabM, RearJoint = -1.0, ThumpEnv = 0.0, ThumpPhase = 0.0, WheelPhase = 0.0;
	double ScrubLevel[2] = {}, SquealLevel[2] = {}, SkidLevel[2] = {};
	double ScrubLow[2] = {}, ScrubBand[2] = {}, SquealLow[2] = {}, SquealBand[2] = {}, SkidLow[2] = {};
	/** 4.3 model state: tread excitation and shaping per ear, the slow wander of the road's texture, the structure-borne roar, the squeal's oscillators. */
	int64 TreadRandom = 15485863, SquealRandom = 49979687;
	double TreadCount[2] = { 0.0, 7.0 }, TreadHp[2] = {}, TreadLp1[2] = {}, TreadLp2[2] = {}, TreadMid[2] = {};
	double Tread = 0.0, Body = 0.0, WanderA = 0.0, WanderB = 0.0, BodyA = 0.0, BodyB = 0.0, BodyHp = 0.0, Boom[4] = {};
	/** The scrub's hiss reaches the cabin through the glass, a third of it (estimate, as the tread's). */
	bool bTyresInCabin = true;
	double SqPhase[2] = {}, SqWobble[2] = {}, SqStick[2] = {}, SqStick2[2] = {}, ScrubHp[2] = {}, ScrubLp[2] = {}, ScrubLp2[2] = {};
	TArray<float> RoadScratch, WindScratch;
	FOsdsCabinFilter Cabin[2], Cabin43[2];
	bool bCabinFilterSet = false;
};
