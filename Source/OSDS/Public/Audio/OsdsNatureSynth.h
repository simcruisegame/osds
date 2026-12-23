// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Audio/OsdsNatureRecordings.h"
#include "Audio/OsdsRoadNoiseSynth.h"

/** The callers of the countryside (osds.Audio.Nature). */
enum class EOsdsNatureVoice : uint8
{
	Cardinal,     // northern cardinal
	Robin,        // American robin
	Blackbird,    // red-winged blackbird
	Dove,         // mourning dove
	FieldCricket, // fall field cricket
	TreeCricket,  // snowy tree cricket
	Katydid,      // common true katydid
	Peeper,       // spring peeper (a frog)
	Count
};

/**
 * When and where birds, insects and frogs call: plain rules on what the game already knows (sun, season,
 * weather, how built-up the ground is). No engine, no device, any thread. Seasons, ranges and shares are
 * estimates unless a source stands beside them in the .cpp.
 */
namespace OsdsNature
{
	inline constexpr int32 NumVoices = static_cast<int32>(EOsdsNatureVoice::Count);

	struct FConditions
	{
		/** False while the place, the sky or the tile is missing: everything is silent. */
		bool bKnown = false;
		double LatitudeDeg = 40.0;
		double LongitudeDeg = -90.0;
		/** The sun: height over the horizon, declination, and hour angle (0 at noon, negative in the morning). */
		double SunElevationDeg = 0.0;
		double SunDeclinationDeg = 0.0;
		double SunHourAngleDeg = 0.0;
		/** 1..12, the season the world shows. */
		int32 Month = 6;
		double TemperatureC = 20.0;
		double WindMps = 0.0;
		bool bRaining = false;
		bool bSnowing = false;
		/** 0 country .. 1 town or suburb. */
		double Town = 0.0;
		/** 0 .. 1 dense city blocks. */
		double City = 0.0;
		/** 0 .. 1 desert. */
		double Arid = 0.0;
		/** 0 in leaf .. 1 bare trees. */
		double LeafOff = 0.0;
		/** Fresh water drawn within about 120 m. */
		bool bWaterNear = false;

		// For the recordings (osds.Audio.NatureRecordings).
		/** How hard it rains, mm an hour; 0 when nobody said. */
		double RainMmPerH = 0.0;
		bool bThunder = false;
		/** The sea drawn within about 400 m, and how open it is there: 0 a canal, 1 a coast. */
		bool bSeaNear = false;
		double SeaOpen = 1.0;
		/** A narrow river or stream that falls, within about 60 m. */
		bool bRunningWater = false;
		/** Farm land, grass or meadow round the ear. */
		bool bOpenField = false;
		bool bStopped = false;
	};

	/** What the hour and the weather let sing, 0..1, before month and place. */
	struct FBases
	{
		double Day = 0.0;
		double Night = 0.0;
		double Bird = 0.0;
		/** Birds at dawn only. */
		double DawnBird = 0.0;
		double Insect = 0.0;
		double Frog = 0.0;
	};

	struct FLevels
	{
		/** 0 .. 1 a voice: how many call and how often. */
		double Voice[NumVoices] = {};
		/** Loudness of everything here: 1 in the country, faint in a dense city. */
		double Place = 0.0;
		/** RMS of the wind in the leaves, before Place. */
		double Leaves = 0.0;
		/** Insects and frogs call faster when it is warm. */
		double TemperatureC = 20.0;
	};

	OSDS_API FLevels LevelsFor(const FConditions& In);
	OSDS_API FBases BasesFor(const FConditions& In);
	/** The same with the peaks round sunrise and sunset given (0..1). */
	OSDS_API FBases BasesAt(const FConditions& In, double Dawn, double Dusk);

	/** Dolbear's law (1897): chirps a minute at an air temperature; 0 at 40 F (4.4 C) and below. */
	OSDS_API double DolbearChirpsPerMinute(double TemperatureC);

	/** How far (dB) the car's own sound pushes the countryside down. EngineShare: below 0 off, 0 idle .. 1 at the limiter. */
	OSDS_API double CarMaskDb(double SpeedMps, double EngineShare);

	/** The band (Hz) a voice stays in. */
	OSDS_API void BandHz(EOsdsNatureVoice Voice, double& OutLow, double& OutHigh);

	/** The most callers of one kind at a time. */
	OSDS_API int32 MaxCallers(EOsdsNatureVoice Voice);
}

/**
 * Birds, crickets, katydids, frogs and a light wind in the leaves, made by code, with FOsdsNaturePlayer's recordings mixed in. A fixed set of
 * callers each sits at a point beside the road and repeats its call; the call is a row of short notes (a sine
 * with a glide, a trill or a rough edge). The car drives past them. Stereo, 22.05 kHz; Render never allocates.
 */
class OSDS_API FOsdsNatureSynth
{
public:
	static constexpr int32 SampleRate = 22050;
	/** Callers at once, of all kinds. */
	static constexpr int32 MaxSingers = 12;
	/** Closed windows take this much from outside sound, over the cabin's low-pass (estimate). */
	static constexpr double CabinGain = 0.35;

	struct FInputs
	{
		OsdsNature::FLevels Levels;
		/** The ear's place on the ground (world metres). A jump over 50 m (a moved origin, a reset) carries the callers along. */
		FVector2d EarM = FVector2d::ZeroVector;
		/** The way the car points and the way the ear faces (world yaw, radians). */
		double HeadingRad = 0.0;
		double ViewRad = 0.0;
		double SpeedMps = 0.0;
		/** Below 0 the engine is off or electric; 0 idle .. 1 at the limiter. */
		double EngineShare = -1.0;
		bool bCabin = true;
		/** The recordings that play too; without a bank only the code-made sounds are heard. */
		FOsdsNaturePlayer::FInputs Recordings;
	};

	explicit FOsdsNatureSynth(uint32 Seed = 20261222u);

	/** Interleaved L, R. */
	void Render(float* OutInterleaved, int32 Frames, const FInputs& In);

	int32 NumSinging() const;
	const FOsdsNaturePlayer& GetPlayer() const { return Player; }

private:
	struct FSinger
	{
		bool bActive = false;
		EOsdsNatureVoice Voice = EOsdsNatureVoice::Robin;
		FVector2d PosM = FVector2d::ZeroVector;
		/** This one's own pitch, and which of its songs it sings. */
		double Tune = 1.0;
		double Print = 0.0;
		int32 Style = 0;
		int32 Note = 0;
		int32 Notes = 1;
		int32 SongsLeft = 1;
		/** Samples of silence before the next note, then the note. */
		int32 Wait = 0;
		int32 At = 0;
		int32 Length = 0;
		int32 GapAfter = 0;
		double Hz = 1000.0;
		double HzStep = 1.0;
		double Amp = 0.0;
		double Edge = 1.0;
		double Second = 0.0;
		double WarbleStep = 0.0;
		double WarbleFm = 0.0;
		double WarbleAm = 0.0;
		double Warble = 0.0;
		double Rough = 0.0;
		double Phase = 0.0;
		double GainL = 0.0;
		double GainR = 0.0;
		double AirDbPerM = 0.0;
	};

	/** 0..1 and -1..1. */
	double Random();
	double Noise();
	void RenderChunk(float* Out, int32 Frames, const FInputs& In);
	void Populate(const FInputs& In);
	void Settle(FSinger& S, const FInputs& In);
	void NextNote(FSinger& S, const FInputs& In);
	void SetNote(FSinger& S, double Seconds, double GapSeconds, double FromHz, double ToHz, double Level);
	void EarGains(const FSinger& S, const FInputs& In, double& OutL, double& OutR) const;

	FSinger Singers[MaxSingers];
	FOsdsNaturePlayer Player;
	uint32 State = 1u;
	int32 FirstVoice = 0;
	FVector2d LastEarM = FVector2d::ZeroVector;
	bool bHasEar = false;
	double Gain = 0.0;
	double CabinMix = 0.0;
	double LeafLevel = 0.0;
	double LeafHp[2] = {};
	double LeafLp1[2] = {};
	double LeafLp2[2] = {};
	double Gust = 0.0;
	FOsdsCabinFilter Cabin[2];
};
