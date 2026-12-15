// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsTrip.h"

#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

double FOsdsTrip::DistanceM(double LonA, double LatA, double LonB, double LatB)
{
	const double MidLat = FMath::DegreesToRadians(0.5 * (LatA + LatB));
	return FVector2d((LonB - LonA) * 111320.0 * FMath::Cos(MidLat), (LatB - LatA) * 110574.0).Size();
}

TArray<FOsdsRouteStop> FOsdsTrip::ParseTowns(const FString& Json)
{
	TArray<FOsdsRouteStop> Out;
	TArray<TSharedPtr<FJsonValue>> List;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
	if (!FJsonSerializer::Deserialize(Reader, List)) return Out;
	for (const TSharedPtr<FJsonValue>& V : List)
	{
		const TSharedPtr<FJsonObject>* O = nullptr;
		FOsdsRouteStop S;
		if (V.IsValid() && V->TryGetObject(O) && (*O)->TryGetStringField(TEXT("title"), S.Title) && !S.Title.IsEmpty()
			&& (*O)->TryGetNumberField(TEXT("lon"), S.Lon) && (*O)->TryGetNumberField(TEXT("lat"), S.Lat)
			&& FMath::Abs(S.Lat) <= 82.0 && FMath::Abs(S.Lon) <= 180.0) Out.Add(S);
	}
	return Out;
}

TArray<FOsdsRouteStop> FOsdsTrip::Shortlist(const TArray<FOsdsRouteStop>& Towns, double Lon, double Lat, FRandomStream& Rng, int32 Count)
{
	// The road is longer than the straight line, about 1.2 to 1.4 times in the US (estimate), so 12 km
	// straight is about 15 km by road. The router reads a limited box of map round one leg (helper/route.mjs
	// MAX_TILES: 12 by 12 zoom-14 tiles), so a town past 11 tile widths either way may not be reached:
	// 24 km in Miami, 18 km in Seattle.
	constexpr double MinStraightM = 12000.0;
	const double MaxAxisM = 11.0 * (40075016.686 / 16384.0) * FMath::Cos(FMath::DegreesToRadians(Lat));
	TArray<FOsdsRouteStop> Out;
	for (const FOsdsRouteStop& T : Towns)
	{
		const double EastM = DistanceM(Lon, Lat, T.Lon, Lat), NorthM = DistanceM(Lon, Lat, Lon, T.Lat);
		if (DistanceM(Lon, Lat, T.Lon, T.Lat) >= MinStraightM && EastM <= MaxAxisM && NorthM <= MaxAxisM) Out.Add(T);
	}
	for (int32 i = 0; i + 1 < Out.Num(); ++i) Out.Swap(i, Rng.RandRange(i, Out.Num() - 1));
	if (Out.Num() > Count) Out.SetNum(Count);
	return Out;
}

void FOsdsTrip::Begin(const FOsdsRouteStop& InFrom, const FOsdsRouteStop& InTo)
{
	From = InFrom;
	To = InTo;
	Distance = 0.0;
	Time = 0.0;
	bOn = true;
}

bool FOsdsTrip::Update(double Lon, double Lat, double DrivenM, double DeltaS)
{
	if (!bOn) return false;
	if (DrivenM > 0.0) Distance += DrivenM;
	if (DeltaS > 0.0) Time += DeltaS;
	if (DistanceM(Lon, Lat, To.Lon, To.Lat) > FinishM) return false;
	bOn = false;
	return true;
}
