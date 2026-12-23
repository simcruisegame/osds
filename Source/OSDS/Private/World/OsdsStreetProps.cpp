// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsStreetProps.h"

#include "World/OsdsCarlaCatalog.h"
#include "Presentation/OsdsCarAssets.h"
#include "Presentation/OsdsCarMaterialLibrary.h"
#include "Presentation/OsdsCarModelRig.h"
#include "Presentation/OsdsCarTextures.h"
#include "Presentation/OsdsGltfModel.h"
#include "Rendering/OsdsShaderSafety.h"
#include "OsdsBendShader.h"
#include "World/OsdsHitch.h"
#include "World/OsdsLife.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsWorldResources.h"

#include "Async/Async.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture.h"
#include "Engine/Texture2D.h"
#include "HAL/IConsoleManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "MeshDescription.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "PhysicsEngine/BodySetup.h"
#include "StaticMeshResources.h"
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
#include "Materials/MaterialExpressionTime.h"
#include "Materials/MaterialExpressionTransform.h"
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

	/** What a worker reads of a late entry. */
	struct FLateFiles
	{
		TArray<TUniquePtr<FMeshDescription>> Lods;
		int32 NearTriangles = 0;
		FGlbSlot Slot;
		FString Problem;
		std::atomic<bool> bDone{ false };
	};
	struct FLate
	{
		TSharedPtr<FLateFiles, ESPMode::ThreadSafe> Files;
		TStrongObjectPtr<UStaticMesh> Mesh;
		OsdsStreetProps::ELoad State = OsdsStreetProps::ELoad::Waiting;
	};
	/** Game thread only: the workers read Models and UsableByKind, which stay as Warm made them (but for a late entry's Slots). */
	TMap<int32, FLate> Lates;
	uint64 LateBuiltFrame = 0;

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

	TStrongObjectPtr<UMaterialInterface> AnimalMaterial;
	bool bAnimalAsked = false;
	/** The animals' own; null in a build whose content is older. */
	UMaterialInterface* LoadAnimalBase()
	{
		if (!bAnimalAsked)
		{
			bAnimalAsked = true;
#if WITH_EDITOR
			AnimalMaterial.Reset(OsdsStreetProps::BuildMaterial(GetTransientPackage(), TEXT("M_OsdsAnimalBuild"), RF_Transient, true));
#else
			AnimalMaterial.Reset(LoadObject<UMaterialInterface>(nullptr, *OsdsStreetProps::MaterialPath(true), nullptr, LOAD_NoWarn | LOAD_Quiet));
			if (!AnimalMaterial.IsValid()) UE_LOG(LogOsdsStreetProps, Warning, TEXT("No material for animals (run the OsdsBuildWorldMaterials commandlet): they stand still"));
#endif
		}
		return AnimalMaterial.Get();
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

	/** bPacked: with the pictures OsdsCarTextures has ready; else the files are read here. */
	UMaterialInstanceDynamic* MaterialForGlbSlot(const FGlbSlot& S, bool bPacked = false, UMaterialInterface* Own = nullptr)
	{
		using EKind = OsdsCarTextures::EKind;
		auto Picture = [bPacked](const FString& File, EKind Kind) -> UTexture2D*
		{
			if (File.IsEmpty()) return nullptr;
			return bPacked ? OsdsCarTextures::Find(File, Kind) : OsdsCarMaterials::LoadTexture(File, Kind == EKind::Colour, Kind == EKind::Normal);
		};
		UMaterialInterface* Parent = Own ? Own : LoadBase();
		if (!Parent) return nullptr;
		UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(Parent, GetTransientPackage());
		M->SetVectorParameterValue(TEXT("Factor"), S.Colour);
		if (UTexture2D* Base = Picture(S.BaseFile, EKind::Colour)) M->SetTextureParameterValue(TEXT("BaseTex"), Base);
		if (UTexture2D* Normal = Picture(S.NormalFile, EKind::Normal)) M->SetTextureParameterValue(TEXT("NormalTex"), Normal);
		UTexture2D* Orm = Picture(S.OrmFile, EKind::Mask);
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

	/** Reads a late entry's meshes and names its pictures. Any thread. Files: the model, then its coarser meshes. */
	void ReadLate(const TArray<FString>& Files, FLateFiles& Out)
	{
		TArray<FOsdsMeshData> Lods;
		for (int32 L = 0; L < Files.Num(); ++L)
		{
			FOsdsGltfModel Gltf;
			FString Error;
			if (!OsdsGltf::Load(Files[L], Gltf, Error))
			{
				if (L > 0) break; // without that coarser mesh
				Out.Problem = Error;
				return;
			}
			FOsdsMeshData Mesh;
			for (const FOsdsGltfPrimitive& P : Gltf.Primitives)
			{
				// The same turn as LoadModelMesh: glTF (x, y, z) in metres is (x, z, y) * 100 here.
				const int32 Base = Mesh.Positions.Num();
				for (int32 v = 0; v < P.Positions.Num(); ++v)
				{
					const FVector G = P.NodeToRoot.TransformPosition(FVector(P.Positions[v]));
					const FVector N = P.Normals.IsValidIndex(v) ? FVector(P.NodeToRoot.TransformVector(FVector(P.Normals[v])).GetSafeNormal()) : FVector::UpVector;
					const FVector2D UV = P.UV0.IsValidIndex(v) ? FVector2D(P.UV0[v]) : FVector2D::ZeroVector;
					Mesh.Add(FVector(G.X, G.Z, G.Y) * 100.0, FVector(N.X, N.Z, N.Y), FLinearColor::White, UV, FVector2D::ZeroVector);
				}
				for (int32 i = 0; i + 2 < P.Indices.Num(); i += 3)
				{
					Mesh.Indices.Add(Base + static_cast<int32>(P.Indices[i]));
					Mesh.Indices.Add(Base + static_cast<int32>(P.Indices[i + 2]));
					Mesh.Indices.Add(Base + static_cast<int32>(P.Indices[i + 1]));
				}
			}
			if (Mesh.IsEmpty())
			{
				if (L > 0) break;
				Out.Problem = TEXT("no triangles in it");
				return;
			}
			Lods.Add(MoveTemp(Mesh));
			if (L == 0 && Gltf.Materials.Num() > 0)
			{
				const FOsdsGltfMaterial& M = Gltf.Materials[0];
				auto File = [&Gltf](int32 Image) { return Gltf.ImageFiles.IsValidIndex(Image) ? Gltf.ImageFiles[Image] : FString(); };
				Out.Slot.Colour = M.BaseColorFactor;
				Out.Slot.Rough = M.RoughnessFactor;
				Out.Slot.Metal = M.MetallicFactor;
				Out.Slot.BaseFile = File(M.BaseColorImage);
				Out.Slot.NormalFile = File(M.NormalImage);
				Out.Slot.OrmFile = File(M.MetallicRoughnessImage);
			}
		}
		Out.NearTriangles = Lods[0].NumTriangles();
		OsdsWorldMaterials::DescribeLods(Lods, Out.Lods);
	}

	/** A late entry's mesh with its levels and what a car hits. */
	UStaticMesh* BuildLate(const FOsdsCarlaEntry& E, const TArray<TUniquePtr<FMeshDescription>>& Lods)
	{
		UStaticMesh* Mesh = OsdsWorldMaterials::BuildRuntimeLods(FName(*FString::Printf(TEXT("SM_Osds_%s"), *E.Key)), Lods);
		if (!Mesh) return nullptr;
		if (FStaticMeshRenderData* Data = Mesh->GetRenderData())
		{
			// A mesh's screen size at a distance, 90 degrees across at 16:9: 1.78 r / d (as the venue's meshes).
			const double RadiusM = Mesh->GetBounds().SphereRadius / 100.0;
			Data->ScreenSize[0].Default = 4.f;
			for (int32 L = 1; L < Lods.Num(); ++L) Data->ScreenSize[L].Default = static_cast<float>(1.78 * RadiusM / E.Lods[L - 1].Value);
		}
		if (!Mesh->GetBodySetup()) Mesh->CreateBodySetup();
		if (UBodySetup* Body = Mesh->GetBodySetup())
		{
			Body->CollisionTraceFlag = CTF_UseSimpleAsComplex;
			if (E.bCollide)
			{
				for (const TPair<FVector, FVector>& B : E.BoxesCm)
				{
					FKBoxElem Elem(static_cast<float>(B.Value.X), static_cast<float>(B.Value.Y), static_cast<float>(B.Value.Z));
					Elem.Center = B.Key;
					Body->AggGeom.BoxElems.Add(Elem);
				}
				EnsureCollision(Mesh);
				Body->CreatePhysicsMeshes();
			}
		}
		return Mesh;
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
	FString MaterialPath(bool bAnimal)
	{
		return bAnimal ? TEXT("/Game/World/Materials/M_OsdsAnimal.M_OsdsAnimal") : TEXT("/Game/World/Materials/M_OsdsStreetProp.M_OsdsStreetProp");
	}

	bool CanBend()
	{
		return LoadAnimalBase() != nullptr;
	}

	UMaterial* BuildMaterial(UObject* Outer, FName Name, EObjectFlags Flags, bool bAnimal)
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
		UMaterialExpressionLocalPosition* Local = AddExpr<UMaterialExpressionLocalPosition>(Material, -900, 2100); // cm from the prop's own foot
		if (bAnimal) Local->IncludedOffsets = EPositionIncludedOffsets::ExcludeOffsets; // its coat goes with its legs
		In(TEXT("P"), Local);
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
		if (bAnimal)
		{
			auto Shape = [Material](const TCHAR* Param, const FLinearColor& Default, int32 Y)
			{
				UMaterialExpressionVectorParameter* P = AddExpr<UMaterialExpressionVectorParameter>(Material, -900, Y);
				P->ParameterName = Param;
				P->DefaultValue = Default;
				P->UpdateParameterGuid(true, false);
				return P;
			};
			auto Give = [](UMaterialExpressionCustom* To, const TCHAR* InName, UMaterialExpression* From, int32 Output = 0)
			{
				FCustomInput& Input = To->Inputs.AddDefaulted_GetRef();
				Input.InputName = InName;
				if (From) Input.Input.Connect(Output, From);
			};
			UMaterialExpressionCustom* Bend = AddExpr<UMaterialExpressionCustom>(Material, -300, 2600);
			Bend->OutputType = CMOT_Float3;
			Bend->Description = TEXT("OSDS animal's legs and head");
			Bend->Code = TEXT(OSDS_BEND_HLSL
				"return Bd.At(LP, float4(Legs, HindX), float4(Swing, NeckX), Neck.xy, 6.2831853 * frac(T * Rate + Start), Stride, MoveYaw, HeadYaw) - LP;\n");
			Bend->Inputs.Reset();
			UMaterialExpressionVectorParameter* Legs = Shape(TEXT("Legs"), FLinearColor(80.f, 45.f, 20.f, -98.f), 2600);
			UMaterialExpressionVectorParameter* Swing = Shape(TEXT("Swing"), FLinearColor(34.f, 0.40f, 7.f, 48.f), 2700);
			UMaterialExpressionVectorParameter* Neck = Shape(TEXT("Neck"), FLinearColor(0.f, 32.f, 0.f, 0.f), 2800);
			Give(Bend, TEXT("LP"), AddExpr<UMaterialExpressionLocalPosition>(Material, -900, 2900));
			Give(Bend, TEXT("Legs"), Legs);     // rgb
			Give(Bend, TEXT("HindX"), Legs, 4); // alpha
			Give(Bend, TEXT("Swing"), Swing);
			Give(Bend, TEXT("NeckX"), Swing, 4);
			Give(Bend, TEXT("Neck"), Neck);
			Give(Bend, TEXT("T"), AddExpr<UMaterialExpressionTime>(Material, -900, 3000));
			const TCHAR* const Names[] = { TEXT("Start"), TEXT("Rate"), TEXT("Stride"), TEXT("HeadYaw"), TEXT("MoveYaw") };
			for (int32 k = 0; k < 5; ++k) Give(Bend, Names[k], CustomData(Material, false, NumCustomFloats + k, 3100 + 80 * k));
			UMaterialExpressionTransform* World = AddExpr<UMaterialExpressionTransform>(Material, 0, 2600);
			World->TransformSourceType = TRANSFORMSOURCE_Local;
			World->TransformType = TRANSFORM_World;
			World->Input.Connect(0, Bend);
			Data->WorldPositionOffset.Connect(0, World);
			Material->MaxWorldPositionOffsetDisplacement = 60.f; // a cow's muzzle turned 46 degrees goes 45 cm

			// The fade of the last resort (the people's dither).
			UMaterialExpressionCustom* Mask = AddExpr<UMaterialExpressionCustom>(Material, -300, 3600);
			Mask->OutputType = CMOT_Float1;
			Mask->Description = TEXT("OSDS animal shows");
			Mask->Code = TEXT("float2 sp = Parameters.SvPosition.xy + float2(View.StateFrameIndexMod8 * 7.0, View.StateFrameIndexMod8 * 3.0);\n"
				"return frac(52.9829189 * frac(dot(sp, float2(0.06711056, 0.00583715)))) < Show ? 1.0 : 0.0;\n");
			Mask->Inputs.Reset();
			Give(Mask, TEXT("Show"), CustomData(Material, false, NumCustomFloats + 5, 3600));
			Material->BlendMode = BLEND_Masked;
			Material->OpacityMaskClipValue = 0.5f;
			Data->OpacityMask.Connect(0, Mask);
		}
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
			if (E.bLate)
			{
				// Only named here: its files are read when a tile first needs it (Want). The catalogue has checked that the model is there.
				if (LoadBase())
				{
					UsableByKind.FindOrAdd(E.Kind).Add(i);
					++Usable;
				}
				else Model.Problem = TEXT("the prop material M_OsdsStreetProp is missing");
				continue;
			}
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
		Lates.Reset();
	}

	int32 EntryFor(const FString& Kind, uint32 Hash)
	{
		if (CVarModels.GetValueOnAnyThread() == 0 || !bWarm.load(std::memory_order_acquire)) return INDEX_NONE;
		const TArray<int32>* Pool = UsableByKind.Find(Kind);
		if (!Pool || Pool->IsEmpty()) return INDEX_NONE;
		const int32 Entry = (*Pool)[Hash % Pool->Num()];
		// The late kinds are kinds of their own: with the switch off, the whole kind is not there.
		return OsdsCarlaCatalog::Entries()[Entry].bLate && !OsdsCarlaCatalog::WorldPropsOn() ? INDEX_NONE : Entry;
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

	ELoad Want(int32 Entry, bool bNow)
	{
		check(IsInGameThread());
		const TArray<FOsdsCarlaEntry>& All = OsdsCarlaCatalog::Entries();
		FModel* Model = Models.Find(Entry);
		if (!Model || !Model->Problem.IsEmpty() || !All.IsValidIndex(Entry) || !All[Entry].bLate) return ELoad::Failed;
		const FOsdsCarlaEntry& E = All[Entry];
		FLate& Late = Lates.FindOrAdd(Entry);
		if (Late.State != ELoad::Waiting) return Late.State;
		if (!Late.Files.IsValid() || (bNow && !Late.Files->bDone.load(std::memory_order_acquire)))
		{
			Late.Files = MakeShared<FLateFiles, ESPMode::ThreadSafe>();
			TArray<FString> Files = { ResolveDataPath(E.Path) };
			for (const TPair<FString, double>& L : E.Lods) Files.Add(ResolveDataPath(L.Key));
			if (bNow)
			{
				ReadLate(Files, *Late.Files);
				Late.Files->bDone.store(true, std::memory_order_release);
			}
			else
			{
				Async(EAsyncExecution::ThreadPool, [Files = MoveTemp(Files), Into = Late.Files]()
				{
					ReadLate(Files, *Into);
					Into->bDone.store(true, std::memory_order_release);
				});
				return ELoad::Waiting;
			}
		}
		if (!Late.Files->bDone.load(std::memory_order_acquire)) return ELoad::Waiting;
		auto Fail = [&Late, &E](const FString& Why)
		{
			UE_LOG(LogOsdsStreetProps, Warning, TEXT("Prop %s is not drawn: %s"), *E.Key, *Why);
			Late.Files.Reset();
			Late.State = ELoad::Failed;
			return Late.State;
		};
		if (!Late.Files->Problem.IsEmpty()) return Fail(FString(Late.Files->Problem));
		const FGlbSlot& Slot = Late.Files->Slot;
		const bool bPacked = !bNow && OsdsCarTextures::IsOn();
		if (bPacked)
		{
			TArray<OsdsCarTextures::FWanted> Pictures;
			if (!Slot.BaseFile.IsEmpty()) Pictures.Add({ Slot.BaseFile, OsdsCarTextures::EKind::Colour, 0.0 });
			if (!Slot.NormalFile.IsEmpty()) Pictures.Add({ Slot.NormalFile, OsdsCarTextures::EKind::Normal, 0.0 });
			if (!Slot.OrmFile.IsEmpty()) Pictures.Add({ Slot.OrmFile, OsdsCarTextures::EKind::Mask, 0.0 });
			const OsdsCarTextures::EState Seen = OsdsCarTextures::Want(TEXT("prop:") + E.Key, Pictures, true);
			if (Seen == OsdsCarTextures::EState::Waiting) return ELoad::Waiting;
			if (Seen == OsdsCarTextures::EState::Failed) return Fail(TEXT("its pictures cannot be read"));
		}
		if (!bNow)
		{
			if (LateBuiltFrame == GFrameCounter) return ELoad::Waiting; // one a frame
			LateBuiltFrame = GFrameCounter;
		}
		OSDS_HITCH_SCOPE("prop model");
		const double Start = FPlatformTime::Seconds();
		UStaticMesh* Mesh = BuildLate(E, Late.Files->Lods);
		if (!Mesh) return Fail(TEXT("the mesh did not build"));
		const bool bAnimal = OsdsLife::IsAnimal(E.Kind);
		UMaterialInstanceDynamic* M = MaterialForGlbSlot(Slot, bPacked, bAnimal ? LoadAnimalBase() : nullptr);
		if (!M) return Fail(TEXT("no prop material"));
		if (bAnimal)
		{
			// Where its legs and neck are, for OsdsBendShader.h (cm).
			const OsdsBeings::FShape S = OsdsBeings::Shape(OsdsLife::KindOf(E.Kind), Mesh->GetBoundingBox().Max.Z * 0.01);
			M->SetVectorParameterValue(TEXT("Legs"), FLinearColor(S.HipZ * 100.0, S.FootZ * 100.0, S.ForeX * 100.0, S.HindX * 100.0));
			M->SetVectorParameterValue(TEXT("Swing"), FLinearColor(S.ReachX * 100.0, S.Swing, S.LiftM * 100.0, S.NeckX * 100.0));
			M->SetVectorParameterValue(TEXT("Neck"), FLinearColor(S.NeckZ * 100.0, S.NeckSoftM * 100.0, 0.f, 0.f));
		}
		Late.Mesh.Reset(Mesh);
		Model->Slots.Reset();
		Model->Slots.Emplace(M);
		UE_LOG(LogOsdsStreetProps, Display, TEXT("Prop %s: %d levels, %d triangles near, %.1f ms on the game thread"), *E.Key, Late.Files->Lods.Num(),
			Late.Files->NearTriangles, (FPlatformTime::Seconds() - Start) * 1000.0);
		Late.Files.Reset();
		Late.State = ELoad::Ready;
		return Late.State;
	}

	UStaticMesh* LateMesh(int32 Entry)
	{
		if (Want(Entry, true) != ELoad::Ready) return nullptr;
		return Lates.FindChecked(Entry).Mesh.Get();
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

	void GiveCollision(UStaticMesh* Mesh)
	{
		EnsureCollision(Mesh);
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
			for (const bool bAnimal : { false, true })
			{
				const FString PackageName = FPackageName::ObjectPathToPackageName(MaterialPath(bAnimal));
				UPackage* Package = CreatePackage(*PackageName);
				Package->FullyLoad();
				Save(Package, BuildMaterial(Package, *FPackageName::GetLongPackageAssetName(PackageName), RF_Public | RF_Standalone, bAnimal));
			}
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
