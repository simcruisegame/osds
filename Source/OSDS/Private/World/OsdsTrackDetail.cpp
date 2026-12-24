// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsTrackDetail.h"

#include "HAL/IConsoleManager.h"
#include "OsdsThin.h"
#include "OsdsTrackCard.h"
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
static TAutoConsoleVariable<int32> CVarWallByLap(
	TEXT("osds.Track.WallByLap"), 1,
	TEXT("An oval's outside wall and catch fence, in new tiles: 1 each tile builds them along its own stretch of the lap, once, broken only where a mapped road goes out through them; 0 as before 4.3.0 (cut at the tile's edge and carried on straight: steps, doubled posts and gaps beside seams and forks)."), ECVF_Default);
static TAutoConsoleVariable<int32> CVarExitKerbs(
	TEXT("osds.Track.ExitKerbs"), 1,
	TEXT("Kerbs outside a road course's corner exits too, in new tiles: 0 inside only, 1 on."), ECVF_Default);
static TAutoConsoleVariable<int32> CVarWholeKerbs(
	TEXT("osds.Track.WholeKerbs"), 1,
	TEXT("1 (default): a road course's kerb is one unbroken strip, in new tiles. 0: a block cut at a road station is not finished, which leaves gaps, as in 4.3."), ECVF_Default);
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
	constexpr double GateReachM = 40.0;      // a road is followed this far from the wall to see whether it goes out through it (estimate)
	constexpr double GateMarginM = 0.3;      // the wall ends this far beside a gate's road (estimate)
	constexpr double GateInM = 4.0;          // a street is looked for this far inside the lap's edge; one that stops at the edge is a tunnel's mouth (estimate)
	constexpr double GateWalkM = 20.0;       // ... at most this far straight on from its end (estimate)
	constexpr double MitreM = 12.0;          // over this from a ribbon's end the wall turns to the lap's own way out (estimate)
	constexpr double PokeReachM = 3.0;       // another track's corner past the lap's edge pushes the wall out by this much at most (estimate)
	constexpr double WallEaseSlope = 0.05;   // ... and it eases back by 1 in 20 (estimate)
	constexpr double PitStubM = 15.0;        // a piece of pit wall shorter than this is a remnant, not a wall (estimate)
	constexpr double WallLeastM = 8.0;       // less of the outside wall than this between two gates is a remnant, not a wall (estimate)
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

TArray<double> OsdsTrackDetail::FencePostsAlong(double LengthM)
{
	TArray<double> Out;
	if (LengthM <= 0.0) return Out;
	const int32 N = FMath::Max(1, FMath::RoundToInt(LengthM / FenceSpacingM));
	for (int32 i = 0; i < N; ++i) Out.Add((i + 0.5) * LengthM / N);
	return Out;
}

TArray<OsdsTrackDetail::FKerbPiece> OsdsTrackDetail::KerbPieces(double S0, double S1, double BlockM)
{
	TArray<FKerbPiece> Out;
	if (BlockM <= 0.0) return Out;
	for (int32 K = FMath::FloorToInt32(S0 / BlockM + 1e-9); K * BlockM < S1; ++K)
	{
		FKerbPiece Piece;
		Piece.From = FMath::Max(S0, K * BlockM);
		Piece.To = FMath::Min(S1, (K + 1) * BlockM);
		Piece.BlockIndex = K;
		if (Piece.To - Piece.From > 1e-6) Out.Add(Piece);
	}
	return Out;
}

TArray<FVector2d> OsdsTrackDetail::WallFeet(const TArray<TPair<FVector2d, FVector2d>>& Pieces, TFunctionRef<double(const FVector2d&)> GroundAt,
	TFunctionRef<bool(const FVector2d&)> GoesOn)
{
	constexpr double StepM = 0.5;   // a quarter of a ground cell (2.2 m), so every rise the ground can have is met
	constexpr double JointM = 0.05;
	const int32 Num = Pieces.Num();
	// How far the ground along each piece stands over the line between the ground at its ends: 0 on an even slope.
	TArray<double> Rise;
	for (const TPair<FVector2d, FVector2d>& P : Pieces)
	{
		const int32 Steps = FMath::Max(1, FMath::CeilToInt32(FVector2d::Distance(P.Key, P.Value) / StepM));
		const double Za = GroundAt(P.Key), Zb = GroundAt(P.Value);
		double Most = 0.0;
		for (int32 k = 1; k < Steps; ++k)
		{
			const double T = static_cast<double>(k) / Steps;
			Most = FMath::Max(Most, GroundAt(FMath::Lerp(P.Key, P.Value, T)) - FMath::Lerp(Za, Zb, T));
		}
		Rise.Add(Most);
	}
	TArray<FVector2d> Out;
	for (int32 i = 0; i < Num; ++i)
	{
		const int32 Before = (i + Num - 1) % Num, After = (i + 1) % Num;
		double A = Rise[i], B = Rise[i];
		if (FVector2d::Distance(Pieces[Before].Value, Pieces[i].Key) < JointM) A = FMath::Max(A, Rise[Before]);
		if (FVector2d::Distance(Pieces[After].Key, Pieces[i].Value) < JointM) B = FMath::Max(B, Rise[After]);
		if (GoesOn(Pieces[i].Key)) A = 0.0;
		if (GoesOn(Pieces[i].Value)) B = 0.0;
		Out.Emplace(GroundAt(Pieces[i].Key) + A, GroundAt(Pieces[i].Value) + B);
	}
	return Out;
}

TArray<bool> OsdsTrackDetail::KeepLongRuns(const TArray<TPair<FVector2d, FVector2d>>& Pieces, double LeastM, TFunctionRef<bool(const FVector2d&)> GoesOn)
{
	TArray<bool> Keep;
	Keep.Init(true, Pieces.Num());
	for (int32 i = 0; i < Pieces.Num();)
	{
		int32 j = i;
		double Length = FVector2d::Distance(Pieces[i].Key, Pieces[i].Value);
		while (j + 1 < Pieces.Num() && FVector2d::Distance(Pieces[j].Value, Pieces[j + 1].Key) < 0.5)
		{
			++j;
			Length += FVector2d::Distance(Pieces[j].Key, Pieces[j].Value);
		}
		if (Length < LeastM && !GoesOn(Pieces[i].Key) && !GoesOn(Pieces[j].Value))
		{
			for (int32 k = i; k <= j; ++k) Keep[k] = false;
		}
		i = j + 1;
	}
	return Keep;
}

double OsdsTrackDetail::FootDropM(const FVector2d& A, const FVector2d& B, double Za, double Zb, double HalfM, TFunctionRef<double(const FVector2d&)> GroundAt)
{
	const FVector2d T = (B - A).GetSafeNormal(), Side = FVector2d(-T.Y, T.X) * HalfM;
	const int32 N = FMath::Max(1, FMath::CeilToInt(FVector2d::Distance(A, B)));
	double Drop = 0.0;
	for (int32 i = 0; i <= N; ++i)
	{
		const double Share = static_cast<double>(i) / N;
		const FVector2d P = FMath::Lerp(A, B, Share);
		for (const double S : { -1.0, 1.0 }) Drop = FMath::Max(Drop, FMath::Lerp(Za, Zb, Share) - GroundAt(P + Side * S));
	}
	return FMath::Min(Drop, 6.0); // deeper is a tunnel's mouth or a bridge, not a dip (estimate)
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

bool OsdsTrackDetail::WallFootStands(double PastTopM, bool bYields)
{
	return PastTopM >= (bYields ? -WallInYieldM : -WallInLapM);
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
	// The double yellow line at the bottom of the banking, where the track's data says its line is yellow (out_of_bounds_line,
	// with its source). Elsewhere a white edge line (estimate): on Bristol a yellow one looked like a street's middle.
	const bool bYellowLine = bOval && Track->bYellowInsideLine;
	// osds.Track.WallByLap. The wall belongs to the lap: each tile builds it beside its own stations, wherever the wall itself
	// stands. Cut at the tile's edge it needed the next tile's lap carried on straight to meet it, over 40 m and more where
	// the lap crosses a seam at a slant: a step where the straight line ended (Kansas' start line), and two walls, each with
	// its posts, where that line reached further than LoopNearM (Kansas before turn 1). Both tiles share the lap's section on a seam.
	const bool bByLap = bOval && CVarWallByLap.GetValueOnAnyThread() != 0;
	auto PastTop = [&](const FVector2d& P) { return -OsdsTracks::InFromBottomEdge(Frame, P) - Track->WidthM; }; // metres out from the lap's top edge
	// The other tracks of the venue's card that go through the wall (a road course): their middle lines there. The wall can stand
	// in a tile that has none of the crossing track, or only its near side (Michigan's road course crosses at a tile's corner:
	// the wall stood across it), but the card is the same in every tile. One on a bridge or in a tunnel crosses at another level.
	TArray<TArray<FVector2d>> CardGates;
	const double CardHalfM = bOval ? 0.5 * Track->WidthM : 0.0; // as FOsdsRoadNetwork builds every raceway of the venue
	if (const TSharedPtr<const FOsdsTrackCard, ESPMode::ThreadSafe> Card = bByLap ? OsdsTrackCards::Find(Track->Id) : nullptr; Card.IsValid())
	{
		const FBox2d Here = FBox2d(FVector2d::ZeroVector, FVector2d(X.Side, X.Side)).ExpandBy(GateReachM);
		for (const FOsdsCardFeature& F : Card->Of(TEXT("layouts")))
		{
			if (F.Shape != FOsdsCardFeature::EShape::Line || F.LonLat.Num() < 2) continue;
			auto Same = [&](const FOsdsCardFeature& O) { return O.Id == F.Id; };
			if (Card->Of(TEXT("tunnels")).ContainsByPredicate(Same) || Card->Of(TEXT("bridges")).ContainsByPredicate(Same)) continue;
			TArray<FVector2d> Way;
			for (const FVector2d& LL : F.LonLat) Way.Add((OsdsGeo::LonLatToTile(LL.X, LL.Y) - FVector2d(X.Data.Id.X, X.Data.Id.Y)) * X.Side);
			if (!FBox2d(Way).Intersect(Here)) continue;
			TArray<FVector2d> At;
			TArray<double> Past;
			for (int32 i = 0; i + 1 < Way.Num(); ++i)
			{
				const int32 Steps = FMath::Max(1, FMath::CeilToInt(FVector2d::Distance(Way[i], Way[i + 1]) / 2.0));
				for (int32 k = i == 0 ? 0 : 1; k <= Steps; ++k) At.Add(FMath::Lerp(Way[i], Way[i + 1], static_cast<double>(k) / Steps));
			}
			for (const FVector2d& P : At) Past.Add(PastTop(P));
			for (int32 i = 0; i + 1 < At.Num(); ++i)
			{
				if ((Past[i] <= 0.0) == (Past[i + 1] <= 0.0)) continue;
				// It must go on both ways: a track that starts on the lap and only leans over its edge is no gate.
				double Far[2] = { 0.0, 0.0 };
				int32 From = i, To = i + 1;
				for (int32 j = i; j >= 0 && (Past[j] <= 0.0) == (Past[i] <= 0.0); --j) Far[0] = FMath::Max(Far[0], FMath::Abs(Past[j]));
				for (int32 j = i + 1; j < At.Num() && (Past[j] <= 0.0) == (Past[i + 1] <= 0.0); ++j) Far[1] = FMath::Max(Far[1], FMath::Abs(Past[j]));
				if (FMath::Min(Far[0], Far[1]) < PokeReachM) continue;
				// The stretch whose width can reach the wall.
				auto Beside = [&](int32 j) { return Past[j] >= -CardHalfM - 2.0 && Past[j] <= CardHalfM + PokeReachM + 2.0; };
				while (From > 0 && Beside(From)) --From;
				while (To + 1 < At.Num() && Beside(To)) ++To;
				CardGates.Add(TArray<FVector2d>(At.GetData() + From, To - From + 1));
			}
		}
	}
	auto OnCardGate = [&](const FVector2d& P)
	{
		for (const TArray<FVector2d>& G : CardGates)
		{
			for (int32 i = 0; i + 1 < G.Num(); ++i)
			{
				if (FVector2d::DistSquared(P, FMath::ClosestPointOnSegment2D(P, G[i], G[i + 1])) <= FMath::Square(CardHalfM + GateMarginM)) return true;
			}
		}
		return false;
	};
	// Whether the map carries a street on over the lap's edge, straight on from its ribbon's end at C (the ribbon itself is cut
	// outside). The helper drops tunnels, so the road into one just stops at its mouth, 0 to 4 m outside the lap at
	// Darlington, Indianapolis and Gateway: the wall runs on over it.
	auto GoesOnToLap = [&](const FVector2d& C, const FVector2d& Onward, double HalfW)
	{
		FVector2d In = C;
		double Least = -0.5 * GateInM; // how far in the mapped line must come
		for (double T = 0.5; T <= GateWalkM; T += 0.5)
		{
			const FVector2d P = C + Onward * T;
			// The rows are clipped to the tile: there the line need only reach the seam.
			if (P.X < 0.0 || P.Y < 0.0 || P.X > X.Side || P.Y > X.Side) { Least = FMath::Max(Least, PastTop(In) + 0.5); break; }
			In = P;
			if (PastTop(P) <= -GateInM) break;
		}
		for (const FOsdsRoadRow& Row : X.Data.Roads)
		{
			if (Row.bBridge || OsdsTracks::IsRacewayClass(Row.Class)) continue;
			for (int32 i = 0; i + 1 < Row.Points.Num(); ++i)
			{
				const FVector2d Q = FMath::ClosestPointOnSegment2D(In, Row.Points[i] * X.Side, Row.Points[i + 1] * X.Side);
				if (FVector2d::Distance(Q, In) <= HalfW + 2.0 && PastTop(Q) <= Least) return true;
			}
		}
		return false;
	};
	// A gate: a mapped road whose own middle line goes out through the wall. A road that only leans a corner over the lap's edge
	// (a road course that starts on the lap: Kansas turn 1), or runs beside the wall, is none.
	auto IsGate = [&](int32 o, const FVector2d& P)
	{
		if (!Roads.Ribbons.IsValidIndex(o)) return false; // a junction's pad
		const FOsdsRibbon& O = Roads.Ribbons[o];
		double Near = 1e9, Far = -1e9, Across = 0.0;
		int32 NearK = 0;
		for (int32 k = 0; k < O.St.Num(); ++k)
		{
			const FOsdsRibbonStation& St = O.St[k];
			if (FVector2d::DistSquared(St.C, P) > GateReachM * GateReachM) continue;
			const double Past = PastTop(St.C);
			if (Past < Near)
			{
				double Dist = 0.0;
				FVector2d OutN = FVector2d::ZeroVector;
				Frame.Nearest(St.C, Dist, OutN);
				Near = Past;
				NearK = k;
				Across = FMath::Abs(FVector2d::DotProduct(St.T, OutN));
			}
			Far = FMath::Max(Far, Past);
		}
		if (O.bTrack) return Near <= 0.0 && Far >= PokeReachM;
		// A street is cut where its last corner clears the lap's edge (FOsdsRoadNetwork), so it begins a little way out.
		if (Near > O.St[0].HalfW + 1.5 || Far < Near + 3.0 || Across < 0.35) return false;
		const bool bFirst = NearK == 0, bLast = NearK == O.St.Num() - 1;
		if (Near <= 0.0 || (bFirst && O.bStartOnBoundary) || (bLast && O.bEndOnBoundary)) return true; // it goes on in here, or in the next tile
		return (bFirst || bLast) && GoesOnToLap(O.St[NearK].C, bFirst ? -O.St[NearK].T : O.St[NearK].T, O.St[NearK].HalfW);
	};
	// A street through a gate is cut square to itself outside the lap, so on a slant only its corner reaches the wall: its
	// end is carried on to the lap, and the wall opens for its whole width.
	struct FGateEnd { FVector2d C, Onward, R; double HalfW = 0.0, Z = 0.0; };
	TArray<FGateEnd> GateEnds;
	for (int32 o = 0; o < Roads.Ribbons.Num() && bByLap; ++o)
	{
		const FOsdsRibbon& O = Roads.Ribbons[o];
		if (O.bTrack || O.St.Num() < 2) continue;
		for (int32 End = 0; End < 2; ++End)
		{
			const FOsdsRibbonStation& St = End == 0 ? O.St[0] : O.St.Last();
			const double Past = PastTop(St.C);
			if (Past < 0.0 || Past > St.HalfW + 1.5 || !IsGate(o, St.C)) continue;
			GateEnds.Add({ St.C, End == 0 ? -St.T : St.T, St.R, St.HalfW, St.HC });
		}
	}
	// A piece of the lap itself in this tile (not only tracks that yield to it).
	const bool bLapHere = Roads.Ribbons.ContainsByPredicate([](const FOsdsRibbon& O) { return O.bTrack && !O.bPit && !O.bYieldsToOval && O.St.Num() >= 2; });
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

		// A piece of the oval's own loop.
		auto LoopPiece = [&](int32 o, int32 k)
		{
			const FOsdsRibbon& O = Roads.Ribbons[o];
			if (!bOval || !O.bTrack || O.bPit || !O.St.IsValidIndex(k)) return false;
			double Slope = 0.0, W = 0.0, Sign = 0.0;
			return OsdsTracks::BankAt(Frame, O.St[k].C, O.St[k].R, O.St[k].HalfW, Slope, W, Sign) && W >= OnLoopWeight;
		};
		// Whether a wall at the outside edge of ribbon o between stations k and k + 1 stands at the lap's top edge, not on the lap
		// (WallFootStands). SpareM: that much further out than it must.
		auto FootStands = [&](int32 o, int32 k, double SpareM)
		{
			const FOsdsRibbon& O = Roads.Ribbons[o];
			for (int32 e = k; e <= k + 1; ++e)
			{
				if (!O.St.IsValidIndex(e)) return false;
				double Slope = 0.0, W = 0.0, Sign = 0.0;
				if (!OsdsTracks::BankAt(Frame, O.St[e].C, O.St[e].R, O.St[e].HalfW, Slope, W, Sign)) return false;
				if (!WallFootStands(PastTop(O.St[e].C + O.St[e].R * (Sign * O.St[e].HalfW)) - SpareM, bLapHere && O.bYieldsToOval)) return false;
			}
			return true;
		};
		// Whether the outside wall between stations i and i + 1 is this ribbon's: both on the loop, its foot at the lap's edge, and
		// where two pieces of the loop lie on each other (a road course's first metres on the lap, a lap mapped twice) the lap's, or
		// the first one's.
		// OnLoopWeight holds to 7.6 m from the loop's line and the lap is 7.5 m wide each way (Newton, Iowa: 15 m): where another
		// track leaves the lap on the inside, its middle was off the lap and still "on the loop" for one station of 2 m, and that
		// station's wall and its one fence post stood in the middle of the racing surface (owner bug 2026-12-24).
		auto OwnsWall = [&](int32 i)
		{
			if (!bOval || R.bPit || OnLoop[i] < OnLoopWeight || OnLoop[i + 1] < OnLoopWeight || Outside[i] == 0.0 || Outside[i] != Outside[i + 1]) return false;
			if (!FootStands(r, i, 0.0)) return false;
			FOsdsRoadHit Hit;
			const double Z = 0.5 * (R.St[i].HC + R.St[i + 1].HC);
			if (!Roads.FindCarriageway(0.5 * (R.St[i].C + R.St[i + 1].C), Hit, r, 0.0, MIN_int32, Z, OtherLevelM, OtherLevelM) || Hit.Ribbon < 0 || !LoopPiece(Hit.Ribbon, Hit.Station)) return true;
			// The other one must build it, with 0.5 m to spare: two walls for a station are better than a hole.
			if (!FootStands(Hit.Ribbon, Hit.Station, 0.5)) return true;
			const bool bOtherYields = Roads.Ribbons[Hit.Ribbon].bYieldsToOval;
			return bOtherYields == R.bYieldsToOval ? r < Hit.Ribbon : bOtherYields;
		};

		// Edge lines on both sides, except where another carriageway joins (a cut side). The lap's outside line runs on: the
		// road network marks a side cut at any carriageway within 0.1 m of it, a road course's corner too (Kansas turn 1).
		for (int32 i = 0; i + 1 < NS; ++i)
		{
			for (int32 Side = 0; Side < 2; ++Side)
			{
				const double Sign = Side == 0 ? -1.0 : 1.0;
				if (R.Sides[Side].Cut.IsValidIndex(i) && (R.Sides[Side].Cut[i] || R.Sides[Side].Cut[i + 1])
					&& !(bByLap && Sign == Outside[i] && OwnsWall(i))) continue;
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
			return !bOutsideWall && Roads.OnRacingNextDoor(P);
		};

		// The oval's outside wall: SAFER barrier, concrete wall and catch fence, where the station is on the loop.
		// Each tile builds the wall inside its own square only (and past it where no other tile will: NobodyElses), and at a ribbon end on a Seam the
		// ribbon is carried on straight far enough for its wall to reach that edge: a station's normal leans
		// across a seam, so its wall ended up to 4 m inside the next tile, where that tile's own carriageways
		// are (Kansas: a wall end stood on the oval's racing surface past the seam; the test car hit it).
		// With osds.Track.WallByLap (the default) neither: see bByLap.
		if (bOval && !R.bPit)
		{
			// HalfW: from the middle to the wall's foot; Paved: to the paved edge (less only beside a road that leans over it).
			struct FWallEnd { FVector2d C = FVector2d::ZeroVector, R = FVector2d::ZeroVector; double HalfW = 0.0, Paved = 0.0, Edge = 0.0, S = 0.0; };
			const double WallMid = SaferDepthM + 0.5 * WallDepthM;
			// Per station: the way across to the wall, and how far another track's corner pushes it out.
			TArray<FVector2d> WallR;
			TArray<double> Push;
			for (const FOsdsRibbonStation& St : R.St) WallR.Add(St.R);
			Push.Init(0.0, NS);
			if (bByLap)
			{
				// Where two ribbons of the lap meet (at a seam, a split of the mapped line, the lap's own ends) each has its own
				// way across, up to 16 degrees apart: the walls stood 2 m apart or crossed. Both take the lap's there, so they meet.
				const double S0 = R.St[0].S, S1 = R.St.Last().S;
				FVector2d EndR[2];
				for (int32 e = 0; e < 2; ++e)
				{
					const int32 k = e == 0 ? 0 : NS - 1;
					double Dist = 0.0;
					FVector2d OutN = FVector2d::ZeroVector;
					EndR[e] = R.St[k].R;
					if (OnLoop[k] >= OnLoopWeight && Outside[k] != 0.0 && Frame.Nearest(R.St[k].C, Dist, OutN) && FVector2d::DotProduct(OutN * Outside[k], EndR[e]) > 0.8) EndR[e] = OutN * Outside[k];
				}
				const double Turn = FMath::Clamp(0.5 * (S1 - S0), 0.01, MitreM);
				for (int32 k = 0; k < NS; ++k)
				{
					const double From0 = R.St[k].S - S0, From1 = S1 - R.St[k].S;
					const double Share = 1.0 - FMath::SmoothStep(0.0, Turn, FMath::Min(From0, From1));
					WallR[k] = FMath::Lerp(R.St[k].R, EndR[From0 <= From1 ? 0 : 1], Share).GetSafeNormal();
				}
				auto Poke = [&](const FVector2d& C, const FVector2d& Across, double HalfW, double Z)
				{
					double Reach = 0.0;
					for (double Off = 0.05; Off < PokeReachM; Off += WallCheckStepM)
					{
						const FVector2d P = C + Across * (HalfW + Off);
						FOsdsRoadHit Hit;
						if (!Roads.FindCarriageway(P, Hit, r, 0.0, MIN_int32, Z, OtherLevelM, OtherLevelM) || Hit.Ribbon < 0 || !Roads.Ribbons[Hit.Ribbon].bTrack) break;
						// The next piece of the lap only touches this one: its edge is the wall's too.
						if (!Roads.Ribbons[Hit.Ribbon].bYieldsToOval && LoopPiece(Hit.Ribbon, Hit.Station) && FMath::Abs(Hit.Lateral) > Hit.HalfW - 0.5) break;
						if (OnCardGate(P) || IsGate(Hit.Ribbon, P)) return 0.0;
						Reach = Off + WallCheckStepM;
					}
					return Reach;
				};
				for (int32 i = 0; i + 1 < NS; ++i)
				{
					if (!OwnsWall(i)) continue;
					for (int32 q = 0; q <= 4; ++q)
					{
						const double T = 0.25 * q, HalfW = FMath::Lerp(R.St[i].HalfW, R.St[i + 1].HalfW, T);
						const double Z = FMath::Lerp(R.CarriagewayHeight(i, Outside[i] * R.St[i].HalfW), R.CarriagewayHeight(i + 1, Outside[i] * R.St[i + 1].HalfW), T);
						const double Reach = Poke(FMath::Lerp(R.St[i].C, R.St[i + 1].C, T), FMath::Lerp(WallR[i], WallR[i + 1], T).GetSafeNormal() * Outside[i], HalfW, Z);
						Push[i] = FMath::Max(Push[i], Reach);
						Push[i + 1] = FMath::Max(Push[i + 1], Reach);
					}
				}
				for (int32 k = 1; k < NS; ++k) Push[k] = FMath::Max(Push[k], Push[k - 1] - (R.St[k].S - R.St[k - 1].S) * WallEaseSlope);
				for (int32 k = NS - 2; k >= 0; --k) Push[k] = FMath::Max(Push[k], Push[k + 1] - (R.St[k + 1].S - R.St[k].S) * WallEaseSlope);
				// None at the ribbon's ends: the next ribbon, or the next tile, does not know of it.
				for (int32 k = 0; k < NS; ++k) Push[k] = FMath::Min(Push[k], FMath::Min(R.St[k].S - S0, S1 - R.St[k].S) * WallEaseSlope);
			}
			auto EndAt = [&](int32 k, double Sign)
			{
				const FOsdsRibbonStation& St = R.St[k];
				FWallEnd E;
				E.C = St.C; E.R = WallR[k]; E.HalfW = St.HalfW + Push[k]; E.Paved = St.HalfW; E.S = St.S;
				E.Edge = R.CarriagewayHeight(k, Sign * St.HalfW);
				return E;
			};
			auto Lerp = [](const FWallEnd& A, const FWallEnd& B, double T)
			{
				FWallEnd E;
				E.C = FMath::Lerp(A.C, B.C, T); E.R = FMath::Lerp(A.R, B.R, T).GetSafeNormal();
				E.HalfW = FMath::Lerp(A.HalfW, B.HalfW, T); E.Paved = FMath::Lerp(A.Paved, B.Paved, T); E.Edge = FMath::Lerp(A.Edge, B.Edge, T); E.S = FMath::Lerp(A.S, B.S, T);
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
				if (bByLap ? !OwnsWall(i) : R.Sides[Side].Cut.IsValidIndex(i) && (R.Sides[Side].Cut[i] || R.Sides[Side].Cut[i + 1])) continue;
				Segs.Add({ EndAt(i, Sign), EndAt(i + 1, Sign), Sign });
			}
			// A whole lap in one ribbon: its two ends keep the mapped line's directions, so where the line bends at
			// that point their outside edges stand apart (Bristol's curated loop: 2 to 3 m). One more piece joins them.
			if ((bSeamCarry || bByLap) && NS > 2 && !R.bStartOnBoundary && !R.bEndOnBoundary && FVector2d::Distance(R.St[0].C, R.St.Last().C) < LapJoinM
				&& FVector2d::DotProduct(R.St[0].T, R.St.Last().T) > 0.5
				&& OnLoop[0] >= OnLoopWeight && OnLoop[NS - 1] >= OnLoopWeight && Outside[0] != 0.0 && Outside[0] == Outside[NS - 1])
			{
				const int32 Side = Outside[0] > 0.0 ? 1 : 0;
				const TArray<uint8>& Cut = R.Sides[Side].Cut;
				const FWallEnd A = EndAt(NS - 1, Outside[0]);
				FWallEnd B = EndAt(0, Outside[0]);
				const double Apart = FVector2d::Distance(A.C + A.R * (Outside[0] * (A.HalfW + WallMid)), B.C + B.R * (Outside[0] * (B.HalfW + WallMid)));
				B.S = A.S + Apart;
				if (Apart > 0.05 && (bByLap ? OwnsWall(0) && OwnsWall(NS - 2) : !(Cut.IsValidIndex(NS - 1) && (Cut[0] || Cut[NS - 1])))) Segs.Add({ A, B, Outside[0] });
			}
			for (int32 End = 0; End < 2 && !bByLap; ++End)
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
			// The wall as built, for the posts of a whole stretch.
			TArray<FWallSeg> Line;
			// Every stretch first, then the walls: a remnant is only known once its neighbours are.
			struct FWallSpan { const FWallSeg* Seg = nullptr; FVector2d Span = FVector2d::ZeroVector; };
			TArray<FWallSpan> Stretches;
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
				const bool bHere = bByLap || ClipToSquare(W0, W1, SideM, T0, T1);
				if (bHere) Parts.Add(FVector2d(T0, T1));
				if (!bByLap && bSeamCarry && !Seg.bCarried)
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
					if (bByLap)
					{
						// Only a gate opens the wall.
						for (const double Off : { 0.05, SaferDepthM + WallDepthM })
						{
							const FVector2d P = At.C + At.R * (Sign * (At.HalfW + Off));
							if (OnCardGate(P)) return true;
							for (const FGateEnd& G : GateEnds)
							{
								const double Along = FVector2d::DotProduct(P - G.C, G.Onward);
								if (Along >= 0.0 && Along <= 2.0 * G.HalfW + 6.0 && FMath::Abs(FVector2d::DotProduct(P - G.C, G.R)) <= G.HalfW + GateMarginM
									&& FMath::Abs(G.Z - At.Edge) <= 2.0 * OtherLevelM) return true;
							}
							FOsdsRoadHit Hit;
							if (Roads.FindCarriageway(P, Hit, r, GateMarginM, MIN_int32, At.Edge, OtherLevelM, OtherLevelM) && IsGate(Hit.Ribbon, P)) return true;
							for (const FSeamOverhang& E : Overhangs)
							{
								double Lateral = 0.0;
								if (E.Ribbon == r || !E.Covers(P, GateMarginM, Lateral) || !IsGate(E.Ribbon, P)) continue;
								if (FMath::Abs(Roads.Ribbons[E.Ribbon].CarriagewayHeight(E.Station, Lateral) - At.Edge) <= OtherLevelM) return true;
							}
						}
						return false;
					}
					for (const double Off : { 0.05, SaferDepthM + WallDepthM })
					{
						if (OnOther(At.C + At.R * (Sign * (At.HalfW + Off)), At.Edge, true)) return true;
					}
					return false;
				};
				for (const FVector2d& Part : Parts) for (const FVector2d& Span : ClearSpans(Part.X, Part.Y, SegM, Blocked)) Stretches.Add({ &Seg, Span });
			}
			TArray<bool> Keep;
			Keep.Init(true, Stretches.Num());
			if (bByLap)
			{
				// A remnant between two gates goes, with its post: a car can pass on both sides of it already. One that ends anywhere
				// else (the ribbon's end, where the next ribbon or tile goes on) stays, so the wall gets no new hole.
				TArray<TPair<FVector2d, FVector2d>> Pieces;
				TArray<FVector2d> AtGate;
				// The next piece of the same line, where nothing of it stands from the shared station on: a gate begins just there.
				auto ShutFrom = [&](const FWallSeg* Q, double T, const FVector2d& Shared)
				{
					if (Q < Segs.GetData() || Q >= Segs.GetData() + Segs.Num() || !(T == 0.0 ? Q->A.C : Q->B.C).Equals(Shared, 0.01)) return false;
					return !Stretches.ContainsByPredicate([&](const FWallSpan& O) { return O.Seg == Q && FMath::Abs((T == 0.0 ? O.Span.X : O.Span.Y) - T) < 1e-6; });
				};
				for (const FWallSpan& W : Stretches)
				{
					const FWallEnd A = Lerp(W.Seg->A, W.Seg->B, W.Span.X), B = Lerp(W.Seg->A, W.Seg->B, W.Span.Y);
					Pieces.Emplace(A.C + A.R * (W.Seg->Sign * (A.HalfW + WallMid)), B.C + B.R * (W.Seg->Sign * (B.HalfW + WallMid)));
					if (W.Span.X > 1e-6 || ShutFrom(W.Seg - 1, 1.0, W.Seg->A.C)) AtGate.Add(Pieces.Last().Key);
					if (W.Span.Y < 1.0 - 1e-6 || ShutFrom(W.Seg + 1, 0.0, W.Seg->B.C)) AtGate.Add(Pieces.Last().Value);
				}
				Keep = KeepLongRuns(Pieces, WallLeastM, [&](const FVector2d& P) { return !AtGate.Contains(P); });
			}
			for (int32 w = 0; w < Stretches.Num(); ++w)
			{
				if (!Keep[w]) continue;
				const FWallSeg& Seg = *Stretches[w].Seg;
				const double Sign = Seg.Sign;
				const FVector2d Span = Stretches[w].Span;
				const FWallEnd Ends[2] = { Lerp(Seg.A, Seg.B, Span.X), Lerp(Seg.A, Seg.B, Span.Y) };
				const double Edge[2] = { Ends[0].Edge, Ends[1].Edge };
				FVector Foot[2], Barrier[2], WallIn[2], WallOut[2];
				for (int32 e = 0; e < 2; ++e)
				{
					const FWallEnd& St = Ends[e];
					Foot[e] = Cm(St.C + St.R * (Sign * St.Paved), Edge[e] - 0.05);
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
				// At a gate the wall's end is closed.
				for (int32 e = 0; e < 2 && bByLap; ++e)
				{
					if (e == 0 ? Span.X <= 1e-6 : Span.Y >= 1.0 - 1e-6) continue;
					const FVector Onward = (WallIn[1] - WallIn[0]).GetSafeNormal2D() * (e == 0 ? -1.0 : 1.0);
					Face(Concrete, Barrier[e], WallOut[e], Z(WallOut[e], Edge[e] + WallTopM), Z(Barrier[e], Edge[e] + SaferTopM), Onward);
				}
				Line.Add({ Ends[0], Ends[1], Sign });
				// The catch fence: posts on the wall top, cables between them (drawn per segment).
				for (; !bByLap && NextPostS <= Ends[1].S; NextPostS += FenceSpacingM)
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
			// Posts evenly over each unbroken stretch, half a space in from its ends: where the next ribbon or tile goes on, the
			// space there is a whole one, and no two stretches put a post in the same place.
			auto WallAt = [&](const FWallSeg& Q, double T)
			{
				const FWallEnd At = Lerp(Q.A, Q.B, T);
				return Cm(At.C + At.R * (Q.Sign * (At.HalfW + WallMid)), At.Edge + WallTopM);
			};
			for (int32 i = 0; bByLap && i < Line.Num();)
			{
				TArray<double> Ends = { FVector::Dist2D(WallAt(Line[i], 0.0), WallAt(Line[i], 1.0)) / 100.0 };
				int32 j = i;
				while (j + 1 < Line.Num() && FVector::Dist2D(WallAt(Line[j], 1.0), WallAt(Line[j + 1], 0.0)) < 5.0)
				{
					++j;
					Ends.Add(Ends.Last() + FVector::Dist2D(WallAt(Line[j], 0.0), WallAt(Line[j], 1.0)) / 100.0);
				}
				int32 q = 0;
				for (const double Along : FencePostsAlong(Ends.Last()))
				{
					while (q + 1 < Ends.Num() && Ends[q] < Along) ++q;
					const double From = q > 0 ? Ends[q - 1] : 0.0;
					Post(Props, WallAt(Line[i + q], (Along - From) / FMath::Max(Ends[q] - From, 1e-6)), PostHalfM, FenceTopM - WallTopM);
					++Out.FencePosts;
				}
				i = j + 1;
			}
		}

		// The pit wall: on the pit road's track side, where the racing surface runs alongside.
		if (bOval && R.bPit)
		{
			const double TrackHalf = 0.5 * (Track ? Track->WidthM : 14.0);
			struct FPitPiece { FVector2d In[2], Back[2], Rn; double Edge[2]; };
			TArray<FPitPiece> Pieces;
			TArray<TPair<FVector2d, FVector2d>> Lines;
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
					Pieces.Add({ { At(Span.X, 0.2), At(Span.Y, 0.2) }, { At(Span.X, 0.8), At(Span.Y, 0.8) }, R.St[i].R * Sign, { Edge[0], Edge[1] } });
					Lines.Emplace(At(Span.X, 0.5), At(Span.Y, 0.5));
				}
			}
			// The tests above leave short pieces standing alone where pit road joins the track (Daytona): no wall is that short.
			// A stretch that ends on the tile's edge may go on in the next tile and stays.
			auto AtSeam = [&](const FVector2d& P) { return P.X < 0.5 || P.Y < 0.5 || P.X > X.Side - 0.5 || P.Y > X.Side - 0.5; };
			const TArray<bool> Keep = KeepLongRuns(Lines, PitStubM, AtSeam);
			for (int32 p = 0; p < Pieces.Num(); ++p)
			{
				if (!Keep[p]) continue;
				const FPitPiece& W = Pieces[p];
				// Its foot goes into the ground: beside a pit road level over a dip, 0.5 m under the road's edge hung in the air.
				const double Drop = X.B.TerrainN <= 0 ? 0.0 : FootDropM(Lines[p].Key, Lines[p].Value, W.Edge[0], W.Edge[1], 0.3, [&](const FVector2d& P) { return X.B.TerrainHeightAt(P); });
				const double Under = 0.5 + Drop;
				const FVector In[2] = { Cm(W.In[0], W.Edge[0] - Under), Cm(W.In[1], W.Edge[1] - Under) };
				const FVector OutP[2] = { Cm(W.Back[0], W.Edge[0] - Under), Cm(W.Back[1], W.Edge[1] - Under) };
				auto Z = [](FVector P, double Zm) { P.Z = Zm * 100.0; return P; };
				Face(Concrete, In[0], In[1], Z(In[1], W.Edge[1] + PitWallTopM), Z(In[0], W.Edge[0] + PitWallTopM), FVector(-W.Rn.X, -W.Rn.Y, 0.0));
				Face(Concrete, Z(In[0], W.Edge[0] + PitWallTopM), Z(In[1], W.Edge[1] + PitWallTopM), Z(OutP[1], W.Edge[1] + PitWallTopM), Z(OutP[0], W.Edge[0] + PitWallTopM), FVector::UpVector);
				Face(Concrete, OutP[1], OutP[0], Z(OutP[0], W.Edge[0] + PitWallTopM), Z(OutP[1], W.Edge[1] + PitWallTopM), FVector(W.Rn.X, W.Rn.Y, 0.0));
				++Out.WallSegments;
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
				const bool bWhole = CVarWholeKerbs.GetValueOnAnyThread() != 0;
				for (const OsdsTrackDetail::FKerbPiece& Piece : OsdsTrackDetail::KerbPieces(R.St[i].S, R.St[i + 1].S, KerbBlockM))
				{
					// Before 4.4 only blocks that begin in this stretch were drawn: the rest of a cut one was left out.
					if (!bWhole && Piece.From > Piece.BlockIndex * KerbBlockM + 1e-6) continue;
					const double T0 = (Piece.From - R.St[i].S) / Seg;
					const double T1 = FMath::Min((Piece.To - R.St[i].S) / Seg, 1.0);
					const bool bRed = (Piece.BlockIndex & 1) == 0;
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
