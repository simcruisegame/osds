// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsTileBuilder.h"
#include "World/OsdsGroundLots.h"

#include "World/OsdsScenery.h"
#include "World/OsdsSeamWeb.h"
#include "World/OsdsGroundRecipe.h"
#include "World/OsdsTransitions.h"
#include "Algo/Reverse.h"
#include "Async/ParallelFor.h"
#include "MeshCardBuild.h"
#include "MeshCardRepresentation.h"

#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/App.h"
#include "Misc/ScopeLock.h"
#include "StaticMeshResources.h"
#include "World/OsdsGeo.h"
#include "World/OsdsTileData.h"
#include "World/OsdsRoadSigns.h"
#include "World/OsdsStreetFurniture.h"
#include "World/OsdsAssetDressing.h"
#include "OsdsStreetFronts.h"
#include "OsdsMedians.h"
#include "World/OsdsCellContext.h"
#include "World/OsdsRoadCheck.h"
#include "World/OsdsStartProgress.h"
#include "World/OsdsScan.h"
#include "World/OsdsGrass.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Knowledge/OsdsRoadsideData.h"
#include "World/OsdsTrackDetail.h"
#include "OsdsBeingRooms.h"
#include "OsdsThin.h"
#include "OsdsTrackVenue.h"
#include "World/OsdsWorldProps.h"
#include "World/OsdsTracks.h"
#include "Vehicle/OsdsSurfaces.h"
#include "Gameplay/OsdsTrackGrip.h"
#include "Gameplay/OsdsTrackRubber.h"
#include "World/OsdsTileDetail.h"
#include "World/OsdsRealWater.h"
#include "World/OsdsWater.h"
#include "World/OsdsWorldResources.h"

namespace
{
	using namespace OsdsRoadSection;

	constexpr double FineCellTargetM = 2.2;     // terrain vertex spacing
	constexpr double UnderDepthM = 0.08;        // ground this far under every paved surface
	constexpr double ApronUnderM = 0.01;        // ground inside an oval's bottom edge: this under its surface, flush to a car (estimate)
	constexpr double OuterRampM = 0.5;          // ground rises to just under the outer edge over this width

	// For A/B runs (-dpcvars=osds.Lumen.TileCardSlabs=0): read as each tile is built.
	TAutoConsoleVariable<int32> CVarTileCardSlabs(TEXT("osds.Lumen.TileCardSlabs"), 7,
		TEXT("Slices of a tile's side Lumen mesh cards (1-7; 0 = no cards, hardware Lumen then sees the tile black)."));
	TAutoConsoleVariable<int32> CVarSeamGround(TEXT("osds.World.SeamGround"), 0, // off: it can open a crack between two tiles, see where it is read
		TEXT("1: where a race track crosses from one Tile to the next, the ground beside it stays down at its shoulder, in new tiles. 0 (default): at its natural height on that line, a ridge one cell wide on the uphill side, as in 4.3."), ECVF_Default);
	// Off: it drew wide bands across the banking at Bristol, Tennessee (2026-12-21). The tyres feel the rubber either way.
	TAutoConsoleVariable<int32> CVarRubberLook(TEXT("osds.Track.RubberLook"), 0,
		TEXT("1: draw a race track's groove and marbles where the rubber map lays them (experimental); 0: the fixed groove."));
	constexpr double OuterGapM = 0.03;
	constexpr double FadeM = 6.0;               // conditioned ground returns to the natural ground over this
	constexpr double EndFadeM = 3.0;
	constexpr double MarkLiftM = 0.006;
	constexpr double OceanLevelM = -0.1;        // mean sea level is ~0.1 m under NAVD88 zero on the US east coast
	// A rural road's cross-section beyond its shoulder (foreslope, ditch, backslope or fill slope, how far it
	// reaches) is a Transition row (data/knowledge/transitions.json; sources there), by the road's setting.
	constexpr double SectionEndFadeM = 6.0;    // ... and returns to the natural ground over its last metres (estimate)

	/** The cross-section's ground height at D metres beyond the outer edge (shoulder top Base), given the natural ground Hn. */
	double RuralSection(double D, double Base, double Hn, const FOsdsTransition& T)
	{
		if (Hn >= Base - T.DitchDepthM)
		{
			// Cut or level: foreslope, ditch bottom, backslope rising until it meets the hill.
			const double Fore = T.ForeslopeRun * T.DitchDepthM;
			double Z;
			if (D <= Fore) Z = Base - D / T.ForeslopeRun;
			else if (D <= Fore + T.DitchBottomM) Z = Base - T.DitchDepthM;
			else Z = Base - T.DitchDepthM + (D - Fore - T.DitchBottomM) / T.BackslopeRun;
			return FMath::Min(Hn, Z);
		}
		// Fill: the embankment falls to the ground below.
		return FMath::Max(Hn, Base - D / T.FillSlopeRun);
	}

	double Smooth01(double T)
	{
		T = FMath::Clamp(T, 0.0, 1.0);
		return T * T * (3.0 - 2.0 * T);
	}

	// Every road within this distance of a vertex is found (GatherSegments' bins); beyond it, only some.
	constexpr double SearchM = 22.0;

	/** How far a cross-section shapes the ground past an outer edge Outer m from the centre line. */
	double SectionReach(const FOsdsTransition& T, double Outer, double Cell) { return FMath::Min(T.ReachM, SearchM - Outer - Cell); }
	/** ... and how much of the natural ground is back at D m past that edge. */
	double SectionEndWeight(double D, double Reach)
	{
		const double EndFade = FMath::Min(SectionEndFadeM, Reach);
		return Smooth01((D - (Reach - EndFade)) / FMath::Max(EndFade, 1e-3));
	}

	FVector Cm(const FVector2d& P, double Z) { return FVector(P.X * 100.0, P.Y * 100.0, Z * 100.0); }

	/** A cross-section's carriageway point, lifted. */
	struct FSection
	{
		FVector2d C, T, R;
		double HalfW = 4.0, HL = 0.0, HC = 0.0, HR = 0.0, S = 0.0;
		float Sidewalk = 1.8f;
		bool bGroundedShoulder = false;
		/** Edge break amplitude (m, #129); 0 where this side runs into another road. */
		float Break = 0.f;
		/** An unpaved road: its shoulder is gravel already, with no pavement edge to move. */
		bool bUnpaved = false;
		/** A race track: the shoulder on its low side runs on down at the carriageway's crossfall. */
		bool bBankShoulder = false;
		/** A raised median beyond this side's edge: metres to the facing edge, and that edge's height (0: none). */
		double MedianM = 0.0, MedianFarH = 0.0;
		/** ... and the planted share of its half width, from the middle out. */
		double MedianBed = 0.0;
		/** A flush town edge that meets paving: no gravel past it. */
		bool bPavedVerge = false;
		double Height(double L) const
		{
			const double U = FMath::Clamp(L / FMath::Max(HalfW, 0.01), -1.0, 1.0);
			return U < 0.0 ? FMath::Lerp(HC, HL, -U) : FMath::Lerp(HC, HR, U);
		}
	};

	FSection SectionAt(const FOsdsRibbon& Ribbon, int32 I, int32 Side)
	{
		const FOsdsRibbonStation& St = Ribbon.St[I];
		FSection S;
		S.C = St.C; S.T = St.T; S.R = St.R; S.HalfW = St.HalfW; S.HL = St.HL; S.HC = St.HC; S.HR = St.HR; S.S = St.S;
		S.Sidewalk = Ribbon.Sides[Side].SidewalkM[I];
		// A race track's shoulder grades onto its run-off too: a 0.3 m skirt stood along the infield (2026-12-05).
		S.bGroundedShoulder = !St.bBridge;
		S.bUnpaved = Ribbon.bUnpaved;
		S.bBankShoulder = Ribbon.bTrack;
		S.MedianM = Ribbon.Sides[Side].MedianAt(I);
		if (S.MedianM > 0.0)
		{
			const TArray<float>& Bed = Ribbon.Sides[Side].MedianBed;
			S.MedianFarH = Ribbon.Sides[Side].MedianFarH[I];
			S.MedianBed = Bed.IsValidIndex(I) ? Bed[I] : S.MedianM >= OsdsMedians::PlantedM ? 1.0 : 0.0;
		}
		S.bPavedVerge = Ribbon.Sides[Side].PavedVergeAt(I);
		S.Break = S.bPavedVerge || Ribbon.Sides[Side].Cut[I] || St.bBridge || Ribbon.bTrack ? 0.f : static_cast<float>(EdgeBreakM(Ribbon.Class));
		return S;
	}

	FSection LerpSection(const FSection& A, const FSection& B, double T)
	{
		FSection S;
		S.C = FMath::Lerp(A.C, B.C, T);
		S.T = FMath::Lerp(A.T, B.T, T).GetSafeNormal();
		S.R = FMath::Lerp(A.R, B.R, T).GetSafeNormal();
		S.HalfW = FMath::Lerp(A.HalfW, B.HalfW, T);
		S.HL = FMath::Lerp(A.HL, B.HL, T);
		S.HC = FMath::Lerp(A.HC, B.HC, T);
		S.HR = FMath::Lerp(A.HR, B.HR, T);
		S.S = FMath::Lerp(A.S, B.S, T);
		S.Sidewalk = A.Sidewalk;
		S.bGroundedShoulder = A.bGroundedShoulder && B.bGroundedShoulder;
		S.bUnpaved = A.bUnpaved;
		S.bBankShoulder = A.bBankShoulder;
		S.bPavedVerge = A.bPavedVerge && B.bPavedVerge;
		S.Break = FMath::Lerp(A.Break, B.Break, static_cast<float>(T));
		return S;
	}

	/**
	 * A road-mesh vertex's edge data (#129): UV0 = (metres out from the ribbon's edge, paved width beyond it),
	 * UV1 = (break amplitude, 1 where the strip beyond is a gravel shoulder). Vertices never set stay far
	 * from any edge with no break, so every other writer of the mesh is untouched.
	 */
	void PadEdgeUVs(FOsdsMeshData& Mesh, int32 Count, double FarM)
	{
		while (Mesh.UV0.Num() < Count) { Mesh.UV0.Add(FVector2D(FarM, 0.0)); Mesh.UV1.Add(FVector2D::ZeroVector); }
		while (Mesh.UV2.Num() < Count) Mesh.UV2.Add(FVector2D(FOsdsMeshData::AcrossOffRoad, 0.0));
	}
	/** A carriageway vertex's across-road coordinate (#159), Offset -1 at the -R edge to +1 at the +R edge; see FOsdsMeshData::UV2. */
	void SetAcrossUV(FOsdsMeshData& Mesh, int32 Vertex, double FarM, double Offset, double HalfW)
	{
		PadEdgeUVs(Mesh, Vertex + 1, FarM);
		Mesh.UV2[Vertex] = FVector2D(0.5 + Offset * 0.5, HalfW);
	}
	void SetEdgeUV(FOsdsMeshData& Mesh, int32 Vertex, double FarM, const FVector2D& InUV0, const FVector2D& InUV1)
	{
		PadEdgeUVs(Mesh, Vertex + 1, FarM);
		Mesh.UV0[Vertex] = InUV0;
		Mesh.UV1[Vertex] = InUV1;
	}

	/** Profile beyond the paved edge: (offset beyond the edge, height above the edge). */
	void SideProfile(EOsdsRoadEdge Edge, double Sidewalk, TArray<FVector2d>& Out, TArray<uint8>& BandLayer)
	{
		Out.Reset();
		BandLayer.Reset();
		switch (Edge)
		{
		case EOsdsRoadEdge::Kerb:
		{
			// A cast curb as poured, not a box: a small fillet where the gutter pan meets the face,
			// the battered face, and a rounded nose (about 25 mm radius) onto the top, so the edge
			// catches the light as real concrete does (owner, 2.1.1: "it should be rounded and not
			// edged"). Bands: 0 gutter, 1 fillet, 2 face, 3-4 nose, 5 top, 6 sidewalk, 7 skirt.
			const double Top = -GutterDropM + CurbFaceM;
			const double Face = GutterM + CurbBatterM;
			Out.Add(FVector2d(0.0, 0.0));
			Out.Add(FVector2d(GutterM, -GutterDropM));
			Out.Add(FVector2d(GutterM + 0.006, -GutterDropM + 0.014));
			Out.Add(FVector2d(Face - 0.002, Top - 0.025));
			Out.Add(FVector2d(Face + 0.007, Top - 0.007));
			Out.Add(FVector2d(Face + 0.025, Top));
			Out.Add(FVector2d(Face + CurbTopM, Top + 0.005));
			Out.Add(FVector2d(Face + CurbTopM + Sidewalk, Top + 0.005 + SidewalkSlope * Sidewalk));
			Out.Add(FVector2d(Face + CurbTopM + Sidewalk + 0.02, Top + 0.005 + SidewalkSlope * Sidewalk - SkirtM));
			for (int32 b = 0; b < 8; ++b) BandLayer.Add(static_cast<uint8>(EOsdsTileLayer::Concrete));
			break;
		}
		case EOsdsRoadEdge::Rural:
			Out.Add(FVector2d(0.0, 0.0));
			Out.Add(FVector2d(RuralShoulderM, -RuralShoulderDropM));
			Out.Add(FVector2d(RuralShoulderM + 0.03, -RuralShoulderDropM - SkirtM));
			BandLayer.Add(static_cast<uint8>(EOsdsTileLayer::Asphalt));
			BandLayer.Add(static_cast<uint8>(EOsdsTileLayer::Asphalt));
			break;
		default:
			Out.Add(FVector2d(0.0, 0.0));
			Out.Add(FVector2d(TownEdgeM, -TownEdgeDropM));
			Out.Add(FVector2d(TownEdgeM + 0.03, -TownEdgeDropM - SkirtM));
			BandLayer.Add(static_cast<uint8>(EOsdsTileLayer::Asphalt));
			BandLayer.Add(static_cast<uint8>(EOsdsTileLayer::Asphalt));
			break;
		}
	}

	/**
	 * Collapse points of an offset line that would run backwards on the inside of
	 * a tight bend (the offset curve folds when the radius is under the offset).
	 */
	void Unfold(TArray<FVector2d>& Line, const TArray<FVector2d>& Tangents)
	{
		for (int32 i = 1; i < Line.Num(); ++i)
		{
			const FVector2d Step = Line[i] - Line[i - 1];
			if (FVector2d::DotProduct(Step, Tangents[i - 1]) < 0.01 && FVector2d::DotProduct(Step, Tangents[i]) < 0.01)
			{
				Line[i] = Line[i - 1];
			}
		}
	}

	/** A strip of Rows x Cols positions (metres, already in place) with smooth normals along the rows. */
	void EmitStrip(FOsdsMeshData& Mesh, const TArray<TArray<FVector>>& Rows, const TArray<FVector>& RowReference, const FLinearColor& Color, bool bReferenceIsUp,
		const TBitArray<>* GradedShoulder = nullptr)
	{
		const int32 NR = Rows.Num();
		if (NR < 2) return;
		const int32 NC = Rows[0].Num();
		TArray<int32> Index;
		Index.SetNum(NR * NC);
		for (int32 r = 0; r < NR; ++r)
		{
			const FVector& Reference = RowReference[FMath::Min(r, RowReference.Num() - 1)];
			for (int32 c = 0; c < NC; ++c)
			{
				const FVector& P = Rows[r][c];
				const FVector Along = Rows[FMath::Min(r + 1, NR - 1)][c] - Rows[FMath::Max(r - 1, 0)][c];
				const FVector Across = Rows[r][FMath::Min(c + 1, NC - 1)] - Rows[r][FMath::Max(c - 1, 0)];
				FVector N = FVector::CrossProduct(Along, Across).GetSafeNormal();
				if (N.IsNearlyZero()) N = bReferenceIsUp ? FVector::UpVector : Reference;
				if (FVector::DotProduct(N, Reference) < 0.0) N = -N;
				FLinearColor VertexColor = Color;
				if (GradedShoulder && c == NC - 1 && (*GradedShoulder)[r]) VertexColor.G = 1.0f;
				Index[r * NC + c] = Mesh.Add(P, N, VertexColor);
			}
		}
		for (int32 r = 0; r + 1 < NR; ++r)
		{
			const FVector& Reference = RowReference[FMath::Min(r, RowReference.Num() - 1)];
			for (int32 c = 0; c + 1 < NC; ++c)
			{
				const int32 A = Index[r * NC + c], B = Index[(r + 1) * NC + c], C = Index[(r + 1) * NC + c + 1], D = Index[r * NC + c + 1];
				const FVector Facing = FVector::CrossProduct(Rows[r + 1][c] - Rows[r][c], Rows[r][c + 1] - Rows[r][c]);
				FVector F = Facing.GetSafeNormal();
				if (F.IsNearlyZero()) continue;
				if (FVector::DotProduct(F, Reference) < 0.0) F = -F;
				Mesh.Quad(A, B, C, D, F);
			}
		}
	}

	// ------------------------------------------------------------------ rasteriser

	struct FCoverage
	{
		int32 Size = 0;
		TArray<uint8> Bits;   // supersampled binary
		void Init(int32 InSize) { Size = InSize; Bits.Init(0, Size * Size); }

		/** Even-odd fill of a polygon (all rings together) in tile units. */
		void FillPolygon(const TArray<TArray<FVector2d>>& Rings)
		{
			struct FEdge { double X0, Y0, X1, Y1; };
			TArray<FEdge> Edges;
			double MinY = TNumericLimits<double>::Max(), MaxY = TNumericLimits<double>::Lowest();
			for (const TArray<FVector2d>& Ring : Rings)
			{
				for (int32 i = 0; i < Ring.Num(); ++i)
				{
					const FVector2d A = Ring[i] * Size, B = Ring[(i + 1) % Ring.Num()] * Size;
					if (A.Y == B.Y) continue;
					Edges.Add({ A.X, A.Y, B.X, B.Y });
					MinY = FMath::Min3(MinY, A.Y, B.Y);
					MaxY = FMath::Max3(MaxY, A.Y, B.Y);
				}
			}
			const int32 Y0 = FMath::Max(0, FMath::FloorToInt(MinY)), Y1 = FMath::Min(Size - 1, FMath::CeilToInt(MaxY));
			TArray<double> Xs;
			for (int32 y = Y0; y <= Y1; ++y)
			{
				const double Yc = y + 0.5;
				Xs.Reset();
				for (const FEdge& E : Edges)
				{
					if ((Yc >= E.Y0) != (Yc >= E.Y1))
					{
						Xs.Add(E.X0 + (Yc - E.Y0) / (E.Y1 - E.Y0) * (E.X1 - E.X0));
					}
				}
				Xs.Sort();
				for (int32 k = 0; k + 1 < Xs.Num(); k += 2)
				{
					const int32 XA = FMath::Max(0, FMath::CeilToInt(Xs[k] - 0.5)), XB = FMath::Min(Size - 1, FMath::FloorToInt(Xs[k + 1] - 0.5));
					for (int32 x = XA; x <= XB; ++x) Bits[y * Size + x] = 1;
				}
			}
		}

		/** A polyline of the given width (tile units). */
		void StrokeLine(const TArray<FVector2d>& Points, double Width)
		{
			const double HalfPx = 0.5 * Width * Size;
			for (int32 i = 1; i < Points.Num(); ++i)
			{
				const FVector2d A = Points[i - 1] * Size, B = Points[i] * Size;
				const int32 X0 = FMath::Max(0, FMath::FloorToInt(FMath::Min(A.X, B.X) - HalfPx - 1));
				const int32 X1 = FMath::Min(Size - 1, FMath::CeilToInt(FMath::Max(A.X, B.X) + HalfPx + 1));
				const int32 Y0 = FMath::Max(0, FMath::FloorToInt(FMath::Min(A.Y, B.Y) - HalfPx - 1));
				const int32 Y1 = FMath::Min(Size - 1, FMath::CeilToInt(FMath::Max(A.Y, B.Y) + HalfPx + 1));
				const FVector2d D = B - A;
				const double L2 = FMath::Max(D.SizeSquared(), 1e-12);
				for (int32 y = Y0; y <= Y1; ++y)
				for (int32 x = X0; x <= X1; ++x)
				{
					const FVector2d P(x + 0.5, y + 0.5);
					const double T = FMath::Clamp(FVector2d::DotProduct(P - A, D) / L2, 0.0, 1.0);
					if (FVector2d::DistSquared(P, A + D * T) <= HalfPx * HalfPx) Bits[y * Size + x] = 1;
				}
			}
		}

		/** Box-filtered coverage of a 2x supersampled grid as 0..255 at half size. */
		uint8 Down(int32 X, int32 Y) const
		{
			const int32 S = Size;
			const int32 Sum = Bits[(2 * Y) * S + 2 * X] + Bits[(2 * Y) * S + 2 * X + 1] + Bits[(2 * Y + 1) * S + 2 * X] + Bits[(2 * Y + 1) * S + 2 * X + 1];
			return static_cast<uint8>(Sum * 255 / 4);
		}
	};

	/**
	 * Pavement along a street wall (4.2). Many US maps draw no sidewalk, and the strip between a town street and the
	 * shops and hotels on it was then painted as a lawn (Ocean Drive). Where most of a street's side has real buildings
	 * standing close to it, the strip is pavement from the road's built edge to the walls. Houses behind front yards
	 * do not count. Returns the metres of street side paved. Every distance and share here is an estimate.
	 */
	/**
	 * The ground of a race venue in the ground mask: an oval's infield and the mapped lawns mown, lots and the
	 * garages' yards paved or grass, gravel where it is mapped, else outside tight corners by rule.
	 */
	void PaintVenueGround(FOsdsTileBuild& B, double Side)
	{
		const int32 RunOff = OsdsTrackVenue::RunOffMode();
		const bool bGround = OsdsTrackVenue::GroundOn();
		constexpr int32 MS = OsdsGroundMask::Size;
		if ((!bGround && RunOff == 0) || B.Mask.Num() != MS * MS) return;
		FCoverage Lawn, Lot, Bed;
		Lawn.Init(MS * 2); Lot.Init(MS * 2); Bed.Init(MS * 2);
		bool bAny = false;
		auto Fill = [&](FCoverage& To, const TArray<FVector2d>& RingM)
		{
			TArray<FVector2d> Ring;
			for (const FVector2d& P : RingM) Ring.Add(P / Side);
			To.FillPolygon({ Ring });
			bAny = true;
		};
		const FOsdsVenueTile* V = B.Venue.Get();
		if (V && bGround)
		{
			if (V->bOval && V->Course.Num() > 8) Fill(Lawn, V->Course);
			for (const FOsdsVenueShape& S : V->Grass) Fill(Lawn, S.P);
			for (const FOsdsVenueShape& S : V->Camping) Fill(Lawn, S.P);
			for (const FOsdsVenueShape& S : V->Parking)
			{
				const FString& On = S.Feature->Surface;
				const FVector2d Size = S.Box.GetSize();
				// No mapped surface: a small lot is paved, a field for race day is grass (estimate: 1.5 ha of bounding box).
				const bool bPaved = On.IsEmpty() ? Size.X * Size.Y < 15000.0 : On == TEXT("asphalt") || On == TEXT("concrete") || On == TEXT("paved");
				Fill(bPaved ? Lot : Lawn, S.P);
			}
			for (const FOsdsVenueShape& S : V->Garages)
			{
				FVector2d M, U, H;
				if (S.Feature->Use != TEXT("garage") && S.Feature->Use != TEXT("garages")) continue;
				if (OsdsTrackVenue::FitRectangle(S.P, M, U, H) <= 0.0) continue;
				const FVector2d W(-U.Y, U.X), L = U * (H.X + 12.0), D = W * (H.Y + 34.0); // the yard round it (estimate)
				Fill(Lot, { M - L - D, M + L - D, M + L + D, M - L + D });
			}
		}
		if (RunOff != 0)
		{
			if (V)
			{
				for (const FOsdsVenueShape& S : V->Gravel) Fill(Bed, S.P);
				for (const FOsdsVenueShape& S : V->PavedRunoff) Fill(Lot, S.P);
			}
			const bool bMapped = V && V->Card.IsValid() && V->Card->Of(TEXT("gravel")).Num() + V->Card->Of(TEXT("paved_runoff")).Num() > 0;
			if (RunOff == 1 && !bMapped && !OsdsTrackVenue::MappedOnly())
			{
				// One bed at a time: the pieces touch, and the fill is even-odd only within a call.
				for (const OsdsTrackVenue::FRunOff& R : OsdsTrackVenue::RuleRunOff(B.Roads, V)) Fill(Bed, R.Quad);
			}
		}
		if (!bAny) return;
		for (int32 y = 0; y < MS; ++y) for (int32 x = 0; x < MS; ++x)
		{
			const int32 L = Lawn.Down(x, y), P = Lot.Down(x, y), G = Bed.Down(x, y);
			if (L + P + G == 0) continue;
			FColor& M = B.Mask[y * MS + x];
			const int32 Dry = 255 - M.A;
			const int32 Green = L * (255 - M.B) / 255 * Dry / 255;
			int32 R = FMath::Max<int32>(M.R, Green), S = M.G * (255 - Green) / 255, K = M.B;
			const int32 Pave = P * Dry / 255, Stone = G * Dry / 255;
			R = R * (255 - Pave) / 255; S = S * (255 - Pave) / 255; K = FMath::Max(K, Pave);
			R = R * (255 - Stone) / 255; K = K * (255 - Stone) / 255; S = FMath::Max(S, Stone);
			M.R = static_cast<uint8>(R); M.G = static_cast<uint8>(S); M.B = static_cast<uint8>(K);
		}
	}

	double PaveStreetFronts(const FOsdsTileData& Data, const FOsdsRoadNetwork& Roads, double Side, TArray<FColor>& Mask)
	{
		constexpr double StepM = 1.0, WindowM = FOsdsStreetFronts::WindowM, Share = FOsdsStreetFronts::Share;
		constexpr int32 Size = OsdsGroundMask::Size;
		const FOsdsStreetFronts Built(Data, Side);
		double PavedM = 0.0;
		for (int32 r = 0; r < Roads.Ribbons.Num(); ++r)
		{
			const FOsdsRibbon& R = Roads.Ribbons[r];
			if (R.bService || R.bTrack || R.Class == TEXT("motorway") || R.Class == TEXT("trunk") || R.St.Num() < 2) continue;
			for (int32 s = 0; s < 2; ++s)
			{
				struct FFront { FVector2d Edge, Out; double Wall; };
				TArray<FFront> Fronts;
				for (int32 i = 0; i + 1 < R.St.Num(); ++i)
				{
					const FOsdsRibbonStation& A = R.St[i];
					const FOsdsRibbonStation& B = R.St[i + 1];
					const bool bOpen = R.Sides[s].Edge[i] == EOsdsRoadEdge::Rural || A.bBridge || B.bBridge;
					double LA, HA, LB, HB;
					Roads.OuterEdge(r, i, s, LA, HA);
					Roads.OuterEdge(r, i + 1, s, LB, HB);
					const double Len = B.S - A.S;
					for (double D = FMath::CeilToDouble(A.S / StepM) * StepM; D < B.S; D += StepM)
					{
						const double T = (D - A.S) / FMath::Max(Len, 1e-6);
						const FVector2d Out = FMath::Lerp(A.R, B.R, T).GetSafeNormal() * (s == 0 ? -1.0 : 1.0);
						FFront F{ FMath::Lerp(A.C, B.C, T) + Out * FMath::Lerp(LA, LB, T), Out, -1.0 };
						// The reach counts from the paved edge, as the kerb's own test does (OsdsRoadNetwork).
						const double Built0 = FMath::Lerp(LA - A.HalfW, LB - B.HalfW, T);
						if (!bOpen) F.Wall = Built.WallM(F.Edge, Out, FOsdsStreetFronts::ReachM - Built0);
						Fronts.Add(F);
					}
				}
				const int32 Half = FMath::RoundToInt(WindowM / StepM);
				TArray<double> Walls, Usual, At;
				TArray<uint8> Front;
				for (int32 k = 0; k < Fronts.Num(); ++k)
				{
					Walls.Reset();
					int32 Count = 0;
					for (int32 m = FMath::Max(0, k - Half); m <= FMath::Min(Fronts.Num() - 1, k + Half); ++m)
					{
						++Count;
						if (Fronts[m].Wall >= 0.0) Walls.Add(Fronts[m].Wall);
					}
					Walls.Sort();
					Usual.Add(Walls.Num() ? Walls[Walls.Num() / 2] : 0.0);
					Front.Add(Walls.Num() && Walls.Num() >= Share * Count ? 1 : 0);
					At.Add(k * StepM);
				}
				FOsdsStreetFronts::CloseGaps(Front, TArray<uint8>(Front), At);
				for (int32 k = 0; k < Fronts.Num(); ++k)
				{
					if (!Front[k]) continue;
					// To the wall; past a side passage or a small yard, as far as the street's usual wall line.
					const double Depth = Fronts[k].Wall >= 0.0 ? Fronts[k].Wall + 0.6 : Usual[k];
					PavedM += StepM;
					for (double W = -0.6; W <= Depth; W += 0.25)
					for (double Along = -0.5; Along <= 0.5; Along += 0.25)
					{
						const FVector2d P = (Fronts[k].Edge + Fronts[k].Out * W + FVector2d(-Fronts[k].Out.Y, Fronts[k].Out.X) * Along) / Side * Size;
						const int32 X = FMath::FloorToInt(P.X), Y = FMath::FloorToInt(P.Y);
						if (X < 0 || Y < 0 || X >= Size || Y >= Size) continue;
						FColor& C = Mask[Y * Size + X];
						if (C.A < 128) C = FColor(0, 0, 255, C.A);
					}
				}
			}
		}
		return PavedM;
	}

	double Cross2(const FVector2d& A, const FVector2d& B) { return A.X * B.Y - A.Y * B.X; }

	bool InTriangle(const FVector2d& P, const FVector2d& A, const FVector2d& B, const FVector2d& C)
	{
		const double D1 = Cross2(B - A, P - A), D2 = Cross2(C - B, P - B), D3 = Cross2(A - C, P - C);
		return D1 >= 0.0 && D2 >= 0.0 && D3 >= 0.0;
	}

	/** Ear clipping of a simple polygon (no holes); triangles in counter-clockwise (positive area) order. */
	bool EarClip(const TArray<FVector2d>& P, TArray<int32>& Out)
	{
		const int32 N = P.Num();
		if (N < 3) return false;
		double Area = 0.0;
		for (int32 i = 0; i < N; ++i) Area += Cross2(P[i], P[(i + 1) % N]);
		TArray<int32> V;
		for (int32 i = 0; i < N; ++i) V.Add(Area >= 0.0 ? i : N - 1 - i);
		int32 Guard = 0;
		while (V.Num() > 3 && Guard++ < 4 * N)
		{
			bool bClipped = false;
			for (int32 k = 0; k < V.Num(); ++k)
			{
				const int32 A = V[(k + V.Num() - 1) % V.Num()], Bi = V[k], C = V[(k + 1) % V.Num()];
				if (Cross2(P[Bi] - P[A], P[C] - P[Bi]) <= 1e-9) continue;
				bool bInside = false;
				for (const int32 M : V)
				{
					if (M == A || M == Bi || M == C) continue;
					if (InTriangle(P[M], P[A], P[Bi], P[C])) { bInside = true; break; }
				}
				if (bInside) continue;
				Out.Add(A); Out.Add(Bi); Out.Add(C);
				V.RemoveAt(k);
				bClipped = true;
				break;
			}
			if (!bClipped) return false;
		}
		if (V.Num() == 3) { Out.Add(V[0]); Out.Add(V[1]); Out.Add(V[2]); }
		return true;
	}

	bool IsVegetation(const FOsdsLandPolygon& L)
	{
		if (L.Layer == TEXT("park")) return true;
		if (L.Layer != TEXT("landcover")) return false;
		return L.Class == TEXT("grass") || L.Class == TEXT("wood") || L.Class == TEXT("farmland") || L.Class == TEXT("forest")
			|| L.Class == TEXT("scrub") || L.Class == TEXT("wetland") || L.Class == TEXT("meadow");
	}

	bool IsSand(const FOsdsLandPolygon& L)
	{
		return L.Layer == TEXT("landcover") && (L.Class == TEXT("sand") || L.Class == TEXT("beach"));
	}

	// The water layer's reason codes (OsdsWater): dry most of the year or culverted is ground.
	bool IsOpenWater(const FOsdsLandPolygon& L)
	{
		return OsdsWater::IsDrawn(OsdsWater::ReasonFor(L));
	}

	bool IsSea(const FOsdsLandPolygon& L)
	{
		return OsdsWater::ReasonFor(L) == EOsdsWaterReason::Sea;
	}
}

int32 FOsdsMeshData::Add(const FVector& P, const FVector& N, const FLinearColor& C)
{
	Positions.Add(P);
	Normals.Add(N);
	Colors.Add(C);
	return Positions.Num() - 1;
}

bool OsdsTileBuilder::Triangulate(const TArray<FVector2d>& Ring, TArray<int32>& OutIndices)
{
	return EarClip(Ring, OutIndices);
}

void OsdsTileBuilder::AddLumenCards(FStaticMeshRenderData& Data, int32 SideSlabs, int32 TopSplit, bool bUnderside)
{
	if (Data.LODResources.Num() == 0 || Data.LODResources[0].CardRepresentationData)
	{
		return;
	}
	const FBox Box = Data.Bounds.GetBox();
	FCardRepresentationData* Cards = new FCardRepresentationData();
	Cards->MeshCardsBuildData.Bounds = Box;
	for (uint32 Direction = 0; Direction < 6u; ++Direction)
	{
		const FVector3f Out = MeshCardRepresentation::GetAxisAlignedDirection(Direction);
		if (Out.Z < -0.5f && !bUnderside)
		{
			continue;
		}
		// The slices of the box this direction's cards look into.
		FIntPoint Count(1, 1);
		if (Out.Z > 0.5f) Count = FIntPoint(TopSplit, TopSplit);
		else if (FMath::Abs(Out.X) > 0.5f) Count.X = SideSlabs;
		else if (FMath::Abs(Out.Y) > 0.5f) Count.Y = SideSlabs;
		const FVector Size = Box.GetSize() / FVector(Count.X, Count.Y, 1);
		for (int32 X = 0; X < Count.X; ++X)
		{
			for (int32 Y = 0; Y < Count.Y; ++Y)
			{
				const FVector Min = Box.Min + FVector(X * Size.X, Y * Size.Y, 0.0);
				FMeshCardsBuildData Slice;
				Slice.Bounds = FBox(Min, Min + Size);
				MeshCardRepresentation::SetCardsFromBounds(Slice);
				Cards->MeshCardsBuildData.CardBuildData.Add(Slice.CardBuildData[Direction]);
			}
		}
	}
	Data.LODResources[0].CardRepresentationData = Cards;
}

TUniquePtr<FStaticMeshRenderData> OsdsTileBuilder::MakeRenderData(const TArray<const FOsdsMeshData*>& Parts, bool bLumenCards)
{
	int32 VertexCount = 0, IndexCount = 0;
	for (const FOsdsMeshData* Part : Parts)
	{
		VertexCount += Part->Positions.Num();
		IndexCount += Part->Indices.Num();
	}
	if (VertexCount == 0)
	{
		return nullptr;
	}
	TUniquePtr<FStaticMeshRenderData> Data = MakeUnique<FStaticMeshRenderData>();
	Data->AllocateLODResources(1);
	FStaticMeshLODResources& LOD = Data->LODResources[0];
	// Built here, not loaded from the derived-data cache.
	LOD.bBuffersInlined = true;
	TArray<FStaticMeshBuildVertex> Vertices;
	Vertices.Reserve(VertexCount);
	TArray<uint32> Indices;
	Indices.Reserve(IndexCount);
	FBox Box(ForceInit);
	for (int32 S = 0; S < Parts.Num(); ++S)
	{
		const FOsdsMeshData& Part = *Parts[S];
		const uint32 Base = static_cast<uint32>(Vertices.Num());
		const bool bUVs = Part.UV0.Num() == Part.Positions.Num() && Part.UV1.Num() == Part.Positions.Num();
		const bool bAcross = Part.UV2.Num() == Part.Positions.Num();
		for (int32 V = 0; V < Part.Positions.Num(); ++V)
		{
			FStaticMeshBuildVertex Vertex;
			Vertex.Position = FVector3f(Part.Positions[V]);
			const FVector N = Part.Normals[V];
			// A tangent square to every normal (as the procedural sections had).
			FVector T = FMath::Abs(N.Z) < 0.9 ? FVector::CrossProduct(FVector::UpVector, N).GetSafeNormal() : FVector::CrossProduct(N, FVector::RightVector).GetSafeNormal() * -1.0;
			if (T.IsNearlyZero()) T = FVector::ForwardVector;
			Vertex.TangentZ = FVector3f(N);
			Vertex.TangentX = FVector3f(T);
			Vertex.TangentY = FVector3f(FVector::CrossProduct(N, T));
			Vertex.UVs[0] = bUVs ? FVector2f(Part.UV0[V]) : FVector2f::ZeroVector;
			Vertex.UVs[1] = bUVs ? FVector2f(Part.UV1[V]) : FVector2f::ZeroVector;
			Vertex.UVs[2] = bAcross ? FVector2f(Part.UV2[V]) : FVector2f(static_cast<float>(FOsdsMeshData::AcrossOffRoad), 0.f);
			Vertex.Color = Part.Colors.IsValidIndex(V) ? Part.Colors[V].ToFColor(false) : FColor::White;
			Vertices.Add(Vertex);
			Box += Part.Positions[V];
		}
		FStaticMeshSection& Section = LOD.Sections.AddDefaulted_GetRef();
		Section.MaterialIndex = S;
		Section.FirstIndex = Indices.Num();
		Section.NumTriangles = Part.Indices.Num() / 3;
		Section.MinVertexIndex = Base;
		Section.MaxVertexIndex = Base + FMath::Max(Part.Positions.Num() - 1, 0);
		Section.bEnableCollision = false;
		Section.bCastShadow = true;
		for (const int32 I : Part.Indices) Indices.Add(Base + static_cast<uint32>(I));
	}
	// GPU only: the CPU copies would stay in memory for nothing (collision is the procedural mesh's).
	LOD.VertexBuffers.PositionVertexBuffer.Init(Vertices, false);
	LOD.VertexBuffers.StaticMeshVertexBuffer.SetUseFullPrecisionUVs(true);
	LOD.VertexBuffers.StaticMeshVertexBuffer.Init(Vertices, 3, false);
	LOD.VertexBuffers.ColorVertexBuffer.Init(Vertices, false);
	// The materials read the vertex colours (paint, stucco, gravel and gutter masks).
	LOD.bHasColorVertexData = true;
	LOD.IndexBuffer.SetIndices(Indices, EIndexBufferStride::Force32Bit);
	Data->Bounds = FBoxSphereBounds(Box);
	Data->ScreenSize[0].Default = 1.0f;
	// A tile is one wide mesh: 7 slices a side and a 2 x 2 top are Lumen's 32 cards.
	if (const int32 Slabs = CVarTileCardSlabs.GetValueOnAnyThread(); bLumenCards && Slabs > 0)
	{
		AddLumenCards(*Data, FMath::Min(Slabs, 7), 2, false);
	}
	return Data;
}

int32 FOsdsMeshData::Add(const FVector& P, const FVector& N, const FLinearColor& C, const FVector2D& InUV0, const FVector2D& InUV1)
{
	UV0.Add(InUV0);
	UV1.Add(InUV1);
	return Add(P, N, C);
}

void FOsdsMeshData::Tri(int32 A, int32 B, int32 C, const FVector& Facing)
{
	// Unreal's front face: (C - A) x (B - A) points out of it.
	const FVector Front = FVector::CrossProduct(Positions[C] - Positions[A], Positions[B] - Positions[A]);
	if (FVector::DotProduct(Front, Facing) >= 0.0)
	{
		Indices.Add(A); Indices.Add(B); Indices.Add(C);
	}
	else
	{
		Indices.Add(A); Indices.Add(C); Indices.Add(B);
	}
}

int32 FOsdsTileBuild::NumTriangles() const
{
	int32 N = 0;
	for (const FOsdsMeshData& M : Layers) N += M.NumTriangles();
	return N;
}

double FOsdsTileBuild::StandingHeightAt(const FVector2d& PointM, double NearM, bool* bOutRoad) const
{
	const FVector2d P(FMath::Clamp(PointM.X, 0.0, TileSizeM), FMath::Clamp(PointM.Y, 0.0, TileSizeM));
	constexpr double WindowM = 1.5; // the window: more than any walk or bank, less than a bridge's headroom
	if (!bStandReady)
	{
		bStandReady = true;
		for (const EOsdsTileLayer Layer : { EOsdsTileLayer::Asphalt, EOsdsTileLayer::Concrete })
		{
			const FOsdsMeshData& M = Layers[static_cast<int32>(Layer)];
			int32 Verge = 0;
			for (int32 t = 0; t + 2 < M.Indices.Num(); t += 3)
			{
				while (VergeFaces.IsValidIndex(Verge) && VergeFaces[Verge].Y <= t) ++Verge;
				const bool bVerge = VergeFaces.IsValidIndex(Verge) && t >= VergeFaces[Verge].X;
				const int32 I0 = M.Indices[t];
				if (M.Normals[I0].Z < 0.5) continue; // a face or an underside, not a top
				StandingTops.Add(FVector(M.Positions[I0]) * 0.01, FVector(M.Positions[M.Indices[t + 1]]) * 0.01, FVector(M.Positions[M.Indices[t + 2]]) * 0.01,
					Layer == EOsdsTileLayer::Asphalt && !bVerge);
			}
		}
	}
	double Top = -1e9, Closest = NearM, Gap = 1e9;
	if (bOutRoad) *bOutRoad = false;
	auto Try = [&](double Z, bool bRoad)
	{
		const double D = FMath::Abs(Z - NearM);
		if (D <= WindowM && Z > Top) { Top = Z; if (bOutRoad) *bOutRoad = bRoad; }
		if (D < Gap) { Gap = D; Closest = Z; }
	};
	if (TerrainN > 0) Try(TerrainHeightAt(P), false);
	StandingTops.ForEachAt(P, Try);
	return Top > -1e8 ? Top : Closest;
}

void FOsdsTileBuild::FTops::Add(const FVector& P0, const FVector& P1, const FVector& P2, bool bRoad)
{
	const int32 Index = Triangles.Add({ FVector3f(P0), FVector3f(P1), FVector3f(P2), bRoad });
	const int32 X0 = FMath::FloorToInt(FMath::Min3(P0.X, P1.X, P2.X) / CellM), X1 = FMath::FloorToInt(FMath::Max3(P0.X, P1.X, P2.X) / CellM);
	const int32 Y0 = FMath::FloorToInt(FMath::Min3(P0.Y, P1.Y, P2.Y) / CellM), Y1 = FMath::FloorToInt(FMath::Max3(P0.Y, P1.Y, P2.Y) / CellM);
	for (int32 Y = Y0; Y <= Y1; ++Y) for (int32 X = X0; X <= X1; ++X) Cells.Add(FIntPoint(X, Y), Index);
}

void FOsdsTileBuild::FTops::ForEachAt(const FVector2d& P, TFunctionRef<void(double, bool)> Visit) const
{
	for (auto It = Cells.CreateConstKeyIterator(FIntPoint(FMath::FloorToInt(P.X / CellM), FMath::FloorToInt(P.Y / CellM))); It; ++It)
	{
		const FTriangle& T = Triangles[It.Value()];
		const double Abx = T.B.X - T.A.X, Aby = T.B.Y - T.A.Y, Acx = T.C.X - T.A.X, Acy = T.C.Y - T.A.Y;
		const double Det = Abx * Acy - Aby * Acx;
		if (FMath::Abs(Det) < 1e-9) continue;
		const double Px = P.X - T.A.X, Py = P.Y - T.A.Y;
		const double U = (Px * Acy - Py * Acx) / Det, V = (Abx * Py - Aby * Px) / Det;
		if (U < -1e-4 || V < -1e-4 || U + V > 1.0001) continue;
		Visit(T.A.Z + U * (T.B.Z - T.A.Z) + V * (T.C.Z - T.A.Z), T.bRoad);
	}
}

double FOsdsTileBuild::TerrainHeightAt(const FVector2d& P) const
{
	if (TerrainN <= 0) return 0.0;
	if (!PlantedTops.IsEmpty())
	{
		double Top = -1e9;
		PlantedTops.ForEachAt(P, [&Top](double Z, bool) { Top = FMath::Max(Top, Z); });
		if (Top > -1e8) return Top;
	}
	const double Cell = TileSizeM / TerrainN;
	const double Gx = FMath::Clamp(P.X / Cell, 0.0, static_cast<double>(TerrainN));
	const double Gy = FMath::Clamp(P.Y / Cell, 0.0, static_cast<double>(TerrainN));
	const int32 X = FMath::Min(static_cast<int32>(Gx), TerrainN - 1);
	const int32 Y = FMath::Min(static_cast<int32>(Gy), TerrainN - 1);
	if (WebGround)
	{
		double H;
		if (WebGround->Height(Y * TerrainN + X, P, H)) return H;
	}
	const double U = Gx - X, V = Gy - Y;
	const int32 Stride = TerrainN + 1;
	const int32 I = Y * Stride + X;
	const double H00 = TerrainHeights[I], H10 = TerrainHeights[I + 1], H01 = TerrainHeights[I + Stride], H11 = TerrainHeights[I + Stride + 1];
	if (OsdsTileBuilder::SplitsOnMainDiagonal(H00, H10, H01, H11))
	{
		// Triangles (00, 10, 11) and (00, 11, 01), split along 00-11.
		if (U >= V) return H00 + (H10 - H00) * U + (H11 - H10) * V;
		return H00 + (H01 - H00) * V + (H11 - H01) * U;
	}
	if (U + V <= 1.0) return H00 + (H10 - H00) * U + (H01 - H00) * V;
	return H11 + (H10 - H11) * (1.0 - V) + (H01 - H11) * (1.0 - U);
}

namespace OsdsTileBuilder
{
	bool SplitsOnMainDiagonal(double H00, double H10, double H01, double H11)
	{
		// Ties keep the old split (10-01), so flat and gently even ground is unchanged.
		return FMath::Abs(H00 - H11) + 0.05 < FMath::Abs(H10 - H01);
	}

	bool SeamRunOffAt(const FOsdsTileBuild& B, const FVector2d& P, double& OutZ)
	{
		const int32 N = B.TerrainN, Stride = N + 1;
		if (N <= 0 || B.NaturalHeights.Num() != Stride * Stride) return false;
		const double Side = B.TileSizeM, Cell = Side / N;
		double EdgeZ = 0.0, Past = 0.0, Half = 0.0;
		if (!B.Roads.OvalTopEdgeAt(P, EdgeZ, Past, Half)) return false;
		const double Gx = FMath::Clamp(P.X / Cell, 0.0, static_cast<double>(N)), Gy = FMath::Clamp(P.Y / Cell, 0.0, static_cast<double>(N));
		const int32 X = FMath::Min(static_cast<int32>(Gx), N - 1), Y = FMath::Min(static_cast<int32>(Gy), N - 1), I = Y * Stride + X;
		auto G = [&](int32 K) { return static_cast<double>(B.NaturalHeights[K]); };
		const double Natural = FMath::Lerp(FMath::Lerp(G(I), G(I + 1), Gx - X), FMath::Lerp(G(I + Stride), G(I + Stride + 1), Gx - X), Gy - Y);
		double ShelfZ = 0.0, ShelfW = 0.0;
		if (B.Roads.OvalShelfAt(P, ShelfZ, ShelfW)) { OutZ = Natural; return true; } // the shelf is in the source ground (ShelveOval)
		// As the ground pass shapes it beside the racing ribbon, whose top edge the bundled surface is.
		const FOsdsTransition& Row = OsdsTransitions::Get(EOsdsTransition::TrackRunoff);
		const double Reach = SectionReach(Row, Half + RuralShoulderM, Cell), D = FMath::Max(Past - RuralShoulderM, 0.0);
		OutZ = Natural;
		if (D < Reach) OutZ = FMath::Lerp(RuralSection(D, EdgeZ - RuralShoulderDropM - OuterGapM, Natural, Row), Natural, SectionEndWeight(D, Reach));
		return true;
	}

	/** Cells along a side of the fine terrain grid. */
	int32 FineCells(const FOsdsTileData& Data, double Side)
	{
		return Data.Grid * FMath::Max(1, FMath::RoundToInt(Side / Data.Grid / FineCellTargetM));
	}

	bool ShelveOval(const FOsdsTileData& Source, double Side, FOsdsTileData& Out)
	{
		if (!OsdsTracks::OvalShelfOn() || !Source.IsValid() || Side <= 0.0) return false;
		const double Started = FPlatformTime::Seconds();
		double Lon = 0.0, Lat = 0.0;
		OsdsGeo::TileToLonLat(FVector2d(Source.Id.X + 0.5, Source.Id.Y + 0.5), Lon, Lat);
		const FOsdsTrack* Track = OsdsTracks::Near(Lon, Lat); // the oval FOsdsRoadNetwork::Build takes for this tile
		FOsdsTrackFrame Frame;
		if (!Track || !Track->bBanked || !OsdsTracks::MakeFrame(*Track, Source.Id, Side, Frame)) return false;
		const double Reach = OsdsTracks::ShelfReachM(Frame);
		if (!Frame.Bounds.ExpandBy(Reach).Intersect(FBox2d(FVector2d::ZeroVector, FVector2d(Side, Side)))) return false;
		const TSharedPtr<const FOsdsTrackSurface> Surface = OsdsTracks::SurfaceFor(Frame);
		if (!Surface.IsValid()) return false;
		// On the fine grid: a source cell is 8 to 17 m, wider than the level strip. The same heights between its points as before.
		const int32 N = FineCells(Source, Side), Stride = N + 1;
		constexpr int32 Block = 8; // cells looked at together: most of a tile is far from the wall
		const double Cell = Side / N;
		TArray<float> Heights;
		int32 Raised = 0;
		for (int32 Bj = 0; Bj <= N; Bj += Block)
		for (int32 Bi = 0; Bi <= N; Bi += Block)
		{
			const int32 I1 = FMath::Min(Bi + Block, Stride), J1 = FMath::Min(Bj + Block, Stride);
			double Dist = 0.0;
			FVector2d Out2;
			if (!Frame.Nearest(FVector2d(Bi + I1 - 1, Bj + J1 - 1) * (0.5 * Cell), Dist, Out2) || Dist > Reach + 0.75 * Block * Cell) continue;
			for (int32 j = Bj; j < J1; ++j)
			for (int32 i = Bi; i < I1; ++i)
			{
				const double Ground = Source.HeightAtUnit(FVector2d(static_cast<double>(i) / N, static_cast<double>(j) / N));
				double Z = 0.0;
				if (!OsdsTracks::ShelfGroundAt(Frame, *Surface, FVector2d(i, j) * Cell, Ground, Z)) continue;
				if (Heights.IsEmpty())
				{
					Heights.SetNumUninitialized(Stride * Stride);
					for (int32 y = 0; y <= N; ++y)
					for (int32 x = 0; x <= N; ++x) Heights[y * Stride + x] = static_cast<float>(Source.HeightAtUnit(FVector2d(static_cast<double>(x) / N, static_cast<double>(y) / N)));
				}
				Heights[j * Stride + i] = static_cast<float>(Z);
				++Raised;
			}
		}
		if (!Raised) return false;
		Out = Source;
		Out.Grid = N;
		Out.Heights = MoveTemp(Heights);
		UE_LOG(LogTemp, Display, TEXT("OSDS tile %s: the source ground takes %s's oval (level outside its wall, never over its track): %d points, %.1f ms"), *OsdsTileName(Source.Id), *Track->Id, Raised, (FPlatformTime::Seconds() - Started) * 1000.0);
		return true;
	}

	int32 LimitBankSlopes(TArray<float>& Heights, const TArray<float>& Natural, int32 N, double Cell, const TBitArray<>* Held)
	{
		// Where the ground was lowered (under a road, a cut, a water body), the natural ground beside it rises
		// back at no more than 1:1 (45 degrees; a common earth cut slope is 1:1 to 1:2, so this is an estimate
		// on the steep side). Done as two chamfer sweeps from the lowered vertices, so a bank's crest follows
		// its distance from the road or shore and not the grid's steps. Only ever lowers: ground never rises
		// over a carriageway. Seam vertices keep the ground both tiles share.
		constexpr double Slope = 1.0;
		constexpr float Shaped = 0.05f;
		const int32 Stride = N + 1;
		if (N <= 0 || Heights.Num() != Stride * Stride || Natural.Num() != Stride * Stride || (Held && Held->Num() != Stride * Stride)) return 0;
		TArray<float> Cap;
		Cap.Init(TNumericLimits<float>::Max(), Stride * Stride);
		bool bAny = false;
		for (int32 K = 0; K < Stride * Stride; ++K)
		{
			if (Heights[K] < Natural[K] - Shaped) { Cap[K] = Heights[K]; bAny = true; }
		}
		if (!bAny) return 0;
		const float Step = static_cast<float>(Slope * Cell), Diag = static_cast<float>(Slope * Cell * UE_DOUBLE_SQRT_2);
		const int32 Di[4] = { -1, -1, 0, 1 }, Dj[4] = { 0, -1, -1, -1 };
		auto Relax = [&](int32 i, int32 j, int32 Sign)
		{
			const int32 K = j * Stride + i;
			// A road above a deeper one (a service road beside a sunk freeway) stands on a wall, not a bank:
			// its ground stays under it, and the lower road's bank does not run on beneath it.
			if (Held && (*Held)[K]) return;
			for (int32 n = 0; n < 4; ++n)
			{
				const int32 Ni = i + Sign * Di[n], Nj = j + Sign * Dj[n];
				if (Ni < 0 || Nj < 0 || Ni > N || Nj > N) continue;
				const int32 M = Nj * Stride + Ni;
				const float D = (Di[n] != 0 && Dj[n] != 0) ? Diag : Step;
				Cap[K] = FMath::Min(Cap[K], Cap[M] + D);
			}
		};
		for (int32 Pass = 0; Pass < 2; ++Pass)
		{
			for (int32 j = 0; j <= N; ++j) for (int32 i = 0; i <= N; ++i) Relax(i, j, 1);
			for (int32 j = N; j >= 0; --j) for (int32 i = N; i >= 0; --i) Relax(i, j, -1);
		}
		int32 Changed = 0;
		for (int32 j = 1; j < N; ++j)
		for (int32 i = 1; i < N; ++i)
		{
			const int32 K = j * Stride + i;
			if (Heights[K] > Cap[K] && !(Held && (*Held)[K])) { Heights[K] = Cap[K]; ++Changed; }
		}
		return Changed;
	}

	void UnfoldLine(TArray<FVector2d>& Line, const TArray<FVector2d>& Tangents)
	{
		Unfold(Line, Tangents);
	}

	FVector2d TextureAnchorM(const FIntPoint& Tile, double TileSizeM, double PeriodM)
	{
		return FVector2d(FMath::Fmod(static_cast<double>(Tile.X) * TileSizeM, PeriodM), FMath::Fmod(static_cast<double>(Tile.Y) * TileSizeM, PeriodM));
	}

	TArray<FOsdsSeamEnd> NeighbourContracts(const FIntPoint& Tile, double TileSizeM, TFunctionRef<const FOsdsTileBuild*(const FIntPoint&)> Find)
	{
		TArray<FOsdsSeamEnd> Out;
		for (const FIntPoint Step : { FIntPoint(1, 0), FIntPoint(-1, 0), FIntPoint(0, 1), FIntPoint(0, -1) })
		{
			const FOsdsTileBuild* Other = Find(Tile + Step);
			if (!Other) continue;
			const FVector2d Shift(Step.X * TileSizeM, Step.Y * TileSizeM);
			for (FOsdsSeamEnd End : Other->SeamEnds)
			{
				End.P += Shift;
				// Only the neighbour's ends on the shared edge.
				const bool bShared = Step.X == 1 ? FMath::Abs(End.P.X - TileSizeM) < 1e-3
					: Step.X == -1 ? FMath::Abs(End.P.X) < 1e-3
					: Step.Y == 1 ? FMath::Abs(End.P.Y - TileSizeM) < 1e-3
					: FMath::Abs(End.P.Y) < 1e-3;
				if (bShared) Out.Add(End);
			}
		}
		return Out;
	}

	FOsdsBorderCheck CheckBorder(const FOsdsTileBuild& A, const FOsdsTileBuild& B)
	{
		FOsdsBorderCheck Out;
		const FIntPoint Step = B.Tile - A.Tile;
		if (FMath::Abs(Step.X) + FMath::Abs(Step.Y) != 1) return Out;
		const double Side = A.TileSizeM;
		const FVector2d Shift(Step.X * Side, Step.Y * Side); // from B's metres to A's
		TArray<FOsdsSeamEnd> Ours = NeighbourContracts(B.Tile, Side, [&A](const FIntPoint& T) -> const FOsdsTileBuild* { return T == A.Tile ? &A : nullptr; });
		for (FOsdsSeamEnd& End : Ours) End.P += Shift;
		const TArray<FOsdsSeamEnd> Theirs = NeighbourContracts(A.Tile, Side, [&B](const FIntPoint& T) -> const FOsdsTileBuild* { return T == B.Tile ? &B : nullptr; });
		Out.Ends = FOsdsRoadNetwork::CheckSeams(Ours, Theirs);

		// How far apart sideways the roads that meet lie. The same rule pairs them, one of theirs at a time in the same order;
		// the end of ours that is no longer alone after it is the one it met.
		TArray<FOsdsSeamEnd> Rest = Ours;
		for (const FOsdsSeamEnd& N : Theirs)
		{
			const FOsdsSeamCheck One = FOsdsRoadNetwork::CheckSeams(Rest, { N });
			if (One.Met == 0) continue;
			int32 Pick = 0;
			while (Pick < One.AloneOwn.Num() && One.AloneOwn[Pick].P == Rest[Pick].P && One.AloneOwn[Pick].T == Rest[Pick].T && One.AloneOwn[Pick].HalfW == Rest[Pick].HalfW) ++Pick;
			const FOsdsSeamEnd O = Rest[Pick];
			Rest.RemoveAt(Pick);
			// Across each road, on one and the same hand whichever way its stations run.
			const FVector2d AcrossO = FVector2d(-O.T.Y, O.T.X) * O.HalfW;
			const FVector2d AcrossN = FVector2d(-N.T.Y, N.T.X) * (FVector2d::DotProduct(O.T, N.T) >= 0.0 ? N.HalfW : -N.HalfW);
			Out.WorstMiddleM = FMath::Max(Out.WorstMiddleM, FVector2d::Distance(O.P, N.P));
			const double Gap = FMath::Max(FVector2d::Distance(O.P + AcrossO, N.P + AcrossN), FVector2d::Distance(O.P - AcrossO, N.P - AcrossN));
			if (Gap > Out.WorstSideM) { Out.WorstSideM = Gap; Out.WorstSideP = O.P; }
		}

		// A height of one tile's road against what the other draws at P (its own metres): its road on that level, else its ground.
		// An edge over the other's ground may lie proud of it, as a road's edge does everywhere; ground over the road is a fault.
		auto Against = [&](const FOsdsTileBuild& Other, const FVector2d& P, double Z, bool bEnd)
		{
			constexpr double LevelM = 1.5; // StandingHeightAt's window
			FOsdsRoadHit Hit;
			double Gap = 0.0;
			if (Other.Roads.FindCarriageway(P, Hit, INDEX_NONE, 0.0, MIN_int32, Z, LevelM, LevelM)) Gap = FMath::Abs(Hit.Height - Z);
			else if (Other.TerrainN > 0)
			{
				const double Ground = Other.TerrainHeightAt(P) - Z;
				Gap = bEnd ? FMath::Abs(Ground) : FMath::Max(0.0, Ground);
			}
			if (Gap > Out.WorstLooseM) { Out.WorstLooseM = Gap; Out.WorstLooseP = &Other == &A ? P : P + Shift; }
		};
		for (const FOsdsSeamEnd& End : Out.Ends.AloneOwn) Against(B, End.P - Shift, End.HC, true);
		for (const FOsdsSeamEnd& End : Out.Ends.AloneNeighbour) Against(A, End.P, End.HC, true);
		Out.Alone = Out.Ends.AloneOwn.Num() + Out.Ends.AloneNeighbour.Num();

		const FBox2d Tile(FVector2d::ZeroVector, FVector2d(Side, Side));
		auto Along = [&](const FOsdsTileBuild& From, const FOsdsTileBuild& Other, const FVector2d& ToOther)
		{
			for (const FOsdsRibbon& Ribbon : From.Roads.Ribbons)
			for (const FOsdsRibbonStation& St : Ribbon.St)
			{
				// A road that ends on an edge is met by its ends; its last metres may hang over at a slant.
				if ((Ribbon.bStartOnBoundary && St.S - Ribbon.St[0].S < 15.0) || (Ribbon.bEndOnBoundary && Ribbon.St.Last().S - St.S < 15.0)) continue;
				for (const int32 c : { 0, 4 })
				{
					const FVector2d P = St.C + St.R * (FOsdsRibbonStation::ColumnOffset(c) * St.HalfW) + ToOther;
					if (!Tile.IsInside(P)) continue;
					++Out.Over;
					Against(Other, P, St.Column(c), false);
				}
			}
		};
		Along(A, B, FVector2d::ZeroVector - Shift);
		Along(B, A, Shift);

		// The ground on the shared edge, corners too.
		const int32 N = A.TerrainN, Stride = N + 1;
		if (N > 0 && B.TerrainN == N && A.TerrainHeights.Num() == Stride * Stride && B.TerrainHeights.Num() == Stride * Stride)
		{
			for (int32 k = 0; k <= N; ++k)
			{
				const FIntPoint Pa(Step.X > 0 ? N : Step.X < 0 ? 0 : k, Step.Y > 0 ? N : Step.Y < 0 ? 0 : k);
				const FIntPoint Pb(Step.X > 0 ? 0 : Step.X < 0 ? N : k, Step.Y > 0 ? 0 : Step.Y < 0 ? N : k);
				const double Gap = FMath::Abs(static_cast<double>(A.TerrainHeights[Pa.Y * Stride + Pa.X]) - B.TerrainHeights[Pb.Y * Stride + Pb.X]);
				if (Gap > Out.WorstGroundM) { Out.WorstGroundM = Gap; Out.WorstGroundP = FVector2d(Pa.X, Pa.Y) * (Side / N); }
			}
		}
		return Out;
	}

	/**
	 * Concrete or asphalt, from the zoom-14 aerial photograph under the carriageway (generative-realism
	 * loop 3): portland-cement concrete photographs light and grey from above (sRGB about 150-210),
	 * asphalt dark (60-120) until it is very old; OpenFreeMap's tiles carry only paved or unpaved.
	 * Samples the middle half of the carriageway at each station and takes the median, so paint,
	 * cars and tree shadows move it little. A bright photograph lifts every road at once (it made asphalt
	 * streets of Miami Beach and Marietta concrete, 4.2), so a concrete road must also stand out from the
	 * tile's ordinary road. Thresholds (estimate): linear luminance above 0.28 and 1.4 times the middle
	 * road's, chroma below 0.25, on at least 8 samples. -OsdsNoConcreteRead turns it off.
	 */
	bool PavementSeen(const FOsdsRibbon& Ribbon, const FIntPoint& Id, double Side, const FOsdsAerialImage* Photo, float& OutL, float& OutChroma)
	{
		static const bool bOff = FParse::Param(FCommandLine::Get(), TEXT("OsdsNoConcreteRead"));
		if (bOff || !Photo || Photo->Width <= 0 || Photo->Pixels.Num() != Photo->Width * Photo->Height) return false;
		const FIntPoint Z14 = OsdsGeo::AerialTileOf(Id);
		const FVector2d CellUnit(Id.X - Z14.X * 4, Id.Y - Z14.Y * 4);
		TArray<float> Ls, Cs;
		for (const FOsdsRibbonStation& St : Ribbon.St)
		{
			for (const double Across : { -0.5, 0.0, 0.5 })
			{
				const FVector2d P = St.C + St.R * (Across * St.HalfW);
				if (P.X < 0.0 || P.Y < 0.0 || P.X > Side || P.Y > Side) continue;
				const int32 X = FMath::FloorToInt((P.X / Side + CellUnit.X) / 4.0 * Photo->Width);
				const int32 Y = FMath::FloorToInt((P.Y / Side + CellUnit.Y) / 4.0 * Photo->Height);
				if (X < 0 || Y < 0 || X >= Photo->Width || Y >= Photo->Height) continue;
				const FLinearColor C = FLinearColor::FromSRGBColor(Photo->Pixels[Y * Photo->Width + X]);
				const float L = 0.2126f * C.R + 0.7152f * C.G + 0.0722f * C.B;
				Ls.Add(L);
				Cs.Add((FMath::Max3(C.R, C.G, C.B) - FMath::Min3(C.R, C.G, C.B)) / FMath::Max(L, 0.02f));
			}
		}
		if (Ls.Num() < 8) return false;
		Ls.Sort(); Cs.Sort();
		OutL = Ls[Ls.Num() / 2];
		OutChroma = Cs[Cs.Num() / 2];
		return true;
	}

	/** A carriageway's vertices in the asphalt layer: Columns per station from FirstVertex (five; nine on an oval's ground). */
	struct FRibbonVerts { int32 Ribbon = 0; int32 FirstVertex = 0; int32 Stations = 0; int32 Columns = 5; };

	/**
	 * What a tyre stands on, per face of the asphalt and the concrete layer (FOsdsTileBuild::AsphaltSurface,
	 * ConcreteSurface; data/physics/surfaces.json): a race track's asphalt or concrete (vertex alpha), a gravel road
	 * (vertex R), a concrete pavement seen in the photograph (alpha 0.85), else the map's surface=* and smoothness=*
	 * of the 32 m cell the station lies in (OsdsCellContext). A road the map calls concrete is drawn as concrete too
	 * (alpha 0.85), so what is felt is what is seen. The race track's kerbs (KerbFaces of the concrete layer) are kerbs.
	 */
	void ClassifySurfaces(FOsdsTileBuild& B, const FOsdsRoadNetwork& Roads, const TArray<FRibbonVerts>& RibbonVerts, const FIntPoint& KerbFaces)
	{
		FOsdsMeshData& Asphalt = B.Layer(EOsdsTileLayer::Asphalt);
		const int32 Faces = Asphalt.Indices.Num() / 3;
		B.AsphaltSurface.Init(static_cast<uint8>(EOsdsSurfaceType::DenseAsphalt), Faces);
		const bool bColours = Asphalt.Colors.Num() == Asphalt.Positions.Num();
		const FOsdsTileContext* Context = B.Context.Get();
		// The type of each carriageway station, from its cell (one lookup per station, not per face).
		TArray<TArray<uint8>> StationType;
		StationType.SetNum(RibbonVerts.Num());
		for (int32 k = 0; k < RibbonVerts.Num(); ++k)
		{
			const FRibbonVerts& RV = RibbonVerts[k];
			const FOsdsRibbon& Ribbon = Roads.Ribbons[RV.Ribbon];
			TArray<uint8>& Types = StationType[k];
			Types.Init(static_cast<uint8>(Ribbon.bUnpaved ? EOsdsSurfaceType::Gravel : EOsdsSurfaceType::DenseAsphalt), RV.Stations);
			if (!Context || !Context->RibbonCells.IsValidIndex(RV.Ribbon)) continue;
			const FIntPoint Range = Context->RibbonCells[RV.Ribbon];
			int32 C = Range.X;
			for (int32 i = 0; i < RV.Stations && Ribbon.St.IsValidIndex(i); ++i)
			{
				const double S = Ribbon.St[i].S;
				while (C + 1 < Range.X + Range.Y && Context->Cells.IsValidIndex(C + 1) && Context->Cells[C].S1 < S) ++C;
				if (!Context->Cells.IsValidIndex(C) || C >= Range.X + Range.Y) break;
				const FOsdsCellContext& Cell = Context->Cells[C];
				const EOsdsSurfaceType T = OsdsSurfaces::FromOsm(Cell.bSurfaceMapped ? Cell.Surface.ToString() : FString(),
					Cell.Smoothness.IsNone() ? FString() : Cell.Smoothness.ToString(), Ribbon.Class, Ribbon.bUnpaved);
				Types[i] = static_cast<uint8>(T);
				// The map's concrete road is drawn as concrete (the asphalt shader's alpha 0.85), unless it is a track.
				if (T == EOsdsSurfaceType::ConcreteTined && bColours && !Ribbon.bTrack)
				{
					for (int32 c = 0; c < RV.Columns; ++c)
					{
						FLinearColor& V = Asphalt.Colors[RV.FirstVertex + i * RV.Columns + c];
						if (V.A > 0.95f && V.R < 0.5f) V.A = 0.85f;
					}
				}
			}
		}
		for (int32 F = 0; F < Faces; ++F)
		{
			const int32 V = Asphalt.Indices[3 * F];
			const FLinearColor Col = bColours ? Asphalt.Colors[V] : FLinearColor(0.f, 0.f, 0.f, 1.f);
			EOsdsSurfaceType T = EOsdsSurfaceType::DenseAsphalt;
			if (Col.A < 0.375f) T = EOsdsSurfaceType::TrackConcrete;
			else if (Col.A < 0.75f) T = EOsdsSurfaceType::TrackAsphalt;
			else
			{
				// The carriageway this vertex belongs to (records in vertex order).
				int32 Lo = 0, Hi = RibbonVerts.Num() - 1, Found = INDEX_NONE;
				while (Lo <= Hi)
				{
					const int32 Mid = (Lo + Hi) / 2;
					if (V < RibbonVerts[Mid].FirstVertex) Hi = Mid - 1;
					else if (V >= RibbonVerts[Mid].FirstVertex + RibbonVerts[Mid].Stations * RibbonVerts[Mid].Columns) Lo = Mid + 1;
					else { Found = Mid; break; }
				}
				const EOsdsSurfaceType Mapped = Found != INDEX_NONE ? static_cast<EOsdsSurfaceType>(StationType[Found][(V - RibbonVerts[Found].FirstVertex) / RibbonVerts[Found].Columns])
					: EOsdsSurfaceType::DenseAsphalt;
				const bool bLoose = Mapped == EOsdsSurfaceType::Gravel || Mapped == EOsdsSurfaceType::Dirt || Mapped == EOsdsSurfaceType::Grass;
				if (Col.R > 0.5f) T = bLoose ? Mapped : EOsdsSurfaceType::Gravel;
				else if (Col.A > 0.8f && Col.A < 0.9f) T = EOsdsSurfaceType::ConcreteTined;
				else T = bLoose ? EOsdsSurfaceType::DenseAsphalt : Mapped; // paved here (a shoulder, a junction) whatever the cell says
			}
			B.AsphaltSurface[F] = static_cast<uint8>(T);
		}
		const FOsdsMeshData& Concrete = B.Layer(EOsdsTileLayer::Concrete);
		const int32 ConcreteFaces = Concrete.Indices.Num() / 3;
		B.ConcreteSurface.Init(static_cast<uint8>(EOsdsSurfaceType::ConcreteGround), ConcreteFaces);
		for (int32 F = FMath::Max(KerbFaces.X, 0); F < FMath::Min(KerbFaces.Y, ConcreteFaces); ++F)
		{
			B.ConcreteSurface[F] = static_cast<uint8>(EOsdsSurfaceType::Kerb);
		}
	}

	/** Which ribbons are concrete, by index. */
	TArray<bool> ConcretePavements(const TArray<FOsdsRibbon>& Ribbons, const FIntPoint& Id, double Side, const FOsdsAerialImage* Photo)
	{
		TArray<bool> Out;
		Out.Init(false, Ribbons.Num());
		TArray<float> L, C, Sorted;
		L.Init(-1.f, Ribbons.Num()); C.Init(1.f, Ribbons.Num());
		for (int32 r = 0; r < Ribbons.Num(); ++r)
		{
			if (Ribbons[r].bUnpaved || Ribbons[r].bTrack || !PavementSeen(Ribbons[r], Id, Side, Photo, L[r], C[r])) continue;
			Sorted.Add(L[r]);
		}
		if (Sorted.Num() < 3) return Out; // nothing to compare with
		Sorted.Sort();
		const float Ordinary = Sorted[Sorted.Num() / 2];
		for (int32 r = 0; r < Ribbons.Num(); ++r) Out[r] = L[r] > 0.28f && L[r] > 1.4f * Ordinary && C[r] < 0.25f;
		return Out;
	}

	void MakeDrawn(FOsdsTileBuild& B, bool bDraw)
	{
		B.RenderSlots.Reset();
		B.MaskMips.Reset();
		B.RecipeMips.Reset();
		// The drawn mesh's GPU buffers, filled here so the game thread only uploads them.
		auto Meshes = [&B]()
		{
			TArray<const FOsdsMeshData*> Parts;
			for (int32 i = 0; i < static_cast<int32>(EOsdsTileLayer::Count); ++i)
			{
				// The water you can see into is a mesh of its own (below).
				if (i == static_cast<int32>(EOsdsTileLayer::Water) && !B.RealWater.IsEmpty()) continue;
				if (!B.Layers[i].IsEmpty())
				{
					Parts.Add(&B.Layers[i]);
					B.RenderSlots.Add(i);
				}
			}
			// Cables a car meets but Thin draws: kept for the collision, left out here.
			FOsdsMeshData& Solid = B.Layer(EOsdsTileLayer::Props);
			const bool bCables = !B.Thin.IsEmpty() && !Solid.IsEmpty();
			TArray<int32> Drawn;
			if (bCables)
			{
				Drawn = OsdsThin::DrawnTriangles(Solid);
				Swap(Drawn, Solid.Indices);
			}
			B.RenderData = MakeRenderData(Parts);
			if (bCables) Swap(Drawn, Solid.Indices);
			if (!B.RealWater.IsEmpty()) B.RealWaterData = MakeRenderData({ &B.RealWater }, false);
			if (!B.Thin.IsEmpty()) B.ThinData = MakeRenderData({ &B.Thin }, false);
			// The crowd's rake casts no shadow (the stand's own structure does) and stays out of ray tracing.
			if (B.RenderData.IsValid())
			{
				auto& Sections = B.RenderData->LODResources[0].Sections;
				for (int32 k = 0; k < B.RenderSlots.Num() && k < Sections.Num(); ++k)
				{
					if (B.RenderSlots[k] != static_cast<int32>(EOsdsTileLayer::Crowd)) continue;
					Sections[k].bCastShadow = false;
					Sections[k].bVisibleInRayTracing = false;
				}
			}
		};
		auto MaskPictures = [&B]()
		{
			// The ground mask's mip chain too, so the game thread only uploads it.
			UOsdsWorldResources::BuildMipChain(B.Mask, OsdsGroundMask::Size, OsdsGroundMask::Size, true, B.MaskMips);
		};
		auto RecipePictures = [&B]()
		{
			// The ground recipe (lab/look/tile-projector.md): wear, grime, litter and edge break-up per cell,
			// from what this build already placed. -OsdsNoGroundRecipe leaves it out (the shader then reads blank).
			static const bool bNoRecipe = FParse::Param(FCommandLine::Get(), TEXT("OsdsNoGroundRecipe"));
			if (!bNoRecipe)
			{
				const double RecipeStart = FPlatformTime::Seconds();
				TArray<FColor> Recipe;
				OsdsGroundRecipe::Build(B, Recipe);
				UOsdsWorldResources::BuildMipChain(Recipe, OsdsGroundRecipe::Size, OsdsGroundRecipe::Size, true, B.RecipeMips); // sRGB as the mask (every material texture here is)
				B.RecipeMs = (FPlatformTime::Seconds() - RecipeStart) * 1000.0;
				static std::atomic<int32> Logged{0};
				if (Logged.fetch_add(1) < 12) UE_LOG(LogTemp, Display, TEXT("OsdsRecipe: %s %.1f ms"), *OsdsTileName(B.Tile), B.RecipeMs);
			}
		};
		// Side by side: none of the three reads what another writes (the meshes take the layers, the pictures the mask and the placements).
		if (bDraw) ParallelFor(3, [&](int32 Part) { if (Part == 0) Meshes(); else if (Part == 1) MaskPictures(); else RecipePictures(); });
		B.Parts.Lap(EOsdsBuildPart::Draw);

		// The road faces for the start pick, before an install empties the layers.
		B.RoadTops = MakeShared<const OsdsRoadCheck::FTopSurface, ESPMode::ThreadSafe>(B);

		B.Parts.Lap(EOsdsBuildPart::Tops);
	}

	TSharedRef<FOsdsTileBuild> Build(const FOsdsTileData& Source, double TileSizeM, const TArray<FOsdsSeamEnd>& NeighbourEnds, const FOsdsAerialImage* Aerial, const FOsdsAerialImage* RoofPhoto)
	{
		const double Started = FPlatformTime::Seconds();
		// Beside a banked oval the source ground itself is raised to its wall, before a road, a building or a stand reads it.
		FOsdsTileData Shelved;
		const FOsdsTileData& Data = ShelveOval(Source, TileSizeM, Shelved) ? Shelved : Source;
		TSharedRef<FOsdsTileBuild> Out = MakeShared<FOsdsTileBuild>();
		FOsdsTileBuild& B = *Out;
		B.Parts.Start(Started);
		B.Tile = Data.Id;
		B.TileSizeM = TileSizeM;
		B.AerialKey = Data.AerialKey;
		B.BuildingCount = Data.Buildings.Num();
		B.MapPlaces = Data.Places;
		B.Venue = OsdsTrackVenue::Prepare(Data, TileSizeM);
		const double Side = TileSizeM;
		using OsdsSeamWeb::EKind;
		OsdsSeamWeb::FInputs Web;
		const bool bWeb = OsdsSeamWeb::Enabled();

		// ---------------------------------------------------------------- ground mask
		const int32 MaskSize = OsdsGroundMask::Size;
		FCoverage Veg, Sand, Paved, Water, Lots;
		Veg.Init(MaskSize * 2); Sand.Init(MaskSize * 2); Paved.Init(MaskSize * 2); Water.Init(MaskSize * 2);
		for (const FOsdsLandPolygon& L : Data.Land)
		{
			if (bWeb && (L.Class == TEXT("parking") || L.Class == TEXT("plaza")))
			{
				if (!Lots.Size) Lots.Init(MaskSize * 2);
				Lots.FillPolygon(L.Rings);
			}
			if (IsVegetation(L)) Veg.FillPolygon(L.Rings);
			else if (IsSand(L)) Sand.FillPolygon(L.Rings);
			else if (OsdsWater::IsWet(OsdsWater::ReasonFor(L))) Water.FillPolygon(L.Rings);
		}
		for (const FOsdsPathRow& Path : Data.Pedestrian)
		{
			Paved.StrokeLine(Path.Points, FMath::Clamp(Path.WidthM, 1.0, 6.0) / Side);
		}
		B.Mask.SetNumUninitialized(MaskSize * MaskSize);
		if (Lots.Size) Web.LotCoverage.SetNumUninitialized(MaskSize * MaskSize);
		for (int32 y = 0; y < MaskSize; ++y)
		for (int32 x = 0; x < MaskSize; ++x)
		{
			B.Mask[y * MaskSize + x] = FColor(Veg.Down(x, y), Sand.Down(x, y), Paved.Down(x, y), Water.Down(x, y));
			if (Lots.Size) Web.LotCoverage[y * MaskSize + x] = Lots.Down(x, y);
		}

		B.Parts.Lap(EOsdsBuildPart::Mask);

		// ---------------------------------------------------------------- roads
		B.Roads.Build(Data, Side, NeighbourEnds);
		if (B.Venue.IsValid()) B.Roads.RacingNextDoor = OsdsTrackVenue::RacingNextDoor(*B.Venue);
		{
			// The ground on a tile's seam keeps the height both tiles share (no tile sees every road
			// near its edge), so a road that runs along or near a seam cannot press it down: the road
			// clears it instead. Where a carriageway lies within a cell and a half of the seam, its
			// surface stays 5 cm over that shared ground, lifted on a 15 m ease along the road. Not at a
			// road's own seam ends (their contract) and not where another road joins or crosses within
			// 2 m (the junction made the two one surface: lifting one apart broke a Miami crossing).
			// On a banked oval the ground on the seam is held against the oval's surface there, not against the road's height up
			// to a cell and a half further down the bank: the shelf outside the wall is as high as the top edge, and measured
			// from lower down it lifted Kansas's lap 0.43 m off the oval (4.3). A column that hangs out over the seam meets this
			// tile's ground on the seam only, so it is held there too: with the low side out, a lap 4.7 m over would rise 0.7 m.
			const int32 SeamN = FineCells(Data, Side);
			const double Band = 1.5 * Side / FMath::Max(SeamN, 1);
			for (int32 r = 0; r < B.Roads.Ribbons.Num(); ++r)
			{
				FOsdsRibbon& Ribbon = B.Roads.Ribbons[r];
				const int32 NS = Ribbon.St.Num();
				TArray<double> Need;
				Need.Init(0.0, NS);
				TArray<bool> Joined;
				Joined.Init(false, NS);
				bool bAny = false;
				for (int32 k = 0; k < NS; ++k)
				{
					const FOsdsRibbonStation& St = Ribbon.St[k];
					if ((Ribbon.bStartOnBoundary && St.S - Ribbon.St[0].S < 15.0) || (Ribbon.bEndOnBoundary && Ribbon.St.Last().S - St.S < 15.0)) continue;
					for (int32 c = 0; c < 5 && !Joined[k]; ++c)
					{
						FOsdsRoadHit Other;
						Joined[k] = B.Roads.FindCarriageway(St.C + St.R * (FOsdsRibbonStation::ColumnOffset(c) * St.HalfW), Other, r, 2.0);
					}
					if (Joined[k]) continue;
					for (int32 c = 0; c < 5; ++c)
					{
						const double L = FOsdsRibbonStation::ColumnOffset(c) * St.HalfW;
						const FVector2d P = St.C + St.R * L;
						const double DX = FMath::Min(P.X, Side - P.X), DY = FMath::Min(P.Y, Side - P.Y);
						if (FMath::Min(DX, DY) > Band) continue;
						FVector2d Q = P;
						if (DX <= DY) Q.X = P.X < Side - P.X ? 0.0 : Side; else Q.Y = P.Y < Side - P.Y ? 0.0 : Side;
						Q = FVector2d(FMath::Clamp(Q.X, 0.0, Side), FMath::Clamp(Q.Y, 0.0, Side)); // past a corner: the corner
						double RoadAtQ = St.Height(L), ClearM = 0.05;
						if ((Ribbon.bTrack || Ribbon.bOnOval) && !St.bBridge)
						{
							double ZP = 0.0, WP = 0.0, ZQ = 0.0, WQ = 0.0;
							// From 0.9 a ribbon is on the oval's surface, or within a tenth of its own height off it (TakeOvalAgain starts there).
							if (B.Roads.OvalTakeAt(Ribbon, P, ZP, WP) && WP >= 0.9 && B.Roads.OvalTakeAt(Ribbon, Q, ZQ, WQ) && WQ >= 0.9)
							{
								RoadAtQ += ZQ - ZP;
								ClearM = 0.02; // a seam section's own clearance (SeamClearM); the shelf lies 3 cm under the top edge
							}
						}
						double Over = Data.HeightAtUnit(Q / Side) - RoadAtQ;
						if (FMath::Min(DX, DY) >= 0.0) Over = FMath::Max(Over, Data.HeightAtUnit(P / Side) - St.Height(L));
						const double Lift = Over + ClearM;
						if (Lift > Need[k]) { Need[k] = Lift; bAny = true; }
					}
				}
				if (!bAny) continue;
				TArray<double> Lift;
				Lift.Init(0.0, NS);
				for (int32 k = 0; k < NS; ++k)
				{
					if (Need[k] <= 0.0) continue;
					for (int32 m = 0; m < NS; ++m)
					{
						const double D = FMath::Abs(Ribbon.St[m].S - Ribbon.St[k].S);
						if (D >= 15.0) continue;
						Lift[m] = FMath::Max(Lift[m], Need[k] * (1.0 - FMath::SmoothStep(0.0, 1.0, D / 15.0)));
					}
				}
				for (int32 k = 0; k < NS; ++k)
				{
					FOsdsRibbonStation& St = Ribbon.St[k];
					if (Lift[k] <= 0.0 || Joined[k]) continue;
					double Keep = 1.0;
					// Eased to nothing at a joined station (the junction keeps the shared surface).
					for (int32 m = 0; m < NS; ++m) if (Joined[m]) Keep = FMath::Min(Keep, FMath::SmoothStep(0.0, 1.0, FMath::Abs(Ribbon.St[m].S - St.S) / 15.0));
					if (Ribbon.bStartOnBoundary) Keep = FMath::Min(Keep, FMath::SmoothStep(0.0, 1.0, (St.S - Ribbon.St[0].S) / 15.0));
					if (Ribbon.bEndOnBoundary) Keep = FMath::Min(Keep, FMath::SmoothStep(0.0, 1.0, (Ribbon.St.Last().S - St.S) / 15.0));
					const double Up = Lift[k] * Keep;
					St.Z += Up;
					for (int32 c = 0; c < 5; ++c) St.Column(c) += Up;
				}
			}
		}
		B.Roads.CollectSeamEnds(B.SeamEnds);
		const FOsdsRoadNetwork& Roads = B.Roads;
		B.StreetFrontM = PaveStreetFronts(Data, Roads, Side, B.Mask);
		if (OsdsMedians::IsOn())
		{
			B.MedianSideM = OsdsMedians::Find(B.Roads, Data, Side, [&](const FVector2d& P)
			{
				const int32 X = FMath::Clamp(FMath::FloorToInt(P.X / Side * Water.Size), 0, Water.Size - 1);
				const int32 Y = FMath::Clamp(FMath::FloorToInt(P.Y / Side * Water.Size), 0, Water.Size - 1);
				return Water.Bits[Y * Water.Size + X] != 0;
			});
			if (B.MedianSideM > 0.0) { UE_LOG(LogTemp, Display, TEXT("OSDS tile %d,%d: %.0f m of road side with a raised median"), Data.Id.X, Data.Id.Y, B.MedianSideM); }
		}
		// Parking lots and yards: from the map and the sharp photograph.
		if (OsdsGroundLots::IsOn())
		{
			const OsdsGroundLots::FPlace Place = OsdsGroundLots::MakePlace(Data, Side);
			const bool bSharp = RoofPhoto && RoofPhoto->Width == RoofPhoto->Height;
			TArray<uint8> Lot;
			const double Share = OsdsGroundLots::Find(bSharp ? RoofPhoto->Pixels : TArray<FColor>(), bSharp ? RoofPhoto->Width : 0, Place, Lot);
			OsdsGroundLots::Paint(Lot, Place, B.Mask);
			B.ParkingRings = Place.Bays;
			UE_LOG(LogTemp, Log, TEXT("Tile %s lots: %d mapped, %.1f %% of the tile paved%s"), *OsdsTileName(Data.Id), Place.Bays.Num(), Share * 100.0, bSharp ? TEXT("") : TEXT(" (no sharp photograph yet)"));
		}

		// What lies on the medians, and which flush edges meet paving: the map's lawns, the paving found above and the photograph's
		// green say it. Without the Seam Web both stay as they were.
		if (bWeb)
		{
			TArray<uint8> Green;
			if (RoofPhoto && RoofPhoto->Width == RoofPhoto->Height) OsdsGroundLots::Greens(RoofPhoto->Pixels, RoofPhoto->Width, Green);
			const double BedM = B.MedianSideM > 0.0 ? OsdsMedians::Dress(B.Roads, B.Mask, OsdsGroundMask::Size, Side, Green) : 0.0;
			B.PavedVergeM = OsdsMedians::PaveVerges(B.Roads, B.Mask, OsdsGroundMask::Size, Side, Green);
			if (B.MedianSideM > 0.0 || B.PavedVergeM > 0.0)
			{
				UE_LOG(LogTemp, Display, TEXT("OSDS tile %d,%d: %.0f m of the median sides planted, the rest paved; %.0f m of flush edge meets paving%s"),
					Data.Id.X, Data.Id.Y, BedM, B.PavedVergeM, Green.IsEmpty() ? TEXT(" (no sharp photograph)") : TEXT(""));
			}
		}

		B.Parts.Lap(EOsdsBuildPart::Roads);

		// ---------------------------------------------------------------- terrain grid
		const int32 N = FineCells(Data, Side);
		const double Cell = Side / N;
		B.TerrainN = N;
		const int32 Stride = N + 1;
		B.NaturalHeights.SetNumUninitialized(Stride * Stride);
		B.TerrainHeights.SetNumUninitialized(Stride * Stride);
		for (int32 j = 0; j <= N; ++j)
		for (int32 i = 0; i <= N; ++i)
		{
			B.NaturalHeights[j * Stride + i] = static_cast<float>(Data.HeightAtUnit(FVector2d(static_cast<double>(i) / N, static_cast<double>(j) / N)));
		}

		// Inland open water: a level per polygon (its low ground), ground lowered under it.
		struct FWaterBody { double Level; bool bSea; };
		TArray<FWaterBody> Bodies;
		TArray<int32> VertexBody; VertexBody.Init(INDEX_NONE, Stride * Stride);
		TArray<uint8> VertexWater; VertexWater.Init(0, Stride * Stride); // FOsdsTileBuild::WaterKinds
		for (const FOsdsLandPolygon& L : Data.Land)
		{
			if (!IsOpenWater(L)) continue;
			FCoverage Fill; Fill.Init(N + 1);
			// Vertex-centred fill: scale rings so pixel centres land on grid vertices.
			TArray<TArray<FVector2d>> Rings = L.Rings;
			for (TArray<FVector2d>& Ring : Rings) for (FVector2d& P : Ring) P = (P * N + FVector2d(0.5, 0.5)) / (N + 1);
			Fill.FillPolygon(Rings);
			TArray<float> Inside;
			for (int32 k = 0; k < Stride * Stride; ++k) if (Fill.Bits[k]) Inside.Add(B.NaturalHeights[k]);
			if (Inside.Num() == 0) continue;
			Inside.Sort();
			const bool bSea = IsSea(L);
			// One lake, one level, in every tile it crosses. The elevation model is hydro-flattened (USGS 3DEP: a
			// lake's surface is one flat height), so the most common height inside, to 0.1 m, is the lake's own and
			// the same whatever piece of it a tile holds. The low twentieth (the old rule) moved with the piece:
			// Lake Lloyd in Daytona's infield came out at a different height in each tile and sank out of sight.
			// Without a flat surface (a small pond, a river on a slope) the low twentieth still.
			double Level = Inside[Inside.Num() / 20] - 0.05;
			if (!bSea && Inside.Num() >= 12)
			{
				int32 Best = 0, BestAt = 0;
				for (int32 a = 0, b = 0; a < Inside.Num(); a = b)
				{
					const int32 Bin = FMath::FloorToInt(Inside[a] * 10.0);
					while (b < Inside.Num() && FMath::FloorToInt(Inside[b] * 10.0) == Bin) ++b;
					if (b - a > Best) { Best = b - a; BestAt = Bin; }
				}
				if (Best * 4 >= Inside.Num()) Level = BestAt / 10.0 - 0.05;
			}
			uint8 WaterKind = bSea ? 1 : 3;
			if (!bSea && (L.Class == TEXT("river") || L.Class == TEXT("stream")))
			{
				// It is heard when it is narrow (twice the area over the edge) and falls a metre or more in the tile (estimates).
				double Twice = 0.0, Edge = 0.0;
				for (const TArray<FVector2d>& Ring : L.Rings)
				{
					for (int32 i = 0, k = Ring.Num() - 1; i < Ring.Num(); k = i++)
					{
						Twice += Ring[k].X * Ring[i].Y - Ring[i].X * Ring[k].Y;
						Edge += FVector2d::Distance(Ring[k], Ring[i]);
					}
				}
				if (Edge > 0.0 && FMath::Abs(Twice) / Edge * Side <= 25.0 && Inside[Inside.Num() * 19 / 20] - Inside[Inside.Num() / 20] >= 1.f) WaterKind = 2;
			}
			if (bSea) Level = OceanLevelM;
			// Pieces of one water that touch in this tile (a multipolygon cut in parts) take the lowest level of them.
			int32 Body = INDEX_NONE;
			for (int32 k = 0; k < Stride * Stride && Body == INDEX_NONE; ++k)
			{
				if (!Fill.Bits[k]) continue;
				const int32 i = k % Stride, j = k / Stride;
				for (const FIntPoint O : { FIntPoint(1, 0), FIntPoint(-1, 0), FIntPoint(0, 1), FIntPoint(0, -1) })
				{
					const int32 ni = i + O.X, nj = j + O.Y;
					if (ni < 0 || nj < 0 || ni > N || nj > N) continue;
					const int32 Other = VertexBody[nj * Stride + ni];
					if (Other != INDEX_NONE && Bodies[Other].bSea == bSea) { Body = Other; break; }
				}
			}
			if (Body == INDEX_NONE) Body = Bodies.Add({ Level, bSea });
			else Bodies[Body].Level = FMath::Min(Bodies[Body].Level, Level);
			for (int32 k = 0; k < Stride * Stride; ++k) if (Fill.Bits[k]) { VertexBody[k] = Body; VertexWater[k] = WaterKind; }
		}

		// Open fields, for the birds of the grass.
		for (int32 Square = 0; Square < 16; ++Square)
		{
			const FVector2d Middle((Square % 4 + .5) / 4.0, (Square / 4 + .5) / 4.0);
			bool bField = false, bWood = false;
			for (const FOsdsLandPolygon& L : Data.Land)
			{
				if (L.Layer != TEXT("landcover")) continue;
				const bool bWoodHere = L.Class == TEXT("wood") || L.Class == TEXT("forest");
				if (!bWoodHere && L.Class != TEXT("farmland") && L.Class != TEXT("grass") && L.Class != TEXT("meadow")) continue;
				bool bIn = false;
				for (const TArray<FVector2d>& Ring : L.Rings)
				{
					for (int32 i = 0, k = Ring.Num() - 1; i < Ring.Num(); k = i++)
					{
						const FVector2d& Pa = Ring[i];
						const FVector2d& Pb = Ring[k];
						if ((Pa.Y > Middle.Y) != (Pb.Y > Middle.Y) && Middle.X < (Pb.X - Pa.X) * (Middle.Y - Pa.Y) / (Pb.Y - Pa.Y) + Pa.X) bIn = !bIn;
					}
				}
				if (bIn) (bWoodHere ? bWood : bField) = true;
			}
			if (bField && !bWood) B.FieldSquares |= static_cast<uint16>(1 << Square);
		}

		// The OSM road lines themselves (the tile data's rows), binned by 10 m: where no road ribbon
		// covers a point of a mapped carriageway (a ribbon trimmed short at a junction or a deck end, a
		// gap the network left), the ground there is still kept under the line's own centre height.
		struct FRowSeg { FVector2d A, B; double HalfW; };
		TArray<FRowSeg> RowSegs;
		TMultiMap<FIntPoint, int32> RowBins;
		for (const FOsdsRoadRow& MappedRow : Data.Roads)
		{
			if (MappedRow.bBridge) continue; // a deck's line is not the ground's
			for (int32 rk = 0; rk + 1 < MappedRow.Points.Num(); ++rk)
			{
				const FVector2d RA = MappedRow.Points[rk] * Side, RB = MappedRow.Points[rk + 1] * Side;
				const int32 RIdx = RowSegs.Add({ RA, RB, 0.5 * MappedRow.WidthM });
				const double RPad = 0.5 * MappedRow.WidthM + 1.0;
				for (int32 bx = FMath::FloorToInt((FMath::Min(RA.X, RB.X) - RPad) / 10.0); bx <= FMath::FloorToInt((FMath::Max(RA.X, RB.X) + RPad) / 10.0); ++bx)
				for (int32 by = FMath::FloorToInt((FMath::Min(RA.Y, RB.Y) - RPad) / 10.0); by <= FMath::FloorToInt((FMath::Max(RA.Y, RB.Y) + RPad) / 10.0); ++by)
				{
					RowBins.Add(FIntPoint(bx, by), RIdx);
				}
			}
		}
		auto NaturalAt = [&](const FVector2d& Q)
		{
			const double QX = FMath::Clamp(Q.X / Cell, 0.0, N - 1e-6), QY = FMath::Clamp(Q.Y / Cell, 0.0, N - 1e-6);
			const int32 I0 = FMath::FloorToInt(QX), J0 = FMath::FloorToInt(QY);
			const double Fx = QX - I0, Fy = QY - J0;
			auto G = [&](int32 Gi, int32 Gj) { return static_cast<double>(B.NaturalHeights[Gj * Stride + Gi]); };
			return FMath::Lerp(FMath::Lerp(G(I0, J0), G(I0 + 1, J0), Fx), FMath::Lerp(G(I0, J0 + 1), G(I0 + 1, J0 + 1), Fx), Fy);
		};

		// Transitions (ADR 0008): per ground vertex, how far it lies beyond the nearest road's built edge
		// (negative under the road and its shoulder) and which Transition row that road's side uses. One signed
		// distance drives the blend the ground shader paints (the shape comes from the same row in the conditioning
		// below). A function of world metres and the road's tags only, so both Tiles of a Seam compute the same.
		struct FTransitionAt { float D = 99.f; int8 Row = -1; };
		TArray<TPair<int32, int32>> BlendSegments;
		const bool bTransitions = !FParse::Param(FCommandLine::Get(), TEXT("OsdsNoTransitions"));
		auto TransitionAt = [&](const FVector2d& P)
		{
			FTransitionAt Best;
			if (!bTransitions) return Best;
			Roads.GatherSegments(P, 22.0, BlendSegments);
			for (const TPair<int32, int32>& Seg : BlendSegments)
			{
				const FOsdsRibbon& Ribbon = Roads.Ribbons[Seg.Key];
				if (Ribbon.St[Seg.Value].bBridge && Ribbon.St[Seg.Value + 1].bBridge) continue;
				const FOsdsRoadHit Hit = Roads.Project(Seg.Key, Seg.Value, P);
				const bool bFirst = Seg.Value == 0 && Hit.T <= 0.0;
				const bool bLast = Seg.Value + 2 == Ribbon.St.Num() && Hit.T >= 1.0;
				if (FMath::Abs(Hit.Along) > ((bFirst || bLast) ? 0.5 : 1.2)) continue;
				// Nothing beyond 14 m from the paved edge is in any row's reach: the largest built edge plus spill is about 8 m (estimate, with margin).
				if (FMath::Abs(Hit.Lateral) - Hit.HalfW > 14.0 || FMath::Abs(Hit.Lateral) - Hit.HalfW - 14.0 >= Best.D) continue;
				const int32 SideIndex = Hit.Lateral >= 0.0 ? 1 : 0;
				const FOsdsRibbonSide& RS = Ribbon.Sides[SideIndex];
				if (!RS.Edge.IsValidIndex(Seg.Value + 1) || (RS.Cut[Seg.Value] && RS.Cut[Seg.Value + 1])) continue;
				double OuterA, OuterHA, OuterB, OuterHB;
				Roads.OuterEdge(Seg.Key, Seg.Value, SideIndex, OuterA, OuterHA);
				Roads.OuterEdge(Seg.Key, Seg.Value + 1, SideIndex, OuterB, OuterHB);
				const double D = FMath::Abs(Hit.Lateral) - FMath::Lerp(OuterA, OuterB, Hit.T);
				if (D >= Best.D) continue;
				Best.D = static_cast<float>(D);
				// Nothing spills over a kerb's top or onto paving.
				Best.Row = RS.MedianAt(Seg.Value) > 0.0 || RS.PavedVergeAt(Seg.Value) ? int8(-1) : static_cast<int8>(OsdsTransitions::For(RS.Edge[Seg.Value], Ribbon));
			}
			return Best;
		};
		TArray<FTransitionAt> VertexTransition;
		VertexTransition.SetNum((N + 1) * (N + 1));
		const double TransitionStarted = FPlatformTime::Seconds();
		for (int32 j = 0; j <= N; ++j)
		for (int32 i = 0; i <= N; ++i) VertexTransition[j * Stride + i] = TransitionAt(FVector2d(i * Cell, j * Cell));
		B.TransitionMs = (FPlatformTime::Seconds() - TransitionStarted) * 1000.0;

		// Road conditioning: ground under every paved footprint sits just below it.
		const double EdgeReach = 1.42 * Cell; // a ground cell's diagonal
		TArray<TPair<int32, int32>> Segments;
		// Beside a race track that crosses a Seam the ground on the Seam is held down to its shoulder, as the ground a cell
		// further in is. Left at its natural height it stood up on the uphill side as a ridge one cell wide. Both Tiles must come
		// out the same, or a crack opens: on an edge where the neighbour's road ends are known, they alone count, as they did
		// for the neighbour. Two Tiles built at the same time each go by their own ends, which can lie a little apart where the
		// track bends or two map tiles meet (up to 0.4 m and 12 degrees in 151 crossings of the saved map): the reason the switch is off.
		TArray<FOsdsSeamEnd> SeamTracks;
		if (CVarSeamGround.GetValueOnAnyThread() != 0)
		{
			auto EdgeOf = [Side](const FVector2d& Q) { return FMath::Abs(Q.X) < 0.01 ? 0 : FMath::Abs(Q.X - Side) < 0.01 ? 1 : FMath::Abs(Q.Y) < 0.01 ? 2 : 3; };
			bool bTold[4] = { false, false, false, false };
			for (const FOsdsSeamEnd& E : NeighbourEnds) bTold[EdgeOf(E.P)] = true;
			SeamTracks = NeighbourEnds;
			for (const FOsdsSeamEnd& E : B.SeamEnds) if (!bTold[EdgeOf(E.P)]) SeamTracks.Add(E);
			SeamTracks.RemoveAll([](const FOsdsSeamEnd& E) { return E.bBridge; });
			if (!SeamTracks.ContainsByPredicate([](const FOsdsSeamEnd& E) { return E.bTrack; })) SeamTracks.Reset();
		}
		auto SeamHeight = [&](const FVector2d& P, double H)
		{
			const bool bX = P.X < 1e-6 || P.X > Side - 1e-6, bY = P.Y < 1e-6 || P.Y > Side - 1e-6;
			double OvalZ = 0.0, OvalW = 0.0;
			if (bX && bY) return H; // a corner: two of its four Tiles do not see this road
			if (Roads.OvalShelfAt(P, OvalZ, OvalW) || Roads.OvalApronAt(P, OvalZ, OvalW)) return H; // in the source ground already (ShelfGroundAt)
			constexpr double LevelM = 3.0;    // level this far past the shoulder: more than a ground cell (2.2 m)
			constexpr double CutSlope = 0.5;  // then up at 1:2, a common earth cut
			constexpr double ReachM = 18.0;   // back on the natural ground here, as the sections further in (estimate)
			double Low = H, Yield = 1.0;
			for (const FOsdsSeamEnd& E : SeamTracks)
			{
				if ((bX ? FMath::Abs(E.P.X - P.X) : FMath::Abs(E.P.Y - P.Y)) > 0.01) continue; // the same edge of the Tile
				// Square: 1 where the road crosses the edge at a right angle, 0 where it runs along it. Lateral: how far P lies
				// to the side of the road's own line (+ toward its right), whatever that angle is.
				const double Square = bX ? E.T.X : -E.T.Y;
				const double Lateral = (bX ? P.Y - E.P.Y : P.X - E.P.X) * Square;
				const double Past = FMath::Abs(Lateral) - E.HalfW - OsdsRoadSection::RuralShoulderM;
				if (!E.bTrack)
				{
					Yield = FMath::Min(Yield, Smooth01(Past / LevelM)); // another road's own ground
					continue;
				}
				if (Past >= ReachM) continue;
				const double EdgeH = Lateral > 0.0 ? E.HR : E.HL;
				// Under the lap 7 cm down, as deep as the network lifts a road clear of this ground (it looks only half a width
				// each way along the edge: at a slant the rest of the road had ground over it).
				const double Cap = Past < -OsdsRoadSection::RuralShoulderM
					? FMath::Lerp(E.HC, EdgeH, FMath::Abs(Lateral) / FMath::Max(E.HalfW, 0.01)) - OsdsRoadSection::RuralShoulderDropM - 0.02
					: EdgeH - OsdsRoadSection::RuralShoulderDropM - OuterGapM + CutSlope * FMath::Max(0.0, Past - LevelM);
				if (H <= Cap) continue;
				// Nothing for a track that runs nearly along the edge (under 20 degrees), all of it from 40 degrees on.
				const double Slant = Smooth01((FMath::Abs(Square) - 0.34) / 0.3);
				Low = FMath::Min(Low, FMath::Lerp(H, FMath::Lerp(Cap, H, SectionEndWeight(FMath::Max(Past, 0.0), ReachM)), Slant));
			}
			return FMath::Lerp(H, Low, Yield);
		};
		TBitArray<> UnderRoad(false, Stride * Stride); // the ground that carries a road, its shoulder and the cell beside it
		for (int32 j = 0; j <= N; ++j)
		for (int32 i = 0; i <= N; ++i)
		{
			const int32 K = j * Stride + i;
			double H = B.NaturalHeights[K];
			const FVector2d P(i * Cell, j * Cell);
			const bool bBoundary = i == 0 || j == 0 || i == N || j == N;
			// Water polygons are clipped from each tile's own vector source, so seam
			// vertices keep the shared ground (neighbours would disagree on the shore).
			if (VertexBody[K] != INDEX_NONE && !bBoundary)
			{
				H = FMath::Min(H, Bodies[VertexBody[K]].Level - 0.6);
			}
			// Seam vertices keep the ground both tiles share: no tile sees every road near
			// its edge (a road can run along it on one side only). Roads crossing a seam
			// are lifted just clear of that ground there instead (FOsdsRoadNetwork).
			if (bBoundary)
			{
				B.TerrainHeights[K] = static_cast<float>(SeamTracks.IsEmpty() ? H : SeamHeight(P, H));
				continue;
			}

			double InsideTarget = TNumericLimits<double>::Max();
			bool bInside = false;
			// The ground never stands over a carriageway: under every road ribbon, bridge or not, at
			// most the road's surface less 0.15 m (its thickness and a little), across the carriageway
			// (a deck 0.3 m past each edge, its parapet's foot). Under a bridge the ground otherwise keeps
			// its own height. A hillside stood over a carriageway at Bixby Creek's south end, 2026-11-15.
			double RoadCap = TNumericLimits<double>::Max();
			// ... and out to a ground cell's diagonal past the edge (at the edge's height), so that no
			// ground triangle touching a lane rises over it.
			double EdgeCap = TNumericLimits<double>::Max();
			// Under a raised median the ground follows the line from one paved edge to the other, whatever the elevation
			// model has there (a garage ramp's mouth lay as a 2 m pit in Michigan Avenue's).
			double MedianZ = TNumericLimits<double>::Max();
			bool bMedianBed = false;                              // it is planted, and the Seam Web leaves the ground itself in view there
			double DeckCap = TNumericLimits<double>::Max();       // EdgeCap's part under a deck, where the web cuts no ground
			double BestWeight = 0.0, BestTarget = H;

			const double Natural = H;
			// Outside a banked oval's top edge the source ground is the oval's shelf already (ShelveOval): the track's own
			// run-off shapes nothing there. Another road's ground still does, and no ground stands over a road (the caps below).
			double ShelfZ = 0.0, ShelfW = 0.0;
			const bool bShelf = Roads.OvalShelfAt(P, ShelfZ, ShelfW);
			double SectionDist = TNumericLimits<double>::Max(), SectionTarget = H;
			auto Consider = [&](double AbsL, double HalfW, double Outer, double Lowest, double OuterH, double Along, const FOsdsTransition* Transition = nullptr, bool bUnpaved = false)
			{
				// Beyond a rural shoulder, the nearest road's cross-section shapes the ground. It must be back on
				// the natural ground before the segment search's sure reach (SearchM from the centre line): past
				// it the search finds a road only where a bin happens to hold it, so a section reaching further
				// stopped on the bins' staircase, a saw-tooth ridge along the bank (Laguna Seca's run-off, 20 m
				// past a 7.7 m edge, 2026-12-12).
				const double Reach = Transition ? SectionReach(*Transition, Outer, Cell) : 0.0;
				if (Transition && AbsL > Outer && Along <= 0.0 && AbsL - Outer < Reach)
				{
					const double D = AbsL - Outer;
					if (D < SectionDist)
					{
						SectionDist = D;
						// The far end blends back to the natural ground, so a cut into a steep hill or a
						// fill over a deep valley never ends in a cliff at the edge of the search.
						const double EndW = SectionEndWeight(D, Reach);
						const double Base = OuterH - OuterGapM;
						// Gravel roads meet the existing verge with cut and fill where needed.
						// Creating a ditch even in flat source terrain dug a trough across the Princeton Road pull-off.
						const double Graded = bUnpaved
							? FMath::Clamp(Natural, Base - D / Transition->FillSlopeRun, Base + D / Transition->ForeslopeRun)
							: RuralSection(D, Base, Natural, *Transition);
						SectionTarget = FMath::Lerp(Graded, Natural, EndW);
					}
					return;
				}
				const double RampStart = Outer - OuterRampM;
				const double InTarget = AbsL <= RampStart ? Lowest - UnderDepthM
					: FMath::Lerp(Lowest - UnderDepthM, OuterH - OuterGapM, (AbsL - RampStart) / OuterRampM);
				const double AlongW = 1.0 - Smooth01(FMath::Max(Along, 0.0) / EndFadeM);
				if (AbsL <= Outer && Along <= 0.0)
				{
					bInside = true;
					InsideTarget = FMath::Min(InsideTarget, InTarget);
					return;
				}
				const double LatW = AbsL <= Outer ? 1.0 : 1.0 - Smooth01((AbsL - Outer) / FadeM);
				const double W = LatW * AlongW;
				const double Target = AbsL <= Outer ? InTarget : OuterH - OuterGapM;
				if (W > BestWeight) { BestWeight = W; BestTarget = Target; }
			};

			for (const FOsdsRoadPad& Pad : Roads.Pads)
			{
				const double R = Pad.RadiusAt(P);
				const double D = FVector2d::Distance(P, Pad.Centre);
				if (D > R + FadeM) continue;
				Consider(D, R, R, Pad.Height, Pad.Height, 0.0);
			}
			{
				Roads.GatherSegments(P, SearchM, Segments);
				for (const TPair<int32, int32>& Seg : Segments)
				{
					const FOsdsRibbon& Ribbon = Roads.Ribbons[Seg.Key];
					// Under a bridge the ground stays where it is: the river, the road or the valley below.
					if (Ribbon.St[Seg.Value].bBridge && Ribbon.St[Seg.Value + 1].bBridge)
					{
						const FOsdsRoadHit Under = Roads.Project(Seg.Key, Seg.Value, P);
						// Along: on a curve the station normals are not square to the chord, so a point off the
						// centre line shows some Along even inside the segment (Bixby's south deck end: 0.1-0.3 m);
						// 1.2 m, as the conditioning below.
						if (FMath::Abs(Under.Along) <= 1.2 && FMath::Abs(Under.Lateral) <= Under.HalfW + 0.3) RoadCap = FMath::Min(RoadCap, Under.Height - 0.15);
						else if (FMath::Abs(Under.Along) <= 1.2 && FMath::Abs(Under.Lateral) <= Under.HalfW + EdgeReach) { EdgeCap = FMath::Min(EdgeCap, Under.Height - 0.15); DeckCap = FMath::Min(DeckCap, Under.Height - 0.15); }
						continue;
					}
					const FOsdsRoadHit Hit = Roads.Project(Seg.Key, Seg.Value, P);
					const bool bFirst = Seg.Value == 0 && Hit.T <= 0.0;
					const bool bLast = Seg.Value + 2 == Ribbon.St.Num() && Hit.T >= 1.0;
					double Along = 0.0;
					if (bFirst || bLast)
					{
						Along = FMath::Abs(Hit.Along) - 0.01;
						const bool bOpenEnd = bFirst ? Ribbon.bStartOnBoundary : Ribbon.bEndOnBoundary;
						if (bOpenEnd) Along = FMath::Abs(Hit.Along) > 0.5 ? 1e9 : 0.0;
					}
					else if (FMath::Abs(Hit.Along) > 1.2)
					{
						continue;
					}
					const int32 SideIndex = Hit.Lateral >= 0.0 ? 1 : 0;
					double OuterA, OuterHA, OuterB, OuterHB;
					Roads.OuterEdge(Seg.Key, Seg.Value, SideIndex, OuterA, OuterHA);
					Roads.OuterEdge(Seg.Key, Seg.Value + 1, SideIndex, OuterB, OuterHB);
					// A cut side (another road's carriageway) only reaches its paved edge.
					if (Ribbon.Sides[SideIndex].Cut[Seg.Value] && Ribbon.Sides[SideIndex].Cut[Seg.Value + 1])
					{
						OuterA = Ribbon.St[Seg.Value].HalfW; OuterB = Ribbon.St[Seg.Value + 1].HalfW;
					}
					const double Outer = FMath::Lerp(OuterA, OuterB, Hit.T);
					const double OuterH = FMath::Lerp(OuterHA, OuterHB, Hit.T);
					const double Lowest = FMath::Min(Roads.LowestSurface(Seg.Key, Seg.Value), Roads.LowestSurface(Seg.Key, Seg.Value + 1));
					const bool bRural = !Ribbon.bService && Ribbon.Sides[SideIndex].Edge.IsValidIndex(Seg.Value)
						&& Ribbon.Sides[SideIndex].Edge[Seg.Value] == EOsdsRoadEdge::Rural && !Ribbon.Sides[SideIndex].Cut[Seg.Value];
					if (!(bShelf && Ribbon.bTrack && FMath::Abs(Hit.Lateral) > Outer)) Consider(FMath::Abs(Hit.Lateral), Hit.HalfW, Outer, Lowest, OuterH, Along,
						bRural ? &OsdsTransitions::Get(OsdsTransitions::For(EOsdsRoadEdge::Rural, Ribbon)) : nullptr, Ribbon.bUnpaved);
					if (Along <= 0.0 && FMath::Abs(Hit.Along) <= 1.2)
					{
						if (FMath::Abs(Hit.Lateral) <= Hit.HalfW) RoadCap = FMath::Min(RoadCap, Hit.Height - UnderDepthM);
						else if (FMath::Abs(Hit.Lateral) <= Hit.HalfW + EdgeReach) EdgeCap = FMath::Min(EdgeCap, Hit.Height - UnderDepthM);
						const FOsdsRibbonSide& MS = Ribbon.Sides[SideIndex];
						const double Off = FMath::Abs(Hit.Lateral) - Hit.HalfW;
						if (Off > 0.0 && MS.MedianAt(Seg.Value) > 0.0 && MS.MedianAt(Seg.Value + 1) > 0.0)
						{
							const double Gap = FMath::Lerp(MS.MedianAt(Seg.Value), MS.MedianAt(Seg.Value + 1), Hit.T);
							const double Far = FMath::Lerp(static_cast<double>(MS.MedianFarH[Seg.Value]), static_cast<double>(MS.MedianFarH[Seg.Value + 1]), Hit.T);
							if (Off <= 0.5 * Gap + 0.5 * Cell && Off < Gap)
							{
								MedianZ = FMath::Min(MedianZ, OsdsMedians::LineAt(Hit.Height, Far, Gap, Off) + OsdsMedians::TopM - OsdsMedians::GroundUnderM);
								bMedianBed |= bWeb && MS.MedianBed.IsValidIndex(Seg.Value + 1) && FMath::Max(MS.MedianBed[Seg.Value], MS.MedianBed[Seg.Value + 1]) > 0.f;
							}
						}
					}
					else if ((bFirst || bLast) && Along > 0.0 && Along <= EdgeReach && FMath::Abs(Hit.Lateral) <= Hit.HalfW + EdgeReach)
					{
						// Just past a road's closed end (a driveway, a service road): the ground cell whose
						// triangle reaches back over the end is held at the end's height too (0.27 m of
						// ground over a service road's end at Doraville).
						EdgeCap = FMath::Min(EdgeCap, Hit.Height - UnderDepthM);
					}
				}
			}

			UnderRoad[K] = bInside || EdgeCap < TNumericLimits<double>::Max();
			if (bInside) H = InsideTarget;
			else if (SectionDist < TNumericLimits<double>::Max()) H = SectionTarget;
			else if (BestWeight > 0.0) H = FMath::Lerp(H, BestTarget, BestWeight);
			// Inside a banked oval's bottom edge the ground is the apron: at the oval's one surface, as the
			// racing, apron and pit ribbons there are, so the strips between them meet both with no dip
			// (Bristol turn 3: pit lane, 1.5 m of ground 0.13 m low, then the racing ribbon's edge).
			double ApronZ = 0.0, ApronW = 0.0;
			const bool bApron = Roads.OvalApronAt(P, ApronZ, ApronW);
			if (bApron)
			{
				H = FMath::Lerp(H, ApronZ - ApronUnderM, ApronW);
				if (ApronW >= 0.5) { UnderRoad[K] = true; EdgeCap = TNumericLimits<double>::Max(); }
			}
			if (bShelf && ShelfW >= 0.5) UnderRoad[K] = true; // no bank is cut back into the shelf from under the track
			if (MedianZ < TNumericLimits<double>::Max() && !bInside)
			{
				// A bed is this ground: just under the kerb's top, not in a trench along each kerb (the edge cap keeps ground off the
				// lanes, and the web cuts away all that lies on them).
				if (bMedianBed) { MedianZ += OsdsMedians::GroundUnderM - OsdsMedians::BedUnderM; EdgeCap = DeckCap; }
				H = MedianZ;
				UnderRoad[K] = true;
			}
			H = FMath::Min(H, RoadCap);
			// The lower lane wins where two carriageways' footprints overlap within a cell (a motorway's
			// two directions at different heights, a ramp, a driveway): ground over a lane stops a car,
			// ground a little under the higher road's shoulder is hidden by that road's own surface.
			H = FMath::Min(H, EdgeCap);
			if (RoadCap == TNumericLimits<double>::Max() && !bInside && !bMedianBed) // a bed lies between two roads that are built
			{
				// No ribbon here: the mapped line's own carriageway, at the ground of its centre line.
				TArray<int32> RowNear;
				RowBins.MultiFind(FIntPoint(FMath::FloorToInt(P.X / 10.0), FMath::FloorToInt(P.Y / 10.0)), RowNear);
				for (const int32 RowIdx : RowNear)
				{
					const FRowSeg& Sg = RowSegs[RowIdx];
					const FVector2d RD = Sg.B - Sg.A;
					const double RL2 = RD.SizeSquared();
					if (RL2 < 1e-6) continue;
					const double RT = FVector2d::DotProduct(P - Sg.A, RD) / RL2;
					if (RT < 0.0 || RT > 1.0) continue;
					const FVector2d RQ = Sg.A + RD * RT;
					if (FVector2d::Distance(P, RQ) > Sg.HalfW) continue;
					H = FMath::Min(H, NaturalAt(RQ) - UnderDepthM);
				}
			}
			if (FMath::Abs(H - B.NaturalHeights[K]) > 0.001) ++B.ConditionedVertices;
			B.TerrainHeights[K] = static_cast<float>(H);
		}
		B.ConditionedVertices += OsdsTileBuilder::LimitBankSlopes(B.TerrainHeights, B.NaturalHeights, N, Cell, &UnderRoad);

		// ---------------------------------------------------------------- terrain mesh
		struct FBedWall { FVector P[4]; FVector Out; };
		TArray<FBedWall> BedWalls; // added once the roads have been cut into the ground (OsdsSeamWeb works on faces seen from above)
		const bool bRealWater = Bodies.Num() > 0 && OsdsRealWater::IsOn();
		const TArray<float> GroundShore = bRealWater ? OsdsRealWater::ShoreDistance(Data, Side, N, 4.0) : TArray<float>();
		// The drawn ground. On the tile's border the shared heights stay as they are (roads and neighbours read them), but in water
		// you can see into they would stand as a ridge along every border: with water on both sides the drawn bed goes under them too.
		// Not beside a road that crosses the border on the ground: its bank stands on those heights. The ends one tile told the other
		// count for both (as in SeamTracks above), so both leave the same corners alone.
		TArray<FOsdsSeamEnd> Banks;
		if (bRealWater)
		{
			auto EdgeOf = [Side](const FVector2d& Q) { return FMath::Abs(Q.X) < 0.01 ? 0 : FMath::Abs(Q.X - Side) < 0.01 ? 1 : FMath::Abs(Q.Y) < 0.01 ? 2 : 3; };
			bool bTold[4] = { false, false, false, false };
			for (const FOsdsSeamEnd& E : NeighbourEnds) bTold[EdgeOf(E.P)] = true;
			Banks = NeighbourEnds;
			for (const FOsdsSeamEnd& E : B.SeamEnds) if (!bTold[EdgeOf(E.P)]) Banks.Add(E);
			Banks.RemoveAll([](const FOsdsSeamEnd& E) { return E.bBridge; });
		}
		auto OnBank = [&](const FVector2d& P)
		{
			constexpr double BankM = 6.0; // shoulder, bank and a ground cell (estimate)
			for (const FOsdsSeamEnd& E : Banks)
			{
				const bool bAlongY = FMath::Abs(P.X - E.P.X) < 0.01 && (E.P.X < 0.01 || E.P.X > Side - 0.01);
				const bool bAlongX = FMath::Abs(P.Y - E.P.Y) < 0.01 && (E.P.Y < 0.01 || E.P.Y > Side - 0.01);
				if (!bAlongX && !bAlongY) continue;
				const double Square = FMath::Max(FMath::Abs(bAlongY ? E.T.X : E.T.Y), 0.3);
				if (FVector2d::Distance(P, E.P) <= (E.HalfW + BankM) / Square) return true;
			}
			return false;
		};
		auto DrawnHeight = [&](int32 i, int32 j) -> double
		{
			const int32 K = j * Stride + i;
			const double H = B.TerrainHeights[K];
			const bool bSideX = i == 0 || i == N, bSideY = j == 0 || j == N;
			if (!bRealWater || !(bSideX || bSideY) || VertexBody[K] == INDEX_NONE) return H;
			auto Wet = [&](int32 I, int32 J) { return I < 0 || J < 0 || I > N || J > N || VertexBody[J * Stride + I] != INDEX_NONE; };
			if (bSideX && !(Wet(i, j - 1) && Wet(i, j + 1))) return H;
			if (bSideY && !(Wet(i - 1, j) && Wet(i + 1, j))) return H;
			if (OnBank(FVector2d(i * Cell, j * Cell))) return H;
			return FMath::Min(H, Bodies[VertexBody[K]].Level - OsdsRealWater::BedM);
		};
		{
			FOsdsMeshData& Mesh = B.Layer(EOsdsTileLayer::Terrain);
			Mesh.Positions.Reserve(Stride * Stride);
			B.MinHeightM = TNumericLimits<double>::Max();
			B.MaxHeightM = TNumericLimits<double>::Lowest();
			for (int32 j = 0; j <= N; ++j)
			for (int32 i = 0; i <= N; ++i)
			{
				const double H = DrawnHeight(i, j);
				B.MinHeightM = FMath::Min(B.MinHeightM, H);
				B.MaxHeightM = FMath::Max(B.MaxHeightM, H);
				const double Hx0 = B.TerrainHeights[j * Stride + FMath::Max(i - 1, 0)], Hx1 = B.TerrainHeights[j * Stride + FMath::Min(i + 1, N)];
				const double Hy0 = B.TerrainHeights[FMath::Max(j - 1, 0) * Stride + i], Hy1 = B.TerrainHeights[FMath::Min(j + 1, N) * Stride + i];
				const double Dx = (Hx1 - Hx0) / ((FMath::Min(i + 1, N) - FMath::Max(i - 1, 0)) * Cell);
				const double Dy = (Hy1 - Hy0) / ((FMath::Min(j + 1, N) - FMath::Max(j - 1, 0)) * Cell);
				// Transition blend data (OsdsTransitions): UV0 = (metres beyond the road's built edge, blend width),
				// UV1 = (raggedness, fade), UV2 = (spill reach, 1 where a road's Transition reaches this vertex), colour RGB
				// the spill's gravel, soil and turf shares. Vertices no road reaches carry UV2.y = 0.
				const FTransitionAt& Tn = VertexTransition[j * Stride + i];
				const FOsdsTransition* Row = Tn.Row >= 0 ? &OsdsTransitions::Get(static_cast<EOsdsTransition>(Tn.Row)) : nullptr;
				const bool bBlend = Row && Tn.D < Row->SpillReachM() + Row->BlendWidthM + Row->FadeM;
				// Alpha: dry ground, the wet edge of a shore, a bed (OsdsRealWater::GroundAlpha; the ground shader's shore part).
				FLinearColor Tint = bBlend ? Row->SpillRgb() : FLinearColor(0.f, 0.f, 0.f, 1.f);
				if (GroundShore.IsValidIndex(j * Stride + i)) Tint.A = OsdsRealWater::GroundAlpha(GroundShore[j * Stride + i], VertexBody[j * Stride + i] != INDEX_NONE && GroundShore[j * Stride + i] >= 0.f);
				Mesh.Add(Cm(FVector2d(i * Cell, j * Cell), H), FVector(-Dx, -Dy, 1.0).GetSafeNormal(), Tint,
					bBlend ? FVector2D(Tn.D, Row->BlendWidthM) : FVector2D(99.0, 0.0), bBlend ? FVector2D(Row->RaggednessM, Row->FadeM) : FVector2D::ZeroVector);
				Mesh.UV2.Add(bBlend ? FVector2D(Row->SpillReachM(), 1.0) : FVector2D(0.0, 0.0));
				if (bBlend) { B.TransitionsUsed |= 1u << Tn.Row; ++B.BlendVertices; if (Row->HasZeroWidth()) ++B.BlendZeroWidth; }
			}
			// Two tiles can give a river two levels, and its bed with it: a wall down from the border under water, so nobody looks through the step.
			auto Wall = [&](int32 I0, int32 J0, int32 I1, int32 J1, const FVector& Out)
			{
				const int32 Body0 = VertexBody[J0 * Stride + I0], Body1 = VertexBody[J1 * Stride + I1];
				if (Body0 == INDEX_NONE || Body1 == INDEX_NONE) return;
				const FVector2d P0(I0 * Cell, J0 * Cell), P1(I1 * Cell, J1 * Cell);
				BedWalls.Add({ { Cm(P0, DrawnHeight(I0, J0) - 0.02), Cm(P1, DrawnHeight(I1, J1) - 0.02), Cm(P1, Bodies[Body1].Level - 3.0), Cm(P0, Bodies[Body0].Level - 3.0) }, Out });
			};
			if (bRealWater) for (int32 k = 0; k < N; ++k)
			{
				Wall(k, 0, k + 1, 0, FVector(0.0, -1.0, 0.0));
				Wall(k, N, k + 1, N, FVector(0.0, 1.0, 0.0));
				Wall(0, k, 0, k + 1, FVector(-1.0, 0.0, 0.0));
				Wall(N, k, N, k + 1, FVector(1.0, 0.0, 0.0));
			}
			const FVector Up = FVector::UpVector;
			for (int32 j = 0; j < N; ++j)
			for (int32 i = 0; i < N; ++i)
			{
				const int32 A = j * Stride + i, Bx = A + 1, Cy = A + Stride, D = Cy + 1;
				// Each cell split along the diagonal whose ends differ least in height (the one that follows
				// a bank or a ridge): one fixed diagonal across a steep bank at an angle to the grid made a
				// saw-tooth of creases (the Bronx review, 2026-12-12). TerrainHeightAt splits the same way.
				if (OsdsTileBuilder::SplitsOnMainDiagonal(B.TerrainHeights[A], B.TerrainHeights[Bx], B.TerrainHeights[Cy], B.TerrainHeights[D]))
				{
					Mesh.Tri(A, Bx, D, Up);
					Mesh.Tri(A, D, Cy, Up);
				}
				else
				{
					Mesh.Tri(A, Bx, Cy, Up);
					Mesh.Tri(D, Bx, Cy, Up);
				}
			}
		}

		// ---------------------------------------------------------------- water
		{
			FOsdsMeshData& Mesh = B.Layer(EOsdsTileLayer::Water);
			const int32 WaterStep = FMath::Max(1, N / Source.Grid); // the source's own cells (a shelved tile's grid is the fine one)
			B.WaterCells = Bodies.Num() > 0 ? FMath::DivideAndRoundUp(N, WaterStep) : 0;
			B.WaterLevels.Init(-1.0e6f, B.WaterCells * B.WaterCells);
			B.WaterKinds.Init(0, B.WaterCells * B.WaterCells);
			for (int32 j = 0; j < N; j += WaterStep)
			for (int32 i = 0; i < N; i += WaterStep)
			{
				int32 Body = INDEX_NONE;
				uint8 WaterKind = 0;
				for (int32 dj = 0; dj <= WaterStep && Body == INDEX_NONE; dj += WaterStep / FMath::Max(1, WaterStep / 2))
				for (int32 di = 0; di <= WaterStep && Body == INDEX_NONE; di += WaterStep / FMath::Max(1, WaterStep / 2))
				{
					const int32 Vertex = FMath::Min(j + dj, N) * Stride + FMath::Min(i + di, N);
					Body = VertexBody[Vertex];
					WaterKind = VertexWater[Vertex];
				}
				if (Body == INDEX_NONE) continue;
				const double Z = Bodies[Body].Level;
				B.WaterLevels[j / WaterStep * B.WaterCells + i / WaterStep] = static_cast<float>(Z);
				B.WaterKinds[j / WaterStep * B.WaterCells + i / WaterStep] = WaterKind;
				const int32 I1 = FMath::Min(i + WaterStep, N), J1 = FMath::Min(j + WaterStep, N);
				const FLinearColor Tag(Bodies[Body].bSea ? 1.f : 0.f, 0.f, 0.f, 1.f);
				const int32 A = Mesh.Add(Cm(FVector2d(i * Cell, j * Cell), Z), FVector::UpVector, Tag);
				const int32 Bq = Mesh.Add(Cm(FVector2d(I1 * Cell, j * Cell), Z), FVector::UpVector, Tag);
				const int32 C = Mesh.Add(Cm(FVector2d(I1 * Cell, J1 * Cell), Z), FVector::UpVector, Tag);
				const int32 D = Mesh.Add(Cm(FVector2d(i * Cell, J1 * Cell), Z), FVector::UpVector, Tag);
				Mesh.Quad(A, Bq, C, D, FVector::UpVector);
			}
			if (bRealWater && B.WaterCells > 0) OsdsRealWater::BuildMesh(B, OsdsRealWater::Survey(Data, Side, B.WaterCells), B.RealWater);
		}

		OsdsStartProgress::Passed(OsdsStartProgress::EStage::Ground);
		B.Parts.Lap(EOsdsBuildPart::Terrain);

		// ---------------------------------------------------------------- road ribbons
		FOsdsMeshData& Asphalt = B.Layer(EOsdsTileLayer::Asphalt);
		FOsdsMeshData& Concrete = B.Layer(EOsdsTileLayer::Concrete);

		// Turnaround pads: a paved disc and its skirt.
		for (const FOsdsRoadPad& Pad : Roads.Pads)
		{
			const int32 FirstIndex = Asphalt.Indices.Num();
			const int32 NP = Pad.Radii.Num();
			const FLinearColor Color(0.f, 0.f, 0.f, 1.f);
			const int32 Hub = Asphalt.Add(Cm(Pad.Centre, Pad.Height), FVector::UpVector, Color);
			B.CarriagewayPoints.Add(Cm(Pad.Centre, Pad.Height));
			TArray<int32> Rim;
			for (int32 k = 0; k < NP; ++k)
			{
				const FVector P = Cm(Pad.OutlinePoint(k), Pad.Height);
				Rim.Add(Asphalt.Add(P, FVector::UpVector, Color));
				B.CarriagewayPoints.Add(P);
			}
			for (int32 k = 0; k < NP; ++k) Asphalt.Tri(Hub, Rim[k], Rim[(k + 1) % NP], FVector::UpVector);
			if (bWeb) Web.Add({ EOsdsTileLayer::Asphalt, FirstIndex, Asphalt.Indices.Num(), EKind::Junction, INDEX_NONE, Pad.Rank });
			const int32 SkirtStart = Asphalt.Indices.Num();
			TArray<TArray<FVector>> Skirt;
			TArray<FVector> Outward;
			Skirt.SetNum(2);
			for (int32 k = 0; k <= NP; ++k)
			{
				const FVector2d Q = Pad.OutlinePoint(k % NP);
				Skirt[0].Add(Cm(Q, Pad.Height));
				Skirt[1].Add(Cm(Q, Pad.Height - SkirtM));
				const FVector2d Dir = (Q - Pad.Centre).GetSafeNormal();
				Outward.Add(FVector(Dir.X, Dir.Y, 0.0));
			}
			// Rows are the two rings; references per column are approximated by the first ring point.
			TArray<TArray<FVector>> Columns;
			Columns.SetNum(NP + 1);
			for (int32 k = 0; k <= NP; ++k) Columns[k] = { Skirt[0][k], Skirt[1][k] };
			EmitStrip(Asphalt, Columns, Outward, Color, false);
			if (bWeb) Web.Add({ EOsdsTileLayer::Asphalt, SkirtStart, Asphalt.Indices.Num(), EKind::Skirt });
		}
		// Side runs (curbs, town edges, shoulders) are gathered first and drawn after every ribbon,
		// so the curbs that meet at a street corner can be pulled back and joined by a curb return.
		FIntPoint TrackKerbFaces(0, 0); // the race track's kerbs in the concrete layer (OsdsTrackDetail)
		bool bTrackSurfaceKnown = false, bTrackConcrete = false;
		const FOsdsTrack* TrackHere = nullptr;
		TSharedPtr<const FOsdsTrackRubberMap, ESPMode::ThreadSafe> RubberHere;
		// Each carriageway's vertices, for the tyres' surface per face (FOsdsTileBuild::AsphaltSurface).
		TArray<FRibbonVerts> RibbonVerts;
		int32 ConcreteRibbons = 0;
		const TArray<bool> ConcreteSeen = ConcretePavements(Roads.Ribbons, FIntPoint(Data.Id.X, Data.Id.Y), TileSizeM, Aerial);
		struct FPendingRun { TArray<FSection> Run; EOsdsRoadEdge Edge; int32 SideIndex; double Sign; bool bCutStart; bool bCutEnd; bool bConcrete = false; bool bMedian = false; };
		TArray<FPendingRun> PendingRuns;
		for (int32 r = 0; r < Roads.Ribbons.Num(); ++r)
		{
			const FOsdsRibbon& Ribbon = Roads.Ribbons[r];
			const int32 NS = Ribbon.St.Num();
			if (NS < 2) continue;
			// Carriageway: five columns across (edges, quarter points, centre).
			TArray<FVector2d> Cols[5];
			FOsdsRoadNetwork::BuildRibbonColumns(Ribbon, Cols);
			// On a banked oval's ground (osds.World.OvalRules) nine, the extra ones on the oval's one surface: with
			// 3 m and more between columns, a chord across the 4 m rounding below the bottom edge stands up to 12 cm
			// proud of it. The lap too: its own edge can lie a metre or two below the mapped one.
			bool bDense = false;
			for (int32 i = 0; i < NS && !bDense; ++i) for (int32 c = 0; c < 5 && !bDense; c += 2) bDense = Roads.OvalGround(Cols[c][i]) >= 0;
			const int32 NC = bDense ? 9 : 5;
			auto ColOffset = [NC](int32 k) { return 2.0 * k / (NC - 1) - 1.0; }; // -1 the -R edge .. +1 the +R edge
			TArray<TArray<FVector>> Rows;
			Rows.SetNum(NS);
			for (int32 i = 0; i < NS; ++i)
			{
				const FOsdsRibbonStation& St = Ribbon.St[i];
				for (int32 k = 0; k < NC; ++k)
				{
					const int32 c = bDense ? k / 2 : k;
					if (!bDense || k % 2 == 0) { Rows[i].Add(Cm(Cols[c][i], St.Column(c))); continue; }
					const FVector2d Mid = 0.5 * (Cols[c][i] + Cols[c + 1][i]);
					double MidZ = 0.5 * (St.Column(c) + St.Column(c + 1)), TakeZ = 0.0, TakeW = 0.0;
					if (!St.bBridge && Roads.OvalTakeAt(Ribbon, Mid, TakeZ, TakeW)) MidZ = FMath::Lerp(MidZ, TakeZ, TakeW);
					Rows[i].Add(Cm(Mid, MidZ));
				}
				for (const FVector& P : Rows[i]) B.CarriagewayPoints.Add(P);
			}
			// Vertex colour R: gravel (the asphalt shader's rural-shoulder gravel) on an unpaved road.
			// G: a concrete pavement, read from the aerial photograph (generative-realism loop 3).
			const int32 FirstVertex = Asphalt.Positions.Num();
			const int32 FirstIndex = Asphalt.Indices.Num();
			const bool bConcrete = ConcreteSeen[r];
			if (bConcrete && ++ConcreteRibbons == 1) UE_LOG(LogTemp, Display, TEXT("Concrete pavement read from the aerial: tile %d_%d %s %s"), Data.Id.X, Data.Id.Y, *Ribbon.Class, *Ribbon.Name);
			EmitStrip(Asphalt, Rows, { FVector::UpVector }, FLinearColor(Ribbon.bUnpaved ? 1.f : 0.f, 0.f, 0.f, bConcrete ? 0.85f : 1.f), true); // alpha 0.85: concrete (channels.json)
			if (Asphalt.Positions.Num() == FirstVertex + NS * NC) RibbonVerts.Add({ r, FirstVertex, NS, NC });
			if (bWeb)
			{
				OsdsSeamWeb::FSpan Span{ EOsdsTileLayer::Asphalt, FirstIndex, Asphalt.Indices.Num(), EKind::Ribbon, r, Ribbon.Rank, FirstVertex, NC, NS };
				for (const FOsdsRibbonStation& St : Ribbon.St) Span.DeckRows.Add(St.bBridge);
				Web.Add(MoveTemp(Span));
			}
			// Broken edges (#129): how far each carriageway vertex is inside its nearer edge, and what lies beyond.
			for (int32 i = 0; i < NS; ++i)
			{
				for (int32 k = 0; k < NC; ++k)
				{
					const double Off = ColOffset(k);
					const int32 SideIndex = Off < 0.0 ? 0 : 1;
					const EOsdsRoadEdge Edge = Ribbon.Sides[SideIndex].Edge[i];
					const double Wide = Edge == EOsdsRoadEdge::Rural ? RuralShoulderM : (Edge == EOsdsRoadEdge::Town && Ribbon.Sides[SideIndex].MedianAt(i) <= 0.0 ? TownEdgeM : 0.0);
					const double Past = (FMath::Abs(Off) - 1.0) * Ribbon.St[i].HalfW;
					SetEdgeUV(Asphalt, FirstVertex + i * NC + k, EdgeFarInM, FVector2D(Past, Wide),
						FVector2D(SectionAt(Ribbon, i, SideIndex).Break, Edge == EOsdsRoadEdge::Rural && !Ribbon.bUnpaved ? 1.0 : 0.0));
					SetAcrossUV(Asphalt, FirstVertex + i * NC + k, EdgeFarInM, Off, Ribbon.St[i].HalfW);
				}
			}
			// A race track's surface (the asphalt shader): alpha 0.5 for racing asphalt, 0.25 for a
			// concrete track (Bristol, Dover), 1 on every road; B the rubbered-in groove across the width, darkest a little
			// inside the middle on the racing surface, a light trace down a pit lane.
			if (Ribbon.bTrack && Asphalt.Positions.Num() == FirstVertex + NS * NC)
			{
				if (!bTrackSurfaceKnown)
				{
					double TLon = 0.0, TLat = 0.0;
					OsdsGeo::TileToLonLat(FVector2d(Data.Id.X + 0.5, Data.Id.Y + 0.5), TLon, TLat);
					TrackHere = OsdsTracks::Near(TLon, TLat);
					bTrackConcrete = TrackHere && TrackHere->bConcrete;
					// The drawn groove from the rubber map is off by default: it drew wide bands across Bristol's
					// banking (pre-flight 2026-12-21); the tyres feel the rubber either way (OsdsTrackGrip).
					RubberHere = TrackHere && CVarRubberLook.GetValueOnAnyThread() != 0 ? OsdsTrackGrip::MapFor(*TrackHere) : nullptr;
					bTrackSurfaceKnown = true;
				}
				static const float Groove[5] = { 0.10f, 0.70f, 0.85f, 0.45f, 0.10f };
				for (int32 i = 0; i < NS; ++i)
				{
					// A mixed track (Martinsville's concrete turns, Sebring's runway slabs): concrete where the data says.
					bool bStationConcrete = bTrackConcrete;
					if (!bStationConcrete && TrackHere && TrackHere->HasConcreteParts() && !Ribbon.bPit)
					{
						const int32 I0 = FMath::Max(i - 1, 0), I1 = FMath::Min(i + 1, NS - 1);
						const double Turn = FMath::Abs(FMath::Atan2(Ribbon.St[I0].T.X * Ribbon.St[I1].T.Y - Ribbon.St[I0].T.Y * Ribbon.St[I1].T.X,
							Ribbon.St[I0].T.X * Ribbon.St[I1].T.X + Ribbon.St[I0].T.Y * Ribbon.St[I1].T.Y));
						const double Curvature = Turn / FMath::Max(Ribbon.St[I1].S - Ribbon.St[I0].S, 0.5);
						double SLon = 0.0, SLat = 0.0;
						OsdsGeo::TileToLonLat(FVector2d(Data.Id.X, Data.Id.Y) + Ribbon.St[i].C / Side, SLon, SLat);
						bStationConcrete = TrackHere->IsConcreteAt(SLon, SLat, Curvature);
					}
					const float Surface = bStationConcrete && !Ribbon.bPit ? 0.25f : 0.5f;
					// The groove where the cars lay it (OsdsTrackGrip: the racing line's rubber, the same the tyres
					// feel): B its strength along the lap, G the offset from the line (the shader draws the groove
					// sharp across it, as the offset runs straight between the columns), R the marbles.
					int32 LineAt = INDEX_NONE;
					double OffsetMid = 0.0;
					if (RubberHere.IsValid() && !Ribbon.bPit)
					{
						double SLon = 0.0, SLat = 0.0;
						OsdsGeo::TileToLonLat(FVector2d(Data.Id.X, Data.Id.Y) + Ribbon.St[i].C / Side, SLon, SLat);
						RubberHere->Nearest(SLon, SLat, LineAt, OffsetMid);
					}
					for (int32 k = 0; k < NC; ++k)
					{
						const int32 V = FirstVertex + i * NC + k;
						if (LineAt != INDEX_NONE)
						{
							double VLon = 0.0, VLat = 0.0, Offset = OffsetMid;
							const FVector& P = Asphalt.Positions[V];
							OsdsGeo::TileToLonLat(FVector2d(Data.Id.X, Data.Id.Y) + FVector2d(P.X, P.Y) / (Side * 100.0), VLon, VLat);
							const FVector2d L = RubberHere->ToLocal(VLon, VLat);
							const FVector2d Left = RubberHere->Line.Left.IsValidIndex(LineAt) ? RubberHere->Line.Left[LineAt] : FVector2d(0.0, 1.0);
							Offset = FVector2d::DotProduct(L - RubberHere->Line.Line[LineAt], Left);
							const double Marbles = OsdsTrackRubber::Marbles(RubberHere->Line, RubberHere->Along, LineAt, Offset);
							Asphalt.Colors[V] = FLinearColor(
								static_cast<float>(FOsdsTrackRubberMap::MarblesColour * FMath::Clamp(Marbles, 0.0, 1.0)),
								static_cast<float>(FMath::Clamp(0.5 + Offset / (2.0 * FOsdsTrackRubberMap::GrooveRangeM), 0.004, 1.0)),
								static_cast<float>(FMath::Clamp(RubberHere->Along[LineAt], 0.0, 1.0)), Surface);
							continue;
						}
						// No line (a pit lane, a track without a course): the groove sits toward the driver's left of
						// the middle on a one-way ribbon (the inside line of an oval run counter-clockwise), mirrored
						// when it runs against. G 0 tells the shader to draw B as it is.
						const double At = 2.0 * (Ribbon.St[i].Travel < 0 ? -ColOffset(k) : ColOffset(k)) + 2.0; // 0 .. 4
						const int32 G0 = FMath::Clamp(FMath::FloorToInt(At + 1e-6), 0, 4), G1 = FMath::Min(G0 + 1, 4);
						const float Rubbered = FMath::Lerp(Groove[G0], Groove[G1], FMath::Clamp(static_cast<float>(At - G0), 0.f, 1.f));
						Asphalt.Colors[V] = FLinearColor(0.f, 0.f, Ribbon.bPit ? 0.25f * Rubbered : Rubbered, Surface);
					}
				}
			}

			// The paved apron inside an oval's bottom edge (osds.World.OvalApron): on from the lap's own edge at the one surface's
			// height, in the lap's own surface kind (vertex alpha, which the tyres read too). It is recorded before every shoulder,
			// so the Seam Web lays it over the lap's own and under pit roads and streets, which cut it at their edges.
			if (const double ApronM = bWeb && Roads.bOneGround && Ribbon.bTrack && !Ribbon.bPit && !Ribbon.bYieldsToOval ? OsdsTracks::OvalApronM() : 0.0;
				ApronM > 0.0 && Roads.GetOvalFrame() && Asphalt.Positions.Num() == FirstVertex + NS * NC)
			{
				constexpr int32 ApronColumns = 7; // a metre each: the bank rounds off to level over the first four
				TArray<TArray<FVector>> Apron;
				TArray<float> Kind;
				auto Flush = [&]()
				{
					if (Apron.Num() >= 2)
					{
						const int32 ApronVertex = Asphalt.Positions.Num(), ApronIndex = Asphalt.Indices.Num();
						EmitStrip(Asphalt, Apron, { FVector::UpVector }, FLinearColor(0.f, 0.f, 0.f, 0.5f), true);
						if (Asphalt.Positions.Num() == ApronVertex + Apron.Num() * ApronColumns)
						{
							for (int32 V = ApronVertex; V < Asphalt.Positions.Num(); ++V)
							{
								const int32 Column = (V - ApronVertex) % ApronColumns;
								Asphalt.Colors[V].A = Kind[(V - ApronVertex) / ApronColumns];
								SetEdgeUV(Asphalt, V, EdgeFarInM, FVector2D(ApronM * (static_cast<double>(Column) / (ApronColumns - 1) - 1.0), 0.0), FVector2D::ZeroVector);
							}
						}
						Web.Add({ EOsdsTileLayer::Asphalt, ApronIndex, Asphalt.Indices.Num(), EKind::Side, INDEX_NONE, 0, ApronVertex, ApronColumns, Apron.Num() });
					}
					Apron.Reset();
					Kind.Reset();
				};
				for (int32 i = 0; i < NS; ++i)
				{
					const FOsdsRibbonStation& St = Ribbon.St[i];
					double Dist = 0.0;
					FVector2d OutN;
					const bool bNearLoop = !St.bBridge && Roads.GetOvalFrame()->Nearest(St.C, Dist, OutN);
					const double Facing = bNearLoop ? FVector2d::DotProduct(St.R, OutN) : 0.0;
					const int32 k = Facing > 0.0 ? 0 : NC - 1; // the lap's inside edge
					const FVector2d Edge = FVector2d(Rows[i][k]) * 0.01, Inward = St.R * (Facing > 0.0 ? -1.0 : 1.0);
					TArray<FVector> Row;
					if (FMath::Abs(Facing) > 0.7 && FMath::Abs(OsdsTracks::InFromBottomEdge(*Roads.GetOvalFrame(), Edge)) < 1.5) // on the oval's own edge (estimate)
					{
						Row.Add(Rows[i][k]);
						for (int32 c = 1; c < ApronColumns; ++c)
						{
							double ApronZ = 0.0, ApronW = 0.0;
							const FVector2d P = Edge + Inward * (ApronM * c / (ApronColumns - 1));
							if (!Roads.OvalTakeAt(Ribbon, P, ApronZ, ApronW) || ApronW < 0.999) break;
							Row.Add(Cm(P, ApronZ));
						}
					}
					if (Row.Num() != ApronColumns) { Flush(); continue; }
					Apron.Add(MoveTemp(Row));
					Kind.Add(Asphalt.Colors[FirstVertex + i * NC + k].A);
				}
				Flush();
			}

			// Open ends inside the tile get a skirt so a dead end never shows a gap; not on a banked oval's ground,
			// which another piece covers: the skirt's dark face showed there as a crease across the banking.
			for (int32 End = 0; End < 2; ++End)
			{
				if (End == 0 ? Ribbon.bStartOnBoundary : Ribbon.bEndOnBoundary) continue;
				const int32 I = End == 0 ? 0 : NS - 1;
				if (Roads.OvalGround(Ribbon.St[I].C) >= 0) continue;
				const FVector Facing = FVector(Ribbon.St[I].T.X, Ribbon.St[I].T.Y, 0.0) * (End == 0 ? -1.0 : 1.0);
				TArray<TArray<FVector>> Skirt;
				Skirt.SetNum(2);
				for (int32 k = 0; k < NC; ++k)
				{
					Skirt[0].Add(Rows[I][k]);
					Skirt[1].Add(Rows[I][k] - FVector(0, 0, SkirtM * 100.0));
				}
				const int32 SkirtStart = Asphalt.Indices.Num();
				EmitStrip(Asphalt, Skirt, { Facing }, FLinearColor(0.f, 0.f, 0.f, 1.f), false);
				if (bWeb && !Ribbon.St[I].bBridge) Web.Add({ EOsdsTileLayer::Asphalt, SkirtStart, Asphalt.Indices.Num(), EKind::Skirt, r });
			}

			// Sides: runs of one edge treatment that no other carriageway crosses.
			for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
			{
				const double Sign = SideIndex == 0 ? -1.0 : 1.0;
				const FOsdsRibbonSide& RS = Ribbon.Sides[SideIndex];
				auto CutAt = [&](const FSection& S, EOsdsRoadEdge Edge)
				{
					TArray<FVector2d> Profile; TArray<uint8> Layers;
					SideProfile(Edge, S.Sidewalk, Profile, Layers);
					const double Margin = Edge == EOsdsRoadEdge::Kerb ? GutterM : 0.1;
					for (const double L : { S.HalfW + 0.2, S.HalfW + 0.5 * Profile.Last().X, S.HalfW + Profile.Last().X })
					{
						FOsdsRoadHit Hit;
						if (Roads.FindCarriageway(S.C + S.R * (Sign * L), Hit, r, Margin)) return true;
					}
					return false;
				};
				int32 i = 0;
				while (i < NS)
				{
					if (RS.Cut[i]) { ++i; continue; }
					const EOsdsRoadEdge Edge = RS.Edge[i];
					const bool bMedian = RS.MedianAt(i) > 0.0;
					int32 j = i;
					while (j + 1 < NS && !RS.Cut[j + 1] && RS.Edge[j + 1] == Edge && (RS.MedianAt(j + 1) > 0.0) == bMedian) ++j;
					// The run spans stations i..j; extend to the exact crossing where a cut follows or precedes it.
					// Run ends at a junction: a crossing carriageway cut, or the ribbon's own end (OSM splits
					// streets at junctions) unless that end lies on a tile seam.
					const bool bCutStart = (i > 0 && RS.Cut[i - 1]) || (i == 0 && !Ribbon.bStartOnBoundary);
					const bool bCutEnd = (j + 1 < NS && RS.Cut[j + 1]) || (j == NS - 1 && !Ribbon.bEndOnBoundary);
					TArray<FSection> Run;
					if (i > 0 && RS.Cut[i - 1])
					{
						const FSection A = SectionAt(Ribbon, i - 1, SideIndex), Bs = SectionAt(Ribbon, i, SideIndex);
						double Lo = 0.0, Hi = 1.0;
						for (int32 it = 0; it < 7; ++it) { const double M = 0.5 * (Lo + Hi); if (CutAt(LerpSection(A, Bs, M), Edge)) Lo = M; else Hi = M; }
						if (Hi < 0.999) Run.Add(LerpSection(A, Bs, Hi));
					}
					const int32 FirstOwn = Run.Num(), LastOwn = FirstOwn + j - i;
					for (int32 k = i; k <= j; ++k) Run.Add(SectionAt(Ribbon, k, SideIndex));
					if (j + 1 < NS && RS.Cut[j + 1])
					{
						const FSection A = SectionAt(Ribbon, j, SideIndex), Bs = SectionAt(Ribbon, j + 1, SideIndex);
						double Lo = 0.0, Hi = 1.0;
						for (int32 it = 0; it < 7; ++it) { const double M = 0.5 * (Lo + Hi); if (CutAt(LerpSection(A, Bs, M), Edge)) Hi = M; else Lo = M; }
						if (Lo > 0.001) Run.Add(LerpSection(A, Bs, Lo));
					}
					// The next run of another treatment starts at this run's last station.
					const int32 Next = j + 1;
					if (Next < NS && !RS.Cut[Next] && (RS.Edge[Next] != Edge || (RS.MedianAt(Next) > 0.0) != bMedian) && Run.Num() > 0)
					{
						Run.Add(SectionAt(Ribbon, Next, SideIndex));
					}
					i = Next;
					if (Run.Num() < 2) continue;
					for (FSection& S : Run) if (Edge == EOsdsRoadEdge::Kerb) S.Sidewalk = RS.SidewalkM[FMath::Min(j, NS - 1)];
					// The run's ends lie past the stations that know the median: they carry its width and its fall on.
					for (int32 q = 0; bMedian && q < Run.Num(); ++q)
					{
						if (q >= FirstOwn && q <= LastOwn) continue;
						const FSection& From = Run[FMath::Clamp(q, FirstOwn, LastOwn)];
						Run[q].MedianM = From.MedianM;
						Run[q].MedianBed = From.MedianBed;
						Run[q].MedianFarH = From.MedianFarH + (SideIndex == 0 ? Run[q].HL - From.HL : Run[q].HR - From.HR);
					}

						PendingRuns.Add({ MoveTemp(Run), Edge, SideIndex, Sign, bCutStart, bCutEnd, bConcrete, bMedian });
				}
			}
		}

		auto EmitRun = [&](const TArray<FSection>& Run, EOsdsRoadEdge Edge, int32 SideIndex, double Sign)
		{
				TArray<FVector2d> Profile; TArray<uint8> BandLayers;
				SideProfile(Edge, Run[0].Sidewalk, Profile, BandLayers);
				const int32 NP = Profile.Num();
				// Offset lines of every profile point, unfolded on the inside of bends.
				TArray<FVector2d> RunT;
				for (const FSection& S : Run) RunT.Add(S.T);
				TArray<TArray<FVector2d>> Lines;
				Lines.SetNum(NP);
				for (int32 p = 0; p < NP; ++p)
				{
					for (const FSection& S : Run) Lines[p].Add(S.C + S.R * (Sign * (S.HalfW + Profile[p].X)));
					Unfold(Lines[p], RunT);
				}
				// A gravel shoulder can meet the triangulated terrain on a traversable grade.
				// Keep the original skirt at decks and near other carriageways or Seams.
				constexpr double GroundInsetM = 0.005;
				constexpr double ReachM = 1.5;
				TBitArray<> Graded(false, Run.Num());
				// A town edge with no kerb grades onto the verge as well: its 0.3-0.7 m skirt stood in view along
				// Miami's streets (OSDS.World.EdgeSteps.BundledTiles, 2026-12-05).
				const bool bGradeable = Edge == EOsdsRoadEdge::Rural || Edge == EOsdsRoadEdge::Town;
				if (bGradeable)
				{
										const auto IsInsideTile = [Side](const FVector2d& P) { return P.X > 0.0 && P.Y > 0.0 && P.X < Side && P.Y < Side; };
					for (int32 Row = 0; Row < Run.Num(); ++Row)
					{
						const FSection& S = Run[Row];
						if (!S.bGroundedShoulder) continue;
						const FVector2d Inner = Lines[NP - 2][Row];
						const FVector2d Outer = Inner + S.R * (Sign * ReachM);
						FOsdsRoadHit Other;
						if (!IsInsideTile(Inner) || !IsInsideTile(Outer)
							|| Roads.FindCarriageway(Inner, Other, INDEX_NONE, 0.15)
							|| Roads.FindCarriageway(FMath::Lerp(Inner, Outer, 0.5), Other, INDEX_NONE, 0.15)
							|| Roads.FindCarriageway(Outer, Other, INDEX_NONE, 0.15)) continue;
						Lines.Last()[Row] = Outer;
						Graded[Row] = true;
					}
					Unfold(Lines.Last(), RunT);
				}
				auto PointAt = [&](int32 Row, int32 p)
				{
					const FSection& S = Run[Row];
					const double EdgeH = SideIndex == 0 ? S.HL : S.HR;
					double OvalZ = 0.0, OvalW = 0.0;
					if (p == NP - 1 && Graded[Row])
					{
						// On an oval's ground with the Seam Web the graded verge ends on the oval's surface, as the ground beside it
						// does. The builder's own ground is held 8 cm under the lap a cell away: Bristol's verge lay 6.4 cm off.
						if (Roads.bOneGround && Roads.OvalApronAt(Lines[p][Row], OvalZ, OvalW) && OvalW >= 0.999) return Cm(Lines[p][Row], OvalZ);
						return Cm(Lines[p][Row], B.TerrainHeightAt(Lines[p][Row]) - GroundInsetM);
					}
					// A walk's outer face reaches the ground where that falls away behind it: the fixed 0.3 m skirt left
					// an open gap under the slab on San Francisco's hills. At most 4 m (a retaining face; estimate).
					if (p == NP - 1 && Edge == EOsdsRoadEdge::Kerb && S.bGroundedShoulder)
					{
						const double SkirtZ = EdgeH + Profile[p].Y, GroundZ = B.TerrainHeightAt(Lines[p][Row]) - 0.05;
						return Cm(Lines[p][Row], FMath::Clamp(GroundZ, SkirtZ - 4.0, SkirtZ));
					}
					// On an oval's ground with the Seam Web the shoulder is the oval's one surface, not a lip 5 to 8 cm off it:
					// the apron, the pit road and the ground beside it all meet it there.
					if (Roads.bOneGround && S.bGroundedShoulder && Edge != EOsdsRoadEdge::Kerb && p > 0 && p < NP - 1
						&& Roads.OvalApronAt(Lines[p][Row], OvalZ, OvalW) && OvalW >= 0.999) return Cm(Lines[p][Row], OvalZ);
					// A banked track's low side: level, its 1.2 m shoulder stood out over the apron as a ledge
					// (Bristol turn 1: 0.46 m over the ground at its tip).
					const double Fall = S.bBankShoulder && S.HalfW > 0.01 ? FMath::Min(0.0, (EdgeH - S.HC) / S.HalfW) : 0.0;
					return Cm(Lines[p][Row], EdgeH + Profile[p].Y + Fall * Profile[p].X);
				};
				for (int32 Band = 0; Band + 1 < NP; ++Band)
				{
					TArray<TArray<FVector>> BandRows;
					BandRows.SetNum(Run.Num());
					TArray<FVector> Reference;
					const bool bLast = Band == NP - 2;
					const bool bFace = Edge == EOsdsRoadEdge::Kerb && Band == 2;
					for (int32 Row = 0; Row < Run.Num(); ++Row)
					{
						BandRows[Row] = { PointAt(Row, Band), PointAt(Row, Band + 1) };
						const FVector Outward = FVector(Run[Row].R.X, Run[Row].R.Y, 0.0) * Sign;
						Reference.Add(bLast && !Graded[Row] ? Outward : (bFace ? -Outward : FVector::UpVector));
					}
					// Asphalt: R gravel, G verge blend. Concrete: G gutter grime, B curb.
					FLinearColor Color(0.f, 0.f, 0.f, 1.f);
					if (Edge == EOsdsRoadEdge::Rural || (Edge == EOsdsRoadEdge::Town && bLast)) Color.R = 1.f;
					if (Edge == EOsdsRoadEdge::Kerb && Band == 0) Color.G = 1.f;
					if (Edge == EOsdsRoadEdge::Kerb && Band >= 1 && Band <= 5) Color.B = 1.f;
					FOsdsMeshData& Mesh = BandLayers[Band] == static_cast<uint8>(EOsdsTileLayer::Concrete) ? Concrete : Asphalt;
					const int32 First = Mesh.Positions.Num();
					const int32 FirstIndex = Mesh.Indices.Num();
					// Per-face normals along a vertical band keep the strip readable.
					EmitStrip(Mesh, BandRows, Reference, Color, !(bLast || bFace), bLast && bGradeable ? &Graded : nullptr);
					// Where the verge is paving it has the ground's own look from the flush edge on (the shader's cover blend), no gravel.
					for (int32 Row = 0; bLast && Edge == EOsdsRoadEdge::Town && Row < Run.Num(); ++Row)
					{
						if (!Run[Row].bPavedVerge || !Graded[Row]) continue;
						for (int32 c = 0; c < 2; ++c) { FLinearColor& V = Mesh.Colors[First + Row * 2 + c]; V.R = 0.f; V.G = 1.f; }
					}
					// The last band runs down over the verge: ground, where signs and lamps stand.
					if (bLast && bGradeable && &Mesh == &Asphalt) B.VergeFaces.Add(FIntPoint(FirstIndex, Mesh.Indices.Num()));
					// Broken edges (#129): the asphalt beyond the ribbon's edge (its skirt counts as the outer
					// edge, so the two break together) and the gutter pan, which the asphalt laps onto.
					const bool bAsphalt = &Mesh == &Asphalt;
					if (bWeb)
					{
						OsdsSeamWeb::FSpan Span{ bAsphalt ? EOsdsTileLayer::Asphalt : EOsdsTileLayer::Concrete, FirstIndex,
							Mesh.Indices.Num(), bLast ? (bGradeable ? EKind::Grade : EKind::Skirt) : EKind::Side, INDEX_NONE, 0, First, 2, Run.Num() };
						if (bLast && bGradeable) Span.GradedRows = Graded;
						for (const FSection& S : Run) Span.DeckRows.Add(!S.bGroundedShoulder && S.HalfW > 0.0);
						Web.Add(MoveTemp(Span));
					}
					if (bAsphalt || (Edge == EOsdsRoadEdge::Kerb && Band == 0))
					{
												for (int32 Row = 0; Row < Run.Num(); ++Row)
						{
							// A graded shoulder (#170) runs on to the terrain: its paved width ends there.
							const double Paved = bAsphalt ? Profile[NP - 2].X : 0.0;
							const double Wide = Paved + (bAsphalt && Graded[Row] ? ReachM : 0.0);
							// The vertical skirt (not a graded shoulder's slope) stays whole: it hides the gap under the edge.
							const double Break = bAsphalt && Band == NP - 2 && !Graded[Row] ? 0.0 : Run[Row].Break;
							for (int32 c = 0; c < 2; ++c)
							{
								const int32 p = Band + c;
								const double Out = !bAsphalt ? Profile[p].X : (p == NP - 1 ? Wide : FMath::Min(Profile[p].X, Paved));
								SetEdgeUV(Mesh, First + Row * 2 + c, bAsphalt ? EdgeFarInM : EdgeFarOutM, FVector2D(Out, Wide),
									FVector2D(Break, Edge == EOsdsRoadEdge::Rural && !Run[Row].bUnpaved ? 1.0 : 0.0));
							}
						}
					}
				}
				// End caps where a curb run stops (junction cuts, a change of treatment).
				if (Edge == EOsdsRoadEdge::Kerb)
				{
					for (int32 End = 0; End < 2; ++End)
					{
						const int32 Row = End == 0 ? 0 : Run.Num() - 1;
						const FVector2d T = Run[Row].T * (End == 0 ? -1.0 : 1.0);
						const FVector Facing(T.X, T.Y, 0.0);
						const double Bottom = PointAt(Row, NP - 1).Z;
						for (int32 p = 0; p + 2 < NP; ++p)
						{
							const FVector A = PointAt(Row, p), Bp = PointAt(Row, p + 1);
							const int32 Ia = Concrete.Add(A, Facing), Ib = Concrete.Add(Bp, Facing);
							const int32 Ic = Concrete.Add(FVector(Bp.X, Bp.Y, Bottom), Facing), Id = Concrete.Add(FVector(A.X, A.Y, Bottom), Facing);
							Concrete.Quad(Ia, Ib, Ic, Id, Facing);
						}
					}
				}
		};

		TArray<TArray<FVector, TInlineAllocator<4>>> Planted; // tile cm; known to TerrainHeightAt once every run is built
		// The ground mask over a strip of median: what the land cover, the photograph and the road's edge gave it is under it now.
		auto PaintMask = [&](const FVector (&P)[4], const FColor& As)
		{
			constexpr int32 Size = OsdsGroundMask::Size;
			const double PxCm = Side * 100.0 / Size;
			const int32 Along = FMath::CeilToInt(2.0 * FVector::Dist2D(P[0], P[1]) / PxCm), Across = FMath::CeilToInt(2.0 * FVector::Dist2D(P[0], P[3]) / PxCm);
			for (int32 a = 0; a <= Along; ++a) for (int32 c = 0; c <= Across; ++c)
			{
				const double U = static_cast<double>(a) / FMath::Max(Along, 1), W = static_cast<double>(c) / FMath::Max(Across, 1);
				const FVector Q = FMath::Lerp(FMath::Lerp(P[0], P[1], U), FMath::Lerp(P[3], P[2], U), W) / PxCm;
				const int32 X = FMath::FloorToInt(Q.X), Y = FMath::FloorToInt(Q.Y);
				if (X < 0 || Y < 0 || X >= Size || Y >= Size) continue;
				FColor& C = B.Mask[Y * Size + X];
				if (C.A < 128) C = FColor(As.R, As.G, As.B, C.A);
			}
		};
		// Half a raised median (OsdsMedians): gutter, face and nose at this road's edge, then one surface to the middle of the
		// strip, where the facing road's half meets it. The top is a slab, with a planted bed along the middle where MedianBed says.
		// With the Seam Web the bed is the ground itself, which the web joins to the slab's edge. Without it the bed carries the
		// ground's own layer, so it looks as a lawn does, and TerrainHeightAt answers with its top (PlantedTops): grass rooted in
		// the grid under it was buried.
		auto EmitMedian = [&](const TArray<FSection>& Run, int32 SideIndex, double Sign)
		{
			constexpr int32 NP = 6;
			TArray<FVector2d> RunT;
			for (const FSection& S : Run) RunT.Add(S.T);
			auto OffsetOf = [](const FSection& S, int32 p)
			{
				const double Half = 0.5 * S.MedianM, Gutter = FMath::Clamp(Half - 0.2, 0.05, GutterM);
				const double At[NP] = { 0.0, Gutter, Gutter + CurbBatterM, Gutter + CurbBatterM + 0.025, FMath::Min(Gutter + CurbBatterM + CurbTopM, Half), Half };
				return At[p];
			};
			// The slab's inner edge: the bed's outer one. A bed begins and ends behind a paved nose, at a Tile's edge too: the
			// ground's vertices there keep the height both Tiles share, which is not the median's.
			auto SlabTo = [&](const FSection& S)
			{
				const double FromEnd = FMath::Min(FMath::Abs(S.S - Run[0].S), FMath::Abs(Run.Last().S - S.S));
				const double Bed = S.MedianBed * (bWeb ? FMath::Clamp((FromEnd - OsdsMedians::NoseM) / OsdsMedians::BedTaperM, 0.0, 1.0) : 1.0);
				return FMath::Min(FMath::Max(OffsetOf(S, 4) + 0.02, 0.5 * S.MedianM * (1.0 - Bed)), 0.5 * S.MedianM); // never quite without width: EmitStrip leaves out a face that begins with none
			};
			TArray<FVector2d> Lines[NP];
			for (int32 p = 0; p < NP; ++p)
			{
				for (const FSection& S : Run) Lines[p].Add(S.C + S.R * (Sign * (S.HalfW + OffsetOf(S, p))));
				Unfold(Lines[p], RunT);
			}
			auto PointAt = [&](int32 Row, int32 p, double Down = 0.0)
			{
				const FSection& S = Run[Row];
				const double Off = OffsetOf(S, p);
				const double Rise = p == 0 ? 0.0 : p == 1 ? -GutterDropM * Off / GutterM : p == 2 ? OsdsMedians::TopM - 0.025 : OsdsMedians::TopM;
				return Cm(Lines[p][Row], OsdsMedians::LineAt(SideIndex == 0 ? S.HL : S.HR, S.MedianFarH, S.MedianM, Off) + Rise - Down);
			};
			// On the top, between the kerb's and the middle: one straight surface.
			auto SlabAt = [&](int32 Row)
			{
				const double A = OffsetOf(Run[Row], 4), C = OffsetOf(Run[Row], 5);
				return FMath::Lerp(PointAt(Row, 4), PointAt(Row, 5), C - A > 1e-4 ? FMath::Clamp((SlabTo(Run[Row]) - A) / (C - A), 0.0, 1.0) : 1.0);
			};
			// The web has to know every surface that owns ground, or it leaves the terrain in it.
			auto Tell = [&](int32 FirstVertex, int32 FirstIndex)
			{
				if (bWeb) Web.Add({ EOsdsTileLayer::Concrete, FirstIndex, Concrete.Indices.Num(), EKind::Side, INDEX_NONE, 0, FirstVertex, 2, Run.Num() });
			};
			TArray<FVector> Up, Inward, Outward;
			for (const FSection& S : Run)
			{
				const FVector Out = FVector(S.R.X, S.R.Y, 0.0) * Sign;
				Up.Add(FVector::UpVector); Inward.Add(-Out); Outward.Add(Out);
			}
			// Concrete: G gutter grime, B curb (as EmitRun).
			for (int32 Band = 0; Band < 4; ++Band)
			{
				TArray<TArray<FVector>> Rows;
				for (int32 Row = 0; Row < Run.Num(); ++Row) Rows.Add({ PointAt(Row, Band), PointAt(Row, Band + 1) });
				const int32 First = Concrete.Positions.Num(), FirstIndex = Concrete.Indices.Num();
				EmitStrip(Concrete, Rows, Band == 1 ? Inward : Up, FLinearColor(0.f, Band == 0 ? 1.f : 0.f, Band == 0 ? 0.f : 1.f, 1.f), Band != 1);
				for (int32 Row = 0; Band == 0 && Row < Run.Num(); ++Row) for (int32 c = 0; c < 2; ++c)
				{
					SetEdgeUV(Concrete, First + Row * 2 + c, EdgeFarOutM, FVector2D(OffsetOf(Run[Row], c), 0.0), FVector2D(Run[Row].Break, 0.0));
				}
				Tell(First, FirstIndex);
			}
			// The top, planted or paved, and a face down its middle line for a stretch the other road does not answer.
			FOsdsMeshData& Ground = B.Layer(EOsdsTileLayer::Terrain);
			TArray<TArray<FVector>> Slab, Face;
			for (int32 Row = 0; Row < Run.Num(); ++Row)
			{
				Face.Add({ PointAt(Row, 5), PointAt(Row, 5, OsdsMedians::TopM + SkirtM) });
				Slab.Add({ PointAt(Row, 4), SlabAt(Row) });
				if (Row + 1 == Run.Num()) break;
				const FVector Paved[4] = { PointAt(Row, 4), PointAt(Row + 1, 4), SlabAt(Row + 1), SlabAt(Row) };
				if (FVector::Dist2D(Paved[0], Paved[3]) + FVector::Dist2D(Paved[1], Paved[2]) > 10.0) PaintMask(Paved, FColor(0, 0, 255)); // no grass from the ground under it grows through the slab
				const FVector P[4] = { SlabAt(Row), SlabAt(Row + 1), PointAt(Row + 1, 5), PointAt(Row, 5) };
				if (FVector::Dist2D(P[0], P[3]) + FVector::Dist2D(P[1], P[2]) <= 0.1) continue;
				if (bWeb) { PaintMask(P, FColor(255, 0, 0)); continue; }
				FVector Nm = FVector::CrossProduct(P[1] - P[0], P[3] - P[0]).GetSafeNormal();
				if (Nm.IsNearlyZero()) continue;
				if (Nm.Z < 0.0) Nm = -Nm;
				int32 V[4];
				for (int32 q = 0; q < 4; ++q)
				{
					V[q] = Ground.Add(P[q], Nm, FLinearColor(0.f, 0.f, 0.f, 1.f), FVector2D(99.0, 0.0), FVector2D::ZeroVector); // no road's spill reaches in
					Ground.UV2.Add(FVector2D::ZeroVector);
				}
				Ground.Quad(V[0], V[1], V[2], V[3], FVector::UpVector);
				Planted.Add({ P[0], P[1], P[2], P[3] });
				PaintMask(P, FColor(255, 0, 0));
			}
			const int32 SlabFirst = Concrete.Positions.Num(), SlabIndex = Concrete.Indices.Num();
			EmitStrip(Concrete, Slab, { FVector::UpVector }, FLinearColor(0.f, 0.f, 0.f, 1.f), true);
			Tell(SlabFirst, SlabIndex);
			if (!bWeb) EmitStrip(Concrete, Face, Outward, FLinearColor(0.f, 0.f, 1.f, 1.f), false);
			for (int32 End = 0; End < 2; ++End)
			{
				const int32 Row = End == 0 ? 0 : Run.Num() - 1;
				const FVector2d T = Run[Row].T * (End == 0 ? -1.0 : 1.0);
				const FVector Facing(T.X, T.Y, 0.0);
				TArray<TArray<FVector>> Cap;
				Cap.SetNum(2);
				for (int32 p = 0; p < NP; ++p) { Cap[0].Add(PointAt(Row, p)); Cap[1].Add(PointAt(Row, p, SkirtM + (p > 1 ? OsdsMedians::TopM : 0.0))); }
				EmitStrip(Concrete, Cap, { Facing }, FLinearColor(0.f, 0.f, 1.f, 1.f), false);
			}
		};

		// Curb returns (AASHTO: 4.5-9 m on city streets): where two curbs of different streets end at
		// the same corner, both are pulled back to the arc's tangent points and joined by the same
		// curb, gutter and sidewalk swept along a circle, with the road paved into the corner. Square
		// corners with bare curb ends were the old look (owner, 2.1.1: "rounded and not edged").
		{
			struct FEnd { int32 Run; bool bEnd; FVector2d P, D, N; double H; };
			TArray<FEnd> Ends;
			for (int32 k = 0; k < PendingRuns.Num(); ++k)
			{
				const FPendingRun& PR = PendingRuns[k];
				if (PR.Edge != EOsdsRoadEdge::Kerb || PR.Run.Num() < 2) continue;
				for (int32 e = 0; e < 2; ++e)
				{
					if (e == 0 ? !PR.bCutStart : !PR.bCutEnd) continue;
					const FSection& S = e == 0 ? PR.Run[0] : PR.Run.Last();
					FEnd E;
					E.Run = k; E.bEnd = e == 1;
					E.N = S.R * PR.Sign;
					E.P = S.C + E.N * S.HalfW;
					E.D = S.T * (e == 0 ? -1.0 : 1.0);
					E.H = PR.SideIndex == 0 ? S.HL : S.HR;
					Ends.Add(E);
				}
			}
			auto RunLength = [](const TArray<FSection>& Run) { double Len = 0.0; for (int32 q = 1; q < Run.Num(); ++q) Len += FVector2d::Distance(Run[q].C, Run[q - 1].C); return Len; };
			// Trims a run back by Dist metres from one end (along its centre line).
			auto Trim = [](TArray<FSection>& Run, bool bEnd, double Dist)
			{
				if (!bEnd) Algo::Reverse(Run);
				double Left = Dist;
				while (Run.Num() >= 2 && Left > 0.0)
				{
					const double Seg = FVector2d::Distance(Run.Last().C, Run[Run.Num() - 2].C);
					if (Seg <= Left) { Left -= Seg; Run.Pop(); continue; }
					Run.Last() = LerpSection(Run[Run.Num() - 2], Run.Last(), 1.0 - Left / FMath::Max(Seg, 1e-6));
					Left = 0.0;
				}
				if (!bEnd) Algo::Reverse(Run);
			};
			TSet<int32> UsedEnds;
			int32 Returns = 0, NoPartner = 0, BadAngle = 0, TooShort = 0;
			for (int32 a = 0; a < Ends.Num(); ++a)
			{
				if (UsedEnds.Contains(a)) continue;
				int32 Best = INDEX_NONE; double BestT = 0.0, BestU = 0.0; FVector2d BestK = FVector2d::ZeroVector;
				for (int32 b = 0; b < Ends.Num(); ++b)
				{
					if (b == a || UsedEnds.Contains(b) || Ends[b].Run == Ends[a].Run) continue;
					const FEnd& A = Ends[a]; const FEnd& Bn = Ends[b];
					if (FVector2d::Distance(A.P, Bn.P) > 14.0 || FMath::Abs(A.H - Bn.H) > 0.4) continue;
					// Both curbs face the same corner: each outward side faces against the other run.
					if (FVector2d::DotProduct(A.N, Bn.D) > -0.5 || FVector2d::DotProduct(Bn.N, A.D) > -0.5) continue;
					const double Den = A.D.X * Bn.D.Y - A.D.Y * Bn.D.X;
					if (FMath::Abs(Den) < 0.2) continue;
					const FVector2d W = Bn.P - A.P;
					const double T = (W.X * Bn.D.Y - W.Y * Bn.D.X) / Den;
					const double U = (W.X * A.D.Y - W.Y * A.D.X) / Den;
					if (T < -3.0 || U < -3.0 || T > 10.0 || U > 10.0) continue;
					if (Best == INDEX_NONE || T + U < BestT + BestU) { Best = b; BestT = T; BestU = U; BestK = A.P + A.D * T; }
				}
				if (Best == INDEX_NONE) { ++NoPartner; continue; }
				const FEnd& A = Ends[a]; const FEnd& Bn = Ends[Best];
				// The interior angle of the corner between the two curbs, and the tangent distance for R.
				const FVector2d Ba = -A.D, Bb = -Bn.D;
				const double Phi = FMath::Acos(FMath::Clamp(FVector2d::DotProduct(Ba, Bb), -1.0, 1.0));
				if (Phi < FMath::DegreesToRadians(35.0) || Phi > FMath::DegreesToRadians(150.0)) { ++BadAngle; continue; }
				const double LenA = RunLength(PendingRuns[A.Run].Run), LenB = RunLength(PendingRuns[Bn.Run].Run);
				auto TanDist = [Phi](double Rr) { return Rr / FMath::Tan(0.5 * Phi); };
				double Radius = 5.0;
				while (Radius > 1.5 && (TanDist(Radius) - BestT > LenA - 1.0 || TanDist(Radius) - BestU > LenB - 1.0)) Radius -= 0.5;
				if (Radius <= 1.5) { ++TooShort; continue; }
				++Returns;
				const double Dt = TanDist(Radius);
				UsedEnds.Add(a); UsedEnds.Add(Best);
				const float WalkA = PendingRuns[A.Run].Run[0].Sidewalk, WalkB = PendingRuns[Bn.Run].Run[0].Sidewalk;
				Trim(PendingRuns[A.Run].Run, A.bEnd, FMath::Max(0.0, Dt - BestT));
				Trim(PendingRuns[Bn.Run].Run, Bn.bEnd, FMath::Max(0.0, Dt - BestU));
				const FVector2d K = BestK;
				const FVector2d TA = K + Ba * Dt, TB = K + Bb * Dt;
				const FVector2d Bis = (Ba + Bb).GetSafeNormal();
				const FVector2d Centre = K + Bis * (Radius / FMath::Sin(0.5 * Phi));
				// The arc from TA to TB as sections whose edge is the arc (HalfW 0) and whose right
				// points to the centre (the sidewalk side).
				const FVector2d Ra = (TA - Centre) / Radius, Rb = (TB - Centre) / Radius;
				const double Sweep = FMath::Atan2(Ra.X * Rb.Y - Ra.Y * Rb.X, FVector2d::DotProduct(Ra, Rb));
				const int32 Steps = FMath::Clamp(FMath::CeilToInt(FMath::Abs(Sweep) * Radius / 0.5), 4, 24);
				const float Walk = FMath::Min(WalkA, WalkB);
				TArray<FSection> Arc;
				TArray<FVector> Fill;
				for (int32 q = 0; q <= Steps; ++q)
				{
					const double Ang = Sweep * q / Steps;
					const FVector2d Rq(Ra.X * FMath::Cos(Ang) - Ra.Y * FMath::Sin(Ang), Ra.X * FMath::Sin(Ang) + Ra.Y * FMath::Cos(Ang));
					FSection S;
					S.C = Centre + Rq * Radius;
					S.R = -Rq;
					S.T = FVector2d(-Rq.Y, Rq.X) * (Sweep >= 0.0 ? 1.0 : -1.0);
					S.HalfW = 0.0;
					const double H = FMath::Lerp(A.H, Bn.H, static_cast<double>(q) / Steps);
					S.HL = S.HC = S.HR = H;
					S.Sidewalk = Walk;
					Arc.Add(S);
					Fill.Add(Cm(S.C, H + 0.004));
				}
				EmitRun(Arc, EOsdsRoadEdge::Kerb, 1, 1.0);
				// Pave the corner between the old square corner and the arc.
				// In concrete when both streets are (alpha 0.85, as the carriageway).
				const FLinearColor CornerPaved(0.f, 0.f, 0.f, PendingRuns[A.Run].bConcrete && PendingRuns[Bn.Run].bConcrete ? 0.85f : 1.f);
				const int32 Hub = Asphalt.Add(Cm(K, 0.5 * (A.H + Bn.H) + 0.004), FVector::UpVector, CornerPaved);
				const int32 CornerStart = Asphalt.Indices.Num();
				TArray<int32> Rim;
				for (const FVector& P : Fill) Rim.Add(Asphalt.Add(P, FVector::UpVector, CornerPaved));
				for (int32 q = 0; q + 1 < Rim.Num(); ++q) Asphalt.Tri(Hub, Rim[q], Rim[q + 1], FVector::UpVector);
				if (bWeb) Web.Add({ EOsdsTileLayer::Asphalt, CornerStart, Asphalt.Indices.Num(), EKind::Junction });
				// The slab inside the bend: where the sidewalk is narrower than the arc's radius, a slice round the
				// centre lay open between the two streets' sidewalks (a dark hole at every wide corner).
				TArray<FVector2d> Profile; TArray<uint8> Bands;
				SideProfile(EOsdsRoadEdge::Kerb, Walk, Profile, Bands);
				const FVector2d Outer = Profile[Profile.Num() - 2];
				if (Outer.X < Radius - 0.05)
				{
					const FLinearColor Slab(0.f, 0.f, 0.f, 1.f);
					const int32 Mid = Concrete.Add(Cm(Centre, 0.5 * (A.H + Bn.H) + Outer.Y), FVector::UpVector, Slab);
					const int32 SlabStart = Concrete.Indices.Num();
					TArray<int32> In;
					for (const FSection& S : Arc) In.Add(Concrete.Add(Cm(S.C + S.R * Outer.X, S.HR + Outer.Y), FVector::UpVector, Slab));
					for (int32 q = 0; q + 1 < In.Num(); ++q) Concrete.Tri(Mid, In[q], In[q + 1], FVector::UpVector);
					if (bWeb) Web.Add({ EOsdsTileLayer::Concrete, SlabStart, Concrete.Indices.Num(), EKind::Side });
				}
			}
			UE_LOG(LogTemp, Verbose, TEXT("CURBRETURNS tile %d_%d: %d curb ends, %d returns, %d without a partner, %d angle, %d too short"),
				Data.Id.X, Data.Id.Y, Ends.Num(), Returns, NoPartner, BadAngle, TooShort);
		}
		for (const FPendingRun& PR : PendingRuns)
		{
			if (PR.Run.Num() < 2) continue;
			if (PR.bMedian) EmitMedian(PR.Run, PR.SideIndex, PR.Sign);
			else EmitRun(PR.Run, PR.Edge, PR.SideIndex, PR.Sign);
		}
		for (const TArray<FVector, TInlineAllocator<4>>& P : Planted)
		{
			// The two triangles Quad drew.
			B.PlantedTops.Add(P[0] * 0.01, P[1] * 0.01, P[2] * 0.01);
			B.PlantedTops.Add(P[0] * 0.01, P[2] * 0.01, P[3] * 0.01);
		}

		OsdsStartProgress::Passed(OsdsStartProgress::EStage::Roads);
		B.Parts.Lap(EOsdsBuildPart::Ribbons);

		// ---------------------------------------------------------------- buildings, palms, street lights
		// Recipes by region on footprints and heights from the tile (OpenStreetMap / Overture),
		// palms on the lawns where coconut palms grow, lights behind the curbs (OsdsTileDetail).
		auto Sample = [&](const FCoverage& Coverage, const FVector2d& P)
		{
			const int32 X = FMath::Clamp(FMath::FloorToInt(P.X / Side * Coverage.Size), 0, Coverage.Size - 1);
			const int32 Y = FMath::Clamp(FMath::FloorToInt(P.Y / Side * Coverage.Size), 0, Coverage.Size - 1);
			return Coverage.Bits[Y * Coverage.Size + X] != 0;
		};
		TSharedPtr<const OsdsTileDetail::FGroundPlan> Plan; // who owns the ground: every generator below asks it
		{
			double Lon = 0.0, Lat = 0.0;
			OsdsGeo::TileToLonLat(FVector2d(Data.Id.X + 0.5, Data.Id.Y + 0.5), Lon, Lat);
			// The context record of every 32 m of road, before any generator reads it (OsdsCellContext).
			FOsdsRoadside Roadside;
			const bool bRoadside = OsdsRoadsideData::ForTile(Data.Id, Roadside);
			const OsdsCellContext::FInputs ContextIn{ Data, Roads, Side, Lat, Lon, OsdsCellContext::CurrentMonth(), bRoadside ? &Roadside : nullptr,
				[&](const FVector2d& P) { return Sample(Veg, P); },
				[&](const FVector2d& P) { return Sample(Water, P); },
				[&](const FVector2d& P) { return Sample(Sand, P); } };
			B.Context = OsdsCellContext::ForBuild(ContextIn);
			OsdsGrass::TurfTrackGrounds(B, TileSizeM);
			PaintVenueGround(B, Side);
			OsdsTileDetail::FContext Context{ Data, B, Side, Lat, Lon,
				[&](const FVector2d& P) { return Sample(Veg, P); },
				[&](const FVector2d& P) { return Sample(Paved, P); },
				[&](const FVector2d& P) { return Sample(Water, P); },
				B.Context.Get(), Aerial, RoofPhoto, bWeb ? &Web : nullptr };
			OsdsTileDetail::BuildBuildings(Context);
			// The homes' driveways are laid out before anything stands beside a street, so nothing is put in their way.
			OsdsStreetFurniture::PlanDrives(Context);
			Plan = OsdsTileDetail::GroundPlan(Context);
			Context.Plan = Plan;
			OsdsTileDetail::BuildPalms(Context);
			OsdsTileDetail::BuildStreetLights(Context);
			OsdsTileDetail::BuildCarlaVerges(Context);
			OsdsTileDetail::BuildGroundScatter(Context);
			OsdsTileDetail::BuildPromenades(Context);
			OsdsStreetFurniture::Build(Context);
			// The asset knowledge map's dressing, clear of the furniture just placed (OsdsAssetDressing).
			OsdsAssetDressing::Build(Context);
			OsdsRoadSigns::Build(Context);
			// A race track's lines, walls, fences and kerbs (only on tiles with raceway ribbons).
			const int32 ConcreteFacesBeforeTrack = Concrete.Indices.Num() / 3;
			const OsdsTrackDetail::FCounts Track = OsdsTrackDetail::Build(Context);
			TrackKerbFaces = FIntPoint(ConcreteFacesBeforeTrack, Concrete.Indices.Num() / 3);
			if (Track.WallSegments || Track.KerbBlocks || Track.bStartLine)
			{
				UE_LOG(LogTemp, Verbose, TEXT("Track detail tile %d,%d: %d line quads, %d wall segments, %d fence posts, %d kerb blocks%s"),
					Data.Id.X, Data.Id.Y, Track.LineQuads, Track.WallSegments, Track.FencePosts, Track.KerbBlocks, Track.bStartLine ? TEXT(", the start/finish line") : TEXT(""));
			}
			// The race venue round it: stands, garages, walls, fences, parking, camping, trucks.
			const OsdsTrackVenue::FCounts Venue = OsdsTrackVenue::Build(Context);
			if (B.Venue.IsValid())
			{
				UE_LOG(LogTemp, Display, TEXT("OSDS tile %s: race venue: %d stand columns, %d seat blocks, %d stand runs, %d seats, %d garages, %d walls, %d fence panels, %d cars, %d campers, %d trucks, %d CARLA props"),
					*OsdsTileName(Data.Id), Venue.StandColumns, Venue.SeatBlocks, Venue.StandRuns, Venue.Seats, Venue.Garages, Venue.Walls, Venue.Fences, Venue.Cars, Venue.Campers, Venue.Trucks, Venue.Props);
			}
			// Poles and wires, grandstands and crowds: after the lamps and the track walls they stand clear of.
			const OsdsScenery::FCounts Scene = OsdsScenery::Build(Context);
			if (Scene.Poles || Scene.StandSegments || Scene.Masts || Scene.Odd)
			{
				UE_LOG(LogTemp, Display, TEXT("OSDS tile %s: scenery: %d poles, %d wire spans, %d stand segments, %d people, %d masts, %d odd things"),
					*OsdsTileName(Data.Id), Scene.Poles, Scene.Spans, Scene.StandSegments, Scene.People, Scene.Masts, Scene.Odd);
			}
			// Herds, once every building, pole and fence has its place.
			OsdsWorldProps::Build(Context);
			// Trees behind the kerbs, last: a lamp, a sign or a utility pole keeps its place and the tree moves along the row.
			OsdsAssetDressing::StreetTrees(Context);
			// People last of all: they keep clear of everything that stands.
			OsdsAssetDressing::People(Context);
			// And where each of them, and each animal, may go when a car comes.
			OsdsBeingRooms::Bake(Context);
			// The fence panels' wire mesh, once every panel is placed.
			if (OsdsThin::IsOn())
			{
				B.bThinFences = true;
				OsdsThin::AddFencePanels(B);
			}
		}

		OsdsStartProgress::Passed(OsdsStartProgress::EStage::Buildings);
		B.Parts.Lap(EOsdsBuildPart::Buildings);

		// ---------------------------------------------------------------- markings
		{
			FOsdsMeshData& Paint = B.Layer(EOsdsTileLayer::Paint);
			const FLinearColor White(0.62f, 0.62f, 0.60f, 1.f);
			const FLinearColor Yellow(0.70f, 0.48f, 0.08f, 1.f);
			constexpr double DashM = 3.05, PeriodM = 12.2, LineM = 0.12, WideM = 0.15, DoubleGapM = 0.1;
			auto LaneWidth = [](const FString& Class) { return OsdsLanes::LaneWidthM(Class); };
			// A painted line: lateral offset and width, and, for dashes, the painted
			// length in each period (MUTCD: 10 ft dashes in 40 ft; parking bay ticks of
			// 4 in every 22 ft stall).
			struct FLine { double L; double Width; bool bDashed; bool bYellow; double Dash; double Period; };
			auto Ln = [](double L, double Width, bool bDashed, bool bYellow, double Dash = 3.05, double Period = 12.2) { return FLine{ L, Width, bDashed, bYellow, Dash, Period }; }; // DashM, PeriodM
			constexpr double StallM = 6.7, TickM = 0.1, TickLengthM = 0.6;
			auto Kerbed = [](const FOsdsRibbon& R, int32 SideIndex, int32 i)
			{
				return R.Sides[SideIndex].Edge.IsValidIndex(i) && R.Sides[SideIndex].Edge[i] != EOsdsRoadEdge::Rural;
			};
			for (int32 r = 0; r < Roads.Ribbons.Num(); ++r)
			{
				const FOsdsRibbon& Ribbon = Roads.Ribbons[r];
				if (!Ribbon.bMajor || Ribbon.bUnpaved || Ribbon.St.Num() < 2) continue;
				const int32 FirstLine = Paint.Indices.Num();
				const bool bArterial = Ribbon.Class == TEXT("motorway") || Ribbon.Class == TEXT("trunk") || Ribbon.Class == TEXT("primary");
				const double Lane = LaneWidth(Ribbon.Class);
				// Dashes anchored to the world along a canonical direction, so a straight
				// road's dashes run on across the seam whichever way each tile chained it.
				const FVector2d T0 = Ribbon.St[0].T;
				const double Canon = (T0.X > 1e-6 || (FMath::Abs(T0.X) <= 1e-6 && T0.Y > 0.0)) ? 1.0 : -1.0;
				const FVector2d World0(static_cast<double>(Data.Id.X) * Side + Ribbon.St[0].C.X, static_cast<double>(Data.Id.Y) * Side + Ribbon.St[0].C.Y);
				const double Anchor = FVector2d::DotProduct(World0, T0) * Canon;
				auto Phase = [&](double S) { return Anchor + Canon * (S - Ribbon.St[0].S); };
				auto LinesAt = [&](int32 i, TArray<FLine>& Out)
				{
					const FOsdsRibbonStation& St = Ribbon.St[i];
					Out.Reset();
					const OsdsLanes::FParking Park = OsdsLanes::Parking(Ribbon, i, St.HalfW);
					const double Travelled = 2.0 * St.HalfW;
					if (St.Travel == 0)
					{
						if (Travelled < 4.9) return;
						const double Half = St.HalfW - Park.Right;
						const int32 PerDir = FMath::Clamp(FMath::FloorToInt((Half - 0.6) / Lane), 1, 3);
						const double Lw = FMath::Min(Lane, (Half - 0.3) / PerDir);
						for (const double S : { -1.0, 1.0 })
						{
							Out.Add(Ln(S * (0.5 * DoubleGapM + 0.5 * LineM), LineM, false, true));
							for (int32 k = 1; k < PerDir; ++k) Out.Add(Ln(S * k * Lw, LineM, true, false));
							if (bArterial) Out.Add(Ln(S * FMath::Min(PerDir * Lw + 0.1, St.HalfW - 0.2), WideM, false, false));
						}
					}
					else
					{
						const double LeftP = St.Travel > 0 ? Park.Left : Park.Right;
						const double RightP = St.Travel > 0 ? Park.Right : Park.Left;
						const double Width = Travelled - LeftP - RightP;
						const int32 Lanes = OsdsLanes::OneWayLanes(Width, Park.MapLanes);
						const double Lw = FMath::Min(Lane, (Width - 0.8) / Lanes);
						const double Total = Lanes * Lw;
						const double Centre = 0.5 * (LeftP - RightP);                 // driver's frame
						const double LeftL = St.Travel * (Centre - 0.5 * Total);       // the driver's left edge, station frame
						for (int32 k = 1; k < Lanes; ++k) Out.Add(Ln(LeftL + St.Travel * k * Lw, LineM, true, false));
						if (bArterial)
						{
							Out.Add(Ln(LeftL, WideM, false, true));
							Out.Add(Ln(LeftL + St.Travel * Total, WideM, false, false));
						}
					}
					// The parking lane's line, and the stall ticks reaching from it toward the curb.
					for (const double Sgn : { -1.0, 1.0 })
					{
						const double P = Sgn < 0.0 ? Park.Left : Park.Right;
						if (P <= 0.0) continue;
						const double L = Sgn * (St.HalfW - P);
						Out.Add(Ln(L, LineM, false, false));
						Out.Add(Ln(L + Sgn * (0.5 * TickLengthM + 0.5 * LineM), TickLengthM, true, false, TickM, StallM));
					}
				};
				// A stripe stops where a road of higher rank, or one passing through, crosses it.
				TArray<uint8> Cut; Cut.Init(0, Ribbon.St.Num());
				for (int32 i = 0; i < Ribbon.St.Num(); ++i)
				{
					const FOsdsRibbonStation& St = Ribbon.St[i];
					// No street paint on a banked oval's ground (osds.World.OvalRules): the track's own lines only.
					if (!St.bBridge && Roads.OvalGround(St.C) >= 0) { Cut[i] = 1; continue; }
					for (const double L : { -0.5 * St.HalfW, 0.0, 0.5 * St.HalfW })
					{
						FOsdsRoadHit Hit;
						if (!Roads.FindCarriageway(St.C + St.R * L, Hit, r, 0.0, Ribbon.Rank)) continue;
						if (Hit.Ribbon < 0) { Cut[i] = 1; break; } // a turnaround pad
						const FOsdsRibbon& Other = Roads.Ribbons[Hit.Ribbon];
						if (Other.Rank > Ribbon.Rank) { Cut[i] = 1; break; }
						const double FromStart = Other.St[Hit.Station].S + Hit.T * (Other.St[Hit.Station + 1].S - Other.St[Hit.Station].S) - Other.St[0].S;
						const double FromEnd = Other.Length() - FromStart;
						const double Stem = St.HalfW + 1.5;
						const bool bStemEnd = (!Other.bStartOnBoundary && FromStart < Stem) || (!Other.bEndOnBoundary && FromEnd < Stem);
						if (!bStemEnd) { Cut[i] = 1; break; }
					}
				}
				// No parking within 12 m of a crossing (MUTCD: 20 ft from a crosswalk, which
				// stands about 4 m off the crossing road's edge).
				TArray<uint8> NearCut; NearCut.Init(0, Ribbon.St.Num());
				for (int32 i = 0; i < Ribbon.St.Num(); ++i)
				{
					if (!Cut[i]) continue;
					for (int32 j = 0; j < Ribbon.St.Num(); ++j)
					{
						if (FMath::Abs(Ribbon.St[j].S - Ribbon.St[i].S) < 12.0) NearCut[j] = 1;
					}
				}
				TArray<FLine> LA, LB;
				for (int32 i = 0; i + 1 < Ribbon.St.Num(); ++i)
				{
					if (Cut[i] || Cut[i + 1]) continue;
					const FOsdsRibbonStation& A = Ribbon.St[i];
					const FOsdsRibbonStation& Bs = Ribbon.St[i + 1];
					if (A.Travel != Bs.Travel) continue;
					LinesAt(i, LA);
					LinesAt(i + 1, LB);
					if (LA.Num() != LB.Num()) continue;

					// Parked cars: one stall between each pair of ticks, roughly a third of
					// them taken (a stable hash of the stall's world position), a car 25 cm off
					// the curb facing the traffic on its side.
					if (!NearCut[i] && !NearCut[i + 1])
					{
						const OsdsLanes::FParking Park = OsdsLanes::Parking(Ribbon, i, A.HalfW);
						const double U0 = Phase(A.S), U1 = Phase(Bs.S);
						const double Lo = FMath::Min(U0, U1), Hi = FMath::Max(U0, U1);
						const double Mid = TickM + 0.5 * (StallM - TickM);
						for (double U = FMath::CeilToDouble((Lo - Mid) / StallM) * StallM + Mid; U < Hi && FMath::Abs(U1 - U0) > 1e-6; U += StallM)
						{
							if (U < Lo) continue;
							const double T = (U - U0) / (U1 - U0);
							for (const double Sgn : { -1.0, 1.0 })
							{
								const double P = Sgn < 0.0 ? Park.Left : Park.Right;
								if (P < 2.0) continue;
								const FVector2d Cc = FMath::Lerp(A.C, Bs.C, T);
								const FVector2d Rr = FMath::Lerp(A.R, Bs.R, T).GetSafeNormal();
								const FVector2d Tt = FMath::Lerp(A.T, Bs.T, T).GetSafeNormal();
								const double HalfW = FMath::Lerp(A.HalfW, Bs.HalfW, T);
								const FVector2d WorldM(static_cast<double>(Data.Id.X) * Side + Cc.X, static_cast<double>(Data.Id.Y) * Side + Cc.Y);
								uint32 Hash = HashCombine(GetTypeHash(FMath::RoundToInt64(WorldM.X * 2.0)), GetTypeHash(FMath::RoundToInt64(WorldM.Y * 2.0)));
								Hash = HashCombine(Hash, GetTypeHash(static_cast<int32>(Sgn)));
								Hash = Hash * 2654435761u ^ (Hash >> 15);
								if ((Hash % 100u) >= 30u) continue;
								const double OffCurb = 0.25 + 0.15 * static_cast<double>((Hash >> 8) & 0xFF) / 255.0;
								const double L = Sgn * (HalfW - OffCurb - 0.9);
								// Not across the mouth of a side street or on a junction: a road that ends at
								// this one (a T junction) does not cut its stripes, so look past this side's
								// edge, 9 m either way (a car, and the 20 ft MUTCD keeps clear of a
								// crosswalk), and under the car itself, for any other carriageway.
								// (2.1: cars parked across Miami Beach side streets blocked them.)
								bool bMouth = false;
								for (double Along = -9.0; Along <= 9.0 && !bMouth; Along += 3.0)
								{
									FOsdsRoadHit Other;
									if (Roads.FindCarriageway(Cc + Tt * Along + Rr * (Sgn * (HalfW + 1.2)), Other, r)) bMouth = true;
								}
								FOsdsRoadHit Under;
								if (bMouth || Roads.FindCarriageway(Cc + Rr * L, Under, r)) continue;
								const double Hgt = FMath::Lerp(Ribbon.CarriagewayHeight(i, L), Ribbon.CarriagewayHeight(i + 1, L), T);
								const FVector2d Heading = Tt * (A.Travel != 0 ? static_cast<double>(A.Travel) : Sgn);
								FOsdsParkedCar Car;
								Car.LocationCm = Cm(Cc + Rr * L, Hgt);
								Car.YawDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(Heading.Y, Heading.X)) + (static_cast<double>((Hash >> 16) & 0xFF) / 255.0 - 0.5) * 3.0);
								Car.Pick = static_cast<uint8>(Hash >> 24);
								Car.Colour = static_cast<uint8>(Hash >> 4);
								B.ParkedCars.Add(Car);
							}
						}
					}
					for (int32 l = 0; l < LA.Num(); ++l)
					{
						const FLine& Line = LA[l];
						// Pieces of this segment that are painted: [t0, t1] in 0..1.
						TArray<FVector2d, TInlineAllocator<4>> Pieces;
						if (!Line.bDashed)
						{
							Pieces.Add(FVector2d(0.0, 1.0));
						}
						else
						{
							const double U0 = Phase(A.S), U1 = Phase(Bs.S);
							const double Lo = FMath::Min(U0, U1), Hi = FMath::Max(U0, U1);
							const double Span = FMath::Max(Hi - Lo, 1e-9);
							for (double Start = FMath::FloorToDouble(Lo / Line.Period) * Line.Period; Start < Hi; Start += Line.Period)
							{
								const double D0 = FMath::Max(Start, Lo), D1 = FMath::Min(Start + Line.Dash, Hi);
								if (D1 <= D0) continue;
								double T0p = (D0 - Lo) / Span, T1p = (D1 - Lo) / Span;
								if (U1 < U0) { const double Tmp = 1.0 - T1p; T1p = 1.0 - T0p; T0p = Tmp; }
								Pieces.Add(FVector2d(T0p, T1p));
							}
						}
						for (const FVector2d& Piece : Pieces)
						{
							// Never inside another carriageway that runs through here (a twin
							// carriageway's overlap, a flare, a road crossing at grade): a yellow line
							// lay across the lanes of the road beside it (Detroit review). A road that
							// ends into this one (a T's stem) does not stop it.
							{
								const double Tm = 0.5 * (Piece.X + Piece.Y);
								const FVector2d Pm = FMath::Lerp(A.C, Bs.C, Tm) + FMath::Lerp(A.R, Bs.R, Tm).GetSafeNormal() * FMath::Lerp(Line.L, LB[l].L, Tm);
								TArray<TPair<int32, int32>> Near;
								Roads.GatherSegments(Pm, 1.0, Near);
								bool bCovered = false;
								for (const TPair<int32, int32>& Sg : Near)
								{
									if (Sg.Key == r) continue;
									const FOsdsRoadHit Hit = Roads.Project(Sg.Key, Sg.Value, Pm);
									if (FMath::Abs(Hit.Along) > 0.01 || FMath::Abs(Hit.Lateral) > Hit.HalfW - 0.3) continue;
									const FOsdsRibbon& Other = Roads.Ribbons[Sg.Key];
									const double FromStart = Other.St[Hit.Station].S + Hit.T * (Other.St[Hit.Station + 1].S - Other.St[Hit.Station].S) - Other.St[0].S;
									const double FromEnd = Other.Length() - FromStart;
									const double Stem = FMath::Lerp(A.HalfW, Bs.HalfW, Tm) + 1.5;
									if ((!Other.bStartOnBoundary && FromStart < Stem) || (!Other.bEndOnBoundary && FromEnd < Stem)) continue;
									bCovered = true;
									break;
								}
								if (bCovered) continue;
							}
							FVector Q[4];
							for (int32 e = 0; e < 2; ++e)
							{
								const double T = e == 0 ? Piece.X : Piece.Y;
								const FVector2d C = FMath::Lerp(A.C, Bs.C, T);
								const FVector2d R = FMath::Lerp(A.R, Bs.R, T).GetSafeNormal();
								// On its own drawn carriageway: an edge or lane line stays 0.15 m or more
								// inside the drawn edge where the width tapers or flares (lines lay on the
								// sidewalk and the verge; Detroit review).
								const double Lim = FMath::Max(FMath::Lerp(A.HalfW, Bs.HalfW, T) - 0.15 - 0.5 * Line.Width, 0.0);
								const double L = FMath::Clamp(FMath::Lerp(Line.L, LB[l].L, T), -Lim, Lim);
								for (int32 s = 0; s < 2; ++s)
								{
									const double Ls = L + (s == 0 ? -0.5 : 0.5) * Line.Width;
									const double H = FMath::Lerp(Ribbon.CarriagewayHeight(i, Ls), Ribbon.CarriagewayHeight(i + 1, Ls), T) + MarkLiftM;
									Q[e * 2 + s] = Cm(C + R * Ls, H);
								}
							}
							const FLinearColor& Color = Line.bYellow ? Yellow : White;
							const int32 I0 = Paint.Add(Q[0], FVector::UpVector, Color), I1 = Paint.Add(Q[1], FVector::UpVector, Color);
							const int32 I2 = Paint.Add(Q[3], FVector::UpVector, Color), I3 = Paint.Add(Q[2], FVector::UpVector, Color);
							Paint.Quad(I0, I1, I2, I3, FVector::UpVector);
							++B.MarkingQuads;
						}
					}
				}

				// Continental crosswalks on each approach to a junction in town (curbed
				// streets): 24 in bars with 24 in gaps across the carriageway, 10 ft deep,
				// set back 1 m from the crossing road (MUTCD 3B.18, FHWA high-visibility).
				auto PointAt = [&](double S, double L, FVector& OutCm)
				{
					for (int32 k = 0; k + 1 < Ribbon.St.Num(); ++k)
					{
						const FOsdsRibbonStation& P0 = Ribbon.St[k];
						const FOsdsRibbonStation& P1 = Ribbon.St[k + 1];
						if (S < P0.S || S > P1.S) continue;
						const double T = (S - P0.S) / FMath::Max(P1.S - P0.S, 1e-6);
						const FVector2d C = FMath::Lerp(P0.C, P1.C, T);
						const FVector2d R = FMath::Lerp(P0.R, P1.R, T).GetSafeNormal();
						const double H = FMath::Lerp(Ribbon.CarriagewayHeight(k, L), Ribbon.CarriagewayHeight(k + 1, L), T) + MarkLiftM;
						OutCm = Cm(C + R * L, H);
						return true;
					}
					return false;
				};
				const bool bTownClass = !bArterial || Ribbon.Class == TEXT("primary");
				for (int32 i = 0; bTownClass && i + 1 < Ribbon.St.Num(); ++i)
				{
					if (Cut[i] == Cut[i + 1]) continue;
					const bool bBefore = Cut[i + 1] != 0;            // the junction starts at i + 1
					const int32 Edge = bBefore ? i + 1 : i;
					if (!(Kerbed(Ribbon, 0, Edge) || Kerbed(Ribbon, 1, Edge))) continue;
					const double SCut = Ribbon.St[Edge].S;
					const double Dir = bBefore ? -1.0 : 1.0;
					const double S0 = SCut + Dir * 1.0, S1 = SCut + Dir * 4.05;
					if (FMath::Min(S0, S1) < Ribbon.St[0].S || FMath::Max(S0, S1) > Ribbon.St.Last().S) continue;
					const double HalfW = Ribbon.St[Edge].HalfW;
					for (double L = -HalfW + 0.35; L + 0.6 <= HalfW - 0.2; L += 1.2)
					{
						FVector Q[4];
						if (!PointAt(S0, L, Q[0]) || !PointAt(S0, L + 0.6, Q[1]) || !PointAt(S1, L + 0.6, Q[2]) || !PointAt(S1, L, Q[3])) continue;
						const int32 I0 = Paint.Add(Q[0], FVector::UpVector, White), I1 = Paint.Add(Q[1], FVector::UpVector, White);
						const int32 I2 = Paint.Add(Q[2], FVector::UpVector, White), I3 = Paint.Add(Q[3], FVector::UpVector, White);
						Paint.Quad(I0, I1, I2, I3, FVector::UpVector);
						++B.MarkingQuads;
					}
				}
				if (bWeb) Web.Add({ EOsdsTileLayer::Paint, FirstLine, Paint.Indices.Num(), EKind::Paint, r });
			}
		}

		// Stop lines and stop signs where an approach stops (the rule the traffic follows):
		// an 18 in white bar across the approach lanes 4 ft before the crosswalk, and an
		// R1-1 sign on the driver's right at the line.
		{
			FOsdsMeshData& Paint = B.Layer(EOsdsTileLayer::Paint);
			FOsdsMeshData& Props = B.Layer(EOsdsTileLayer::Props);
			const FLinearColor White(0.62f, 0.62f, 0.60f, 1.f);
			for (int32 r = 0; r < Roads.Ribbons.Num(); ++r)
			{
				const FOsdsRibbon& Ribbon = Roads.Ribbons[r];
				if (Ribbon.bService || Ribbon.bTrack || Ribbon.Class == TEXT("service") || Ribbon.St.Num() < 3) continue;
				// Where another public carriageway crosses this one's centre line.
				TArray<uint8> Inside; Inside.Init(0, Ribbon.St.Num());
				TArray<int32> CrossRank; CrossRank.Init(MIN_int32, Ribbon.St.Num());
				TArray<int32> CrossRibbon; CrossRibbon.Init(INDEX_NONE, Ribbon.St.Num());
				for (int32 i = 0; i < Ribbon.St.Num(); ++i)
				{
					TArray<TPair<int32, int32>> Segs;
					Roads.GatherSegments(Ribbon.St[i].C, 30.0, Segs);
					for (const TPair<int32, int32>& Seg : Segs)
					{
						if (Seg.Key == r) continue;
						const FOsdsRibbon& Other = Roads.Ribbons[Seg.Key];
						if (Other.bService || Other.bTrack || Other.Class == TEXT("service") || !Other.St.IsValidIndex(Seg.Value + 1)) continue;
						const FVector2d A = Other.St[Seg.Value].C, Bb = Other.St[Seg.Value + 1].C;
						const double Tt = FMath::Clamp(FVector2d::DotProduct(Ribbon.St[i].C - A, Bb - A) / FMath::Max((Bb - A).SizeSquared(), 1e-9), 0.0, 1.0);
						if (FVector2d::Distance(Ribbon.St[i].C, FMath::Lerp(A, Bb, Tt)) > Other.St[Seg.Value].HalfW) continue;
						// Not this street carrying on in line with it.
						if (FMath::Abs(FVector2d::DotProduct(Other.St[Seg.Value].T, Ribbon.St[i].T)) > 0.94 && Other.Name == Ribbon.Name) continue;
						// For the sign: nor a road that runs along this one under another name (the street renamed at a
						// chain's end, a twin carriageway's overlap, a merging ramp): no one stops for those.
						if (FMath::Abs(FVector2d::DotProduct(Other.St[Seg.Value].T, Ribbon.St[i].T)) > 0.94) continue;
						Inside[i] = 1;
						if (Other.Rank > CrossRank[i] || CrossRibbon[i] == INDEX_NONE) CrossRibbon[i] = Seg.Key;
						CrossRank[i] = FMath::Max(CrossRank[i], Other.Rank);
					}
				}
				for (int32 i = 0; i + 1 < Ribbon.St.Num(); ++i)
				{
					if (Inside[i] == Inside[i + 1]) continue;
					const bool bEntering = Inside[i + 1] != 0;      // travelling +S enters at i + 1
					const int32 Edge = bEntering ? i + 1 : i;
					const int32 Approach = bEntering ? 1 : -1;
					const FOsdsRibbonStation& E = Ribbon.St[Edge];
					if (E.Travel != 0 && E.Travel != Approach) continue;
					if (!OsdsLanes::ApproachStops(Ribbon.Rank, Ribbon.bMajor, CrossRank[Edge])) continue;
					const double SLine = E.S - Approach * OsdsLanes::StopLineSetbackM;
					const double SBack = SLine - Approach * 0.45;
					if (FMath::Min(SLine, SBack) < Ribbon.St[0].S + 1.0 || FMath::Max(SLine, SBack) > Ribbon.St.Last().S - 1.0) continue;
					// Station frame at the line.
					int32 k = 0;
					while (k + 2 < Ribbon.St.Num() && Ribbon.St[k + 1].S < SLine) ++k;
					const FOsdsRibbonStation& P0 = Ribbon.St[k];
					const FOsdsRibbonStation& P1 = Ribbon.St[k + 1];
					const double T = FMath::Clamp((SLine - P0.S) / FMath::Max(P1.S - P0.S, 1e-6), 0.0, 1.0);
					const double HalfW = FMath::Lerp(P0.HalfW, P1.HalfW, T);
					const OsdsLanes::FParking Park = OsdsLanes::Parking(Ribbon, k, HalfW);
					// The approach lanes, in station frame (R): two way, the half on the driver's right.
					double L0, L1;
					if (E.Travel == 0)
					{
						L0 = Approach > 0 ? 0.15 : -(HalfW - Park.Left - 0.1);
						L1 = Approach > 0 ? HalfW - Park.Right - 0.1 : -0.15;
					}
					else
					{
						L0 = -(HalfW - Park.Left - 0.1);
						L1 = HalfW - Park.Right - 0.1;
					}
					if (L1 - L0 < 2.0) continue;
					auto Point = [&](double S, double L)
					{
						int32 j = 0;
						while (j + 2 < Ribbon.St.Num() && Ribbon.St[j + 1].S < S) ++j;
						const double U = FMath::Clamp((S - Ribbon.St[j].S) / FMath::Max(Ribbon.St[j + 1].S - Ribbon.St[j].S, 1e-6), 0.0, 1.0);
						const FVector2d C = FMath::Lerp(Ribbon.St[j].C, Ribbon.St[j + 1].C, U);
						const FVector2d Rn = FMath::Lerp(Ribbon.St[j].R, Ribbon.St[j + 1].R, U).GetSafeNormal();
						const double Hh = FMath::Lerp(Ribbon.CarriagewayHeight(j, L), Ribbon.CarriagewayHeight(j + 1, L), U) + MarkLiftM;
						return Cm(C + Rn * L, Hh);
					};
					const int32 I0 = Paint.Add(Point(SBack, L0), FVector::UpVector, White), I1 = Paint.Add(Point(SBack, L1), FVector::UpVector, White);
					const int32 I2 = Paint.Add(Point(SLine, L1), FVector::UpVector, White), I3 = Paint.Add(Point(SLine, L0), FVector::UpVector, White);
					Paint.Quad(I0, I1, I2, I3, FVector::UpVector);
					if (bWeb) Web.Add({ EOsdsTileLayer::Paint, Paint.Indices.Num() - 6, Paint.Indices.Num(), EKind::Paint, r });
					++B.MarkingQuads;
					// The sign on the driver's right, behind the curb.
					// No stop sign where signals stand (OsdsSignals: two through roads of collector class and above),
					// on a ramp, or where the road only runs into its own continuation.
					auto SignalClass = [](const FString& C) { return C == TEXT("trunk") || C == TEXT("primary") || C == TEXT("secondary") || C == TEXT("tertiary"); };
					const bool bSignals = Roads.Ribbons.IsValidIndex(CrossRibbon[Edge]) && SignalClass(Ribbon.Class) && SignalClass(Roads.Ribbons[CrossRibbon[Edge]].Class);
					if (bSignals || Ribbon.Class.EndsWith(TEXT("_link")) || Ribbon.Class == TEXT("motorway")) continue;
					const double Sgn = static_cast<double>(Approach); // the driver's right is +R travelling +S
					const int32 SideIndex = Sgn > 0.0 ? 1 : 0;
					const bool bKerb = Ribbon.Sides[SideIndex].Edge.IsValidIndex(k) && Ribbon.Sides[SideIndex].Edge[k] == EOsdsRoadEdge::Kerb;
					// At the line the spot is often in the corner's curb return (the junction pad): the sign then goes
					// back along the approach, 1 m at a time, up to 12 m (MUTCD 2B.10: as near the junction as practical,
					// within 50 ft of the crossing road's edge). Never in a carriageway or a building: else no sign.
					// Past the gravel on a country road, as the other road signs: 0.9 m out was on its shoulder.
					const EOsdsRoadEdge SignEdge = Ribbon.Sides[SideIndex].Edge.IsValidIndex(k) ? Ribbon.Sides[SideIndex].Edge[k] : EOsdsRoadEdge::Rural;
					const double SignOut = HalfW + OsdsRoadSection::EdgeWidthM(SignEdge) + (bKerb ? 0.45 : SignEdge == EOsdsRoadEdge::Town ? 0.4 : 0.6);
					FVector2d Base2 = FVector2d::ZeroVector, Tn = FVector2d::UnitX();
					double Ground = 0.0;
					bool bStand = false;
					for (int32 Back = 0; Back <= 12 && !bStand; ++Back)
					{
						const double SS = SLine - Approach * static_cast<double>(Back);
						if (SS < Ribbon.St[0].S + 0.5 || SS > Ribbon.St.Last().S - 0.5) break;
						int32 q = 0;
						while (q + 2 < Ribbon.St.Num() && Ribbon.St[q + 1].S < SS) ++q;
						const FOsdsRibbonStation& Q0 = Ribbon.St[q];
						const FOsdsRibbonStation& Q1 = Ribbon.St[q + 1];
						const double Tq = FMath::Clamp((SS - Q0.S) / FMath::Max(Q1.S - Q0.S, 1e-6), 0.0, 1.0);
						const double HalfWq = FMath::Lerp(Q0.HalfW, Q1.HalfW, Tq);
						const double OutQ = SignOut - HalfW + HalfWq;
						const FVector2d Cq = FMath::Lerp(Q0.C, Q1.C, Tq);
						const FVector2d Rq = FMath::Lerp(Q0.R, Q1.R, Tq).GetSafeNormal();
						const FVector2d Spot = Cq + Rq * (Sgn * OutQ);
						if (!Plan->MayStand(Spot)) continue;
						const double EdgeZ = FMath::Lerp(Q0.Height(HalfWq * Sgn), Q1.Height(HalfWq * Sgn), Tq) + (bKerb ? -OsdsRoadSection::GutterDropM + OsdsRoadSection::CurbFaceM : 0.0);
						const double StandZ = B.StandingHeightAt(Spot, EdgeZ);
						if (!OsdsStanding::CanPlant(StandZ, EdgeZ)) continue;
						Base2 = Spot;
						Tn = FMath::Lerp(Q0.T, Q1.T, Tq).GetSafeNormal();
						Ground = OsdsStanding::SignBaseM(StandZ, EdgeZ);
						bStand = true;
					}
					if (!bStand) continue;
					OsdsTileDetail::AddStopSign(Props, Base2, Ground, -Tn * Sgn);
					++B.StopSigns;
					B.SignPointsCm.Add(Cm(Base2, Ground));
					// The street names on the post, at about every other approach (one pair at a T, two at a
					// crossroads, as cities hang them; estimate): the +S approaches of named streets.
					if (Approach > 0 && Roads.Ribbons.IsValidIndex(CrossRibbon[Edge]) && !Ribbon.Name.IsEmpty() && !Roads.Ribbons[CrossRibbon[Edge]].Name.IsEmpty()
						&& Roads.Ribbons[CrossRibbon[Edge]].Name != Ribbon.Name)
					{
						const FOsdsRibbon& Cross = Roads.Ribbons[CrossRibbon[Edge]];
						FOsdsRoadHit CrossHit;
						const FVector2d CrossDir = Roads.FindNearest(Base2, 40.0, CrossHit, r) && CrossHit.Ribbon == CrossRibbon[Edge] && Cross.St.IsValidIndex(CrossHit.Station)
							? Cross.St[CrossHit.Station].T : FVector2d(-Tn.Y, Tn.X);
						OsdsRoadSigns::AddStreetBlades(Props, Base2, Ground + 2.13 + 0.762, OsdsTracks::Shown(Ribbon.Name), Tn, OsdsTracks::Shown(Cross.Name), CrossDir);
						++B.NameBlades;
					}
				}
			}
		}

		// Stop signs and parked cars come after the people's places were planned: nobody stands in one.
		B.PeopleSpots.RemoveAll([&B](const FOsdsPersonSpot& Q)
		{
			auto IsClear = [&B](const FVector& Cm)
			{
				return !B.SignPointsCm.ContainsByPredicate([&](const FVector& S) { return FVector::DistSquaredXY(S, Cm) < 70.0 * 70.0; })
					&& !B.ParkedCars.ContainsByPredicate([&](const FOsdsParkedCar& Car) { return FVector::DistSquaredXY(Car.LocationCm, Cm) < 260.0 * 260.0; });
			};
			return !IsClear(Q.LocationCm) || Q.PathCm.ContainsByPredicate([&](const FVector3f& P) { return !IsClear(FVector(P)); });
		});
		OsdsBeingRooms::CutLate(B);
		Plan->Log();
		B.DropStandingIndex();

		// What the tyres stand on, per face (before the drawn mesh: a road the map calls concrete is drawn as concrete).
		ClassifySurfaces(B, Roads, RibbonVerts, TrackKerbFaces);
		// Every road-mesh vertex needs edge data (#129) or the section keeps no UVs at all.
		for (const EOsdsTileLayer Layer : { EOsdsTileLayer::Asphalt, EOsdsTileLayer::Concrete })
		{
			FOsdsMeshData& Mesh = B.Layer(Layer);
			PadEdgeUVs(Mesh, Mesh.Positions.Num(), Layer == EOsdsTileLayer::Asphalt ? OsdsRoadSection::EdgeFarInM : OsdsRoadSection::EdgeFarOutM);
		}

		B.Parts.Lap(EOsdsBuildPart::Markings);
		if (bWeb)
		{
			Web.bHasPaths = !Data.Pedestrian.IsEmpty() || B.StreetFrontM > 0.0;
			OsdsSeamWeb::Apply(B, Web);
			OsdsBeingRooms::Settle(B);
		}
		for (const FBedWall& W : BedWalls)
		{
			FOsdsMeshData& Ground = B.Layer(EOsdsTileLayer::Terrain);
			int32 V[4];
			for (int32 k = 0; k < 4; ++k)
			{
				V[k] = Ground.Add(W.P[k], W.Out, FLinearColor(0.f, 0.f, 0.f, 0.f), FVector2D(99.0, 0.0), FVector2D::ZeroVector);
				Ground.UV2.Add(FVector2D::ZeroVector);
			}
			Ground.Quad(V[0], V[1], V[2], V[3], W.Out);
		}
		OsdsSeamWeb::LogAudit(B);
		B.Parts.Lap(EOsdsBuildPart::Web);

		MakeDrawn(B, FApp::CanEverRender());
		B.BuildMs = (FPlatformTime::Seconds() - Started) * 1000.0;
		// TINT by colour match (the place's own grass, soil, sand and paving hues from its aerial
		// photograph; about 2 ms), for the ground material and the scan. -OsdsNoTint: x1.0.
		static const bool bNoTint = FParse::Param(FCommandLine::Get(), TEXT("OsdsNoTint"));
		if (Aerial && !bNoTint) OsdsScan::MatchTints(B.Mask, OsdsGroundMask::Size, Data.Id, *Aerial, B.Tint);
		// The tile scan reuses cached imagery classifications when they are ready.
		static const bool bScanView = FParse::Param(FCommandLine::Get(), TEXT("OsdsScanView"));
		static const bool bAerialGround = FParse::Param(FCommandLine::Get(), TEXT("OsdsAerialGround"));
		static const bool bScan = bScanView || bAerialGround || FParse::Param(FCommandLine::Get(), TEXT("OsdsScan"));
		if (bScan)
		{
			B.Scan = OsdsScan::ForBuild(Data, B);
			// The material map (the terrain texture engine's AI layer, -OsdsScanMaterials): each ~1 m scan
			// cell's class, read from the aerial photograph by the scan and its eye, becomes the detail-kit
			// slice the ground draws there (lab/detail-kit/make_kit.py), so the scanned material follows
			// the photograph and not the 10-30 m land cover. R slice of class a, G of class b, B weight of
			// a, A confidence; 255 = no slice (the ground keeps its own choice).
			static const bool bScanMaterials = FParse::Param(FCommandLine::Get(), TEXT("OsdsScanMaterials"));
			if (bScanMaterials && FApp::CanEverRender() && B.Scan.IsValid() && B.Scan->Clas.Num() == OsdsScan::Stored * OsdsScan::Stored)
			{
				using EC = OsdsScan::EClass;
				auto Slice = [](uint8 C) -> uint8
				{
					switch (static_cast<EC>(C))
					{
					case EC::Asphalt: case EC::Concrete: case EC::Paving: case EC::Parking: case EC::Kerb: return 1;
					case EC::BareSoil: return 4;
					case EC::Sand: return 5;
					case EC::ForestBroadleaf: case EC::ForestConifer: return 6;
					case EC::GrassShort: return 8;
					case EC::GrassTall: case EC::DryGrass: return 9;
					case EC::Gravel: case EC::ShoulderGravel: case EC::DirtTrack: return 10;
					case EC::Rock: case EC::Scree: return 11;
					case EC::Crop: return 12;
					case EC::Wetland: return 13;
					case EC::Shrub: return 15;
					default: return 255;
					}
				};
				TArray<FColor> Map;
				Map.SetNumUninitialized(B.Scan->Clas.Num());
				for (int32 i = 0; i < Map.Num(); ++i)
				{
					const FColor C = B.Scan->Clas[i];
					Map[i] = FColor(Slice(C.R), Slice(C.G), C.B, C.A);
				}
				B.ScanMatMips.Add(MoveTemp(Map));
			}
			FString ViewPath;
			if (bScanView && OsdsScan::WriteClassView(*B.Scan, &ViewPath)) UE_LOG(LogTemp, Display, TEXT("Scan view %s"), *ViewPath);
			// The water reason codes: why each water polygon is drawn or left as ground.
			if (bScanView && OsdsWater::WriteReasonView(Data, 256, &ViewPath))
			{
				UE_LOG(LogTemp, Display, TEXT("Water view %s: %s"), *ViewPath, *OsdsWater::Describe(Data));
			}
			if (bAerialGround && FApp::CanEverRender())
			{
				const int32 Changed = OsdsScan::RefineAerialGrassMask(*B.Scan, B.Mask, OsdsGroundMask::Size);
				if (Changed > 0)
				{
					UOsdsWorldResources::BuildMipChain(B.Mask, OsdsGroundMask::Size, OsdsGroundMask::Size, true, B.MaskMips);
					UE_LOG(LogTemp, Display, TEXT("Aerial grass: %s changed %d mask texels"), *OsdsTileName(Data.Id), Changed);
				}
			}
		}
		// -OsdsRoadCheck: the road-step check on every tile built (on this worker), logged.
		static const bool bRoadCheck = FParse::Param(FCommandLine::Get(), TEXT("OsdsRoadCheck"));
		if (bRoadCheck)
		{
			const TArray<FOsdsRoadStep> Steps = OsdsRoadCheck::FindSteps(B);
			if (Steps.Num() > 0) UE_LOG(LogTemp, Display, TEXT("%s"), *OsdsRoadCheck::Describe(B, Steps, 4));
		}
		// The grass map (OsdsGrass): which grass grows where, for the blades round the camera. -OsdsNoGrass: none.
		static const bool bNoGrass = FParse::Param(FCommandLine::Get(), TEXT("OsdsNoGrass"));
		if (!bNoGrass && FApp::CanEverRender())
		{
			const double GrassT0 = FPlatformTime::Seconds();
			OsdsGrass::BuildMap(Data, B, TileSizeM, Aerial, RoofPhoto);
			UE_LOG(LogTemp, Verbose, TEXT("Grass map %s: %.1f ms"), *OsdsTileName(Data.Id), (FPlatformTime::Seconds() - GrassT0) * 1000.0);
		}
		B.Parts.Lap(EOsdsBuildPart::Grass);
		return Out;
	}
}

namespace OsdsAerialCache
{
	namespace
	{
		FCriticalSection AerialLock;
		TArray<TSharedPtr<const FOsdsAerialImage, ESPMode::ThreadSafe>>& Recent() { static TArray<TSharedPtr<const FOsdsAerialImage, ESPMode::ThreadSafe>> R; return R; }
	}

	TSharedPtr<const FOsdsAerialImage, ESPMode::ThreadSafe> Find(const FString& Key)
	{
		if (Key.IsEmpty()) return nullptr;
		FScopeLock Lock(&AerialLock);
		for (const TSharedPtr<const FOsdsAerialImage, ESPMode::ThreadSafe>& I : Recent()) if (I->Key == Key) return I;
		return nullptr;
	}

	void Put(const FString& Key, int32 Width, int32 Height, const TArray<FColor>& Pixels)
	{
		if (Key.IsEmpty() || Width <= 0 || Height <= 0 || Pixels.Num() != Width * Height) return;
		TSharedPtr<FOsdsAerialImage, ESPMode::ThreadSafe> I = MakeShared<FOsdsAerialImage, ESPMode::ThreadSafe>();
		I->Key = Key; I->Width = Width; I->Height = Height; I->Pixels = Pixels;
		FScopeLock Lock(&AerialLock);
		Recent().RemoveAll([&](const TSharedPtr<const FOsdsAerialImage, ESPMode::ThreadSafe>& X) { return X->Key == Key; });
		Recent().Insert(I, 0);
		if (Recent().Num() > 8) Recent().SetNum(8); // 4 MB each at 1024 px
	}

	TSharedPtr<const FOsdsAerialImage, ESPMode::ThreadSafe> Load(const FString& Key, const FString& Path)
	{
		if (TSharedPtr<const FOsdsAerialImage, ESPMode::ThreadSafe> Hit = Find(Key)) return Hit;
		if (Key.IsEmpty() || Path.IsEmpty()) return nullptr;
		TArray<FColor> Px;
		int32 W = 0, H = 0;
		if (!UOsdsWorldResources::DecodeImageFile(Path, Px, W, H)) return nullptr;
		Put(Key, W, H, Px);
		return Find(Key);
	}
}
