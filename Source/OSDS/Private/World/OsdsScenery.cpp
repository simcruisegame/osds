// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsScenery.h"
#include "World/OsdsAssetDressing.h"
#include "World/OsdsCellContext.h"

#include "HAL/IConsoleManager.h"
#include "OsdsThin.h"
#include "OsdsTileDetail.h"
#include "OsdsTrackVenue.h"
#include "World/OsdsGeo.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTracks.h"

static TAutoConsoleVariable<int32> CVarScenery(
	TEXT("osds.World.Scenery"), 1,
	TEXT("Utility poles and wires, grandstands, crowds and floodlight masts in new tiles: 0 off, 1 on."), ECVF_Default);

namespace
{
	namespace Kind = OsdsSurfaceKind;

	uint32 Mix(uint32 A, uint32 B) { return HashCombineFast(A * 0x9E3779B1u, B * 0x85EBCA6Bu + 0x27D4EB2Fu); }
	double Unit(uint32 H) { H ^= H >> 15; H *= 0x2C1B3C6Du; H ^= H >> 12; H *= 0x297A2D39u; H ^= H >> 15; return H / 4294967296.0; }
	FLinearColor Rgb(uint8 R, uint8 G, uint8 B) { return FLinearColor::FromSRGBColor(FColor(R, G, B)); }
	FVector3d At(const FVector2d& P, double Z) { return FVector3d(P.X, P.Y, Z); }

	/** Quads with the texture coordinates the building material reads (metres in, centimetres out). */
	struct FWriter
	{
		FOsdsMeshData& M;
		float Seed = 0.f;
		void Quad(const FVector3d& A, const FVector3d& B, const FVector3d& C, const FVector3d& D, const FVector& N, const FLinearColor& Colour, float K, double Above = 2.0) const
		{
			const FVector3d P[4] = { A, B, C, D };
			const double Len = FVector3d::Dist(A, B), High = FVector3d::Dist(A, D);
			const FVector2D UV[4] = { FVector2D(0.0, Above), FVector2D(Len, Above), FVector2D(Len, Above + High), FVector2D(0.0, Above + High) };
			while (M.UV2.Num() < M.Positions.Num()) M.UV2.Add(FVector2D(FOsdsMeshData::AcrossOffRoad, 0.0));
			int32 I[4];
			for (int32 k = 0; k < 4; ++k)
			{
				I[k] = M.Add(FVector(P[k] * 100.0), N, Colour, UV[k], FVector2D(K, Seed));
				M.UV2.Add(FVector2D(FOsdsMeshData::AcrossOffRoad, 0.0));
			}
			M.Quad(I[0], I[1], I[2], I[3], N);
		}
		/** A tube of Sides faces from A (radius Ra) to B (radius Rb). */
		void Tube(const FVector3d& A, const FVector3d& B, double Ra, double Rb, int32 Sides, const FLinearColor& Colour, float K) const
		{
			const FVector3d Axis = (B - A).GetSafeNormal();
			const FVector3d U = FVector3d::CrossProduct(Axis, FMath::Abs(Axis.Z) > 0.9 ? FVector3d(1, 0, 0) : FVector3d(0, 0, 1)).GetSafeNormal();
			const FVector3d V = FVector3d::CrossProduct(Axis, U);
			for (int32 s = 0; s < Sides; ++s)
			{
				const double T0 = UE_DOUBLE_TWO_PI * s / Sides, T1 = UE_DOUBLE_TWO_PI * (s + 1) / Sides;
				const FVector3d D0 = U * FMath::Cos(T0) + V * FMath::Sin(T0), D1 = U * FMath::Cos(T1) + V * FMath::Sin(T1);
				Quad(A + D0 * Ra, A + D1 * Ra, B + D1 * Rb, B + D0 * Rb, FVector((D0 + D1).GetSafeNormal()), Colour, K);
			}
		}
		/** A box on the line A-B (centres of its ends), Half wide to each side, from Z0 to Z1 above both ends' heights. */
		void Beam(const FVector3d& A, const FVector3d& B, double Half, double High, const FLinearColor& Colour, float K) const
		{
			const FVector2d T = FVector2d(B.X - A.X, B.Y - A.Y).GetSafeNormal();
			const FVector3d R(-T.Y * Half, T.X * Half, 0.0), H(0.0, 0.0, High), L(T.X, T.Y, 0.0);
			Quad(A + R, B + R, B + R + H, A + R + H, FVector(R.GetSafeNormal()), Colour, K);
			Quad(B - R, A - R, A - R + H, B - R + H, FVector(-R.GetSafeNormal()), Colour, K);
			Quad(A - R + H, A + R + H, B + R + H, B - R + H, FVector::UpVector, Colour, K);
			Quad(A - R, A + R, B + R, B - R, -FVector::UpVector, Colour, K);
			Quad(A - R, A + R, A + R + H, A - R + H, FVector(-L), Colour, K);
			Quad(B - R, B + R, B + R + H, B - R + H, FVector(L), Colour, K);
		}
		/** One straight piece of wire: into Thin (it fades where it is thinner than a pixel), else a thin upright band seen from both sides. */
		void Piece(FOsdsMeshData* Thin, const FVector3d& A, const FVector3d& B, double ThickM, const FVector& N, const FLinearColor& Colour) const
		{
			const FVector3d H(0.0, 0.0, ThickM);
			if (Thin)
			{
				OsdsThin::AddWire(*Thin, A + 0.5 * H, B + 0.5 * H, ThickM, Colour);
				return;
			}
			Quad(A, B, B + H, A + H, N, Colour, Kind::Trim);
			Quad(B, A, A + H, B + H, -N, Colour, Kind::Trim);
		}
		/** A hanging wire, Segs straight pieces. */
		void Wire(FOsdsMeshData* Thin, const FVector3d& A, const FVector3d& B, double ThickM, int32 Segs, const FLinearColor& Colour) const
		{
			const FVector2d T = FVector2d(B.X - A.X, B.Y - A.Y).GetSafeNormal();
			const FVector N(-T.Y, T.X, 0.0);
			const double Span = FVector2d(B.X - A.X, B.Y - A.Y).Size();
			FVector3d Last = A;
			for (int32 s = 1; s <= Segs; ++s)
			{
				const double S = static_cast<double>(s) / Segs;
				FVector3d Next = FMath::Lerp(A, B, S);
				Next.Z -= OsdsScenery::SagM(Span, S);
				Piece(Thin, Last, Next, ThickM, N, Colour);
				Last = Next;
			}
		}
	};

	double GroundAt(const OsdsTileDetail::FContext& X, const FVector2d& P)
	{
		const FVector2d In(FMath::Clamp(P.X, 0.0, X.Side), FMath::Clamp(P.Y, 0.0, X.Side));
		return X.B.TerrainN > 0 ? X.B.TerrainHeightAt(In) : X.Data.HeightAtUnit(In / X.Side);
	}

	/** Streets of tall blocks have their lines in the ground (estimate: a tenth of the buildings over 18 m). */
	bool IsUrbanCore(const FOsdsTileData& Data)
	{
		int32 Tall = 0, All = 0;
		for (const FOsdsBuildingRow& Row : Data.Buildings) { ++All; Tall += Row.HeightM > 18.0; }
		return All >= 10 && Tall * 10 >= All;
	}

	/** The outlines of a tile, to ask how much of the ground round a point is built on. */
	struct FBuiltGround
	{
		TArray<TPair<FVector2d, double>> Outlines; // middle, tile m, and area, m2
		double SideM = 0.0;
		FBuiltGround(const FOsdsTileData& Data, double InSideM) : SideM(InSideM)
		{
			for (const FOsdsBuildingRow& Row : Data.Buildings)
			{
				if (Row.Ring.Num() < 3) continue;
				FVector2d Sum = FVector2d::ZeroVector;
				double Twice = 0.0;
				for (int32 k = 0; k < Row.Ring.Num(); ++k)
				{
					Sum += Row.Ring[k];
					Twice += FVector2d::CrossProduct(Row.Ring[k], Row.Ring[(k + 1) % Row.Ring.Num()]);
				}
				Outlines.Emplace(Sum / Row.Ring.Num() * SideM, 0.5 * FMath::Abs(Twice) * SideM * SideM);
			}
		}
		/** 0..1, of the part of a 200 m square that lies in the tile. */
		double ShareAt(const FVector2d& P) const
		{
			constexpr double HalfM = 100.0;
			double Built = 0.0;
			for (const TPair<FVector2d, double>& O : Outlines) if (FMath::Abs(O.Key.X - P.X) < HalfM && FMath::Abs(O.Key.Y - P.Y) < HalfM) Built += O.Value;
			const double W = FMath::Min(P.X + HalfM, SideM) - FMath::Max(P.X - HalfM, 0.0), D = FMath::Min(P.Y + HalfM, SideM) - FMath::Max(P.Y - HalfM, 0.0);
			return Built / FMath::Max(W * D, 1.0);
		}
	};

	struct FUtilityPole
	{
		FVector2d P = FVector2d::ZeroVector;
		FVector2d Along = FVector2d::ZeroVector; // unit, in the road's station direction
		double Foot = 0.0;
		double Top = 0.0;
		double S = 0.0;
		bool bThreePhase = false;
	};

	// A 40 ft pole, 6 ft in the ground: 10.4 m of it shows (the usual distribution pole in the US).
	constexpr double PoleM = 10.4;
	constexpr double ArmHalfM = 1.2; // an 8 ft crossarm

	/** Where the wires hang on a pole: the phases, the neutral and the thicker telephone and TV cables. */
	void Hang(const FUtilityPole& A, TArray<FVector3d, TInlineAllocator<6>>& Out)
	{
		const FVector2d R(-A.Along.Y, A.Along.X);
		Out.Reset();
		if (A.bThreePhase)
		{
			for (const double Off : { -ArmHalfM + 0.1, 0.35, ArmHalfM - 0.1 }) Out.Add(At(A.P + R * Off, A.Top - 0.28));
		}
		else Out.Add(At(A.P, A.Top + 0.12));
		Out.Add(At(A.P + R * 0.16, A.Top - 2.0));  // neutral
		Out.Add(At(A.P + R * 0.17, A.Top - 3.6));  // TV cable
		Out.Add(At(A.P + R * 0.17, A.Top - 4.1));  // telephone
	}

	void BuildLines(const OsdsTileDetail::FContext& X, OsdsScenery::FCounts& Out)
	{
		FOsdsTileBuild& B = X.B;
		const FOsdsRoadNetwork& Roads = B.Roads;
		if (OsdsTileDetail::StyleForPlace(X.LatDeg, X.LonDeg) == OsdsTileDetail::EBuildingStyle::MiamiBeachDeco) return;
		const TSharedRef<const OsdsTileDetail::FGroundPlan> Plan = OsdsTileDetail::GroundPlan(X);
		const bool bCore = IsUrbanCore(X.Data);
		// A town all round and hardly a roof beside the road: a park or a waterfront. Its kerbs do not tell (they come from the
		// mapped walks). Beside Grant Park's drives in Chicago under 2.5 % of the ground is built on, beside the Loop's streets over 12 %.
		constexpr double ParkBuiltShare = 0.03; // (estimate, between the two)
		const bool bUrbanArea = !bCore && OsdsTileData::InUrbanArea(X.Data);
		const FBuiltGround Built(X.Data, X.Side);
		FWriter Solid{ B.Layer(EOsdsTileLayer::Props) };
		FWriter Seen{ B.Layer(EOsdsTileLayer::Scenery) };
		FOsdsMeshData* Thin = OsdsThin::IsOn() ? &B.Thin : nullptr;
		TArray<FVector2d> Stand;
		TArray<FVector3d, TInlineAllocator<6>> Ha, Hb;
		for (int32 r = 0; r < Roads.Ribbons.Num(); ++r)
		{
			const FOsdsRibbon& Ribbon = Roads.Ribbons[r];
			if (Ribbon.bService || Ribbon.bTrack || Ribbon.bPit || Ribbon.St.Num() < 2) continue;
			const uint32 Key = GetTypeHash(Ribbon.Name.IsEmpty() ? Ribbon.Ref + Ribbon.Class : Ribbon.Name);
			const FVector2d T0 = Ribbon.St[0].T;
			const double Canon = (T0.X > 1e-6 || (FMath::Abs(T0.X) <= 1e-6 && T0.Y > 0.0)) ? 1.0 : -1.0;
			// The side the one-sided street lights do not take, the same in both tiles of a seam.
			const int32 SideIndex = Canon > 0.0 ? 0 : 1;
			const double Sgn = SideIndex == 0 ? -1.0 : 1.0;
			const FOsdsRibbonSide& Side = Ribbon.Sides[SideIndex];
			const FVector2d World0(static_cast<double>(X.Data.Id.X) * X.Side + Ribbon.St[0].C.X, static_cast<double>(X.Data.Id.Y) * X.Side + Ribbon.St[0].C.Y);
			const double Anchor = FVector2d::DotProduct(World0, T0) * Canon;

			OsdsScenery::FLineInput In;
			In.Class = Ribbon.Class;
			In.bUrbanCore = bCore;
			In.Roll = Unit(Key);
			TArray<FUtilityPole> Line;
			double Spacing = 0.0;
			for (int32 i = 0; i + 1 < Ribbon.St.Num(); ++i)
			{
				const FOsdsRibbonStation& A = Ribbon.St[i];
				const FOsdsRibbonStation& Bs = Ribbon.St[i + 1];
				In.WidthM = 2.0 * A.HalfW;
				In.bBuiltUp = false;
				for (const FOsdsRibbonSide& Sd : Ribbon.Sides) In.bBuiltUp |= Sd.Edge.IsValidIndex(i) && Sd.Edge[i] != EOsdsRoadEdge::Rural;
				In.bParkInTown = bUrbanArea && Built.ShareAt(0.5 * (A.C + Bs.C)) < ParkBuiltShare;
				Spacing = OsdsScenery::PoleSpacingM(In);
				if (Spacing <= 0.0 || A.bBridge || Bs.bBridge) continue;
				const double U0 = Anchor + Canon * (A.S - Ribbon.St[0].S), U1 = Anchor + Canon * (Bs.S - Ribbon.St[0].S);
				const double Lo = FMath::Min(U0, U1), Hi = FMath::Max(U0, U1);
				if (Hi - Lo < 1e-6) continue;
				for (double Mark = FMath::CeilToDouble(Lo / Spacing) * Spacing; Mark < Hi; Mark += Spacing)
				{
					const double T = (Mark - U0) / (U1 - U0);
					const EOsdsRoadEdge Edge = Side.Edge.IsValidIndex(i) ? Side.Edge[i] : EOsdsRoadEdge::Rural;
					const double Behind = Edge == EOsdsRoadEdge::Rural ? 3.6 : Edge == EOsdsRoadEdge::Town ? 1.6 : 1.1;
					const FVector2d Rn = FMath::Lerp(A.R, Bs.R, T).GetSafeNormal() * Sgn;
					const double HalfW = FMath::Lerp(A.HalfW, Bs.HalfW, T);
					FUtilityPole Pole;
					Pole.P = FMath::Lerp(A.C, Bs.C, T) + Rn * (HalfW + Behind);
					Pole.Along = FMath::Lerp(A.T, Bs.T, T).GetSafeNormal();
					if (Pole.P.X < 0.0 || Pole.P.Y < 0.0 || Pole.P.X > X.Side || Pole.P.Y > X.Side) continue;
					if (!Plan->MayStand(Pole.P)) continue;
					const double Road = FMath::Lerp(A.Height(HalfW * Sgn), Bs.Height(HalfW * Sgn), T);
					Pole.Foot = GroundAt(X, Pole.P);
					// A cutting or a drop beside the road: no pole there (estimate: 2.5 m).
					if (FMath::Abs(Pole.Foot - Road) > 2.5) continue;
					const double Lamp2 = FMath::Square(1.5 * 100.0);
					if (B.LampBasesCm.ContainsByPredicate([&](const FVector& L) { return FVector2D::DistSquared(FVector2D(L.X, L.Y), FVector2D(Pole.P * 100.0)) < Lamp2; })) continue;
					if (Stand.ContainsByPredicate([&](const FVector2d& Q) { return FVector2d::DistSquared(Q, Pole.P) < 144.0; })) continue;
					const uint32 H = Mix(Key, static_cast<uint32>(FMath::RoundToInt64(Mark / Spacing)));
					Pole.Top = Pole.Foot + PoleM * FMath::Lerp(0.94, 1.06, Unit(H));
					Pole.S = FMath::Lerp(A.S, Bs.S, T);
					Pole.bThreePhase = Ribbon.bMajor || Unit(Mix(Key, 7u)) < 0.35;

					// The pole: weathered brown to silver grey wood, never quite upright.
					Solid.Seed = Seen.Seed = static_cast<float>(Unit(Mix(H, 1u)));
					const FLinearColor Wood = FMath::Lerp(Rgb(84, 64, 47), Rgb(128, 118, 106), static_cast<float>(Unit(Mix(H, 2u))));
					const FVector2d R(-Pole.Along.Y, Pole.Along.X);
					const FVector2d Lean = R * (Unit(Mix(H, 3u)) - 0.5) * 0.22 + Pole.Along * (Unit(Mix(H, 4u)) - 0.5) * 0.16;
					Solid.Tube(At(Pole.P - Lean, Pole.Foot - 0.3), At(Pole.P, Pole.Top), 0.16, 0.105, 7, Wood, Kind::Trim);
					const FLinearColor Steel = Rgb(122, 126, 128), Porcelain = Rgb(96, 88, 82);
					if (Pole.bThreePhase)
					{
						Seen.Beam(At(Pole.P - R * ArmHalfM, Pole.Top - 0.55), At(Pole.P + R * ArmHalfM, Pole.Top - 0.55), 0.055, 0.12, Wood * 0.85f, Kind::Trim);
						Ha.Reset(); Hang(Pole, Ha);
						for (int32 k = 0; k < 3; ++k) Seen.Tube(Ha[k] - FVector3d(0, 0, 0.17), Ha[k], 0.05, 0.035, 5, Porcelain, Kind::Trim);
					}
					else Seen.Tube(At(Pole.P, Pole.Top), At(Pole.P, Pole.Top + 0.13), 0.05, 0.035, 5, Porcelain, Kind::Trim);
					// A transformer can where houses and shops take their power.
					if (In.bBuiltUp ? Unit(Mix(H, 5u)) < 0.34 : Unit(Mix(H, 5u)) < 0.08)
					{
						const FVector2d C = Pole.P - R * 0.48;
						Seen.Tube(At(C, Pole.Top - 2.25), At(C, Pole.Top - 1.15), 0.28, 0.28, 9, Steel, Kind::Trim);
						Seen.Tube(At(C, Pole.Top - 1.15), At(C, Pole.Top - 1.05), 0.28, 0.08, 9, Steel, Kind::Trim);
						Seen.Tube(At(C, Pole.Top - 1.05), At(C, Pole.Top - 0.85), 0.04, 0.03, 5, Porcelain, Kind::Trim);
					}
					Stand.Add(Pole.P);
					B.PolesM.Add(Pole.P);
					Line.Add(Pole);
					++Out.Poles;
				}
			}
			// The wires, pole to pole. A gap of up to two spacings is spanned (a side street, a refused spot).
			const FLinearColor Dark = Rgb(38, 38, 40), Cable = Rgb(24, 24, 26);
			auto Span = [&](const FUtilityPole& A, const FUtilityPole& C)
			{
				Hang(A, Ha); Hang(C, Hb);
				for (int32 k = 0; k < FMath::Min(Ha.Num(), Hb.Num()); ++k)
				{
					const bool bCable = k >= Ha.Num() - 2;
					Seen.Wire(Thin, Ha[k], Hb[k], bCable ? 0.045 : 0.022, bCable ? 6 : 5, bCable ? Cable : Dark);
				}
				++Out.Spans;
			};
			for (int32 k = 0; k + 1 < Line.Num(); ++k)
			{
				const double Run = Line[k + 1].S - Line[k].S;
				// Not across a bend: the wire would cut over the road (estimate: 3 % shorter than the road).
				if (Run > 135.0 || FVector2d::Distance(Line[k].P, Line[k + 1].P) < 0.97 * Run) continue;
				Span(Line[k], Line[k + 1]);
			}
			// Over a seam each tile draws its own share of the span, as if the road ran on straight.
			for (int32 End = 0; End < 2 && Line.Num() > 0; ++End)
			{
				if (!(End == 0 ? Ribbon.bStartOnBoundary : Ribbon.bEndOnBoundary)) continue;
				const FUtilityPole& P = End == 0 ? Line[0] : Line.Last();
				const double Left = End == 0 ? P.S - Ribbon.St[0].S : Ribbon.St.Last().S - P.S;
				const double Full = FMath::Max(Spacing, 40.0);
				if (Left < 1.0 || Left > Full) continue;
				const FVector2d Dir = End == 0 ? -P.Along : P.Along;
				Hang(P, Ha);
				for (int32 k = 0; k < Ha.Num(); ++k)
				{
					const bool bCable = k >= Ha.Num() - 2;
					const FLinearColor& C = bCable ? Cable : Dark;
					const FVector N(-Dir.Y, Dir.X, 0.0);
					FVector3d Last = Ha[k];
					for (int32 s = 1; s <= 4; ++s)
					{
						const double D = Left * s / 4.0;
						FVector3d Next = Ha[k] + FVector3d(Dir.X, Dir.Y, 0.0) * D;
						Next.Z -= OsdsScenery::SagM(Full, D / Full);
						Seen.Piece(Thin, Last, Next, bCable ? 0.045 : 0.022, N, C);
						Last = Next;
					}
				}
			}
		}
	}

	// ---- The race tracks

	constexpr double StandHalfM = 250.0;   // a stand this far each way from the start/finish line (estimate)
	constexpr double SeatM = 0.56;         // a seat place: 22 in
	constexpr double RowDeepM = 0.86, RowUpM = 0.44;

	FLinearColor Shirt(uint32 H)
	{
		// What a crowd wears from far away: mostly white, grey, dark blue and black, with bright ones between.
		static const FLinearColor C[] = { Rgb(226, 224, 218), Rgb(214, 212, 208), Rgb(150, 152, 156), Rgb(40, 44, 54), Rgb(30, 30, 32), Rgb(44, 62, 104),
			Rgb(70, 96, 140), Rgb(168, 36, 34), Rgb(196, 60, 40), Rgb(216, 160, 40), Rgb(60, 108, 66), Rgb(120, 92, 68), Rgb(196, 120, 150), Rgb(92, 148, 188) };
		return C[H % UE_ARRAY_COUNT(C)] * static_cast<float>(0.75 + 0.35 * Unit(Mix(H, 11u)));
	}

	void BuildTrack(const OsdsTileDetail::FContext& X, OsdsScenery::FCounts& Out)
	{
		const FOsdsRoadNetwork& Roads = X.B.Roads;
		const FOsdsTrack* Track = OsdsTracks::Near(X.LonDeg, X.LatDeg);
		if (!Track || Track->bMapped || !Track->IsRaceway()) return;
		const TSharedRef<const OsdsTileDetail::FGroundPlan> Plan = OsdsTileDetail::GroundPlan(X);
		const FVector2d Origin(X.Data.Id.X, X.Data.Id.Y);
		const FVector2d StartM = (OsdsGeo::LonLatToTile(Track->StartLon, Track->StartLat) - Origin) * X.Side;
		const FVector2d CentreM = (OsdsGeo::LonLatToTile(Track->CentreLon, Track->CentreLat) - Origin) * X.Side;
		FOsdsTrackFrame Frame;
		const bool bOval = OsdsTracks::MakeFrame(*Track, X.Data.Id, X.Side, Frame);
		FWriter Solid{ X.B.Layer(EOsdsTileLayer::Props) };
		FWriter Seen{ X.B.Layer(EOsdsTileLayer::Scenery) };
		const FLinearColor Grey = Rgb(142, 141, 137), Dark = Rgb(86, 88, 90), White = Rgb(206, 206, 202);
		const FLinearColor Seats[4] = { Rgb(52, 78, 128), Rgb(150, 48, 42), Rgb(176, 150, 66), Rgb(108, 116, 122) };
		const bool bMappedStands = OsdsTrackVenue::HasMappedStands(X.B); // those are built where they are (OsdsTrackVenue)
		const int32 Rows = bOval ? 30 : 14;
		const double Front = bOval ? 8.0 : 11.0, FrontUp = bOval ? 2.6 : 1.4;
		const double Deep = Rows * RowDeepM;

		for (int32 r = 0; r < Roads.Ribbons.Num(); ++r)
		{
			const FOsdsRibbon& R = Roads.Ribbons[r];
			const int32 NS = R.St.Num();
			if (!R.bTrack || R.bPit || NS < 2) continue;
			auto Outward = [&](int32 i) { return FVector2d::DotProduct(R.St[i].C - CentreM, R.St[i].R) >= 0.0 ? 1.0 : -1.0; };
			auto OnLoop = [&](int32 i)
			{
				if (!bOval) return true;
				double Slope = 0.0, W = 0.0, Sign = 0.0;
				return OsdsTracks::BankAt(Frame, R.St[i].C, R.St[i].R, R.St[i].HalfW, Slope, W, Sign) && W > 0.5;
			};
			// Where a stand fits: beside the start straight, on clear ground, the whole depth.
			TArray<bool> Fits;
			Fits.Init(false, NS);
			for (int32 i = 0; i + 1 < NS; ++i)
			{
				const FOsdsRibbonStation& A = R.St[i];
				if (bMappedStands || FVector2d::Distance(A.C, StartM) > StandHalfM || !OnLoop(i) || !OnLoop(i + 1) || Outward(i) != Outward(i + 1)) continue;
				const double Sign = Outward(i);
				bool bClear = true;
				for (const double Off : { Front, Front + 0.33 * Deep, Front + 0.66 * Deep, Front + Deep + 1.0 })
				{
					const FVector2d P = A.C + A.R * (Sign * (A.HalfW + Off));
					FOsdsRoadHit Hit;
					bClear &= !Roads.FindCarriageway(P, Hit, INDEX_NONE) && !Plan->Walls().Contains(P) && !(X.IsWater && X.IsWater(P));
				}
				Fits[i] = bClear;
			}
			for (int32 i = 0; i + 1 < NS; ++i)
			{
				if (!Fits[i]) continue;
				const double Sign = Outward(i);
				const FOsdsRibbonStation* E[2] = { &R.St[i], &R.St[i + 1] };
				const double Base[2] = { R.CarriagewayHeight(i, Sign * E[0]->HalfW), R.CarriagewayHeight(i + 1, Sign * E[1]->HalfW) };
				// A point of the stand: share T of the segment, Off behind the paved edge, Up over the track's edge.
				auto Pt = [&](double T, double Off, double Up)
				{
					const FVector2d Rn = FMath::Lerp(E[0]->R, E[1]->R, T).GetSafeNormal() * Sign;
					return At(FMath::Lerp(E[0]->C, E[1]->C, T) + Rn * (FMath::Lerp(E[0]->HalfW, E[1]->HalfW, T) + Off), FMath::Lerp(Base[0], Base[1], T) + Up);
				};
				auto Down = [&](FVector3d P) { P.Z = FMath::Min(GroundAt(X, FVector2d(P.X, P.Y)), P.Z) - 0.5; return P; };
				const FVector2d Rn2 = E[0]->R * Sign;
				const FVector Toward(-Rn2.X, -Rn2.Y, 0.0), Away(Rn2.X, Rn2.Y, 0.0);
				const FVector AlongN(E[0]->T.X, E[0]->T.Y, 0.0);
				const double TopUp = FrontUp + Rows * RowUpM;
				const double Len = FVector2d::Distance(E[0]->C, E[1]->C);
				if (Len < 0.2) continue;
				Seen.Seed = Solid.Seed = static_cast<float>(Unit(GetTypeHash(Track->Id)));
				// The concrete: front wall, the rake, the back wall and the ends.
				const FVector3d F0 = Pt(0, Front, FrontUp), F1 = Pt(1, Front, FrontUp), T0 = Pt(0, Front + Deep, TopUp), T1 = Pt(1, Front + Deep, TopUp);
				Solid.Quad(Down(F0), Down(F1), F1 + FVector3d(0, 0, 1.0), F0 + FVector3d(0, 0, 1.0), Toward, White, Kind::Trim, 0.0);
				Seen.Quad(F1 + FVector3d(0, 0, 1.0), F0 + FVector3d(0, 0, 1.0), F0, F1, Away, White, Kind::Trim);
				const FVector RakeN = (Toward * RowUpM + FVector::UpVector * RowDeepM).GetSafeNormal();
				Seen.Quad(F0, F1, T1, T0, RakeN, Grey, Kind::Trim);
				Seen.Quad(Down(T1), Down(T0), T0 + FVector3d(0, 0, 1.2), T1 + FVector3d(0, 0, 1.2), Away, Dark, Kind::Trim, 0.0);
				if (i == 0 || !Fits[i - 1]) Seen.Quad(Down(F0), Down(T0), T0, F0, -AlongN, Grey, Kind::Trim, 0.0);
				if (i + 2 >= NS || !Fits[i + 1]) Seen.Quad(Down(T1), Down(F1), F1, T1, AlongN, Grey, Kind::Trim, 0.0);
				// The suites and the press box over the middle of an oval's stand.
				if (bOval && FVector2d::Distance(E[0]->C, StartM) < 0.45 * StandHalfM)
				{
					const double B0 = Front + Deep, B1 = B0 + 7.0;
					Seen.Quad(Pt(0, B0, TopUp), Pt(1, B0, TopUp), Pt(1, B0, TopUp + 1.4), Pt(0, B0, TopUp + 1.4), Toward, White, Kind::Trim);
					Seen.Quad(Pt(0, B0, TopUp + 1.4), Pt(1, B0, TopUp + 1.4), Pt(1, B0, TopUp + 4.0), Pt(0, B0, TopUp + 4.0), Toward, Dark, Kind::Railing);
					Seen.Quad(Pt(0, B0 - 1.4, TopUp + 4.0), Pt(1, B0 - 1.4, TopUp + 4.0), Pt(1, B0 - 1.4, TopUp + 4.6), Pt(0, B0 - 1.4, TopUp + 4.6), Toward, White, Kind::Trim);
					Seen.Quad(Pt(0, B0 - 1.4, TopUp + 4.0), Pt(1, B0 - 1.4, TopUp + 4.0), Pt(1, B0, TopUp + 4.0), Pt(0, B0, TopUp + 4.0), -FVector::UpVector, White, Kind::Trim);
					Seen.Quad(Pt(0, B0 - 1.4, TopUp + 4.6), Pt(1, B0 - 1.4, TopUp + 4.6), Pt(1, B1, TopUp + 4.6), Pt(0, B1, TopUp + 4.6), FVector::UpVector, White, Kind::Trim);
					Seen.Quad(Down(Pt(1, B1, TopUp)), Down(Pt(0, B1, TopUp)), Pt(0, B1, TopUp + 4.6), Pt(1, B1, TopUp + 4.6), Away, White, Kind::Trim, 0.0);
				}
				// Seats and people. Fuller near the line and low down; an aisle every 11 m.
				const int32 N = FMath::FloorToInt(Len / SeatM);
				const int32 Segment = FMath::FloorToInt(R.St[i].S / 11.0);
				for (int32 Row = 0; Row < Rows; ++Row)
				{
					const double Off = Front + (Row + 0.55) * RowDeepM, Up = FrontUp + (Row + 0.5) * RowUpM;
					for (int32 k = 0; k < N; ++k)
					{
						const double S = R.St[i].S + (k + 0.5) * Len / N;
						if (FMath::Fmod(S, 11.0) < 1.2) continue;
						const uint32 H = Mix(Mix(GetTypeHash(FMath::RoundToInt(S / SeatM)), static_cast<uint32>(Row)), static_cast<uint32>(r));
						const double T = (k + 0.5) / N, HalfT = 0.5 / N;
						const double Full = 0.86 - 0.30 * FVector2d::Distance(FMath::Lerp(E[0]->C, E[1]->C, T), StartM) / StandHalfM - 0.12 * Row / Rows;
						const double Wide = HalfT * 0.82;
						if (Unit(H) > Full)
						{
							Seen.Quad(Pt(T - Wide, Off, Up), Pt(T + Wide, Off, Up), Pt(T + Wide, Off + 0.12, Up + 0.46), Pt(T - Wide, Off + 0.12, Up + 0.46), Toward,
								Seats[(static_cast<uint32>(Segment) / 3u) % 4u], Kind::Trim);
							continue;
						}
						const double Tall = 0.60 + 0.10 * Unit(Mix(H, 3u)) + (Unit(Mix(H, 4u)) < 0.12 ? 0.42 : 0.0); // some stand
						const double Sway = (Unit(Mix(H, 5u)) - 0.5) * 0.3 * HalfT;
						const FLinearColor C = Shirt(Mix(H, 6u));
						Seen.Quad(Pt(T - Wide + Sway, Off, Up), Pt(T + Wide + Sway, Off, Up), Pt(T + 0.7 * Wide + Sway, Off, Up + Tall), Pt(T - 0.7 * Wide + Sway, Off, Up + Tall), Toward, C, Kind::Trim);
						++Out.People;
						if (Row < 16)
						{
							static const FLinearColor Skin[4] = { Rgb(214, 170, 140), Rgb(186, 136, 104), Rgb(128, 86, 62), Rgb(84, 58, 44) };
							const bool bCap = Unit(Mix(H, 8u)) < 0.4;
							const double Hw = 0.36 * Wide;
							Seen.Quad(Pt(T - Hw + Sway, Off - 0.02, Up + Tall), Pt(T + Hw + Sway, Off - 0.02, Up + Tall), Pt(T + Hw + Sway, Off - 0.02, Up + Tall + 0.25), Pt(T - Hw + Sway, Off - 0.02, Up + Tall + 0.25),
								Toward, bCap ? Shirt(Mix(H, 9u)) : Skin[Mix(H, 10u) % 4u], Kind::Trim);
						}
					}
				}
				// Trees and shrubs keep out of it.
				X.B.AddBuildingFootprint({ FVector2d(F0.X, F0.Y), FVector2d(F1.X, F1.Y), FVector2d(T1.X, T1.Y), FVector2d(T0.X, T0.Y) }, FMath::Min(Down(F0).Z, Down(T0).Z), T0.Z);
				++Out.StandSegments;
			}
			// Flags along the top of the stand, and floodlight masts round an oval.
			const FLinearColor Flags[5] = { Rgb(190, 40, 36), Rgb(232, 232, 228), Rgb(40, 70, 140), Rgb(226, 176, 44), Rgb(44, 120, 70) };
			for (int32 i = 0; i + 1 < NS; ++i)
			{
				const FOsdsRibbonStation& A = R.St[i];
				const FOsdsRibbonStation& C = R.St[i + 1];
				const double Sign = Outward(i);
				const double Edge = R.CarriagewayHeight(i, Sign * A.HalfW);
				for (double S = FMath::CeilToDouble(A.S / 22.0) * 22.0; S < C.S && Fits[i]; S += 22.0)
				{
					const double T = (S - A.S) / FMath::Max(C.S - A.S, 1e-6);
					const FVector2d P = FMath::Lerp(A.C, C.C, T) + A.R * (Sign * (A.HalfW + Front + Deep + 0.2));
					const double Z = Edge + FrontUp + Rows * RowUpM + 1.0;
					const double High = bOval && FVector2d::Distance(A.C, StartM) < 0.45 * StandHalfM ? 9.0 : 5.0;
					Seen.Tube(At(P, Z), At(P, Z + High), 0.05, 0.035, 5, White, Kind::Trim);
					const FVector2d W = A.T * 1.9 + A.R * 0.5;
					const FVector N = FVector(-W.Y, W.X, 0.0).GetSafeNormal();
					const FLinearColor& Fc = Flags[static_cast<int32>(S / 22.0) % 5];
					Seen.Quad(At(P, Z + High - 1.3), At(P + W, Z + High - 1.5), At(P + W, Z + High - 0.35), At(P, Z + High - 0.1), N, Fc, Kind::Trim);
					Seen.Quad(At(P + W, Z + High - 1.5), At(P, Z + High - 1.3), At(P, Z + High - 0.1), At(P + W, Z + High - 0.35), -N, Fc, Kind::Trim);
				}
				if (!bOval || !OnLoop(i)) continue;
				for (double S = FMath::CeilToDouble(A.S / 110.0) * 110.0; S < C.S; S += 110.0)
				{
					const double T = (S - A.S) / FMath::Max(C.S - A.S, 1e-6);
					const FVector2d P = FMath::Lerp(A.C, C.C, T) + A.R * (Sign * (A.HalfW + 5.0));
					if (P.X < 0.0 || P.Y < 0.0 || P.X > X.Side || P.Y > X.Side || !Plan->MayStand(P, 0.3, OsdsTileDetail::FGroundPlan::OnParking)) continue;
					const double Foot = GroundAt(X, P) - 0.4, Top = Edge + 27.0;
					Solid.Tube(At(P, Foot), At(P, Top), 0.3, 0.16, 8, Rgb(158, 162, 164), Kind::Metal);
					// Three rows of lamps on a frame, tipped at the track.
					const FVector2d In = A.R * -Sign;
					for (int32 Row = 0; Row < 3; ++Row)
					{
						const double Z = Top - 0.4 - Row * 1.1;
						Seen.Beam(At(P + In * 0.3 - A.T * 2.6, Z - 0.1), At(P + In * 0.3 + A.T * 2.6, Z - 0.1), 0.06, 0.1, Dark, Kind::Trim);
						for (int32 k = -2; k <= 2; ++k)
						{
							const FVector2d L = P + In * 0.55 + A.T * (k * 1.15);
							const FVector N = FVector(In.X, In.Y, -0.6).GetSafeNormal();
							const FVector2d W = A.T * 0.38;
							const FVector3d Lo0 = At(L - W, Z - 0.35), Lo1 = At(L + W, Z - 0.35), Hi0 = At(L - W + In * 0.35, Z + 0.3), Hi1 = At(L + W + In * 0.35, Z + 0.3);
							Seen.Quad(Lo0, Lo1, Hi1, Hi0, N, White, Kind::LampGlass);
							Seen.Quad(Lo1, Lo0, Hi0, Hi1, -N, Dark, Kind::Trim);
						}
					}
					++Out.Masts;
				}
			}
		}
	}
	// ---- Odd things: what people and the land leave beside a road (4.0). Every place draws from its own set.

	/** A lump of rock: rings of flat faces round an uneven ball, sunk a little into the ground. */
	void Rock(const FWriter& W, const FVector2d& P, double Foot, double Size, uint32 H, const FLinearColor& Colour)
	{
		constexpr int32 Rings = 5, Round = 9;
		const double Flat = 0.55 + 0.35 * Unit(Mix(H, 1u)), Long = 1.0 + 0.6 * Unit(Mix(H, 2u)), Turn = UE_DOUBLE_TWO_PI * Unit(Mix(H, 3u));
		FVector3d V[Rings + 1][Round + 1];
		for (int32 i = 0; i <= Rings; ++i)
		{
			for (int32 k = 0; k <= Round; ++k)
			{
				const double Lat = UE_DOUBLE_PI * (0.5 - static_cast<double>(i) / Rings), Lon = UE_DOUBLE_TWO_PI * (k % Round) / Round;
				const bool bPole = i == 0 || i == Rings;
				const double Rough = bPole ? 0.9 : 0.74 + 0.5 * Unit(Mix(H, 40u + i * 16u + k % Round));
				const FVector2d D(FMath::Cos(Lat) * FMath::Cos(Lon) * Long, FMath::Cos(Lat) * FMath::Sin(Lon));
				const FVector2d Q(D.X * FMath::Cos(Turn) - D.Y * FMath::Sin(Turn), D.X * FMath::Sin(Turn) + D.Y * FMath::Cos(Turn));
				V[i][k] = At(P + Q * (Size * Rough), Foot + Size * Flat * (0.55 + Rough * FMath::Sin(Lat)));
			}
		}
		const FVector3d Mid = At(P, Foot + Size * Flat * 0.55);
		for (int32 i = 0; i < Rings; ++i)
		{
			for (int32 k = 0; k < Round; ++k)
			{
				const FVector3d C = (V[i][k] + V[i + 1][k + 1]) * 0.5;
				FVector3d N = FVector3d::CrossProduct(V[i + 1][k + 1] - V[i][k], V[i][k + 1] - V[i + 1][k]).GetSafeNormal();
				if (N.IsNearlyZero()) N = (C - Mid).GetSafeNormal();
				if (FVector3d::DotProduct(N, C - Mid) < 0.0) N = -N;
				W.Quad(V[i + 1][k], V[i + 1][k + 1], V[i][k + 1], V[i][k], FVector(N), Colour * static_cast<float>(0.86 + 0.24 * Unit(Mix(H, 200u + i * 16u + k))), Kind::Trim);
			}
		}
	}

	/** A drum lying on its side (a round bale, a log) or standing (a tyre stack, a tank), with its ends closed. */
	void Drum(const FWriter& W, const FVector3d& A, const FVector3d& B, double Radius, int32 Sides, const FLinearColor& Colour, const FLinearColor& End)
	{
		const FVector3d L = (B - A).GetSafeNormal() * 0.02;
		W.Tube(A, B, Radius, Radius, Sides, Colour, Kind::Trim);
		W.Tube(B, B + L, Radius, 0.01, Sides, End, Kind::Trim);
		W.Tube(A, A - L, Radius, 0.01, Sides, End, Kind::Trim);
	}

	void Cone(const FWriter& W, const FVector2d& P, double Foot)
	{
		const FLinearColor Orange = Rgb(224, 84, 28), Band = Rgb(226, 226, 220);
		W.Beam(At(P - FVector2d(0.19, 0.0), Foot), At(P + FVector2d(0.19, 0.0), Foot), 0.19, 0.03, Rgb(34, 34, 36), Kind::Trim);
		W.Tube(At(P, Foot + 0.03), At(P, Foot + 0.38), 0.14, 0.085, 9, Orange, Kind::Trim);
		W.Tube(At(P, Foot + 0.38), At(P, Foot + 0.54), 0.085, 0.055, 9, Band, Kind::Trim);
		W.Tube(At(P, Foot + 0.54), At(P, Foot + 0.71), 0.055, 0.025, 9, Orange, Kind::Trim);
	}

	/** An old farm wind pump: four legs, rungs, a wheel of blades and a tail (the American multi-blade kind). */
	void WindPump(const FWriter& Solid, const FWriter& Seen, const FVector2d& P, double Foot, uint32 H)
	{
		const double High = 8.0 + 3.0 * Unit(Mix(H, 1u)), Turn = UE_DOUBLE_TWO_PI * Unit(Mix(H, 2u));
		const FLinearColor Steel = FMath::Lerp(Rgb(150, 152, 150), Rgb(128, 92, 66), static_cast<float>(0.7 * Unit(Mix(H, 3u))));
		const FVector2d F(FMath::Cos(Turn), FMath::Sin(Turn)), R(-F.Y, F.X);
		const FVector2d Feet[4] = { P + F + R, P + F - R, P - F - R, P - F + R };
		for (int32 k = 0; k < 4; ++k)
		{
			Solid.Tube(At(Feet[k], Foot - 0.3), At(FMath::Lerp(Feet[k], P, 0.88), Foot + High), 0.05, 0.035, 4, Steel, Kind::Metal);
			for (int32 j = 1; j < 5; ++j)
			{
				const double T = j / 5.0;
				Seen.Tube(At(FMath::Lerp(Feet[k], P, 0.88 * T), Foot + High * T), At(FMath::Lerp(Feet[(k + 1) % 4], P, 0.88 * T), Foot + High * T), 0.022, 0.022, 3, Steel, Kind::Metal);
			}
		}
		const FVector3d Hub = At(P + F * 0.45, Foot + High + 0.5), X3(R.X, R.Y, 0.0), Up(0, 0, 1);
		for (int32 b = 0; b < 16; ++b)
		{
			const double A0 = UE_DOUBLE_TWO_PI * b / 16.0, A1 = A0 + 0.27;
			const FVector3d D0 = X3 * FMath::Cos(A0) + Up * FMath::Sin(A0), D1 = X3 * FMath::Cos(A1) + Up * FMath::Sin(A1), Tip(F.X * 0.12, F.Y * 0.12, 0.0);
			const FVector N(F.X, F.Y, 0.0);
			Seen.Quad(Hub + D0 * 0.35, Hub + D1 * 0.35 + Tip, Hub + D1 * 1.35 + Tip, Hub + D0 * 1.35, N, Steel, Kind::Metal);
			Seen.Quad(Hub + D1 * 0.35 + Tip, Hub + D0 * 0.35, Hub + D0 * 1.35, Hub + D1 * 1.35 + Tip, -N, Steel, Kind::Metal);
		}
		const FVector3d T0 = At(P - F * 0.5, Foot + High + 0.5), T1 = At(P - F * 2.1, Foot + High + 0.5);
		Seen.Tube(Hub, T1, 0.03, 0.03, 4, Steel, Kind::Metal);
		const FVector N(R.X, R.Y, 0.0);
		const FVector3d M = FMath::Lerp(T0, T1, 0.45);
		Seen.Quad(M - Up * 0.25, T1 - Up * 0.5, T1 + Up * 0.5, M + Up * 0.25, N, Steel, Kind::Metal);
		Seen.Quad(T1 - Up * 0.5, M - Up * 0.25, M + Up * 0.25, T1 + Up * 0.5, -N, Steel, Kind::Metal);
	}

	void BuildOddThings(const OsdsTileDetail::FContext& X, OsdsScenery::FCounts& Out)
	{
		FOsdsTileBuild& B = X.B;
		const FOsdsRoadNetwork& Roads = B.Roads;
		const uint8 K = X.Cells ? X.Cells->Koppen : 0;
		const bool bDry = K >= 4 && K <= 7; // Beck's classes 4-7: desert and steppe
		const FOsdsTrack* Near = OsdsTracks::Near(X.LonDeg, X.LatDeg);
		const bool bRaceway = Near && !Near->bMapped && Near->IsRaceway();
		const bool bUrbanArea = OsdsTileData::InUrbanArea(X.Data);
		FWriter Solid{ B.Layer(EOsdsTileLayer::Props) };
		FWriter Seen{ B.Layer(EOsdsTileLayer::Scenery) };
		const TSharedRef<const OsdsTileDetail::FGroundPlan> Plan = OsdsTileDetail::GroundPlan(X);
		auto Free = [&](const FVector2d& P)
		{
			FOsdsRoadHit Hit;
			// Its edge too, not only its middle: a bale or a tyre stack is up to 1.5 m across, with a metre to spare.
			for (int32 k = 0; k < 8; ++k)
			{
				const FVector2d Q = P + FVector2d(FMath::Cos(k * UE_DOUBLE_PI / 4.0), FMath::Sin(k * UE_DOUBLE_PI / 4.0)) * 1.8;
				if (!Roads.CanStandAt(Q) || Roads.FindCarriageway(Q, Hit, INDEX_NONE)) return false;
			}
			return !Roads.FindCarriageway(P, Hit, INDEX_NONE) && Plan->MayStand(P, 0.3, OsdsTileDetail::FGroundPlan::OnParking | OsdsTileDetail::FGroundPlan::OffPath);
		};
		// Nothing solid beside the racing surface (osds.Track.Clear): trailers stood 12 m from its edge at COTA.
		const bool bClear = OsdsTrackVenue::ClearOn();
		auto NearRacing = [&](const FVector2d& P) { return bClear && OsdsTrackVenue::RacingEdgeM(Roads, P, OsdsTrackVenue::SolidClearM + 2.0) < OsdsTrackVenue::SolidClearM; };
		for (const FOsdsRibbon& R : Roads.Ribbons)
		{
			if (R.St.Num() < 2 || R.bService) continue;
			const double Step = R.bTrack ? 46.0 : 70.0;
			for (int32 i = 0; i + 1 < R.St.Num(); ++i)
			{
				const FOsdsRibbonStation& A = R.St[i];
				const FOsdsRibbonStation& C = R.St[i + 1];
				if (A.bBridge || C.bBridge) continue;
				for (double S = FMath::CeilToDouble(A.S / Step) * Step; S < C.S && Out.Odd < 60; S += Step)
				{
					const FVector2d Mid = FMath::Lerp(A.C, C.C, (S - A.S) / FMath::Max(C.S - A.S, 1e-6));
					// Seeded from the place on the Earth, so a rebuilt tile gets the same things.
					const uint32 H = Mix(static_cast<uint32>(FMath::RoundToInt64(X.Data.Id.X * X.Side + Mid.X)), static_cast<uint32>(FMath::RoundToInt64(X.Data.Id.Y * X.Side + Mid.Y)));
					const int32 SideIndex = Unit(Mix(H, 1u)) < 0.5 ? 0 : 1;
					const FVector2d Outw = A.R * (SideIndex == 0 ? -1.0 : 1.0);
					// A raceway's own grounds keep their haulers, wherever the raceway stands.
					const bool bTown = (bUrbanArea && !bRaceway) || (R.Sides[SideIndex].Edge.IsValidIndex(i) && R.Sides[SideIndex].Edge[i] != EOsdsRoadEdge::Rural);
					const FVector2d Far = Mid + Outw * (A.HalfW + 14.0 + 22.0 * Unit(Mix(H, 2u)));
					const bool bGreen = X.IsVegetation && X.IsVegetation(Far);
					const OsdsScenery::EOddThing Thing = OsdsScenery::PickOddThing({ R.bTrack, R.bPit, bRaceway, bTown, bDry, bGreen, Unit(Mix(H, 3u)) });
					if (Thing == OsdsScenery::EOddThing::None) continue;
					Solid.Seed = Seen.Seed = static_cast<float>(Unit(Mix(H, 4u)));
					const double Turn = UE_DOUBLE_TWO_PI * Unit(Mix(H, 5u));
					const FVector2d Dir(FMath::Cos(Turn), FMath::Sin(Turn)), Cross(-Dir.Y, Dir.X);
					bool bBuilt = false;
					switch (Thing)
					{
					case OsdsScenery::EOddThing::Bales:
					{
						// Round bales, 1.5 m across and 1.2 m wide (the usual 5 x 4 ft), dropped in a rough row.
						const FLinearColor Straw = FMath::Lerp(Rgb(176, 148, 92), Rgb(138, 122, 92), static_cast<float>(Unit(Mix(H, 6u))));
						for (int32 b = 0; b < 2 + static_cast<int32>(Mix(H, 7u) % 5u); ++b)
						{
							const FVector2d P = Far + A.T * (b * 5.5 + 3.0 * Unit(Mix(H, 20u + b))) + Outw * (5.0 * Unit(Mix(H, 30u + b)));
							if (!Free(P)) continue;
							const double Th = Turn + 0.5 * Unit(Mix(H, 50u + b)), Z = GroundAt(X, P) + 0.70;
							const FVector2d D(FMath::Cos(Th) * 0.61, FMath::Sin(Th) * 0.61);
							Drum(Solid, At(P - D, Z), At(P + D, Z), 0.76, 14, Straw, Straw * 0.8f);
							bBuilt = true;
						}
						break;
					}
					case OsdsScenery::EOddThing::Logs:
					{
						if (!Free(Far) || !Free(Far + Dir * 3.0) || !Free(Far - Dir * 3.0)) break;
						const FLinearColor Bark = Rgb(92, 74, 58), Cut = Rgb(188, 152, 108);
						const double Z = GroundAt(X, Far);
						for (int32 Row = 0; Row < 3; ++Row)
						{
							for (int32 k = 0; k < 4 - Row; ++k)
							{
								const double Rad = 0.17 + 0.06 * Unit(Mix(H, 60u + Row * 8u + k));
								const FVector2d P = Far + Cross * ((k - 0.5 * (3 - Row)) * 0.45) + Dir * (0.4 * (Unit(Mix(H, 90u + Row * 8u + k)) - 0.5));
								Drum(Solid, At(P - Dir * 2.4, Z + 0.18 + Row * 0.37), At(P + Dir * 2.4, Z + 0.18 + Row * 0.37), Rad, 8, Bark * static_cast<float>(0.8 + 0.4 * Unit(Mix(H, 70u + Row * 8u + k))), Cut);
							}
						}
						bBuilt = true;
						break;
					}
					case OsdsScenery::EOddThing::Rocks:
					{
						const FLinearColor Stone = bDry ? FMath::Lerp(Rgb(150, 112, 84), Rgb(128, 118, 106), static_cast<float>(Unit(Mix(H, 6u)))) : Rgb(118, 116, 110);
						for (int32 b = 0; b < 3 + static_cast<int32>(Mix(H, 7u) % 6u); ++b)
						{
							const double Away = 5.0 * Unit(Mix(H, 20u + b)), Th = UE_DOUBLE_TWO_PI * Unit(Mix(H, 30u + b));
							const FVector2d P = Far + FVector2d(FMath::Cos(Th), FMath::Sin(Th)) * Away;
							if (!Free(P)) continue;
							const double Size = b == 0 ? 0.6 + 0.8 * Unit(Mix(H, 8u)) : 0.12 + 0.4 * Unit(Mix(H, 40u + b));
							Rock(Size > 0.4 ? Solid : Seen, P, GroundAt(X, P) - 0.1 * Size, Size, Mix(H, 50u + b), Stone);
							bBuilt = true;
						}
						break;
					}
					case OsdsScenery::EOddThing::WindPump:
					{
						const FVector2d P = Far + Outw * 14.0;
						if (!Free(P) || !Free(P + Dir * 5.0)) break;
						const double Z = GroundAt(X, P);
						WindPump(Solid, Seen, P, Z, H);
						const FVector2d Tank = P + Dir * 5.0;
						Solid.Tube(At(Tank, GroundAt(X, Tank) - 0.1), At(Tank, GroundAt(X, Tank) + 0.65), 1.5, 1.5, 16, Rgb(140, 144, 142), Kind::Metal);
						Seen.Tube(At(Tank, GroundAt(X, Tank) + 0.55), At(Tank, GroundAt(X, Tank) + 0.56), 1.48, 0.01, 16, Rgb(58, 72, 70), Kind::Trim);
						bBuilt = true;
						break;
					}
					case OsdsScenery::EOddThing::Cones:
					{
						// A small job at the roadside: cones in a line and a heap of gravel behind them.
						for (int32 b = 0; b < 5; ++b)
						{
							const FVector2d P = Mid + A.T * ((b - 2) * 2.6) + Outw * (A.HalfW + (bTown ? 2.2 : 1.4) + 0.25 * Unit(Mix(H, 20u + b)));
							if (!Free(P)) continue;
							Cone(Seen, P, GroundAt(X, P));
							bBuilt = true;
						}
						const FVector2d Heap = Mid + Outw * (A.HalfW + 4.6);
						if (bBuilt && Free(Heap)) Rock(Seen, Heap, GroundAt(X, Heap) - 0.35, 0.95, Mix(H, 9u), Rgb(134, 128, 116));
						break;
					}
					case OsdsScenery::EOddThing::TyreStack:
					{
						const FLinearColor Rubber = Rgb(32, 32, 34), Paint = Unit(Mix(H, 6u)) < 0.5 ? Rgb(206, 204, 198) : Rgb(178, 44, 38);
						for (int32 b = 0; b < 4 + static_cast<int32>(Mix(H, 7u) % 4u); ++b)
						{
							const FVector2d P = Mid + A.T * (b * 0.68) + Outw * (A.HalfW + (R.bPit ? 4.0 : 9.0));
							if (!Free(P) || NearRacing(P)) continue;
							const double Z = GroundAt(X, P);
							for (int32 t = 0; t < 4; ++t) Drum(Solid, At(P, Z + t * 0.22), At(P, Z + t * 0.22 + 0.2), 0.32, 12, t == 3 && b % 2 == 0 ? Paint : Rubber, Rubber);
							bBuilt = true;
						}
						break;
					}
					case OsdsScenery::EOddThing::Hauler:
					{
						// A team's trailer (plain colours, no names) beside the pit lane or the paddock road.
						const FVector2d P = Mid + Outw * (A.HalfW + 12.0);
						if (!Free(P) || !Free(P + A.T * 7.5) || !Free(P - A.T * 7.5) || !Free(P + Outw * 2.0)) break;
						if (NearRacing(P) || NearRacing(P + A.T * 7.5) || NearRacing(P - A.T * 7.5)) break;
						const FLinearColor Cols[6] = { Rgb(216, 216, 212), Rgb(38, 62, 116), Rgb(160, 36, 34), Rgb(36, 38, 42), Rgb(208, 150, 40), Rgb(40, 96, 72) };
						const FLinearColor Side = Cols[Mix(H, 6u) % 6u], Stripe = Cols[Mix(H, 8u) % 6u];
						const double Z = GroundAt(X, P);
						Solid.Beam(At(P - A.T * 7.5, Z + 1.0), At(P + A.T * 7.5, Z + 1.0), 1.28, 2.95, Side, Kind::Trim);
						Seen.Beam(At(P - A.T * 7.52, Z + 1.7), At(P + A.T * 7.52, Z + 1.7), 1.30, 0.55, Stripe, Kind::Trim);
						for (const double Along : { -5.6, -4.4, 5.4 })
						{
							for (const double Lat : { -1.0, 1.0 })
							{
								const FVector2d W = P + A.T * Along + A.R * Lat;
								Drum(Seen, At(W - A.R * 0.14, Z + 0.5), At(W + A.R * 0.14, Z + 0.5), 0.5, 12, Rgb(30, 30, 32), Rgb(120, 122, 124));
							}
						}
						bBuilt = true;
						break;
					}
					default: break;
					}
					Out.Odd += bBuilt;
				}
			}
		}
	}
}


void OsdsScenery::BuildPlant(const OsdsTileDetail::FContext& X, const TArray<FVector2d>& Ring, const TArray<bool>& Street, double GroundM, double RoofM, uint32 Hash)
{
	if (CVarScenery.GetValueOnAnyThread() == 0 || Ring.Num() < 3) return;
	const int32 N = Ring.Num();
	double Twice = 0.0;
	FBox2d Box(ForceInit);
	for (int32 i = 0; i < N; ++i) { const FVector2d& A = Ring[i]; const FVector2d& C = Ring[(i + 1) % N]; Twice += A.X * C.Y - C.X * A.Y; Box += A; }
	const double Area = 0.5 * FMath::Abs(Twice), Turn = Twice >= 0.0 ? 1.0 : -1.0;
	if (Area < 60.0) return;
	auto Inside = [&](const FVector2d& P, double Clear)
	{
		bool bIn = false;
		for (int32 i = 0, j = N - 1; i < N; j = i++)
		{
			if ((Ring[i].Y > P.Y) != (Ring[j].Y > P.Y) && P.X < (Ring[j].X - Ring[i].X) * (P.Y - Ring[i].Y) / (Ring[j].Y - Ring[i].Y) + Ring[i].X) bIn = !bIn;
			if (FMath::PointDistToSegmentSquared(FVector(P, 0.0), FVector(Ring[i], 0.0), FVector(Ring[j], 0.0)) < Clear * Clear) return false;
		}
		return bIn;
	};
	int32 Long = 0;
	for (int32 i = 1; i < N; ++i) if (FVector2d::DistSquared(Ring[i], Ring[(i + 1) % N]) > FVector2d::DistSquared(Ring[Long], Ring[(Long + 1) % N])) Long = i;
	const FVector2d U = (Ring[(Long + 1) % N] - Ring[Long]).GetSafeNormal(), V(-U.Y, U.X);
	FWriter W{ X.B.Layer(EOsdsTileLayer::Scenery), static_cast<float>(Unit(Mix(Hash, 90u))) };
	auto Block = [&](const FVector2d& C, const FVector2d& Along, double LenM, double WideM, double Z, double High, const FLinearColor& Colour)
	{
		W.Beam(At(C - Along * LenM * 0.5, Z), At(C + Along * LenM * 0.5, Z), WideM * 0.5, High, Colour, Kind::Trim);
	};
	const FLinearColor Metals[4] = { Rgb(168, 168, 162), Rgb(146, 148, 146), Rgb(186, 180, 166), Rgb(124, 128, 128) };
	// About one packaged unit per 190 m2 of shop or office floor (5 tons of cooling; estimate).
	const int32 Units = FMath::Clamp(FMath::RoundToInt(Area / 190.0 + Unit(Mix(Hash, 91u)) - 0.3), 0, 9);
	const int32 Tries = Units * 4 + 6;
	TArray<FVector2d, TInlineAllocator<16>> Placed;
	for (int32 k = 0; k < Tries; ++k)
	{
		const uint32 H = Mix(Hash, 100u + k);
		const FVector2d P(FMath::Lerp(Box.Min.X, Box.Max.X, Unit(H)), FMath::Lerp(Box.Min.Y, Box.Max.Y, Unit(Mix(H, 1u))));
		if (Placed.ContainsByPredicate([&](const FVector2d& Q) { return FVector2d::DistSquared(P, Q) < 25.0; })) continue;
		const FLinearColor Colour = Metals[Mix(H, 2u) % 4u] * static_cast<float>(FMath::Lerp(0.8, 1.05, Unit(Mix(H, 3u))));
		if (Placed.Num() < Units)
		{
			if (!Inside(P, 2.4)) continue;
			const double L = FMath::Lerp(1.7, 3.0, Unit(Mix(H, 4u))), Wide = FMath::Lerp(1.2, 1.8, Unit(Mix(H, 5u))), High = FMath::Lerp(0.95, 1.5, Unit(Mix(H, 6u)));
			Block(P, U, L + 0.2, Wide + 0.2, RoofM, 0.25, Rgb(92, 92, 90));           // the curb
			Block(P, U, L, Wide, RoofM + 0.25, High, Colour);
			const FVector2d Fan = P + U * (L * 0.24);
			W.Tube(At(Fan, RoofM + 0.25 + High), At(Fan, RoofM + 0.42 + High), 0.4, 0.4, 10, Rgb(52, 54, 56), Kind::Trim);
			if (Unit(Mix(H, 7u)) < 0.45)
			{
				const FVector2d D0 = P - U * (L * 0.5), D1 = D0 - U * FMath::Lerp(1.5, 4.0, Unit(Mix(H, 8u)));
				if (Inside(D1, 0.8)) W.Beam(At(D1, RoofM + 0.35), At(D0, RoofM + 0.35), 0.3, 0.45, Metals[0], Kind::Trim);
			}
			Placed.Add(P);
		}
		else if (Inside(P, 0.9))
		{
			// A vent stack, a turbine vent or a dish.
			const double Pick = Unit(Mix(H, 9u));
			if (Pick < 0.6) W.Tube(At(P, RoofM), At(P, RoofM + 0.55), 0.07, 0.07, 6, Rgb(88, 88, 86), Kind::Trim);
			else if (Pick < 0.85)
			{
				W.Tube(At(P, RoofM), At(P, RoofM + 0.35), 0.16, 0.16, 8, Metals[1], Kind::Trim);
				W.Tube(At(P, RoofM + 0.35), At(P, RoofM + 0.7), 0.24, 0.17, 8, Metals[2], Kind::Trim);
			}
			else
			{
				W.Tube(At(P, RoofM), At(P, RoofM + 1.0), 0.035, 0.035, 5, Metals[3], Kind::Trim);
				const FVector Face = FVector(0.15, 0.8, 0.55).GetSafeNormal(); // satellites stand in the south (+Y is south)
				const FVector3d C = At(P, RoofM + 1.15), A1 = FVector3d(0.38, 0.0, 0.0), A2 = FVector3d(0.0, -0.22, 0.36);
				W.Quad(C - A1 - A2, C + A1 - A2, C + A1 + A2, C - A1 + A2, Face, Rgb(198, 198, 192), Kind::Trim);
				W.Quad(C + A1 - A2, C - A1 - A2, C - A1 + A2, C + A1 + A2, -Face, Rgb(120, 120, 118), Kind::Trim);
			}
			Placed.Add(P);
		}
	}
	// Along the walls no street sees first: condensers on pads, wheeled bins, a skip, stacked pallets.
	for (int32 i = 0; i < N; ++i)
	{
		if (Street.IsValidIndex(i) && Street[i]) continue;
		const FVector2d A = Ring[i], C = Ring[(i + 1) % N], T = (C - A).GetSafeNormal();
		const FVector2d Outw = FVector2d(T.Y, -T.X) * Turn;
		const double Len = FVector2d::Distance(A, C);
		if (Len < 7.0) continue;
		const uint32 Eh = Mix(Hash, 300u + i);
		double S = 1.6 + 3.0 * Unit(Eh);
		for (int32 k = 0; S < Len - 2.0 && k < 5; ++k)
		{
			const uint32 H = Mix(Eh, k + 1u);
			const double Pick = Unit(H);
			const FVector2d P = A + T * S + Outw * 0.85;
			S += FMath::Lerp(3.5, 13.0, Unit(Mix(H, 1u)));
			if (Pick > 0.7 || !X.B.Roads.CanStandAt(P, 1.2) || P.X < 1.0 || P.Y < 1.0 || P.X > X.Side - 1.0 || P.Y > X.Side - 1.0) continue;
			if (X.Data.Buildings.Num() > 0 && OsdsTileDetail::IsInsideBuilding(X.Data, X.Side, P + Outw * 0.6)) continue;
			const double Z = FMath::Min(GroundAt(X, P), GroundM) - 0.05;
			if (Pick < 0.3)
			{
				Block(P, T, 1.1, 1.1, Z, 0.16, Rgb(132, 131, 126));
				Block(P, T, 0.85, 0.85, Z + 0.16, 0.85, Metals[Mix(H, 2u) % 4u]);
				W.Tube(At(P, Z + 1.01), At(P, Z + 1.05), 0.34, 0.34, 10, Rgb(46, 48, 50), Kind::Trim);
			}
			else if (Pick < 0.5)
			{
				const FLinearColor Bins[4] = { Rgb(44, 66, 52), Rgb(40, 58, 92), Rgb(58, 58, 58), Rgb(96, 62, 40) };
				const FLinearColor& B = Bins[Mix(H, 3u) % 4u];
				for (int32 b = 0; b < 1 + static_cast<int32>(Mix(H, 4u) % 3u); ++b)
				{
					const FVector2d Q = P + T * (b * 0.78);
					Block(Q, T, 0.58, 0.68, Z, 0.98, B);
					Block(Q, T, 0.62, 0.74, Z + 0.98, 0.07, B * 0.75f);
				}
			}
			else if (Pick < 0.6 && Area > 250.0)
			{
				// A front-load dumpster from the asset map (data/knowledge/assets/carla.json) where this build has one, its
				// lid side out; bags beside it now and then. Otherwise the code-built skip.
				if (OsdsAssetDressing::PlaceKind(X, TEXT("dumpster"), P + Outw * 0.35, Outw, Z + 0.05, H))
				{
					if (Unit(Mix(H, 40u)) < 0.4) OsdsAssetDressing::PlaceKind(X, TEXT("trash_bag"), P + T * 1.6 + Outw * 0.2, Outw, Z + 0.05, Mix(H, 41u));
					continue;
				}
				const FLinearColor B = Unit(Mix(H, 5u)) < 0.5 ? Rgb(46, 74, 58) : Rgb(54, 72, 98);
				Block(P + Outw * 0.35, T, 1.85, 1.35, Z + 0.12, 1.2, B);
				Block(P + Outw * 0.35, T, 1.9, 1.4, Z + 1.32, 0.06, Rgb(34, 34, 36));
			}
			else if (Area > 150.0)
			{
				// Stacked pallets, a drum or flattened boxes from the asset map where present.
				const double Which = Unit(Mix(H, 42u));
				if (OsdsAssetDressing::PlaceKind(X, Which < 0.6 ? TEXT("pallet") : Which < 0.8 ? TEXT("barrel") : TEXT("cardboard"), P, Outw, Z + 0.05, H)) continue;
				for (int32 b = 0; b < 2 + static_cast<int32>(Mix(H, 6u) % 5u); ++b) Block(P + T * (Unit(Mix(H, 20u + b)) - 0.5) * 0.12, T, 1.2, 1.0, Z + b * 0.15, 0.12, Rgb(150, 124, 90));
			}
		}
	}
}

double OsdsScenery::PoleSpacingM(const FLineInput& In)
{
	const bool bLink = In.Class.EndsWith(TEXT("_link"));
	if (bLink || In.Class == TEXT("motorway") || In.Class == TEXT("service") || In.Class == TEXT("track") || In.Class == TEXT("path")) return 0.0;
	if (In.bUrbanCore || In.bParkInTown) return 0.0;
	if (In.Class == TEXT("trunk") && (In.bBuiltUp || In.WidthM > 11.0)) return 0.0;
	// Shares of roads with a line beside them (estimates): most older streets and country roads; new and wide
	// streets have theirs underground. Distribution spans are 125-150 ft in town, 250-300 ft in open country.
	const double Share = !In.bBuiltUp ? 0.7 : In.WidthM > 16.0 ? 0.3 : 0.6;
	if (In.Roll >= Share) return 0.0;
	return In.bBuiltUp ? 42.0 : 66.0;
}

OsdsScenery::FCounts OsdsScenery::Build(const OsdsTileDetail::FContext& X)
{
	FCounts Out;
	if (CVarScenery.GetValueOnAnyThread() == 0) return Out;
	BuildLines(X, Out);
	// A venue drawn only from its map (osds.Track.Mapped) has no stand by rule and no roadside odds and ends.
	const bool bMappedVenue = OsdsTrackVenue::MappedOnly() && (X.B.Venue.IsValid() || OsdsTracks::Near(X.LonDeg, X.LatDeg));
	if (!bMappedVenue)
	{
		BuildTrack(X, Out);
		BuildOddThings(X, Out);
	}
	return Out;
}

OsdsScenery::EOddThing OsdsScenery::PickOddThing(const FOddInput& In)
{
	// Shares per mark along a road (estimates): most marks stay empty, so a thing is a find and not a pattern.
	const double Roll = In.Roll;
	if (In.bPit) return Roll < 0.4 ? EOddThing::Hauler : Roll < 0.65 ? EOddThing::TyreStack : Roll < 0.8 ? EOddThing::Cones : EOddThing::None;
	if (In.bTrack) return Roll < 0.14 ? EOddThing::TyreStack : EOddThing::None;
	if (In.bTown) return Roll < 0.05 ? EOddThing::Cones : EOddThing::None;
	if (In.bRaceway) return Roll < 0.2 ? EOddThing::Hauler : Roll < 0.26 ? EOddThing::Cones : EOddThing::None;
	if (In.bDry) return Roll < 0.34 ? EOddThing::Rocks : Roll < 0.37 ? EOddThing::WindPump : Roll < 0.39 ? EOddThing::Cones : EOddThing::None;
	if (In.bGreen) return Roll < 0.09 ? EOddThing::Logs : Roll < 0.2 ? EOddThing::Rocks : EOddThing::None;
	return Roll < 0.16 ? EOddThing::Bales : Roll < 0.175 ? EOddThing::WindPump : Roll < 0.21 ? EOddThing::Rocks : Roll < 0.23 ? EOddThing::Cones : EOddThing::None;
}
