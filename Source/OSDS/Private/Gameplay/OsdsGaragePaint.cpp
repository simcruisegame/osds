// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsGaragePaint.h"

#include "Algo/AllOf.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Presentation/OsdsCarPresentationComponent.h"
#include "Presentation/OsdsPresentationProfile.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#else
#include <cstdio>
#endif

namespace OsdsGaragePaint
{
	namespace
	{
		using FPalettes = TMap<FString, TArray<FChoice>>;

		FPalettes LoadPalettes()
		{
			FString Text;
			TSharedPtr<FJsonObject> Root;
			const FString Path = FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Vehicles"), TEXT("GaragePaint.json"));
			if (!FFileHelper::LoadFileToString(Text, *Path) ||
				!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid())
			{
				return {};
			}

			FPalettes Result;
			for (const auto& Pair : Root->Values)
			{
				const TSharedPtr<FJsonObject>* Car;
				const TArray<TSharedPtr<FJsonValue>>* Colors;
				if (!Pair.Value->TryGetObject(Car) || !(*Car)->TryGetArrayField(TEXT("colors"), Colors)) continue;

				TArray<FChoice> Palette = { {TEXT("default"), TEXT("Original"), FLinearColor::Black} };
				for (const TSharedPtr<FJsonValue>& Value : *Colors)
				{
					const TSharedPtr<FJsonObject>* Color;
					FString Id, Name, Hex;
					if (!Value->TryGetObject(Color) || !(*Color)->TryGetStringField(TEXT("id"), Id) || Id.IsEmpty() ||
						!(*Color)->TryGetStringField(TEXT("name"), Name) || Name.IsEmpty() ||
						!(*Color)->TryGetStringField(TEXT("base"), Hex) || Hex.Len() != 6 ||
						Palette.ContainsByPredicate([&Id](const FChoice& Choice) { return Choice.Id == Id; }))
					{
						continue;
					}
					if (Algo::AllOf(Hex, [](TCHAR Digit) { return FChar::IsHexDigit(Digit); }))
					{
						Palette.Add({MoveTemp(Id), MoveTemp(Name), FLinearColor::FromSRGBColor(FColor::FromHex(Hex))});
					}
				}
				if (Palette.Num() > 1) Result.Add(Pair.Key, MoveTemp(Palette));
			}
			return Result;
		}

		FString SavePath(const FString& CarId, const FString& SaveDir)
		{
			return FPaths::Combine(SaveDir, FString::Printf(TEXT("garage-paint-%s.txt"), *CarId));
		}

		bool ReplaceSave(const FString& Path, const FString& Temp)
		{
			IFileManager& Files = IFileManager::Get();
			const FString Dest = Files.ConvertToAbsolutePathForExternalAppForWrite(*Path);
			const FString Source = Files.ConvertToAbsolutePathForExternalAppForWrite(*Temp);
			// IFileManager::Move removes the previous save before moving the new one.
#if PLATFORM_WINDOWS
			return ::MoveFileExW(*Source, *Dest, MOVEFILE_REPLACE_EXISTING) != 0;
#else
			return std::rename(TCHAR_TO_UTF8(*Source), TCHAR_TO_UTF8(*Dest)) == 0;
#endif
		}
	}

	const TArray<FChoice>& Choices(const FString& CarId)
	{
		static const FPalettes Palettes = LoadPalettes();
		static const TArray<FChoice> Empty;
		const TArray<FChoice>* Palette = Palettes.Find(CarId);
		return Palette ? *Palette : Empty;
	}

	int32 LoadChoice(const FString& CarId, const FString& SaveDir)
	{
		const TArray<FChoice>& Palette = Choices(CarId);
		FString Id;
		if (Palette.IsEmpty() || !FFileHelper::LoadFileToString(Id, *SavePath(CarId, SaveDir))) return 0;
		Id.TrimStartAndEndInline();
		return FMath::Max(0, Palette.IndexOfByPredicate([&Id](const FChoice& Choice) { return Choice.Id == Id; }));
	}

	bool SaveChoice(const FString& CarId, const FString& SaveDir, int32 Index)
	{
		const TArray<FChoice>& Palette = Choices(CarId);
		if (!Palette.IsValidIndex(Index)) return false;
		IFileManager& Files = IFileManager::Get();
		Files.MakeDirectory(*SaveDir, true);
		const FString Path = SavePath(CarId, SaveDir);
		const FString Temp = Path + TEXT(".") + FGuid::NewGuid().ToString(EGuidFormats::Digits) + TEXT(".tmp");
		if (FFileHelper::SaveStringToFile(Palette[Index].Id, *Temp) && ReplaceSave(Path, Temp)) return true;
		Files.Delete(*Temp, false, true);
		return false;
	}

	bool ApplyChoice(UOsdsCarPresentationComponent& Car, int32 Index)
	{
		const FOsdsCarPresentationProfile* Profile = Car.GetProfile();
		const TArray<FChoice>& Palette = Choices(Car.GetCarId());
		if (!Profile || !Palette.IsValidIndex(Index)) return false;
		const FLinearColor* Tint = Profile->RoleTints.Find(EOsdsCarMaterialRole::Paint);
		const FLinearColor Original = Tint ? *Tint : Profile->Paint.BaseColor;
		return Car.SetPaintColor(Index == 0 ? Original : Palette[Index].BaseColor);
	}
}
