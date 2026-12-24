// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsRaceSeason.h"

#include "Dom/JsonObject.h"
#include "Gameplay/OsdsPreferences.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTracks.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsSeason, Log, All);

namespace
{
	TAutoConsoleVariable<int32> CVarRaceSeason(TEXT("osds.Race.Season"), 1, TEXT("1: seasons, a set of races with a points table kept on this PC (the start screen's Season row). 0: none."));

	const TCHAR* const SeasonRacePrefix = TEXT("season/");

	struct FSeasonData
	{
		TArray<FOsdsSeasonPlan> Plans;
		TArray<int32> Points;
	};

	const FSeasonData& SeasonData()
	{
		static const FSeasonData Data = []()
		{
			FSeasonData Read;
			const FString Path = FPaths::Combine(OsdsTileData::RepositoryRoot(), TEXT("data"), TEXT("racing"), TEXT("seasons.json"));
			FString Json, Error = TEXT("no such file");
			if (!FFileHelper::LoadFileToString(Json, *Path) || !OsdsRaceSeason::Parse(Json, Read.Plans, Read.Points, &Error))
			{
				UE_LOG(LogOsdsSeason, Warning, TEXT("OSDS seasons not loaded from %s: %s"), *Path, *Error);
			}
			return Read;
		}();
		return Data;
	}

	/** A before B: more points, then the better places counted from the wins down. */
	bool IsSeasonRowAhead(const FOsdsSeasonRow& A, const FOsdsSeasonRow& B)
	{
		if (A.Points != B.Points) return A.Points > B.Points;
		for (int32 i = 0; i < FMath::Max(A.Places.Num(), B.Places.Num()); ++i)
		{
			const int32 Na = A.Places.IsValidIndex(i) ? A.Places[i] : 0, Nb = B.Places.IsValidIndex(i) ? B.Places[i] : 0;
			if (Na != Nb) return Na > Nb;
		}
		return false;
	}
}

bool FOsdsSeasonRow::IsPlayer() const
{
	return Name == OsdsRaceSeason::PlayerName;
}

bool OsdsRaceSeason::IsOn()
{
	return CVarRaceSeason.GetValueOnGameThread() != 0;
}

bool OsdsRaceSeason::Parse(const FString& Json, TArray<FOsdsSeasonPlan>& OutPlans, TArray<int32>& OutPoints, FString* OutError)
{
	auto Fail = [&](const FString& Why) { OutPlans.Reset(); OutPoints.Reset(); if (OutError) *OutError = Why; return false; };
	OutPlans.Reset();
	OutPoints.Reset();
	TSharedPtr<FJsonObject> Root;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Root) || !Root.IsValid()) return Fail(TEXT("seasons.json does not parse"));
	const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
	if (!Root->TryGetArrayField(TEXT("points"), List)) return Fail(TEXT("seasons.json has no points"));
	for (const TSharedPtr<FJsonValue>& V : *List)
	{
		double P = 0.0;
		if (!V.IsValid() || !V->TryGetNumber(P) || P < 0.0 || P > 1000.0) return Fail(TEXT("points that are not a number from 0 to 1000"));
		// A better place never earns less.
		if (OutPoints.Num() > 0 && P > OutPoints.Last()) return Fail(TEXT("points that rise with a worse place"));
		OutPoints.Add(FMath::RoundToInt32(P));
	}
	if (OutPoints.IsEmpty()) return Fail(TEXT("seasons.json has no points"));
	if (!Root->TryGetArrayField(TEXT("seasons"), List)) return Fail(TEXT("seasons.json has no seasons"));
	for (const TSharedPtr<FJsonValue>& V : *List)
	{
		if (!V.IsValid() || V->Type != EJson::Object) return Fail(TEXT("a season is not an object"));
		const TSharedPtr<FJsonObject> O = V->AsObject();
		FOsdsSeasonPlan Plan;
		FOsdsQuickRace Same;
		O->TryGetStringField(TEXT("id"), Plan.Id);
		O->TryGetStringField(TEXT("title"), Plan.Title);
		O->TryGetStringField(TEXT("car"), Same.CarId);
		O->TryGetStringField(TEXT("cars_name"), Same.CarsName);
		O->TryGetNumberField(TEXT("cars"), Same.Cars);
		if (Plan.Id.IsEmpty() || Plan.Id.Contains(TEXT("/")) || Plan.Title.IsEmpty() || Same.CarId.IsEmpty() || Same.CarsName.IsEmpty()) return Fail(TEXT("a season lacks its id, title, car or cars_name"));
		// 11: the most race cars the race runs (osds.Race.Cars).
		if (Same.Cars < 1 || Same.Cars > 11) return Fail(FString::Printf(TEXT("season %s: %d cars"), *Plan.Id, Same.Cars));
		const TArray<TSharedPtr<FJsonValue>>* Races = nullptr;
		if (!O->TryGetArrayField(TEXT("races"), Races) || Races->Num() < 2) return Fail(FString::Printf(TEXT("season %s has fewer than two races"), *Plan.Id));
		for (int32 i = 0; i < Races->Num(); ++i)
		{
			const TSharedPtr<FJsonValue>& RaceValue = (*Races)[i];
			if (!RaceValue.IsValid() || RaceValue->Type != EJson::Object) return Fail(FString::Printf(TEXT("season %s: a race is not an object"), *Plan.Id));
			FOsdsQuickRace Race = Same;
			RaceValue->AsObject()->TryGetStringField(TEXT("track"), Race.TrackId);
			RaceValue->AsObject()->TryGetNumberField(TEXT("laps"), Race.Laps);
			if (Race.TrackId.IsEmpty() || Race.Laps < 1 || Race.Laps > 1000) return Fail(FString::Printf(TEXT("season %s, race %d: track \"%s\", %d laps"), *Plan.Id, i + 1, *Race.TrackId, Race.Laps));
			Race.Id = FString::Printf(TEXT("%s%s/%d"), SeasonRacePrefix, *Plan.Id, i);
			Race.Title = FString::Printf(TEXT("Race %d of %d"), i + 1, Races->Num());
			Plan.Races.Add(MoveTemp(Race));
		}
		OutPlans.Add(MoveTemp(Plan));
	}
	return true;
}

const TArray<FOsdsSeasonPlan>& OsdsRaceSeason::All()
{
	return SeasonData().Plans;
}

const TArray<int32>& OsdsRaceSeason::Points()
{
	return SeasonData().Points;
}

const FOsdsSeasonPlan* OsdsRaceSeason::Find(const FString& SeasonId)
{
	return SeasonId.IsEmpty() ? nullptr : All().FindByPredicate([&SeasonId](const FOsdsSeasonPlan& P) { return P.Id == SeasonId; });
}

const FOsdsSeasonPlan* OsdsRaceSeason::PlanOf(const FString& QuickId, int32& OutRace)
{
	OutRace = INDEX_NONE;
	if (!QuickId.StartsWith(SeasonRacePrefix)) return nullptr;
	for (const FOsdsSeasonPlan& Plan : All())
	{
		OutRace = Plan.Races.IndexOfByPredicate([&QuickId](const FOsdsQuickRace& R) { return R.Id == QuickId; });
		if (OutRace != INDEX_NONE) return &Plan;
	}
	return nullptr;
}

TArray<FOsdsSeasonRow> OsdsRaceSeason::Table(const TArray<FOsdsSeasonResult>& Results, const TArray<int32>& Points)
{
	TArray<FOsdsSeasonRow> Rows;
	for (const FOsdsSeasonResult& Result : Results)
	{
		for (int32 Place = 0; Place < Result.Order.Num(); ++Place)
		{
			const FString& Name = Result.Order[Place];
			FOsdsSeasonRow* Row = Rows.FindByPredicate([&Name](const FOsdsSeasonRow& R) { return R.Name == Name; });
			if (!Row)
			{
				Row = &Rows.AddDefaulted_GetRef();
				Row->Name = Name;
			}
			Row->Points += Points.IsValidIndex(Place) ? Points[Place] : 0;
			if (Row->Places.Num() <= Place) Row->Places.SetNumZeroed(Place + 1);
			++Row->Places[Place];
		}
	}
	Rows.StableSort([](const FOsdsSeasonRow& A, const FOsdsSeasonRow& B) { return IsSeasonRowAhead(A, B); });
	return Rows;
}

FString OsdsRaceSeason::TableText(const TArray<FOsdsSeasonRow>& Rows)
{
	FString Out;
	for (int32 i = 0; i < Rows.Num(); ++i) Out += FString::Printf(TEXT("%s%d.  %s   %d"), i > 0 ? TEXT("\n") : TEXT(""), i + 1, *Rows[i].Name, Rows[i].Points);
	return Out;
}

int32 OsdsRaceSeason::PlayerPlace(const TArray<FOsdsSeasonRow>& Rows)
{
	return Rows.IndexOfByPredicate([](const FOsdsSeasonRow& R) { return R.IsPlayer(); }) + 1;
}

FOsdsSeasonBook& FOsdsSeasonBook::Get()
{
	static FOsdsSeasonBook Book;
	static const bool bLoaded = []()
	{
		Book.bPersistent = OsdsPreferences::IsEnabled();
		FString Text;
		if (Book.bPersistent && FFileHelper::LoadFileToString(Text, *Path(), FFileHelper::EHashOptions::None, FILEREAD_Silent) && !Book.FromJson(Text))
		{
			// Damaged, or from a newer game: start a new book and keep that file for its owner.
			const FString Old = Path() + TEXT(".old");
			IFileManager::Get().Move(*Old, *Path(), true);
			UE_LOG(LogOsdsSeason, Display, TEXT("The season could not be read: a new one starts, the old file is %s"), *Old);
		}
		return true;
	}();
	(void)bLoaded;
	return Book;
}

FString FOsdsSeasonBook::Path()
{
	return FPaths::Combine(FPaths::GetPath(OsdsPreferences::Path()), TEXT("season.json"));
}

TArray<FOsdsSeasonResult> FOsdsSeasonBook::Results(const FOsdsSeasonPlan& Plan) const
{
	TArray<FOsdsSeasonResult> Out;
	if (const TArray<FOsdsSeasonResult>* Have = Run.Find(Plan.Id))
	{
		for (int32 i = 0; i < Have->Num() && Plan.Races.IsValidIndex(i) && (*Have)[i].TrackId == Plan.Races[i].TrackId; ++i) Out.Add((*Have)[i]);
	}
	return Out;
}

bool FOsdsSeasonBook::SetResult(const FOsdsSeasonPlan& Plan, int32 Race, const FOsdsSeasonResult& Result)
{
	TArray<FOsdsSeasonResult> Have = Results(Plan);
	if (!Plan.Races.IsValidIndex(Race) || Result.TrackId != Plan.Races[Race].TrackId || !Result.Order.Contains(OsdsRaceSeason::PlayerName)) return false;
	if (Race != Have.Num() && Race != Have.Num() - 1) return false;
	if (Have.IsValidIndex(Race))
	{
		if (Have[Race].Order == Result.Order && Have[Race].Laps == Result.Laps) return false;
		Have[Race] = Result;
	}
	else
	{
		Have.Add(Result);
	}
	Run.Add(Plan.Id, MoveTemp(Have));
	Current = Plan.Id;
	Save();
	return true;
}

void FOsdsSeasonBook::Restart(const FString& SeasonId)
{
	Run.Remove(SeasonId);
	Current = SeasonId;
	Save();
}

void FOsdsSeasonBook::SetCurrent(const FString& SeasonId)
{
	if (Current == SeasonId) return;
	Current = SeasonId;
	Save();
}

FString FOsdsSeasonBook::ToJson() const
{
	const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetNumberField(TEXT("version"), Version);
	Root->SetStringField(TEXT("current"), Current);
	TArray<TSharedPtr<FJsonValue>> Seasons;
	for (const TPair<FString, TArray<FOsdsSeasonResult>>& S : Run)
	{
		const TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
		O->SetStringField(TEXT("season"), S.Key);
		TArray<TSharedPtr<FJsonValue>> Races;
		for (const FOsdsSeasonResult& R : S.Value)
		{
			const TSharedRef<FJsonObject> Race = MakeShared<FJsonObject>();
			Race->SetStringField(TEXT("track"), R.TrackId);
			Race->SetNumberField(TEXT("laps"), R.Laps);
			TArray<TSharedPtr<FJsonValue>> Order;
			for (const FString& Name : R.Order) Order.Add(MakeShared<FJsonValueString>(Name));
			Race->SetArrayField(TEXT("order"), Order);
			Races.Add(MakeShared<FJsonValueObject>(Race));
		}
		O->SetArrayField(TEXT("races"), Races);
		Seasons.Add(MakeShared<FJsonValueObject>(O));
	}
	Root->SetArrayField(TEXT("seasons"), Seasons);
	FString Text;
	const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Text);
	FJsonSerializer::Serialize(Root, Writer);
	return Text;
}

bool FOsdsSeasonBook::FromJson(const FString& Json)
{
	Current.Reset();
	Run.Reset();
	TSharedPtr<FJsonObject> Root;
	double FileVersion = 0.0;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Root) || !Root.IsValid() || !Root->TryGetNumberField(TEXT("version"), FileVersion)
		|| FileVersion < 1.0 || FileVersion > Version) return false;
	Root->TryGetStringField(TEXT("current"), Current);
	const TArray<TSharedPtr<FJsonValue>>* Seasons = nullptr;
	if (!Root->TryGetArrayField(TEXT("seasons"), Seasons)) return true;
	for (const TSharedPtr<FJsonValue>& V : *Seasons)
	{
		if (!V.IsValid() || V->Type != EJson::Object) continue;
		const TSharedPtr<FJsonObject> O = V->AsObject();
		FString Id;
		const TArray<TSharedPtr<FJsonValue>>* Races = nullptr;
		if (!O->TryGetStringField(TEXT("season"), Id) || Id.IsEmpty() || !O->TryGetArrayField(TEXT("races"), Races)) continue;
		TArray<FOsdsSeasonResult> Read;
		for (const TSharedPtr<FJsonValue>& RaceValue : *Races)
		{
			// A race that cannot be read ends the season there: the ones after it would count for the wrong race.
			if (!RaceValue.IsValid() || RaceValue->Type != EJson::Object) break;
			const TSharedPtr<FJsonObject> Race = RaceValue->AsObject();
			FOsdsSeasonResult R;
			const TArray<TSharedPtr<FJsonValue>>* Order = nullptr;
			if (!Race->TryGetStringField(TEXT("track"), R.TrackId) || !Race->TryGetArrayField(TEXT("order"), Order)) break;
			R.TrackId = OsdsTracks::IdNow(R.TrackId);
			Race->TryGetNumberField(TEXT("laps"), R.Laps);
			for (const TSharedPtr<FJsonValue>& Name : *Order)
			{
				FString Text;
				if (Name.IsValid() && Name->TryGetString(Text) && !Text.IsEmpty()) R.Order.AddUnique(Text);
			}
			Read.Add(MoveTemp(R));
		}
		Run.Add(Id, MoveTemp(Read));
	}
	return true;
}

void FOsdsSeasonBook::Save() const
{
	if (!bPersistent) return;
	// Whole to a temporary file, then moved into place: a crash never leaves half a file. A few kilobytes, at the end of a race or from a menu.
	const FString Final = Path(), Temp = Final + FString::Printf(TEXT(".%u.tmp"), FPlatformProcess::GetCurrentProcessId());
	if (!FFileHelper::SaveStringToFile(ToJson(), *Temp, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) || !IFileManager::Get().Move(*Final, *Temp, /*bReplace=*/ true))
	{
		UE_LOG(LogOsdsSeason, Warning, TEXT("The season was not saved to %s"), *Final);
	}
}
