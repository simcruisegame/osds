// Copyright OSDS contributors. All Rights Reserved.

#include "Environment/OsdsColourLook.h"

#include "Dom/JsonObject.h"
#include "Knowledge/OsdsClimate.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsColourLook, Log, All);

FOsdsColourLook FOsdsColourLook::Scaled(float Strength) const
{
	const float S = FMath::Clamp(Strength, 0.0f, 1.0f);
	FOsdsColourLook Out = *this;
	Out.Saturation = FMath::Lerp(1.0f, Saturation, S);
	Out.Contrast = FMath::Lerp(1.0f, Contrast, S);
	Out.Gain = FMath::Lerp(FLinearColor::White, Gain, S);
	Out.Gain.A = 1.0f;
	if (S <= 0.0f) { Out.Name.Reset(); }
	return Out;
}

FString OsdsColourLooks::DataPath()
{
	return FPaths::Combine(FPaths::ProjectDir(), TEXT("data"), TEXT("look"), TEXT("looks.json"));
}

bool OsdsColourLooks::Parse(const FString& Json, TMap<FString, FOsdsColourLook>& OutByClass, FString& OutError)
{
	OutByClass.Reset();
	TSharedPtr<FJsonObject> Root;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Root) || !Root.IsValid())
	{
		OutError = TEXT("not JSON");
		return false;
	}
	const TSharedPtr<FJsonObject>* Classes = nullptr;
	if (!Root->TryGetObjectField(TEXT("classes"), Classes) || !Classes)
	{
		OutError = TEXT("no \"classes\" object");
		return false;
	}
	for (const TPair<FString, TSharedPtr<FJsonValue>>& Entry : (*Classes)->Values)
	{
		const TSharedPtr<FJsonObject> Obj = Entry.Value.IsValid() ? Entry.Value->AsObject() : nullptr;
		if (!Obj.IsValid()) { continue; }
		FOsdsColourLook Look;
		Look.Name = Entry.Key;
		double Value = 1.0;
		// Clamped to the fitter's limits again: a hand edit cannot repaint a climate.
		if (Obj->TryGetNumberField(TEXT("saturation"), Value)) { Look.Saturation = FMath::Clamp(static_cast<float>(Value), 0.7f, 1.4f); }
		if (Obj->TryGetNumberField(TEXT("contrast"), Value)) { Look.Contrast = FMath::Clamp(static_cast<float>(Value), 0.8f, 1.3f); }
		const TArray<TSharedPtr<FJsonValue>>* Gain = nullptr;
		if (Obj->TryGetArrayField(TEXT("gain"), Gain) && Gain && Gain->Num() == 3)
		{
			Look.Gain = FLinearColor(
				FMath::Clamp(static_cast<float>((*Gain)[0]->AsNumber()), 0.9f, 1.1f),
				FMath::Clamp(static_cast<float>((*Gain)[1]->AsNumber()), 0.9f, 1.1f),
				FMath::Clamp(static_cast<float>((*Gain)[2]->AsNumber()), 0.9f, 1.1f), 1.0f);
		}
		OutByClass.Add(Entry.Key, Look);
	}
	return true;
}

FOsdsColourLook OsdsColourLooks::Pick(const TMap<FString, FOsdsColourLook>& ByClass, const FString& KoppenCode)
{
	// "default": the look of a place whose class and group have no fit of their own (and of an
	// unknown place), so the camera is never left at the engine's flat neutral.
	const FOsdsColourLook* Default = ByClass.Find(TEXT("default"));
	if (KoppenCode.IsEmpty())
	{
		return Default ? *Default : FOsdsColourLook();
	}
	if (const FOsdsColourLook* Found = ByClass.Find(KoppenCode))
	{
		return *Found;
	}
	// The group's mean (the first letter: A tropical, B arid, C temperate, D continental, E polar).
	FOsdsColourLook Mean;
	int32 Count = 0;
	FLinearColor GainSum(0, 0, 0, 0);
	float SatSum = 0.0f, ContrastSum = 0.0f;
	for (const TPair<FString, FOsdsColourLook>& Entry : ByClass)
	{
		if (!Entry.Key.IsEmpty() && Entry.Key[0] == KoppenCode[0])
		{
			SatSum += Entry.Value.Saturation;
			ContrastSum += Entry.Value.Contrast;
			GainSum += Entry.Value.Gain;
			++Count;
		}
	}
	if (Count == 0)
	{
		return Default ? *Default : FOsdsColourLook();
	}
	Mean.Name = FString::Printf(TEXT("%c (group of %d)"), KoppenCode[0], Count);
	Mean.Saturation = SatSum / Count;
	Mean.Contrast = ContrastSum / Count;
	Mean.Gain = GainSum / static_cast<float>(Count);
	Mean.Gain.A = 1.0f;
	return Mean;
}

FOsdsColourLook OsdsColourLooks::At(double LatDeg, double LonDeg)
{
	static TMap<FString, FOsdsColourLook> ByClass;
	static bool bLoaded = false;
	if (!bLoaded)
	{
		bLoaded = true;
		FString Json, Error;
		if (!FFileHelper::LoadFileToString(Json, *DataPath()))
		{
			UE_LOG(LogOsdsColourLook, Display, TEXT("No colour looks at %s: neutral everywhere."), *DataPath());
		}
		else if (!Parse(Json, ByClass, Error))
		{
			UE_LOG(LogOsdsColourLook, Warning, TEXT("Colour looks %s: %s; neutral everywhere."), *DataPath(), *Error);
		}
	}
	const uint8 Class = OsdsClimate::KoppenAt(LatDeg, LonDeg);
	return Pick(ByClass, Class ? FString(OsdsClimate::KoppenCode(Class)) : FString());
}
