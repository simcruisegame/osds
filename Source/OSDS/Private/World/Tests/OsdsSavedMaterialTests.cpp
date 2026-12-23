// Copyright OSDS contributors. All Rights Reserved.

#include "Engine/Font.h"
#include "Engine/Texture.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionFontSampleParameter.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Misc/AutomationTest.h"
#include "Misc/PackageName.h"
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

	/** What feeds a pin: the kind of node, its name or UV set, and which of its outputs. */
	FString Source(const FExpressionInput& Input)
	{
		const UMaterialExpression* From = Input.Expression;
		if (!From) return TEXT("nothing");
		FString Name;
		if (const UMaterialExpressionTextureCoordinate* Uv = Cast<UMaterialExpressionTextureCoordinate>(From)) Name = FString::FromInt(Uv->CoordinateIndex);
		else if (const UMaterialExpressionCustom* Custom = Cast<UMaterialExpressionCustom>(From)) Name = Custom->Description;
		else if (From->HasAParameterName()) Name = From->GetParameterName().ToString();
		return FString::Printf(TEXT("%s(%s):%d"), *From->GetClass()->GetName(), *Name, Input.OutputIndex);
	}

	/**
	 * What the code decides about a material, by name: the shader code, inputs and outputs of each custom node, what
	 * feeds each input and each output of the material, the default of each parameter, the constants, and how it is
	 * drawn. Not compared: how a texture is sampled (sampler type) and the tiling of a UV node. Nothing that a save changes by itself (ids,
	 * editor positions, the order of the nodes, compiled shaders), so saving the same code again never differs.
	 */
	TMap<FString, FString> Describe(UMaterial& Material)
	{
		TMap<FString, FString> Out;
		Out.Add(TEXT("how it is drawn"), FString::Printf(TEXT("blend %d, two sided %d, tangent space normal %d, instanced %d, shading models %d"),
			static_cast<int32>(Material.GetBlendMode()), Material.IsTwoSided() ? 1 : 0, Material.bTangentSpaceNormal ? 1 : 0, Material.bUsedWithInstancedStaticMeshes ? 1 : 0,
			static_cast<int32>(Material.GetShadingModels().GetShadingModelField())));
		FString Outputs;
		for (int32 I = 0; I < static_cast<int32>(MP_MAX); ++I)
		{
			const FExpressionInput* Input = Material.GetExpressionInputForProperty(static_cast<EMaterialProperty>(I));
			if (Input && Input->Expression) Outputs += FString::Printf(TEXT("%s=%s "), *StaticEnum<EMaterialProperty>()->GetNameStringByValue(I), *Source(*Input));
		}
		Out.Add(TEXT("what feeds the material's outputs"), Outputs);
		FString Constants;
		for (const TObjectPtr<UMaterialExpression>& Node : Material.GetExpressions())
		{
			const UMaterialExpression* Expression = Node.Get();
			if (const UMaterialExpressionScalarParameter* Scalar = Cast<UMaterialExpressionScalarParameter>(Expression))
			{
				Out.Add(TEXT("the default of ") + Scalar->ParameterName.ToString(), FString::Printf(TEXT("%.6f"), Scalar->DefaultValue));
			}
			else if (const UMaterialExpressionVectorParameter* Vector = Cast<UMaterialExpressionVectorParameter>(Expression))
			{
				const FLinearColor& V = Vector->DefaultValue;
				Out.Add(TEXT("the default of ") + Vector->ParameterName.ToString(), FString::Printf(TEXT("%.6f %.6f %.6f %.6f"), V.R, V.G, V.B, V.A));
			}
			else if (const UMaterialExpressionTextureObjectParameter* Texture = Cast<UMaterialExpressionTextureObjectParameter>(Expression))
			{
				Out.Add(TEXT("the default of ") + Texture->ParameterName.ToString(), GetPathNameSafe(Texture->Texture.Get()));
			}
			else if (const UMaterialExpressionFontSampleParameter* Font = Cast<UMaterialExpressionFontSampleParameter>(Expression))
			{
				Out.Add(TEXT("the default of ") + Font->ParameterName.ToString(), FString::Printf(TEXT("%s page %d"), *GetPathNameSafe(Font->Font.Get()), Font->FontTexturePage));
			}
			else if (const UMaterialExpressionConstant* Constant = Cast<UMaterialExpressionConstant>(Expression))
			{
				Constants += FString::Printf(TEXT("%.6f "), Constant->R);
			}
			else if (const UMaterialExpressionCustom* Custom = Cast<UMaterialExpressionCustom>(Expression))
			{
				const FString Name = FString::Printf(TEXT("'%s'"), *Custom->Description);
				Out.Add(TEXT("the shader code of ") + Name, Custom->Code.Replace(TEXT("\r\n"), TEXT("\n")));
				FString Pins, Feeds;
				for (const FCustomInput& Input : Custom->Inputs)
				{
					Pins += Input.InputName.ToString() + TEXT(" ");
					Feeds += Input.InputName.ToString() + TEXT("=") + Source(Input.Input) + TEXT(" ");
				}
				Out.Add(TEXT("what feeds the inputs of ") + Name, Feeds);
				Pins += FString::Printf(TEXT("-> %d"), static_cast<int32>(Custom->OutputType));
				for (const FCustomOutput& Output : Custom->AdditionalOutputs) Pins += FString::Printf(TEXT(" %s:%d"), *Output.OutputName.ToString(), static_cast<int32>(Output.OutputType));
				Out.Add(TEXT("the inputs and outputs of ") + Name, Pins);
			}
		}
		Out.Add(TEXT("the constants"), Constants);
		return Out;
	}

	/** The first place where two texts differ, short enough for a log line. */
	FString FirstDifference(const FString& Saved, const FString& Code)
	{
		int32 At = 0;
		while (At < Saved.Len() && At < Code.Len() && Saved[At] == Code[At]) ++At;
		const int32 From = FMath::Max(0, At - 20);
		return FString::Printf(TEXT("saved '%s', code '%s'"), *Saved.Mid(From, 70).Replace(TEXT("\n"), TEXT(" ")), *Code.Mid(From, 70).Replace(TEXT("\n"), TEXT(" ")));
	}

	/** What the code has and the saved copy lacks or has otherwise, one line each. */
	TArray<FString> Differences(const TMap<FString, FString>& Saved, const TMap<FString, FString>& Code)
	{
		TArray<FString> Out;
		for (const TPair<FString, FString>& Pair : Code)
		{
			const FString* Have = Saved.Find(Pair.Key);
			if (!Have) Out.Add(Pair.Key + TEXT(" is missing"));
			else if (!Have->Equals(Pair.Value, ESearchCase::CaseSensitive)) Out.Add(Pair.Key + TEXT(": ") + FirstDifference(*Have, Pair.Value));
		}
		return Out;
	}
}

// Editor runs build the tile materials from the code; a packaged game loads the saved copies. One saved before a new
// parameter silently ignores it: osds.World.BrickTint did nothing with a building material saved before it (#265, #271).
// A changed default, changed shader code or a moved wire is just as silent, so those are compared too. Only the tile layers are
// covered: the car, tree, grass, rail and other saved materials are not.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSavedMaterialsTest, "OSDS.World.SavedMaterials",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsSavedMaterialsTest::RunTest(const FString& Parameters)
{
	using namespace OsdsSavedMaterialTest;
	for (int32 i = 0; i < static_cast<int32>(EOsdsTileLayer::Count); ++i)
	{
		const EOsdsTileLayer Layer = static_cast<EOsdsTileLayer>(i);
		const FString Name = OsdsWorldMaterials::LayerName(Layer);
		UMaterialInterface* Saved = LoadObject<UMaterialInterface>(nullptr, *OsdsWorldMaterials::AssetPath(Layer));
		UMaterial* Built = OsdsWorldMaterials::BuildMaterial(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("OsdsSavedMaterialTest")), Layer, RF_Transient);
		if (!TestNotNull(*FString::Printf(TEXT("%s: the saved material"), *Name), Saved) || !TestNotNull(*FString::Printf(TEXT("%s: the material from the code"), *Name), Built)) continue;
		const TSet<FName> Want = ParameterNames(*Built), Have = ParameterNames(*Saved);
		TestTrue(*FString::Printf(TEXT("%s: the code's material has parameters"), *Name), Want.Num() > 0);
		// The switch this test was written for: the comparison below must be able to see it.
		if (Layer == EOsdsTileLayer::Building) TestTrue(TEXT("Building: the code's material has BrickTint"), Want.Contains(TEXT("BrickTint")));
		if (Layer == EOsdsTileLayer::Building) TestTrue(TEXT("Building: the code's material has WallDepth"), Want.Contains(TEXT("WallDepth")));
		for (const FName& Parameter : Want)
		{
			TestTrue(*FString::Printf(TEXT("%s: the saved material has %s (else run the OsdsBuildWorldMaterials commandlet and commit the files)"), *Name, *Parameter.ToString()), Have.Contains(Parameter));
		}
		UMaterial* SavedMaterial = Saved->GetMaterial();
		if (!TestNotNull(*FString::Printf(TEXT("%s: the saved material's nodes"), *Name), SavedMaterial)) continue;
		const TMap<FString, FString> SavedText = Describe(*SavedMaterial);
		TMap<FString, FString> CodeText = Describe(*Built);
		// Without CARLA's art on this PC the code falls back to flat walls; the saved copy was made with it.
		for (const TPair<const TCHAR*, const TCHAR*>& Art : { TPair<const TCHAR*, const TCHAR*>(TEXT("Brick"), TEXT("/Game/Carla/Static/GenericMaterials/Facade/Textures/T_Brick_02_d")),
			TPair<const TCHAR*, const TCHAR*>(TEXT("Concrete"), TEXT("/Game/Carla/Static/GenericMaterials/Facade/Textures/T_Facade05_d")) })
		{
			if (FPackageName::DoesPackageExist(Art.Value)) continue;
			const FString Key = FString(TEXT("the default of ")) + Art.Key;
			if (CodeText.Remove(Key) + CodeText.Remove(Key + TEXT("On")) > 0) AddInfo(FString::Printf(TEXT("%s: %s is not on this PC, its two defaults are not compared"), *Name, Art.Value));
		}
		for (const FString& Difference : Differences(SavedText, CodeText))
		{
			AddError(FString::Printf(TEXT("%s: the saved material is not what the code makes now, %s (run the OsdsBuildWorldMaterials commandlet and commit this file)"), *Name, *Difference));
		}
	}
	return true;
}

// The comparison above must see a changed default, changed shader code, a moved wire and another shading model, and nothing in a second build.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSavedMaterialsGuardTest, "OSDS.World.SavedMaterialsGuard",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsSavedMaterialsGuardTest::RunTest(const FString& Parameters)
{
	using namespace OsdsSavedMaterialTest;
	auto Build = []() { return OsdsWorldMaterials::BuildMaterial(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("OsdsSavedMaterialGuard")), EOsdsTileLayer::Concrete, RF_Transient); };
	UMaterial* First = Build();
	UMaterial* Second = Build();
	if (!TestNotNull(TEXT("a material"), First) || !TestNotNull(TEXT("a second one"), Second)) return false;
	const TMap<FString, FString> Want = Describe(*First);
	TestEqual(TEXT("the same code twice is the same material"), Differences(Describe(*Second), Want).Num(), 0);
	bool bCode = false, bDefault = false, bUv = false, bOutput = false;
	for (const TObjectPtr<UMaterialExpression>& Node : Second->GetExpressions())
	{
		if (UMaterialExpressionCustom* Custom = Cast<UMaterialExpressionCustom>(Node.Get()); Custom && !bCode)
		{
			Custom->Code += TEXT(" ");
			bCode = true;
			// Specular from the roughness output (1) in place of its own.
			FExpressionInput* Specular = Second->GetExpressionInputForProperty(MP_Specular);
			if (Specular && Specular->Expression == Custom && Specular->OutputIndex != 1) { Specular->Connect(1, Custom); bOutput = true; }
		}
		if (UMaterialExpressionTextureCoordinate* Uv = Cast<UMaterialExpressionTextureCoordinate>(Node.Get()); Uv && !bUv) { Uv->CoordinateIndex += 1; bUv = true; }
		if (UMaterialExpressionScalarParameter* Scalar = Cast<UMaterialExpressionScalarParameter>(Node.Get()); Scalar && !bDefault) { Scalar->DefaultValue += 0.01f; bDefault = true; }
	}
	TestTrue(TEXT("the material has code, a default, a UV set and an output to change"), bCode && bDefault && bUv && bOutput);
	TestEqual(TEXT("the changed code, default, UV set and output are all seen"), Differences(Describe(*Second), Want).Num(), 4);
	Second->SetShadingModel(MSM_Unlit);
	TestEqual(TEXT("and so is another shading model"), Differences(Describe(*Second), Want).Num(), 5);
	return true;
}

#endif
