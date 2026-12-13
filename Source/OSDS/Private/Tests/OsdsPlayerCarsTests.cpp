// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/FileManager.h"
#include "Misc/Base64.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Presentation/OsdsGltfModel.h"
#include "Presentation/OsdsPresentationProfile.h"
#include "Vehicle/CarDefinition.h"
#include "Vehicle/CarDefinitionLoader.h"
#include "Vehicle/OsdsPlayerCars.h"

// Player cars: a car a player adds in <Saved>/PlayerCars/<id> loads like a game car when it is only data inside its
// own folder, and the safe-load check refuses every way out of the folder (model path, glTF buffer and image URIs).

namespace
{
	constexpr EAutomationTestFlags PlayerCarFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	/** A temp player cars folder for one test; the override is removed and the folder deleted at the end. */
	struct FScopedPlayerCars
	{
		FString Root;

		explicit FScopedPlayerCars(const TCHAR* Name)
		{
			Root = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation"), TEXT("PlayerCars"), Name));
			IFileManager::Get().DeleteDirectory(*Root, false, true);
			IFileManager::Get().MakeDirectory(*Root, true);
			OsdsPlayerCars::SetFolderOverride(Root);
		}

		~FScopedPlayerCars()
		{
			OsdsPlayerCars::SetFolderOverride(FString());
			IFileManager::Get().DeleteDirectory(*Root, false, true);
		}

		FString CarFolder(const FString& Id) const { return FPaths::Combine(Root, Id); }

		bool Write(const FString& Id, const FString& File, const FString& Text) const
		{
			return FFileHelper::SaveStringToFile(Text, *FPaths::Combine(CarFolder(Id), File));
		}
	};

	/** One triangle, its buffer inline as a data: URI (no other file). BufferUri replaces the data URI when set. */
	FString TriangleGltf(const FString& BufferUri = FString(), const FString& ImageUri = FString())
	{
		const float Positions[9] = { 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f };
		const FString Uri = BufferUri.IsEmpty()
			? TEXT("data:application/octet-stream;base64,") + FBase64::Encode(reinterpret_cast<const uint8*>(Positions), sizeof(Positions))
			: BufferUri;
		const FString Images = ImageUri.IsEmpty() ? FString()
			: FString::Printf(TEXT(",\"images\":[{\"uri\":\"%s\"}],\"textures\":[{\"source\":0}],")
							  TEXT("\"materials\":[{\"pbrMetallicRoughness\":{\"baseColorTexture\":{\"index\":0}}}]"), *ImageUri);
		return FString::Printf(TEXT("{\"asset\":{\"version\":\"2.0\"},\"scene\":0,\"scenes\":[{\"nodes\":[0]}],")
							   TEXT("\"nodes\":[{\"name\":\"body\",\"mesh\":0}],")
							   TEXT("\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0}%s}]}],")
							   TEXT("\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\",")
							   TEXT("\"min\":[0,0,0],\"max\":[1,1,0]}],")
							   TEXT("\"bufferViews\":[{\"buffer\":0,\"byteLength\":36}],")
							   TEXT("\"buffers\":[{\"byteLength\":36,\"uri\":\"%s\"}]%s}"),
			ImageUri.IsEmpty() ? TEXT("") : TEXT(",\"material\":0"), *Uri, *Images);
	}

	/** A whole player car: car.json from a game car with the id changed, a presentation.json and the model. */
	bool MakeCar(FAutomationTestBase& Test, const FScopedPlayerCars& Cars, const FString& Id, const FString& Model = TEXT("body.gltf"),
		const FString& ModelText = TriangleGltf())
	{
		FString CarText;
		if (!Test.TestTrue(TEXT("data/cars/nb2001.json is readable"),
				FFileHelper::LoadFileToString(CarText, *FPaths::Combine(FPaths::ProjectDir(), TEXT("data"), TEXT("cars"), TEXT("nb2001.json")))))
		{
			return false;
		}
		const int32 Replaced = CarText.ReplaceInline(TEXT("\"id\": \"nb2001\""), *FString::Printf(TEXT("\"id\": \"%s\""), *Id));
		Test.TestEqual(TEXT("the id of the copied car file is replaced once"), Replaced, 1);
		const FString Profile = FString::Printf(TEXT("{\"model\":\"%s\",\"steering_ratio\":15.0,\"steering_ratio_source\":\"(estimate) test\"}"), *Model);
		return Cars.Write(Id, TEXT("car.json"), CarText) && Cars.Write(Id, TEXT("presentation.json"), Profile) &&
			(ModelText.IsEmpty() || Cars.Write(Id, FPaths::GetCleanFilename(Model), ModelText));
	}

	bool ProblemsMention(const FOsdsPlayerCarCheck& Check, const TCHAR* Text)
	{
		for (const FString& Problem : Check.Problems)
		{
			if (Problem.Contains(Text))
			{
				return true;
			}
		}
		return false;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPlayerCarGoodTest, "OSDS.Vehicle.PlayerCars.GoodCarLoads", PlayerCarFlags)
bool FOsdsPlayerCarGoodTest::RunTest(const FString& Parameters)
{
	FScopedPlayerCars Cars(TEXT("Good"));
	const FString Id = TEXT("osds_test_good");
	if (!MakeCar(*this, Cars, Id))
	{
		return false;
	}
	TestTrue(TEXT("FindIds lists the folder"), OsdsPlayerCars::FindIds().Contains(Id));
	TestTrue(TEXT("Exists"), OsdsPlayerCars::Exists(Id));

	const FOsdsPlayerCarCheck Check = OsdsPlayerCars::Check(Id, true);
	AddInfo(Check.Summary());
	TestTrue(TEXT("the check passes"), Check.Passed());
	TestEqual(TEXT("the model has one triangle"), Check.ModelTriangles, int64(1));
	TestTrue(TEXT("the model path is inside the car folder"), Check.ModelPath.EndsWith(TEXT("/osds_test_good/body.gltf")));

	FOsdsCarDefinition Car;
	FString Error;
	if (TestTrue(TEXT("LoadById reads the player car"), FOsdsCarDefinitionLoader::LoadById(Id, Car, Error)))
	{
		TestEqual(TEXT("id"), Car.Id, Id);
		TestTrue(TEXT("marked as a player car"), Car.bPlayerCar);
		TestEqual(TEXT("mass from the copied car file"), Car.MassKg, 1083.0, 0.5);
	}
	else
	{
		AddError(Error);
	}
	TestTrue(TEXT("FindPlayerCarIds lists it"), FOsdsCarDefinitionLoader::FindPlayerCarIds().Contains(Id));

	FOsdsCarPresentationProfile Profile;
	if (TestTrue(TEXT("the presentation profile loads"), OsdsPresentationProfiles::Load(Id, Profile, Error)))
	{
		TestEqual(TEXT("profile model is the checked absolute path"), Profile.ModelPath, Check.ModelPath);
		TestEqual(TEXT("ModelFullPath keeps an absolute path"), OsdsPresentationProfiles::ModelFullPath(Profile.ModelPath), Check.ModelPath);
	}
	else
	{
		AddError(Error);
	}
	TestTrue(TEXT("AvailableIds lists it"), OsdsPresentationProfiles::AvailableIds().Contains(Id));

	// A game car keeps its project-relative model path.
	TestEqual(TEXT("ModelFullPath of a game car is under the project"),
		OsdsPresentationProfiles::ModelFullPath(TEXT("data/art/x/scene.gltf")),
		FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), TEXT("data/art/x/scene.gltf"))));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPlayerCarRefusedTest, "OSDS.Vehicle.PlayerCars.UnsafeCarsRefused", PlayerCarFlags)
bool FOsdsPlayerCarRefusedTest::RunTest(const FString& Parameters)
{
	FScopedPlayerCars Cars(TEXT("Refused"));

	// The model path must stay in the folder.
	MakeCar(*this, Cars, TEXT("up_model"), TEXT("../body.gltf"), FString());
	FFileHelper::SaveStringToFile(TriangleGltf(), *FPaths::Combine(Cars.Root, TEXT("body.gltf")));
	FOsdsPlayerCarCheck Check = OsdsPlayerCars::Check(TEXT("up_model"), true);
	TestFalse(TEXT("'../body.gltf' is refused"), Check.Passed());
	TestTrue(TEXT("and named in the problems"), ProblemsMention(Check, TEXT("model")));

	MakeCar(*this, Cars, TEXT("abs_model"), FPaths::Combine(Cars.Root, TEXT("body.gltf")), FString());
	TestFalse(TEXT("an absolute model path is refused"), OsdsPlayerCars::Check(TEXT("abs_model"), true).Passed());

	MakeCar(*this, Cars, TEXT("obj_model"), TEXT("body.obj"), TEXT("v 0 0 0"));
	Check = OsdsPlayerCars::Check(TEXT("obj_model"), true);
	TestFalse(TEXT("a model that is not glTF is refused"), Check.Passed());
	TestTrue(TEXT("the .obj file is not a data file"), ProblemsMention(Check, TEXT("body.obj")));

	// Only data files may be in the folder.
	MakeCar(*this, Cars, TEXT("with_dll"));
	Cars.Write(TEXT("with_dll"), TEXT("helper.dll"), TEXT("MZ"));
	Check = OsdsPlayerCars::Check(TEXT("with_dll"), false);
	TestFalse(TEXT("a .dll in the folder is refused"), Check.Passed());
	TestTrue(TEXT("and named"), ProblemsMention(Check, TEXT("helper.dll")));

	// No presentation file.
	MakeCar(*this, Cars, TEXT("no_profile"));
	IFileManager::Get().Delete(*OsdsPlayerCars::PresentationFilePath(TEXT("no_profile")));
	Check = OsdsPlayerCars::Check(TEXT("no_profile"), false);
	TestFalse(TEXT("a car without presentation.json is refused"), Check.Passed());
	TestTrue(TEXT("and the missing file named"), ProblemsMention(Check, TEXT("presentation.json is missing")));

	// The id must be the folder name.
	MakeCar(*this, Cars, TEXT("id_mismatch"));
	FString CarText;
	FFileHelper::LoadFileToString(CarText, *OsdsPlayerCars::CarFilePath(TEXT("id_mismatch")));
	CarText.ReplaceInline(TEXT("\"id\": \"id_mismatch\""), TEXT("\"id\": \"other\""));
	Cars.Write(TEXT("id_mismatch"), TEXT("car.json"), CarText);
	TestFalse(TEXT("a car.json id that is not the folder name is refused"), OsdsPlayerCars::Check(TEXT("id_mismatch"), false).Passed());

	// A string pointing out of the folder anywhere in car.json.
	MakeCar(*this, Cars, TEXT("bad_string"));
	FFileHelper::LoadFileToString(CarText, *OsdsPlayerCars::CarFilePath(TEXT("bad_string")));
	CarText.ReplaceInline(TEXT("\"id\": \"bad_string\""), TEXT("\"id\": \"bad_string\", \"credit\": \"C:\\\\Windows\\\\system.ini\""));
	Cars.Write(TEXT("bad_string"), TEXT("car.json"), CarText);
	TestFalse(TEXT("a drive path in car.json is refused"), OsdsPlayerCars::Check(TEXT("bad_string"), false).Passed());

	// A built-in id never loads from the player folder.
	MakeCar(*this, Cars, TEXT("nb2001"));
	TestFalse(TEXT("a player car cannot replace a game car"), OsdsPlayerCars::Exists(TEXT("nb2001")));
	TestTrue(TEXT("the check names the clash"), ProblemsMention(OsdsPlayerCars::Check(TEXT("nb2001"), false), TEXT("data/cars already")));

	// A glTF buffer or image URI out of the model's folder.
	MakeCar(*this, Cars, TEXT("up_buffer"), TEXT("body.gltf"), TriangleGltf(TEXT("../secret.bin")));
	Check = OsdsPlayerCars::Check(TEXT("up_buffer"), true);
	TestFalse(TEXT("a buffer URI '../secret.bin' is refused"), Check.Passed());
	TestTrue(TEXT("by the glTF loader"), ProblemsMention(Check, TEXT("points out of the model's folder")));

	MakeCar(*this, Cars, TEXT("abs_image"), TEXT("body.gltf"), TriangleGltf(FString(), TEXT("C:/Windows/web.png")));
	TestFalse(TEXT("an absolute image URI is refused"), OsdsPlayerCars::Check(TEXT("abs_image"), true).Passed());

	// Bad folder names are not cars.
	TestFalse(TEXT("an id with a dot is refused"), OsdsPlayerCars::Check(TEXT("a.b"), false).Passed());
	TestFalse(TEXT("an id with a slash is refused"), OsdsPlayerCars::Exists(TEXT("a/b")));

	// A refused car does not load as a car.
	FOsdsCarDefinition Car;
	FString Error;
	TestFalse(TEXT("LoadById refuses a car with a .dll"), FOsdsCarDefinitionLoader::LoadById(TEXT("with_dll"), Car, Error));
	TestTrue(TEXT("the error names the problem"), Error.Contains(TEXT("helper.dll")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPlayerCarUnsafeTextTest, "OSDS.Vehicle.PlayerCars.UnsafePathText", PlayerCarFlags)
bool FOsdsPlayerCarUnsafeTextTest::RunTest(const FString& Parameters)
{
	const TCHAR* Unsafe[] = { TEXT("../x.glb"), TEXT("a/../../x"), TEXT("..\\x"), TEXT(".."), TEXT("C:\\x"), TEXT("d:/x"), TEXT("/etc/x"),
		TEXT("\\\\server\\share"), TEXT("file:///c:/x"), TEXT("  ../x") };
	for (const TCHAR* Text : Unsafe)
	{
		TestTrue(FString::Printf(TEXT("'%s' is unsafe"), Text), OsdsPlayerCars::IsUnsafePathText(Text));
	}
	const TCHAR* Safe[] = { TEXT("body.glb"), TEXT("textures/paint.png"), TEXT("https://example.org/a/../b"), TEXT("Mass: 1129 kg (estimate)"),
		TEXT("3.136/1.888/1.330"), TEXT("") };
	for (const TCHAR* Text : Safe)
	{
		TestFalse(FString::Printf(TEXT("'%s' is fine"), Text), OsdsPlayerCars::IsUnsafePathText(Text));
	}
	return true;
}

#endif
