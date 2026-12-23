// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

namespace OsdsNature
{
	struct FConditions;
	struct FBases;
	struct FLevels;
}

/** One line of data/sound/nature/rules.json: which recordings play where, when and how loud. */
struct FOsdsNatureRule
{
	enum class EPlay : uint8 { Bed, Point, Sky };
	enum class EBase : uint8 { Any, Day, Night, Bird, Dawn, Insect, Frog };
	enum class EWater : uint8 { Any, Fresh, FreshPreferred, Sea };

	static constexpr uint8 WeatherDry = 1, WeatherRain = 2, WeatherSnow = 4, WeatherThunder = 8;
	static constexpr uint8 NeedSea = 1, NeedRunning = 2, NeedField = 4, NeedHeavyRain = 8, NeedThunder = 16, NeedStopped = 32, NeedUnknown = 128;
	/** SynthVoice: none, or the code-made leaves; else an EOsdsNatureVoice. */
	static constexpr int32 NoVoice = -1, LeavesVoice = -2;

	FString Id;
	EPlay Play = EPlay::Bed;
	EBase Base = EBase::Any;
	EWater Water = EWater::Any;
	/** The lowest goes first when there are too many. */
	int32 Priority = 9;
	/** Longitude and latitude boxes. */
	TArray<FBox2d> Regions;
	double Months[12] = {};
	bool bTemp = false;
	double TempC[2] = {};
	bool bWind = false;
	double WindMps[4] = {};
	/** 0: any weather. */
	uint8 Weather = 0;
	uint8 Needs = 0;
	double Desert = 1.0;
	double Town = 1.0;
	double City = 1.0;
	double LeafOff = 0.0;
	/** A loop that stays, or a call with a pause of GapS seconds after it. */
	bool bLoop = true;
	double GapS[2] = {};
	double DistanceM[2] = { 10.0, 60.0 };
	double DropM = 170.0;
	/** A shore is a line: the level falls with the square root of the distance. */
	bool bLine = false;
	double AirDbPerM = 0.0;
	/** Flying geese (m/s). */
	double MoveMps = 0.0;
	int32 MaxAtOnce = 1;
	double Gain = 1.0;
	/** Softer in towns, faint in a dense city, as the code-made callers. */
	bool bPlace = true;
	/** Rain and thunder lose only half the decibels to the car. */
	bool bHalfFade = false;
	int32 SynthVoice = NoVoice;
	double SynthShare = 0.0;
	/** Into FOsdsNatureBank::Sounds. */
	TArray<int32> Sounds;
};

/** The recordings (16 bit, mono) and their rules. Loaded once on a worker thread, read-only from then on. */
class OSDS_API FOsdsNatureBank
{
public:
	static constexpr int32 MaxRules = 24;
	static constexpr int32 MaxBeds = 3;

	struct FSound
	{
		FString File;
		TArray<int16> Samples;
		int32 Rate = 22050;
		/** The second reading head of a bed is this far ahead of the first (samples). */
		int32 SecondHead = 0;
	};

	TArray<FOsdsNatureRule> Rules;
	TArray<FSound> Sounds;
	/** Rule numbers, the most important first. */
	TArray<int32> Order;

	/** rules.json, manifest.json and, with bWithSound, the WAV files they name. */
	bool Load(const FString& Dir, bool bWithSound, FString& OutError);
	static FString DefaultDir();

	/** 0..1 for each rule; at most MaxBeds beds stay. Out holds MaxRules numbers. */
	void LevelsFor(const OsdsNature::FConditions& In, const OsdsNature::FBases& Bases, float* Out) const;
	/** Takes from the code-made callers and leaves what the recordings now do. */
	void ShareWith(OsdsNature::FLevels& Levels, const float* RuleLevels) const;

	int64 NumBytes() const;
};

/**
 * Plays an FOsdsNatureBank: beds all round the ear (one mono loop read by two heads), calls at points beside the road,
 * thunder in the sky. At most 3 beds (more only while they fade) and 8 calls. Render adds to a stereo buffer at 22.05 kHz
 * and never allocates.
 */
class OSDS_API FOsdsNaturePlayer
{
public:
	static constexpr int32 MaxVoices = 8;

	struct FInputs
	{
		/** Must outlive the player's use of it; null: nothing plays. */
		const FOsdsNatureBank* Bank = nullptr;
		/** False: what plays fades out in a second. */
		bool bOn = true;
		float Level[FOsdsNatureBank::MaxRules] = {};
		/** The nearest points of the sea's shore and of a stream (world metres). */
		FVector2d ShoreM = FVector2d::ZeroVector;
		FVector2d StreamM = FVector2d::ZeroVector;
		/** A trim for all recordings. */
		double Gain = 1.0;
		/** Over 1 the calls come that much more often: for listening. */
		double Hurry = 1.0;
	};

	struct FEar
	{
		FVector2d EarM = FVector2d::ZeroVector;
		double HeadingRad = 0.0;
		double ViewRad = 0.0;
		double SpeedMps = 0.0;
		double MaskDb = 0.0;
		double Place = 1.0;
	};

	void Render(float* InOutInterleaved, int32 Frames, const FInputs& In, const FEar& Ear);
	/** The world's origin moved: the callers go along. */
	void Shift(const FVector2d& Moved);

	int32 NumPlaying() const;
	int32 NumBeds() const;
	/** The rule of voice I, or -1. */
	int32 RuleOf(int32 I) const { return Voices[I].Rule; }

private:
	struct FVoice
	{
		int32 Rule = INDEX_NONE;
		int32 Sound = 0;
		double At = 0.0;
		double Step = 1.0;
		FVector2d PosM = FVector2d::ZeroVector;
		FVector2d VelMps = FVector2d::ZeroVector;
		double Side = 0.0;
		double Fade = 0.0;
		double Loud = 1.0;
		bool bLeaving = false;
		double GainL = 0.0;
		double GainR = 0.0;
	};
	struct FBed
	{
		int32 At = 0;
		double Loud = 0.0;
		double Gain = 0.0;
	};

	double Random();
	void Start(FVoice& V, int32 RuleAt, const FInputs& In, const FEar& Ear);

	FVoice Voices[MaxVoices];
	FBed Beds[FOsdsNatureBank::MaxRules];
	/** Seconds to a rule's next call, at full level. */
	double Due[FOsdsNatureBank::MaxRules] = {};
	int32 LastSound[FOsdsNatureBank::MaxRules] = {};
	const FOsdsNatureBank* Playing = nullptr;
	uint32 State = 20261223u;
	double FullFade = 0.0;
	double HalfFade = 0.0;
	double PlaceNow = 0.0;
};
