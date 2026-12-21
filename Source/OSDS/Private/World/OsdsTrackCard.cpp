// Copyright OSDS contributors. All Rights Reserved.

#include "OsdsTrackCard.h"

#include "Dom/JsonObject.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OsdsTileData.h"

static TAutoConsoleVariable<int32> CVarTrackCard(
	TEXT("osds.Track.Card"), 1,
	TEXT("New tiles at a race track read its card (mapped stands, garages, walls, gravel, parking): 0 off (the rules only), 1 on."), ECVF_Default);

const TArray<FOsdsCardFeature>& FOsdsTrackCard::Of(const TCHAR* Kind) const
{
	static const TArray<FOsdsCardFeature> None;
	const TArray<FOsdsCardFeature>* Found = Features.Find(Kind);
	return Found ? *Found : None;
}

FString OsdsTrackCards::Path(const FString& TrackId)
{
	return FPaths::Combine(OsdsTileData::RepositoryRoot(), TEXT("data"), TEXT("tracks"), TEXT("cards"), TrackId + TEXT(".json"));
}

TSharedPtr<const FOsdsTrackCard, ESPMode::ThreadSafe> OsdsTrackCards::Parse(const FString& Json)
{
	TSharedPtr<FJsonObject> Root;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Root) || !Root.IsValid()) return nullptr;
	TSharedPtr<FOsdsTrackCard, ESPMode::ThreadSafe> Card = MakeShared<FOsdsTrackCard, ESPMode::ThreadSafe>();
	if (!Root->TryGetStringField(TEXT("id"), Card->Id)) return nullptr;
	auto Points = [](const TArray<TSharedPtr<FJsonValue>>& In, TArray<FVector2d>& Out)
	{
		Out.Reserve(In.Num());
		for (const TSharedPtr<FJsonValue>& V : In)
		{
			const TArray<TSharedPtr<FJsonValue>>* LL = nullptr;
			if (V.IsValid() && V->TryGetArray(LL) && LL->Num() == 2) Out.Add(FVector2d((*LL)[1]->AsNumber(), (*LL)[0]->AsNumber()));
		}
	};
	const TArray<TSharedPtr<FJsonValue>>* Course = nullptr;
	if (Root->TryGetArrayField(TEXT("course"), Course)) Points(*Course, Card->CourseLonLat);
	const TSharedPtr<FJsonObject>* Facts = nullptr;
	const TSharedPtr<FJsonObject>* Barriers = nullptr;
	if (Root->TryGetObjectField(TEXT("facts"), Facts) && (*Facts)->TryGetObjectField(TEXT("barriers"), Barriers))
	{
		(*Barriers)->TryGetNumberField(TEXT("beside_course"), Card->BarriersBeside);
	}
	const TSharedPtr<FJsonObject>* Kinds = nullptr;
	if (!Root->TryGetObjectField(TEXT("features"), Kinds)) return Card;
	for (const auto& Kind : (*Kinds)->Values)
	{
		const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
		if (!Kind.Value.IsValid() || !Kind.Value->TryGetArray(Rows)) continue;
		TArray<FOsdsCardFeature>& Out = Card->Features.Add(FString(Kind.Key));
		for (const TSharedPtr<FJsonValue>& Row : *Rows)
		{
			const TSharedPtr<FJsonObject>* O = nullptr;
			const TArray<TSharedPtr<FJsonValue>>* G = nullptr;
			if (!Row.IsValid() || !Row->TryGetObject(O) || !(*O)->TryGetArrayField(TEXT("g"), G)) continue;
			FOsdsCardFeature F;
			FString Shape, Text;
			(*O)->TryGetStringField(TEXT("id"), F.Id);
			(*O)->TryGetStringField(TEXT("shape"), Shape);
			F.Shape = Shape == TEXT("line") ? FOsdsCardFeature::EShape::Line : Shape == TEXT("point") ? FOsdsCardFeature::EShape::Point : FOsdsCardFeature::EShape::Area;
			(*O)->TryGetStringField(TEXT("use"), F.Use);
			(*O)->TryGetStringField(TEXT("barrier"), F.Barrier);
			(*O)->TryGetStringField(TEXT("building"), F.Building);
			(*O)->TryGetStringField(TEXT("surface"), F.Surface);
			// OpenStreetMap writes heights as text, in metres unless a unit follows.
			if ((*O)->TryGetStringField(TEXT("height"), Text)) F.HeightM = FCString::Atod(*Text) * (Text.Contains(TEXT("ft")) || Text.Contains(TEXT("'")) ? 0.3048 : 1.0);
			if ((*O)->TryGetStringField(TEXT("building:levels"), Text)) F.Levels = FCString::Atoi(*Text);
			Points(*G, F.LonLat);
			if (F.Shape == FOsdsCardFeature::EShape::Area && F.LonLat.Num() > 1 && F.LonLat[0].Equals(F.LonLat.Last(), 1e-9)) F.LonLat.Pop();
			if (F.LonLat.IsEmpty() || (F.Shape == FOsdsCardFeature::EShape::Area && F.LonLat.Num() < 3)) continue;
			F.Box = FBox2d(F.LonLat);
			Out.Add(MoveTemp(F));
		}
	}
	return Card;
}

TSharedPtr<const FOsdsTrackCard, ESPMode::ThreadSafe> OsdsTrackCards::Find(const FString& TrackId)
{
	if (CVarTrackCard.GetValueOnAnyThread() == 0) return nullptr;
	static FCriticalSection Lock;
	static TMap<FString, TSharedPtr<const FOsdsTrackCard, ESPMode::ThreadSafe>> Cards;
	FScopeLock Scope(&Lock);
	if (const TSharedPtr<const FOsdsTrackCard, ESPMode::ThreadSafe>* Known = Cards.Find(TrackId)) return *Known;
	FString Json;
	TSharedPtr<const FOsdsTrackCard, ESPMode::ThreadSafe> Card;
	if (FFileHelper::LoadFileToString(Json, *Path(TrackId))) Card = Parse(Json);
	Cards.Add(TrackId, Card);
	return Card;
}
