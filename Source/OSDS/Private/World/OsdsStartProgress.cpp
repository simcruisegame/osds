// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsStartProgress.h"

#include "Misc/ScopeLock.h"
#include "World/OsdsTileData.h"

namespace OsdsStartProgress
{
	namespace
	{
		thread_local FBook* ScopeBook = nullptr;
		thread_local FIntPoint ScopeTile = FIntPoint(0, 0);

		uint8 KindOf(const FString& Class)
		{
			if (Class == TEXT("raceway")) return 2;
			return Class == TEXT("motorway") || Class == TEXT("trunk") || Class == TEXT("primary") || Class == TEXT("secondary") ? 1 : 0;
		}
	}

	void FBook::Note(const FIntPoint& Tile, EStage Stage)
	{
		FScopeLock Guard(&Lock);
		EStage& At = Stages.FindOrAdd(Tile, EStage::None);
		if (Stage > At) At = Stage;
	}

	void FBook::NoteMap(const FOsdsTileData& Data, double SideM)
	{
		TSharedPtr<const FRoads, ESPMode::ThreadSafe> Drawn = MakeShared<FRoads, ESPMode::ThreadSafe>(DrawnRoads(Data, SideM));
		{
			FScopeLock Guard(&Lock);
			// A tile built again keeps the roads the screen draws already.
			if (!Roads.Contains(Data.Id)) Roads.Add(Data.Id, MoveTemp(Drawn));
		}
		Note(Data.Id, EStage::Map);
	}

	EStage FBook::StageOf(const FIntPoint& Tile) const
	{
		FScopeLock Guard(&Lock);
		const EStage* At = Stages.Find(Tile);
		return At ? *At : EStage::None;
	}

	TSharedPtr<const FRoads, ESPMode::ThreadSafe> FBook::RoadsOf(const FIntPoint& Tile) const
	{
		FScopeLock Guard(&Lock);
		const TSharedPtr<const FRoads, ESPMode::ThreadSafe>* Found = Roads.Find(Tile);
		return Found ? *Found : nullptr;
	}

	FRoads DrawnRoads(const FOsdsTileData& Data, double SideM)
	{
		constexpr double StepM = 10.0; // about 4 pixels on the loading screen's map
		const double Step = StepM / FMath::Max(SideM, 1.0);
		FRoads Out;
		int32 Segments = 0;
		for (int32 Kind = 2; Kind >= 0; --Kind)
		{
			for (const FOsdsRoadRow& Row : Data.Roads)
			{
				if (Segments >= MaxSegments) return Out;
				if (KindOf(Row.Class) != Kind || Row.Class == TEXT("service") || Row.Points.Num() < 2) continue;
				FRoad Road;
				Road.Kind = static_cast<uint8>(Kind);
				FVector2d Last = Row.Points[0];
				Road.Points.Add(FVector2f(Last));
				for (int32 I = 1; I < Row.Points.Num(); ++I)
				{
					// The last point always: a road must reach the tile's edge, where the next tile's goes on.
					if (I + 1 < Row.Points.Num() && FVector2d::Distance(Last, Row.Points[I]) < Step) continue;
					Last = Row.Points[I];
					Road.Points.Add(FVector2f(Last));
				}
				const int32 Room = MaxSegments - Segments;
				if (Road.Points.Num() - 1 > Room) Road.Points.SetNum(Room + 1);
				Segments += Road.Points.Num() - 1;
				Out.Add(MoveTemp(Road));
			}
		}
		return Out;
	}

	FScope::FScope(const FBookPtr& Book, const FIntPoint& Tile)
		: WasBook(ScopeBook)
		, WasTile(ScopeTile)
	{
		ScopeBook = Book.Get();
		ScopeTile = Tile;
	}

	FScope::~FScope()
	{
		ScopeBook = WasBook;
		ScopeTile = WasTile;
	}

	void Passed(EStage Stage)
	{
		if (ScopeBook) ScopeBook->Note(ScopeTile, Stage);
	}
}
