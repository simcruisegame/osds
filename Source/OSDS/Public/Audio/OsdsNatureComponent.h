// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Components/SynthComponent.h"
#include "Audio/OsdsNatureSynth.h"
#include "OsdsNatureComponent.generated.h"

/**
 * Plays FOsdsNatureSynth (stereo, 22.05 kHz) round the player: birds, insects, frogs, leaves. The driven car
 * owns it and calls UpdateNature each frame; once a second it reads the sky, the weather and the tile under the
 * ear. Without them it is silent. osds.Audio.Nature 0 turns it off; the World volume covers it.
 * osds.Audio.NatureRecordings adds the recordings of data/sound/nature, loaded once on a worker thread.
 */
UCLASS(ClassGroup = OSDS, meta = (BlueprintSpawnableComponent))
class OSDS_API UOsdsNatureComponent : public USynthComponent
{
	GENERATED_BODY()

public:
	UOsdsNatureComponent(const FObjectInitializer& ObjectInitializer);

	/** osds.Audio.Nature. */
	static bool IsWanted();

	/** Game thread, each frame. EngineShare: below 0 off or electric, 0 idle .. 1 at the limiter. */
	void UpdateNature(const FVector& EarCm, double ViewYawDeg, double HeadingYawDeg, double SpeedMps, double EngineShare, bool bCabin);

protected:
	virtual bool Init(int32& SampleRate) override;
	virtual int32 OnGenerateAudio(float* OutAudio, int32 NumSamples) override;

private:
	/** The sky, the weather and the ground round the ear; bKnown false when something is missing. */
	OsdsNature::FConditions ReadConditions(const FVector& EarCm);

	FOsdsNatureSynth Synth;
	FCriticalSection InputsLock;
	FOsdsNatureSynth::FInputs Latest;

	/** The nearest shore and stream round the ear, from the drawn water of the tiles about it. */
	void ReadWater(const class AOsdsWorldStreamer& Streamer, const struct FOsdsWorldFrame& Frame, const FVector& EarCm, OsdsNature::FConditions& Out);

	OsdsNature::FLevels Levels;
	FOsdsNaturePlayer::FInputs Recordings;
	double NextReadAt = 0.0;
	double EarSpeedMps = 0.0;
	FVector2d LastEarM = FVector2d::ZeroVector;
	/** The share of a tile's ground under buildings, kept while the ear stays on the tile. */
	const struct FOsdsTileBuild* BuiltOf = nullptr;
	FIntPoint BuiltTile = FIntPoint::ZeroValue;
	double BuiltShare = 0.0;
};
