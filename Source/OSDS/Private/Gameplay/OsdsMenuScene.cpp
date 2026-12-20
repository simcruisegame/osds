// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsMenuScene.h"

#include "Gameplay/OsdsUiTheme.h"
#include "Framework/Application/SlateApplication.h"
#include "Rendering/DrawElements.h"
#include "Rendering/SlateRenderer.h"

namespace
{
	using FRgb = FVector3f;  // sRGB, 0..1

	inline FRgb Hex(uint32 C) { return FRgb(((C >> 16) & 255) / 255.f, ((C >> 8) & 255) / 255.f, (C & 255) / 255.f); }
	FRgb Mix(const FRgb& A, const FRgb& B, double T) { return A + (B - A) * static_cast<float>(FMath::Clamp(T, 0.0, 1.0)); }
	FLinearColor Linear(const FRgb& C, float A = 1.f)
	{
		return FLinearColor(FColor(FMath::RoundToInt(C.X * 255.f), FMath::RoundToInt(C.Y * 255.f), FMath::RoundToInt(C.Z * 255.f))).CopyWithNewOpacity(A);
	}
	/** 0..1 from a number, the same every time. */
	double Hash(double N) { const double S = FMath::Sin(N * 127.1) * 43758.5453; return S - FMath::FloorToDouble(S); }

	// Dusk, night, dawn: the brand's colours (docs/brand) pushed towards each light.
	enum { SkyTop, SkyLow, Glow, FarHill, NearHill, Ground, Asphalt, Line, ToneCount };
	const FRgb Tones[3][ToneCount] = {
		{ Hex(0x1f3550), Hex(0xf2a65a), Hex(0xffd9a0), Hex(0x5b5266), Hex(0x2d3440), Hex(0x2a332e), Hex(0x2b3138), Hex(0xf4efe4) },
		{ Hex(0x070c16), Hex(0x1b2a44), Hex(0x33507a), Hex(0x141d2e), Hex(0x0d1420), Hex(0x0c1214), Hex(0x14181e), Hex(0xcfd3d6) },
		{ Hex(0x35587c), Hex(0xf5c9a6), Hex(0xfff0d8), Hex(0x7c7f93), Hex(0x46535a), Hex(0x3d4a3c), Hex(0x363c42), Hex(0xf4efe4) },
	};
	const FRgb Amber = Hex(0xf5b53f), EdgeLine = Hex(0xf4efe4), Guide = Hex(0x1f7a57), AsphaltInk = Hex(0x1b2128), Red = Hex(0xc83c32), Headlight = Hex(0xfff0cd);

	constexpr double SpeedMps = 24.0;      // 54 mph
	constexpr double CameraM = 1.25;       // eye height
	constexpr double ViewM = 420.0;
	constexpr double RoadCentreM = -1.8;   // the camera drives in the right lane

	/** Triangles in one batch, drawn in the order they were added. */
	struct FInk
	{
		FSlateWindowElementList& Out;
		const FGeometry& G;
		int32 Layer;
		bool bSrgb;
		TArray<FSlateVertex> Verts;
		TArray<SlateIndex> Index;

		void Vertex(const FVector2f& P, const FRgb& C, float A)
		{
			// Slate's batcher takes the colour as bytes of a linear colour, as its own boxes do.
			Verts.Add(FSlateVertex::Make<ESlateVertexRounding::Disabled>(G.GetAccumulatedRenderTransform(), P, FVector2f(0.5f, 0.5f), Linear(C, A).ToFColor(bSrgb)));
		}

		/** A shape seen whole from its middle (every one here is), with a one-pixel soft edge. */
		void Poly(TConstArrayView<FVector2f> P, const FRgb& C, float A = 1.f, bool bSoft = true)
		{
			const int32 N = P.Num(), First = Verts.Num();
			if (N < 3) return;
			for (const FVector2f& V : P) Vertex(V, C, A);
			for (int32 i = 2; i < N; ++i) { Index.Add(First); Index.Add(First + i - 1); Index.Add(First + i); }
			if (!bSoft) return;
			float Area = 0.f;
			for (int32 i = 0; i < N; ++i) Area += FVector2f::CrossProduct(P[i], P[(i + 1) % N]);
			const float Side = Area > 0.f ? 1.f : -1.f, Px = 1.f / FMath::Max(G.Scale, 0.1f);
			const int32 Rim = Verts.Num();
			for (int32 i = 0; i < N; ++i)
			{
				const FVector2f In = (P[i] - P[(i + N - 1) % N]).GetSafeNormal(), Next = (P[(i + 1) % N] - P[i]).GetSafeNormal();
				const FVector2f Normal = FVector2f(In.Y + Next.Y, -In.X - Next.X).GetSafeNormal() * Side;
				Vertex(P[i] + Normal * Px, C, 0.f);
			}
			for (int32 i = 0; i < N; ++i)
			{
				const int32 j = (i + 1) % N;
				Index.Append({ static_cast<SlateIndex>(First + i), static_cast<SlateIndex>(Rim + i), static_cast<SlateIndex>(Rim + j),
					static_cast<SlateIndex>(First + i), static_cast<SlateIndex>(Rim + j), static_cast<SlateIndex>(First + j) });
			}
		}

		/** A piece of road, far edge left and right, then near edge right and left: soft at its sides only, so the next piece's edge leaves no seam across it. */
		void RoadPiece(const FVector2f& FarL, const FVector2f& FarR, const FVector2f& NearR, const FVector2f& NearL, const FRgb& C)
		{
			const FVector2f Px(1.f / FMath::Max(G.Scale, 0.1f), 0.f);
			const int32 First = Verts.Num();
			Vertex(FarL - Px, C, 0.f); Vertex(FarL, C, 1.f); Vertex(FarR, C, 1.f); Vertex(FarR + Px, C, 0.f);
			Vertex(NearL - Px, C, 0.f); Vertex(NearL, C, 1.f); Vertex(NearR, C, 1.f); Vertex(NearR + Px, C, 0.f);
			for (int32 i = 0; i < 3; ++i)
			{
				Index.Append({ static_cast<SlateIndex>(First + i), static_cast<SlateIndex>(First + i + 1), static_cast<SlateIndex>(First + i + 5),
					static_cast<SlateIndex>(First + i), static_cast<SlateIndex>(First + i + 5), static_cast<SlateIndex>(First + i + 4) });
			}
		}

		void Flush()
		{
			if (Index.Num() > 0)
			{
				const FSlateResourceHandle White = FSlateApplication::Get().GetRenderer()->GetResourceHandle(*OsdsTheme::WhiteBrush());
				FSlateDrawElement::MakeCustomVerts(Out, Layer, White, Verts, Index, nullptr, 0, 0);
				++Layer;
			}
			Verts.Reset();
			Index.Reset();
		}

		void Text(const FString& S, const FVector2f& Middle, float Px, const FRgb& C)
		{
			Flush();
			const FSlateFontInfo Font = OsdsTheme::Font(OsdsTheme::EWeight::Bold, Px);
			FSlateDrawElement::MakeText(Out, Layer, G.ToPaintGeometry(FVector2f(2000.f, Px * 1.4f), FSlateLayoutTransform(Middle - FVector2f(0.f, Px * 0.62f))), S, Font, ESlateDrawEffect::None, Linear(C));
			++Layer;
		}
	};

	struct FSlice { double Z, X, Y; };
	enum class EThing : uint8 { Tree, Post, Pole, Sign, Station };
	struct FThing { double Z; double K; double Side; EThing Kind; };

	struct FSign { const TCHAR* Route; const TCHAR* Name; const TCHAR* Note; };
	const FSign Signs[] = {
		{ TEXT("129"), TEXT("Tail of the Dragon"), TEXT("11 miles") }, { TEXT("1"), TEXT("Big Sur"), TEXT("Pacific coast") },
		{ TEXT("163"), TEXT("Monument Valley"), TEXT("Next right") }, { TEXT("A1A"), TEXT("Ocean Drive"), TEXT("Miami Beach") },
	};

	int32 PaintScene(const FGeometry& Geometry, FSlateWindowElementList& Out, int32 Layer, double T)
	{
		const FVector2f Size = FVector2f(Geometry.GetLocalSize());
		const double W = Size.X, H = Size.Y;
		if (W < 8.0 || H < 8.0) return Layer;
		FInk Ink{ Out, Geometry, Layer, true };
		const double S = T * SpeedMps, Night = OsdsMenuScene::NightAt(T);

		const double Cycle = T / OsdsMenuScene::PartS;
		const int32 Part = static_cast<int32>(FMath::FloorToInt64(Cycle) % 3);
		const double Turn = FMath::SmoothStep(0.6, 1.0, Cycle - FMath::FloorToDouble(Cycle));
		FRgb C[ToneCount];
		for (int32 i = 0; i < ToneCount; ++i) C[i] = Mix(Tones[Part][i], Tones[(Part + 1) % 3][i], Turn);

		const double Horizon = 0.47 * H, MiddleX = 0.69 * W, Focal = 0.95 * H, U = H / 1080.0;

		// Sky: bands with the colour given at their edges, so the GPU shades between them.
		{
			const int32 First = Ink.Verts.Num();
			const double SkyEnd = Horizon + 80.0 * U;
			for (int32 i = 0; i <= 8; ++i)
			{
				const FRgb Tone = Mix(C[SkyTop], C[SkyLow], FMath::Pow(i / 8.0, 1.25));
				Ink.Vertex(FVector2f(0.f, SkyEnd * i / 8.0), Tone, 1.f);
				Ink.Vertex(FVector2f(W, SkyEnd * i / 8.0), Tone, 1.f);
				if (i == 0) continue;
				const int32 B = First + 2 * i;
				Ink.Index.Append({ static_cast<SlateIndex>(B - 2), static_cast<SlateIndex>(B - 1), static_cast<SlateIndex>(B), static_cast<SlateIndex>(B), static_cast<SlateIndex>(B - 1), static_cast<SlateIndex>(B + 1) });
			}
		}
		if (Night > 0.02)
		{
			for (int32 i = 0; i < 150; ++i)
			{
				const FVector2f P(Hash(i) * W, Hash(i + 500) * Horizon * 0.85);
				const float R = (0.7f + 0.8f * Hash(i + 900)) * U, A = Night * (0.25 + 0.6 * Hash(i + 0.5) + 0.15 * FMath::Sin(T * 2.0 + i));
				Ink.Poly({ P + FVector2f(-R, -R), P + FVector2f(R, -R), P + FVector2f(R, R), P + FVector2f(-R, R) }, EdgeLine, A, false);
			}
		}
		auto Disc = [&Ink](const FVector2f& P, double R, const FRgb& Tone, double Middle, double Edge)
		{
			const int32 First = Ink.Verts.Num(), N = 40;
			Ink.Vertex(P, Tone, Middle);
			for (int32 i = 0; i < N; ++i) Ink.Vertex(P + FVector2f(FMath::Cos(UE_TWO_PI * i / N), FMath::Sin(UE_TWO_PI * i / N)) * R, Tone, Edge);
			for (int32 i = 0; i < N; ++i) Ink.Index.Append({ static_cast<SlateIndex>(First), static_cast<SlateIndex>(First + 1 + i), static_cast<SlateIndex>(First + 1 + (i + 1) % N) });
		};
		// The far view swings as the road turns.
		const double Swing = -OsdsMenuScene::HeadingAt(S) * Focal;
		const FVector2f Sun(MiddleX + Swing * 0.35 + 120.0 * U, Horizon - (70.0 - 260.0 * Night) * U);
		Disc(Sun, 620.0 * U, C[Glow], 0.75 * (1.0 - 0.8 * Night), 0.0);
		Disc(Sun, 260.0 * U, C[Glow], 0.35 * (1.0 - Night), 0.0);
		if (Night < 0.95)
		{
			Disc(Sun, 46.0 * U, Mix(C[Glow], FRgb(1.f), 0.35), 1.0 - Night, 1.0 - Night);
			Disc(Sun, 48.0 * U, Mix(C[Glow], FRgb(1.f), 0.35), 1.0 - Night, 0.0);
		}
		auto Ridge = [&](double Base, double Amp, double Swings, double Seed, const FRgb& Tone)
		{
			const int32 N = 120;
			auto Top = [&](int32 i)
			{
				const double X = W * i / N, V = (X - Swing * Swings) / (1920.0 * U);
				return FVector2f(X, Horizon - (Base + Amp * (0.5 * FMath::Sin(V * 5.0 + Seed) + 0.3 * FMath::Sin(V * 11.0 + 2.0 * Seed) + 0.2 * FMath::Sin(V * 23.0 + 3.0 * Seed))) * U);
			};
			for (int32 i = 0; i < N; ++i)
			{
				const FVector2f A = Top(i), B = Top(i + 1);
				Ink.Poly({ A, B, FVector2f(B.X, H * 0.6), FVector2f(A.X, H * 0.6) }, Tone, 1.f, false);
				Ink.Poly({ A + FVector2f(0.f, -1.2f * U), B + FVector2f(0.f, -1.2f * U), B, A }, Tone, 0.45f, false);
			}
		};
		Ridge(74.0, 60.0, 0.35, 1.3, Mix(C[FarHill], C[SkyLow], 0.45));
		Ridge(40.0, 40.0, 0.55, 4.1, C[FarHill]);
		Ridge(12.0, 20.0, 0.8, 2.2, Mix(C[FarHill], C[NearHill], 0.7));

		// The road ahead in slices, each 3.5 % further than the last.
		TArray<FSlice> Road;
		{
			const double Here = OsdsMenuScene::HeightAt(S);
			const double Pitch = (OsdsMenuScene::HeightAt(S + 3.0) - OsdsMenuScene::HeightAt(S - 3.0)) / 6.0 * 0.75;
			const double H0 = OsdsMenuScene::HeadingAt(S);
			double X = 0.0, Last = 0.0;
			for (double Z = 1.2; Z < ViewM; Z *= 1.035)
			{
				X += (OsdsMenuScene::HeadingAt(S + 0.5 * (Z + Last)) - H0) * (Z - Last);
				Last = Z;
				Road.Add({ Z, X, OsdsMenuScene::HeightAt(S + Z) - Here - Pitch * Z });
			}
		}
		auto At = [&Road](double Z)
		{
			int32 i = 1;
			while (i < Road.Num() - 1 && Road[i].Z <= Z) ++i;
			const FSlice& A = Road[i - 1];
			const FSlice& B = Road[i];
			const double F = (Z - A.Z) / (B.Z - A.Z);
			return FSlice{ Z, FMath::Lerp(A.X, B.X, F), FMath::Lerp(A.Y, B.Y, F) };
		};
		auto Put = [&](const FSlice& R, double Across, double Up)
		{
			return FVector2f(MiddleX + (R.X + Across) * Focal / R.Z, Horizon + (CameraM - R.Y - Up) * Focal / R.Z);
		};
		const FRgb Haze = Mix(C[SkyLow], C[FarHill], 0.5);
		auto Far = [&](const FRgb& Tone, double Z) { return Mix(Tone, Haze, FMath::Min(0.85, FMath::Pow(Z / ViewM, 0.8))); };
		auto Beam = [&](double Z) { return Night * FMath::Max(0.0, 1.0 - Z / 70.0); };

		TArray<FThing> Things;
		auto Row = [&](double Gap, double Side, EThing Kind, double Seed)
		{
			for (double K = FMath::CeilToDouble((S + 2.5) / Gap); K * Gap < S + 400.0; K += 1.0)
			{
				if (Kind == EThing::Tree && Hash(K * 3.3 + Seed) < 0.28) continue;
				Things.Add({ K * Gap - S, K + Seed, Side, Kind });
			}
		};
		Row(9.0, 1.0, EThing::Tree, 0.0);
		Row(9.0, -1.0, EThing::Tree, 900.0);
		Row(24.0, 1.0, EThing::Post, 0.0);
		Row(24.0, -1.0, EThing::Post, 0.0);
		Row(48.0, 1.0, EThing::Pole, 0.0);
		Row(310.0, 1.0, EThing::Sign, 0.0);
		Row(420.0, -1.0, EThing::Station, 0.0);
		Things.Sort([](const FThing& A, const FThing& B) { return A.Z > B.Z; });

		auto Draw = [&](const FThing& O)
		{
			const FSlice R = At(O.Z);
			const double Px = Focal / O.Z;  // pixels to the metre there
			auto Lit = [&](const FRgb& Tone) { return Mix(Far(Tone, O.Z), Headlight, 0.22 * Beam(O.Z)); };
			auto Box = [&](double X0, double X1, double Y0, double Y1, const FRgb& Tone) { Ink.Poly({ Put(R, X0, Y0), Put(R, X1, Y0), Put(R, X1, Y1), Put(R, X0, Y1) }, Tone); };
			switch (O.Kind)
			{
			case EThing::Tree:
			{
				const double D = RoadCentreM + O.Side * (9.0 + 26.0 * Hash(O.K)), Ht = 5.0 + 8.0 * Hash(O.K + 0.3), Wd = Ht * (0.2 + 0.1 * Hash(O.K + 0.7));
				const FRgb Tone = Lit(Mix(C[NearHill], C[Ground], Hash(O.K + 0.9) * 0.6));
				Box(D - 0.16, D + 0.16, 0.0, Ht * 0.35, Lit(C[NearHill] * 0.65f));
				if (Hash(O.K * 1.7) < 0.5)
				{
					for (int32 j = 0; j < 3; ++j)
					{
						const double Y0 = Ht * (0.16 + 0.26 * j), Half = Wd * (1.0 - 0.26 * j);
						Ink.Poly({ Put(R, D - Half, Y0), Put(R, D + Half, Y0), Put(R, D, Y0 + Ht * 0.42) }, Mix(Tone, C[SkyLow], 0.05 * j));
					}
				}
				else
				{
					TArray<FVector2f> P;
					for (int32 a = 0; a < 28; ++a)
					{
						const double Round = UE_DOUBLE_TWO_PI * a / 28.0, Bump = 1.0 + 0.06 * FMath::Sin(Round * 5.0 + O.K) + 0.05 * FMath::Sin(Round * 3.0 + 2.0 * O.K);
						P.Add(Put(R, D + FMath::Cos(Round) * Wd * 1.5 * Bump, Ht * 0.64 + FMath::Sin(Round) * Ht * 0.36 * Bump));
					}
					Ink.Poly(P, Tone);
				}
				break;
			}
			case EThing::Post:
			{
				const double D = RoadCentreM + O.Side * 4.9;
				Box(D - 0.05, D + 0.05, 0.0, 1.0, Lit(Hex(0xd2d4d2)));
				Box(D - 0.06, D + 0.06, 0.78, 0.92, Mix(Lit(O.Side > 0.0 ? Amber : EdgeLine), Headlight, 0.6 * Beam(O.Z * 0.5)));
				break;
			}
			case EThing::Pole:
			{
				const double D = RoadCentreM + 7.6;
				const FRgb Tone = Lit(C[NearHill] * 0.7f);
				Box(D - 0.14, D + 0.14, 0.0, 10.0, Tone);
				Box(D - 1.2, D + 1.2, 9.0, 9.2, Tone);
				const FSlice Next = At(FMath::Min(415.0, O.Z + 48.0));
				for (const double E : { -1.1, 1.1 })
				{
					const FVector2f A = Put(R, D + E, 9.2), B = Put(Next, D + E, 9.2);
					FVector2f Was = A;
					for (int32 i = 1; i <= 12; ++i)
					{
						const float F = i / 12.f;
						const FVector2f P = FMath::Lerp(A, B, F) + FVector2f(0.f, 4.f * F * (1.f - F) * 1.1f * FMath::Lerp(static_cast<float>(Px), static_cast<float>(Focal / Next.Z), F));
						const FVector2f Across = FVector2f(Was.Y - P.Y, P.X - Was.X).GetSafeNormal() * FMath::Max(0.35 * U, 0.012 * Px);
						Ink.Poly({ Was - Across, P - Across, P + Across, Was + Across }, Tone);
						Was = P;
					}
				}
				break;
			}
			case EThing::Sign:
			{
				const FSign& N = Signs[static_cast<int32>(FMath::Abs(O.K)) % UE_ARRAY_COUNT(Signs)];
				const double D = RoadCentreM + 9.4;
				const FRgb Green = Mix(Lit(Guide), Hex(0x3caa7d), 0.3 * Night), White = Lit(EdgeLine), Steel = Lit(Hex(0x787d80));
				Box(D - 2.2, D - 2.05, 0.0, 2.4, Steel);
				Box(D + 2.05, D + 2.2, 0.0, 2.4, Steel);
				Box(D - 3.3, D + 3.3, 2.2, 4.9, White);
				Box(D - 3.22, D + 3.22, 2.28, 4.82, Green);
				if (Px < 10.0) break;
				Box(D - 3.0, D - 1.7, 3.0, 4.2, White);
				Ink.Text(N.Route, Put(R, D - 2.35 - 0.16 * FCString::Strlen(N.Route), 3.6), 0.56 * Px, Lit(AsphaltInk));
				Ink.Text(N.Name, Put(R, D - 1.5, 3.95), 0.5 * Px, White);
				Ink.Text(N.Note, Put(R, D - 1.5, 3.2), 0.4 * Px, White);
				break;
			}
			case EThing::Station:
			{
				const double D = RoadCentreM - 19.0;
				const FRgb White = Lit(Hex(0xe2e2dc)), Lamp = Mix(White, Headlight, 0.35 + 0.6 * Night);
				Box(D - 9.0, D - 1.0, 0.0, 3.4, Lit(Mix(C[NearHill], Hex(0x5a504a), 0.4)));
				Box(D - 8.0, D - 2.0, 0.6, 2.6, Lamp);
				for (const double E : { 0.6, 8.0 }) Box(D + E, D + E + 0.3, 0.0, 4.4, White);
				for (const double E : { 2.4, 5.4 }) Box(D + E, D + E + 0.8, 0.0, 1.7, Lit(Red));
				Box(D - 1.0, D + 9.0, 4.4, 5.3, Lamp);
				Box(D - 1.0, D + 9.0, 4.55, 4.75, Lit(Red));
				break;
			}
			}
		};

		int32 NextThing = 0;
		for (int32 i = Road.Num() - 1; i > 0; --i)
		{
			const FSlice& A = Road[i];
			const FSlice& B = Road[i - 1];
			const float YA = Put(A, 0.0, 0.0).Y, YB = Put(B, 0.0, 0.0).Y;
			if (YB > YA - 1.f)
			{
				auto Lit = [&](const FRgb& Tone) { return Mix(Far(Tone, A.Z), Headlight, 0.16 * Beam(A.Z)); };
				auto Strip = [&](double L, double R, const FRgb& Tone) { Ink.RoadPiece(Put(A, L, 0.0), Put(A, R, 0.0), Put(B, R, 0.0) + FVector2f(0.f, 0.6f), Put(B, L, 0.0) + FVector2f(0.f, 0.6f), Tone); };
				Ink.Poly({ FVector2f(0.f, YA), FVector2f(W, YA), FVector2f(W, YB + 1.f), FVector2f(0.f, YB + 1.f) }, Lit(C[Ground]), 1.f, false);
				Strip(RoadCentreM - 4.6, RoadCentreM + 4.6, Lit(Mix(C[Asphalt], C[Ground], 0.45)));
				Strip(RoadCentreM - 3.9, RoadCentreM + 3.9, Lit(C[Asphalt]));
				Strip(RoadCentreM - 3.65, RoadCentreM - 3.5, Lit(C[Line]));
				Strip(RoadCentreM + 3.5, RoadCentreM + 3.65, Lit(C[Line]));
				Strip(RoadCentreM - 0.2, RoadCentreM - 0.08, Lit(Amber));
				// The dashes on our side, 10 ft long every 40 ft (MUTCD 3A.04), clipped to this slice.
				for (double Dash = FMath::FloorToDouble((S + B.Z) / 12.192) * 12.192; Dash < S + A.Z; Dash += 12.192)
				{
					const double Z0 = FMath::Max(Dash - S, B.Z), Z1 = FMath::Min(Dash + 3.048 - S, A.Z);
					if (Z1 <= Z0) continue;
					const FSlice N = At(Z0), F = At(Z1);
					Ink.RoadPiece(Put(F, RoadCentreM + 0.08, 0.0), Put(F, RoadCentreM + 0.2, 0.0), Put(N, RoadCentreM + 0.2, 0.0), Put(N, RoadCentreM + 0.08, 0.0), Lit(Amber));
				}
			}
			while (NextThing < Things.Num() && Things[NextThing].Z >= B.Z) Draw(Things[NextThing++]);
		}
		Ink.Flush();
		return Ink.Layer;
	}
}

double OsdsMenuScene::NightAt(double Seconds)
{
	const double Cycle = Seconds / PartS;
	const int32 Part = static_cast<int32>(FMath::FloorToInt64(Cycle) % 3);
	const double Turn = FMath::SmoothStep(0.6, 1.0, Cycle - FMath::FloorToDouble(Cycle));
	return Part == 0 ? Turn : Part == 1 ? 1.0 - Turn : 0.0;
}

double OsdsMenuScene::HeadingAt(double S)
{
	return -0.36 * FMath::Cos(S / 190.0) - 0.16 * FMath::Cos(S / 83.0 + 1.0);
}

double OsdsMenuScene::HeightAt(double S)
{
	return 2.6 * FMath::Sin(S / 150.0) + 1.1 * FMath::Sin(S / 61.0 + 2.0);
}

namespace
{
	class SOsdsMenuScene : public SLeafWidget
	{
	public:
		SLATE_BEGIN_ARGS(SOsdsMenuScene) {}
		SLATE_END_ARGS()

		void Construct(const FArguments&)
		{
			Start = FPlatformTime::Seconds();
			SetVisibility(EVisibility::HitTestInvisible);
			ForceVolatile(true);  // it moves every frame
		}
		virtual int32 OnPaint(const FPaintArgs&, const FGeometry& G, const FSlateRect&, FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle&, bool) const override
		{
			return PaintScene(G, Out, Layer, 4.0 + FPlatformTime::Seconds() - Start);
		}
		virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(1920.0, 1080.0); }

	private:
		double Start = 0.0;
	};
}

TSharedRef<SWidget> OsdsMenuScene::Make()
{
	return SNew(SOsdsMenuScene);
}
