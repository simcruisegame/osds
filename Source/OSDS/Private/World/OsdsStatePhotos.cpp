// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsStatePhotos.h"

#include "Async/Async.h"
#include "Atlas/OsdsAtlasClient.h"
#include "Atlas/OsdsHostPause.h"
#include "Atlas/OsdsUserAgent.h"
#include "Containers/Ticker.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "HttpModule.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "Live/OsdsNeuralDetail.h"
#include "Live/OsdsSavedPlaces.h"
#include "Misc/CoreDelegates.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OsdsGeo.h"
#include "World/OsdsGroundLots.h"
#include "World/OsdsGroundSkin.h"
#include "World/OsdsGroundUpscale.h"
#include "World/OsdsTileData.h"

#include <atomic>

DEFINE_LOG_CATEGORY_STATIC(LogOsdsStatePhotos, Log, All);

static TAutoConsoleVariable<int32> CVarStatePhotos(TEXT("osds.World.StatePhotos"), 1,
	TEXT("1: the ground near the car is drawn with the sharpest free photograph of the place (data/imagery/sources.json: Indiana 15 cm and others). 0: with NAIP, as before 4.3. Tiles built after the change."));
static TAutoConsoleVariable<float> CVarStatePhotosBrown(TEXT("osds.World.StatePhotosBrown"), 0.8f,
	TEXT("A state photograph is not used where more than this share of the green ground is winter-brown in it (0 to 1; its colours are matched to the summer photograph either way). A picture turned away as brown is judged again when this goes up; one that is kept stays."));

namespace OsdsStatePhotos
{
	constexpr double Half = 20037508.342789244, TileM = 2.0 * Half / 65536.0;

	bool IsOn() { return CVarStatePhotos.GetValueOnAnyThread() != 0; }

	// ---- the list

	bool Parse(const FString& Json, TArray<FSource>& Out, FString& OutError)
	{
		Out.Reset();
		TSharedPtr<FJsonObject> Root;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Root) || !Root.IsValid()) { OutError = TEXT("not JSON"); return false; }
		const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
		if (!Root->TryGetArrayField(TEXT("sources"), Rows)) { OutError = TEXT("no sources"); return false; }
		static const TMap<FString, EAccess> Kinds = { { TEXT("arcgis_export"), EAccess::Export }, { TEXT("arcgis_tiles"), EAccess::Tiles },
			{ TEXT("xyz"), EAccess::Tiles }, { TEXT("cog_index"), EAccess::Cog }, { TEXT("zip_index"), EAccess::Zip } };
		TSet<FString> Ids;
		for (int32 i = 0; i < Rows->Num(); ++i)
		{
			const TSharedPtr<FJsonObject>* Row = nullptr;
			if (!(*Rows)[i].IsValid() || !(*Rows)[i]->TryGetObject(Row)) { OutError = FString::Printf(TEXT("row %d is no object"), i); return false; }
			const FJsonObject& R = **Row;
			FSource S;
			FString Access;
			R.TryGetStringField(TEXT("id"), S.Id);
			auto Need = [&R, &S, &OutError](const TCHAR* Name, FString& Value)
			{
				if (R.TryGetStringField(Name, Value) && !Value.IsEmpty()) return true;
				OutError = FString::Printf(TEXT("%s: no %s"), *S.Id, Name);
				return false;
			};
			if (!Need(TEXT("id"), S.Id) || !Need(TEXT("place"), S.Place) || !Need(TEXT("access"), Access) || !Need(TEXT("endpoint"), S.Endpoint) || !Need(TEXT("years"), S.Years)
				|| !Need(TEXT("credit"), S.Credit) || !Need(TEXT("licence"), S.Licence) || !Need(TEXT("licenceUrl"), S.LicenceUrl)) return false;
			const EAccess* Kind = Kinds.Find(Access);
			const TArray<TSharedPtr<FJsonValue>>* Area = nullptr;
			double Cm = 0.0, Year = 0.0;
			bool bSeen = false;
			Ids.Add(S.Id, &bSeen);
			if (bSeen) { OutError = S.Id + TEXT(": twice"); return false; }
			if (!Kind) { OutError = S.Id + TEXT(": unknown access ") + Access; return false; }
			if (!R.TryGetArrayField(TEXT("area"), Area) || Area->Num() != 4 || !R.TryGetNumberField(TEXT("cm"), Cm) || Cm <= 0.0 || !R.TryGetNumberField(TEXT("year"), Year))
			{
				OutError = S.Id + TEXT(": no area, cm or year");
				return false;
			}
			S.Access = *Kind;
			S.West = (*Area)[0]->AsNumber(); S.South = (*Area)[1]->AsNumber(); S.East = (*Area)[2]->AsNumber(); S.North = (*Area)[3]->AsNumber();
			S.Year = static_cast<int32>(Year);
			S.Cm = Cm;
			double V = 0.0;
			if (R.TryGetNumberField(TEXT("usedCm"), V)) S.Cm = FMath::Max(S.Cm, V);
			if (R.TryGetNumberField(TEXT("order"), V)) S.Order = static_cast<int32>(V);
			if (R.TryGetNumberField(TEXT("piece"), V)) S.Piece = static_cast<int32>(V);
			if (R.TryGetNumberField(TEXT("maxZoom"), V)) S.MaxZoom = static_cast<int32>(V);
			if (R.TryGetNumberField(TEXT("atOnce"), V)) S.AtOnce = FMath::Clamp(static_cast<int32>(V), 1, 4);
			if (R.TryGetNumberField(TEXT("timeout"), V)) S.Timeout = static_cast<float>(V);
			const TArray<TSharedPtr<FJsonValue>>* Largest = nullptr;
			if (R.TryGetArrayField(TEXT("maxPicture"), Largest) && Largest->Num() == 2)
			{
				S.MaxWidth = static_cast<int32>((*Largest)[0]->AsNumber());
				S.MaxHeight = static_cast<int32>((*Largest)[1]->AsNumber());
			}
			R.TryGetStringField(TEXT("notice"), S.Notice);
			R.TryGetStringField(TEXT("off"), S.Off);
			Out.Add(MoveTemp(S));
		}
		return true;
	}

	const TArray<FSource>& All()
	{
		static const TArray<FSource> Sources = []()
		{
			TArray<FSource> Out;
			FString Text, Error;
			const FString Path = FPaths::Combine(OsdsTileData::RepositoryRoot(), TEXT("data/imagery/sources.json"));
			if (!FFileHelper::LoadFileToString(Text, *Path)) Error = TEXT("not found");
			else Parse(Text, Out, Error);
			if (!Error.IsEmpty())
			{
				UE_LOG(LogOsdsStatePhotos, Warning, TEXT("%s: %s. The ground is drawn with NAIP."), *Path, *Error);
				Out.Reset();
			}
			return Out;
		}();
		return Sources;
	}

	// ---- the parts

	TArray<int32> Choose(const TArray<FSource>& Sources, const FIntPoint& Tile)
	{
		double West, North, East, South;
		OsdsGeo::TileToLonLat(FVector2d(Tile.X, Tile.Y), West, North);
		OsdsGeo::TileToLonLat(FVector2d(Tile.X + 1, Tile.Y + 1), East, South);
		TArray<int32> Out;
		for (int32 i = 0; i < Sources.Num(); ++i)
		{
			const FSource& S = Sources[i];
			if (S.Off.IsEmpty() && S.West <= West && S.East >= East && S.South <= South && S.North >= North) Out.Add(i);
		}
		Out.StableSort([&Sources](int32 A, int32 B)
		{
			const FSource &P = Sources[A], &Q = Sources[B];
			return P.Order != Q.Order ? P.Order < Q.Order : P.Cm != Q.Cm ? P.Cm < Q.Cm : P.Year > Q.Year;
		});
		return Out;
	}

	int32 PictureSize(const FSource& Source, const FIntPoint& Tile)
	{
		// The source's own pixels across the tile: 3120 for 15 cm at 40 degrees north. Up to 15 % more than 2048 is not worth
		// four times the memory.
		const double Pixels = OsdsGeo::TileSizeMetres(OsdsGeo::TileRowLatitudeDeg(Tile.Y)) * 100.0 / FMath::Max(Source.Cm, 0.1);
		int32 Size = Pixels > 2048.0 * 1.15 ? MaxSize : 2048;
		if (Source.Access == EAccess::Tiles) Size = FMath::Min(Size, 256 << FMath::Clamp(Source.MaxZoom - 16, 0, 4));
		return Size;
	}

	TArray<FPart> Plan(const FSource& Source, const FIntPoint& Tile, int32 Size)
	{
		TArray<FPart> Out;
		if (Source.Access != EAccess::Export && Source.Access != EAccess::Tiles) return Out;
		int32 Piece = 256;
		if (Source.Access == EAccess::Export)
		{
			const int32 Most = FMath::Min3(Source.MaxWidth, Source.MaxHeight, Source.Piece > 0 ? Source.Piece : Size);
			Piece = Size;
			while (Piece > Most && Piece > 256) Piece /= 2;
		}
		const int32 N = Size / Piece, Zoom = 16 + FMath::FloorLog2(static_cast<uint32>(FMath::Max(N, 1)));
		const double West = -Half + Tile.X * TileM, North = Half - Tile.Y * TileM, Step = TileM / N;
		for (int32 y = 0; y < N; ++y)
		{
			for (int32 x = 0; x < N; ++x)
			{
				FPart P;
				P.At = FIntPoint(x * Piece, y * Piece);
				P.Size = Piece;
				P.Url = Source.Endpoint;
				auto Put = [&P](const TCHAR* Name, const FString& Value) { P.Url.ReplaceInline(Name, *Value, ESearchCase::CaseSensitive); };
				if (Source.Access == EAccess::Export)
				{
					Put(TEXT("{xmin}"), FString::Printf(TEXT("%.3f"), West + x * Step));
					Put(TEXT("{ymin}"), FString::Printf(TEXT("%.3f"), North - (y + 1) * Step));
					Put(TEXT("{xmax}"), FString::Printf(TEXT("%.3f"), West + (x + 1) * Step));
					Put(TEXT("{ymax}"), FString::Printf(TEXT("%.3f"), North - y * Step));
					Put(TEXT("{w}"), FString::FromInt(Piece));
					Put(TEXT("{h}"), FString::FromInt(Piece));
				}
				else
				{
					Put(TEXT("{z}"), FString::FromInt(Zoom));
					Put(TEXT("{x}"), FString::FromInt(Tile.X * N + x));
					Put(TEXT("{y}"), FString::FromInt(Tile.Y * N + y));
				}
				Out.Add(MoveTemp(P));
			}
		}
		return Out;
	}

	FString CacheName(const FSource& Source, const FIntPoint& Tile, int32 Size)
	{
		return FString::Printf(TEXT("photo-%s-%d-%d-%d-%d.jpg"), *Source.Id, Source.Year, Size, Tile.X, Tile.Y);
	}

	FString Note(const FSource& Source)
	{
		FString Out = FString::Printf(TEXT("Ground photographs named photo-%s-%d-*.jpg in this folder\nPlace: %s\nYears: %s\nCredit: %s\nLicence: %s\n%s\n")
			TEXT("Changed by OSDS: cut to map tiles; some joined and compressed again. On the screen the colours are matched to USDA NAIP, some are sharpened by AI, parked cars are faded and parking lines are drawn.\n"),
			*Source.Id, Source.Year, *Source.Place, *Source.Years, *Source.Credit, *Source.Licence, *Source.LicenceUrl);
		if (!Source.Notice.IsEmpty()) Out += TEXT("\n") + Source.Notice + TEXT("\n");
		return Out;
	}

	const TCHAR* LexToString(EVerdict Verdict)
	{
		switch (Verdict)
		{
		case EVerdict::Empty: return TEXT("empty");
		case EVerdict::PartlyEmpty: return TEXT("partly empty");
		case EVerdict::Cloudy: return TEXT("cloud or snow");
		case EVerdict::Brown: return TEXT("winter-brown");
		default: return TEXT("good");
		}
	}

	FString RefusalText(EVerdict Verdict, float BrownLimit)
	{
		return Verdict == EVerdict::Brown ? FString::Printf(TEXT("%s %.3f"), LexToString(Verdict), BrownLimit) : FString(LexToString(Verdict));
	}

	bool StaysRefused(const FString& Text, float BrownLimit)
	{
		const FString Brown = LexToString(EVerdict::Brown);
		return !Text.StartsWith(Brown) || BrownLimit <= FCString::Atof(*Text.Mid(Brown.Len()).TrimStart()) + 0.001f;
	}

	bool KeepsDrawn(int32 Size, int32 DrawnRank, bool bCanSharpen) { return bCanSharpen && Size < MaxSize && DrawnRank == 3; }

	constexpr int32 Cells = 32; // as OsdsGroundSkin::MatchColours: about 15 m
	struct FCell { FVector3f Mean = FVector3f::ZeroVector; float Light = 0.f, Spread = 0.f, Black = 0.f, White = 0.f; };

	static TArray<FCell> Measure(const TArray<FColor>& P, int32 Size)
	{
		TArray<FCell> Out;
		Out.SetNum(Cells * Cells);
		const int32 Side = Size / Cells, Step = FMath::Max(1, Side / 32);
		for (int32 c = 0; c < Out.Num(); ++c)
		{
			FCell& Cell = Out[c];
			double Sum = 0.0, Squares = 0.0;
			int32 N = 0, Black = 0, White = 0;
			for (int32 y = 0; y < Side; y += Step)
			{
				const FColor* Row = &P[((c / Cells) * Side + y) * Size + (c % Cells) * Side];
				for (int32 x = 0; x < Side; x += Step)
				{
					const FColor& C = Row[x];
					const double L = 0.30 * C.R + 0.59 * C.G + 0.11 * C.B;
					Cell.Mean += FVector3f(C.R, C.G, C.B);
					Sum += L;
					Squares += L * L;
					Black += C.R < 4 && C.G < 4 && C.B < 4;
					White += C.R > 251 && C.G > 251 && C.B > 251;
					++N;
				}
			}
			Cell.Mean /= static_cast<float>(N);
			Cell.Light = static_cast<float>(Sum / N);
			Cell.Spread = static_cast<float>(FMath::Sqrt(FMath::Max(0.0, Squares / N - FMath::Square(Sum / N))));
			Cell.Black = static_cast<float>(Black) / N;
			Cell.White = static_cast<float>(White) / N;
		}
		return Out;
	}

	EVerdict Judge(const TArray<FColor>& Photo, int32 Size, const TArray<FColor>& Drawn, int32 DrawnSize, float BrownLimit)
	{
		if (Size < Cells || Size % Cells != 0 || Photo.Num() != Size * Size) return EVerdict::Empty;
		if (DrawnSize < Cells || DrawnSize % Cells != 0 || Drawn.Num() != DrawnSize * DrawnSize) return OsdsGroundSkin::IsPhotograph(Photo) ? EVerdict::Good : EVerdict::Empty;
		const TArray<FCell> A = Measure(Photo, Size), B = Measure(Drawn, DrawnSize);
		// The limits are estimates; every one asks the drawn picture too, so a lake, a white roof or a desert is no fault.
		int32 Empty = 0, Cloud = 0, Green = 0, Brown = 0, Still = 0;
		for (int32 i = 0; i < A.Num(); ++i)
		{
			const FCell &P = A[i], &T = B[i];
			Empty += (P.Black > 0.25f && T.Light > 45.f) || (P.White > 0.25f && T.Light < 190.f) || (P.Spread < 0.6f && T.Spread > 2.5f);
			const float Colour = P.Mean.GetMax() - P.Mean.GetMin();
			Cloud += P.Light > 175.f && Colour < 22.f && P.Spread < 16.f && T.Light < 140.f;
			if (T.Mean.Y > T.Mean.X + 3.f && T.Mean.Y > T.Mean.Z + 3.f)
			{
				++Green;
				Brown += P.Mean.X >= P.Mean.Y;
				// As MatchColours will leave it.
				auto Matched = [&P, &T](int32 c) { return P.Mean[c] * FMath::Clamp((T.Mean[c] + 4.f) / (P.Mean[c] + 4.f), 0.55f, 1.8f); };
				Still += Matched(0) >= Matched(1);
			}
		}
		if (Empty > A.Num() / 2) return EVerdict::Empty;
		if (Empty > A.Num() / 100) return EVerdict::PartlyEmpty;
		if (Cloud > A.Num() / 20) return EVerdict::Cloudy;
		if (Green >= A.Num() / 25 && (Brown > BrownLimit * Green || Still * 4 > Green)) return EVerdict::Brown;
		return EVerdict::Good;
	}

	// ---- the answers

	static bool IsPicture(const TArray<uint8>& B)
	{
		return B.Num() > 100 && ((B[0] == 0xFF && B[1] == 0xD8) || (B[0] == 0x89 && B[1] == 'P' && B[2] == 'N' && B[3] == 'G'));
	}

	EGot Classify(const FSource& Source, int32 Code, const TArray<uint8>& Body, bool bRefused, bool bMoved)
	{
		if (bRefused) return EGot::Refused;
		if (Code == 404 || Code == 410 || Code == 204) return EGot::Missing;
		if (Source.Access == EAccess::Tiles && bMoved) return EGot::Missing;
		if (Code != 200) return EGot::Failed;
		return IsPicture(Body) ? EGot::Good : EGot::Failed; // ArcGIS reports its errors as JSON with code 200
	}

	static FCriticalSection HostLock;
	struct FHost { int32 Busy = 0, Fails = 0; double Until = 0.0; };
	static TMap<FString, FHost> Hosts;
	constexpr double HostRestSeconds = 300.0; // estimate: a server that fails three times in a row is down or too slow for us

	static FString HostOf(const FSource& Source)
	{
		// The helper reads the large files, one tile at a time (and keeps its own pauses).
		return Source.Access == EAccess::Cog || Source.Access == EAccess::Zip ? TEXT("helper:") + Source.Id : OsdsHostPause::HostOf(Source.Endpoint);
	}

	bool MayAsk(const FSource& Source)
	{
		if ((Source.Access == EAccess::Export || Source.Access == EAccess::Tiles) && OsdsHostPause::IsPaused(Source.Endpoint)) return false;
		FScopeLock Guard(&HostLock);
		const FHost* Host = Hosts.Find(HostOf(Source));
		return !Host || FPlatformTime::Seconds() >= Host->Until;
	}

	double SecondsLeft(const FSource& Source)
	{
		const double Paused = Source.Access == EAccess::Export || Source.Access == EAccess::Tiles ? OsdsHostPause::SecondsLeft(Source.Endpoint) : 0.0;
		FScopeLock Guard(&HostLock);
		const FHost* Host = Hosts.Find(HostOf(Source));
		return FMath::Max(Paused, Host ? Host->Until - FPlatformTime::Seconds() : 0.0);
	}

	void Heard(const FSource& Source, EGot Got)
	{
		if (Got == EGot::Stopped) return;
		FScopeLock Guard(&HostLock);
		FHost& Host = Hosts.FindOrAdd(HostOf(Source));
		if (Got != EGot::Failed) Host.Fails = 0;
		else if (++Host.Fails >= 3) { Host.Fails = 0; Host.Until = FPlatformTime::Seconds() + HostRestSeconds; }
	}

	int32 FirstGood(const TArray<FSource>& Sources, const TArray<int32>& Order, TFunctionRef<EGot(const FSource&)> Ask, bool& bAgain, bool& bFailed)
	{
		bAgain = bFailed = false;
		for (const int32 i : Order)
		{
			const EGot Got = MayAsk(Sources[i]) ? Ask(Sources[i]) : EGot::Refused;
			if (Got == EGot::Good) return i;
			if (Got == EGot::Stopped) return INDEX_NONE;
			bAgain |= Got != EGot::Missing;
			bFailed |= Got == EGot::Failed;
		}
		return INDEX_NONE;
	}

	FRetry AfterNone(const TArray<FSource>& Sources, const TArray<int32>& Order, bool bAgain, bool bFailed, int32 Tries)
	{
		constexpr double RetrySeconds = 120.0;
		if (!bAgain) return { true, Tries, 0.0 };
		if (bFailed) return { Tries + 1 >= 3, Tries + 1, RetrySeconds };
		// Nobody was asked, so it was no try: again when the first of them may be.
		double Soonest = MAX_dbl;
		for (const int32 i : Order)
		{
			const double Left = SecondsLeft(Sources[i]);
			if (Left > 0.0) Soonest = FMath::Min(Soonest, Left);
		}
		return { false, Tries, Soonest == MAX_dbl ? 5.0 : Soonest + 1.0 };
	}

	TArray<FString> Credits(const TArray<FSource>& Sources)
	{
		// One line for each maker: "Maine: Maine GeoLibrary. No restrictions (state metadata)."
		TArray<FString> Lines;
		TMap<FString, int32> At;
		TArray<TArray<FString>> Places;
		TArray<FString> Rest;
		for (const FSource& S : Sources)
		{
			if (!S.Off.IsEmpty()) continue;
			const FString Text = S.Credit + (S.Credit.EndsWith(TEXT(".")) ? TEXT(" ") : TEXT(". ")) + S.Licence + TEXT(".");
			int32& i = At.FindOrAdd(Text, -1);
			if (i == INDEX_NONE) { i = Rest.Add(Text); Places.AddDefaulted(); }
			Places[i].AddUnique(S.Place);
		}
		for (int32 i = 0; i < Rest.Num(); ++i) Lines.Add(FString::Join(Places[i], TEXT("; ")) + TEXT(": ") + Rest[i]);
		const FString Head = TEXT("Changed by OSDS: cut to map tiles, colours matched, some sharpened by AI, parked cars faded, parking lines drawn. CC BY 4.0: creativecommons.org/licenses/by/4.0. CC BY 3.0: creativecommons.org/licenses/by/3.0. CC0: creativecommons.org/publicdomain/zero/1.0. Every licence page: LICENSES.md in the game's data folder.\n");
		// The card holds 20 rows of 54 letters (OSDS.UI.CreditsAndLegal); an empty row between two makers.
		auto Rows = [](const FString& Line) { return FMath::Max(1, FMath::DivideAndRoundUp(Line.Len(), 54)); };
		TArray<FString> Cards;
		int32 Used = 0;
		for (const FString& Line : Lines)
		{
			const int32 Need = Rows(Line) + 1;
			if (Cards.IsEmpty() || Used + Need > 20)
			{
				Cards.Add(Cards.IsEmpty() ? Head : FString());
				Used = Cards.Num() == 1 ? Rows(Head) + 1 : 0;
			}
			if (!Cards.Last().IsEmpty()) Cards.Last() += TEXT("\n");
			Cards.Last() += Line + TEXT("\n");
			Used += Need;
		}
		for (FString& Card : Cards) Card.TrimEndInline();
		return Cards;
	}

	// ---- in the game

	namespace
	{
		struct FWork
		{
			FOffer Offer;
			FOsdsAtlasConfig Helper;
			TArray<int32> Order;
			std::atomic<bool> bStop{ false };
			// Under Lock:
			bool bRunning = false, bOver = false, bDrawn = false;
			int32 Tries = 0;
			double RetryAt = 0.0;
		};
		using FWorkPtr = TSharedPtr<FWork, ESPMode::ThreadSafe>;

		FCriticalSection Lock;
		TMap<FIntPoint, FWorkPtr> Works;
		FVector2d FocusAt = FVector2d::ZeroVector;
		int32 Running = 0;
		std::atomic<bool> bStopping{ false };
		FCriticalSection Heavy; // one picture at a time is decoded and packed: 64 MB of pixels, and all the cores for a moment

		constexpr double Reach = 3.0;         // tiles from the car; farther ones may never be seen close
		constexpr int32 MaxWorks = 96;        // more than the tiles on the map at once
		constexpr double RejectedDays = 30.0; // then the source may have a new flight

		bool Stopped(const FWork& W) { return W.bStop || bStopping || IsEngineExitRequested(); }

		IImageWrapperModule* Wrappers() { return FModuleManager::GetModulePtr<IImageWrapperModule>(TEXT("ImageWrapper")); }

		bool Decode(const TArray<uint8>& Body, TArray<FColor>& Out, int32& W, int32& H)
		{
			IImageWrapperModule* Module = Wrappers();
			if (!Module || !IsPicture(Body)) return false;
			const TSharedPtr<IImageWrapper> Image = Module->CreateImageWrapper(Body[0] == 0xFF ? EImageFormat::JPEG : EImageFormat::PNG);
			TArray64<uint8> Raw;
			if (!Image.IsValid() || !Image->SetCompressed(Body.GetData(), Body.Num()) || !Image->GetRaw(ERGBFormat::BGRA, 8, Raw)) return false;
			W = static_cast<int32>(Image->GetWidth());
			H = static_cast<int32>(Image->GetHeight());
			if (W <= 0 || H <= 0 || W > MaxSize || H > MaxSize || Raw.Num() != static_cast<int64>(W) * H * 4) return false;
			Out.SetNumUninitialized(W * H);
			FMemory::Memcpy(Out.GetData(), Raw.GetData(), Raw.Num());
			for (FColor& C : Out) C = C.A < 8 ? FColor(0, 0, 0, 255) : FColor(C.R, C.G, C.B, 255); // see-through: no photograph
			return true;
		}

		bool Encode(const TArray<FColor>& Pixels, int32 Size, TArray64<uint8>& Out)
		{
			IImageWrapperModule* Module = Wrappers();
			const TSharedPtr<IImageWrapper> Image = Module ? Module->CreateImageWrapper(EImageFormat::JPEG) : nullptr;
			if (!Image.IsValid() || !Image->SetRaw(Pixels.GetData(), static_cast<int64>(Pixels.Num()) * 4, Size, Size, ERGBFormat::BGRA, 8)) return false;
			Out = Image->GetCompressed(88);
			return Out.Num() > 0;
		}

		/** Under another name until it is whole. */
		bool Save(const FString& Path, const uint8* Data, int64 Bytes)
		{
			const FString Temp = Path + FString::Printf(TEXT(".%u.tmp"), FPlatformProcess::GetCurrentProcessId());
			if (FFileHelper::SaveArrayToFile(TArrayView64<const uint8>(Data, Bytes), *Temp) && IFileManager::Get().Move(*Path, *Temp, true)) return true;
			IFileManager::Get().Delete(*Temp);
			return false;
		}

		/** Waits for a place at the host; false when the work was stopped. */
		bool TakeSlot(const FString& Host, int32 Most, const FWork& W)
		{
			while (!Stopped(W))
			{
				{
					FScopeLock Guard(&HostLock);
					FHost& H = Hosts.FindOrAdd(Host);
					if (H.Busy < Most) { ++H.Busy; return true; }
				}
				FPlatformProcess::Sleep(0.02f);
			}
			return false;
		}
		void GiveSlot(const FString& Host) { FScopeLock Guard(&HostLock); --Hosts.FindOrAdd(Host).Busy; }

		struct FAsked
		{
			FThreadSafeBool bDone = false;
			EGot Got = EGot::Failed;
			TArray<uint8> Body;
		};
		using FAskedPtr = TSharedPtr<FAsked, ESPMode::ThreadSafe>;

		TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Send(const FSource& Source, const FString& Url, const FAskedPtr& A)
		{
			const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
			Request->SetURL(Url);
			Request->SetVerb(TEXT("GET"));
			Request->SetHeader(TEXT("User-Agent"), OsdsUserAgent::Get());
			Request->SetTimeout(Source.Timeout);
			Request->SetDelegateThreadPolicy(EHttpRequestDelegateThreadPolicy::CompleteOnHttpThread);
			Request->OnProcessRequestComplete().BindLambda([A, Source, Url](FHttpRequestPtr, FHttpResponsePtr Response, bool bConnected)
			{
				const bool bRefused = OsdsHostPause::Heard(Url, Response);
				if (bConnected && Response.IsValid())
				{
					auto Bare = [](FString U) { int32 At = U.Find(TEXT("://")); U = At == INDEX_NONE ? U : U.Mid(At + 3); if (U.FindChar(TEXT('?'), At)) U.LeftInline(At); return U; };
					const FString From = Response->GetEffectiveURL();
					A->Body = Response->GetContent();
					A->Got = Classify(Source, Response->GetResponseCode(), A->Body, bRefused, !From.IsEmpty() && !Bare(From).Equals(Bare(Url), ESearchCase::IgnoreCase));
				}
				else if (bRefused) A->Got = EGot::Refused;
				A->bDone = true;
			});
			Request->ProcessRequest();
			return Request;
		}

		/** All the parts of a picture, a few at once; each failed one is tried twice. */
		EGot Fetch(const FSource& Source, const TArray<FPart>& Parts, const FWork& W, TArray<TArray<uint8>>& Out)
		{
			const FString Host = HostOf(Source);
			struct FGoing { int32 Part; FAskedPtr Asked; TSharedPtr<IHttpRequest, ESPMode::ThreadSafe> Request; };
			TArray<FGoing> Going;
			TArray<int32> Left, Tries;
			for (int32 i = Parts.Num() - 1; i >= 0; --i) Left.Add(i);
			Tries.Init(0, Parts.Num());
			Out.SetNum(Parts.Num());
			EGot Result = EGot::Good;
			while (Result == EGot::Good && (Left.Num() > 0 || Going.Num() > 0))
			{
				if (Stopped(W)) { Result = EGot::Stopped; break; }
				if (Left.Num() > 0 && OsdsHostPause::IsPaused(Source.Endpoint)) { Result = EGot::Refused; break; }
				if (Left.Num() > 0 && Going.Num() < Source.AtOnce)
				{
					bool bPlace = false;
					{
						FScopeLock Guard(&HostLock);
						FHost& H = Hosts.FindOrAdd(Host);
						if (H.Busy < Source.AtOnce) { ++H.Busy; bPlace = true; }
					}
					if (bPlace)
					{
						const int32 Part = Left.Pop();
						++Tries[Part];
						const FAskedPtr Asked = MakeShared<FAsked, ESPMode::ThreadSafe>();
						Going.Add({ Part, Asked, Send(Source, Parts[Part].Url, Asked) });
						continue;
					}
				}
				for (int32 i = Going.Num() - 1; i >= 0; --i)
				{
					const FGoing G = Going[i];
					if (!G.Asked->bDone) continue;
					Going.RemoveAt(i);
					GiveSlot(Host);
					Heard(Source, G.Asked->Got);
					if (G.Asked->Got == EGot::Good) Out[G.Part] = MoveTemp(G.Asked->Body);
					else if (G.Asked->Got == EGot::Failed && Tries[G.Part] < 2 && MayAsk(Source)) Left.Add(G.Part);
					else { Result = G.Asked->Got; break; }
				}
				FPlatformProcess::Sleep(0.01f);
			}
			for (const FGoing& G : Going)
			{
				G.Request->CancelRequest();
				GiveSlot(Host);
			}
			return Result;
		}

		/** The large files on the web: the map helper cuts the tile out (helper/photo-files.mjs). */
		EGot FromHelper(const FSource& Source, const FWork& W, int32 Size, TArray<FColor>& Pixels, FString& Why)
		{
			if (!W.Helper.IsConfigured()) return EGot::Missing;
			if (!TakeSlot(TEXT("helper"), 1, W)) return EGot::Stopped;
			FOsdsAtlasRequest Request;
			Request.Command = TEXT("photo");
			Request.Args = { FString::FromInt(W.Offer.Tile.X), FString::FromInt(W.Offer.Tile.Y), FString::FromInt(Size), Source.Id,
				FPaths::ConvertRelativePathToFull(FPaths::Combine(OsdsTileData::RepositoryRoot(), TEXT("data/imagery/sources.json"))) };
			Request.TimeoutSeconds = 240.0;
			const FOsdsAtlasResult Reply = FOsdsAtlasClient::RunBlocking(W.Helper, Request, &W.bStop);
			GiveSlot(TEXT("helper"));
			if (Stopped(W)) return EGot::Stopped;
			const TSharedPtr<FJsonObject> Json = Reply.IsOk() && Reply.Json->Type == EJson::Object ? Reply.Json->AsObject() : nullptr;
			FString Name;
			EGot Got = EGot::Failed;
			if (Json.IsValid() && Json->TryGetStringField(TEXT("none"), Why)) Got = EGot::Missing;
			else if (Json.IsValid() && Json->TryGetStringField(TEXT("photo"), Name) && FPaths::GetCleanFilename(Name) == Name)
			{
				TArray<uint8> Raw;
				const FString Path = FPaths::Combine(W.Helper.CacheDir, Name);
				if (FFileHelper::LoadFileToArray(Raw, *Path) && Raw.Num() == Size * Size * 3)
				{
					Pixels.SetNumUninitialized(Size * Size);
					for (int32 i = 0; i < Pixels.Num(); ++i) Pixels[i] = FColor(Raw[3 * i], Raw[3 * i + 1], Raw[3 * i + 2], 255);
					Got = EGot::Good;
				}
				IFileManager::Get().Delete(*Path);
			}
			else UE_LOG(LogOsdsStatePhotos, Log, TEXT("%s: the map helper has no picture: %s"), *Source.Id, *Reply.Describe());
			Heard(Source, Got);
			return Got;
		}

		/** Game thread, until a tile draws it (two minutes at most). */
		void Show(const FWorkPtr& W, const TSharedRef<TArray<TArray<FColor>>>& Mips, int32 Size, int32 Rank, TFunction<void()> Drawn)
		{
			AsyncTask(ENamedThreads::GameThread, [W, Mips, Size, Rank, Drawn = MoveTemp(Drawn)]()
			{
				FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([W, Mips, Size, Rank, Drawn, Tries = 0](float) mutable
				{
					if (W->bStop || (W->Offer.Skin.IsValid() && OsdsGroundSkin::DrawnRank(*W->Offer.Skin) >= Rank)) return false;
					const auto& Swap = FOsdsNeuralDetail::Get().OnEnhanced;
					if (Swap && Swap(W->Offer.Key, *Mips, Size, Size))
					{
						if (W->Offer.Skin.IsValid()) OsdsGroundSkin::SetDrawnRank(*W->Offer.Skin, Rank);
						if (Drawn) Drawn();
						return false;
					}
					return ++Tries < 480;
				}), 0.25f);
			});
		}

		/** The kept or new picture of a source, judged, coloured and on its way to the tile. */
		EGot TryOne(const FWorkPtr& W, const FSource& Source, const TArray<FColor>& Drawn, int32 DrawnSize)
		{
			const FOffer& T = W->Offer;
			const int32 Size = PictureSize(Source, T.Tile);
			const FString Path = FPaths::Combine(W->Helper.CacheDir, CacheName(Source, T.Tile, Size)), Rejected = FPaths::ChangeExtension(Path, TEXT("no"));
			const FFileStatData No = IFileManager::Get().GetStatData(*Rejected);
			const float BrownLimit = FMath::Clamp(CVarStatePhotosBrown.GetValueOnAnyThread(), 0.f, 1.f);
			FString Before;
			if (No.bIsValid && (FDateTime::UtcNow() - No.ModificationTime).GetTotalDays() < RejectedDays && FFileHelper::LoadFileToString(Before, *Rejected) && StaysRefused(Before, BrownLimit)) return EGot::Missing;
			auto Reject = [&](const FString& Why)
			{
				FFileHelper::SaveStringToFile(Why, *Rejected);
				UE_LOG(LogOsdsStatePhotos, Log, TEXT("Tile %d/%d: %s not used: %s"), T.Tile.X, T.Tile.Y, *Source.Id, *Why);
				return EGot::Missing;
			};
			const double From = FPlatformTime::Seconds();
			TArray<FColor> Pixels;
			TArray<TArray<uint8>> Bodies;
			const TArray<FPart> Parts = Plan(Source, T.Tile, Size);
			const bool bKept = IFileManager::Get().FileExists(*Path);
			if (bKept) { Bodies.SetNum(1); FFileHelper::LoadFileToArray(Bodies[0], *Path); }
			else if (Source.Access == EAccess::Cog || Source.Access == EAccess::Zip)
			{
				FString Why = TEXT("no picture");
				const EGot Got = FromHelper(Source, *W, Size, Pixels, Why);
				if (Got == EGot::Missing && W->Helper.IsConfigured()) return Reject(Why);
				if (Got != EGot::Good) return Got;
			}
			else
			{
				const EGot Got = Fetch(Source, Parts, *W, Bodies);
				if (Got == EGot::Missing) return Reject(TEXT("no picture here"));
				if (Got != EGot::Good) return Got;
			}
			const double Fetched = FPlatformTime::Seconds() - From;

			FScopeLock One(&Heavy);
			if (Stopped(*W)) return EGot::Stopped;
			int64 Bytes = 0;
			for (const TArray<uint8>& B : Bodies) Bytes += B.Num();
			if (Pixels.IsEmpty())
			{
				int32 Wide = 0, High = 0;
				if (Bodies.Num() == 1)
				{
					if (!Decode(Bodies[0], Pixels, Wide, High) || Wide != Size || High != Size)
					{
						if (bKept) IFileManager::Get().Delete(*Path); // a broken file: fetched again the next time
						return EGot::Failed;
					}
				}
				else
				{
					Pixels.SetNumZeroed(Size * Size);
					TArray<FColor> Piece;
					for (int32 i = 0; i < Parts.Num(); ++i)
					{
						if (!Decode(Bodies[i], Piece, Wide, High) || Wide != Parts[i].Size || High != Parts[i].Size) return EGot::Failed;
						for (int32 y = 0; y < High; ++y) FMemory::Memcpy(&Pixels[(Parts[i].At.Y + y) * Size + Parts[i].At.X], &Piece[y * Wide], Wide * sizeof(FColor));
					}
				}
			}
			const FString NotePath = FPaths::Combine(W->Helper.CacheDir, FString::Printf(TEXT("credits-%s-%d.txt"), *Source.Id, Source.Year));
			if (!bKept)
			{
				const EVerdict Verdict = Judge(Pixels, Size, Drawn, DrawnSize, BrownLimit);
				if (Verdict != EVerdict::Good) return Reject(RefusalText(Verdict, BrownLimit));
				// As it came when it came whole; pieces are joined.
				TArray64<uint8> Joined;
				if (Bodies.Num() == 1 && Bodies[0][0] == 0xFF) Save(Path, Bodies[0].GetData(), Bodies[0].Num());
				else if (Encode(Pixels, Size, Joined)) Save(Path, Joined.GetData(), Joined.Num());
			}
			else OsdsSavedPlaces::Touch(Path);
			Bodies.Empty();
			// The credit and the licence stay with the pictures.
			if (IFileManager::Get().FileExists(*NotePath)) OsdsSavedPlaces::Touch(NotePath);
			else FFileHelper::SaveStringToFile(Note(Source), *NotePath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);

			const TSharedRef<TArray<TArray<FColor>>> Mips = MakeShared<TArray<TArray<FColor>>>();
			TFunction<void()> Then;
			int32 Rank = 4, Shown = Size;
			if (Size < MaxSize && OsdsGroundUpscale::IsOn())
			{
				// Not as sharp as the AI-sharpened NAIP's 4096 px: this one goes through the network too.
				OsdsGroundUpscale::FSource Job;
				Job.Tile = T.Tile;
				Job.Key = T.Key;
				Job.Sharp = Path;
				Job.SideM = T.SideM;
				if (OsdsGroundUpscale::LoadSaved(Job, *Mips, Shown)) Rank = 5;
				else
				{
					Job.Base = Drawn;
					Job.BaseSize = DrawnSize;
					Job.Pull = 1.f;
					Job.Lot = T.Lot;
					Job.Bays = T.Bays;
					Job.Wanted = [Weak = TWeakPtr<FWork, ESPMode::ThreadSafe>(W)]() { const FWorkPtr Held = Weak.Pin(); return Held.IsValid() && !Held->bStop; };
					Job.OnDrawn = [Weak = TWeakPtr<OsdsGroundSkin::FJob, ESPMode::ThreadSafe>(T.Skin)]() { if (const auto Held = Weak.Pin()) OsdsGroundSkin::SetDrawnRank(*Held, 5); };
					Then = [Job]() { OsdsGroundUpscale::FSource Copy = Job; OsdsGroundUpscale::Offer(MoveTemp(Copy)); };
				}
			}
			{
				// From here on the NAIP sharpening is not offered for this tile any more (Holds): it would take this one's place in the queue.
				FScopeLock Guard(&Lock);
				W->bDrawn = true;
			}
			if (Then && KeepsDrawn(Size, T.Skin.IsValid() ? OsdsGroundSkin::DrawnRank(*T.Skin) : 0, FOsdsNeuralDetail::Get().IsReady()))
			{
				UE_LOG(LogOsdsStatePhotos, Log, TEXT("Tile %d/%d: %s, %d px, comes when it is sharpened (the tile draws 4096 px)"), T.Tile.X, T.Tile.Y, *Source.Id, Size);
				Then();
				return EGot::Good;
			}
			if (Mips->IsEmpty())
			{
				// All the way to the drawn picture's colours: the neighbours are drawn in them, whatever source they have.
				OsdsGroundSkin::MatchColours(Pixels, Size, Drawn, DrawnSize, 1.f);
				if (T.Lot.Num() > 0)
				{
					OsdsGroundLots::FadeCars(Pixels, Size, T.Lot, T.SideM / OsdsGroundLots::Size);
					if (Size == MaxSize && T.Bays.Num() > 0) OsdsGroundLots::DrawBays(Pixels, Size, T.SideM, T.Bays, T.Lot);
				}
				OsdsGroundUpscale::MakeMips(MoveTemp(Pixels), Size, *Mips);
				Shown = Size;
				if (Size == MaxSize && FOsdsNeuralDetail::FreeVideoMemory() < 700ll << 20) // as OsdsGroundUpscale
				{
					Mips->RemoveAt(0);
					Shown = Size / 2;
				}
			}
			UE_LOG(LogOsdsStatePhotos, Log, TEXT("Tile %d/%d: %s, %d px (%s, %.1f MB, %.1f s; %.1f s of work)"), T.Tile.X, T.Tile.Y, *Source.Id, Shown,
				bKept ? TEXT("kept") : TEXT("fetched"), Bytes / 1048576.0, Fetched, FPlatformTime::Seconds() - From - Fetched);
			Show(W, Mips, Shown, Rank, MoveTemp(Then));
			return EGot::Good;
		}

		void Pump();

		void Run(const FWorkPtr& W)
		{
			// What the tile draws: the NAIP photograph, else the basemap one.
			TArray<FColor> Drawn;
			int32 DrawnSize = 0;
			{
				TArray<FColor> Base;
				int32 Wide = 0, High = 0;
				TArray<uint8> File;
				if (FFileHelper::LoadFileToArray(File, *W->Offer.BaseFile, FILEREAD_Silent) && Decode(File, Base, Wide, High) && Wide == High)
				{
					if (!W->Offer.Skin.IsValid() || !OsdsGroundSkin::ReadDrawn(*W->Offer.Skin, Base, Wide, Drawn, DrawnSize))
					{
						Drawn = MoveTemp(Base);
						DrawnSize = Wide;
					}
				}
			}
			bool bAgain = false, bFailed = false;
			const int32 Found = FirstGood(All(), W->Order, [&](const FSource& S) { return TryOne(W, S, Drawn, DrawnSize); }, bAgain, bFailed);
			{
				FScopeLock Guard(&Lock);
				W->bRunning = false;
				--Running;
				if (Found != INDEX_NONE) W->bOver = true;
				else if (!Stopped(*W))
				{
					const FRetry Next = AfterNone(All(), W->Order, bAgain, bFailed, W->Tries);
					W->bOver = Next.bOver;
					W->Tries = Next.Tries;
					W->RetryAt = FPlatformTime::Seconds() + Next.In;
				}
			}
			Pump();
		}

		void Pump()
		{
			TArray<FWorkPtr> Go;
			{
				FScopeLock Guard(&Lock);
				// While a place loads the map itself comes first: one picture at a time.
				const int32 Most = FOsdsNeuralDetail::Get().bFrameIsFree ? 1 : 3;
				const double Now = FPlatformTime::Seconds();
				while (!bStopping && Running < Most)
				{
					FWorkPtr Best;
					double BestFar = Reach;
					for (const auto& Pair : Works)
					{
						const FWorkPtr& W = Pair.Value;
						if (W->bRunning || W->bOver || Now < W->RetryAt) continue;
						const double Far = FVector2d::Distance(FVector2d(Pair.Key.X + 0.5, Pair.Key.Y + 0.5), FocusAt);
						if (Far <= BestFar) { Best = W; BestFar = Far; }
					}
					if (!Best.IsValid()) break;
					Best->bRunning = true;
					++Running;
					Go.Add(Best);
				}
			}
			for (const FWorkPtr& W : Go) Async(EAsyncExecution::Thread, [W]() { Run(W); });
		}

		void StopForExit()
		{
			bStopping = true;
			const double Until = FPlatformTime::Seconds() + 10.0;
			for (;;)
			{
				{
					FScopeLock Guard(&Lock);
					for (const auto& Pair : Works) Pair.Value->bStop = true;
					if (Running == 0) return;
				}
				if (FPlatformTime::Seconds() > Until) return;
				FPlatformProcess::Sleep(0.01f);
			}
		}
	}

	bool Offer(FOffer&& Tile, const FOsdsAtlasConfig& Helper)
	{
		if (!IsOn() || bStopping || Helper.CacheDir.IsEmpty()) return false;
		TArray<int32> Order = Choose(All(), Tile.Tile);
		if (Order.IsEmpty()) return false;
		const FWorkPtr W = MakeShared<FWork, ESPMode::ThreadSafe>();
		W->Offer = MoveTemp(Tile);
		W->Helper = Helper;
		W->Order = MoveTemp(Order);
		{
			FScopeLock Guard(&Lock);
			FWorkPtr& Held = Works.FindOrAdd(W->Offer.Tile);
			if (Held.IsValid()) Held->bStop = true; // the tile was built again
			Held = W;
			// A tile thrown away before it was drawn is told to nobody: the farthest ones go.
			while (Works.Num() > MaxWorks)
			{
				FIntPoint Last = W->Offer.Tile;
				double LastFar = -1.0;
				for (const auto& Pair : Works)
				{
					const double Far = FVector2d::Distance(FVector2d(Pair.Key.X + 0.5, Pair.Key.Y + 0.5), FocusAt);
					if (Far > LastFar) { LastFar = Far; Last = Pair.Key; }
				}
				Works[Last]->bStop = true;
				Works.Remove(Last);
			}
		}
		Pump();
		return true;
	}

	bool Holds(const FIntPoint& Tile)
	{
		FScopeLock Guard(&Lock);
		const FWorkPtr* W = Works.Find(Tile);
		return W && (*W)->bDrawn;
	}

	void SetFocus(const FVector2d& Focus)
	{
		static double Next = 0.0;
		static bool bFirst = true;
		if (bFirst)
		{
			bFirst = false;
			FCoreDelegates::OnPreExit.AddStatic(&StopForExit);
		}
		const double Now = FPlatformTime::Seconds();
		{
			FScopeLock Guard(&Lock);
			FocusAt = Focus;
			if (Now < Next || Works.IsEmpty()) return;
		}
		Next = Now + 0.25;
		Pump();
	}

	void Drop(const FIntPoint& Tile)
	{
		FScopeLock Guard(&Lock);
		FWorkPtr W;
		if (Works.RemoveAndCopyValue(Tile, W) && W.IsValid()) W->bStop = true;
	}
}
