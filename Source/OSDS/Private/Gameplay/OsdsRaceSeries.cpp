// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsRaceSeries.h"

#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OsdsTileData.h"

namespace
{
	struct FLoaded
	{
		TMap<FString, FOsdsSeriesRules> Series;
		/** Class key -> series id. */
		TMap<FString, FString> Classes;
		TMap<FString, TArray<FOsdsRaceEvent>> Events;
		TArray<int32> Presets;
		int32 DefaultPreset = 10;
		TArray<FString> RefOrder;
		bool bLoaded = false;
	};

	FLoaded& Data()
	{
		static FLoaded D;
		return D;
	}

	EOsdsPenalty PenaltyOf(const FString& S)
	{
		if (S == TEXT("time5")) return EOsdsPenalty::Time5;
		if (S == TEXT("drive_through")) return EOsdsPenalty::DriveThrough;
		if (S == TEXT("stop_go")) return EOsdsPenalty::StopGo;
		if (S == TEXT("tail")) return EOsdsPenalty::Tail;
		if (S == TEXT("give_back")) return EOsdsPenalty::GiveBack;
		return EOsdsPenalty::None;
	}

	TArray<double> Numbers(const TSharedPtr<FJsonObject>& O, const TCHAR* Field)
	{
		TArray<double> Out;
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (O->TryGetArrayField(Field, A)) for (const TSharedPtr<FJsonValue>& V : *A) Out.Add(V->AsNumber());
		return Out;
	}

	FOsdsSeriesRules ParseRules(const FString& Id, const TSharedPtr<FJsonObject>& O)
	{
		FOsdsSeriesRules R;
		R.Id = Id;
		O->TryGetStringField(TEXT("name"), R.Name);
		O->TryGetStringField(TEXT("short"), R.Short);
		O->TryGetStringField(TEXT("event_series"), R.EventSeries);
		O->TryGetStringField(TEXT("safety_car_name"), R.SafetyCarName);
		const FString Dist = O->GetStringField(TEXT("distance"));
		R.Distance = Dist == TEXT("event") ? EOsdsDistanceRule::Event : Dist == TEXT("event_time") ? EOsdsDistanceRule::EventTime
			: Dist == TEXT("fixed_305km") ? EOsdsDistanceRule::Fia305 : EOsdsDistanceRule::Reference;
		O->TryGetNumberField(TEXT("fixed_distance_km"), R.FiaDistanceKm);
		O->TryGetNumberField(TEXT("fallback_hours"), R.FallbackHours);
		O->TryGetNumberField(TEXT("fallback_miles"), R.FallbackMiles);
		O->TryGetBoolField(TEXT("stages"), R.bStages);
		O->TryGetBoolField(TEXT("stage_caution"), R.bStageCaution);
		O->TryGetNumberField(TEXT("stage_break_merge_laps"), R.StageBreakMergeLaps);
		R.FallbackStageSharesOval = Numbers(O, TEXT("fallback_stage_shares_oval"));
		R.FallbackStageSharesRoad = Numbers(O, TEXT("fallback_stage_shares_road"));
		O->TryGetBoolField(TEXT("free_pass"), R.bFreePass);
		O->TryGetBoolField(TEXT("overtime"), R.bOvertime);
		O->TryGetNumberField(TEXT("overtime_laps"), R.OvertimeLaps);
		O->TryGetBoolField(TEXT("finish_under_caution"), R.bFinishUnderCaution);
		O->TryGetNumberField(TEXT("lapped_to_rear_late_share"), R.LappedToRearLateShare);
		O->TryGetNumberField(TEXT("restart_abreast"), R.RestartAbreast);
		O->TryGetBoolField(TEXT("choose_rule"), R.bChooseRule);
		R.bLineupByScore = O->GetStringField(TEXT("lineup")) == TEXT("score");
		R.bSafetyCar = O->GetStringField(TEXT("road_caution")) == TEXT("safety_car");
		O->TryGetBoolField(TEXT("local_yellow"), R.bLocalYellow);
		O->TryGetBoolField(TEXT("vsc"), R.bVsc);
		O->TryGetNumberField(TEXT("vsc_after_s"), R.VscAfterS);
		O->TryGetNumberField(TEXT("vsc_speed_share"), R.VscSpeedShare);
		O->TryGetNumberField(TEXT("vsc_max_s"), R.VscMaxS);
		O->TryGetBoolField(TEXT("unlap_under_caution"), R.bUnlapUnderCaution);
		const FString Blue = O->GetStringField(TEXT("blue_flag"));
		R.Blue = Blue == TEXT("mandatory") ? EOsdsBlueFlag::Mandatory : Blue == TEXT("command_road") ? EOsdsBlueFlag::CommandRoad
			: Blue == TEXT("courtesy") ? EOsdsBlueFlag::Courtesy : EOsdsBlueFlag::None;
		O->TryGetBoolField(TEXT("white_flag_last_lap"), R.bWhiteFlagLastLap);
		R.CautionPass = PenaltyOf(O->GetStringField(TEXT("caution_pass")));
		R.RestartJump = PenaltyOf(O->GetStringField(TEXT("restart_jump")));
		R.BlueIgnore = PenaltyOf(O->GetStringField(TEXT("blue_ignore")));
		R.LocalYellowPass = PenaltyOf(O->GetStringField(TEXT("local_yellow_pass")));
		O->TryGetNumberField(TEXT("drive_through_s"), R.DriveThroughS);
		O->TryGetNumberField(TEXT("stop_go_s"), R.StopGoS);
		O->TryGetBoolField(TEXT("red_clock_stops"), R.bRedClockStops);
		const TArray<TSharedPtr<FJsonValue>>* Pack = nullptr;
		if (O->TryGetArrayField(TEXT("pack_drafting_tracks"), Pack)) for (const TSharedPtr<FJsonValue>& V : *Pack) R.PackDraftingTracks.Add(V->AsString());
		const TSharedPtr<FJsonObject>* Cite = nullptr;
		if (O->TryGetObjectField(TEXT("cite"), Cite))
		{
			for (const auto& Pair : (*Cite)->Values) R.Cite.Add(FString(*Pair.Key), Pair.Value->AsString());
		}
		return R;
	}

	FOsdsRaceEvent ParseEvent(const TSharedPtr<FJsonObject>& O)
	{
		FOsdsRaceEvent E;
		O->TryGetStringField(TEXT("series"), E.Series);
		O->TryGetStringField(TEXT("event"), E.Name);
		O->TryGetStringField(TEXT("source"), E.Source);
		O->TryGetStringField(TEXT("stage_source"), E.StageSource);
		O->TryGetNumberField(TEXT("year"), E.Year);
		O->TryGetNumberField(TEXT("laps"), E.Laps);
		O->TryGetNumberField(TEXT("miles"), E.Miles);
		O->TryGetNumberField(TEXT("km"), E.Km);
		O->TryGetNumberField(TEXT("hours"), E.Hours);
		O->TryGetBoolField(TEXT("last_held"), E.bLastHeld);
		for (const double S : Numbers(O, TEXT("stage_ends"))) E.StageEnds.Add(FMath::RoundToInt32(S));
		return E;
	}

	/** The first race of a series at the track: a current one before a last-held one. */
	const FOsdsRaceEvent* FirstOf(const TArray<FOsdsRaceEvent>& Events, const FString& Series)
	{
		if (Series.IsEmpty()) return nullptr;
		for (const bool bLast : { false, true })
		{
			for (const FOsdsRaceEvent& E : Events)
			{
				if (E.Series == Series && E.bLastHeld == bLast && (E.Laps > 0 || E.Hours > 0.0)) return &E;
			}
		}
		return nullptr;
	}

	FString Described(const FOsdsRaceEvent& E)
	{
		return E.Name;
	}
}

const TCHAR* OsdsRaceSeries::ClassKey(EOsdsRaceCarClass Class)
{
	switch (Class)
	{
	case EOsdsRaceCarClass::StockCar: return TEXT("stockcar");
	case EOsdsRaceCarClass::OvalOpenWheel: return TEXT("ovalopenwheel");
	case EOsdsRaceCarClass::Formula: return TEXT("formula");
	case EOsdsRaceCarClass::SportsCar: return TEXT("sportscar");
	default: return TEXT("road");
	}
}

bool OsdsRaceSeries::Parse(const FString& SeriesJson, const FString& EventsJson, FString* OutError)
{
	auto Fail = [OutError](const FString& Why) { if (OutError) *OutError = Why; return false; };
	TSharedPtr<FJsonObject> S, E;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(SeriesJson), S) || !S.IsValid()) return Fail(TEXT("series.json does not parse"));
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(EventsJson), E) || !E.IsValid()) return Fail(TEXT("events.json does not parse"));
	FLoaded L;
	const TSharedPtr<FJsonObject>* Series = nullptr;
	if (!S->TryGetObjectField(TEXT("series"), Series)) return Fail(TEXT("series.json has no series"));
	for (const auto& Pair : (*Series)->Values)
	{
		if (Pair.Value->Type == EJson::Object) L.Series.Add(FString(*Pair.Key), ParseRules(FString(*Pair.Key), Pair.Value->AsObject()));
	}
	const TSharedPtr<FJsonObject>* Classes = nullptr;
	if (S->TryGetObjectField(TEXT("classes"), Classes)) for (const auto& Pair : (*Classes)->Values) L.Classes.Add(FString(*Pair.Key), Pair.Value->AsString());
	for (const double P : Numbers(S, TEXT("length_presets_percent"))) L.Presets.Add(FMath::RoundToInt32(P));
	S->TryGetNumberField(TEXT("default_preset_percent"), L.DefaultPreset);
	const TArray<TSharedPtr<FJsonValue>>* Ref = nullptr;
	if (S->TryGetArrayField(TEXT("reference_order"), Ref)) for (const TSharedPtr<FJsonValue>& V : *Ref) L.RefOrder.Add(V->AsString());
	const TSharedPtr<FJsonObject>* Tracks = nullptr;
	if (!E->TryGetObjectField(TEXT("tracks"), Tracks)) return Fail(TEXT("events.json has no tracks"));
	for (const auto& Pair : (*Tracks)->Values)
	{
		TArray<FOsdsRaceEvent>& List = L.Events.Add(FString(*Pair.Key));
		for (const TSharedPtr<FJsonValue>& V : Pair.Value->AsArray()) if (V->Type == EJson::Object) List.Add(ParseEvent(V->AsObject()));
	}
	if (L.Series.IsEmpty() || L.Presets.IsEmpty()) return Fail(TEXT("no series or no presets"));
	L.bLoaded = true;
	Data() = MoveTemp(L);
	return true;
}

bool OsdsRaceSeries::EnsureLoaded()
{
	if (Data().bLoaded) return true;
	static bool bTried = false;
	if (bTried) return false;
	bTried = true;
	const FString Dir = FPaths::Combine(OsdsTileData::RepositoryRoot(), TEXT("data"), TEXT("racing"));
	FString SeriesJson, EventsJson, Error;
	if (!FFileHelper::LoadFileToString(SeriesJson, *FPaths::Combine(Dir, TEXT("series.json"))) || !FFileHelper::LoadFileToString(EventsJson, *FPaths::Combine(Dir, TEXT("events.json")))
		|| !Parse(SeriesJson, EventsJson, &Error))
	{
		UE_LOG(LogTemp, Warning, TEXT("OSDS race series not loaded from %s: %s"), *Dir, *Error);
		return false;
	}
	return true;
}

const FOsdsSeriesRules& OsdsRaceSeries::RulesFor(EOsdsRaceCarClass Class)
{
	EnsureLoaded();
	static const FOsdsSeriesRules None;
	const FString* Id = Data().Classes.Find(ClassKey(Class));
	const FOsdsSeriesRules* R = Id ? Data().Series.Find(*Id) : nullptr;
	if (!R) R = Data().Series.Find(TEXT("club"));
	return R ? *R : None;
}

const FOsdsSeriesRules* OsdsRaceSeries::Find(const FString& SeriesId)
{
	EnsureLoaded();
	return Data().Series.Find(SeriesId);
}

const TArray<FOsdsRaceEvent>& OsdsRaceSeries::EventsAt(const FString& TrackId)
{
	EnsureLoaded();
	static const TArray<FOsdsRaceEvent> None;
	const TArray<FOsdsRaceEvent>* E = Data().Events.Find(TrackId);
	return E ? *E : None;
}

TArray<int32> OsdsRaceSeries::Presets()
{
	EnsureLoaded();
	return Data().Presets.IsEmpty() ? TArray<int32>{ 5, 10, 25, 50, 100 } : Data().Presets;
}

int32 OsdsRaceSeries::DefaultPreset()
{
	EnsureLoaded();
	return Data().DefaultPreset;
}

const TArray<FString>& OsdsRaceSeries::ReferenceOrder()
{
	EnsureLoaded();
	return Data().RefOrder;
}

FString OsdsRaceSeries::ShownLength(const FOsdsRaceLength& Length)
{
	if (Length.Share <= 0.0) return FString::Printf(TEXT("Your own %d %s"), Length.Laps, Length.Laps == 1 ? TEXT("lap") : TEXT("laps"));
	FString Full;
	if (Length.IsTimed())
	{
		const int32 Minutes = FMath::RoundToInt32(Length.FullHours * 60.0);
		if (Minutes >= 60) Full = FString::Printf(TEXT("%d %s"), Minutes / 60, Minutes / 60 == 1 ? TEXT("hour") : TEXT("hours"));
		if (Minutes % 60 != 0) Full += FString::Printf(TEXT("%s%d minutes"), Full.IsEmpty() ? TEXT("") : TEXT(" "), Minutes % 60);
	}
	else
	{
		Full = FString::Printf(TEXT("%d %s"), Length.FullLaps, Length.FullLaps == 1 ? TEXT("lap") : TEXT("laps"));
	}
	const int32 Percent = FMath::RoundToInt32(100.0 * Length.Share);
	return Percent >= 100 ? FString::Printf(TEXT("The full %s"), *Full) : FString::Printf(TEXT("%d%% of the full %s"), Percent, *Full);
}

FString OsdsRaceSeries::MenuNote(const FOsdsSeriesRules& Rules, const FOsdsRaceLength& Length)
{
	const FString Stages = FString::JoinBy(Length.StageEnds, TEXT(" and "), [](int32 S) { return FString::FromInt(S); });
	// The race's own name when it has one here ("Flapjack 200"): only for a share of that race, not for one's own laps.
	const FString Race = Length.bOwnEvent && Length.Share > 0.0 ? Length.EventName + TEXT(": ") : FString();
	return FString::Printf(TEXT("%s rules. %s%s%s. Choose it to change it."), *Rules.Short, *Race, *ShownLength(Length),
		Length.StageEnds.Num() == 0 ? TEXT("") : *FString::Printf(TEXT(", %s %s"), Length.StageEnds.Num() == 1 ? TEXT("a stage ends on lap") : TEXT("stages end on laps"), *Stages));
}

int32 OsdsRaceSeries::FiaLaps(double DistanceKm, double LapKm)
{
	if (LapKm <= 0.0) return 1;
	// "The least number of complete laps which exceed" the distance.
	return FMath::Max(FMath::FloorToInt32(DistanceKm / LapKm + 1.0e-9) + 1, 1);
}

TArray<int32> OsdsRaceSeries::ScaleStages(const TArray<int32>& FullEnds, int32 FullLaps, int32 Laps)
{
	TArray<int32> Out;
	if (FullLaps <= 0 || Laps < 3) return Out;
	int32 Last = 0;
	for (const int32 E : FullEnds)
	{
		const int32 S = FMath::RoundToInt32(double(E) * Laps / FullLaps);
		const int32 At = FMath::Max(S, Last + 1);
		if (At >= Laps) break;
		Out.Add(At);
		Last = At;
	}
	return Out;
}

int32 OsdsRaceSeries::ScaledMergeLaps(int32 MergeLaps, double Share)
{
	if (MergeLaps <= 0) return 0;
	return FMath::Max(FMath::RoundToInt32(MergeLaps * (Share > 0.0 ? Share : 1.0)), 1);
}

double OsdsRaceSeries::EffectiveShare(const FOsdsRaceLength& Length)
{
	if (Length.Share > 0.0) return FMath::Min(Length.Share, 1.0);
	return Length.FullLaps > 0 ? FMath::Clamp(double(Length.Laps) / Length.FullLaps, 0.0, 1.0) : 1.0;
}

FOsdsRaceLength OsdsRaceSeries::Length(const FOsdsSeriesRules& Rules, const TArray<FOsdsRaceEvent>& Events, const TArray<FString>& RefOrder, bool bOval,
	double LapKm, int32 Percent, int32 CustomLaps)
{
	FOsdsRaceLength Out;
	Out.Share = Percent > 0 ? FMath::Clamp(Percent, 1, 100) / 100.0 : 0.0;
	const double Share = Out.Share > 0.0 ? Out.Share : 1.0;
	const double LapMi = LapKm / 1.609344;

	// The real race: the series' own here, else the track's top race (series.json reference_order).
	const FOsdsRaceEvent* Own = FirstOf(Events, Rules.EventSeries);
	const FOsdsRaceEvent* Ref = Own;
	for (int32 i = 0; !Ref && i < RefOrder.Num(); ++i) Ref = FirstOf(Events, RefOrder[i]);

	if (Rules.Distance == EOsdsDistanceRule::Fia305)
	{
		// The formula rules (B2.5.2): whole laps past 305 km, and past the same share of it.
		Out.FullLaps = FiaLaps(Rules.FiaDistanceKm, LapKm);
		Out.Laps = FiaLaps(Rules.FiaDistanceKm * Share, LapKm);
		Out.EventName = Own ? Described(*Own) : FString::Printf(TEXT("%.0f km"), Rules.FiaDistanceKm);
		Out.Source = Rules.Cite.FindRef(TEXT("distance"));
		Out.Why = FString::Printf(TEXT("the least whole laps past %.0f km"), Rules.FiaDistanceKm * Share);
	}
	else if ((Rules.Distance == EOsdsDistanceRule::EventTime && (!Own || Own->IsTimed())) || (Rules.Distance == EOsdsDistanceRule::Reference && Ref && Ref->IsTimed()))
	{
		const FOsdsRaceEvent* E = Rules.Distance == EOsdsDistanceRule::EventTime ? Own : Ref;
		Out.FullHours = E ? E->Hours : Rules.FallbackHours;
		Out.TimeLimitS = Out.FullHours * 3600.0 * Share;
		Out.EventName = E ? Described(*E) : FString::Printf(TEXT("%.2f h"), Out.FullHours);
		Out.Source = E ? E->Source : Rules.Cite.FindRef(TEXT("fallback_hours"));
		Out.Why = E ? (E == Own ? FString(TEXT("the series' race here")) : FString(TEXT("(estimate) the track's top race"))) : FString(TEXT("(estimate) the series' usual length"));
	}
	else
	{
		const FOsdsRaceEvent* E = Rules.Distance == EOsdsDistanceRule::Reference ? Ref : Own;
		if (!E || E->Laps <= 0)
		{
			// No race of the series here: the track's top race in laps, else the series' usual miles.
			E = Ref && Ref->Laps > 0 ? Ref : nullptr;
		}
		if (E)
		{
			Out.FullLaps = E->Laps;
			Out.EventName = Described(*E);
			Out.Source = E->Source;
			Out.Why = E == Own ? FString(TEXT("the series' race here")) : FString(TEXT("(estimate) no race of this series here: the track's top race"));
		}
		else
		{
			const double Miles = Rules.FallbackMiles > 0.0 ? Rules.FallbackMiles : 200.0;
			Out.FullLaps = LapMi > 0.0 ? FMath::Max(FMath::RoundToInt32(Miles / LapMi), 1) : 100;
			Out.EventName = FString::Printf(TEXT("%.0f miles"), Miles);
			Out.Source = Rules.Cite.FindRef(TEXT("fallback_miles"));
			Out.Why = TEXT("(estimate) the series' usual distance");
		}
		Out.Laps = FMath::Max(FMath::RoundToInt32(Out.FullLaps * Share), 1);
		if (E) Out.EventYear = E->Year;
		// Stages: the real race's, or the series' usual split (estimate).
		if (Rules.bStages)
		{
			if (E && E == Own && E->StageEnds.Num() > 0)
			{
				Out.FullStageEnds = E->StageEnds;
			}
			else
			{
				Out.bStageEstimate = true;
				for (const double S : bOval ? Rules.FallbackStageSharesOval : Rules.FallbackStageSharesRoad) Out.FullStageEnds.Add(FMath::RoundToInt32(S * Out.FullLaps));
			}
		}
	}
	Out.bOwnEvent = Own && Out.EventName == Own->Name;
	if (Percent <= 0)
	{
		// The driver's own lap count: a laps race whatever the series (stages in proportion).
		Out.Laps = FMath::Clamp(CustomLaps, 1, 1000);
		Out.TimeLimitS = 0.0;
		Out.Why = TEXT("laps chosen by the driver");
	}
	if (Rules.bStages && Out.FullLaps > 0) Out.StageEnds = ScaleStages(Out.FullStageEnds, Out.FullLaps, Out.Laps);
	return Out;
}
