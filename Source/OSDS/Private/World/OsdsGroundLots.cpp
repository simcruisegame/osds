// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsGroundLots.h"

#include "Async/ParallelFor.h"
#include "HAL/IConsoleManager.h"
#include "World/OsdsTileData.h"

static TAutoConsoleVariable<int32> CVarGroundLots(TEXT("osds.Ground.Lots"), 1,
	TEXT("1: parking lots and yards are pavement (from the map and the sharp photograph) and lose the photographed cars. 0: unmapped ground, as in 4.2. Tiles built after the change."));

namespace OsdsGroundLots
{
	bool IsOn() { return CVarGroundLots.GetValueOnAnyThread() != 0; }

	namespace
	{
		constexpr int32 N = Size;

		/** The mean over a square of 2R + 1, the border repeated. */
		template <typename T>
		void BoxMean(const TArray<T>& In, int32 R, TArray<float>& Out)
		{
			TArray<float> Tmp;
			Tmp.SetNumUninitialized(N * N);
			Out.SetNumUninitialized(N * N);
			const float K = 1.f / (2 * R + 1);
			ParallelFor(N, [&](int32 y)
			{
				const T* Row = &In[y * N];
				double Sum = 0.0;
				for (int32 i = -R; i <= R; ++i) Sum += Row[FMath::Clamp(i, 0, N - 1)];
				for (int32 x = 0; x < N; ++x)
				{
					Tmp[y * N + x] = static_cast<float>(Sum) * K;
					Sum += static_cast<double>(Row[FMath::Min(x + R + 1, N - 1)]) - Row[FMath::Max(x - R, 0)];
				}
			});
			// Columns, a band of them at a time.
			constexpr int32 Band = 64;
			ParallelFor(N / Band, [&](int32 b)
			{
				double Sum[Band] = {};
				const float* Src = Tmp.GetData() + b * Band;
				float* Dst = Out.GetData() + b * Band;
				for (int32 i = -R; i <= R; ++i) for (int32 x = 0; x < Band; ++x) Sum[x] += Src[FMath::Clamp(i, 0, N - 1) * N + x];
				for (int32 y = 0; y < N; ++y)
				{
					const float* In1 = Src + FMath::Min(y + R + 1, N - 1) * N;
					const float* Out1 = Src + FMath::Max(y - R, 0) * N;
					for (int32 x = 0; x < Band; ++x) { Dst[y * N + x] = static_cast<float>(Sum[x]) * K; Sum[x] += static_cast<double>(In1[x]) - Out1[x]; }
				}
			});
		}

		void Dilate(TArray<uint8>& M, int32 R)
		{
			if (R <= 0) return;
			TArray<float> F;
			BoxMean(M, R, F);
			const float Any = 0.5f / FMath::Square(2 * R + 1);
			for (int32 i = 0; i < N * N; ++i) M[i] = F[i] > Any;
		}
		void Erode(TArray<uint8>& M, int32 R)
		{
			if (R <= 0) return;
			TArray<float> F;
			BoxMean(M, R, F);
			const float All = 1.f - 0.5f / FMath::Square(2 * R + 1);
			for (int32 i = 0; i < N * N; ++i) M[i] = F[i] > All;
		}

		/** The connected pieces of M: a number per pixel (0 none) and each piece's pixel count. */
		int32 Pieces(const TArray<uint8>& M, TArray<int32>& Label, TArray<int32>& Count)
		{
			Label.Init(0, N * N);
			Count.Init(0, 1);
			TArray<int32> Stack;
			for (int32 s = 0; s < N * N; ++s)
			{
				if (!M[s] || Label[s]) continue;
				const int32 Id = Count.Add(0);
				Label[s] = Id;
				Stack.Add(s);
				while (Stack.Num())
				{
					const int32 p = Stack.Pop(EAllowShrinking::No);
					++Count[Id];
					const int32 x = p % N, y = p / N;
					auto Try = [&](int32 q) { if (M[q] && !Label[q]) { Label[q] = Id; Stack.Add(q); } };
					if (x > 0) Try(p - 1);
					if (x < N - 1) Try(p + 1);
					if (y > 0) Try(p - N);
					if (y < N - 1) Try(p + N);
				}
			}
			return Count.Num();
		}

		void FillRings(const TArray<TArray<FVector2d>>& Rings, TArray<uint8>& Out)
		{
			double MinY = 1e9, MaxY = -1e9;
			for (const TArray<FVector2d>& R : Rings) for (const FVector2d& P : R) { MinY = FMath::Min(MinY, P.Y * N); MaxY = FMath::Max(MaxY, P.Y * N); }
			TArray<double> Xs;
			for (int32 y = FMath::Max(0, FMath::FloorToInt(MinY)); y <= FMath::Min(N - 1, FMath::CeilToInt(MaxY)); ++y)
			{
				const double Yc = y + 0.5;
				Xs.Reset();
				for (const TArray<FVector2d>& R : Rings)
				{
					for (int32 i = 0; i < R.Num(); ++i)
					{
						const FVector2d A = R[i] * N, B = R[(i + 1) % R.Num()] * N;
						if ((Yc >= A.Y) != (Yc >= B.Y)) Xs.Add(A.X + (Yc - A.Y) / (B.Y - A.Y) * (B.X - A.X));
					}
				}
				Xs.Sort();
				for (int32 k = 0; k + 1 < Xs.Num(); k += 2)
				{
					for (int32 x = FMath::Max(0, FMath::CeilToInt(Xs[k] - 0.5)); x <= FMath::Min(N - 1, FMath::FloorToInt(Xs[k + 1] - 0.5)); ++x) Out[y * N + x] = 1;
				}
			}
		}

		/** The photograph at Size x Size. */
		bool Small(const TArray<FColor>& Photo, int32 PhotoSize, TArray<FVector3f>& Out)
		{
			const int32 K = PhotoSize / N;
			if (K < 1 || K * N != PhotoSize || Photo.Num() != PhotoSize * PhotoSize) return false;
			Out.SetNumUninitialized(N * N);
			ParallelFor(N, [&](int32 y)
			{
				for (int32 x = 0; x < N; ++x)
				{
					int32 R = 0, G = 0, B = 0;
					for (int32 dy = 0; dy < K; ++dy) for (int32 dx = 0; dx < K; ++dx) { const FColor& C = Photo[(y * K + dy) * PhotoSize + x * K + dx]; R += C.R; G += C.G; B += C.B; }
					Out[y * N + x] = FVector3f(static_cast<float>(R), static_cast<float>(G), static_cast<float>(B)) / static_cast<float>(K * K);
				}
			});
			return true;
		}

		float Median(TArray<float>& V, float Default)
		{
			if (V.Num() < 500) return Default; // too little road to tell (estimate)
			V.Sort();
			return V[V.Num() / 2];
		}

		bool IsGreen(const FVector3f& C) { return 2.f * C.Y - C.X - C.Z > 0.11f * (C.X + C.Y + C.Z); }

		uint32 Hash(uint32 A, uint32 B) { uint32 H = A * 73856093u ^ B * 19349663u; H ^= H >> 16; H *= 0x7feb352du; H ^= H >> 15; return H; }
	}

	FPlace MakePlace(const FOsdsTileData& Data, double TileSizeM)
	{
		FPlace P;
		P.PxM = FMath::Max(TileSizeM, 1.0) / N;
		P.Roof.Init(0, N * N);
		P.Road.Init(0, N * N);
		P.Mapped.Init(0, N * N);
		for (const FOsdsBuildingRow& B : Data.Buildings) if (B.Ring.Num() >= 3 && B.MinHeightM <= 0.0) FillRings({ B.Ring }, P.Roof);
		for (const FOsdsLandPolygon& L : Data.Land)
		{
			if (L.Layer != TEXT("parking") || L.Rings.Num() == 0) continue;
			FillRings(L.Rings, P.Mapped);
			P.Bays.Add(L.Rings[0]);
		}
		P.Near = P.Roof;
		Dilate(P.Near, FMath::RoundToInt(45.0 / P.PxM));
		for (int32 i = 0; i < N * N; ++i) P.Near[i] |= P.Mapped[i];
		for (const FOsdsRoadRow& R : Data.Roads)
		{
			if (R.Surface == TEXT("unpaved") || R.bBridge || R.Class == TEXT("path") || R.Class == TEXT("track")) continue;
			const double Half = FMath::Max(1.0, 0.25 * R.WidthM / P.PxM); // the middle half of it
			for (int32 k = 0; k + 1 < R.Points.Num(); ++k)
			{
				const FVector2d A = R.Points[k] * N, B = R.Points[k + 1] * N;
				const int32 Steps = FMath::Max(1, FMath::CeilToInt((B - A).Size()));
				const FVector2d Side = FVector2d(A.Y - B.Y, B.X - A.X).GetSafeNormal();
				for (int32 s = 0; s <= Steps; ++s) for (double W = -Half; W <= Half; W += 0.7)
				{
					const FVector2d Q = FMath::Lerp(A, B, static_cast<double>(s) / Steps) + Side * W;
					const int32 X = FMath::FloorToInt(Q.X), Y = FMath::FloorToInt(Q.Y);
					if (X >= 0 && Y >= 0 && X < N && Y < N) P.Road[Y * N + X] = 1;
				}
			}
		}
		return P;
	}

	double Find(const TArray<FColor>& Photo, int32 PhotoSize, const FPlace& Place, TArray<uint8>& OutLot)
	{
		OutLot.Init(0, N * N);
		if (Place.Roof.Num() != N * N) return 0.0;
		TArray<FVector3f> Raw;
		const bool bPhoto = Small(Photo, PhotoSize, Raw);
		const double Px = Place.PxM;
		if (bPhoto)
		{
			// Softened a little; its brightness and how rough it is over 2 m.
			TArray<float> Ch[3], F[3], Lum, Mean, Sq;
			for (int32 c = 0; c < 3; ++c)
			{
				Ch[c].SetNumUninitialized(N * N);
				for (int32 i = 0; i < N * N; ++i) Ch[c][i] = Raw[i][c];
				BoxMean(Ch[c], 1, F[c]);
			}
			Lum.SetNumUninitialized(N * N);
			for (int32 i = 0; i < N * N; ++i) Lum[i] = 0.3f * Raw[i].X + 0.59f * Raw[i].Y + 0.11f * Raw[i].Z;
			BoxMean(Lum, 2, Mean);
			for (float& V : Lum) V *= V;
			BoxMean(Lum, 2, Sq);
			// The mapped roads say what pavement looks like in this photograph: its hue and about its brightness.
			TArray<float> Rg, Bg, Rl;
			for (int32 i = 0; i < N * N; ++i)
			{
				const FVector3f C(F[0][i], F[1][i], F[2][i]);
				const float L = (C.X + C.Y + C.Z) / 3.f;
				if (!Place.Road[i] || Place.Roof[i] || L < 60.f || IsGreen(C)) continue;
				Rg.Add(C.X / (C.Y + 1.f)); Bg.Add(C.Z / (C.Y + 1.f)); Rl.Add(L);
			}
			const float CastR = FMath::Clamp(Median(Rg, 1.f), 0.88f, 1.12f), CastB = FMath::Clamp(Median(Bg, 1.f), 0.85f, 1.12f), RoadL = Median(Rl, 130.f);
			TArray<uint8> Grey, Seed, Green;
			Grey.Init(0, N * N); Seed.Init(0, N * N); Green.Init(0, N * N);
			for (int32 i = 0; i < N * N; ++i)
			{
				const FVector3f C(F[0][i], F[1][i], F[2][i]);
				const float L = (C.X + C.Y + C.Z) / 3.f;
				Green[i] = IsGreen(C);
				Grey[i] = !Place.Roof[i] && Place.Near[i] && L > FMath::Max(45.f, 0.38f * RoadL) && L < 235.f
					&& FMath::Abs(C.X / (C.Y + 1.f) - CastR) < 0.075f && FMath::Abs(C.Z / (C.Y + 1.f) - CastB) < 0.095f;
				Seed[i] = Grey[i] && Sq[i] - Mean[i] * Mean[i] < 11.f * 11.f;
			}
			Erode(Grey, 2); Dilate(Grey, 2); // nothing thinner than about 2 m
			// Closed over the cars that stand on it.
			const int32 R = FMath::Max(1, FMath::RoundToInt(2.6 / Px));
			TArray<uint8> C = Grey;
			Dilate(C, R); Erode(C, R);
			for (int32 i = 0; i < N * N; ++i) C[i] = Grey[i] || (C[i] && !Green[i] && !Place.Roof[i]);
			Erode(C, 2); Dilate(C, 2);
			for (int32 i = 0; i < N * N; ++i) if (Place.Roof[i]) C[i] = 0;
			TArray<int32> Label, Count, Smooth;
			Smooth.Init(0, Pieces(C, Label, Count));
			for (int32 i = 0; i < N * N; ++i) Smooth[Label[i]] += Seed[i];
			for (int32 i = 0; i < N * N; ++i)
			{
				const int32 Id = Label[i];
				OutLot[i] = Id > 0 && Count[Id] * Px * Px >= 60.0 && Smooth[Id] >= 0.35f * Count[Id];
			}
			Dilate(Green, 1);
			for (int32 i = 0; i < N * N; ++i) if (Place.Mapped[i] && !Place.Roof[i] && !Green[i]) OutLot[i] = 1;
		}
		else
		{
			for (int32 i = 0; i < N * N; ++i) OutLot[i] = Place.Mapped[i] && !Place.Roof[i];
		}
		int32 Sum = 0;
		for (const uint8 V : OutLot) Sum += V;
		return static_cast<double>(Sum) / (N * N);
	}

	void Greens(const TArray<FColor>& Photo, int32 PhotoSize, TArray<uint8>& OutGreen)
	{
		OutGreen.Reset();
		TArray<FVector3f> Raw;
		if (!Small(Photo, PhotoSize, Raw)) return;
		OutGreen.SetNumUninitialized(N * N);
		for (int32 i = 0; i < N * N; ++i) OutGreen[i] = IsGreen(Raw[i]);
	}

	void Paint(const TArray<uint8>& Lot, const FPlace& Place, TArray<FColor>& Mask)
	{
		if (Lot.Num() != N * N || Mask.Num() != N * N || Place.Mapped.Num() != N * N) return;
		for (int32 i = 0; i < N * N; ++i)
		{
			FColor& M = Mask[i];
			if (!Lot[i] || M.A > 127 || M.B > 127) continue;          // water and sidewalks stay
			if ((M.R > 127 || M.G > 127) && !Place.Mapped[i]) continue; // so do mapped lawns, woods and beaches
			M = FColor(0, 255, 255, M.A);
		}
	}

	void FromMask(const TArray<FColor>& Mask, TArray<uint8>& OutLot)
	{
		OutLot.Init(0, N * N);
		if (Mask.Num() != N * N) return;
		for (int32 i = 0; i < N * N; ++i) OutLot[i] = Mask[i].G > 200 && Mask[i].B > 200;
	}

	int32 FadeCars(TArray<FColor>& Photo, int32 PhotoSize, const TArray<uint8>& Lot, double Px)
	{
		TArray<FVector3f> Raw;
		if (Lot.Num() != N * N || Px <= 0.0 || !Lot.Contains(1) || !Small(Photo, PhotoSize, Raw)) return 0;
		// The clean pavement round each spot: the smooth part of the lot, averaged over about 8 m (three box means).
		TArray<float> Lum, Mean, Sq, W;
		Lum.SetNumUninitialized(N * N);
		for (int32 i = 0; i < N * N; ++i) Lum[i] = (Raw[i].X + Raw[i].Y + Raw[i].Z) / 3.f;
		BoxMean(Lum, 2, Mean);
		TArray<float> Lum2 = Lum;
		for (float& V : Lum2) V *= V;
		BoxMean(Lum2, 2, Sq);
		TArray<float> Lot25;
		W.SetNumUninitialized(N * N);
		for (int32 i = 0; i < N * N; ++i) W[i] = Lot[i] && Sq[i] - Mean[i] * Mean[i] < 81.f ? 1.f : 0.f;
		const int32 Rb = FMath::Max(2, FMath::RoundToInt(8.0 / Px));
		auto Wide = [Rb](TArray<float>& V) { TArray<float> T; BoxMean(V, Rb, T); BoxMean(T, Rb, V); BoxMean(V, Rb, T); V = MoveTemp(T); };
		TArray<float> Clean[3], Ws = W;
		Wide(Ws);
		for (int32 c = 0; c < 3; ++c)
		{
			Clean[c].SetNumUninitialized(N * N);
			for (int32 i = 0; i < N * N; ++i) Clean[c][i] = Raw[i][c] * W[i];
			Wide(Clean[c]);
			for (int32 i = 0; i < N * N; ++i) Clean[c][i] = Ws[i] > 0.02f ? Clean[c][i] / Ws[i] : Raw[i][c];
		}
		// What stands out from it: darker, brighter or coloured.
		TArray<uint8> Odd, OnLot = Lot;
		Dilate(OnLot, 1); Erode(OnLot, 1);
		Odd.Init(0, N * N);
		for (int32 i = 0; i < N * N; ++i)
		{
			if (!OnLot[i] || Ws[i] <= 0.02f || IsGreen(Raw[i])) continue;
			const FVector3f M(Clean[0][i], Clean[1][i], Clean[2][i]), D = Raw[i] - M;
			const float Ml = (M.X + M.Y + M.Z) / 3.f, Dl = (D.X + D.Y + D.Z) / 3.f;
			Odd[i] = FMath::Abs(Dl) > FMath::Max(20.f, 0.16f * Ml) || FMath::Max3(FMath::Abs(D.X - Dl), FMath::Abs(D.Y - Dl), FMath::Abs(D.Z - Dl)) > 14.f;
		}
		Dilate(Odd, 1); Erode(Odd, 1);
		// A car or a row of them: wider than a painted line, no deeper than 6 m, and pavement nearly all round it.
		TArray<int32> Label, Count;
		const int32 Num = Pieces(Odd, Label, Count);
		TArray<uint8> Core = Odd, Deep = Odd, Wideish, Thick;
		Erode(Core, FMath::Max(1, FMath::RoundToInt(0.5 / Px)));
		Erode(Deep, FMath::Max(2, FMath::RoundToInt(3.0 / Px)));
		Wideish.Init(0, Num); Thick.Init(0, Num);
		TArray<int32> Ring, Paved;
		Ring.Init(0, Num); Paved.Init(0, Num);
		for (int32 y = 2; y < N - 2; ++y) for (int32 x = 2; x < N - 2; ++x)
		{
			const int32 i = y * N + x;
			if (Core[i]) Wideish[Label[i]] = 1;
			if (Deep[i]) Thick[Label[i]] = 1;
			if (Odd[i]) continue;
			int32 Seen[4] = { 0, 0, 0, 0 };
			const int32 At[4] = { i - 2, i + 2, i - 2 * N, i + 2 * N };
			for (int32 k = 0; k < 4; ++k)
			{
				const int32 Id = Label[At[k]];
				if (Id == 0 || Seen[0] == Id || Seen[1] == Id || Seen[2] == Id) continue;
				Seen[k] = Id;
				++Ring[Id];
				Paved[Id] += Lot[i];
			}
		}
		TArray<uint8> Car;
		Car.Init(0, N * N);
		TSet<int32> Faded;
		for (int32 i = 0; i < N * N; ++i)
		{
			const int32 Id = Label[i];
			if (Id == 0) continue;
			const double Area = Count[Id] * Px * Px;
			if (Area < 3.0 || Area > 450.0 || !Wideish[Id] || Thick[Id] || Paved[Id] < 0.66f * Ring[Id]) continue;
			Car[i] = 1;
			Faded.Add(Id);
		}
		if (Faded.IsEmpty()) return 0;
		// Their soft edge and the contact shadow: a pixel and a half more, feathered.
		Dilate(Car, 1);
		TArray<float> Alpha;
		BoxMean(Car, 1, Alpha);
		const int32 K = PhotoSize / N;
		ParallelFor(PhotoSize, [&](int32 y)
		{
			const int32 Yl = y / K;
			for (int32 x = 0; x < PhotoSize; ++x)
			{
				const int32 i = Yl * N + x / K;
				const float A = Alpha[i];
				if (A <= 0.f) continue;
				FColor& C = Photo[y * PhotoSize + x];
				// Asphalt is never one tone: a little of its own speckle (estimate).
				const float Speck = (static_cast<float>(Hash(x, y) & 255u) / 255.f - 0.5f) * 7.f;
				C.R = static_cast<uint8>(FMath::Clamp(FMath::Lerp(static_cast<float>(C.R), Clean[0][i] + Speck, A) + 0.5f, 0.f, 255.f));
				C.G = static_cast<uint8>(FMath::Clamp(FMath::Lerp(static_cast<float>(C.G), Clean[1][i] + Speck, A) + 0.5f, 0.f, 255.f));
				C.B = static_cast<uint8>(FMath::Clamp(FMath::Lerp(static_cast<float>(C.B), Clean[2][i] + Speck, A) + 0.5f, 0.f, 255.f));
			}
		});
		return Faded.Num();
	}

	void DrawBays(TArray<FColor>& Photo, int32 PhotoSize, double TileSizeM, const TArray<TArray<FVector2d>>& Rings, const TArray<uint8>& Lot)
	{
		if (Photo.Num() != PhotoSize * PhotoSize || Lot.Num() != N * N || TileSizeM <= 1.0) return;
		// US practice: bays 9 ft by 18 ft on both sides of a 24 ft aisle, 4 in lines (a 60 ft module; common zoning
		// figures, estimate). The rows lie along the lot's longest side.
		constexpr double Bay = 2.74, Depth = 5.49, Module = 18.29, Line = 0.10;
		const double Px = TileSizeM / PhotoSize;
		if (Px > 0.2) return; // a line would be a smear
		for (const TArray<FVector2d>& Ring : Rings)
		{
			if (Ring.Num() < 3) continue;
			FVector2d Along(1.0, 0.0), From = Ring[0] * TileSizeM;
			double Longest = 0.0;
			FBox2d Box(ForceInit);
			for (int32 i = 0; i < Ring.Num(); ++i)
			{
				const FVector2d A = Ring[i] * TileSizeM, B = Ring[(i + 1) % Ring.Num()] * TileSizeM;
				Box += A;
				if ((B - A).Size() > Longest) { Longest = (B - A).Size(); Along = (B - A) / Longest; From = A; }
			}
			if (Longest < 15.0 || Box.GetArea() < 400.0) continue; // too small for rows
			const FVector2d Across(-Along.Y, Along.X);
			const int32 X0 = FMath::Max(0, FMath::FloorToInt(Box.Min.X / Px)), X1 = FMath::Min(PhotoSize - 1, FMath::CeilToInt(Box.Max.X / Px));
			const int32 Y0 = FMath::Max(0, FMath::FloorToInt(Box.Min.Y / Px)), Y1 = FMath::Min(PhotoSize - 1, FMath::CeilToInt(Box.Max.Y / Px));
			for (int32 y = Y0; y <= Y1; ++y)
			{
				// The row's crossings of the outline: only inside this lot.
				TArray<double, TInlineAllocator<16>> Xs;
				const double Yc = (y + 0.5) * Px;
				for (int32 i = 0; i < Ring.Num(); ++i)
				{
					const FVector2d A = Ring[i] * TileSizeM, B = Ring[(i + 1) % Ring.Num()] * TileSizeM;
					if ((Yc >= A.Y) != (Yc >= B.Y)) Xs.Add(A.X + (Yc - A.Y) / (B.Y - A.Y) * (B.X - A.X));
				}
				Xs.Sort();
				for (int32 k = 0; k + 1 < Xs.Num(); k += 2)
				{
					for (int32 x = FMath::Max(X0, FMath::CeilToInt(Xs[k] / Px)); x <= FMath::Min(X1, FMath::FloorToInt(Xs[k + 1] / Px)); ++x)
					{
						const FVector2d D = FVector2d((x + 0.5) * Px, Yc) - From;
						const double V = FMath::Frac(FVector2d::DotProduct(D, Across) / Module) * Module;
						if (V > Depth && V < Module - Depth) continue; // the aisle
						const double U = FMath::Frac(FVector2d::DotProduct(D, Along) / Bay) * Bay;
						const double Off = FMath::Min(U, Bay - U);
						const float Cover = static_cast<float>(FMath::Clamp((0.5 * Line + 0.5 * Px - Off) / Px, 0.0, 1.0));
						if (Cover <= 0.f || !Lot[(y * N / PhotoSize) * N + x * N / PhotoSize]) continue;
						FColor& C = Photo[y * PhotoSize + x];
						const float A = 0.35f * Cover; // worn paint
						C.R = static_cast<uint8>(FMath::Lerp(static_cast<float>(C.R), 225.f, A));
						C.G = static_cast<uint8>(FMath::Lerp(static_cast<float>(C.G), 224.f, A));
						C.B = static_cast<uint8>(FMath::Lerp(static_cast<float>(C.B), 218.f, A));
					}
				}
			}
		}
	}
}
