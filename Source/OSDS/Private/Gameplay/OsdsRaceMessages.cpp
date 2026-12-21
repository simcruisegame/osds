// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsRaceMessages.h"

void FOsdsRaceMessages::Add(EOsdsRaceMessage Kind, const FString& Text, double Seconds, double ExpireS)
{
	if (Text.IsEmpty()) return;
	for (auto It = LastAt.CreateIterator(); It; ++It) if (ClockS - It.Value() >= RepeatS) It.RemoveCurrent();
	if (LastAt.Contains(Text) || Waiting.ContainsByPredicate([&Text](const FItem& W) { return W.Text == Text; })) return;
	if (Kind == EOsdsRaceMessage::Flag)
	{
		for (int32 i = Waiting.Num() - 1; i >= 0; --i)
		{
			const bool bLasting = Waiting[i].Kind == EOsdsRaceMessage::Order && Waiting[i].ExpireS <= 0.0;
			if (Waiting[i].AddedRunS >= RunS || bLasting) continue;
			LastAt.Remove(Waiting[i].Text);  // never shown: it may come again
			Waiting.RemoveAt(i);
		}
	}
	FItem& Item = Waiting.AddDefaulted_GetRef();
	Item.Kind = Kind;
	Item.Text = Text;
	Item.Seconds = Seconds;
	Item.AddedS = ClockS;
	Item.AddedRunS = RunS;
	Item.ExpireS = ExpireS > 0.0 ? ExpireS : Kind == EOsdsRaceMessage::Danger ? DangerS : 0.0;
	LastAt.Add(Text, ClockS);
}

void FOsdsRaceMessages::Step(double Dt, bool bHold, bool bPaused)
{
	if (!bPaused) RunS += Dt;
	if (!bHold) ClockS += Dt;
	for (int32 i = Waiting.Num() - 1; i >= 0; --i)
	{
		const FItem& W = Waiting[i];
		const bool bExpired = W.ExpireS > 0.0 && RunS - W.AddedRunS > W.ExpireS;
		const bool bStale = W.Kind == EOsdsRaceMessage::News && ClockS - W.AddedS > StaleS;
		if (!bExpired && !bStale) continue;
		LastAt.Remove(W.Text);  // never shown: it may come again
		Waiting.RemoveAt(i);
	}
	if (bHold) return;
	if (!Now.Text.IsEmpty())
	{
		ShownS += Dt;
		if (ShownS < (Waiting.Num() > 0 ? MinShownS : FMath::Max(Now.Seconds, MinShownS))) return;
		Now = FItem();
	}
	int32 Next = INDEX_NONE;
	for (int32 i = 0; i < Waiting.Num(); ++i) if (Next == INDEX_NONE || Waiting[i].Kind < Waiting[Next].Kind) Next = i;
	if (Next == INDEX_NONE) return;
	Now = Waiting[Next];
	Waiting.RemoveAt(Next);
	ShownS = 0.0;
	LastAt.Add(Now.Text, ClockS);
}

void FOsdsRaceMessages::Clear()
{
	Now = FItem();
	Waiting.Reset();
	LastAt.Reset();
	ShownS = 0.0;
}
