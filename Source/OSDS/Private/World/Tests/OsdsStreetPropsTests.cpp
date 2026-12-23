// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Engine/StaticMesh.h"
#include "HAL/IConsoleManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "PhysicsEngine/BodySetup.h"
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsStreetProps.h"

namespace
{
	const TCHAR* const FurnitureKinds[] = { TEXT("hydrant"), TEXT("bench"), TEXT("bin"), TEXT("bollard"), TEXT("utility_box"), TEXT("mailbox") };

	struct FModelsCVar
	{
		IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.FurnitureModels"));
		int32 Old = Var ? Var->GetInt() : 1;
		void Set(int32 V) { if (Var) Var->Set(V, ECVF_SetByCode); }
		~FModelsCVar() { Set(Old); }
	};
}

// The fallback: a model that is not in the build is left out of the catalogue (so its kind is built
// from code boxes as before), and with no models warmed or with osds.World.FurnitureModels 0 every
// kind answers "build the code version".
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStreetPropsFallbackTest, "OSDS.World.StreetProps.Fallback",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOsdsStreetPropsFallbackTest::RunTest(const FString& Parameters)
{
	const FString Json = TEXT("{\"entries\": [")
		TEXT("{\"key\": \"gone\", \"path\": \"/Game/Carla/Static/Static/SM_NoSuchHydrant.SM_NoSuchHydrant\", \"kind\": \"hydrant\", \"furniture\": true},")
		TEXT("{\"key\": \"gone_file\", \"path\": \"data/art/props/no-such-mailbox.glb\", \"kind\": \"mailbox\", \"furniture\": true},")
		TEXT("{\"key\": \"mailbox\", \"path\": \"data/art/props/mailbox.glb\", \"kind\": \"mailbox\", \"furniture\": true, \"yaw_deg\": 0, \"tint\": \"slots\", \"native\": [128, 128, 128], \"shadow_m\": 30}")
		TEXT("]}");
	const TArray<FOsdsCarlaEntry> Parsed = OsdsCarlaCatalog::Parse(Json);
	TestEqual(TEXT("models not in the build are left out"), Parsed.Num(), 1);
	if (Parsed.Num() == 1)
	{
		TestEqual(TEXT("the model that is there stays"), Parsed[0].Key, FString(TEXT("mailbox")));
		TestTrue(TEXT("a furniture entry"), Parsed[0].bFurniture);
		TestEqual(TEXT("its near-shadow distance"), Parsed[0].ShadowM, 30.0);
		TestEqual(TEXT("its tint"), Parsed[0].Tint, FString(TEXT("slots")));
	}
	TestNull(TEXT("a model file that is not there builds no mesh"), OsdsStreetProps::LoadModelMesh(TEXT("data/art/props/no-such-mailbox.glb")));

	FModelsCVar CVar;
	OsdsStreetProps::ResetForTests();
	for (const TCHAR* Kind : FurnitureKinds)
	{
		TestEqual(FString::Printf(TEXT("%s: code version before the models are checked"), Kind), OsdsStreetProps::EntryFor(Kind, 7u), static_cast<int32>(INDEX_NONE));
	}
	OsdsStreetProps::Warm();
	CVar.Set(0);
	for (const TCHAR* Kind : FurnitureKinds)
	{
		TestEqual(FString::Printf(TEXT("%s: code version with osds.World.FurnitureModels 0"), Kind), OsdsStreetProps::EntryFor(Kind, 7u), static_cast<int32>(INDEX_NONE));
	}
	TestEqual(TEXT("a kind with no model: the code version"), OsdsStreetProps::EntryFor(TEXT("picnic_table"), 7u), static_cast<int32>(INDEX_NONE));
	return true;
}

// The lookup: every furniture model in the catalogue either draws (its mesh loads, every slot has the
// prop material with the model's colour map, it stands on the ground, a car stops at it) or says why
// not and leaves its kind to the code version. Writes Saved/StreetProps.txt.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStreetPropsLookupTest, "OSDS.World.StreetProps.Lookup",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOsdsStreetPropsLookupTest::RunTest(const FString& Parameters)
{
	FModelsCVar CVar;
	CVar.Set(1);
	OsdsStreetProps::ResetForTests();
	OsdsStreetProps::Warm();
	const TArray<FOsdsCarlaEntry>& All = OsdsCarlaCatalog::Entries();
	TArray<FString> Lines;
	int32 Drawn = 0;
	for (int32 i = 0; i < All.Num(); ++i)
	{
		const FOsdsCarlaEntry& E = All[i];
		if (!E.bFurniture) continue;
		const FString Problem = OsdsStreetProps::Problem(i);
		UStaticMesh* Mesh = OsdsCarlaCatalog::Mesh(i);
		// As placed: the mesh's bounds times the entry's per-axis size factor.
		const FBox Raw = Mesh ? Mesh->GetBoundingBox() : FBox(ForceInit);
		const FBox Box = Mesh ? FBox(Raw.Min * E.ScaleXYZ, Raw.Max * E.ScaleXYZ) : Raw;
		Lines.Add(FString::Printf(TEXT("%s %s %s size %.2fx%.2fx%.2f m z %.2f..%.2f %s"), Problem.IsEmpty() ? TEXT("MODEL") : TEXT("CODE "), *E.Kind, *E.Key,
			Box.GetSize().X / 100.0, Box.GetSize().Y / 100.0, Box.GetSize().Z / 100.0, Box.Min.Z / 100.0, Box.Max.Z / 100.0, *Problem));
		if (!Problem.IsEmpty())
		{
			TestEqual(FString::Printf(TEXT("%s is not drawn, so the lookup does not hand it out"), *E.Key), OsdsStreetProps::Material(i, 0), static_cast<UMaterialInterface*>(nullptr));
			continue;
		}
		++Drawn;
		if (!TestNotNull(FString::Printf(TEXT("%s: mesh"), *E.Key), Mesh)) continue;
		for (int32 Slot = 0; Slot < Mesh->GetStaticMaterials().Num(); ++Slot)
		{
			UMaterialInterface* M = OsdsStreetProps::Material(i, Slot);
			TestTrue(FString::Printf(TEXT("%s slot %d: the prop material, not default grey"), *E.Key, Slot),
				M && M->GetMaterial() && M->GetMaterial() != UMaterial::GetDefaultMaterial(MD_Surface));
		}
		const double Height = Box.GetSize().Z / 100.0;
		// A race venue's things (OsdsTrackVenue) may stand taller: a portable toilet 2.3 m, a light tower up to 9 m.
		const double MaxM = E.Kind.StartsWith(TEXT("venue_")) ? 9.5 : 2.5;
		TestTrue(FString::Printf(TEXT("%s: a street-furniture size (%.2f m tall)"), *E.Key, Height), Height > (E.bLate ? 0.15 : 0.25) && Height < MaxM);
		const double Foot = (Box.Min.Z + OsdsStreetProps::BaseOffsetCm(i)) / 100.0;
		if (!E.Path.EndsWith(TEXT(".glb")))
		{
			TestTrue(FString::Printf(TEXT("%s: stands on the ground (foot %.3f m)"), *E.Key, Foot), Foot < 0.0 && Foot > -0.05);
		}
		if (E.bCollide)
		{
			const UBodySetup* Body = Mesh->GetBodySetup();
			TestTrue(FString::Printf(TEXT("%s: a car stops at it"), *E.Key), Body && Body->AggGeom.GetElementCount() > 0);
		}
		// A bollard is a US 6 in steel pipe (0.168 m outside) standing 3 ft (0.914 m) above grade:
		// City of Raleigh standard detail GW-10.06.
		if (E.Kind == TEXT("bollard"))
		{
			TestNearlyEqual(FString::Printf(TEXT("%s: 6 in pipe across"), *E.Key), Box.GetSize().X / 100.0, 0.168, 0.01);
			TestNearlyEqual(FString::Printf(TEXT("%s: 3 ft above grade"), *E.Key), Box.Max.Z / 100.0, 0.914, 0.03);
		}
		// Asked for its kind, the lookup hands out one of the kind's drawn models.
		const int32 Got = OsdsStreetProps::EntryFor(E.Kind, 0u);
		TestTrue(FString::Printf(TEXT("%s: the lookup finds a %s model"), *E.Key, *E.Kind), All.IsValidIndex(Got) && All[Got].Kind == E.Kind);
	}
	// Our own mailbox ships in data/: it must always draw, with the USPS floor height.
	for (int32 i = 0; i < All.Num(); ++i)
	{
		if (All[i].Kind != TEXT("mailbox")) continue;
		TestTrue(TEXT("the mailbox model draws"), OsdsStreetProps::Problem(i).IsEmpty());
		if (UStaticMesh* Mesh = OsdsCarlaCatalog::Mesh(i))
		{
			// Box floor 1.09 m above the road, a 0.22 m box on it (USPS curbside guidelines; OsdsStreetFurniture).
			TestNearlyEqual(TEXT("the mailbox's top: floor 1.09 m + 0.22 m"), Mesh->GetBoundingBox().Max.Z / 100.0, 1.31, 0.03);
			TestTrue(TEXT("the mailbox: three paint slots (box, post, flag)"), Mesh->GetStaticMaterials().Num() == 3);
		}
	}
	FFileHelper::SaveStringArrayToFile(Lines, *FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("StreetProps.txt")));
	AddInfo(FString::Printf(TEXT("Street prop models drawn: %d (Saved/StreetProps.txt)"), Drawn));
	UE_LOG(LogTemp, Display, TEXT("STREETPROPS %d drawn"), Drawn);
	return true;
}

#endif
