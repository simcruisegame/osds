// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsTileDetail.h"

#include "World/OsdsScenery.h"

#include "Knowledge/OsdsPlaceGraph.h"
#include "Knowledge/OsdsPlaceGraphSubsystem.h"
#include "Knowledge/OsdsSense.h"

#include "World/OsdsCellContext.h"
#include "World/OsdsFacade.h"
#include "OsdsTrackVenue.h"
#include "World/OsdsMaterialLayer.h"
#include "World/OsdsWallDepth.h"
#include "World/OsdsWallMix.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTracks.h"
#include "World/OsdsCarlaCatalog.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

bool OsdsWallCorner::IsOn()
{
	static const bool bOn = !FParse::Param(FCommandLine::Get(), TEXT("OsdsNoBuildingEdges"));
	return bOn;
}

namespace
{
	namespace Kind = OsdsSurfaceKind;

	// Registered at load: a tile is built on a worker thread, and a setting given at launch must find it.
	TAutoConsoleVariable<int32> CVarGroundScatter(TEXT("osds.World.GroundScatter"), 0,
		TEXT("1: grass tufts, pebbles, low shrubs and rushes within 40 m of the camera; 0 (default): none. Off: the grass map (AOsdsGrassField) covers the same need, and it cost +2.6 ms p50 in Nebraska (framecheck 2026-12-12; Big Sur +0.0)."), ECVF_Default);

	TAutoConsoleVariable<int32> CVarPalms(TEXT("osds.World.Palms"), 1,
		TEXT("1: plant palms where they grow (tiles built after the change). 0: none, for measuring their cost."));

	TAutoConsoleVariable<int32> CVarTownBuildings(TEXT("osds.World.TownBuildings"), 1,
		TEXT("1: a building with no use on the map is never a house downtown, on a shopping street or against a shop, and brick no data colours stays in brick's colours; 0: the 4.2 rules. Tiles built after the change."), ECVF_Default);

	TAutoConsoleVariable<int32> CVarStreetBoxes(TEXT("osds.World.StreetBoxes"), 1,
		TEXT("1: a small outline in town that the map marks as a bus shelter or a subway entrance stands as a roof on posts or a railed stair, and a narrow unmarked one by the kerb is left out; 0: each is a one-storey concrete building. Tiles built after the change."), ECVF_Default);

	/** A small footprint as a rectangle along its longest wall. */
	FOsdsOpenOutline RectOf(const TArray<FVector2d>& Ring)
	{
		FOsdsOpenOutline Out;
		double Longest = 0.0;
		for (int32 i = 0; i < Ring.Num(); ++i)
		{
			const FVector2d D = Ring[(i + 1) % Ring.Num()] - Ring[i];
			if (D.Size() > Longest) { Longest = D.Size(); Out.Along = D / Longest; }
		}
		const FVector2d S(-Out.Along.Y, Out.Along.X);
		FVector2d Lo(TNumericLimits<double>::Max(), TNumericLimits<double>::Max()), Hi = -Lo;
		for (const FVector2d& P : Ring)
		{
			const FVector2d Q(FVector2d::DotProduct(P, Out.Along), FVector2d::DotProduct(P, S));
			Lo = FVector2d::Min(Lo, Q);
			Hi = FVector2d::Max(Hi, Q);
		}
		const FVector2d Mid = (Lo + Hi) * 0.5;
		Out.C = Out.Along * Mid.X + S * Mid.Y;
		Out.LengthM = Hi.X - Lo.X;
		Out.WidthM = Hi.Y - Lo.Y;
		if (Out.WidthM > Out.LengthM) { Swap(Out.LengthM, Out.WidthM); Out.Along = S; }
		return Out;
	}

	/**
	 * Moves a shelter or stair whose middle, a corner or the middle of a side lies in a road as drawn (often wider than the real
	 * one) out behind the kerb, whole. False when that takes more than RoadPullMaxM: nothing may stand there.
	 */
	bool MoveOffRoads(const FOsdsRoadNetwork& Roads, FOsdsOpenOutline& O)
	{
		constexpr double ClearM = OsdsRoadSection::GutterM + OsdsRoadSection::CurbBatterM + OsdsRoadSection::CurbTopM;
		for (int32 Try = 0; Try < 4; ++Try)
		{
			TArray<FVector2d> Points = O.Corners();
			for (int32 i = 0; i < 4; ++i) Points.Add((Points[i] + Points[(i + 1) % 4]) * 0.5);
			Points.Add(O.C);
			bool bInRoad = false;
			double Furthest = 0.0;
			FVector2d Way = FVector2d::ZeroVector;
			for (const FVector2d& P : Points)
			{
				FOsdsRoadHit Hit;
				if (!Roads.FindCarriageway(P, Hit)) continue;
				bInRoad = true;
				// A junction pad has no sides: the nearest road's.
				if (!Roads.Ribbons.IsValidIndex(Hit.Ribbon) && !Roads.FindNearest(P, 16.0, Hit)) continue;
				if (!Roads.Ribbons.IsValidIndex(Hit.Ribbon) || !Roads.Ribbons[Hit.Ribbon].St.IsValidIndex(Hit.Station)) continue;
				const FVector2d Right = Roads.Ribbons[Hit.Ribbon].St[Hit.Station].R;
				const double Side = FVector2d::DotProduct(O.C - P, Right) + Hit.Lateral >= 0.0 ? 1.0 : -1.0;
				const double Depth = Hit.HalfW + ClearM - Side * Hit.Lateral;
				if (Depth > Furthest) { Furthest = Depth; Way = Right * (Side * Depth); }
			}
			if (!bInRoad) return true;
			O.MovedM += Way;
			O.C += Way;
			O.Entry += Way;
			if (Furthest <= 0.0 || O.MovedM.Size() > OsdsTileDetail::RoadPullMaxM) return false;
		}
		return false;
	}

	FVector Cm3(const FVector2d& P, double Z) { return FVector(P.X * 100.0, P.Y * 100.0, Z * 100.0); }
	FIntPoint BuildingCell(const FVector2d& PointM)
	{
		constexpr double CellM = 24.0;
		return FIntPoint(FMath::FloorToInt(PointM.X / CellM), FMath::FloorToInt(PointM.Y / CellM));
	}

	uint32 Hash(uint32 A, uint32 B) { return HashCombine(A * 2654435761u, B + 0x9E3779B9u); }
	/** 0..1 from a hash. */
	double Unit(uint32 H) { return static_cast<double>((H >> 8) & 0xFFFFFF) / 16777216.0; }

	FLinearColor Srgb(const TCHAR* Hex) { return FLinearColor::FromSRGBColor(FColor::FromHex(Hex)); }

	/**
	 * Painted exterior walls in the weather reflect at most about 72 % (luminance): new white
	 * exterior paint is LRV 80-85, and sun, salt and dirt take it down. Measured at Lummus Park
	 * (24 April 2025 photograph, same pose and hour): the sunlit white hotel fronts read a
	 * median sRGB 191 where the game's 0.88 white read 210, with the promenade concrete equal
	 * (159) in both. Colours lighter than the cap keep their hue and scale down.
	 */
	using OsdsTileDetail::MaxWallAlbedo;
	using OsdsTileDetail::MaxTrimAlbedo;
	using OsdsTileDetail::MaxTowerAlbedo;
	using OsdsTileDetail::WeatheredPaint;

	/** No corner: what every building vertex outside a wall carries in UV2 (OsdsWallCorner). */
	const FVector2D NoCorner(FOsdsMeshData::AcrossOffRoad, 0.0);

	/** Writes quads with the texture coordinates the building material reads. */
	struct FWriter
	{
		FOsdsMeshData& M;
		float Seed = 0.f;
		/** The wall's corners for the quads written now (UV2; OsdsWallCorner): set round a facade's wall panels. */
		FVector2D Corner = NoCorner;

		/** Corners in order around the quad (metres; z up), each with its UV0. */
		void Quad(const FVector3d (&P)[4], const FVector& N, const FLinearColor& C, const FVector2D (&UV)[4], float SurfaceKind) const
		{
			int32 I[4];
			// UV2 one per position: vertices other writers added (roofs) take no corner.
			while (M.UV2.Num() < M.Positions.Num()) M.UV2.Add(NoCorner);
			for (int32 k = 0; k < 4; ++k)
			{
				I[k] = M.Add(FVector(P[k].X * 100.0, P[k].Y * 100.0, P[k].Z * 100.0), N, C, UV[k], FVector2D(SurfaceKind, Seed));
				M.UV2.Add(Corner);
			}
			M.Quad(I[0], I[1], I[2], I[3], N);
		}

		/** A vertical panel on the line A->B, from Z0 to Z1, facing N2; UV0 = (along from Along0, height above Base). */
		void Panel(const FVector2d& A, const FVector2d& B, double Z0, double Z1, const FVector2d& N2, const FLinearColor& C, float SurfaceKind,
			double Along0, double Base) const
		{
			const double Len = FVector2d::Distance(A, B);
			const FVector3d P[4] = { FVector3d(A.X, A.Y, Z0), FVector3d(B.X, B.Y, Z0), FVector3d(B.X, B.Y, Z1), FVector3d(A.X, A.Y, Z1) };
			const FVector2D UV[4] = { FVector2D(Along0, Z0 - Base), FVector2D(Along0 + Len, Z0 - Base), FVector2D(Along0 + Len, Z1 - Base), FVector2D(Along0, Z1 - Base) };
			Quad(P, FVector(N2.X, N2.Y, 0.0), C, UV, SurfaceKind);
		}

		/** A horizontal quad (four corners at height Z), facing up or down. */
		void Flat(const FVector2d (&Q)[4], double Z, bool bUp, const FLinearColor& C, float SurfaceKind) const
		{
			const FVector3d P[4] = { FVector3d(Q[0].X, Q[0].Y, Z), FVector3d(Q[1].X, Q[1].Y, Z), FVector3d(Q[2].X, Q[2].Y, Z), FVector3d(Q[3].X, Q[3].Y, Z) };
			const FVector2D UV[4] = { FVector2D(Q[0].X, Q[0].Y), FVector2D(Q[1].X, Q[1].Y), FVector2D(Q[2].X, Q[2].Y), FVector2D(Q[3].X, Q[3].Y) };
			Quad(P, bUp ? FVector::UpVector : -FVector::UpVector, C, UV, SurfaceKind);
		}

		/**
		 * A box against a facade line A->B (outward N2): from Depth0 to Depth1 out of the
		 * facade, Z0 to Z1. Front, top, bottom and both ends; the back only when asked
		 * (a part that stands clear of the wall, above the roof).
		 */
		void Slab(const FVector2d& A, const FVector2d& B, const FVector2d& N2, double Depth0, double Depth1, double Z0, double Z1,
			const FLinearColor& C, float SurfaceKind, double Along0, double Base, bool bBack = false, bool bBottom = true) const
		{
			const FVector2d T = (B - A).GetSafeNormal();
			const FVector2d A0 = A + N2 * Depth0, B0 = B + N2 * Depth0, A1 = A + N2 * Depth1, B1 = B + N2 * Depth1;
			Panel(A1, B1, Z0, Z1, N2, C, SurfaceKind, Along0, Base);
			if (bBack) Panel(B0, A0, Z0, Z1, -N2, C, SurfaceKind, Along0, Base);
			Panel(A0, A1, Z0, Z1, -T, C, SurfaceKind, 0.0, Base);
			Panel(B1, B0, Z0, Z1, T, C, SurfaceKind, 0.0, Base);
			const FVector2d Q[4] = { A0, B0, B1, A1 };
			Flat(Q, Z1, true, C, SurfaceKind);
			if (bBottom) Flat(Q, Z0, false, C, SurfaceKind);
		}
	};

	/** The helper's height for a footprint with no measured or tagged height (render_height || 5). */
	bool IsUnknownHeight(double HeightM) { return FMath::Abs(HeightM - 5.0) < 1e-3; }

	/** A ring's footprint cleaned to metres, with its signed area. */
	bool FootprintMetres(const FOsdsBuildingRow& Row, double Side, TArray<FVector2d>& Ring, double& Area)
	{
		Ring.Reset();
		// The helper assigns the whole footprint to its centre tile. Keep walls at their mapped
		// positions across Seams, where clamping could create a facade across a road.
		for (const FVector2d& U : Row.Ring)
		{
			const FVector2d P = U * Side;
			if (Ring.Num() == 0 || FVector2d::Distance(Ring.Last(), P) > 0.05) Ring.Add(P);
		}
		if (Ring.Num() > 2 && FVector2d::Distance(Ring[0], Ring.Last()) < 0.05) Ring.Pop();
		if (Ring.Num() < 3) return false;
		Area = 0.0;
		for (int32 i = 0; i < Ring.Num(); ++i)
		{
			const FVector2d& P = Ring[i];
			const FVector2d& Q = Ring[(i + 1) % Ring.Num()];
			Area += P.X * Q.Y - P.Y * Q.X;
		}
		Area *= 0.5;
		return FMath::Abs(Area) >= 4.0;
	}

	bool PointInRing(const TArray<FVector2d>& Ring, const FVector2d& P)
	{
		bool bIn = false;
		for (int32 i = 0, j = Ring.Num() - 1; i < Ring.Num(); j = i++)
		{
			if ((Ring[i].Y > P.Y) != (Ring[j].Y > P.Y) &&
				P.X < (Ring[j].X - Ring[i].X) * (P.Y - Ring[i].Y) / (Ring[j].Y - Ring[i].Y) + Ring[i].X)
			{
				bIn = !bIn;
			}
		}
		return bIn;
	}

	/** True when two footprints touch, overlap or stand within GapM of each other. */
	bool RingsTouch(const TArray<FVector2d>& A, const TArray<FVector2d>& B, double GapM)
	{
		if (!FBox2d(A).ExpandBy(GapM).Intersect(FBox2d(B))) return false;
		auto Near = [GapM](const TArray<FVector2d>& Points, const TArray<FVector2d>& Ring)
		{
			for (const FVector2d& P : Points)
			{
				if (PointInRing(Ring, P)) return true;
				for (int32 i = 0; i < Ring.Num(); ++i)
				{
					if (FVector2d::DistSquared(P, FMath::ClosestPointOnSegment2D(P, Ring[i], Ring[(i + 1) % Ring.Num()])) <= GapM * GapM) return true;
				}
			}
			return false;
		};
		return Near(A, B) || Near(B, A);
	}

	/** The share (0..1) of a circle of RadiusM about At that lies on the tile (0 to Side both ways), in 32 strips. */
	double CircleShareOnTile(const FVector2d& At, double RadiusM, double Side)
	{
		constexpr int32 Strips = 32;
		double In = 0.0, All = 0.0;
		for (int32 k = 0; k < Strips; ++k)
		{
			const double Dx = RadiusM * ((k + 0.5) / Strips * 2.0 - 1.0), Half = FMath::Sqrt(RadiusM * RadiusM - Dx * Dx);
			All += 2.0 * Half;
			if (At.X + Dx >= 0.0 && At.X + Dx <= Side) In += FMath::Max(0.0, FMath::Min(At.Y + Half, Side) - FMath::Max(At.Y - Half, 0.0));
		}
		return In / All;
	}

	/** A place people shop, eat, drink or stay at: what makes a street a shopping street. */
	bool IsTradeKind(const FString& K)
	{
		static const TSet<FString> Kinds = { TEXT("lodging"), TEXT("hotel"), TEXT("motel"), TEXT("hostel"), TEXT("guest_house"), TEXT("bar"), TEXT("nightclub"), TEXT("pub"),
			TEXT("cinema"), TEXT("theatre"), TEXT("restaurant"), TEXT("cafe"), TEXT("fast_food"), TEXT("ice_cream"), TEXT("bakery"), TEXT("shop"), TEXT("clothing_store"),
			TEXT("grocery"), TEXT("supermarket"), TEXT("convenience"), TEXT("pharmacy"), TEXT("bank"), TEXT("alcohol_shop"), TEXT("hairdresser"), TEXT("beer"), TEXT("laundry") };
		return Kinds.Contains(K);
	}

	bool IsMappedHome(const FString& Use)
	{
		return Use == TEXT("single_family") || Use == TEXT("duplex") || Use == TEXT("house") || Use == TEXT("detached") || Use == TEXT("semidetached_house") || Use == TEXT("bungalow");
	}

	/**
	 * The class rank (FOsdsRoadNetwork::ClassRank) of the public street a facade faces
	 * within about 12 m, or -1 (none, or an alley or service way).
	 */
	int32 StreetRankFaced(const FOsdsRoadNetwork& Roads, const FVector2d& Mid, const FVector2d& N2)
	{
		for (const double D : { 3.0, 7.0, 11.0 })
		{
			FOsdsRoadHit Hit;
			if (Roads.FindCarriageway(Mid + N2 * D, Hit))
			{
				if (Hit.Ribbon < 0) return 0;
				return Roads.Ribbons[Hit.Ribbon].bService ? -1 : Roads.Ribbons[Hit.Ribbon].Rank;
			}
		}
		return -1;
	}

	// Ocean Drive's 1930s hotels in their restored colours (Leonard Horowitz's 1980s
	// pastel palette for the district): stucco and contrasting trim.
	const TArray<FLinearColor>& DecoWalls()
	{
		static const TArray<FLinearColor> Colours = { Srgb(TEXT("F5F1E6")), Srgb(TEXT("F3E3BD")), Srgb(TEXT("F7E39A")), Srgb(TEXT("BFE6D3")),
			Srgb(TEXT("A9DDD6")), Srgb(TEXT("F6C6C8")), Srgb(TEXT("F4B39A")), Srgb(TEXT("D2C1E8")), Srgb(TEXT("F8D2A9")), Srgb(TEXT("BCD9EE")),
			Srgb(TEXT("F5F1E6")), Srgb(TEXT("EFEBE0")) };
		return Colours;
	}
	const TArray<FLinearColor>& DecoAccents()
	{
		static const TArray<FLinearColor> Colours = { Srgb(TEXT("2F8F8A")), Srgb(TEXT("38B6C2")), Srgb(TEXT("E5739A")), Srgb(TEXT("E07A5F")),
			Srgb(TEXT("34558B")), Srgb(TEXT("F2C14E")), Srgb(TEXT("FFFFFF")), Srgb(TEXT("7FB069")), Srgb(TEXT("FFFFFF")) };
		return Colours;
	}
	/** Neon tube colours (linear, the glow's hue). */
	const TArray<FLinearColor>& NeonColours()
	{
		static const TArray<FLinearColor> Colours = { FLinearColor(1.0f, 0.12f, 0.5f), FLinearColor(0.1f, 0.75f, 1.0f), FLinearColor(0.25f, 0.35f, 1.0f),
			FLinearColor(0.2f, 1.0f, 0.45f), FLinearColor(1.0f, 0.12f, 0.08f), FLinearColor(0.65f, 0.2f, 1.0f) };
		return Colours;
	}
	// The generic palette: 12 common US exterior paints and 4 brick colours (Drive.gd).
	const TArray<FLinearColor>& GenericWalls()
	{
		static const TArray<FLinearColor> Colours = []()
		{
			TArray<FLinearColor> Out;
			for (const TCHAR* Hex : { TEXT("ece9e1"), TEXT("e2d9c4"), TEXT("c9cbc7"), TEXT("b8b1a2"), TEXT("c6b28d"), TEXT("a8b29a"),
				TEXT("a8bbc7"), TEXT("6f8293"), TEXT("e4d397"), TEXT("8d8372"), TEXT("53575a"), TEXT("b9a48a"),
				TEXT("8b4838"), TEXT("76503f"), TEXT("9f5a42"), TEXT("a98c6a") })
			{
				Out.Add(Srgb(Hex));
			}
			return Out;
		}();
		return Colours;
	}
	// Main Street's painted and brick fronts (Charleston, Savannah, the Midwest's brick rows):
	// the generic paints' warmer half, four brick reds, and the Lowcountry's pastels.
	const TArray<FLinearColor>& MainStreetWalls()
	{
		static const TArray<FLinearColor> Colours = { Srgb(TEXT("8B4838")), Srgb(TEXT("76503F")), Srgb(TEXT("9F5A42")), Srgb(TEXT("A98C6A")),
			Srgb(TEXT("E9DEC4")), Srgb(TEXT("C9D8C5")), Srgb(TEXT("E6C9A8")), Srgb(TEXT("B8C7D4")), Srgb(TEXT("F0E2B6")), Srgb(TEXT("D8B4A0")),
			Srgb(TEXT("ECE9E1")), Srgb(TEXT("8D8372")) };
		return Colours;
	}
	// Miami Beach condominiums and MiMo hotels: white and pale concrete.
	const TArray<FLinearColor>& TowerWalls()
	{
		static const TArray<FLinearColor> Colours = { Srgb(TEXT("F2F0EA")), Srgb(TEXT("E9E4D8")), Srgb(TEXT("DCD8CF")), Srgb(TEXT("F2F0EA")), Srgb(TEXT("D9E2E4")) };
		return Colours;
	}

	template <typename T>
	const T& Pick(const TArray<T>& Items, uint32 H) { return Items[H % static_cast<uint32>(Items.Num())]; }

	/**
	 * Each wall material's own colours (sRGB, as built and a few years weathered), for a building whose
	 * colour no data gives. Brick: common US face brick (red, brown, buff, a dark iron-spot); siding:
	 * white, cream, grey, sage, blue-grey, tan vinyl and painted wood; block: bare and painted CMU;
	 * stone: limestone, sandstone, granite; concrete: cast and precast; metal: factory finishes.
	 */
	const TArray<FLinearColor>& MaterialWalls(int32 Material)
	{
		static const TArray<TArray<FLinearColor>> All = []()
		{
			auto Of = [](std::initializer_list<const TCHAR*> Hex) { TArray<FLinearColor> Out; for (const TCHAR* H : Hex) Out.Add(Srgb(H)); return Out; };
			TArray<TArray<FLinearColor>> Out;
			Out.Add(GenericWalls());
			Out.Add(Of({ TEXT("8b4838"), TEXT("76503f"), TEXT("9f5a42"), TEXT("a0533c"), TEXT("7a3f33"), TEXT("6e4a3c"), TEXT("b07a58"), TEXT("c4a27c"), TEXT("5c463d"), TEXT("94604a") }));
			Out.Add(Of({ TEXT("ece9e1"), TEXT("e2d9c4"), TEXT("c9cbc7"), TEXT("a8b29a"), TEXT("a8bbc7"), TEXT("b8b1a2"), TEXT("6f8293"), TEXT("e4d397"), TEXT("d9d4c7"), TEXT("8d8a7d") }));
			Out.Add(Of({ TEXT("b4b0a6"), TEXT("c9c4b6"), TEXT("d9d3c3"), TEXT("a9a59c"), TEXT("e2dccb"), TEXT("c6b28d") }));
			Out.Add(Of({ TEXT("d8cfb8"), TEXT("c2b49a"), TEXT("a89f8f"), TEXT("b9ab8d"), TEXT("8f877a") }));
			Out.Add(Of({ TEXT("c4c1b8"), TEXT("b0ada5"), TEXT("9e9b93"), TEXT("d2cdc0") }));
			Out.Add(Of({ TEXT("e6e6e0"), TEXT("b9bdbd"), TEXT("c7b9a0"), TEXT("7d8a94"), TEXT("6f7f6a"), TEXT("a8442f") }));
			return Out;
		}();
		return All[FMath::Clamp(Material, 0, All.Num() - 1)];
	}
}

void FOsdsTileBuild::AddBuildingFootprint(TArray<FVector2d>&& RingM, double BottomM, double TopM)
{
	const FBox2d Bounds(RingM);
	const int32 Index = BuildingFootprints.Add({ MoveTemp(RingM), Bounds, BottomM, TopM });
	const FIntPoint First = BuildingCell(Bounds.Min), Last = BuildingCell(Bounds.Max);
	for (int32 Y = First.Y; Y <= Last.Y; ++Y)
	for (int32 X = First.X; X <= Last.X; ++X)
	{
		BuildingCells.Add(FIntPoint(X, Y), Index);
	}
}

bool FOsdsTileBuild::IntersectsBuilding(const FVector2d& SiteM, double RadiusM, double BaseM, double TopM) const
{
	const FVector2d Radius(RadiusM, RadiusM);
	const double RadiusSquared = FMath::Square(RadiusM);
	const FIntPoint First = BuildingCell(SiteM - Radius), Last = BuildingCell(SiteM + Radius);
	for (int32 Y = First.Y; Y <= Last.Y; ++Y)
	for (int32 X = First.X; X <= Last.X; ++X)
	{
		for (auto It = BuildingCells.CreateConstKeyIterator(FIntPoint(X, Y)); It; ++It)
		{
			const FBuildingFootprint& Building = BuildingFootprints[It.Value()];
			if (TopM < Building.BottomM || BaseM > Building.TopM || Building.BoundsM.ComputeSquaredDistanceToPoint(SiteM) > RadiusSquared) continue;
			const TArray<FVector2d>& Ring = Building.RingM;
			if (PointInRing(Ring, SiteM)) return true;
			for (int32 I = 0; I < Ring.Num(); ++I)
			{
				const FVector2d Edge = FMath::ClosestPointOnSegment2D(SiteM, Ring[I], Ring[(I + 1) % Ring.Num()]);
				if (FVector2d::DistSquared(SiteM, Edge) <= RadiusSquared) return true;
			}
		}
	}
	return false;
}

namespace OsdsTileDetail
{
	bool IsTradePlace(const FString& Kind) { return IsTradeKind(Kind); }

	bool bFitFacadeGrid = true;
	bool bWallMaterials = true;

	double TrackEdgeDistance(const FOsdsRoadNetwork& Roads, const TArray<FVector2d>& FootprintM)
	{
		double Best = TNumericLimits<double>::Max();
		if (FootprintM.Num() < 3) return Best;
		FBox2d Box(FootprintM);
		const FBox2d Near = Box.ExpandBy(RacewayGroundsM + 40.0);
		for (const FOsdsRibbon& Ribbon : Roads.Ribbons)
		{
			if (!Ribbon.bTrack) continue;
			for (const FOsdsRibbonStation& S : Ribbon.St)
			{
				if (S.bBridge || !Near.IsInside(S.C)) continue;
				double D;
				if (Box.IsInside(S.C) && PointInRing(FootprintM, S.C)) D = -S.HalfW;
				else
				{
					double D2 = TNumericLimits<double>::Max();
					for (int32 i = 0, j = FootprintM.Num() - 1; i < FootprintM.Num(); j = i++)
					{
						const FVector2d A = FootprintM[j], E = FootprintM[i] - A;
						const double T = FMath::Clamp(FVector2d::DotProduct(S.C - A, E) / FMath::Max(E.SizeSquared(), 1e-9), 0.0, 1.0);
						D2 = FMath::Min(D2, FVector2d::DistSquared(S.C, A + E * T));
					}
					D = FMath::Sqrt(D2) - S.HalfW;
				}
				Best = FMath::Min(Best, D);
			}
		}
		return Best;
	}

	double PullFootprintOffRoads(const FOsdsRoadNetwork& Roads, TArray<FVector2d>& FootprintM)
	{
		const int32 N = FootprintM.Num();
		if (N < 3) return 0.0;
		constexpr double ClearM = 0.4;
		auto AreaOf = [](const TArray<FVector2d>& R)
		{
			double A = 0.0;
			for (int32 i = 0, j = R.Num() - 1; i < R.Num(); j = i++) A += 0.5 * (R[j].X * R[i].Y - R[j].Y * R[i].X);
			return A;
		};
		FVector2d Mid = FVector2d::ZeroVector;
		for (const FVector2d& P : FootprintM) Mid += P / N;
		const double Area0 = AreaOf(FootprintM);
		// How a point leaves the road it stands in, to the side the building's middle is on; zero when it may stay.
		auto WayOut = [&](const FVector2d& P)
		{
			FOsdsRoadHit Hit;
			if (!Roads.FindCarriageway(P, Hit, INDEX_NONE, 0.1) || !Roads.Ribbons.IsValidIndex(Hit.Ribbon)) return FVector2d::ZeroVector;
			const FOsdsRibbon& Ribbon = Roads.Ribbons[Hit.Ribbon];
			if (Ribbon.bService || Ribbon.bTrack || !Ribbon.St.IsValidIndex(Hit.Station) || Ribbon.St[Hit.Station].bBridge) return FVector2d::ZeroVector;
			const FOsdsRibbonStation& S = Ribbon.St[Hit.Station];
			const double Side = FVector2d::DotProduct(Mid - P, S.R) + Hit.Lateral >= 0.0 ? 1.0 : -1.0;
			const double Depth = Hit.HalfW + ClearM - Side * Hit.Lateral;
			return Depth > 0.0 && Depth <= RoadPullMaxM ? S.R * (Side * Depth) : FVector2d::ZeroVector;
		};
		TArray<FVector2d> R = FootprintM;
		for (FVector2d& P : R) P += WayOut(P);
		// Then walls that still cross a road between their corners (a bend, or a long wall).
		for (int32 i = 0; i < N; ++i)
		{
			FVector2d& A = R[i];
			FVector2d& B = R[(i + 1) % N];
			const int32 Steps = FMath::Clamp(FMath::CeilToInt(FVector2d::Distance(A, B)), 1, 200);
			FVector2d Most = FVector2d::ZeroVector;
			for (int32 k = 1; k < Steps; ++k)
			{
				const FVector2d Out = WayOut(FMath::Lerp(A, B, static_cast<double>(k) / Steps));
				if (Out.SizeSquared() > Most.SizeSquared()) Most = Out;
			}
			A += Most;
			B += Most;
		}
		double Moved = 0.0;
		for (int32 i = 0; i < N; ++i) Moved = FMath::Max(Moved, FVector2d::Distance(R[i], FootprintM[i]));
		// A shape that folds up or loses half its floor stays as it was mapped.
		const double Area1 = AreaOf(R);
		if (Moved <= 0.0 || Moved > 2.0 * RoadPullMaxM || Area1 * Area0 <= 0.0 || FMath::Abs(Area1) < 0.5 * FMath::Abs(Area0)) return 0.0;
		FootprintM = MoveTemp(R);
		return Moved;
	}

	EBuildingRoofForm BuildingRoofFormFromFact(FName RoofFact)
	{
		if (RoofFact == FName(TEXT("roof:flat"))) return EBuildingRoofForm::Flat;
		if (RoofFact == FName(TEXT("roof:gabled"))) return EBuildingRoofForm::Gabled;
		if (RoofFact == FName(TEXT("roof:hipped")) || RoofFact == FName(TEXT("roof:hip"))) return EBuildingRoofForm::Hipped;
		return EBuildingRoofForm::Unspecified;
	}

	int32 BuildingBand(const FWallMaterialInput& In)
	{
		const FString R = In.Region.ToString(), C = In.Climate.ToString();
		if (C == TEXT("climate:arid") || C == TEXT("climate:mediterranean") || R == TEXT("region:southwest") || R == TEXT("region:california")) return Dry;
		if (C == TEXT("climate:tropical") || R == TEXT("region:florida") || R == TEXT("region:hawaii")) return Tropic;
		if (R == TEXT("region:pacific_northwest") || C == TEXT("climate:oceanic")) return Wet;
		if (R == TEXT("region:south") || C == TEXT("climate:humid_subtropical")) return South;
		if (R == TEXT("region:northeast") || R == TEXT("region:midwest") || C == TEXT("climate:humid_continental")) return North;
		if ((In.LonDeg < -114.0 && In.LatDeg < 38.0) || (In.LonDeg < -103.0 && In.LonDeg > -122.0 && In.LatDeg < 40.0)) return Dry;
		if (In.LonDeg < -116.0 && In.LatDeg >= 42.0) return Wet;
		if ((In.LatDeg < 28.5 && In.LonDeg > -83.0) || In.LonDeg < -150.0) return Tropic;
		if (In.LatDeg < 36.5 && In.LonDeg > -100.0) return South;
		return North;
	}

	/** The surveys' view of a building (OsdsWallMix). */
	static OsdsWallMix::FBuilding MixBuilding(const FWallMaterialInput& In)
	{
		using OsdsWallMix::EUse;
		OsdsWallMix::FBuilding B;
		const FString Use = In.Use.ToLower();
		auto Is = [&Use](std::initializer_list<const TCHAR*> Words) { for (const TCHAR* W : Words) if (Use.Contains(W)) return true; return false; };
		const bool bHouse = In.bHouse || Is({ TEXT("house"), TEXT("detached"), TEXT("bungalow"), TEXT("cabin"), TEXT("terrace"), TEXT("single_family"), TEXT("duplex") });
		if (In.Construction == TEXT("manufactured")) B.Use = EUse::Mobile;
		else if (Is({ TEXT("industrial"), TEXT("warehouse"), TEXT("manufactur"), TEXT("storage"), TEXT("agricultur"), TEXT("barn"), TEXT("farm_aux"), TEXT("hangar") })) B.Use = EUse::Warehouse;
		else if (bHouse && !In.bMainStreet && !In.bDowntown) B.Use = EUse::House;
		else if (Is({ TEXT("apartment"), TEXT("residential"), TEXT("dormitory"), TEXT("multi_family") })) B.Use = EUse::Flats;
		else if (Is({ TEXT("hotel"), TEXT("motel"), TEXT("lodging") })) B.Use = EUse::Lodging;
		else if (Is({ TEXT("office") }) || In.bDowntown) B.Use = EUse::Office;
		else if (In.bMainStreet || Is({ TEXT("retail"), TEXT("shop"), TEXT("supermarket"), TEXT("commercial"), TEXT("restaurant") })) B.Use = EUse::Shop;
		B.YearBuilt = In.YearBuilt;
		B.bBefore1945 = In.bBefore1945; B.bAfter1975 = In.bAfter1975;
		// A Main Street recipe is a block of 1880-1930 unless something dates it.
		if (In.bMainStreet && !In.bAfter1975 && In.YearBuilt <= 0) B.bBefore1945 = true;
		B.HeightM = In.HeightM;
		B.Construction = In.Construction;
		B.bTileRoofSeen = In.bTileRoofSeen;
		return B;
	}

	static OsdsWallMix::FPlace MixPlace(const FWallMaterialInput& In)
	{
		return { In.LatDeg, In.LonDeg, In.Climate == FName(TEXT("climate:arid")) };
	}

	int32 WallMaterialFor(const FWallMaterialInput& In, bool* bOutFromData)
	{
		using namespace OsdsWallMaterial;
		if (bOutFromData) *bOutFromData = false;
		// The Art Deco and resort towers, and glass curtain walls, keep their own looks.
		if (In.bDeco || In.bTower || In.bCurtain) return Render;
		// Data first: the building's own mapped material (OSM building:material, Wikidata P186).
		if (!In.MaterialFact.IsNone())
		{
			FString M = In.MaterialFact.ToString();
			M.RemoveFromStart(TEXT("material:"));
			int32 Found = INDEX_NONE;
			if (M.Contains(TEXT("brick"))) Found = Brick;
			else if (M.Contains(TEXT("siding")) || M == TEXT("wood") || M == TEXT("timber") || M == TEXT("weatherboard") || M == TEXT("clapboard") || M == TEXT("timber_framing")) Found = Siding;
			else if (M.Contains(TEXT("block")) || M == TEXT("cinder_block") || M == TEXT("cement_block")) Found = Block;
			else if (M.Contains(TEXT("stone")) || M == TEXT("granite") || M == TEXT("marble") || M == TEXT("limestone") || M == TEXT("sandstone")) Found = Stone;
			else if (M.Contains(TEXT("concrete"))) Found = Concrete;
			else if (M.Contains(TEXT("metal")) || M == TEXT("steel") || M == TEXT("aluminium") || M == TEXT("aluminum") || M == TEXT("copper")) Found = Metal;
			else if (M == TEXT("stucco") || M == TEXT("plaster") || M == TEXT("render") || M == TEXT("adobe")) Found = Render;
			if (Found != INDEX_NONE)
			{
				if (bOutFromData) *bOutFromData = true;
				return Found;
			}
		}
		// The rules: how US buildings of this kind are built in this part of the country (US Census
		// Survey of Construction principal exterior wall material by region, 2010s: vinyl siding the
		// North's and Pacific Northwest's houses, brick the South's, stucco the Southwest's, Florida's
		// and California's; commercial low-rise in block and render, industrial in metal and block).
		const int32 Band = BuildingBand(In);
		const FString Use = In.Use.ToLower();
		const bool bIndustrial = Use.Contains(TEXT("industrial")) || Use.Contains(TEXT("warehouse")) || Use.Contains(TEXT("manufactur")) || Use.Contains(TEXT("storage"))
			|| Use.Contains(TEXT("agricultur")) || Use.Contains(TEXT("barn")) || Use.Contains(TEXT("farm")) || Use.Contains(TEXT("hangar"));
		const bool bShed = Use.Contains(TEXT("garage")) || Use.Contains(TEXT("shed")) || Use.Contains(TEXT("carport")) || (In.AreaM2 < 45.0 && In.HeightM < 5.0);
		const bool bHouse = In.bHouse || Use == TEXT("house") || Use == TEXT("detached") || Use == TEXT("semidetached_house") || Use == TEXT("bungalow") || Use == TEXT("cabin")
			|| Use == TEXT("terrace") || Use == TEXT("farmhouse") || Use == TEXT("single_family");
		const bool bFlats = !bHouse && (Use.Contains(TEXT("apartment")) || Use == TEXT("residential") || Use == TEXT("dormitory") || Use == TEXT("multi_family"));
		const bool bBigBox = !bHouse && !bFlats && In.AreaM2 > 1500.0 && In.HeightM < 14.0;
		//                       Render Brick Siding Block Stone Concrete Metal
		using FRow = TArray<float, TFixedAllocator<7>>;
		FRow P;
		if (OsdsWallMix::IsOn() && !bShed)
		{
			// The surveys' shares by state, age and use (osds.World.WallMix); sheds keep the rules below.
			const OsdsWallMix::FShares Shares = OsdsWallMix::SharesFor(MixPlace(In), MixBuilding(In));
			float Draw = static_cast<float>(Unit(In.Hash));
			for (int32 m = 0; m < 7; ++m)
			{
				if (Draw < Shares.P[m]) return m;
				Draw -= Shares.P[m];
			}
			return Render;
		}
		auto Set = [&P](std::initializer_list<float> V) { P.Reset(); for (float F : V) P.Add(F); };
		if (bIndustrial)
		{
			if (In.bBefore1945) Set({ 0.05f, 0.60f, 0.f, 0.15f, 0.f, 0.20f, 0.f });
			else Set({ 0.f, 0.05f, 0.f, 0.40f, 0.f, 0.10f, 0.45f });
		}
		else if (bShed && !bHouse)
		{
			if (Band == Dry || Band == Tropic) Set({ 0.50f, 0.f, 0.f, 0.30f, 0.f, 0.f, 0.20f });
			else Set({ 0.10f, 0.f, 0.50f, 0.20f, 0.f, 0.f, 0.20f });
		}
		else if (bHouse && !In.Construction.IsEmpty())
		{
			// The inventory's construction class (USACE NSI, modeled per census block): a wood frame takes
			// siding, or stucco in the dry West and Florida, brick only as a veneer (more of it in the South);
			// a masonry house is brick, or block and stucco in the dry West and Florida; a manufactured home
			// vinyl siding. The shares are estimates.
			const bool bHot = Band == Dry || Band == Tropic;
			if (In.Construction == TEXT("manufactured")) Set({ 0.03f, 0.f, 0.95f, 0.f, 0.f, 0.f, 0.02f });
			else if (In.Construction == TEXT("masonry") || In.Construction == TEXT("concrete"))
			{
				if (bHot) Set({ 0.60f, 0.10f, 0.f, 0.30f, 0.f, 0.f, 0.f });
				else Set({ 0.07f, 0.78f, 0.f, 0.10f, 0.05f, 0.f, 0.f });
			}
			else if (In.Construction == TEXT("steel")) Set({ 0.10f, 0.10f, 0.30f, 0.f, 0.f, 0.f, 0.50f });
			else if (bHot) Set({ 0.80f, 0.02f, 0.16f, 0.02f, 0.f, 0.f, 0.f });
			else if (Band == South) Set({ 0.08f, 0.30f, 0.60f, 0.f, 0.02f, 0.f, 0.f });
			else Set({ 0.05f, 0.05f, 0.88f, 0.f, 0.02f, 0.f, 0.f });
		}
		else if (bHouse)
		{
			switch (Band)
			{
			// The North's houses: vinyl and other siding most, brick about one in eight (US Census Survey of
			// Construction, principal exterior wall material of new single-family homes, Northeast and
			// Midwest; the 0.12 brick share is an estimate across the older stock).
			case North: Set({ 0.08f, 0.12f, 0.76f, 0.f, 0.04f, 0.f, 0.f }); break;
			case South: Set({ 0.10f, 0.50f, 0.38f, 0.f, 0.02f, 0.f, 0.f }); break;
			case Dry: Set({ 0.80f, 0.06f, 0.12f, 0.02f, 0.f, 0.f, 0.f }); break;
			case Tropic: Set({ 0.78f, 0.06f, 0.12f, 0.04f, 0.f, 0.f, 0.f }); break;
			default: Set({ 0.10f, 0.10f, 0.78f, 0.f, 0.02f, 0.f, 0.f }); break;
			}
		}
		else if (In.bMainStreet)
		{
			if (Band == Dry) Set({ 0.50f, 0.40f, 0.f, 0.f, 0.10f, 0.f, 0.f });
			else Set({ 0.22f, 0.70f, 0.f, 0.f, 0.08f, 0.f, 0.f });
		}
		else if (In.bDowntown)
		{
			if (In.bBefore1945) Set({ 0.10f, 0.45f, 0.f, 0.f, 0.35f, 0.10f, 0.f });
			else if (In.bAfter1975) Set({ 0.20f, 0.10f, 0.f, 0.f, 0.10f, 0.60f, 0.f });
			else Set({ 0.10f, 0.30f, 0.f, 0.f, 0.20f, 0.40f, 0.f });
		}
		else if (bFlats)
		{
			switch (Band)
			{
			case North: Set({ 0.10f, 0.55f, 0.30f, 0.f, 0.f, 0.05f, 0.f }); break;
			case South: Set({ 0.20f, 0.45f, 0.30f, 0.f, 0.f, 0.05f, 0.f }); break;
			case Dry: Set({ 0.75f, 0.10f, 0.10f, 0.f, 0.f, 0.05f, 0.f }); break;
			case Tropic: Set({ 0.80f, 0.05f, 0.05f, 0.05f, 0.f, 0.05f, 0.f }); break;
			default: Set({ 0.25f, 0.15f, 0.55f, 0.f, 0.f, 0.05f, 0.f }); break;
			}
		}
		else if (bBigBox)
		{
			Set({ 0.30f, 0.10f, 0.f, 0.45f, 0.f, 0.05f, 0.10f });
		}
		else
		{
			switch (Band)
			{
			case North: Set({ 0.20f, 0.40f, 0.05f, 0.25f, 0.f, 0.10f, 0.f }); break;
			case South: Set({ 0.25f, 0.40f, 0.f, 0.25f, 0.f, 0.10f, 0.f }); break;
			case Dry: Set({ 0.60f, 0.10f, 0.f, 0.25f, 0.f, 0.05f, 0.f }); break;
			case Tropic: Set({ 0.70f, 0.f, 0.f, 0.20f, 0.f, 0.10f, 0.f }); break;
			default: Set({ 0.30f, 0.20f, 0.25f, 0.15f, 0.f, 0.10f, 0.f }); break;
			}
		}
		float Sum = 0.f;
		for (float F : P) Sum += F;
		float Draw = static_cast<float>(Unit(In.Hash)) * Sum;
		for (int32 m = 0; m < P.Num(); ++m)
		{
			if (Draw < P[m]) return m;
			Draw -= P[m];
		}
		return Render;
	}

	double FacadeGridTop(double GroundZ, double WallTop, double Storey, bool bShopFront, double BandMinM)
	{
		if (!bFitFacadeGrid) return WallTop;
		Storey = FMath::Max(Storey, 1.0);
		int32 Rows = 0;
		while (Rows < 400)
		{
			// The glass of storey number Rows (the shader's window: up to 0.68 m under the storey's
			// top, 0.45 m in a shop's ground storey).
			const double GlassTop = GroundZ + (Rows + 1) * Storey - ((bShopFront && Rows == 0) ? 0.45 : 0.68);
			if (GlassTop + BandMinM > WallTop + 1e-6) break;
			++Rows;
		}
		return FMath::Min(GroundZ + Rows * Storey, WallTop);
	}

	FLinearColor WeatheredPaint(const FLinearColor& C, float Max)
	{
		const float L = C.GetLuminance();
		if (L <= Max || L <= 0.f) return C;
		const float K = Max / L;
		return FLinearColor(C.R * K, C.G * K, C.B * K, C.A);
	}

	EBuildingStyle StyleForPlace(double LatDeg, double LonDeg)
	{
		// The district runs from about 6th Street to Dade Boulevard, Ocean Drive to Lenox Avenue;
		// South Beach's Art Deco and MiMo streets continue to the water on both sides.
		if (LatDeg > 25.763 && LatDeg < 25.800 && LonDeg > -80.146 && LonDeg < -80.125)
		{
			return EBuildingStyle::MiamiBeachDeco;
		}
		return EBuildingStyle::Generic;
	}

	bool IsCoconutPalmRegion(double LatDeg, double LonDeg)
	{
		// USDA zone 10b and warmer: Florida's southeast coast north to about Jupiter, the
		// southwest coast to about Fort Myers, the Keys; and Hawaii.
		const bool bSouthFlorida = LatDeg > 24.4 && LatDeg < 26.95 && LonDeg > -82.3 && LonDeg < -79.9;
		const bool bHawaii = LatDeg > 18.8 && LatDeg < 22.4 && LonDeg > -160.4 && LonDeg < -154.7;
		return bSouthFlorida || bHawaii;
	}

	bool IsInsideBuilding(const FOsdsTileData& Data, double Side, const FVector2d& P)
	{
		const FVector2d U = P / Side;
		for (const FOsdsBuildingRow& Row : Data.Buildings)
		{
			if (Row.Ring.Num() < 3) continue;
			FBox2d Box(ForceInit);
			for (const FVector2d& V : Row.Ring) Box += V;
			if (!Box.ExpandBy(1.5 / Side).IsInside(U)) continue;
			if (PointInRing(Row.Ring, U)) return true;
		}
		return false;
	}

	namespace
	{
		FIntPoint WallCell(const FVector2d& P) { return FIntPoint(FMath::FloorToInt(P.X / 16.0), FMath::FloorToInt(P.Y / 16.0)); }
	}

	FStandingWalls::FStandingWalls(const FContext& X)
	{
		TBitArray<> Open(false, X.Data.Buildings.Num());
		for (const FOsdsOpenOutline& O : X.B.OpenOutlines)
		{
			if (Open.IsValidIndex(O.Building)) Open[O.Building] = true;
			if (!O.Kind.IsNone()) Add(O.Corners(), false);
		}
		for (int32 b = 0; b < X.Data.Buildings.Num(); ++b)
		{
			if (Open[b] || X.Data.Buildings[b].Ring.Num() < 3) continue;
			TArray<FVector2d> Ring = X.Data.Buildings[b].Ring;
			for (FVector2d& P : Ring) P *= X.Side;
			Add(MoveTemp(Ring), X.Data.Buildings[b].MinHeightM > OverheadM || X.B.CanopyBuildings.Contains(b));
		}
	}

	void FStandingWalls::Add(TArray<FVector2d>&& RingM, bool bOverhead)
	{
		const FBox2d Box(RingM);
		const int32 Index = Rings.Add(MoveTemp(RingM));
		Boxes.Add(Box);
		Overhead.Add(bOverhead);
		const FIntPoint First = WallCell(Box.Min), Last = WallCell(Box.Max);
		for (int32 Y = First.Y; Y <= Last.Y; ++Y)
		for (int32 Xc = First.X; Xc <= Last.X; ++Xc) Cells.FindOrAdd(FIntPoint(Xc, Y)).Add(Index);
	}

	bool FStandingWalls::Contains(const FVector2d& P) const { return Find(P, false); }
	bool FStandingWalls::ContainsAtGround(const FVector2d& P) const { return Find(P, true); }

	bool FStandingWalls::Find(const FVector2d& P, bool bAtGround) const
	{
		const TArray<int32>* Near = Cells.Find(WallCell(P));
		if (!Near) return false;
		for (const int32 Index : *Near) if (!(bAtGround && Overhead[Index]) && Boxes[Index].IsInside(P) && PointInRing(Rings[Index], P)) return true;
		return false;
	}

	FGroundPlan::FGroundPlan(const FContext& X) : B(X.B), Wall(X), IsWater(X.IsWater), IsPath(X.IsPavedPath)
	{
		for (const TArray<FVector2d>& RingU : X.B.ParkingRings)
		{
			if (RingU.Num() < 3) continue;
			TArray<FVector2d>& Ring = Parking.Add_GetRef(RingU);
			for (FVector2d& P : Ring) P *= X.Side;
			ParkingBoxes.Add(FBox2d(Ring));
		}
		for (int32 d = 0; d < X.B.Drives.Num(); ++d)
		{
			const FBox2d Box = FBox2d(X.B.Drives[d].Corners()).ExpandBy(3.0); // the widest margin a caller asks with
			const FIntPoint First = WallCell(Box.Min), Last = WallCell(Box.Max);
			for (int32 Y = First.Y; Y <= Last.Y; ++Y)
			for (int32 Xc = First.X; Xc <= Last.X; ++Xc) DriveCells.FindOrAdd(FIntPoint(Xc, Y)).Add(d);
		}
		SetupMs = (FPlatformTime::Seconds() - BornS) * 1000.0;
	}

	bool FGroundPlan::OnDriveAt(const FVector2d& P, double MarginM) const
	{
		const TArray<int32>* Near = DriveCells.Find(WallCell(P));
		return Near && Near->ContainsByPredicate([&](int32 d) { return B.Drives[d].DistanceM(P) <= FMath::Min(MarginM, 3.0); });
	}

	bool FGroundPlan::OnParkingAt(const FVector2d& P) const
	{
		for (int32 k = 0; k < Parking.Num(); ++k) if (ParkingBoxes[k].IsInside(P) && PointInRing(Parking[k], P)) return true;
		return false;
	}

	FGroundPlan::FAt FGroundPlan::At(const FVector2d& P, double NearZ) const
	{
		constexpr double LevelM = 1.5; // surfaces this near are one level (the Seam Web's LevelCm, StandingHeightAt's window)
		FAt Out;
		bool bRoad = false;
		Out.HeightM = B.StandingHeightAt(P, NearZ, &bRoad);
		double OvalZ = 0.0, OvalW = 0.0;
		FOsdsRoadHit Hit;
		if (B.Roads.OvalApronAt(P, OvalZ, OvalW) && OvalW >= 0.999 && FMath::Abs(OvalZ - NearZ) < LevelM)
		{
			Out.Owner = OsdsTracks::InFromBottomEdge(*B.Roads.GetOvalFrame(), P) < 0.0 ? EGroundOwner::Track : EGroundOwner::Pit;
		}
		else if (B.Roads.FindCarriageway(P, Hit, INDEX_NONE, 0.0, MIN_int32, NearZ, LevelM, LevelM))
		{
			const FOsdsRibbon* R = B.Roads.Ribbons.IsValidIndex(Hit.Ribbon) ? &B.Roads.Ribbons[Hit.Ribbon] : nullptr;
			Out.Owner = !R || !R->bTrack ? EGroundOwner::Street : R->bPit ? EGroundOwner::Pit : EGroundOwner::Track;
		}
		else if (bRoad) Out.Owner = EGroundOwner::Street;
		else if (Wall.ContainsAtGround(P)) Out.Owner = EGroundOwner::Building;
		else if (OnDriveAt(P, 0.0)) Out.Owner = EGroundOwner::Driveway;
		else if (OnParkingAt(P)) Out.Owner = EGroundOwner::Parking;
		else if (IsWater && IsWater(P)) Out.Owner = EGroundOwner::Water;
		else if (IsPath && IsPath(P)) Out.Owner = EGroundOwner::Path;
		return Out;
	}

	const TCHAR* FGroundPlan::WhyNot(const FVector2d& P, double MarginM, uint8 Allow) const
	{
		const uint64 Started = FPlatformTime::Cycles64();
		const TCHAR* Why = Ask(P, MarginM, Allow);
		AskCycles += FPlatformTime::Cycles64() - Started;
		++Asked;
		if (Why)
		{
			TPair<const TCHAR*, int32>* Row = Refused.FindByPredicate([Why](const TPair<const TCHAR*, int32>& R) { return R.Key == Why; });
			if (!Row) Row = &Refused.Emplace_GetRef(Why, 0);
			++Row->Value;
		}
		return Why;
	}

	const TCHAR* FGroundPlan::Ask(const FVector2d& P, double MarginM, uint8 Allow) const
	{
		static const TCHAR* const Road = TEXT("road"), * const Drive = TEXT("driveway"), * const Lot = TEXT("car park");
		static const TCHAR* const InWall = TEXT("building"), * const Wet = TEXT("water"), * const Path = TEXT("path");
		if (!(Allow & NoWater) && IsWater && IsWater(P)) return Wet;
		if ((Allow & OffPath) && IsPath && IsPath(P)) return Path;
		// Any height: nothing by rule stands under a bridge either, as before.
		if (!B.Roads.CanStandAt(P, MarginM, !(Allow & AtTileEdge))) return Road;
		if (Wall.Contains(P)) return InWall;
		if (!FOsdsRoadNetwork::StandRuleOn()) return nullptr; // OSDS_NO_STAND_RULE=1
		if (!(Allow & OnDrive) && OnDriveAt(P, MarginM)) return Drive;
		if (!(Allow & OnParking) && OnParkingAt(P)) return Lot;
		// A junction's corner and a paved shoulder are road too, and in no ribbon: the faces as drawn.
		if (B.TerrainN > 0)
		{
			bool bRoad = false;
			B.StandingHeightAt(P, B.TerrainHeightAt(P), &bRoad);
			if (bRoad) return Road;
		}
		return nullptr;
	}

	int32 FGroundPlan::CountOnPaving(FString& OutFirst) const
	{
		int32 Count = 0;
		auto Look = [&](const FVector2d& P, const FString& What, bool bMapped)
		{
			const EGroundOwner Owner = At(P, B.TerrainHeightAt(P)).Owner;
			const bool bOwn = Owner == EGroundOwner::Driveway || Owner == EGroundOwner::Parking;
			if (Owner < EGroundOwner::Parking || Owner > EGroundOwner::Track || (bMapped && bOwn)) return;
			if (Count++ == 0) OutFirst = FString::Printf(TEXT("%s at (%.1f, %.1f) m on %s"), *What, P.X, P.Y, Owner == EGroundOwner::Driveway ? TEXT("a driveway") : Owner == EGroundOwner::Parking ? TEXT("a car park") : TEXT("a road"));
		};
		for (const FOsdsStreetPiece& Q : B.StreetPieces) if (Q.Kind != TEXT("driveway")) Look(Q.P, Q.Kind.ToString(), Q.bMapped);
		for (const FVector& P : B.SignPointsCm) Look(FVector2d(P.X, P.Y) * 0.01, TEXT("sign"), false);
		for (const FVector& P : B.LampBasesCm) Look(FVector2d(P.X, P.Y) * 0.01, TEXT("lamp"), true); // the map puts lamps in car parks
		for (const FOsdsPalmInstance& I : B.PalmInstances) Look(FVector2d(I.LocationCm.X, I.LocationCm.Y) * 0.01, TEXT("palm"), false);
		return Count;
	}

	void FGroundPlan::Log() const
	{
		FString First, Why;
		const int32 Bad = CountOnPaving(First);
		for (const TPair<const TCHAR*, int32>& R : Refused) Why += FString::Printf(TEXT(", %s %d"), R.Key, R.Value);
		UE_LOG(LogTemp, Display, TEXT("OSDS tile %s: ground plan: %.1f ms to set up, %.1f ms for %d questions (refused%s); %d things on paving%s%s"), *OsdsTileName(B.Tile), SetupMs,
			FPlatformTime::ToMilliseconds64(AskCycles), Asked, Why.IsEmpty() ? TEXT(" none") : *Why, Bad, Bad ? TEXT(", first a ") : TEXT(""), *First);
	}

	TSharedRef<const FGroundPlan> GroundPlan(const FContext& X)
	{
		if (X.Plan.IsValid()) return X.Plan.ToSharedRef();
		const TSharedRef<FGroundPlan> Own = MakeShared<FGroundPlan>(X);
		return Own;
	}

	FSignStyle SignStyleFor(const FString& K)
	{
		FSignStyle S;
		if (K == TEXT("lodging") || K == TEXT("hotel") || K == TEXT("motel") || K == TEXT("hostel") || K == TEXT("guest_house"))
		{
			S.Rank = 3; S.bNeon = true; S.bHotel = true;
		}
		else if (K == TEXT("bar") || K == TEXT("nightclub") || K == TEXT("pub") || K == TEXT("cinema") || K == TEXT("theatre"))
		{
			S.Rank = 2; S.bNeon = true;
		}
		else
		{
			static const TSet<FString> Painted = { TEXT("restaurant"), TEXT("cafe"), TEXT("fast_food"), TEXT("ice_cream"), TEXT("bakery"),
				TEXT("shop"), TEXT("clothing_store"), TEXT("grocery"), TEXT("supermarket"), TEXT("convenience"), TEXT("pharmacy"), TEXT("bank"),
				TEXT("alcohol_shop"), TEXT("art_gallery"), TEXT("museum"), TEXT("hairdresser"), TEXT("bicycle_rental"), TEXT("beer"),
				TEXT("laundry"), TEXT("office"), TEXT("library"), TEXT("post"), TEXT("post_office"), TEXT("fire_station"), TEXT("police"),
				TEXT("town_hall"), TEXT("hospital"), TEXT("doctors"), TEXT("veterinary"), TEXT("yoga"), TEXT("boxing"), TEXT("car"),
				TEXT("bicycle"), TEXT("fuel"), TEXT("school"), TEXT("college"), TEXT("sports_centre") };
			if (Painted.Contains(K)) S.Rank = 1;
		}
		return S;
	}

	FString SignText(const FString& Name, bool bHotel)
	{
		FString T = Name;
		// A branch or location tail after a separator.
		for (const TCHAR* Sep : { TEXT(" | "), TEXT(" - "), TEXT(" – "), TEXT(" @ "), TEXT(" (") })
		{
			const int32 At = T.Find(Sep);
			if (At > 0) T.LeftInline(At);
		}
		// Words that name the area rather than the place.
		const TCHAR* Tails[] = { TEXT(" South Beach"), TEXT(" Miami Beach"), TEXT(" Miami"), TEXT(" Ocean Drive"), TEXT(" Collins Avenue"),
			TEXT(" Downtown"), TEXT(" Beach Front"), TEXT(" Beachfront") };
		const TCHAR* HotelWords[] = { TEXT(" Hotel"), TEXT(" Hotels"), TEXT(" Resort"), TEXT(" & Spa"), TEXT(" and Spa"), TEXT(" Suites"), TEXT(" Inn") };
		for (int32 Pass = 0; Pass < 3; ++Pass)
		{
			for (const TCHAR* Tail : Tails)
			{
				if (T.EndsWith(Tail, ESearchCase::IgnoreCase) && T.Len() > FCString::Strlen(Tail) + 2) T.LeftChopInline(FCString::Strlen(Tail));
			}
			if (bHotel)
			{
				for (const TCHAR* W : HotelWords)
				{
					if (T.EndsWith(W, ESearchCase::IgnoreCase) && T.Len() > FCString::Strlen(W) + 2) T.LeftChopInline(FCString::Strlen(W));
				}
			}
			T.TrimStartAndEndInline();
		}
		if (bHotel && T.StartsWith(TEXT("Hotel "), ESearchCase::IgnoreCase) && T.Len() > 8) T.RightChopInline(6);
		T.TrimStartAndEndInline();
		// Long names keep their first words.
		while (T.Len() > 22)
		{
			int32 Space = INDEX_NONE;
			if (!T.FindLastChar(TEXT(' '), Space) || Space < 4) { T.LeftInline(22); break; }
			T.LeftInline(Space);
		}
		return bHotel ? T.ToUpper() : T;
	}

	void RoundCorners(const TArray<FVector2d>& Ring, double Sign, const TArray<bool>& Front, const TArray<bool>& Keep, double MaxRadiusM,
		TArray<FVector2d>& OutRing, TArray<int32>& OutSource)
	{
		const int32 N = Ring.Num();
		OutRing.Reset();
		OutSource.Reset();
		auto Dir = [&](int32 i) { return (Ring[(i + 1) % N] - Ring[i]).GetSafeNormal(); };
		auto Len = [&](int32 i) { return FVector2d::Distance(Ring[i], Ring[(i + 1) % N]); };
		auto Normal = [&](int32 i) { const FVector2d D = Dir(i); return FVector2d(D.Y, -D.X) * Sign; };
		constexpr int32 Segments = 4;
		for (int32 i = 0; i < N; ++i)
		{
			const int32 Prev = (i + N - 1) % N;
			const FVector2d D0 = Dir(Prev), D1 = Dir(i);
			const FVector2d N0 = Normal(Prev), N1 = Normal(i);
			// Convex (the next edge turns in), near square (45-135 degrees), on a street front,
			// both sides long enough, and neither side kept sharp (a porch's corners).
			const bool bConvex = FVector2d::DotProduct(D1, N0) < -0.7;
			const double Turn = FMath::Acos(FMath::Clamp(FVector2d::DotProduct(D0, D1), -1.0, 1.0));
			const double Short = FMath::Min(Len(Prev), Len(i));
			const bool bRound = bConvex && Turn > FMath::DegreesToRadians(45.0) && Turn < FMath::DegreesToRadians(135.0)
				&& (Front[Prev] || Front[i]) && !Keep[Prev] && !Keep[i] && Short >= 5.0;
			if (!bRound)
			{
				OutRing.Add(Ring[i]);
				OutSource.Add(i);
				continue;
			}
			const double Radius = FMath::Min(MaxRadiusM, 0.22 * Short);
			const double Tangent = Radius * FMath::Tan(0.5 * Turn);
			const FVector2d P0 = Ring[i] - D0 * Tangent;
			const FVector2d Centre = P0 - N0 * Radius;
			const double A0 = FMath::Atan2(N0.Y, N0.X);
			double Delta = FMath::Atan2(N1.Y, N1.X) - A0;
			while (Delta > UE_DOUBLE_PI) Delta -= UE_DOUBLE_TWO_PI;
			while (Delta < -UE_DOUBLE_PI) Delta += UE_DOUBLE_TWO_PI;
			for (int32 k = 0; k <= Segments; ++k)
			{
				const double A = A0 + Delta * k / Segments;
				OutRing.Add(Centre + FVector2d(FMath::Cos(A), FMath::Sin(A)) * Radius);
				OutSource.Add(k < Segments ? INDEX_NONE : i); // the arc's chords, then the edge on from P1
			}
		}
	}

	/** A colour off a photograph, held to what roofs are: saturation 0.45 and albedo 0.04 to 0.60 at most. */
	static FLinearColor RoofAlbedo(FLinearColor Col)
	{
		const float L = FMath::Max(0.2126f * Col.R + 0.7152f * Col.G + 0.0722f * Col.B, 1e-4f);
		const float Mx = FMath::Max3(Col.R, Col.G, Col.B), Mn = FMath::Min3(Col.R, Col.G, Col.B);
		const float Sat = (Mx - Mn) / FMath::Max(Mx, 1e-4f);
		if (Sat > 0.45f)
		{
			// Toward grey at the same luminance by the exact factor that leaves saturation 0.45:
			// with c' = L + k (c - L), (max' - min') / max' = s gives k = s L / ((max - min) - s (max - L)).
			const float Den = (Mx - Mn) - 0.45f * (Mx - L);
			const float K = Den > 1e-6f ? FMath::Clamp(0.45f * L / Den, 0.0f, 1.0f) : 0.0f;
			Col = FLinearColor(L, L, L) + (Col - FLinearColor(L, L, L)) * K;
		}
		Col *= FMath::Clamp(L, 0.04f, 0.60f) / L;
		Col.A = 1.0f;
		return Col;
	}

	enum class ERoofRead : uint8 { TooSmall, Hidden, Seen };

	/**
	 * A roof in the tile's own photograph: well inside its outline (the picture leans and the outline is off by a
	 * little), no leaves, and neither the dark part (shade) nor the glare. The limits are (estimate).
	 */
	static ERoofRead RoofColourSharp(const FOsdsAerialImage& A, double Side, const TArray<FVector2d>& Ring, FLinearColor& Out)
	{
		if (A.Width < 512 || A.Height != A.Width || A.Pixels.Num() != A.Width * A.Height || Ring.Num() < 3) return ERoofRead::TooSmall;
		constexpr double EdgeM = 1.2;
		const double PxM = Side / A.Width;
		const FBox2d Box(Ring);
		const int32 X0 = FMath::Max(0, FMath::FloorToInt(Box.Min.X / PxM)), X1 = FMath::Min(A.Width - 1, FMath::CeilToInt(Box.Max.X / PxM));
		const int32 Y0 = FMath::Max(0, FMath::FloorToInt(Box.Min.Y / PxM)), Y1 = FMath::Min(A.Height - 1, FMath::CeilToInt(Box.Max.Y / PxM));
		if (X1 <= X0 || Y1 <= Y0) return ERoofRead::TooSmall;
		// About 900 looks a roof, however big: a tile has a thousand roofs.
		const int32 Step = FMath::Max(1, FMath::FloorToInt(FMath::Sqrt((X1 - X0 + 1.0) * (Y1 - Y0 + 1.0) / 900.0)));
		TArray<TPair<float, FLinearColor>> In;
		int32 All = 0;
		for (int32 py = Y0; py <= Y1; py += Step)
		for (int32 px = X0; px <= X1; px += Step)
		{
			const FVector2d P((px + 0.5) * PxM, (py + 0.5) * PxM);
			if (!PointInRing(Ring, P)) continue;
			bool bEdge = false;
			for (int32 i = 0; i < Ring.Num() && !bEdge; ++i) bEdge = FVector2d::DistSquared(P, FMath::ClosestPointOnSegment2D(P, Ring[i], Ring[(i + 1) % Ring.Num()])) < EdgeM * EdgeM;
			if (bEdge) continue;
			++All;
			const FColor& C = A.Pixels[py * A.Width + px];
			if (2 * C.G - C.R - C.B > 18) continue; // leaves and grass: greener than any common roofing
			const FLinearColor L = FLinearColor::FromSRGBColor(C);
			In.Add({ L.GetLuminance(), L });
		}
		if (All < 24) return ERoofRead::TooSmall;
		if (In.Num() < 12 || In.Num() * 5 < All * 2) return ERoofRead::Hidden;
		In.Sort([](const TPair<float, FLinearColor>& L, const TPair<float, FLinearColor>& R) { return L.Key < R.Key; });
		// The darkest third is where shade is, the top tenth where skylights and glare are.
		const int32 From = In.Num() / 3, To = FMath::Max(From + 1, In.Num() * 9 / 10);
		TArray<float> V[3];
		for (int32 i = From; i < To; ++i) { V[0].Add(In[i].Value.R); V[1].Add(In[i].Value.G); V[2].Add(In[i].Value.B); }
		for (TArray<float>& C : V) C.Sort();
		const int32 Mid = V[0].Num() / 2;
		Out = FLinearColor(V[0][Mid], V[1][Mid], V[2][Mid], 1.f);
		return ERoofRead::Seen;
	}

	bool RoofColourFromAerial(const FContext& X, const TArray<FVector2d>& Ring, FLinearColor& OutColour)
	{
		// The tile's own source photograph where it is here (0.3-0.6 m a pixel); the blurred one else.
		if (X.RoofPhoto)
		{
			FLinearColor Sharp;
			const ERoofRead Read = RoofColourSharp(*X.RoofPhoto, X.Side, Ring, Sharp);
			if (Read == ERoofRead::Seen) { OutColour = RoofAlbedo(Sharp); return true; }
			if (Read == ERoofRead::Hidden) return false; // trees over it: the blurred picture shows the same leaves
		}
		const FOsdsAerialImage* A = X.Aerial;
		if (!A || A->Width <= 0 || Ring.Num() < 3) return false;
		const FIntPoint Z14 = OsdsGeo::AerialTileOf(X.Data.Id);
		const FVector2d CellUnit(X.Data.Id.X - Z14.X * 4, X.Data.Id.Y - Z14.Y * 4);
		const double PxM = X.Side * 4.0 / A->Width; // metres a pixel
		FBox2d Box(Ring);
		const int32 X0 = FMath::Max(0, FMath::FloorToInt(((Box.Min.X / X.Side) + CellUnit.X) / 4.0 * A->Width));
		const int32 X1 = FMath::Min(A->Width - 1, FMath::CeilToInt(((Box.Max.X / X.Side) + CellUnit.X) / 4.0 * A->Width));
		const int32 Y0 = FMath::Max(0, FMath::FloorToInt(((Box.Min.Y / X.Side) + CellUnit.Y) / 4.0 * A->Height));
		const int32 Y1 = FMath::Min(A->Height - 1, FMath::CeilToInt(((Box.Max.Y / X.Side) + CellUnit.Y) / 4.0 * A->Height));
		TArray<FLinearColor> In;
		for (int32 py = Y0; py <= Y1; ++py)
		for (int32 px = X0; px <= X1; ++px)
		{
			const FVector2d P(((px + 0.5) / A->Width * 4.0 - CellUnit.X) * X.Side, ((py + 0.5) / A->Height * 4.0 - CellUnit.Y) * X.Side);
			if (!PointInRing(Ring, P)) continue;
			double Edge = 1e9;
			for (int32 i = 0; i < Ring.Num(); ++i) Edge = FMath::Min(Edge, FVector2d::Distance(P, FMath::ClosestPointOnSegment2D(P, Ring[i], Ring[(i + 1) % Ring.Num()])));
			if (Edge < 0.5 * PxM) continue;
			In.Add(FLinearColor::FromSRGBColor(A->Pixels[py * A->Width + px]));
		}
		if (In.Num() < 6) return false;
		auto Median = [&In](int32 C) { TArray<float> V; for (const FLinearColor& L : In) V.Add(C == 0 ? L.R : C == 1 ? L.G : L.B); V.Sort(); return V[V.Num() / 2]; };
		OutColour = RoofAlbedo(FLinearColor(Median(0), Median(1), Median(2), 1.0f));
		return true;
	}

	FLinearColor ResolveRoofColour(const FContext& Context, const TArray<FVector2d>& RingM, const FString& Mapped, bool bAllowAerial, const FLinearColor& Fallback)
	{
		FLinearColor Seen;
		if (bAllowAerial && RoofColourFromAerial(Context, RingM, Seen)) return Seen;
		FLinearColor Tagged;
		return OsdsPlaceGraph::ParseColour(Mapped, Tagged) ? Tagged : Fallback;
	}

	void RoofWings(const TArray<FVector2d>& RingM, const FVector2d& U, const FVector2d& V, TArray<FRoofWing>& OutWings,
		double CellM, double MinSideM, int32 MaxWings)
	{
		OutWings.Reset();
		const int32 N = RingM.Num();
		if (N < 3 || MaxWings <= 0) return;
		// The outline in the frame (U, V), its box and its area.
		TArray<FVector2d> P;
		P.Reserve(N);
		double OutlineArea = 0.0;
		for (const FVector2d& Q : RingM) P.Add(FVector2d(FVector2d::DotProduct(Q, U), FVector2d::DotProduct(Q, V)));
		const FBox2d Box(P);
		for (int32 i = 0; i < N; ++i) OutlineArea += P[i].X * P[(i + 1) % N].Y - P[(i + 1) % N].X * P[i].Y;
		OutlineArea = 0.5 * FMath::Abs(OutlineArea);
		const FVector2d Ext = Box.GetSize();
		if (OutlineArea <= 0.0 || Ext.X <= 0.0 || Ext.Y <= 0.0) return;
		// At most 200 cells a side (estimate: about 40,000 cells, a fraction of a millisecond a footprint).
		constexpr int32 MaxCells = 200;
		const double Cell = FMath::Max3(CellM, Ext.X / MaxCells, Ext.Y / MaxCells);
		const int32 NU = FMath::Max(1, FMath::RoundToInt(Ext.X / Cell + 0.4999));
		const int32 NV = FMath::Max(1, FMath::RoundToInt(Ext.Y / Cell + 0.4999));
		const int32 MinCells = FMath::Max(1, FMath::CeilToInt(MinSideM / Cell - 1e-6));
		if (NU < MinCells || NV < MinCells) return;

		// Cells whose centre is inside the outline, one scan line a row (even-odd crossings).
		// 0 outside, 1 inside and free, 2 inside and under a wing already.
		TArray<uint8> Cells;
		Cells.SetNumZeroed(NU * NV);
		TArray<double> Cross;
		for (int32 j = 0; j < NV; ++j)
		{
			const double Vc = Box.Min.Y + (j + 0.5) * Cell;
			Cross.Reset();
			for (int32 i = 0; i < N; ++i)
			{
				const FVector2d& A = P[i];
				const FVector2d& C = P[(i + 1) % N];
				if ((A.Y <= Vc) != (C.Y <= Vc)) Cross.Add(A.X + (Vc - A.Y) / (C.Y - A.Y) * (C.X - A.X));
			}
			Cross.Sort();
			for (int32 k = 0; k + 1 < Cross.Num(); k += 2)
			{
				const int32 I0 = FMath::Max(0, FMath::CeilToInt((Cross[k] - Box.Min.X) / Cell - 0.5));
				const int32 I1 = FMath::Min(NU - 1, FMath::FloorToInt((Cross[k + 1] - Box.Min.X) / Cell - 0.5));
				for (int32 i = I0; i <= I1; ++i) Cells[j * NU + i] = 1;
			}
		}
		auto At = [&](int32 i, int32 j) -> uint8& { return Cells[j * NU + i]; };

		const double MinArea = OutlineArea / 12.0;
		TArray<int32> Height, Stack;
		Height.SetNumZeroed(NU);
		Stack.Reserve(NU + 1);
		while (OutWings.Num() < MaxWings)
		{
			// The largest rectangle of free cells with both sides MinCells or more: every maximal
			// rectangle is a bar of the histogram of free cells over some row at its widest span.
			int64 BestArea = 0;
			int32 B0 = 0, B1 = -1, BJ0 = 0, BJ1 = -1;
			for (int32 i = 0; i < NU; ++i) Height[i] = 0;
			for (int32 j = 0; j < NV; ++j)
			{
				for (int32 i = 0; i < NU; ++i) Height[i] = At(i, j) == 1 ? Height[i] + 1 : 0;
				Stack.Reset();
				for (int32 i = 0; i <= NU; ++i)
				{
					const int32 Hi = i < NU ? Height[i] : 0;
					while (Stack.Num() > 0 && Height[Stack.Last()] >= Hi)
					{
						const int32 Top = Stack.Pop(EAllowShrinking::No);
						const int32 Hb = Height[Top];
						const int32 Left = Stack.Num() > 0 ? Stack.Last() + 1 : 0;
						const int32 Width = i - Left;
						if (Hb >= MinCells && Width >= MinCells && int64(Hb) * Width > BestArea)
						{
							BestArea = int64(Hb) * Width;
							B0 = Left; B1 = i - 1; BJ0 = j - Hb + 1; BJ1 = j;
						}
					}
					Stack.Add(i);
				}
			}
			if (BestArea <= 0 || BestArea * Cell * Cell < MinArea) break;
			for (int32 j = BJ0; j <= BJ1; ++j)
			for (int32 i = B0; i <= B1; ++i) At(i, j) = 2;
			// A later wing runs on into the roof already there, half its own width at most, so its
			// gable meets the other roof's slope (same pitch) in a valley instead of standing beside it.
			int32 E0 = B0, E1 = B1, EJ0 = BJ0, EJ1 = BJ1;
			if (OutWings.Num() > 0)
			{
				const int32 Reach = FMath::FloorToInt(0.5 * FMath::Min(B1 - B0 + 1, BJ1 - BJ0 + 1));
				auto Covered = [&](int32 i0, int32 i1, int32 j0, int32 j1)
				{
					if (i0 < 0 || j0 < 0 || i1 >= NU || j1 >= NV) return false;
					for (int32 j = j0; j <= j1; ++j)
					for (int32 i = i0; i <= i1; ++i) if (At(i, j) != 2) return false;
					return true;
				};
				for (int32 s = 0; s < Reach && Covered(E0 - 1, E0 - 1, BJ0, BJ1); ++s) --E0;
				for (int32 s = 0; s < Reach && Covered(E1 + 1, E1 + 1, BJ0, BJ1); ++s) ++E1;
				for (int32 s = 0; s < Reach && Covered(B0, B1, EJ0 - 1, EJ0 - 1); ++s) --EJ0;
				for (int32 s = 0; s < Reach && Covered(B0, B1, EJ1 + 1, EJ1 + 1); ++s) ++EJ1;
			}
			FRoofWing& Wg = OutWings.AddDefaulted_GetRef();
			Wg.U0 = Box.Min.X + E0 * Cell; Wg.U1 = Box.Min.X + (E1 + 1) * Cell;
			Wg.V0 = Box.Min.Y + EJ0 * Cell; Wg.V1 = Box.Min.Y + (EJ1 + 1) * Cell;
		}
	}

	/**
	 * Which footprints are a fuel station's canopy. OpenStreetMap draws the canopy as a building on the ground, and the tiles
	 * give it no height, so it was built as a solid block. Measured over 264 cached map tiles (510 stations, 2026-12-19): the
	 * station's point stands on one footprint of 130-560 m2, and the shop, when mapped, is a second one 20-40 m away.
	 * A lone footprint counts only when it is as long and narrow as a canopy (1.7 to 1, at most 16 m deep: estimates); else it
	 * may be the shop itself. A building with a surveyed height over 8 m, or one mapped as something else, is left alone.
	 */
	TBitArray<> FuelCanopies(const FOsdsTileData& Data, double Side, const TArray<TArray<FVector2d>>& Rings, const TArray<double>& Areas)
	{
		TBitArray<> Out(false, Rings.Num());
		auto CentreOf = [&Rings](int32 b)
		{
			FVector2d C = FVector2d::ZeroVector;
			for (const FVector2d& P : Rings[b]) C += P;
			return C / Rings[b].Num();
		};
		for (const FVector2d& UnitPoint : Data.FuelStations)
		{
			const FVector2d P = UnitPoint * Side;
			int32 Best = INDEX_NONE;
			double BestD = 12.0;
			bool bShop = false;
			for (int32 b = 0; b < Rings.Num(); ++b)
			{
				if (Rings[b].Num() < 3 || Data.Buildings[b].MinHeightM > 0.5) continue;
				const double D = FVector2d::Distance(CentreOf(b), P);
				if (D < BestD) { BestD = D; Best = b; }
				bShop |= D >= 15.0 && D < 50.0 && FMath::Abs(Areas[b]) >= 50.0;
			}
			if (Best == INDEX_NONE) continue;
			const FOsdsBuildingRow& Row = Data.Buildings[Best];
			const double Area = FMath::Abs(Areas[Best]);
			if (Rings[Best].Num() < 4 || Rings[Best].Num() > 8 || Area < 45.0 || Area > 900.0 || Row.Stories > 1 || (Row.bHeightMeasured && Row.HeightM > 8.0)) continue;
			if (Row.Use == TEXT("single_family") || Row.Use == TEXT("duplex") || Row.Use == TEXT("multi_family") || Row.Use == TEXT("house")
				|| Row.Use == TEXT("apartments") || Row.Use == TEXT("retail")) continue;
			double Long = 0.0;
			const TArray<FVector2d>& R = Rings[Best];
			for (int32 i = 0; i < R.Num(); ++i) Long = FMath::Max(Long, FVector2d::Distance(R[i], R[(i + 1) % R.Num()]));
			const double Deep = Area / FMath::Max(Long, 1.0);
			if (!bShop && (Long < 1.7 * Deep || Deep > 16.0)) continue;
			Out[Best] = true;
		}
		return Out;
	}

	/**
	 * A fuel station's forecourt: the canopy on its columns, its lights, the pump islands under it, and a price sign by the
	 * road. Sizes are estimates from ordinary US stations: 4.6 m clear under the canopy, a 0.95 m fascia, an island every
	 * 8.5 m. The name is the map's, in plain letters; the stripe's colour comes from the name, never a brand's livery or mark.
	 */
	void BuildFuelStation(const FContext& X, const TArray<TArray<FVector2d>>& Rings, int32 Index, const FString& Name, uint32 H)
	{
		FOsdsTileBuild& B = X.B;
		const FOsdsRoadNetwork& Roads = B.Roads;
		FOsdsMeshData& Mesh = B.Layer(EOsdsTileLayer::Building);
		const TArray<FVector2d>& Ring = Rings[Index];
		const int32 N = Ring.Num();
		auto GroundAt = [&](const FVector2d& P) { return B.TerrainN > 0 ? B.TerrainHeightAt(P) : X.Data.HeightAtUnit(P / X.Side); };
		const FWriter W{ Mesh, static_cast<float>(Unit(Hash(H, 7))) };
		int32 LongEdge = 0;
		double Long = 0.0, High = -TNumericLimits<double>::Max();
		FVector2d Centre = FVector2d::ZeroVector;
		for (int32 i = 0; i < N; ++i)
		{
			const double L = FVector2d::Distance(Ring[i], Ring[(i + 1) % N]);
			if (L > Long) { Long = L; LongEdge = i; }
			Centre += Ring[i] / N;
			High = FMath::Max(High, GroundAt(Ring[i]));
		}
		const FVector2d T = (Ring[(LongEdge + 1) % N] - Ring[LongEdge]).GetSafeNormal(), V(-T.Y, T.X);
		double U0 = 0.0, U1 = 0.0, V0 = 0.0, V1 = 0.0;
		for (const FVector2d& P : Ring)
		{
			const double U = (P - Centre) | T, Q = (P - Centre) | V;
			U0 = FMath::Min(U0, U); U1 = FMath::Max(U1, U); V0 = FMath::Min(V0, Q); V1 = FMath::Max(V1, Q);
		}
		Centre += T * (0.5 * (U0 + U1)) + V * (0.5 * (V0 + V1));
		const double HalfL = 0.5 * (U1 - U0), HalfW = 0.5 * (V1 - V0);
		const double Clear = High + 4.6, Top = Clear + 0.95;

		const FLinearColor White = Srgb(TEXT("DDDCD6")), Steel = Srgb(TEXT("B9BBBA")), Dark = Srgb(TEXT("26282A")), Kerb = Srgb(TEXT("A9A69E")), Guard = Srgb(TEXT("C9A227"));
		const FLinearColor Stripes[] = { Srgb(TEXT("9A2F2B")), Srgb(TEXT("2B4F7D")), Srgb(TEXT("2F6B47")), Srgb(TEXT("B5702A")), Srgb(TEXT("4A4F55")) };
		const FLinearColor Stripe = Stripes[(Name.IsEmpty() ? H : GetTypeHash(Name)) % UE_ARRAY_COUNT(Stripes)];
		auto Block = [&](const FVector2d& C, double AlongM, double AcrossM, double Z0, double Z1, const FLinearColor& Colour, float SurfaceKind)
		{
			W.Slab(C - T * AlongM, C + T * AlongM, V, -AcrossM, AcrossM, Z0, Z1, Colour, SurfaceKind, 0.0, Z0, true, true);
		};

		// The fascia round the mapped outline, with its stripe, the roof and the soffit.
		for (int32 i = 0; i < N; ++i)
		{
			const FVector2d A = Ring[i], C = Ring[(i + 1) % N], E = (C - A).GetSafeNormal();
			FVector2d Out(E.Y, -E.X);
			if ((((A + C) * 0.5 - Centre) | Out) < 0.0) Out = -Out;
			W.Panel(A, C, Clear, Top, Out, White, Kind::Trim, 0.0, Clear - 2.0);
			W.Panel(A + Out * 0.03, C + Out * 0.03, Clear + 0.05, Clear + 0.3, Out, Stripe, Kind::Trim, 0.0, Clear - 2.0);
		}
		for (const bool bUp : { true, false })
		{
			const FVector Nrm = bUp ? FVector::UpVector : -FVector::UpVector;
			const double Z = bUp ? Top : Clear;
			const float Surface = bUp ? Kind::Roof : Kind::Trim;
			const int32 Hub = Mesh.Add(Cm3(Centre, Z), Nrm, White, FVector2D(Centre.X, Centre.Y), FVector2D(Surface, W.Seed));
			for (const FVector2d& P : Ring) Mesh.Add(Cm3(P, Z), Nrm, White, FVector2D(P.X, P.Y), FVector2D(Surface, W.Seed));
			for (int32 i = 0; i < N; ++i) Mesh.Tri(Hub, Hub + 1 + i, Hub + 1 + (i + 1) % N, Nrm);
		}

		// Islands across the canopy, cars on both sides; none on a mapped driveway.
		const int32 NU = FMath::Clamp(FMath::RoundToInt(2.0 * HalfL / 8.5), 1, 8), NV = HalfW > 7.5 ? 2 : 1;
		const double Reach = FMath::Min(0.62 * HalfW / NV, 2.6);
		int32 Columns = 0;
		for (int32 iu = 0; iu < NU; ++iu)
		for (int32 iv = 0; iv < NV; ++iv)
		{
			const double U = HalfL * ((2.0 * iu + 1.0) / NU - 1.0), Q = HalfW * ((2.0 * iv + 1.0) / NV - 1.0);
			for (const double Su : { -2.1, 2.1 })
			{
				const FVector2d L = Centre + T * (U + Su) + V * Q;
				const FVector2d Lens[4] = { L - T * 0.3 - V * 0.3, L + T * 0.3 - V * 0.3, L + T * 0.3 + V * 0.3, L - T * 0.3 + V * 0.3 };
				W.Flat(Lens, Clear - 0.02, false, White, Kind::LampGlass);
			}
			FVector2d C = Centre + T * U + V * Q;
			auto Blocked = [&](const FVector2d& At)
			{
				FOsdsRoadHit Hit;
				return Roads.FindCarriageway(At, Hit, INDEX_NONE, 0.8) || Roads.FindCarriageway(At + V * Reach, Hit, INDEX_NONE, 0.8) || Roads.FindCarriageway(At - V * Reach, Hit, INDEX_NONE, 0.8);
			};
			bool bFits = false;
			for (const double Shift : { 0.0, 2.0, -2.0 })
			{
				if (!Blocked(C + T * Shift)) { C += T * Shift; bFits = true; break; }
			}
			if (!bFits) continue;
			const double G = GroundAt(C);
			++Columns;
			Block(C, 0.6, Reach, G - 0.3, G + 0.15, Kerb, Kind::Trim);
			Block(C, 0.17, 0.17, G, Clear, White, Kind::Metal);
			for (const double S : { -1.0, 1.0 })
			{
				const FVector2d Pump = C + V * (S * 0.55 * Reach);
				Block(Pump, 0.28, 0.42, G + 0.15, G + 1.2, White, Kind::Metal);
				Block(Pump, 0.26, 0.40, G + 1.2, G + 1.62, Dark, Kind::Metal);
				Block(Pump, 0.30, 0.44, G + 1.62, G + 1.95, Stripe, Kind::Metal);
				Block(C + V * (S * (Reach + 0.35)), 0.07, 0.07, G - 0.2, G + 1.0, Guard, Kind::Metal);
			}
		}
		if (Columns == 0)
		{
			// Driveways run through every island's place: the canopy stands on columns near its corners.
			for (const double Su : { -0.85, 0.85 })
			for (const double Sv : { -0.75, 0.75 })
			{
				const FVector2d C = Centre + T * (HalfL * Su) + V * (HalfW * Sv);
				FOsdsRoadHit Hit;
				if (!Roads.FindCarriageway(C, Hit, INDEX_NONE, 0.4)) Block(C, 0.17, 0.17, GroundAt(C) - 0.3, Clear, White, Kind::Metal);
			}
		}

		auto Letter = [&](const FString& Text, const FVector2d& At, const FVector2d& Face, double Z, double LetterM, double SpanM, bool bLit, const FLinearColor& Colour)
		{
			FOsdsSign S;
			S.Text = Text;
			S.LocationCm = Cm3(At, Z);
			S.YawDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(Face.Y, Face.X)));
			S.LetterCm = static_cast<float>(LetterM * 100.0);
			S.MaxSpanCm = static_cast<float>(SpanM * 100.0);
			S.bStacked = false;
			S.bNeon = bLit;
			S.Colour = Colour;
			B.Signs.Add(MoveTemp(S));
		};
		const FString Text = SignText(Name, false);
		if (!Text.IsEmpty())
		{
			for (const double S : { -1.0, 1.0 }) Letter(Text, Centre + V * (S * (HalfW + 0.06)), V * S, Clear + 0.62, 0.42, 1.2 * HalfL, false, Dark);
		}

		// The price sign: on the verge of the nearest public road within 45 m, its faces to the traffic.
		double BestD = 45.0;
		FVector2d Post = FVector2d::ZeroVector, Along = T;
		for (int32 k = 0; k < 24; ++k)
		{
			const double Angle = UE_DOUBLE_TWO_PI * k / 24.0;
			const FVector2d Dir(FMath::Cos(Angle), FMath::Sin(Angle));
			for (double D = HalfW + 3.0; D < BestD; D += 1.0)
			{
				FOsdsRoadHit Hit;
				if (!Roads.FindCarriageway(Centre + Dir * D, Hit) || !Roads.Ribbons.IsValidIndex(Hit.Ribbon) || Roads.Ribbons[Hit.Ribbon].bService) continue;
				for (double Back = 1.5; Back < 8.0; Back += 0.5)
				{
					const FVector2d P = Centre + Dir * (D - Back);
					if (!Roads.CanStandAt(P, 1.6)) continue;
					bool bInside = false;
					for (const TArray<FVector2d>& R : Rings) bInside |= R.Num() >= 3 && FBox2d(R).ExpandBy(1.8).IsInside(P);
					if (!bInside) { BestD = D; Post = P; Along = FVector2d(-Dir.Y, Dir.X); }
					break;
				}
				break;
			}
		}
		if (BestD < 45.0)
		{
			const double G = GroundAt(Post);
			const FVector2d Wide(-Along.Y, Along.X);
			auto Board = [&](double HalfAcross, double HalfThick, double Off, double Z0, double Z1, const FLinearColor& Colour, float SurfaceKind)
			{
				const FVector2d C = Post + Wide * Off;
				W.Slab(C - Wide * HalfAcross, C + Wide * HalfAcross, Along, -HalfThick, HalfThick, Z0, Z1, Colour, SurfaceKind, 0.0, Z0, true, true);
			};
			for (const double S : { -0.9, 0.9 }) Board(0.09, 0.09, S, G - 0.3, G + 3.0, Steel, Kind::Metal);
			Board(1.25, 0.16, 0.0, G + 4.4, G + 5.5, Stripe, Kind::Trim);
			Board(1.25, 0.16, 0.0, G + 2.6, G + 4.4, Dark, Kind::Trim);
			for (const double S : { -1.0, 1.0 })
			{
				const FVector2d Face = Along * S, At = Post + Face * 0.2;
				Letter(Text.IsEmpty() ? FString(TEXT("GAS")) : Text, At, Face, G + 4.95, 0.5, 2.2, true, FLinearColor(0.9f, 0.9f, 0.86f));
				// A price for the look of it (estimate, not live data).
				Letter(TEXT("3.19"), At, Face, G + 3.5, 0.85, 2.1, true, FLinearColor(0.9f, 0.12f, 0.06f));
			}
		}
		TArray<FVector2d> Footprint = Ring;
		B.AddBuildingFootprint(MoveTemp(Footprint), Clear, Top);
		++B.Buildings;
		++B.FuelCanopies;
	}

	void BuildBuildings(const FContext& X)
	{
		FOsdsTileBuild& B = X.B;
		const FOsdsTileData& Data = X.Data;
		const FOsdsRoadNetwork& Roads = B.Roads;
		FOsdsMeshData& Mesh = B.Layer(EOsdsTileLayer::Building);
		const EBuildingStyle Place = StyleForPlace(X.LatDeg, X.LonDeg);
		// The place knowledge graph (data/knowledge/place-graph.json): each building's recipe,
		// colours and how likely each detail is, from its open data, its neighbours, the region.
		FOsdsTilePlan Plan;
		const bool bGraph = OsdsPlaceGraph::Rules().Rules.Num() > 0;
		if (bGraph) OsdsPlaceHub::BakeForBuild(Data, X.LatDeg, X.LonDeg, X.Side, Plan);

		// Footprints in metres, and each named place on its building: the footprint it stands
		// in, or the nearest within 12 m (map points often sit on the sidewalk at the door).
		TArray<TArray<FVector2d>> Rings;
		TArray<double> Areas;
		Rings.SetNum(Data.Buildings.Num());
		Areas.Init(0.0, Data.Buildings.Num());
		int32 Pulled = 0;
		double PulledMost = 0.0;
		for (int32 b = 0; b < Data.Buildings.Num(); ++b)
		{
			if (!FootprintMetres(Data.Buildings[b], X.Side, Rings[b], Areas[b])) { Rings[b].Reset(); continue; }
			if (Data.Buildings[b].MinHeightM > 0.5) continue;
			const double Moved = PullFootprintOffRoads(Roads, Rings[b]);
			if (Moved <= 0.0) continue;
			++Pulled;
			PulledMost = FMath::Max(PulledMost, Moved);
			Areas[b] = 0.0;
			for (int32 i = 0, j = Rings[b].Num() - 1; i < Rings[b].Num(); j = i++) Areas[b] += 0.5 * (Rings[b][j].X * Rings[b][i].Y - Rings[b][j].Y * Rings[b][i].X);
		}
		if (Pulled > 0) UE_LOG(LogTemp, Display, TEXT("OSDS tile %d_%d: %d buildings pulled off the road, at most %.1f m"), Data.Id.X, Data.Id.Y, Pulled, PulledMost);
		const TBitArray<> Canopy = FuelCanopies(Data, X.Side, Rings, Areas);
		// World Sense (osds.World.Sense, ADR 0013; 0: nothing below changes): the wall law, and the small nets' two questions.
		const int32 SenseBits = OsdsSense::Bits();
		const OsdsSenseCore::Pack* SensePack = SenseBits ? OsdsSense::Book() : nullptr;
		const auto NetOn = [&](const char* Name) { const OsdsSenseCore::NetRow* Net = SensePack ? SensePack->FindNet(Name) : nullptr; return (SenseBits & OsdsSense::Nets) && Net && Net->Enabled; };
		const bool bUseNet = NetOn("use") && !Roads.Ribbons.ContainsByPredicate([](const FOsdsRibbon& R) { return R.bTrack || R.bPit; }), bRoofNet = NetOn("roof");
		OsdsSenseCore::TileIn SenseTile;
		if (bUseNet || bRoofNet) OsdsSense::BuildingsFrom(Data, X.Side, SenseTile);
		TMultiMap<int32, int32> PlacesOf;
		for (int32 p = 0; p < Data.Pois.Num(); ++p)
		{
			if (SignStyleFor(Data.Pois[p].Kind).Rank == 0) continue;
			const FVector2d P = Data.Pois[p].Unit * X.Side;
			int32 Best = INDEX_NONE;
			double BestD = 12.0;
			for (int32 b = 0; b < Rings.Num(); ++b)
			{
				const TArray<FVector2d>& R = Rings[b];
				if (R.Num() < 3 || Data.Buildings[b].MinHeightM > 0.5 || Canopy[b]) continue;
				FBox2d Box(R);
				if (!Box.ExpandBy(BestD).IsInside(P)) continue;
				if (PointInRing(R, P)) { Best = b; break; }
				for (int32 i = 0; i < R.Num(); ++i)
				{
					const FVector2d Q = FMath::ClosestPointOnSegment2D(P, R[i], R[(i + 1) % R.Num()]);
					const double D = FVector2d::Distance(P, Q);
					if (D < BestD) { BestD = D; Best = b; }
				}
			}
			if (Best != INDEX_NONE) PlacesOf.Add(Best, p);
		}

		// Unknown heights. The helper writes 5 m for a footprint with no height (Overture's
		// render_height default): two thirds of Ocean Drive, whose hotels are three and four
		// storeys. Such a building takes the lower-quartile height of the measured buildings
		// within 120 m (a street keeps its scale), up to 14 m, a storey more or less by hash; a hotel at least
		// three storeys; a house at most two. With fewer than three measured neighbours it
		// keeps 5 m.
		TArray<double> HeightOf;
		HeightOf.SetNumUninitialized(Data.Buildings.Num());
		{
			TArray<FVector2d> Centres;
			Centres.SetNum(Rings.Num());
			for (int32 b = 0; b < Rings.Num(); ++b)
			{
				FVector2d C = FVector2d::ZeroVector;
				for (const FVector2d& P : Rings[b]) C += P;
				Centres[b] = Rings[b].Num() > 0 ? C / Rings[b].Num() : FVector2d::ZeroVector;
			}
			for (int32 b = 0; b < Data.Buildings.Num(); ++b)
			{
				const double Raw = Data.Buildings[b].HeightM;
				HeightOf[b] = Raw;
				if (!IsUnknownHeight(Raw) || Rings[b].Num() < 3 || Data.Buildings[b].MinHeightM > 0.5) continue;
				// Storeys known (the National Structure Inventory, OSM building:levels) and no measured
				// height: storeys x a typical storey (3.0 m for a house, 3.3 m else) plus a parapet.
				if (Data.Buildings[b].Stories > 0)
				{
					const FString& U = Data.Buildings[b].Use;
					const bool bHome = U == TEXT("single_family") || U == TEXT("duplex") || U == TEXT("house") || U == TEXT("detached");
					HeightOf[b] = Data.Buildings[b].Stories * (bHome ? 3.0 : 3.3) + (bHome ? 0.0 : 0.6);
					continue;
				}
				TArray<double> Known;
				for (int32 o = 0; o < Rings.Num(); ++o)
				{
					if (o == b || Rings[o].Num() < 3 || IsUnknownHeight(Data.Buildings[o].HeightM) || Data.Buildings[o].MinHeightM > 0.5) continue;
					if (FVector2d::DistSquared(Centres[o], Centres[b]) < 120.0 * 120.0) Known.Add(Data.Buildings[o].HeightM);
				}
				if (Known.Num() < 3) continue;
				Known.Sort();
				// The lower quartile, not the median: the measured buildings are the notable, taller
				// ones (towers get surveyed); an unmeasured one is ordinary, and at most four storeys.
				double Est = Known[Known.Num() / 4];
				const uint32 Hb = Hash(GetTypeHash(Data.Id), static_cast<uint32>(b) * 31u + 7u);
				Est += 3.2 * (static_cast<int32>(Hb % 3) - 1);
				bool bHotelHere = false;
				TArray<int32> Here;
				PlacesOf.MultiFind(b, Here);
				for (const int32 p : Here) bHotelHere |= SignStyleFor(Data.Pois[p].Kind).bHotel;
				if (bHotelHere) Est = FMath::Max(Est, 10.5);
				HeightOf[b] = FMath::Clamp(Est, 3.5, 14.0);
			}
		}

		// Untyped buildings in town (#271). OpenStreetMap gives most US buildings no use, and the place graph calls a
		// small low one a house: on Michigan Avenue subway entrances and lobbies got pitched roofs and porches. Such a
		// building is no house where the place is a mapped dense core, where three buildings of 20 m or more stand
		// within 150 m, where four shops, restaurants or hotels lie within 50 m, or against a shop (the numbers are
		// estimates, set on real tiles: none changed in the Ankeny and Gilbert suburbs, all did in downtown Seattle
		// and San Francisco). More mapped homes than that nearby leave it a house. A use on the map always wins.
		// A tile knows only its own buildings, so by its edge the counts shrink with the share of the circle that lies on
		// the tile, never under two. The suburbs and cities above were checked with the full counts, before this: how many
		// suburban homes by an edge it changes is not measured. (A shop it touches across the edge is still not seen: that needs the neighbour's rows,
		// and asking for them only where they are loaded would change a building with the order the tiles come in. The map helper
		// would have to send, with each tile, the shops and the shop footprints just past its edges.)
		// A low-rise shopping street with few named shops: the map's own land for shops (landuse=retail) says it, the same on
		// both sides of an edge. Counting fewer shops for a row of touching buildings was tried on 1386 tiles and left out: most
		// of what it changed were real row houses by a corner cafe. Land mapped "commercial" is left out too: it covers homes.
		constexpr double AnnexM2 = 60.0, AnnexHeightM = 3.2; // a kiosk, a stair head, a lobby: one storey (estimates)
		const bool bTownRules = CVarTownBuildings.GetValueOnAnyThread() != 0;
		TBitArray<> InTown(false, Data.Buildings.Num()), Annex(false, Data.Buildings.Num()), Open(false, Data.Buildings.Num());
		if (bTownRules && Place != EBuildingStyle::MiamiBeachDeco) // Ocean Drive has its own recipes
		{
			TArray<FVector2d> Centres, Trade;
			TBitArray<> Shop(false, Data.Buildings.Num());
			Centres.SetNumZeroed(Data.Buildings.Num());
			for (const FOsdsPoi& Poi : Data.Pois) if (IsTradeKind(Poi.Kind)) Trade.Add(Poi.Unit * X.Side);
			auto OnShopLand = [&Data](const FVector2d& Unit)
			{
				for (const FOsdsLandPolygon& L : Data.Land)
				{
					if (L.Layer != TEXT("landuse") || L.Class != TEXT("retail")) continue;
					bool bIn = false; // even-odd over the rings, so a hole is outside
					for (const TArray<FVector2d>& Ring : L.Rings) if (Ring.Num() >= 3 && PointInRing(Ring, Unit)) bIn = !bIn;
					if (bIn) return true;
				}
				return false;
			};
			for (int32 b = 0; b < Rings.Num(); ++b)
			{
				for (const FVector2d& P : Rings[b]) Centres[b] += P / Rings[b].Num();
				const FString& U = Data.Buildings[b].Use;
				bool bShop = U == TEXT("retail") || U == TEXT("commercial") || U == TEXT("supermarket") || U == TEXT("hotel");
				TArray<int32> Here;
				PlacesOf.MultiFind(b, Here);
				for (const int32 p : Here) bShop |= IsTradeKind(Data.Pois[p].Kind);
				Shop[b] = bShop;
			}
			for (int32 b = 0; b < Rings.Num(); ++b)
			{
				const FOsdsBuildingRow& Row = Data.Buildings[b];
				if (Rings[b].Num() < 3 || Row.MinHeightM > 0.5 || !(Row.Use.IsEmpty() || Row.Use == TEXT("yes"))) continue;
				const FOsdsBuildingPlan* Known = bGraph ? Plan.Find(b) : nullptr;
				if (Known)
				{
					// Its place record may name a home the row does not ("yes" is the row's own word for no use).
					const FString Fact = Known->Facts.Strongest(TEXT("use")).ToString();
					if (IsMappedHome(Fact.RightChop(4)) || Fact == TEXT("use:residential") || Fact == TEXT("use:terrace") || Fact == TEXT("use:cabin")) continue;
				}
				bool bTown = Shop[b] || (Known && Known->Facts.Has(FName(TEXT("district:dense_core")))) || OnShopLand(Centres[b] / X.Side);
				if (!bTown)
				{
					int32 Tall = 0, Homes = 0, NearHomes = 0, Shops = 0;
					for (int32 o = 0; o < Rings.Num(); ++o)
					{
						if (o == b || Rings[o].Num() < 3 || Data.Buildings[o].MinHeightM > 0.5) continue;
						const double D2 = FVector2d::DistSquared(Centres[o], Centres[b]);
						const bool bHomeThere = IsMappedHome(Data.Buildings[o].Use);
						if (D2 < 150.0 * 150.0) { Tall += Data.Buildings[o].HeightM >= 20.0; Homes += bHomeThere; }
						if (D2 < 50.0 * 50.0) NearHomes += bHomeThere;
						bTown |= Shop[o] && RingsTouch(Rings[b], Rings[o], 1.5);
					}
					for (const FVector2d& P : Trade) Shops += FVector2d::DistSquared(P, Centres[b]) < 50.0 * 50.0;
					// Less a hair: the share of a whole circle can come out a rounding error over one.
					const double TallNeeded = FMath::Max(2.0, 3.0 * CircleShareOnTile(Centres[b], 150.0, X.Side)) - 1e-6;
					const double ShopsNeeded = FMath::Max(2.0, 4.0 * CircleShareOnTile(Centres[b], 50.0, X.Side)) - 1e-6;
					bTown |= (Tall >= TallNeeded && Tall > Homes) || (Shops >= ShopsNeeded && Shops > NearHomes);
				}
				InTown[b] = bTown;
				Annex[b] = bTown && FMath::Abs(Areas[b]) < AnnexM2;
				// Its height was a guess from the towers around it: a 20 m2 stair head stood 14 m tall.
				if (Annex[b] && IsUnknownHeight(Row.HeightM) && Row.Stories == 0) HeightOf[b] = AnnexHeightM;
			}
			// Many of these are no buildings at all (#271): on Michigan Avenue most of the concrete boxes were bus shelters
			// and stair heads, which OpenStreetMap draws as outlines, and the tile rows carry no tag to say so. The
			// map's own points do (FOsdsTileData::StreetItems): a shelter's lies on its outline (within 0.3 m on the Chicago
			// tiles), a subway entrance's by the stair head (within 3 m). An outline with neither is left out when it is
			// narrower than a kiosk, stands free of every larger building, has no shop in it and lies by a road: the two
			// roofs (building=roof) and the stair-like box beside the car in the owner's pictures are 2.7 and 3.1 m wide.
			// Every number here is an estimate from those tiles. A known height or a use on the map keeps the building.
			constexpr double ShelterM = 1.5, EntranceM = 4.0, StairWideM = 5.0, NarrowM = 3.5, ByRoadM = 12.0, FreeM = 0.5;
			for (int32 b = 0; CVarStreetBoxes.GetValueOnAnyThread() != 0 && b < Rings.Num(); ++b)
			{
				if (!Annex[b] || Canopy[b] || !IsUnknownHeight(Data.Buildings[b].HeightM) || Data.Buildings[b].Stories > 0) continue;
				FOsdsOpenOutline Out = RectOf(Rings[b]);
				Out.Building = b;
				double ShelterD = ShelterM, EntranceD = EntranceM;
				auto FromRing = [&](const FVector2d& P)
				{
					double D = PointInRing(Rings[b], P) ? 0.0 : TNumericLimits<double>::Max();
					for (int32 i = 0; D > 0.0 && i < Rings[b].Num(); ++i)
					{
						D = FMath::Min(D, FVector2d::Distance(P, FMath::ClosestPointOnSegment2D(P, Rings[b][i], Rings[b][(i + 1) % Rings[b].Num()])));
					}
					return D;
				};
				for (const FOsdsStreetItem& Item : Data.StreetItems)
				{
					const bool bShelter = Item.Kind == TEXT("shelter");
					if (!bShelter && Item.Kind != TEXT("subway_entrance")) continue;
					const FVector2d P = Item.Unit * X.Side;
					const double D = FromRing(P);
					if (bShelter && D < ShelterD) { ShelterD = D; Out.Kind = Item.Kind; }
					else if (!bShelter && D < EntranceD && ShelterD >= ShelterM && Out.WidthM <= StairWideM) { EntranceD = D; Out.Kind = Item.Kind; Out.Entry = P; }
				}
				if (Out.Kind.IsNone())
				{
					FOsdsRoadHit Hit;
					if (Out.WidthM > NarrowM || !Roads.FindNearest(Out.C, 40.0, Hit) || !Roads.Ribbons.IsValidIndex(Hit.Ribbon)) continue;
					if (Roads.Ribbons[Hit.Ribbon].bService || FMath::Abs(Hit.Lateral) - Hit.HalfW > ByRoadM) continue;
					// A shop's point is hung on the nearest outline within 12 m, so Shop does not say it is this one: a newsstand's lies on it.
					bool bFree = true;
					for (const FVector2d& P : Trade) bFree &= FromRing(P) > FreeM;
					for (int32 o = 0; bFree && o < Rings.Num(); ++o)
					{
						if (o != b && !Annex[o] && Rings[o].Num() >= 3 && Data.Buildings[o].MinHeightM <= 0.5) bFree = !RingsTouch(Rings[b], Rings[o], FreeM);
					}
					if (!bFree) continue;
				}
				else
				{
					// The least that is drawn (OsdsStreetFurniture), so every check sees its real size.
					Out.LengthM = FMath::Max(Out.LengthM, Out.Kind == TEXT("shelter") ? 1.2 : 1.5);
					Out.WidthM = FMath::Max(Out.WidthM, 1.0);
					// Buildings in a road or on a race track are dropped below; these never get there.
					const FOsdsOpenOutline Mapped = Out;
					bool bStands = MoveOffRoads(Roads, Out);
					const TArray<FVector2d> Corners = Out.Corners();
					bStands = bStands && TrackEdgeDistance(Roads, Corners) >= TrackClearM;
					for (int32 o = 0; bStands && !Out.MovedM.IsZero() && o < Rings.Num(); ++o)
					{
						if (o != b && Rings[o].Num() >= 3 && Data.Buildings[o].MinHeightM <= 0.5) bStands = !RingsTouch(Corners, Rings[o], 0.0);
					}
					if (!bStands) { Out = Mapped; Out.Kind = NAME_None; }
				}
				X.B.OpenOutlines.Add(Out);
				Open[b] = true;
				HeightOf[b] = 0.0; // no party wall against it
			}
		}

		// Where each wall's paint went, so the next one can differ from it (OsdsWallMix).
		TMultiMap<FIntPoint, TPair<FVector2d, FLinearColor>> PaintedNear;
		// Every footprint by cell: a wall with a neighbour against it is a party wall (OsdsFacade).
		const bool bGrammar = OsdsFacade::IsOn();
		TMultiMap<FIntPoint, int32> RingCells;
		for (int32 b = 0; bGrammar && b < Rings.Num(); ++b)
		{
			if (Rings[b].Num() < 3 || Data.Buildings[b].MinHeightM > 0.5) continue;
			const FBox2d Box(Rings[b]);
			const FIntPoint First = BuildingCell(Box.Min), Last = BuildingCell(Box.Max);
			for (int32 Y = First.Y; Y <= Last.Y; ++Y)
			for (int32 X0 = First.X; X0 <= Last.X; ++X0) RingCells.Add(FIntPoint(X0, Y), b);
		}
		auto StandsIn = [&](const FVector2d& P, int32 Not, double AtLeastM)
		{
			for (auto It = RingCells.CreateConstKeyIterator(BuildingCell(P)); It; ++It)
			{
				if (It.Value() != Not && HeightOf[It.Value()] >= AtLeastM && PointInRing(Rings[It.Value()], P)) return true;
			}
			return false;
		};

		for (int32 b = 0; b < Data.Buildings.Num(); ++b)
		{
			const FOsdsBuildingRow& Row = Data.Buildings[b];
			if (Rings[b].Num() < 3) continue;
			if (OsdsTrackVenue::Takes(X.B, b)) continue; // a race track's grandstand or garage: built with the venue
			if (Open[b]) continue; // a shelter, a stair: OsdsStreetFurniture
			const int32 FirstVertex = Mesh.Positions.Num();
			const TArray<FVector2d>& Footprint = Rings[b];
			const double Area = Areas[b];
			double Ground = TNumericLimits<double>::Max();
			for (const FVector2d& P : Footprint) Ground = FMath::Min(Ground, Data.HeightAtUnit(P / X.Side));
			// The walls go down to the ground as built, not only the source ground: beside a road or a track the
			// conditioned ground can be metres lower (a cut, a run-off), and a building there floated with its
			// base in the air (the owner's Laguna Seca frame, 2026-12-12). Sampled along every wall every 2 m.
			double Footing = Ground, Highest = Ground;
			if (X.B.TerrainN > 0)
			{
				for (int32 e = 0; e < Footprint.Num(); ++e)
				{
					const FVector2d& A = Footprint[e];
					const FVector2d& Bp = Footprint[(e + 1) % Footprint.Num()];
					const int32 Steps = FMath::Clamp(FMath::CeilToInt(FVector2d::Distance(A, Bp) / 2.0), 1, 200);
					for (int32 k = 0; k < Steps; ++k)
					{
						const double Z = X.B.TerrainHeightAt(FMath::Lerp(A, Bp, static_cast<double>(k) / Steps));
						Footing = FMath::Min(Footing, Z);
						Highest = FMath::Max(Highest, Z);
					}
				}
			}
			const double Sign = Area >= 0.0 ? 1.0 : -1.0;
			const FOsdsBuildingPlan* PlanOf = bGraph ? Plan.Find(b) : nullptr;
			// A house keeps to two storeys when its height was a guess.
			const double Guess = (IsUnknownHeight(Row.HeightM) && Row.Stories == 0 && !InTown[b] && PlanOf && PlanOf->P(TEXT("recipe:house")) >= 0.5f) ? FMath::Min(HeightOf[b], 7.5) : HeightOf[b];
			// What an unnamed building out of town is (the net "use"; today's rule only sets its odds): 0 home, 1 outbuilding, 2 other, -1 not asked.
			int32 SenseUse = -1;
			if (bUseNet && bTownRules && (Row.Use.IsEmpty() || Row.Use == TEXT("yes")) && !InTown[b] && !Annex[b] && !Canopy[b] && Row.MinHeightM <= 0.5 && !PlacesOf.Contains(b)
				&& Place != EBuildingStyle::MiamiBeachDeco && (!PlanOf || (PlanOf->Facts.Strongest(TEXT("use")).IsNone() && PlanOf->P(TEXT("recipe:deco")) < 0.5f && PlanOf->P(TEXT("recipe:resort_tower")) < 0.5f)))
			{
				float SenseIn[13];
				OsdsSenseCore::Features(SenseTile, b, SenseIn);
				const bool bRuleHome = Guess <= 14.0 && ((PlanOf && PlanOf->P(TEXT("recipe:house")) >= 0.5f) || (Row.bAddedOutline && Row.Use.IsEmpty() && FMath::Abs(Area) < 350.0 && Guess <= 10.0));
				SenseUse = OsdsSenseCore::UseHere(*SensePack, SenseTile, b, SenseIn, bRuleHome);
			}
			// A garage or shed whose height nobody measured is one low storey (estimate), not the height of the houses round it.
			const bool bLowShed = SenseUse == 1 && IsUnknownHeight(Row.HeightM) && Row.Stories == 0;
			const double Height = FMath::Clamp(bLowShed ? FMath::Min(Guess, 3.6) : Guess, 2.8, 650.0);
			const double Top = Ground + Height;
			const bool bFloating = Row.MinHeightM > 0.5;
			const double Bottom = bFloating ? Ground + Row.MinHeightM : Footing - 0.3;
			const double SourceBottom = bFloating ? Bottom : Ground - 0.3; // the road check keeps the source ground
			if (Top <= Bottom + 0.5) continue;
			// Nothing built in a public road's driving space: a footprint whose middle is on a carriageway
			// whose surface lies inside the building's height, with less than 4.5 m to drive under. The
			// Mackinac Bridge's tower is mapped as a building outline across both decks: the game stood a
			// solid 160 m block in the motorway and the test car drove into it at 64 mph. A building under
			// a viaduct (the deck above its roof) or a skyway (4.5 m clear) is left alone.
			{
				FVector2d Mid = FVector2d::ZeroVector;
				for (const FVector2d& P : Footprint) Mid += P;
				Mid /= FMath::Max(Footprint.Num(), 1);
				FOsdsRoadHit RoadHit;
				if (Roads.FindCarriageway(Mid, RoadHit) && Roads.Ribbons.IsValidIndex(RoadHit.Ribbon) && !Roads.Ribbons[RoadHit.Ribbon].bService
					&& RoadHit.Height > SourceBottom - 0.5 && RoadHit.Height < Top && SourceBottom < RoadHit.Height + 4.5)
				{
					continue;
				}
			}
			// Nor over a race track: a footprint on the ground that holds part of a raceway is not a
			// building there. Bristol's stadium is mapped as one outline round the whole oval, and its
			// flat roof lay over the banked track, 0.2 m above the driving line.
			// Not on or at the edge of it either: the edge distance is from the racing surface's
			// paved edge to the footprint (negative inside it). The Owner saw Martinsville's infield
			// and pit buildings stand at the track's edge; the track's own walls and fences are built
			// by OsdsTrackDetail. A building near a raceway (its grandstands, garages, suites) is drawn
			// plain: cast concrete, no office windows (bRaceway below).
			const double TrackEdgeM = bFloating ? TNumericLimits<double>::Max() : TrackEdgeDistance(Roads, Footprint);
			if (TrackEdgeM < TrackClearM) continue;
			if (Canopy[b])
			{
				FString Station;
				double NameD = 15.0;
				FVector2d Mid = FVector2d::ZeroVector;
				for (const FVector2d& P : Footprint) Mid += P / Footprint.Num();
				for (const FOsdsPoi& Poi : Data.Pois)
				{
					const double D = FVector2d::Distance(Poi.Unit * X.Side, Mid);
					if (Poi.Kind == TEXT("fuel") && D < NameD) { NameD = D; Station = OsdsTracks::Shown(Poi.Name); }
				}
				B.CanopyBuildings.Add(b);
				BuildFuelStation(X, Rings, b, Station, Hash(GetTypeHash(Data.Id), static_cast<uint32>(b)));
				continue;
			}
			const bool bRaceway = TrackEdgeM < RacewayGroundsM;
			FVector2d Middle = FVector2d::ZeroVector;
			for (const FVector2d& P : Footprint) Middle += P / Footprint.Num();

			const uint32 H = Hash(GetTypeHash(Data.Id), static_cast<uint32>(b));
			FWriter W{ Mesh, static_cast<float>(Unit(Hash(H, 7))) };
			const FOsdsBuildingPlan* BP = PlanOf;
			const bool bGraphDeco = BP && BP->P(TEXT("recipe:deco")) >= 0.5f;
			const bool bGraphTower = BP && !bGraphDeco && BP->P(TEXT("recipe:resort_tower")) >= 0.5f;
			const bool bRegionDeco = (BP ? (bGraphDeco || bGraphTower) : Place == EBuildingStyle::MiamiBeachDeco) && !bFloating;
			const bool bDeco = BP ? bGraphDeco && !bFloating : bRegionDeco && Height <= 26.0;
			const bool bTower = BP ? bGraphTower && !bFloating : bRegionDeco && Height > 26.0;
			// Probability of a detail: the graph's, else the recipe's own default.
			// Given that the recipe is deco, a deco detail's chance is the graph's divided by how sure
			// the graph is of the deco family (an undated district hotel keeps the full set).
			const double DecoSure = BP ? FMath::Max(static_cast<double>(BP->P(TEXT("family:deco"))), 0.05) : 1.0;
			auto Chance = [BP, DecoSure](const TCHAR* Detail, double Default)
			{
				return BP ? FMath::Min(1.0, static_cast<double>(BP->P(Detail, static_cast<float>(Default * DecoSure))) / DecoSure) : Default;
			};
			// The town recipes for the rest of the US (the graph's recipe:house, main_street, downtown):
			// a house under a pitched roof, a Main Street block with a cornice and belt course, a
			// downtown tower in a glass curtain wall. Their details read the graph's chances directly.
			auto Recipe = [BP](const TCHAR* Key) { return BP && BP->P(Key) >= 0.5f; };
			auto ChanceOf = [BP](const TCHAR* Detail, double Default) { return BP ? static_cast<double>(BP->P(Detail, static_cast<float>(Default))) : Default; };
			const bool bPlain = !bDeco && !bTower && !bFloating;
			// The building's own use (OSM building=*, else the National Structure Inventory's class) beats
			// the area's recipe: a mapped home is a house, a mapped shop or apartment block is not.
			const bool bUseHome = IsMappedHome(Row.Use);
			const bool bUseOther = Row.Use == TEXT("multi_family") || Row.Use == TEXT("nonresidential") || Row.Use == TEXT("apartments") || Row.Use == TEXT("commercial")
				|| Row.Use == TEXT("retail") || Row.Use == TEXT("industrial") || Row.Use == TEXT("office");
			// An outline OSM lacks (Microsoft's, from aerial photos) with no use from any source: a small
			// one is a home. About two thirds of US housing units are single-family homes (US Census ACS,
			// table DP04); the 350 m^2 and 10 m limits are estimates. Larger ones stay plain boxes.
			const bool bAddedHome = Row.bAddedOutline && Row.Use.IsEmpty() && FMath::Abs(Area) < 350.0 && Height <= 10.0;
			// Neither guess holds in town (InTown, above); a mapped home stays one anywhere.
			const bool bHouse = SenseUse >= 0 ? SenseUse == 0 && bPlain && Height <= 14.0
				: bPlain && Height <= 14.0 && (bUseHome || (!InTown[b] && (bAddedHome || (Recipe(TEXT("recipe:house")) && !bUseOther))));
			if (bHouse && !bFloating && Area * Sign < 600.0) B.HomeBuildings.Add(b);
			const bool bMainStreet = bPlain && !bHouse && SenseUse != 1 && Recipe(TEXT("recipe:main_street"));
			const bool bDowntown = bPlain && !bHouse && !bMainStreet && Height >= 20.0 && (Recipe(TEXT("recipe:downtown")) || (!BP && Height > 45.0));
			// A measured roof:shape wins over the region's house recipe. Use the existing
			// procedural mix only where the mapped record gives no supported roof form.
			// The roof the building's own OSM record gives (through Overture) first, then the graph's.
			const EBuildingRoofForm RoofForm = Row.RoofShape == TEXT("gabled") ? EBuildingRoofForm::Gabled : Row.RoofShape == TEXT("flat") ? EBuildingRoofForm::Flat
				: BP ? BuildingRoofFormFromFact(BP->Facts.Strongest(TEXT("roof"))) : EBuildingRoofForm::Unspecified;
			double PitchedShare = ChanceOf(TEXT("detail:pitched_roof"), 0.85);
			if (bRoofNet && bHouse && RoofForm == EBuildingRoofForm::Unspecified)
			{
				float SenseIn[13];
				OsdsSenseCore::Features(SenseTile, b, SenseIn);
				PitchedShare = OsdsSenseCore::PitchedChance(*SensePack, SenseIn, PitchedShare);
			}
			// What the net calls an outbuilding is a garage or shed all through: its walls, a gable on most (three in four: estimate), no
			// office parapet, no plant on the roof. A shed beside houses that wear flat roofs still draws its own.
			const bool bNetShed = SenseUse == 1 && bPlain;
			if (bNetShed) PitchedShare = 0.75;
			const bool bPitched = (bHouse || bNetShed) && (RoofForm == EBuildingRoofForm::Gabled || RoofForm == EBuildingRoofForm::Hipped
				|| (RoofForm == EBuildingRoofForm::Unspecified && Unit(Hash(H, 25)) < PitchedShare));
			const bool bCurtain = bDowntown && Unit(Hash(H, 26)) < ChanceOf(TEXT("detail:curtain_wall"), 0.6);
			const bool bCornice = bMainStreet && Unit(Hash(H, 27)) < ChanceOf(TEXT("detail:cornice"), 0.8);
			// Main Street's commercial blocks of 1880-1930 have tall storeys (a 4.5-5 m shop storey,
			// 3.8-4.2 m above): 12 m is three storeys there, not four.
			const double RuleFloorH = bDeco ? 3.1 : bHouse ? 3.0 : bDowntown ? 3.8 : bMainStreet ? 4.2 : 3.2;
			// Storeys known: the window rows follow them (the wall's height over its storeys), within what
			// storeys are (2.6 m to a 5.5 m warehouse floor); the rule's storey where they would not fit.
			const double DataFloorH = Row.Stories > 0 ? Height / Row.Stories : 0.0;
			const double FloorH = (DataFloorH >= 2.6 && DataFloorH <= 5.5) ? DataFloorH : RuleFloorH;
			const double Parapet = bPitched ? 0.0 : bNetShed ? 0.1 : bDeco ? (Height > 5.0 ? 0.9 : 0.4) : (bTower ? 1.1 : bMainStreet ? 0.9 : 0.5);
			FLinearColor Wall = bDeco ? Pick(DecoWalls(), H) : (bTower ? Pick(TowerWalls(), H) : Pick(GenericWalls(), H));
			// A colour mapped on the building wins; else the region's palette for ordinary buildings
			// (the deco and tower palettes above are matched to Ocean Drive photographs).
			// A colour measured from a photograph is the camera's sRGB of the wall in sun, not its
			// albedo: a white wall the camera puts at 0.85-0.9 linear is paint of about 0.65-0.7.
			// Scale it as the Lummus Park comparison did (photo 191 vs game 210 at 0.88), so a
			// measured white sits under the cap with room for wear, not on it.
			// What is known of this building comes before what is guessed for its region: the colour of a photograph or
			// of its place record, then the one mapped on it in OSM (through Overture), then the palette. That holds for
			// the deco hotels and the towers too: their palettes fit the street, not the one building.
			bool bMappedColour = false;
			FLinearColor Mapped;
			if (BP && BP->bColourFromData) Wall = BP->Wall * 0.78f;
			else if (OsdsPlaceGraph::ParseColour(Row.WallColour, Mapped)) { Wall = OsdsWallDepth::Level() > 0 && !bDeco ? OsdsWallDepth::RealPaint(Mapped) : Mapped; bMappedColour = true; }
			else if (BP && BP->bHasColour && !bDeco && !bTower) Wall = BP->Wall;
			// What the walls are built of: the mapped material, else the region's and the building
			// type's rules. A building whose colour no data gives takes its material's colours.
			int32 WallMat = OsdsWallMaterial::Render;
			int32 LayerRow = OsdsMaterialLayer::None;
			if (bWallMaterials)
			{
				FWallMaterialInput In;
				In.LatDeg = X.LatDeg; In.LonDeg = X.LonDeg; In.HeightM = Height; In.AreaM2 = FMath::Abs(Area); In.Use = bNetShed ? FString(TEXT("garage")) : Row.Use;
				float MaterialSure = 0.f;
				if (BP)
				{
					In.MaterialFact = BP->Facts.Strongest(TEXT("material"), &MaterialSure);
					In.Region = BP->Facts.Strongest(TEXT("region"));
					In.Climate = BP->Facts.Strongest(TEXT("climate"));
					In.bBefore1945 = BP->Facts.Has(TEXT("era:before_1945"));
					In.bAfter1975 = BP->Facts.Has(TEXT("era:after_1975"));
				}
				// A place record is sure (1.0). Anything less is a reading of the area, and the building's own mapped material beats it.
				bool bMappedMaterial = !In.MaterialFact.IsNone() && MaterialSure >= 0.99f;
				if (!bMappedMaterial && !Row.WallMaterial.IsEmpty()) { In.MaterialFact = FName(*(TEXT("material:") + Row.WallMaterial)); bMappedMaterial = true; }
				In.Construction = Row.Construction;
				// The census block's median year built where the place graph gives no era.
				if (!In.bBefore1945 && !In.bAfter1975 && Row.YearBuilt > 0) { In.bBefore1945 = Row.YearBuilt < 1945; In.bAfter1975 = Row.YearBuilt > 1975; }
				// A raceway building: cast concrete (grandstands, garages and suites), whatever the region.
				// So is a small annex in town: a stair head or a kiosk, not a clapboard shed.
				if ((bRaceway || Annex[b]) && !bMappedMaterial) In.MaterialFact = FName(TEXT("material:concrete"));
				In.bHouse = bHouse; In.bMainStreet = bMainStreet; In.bDowntown = bDowntown; In.bCurtain = bCurtain; In.bDeco = bDeco; In.bTower = bTower || bFloating;
				In.Hash = Hash(H, 41);
				// The place's own mix (osds.World.WallMix): a climate rule's palette gives way to it; a colour or a style the data names stays.
				const bool bMix = OsdsWallMix::IsOn() && !bDeco && !bTower && !bFloating && !bCurtain;
				const bool bGraphColour = BP && BP->bHasColour && !(bMix && !BP->bColourFromData && OsdsWallMix::IsClimateGuess(BP->Palette));
				FLinearColor SeenRoof(ForceInit);
				bool bSeenRoof = false;
				if (bMix)
				{
					In.YearBuilt = Row.YearBuilt;
					bSeenRoof = RoofColourFromAerial(X, Footprint, SeenRoof);
					In.bTileRoofSeen = bSeenRoof && SeenRoof.R > SeenRoof.G && SeenRoof.G >= SeenRoof.B && SeenRoof.R - SeenRoof.B > 0.42f * SeenRoof.R && SeenRoof.GetLuminance() > 0.12f;
				}
				WallMat = WallMaterialFor(In);
				// The wall law: no guessed lap siding on a tall building. What the map or a record says of the wall stays.
				const int32 GuessedWall = WallMat;
				if ((SenseBits & OsdsSense::WallLaw) && !bMappedMaterial) WallMat = OsdsSense::WallByLaw(*SensePack, WallMat, Height, Data.Id, X.Side, Row.Ring);
				const bool bByLaw = WallMat != GuessedWall;
				if (bByLaw) In.MaterialFact = NAME_None; // the reading of the area it overrules
				const OsdsWallMix::FBuilding MixB = MixBuilding(In);
				const bool bWood = !bByLaw && bMix && Unit(Hash(H, 301)) < OsdsWallMix::SharesFor(MixPlace(In), MixB).WoodOfSiding;
				// A brick palette the place graph guessed (not a colour measured or mapped) belongs on a brick wall
				// only: on siding, render or block it painted every house brick red (Barnegat NJ review, where
				// Street View shows grey and beige vinyl siding).
				// And the other way round: a glass and concrete palette's slate blue on a wall the surveys made brick gave
				// whole towers of blue brick (#271, Michigan Avenue). Brick keeps a guessed colour only when brick has it.
				const bool bPaletteMismatch = BP && BP->bHasColour && !BP->bColourFromData
					&& (WallMat != OsdsWallMaterial::Brick ? BP->Palette.ToString().Contains(TEXT("brick")) : bTownRules && !OsdsWallMix::IsBrickColour(BP->Wall));
				const bool bMixColour = bMix && !bMappedColour && (!bGraphColour || bPaletteMismatch);
				if (bPaletteMismatch && !bMappedColour) Wall = Pick(MaterialWalls(WallMat), Hash(H, 42));
				if (WallMat != OsdsWallMaterial::Render && !(BP && BP->bHasColour) && !bMappedColour) Wall = Pick(MaterialWalls(WallMat), Hash(H, 42));
				// The Material layer (ADR 0008, #178): the knowledge entry this wall is, so the shader
				// answers light with that material's roughness, specular and wet response; unpainted
				// materials (brick, stone, cast concrete, bare steel) take that entry's measured colour.
				if (OsdsMaterialLayer::IsOn())
				{
					OsdsMaterialLayer::FChoice Choice;
					Choice.CoarseWall = WallMat;
					Choice.MaterialFact = In.MaterialFact;
					Choice.Band = BuildingBand(In);
					Choice.bHouse = bHouse; Choice.bCurtain = bCurtain;
					Choice.Hash = Hash(H, 43);
					if (bMix) Choice.WoodShare = bWood ? 1.f : 0.f;
					LayerRow = OsdsMaterialLayer::WallRow(Choice);
					const bool bOwnColour = LayerRow == OsdsMaterialLayer::BrickCommon || LayerRow == OsdsMaterialLayer::StoneLimestone || LayerRow == OsdsMaterialLayer::ConcreteCast
						|| LayerRow == OsdsMaterialLayer::SteelGalvanized || LayerRow == OsdsMaterialLayer::SteelRusted;
					if (bOwnColour && !bMixColour && !(BP && BP->bHasColour && !bPaletteMismatch) && !bMappedColour)
					{
						// Each building's own lot of the material: a little lighter or darker, a little more or less saturated (estimate).
						const FLinearColor Base = OsdsMaterialLayer::Table()[LayerRow].Albedo;
						const float Tone = FMath::Lerp(0.78f, 1.28f, static_cast<float>(Unit(Hash(H, 44))));
						const float Chroma = FMath::Lerp(0.55f, 1.15f, static_cast<float>(Unit(Hash(H, 45))));
						const float L = Base.GetLuminance();
						Wall = FLinearColor(FMath::Lerp(L, Base.R, Chroma) * Tone, FMath::Lerp(L, Base.G, Chroma) * Tone, FMath::Lerp(L, Base.B, Chroma) * Tone, 1.f);
					}
				}
				if (bMixColour)
				{
					TArray<FLinearColor, TInlineAllocator<16>> Near;
					const FIntPoint Cell = BuildingCell(Middle);
					for (int32 dy = -1; dy <= 1; ++dy)
					for (int32 dx = -1; dx <= 1; ++dx)
					{
						for (auto It = PaintedNear.CreateConstKeyIterator(Cell + FIntPoint(dx, dy)); It; ++It)
						{
							if (FVector2d::Distance(It.Value().Key, Middle) < 28.0) Near.Add(It.Value().Value);
						}
					}
					Wall = OsdsWallMix::ColourFor(MixPlace(In), MixB, WallMat, bWood, Hash(H, 302), bSeenRoof ? &SeenRoof : nullptr, Near);
				}
				if (bMix) PaintedNear.Add(BuildingCell(Middle), { Middle, Wall });
			}
			// Main Street's two- and three-storey blocks are mostly brick (the generic palette's last four).
			else if (bMainStreet && !bMappedColour && !(BP && BP->bHasColour) && Unit(Hash(H, 24)) < 0.6) Wall = GenericWalls()[12 + Hash(H, 28) % 4];
			W.Seed = OsdsWallMaterial::Pack(OsdsMaterialLayer::Code(WallMat, LayerRow), W.Seed);
			if (BP) Wall = BP->Weathered(Wall);
			Wall = WeatheredPaint(Wall, bTower || bDowntown ? MaxTowerAlbedo : MaxWallAlbedo);
			// The shader reads a storey height other than 3.1 m from the wall colour's alpha.
			Wall.A = FMath::IsNearlyEqual(FloorH, 3.1) ? 1.f : static_cast<float>(FMath::Clamp((FloorH - 2.4) / 4.0, 0.0, 0.99));
			// Half the hotels keep white trim; the rest a contrasting accent.
			const FLinearColor Accent = WeatheredPaint((bDeco && Unit(Hash(H, 3)) < Chance(TEXT("detail:accent_trim"), 0.55)) ? Pick(DecoAccents(), Hash(H, 4)) : Srgb(TEXT("FAF8F2")), MaxTrimAlbedo);
			const FLinearColor Neon = Pick(NeonColours(), Hash(H, 5));
			const bool bNeonParapet = bDeco && Unit(Hash(H, 6)) < Chance(TEXT("detail:neon_parapet"), 0.5);
			const bool bEyebrowsAround = bDeco && Unit(Hash(H, 8)) < Chance(TEXT("detail:eyebrows_wrap"), 0.5);
			const bool bFloorBands = bDeco && Unit(Hash(H, 33)) < Chance(TEXT("detail:parapet_bands"), 0.3);
			// Bands need a colour that shows on the stucco: the trim, or a deco accent when the trim is white.
			const FLinearColor BandColour = Accent.GetLuminance() < 0.6f ? Accent : Pick(DecoAccents(), Hash(H, 34) % 6);
			const int32 Floors = FMath::Max(1, FMath::FloorToInt((Height + 0.2) / FloorH));
			TArray<int32> Places;
			PlacesOf.MultiFind(b, Places);
			// Sidewalk cafes: a hotel, restaurant, cafe or bar on the building sets tables under
			// umbrellas along its street front (Ocean Drive's porches and sidewalks).
			bool bDiners = false;
			for (const int32 p : Places)
			{
				const FString& K = Data.Pois[p].Kind;
				bDiners |= K == TEXT("restaurant") || K == TEXT("cafe") || K == TEXT("bar") || K == TEXT("lodging") || K == TEXT("ice_cream") || K == TEXT("fast_food");
			}
			const bool bCafe = bDiners && !bFloating && Unit(Hash(H, 36)) < ChanceOf(TEXT("detail:outdoor_seating"), bDeco ? 0.75 : 0.35);
			static const TCHAR* UmbrellaHex[] = { TEXT("F2C14E"), TEXT("F5F1E6"), TEXT("E5739A"), TEXT("38B6C2"), TEXT("E07A5F"), TEXT("34558B"), TEXT("2F8F8A"), TEXT("C0392B") };
			const FLinearColor Umbrella = Srgb(UmbrellaHex[Hash(H, 37) % 8]);

			// Street fronts on the footprint as mapped; porches on the fronts that can take one.
			const int32 N0 = Footprint.Num();
			auto EdgeNormalOf = [&](const TArray<FVector2d>& R, int32 i)
			{
				const FVector2d D = R[(i + 1) % R.Num()] - R[i];
				return FVector2d(D.Y, -D.X).GetSafeNormal() * Sign;
			};
			auto EdgeDirOf = [&](const TArray<FVector2d>& R, int32 i) { return (R[(i + 1) % R.Num()] - R[i]).GetSafeNormal(); };
			TArray<bool> Front0, Porch0;
			TArray<double> PorchDepth0;
			TArray<int32> Rank0;
			Rank0.Init(-1, N0);
			Front0.Init(false, N0);
			Porch0.Init(false, N0);
			PorchDepth0.Init(0.0, N0);
			for (int32 i = 0; i < N0; ++i)
			{
				const FVector2d A = Footprint[i], C = Footprint[(i + 1) % N0];
				const double Len = FVector2d::Distance(A, C);
				if (Len < 0.5) continue;
				const FVector2d N2 = EdgeNormalOf(Footprint, i);
				Rank0[i] = (bDeco || bTower || bMainStreet || bDowntown || Places.Num() > 0) ? StreetRankFaced(Roads, (A + C) * 0.5, N2) : -1;
				Front0[i] = Rank0[i] >= 0;
				// A porch: Ocean Drive's raised front terraces under the upper floors, here when
				// both corners are convex and the building is deep enough to give up 2.2 m.
				const double PrevLen = FVector2d::Distance(Footprint[(i + N0 - 1) % N0], A);
				const double NextLen = FVector2d::Distance(C, Footprint[(i + 2) % N0]);
				const bool bConvexA = FVector2d::DotProduct(EdgeDirOf(Footprint, (i + N0 - 1) % N0), N2) > 0.5;
				const bool bConvexC = FVector2d::DotProduct(EdgeDirOf(Footprint, (i + 1) % N0), N2) < -0.5;
				PorchDepth0[i] = FMath::Min(2.2, 0.35 * FMath::Min(PrevLen, NextLen));
				Porch0[i] = bDeco && Front0[i] && Len >= 8.0 && Height >= 6.0 && bConvexA && bConvexC && PorchDepth0[i] >= 1.5 && Unit(Hash(H, 9)) < Chance(TEXT("detail:porch"), 0.8);
			}

			// Streamline Moderne: most of the district's hotels round their street corners, and
			// the eyebrows and speed lines wrap round them (the Carlyle, the Cardozo, the Leslie).
			TArray<FVector2d> Ring;
			TArray<int32> Source;
			if (bDeco && Height >= 6.0 && Unit(Hash(H, 21)) < Chance(TEXT("detail:round_corners"), 0.7))
			{
				RoundCorners(Footprint, Sign, Front0, Porch0, 2.2, Ring, Source);
			}
			else
			{
				Ring = Footprint;
				for (int32 i = 0; i < N0; ++i) Source.Add(i);
			}
			const int32 N = Ring.Num();
			auto EdgeNormal = [&](int32 i) { return EdgeNormalOf(Ring, i); };
			TArray<bool> Front, Arc, PorchEdge;
			TArray<double> PorchDepth;
			for (int32 i = 0; i < N; ++i)
			{
				const int32 S = Source[i];
				Arc.Add(S == INDEX_NONE);
				Front.Add(S == INDEX_NONE ? true : Front0[S]);
				PorchEdge.Add(S == INDEX_NONE ? false : Porch0[S]);
				PorchDepth.Add(S == INDEX_NONE ? 0.0 : PorchDepth0[S]);
			}

			// The main front carries the tower and the hotel's name: on a corner, the side on the
			// bigger street (the Carlyle fronts Ocean Drive, not 13th Street), then the longer.
			int32 Longest = INDEX_NONE;
			double LongestLen = 0.0, BestScore = -1.0;
			for (int32 i = 0; i < N; ++i)
			{
				const double Len = FVector2d::Distance(Ring[i], Ring[(i + 1) % N]);
				if (!Front[i] || Arc[i] || Len < 6.0) continue;
				const double Score = Rank0[Source[i]] * 1000.0 + Len;
				if (Score > BestScore) { BestScore = Score; LongestLen = Len; Longest = i; }
			}
			// The tower's form: a stepped central tower (the Colony, the Breakwater), three
			// pylons with flagpoles (the Carlyle), or twin fins (the Avalon, the Majestic).
			const double FormPick = Unit(Hash(H, 22));
			const bool bHasTower = bDeco && Longest != INDEX_NONE && LongestLen >= 10.0 && Height >= 6.0;
			// The graph weighs the three forms (a Streamline Moderne front leans to pylons and fins).
			const double WCentral = Chance(TEXT("detail:central_tower"), 0.45), WPylons = Chance(TEXT("detail:pylons"), 0.35), WFins = Chance(TEXT("detail:twin_fins"), 0.2);
			const double WSum = FMath::Max(WCentral + WPylons + WFins, 1e-3);
			const int32 TowerForm = !bHasTower ? -1 : FormPick < WCentral / WSum ? 0 : FormPick < (WCentral + WPylons) / WSum ? 1 : 2;

			// Where the lettering goes: each named place on the street edge nearest it, the
			// hotel first; spans already lettered on an edge are not used again.
			Places.Sort([&](int32 L, int32 R) { return SignStyleFor(Data.Pois[L].Kind).Rank > SignStyleFor(Data.Pois[R].Kind).Rank; });
			TArray<TArray<FVector3d>> Taken;  // per edge: (from, to along it, band: 0 fascia, 1 parapet)
			Taken.SetNum(N);
			bool bHotelSign = false;
			auto AddSign = [&](const FString& Text, const FVector2d& At, const FVector2d& N2, double Z, double LetterM, double MaxSpanM, bool bStacked, bool bNeonSign, const FLinearColor& Colour)
			{
				FOsdsSign S;
				S.Text = Text;
				S.LocationCm = Cm3(At, Z);
				S.YawDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(N2.Y, N2.X)));
				S.LetterCm = static_cast<float>(LetterM * 100.0);
				S.MaxSpanCm = static_cast<float>(MaxSpanM * 100.0);
				S.bStacked = bStacked;
				S.bNeon = bNeonSign;
				S.Colour = Colour;
				B.Signs.Add(MoveTemp(S));
			};
			// Painted letters contrast with the wall: the trim colour when it is dark enough, else near black.
			const FLinearColor Ink = Accent.GetLuminance() < 0.25f ? Accent : (Wall.GetLuminance() > 0.2f ? FLinearColor(0.025f, 0.025f, 0.03f) : FLinearColor(0.85f, 0.84f, 0.8f));

			TArray<bool> Awning;
			Awning.Init(false, N);
			for (int32 i = 0; i < N; ++i)
			{
				const double Len = FVector2d::Distance(Ring[i], Ring[(i + 1) % N]);
				Awning[i] = bDeco && Front[i] && !Arc[i] && !PorchEdge[i] && Len >= 3.0 && Unit(Hash(H, 12 + i)) < Chance(TEXT("detail:awnings"), 0.75);
			}

			for (const int32 p : Places)
			{
				const FOsdsPoi& Poi = Data.Pois[p];
				const FSignStyle Style = SignStyleFor(Poi.Kind);
				const FString Text = SignText(OsdsTracks::Shown(Poi.Name), Style.bHotel);
				if (Text.IsEmpty()) continue;
				const FVector2d P = Poi.Unit * X.Side;
				int32 Edge = INDEX_NONE;
				double EdgeD = TNumericLimits<double>::Max();
				for (int32 i = 0; i < N; ++i)
				{
					if (!Front[i] || Arc[i] || FVector2d::Distance(Ring[i], Ring[(i + 1) % N]) < 3.0) continue;
					const double D = FVector2d::Distance(P, FMath::ClosestPointOnSegment2D(P, Ring[i], Ring[(i + 1) % N]));
					if (D < EdgeD) { EdgeD = D; Edge = i; }
				}
				const bool bHotel = Style.bHotel && !bHotelSign;
				if (bHotel && Longest != INDEX_NONE) Edge = Longest; // a hotel signs its main front
				if (Edge == INDEX_NONE) continue;
				const FVector2d A = Ring[Edge], C = Ring[(Edge + 1) % N];
				const double Len = FVector2d::Distance(A, C);
				const FVector2d T = (C - A) / Len;
				const FVector2d N2 = EdgeNormal(Edge);
				const FLinearColor Colour = Style.bNeon ? (bHotel ? Neon : Pick(NeonColours(), Hash(H, 60 + p))) : Ink;

				// The hotel: up the central tower's face, letter over letter; on the parapet; or
				// over the porch or shopfronts (the Carlyle).
				if (bHotel && Edge == Longest && TowerForm == 0)
				{
					const double Width = FMath::Clamp(LongestLen * 0.16, 2.2, 3.6);
					const double Rise = 2.0 + 2.5 * Unit(Hash(H, 11));
					const double Z0 = Ground + FloorH + 0.8, Z1 = Top + Parapet + Rise - 0.5;
					const int32 Letters = FMath::Max(1, Text.Replace(TEXT(" "), TEXT("")).Len());
					const double Letter = FMath::Min3((Width - 0.5) / 0.8, 0.95, (Z1 - Z0) / (Letters * 1.05));
					if (Letter >= 0.3)
					{
						AddSign(Text, (A + C) * 0.5 + N2 * 0.47, N2, 0.5 * (Z0 + Z1), Letter, Z1 - Z0, true, true, Colour);
						bHotelSign = true;
						continue;
					}
				}
				// No central tower: a blade standing out of the front, the name letter over letter on
				// both faces, rising over the parapet (the Colony, the Breakwater, the Avalon).
				if (bHotel && bDeco && Edge == Longest && TowerForm != 0 && Height >= 5.5 && Unit(Hash(H, 35)) < Chance(TEXT("detail:vertical_sign"), 0.5))
				{
					const int32 Letters = FMath::Max(1, Text.Replace(TEXT(" "), TEXT("")).Len());
					const double Z0 = Ground + FloorH + 0.4;
					const double Z1 = FMath::Max(Top + Parapet + 1.6, Z0 + Letters * 0.6);
					const double Letter = FMath::Min(0.7, (Z1 - Z0 - 0.4) / (Letters * 1.05));
					if (Letter >= 0.3)
					{
						// Off centre when a pylon or fin stands at the middle.
						const double At = TowerForm < 0 ? 0.5 * Len : FMath::Clamp(0.5 * Len - 0.3 * Len, 1.5, Len - 1.5);
						const FVector2d Root = A + T * At;
						constexpr double Reach = 1.15, Thick = 0.16;
						W.Slab(Root - T * (0.5 * Thick), Root + T * (0.5 * Thick), N2, 0.0, Reach, Z0, Z1, Wall, Kind::Trim, 0.0, Ground, false, true);
						// Neon round the blade's outer edge.
						W.Slab(Root - T * 0.03, Root + T * 0.03, N2, Reach, Reach + 0.05, Z0 + 0.15, Z1 - 0.15, Colour, Kind::Neon, 0.0, Ground, false, true);
						for (const double Side : { -1.0, 1.0 })
						{
							AddSign(Text, Root + T * (Side * (0.5 * Thick + 0.02)) + N2 * (0.5 * Reach), T * Side, 0.5 * (Z0 + Z1), Letter, Z1 - Z0 - 0.3, true, true, Colour);
						}
						bHotelSign = true;
						continue;
					}
				}
				const bool bParapet = bHotel && Height >= 6.0 && Unit(Hash(H, 23)) < 0.5;
				double Z, Letter;
				double Out = 0.04;
				if (bParapet)
				{
					Letter = FMath::Clamp(Parapet * 0.72, 0.3, 0.75);
					Z = Top + 0.5 * Parapet;
				}
				else if (Awning[Edge] && !bHotel)
				{
					// On the awning's valance, 1.3 m out.
					Letter = 0.17;
					Z = Ground + 2.5 - 0.14;
					Out = 1.32;
				}
				else if (Height >= FloorH + 1.2)
				{
					// The fascia between the shop glass (or porch) and the first-floor windows.
					Letter = bHotel ? 0.7 : 0.4;
					Z = Ground + FloorH + 0.42;
				}
				else
				{
					Letter = 0.32;
					Z = FMath::Min(Ground + 2.92, Top - 0.25);
				}
				// Along the edge at the place, inside the free span.
				const double Want = FMath::Min(Text.Len() * 0.62 * Letter + 0.2, Len - 0.8);
				if (Want < 1.0) continue;
				double S = FMath::Clamp(FVector2d::DotProduct(P - A, T), 0.4 + 0.5 * Want, Len - 0.4 - 0.5 * Want);
				if (bHotel) S = 0.5 * Len;
				const double Band = bParapet ? 1.0 : 0.0;
				bool bFree = true;
				for (const FVector3d& Span : Taken[Edge])
				{
					if (Span.Z == Band && S + 0.5 * Want > Span.X && S - 0.5 * Want < Span.Y) bFree = false;
				}
				if (!bFree) continue;
				Taken[Edge].Add(FVector3d(S - 0.5 * Want - 0.3, S + 0.5 * Want + 0.3, Band));
				AddSign(Text, A + T * S + N2 * Out, N2, Z, Letter, Want, false, Style.bNeon, Colour);
				if (bHotel) bHotelSign = true;
			}

			// Windows by the wall's role (Buildings step 2): the street fronts keep every bay; a side
			// wall has a window in a third of its bays (a house half, in pairs), the back a quarter (a
			// house 60 %), a garage, shed or metal-clad wall almost none (a warehouse's front a few).
			// Street: an edge a street faces (the shopfront edges, Front, are among them; on ordinary
			// buildings only Street is asked, not the shop glass). Front direction: the longest street
			// edge's normal (none: every wall a side).
			const bool bDetailed = bWallMaterials && !bFloating && !bDeco && !bTower;
			TArray<bool> Street;
			Street.Init(false, N);
			FVector2d FrontDir = FVector2d::ZeroVector;
			{
				double LongestStreet = 0.0;
				for (int32 i = 0; i < N; ++i)
				{
					const FVector2d Ai = Ring[i], Ci = Ring[(i + 1) % N];
					const double L = FVector2d::Distance(Ai, Ci);
					if (Arc[i] || L < 2.0) continue;
					Street[i] = Front[i] || (bDetailed && StreetRankFaced(Roads, (Ai + Ci) * 0.5, EdgeNormal(i)) >= 0);
					if (Street[i] && L > LongestStreet) { LongestStreet = L; FrontDir = EdgeNormal(i); }
				}
			}
			const FString UseLower = Row.Use.ToLower();
			const bool bOutbuilding = SenseUse == 1 || UseLower.Contains(TEXT("garage")) || UseLower.Contains(TEXT("shed")) || UseLower.Contains(TEXT("carport")) || (FMath::Abs(Area) < 45.0 && Height < 5.0 && !Annex[b]);
			const bool bWorks = WallMat == OsdsWallMaterial::Metal || UseLower.Contains(TEXT("industrial")) || UseLower.Contains(TEXT("warehouse")) || UseLower.Contains(TEXT("storage"));
			const bool bHome = bHouse || UseLower == TEXT("house") || UseLower == TEXT("detached") || UseLower == TEXT("residential") || UseLower == TEXT("semidetached_house")
				|| UseLower == TEXT("bungalow") || UseLower == TEXT("cabin") || UseLower == TEXT("terrace") || UseLower == TEXT("farmhouse");
			// A big building's walls by the facade grammar (osds.World.FacadeGrammar); homes keep their own trim.
			const bool bBigWalls = bGrammar && bDetailed && !bCurtain && !bHome && !bOutbuilding && !bRaceway;
			TArray<bool> Party;
			Party.Init(false, N);
			for (int32 i = 0; bBigWalls && i < N; ++i)
			{
				// A neighbour within 1.2 m of most of it, at least two thirds as tall.
				if (Arc[i] || Street[i]) continue;
				const FVector2d Ai = Ring[i], Ci = Ring[(i + 1) % N], O = EdgeNormal(i) * 1.2;
				int32 Hits = 0;
				for (const double F : { 0.2, 0.5, 0.8 }) Hits += StandsIn(FMath::Lerp(Ai, Ci, F) + O, b, 0.66 * Height) ? 1 : 0;
				Party[i] = Hits >= 2;
			}
			auto RoleOf = [&](int32 i) -> float
			{
				if (bBigWalls && !bWorks && !Front[i])
				{
					const bool bRear = !FrontDir.IsZero() && FVector2d::DotProduct(EdgeNormal(i), FrontDir) < -0.7;
					return OsdsWindowRole::Encode(OsdsFacade::WindowShare(Street[i], bRear, Party[i], Height) / 9.0, false);
				}
				if (!bDetailed || bCurtain) return 0.f;
				if (bRaceway) return OsdsWindowRole::Encode(0.0, false); // grandstand and garage walls: no office windows
				if (bOutbuilding) return OsdsWindowRole::Encode(Street[i] ? 0.2 : 0.0, false);
				if (Front[i]) return bWorks ? OsdsWindowRole::Encode(0.3, false) : 0.f;
				if (bWorks) return OsdsWindowRole::Encode(Street[i] ? 0.3 : 0.1, false);
				if (Street[i]) return bHome ? OsdsWindowRole::Encode(0.8, true) : 0.f;
				const bool bBack = !FrontDir.IsZero() && FVector2d::DotProduct(EdgeNormal(i), FrontDir) < -0.7;
				return bHome ? OsdsWindowRole::Encode(bBack ? 0.6 : 0.5, true) : OsdsWindowRole::Encode(bBack ? 0.25 : 0.35, false);
			};

			// Buildings step 3, the door: one on the building's main street edge (not a shop front:
			// its glass is the way in), set in a gap between windows, recessed, with steps up to the
			// floor. A house: a 0.91 x 2.03 m door (IRC R311.2) in a painted casing, 0.12 m deep, a stoop
			// and steps up to its floor (crawl space and basement floors in the North, slabs in the
			// South-west and Florida); a commercial or civic building: a glass door, 0.2 m deep, one step;
			// a garage: a 2.44 x 2.13 m (8 x 7 ft) panel door at grade.
			int32 DoorEdge = INDEX_NONE;
			double DoorS = 0.0, DoorW = 0.91, DoorH = 2.03, DoorDepth = 0.12, FloorUp = 0.0;
			if (bDetailed && !bCurtain && !bMainStreet)
			{
				double LongestDoor = 0.0;
				for (int32 i = 0; i < N; ++i)
				{
					const double L = FVector2d::Distance(Ring[i], Ring[(i + 1) % N]);
					if (Street[i] && !Front[i] && !PorchEdge[i] && L > LongestDoor) { LongestDoor = L; DoorEdge = i; }
				}
				if (DoorEdge != INDEX_NONE)
				{
					const double Len = LongestDoor;
					if (bOutbuilding) { DoorW = 2.44; DoorH = 2.13; DoorDepth = 0.08; }
					else if (!bHome) { DoorW = 0.91; DoorH = 2.13; DoorDepth = 0.2; }
					// Floor height: a house's foundation by region (FEMA/NSI defaults: slab 0.75 ft,
					// crawl 2-3 ft, basement 2 ft and more), a step for other buildings, none for a garage.
					FWallMaterialInput Where;
					Where.LatDeg = X.LatDeg; Where.LonDeg = X.LonDeg;
					if (BP) { Where.Region = BP->Facts.Strongest(TEXT("region")); Where.Climate = BP->Facts.Strongest(TEXT("climate")); }
					const int32 Band = BuildingBand(Where);
					const double Jitter = 0.1 * (Unit(Hash(H, 51)) * 2.0 - 1.0);
					FloorUp = bOutbuilding ? 0.0 : !bHome ? 0.15
						: (Band == North || Band == Wet) ? 0.6 + Jitter : Band == South ? 0.45 + Jitter : 0.2 + 0.5 * Jitter;
					FloorUp = FMath::Max(FloorUp, 0.0);
					// In a gap between windows: on a bay line of the shader's grid (its bay width from
					// the building's seed, as the shader works it out); a house's between two pairs.
					const double Seed = FMath::FloorToDouble(FMath::Frac(W.Seed) * 4096.0) / 4096.0;
					const double BayW = 2.5 + 0.8 * FMath::Frac(Seed * 7.13);
					const double Want = Len * (bHome ? 0.3 + 0.4 * Unit(Hash(H, 52)) : 0.5);
					int32 K = FMath::RoundToInt((Want - 0.5 * Len) / BayW - 0.5);
					if (bHome && (K % 2 == 0)) K += (Want - 0.5 * Len) / BayW - 0.5 > K ? 1 : -1;
					DoorS = (K + 0.5) * BayW + 0.5 * Len - 0.5 * DoorW;
					if (bOutbuilding) DoorS = 0.5 * (Len - DoorW);
					DoorS = FMath::Clamp(DoorS, 0.35, Len - 0.35 - DoorW);
					if (Len < DoorW + 0.7) DoorEdge = INDEX_NONE;
				}
			}
			auto Door = [&](const FVector2d& A, const FVector2d& T, const FVector2d& N2, double Along0)
			{
				const FVector2d D0 = A + T * DoorS, D1 = A + T * (DoorS + DoorW), Mid = (D0 + D1) * 0.5;
				B.DoorsM.Add(Mid);
				const double Outside = Data.HeightAtUnit((Mid + N2 * 1.2) / X.Side);
				const double Grade = FMath::Max(Ground, Outside);
				const double Zf = Grade + FloorUp;
				const FVector2d In = -N2 * DoorDepth;
				const FLinearColor Reveal = Wall * 0.85f;
				static const TCHAR* DoorPaints[] = { TEXT("f2f0ea"), TEXT("1f2326"), TEXT("7b2d26"), TEXT("2c3e57"), TEXT("2f4f3a"), TEXT("6b4a2f"), TEXT("5a5f63"), TEXT("f2f0ea") };
				const FLinearColor Leaf = bOutbuilding ? Srgb(TEXT("e9e7e1")) : Srgb(DoorPaints[Hash(H, 53) % 8]);
				// The wall under the door (to the floor) and the recess: leaf, jambs, head and threshold.
				W.Panel(D0, D1, Bottom, Zf, N2, Wall, Kind::Trim, Along0 + DoorS, Ground); // plain wall: no window row ends in it
				W.Panel(D0 + In, D1 + In, Zf, Zf + DoorH, N2, bHome || bOutbuilding ? Leaf : Srgb(TEXT("3a3f44")), bHome || bOutbuilding ? Kind::Trim : Kind::Railing, 0.0, Ground);
				W.Panel(D0, D0 + In, Zf, Zf + DoorH, T, Reveal, Kind::Trim, 0.0, Ground);
				W.Panel(D1 + In, D1, Zf, Zf + DoorH, -T, Reveal, Kind::Trim, 0.0, Ground);
				{
					const FVector2d Q[4] = { D0, D1, D1 + In, D0 + In };
					W.Flat(Q, Zf + DoorH, false, Reveal, Kind::Trim);
					W.Flat(Q, Zf, true, Srgb(TEXT("b8b4aa")), Kind::Terrazzo);
				}
				// The casing: 90 mm, 30 mm proud, white on a house, dark bronze on a shop or office.
				const FLinearColor Casing = bHome ? WeatheredPaint(Srgb(TEXT("f4f2ec")), MaxTrimAlbedo) : Srgb(TEXT("3a3f44"));
				if (!bOutbuilding)
				{
					W.Slab(D0 - T * 0.09, D0, N2, 0.0, 0.03, Zf, Zf + DoorH + 0.09, Casing, Kind::Trim, 0.0, Ground, false, false);
					W.Slab(D1, D1 + T * 0.09, N2, 0.0, 0.03, Zf, Zf + DoorH + 0.09, Casing, Kind::Trim, 0.0, Ground, false, false);
					W.Slab(D0 - T * 0.09, D1 + T * 0.09, N2, 0.0, 0.03, Zf + DoorH, Zf + DoorH + 0.09, Casing, Kind::Trim, 0.0, Ground, false, false);
				}
				// Steps: 0.18 m risers and 0.28 m treads (IRC R311.7) down from a landing (a house's
				// stoop 1.0 m deep, else 0.3 m), each step its own block so no two faces share a plane.
				const double Rise = Zf - Grade;
				if (Rise > 0.05)
				{
					const int32 Steps = FMath::Max(1, FMath::RoundToInt(Rise / 0.18));
					const double Landing = bHome ? 1.0 : 0.3;
					const FVector2d S0 = D0 - T * 0.45, S1 = D1 + T * 0.45;
					const FLinearColor Concrete = Srgb(TEXT("b8b4aa"));
					W.Slab(S0, S1, N2, 0.0, Landing, Grade - 0.25, Zf, Concrete, Kind::Terrazzo, 0.0, Ground, false, false);
					for (int32 j = Steps - 1; j >= 1; --j)
					{
						const double Out0 = Landing + (Steps - 1 - j) * 0.28, Out1 = Out0 + 0.28;
						W.Slab(S0, S1, N2, Out0, Out1, Grade - 0.25, Grade + j * Rise / Steps, Concrete, Kind::Terrazzo, 0.0, Ground, false, false);
					}
				}

				// A small porch roof on two posts over most house doors (share, pitch and sizes are estimates), where the
				// wall leaves room under the eaves.
				const double HoodZ = Zf + 2.36;
				if (bHome && !bOutbuilding && Unit(Hash(H, 74)) < 0.65 && HoodZ + 0.75 < Top - 0.2)
				{
					const FVector2d H0 = D0 - T * 0.55, H1 = D1 + T * 0.55, O = N2 * 1.15;
					const FLinearColor Roofing = Srgb(TEXT("4A4642"));
					W.Panel(H0 + O, H1 + O, HoodZ, HoodZ + 0.17, N2, Casing, Kind::Trim, 0.0, Ground);
					const FVector2d Q[4] = { H0, H1, H1 + O, H0 + O };
					W.Flat(Q, HoodZ, false, Casing, Kind::Trim);
					const FVector2D NoUv[4] = { FVector2D(0, 2), FVector2D(1, 2), FVector2D(1, 3), FVector2D(0, 3) };
					auto Pt = [](const FVector2d& P, double Z) { return FVector3d(P.X, P.Y, Z); };
					const FVector3d SideA[4] = { Pt(H0, HoodZ), Pt(H0 + O, HoodZ), Pt(H0 + O, HoodZ + 0.17), Pt(H0, HoodZ + 0.67) };
					const FVector3d SideB[4] = { Pt(H1, HoodZ), Pt(H1 + O, HoodZ), Pt(H1 + O, HoodZ + 0.17), Pt(H1, HoodZ + 0.67) };
					W.Quad(SideA, FVector(-T.X, -T.Y, 0.0), Casing, NoUv, Kind::Trim);
					W.Quad(SideB, FVector(T.X, T.Y, 0.0), Casing, NoUv, Kind::Trim);
					const FVector2d Over = N2 * 1.23; // the shingles run 8 cm past the fascia
					const FVector3d Slope[4] = { Pt(H0 - T * 0.06, HoodZ + 0.69), Pt(H1 + T * 0.06, HoodZ + 0.69), Pt(H1 + T * 0.06 + Over, HoodZ + 0.17), Pt(H0 - T * 0.06 + Over, HoodZ + 0.17) };
					W.Quad(Slope, FVector(N2.X * 0.52, N2.Y * 0.52, 1.23).GetSafeNormal(), Roofing, NoUv, Kind::Trim);
					const double PostFoot = Rise > 0.05 ? Zf : Grade - 0.2;
					for (const FVector2d& P : { D0 - T * 0.43, D1 + T * 0.31 }) W.Slab(P, P + T * 0.12, N2, 0.84, 0.96, PostFoot, HoodZ, Casing, Kind::Trim, 0.0, Ground, true, false);
				}
				return Zf + DoorH;
			};

			// Rounded, worn corners and the plinth (OsdsWallCorner); not on a canopy or overhang.
			const bool bBuildingEdges = OsdsWallCorner::IsOn();
			const bool bPlinth = bBuildingEdges && !bFloating;
			const double PlinthH = 0.2 + 0.3 * Unit(Hash(H, 61));
			const bool bPaintedPlinth = WallMat == OsdsWallMaterial::Render;
			// Weathered cast concrete, sRGB 140 (linear 0.26; estimate: weathered concrete reflects 0.2-0.35).
			FLinearColor PlinthColour = bPaintedPlinth ? Wall * 0.78f : Srgb(TEXT("8C8882"));
			PlinthColour.A = Wall.A;
			const float PlinthSeed = bPaintedPlinth ? W.Seed
				: OsdsWallMaterial::Pack(OsdsMaterialLayer::Code(OsdsWallMaterial::Concrete, OsdsMaterialLayer::IsOn() ? OsdsMaterialLayer::ConcreteCast : 0), FMath::Frac(W.Seed));

			const double PlinthTopM = bPlinth ? PlinthH : 0.15;
			// Real frames, sills, shutters, corner boards and a frieze on houses; sills, lintels and pilasters on plain
			// street walls (4.2; the Owner: buildings "a bit thin and lack of detail, especially houses"). The panes and
			// rooms stay drawn in the shader; these stand round them, so a wall has depth, edges and shadows. Sizes:
			// 1x4 casing (89 mm), 2 in sill nose, 1x4 corner boards (US house trim stock); depths are estimates.
			const int32 WinSeedBin = FMath::Clamp(FMath::FloorToInt(FMath::Frac(W.Seed) * 4096.f), 0, 4095);
			const double WinSeed = WinSeedBin / 4096.0;
			const double WinBayW = 2.5 + 0.8 * FMath::Frac(WinSeed * 7.13);
			const double WinW = WinBayW * (0.46 + 0.16 * FMath::Frac(WinSeed * 3.71));
			// Windows half in the ground (osds.World.WallDepth): where the ground climbs along a wall, the rows it covers are left
			// out bay by bay, as a real basement wall is blank there. Only on buildings the ground climbs at all.
			const int32 WallDepth = OsdsWallDepth::Level();
			const bool bClimbs = WallDepth > 0 && bDetailed && X.B.TerrainN > 0 && Highest > Ground + 0.75;
			const double ShaderStoreyM = Wall.A > 0.995f ? 3.1 : 2.4 + 4.0 * FMath::RoundToDouble(Wall.A * 255.0) / 255.0; // as the shader reads it
			auto HiddenAt = [&](const FVector2d& A, const FVector2d& T, const FVector2d& N2, double Len, int32 Bay)
			{
				const double S = 0.5 * Len + Bay * WinBayW;
				double Grade = -TNumericLimits<double>::Max();
				for (const double D : { -0.5 * WinW, 0.5 * WinW }) Grade = FMath::Max(Grade, X.B.TerrainHeightAt(A + T * FMath::Clamp(S + D, 0.0, Len) + N2 * 0.15));
				return OsdsWallDepth::RowsUnderGround(Ground, Grade, ShaderStoreyM);
			};
			auto GrammarParts = [&](int32 i, const FVector2d& A, const FVector2d& T, const FVector2d& N2, double Len, float Role)
			{
				// Main Street's fronts have their own cornice and lots (below).
				if (Arc[i] || PorchEdge[i] || (bMainStreet && Front[i])) return;
				OsdsFacade::FWall Wl;
				Wl.LenM = Len;
				Wl.RiseM = Top + Parapet - Ground;
				Wl.StoreyM = Wall.A > 0.995f ? 3.1 : 2.4 + 4.0 * FMath::RoundToDouble(Wall.A * 255.0) / 255.0; // as the shader reads it
				Wl.Rows = FMath::FloorToInt((FacadeGridTop(Ground, Top + Parapet, FloorH, Front[i]) - Ground) / FloorH + 0.01);
				Wl.BayM = WinBayW; Wl.WindowM = WinW; Wl.SeedBin = WinSeedBin;
				Wl.Share = Role > 0.005f ? FMath::FloorToInt(Role * 48.f) % 10 : 9;
				Wl.bStreet = Street[i]; Wl.bShopFront = Front[i]; Wl.bParty = Party[i]; Wl.bWorks = bWorks;
				Wl.bSignAtTop = Front[i] && (Height < FloorH + 1.2 || Taken[i].ContainsByPredicate([](const FVector3d& Span) { return Span.Z == 1.0; }));
				Wl.bBack = !Street[i] && !FrontDir.IsZero() && FVector2d::DotProduct(N2, FrontDir) < -0.7;
				Wl.bMasonry = WallMat == OsdsWallMaterial::Brick || WallMat == OsdsWallMaterial::Stone;
				const bool bBefore = Row.YearBuilt > 0 ? Row.YearBuilt < 1945 : (bMainStreet || (BP && BP->Facts.Has(TEXT("era:before_1945"))));
				const bool bAfter = Row.YearBuilt > 0 ? Row.YearBuilt > 1975 : (BP && BP->Facts.Has(TEXT("era:after_1975")));
				Wl.Era = bBefore ? 0 : (bAfter ? 2 : 1);
				if (i == DoorEdge) { Wl.Door0 = DoorS; Wl.Door1 = DoorS + DoorW; }
				Wl.Hash = H;
				Wl.bDepth = WallDepth > 1;
				if (bClimbs && !Front[i])
				{
					const int32 Bays = FMath::Min(40, FMath::CeilToInt(0.5 * Len / WinBayW) + 1);
					Wl.FirstBay = -Bays;
					for (int32 Bay = -Bays; Bay <= Bays; ++Bay) Wl.Hidden.Add(static_cast<uint8>(FMath::Clamp(HiddenAt(A, T, N2, Len, Bay), 0, 255)));
				}
				TArray<OsdsFacade::FPart> Parts;
				OsdsFacade::Plan(Wl, Parts);
				const FLinearColor Trim = WallMat == OsdsWallMaterial::Brick ? Srgb(Hash(H, 403) % 3 == 0 ? TEXT("8f8577") : TEXT("b8b0a2"))
					: (Hash(H, 403) % 3 == 0 ? WeatheredPaint(Wall * 1.2f) : FLinearColor(Wall.R * 0.82f, Wall.G * 0.82f, Wall.B * 0.82f, 1.f));
				const FLinearColor Pier(Wall.R * 0.92f, Wall.G * 0.92f, Wall.B * 0.92f, 1.f);
				for (const OsdsFacade::FPart& P : Parts)
				{
					FLinearColor C = Trim;
					if (P.Part == OsdsFacade::EPart::Pier) C = Pier;
					else if (P.Part == OsdsFacade::EPart::DockDoor) C = Srgb(TEXT("c9cac6"));
					else if (P.Part == OsdsFacade::EPart::DockFrame) C = Srgb(TEXT("3a3f44"));
					else if (P.Part == OsdsFacade::EPart::Downspout) C = Srgb(TEXT("8a8c8a"));
					C.A = 1.f;
					const float PartKind = P.Part == OsdsFacade::EPart::Downspout || P.Part == OsdsFacade::EPart::DockDoor ? Kind::Metal : Kind::Trim;
					const FVector2d P0 = A + T * P.S0, P1 = A + T * P.S1, O = N2 * P.OutM;
					const double Z0 = Ground + P.Z0 - (P.Z0 <= 0.0 ? 0.3 : 0.0), Z1 = Ground + P.Z1;
					W.Panel(P0 + O, P1 + O, Z0, Z1, N2, C, PartKind, P.S0, Ground);
					if (P.bSides)
					{
						W.Panel(P0, P0 + O, Z0, Z1, -T, C, PartKind, 0.0, Ground);
						W.Panel(P1 + O, P1, Z0, Z1, T, C, PartKind, 0.0, Ground);
					}
					const FVector2d Q[4] = { P0, P1, P1 + O, P0 + O };
					if (P.bTop) W.Flat(Q, Z1, true, C, PartKind);
					if (P.bUnder) W.Flat(Q, Z0, false, C, PartKind);
				}
			};
			auto WallParts = [&](int32 i, const FVector2d& A, const FVector2d& T, const FVector2d& N2, double Len, float Role, int32 Corners)
			{
				if (bBigWalls) { GrammarParts(i, A, T, N2, Len, Role); return; }
				if (!bDetailed || bCurtain || bMainStreet || bOutbuilding || Arc[i] || PorchEdge[i] || Front[i] || Len < 1.2) return;
				const bool bBack = !Street[i] && !FrontDir.IsZero() && FVector2d::DotProduct(N2, FrontDir) < -0.7;
				const bool bPlainWall = !bHome;
				if (bPlainWall && (!Street[i] || bWorks)) return;
				const double WallTop = Top + Parapet;
				static const TCHAR* TrimHex[] = { TEXT("f4f2ec"), TEXT("f4f2ec"), TEXT("f4f2ec"), TEXT("d8cfbd"), TEXT("4a443d") };
				const FLinearColor Paint = bPlainWall ? (WallMat == OsdsWallMaterial::Brick ? Srgb(TEXT("b8b0a2")) : FLinearColor(Wall.R * 0.82f, Wall.G * 0.82f, Wall.B * 0.82f, 1.f))
					: WeatheredPaint(Srgb(TrimHex[Hash(H, 71) % 5]), MaxTrimAlbedo);
				// A strip on the wall from S0 to S1 (metres from A), Z0 to Z1, Out proud: its face and the edges asked for.
				auto Strip = [&](double S0, double S1, double Z0, double Z1, double Out, const FLinearColor& C, bool bSides, bool bTop, bool bUnder)
				{
					const FVector2d P0 = A + T * S0, P1 = A + T * S1, O = N2 * Out;
					W.Panel(P0 + O, P1 + O, Z0, Z1, N2, C, Kind::Trim, S0, Ground);
					if (bSides)
					{
						W.Panel(P0, P0 + O, Z0, Z1, -T, C, Kind::Trim, 0.0, Ground);
						W.Panel(P1 + O, P1, Z0, Z1, T, C, Kind::Trim, 0.0, Ground);
					}
					const FVector2d Q[4] = { P0, P1, P1 + O, P0 + O };
					if (bTop) W.Flat(Q, Z1, true, C, Kind::Trim);
					if (bUnder) W.Flat(Q, Z0, false, C, Kind::Trim);
				};
				const bool bDoorHere = i == DoorEdge;
				auto HitsDoor = [&](double S0, double S1) { return bDoorHere && S1 > DoorS - 0.12 && S0 < DoorS + DoorW + 0.12; };

				if (!bBack)
				{
					const int32 Code = Role > 0.005f ? FMath::FloorToInt(Role * 48.f) : 9;
					const int32 Share = Code % 10;
					const bool bPairs = Code >= 10;
					// The storey the shader reads: the wall colour's alpha in 8 bits.
					const double Storey = Wall.A > 0.995f ? 3.1 : 2.4 + 4.0 * FMath::RoundToDouble(Wall.A * 255.0) / 255.0;
					const int32 Rows = FMath::Min(bPlainWall ? 3 : 4, FMath::FloorToInt((OsdsTileDetail::FacadeGridTop(Ground, WallTop, FloorH, false) - Ground) / FloorH + 0.01));
					const bool bShutters = bHome && Street[i] && bPairs && Unit(Hash(H, 72)) < 0.4; // share an estimate
					static const TCHAR* ShutterHex[] = { TEXT("1f2326"), TEXT("2c3e57"), TEXT("2f4f3a"), TEXT("6b2b25"), TEXT("3b3631"), TEXT("5a5f63") };
					const FLinearColor ShutterC = Srgb(ShutterHex[Hash(H, 73) % 6]);
					const int32 Bays = FMath::Min(40, FMath::CeilToInt(0.5 * Len / WinBayW) + 1);
					for (int32 Bay = -Bays; Bay <= Bays; ++Bay)
					{
						if (!OsdsWindowRole::HasWindow(Bay, WinSeedBin, Share, bPairs)) continue;
						const bool bEven = (FMath::Abs(Bay) % 2) == 0;
						const double X0 = bPairs ? (bEven ? WinBayW - WinW - 0.15 : 0.15) : 0.5 * (WinBayW - WinW);
						const double S0 = (Bay - 0.5) * WinBayW + X0 + 0.5 * Len, S1 = S0 + WinW;
						if (S0 < 0.12 || S1 > Len - 0.12) continue;
						for (int32 Row = bClimbs ? HiddenAt(A, T, N2, Len, Bay) : 0; Row < Rows; ++Row)
						{
							if (Row == 0 && HitsDoor(S0, S1)) continue;
							const double Z0 = Ground + Row * Storey + 0.95, Z1 = Ground + (Row + 1) * Storey - 0.68;
							constexpr double Case = 0.089;
							Strip(S0 - Case - 0.02, S1 + Case + 0.02, Z1, Z1 + (bPlainWall ? 0.16 : 0.11), 0.055, Paint, true, true, true); // head
							Strip(S0 - Case - 0.03, S1 + Case + 0.03, Z0 - 0.06, Z0, 0.085, Paint, true, true, true);                   // sill
							if (bPlainWall || !Street[i]) continue;
							Strip(S0 - Case, S0, Z0, Z1, 0.04, Paint, true, false, false);
							Strip(S1, S1 + Case, Z0, Z1, 0.04, Paint, true, false, false);
							if (!bShutters) continue;
							// A shutter on the pair's outer side, where the wall has room for it.
							const double H0 = bEven ? S0 - Case - 0.40 : S1 + Case + 0.02, H1 = H0 + 0.38;
							if (H0 > 0.15 && H1 < Len - 0.15 && !(Row == 0 && HitsDoor(H0, H1))) Strip(H0, H1, Z0 - 0.02, Z1 + 0.02, 0.032, ShutterC, true, true, false);
						}
					}
				}
				if (bHome)
				{
					// Corner boards on lap siding, and a frieze under the eaves.
					if (WallMat == OsdsWallMaterial::Siding)
					{
						if (Corners & OsdsWallCorner::StartConvex) Strip(-0.024, 0.089, Ground + PlinthTopM, Top, 0.024, Paint, true, false, true);
						if (Corners & OsdsWallCorner::EndConvex) Strip(Len - 0.089, Len + 0.024, Ground + PlinthTopM, Top, 0.024, Paint, true, false, true);
					}
					if (bPitched) Strip(0.0, Len, Top - 0.30, Top - 0.08, 0.022, Paint, false, false, true);
					return;
				}
				// A long plain wall: shallow pilasters between every second pair of bays and a band under the coping.
				if (Len >= 12.0 && WallTop - Ground > 2.8)
				{
					const FLinearColor Pier(Wall.R * 0.9f, Wall.G * 0.9f, Wall.B * 0.9f, 1.f);
					const int32 Lines = FMath::Min(30, FMath::CeilToInt(0.5 * Len / WinBayW));
					for (int32 k = -Lines; k <= Lines; k += 2)
					{
						const double S = (k - 0.5) * WinBayW + 0.5 * Len;
						if (S < 0.4 || S > Len - 0.4 || HitsDoor(S - 0.18, S + 0.18)) continue;
						Strip(S - 0.18, S + 0.18, Ground - 0.3, WallTop - 0.28, 0.07, Pier, true, false, false);
					}
					Strip(0.0, Len, WallTop - 0.28, WallTop, 0.09, Pier, true, false, true);
				}
			};

			for (int32 i = 0; i < N; ++i)
			{
				const FVector2d A = Ring[i], C = Ring[(i + 1) % N];
				const double Len = FVector2d::Distance(A, C);
				if (Len < 0.05) continue;
				const FVector2d T = (C - A) / Len;
				const FVector2d N2 = EdgeNormal(i);
				const float Role = RoleOf(i);
				const double Along0 = -0.5 * Len; // windows centre on each facade
				const bool bPorch = PorchEdge[i];
				// Ends that meet a rounded corner run on into it (no gap in the wrapped bands).
				const bool bArcBefore = Arc[(i + N - 1) % N], bArcAfter = Arc[(i + 1) % N];
				const double Ext = Arc[i] ? 0.06 : 0.0;
				const FVector2d BandA = Arc[i] ? A - T * Ext : (bArcBefore ? A : A + T * 0.15);
				const FVector2d BandC = Arc[i] ? C + T * Ext : (bArcAfter ? C : C - T * 0.15);
				// Its two corners (OsdsWallCorner): outside (convex) or inside, where the wall turns more than
				// about 17 degrees; none on a rounded corner's chords.
				int32 Corners = 0;
				if (bBuildingEdges && !Arc[i])
				{
					const double TurnA = FVector2d::DotProduct(EdgeDirOf(Ring, (i + N - 1) % N), N2);
					const double TurnC = FVector2d::DotProduct(EdgeDirOf(Ring, (i + 1) % N), N2);
					if (!bArcBefore) Corners |= TurnA > 0.3 ? OsdsWallCorner::StartConvex : (TurnA < -0.3 ? OsdsWallCorner::StartConcave : 0);
					if (!bArcAfter) Corners |= TurnC < -0.3 ? OsdsWallCorner::EndConvex : (TurnC > 0.3 ? OsdsWallCorner::EndConcave : 0);
				}
				// +along runs A to C, along up x N2 when the ring winds with Sign 1 (EdgeNormalOf); the shader needs the side.
				if (Corners != 0 && Sign < 0.0) Corners |= OsdsWallCorner::Mirrored;
				W.Corner = FVector2D(0.5 * Len, Corners);

				const double WallStart = bPorch ? Ground + FloorH : Bottom;
				// Street fronts: shop glass in the ground storey, and on Art Deco hotels the
				// coloured uplight wash that lights Ocean Drive at night. A rounded corner is
				// plain stucco (its windows would be cut by the chords).
				const float WallKind = Arc[i] ? Kind::Trim : !Front[i] ? Kind::Wall : bPorch ? (bDeco ? Kind::DecoUpper : Kind::Wall) : (bDeco ? Kind::DecoFront : Kind::WallFront);
				// The window grid fits the wall (Detroit, Woodward: a top row of windows cut by the
				// roof line read as battlements, shop glass ran up to the parapet, towers had windows
				// to the top): rows on whole storeys only, the last one where its glass ends 0.4 m or
				// more under the wall's top; above it a plain band in the wall's own colour (the
				// shader's stucco without the grid, so no seam).
				TArray<FVector2d, TInlineAllocator<8>> ShopDoors; // along this edge: the plinth stops at each
				auto FacadeWall = [&](const FVector2d& P0, const FVector2d& P1, double Z0, double Zt, const FLinearColor& Colour, float WKind, double Along)
				{
					const bool bGrid = WKind == Kind::Wall || WKind == Kind::WallFront || WKind == Kind::DecoFront || WKind == Kind::DecoUpper;
					const bool bShopKind = WKind == Kind::WallFront || WKind == Kind::DecoFront;
					const double Split = bGrid ? FMath::Clamp(FacadeGridTop(Ground, Zt, FloorH, bShopKind), Z0, Zt) : Zt;
					if (bShopKind && WallDepth > 1 && Z0 < Ground + 0.3)
					{
						TArray<FVector2d> Doors;
						OsdsWallDepth::ShopDoors(FVector2d::Distance(P0, P1), WinSeedBin, Doors);
						const double From = FVector2d::DotProduct(P0 - A, T);
						for (const FVector2d& D : Doors) ShopDoors.Add(D + FVector2d(From, From));
					}
					// (Bays are counted from the wall's middle; a Main Street lot counts from its own, and is left whole.)
					const bool bWallBays = FMath::IsNearlyEqual(FVector2d::DotProduct(P0 - A, T) - 0.5 * Len, Along, 0.01);
					if (bClimbs && bGrid && !bShopKind && bWallBays && Z0 < Ground + 0.3 && Split > Z0 + 0.01)
					{
						// Runs of bays with the same rows under the ground: a blank foot, and the windows over it.
						const double L = FVector2d::Distance(P0, P1);
						const int32 B0 = FMath::RoundToInt(Along / WinBayW), B1 = FMath::Max(B0, FMath::RoundToInt((Along + L) / WinBayW));
						double S0 = 0.0;
						int32 Under = HiddenAt(A, T, N2, Len, B0);
						for (int32 Bay = B0; Bay <= B1; ++Bay)
						{
							const int32 Next = Bay < B1 ? HiddenAt(A, T, N2, Len, Bay + 1) : -1;
							if (Next == Under) continue;
							const double S1 = Bay < B1 ? FMath::Clamp((Bay + 0.5) * WinBayW - Along, S0, L) : L;
							if (S1 > S0 + 0.01)
							{
								const FVector2d Q0 = P0 + T * S0, Q1 = P0 + T * S1;
								const double Foot = Under > 0 ? FMath::Clamp(Ground + Under * ShaderStoreyM, Z0, Split) : Z0;
								if (Foot > Z0 + 0.01) W.Panel(Q0, Q1, Z0, Foot, N2, Colour, Kind::Wall + OsdsWindowRole::Encode(0.0, true), Along + S0, Ground);
								if (Split > Foot + 0.01) W.Panel(Q0, Q1, Foot, Split, N2, Colour, WKind + Role, Along + S0, Ground);
							}
							S0 = FMath::Max(S0, S1);
							Under = Next;
						}
					}
					else if (Split > Z0 + 0.01) W.Panel(P0, P1, Z0, Split, N2, Colour, bGrid ? WKind + Role : WKind, Along, Ground);
					if (Zt > FMath::Max(Split, Z0) + 0.01) W.Panel(P0, P1, FMath::Max(Split, Z0), Zt, N2, Colour, bGrid ? Kind::Wall + OsdsWindowRole::Encode(0.0, false) : WKind, Along, Ground);
				};
				if (bCurtain)
				{
					// A glass curtain wall over a lobby storey: mullions every 1.5 m and a spandrel
					// band at every floor slab; the glass ends at a slab line, the band above it in the
					// frame's colour (not a missing floor).
					const double Lobby = Ground + 4.5;
					const FLinearColor Frame = Srgb(TEXT("3A3F44"));
					FacadeWall(A, C, WallStart, Lobby, Wall, Front[i] ? Kind::WallFront : Kind::Wall, Along0);
					const double GlassTop = bFitFacadeGrid
						? FMath::Clamp(Lobby + FMath::FloorToDouble(FMath::Max(Top + Parapet - 0.6 - Lobby, 0.0) / FloorH) * FloorH, Lobby, Top + Parapet)
						: Top + Parapet;
					if (GlassTop > Lobby + 0.01) W.Panel(A, C, Lobby, GlassTop, N2, Wall, Kind::Railing, Along0, Ground);
					if (Top + Parapet > GlassTop + 0.01) W.Panel(A, C, GlassTop, Top + Parapet, N2, Frame, Kind::Metal, Along0, Ground);
					const int32 Mullions = FMath::FloorToInt(Len / 1.5);
					for (int32 k = 1; k < Mullions; ++k)
					{
						const FVector2d P = A + T * (k * Len / Mullions);
						W.Slab(P - T * 0.035, P + T * 0.035, N2, 0.0, 0.12, Lobby, Top + Parapet, Frame, Kind::Metal, 0.0, Ground, false, false);
					}
					for (double Z = Lobby + FloorH; Z < Top - 0.5; Z += FloorH)
					{
						W.Slab(A, C, N2, 0.0, 0.06, Z - 0.45, Z + 0.05, Frame, Kind::Metal, Along0, Ground, false, true);
					}
				}
				else
				{
					if (bMainStreet && Front[i] && Len >= 12.0 && !bMappedColour && !(BP && BP->bColourFromData))
					{
						// A long Main Street front is a row of narrow lots (6-9 m, as the town was
						// platted): each its own paint or brick, its parapet a little higher or lower,
						// a pilaster at each party wall, its windows centred on its own front.
						double S0 = 0.0;
						int32 Lot = 0;
						while (S0 < Len - 0.5)
						{
							double Width = 6.0 + 3.0 * Unit(Hash(H, 200 + Lot));
							if (Len - (S0 + Width) < 4.0) Width = Len - S0;
							const FVector2d L0 = A + T * S0, L1 = A + T * (S0 + Width);
							FLinearColor LotWall = Lot == 0 ? Wall : MainStreetWalls()[Hash(H, 220 + Lot) % static_cast<uint32>(MainStreetWalls().Num())];
							if (BP && Lot > 0) LotWall = BP->Weathered(LotWall);
							LotWall = WeatheredPaint(LotWall);
							LotWall.A = Wall.A;
							const double Rise = 0.35 * (Hash(H, 240 + Lot) % 3);
							// The building's corners at the first lot's start and the last lot's end; party walls are not corners.
							const bool bLastLot = S0 + Width >= Len - 1e-3;
							const int32 LotCorners = (S0 <= 0.0 ? (Corners & 3) : 0) | (bLastLot ? (Corners & 12) : 0);
							W.Corner = FVector2D(0.5 * Width, LotCorners ? LotCorners | (Corners & OsdsWallCorner::Mirrored) : 0);
							FacadeWall(L0, L1, WallStart, Top + Parapet + Rise, LotWall, WallKind, -0.5 * Width);
							W.Corner = NoCorner;
							if (Rise > 0.0) W.Panel(L1, L0, Top + Parapet, Top + Parapet + Rise, -N2, LotWall, Kind::Trim, -0.5 * Width, Ground);
							if (S0 > 0.0) W.Slab(L0 - T * 0.15, L0 + T * 0.15, N2, 0.0, 0.07, WallStart, Top + Parapet - 0.3, LotWall * 0.85f, Kind::Trim, 0.0, Ground, false, false);
							S0 += Width;
							++Lot;
						}
					}
					else if (i == DoorEdge)
					{
						// The wall round the door: either side of it to the top, and over it from its head.
						const FVector2d D0 = A + T * DoorS, D1 = A + T * (DoorS + DoorW);
						const double Head = Door(A, T, N2, Along0);
						FacadeWall(A, D0, WallStart, Top + Parapet, Wall, WallKind, Along0);
						FacadeWall(D1, C, WallStart, Top + Parapet, Wall, WallKind, Along0 + DoorS + DoorW);
						if (Top + Parapet > Head + 0.01) FacadeWall(D0, D1, Head, Top + Parapet, Wall, WallKind, Along0 + DoorS);
					}
					else
					{
						FacadeWall(A, C, WallStart, Top + Parapet, Wall, WallKind, Along0);
					}
				}
				W.Corner = NoCorner;
				WallParts(i, A, T, N2, Len, Role, Corners);
				// What the brush needs to know of this wall (OsdsBrush): a plain standing wall, not a porch, a curve or a glass tower.
				if (!bFloating && !bPorch && !Arc[i] && !bCurtain && !bOutbuilding && !Party[i] && Len >= 1.5)
				{
					FOsdsBrushWall& K = B.BrushWalls.AddDefaulted_GetRef();
					K.A = A; K.C = C; K.N = N2;
					K.GroundM = Ground; K.TopM = Top + Parapet;
					K.StoreyM = Wall.A > 0.995f ? 3.1 : 2.4 + 4.0 * FMath::RoundToDouble(Wall.A * 255.0) / 255.0;
					K.BayM = WinBayW; K.WindowM = WinW; K.SeedBin = WinSeedBin;
					K.PlinthM = bPlinth ? PlinthH : 0.0;
					if (i == DoorEdge) { K.Door0 = DoorS; K.Door1 = DoorS + DoorW; }
					K.Colour = Wall;
					K.Age = Row.YearBuilt > 1700 ? FMath::Clamp((2026 - Row.YearBuilt) / 100.f, 0.f, 1.f) : static_cast<float>(0.25 + 0.5 * Unit(Hash(H, 911)));
					K.Rows = FMath::FloorToInt((FacadeGridTop(Ground, Top + Parapet, FloorH, Front[i]) - Ground) / FloorH + 0.01);
					K.Material = static_cast<uint8>(FMath::Clamp(WallMat, 0, 6));
					const int32 RoleCode = Role > 0.005f ? FMath::FloorToInt(Role * 48.f) : 9;
					K.Share = static_cast<uint8>(RoleCode % 10); K.bPairs = RoleCode >= 10;
					K.bShop = Front[i]; K.bPitched = bPitched;
				}
				// A plinth at the wall's foot (4.0; the Owner: buildings' edges "too hard and perfect"): the
				// foundation or base course standing out of the ground, so the wall does not meet the ground in
				// one ruled line. A house's foundation shows at least 6 in (0.15 m) above grade (IRC R404.1.6);
				// here 0.2-0.5 m, 2.5 cm proud of the wall (estimates). Painted render keeps a darker band of its
				// own paint; other walls stand on concrete. Not across a door, nor under a porch.
				if (bPlinth && !bPorch)
				{
					const double Out = 0.025;
					const double Up = Ground + PlinthH;
					const float SavedSeed = W.Seed;
					W.Seed = PlinthSeed;
					auto Plinth = [&](double S0, double S1, bool bStart, bool bEnd)
					{
						// Outside corners: the two plinths meet round the corner; inside, they stop at the other one.
						const double E0 = bStart ? ((Corners & OsdsWallCorner::StartConvex) ? Out : ((Corners & OsdsWallCorner::StartConcave) ? -Out : 0.0)) : 0.0;
						const double E1 = bEnd ? ((Corners & OsdsWallCorner::EndConvex) ? Out : ((Corners & OsdsWallCorner::EndConcave) ? -Out : 0.0)) : 0.0;
						const double Span = (S1 + E1) - (S0 - E0);
						if (Span < 0.05) return;
						const int32 Ends = (bStart ? (Corners & 3) : 0) | (bEnd ? (Corners & 12) : 0);
						W.Corner = FVector2D(0.5 * Span, Ends ? Ends | (Corners & OsdsWallCorner::Mirrored) : 0);
						W.Slab(A + T * (S0 - E0), A + T * (S1 + E1), N2, 0.0, Out, Bottom, Up, PlinthColour, Kind::Trim, -0.5 * Span, Ground, false, false);
						W.Corner = NoCorner;
					};
					if (i == DoorEdge && !bCurtain)
					{
						Plinth(0.0, DoorS, true, false);
						Plinth(DoorS + DoorW, Len, false, true);
					}
					else if (!ShopDoors.IsEmpty())
					{
						double S0 = 0.0;
						for (int32 d = 0; d < ShopDoors.Num(); ++d)
						{
							Plinth(S0, ShopDoors[d].X, d == 0, false);
							S0 = ShopDoors[d].Y;
						}
						Plinth(S0, Len, false, true);
					}
					else
					{
						Plinth(0.0, Len, true, true);
					}
					W.Seed = SavedSeed;
				}
				// The parapet's inside, seen from above and from taller neighbours.
				if (Parapet > 0.05) W.Panel(C, A, Top, Top + Parapet, -N2, Wall, Kind::Trim, Along0, Ground);
				// A coping on the parapet (Detroit: flat roofs had no roof edge): 0.34 m across, 0.1 m
				// high, a shade darker than the wall. Main Street fronts keep their cornice; curtain
				// walls end in the frame band; rounded corners are chords.
				if (bFitFacadeGrid && Parapet > 0.05 && !bCurtain && !Arc[i] && !(bMainStreet && Front[i]))
				{
					W.Slab(A, C, N2, -0.3, 0.04, Top + Parapet, Top + Parapet + 0.1, Wall * 0.82f, Kind::Trim, Along0, Ground, false, false);
				}
				// Main Street: a projecting cornice under the parapet's coping and a belt course
				// over the shopfronts, in a cream or darker trim (the commercial blocks of 1880-1930).
				if (bMainStreet && Front[i] && Len >= 2.0)
				{
					const FLinearColor Cornice = Unit(Hash(H, 29)) < 0.5 ? Srgb(TEXT("E8DFC9")) : Wall * 0.72f;
					if (bCornice)
					{
						W.Slab(A, C, N2, 0.0, 0.42, Top + Parapet - 0.32, Top + Parapet - 0.08, Cornice, Kind::Trim, Along0, Ground, false, true);
						W.Slab(A, C, N2, 0.0, 0.18, Top + Parapet - 0.62, Top + Parapet - 0.32, Cornice, Kind::Trim, Along0, Ground, false, true);
						W.Slab(A, C, N2, 0.0, 0.08, Top - 0.45, Top - 0.2, Cornice, Kind::Trim, Along0, Ground, false, true);
					}
					if (Height >= FloorH + 2.0)
					{
						W.Slab(A, C, N2, 0.0, 0.12, Ground + FloorH - 0.05, Ground + FloorH + 0.25, Cornice, Kind::Trim, Along0, Ground, false, true);
					}
				}

				if (bPorch)
				{
					const double PorchD = PorchDepth[i];
					const double Floor = Ground + 0.45;
					const double Ceiling = Ground + FloorH;
					const FVector2d Ai = A - N2 * PorchD, Ci = C - N2 * PorchD;
					const FLinearColor Tile = Srgb(TEXT("D9D2C3"));
					W.Panel(A, C, Ground - 0.1, Floor, N2, Tile, Kind::Terrazzo, Along0, Ground);
					const FVector2d FloorQ[4] = { A, C, Ci, Ai };
					W.Flat(FloorQ, Floor, true, Tile, Kind::Terrazzo);
					W.Flat(FloorQ, Ceiling, false, Accent, Kind::Trim);
					W.Panel(Ai, Ci, Floor, Ceiling, N2, Wall, Kind::Storefront, Along0, Ground);
					const int32 Columns = FMath::Max(2, FMath::RoundToInt(Len / 4.2) + 1);
					for (int32 k = 0; k < Columns; ++k)
					{
						const double S = FMath::Lerp(0.3, Len - 0.3, k / static_cast<double>(Columns - 1));
						const FVector2d P0 = A + T * (S - 0.17), P1 = A + T * (S + 0.17);
						W.Slab(P0, P1, N2, -0.36, -0.02, Floor, Ceiling, Accent, Kind::Trim, 0.0, Ground, true, false);
					}
				}

				// Tables under market umbrellas on the sidewalk (or the porch) in front of the street
				// front, every 3.2 m, clear of the carriageway.
				if (bCafe && Front[i] && !Arc[i] && Len >= 5.0)
				{
					FOsdsMeshData& PropsMesh = B.Layer(EOsdsTileLayer::Props);
					FWriter Pw{ PropsMesh, W.Seed };
					const FLinearColor Pole = Srgb(TEXT("D8D8D2")), Table = Srgb(TEXT("E9E7E1"));
					const double Out = bPorch ? -0.5 * PorchDepth[i] : 2.3;
					const double Floor = bPorch ? Ground + 0.45 : Ground + 0.1;
					for (double Sx = 1.6; Sx <= Len - 1.6; Sx += 3.2)
					{
						const FVector2d P = A + T * Sx + N2 * Out;
						FOsdsRoadHit Hit;
						// The umbrella is 2.6 m across with its rim at 2.15 m: no part of it over a road, on a porch or not.
						if ((!bPorch && Roads.FindCarriageway(P, Hit, INDEX_NONE, 0.6)) || !Roads.CanStandAt(P, 1.5)) continue;
						// The rim reaches 1.3 m: it also stays clear of the tile edge, where the next tile's road is not known.
						if (!Roads.CanStandAt(P + T * 1.4, 0.0) || !Roads.CanStandAt(P - T * 1.4, 0.0) || !Roads.CanStandAt(P + N2 * 1.4, 0.0) || !Roads.CanStandAt(P - N2 * 1.4, 0.0)) continue;
						// Pole and table.
						Pw.Slab(P - T * 0.025, P + T * 0.025, N2, -0.025, 0.025, Floor, Floor + 2.35, Pole, Kind::Metal, 0.0, Ground, true, false);
						Pw.Slab(P - T * 0.4, P + T * 0.4, N2, -0.4, 0.4, Floor + 0.72, Floor + 0.76, Table, Kind::Trim, 0.0, Ground, true, true);
						// The canopy: an octagonal cone, 2.6 m across, its rim at 2.15 m.
						const FVector3d Apex(P.X, P.Y, Floor + 2.6);
						FVector3d Rim[8];
						for (int32 k = 0; k < 8; ++k)
						{
							const double Ang = UE_DOUBLE_TWO_PI * (k + 0.5) / 8.0;
							Rim[k] = FVector3d(P.X + 1.3 * FMath::Cos(Ang), P.Y + 1.3 * FMath::Sin(Ang), Floor + 2.15);
						}
						const int32 Top0 = PropsMesh.Positions.Num();
						PropsMesh.Add(FVector(Apex * 100.0), FVector::UpVector, Umbrella, FVector2D(0.0, 2.6), FVector2D(Kind::Trim, W.Seed));
						for (int32 k = 0; k < 8; ++k)
						{
							const FVector Nrm = FVector(FVector3d(Rim[k].X - P.X, Rim[k].Y - P.Y, 1.3 * 1.3 / 0.45).GetSafeNormal());
							PropsMesh.Add(FVector(Rim[k] * 100.0), Nrm, Umbrella, FVector2D(k * 1.0, 2.15), FVector2D(Kind::Trim, W.Seed));
						}
						const int32 Under0 = PropsMesh.Positions.Num();
						PropsMesh.Add(FVector((Apex - FVector3d(0, 0, 0.02)) * 100.0), -FVector::UpVector, Umbrella * 0.75f, FVector2D(0.0, 2.6), FVector2D(Kind::Trim, W.Seed));
						for (int32 k = 0; k < 8; ++k)
						{
							PropsMesh.Add(FVector((Rim[k] - FVector3d(0, 0, 0.02)) * 100.0), -FVector::UpVector, Umbrella * 0.75f, FVector2D(k * 1.0, 2.15), FVector2D(Kind::Trim, W.Seed));
						}
						for (int32 k = 0; k < 8; ++k)
						{
							PropsMesh.Tri(Top0, Top0 + 1 + k, Top0 + 1 + (k + 1) % 8, FVector::UpVector);
							PropsMesh.Tri(Under0, Under0 + 1 + k, Under0 + 1 + (k + 1) % 8, -FVector::UpVector);
						}
					}
				}

				// Canvas awnings over the shopfronts: 1.3 m deep, sloping out from the storey line.
				if (Awning[i])
				{
					const FLinearColor Canvas = Unit(Hash(H, 31 + i)) < 0.5 ? Accent : Pick(DecoAccents(), Hash(H, 41 + i));
					const double Zi = Ground + 2.95, Zo = Ground + 2.5;
					const FVector2d A0 = A + T * 0.25, C0 = C - T * 0.25;
					const FVector2d A1 = A0 + N2 * 1.3, C1 = C0 + N2 * 1.3;
					const FVector Up = FVector(N2.X * 0.33, N2.Y * 0.33, 1.0).GetSafeNormal();
					const FVector3d Top4[4] = { FVector3d(A0.X, A0.Y, Zi), FVector3d(C0.X, C0.Y, Zi), FVector3d(C1.X, C1.Y, Zo), FVector3d(A1.X, A1.Y, Zo) };
					const FVector2D UVs[4] = { FVector2D(Along0, 2.95), FVector2D(Along0 + Len, 2.95), FVector2D(Along0 + Len, 2.5), FVector2D(Along0, 2.5) };
					W.Quad(Top4, Up, Canvas, UVs, Kind::Trim);
					const FVector3d Under4[4] = { FVector3d(A0.X, A0.Y, Zi - 0.02), FVector3d(A1.X, A1.Y, Zo - 0.02), FVector3d(C1.X, C1.Y, Zo - 0.02), FVector3d(C0.X, C0.Y, Zi - 0.02) };
					W.Quad(Under4, -Up, Canvas * 0.7f, UVs, Kind::Trim);
					W.Panel(A1, C1, Zo - 0.28, Zo, N2, Canvas, Kind::Trim, Along0, Ground);
				}

				// Eyebrows: cantilevered sunshades over each upper storey's windows, wrapping the
				// rounded corners.
				if (bDeco && Floors >= 2 && (Len >= 3.0 || Arc[i]) && (Front[i] || bEyebrowsAround))
				{
					for (int32 k = 1; k < Floors; ++k)
					{
						const double Z = Ground + k * FloorH + 2.45;
						if (Z > Top - 0.25) break;
						W.Slab(BandA, BandC, N2, 0.0, 0.5, Z, Z + 0.1, Accent, Kind::Trim, Along0, Ground);
					}
				}
				// Painted bands along the floor lines in the trim colour, round the street fronts
				// (the Breakwater's blue stripes, the Avalon's yellow): flush paint, not ledges.
				if (bDeco && bFloorBands && Front[i] && Floors >= 2)
				{
					for (int32 k = 1; k < Floors; ++k)
					{
						const double Z = Ground + k * FloorH;
						if (Z > Top - 0.4) break;
						W.Slab(Arc[i] ? BandA : A, Arc[i] ? BandC : C, N2, 0.0, 0.015, Z - 0.22, Z + 0.2, BandColour, Kind::Trim, Along0, Ground, false, true);
					}
				}
				// Speed lines near the parapet, and a neon tube along it on some hotels.
				if (bDeco && Front[i] && Height > 5.0)
				{
					for (const double Dz : { 0.35, 0.62, 0.89 })
					{
						W.Slab(Arc[i] ? BandA : A, Arc[i] ? BandC : C, N2, 0.0, 0.05, Top - Dz, Top - Dz + 0.11, Accent, Kind::Trim, Along0, Ground);
					}
					if (bNeonParapet)
					{
						W.Slab(Arc[i] ? BandA : A + T * 0.1, Arc[i] ? BandC : C - T * 0.1, N2, 0.02, 0.07, Top + Parapet - 0.18, Top + Parapet - 0.13, Neon, Kind::Neon, Along0, Ground);
					}
				}
				// Balconies on the condominium towers: a slab and a glass rail every storey.
				if (bTower && Len >= 6.0)
				{
					for (int32 k = 1; k < Floors; ++k)
					{
						const double Z = Ground + k * FloorH;
						if (Z > Top - 1.5) break;
						W.Slab(A + T * 0.3, C - T * 0.3, N2, 0.0, 1.3, Z - 0.18, Z, Wall, Kind::Trim, Along0, Ground);
						W.Panel(A + T * 0.3 + N2 * 1.3, C - T * 0.3 + N2 * 1.3, Z, Z + 1.05, N2, Wall, Kind::Railing, Along0, Ground);
					}
				}
			}

			if (TowerForm >= 0)
			{
				const FVector2d A = Ring[Longest], C = Ring[(Longest + 1) % N];
				const FVector2d T = (C - A).GetSafeNormal();
				const FVector2d N2 = EdgeNormal(Longest);
				const FVector2d Mid = (A + C) * 0.5;
				const double Z0 = Ground + FloorH;
				const FLinearColor Steel = Srgb(TEXT("B8BCBE"));
				if (TowerForm == 0)
				{
					// The stepped tower over the entrance, with neon up its edges.
					const double Width = FMath::Clamp(LongestLen * 0.16, 2.2, 3.6);
					const double Rise = 2.0 + 2.5 * Unit(Hash(H, 11));
					const double Z1 = Top + Parapet + Rise;
					const FVector2d P0 = Mid - T * (0.5 * Width), P1 = Mid + T * (0.5 * Width);
					W.Slab(P0, P1, N2, -0.6, 0.45, Z0, Z1, Wall, Kind::Trim, -0.5 * Width, Ground, true, true);
					const FVector2d Q0 = Mid - T * (0.28 * Width), Q1 = Mid + T * (0.28 * Width);
					W.Slab(Q0, Q1, N2, -0.4, 0.25, Z1, Z1 + 1.3, Accent, Kind::Trim, -0.28 * Width, Ground, true, false);
					for (const double Sx : { -1.0, 1.0 })
					{
						const FVector2d E = Mid + T * (Sx * (0.5 * Width - 0.1));
						W.Slab(E - T * 0.03, E + T * 0.03, N2, 0.45, 0.51, Z0 + 0.6, Z1 - 0.15, Neon, Kind::Neon, 0.0, Ground, false, true);
					}
					W.Slab(P0 + T * 0.1, P1 - T * 0.1, N2, 0.45, 0.51, Z1 - 0.21, Z1 - 0.15, Neon, Kind::Neon, 0.0, Ground, false, true);
				}
				else if (TowerForm == 1)
				{
					// Three pylons rising through the parapet, the parapet stepped up between them,
					// a flagpole on each.
					const double Spacing = FMath::Clamp(LongestLen * 0.15, 2.4, 4.6);
					const double Rise = 0.9 + 0.8 * Unit(Hash(H, 11));
					W.Slab(Mid - T * Spacing, Mid + T * Spacing, N2, -0.3, 0.02, Top + Parapet - 0.05, Top + Parapet + 0.7, Wall, Kind::Trim, -Spacing, Ground, true, false);
					for (int32 k = -1; k <= 1; ++k)
					{
						const FVector2d Pc = Mid + T * (k * Spacing);
						const double Z1 = Top + Parapet + Rise + (k == 0 ? 0.5 : 0.0);
						W.Slab(Pc - T * 0.32, Pc + T * 0.32, N2, -0.4, 0.32, Z0 + 0.4, Z1, Wall, Kind::Trim, -0.32, Ground, true, true);
						// Grooves: two slim ribs down each pylon's face.
						for (const double Sx : { -0.16, 0.16 })
						{
							W.Slab(Pc + T * (Sx - 0.035), Pc + T * (Sx + 0.035), N2, 0.32, 0.38, Z0 + 0.6, Z1 - 0.3, Accent, Kind::Trim, 0.0, Ground, false, true);
						}
						const FVector2d F = Pc - N2 * 0.04;
						W.Slab(F - T * 0.025, F + T * 0.025, N2, -0.025, 0.025, Z1, Z1 + 4.5, Steel, Kind::Metal, 0.0, Ground, true, false);
					}
				}
				else
				{
					// Twin fins standing out of the front, framing the entrance bay, taller than the roof.
					const double Gap = FMath::Clamp(LongestLen * 0.12, 1.6, 3.2);
					const double Z1 = Top + Parapet + 1.6 + 1.6 * Unit(Hash(H, 11));
					for (const double Sx : { -1.0, 1.0 })
					{
						const FVector2d Pc = Mid + T * (Sx * Gap);
						W.Slab(Pc - T * 0.12, Pc + T * 0.12, N2, -0.3, 0.85, Z0 - 0.2, Z1, Accent, Kind::Trim, 0.0, Ground, true, true);
						W.Slab(Pc - T * 0.03, Pc + T * 0.03, N2, 0.85, 0.9, Z0 + 0.3, Z1 - 0.2, Neon, Kind::Neon, 0.0, Ground, false, true);
					}
					W.Slab(Mid - T * Gap, Mid + T * Gap, N2, -0.3, 0.02, Top + Parapet - 0.05, Top + Parapet + 0.9, Wall, Kind::Trim, -Gap, Ground, true, false);
				}
			}

			// The roof's Material knowledge entry (the roof's own material code replaces the wall's in UV1.y):
			// the mapped roof:material, else shingle on a pitched roof, a light membrane on a flat one,
			// ribbed metal on a works. A roof the rules make tile is clay tile.
			auto RoofSeedFor = [&](bool bPitchedRoof, bool bTileRoof) -> float
			{
				if (!OsdsMaterialLayer::IsOn()) return W.Seed;
				OsdsMaterialLayer::FRoofChoice RC;
				RC.RoofMaterial = Row.RoofMaterial;
				RC.bPitched = bPitchedRoof;
				RC.Hash = Hash(H, 46);
				{
					FWallMaterialInput Band; Band.LatDeg = X.LatDeg; Band.LonDeg = X.LonDeg;
					if (BP) { Band.Region = BP->Facts.Strongest(TEXT("region")); Band.Climate = BP->Facts.Strongest(TEXT("climate")); }
					RC.Band = BuildingBand(Band);
				}
				const FString UseLower = Row.Use.ToLower();
				RC.bIndustrial = WallMat == OsdsWallMaterial::Metal || UseLower.Contains(TEXT("industrial")) || UseLower.Contains(TEXT("warehouse"));
				int32 RoofRowId = OsdsMaterialLayer::RoofRow(RC);
				if (bTileRoof && RoofRowId == OsdsMaterialLayer::RoofAsphaltShingle) RoofRowId = OsdsMaterialLayer::RoofTileClay;
				return OsdsWallMaterial::Pack(OsdsMaterialLayer::Code(0, RoofRowId), FMath::Frac(W.Seed));
			};

			// A house's pitched roof over the footprint's box (when the footprint nearly fills it), else one
			// pitched roof over each wing of the outline: a hip or a gable along the long side, a 6:12 pitch,
			// 0.35 m eaves.
			bool bRoofDone = false;
			if (bPitched)
			{
				int32 LongEdge = 0;
				double LongLen = 0.0;
				for (int32 i = 0; i < N; ++i)
				{
					const double D = FVector2d::Distance(Ring[i], Ring[(i + 1) % N]);
					if (D > LongLen) { LongLen = D; LongEdge = i; }
				}
				FVector2d BoxU = EdgeDirOf(Ring, LongEdge);
				FVector2d BoxV(-BoxU.Y, BoxU.X);
				double BU0 = 1e9, BU1 = -1e9, BV0 = 1e9, BV1 = -1e9;
				for (const FVector2d& P : Ring)
				{
					BU0 = FMath::Min(BU0, FVector2d::DotProduct(P, BoxU)); BU1 = FMath::Max(BU1, FVector2d::DotProduct(P, BoxU));
					BV0 = FMath::Min(BV0, FVector2d::DotProduct(P, BoxV)); BV1 = FMath::Max(BV1, FVector2d::DotProduct(P, BoxV));
				}
				// The ridge runs along the box's long side. The longest single edge can be on the short
				// side (a long wall mapped in two pieces), which turned a gable roof across the house.
				if (BU1 - BU0 < BV1 - BV0)
				{
					BoxU = BoxV; BoxV = FVector2d(-BoxU.Y, BoxU.X);
					const double OBU0 = BU0, OBU1 = BU1;
					BU0 = BV0; BU1 = BV1;
					// BoxV is now -OldU: its range is the old BoxU range, negated.
					BV0 = -OBU1; BV1 = -OBU0;
				}
				const double BoxArea = (BU1 - BU0) * (BV1 - BV0);
				// The footprint fills at least 0.62 of its box (estimate): an L-shaped house or one with a garage
				// wing keeps a pitched roof, whose eave then covers the notch like a porch roof. At 0.78 those
				// houses stood under a flat cap. An outline with a real second wing now takes the wing roofs below.
				// OSDS_ROOF_FILL_GATE overrides it (0.78 was the old gate), for before/after frames.
				static const double FillGate = [] { const FString E = FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_ROOF_FILL_GATE")); return E.IsEmpty() ? 0.62 : FCString::Atod(*E); }();
				// The wings of the outline (an L, a T, a garage wing): one pitched roof each, the same pitch,
				// each ridge along its wing's long side. The box roof stays when the main wing alone is more
				// than 0.9 of the outline (estimate: a small notch or bay does not need its own roof).
				const double OutlineArea = FMath::Abs(Area);
				TArray<FRoofWing> Wings;
				RoofWings(Ring, BoxU, BoxV, Wings);
				const double MainShare = Wings.Num() > 0 && OutlineArea > 0.0 ? (Wings[0].U1 - Wings[0].U0) * (Wings[0].V1 - Wings[0].V0) / OutlineArea : 0.0;
				const bool bBoxRoof = BoxArea > 1.0 && OutlineArea / BoxArea > FillGate && (BV1 - BV0) >= 3.0
					&& (Wings.Num() <= 1 || MainShare > 0.9);
				const bool bWingRoofs = !bBoxRoof && Wings.Num() > 0;
				if (bBoxRoof || bWingRoofs)
				{
					// The photograph says clay tile or not where the roof can be read: a light, strongly red roof is tile,
					// a grey one never is (estimate: the photo's saturation is capped at 0.45; brown shingles stay darker).
					FLinearColor SeenRoof(ForceInit);
					const bool bSeenRoof = RoofColourFromAerial(X, Ring, SeenRoof);
					const float SeenMin = FMath::Min3(SeenRoof.R, SeenRoof.G, SeenRoof.B);
					const bool bTile = bSeenRoof
						? SeenRoof.R > SeenRoof.G && SeenRoof.G >= SeenRoof.B && SeenRoof.R - SeenMin > 0.42f * SeenRoof.R && SeenRoof.GetLuminance() > 0.12f
						: Unit(Hash(H, 30)) < ChanceOf(TEXT("detail:tile_roof"), 0.1);
					static const TCHAR* Shingles[] = { TEXT("5E5E5C"), TEXT("4A4642"), TEXT("6F6457"), TEXT("545A61"), TEXT("3F3D3B"), TEXT("7A746C") };
					static const TCHAR* Tiles[] = { TEXT("B5603E"), TEXT("C2734D"), TEXT("A45237"), TEXT("C98A62") };
					FLinearColor RoofC = bTile ? Srgb(Tiles[Hash(H, 31) % 4]) : Srgb(Shingles[Hash(H, 31) % 6]);
					// Aerial when readable, otherwise mapped colour, then the palette.
					RoofC = bSeenRoof ? SeenRoof : ResolveRoofColour(X, Ring, Row.RoofColour, false, RoofC);
					const float PitchedRoofSeed = RoofSeedFor(true, bTile);
				// One pitched roof over the rectangle U0..U1 x V0..V1 (wall lines) of the frame (U, V). The main
				// roof may be a hip and carries the chimney and the downspouts; a wing is a gable.
				auto PitchedRoof = [&](FVector2d U, FVector2d V, double U0, double U1, double V0, double V1, bool bMain)
				{
					// The ridge runs along the rectangle's long side.
					if (U1 - U0 < V1 - V0)
					{
						const FVector2d OldU = U;
						U = V; V = -OldU;
						const double OU0 = U0, OU1 = U1;
						U0 = V0; U1 = V1;
						V0 = -OU1; V1 = -OU0;
					}
					constexpr double Eave = 0.35;
					U0 -= Eave; U1 += Eave; V0 -= Eave; V1 += Eave;
					const double Half = 0.5 * (V1 - V0);
					const double Rise = FMath::Min(0.5 * Half, 3.5);
					const double Zr = Top + Rise;
					auto At = [&](double Uu, double Vv, double Z) { const FVector2d P = U * Uu + V * Vv; return FVector3d(P.X, P.Y, Z); };
					const double Vm = 0.5 * (V0 + V1);
					auto Face = [&](std::initializer_list<FVector3d> Pts, const FLinearColor& C, float SurfaceKind, const FVector& Facing)
					{
						TArray<FVector3d> P(Pts);
						const FVector Nrm = FVector(FVector3d::CrossProduct(P[1] - P[0], P[2] - P[0]).GetSafeNormal());
						const FVector Out = FVector::DotProduct(Nrm, Facing) >= 0.0 ? Nrm : -Nrm;
						const int32 First = Mesh.Positions.Num();
						for (const FVector3d& Q : P)
						{
							Mesh.Add(FVector(Q * 100.0), Out, C, FVector2D(FVector2d::DotProduct(FVector2d(Q.X, Q.Y), U), Q.Z - Ground), FVector2D(SurfaceKind, SurfaceKind == Kind::Roof ? PitchedRoofSeed : W.Seed));
						}
						for (int32 k = 1; k + 1 < P.Num(); ++k) Mesh.Tri(First, First + k, First + k + 1, Out);
					};
					const FVector Up = FVector::UpVector;
					const FVector Uo(U.X, U.Y, 0.0), Vo(V.X, V.Y, 0.0);
					const bool bHip = bMain && (RoofForm == EBuildingRoofForm::Hipped
						|| (RoofForm == EBuildingRoofForm::Unspecified && Unit(Hash(H, 32)) < 0.55 && (U1 - U0) > (V1 - V0) * 1.05));
					const double RidgeHalf = bHip ? FMath::Min(Half, 0.5 * (U1 - U0)) : 0.0;
					const double R0 = bHip ? U0 + RidgeHalf : U0, R1 = bHip ? U1 - RidgeHalf : U1;
					// The two long slopes.
					Face({ At(U0, V0, Top), At(U1, V0, Top), At(R1, Vm, Zr), At(R0, Vm, Zr) }, RoofC, Kind::Roof, Up - Vo);
					Face({ At(U1, V1, Top), At(U0, V1, Top), At(R0, Vm, Zr), At(R1, Vm, Zr) }, RoofC, Kind::Roof, Up + Vo);
					if (bHip)
					{
						Face({ At(U0, V1, Top), At(U0, V0, Top), At(R0, Vm, Zr) }, RoofC, Kind::Roof, Up - Uo);
						Face({ At(U1, V0, Top), At(U1, V1, Top), At(R1, Vm, Zr) }, RoofC, Kind::Roof, Up + Uo);
					}
					else
					{
						// Gable ends: the wall carried up to the ridge on the wall line.
						const double Zg = Zr - Rise * Eave / Half;
						Face({ At(U0 + Eave, V0 + Eave, Top), At(U0 + Eave, V1 - Eave, Top), At(U0 + Eave, Vm, Zg) }, Wall, Kind::Trim, -Uo);
						Face({ At(U1 - Eave, V1 - Eave, Top), At(U1 - Eave, V0 + Eave, Top), At(U1 - Eave, Vm, Zg) }, Wall, Kind::Trim, Uo);
					}
					// Soffits under the eaves, closed by a fascia board at the eave's edge (a 1x8 board shows about
					// 0.18 m; estimate from US house framing).
					constexpr double FasciaM = 0.18;
					const FLinearColor TrimC = Srgb(TEXT("E8E6E0"));
					Face({ At(U0, V0, Top - FasciaM), At(U1, V0, Top - FasciaM), At(U1, V1, Top - FasciaM), At(U0, V1, Top - FasciaM) }, TrimC, Kind::Trim, -Up);
					Face({ At(U0, V0, Top), At(U1, V0, Top), At(U1, V0, Top - FasciaM), At(U0, V0, Top - FasciaM) }, TrimC, Kind::Trim, -Vo);
					Face({ At(U1, V1, Top), At(U0, V1, Top), At(U0, V1, Top - FasciaM), At(U1, V1, Top - FasciaM) }, TrimC, Kind::Trim, Vo);
					if (bHip)
					{
						Face({ At(U0, V1, Top), At(U0, V0, Top), At(U0, V0, Top - FasciaM), At(U0, V1, Top - FasciaM) }, TrimC, Kind::Trim, -Uo);
						Face({ At(U1, V0, Top), At(U1, V1, Top), At(U1, V1, Top - FasciaM), At(U1, V0, Top - FasciaM) }, TrimC, Kind::Trim, Uo);
					}
					// Gutters on the two long eaves (5 in K-style: 0.125 m out, 0.1 m deep; the common US size) and a
					// 3x4 in downspout at each end of one of them, down to the ground (estimates). Tile roofs in the
					// south-west often have none.
					if (!bTile || Unit(Hash(H, 60)) < 0.4)
					{
						static const TCHAR* GutterHex[] = { TEXT("EDEBE6"), TEXT("EDEBE6"), TEXT("EDEBE6"), TEXT("6B5444"), TEXT("8E8F8C") };
						const FLinearColor GutterC = Srgb(GutterHex[Hash(H, 61) % 5]);
						constexpr double GOut = 0.125, GTop = 0.03, GBot = 0.13;
						for (const double Side : { -1.0, 1.0 })
						{
							const double Ve = Side < 0.0 ? V0 : V1, Vg = Ve + Side * GOut;
							const FVector Out = Side < 0.0 ? -Vo : Vo;
							Face({ At(U0, Vg, Top - GTop), At(U1, Vg, Top - GTop), At(U1, Vg, Top - GBot), At(U0, Vg, Top - GBot) }, GutterC, Kind::Trim, Out);
							Face({ At(U0, Ve, Top - GBot), At(U1, Ve, Top - GBot), At(U1, Vg, Top - GBot), At(U0, Vg, Top - GBot) }, GutterC, Kind::Trim, -Up);
							Face({ At(U0, Ve, Top - GTop), At(U0, Vg, Top - GTop), At(U0, Vg, Top - GBot), At(U0, Ve, Top - GBot) }, GutterC, Kind::Trim, -Uo);
							Face({ At(U1, Vg, Top - GTop), At(U1, Ve, Top - GTop), At(U1, Ve, Top - GBot), At(U1, Vg, Top - GBot) }, GutterC, Kind::Trim, Uo);
						}
						const double Vs = Unit(Hash(H, 62)) < 0.5 ? V0 : V1, Sv = Vs == V0 ? -1.0 : 1.0;
						const double Vw = Vs - Sv * Eave; // the wall line under that eave
						if (bMain) for (const double Ud : { U0 + Eave + 0.06, U1 - Eave - 0.06 })
						{
							const double Va = Vw + Sv * 0.01, Vb = Vw + Sv * 0.085, Ua = Ud - 0.05, Ub = Ud + 0.05;
							const double Zb = FMath::Min(Ground, Footing), Zt = Top - GBot - 0.25; // down to the ground as built, with the wall
							// A leader from the gutter back to the wall, then the downspout down the wall.
							Face({ At(Ua, Vs + Sv * 0.04, Top - GBot), At(Ub, Vs + Sv * 0.04, Top - GBot), At(Ub, Vb, Zt), At(Ua, Vb, Zt) }, GutterC, Kind::Trim, Up + (Sv < 0.0 ? -Vo : Vo));
							Face({ At(Ua, Vb, Zt), At(Ub, Vb, Zt), At(Ub, Vb, Zb), At(Ua, Vb, Zb) }, GutterC, Kind::Trim, Sv < 0.0 ? -Vo : Vo);
							Face({ At(Ua, Va, Zt), At(Ua, Vb, Zt), At(Ua, Vb, Zb), At(Ua, Va, Zb) }, GutterC, Kind::Trim, -Uo);
							Face({ At(Ub, Vb, Zt), At(Ub, Va, Zt), At(Ub, Va, Zb), At(Ub, Vb, Zb) }, GutterC, Kind::Trim, Uo);
						}
					}
					// A chimney through the ridge near one end on some houses (fireplaces: more in the cold north,
					// few in the hot south, estimates; the place graph's detail:chimney). Brick, 0.6 x 0.9 m, its top 0.9 m
					// over the ridge (the IRC R1003.9 rule: 3 ft above where it leaves the roof).
					if (bMain && Unit(Hash(H, 63)) < ChanceOf(TEXT("detail:chimney"), 0.3) && (R1 - R0) > 3.0)
					{
						static const TCHAR* BrickHex[] = { TEXT("8A4B3A"), TEXT("7A4436"), TEXT("9B5B45"), TEXT("6E5A4E") };
						const FLinearColor BrickC = Srgb(BrickHex[Hash(H, 64) % 4]);
						const double Uc = Unit(Hash(H, 65)) < 0.5 ? R0 + 1.2 : R1 - 1.2;
						const double Ca = Uc - 0.45, Cb = Uc + 0.45, Va = Vm - 0.3, Vb = Vm + 0.3;
						const double Zb = Zr - Rise * 0.6 / Half - 0.05, Zt = Zr + 0.9;
						Face({ At(Ca, Va, Zt), At(Cb, Va, Zt), At(Cb, Va, Zb), At(Ca, Va, Zb) }, BrickC, Kind::Trim, -Vo);
						Face({ At(Cb, Vb, Zt), At(Ca, Vb, Zt), At(Ca, Vb, Zb), At(Cb, Vb, Zb) }, BrickC, Kind::Trim, Vo);
						Face({ At(Ca, Vb, Zt), At(Ca, Va, Zt), At(Ca, Va, Zb), At(Ca, Vb, Zb) }, BrickC, Kind::Trim, -Uo);
						Face({ At(Cb, Va, Zt), At(Cb, Vb, Zt), At(Cb, Vb, Zb), At(Cb, Va, Zb) }, BrickC, Kind::Trim, Uo);
						// The concrete crown, a little wider than the stack.
						const double Ov = 0.04;
						Face({ At(Ca - Ov, Va - Ov, Zt + 0.06), At(Cb + Ov, Va - Ov, Zt + 0.06), At(Cb + Ov, Vb + Ov, Zt + 0.06), At(Ca - Ov, Vb + Ov, Zt + 0.06) }, Srgb(TEXT("8C8984")), Kind::Trim, Up);
						Face({ At(Ca - Ov, Va - Ov, Zt + 0.06), At(Cb + Ov, Va - Ov, Zt + 0.06), At(Cb + Ov, Va - Ov, Zt), At(Ca - Ov, Va - Ov, Zt) }, Srgb(TEXT("8C8984")), Kind::Trim, -Vo);
						Face({ At(Cb + Ov, Vb + Ov, Zt + 0.06), At(Ca - Ov, Vb + Ov, Zt + 0.06), At(Ca - Ov, Vb + Ov, Zt), At(Cb + Ov, Vb + Ov, Zt) }, Srgb(TEXT("8C8984")), Kind::Trim, Vo);
					}
				};
					if (bBoxRoof)
					{
						PitchedRoof(BoxU, BoxV, BU0, BU1, BV0, BV1, true);
						bRoofDone = true;
					}
					else
					{
						for (int32 w = 0; w < Wings.Num(); ++w) PitchedRoof(BoxU, BoxV, Wings[w].U0, Wings[w].U1, Wings[w].V0, Wings[w].V1, w == 0);
						// The flat cap below stays under the wing roofs: it closes any part of the outline
						// that no wing covers (it is hidden under the slopes everywhere else).
					}
				}
			}

			// Roof: a light, gravel-and-membrane cool roof.
			if (!bRoofDone)
			{
				TArray<int32> Tris;
				FLinearColor RoofColour = bRegionDeco ? Srgb(TEXT("C9C6BF")) : FLinearColor(0.42f, 0.41f, 0.39f);
				// Aerial when readable, otherwise mapped colour, then the palette.
				RoofColour = ResolveRoofColour(X, Ring, Row.RoofColour, !bFloating, RoofColour);
				const int32 Base = Mesh.Positions.Num();
				const float FlatRoofSeed = RoofSeedFor(false, false);
				for (const FVector2d& P : Ring) Mesh.Add(Cm3(P, Top), FVector::UpVector, RoofColour, FVector2D(P.X, P.Y), FVector2D(Kind::Roof, FlatRoofSeed));
				if (OsdsTileBuilder::Triangulate(Ring, Tris))
				{
					for (int32 t = 0; t + 2 < Tris.Num(); t += 3) Mesh.Tri(Base + Tris[t], Base + Tris[t + 1], Base + Tris[t + 2], FVector::UpVector);
				}
				else
				{
					FVector2d Centre = FVector2d::ZeroVector;
					for (const FVector2d& P : Ring) Centre += P;
					Centre /= N;
					const int32 Hub = Mesh.Add(Cm3(Centre, Top), FVector::UpVector, RoofColour, FVector2D(Centre.X, Centre.Y), FVector2D(Kind::Roof, FlatRoofSeed));
					for (int32 i = 0; i < N; ++i) Mesh.Tri(Hub, Base + i, Base + (i + 1) % N, FVector::UpVector);
				}
				// Air handlers, vents and dishes on it, bins and condensers round the back (not on a house or a grandstand).
				if (!bFloating && !bRaceway && !bPitched && !bNetShed) OsdsScenery::BuildPlant(X, Ring, Street, Ground, Top, Hash(H, 61));
				if (bFloating)
				{
					// The underside of a canopy or overhang.
					const int32 Under = Mesh.Positions.Num();
					for (const FVector2d& P : Ring) Mesh.Add(Cm3(P, Bottom), -FVector::UpVector, Wall, FVector2D(P.X, P.Y), FVector2D(Kind::Trim, W.Seed));
					for (int32 t = 0; t + 2 < Tris.Num(); t += 3) Mesh.Tri(Under + Tris[t], Under + Tris[t + 1], Under + Tris[t + 2], -FVector::UpVector);
				}
			}
			double LowM = Bottom, HighM = Top;
			for (int32 I = FirstVertex; I < Mesh.Positions.Num(); ++I)
			{
				const double HeightM = Mesh.Positions[I].Z * 0.01;
				LowM = FMath::Min(LowM, HeightM);
				HighM = FMath::Max(HighM, HeightM);
			}
			B.AddBuildingFootprint(MoveTemp(Ring), LowM, HighM);
			++B.Buildings;
		}
		if (Mesh.UV2.Num() > 0) while (Mesh.UV2.Num() < Mesh.Positions.Num()) Mesh.UV2.Add(NoCorner);
	}

	FPalmDimensions PalmDimensions(int32 Variant, double Scale)
	{
		const uint32 H = Hash(0x5A1Au, static_cast<uint32>(Variant) * 7919u + 13u);
		const double TrunkH = 8.0 + 8.0 * (Variant + 0.5) / PalmVariants;
		const double Lean = FMath::Tan(FMath::DegreesToRadians(4.0 + 12.0 * Unit(Hash(H, 5)))) * TrunkH * 0.65;
		return { (Lean + 5.9) * Scale, (TrunkH + 4.5) * Scale };
	}

	void BuildPalmVariant(int32 Variant, FOsdsMeshData& Trunks, FOsdsMeshData& Fronds)
	{
		// One coconut palm at the origin (cm), leaning toward +X. The variants differ in
		// height, lean and frond seeds; each tile places them with its own yaw and scale.
		const uint32 H = Hash(0x5A1Au, static_cast<uint32>(Variant) * 7919u + 13u);
		const float Seed = static_cast<float>(Unit(Hash(H, 3)));
		const double TrunkH = 8.0 + 8.0 * (Variant + 0.5) / PalmVariants;
		const double LeanDeg = 4.0 + 12.0 * Unit(Hash(H, 5));
		const FVector2d LeanDir(1.0, 0.0);
		const FVector2d P(0.0, 0.0);
		const double Z0 = -0.2;

		// Trunk: a tapering, curving tube with a swollen bole.
		constexpr int32 Sides = 6, Rings = 10;
		auto Centre = [&](double U)
		{
			const double Bend = FMath::Tan(FMath::DegreesToRadians(LeanDeg)) * TrunkH * (U - 0.35 * U * U);
			return FVector3d(P.X + LeanDir.X * Bend, P.Y + LeanDir.Y * Bend, Z0 + TrunkH * U);
		};
		auto Radius = [&](double U) { return 0.15 + 0.09 * FMath::Exp(-U * 18.0) - 0.03 * U; };
		const FLinearColor BarkColour = FLinearColor::FromSRGBColor(FColor(178, 172, 160));
		const int32 First = Trunks.Positions.Num();
		for (int32 r = 0; r <= Rings; ++r)
		{
			const double U = r / static_cast<double>(Rings);
			const FVector3d C = Centre(U);
			for (int32 sd = 0; sd <= Sides; ++sd)
			{
				const double A = UE_DOUBLE_TWO_PI * sd / Sides;
				const FVector Nrm(FMath::Cos(A), FMath::Sin(A), 0.0);
				const FVector3d V = C + FVector3d(Nrm) * Radius(U);
				Trunks.Add(FVector(V * 100.0), Nrm, BarkColour, FVector2D(sd / static_cast<double>(Sides), TrunkH * U), FVector2D(Kind::Bark, Seed));
			}
		}
		for (int32 r = 0; r < Rings; ++r)
		for (int32 sd = 0; sd < Sides; ++sd)
		{
			const int32 I0 = First + r * (Sides + 1) + sd, I1 = I0 + 1, I2 = I0 + Sides + 2, I3 = I0 + Sides + 1;
			Trunks.Quad(I0, I1, I2, I3, Trunks.Normals[I0] + Trunks.Normals[I1]);
		}

		// Crown: 16 fronds, 4-5.5 m, arching then drooping, leaflets hanging in a V.
		const FVector3d Crown = Centre(1.0);
		constexpr int32 FrondCount = 16;
		for (int32 f = 0; f < FrondCount; ++f)
		{
			const uint32 Hf = Hash(H, 100 + f);
			const double Az = UE_DOUBLE_TWO_PI * (f + 0.4 * Unit(Hf)) / FrondCount;
			const double Rise = FMath::DegreesToRadians(45.0 - 60.0 * (f % 3) / 2.0 + 10.0 * (Unit(Hash(Hf, 1)) - 0.5));
			const double Length = 4.0 + 1.5 * Unit(Hash(Hf, 2));
			const double Droop = FMath::DegreesToRadians(55.0 + 35.0 * Unit(Hash(Hf, 3)));
			const FVector3d Out(FMath::Cos(Az), FMath::Sin(Az), 0.0);
			const FVector3d Side(-FMath::Sin(Az), FMath::Cos(Az), 0.0);
			// Older, lower fronds yellow and brown.
			const bool bOld = (f % 3) == 2 && Unit(Hash(Hf, 4)) < 0.35;
			const FLinearColor Leaf = bOld ? FLinearColor::FromSRGBColor(FColor(150, 132, 72)) : FLinearColor::FromSRGBColor(FColor(52, 84, 30)).Desaturate(0.1f * Unit(Hash(Hf, 5)));
			constexpr int32 Segs = 5;
			FVector3d Rachis[Segs + 1];
			Rachis[0] = Crown;
			for (int32 k = 1; k <= Segs; ++k)
			{
				const double S = (k - 0.5) / Segs;
				const double Elev = Rise - Droop * S * S;
				Rachis[k] = Rachis[k - 1] + (Out * FMath::Cos(Elev) + FVector3d(0, 0, 1) * FMath::Sin(Elev)) * (Length / Segs);
			}
			for (const double Wing : { -1.0, 1.0 })
			{
				const int32 Base = Fronds.Positions.Num();
				for (int32 k = 0; k <= Segs; ++k)
				{
					const double S = k / static_cast<double>(Segs);
					const double Width = 0.95 * FMath::Pow(FMath::Sin(UE_DOUBLE_PI * FMath::Clamp(S * 0.92 + 0.08, 0.0, 1.0)), 0.6);
					const FVector3d Hang = (Side * Wing * FMath::Cos(FMath::DegreesToRadians(35.0)) - FVector3d(0, 0, 1) * FMath::Sin(FMath::DegreesToRadians(35.0)));
					const FVector3d Tip = Rachis[k] + Hang * Width;
					const FVector Up = FVector(FVector3d::CrossProduct(Hang, Rachis[FMath::Min(k + 1, Segs)] - Rachis[FMath::Max(k - 1, 0)]).GetSafeNormal() * -Wing);
					const FVector Nrm = (Up.Z < 0.0 ? -Up : Up);
					Fronds.Add(FVector(Rachis[k] * 100.0), Nrm, Leaf, FVector2D(S, 0.0), FVector2D(Kind::Frond, Seed + f * 0.0137f));
					Fronds.Add(FVector(Tip * 100.0), Nrm, Leaf, FVector2D(S, Wing), FVector2D(Kind::Frond, Seed + f * 0.0137f));
				}
				for (int32 k = 0; k < Segs; ++k)
				{
					const int32 I0 = Base + 2 * k, I1 = I0 + 2, I2 = I0 + 3, I3 = I0 + 1;
					Fronds.Quad(I0, I1, I2, I3, Fronds.Normals[I0]);
				}
			}
		}
	}

	void BuildPalms(const FContext& X)
	{
		// The context record says which palms grow here (Köppen class and region); without one, the old rule.
		const float Weight = X.Cells ? X.Cells->SpeciesWeight(TEXT("cocos_nucifera")) : 1.0f;
		if (!IsCoconutPalmRegion(X.LatDeg, X.LonDeg) || Weight <= 0.0f || CVarPalms.GetValueOnAnyThread() == 0) return;
		FOsdsTileBuild& B = X.B;
		const TSharedRef<const FGroundPlan> Plan = GroundPlan(X);

		// Lummus Park and the city's lawns: coconut palms about 10 m apart, never on a
		// path, a road or its first 2.5 m, in water or a building. Each is an instance of
		// one of the shared palm meshes (UOsdsWorldResources::PalmMeshes).
		constexpr double Spacing = 10.5;
		const int32 Cells = FMath::FloorToInt(X.Side / Spacing);
		const uint32 TileHash = X.Cells ? X.Cells->TileSeed : GetTypeHash(X.Data.Id);
		for (int32 gy = 0; gy < Cells; ++gy)
		for (int32 gx = 0; gx < Cells; ++gx)
		{
			const uint32 H = Hash(TileHash, static_cast<uint32>(gy * 4099 + gx));
			if (Unit(H) > 0.42 * Weight) continue;
			const FVector2d P((gx + 0.5 + 0.7 * (Unit(Hash(H, 1)) - 0.5)) * Spacing, (gy + 0.5 + 0.7 * (Unit(Hash(H, 2)) - 0.5)) * Spacing);
			if (!X.IsVegetation(P) || !Plan->MayStand(P, 2.5, FGroundPlan::AtTileEdge | FGroundPlan::OffPath)) continue;
			// Coconut palms lean, mostly away from the trade wind toward the land.
			FOsdsPalmInstance Palm;
			Palm.LocationCm = Cm3(P, B.TerrainHeightAt(P));
			Palm.YawDeg = static_cast<float>(200.0 + 140.0 * Unit(Hash(H, 6)));
			Palm.Scale = static_cast<float>(0.88 + 0.24 * Unit(Hash(H, 7)));
			Palm.Variant = static_cast<uint8>(Hash(H, 4) % PalmVariants);
			const FPalmDimensions Space = PalmDimensions(Palm.Variant, Palm.Scale);
			const double BaseM = Palm.LocationCm.Z * 0.01;
			if (B.IntersectsBuilding(P, Space.RadiusM, BaseM, BaseM + Space.HeightM)) continue;
			B.PalmInstances.Add(Palm);
			++B.Palms;
		}
	}

	void BuildCarlaVerges(const FContext& X)
	{
		static IConsoleVariable* Verges = IConsoleManager::Get().RegisterConsoleVariable(TEXT("osds.World.CarlaVerges"), 1,
			TEXT("1 (default): roadside grass and bushes from the CARLA art where it is fetched; 0: none."), ECVF_Default);
		if (!Verges || Verges->GetInt() == 0) return;
		const FString Band = OsdsCarlaCatalog::BandAt(X.LatDeg, X.LonDeg);
		const TArray<int32> Grass = OsdsCarlaCatalog::Find(TEXT("grass"), Band);
		const TArray<int32> Bushes = OsdsCarlaCatalog::Find(TEXT("bush"), Band);
		if (Grass.IsEmpty() && Bushes.IsEmpty()) return;
		// Clumps a metre of verge: lush in the wet and northern bands, thin in the desert.
		static IConsoleVariable* FoliageScale = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.FoliageScale"));
		const double Density = (Band == TEXT("dry") ? 0.25 : Band == TEXT("tropic") ? 0.8 : Band == TEXT("south") ? 0.9 : 1.0)
			* FMath::Clamp(FoliageScale ? static_cast<double>(FoliageScale->GetFloat()) : 1.0, 0.25, 2.0);
		const FOsdsRoadNetwork& Roads = X.B.Roads;
		const TSharedRef<const FGroundPlan> Plan = GroundPlan(X);
		constexpr int32 MaxInstances = 9000;
		for (int32 r = 0; r < Roads.Ribbons.Num(); ++r)
		{
			const FOsdsRibbon& R = Roads.Ribbons[r];
			if (R.bService || R.St.Num() < 2) continue;
			// A race track's verge: grass past the kerb and the run-off, not on it (a car that runs wide
			// meets the run-off first). Real circuits leave 3 to 15 m of mown or gravel run-off (estimate,
			// Laguna Seca and Lime Rock aerials); the grass grows from there out.
			const bool bTrackVerge = R.bTrack;
			if (bTrackVerge && OsdsTrackVenue::GroundOn()) continue; // its grounds are mown: no weeds and no bushes
			if (!bTrackVerge && OsdsTileData::InUrbanArea(X.Data)) continue; // a town mows its roadsides too
			for (int32 k = 0; k + 1 < R.St.Num(); ++k)
			{
				const FOsdsRibbonStation& A = R.St[k];
				const double Len = R.St[k + 1].S - A.S;
				const int32 Count = FMath::Max(0, FMath::RoundToInt(Len * (bTrackVerge ? 3.0 : 2.0) * Density)); // both sides
				for (int32 n = 0; n < Count && X.B.PropInstances.Num() < MaxInstances; ++n)
				{
					const uint32 H = Hash(GetTypeHash(X.Data.Id), static_cast<uint32>(r * 7919 + k * 131 + n));
					const double Along = Unit(Hash(H, 1)) * Len;
					const double SideSign = (n & 1) ? 1.0 : -1.0;
					// Only rural edges grow a verge: a kerbed or built-up side has a sidewalk or a town
					// edge there (grass sprouted from downtown Chicago's sidewalks without this).
					const FOsdsRibbonSide& Side = R.Sides[SideSign > 0.0 ? 1 : 0];
					if (!bTrackVerge && (!Side.Edge.IsValidIndex(k) || Side.Edge[k] != EOsdsRoadEdge::Rural)) continue;
					if (Side.Cut.IsValidIndex(k) && Side.Cut[k]) continue;
					const bool bBush = !Bushes.IsEmpty() && Unit(Hash(H, 2)) < (bTrackVerge ? 0.03 : 0.07);
					const double Out = A.HalfW + (bTrackVerge ? (bBush ? 14.0 + 20.0 * Unit(Hash(H, 3)) : 6.0 + 22.0 * Unit(Hash(H, 3)))
						: OsdsRoadSection::RuralShoulderM + (bBush ? 1.5 + 6.0 * Unit(Hash(H, 3)) : 0.65 + 4.5 * Unit(Hash(H, 3))));
					const FVector2d P = A.C + A.T * Along + A.R * (SideSign * Out);
					if (P.X < 0.5 || P.Y < 0.5 || P.X > X.Side - 0.5 || P.Y > X.Side - 0.5) continue;
					// Check the actual bend as well as the source station. Allow for a model's
					// spread beyond its root (estimated radii from the verge models).
					const double Setback = OsdsRoadSection::RuralShoulderM + (bBush ? 1.5 : 0.65);
					// Every verge but water, paths, drives and buildings: rural roads cross fields with no mapped land cover.
					if (!Plan->MayStand(P, Setback, FGroundPlan::AtTileEdge | FGroundPlan::OffPath)) continue;
					const TArray<int32>& Pool = bBush ? Bushes : Grass;
					if (Pool.IsEmpty()) continue;
					const int32 Entry = Pool[Hash(H, 4) % Pool.Num()];
					const FOsdsCarlaEntry& E = OsdsCarlaCatalog::Entries()[Entry];
					FOsdsPropInstance I;
					I.Entry = Entry;
					I.LocationCm = FVector(P.X * 100.0, P.Y * 100.0, X.B.TerrainHeightAt(P) * 100.0 - 3.0);
					I.YawDeg = static_cast<float>(360.0 * Unit(Hash(H, 5)));
					I.Scale = static_cast<float>(FMath::Lerp(E.MinScale, E.MaxScale, Unit(Hash(H, 6))));
					X.B.PropInstances.Add(I);
				}
			}
		}
		UE_LOG(LogTemp, Verbose, TEXT("CARLA verges: %d clumps (%s band)"), X.B.PropInstances.Num(), *Band);
	}

	FStreetLightPlan StreetLightPlan(const FStreetLightInput& In)
	{
		FStreetLightPlan P;
		const bool bLink = In.Class.EndsWith(TEXT("_link"));
		const FString Base = bLink ? In.Class.LeftChop(5) : In.Class;
		const bool bLitYes = In.bLitMapped && In.bLit;
		// The map says it is dark, or maps the lamps themselves: the map decides.
		if (In.bLitMapped && !In.bLit) return P;
		if (In.MappedLamps >= 2 && In.MappedLamps * 120.0 >= In.LengthM) { P.Pattern = EStreetLightPattern::MappedOnly; return P; }
		if (In.bDeco)
		{
			// Miami Beach's Art Deco district: post-top lanterns both sides (matched to the reference frame).
			P.Pattern = EStreetLightPattern::Staggered; P.SpacingM = 33.0; P.PoleM = 5.2; P.bPostTop = true;
			return P;
		}
		if (Base == TEXT("motorway") || Base == TEXT("trunk"))
		{
			// Freeways are lit at interchanges and in some cities only: where the map says so (estimate: none otherwise).
			if (bLitYes) { P.Pattern = EStreetLightPattern::OneSide; P.SpacingM = 61.0; P.PoleM = 12.2; }
			return P;
		}
		// Open country: no street lights (rural roads are lit at a few warranted junctions only).
		if (!In.bBuiltUp && !bLitYes) return P;
		if (Base == TEXT("primary") || Base == TEXT("secondary") || Base == TEXT("tertiary"))
		{
			// Arterials and collectors: 150-250 ft between lights (Phoenix, Corpus Christi and San Angelo standards);
			// 30 ft poles; wide streets alternate sides (estimate: from 14 m of pavement).
			P.PoleM = 9.1;
			if (In.WidthM >= 14.0) { P.Pattern = EStreetLightPattern::Staggered; P.SpacingM = 61.0; }
			else { P.Pattern = EStreetLightPattern::OneSide; P.SpacingM = 55.0; }
			return P;
		}
		// Local streets: a light at each intersection and mid-block ones 300-600 ft apart on one side
		// (Boise, Durham, Sacramento County, Moorhead and Chula Vista standards); 25 ft poles.
		P.Pattern = EStreetLightPattern::Junctions; P.SpacingM = 110.0; P.PoleM = 7.6;
		return P;
	}

	int32 BuildGroundScatter(const FContext& X)
	{
		static const bool bOffFlag = FParse::Param(FCommandLine::Get(), TEXT("OsdsNoGroundScatter")); // before/after frame checks
		if (bOffFlag || CVarGroundScatter.GetValueOnAnyThread() == 0 || X.B.Mask.Num() != OsdsGroundMask::Size * OsdsGroundMask::Size) return 0;
		const FString Band = OsdsCarlaCatalog::BandAt(X.LatDeg, X.LonDeg);
		const TArray<FOsdsCarlaEntry>& Catalogue = OsdsCarlaCatalog::Entries();
		// Every band's grass and pebbles (Find with a band leaves out the rushes and the dry grass elsewhere).
		TArray<int32> Tufts, Dry, Rushes, Shrubs, Pebbles;
		for (int32 i = 0; i < Catalogue.Num(); ++i)
		{
			const FString& Key = Catalogue[i].Key;
			if (Catalogue[i].Kind == TEXT("pebble")) Pebbles.Add(i);
			else if (Catalogue[i].Kind == TEXT("grass")) (Key.Contains(TEXT("Rushes")) ? Rushes : Key.Contains(TEXT("SmallGrass")) ? Dry : Tufts).Add(i);
		}
		Shrubs = OsdsCarlaCatalog::Find(TEXT("bush"), Band);
		if (Dry.IsEmpty()) Dry = Tufts;
		if (Tufts.IsEmpty() && Pebbles.IsEmpty()) return 0;

		const TSharedRef<const FGroundPlan> Plan = GroundPlan(X);
		auto MaskAt = [&](const FVector2d& P)
		{
			const int32 S = OsdsGroundMask::Size;
			const int32 Mx = FMath::Clamp(FMath::FloorToInt(P.X / X.Side * S), 0, S - 1), My = FMath::Clamp(FMath::FloorToInt(P.Y / X.Side * S), 0, S - 1);
			return X.B.Mask[My * S + Mx];
		};
		// What the photograph shows at a point: green growth, brown or tan (dry grass, the golden
		// hills of a California summer), or grey (bare rock, gravel, pavement the map does not have).
		enum class EPhoto : uint8 { Unknown, Green, Brown, Grey };
		const FOsdsAerialImage* A = X.Aerial && X.Aerial->Width > 0 ? X.Aerial : nullptr;
		const FIntPoint Z14 = OsdsGeo::AerialTileOf(X.Data.Id);
		const FVector2d CellUnit(X.Data.Id.X - Z14.X * 4, X.Data.Id.Y - Z14.Y * 4);
		auto PhotoAt = [&](const FVector2d& P) -> EPhoto
		{
			if (!A) return EPhoto::Unknown;
			const int32 Px = FMath::Clamp(FMath::FloorToInt((P.X / X.Side + CellUnit.X) / 4.0 * A->Width), 0, A->Width - 1);
			const int32 Py = FMath::Clamp(FMath::FloorToInt((P.Y / X.Side + CellUnit.Y) / 4.0 * A->Height), 0, A->Height - 1);
			const FColor C = A->Pixels[Py * A->Width + Px];
			const double Sum = FMath::Max(1.0, static_cast<double>(C.R + C.G + C.B));
			// Excess green (2G - R - B) over brightness above 0.05: a canopy or a watered lawn (estimate,
			// from the aerials of the test places). Saturation under 0.12: grey.
			if ((2.0 * C.G - C.R - C.B) / Sum > 0.05) return EPhoto::Green;
			const double Mx = FMath::Max3(C.R, C.G, C.B), Mn = FMath::Min3(C.R, C.G, C.B);
			if ((Mx - Mn) / FMath::Max(1.0, Mx) < 0.12) return EPhoto::Grey;
			return C.R >= C.B ? EPhoto::Brown : EPhoto::Grey;
		};

		// A jittered 1.5 m grid: up to one piece in 2.25 m2. Density per ground (estimates, from the
		// Street View look at verges, pasture and dirt lots): tufts on 30 % of the grass cells, pebbles
		// on a quarter of the bare ones, a low shrub in one green cell in 80.
		constexpr double Step = 1.5;
		constexpr int32 MaxScatter = 70000; // above what a tile reaches, so a full tile is never cut off in its south rows
		const FOsdsRoadNetwork& Roads = X.B.Roads;
		const int32 N = FMath::FloorToInt(X.Side / Step);
		// Only where a driver can see it: within 45 m of a road (a 4 m raster stamped from every ribbon
		// station). Away from the roads the pieces were never within 40 m of the camera and in a field
		// country tile (Nebraska) cost 1.9 ms for nothing.
		constexpr double NearCellM = 4.0, NearM = 45.0;
		const int32 NC = FMath::CeilToInt(X.Side / NearCellM);
		TBitArray<> NearRoad(false, NC * NC);
		const int32 R = FMath::CeilToInt(NearM / NearCellM);
		for (const FOsdsRibbon& Rb : Roads.Ribbons)
		{
			for (int32 k = 0; k < Rb.St.Num(); ++k)
			{
				// Stations can be far apart on a straight: stamp every 8 m along the segment to the next.
				const FVector2d A0 = Rb.St[k].C;
				const FVector2d A1 = k + 1 < Rb.St.Num() ? Rb.St[k + 1].C : A0;
				const int32 Steps = FMath::Max(1, FMath::CeilToInt(FVector2d::Distance(A0, A1) / 8.0));
				for (int32 t = 0; t < Steps; ++t)
				{
					const FVector2d C = FMath::Lerp(A0, A1, static_cast<double>(t) / Steps);
					const int32 Cx = FMath::FloorToInt(C.X / NearCellM), Cy = FMath::FloorToInt(C.Y / NearCellM);
					for (int32 y = FMath::Max(0, Cy - R); y <= FMath::Min(NC - 1, Cy + R); ++y)
					for (int32 x = FMath::Max(0, Cx - R); x <= FMath::Min(NC - 1, Cx + R); ++x)
					{
						if (FMath::Square(x - Cx) + FMath::Square(y - Cy) <= R * R) NearRoad[y * NC + x] = true;
					}
				}
			}
		}
		int32 Added = 0;
		int32 Skipped[3] = { 0, 0, 0 };
		for (int32 j = 0; j < N; ++j)
		for (int32 i = 0; i < N && Added < MaxScatter; ++i)
		{
			const uint32 H = Hash(GetTypeHash(X.Data.Id) ^ 0x5CA77E12u, static_cast<uint32>(j * 4099 + i));
			const FVector2d P((i + Unit(Hash(H, 1))) * Step, (j + Unit(Hash(H, 2))) * Step);
			if (!NearRoad[FMath::Min(NC - 1, FMath::FloorToInt(P.Y / NearCellM)) * NC + FMath::Min(NC - 1, FMath::FloorToInt(P.X / NearCellM))]) continue;
			const FColor M = MaskAt(P);
			const bool bWater = M.A > 127;
			if (bWater || M.B > 127) { ++Skipped[0]; continue; } // in water, on a paved path
			const double Roll = Unit(Hash(H, 3));
			const bool bSand = M.G > 127;
			const EPhoto Photo = PhotoAt(P);
			// Grassland the map leaves blank (most of the rural US): the photo is green or brown there.
			const bool bGreenLand = M.R > 127 || (!bSand && (Photo == EPhoto::Green || Photo == EPhoto::Brown));
			// Rushes: wet ground within 3 m of water.
			bool bShore = false;
			if (!Rushes.IsEmpty() && X.IsWater)
			{
				for (int32 k = 0; k < 4 && !bShore; ++k) bShore = X.IsWater(P + FVector2d(k == 0 ? 3.0 : k == 1 ? -3.0 : 0.0, k == 2 ? 3.0 : k == 3 ? -3.0 : 0.0));
			}
			const TArray<int32>* Pool = nullptr;
			double Lo = 1.0, Hi = 1.0;
			if (bShore && Roll < 0.6) { Pool = &Rushes; Lo = 0.7; Hi = 1.2; }
			else if (bGreenLand && !bSand)
			{
				const bool bGreen = Band != TEXT("dry") && (Photo == EPhoto::Green || (Photo == EPhoto::Unknown && M.R > 127));
				if (Roll < 0.0125 && !Shrubs.IsEmpty()) { Pool = &Shrubs; Lo = 0.35; Hi = 0.6; }
				else if (Roll < 0.3) { Pool = bGreen ? &Tufts : &Dry; Lo = 0.8; Hi = 1.3; }
				else if (Roll < 0.32 && !Pebbles.IsEmpty()) Pool = &Pebbles;
			}
			else if (Roll < (bSand ? 0.08 : Photo == EPhoto::Grey ? 0.3 : 0.15) && !Pebbles.IsEmpty()) Pool = &Pebbles;
			if (!Pool || Pool->IsEmpty()) { ++Skipped[2]; continue; }
			if (!Plan->MayStand(P, 0.6, FGroundPlan::AtTileEdge | FGroundPlan::OffPath | FGroundPlan::NoWater)) { ++Skipped[1]; continue; }
			const int32 Entry = (*Pool)[Hash(H, 4) % Pool->Num()];
			const FOsdsCarlaEntry& E = Catalogue[Entry];
			FOsdsPropInstance I;
			I.Entry = Entry;
			// Pebbles sit a third into the ground; plants 3 cm, as the verges.
			const double Sink = E.Kind == TEXT("pebble") ? 0.05 : 0.03;
			I.LocationCm = FVector(P.X * 100.0, P.Y * 100.0, (X.B.TerrainHeightAt(P) - Sink) * 100.0);
			I.YawDeg = static_cast<float>(360.0 * Unit(Hash(H, 5)));
			I.Scale = static_cast<float>(FMath::Lerp(E.MinScale, E.MaxScale, Unit(Hash(H, 6))) * FMath::Lerp(Lo, Hi, Unit(Hash(H, 7))));
			I.CullM = 40.f;
			X.B.PropInstances.Add(I);
			++Added;
		}
		UE_LOG(LogTemp, Display, TEXT("Ground scatter %d,%d: %d pieces (%s band; %d grid points left out: water or paved %d, ground taken %d, none drawn %d)"),
			X.Data.Id.X, X.Data.Id.Y, Added, *Band, Skipped[0] + Skipped[1] + Skipped[2], Skipped[0], Skipped[1], Skipped[2]);
		return Added;
	}

	void BuildStreetLights(const FContext& X)
	{
		FOsdsTileBuild& B = X.B;
		const FOsdsRoadNetwork& Roads = B.Roads;
		FOsdsMeshData& Props = B.Layer(EOsdsTileLayer::Props);
		const bool bDeco = StyleForPlace(X.LatDeg, X.LonDeg) == EBuildingStyle::MiamiBeachDeco;
		// Miami Beach's poles are light grey (as in the reference frame), the lanterns small drums.
		const FLinearColor PoleColour = bDeco ? FLinearColor::FromSRGBColor(FColor(176, 180, 180)) : FLinearColor::FromSRGBColor(FColor(150, 152, 150));
		const FLinearColor LensColour(1.0f, 0.86f, 0.68f);
		const TSharedRef<const FGroundPlan> Ground = GroundPlan(X);
		TArray<FVector2d> Stand; // every pole of the tile so far, tile m
		int32 Mapped = 0, AtJunctions = 0, ByRule = 0, Refused = 0;

		// One pole: Out points away from the road, RoadZ is the walk or road edge height beside it.
		auto AddPole = [&](const FVector2d& Base2, const FVector2d& Out, double Kerb, double PoleH, bool bPostTop, double MinApartM)
		{
			if (Base2.X < 0.0 || Base2.Y < 0.0 || Base2.X > X.Side || Base2.Y > X.Side) return false;
			for (const FVector2d& Q : Stand) { if (FVector2d::DistSquared(Q, Base2) < MinApartM * MinApartM) return false; }
			// A car park has its own lamps on the map.
			if (!Ground->MayStand(Base2, 0.3, FGroundPlan::OnParking)) { ++Refused; return false; }
			const float Seed = static_cast<float>(Unit(Hash(GetTypeHash(Base2.X * 10.0), GetTypeHash(Base2.Y * 10.0))));
			FWriter W{ Props, Seed };
			Kerb = B.StandingHeightAt(Base2, Kerb); // the lamp's height counts from the ground it stands on
			// The pole's foot goes into the ground under it: the sidewalk top was its height, and where
			// the verge or the ground is lower the pole floated (Detroit review).
			const double GroundZ = B.TerrainN > 0 ? B.TerrainHeightAt(Base2) : Kerb;
			const double Foot = FMath::Min(Kerb, GroundZ) - 0.3;
			// Pole: a slim hexagonal shaft.
			constexpr int32 PSides = 6;
			const double Rb = bPostTop ? 0.09 : 0.1, Rt = bPostTop ? 0.06 : 0.065;
			for (int32 s = 0; s < PSides; ++s)
			{
				const double Aa = UE_DOUBLE_TWO_PI * s / PSides, Ab = UE_DOUBLE_TWO_PI * (s + 1) / PSides;
				const FVector2d Da(FMath::Cos(Aa), FMath::Sin(Aa)), Db(FMath::Cos(Ab), FMath::Sin(Ab));
				const FVector2d Nm = (Da + Db).GetSafeNormal();
				const FVector3d P[4] = { FVector3d(Base2.X + Da.X * Rb, Base2.Y + Da.Y * Rb, Foot), FVector3d(Base2.X + Db.X * Rb, Base2.Y + Db.Y * Rb, Foot),
					FVector3d(Base2.X + Db.X * Rt, Base2.Y + Db.Y * Rt, Kerb + PoleH), FVector3d(Base2.X + Da.X * Rt, Base2.Y + Da.Y * Rt, Kerb + PoleH) };
				const FVector2D UV[4] = { FVector2D(0, 0), FVector2D(0.1, 0), FVector2D(0.1, PoleH), FVector2D(0, PoleH) };
				W.Quad(P, FVector(Nm.X, Nm.Y, 0.0), PoleColour, UV, Kind::Metal);
			}
			FVector Lamp;
			const FVector2d Tg(-Out.Y, Out.X);
			if (bPostTop)
			{
				// A post-top lantern: a glass drum under a dark cap.
				const FVector2d L0 = Base2 - Out * 0.13, L1 = Base2 + Out * 0.13;
				W.Slab(L0 - Tg * 0.13, L1 - Tg * 0.13, Tg, 0.0, 0.26, Kerb + PoleH, Kerb + PoleH + 0.42, LensColour, Kind::LampGlass, 0.0, Kerb, true, true);
				W.Slab(L0 - Tg * 0.17 - Out * 0.04, L1 - Tg * 0.17 + Out * 0.04, Tg, 0.0, 0.34, Kerb + PoleH + 0.42, Kerb + PoleH + 0.52, PoleColour, Kind::Metal, 0.0, Kerb, true, true);
				Lamp = Cm3(Base2, Kerb + PoleH + 0.2);
			}
			else
			{
				// A davit arm reaching 1.8 m over the road and a flat LED head.
				const FVector2d ArmEnd = Base2 - Out * 1.8;
				W.Slab(Base2 - Tg * 0.04, Base2 + Tg * 0.04, -Out, 0.0, 1.8, Kerb + PoleH - 0.06, Kerb + PoleH + 0.04, PoleColour, Kind::Metal, 0.0, Kerb, true, true);
				W.Slab(ArmEnd - Tg * 0.17, ArmEnd + Tg * 0.17, -Out, -0.1, 0.55, Kerb + PoleH - 0.12, Kerb + PoleH + 0.02, PoleColour, Kind::Metal, 0.0, Kerb, true, false);
				const FVector2d Q[4] = { ArmEnd - Tg * 0.14, ArmEnd + Tg * 0.14, ArmEnd + Tg * 0.14 - Out * 0.5, ArmEnd - Tg * 0.14 - Out * 0.5 };
				W.Flat(Q, Kerb + PoleH - 0.125, false, LensColour, Kind::LampGlass);
				Lamp = Cm3(ArmEnd - Out * 0.25, Kerb + PoleH - 0.15);
			}
			B.LampPointsCm.Add(Lamp);
			B.LampBasesCm.Add(Cm3(Base2, GroundZ));
			++B.StreetLights;
			Stand.Add(Base2);
			return true;
		};
		// A pole beside ribbon r at (segment i, Tt) on side SideIndex, at least OffsetM beyond the paved edge.
		auto PoleBeside = [&](int32 r, int32 i, double Tt, int32 SideIndex, double OffsetM, double PoleH, bool bPostTop, double MinApartM)
		{
			const FOsdsRibbon& Ribbon = Roads.Ribbons[r];
			const FOsdsRibbonSide& Side = Ribbon.Sides[SideIndex];
			const FOsdsRibbonStation& A = Ribbon.St[i];
			const FOsdsRibbonStation& Bs = Ribbon.St[i + 1];
			if (A.bBridge || Bs.bBridge) return false;
			const double Sgn = SideIndex == 0 ? -1.0 : 1.0;
			const EOsdsRoadEdge Edge = Side.Edge.IsValidIndex(i) ? Side.Edge[i] : EOsdsRoadEdge::Rural;
			const bool bKerb = Edge == EOsdsRoadEdge::Kerb;
			const FVector2d C = FMath::Lerp(A.C, Bs.C, Tt);
			const FVector2d R = FMath::Lerp(A.R, Bs.R, Tt).GetSafeNormal();
			const double HalfW = FMath::Lerp(A.HalfW, Bs.HalfW, Tt);
			const double Behind = bKerb ? OsdsRoadSection::GutterM + OsdsRoadSection::CurbBatterM + OsdsRoadSection::CurbTopM + 0.55
				: Edge == EOsdsRoadEdge::Town ? OsdsRoadSection::TownEdgeM + 0.3 : OsdsRoadSection::RuralShoulderM + 0.6;
			const FVector2d Out = R * Sgn;
			const FVector2d Base2 = C + Out * (HalfW + FMath::Max(Behind, OffsetM));
			const double Kerb = FMath::Lerp(A.Height(HalfW * Sgn), Bs.Height(HalfW * Sgn), Tt) + (bKerb ? -OsdsRoadSection::GutterDropM + OsdsRoadSection::CurbFaceM : 0.0);
			return AddPole(Base2, Out, Kerb, PoleH, bPostTop, MinApartM);
		};

		// 1. The lamps the map has (OpenStreetMap highway=street_lamp), where it has them.
		TArray<int32> LampsOn; LampsOn.Init(0, Roads.Ribbons.Num());
		if (X.Cells)
		{
			for (const FOsdsPlacedPoint& Pt : X.Cells->Points)
			{
				if (Pt.Kind != TEXT("street_lamp")) continue;
				if (!Roads.Ribbons.IsValidIndex(Pt.Ribbon) || Pt.OffsetM > 12.0)
				{
					// Off the streets (a park, a car park, a path): a 14 ft post-top lantern where it is mapped.
					if (AddPole(Pt.PositionM, FVector2d(1.0, 0.0), B.TerrainN > 0 ? B.TerrainHeightAt(Pt.PositionM) : X.Data.HeightAtUnit(Pt.PositionM / X.Side), 4.2, true, 3.0)) ++Mapped;
					continue;
				}
				++LampsOn[Pt.Ribbon];
				const FOsdsRibbon& Ribbon = Roads.Ribbons[Pt.Ribbon];
				int32 i = 0;
				while (i + 2 < Ribbon.St.Num() && Ribbon.St[i + 1].S < Pt.S) ++i;
				if (i + 1 >= Ribbon.St.Num()) continue;
				const double Tt = FMath::Clamp((Pt.S - Ribbon.St[i].S) / FMath::Max(Ribbon.St[i + 1].S - Ribbon.St[i].S, 1e-6), 0.0, 1.0);
				const bool bMajorRoad = Ribbon.bMajor;
				// A lamp mapped in the road or the gutter goes behind the edge (PoleBeside's least offset).
				if (PoleBeside(Pt.Ribbon, i, Tt, Pt.Side, Pt.OffsetM, bDeco ? 5.2 : bMajorRoad ? 9.1 : 7.6, bDeco, 3.0)) ++Mapped;
			}
		}

		// 2. Where the map has none, by rule (StreetLightPlan): the road's class, whether the place is
		// built up, and the map's lit=* tag. Anchored to the world so the rhythm runs on across tile seams.
		for (int32 r = 0; r < Roads.Ribbons.Num(); ++r)
		{
			const FOsdsRibbon& Ribbon = Roads.Ribbons[r];
			if (Ribbon.bService || Ribbon.bTrack || Ribbon.bPit || Ribbon.St.Num() < 2) continue;
			const FVector2d T0 = Ribbon.St[0].T;
			const double Canon = (T0.X > 1e-6 || (FMath::Abs(T0.X) <= 1e-6 && T0.Y > 0.0)) ? 1.0 : -1.0;
			const FVector2d World0(static_cast<double>(X.Data.Id.X) * X.Side + Ribbon.St[0].C.X, static_cast<double>(X.Data.Id.Y) * X.Side + Ribbon.St[0].C.Y);
			const double Anchor = FVector2d::DotProduct(World0, T0) * Canon;
			// The canonical right side carries a one-sided row, so both tiles of a seam choose the same side.
			const int32 RowSide = Canon > 0.0 ? 1 : 0;
			auto PlanAt = [&](int32 i)
			{
				FStreetLightInput In;
				In.Class = Ribbon.Class;
				In.bDeco = bDeco;
				In.MappedLamps = LampsOn[r];
				In.LengthM = Ribbon.Length();
				In.WidthM = 2.0 * Ribbon.St[i].HalfW;
				for (int32 Sd = 0; Sd < 2; ++Sd) In.bBuiltUp |= Ribbon.Sides[Sd].Edge.IsValidIndex(i) && Ribbon.Sides[Sd].Edge[i] != EOsdsRoadEdge::Rural;
				if (const FOsdsCellContext* Cell = X.Cells ? X.Cells->At(r, Ribbon.St[i].S) : nullptr)
				{
					In.bLitMapped = Cell->bLitMapped;
					In.bLit = Cell->Lit != TEXT("no") && Cell->Lit != TEXT("disused");
				}
				return StreetLightPlan(In);
			};
			// 2a. A light at each intersection of a local street: where a public road starts to cross the row's side.
			for (int32 i = 0; i + 1 < Ribbon.St.Num(); ++i)
			{
				const FOsdsRibbonSide& Side = Ribbon.Sides[RowSide];
				if (!Side.Cut.IsValidIndex(i + 1) || Side.Cut[i] || !Side.Cut[i + 1]) continue;
				const FStreetLightPlan Plan = PlanAt(i);
				if (Plan.Pattern != EStreetLightPattern::Junctions) continue;
				const FOsdsRibbonStation& Next = Ribbon.St[i + 1];
				FOsdsRoadHit Crossing;
				if (!Roads.FindCarriageway(Next.C + Next.R * ((RowSide == 0 ? -1.0 : 1.0) * (Next.HalfW + 1.0)), Crossing, r) || !Roads.Ribbons.IsValidIndex(Crossing.Ribbon)) continue;
				const FOsdsRibbon& Other = Roads.Ribbons[Crossing.Ribbon];
				if (Other.bService || Other.bTrack || Other.Class == TEXT("service")) continue;
				// 3 m back from the corner, clear of the curb return.
				int32 k = i;
				while (k > 0 && Next.S - Ribbon.St[k].S < 3.0) --k;
				if (Side.Cut.IsValidIndex(k) && Side.Cut[k]) continue;
				if (PoleBeside(r, k, 0.0, RowSide, 0.0, Plan.PoleM, Plan.bPostTop, 30.0)) ++AtJunctions;
			}
			// 2b. The row along the street.
			for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
			{
				const FOsdsRibbonSide& Side = Ribbon.Sides[SideIndex];
				for (int32 i = 0; i + 1 < Ribbon.St.Num(); ++i)
				{
					if (Side.Cut.IsValidIndex(i) && (Side.Cut[i] || (Side.Cut.IsValidIndex(i + 1) && Side.Cut[i + 1]))) continue;
					const FStreetLightPlan Plan = PlanAt(i);
					if (Plan.Pattern == EStreetLightPattern::None || Plan.Pattern == EStreetLightPattern::MappedOnly) continue;
					const bool bBoth = Plan.Pattern == EStreetLightPattern::Staggered;
					if (!bBoth && SideIndex != RowSide) continue;
					// A curbed side too narrow for a pole has none.
					const bool bKerb = Side.Edge.IsValidIndex(i) && Side.Edge[i] == EOsdsRoadEdge::Kerb;
					if (bKerb && Side.SidewalkM.IsValidIndex(i) && Side.SidewalkM[i] < 1.2) continue;
					const FOsdsRibbonStation& A = Ribbon.St[i];
					const FOsdsRibbonStation& Bs = Ribbon.St[i + 1];
					const double Stagger = bBoth && SideIndex != RowSide ? 0.5 * Plan.SpacingM : 0.0;
					const double U0 = Anchor + Canon * (A.S - Ribbon.St[0].S) - Stagger, U1 = Anchor + Canon * (Bs.S - Ribbon.St[0].S) - Stagger;
					const double Lo = FMath::Min(U0, U1), Hi = FMath::Max(U0, U1);
					if (Hi - Lo < 1e-6) continue;
					for (double Mark = FMath::CeilToDouble(Lo / Plan.SpacingM) * Plan.SpacingM; Mark < Hi; Mark += Plan.SpacingM)
					{
						if (PoleBeside(r, i, (Mark - U0) / (U1 - U0), SideIndex, 0.0, Plan.PoleM, Plan.bPostTop, 0.45 * Plan.SpacingM)) ++ByRule;
					}
				}
			}
		}
		if (B.StreetLights > 0 || Refused > 0)
		{
			UE_LOG(LogTemp, Display, TEXT("OSDS tile %s: street lights: %d mapped, %d at junctions, %d along streets (%d spots refused)"),
				*OsdsTileName(X.Data.Id), Mapped, AtJunctions, ByRule, Refused);
		}
	}

	void BuildPromenades(const FContext& X)
	{
		FOsdsTileBuild& B = X.B;
		const FOsdsTileData& Data = X.Data;
		FOsdsMeshData& Props = B.Layer(EOsdsTileLayer::Props);
		const TSharedRef<const FGroundPlan> Plan = GroundPlan(X);
		// Sand on the tile (land cover "sand" or "beach"), in metres, with boxes for a quick reject.
		TArray<TArray<FVector2d>> Sand;
		TArray<FBox2d> SandBox;
		for (const FOsdsLandPolygon& L : Data.Land)
		{
			if (L.Class != TEXT("sand") && L.Class != TEXT("beach")) continue;
			for (const TArray<FVector2d>& R : L.Rings)
			{
				TArray<FVector2d> M;
				for (const FVector2d& U : R) M.Add(U * X.Side);
				if (M.Num() < 3) continue;
				SandBox.Add(FBox2d(M));
				Sand.Add(MoveTemp(M));
			}
		}
		auto IsSand = [&](const FVector2d& P)
		{
			for (int32 k = 0; k < Sand.Num(); ++k)
			{
				if (SandBox[k].IsInside(P) && PointInRing(Sand[k], P)) return true;
			}
			return false;
		};
		const FLinearColor Coral = Srgb(TEXT("C8BEA6")), Cap = Srgb(TEXT("D9D3C4"));
		const FLinearColor BenchC = Srgb(TEXT("9FB2BF")), PoleC = Srgb(TEXT("E6E6E2"));
		const FLinearColor LensColour(1.0f, 0.88f, 0.72f);
		for (int32 r = 0; r < Data.Pedestrian.Num(); ++r)
		{
			const FOsdsPathRow& Row = Data.Pedestrian[r];
			if (Row.Points.Num() < 2) continue;
			const double HalfW = 0.5 * FMath::Clamp(Row.WidthM, 1.0, 6.0);
			const bool bPromenade = Row.WidthM >= 3.0 || Row.Kind == TEXT("pedestrian");
			FWriter W{ Props, static_cast<float>(Unit(Hash(GetTypeHash(Data.Id), static_cast<uint32>(r) + 977u))) };
			double Along = 0.0;
			for (int32 i = 0; i + 1 < Row.Points.Num(); ++i)
			{
				const FVector2d A = Row.Points[i] * X.Side, C = Row.Points[i + 1] * X.Side;
				const double Len = FVector2d::Distance(A, C);
				if (Len < 0.2) continue;
				const FVector2d T = (C - A) / Len;
				const FVector2d Rt(-T.Y, T.X);
				// The seawall: in 2 m pieces wherever one side of the path is sand and the other not.
				const int32 Pieces = FMath::Max(1, FMath::RoundToInt(Len / 2.0));
				for (int32 k = 0; k < Pieces; ++k)
				{
					const FVector2d P0 = A + T * (Len * k / Pieces), P1 = A + T * (Len * (k + 1) / Pieces);
					const FVector2d Mid = (P0 + P1) * 0.5;
					for (const double Sx : { -1.0, 1.0 })
					{
						const FVector2d Out = Rt * Sx;
						if (!IsSand(Mid + Out * (HalfW + 1.2)) || IsSand(Mid - Out * (HalfW + 1.2))) continue;
						const double Z = B.TerrainHeightAt(Mid + Out * (HalfW + 0.25));
						const FVector2d W0 = P0 + Out * HalfW, W1 = P1 + Out * HalfW;
						// No wall across a road the path crosses.
						if (!B.Roads.CanStandAt(W0) || !B.Roads.CanStandAt(W1) || !B.Roads.CanStandAt((W0 + W1) * 0.5 + Out * 0.5)) continue;
						W.Slab(W0 - T * 0.03, W1 + T * 0.03, Out, 0.0, 0.5, Z - 0.4, Z + 0.62, Coral, Kind::Terrazzo, 0.0, Z, false, false);
						W.Slab(W0 - T * 0.03, W1 + T * 0.03, Out, -0.02, 0.52, Z + 0.62, Z + 0.7, Cap, Kind::Trim, 0.0, Z, false, true);
					}
				}
				if (!bPromenade) { Along += Len; continue; }
				// Benches every 24 m and lamp posts every 30 m, on the side away from the sand
				// (or the right), anchored to the path's length so they run on along it.
				const bool bSandLeft = IsSand((A + C) * 0.5 - Rt * (HalfW + 1.2));
				const FVector2d Land = bSandLeft ? Rt : -Rt;
				for (double Mark = FMath::CeilToDouble(Along / 24.0) * 24.0 + 6.0; Mark < Along + Len; Mark += 24.0)
				{
					const double S = Mark - Along;
					if (S < 0.0 || S > Len) continue;
					const FVector2d P = A + T * S + Land * (HalfW + 0.55);
					if (!Plan->MayStand(P, 1.0, FGroundPlan::AtTileEdge)) continue;
					const double Z = B.TerrainHeightAt(P);
					const FVector2d Face = -Land; // the bench looks over the path
					const FVector2d S0 = P - T * 0.9, S1 = P + T * 0.9;
					W.Slab(S0, S1, Face, -0.22, 0.22, Z + 0.42, Z + 0.47, BenchC, Kind::Metal, 0.0, Z, false, true);
					W.Slab(S0, S1, Face, -0.26, -0.21, Z + 0.5, Z + 0.86, BenchC, Kind::Metal, 0.0, Z, true, false);
					for (const double Lx : { -0.75, 0.75 })
					{
						const FVector2d L = P + T * Lx;
						W.Slab(L - T * 0.03, L + T * 0.03, Face, -0.2, 0.2, Z - 0.05, Z + 0.42, BenchC * 0.7f, Kind::Metal, 0.0, Z, true, false);
					}
				}
				for (double Mark = FMath::CeilToDouble(Along / 30.0) * 30.0 + 15.0; Mark < Along + Len; Mark += 30.0)
				{
					const double S = Mark - Along;
					if (S < 0.0 || S > Len) continue;
					const FVector2d P = A + T * S - Land * (HalfW + 0.4);
					if (IsSand(P) || !Plan->MayStand(P, 1.0, FGroundPlan::AtTileEdge)) continue;
					const double Z = B.TerrainHeightAt(P);
					constexpr double PoleH = 4.2;
					W.Slab(P - T * 0.06, P + T * 0.06, Rt, -0.06, 0.06, Z - 0.05, Z + PoleH, PoleC, Kind::Metal, 0.0, Z, true, false);
					// A white drum lantern with a disc cap (the beach walk's lamps).
					W.Slab(P - T * 0.17, P + T * 0.17, Rt, -0.17, 0.17, Z + PoleH, Z + PoleH + 0.45, LensColour, Kind::LampGlass, 0.0, Z, true, true);
					W.Slab(P - T * 0.3, P + T * 0.3, Rt, -0.3, 0.3, Z + PoleH + 0.45, Z + PoleH + 0.52, PoleC, Kind::Metal, 0.0, Z, true, true);
					B.LampPointsCm.Add(Cm3(P, Z + PoleH + 0.2));
					++B.StreetLights;
				}
				Along += Len;
			}
		}
	}

	void AddStopSign(FOsdsMeshData& Props, const FVector2d& BaseM, double GroundZM, const FVector2d& FacingIn)
	{
		const FVector2d F = FacingIn.GetSafeNormal();      // out of the face, toward the drivers
		// The reader's right (x east, y south: a driver heading -F has (F.y, -F.x) on the right). It was the
		// reader's left, and STOP read mirrored.
		const FVector2d Across(F.Y, -F.X);
		FWriter W{ Props, 0.37f };
		const FLinearColor Steel = FLinearColor::FromSRGBColor(FColor(150, 154, 156));
		const FLinearColor Red = FLinearColor::FromSRGBColor(FColor(178, 24, 36));
		const FLinearColor White = FLinearColor::FromSRGBColor(FColor(236, 236, 232));
		const FLinearColor Back = FLinearColor::FromSRGBColor(FColor(160, 162, 160));
		// Post: 2 in square galvanised tube, to just under the sign's top.
		constexpr double PostHalf = 0.026, SignAcross = 0.762, Bottom = 2.13;
		// Heights count from the sign's own ground. They did not until 4.2: every stop sign hung 2.13 m above sea level.
		const double Top = GroundZM + Bottom + SignAcross;
		const FVector2d Corner[4] = { BaseM + (F + Across) * PostHalf, BaseM + (Across - F) * PostHalf, BaseM + (-F - Across) * PostHalf, BaseM + (F - Across) * PostHalf };
		for (int32 k = 0; k < 4; ++k)
		{
			const FVector2d A = Corner[k], B = Corner[(k + 1) % 4];
			const FVector2d N = ((A + B) * 0.5 - BaseM).GetSafeNormal();
			// The foot goes 1.5 m down: a verge lower than the road's edge left the post in the air.
			W.Panel(A, B, GroundZM - 1.5, Top - 0.05, N, Steel, Kind::Metal, 0.0, GroundZM);
		}
		// The face stands just in front of the post; the octagon across flats SignAcross.
		const FVector2d Face = BaseM + F * (PostHalf + 0.01);
		const double Mid = GroundZM + Bottom + 0.5 * SignAcross;
		auto At = [&](double X, double Y, double Out) { return FVector3d(Face.X + Across.X * X + F.X * Out, Face.Y + Across.Y * X + F.Y * Out, Mid + Y); };
		const FVector Normal(F.X, F.Y, 0.0);
		auto Octagon = [&](double Radius, double Out, const FLinearColor& C, const FVector& N)
		{
			// Radius across flats / 2 -> vertices on the circumcircle, flats top and bottom.
			const double Rv = Radius / FMath::Cos(UE_DOUBLE_PI / 8.0);
			const int32 Centre = Props.Add(FVector(At(0, 0, Out) * 100.0), N, C, FVector2D(0, 0), FVector2D(Kind::Metal, 0.37f));
			int32 Ring[8];
			for (int32 k = 0; k < 8; ++k)
			{
				const double A = UE_DOUBLE_PI / 8.0 + UE_DOUBLE_PI / 4.0 * k;
				const FVector3d P = At(FMath::Cos(A) * Rv, FMath::Sin(A) * Rv, Out);
				Ring[k] = Props.Add(FVector(P * 100.0), N, C, FVector2D(0, 0), FVector2D(Kind::Metal, 0.37f));
			}
			for (int32 k = 0; k < 8; ++k) Props.Tri(Centre, Ring[k], Ring[(k + 1) % 8], N);
		};
		Octagon(0.5 * SignAcross, 0.0, White, Normal);                 // the white border
		Octagon(0.5 * SignAcross - 0.019, 0.002, Red, Normal);          // the red field
		Octagon(0.5 * SignAcross, -0.003, Back, -Normal);               // the plain back
		// STOP in 10 in block letters (Series C proportions, approximated by strokes).
		constexpr double LH = 0.254, LW = 0.135, St = 0.036, Gap = 0.03;
		struct FRect { double X0, Y0, X1, Y1; };
		const TArray<TArray<FRect>> Letters = {
			{ { 0, LH - St, LW, LH }, { 0, LH / 2 - St / 2, LW, LH / 2 + St / 2 }, { 0, 0, LW, St }, { 0, LH / 2, St, LH }, { LW - St, 0, LW, LH / 2 } }, // S
			{ { 0, LH - St, LW, LH }, { LW / 2 - St / 2, 0, LW / 2 + St / 2, LH } },                                                                     // T
			{ { 0, 0, St, LH }, { LW - St, 0, LW, LH }, { 0, LH - St, LW, LH }, { 0, 0, LW, St } },                                                      // O
			{ { 0, 0, St, LH }, { 0, LH - St, LW, LH }, { 0, LH / 2 - St / 2, LW, LH / 2 + St / 2 }, { LW - St, LH / 2, LW, LH } },                    // P
		};
		const double Width = 4 * LW + 3 * Gap;
		for (int32 L = 0; L < Letters.Num(); ++L)
		{
			const double X0 = -0.5 * Width + L * (LW + Gap);
			for (const FRect& Rc : Letters[L])
			{
				const FVector3d P[4] = { At(X0 + Rc.X0, Rc.Y0 - LH / 2, 0.004), At(X0 + Rc.X1, Rc.Y0 - LH / 2, 0.004), At(X0 + Rc.X1, Rc.Y1 - LH / 2, 0.004), At(X0 + Rc.X0, Rc.Y1 - LH / 2, 0.004) };
				const FVector2D UV[4] = { FVector2D(0, 0), FVector2D(0, 0), FVector2D(0, 0), FVector2D(0, 0) };
				W.Quad(P, Normal, White, UV, Kind::Metal);
			}
		}
	}
}
