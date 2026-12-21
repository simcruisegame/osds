// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsGrass.h"
#include "OsdsGrassSeeds.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsScan.h"
#include "World/OsdsCellContext.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsGeo.h"
#include "OsdsTrackVenue.h"
#include "Knowledge/OsdsClimate.h"
#include "Presentation/OsdsCarAssets.h"
#include "Presentation/OsdsCarModelRig.h"
#include "Engine/StaticMesh.h"
#include "UObject/StrongObjectPtr.h"

namespace OsdsGrass
{
	const FKindSpec& Spec(EKind Kind)
	{
		// Heights: mown lawn 5-10 cm (US lawn-care mowing heights, 2-4 in); tall fescue 0.6-1.2 m in flower (USDA NRCS
		// plant guide, Schedonorus arundinaceus), less on grazed or mown verges, so 0.35-0.9 m for a field; bunchgrasses of
		// western rangeland (bluebunch wheatgrass, blue grama) 0.15-0.6 m (USDA NRCS plant guides). Tufts a square
		// metre, radii and colours are look-development estimates: a green canopy reflects 0.04-0.10 in the visible and
		// cured grass 0.25-0.35 (USGS Spectral Library, estimate for the split per channel).
		// The final 10% fades out beyond one eighth of a mile (201.168 m).
		static const FKindSpec Specs[static_cast<int32>(EKind::Count)] = {
			{},
			{ 0.05f, 0.11f, 14.0f, 228.f, FLinearColor(0.050f, 0.095f, 0.028f), FLinearColor(0.20f, 0.17f, 0.10f) },
			{ 0.30f, 0.85f, 5.5f, 228.f, FLinearColor(0.060f, 0.100f, 0.032f), FLinearColor(0.34f, 0.27f, 0.15f) },
			{ 0.25f, 0.70f, 5.5f, 228.f, FLinearColor(0.20f, 0.17f, 0.09f), FLinearColor(0.36f, 0.29f, 0.16f) },
			{ 0.15f, 0.50f, 1.6f, 228.f, FLinearColor(0.10f, 0.12f, 0.06f), FLinearColor(0.26f, 0.22f, 0.14f) },
		};
		const int32 I = FMath::Clamp(static_cast<int32>(Kind), 0, static_cast<int32>(EKind::Count) - 1);
		return Specs[I];
	}

	EKind Classify(const FCellIn& In, float& OutCover)
	{
		using EC = OsdsScan::EClass;
		float Cover = FMath::Clamp(In.Veg, 0.f, 1.f) * (1.f - FMath::Clamp(In.Water, 0.f, 1.f)) * (1.f - FMath::Clamp(In.Paved, 0.f, 1.f))
			* (1.f - 0.8f * FMath::Clamp(In.Sand, 0.f, 1.f));
		OutCover = 0.f;
		// The scan, when it read this cell from the photograph, knows more than the land cover.
		switch (static_cast<EC>(In.ScanClass))
		{
		case EC::Asphalt: case EC::Concrete: case EC::Paving: case EC::Parking: case EC::Kerb: case EC::Rail: case EC::RoadMarking:
		case EC::Roof: case EC::Water: case EC::SnowIce: case EC::Rock: case EC::Sand: case EC::Gravel: case EC::ShoulderGravel:
		case EC::Crop: case EC::ForestBroadleaf: case EC::ForestConifer:
			return EKind::None;
		case EC::Scree: case EC::BareSoil: case EC::DirtTrack:
			Cover *= 0.25f; break; // a few clumps on bare ground
		case EC::Shrub: Cover = FMath::Max(Cover, 0.5f); break;
		case EC::GrassShort: case EC::GrassTall: case EC::DryGrass: case EC::Wetland: Cover = FMath::Max(Cover, 0.7f); break;
		default: break;
		}
		if (Cover < 0.08f || In.Slope > 1.0f) return EKind::None; // past 45 degrees: rock and scree
		EKind Kind = EKind::Field;
		if (In.bBuiltUp) Kind = EKind::Lawn;                              // yards and town lots are mown (irrigated in the desert too)
		else if (In.bArid || In.Slope > 0.6f || static_cast<EC>(In.ScanClass) == EC::Shrub
			|| static_cast<EC>(In.ScanClass) == EC::Scree || static_cast<EC>(In.ScanClass) == EC::BareSoil)
		{
			Kind = EKind::Bunch;                                              // steppe, ridges and steep slopes: clumps and dirt
			if (In.Slope > 0.6f) Cover *= 0.6f;
		}
		else if (static_cast<EC>(In.ScanClass) == EC::DryGrass || In.GrassDry > 0.55f) Kind = EKind::Cured;
		if (Kind == EKind::Lawn && static_cast<EC>(In.ScanClass) == EC::GrassTall) Kind = EKind::Field; // an unmown lot
		OutCover = FMath::Clamp(Cover, 0.f, 1.f);
		return Kind;
	}

	float WildCover(const FLinearColor* Photo, float Bare, float WildShare)
	{
		Bare = FMath::Clamp(Bare, 0.f, 1.f);
		// No photograph yet (a first visit fetches it after the build): the climate's share, thinner (estimate).
		if (!Photo) return Bare * WildShare * 0.6f;
		const float Mx = FMath::Max3(Photo->R, Photo->G, Photo->B), Mn = FMath::Min3(Photo->R, Photo->G, Photo->B);
		if (Photo->B > FMath::Max(Photo->R, Photo->G)) return 0.f;
		const float Sat = (Mx - Mn) / FMath::Max(Mx, 1e-4f);
		const float SeenGreen = FMath::Clamp((Photo->G - FMath::Max(Photo->R, Photo->B)) * 40.f, 0.f, 1.f);
		float Cover = Bare * FMath::Max(WildShare, SeenGreen) * FMath::Clamp((Sat - 0.05f) * 8.f, 0.f, 1.f);
		// Under a closed canopy the photograph is dark crowns and the floor is litter: a few blades only (estimate;
		// the shader's forest rule uses the same 0.04-0.075 luminance).
		const float L = 0.2126f * Photo->R + 0.7152f * Photo->G + 0.0722f * Photo->B;
		return Cover * FMath::Lerp(0.3f, 1.f, FMath::Clamp((L - 0.02f) / 0.03f, 0.f, 1.f));
	}

	float PatchShare(float Cover, const FVector2d& WorldM)
	{
		Cover = FMath::Clamp(Cover, 0.f, 1.f);
		if (Cover <= 0.f) return 0.f;
		auto Cell = [](int64 X, int64 Y, uint32 Salt)
		{
			uint32 H = static_cast<uint32>(X) * 73856093u ^ static_cast<uint32>(Y) * 19349663u ^ Salt;
			H ^= H >> 16; H *= 0x7feb352dU; H ^= H >> 15; H *= 0x846ca68bU; H ^= H >> 16;
			return static_cast<float>(H >> 8) / 16777216.f;
		};
		auto Noise = [&Cell](const FVector2d& P, double Wave, uint32 Salt)
		{
			const FVector2d Q = P / Wave;
			const int64 X = FMath::FloorToInt64(Q.X), Y = FMath::FloorToInt64(Q.Y);
			const float Fx = FMath::SmoothStep(0.f, 1.f, static_cast<float>(Q.X - X)), Fy = FMath::SmoothStep(0.f, 1.f, static_cast<float>(Q.Y - Y));
			return FMath::Lerp(FMath::Lerp(Cell(X, Y, Salt), Cell(X + 1, Y, Salt), Fx), FMath::Lerp(Cell(X, Y + 1, Salt), Cell(X + 1, Y + 1, Salt), Fx), Fy);
		};
		// Patches a few metres across with ragged edges (sizes are estimates from photographs of verges and dry lots).
		float N = 0.45f * Noise(WorldM, 3.7, 11u) + 0.35f * Noise(WorldM, 1.3, 23u) + 0.2f * Noise(WorldM, 0.45, 37u);
		// The sum crowds round the middle (standard deviation 0.13, measured over 280 m): spread it evenly over 0-1,
		// so the share of ground that grows is the cover asked for.
		N = 1.f / (1.f + FMath::Exp(-1.7f * (N - 0.5f) / 0.13f));
		const float Edge = 0.06f, At = FMath::Lerp(1.f + Edge, -Edge, Cover);
		return FMath::SmoothStep(At - Edge, At + Edge, N);
	}

	FLinearColor ToneToGround(const FLinearColor& Kind, const FLinearColor& Photo)
	{
		auto Lum = [](const FLinearColor& C) { return FMath::Max(0.2126f * C.R + 0.7152f * C.G + 0.0722f * C.B, 1e-4f); };
		const float Lk = Lum(Kind), Lp = Lum(Photo);
		// The ground shader's own darkening of the photograph to street level (OsdsWorldResources GroundCode), then
		// the range grass can have: green 0.045 up, cured 0.26 (USGS Spectral Library; estimate).
		const float Street = FMath::Clamp(Lp < 0.16f ? Lp : 0.16f + (Lp - 0.16f) * 0.4f, 0.045f, 0.26f);
		const FLinearColor Hue = FMath::Lerp(Kind / Lk, Photo / Lp, 0.55f);
		FLinearColor Out = Hue * (FMath::Lerp(Lk, Street, 0.65f) / Lum(Hue));
		Out.A = 1.f;
		return Out;
	}

	void MarkRoadPads(TArray<FColor>& Map, double CellM, double MarginM, const TArray<FOsdsRoadPad>& Pads)
	{
		if (Map.Num() != MapSize * MapSize || CellM <= 0.0) return;
		for (const FOsdsRoadPad& Pad : Pads)
		{
			double Reach = 0.0;
			for (const double R : Pad.Radii) Reach = FMath::Max(Reach, R);
			Reach += MarginM + CellM;
			const int32 X0 = FMath::Max(0, FMath::FloorToInt((Pad.Centre.X - Reach) / CellM)), X1 = FMath::Min(MapSize - 1, FMath::FloorToInt((Pad.Centre.X + Reach) / CellM));
			const int32 Y0 = FMath::Max(0, FMath::FloorToInt((Pad.Centre.Y - Reach) / CellM)), Y1 = FMath::Min(MapSize - 1, FMath::FloorToInt((Pad.Centre.Y + Reach) / CellM));
			for (int32 y = Y0; y <= Y1; ++y)
			{
				for (int32 x = X0; x <= X1; ++x)
				{
					const FVector2d P((x + 0.5) * CellM, (y + 0.5) * CellM);
					if (!Pad.Contains(P, MarginM + CellM)) continue;
					FColor& M = Map[y * MapSize + x];
					if (Pad.Contains(P, -CellM)) M.G = 0; // well inside: nothing grows
					if (M.B == 0) M.B = 255;
				}
			}
		}
	}

	namespace
	{
		constexpr int32 MownG = 64;

		/** Grass grows there without watering, summers too (not the B climates, nor the dry-summer Cs of California). */
		bool GreenSummers(const FOsdsTileBuild& B)
		{
			const TCHAR* Code = B.Context.IsValid() ? OsdsClimate::KoppenCode(B.Context->Koppen) : nullptr;
			return Code && Code[0] != TEXT('B') && !(Code[0] == TEXT('C') && Code[1] == TEXT('s'));
		}

		/**
		 * A race track's grounds are mown: its verges everywhere, its infield too where summers are green (90 m and 15 m
		 * from the track's middle, estimates from Daytona's and Laguna Seca's aerials). MownG^2 cells, or empty off a track.
		 */
		TArray<uint8> TrackGrounds(const FOsdsTileBuild& B, double TileSizeM)
		{
			TArray<uint8> Mown;
			const double MownCell = TileSizeM / MownG, Reach = GreenSummers(B) ? 90.0 : 15.0;
			const int32 Rc = FMath::CeilToInt(Reach / MownCell);
			for (const FOsdsRibbon& Rb : B.Roads.Ribbons)
			{
				if (!Rb.bTrack) continue;
				if (Mown.Num() == 0) Mown.SetNumZeroed(MownG * MownG);
				FVector2d Last(1e9, 1e9);
				for (const FOsdsRibbonStation& St : Rb.St)
				{
					if ((St.C - Last).SizeSquared() < MownCell * MownCell) continue;
					Last = St.C;
					const int32 Cx = FMath::FloorToInt(St.C.X / MownCell), Cy = FMath::FloorToInt(St.C.Y / MownCell);
					for (int32 y = FMath::Max(Cy - Rc, 0); y <= FMath::Min(Cy + Rc, MownG - 1); ++y)
						for (int32 x = FMath::Max(Cx - Rc, 0); x <= FMath::Min(Cx + Rc, MownG - 1); ++x)
							if ((FVector2d((x + 0.5) * MownCell, (y + 0.5) * MownCell) - St.C).SizeSquared() < Reach * Reach) Mown[y * MownG + x] = 1;
				}
			}
			// The whole infield of an oval and the mapped lawns, however far from the track (osds.Track.Ground).
			if (B.Venue.IsValid() && OsdsTrackVenue::GroundOn() && (B.Venue->bOval || B.Venue->Grass.Num() > 0))
			{
				if (Mown.Num() == 0) Mown.SetNumZeroed(MownG * MownG);
				for (int32 y = 0; y < MownG; ++y) for (int32 x = 0; x < MownG; ++x)
				{
					uint8& M = Mown[y * MownG + x];
					const FVector2d P((x + 0.5) * MownCell, (y + 0.5) * MownCell);
					if (!M && (B.Venue->InInfield(P) || B.Venue->OnLawn(P))) M = 1;
				}
			}
			return Mown;
		}
	}

	void TurfTrackGrounds(FOsdsTileBuild& B, double TileSizeM)
	{
		const int32 MS = OsdsGroundMask::Size;
		if (B.Mask.Num() != MS * MS || TileSizeM <= 1.0 || !GreenSummers(B)) return;
		const TArray<uint8> Mown = TrackGrounds(B, TileSizeM);
		if (Mown.Num() == 0) return;
		for (int32 y = 0; y < MS; ++y) for (int32 x = 0; x < MS; ++x)
		{
			if (!Mown[(y * MownG / MS) * MownG + x * MownG / MS]) continue;
			FColor& M = B.Mask[y * MS + x];
			const int32 Bare = 255 - M.R - M.B - M.A; // what is neither green, paved nor wet
			if (Bare <= 0) continue;
			M.R = static_cast<uint8>(FMath::Min(255, M.R + Bare * 9 / 10));
			M.G = static_cast<uint8>(M.G / 10);
		}
	}

	void BuildMap(const FOsdsTileData& Data, FOsdsTileBuild& B, double TileSizeM, const FOsdsAerialImage* Photo, const FOsdsAerialImage* Sharp)
	{
		if (Sharp && (Sharp->Width <= 0 || Sharp->Pixels.Num() != Sharp->Width * Sharp->Height)) Sharp = nullptr;
		const int32 N = MapSize;
		const int32 MS = OsdsGroundMask::Size;
		B.GrassMap.Reset();
		B.GrassSeeds.Reset();
		B.GrassTone.Reset();
		if (B.Mask.Num() != MS * MS || TileSizeM <= 1.0)
		{
			UE_LOG(LogTemp, Warning, TEXT("GRASS no map for a tile: ground mask %d of %d cells, tile %.0f m"), B.Mask.Num(), MS * MS, TileSizeM);
			return;
		}
		const double Cell = TileSizeM / N;
		// Built-up: any footprint within about 25 m (a coarse grid of 32 cells a side, ~17 m, and its neighbours).
		constexpr int32 G = 32;
		TArray<uint8> Built; Built.SetNumZeroed(G * G);
		for (const FOsdsBuildingRow& Row : Data.Buildings)
		{
			if (Row.Ring.Num() < 3) continue;
			FBox2d Box(ForceInit);
			for (const FVector2d& V : Row.Ring) Box += V;
			const int32 X0 = FMath::Clamp(FMath::FloorToInt(Box.Min.X * G) - 1, 0, G - 1), X1 = FMath::Clamp(FMath::FloorToInt(Box.Max.X * G) + 1, 0, G - 1);
			const int32 Y0 = FMath::Clamp(FMath::FloorToInt(Box.Min.Y * G) - 1, 0, G - 1), Y1 = FMath::Clamp(FMath::FloorToInt(Box.Max.Y * G) + 1, 0, G - 1);
			for (int32 y = Y0; y <= Y1; ++y) for (int32 x = X0; x <= X1; ++x) Built[y * G + x] = 1;
		}
		// The place's climate and season.
		bool bArid = false;
		float GrassDry = 0.f, WildShare = 0.f, WildCured = 0.f;
		if (Photo && (Photo->Width <= 0 || Photo->Height <= 0 || Photo->Pixels.Num() != Photo->Width * Photo->Height)) Photo = nullptr;
		const FIntPoint Z14 = OsdsGeo::AerialTileOf(Data.Id);
		const FVector2d CellUnit(Data.Id.X - Z14.X * 4, Data.Id.Y - Z14.Y * 4); // a zoom-14 photograph covers 4 x 4 tiles
		if (B.Context.IsValid())
		{
			WildShare = OsdsClimate::WildGrassShare(B.Context->Koppen, B.Context->Climate) * OsdsClimate::WildGrassBuiltFactor(Data.Buildings.Num(), TileSizeM);
			WildCured = OsdsClimate::WildCuredShare(B.Context->Koppen, B.Context->Climate, OsdsGeo::TileRowLatitudeDeg(Data.Id.Y), B.Context->Month);
			GrassDry = FMath::Max(B.Context->GrassDry, B.Context->Dormant);
			const TCHAR* Code = OsdsClimate::KoppenCode(B.Context->Koppen);
			bArid = Code && Code[0] == TEXT('B');
		}
		const bool bScan = B.Scan.IsValid() && B.Scan->Clas.Num() == OsdsScan::Stored * OsdsScan::Stored;
		const TArray<uint8> Mown = TrackGrounds(B, TileSizeM);
		B.GrassMap.SetNumZeroed(N * N);
		if (Photo) B.GrassTone.SetNumZeroed(N * N);
		const int32 Step = MS / N;
		for (int32 y = 0; y < N; ++y)
		{
			for (int32 x = 0; x < N; ++x)
			{
				float R = 0, Gs = 0, Bp = 0, A = 0;
				const bool bMown = Mown.Num() > 0 && Mown[(y * MownG / N) * MownG + x * MownG / N] != 0;
				for (int32 dy = 0; dy < Step; ++dy) for (int32 dx = 0; dx < Step; ++dx)
				{
					const FColor& M = B.Mask[(y * Step + dy) * MS + x * Step + dx];
					R += M.R; Gs += M.G > 200 && M.B > 200 ? 0 : M.G; Bp += M.B; A += M.A; // G with B: a paved lot, no sand
				}
				const float K = 1.f / (255.f * Step * Step);
				FCellIn In;
				In.Veg = R * K; In.Sand = Gs * K; In.Paved = Bp * K; In.Water = A * K;
				const FVector2d P((x + 0.5) * Cell, (y + 0.5) * Cell);
				FLinearColor Seen;
				if (Photo)
				{
					const int32 Px = FMath::Clamp(FMath::FloorToInt((P.X / TileSizeM + CellUnit.X) / 4.0 * Photo->Width), 0, Photo->Width - 1);
					const int32 Py = FMath::Clamp(FMath::FloorToInt((P.Y / TileSizeM + CellUnit.Y) / 4.0 * Photo->Height), 0, Photo->Height - 1);
					FColor Tone = Photo->Pixels[Py * Photo->Width + Px];
					if (Sharp)
					{
						// The sharp photograph's mean over the cell: a mown infield's green, not the 10 m pixel's.
						const int32 Sx0 = FMath::Clamp(FMath::FloorToInt(x * Sharp->Width / static_cast<double>(N)), 0, Sharp->Width - 1);
						const int32 Sy0 = FMath::Clamp(FMath::FloorToInt(y * Sharp->Height / static_cast<double>(N)), 0, Sharp->Height - 1);
						const int32 Sx1 = FMath::Clamp(FMath::CeilToInt((x + 1) * Sharp->Width / static_cast<double>(N)), Sx0 + 1, Sharp->Width);
						const int32 Sy1 = FMath::Clamp(FMath::CeilToInt((y + 1) * Sharp->Height / static_cast<double>(N)), Sy0 + 1, Sharp->Height);
						int32 Sr = 0, Sg = 0, Sb = 0, Sn = 0;
						for (int32 sy = Sy0; sy < Sy1; sy += 2) for (int32 sx = Sx0; sx < Sx1; sx += 2) { const FColor& C = Sharp->Pixels[sy * Sharp->Width + sx]; Sr += C.R; Sg += C.G; Sb += C.B; ++Sn; }
						if (Sn > 0) Tone = FColor(static_cast<uint8>(Sr / Sn), static_cast<uint8>(Sg / Sn), static_cast<uint8>(Sb / Sn));
					}
					Seen = FLinearColor::FromSRGBColor(Tone);
					Tone.A = 255;
					B.GrassTone[y * N + x] = Tone;
				}
				const float Wild = WildCover(Photo ? &Seen : nullptr, 1.f - In.Veg - In.Sand - In.Paved - In.Water, WildShare);
				const bool bWild = Wild > In.Veg;
				In.Veg += Wild;
				const double D = FMath::Max(Cell, 2.0);
				const double Hx = B.TerrainHeightAt(P + FVector2d(D, 0)) - B.TerrainHeightAt(P - FVector2d(D, 0));
				const double Hy = B.TerrainHeightAt(P + FVector2d(0, D)) - B.TerrainHeightAt(P - FVector2d(0, D));
				In.Slope = static_cast<float>(FMath::Sqrt(Hx * Hx + Hy * Hy) / (2.0 * D));
				if (bScan)
				{
					const int32 I = FMath::Clamp(x * OsdsScan::Cells / N, 0, OsdsScan::Cells - 1) + OsdsScan::Guard;
					const int32 J = FMath::Clamp(y * OsdsScan::Cells / N, 0, OsdsScan::Cells - 1) + OsdsScan::Guard;
					const FColor C = B.Scan->Clas[B.Scan->Index(I, J)];
					if (C.A > 90) In.ScanClass = C.R; // a sure enough read
				}
				const int32 Gx = x * G / N, Gy = y * G / N;
				for (int32 j = FMath::Max(Gy - 1, 0); j <= FMath::Min(Gy + 1, G - 1) && !In.bBuiltUp; ++j)
					for (int32 i = FMath::Max(Gx - 1, 0); i <= FMath::Min(Gx + 1, G - 1); ++i) if (Built[j * G + i]) { In.bBuiltUp = true; break; }
				if (bMown)
				{
					In.bBuiltUp = true;
					using EC = OsdsScan::EClass;
					const EC Read = static_cast<EC>(In.ScanClass);
					if (!bArid && (Read == EC::GrassTall || Read == EC::DryGrass || Read == EC::Shrub || Read == EC::BareSoil)) In.ScanClass = static_cast<uint8>(EC::GrassShort);
				}
				In.bArid = bArid;
				In.GrassDry = bWild ? FMath::Max(GrassDry, WildCured) : GrassDry; // wild grass cures before a lawn
				float Cover = 0.f;
				const EKind Kind = Classify(In, Cover);
				B.GrassMap[y * N + x] = FColor(static_cast<uint8>(Kind), static_cast<uint8>(FMath::RoundToInt(Cover * 255.f)), 0, 255);
			}
		}
		// Carriageways: no grass on them, and the cells along their edges are checked blade by blade (B 255).
		for (const FOsdsRibbon& Rb : B.Roads.Ribbons)
		{
			for (int32 k = 0; k + 1 < Rb.St.Num(); ++k)
			{
				const FOsdsRibbonStation& S0 = Rb.St[k];
				const FOsdsRibbonStation& S1 = Rb.St[k + 1];
				const double Len = (S1.C - S0.C).Size();
				const int32 Steps = FMath::Max(1, FMath::CeilToInt(Len / (Cell * 0.5)));
				for (int32 s = 0; s <= Steps; ++s)
				{
					const double t = static_cast<double>(s) / Steps;
					const FVector2d C = FMath::Lerp(S0.C, S1.C, t);
					const FVector2d Rr = FMath::Lerp(S0.R, S1.R, t).GetSafeNormal();
					const double Hw = FMath::Lerp(S0.HalfW, S1.HalfW, t);
					const double Margin = Cell + OsdsRoadSection::RuralShoulderM + CardClearanceM(1.25f, Spec(EKind::Field).HeightMaxM * 1.4f);
					for (double l = -Hw - Margin; l <= Hw + Margin; l += Cell * 0.5)
					{
						const FVector2d P = C + Rr * l;
						const int32 x = FMath::FloorToInt(P.X / Cell), y = FMath::FloorToInt(P.Y / Cell);
						if (x < 0 || y < 0 || x >= N || y >= N) continue;
						FColor& M = B.GrassMap[y * N + x];
						if (FMath::Abs(l) < Hw - Cell) M.G = 0; // well inside: nothing grows
						// Reserve the paved shoulder as well as the lane. At intersections
						// a rural edge wins even if a second ribbon also touches this cell.
						const auto& Edge = Rb.Sides[l > 0.0 ? 1 : 0].Edge;
						const bool bRural = Edge.IsValidIndex(k) && Edge[k] == EOsdsRoadEdge::Rural;
						if (bRural || M.B == 0) M.B = bRural ? 254 : 255;
					}
				}
			}
		}
		MarkRoadPads(B.GrassMap, Cell, OsdsRoadSection::RuralShoulderM + CardClearanceM(1.25f, Spec(EKind::Field).HeightMaxM * 1.4f), B.Roads.Pads);
		// Bake the sparse first layer on the tile worker, before a camera can ask for it.
		const int32 Across = FMath::CeilToInt(TileSizeM / OsdsGrassSeeds::CellM);
		B.GrassSeeds.SetNumUninitialized(Across * Across);
		for (int32 Y = 0; Y < Across; ++Y)
		for (int32 X = 0; X < Across; ++X)
		{
			B.GrassSeeds[Y * Across + X] = OsdsGrassSeeds::Bake(FIntVector4(Data.Id.X, Data.Id.Y, X, Y), TileSizeM, B.GrassMap);
		}
	}

	namespace
	{
		struct FRand
		{
			uint32 S;
			float Next() { S = S * 1664525u + 1013904223u; return static_cast<float>(S >> 8) / 16777216.f; }
		};

		// One tuft: Blades blades rooted in a disc of RootR (m), HeightM tall, each blade a tapered strip in Seg
		// segments that leans and curves out (the lean grows with the square of the height, as a blade bends under its
		// own weight). Widths: lawn grasses 2-4 mm, tall fescue 5-10 mm (USDA NRCS plant guide), drawn wider (x2-3) since a
		// blade a few pixels away must still cover a pixel (Ghost of Tsushima widens far blades the same way).
		void AddTuft(FOsdsRigSection& S, uint32 Seed, int32 Blades, float RootR, float HeightM, float WidthM, float Lean, float Spread, int32 Seg)
		{
			FRand R{ Seed };
			for (int32 b = 0; b < Blades; ++b)
			{
				const float A = R.Next() * 2.f * PI, Rad = RootR * 100.f * FMath::Sqrt(R.Next()); // cm, as the heights and widths below
				const FVector3f Root(Rad * FMath::Cos(A), Rad * FMath::Sin(A), 0.f);
				const float H = HeightM * FMath::Lerp(0.55f, 1.f, R.Next()) * 100.f;
				const float Face = R.Next() * 2.f * PI;
				const FVector3f Side(FMath::Cos(Face), FMath::Sin(Face), 0.f);
				// Lean outward from the tuft's middle, with some randomness.
				FVector3f Out = Root.GetSafeNormal2D();
				if (Out.IsNearlyZero()) Out = FVector3f(FMath::Cos(Face + 1.f), FMath::Sin(Face + 1.f), 0.f);
				const float La = Lean * FMath::Lerp(0.3f, 1.f, R.Next());
				const FVector3f LeanDir = (Out * Spread + FVector3f(FMath::Cos(Face * 3.1f), FMath::Sin(Face * 3.1f), 0.f) * (1.f - Spread)).GetSafeNormal();
				const float W = WidthM * 100.f * FMath::Lerp(0.7f, 1.2f, R.Next());
				const uint32 Base = S.Positions.Num();
				for (int32 k = 0; k <= Seg; ++k)
				{
					const float t = static_cast<float>(k) / Seg;
					const FVector3f C = Root + FVector3f(0, 0, H * t * (1.f - 0.25f * La * t)) + LeanDir * (H * La * t * t);
					// Normal: the blade's face, bent toward the sky (soft, as a lawn is lit; a common foliage trick).
					const FVector3f Tan = (FVector3f(0, 0, 1) + LeanDir * (2.f * La * t)).GetSafeNormal();
					const FVector3f Nf = FVector3f::CrossProduct(Side, Tan).GetSafeNormal();
					const FVector3f Nrm = (Nf * 0.45f + FVector3f(0, 0, 1) * 0.55f).GetSafeNormal();
					if (k < Seg)
					{
						const float Hw = 0.5f * W * FMath::Pow(1.f - t, 0.6f);
						S.Positions.Add(C - Side * Hw); S.Normals.Add(Nrm); S.UV0.Add(FVector2f(0.f, t));
						S.Positions.Add(C + Side * Hw); S.Normals.Add(Nrm); S.UV0.Add(FVector2f(1.f, t));
					}
					else
					{
						S.Positions.Add(C); S.Normals.Add(Nrm); S.UV0.Add(FVector2f(0.5f, 1.f));
					}
				}
				for (int32 k = 0; k < Seg - 1; ++k)
				{
					const uint32 a = Base + 2 * k, c = a + 2;
					S.Indices.Append({ a, a + 1, c + 1, a, c + 1, c });
				}
				const uint32 L = Base + 2 * (Seg - 1);
				S.Indices.Append({ L, L + 1, L + 2 });
			}
		}
	}

	int32 CardCell(EKind Kind, float Cure, float Roll, float Pick)
	{
		const int32 Version = FMath::Clamp(static_cast<int32>(Pick * 4.f), 0, 3);
		int32 Row = 0;
		if (Kind == EKind::Bunch) Row = Roll < 0.12f ? 1 : 2;                                // a taller dry clump here and there
		else if (Roll < 0.16f * (1.f - Cure) && Kind == EKind::Field) Row = 3;               // weeds and flowers (estimate), green season only
		else Row = Kind == EKind::Cured || Cure > 0.55f ? 1 : 0;
		return Row * 4 + Version;
	}

	UStaticMesh* CardMesh(EKind Kind)
	{
		static TStrongObjectPtr<UStaticMesh> Meshes[static_cast<int32>(EKind::Count)];
		const int32 I = static_cast<int32>(Kind);
		if (Kind != EKind::Field && Kind != EKind::Cured && Kind != EKind::Bunch) return nullptr;
		if (Meshes[I].IsValid()) return Meshes[I].Get();
		const float H = Kind == EKind::Field ? 70.f : Kind == EKind::Cured ? 60.f : 35.f, HalfW = 40.f; // the cells' own sizes (render_cells.py)
		FOsdsRigSection S;
		for (int32 c = 0; c < 3; ++c)
		{
			const float A = PI * (c + 0.13f * c) / 3.f;
			const FVector3f Side(FMath::Cos(A), FMath::Sin(A), 0.f), Face(-Side.Y, Side.X, 0.f);
			const FVector3f Root = Face * (c - 1) * 5.f;
			const FVector3f Nrm = (Face * 0.35f + FVector3f(0, 0, 1) * 0.65f).GetSafeNormal(); // lit as the ground under it, as the blades are
			const uint32 Base = S.Positions.Num();
			for (int32 k = 0; k <= 2; ++k)
			{
				const float t = 0.5f * k;
				for (int32 s = 0; s < 2; ++s)
				{
					S.Positions.Add(Root + Side * (s ? HalfW : -HalfW) + FVector3f(0, 0, H * t));
					S.Normals.Add(Nrm);
					S.UV0.Add(FVector2f(c + (s ? 0.998f : 0.002f), t));
				}
			}
			for (uint32 k = 0; k < 2; ++k)
			{
				const uint32 a = Base + 2 * k;
				S.Indices.Append({ a, a + 1, a + 3, a, a + 3, a + 2 });
			}
		}
		UStaticMesh* Mesh = OsdsCarAssets::BuildStaticMesh(FString::Printf(TEXT("SM_OsdsGrassCards%d"), I), { &S }, false);
		if (Mesh) Meshes[I].Reset(Mesh);
		return Mesh;
	}

	UStaticMesh* TuftMesh(EKind Kind)
	{
		static TStrongObjectPtr<UStaticMesh> Meshes[static_cast<int32>(EKind::Count)];
		const int32 I = static_cast<int32>(Kind);
		if (I <= 0 || I >= static_cast<int32>(EKind::Count)) return nullptr;
		if (Meshes[I].IsValid()) return Meshes[I].Get();
		FOsdsRigSection S;
		switch (Kind)
		{
		case EKind::Lawn:  AddTuft(S, 11u, 48, 0.22f, 0.08f, 0.007f, 0.35f, 0.3f, 2); break;
		case EKind::Field: AddTuft(S, 23u, 30, 0.24f, 0.70f, 0.013f, 0.45f, 0.5f, 3); break;
		case EKind::Cured: AddTuft(S, 37u, 30, 0.24f, 0.60f, 0.011f, 0.65f, 0.45f, 3); break; // cured stems lodge more
		case EKind::Bunch: AddTuft(S, 41u, 40, 0.09f, 0.35f, 0.008f, 0.6f, 0.95f, 3); break; // a fountain-shaped clump
		default: return nullptr;
		}
		UStaticMesh* Mesh = OsdsCarAssets::BuildStaticMesh(FString::Printf(TEXT("SM_OsdsGrassTuft%d"), I), { &S }, false);
		if (Mesh) Meshes[I].Reset(Mesh);
		return Mesh;
	}
}
