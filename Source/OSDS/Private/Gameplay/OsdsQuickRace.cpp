// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsQuickRace.h"

#include "Dom/JsonObject.h"
#include "Gameplay/OsdsRaceSeason.h"
#include "Gameplay/OsdsRaceSeries.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OsdsTileData.h"

void FOsdsQuickRace::ApplyTo(FOsdsRaceLength& Length) const
{
	Length.Share = 0.0;
	Length.Laps = Laps;
	Length.TimeLimitS = 0.0;
	Length.StageEnds.Reset();
	if (bStages) Length.StageEnds = OsdsRaceSeries::ScaleStages(Length.FullStageEnds, Length.FullLaps, Laps);
	Length.Why = FString::Printf(TEXT("the quick race %s"), *Id);
}

FString FOsdsQuickRace::Note(const FString& TrackName, int32 AtLaps) const
{
	const int32 Shown = AtLaps > 0 ? AtLaps : Laps;
	return FString::Printf(TEXT("%d %s, %d %s at %s"), Cars + 1, *CarsName, Shown, Shown == 1 ? TEXT("lap") : TEXT("laps"), *TrackName);
}

FString FOsdsQuickRace::TitleAt(int32 AtLaps) const
{
	return AtLaps <= 0 || AtLaps == Laps ? Title : FString(TEXT("Quick race"));
}

bool OsdsQuickRace::Parse(const FString& Json, TArray<FOsdsQuickRace>& Out, FString* OutError)
{
	auto Fail = [&Out, OutError](const FString& Why) { Out.Reset(); if (OutError) *OutError = Why; return false; };
	Out.Reset();
	TSharedPtr<FJsonObject> Root;
	const TArray<TSharedPtr<FJsonValue>>* Races = nullptr;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Root) || !Root.IsValid()) return Fail(TEXT("quick.json does not parse"));
	if (!Root->TryGetArrayField(TEXT("races"), Races)) return Fail(TEXT("quick.json has no races"));
	for (const TSharedPtr<FJsonValue>& V : *Races)
	{
		if (!V.IsValid() || V->Type != EJson::Object) return Fail(TEXT("a quick race is not an object"));
		const TSharedPtr<FJsonObject> O = V->AsObject();
		FOsdsQuickRace R;
		O->TryGetStringField(TEXT("id"), R.Id);
		O->TryGetStringField(TEXT("title"), R.Title);
		O->TryGetStringField(TEXT("track"), R.TrackId);
		O->TryGetStringField(TEXT("car"), R.CarId);
		O->TryGetStringField(TEXT("cars_name"), R.CarsName);
		O->TryGetNumberField(TEXT("laps"), R.Laps);
		O->TryGetNumberField(TEXT("cars"), R.Cars);
		O->TryGetBoolField(TEXT("stages"), R.bStages);
		if (R.Id.IsEmpty() || R.Title.IsEmpty() || R.TrackId.IsEmpty() || R.CarId.IsEmpty() || R.CarsName.IsEmpty()) return Fail(TEXT("a quick race lacks its id, title, track, car or cars_name"));
		// 11: the most race cars the race runs (osds.Race.Cars).
		if (R.Laps < 1 || R.Laps > 1000 || R.Cars < 1 || R.Cars > 11) return Fail(FString::Printf(TEXT("quick race %s: %d laps, %d cars"), *R.Id, R.Laps, R.Cars));
		Out.Add(MoveTemp(R));
	}
	return true;
}

const TArray<FOsdsQuickRace>& OsdsQuickRace::All()
{
	static const TArray<FOsdsQuickRace> Races = []()
	{
		TArray<FOsdsQuickRace> Read;
		const FString Path = FPaths::Combine(OsdsTileData::RepositoryRoot(), TEXT("data"), TEXT("racing"), TEXT("quick.json"));
		FString Json, Error = TEXT("no such file");
		if (!FFileHelper::LoadFileToString(Json, *Path) || !Parse(Json, Read, &Error)) UE_LOG(LogTemp, Warning, TEXT("OSDS quick races not loaded from %s: %s"), *Path, *Error);
		return Read;
	}();
	return Races;
}

const FOsdsQuickRace* OsdsQuickRace::Find(const FString& Id)
{
	if (Id.IsEmpty()) return nullptr;
	if (const FOsdsQuickRace* Quick = All().FindByPredicate([&Id](const FOsdsQuickRace& R) { return R.Id == Id; })) return Quick;
	int32 Race = INDEX_NONE;
	const FOsdsSeasonPlan* Season = OsdsRaceSeason::PlanOf(Id, Race);
	return Season ? &Season->Races[Race] : nullptr;
}

double FOsdsRaceRobotResult::P95(TArray<float> FrameMs)
{
	if (FrameMs.IsEmpty()) return 0.0;
	FrameMs.Sort();
	return FrameMs[FMath::Clamp(FMath::CeilToInt32(0.95 * FrameMs.Num()) - 1, 0, FrameMs.Num() - 1)];
}

FString FOsdsRaceRobotResult::Line(int32 Index, int32 Of, double P95Ms) const
{
	return FString::Printf(TEXT("RACEROBOT race %d of %d: end=%s minutes=%.2f green=%.2f cars=%d finishers=%d stuck=%d off=%d laps=%d p95ms=%.1f"),
		Index, Of, *End, GridToFlagS / 60.0, GreenToFlagS / 60.0, Cars, Finishers, Stuck, Off, Laps, P95Ms);
}
