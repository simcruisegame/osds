// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsRoadMemory.h"

#include "Atlas/OsdsHostPause.h"
#include "Atlas/OsdsUserAgent.h"
#include "Dom/JsonObject.h"
#include "HAL/Event.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "HttpModule.h"
#include "Live/OsdsSavedPlaces.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OsdsGeo.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsRoadMemory, Log, All);

static TAutoConsoleVariable<int32> CVarRoadMemory(TEXT("osds.World.RoadMemory"), 1,
	TEXT("1: the road's age, cracks and traffic come from the US government's record of that road (FHWA HPMS). 0: from noise, as before 4.0."));

namespace OsdsRoadMemory
{
	struct FJob
	{
		FIntPoint Tile = FIntPoint::ZeroValue;
		FString Path;
		FCriticalSection Lock;
		FString Body;
		FThreadSafeBool bDone = false;
	};

	FString Url(const FIntPoint& Tile)
	{
		// A little past the tile's edges, so both tiles of a seam read the same pieces there.
		constexpr double Pad = 0.06;
		double West, North, East, South;
		OsdsGeo::TileToLonLat(FVector2d(Tile.X - Pad, Tile.Y - Pad), West, North);
		OsdsGeo::TileToLonLat(FVector2d(Tile.X + 1 + Pad, Tile.Y + 1 + Pad), East, South);
		return FString::Printf(TEXT("https://services.arcgis.com/xOi1kZaI0eWDREZv/arcgis/rest/services/HPMS_National_2024_FullJoin_FHWA/FeatureServer/0/query")
			TEXT("?geometry=%.6f,%.6f,%.6f,%.6f&geometryType=esriGeometryEnvelope&inSR=4326&outSR=4326&spatialRel=esriSpatialRelIntersects")
			TEXT("&outFields=F_SYSTEM,AADT,AADT_SINGLE_UNIT,AADT_COMBINATION,IRI,CRACKING_PERCENT,YEAR_LAST_IMPROVEMENT,YEAR_LAST_CONSTRUCTION")
			TEXT("&returnGeometry=true&geometryPrecision=6&maxAllowableOffset=0.00001&f=json"), West, South, East, North);
	}

	static double Number(const FJsonObject& O, const TCHAR* Name)
	{
		double V = -1.0;
		return O.TryGetNumberField(Name, V) && V >= 0.0 ? V : -1.0;
	}

	/** A date field: milliseconds since 1970, a "2012-01-01" text or a plain year. */
	static int32 Year(const FJsonObject& O, const TCHAR* Name)
	{
		int32 Y = 0;
		FString Text;
		double V = 0.0;
		const TSharedPtr<FJsonValue> Field = O.TryGetField(Name);
		if (!Field.IsValid()) return 0;
		if (Field->Type == EJson::String && Field->TryGetString(Text)) Y = FCString::Atoi(*Text.Left(4));
		else if (Field->Type == EJson::Number && Field->TryGetNumber(V))
		{
			// Dates are a year's first day: half a day on keeps a time zone from making it the year before.
			Y = FMath::Abs(V) < 3000.0 ? static_cast<int32>(V) : FDateTime::FromUnixTimestamp(static_cast<int64>(V / 1000.0) + 43200).GetYear();
		}
		return Y >= 1900 && Y <= 2100 ? Y : 0;
	}

	bool Parse(const FString& Body, const FIntPoint& Tile, TArray<FRecord>& Out, FString& OutError)
	{
		Out.Reset();
		TSharedPtr<FJsonObject> Root;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Body), Root) || !Root.IsValid()) { OutError = TEXT("not JSON"); return false; }
		const TArray<TSharedPtr<FJsonValue>>* Features = nullptr;
		if (!Root->TryGetArrayField(TEXT("features"), Features)) { OutError = TEXT("no features"); return false; }
		for (const TSharedPtr<FJsonValue>& Value : *Features)
		{
			const TSharedPtr<FJsonObject>* Feature = nullptr;
			const TSharedPtr<FJsonObject>* A = nullptr;
			const TSharedPtr<FJsonObject>* G = nullptr;
			const TArray<TSharedPtr<FJsonValue>>* Paths = nullptr;
			if (!Value.IsValid() || !Value->TryGetObject(Feature) || !(*Feature)->TryGetObjectField(TEXT("attributes"), A)
				|| !(*Feature)->TryGetObjectField(TEXT("geometry"), G) || !(*G)->TryGetArrayField(TEXT("paths"), Paths)) continue;
			FRecord R;
			R.FunctionalClass = FMath::Clamp(static_cast<int32>(Number(**A, TEXT("F_SYSTEM"))), 0, 7);
			R.Aadt = Number(**A, TEXT("AADT"));
			const double Single = Number(**A, TEXT("AADT_SINGLE_UNIT")), Combination = Number(**A, TEXT("AADT_COMBINATION"));
			if (Single >= 0.0 || Combination >= 0.0) R.Trucks = FMath::Max(Single, 0.0) + FMath::Max(Combination, 0.0);
			R.Cracking = Number(**A, TEXT("CRACKING_PERCENT"));
			R.Iri = Number(**A, TEXT("IRI"));
			R.Surfaced = FMath::Max(Year(**A, TEXT("YEAR_LAST_IMPROVEMENT")), Year(**A, TEXT("YEAR_LAST_CONSTRUCTION")));
			for (const TSharedPtr<FJsonValue>& PathValue : *Paths)
			{
				const TArray<TSharedPtr<FJsonValue>>* Points = nullptr;
				if (!PathValue.IsValid() || !PathValue->TryGetArray(Points)) continue;
				R.Line.Reset();
				for (const TSharedPtr<FJsonValue>& PointValue : *Points)
				{
					const TArray<TSharedPtr<FJsonValue>>* P = nullptr;
					if (!PointValue.IsValid() || !PointValue->TryGetArray(P) || P->Num() < 2) continue;
					const FVector2d T = OsdsGeo::LonLatToTile((*P)[0]->AsNumber(), (*P)[1]->AsNumber());
					R.Line.Add(FVector2d(T.X - Tile.X, T.Y - Tile.Y));
				}
				if (R.Line.Num() >= 2) Out.Add(R);
			}
		}
		return true;
	}

	FWear WearOf(const FRecord& R, int32 ThisYear)
	{
		FWear W;
		// Age. An asphalt overlay lasts 8 to 15 years (FHWA pavement preservation guidance) and has gone fully grey by
		// about 15 (estimate). Without a year, the roughness tells: FHWA calls under 95 in/mile good and over 170 poor.
		// With neither, a street is as old as its class usually is: local streets wait longest (estimates).
		if (R.Surfaced > 0) W.Age = static_cast<float>(FMath::Clamp((ThisYear - R.Surfaced) / 15.0, 0.0, 1.0));
		else if (R.Iri >= 0.0) W.Age = static_cast<float>(FMath::GetMappedRangeValueClamped(FVector2d(60.0, 170.0), FVector2d(0.15, 0.9), R.Iri));
		else W.Age = R.FunctionalClass >= 6 ? 0.7f : R.FunctionalClass >= 4 ? 0.6f : 0.45f;
		// Cracks: over 20 % is FHWA's "poor" for asphalt (23 CFR 490.313). Unmeasured: from the age (estimate).
		W.Cracks = R.Cracking >= 0.0 ? static_cast<float>(FMath::Clamp(R.Cracking / 20.0, 0.0, 1.0)) : 0.45f * W.Age * W.Age;
		// Traffic on a log scale. A lorry wears the lane like many cars; ten is an estimate for what shows (rubber, oil,
		// polish), far under the fourth-power law's thousands, which is for the road's structure.
		static const double TypicalAadt[8] = { 400.0, 60000.0, 35000.0, 15000.0, 7000.0, 2500.0, 1200.0, 300.0 }; // by class (estimates)
		const double Cars = R.Aadt >= 0.0 ? R.Aadt : TypicalAadt[R.FunctionalClass];
		W.Traffic = static_cast<float>(FMath::Clamp((FMath::LogX(10.0, FMath::Max(Cars + 9.0 * FMath::Max(R.Trucks, 0.0), 1.0)) - 2.0) / 3.0, 0.0, 1.0));
		return W;
	}

	bool Draw(const TArray<FRecord>& Records, double TileSizeM, int32 ThisYear, TArray<FColor>& Out)
	{
		Out.Init(FColor(0, 0, 0, 0), Size * Size);
		if (TileSizeM <= 1.0) return false;
		TArray<float> Nearest;
		Nearest.Init(TNumericLimits<float>::Max(), Size * Size);
		const double CellM = TileSizeM / Size;
		const double Reach = ReachM / CellM; // in cells
		bool bAny = false;
		for (const FRecord& R : Records)
		{
			const FWear W = WearOf(R, ThisYear);
			const FColor C(FMath::RoundToInt32(W.Age * 255.f), FMath::RoundToInt32(W.Cracks * 255.f), FMath::RoundToInt32(W.Traffic * 255.f), 255);
			for (int32 i = 1; i < R.Line.Num(); ++i)
			{
				const FVector2d A = R.Line[i - 1] * Size, B = R.Line[i] * Size;
				const int32 X0 = FMath::Max(FMath::FloorToInt32(FMath::Min(A.X, B.X) - Reach), 0), X1 = FMath::Min(FMath::CeilToInt32(FMath::Max(A.X, B.X) + Reach), Size - 1);
				const int32 Y0 = FMath::Max(FMath::FloorToInt32(FMath::Min(A.Y, B.Y) - Reach), 0), Y1 = FMath::Min(FMath::CeilToInt32(FMath::Max(A.Y, B.Y) + Reach), Size - 1);
				const FVector2d AB = B - A;
				const double L2 = FMath::Max(AB.SizeSquared(), 1e-9);
				for (int32 Y = Y0; Y <= Y1; ++Y)
				{
					for (int32 X = X0; X <= X1; ++X)
					{
						const FVector2d P(X + 0.5, Y + 0.5);
						const double T = FMath::Clamp(FVector2d::DotProduct(P - A, AB) / L2, 0.0, 1.0);
						const double D = FVector2d::Distance(P, A + AB * T);
						const int32 Cell = Y * Size + X;
						if (D > Reach || D >= Nearest[Cell]) continue;
						Nearest[Cell] = static_cast<float>(D);
						Out[Cell] = C;
						bAny = true;
					}
				}
			}
		}
		return bAny;
	}

	TSharedPtr<FJob, ESPMode::ThreadSafe> Begin(const FIntPoint& Tile, const FString& CacheDir)
	{
		if (CVarRoadMemory.GetValueOnAnyThread() == 0 || CacheDir.IsEmpty()) return nullptr;
		double Lon, Lat;
		OsdsGeo::TileToLonLat(FVector2d(Tile.X + 0.5, Tile.Y + 0.5), Lon, Lat);
		// The US with Alaska, Hawaii and Puerto Rico; elsewhere the service has nothing.
		if (Lat < 17.0 || Lat > 72.0 || Lon < -180.0 || Lon > -64.0) return nullptr;
		TSharedPtr<FJob, ESPMode::ThreadSafe> Job = MakeShared<FJob, ESPMode::ThreadSafe>();
		Job->Tile = Tile;
		Job->Path = FPaths::Combine(CacheDir, FString::Printf(TEXT("hpms2024-%d-%d.json"), Tile.X, Tile.Y));
		if (IFileManager::Get().FileExists(*Job->Path)) { OsdsSavedPlaces::Touch(Job->Path); Job->bDone = true; return Job; }
		// The service asked us to wait: this tile builds without its records, and asks again when it is built again.
		const FString Address = Url(Tile);
		if (OsdsHostPause::IsPaused(Address)) { Job->bDone = true; return Job; }
		const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
		Request->SetURL(Address);
		Request->SetVerb(TEXT("GET"));
		Request->SetHeader(TEXT("User-Agent"), OsdsUserAgent::Get());
		Request->SetTimeout(20.0f);
		Request->SetDelegateThreadPolicy(EHttpRequestDelegateThreadPolicy::CompleteOnHttpThread);
		Request->OnProcessRequestComplete().BindLambda([Job, Address](FHttpRequestPtr, FHttpResponsePtr Response, bool bConnected)
		{
			OsdsHostPause::Heard(Address, Response);
			if (bConnected && Response.IsValid() && Response->GetResponseCode() == 200)
			{
				FString Body = Response->GetContentAsString();
				// Only a real answer is kept (the service reports its errors with code 200 too).
				if (Body.Contains(TEXT("\"features\"")))
				{
					FFileHelper::SaveStringToFile(Body, *Job->Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
					FScopeLock Guard(&Job->Lock);
					Job->Body = MoveTemp(Body);
				}
			}
			Job->bDone = true;
		});
		Request->ProcessRequest();
		return Job;
	}

	bool Finish(FJob& Job, double Seconds, TArray<FRecord>& Out)
	{
		const double Until = FPlatformTime::Seconds() + Seconds;
		while (!Job.bDone && FPlatformTime::Seconds() < Until) FPlatformProcess::Sleep(0.02f);
		if (!Job.bDone) return false;
		FString Body;
		{
			FScopeLock Guard(&Job.Lock);
			Body = Job.Body;
		}
		if (Body.IsEmpty() && !FFileHelper::LoadFileToString(Body, *Job.Path)) return false;
		FString Error;
		if (!Parse(Body, Job.Tile, Out, Error))
		{
			UE_LOG(LogOsdsRoadMemory, Warning, TEXT("Road records %s: %s"), *OsdsTileName(Job.Tile), *Error);
			return false;
		}
		return Out.Num() > 0;
	}
}
