// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsGroundUpscale.h"

#include "Async/Async.h"
#include "Async/ParallelFor.h"
#include "Containers/Ticker.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "Live/OsdsNeuralDetail.h"
#include "Live/OsdsSavedPlaces.h"
#include "Misc/Compression.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "World/OsdsGroundLots.h"
#include "World/OsdsGroundSkin.h"
#include "World/OsdsWorldResources.h"

#include <atomic>

DEFINE_LOG_CATEGORY_STATIC(LogOsdsGroundUpscale, Log, All);

static TAutoConsoleVariable<int32> CVarGroundUpscale(TEXT("osds.Ground.Upscale"), 1,
	TEXT("1: the near ground photographs are made four times as sharp (about 0.11 m a pixel) by the graphics card while a place loads, and kept. 0: as they come. Tiles built after the change."));
static TAutoConsoleVariable<float> CVarGroundUpscaleSeconds(TEXT("osds.Ground.UpscaleSeconds"), 30.f,
	TEXT("The most seconds a first visit may load longer for osds.Ground.Upscale; the tiles that do not fit are done slowly in the drive. 0: none while loading."));

namespace OsdsGroundUpscale
{
	bool IsOn() { return CVarGroundUpscale.GetValueOnAnyThread() != 0; }
	double LimitSeconds() { return FMath::Clamp(static_cast<double>(CVarGroundUpscaleSeconds.GetValueOnAnyThread()), 0.0, 300.0); }

	// ---- the parts

	int32 PickNext(const TArray<FIntPoint>& Tiles, const FVector2d& Focus, const FVector2d& Ahead)
	{
		const FIntPoint Here(FMath::FloorToInt(Focus.X), FMath::FloorToInt(Focus.Y));
		int32 Best = INDEX_NONE;
		double BestScore = 0.0;
		for (int32 i = 0; i < Tiles.Num(); ++i)
		{
			const FVector2d C(Tiles[i].X + 0.5, Tiles[i].Y + 0.5);
			const double Score = Tiles[i] == Here ? -1.0 : 0.4 * FVector2d::Distance(C, Focus) + 0.6 * FVector2d::Distance(C, Ahead); // as OsdsGroundSkin::Around
			if (Best == INDEX_NONE || Score < BestScore) { Best = i; BestScore = Score; }
		}
		return Best;
	}

	bool Fits(double Elapsed, double Each, double Limit) { return Elapsed + Each <= Limit; }

	FString CacheName(const FIntPoint& Tile, int32 InVersion, bool bLots, int64 SourceBytes, int64 SourceTicks)
	{
		return FString::Printf(TEXT("ground4-v%d%s-%d-%d-%llx.bc1"), InVersion, bLots ? TEXT("l") : TEXT(""), Tile.X, Tile.Y, static_cast<unsigned long long>(SourceBytes ^ SourceTicks));
	}

	bool RunWindows(const TArray<FColor>& In, int32 W, int32 Pad, const FNetwork& Network, TArray<TArray<float>>& Out)
	{
		const int32 Core = W - 2 * Pad;
		if (In.Num() != Source * Source || Core <= 0 || Source % Core != 0) return false;
		const int32 N = Source / Core, Plane = W * W;
		Out.SetNum(N * N);
		TArray<float> Input;
		Input.SetNumUninitialized(3 * Plane);
		// Past the tile's edge the picture is mirrored.
		auto Mirror = [](int32 V) { V = FMath::Abs(V); return V < Source ? V : 2 * Source - 2 - V; };
		for (int32 i = 0; i < N * N; ++i)
		{
			const int32 X0 = (i % N) * Core - Pad, Y0 = (i / N) * Core - Pad;
			for (int32 y = 0; y < W; ++y)
			{
				const FColor* Row = &In[Mirror(Y0 + y) * Source];
				for (int32 x = 0; x < W; ++x)
				{
					const FColor& C = Row[Mirror(X0 + x)];
					const int32 I = y * W + x;
					Input[I] = C.R / 255.f;
					Input[Plane + I] = C.G / 255.f;
					Input[2 * Plane + I] = C.B / 255.f;
				}
			}
			Out[i].SetNumUninitialized(3 * Plane * Scale * Scale);
			if (!Network(Input, Out[i])) return false;
		}
		return true;
	}

	void JoinWindows(const TArray<TArray<float>>& Windows, int32 W, int32 Pad, TArray<FColor>& Out)
	{
		const int32 Core = (W - 2 * Pad) * Scale, N = Size / Core, Ow = W * Scale, P = Pad * Scale, Plane = Ow * Ow;
		// Two windows fade into each other over this much on each side of their border; the rest of the overlap holds
		// the network's own faults at a window's edge and is not used.
		const int32 Half = P / 2;
		Out.SetNumUninitialized(Size * Size);
		// For a row or a column: its window, the neighbour it fades into, and how much of that one.
		struct FAt { int32 A, B; float T; };
		TArray<FAt> At;
		At.SetNumUninitialized(Size);
		for (int32 v = 0; v < Size; ++v)
		{
			const int32 K = v / Core, R = v % Core;
			FAt Q{ K, K, 0.f };
			if (R < Half && K > 0) { Q.B = K - 1; Q.T = 0.5f - (R + 0.5f) / (2.f * Half); }
			else if (R >= Core - Half && K < N - 1) { Q.B = K + 1; Q.T = 0.5f - (Core - R - 0.5f) / (2.f * Half); }
			At[v] = Q;
		}
		ParallelFor(Size, [&](int32 y)
		{
			const FAt& Ay = At[y];
			for (int32 x = 0; x < Size; ++x)
			{
				const FAt& Ax = At[x];
				float C[3] = { 0.f, 0.f, 0.f };
				auto Add = [&](int32 Kx, int32 Ky, float Share)
				{
					const float* D = Windows[Ky * N + Kx].GetData() + (y - Ky * Core + P) * Ow + (x - Kx * Core + P);
					C[0] += Share * D[0];
					C[1] += Share * D[Plane];
					C[2] += Share * D[2 * Plane];
				};
				Add(Ax.A, Ay.A, (1.f - Ax.T) * (1.f - Ay.T));
				if (Ax.T > 0.f) Add(Ax.B, Ay.A, Ax.T * (1.f - Ay.T));
				if (Ay.T > 0.f) Add(Ax.A, Ay.B, (1.f - Ax.T) * Ay.T);
				if (Ax.T > 0.f && Ay.T > 0.f) Add(Ax.B, Ay.B, Ax.T * Ay.T);
				auto Byte = [](float V) { return static_cast<uint8>(V > 0.f ? FMath::Min(V * 255.f + 0.5f, 255.f) : 0.f); }; // not a number: 0
				Out[y * Size + x] = FColor(Byte(C[0]), Byte(C[1]), Byte(C[2]), 255);
			}
		});
	}

	/** In averaged down by K. */
	static void Average(const TArray<FColor>& In, int32 InSize, int32 K, TArray<FVector3f>& Out)
	{
		const int32 S = InSize / K;
		Out.SetNumUninitialized(S * S);
		ParallelFor(S, [&](int32 y)
		{
			for (int32 x = 0; x < S; ++x)
			{
				int32 R = 0, G = 0, B = 0;
				for (int32 dy = 0; dy < K; ++dy)
				{
					const FColor* Row = &In[(y * K + dy) * InSize + x * K];
					for (int32 dx = 0; dx < K; ++dx) { R += Row[dx].R; G += Row[dx].G; B += Row[dx].B; }
				}
				Out[y * S + x] = FVector3f(static_cast<float>(R), static_cast<float>(G), static_cast<float>(B)) / static_cast<float>(K * K);
			}
		});
	}

	FCheck Check(const TArray<FColor>& Out, const TArray<FColor>& In)
	{
		FCheck C;
		if (Out.Num() != Size * Size || In.Num() != Source * Source) return C;
		TArray<FVector3f> Down;
		Average(Out, Size, Scale, Down);
		constexpr int32 Cell = 32, N = Source / Cell; // about 15 m
		TArray<double> Sum;
		Sum.Init(0.0, N * N);
		ParallelFor(N, [&](int32 cy)
		{
			for (int32 y = cy * Cell; y < (cy + 1) * Cell; ++y) for (int32 x = 0; x < Source; ++x)
			{
				const FColor& A = In[y * Source + x];
				const FVector3f& B = Down[y * Source + x];
				Sum[cy * N + x / Cell] += (FMath::Abs(A.R - B.X) + FMath::Abs(A.G - B.Y) + FMath::Abs(A.B - B.Z)) / (3.0 * Cell * Cell);
			}
		});
		for (const double S : Sum) { C.Mean += S / (N * N); C.Worst = FMath::Max(C.Worst, S); }
		// The network smooths noise and sharpens edges, so it is never exact. Past these it has drifted in colour or
		// drawn something of its own (estimates).
		C.bOk = C.Mean <= 10.0 && C.Worst <= 30.0;
		return C;
	}

	void HoldTo(TArray<FColor>& Out, const TArray<FColor>& Truth, int32 TruthSize)
	{
		const int32 K = TruthSize > 0 ? Size / TruthSize : 0;
		if (K < 1 || K * TruthSize != Size || Truth.Num() != TruthSize * TruthSize || Out.Num() != Size * Size) return;
		const int32 S = TruthSize;
		// No halos and nothing invented: no pixel is lighter or darker than the photograph's 3 x 3 around it by more than
		// a little (12 of 255, estimate).
		TArray<FColor> Lo, Hi;
		Lo.SetNumUninitialized(S * S);
		Hi.SetNumUninitialized(S * S);
		ParallelFor(S, [&](int32 y)
		{
			for (int32 x = 0; x < S; ++x)
			{
				FColor A(255, 255, 255), B(0, 0, 0);
				for (int32 dy = -1; dy <= 1; ++dy) for (int32 dx = -1; dx <= 1; ++dx)
				{
					const FColor& C = Truth[FMath::Clamp(y + dy, 0, S - 1) * S + FMath::Clamp(x + dx, 0, S - 1)];
					A.R = FMath::Min(A.R, C.R); A.G = FMath::Min(A.G, C.G); A.B = FMath::Min(A.B, C.B);
					B.R = FMath::Max(B.R, C.R); B.G = FMath::Max(B.G, C.G); B.B = FMath::Max(B.B, C.B);
				}
				Lo[y * S + x] = A;
				Hi[y * S + x] = B;
			}
		});
		for (int32 Pass = 0; Pass < 3; ++Pass)
		{
			TArray<FVector3f> Off;
			Average(Out, Size, K, Off);
			for (int32 i = 0; i < S * S; ++i) Off[i] = FVector3f(Truth[i].R, Truth[i].G, Truth[i].B) - Off[i];
			// The first passes spread the difference smoothly; the last makes every block's mean right.
			const bool bLast = Pass == 2;
			ParallelFor(Size, [&](int32 y)
			{
				const float V = FMath::Clamp((y + 0.5f) / K - 0.5f, 0.f, S - 1.f);
				const int32 Y0 = FMath::Min(static_cast<int32>(V), S - 2);
				const float Fy = V - Y0;
				for (int32 x = 0; x < Size; ++x)
				{
					const int32 b = (y / K) * S + x / K;
					FVector3f D = Off[b];
					if (!bLast)
					{
						const float U = FMath::Clamp((x + 0.5f) / K - 0.5f, 0.f, S - 1.f);
						const int32 X0 = FMath::Min(static_cast<int32>(U), S - 2);
						const float Fx = U - X0;
						const FVector3f* R0 = &Off[Y0 * S + X0];
						const FVector3f* R1 = R0 + S;
						D = (R0[0] * (1.f - Fx) + R0[1] * Fx) * (1.f - Fy) + (R1[0] * (1.f - Fx) + R1[1] * Fx) * Fy;
					}
					FColor& C = Out[y * Size + x];
					auto One = [bLast](uint8 Now, float Add, uint8 L, uint8 H)
					{
						const float Next = Now + Add;
						return static_cast<uint8>(FMath::Clamp(bLast ? Next : FMath::Clamp(Next, L - 12.f, H + 12.f), 0.f, 255.f) + 0.49f);
					};
					C.R = One(C.R, D.X, Lo[b].R, Hi[b].R);
					C.G = One(C.G, D.Y, Lo[b].G, Hi[b].G);
					C.B = One(C.B, D.Z, Lo[b].B, Hi[b].B);
				}
			});
		}
	}

	void MakeMips(TArray<FColor>&& Pixels, int32 InSize, TArray<TArray<FColor>>& Mips)
	{
		// Averaged as light, as UOsdsWorldResources::BuildMipChain does, on all threads.
		struct FTables
		{
			float ToLight[256];
			uint8 ToByte[4097]; // by the square root of the light: fine steps in the dark
			FTables()
			{
				for (int32 i = 0; i < 256; ++i) ToLight[i] = FLinearColor(FColor(static_cast<uint8>(i), 0, 0)).R;
				for (int32 i = 0; i <= 4096; ++i) ToByte[i] = FLinearColor(FMath::Square(i / 4096.f), 0.f, 0.f).ToFColor(true).R;
			}
		};
		static const FTables T;
		Mips.Reset();
		Mips.Add(MoveTemp(Pixels));
		for (int32 W = InSize; W > 1; W /= 2)
		{
			const int32 H = W / 2;
			TArray<FColor> Next;
			Next.SetNumUninitialized(H * H);
			const TArray<FColor>& L = Mips.Last();
			ParallelFor(H, [&](int32 y)
			{
				const FColor* A = &L[2 * y * W];
				const FColor* B = A + W;
				auto Mean = [](uint8 P, uint8 Q, uint8 R, uint8 S)
				{
					const float Light = (T.ToLight[P] + T.ToLight[Q] + T.ToLight[R] + T.ToLight[S]) * 0.25f;
					return T.ToByte[FMath::Min(4096, static_cast<int32>(FMath::Sqrt(Light) * 4096.f + 0.5f))];
				};
				for (int32 x = 0; x < H; ++x)
				{
					const FColor &P = A[2 * x], &Q = A[2 * x + 1], &R = B[2 * x], &S = B[2 * x + 1];
					Next[y * H + x] = FColor(Mean(P.R, Q.R, R.R, S.R), Mean(P.G, Q.G, R.G, S.G), Mean(P.B, Q.B, R.B, S.B), 255);
				}
			}, H < 64 ? EParallelForFlags::ForceSingleThread : EParallelForFlags::None);
			Mips.Add(MoveTemp(Next));
		}
		OsdsGroundSkin::Pack(Mips, InSize, InSize);
	}

	// ---- one tile

	struct FReady
	{
		TArray<FColor> Small, Truth;
		int32 TruthSize = 0;
		bool bOk = false;
	};

	/** The photographs as the network and the check want them: pulled to the basemap's colours, no cars on the lots. */
	static void Prepare(const FSource& Job, FReady& R)
	{
		if (Job.Wanted && !Job.Wanted()) return;
		auto Read = [&Job](const FString& Path, int32 Want, TArray<FColor>& Out)
		{
			int32 W = 0, H = 0;
			if (Path.IsEmpty() || !IFileManager::Get().FileExists(*Path) || !UOsdsWorldResources::DecodeImageFile(Path, Out, W, H) || W != Want || H != Want || !OsdsGroundSkin::IsPhotograph(Out)) return false;
			OsdsGroundSkin::MatchColours(Out, W, Job.Base, Job.BaseSize, Job.Pull);
			if (Job.Lot.Num() > 0) OsdsGroundLots::FadeCars(Out, W, Job.Lot, Job.SideM / OsdsGroundLots::Size);
			return true;
		};
		if (Read(Job.Sharp, 2 * Source, R.Truth))
		{
			R.TruthSize = 2 * Source;
			FOsdsNeuralDetail::Downsample(R.Truth, 2 * Source, 2 * Source, 2, R.Small);
			R.bOk = true;
		}
		else if (Read(Job.Small, Source, R.Small))
		{
			R.Truth = R.Small;
			R.TruthSize = Source;
			R.bOk = true;
		}
	}

	static FCheck Finish(const FSource& Job, const FReady& R, TArray<FColor>& Picture)
	{
		const FCheck C = Check(Picture, R.Small);
		if (!C.bOk) return C;
		HoldTo(Picture, R.Truth, R.TruthSize);
		if (Job.Bays.Num() > 0 && Job.Lot.Num() > 0) OsdsGroundLots::DrawBays(Picture, Size, Job.SideM, Job.Bays, Job.Lot);
		return C;
	}

	bool MakeNow(const FSource& Job, const FNetwork& Network, int32 W, int32 Pad, TArray<FColor>& OutBefore, TArray<FColor>& OutAfter, FCheck& OutCheck)
	{
		FReady R;
		Prepare(Job, R);
		TArray<TArray<float>> Windows;
		if (!R.bOk || !RunWindows(R.Small, W, Pad, Network, Windows)) return false;
		JoinWindows(Windows, W, Pad, OutAfter);
		OutCheck = Finish(Job, R, OutAfter);
		OutBefore = MoveTemp(R.Truth);
		return OutCheck.bOk;
	}

	// ---- kept pictures

	static FString PathFor(const FIntPoint& Tile, const FString& SourceFile)
	{
		const FFileStatData Stat = IFileManager::Get().GetStatData(*SourceFile);
		return Stat.bIsValid ? FPaths::ProjectSavedDir() / TEXT("NeuralDetail") / CacheName(Tile, Version, OsdsGroundLots::IsOn(), Stat.FileSize, Stat.ModificationTime.GetTicks()) : FString();
	}

	constexpr uint32 Magic = 0x3447534Fu; // "OSG4"

	static void Save(const FString& Path, const TArray<TArray<FColor>>& Mips)
	{
		TArray<uint8> Raw, Out;
		for (const TArray<FColor>& Mip : Mips) Raw.Append(reinterpret_cast<const uint8*>(Mip.GetData()), Mip.Num() * sizeof(FColor));
		int32 Packed = FCompression::CompressMemoryBound(NAME_Oodle, Raw.Num(), COMPRESS_BiasSpeed);
		Out.SetNumUninitialized(8 + Packed);
		if (!FCompression::CompressMemory(NAME_Oodle, Out.GetData() + 8, Packed, Raw.GetData(), Raw.Num(), COMPRESS_BiasSpeed)) return;
		const uint32 Head[2] = { Magic, static_cast<uint32>(Raw.Num()) };
		FMemory::Memcpy(Out.GetData(), Head, 8);
		Out.SetNum(8 + Packed);
		// Under another name until it is whole: a game closed here leaves no half picture.
		const FString Temp = Path + FString::Printf(TEXT(".%u.tmp"), FPlatformProcess::GetCurrentProcessId());
		if (!FFileHelper::SaveArrayToFile(Out, *Temp) || !IFileManager::Get().Move(*Path, *Temp, true)) IFileManager::Get().Delete(*Temp);
	}

	static bool Read(const FString& Path, TArray<TArray<FColor>>& Mips)
	{
		TArray<uint8> File, Raw;
		if (!IFileManager::Get().FileExists(*Path) || !FFileHelper::LoadFileToArray(File, *Path) || File.Num() < 16) return false;
		uint32 Head[2];
		FMemory::Memcpy(Head, File.GetData(), 8);
		int64 Want = 0;
		for (int32 W = Size; W > 0; W /= 2) Want += OsdsGroundSkin::PackedColours(W, W) * sizeof(FColor);
		if (Head[0] != Magic || Head[1] != Want) return false;
		Raw.SetNumUninitialized(static_cast<int32>(Want));
		if (!FCompression::UncompressMemory(NAME_Oodle, Raw.GetData(), Raw.Num(), File.GetData() + 8, File.Num() - 8)) return false;
		Mips.Reset();
		int64 At = 0;
		for (int32 W = Size; W > 0; W /= 2)
		{
			TArray<FColor>& Mip = Mips.AddDefaulted_GetRef();
			Mip.SetNumUninitialized(static_cast<int32>(OsdsGroundSkin::PackedColours(W, W)));
			FMemory::Memcpy(Mip.GetData(), Raw.GetData() + At, Mip.Num() * sizeof(FColor));
			At += Mip.Num() * sizeof(FColor);
		}
		return true;
	}

	// A picture is 11 MB; the rest is the room Windows and the frame want (estimate).
	constexpr int64 RoomToShow = 700ll << 20;

	bool LoadSaved(const FSource& Job, TArray<TArray<FColor>>& Mips, int32& OutSize)
	{
		if (!IsOn()) return false;
		for (const FString& File : { Job.Sharp, Job.Small })
		{
			const FString Path = PathFor(Job.Tile, File);
			if (Path.IsEmpty() || !Read(Path, Mips)) continue;
			OsdsSavedPlaces::Touch(Path);
			OutSize = Size;
			if (FOsdsNeuralDetail::FreeVideoMemory() < RoomToShow)
			{
				Mips.RemoveAt(0);
				OutSize = Size / 2;
			}
			return true;
		}
		return false;
	}

	// ---- the worker

	namespace
	{
		using FJobPtr = TSharedPtr<FSource, ESPMode::ThreadSafe>;

		FCriticalSection Lock;
		TArray<FJobPtr> Waiting;
		FVector2d FocusAt = FVector2d::ZeroVector, AheadAt = FVector2d::ZeroVector;
		bool bRunning = false;
		int32 Working = 0;                     // under way: on the card or before or behind it
		double ClockFrom = 0.0;                // 0: the roads are still loading, which costs nothing extra
		std::atomic<int32> Done{ 0 };
		std::atomic<double> Each{ 1.5 };       // one tile, measured as it goes (first guess: estimate)
		std::atomic<bool> bNoCard{ false };
		constexpr int32 MaxWaiting = 64;

		bool IsFree() { return FOsdsNeuralDetail::Get().bFrameIsFree; }
		/** Under Lock. */
		bool TimeLeft() { return ClockFrom <= 0.0 || Fits(FPlatformTime::Seconds() - ClockFrom, Each, LimitSeconds()); }
		double Far(const FIntPoint& Tile) { return FVector2d::Distance(FVector2d(Tile.X + 0.5, Tile.Y + 0.5), FocusAt); }

		/** Under Lock. In the drive only tiles close by: the CPU is slow, and one far off may never be seen. */
		FJobPtr Take(bool bDriving)
		{
			Waiting.RemoveAll([](const FJobPtr& J) { return J->Wanted && !J->Wanted(); }); // the tile draws a state's photograph by now, or is gone
			TArray<FIntPoint> Tiles;
			for (const FJobPtr& J : Waiting) Tiles.Add(J->Tile);
			const int32 i = PickNext(Tiles, FocusAt, AheadAt);
			if (i == INDEX_NONE || (bDriving && Far(Tiles[i]) > 3.0)) return nullptr;
			const FJobPtr J = Waiting[i];
			Waiting.RemoveAt(i);
			++Working;
			return J;
		}

		void Show(const FJobPtr& Job, const TSharedRef<TArray<TArray<FColor>>>& Mips)
		{
			AsyncTask(ENamedThreads::GameThread, [Job, Mips]()
			{
				// The tile may still be on its way in: try until it is drawn, two minutes at most.
				FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Job, Mips, Tries = 0](float) mutable
				{
					if (Job->Wanted && !Job->Wanted()) return false;
					const auto& Swap = FOsdsNeuralDetail::Get().OnEnhanced;
					if (Swap && Swap(Job->Key, *Mips, Size, Size))
					{
						if (Job->OnDrawn) Job->OnDrawn();
						return false;
					}
					return ++Tries < 480;
				}), 0.25f);
			});
		}

		void Ended()
		{
			FScopeLock Guard(&Lock);
			--Working;
			++Done;
		}

		void Run()
		{
			FOsdsNeuralDetail& Neural = FOsdsNeuralDetail::Get();
			constexpr int32 W = FOsdsNeuralDetail::BigWindow, Pad = FOsdsNeuralDetail::BigPad;
			struct FNext
			{
				FJobPtr Job;
				TSharedPtr<FReady, ESPMode::ThreadSafe> Ready;
				TFuture<void> Prepared;
			};
			TArray<FNext> Ahead;            // read and coloured while the card works on the one before
			TArray<TFuture<void>> Behind;   // checked, packed and saved while the card works on the one after
			auto GiveBack = [&Ahead]()
			{
				for (FNext& N : Ahead) N.Prepared.Wait();
				FScopeLock Guard(&Lock);
				for (FNext& N : Ahead) { Waiting.Add(N.Job); --Working; }
				Ahead.Reset();
			};
			double CardFrom = 0.0;
			int32 CardTiles = 0;
			while (!Neural.IsStopping())
			{
				const bool bFree = IsFree();
				bool bCard = bFree && Neural.HasGpu() && !bNoCard;
				if (bCard && !Neural.OpenBig())
				{
					bNoCard = true; // for this run of the game: no room, or the card refused it
					bCard = false;
				}
				if (!bFree) Neural.CloseBig();
				bool bTime = true;
				{
					FScopeLock Guard(&Lock);
					bTime = TimeLeft();
				}
				if (bFree && (!bCard || !bTime))
				{
					// Nothing more fits while the place loads: until the drive starts, or another place does.
					GiveBack();
					CardTiles = 0;
					{
						FScopeLock Guard(&Lock);
						if (Waiting.IsEmpty()) break;
					}
					FPlatformProcess::Sleep(0.05f);
					continue;
				}
				// Two ready at a time keeps the card busy.
				while (Ahead.Num() < (bCard ? 2 : 1))
				{
					FNext N;
					{
						FScopeLock Guard(&Lock);
						N.Job = Take(!bFree);
					}
					if (!N.Job.IsValid()) break;
					N.Ready = MakeShared<FReady, ESPMode::ThreadSafe>();
					N.Prepared = Async(EAsyncExecution::ThreadPool, [Job = N.Job, Ready = N.Ready]() { Prepare(*Job, *Ready); });
					Ahead.Add(MoveTemp(N));
				}
				if (Ahead.IsEmpty()) break;
				FNext N = MoveTemp(Ahead[0]);
				Ahead.RemoveAt(0);
				if (CardTiles == 0) CardFrom = FPlatformTime::Seconds();
				N.Prepared.Wait();
				if (!N.Ready->bOk)
				{
					Ended();
					continue;
				}
				if (Behind.Num() >= 2)
				{
					Behind[0].Wait();
					Behind.RemoveAt(0);
				}
				const double Start = FPlatformTime::Seconds();
				const TSharedRef<TArray<TArray<float>>, ESPMode::ThreadSafe> Windows = MakeShared<TArray<TArray<float>>, ESPMode::ThreadSafe>();
				const TSharedRef<TArray<FColor>, ESPMode::ThreadSafe> Picture = MakeShared<TArray<FColor>, ESPMode::ThreadSafe>();
				bool bRan = false;
				if (bCard)
				{
					bRan = RunWindows(N.Ready->Small, W, Pad, [&Neural](const TArray<float>& In, TArray<float>& Out) { return Neural.RunBig(In, Out); }, *Windows);
					if (!bRan) bNoCard = true;
				}
				else
				{
					int32 Ow = 0, Oh = 0;
					double Seconds = 0.0;
					bRan = Neural.Upscale(N.Ready->Small, Source, Source, *Picture, Ow, Oh, Seconds, Scale) && Ow == Size && Oh == Size;
				}
				if (!bRan)
				{
					Ended();
					continue;
				}
				const double Took = FPlatformTime::Seconds() - Start;
				Behind.Add(Async(EAsyncExecution::ThreadPool, [Job = N.Job, Ready = N.Ready, Windows, Picture, Took, bCard]()
				{
					const double From = FPlatformTime::Seconds();
					if (bCard) JoinWindows(*Windows, FOsdsNeuralDetail::BigWindow, FOsdsNeuralDetail::BigPad, *Picture);
					Windows->Empty();
					const FCheck C = Finish(*Job, *Ready, *Picture);
					if (!C.bOk || FOsdsNeuralDetail::Get().IsStopping())
					{
						UE_LOG(LogOsdsGroundUpscale, Log, TEXT("Tile %d/%d: not kept, %.1f of 255 from its photograph (worst cell %.1f)"), Job->Tile.X, Job->Tile.Y, C.Mean, C.Worst);
						Ended();
						return;
					}
					const TSharedRef<TArray<TArray<FColor>>> Mips = MakeShared<TArray<TArray<FColor>>>();
					MakeMips(MoveTemp(*Picture), Size, *Mips);
					const FString Path = PathFor(Job->Tile, Ready->TruthSize > Source ? Job->Sharp : Job->Small);
					if (!Path.IsEmpty()) Save(Path, *Mips);
					UE_LOG(LogOsdsGroundUpscale, Log, TEXT("Tile %d/%d: 4096 px, %.2f s on the %s and %.2f s behind it, %.1f of 255 from its photograph before the correction"), Job->Tile.X, Job->Tile.Y,
						Took, bCard ? TEXT("card") : TEXT("CPU"), FPlatformTime::Seconds() - From, C.Mean);
					Show(Job, Mips);
					Ended();
				}));
				if (bCard)
				{
					++CardTiles;
					Each = (FPlatformTime::Seconds() - CardFrom) / CardTiles + 0.5; // half a second to finish the last ones (estimate)
				}
			}
			GiveBack();
			for (TFuture<void>& F : Behind) F.Wait();
			Neural.CloseBig();
		}

		void Kick()
		{
			{
				FScopeLock Guard(&Lock);
				if (bRunning || Waiting.IsEmpty() || FOsdsNeuralDetail::Get().IsStopping()) return;
				bRunning = true;
			}
			Async(EAsyncExecution::Thread, []()
			{
				Run();
				FScopeLock Guard(&Lock);
				bRunning = false;
			});
		}
	}

	void Offer(FSource&& Job)
	{
		if (!IsOn() || !FOsdsNeuralDetail::Get().IsReady()) return;
		{
			FScopeLock Guard(&Lock);
			Waiting.RemoveAll([&Job](const FJobPtr& J) { return J->Tile == Job.Tile; });
			Waiting.Add(MakeShared<FSource, ESPMode::ThreadSafe>(MoveTemp(Job)));
			// The farthest goes when there are too many (the car left it behind).
			while (Waiting.Num() > MaxWaiting)
			{
				int32 Last = 0;
				for (int32 i = 1; i < Waiting.Num(); ++i) if (Far(Waiting[i]->Tile) > Far(Waiting[Last]->Tile)) Last = i;
				Waiting.RemoveAt(Last);
			}
		}
		Kick();
	}

	void SetFocus(const FVector2d& Focus, const FVector2d& Ahead)
	{
		bool bMoved = false;
		{
			FScopeLock Guard(&Lock);
			bMoved = FMath::FloorToInt(Focus.X) != FMath::FloorToInt(FocusAt.X) || FMath::FloorToInt(Focus.Y) != FMath::FloorToInt(FocusAt.Y);
			FocusAt = Focus;
			AheadAt = Ahead;
			if (!IsFree()) ClockFrom = 0.0; // driving: the next place has its own clock
		}
		if (bMoved) Kick();
	}

	void StartClock()
	{
		FScopeLock Guard(&Lock);
		ClockFrom = FPlatformTime::Seconds();
	}

	int32 NumWaiting()
	{
		if (!IsOn() || bNoCard || !FOsdsNeuralDetail::Get().HasGpu()) return 0;
		FScopeLock Guard(&Lock);
		int32 Wanted = 0;
		for (const FJobPtr& J : Waiting) Wanted += !J->Wanted || J->Wanted();
		return Working + (TimeLeft() ? Wanted : 0);
	}

	int32 NumDone() { return Done; }
	double SecondsEach() { return Each; }
}
