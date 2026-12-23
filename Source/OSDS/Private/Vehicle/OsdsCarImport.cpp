// Copyright OSDS contributors. All Rights Reserved.

#include "Vehicle/OsdsCarImport.h"

#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Presentation/OsdsCarModelRig.h"
#include "Presentation/OsdsGltfModel.h"
#include "Presentation/OsdsPresentationProfile.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Vehicle/CarDefinition.h"
#include "Vehicle/CarDefinitionLoader.h"
#include "Vehicle/OsdsPlayerCars.h"

#if PLATFORM_WINDOWS
#include "Framework/Application/SlateApplication.h"
#include "GenericPlatform/GenericWindow.h"
#include "Widgets/SWindow.h"
#include "Windows/AllowWindowsPlatformTypes.h"
#include <commdlg.h>
#include "Windows/HideWindowsPlatformTypes.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogOsdsCarImport, Log, All);

namespace OsdsCarImportPrivate
{
	/** Every imported car's id starts with this, so only these are ever removed. */
	const TCHAR* const IdPrefix = TEXT("my_");
	const TCHAR* const ModelName = TEXT("model.glb");
	const TCHAR* const MadeBy = TEXT("add-your-car");

	TSharedPtr<FJsonObject> ReadObject(const FString& Path)
	{
		FString Text;
		TSharedPtr<FJsonObject> Root;
		if (!FFileHelper::LoadFileToString(Text, *Path)) return nullptr;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
		return FJsonSerializer::Deserialize(Reader, Root) ? Root : nullptr;
	}

	bool WriteObject(const FString& Path, const TSharedRef<FJsonObject>& Root)
	{
		FString Text;
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Text);
		return FJsonSerializer::Serialize(Root, Writer) && FFileHelper::SaveStringToFile(Text, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	}

	FString FreeId(const FString& Name)
	{
		FString Slug;
		for (const TCHAR C : Name.ToLower())
		{
			if ((C >= TEXT('a') && C <= TEXT('z')) || (C >= TEXT('0') && C <= TEXT('9'))) Slug.AppendChar(C);
			else if (!Slug.IsEmpty() && !Slug.EndsWith(TEXT("_"))) Slug.AppendChar(TEXT('_'));
		}
		Slug = Slug.Left(40);
		while (Slug.EndsWith(TEXT("_"))) Slug.LeftChopInline(1);
		if (Slug.IsEmpty()) Slug = TEXT("car");
		const FString Base = IdPrefix + Slug;
		FString Id = Base;
		for (int32 N = 2; IFileManager::Get().DirectoryExists(*FPaths::Combine(OsdsPlayerCars::Folder(), Id)); ++N) Id = FString::Printf(TEXT("%s_%d"), *Base, N);
		return Id;
	}

	/** A .glb's JSON chunk names what a reader must understand; the game does not unpack compressed meshes or images. */
	FString NeedsUnpacking(const FString& File)
	{
		TUniquePtr<FArchive> Reader(IFileManager::Get().CreateFileReader(*File));
		uint32 Head[5] = {};
		if (!Reader || Reader->TotalSize() < 20) return TEXT("not a GLB file");
		Reader->Serialize(Head, sizeof(Head));
		if (Head[0] != 0x46546C67u || Head[4] != 0x4E4F534Au) return TEXT("not a GLB file");
		if (Head[3] > 64u * 1024u * 1024u || int64(Head[3]) + 20 > Reader->TotalSize()) return TEXT("truncated GLB chunk");
		TArray<uint8> Bytes;
		Bytes.SetNumUninitialized(Head[3]);
		Reader->Serialize(Bytes.GetData(), Bytes.Num());
		const FUTF8ToTCHAR Text(reinterpret_cast<const ANSICHAR*>(Bytes.GetData()), Bytes.Num());
		TSharedPtr<FJsonObject> Root;
		const TSharedRef<TJsonReader<>> Json = TJsonReaderFactory<>::Create(FString::ConstructFromPtrSize(Text.Get(), Text.Length()));
		if (!FJsonSerializer::Deserialize(Json, Root) || !Root.IsValid()) return TEXT("invalid JSON");
		const TArray<TSharedPtr<FJsonValue>>* Needed = nullptr;
		if (Root->TryGetArrayField(TEXT("extensionsRequired"), Needed) && Needed)
		{
			for (const TSharedPtr<FJsonValue>& Value : *Needed)
			{
				const FString Name = Value->AsString();
				for (const TCHAR* Each : { TEXT("draco"), TEXT("meshopt"), TEXT("basisu"), TEXT("webp"), TEXT("mesh_quantization") })
				{
					if (Name.Contains(Each)) return TEXT("compressed model: ") + Name;
				}
			}
		}
		return FString();
	}

	/**
	 * Did the normal cut (whole connected parts) take four real wheels? Each must fill its tyre's circle and
	 * hold about as much as the others. A model welded in one piece fails this, and its wheels are cut by shape.
	 */
	bool WheelsAreWhole(const FOsdsRiggedCar& Car)
	{
		int32 Least = MAX_int32, Most = 0;
		for (const FOsdsRigPart& Wheel : Car.Wheels)
		{
			Least = FMath::Min(Least, Wheel.NumTriangles());
			Most = FMath::Max(Most, Wheel.NumTriangles());
			double R = 0.0;
			for (const FOsdsRigSection& Section : Wheel.Sections)
			{
				for (const FVector3f& P : Section.Positions) R = FMath::Max(R, FMath::Sqrt(double(P.X * P.X + P.Z * P.Z)));
			}
			if (R < Car.ModelTyreRadiusM * 100.0 * 0.92) return false;
		}
		return Least > 50 && Least * 3 > Most;
	}

	/** Fit the model once, as the game will: its wheels whole if they can be, else cut out (Look.bCutWheels says which). */
	bool Fit(const FOsdsGltfModel& Model, const FOsdsRigInputs& Inputs, FOsdsCarPresentationProfile& Look, OsdsCarUpright::ESide& OutUp, FString& OutError)
	{
		Look.bCutWheels = false;
		{
			FOsdsRiggedCar Fitted;
			const bool bBuilt = OsdsCarModelRig::Build(Model, Look, Inputs, Fitted, OutError);
			OutUp = Fitted.Up;
			if (bBuilt && (Fitted.bNamedWheels || WheelsAreWhole(Fitted))) return true;
		}
		Look.bCutWheels = true;
		FOsdsRiggedCar Fitted;
		return OsdsCarModelRig::Build(Model, Look, Inputs, Fitted, OutError);
	}

	void NoteFit(FJsonObject& Profile, OsdsCarUpright::ESide Up, bool bCutWheels)
	{
		Profile.SetStringField(TEXT("up"), OsdsCarUpright::ToString(Up));
		if (bCutWheels) Profile.SetBoolField(TEXT("cut_wheels"), true);
		else Profile.RemoveField(TEXT("cut_wheels"));
	}

	FVector SizeOf(const FOsdsGltfModel& Model)
	{
		FBox Box(ForceInit);
		for (const FOsdsGltfPrimitive& Primitive : Model.Primitives)
		{
			for (const FVector3f& P : Primitive.Positions) Box += Primitive.NodeToRoot.TransformPosition(FVector(P));
		}
		return Box.IsValid ? Box.GetSize() : FVector::ZeroVector;
	}
}

FString OsdsCarImport::NameFromFile(const FString& File)
{
	FString Text = FPaths::GetBaseFilename(File);
	for (TCHAR& C : Text.GetCharArray())
	{
		if (C != 0 && !FChar::IsAlnum(C)) C = TEXT(' ');
	}
	TArray<FString> Words;
	Text.ParseIntoArrayWS(Words);
	// What model makers add to a file name.
	static const TCHAR* const Noise[] = { TEXT("meshy"), TEXT("ai"), TEXT("texture"), TEXT("textured"), TEXT("generate"), TEXT("refined"), TEXT("preview"), TEXT("model"), TEXT("glb") };
	TArray<FString> Kept;
	for (FString Word : Words)
	{
		bool bNoise = Word.IsNumeric() && Word.Len() >= 6;
		for (const TCHAR* Each : Noise) bNoise |= Word.Equals(Each, ESearchCase::IgnoreCase);
		if (bNoise) continue;
		Word[0] = FChar::ToUpper(Word[0]);
		Kept.Add(Word);
	}
	// A date or number at the end is the maker's, but "Coupe 67" keeps its year.
	while (Kept.Num() > 1 && Kept.Last().IsNumeric() && Kept.Last().Len() == 4 && Kept.Last()[0] == TEXT('0')) Kept.Pop();
	const FString Name = FString::Join(Kept, TEXT(" ")).Left(32).TrimEnd();
	return Name.IsEmpty() ? FString(TEXT("My car")) : Name;
}

TArray<OsdsCarImport::FFoundModel> OsdsCarImport::FindModelsIn(const TArray<FString>& Folders, int32 Max)
{
	TArray<FFoundModel> Out;
	for (const FString& Folder : Folders)
	{
		TArray<FString> Names;
		IFileManager::Get().FindFiles(Names, *(Folder / TEXT("*.glb")), true, false);
		for (const FString& Name : Names)
		{
			FFoundModel& Model = Out.AddDefaulted_GetRef();
			Model.Path = Folder / Name;
			Model.Name = NameFromFile(Name);
			const FFileStatData Stat = IFileManager::Get().GetStatData(*Model.Path);
			Model.Bytes = Stat.FileSize;
			Model.Modified = Stat.ModificationTime;
		}
	}
	Out.Sort([](const FFoundModel& A, const FFoundModel& B) { return A.Modified != B.Modified ? A.Modified > B.Modified : A.Path < B.Path; });
	if (Out.Num() > Max) Out.SetNum(Max);
	return Out;
}

TArray<OsdsCarImport::FFoundModel> OsdsCarImport::FindModels(int32 Max)
{
	const FString Home = FPlatformMisc::GetEnvironmentVariable(TEXT("USERPROFILE"));
	if (Home.IsEmpty()) return {};
	return FindModelsIn({ Home / TEXT("Downloads"), Home / TEXT("Desktop") }, Max);
}

FString OsdsCarImport::PickFile()
{
#if PLATFORM_WINDOWS
	TCHAR Chosen[2048] = {};
	const FString Home = FPlatformMisc::GetEnvironmentVariable(TEXT("USERPROFILE")) / TEXT("Downloads");
	const FString Start = Home.Replace(TEXT("/"), TEXT("\\"));
	OPENFILENAMEW Dialog = {};
	Dialog.lStructSize = sizeof(Dialog);
	if (FSlateApplication::IsInitialized())
	{
		const TSharedPtr<SWindow> Window = FSlateApplication::Get().GetActiveTopLevelWindow();
		if (Window.IsValid() && Window->GetNativeWindow().IsValid()) Dialog.hwndOwner = static_cast<HWND>(Window->GetNativeWindow()->GetOSWindowHandle());
	}
	Dialog.lpstrFilter = L"3D models (*.glb)\0*.glb\0";
	Dialog.lpstrFile = Chosen;
	Dialog.nMaxFile = UE_ARRAY_COUNT(Chosen);
	Dialog.lpstrInitialDir = *Start;
	Dialog.lpstrTitle = L"Choose your car's 3D model";
	Dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY | OFN_EXPLORER;
	if (!GetOpenFileNameW(&Dialog)) return FString();
	FString Path(Chosen);
	FPaths::NormalizeFilename(Path);
	return Path;
#else
	return FString();
#endif
}

FString OsdsCarImport::Plain(const FString& Detail)
{
	if (Detail.Contains(TEXT("compressed model"))) return TEXT("This file is compressed in a way the game can't read. Download the car again as a plain GLB.");
	if (Detail.Contains(TEXT("not a GLB"))) return TEXT("This isn't a GLB file. When you download your car, choose GLB as the format.");
	if (Detail.Contains(TEXT("four wheels")) || Detail.Contains(TEXT("received no triangles")))
	{
		return TEXT("The game couldn't find four wheels on the ground. Make the car again with all four wheels showing, on flat ground, and no stand under it.");
	}
	if (Detail.Contains(TEXT("triangles, the limit")) || Detail.Contains(TEXT("MB, the limit"))) return TEXT("This model is too big for the game. Download it again with fewer polygons (100,000 is plenty).");
	if (Detail.Contains(TEXT("no triangle")) || Detail.Contains(TEXT("body is empty"))) return TEXT("There's no car in this file. Try downloading it again.");
	if (Detail.Contains(TEXT("copy"))) return TEXT("The game couldn't copy the file. Check that there is free space on your drive.");
	return TEXT("The game couldn't read this file. Try downloading the car again as a GLB.");
}

bool OsdsCarImport::IsImported(const FString& Id)
{
	using namespace OsdsCarImportPrivate;
	if (!Id.StartsWith(IdPrefix) || !OsdsPlayerCars::Exists(Id)) return false;
	const TSharedPtr<FJsonObject> Profile = ReadObject(OsdsPlayerCars::PresentationFilePath(Id));
	FString Maker;
	return Profile.IsValid() && Profile->TryGetStringField(TEXT("made_by"), Maker) && Maker == MadeBy;
}

TArray<FString> OsdsCarImport::ImportedIds()
{
	return OsdsPlayerCars::FindIds().FilterByPredicate([](const FString& Id) { return IsImported(Id); });
}

OsdsCarImport::FResult OsdsCarImport::Import(const FString& File, const FString& BaseCarId)
{
	using namespace OsdsCarImportPrivate;
	FResult Out;
	Out.Name = NameFromFile(File);
	FString Folder;
	auto Fail = [&](const FString& Detail)
	{
		if (!Folder.IsEmpty()) IFileManager::Get().DeleteDirectory(*Folder, false, true);
		Out.Detail = Detail;
		Out.Problem = Plain(Detail);
		UE_LOG(LogOsdsCarImport, Warning, TEXT("ADDCAR FAIL file=%s: %s"), *FPaths::GetCleanFilename(File), *Detail);
		return Out;
	};

	if (!FPaths::GetExtension(File).Equals(TEXT("glb"), ESearchCase::IgnoreCase)) return Fail(TEXT("not a GLB file"));
	const int64 Bytes = IFileManager::Get().FileSize(*File);
	if (Bytes < 0) return Fail(TEXT("cannot read the file"));
	if (Bytes > OsdsPlayerCars::MaxModelBytes) return Fail(FString::Printf(TEXT("the file is %.0f MB, the limit is %.0f"), Bytes / 1048576.0, OsdsPlayerCars::MaxModelBytes / 1048576.0));
	if (const FString Why = NeedsUnpacking(File); !Why.IsEmpty()) return Fail(Why);

	// The driving data: the chosen game car's own file, under this car's id and name.
	const TSharedPtr<FJsonObject> Car = ReadObject(FPaths::Combine(FPaths::ProjectDir(), TEXT("data"), TEXT("cars"), BaseCarId + TEXT(".json")));
	if (!Car.IsValid()) return Fail(TEXT("no car file for ") + BaseCarId);
	Out.Id = FreeId(Out.Name);
	Car->SetStringField(TEXT("_comment"), FString::Printf(TEXT("Made by the game's Add your car screen. Drives as %s."), *BaseCarId));
	Car->SetStringField(TEXT("id"), Out.Id);
	Car->SetStringField(TEXT("name"), Out.Name);
	Car->SetStringField(TEXT("make"), FString());
	Car->SetBoolField(TEXT("drivable"), true);
	Car->SetNumberField(TEXT("picker_order"), 100); // after the game's own cars

	// How it looks: the model as it is, no cabin (the driver view shows the car from behind instead).
	const TSharedRef<FJsonObject> Profile = MakeShared<FJsonObject>();
	Profile->SetStringField(TEXT("made_by"), MadeBy);
	Profile->SetStringField(TEXT("model"), ModelName);
	const TSharedRef<FJsonObject> Wheel = MakeShared<FJsonObject>();
	Wheel->SetBoolField(TEXT("none"), true);
	Profile->SetObjectField(TEXT("steering_wheel"), Wheel);
	if (const TSharedPtr<FJsonObject> All = ReadObject(FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Vehicles"), TEXT("CarPresentation.json"))))
	{
		const TSharedPtr<FJsonObject>* Cars = nullptr;
		const TSharedPtr<FJsonObject>* Base = nullptr;
		if (All->TryGetObjectField(TEXT("cars"), Cars) && (*Cars)->TryGetObjectField(BaseCarId, Base))
		{
			for (const TCHAR* Key : { TEXT("steering_ratio"), TEXT("steering_ratio_source"), TEXT("engine_sound") })
			{
				if (const TSharedPtr<FJsonValue> Value = (*Base)->TryGetField(Key)) Profile->SetField(Key, Value);
			}
		}
	}

	Folder = FPaths::Combine(OsdsPlayerCars::Folder(), Out.Id);
	if (!IFileManager::Get().MakeDirectory(*Folder, true) ||
		IFileManager::Get().Copy(*FPaths::Combine(Folder, ModelName), *File) != COPY_OK ||
		!WriteObject(OsdsPlayerCars::CarFilePath(Out.Id), Car.ToSharedRef()) ||
		!WriteObject(OsdsPlayerCars::PresentationFilePath(Out.Id), Profile))
	{
		return Fail(TEXT("could not copy into the player cars folder"));
	}

	const FOsdsPlayerCarCheck Check = OsdsPlayerCars::Check(Out.Id, false);
	if (!Check.Passed()) return Fail(FString::Join(Check.Problems, TEXT("; ")));

	// Fit it once, here, as the game will.
	FString Error;
	FOsdsCarDefinition Definition;
	FOsdsCarPresentationProfile Look;
	FOsdsGltfModel Model;
	if (!FOsdsCarDefinitionLoader::LoadById(Out.Id, Definition, Error) || !OsdsPresentationProfiles::Load(Out.Id, Look, Error) ||
		!OsdsGltf::Load(Check.ModelPath, Model, Error))
	{
		return Fail(Error);
	}
	const int64 Triangles = Model.NumTriangles();
	if (Triangles > OsdsPlayerCars::MaxTriangles) return Fail(FString::Printf(TEXT("model has %lld triangles, the limit is %lld"), Triangles, OsdsPlayerCars::MaxTriangles));
	const FOsdsRigInputs Inputs = FOsdsRigInputs::FromCar(Definition);
	OsdsCarUpright::ESide Up = OsdsCarUpright::ESide::PlusY;
	if (!Fit(Model, Inputs, Look, Up, Error))
	{
		// No wheels under it that way up: a low car whose file lies on its side may still stand on its shortest side.
		const OsdsCarUpright::ESide Other = OsdsCarUpright::Shortest(SizeOf(Model));
		FString OtherError;
		if (Other == Up) return Fail(Error);
		Look.Up = Other;
		if (!Fit(Model, Inputs, Look, Up, OtherError)) return Fail(Error);
	}
	// Kept in the car's file: the way up need not be found again at every start.
	NoteFit(*Profile, Up, Look.bCutWheels);
	if (!WriteObject(OsdsPlayerCars::PresentationFilePath(Out.Id), Profile)) return Fail(TEXT("could not copy into the player cars folder"));
	Out.bOk = true;
	UE_LOG(LogOsdsCarImport, Display, TEXT("ADDCAR OK id=%s base=%s triangles=%lld up=%s wheels=%s"), *Out.Id, *BaseCarId, Triangles,
		OsdsCarUpright::ToString(Up), Look.bCutWheels ? TEXT("cut") : TEXT("parts"));
	return Out;
}

bool OsdsCarImport::TurnRound(const FString& Id, FString& OutError)
{
	using namespace OsdsCarImportPrivate;
	if (!IsImported(Id)) { OutError = TEXT("not an added car"); return false; }
	const FString Path = OsdsPlayerCars::PresentationFilePath(Id);
	const TSharedPtr<FJsonObject> Profile = ReadObject(Path);
	bool bFlip = false;
	Profile->TryGetBoolField(TEXT("flip"), bFlip);
	Profile->SetBoolField(TEXT("flip"), !bFlip);
	if (!WriteObject(Path, Profile.ToSharedRef())) { OutError = TEXT("could not save the car"); return false; }
	return true;
}

bool OsdsCarImport::StandUp(const FString& Id, FString& OutError)
{
	using namespace OsdsCarImportPrivate;
	if (!IsImported(Id)) { OutError = TEXT("not an added car"); return false; }
	FOsdsCarDefinition Definition;
	FOsdsCarPresentationProfile Look;
	FOsdsGltfModel Model;
	if (!FOsdsCarDefinitionLoader::LoadById(Id, Definition, OutError) || !OsdsPresentationProfiles::Load(Id, Look, OutError) ||
		!OsdsGltf::Load(Look.ModelPath, Model, OutError))
	{
		return false;
	}
	const FOsdsRigInputs Inputs = FOsdsRigInputs::FromCar(Definition);
	OsdsCarUpright::ESide Now = OsdsCarUpright::ESide::PlusY;
	// A car added before the file kept its side: find what it shows now.
	if (Look.Up.IsSet()) Now = Look.Up.GetValue();
	else Fit(Model, Inputs, Look, Now, OutError);
	constexpr int32 Sides = int32(OsdsCarUpright::ESide::Count);
	for (int32 Step = 1; Step < Sides; ++Step)
	{
		Look.Up = OsdsCarUpright::ESide((int32(Now) + Step) % Sides);
		OsdsCarUpright::ESide Up;
		if (!Fit(Model, Inputs, Look, Up, OutError)) continue;
		// Read again: the player may have removed or turned the car meanwhile.
		const FString Path = OsdsPlayerCars::PresentationFilePath(Id);
		const TSharedPtr<FJsonObject> Profile = IsImported(Id) ? ReadObject(Path) : nullptr;
		if (!Profile.IsValid()) { OutError = TEXT("the car is gone"); return false; }
		NoteFit(*Profile, Up, Look.bCutWheels);
		if (!WriteObject(Path, Profile.ToSharedRef())) { OutError = TEXT("could not save the car"); return false; }
		UE_LOG(LogOsdsCarImport, Display, TEXT("ADDCAR UP id=%s up=%s wheels=%s"), *Id, OsdsCarUpright::ToString(Up), Look.bCutWheels ? TEXT("cut") : TEXT("parts"));
		OutError.Reset();
		return true;
	}
	OutError = TEXT("it has no four wheels on any other side");
	return false;
}

bool OsdsCarImport::Remove(const FString& Id, FString& OutError)
{
	if (!IsImported(Id)) { OutError = TEXT("not an added car"); return false; }
	if (!IFileManager::Get().DeleteDirectory(*FPaths::Combine(OsdsPlayerCars::Folder(), Id), false, true)) { OutError = TEXT("the car's files are in use"); return false; }
	return true;
}
