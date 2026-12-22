// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsStreetProps.h"

#include "World/OsdsCarlaCatalog.h"
#include "Presentation/OsdsCarAssets.h"
#include "Presentation/OsdsCarMaterialLibrary.h"
#include "Presentation/OsdsCarModelRig.h"
#include "Presentation/OsdsGltfModel.h"
#include "Rendering/OsdsShaderSafety.h"

#include "Engine/StaticMesh.h"
#include "Engine/Texture.h"
#include "Engine/Texture2D.h"
#include "HAL/IConsoleManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "PhysicsEngine/BodySetup.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectGlobals.h"
#include <atomic>

#if WITH_EDITOR
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionLocalPosition.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureBase.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogOsdsStreetProps, Log, All);

namespace
{
	TAutoConsoleVariable<int32> CVarModels(TEXT("osds.World.FurnitureModels"), 1,
		TEXT("Street furniture on tiles built after the change. 1 (default): hydrants, benches, bins, bollards and mailboxes as models where they load (else the code-built boxes); 0: the code-built boxes only."));

	/** How a slot is tinted (the material's Mode parameter). */
	enum class ETint : uint8 { None = 0, Saturated = 1, All = 2, Slot1 = 3, Slot2 = 4 };

	struct FModel
	{
		FString Problem;
		double BaseOffsetCm = 0.0;
		TArray<TStrongObjectPtr<UMaterialInterface>> Slots;
	};

	struct FGlbSlot
	{
		FLinearColor Colour = FLinearColor::White;
		ETint Tint = ETint::None;
		float Rough = 0.6f;
		float Metal = 0.f;
		/** The model's own maps (files), empty: none. */
		FString BaseFile, NormalFile, OrmFile;
	};

	struct FGlbModel
	{
		TStrongObjectPtr<UStaticMesh> Mesh;
		TArray<FGlbSlot> Slots;
		FString Problem;
	};

	std::atomic<bool> bWarm{ false };
	TMap<FString, TArray<int32>> UsableByKind;
	TMap<int32, FModel> Models;
	TMap<FString, FGlbModel> GlbModels;
	TStrongObjectPtr<UMaterialInterface> BaseMaterial;
	TArray<FString> UsedTextures;
	TMap<FString, TStrongObjectPtr<UMaterialInterface>> OwnMaterials;

	ETint TintOf(const FString& Word)
	{
		if (Word == TEXT("saturated")) return ETint::Saturated;
		if (Word == TEXT("all")) return ETint::All;
		return ETint::None;
	}

	float Luminance(const FLinearColor& C) { return 0.2126f * C.R + 0.7152f * C.G + 0.0722f * C.B; }

	enum class ERole : uint8 { None, Base, Normal, Orm };

	/** What a texture is for, by CARLA's naming (T_<name>_d, _n, _orm); the master's flat defaults and weather textures are not the model's. */
	ERole RoleOf(const UTexture* T)
	{
		const FString N = T->GetName().ToLower();
		if (N.StartsWith(TEXT("t_flat")) || N.Contains(TEXT("rain")) || N.Contains(TEXT("macrovariation")) || N.Contains(TEXT("glow"))) return ERole::None;
		if (N.EndsWith(TEXT("_d")) || N.EndsWith(TEXT("_diff")) || N.EndsWith(TEXT("_basecolor")) || N.EndsWith(TEXT("_albedo"))) return ERole::Base;
		if (N.EndsWith(TEXT("_n")) || N.EndsWith(TEXT("_normal"))) return ERole::Normal;
		if (N.EndsWith(TEXT("_orm"))) return ERole::Orm;
		return ERole::None;
	}

	bool IsColourTexture(const UTexture* T)
	{
		return T->CompressionSettings == TC_Default || T->CompressionSettings == TC_BC7 || T->CompressionSettings == TC_HDR;
	}

	/** Every texture a material uses: its parameters' values (an instance's own textures) and the textures it samples. */
	void TexturesOf(UMaterialInterface* M, TArray<UTexture*>& Out)
	{
		TArray<FMaterialParameterInfo> Infos;
		TArray<FGuid> Ids;
		M->GetAllTextureParameterInfo(Infos, Ids);
		for (const FMaterialParameterInfo& Info : Infos)
		{
			UTexture* T = nullptr;
			if (M->GetTextureParameterValue(Info, T) && T) Out.AddUnique(T);
		}
		TArray<UTexture*> Used;
		M->GetUsedTextures(Used);
		for (UTexture* T : Used) if (T) Out.AddUnique(T);
#if WITH_EDITOR
		// A material not compiled yet (the editor compiles shaders in the background) reports no
		// used textures: read its expressions.
		if (UMaterial* Base = M->GetMaterial())
		{
			for (UMaterialExpression* E : Base->GetExpressions())
			{
				if (const UMaterialExpressionTextureBase* TB = Cast<UMaterialExpressionTextureBase>(E))
				{
					if (TB->Texture) Out.AddUnique(TB->Texture);
				}
			}
		}
#endif
	}

	/** A model without simple collision gets its bounding box, so a car stops at it like at the code-built version. */
	void EnsureCollision(UStaticMesh* Mesh)
	{
		if (!Mesh) return;
		if (!Mesh->GetBodySetup()) Mesh->CreateBodySetup();
		UBodySetup* Body = Mesh->GetBodySetup();
		if (!Body || Body->AggGeom.GetElementCount() > 0) return;
		const FBox Box = Mesh->GetBoundingBox();
		FKBoxElem Elem(Box.GetSize().X, Box.GetSize().Y, Box.GetSize().Z);
		Elem.Center = Box.GetCenter();
		Body->AggGeom.BoxElems.Add(Elem);
	}

	UMaterialInterface* LoadBase()
	{
		if (!BaseMaterial.IsValid())
		{
#if WITH_EDITOR
			BaseMaterial.Reset(OsdsStreetProps::BuildMaterial(GetTransientPackage(), TEXT("M_OsdsStreetPropBuild"), RF_Transient));
#else
			BaseMaterial.Reset(LoadObject<UMaterialInterface>(nullptr, *OsdsStreetProps::MaterialPath(), nullptr, LOAD_NoWarn | LOAD_Quiet));
#endif
		}
		return BaseMaterial.Get();
	}

	/** The prop material with a model's own maps (Normal and Orm may be null). Null with the reason when it cannot be. */
	UMaterialInstanceDynamic* MaterialForMaps(UTexture* Base, UTexture* Normal, UTexture* Orm, FString& OutProblem)
	{
		if (!IsColourTexture(Base))
		{
			OutProblem = FString::Printf(TEXT("%s is not a colour texture"), *Base->GetName());
			return nullptr;
		}
		if (Normal && Normal->CompressionSettings != TC_Normalmap) Normal = nullptr;
		// The ORM map's sampler follows how it was imported: CARLA's are linear colour, masks, sRGB
		// colour, and one is even compressed as a normal map (read as constants then).
		float OrmSource = 0.f;
		if (Orm)
		{
			if (Orm->CompressionSettings == TC_Masks) OrmSource = 2.f;
			else if (IsColourTexture(Orm)) OrmSource = Orm->SRGB ? 1.f : 3.f;
		}
		UMaterialInterface* Parent = LoadBase();
		if (!Parent)
		{
			OutProblem = TEXT("the prop material M_OsdsStreetProp is missing");
			return nullptr;
		}
		UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(Parent, GetTransientPackage());
		// A colour map saved without its sRGB flag (T_TrafficCones_03_d, the arrow board) needs the other sampler; the material decodes it.
		M->SetTextureParameterValue(Base->SRGB ? TEXT("BaseTex") : TEXT("BaseLinear"), Base);
		M->SetScalarParameterValue(TEXT("BaseSource"), Base->SRGB ? 0.f : 1.f);
		if (Normal) M->SetTextureParameterValue(TEXT("NormalTex"), Normal);
		if (OrmSource == 1.f) M->SetTextureParameterValue(TEXT("OrmColour"), Orm);
		if (OrmSource == 2.f) M->SetTextureParameterValue(TEXT("OrmMasks"), Orm);
		if (OrmSource == 3.f) M->SetTextureParameterValue(TEXT("OrmLinear"), Orm);
		M->SetScalarParameterValue(TEXT("OrmSource"), OrmSource);
		return M;
	}

	/** The material for a CARLA model's slot: the prop material with the model's own textures. */
	UMaterialInstanceDynamic* MaterialForCarlaSlot(UMaterialInterface* Source, const FOsdsCarlaEntry& E, FString& OutProblem)
	{
		UMaterial* SourceBase = Source ? Source->GetMaterial() : nullptr;
		if (!Source || !SourceBase || SourceBase == UMaterial::GetDefaultMaterial(MD_Surface))
		{
			OutProblem = TEXT("a slot has no material (its parent was not fetched)");
			return nullptr;
		}
		TArray<UTexture*> Textures;
		TexturesOf(Source, Textures);
		UTexture* Base = nullptr;
		UTexture* Normal = nullptr;
		UTexture* Orm = nullptr;
		auto Bigger = [](UTexture* A, UTexture* B) { return !A || (B && B->GetSurfaceWidth() > A->GetSurfaceWidth()); };
		for (UTexture* T : Textures)
		{
			switch (RoleOf(T))
			{
			case ERole::Base: if (Bigger(Base, T)) Base = T; break;
			case ERole::Normal: if (Bigger(Normal, T)) Normal = T; break;
			case ERole::Orm: if (Bigger(Orm, T)) Orm = T; break;
			default: break;
			}
		}
		if (!Base)
		{
			OutProblem = FString::Printf(TEXT("no colour texture found in %s"), *Source->GetName());
			return nullptr;
		}
		UMaterialInstanceDynamic* M = MaterialForMaps(Base, Normal, Orm, OutProblem);
		if (!M) return nullptr;
		M->SetScalarParameterValue(TEXT("Mode"), static_cast<float>(TintOf(E.Tint)));
		M->SetScalarParameterValue(TEXT("NativeLum"), Luminance(E.Native));
		M->SetScalarParameterValue(TEXT("Rough"), static_cast<float>(E.Rough));
		M->SetScalarParameterValue(TEXT("Metal"), static_cast<float>(E.Metal));
		for (UTexture* T : { Base, Normal, Orm }) if (T) UsedTextures.AddUnique(T->GetPathName());
		return M;
	}

	UMaterialInstanceDynamic* MaterialForGlbSlot(const FGlbSlot& S)
	{
		UMaterialInterface* Parent = LoadBase();
		if (!Parent) return nullptr;
		UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(Parent, GetTransientPackage());
		M->SetVectorParameterValue(TEXT("Factor"), S.Colour);
		if (UTexture2D* Base = S.BaseFile.IsEmpty() ? nullptr : OsdsCarMaterials::LoadTexture(S.BaseFile, true, false)) M->SetTextureParameterValue(TEXT("BaseTex"), Base);
		if (UTexture2D* Normal = S.NormalFile.IsEmpty() ? nullptr : OsdsCarMaterials::LoadTexture(S.NormalFile, false, true)) M->SetTextureParameterValue(TEXT("NormalTex"), Normal);
		UTexture2D* Orm = S.OrmFile.IsEmpty() ? nullptr : OsdsCarMaterials::LoadTexture(S.OrmFile, false, false);
		if (Orm) M->SetTextureParameterValue(TEXT("OrmMasks"), Orm);
		M->SetScalarParameterValue(TEXT("OrmSource"), Orm ? 2.f : 0.f);
		M->SetScalarParameterValue(TEXT("Mode"), static_cast<float>(S.Tint));
		M->SetScalarParameterValue(TEXT("NativeLum"), FMath::Max(Luminance(S.Colour), 1e-3f));
		M->SetScalarParameterValue(TEXT("Rough"), S.Rough);
		M->SetScalarParameterValue(TEXT("Metal"), S.Metal);
		return M;
	}

	FString ResolveDataPath(const FString& Path)
	{
		return FPaths::IsRelative(Path) ? FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), Path)) : Path;
	}

#if WITH_EDITOR
	template <typename T>
	T* AddExpr(UMaterial* Material, int32 X, int32 Y)
	{
		T* E = NewObject<T>(Material);
		E->MaterialExpressionEditorX = X;
		E->MaterialExpressionEditorY = Y;
		Material->GetExpressionCollection().AddExpression(E);
		return E;
	}

	const TCHAR* const LinearWhitePackage = TEXT("/Game/World/Materials/T_OsdsPropLinearWhite");

	UTexture* MakeLinearWhite(UObject* Outer, const TCHAR* Name, EObjectFlags Flags)
	{
		FImage Image(4, 4, ERawImageFormat::BGRA8, EGammaSpace::Linear);
		FMemory::Memset(Image.RawData.GetData(), 0xFF, Image.RawData.Num());
		UTexture* Created = FImageUtils::CreateTexture(ETextureClass::TwoD, Image, Outer, Name, Flags, false);
		Created->SRGB = false;
		Created->CompressionSettings = TC_Default;
		Created->PostEditChange();
		return Created;
	}

	/** A 4x4 white texture in linear space for a linear-colour sampler's default (the saved one when there is one). */
	UTexture* LinearWhite()
	{
		if (UTexture* Saved = LoadObject<UTexture>(nullptr, *(FString(LinearWhitePackage) + TEXT(".T_OsdsPropLinearWhite")), nullptr, LOAD_NoWarn | LOAD_Quiet)) return Saved;
		static TStrongObjectPtr<UTexture> Texture;
		if (!Texture.IsValid())
		{
			Texture.Reset(MakeLinearWhite(GetTransientPackage(), TEXT("T_OsdsPropLinearWhiteT"), RF_Transient));
		}
		return Texture.Get();
	}

	/** The engine's per-instance custom data nodes are not exported: made by class name. */
	UMaterialExpression* CustomData(UMaterial* Material, bool bVector, uint32 Index, int32 Y)
	{
		UClass* Class = FindObject<UClass>(nullptr, bVector ? TEXT("/Script/Engine.MaterialExpressionPerInstanceCustomData3Vector") : TEXT("/Script/Engine.MaterialExpressionPerInstanceCustomData"));
		if (!Class) return nullptr;
		UMaterialExpression* E = NewObject<UMaterialExpression>(Material, Class);
		if (FUInt32Property* P = CastField<FUInt32Property>(Class->FindPropertyByName(TEXT("DataIndex")))) P->SetPropertyValue_InContainer(E, Index);
		E->MaterialExpressionEditorX = -900;
		E->MaterialExpressionEditorY = Y;
		Material->GetExpressionCollection().AddExpression(E);
		return E;
	}
#endif
}

namespace OsdsStreetProps
{
	FString MaterialPath()
	{
		return TEXT("/Game/World/Materials/M_OsdsStreetProp.M_OsdsStreetProp");
	}

	UMaterial* BuildMaterial(UObject* Outer, FName Name, EObjectFlags Flags)
	{
#if WITH_EDITOR
		UMaterial* Material = NewObject<UMaterial>(Outer, Name, Flags);
		auto Texture = [Material](const TCHAR* Param, UTexture* Default, EMaterialSamplerType Sampler, int32 Y)
		{
			UMaterialExpressionTextureSampleParameter2D* P = AddExpr<UMaterialExpressionTextureSampleParameter2D>(Material, -900, Y);
			P->ParameterName = Param;
			P->Texture = Default;
			P->SamplerType = Sampler;
			P->UpdateParameterGuid(true, false);
			return P;
		};
		auto Scalar = [Material](const TCHAR* Param, float Default, int32 Y)
		{
			UMaterialExpressionScalarParameter* P = AddExpr<UMaterialExpressionScalarParameter>(Material, -900, Y);
			P->ParameterName = Param;
			P->DefaultValue = Default;
			P->UpdateParameterGuid(true, false);
			return P;
		};
		UTexture* White = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture"));
		UTexture* FlatNormal = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineMaterials/DefaultNormal.DefaultNormal"));
		UTexture* MasksWhite = LoadObject<UTexture>(nullptr, TEXT("/Game/Vehicles/Materials/T_OsdsLinearWhite.T_OsdsLinearWhite"), nullptr, LOAD_NoWarn | LOAD_Quiet);
		UMaterialExpressionTextureSampleParameter2D* BaseTex = Texture(TEXT("BaseTex"), White, SAMPLERTYPE_Color, 0);
		UMaterialExpressionTextureSampleParameter2D* NormalTex = Texture(TEXT("NormalTex"), FlatNormal, SAMPLERTYPE_Normal, 200);
		UMaterialExpressionTextureSampleParameter2D* OrmColour = Texture(TEXT("OrmColour"), White, SAMPLERTYPE_Color, 400);
		UMaterialExpressionTextureSampleParameter2D* OrmMasks = MasksWhite ? Texture(TEXT("OrmMasks"), MasksWhite, SAMPLERTYPE_Masks, 600) : nullptr;
		UMaterialExpressionTextureSampleParameter2D* OrmLinear = Texture(TEXT("OrmLinear"), LinearWhite(), SAMPLERTYPE_LinearColor, 800);
		UMaterialExpressionTextureSampleParameter2D* BaseLinear = Texture(TEXT("BaseLinear"), LinearWhite(), SAMPLERTYPE_LinearColor, 900);
		UMaterialExpressionVectorParameter* Factor = AddExpr<UMaterialExpressionVectorParameter>(Material, -900, 1000);
		Factor->ParameterName = TEXT("Factor");
		Factor->DefaultValue = FLinearColor::White;
		Factor->UpdateParameterGuid(true, false);

		UMaterialExpressionCustom* Surface = AddExpr<UMaterialExpressionCustom>(Material, -300, 0);
		Surface->OutputType = CMOT_Float3;
		Surface->Description = TEXT("OsdsStreetProp");
		// Tint: the place's colour replaces the model's own where the model is painted (Saturated:
		// the coloured parts, so a bench's black iron stays black; All: the whole model; Slot1/2:
		// a mailbox's box and post), keeping the texture's light and dark (wear, dirt, edges) by
		// scaling with its luminance over the model's own colour's.
		Surface->Code = TEXT(
			"float3 d = (BaseSrc < 0.5 ? Base : pow(max(BaseL, 0.0), 2.2)) * Factor;\n"
			"float l = dot(d, float3(0.2126, 0.7152, 0.0722));\n"
			"float mx = max(d.r, max(d.g, d.b));\n"
			"float mn = min(d.r, min(d.g, d.b));\n"
			"float sat = mx > 1e-4 ? (mx - mn) / mx : 0.0;\n"
			"float3 t = T1; float a = A1; float m = 0.0;\n"
			"if (Mode > 3.5) { t = T2; a = A2; m = 1.0; }\n"
			"else if (Mode > 0.5) { m = Mode < 1.5 ? saturate(sat * 3.0 - 0.45) : 1.0; }\n"
			"float3 painted = t * clamp(l / max(NativeLum, 1e-3), 0.0, 1.6);\n"
			"float3 orm = Src < 0.5 ? float3(1.0, Rough, Metal) : (Src < 1.5 ? OrmC : (Src < 2.5 ? OrmM : OrmL));\n"
			"AO = orm.r; Roughness = orm.g; Metallic = orm.b;\n"
			"float3 c = lerp(d, painted, saturate(a * m));\n"
			// Age (4.0): every one has stood outside for its own number of years. Splash dirt at the foot, run
			// marks, sun-faded paint and, on metal and painted parts, rust that blooms and weeps down. Plants
			// (green, unpainted) are left alone. Amounts are estimates, by eye.
			"struct FN { float H(float3 p) { p = frac(p * 0.1031); p += dot(p, p.zyx + 31.32); return frac((p.x + p.y) * p.z); }\n"
			"float V(float3 p) { float3 i = floor(p), f = frac(p); f = f * f * (3.0 - 2.0 * f);\n"
			"return lerp(lerp(lerp(H(i), H(i + float3(1,0,0)), f.x), lerp(H(i + float3(0,1,0)), H(i + float3(1,1,0)), f.x), f.y),\n"
			"lerp(lerp(H(i + float3(0,0,1)), H(i + float3(1,0,1)), f.x), lerp(H(i + float3(0,1,1)), H(i + float3(1,1,1)), f.x), f.y), f.z); } };\n"
			"FN n; float3 q = P + Rnd * 517.0;\n"
			"float plant = Mode < 0.5 ? saturate((d.g - max(d.r, d.b)) * 40.0) : 0.0;\n"
			"float age = (0.25 + 0.75 * Rnd) * (1.0 - plant);\n"
			"float big = n.V(q / 23.0) * 0.6 + n.V(q / 6.0) * 0.4;\n"
			"float run = n.V(float3(q.xy / 2.2, q.z / 38.0));\n"
			"float foot = saturate((32.0 - P.z) / 32.0) * FootDirt;\n"
			"float dirt = saturate(foot * foot * 0.8 * (0.4 + big) + 0.28 * saturate(run * 2.2 - 0.9)) * age;\n"
			"float lc = dot(c, float3(0.2126, 0.7152, 0.0722));\n"
			"c = lerp(c, lc * float3(1.06, 1.02, 0.95) * 1.1 + 0.012, 0.28 * age * big);\n"
			"c = lerp(c, float3(0.115, 0.098, 0.075), dirt * 0.6);\n"
			"float iron = saturate(max(Metallic * 1.5, saturate(a * m) * 0.8));\n"
			"float spot = saturate((n.V(q / 4.5) * 0.65 + n.V(q / 1.3) * 0.35 - 0.74 + 0.16 * age + 0.08 * foot) * 9.0);\n"
			"float weep = saturate((n.V(float3(q.xy / 1.6, q.z / 30.0)) - 0.78 + 0.12 * age) * 5.0) * 0.5;\n"
			"float rust = saturate(max(spot, weep)) * iron * age;\n"
			"c = lerp(c, lerp(float3(0.10, 0.038, 0.016), float3(0.23, 0.10, 0.038), n.V(q / 0.8)), rust * 0.85);\n"
			"Roughness = lerp(saturate(Roughness + 0.12 * age * big), 0.92, saturate(rust + dirt * 0.6));\n"
			"Metallic *= 1.0 - rust;\n"
			"return clamp(c, 0.0, 0.92);\n");
		auto In = [Surface](const TCHAR* InName, UMaterialExpression* From, int32 OutputIndex = 0)
		{
			FCustomInput& Input = Surface->Inputs.AddDefaulted_GetRef();
			Input.InputName = InName;
			if (From) Input.Input.Connect(OutputIndex, From);
		};
		auto Out = [Surface](const TCHAR* OutName)
		{
			FCustomOutput& O = Surface->AdditionalOutputs.AddDefaulted_GetRef();
			O.OutputName = OutName;
			O.OutputType = CMOT_Float1;
		};
		Surface->Inputs.Reset();
		In(TEXT("Base"), BaseTex);
		In(TEXT("BaseL"), BaseLinear);
		In(TEXT("BaseSrc"), Scalar(TEXT("BaseSource"), 0.f, 1150));
		In(TEXT("OrmC"), OrmColour);
		In(TEXT("OrmM"), OrmMasks ? static_cast<UMaterialExpression*>(OrmMasks) : static_cast<UMaterialExpression*>(OrmColour));
		In(TEXT("OrmL"), OrmLinear);
		In(TEXT("Factor"), Factor);
		In(TEXT("Src"), Scalar(TEXT("OrmSource"), 0.f, 1200));
		In(TEXT("Mode"), Scalar(TEXT("Mode"), 0.f, 1300));
		In(TEXT("NativeLum"), Scalar(TEXT("NativeLum"), 0.2f, 1400));
		In(TEXT("Rough"), Scalar(TEXT("Rough"), 0.6f, 1500));
		In(TEXT("Metal"), Scalar(TEXT("Metal"), 0.f, 1600));
		In(TEXT("T1"), CustomData(Material, true, 0, 1700));
		In(TEXT("A1"), CustomData(Material, false, 3, 1800));
		In(TEXT("T2"), CustomData(Material, true, 4, 1900));
		In(TEXT("A2"), CustomData(Material, false, 7, 2000));
		In(TEXT("P"), AddExpr<UMaterialExpressionLocalPosition>(Material, -900, 2100)); // cm from the prop's own foot
		UMaterialExpression* Random = NewObject<UMaterialExpression>(Material, FindObject<UClass>(nullptr, TEXT("/Script/Engine.MaterialExpressionPerInstanceRandom")));
		Random->MaterialExpressionEditorX = -900;
		Random->MaterialExpressionEditorY = 2200;
		Material->GetExpressionCollection().AddExpression(Random);
		In(TEXT("Rnd"), Random);
		In(TEXT("FootDirt"), Scalar(TEXT("FootDirt"), 1.f, 2300)); // 0: a part that does not stand on the ground (a mast arm)
		Out(TEXT("Roughness"));
		Out(TEXT("Metallic"));
		Out(TEXT("AO"));
		UMaterialEditorOnlyData* Data = Material->GetEditorOnlyData();
		Data->BaseColor.Connect(0, Surface);
		Data->Roughness.Connect(1, Surface);
		Data->Metallic.Connect(2, Surface);
		Data->AmbientOcclusion.Connect(3, Surface);
		Data->Normal.Connect(0, NormalTex);
		Material->bUsedWithInstancedStaticMeshes = true;
		Material->bUsedWithNanite = true;
		Material->bUsedWithStaticLighting = false;
		Material->PreEditChange(nullptr);
		OsdsShaderSafety::PatchForRayTracing(Material);
		Material->PostEditChange();
		return Material;
#else
		return nullptr;
#endif
	}

	void PackTint(const FLinearColor& Tint1, float Amount1, const FLinearColor& Tint2, float Amount2, float Out[NumCustomFloats])
	{
		Out[0] = Tint1.R; Out[1] = Tint1.G; Out[2] = Tint1.B; Out[3] = Amount1;
		Out[4] = Tint2.R; Out[5] = Tint2.G; Out[6] = Tint2.B; Out[7] = Amount2;
	}

	UStaticMesh* LoadModelMesh(const FString& Path)
	{
		check(IsInGameThread());
		if (FGlbModel* Known = GlbModels.Find(Path)) return Known->Mesh.Get();
		FGlbModel& Model = GlbModels.Add(Path);
		FOsdsGltfModel Gltf;
		FString Error;
		if (!OsdsGltf::Load(ResolveDataPath(Path), Gltf, Error))
		{
			Model.Problem = Error;
			UE_LOG(LogOsdsStreetProps, Warning, TEXT("Street prop model %s: %s"), *Path, *Error);
			return nullptr;
		}
		// glTF (right-handed, +Y up, metres; Blender's +X stays +X, its +Y is glTF -Z) to Unreal
		// (left-handed, Z up, cm): (x, y, z) -> (x, z, y) * 100, which mirrors, so the winding turns.
		TArray<FOsdsRigSection> Sections;
		Sections.SetNum(FMath::Max(1, Gltf.Materials.Num()));
		for (const FOsdsGltfPrimitive& P : Gltf.Primitives)
		{
			const int32 S = Gltf.Materials.IsValidIndex(P.MaterialIndex) ? P.MaterialIndex : 0;
			FOsdsRigSection& Out = Sections[S];
			Out.MaterialIndex = S;
			const uint32 Base = Out.Positions.Num();
			for (int32 v = 0; v < P.Positions.Num(); ++v)
			{
				const FVector G = P.NodeToRoot.TransformPosition(FVector(P.Positions[v]));
				Out.Positions.Add(FVector3f(G.X, G.Z, G.Y) * 100.f);
				const FVector N = P.Normals.IsValidIndex(v) ? FVector(P.NodeToRoot.TransformVector(FVector(P.Normals[v])).GetSafeNormal()) : FVector::UpVector;
				Out.Normals.Add(FVector3f(N.X, N.Z, N.Y));
				Out.UV0.Add(P.UV0.IsValidIndex(v) ? P.UV0[v] : FVector2f::ZeroVector);
			}
			for (int32 i = 0; i + 2 < P.Indices.Num(); i += 3)
			{
				Out.Indices.Add(Base + P.Indices[i]);
				Out.Indices.Add(Base + P.Indices[i + 2]);
				Out.Indices.Add(Base + P.Indices[i + 1]);
			}
		}
		TArray<const FOsdsRigSection*> Used;
		for (const FOsdsRigSection& S : Sections) Used.Add(&S);
		UStaticMesh* Mesh = OsdsCarAssets::BuildStaticMesh(FPaths::GetBaseFilename(Path), Used, false);
		if (!Mesh)
		{
			Model.Problem = TEXT("the mesh did not build");
			return nullptr;
		}
		Model.Mesh.Reset(Mesh);
		for (int32 s = 0; s < Sections.Num(); ++s)
		{
			FGlbSlot Slot;
			if (Gltf.Materials.IsValidIndex(s))
			{
				const FOsdsGltfMaterial& M = Gltf.Materials[s];
				Slot.Colour = M.BaseColorFactor;
				Slot.Rough = M.RoughnessFactor;
				Slot.Metal = M.MetallicFactor;
				auto File = [&Gltf](int32 Image) { return Gltf.ImageFiles.IsValidIndex(Image) ? Gltf.ImageFiles[Image] : FString(); };
				Slot.BaseFile = File(M.BaseColorImage);
				Slot.NormalFile = File(M.NormalImage);
				Slot.OrmFile = File(M.MetallicRoughnessImage);
				// The material's name says which per-place colour paints it: tint1_* (a mailbox's box
				// and door), tint2_* (its post), anything else keeps its own colour (the red flag).
				const FString N = M.Name.ToLower();
				Slot.Tint = N.StartsWith(TEXT("tint1")) ? ETint::Slot1 : N.StartsWith(TEXT("tint2")) ? ETint::Slot2 : ETint::None;
			}
			Model.Slots.Add(Slot);
		}
		return Mesh;
	}

	void Warm()
	{
		check(IsInGameThread());
		if (bWarm.load(std::memory_order_acquire)) return;
		// -OsdsFurnitureModels=0: the code-built boxes from the first tile on (the before/after captures).
		int32 FromCommandLine = 1;
		if (FParse::Value(FCommandLine::Get(), TEXT("OsdsFurnitureModels="), FromCommandLine))
		{
			CVarModels->Set(FromCommandLine, ECVF_SetByCommandline);
		}
		const TArray<FOsdsCarlaEntry>& All = OsdsCarlaCatalog::Entries();
		int32 Usable = 0, Furniture = 0;
		for (int32 i = 0; i < All.Num(); ++i)
		{
			const FOsdsCarlaEntry& E = All[i];
			if (!E.bFurniture) continue;
			++Furniture;
			FModel& Model = Models.Add(i);
			UStaticMesh* Mesh = OsdsCarlaCatalog::Mesh(i);
			if (!Mesh)
			{
				const FGlbModel* Glb = GlbModels.Find(E.Path);
				Model.Problem = Glb && !Glb->Problem.IsEmpty() ? Glb->Problem : TEXT("the mesh does not load");
			}
			else if (const FGlbModel* Glb = GlbModels.Find(E.Path))
			{
				for (const FGlbSlot& S : Glb->Slots)
				{
					UMaterialInstanceDynamic* M = MaterialForGlbSlot(S);
					if (!M) { Model.Problem = TEXT("the prop material M_OsdsStreetProp is missing"); break; }
					Model.Slots.Emplace(M);
				}
			}
			else
			{
				for (const FStaticMaterial& Slot : Mesh->GetStaticMaterials())
				{
					UMaterialInstanceDynamic* M = MaterialForCarlaSlot(Slot.MaterialInterface, E, Model.Problem);
					if (!M) break;
					Model.Slots.Emplace(M);
				}
			}
			if (Model.Problem.IsEmpty())
			{
				if (E.bCollide) EnsureCollision(Mesh);
				// A CARLA model's pivot may not be at its foot: stand it on the ground, 2 cm sunk so no
				// gap shows on a sloped walk. A model of ours has its origin where the code says.
				if (!GlbModels.Contains(E.Path)) Model.BaseOffsetCm = -Mesh->GetBoundingBox().Min.Z * E.ScaleXYZ.Z - 2.0;
				UsableByKind.FindOrAdd(E.Kind).Add(i);
				++Usable;
			}
			else
			{
				Model.Slots.Reset();
				UE_LOG(LogOsdsStreetProps, Display, TEXT("Street prop %s (%s): code-built instead (%s)"), *E.Key, *E.Kind, *Model.Problem);
			}
		}
		UE_LOG(LogOsdsStreetProps, Display, TEXT("Street prop models: %d of %d usable"), Usable, Furniture);
		// Other models whose CARLA material cannot draw as instances: a few map sets, loaded before the drive.
		for (const FOsdsCarlaEntry& E : All)
		{
			if (!E.bFurniture && !E.Textures.IsEmpty()) OwnMaterial(E.Textures, E.Rough, E.Metal);
		}
		bWarm.store(true, std::memory_order_release);
	}

	void ResetForTests()
	{
		check(IsInGameThread());
		bWarm.store(false, std::memory_order_release);
		UsableByKind.Reset();
		Models.Reset();
	}

	int32 EntryFor(const FString& Kind, uint32 Hash)
	{
		if (CVarModels.GetValueOnAnyThread() == 0 || !bWarm.load(std::memory_order_acquire)) return INDEX_NONE;
		const TArray<int32>* Pool = UsableByKind.Find(Kind);
		return Pool && !Pool->IsEmpty() ? (*Pool)[Hash % Pool->Num()] : INDEX_NONE;
	}

	double BaseOffsetCm(int32 Entry)
	{
		const FModel* M = Models.Find(Entry);
		return M ? M->BaseOffsetCm : 0.0;
	}

	FString Problem(int32 Entry)
	{
		const FModel* M = Models.Find(Entry);
		return M ? M->Problem : FString(TEXT("not a furniture model, or not checked yet"));
	}

	UMaterialInterface* Material(int32 Entry, int32 Slot)
	{
		const FModel* M = Models.Find(Entry);
		return M && M->Slots.IsValidIndex(Slot) ? M->Slots[Slot].Get() : nullptr;
	}

	UMaterialInterface* OwnMaterial(const TArray<FString>& Textures, double Rough, double Metal, bool bOnGround)
	{
		check(IsInGameThread());
		if (Textures.IsEmpty()) return nullptr;
		const FString Key = FString::Printf(TEXT("%s|%.2f|%.2f|%d"), *FString::Join(Textures, TEXT("|")), Rough, Metal, bOnGround ? 1 : 0);
		if (const TStrongObjectPtr<UMaterialInterface>* Known = OwnMaterials.Find(Key)) return Known->Get();
		auto Load = [&Textures](int32 i) -> UTexture*
		{
			return Textures.IsValidIndex(i) && !Textures[i].IsEmpty() ? LoadObject<UTexture>(nullptr, *Textures[i], nullptr, LOAD_NoWarn | LOAD_Quiet) : nullptr;
		};
		FString Why;
		UMaterialInstanceDynamic* M = nullptr;
		if (UTexture* Base = Load(0)) M = MaterialForMaps(Base, Load(1), Load(2), Why);
		else Why = TEXT("its colour texture does not load");
		if (M)
		{
			M->SetScalarParameterValue(TEXT("Rough"), static_cast<float>(Rough));
			M->SetScalarParameterValue(TEXT("Metal"), static_cast<float>(Metal));
			M->SetScalarParameterValue(TEXT("FootDirt"), bOnGround ? 1.f : 0.f);
		}
		else
		{
			UE_LOG(LogOsdsStreetProps, Warning, TEXT("Own material for %s: %s; the model keeps CARLA's and may draw grey"), *Textures[0], *Why);
		}
		OwnMaterials.Emplace(Key, TStrongObjectPtr<UMaterialInterface>(M));
		return M;
	}

	TArray<FString> TexturePaths()
	{
		return UsedTextures;
	}

	bool SaveAssets(FString& OutReport)
	{
#if WITH_EDITOR
		bool bOk = true;
		auto Save = [&](UPackage* Package, UObject* Asset)
		{
			Package->MarkPackageDirty();
			FSavePackageArgs Args;
			Args.TopLevelFlags = RF_Public | RF_Standalone;
			const FString File = FPackageName::LongPackageNameToFilename(Package->GetName(), FPackageName::GetAssetPackageExtension());
			const bool bSaved = UPackage::SavePackage(Package, Asset, *File, Args);
			OutReport += FString::Printf(TEXT("%s %s\n"), bSaved ? TEXT("saved") : TEXT("FAILED"), *File);
			bOk &= bSaved;
		};
		{
			UPackage* Package = CreatePackage(LinearWhitePackage);
			Save(Package, MakeLinearWhite(Package, TEXT("T_OsdsPropLinearWhite"), RF_Public | RF_Standalone));
		}
		{
			const FString PackageName = FPackageName::ObjectPathToPackageName(MaterialPath());
			UPackage* Package = CreatePackage(*PackageName);
			Package->FullyLoad();
			Save(Package, BuildMaterial(Package, *FPackageName::GetLongPackageAssetName(PackageName), RF_Public | RF_Standalone));
		}
		// The furniture models' maps, capped (the fetched copy in Content/Carla, never the CARLA checkout itself).
		TSet<UTexture*> Capped;
		const TArray<FOsdsCarlaEntry>& All = OsdsCarlaCatalog::Entries();
		for (int32 i = 0; i < All.Num(); ++i)
		{
			if (!All[i].bFurniture || All[i].Path.EndsWith(TEXT(".glb"))) continue;
			UStaticMesh* Mesh = OsdsCarlaCatalog::Mesh(i);
			if (!Mesh) continue;
			for (const FStaticMaterial& Slot : Mesh->GetStaticMaterials())
			{
				if (!Slot.MaterialInterface) continue;
				TArray<UTexture*> Textures;
				TexturesOf(Slot.MaterialInterface, Textures);
				for (UTexture* T : Textures)
				{
					if (RoleOf(T) == ERole::None || Capped.Contains(T)) continue;
					Capped.Add(T);
					const int32 Px = FMath::Max(T->Source.GetSizeX(), T->Source.GetSizeY());
					if (Px <= MaxTexturePx || (T->MaxTextureSize > 0 && T->MaxTextureSize <= MaxTexturePx)) continue;
					T->Modify();
					T->MaxTextureSize = MaxTexturePx;
					T->PostEditChange();
					Save(T->GetPackage(), T);
				}
			}
		}
		OutReport += FString::Printf(TEXT("street prop textures checked: %d\n"), Capped.Num());
		return bOk;
#else
		return false;
#endif
	}
}
