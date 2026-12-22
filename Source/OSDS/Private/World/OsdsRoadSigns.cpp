// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsRoadSigns.h"

#include "World/OsdsCellContext.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTileDetail.h"
#include "HAL/IConsoleManager.h"

namespace
{
	TAutoConsoleVariable<int32> CVarRoadSigns(TEXT("osds.World.RoadSigns"), 1,
		TEXT("Speed limit, curve warning and chevron signs on tiles built after the change. 1: on; 0: none."));

	constexpr double MphToFps = 5280.0 / 3600.0;
	constexpr double FtToM = 0.3048;
	constexpr double InToM = 0.0254;

	FLinearColor Srgb(uint8 R, uint8 G, uint8 B) { return FLinearColor::FromSRGBColor(FColor(R, G, B)); }
	// Sheeting colours as seen in daylight photographs of signs in service (estimate; the FHWA colour
	// boxes are brighter than a sign's albedo out of the headlamps).
	const FLinearColor SignWhite = Srgb(232, 232, 226);
	const FLinearColor SignBlack = Srgb(22, 22, 22);
	const FLinearColor SignYellow = Srgb(236, 184, 20);
	const FLinearColor SignGreen = Srgb(12, 98, 68);
	const FLinearColor SignBack = Srgb(160, 162, 160);
	const FLinearColor Steel = Srgb(150, 154, 156);

	/** Stroke glyphs on a 4 x 6 grid: segments "x0y0x1y1" (after Highway Gothic's proportions; drawn for this project). */
	const TCHAR* Glyph(TCHAR C)
	{
		switch (C)
		{
		case 'A': return TEXT("0004 0426 2644 4440 0242");
		case 'B': return TEXT("0006 0636 3645 4544 4433 3303 3342 4241 4130 3000");
		case 'C': return TEXT("4536 3616 1605 0501 0110 1030 3041");
		case 'D': return TEXT("0006 0626 2644 4442 4220 2000");
		case 'E': return TEXT("4606 0600 0040 0333");
		case 'F': return TEXT("0006 0646 0333");
		case 'G': return TEXT("4536 3616 1605 0501 0110 1030 3041 4143 4323");
		case 'H': return TEXT("0006 4046 0343");
		case 'I': return TEXT("2026 1030 1636");
		case 'J': return TEXT("4641 4130 3010 1001");
		case 'K': return TEXT("0006 0346 0340");
		case 'L': return TEXT("0600 0040");
		case 'M': return TEXT("0006 0623 2346 4640");
		case 'N': return TEXT("0006 0640 4046");
		case 'O': case '0': return TEXT("1030 3041 4145 4536 3616 1605 0501 0110");
		case 'P': return TEXT("0006 0636 3645 4544 4433 3303");
		case 'Q': return TEXT("1030 3041 4145 4536 3616 1605 0501 0110 2240");
		case 'R': return TEXT("0006 0636 3645 4544 4433 3303 2340");
		case 'S': return TEXT("4536 3616 1605 0504 0413 1333 3342 4241 4130 3010 1001");
		case 'T': return TEXT("0646 2026");
		case 'U': return TEXT("0601 0110 1030 3041 4146");
		case 'V': return TEXT("0620 2046");
		case 'W': return TEXT("0610 1023 2330 3046");
		case 'X': return TEXT("0046 0640");
		case 'Y': return TEXT("0623 4623 2320");
		case 'Z': return TEXT("0646 4600 0040");
		case '1': return TEXT("1526 2620 1030");
		case '2': return TEXT("0516 1636 3645 4544 4400 0040");
		case '3': return TEXT("0516 1636 3645 4544 4433 3313 3342 4241 4130 3010 1001");
		case '4': return TEXT("3036 3602 0242");
		case '5': return TEXT("4606 0603 0333 3342 4241 4130 3010 1001");
		case '6': return TEXT("3616 1605 0501 0110 1030 3041 4142 4233 3303");
		case '7': return TEXT("0646 4620");
		case '8': return TEXT("1636 3645 4544 4433 3313 1304 0405 0516 3342 4241 4130 3010 1001 0102 0213");
		case '9': return TEXT("1030 3041 4145 4536 3616 1605 0504 0413 1343");
		case '-': return TEXT("1333");
		default: return nullptr;
		}
	}

	/** A sign face: x to the reader's right, y up, out of the face toward the reader. */
	struct FFace
	{
		FOsdsMeshData& M;
		FVector3d O;        // the face's centre, tile m
		FVector2d Rt;       // the reader's right
		FVector2d F;        // out of the face

		FVector3d At(double X, double Y, double Out) const { return FVector3d(O.X + Rt.X * X + F.X * Out, O.Y + Rt.Y * X + F.Y * Out, O.Z + Y); }
		FVector Normal() const { return FVector(F.X, F.Y, 0.0); }
		int32 Vertex(double X, double Y, double Out, const FLinearColor& C) const
		{
			return M.Add(FVector(At(X, Y, Out) * 100.0), Normal(), C, FVector2D(0, 0), FVector2D(OsdsSurfaceKind::Metal, 0.37f));
		}
		/** A convex polygon as a fan about its centroid. */
		void Poly(TConstArrayView<FVector2d> P, double Out, const FLinearColor& C) const
		{
			FVector2d Mid = FVector2d::ZeroVector;
			for (const FVector2d& Q : P) Mid += Q;
			Mid /= FMath::Max(P.Num(), 1);
			const int32 Hub = Vertex(Mid.X, Mid.Y, Out, C);
			TArray<int32, TInlineAllocator<12>> Ring;
			for (const FVector2d& Q : P) Ring.Add(Vertex(Q.X, Q.Y, Out, C));
			for (int32 k = 0; k < Ring.Num(); ++k) M.Tri(Hub, Ring[k], Ring[(k + 1) % Ring.Num()], Normal());
		}
		void Rect(double X0, double Y0, double X1, double Y1, double Out, const FLinearColor& C) const
		{
			const FVector2d P[4] = { FVector2d(X0, Y0), FVector2d(X1, Y0), FVector2d(X1, Y1), FVector2d(X0, Y1) };
			Poly(P, Out, C);
		}
		/** A line of width W with square caps. */
		void Stroke(const FVector2d& A, const FVector2d& B, double W, double Out, const FLinearColor& C, bool bCaps = true) const
		{
			const FVector2d D = (B - A).GetSafeNormal();
			if (D.IsNearlyZero()) return;
			const FVector2d N(-D.Y, D.X);
			const FVector2d A2 = A - D * (bCaps ? 0.5 * W : 0.0), B2 = B + D * (bCaps ? 0.5 * W : 0.0);
			const FVector2d P[4] = { A2 - N * 0.5 * W, B2 - N * 0.5 * W, B2 + N * 0.5 * W, A2 + N * 0.5 * W };
			Poly(P, Out, C);
		}
		static double TextUnits(const FString& Text) { return Text.Len() > 0 ? Text.Len() * 4.0 + (Text.Len() - 1) * 1.5 : 0.0; }
		/** Text centred on (Cx, Cy), CapM tall, squeezed sideways to fit MaxW (as the narrower letter series do). */
		void Text(const FString& Str, double Cx, double Cy, double CapM, double MaxW, double Out, const FLinearColor& C) const
		{
			const double U = CapM / 6.0;
			const double Natural = TextUnits(Str) * U;
			if (Natural <= 0.0) return;
			const double Ux = U * FMath::Min(1.0, MaxW / Natural);
			const double Stroke = FMath::Min(0.95 * U, 1.3 * Ux);
			double X0 = Cx - 0.5 * TextUnits(Str) * Ux;
			for (const TCHAR Ch : Str)
			{
				if (const TCHAR* G = Glyph(Ch))
				{
					for (const TCHAR* S = G; *S; )
					{
						if (*S == ' ') { ++S; continue; }
						const FVector2d A(X0 + (S[0] - '0') * Ux, Cy - 0.5 * CapM + (S[1] - '0') * U);
						const FVector2d B(X0 + (S[2] - '0') * Ux, Cy - 0.5 * CapM + (S[3] - '0') * U);
						// The strokes stay inside the cap height: ends are pulled in by half a stroke.
						this->Stroke(FVector2d(A.X, FMath::Clamp(A.Y, Cy - 0.5 * CapM + 0.5 * Stroke, Cy + 0.5 * CapM - 0.5 * Stroke)),
							FVector2d(B.X, FMath::Clamp(B.Y, Cy - 0.5 * CapM + 0.5 * Stroke, Cy + 0.5 * CapM - 0.5 * Stroke)), Stroke, Out, C);
						S += 4;
					}
				}
				X0 += 5.5 * Ux;
			}
		}
		FFace Back() const { return FFace{ M, O, -Rt, -F }; }
	};

	/** The face a driver reads: Facing points out of it toward them, so their right is Facing turned a quarter left (x east, y south). */
	FFace FaceToward(FOsdsMeshData& M, const FVector2d& BaseM, double CentreZ, const FVector2d& Facing, double OutM)
	{
		const FVector2d F = Facing.GetSafeNormal();
		return FFace{ M, FVector3d(BaseM.X + F.X * OutM, BaseM.Y + F.Y * OutM, CentreZ), FVector2d(F.Y, -F.X), F };
	}

	/** A 2 in square galvanised post (as the stop sign's). */
	void Post(FOsdsMeshData& M, const FVector2d& BaseM, const FVector2d& Facing, double Z0, double Z1)
	{
		constexpr double Half = 0.026;
		const FVector2d F = Facing.GetSafeNormal(), A(-F.Y, F.X);
		const FVector2d Corner[4] = { BaseM + (F + A) * Half, BaseM + (A - F) * Half, BaseM + (-F - A) * Half, BaseM + (F - A) * Half };
		for (int32 k = 0; k < 4; ++k)
		{
			const FVector2d P = Corner[k], Q = Corner[(k + 1) % 4];
			const FVector2d N2 = ((P + Q) * 0.5 - BaseM).GetSafeNormal();
			const FVector N(N2.X, N2.Y, 0.0);
			const int32 I0 = M.Add(FVector(P.X, P.Y, Z0) * 100.0, N, Steel, FVector2D(0, 0), FVector2D(OsdsSurfaceKind::Metal, 0.37f));
			const int32 I1 = M.Add(FVector(Q.X, Q.Y, Z0) * 100.0, N, Steel, FVector2D(0, 0), FVector2D(OsdsSurfaceKind::Metal, 0.37f));
			const int32 I2 = M.Add(FVector(Q.X, Q.Y, Z1) * 100.0, N, Steel, FVector2D(0, 0), FVector2D(OsdsSurfaceKind::Metal, 0.37f));
			const int32 I3 = M.Add(FVector(P.X, P.Y, Z1) * 100.0, N, Steel, FVector2D(0, 0), FVector2D(OsdsSurfaceKind::Metal, 0.37f));
			M.Quad(I0, I1, I2, I3, N);
		}
	}

	constexpr double FaceOutM = 0.03;   // the face stands this far in front of the post's centre
	constexpr double LayerM = 0.002;    // legend over field

	struct FSignFrame
	{
		int32 K = 0;
		double U = 0.0;
		FVector2d C, T, R;
		double HalfW = 0.0;
	};
	bool FrameAt(const FOsdsRibbon& Rb, double S, FSignFrame& Out)
	{
		if (Rb.St.Num() < 2 || S < Rb.St[0].S - 1e-6 || S > Rb.St.Last().S + 1e-6) return false;
		int32 K = 0;
		while (K + 2 < Rb.St.Num() && Rb.St[K + 1].S < S) ++K;
		const FOsdsRibbonStation& A = Rb.St[K];
		const FOsdsRibbonStation& B = Rb.St[K + 1];
		Out.K = K;
		Out.U = FMath::Clamp((S - A.S) / FMath::Max(B.S - A.S, 1e-6), 0.0, 1.0);
		Out.C = FMath::Lerp(A.C, B.C, Out.U);
		Out.T = FMath::Lerp(A.T, B.T, Out.U).GetSafeNormal();
		Out.R = FMath::Lerp(A.R, B.R, Out.U).GetSafeNormal();
		Out.HalfW = FMath::Lerp(A.HalfW, B.HalfW, Out.U);
		return true;
	}
}

namespace OsdsRoadSigns
{
	int32 AdvisoryMph(double RadiusM, double Superelevation)
	{
		const double RadiusFt = FMath::Max(RadiusM, 1.0) / FtToM;
		const double E = FMath::Clamp(FMath::Abs(Superelevation), 0.0, 0.12);
		int32 Best = 10;
		for (int32 V = 10; V <= 80; V += 5)
		{
			const double Friction = V <= 20 ? 0.28 : V <= 30 ? 0.24 : 0.21;
			if (V * V <= 15.0 * RadiusFt * (E + Friction)) Best = V;
		}
		return Best;
	}

	int32 DefaultLimitMph(const FString& Class, bool bBuiltUp)
	{
		const bool bLink = Class.EndsWith(TEXT("_link"));
		const FString Base = bLink ? Class.LeftChop(5) : Class;
		int32 Mph;
		if (Base == TEXT("motorway")) Mph = bBuiltUp ? 65 : 70;
		else if (Base == TEXT("trunk")) Mph = bBuiltUp ? 55 : 65;
		else if (Base == TEXT("primary")) Mph = bBuiltUp ? 40 : 55;
		else if (Base == TEXT("secondary")) Mph = bBuiltUp ? 35 : 55;
		else if (Base == TEXT("tertiary")) Mph = bBuiltUp ? 30 : 45;
		else if (Base == TEXT("living_street")) Mph = 15;
		else if (Base == TEXT("service")) Mph = 10;
		else Mph = bBuiltUp ? 25 : 35;
		return Mph;
	}

	int32 LimitMph(int32 MappedKph, const FString& Class, bool bBuiltUp)
	{
		if (MappedKph > 0) return FMath::Clamp(FMath::RoundToInt(MappedKph / 1.609344 / 5.0) * 5, 5, 85);
		return DefaultLimitMph(Class, bBuiltUp);
	}

	double AdvanceM(int32 LimitMphIn, int32 AdvisoryMphIn)
	{
		const double V = LimitMphIn * MphToFps, Va = FMath::Min(AdvisoryMphIn, LimitMphIn) * MphToFps;
		const double Ft = 2.5 * V + (V * V - Va * Va) / (2.0 * 10.0) - 250.0;
		return FMath::Max(100.0, FMath::CeilToDouble(Ft / 25.0) * 25.0) * FtToM;
	}

	double ChevronSpacingM(int32 AdvisoryMphIn)
	{
		const double Ft = AdvisoryMphIn <= 15 ? 40.0 : AdvisoryMphIn <= 30 ? 80.0 : AdvisoryMphIn <= 45 ? 120.0 : AdvisoryMphIn <= 60 ? 160.0 : 200.0;
		return Ft * FtToM;
	}

	FCurveDevices DevicesFor(const FString& Class, bool bBuiltUp, int32 LimitMphIn, int32 AdvisoryMphIn)
	{
		FCurveDevices D;
		// 2C.06: may be omitted at 20 mph or less, and on urban streets under 1,000 vehicles a day (the local streets).
		if (LimitMphIn <= 20) return D;
		const bool bLocal = Class == TEXT("minor") || Class == TEXT("residential") || Class == TEXT("living_street") || Class == TEXT("service"); // the tile data calls local streets "minor"
		if (bBuiltUp && bLocal) return D;
		const int32 Diff = LimitMphIn - AdvisoryMphIn;
		if (Diff < 10) return D;       // at 5 mph the markings do (Table 2C-4 B)
		D.bSign = true;
		D.bPlaque = true;              // recommended at 10, required from 15 (Table 2C-4 C)
		D.bChevrons = Diff >= 20;      // Table 2C-4 B
		D.bTurn = AdvisoryMphIn <= 30; // 2C.07
		return D;
	}

	FString BladeText(const FString& Name)
	{
		static const TMap<FString, FString> Suffix = {
			{ TEXT("STREET"), TEXT("ST") }, { TEXT("AVENUE"), TEXT("AVE") }, { TEXT("ROAD"), TEXT("RD") }, { TEXT("DRIVE"), TEXT("DR") },
			{ TEXT("BOULEVARD"), TEXT("BLVD") }, { TEXT("HIGHWAY"), TEXT("HWY") }, { TEXT("LANE"), TEXT("LN") }, { TEXT("COURT"), TEXT("CT") },
			{ TEXT("PLACE"), TEXT("PL") }, { TEXT("PARKWAY"), TEXT("PKWY") }, { TEXT("CIRCLE"), TEXT("CIR") }, { TEXT("TERRACE"), TEXT("TER") },
			{ TEXT("TRAIL"), TEXT("TRL") }, { TEXT("SQUARE"), TEXT("SQ") }, { TEXT("EXPRESSWAY"), TEXT("EXPY") }, { TEXT("FREEWAY"), TEXT("FWY") },
			{ TEXT("TURNPIKE"), TEXT("TPKE") }, { TEXT("CAUSEWAY"), TEXT("CSWY") }, { TEXT("ALLEY"), TEXT("ALY") } };
		static const TMap<FString, FString> Direction = {
			{ TEXT("NORTH"), TEXT("N") }, { TEXT("SOUTH"), TEXT("S") }, { TEXT("EAST"), TEXT("E") }, { TEXT("WEST"), TEXT("W") },
			{ TEXT("NORTHEAST"), TEXT("NE") }, { TEXT("NORTHWEST"), TEXT("NW") }, { TEXT("SOUTHEAST"), TEXT("SE") }, { TEXT("SOUTHWEST"), TEXT("SW") } };
		TArray<FString> Words;
		Name.ToUpper().ParseIntoArrayWS(Words);
		for (FString& W : Words)
		{
			FString Clean;
			for (const TCHAR C : W) if (Glyph(C)) Clean.AppendChar(C);
			W = Clean;
		}
		Words.RemoveAll([](const FString& W) { return W.IsEmpty(); });
		if (Words.Num() >= 2)
		{
			if (const FString* S = Suffix.Find(Words.Last())) Words.Last() = *S;
		}
		if (Words.Num() >= 3)
		{
			if (const FString* D = Direction.Find(Words[0])) Words[0] = *D;
			if (const FString* D = Direction.Find(Words.Last())) Words.Last() = *D;
		}
		FString Out = FString::Join(Words, TEXT(" "));
		if (Out.Len() > 16) Out = Out.Left(16).TrimEnd();
		return Out;
	}

	void FindCurves(const FOsdsRibbon& Rb, TArray<FCurve>& Out)
	{
		Out.Reset();
		const int32 N = Rb.St.Num();
		if (N < 4) return;
		constexpr double WindowM = 10.0, MaxRadiusM = 400.0, MinTurnRad = 0.21, BridgeM = 15.0;
		TArray<double> Heading; Heading.SetNumUninitialized(N);
		Heading[0] = FMath::Atan2(Rb.St[0].T.Y, Rb.St[0].T.X);
		for (int32 i = 1; i < N; ++i)
		{
			// + is a right turn: x east, y south.
			const FVector2d A = Rb.St[i - 1].T, B = Rb.St[i].T;
			Heading[i] = Heading[i - 1] + FMath::Atan2(A.X * B.Y - A.Y * B.X, FVector2d::DotProduct(A, B));
		}
		TArray<double> Kappa; Kappa.Init(0.0, N);
		int32 J0 = 0, J1 = 0;
		for (int32 i = 0; i < N; ++i)
		{
			while (J0 < i && Rb.St[J0].S < Rb.St[i].S - WindowM) ++J0;
			J1 = FMath::Max(J1, i);
			while (J1 + 1 < N && Rb.St[J1 + 1].S <= Rb.St[i].S + WindowM) ++J1;
			const double Span = Rb.St[J1].S - Rb.St[J0].S;
			if (Span >= 4.0) Kappa[i] = (Heading[J1] - Heading[J0]) / Span;
		}
		auto SignOf = [&](int32 i) { return Kappa[i] > 1.0 / MaxRadiusM ? 1 : Kappa[i] < -1.0 / MaxRadiusM ? -1 : 0; };
		struct FRun { int32 A, B, Sign; };
		TArray<FRun> Runs;
		for (int32 i = 0; i < N; )
		{
			const int32 Sg = SignOf(i);
			int32 j = i;
			while (j + 1 < N && SignOf(j + 1) == Sg) ++j;
			if (Sg != 0)
			{
				// A short straight between two bends the same way is one curve.
				if (Runs.Num() && Runs.Last().Sign == Sg && Rb.St[i].S - Rb.St[Runs.Last().B].S < BridgeM) Runs.Last().B = j;
				else Runs.Add({ i, j, Sg });
			}
			i = j + 1;
		}
		for (const FRun& R : Runs)
		{
			FCurve C;
			C.S0 = Rb.St[R.A].S;
			C.S1 = Rb.St[R.B].S;
			C.TurnRad = Heading[R.B] - Heading[R.A];
			if (FMath::Abs(C.TurnRad) < MinTurnRad || C.S1 - C.S0 < 6.0) continue;
			double Sharpest = 0.0, E = 0.0;
			for (int32 i = R.A; i <= R.B; ++i)
			{
				Sharpest = FMath::Max(Sharpest, FMath::Abs(Kappa[i]));
				E += FMath::Abs(Rb.St[i].E);
			}
			C.RadiusM = 1.0 / FMath::Max(Sharpest, 1e-6);
			C.Superelevation = E / (R.B - R.A + 1);
			C.AdvisoryMph = AdvisoryMph(C.RadiusM, C.Superelevation);
			Out.Add(C);
		}
	}

	void AddSpeedLimit(FOsdsMeshData& Props, const FVector2d& BaseM, double GroundZM, double EdgeZM, double MountM, const FVector2d& Facing, int32 Mph, double WidthM)
	{
		// R2-1: 24 x 30 in on conventional roads; the legend scales with the plate.
		const double K = WidthM / (24.0 * InToM);
		const double W = WidthM, H = 30.0 * InToM * K;
		const double Bottom = EdgeZM + MountM;
		Post(Props, BaseM, Facing, FMath::Min(GroundZM, EdgeZM) - 0.3, Bottom + H - 0.05);
		const FFace Fc = FaceToward(Props, BaseM, Bottom + 0.5 * H, Facing, FaceOutM);
		Fc.Rect(-0.5 * W, -0.5 * H, 0.5 * W, 0.5 * H, 0.0, SignWhite);
		Fc.Back().Rect(-0.5 * W, -0.5 * H, 0.5 * W, 0.5 * H, 0.003, SignBack);
		const double In = 0.018 * K, Line = 0.016 * K;
		const FVector2d C4[4] = { FVector2d(-0.5 * W + In, -0.5 * H + In), FVector2d(0.5 * W - In, -0.5 * H + In), FVector2d(0.5 * W - In, 0.5 * H - In), FVector2d(-0.5 * W + In, 0.5 * H - In) };
		for (int32 k = 0; k < 4; ++k) Fc.Stroke(C4[k], C4[(k + 1) % 4], Line, LayerM, SignBlack);
		// SPEED / LIMIT in 4 in letters, the number in 10 in numerals.
		Fc.Text(TEXT("SPEED"), 0.0, 0.265 * K, 4.0 * InToM * K, W - 0.12 * K, LayerM, SignBlack);
		Fc.Text(TEXT("LIMIT"), 0.0, 0.135 * K, 4.0 * InToM * K, W - 0.12 * K, LayerM, SignBlack);
		Fc.Text(FString::FromInt(Mph), 0.0, -0.14 * K, 10.0 * InToM * K, W - 0.16 * K, LayerM, SignBlack);
	}

	void AddWarning(FOsdsMeshData& Props, const FVector2d& BaseM, double GroundZM, double EdgeZM, double MountM, const FVector2d& Facing, ESymbol Symbol, bool bRight, int32 PlaqueMph)
	{
		// A 30 in diamond; with a plaque the pair is raised so the plaque's bottom is 1 ft under the mounting height (MUTCD 2A.14).
		constexpr double SideM = 30.0 * InToM, PlaqueM = 18.0 * InToM, GapM = 0.03;
		const double D = SideM / UE_DOUBLE_SQRT_2;
		const double Bottom = EdgeZM + MountM + (PlaqueMph > 0 ? PlaqueM + GapM - 0.305 : 0.0);
		Post(Props, BaseM, Facing, FMath::Min(GroundZM, EdgeZM) - 0.3, Bottom + 2.0 * D - 0.08);
		const FFace Fc = FaceToward(Props, BaseM, Bottom + D, Facing, FaceOutM);
		const FVector2d Dia[4] = { FVector2d(0, -D), FVector2d(D, 0), FVector2d(0, D), FVector2d(-D, 0) };
		Fc.Poly(Dia, 0.0, SignYellow);
		const FVector2d DiaBack[4] = { FVector2d(0, -D), FVector2d(D, 0), FVector2d(0, D), FVector2d(-D, 0) };
		Fc.Back().Poly(DiaBack, 0.003, SignBack);
		for (int32 k = 0; k < 4; ++k) Fc.Stroke(Dia[k] * 0.93, Dia[(k + 1) % 4] * 0.93, 0.016, LayerM, SignBlack);
		// The arrow, in units of the half diagonal, drawn for a bend to the right.
		TArray<FVector2d, TInlineAllocator<8>> Line;
		switch (Symbol)
		{
		case ESymbol::Curve: Line = { { -0.16, -0.5 }, { -0.16, -0.12 }, { -0.08, 0.1 }, { 0.07, 0.26 }, { 0.24, 0.33 } }; break;
		case ESymbol::Turn: Line = { { -0.16, -0.5 }, { -0.16, 0.18 }, { 0.2, 0.18 } }; break;
		case ESymbol::ReverseCurve: Line = { { -0.18, -0.5 }, { -0.18, -0.3 }, { -0.1, -0.14 }, { 0.1, 0.06 }, { 0.18, 0.22 }, { 0.18, 0.34 } }; break;
		case ESymbol::ReverseTurn: Line = { { -0.18, -0.5 }, { -0.18, -0.1 }, { 0.18, -0.1 }, { 0.18, 0.32 } }; break;
		case ESymbol::Winding: Line = { { -0.05, -0.52 }, { -0.05, -0.42 }, { 0.14, -0.26 }, { 0.14, -0.14 }, { -0.14, 0.04 }, { -0.14, 0.16 }, { 0.06, 0.3 }, { 0.06, 0.38 } }; break;
		}
		const double Mirror = bRight ? 1.0 : -1.0;
		for (FVector2d& P : Line) P = FVector2d(P.X * Mirror, P.Y) * D;
		const double Wd = 0.13 * D;
		for (int32 k = 0; k + 1 < Line.Num(); ++k) Fc.Stroke(Line[k], Line[k + 1], Wd, LayerM, SignBlack);
		const FVector2d End = Line.Last(), Dir = (Line.Last() - Line[Line.Num() - 2]).GetSafeNormal(), Nn(-Dir.Y, Dir.X);
		FVector2d Head[3] = { End + Dir * 0.2 * D, End + Nn * 0.15 * D, End - Nn * 0.15 * D };
		Fc.Poly(Head, LayerM, SignBlack);
		if (PlaqueMph > 0)
		{
			// W13-1P: 18 x 18 in, the speed in 8 in numerals over MPH in 4 in letters.
			const FFace Pl = FaceToward(Props, BaseM, Bottom - GapM - 0.5 * PlaqueM, Facing, FaceOutM);
			const double Hh = 0.5 * PlaqueM;
			Pl.Rect(-Hh, -Hh, Hh, Hh, 0.0, SignYellow);
			Pl.Back().Rect(-Hh, -Hh, Hh, Hh, 0.003, SignBack);
			const FVector2d C4[4] = { FVector2d(-Hh + 0.014, -Hh + 0.014), FVector2d(Hh - 0.014, -Hh + 0.014), FVector2d(Hh - 0.014, Hh - 0.014), FVector2d(-Hh + 0.014, Hh - 0.014) };
			for (int32 k = 0; k < 4; ++k) Pl.Stroke(C4[k], C4[(k + 1) % 4], 0.012, LayerM, SignBlack);
			Pl.Text(FString::FromInt(PlaqueMph), 0.0, 0.07, 8.0 * InToM, PlaqueM - 0.1, LayerM, SignBlack);
			Pl.Text(TEXT("MPH"), 0.0, -0.125, 4.0 * InToM, PlaqueM - 0.12, LayerM, SignBlack);
		}
	}

	void AddChevron(FOsdsMeshData& Props, const FVector2d& BaseM, double GroundZM, double EdgeZM, const FVector2d& Facing, bool bRight, bool bTwoSided)
	{
		constexpr double W = 18.0 * InToM, H = 24.0 * InToM, MountM = 4.0 * FtToM;
		const double Bottom = EdgeZM + MountM;
		Post(Props, BaseM, Facing, FMath::Min(GroundZM, EdgeZM) - 0.3, Bottom + H - 0.03);
		auto Draw = [&](const FFace& Fc, bool bPointRight)
		{
			Fc.Rect(-0.5 * W, -0.5 * H, 0.5 * W, 0.5 * H, 0.0, SignYellow);
			const double Mx = bPointRight ? 1.0 : -1.0;
			Fc.Stroke(FVector2d(-0.1 * Mx, 0.23), FVector2d(0.12 * Mx, 0.0), 0.13, LayerM, SignBlack, false);
			Fc.Stroke(FVector2d(0.12 * Mx, 0.0), FVector2d(-0.1 * Mx, -0.23), 0.13, LayerM, SignBlack, false);
		};
		const FFace Front = FaceToward(Props, BaseM, Bottom + 0.5 * H, Facing, FaceOutM);
		Draw(Front, bRight);
		if (bTwoSided) Draw(FaceToward(Props, BaseM, Bottom + 0.5 * H, -Facing, FaceOutM), !bRight);
		else Front.Back().Rect(-0.5 * W, -0.5 * H, 0.5 * W, 0.5 * H, 0.003, SignBack);
	}

	void AddStreetBlades(FOsdsMeshData& Props, const FVector2d& PostM, double TopZM, const FString& Own, const FVector2d& OwnDir, const FString& Cross, const FVector2d& CrossDir)
	{
		// D3-1: 6 in letters on a 9 in blade (MUTCD 2D.43 asks 6 in upper-case letters on conventional
		// roads), white on green, lettered both sides, one blade along each street. 24 to 48 in long (estimate).
		constexpr double BladeH = 9.0 * InToM, CapM = 6.0 * InToM * 0.72, GapM = 0.02;
		double Z = TopZM;
		auto Blade = [&](const FString& Name, const FVector2d& Along)
		{
			const FString Text = BladeText(Name);
			if (Text.IsEmpty() || Along.IsNearlyZero()) return;
			const double L = FMath::Clamp(FFace::TextUnits(Text) * CapM / 6.0 + 0.14, 0.61, 1.22);
			const FVector2d A = Along.GetSafeNormal();
			for (const double Sd : { 1.0, -1.0 })
			{
				const FVector2d F = FVector2d(-A.Y, A.X) * Sd;
				const FFace Fc = FaceToward(Props, PostM, Z + 0.5 * BladeH, F, 0.004);
				Fc.Rect(-0.5 * L, -0.5 * BladeH, 0.5 * L, 0.5 * BladeH, 0.0, SignGreen);
				Fc.Text(Text, 0.0, 0.0, CapM, L - 0.1, LayerM, SignWhite);
			}
			Z += BladeH + GapM;
		};
		Blade(Own, OwnDir);
		Blade(Cross, CrossDir);
	}

	void Build(const OsdsTileDetail::FContext& X, FStats* OutStats)
	{
		FStats Stats;
		if (CVarRoadSigns.GetValueOnAnyThread() <= 0) { if (OutStats) *OutStats = Stats; return; }
		FOsdsTileBuild& B = X.B;
		const FOsdsRoadNetwork& Roads = B.Roads;
		FOsdsMeshData& Props = B.Layer(EOsdsTileLayer::Props);
		TArray<FVector2d> Placed;
		auto TooClose = [&](const FVector2d& P, double M) { for (const FVector2d& Q : Placed) { if (FVector2d::DistSquared(P, Q) < M * M) return true; } return false; };

		struct FSpot
		{
			FVector2d P;
			double GroundZ = 0.0, EdgeZ = 0.0, MountM = 0.0;
			FVector2d Facing;
			bool bBuiltUp = false;
		};
		// Where a sign stands beside station S of a ribbon, on side Sgn (+1: the +R side), read by a driver going Dir.
		const bool bUrbanArea = OsdsTileData::InUrbanArea(X.Data);
		auto Spot = [&](int32 r, double S, double Sgn, double Dir, FSpot& Out)
		{
			const FOsdsRibbon& Rb = Roads.Ribbons[r];
			FSignFrame Fr;
			if (!FrameAt(Rb, S, Fr)) return false;
			if (Rb.St[Fr.K].bBridge || Rb.St[Fr.K + 1].bBridge) return false;
			const int32 SideIndex = Sgn > 0.0 ? 1 : 0;
			const FOsdsRibbonSide& Side = Rb.Sides[SideIndex];
			const EOsdsRoadEdge Edge = Side.Edge.IsValidIndex(Fr.K) ? Side.Edge[Fr.K] : EOsdsRoadEdge::Rural;
			if (Side.Cut.IsValidIndex(Fr.K) && Side.Cut[Fr.K]) return false;
			using namespace OsdsRoadSection;
			// Lateral offset (MUTCD 2A.15): 2 ft behind the curb face in town; in the country 6 ft from the
			// paved edge (the shoulder's width and half as much again; the manual's 12 ft from the travelled
			// way where there is room, which a cut slope or a tree line seldom leaves: estimate).
			const double Out2 = Fr.HalfW + (Edge == EOsdsRoadEdge::Kerb ? GutterM + CurbBatterM + CurbTopM + 0.45 : Edge == EOsdsRoadEdge::Town ? TownEdgeM + 0.6 : RuralShoulderM + 0.6);
			Out.P = Fr.C + Fr.R * (Sgn * Out2);
			if (Out.P.X < 0.5 || Out.P.Y < 0.5 || Out.P.X > X.Side - 0.5 || Out.P.Y > X.Side - 0.5) return false;
			// The shared keep-off-road rule (any carriageway, junction pad or the next tile's seam).
			if (!Roads.CanStandAt(Out.P, 0.5)) return false;
			if (OsdsTileDetail::IsInsideBuilding(X.Data, X.Side, Out.P) || (X.IsWater && X.IsWater(Out.P))) return false;
			const double RoadZ = FMath::Lerp(Rb.St[Fr.K].Height(Fr.HalfW * Sgn), Rb.St[Fr.K + 1].Height(Fr.HalfW * Sgn), Fr.U);
			Out.EdgeZ = RoadZ;
			Out.GroundZ = B.StandingHeightAt(Out.P, RoadZ);
			// Not on a slope that falls away or a bank that would bury the sign; the mounting height counts from the higher of road and ground.
			if (!OsdsStanding::CanPlant(Out.GroundZ, RoadZ)) return false;
			Out.EdgeZ = OsdsStanding::SignBaseM(Out.GroundZ, RoadZ);
			Out.bBuiltUp = bUrbanArea || Edge != EOsdsRoadEdge::Rural;
			// Mounting height (MUTCD 2A.14): 5 ft above the edge of the travelled way in the country, 7 ft where people walk or park.
			Out.MountM = (Out.bBuiltUp ? 7.0 : 5.0) * FtToM;
			Out.Facing = -Fr.T * Dir;
			return true;
		};
		auto BuiltUpAt = [&](const FOsdsRibbon& Rb, double S)
		{
			if (bUrbanArea) return true;
			FSignFrame Fr;
			if (!FrameAt(Rb, S, Fr)) return false;
			for (int32 Sd = 0; Sd < 2; ++Sd)
			{
				if (Rb.Sides[Sd].Edge.IsValidIndex(Fr.K) && Rb.Sides[Sd].Edge[Fr.K] != EOsdsRoadEdge::Rural) return true;
			}
			return false;
		};
		auto LimitAt = [&](int32 r, double S)
		{
			const FOsdsRibbon& Rb = Roads.Ribbons[r];
			const FOsdsCellContext* Cell = X.Cells ? X.Cells->At(r, S) : nullptr;
			return LimitMph(Cell ? Cell->MaxSpeedKph : 0, Rb.Class, BuiltUpAt(Rb, S));
		};

		TArray<FCurve> Curves;
		for (int32 r = 0; r < Roads.Ribbons.Num(); ++r)
		{
			const FOsdsRibbon& Rb = Roads.Ribbons[r];
			if (Rb.bService || Rb.bTrack || Rb.bPit || Rb.bUnpaved || Rb.Class == TEXT("service") || Rb.St.Num() < 3 || Rb.Length() < 40.0) continue;
			const double SBegin = Rb.St[0].S, SEnd = Rb.St.Last().S;
			const int8 Travel = Rb.St[Rb.St.Num() / 2].Travel;

			// ---- curve warnings
			FindCurves(Rb, Curves);
			for (const double Dir : { 1.0, -1.0 })
			{
				if (Travel != 0 && Travel != static_cast<int8>(Dir)) continue;
				const int32 Num = Curves.Num();
				auto At = [&](int32 k) -> const FCurve& { return Curves[Dir > 0.0 ? k : Num - 1 - k]; };
				auto Entry = [&](const FCurve& C) { return Dir > 0.0 ? C.S0 : C.S1; };
				auto Exit = [&](const FCurve& C) { return Dir > 0.0 ? C.S1 : C.S0; };
				for (int32 i = 0; i < Num; )
				{
					int32 j = i;
					while (j + 1 < Num && FMath::Abs(Entry(At(j + 1)) - Exit(At(j))) < 600.0 * FtToM) ++j;
					const bool bOpposed = j > i && At(i).TurnRad * At(i + 1).TurnRad < 0.0;
					if (j == i + 1 && !bOpposed) j = i; // two bends the same way: each its own sign
					int32 Advisory = 100;
					for (int32 k = i; k <= j; ++k) Advisory = FMath::Min(Advisory, At(k).AdvisoryMph);
					const FCurve& First = At(i);
					const double Pc = Entry(First);
					const int32 Limit = LimitAt(r, Pc);
					const FCurveDevices Dev = DevicesFor(Rb.Class, BuiltUpAt(Rb, Pc), Limit, Advisory);
					if (Dev.bSign)
					{
						// In advance by the table; at the tile's first metres when the road enters the tile nearer than that.
						const double SSign = FMath::Clamp(Pc - Dir * AdvanceM(Limit, Advisory), SBegin + 3.0, SEnd - 3.0);
						FSpot Sp;
						if (FMath::Abs(Pc - SSign) < 12.0) { /* the tile before this one warns */ }
						else if (!Spot(r, SSign, Dir, Dir, Sp) || TooClose(Sp.P, 30.0)) ++Stats.Refused;
						else
						{
							const int32 Count = j - i + 1;
							const ESymbol Symbol = Count >= 3 ? ESymbol::Winding : Count == 2 ? (Dev.bTurn ? ESymbol::ReverseTurn : ESymbol::ReverseCurve) : (Dev.bTurn ? ESymbol::Turn : ESymbol::Curve);
							AddWarning(Props, Sp.P, Sp.GroundZ, Sp.EdgeZ, Sp.MountM, Sp.Facing, Symbol, First.TurnRad * Dir > 0.0, Dev.bPlaque ? Advisory : 0);
							Placed.Add(Sp.P);
							B.SignPointsCm.Add(FVector(Sp.P.X * 100.0, Sp.P.Y * 100.0, Sp.GroundZ * 100.0));
							++Stats.Warnings;
						}
					}
					i = j + 1;
				}
			}

			// ---- chevrons round the outside of the sharp curves
			for (const FCurve& C : Curves)
			{
				const double Mid = 0.5 * (C.S0 + C.S1);
				const FCurveDevices Dev = DevicesFor(Rb.Class, BuiltUpAt(Rb, Mid), LimitAt(r, Mid), C.AdvisoryMph);
				if (!Dev.bChevrons) continue;
				const double Len = C.S1 - C.S0;
				const int32 Count = FMath::Clamp(FMath::FloorToInt(Len / ChevronSpacingM(C.AdvisoryMph)) + 1, 3, 14);
				const double Outside = C.TurnRad > 0.0 ? -1.0 : 1.0;
				const double Dir = Travel != 0 ? static_cast<double>(Travel) : 1.0;
				for (int32 k = 0; k < Count; ++k)
				{
					FSpot Sp;
					if (!Spot(r, FMath::Clamp(C.S0 + Len * k / (Count - 1), SBegin + 0.5, SEnd - 0.5), Outside, Dir, Sp)) { ++Stats.Refused; continue; }
					AddChevron(Props, Sp.P, Sp.GroundZ, Sp.EdgeZ, Sp.Facing, C.TurnRad * Dir > 0.0, Travel == 0);
					Placed.Add(Sp.P);
					B.SignPointsCm.Add(FVector(Sp.P.X * 100.0, Sp.P.Y * 100.0, Sp.GroundZ * 100.0));
					++Stats.Chevrons;
				}
			}

			// ---- speed limits: past the junction a road starts from, and repeated along through roads
			// (MUTCD 2B.21: at the points of change and beyond major intersections; the repeat every half mile
			// in town and every mile in the country is (estimate)). Anchored to the world like the lane dashes.
			if (Rb.Class.EndsWith(TEXT("_link"))) continue;
			const bool bLocal = Rb.Class == TEXT("minor") || Rb.Class == TEXT("residential") || Rb.Class == TEXT("living_street") || Rb.Class == TEXT("unclassified"); // the tile data calls local streets "minor"
			const FVector2d T0 = Rb.St[0].T;
			const double Canon = (T0.X > 1e-6 || (FMath::Abs(T0.X) <= 1e-6 && T0.Y > 0.0)) ? 1.0 : -1.0;
			const FVector2d World0(static_cast<double>(X.Data.Id.X) * X.Side + Rb.St[0].C.X, static_cast<double>(X.Data.Id.Y) * X.Side + Rb.St[0].C.Y);
			const double Anchor = FVector2d::DotProduct(World0, T0) * Canon;
			for (const double Dir : { 1.0, -1.0 })
			{
				if (Travel != 0 && Travel != static_cast<int8>(Dir)) continue;
				TArray<double, TInlineAllocator<4>> At;
				const bool bFromJunction = Dir > 0.0 ? !Rb.bStartOnBoundary : !Rb.bEndOnBoundary;
				if (bFromJunction && Rb.Length() >= (bLocal ? 300.0 : 150.0)) At.Add(Dir > 0.0 ? SBegin + 45.0 : SEnd - 45.0);
				if (!bLocal)
				{
					const double Period = BuiltUpAt(Rb, 0.5 * (SBegin + SEnd)) ? 800.0 : 1600.0;
					const double Shifted = Anchor - (Dir * Canon > 0.0 ? 0.0 : 0.5 * Period);
					const double U0 = Shifted, U1 = Shifted + Canon * (SEnd - SBegin);
					for (double Mark = FMath::CeilToDouble(FMath::Min(U0, U1) / Period) * Period; Mark < FMath::Max(U0, U1); Mark += Period)
					{
						const double S = SBegin + Canon * (Mark - Shifted);
						if (At.Num() && FMath::Abs(S - At[0]) < 200.0) continue;
						if (S > SBegin + 5.0 && S < SEnd - 5.0) At.Add(S);
					}
				}
				for (const double S0 : At)
				{
					bool bDone = false;
					for (const double Shift : { 0.0, 35.0, -35.0 })
					{
						const double S = S0 + Dir * Shift;
						const int32 Limit = LimitAt(r, FMath::Clamp(S, SBegin, SEnd));
						FSpot Sp;
						if (Limit < 15 || !Spot(r, S, Dir, Dir, Sp) || TooClose(Sp.P, 30.0)) continue;
						const double Width = (Rb.Class == TEXT("motorway") ? 48.0 : Rb.Class == TEXT("trunk") ? 36.0 : 24.0) * InToM;
						AddSpeedLimit(Props, Sp.P, Sp.GroundZ, Sp.EdgeZ, Sp.MountM, Sp.Facing, Limit, Width);
						Placed.Add(Sp.P);
						B.SignPointsCm.Add(FVector(Sp.P.X * 100.0, Sp.P.Y * 100.0, Sp.GroundZ * 100.0));
						++Stats.SpeedLimits;
						bDone = true;
						break;
					}
					if (!bDone) ++Stats.Refused;
				}
			}
		}
		B.SpeedLimitSigns += Stats.SpeedLimits;
		B.WarningSigns += Stats.Warnings;
		B.ChevronSigns += Stats.Chevrons;
		if (Stats.SpeedLimits + Stats.Warnings + Stats.Chevrons > 0)
		{
			UE_LOG(LogTemp, Display, TEXT("OSDS tile %s: road signs: %d speed limit, %d curve warnings, %d chevrons (%d spots refused)"),
				*OsdsTileName(X.Data.Id), Stats.SpeedLimits, Stats.Warnings, Stats.Chevrons, Stats.Refused);
		}
		if (OutStats) *OutStats = Stats;
	}
}
