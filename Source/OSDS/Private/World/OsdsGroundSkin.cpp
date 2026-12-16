// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsGroundSkin.h"

#include "Async/Async.h"
#include "Async/ParallelFor.h"
#include "Atlas/OsdsUserAgent.h"
#include "Containers/Ticker.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "HttpModule.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "Live/OsdsNeuralDetail.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "World/OsdsGeo.h"
#include "World/OsdsWorldResources.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsGroundSkin, Log, All);

static TAutoConsoleVariable<int32> CVarGroundSkin(TEXT("osds.World.GroundSkin"), 1,
	TEXT("1: the ground is drawn with the USDA's 0.3-0.6 m source photographs (NAIP). 0: with the blurred basemap, as before 4.0."));

namespace OsdsGroundSkin
{
	struct FJob
	{
		FIntPoint Tile = FIntPoint::ZeroValue;
		FString Path;
		int32 Tries = 0, LastService = -1; // under QueueLock
		FThreadSafeBool bDone = false;
		FCriticalSection Lock;
		TFunction<void()> Late;
	};

	constexpr int32 SizePx = 2048;

	static FString Url(const FIntPoint& Tile, int32 Service)
	{
		// Two public copies of the same photographs: the Geospatial Platform's answers in 2-3 s, the USGS one in 5-15 s.
		static const TCHAR* Hosts[2] = { TEXT("https://imagery.geoplatform.gov/iipp/rest/services/NAIP/NAIP_plus/ImageServer/exportImage"),
			TEXT("https://imagery.nationalmap.gov/arcgis/rest/services/USGSNAIPImagery/ImageServer/exportImage") };
		constexpr double Half = 20037508.342789244, TileM = 2.0 * Half / 65536.0;
		const double West = -Half + Tile.X * TileM, North = Half - Tile.Y * TileM;
		return FString::Printf(TEXT("%s?bbox=%.3f,%.3f,%.3f,%.3f&bboxSR=3857&imageSR=3857&size=%d,%d&format=jpg&compressionQuality=88&bandIds=0,1,2&interpolation=RSP_BilinearInterpolation&f=image"),
			Hosts[Service], West, North - TileM, West + TileM, North, SizePx, SizePx);
	}

	// One request at a time to each service: alone it is answered in 2-10 s, and nine together ran out of time (2026-12-15).
	static FCriticalSection QueueLock;
	static TArray<TSharedPtr<FJob, ESPMode::ThreadSafe>> Waiting; // in the streamer's order, the nearest tile first
	static bool Busy[2] = { false, false };
	static void Ask(const TSharedPtr<FJob, ESPMode::ThreadSafe>& Job, int32 Service);

	/** Ended: the service that has just answered, -1 for none. */
	static void Next(int32 Ended)
	{
		TSharedPtr<FJob, ESPMode::ThreadSafe> Go[2];
		{
			FScopeLock Guard(&QueueLock);
			if (Ended >= 0) Busy[Ended] = false;
			for (int32 s = 0; s < 2; ++s)
			{
				// A photograph one service could not give goes to the other.
				const int32 Pick = Busy[s] ? INDEX_NONE : Waiting.IndexOfByPredicate([s](const TSharedPtr<FJob, ESPMode::ThreadSafe>& J) { return J->Tries == 0 || J->LastService != s; });
				if (Pick == INDEX_NONE) continue;
				Go[s] = Waiting[Pick];
				Waiting.RemoveAt(Pick);
				Busy[s] = true;
			}
		}
		for (int32 s = 0; s < 2; ++s) if (Go[s].IsValid()) Ask(Go[s], s);
	}

	static void Done(const TSharedPtr<FJob, ESPMode::ThreadSafe>& Job)
	{
		TFunction<void()> Late;
		{
			FScopeLock Guard(&Job->Lock);
			Job->bDone = true;
			Late = MoveTemp(Job->Late);
			Job->Late = nullptr;
		}
		if (Late) Async(EAsyncExecution::ThreadPool, MoveTemp(Late));
	}

	static void Ask(const TSharedPtr<FJob, ESPMode::ThreadSafe>& Job, int32 Service)
	{
		Job->LastService = Service;
		++Job->Tries;
		const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
		Request->SetURL(Url(Job->Tile, Service));
		Request->SetVerb(TEXT("GET"));
		Request->SetHeader(TEXT("User-Agent"), OsdsUserAgent::Get());
		Request->SetTimeout(20.0f);
		Request->SetDelegateThreadPolicy(EHttpRequestDelegateThreadPolicy::CompleteOnHttpThread);
		Request->OnProcessRequestComplete().BindLambda([Job, Service](FHttpRequestPtr, FHttpResponsePtr Response, bool bConnected)
		{
			// The services report their errors as JSON with code 200: only a JPEG (FF D8) is kept. A frame with nothing
			// in it compresses to under 60 KB at this size; a desert is 250 KB and more.
			if (bConnected && Response.IsValid() && Response->GetResponseCode() == 200)
			{
				const TArray<uint8>& Body = Response->GetContent();
				if (Body.Num() > 60000 && Body[0] == 0xFF && Body[1] == 0xD8)
				{
					FFileHelper::SaveArrayToFile(Body, *Job->Path);
					Done(Job);
					Next(Service);
					return;
				}
			}
			if (Job->Tries < 3)
			{
				{
					FScopeLock Guard(&QueueLock);
					Waiting.Insert(Job, 0);
				}
				Next(Service);
				return;
			}
			UE_LOG(LogOsdsGroundSkin, Log, TEXT("Tile %d/%d: no source photograph; the basemap one stays"), Job->Tile.X, Job->Tile.Y);
			Done(Job);
			Next(Service);
		});
		Request->ProcessRequest();
	}

	TSharedPtr<FJob, ESPMode::ThreadSafe> Begin(const FIntPoint& Tile, const FString& CacheDir)
	{
		if (CVarGroundSkin.GetValueOnAnyThread() == 0 || CacheDir.IsEmpty()) return nullptr;
		double Lon, Lat;
		OsdsGeo::TileToLonLat(FVector2d(Tile.X + 0.5, Tile.Y + 0.5), Lon, Lat);
		if (Lat < 24.0 || Lat > 49.6 || Lon < -125.0 || Lon > -66.5) return nullptr; // the lower 48 states
		TSharedPtr<FJob, ESPMode::ThreadSafe> Job = MakeShared<FJob, ESPMode::ThreadSafe>();
		Job->Tile = Tile;
		Job->Path = FPaths::Combine(CacheDir, FString::Printf(TEXT("naip-%d-%d.jpg"), Tile.X, Tile.Y));
		if (IFileManager::Get().FileExists(*Job->Path)) { Job->bDone = true; return Job; }
		{
			FScopeLock Guard(&QueueLock);
			Waiting.Add(Job);
		}
		Next(-1);
		return Job;
	}

	bool IsPhotograph(const TArray<FColor>& Pixels)
	{
		if (Pixels.IsEmpty()) return false;
		int32 Empty = 0, All = 0;
		for (int32 i = 0; i < Pixels.Num(); i += 97)
		{
			const FColor& C = Pixels[i];
			++All;
			Empty += (C.R < 4 && C.G < 4 && C.B < 4) || (C.R > 252 && C.G > 252 && C.B > 252);
		}
		return Empty * 5 < All; // under a fifth of it black or white
	}

	void MatchColours(TArray<FColor>& Skin, int32 Size, const TArray<FColor>& Base, int32 BaseSize, float Share)
	{
		constexpr int32 N = 32;
		if (Size < N || BaseSize < N || Skin.Num() != Size * Size || Base.Num() != BaseSize * BaseSize) return;
		auto Means = [](const TArray<FColor>& P, int32 S, TArray<FVector3f>& Out)
		{
			Out.Init(FVector3f::ZeroVector, N * N);
			TArray<int32> Count;
			Count.Init(0, N * N);
			for (int32 y = 0; y < S; ++y)
			{
				for (int32 x = 0; x < S; ++x)
				{
					const int32 I = (y * N / S) * N + x * N / S;
					const FColor& C = P[y * S + x];
					Out[I] += FVector3f(C.R, C.G, C.B);
					++Count[I];
				}
			}
			for (int32 i = 0; i < N * N; ++i) Out[i] /= static_cast<float>(FMath::Max(Count[i], 1));
		};
		TArray<FVector3f> A, B, Gain;
		Means(Skin, Size, A);
		Means(Base, BaseSize, B);
		Gain.SetNum(N * N);
		for (int32 i = 0; i < N * N; ++i)
		{
			for (int32 c = 0; c < 3; ++c) Gain[i][c] = FMath::Pow(FMath::Clamp((B[i][c] + 4.f) / (A[i][c] + 4.f), 0.55f, 1.8f), Share);
		}
		ParallelFor(Size, [&](int32 y)
		{
			const float V = FMath::Clamp((y + 0.5f) * N / Size - 0.5f, 0.f, N - 1.f);
			const int32 Y0 = FMath::Min(static_cast<int32>(V), N - 2);
			for (int32 x = 0; x < Size; ++x)
			{
				const float U = FMath::Clamp((x + 0.5f) * N / Size - 0.5f, 0.f, N - 1.f);
				const int32 X0 = FMath::Min(static_cast<int32>(U), N - 2);
				const FVector3f G = FMath::Lerp(FMath::Lerp(Gain[Y0 * N + X0], Gain[Y0 * N + X0 + 1], U - X0),
					FMath::Lerp(Gain[(Y0 + 1) * N + X0], Gain[(Y0 + 1) * N + X0 + 1], U - X0), V - Y0);
				FColor& C = Skin[y * Size + x];
				C = FColor(static_cast<uint8>(FMath::Min(C.R * G.X + 0.5f, 255.f)), static_cast<uint8>(FMath::Min(C.G * G.Y + 0.5f, 255.f)), static_cast<uint8>(FMath::Min(C.B * G.Z + 0.5f, 255.f)), 255);
			}
		});
	}

	static bool Load(const FString& Path, const TArray<FColor>& Base, int32 BaseSize, TArray<FColor>& Out, int32& Size)
	{
		int32 W = 0, H = 0;
		if (!IFileManager::Get().FileExists(*Path) || !UOsdsWorldResources::DecodeImageFile(Path, Out, W, H) || W != H || W < 512 || !IsPhotograph(Out)) return false;
		// A third of the way (estimate): the source photograph's colours are the better ones (Daytona's striped green
		// tri-oval is brown in the basemap), and the pull softens a change of flight between two tiles.
		MatchColours(Out, W, Base, BaseSize, 0.33f);
		FOsdsNeuralDetail::UnsharpMask(Out, W, H, 0.5f); // the lens and the resampling took this much (estimate)
		Size = W;
		return true;
	}

	bool Finish(FJob& Job, double Seconds, TArray<FColor>& Pixels, int32& Width, int32& Height)
	{
		const double Until = FPlatformTime::Seconds() + Seconds;
		while (!Job.bDone && FPlatformTime::Seconds() < Until) FPlatformProcess::Sleep(0.02f);
		TArray<FColor> Skin;
		int32 Size = 0;
		if (!Job.bDone || Width != Height || !Load(Job.Path, Pixels, Width, Skin, Size)) return false;
		Pixels = MoveTemp(Skin);
		Width = Height = Size;
		return true;
	}

	bool IsDone(const FJob& Job) { return Job.bDone; }

	void WhenHere(const TSharedPtr<FJob, ESPMode::ThreadSafe>& Job, const FString& Key, const TArray<FColor>& Base, int32 BaseSize)
	{
		if (!Job.IsValid() || Base.Num() != BaseSize * BaseSize) return;
		TFunction<void()> Work = [Path = Job->Path, Key, Base, BaseSize]()
		{
			TArray<FColor> Skin;
			int32 Size = 0;
			const bool bRead = !IsEngineExitRequested() && Load(Path, Base, BaseSize, Skin, Size);
			UE_LOG(LogOsdsGroundSkin, Log, TEXT("%s: late photograph %s"), *Key, bRead ? TEXT("read") : TEXT("not usable"));
			if (!bRead) return;
			TSharedRef<TArray<TArray<FColor>>> Mips = MakeShared<TArray<TArray<FColor>>>();
			UOsdsWorldResources::BuildMipChain(Skin, Size, Size, true, *Mips);
			Pack(*Mips, Size, Size);
			AsyncTask(ENamedThreads::GameThread, [Mips, Key, Size]()
			{
				// The tile may still be on its way in: try until it is drawn, a minute at most.
				FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Mips, Key, Size, Tries = 0](float) mutable
				{
					const auto& Swap = FOsdsNeuralDetail::Get().OnEnhanced;
					if (Swap && Swap(Key, *Mips, Size, Size)) return false;
					if (++Tries < 120) return true;
					UE_LOG(LogOsdsGroundSkin, Log, TEXT("%s: no tile drew it within a minute"), *Key);
					return false;
				}), 0.5f);
			});
		};
		bool bNow = false;
		{
			FScopeLock Guard(&Job->Lock);
			if (Job->bDone) bNow = true;
			else Job->Late = MoveTemp(Work);
		}
		if (bNow) Async(EAsyncExecution::ThreadPool, MoveTemp(Work));
	}

	// ---- BC1

	static uint16 To565(const FVector3f& C)
	{
		return static_cast<uint16>((FMath::Clamp(FMath::RoundToInt(C.X * 31.f / 255.f), 0, 31) << 11) | (FMath::Clamp(FMath::RoundToInt(C.Y * 63.f / 255.f), 0, 63) << 5) | FMath::Clamp(FMath::RoundToInt(C.Z * 31.f / 255.f), 0, 31));
	}
	static FVector3f From565(uint16 V)
	{
		const int32 R = V >> 11, G = (V >> 5) & 63, B = V & 31;
		return FVector3f(static_cast<float>((R << 3) | (R >> 2)), static_cast<float>((G << 2) | (G >> 4)), static_cast<float>((B << 3) | (B >> 2)));
	}

	void PackBlock(const FColor In[16], uint8 Out[8])
	{
		// The ends are the block's darkest and lightest colours along its main direction (three power steps).
		FVector3f P[16], Mean = FVector3f::ZeroVector;
		for (int32 i = 0; i < 16; ++i) { P[i] = FVector3f(In[i].R, In[i].G, In[i].B); Mean += P[i] / 16.f; }
		FVector3f Axis(0.30f, 0.59f, 0.11f);
		for (int32 Step = 0; Step < 3; ++Step)
		{
			FVector3f Next = FVector3f::ZeroVector;
			for (const FVector3f& Q : P) Next += (Q - Mean) * FVector3f::DotProduct(Q - Mean, Axis);
			if (Next.SizeSquared() < 1e-3f) break;
			Axis = Next.GetUnsafeNormal();
		}
		float Lo = MAX_flt, Hi = -MAX_flt;
		for (const FVector3f& Q : P) { const float T = FVector3f::DotProduct(Q - Mean, Axis); Lo = FMath::Min(Lo, T); Hi = FMath::Max(Hi, T); }
		const float Inset = (Hi - Lo) / 32.f;
		uint16 C0 = To565(Mean + Axis * (Hi - Inset)), C1 = To565(Mean + Axis * (Lo + Inset));
		if (C0 < C1) Swap(C0, C1);
		uint32 Bits = 0;
		if (C0 != C1)
		{
			const FVector3f A = From565(C0), B = From565(C1);
			const FVector3f Pal[4] = { A, B, (A * 2.f + B) / 3.f, (A + B * 2.f) / 3.f };
			for (int32 i = 0; i < 16; ++i)
			{
				uint32 Best = 0;
				float Err = MAX_flt;
				for (uint32 k = 0; k < 4; ++k) { const float E = (P[i] - Pal[k]).SizeSquared(); if (E < Err) { Err = E; Best = k; } }
				Bits |= Best << (2 * i);
			}
		}
		Out[0] = C0 & 255; Out[1] = C0 >> 8; Out[2] = C1 & 255; Out[3] = C1 >> 8;
		for (int32 b = 0; b < 4; ++b) Out[4 + b] = (Bits >> (8 * b)) & 255;
	}

	void UnpackBlock(const uint8 In[8], FColor Out[16])
	{
		const FVector3f A = From565(static_cast<uint16>(In[0] | (In[1] << 8))), B = From565(static_cast<uint16>(In[2] | (In[3] << 8)));
		const FVector3f Pal[4] = { A, B, (A * 2.f + B) / 3.f, (A + B * 2.f) / 3.f };
		for (int32 i = 0; i < 16; ++i)
		{
			const FVector3f& C = Pal[(In[4 + i / 4] >> (2 * (i % 4))) & 3];
			Out[i] = FColor(static_cast<uint8>(C.X), static_cast<uint8>(C.Y), static_cast<uint8>(C.Z), 255);
		}
	}

	void Pack(TArray<TArray<FColor>>& Mips, int32 Width, int32 Height)
	{
		if (Width % 4 != 0 || Height % 4 != 0) return; // the card wants whole blocks in the largest picture
		int32 W = Width, H = Height;
		for (TArray<FColor>& Mip : Mips)
		{
			TArray<FColor> Packed;
			Packed.SetNumUninitialized(static_cast<int32>(PackedColours(W, H)));
			const int32 Bw = FMath::Max(1, (W + 3) / 4), Bh = FMath::Max(1, (H + 3) / 4);
			ParallelFor(Bh, [&](int32 by)
			{
				FColor Block[16];
				for (int32 bx = 0; bx < Bw; ++bx)
				{
					for (int32 i = 0; i < 16; ++i) Block[i] = Mip[FMath::Min(by * 4 + i / 4, H - 1) * W + FMath::Min(bx * 4 + i % 4, W - 1)];
					PackBlock(Block, reinterpret_cast<uint8*>(&Packed[(by * Bw + bx) * 2]));
				}
			}, Bh < 16 ? EParallelForFlags::ForceSingleThread : EParallelForFlags::None);
			Mip = MoveTemp(Packed);
			W = FMath::Max(1, W / 2);
			H = FMath::Max(1, H / 2);
		}
	}
}
