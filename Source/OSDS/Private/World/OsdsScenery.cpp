// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsScenery.h"

#include "HAL/IConsoleManager.h"
#include "OsdsTileDetail.h"
#include "World/OsdsGeo.h"
#include "World/OsdsTileBuilder.h"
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
		/** A hanging wire: a thin upright band seen from both sides, Segs straight pieces. */
		void Wire(const FVector3d& A, const FVector3d& B, double ThickM, int32 Segs, const FLinearColor& Colour) const
		{
			const FVector2d T = FVector2d(B.X - A.X, B.Y - A.Y).GetSafeNormal();
			const FVector N(-T.Y, T.X, 0.0);
			const double Span = FVector2d(B.X - A.X, B.Y - A.Y).Size();
			const FVector3d H(0.0, 0.0, ThickM);
			FVector3d Last = A;
			for (int32 s = 1; s <= Segs; ++s)
			{
				const double S = static_cast<double>(s) / Segs;
				FVector3d Next = FMath::Lerp(A, B, S);
				Next.Z -= OsdsScenery::SagM(Span, S);
				Quad(Last, Next, Next + H, Last + H, N, Colour, Kind::Trim);
				Quad(Next, Last, Last + H, Next + H, -N, Colour, Kind::Trim);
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
		const bool bCore = IsUrbanCore(X.Data);
		FWriter Solid{ B.Layer(EOsdsTileLayer::Props) };
		FWriter Seen{ B.Layer(EOsdsTileLayer::Scenery) };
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
					if (!Roads.CanStandAt(Pole.P) || OsdsTileDetail::IsInsideBuilding(X.Data, X.Side, Pole.P) || (X.IsWater && X.IsWater(Pole.P))) continue;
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
					Seen.Wire(Ha[k], Hb[k], bCable ? 0.045 : 0.022, bCable ? 6 : 5, bCable ? Cable : Dark);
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
					const FVector3d Thick(0.0, 0.0, bCable ? 0.045 : 0.022);
					FVector3d Last = Ha[k];
					for (int32 s = 1; s <= 4; ++s)
					{
						const double D = Left * s / 4.0;
						FVector3d Next = Ha[k] + FVector3d(Dir.X, Dir.Y, 0.0) * D;
						Next.Z -= OsdsScenery::SagM(Full, D / Full);
						Seen.Quad(Last, Next, Next + Thick, Last + Thick, N, C, Kind::Trim);
						Seen.Quad(Next, Last, Last + Thick, Next + Thick, -N, C, Kind::Trim);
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
		const FVector2d Origin(X.Data.Id.X, X.Data.Id.Y);
		const FVector2d StartM = (OsdsGeo::LonLatToTile(Track->StartLon, Track->StartLat) - Origin) * X.Side;
		const FVector2d CentreM = (OsdsGeo::LonLatToTile(Track->CentreLon, Track->CentreLat) - Origin) * X.Side;
		FOsdsTrackFrame Frame;
		const bool bOval = OsdsTracks::MakeFrame(*Track, X.Data.Id, X.Side, Frame);
		FWriter Solid{ X.B.Layer(EOsdsTileLayer::Props) };
		FWriter Seen{ X.B.Layer(EOsdsTileLayer::Scenery) };
		const FLinearColor Grey = Rgb(142, 141, 137), Dark = Rgb(86, 88, 90), White = Rgb(206, 206, 202);
		const FLinearColor Seats[4] = { Rgb(52, 78, 128), Rgb(150, 48, 42), Rgb(176, 150, 66), Rgb(108, 116, 122) };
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
				if (FVector2d::Distance(A.C, StartM) > StandHalfM || !OnLoop(i) || !OnLoop(i + 1) || Outward(i) != Outward(i + 1)) continue;
				const double Sign = Outward(i);
				bool bClear = true;
				for (const double Off : { Front, Front + 0.33 * Deep, Front + 0.66 * Deep, Front + Deep + 1.0 })
				{
					const FVector2d P = A.C + A.R * (Sign * (A.HalfW + Off));
					FOsdsRoadHit Hit;
					bClear &= !Roads.FindCarriageway(P, Hit, INDEX_NONE) && !OsdsTileDetail::IsInsideBuilding(X.Data, X.Side, P) && !(X.IsWater && X.IsWater(P));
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
					if (P.X < 0.0 || P.Y < 0.0 || P.X > X.Side || P.Y > X.Side || !Roads.CanStandAt(P) || OsdsTileDetail::IsInsideBuilding(X.Data, X.Side, P)) continue;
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
				const FLinearColor B = Unit(Mix(H, 5u)) < 0.5 ? Rgb(46, 74, 58) : Rgb(54, 72, 98);
				Block(P + Outw * 0.35, T, 1.85, 1.35, Z + 0.12, 1.2, B);
				Block(P + Outw * 0.35, T, 1.9, 1.4, Z + 1.32, 0.06, Rgb(34, 34, 36));
			}
			else if (Area > 150.0)
			{
				for (int32 b = 0; b < 2 + static_cast<int32>(Mix(H, 6u) % 5u); ++b) Block(P + T * (Unit(Mix(H, 20u + b)) - 0.5) * 0.12, T, 1.2, 1.0, Z + b * 0.15, 0.12, Rgb(150, 124, 90));
			}
		}
	}
}

double OsdsScenery::PoleSpacingM(const FLineInput& In)
{
	const bool bLink = In.Class.EndsWith(TEXT("_link"));
	if (bLink || In.Class == TEXT("motorway") || In.Class == TEXT("service") || In.Class == TEXT("track") || In.Class == TEXT("path")) return 0.0;
	if (In.bUrbanCore) return 0.0;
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
	BuildTrack(X, Out);
	return Out;
}
