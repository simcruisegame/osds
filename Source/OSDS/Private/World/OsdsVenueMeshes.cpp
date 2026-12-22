// Copyright OSDS contributors. All Rights Reserved.

#include "OsdsVenueMeshes.h"

namespace OsdsVenueMeshes
{
	uint32 Mix(uint32 A, uint32 B) { return HashCombineFast(A * 0x9E3779B1u, B * 0x85EBCA6Bu + 0x27D4EB2Fu); }
	double Unit(uint32 H) { H ^= H >> 15; H *= 0x2C1B3C6Du; H ^= H >> 12; H *= 0x297A2D39u; H ^= H >> 15; return H / 4294967296.0; }
	FLinearColor Rgb(uint8 R, uint8 G, uint8 B) { return FLinearColor::FromSRGBColor(FColor(R, G, B)); }

	void FWriter::Quad(const FVector3d& A, const FVector3d& B, const FVector3d& C, const FVector3d& D, const FVector3d& Facing, const FLinearColor& Colour, float Kind) const
	{
		const FVector3d P[4] = { A, B, C, D };
		const double Len = FVector3d::Dist(A, B), High = FVector3d::Dist(A, D);
		// 2 m over the ground: the building material darkens a wall's foot, and these are not walls.
		const FVector2D UV[4] = { FVector2D(0.0, 2.0), FVector2D(Len, 2.0), FVector2D(Len, 2.0 + High), FVector2D(0.0, 2.0 + High) };
		const FVector N = Facing.GetSafeNormal();
		while (M.UV2.Num() < M.Positions.Num()) M.UV2.Add(FVector2D(FOsdsMeshData::AcrossOffRoad, 0.0));
		int32 I[4];
		for (int32 k = 0; k < 4; ++k)
		{
			I[k] = M.Add(FVector(P[k] * 100.0), N, Colour, UV[k], FVector2D(Kind, Seed));
			M.UV2.Add(FVector2D(FOsdsMeshData::AcrossOffRoad, 0.0));
		}
		M.Quad(I[0], I[1], I[2], I[3], N);
	}

	void FWriter::Tri(const FVector3d& A, const FVector3d& B, const FVector3d& C, const FVector3d& Facing, const FLinearColor& Colour, float Kind) const
	{
		const FVector N = Facing.GetSafeNormal();
		while (M.UV2.Num() < M.Positions.Num()) M.UV2.Add(FVector2D(FOsdsMeshData::AcrossOffRoad, 0.0));
		int32 I[3];
		const FVector3d P[3] = { A, B, C };
		for (int32 k = 0; k < 3; ++k)
		{
			I[k] = M.Add(FVector(P[k] * 100.0), N, Colour, FVector2D(k * 0.5, 2.0), FVector2D(Kind, Seed));
			M.UV2.Add(FVector2D(FOsdsMeshData::AcrossOffRoad, 0.0));
		}
		M.Tri(I[0], I[1], I[2], N);
	}

	void FWriter::Box(const FVector3d& Foot, const FVector2d& Along, double HalfLong, double HalfWide, double High, const FLinearColor& Colour, float Kind, uint32 Faces) const
	{
		const FVector3d X(Along.X, Along.Y, 0.0), Y(-Along.Y, Along.X, 0.0), H(0.0, 0.0, High);
		const FVector3d A = Foot - X * HalfLong - Y * HalfWide, B = Foot + X * HalfLong - Y * HalfWide, C = Foot + X * HalfLong + Y * HalfWide, D = Foot - X * HalfLong + Y * HalfWide;
		if (Faces & 1u) Quad(A, B, B + H, A + H, -Y, Colour, Kind);
		if (Faces & 2u) Quad(C, D, D + H, C + H, Y, Colour, Kind);
		if (Faces & 4u) Quad(D, A, A + H, D + H, -X, Colour, Kind);
		if (Faces & 8u) Quad(B, C, C + H, B + H, X, Colour, Kind);
		if (Faces & 16u) Quad(A + H, B + H, C + H, D + H, FVector3d(0, 0, 1), Colour, Kind);
		if (Faces & 32u) Quad(A, B, C, D, FVector3d(0, 0, -1), Colour, Kind);
	}

	void FWriter::Tube(const FVector3d& A, const FVector3d& B, double Radius, int32 Sides, const FLinearColor& Colour, float Kind, bool bEnds) const
	{
		const FVector3d Axis = (B - A).GetSafeNormal();
		const FVector3d U = FVector3d::CrossProduct(Axis, FMath::Abs(Axis.Z) > 0.9 ? FVector3d(1, 0, 0) : FVector3d(0, 0, 1)).GetSafeNormal();
		const FVector3d V = FVector3d::CrossProduct(Axis, U);
		for (int32 s = 0; s < Sides; ++s)
		{
			const double T0 = UE_DOUBLE_TWO_PI * s / Sides, T1 = UE_DOUBLE_TWO_PI * (s + 1) / Sides;
			const FVector3d D0 = (U * FMath::Cos(T0) + V * FMath::Sin(T0)) * Radius, D1 = (U * FMath::Cos(T1) + V * FMath::Sin(T1)) * Radius;
			Quad(A + D0, A + D1, B + D1, B + D0, D0 + D1, Colour, Kind);
			if (bEnds)
			{
				Tri(B, B + D0, B + D1, Axis, Colour, Kind);
				Tri(A, A + D0, A + D1, -Axis, Colour, Kind);
			}
		}
	}

	namespace
	{
		namespace VK = OsdsSurfaceKind;
		const FVector2d LongWay(1.0, 0.0);

		FLinearColor ShirtOf(uint32 H)
		{
			// A crowd from far off: mostly white, grey, dark blue and black, with bright ones between (estimate).
			static const FColor C[] = { FColor(226, 224, 218), FColor(206, 204, 200), FColor(150, 152, 156), FColor(44, 48, 58), FColor(34, 34, 37), FColor(48, 66, 106),
				FColor(74, 98, 138), FColor(156, 44, 40), FColor(176, 72, 48), FColor(196, 152, 60), FColor(66, 104, 72), FColor(120, 94, 72), FColor(170, 118, 138), FColor(98, 142, 176) };
			return FLinearColor::FromSRGBColor(C[H % UE_ARRAY_COUNT(C)]) * static_cast<float>(0.75 + 0.3 * Unit(Mix(H, 11u)));
		}

		void SeatBlock(EOsdsVenueMesh Kind, int32 Lod, FOsdsMeshData& Out)
		{
			const double Full = Kind == EOsdsVenueMesh::SeatsEmpty ? 0.0 : Kind == EOsdsVenueMesh::SeatsHalf ? 0.5 : 0.93;
			const uint32 Salt = 100u + static_cast<uint32>(Kind);
			const FLinearColor Concrete = Rgb(142, 141, 136), Step = Rgb(160, 159, 153), Seat = Rgb(104, 114, 128);
			static const FColor Skins[4] = { FColor(206, 164, 136), FColor(180, 132, 102), FColor(126, 86, 64), FColor(84, 60, 47) };
			const FWriter W{ Out };
			const double X0 = -0.5 * BlockWideM, X1 = X0 + SeatsAcross * SeatM, X2 = 0.5 * BlockWideM;
			if (Lod >= 2)
			{
				// Far away: the rake as one face, and two people (or seats) to a patch of colour.
				const FVector3d Rake(0.0, -BlockUpM, BlockDeepM);
				W.Quad(FVector3d(X0, 0, 0.1), FVector3d(X2, 0, 0.1), FVector3d(X2, BlockDeepM, BlockUpM + 0.1), FVector3d(X0, BlockDeepM, BlockUpM + 0.1), Rake, Concrete, VK::Trim);
			}
			else
			{
				for (int32 Row = 0; Row < SeatRows; ++Row)
				{
					const double Y = Row * RowDeepM, Z = Row * RowUpM;
					W.Quad(FVector3d(X0, Y, Z), FVector3d(X2, Y, Z), FVector3d(X2, Y, Z + RowUpM), FVector3d(X0, Y, Z + RowUpM), FVector3d(0, -1, 0), Concrete * 0.86f, VK::Trim);
					W.Quad(FVector3d(X0, Y, Z + RowUpM), FVector3d(X2, Y, Z + RowUpM), FVector3d(X2, Y + RowDeepM, Z + RowUpM), FVector3d(X0, Y + RowDeepM, Z + RowUpM), FVector3d(0, 0, 1), Concrete, VK::Trim);
					// The aisle: a half step in every row, paler where feet keep it clean.
					W.Box(FVector3d(0.5 * (X1 + X2), Y + 0.75 * RowDeepM, Z + RowUpM), LongWay, 0.5 * AisleM - 0.08, 0.25 * RowDeepM, 0.5 * RowUpM, Step, VK::Trim, 1u | 16u);
				}
			}
			const int32 Join = Lod >= 2 ? 2 : 1;
			for (int32 Row = 0; Row < SeatRows; ++Row)
			{
				for (int32 s = 0; s < SeatsAcross; s += Join)
				{
					const uint32 H = Mix(Mix(Salt, static_cast<uint32>(Row)), static_cast<uint32>(s));
					const double X = X0 + (s + 0.5 * Join) * SeatM, Y = (Row + 0.5) * RowDeepM, Z = (Row + 1) * RowUpM;
					const double Half = 0.5 * Join * SeatM;
					if (Unit(H) >= Full)
					{
						W.Quad(FVector3d(X - Half * 0.88, Y + 0.14, Z + 0.4), FVector3d(X + Half * 0.88, Y + 0.14, Z + 0.4), FVector3d(X + Half * 0.88, Y + 0.24, Z + 0.8), FVector3d(X - Half * 0.88, Y + 0.24, Z + 0.8), FVector3d(0, -1, 0.2), Seat, VK::Trim);
						if (Lod == 0) W.Box(FVector3d(X, Y, Z + 0.4), LongWay, Half * 0.88, 0.2, 0.05, Seat * 0.85f, VK::Trim, 1u | 16u);
						continue;
					}
					const FLinearColor Shirt = ShirtOf(Mix(H, 6u)), Trousers = Rgb(46, 52, 66) * static_cast<float>(0.7 + 0.8 * Unit(Mix(H, 7u)));
					const FLinearColor Skin = FLinearColor::FromSRGBColor(Skins[Mix(H, 10u) % 4u]);
					const bool bCap = Unit(Mix(H, 8u)) < 0.45, bStands = Unit(Mix(H, 4u)) < 0.12; // estimates
					const double Cx = X + (Unit(Mix(H, 5u)) - 0.5) * 0.08, Up = Z + (bStands ? 0.85 : 0.42), Tall = 0.54 + 0.08 * Unit(Mix(H, 3u));
					const double Wide = Half * 0.8;
					if (Lod >= 2)
					{
						W.Quad(FVector3d(X - Wide, Y, Z + 0.3), FVector3d(X + Wide, Y, Z + 0.3), FVector3d(X + Wide * 0.8, Y + 0.1, Z + 1.15), FVector3d(X - Wide * 0.8, Y + 0.1, Z + 1.15), FVector3d(0, -1, 0.25), Shirt * 0.9f, VK::Trim);
						continue;
					}
					if (Lod == 1)
					{
						W.Quad(FVector3d(Cx - Wide, Y, Up - 0.12), FVector3d(Cx + Wide, Y, Up - 0.12), FVector3d(Cx + Wide * 0.85, Y + 0.04, Up + Tall), FVector3d(Cx - Wide * 0.85, Y + 0.04, Up + Tall), FVector3d(0, -1, 0.15), Shirt, VK::Trim);
						W.Quad(FVector3d(Cx - 0.1, Y, Up + Tall), FVector3d(Cx + 0.1, Y, Up + Tall), FVector3d(Cx + 0.09, Y, Up + Tall + 0.26), FVector3d(Cx - 0.09, Y, Up + Tall + 0.26), FVector3d(0, -1, 0.15), bCap ? ShirtOf(Mix(H, 9u)) : Skin, VK::Trim);
						continue;
					}
					if (bStands) W.Box(FVector3d(Cx, Y, Z), LongWay, 0.15, 0.1, 0.85, Trousers, VK::Trim, 15u);
					else
					{
						W.Box(FVector3d(Cx, Y - 0.14, Z + 0.34), LongWay, 0.17, 0.22, 0.14, Trousers, VK::Trim, 1u | 12u | 16u);
						W.Box(FVector3d(Cx, Y - 0.32, Z), LongWay, 0.15, 0.05, 0.36, Trousers, VK::Trim, 13u);
					}
					W.Box(FVector3d(Cx, Y + 0.08, Up), LongWay, Wide, 0.11, Tall, Shirt, VK::Trim, 31u);
					const FVector3d Head(Cx, Y + 0.05, Up + Tall + 0.02);
					W.Box(Head, LongWay, 0.08, 0.095, 0.22, Skin, VK::Trim, 31u);
					W.Box(Head + FVector3d(0, bCap ? -0.02 : 0.02, 0.15), LongWay, 0.09, bCap ? 0.13 : 0.1, 0.09, bCap ? ShirtOf(Mix(H, 9u)) : Rgb(52, 40, 32), VK::Trim, 31u);
				}
			}
		}

		/** A wire seen from both sides: a strip each way. */
		void WireStrip(const FWriter& W, const FVector3d& A, const FVector3d& B, double Thick, const FLinearColor& Colour)
		{
			const FVector3d D = (B - A).GetSafeNormal(), S = FMath::Abs(D.Z) > 0.7 ? FVector3d(0.5 * Thick, 0, 0) : FVector3d(0, 0, 0.5 * Thick);
			W.Quad(A - S, B - S, B + S, A + S, FVector3d(0, -1, 0), Colour, VK::Trim);
			W.Quad(B - S, A - S, A + S, B + S, FVector3d(0, 1, 0), Colour, VK::Trim);
		}

		void FencePanel(EOsdsVenueMesh Kind, int32 Lod, FOsdsMeshData& Out)
		{
			const FWriter W{ Out };
			const bool bCatch = Kind == EOsdsVenueMesh::CatchFence, bWire = Kind != EOsdsVenueMesh::LowFencePosts;
			const double L = bCatch ? FencePanelM : LowFencePanelM, H = bCatch ? CatchFenceM : LowFenceM;
			const FLinearColor Wire = Rgb(134, 138, 140), Post = Rgb(146, 150, 152);
			// The real mesh (about 5 cm) is far finer than a frame can show: a wider grid of a little thicker
			// wire gives the same grey veil (estimate).
			const double Grid = Lod == 0 ? 0.31 : 0.92, Thick = Lod == 0 ? 0.006 : 0.014;
			const int32 Nx = FMath::RoundToInt(L / Grid), Nz = FMath::RoundToInt(H / Grid);
			for (int32 i = 0; bWire && i < Nx; ++i) WireStrip(W, FVector3d(-0.5 * L + (i + 0.5) * L / Nx, 0, 0), FVector3d(-0.5 * L + (i + 0.5) * L / Nx, 0, H), Thick, Wire);
			for (int32 j = 0; bWire && j < Nz; ++j) WireStrip(W, FVector3d(-0.5 * L, 0, (j + 0.5) * H / Nz), FVector3d(0.5 * L, 0, (j + 0.5) * H / Nz), Thick, Wire);
			if (!bCatch)
			{
				W.Tube(FVector3d(-0.5 * L, 0, -0.3), FVector3d(-0.5 * L, 0, H + 0.05), 0.03, Lod == 0 ? 6 : 3, Post, VK::Metal);
				W.Tube(FVector3d(-0.5 * L, 0, H), FVector3d(0.5 * L, 0, H), 0.021, Lod == 0 ? 5 : 3, Post, VK::Metal);
			}
		}

		void Wheels(const FWriter& W, const TArray<double>& At, double HalfWide, double Radius, int32 Lod)
		{
			for (const double X : At) for (const double Side : { -1.0, 1.0 })
			{
				W.Tube(FVector3d(X, Side * (HalfWide - 0.22), Radius), FVector3d(X, Side * HalfWide, Radius), Radius, Lod == 0 ? 12 : 6, Rgb(28, 28, 30), VK::Trim, true);
				if (Lod == 0) W.Tube(FVector3d(X, Side * (HalfWide - 0.1), Radius), FVector3d(X, Side * (HalfWide + 0.01), Radius), Radius * 0.6, 8, Rgb(134, 137, 140), VK::Metal, true);
			}
		}

		/** A body from its side outline, rows of (x, z) from nose to tail, drawn in from HalfLow at Floor to HalfHigh at HighZ. */
		void Shell(const FWriter& W, const TArray<FVector2d>& Top, double Floor, double HalfLow, double HalfHigh, double HighZ, const FLinearColor& Colour, float Kind)
		{
			auto HalfAt = [&](double Z) { return FMath::Lerp(HalfLow, HalfHigh, FMath::Clamp((Z - Floor) / FMath::Max(HighZ - Floor, 0.01), 0.0, 1.0)); };
			for (int32 i = 0; i + 1 < Top.Num(); ++i)
			{
				const FVector2d A = Top[i], B = Top[i + 1];
				const double Ha = HalfAt(A.Y), Hb = HalfAt(B.Y);
				W.Quad(FVector3d(A.X, -Ha, A.Y), FVector3d(B.X, -Hb, B.Y), FVector3d(B.X, Hb, B.Y), FVector3d(A.X, Ha, A.Y), FVector3d(A.Y - B.Y, 0, B.X - A.X), Colour, Kind);
				if (FMath::Abs(B.X - A.X) < 1e-3) continue;
				for (const double S : { -1.0, 1.0 })
				{
					W.Quad(FVector3d(A.X, S * HalfLow, Floor), FVector3d(B.X, S * HalfLow, Floor), FVector3d(B.X, S * Hb, B.Y), FVector3d(A.X, S * Ha, A.Y), FVector3d(0, S, 0.15), Colour, Kind);
				}
			}
		}

		void ParkedCar(EOsdsVenueMesh Kind, int32 Lod, FOsdsMeshData& Out)
		{
			const FWriter W{ Out };
			const bool bPickup = Kind == EOsdsVenueMesh::PickupWhite || Kind == EOsdsVenueMesh::PickupDark;
			FLinearColor C = Rgb(214, 214, 210);
			switch (Kind)
			{
			case EOsdsVenueMesh::CarBlack: C = Rgb(34, 35, 38); break;
			case EOsdsVenueMesh::CarGrey: C = Rgb(128, 132, 136); break;
			case EOsdsVenueMesh::CarRed: C = Rgb(134, 34, 32); break;
			case EOsdsVenueMesh::CarBlue: C = Rgb(46, 68, 108); break;
			case EOsdsVenueMesh::PickupDark: C = Rgb(58, 60, 64); break;
			default: break;
			}
			// Plain shapes of the common sizes: a 4.6 x 1.8 x 1.45 m car and a 5.8 x 2.0 x 1.9 m pickup (estimates).
			const FLinearColor Glass = Rgb(26, 32, 36), Lamp = Rgb(220, 222, 220), Red = Rgb(120, 20, 18);
			const double L = bPickup ? 2.9 : 2.3, Wd = bPickup ? 1.0 : 0.9, Floor = bPickup ? 0.45 : 0.28, Belt = bPickup ? 1.12 : 0.92, Roof = bPickup ? 1.88 : 1.45;
			if (bPickup) Shell(W, { { -L, Floor }, { -L, 0.98 }, { -0.95 * L, 1.08 }, { -0.42 * L, Belt }, { 0.98 * L, Belt }, { L, 1.05 }, { L, Floor } }, Floor, Wd, Wd * 0.95, Belt, C, VK::Terrazzo);
			else Shell(W, { { -L, Floor }, { -L, 0.62 }, { -0.93 * L, 0.74 }, { -0.42 * L, Belt }, { 0.7 * L, Belt + 0.02 }, { 0.98 * L, 0.9 }, { L, 0.8 }, { L, Floor } }, Floor, Wd, Wd * 0.94, Belt, C, VK::Terrazzo);
			const double F0 = -0.42 * L, F1 = bPickup ? -0.16 * L : -0.1 * L, R1 = bPickup ? 0.2 * L : 0.36 * L, R0 = bPickup ? 0.26 * L : 0.76 * L;
			Shell(W, { { F0, Belt }, { F1, Roof - 0.05 }, { R1, Roof - 0.05 }, { R0, Belt } }, Belt, Wd * 0.92, Wd * 0.72, Roof, Glass, VK::Railing);
			Shell(W, { { F1 - 0.02, Roof - 0.06 }, { F1 + 0.2, Roof }, { R1 - 0.2, Roof }, { R1 + 0.02, Roof - 0.06 } }, Roof - 0.07, Wd * 0.75, Wd * 0.7, Roof, C, VK::Terrazzo);
			Wheels(W, { -0.62 * L, 0.6 * L }, Wd * 0.97, bPickup ? 0.4 : 0.33, Lod);
			if (Lod > 0) return;
			for (const double S : { -1.0, 1.0 })
			{
				W.Box(FVector3d(-L + 0.02, S * (Wd - 0.28), Belt * 0.6), LongWay, 0.05, 0.16, 0.12, Lamp, VK::Trim, 31u);
				W.Box(FVector3d(L - 0.02, S * (Wd - 0.2), Belt * 0.75), LongWay, 0.05, 0.13, 0.14, Red, VK::Trim, 31u);
				W.Box(FVector3d(F0 + 0.35, S * (Wd + 0.06), Belt + 0.02), LongWay, 0.06, 0.1, 0.12, C * 0.8f, VK::Trim, 63u);
				W.Box(FVector3d(0.12 * L, S * Wd * 0.83, Belt), LongWay, 0.035, 0.025, Roof - Belt - 0.08, C * 0.5f, VK::Trim, 15u);
			}
			if (bPickup) W.Box(FVector3d(0.64 * L, 0, Belt - 0.02), LongWay, 0.33 * L, Wd * 0.8, 0.03, Rgb(36, 37, 39), VK::Trim, 16u);
		}

		void Camper(EOsdsVenueMesh Kind, int32 Lod, FOsdsMeshData& Out)
		{
			const FWriter W{ Out };
			const bool bTrailer = Kind == EOsdsVenueMesh::TravelTrailer;
			// A class A motorhome about 10.5 x 2.55 x 3.5 m, a travel trailer about 7.5 x 2.5 x 3.0 m (estimates).
			const double L = bTrailer ? 3.75 : 5.25, Wd = 1.27, Floor = bTrailer ? 0.55 : 0.5, Top = bTrailer ? 3.0 : 3.5;
			const FLinearColor C = Kind == EOsdsVenueMesh::MotorhomeTan ? Rgb(186, 172, 148) : Rgb(218, 217, 212), Stripe = Kind == EOsdsVenueMesh::MotorhomeTan ? Rgb(104, 78, 58) : Rgb(88, 98, 112), Glass = Rgb(26, 31, 35);
			Shell(W, { { -L, Floor }, { -L + 0.02, 1.4 }, { -L + (bTrailer ? 0.35 : 0.12), Top - 0.25 }, { -L + 0.6, Top }, { L - 0.1, Top }, { L, Top - 0.1 }, { L, Floor } }, Floor, Wd, Wd * 0.98, Top, C, VK::Terrazzo);
			Wheels(W, bTrailer ? TArray<double>{ 0.1, 0.95 } : TArray<double>{ -0.62 * L, 0.48 * L }, Wd * 0.98, bTrailer ? 0.36 : 0.48, Lod);
			for (const double S : { -1.0, 1.0 })
			{
				W.Box(FVector3d(0, S * (Wd + 0.005), 1.2), LongWay, L * 0.9, 0.012, 0.22, Stripe, VK::Trim, 3u);
				for (const double X : { -0.3, 0.1, 0.55 }) W.Box(FVector3d(X * L, S * (Wd + 0.005), 1.75), LongWay, 0.42, 0.015, 0.62, Glass, VK::Railing, 3u);
			}
			if (!bTrailer) W.Quad(FVector3d(-L - 0.02, -1.1, 1.5), FVector3d(-L - 0.02, 1.1, 1.5), FVector3d(-L + 0.07, 1.1, 2.75), FVector3d(-L + 0.07, -1.1, 2.75), FVector3d(-1, 0, 0.05), Glass, VK::Railing);
			if (Lod > 0) return;
			W.Box(FVector3d(0.3 * L, 0, Top), LongWay, 0.5, 0.35, 0.28, Rgb(196, 196, 192), VK::Trim);
			W.Box(FVector3d(-0.35 * L, 0, Top), LongWay, 0.3, 0.3, 0.14, Rgb(176, 178, 178), VK::Trim);
			W.Box(FVector3d(-0.08 * L, -Wd - 0.015, Floor + 0.15), LongWay, 0.36, 0.02, 1.95, C * 0.86f, VK::Trim, 1u); // the door
			// The awning on the door side, on two poles.
			const double A0 = -0.25 * L, A1 = 0.5 * L, Far = -Wd - 2.3;
			W.Quad(FVector3d(A0, -Wd, 2.6), FVector3d(A1, -Wd, 2.6), FVector3d(A1, Far, 2.25), FVector3d(A0, Far, 2.25), FVector3d(0, 0, 1), Stripe, VK::Trim);
			W.Quad(FVector3d(A0, -Wd, 2.58), FVector3d(A1, -Wd, 2.58), FVector3d(A1, Far, 2.23), FVector3d(A0, Far, 2.23), FVector3d(0, 0, -1), Stripe * 0.7f, VK::Trim);
			for (const double X : { A0, A1 }) W.Tube(FVector3d(X, Far, 0), FVector3d(X, Far, 2.25), 0.02, 4, Rgb(170, 172, 172), VK::Metal);
		}

		void TeamHauler(EOsdsVenueMesh Kind, int32 Lod, FOsdsMeshData& Out)
		{
			const FWriter W{ Out };
			// A team's tractor and a 53 ft (16.2 m) trailer, 2.6 m wide (8.5 ft, 23 CFR 658) and 4.05 m high
			// (13.5 ft, the usual state limit). Plain colours, no names.
			const FLinearColor C = Kind == EOsdsVenueMesh::HaulerBlue ? Rgb(40, 62, 108) : Kind == EOsdsVenueMesh::HaulerRed ? Rgb(138, 38, 36) : Kind == EOsdsVenueMesh::HaulerDark ? Rgb(42, 44, 48) : Rgb(212, 212, 208);
			const FLinearColor Band = Kind == EOsdsVenueMesh::HaulerWhite ? Rgb(96, 104, 114) : Rgb(204, 204, 200), Chrome = Rgb(150, 153, 156), Glass = Rgb(26, 31, 35);
			W.Box(FVector3d(3.0, 0, 1.05), LongWay, 8.1, 1.3, 3.0, C, VK::Terrazzo, 63u);
			for (const double S : { -1.0, 1.0 }) W.Box(FVector3d(3.0, S * 1.302, 1.5), LongWay, 8.05, 0.008, 0.55, Band, VK::Trim, 3u);
			W.Box(FVector3d(3.4, 0, 0.5), LongWay, 4.2, 1.2, 0.56, C * 0.7f, VK::Trim, 47u);
			Shell(W, { { -8.9, 0.6 }, { -8.89, 1.5 }, { -8.6, 1.75 }, { -7.6, 1.9 }, { -7.2, 2.7 }, { -6.7, 3.3 }, { -5.6, 3.7 }, { -5.5, 3.7 }, { -5.5, 0.6 } }, 0.6, 1.2, 1.12, 3.7, C, VK::Terrazzo);
			W.Quad(FVector3d(-7.6, -0.95, 1.97), FVector3d(-7.6, 0.95, 1.97), FVector3d(-7.24, 0.95, 2.72), FVector3d(-7.24, -0.95, 2.72), FVector3d(-1, 0, 0.5), Glass, VK::Railing);
			for (const double S : { -1.0, 1.0 }) W.Box(FVector3d(-6.6, S * 1.17, 1.95), LongWay, 0.38, 0.03, 0.7, Glass, VK::Railing, 3u);
			Wheels(W, { -8.1, -5.1, -3.8, 8.0, 9.3 }, 1.25, 0.5, Lod);
			if (Lod > 0) return;
			for (const double S : { -1.0, 1.0 })
			{
				W.Tube(FVector3d(-5.3, S * 1.1, 0.9), FVector3d(-5.3, S * 1.1, 3.95), 0.08, 8, Chrome, VK::Metal, true);
				W.Tube(FVector3d(-6.9, S * 1.05, 0.75), FVector3d(-5.8, S * 1.05, 0.75), 0.3, 10, Chrome, VK::Metal, true);
			}
		}

		void TyreWall(int32 Lod, FOsdsMeshData& Out)
		{
			const FWriter W{ Out };
			const FLinearColor Rubber = Rgb(34, 34, 36), Belt = Rgb(150, 150, 146);
			if (Lod > 0) { W.Box(FVector3d(0, 0, 0), LongWay, 0.5 * TyreWallM, 0.33, 1.0, Rubber, VK::Trim); return; }
			for (int32 i = 0; i < 3; ++i) for (int32 t = 0; t < 4; ++t)
			{
				const double X = (i - 1) * TyreWallM / 3.0;
				W.Tube(FVector3d(X, 0, t * 0.25 + 0.015), FVector3d(X, 0, t * 0.25 + 0.235), 0.33, 10, Rubber * (t % 2 ? 1.f : 0.85f), VK::Trim, true);
			}
			W.Box(FVector3d(0, -0.34, 0.42), LongWay, 0.5 * TyreWallM, 0.01, 0.16, Belt, VK::Trim, 3u); // the belt that ties them
		}

		void Tent(FOsdsMeshData& Out)
		{
			const FWriter W{ Out };
			const FLinearColor C = Rgb(196, 196, 190), Leg = Rgb(160, 162, 162);
			const FVector3d Peak(0, 0, 3.2), Flat(1, 1, 0);
			const FVector3d P[4] = { FVector3d(-1.5, -1.5, 2.2), FVector3d(1.5, -1.5, 2.2), FVector3d(1.5, 1.5, 2.2), FVector3d(-1.5, 1.5, 2.2) };
			for (int32 k = 0; k < 4; ++k)
			{
				const FVector3d A = P[k], B = P[(k + 1) % 4], Side = ((A + B) * Flat).GetSafeNormal();
				W.Tri(A, B, Peak, Side + FVector3d(0, 0, 1.5), C, VK::Trim);
				W.Tri(A, B, Peak, -Side - FVector3d(0, 0, 1.5), C * 0.6f, VK::Trim);
				W.Quad(A - FVector3d(0, 0, 0.25), B - FVector3d(0, 0, 0.25), B, A, Side, C, VK::Trim);
				W.Tube(A * Flat, A, 0.02, 4, Leg, VK::Metal);
			}
		}
	}

	FInfo Info(EOsdsVenueMesh Kind)
	{
		// Distances are estimates to keep a whole venue inside about 2 ms of an RTX 2070's frame (to be measured).
		FInfo I;
		if (Kind <= EOsdsVenueMesh::SeatsFullC) { I.Lods = 3; I.LodAtM[0] = 40.0; I.LodAtM[1] = 130.0; I.CullM = 1400.0; return I; }
		switch (Kind)
		{
		case EOsdsVenueMesh::CatchFence: I.Lods = 2; I.LodAtM[0] = 35.0; I.CullM = 220.0; return I;
		case EOsdsVenueMesh::LowFence: case EOsdsVenueMesh::LowFencePosts: I.Lods = 2; I.LodAtM[0] = 20.0; I.CullM = 160.0; return I;
		case EOsdsVenueMesh::TyreWall: I.Lods = 2; I.LodAtM[0] = 60.0; I.CullM = 500.0; I.bShadow = true; I.bCollide = true; return I;
		case EOsdsVenueMesh::Canopy: I.CullM = 350.0; I.bShadow = true; return I;
		default: break;
		}
		I.Lods = 2; I.LodAtM[0] = Kind >= EOsdsVenueMesh::MotorhomeWhite ? 70.0 : 45.0; I.bShadow = true; I.bCollide = true;
		I.CullM = Kind >= EOsdsVenueMesh::HaulerWhite ? 1200.0 : Kind >= EOsdsVenueMesh::MotorhomeWhite ? 900.0 : 600.0;
		return I;
	}

	void Build(EOsdsVenueMesh Kind, int32 Lod, FOsdsMeshData& Out)
	{
		Out = FOsdsMeshData();
		if (Kind <= EOsdsVenueMesh::SeatsFullC) SeatBlock(Kind, Lod, Out);
		else if (Kind <= EOsdsVenueMesh::LowFence || Kind == EOsdsVenueMesh::LowFencePosts) FencePanel(Kind, Lod, Out);
		else if (Kind == EOsdsVenueMesh::TyreWall) TyreWall(Lod, Out);
		else if (Kind <= EOsdsVenueMesh::PickupDark) ParkedCar(Kind, Lod, Out);
		else if (Kind <= EOsdsVenueMesh::TravelTrailer) Camper(Kind, Lod, Out);
		else if (Kind == EOsdsVenueMesh::Canopy) Tent(Out);
		else TeamHauler(Kind, Lod, Out);
	}
}
