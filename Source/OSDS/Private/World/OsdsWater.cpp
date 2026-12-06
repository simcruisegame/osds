// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsWater.h"

#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "World/OsdsGeo.h"
#include "World/OsdsTileData.h"

namespace
{
	bool HasTag(const FString& Tags, const TCHAR* Tag)
	{
		TArray<FString> Parts;
		Tags.ParseIntoArray(Parts, TEXT(","));
		return Parts.Contains(Tag);
	}

	/** Even-odd over every ring (holes included), tile units. */
	bool Inside(const TArray<TArray<FVector2d>>& Rings, const FVector2d& P)
	{
		bool bIn = false;
		for (const TArray<FVector2d>& Ring : Rings)
		{
			for (int32 i = 0, j = Ring.Num() - 1; i < Ring.Num(); j = i++)
			{
				const FVector2d& A = Ring[i];
				const FVector2d& B = Ring[j];
				if ((A.Y > P.Y) != (B.Y > P.Y) && P.X < (B.X - A.X) * (P.Y - A.Y) / (B.Y - A.Y) + A.X)
				{
					bIn = !bIn;
				}
			}
		}
		return bIn;
	}
}

namespace OsdsWater
{
	EOsdsWaterReason ReasonFor(const FOsdsLandPolygon& Land)
	{
		if (Land.Layer != TEXT("water"))
		{
			return EOsdsWaterReason::NotWater;
		}
		// Under the ground first: a culverted stream is never seen, whatever its season.
		if (HasTag(Land.Tags, TEXT("tunnel")))
		{
			return EOsdsWaterReason::Culvert;
		}
		if (HasTag(Land.Tags, TEXT("intermittent")))
		{
			return EOsdsWaterReason::Intermittent;
		}
		if (Land.Class == TEXT("swimming_pool"))
		{
			return EOsdsWaterReason::Pool;
		}
		if (Land.Class == TEXT("ocean") || Land.Class == TEXT("sea") || Land.Class == TEXT("bay"))
		{
			return EOsdsWaterReason::Sea;
		}
		return EOsdsWaterReason::Open;
	}

	bool IsDrawn(EOsdsWaterReason Reason)
	{
		return Reason == EOsdsWaterReason::Open || Reason == EOsdsWaterReason::Sea;
	}

	bool IsWet(EOsdsWaterReason Reason)
	{
		return IsDrawn(Reason) || Reason == EOsdsWaterReason::Pool;
	}

	const TCHAR* Code(EOsdsWaterReason Reason)
	{
		switch (Reason)
		{
		case EOsdsWaterReason::Open: return TEXT("open");
		case EOsdsWaterReason::Sea: return TEXT("sea");
		case EOsdsWaterReason::Pool: return TEXT("pool");
		case EOsdsWaterReason::Intermittent: return TEXT("intermittent");
		case EOsdsWaterReason::Culvert: return TEXT("culvert");
		default: return TEXT("none");
		}
	}

	FColor ViewColour(EOsdsWaterReason Reason)
	{
		switch (Reason)
		{
		case EOsdsWaterReason::Open: return FColor(30, 90, 200);          // blue: drawn
		case EOsdsWaterReason::Sea: return FColor(10, 40, 120);           // dark blue: drawn
		case EOsdsWaterReason::Pool: return FColor(80, 220, 230);         // cyan: wet, not drawn here
		case EOsdsWaterReason::Intermittent: return FColor(230, 170, 40); // amber: dry ground
		case EOsdsWaterReason::Culvert: return FColor(200, 60, 200);      // magenta: dry ground
		default: return FColor(24, 24, 24);
		}
	}

	FString Describe(const FOsdsTileData& Data)
	{
		int32 Counts[static_cast<int32>(EOsdsWaterReason::Count)] = {};
		for (const FOsdsLandPolygon& L : Data.Land)
		{
			++Counts[static_cast<int32>(ReasonFor(L))];
		}
		FString Out;
		for (int32 R = 1; R < static_cast<int32>(EOsdsWaterReason::Count); ++R)
		{
			if (Counts[R] == 0) continue;
			const EOsdsWaterReason Reason = static_cast<EOsdsWaterReason>(R);
			Out += FString::Printf(TEXT("%s%s %d%s"), Out.IsEmpty() ? TEXT("") : TEXT(", "), Code(Reason), Counts[R],
				IsDrawn(Reason) ? TEXT("") : TEXT(" (not drawn)"));
		}
		return Out;
	}

	bool WriteReasonView(const FOsdsTileData& Data, int32 Size, FString* OutPath)
	{
		TArray<const FOsdsLandPolygon*> Water;
		for (const FOsdsLandPolygon& L : Data.Land)
		{
			if (ReasonFor(L) != EOsdsWaterReason::NotWater) Water.Add(&L);
		}
		if (Water.IsEmpty() || Size <= 0)
		{
			return false;
		}
		TArray<FColor> Px;
		Px.Init(ViewColour(EOsdsWaterReason::NotWater), Size * Size);
		for (int32 y = 0; y < Size; ++y)
		for (int32 x = 0; x < Size; ++x)
		{
			const FVector2d P((x + 0.5) / Size, (y + 0.5) / Size);
			// Later polygons on top, as the tile draws them.
			for (const FOsdsLandPolygon* L : Water)
			{
				if (Inside(L->Rings, P)) Px[y * Size + x] = ViewColour(ReasonFor(*L));
			}
		}
		// A tile builds on a worker: only the game thread may load the module (it asserts otherwise).
		IImageWrapperModule* Module = FModuleManager::GetModulePtr<IImageWrapperModule>(TEXT("ImageWrapper"));
		if (!Module && IsInGameThread()) Module = &FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
		if (!Module) return false;
		const TSharedPtr<IImageWrapper> Png = Module->CreateImageWrapper(EImageFormat::PNG);
		if (!Png.IsValid() || !Png->SetRaw(Px.GetData(), Px.Num() * sizeof(FColor), Size, Size, ERGBFormat::BGRA, 8)) return false;
		const FString Path = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Scan"), TEXT("view"), OsdsTileName(Data.Id) + TEXT("-water.png"));
		const TArray64<uint8> Bytes = Png->GetCompressed();
		if (OutPath) *OutPath = Path;
		return FFileHelper::SaveArrayToFile(TArrayView64<const uint8>(Bytes.GetData(), Bytes.Num()), *Path);
	}
}
