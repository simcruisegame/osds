// Copyright OSDS contributors. All Rights Reserved.

#pragma once
#include "World/OsdsGrass.h"

namespace OsdsGrassSeeds
{
	constexpr double CellM = 8.0;
	inline uint32 Mix(uint32 H)
	{
		H ^= H >> 16; H *= 0x7feb352dU; H ^= H >> 15; H *= 0x846ca68bU; H ^= H >> 16;
		return H;
	}
	inline float Unit(uint32 H) { return static_cast<float>(Mix(H) >> 8) / 16777216.f; }

	inline uint32 Seed(const FIntVector4& K)
	{
		return Mix(uint32(K.X) * 73856093u ^ uint32(K.Y) * 19349663u ^ uint32(K.Z) * 83492791u ^ uint32(K.W) * 2654435761u);
	}

	inline FVector2d Position(FVector2d Corner, uint32 H)
	{
		return Corner + FVector2d(Unit(H), Unit(H ^ 0x51ED270Bu)) * CellM;
	}

	inline bool Grows(FColor M, FVector2d W, uint32 H)
	{
		using namespace OsdsGrass;
		if (!M.R || !M.G) return false;
		const float Keep = Spec(static_cast<EKind>(M.R)).TuftsPerM2 / Spec(EKind::Lawn).TuftsPerM2 * PatchShare(M.G / 255.f, W);
		return Unit(H ^ 0x2545F491u) < Keep;
	}

	// The first 32 ranks cover the distant ring even at twice the normal density.
	// Four bytes per cell. Terrain height and road clearance still use the installed tile.
	inline uint32 Bake(const FIntVector4& K, double Side, TConstArrayView<FColor> Map)
	{
		constexpr int32 N = OsdsGrass::MapSize;
		const uint32 First = Seed(K);
		const FVector2d Corner(K.Z * CellM, K.W * CellM);
		uint32 Bits = 0;
		for (uint32 I = 0; I < 32; ++I)
		{
			const uint32 H = First + I * 0x9E3779B9u;
			const FVector2d P = Position(Corner, H);
			if (P.X >= Side || P.Y >= Side) continue;
			const int32 X = FMath::Min(N - 1, FMath::FloorToInt(P.X / Side * N));
			const int32 Y = FMath::Min(N - 1, FMath::FloorToInt(P.Y / Side * N));
			if (Grows(Map[Y * N + X], FVector2d(K.X * Side, K.Y * Side) + P, H)) Bits |= 1u << I;
		}
		return Bits;
	}
}
