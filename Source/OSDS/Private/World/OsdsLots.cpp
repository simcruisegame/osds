// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsLots.h"

#include "Knowledge/OsdsPlaceGraph.h"
#include "Knowledge/OsdsRoadsideData.h"
#include "Knowledge/OsdsSense.h"
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsStreetFurniture.h"
#include "World/OsdsStreetProps.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsThin.h"
#include "World/OsdsTileDetail.h"
#include "World/OsdsVenueMeshes.h"
#include "World/OsdsWallMix.h"
#include "HAL/PlatformTime.h"

namespace
{
	namespace Kind = OsdsSurfaceKind;
	namespace Core = OsdsSenseCore;

	Core::Vec To(const FVector2d& P) { return { P.X, P.Y }; }
	FVector2d From(const Core::Vec& P) { return FVector2d(P.X, P.Y); }
	FLinearColor Srgb(uint8 R, uint8 G, uint8 B) { return FLinearColor::FromSRGBColor(FColor(R, G, B)); }

	/** What the finished tile answers. */
	class FAsk final : public Core::Ask
	{
	public:
		explicit FAsk(const OsdsTileDetail::FContext& InX) : X(InX), Ground(OsdsTileDetail::GroundPlan(InX)) {}
		virtual bool MayStand(Core::Vec P, double MarginM) const override { return Ground->MayStand(From(P), MarginM); }
		virtual double GroundZ(Core::Vec P) const override
		{
			const FVector2d Q(FMath::Clamp(P.X, 0.0, X.Side), FMath::Clamp(P.Y, 0.0, X.Side));
			return X.B.TerrainN > 0 ? X.B.TerrainHeightAt(Q) : X.Data.HeightAtUnit(Q / X.Side);
		}
		virtual bool Dry(Core::Vec P) const override { return !(X.IsWater && X.IsWater(From(P))) && !(X.IsPavedPath && X.IsPavedPath(From(P))); }
		virtual const char* GroundAt(Core::Vec P) const override
		{
			if (X.IsWater && X.IsWater(From(P))) return "ground.water";
			return X.IsPavedPath && X.IsPavedPath(From(P)) ? "ground.paved" : "ground.lawn";
		}
		virtual bool CanDraw(const std::string& Draw) const override
		{
			if (Draw == "code:shed" || Draw == "code:condenser") return true;
			return Draw.rfind("model:", 0) == 0 && OsdsStreetProps::EntryFor(FString(UTF8_TO_TCHAR(Draw.c_str() + 6)), 0u) != INDEX_NONE;
		}
	private:
		const OsdsTileDetail::FContext& X;
		const TSharedRef<const OsdsTileDetail::FGroundPlan> Ground;
	};

	/** The roads as straight pieces to the back of their walks. A station stands every few metres: those in line are one piece. */
	void RoadsOf(const FOsdsRoadNetwork& Roads, std::vector<Core::RoadIn>& Out)
	{
		constexpr double BendM = 0.06, WidthM = 0.15, LongestM = 80.0;
		for (int32 r = 0; r < Roads.Ribbons.Num(); ++r)
		{
			const FOsdsRibbon& Rb = Roads.Ribbons[r];
			const bool bStreet = !Rb.bService && !Rb.bTrack && !Rb.bPit && !Rb.Class.StartsWith(TEXT("motorway")) && !Rb.Class.StartsWith(TEXT("trunk"));
			TArray<FVector2d> Half; // left, right
			Half.SetNumUninitialized(Rb.St.Num());
			for (int32 i = 0; i < Rb.St.Num(); ++i)
			{
				double HeightM = 0.0;
				for (int32 s = 0; s < 2; ++s)
				{
					double& Reach = s == 0 ? Half[i].X : Half[i].Y;
					if (Rb.Sides[s].Edge.IsValidIndex(i) && Rb.Sides[s].SidewalkM.IsValidIndex(i)) Roads.OuterEdge(r, i, s, Reach, HeightM);
					else Reach = Rb.St[i].HalfW + 1.0;
				}
			}
			for (int32 i = 0; i + 1 < Rb.St.Num();)
			{
				FVector2d Most = FVector2d::Max(Half[i], Half[i + 1]), Least = FVector2d::Min(Half[i], Half[i + 1]);
				int32 j = i + 1;
				for (; j + 1 < Rb.St.Num(); ++j)
				{
					const FVector2d Hi = FVector2d::Max(Most, Half[j + 1]), Lo = FVector2d::Min(Least, Half[j + 1]);
					const FVector2d A = Rb.St[i].C, B = Rb.St[j + 1].C;
					if ((Hi - Lo).GetMax() > WidthM || FVector2d::Distance(A, B) > LongestM) break;
					bool bStraight = true;
					for (int32 k = i + 1; k <= j && bStraight; ++k) bStraight = Core::PointToSegment(To(Rb.St[k].C), To(A), To(B)) < BendM;
					if (!bStraight) break;
					Most = Hi; Least = Lo;
				}
				Out.push_back({ To(Rb.St[i].C), To(Rb.St[j].C), Most.X + BendM, Most.Y + BendM, bStreet });
				i = j;
			}
		}
	}

	/** Small solids in tile metres for the Props layer. UV0 in metres, UV1 the surface kind and the wall it is built of. */
	struct FWriter
	{
		FOsdsMeshData& M;
		FLinearColor Col = FLinearColor::White;
		FVector2D Surface = FVector2D::ZeroVector;

		void Quad(const FVector3d (&P)[4], const FVector2D (&Uv)[4]) const
		{
			const FVector N = FVector(FVector3d::CrossProduct(P[1] - P[0], P[3] - P[0]).GetSafeNormal());
			int32 I[4];
			for (int32 k = 0; k < 4; ++k) I[k] = M.Add(FVector(P[k] * 100.0), N, Col, Uv[k], Surface);
			M.Quad(I[0], I[1], I[2], I[3], N);
		}
		void Tri(const FVector3d (&P)[3], const FVector2D (&Uv)[3]) const
		{
			const FVector N = FVector(FVector3d::CrossProduct(P[1] - P[0], P[2] - P[0]).GetSafeNormal());
			int32 I[3];
			for (int32 k = 0; k < 3; ++k) I[k] = M.Add(FVector(P[k] * 100.0), N, Col, Uv[k], Surface);
			M.Tri(I[0], I[1], I[2], N);
		}
		/**
		 * An upright face from A to B, seen from the side (B - A) x up; its foot at Za and Zb, HighM tall. Along: metres at A; Foot:
		 * the height at its foot. bStanding: the shader's courses, which lie level on a house's wall, stand upright (fence boards).
		 */
		void Face(const FVector2d& A, const FVector2d& B, double Za, double Zb, double HighM, double Along, double Foot, bool bStanding) const
		{
			const double Len = FVector2d::Distance(A, B);
			auto Uv = [&](double S, double H) { return bStanding ? FVector2D(Foot + H, Along + S) : FVector2D(Along + S, Foot + H); };
			Quad({ FVector3d(A.X, A.Y, Za), FVector3d(B.X, B.Y, Zb), FVector3d(B.X, B.Y, Zb + HighM), FVector3d(A.X, A.Y, Za + HighM) },
				{ Uv(0.0, 0.0), Uv(Len, 0.0), Uv(Len, HighM), Uv(0.0, HighM) });
		}
		/** A strip's top, WidM wide, along A-B. */
		void Top(const FVector2d& A, const FVector2d& B, double Za, double Zb, double WidM) const
		{
			const FVector2d D = (B - A).GetSafeNormal(), S = FVector2d(D.Y, -D.X) * (0.5 * WidM);
			const double Len = FVector2d::Distance(A, B);
			Quad({ FVector3d(A.X + S.X, A.Y + S.Y, Za), FVector3d(B.X + S.X, B.Y + S.Y, Zb), FVector3d(B.X - S.X, B.Y - S.Y, Zb), FVector3d(A.X - S.X, A.Y - S.Y, Za) },
				{ FVector2D(0, 0), FVector2D(Len, 0), FVector2D(Len, WidM), FVector2D(0, WidM) });
		}
		/** A box on the ground plan: C its middle, F its long way; four sides and a top. */
		void Box(const FVector2d& C, const FVector2d& F, double Len, double Wid, double Z0, double Z1) const
		{
			const FVector2d U = F * (0.5 * Len), V = FVector2d(-F.Y, F.X) * (0.5 * Wid);
			const FVector2d P[4] = { C - U - V, C + U - V, C + U + V, C - U + V };
			for (int32 k = 0; k < 4; ++k) Face(P[k], P[(k + 1) % 4], Z0, Z0, Z1 - Z0, 0.0, 0.0, false);
			Top(C - U, C + U, Z1, Z1, Wid);
		}
	};

	/** A flat, plain surface; Metres of height darken its foot as on a wall's trim. */
	FVector2D Plain(float Seed) { return FVector2D(Kind::Trim, Seed); }
	/** A wall's coursing (OsdsWallMaterial) with no window in it. */
	FVector2D Coursed(int32 Material, float Seed) { return FVector2D(Kind::Wall + OsdsWindowRole::Encode(0.0, false), OsdsWallMaterial::Pack(Material, Seed)); }
	/**
	 * The shader draws doors, meters and street dirt on a wall's first storeys. A fence's courses start this far up, on a whole
	 * number of block courses (0.2032 m) and near one of siding boards.
	 */
	constexpr double AboveStreetM = 197.0 * 0.2032;

	struct FFenceLook { Core::FenceStyle Style = Core::FenceStyle::Board; FLinearColor Col; int32 Material = OsdsWallMaterial::Siding; };

	/** One home's fence: its colour by the home's seed, a block wall's finish by the region (all estimates). */
	FFenceLook LookOf(const Core::Pack& Pack, int32 ClassAt, const Core::BuildingIn& Home, bool bDryland)
	{
		using Core::FenceStyle;
		const double U = Core::DrawAt(Home.Gx, Home.Gy, "home.fence_colour");
		FFenceLook L;
		L.Style = Core::StyleOf(Pack.Classes[static_cast<size_t>(ClassAt)].Id);
		if (L.Style == FenceStyle::Vinyl) L.Col = U < 0.8 ? Srgb(228, 227, 221) : Srgb(206, 196, 176); // white, else almond
		else if (L.Style == FenceStyle::Picket) L.Col = U < 0.8 ? Srgb(226, 224, 216) : Srgb(146, 130, 110); // painted white, else bare wood
		else if (L.Style == FenceStyle::Chain) L.Col = OsdsVenueMeshes::Rgb(134, 138, 140); // galvanised, as the track fences
		else if (L.Style == FenceStyle::Block)
		{
			L.Material = U < (bDryland ? 0.45 : 0.6) ? OsdsWallMaterial::Block : OsdsWallMaterial::Render;
			static const FLinearColor Sand[] = { Srgb(196, 170, 138), Srgb(186, 158, 128), Srgb(205, 186, 158), Srgb(176, 160, 142) };
			static const FLinearColor Grey[] = { Srgb(172, 168, 160), Srgb(186, 182, 172), Srgb(160, 158, 152), Srgb(198, 192, 180) };
			L.Col = (bDryland ? Sand : Grey)[FMath::Clamp(static_cast<int32>(U * 97.0) % 4, 0, 3)];
		}
		else
		{
			// Cedar and treated pine: new, stained, and silvered by the weather, which most are. Rails and wire posts weather alike.
			static const FLinearColor Boards[] = { Srgb(136, 124, 108), Srgb(126, 114, 100), Srgb(146, 112, 80), Srgb(118, 92, 68), Srgb(150, 138, 120) };
			L.Col = Boards[FMath::Clamp(static_cast<int32>(U * 5.0), 0, 4)];
		}
		return L;
	}

	/**
	 * One straight piece of fence, up to run_max_m long, its foot on the ground at both ends and a hand's width in it. Core::FenceTriangles
	 * says how many triangles each kind takes, so the tile's limit is known before anything is drawn: OSDS.Sense.LotLaws holds the two together.
	 */
	void DrawFence(FOsdsTileBuild& Build, FOsdsMeshData& Mesh, const Core::PanelOut& P, const FFenceLook& Look, bool bFirst, double PanelM)
	{
		using Core::FenceStyle;
		constexpr double SunkM = 0.12;
		const FVector2d A = From(P.A), B = From(P.B), D = (B - A).GetSafeNormal();
		const FVector2d Yard(-D.Y, D.X); // the home's side: a fence runs round its yard one way
		const double Len = FVector2d::Distance(A, B);
		const int32 Bays = Core::BaysOf(Len, Core::BayOf(Look.Style, PanelM));
		const int32 Posts = Bays + (P.bLast || P.bGate ? 1 : 0);
		const float Seed = static_cast<float>(P.Seed & 0xFFFFu) / 65536.f;
		FWriter W{ Mesh, Look.Col * (P.bGate ? 0.9f : 1.f) * (Look.Style == FenceStyle::Board ? 0.94f + 0.12f * Seed : 1.f) };
		W.Col.A = 1.f; // the shader reads a storey height there
		// A gate hangs clear of the ground and a little lower than the fence.
		const double Foot = P.bGate ? 0.05 : -SunkM, High = P.HeightM - (P.bGate ? 0.05 : 0.0) - Foot;
		auto ZAt = [&](double T) { return FMath::Lerp(P.Za, P.Zb, T); };
		// Two faces ThickM apart from Lift over the ground, Tall high, Off to the yard's side.
		auto Faces = [&](double ThickM, double Lift, double Tall, double Along, double FromFoot, bool bStanding, double Off = 0.0)
		{
			const FVector2d S = Yard * (0.5 * ThickM), O = Yard * Off;
			W.Face(A - S + O, B - S + O, P.Za + Lift, P.Zb + Lift, Tall, Along, FromFoot, bStanding);
			W.Face(B + S + O, A + S + O, P.Zb + Lift, P.Za + Lift, Tall, Along, FromFoot, bStanding);
		};
		auto EachPost = [&](auto&& Draw) { for (int32 k = 0; k < Posts; ++k) { const double T = static_cast<double>(k) / Bays; Draw(FMath::Lerp(A, B, T), ZAt(T)); } };
		// A post's faces across the fence: on the yard's side, and on the street's too.
		auto PostFaces = [&](double WideM, double DeepM, double OverM, bool bBoth, double Off = 0.0)
		{
			EachPost([&](const FVector2d& At, double Z)
			{
				const FVector2d H = D * (0.5 * WideM), S = Yard * (0.5 * DeepM), O = At + Yard * Off;
				W.Face(O + S + H, O + S - H, Z - SunkM, Z - SunkM, P.HeightM + OverM + SunkM, 0.0, 0.0, false);
				if (bBoth) W.Face(O - S - H, O - S + H, Z - SunkM, Z - SunkM, P.HeightM + OverM + SunkM, 0.0, 0.0, false);
			});
		};
		auto SquarePosts = [&](double WideM, double OverM)
		{
			EachPost([&](const FVector2d& At, double Z)
			{
				const FVector2d U = D * (0.5 * WideM), V = Yard * (0.5 * WideM);
				const FVector2d C[4] = { At - U - V, At + U - V, At + U + V, At - U + V };
				for (int32 k = 0; k < 4; ++k) W.Face(C[k], C[(k + 1) % 4], Z - SunkM, Z - SunkM, P.HeightM + OverM + SunkM, 0.0, 0.0, false);
			});
		};
		// What a car meets where Thin draws the mesh or the wires.
		auto SolidOnly = [&]()
		{
			if (!OsdsThin::IsOn()) { W.Surface = FVector2D(Kind::Metal, Seed); Faces(0.02, 0.45 * P.HeightM, 0.03, 0.0, 0.0, false); return; } // no Thin: a plain wire stands for it
			W.Surface = FVector2D(OsdsThin::SolidOnly, Seed);
			Faces(0.04, Foot, High, 0.0, 0.0, false);
		};
		switch (Look.Style)
		{
		case FenceStyle::Block:
		{
			if (P.bGate)
			{
				W.Col = Srgb(58, 50, 44);
				W.Surface = FVector2D(Kind::Metal, Seed);
				Faces(0.05, Foot, High, 0.0, 0.0, false);
				return;
			}
			constexpr double ThickM = 0.2; // an 8 in block
			W.Surface = Coursed(Look.Material, 0.5f);
			Faces(ThickM, Foot, High, P.RunM, AboveStreetM - SunkM, false);
			const FVector2d S = Yard * (0.5 * ThickM);
			if (bFirst) W.Face(A + S, A - S, P.Za + Foot, P.Za + Foot, High, 0.0, AboveStreetM, false);
			if (P.bLast) W.Face(B - S, B + S, P.Zb + Foot, P.Zb + Foot, High, 0.0, AboveStreetM, false);
			W.Surface = Plain(Seed);
			W.Top(A, B, P.Za + P.HeightM, P.Zb + P.HeightM, ThickM);
			return;
		}
		case FenceStyle::Vinyl:
			W.Surface = Plain(0.5f);
			Faces(0.045, Foot, High, 0.0, 0.0, false);
			W.Top(A, B, P.Za + Foot + High, P.Zb + Foot + High, 0.045);
			PostFaces(0.127, 0.07, 0.06, true); // a 5 in post and its cap
			return;
		case FenceStyle::Chain:
		{
			if (OsdsThin::IsOn()) OsdsThin::AddMesh(Build.Thin, FVector3d(A.X, A.Y, P.Za + 0.05), FVector3d(B.X, B.Y, P.Zb + 0.05), FVector3d(0.0, 0.0, P.HeightM - 0.05), 150.0, Look.Col);
			else { W.Surface = FVector2D(Kind::Metal, Seed); W.Face(A, B, P.Za + 0.1, P.Zb + 0.1, 0.02, 0.0, 0.0, false); }
			SolidOnly();
			W.Surface = FVector2D(Kind::Metal, Seed);
			Faces(0.042, P.HeightM - 0.042, 0.042, 0.0, 0.0, false); // a 1 5/8 in top rail
			PostFaces(0.06, 0.05, 0.02, true);                       // 2 3/8 in posts
			return;
		}
		case FenceStyle::Picket:
		{
			W.Surface = Plain(Seed);
			for (const double T : { 0.25, 0.75 }) Faces(0.04, T * P.HeightM, 0.08, 0.0, 0.0, false, 0.03);
			const int32 Pickets = FMath::FloorToInt(Len / Core::PicketPitchM + 0.5);
			for (int32 k = 0; k < Pickets; ++k)
			{
				const double T = (k + 0.5) / Pickets, Z = ZAt(T) + 0.05;
				const FVector2d C = FMath::Lerp(A, B, T) - Yard * 0.01, H = D * 0.07, S = Yard * 0.01;
				W.Face(C - S - H, C - S + H, Z, Z, P.HeightM - 0.05, 0.0, 0.0, false);
				W.Face(C + S + H, C + S - H, Z, Z, P.HeightM - 0.05, 0.0, 0.0, false);
			}
			PostFaces(0.09, 0.09, -0.02, false, 0.06);
			return;
		}
		case FenceStyle::Rail:
			W.Surface = Plain(Seed);
			for (const double T : { 0.25, 0.55, 0.85 })
			{
				Faces(0.07, T * P.HeightM, 0.12, 0.0, 0.0, false);
				W.Top(A, B, P.Za + T * P.HeightM + 0.12, P.Zb + T * P.HeightM + 0.12, 0.07);
			}
			SquarePosts(0.13, 0.0);
			return;
		case FenceStyle::Wire:
			for (const double T : { 0.35, 0.65, 0.95 })
			{
				if (OsdsThin::IsOn()) OsdsThin::AddWire(Build.Thin, FVector3d(A.X, A.Y, P.Za + T * P.HeightM), FVector3d(B.X, B.Y, P.Zb + T * P.HeightM), 0.004, OsdsVenueMeshes::Rgb(134, 138, 140));
				else { W.Surface = FVector2D(Kind::Metal, Seed); W.Face(A, B, P.Za + T * P.HeightM, P.Zb + T * P.HeightM, 0.01, 0.0, 0.0, false); }
			}
			SolidOnly();
			W.Surface = Plain(Seed);
			SquarePosts(0.1, 0.05);
			return;
		default:
		{
			W.Surface = Coursed(OsdsWallMaterial::Siding, 0.5f);
			Faces(0.03, Foot, High, AboveStreetM + P.RunM, 0.0, true);
			W.Surface = Plain(Seed);
			W.Top(A, B, P.Za + Foot + High, P.Zb + Foot + High, 0.09); // the cap rail over the boards
			PostFaces(0.09, 0.09, -0.02, false, 0.06);                 // 4 x 4 posts on the yard's side
		}
		}
	}

	/** A split system's outdoor unit: a grey box on a concrete pad, its fan on top (0.74 m square, 0.8 m tall; estimate). */
	void DrawCondenser(FOsdsMeshData& Mesh, const FVector2d& P, const FVector2d& Front, double Z, float Seed)
	{
		FWriter W{ Mesh, Srgb(158, 155, 148), Plain(Seed) };
		W.Box(P, Front, 0.92, 0.92, Z - 0.1, Z + 0.07);
		W.Col = Seed < 0.6f ? Srgb(164, 162, 154) : Srgb(120, 122, 122);
		W.Surface = FVector2D(Kind::Metal, Seed);
		W.Box(P, Front, 0.74, 0.74, Z + 0.07, Z + 0.87);
		W.Col = Srgb(34, 35, 36);
		constexpr int32 Sides = 8;
		const double Top = Z + 0.875;
		const int32 Hub = Mesh.Add(FVector(P.X * 100.0, P.Y * 100.0, Top * 100.0), FVector::UpVector, W.Col, FVector2D(0, 0), W.Surface);
		for (int32 s = 0; s < Sides; ++s)
		{
			const double T = UE_DOUBLE_TWO_PI * s / Sides;
			Mesh.Add(FVector((P.X + 0.3 * FMath::Cos(T)) * 100.0, (P.Y + 0.3 * FMath::Sin(T)) * 100.0, Top * 100.0), FVector::UpVector, W.Col, FVector2D(0, 0), W.Surface);
		}
		for (int32 s = 0; s < Sides; ++s) Mesh.Tri(Hub, Hub + 1 + s, Hub + 1 + (s + 1) % Sides, FVector::UpVector);
	}

	/** A garden shed of 2.4 x 2.9 m (8 x 10 ft nearly): four walls, a gable roof, a door in the gable that faces the house. */
	void DrawShed(FOsdsMeshData& Mesh, const FAsk& Ground, const FVector2d& P, const FVector2d& Front, float Seed)
	{
		constexpr double WideM = 2.4, DeepM = 2.9, WallM = 1.95, RiseM = 0.7, OverM = 0.12;
		const FVector2d U = Front * (0.5 * DeepM), V = FVector2d(-Front.Y, Front.X) * (0.5 * WideM);
		const FVector2d C[4] = { P + U - V, P + U + V, P - U + V, P - U - V }; // the front wall first
		double Low = 1e9, Floor = -1e9;
		for (const FVector2d& Q : C) { const double Z = Ground.GroundZ(To(Q)); Low = FMath::Min(Low, Z); Floor = FMath::Max(Floor, Z); }
		Low -= 0.1;
		const double Eave = Floor + WallM;
		static const FLinearColor Paints[] = { Srgb(196, 190, 176), Srgb(150, 146, 136), Srgb(142, 118, 92), Srgb(128, 60, 48), Srgb(120, 130, 122) };
		FWriter W{ Mesh, Paints[FMath::Clamp(static_cast<int32>(Seed * 5.f), 0, 4)], Coursed(OsdsWallMaterial::Siding, Seed) };
		for (int32 k = 0; k < 4; ++k) W.Face(C[k], C[(k + 1) % 4], Low, Low, Eave - Low, 0.0, AboveStreetM, true);
		for (int32 k = 0; k < 4; k += 2)
		{
			const FVector2d A = C[k], B = C[k + 1], M = (A + B) * 0.5;
			W.Tri({ FVector3d(A.X, A.Y, Eave), FVector3d(B.X, B.Y, Eave), FVector3d(M.X, M.Y, Eave + RiseM) },
				{ FVector2D(0.0, AboveStreetM), FVector2D(0.0, AboveStreetM + WideM), FVector2D(RiseM, AboveStreetM + 0.5 * WideM) });
		}
		// The roof: two slopes over the walls, asphalt shingle grey.
		W.Col = Srgb(78, 76, 74);
		W.Surface = Plain(Seed);
		const FVector2d F = Front * (0.5 * DeepM + OverM);
		const FVector2d S = FVector2d(-Front.Y, Front.X) * (0.5 * WideM + OverM);
		const double Drop = RiseM * OverM / (0.5 * WideM);
		for (const double Way : { -1.0, 1.0 })
		{
			const FVector2d E0 = P + F + S * Way, E1 = P - F + S * Way, R0 = P + F, R1 = P - F;
			const FVector3d Q[4] = { FVector3d(E0.X, E0.Y, Eave - Drop), FVector3d(E1.X, E1.Y, Eave - Drop), FVector3d(R1.X, R1.Y, Eave + RiseM), FVector3d(R0.X, R0.Y, Eave + RiseM) };
			const FVector2D Uv[4] = { FVector2D(0, 1), FVector2D(DeepM, 1), FVector2D(DeepM, 2.4), FVector2D(0, 2.4) };
			// The outside is up on both slopes.
			if (Way > 0.0) W.Quad(Q, Uv);
			else W.Quad({ Q[1], Q[0], Q[3], Q[2] }, { Uv[1], Uv[0], Uv[3], Uv[2] });
		}
		// The door, a hand proud of the wall.
		W.Col = Srgb(218, 214, 204);
		const FVector2d DoorAt = P + Front * (0.5 * DeepM + 0.02), Dv = FVector2d(-Front.Y, Front.X) * 0.6;
		W.Face(DoorAt - Dv, DoorAt + Dv, Floor + 0.05, Floor + 0.05, 1.8, 0.0, 0.0, false);
	}
}

TUniquePtr<OsdsLots::FPlan> OsdsLots::Plan(const OsdsTileDetail::FContext& X, const FOsdsFactSet& Place)
{
	const int32 Bits = OsdsSense::Bits();
	if (!(Bits & OsdsSense::Lots) || X.B.HomeBuildings.IsEmpty() || X.B.Venue.IsValid()) return nullptr;
	// Miami Beach's deco streets and a city's dense core have no back lawns to fence.
	if (Place.Has(FName(TEXT("district:dense_core"))) || Place.Has(FName(TEXT("recipe:deco"))) || OsdsTileDetail::StyleForPlace(X.LatDeg, X.LonDeg) == OsdsTileDetail::EBuildingStyle::MiamiBeachDeco) return nullptr;
	for (const FOsdsRibbon& R : X.B.Roads.Ribbons) if (R.bTrack || R.bPit) return nullptr;
	const double Started = FPlatformTime::Seconds();
	const Core::Pack& Pack = *OsdsSense::Book();
	TUniquePtr<FPlan> Out = MakeUnique<FPlan>();
	Core::TileIn& In = Out->In;
	Out->Bits = Bits;
	OsdsSense::BuildingsFrom(X.Data, X.Side, In);
	OsdsSense::FactsFrom(Place, In.Place);
	// The state's own shares go before the place graph's rough region boxes.
	if (const std::string Area = Core::AreaFact(TCHAR_TO_UTF8(*OsdsWallMix::AreaAt(X.LatDeg, X.LonDeg)), X.LatDeg, X.LonDeg); !Area.empty()) In.Place.Add(Area, 1.0);
	for (const int32 b : X.B.HomeBuildings) if (X.Data.Buildings.IsValidIndex(b)) In.Buildings[static_cast<size_t>(b)].bHome = true;
	// A roof over open ground is no building (FStandingWalls has the same rule); a shelter's outline stands as its own piece.
	for (const int32 b : X.B.CanopyBuildings) if (X.Data.Buildings.IsValidIndex(b)) In.Buildings[static_cast<size_t>(b)].bHome = false;
	for (const FOsdsOpenOutline& D : X.B.Drives)
	{
		In.Drives.push_back({ To(D.C), To(D.Along), D.LengthM, D.WidthM });
		if (!X.Data.Buildings.IsValidIndex(D.Building)) continue;
		In.Buildings[static_cast<size_t>(D.Building)].bDrive = true;
		In.Buildings[static_cast<size_t>(D.Building)].DriveC = To(D.C);
	}
	RoadsOf(X.B.Roads, In.Roads);
	auto Ring = [&X](const TArray<FVector2d>& Unit)
	{
		std::vector<Core::Vec> R;
		R.reserve(static_cast<size_t>(Unit.Num()));
		for (const FVector2d& P : Unit) R.push_back(To(P * X.Side));
		return R;
	};
	// Every shore, an island's too: the cover map (FAsk::Dry) says which side of it is wet.
	for (const FOsdsLandPolygon& L : X.Data.Land)
	{
		if (L.Layer != TEXT("water") || L.Tags.Contains(TEXT("tunnel"))) continue;
		for (const TArray<FVector2d>& R : L.Rings) if (R.Num() >= 3) In.Shores.push_back(Ring(R));
	}
	for (const TArray<FVector2d>& R : X.B.ParkingRings) if (R.Num() >= 3) In.Taken.push_back(Ring(R));
	// Mapped fences, walls and hedges first: a lot ends at one that runs its way.
	FOsdsRoadside Roadside;
	if (OsdsRoadsideData::ForTile(X.Data.Id, Roadside))
	{
		for (const FOsdsRoadsideWay& W : Roadside.Barriers)
		{
			if (W.Kind != TEXT("wall") && W.Kind != TEXT("fence") && W.Kind != TEXT("hedge") && W.Kind != TEXT("retaining_wall")) continue;
			std::vector<Core::Vec> Line;
			for (const FVector2d& Q : W.LonLat) Line.push_back(To((OsdsGeo::LonLatToTile(Q.X, Q.Y) - FVector2d(X.Data.Id.X, X.Data.Id.Y)) * X.Side));
			if (Line.size() > 1) In.Lines.push_back(std::move(Line));
		}
	}
	Core::MakeLots(Pack, In, Out->Lots);
	if (Bits & OsdsSense::Things)
	{
		auto Own = [&Out](const std::string& Draw) { if (Draw.rfind("model:", 0) == 0) Out->BackKinds.Add(FString(UTF8_TO_TCHAR(Draw.c_str() + 6))); };
		for (const Core::MemberRow& M : Pack.Members) Own(M.Draw);
		for (const Core::Lot& L : Out->Lots) if (L.bBack && !L.bLost) Out->WithBackyard.Add(L.Row);
	}
	Out->PlanMs = (FPlatformTime::Seconds() - Started) * 1000.0;
	return Out;
}

void OsdsLots::Build(const OsdsTileDetail::FContext& X, FPlan& Plan, const TMap<int32, int32>& InFront, FStats* OutStats)
{
	const double Started = FPlatformTime::Seconds();
	const Core::Pack& Pack = *OsdsSense::Book();
	Core::TileIn& In = Plan.In;
	for (const TPair<int32, int32>& F : InFront) if (X.Data.Buildings.IsValidIndex(F.Key)) In.Buildings[static_cast<size_t>(F.Key)].ThingsInFront = F.Value;

	// What stands already: the map's pieces and ours, the front yards' things, lamps, palms, doors.
	for (const FOsdsStreetPiece& Q : X.B.StreetPieces) if (Q.Kind != TEXT("driveway")) In.Standing.push_back({ To(Q.P), Q.RadiusM });
	const TArray<FOsdsCarlaEntry>& Catalog = OsdsCarlaCatalog::Entries();
	for (const FOsdsPropInstance& I : X.B.PropInstances)
	{
		if (!Catalog.IsValidIndex(I.Entry) || !Catalog[I.Entry].bFurniture) continue; // verge grass gives way to a fence
		const double RadiusM = Catalog[I.Entry].Kind.Contains(TEXT("car")) ? 2.4 : 0.6; // a covered car; the rest is chair to table size (estimates)
		In.Standing.push_back({ { I.LocationCm.X * 0.01, I.LocationCm.Y * 0.01 }, RadiusM });
	}
	for (const FVector& L : X.B.LampBasesCm) In.Standing.push_back({ { L.X * 0.01, L.Y * 0.01 }, 0.35 });
	for (const FOsdsPalmInstance& P : X.B.PalmInstances) In.Standing.push_back({ { P.LocationCm.X * 0.01, P.LocationCm.Y * 0.01 }, 0.4 });
	for (const FVector2d& D : X.B.DoorsM) In.Doors.push_back(To(D));
	const FAsk Ask(X);
	Core::Result R;
	Core::Solve(Pack, In, Plan.Lots, Ask, R, Core::DoFences | (Plan.Bits & OsdsSense::Things ? Core::DoThings : 0u));

	FOsdsMeshData& Mesh = X.B.Layer(EOsdsTileLayer::Props);
	const bool bDryland = [&In]() { for (const char* A : { "area:AZ", "area:NV", "area:NM", "area:TXW", "area:C1S", "area:C2S", "area:UT" }) if (In.Place.Sure(A) >= 0.5) return true; return false; }();
	const int32 Verts0 = Mesh.Positions.Num() + X.B.Thin.Positions.Num(), Tris0 = (Mesh.Indices.Num() + X.B.Thin.Indices.Num()) / 3;
	for (size_t i = 0; i < R.Panels.size(); ++i)
	{
		const Core::PanelOut& P = R.Panels[i];
		const bool bFirst = i == 0 || R.Panels[i - 1].bLast || R.Panels[i - 1].Row != P.Row;
		DrawFence(X.B, Mesh, P, LookOf(Pack, P.ClassAt, In.Buildings[static_cast<size_t>(P.Row)], bDryland), bFirst, Pack.Of(Core::Law::Panel));
		X.B.GuessedFences.Emplace(From(P.A), From(P.B));
		// What comes later (signs, poles, trees behind the kerb) keeps clear of the fence near a road; deep in the yards nothing comes.
		const double Len = Core::Length(P.B - P.A);
		const int32 Steps = FMath::Max(1, FMath::CeilToInt(Len / Pack.Of(Core::Law::Panel)));
		for (int32 k = 0; k < Steps; ++k)
		{
			const Core::Vec Mid = P.A + (P.B - P.A) * ((k + 0.5) / Steps);
			bool bNearRoad = false;
			for (size_t r = 0; r < In.Roads.size() && !bNearRoad; ++r) bNearRoad = Core::PointToSegment(Mid, In.Roads[r].A, In.Roads[r].B) < Core::Most(In.Roads[r].HalfLeft, In.Roads[r].HalfRight) + 6.0;
			if (bNearRoad) X.B.StreetPieces.Add({ From(Mid), 0.5 * Len / Steps, TEXT("fence"), false, true });
		}
	}
	const int32 FenceTris = (Mesh.Indices.Num() + X.B.Thin.Indices.Num()) / 3 - Tris0, FenceVerts = Mesh.Positions.Num() + X.B.Thin.Positions.Num() - Verts0;
	for (const Core::ThingOut& T : R.Things)
	{
		const FVector2d P = From(T.P), Front = From(T.Front);
		const float Seed = static_cast<float>(T.Seed & 0xFFFFu) / 65536.f;
		FString Name(UTF8_TO_TCHAR(T.Draw.c_str()));
		Name.RemoveFromStart(TEXT("code:"));
		if (T.Draw == "code:condenser") DrawCondenser(Mesh, P, Front, T.Z, Seed);
		else if (T.Draw == "code:shed") DrawShed(Mesh, Ask, P, Front, Seed);
		else
		{
			Name.RemoveFromStart(TEXT("model:"));
			if (!OsdsStreetFurniture::StandModel(X, Name, P, Front, T.Z, T.Seed)) continue;
		}
		X.B.StreetPieces.Add({ P, T.RadiusM, FName(*Name), false, true });
	}

	FStats S;
	S.Homes = X.B.HomeBuildings.Num(); S.Lots = static_cast<int32>(Plan.Lots.size()); S.Fenced = R.Fenced; S.Lost = R.Lost; S.Pieces = static_cast<int32>(R.Panels.size());
	S.Bays = R.Bays; S.Triangles = FenceTris; S.Vertices = FenceVerts; S.Dropped = R.Dropped;
	S.Things = static_cast<int32>(R.Things.size()); S.Scenes = R.Scenes; S.Asked = R.Asked;
	S.Ms = Plan.PlanMs + (FPlatformTime::Seconds() - Started) * 1000.0;
	FString Refused;
	for (int32 i = 0; i < static_cast<int32>(Core::No::Count); ++i) if (R.Refused[i]) Refused += FString::Printf(TEXT(", %s %d"), UTF8_TO_TCHAR(Core::NoName(i)), R.Refused[i]);
	UE_LOG(LogTemp, Display, TEXT("OSDS tile %s: world sense: %d homes, %d lots, %d fenced (%d left out for the triangle limit), %d lost at the edge, %d fence pieces of %d panels (%d triangles, %d vertices), %d things, %d scenes; refused%s; %d ground questions, %.1f ms"),
		*OsdsTileName(X.Data.Id), S.Homes, S.Lots, S.Fenced, S.Dropped, S.Lost, S.Pieces, S.Bays, S.Triangles, S.Vertices, S.Things, S.Scenes, Refused.IsEmpty() ? TEXT(" none") : *Refused, S.Asked, S.Ms);
	if (OsdsSense::WhyOn() && !Plan.Lots.empty())
	{
		const Core::Lot* Near = nullptr;
		double Best = 1e18;
		for (const Core::Lot& L : Plan.Lots) { const double D = Core::Length(In.Buildings[static_cast<size_t>(L.Row)].C); if (D < Best) { Best = D; Near = &L; } }
		const Core::Vec C = In.Buildings[static_cast<size_t>(Near->Row)].C;
		FString Kind_ = TEXT("none");
		for (const Core::HomeOut& H : R.Homes) if (H.Row == Near->Row && !H.Kind.empty()) Kind_ = FString::Printf(TEXT("%s, %s"), UTF8_TO_TCHAR(H.Kind.c_str()), H.bFenced ? TEXT("standing") : TEXT("not standing"));
		UE_LOG(LogTemp, Display, TEXT("World sense, why: building %d at (%.1f, %.1f) m: a lot of %.1f x %.1f m (a guess)%s; fence: %s"), Near->Row, C.X, C.Y, Near->Right - Near->Left, Near->End - Near->Front, Near->bLost ? TEXT(", off the tile") : TEXT(""), *Kind_);
		for (const Core::ThingOut& T : R.Things) if (T.Row == Near->Row) UE_LOG(LogTemp, Display, TEXT("World sense, why:   %s at (%.1f, %.1f) m: %s"), UTF8_TO_TCHAR(T.Draw.c_str()), T.P.X, T.P.Y, UTF8_TO_TCHAR(T.Why.c_str()));
	}
	if (OutStats) *OutStats = S;
}

namespace { constexpr double TrunkCellM = 8.0; }

OsdsLots::FTrunkRoom::FTrunkRoom(const FOsdsTileBuild& InBuild) : Build(InBuild)
{
	constexpr double RoomM = 0.35; // a trunk and a hand (estimate)
	for (const FOsdsStreetPiece& Q : Build.StreetPieces) if (Q.bGuessed && Q.Kind != TEXT("fence")) Items.Add({ Q.P, Q.P, Q.RadiusM + RoomM });
	for (const TPair<FVector2d, FVector2d>& F : Build.GuessedFences) Items.Add({ F.Key, F.Value, RoomM });
	for (int32 i = 0; i < Items.Num(); ++i)
	{
		const FItem& I = Items[i];
		const FVector2d Lo = FVector2d::Min(I.A, I.B) - FVector2d(I.RadiusM), Hi = FVector2d::Max(I.A, I.B) + FVector2d(I.RadiusM);
		for (int32 x = FMath::FloorToInt32(Lo.X / TrunkCellM); x <= FMath::FloorToInt32(Hi.X / TrunkCellM); ++x)
		for (int32 y = FMath::FloorToInt32(Lo.Y / TrunkCellM); y <= FMath::FloorToInt32(Hi.Y / TrunkCellM); ++y) Cells.Add(FIntPoint(x, y), i);
	}
}

int32 OsdsLots::FTrunkRoom::Clear(FVector2d& Trunk) const
{
	if (Items.IsEmpty()) return 0;
	auto Free = [this](const FVector2d& P)
	{
		for (auto It = Cells.CreateConstKeyIterator(FIntPoint(FMath::FloorToInt32(P.X / TrunkCellM), FMath::FloorToInt32(P.Y / TrunkCellM))); It; ++It)
		{
			const FItem& I = Items[It.Value()];
			if (Core::PointToSegment(To(P), To(I.A), To(I.B)) < I.RadiusM) return false;
		}
		return true;
	};
	if (Free(Trunk)) return 0;
	for (int32 k = 1; k <= 4; ++k) for (int32 a = 0; a < 8; ++a)
	{
		const double T = UE_DOUBLE_TWO_PI * a / 8.0;
		const FVector2d P = Trunk + FVector2d(FMath::Cos(T), FMath::Sin(T)) * (k * 0.4);
		if (!Free(P) || !Build.Roads.CanStandAt(P, 1.0)) continue;
		Trunk = P;
		return 1;
	}
	return -1;
}
