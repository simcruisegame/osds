// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsWorldProps.h"

#include "Knowledge/OsdsRoadsideData.h"
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsStreetProps.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTileDetail.h"

namespace OsdsWorldPropsPrivate
{
	uint32 Mix(uint32 A, uint32 B) { return MurmurFinalize32(A * 0x9E3779B9u + B + 0x51ED270Bu); }
	double Unit(uint32 H) { return static_cast<double>(H & 0xFFFFFF) / static_cast<double>(0xFFFFFF); }

	/** In an area of the map: even-odd over its rings, so a hole is outside. P in tile units. */
	bool InArea(const FOsdsLandPolygon& L, const FVector2d& P)
	{
		bool bIn = false;
		for (const TArray<FVector2d>& R : L.Rings)
		{
			for (int32 i = 0, j = R.Num() - 1; i < R.Num(); j = i++)
			{
				if ((R[i].Y > P.Y) != (R[j].Y > P.Y) && P.X < (R[j].X - R[i].X) * (P.Y - R[i].Y) / (R[j].Y - R[i].Y) + R[i].X) bIn = !bIn;
			}
		}
		return bIn;
	}

	/** The squares the tile is looked at by, a side. */
	constexpr int32 Grid = 24;
}

namespace OsdsWorldProps
{
	bool IsPasture(const FString& Layer, const FString& Class, const FString& Kind, double AreaM2, bool bTown, bool bFenced)
	{
		if (bTown || AreaM2 < MinPastureM2 || Layer != TEXT("landcover")) return false;
		if (Kind == TEXT("meadow") || Kind == TEXT("pasture")) return true;
		return bFenced && (Kind == TEXT("grassland") || (Class == TEXT("farmland") && (Kind.IsEmpty() || Kind == TEXT("farm"))));
	}

	bool IsKeptGrass(const FString& PlaceKind)
	{
		static const TCHAR* const Kept[] = { TEXT("golf"), TEXT("airport"), TEXT("aerodrome"), TEXT("airfield"), TEXT("school"), TEXT("college"), TEXT("university"),
			TEXT("cemetery"), TEXT("stadium"), TEXT("sports_centre"), TEXT("pitch"), TEXT("campsite"), TEXT("hospital"), TEXT("racetrack"), TEXT("zoo"), TEXT("theme_park") };
		for (const TCHAR* K : Kept) if (PlaceKind.Contains(K)) return true;
		return false;
	}

	int32 Build(const OsdsTileDetail::FContext& X)
	{
		using namespace OsdsWorldPropsPrivate;
		if (!OsdsCarlaCatalog::WorldPropsOn() || X.B.Venue.IsValid() || X.Side < 100.0) return 0;
		if (OsdsStreetProps::EntryFor(TEXT("pasture_cow"), 0u) == INDEX_NONE) return 0;
		const bool bTown = OsdsTileData::InUrbanArea(X.Data) || X.Data.Buildings.Num() > MaxBuildings;
		if (bTown) return 0;
		for (const FOsdsPoi& Poi : X.Data.Pois) if (IsKeptGrass(Poi.Kind)) return 0;

		// The squares whose middle lies in a pasture and in no park.
		const double CellM2 = FMath::Square(X.Side / Grid);
		TArray<const FOsdsLandPolygon*> Parks, Green;
		bool bAskFence = false;
		for (const FOsdsLandPolygon& L : X.Data.Land)
		{
			if (L.Layer == TEXT("park")) Parks.Add(&L);
			else if (IsPasture(L.Layer, L.Class, L.Tags, MinPastureM2, false, true)) { Green.Add(&L); bAskFence |= !IsPasture(L.Layer, L.Class, L.Tags, MinPastureM2, false, false); }
		}
		if (Green.IsEmpty()) return 0;
		bool bFenced = false;
		if (bAskFence)
		{
			FOsdsRoadside Roadside;
			if (OsdsRoadsideData::ForTile(X.Data.Id, Roadside)) bFenced = Roadside.Barriers.ContainsByPredicate([](const FOsdsRoadsideWay& W) { return W.Kind == FName(TEXT("fence")); });
		}
		struct FSpot { FVector2d Unit; const FOsdsLandPolygon* Land; };
		TArray<FSpot> Spots;
		for (const FOsdsLandPolygon* L : Green)
		{
			TArray<FSpot> Mine;
			for (int32 j = 0; j < Grid; ++j)
			for (int32 i = 0; i < Grid; ++i)
			{
				const FVector2d P((i + 0.5) / Grid, (j + 0.5) / Grid);
				if (InArea(*L, P) && !Parks.ContainsByPredicate([&P](const FOsdsLandPolygon* K) { return InArea(*K, P); })) Mine.Add({ P, L });
			}
			if (IsPasture(L->Layer, L->Class, L->Tags, Mine.Num() * CellM2, bTown, bFenced)) Spots.Append(Mine);
		}
		if (Spots.IsEmpty()) return 0;

		const uint32 Seed = Mix(GetTypeHash(X.Data.Id), 440u);
		// Not every pasture has its herd in sight; a big one now and then has two (estimates).
		if (Unit(Mix(Seed, 1u)) > 0.7) return 0;
		const int32 Herds = Spots.Num() * CellM2 > 60000.0 && Unit(Mix(Seed, 2u)) < 0.5 ? MaxHerds : 1;

		const TSharedRef<const OsdsTileDetail::FGroundPlan> Plan = OsdsTileDetail::GroundPlan(X);
		auto GroundZ = [&X](const FVector2d& P) { return X.B.TerrainN > 0 ? X.B.TerrainHeightAt(P) : X.Data.HeightAtUnit(P / X.Side); };
		TArray<FVector2d> Stood;
		auto Clear = [&](const FVector2d& P, const FOsdsLandPolygon& Land)
		{
			if (P.X < 3.0 || P.Y < 3.0 || P.X > X.Side - 3.0 || P.Y > X.Side - 3.0 || !InArea(Land, P / X.Side)) return false;
			for (const FVector2d& Q : Stood) if (FVector2d::DistSquared(P, Q) < FMath::Square(3.5)) return false;
			for (const FOsdsStreetPiece& Q : X.B.StreetPieces) if (FVector2d::DistSquared(P, Q.P) < FMath::Square(Q.RadiusM + 1.5)) return false;
			if (!Plan->MayStand(P, 1.5, OsdsTileDetail::FGroundPlan::OffPath)) return false;
			FOsdsRoadHit Hit;
			if (X.B.Roads.FindCarriageway(P, Hit, INDEX_NONE, RoadClearM)) return false;
			for (int32 k = 0; k < 8; ++k)
			{
				const double A = UE_DOUBLE_TWO_PI * k / 8.0;
				const FVector2d D(FMath::Cos(A), FMath::Sin(A));
				if (Plan->Walls().Contains(P + D * WallClearM) || Plan->Walls().Contains(P + D * (0.5 * WallClearM)) || (X.IsWater && X.IsWater(P + D * 3.0))) return false;
			}
			return true;
		};
		int32 Cows = 0;
		for (int32 h = 0; h < Herds; ++h)
		{
			const uint32 Hh = Mix(Seed, 100u + h);
			const int32 Want = MinHerd + static_cast<int32>(Mix(Hh, 1u) % (MaxHerd - MinHerd + 1));
			const double Heading = 360.0 * Unit(Mix(Hh, 2u));
			for (int32 Try = 0; Try < 8; ++Try)
			{
				const FSpot& Spot = Spots[Mix(Hh, 10u + Try) % Spots.Num()];
				if (!Clear(Spot.Unit * X.Side, *Spot.Land)) continue;
				for (int32 k = 0; k < Want; ++k)
				{
					// A loose spiral: about 6 m between neighbours, each a little off (estimate).
					const uint32 H = Mix(Hh, 200u + 16u * k + static_cast<uint32>(Try));
					const double A = 2.399963 * k + 0.8 * Unit(Mix(H, 1u)), R = 6.0 * FMath::Sqrt(static_cast<double>(k)) + 1.5 * Unit(Mix(H, 2u));
					const FVector2d P = Spot.Unit * X.Side + FVector2d(FMath::Cos(A), FMath::Sin(A)) * R;
					if (!Clear(P, *Spot.Land)) continue;
					const FVector2d Slope((GroundZ(P + FVector2d(1.0, 0.0)) - GroundZ(P - FVector2d(1.0, 0.0))) * 0.5, (GroundZ(P + FVector2d(0.0, 1.0)) - GroundZ(P - FVector2d(0.0, 1.0))) * 0.5);
					const double Grade = Slope.Size();
					if (Grade > MaxGrade) continue;
					double Yaw = Heading + 100.0 * (Unit(Mix(H, 3u)) - 0.5); // a grazing herd mostly looks one way
					// On a slope it stands across it, so all four feet are on the ground.
					if (Grade > 0.05) Yaw = FMath::RadiansToDegrees(FMath::Atan2(Slope.X, -Slope.Y)) + (Mix(H, 4u) & 1 ? 180.0 : 0.0);
					const FVector2d Front(FMath::Cos(FMath::DegreesToRadians(Yaw)), FMath::Sin(FMath::DegreesToRadians(Yaw))), Side(-Front.Y, Front.X);
					// Its lowest foot decides: a hoof goes a little into the grass, none hangs over it.
					double Z = GroundZ(P);
					for (const double Fx : { -0.75, 0.75 }) for (const double Fy : { -0.22, 0.22 }) Z = FMath::Min(Z, GroundZ(P + Front * Fx + Side * Fy));
					const int32 Entry = OsdsStreetProps::EntryFor(TEXT("pasture_cow"), Mix(H, 5u));
					if (Entry == INDEX_NONE) return Cows;
					const FOsdsCarlaEntry& E = OsdsCarlaCatalog::Entries()[Entry];
					FOsdsPropInstance I;
					I.Entry = Entry;
					I.LocationCm = FVector(P.X * 100.0, P.Y * 100.0, Z * 100.0 - 1.0);
					I.YawDeg = static_cast<float>(Yaw + E.YawDeg);
					I.Scale = static_cast<float>(FMath::Lerp(E.MinScale, E.MaxScale, Unit(Mix(H, 6u))));
					X.B.PropInstances.Add(I);
					X.B.StreetPieces.Add({ P, 1.5, TEXT("cow"), false, true }); // no tree by rule grows through it
					Stood.Add(P);
					++Cows;
				}
				break;
			}
		}
		if (Cows > 0) UE_LOG(LogTemp, Display, TEXT("OSDS tile %d,%d: %d cows in a pasture"), X.Data.Id.X, X.Data.Id.Y, Cows);
		return Cows;
	}
}
