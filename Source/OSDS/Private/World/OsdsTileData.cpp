// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsTileData.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OsdsGeo.h"

namespace
{
	TAutoConsoleVariable<int32> CVarUrbanArea(TEXT("osds.World.UrbanArea"), 1,
		TEXT("1: a road without a kerb inside a town (a city park, a lakefront) gets no hay, field stones, wild verge or country signs. 0: judged by the tile's own buildings only, as before. Tiles built after the change."));

	TAutoConsoleVariable<int32> CVarRampMouths(TEXT("osds.World.RampMouths"), 1,
		TEXT("1: the ground at an underground garage's ramp between the halves of a street is level with them. 0: the elevation model's open pit. Tiles read after the change."));

	bool ReadPoint(const TSharedPtr<FJsonValue>& Value, FVector2d& Out)
	{
		const TArray<TSharedPtr<FJsonValue>>* Pair = nullptr;
		if (!Value.IsValid() || !Value->TryGetArray(Pair) || Pair->Num() < 2)
		{
			return false;
		}
		double X = 0.0, Y = 0.0;
		if (!(*Pair)[0]->TryGetNumber(X) || !(*Pair)[1]->TryGetNumber(Y) || !FMath::IsFinite(X) || !FMath::IsFinite(Y))
		{
			return false;
		}
		Out = FVector2d(X, Y);
		return true;
	}

	bool ReadLine(const TSharedPtr<FJsonValue>& Value, TArray<FVector2d>& Out)
	{
		const TArray<TSharedPtr<FJsonValue>>* Points = nullptr;
		if (!Value.IsValid() || !Value->TryGetArray(Points))
		{
			return false;
		}
		Out.Reset(Points->Num());
		for (const TSharedPtr<FJsonValue>& P : *Points)
		{
			FVector2d Point;
			if (!ReadPoint(P, Point))
			{
				return false;
			}
			Out.Add(Point);
		}
		return true;
	}

	FString StringAt(const TArray<TSharedPtr<FJsonValue>>& Row, int32 Index)
	{
		FString S;
		if (Row.IsValidIndex(Index) && Row[Index].IsValid())
		{
			Row[Index]->TryGetString(S);
		}
		return S;
	}

	double NumberAt(const TArray<TSharedPtr<FJsonValue>>& Row, int32 Index, double Default)
	{
		double N = Default;
		if (Row.IsValidIndex(Index) && Row[Index].IsValid() && Row[Index]->TryGetNumber(N) && FMath::IsFinite(N))
		{
			return N;
		}
		return Default;
	}

	/** The first vertex of a footprint nested [[[x,y],...]] (or deeper). */
	bool FirstVertex(const TSharedPtr<FJsonValue>& Value, FVector2d& Out, int32 Depth = 0)
	{
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		if (!Value.IsValid() || !Value->TryGetArray(Arr) || Arr->Num() == 0 || Depth > 4)
		{
			return false;
		}
		double X = 0.0;
		if ((*Arr)[0]->TryGetNumber(X))
		{
			return ReadPoint(Value, Out);
		}
		return FirstVertex((*Arr)[0], Out, Depth + 1);
	}

	/** The outer ring of a footprint [[[x,y],...]] (polygon of rings). */
	bool OuterRing(const TSharedPtr<FJsonValue>& Value, TArray<FVector2d>& Out)
	{
		const TArray<TSharedPtr<FJsonValue>>* Rings = nullptr;
		if (!Value.IsValid() || !Value->TryGetArray(Rings) || Rings->Num() == 0)
		{
			return false;
		}
		const TArray<TSharedPtr<FJsonValue>>* First = nullptr;
		if (!(*Rings)[0]->TryGetArray(First) || First->Num() == 0)
		{
			return false;
		}
		double Probe = 0.0;
		if ((*First)[0]->TryGetNumber(Probe))
		{
			return ReadLine(Value, Out); // already a ring of points
		}
		return OuterRing((*Rings)[0], Out) || ReadLine((*Rings)[0], Out);
	}
}

double FOsdsTileData::HeightAtUnit(const FVector2d& Unit) const
{
	if (!IsValid())
	{
		return 0.0;
	}
	const double Gx = FMath::Clamp(Unit.X * Grid, 0.0, static_cast<double>(Grid));
	const double Gy = FMath::Clamp(Unit.Y * Grid, 0.0, static_cast<double>(Grid));
	const int32 X = FMath::Min(static_cast<int32>(Gx), Grid - 1);
	const int32 Y = FMath::Min(static_cast<int32>(Gy), Grid - 1);
	const int32 Stride = Grid + 1;
	const int32 I = Y * Stride + X;
	const double U = Gx - X;
	const double V = Gy - Y;
	const double H00 = Heights[I], H10 = Heights[I + 1], H01 = Heights[I + Stride], H11 = Heights[I + Stride + 1];
	if (bTriangleHeights)
	{
		// The NE-SW diagonal (WorldTile.base_height, helper road-grade.mjs fine grid).
		if (U + V <= 1.0)
		{
			return H00 + (H10 - H00) * U + (H01 - H00) * V;
		}
		return H11 + (H10 - H11) * (1.0 - V) + (H01 - H11) * (1.0 - U);
	}
	return FMath::Lerp(FMath::Lerp(H00, H10, U), FMath::Lerp(H01, H11, U), V);
}

namespace OsdsTileData
{
	bool Parse(const FString& JsonText, FOsdsTileData& Out, FString& OutError)
	{
		Out = FOsdsTileData();
		TSharedPtr<FJsonObject> Root;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonText);
		if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
		{
			OutError = FString::Printf(TEXT("tile: not a JSON object (%s)"), *Reader->GetErrorMessage());
			return false;
		}
		return ParseObject(Root, Out, OutError);
	}

	bool ParseObject(const TSharedPtr<FJsonObject>& Root, FOsdsTileData& Out, FString& OutError)
	{
		Out = FOsdsTileData();
		if (!Root.IsValid())
		{
			OutError = TEXT("tile: not a JSON object");
			return false;
		}
		const TArray<TSharedPtr<FJsonValue>>* Id = nullptr;
		if (Root->TryGetArrayField(TEXT("id"), Id) && Id->Num() == 2)
		{
			Out.Id = FIntPoint(static_cast<int32>((*Id)[0]->AsNumber()), static_cast<int32>((*Id)[1]->AsNumber()));
		}
		else
		{
			OutError = TEXT("tile.id: missing [x, y]");
			return false;
		}

		double GridNumber = 0.0;
		if (!Root->TryGetNumberField(TEXT("grid"), GridNumber))
		{
			GridNumber = 32.0; // the oldest documents had no grid field (WorldTile.grid_steps)
		}
		Out.Grid = static_cast<int32>(GridNumber);
		const TArray<TSharedPtr<FJsonValue>>* H = nullptr;
		if (Out.Grid <= 0 || Out.Grid > 1024 || !Root->TryGetArrayField(TEXT("h"), H) || H->Num() != (Out.Grid + 1) * (Out.Grid + 1))
		{
			OutError = FString::Printf(TEXT("tile.h: expected %d heights for grid %d"), (Out.Grid + 1) * (Out.Grid + 1), Out.Grid);
			return false;
		}
		Out.Heights.SetNumUninitialized(H->Num());
		for (int32 i = 0; i < H->Num(); ++i)
		{
			double V = 0.0;
			if (!(*H)[i]->TryGetNumber(V) || !FMath::IsFinite(V) || FMath::Abs(V) > 9000.0)
			{
				OutError = FString::Printf(TEXT("tile.h[%d]: not a height"), i);
				return false;
			}
			Out.Heights[i] = static_cast<float>(V);
		}

		const TSharedPtr<FJsonObject>* Grade = nullptr;
		if (Root->TryGetObjectField(TEXT("road_grade"), Grade))
		{
			double Version = 0.0;
			(*Grade)->TryGetNumberField(TEXT("version"), Version);
			Out.RoadGradeVersion = static_cast<int32>(Version);
			(*Grade)->TryGetStringField(TEXT("source"), Out.HeightSource);
			Out.bTriangleHeights = (*Grade)->HasField(TEXT("source"));
			Out.bPartial = (*Grade)->HasField(TEXT("elevation_fallback"));
		}

		const TArray<TSharedPtr<FJsonValue>>* Roads = nullptr;
		if (!Root->TryGetArrayField(TEXT("roads"), Roads))
		{
			OutError = TEXT("tile.roads: missing");
			return false;
		}
		TArray<int32> RoadOf; // each row of the reply in Out.Roads
		RoadOf.Init(INDEX_NONE, Roads->Num());
		for (int32 r = 0; r < Roads->Num(); ++r)
		{
			const TArray<TSharedPtr<FJsonValue>>* Row = nullptr;
			if (!(*Roads)[r]->TryGetArray(Row) || Row->Num() < 5)
			{
				OutError = FString::Printf(TEXT("tile.roads[%d]: expected [class, oneway, name, points, width, ...]"), r);
				return false;
			}
			FOsdsRoadRow Road;
			Road.Class = StringAt(*Row, 0);
			Road.OneWay = static_cast<int32>(NumberAt(*Row, 1, 0.0));
			Road.Name = StringAt(*Row, 2);
			if (!ReadLine((*Row)[3], Road.Points))
			{
				OutError = FString::Printf(TEXT("tile.roads[%d][3]: bad points"), r);
				return false;
			}
			Road.WidthM = NumberAt(*Row, 4, 8.0);
			Road.Surface = StringAt(*Row, 5);
			Road.bBridge = StringAt(*Row, 6) == TEXT("bridge");
			Road.Ref = StringAt(*Row, 7).TrimStartAndEnd();
			if (Road.Points.Num() >= 2 && Road.WidthM > 0.5)
			{
				RoadOf[r] = Out.Roads.Add(MoveTemp(Road));
			}
		}
		// Which roads the map puts over or under others (helper/crossings.mjs): [[row, level, freeway 0 or 1], ...].
		const TArray<TSharedPtr<FJsonValue>>* Levels = nullptr;
		if (Root->TryGetArrayField(TEXT("road_levels"), Levels))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Levels)
			{
				const TArray<TSharedPtr<FJsonValue>>* Entry = nullptr;
				if (!Value.IsValid() || !Value->TryGetArray(Entry) || Entry->Num() < 2) continue;
				const int32 At = static_cast<int32>(NumberAt(*Entry, 0, -1.0));
				if (!RoadOf.IsValidIndex(At) || RoadOf[At] == INDEX_NONE) continue;
				FOsdsRoadRow& Road = Out.Roads[RoadOf[At]];
				Road.Level = FMath::Clamp(static_cast<int32>(NumberAt(*Entry, 1, 0.0)), -5, 5); // OpenStreetMap's layer range
				Road.bFreeway = NumberAt(*Entry, 2, 0.0) > 0.5;
			}
		}
		// The map's lane counts (helper/lane-counts.mjs), where the helper has them:
		// roads: [[row, [[first segment, last segment, lanes, forward, backward, mph], ...]], ...].
		const TSharedPtr<FJsonObject>* LaneDoc = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* LaneRows = nullptr;
		if (Root->TryGetObjectField(TEXT("road_lanes"), LaneDoc) && (*LaneDoc)->TryGetArrayField(TEXT("roads"), LaneRows))
		{
			for (const TSharedPtr<FJsonValue>& Value : *LaneRows)
			{
				const TArray<TSharedPtr<FJsonValue>>* Entry = nullptr;
				const TArray<TSharedPtr<FJsonValue>>* Runs = nullptr;
				if (!Value.IsValid() || !Value->TryGetArray(Entry) || Entry->Num() < 2 || !(*Entry)[1]->TryGetArray(Runs)) continue;
				const int32 At = static_cast<int32>(NumberAt(*Entry, 0, -1.0));
				if (!RoadOf.IsValidIndex(At) || RoadOf[At] == INDEX_NONE) continue;
				FOsdsRoadRow& Road = Out.Roads[RoadOf[At]];
				// The count that holds over the most of the row: a turn bay's extra lane near a junction is not the street's.
				TMap<int32, double> Length;
				for (const TSharedPtr<FJsonValue>& RunValue : *Runs)
				{
					const TArray<TSharedPtr<FJsonValue>>* Run = nullptr;
					if (!RunValue.IsValid() || !RunValue->TryGetArray(Run)) continue;
					const int32 Count = static_cast<int32>(NumberAt(*Run, 2, 0.0));
					if (Count < 1 || Count > 12) continue;
					const int32 First = FMath::Max(static_cast<int32>(NumberAt(*Run, 0, 0.0)), 0);
					const int32 Final = FMath::Min(static_cast<int32>(NumberAt(*Run, 1, -1.0)), Road.Points.Num() - 2);
					for (int32 k = First; k <= Final; ++k) Length.FindOrAdd(Count) += FVector2d::Distance(Road.Points[k], Road.Points[k + 1]);
				}
				double Most = 0.0;
				for (const TPair<int32, double>& L : Length) if (L.Value > Most) { Most = L.Value; Road.Lanes = L.Key; }
			}
		}

		const TArray<TSharedPtr<FJsonValue>>* Bridges = nullptr;
		if (Root->TryGetArrayField(TEXT("bridges"), Bridges))
		{
			for (int32 r = 0; r < Bridges->Num(); ++r)
			{
				const TArray<TSharedPtr<FJsonValue>>* Row = nullptr;
				if (!(*Bridges)[r]->TryGetArray(Row) || Row->Num() < 5)
				{
					OutError = FString::Printf(TEXT("tile.bridges[%d]: expected [class, name, points, width, heights, ...]"), r);
					return false;
				}
				FOsdsBridgeDeck Bridge;
				Bridge.Class = StringAt(*Row, 0);
				Bridge.Name = StringAt(*Row, 1);
				Bridge.WidthM = NumberAt(*Row, 3, 0.0);
				Bridge.Layer = static_cast<int32>(NumberAt(*Row, 5, 0.0));
				Bridge.OneWay = static_cast<int32>(NumberAt(*Row, 6, 0.0));
				if (!ReadLine((*Row)[2], Bridge.Points))
				{
					OutError = FString::Printf(TEXT("tile.bridges[%d][2]: bad points"), r);
					return false;
				}
				const TArray<TSharedPtr<FJsonValue>>* Heights = nullptr;
				if (!(*Row)[4].IsValid() || !(*Row)[4]->TryGetArray(Heights) || Heights->Num() != Bridge.Points.Num())
				{
					OutError = FString::Printf(TEXT("tile.bridges[%d][4]: deck heights must match the bridge points"), r);
					return false;
				}
				for (int32 k = 0; k < Heights->Num(); ++k)
				{
					double HeightM = 0.0;
					if (!(*Heights)[k]->TryGetNumber(HeightM) || !FMath::IsFinite(HeightM) || FMath::Abs(HeightM) > 9000.0)
					{
						OutError = FString::Printf(TEXT("tile.bridges[%d][4][%d]: not a deck height"), r, k);
						return false;
					}
					Bridge.HeightsM.Add(HeightM);
				}
				if (Bridge.Points.Num() >= 2 && Bridge.WidthM > 0.5)
				{
					Out.Bridges.Add(MoveTemp(Bridge));
				}
			}
		}

		const TArray<TSharedPtr<FJsonValue>>* Surface = nullptr;
		if (Root->TryGetArrayField(TEXT("road_surface"), Surface))
		{
			for (const TSharedPtr<FJsonValue>& ChainValue : *Surface)
			{
				const TSharedPtr<FJsonObject>* ChainObject = nullptr;
				if (!ChainValue->TryGetObject(ChainObject))
				{
					continue;
				}
				FOsdsSurfaceChain Chain;
				(*ChainObject)->TryGetStringField(TEXT("cls"), Chain.Class);
				(*ChainObject)->TryGetNumberField(TEXT("w"), Chain.WidthM);
				const TArray<TSharedPtr<FJsonValue>>* Pts = nullptr;
				if ((*ChainObject)->TryGetArrayField(TEXT("pts"), Pts))
				{
					for (const TSharedPtr<FJsonValue>& PtValue : *Pts)
					{
						const TArray<TSharedPtr<FJsonValue>>* Pt = nullptr;
						if (!PtValue->TryGetArray(Pt) || Pt->Num() < 6)
						{
							continue;
						}
						FOsdsSurfaceStation S;
						S.P = FVector2d(NumberAt(*Pt, 0, 0.0), NumberAt(*Pt, 1, 0.0));
						S.Z = NumberAt(*Pt, 2, 0.0);
						S.E = NumberAt(*Pt, 3, 0.0);
						S.T = FVector2d(NumberAt(*Pt, 4, 1.0), NumberAt(*Pt, 5, 0.0));
						S.WidthM = NumberAt(*Pt, 6, Chain.WidthM);
						Chain.Stations.Add(S);
					}
				}
				if (Chain.Stations.Num() >= 2)
				{
					Out.RoadSurface.Add(MoveTemp(Chain));
				}
			}
		}

		const TArray<TSharedPtr<FJsonValue>>* Pedestrian = nullptr;
		if (Root->TryGetArrayField(TEXT("pedestrian"), Pedestrian))
		{
			for (const TSharedPtr<FJsonValue>& RowValue : *Pedestrian)
			{
				const TArray<TSharedPtr<FJsonValue>>* Row = nullptr;
				if (!RowValue->TryGetArray(Row) || Row->Num() < 3)
				{
					continue;
				}
				FOsdsPathRow Path;
				Path.Kind = StringAt(*Row, 0);
				Path.WidthM = NumberAt(*Row, 1, 2.0);
				if (ReadLine((*Row)[2], Path.Points) && Path.Points.Num() >= 2)
				{
					Out.Pedestrian.Add(MoveTemp(Path));
				}
			}
		}

		const TArray<TSharedPtr<FJsonValue>>* Land = nullptr;
		if (Root->TryGetArrayField(TEXT("land"), Land))
		{
			for (const TSharedPtr<FJsonValue>& RowValue : *Land)
			{
				const TArray<TSharedPtr<FJsonValue>>* Row = nullptr;
				const TArray<TSharedPtr<FJsonValue>>* Rings = nullptr;
				if (!RowValue->TryGetArray(Row) || Row->Num() < 3 || !(*Row)[2]->TryGetArray(Rings))
				{
					continue;
				}
				FOsdsLandPolygon Polygon;
				Polygon.Layer = StringAt(*Row, 0);
				Polygon.Class = StringAt(*Row, 1);
				if (Row->Num() > 3) Polygon.Tags = StringAt(*Row, 3);
				for (const TSharedPtr<FJsonValue>& Ring : *Rings)
				{
					TArray<FVector2d> Points;
					if (ReadLine(Ring, Points) && Points.Num() >= 3)
					{
						Polygon.Rings.Add(MoveTemp(Points));
					}
				}
				if (Polygon.Rings.Num() > 0)
				{
					Out.Land.Add(MoveTemp(Polygon));
				}
			}
		}

		const TArray<TSharedPtr<FJsonValue>>* Buildings = nullptr;
		if (Root->TryGetArrayField(TEXT("buildings"), Buildings))
		{
			for (const TSharedPtr<FJsonValue>& RowValue : *Buildings)
			{
				const TArray<TSharedPtr<FJsonValue>>* Row = nullptr;
				if (!RowValue->TryGetArray(Row) || Row->Num() == 0)
				{
					continue;
				}
				FVector2d First;
				if (FirstVertex((*Row)[0], First))
				{
					Out.BuildingCentres.Add(First);
				}
				TArray<FVector2d> Ring;
				if (OuterRing((*Row)[0], Ring) && Ring.Num() >= 3)
				{
					FOsdsBuildingRow Building;
					Building.Ring = Ring;
					Building.HeightM = NumberAt(*Row, 2, 0.0);
					Building.MinHeightM = NumberAt(*Row, 3, 0.0);
					Building.Use = StringAt(*Row, 6);
					Building.Centre = FVector2d(NumberAt(*Row, 4, -1.0), NumberAt(*Row, 5, -1.0));
					Out.Buildings.Add(MoveTemp(Building));
					Out.BuildingFootprints.Add(MoveTemp(Ring));
				}
			}
		}

		const TArray<TSharedPtr<FJsonValue>>* Pois = nullptr;
		if (Root->TryGetArrayField(TEXT("pois"), Pois))
		{
			for (const TSharedPtr<FJsonValue>& RowValue : *Pois)
			{
				const TArray<TSharedPtr<FJsonValue>>* Row = nullptr;
				if (!RowValue->TryGetArray(Row) || Row->Num() < 3) continue;
				FOsdsPoi Poi;
				if (!ReadPoint((*Row)[0], Poi.Unit)) continue;
				Poi.Name = StringAt(*Row, 1).TrimStartAndEnd();
				Poi.Kind = StringAt(*Row, 2);
				if (Poi.Kind == TEXT("fuel")) Out.FuelStations.Add(Poi.Unit);
				if (!Poi.Name.IsEmpty()) Out.Pois.Add(MoveTemp(Poi));
			}
		}

		const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
		if (Root->TryGetArrayField(TEXT("street_items"), Items))
		{
			for (const TSharedPtr<FJsonValue>& RowValue : *Items)
			{
				const TArray<TSharedPtr<FJsonValue>>* Row = nullptr;
				if (!RowValue->TryGetArray(Row) || Row->Num() < 2) continue;
				FOsdsStreetItem Item;
				if (!ReadPoint((*Row)[0], Item.Unit)) continue;
				Item.Kind = FName(*StringAt(*Row, 1));
				if (!Item.Kind.IsNone()) Out.StreetItems.Add(Item);
			}
		}

		const TSharedPtr<FJsonObject>* Around = nullptr;
		if (Root->TryGetObjectField(TEXT("around"), Around))
		{
			(*Around)->TryGetNumberField(TEXT("buildings"), Out.Around.Buildings);
			(*Around)->TryGetNumberField(TEXT("built"), Out.Around.BuiltShare);
			(*Around)->TryGetNumberField(TEXT("paths"), Out.Around.PathsKm);
			(*Around)->TryGetNumberField(TEXT("streets"), Out.Around.StreetsKm);
		}

		const TArray<TSharedPtr<FJsonValue>>* Mouths = nullptr;
		if (Root->TryGetArrayField(TEXT("ramp_mouths"), Mouths))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Mouths)
			{
				FVector2d Unit;
				if (ReadPoint(Value, Unit)) Out.RampMouths.Add(Unit);
			}
		}
		if (!Out.RampMouths.IsEmpty() && CVarRampMouths.GetValueOnAnyThread() != 0)
		{
			double Lon = 0.0, Lat = 0.0;
			OsdsGeo::TileToLonLat(FVector2d(Out.Id.X + 0.5, Out.Id.Y + 0.5), Lon, Lat);
			LevelRampMouths(Out, 40075016.686 / 65536.0 * FMath::Cos(FMath::DegreesToRadians(Lat)));
		}

		const TArray<TSharedPtr<FJsonValue>>* MapPlaces = nullptr;
		if (Root->TryGetArrayField(TEXT("places"), MapPlaces))
		{
			for (const TSharedPtr<FJsonValue>& RowValue : *MapPlaces)
			{
				const TArray<TSharedPtr<FJsonValue>>* Row = nullptr;
				if (!RowValue->TryGetArray(Row) || Row->Num() < 2) continue;
				FOsdsMapPlace Place;
				if (!ReadPoint((*Row)[0], Place.Unit)) continue;
				Place.Name = StringAt(*Row, 1).TrimStartAndEnd();
				Place.Class = StringAt(*Row, 2);
				Place.Rank = static_cast<int32>(NumberAt(*Row, 3, 8.0));
				if (!Place.Name.IsEmpty()) Out.Places.Add(MoveTemp(Place));
			}
		}

		Root->TryGetStringField(TEXT("aerial_key"), Out.AerialKey);
		if (Out.AerialKey.IsEmpty())
		{
			Root->TryGetStringField(TEXT("aerial"), Out.AerialKey);
		}
		double Requests = 0.0;
		if (Root->TryGetNumberField(TEXT("requests"), Requests))
		{
			Out.Requests = static_cast<int32>(Requests);
		}
		return true;
	}

bool IsUrban(const FOsdsSurroundings& Around)
{
	// Estimates, set on the 745 zoom-14 tiles of a test PC's map cache (2026-12-21; per tile round, 3 x 3 tiles):
	//                                   buildings  built  paths  streets
	//   Chicago, Grant Park             227        0.18   34     11
	//   San Francisco, Presidio's edge  90         0.02   12     4
	//   Oatman AZ, old Route 66         26         0.00   1      1
	//   Braselton GA, homes and fields  183        0.04   0      5
	//   a farm grid in Nebraska         0          0.00   0      1
	// A town has its ground built on; a park in one has few buildings but its walks mapped, beside real streets.
	const bool bBuilt = Around.Buildings >= 50.0 && Around.BuiltShare >= 0.08 && Around.StreetsKm >= 5.0;
	const bool bParkInTown = Around.PathsKm >= 10.0 && Around.StreetsKm >= 3.0;
	return bBuilt || bParkInTown;
}

bool InUrbanArea(const FOsdsTileData& Data)
{
	return CVarUrbanArea.GetValueOnAnyThread() != 0 && IsUrban(Data.Around);
}

FOsdsBuildingFactsCount ApplyBuildingFacts(FOsdsTileData& Data, const TSharedPtr<FJsonObject>& Reply)
{
	FOsdsBuildingFactsCount Count;
	if (!Reply.IsValid()) return Count;
	const TArray<TSharedPtr<FJsonValue>>* Id = nullptr;
	if (!Reply->TryGetArrayField(TEXT("id"), Id) || Id->Num() != 2 ||
		static_cast<int32>((*Id)[0]->AsNumber()) != Data.Id.X || static_cast<int32>((*Id)[1]->AsNumber()) != Data.Id.Y)
	{
		return Count;
	}
	// The row a record names: its index, and the centre the helper gave that row (to 1e-5 of a tile).
	auto Matched = [&Data](const TSharedPtr<FJsonObject>& Record) -> int32
	{
		double Index = -1.0;
		const TArray<TSharedPtr<FJsonValue>>* Centre = nullptr;
		if (!Record.IsValid() || !Record->TryGetNumberField(TEXT("baseIndex"), Index) || Index < 0.0 || Index != FMath::FloorToDouble(Index)
			|| Index >= Data.Buildings.Num() || !Record->TryGetArrayField(TEXT("center"), Centre) || Centre->Num() != 2)
		{
			return INDEX_NONE;
		}
		const FOsdsBuildingRow& Row = Data.Buildings[static_cast<int32>(Index)];
		if (FMath::Abs((*Centre)[0]->AsNumber() - Row.Centre.X) > 1.0e-5 || FMath::Abs((*Centre)[1]->AsNumber() - Row.Centre.Y) > 1.0e-5) return INDEX_NONE;
		return static_cast<int32>(Index);
	};
	auto Records = [&Reply](const TCHAR* Field)
	{
		TArray<TSharedPtr<FJsonObject>> Out;
		const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
		if (Reply->TryGetArrayField(Field, Rows))
		{
			for (const TSharedPtr<FJsonValue>& V : *Rows)
			{
				const TSharedPtr<FJsonObject>* O = nullptr;
				if (V.IsValid() && V->TryGetObject(O)) Out.Add(*O);
			}
		}
		return Out;
	};
	// Mapped parking lots: ground, drawn as pavement (OsdsGroundLots).
	const TArray<TSharedPtr<FJsonValue>>* Lots = nullptr;
	if (Reply->TryGetArrayField(TEXT("parking"), Lots))
	{
		for (const TSharedPtr<FJsonValue>& Lot : *Lots)
		{
			const TArray<TSharedPtr<FJsonValue>>* Rings = nullptr;
			if (!Lot.IsValid() || !Lot->TryGetArray(Rings)) continue;
			FOsdsLandPolygon Land;
			Land.Layer = Land.Class = TEXT("parking");
			for (const TSharedPtr<FJsonValue>& RingValue : *Rings)
			{
				const TArray<TSharedPtr<FJsonValue>>* Points = nullptr;
				TArray<FVector2d> Ring;
				if (RingValue.IsValid() && RingValue->TryGetArray(Points))
				{
					for (const TSharedPtr<FJsonValue>& Point : *Points)
					{
						const TArray<TSharedPtr<FJsonValue>>* Xy = nullptr;
						if (Point.IsValid() && Point->TryGetArray(Xy) && Xy->Num() == 2) Ring.Add(FVector2d((*Xy)[0]->AsNumber(), (*Xy)[1]->AsNumber()));
					}
				}
				if (Ring.Num() >= 3) Land.Rings.Add(MoveTemp(Ring));
				else if (Land.Rings.IsEmpty()) break; // no outline: its holes say nothing
			}
			if (Land.Rings.Num() > 0) { Data.Land.Add(MoveTemp(Land)); ++Count.Parking; }
		}
	}
	TSet<int32> Seen;
	for (const TSharedPtr<FJsonObject>& Change : Records(TEXT("updates")))
	{
		const int32 i = Matched(Change);
		double Height = 0.0, Base = 0.0;
		if (i == INDEX_NONE || Seen.Contains(i) || !Change->TryGetNumberField(TEXT("heightM"), Height) || !Change->TryGetNumberField(TEXT("baseHeightM"), Base)
			|| Height < 0.8 || Height > 650.0 || FMath::Abs(Base - Data.Buildings[i].HeightM) > 0.02)
		{
			continue;
		}
		Seen.Add(i);
		Data.Buildings[i].HeightM = Height;
		Data.Buildings[i].bHeightMeasured = true;
		++Count.Heights;
	}
	Seen.Reset();
	for (const TSharedPtr<FJsonObject>& Record : Records(TEXT("uses")))
	{
		const int32 i = Matched(Record);
		FString Use;
		if (i == INDEX_NONE || Seen.Contains(i) || !Record->TryGetStringField(TEXT("use"), Use)) continue;
		if (Use != TEXT("single_family") && Use != TEXT("duplex") && Use != TEXT("multi_family") && Use != TEXT("nonresidential")) continue;
		Seen.Add(i);
		FOsdsBuildingRow& Row = Data.Buildings[i];
		// A mapped use (OSM's building=*) is more specific than the inventory's class; keep it.
		if (Row.Use.IsEmpty() || Row.Use == TEXT("yes")) Row.Use = Use;
		double Stories = 0.0;
		if (Record->TryGetNumberField(TEXT("stories"), Stories) && Stories >= 1.0 && Stories <= 60.0) Row.Stories = FMath::RoundToInt32(Stories);
		FString Construction;
		if (Record->TryGetStringField(TEXT("construction"), Construction) && (Construction == TEXT("wood") || Construction == TEXT("masonry") || Construction == TEXT("steel")
			|| Construction == TEXT("manufactured") || Construction == TEXT("concrete"))) Row.Construction = Construction;
		double Year = 0.0;
		if (Record->TryGetNumberField(TEXT("yearBuilt"), Year) && Year >= 1700.0 && Year <= 2030.0) Row.YearBuilt = FMath::RoundToInt32(Year);
		++Count.Uses;
	}
	Seen.Reset();
	for (const TSharedPtr<FJsonObject>& Record : Records(TEXT("finishes")))
	{
		const int32 i = Matched(Record);
		const TSharedPtr<FJsonObject>* Style = nullptr;
		if (i == INDEX_NONE || Seen.Contains(i) || !Record->TryGetObjectField(TEXT("style"), Style)) continue;
		Seen.Add(i);
		FOsdsBuildingRow& Row = Data.Buildings[i];
		auto Text = [&Style](const TCHAR* Key, FString& Out)
		{
			FString V;
			if ((*Style)->TryGetStringField(Key, V) && V.Len() <= 32) Out = V;
		};
		Text(TEXT("shape"), Row.RoofShape);
		Text(TEXT("wall_material"), Row.WallMaterial);
		Text(TEXT("roof_material"), Row.RoofMaterial);
		Text(TEXT("wall_color"), Row.WallColour);
		Text(TEXT("roof_color"), Row.RoofColour);
		double RoofHeight = 0.0;
		if ((*Style)->TryGetNumberField(TEXT("roof_height"), RoofHeight) && RoofHeight > 0.0 && RoofHeight <= 40.0) Row.RoofHeightM = RoofHeight;
		bool bAcross = false;
		if ((*Style)->TryGetBoolField(TEXT("across"), bAcross)) Row.bRidgeAcross = bAcross;
		++Count.Finishes;
	}
	// Buildings OpenStreetMap lacks (helper `additions`: Microsoft ML outlines that touch no mapped
	// building or road, or lidar-surveyed ones). Appended after the mapped rows so their indices hold.
	const int32 MaxAdditions = 600;
	for (const TSharedPtr<FJsonObject>& Record : Records(TEXT("additions")))
	{
		if (Count.Additions >= MaxAdditions) break;
		const TArray<TSharedPtr<FJsonValue>>* Points = nullptr;
		if (!Record.IsValid() || !Record->TryGetArrayField(TEXT("ring"), Points) || Points->Num() < 3 || Points->Num() > 96) continue;
		TArray<FVector2d> Ring;
		FVector2d Centre = FVector2d::ZeroVector;
		for (const TSharedPtr<FJsonValue>& P : *Points)
		{
			const TArray<TSharedPtr<FJsonValue>>* XY = nullptr;
			if (!P.IsValid() || !P->TryGetArray(XY) || XY->Num() != 2) break;
			const FVector2d U((*XY)[0]->AsNumber(), (*XY)[1]->AsNumber());
			if (U.X < -0.05 || U.X > 1.05 || U.Y < -0.05 || U.Y > 1.05) break;
			Ring.Add(U);
			Centre += U;
		}
		if (Ring.Num() != Points->Num()) continue;
		Centre /= Ring.Num();
		if (Centre.X < 0.0 || Centre.X >= 1.0 || Centre.Y < 0.0 || Centre.Y >= 1.0) continue;
		double Height = 0.0;
		if (!Record->TryGetNumberField(TEXT("heightM"), Height)) Record->TryGetNumberField(TEXT("displayHeightM"), Height);
		if (!(Height >= 2.0 && Height <= 85.0)) continue;
		FOsdsBuildingRow Row;
		Row.Ring = Ring;
		Row.HeightM = Height;
		Row.bHeightMeasured = Record->HasField(TEXT("heightM"));
		Row.bAddedOutline = true;
		// The inventory's use and storeys for the one structure point inside the outline (helper
		// `additions[].use`, USACE NSI). With storeys known, a model's height gives way to them: the
		// height becomes the unknown 5 m, which OsdsTileDetail turns into storeys x a storey.
		FString Use;
		if (Record->TryGetStringField(TEXT("use"), Use) && (Use == TEXT("single_family") || Use == TEXT("duplex") || Use == TEXT("multi_family") || Use == TEXT("nonresidential")))
		{
			Row.Use = Use;
			double Stories = 0.0;
			if (Record->TryGetNumberField(TEXT("stories"), Stories) && Stories >= 1.0 && Stories <= 60.0)
			{
				Row.Stories = FMath::RoundToInt32(Stories);
				if (!Row.bHeightMeasured) Row.HeightM = 5.0;
			}
			FString Construction;
			if (Record->TryGetStringField(TEXT("construction"), Construction) && (Construction == TEXT("wood") || Construction == TEXT("masonry") || Construction == TEXT("steel")
				|| Construction == TEXT("manufactured") || Construction == TEXT("concrete"))) Row.Construction = Construction;
			double Year = 0.0;
			if (Record->TryGetNumberField(TEXT("yearBuilt"), Year) && Year >= 1700.0 && Year <= 2030.0) Row.YearBuilt = FMath::RoundToInt32(Year);
		}
		Data.BuildingCentres.Add(Ring[0]);
		Data.BuildingFootprints.Add(Ring);
		Data.Buildings.Add(MoveTemp(Row));
		++Count.Additions;
	}
	return Count;
}

	int32 LevelRampMouths(FOsdsTileData& Data, double SideM)
	{
		constexpr double MouthReachM = 45.0;  // how far a ramp and its blur in a 10 m elevation grid reach (estimate)
		constexpr double StreetReachM = 25.0; // from the ground to each street's centre line (estimate: half a wide median and a carriageway)
		constexpr double Opposite = -0.7;     // the two streets lie on opposite sides, within 45 degrees
		constexpr double DipM = 0.3;          // less is the ground's own fall (estimate)
		constexpr double DeepM = 2.5;         // more is a real cut, not a ramp blurred by the grid (estimate: Chicago's reach 1.65 m)
		constexpr double EdgeFadeM = 18.0;    // the raise dies away over this much towards the tile's edge (estimate: under 1 in 7 for the deepest dip)
		if (!Data.IsValid() || Data.RampMouths.IsEmpty() || SideM <= 0.0) return 0;
		struct FSeg { FVector2d A, B; };
		TArray<FSeg> Streets, Motorways;
		for (const FOsdsRoadRow& Row : Data.Roads)
		{
			if (!Row.bBridge && Row.Class.StartsWith(TEXT("motorway")))
			{
				for (int32 k = 0; k + 1 < Row.Points.Num(); ++k) Motorways.Add({ Row.Points[k] * SideM, Row.Points[k + 1] * SideM });
			}
			if (Row.bBridge || !(Row.Class == TEXT("primary") || Row.Class == TEXT("secondary") || Row.Class == TEXT("tertiary") || Row.Class == TEXT("minor") || Row.Class == TEXT("unclassified") || Row.Class == TEXT("residential") || Row.Class == TEXT("trunk"))) continue;
			for (int32 k = 0; k + 1 < Row.Points.Num(); ++k) Streets.Add({ Row.Points[k] * SideM, Row.Points[k + 1] * SideM });
		}
		auto IsWater = [&Data, SideM](const FVector2d& P)
		{
			const FVector2d U = P / SideM;
			for (const FOsdsLandPolygon& L : Data.Land)
			{
				if (L.Layer != TEXT("water") || L.Tags.Contains(TEXT("tunnel"))) continue;
				bool bIn = false; // even-odd over all rings: an island is a ring of its own
				for (const TArray<FVector2d>& Ring : L.Rings)
				{
					for (int32 a = 0, b = Ring.Num() - 1; a < Ring.Num(); b = a++)
					{
						const FVector2d& A = Ring[a];
						const FVector2d& B = Ring[b];
						if ((A.Y > U.Y) != (B.Y > U.Y) && U.X < (B.X - A.X) * (U.Y - A.Y) / (B.Y - A.Y) + A.X) bIn = !bIn;
					}
				}
				if (bIn) return true;
			}
			return false;
		};
		struct FDip { int32 K = 0; double Raise = 0.0; TArray<int32, TInlineAllocator<8>> Mouths; };
		TArray<FDip> Dips;
		TSet<int32> NoGarage; // mouths beside a real cut: none of their ground moves, or its banks would become a wall
		const double Cell = SideM / Data.Grid;
		for (int32 j = 0; j <= Data.Grid; ++j)
		for (int32 i = 0; i <= Data.Grid; ++i)
		{
			const FVector2d P(i * Cell, j * Cell);
			FDip Dip;
			for (int32 m = 0; m < Data.RampMouths.Num(); ++m) if (FVector2d::DistSquared(Data.RampMouths[m] * SideM, P) < MouthReachM * MouthReachM) Dip.Mouths.Add(m);
			if (Dip.Mouths.IsEmpty()) continue;
			// The nearest street, and the nearest one across from it.
			FVector2d Near = FVector2d::ZeroVector, Across = FVector2d::ZeroVector;
			double NearM = StreetReachM, AcrossM = StreetReachM;
			for (const FSeg& S : Streets)
			{
				const FVector2d Q = FMath::ClosestPointOnSegment2D(P, S.A, S.B);
				if (const double D = FVector2d::Distance(P, Q); D < NearM) { NearM = D; Near = Q; }
			}
			if (NearM >= StreetReachM || NearM < 0.5) continue;
			for (const FSeg& S : Streets)
			{
				const FVector2d Q = FMath::ClosestPointOnSegment2D(P, S.A, S.B);
				const double D = FVector2d::Distance(P, Q);
				if (D < AcrossM && D > 0.5 && FVector2d::DotProduct((Q - P) / D, (Near - P) / NearM) < Opposite) { AcrossM = D; Across = Q; }
			}
			if (AcrossM >= StreetReachM) continue;
			const double Level = FMath::Lerp(Data.HeightAtUnit(Near / SideM), Data.HeightAtUnit(Across / SideM), NearM / (NearM + AcrossM));
			Dip.K = j * (Data.Grid + 1) + i;
			Dip.Raise = Level - Data.Heights[Dip.K];
			if (Dip.Raise <= DipM) continue;
			bool bCut = Dip.Raise > DeepM || Motorways.ContainsByPredicate([&](const FSeg& S) { return FVector2d::Distance(P, FMath::ClosestPointOnSegment2D(P, S.A, S.B)) < AcrossM; });
			for (int32 q = 0; q <= 8 && !bCut; ++q) bCut = IsWater(q <= 4 ? FMath::Lerp(Near, P, q / 4.0) : FMath::Lerp(P, Across, (q - 4) / 4.0));
			if (bCut)
			{
				for (const int32 M : Dip.Mouths) NoGarage.Add(M);
				continue;
			}
			const double ToEdge = FMath::Min(FMath::Min(P.X, SideM - P.X), FMath::Min(P.Y, SideM - P.Y));
			Dip.Raise *= FMath::SmoothStep(0.0, EdgeFadeM, ToEdge);
			if (Dip.Raise > 0.0) Dips.Add(MoveTemp(Dip));
		}
		int32 Raised = 0;
		for (const FDip& Dip : Dips)
		{
			if (Dip.Mouths.ContainsByPredicate([&NoGarage](int32 M) { return NoGarage.Contains(M); })) continue;
			Data.Heights[Dip.K] += static_cast<float>(Dip.Raise);
			++Raised;
		}
		return Raised;
	}

	bool LoadFile(const FString& Path, FOsdsTileData& Out, FString& OutError)
	{
		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *Path))
		{
			OutError = FString::Printf(TEXT("%s: cannot read"), *Path);
			return false;
		}
		if (!Parse(Text, Out, OutError))
		{
			OutError = FString::Printf(TEXT("%s: %s"), *Path, *OutError);
			return false;
		}
		Out.SourcePath = Path;
		return true;
	}

	FString RepositoryRoot()
	{
		return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	}

	FString BundledTilePath(const FIntPoint& Tile)
	{
		return FPaths::Combine(RepositoryRoot(), TEXT("data"), TEXT("tiles"), FString::Printf(TEXT("%d_%d.json"), Tile.X, Tile.Y));
	}

	bool HasBundledTile(const FIntPoint& Tile)
	{
		return IFileManager::Get().FileExists(*BundledTilePath(Tile));
	}

	FString BundledAerialPath(const FString& AerialKey)
	{
		if (AerialKey.IsEmpty())
		{
			return FString();
		}
		// The sun shadows baked into the photograph are lifted where lidar shows what cast them
		// (lab/unbake-sun, docs/research/world-detail-methods.md): the game's own sun then draws
		// the only shadows. -OsdsBakedAerial keeps the photograph as it was taken.
		static const bool bBaked = FParse::Param(FCommandLine::Get(), TEXT("OsdsBakedAerial"));
		if (!bBaked)
		{
			const FString Unbaked = FPaths::Combine(RepositoryRoot(), TEXT("data"), TEXT("tiles"), TEXT("aerial"), TEXT("unbaked"), AerialKey);
			if (IFileManager::Get().FileExists(*Unbaked))
			{
				return Unbaked;
			}
		}
		const FString Path = FPaths::Combine(RepositoryRoot(), TEXT("data"), TEXT("tiles"), TEXT("aerial"), AerialKey);
		return IFileManager::Get().FileExists(*Path) ? Path : FString();
	}
}
