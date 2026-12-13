// Copyright OSDS contributors. All Rights Reserved.

#include "Flight/OsdsJetMaterials.h"

#include "Materials/Material.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionVertexColor.h"
#include "Presentation/OsdsCarMaterialLibrary.h"
#include "Rendering/OsdsShaderSafety.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
	TStrongObjectPtr<UMaterialInterface> Vapour;
	const TCHAR* VapourPath = TEXT("/Game/Flight/Materials/M_OsdsJetVapour.M_OsdsJetVapour");

#if WITH_EDITOR
	template <typename T>
	T* Add(UMaterial* Material, int32 X, int32 Y)
	{
		T* Expression = NewObject<T>(Material, NAME_None, RF_Transactional);
		Material->GetExpressionCollection().AddExpression(Expression);
		Expression->Material = Material;
		Expression->MaterialExpressionEditorX = X;
		Expression->MaterialExpressionEditorY = Y;
		Expression->UpdateMaterialExpressionGuid(true, false);
		return Expression;
	}

	UMaterial* BuildVapour()
	{
		UMaterial* Material = NewObject<UMaterial>(GetTransientPackage(), TEXT("M_OsdsJetVapour"), RF_Transient | RF_Public);
		// Soft, lit cloud: translucent, lit by the sky and sun as a volume (no hard surface shading).
		Material->BlendMode = BLEND_Translucent;
		Material->SetShadingModel(MSM_DefaultLit);
		Material->TranslucencyLightingMode = TLM_VolumetricNonDirectional;
		Material->TwoSided = true;
		Material->SetUsageByFlag(MATUSAGE_StaticLighting, false);
		UMaterialEditorOnlyData* Data = Material->GetEditorOnlyData();
		UMaterialExpressionVertexColor* Colour = Add<UMaterialExpressionVertexColor>(Material, -700, 0);
		UMaterialExpressionTextureCoordinate* Uv = Add<UMaterialExpressionTextureCoordinate>(Material, -700, 200);
		UMaterialExpressionScalarParameter* Strength = Add<UMaterialExpressionScalarParameter>(Material, -700, 350);
		Strength->ParameterName = TEXT("Strength");
		Strength->DefaultValue = 1.f;
		UMaterialExpressionScalarParameter* EdgeFade = Add<UMaterialExpressionScalarParameter>(Material, -700, 450);
		EdgeFade->ParameterName = TEXT("EdgeFade");
		EdgeFade->DefaultValue = 1.f;
		// Opacity: the vertex alpha (age and density), soft at both edges of a ribbon (UV.x across it),
		// and broken up a little along it so a long trail is not one smooth band.
		UMaterialExpressionCustom* Opacity = Add<UMaterialExpressionCustom>(Material, -300, 200);
		Opacity->Description = TEXT("OSDS vapour opacity");
		Opacity->Code = TEXT("float x = saturate(UV.x);\n"
			"float edge = sin(3.14159265 * x);\n"
			"edge = lerp(1.0, edge * edge, E);\n"
			"float puff = 0.78 + 0.22 * sin(UV.y * 23.0 + x * 5.0) * sin(UV.y * 7.3 + 1.7);\n"
			"return saturate(A * S * edge * lerp(1.0, puff, E));");
		Opacity->OutputType = CMOT_Float1;
		Opacity->Inputs.Reset();
		auto Input = [Opacity](const TCHAR* Name, UMaterialExpression* From, int32 Output)
		{
			FCustomInput& In = Opacity->Inputs.AddDefaulted_GetRef();
			In.InputName = Name;
			In.Input.Connect(Output, From);
		};
		Input(TEXT("UV"), Uv, 0);
		Input(TEXT("A"), Colour, 4);
		Input(TEXT("S"), Strength, 0);
		Input(TEXT("E"), EdgeFade, 0);
		Data->BaseColor.Connect(0, Colour);
		Data->Opacity.Connect(0, Opacity);
		Material->PreEditChange(nullptr);
		OsdsShaderSafety::PatchForRayTracing(Material);
		Material->PostEditChange();
		return Material;
	}
#endif
}

UMaterialInterface* OsdsJetMaterials::GetVapour()
{
	if (Vapour.IsValid()) return Vapour.Get();
	UMaterialInterface* Loaded = nullptr;
#if WITH_EDITOR
	Loaded = BuildVapour();
#else
	Loaded = LoadObject<UMaterialInterface>(nullptr, VapourPath);
#endif
	// A cooked game without the saved material falls back to the dithered ghost (no soft edges).
	if (!Loaded) Loaded = OsdsCarMaterials::GetMaster(EOsdsCarMaster::Ghost);
	Vapour.Reset(Loaded);
	return Loaded;
}

bool OsdsJetMaterials::IsSoftVapour()
{
	UMaterialInterface* Material = GetVapour();
	return Material && Material->GetBlendMode() == BLEND_Translucent;
}
