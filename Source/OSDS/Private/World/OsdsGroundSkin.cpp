// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsGroundSkin.h"

#include "Async/Async.h"
#include "Async/ParallelFor.h"
#include "Atlas/OsdsHostPause.h"
#include "Atlas/OsdsUserAgent.h"
#include "Containers/Ticker.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "HttpModule.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "Live/OsdsNeuralDetail.h"
#include "Live/OsdsSavedPlaces.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "World/OsdsGeo.h"
#include "World/OsdsWorldResources.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsGroundSkin, Log, All);

static TAutoConsoleVariable<int32> CVarGroundSkin(TEXT("osds.World.GroundSkin"), 1,
	TEXT("1: the ground is drawn with the USDA's 0.3-0.6 m source photographs (NAIP). 0: with the blurred basemap, as before 4.0."));

namespace OsdsGroundSkin
{
	// Two pictures of a tile: 1024 px (0.45 m a pixel, about 0.8 s), then 2048 px (about 2.5 s) over it.
	constexpr int32 SizePx[2] = { 1024, 2048 };

	struct FJob
	{
		FIntPoint Tile = FIntPoint::ZeroValue;
		FString Dir;
		FThreadSafeCounter Have;    // 0 none, 1 the 1024 px picture, 2 the 2048 px one
		FThreadSafeBool bGivenUp = false;
		FThreadSafeCounter Applied; // the best one handed to a drawn tile
		// Under QueueLock:
		int32 Fails = 0, LastService = -1;
		double RetryAt = 0.0;       // a given-up tile is not asked for again before this
		bool bAsking = false;
		int32 Drawn = 0;            // what the tile showed when it was built
		TFunction<void(int32)> Late;

		FString Path(int32 Level) const { return FPaths::Combine(Dir, FString::Printf(TEXT("%s-%d-%d.jpg"), Level == 2 ? TEXT("naip") : TEXT("naip1k"), Tile.X, Tile.Y)); }
		bool IsOver() const { return bGivenUp || Have.GetValue() >= 2; }
	};

	const TCHAR* ServiceUrl(int32 Service)
	{
		// Two public copies of the same photographs: the Geospatial Platform's answers 1024 px in 0.8 s and 2048 px
		// in 2.5 s, the USGS one in about 20 s at either size (one Iowa tile each, 2026-12-16).
		static const TCHAR* Hosts[2] = { TEXT("https://imagery.geoplatform.gov/iipp/rest/services/NAIP/NAIP_plus/ImageServer/exportImage"),
			TEXT("https://imagery.nationalmap.gov/arcgis/rest/services/USGSNAIPImagery/ImageServer/exportImage") };
		return Hosts[Service];
	}

	static FString Url(const FIntPoint& Tile, int32 Service, int32 Size)
	{
		constexpr double Half = 20037508.342789244, TileM = 2.0 * Half / 65536.0;
		const double West = -Half + Tile.X * TileM, North = Half - Tile.Y * TileM;
		return FString::Printf(TEXT("%s?bbox=%.3f,%.3f,%.3f,%.3f&bboxSR=3857&imageSR=3857&size=%d,%d&format=jpg&compressionQuality=88&bandIds=0,1,2&interpolation=RSP_BilinearInterpolation&f=image"),
			ServiceUrl(Service), West, North - TileM, West + TileM, North, Size, Size);
	}

	// One request at a time to each service: alone it is answered in 2-10 s, and nine together ran out of time (2026-12-15).
	static FCriticalSection QueueLock;
	static TMap<FIntPoint, TSharedPtr<FJob, ESPMode::ThreadSafe>> Jobs;
	static TArray<TSharedPtr<FJob, ESPMode::ThreadSafe>> Order; // the nearest tile first
	static bool Busy[2] = { false, false };
	// Sea tiles and a service that is down: three tries, then nothing for two minutes (estimate: polite enough).
	constexpr double RetrySeconds = 120.0;
	static bool bHeld = false;   // tests: nothing is sent
	static double Skipped = 0.0; // tests: seconds added to the clock
	static double Clock() { return FPlatformTime::Seconds() + Skipped; }
	static void Ask(const TSharedPtr<FJob, ESPMode::ThreadSafe>& Job, int32 Service, int32 Level);

	/** The next picture for a service (under QueueLock); Level says which. bAlone: the other service asked us to wait, so this one does all. */
	static TSharedPtr<FJob, ESPMode::ThreadSafe> Pick(int32 Service, bool bAlone, int32& Level)
	{
		TSharedPtr<FJob, ESPMode::ThreadSafe> Best;
		int32 BestKey = MAX_int32;
		for (int32 i = 0; i < Order.Num(); ++i)
		{
			const TSharedPtr<FJob, ESPMode::ThreadSafe>& J = Order[i];
			if (J->bAsking || J->IsOver() || (!bAlone && J->Fails > 0 && J->LastService == Service)) continue;
			const int32 Want = J->Have.GetValue() + 1;
			// A near tile's sharp picture comes before a far tile's first one. The slow service works from the far
			// end, so the nearest tiles never wait on it; it takes first what the other one could not give.
			int32 Key = i + (Want == 2 ? 4 : 0);
			if (Service == 1 && !bAlone) Key = J->Fails > 0 ? Key - 1000 : -Key;
			if (Key < BestKey) { BestKey = Key; Best = J; Level = Want; }
		}
		return Best;
	}

	/** Ended: the service that has just answered, -1 for none. */
	static void Next(int32 Ended)
	{
		TSharedPtr<FJob, ESPMode::ThreadSafe> Go[2];
		int32 Level[2] = { 1, 1 };
		const bool bWaits[2] = { OsdsHostPause::IsPaused(ServiceUrl(0)), OsdsHostPause::IsPaused(ServiceUrl(1)) };
		{
			FScopeLock Guard(&QueueLock);
			if (Ended >= 0) Busy[Ended] = false;
			if (bHeld) return;
			for (int32 s = 0; s < 2; ++s)
			{
				if (Busy[s] || bWaits[s]) continue;
				Go[s] = Pick(s, bWaits[1 - s], Level[s]);
				if (!Go[s].IsValid()) continue;
				Go[s]->bAsking = true;
				Go[s]->LastService = s;
				Busy[s] = true;
			}
		}
		for (int32 s = 0; s < 2; ++s) if (Go[s].IsValid()) Ask(Go[s], s, Level[s]);
	}

	/** A request has ended: the drawn tile gets the picture if it is a better one. */
	void Answered(const TSharedPtr<FJob, ESPMode::ThreadSafe>& Job, int32 Level, bool bOk, bool bRefused)
	{
		TFunction<void(int32)> Late;
		int32 Have = 0;
		{
			FScopeLock Guard(&QueueLock);
			Job->bAsking = false;
			if (bOk) { Job->Have.Set(FMath::Max(Job->Have.GetValue(), Level)); Job->Fails = 0; Job->bGivenUp = false; }
			else if (!bRefused && ++Job->Fails >= 3) { Job->bGivenUp = true; Job->RetryAt = Clock() + RetrySeconds; }
			Have = Job->Have.GetValue();
			if (Job->Late && Have > Job->Drawn) { Job->Drawn = Have; Late = Job->Late; }
			if (Have >= 2) Job->Late = nullptr; // a given-up tile keeps it for the retry
		}
		if (Late) Async(EAsyncExecution::ThreadPool, [Late = MoveTemp(Late), Have]() { Late(Have); });
	}

	static void Ask(const TSharedPtr<FJob, ESPMode::ThreadSafe>& Job, int32 Service, int32 Level)
	{
		const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
		Request->SetURL(Url(Job->Tile, Service, SizePx[Level - 1]));
		Request->SetVerb(TEXT("GET"));
		Request->SetHeader(TEXT("User-Agent"), OsdsUserAgent::Get());
		Request->SetTimeout(Service == 0 ? 20.0f : 40.0f);
		Request->SetDelegateThreadPolicy(EHttpRequestDelegateThreadPolicy::CompleteOnHttpThread);
		Request->OnProcessRequestComplete().BindLambda([Job, Service, Level](FHttpRequestPtr, FHttpResponsePtr Response, bool bConnected)
		{
			// The services report their errors as JSON with code 200: only a JPEG (FF D8) is kept. A frame with nothing
			// in it compresses to under 60 KB at 2048 px (15 KB at 1024); a desert is 250 KB and more.
			bool bOk = false;
			if (bConnected && Response.IsValid() && Response->GetResponseCode() == 200)
			{
				const TArray<uint8>& Body = Response->GetContent();
				bOk = Body.Num() > (Level == 2 ? 60000 : 15000) && Body[0] == 0xFF && Body[1] == 0xD8 && FFileHelper::SaveArrayToFile(Body, *Job->Path(Level));
			}
			const FString Address = ServiceUrl(Service);
			const bool bRefused = OsdsHostPause::Heard(Address, Response);
			Answered(Job, Level, bOk, bRefused);
			if (!bOk && Job->bGivenUp) UE_LOG(LogOsdsGroundSkin, Log, TEXT("Tile %d/%d: no source photograph at %d px"), Job->Tile.X, Job->Tile.Y, SizePx[Level - 1]);
			Next(Service);
			// A parked car asks for nothing new: go on by ourselves when the pause is over.
			if (bRefused) FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float) { Next(-1); return false; }), static_cast<float>(OsdsHostPause::SecondsLeft(Address)) + 0.5f);
		});
		Request->ProcessRequest();
	}

	static bool Covered(const FIntPoint& Tile)
	{
		double Lon, Lat;
		OsdsGeo::TileToLonLat(FVector2d(Tile.X + 0.5, Tile.Y + 0.5), Lon, Lat);
		return Lat >= 24.0 && Lat <= 49.6 && Lon >= -125.0 && Lon <= -66.5; // the lower 48 states
	}

	/** The tile's job (under QueueLock). One that gave up is kept, and tried again after the wait. */
	static TSharedPtr<FJob, ESPMode::ThreadSafe> Find(const FIntPoint& Tile, const FString& CacheDir)
	{
		TSharedPtr<FJob, ESPMode::ThreadSafe>& Job = Jobs.FindOrAdd(Tile);
		if (Job.IsValid() && Job->Dir == CacheDir)
		{
			if (Job->bGivenUp && Clock() >= Job->RetryAt) { Job->bGivenUp = false; Job->Fails = 0; }
			return Job;
		}
		Job = MakeShared<FJob, ESPMode::ThreadSafe>();
		Job->Tile = Tile;
		Job->Dir = CacheDir;
		if (IFileManager::Get().FileExists(*Job->Path(2))) Job->Have.Set(2);
		else if (IFileManager::Get().FileExists(*Job->Path(1))) Job->Have.Set(1);
		return Job;
	}

	TSharedPtr<FJob, ESPMode::ThreadSafe> Begin(const FIntPoint& Tile, const FString& CacheDir)
	{
		if (CVarGroundSkin.GetValueOnAnyThread() == 0 || CacheDir.IsEmpty() || !Covered(Tile)) return nullptr;
		TSharedPtr<FJob, ESPMode::ThreadSafe> Job;
		{
			FScopeLock Guard(&QueueLock);
			Job = Find(Tile, CacheDir);
			Order.AddUnique(Job);
		}
		Next(-1);
		return Job;
	}

	TArray<FIntPoint> Around(const FVector2d& Focus, const FVector2d& Ahead)
	{
		const FIntPoint Here(FMath::FloorToInt(Focus.X), FMath::FloorToInt(Focus.Y));
		TArray<FIntPoint> Out;
		auto Ring = [&Out](const FIntPoint& C) { for (int32 y = -1; y <= 1; ++y) for (int32 x = -1; x <= 1; ++x) Out.AddUnique(C + FIntPoint(x, y)); };
		Ring(Here);
		// Moving: on along the line to where the car will be, twice as far (5 tiles at most), with the tiles beside it.
		const FVector2d Way = Ahead - Focus;
		const double Length = FMath::Min(2.0 * Way.Size(), 5.0);
		const FVector2d Unit = Way.GetSafeNormal();
		for (double D = 0.5; D <= Length; D += 0.5) Ring(FIntPoint(FMath::FloorToInt(Focus.X + Unit.X * D), FMath::FloorToInt(Focus.Y + Unit.Y * D)));
		auto Score = [&](const FIntPoint& T)
		{
			const FVector2d C(T.X + 0.5, T.Y + 0.5);
			return T == Here ? -1.0 : FVector2d::Distance(C, Focus) * 0.4 + FVector2d::Distance(C, Ahead) * 0.6;
		};
		Out.StableSort([&](const FIntPoint& A, const FIntPoint& B) { return Score(A) < Score(B); });
		return Out;
	}

	void Want(const TArray<FIntPoint>& Tiles, const FString& CacheDir)
	{
		if (CVarGroundSkin.GetValueOnAnyThread() == 0 || CacheDir.IsEmpty()) return;
		{
			FScopeLock Guard(&QueueLock);
			TMap<FIntPoint, TSharedPtr<FJob, ESPMode::ThreadSafe>> Kept;
			Order.Reset();
			for (const FIntPoint& Tile : Tiles)
			{
				if (Kept.Contains(Tile) || !Covered(Tile)) continue;
				const TSharedPtr<FJob, ESPMode::ThreadSafe> Job = Find(Tile, CacheDir);
				Kept.Add(Tile, Job);
				Order.Add(Job);
			}
			// A tile left behind is asked for no more.
			for (const auto& Pair : Jobs)
			{
				if (Kept.Contains(Pair.Key)) continue;
				Pair.Value->Late = nullptr;
				// Its wait is remembered, so driving back and forth does not ask again.
				if (Pair.Value->bGivenUp && Clock() < Pair.Value->RetryAt) Kept.Add(Pair.Key, Pair.Value);
			}
			Jobs = MoveTemp(Kept);
		}
		Next(-1);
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
		OsdsSavedPlaces::Touch(Path);
		// A third of the way (estimate): the source photograph's colours are the better ones (Daytona's striped green
		// tri-oval is brown in the basemap), and the pull softens a change of flight between two tiles.
		MatchColours(Out, W, Base, BaseSize, 0.33f);
		FOsdsNeuralDetail::UnsharpMask(Out, W, H, 0.5f); // the lens and the resampling took this much (estimate)
		Size = W;
		return true;
	}

	int32 Finish(FJob& Job, double Seconds, TArray<FColor>& Pixels, int32& Width, int32& Height)
	{
		const double Until = FPlatformTime::Seconds() + Seconds;
		while (Job.Have.GetValue() == 0 && CanCome(Job) && FPlatformTime::Seconds() < Until) FPlatformProcess::Sleep(0.02f);
		const int32 Level = Job.Have.GetValue();
		TArray<FColor> Skin;
		int32 Size = 0;
		if (Level == 0 || Width != Height || !Load(Job.Path(Level), Pixels, Width, Skin, Size)) return 0;
		Pixels = MoveTemp(Skin);
		Width = Height = Size;
		Job.Applied.Set(Level);
		return Level;
	}

	FString FileOf(const FJob& Job, int32 Level) { return Job.Path(Level); }
	void Upscaled(FJob& Job) { Job.Applied.Set(3); }
	int32 DrawnRank(const FJob& Job) { return Job.Applied.GetValue(); }
	void SetDrawnRank(FJob& Job, int32 Rank) { Job.Applied.Set(Rank); }

	bool ReadDrawn(const FJob& Job, const TArray<FColor>& Base, int32 BaseSize, TArray<FColor>& Pixels, int32& Size)
	{
		return Job.Have.GetValue() > 0 && (Load(Job.Path(1), Base, BaseSize, Pixels, Size) || Load(Job.Path(2), Base, BaseSize, Pixels, Size));
	}

	bool ReadNow(const FJob& Job, TArray<FColor>& Pixels, int32& Size)
	{
		if (Job.Have.GetValue() == 0) return false;
		for (const int32 Level : { 1, 2 })
		{
			int32 W = 0, H = 0;
			const FString Path = Job.Path(Level);
			if (!IFileManager::Get().FileExists(*Path) || !UOsdsWorldResources::DecodeImageFile(Path, Pixels, W, H) || W != H || W < 512 || !IsPhotograph(Pixels)) continue;
			Size = W;
			return true;
		}
		return false;
	}

	bool IsDone(const FJob& Job) { return Job.IsOver(); }
	bool HasPicture(const FJob& Job) { return Job.Have.GetValue() > 0; }
	bool CanCome(const FJob& Job)
	{
		if (Job.IsOver()) return false;
		if (!OsdsHostPause::IsPaused(ServiceUrl(0)) || !OsdsHostPause::IsPaused(ServiceUrl(1))) return true;
		FScopeLock Guard(&QueueLock);
		return Job.bAsking; // sent before the pause: it may still be answered
	}
	bool GoesWithout(const FJob& Job) { return !CanCome(Job) && !HasPicture(Job); }

	void Await(const TSharedPtr<FJob, ESPMode::ThreadSafe>& Job, int32 Drawn, TFunction<void(int32)> Give)
	{
		if (!Job.IsValid() || Drawn >= 2) return;
		int32 Now = 0;
		{
			FScopeLock Guard(&QueueLock);
			Job->Drawn = Drawn;
			Job->Applied.Set(Drawn);
			const int32 Have = Job->Have.GetValue();
			if (Have > Drawn) { Job->Drawn = Have; Now = Have; }
			Job->Late = Have >= 2 ? TFunction<void(int32)>() : Give;
		}
		if (Now > 0) Async(EAsyncExecution::ThreadPool, [Give = MoveTemp(Give), Now]() { Give(Now); });
	}

	void HoldRequests(bool bHold) { FScopeLock Guard(&QueueLock); bHeld = bHold; }
	void SkipSeconds(double Seconds) { FScopeLock Guard(&QueueLock); Skipped += Seconds; }

	void WhenHere(const TSharedPtr<FJob, ESPMode::ThreadSafe>& Job, const FString& Key, const TArray<FColor>& Base, int32 BaseSize, int32 Drawn,
		TFunction<void(TArray<FColor>&, int32)> Touch)
	{
		if (!Job.IsValid() || Base.Num() != BaseSize * BaseSize) return;
		TFunction<void(int32)> Work = [Weak = TWeakPtr<FJob, ESPMode::ThreadSafe>(Job), Key, Base, BaseSize, Touch = MoveTemp(Touch)](int32 Level)
		{
			const TSharedPtr<FJob, ESPMode::ThreadSafe> Held = Weak.Pin();
			if (!Held.IsValid() || IsEngineExitRequested()) return;
			TArray<FColor> Skin;
			int32 Size = 0;
			const bool bRead = Load(Held->Path(Level), Base, BaseSize, Skin, Size);
			UE_LOG(LogOsdsGroundSkin, Log, TEXT("%s: late photograph %d px %s"), *Key, SizePx[Level - 1], bRead ? TEXT("read") : TEXT("not usable"));
			if (!bRead) return;
			if (Touch) Touch(Skin, Size);
			TSharedRef<TArray<TArray<FColor>>> Mips = MakeShared<TArray<TArray<FColor>>>();
			UOsdsWorldResources::BuildMipChain(Skin, Size, Size, true, *Mips);
			Pack(*Mips, Size, Size);
			AsyncTask(ENamedThreads::GameThread, [Held, Mips, Key, Size, Level]()
			{
				// The tile may still be on its way in: try until it is drawn, a minute at most.
				FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Held, Mips, Key, Size, Level, Tries = 0](float) mutable
				{
					if (Held->Applied.GetValue() >= Level) return false; // the sharper one got there first
					const auto& Swap = FOsdsNeuralDetail::Get().OnEnhanced;
					if (Swap && Swap(Key, *Mips, Size, Size)) { Held->Applied.Set(Level); return false; }
					if (++Tries < 120) return true;
					UE_LOG(LogOsdsGroundSkin, Log, TEXT("%s: no tile drew it within a minute"), *Key);
					return false;
				}), 0.5f);
			});
		};
		Await(Job, Drawn, MoveTemp(Work));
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
