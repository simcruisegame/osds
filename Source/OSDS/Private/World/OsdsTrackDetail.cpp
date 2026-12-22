// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsTrackDetail.h"

#include "HAL/IConsoleManager.h"
#include "OsdsThin.h"
#include "OsdsTrackVenue.h"
#include "OsdsVenueMeshes.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsSeamWeb.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTracks.h"

static TAutoConsoleVariable<int32> CVarFenceMesh(
	TEXT("osds.Track.FenceMesh"), 1,
	TEXT("Wire mesh in an oval's catch fence, between its posts and cables, in new tiles: 0 off, 1 on."), ECVF_Default);
static TAutoConsoleVariable<int32> CVarSeamCarry(
	TEXT("osds.Track.WallSeamCarry"), 1,
	TEXT("An oval's outside wall and catch fence whole across seams, in new tiles: 0 off (a fixed carry; gaps of up to 39 m next to seams), 1 on (carried by the slant of the crossing, built past the seam where the next tile has none of the loop, closed where the lap's ends meet)."), ECVF_Default);
static TAutoConsoleVariable<int32> CVarExitKerbs(
	TEXT("osds.Track.ExitKerbs"), 1,
	TEXT("Kerbs outside a road course's corner exits too, in new tiles: 0 inside only, 1 on."), ECVF_Default);
static TAutoConsoleVariable<int32> CVarTrackPaint(
	TEXT("osds.Track.Paint"), 1,
	TEXT("A chequered start line, grid boxes on road courses and pit boxes, in new tiles: 0 a plain white line, 1 on."), ECVF_Default);

namespace
{
	constexpr double LiftM = 0.006;          // paint over the carriageway (OsdsTileBuilder MarkLiftM)
	constexpr double KerbLiftM = 0.012;      // kerbs a little above the paint
	constexpr double EdgeLineM = 0.2;        // 8 in edge lines
	constexpr double EdgeInsetM = 0.35;      // their centre from the paved edge
	constexpr double StartLineM = 0.9;       // the start/finish stripe across the track
	constexpr double WallDepthM = 0.6;
	constexpr double SaferDepthM = 0.5;      // the SAFER barrier stands this far off the wall's face
	constexpr double SaferTopM = 1.05;
	constexpr double FenceSpacingM = 3.7;    // a post every 12 ft
	constexpr double PostHalfM = 0.07;
	constexpr double PitWallTopM = 1.05;
	constexpr double KerbWidthM = 1.0;
	constexpr double KerbBlockM = 1.2;       // alternate red and white every 4 ft
	// A kerb you feel: it rises from the track to this at the paved edge. FIA kerbs stand at most 50 mm
	// above the track (Appendix O, kerb profiles; the team's game-dev review gives 25-50 mm); 35 mm (estimate).
	constexpr double KerbRiseM = 0.035;
	constexpr double KerbBaseLiftM = 0.004;  // the kerb's concrete (it collides; the paint over it does not)
	constexpr double OnLoopWeight = 0.95;
	constexpr double WallCheckStepM = 0.25;  // the spacing of the "no wall on a carriageway" samples (estimate)
	constexpr double OtherLevelM = 1.5;      // a carriageway this near in height is on the wall's level, not a bridge or tunnel (estimate)
	constexpr double OtherReachM = 12.0;     // a carriageway's end on a Seam is carried on this far for the check (estimate)
	constexpr double LoopNearM = 30.0;       // a tile with the loop this near a wall point builds that point: within the carry's reach (estimate)
	constexpr double LoopLeastM = 4.0;       // less of the loop than this in a tile may give no ribbon there (estimate)
	constexpr double LapJoinM = 3.0;         // a ribbon whose ends are this near is a whole lap (as FOsdsRoadNetwork's profile fit)

	const FLinearColor White(0.62f, 0.62f, 0.60f, 1.f);       // OsdsTileBuilder's line white
	const FLinearColor Yellow(0.70f, 0.48f, 0.08f, 1.f);
	const FLinearColor KerbRed(0.42f, 0.035f, 0.03f, 1.f);
	const FLinearColor KerbWhite(0.66f, 0.66f, 0.64f, 1.f);
	const FLinearColor FenceGrey(0.30f, 0.31f, 0.31f, 1.f);

	FVector Cm(const FVector2d& P, double Z) { return FVector(P.X * 100.0, P.Y * 100.0, Z * 100.0); }

	/** A quad on the carriageway between stations I and I+1, from lateral L0 to L1 (m), along t in [T0, T1]. With
	 *  EdgeRiseM, it rises linearly over its width toward the nearer paved edge (a kerb's ramp) by that much. */
	void PaintQuad(FOsdsMeshData& Paint, const FOsdsRibbon& R, int32 I, double T0, double T1, double L0, double L1, double Lift, const FLinearColor& Color,
		double EdgeRiseM = 0.0)
	{
		const FOsdsRibbonStation& A = R.St[I];
		const FOsdsRibbonStation& B = R.St[I + 1];
		FVector Q[4];
		for (int32 e = 0; e < 2; ++e)
		{
			const double T = e == 0 ? T0 : T1;
			const FVector2d C = FMath::Lerp(A.C, B.C, T);
			const FVector2d Rn = FMath::Lerp(A.R, B.R, T).GetSafeNormal();
			const double HalfW = FMath::Lerp(A.HalfW, B.HalfW, T);
			for (int32 s = 0; s < 2; ++s)
			{
				const double L = FMath::Clamp(s == 0 ? L0 : L1, -HalfW, HalfW);
				const double Width = FMath::Max(FMath::Abs(L1 - L0), 1e-3);
				const double Rise = EdgeRiseM * FMath::Clamp((FMath::Abs(L) - (HalfW - Width)) / Width, 0.0, 1.0);
				const double H = FMath::Lerp(R.CarriagewayHeight(I, L), R.CarriagewayHeight(I + 1, L), T) + Lift + Rise;
				Q[e * 2 + s] = Cm(C + Rn * L, H);
			}
		}
		const FVector Up = FVector::CrossProduct(Q[2] - Q[0], Q[1] - Q[0]).GetSafeNormal();
		const FVector N = Up.Z >= 0.0 ? Up : -Up;
		const int32 I0 = Paint.Add(Q[0], N, Color), I1 = Paint.Add(Q[1], N, Color);
		const int32 I2 = Paint.Add(Q[3], N, Color), I3 = Paint.Add(Q[2], N, Color);
		Paint.Quad(I0, I1, I2, I3, N);
	}

	/** PaintQuad over a stretch of the ribbon, from S0 to S1 metres along it. */
	void PaintAlong(FOsdsMeshData& Paint, const FOsdsRibbon& R, double S0, double S1, double L0, double L1, double Lift, const FLinearColor& Color)
	{
		for (int32 i = 0; i + 1 < R.St.Num(); ++i)
		{
			const double A = R.St[i].S, Len = R.St[i + 1].S - A;
			if (Len < 1e-6 || A >= S1 || A + Len <= S0) continue;
			PaintQuad(Paint, R, i, FMath::Max(0.0, (S0 - A) / Len), FMath::Min(1.0, (S1 - A) / Len), L0, L1, Lift, Color);
		}
	}

	/** A vertical face between two bottom points and two top points, facing Facing. */
	void Face(FOsdsMeshData& M, const FVector& A, const FVector& B, const FVector& BTop, const FVector& ATop, const FVector& Facing, bool bUV = false, const FLinearColor& C = FLinearColor::White)
	{
		const FVector N = Facing.GetSafeNormal();
		auto Add = [&](const FVector& P, double U, double V)
		{
			return bUV ? M.Add(P, N, C, FVector2D(U, V), FVector2D(OsdsSurfaceKind::Metal, 0.0)) : M.Add(P, N, C);
		};
		const double Len = FVector::Dist2D(A, B) / 100.0;
		const int32 Ia = Add(A, 0.0, A.Z / 100.0), Ib = Add(B, Len, B.Z / 100.0), Ic = Add(BTop, Len, BTop.Z / 100.0), Id = Add(ATop, 0.0, ATop.Z / 100.0);
		M.Quad(Ia, Ib, Ic, Id, Facing);
	}

	/** An upright post (Props, metal): foot centre (cm), half size and height (m). */
	void Post(FOsdsMeshData& Props, const FVector& Foot, double Half, double Height)
	{
		const FVector X(Half * 100.0, 0, 0), Y(0, Half * 100.0, 0), Z(0, 0, Height * 100.0);
		const FVector A = Foot - X - Y, B = Foot + X - Y, C = Foot + X + Y, D = Foot - X + Y;
		Face(Props, A, B, B + Z, A + Z, -FVector::YAxisVector, true, FenceGrey);
		Face(Props, B, C, C + Z, B + Z, FVector::XAxisVector, true, FenceGrey);
		Face(Props, C, D, D + Z, C + Z, FVector::YAxisVector, true, FenceGrey);
		Face(Props, D, A, A + Z, D + Z, -FVector::XAxisVector, true, FenceGrey);
	}

	/** Signed curvature (1/m) of a ribbon at station I over about +-Arc metres. */
	double CurvatureAt(const FOsdsRibbon& R, int32 I, double Arc)
	{
		int32 J = I, K = I;
		while (J + 1 < R.St.Num() && R.St[J].S - R.St[I].S < Arc) ++J;
		while (K > 0 && R.St[I].S - R.St[K].S < Arc) --K;
		const double Ds = R.St[J].S - R.St[K].S;
		if (Ds < 4.0) return 0.0;
		const double Turn = FMath::Atan2((R.St[K].T.X * R.St[J].T.Y - R.St[K].T.Y * R.St[J].T.X), FVector2d::DotProduct(R.St[K].T, R.St[J].T));
		return Turn / Ds;
	}
}

bool OsdsTrackDetail::ClipToSquare(const FVector2d& A, const FVector2d& B, double SideM, double& OutT0, double& OutT1)
{
	OutT0 = 0.0; OutT1 = 1.0;
	for (int32 Axis = 0; Axis < 2; ++Axis)
	{
		const double P0 = Axis == 0 ? A.X : A.Y, Dp = Axis == 0 ? B.X - A.X : B.Y - A.Y;
		if (FMath::Abs(Dp) < 1e-9)
		{
			if (P0 < 0.0 || P0 > SideM) return false;
			continue;
		}
		double Ta = (0.0 - P0) / Dp, Tb = (SideM - P0) / Dp;
		if (Ta > Tb) Swap(Ta, Tb);
		OutT0 = FMath::Max(OutT0, Ta); OutT1 = FMath::Min(OutT1, Tb);
	}
	return OutT1 - OutT0 >= 1e-4;
}

TArray<FVector2d> OsdsTrackDetail::ClearSpans(double T0, double T1, double LengthM, TFunctionRef<bool(double)> Blocked)
{
	TArray<FVector2d> Out;
	if (T1 <= T0) return Out;
	const int32 N = FMath::Max(1, FMath::CeilToInt(LengthM * (T1 - T0) / WallCheckStepM));
	// Where Blocked changes between a clear and a blocked sample, halved down to the clear side of the boundary.
	auto Boundary = [&](double Clear, double Hit)
	{
		for (int32 k = 0; k < 8; ++k)
		{
			const double Mid = 0.5 * (Clear + Hit);
			(Blocked(Mid) ? Hit : Clear) = Mid;
		}
		return Clear;
	};
	double Prev = T0, From = T0;
	bool bClear = !Blocked(T0);
	for (int32 i = 1; i <= N; ++i)
	{
		const double T = FMath::Lerp(T0, T1, static_cast<double>(i) / N);
		const bool bNow = !Blocked(T);
		if (bNow != bClear)
		{
			if (bNow) From = Boundary(T, Prev);
			else
			{
				const double To = Boundary(Prev, T);
				if (To - From >= 1e-4) Out.Add(FVector2d(From, To));
			}
			bClear = bNow;
		}
		Prev = T;
	}
	if (bClear && T1 - From >= 1e-4) Out.Add(FVector2d(From, T1));
	return Out;
}

bool OsdsTrackDetail::FSeamOverhang::Covers(const FVector2d& P, double MarginM, double& OutLateral) const
{
	const FVector2d D = P - C;
	const double Along = FVector2d::DotProduct(D, Onward);
	OutLateral = FVector2d::DotProduct(D, R);
	if (Along < 0.0 || FMath::Abs(OutLateral) > HalfW + MarginM) return false;
	// Inside the tile the Seam itself bounds the wedge, which is longer the shallower the crossing; past the
	// tile's edge the road may bend away, so only a short way counts.
	const bool bInside = P.X >= 0.0 && P.Y >= 0.0 && P.X <= SideM && P.Y <= SideM;
	return Along <= (bInside ? FMath::Max(OtherReachM, 4.0 * (HalfW + MarginM)) : OtherReachM);
}

TArray<OsdsTrackDetail::FSeamOverhang> OsdsTrackDetail::SeamOverhangs(const FOsdsRoadNetwork& Roads)
{
	TArray<FSeamOverhang> Out;
	for (int32 r = 0; r < Roads.Ribbons.Num(); ++r)
	{
		const FOsdsRibbon& Rb = Roads.Ribbons[r];
		if (Rb.St.Num() < 2) continue;
		for (int32 End = 0; End < 2; ++End)
		{
			if (!(End == 0 ? Rb.bStartOnBoundary : Rb.bEndOnBoundary)) continue;
			FSeamOverhang& E = Out.AddDefaulted_GetRef();
			E.Ribbon = r;
			E.Station = End == 0 ? 0 : Rb.St.Num() - 1;
			const FOsdsRibbonStation& S = Rb.St[E.Station];
			E.C = S.C; E.R = S.R; E.HalfW = S.HalfW;
			E.Onward = End == 0 ? -S.T : S.T;
			E.SideM = Roads.TileSizeM;
		}
	}
	return Out;
}

OsdsTrackDetail::FCounts OsdsTrackDetail::Build(const OsdsTileDetail::FContext& X)
{
	FCounts Out;
	const FOsdsRoadNetwork& Roads = X.B.Roads;
	bool bAnyTrack = false;
	for (const FOsdsRibbon& R : Roads.Ribbons) bAnyTrack |= R.bTrack && R.St.Num() >= 2;
	if (!bAnyTrack) return Out;
	const FOsdsTrack* Track = OsdsTracks::Near(X.LonDeg, X.LatDeg);
	FOsdsTrackFrame Frame;
	const bool bOval = Track && OsdsTracks::MakeFrame(*Track, X.Data.Id, X.Side, Frame);
	FOsdsMeshData& Paint = X.B.Layer(EOsdsTileLayer::Paint);
	FOsdsMeshData& Concrete = X.B.Layer(EOsdsTileLayer::Concrete);
	FOsdsMeshData& Props = X.B.Layer(EOsdsTileLayer::Props);
	const FVector2d StartM = Track ? (OsdsGeo::LonLatToTile(Track->StartLon, Track->StartLat) - FVector2d(X.Data.Id.X, X.Data.Id.Y)) * X.Side : FVector2d(-1e9, -1e9);
	const bool bStartHere = Track && StartM.X >= 0.0 && StartM.Y >= 0.0 && StartM.X <= X.Side && StartM.Y <= X.Side;
	const TArray<FSeamOverhang> Overhangs = SeamOverhangs(Roads);
	// The oval's mapped loop in this tile's metres, and whether a wall point past this tile's edge is nobody else's:
	// the tile it lies in has none of the loop near it, so it builds no wall there (Michigan: the loop turns 7 m
	// inside a tile's corner and its wall stands in the next tile, which has no track; a 39 m gap).
	const bool bSeamCarry = CVarSeamCarry.GetValueOnAnyThread() != 0;
	TArray<FVector2d> LoopM;
	if (bOval && bSeamCarry) for (const FVector2d& LL : Track->LoopLonLat) LoopM.Add((OsdsGeo::LonLatToTile(LL.X, LL.Y) - FVector2d(X.Data.Id.X, X.Data.Id.Y)) * X.Side);
	auto NobodyElses = [&](const FVector2d& P)
	{
		const FVector2d Tile(FMath::FloorToDouble(P.X / X.Side), FMath::FloorToDouble(P.Y / X.Side));
		if (LoopM.Num() < 3 || (Tile.X == 0.0 && Tile.Y == 0.0)) return false;
		const FVector2d Corner = Tile * X.Side, Q = P - Corner;
		double Near = 0.0;
		for (int32 i = 0; i < LoopM.Num(); ++i)
		{
			const FVector2d A = LoopM[i] - Corner, B = LoopM[(i + 1) % LoopM.Num()] - Corner;
			const double Len = FVector2d::Distance(A, B);
			double T0 = 0.0, T1 = 1.0;
			if (Len < 1e-6 || !ClipToSquare(A, B, X.Side, T0, T1)) continue;
			// The part of the clipped piece within LoopNearM of the point.
			const FVector2d Dir = (B - A) / Len;
			const double Foot = FVector2d::DotProduct(Q - A, Dir), Off2 = (Q - A).SizeSquared() - Foot * Foot;
			if (Off2 >= LoopNearM * LoopNearM) continue;
			const double Half = FMath::Sqrt(LoopNearM * LoopNearM - Off2);
			Near += FMath::Max(0.0, FMath::Min(T1 * Len, Foot + Half) - FMath::Max(T0 * Len, Foot - Half));
		}
		return Near < LoopLeastM;
	};
	// The double yellow line at the bottom of the banking belongs to the tracks with the yellow line rule whose line is
	// yellow: Daytona and Talladega (Atlanta has the rule with a white line; Yahoo Sports, "What Is NASCAR's Double
	// Yellow Line Rule? Explained"). Elsewhere a white edge line (estimate): on Bristol it looked like a street's middle.
	const bool bYellowLine = bOval && (Track->Id == TEXT("daytona") || Track->Id == TEXT("talladega"));
	int32 StartRibbon = INDEX_NONE, StartStation = INDEX_NONE;
	double StartT = 0.0, StartDist = 1e9;

	for (int32 r = 0; r < Roads.Ribbons.Num(); ++r)
	{
		const FOsdsRibbon& R = Roads.Ribbons[r];
		const int32 NS = R.St.Num();
		if (!R.bTrack || NS < 2) continue;
		const int32 FirstLine = Paint.Indices.Num();

		// Per station: on the oval's loop (weight), which side is the outside (+1: the +R side).
		TArray<double> OnLoop, Outside;
		OnLoop.Init(0.0, NS); Outside.Init(0.0, NS);
		if (bOval)
		{
			for (int32 i = 0; i < NS; ++i)
			{
				double Slope = 0.0, W = 0.0, Sign = 0.0;
				if (OsdsTracks::BankAt(Frame, R.St[i].C, R.St[i].R, R.St[i].HalfW, Slope, W, Sign)) { OnLoop[i] = W; Outside[i] = Sign; }
			}
		}

		// Edge lines on both sides, except where another carriageway joins (a cut side).
		for (int32 i = 0; i + 1 < NS; ++i)
		{
			for (int32 Side = 0; Side < 2; ++Side)
			{
				const double Sign = Side == 0 ? -1.0 : 1.0;
				if (R.Sides[Side].Cut.IsValidIndex(i) && (R.Sides[Side].Cut[i] || R.Sides[Side].Cut[i + 1])) continue;
				const bool bInside = bYellowLine && !R.bPit && OnLoop[i] > 0.5 && Outside[i] != 0.0 && Sign != Outside[i];
				const double HalfW = R.St[i].HalfW;
				if (bInside)
				{
					// The double yellow line at the bottom of the banking.
					for (const double Off : { 0.0, 0.3 })
					{
						const double L = Sign * (HalfW - EdgeInsetM - Off);
						PaintQuad(Paint, R, i, 0.0, 1.0, L - 0.5 * 0.12, L + 0.5 * 0.12, LiftM, Yellow);
						++Out.LineQuads;
					}
				}
				else
				{
					const double L = Sign * (HalfW - EdgeInsetM);
					PaintQuad(Paint, R, i, 0.0, 1.0, L - 0.5 * EdgeLineM, L + 0.5 * EdgeLineM, LiftM, White);
					++Out.LineQuads;
				}
			}
		}

		if (X.Web) X.Web->Add({ EOsdsTileLayer::Paint, FirstLine, Paint.Indices.Num(), OsdsSeamWeb::EKind::Paint, r });

		// The start/finish line: the racing-surface station nearest the curated start point.
		if (bStartHere && !R.bPit)
		{
			for (int32 i = 0; i + 1 < NS; ++i)
			{
				const FVector2d A = R.St[i].C, B = R.St[i + 1].C;
				const double L2 = FMath::Max((B - A).SizeSquared(), 1e-9);
				const double T = FMath::Clamp(FVector2d::DotProduct(StartM - A, B - A) / L2, 0.0, 1.0);
				const double D = FVector2d::Distance(StartM, A + (B - A) * T);
				if (D < StartDist && D < R.St[i].HalfW + 6.0) { StartDist = D; StartRibbon = r; StartStation = i; StartT = T; }
			}
		}

		// No wall on another carriageway at the same level: where a road course, an apron or an access
		// road shares the oval and parts from it, the outermost surface keeps the wall (Kansas: the road
		// course leaves the front stretch 3 m inside the oval's edge, and its wall stood on the oval). The
		// other carriageways are carried on straight from their ends on a Seam too.
		// For the outside wall, another piece of the oval's own loop (the loop cut at a seam or a split) never takes it away: the
		// wall stands on the loop's outside edge, where the pieces only touch. Their edges differ by centimetres, and
		// a piece's end carried straight on from a Seam leans out on a bend, so the check put up to 27 m gaps in the
		// catch fence next to seams (OSDS.World.Tracks.OvalCatchFence; owner bug 2026-12-21).
		auto LoopPiece = [&](int32 o, int32 k)
		{
			const FOsdsRibbon& O = Roads.Ribbons[o];
			if (!bOval || !O.bTrack || O.bPit || !O.St.IsValidIndex(k)) return false;
			double Slope = 0.0, W = 0.0, Sign = 0.0;
			return OsdsTracks::BankAt(Frame, O.St[k].C, O.St[k].R, O.St[k].HalfW, Slope, W, Sign) && W >= OnLoopWeight;
		};
		auto OnOther = [&](const FVector2d& P, double Z, bool bOutsideWall = false)
		{
			FOsdsRoadHit Hit;
			if (Roads.FindCarriageway(P, Hit, r, 0.0, MIN_int32, Z, OtherLevelM, OtherLevelM)
				&& !(bOutsideWall && LoopPiece(Hit.Ribbon, Hit.Station) && FMath::Abs(Hit.Lateral) > Hit.HalfW - 0.5)) return true;
			for (const FSeamOverhang& E : Overhangs)
			{
				double Lateral = 0.0;
				if (E.Ribbon == r || !E.Covers(P, 0.0, Lateral) || (bOutsideWall && LoopPiece(E.Ribbon, E.Station))) continue;
				if (FMath::Abs(Roads.Ribbons[E.Ribbon].CarriagewayHeight(E.Station, Lateral) - Z) <= OtherLevelM) return true;
			}
			return false;
		};

		// The oval's outside wall: SAFER barrier, concrete wall and catch fence, where the station is on the loop.
		// Each tile builds the wall inside its own square only (and past it where no other tile will: NobodyElses), and at a ribbon end on a Seam the
		// ribbon is carried on straight far enough for its wall to reach that edge: a station's normal leans
		// across a seam, so its wall ended up to 4 m inside the next tile, where that tile's own carriageways
		// are (Kansas: a wall end stood on the oval's racing surface past the seam; the test car hit it).
		if (bOval && !R.bPit)
		{
			struct FWallEnd { FVector2d C = FVector2d::ZeroVector, R = FVector2d::ZeroVector; double HalfW = 0.0, Edge = 0.0, S = 0.0; };
			const double WallMid = SaferDepthM + 0.5 * WallDepthM;
			auto EndAt = [&](int32 k, double Sign)
			{
				const FOsdsRibbonStation& St = R.St[k];
				FWallEnd E;
				E.C = St.C; E.R = St.R; E.HalfW = St.HalfW; E.S = St.S;
				E.Edge = R.CarriagewayHeight(k, Sign * St.HalfW);
				return E;
			};
			auto Lerp = [](const FWallEnd& A, const FWallEnd& B, double T)
			{
				FWallEnd E;
				E.C = FMath::Lerp(A.C, B.C, T); E.R = FMath::Lerp(A.R, B.R, T).GetSafeNormal();
				E.HalfW = FMath::Lerp(A.HalfW, B.HalfW, T); E.Edge = FMath::Lerp(A.Edge, B.Edge, T); E.S = FMath::Lerp(A.S, B.S, T);
				return E;
			};
			// The segments: the ribbon's own, and one carried on past each end that lies on a Seam.
			struct FWallSeg { FWallEnd A, B; double Sign = 0.0; bool bCarried = false; };
			const double SideM0 = X.Side;
			TArray<FWallSeg> Segs;
			for (int32 i = 0; i + 1 < NS; ++i)
			{
				if (OnLoop[i] < OnLoopWeight || OnLoop[i + 1] < OnLoopWeight || Outside[i] == 0.0 || Outside[i] != Outside[i + 1]) continue;
				const double Sign = Outside[i];
				const int32 Side = Sign > 0.0 ? 1 : 0;
				if (R.Sides[Side].Cut.IsValidIndex(i) && (R.Sides[Side].Cut[i] || R.Sides[Side].Cut[i + 1])) continue;
				Segs.Add({ EndAt(i, Sign), EndAt(i + 1, Sign), Sign });
			}
			// A whole lap in one ribbon: its two ends keep the mapped line's directions, so where the line bends at
			// that point their outside edges stand apart (Bristol's curated loop: 2 to 3 m). One more piece joins them.
			if (bSeamCarry && NS > 2 && !R.bStartOnBoundary && !R.bEndOnBoundary && FVector2d::Distance(R.St[0].C, R.St.Last().C) < LapJoinM
				&& FVector2d::DotProduct(R.St[0].T, R.St.Last().T) > 0.5
				&& OnLoop[0] >= OnLoopWeight && OnLoop[NS - 1] >= OnLoopWeight && Outside[0] != 0.0 && Outside[0] == Outside[NS - 1])
			{
				const int32 Side = Outside[0] > 0.0 ? 1 : 0;
				const TArray<uint8>& Cut = R.Sides[Side].Cut;
				const FWallEnd A = EndAt(NS - 1, Outside[0]);
				FWallEnd B = EndAt(0, Outside[0]);
				const double Apart = FVector2d::Distance(A.C + A.R * (Outside[0] * (A.HalfW + WallMid)), B.C + B.R * (Outside[0] * (B.HalfW + WallMid)));
				B.S = A.S + Apart;
				if (Apart > 0.05 && !(Cut.IsValidIndex(NS - 1) && (Cut[0] || Cut[NS - 1]))) Segs.Add({ A, B, Outside[0] });
			}
			for (int32 End = 0; End < 2; ++End)
			{
				const int32 k = End == 0 ? 0 : NS - 1;
				if (!(End == 0 ? R.bStartOnBoundary : R.bEndOnBoundary) || OnLoop[k] < OnLoopWeight || Outside[k] == 0.0) continue;
				const int32 Side = Outside[k] > 0.0 ? 1 : 0;
				if (R.Sides[Side].Cut.IsValidIndex(k) && R.Sides[Side].Cut[k]) continue;
				const FWallEnd At = EndAt(k, Outside[k]);
				FWallEnd Past = At;
				const FVector2d Onward = End == 0 ? -R.St[k].T : R.St[k].T;
				// Far enough on for the wall line to reach the seam: where the loop crosses the seam at a slant (in a
				// turn), the wall, HalfW + 2 m out to the side, meets the seam further on by that offset times the
				// slant's tangent. A fixed length left 3-27 m of wall and catch fence out just past the seam at nine
				// ovals (OSDS.World.Tracks.OvalCatchFence; owner bug 2026-12-21). The line is clipped to the square.
				const FVector2d C0 = R.St[k].C;
				const double ToEdge[4] = { C0.X, C0.Y, SideM0 - C0.X, SideM0 - C0.Y };
				int32 Edge = 0;
				for (int32 e = 1; e < 4; ++e) if (ToEdge[e] < ToEdge[Edge]) Edge = e;
				const FVector2d SeamOut = Edge == 0 ? FVector2d(-1, 0) : Edge == 1 ? FVector2d(0, -1) : Edge == 2 ? FVector2d(1, 0) : FVector2d(0, 1);
				const double Cos = FMath::Clamp(FMath::Abs(FVector2d::DotProduct(Onward, SeamOut)), 0.25, 1.0);
				const double Offset = At.HalfW + SaferDepthM + WallDepthM;
				const double Ext = Offset + 2.0 + (bSeamCarry ? Offset * FMath::Sqrt(1.0 - Cos * Cos) / Cos : 0.0); // 2 m to spare (estimate)
				Past.C = At.C + Onward * Ext;
				Past.S = At.S + (End == 0 ? -Ext : Ext);
				Segs.Add(End == 0 ? FWallSeg{ Past, At, Outside[k], true } : FWallSeg{ At, Past, Outside[k], true });
			}
			const double SideM = X.Side;
			Segs.Sort([](const FWallSeg& A, const FWallSeg& B) { return A.A.S < B.A.S; });
			double NextPostS = Segs.Num() > 0 ? FMath::CeilToDouble(Segs[0].A.S / FenceSpacingM) * FenceSpacingM : 0.0;
			for (const FWallSeg& Seg : Segs)
			{
				const double Sign = Seg.Sign;
				// The part of the segment whose wall line lies in this tile's square, less the stretches that
				// would stand on another carriageway (checked all along, front and back of the wall).
				const FVector2d W0 = Seg.A.C + Seg.A.R * (Sign * (Seg.A.HalfW + WallMid));
				const FVector2d W1 = Seg.B.C + Seg.B.R * (Sign * (Seg.B.HalfW + WallMid));
				const double SegM = FVector2d::Distance(W0, W1);
				TArray<FVector2d> Parts;
				double T0 = 0.0, T1 = 1.0;
				const bool bHere = ClipToSquare(W0, W1, SideM, T0, T1);
				if (bHere) Parts.Add(FVector2d(T0, T1));
				if (bSeamCarry && !Seg.bCarried)
				{
					// Past this tile's edge, only what no other tile builds.
					auto Theirs = [&](double T) { return !NobodyElses(FMath::Lerp(W0, W1, T)); };
					if (!bHere) Parts = ClearSpans(0.0, 1.0, SegM, Theirs);
					else
					{
						if (T1 < 1.0) Parts.Append(ClearSpans(T1, 1.0, SegM, Theirs));
						if (T0 > 0.0) Parts.Insert(ClearSpans(0.0, T0, SegM, Theirs), 0);
					}
				}
				auto Blocked = [&](double T)
				{
					const FWallEnd At = Lerp(Seg.A, Seg.B, T);
					for (const double Off : { 0.05, SaferDepthM + WallDepthM })
					{
						if (OnOther(At.C + At.R * (Sign * (At.HalfW + Off)), At.Edge, true)) return true;
					}
					return false;
				};
				TArray<FVector2d> Spans;
				for (const FVector2d& Part : Parts) Spans.Append(ClearSpans(Part.X, Part.Y, SegM, Blocked));
				for (const FVector2d& Span : Spans)
				{
					const FWallEnd Ends[2] = { Lerp(Seg.A, Seg.B, Span.X), Lerp(Seg.A, Seg.B, Span.Y) };
					const double Edge[2] = { Ends[0].Edge, Ends[1].Edge };
					FVector Foot[2], Barrier[2], WallIn[2], WallOut[2];
					for (int32 e = 0; e < 2; ++e)
					{
						const FWallEnd& St = Ends[e];
						Foot[e] = Cm(St.C + St.R * (Sign * St.HalfW), Edge[e] - 0.05);
						Barrier[e] = Cm(St.C + St.R * (Sign * (St.HalfW + 0.05)), Edge[e] - 0.3);
						WallIn[e] = Cm(St.C + St.R * (Sign * (St.HalfW + SaferDepthM)), Edge[e] - 0.3);
						WallOut[e] = Cm(St.C + St.R * (Sign * (St.HalfW + SaferDepthM + WallDepthM)), Edge[e] - 3.0);
					}
					const FVector2d Rn = Ends[0].R * Sign;
					const FVector Toward(-Rn.X, -Rn.Y, 0.0); // the wall's track face looks back at the track
					const FVector Away(Rn.X, Rn.Y, 0.0);
					const FVector Up = FVector::UpVector;
					auto Z = [](FVector P, double Zm) { P.Z = Zm * 100.0; return P; };
					// The SAFER barrier: a face of steel tubes 1.05 m tall just off the paved edge, and its top.
					Face(Concrete, Barrier[0], Barrier[1], Z(Barrier[1], Edge[1] + SaferTopM), Z(Barrier[0], Edge[0] + SaferTopM), Toward);
					Face(Concrete, Z(Barrier[0], Edge[0] + SaferTopM), Z(Barrier[1], Edge[1] + SaferTopM), Z(WallIn[1], Edge[1] + SaferTopM), Z(WallIn[0], Edge[0] + SaferTopM), Up);
					// The concrete wall behind it: its face above the barrier, its top and its back.
					Face(Concrete, Z(WallIn[0], Edge[0] + SaferTopM), Z(WallIn[1], Edge[1] + SaferTopM), Z(WallIn[1], Edge[1] + WallTopM), Z(WallIn[0], Edge[0] + WallTopM), Toward);
					const FVector OutTop0 = Z(WallOut[0], Edge[0] + WallTopM), OutTop1 = Z(WallOut[1], Edge[1] + WallTopM);
					Face(Concrete, Z(WallIn[0], Edge[0] + WallTopM), Z(WallIn[1], Edge[1] + WallTopM), OutTop1, OutTop0, Up);
					Face(Concrete, WallOut[1], WallOut[0], OutTop0, OutTop1, Away);
					// The strip between the paved edge and the barrier's foot.
					Face(Concrete, Foot[0], Foot[1], Barrier[1] + FVector(0, 0, 25.0), Barrier[0] + FVector(0, 0, 25.0), Up);
					++Out.WallSegments;
					// The catch fence: posts on the wall top, cables between them (drawn per segment).
					for (; NextPostS <= Ends[1].S; NextPostS += FenceSpacingM)
					{
						if (NextPostS < Ends[0].S) continue;
						const double T = (NextPostS - Ends[0].S) / FMath::Max(Ends[1].S - Ends[0].S, 1e-6);
						const FWallEnd At = Lerp(Ends[0], Ends[1], T);
						Post(Props, Cm(At.C + At.R * (Sign * (At.HalfW + WallMid)), At.Edge + WallTopM), PostHalfM, FenceTopM - WallTopM);
						++Out.FencePosts;
					}
					if (CVarFenceMesh.GetValueOnAnyThread() != 0)
					{
						auto On = [&](double T)
						{
							const FWallEnd At = Lerp(Ends[0], Ends[1], T);
							const FVector2d P = At.C + At.R * (Sign * (At.HalfW + WallMid));
							return FVector3d(P.X, P.Y, At.Edge + WallTopM);
						};
						const double Long = FVector3d::Dist(On(0.0), On(1.0));
						const int32 Panels = FMath::Max(1, FMath::RoundToInt(Long / OsdsVenueMeshes::FencePanelM));
						for (int32 p = 0; p < Panels && Long > 0.3; ++p)
						{
							const FVector3d A = On(static_cast<double>(p) / Panels), C = On((p + 1.0) / Panels), D = C - A;
							FOsdsVenueInstance I;
							I.Kind = EOsdsVenueMesh::CatchFence;
							I.LocationCm = FVector(0.5 * (A + C) * 100.0);
							I.YawDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(D.Y, D.X)));
							I.PitchDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(D.Z, D.Size2D())));
							I.Scale = FVector3f(static_cast<float>(D.Size() / OsdsVenueMeshes::FencePanelM), 1.f, 1.f);
							X.B.VenueInstances.Add(I);
						}
					}
					for (const double H : { 0.6, 1.9, 3.2, 4.5, FenceTopM - WallTopM - 0.05 })
					{
						const double Lw = WallMid - 0.04;
						FVector P[2];
						for (int32 e = 0; e < 2; ++e) P[e] = Cm(Ends[e].C + Ends[e].R * (Sign * (Ends[e].HalfW + Lw)), Edge[e] + WallTopM + H);
						const int32 Before = Props.UV1.Num();
						Face(Props, P[0], P[1], P[1] + FVector(0, 0, 4.0), P[0] + FVector(0, 0, 4.0), Toward, true, FenceGrey);
						Face(Props, P[1], P[0], P[0] + FVector(0, 0, 4.0), P[1] + FVector(0, 0, 4.0), Away, true, FenceGrey);
						if (OsdsThin::IsOn())
						{
							// A car still meets the cable; what is seen of it fades where it is thinner than a pixel.
							for (int32 v = Before; v < Props.UV1.Num(); ++v) Props.UV1[v].X = OsdsThin::SolidOnly;
							const FVector3d Mid(0.0, 0.0, 0.02);
							OsdsThin::AddWire(X.B.Thin, FVector3d(P[0]) / 100.0 + Mid, FVector3d(P[1]) / 100.0 + Mid, 0.04, FenceGrey);
						}
					}
				}
			}
		}

		// The pit wall: on the pit road's track side, where the racing surface runs alongside.
		if (bOval && R.bPit)
		{
			const double TrackHalf = 0.5 * (Track ? Track->WidthM : 14.0);
			for (int32 i = 0; i + 1 < NS; ++i)
			{
				double Dist[2] = { 0, 0 };
				int32 Side = INDEX_NONE;
				bool bOk = true;
				for (int32 e = 0; e < 2; ++e)
				{
					const FOsdsRibbonStation& St = R.St[i + e];
					double DL = 0, DR = 0; FVector2d On;
					Frame.Nearest(St.C - St.R * (St.HalfW + 1.0), DL, On);
					Frame.Nearest(St.C + St.R * (St.HalfW + 1.0), DR, On);
					const int32 S = DR < DL ? 1 : 0;
					if (Side != INDEX_NONE && S != Side) bOk = false;
					Side = S;
					Dist[e] = FMath::Min(DL, DR);
					// Room for a wall between the two carriageways, and the track close by (not a garage lane).
					if (Dist[e] < TrackHalf + 1.5 || Dist[e] > TrackHalf + 30.0) bOk = false;
				}
				if (!bOk || (R.Sides[Side].Cut.IsValidIndex(i) && (R.Sides[Side].Cut[i] || R.Sides[Side].Cut[i + 1]))) continue;
				const double Sign = Side == 1 ? 1.0 : -1.0;
				const FOsdsRibbonStation& SA = R.St[i];
				const FOsdsRibbonStation& SB = R.St[i + 1];
				const double EdgeA = R.CarriagewayHeight(i, Sign * SA.HalfW), EdgeB = R.CarriagewayHeight(i + 1, Sign * SB.HalfW);
				// A point Off metres beyond the paved edge at share T of the segment.
				auto At = [&](double T, double Off)
				{
					const FVector2d A = SA.C + SA.R * (Sign * (SA.HalfW + Off)), B = SB.C + SB.R * (Sign * (SB.HalfW + Off));
					return FMath::Lerp(A, B, T);
				};
				// Inside this tile's square only (a pit wall's end leaned across the seam onto the next tile's
				// pit lane at Phoenix), and never on another carriageway, as the outside wall.
				double T0 = 0.0, T1 = 1.0;
				if (!ClipToSquare(At(0.0, 0.5), At(1.0, 0.5), X.Side, T0, T1)) continue;
				auto Blocked = [&](double T)
				{
					const double Z = FMath::Lerp(EdgeA, EdgeB, T);
					return OnOther(At(T, 0.2), Z) || OnOther(At(T, 0.8), Z);
				};
				for (const FVector2d& Span : ClearSpans(T0, T1, FVector2d::Distance(At(0.0, 0.5), At(1.0, 0.5)), Blocked))
				{
					const double Edge[2] = { FMath::Lerp(EdgeA, EdgeB, Span.X), FMath::Lerp(EdgeA, EdgeB, Span.Y) };
					const FVector In[2] = { Cm(At(Span.X, 0.2), Edge[0] - 0.5), Cm(At(Span.Y, 0.2), Edge[1] - 0.5) };
					const FVector OutP[2] = { Cm(At(Span.X, 0.8), Edge[0] - 0.5), Cm(At(Span.Y, 0.8), Edge[1] - 0.5) };
					const FVector2d Rn = R.St[i].R * Sign;
					auto Z = [](FVector P, double Zm) { P.Z = Zm * 100.0; return P; };
					Face(Concrete, In[0], In[1], Z(In[1], Edge[1] + PitWallTopM), Z(In[0], Edge[0] + PitWallTopM), FVector(-Rn.X, -Rn.Y, 0.0));
					Face(Concrete, Z(In[0], Edge[0] + PitWallTopM), Z(In[1], Edge[1] + PitWallTopM), Z(OutP[1], Edge[1] + PitWallTopM), Z(OutP[0], Edge[0] + PitWallTopM), FVector::UpVector);
					Face(Concrete, OutP[1], OutP[0], Z(OutP[0], Edge[0] + PitWallTopM), Z(OutP[1], Edge[1] + PitWallTopM), FVector(Rn.X, Rn.Y, 0.0));
					++Out.WallSegments;
				}
			}
		}

		// Road-course kerbs: red and white blocks on the inside of a corner and the outside of its exit.
		if (!R.bPit && (!bOval || OnLoop.ContainsByPredicate([](double W) { return W < 0.05; })))
		{
			for (int32 i = 0; i + 1 < NS; ++i)
			{
				if (bOval && OnLoop[i] > 0.05) continue;
				double InsideSign = 0.0;
				if (FMath::Abs(CurvatureAt(R, i, 10.0)) < 1.0 / KerbRadiusM)
				{
					// Past the corner's end: the outside of its exit, where the line runs out to the edge (28 m, estimate).
					if (CVarExitKerbs.GetValueOnAnyThread() == 0) continue;
					const int32 Back = R.St[i].Travel < 0 ? 1 : -1;
					for (int32 k = i + Back; k >= 0 && k < NS && FMath::Abs(R.St[k].S - R.St[i].S) < 28.0; k += Back)
					{
						const double K = CurvatureAt(R, k, 10.0);
						if (FMath::Abs(K) < 1.0 / KerbRadiusM) continue;
						InsideSign = K > 0.0 ? -1.0 : 1.0; // + curvature turns toward +R: its outside is -R
						break;
					}
					const int32 Side = InsideSign > 0.0 ? 1 : 0;
					if (InsideSign == 0.0 || (R.Sides[Side].Cut.IsValidIndex(i) && (R.Sides[Side].Cut[i] || R.Sides[Side].Cut[i + 1]))) continue;
				}
				else
				{
					// The inside is the side the road turns toward (read from the tangent 5 stations on).
					const FVector2d Ahead = R.St[FMath::Min(i + 5, NS - 1)].T;
					const double Toward = FVector2d::DotProduct(Ahead - R.St[i].T, R.St[i].R);
					InsideSign = Toward >= 0.0 ? 1.0 : -1.0;
				}
				const double HalfW = R.St[i].HalfW;
				const double Seg = FMath::Max(R.St[i + 1].S - R.St[i].S, 1e-6);
				for (double S = FMath::CeilToDouble(R.St[i].S / KerbBlockM) * KerbBlockM; S < R.St[i + 1].S; S += KerbBlockM)
				{
					const double T0 = (S - R.St[i].S) / Seg;
					const double T1 = FMath::Min((S + KerbBlockM - R.St[i].S) / Seg, 1.0);
					const bool bRed = (FMath::FloorToInt(S / KerbBlockM) & 1) == 0;
					const double L1 = InsideSign * HalfW, L0 = InsideSign * (HalfW - KerbWidthM);
					PaintQuad(Paint, R, i, T0, T1, FMath::Min(L0, L1), FMath::Max(L0, L1), KerbLiftM, bRed ? KerbRed : KerbWhite, KerbRiseM);
					// The same ramp in concrete just under the paint: the wheels ride up it (Concrete collides).
					PaintQuad(Concrete, R, i, T0, T1, FMath::Min(L0, L1), FMath::Max(L0, L1), KerbBaseLiftM, FLinearColor(0.f, 0.f, 0.f, 1.f), KerbRiseM);
					++Out.KerbBlocks;
				}
			}
		}
	}

	// Pit boxes along the pit lane's side away from the track, by the start: 8.5 x 4.5 m each (28 by 15 ft; estimate).
	if (CVarTrackPaint.GetValueOnAnyThread() != 0 && Track && Track->IsRaceway())
	{
		for (const FOsdsRibbon& R : Roads.Ribbons)
		{
			if (!R.bPit || R.St.Num() < 3) continue;
			constexpr double BoxM = 8.5, DeepM = 4.5, Line = 0.1;
			for (int32 i = 1; i + 1 < R.St.Num(); ++i)
			{
				const FOsdsRibbonStation& A = R.St[i];
				if (FVector2d::Distance(A.C, StartM) > 190.0 || A.HalfW < 4.0 || FMath::Abs(CurvatureAt(R, i, 15.0)) > 1.0 / 400.0) continue;
				const double Da = OsdsTrackVenue::RacingEdgeM(Roads, A.C + A.R * (A.HalfW + 2.0), 120.0), Db = OsdsTrackVenue::RacingEdgeM(Roads, A.C - A.R * (A.HalfW + 2.0), 120.0);
				if (FMath::Min(Da, Db) >= 110.0 || FMath::Abs(Da - Db) < 2.0) continue;
				const int32 Side = Da > Db ? 1 : 0;
				if (R.Sides[Side].Cut.IsValidIndex(i) && (R.Sides[Side].Cut[i] || R.Sides[Side].Cut[i + 1])) continue;
				const double Sign = Side == 1 ? 1.0 : -1.0, In = Sign * (A.HalfW - DeepM), Out2 = Sign * (A.HalfW - EdgeInsetM), S1 = R.St[i + 1].S;
				PaintAlong(Paint, R, A.S, S1, In - 0.5 * Line, In + 0.5 * Line, LiftM + 0.002, White);
				for (double S = FMath::CeilToDouble(A.S / BoxM) * BoxM; S < S1; S += BoxM)
				{
					PaintAlong(Paint, R, S, S + Line, FMath::Min(In, Out2), FMath::Max(In, Out2), LiftM + 0.002, White);
					++Out.LineQuads;
				}
			}
		}
	}

	if (StartRibbon != INDEX_NONE)
	{
		const FOsdsRibbon& R = Roads.Ribbons[StartRibbon];
		const double Seg = FMath::Max(R.St[StartStation + 1].S - R.St[StartStation].S, 1e-6);
		const double Half = 0.5 * StartLineM / Seg;
		const double HalfW = R.St[StartStation].HalfW;
		PaintQuad(Paint, R, StartStation, FMath::Max(StartT - Half, 0.0), FMath::Min(StartT + Half, 1.0), -HalfW, HalfW, LiftM + 0.002, White);
		if (X.Web)
		{
			OsdsSeamWeb::FSpan Line{ EOsdsTileLayer::Paint, Paint.Indices.Num() - 6, Paint.Indices.Num(), OsdsSeamWeb::EKind::Paint, StartRibbon };
			Line.LiftCm = (LiftM + 0.002) * 100.0;
			X.Web->Add(MoveTemp(Line));
		}
		if (CVarTrackPaint.GetValueOnAnyThread() != 0)
		{
			// Chequers on the stripe: two rows of 0.45 m squares (estimate).
			const FLinearColor Black(0.02f, 0.02f, 0.02f, 1.f);
			const double S0 = FMath::Lerp(R.St[StartStation].S, R.St[StartStation + 1].S, StartT), Square = 0.5 * StartLineM;
			const int32 N = FMath::FloorToInt(2.0 * HalfW / Square);
			for (int32 k = 0; k < N; ++k)
			{
				const double L = -0.5 * N * Square + k * Square, A = (k & 1) ? S0 - Square : S0;
				PaintAlong(Paint, R, A, A + Square, L, L + Square, LiftM + 0.004, Black);
			}
			// A road course's grid: boxes in two staggered columns, 8 m from one place to the next (estimate).
			if (Track && Track->Kind == EOsdsTrackKind::Road && Track->bHasBearing)
			{
				const double B = FMath::DegreesToRadians(Track->BearingDeg);
				const double Ahead = FVector2d::DotProduct(R.St[StartStation].T, FVector2d(FMath::Sin(B), -FMath::Cos(B))) >= 0.0 ? 1.0 : -1.0;
				for (int32 k = 0; k < 24; ++k)
				{
					const double Nose = S0 - Ahead * (6.0 + 8.0 * k), Lat = (k & 1 ? 0.45 : -0.45) * HalfW, Line = 0.12;
					if (Nose < R.St[0].S + 2.0 || Nose > R.St.Last().S - 2.0) break;
					PaintAlong(Paint, R, Nose - 0.5 * Line, Nose + 0.5 * Line, Lat - 1.25, Lat + 1.25, LiftM + 0.002, White);
					for (const double Edge : { Lat - 1.25, Lat + 1.25 - Line })
					{
						PaintAlong(Paint, R, FMath::Min(Nose, Nose - Ahead * 1.0), FMath::Max(Nose, Nose - Ahead * 1.0), Edge, Edge + Line, LiftM + 0.002, White);
					}
				}
			}
		}
		Out.bStartLine = true;
	}
	return Out;
}
