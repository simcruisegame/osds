// Copyright OSDS contributors. All Rights Reserved.

#include "Materials/Material.h"
#include "Misc/AutomationTest.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsWorldResources.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

namespace OsdsSavedMaterialTest
{
	TSet<FName> ParameterNames(const UMaterialInterface& Material)
	{
		TSet<FName> Out;
		TArray<FMaterialParameterInfo> Infos;
		TArray<FGuid> Ids;
		Material.GetAllScalarParameterInfo(Infos, Ids);
		for (const FMaterialParameterInfo& Info : Infos) Out.Add(Info.Name);
		Material.GetAllVectorParameterInfo(Infos, Ids);
		for (const FMaterialParameterInfo& Info : Infos) Out.Add(Info.Name);
		Material.GetAllTextureParameterInfo(Infos, Ids);
		for (const FMaterialParameterInfo& Info : Infos) Out.Add(Info.Name);
		return Out;
	}
}

// Editor runs build the tile materials from the code; a packaged game loads the saved copies. One saved before a new
// parameter silently ignores it: osds.World.BrickTint did nothing with a building material saved before it (#265, #271).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSavedMaterialsTest, "OSDS.World.SavedMaterials",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsSavedMaterialsTest::RunTest(const FString& Parameters)
{
	using namespace OsdsSavedMaterialTest;
	for (int32 i = 0; i < static_cast<int32>(EOsdsTileLayer::Count); ++i)
	{
		const EOsdsTileLayer Layer = static_cast<EOsdsTileLayer>(i);
		const FString Name = OsdsWorldMaterials::LayerName(Layer);
		const UMaterialInterface* Saved = LoadObject<UMaterialInterface>(nullptr, *OsdsWorldMaterials::AssetPath(Layer));
		const UMaterial* Built = OsdsWorldMaterials::BuildMaterial(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("OsdsSavedMaterialTest")), Layer, RF_Transient);
		if (!TestNotNull(*FString::Printf(TEXT("%s: the saved material"), *Name), Saved) || !TestNotNull(*FString::Printf(TEXT("%s: the material from the code"), *Name), Built)) continue;
		const TSet<FName> Want = ParameterNames(*Built), Have = ParameterNames(*Saved);
		TestTrue(*FString::Printf(TEXT("%s: the code's material has parameters"), *Name), Want.Num() > 0);
		// The switch this test was written for: the comparison below must be able to see it.
		if (Layer == EOsdsTileLayer::Building) TestTrue(TEXT("Building: the code's material has BrickTint"), Want.Contains(TEXT("BrickTint")));
		for (const FName& Parameter : Want)
		{
			TestTrue(*FString::Printf(TEXT("%s: the saved material has %s (else run the OsdsBuildWorldMaterials commandlet and commit the files)"), *Name, *Parameter.ToString()), Have.Contains(Parameter));
		}
	}
	return true;
}

#endif
