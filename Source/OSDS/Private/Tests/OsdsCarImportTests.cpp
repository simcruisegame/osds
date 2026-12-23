// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Presentation/OsdsCarModelRig.h"
#include "Presentation/OsdsGltfModel.h"
#include "Presentation/OsdsPresentationProfile.h"
#include "Vehicle/CarDefinition.h"
#include "Vehicle/CarDefinitionLoader.h"
#include "Vehicle/OsdsCarImport.h"
#include "Vehicle/OsdsPlayerCars.h"

// "Add your car": a model welded in one piece, as AI model makers give it, becomes a car whose wheels turn.

namespace
{
	constexpr EAutomationTestFlags ImportFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;

	struct FScopedImport
	{
		FString Root;
		explicit FScopedImport(const TCHAR* Name)
		{
			Root = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation"), TEXT("CarImport"), Name));
			IFileManager::Get().DeleteDirectory(*Root, false, true);
			IFileManager::Get().MakeDirectory(*(Root / TEXT("Cars")), true);
			IFileManager::Get().MakeDirectory(*(Root / TEXT("Downloads")), true);
			OsdsPlayerCars::SetFolderOverride(Root / TEXT("Cars"));
		}
		~FScopedImport() { OsdsPlayerCars::SetFolderOverride(FString()); }
		FString File(const TCHAR* Name) const { return Root / TEXT("Downloads") / Name; }
	};

	struct FShape
	{
		TArray<FVector3f> Positions;
		TArray<uint32> Indices;
	};

	float Box(const FVector3f& P, const FVector3f& Centre, const FVector3f& Half, float Round)
	{
		const FVector3f Q = (P - Centre).GetAbs() - Half + FVector3f(Round);
		return FVector3f(FMath::Max(Q.X, 0.f), FMath::Max(Q.Y, 0.f), FMath::Max(Q.Z, 0.f)).Size() + FMath::Min(Q.GetMax(), 0.f) - Round;
	}

	constexpr float WheelR = 0.136f, WheelX = 0.565f, WheelZ = 0.33f, WheelHalf = 0.055f;

	/** A car as one distance field: body, cabin and four tyres run into each other. Two units long, y up, along x. */
	float CarField(const FVector3f& P, bool bWheels)
	{
		float D = Box(P, FVector3f(0.f, bWheels ? 0.27f : 0.13f, 0.f), FVector3f(0.93f, 0.13f, 0.38f), 0.05f);
		D = FMath::Min(D, Box(P, FVector3f(-0.1f, bWheels ? 0.45f : 0.31f, 0.f), FVector3f(0.4f, 0.1f, 0.3f), 0.05f));
		if (!bWheels) return D;
		const float Along = FMath::Abs(P.X) - WheelX, Across = FMath::Abs(FMath::Abs(P.Z) - WheelZ) - WheelHalf;
		const float Radial = FMath::Sqrt(Along * Along + FMath::Square(P.Y - WheelR)) - WheelR;
		return FMath::Min(D, FMath::Max(Radial, Across));
	}

	/** The same car as a van: a third taller than it is wide. */
	float VanField(const FVector3f& P)
	{
		return FMath::Min(CarField(P, true), Box(P, FVector3f(-0.1f, 0.58f, 0.f), FVector3f(0.8f, 0.42f, 0.38f), 0.05f));
	}

	/** Surface nets: one connected skin round the field, the same kind of mesh a model maker's remesher gives. */
	FShape Skin(TFunctionRef<float(const FVector3f&)> Shape, int32 High = 52)
	{
		FShape Out;
		const FIntVector N(168, High, 72);
		const float Cell = 0.0125f;
		const FVector3f Origin(-84 * Cell, -2.4f * Cell, -36 * Cell);
		auto At = [&](int32 X, int32 Y, int32 Z) { return Origin + FVector3f(X, Y, Z) * Cell; };
		auto Id = [&](int32 X, int32 Y, int32 Z) { return X + N.X * (Y + N.Y * Z); };
		TArray<float> Field;
		Field.SetNumUninitialized(N.X * N.Y * N.Z);
		for (int32 Z = 0; Z < N.Z; ++Z) for (int32 Y = 0; Y < N.Y; ++Y) for (int32 X = 0; X < N.X; ++X) Field[Id(X, Y, Z)] = Shape(At(X, Y, Z));
		TArray<int32> Vertex;
		Vertex.Init(INDEX_NONE, Field.Num());
		for (int32 Z = 0; Z + 1 < N.Z; ++Z) for (int32 Y = 0; Y + 1 < N.Y; ++Y) for (int32 X = 0; X + 1 < N.X; ++X)
		{
			FVector3f Sum = FVector3f::ZeroVector;
			int32 Crossings = 0;
			for (int32 A = 0; A < 8; ++A) for (int32 Bit = 1; Bit < 8; Bit <<= 1)
			{
				if (A & Bit) continue;
				const int32 B = A | Bit;
				const FIntVector Pa(X + (A & 1), Y + ((A >> 1) & 1), Z + (A >> 2)), Pb(X + (B & 1), Y + ((B >> 1) & 1), Z + (B >> 2));
				const float Fa = Field[Id(Pa.X, Pa.Y, Pa.Z)], Fb = Field[Id(Pb.X, Pb.Y, Pb.Z)];
				if ((Fa < 0.f) == (Fb < 0.f)) continue;
				Sum += FMath::Lerp(At(Pa.X, Pa.Y, Pa.Z), At(Pb.X, Pb.Y, Pb.Z), Fa / (Fa - Fb));
				++Crossings;
			}
			if (Crossings > 0) Vertex[Id(X, Y, Z)] = Out.Positions.Add(Sum / Crossings);
		}
		auto Quad = [&](int32 A, int32 B, int32 C, int32 D, bool bFlip)
		{
			if (A < 0 || B < 0 || C < 0 || D < 0) return;
			const uint32 Q[4] = { uint32(A), uint32(bFlip ? D : B), uint32(C), uint32(bFlip ? B : D) };
			Out.Indices.Append({ Q[0], Q[1], Q[2], Q[0], Q[2], Q[3] });
		};
		for (int32 Z = 1; Z + 1 < N.Z; ++Z) for (int32 Y = 1; Y + 1 < N.Y; ++Y) for (int32 X = 1; X + 1 < N.X; ++X)
		{
			const bool bIn = Field[Id(X, Y, Z)] < 0.f;
			if (bIn != (Field[Id(X + 1, Y, Z)] < 0.f)) Quad(Vertex[Id(X, Y - 1, Z - 1)], Vertex[Id(X, Y, Z - 1)], Vertex[Id(X, Y, Z)], Vertex[Id(X, Y - 1, Z)], !bIn);
			if (bIn != (Field[Id(X, Y + 1, Z)] < 0.f)) Quad(Vertex[Id(X - 1, Y, Z - 1)], Vertex[Id(X - 1, Y, Z)], Vertex[Id(X, Y, Z)], Vertex[Id(X, Y, Z - 1)], !bIn);
			if (bIn != (Field[Id(X, Y, Z + 1)] < 0.f)) Quad(Vertex[Id(X - 1, Y - 1, Z)], Vertex[Id(X, Y - 1, Z)], Vertex[Id(X, Y, Z)], Vertex[Id(X - 1, Y, Z)], !bIn);
		}
		return Out;
	}

	FShape Skin(bool bWheels) { return Skin([bWheels](const FVector3f& P) { return CarField(P, bWheels); }); }

	/** One mesh, one material, no names that help: what a model maker's GLB holds. */
	bool SaveGlb(const FString& Path, const FShape& Shape, const TCHAR* Extra = TEXT(""))
	{
		TArray<FVector3f> Normals;
		Normals.Init(FVector3f::ZeroVector, Shape.Positions.Num());
		FBox3f Bounds(ForceInit);
		for (const FVector3f& P : Shape.Positions) Bounds += P;
		for (int32 I = 0; I + 2 < Shape.Indices.Num(); I += 3)
		{
			const FVector3f& A = Shape.Positions[Shape.Indices[I]];
			const FVector3f Face = (Shape.Positions[Shape.Indices[I + 1]] - A) ^ (Shape.Positions[Shape.Indices[I + 2]] - A);
			for (int32 K = 0; K < 3; ++K) Normals[Shape.Indices[I + K]] += Face;
		}
		for (FVector3f& Normal : Normals) Normal.Normalize();
		const int32 Pos = Shape.Positions.Num() * 12, Idx = Shape.Indices.Num() * 4;
		FString Json = FString::Printf(TEXT("{\"asset\":{\"version\":\"2.0\"},%s\"scene\":0,\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"name\":\"Mesh_0\",\"mesh\":0}],")
			TEXT("\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"NORMAL\":1},\"indices\":2,\"material\":0}]}],")
			TEXT("\"materials\":[{\"name\":\"Material_0\",\"pbrMetallicRoughness\":{\"baseColorFactor\":[0.5,0.03,0.02,1],\"metallicFactor\":0.1,\"roughnessFactor\":0.35}}],")
			TEXT("\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":%d,\"type\":\"VEC3\",\"min\":[%f,%f,%f],\"max\":[%f,%f,%f]},")
			TEXT("{\"bufferView\":1,\"componentType\":5126,\"count\":%d,\"type\":\"VEC3\"},{\"bufferView\":2,\"componentType\":5125,\"count\":%d,\"type\":\"SCALAR\"}],"),
			Extra, Shape.Positions.Num(), Bounds.Min.X, Bounds.Min.Y, Bounds.Min.Z, Bounds.Max.X, Bounds.Max.Y, Bounds.Max.Z, Shape.Positions.Num(), Shape.Indices.Num());
		Json += FString::Printf(TEXT("\"bufferViews\":[{\"buffer\":0,\"byteLength\":%d},{\"buffer\":0,\"byteOffset\":%d,\"byteLength\":%d},{\"buffer\":0,\"byteOffset\":%d,\"byteLength\":%d}],\"buffers\":[{\"byteLength\":%d}]}"),
			Pos, Pos, Pos, 2 * Pos, Idx, 2 * Pos + Idx);
		while (Json.Len() % 4) Json += TEXT(" ");
		TArray<uint8> Bytes;
		auto Word = [&Bytes](uint32 V) { Bytes.Append(reinterpret_cast<const uint8*>(&V), 4); };
		Word(0x46546C67u); Word(2); Word(12 + 8 + Json.Len() + 8 + 2 * Pos + Idx);
		Word(Json.Len()); Word(0x4E4F534Au);
		const FTCHARToUTF8 Utf8(*Json);
		Bytes.Append(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
		Word(2 * Pos + Idx); Word(0x004E4942u);
		Bytes.Append(reinterpret_cast<const uint8*>(Shape.Positions.GetData()), Pos);
		Bytes.Append(reinterpret_cast<const uint8*>(Normals.GetData()), Pos);
		Bytes.Append(reinterpret_cast<const uint8*>(Shape.Indices.GetData()), Idx);
		return FFileHelper::SaveArrayToFile(Bytes, *Path);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarImportWeldedTest, "OSDS.Vehicle.CarImport.WeldedModelGetsWheels", ImportFlags)
bool FOsdsCarImportWeldedTest::RunTest(const FString& Parameters)
{
	FScopedImport Scope(TEXT("Welded"));
	const FString File = Scope.File(TEXT("Meshy_AI_Red_Coupe_0512083011_texture.glb"));
	const FShape Shape = Skin(true);
	if (!TestTrue(TEXT("the sample is written"), SaveGlb(File, Shape))) return false;

	const OsdsCarImport::FResult Result = OsdsCarImport::Import(File, TEXT("porsche992"));
	if (!TestTrue(TEXT("a welded model becomes a car: ") + Result.Detail, Result.bOk)) return false;
	TestEqual(TEXT("the car's name"), Result.Name, FString(TEXT("Red Coupe")));
	TestTrue(TEXT("it is listed"), OsdsCarImport::ImportedIds().Contains(Result.Id));
	TestTrue(TEXT("it passes the safe-load check"), OsdsPlayerCars::Check(Result.Id, true).Passed());

	FOsdsCarDefinition Car, Base;
	FString Error;
	if (!TestTrue(TEXT("its driving data loads"), FOsdsCarDefinitionLoader::LoadById(Result.Id, Car, Error) && FOsdsCarDefinitionLoader::LoadById(TEXT("porsche992"), Base, Error))) return false;
	TestTrue(TEXT("it can be driven"), Car.bDrivable && Car.bPlayerCar);
	TestEqual(TEXT("it weighs what the chosen car weighs"), Car.MassKg, Base.MassKg);

	FOsdsCarPresentationProfile Profile;
	FOsdsGltfModel Model;
	FOsdsRiggedCar Rig;
	const FOsdsRigInputs Inputs = FOsdsRigInputs::FromCar(Car);
	if (!TestTrue(TEXT("its look loads"), OsdsPresentationProfiles::Load(Result.Id, Profile, Error) && OsdsGltf::Load(Profile.ModelPath, Model, Error))) return false;
	TestTrue(TEXT("the importer saw that the wheels are welded on"), Profile.bCutWheels);
	if (!TestTrue(TEXT("it fits: ") + Error, OsdsCarModelRig::Build(Model, Profile, Inputs, Rig, Error))) return false;
	for (const FString& Line : Rig.Log) AddInfo(Line);

	int32 Total = Rig.Body.NumTriangles();
	for (int32 W = 0; W < 4; ++W)
	{
		const FOsdsRigPart& Wheel = Rig.Wheels[W];
		Total += Wheel.NumTriangles() + Rig.Uprights[W].NumTriangles();
		double R = 0.0, Lowest = 0.0;
		for (const FOsdsRigSection& Section : Wheel.Sections)
		{
			for (const FVector3f& P : Section.Positions)
			{
				R = FMath::Max(R, FMath::Sqrt(double(P.X * P.X + P.Z * P.Z)));
				Lowest = FMath::Min(Lowest, double(P.Z));
			}
		}
		const FString What = FString::Printf(TEXT("wheel %d: "), W);
		TestTrue(What + TEXT("a whole tyre, not a few scraps"), Wheel.NumTriangles() > 600);
		TestTrue(What + FString::Printf(TEXT("its radius (%.1f cm) is the car's tyre (%.1f cm) within 5%%"), R, Inputs.TireRadiusM * 100.0), FMath::Abs(R / (Inputs.TireRadiusM * 100.0) - 1.0) < 0.05);
		TestTrue(What + TEXT("it stands on the ground"), FMath::Abs(-Lowest / (Inputs.TireRadiusM * 100.0) - 1.0) < 0.04);
	}
	TestEqual(TEXT("no triangle is lost"), Total, Shape.Indices.Num() / 3);
	TestTrue(TEXT("the wheelbase is the car's"), FMath::Abs((Rig.HubsCm[0].X - Rig.HubsCm[2].X) / 100.0 - Inputs.WheelbaseM) < 0.03);
	TestFalse(TEXT("no steering wheel is claimed"), Rig.bHasSteeringWheel);

	// Turn it round: what was in front is behind. The cabin sits a little behind the middle of the sample.
	auto CabinX = [&](const FOsdsRiggedCar& R)
	{
		FVector Top(0.0, 0.0, -1e9);
		for (const FOsdsRigSection& Section : R.Body.Sections)
		{
			for (const FVector3f& P : Section.Positions) Top.Z = FMath::Max(Top.Z, double(P.Z));
		}
		double Sum = 0.0;
		int32 N = 0;
		for (const FOsdsRigSection& Section : R.Body.Sections)
		{
			for (const FVector3f& P : Section.Positions) if (P.Z > Top.Z - 5.0) { Sum += P.X; ++N; }
		}
		return Sum / FMath::Max(N, 1) - (R.HubsCm[0].X + R.HubsCm[2].X) * 0.5;
	};
	const double Before = CabinX(Rig);
	TestTrue(TEXT("turn round"), OsdsCarImport::TurnRound(Result.Id, Error));
	FOsdsRiggedCar Turned;
	if (TestTrue(TEXT("it fits turned round"), OsdsPresentationProfiles::Load(Result.Id, Profile, Error) && OsdsCarModelRig::Build(Model, Profile, Inputs, Turned, Error)))
	{
		TestTrue(FString::Printf(TEXT("the cabin changed ends (%.1f, %.1f cm)"), Before, CabinX(Turned)), Before * CabinX(Turned) < 0.0 && FMath::Abs(Before) > 5.0);
	}

	// The same file again is a second car; removing one leaves the other, and the player's file.
	const OsdsCarImport::FResult Second = OsdsCarImport::Import(File, TEXT("mini15s"));
	TestTrue(TEXT("a second copy gets its own id"), Second.bOk && Second.Id != Result.Id);
	TestTrue(TEXT("remove"), OsdsCarImport::Remove(Result.Id, Error));
	TestTrue(TEXT("only that one is gone"), !OsdsPlayerCars::Exists(Result.Id) && OsdsPlayerCars::Exists(Second.Id));
	TestTrue(TEXT("the player's own file stays"), FPaths::FileExists(File));
	TestFalse(TEXT("a game car cannot be removed"), OsdsCarImport::Remove(TEXT("porsche992"), Error));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarImportTallTest, "OSDS.Vehicle.CarImport.TallVanStandsUp", ImportFlags)
bool FOsdsCarImportTallTest::RunTest(const FString& Parameters)
{
	using ESide = OsdsCarUpright::ESide;
	FScopedImport Scope(TEXT("Tall"));
	const FShape Van = Skin(VanField, 86);
	auto Shown = [&](const FString& Id, FOsdsRiggedCar& Rig)
	{
		FOsdsCarDefinition Car;
		FOsdsCarPresentationProfile Profile;
		FOsdsGltfModel Model;
		FString Error;
		const bool bOk = FOsdsCarDefinitionLoader::LoadById(Id, Car, Error) && OsdsPresentationProfiles::Load(Id, Profile, Error) &&
			OsdsGltf::Load(Profile.ModelPath, Model, Error) && OsdsCarModelRig::Build(Model, Profile, FOsdsRigInputs::FromCar(Car), Rig, Error);
		return TestTrue(TEXT("it is shown ") + Error, bOk);
	};
	for (const ESide Up : { ESide::PlusY, ESide::PlusZ, ESide::MinusX, ESide::MinusY })
	{
		const FString Side = OsdsCarUpright::ToString(Up);
		FShape Laid = Van;
		const FQuat Lay = OsdsCarUpright::TurnFor(Up).Inverse();
		for (FVector3f& P : Laid.Positions) P = FVector3f(Lay.RotateVector(FVector(P)));
		const FString File = Scope.File(*FString::Printf(TEXT("van%d.glb"), int32(Up)));
		if (!TestTrue(TEXT("the sample is written"), SaveGlb(File, Laid))) return false;
		const OsdsCarImport::FResult Result = OsdsCarImport::Import(File, TEXT("mini15s"));
		if (!TestTrue(Side + TEXT(" up: a van becomes a car: ") + Result.Detail, Result.bOk)) continue;
		FOsdsRiggedCar Rig;
		if (!Shown(Result.Id, Rig)) continue;
		TestTrue(Side + TEXT(" up: found"), Rig.Up == Up);
		TestTrue(FString::Printf(TEXT("%s up: taller (%.2f m) than wide (%.2f m)"), *Side, Rig.ModelHeightM, Rig.ModelWidthM), Rig.ModelHeightM > Rig.ModelWidthM * 1.15);
		if (Up == ESide::PlusY)
		{
			// The way out for a wrong guess: the file says the roof is down, "Stand it up" finds the wheels.
			const FString Path = OsdsPlayerCars::PresentationFilePath(Result.Id);
			FString Text, Error;
			TestTrue(TEXT("the side is kept in the car's file"), FFileHelper::LoadFileToString(Text, *Path) && Text.Contains(TEXT("\"+y\"")));
			FFileHelper::SaveStringToFile(Text.Replace(TEXT("\"+y\""), TEXT("\"-y\"")), *Path);
			TestTrue(TEXT("stand it up"), OsdsCarImport::StandUp(Result.Id, Error));
			FOsdsRiggedCar Stood;
			if (Shown(Result.Id, Stood)) TestTrue(TEXT("it stands on its wheels"), Stood.Up == ESide::PlusY);
			TestFalse(TEXT("no other side has wheels"), OsdsCarImport::StandUp(Result.Id, Error));
			FOsdsRiggedCar Still;
			if (Shown(Result.Id, Still)) TestTrue(TEXT("and it stays as it was"), Still.Up == ESide::PlusY);
			TestFalse(TEXT("a game car cannot be stood up"), OsdsCarImport::StandUp(TEXT("porsche992"), Error));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarImportRefusedTest, "OSDS.Vehicle.CarImport.BadFilesSayWhy", ImportFlags)
bool FOsdsCarImportRefusedTest::RunTest(const FString& Parameters)
{
	FScopedImport Scope(TEXT("Refused"));
	AddExpectedError(TEXT("ADDCAR FAIL"), EAutomationExpectedErrorFlags::Contains, 0);
	auto Refused = [&](const FString& File, const TCHAR* Says, const TCHAR* What)
	{
		const OsdsCarImport::FResult Result = OsdsCarImport::Import(File, TEXT("mini15s"));
		TestFalse(FString(What) + TEXT(" is refused"), Result.bOk);
		TestTrue(FString(What) + TEXT(": says why: ") + Result.Problem, Result.Problem.Contains(Says));
	};
	FFileHelper::SaveStringToFile(TEXT("hello"), *Scope.File(TEXT("note.glb")));
	Refused(Scope.File(TEXT("note.glb")), TEXT("isn't a GLB"), TEXT("a text file"));
	FFileHelper::SaveStringToFile(TEXT("v 0 0 0"), *Scope.File(TEXT("car.obj")));
	Refused(Scope.File(TEXT("car.obj")), TEXT("choose GLB"), TEXT("an OBJ file"));
	Refused(Scope.File(TEXT("missing.glb")), TEXT("couldn't read"), TEXT("a missing file"));
	SaveGlb(Scope.File(TEXT("slab.glb")), Skin(false));
	Refused(Scope.File(TEXT("slab.glb")), TEXT("four wheels"), TEXT("a body without wheels"));
	SaveGlb(Scope.File(TEXT("packed.glb")), Skin(false), TEXT("\"extensionsRequired\":[\"KHR_draco_mesh_compression\"],"));
	Refused(Scope.File(TEXT("packed.glb")), TEXT("compressed"), TEXT("a compressed model"));
	TestEqual(TEXT("nothing is left behind"), OsdsPlayerCars::FindIds().Num(), 0);
	TArray<FString> Folders;
	IFileManager::Get().FindFiles(Folders, *(OsdsPlayerCars::Folder() / TEXT("*")), false, true);
	TestEqual(TEXT("no half-made folder either"), Folders.Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarImportNamesTest, "OSDS.Vehicle.CarImport.NamesAndFiles", ImportFlags)
bool FOsdsCarImportNamesTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("a Meshy file"), OsdsCarImport::NameFromFile(TEXT("C:/x/Meshy_AI_Blue_Pickup_0512083011_texture.glb")), FString(TEXT("Blue Pickup")));
	TestEqual(TEXT("a year stays"), OsdsCarImport::NameFromFile(TEXT("coupe-1967.glb")), FString(TEXT("Coupe 1967")));
	TestEqual(TEXT("nothing but noise"), OsdsCarImport::NameFromFile(TEXT("model.glb")), FString(TEXT("My car")));
	FScopedImport Scope(TEXT("Names"));
	for (const TCHAR* Name : { TEXT("a.glb"), TEXT("b.glb"), TEXT("c.txt") }) FFileHelper::SaveStringToFile(TEXT("x"), *Scope.File(Name));
	IFileManager::Get().SetTimeStamp(*Scope.File(TEXT("a.glb")), FDateTime(2026, 1, 1));
	const TArray<OsdsCarImport::FFoundModel> Found = OsdsCarImport::FindModelsIn({ Scope.Root / TEXT("Downloads"), Scope.Root / TEXT("None") }, 5);
	TestTrue(TEXT("only .glb files, newest first"), Found.Num() == 2 && Found[0].Name == TEXT("B") && Found[1].Name == TEXT("A"));
	return true;
}

#endif
