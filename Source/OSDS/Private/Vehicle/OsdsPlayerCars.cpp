// Copyright OSDS contributors. All Rights Reserved.

#include "Vehicle/OsdsPlayerCars.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Presentation/OsdsGltfModel.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Vehicle/CarDefinitionLoader.h"

namespace OsdsPlayerCarsPrivate
{
	static FString& Override()
	{
		static FString Dir;
		return Dir;
	}

	static bool IsValidId(const FString& Id)
	{
		if (Id.IsEmpty() || Id.Len() > 64)
		{
			return false;
		}
		for (const TCHAR Character : Id)
		{
			if (!(FChar::IsAlnum(Character) || Character == TEXT('_') || Character == TEXT('-')))
			{
				return false;
			}
		}
		return true;
	}

	static bool IsBuiltIn(const FString& Id)
	{
		return FPaths::FileExists(FPaths::Combine(FPaths::ProjectDir(), TEXT("data"), TEXT("cars"), Id + TEXT(".json")));
	}

	/** Only data may sit in a player car folder. */
	static bool IsAllowedFile(const FString& File)
	{
		static const TCHAR* const Allowed[] = { TEXT("json"), TEXT("glb"), TEXT("gltf"), TEXT("bin"), TEXT("png"), TEXT("jpg"),
			TEXT("jpeg"), TEXT("txt"), TEXT("md") };
		const FString Extension = FPaths::GetExtension(File);
		for (const TCHAR* Each : Allowed)
		{
			if (Extension.Equals(Each, ESearchCase::IgnoreCase))
			{
				return true;
			}
		}
		return false;
	}

	static FString Normal(const FString& Path)
	{
		FString Full = FPaths::ConvertRelativePathToFull(Path);
		FPaths::NormalizeFilename(Full);
		FPaths::CollapseRelativeDirectories(Full);
		return Full;
	}

	static bool IsInside(const FString& Path, const FString& Folder)
	{
		FString Root = Normal(Folder);
		if (!Root.EndsWith(TEXT("/")))
		{
			Root += TEXT("/");
		}
		return Normal(Path).StartsWith(Root, ESearchCase::IgnoreCase);
	}

	static bool ReadJson(const FString& Path, const TCHAR* Name, FOsdsPlayerCarCheck& Out, TSharedPtr<FJsonObject>& OutRoot)
	{
		const int64 Bytes = IFileManager::Get().FileSize(*Path);
		if (Bytes < 0)
		{
			Out.Problems.Add(FString::Printf(TEXT("%s is missing"), Name));
			return false;
		}
		if (Bytes > OsdsPlayerCars::MaxJsonBytes)
		{
			Out.Problems.Add(FString::Printf(TEXT("%s is %lld bytes, the limit is %lld"), Name, Bytes, OsdsPlayerCars::MaxJsonBytes));
			return false;
		}
		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *Path))
		{
			Out.Problems.Add(FString::Printf(TEXT("%s cannot be read"), Name));
			return false;
		}
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
		if (!FJsonSerializer::Deserialize(Reader, OutRoot) || !OutRoot.IsValid())
		{
			Out.Problems.Add(FString::Printf(TEXT("%s is not valid JSON: %s"), Name, *Reader->GetErrorMessage()));
			return false;
		}
		return true;
	}

	/** Every string in the document must not point out of the car folder. */
	static void CheckStrings(const TSharedPtr<FJsonValue>& Value, const FString& Where, const TCHAR* Name, FOsdsPlayerCarCheck& Out)
	{
		if (!Value.IsValid())
		{
			return;
		}
		switch (Value->Type)
		{
		case EJson::String:
			if (OsdsPlayerCars::IsUnsafePathText(Value->AsString()))
			{
				Out.Problems.Add(FString::Printf(TEXT("%s: '%s' points out of the car folder"), Name, *Where));
			}
			break;
		case EJson::Array:
		{
			int32 Index = 0;
			for (const TSharedPtr<FJsonValue>& Item : Value->AsArray())
			{
				CheckStrings(Item, FString::Printf(TEXT("%s[%d]"), *Where, Index++), Name, Out);
			}
			break;
		}
		case EJson::Object:
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Value->AsObject()->Values)
			{
				CheckStrings(Pair.Value, Where.IsEmpty() ? Pair.Key : Where + TEXT(".") + Pair.Key, Name, Out);
			}
			break;
		default:
			break;
		}
	}
}

FString FOsdsPlayerCarCheck::Summary() const
{
	return FString::Printf(TEXT("PLAYERCAR %s id=%s folder_mb=%.1f triangles=%lld problems=%s warnings=%s"), Passed() ? TEXT("PASS") : TEXT("FAIL"),
		*Id, FolderBytes / 1048576.0, ModelTriangles, Problems.IsEmpty() ? TEXT("none") : *FString::Join(Problems, TEXT(" | ")),
		Warnings.IsEmpty() ? TEXT("none") : *FString::Join(Warnings, TEXT(" | ")));
}

FString OsdsPlayerCars::Folder()
{
	using namespace OsdsPlayerCarsPrivate;
	if (!Override().IsEmpty())
	{
		return Override();
	}
	FString Dir;
	if (FParse::Value(FCommandLine::Get(), TEXT("OsdsPlayerCars="), Dir) && !Dir.IsEmpty())
	{
		return FPaths::ConvertRelativePathToFull(Dir);
	}
	return FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("PlayerCars")));
}

void OsdsPlayerCars::SetFolderOverride(const FString& Dir)
{
	OsdsPlayerCarsPrivate::Override() = Dir.IsEmpty() ? FString() : FPaths::ConvertRelativePathToFull(Dir);
}

FString OsdsPlayerCars::CarFilePath(const FString& Id)
{
	return FPaths::Combine(Folder(), Id, TEXT("car.json"));
}

FString OsdsPlayerCars::PresentationFilePath(const FString& Id)
{
	return FPaths::Combine(Folder(), Id, TEXT("presentation.json"));
}

TArray<FString> OsdsPlayerCars::FindIds()
{
	TArray<FString> Ids;
	const FString Root = Folder();
	if (!IFileManager::Get().DirectoryExists(*Root))
	{
		return Ids;
	}
	TArray<FString> Folders;
	IFileManager::Get().FindFiles(Folders, *(Root / TEXT("*")), false, true);
	for (const FString& Name : Folders)
	{
		if (OsdsPlayerCarsPrivate::IsValidId(Name) && FPaths::FileExists(FPaths::Combine(Root, Name, TEXT("car.json"))))
		{
			Ids.Add(Name);
		}
	}
	Ids.Sort();
	return Ids;
}

bool OsdsPlayerCars::Exists(const FString& Id)
{
	using namespace OsdsPlayerCarsPrivate;
	return IsValidId(Id) && !IsBuiltIn(Id) && FPaths::FileExists(CarFilePath(Id));
}

bool OsdsPlayerCars::IsUnsafePathText(const FString& Text)
{
	const FString T = Text.TrimStartAndEnd();
	if (T.StartsWith(TEXT("http://"), ESearchCase::IgnoreCase) || T.StartsWith(TEXT("https://"), ESearchCase::IgnoreCase))
	{
		return false;
	}
	if (T.Contains(TEXT("../")) || T.Contains(TEXT("..\\")) || T == TEXT("..") || T.StartsWith(TEXT("file:"), ESearchCase::IgnoreCase))
	{
		return true;
	}
	if (T.StartsWith(TEXT("/")) || T.StartsWith(TEXT("\\")))
	{
		return true;
	}
	// A drive: "C:\..." or "C:/..." (a colon inside a sentence is fine).
	return T.Len() >= 3 && FChar::IsAlpha(T[0]) && T[1] == TEXT(':') && (T[2] == TEXT('/') || T[2] == TEXT('\\'));
}

FOsdsPlayerCarCheck OsdsPlayerCars::Check(const FString& Id, bool bLoadModel)
{
	using namespace OsdsPlayerCarsPrivate;
	FOsdsPlayerCarCheck Out;
	Out.Id = Id;
	Out.Folder = FPaths::Combine(Folder(), Id);

	if (!IsValidId(Id))
	{
		Out.Problems.Add(TEXT("the folder name (the car id) may hold only letters, digits, '_' and '-', at most 64"));
		return Out;
	}
	if (IsBuiltIn(Id))
	{
		Out.Problems.Add(TEXT("data/cars already has a car with this id: rename the folder and the id in car.json"));
		return Out;
	}
	IFileManager& Files = IFileManager::Get();
	if (!Files.DirectoryExists(*Out.Folder))
	{
		Out.Problems.Add(TEXT("no folder"));
		return Out;
	}

	// Files: only data, few, not too big.
	TArray<FString> All;
	Files.FindFilesRecursive(All, *Out.Folder, TEXT("*"), true, false);
	if (All.Num() > MaxFiles)
	{
		Out.Problems.Add(FString::Printf(TEXT("%d files, the limit is %d"), All.Num(), MaxFiles));
	}
	for (const FString& File : All)
	{
		if (!IsAllowedFile(File))
		{
			Out.Problems.Add(FString::Printf(TEXT("'%s' is not a data file (allowed: json, glb, gltf, bin, png, jpg, txt, md)"),
				*FPaths::GetCleanFilename(File)));
		}
		Out.FolderBytes += FMath::Max<int64>(Files.FileSize(*File), 0);
	}
	if (Out.FolderBytes > MaxFolderBytes)
	{
		Out.Problems.Add(FString::Printf(TEXT("the folder holds %.0f MB, the limit is %.0f MB"), Out.FolderBytes / 1048576.0, MaxFolderBytes / 1048576.0));
	}

	// car.json: the strict Car file reader, and the id must be the folder name.
	TSharedPtr<FJsonObject> CarRoot;
	if (ReadJson(CarFilePath(Id), TEXT("car.json"), Out, CarRoot))
	{
		CheckStrings(MakeShared<FJsonValueObject>(CarRoot), FString(), TEXT("car.json"), Out);
		FOsdsCarDefinition Car;
		FString Error;
		if (!FOsdsCarDefinitionLoader::LoadFromFile(CarFilePath(Id), Car, Error))
		{
			Out.Problems.Add(TEXT("car.json: ") + Error);
		}
		else if (Car.Id != Id)
		{
			Out.Problems.Add(FString::Printf(TEXT("car.json: id '%s' must be the folder name '%s'"), *Car.Id, *Id));
		}
	}

	// presentation.json: one profile; "model" is a glTF file inside the folder.
	TSharedPtr<FJsonObject> Profile;
	if (ReadJson(PresentationFilePath(Id), TEXT("presentation.json"), Out, Profile))
	{
		CheckStrings(MakeShared<FJsonValueObject>(Profile), FString(), TEXT("presentation.json"), Out);
		FString Model;
		if (!Profile->TryGetStringField(TEXT("model"), Model) || Model.IsEmpty())
		{
			Out.Problems.Add(TEXT("presentation.json: 'model' (the glTF file name in this folder) is required"));
		}
		else if (!FPaths::IsRelative(Model) || IsUnsafePathText(Model) || Model.Contains(TEXT(":")))
		{
			Out.Problems.Add(FString::Printf(TEXT("presentation.json: model '%s' must be a file name inside the car folder"), *Model));
		}
		else
		{
			const FString Full = Normal(FPaths::Combine(Out.Folder, Model));
			const FString Extension = FPaths::GetExtension(Full).ToLower();
			if (!IsInside(Full, Out.Folder))
			{
				Out.Problems.Add(FString::Printf(TEXT("presentation.json: model '%s' is outside the car folder"), *Model));
			}
			else if (Extension != TEXT("glb") && Extension != TEXT("gltf"))
			{
				Out.Problems.Add(FString::Printf(TEXT("presentation.json: model '%s' must be .glb or .gltf"), *Model));
			}
			else if (!FPaths::FileExists(Full))
			{
				Out.Problems.Add(FString::Printf(TEXT("presentation.json: model '%s' is missing"), *Model));
			}
			else if (Files.FileSize(*Full) > MaxModelBytes)
			{
				Out.Problems.Add(FString::Printf(TEXT("model is %.0f MB, the limit is %.0f MB"), Files.FileSize(*Full) / 1048576.0, MaxModelBytes / 1048576.0));
			}
			else
			{
				Out.ModelPath = Full;
			}
		}
	}

	if (bLoadModel && Out.Passed() && !Out.ModelPath.IsEmpty())
	{
		FOsdsGltfModel Model;
		FString Error;
		if (!OsdsGltf::Load(Out.ModelPath, Model, Error))
		{
			Out.Problems.Add(TEXT("model: ") + Error);
		}
		else
		{
			Out.ModelTriangles = Model.NumTriangles();
			if (Out.ModelTriangles <= 0)
			{
				Out.Problems.Add(TEXT("model has no triangles"));
			}
			else if (Out.ModelTriangles > MaxTriangles)
			{
				Out.Problems.Add(FString::Printf(TEXT("model has %lld triangles, the limit is %lld"), Out.ModelTriangles, MaxTriangles));
			}
			for (const FString& Image : Model.ImageFiles)
			{
				if (!Image.IsEmpty() && !IsInside(Image, Out.Folder) && !IsInside(Image, FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Cache"), TEXT("GltfImages"))))
				{
					Out.Problems.Add(FString::Printf(TEXT("model: image '%s' is outside the car folder"), *FPaths::GetCleanFilename(Image)));
				}
			}
		}
	}
	return Out;
}
