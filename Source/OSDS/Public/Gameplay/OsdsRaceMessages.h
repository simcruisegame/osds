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
 * flag drops what waited from before it (an old flag, a hazard, news), not lasting orders (a penalty, a lane). What is true
 * for a moment only (a hazard, a blue flag) has an expiry and is dropped unshown after it. The same text is not shown twice
 * within RepeatS. Pure C++ (no world): the HUD steps it and draws GetShown().
 */
class OSDS_API FOsdsRaceMessages
{
public:
	static constexpr double MinShownS = 2.5;
	static constexpr double RepeatS = 10.0;
	/** News that has waited this long is dropped (s, estimate). */
	static constexpr double StaleS = 20.0;
	/** A hazard not shown by then is old (s, estimate): two waiting behind a message are still both shown. */
	static constexpr double DangerS = 6.0;
	/** The same for a momentary order: a blue flag, the pace car's lights (s, estimate). */
	static constexpr double MomentS = 3.0;
	/** A message fits one line of the card (letters). */
	static constexpr int32 MaxLetters = 60;

	/** Seconds: how long it stays when nothing waits behind it. ExpireS: dropped if it has not been shown this many seconds
	 *  of the race later (0: a hazard after DangerS, anything else never). */
	void Add(EOsdsRaceMessage Kind, const FString& Text, double Seconds, double ExpireS = 0.0);
	/** One frame. bHold: another card or a menu is over the messages: none passes unseen and news does not go stale.
	 *  bPaused: the race stands still too; without it the expiry and RepeatS run on behind the menu. */
	void Step(double Dt, bool bHold = false, bool bPaused = false);
	void Clear();
	const FString& GetShown() const { return Now.Text; }
	bool HasAny() const { return !Now.Text.IsEmpty() || Waiting.Num() > 0; }

private:
	struct FItem
	{
		EOsdsRaceMessage Kind = EOsdsRaceMessage::News;
		FString Text;
		double Seconds = 0.0, AddedS = 0.0;
		/** RunS when it was added, and how long after that it is still true (0: no limit). */
		double AddedRunS = 0.0, ExpireS = 0.0;
	};
	FItem Now;
	TArray<FItem> Waiting;
	/** When each text was last asked for or shown (RunS). */
	TMap<FString, double> LastAt;
	/** ClockS: the time the messages were not held (for StaleS only). RunS: the race's time, which runs on behind a menu that does not pause. */
	double ClockS = 0.0, RunS = 0.0, ShownS = 0.0;
};
