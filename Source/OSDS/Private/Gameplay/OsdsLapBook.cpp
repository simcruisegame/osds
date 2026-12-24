// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsLapBook.h"

#include "Async/Async.h"
#include "Dom/JsonObject.h"
#include "Gameplay/OsdsPreferences.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "World/OsdsTracks.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsLapBook, Log, All);

namespace
{
	/** The write in hand (the game thread's only). */
	TFuture<void> LapBookWrite;

	double Round(double V, double Step)
	{
		return FMath::RoundToDouble(V / Step) * Step;
	}

	TArray<TSharedPtr<FJsonValue>> Numbers(const double* V, int32 N)
	{
		TArray<TSharedPtr<FJsonValue>> Out;
		for (int32 i = 0; i < N; ++i) Out.Add(MakeShared<FJsonValueNumber>(Round(V[i], 0.0001)));
		return Out;
	}

	void ReadNumbers(const TSharedPtr<FJsonObject>& O, const TCHAR* Field, double* Out, int32 N)
	{
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (!O->TryGetArrayField(Field, A) || A->Num() != N) return;
		for (int32 i = 0; i < N; ++i)
		{
			const double V = (*A)[i]->AsNumber();
			Out[i] = FMath::IsFinite(V) && V > 0.0 ? V : 0.0;
		}
	}
}

FOsdsLapReference FOsdsLapRecord::ToReference() const
{
	FOsdsLapReference Ref;
	Ref.LapS = LapS;
	Ref.Trace = Trace;
	return Ref;
}

FOsdsLapBook& FOsdsLapBook::Get()
{
	static FOsdsLapBook Book = []()
	{
		FOsdsLapBook B;
		B.bPersistent = OsdsPreferences::IsEnabled();
		FString Text;
		if (B.bPersistent && FFileHelper::LoadFileToString(Text, *Path(), FFileHelper::EHashOptions::None, FILEREAD_Silent) && !B.FromJson(Text))
		{
			// As the logbook: start a new book and keep that file for its owner.
			const FString Old = Path() + TEXT(".old");
			IFileManager::Get().Move(*Old, *Path(), true);
			UE_LOG(LogOsdsLapBook, Display, TEXT("The lap book could not be read: a new one starts, the old file is %s"), *Old);
		}
		return B;
	}();
	return Book;
}

FString FOsdsLapBook::Path()
{
	return FPaths::Combine(FPaths::GetPath(OsdsPreferences::Path()), TEXT("laps.json"));
}

const FOsdsLapRecord* FOsdsLapBook::Find(const FString& TrackId, const FString& CarId) const
{
	return Recs.FindByPredicate([&](const FOsdsLapRecord& R) { return R.TrackId == TrackId && R.CarId == CarId && !R.IsOlder(); });
}

const FOsdsLapRecord* FOsdsLapBook::FindOlder(const FString& TrackId, const FString& CarId) const
{
	const FOsdsLapRecord* Best = nullptr;
	for (const FOsdsLapRecord& R : Recs)
	{
		if (R.TrackId == TrackId && R.CarId == CarId && R.IsOlder() && (!Best || R.LapS < Best->LapS)) Best = &R;
	}
	return Best;
}

bool FOsdsLapBook::Keep(const FOsdsLapRecord& Lap)
{
	if (Lap.bRace || Lap.TrackId.IsEmpty() || Lap.CarId.IsEmpty() || !(Lap.LapS > 0.0)) return false;
	FOsdsLapRecord* R = Recs.FindByPredicate([&](const FOsdsLapRecord& E) { return E.TrackId == Lap.TrackId && E.CarId == Lap.CarId && E.Physics == Lap.Physics; });
	if (!R)
	{
		Recs.Add(Lap);
		return true;
	}
	for (int32 i = 0; i < 3; ++i)
	{
		const double S = Lap.BestSectorS[i] > 0.0 ? Lap.BestSectorS[i] : Lap.SectorS[i];
		if (S > 0.0 && (R->BestSectorS[i] <= 0.0 || S < R->BestSectorS[i])) R->BestSectorS[i] = S;
	}
	if (R->LapS > 0.0 && Lap.LapS >= R->LapS) return false;
	const TArray<double> KeepBest = { R->BestSectorS[0], R->BestSectorS[1], R->BestSectorS[2] };
	*R = Lap;
	for (int32 i = 0; i < 3; ++i)
	{
		if (KeepBest[i] > 0.0 && (R->BestSectorS[i] <= 0.0 || KeepBest[i] < R->BestSectorS[i])) R->BestSectorS[i] = KeepBest[i];
	}
	return true;
}

bool FOsdsLapBook::SetStartLine(const FOsdsLapGate& Gate)
{
	FOsdsLapSplit Line;
	Line.Lon = Gate.OriginLon;
	Line.Lat = Gate.OriginLat;
	Line.BearingDeg = Gate.BearingDeg;
	const FOsdsLapSplit* Saved = StartByTrack.Find(Gate.TrackId);
	if (Saved)
	{
		const double EastM = (Line.Lon - Saved->Lon) * 111320.0 * FMath::Cos(FMath::DegreesToRadians(Line.Lat));
		const double NorthM = (Line.Lat - Saved->Lat) * 110574.0;
		// The saved line stays, so that many small moves add up to one that is seen.
		if (FVector2d(EastM, NorthM).Size() <= SameLineM && FMath::Abs(FMath::FindDeltaAngleDegrees(Saved->BearingDeg, Line.BearingDeg)) <= SameLineDeg) return false;
	}
	StartByTrack.Add(Gate.TrackId, Line);
	bool bDropped = SplitsByTrack.Remove(Gate.TrackId) > 0;
	for (FOsdsLapRecord& R : Recs)
	{
		if (R.TrackId != Gate.TrackId) continue;
		for (int32 i = 0; i < 3; ++i) R.SectorS[i] = R.BestSectorS[i] = 0.0;
		R.Trace.Reset();
		bDropped = true;
	}
	return bDropped;
}

bool FOsdsLapBook::FindSplits(const FString& TrackId, TArray<FOsdsLapSplit>& Out) const
{
	const TArray<FOsdsLapSplit>* S = SplitsByTrack.Find(TrackId);
	if (!S || S->Num() != 2) return false;
	Out = *S;
	return true;
}

void FOsdsLapBook::SetSplits(const FString& TrackId, const TArray<FOsdsLapSplit>& Splits)
{
	if (Splits.Num() == 2) SplitsByTrack.Add(TrackId, Splits);
}

void FOsdsLapBook::MarkOlder(const FString& TrackId)
{
	for (FOsdsLapRecord& R : Recs) if (R.TrackId == TrackId) R.Physics.Reset();
}

FString FOsdsLapBook::ToJson() const
{
	TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetNumberField(TEXT("version"), FileVersion);
	TSharedRef<FJsonObject> Tracks = MakeShared<FJsonObject>();
	auto TrackObject = [&](const FString& Id)
	{
		const TSharedPtr<FJsonObject>* Existing = nullptr;
		if (Tracks->TryGetObjectField(Id, Existing)) return *Existing;
		TSharedPtr<FJsonObject> T = MakeShared<FJsonObject>();
		T->SetObjectField(TEXT("cars"), MakeShared<FJsonObject>());
		Tracks->SetObjectField(Id, T);
		return T;
	};
	for (const TPair<FString, TArray<FOsdsLapSplit>>& Pair : SplitsByTrack)
	{
		TArray<TSharedPtr<FJsonValue>> Lines;
		for (const FOsdsLapSplit& S : Pair.Value)
		{
			const double V[3] = { Round(S.Lat, 1.0e-7), Round(S.Lon, 1.0e-7), Round(S.BearingDeg, 0.01) };
			TArray<TSharedPtr<FJsonValue>> Line;
			for (const double X : V) Line.Add(MakeShared<FJsonValueNumber>(X));
			Lines.Add(MakeShared<FJsonValueArray>(Line));
		}
		TrackObject(Pair.Key)->SetArrayField(TEXT("splits"), Lines);
	}
	for (const FOsdsLapRecord& R : Recs)
	{
		TSharedRef<FJsonObject> Car = MakeShared<FJsonObject>();
		Car->SetNumberField(TEXT("lap_s"), Round(R.LapS, 0.0001));
		Car->SetArrayField(TEXT("sectors_s"), Numbers(R.SectorS, 3));
		Car->SetArrayField(TEXT("best_sectors_s"), Numbers(R.BestSectorS, 3));
		Car->SetStringField(TEXT("date"), R.Date);
		Car->SetStringField(TEXT("car_name"), R.CarName);
		if (!R.Physics.IsEmpty()) Car->SetStringField(TEXT("physics"), R.Physics);
		// The path as x, y (m, east and north of the start line's point) and t (s), flat.
		TArray<TSharedPtr<FJsonValue>> Path;
		Path.Reserve(R.Trace.Num() * 3);
		for (const FVector3d& P : R.Trace)
		{
			Path.Add(MakeShared<FJsonValueNumber>(Round(P.X, 0.01)));
			Path.Add(MakeShared<FJsonValueNumber>(Round(P.Y, 0.01)));
			Path.Add(MakeShared<FJsonValueNumber>(Round(P.Z, 0.0001)));
		}
		Car->SetArrayField(TEXT("path"), Path);
		const TSharedPtr<FJsonObject> Cars = TrackObject(R.TrackId)->GetObjectField(TEXT("cars"));
		const TArray<TSharedPtr<FJsonValue>>* Before = nullptr;
		TArray<TSharedPtr<FJsonValue>> Laps;
		if (Cars->TryGetArrayField(R.CarId, Before)) Laps = *Before;
		Laps.Add(MakeShared<FJsonValueObject>(Car));
		Cars->SetArrayField(R.CarId, Laps);
	}
	for (const TPair<FString, FOsdsLapSplit>& Pair : StartByTrack)
	{
		// Only where the book holds something that counts from the line.
		const TSharedPtr<FJsonObject>* Track = nullptr;
		if (!Tracks->TryGetObjectField(Pair.Key, Track)) continue;
		TArray<TSharedPtr<FJsonValue>> Line;
		for (const double X : { Round(Pair.Value.Lat, 1.0e-7), Round(Pair.Value.Lon, 1.0e-7), Round(Pair.Value.BearingDeg, 0.01) }) Line.Add(MakeShared<FJsonValueNumber>(X));
		(*Track)->SetArrayField(TEXT("start"), Line);
	}
	Root->SetObjectField(TEXT("tracks"), Tracks);
	FString Text;
	const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Text);
	FJsonSerializer::Serialize(Root, Writer);
	return Text;
}

bool FOsdsLapBook::FromJson(const FString& Json)
{
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
	const TSharedPtr<FJsonObject>* Tracks = nullptr;
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid() || !Root->TryGetObjectField(TEXT("tracks"), Tracks)) return false;
	double FromVersion = 1.0;
	Root->TryGetNumberField(TEXT("version"), FromVersion);
	if (FromVersion > FileVersion) return false;
	Recs.Reset();
	SplitsByTrack.Reset();
	StartByTrack.Reset();
	for (const TPair<FString, TSharedPtr<FJsonValue>>& T : (*Tracks)->Values)
	{
		const TSharedPtr<FJsonObject> Track = T.Value.IsValid() ? T.Value->AsObject() : nullptr;
		if (!Track.IsValid()) continue;
		const FString TrackId = OsdsTracks::IdNow(FString(*T.Key));  // some tracks have a new id since 4.6
		const TArray<TSharedPtr<FJsonValue>>* Start = nullptr;
		if (Track->TryGetArrayField(TEXT("start"), Start) && Start->Num() == 3)
		{
			FOsdsLapSplit& S = StartByTrack.Add(TrackId);
			S.Lat = (*Start)[0]->AsNumber();
			S.Lon = (*Start)[1]->AsNumber();
			S.BearingDeg = (*Start)[2]->AsNumber();
		}
		const TArray<TSharedPtr<FJsonValue>>* Lines = nullptr;
		if (Track->TryGetArrayField(TEXT("splits"), Lines) && Lines->Num() == 2)
		{
			TArray<FOsdsLapSplit> Splits;
			for (const TSharedPtr<FJsonValue>& L : *Lines)
			{
				const TArray<TSharedPtr<FJsonValue>>& V = L->AsArray();
				if (V.Num() != 3) break;
				FOsdsLapSplit S;
				S.Lat = V[0]->AsNumber();
				S.Lon = V[1]->AsNumber();
				S.BearingDeg = V[2]->AsNumber();
				Splits.Add(S);
			}
			SetSplits(TrackId, Splits);
		}
		const TSharedPtr<FJsonObject>* Cars = nullptr;
		if (!Track->TryGetObjectField(TEXT("cars"), Cars)) continue;
		for (const TPair<FString, TSharedPtr<FJsonValue>>& C : (*Cars)->Values)
		{
			if (!C.Value.IsValid()) continue;
			// Version 2: the car's laps, one for each version of the car physics. Version 1: its one lap.
			TArray<TSharedPtr<FJsonValue>> Laps;
			if (C.Value->Type == EJson::Array) Laps = C.Value->AsArray();
			else Laps.Add(C.Value);
			for (const TSharedPtr<FJsonValue>& L : Laps)
			{
				const TSharedPtr<FJsonObject>* Found = nullptr;
				if (!L.IsValid() || !L->TryGetObject(Found) || !Found->IsValid()) continue;
				const TSharedPtr<FJsonObject> Car = *Found;
				FOsdsLapRecord R;
				R.TrackId = TrackId;
				R.CarId = C.Key;
				Car->TryGetNumberField(TEXT("lap_s"), R.LapS);
				if (!(R.LapS > 0.0) || !FMath::IsFinite(R.LapS)) continue;
				// No version in the file: driven before laps carried one, so older.
				R.Physics.Reset();
				Car->TryGetStringField(TEXT("physics"), R.Physics);
				ReadNumbers(Car, TEXT("sectors_s"), R.SectorS, 3);
				ReadNumbers(Car, TEXT("best_sectors_s"), R.BestSectorS, 3);
				Car->TryGetStringField(TEXT("date"), R.Date);
				Car->TryGetStringField(TEXT("car_name"), R.CarName);
				const TArray<TSharedPtr<FJsonValue>>* Path = nullptr;
				if (Car->TryGetArrayField(TEXT("path"), Path) && Path->Num() % 3 == 0)
				{
					for (int32 i = 0; i + 2 < Path->Num(); i += 3)
					{
						R.Trace.Add(FVector3d((*Path)[i]->AsNumber(), (*Path)[i + 1]->AsNumber(), (*Path)[i + 2]->AsNumber()));
					}
				}
				Recs.Add(MoveTemp(R));
			}
		}
	}
	return true;
}

void FOsdsLapBook::Save() const
{
	if (!bPersistent) return;
	// Every car's path here is a few hundred thousand numbers to write out: not on the game's thread, at the line.
	Flush();
	LapBookWrite = Async(EAsyncExecution::ThreadPool, [Book = *this, Final = Path()]()
	{
		const FString Temp = Final + FString::Printf(TEXT(".%u.tmp"), FPlatformProcess::GetCurrentProcessId());
		if (FFileHelper::SaveStringToFile(Book.ToJson(), *Temp, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
		{
			IFileManager::Get().Move(*Final, *Temp, /*bReplace=*/ true);
		}
	});
}

void FOsdsLapBook::Flush()
{
	if (!LapBookWrite.IsValid()) return;
	LapBookWrite.Wait();
	// Let go now: a future gives its event back to the engine's pool, which is gone before this file's statics in a packaged game.
	LapBookWrite = TFuture<void>();
}
