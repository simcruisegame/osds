// Copyright OSDS contributors. All Rights Reserved.

#include "Live/OsdsLiveSaved.h"

#include "HAL/FileManager.h"
#include "Live/OsdsLiveData.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"

namespace OsdsLiveSaved
{
	FOptions FromCommandLine(const TCHAR* CommandLine)
	{
		FOptions Out;
		if (FParse::Param(CommandLine, TEXT("OsdsNoLive"))) return Out;
		// Replay first: with both, no request leaves.
		if (FParse::Value(CommandLine, TEXT("OsdsLiveReplay="), Out.Folder) && !Out.Folder.IsEmpty()) Out.Mode = EMode::Replay;
		else if (FParse::Value(CommandLine, TEXT("OsdsLiveRecord="), Out.Folder) && !Out.Folder.IsEmpty()) Out.Mode = EMode::Record;
		return Out;
	}

	FString FileName(const FString& Feed, double Lat, double Lon, const FDateTime& Utc)
	{
		return FString::Printf(TEXT("%s_%.5f_%.5f_%lld.json"), *Feed, Lat, Lon, Utc.ToUnixTimestamp());
	}

	bool ParseName(const FString& File, FAnswer& Out)
	{
		const FString Name = FPaths::GetCleanFilename(File);
		if (!Name.EndsWith(TEXT(".json"))) return false;
		TArray<FString> Parts;
		Name.LeftChop(5).ParseIntoArray(Parts, TEXT("_"), false);
		if (Parts.Num() != 4 || Parts[0].IsEmpty() || !Parts[1].IsNumeric() || !Parts[2].IsNumeric() || !Parts[3].IsNumeric()) return false;
		Out.File = Name;
		Out.Feed = Parts[0];
		Out.Lat = FCString::Atod(*Parts[1]);
		Out.Lon = FCString::Atod(*Parts[2]);
		Out.Utc = FDateTime::FromUnixTimestamp(FCString::Atoi64(*Parts[3]));
		return true;
	}

	double ReachKm(const FString& Feed)
	{
		// One list for the whole country.
		if (Feed == TEXT("tide-stations")) return 1.0e6;
		// Read for a box of 1.5 km and a circle of 600 m round the place (FOsdsLiveData::RoadsUrl, PhotosUrl).
		if (Feed == TEXT("roads")) return 0.5;
		if (Feed == TEXT("photos")) return 0.3;
		// The distance after which the live world reads the slow feeds again.
		return 5.0;
	}

	const FAnswer* Nearest(const TArray<FAnswer>& Answers, const FString& Feed, double Lat, double Lon)
	{
		const FAnswer* Best = nullptr;
		double BestKm = ReachKm(Feed);
		for (const FAnswer& A : Answers)
		{
			if (A.Feed != Feed) continue;
			const double Km = FOsdsLiveData::DistanceKm(Lat, Lon, A.Lat, A.Lon);
			if (Km > BestKm || (Best && Km == BestKm && A.Utc <= Best->Utc)) continue;
			Best = &A;
			BestKm = Km;
		}
		return Best;
	}

	TArray<FAnswer> List(const FString& Folder)
	{
		TArray<FString> Files;
		IFileManager::Get().FindFiles(Files, *(Folder / TEXT("*.json")), true, false);
		Files.Sort();
		TArray<FAnswer> Out;
		for (const FString& File : Files)
		{
			FAnswer A;
			if (ParseName(File, A)) Out.Add(MoveTemp(A));
		}
		return Out;
	}

	bool Save(const FString& Folder, const FString& File, const FString& Body)
	{
		const FString To = Folder / File;
		const FString Part = To + TEXT(".") + FGuid::NewGuid().ToString() + TEXT(".part");
		if (!FFileHelper::SaveStringToFile(Body, *Part, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)) return false;
		if (IFileManager::Get().Move(*To, *Part, true, true)) return true;
		IFileManager::Get().Delete(*Part, false, true, true);
		return false;
	}

	bool IsWorthKeeping(const FString& Feed, const FString& Body, bool bParsed)
	{
		if (bParsed) return true;
		const bool bMayBeNothing = Feed == TEXT("sea") || Feed == TEXT("state") || Feed == TEXT("tide");
		return bMayBeNothing && Body.TrimStart().StartsWith(TEXT("{"));
	}
}
