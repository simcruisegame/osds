// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/** What a race message is, the most urgent first. */
enum class EOsdsRaceMessage : uint8
{
	/** A hazard on the track. */
	Danger,
	/** The whole field's flag: yellow, safety car, red, green, the finish. */
	Flag,
	/** Something this driver must do: a lane, a penalty, a flag shown to it alone. */
	Order,
	News,
};

/**
 * The race's messages, one at a time, each for at least MinShownS: the most urgent first, then in the order they came. A new
 * flag drops what waited from before it (an old flag, a hazard, news), not orders. The same text is not shown twice within
 * RepeatS. Pure C++ (no world): the HUD steps it and draws GetShown().
 */
class OSDS_API FOsdsRaceMessages
{
public:
	static constexpr double MinShownS = 2.5;
	static constexpr double RepeatS = 10.0;
	/** News that has waited this long is dropped (s, estimate). */
	static constexpr double StaleS = 20.0;
	/** A message fits one line of the card (letters). */
	static constexpr int32 MaxLetters = 60;

	/** Seconds: how long it stays when nothing waits behind it. */
	void Add(EOsdsRaceMessage Kind, const FString& Text, double Seconds);
	/** One frame. bHold: another card or a menu is over the messages, so none may pass unseen. */
	void Step(double Dt, bool bHold = false);
	void Clear();
	const FString& GetShown() const { return Now.Text; }
	bool HasAny() const { return !Now.Text.IsEmpty() || Waiting.Num() > 0; }

private:
	struct FItem
	{
		EOsdsRaceMessage Kind = EOsdsRaceMessage::News;
		FString Text;
		double Seconds = 0.0, AddedS = 0.0;
	};
	FItem Now;
	TArray<FItem> Waiting;
	/** When each text was last asked for or shown. */
	TMap<FString, double> LastAt;
	double ClockS = 0.0, ShownS = 0.0;
};
