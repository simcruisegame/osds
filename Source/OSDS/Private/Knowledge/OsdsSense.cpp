// Copyright OSDS contributors. All Rights Reserved.

#include "Knowledge/OsdsSense.h"

#include "Knowledge/OsdsPlaceGraph.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"

#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace
{
	TAutoConsoleVariable<int32> CVarSense(TEXT("osds.World.Sense"), 7,
		TEXT("World Sense on tiles built after the change, a sum of: 1 lots with side and back fences; 2 what stands beside and behind a home (needs 1); 4 no guessed lap siding on tall buildings; 8 the small nets (not good enough yet). 0: as before; 7 for test drives."), ECVF_Default);

	TAutoConsoleVariable<int32> CVarSenseWhy(TEXT("osds.World.Sense.Why"), 0,
		TEXT("1: log, for the home nearest each new tile's north-west corner, every thing with its class, relation, source and seed."), ECVF_Default);

	struct FBook
	{
		OsdsSenseCore::Pack Pack;
		bool bRead = false;
	};

	/** Read once, by whichever thread asks first; the others wait (a function's static). */
	const FBook& Shipped()
	{
		static const FBook Read = []()
		{
			FBook B;
			TArray<uint8> Bytes;
			std::string Why;
			const FString Path = OsdsSense::BookPath();
			if (!FFileHelper::LoadFileToArray(Bytes, *Path, FILEREAD_Silent)) Why = "not there";
			else B.bRead = OsdsSenseCore::LoadPack(reinterpret_cast<const char*>(Bytes.GetData()), static_cast<size_t>(Bytes.Num()), B.Pack, Why);
			if (!B.bRead) UE_LOG(LogTemp, Warning, TEXT("World Sense: %s: %s. The world is built without it."), *Path, UTF8_TO_TCHAR(Why.c_str()));
			return B;
		}();
		return Read;
	}
}

FString OsdsSense::BookPath()
{
	return FPaths::Combine(FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()), TEXT("data"), TEXT("knowledge"), TEXT("sense"), TEXT("sense.pack.txt"));
}

const OsdsSenseCore::Pack* OsdsSense::Book()
{
	const FBook& B = Shipped();
	return B.bRead ? &B.Pack : nullptr;
}

int32 OsdsSense::Bits()
{
	const int32 Want = CVarSense.GetValueOnAnyThread();
	return Want > 0 && Book() ? Want : 0;
}

bool OsdsSense::WhyOn()
{
	return CVarSenseWhy.GetValueOnAnyThread() != 0;
}

void OsdsSense::FactsFrom(const FOsdsFactSet& Place, OsdsSenseCore::Facts& Out)
{
	Out.Rows.clear();
	Out.Rows.reserve(static_cast<size_t>(Place.Facts.Num()));
	for (const TPair<FName, FOsdsFactSet::FEntry>& F : Place.Facts)
	{
		Out.Add(std::string(TCHAR_TO_UTF8(*F.Key.ToString().ToLower())), static_cast<double>(F.Value.Confidence));
	}
}

void OsdsSense::BuildingsFrom(const FOsdsTileData& Data, double SideM, OsdsSenseCore::TileIn& Out)
{
	Out.TileX = Data.Id.X;
	Out.TileY = Data.Id.Y;
	Out.Side = SideM;
	Out.Buildings.clear();
	Out.Buildings.resize(static_cast<size_t>(Data.Buildings.Num()));
	for (int32 b = 0; b < Data.Buildings.Num(); ++b)
	{
		const FOsdsBuildingRow& Row = Data.Buildings[b];
		OsdsSenseCore::BuildingIn& To = Out.Buildings[static_cast<size_t>(b)];
		To.MinHeightM = Row.MinHeightM;
		To.HeightM = Row.HeightM;
		To.Storeys = Row.Stories;
		const int32 N = Row.Ring.Num() > 1 && Row.Ring[0].Equals(Row.Ring.Last(), 1e-9) ? Row.Ring.Num() - 1 : Row.Ring.Num(); // open
		To.Ring.reserve(static_cast<size_t>(N));
		for (int32 i = 0; i < N; ++i) To.Ring.push_back({ Row.Ring[i].X * SideM, Row.Ring[i].Y * SideM });
	}
	OsdsSenseCore::Prepare(Out);
}

int32 OsdsSense::WallByLaw(const OsdsSenseCore::Pack& Pack, int32 WallMat, double HeightM, const FIntPoint& Tile, double SideM, const TArray<FVector2d>& RingUnit)
{
	if (WallMat != OsdsWallMaterial::Siding || HeightM <= Pack.Of(OsdsSenseCore::Law::SidingMaxH)) return WallMat;
	std::vector<OsdsSenseCore::Vec> Ring;
	for (const FVector2d& P : RingUnit) Ring.push_back({ P.X * SideM, P.Y * SideM });
	double Area = 0.0;
	OsdsSenseCore::Vec C;
	OsdsSenseCore::AreaAndMiddle(Ring, Area, C);
	const OsdsSenseCore::Vec W = OsdsSenseCore::WorldOf(Tile.X, Tile.Y, SideM, C);
	const double U = OsdsSenseCore::DrawAt(std::llround(W.X), std::llround(W.Y), "wall_law");
	// Even odds: no source says what a tall building of unknown walls is built of (estimate).
	return U < 1.0 / 3.0 ? OsdsWallMaterial::Brick : U < 2.0 / 3.0 ? OsdsWallMaterial::Render : OsdsWallMaterial::Concrete;
}
