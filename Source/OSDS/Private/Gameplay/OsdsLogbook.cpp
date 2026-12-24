// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsLogbook.h"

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

DEFINE_LOG_CATEGORY_STATIC(LogOsdsLogbook, Log, All);

namespace
{
	double OneDecimal(double V) { return FMath::RoundToDouble(V * 10.0) / 10.0; }

	/** A number field that is a finite amount, else 0. */
	double Amount(const FJsonObject& O, const TCHAR* Field)
	{
		double V = 0.0;
		return O.TryGetNumberField(Field, V) && FMath::IsFinite(V) && V > 0.0 ? V : 0.0;
	}
}

FOsdsLogbook& FOsdsLogbook::Get()
{
	static FOsdsLogbook Book;
	static const bool bLoaded = []()
	{
		Book.bPersistent = OsdsPreferences::IsEnabled();
		FString Text;
		if (Book.bPersistent && FFileHelper::LoadFileToString(Text, *Path(), FFileHelper::EHashOptions::None, FILEREAD_Silent) && !Book.FromJson(Text))
		{
			// Damaged, or from a newer game: start a new book and keep that file for its owner.
			const FString Old = Path() + TEXT(".old");
			IFileManager::Get().Move(*Old, *Path(), true);
			UE_LOG(LogOsdsLogbook, Display, TEXT("The logbook could not be read: a new one starts, the old file is %s"), *Old);
		}
		return true;
	}();
	(void)bLoaded;
	return Book;
}

FString FOsdsLogbook::Path()
{
	return FPaths::Combine(FPaths::GetPath(OsdsPreferences::Path()), TEXT("logbook.json"));
}

void FOsdsLogbook::AddDriving(const FString& CarId, const FString& CarName, double DistanceM, double TimeS)
{
	if (CarId.IsEmpty() || !(DistanceM > 0.0) || !FMath::IsFinite(DistanceM) || !(TimeS >= 0.0) || !FMath::IsFinite(TimeS)) return;
	FOsdsLogbookCar* Car = CarList.FindByPredicate([&](const FOsdsLogbookCar& C) { return C.CarId == CarId; });
	if (!Car)
	{
		Car = &CarList.AddDefaulted_GetRef();
		Car->CarId = CarId;
	}
	if (!CarName.IsEmpty()) Car->CarName = CarName;
	Car->DistanceM += DistanceM;
	Car->TimeS += TimeS;
	bChanged = true;
}

bool FOsdsLogbook::AddState(const FString& Code)
{
	const FString Up = Code.ToUpper();
	if (Up.Len() != 2 || !FChar::IsAlpha(Up[0]) || !FChar::IsAlpha(Up[1]) || StateList.Contains(Up)) return false;
	StateList.Add(Up);
	bChanged = true;
	return true;
}

void FOsdsLogbook::AddTrip(const FOsdsLogbookTrip& Trip)
{
	TripList.Add(Trip);
	if (TripList.Num() > MaxTrips) TripList.RemoveAt(0, TripList.Num() - MaxTrips);
	++NumTrips;
	bChanged = true;
}

void FOsdsLogbook::SetLastPlace(const FOsdsLastPlace& Place)
{
	if (!FMath::IsFinite(Place.Lon) || !FMath::IsFinite(Place.Lat) || FMath::Abs(Place.Lat) > 82.0 || FMath::Abs(Place.Lon) > 180.0) return;
	if (LastPlace.IsSet() && LastPlace->Title == Place.Title && LastPlace->TrackId == Place.TrackId)
	{
		const double M = FVector2d((Place.Lon - LastPlace->Lon) * 111320.0 * FMath::Cos(FMath::DegreesToRadians(Place.Lat)), (Place.Lat - LastPlace->Lat) * 110574.0).Size();
		if (M < 20.0) return;
	}
	LastPlace = Place;
	bChanged = true;
}

double FOsdsLogbook::TotalDistanceM() const
{
	double S = 0.0;
	for (const FOsdsLogbookCar& C : CarList) S += C.DistanceM;
	return S;
}

double FOsdsLogbook::TotalTimeS() const
{
	double S = 0.0;
	for (const FOsdsLogbookCar& C : CarList) S += C.TimeS;
	return S;
}

FString FOsdsLogbook::ToJson() const
{
	const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetNumberField(TEXT("version"), Version);
	// For a reader of the file; the game adds the cars up itself.
	Root->SetNumberField(TEXT("distance_m"), OneDecimal(TotalDistanceM()));
	Root->SetNumberField(TEXT("time_s"), OneDecimal(TotalTimeS()));
	TArray<TSharedPtr<FJsonValue>> Cars, States, Trips;
	for (const FOsdsLogbookCar& C : CarList)
	{
		const TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
		O->SetStringField(TEXT("car"), C.CarId);
		O->SetStringField(TEXT("car_name"), C.CarName);
		O->SetNumberField(TEXT("distance_m"), OneDecimal(C.DistanceM));
		O->SetNumberField(TEXT("time_s"), OneDecimal(C.TimeS));
		Cars.Add(MakeShared<FJsonValueObject>(O));
	}
	for (const FString& S : StateList) States.Add(MakeShared<FJsonValueString>(S));
	for (const FOsdsLogbookTrip& T : TripList)
	{
		const TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
		O->SetStringField(TEXT("from"), T.From);
		O->SetStringField(TEXT("to"), T.To);
		O->SetNumberField(TEXT("distance_m"), OneDecimal(T.DistanceM));
		O->SetNumberField(TEXT("time_s"), OneDecimal(T.TimeS));
		O->SetStringField(TEXT("date"), T.Date);
		Trips.Add(MakeShared<FJsonValueObject>(O));
	}
	Root->SetArrayField(TEXT("cars"), Cars);
	Root->SetArrayField(TEXT("states"), States);
	Root->SetNumberField(TEXT("trip_count"), NumTrips);
	Root->SetArrayField(TEXT("trips"), Trips);
	if (LastPlace.IsSet())
	{
		const TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
		O->SetStringField(TEXT("title"), LastPlace->Title);
		if (!LastPlace->TrackId.IsEmpty()) O->SetStringField(TEXT("track"), LastPlace->TrackId);
		O->SetNumberField(TEXT("lon"), FMath::RoundToDouble(LastPlace->Lon * 1.0e7) / 1.0e7);
		O->SetNumberField(TEXT("lat"), FMath::RoundToDouble(LastPlace->Lat * 1.0e7) / 1.0e7);
		O->SetNumberField(TEXT("bearing_deg"), OneDecimal(LastPlace->BearingDeg));
		Root->SetObjectField(TEXT("last_place"), O);
	}
	FString Text;
	const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Text);
	FJsonSerializer::Serialize(Root, Writer);
	return Text;
}

bool FOsdsLogbook::FromJson(const FString& Json)
{
	CarList.Reset();
	StateList.Reset();
	TripList.Reset();
	NumTrips = 0;
	LastPlace.Reset();
	bChanged = false;
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
	double FileVersion = 0.0;
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid() || !Root->TryGetNumberField(TEXT("version"), FileVersion)
		|| FileVersion < 1.0 || FileVersion > Version) return false;
	const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
	const TSharedPtr<FJsonObject>* O = nullptr;
	if (Root->TryGetArrayField(TEXT("cars"), List))
	{
		for (const TSharedPtr<FJsonValue>& V : *List)
		{
			FString Id, Name;
			if (!V.IsValid() || !V->TryGetObject(O) || !(*O)->TryGetStringField(TEXT("car"), Id)) continue;
			(*O)->TryGetStringField(TEXT("car_name"), Name);
			AddDriving(Id, Name, Amount(**O, TEXT("distance_m")), Amount(**O, TEXT("time_s")));
		}
	}
	if (Root->TryGetArrayField(TEXT("states"), List))
	{
		FString Code;
		for (const TSharedPtr<FJsonValue>& V : *List) if (V.IsValid() && V->TryGetString(Code)) AddState(Code);
	}
	if (Root->TryGetArrayField(TEXT("trips"), List))
	{
		for (const TSharedPtr<FJsonValue>& V : *List)
		{
			if (!V.IsValid() || !V->TryGetObject(O)) continue;
			FOsdsLogbookTrip T;
			(*O)->TryGetStringField(TEXT("from"), T.From);
			(*O)->TryGetStringField(TEXT("to"), T.To);
			(*O)->TryGetStringField(TEXT("date"), T.Date);
			T.DistanceM = Amount(**O, TEXT("distance_m"));
			T.TimeS = Amount(**O, TEXT("time_s"));
			T.From = OsdsTracks::ShownTitle(T.From);
			T.To = OsdsTracks::ShownTitle(T.To);
			AddTrip(T);
		}
	}
	if (Root->TryGetObjectField(TEXT("last_place"), O))
	{
		FOsdsLastPlace P;
		(*O)->TryGetStringField(TEXT("title"), P.Title);
		P.Title = OsdsTracks::ShownTitle(P.Title);
		(*O)->TryGetStringField(TEXT("track"), P.TrackId);
		P.TrackId = OsdsTracks::IdNow(P.TrackId);
		(*O)->TryGetNumberField(TEXT("bearing_deg"), P.BearingDeg);
		if ((*O)->TryGetNumberField(TEXT("lon"), P.Lon) && (*O)->TryGetNumberField(TEXT("lat"), P.Lat)) SetLastPlace(P);
	}
	NumTrips = FMath::Max(NumTrips, static_cast<int32>(FMath::Min(Amount(*Root, TEXT("trip_count")), 1.0e9)));
	bChanged = false;
	return true;
}

bool FOsdsLogbook::Write(const FString& Final, const FString& Text)
{
	const FString Temp = Final + FString::Printf(TEXT(".%u.tmp"), FPlatformProcess::GetCurrentProcessId());
	return FFileHelper::SaveStringToFile(Text, *Temp, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)
		&& IFileManager::Get().Move(*Final, *Temp, /*bReplace=*/ true);
}

void FOsdsLogbook::Tick(double NowS)
{
	if (!bPersistent || !IsSaveDue(NowS) || (Writing.IsValid() && !Writing.IsReady())) return;
	LastSaveS = NowS;
	bChanged = false;
	Writing = Async(EAsyncExecution::ThreadPool, [Final = Path(), Text = ToJson()]() { return Write(Final, Text); });
}

void FOsdsLogbook::Flush()
{
	if (!bPersistent) return;
	if (Writing.IsValid()) Writing.Wait();
	if (!bChanged) return;
	bChanged = false;
	Write(Path(), ToJson());
}

FString FOsdsLogbook::TimeText(double Seconds)
{
	const int64 Minutes = FMath::FloorToInt64(FMath::Max(Seconds, 0.0) / 60.0);
	return Minutes >= 60 ? FString::Printf(TEXT("%lld h %02lld min"), Minutes / 60, Minutes % 60) : FString::Printf(TEXT("%lld min"), Minutes);
}
