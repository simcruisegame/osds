// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsWallDepth.h"

namespace OsdsWallDepth
{
	void ShopDoors(double LenM, int32 SeedBin, TArray<FVector2d>& Out)
	{
		Out.Reset();
		if (LenM <= 3.6) return;
		const int32 Bays = FMath::Max(1, FMath::FloorToInt(LenM / ShopBayM + 0.5));
		const double BayM = LenM / Bays;
		for (int32 Bay = 0; Bay < Bays; ++Bay)
		{
			if (Bays > 1 && ((Bay + SeedBin) & 1) != 0) continue;
			const double S = (Bay + 0.5) * BayM;
			Out.Add(FVector2d(S - 0.5 * ShopDoorM, S + 0.5 * ShopDoorM));
		}
	}

	FLinearColor RealPaint(const FLinearColor& Mapped)
	{
		const FLinearColor S = FLinearColor(Mapped.ToFColorSRGB().ReinterpretAsLinear()).LinearRGBToHSV(); // the sRGB numbers as they stand
		float Hue = S.R, Strength = S.G, Value = S.B;
		if (Strength < 0.02f) return Mapped;
		// The strongest exterior colours by hue, in sRGB (estimates, round the paints and bricks of OsdsWallMix):
		// brick 0.62, ochre 0.45, greens 0.38, blues 0.45, plum and pink 0.34.
		static const float Limits[][2] = { { 0.f, 0.60f }, { 22.f, 0.62f }, { 42.f, 0.45f }, { 60.f, 0.34f }, { 100.f, 0.34f }, { 150.f, 0.40f },
			{ 210.f, 0.46f }, { 250.f, 0.36f }, { 300.f, 0.30f }, { 340.f, 0.34f }, { 360.f, 0.60f } };
		// Yellow paint leans to ochre: 47 degrees or less, except the green side of 75.
		float NewHue = Hue;
		if (Hue > 47.f && Hue < 75.f) NewHue = 47.f;
		float Limit = Limits[0][1];
		for (int32 i = 0; i + 1 < static_cast<int32>(UE_ARRAY_COUNT(Limits)); ++i)
		{
			if (NewHue <= Limits[i + 1][0])
			{
				Limit = FMath::Lerp(Limits[i][1], Limits[i + 1][1], (NewHue - Limits[i][0]) / (Limits[i + 1][0] - Limits[i][0]));
				break;
			}
		}
		if (Strength <= Limit && NewHue == Hue) return Mapped;
		if (Strength > Limit)
		{
			// A colour far past the limit is a pure screen colour. Such pigments are darker too, reds, greens and blues more than
			// ochres (a barn red is about 8E3A34, not a pink; estimates).
			const float Darkest = FMath::Lerp(0.62f, 0.82f, FMath::Clamp(1.f - FMath::Abs(NewHue - 47.f) / 25.f, 0.f, 1.f));
			Value *= FMath::Lerp(1.f, Darkest, FMath::Clamp((Strength - Limit) / 0.4f, 0.f, 1.f));
			Strength = Limit;
		}
		const FLinearColor Rgb = FLinearColor(NewHue, Strength, Value, 1.f).HSVToLinearRGB();
		FLinearColor Out = FLinearColor::FromSRGBColor(Rgb.QuantizeRound());
		Out.A = Mapped.A;
		return Out;
	}

	int32 RowsUnderGround(double GroundM, double GradeM, double StoreyM)
	{
		const double Over = GradeM + 0.2 - (GroundM + 0.95);
		return Over <= 0.0 ? 0 : 1 + FMath::FloorToInt(Over / FMath::Max(StoreyM, 1.0));
	}
}
