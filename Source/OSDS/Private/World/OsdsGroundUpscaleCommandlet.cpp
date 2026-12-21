// Copyright OSDS contributors. All Rights Reserved.

#include "OsdsGroundUpscaleCommandlet.h"

#include "Atlas/OsdsAtlasClient.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Live/OsdsNeuralDetail.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "World/OsdsGeo.h"
#include "World/OsdsGroundLots.h"
#include "World/OsdsGroundUpscale.h"
#include "World/OsdsTileData.h"
#include "World/OsdsWorldResources.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsGroundUpscaleRun, Log, All);

UOsdsGroundUpscaleCommandlet::UOsdsGroundUpscaleCommandlet()
{
	IsClient = false;
	IsEditor = true;
	IsServer = false;
	LogToConsole = true;
}

namespace
{
	void SaveJpeg(const TArray<FColor>& Pixels, int32 W, int32 H, const FString& Path)
	{
		IImageWrapperModule& Wrappers = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
		TSharedPtr<IImageWrapper> Jpeg = Wrappers.CreateImageWrapper(EImageFormat::JPEG);
		if (Jpeg && Jpeg->SetRaw(Pixels.GetData(), Pixels.Num() * sizeof(FColor), W, H, ERGBFormat::BGRA, 8)) FFileHelper::SaveArrayToFile(Jpeg->GetCompressed(92), *Path);
	}

	/** A square of Side px at (X0, Y0) of a picture of Size px, shown at Out px (bilinear). */
	void Crop(const TArray<FColor>& In, int32 Size, double X0, double Y0, double Side, int32 Out, TArray<FColor>& Canvas, int32 CanvasW, int32 At)
	{
		for (int32 y = 0; y < Out; ++y) for (int32 x = 0; x < Out; ++x)
		{
			const double U = FMath::Clamp(X0 + (x + 0.5) * Side / Out - 0.5, 0.0, Size - 1.001), V = FMath::Clamp(Y0 + (y + 0.5) * Side / Out - 0.5, 0.0, Size - 1.001);
			const int32 Xi = static_cast<int32>(U), Yi = static_cast<int32>(V);
			const float Fx = static_cast<float>(U - Xi), Fy = static_cast<float>(V - Yi);
			auto P = [&](int32 Xx, int32 Yy) { const FColor& C = In[FMath::Min(Yy, Size - 1) * Size + FMath::Min(Xx, Size - 1)]; return FVector3f(C.R, C.G, C.B); };
			const FVector3f C = (P(Xi, Yi) * (1.f - Fx) + P(Xi + 1, Yi) * Fx) * (1.f - Fy) + (P(Xi, Yi + 1) * (1.f - Fx) + P(Xi + 1, Yi + 1) * Fx) * Fy;
			Canvas[y * CanvasW + At + x] = FColor(static_cast<uint8>(C.X + 0.5f), static_cast<uint8>(C.Y + 0.5f), static_cast<uint8>(C.Z + 0.5f), 255);
		}
	}

	bool TileData(const FIntPoint& Tile, FOsdsTileData& Data)
	{
		const FOsdsAtlasConfig Config = FOsdsAtlasConfig::ResolveDefault();
		if (!Config.IsConfigured()) return false;
		FOsdsAtlasRequest Request;
		Request.Command = TEXT("tile");
		Request.Args = { FString::FromInt(Tile.X), FString::FromInt(Tile.Y) };
		Request.TimeoutSeconds = 60.0;
		const FOsdsAtlasResult Doc = FOsdsAtlasClient::RunBlocking(Config, Request, nullptr);
		FString Error;
		if (!Doc.IsOk() || !Doc.Json.IsValid() || Doc.Json->Type != EJson::Object || !OsdsTileData::ParseObject(Doc.Json->AsObject(), Data, Error)) return false;
		Request.Command = TEXT("buildings");
		Request.TimeoutSeconds = 30.0;
		const FOsdsAtlasResult Facts = FOsdsAtlasClient::RunBlocking(Config, Request, nullptr);
		if (Facts.IsOk() && Facts.Json.IsValid() && Facts.Json->Type == EJson::Object) OsdsTileData::ApplyBuildingFacts(Data, Facts.Json->AsObject());
		return true;
	}
}

int32 UOsdsGroundUpscaleCommandlet::Main(const FString& Params)
{
	FString TilesArg, CropDir;
	FParse::Value(*Params, TEXT("Tiles="), TilesArg);
	FParse::Value(*Params, TEXT("Crops="), CropDir);
	TArray<FString> Parts;
	TilesArg.ParseIntoArray(Parts, TEXT(","));
	FOsdsNeuralDetail& Neural = FOsdsNeuralDetail::Get();
	Neural.bFrameIsFree = true;
	if (!Neural.Initialize() || !Neural.HasGpu())
	{
		UE_LOG(LogOsdsGroundUpscaleRun, Error, TEXT("ERROR no network on the card: %s"), *Neural.Describe());
		return 2;
	}
	int64 UsedBefore = 0, UsedOpen = 0, UsedPeak = 0;
	const int64 FreeBefore = FOsdsNeuralDetail::FreeVideoMemory(&UsedBefore);
	const double OpenStart = FPlatformTime::Seconds();
	if (!Neural.OpenBig())
	{
		UE_LOG(LogOsdsGroundUpscaleRun, Error, TEXT("ERROR the %d px window did not open"), FOsdsNeuralDetail::BigWindow);
		return 3;
	}
	const double OpenSeconds = FPlatformTime::Seconds() - OpenStart;
	FOsdsNeuralDetail::FreeVideoMemory(&UsedOpen);
	const FString Cache = FOsdsAtlasConfig::ResolveDefault().CacheDir;
	if (!CropDir.IsEmpty()) IFileManager::Get().MakeDirectory(*CropDir, true);
	double CardSum = 0.0, PostSum = 0.0, PrepSum = 0.0;
	int32 Made = 0, Failed = 0;
	for (const FString& Part : Parts)
	{
		FString Xs, Ys;
		if (!Part.Split(TEXT("_"), &Xs, &Ys)) continue;
		const FIntPoint Tile(FCString::Atoi(*Xs), FCString::Atoi(*Ys));
		double Lon = 0.0, Lat = 0.0;
		OsdsGeo::TileToLonLat(FVector2d(Tile.X + 0.5, Tile.Y + 0.5), Lon, Lat);
		const double SideM = FOsdsWorldFrame::ForPlace(Lon, Lat).TileSizeM;
		OsdsGroundUpscale::FSource Job;
		Job.Tile = Tile;
		Job.SideM = SideM;
		Job.Small = FPaths::Combine(Cache, FString::Printf(TEXT("naip1k-%d-%d.jpg"), Tile.X, Tile.Y));
		Job.Sharp = FPaths::Combine(Cache, FString::Printf(TEXT("naip-%d-%d.jpg"), Tile.X, Tile.Y));
		// The lots as a build would find them (map data from the helper's cache, the photograph).
		const double PrepStart = FPlatformTime::Seconds();
		TArray<FColor> Photo;
		int32 Pw = 0, Ph = 0;
		FOsdsTileData Data;
		int32 Mapped = 0;
		double Share = 0.0;
		if (UOsdsWorldResources::DecodeImageFile(Job.Small, Photo, Pw, Ph) && Pw == OsdsGroundLots::Size && TileData(Tile, Data))
		{
			const OsdsGroundLots::FPlace Place = OsdsGroundLots::MakePlace(Data, SideM);
			Share = OsdsGroundLots::Find(Photo, Pw, Place, Job.Lot);
			Job.Bays = Place.Bays;
			Mapped = Place.Bays.Num();
			if (!CropDir.IsEmpty())
			{
				// The photograph, the lots found (red), the cars faded.
				TArray<FColor> Faded = Photo, Sheet;
				const int32 Cars = OsdsGroundLots::FadeCars(Faded, Pw, Job.Lot, SideM / Pw);
				Sheet.SetNumUninitialized(3 * Pw * Pw);
				for (int32 y = 0; y < Pw; ++y) for (int32 x = 0; x < Pw; ++x)
				{
					const int32 i = y * Pw + x;
					FColor Mark = Photo[i];
					if (Job.Lot[i]) Mark = FColor(static_cast<uint8>(Mark.R / 2 + 127), Mark.G / 2, Mark.B / 2, 255);
					Sheet[y * 3 * Pw + x] = Photo[i];
					Sheet[y * 3 * Pw + Pw + x] = Mark;
					Sheet[y * 3 * Pw + 2 * Pw + x] = Faded[i];
				}
				SaveJpeg(Sheet, 3 * Pw, Pw, CropDir / FString::Printf(TEXT("lots-%d-%d.jpg"), Tile.X, Tile.Y));
				UE_LOG(LogOsdsGroundUpscaleRun, Display, TEXT("Tile %d/%d lots: %.1f %% paved, %d mapped lots, %d car groups faded"), Tile.X, Tile.Y, Share * 100.0, Mapped, Cars);
			}
		}
		if (Job.Lot.Num() > 0 && !Job.Lot.Contains(1)) Job.Lot.Empty();
		PrepSum += FPlatformTime::Seconds() - PrepStart;
		double Card = 0.0;
		const OsdsGroundUpscale::FNetwork Timed = [&Neural, &Card](const TArray<float>& In, TArray<float>& Out)
		{
			const double S = FPlatformTime::Seconds();
			const bool bOk = Neural.RunBig(In, Out);
			Card += FPlatformTime::Seconds() - S;
			return bOk;
		};
		TArray<FColor> Before, After;
		OsdsGroundUpscale::FCheck Check;
		const double Start = FPlatformTime::Seconds();
		const bool bOk = OsdsGroundUpscale::MakeNow(Job, Timed, FOsdsNeuralDetail::BigWindow, FOsdsNeuralDetail::BigPad, Before, After, Check);
		const double All = FPlatformTime::Seconds() - Start;
		int64 Used = 0;
		FOsdsNeuralDetail::FreeVideoMemory(&Used);
		UsedPeak = FMath::Max(UsedPeak, Used);
		if (!bOk)
		{
			++Failed;
			UE_LOG(LogOsdsGroundUpscaleRun, Display, TEXT("ERROR tile %d/%d not made (check %.1f mean, %.1f worst cell)"), Tile.X, Tile.Y, Check.Mean, Check.Worst);
			continue;
		}
		const double MipStart = FPlatformTime::Seconds();
		TArray<TArray<FColor>> Mips;
		TArray<FColor> Copy = After;
		OsdsGroundUpscale::MakeMips(MoveTemp(Copy), OsdsGroundUpscale::Size, Mips);
		const double Post = All - Card + (FPlatformTime::Seconds() - MipStart);
		CardSum += Card;
		PostSum += Post;
		++Made;
		UE_LOG(LogOsdsGroundUpscaleRun, Display, TEXT("Tile %d/%d: card %.2f s, the rest %.2f s (one thread at a time here), source %d px, check %.1f mean %.1f worst"), Tile.X, Tile.Y,
			Card, Post, Before.Num() == 4 * OsdsGroundUpscale::Source * OsdsGroundUpscale::Source ? 2048 : 1024, Check.Mean, Check.Worst);
		if (!CropDir.IsEmpty())
		{
			// 90 m of the tile round its biggest lot (or its middle): the photograph as drawn today, and the new picture.
			const int32 BeforeSize = FMath::RoundToInt(FMath::Sqrt(static_cast<double>(Before.Num())));
			double Cx = 0.5, Cy = 0.5, N = 0.0;
			for (int32 i = 0; i < Job.Lot.Num(); ++i) if (Job.Lot[i]) { Cx += (i % 1024) / 1024.0; Cy += (i / 1024) / 1024.0; N += 1.0; }
			if (N > 0.0) { Cx = (Cx - 0.5) / N; Cy = (Cy - 0.5) / N; }
			constexpr int32 Out = 768;
			const double Frac = FMath::Min(0.2, 90.0 / SideM);
			const double X0 = FMath::Clamp(Cx - Frac / 2, 0.0, 1.0 - Frac), Y0 = FMath::Clamp(Cy - Frac / 2, 0.0, 1.0 - Frac);
			TArray<FColor> Sheet;
			Sheet.SetNumZeroed(2 * Out * Out);
			Crop(Before, BeforeSize, X0 * BeforeSize, Y0 * BeforeSize, Frac * BeforeSize, Out, Sheet, 2 * Out, 0);
			Crop(After, OsdsGroundUpscale::Size, X0 * OsdsGroundUpscale::Size, Y0 * OsdsGroundUpscale::Size, Frac * OsdsGroundUpscale::Size, Out, Sheet, 2 * Out, Out);
			SaveJpeg(Sheet, 2 * Out, Out, CropDir / FString::Printf(TEXT("upscale-%d-%d.jpg"), Tile.X, Tile.Y));
		}
	}
	// The small window as the 4.2 engine runs it, for comparison: one tile.
	if (Parts.Num() > 0)
	{
		TArray<FColor> In, Out;
		int32 W = 0, H = 0, Ow = 0, Oh = 0;
		double Seconds = 0.0;
		FString Xs, Ys;
		Parts[0].Split(TEXT("_"), &Xs, &Ys);
		if (UOsdsWorldResources::DecodeImageFile(FPaths::Combine(Cache, FString::Printf(TEXT("naip1k-%s-%s.jpg"), *Xs, *Ys)), In, W, H) && Neural.Upscale(In, W, H, Out, Ow, Oh, Seconds, 4))
			UE_LOG(LogOsdsGroundUpscaleRun, Display, TEXT("The %d px window of 4.2 on the same card: %.2f s a tile"), FOsdsNeuralDetail::Window, Seconds);
	}
	Neural.CloseBig();
	if (Made > 0)
	{
		const double Limit = OsdsGroundUpscale::LimitSeconds();
		const double Each = FMath::Max(CardSum, PostSum / FMath::Max(1, FPlatformMisc::NumberOfCoresIncludingHyperthreads() / 2)) / Made; // the rest runs beside the card
		UE_LOG(LogOsdsGroundUpscaleRun, Display, TEXT("%d tiles: %.2f s on the card each, %.2f s of other work each, %.2f s to prepare; window %d px opened in %.2f s"), Made, CardSum / Made, PostSum / Made,
			PrepSum / FMath::Max(1, Parts.Num()), FOsdsNeuralDetail::BigWindow, OpenSeconds);
		UE_LOG(LogOsdsGroundUpscaleRun, Display, TEXT("About %d tiles fit in %.0f s (pipelined, %.2f s a tile)"), FMath::FloorToInt(Limit / FMath::Max(Each, 0.01)), Limit, Each);
	}
	UE_LOG(LogOsdsGroundUpscaleRun, Display, TEXT("Video memory used: %.0f MB before, %.0f MB with the window open, %.0f MB at the most (free before: %.0f MB)"), UsedBefore / 1048576.0, UsedOpen / 1048576.0,
		UsedPeak / 1048576.0, FreeBefore / 1048576.0);
	UE_LOG(LogOsdsGroundUpscaleRun, Display, TEXT("%d made, %d failed"), Made, Failed);
	return Failed > 0 && Made == 0 ? 1 : 0;
}
