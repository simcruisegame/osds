// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsStreetFurniture.h"

#include "Knowledge/OsdsFurnitureData.h"
#include "Knowledge/OsdsPlaceGraph.h"
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsCellContext.h"
#include "World/OsdsGeo.h"
#include "World/OsdsLots.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsSeamWeb.h"
#include "World/OsdsStreetProps.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTileDetail.h"
#include "World/OsdsYardObjects.h"
#include "HAL/IConsoleManager.h"
#include "Misc/AutomationTest.h"

namespace
{
	TAutoConsoleVariable<int32> CVarFurniture(TEXT("osds.World.Furniture"), 1,
		TEXT("Street furniture on tiles built after the change. 1: mapped items and hydrants by rule; 2: mapped items only; 0: none."));

	namespace Kind = OsdsSurfaceKind;
	using namespace OsdsRoadSection;

	FLinearColor Srgb(uint8 R, uint8 G, uint8 B) { return FLinearColor::FromSRGBColor(FColor(R, G, B)); }

	/** Small solids in tile metres for the Props layer (UV1 = surface kind, seed). */
	struct FProps
	{
		FOsdsMeshData& M;
		float Seed = 0.5f;

		void Quad(const FVector3d& A, const FVector3d& B, const FVector3d& C, const FVector3d& D, const FLinearColor& Col, float K) const
		{
			const FVector N = FVector(FVector3d::CrossProduct(B - A, D - A).GetSafeNormal());
			const int32 I0 = M.Add(FVector(A * 100.0), N, Col, FVector2D(0, 0), FVector2D(K, Seed));
			const int32 I1 = M.Add(FVector(B * 100.0), N, Col, FVector2D(1, 0), FVector2D(K, Seed));
			const int32 I2 = M.Add(FVector(C * 100.0), N, Col, FVector2D(1, 1), FVector2D(K, Seed));
			const int32 I3 = M.Add(FVector(D * 100.0), N, Col, FVector2D(0, 1), FVector2D(K, Seed));
			M.Quad(I0, I1, I2, I3, N);
		}

		// Follow the road-conditioned terrain, which can sit below the raw elevation near a street.
		// Close only the exposed perimeter, burying it 15 cm (estimate) to cover changes between samples.
		void DriveStrip(const FOsdsTileBuild& Tile, const FVector2d& A, const FVector2d& B, const FVector2d& C, const FVector2d& D,
			bool bMouth, bool bEnd, double WalkZ, const FLinearColor& Col) const
		{
			const FVector2d Corners[] = { A, B, C, D };
			FVector3d Top[4], Bottom[4];
			for (int32 i = 0; i < 4; ++i)
			{
				const FVector2d& P = Corners[i];
				const double Ground = Tile.TerrainHeightAt(P);
				const double Z = bMouth && i < 2 ? FMath::Max(WalkZ, Ground) + 0.02 : Ground + 0.05;
				Top[i] = FVector3d(P.X, P.Y, Z);
				Bottom[i] = FVector3d(P.X, P.Y, Ground - 0.15);
			}
			Quad(Top[0], Top[1], Top[2], Top[3], Col, Kind::Terrazzo);
			for (int32 i = 0; i < 4; ++i)
			{
				if ((i == 0 && !bMouth) || (i == 2 && !bEnd)) continue;
				const int32 j = (i + 1) % 4;
				Quad(Bottom[i], Bottom[j], Top[j], Top[i], Col, Kind::Terrazzo);
			}
		}

		/** A box centred at C (x along F, y along S = F rotated left), from Z0 to Z1. */
		void Box(const FVector2d& C, const FVector2d& F, double Len, double Wid, double Z0, double Z1, const FLinearColor& Col, float K, bool bBottom = false) const
		{
			const FVector2d S(-F.Y, F.X);
			const FVector2d P[4] = { C - F * Len * 0.5 - S * Wid * 0.5, C + F * Len * 0.5 - S * Wid * 0.5, C + F * Len * 0.5 + S * Wid * 0.5, C - F * Len * 0.5 + S * Wid * 0.5 };
			for (int32 k = 0; k < 4; ++k)
			{
				const FVector2d A = P[k], B = P[(k + 1) % 4];
				Quad(FVector3d(A.X, A.Y, Z0), FVector3d(B.X, B.Y, Z0), FVector3d(B.X, B.Y, Z1), FVector3d(A.X, A.Y, Z1), Col, K);
			}
			Quad(FVector3d(P[0].X, P[0].Y, Z1), FVector3d(P[1].X, P[1].Y, Z1), FVector3d(P[2].X, P[2].Y, Z1), FVector3d(P[3].X, P[3].Y, Z1), Col, K);
			if (bBottom) Quad(FVector3d(P[3].X, P[3].Y, Z0), FVector3d(P[2].X, P[2].Y, Z0), FVector3d(P[1].X, P[1].Y, Z0), FVector3d(P[0].X, P[0].Y, Z0), Col, K);
		}

		/** An upright n-sided prism (radius R0 at Z0 to R1 at Z1), capped on top. */
		void Cylinder(const FVector2d& C, double R0, double R1, double Z0, double Z1, int32 Sides, const FLinearColor& Col, float K, bool bCap = true) const
		{
			for (int32 s = 0; s < Sides; ++s)
			{
				const double A = UE_DOUBLE_TWO_PI * s / Sides, B = UE_DOUBLE_TWO_PI * (s + 1) / Sides;
				const FVector2d Da(FMath::Cos(A), FMath::Sin(A)), Db(FMath::Cos(B), FMath::Sin(B));
				Quad(FVector3d(C.X + Da.X * R0, C.Y + Da.Y * R0, Z0), FVector3d(C.X + Db.X * R0, C.Y + Db.Y * R0, Z0),
					FVector3d(C.X + Db.X * R1, C.Y + Db.Y * R1, Z1), FVector3d(C.X + Da.X * R1, C.Y + Da.Y * R1, Z1), Col, K);
			}
			if (!bCap) return;
			const FVector N = FVector::UpVector;
			const int32 Hub = M.Add(FVector(C.X * 100.0, C.Y * 100.0, Z1 * 100.0), N, Col, FVector2D(0, 0), FVector2D(K, Seed));
			TArray<int32> Ring;
			for (int32 s = 0; s < Sides; ++s)
			{
				const double A = UE_DOUBLE_TWO_PI * s / Sides;
				Ring.Add(M.Add(FVector((C.X + FMath::Cos(A) * R1) * 100.0, (C.Y + FMath::Sin(A) * R1) * 100.0, Z1 * 100.0), N, Col, FVector2D(0, 0), FVector2D(K, Seed)));
			}
			for (int32 s = 0; s < Sides; ++s) M.Tri(Hub, Ring[s], Ring[(s + 1) % Sides], N);
		}
	};

	/** A colour word (OSM colour=*, or a graph fact's value) as paint. */
	FLinearColor Paint(const FString& Word, const FLinearColor& Default)
	{
		FLinearColor C;
		if (!Word.IsEmpty() && OsdsPlaceGraph::ParseColour(Word, C)) return C;
		if (Word == TEXT("silver") || Word == TEXT("chrome")) return Srgb(188, 190, 192);
		return Default;
	}

	/** Whether an OSM colour word names a paint (else the default stands). */
	bool HasPaint(const FString& Word)
	{
		FLinearColor C;
		return !Word.IsEmpty() && (OsdsPlaceGraph::ParseColour(Word, C) || Word == TEXT("silver") || Word == TEXT("chrome"));
	}

	/** The look of a kind at this place: the strongest "<kind>:<colour>" fact of the region, or the default. */
	FLinearColor PlaceColour(const FOsdsFactSet& Facts, const TCHAR* Kind, const FLinearColor& Default, bool* bOutFact = nullptr)
	{
		const FName Best = Facts.Strongest(Kind);
		if (bOutFact) *bOutFact = !Best.IsNone();
		if (Best.IsNone()) return Default;
		FString V = Best.ToString();
		V.RemoveFromStart(FString(Kind) + TEXT(":"));
		return Paint(V.Replace(TEXT("_"), TEXT("")), Default);
	}

	struct FSpot
	{
		FVector2d P = FVector2d::ZeroVector;  // tile metres
		FVector2d ToRoad = FVector2d(1, 0);    // horizontal, toward the nearest carriageway
		FVector2d Along = FVector2d(0, 1);     // along the road
		double Z = 0.0;                        // ground (or sidewalk) height
		bool bByRoad = false;
	};

	/**
	 * Where a mapped point stands: on the sidewalk if it is near a road (a point mapped in
	 * the carriageway or the gutter is moved behind the kerb), else on the ground.
	 */
	bool Place(const OsdsTileDetail::FContext& X, const OsdsTileDetail::FGroundPlan& Plan, const FVector2d& P, double Setback, FSpot& Out)
	{
		const FOsdsRoadNetwork& Roads = X.B.Roads;
		// The ground as drawn (the conditioned terrain), not the raw height data: near roads they differ.
		auto GroundAt = [&X](const FVector2d& Q)
		{
			return X.B.TerrainN > 0 ? X.B.TerrainHeightAt(FVector2d(FMath::Clamp(Q.X, 0.0, X.Side), FMath::Clamp(Q.Y, 0.0, X.Side))) : X.Data.HeightAtUnit(Q / X.Side);
		};
		Out.P = P;
		Out.Z = GroundAt(P);
		FOsdsRoadHit Hit;
		// Far from any road the point stays where it is mapped, but not in a wall. Under an overhang or a canopy (a plaza,
		// an arcade, the pumps) is open ground: the map means it there.
		const bool bOpen = !Plan.Walls().ContainsAtGround(P);
		if (!Roads.FindNearest(P, 14.0, Hit) || !Roads.Ribbons.IsValidIndex(Hit.Ribbon)) return bOpen;
		const FOsdsRibbon& R = Roads.Ribbons[Hit.Ribbon];
		if (!R.St.IsValidIndex(Hit.Station) || !R.St.IsValidIndex(Hit.Station + 1)) return bOpen;
		const FOsdsRibbonStation& A = R.St[Hit.Station];
		const FOsdsRibbonStation& B = R.St[Hit.Station + 1];
		const double Tt = FMath::Clamp(Hit.T, 0.0, 1.0);
		const FVector2d C = FMath::Lerp(A.C, B.C, Tt);
		const FVector2d Rv = FMath::Lerp(A.R, B.R, Tt).GetSafeNormal();
		const double HalfW = FMath::Lerp(A.HalfW, B.HalfW, Tt);
		const double Sgn = Hit.Lateral >= 0.0 ? 1.0 : -1.0;
		const int32 SideIndex = Sgn > 0.0 ? 1 : 0;
		const FOsdsRibbonSide& Side = R.Sides[SideIndex];
		const bool bKerb = Side.Edge.IsValidIndex(Hit.Station) && Side.Edge[Hit.Station] == EOsdsRoadEdge::Kerb;
		const double Behind = HalfW + EdgeWidthM(Side.Edge.IsValidIndex(Hit.Station) ? Side.Edge[Hit.Station] : EOsdsRoadEdge::Rural);
		// Never in the road: a point mapped in the carriageway, the gutter or on the shoulder goes behind it.
		const double Lateral = FMath::Abs(Hit.Lateral) < Behind + Setback ? Behind + Setback : FMath::Abs(Hit.Lateral);
		Out.P = C + Rv * Sgn * Lateral;
		Out.ToRoad = -Rv * Sgn;
		Out.Along = FVector2d(-Out.ToRoad.Y, Out.ToRoad.X);
		const double Edge = FMath::Lerp(A.Height(HalfW * Sgn), B.Height(HalfW * Sgn), Tt);
		const double Walk = bKerb ? Edge - GutterDropM + CurbFaceM + SidewalkSlope * (Lateral - Behind) : Edge - TownEdgeDropM;
		// On the walk as drawn (its own width at this station), the walk's height; behind it, the
		// ground: a lawn behind a narrow walk can lie half a metre lower, and a cabinet mapped there
		// stood in the air on the walk's height.
		const double Reach = bKerb ? (Side.SidewalkM.IsValidIndex(Hit.Station) ? Side.SidewalkM[Hit.Station] : 0.0) + 0.1 : 0.5;
		Out.Z = X.B.StandingHeightAt(Out.P, (Lateral - Behind) <= Reach ? Walk : GroundAt(Out.P));
		Out.bByRoad = true;
		// Behind this road's kerb can still be in another road (a corner, a slip road, a divided road's other half).
		// A home's drive is our own guess and a car park has its own things: there the map wins.
		using OsdsTileDetail::FGroundPlan;
		return Plan.MayStand(Out.P, 0.3, FGroundPlan::OnDrive | FGroundPlan::OnParking | FGroundPlan::NoWater);
	}

	/**
	 * The kind as a model (OsdsStreetProps) where one is usable: an instance at the spot, its front
	 * (+X of the model after the entry's turn) toward Front, standing on Z (tile m). False: build
	 * the code version. Tints are linear colours with an amount (0: the model's own colour).
	 */
	bool Model(const OsdsTileDetail::FContext& X, const TCHAR* Kind, const FVector2d& P, const FVector2d& Front, double Z, uint32 Hash,
		const FLinearColor& Tint1, float Amount1, const FLinearColor& Tint2 = FLinearColor::Black, float Amount2 = 0.f)
	{
		const int32 Entry = OsdsStreetProps::EntryFor(Kind, Hash);
		if (Entry == INDEX_NONE) return false;
		const FOsdsCarlaEntry& E = OsdsCarlaCatalog::Entries()[Entry];
		FOsdsPropInstance I;
		I.Entry = Entry;
		I.LocationCm = FVector(P.X * 100.0, P.Y * 100.0, Z * 100.0 + OsdsStreetProps::BaseOffsetCm(Entry));
		I.YawDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(Front.Y, Front.X)) + E.YawDeg);
		I.Scale = 1.f;
		I.Tint1 = FVector4f(Tint1.R, Tint1.G, Tint1.B, Amount1);
		I.Tint2 = FVector4f(Tint2.R, Tint2.G, Tint2.B, Amount2);
		X.B.PropInstances.Add(I);
		return true;
	}

	void Hydrant(const FProps& W, const FSpot& S, const FLinearColor& Body, const FLinearColor& Cap)
	{
		// A US dry-barrel hydrant (AWWA C502): about 0.75 m above grade, 0.2 m barrel, a domed
		// bonnet, two 2.5 in hose nozzles and a 4.5 in pumper nozzle facing the street.
		const FVector2d C = S.P;
		const double Z = S.Z;
		W.Cylinder(C, 0.16, 0.15, Z - 0.05, Z + 0.06, 8, Body, Kind::Metal, false);       // base flange
		W.Cylinder(C, 0.11, 0.105, Z + 0.06, Z + 0.58, 10, Body, Kind::Metal, false);    // barrel
		W.Cylinder(C, 0.125, 0.125, Z + 0.58, Z + 0.62, 10, Body, Kind::Metal, false);   // upper flange
		W.Cylinder(C, 0.12, 0.06, Z + 0.62, Z + 0.72, 10, Cap, Kind::Metal, true);       // bonnet
		W.Cylinder(C, 0.025, 0.02, Z + 0.72, Z + 0.77, 5, Cap, Kind::Metal, true);       // operating nut
		W.Box(C + S.ToRoad * 0.15, S.ToRoad, 0.12, 0.13, Z + 0.36, Z + 0.49, Cap, Kind::Metal);  // pumper nozzle cap
		W.Box(C + S.Along * 0.14, S.Along, 0.09, 0.08, Z + 0.4, Z + 0.48, Body, Kind::Metal);      // hose nozzles
		W.Box(C - S.Along * 0.14, -S.Along, 0.09, 0.08, Z + 0.4, Z + 0.48, Body, Kind::Metal);
	}

	void Bench(const FProps& W, const FSpot& S, const FLinearColor& Seat, const FLinearColor& Frame)
	{
		// 1.8 m long, seat 0.45 m high and 0.42 m deep, back to the road's far side (the sitter faces the street).
		const FVector2d F = S.Along, Back = -S.ToRoad;
		const FVector2d C = S.P;
		for (const double End : { -0.75, 0.75 })
		{
			W.Box(C + F * End, F, 0.05, 0.42, S.Z, S.Z + 0.43, Frame, Kind::Metal);
			W.Box(C + F * End + Back * 0.21, F, 0.05, 0.05, S.Z + 0.43, S.Z + 0.86, Frame, Kind::Metal);
		}
		for (int32 k = 0; k < 4; ++k) W.Box(C + Back * (-0.15 + 0.1 * k), F, 1.8, 0.075, S.Z + 0.43, S.Z + 0.46, Seat, Kind::Metal);
		for (int32 k = 0; k < 3; ++k)
		{
			const double Zk = S.Z + 0.55 + 0.1 * k;
			W.Box(C + Back * 0.23, F, 1.8, 0.03, Zk, Zk + 0.075, Seat, Kind::Metal);
		}
	}

	void Bin(const FProps& W, const FSpot& S, const FLinearColor& Col)
	{
		// A 32-gallon street litter receptacle: 0.58 m across, 0.9 m tall, a domed lid.
		W.Cylinder(S.P, 0.28, 0.29, S.Z, S.Z + 0.82, 12, Col, Kind::Metal, false);
		W.Cylinder(S.P, 0.3, 0.12, S.Z + 0.82, S.Z + 0.92, 12, Col, Kind::Metal, true);
	}

	void Bollard(const FProps& W, const FSpot& S, const FLinearColor& Col)
	{
		W.Cylinder(S.P, 0.085, 0.085, S.Z - 0.05, S.Z + 0.86, 8, Col, Kind::Metal, false);
		W.Cylinder(S.P, 0.085, 0.03, S.Z + 0.86, S.Z + 0.93, 8, Col, Kind::Metal, true);
	}

	void PostBox(const FProps& W, const FSpot& S)
	{
		// USPS collection box: 0.53 x 0.48 m, 1.24 m tall, blue, a rounded top.
		const FLinearColor Blue = Srgb(30, 62, 132);
		W.Box(S.P, S.ToRoad, 0.48, 0.53, S.Z + 0.05, S.Z + 1.05, Blue, Kind::Metal);
		W.Cylinder(S.P, 0.26, 0.2, S.Z + 1.05, S.Z + 1.24, 8, Blue, Kind::Metal, true);
		for (const double Side : { -0.2, 0.2 }) W.Box(S.P + S.Along * Side, S.ToRoad, 0.42, 0.05, S.Z, S.Z + 0.06, Srgb(40, 40, 42), Kind::Metal);
	}

	void Mailbox(const FProps& W, const FSpot& S, double RoadZ, const FLinearColor& Box, const FLinearColor& Post)
	{
		// A curbside mailbox: USPS asks for the box's floor 41-45 in (1.04-1.14 m) above the road and its door
		// 6-8 in (15-20 cm) back from the curb face (USPS curbside mailbox guidelines); a No. 1 box is about
		// 0.48 m long, 0.16 m wide and 0.22 m tall with a rounded top (estimate). A 4x4 post, set back so the
		// door is over the curb line.
		const double Floor = RoadZ + 1.09;
		const FVector2d PostAt = S.P - S.ToRoad * 0.12;
		W.Box(PostAt, S.ToRoad, 0.09, 0.09, S.Z - 0.05, Floor, Post, Kind::Trim);
		W.Box(PostAt + S.ToRoad * 0.14, S.ToRoad, 0.52, 0.1, Floor - 0.06, Floor, Post, Kind::Trim, true);
		const FVector2d BoxAt = PostAt + S.ToRoad * 0.16;
		W.Box(BoxAt, S.ToRoad, 0.48, 0.16, Floor, Floor + 0.14, Box, Kind::Metal, true);
		// The rounded top as a low ridge along the box.
		const FVector2d Sd(-S.ToRoad.Y, S.ToRoad.X);
		const FVector2d A = BoxAt - S.ToRoad * 0.24, Bp = BoxAt + S.ToRoad * 0.24;
		W.Quad(FVector3d(A.X - Sd.X * 0.08, A.Y - Sd.Y * 0.08, Floor + 0.14), FVector3d(Bp.X - Sd.X * 0.08, Bp.Y - Sd.Y * 0.08, Floor + 0.14),
			FVector3d(Bp.X, Bp.Y, Floor + 0.22), FVector3d(A.X, A.Y, Floor + 0.22), Box, Kind::Metal);
		W.Quad(FVector3d(Bp.X + Sd.X * 0.08, Bp.Y + Sd.Y * 0.08, Floor + 0.14), FVector3d(A.X + Sd.X * 0.08, A.Y + Sd.Y * 0.08, Floor + 0.14),
			FVector3d(A.X, A.Y, Floor + 0.22), FVector3d(Bp.X, Bp.Y, Floor + 0.22), Box, Kind::Metal);
	}

	void BikeRack(const FProps& W, const FSpot& S, const FLinearColor& Col)
	{
		// Three inverted-U hoops, 0.85 m tall and 0.6 m wide, 0.9 m apart, square to the kerb.
		for (int32 k = -1; k <= 1; ++k)
		{
			const FVector2d C = S.P + S.Along * (0.9 * k);
			for (const double Leg : { -0.3, 0.3 }) W.Cylinder(C + S.ToRoad * Leg, 0.025, 0.025, S.Z - 0.05, S.Z + 0.8, 6, Col, Kind::Metal, false);
			W.Box(C, S.ToRoad, 0.64, 0.05, S.Z + 0.8, S.Z + 0.85, Col, Kind::Metal);
		}
	}

	void BusStop(const FProps& W, const FSpot& S, bool bShelter, bool bBench, const FLinearColor& Frame)
	{
		// The flag: a 2.4 m post by the kerb with a 0.45 x 0.6 m sign facing the traffic.
		const FVector2d Post = S.P + S.ToRoad * 0.3;
		W.Cylinder(Post, 0.035, 0.035, S.Z - 0.05, S.Z + 2.9, 6, Srgb(150, 154, 156), Kind::Metal, true);
		W.Box(Post + S.Along * 0.02, S.Along, 0.02, 0.45, S.Z + 2.25, S.Z + 2.85, Srgb(20, 70, 140), Kind::Metal);
		if (bShelter)
		{
			// A 3.6 x 1.5 m shelter: four posts, a flat roof at 2.4 m, a glass back.
			const FVector2d C = S.P - S.ToRoad * 1.2;
			for (const double A : { -1.75, 1.75 })
			{
				for (const double D : { -0.7, 0.7 }) W.Cylinder(C + S.Along * A + S.ToRoad * D, 0.04, 0.04, S.Z, S.Z + 2.4, 6, Frame, Kind::Metal, false);
			}
			W.Box(C, S.Along, 3.8, 1.6, S.Z + 2.4, S.Z + 2.5, Frame, Kind::Metal, true);
			W.Box(C - S.ToRoad * 0.7, S.Along, 3.5, 0.02, S.Z + 0.15, S.Z + 2.3, FLinearColor(0.55f, 0.6f, 0.62f), Kind::Railing);
		}
		if (bBench || bShelter)
		{
			FSpot B = S;
			B.P = S.P - S.ToRoad * (bShelter ? 1.6 : 0.9);
			Bench(W, B, Srgb(120, 124, 126), Frame);
		}
	}

	/** A bus shelter on its own mapped outline: a flat roof at 2.4 m on four posts, a glass back away from the road, a bench where it is long enough (heights are estimates). */
	void MappedShelter(const FProps& W, const FOsdsOpenOutline& O, const FVector2d& ToRoad, double Z, const FLinearColor& Frame)
	{
		const FVector2d Left(-O.Along.Y, O.Along.X);
		const FVector2d Front = FVector2d::DotProduct(Left, ToRoad) >= 0.0 ? Left : -Left;
		const double L = FMath::Max(O.LengthM, 1.2), D = FMath::Max(O.WidthM, 1.0);
		for (const double A : { -0.5, 0.5 })
		{
			for (const double S : { -0.5, 0.5 }) W.Cylinder(O.C + O.Along * (A * (L - 0.2)) + Front * (S * (D - 0.2)), 0.04, 0.04, Z - 0.05, Z + 2.4, 6, Frame, Kind::Metal, false);
		}
		W.Box(O.C, O.Along, L, D, Z + 2.4, Z + 2.5, Frame, Kind::Metal, true);
		W.Box(O.C - Front * (0.5 * D - 0.1), O.Along, L - 0.3, 0.02, Z + 0.15, Z + 2.3, FLinearColor(0.55f, 0.6f, 0.62f), Kind::Railing);
		if (L < 2.6 || D < 1.2) return;
		FSpot B;
		B.P = O.C - Front * (0.5 * D - 0.45);
		B.ToRoad = Front;
		B.Along = FVector2d(-Front.Y, Front.X);
		B.Z = Z;
		Bench(W, B, Srgb(120, 124, 126), Frame);
	}

	/** A subway stair on its mapped outline: a railing of 1.07 m (42 in, the IBC guard height) round three sides, open at the end by the mapped entrance, and the dark well. */
	void SubwayStair(const FProps& W, const FOsdsOpenOutline& O, double Z)
	{
		const FLinearColor Iron = Srgb(38, 52, 46);
		const FVector2d Left(-O.Along.Y, O.Along.X);
		const double L = FMath::Max(O.LengthM, 1.5), D = FMath::Max(O.WidthM, 1.0);
		const double Open = FVector2d::DotProduct(O.Entry - O.C, O.Along) >= 0.0 ? 1.0 : -1.0;
		W.Box(O.C, O.Along, L - 0.16, D - 0.16, Z - 0.1, Z + 0.03, Srgb(14, 14, 15), Kind::Terrazzo);
		auto Rail = [&](const FVector2d& C, const FVector2d& Way, double Len)
		{
			const int32 Bars = FMath::Max(1, FMath::CeilToInt(Len / 1.2));
			for (int32 k = 0; k <= Bars; ++k) W.Box(C + Way * (Len * (static_cast<double>(k) / Bars - 0.5)), Way, 0.05, 0.05, Z - 0.05, Z + 1.07, Iron, Kind::Metal);
			for (const double H : { 0.15, 0.6, 1.02 }) W.Box(C, Way, Len, 0.04, Z + H, Z + H + 0.05, Iron, Kind::Metal, true);
		};
		for (const double Side : { -0.5, 0.5 }) Rail(O.C + Left * (Side * (D - 0.06)), O.Along, L);
		Rail(O.C - O.Along * (Open * 0.5 * (L - 0.06)), Left, D);
	}

	void PicnicTable(const FProps& W, const FSpot& S)
	{
		const FLinearColor Wood = Srgb(132, 100, 70);
		W.Box(S.P, S.Along, 1.8, 0.75, S.Z + 0.72, S.Z + 0.77, Wood, Kind::Metal);
		for (const double D : { -0.65, 0.65 }) W.Box(S.P + S.ToRoad * D, S.Along, 1.8, 0.25, S.Z + 0.43, S.Z + 0.47, Wood, Kind::Metal);
		for (const double A : { -0.7, 0.7 }) W.Box(S.P + S.Along * A, S.ToRoad, 1.5, 0.06, S.Z, S.Z + 0.72, Wood, Kind::Metal);
	}
}

namespace
{
	/** The ground a piece needs to itself (radius, m): its size with room to use it (estimates), a hydrant its 3 ft all round (IFC 507.5.5). */
	double RoomOf(FName Kind, bool bShelter)
	{
		if (Kind == TEXT("bicycle_parking")) return 1.25;
		if (Kind == TEXT("bus_stop")) return bShelter ? 2.4 : 0.6;
		if (Kind == TEXT("bench") || Kind == TEXT("picnic_table") || Kind == TEXT("fire_hydrant")) return 0.91;
		if (Kind == TEXT("bollard")) return 0.15;
		return 0.45;
	}

	/** Whether a shelter behind a stop's flag stands clear of every building and road (BusStop's 3.8 x 1.6 m roof). */
	bool ShelterFits(const OsdsTileDetail::FContext& X, const OsdsTileDetail::FStandingWalls& Walls, const FSpot& S)
	{
		for (const double A : { -1.9, 0.0, 1.9 })
		{
			for (const double D : { 0.5, 2.0 })
			{
				const FVector2d P = S.P + S.Along * A - S.ToRoad * D;
				if (!X.B.Roads.CanStandAt(P, 0.0) || Walls.Contains(P)) return false;
			}
		}
		return true;
	}

	/** The mapped shelter a bus stop belongs to: the nearest drawn one within 15 m (an estimate) with no street between; null: none. */
	const FOsdsOpenOutline* ShelterOf(const OsdsTileDetail::FContext& X, const FVector2d& Stop)
	{
		const FOsdsOpenOutline* Best = nullptr;
		double BestM = 15.0;
		for (const FOsdsOpenOutline& O : X.B.OpenOutlines)
		{
			const double D = O.DistanceM(Stop);
			if (O.Kind != TEXT("shelter") || D >= BestM) continue;
			bool bAcross = false;
			const int32 Steps = FMath::Max(1, FMath::CeilToInt(FVector2d::Distance(Stop, O.C)));
			FOsdsRoadHit Hit;
			// Rank 2 and up (FOsdsRoadNetwork::ClassRank): a service road is no street.
			for (int32 k = 0; k <= Steps && !bAcross; ++k) bAcross = X.B.Roads.FindCarriageway(FMath::Lerp(Stop, O.C, static_cast<double>(k) / Steps), Hit, INDEX_NONE, 0.0, 2);
			if (!bAcross) { Best = &O; BestM = D; }
		}
		return Best;
	}

	/** Moves a stop's pole along the kerb until it stands clear of its shelter's rectangle and every wall; false when it cannot. */
	bool StandBeside(const OsdsTileDetail::FContext& X, const OsdsTileDetail::FGroundPlan& Plan, const FOsdsOpenOutline& Shelter, FSpot& S)
	{
		const FVector2d From = S.P;
		for (double D = 0.0; D <= Shelter.LengthM + 1.0; D += 0.25)
		{
			for (const double Way : { 1.0, -1.0 })
			{
				const FVector2d P = From + S.Along * (Way * D), Pole = P + S.ToRoad * 0.3; // BusStop's post
				if (Shelter.DistanceM(Pole) < 0.35 || Plan.Walls().Contains(Pole)
					|| !Plan.MayStand(P, 0.3, OsdsTileDetail::FGroundPlan::OnDrive | OsdsTileDetail::FGroundPlan::OnParking | OsdsTileDetail::FGroundPlan::NoWater)) continue;
				S.P = P;
				if (D > 0.0) S.Z = X.B.StandingHeightAt(P, S.Z);
				return true;
			}
		}
		return false;
	}

	/**
	 * The map tile's own street items (FOsdsTileData::StreetItems) as furniture rows: none of a kind the furniture file
	 * already has, one stop where several routes map their own, racks no nearer than one is long. A shelter with no
	 * outline of its own goes to the bus stop it stands at (within 15 m, an estimate).
	 */
	void AddTileItems(const OsdsTileDetail::FContext& X, const OsdsTileDetail::FStandingWalls& Walls, TArray<FOsdsFurniture>& Items, TArray<FVector2d>& Units)
	{
		TSet<FName> InFile;
		for (const FOsdsFurniture& F : Items) InFile.Add(F.Kind);
		const int32 First = Items.Num();
		for (const FOsdsStreetItem& I : X.Data.StreetItems)
		{
			if (InFile.Contains(I.Kind) || I.Kind == TEXT("shelter") || I.Kind == TEXT("subway_entrance")) continue;
			const double ApartM = I.Kind == TEXT("bus_stop") ? 8.0 : I.Kind == TEXT("bicycle_parking") ? 2.7 : 0.8;
			bool bNear = false;
			for (int32 k = First; k < Items.Num(); ++k) bNear |= Items[k].Kind == I.Kind && FVector2d::Distance(Units[k], I.Unit) * X.Side < ApartM;
			if (bNear) continue;
			FOsdsFurniture& F = Items.AddDefaulted_GetRef();
			F.Kind = I.Kind;
			OsdsGeo::TileToLonLat(FVector2d(X.Data.Id.X, X.Data.Id.Y) + I.Unit, F.Lon, F.Lat);
			Units.Add(I.Unit);
		}
		for (const FOsdsStreetItem& I : X.Data.StreetItems)
		{
			const FVector2d P = I.Unit * X.Side;
			if (I.Kind != TEXT("shelter") || Walls.Contains(P)) continue;
			// The point an outline was made a shelter by lies up to 1.5 m outside it (BuildBuildings), and the outline may have moved since.
			if (X.B.OpenOutlines.ContainsByPredicate([&P](const FOsdsOpenOutline& O) { return O.Kind == TEXT("shelter") && O.DistanceM(P + O.MovedM) < 1.5; })) continue;
			int32 Best = INDEX_NONE;
			double BestM = 15.0;
			for (int32 k = First; k < Items.Num(); ++k)
			{
				const double D = FVector2d::Distance(Units[k], I.Unit) * X.Side;
				if (Items[k].Kind == TEXT("bus_stop") && D < BestM) { BestM = D; Best = k; }
			}
			if (Best != INDEX_NONE) Items[Best].bShelter = true;
		}
	}

	/** One home seen from its street: C on the road's centre line, Out away from it, Along beside it (m). */
	struct FHome
	{
		FVector2d C, Out, Along;
		double A0 = 0.0, A1 = 0.0;          // the house's ends along the street
		double Walk = 0.0;                  // where the front yard starts, out from the centre line
		double DriveA = 0.0, DriveW = 0.0;  // the driveway
		uint32 Seed = 0;
	};

	/** A home's driveway and the street it opens on. */
	struct FDrive
	{
		FHome Home;                              // Walk: where the drive starts, out from the centre line
		double End = 0.0;                        // ... and where it ends, at the wall
		double WalkZ = 0.0, RoadEdgeZ = 0.0;
		double Behind = 0.0, Walk = 0.0;         // the back of the kerb, and the walk's width behind it
		double Clear = 0.0;                      // past the kerb, the paved edge or the gravel shoulder: where a mailbox may stand
		bool bKerb = false, bMajor = false;
	};

	/**
	 * Each house built under the pitched-roof recipe that stands back from a street (a front yard over 4 m) gets a
	 * concrete drive, 3.0-3.6 m wide (a single drive is 10-12 ft; estimate), from behind the sidewalk to its front wall
	 * near one end of the house. None where it would cross another building or reach no wall within 40 m.
	 */
	bool DriveOf(const OsdsTileDetail::FContext& X, const OsdsTileDetail::FStandingWalls& Walls, int32 b, FDrive& Out_)
	{
		if (!X.Data.Buildings.IsValidIndex(b)) return false;
		const TArray<FVector2d>& RingU = X.Data.Buildings[b].Ring;
		if (RingU.Num() < 3) return false;
		FVector2d Mid = FVector2d::ZeroVector;
		for (const FVector2d& P : RingU) Mid += P * X.Side;
		Mid /= RingU.Num();
		FOsdsRoadHit Hit;
		if (!X.B.Roads.FindNearest(Mid, 45.0, Hit) || !X.B.Roads.Ribbons.IsValidIndex(Hit.Ribbon)) return false;
		const FOsdsRibbon& R = X.B.Roads.Ribbons[Hit.Ribbon];
		if (R.bService || R.bTrack || R.bPit || R.Class.StartsWith(TEXT("motorway")) || R.Class.StartsWith(TEXT("trunk"))) return false;
		if (!R.St.IsValidIndex(Hit.Station) || !R.St.IsValidIndex(Hit.Station + 1)) return false;
		const FOsdsRibbonStation& A = R.St[Hit.Station];
		const FOsdsRibbonStation& Bs = R.St[Hit.Station + 1];
		const double Tt = FMath::Clamp(Hit.T, 0.0, 1.0);
		const FVector2d C = FMath::Lerp(A.C, Bs.C, Tt);
		const FVector2d Rv = FMath::Lerp(A.R, Bs.R, Tt).GetSafeNormal();
		const double HalfW = FMath::Lerp(A.HalfW, Bs.HalfW, Tt);
		const double Sgn = Hit.Lateral >= 0.0 ? 1.0 : -1.0;
		const int32 SideIndex = Sgn > 0.0 ? 1 : 0;
		const FOsdsRibbonSide& Side = R.Sides[SideIndex];
		const bool bKerb = Side.Edge.IsValidIndex(Hit.Station) && Side.Edge[Hit.Station] == EOsdsRoadEdge::Kerb;
		const double Walk = bKerb && Side.SidewalkM.IsValidIndex(Hit.Station) ? Side.SidewalkM[Hit.Station] : 0.0;
		const double Behind = HalfW + (bKerb ? GutterM + CurbBatterM + CurbTopM : TownEdgeM);
		const FVector2d Out = Rv * Sgn, Along(-Out.Y, Out.X);
		double A0 = 1e9, A1 = -1e9, Near = 1e9;
		for (const FVector2d& Pu : RingU)
		{
			const FVector2d D = Pu * X.Side - C;
			A0 = FMath::Min(A0, FVector2d::DotProduct(D, Along));
			A1 = FMath::Max(A1, FVector2d::DotProduct(D, Along));
			Near = FMath::Min(Near, FVector2d::DotProduct(D, Out));
		}
		if (Near - Behind - Walk < 4.0 || A1 - A0 < 5.0) return false;
		const uint32 H = HashCombine(GetTypeHash(X.Data.Id), static_cast<uint32>(b) * 2654435761u);
		const double U1 = static_cast<double>((H >> 8) & 0xFFFF) / 65535.0, U2 = static_cast<double>((H >> 16) & 0xFFFF) / 65535.0;
		const double DriveW = 3.0 + 0.6 * U2;
		const double DriveA = U1 < 0.5 ? A0 + 0.5 * DriveW + 0.4 : A1 - 0.5 * DriveW - 0.4;
		const double RoadEdgeZ = Out_.RoadEdgeZ = FMath::Lerp(A.Height(HalfW * Sgn), Bs.Height(HalfW * Sgn), Tt);
		Out_.WalkZ = bKerb ? RoadEdgeZ - GutterDropM + CurbFaceM + SidewalkSlope * Walk : RoadEdgeZ - TownEdgeDropM;
		// From the back of the walk out to the wall: stop at the first building.
		const double Start = Behind + Walk + (bKerb ? 0.0 : 0.2);
		double End = Start;
		bool bWall = false;
		for (double L = Start + 0.5; L < Start + 40.0; L += 0.5)
		{
			const FVector2d P = C + Along * DriveA + Out * L;
			if (Walls.Contains(P)) { bWall = true; break; }
			// A drive never runs across a road or off the tile (its heights are not known there: a slab 1.4 m up in the next tile's road, Bronx).
			if (!X.B.Roads.CanStandAt(P - Along * (0.5 * DriveW), 0.0) || !X.B.Roads.CanStandAt(P + Along * (0.5 * DriveW), 0.0)) break;
			End = L;
		}
		if (!bWall || End - Start < 3.0) return false;
		Out_.Home.C = C; Out_.Home.Out = Out; Out_.Home.Along = Along;
		Out_.Home.A0 = A0; Out_.Home.A1 = A1; Out_.Home.Walk = Start;
		Out_.Home.DriveA = DriveA; Out_.Home.DriveW = DriveW; Out_.Home.Seed = H;
		Out_.End = End; Out_.Behind = Behind; Out_.Walk = Walk;
		Out_.Clear = HalfW + EdgeWidthM(Side.Edge.IsValidIndex(Hit.Station) ? Side.Edge[Hit.Station] : EOsdsRoadEdge::Rural);
		Out_.bKerb = bKerb; Out_.bMajor = R.bMajor;
		return true;
	}

	/** Stands a home's own things (OsdsYardObjects) round its front: never in a wall, a road, water or on the drive (a covered car: on it). */
	int32 YardObjects(const OsdsTileDetail::FContext& X, const FHome& H, const FOsdsFactSet& Facts, const TSet<FString>* Skip)
	{
		using namespace OsdsYardObjects;
		TArray<FPick> Picks;
		Choose(Table(), Facts, H.Seed, Picks, Skip);
		auto At = [&H](double A, double L) { return H.C + H.Along * A + H.Out * L; };
		using OsdsTileDetail::FGroundPlan;
		const TSharedRef<const FGroundPlan> Plan = OsdsTileDetail::GroundPlan(X);
		auto Inside = [&Plan](const FVector2d& P) { return Plan->Walls().Contains(P); };
		// The front wall at A: the first point inside a building, going out from the walk; negative: none within 40 m.
		auto WallAt = [&](double A)
		{
			for (double L = H.Walk; L < H.Walk + 40.0; L += 0.25) if (Inside(At(A, L))) return L;
			return -1.0;
		};
		auto Clear = [&](const FVector2d& P, double R, bool bDrive)
		{
			if (P.X < R || P.Y < R || P.X > X.Side - R || P.Y > X.Side - R) return false;
			if (!Plan->MayStand(P, 0.3, bDrive ? FGroundPlan::OnDrive : FGroundPlan::None)) return false;
			for (int32 k = 0; k < 8; ++k)
			{
				const double T = UE_DOUBLE_TWO_PI * k / 8.0;
				if (Inside(P + FVector2d(FMath::Cos(T), FMath::Sin(T)) * R)) return false;
			}
			return true;
		};
		TArray<TPair<FVector2d, double>> Taken;
		int32 Stood = 0;
		for (const FPick& Pick : Picks)
		{
			const EWhere Where = Pick.Object->Where;
			const uint32 Bits = MurmurFinalize32(Pick.Hash + 7u);
			const double U = (Bits & 0xFFFF) / 65535.0, V = (Bits >> 16) / 65535.0;
			const bool bDrive = Where == EWhere::Drive;
			const double R = bDrive ? 0.9 : Where == EWhere::Yard ? 1.6 : Pick.Object->Kind == TEXT("yard_table_set") ? 1.0 : 0.5; // half its size and a hand's width (m)
			const double Away = H.DriveA < 0.5 * (H.A0 + H.A1) ? 1.0 : -1.0; // the end of the house without the drive
			for (int32 k = 0; k < Pick.Count; ++k)
			{
				double A = FMath::Lerp(H.A0 + 0.8, H.A1 - 0.8, U) + 1.0 * k, L = 0.0;
				if (bDrive) A = H.DriveA;
				else if (Where == EWhere::Side) A = (Away > 0.0 ? H.A1 : H.A0) + Away * (R + 0.15);
				const double Wall = Where == EWhere::Side ? WallAt((Away > 0.0 ? H.A1 : H.A0) - Away * 0.4) : WallAt(A);
				if (Wall < 0.0) break;
				if (bDrive) L = Wall - 3.0;
				else if (Where == EWhere::Side) L = Wall + 0.8 + 1.5 * V;
				else if (Where == EWhere::Yard) L = FMath::Lerp(H.Walk, Wall, 0.45 + 0.2 * V);
				else L = Wall - R - 0.1;
				if (L < H.Walk + R) break;
				if (!bDrive && FMath::Abs(A - H.DriveA) < 0.5 * H.DriveW + R) break;
				const FVector2d P = At(A, L);
				if (!Clear(P, R, bDrive)) break;
				// A coiled hose stands against the wall itself, on the ground: its back is found to 1 cm.
				const bool bLeans = Pick.Object->Kind == TEXT("yard_hose");
				FVector2d Foot = P;
				if (bLeans)
				{
					double Lo = Wall - 0.25, Hi = Wall;
					for (int32 n = 0; n < 5; ++n) { const double M = 0.5 * (Lo + Hi); (Inside(At(A, M)) ? Hi : Lo) = M; }
					Foot = At(A, Lo - 0.02);
				}
				bool bFree = true;
				for (const TPair<FVector2d, double>& T : Taken) bFree &= FVector2d::Distance(T.Key, P) >= T.Value + R - 0.05;
				if (!bFree) break;
				// Seats and benches face the street, a little turned as people leave them; a car stands along its drive.
				const double Turn = FMath::DegreesToRadians(bLeans ? 0.0 : bDrive ? 2.0 * (V - 0.5) : Where == EWhere::Wall ? 8.0 * (V - 0.5) : 36.0 * (V - 0.5));
				const FVector2d F = -H.Out;
				const FVector2d Front(F.X * FMath::Cos(Turn) - F.Y * FMath::Sin(Turn), F.X * FMath::Sin(Turn) + F.Y * FMath::Cos(Turn));
				const double Z = X.B.TerrainN > 0 ? X.B.TerrainHeightAt(Foot) : X.Data.HeightAtUnit(Foot / X.Side);
				if (!Model(X, *Pick.Object->Kind, Foot, Front, Z + (bDrive ? 0.05 : 0.0), Pick.Hash + k, FLinearColor::Black, 0.f)) break;
				Taken.Emplace(P, R);
				++Stood;
			}
		}
		return Stood;
	}
}

namespace OsdsStreetFurniture
{
	void PlanDrives(const OsdsTileDetail::FContext& X)
	{
		if (CVarFurniture.GetValueOnAnyThread() != 1 || X.B.HomeBuildings.IsEmpty()) return;
		const OsdsTileDetail::FStandingWalls Walls(X);
		for (const int32 b : X.B.HomeBuildings)
		{
			FDrive D;
			if (!DriveOf(X, Walls, b, D)) continue;
			// From the back of the kerb: the mouth across the walk is driven over too.
			FOsdsOpenOutline& Area = X.B.Drives.AddDefaulted_GetRef();
			Area.Building = b;
			Area.C = D.Home.C + D.Home.Along * D.Home.DriveA + D.Home.Out * (0.5 * (D.Behind + D.End));
			Area.Along = D.Home.Out;
			Area.LengthM = D.End - D.Behind;
			Area.WidthM = D.Home.DriveW;
			Area.Kind = TEXT("driveway");
		}
	}

	void Build(const OsdsTileDetail::FContext& X, FStats* OutStats)
	{
		const int32 Mode = CVarFurniture.GetValueOnAnyThread();
		if (Mode <= 0) return;
		FOsdsTileBuild& B = X.B;
		FOsdsMeshData& Mesh = B.Layer(EOsdsTileLayer::Props);
		FStats Stats;

		// The local look from the place graph: hydrant, bench and bin colours of the region.
		// The tile's context record carries them already inferred (region, Köppen, season).
		FOsdsFactSet Facts;
		if (X.Cells)
		{
			Facts = X.Cells->TileFacts;
		}
		else
		{
			const FOsdsPlaceRules& Rules = OsdsPlaceGraph::Rules();
			Rules.RegionFacts(X.LatDeg, X.LonDeg, Facts);
			Rules.Infer(Facts);
		}
		// A model keeps its own colours unless the place (a fact) or the object (its OSM colour) says otherwise.
		bool bHydrantFact = false, bBenchFact = false, bBinFact = false, bBollardFact = false;
		const FLinearColor HydrantBody = PlaceColour(Facts, TEXT("hydrant"), Srgb(196, 40, 36), &bHydrantFact);
		const FLinearColor HydrantCap = PlaceColour(Facts, TEXT("hydrant_cap"), HydrantBody);
		const FLinearColor BenchSeat = PlaceColour(Facts, TEXT("bench"), Srgb(118, 84, 56), &bBenchFact);
		const FLinearColor Frame = PlaceColour(Facts, TEXT("street_metal"), Srgb(40, 44, 42));
		const FLinearColor BinColour = PlaceColour(Facts, TEXT("bin"), Srgb(34, 58, 44), &bBinFact);
		const FLinearColor BollardColour = PlaceColour(Facts, TEXT("bollard"), Srgb(70, 72, 72), &bBollardFact);
		auto Amount = [](bool bFact, const FString& Osm) { return bFact || HasPaint(Osm) ? 1.f : 0.f; };

		using OsdsTileDetail::FGroundPlan;
		const TSharedRef<const FGroundPlan> Plan = OsdsTileDetail::GroundPlan(X);
		const OsdsTileDetail::FStandingWalls& Walls = Plan->Walls();
		// 1. What the map has, where the map has it.
		TArray<FOsdsFurniture> Items;
		const bool bFile = OsdsFurniture::ForTile(X.Data.Id, Items);
		const int32 FileItems = Items.Num();
		TArray<FVector2d> Units;
		Units.Reserve(Items.Num() + X.Data.StreetItems.Num());
		for (const FOsdsFurniture& F : Items) Units.Add(OsdsGeo::LonLatToTile(F.Lon, F.Lat) - FVector2d(X.Data.Id.X, X.Data.Id.Y));
		// Few tiles have a furniture file. The map tile itself carries the same OpenStreetMap points for these kinds
		// (helper/street-items.mjs): they come after the file's, and only where it has none of the kind.
		AddTileItems(X, Walls, Items, Units);
		// The shelters and subway stairs that are outlines on the map (#271, OsdsTileDetail::BuildBuildings).
		int32 Shelters = 0, Stairs = 0, LeftOut = 0, OffRoad = 0;
		for (const FOsdsOpenOutline& O : B.OpenOutlines)
		{
			if (O.Kind.IsNone()) { ++LeftOut; continue; }
			FSpot S;
			// Only the walk's height and the way to the road: BuildBuildings has checked the place. The answer is no use here: the outline's own walls stand in the way.
			Place(X, *Plan, O.C, 0.0, S);
			OffRoad += !O.MovedM.IsZero();
			FProps W{ Mesh, static_cast<float>(O.Building % 97) / 97.f };
			if (O.Kind == TEXT("shelter")) { MappedShelter(W, O, S.ToRoad, S.Z, Frame); ++Shelters; }
			else { SubwayStair(W, O, S.Z); ++Stairs; }
			B.StreetPieces.Add({ O.C, 0.5 * O.LengthM + 0.3, O.Kind, true });
		}
		if (!B.OpenOutlines.IsEmpty())
		{
			UE_LOG(LogTemp, Display, TEXT("OSDS tile %s: %d small outlines are no buildings: %d bus shelters, %d subway stairs (%d moved out of a road), %d left out"), *OsdsTileName(X.Data.Id), B.OpenOutlines.Num(), Shelters, Stairs, OffRoad, LeftOut);
		}
		TArray<FVector2d> Hydrants;
		int32 Crowded = 0;
		for (int32 ItemIndex = 0; ItemIndex < Items.Num(); ++ItemIndex)
		{
			const FOsdsFurniture& F = Items[ItemIndex];
			const FVector2d U = Units[ItemIndex];
			if (U.X < 0.0 || U.Y < 0.0 || U.X >= 1.0 || U.Y >= 1.0) continue;
			const FName K = F.Kind;
			const double Setback = K == TEXT("fire_hydrant") ? 0.45 : K == TEXT("bollard") ? 0.3 : K == TEXT("bus_stop") ? 0.5 : K == TEXT("street_cabinet") ? 0.6 : 0.9;
			FSpot S;
			bool bStands = Place(X, *Plan, U * X.Side, Setback, S);
			// A stop at a mapped shelter is its pole only, at the shelter's end if it was mapped in it: the shelter and its bench stand already.
			const FOsdsOpenOutline* Shelter = K == TEXT("bus_stop") ? ShelterOf(X, S.P) : nullptr;
			if (Shelter) bStands = StandBeside(X, *Plan, *Shelter, S);
			if (!bStands) continue;
			const bool bShelter = F.bShelter && !Shelter, bBench = F.bBench && !Shelter;
			// The tile's points moved behind the kerb must not land in one another. A shelter's circle is far wider than the shelter: a stop was held against its walls.
			const double Room = RoomOf(K, bShelter);
			if (ItemIndex >= FileItems && B.StreetPieces.ContainsByPredicate([&](const FOsdsStreetPiece& Q)
				{ return !(Shelter && Q.Kind == TEXT("shelter")) && FVector2d::Distance(Q.P, S.P) < Q.RadiusM + Room; })) { ++Crowded; continue; }
			const uint32 H = HashCombine(GetTypeHash(F.Lat), GetTypeHash(F.Lon));
			FProps W{ Mesh, static_cast<float>((H >> 8) & 0xFFFF) / 65535.f };
			if (K == TEXT("fire_hydrant"))
			{
				const FLinearColor Body = Paint(F.Colour, HydrantBody);
				if (!Model(X, TEXT("hydrant"), S.P, S.ToRoad, S.Z, H, Body, Amount(bHydrantFact, F.Colour))) Hydrant(W, S, Body, Paint(F.Colour, HydrantCap));
				Hydrants.Add(S.P);
			}
			else if (K == TEXT("bench"))
			{
				const FLinearColor Seat = Paint(F.Colour, BenchSeat);
				if (!Model(X, TEXT("bench"), S.P, S.ToRoad, S.Z, H, Seat, Amount(bBenchFact, F.Colour))) Bench(W, S, Seat, Frame);
			}
			else if (K == TEXT("waste_basket"))
			{
				const FLinearColor Col = Paint(F.Colour, BinColour);
				if (!Model(X, TEXT("bin"), S.P, S.ToRoad, S.Z, H, Col, Amount(bBinFact, F.Colour))) Bin(W, S, Col);
			}
			else if (K == TEXT("bollard"))
			{
				const FLinearColor Col = Paint(F.Colour, BollardColour);
				if (!Model(X, TEXT("bollard"), S.P, S.ToRoad, S.Z, H, Col, Amount(bBollardFact, F.Colour))) Bollard(W, S, Col);
			}
			// A utility cabinet has no code version: a model or nothing.
			else if (K == TEXT("street_cabinet")) { if (!Model(X, TEXT("utility_box"), S.P, S.ToRoad, S.Z, H, FLinearColor::Black, 0.f)) continue; }
			else if (K == TEXT("post_box")) PostBox(W, S);
			else if (K == TEXT("bicycle_parking")) BikeRack(W, S, Frame);
			else if (K == TEXT("bus_stop")) BusStop(W, S, bShelter && ShelterFits(X, Walls, S), bBench, Frame);
			else if (K == TEXT("picnic_table")) { if (!Model(X, TEXT("yard_picnic_table"), S.P, S.ToRoad, S.Z, H, FLinearColor::Black, 0.f)) PicnicTable(W, S); }
			else continue;
			B.StreetPieces.Add({ S.P, Room, K, true });
			++Stats.Mapped;
		}

		// 2. What the map leaves out, by rule: a hydrant every 300 ft (91 m) along curbed
		// streets, sides alternating, anchored to the world so the rhythm runs across tile
		// seams (US practice: 300-500 ft in town; NFPA 1 / IFC Appendix C spacing tables),
		// none within 45 m of a mapped one.
		constexpr double SpacingM = 91.44;
		const FOsdsRoadNetwork& Roads = B.Roads;
		for (int32 r = 0; r < (Mode == 1 ? Roads.Ribbons.Num() : 0); ++r)
		{
			const FOsdsRibbon& Ribbon = Roads.Ribbons[r];
			if (Ribbon.bService || Ribbon.bTrack || Ribbon.bUnpaved || Ribbon.St.Num() < 2) continue;
			const FVector2d T0 = Ribbon.St[0].T;
			const double Canon = (T0.X > 1e-6 || (FMath::Abs(T0.X) <= 1e-6 && T0.Y > 0.0)) ? 1.0 : -1.0;
			const FVector2d World0(X.Data.Id.X * X.Side + Ribbon.St[0].C.X, X.Data.Id.Y * X.Side + Ribbon.St[0].C.Y);
			const double Anchor = FVector2d::DotProduct(World0, T0) * Canon;
			for (int32 i = 0; i + 1 < Ribbon.St.Num(); ++i)
			{
				const FOsdsRibbonStation& A = Ribbon.St[i];
				const FOsdsRibbonStation& Bs = Ribbon.St[i + 1];
				const double U0 = Anchor + Canon * (A.S - Ribbon.St[0].S), U1 = Anchor + Canon * (Bs.S - Ribbon.St[0].S);
				const double Lo = FMath::Min(U0, U1), Hi = FMath::Max(U0, U1);
				for (double Mark = FMath::CeilToDouble(Lo / SpacingM) * SpacingM; Mark < Hi; Mark += SpacingM)
				{
					const int32 SideIndex = (FMath::FloorToInt(Mark / SpacingM) & 1);
					const FOsdsRibbonSide& Side = Ribbon.Sides[SideIndex];
					if (!Side.Edge.IsValidIndex(i) || Side.Edge[i] != EOsdsRoadEdge::Kerb) continue;
					if (Side.Cut.IsValidIndex(i) && Side.Cut[i]) continue;
					if (Side.SidewalkM.IsValidIndex(i) && Side.SidewalkM[i] < 1.2f) continue;
					const double Tt = (Mark - U0) / (U1 - U0);
					// The context record: no hydrant where OSM maps no sidewalk, or beside water or a beach.
					const FOsdsCellContext* Cell = X.Cells ? X.Cells->At(r, FMath::Lerp(A.S, Bs.S, Tt)) : nullptr;
					if (Cell)
					{
						const FOsdsCellSide& CS = Cell->Sides[SideIndex];
						if ((CS.bSidewalkMapped && CS.Sidewalk == TEXT("no")) || CS.LandUse == TEXT("water") || CS.LandUse == TEXT("beach")) continue;
					}
					const double Sgn = SideIndex == 0 ? -1.0 : 1.0;
					const FVector2d C = FMath::Lerp(A.C, Bs.C, Tt);
					const FVector2d Rv = FMath::Lerp(A.R, Bs.R, Tt).GetSafeNormal();
					const double HalfW = FMath::Lerp(A.HalfW, Bs.HalfW, Tt);
					const FVector2d P = C + Rv * Sgn * (HalfW + GutterM + CurbBatterM + CurbTopM + 0.45);
					bool bNear = false;
					for (const FVector2d& Q : Hydrants) bNear |= FVector2d::DistSquared(P, Q) < 45.0 * 45.0;
					for (const FOsdsStreetPiece& Q : B.StreetPieces) bNear |= Q.bMapped && FVector2d::Distance(P, Q.P) < Q.RadiusM + 0.3; // not through a mapped rack
					if (bNear || !Plan->MayStand(P, 0.3, FGroundPlan::NoWater)) continue;
					FSpot S;
					S.P = P;
					S.ToRoad = -Rv * Sgn;
					S.Along = FVector2d(-S.ToRoad.Y, S.ToRoad.X);
					const double Edge = FMath::Lerp(A.Height(HalfW * Sgn), Bs.Height(HalfW * Sgn), Tt);
					S.Z = X.B.StandingHeightAt(S.P, Edge - GutterDropM + CurbFaceM);
					FProps W{ Mesh, Cell ? static_cast<float>((Cell->Seed >> 8) & 0xFFFF) / 65535.f : 0.3f };
					if (!Model(X, TEXT("hydrant"), S.P, S.ToRoad, S.Z, HashCombine(GetTypeHash(r), GetTypeHash(i)), HydrantBody, bHydrantFact ? 1.f : 0.f)) Hydrant(W, S, HydrantBody, HydrantCap);
					Hydrants.Add(P);
					B.StreetPieces.Add({ P, RoomOf(TEXT("fire_hydrant"), false), TEXT("fire_hydrant"), false });
					++Stats.Inferred;
				}
			}
		}
		// 3. A home's driveway (DriveOf) and, outside dense blocks, a curbside mailbox beside the drive's mouth.
		int32 Drives = 0, Boxes = 0, Yard = 0;
		// World Sense (osds.World.Sense, 0: null, nothing changes): the homes' lots, drawn after everything below.
		const TUniquePtr<OsdsLots::FPlan> Lots = Mode == 1 ? OsdsLots::Plan(X, Facts) : nullptr;
		TMap<int32, int32> InFront;
		const FLinearColor DriveC = Srgb(150, 146, 138);
		static const FLinearColor BoxColours[] = { Srgb(28, 28, 30), Srgb(28, 28, 30), Srgb(200, 200, 196), Srgb(90, 92, 94), Srgb(40, 60, 46) };
		static const FLinearColor PostColours[] = { Srgb(226, 224, 218), Srgb(96, 72, 52), Srgb(40, 40, 42) };
		for (int32 HomeIndex = 0; HomeIndex < (Mode == 1 ? B.HomeBuildings.Num() : 0); ++HomeIndex)
		{
			FDrive D;
			if (!DriveOf(X, Walls, B.HomeBuildings[HomeIndex], D)) continue;
			const FVector2d &C = D.Home.C, &Out = D.Home.Out, &Along = D.Home.Along;
			const double A0 = D.Home.A0, A1 = D.Home.A1, DriveA = D.Home.DriveA, DriveW = D.Home.DriveW, Start = D.Home.Walk;
			const double End = D.End, WalkZ = D.WalkZ, RoadEdgeZ = D.RoadEdgeZ, Behind = D.Behind, Walk = D.Walk;
			const uint32 H = D.Home.Seed;
			const bool bKerb = D.bKerb;
			// Strips of 2 m following the ground 5 cm proud (the ground mesh's own triangles lie within a few cm),
			// level with the walk at the mouth.
			FProps W{ Mesh, static_cast<float>(static_cast<double>((H >> 8) & 0xFFFF) / 65535.0) };
			const int32 DriveStart = Mesh.Indices.Num();
			const int32 Steps = FMath::Max(1, FMath::CeilToInt((End - Start) / 2.0));
			for (int32 k = 0; k < Steps; ++k)
			{
				const double La = Start + (End - Start) * k / Steps, Lb = Start + (End - Start) * (k + 1) / Steps;
				const FVector2d Pa0 = C + Along * (DriveA - 0.5 * DriveW) + Out * La, Pa1 = C + Along * (DriveA + 0.5 * DriveW) + Out * La;
				const FVector2d Pb0 = C + Along * (DriveA - 0.5 * DriveW) + Out * Lb, Pb1 = C + Along * (DriveA + 0.5 * DriveW) + Out * Lb;
				W.DriveStrip(B, Pa1, Pa0, Pb0, Pb1, k == 0, k == Steps - 1, WalkZ, DriveC);
			}
			if (X.Web) X.Web->Add({ EOsdsTileLayer::Props, DriveStart, Mesh.Indices.Num(), OsdsSeamWeb::EKind::Driveway });
			B.StreetPieces.Add({ C + Along * DriveA + Out * (Behind + 0.5 * Walk), 0.5 * DriveW + 0.5, TEXT("driveway"), false });
			++Drives;
			const int32 HomeRow = B.HomeBuildings[HomeIndex];
			const int32 Stood = YardObjects(X, D.Home, Facts, Lots ? Lots->SkipInFront(HomeRow) : nullptr);
			Yard += Stood;
			if (Lots) InFront.Add(HomeRow, Stood);
			// The mailbox at the curb beside the drive's mouth, on the side away from the house's middle
			// (none on blocks with alleys and slot boxes is beyond the map; most US homes off arterials have one;
			// 70 %, estimate).
			if (static_cast<double>((H >> 16) & 0xFFFF) / 65535.0 > 0.3 && !D.bMajor)
			{
				FSpot S;
				const double Side2 = DriveA < 0.5 * (A0 + A1) ? -1.0 : 1.0;
				S.P = C + Along * (DriveA + Side2 * (0.5 * DriveW + 0.6)) + Out * (D.Clear + 0.18);
				S.ToRoad = -Out;
				S.Along = Along;
				S.Z = X.B.StandingHeightAt(S.P, bKerb ? RoadEdgeZ - GutterDropM + CurbFaceM : RoadEdgeZ - TownEdgeDropM);
				const double BoxRoadZ = OsdsStanding::MailboxRoadM(S.Z, RoadEdgeZ);
				S.bByRoad = true;
				if (FMath::Abs(S.Z - RoadEdgeZ) < 0.6 && Plan->MayStand(S.P, 0.3, FGroundPlan::NoWater))
				{
					const FLinearColor BoxC = BoxColours[(H >> 4) % 5], PostC = PostColours[(H >> 12) % 3];
					// The model's origin is the post's centre at road level (its floor 1.09 m above it).
					if (!Model(X, TEXT("mailbox"), S.P - S.ToRoad * 0.12, S.ToRoad, BoxRoadZ, H, BoxC, 1.f, PostC, 1.f)) Mailbox(W, S, BoxRoadZ, BoxC, PostC);
					++Boxes;
				}
			}
		}
		UE_LOG(LogTemp, Display, TEXT("OSDS tile %s: %d street furniture (%d mapped of %d: %s, %d from the map tile, %d too near another piece; %d hydrants by rule, %d driveways, %d mailboxes, %d yard objects)"), *OsdsTileName(X.Data.Id),
			Stats.Mapped + Stats.Inferred + Drives + Boxes + Yard, Stats.Mapped, Items.Num(), bFile ? *FString::Printf(TEXT("%d from its furniture file"), FileItems) : TEXT("no furniture file"), Items.Num() - FileItems, Crowded, Stats.Inferred, Drives, Boxes, Yard);
		if (Lots) OsdsLots::Build(X, *Lots, InFront);
		if (OutStats) *OutStats = Stats;
	}

	bool StandByRule(const OsdsTileDetail::FContext& X, const FOsdsFactSet& Facts, FName K, const FVector2d& P, const FVector2d& ToRoad, double Z, uint32 Hash)
	{
		if (CVarFurniture.GetValueOnAnyThread() != 1) return false; // 2: mapped items only
		if (!OsdsTileDetail::GroundPlan(X)->MayStand(P)) return false;
		FSpot S;
		S.P = P;
		S.ToRoad = ToRoad;
		S.Along = FVector2d(-ToRoad.Y, ToRoad.X);
		S.Z = Z;
		S.bByRoad = true;
		const FProps W{ X.B.Layer(EOsdsTileLayer::Props), static_cast<float>((Hash >> 8) & 0xFFFF) / 65535.f };
		if (K == TEXT("bicycle_parking")) BikeRack(W, S, PlaceColour(Facts, TEXT("street_metal"), Srgb(40, 44, 42)));
		else if (K == TEXT("post_box")) PostBox(W, S);
		else if (K != TEXT("street_cabinet") || !Model(X, TEXT("utility_box"), P, ToRoad, Z, Hash, FLinearColor::Black, 0.f)) return false;
		X.B.StreetPieces.Add({ P, RoomOf(K, false), K, false });
		return true;
	}

	bool StandModel(const OsdsTileDetail::FContext& X, const FString& K, const FVector2d& P, const FVector2d& Front, double Z, uint32 Hash)
	{
		return Model(X, *K, P, Front, Z, Hash, FLinearColor::Black, 0.f);
	}
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsDrivewayEdgeTest, "OSDS.World.Driveway.GradedEdge",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsDrivewayEdgeTest::RunTest(const FString& Parameters)
{
	FOsdsTileBuild Tile;
	Tile.TileSizeM = 4.0;
	Tile.TerrainN = 1;
	Tile.TerrainHeights = { 2.f, 2.f, 3.f, 3.f };
	FOsdsMeshData Mesh;
	FProps Props{ Mesh };
	Props.DriveStrip(Tile, { 0, 0 }, { 3, 0 }, { 3, 2 }, { 0, 2 }, true, false, 2.25, FLinearColor::White);
	if (!TestEqual(TEXT("Top, mouth and two sides only"), Mesh.Positions.Num(), 16)) return false;
	TestTrue(TEXT("Mouth meets raised walk"), FMath::IsNearlyEqual(Mesh.Positions[0].Z, 227.0, 0.001));
	TestTrue(TEXT("Next row follows graded slope"), FMath::IsNearlyEqual(Mesh.Positions[2].Z, 255.0, 0.001));
	TestTrue(TEXT("Mouth extends below ground"), Mesh.Positions[4].Z < 200.0 && Mesh.Positions[5].Z < 200.0);
	TestTrue(TEXT("Mouth faces street"), Mesh.Normals[4].Y < -0.99);
	return true;
}
#endif
