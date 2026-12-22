#include "World/OsdsTransitions.h"

#include "Dom/JsonObject.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsTransitions, Log, All);

namespace
{
	const TCHAR* const Ids[static_cast<int32>(EOsdsTransition::Count)] = {
		TEXT("city_kerb_gutter"), TEXT("suburban_edge"), TEXT("rural_shoulder_ditch"), TEXT("highway_shoulder"),
		TEXT("gravel_road"), TEXT("driveway"), TEXT("wall_base"), TEXT("track_runoff") };

	/** {value, source}: the value, or false when it is not there. */
	bool Num(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, double& Out)
	{
		const TSharedPtr<FJsonObject>* Leaf = nullptr;
		if (!Object.IsValid() || !Object->TryGetObjectField(Field, Leaf)) return false;
		return (*Leaf)->TryGetNumberField(TEXT("value"), Out);
	}

	/** The built-in row used only when the file cannot be read (or with -OsdsNoTransitions): the rural row as the tile build
	 *  used to hard-code it (AASHTO Roadside Design Guide / FHWA typical sections as cited there; the blend numbers are (estimate)). */
	FOsdsTransition Fallback(EOsdsTransition Setting)
	{
		FOsdsTransition T;
		T.Id = Ids[static_cast<int32>(Setting)];
		T.EdgeWidthM = 1.2; T.EdgeDropM = 0.05;
		T.ForeslopeRun = 4.0; T.DitchDepthM = 0.45; T.DitchBottomM = 0.6; T.BackslopeRun = 1.5; T.FillSlopeRun = 2.0; T.ReachM = 20.0;
		T.BlendWidthM = 1.0; T.RaggednessM = 0.3; T.FadeM = 1.0;
		T.Spill = { { TEXT("surface:gravel"), 1.0, 1.0 } };
		return T;
	}

	struct FTable
	{
		TArray<FOsdsTransition> Rows;
		FTable()
		{
			const FString Path = FPaths::Combine(FPaths::ProjectDir(), TEXT("data"), TEXT("knowledge"), TEXT("transitions.json"));
			FString Text, Error;
			if (FParse::Param(FCommandLine::Get(), TEXT("OsdsNoTransitions")))
			{
				// A/B against the old hard-coded profile: every setting is the rural row as it was.
				for (int32 i = 0; i < static_cast<int32>(EOsdsTransition::Count); ++i) Rows.Add(Fallback(static_cast<EOsdsTransition>(i)));
				return;
			}
			if (!FFileHelper::LoadFileToString(Text, *Path))
			{
				Error = FString::Printf(TEXT("cannot read %s"), *Path);
			}
			else if (!OsdsTransitions::Parse(Text, Rows, Error))
			{
				Rows.Reset();
			}
			if (Rows.Num() != static_cast<int32>(EOsdsTransition::Count))
			{
				UE_LOG(LogOsdsTransitions, Error, TEXT("Transitions table not usable (%s): using the built-in rural row for every setting"), *Error);
				Rows.Reset();
				for (int32 i = 0; i < static_cast<int32>(EOsdsTransition::Count); ++i) Rows.Add(Fallback(static_cast<EOsdsTransition>(i)));
			}
		}
	};
}

FLinearColor FOsdsTransition::SpillRgb() const
{
	FLinearColor C(0.f, 0.f, 0.f, 1.f);
	for (const FOsdsTransitionSpill& S : Spill)
	{
		if (S.Material.Contains(TEXT("gravel"))) C.R += static_cast<float>(S.Weight);
		else if (S.Material.Contains(TEXT("turf")) || S.Material.Contains(TEXT("grass")) || S.Material.Contains(TEXT("leaf"))) C.B += static_cast<float>(S.Weight);
		else C.G += static_cast<float>(S.Weight); // soil, sand, rock
	}
	return C;
}

double FOsdsTransition::SpillReachM() const
{
	double R = 0.0;
	for (const FOsdsTransitionSpill& S : Spill) R = FMath::Max(R, S.ReachM);
	return R;
}

bool FOsdsTransition::HasZeroWidth() const
{
	if (EdgeWidthM <= 0.0 || BlendWidthM <= 0.0 || RaggednessM <= 0.0 || FadeM <= 0.0 || Spill.Num() == 0) return true;
	for (const FOsdsTransitionSpill& S : Spill) if (S.ReachM <= 0.0) return true;
	return false;
}

bool OsdsTransitions::Parse(const FString& Json, TArray<FOsdsTransition>& Out, FString& OutError)
{
	Out.Reset();
	TSharedPtr<FJsonObject> Root;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Root) || !Root.IsValid())
	{
		OutError = TEXT("not JSON");
		return false;
	}
	const TSharedPtr<FJsonObject>* Rows = nullptr;
	if (!Root->TryGetObjectField(TEXT("transitions"), Rows))
	{
		OutError = TEXT("no transitions");
		return false;
	}
	for (int32 i = 0; i < static_cast<int32>(EOsdsTransition::Count); ++i)
	{
		const TSharedPtr<FJsonObject>* Row = nullptr;
		if (!(*Rows)->TryGetObjectField(Ids[i], Row))
		{
			OutError = FString::Printf(TEXT("missing %s"), Ids[i]);
			return false;
		}
		FOsdsTransition T;
		T.Id = Ids[i];
		(*Row)->TryGetStringField(TEXT("road_material"), T.RoadMaterial);
		(*Row)->TryGetStringArrayField(TEXT("ground_materials"), T.GroundMaterials);
		const TSharedPtr<FJsonObject>* Ground = nullptr;
		const TSharedPtr<FJsonObject>* Blend = nullptr;
		if (!(*Row)->TryGetObjectField(TEXT("ground"), Ground) || !(*Row)->TryGetObjectField(TEXT("blend"), Blend))
		{
			OutError = FString::Printf(TEXT("%s has no ground or blend"), Ids[i]);
			return false;
		}
		const bool bOk = Num(*Ground, TEXT("edge_width_m"), T.EdgeWidthM) && Num(*Ground, TEXT("edge_drop_m"), T.EdgeDropM)
			&& Num(*Ground, TEXT("kerb_reveal_m"), T.KerbRevealM) && Num(*Ground, TEXT("foreslope_run"), T.ForeslopeRun)
			&& Num(*Ground, TEXT("ditch_depth_m"), T.DitchDepthM) && Num(*Ground, TEXT("ditch_bottom_m"), T.DitchBottomM)
			&& Num(*Ground, TEXT("backslope_run"), T.BackslopeRun) && Num(*Ground, TEXT("fill_slope_run"), T.FillSlopeRun)
			&& Num(*Ground, TEXT("reach_m"), T.ReachM)
			&& Num(*Blend, TEXT("width_m"), T.BlendWidthM) && Num(*Blend, TEXT("raggedness_m"), T.RaggednessM) && Num(*Blend, TEXT("fade_m"), T.FadeM);
		if (!bOk)
		{
			OutError = FString::Printf(TEXT("%s is missing a number"), Ids[i]);
			return false;
		}
		const TArray<TSharedPtr<FJsonValue>>* Spill = nullptr;
		if ((*Blend)->TryGetArrayField(TEXT("spill"), Spill))
		{
			for (const TSharedPtr<FJsonValue>& V : *Spill)
			{
				const TSharedPtr<FJsonObject> S = V->AsObject();
				FOsdsTransitionSpill Item;
				if (!S.IsValid() || !S->TryGetStringField(TEXT("material"), Item.Material) || !Num(S, TEXT("weight"), Item.Weight) || !Num(S, TEXT("reach_m"), Item.ReachM))
				{
					OutError = FString::Printf(TEXT("%s has a bad spill"), Ids[i]);
					return false;
				}
				T.Spill.Add(Item);
			}
		}
		Out.Add(T);
	}
	return true;
}

bool OsdsTransitions::ParsePavedJoins(const FString& Json, FOsdsPavedJoins& Out, FString& OutError)
{
	TSharedPtr<FJsonObject> Root;
	const TSharedPtr<FJsonObject>* Joins = nullptr;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Root) || !Root.IsValid() || !Root->TryGetObjectField(TEXT("paved_joins"), Joins))
	{
		OutError = TEXT("no paved_joins");
		return false;
	}
	FOsdsPavedJoins Read;
	struct FField { const TCHAR* Name; double* Value; };
	const FField Fields[] = {
		{ TEXT("max_step_m"), &Read.MaxStepM }, { TEXT("max_apron_step_m"), &Read.MaxApronStepM }, { TEXT("max_rollover_pct"), &Read.MaxRolloverPct },
		{ TEXT("max_crease_deg"), &Read.MaxCreaseDeg }, { TEXT("yield_under_m"), &Read.YieldUnderM }, { TEXT("apron_round_m"), &Read.ApronRoundM },
		{ TEXT("apron_hold_m"), &Read.ApronHoldM }, { TEXT("venue_clear_m"), &Read.VenueClearM } };
	for (const FField& Field : Fields)
	{
		if (Num(*Joins, Field.Name, *Field.Value) && *Field.Value > 0.0) continue;
		OutError = FString::Printf(TEXT("paved_joins.%s is missing or not above zero"), Field.Name);
		return false;
	}
	Out = Read;
	return true;
}

const FOsdsPavedJoins& OsdsTransitions::PavedJoins()
{
	static const FOsdsPavedJoins Joins = []()
	{
		FOsdsPavedJoins Out;
		FString Text, Error;
		const FString Path = FPaths::Combine(FPaths::ProjectDir(), TEXT("data"), TEXT("knowledge"), TEXT("transitions.json"));
		if (!FFileHelper::LoadFileToString(Text, *Path)) Error = FString::Printf(TEXT("cannot read %s"), *Path);
		else ParsePavedJoins(Text, Out, Error);
		if (!Error.IsEmpty()) UE_LOG(LogOsdsTransitions, Error, TEXT("Paved joins not usable (%s): using the built-in numbers"), *Error);
		return Out;
	}();
	return Joins;
}

const FOsdsTransition& OsdsTransitions::Get(EOsdsTransition Setting)
{
	static const FTable Table;
	return Table.Rows[static_cast<int32>(Setting)];
}

const TCHAR* OsdsTransitions::IdOf(EOsdsTransition Setting)
{
	return Ids[static_cast<int32>(Setting)];
}

const FOsdsTransition* OsdsTransitions::Find(const TArray<FOsdsTransition>& Rows, EOsdsTransition Setting)
{
	return Rows.IsValidIndex(static_cast<int32>(Setting)) ? &Rows[static_cast<int32>(Setting)] : nullptr;
}

EOsdsTransition OsdsTransitions::For(EOsdsRoadEdge Edge, const FOsdsRibbon& Ribbon)
{
	if (Edge == EOsdsRoadEdge::Kerb) return EOsdsTransition::CityKerbGutter;
	// A circuit (class "raceway"; OSM's "track" is a farm track, below) has level run-off, not a ditch.
	if (Ribbon.bTrack) return EOsdsTransition::TrackRunoff;
	if (Ribbon.bUnpaved || Ribbon.Class.StartsWith(TEXT("track"))) return EOsdsTransition::GravelRoad;
	if (Ribbon.bService) return EOsdsTransition::Driveway;
	if (Edge == EOsdsRoadEdge::Town) return EOsdsTransition::SuburbanEdge;
	if (Ribbon.Class.StartsWith(TEXT("motorway")) || Ribbon.Class.StartsWith(TEXT("trunk"))) return EOsdsTransition::HighwayShoulder;
	return EOsdsTransition::RuralShoulderDitch;
}
