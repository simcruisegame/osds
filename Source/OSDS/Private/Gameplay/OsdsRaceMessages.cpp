// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsRaceMessages.h"

void FOsdsRaceMessages::Add(EOsdsRaceMessage Kind, const FString& Text, double Seconds)
{
	if (Text.IsEmpty()) return;
	for (auto It = LastAt.CreateIterator(); It; ++It) if (ClockS - It.Value() >= RepeatS) It.RemoveCurrent();
	if (LastAt.Contains(Text) || Waiting.ContainsByPredicate([&Text](const FItem& W) { return W.Text == Text; })) return;
	if (Kind == EOsdsRaceMessage::Flag)
	{
		for (int32 i = Waiting.Num() - 1; i >= 0; --i)
		{
			if (Waiting[i].AddedS >= ClockS || Waiting[i].Kind == EOsdsRaceMessage::Order) continue;
			LastAt.Remove(Waiting[i].Text);  // never shown: it may come again
			Waiting.RemoveAt(i);
		}
	}
	FItem& Item = Waiting.AddDefaulted_GetRef();
	Item.Kind = Kind;
	Item.Text = Text;
	Item.Seconds = Seconds;
	Item.AddedS = ClockS;
	LastAt.Add(Text, ClockS);
}

void FOsdsRaceMessages::Step(double Dt, bool bHold)
{
	ClockS += Dt;
	if (bHold) return;
	if (!Now.Text.IsEmpty())
	{
		ShownS += Dt;
		if (ShownS < (Waiting.Num() > 0 ? MinShownS : FMath::Max(Now.Seconds, MinShownS))) return;
		Now = FItem();
	}
	Waiting.RemoveAll([this](const FItem& W) { return W.Kind == EOsdsRaceMessage::News && ClockS - W.AddedS > StaleS; });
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
