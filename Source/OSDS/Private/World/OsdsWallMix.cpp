// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsWallMix.h"

#include "HAL/IConsoleManager.h"
#include "World/OsdsTileBuilder.h"

namespace
{
#include "World/OsdsWallMixData.inl"

	TAutoConsoleVariable<int32> CVarWallMix(TEXT("osds.World.WallMix"), 1,
		TEXT("1: wall materials by state, age and use from the US energy surveys, with more varied paint; 0: the 4.2 regional rules. Tiles built after the change."));

	uint32 Mix(uint32 A, uint32 B) { return HashCombine(A * 2654435761u, B + 0x9E3779B9u); }
	float Unit(uint32 H) { return static_cast<float>((H >> 8) & 0xFFFFFF) / 16777216.f; }

	const FHomeRow& RowOf(const FString& Area)
	{
		for (const FHomeRow& R : HomeRows)
		{
			if (Area == R.State) return R;
		}
		for (const FHomeRow& R : HomeRows)
		{
			if (FCString::Strcmp(R.State, TEXT("OH")) == 0) return R; // nearest to the country's own mix (estimate)
		}
		return HomeRows[0];
	}

	/** 0, 1, 2 oldest to newest, 3 not known. Homes split at 1950 and 1980, other buildings at 1960 and 1980. */
	int32 AgeOf(const OsdsWallMix::FBuilding& B, bool bHome)
	{
		if (B.YearBuilt > 1600) return B.YearBuilt < (bHome ? 1950 : 1960) ? 0 : (B.YearBuilt < 1980 ? 1 : 2);
		return B.bBefore1945 ? 0 : (B.bAfter1975 ? 2 : 3);
	}

	using FPaints = TArray<FColor>;
	FPaints Of(std::initializer_list<const TCHAR*> Hex)
	{
		FPaints Out;
		for (const TCHAR* H : Hex) Out.Add(FColor::FromHex(H));
		return Out;
	}

	/** The paints of a wall. Every list is an (estimate), drawn up from common US exterior colours; a colour listed twice is twice as common. */
	const FPaints& PaintsFor(const FString& Area, bool bArid, int32 Material, bool bWood, int32 Age)
	{
		namespace M = OsdsWallMaterial;
		static const FPaints CoastWoodOld = Of({ TEXT("F3EFE6"), TEXT("F3EFE6"), TEXT("E9DFC8"), TEXT("EAD9A0"), TEXT("D9B9A0"), TEXT("D8A79A"), TEXT("A9BFC9"), TEXT("7F9BB0"),
			TEXT("9FB3A0"), TEXT("6E8573"), TEXT("C08A5C"), TEXT("8C5B4A"), TEXT("B9B4AA"), TEXT("7D7F80"), TEXT("4D535A"), TEXT("3F4E60"), TEXT("DCE0DC"), TEXT("C9CBC7") });
		static const FPaints Wood = Of({ TEXT("F1EEE6"), TEXT("F1EEE6"), TEXT("ECE9E1"), TEXT("C9CBC7"), TEXT("9DA3A4"), TEXT("A8BBC7"), TEXT("6F8293"), TEXT("4F6475"), TEXT("A8B29A"),
			TEXT("7F8C74"), TEXT("5E6B57"), TEXT("D9CDB4"), TEXT("C2B08E"), TEXT("A8927A"), TEXT("E4D397"), TEXT("8A4A3F"), TEXT("6B5545"), TEXT("53575A") });
		static const FPaints Vinyl = Of({ TEXT("ECE9E1"), TEXT("ECE9E1"), TEXT("F1EEE6"), TEXT("DDD8CB"), TEXT("C9CBC7"), TEXT("B8BDBF"), TEXT("C8BCA0"), TEXT("D9CDB4"), TEXT("A8B29A"),
			TEXT("A8BBC7"), TEXT("8D9BA6"), TEXT("E0D6B8"), TEXT("7C8386"), TEXT("B0A48C") });
		static const FPaints CoastStucco = Of({ TEXT("F0EADD"), TEXT("F0EADD"), TEXT("E8DCC0"), TEXT("E9D49A"), TEXT("E6C3AE"), TEXT("DDB1A5"), TEXT("C9D6C9"), TEXT("BDCBD2"), TEXT("C7C4BC"),
			TEXT("A9A69E"), TEXT("D8C4A0"), TEXT("B98F6E"), TEXT("8F9A8C"), TEXT("8B8F92"), TEXT("DCD8CF"), TEXT("93A7B3") });
		static const FPaints Stucco = Of({ TEXT("F2EEE6"), TEXT("EFE6D6"), TEXT("E6D8BE"), TEXT("D9CBB0"), TEXT("CDBFA5"), TEXT("D8B892"), TEXT("C79F7A"), TEXT("E9C9A8"), TEXT("C9C4B8"),
			TEXT("B8B2A6"), TEXT("D9B7A0"), TEXT("ECD9A8"), TEXT("A79A86"), TEXT("DAD9D2") });
		static const FPaints DesertStucco = Of({ TEXT("D6B48E"), TEXT("C9A27A"), TEXT("BF9370"), TEXT("E0C49E"), TEXT("B78964"), TEXT("D9BE9C"), TEXT("E8DCC6"), TEXT("CDBBA0"), TEXT("A9805F"),
			TEXT("B9A793"), TEXT("EFE7D8"), TEXT("C8B7A6") });
		static const FPaints WarmCoastStucco = Of({ TEXT("F2EEE4"), TEXT("F2EEE4"), TEXT("EDE3CC"), TEXT("E6D6B8"), TEXT("F0CFA8"), TEXT("F2DFA0"), TEXT("E3B59B"), TEXT("C9D6CF"), TEXT("BFDAD8"),
			TEXT("D8D4CA"), TEXT("F0D3CB"), TEXT("B9CBD8"), TEXT("D6BE98") });
		static const FPaints Brick = Of({ TEXT("8B4838"), TEXT("8B4838"), TEXT("76503F"), TEXT("9F5A42"), TEXT("A0533C"), TEXT("7A3F33"), TEXT("6E4A3C"), TEXT("B07A58"), TEXT("C4A27C"),
			TEXT("5C463D"), TEXT("94604A"), TEXT("A98C6A"), TEXT("E4DFD4") }); // the last is painted brick
		static const FPaints Block = Of({ TEXT("B4B0A6"), TEXT("C9C4B6"), TEXT("D9D3C3"), TEXT("A9A59C"), TEXT("E2DCCB"), TEXT("C6B28D"), TEXT("ECE7DA"), TEXT("9BA3A3"), TEXT("B7A48A") });
		static const FPaints Stone = Of({ TEXT("D8CFB8"), TEXT("C2B49A"), TEXT("A89F8F"), TEXT("B9AB8D"), TEXT("8F877A"), TEXT("9C8C7C") });
		static const FPaints Concrete = Of({ TEXT("C4C1B8"), TEXT("B0ADA5"), TEXT("9E9B93"), TEXT("D2CDC0"), TEXT("DAD6CB"), TEXT("B7AC9B") });
		static const FPaints Metal = Of({ TEXT("E6E6E0"), TEXT("E6E6E0"), TEXT("B9BDBD"), TEXT("C7B9A0"), TEXT("D8CFB9"), TEXT("7D8A94"), TEXT("6F7F6A"), TEXT("8F3F30"), TEXT("5F6F80") });
		const bool bCoast = Area == TEXT("C1");
		switch (Material)
		{
		case M::Brick: return Brick;
		case M::Siding: return !bWood ? Vinyl : (bCoast && Age != 2 ? CoastWoodOld : Wood);
		case M::Block: return Block;
		case M::Stone: return Stone;
		case M::Concrete: return Concrete;
		case M::Metal: return Metal;
		default:
			if (bCoast) return CoastStucco;
			if (bArid || Area == TEXT("AZ") || Area == TEXT("NM")) return DesertStucco;
			if (Area == TEXT("FL") || Area == TEXT("HI")) return WarmCoastStucco;
			return Stucco;
		}
	}

	/** -1 cool to 1 warm. */
	float Warmth(const FLinearColor& C) { return FMath::Clamp((C.R - C.B) / FMath::Max(C.R + C.B, 0.02f) * 2.f, -1.f, 1.f); }
}

namespace OsdsWallMix
{
	bool bEnabled = true;

	bool IsOn() { return bEnabled && CVarWallMix.GetValueOnAnyThread() != 0; }

	FString AreaAt(double LatDeg, double LonDeg)
	{
		if (LonDeg < -154.0 && LatDeg < 23.0) return TEXT("HI");
		if (LatDeg > 51.0) return TEXT("AK");
		const int32 Row = FMath::Clamp(FMath::FloorToInt((LatDeg - GridLat0) / GridStep), 0, static_cast<int32>(UE_ARRAY_COUNT(GridRows)) - 1);
		int32 Col = FMath::Clamp(FMath::FloorToInt((LonDeg - GridLon0) / GridStep), 0, GridCols - 1);
		FString Area = TEXT("OH");
		for (const ANSICHAR* C = GridRows[Row]; C[0] && C[1];)
		{
			const ANSICHAR Name[3] = { C[0], C[1], 0 };
			int32 Run = 0;
			for (C += 2; *C >= '0' && *C <= '9'; ++C) Run = Run * 10 + (*C - '0');
			if (Col < Run) { Area = ANSI_TO_TCHAR(Name); break; }
			Col -= Run;
		}
		if (Area != TEXT("CA")) return Area;
		// The marine counties (IECC climate zones 3C and 4C, as the survey splits them), as a line down the Coast Ranges:
		// its longitude at a few latitudes (estimate, within about 20 km of the county lines).
		static const double Line[][2] = { { 34.2, -118.8 }, { 35.0, -119.9 }, { 36.0, -120.8 }, { 37.0, -121.3 }, { 37.6, -121.5 }, { 38.3, -122.1 }, { 39.0, -122.8 }, { 42.0, -123.5 } };
		if (LatDeg < Line[0][0]) return TEXT("C2");
		double East = Line[UE_ARRAY_COUNT(Line) - 1][1];
		for (int32 i = 0; i + 1 < static_cast<int32>(UE_ARRAY_COUNT(Line)); ++i)
		{
			if (LatDeg <= Line[i + 1][0]) { East = FMath::GetMappedRangeValueClamped(FVector2d(Line[i][0], Line[i + 1][0]), FVector2d(Line[i][1], Line[i + 1][1]), LatDeg); break; }
		}
		return LonDeg < East ? TEXT("C1") : TEXT("C2");
	}

	FShares SharesFor(const FPlace& Place, const FBuilding& B)
	{
		namespace M = OsdsWallMaterial;
		FShares Out;
		const FString Area = AreaAt(Place.LatDeg, Place.LonDeg);
		const FHomeRow& Row = RowOf(Area);
		const bool bHome = B.Use == EUse::House || B.Use == EUse::Flats || B.Use == EUse::Mobile;
		const int32 Age = AgeOf(B, bHome);
		const bool bHot = Area == TEXT("FL") || Area == TEXT("AZ") || Area == TEXT("NM") || Area == TEXT("NV") || Area == TEXT("HI") || Area == TEXT("C1") || Area == TEXT("C2") || Area == TEXT("TX");
		float* P = Out.P;
		if (bHome && B.HeightM < 22.0)
		{
			const uint8* R = B.Use == EUse::Mobile ? MobileRow : (B.Use == EUse::House ? Row.House[Age] : Row.Flats[Age]);
			P[M::Brick] = R[0];
			P[M::Siding] = R[1] + R[2];
			Out.WoodOfSiding = P[M::Siding] > 0.f ? R[1] / P[M::Siding] : 0.5f;
			P[M::Render] = R[3];
			P[M::Stone] = R[4];
			// People answer "concrete block" for the block under a stucco coat, which is how the hot states finish it (share: estimate).
			P[M::Render] += (bHot ? 0.7f : 0.2f) * R[5];
			P[M::Block] += (bHot ? 0.3f : 0.8f) * R[5];
		}
		else
		{
			const int32 U = B.Use == EUse::Office ? 0 : (B.Use == EUse::Shop ? 1 : (B.Use == EUse::Warehouse ? 2 : (B.Use == EUse::Lodging ? 3 : 4)));
			const uint8* R = B.HeightM >= 20.0 ? TallRows[Age] : WorkRows[Row.Division - 1][U][Age];
			// The survey counts brick, stone and stucco as one: they are split as the state's apartment houses of that age are.
			const uint8* F = Row.Flats[Age];
			const float Sum = FMath::Max(1.f, static_cast<float>(F[0] + F[3] + F[4]));
			// Big blocks before 1960 were faced in stone more than flats were (estimate).
			const float StoneMore = B.HeightM >= 20.0 && Age == 0 ? 0.2f : 0.f;
			P[M::Brick] = R[0] * F[0] / Sum * (1.f - StoneMore);
			P[M::Render] = R[0] * F[3] / Sum * (1.f - StoneMore);
			P[M::Stone] = R[0] * (F[4] / Sum * (1.f - StoneMore) + StoneMore);
			P[M::Concrete] = R[1] + 0.35f * R[2] + R[5]; // a wall of glass stands in a concrete or stone frame here
			P[M::Block] = 0.65f * R[2];
			P[M::Siding] = R[3];
			P[M::Metal] = R[4];
			Out.WoodOfSiding = Age == 0 ? 0.6f : 0.35f; // estimate
		}
		// The inventory's construction class (modelled per census block) moves the shares, it does not set them (estimates).
		auto Scale = [P](std::initializer_list<float> K) { int32 i = 0; for (float F : K) P[i++] *= F; };
		if (B.Use != EUse::Mobile && !B.Construction.IsEmpty())
		{
			//                                        Render Brick Siding Block Stone Concrete Metal
			if (B.Construction == TEXT("wood")) Scale({ 1.f, 0.8f, 1.f, 0.05f, 0.8f, 0.1f, 0.3f });
			else if (B.Construction == TEXT("masonry")) Scale({ bHot ? 1.f : 0.5f, 1.f, 0.03f, 1.5f, 1.5f, 0.5f, 0.05f });
			else if (B.Construction == TEXT("concrete")) Scale({ 1.f, 0.5f, 0.03f, 2.f, 1.f, 4.f, 0.1f });
			else if (B.Construction == TEXT("steel")) Scale({ 0.7f, 0.7f, 0.4f, 0.6f, 0.7f, 1.2f, 2.5f });
		}
		// Clay tile and stucco go together: a tile roof in the photograph makes stucco likelier (estimate).
		if (B.bTileRoofSeen) { P[M::Render] *= 2.5f; P[M::Siding] *= 0.4f; }
		if (B.HeightM > 14.0) P[M::Siding] *= 0.3f; // combustible cladding is limited on tall buildings
		float Sum = 0.f;
		for (int32 i = 0; i < 7; ++i) Sum += P[i];
		if (Sum <= 0.f) { P[M::Render] = 1.f; return Out; }
		for (int32 i = 0; i < 7; ++i) P[i] /= Sum;
		return Out;
	}

	float PaintDistance(const FLinearColor& A, const FLinearColor& B)
	{
		const FColor X = A.ToFColorSRGB(), Y = B.ToFColorSRGB();
		return FVector3f(float(X.R) - float(Y.R), float(X.G) - float(Y.G), float(X.B) - float(Y.B)).Size() / 255.f;
	}

	FLinearColor ColourFor(const FPlace& Place, const FBuilding& B, int32 Material, bool bWood, uint32 Hash, const FLinearColor* Roof, TConstArrayView<FLinearColor> Near)
	{
		const bool bHome = B.Use == EUse::House || B.Use == EUse::Flats || B.Use == EUse::Mobile;
		const FPaints& Paints = PaintsFor(AreaAt(Place.LatDeg, Place.LonDeg), Place.bArid, Material, bWood, AgeOf(B, bHome));
		const bool bPainted = Material == OsdsWallMaterial::Render || Material == OsdsWallMaterial::Siding;
		FLinearColor Best = FLinearColor::White;
		float BestScore = -1.f;
		constexpr int32 Tries = 5;
		for (int32 k = 0; k < Tries; ++k)
		{
			const uint32 H = Mix(Hash, 300u + k);
			FLinearColor C = FLinearColor::FromSRGBColor(Paints[H % static_cast<uint32>(Paints.Num())]);
			// No two tins match: a little lighter or darker, warmer or cooler (estimate).
			const float Tone = FMath::Lerp(bPainted ? 0.88f : 0.80f, bPainted ? 1.08f : 1.20f, Unit(Mix(H, 1)));
			const float Hue = FMath::Lerp(-0.04f, 0.04f, Unit(Mix(H, 2)));
			C = FLinearColor(C.R * Tone * (1.f + Hue), C.G * Tone, C.B * Tone * (1.f - Hue), 1.f);
			// The first draw that differs enough from the walls close by is taken; else the one that differs most.
			float Gap = 1.f;
			for (const FLinearColor& N : Near) Gap = FMath::Min(Gap, PaintDistance(C, N));
			float Score = FMath::Min(Gap, 0.16f) / 0.16f;
			// A warm roof leans to warm paint, a grey one to cool (a nudge, estimate).
			if (Roof && bPainted) Score -= 0.25f * FMath::Abs(Warmth(*Roof) - Warmth(C)) * 0.5f;
			Score -= 0.02f * k;
			if (Score > BestScore || k == 0) { Best = C; BestScore = Score; }
			if (Gap >= 0.16f && !Roof) break;
		}
		return Best;
	}

	bool IsBrickColour(const FLinearColor& Colour)
	{
		// In sRGB steps of 1/255; the limits are estimates, drawn round the brick palettes above and in the place graph.
		const FColor C = Colour.ToFColorSRGB();
		const int32 R = C.R, G = C.G, B = C.B, Chroma = R - FMath::Min(G, B);
		if (G > R + 8 || B > R + 8) return false;                       // green or blue; a neutral grey passes
		if (Chroma > 20 && B > G + 2) return false;                     // pink, lilac
		if (R > 222) return Chroma <= 45;                               // as light as this only white and cream paint is
		return Chroma <= 60 || G - B <= 0.72f * Chroma;                 // yellow
	}

	bool IsClimateGuess(FName Palette)
	{
		static const TSet<FName> Guesses = { TEXT("palette:california_stucco"), TEXT("palette:desert_earth"), TEXT("palette:southern_mix"),
			TEXT("palette:tropical_stucco"), TEXT("palette:painted_wood") };
		return Guesses.Contains(Palette);
	}
}
