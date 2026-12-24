// Copyright OSDS contributors. All Rights Reserved.

#include "Presentation/OsdsCarAssets.h"
#include "World/OsdsTileBuilder.h"
#include "Async/Async.h"
#include "Async/ParallelFor.h"
#include "Audio/OsdsEngineVoice.h"

#include "Dom/JsonObject.h"
#include "Engine/StaticMesh.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "Materials/Material.h"
#include "MeshDescription.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "PhysicsEngine/BodySetup.h"
#include "Presentation/OsdsCarMaterialLibrary.h"
#include "Presentation/OsdsCarModelRig.h"
#include "Presentation/OsdsCarTextures.h"
#include "RenderUtils.h"
#include "Presentation/OsdsPresentationProfile.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshOperations.h"
#include "StaticMeshResources.h"
#include "UObject/Package.h"
#include "Vehicle/CarDefinition.h"
#include "Vehicle/CarDefinitionLoader.h"

#if WITH_EDITOR
#include "StaticMeshCompiler.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogOsdsCarAssets, Log, All);

const FLinearColor* FOsdsCarLivery::Find(const FString& Material) const
{
	int32 Split = INDEX_NONE;
	return Materials.Find(Material.FindChar(TEXT('#'), Split) ? Material.Left(Split) : Material);
}

namespace OsdsCarAssetsPrivate
{
	TMap<FString, TSharedPtr<FOsdsBuiltCar>> Cache;

	FName SlotName(int32 Section) { return FName(*FString::Printf(TEXT("Slot%02d"), Section)); }

	/**
	 * One mesh on its way from rig sections to the screen, in steps, so that only the steps that need the game
	 * thread run on it: Describe (any thread), CreateMesh (game thread), FillMesh (any thread, the long one in a
	 * cooked game), StartCompile (game thread; the editor's full build then runs on workers), FinishMesh (game thread).
	 */
	struct FMeshJob
	{
		enum class EStage : uint8 { Described, Filling, Compiling, Done };
		EStage Stage = EStage::Described;
		FString Name;
		FMeshDescription Description;
		int32 Slots = 0;
		bool bNanite = false;
		bool bFullPrecisionUVs = false;
		bool bTangents = false;
		TStrongObjectPtr<UStaticMesh> Mesh;
		/** Where the finished mesh goes (inside the job's own car). */
		TStrongObjectPtr<UStaticMesh>* Target = nullptr;
		/** FillMesh on a worker, when StepMesh started it. */
		TFuture<void> Filled;
#if !WITH_EDITOR
		TUniquePtr<FStaticMeshRenderData> RenderData;
#endif
	};

	void Describe(FMeshJob& Job, const FString& Name, const TArray<const FOsdsRigSection*>& Sections, bool bNanite, bool bFullPrecisionUVs)
	{
		Job.Name = Name;
		Job.Slots = Sections.Num();
		Job.bNanite = bNanite;
		Job.bFullPrecisionUVs = bFullPrecisionUVs;
		FMeshDescription& Description = Job.Description;
		FStaticMeshAttributes Attributes(Description);
		Attributes.Register();
		TVertexAttributesRef<FVector3f> Positions = Attributes.GetVertexPositions();
		TVertexInstanceAttributesRef<FVector3f> Normals = Attributes.GetVertexInstanceNormals();
		TVertexInstanceAttributesRef<FVector3f> Tangents = Attributes.GetVertexInstanceTangents();
		TVertexInstanceAttributesRef<float> Signs = Attributes.GetVertexInstanceBinormalSigns();
		TVertexInstanceAttributesRef<FVector2f> UVs = Attributes.GetVertexInstanceUVs();
		UVs.SetNumChannels(1);
		TPolygonGroupAttributesRef<FName> SlotNames = Attributes.GetPolygonGroupMaterialSlotNames();

		int32 VertexCount = 0, TriangleCount = 0;
		for (const FOsdsRigSection* Section : Sections)
		{
			VertexCount += Section->Positions.Num();
			TriangleCount += Section->NumTriangles();
			Job.bTangents |= Section->Tangents.Num() == Section->Positions.Num() && Section->Positions.Num() > 0;
		}
		Description.ReserveNewVertices(VertexCount);
		Description.ReserveNewVertexInstances(VertexCount);
		Description.ReserveNewTriangles(TriangleCount);
		Description.ReserveNewPolygonGroups(Sections.Num());

		TArray<FVertexInstanceID> Instances;
		for (int32 S = 0; S < Sections.Num(); ++S)
		{
			const FOsdsRigSection& Section = *Sections[S];
			const FPolygonGroupID Group = Description.CreatePolygonGroup();
			SlotNames[Group] = SlotName(S);
			Instances.SetNumUninitialized(Section.Positions.Num());
			const bool bTangents = Section.Tangents.Num() == Section.Positions.Num();
			for (int32 V = 0; V < Section.Positions.Num(); ++V)
			{
				const FVertexID Vertex = Description.CreateVertex();
				Positions[Vertex] = Section.Positions[V];
				const FVertexInstanceID Instance = Description.CreateVertexInstance(Vertex);
				Normals[Instance] = Section.Normals.IsValidIndex(V) ? Section.Normals[V] : FVector3f::UpVector;
				if (bTangents)
				{
					const FVector4f& T = Section.Tangents[V];
					Tangents[Instance] = FVector3f(T.X, T.Y, T.Z);
					Signs[Instance] = T.W >= 0.f ? 1.f : -1.f;
				}
				UVs.Set(Instance, 0, Section.UV0.IsValidIndex(V) ? Section.UV0[V] : FVector2f::ZeroVector);
				Instances[V] = Instance;
			}
			for (int32 I = 0; I + 2 < Section.Indices.Num(); I += 3)
			{
				const uint32 A = Section.Indices[I], B = Section.Indices[I + 1], C = Section.Indices[I + 2];
				if (A == B || B == C || A == C) continue;
				Description.CreateTriangle(Group, {Instances[A], Instances[B], Instances[C]});
			}
		}

#if !WITH_EDITOR
		FStaticMeshOperations::ComputeTriangleTangentsAndNormals(Description);
		FStaticMeshOperations::ComputeTangentsAndNormals(Description, EComputeNTBsFlags::Tangents | EComputeNTBsFlags::WeightedNTBs);
#endif
	}

	void CreateMesh(FMeshJob& Job)
	{
		check(IsInGameThread());
		// Unique: a rebuilt car (after ClearCache) must not replace meshes still drawn by older parts.
		const FName Name(*Job.Name);
		UStaticMesh* Mesh = NewObject<UStaticMesh>(GetTransientPackage(),
			StaticFindObjectFast(nullptr, GetTransientPackage(), Name) ? MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), Name) : Name, RF_Transient);
		Job.Mesh.Reset(Mesh);
		for (int32 S = 0; S < Job.Slots; ++S)
		{
			Mesh->GetStaticMaterials().Add_GetRef(FStaticMaterial(UMaterial::GetDefaultMaterial(MD_Surface), SlotName(S))).UVChannelData = FMeshUVChannelInfo(1.f);
		}
		Mesh->NeverStream = true;
		Mesh->bSupportRayTracing = true;
#if WITH_EDITOR
		// Full build: author normals kept, MikkTSpace tangents, Nanite for big parts.
		Mesh->SetNumSourceModels(1);
		FMeshBuildSettings& Build = Mesh->GetSourceModel(0).BuildSettings;
		Build.bRecomputeNormals = false;
		Build.bRecomputeTangents = !Job.bTangents;
		Build.bUseMikkTSpace = true;
		Build.bGenerateLightmapUVs = false;
		Build.bRemoveDegenerates = true;
		Build.bUseFullPrecisionUVs = Job.bFullPrecisionUVs;
		Build.bUseHighPrecisionTangentBasis = false;
		FMeshNaniteSettings Nanite = Mesh->GetNaniteSettings();
		Nanite.bEnabled = Job.bNanite;
		// Keep the car's fine curvature in the fallback mesh too (ray tracing, reflections).
		Nanite.FallbackPercentTriangles = 1.f;
		Mesh->SetNaniteSettings(Nanite);
		Mesh->CreateMeshDescription(0, MoveTemp(Job.Description));
#endif
		Job.Stage = FMeshJob::EStage::Filling;
	}

	void FillMesh(FMeshJob& Job)
	{
		// No UObject is made here, and nobody else touches the mesh until this is done.
#if WITH_EDITOR
		UStaticMesh::FCommitMeshDescriptionParams Params;
		Params.bMarkPackageDirty = false; // allowed off the game thread only so
		Params.bUseHashAsGuid = true;
		Job.Mesh->CommitMeshDescription(0, Params);
#else
		Job.RenderData = MakeUnique<FStaticMeshRenderData>();
		Job.RenderData->AllocateLODResources(1);
		Job.Mesh->BuildFromMeshDescription(Job.Description, Job.RenderData->LODResources[0]);
		Job.RenderData->Bounds = Job.Description.GetBounds();
		Job.RenderData->ScreenSize[0].Default = 1.f;
		// The editor's build made mesh cards; the fast build outside it did not (#164).
		OsdsTileBuilder::AddLumenCards(*Job.RenderData);
		Job.Description.Empty();
#endif
	}

	void StartCompile(FMeshJob& Job)
	{
		check(IsInGameThread());
#if WITH_EDITOR
		// The build runs on workers (Nanite, distance field; cached in the DDC); IsCompiling tells when it is done.
		Job.Mesh->Build(true);
#else
		Job.Mesh->SetRenderData(MoveTemp(Job.RenderData));
#if RHI_RAYTRACING
		if (IsRayTracingAllowed()) Job.Mesh->GetRenderData()->InitializeRayTracingRepresentationFromRenderingLODs();
#endif
		Job.Mesh->InitResources();
		Job.Mesh->CalculateExtendedBounds();
		Job.Mesh->CreateBodySetup();
		if (UBodySetup* Body = Job.Mesh->GetBodySetup()) Body->InvalidatePhysicsData();
#endif
		Job.Stage = FMeshJob::EStage::Compiling;
	}

	void FinishMesh(FMeshJob& Job)
	{
		check(IsInGameThread());
		Job.Stage = FMeshJob::EStage::Done;
#if WITH_EDITOR
		const FStaticMeshRenderData* Data = Job.Mesh->GetRenderData();
		if (!Data || Data->LODResources.Num() == 0)
		{
			UE_LOG(LogOsdsCarAssets, Error, TEXT("Mesh build failed for %s"), *Job.Name);
			Job.Mesh.Reset();
			return;
		}
		const FStaticMeshSectionArray& Built = Data->LODResources[0].Sections;
		for (int32 S = 0; S < Built.Num(); ++S)
		{
			FMeshSectionInfo Info;
			Info.MaterialIndex = Built[S].MaterialIndex;
			Info.bEnableCollision = Built[S].bEnableCollision;
			Info.bCastShadow = Built[S].bCastShadow;
			Job.Mesh->GetSectionInfoMap().Set(0, S, Info);
		}
#endif
		if (Job.Target) Job.Target->Reset(Job.Mesh.Get());
	}

	/** One step of a mesh, without waiting for a worker; true once it is done. */
	bool StepMesh(FMeshJob& Job)
	{
		using EStage = FMeshJob::EStage;
		if (Job.Stage == EStage::Described)
		{
			CreateMesh(Job);
			Job.Filled = Async(EAsyncExecution::ThreadPool, [&Job]() { FillMesh(Job); }); // ~FPrepared waits for it
			return false;
		}
		if (Job.Stage == EStage::Filling)
		{
			if (!Job.Filled.IsReady()) return false;
			StartCompile(Job);
		}
		if (Job.Stage == EStage::Compiling)
		{
			if (Job.Mesh->IsCompiling()) return false;
			FinishMesh(Job);
		}
		return true;
	}

	/** Every mesh to the end, now: the long steps side by side on the workers, the game thread waits. */
	void FinishMeshes(TArrayView<FMeshJob* const> Jobs)
	{
		using EStage = FMeshJob::EStage;
		TArray<FMeshJob*> ToFill;
		for (FMeshJob* Job : Jobs)
		{
			if (Job->Stage != EStage::Described) continue;
			CreateMesh(*Job);
			ToFill.Add(Job);
		}
		ParallelFor(ToFill.Num(), [&ToFill](int32 I) { FillMesh(*ToFill[I]); });
		TArray<UStaticMesh*> Compiling;
		for (FMeshJob* Job : Jobs)
		{
			if (Job->Filled.IsValid()) Job->Filled.Wait();
			if (Job->Stage == EStage::Filling) StartCompile(*Job);
			if (Job->Stage == EStage::Compiling) Compiling.Add(Job->Mesh.Get());
		}
#if WITH_EDITOR
		if (Compiling.Num() > 0) FStaticMeshCompilingManager::Get().FinishCompilation(Compiling);
#endif
		for (FMeshJob* Job : Jobs)
		{
			if (Job->Stage == EStage::Compiling) FinishMesh(*Job);
		}
	}

	/** The worker's part of a build (profile, car data, glTF, rig, mesh descriptions): no UObjects until its meshes are stepped. */
	struct FPrepared
	{
		TSharedPtr<FOsdsBuiltCar> Car;
		TArray<TUniquePtr<FMeshJob>> Jobs;
		double PrepareSeconds = 0.0;
		/** When its first mesh was begun (0: not yet). */
		double MeshStart = 0.0;
		bool bOk = false;
		FString Error;

		~FPrepared()
		{
			for (const TUniquePtr<FMeshJob>& Job : Jobs)
			{
				if (Job->Filled.IsValid()) Job->Filled.Wait();
			}
		}
		/** No worker and no compile is busy with one of its meshes. */
		bool IsIdle() const
		{
			for (const TUniquePtr<FMeshJob>& Job : Jobs)
			{
				if (Job->Stage == FMeshJob::EStage::Filling && !Job->Filled.IsReady()) return false;
				if (Job->Stage == FMeshJob::EStage::Compiling && Job->Mesh->IsCompiling()) return false;
			}
			return true;
		}
	};

	/** Describes a part's meshes; Out must stay where it is until they are done. Any thread. */
	void DescribePart(FPrepared& Build, const FOsdsRigPart& Part, FOsdsBuiltPart& Out)
	{
		FOsdsBuiltCar& Car = *Build.Car;
		Out.Name = Part.Name;
		Out.PartToVehicle = Part.PartToVehicle;
		Out.Triangles = Part.NumTriangles();
		TArray<const FOsdsRigSection*> Solid, Clear;
		for (const FOsdsRigSection& Section : Part.Sections)
		{
			if (Section.NumTriangles() == 0) continue;
			const FOsdsGltfMaterial* Author = Car.Model.Materials.IsValidIndex(Section.MaterialIndex) ? &Car.Model.Materials[Section.MaterialIndex] : nullptr;
			Car.Roles.Add(Section.MaterialIndex, Section.Role);
			if (OsdsCarMaterials::MasterFor(Section.Role, Author) == EOsdsCarMaster::Glass)
			{
				Clear.Add(&Section);
				Out.GlassMaterials.Add(Section.MaterialIndex);
			}
			else
			{
				Solid.Add(&Section);
				Out.MeshMaterials.Add(Section.MaterialIndex);
			}
		}
		int32 SolidTriangles = 0;
		for (const FOsdsRigSection* Section : Solid) SolidTriangles += Section->NumTriangles();
		const FString Base = FString::Printf(TEXT("SM_%s_%s"), *Car.CarId, *Part.Name.ToString());
		auto Add = [&Build](const FString& Name, const TArray<const FOsdsRigSection*>& Sections, bool bNanite, TStrongObjectPtr<UStaticMesh>& Target)
		{
			FMeshJob& Job = *Build.Jobs.Add_GetRef(MakeUnique<FMeshJob>());
			Describe(Job, Name, Sections, bNanite, false);
			Job.Target = &Target;
		};
		if (Solid.Num() > 0)
		{
			Out.bNanite = SolidTriangles >= OsdsCarAssets::NaniteMinTriangles;
			Add(Base, Solid, Out.bNanite, Out.Mesh);
		}
		if (Clear.Num() > 0)
		{
			Add(Base + TEXT("_Glass"), Clear, false, Out.Glass);
		}
	}
}

UStaticMesh* OsdsCarAssets::BuildStaticMesh(const FString& Name, const TArray<const FOsdsRigSection*>& Sections, bool bNanite, bool bFullPrecisionUVs)
{
	using namespace OsdsCarAssetsPrivate;
	FMeshJob Job;
	Describe(Job, Name, Sections, bNanite, bFullPrecisionUVs);
	FMeshJob* const One = &Job;
	FinishMeshes(MakeArrayView(&One, 1));
	return Job.Mesh.Get();
}

namespace OsdsCarAssetsPrivate
{
	/** How large each picture of the model lies on the car (FOsdsBuiltCar::ImageSpanM). */
	void MeasurePictures(FOsdsBuiltCar& Car, const FOsdsRiggedCar& Rigged)
	{
		TMap<int32, TArray<const FOsdsRigSection*>> Sections;
		auto Take = [&Sections](const FOsdsRigPart& Part)
		{
			for (const FOsdsRigSection& Section : Part.Sections) Sections.FindOrAdd(Section.MaterialIndex).Add(&Section);
		};
		Take(Rigged.Body);
		Take(Rigged.SteeringWheel);
		for (int32 W = 0; W < 4; ++W) { Take(Rigged.Wheels[W]); Take(Rigged.Uprights[W]); }
		Car.ImageSpanM.SetNumZeroed(Car.Model.ImageFiles.Num());
		for (const auto& Pair : Sections)
		{
			if (!Car.Model.Materials.IsValidIndex(Pair.Key)) continue;
			const FOsdsGltfMaterial& M = Car.Model.Materials[Pair.Key];
			const double Span = OsdsCarTextures::MeasureSpanM(Pair.Value);
			for (const int32 Image : { M.BaseColorImage, M.NormalImage, M.MetallicRoughnessImage, M.EmissiveImage })
			{
				if (Car.ImageSpanM.IsValidIndex(Image)) Car.ImageSpanM[Image] = FMath::Max(Car.ImageSpanM[Image], Span);
			}
		}
	}

	/** The race paints beside the model (FOsdsBuiltCar::Liveries), when it has some. */
	void ReadLiveries(FOsdsBuiltCar& Car, const FString& ModelPath)
	{
		const FString File = FPaths::Combine(FPaths::GetPath(ModelPath), TEXT("liveries.json"));
		FString Text;
		if (!FPaths::FileExists(File) || !FFileHelper::LoadFileToString(Text, *File)) return;
		TSharedPtr<FJsonObject> Root;
		const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid() || !Root->TryGetArrayField(TEXT("liveries"), Rows))
		{
			UE_LOG(LogOsdsCarAssets, Warning, TEXT("%s: not a list of liveries"), *File);
			return;
		}
		for (const TSharedPtr<FJsonValue>& Row : *Rows)
		{
			FOsdsCarLivery& Livery = Car.Liveries.AddDefaulted_GetRef();
			const TSharedPtr<FJsonObject>* Object = nullptr;
			if (!Row.IsValid() || !Row->TryGetObject(Object) || !Object) continue;
			(*Object)->TryGetNumberField(TEXT("number"), Livery.Number);
			(*Object)->TryGetStringField(TEXT("colour"), Livery.Colour);
			const TSharedPtr<FJsonObject>* Colours = nullptr;
			if (!(*Object)->TryGetObjectField(TEXT("materials"), Colours) || !Colours) continue;
			for (const auto& Pair : (*Colours)->Values)
			{
				FString Hex;
				FLinearColor Colour;
				if (Pair.Value.IsValid() && Pair.Value->TryGetString(Hex) && OsdsPresentationProfiles::ParseColor(Hex, Colour)) Livery.Materials.Add(FString(*Pair.Key), Colour);
			}
		}
	}

	/** The car's voice files are read here, so a traffic car heard for the first time finds them in memory. */
	void ReadVoice(const FOsdsBuiltCar& Car)
	{
		FOsdsEngineVoiceSpec Spec;
		if (Car.Profile.EngineSound.IsSet()) Spec = Car.Profile.EngineSound->Voice;
		double Unused = 2.0;
		OsdsEngineVoice::LoadCarVoice(Car.CarId, Spec, Unused);
		// A recording's loops are kept for every later voice.
		if (!Spec.Recording.IsEmpty()) MakeUnique<FOsdsEngineVoice>()->Configure(Spec);
	}

	TSharedPtr<FPrepared> PrepareCar(const FString& CarId)
	{
		TSharedPtr<FPrepared> Out = MakeShared<FPrepared>();
		FString OutError;
		FOsdsRigInputs Inputs;
		FOsdsRiggedCar Rigged;
		const double Start = FPlatformTime::Seconds();
		TSharedPtr<FOsdsBuiltCar> Car = MakeShared<FOsdsBuiltCar>();
		Out->Car = Car;
		Car->CarId = CarId;
		if (!OsdsPresentationProfiles::Load(CarId, Car->Profile, OutError))
		{
			{ Out->Error = OutError; return Out; }
		}
		// A driven car is fitted to its driving data; a car that only parks, to its profile's dimensions.
		if (const TOptional<FOsdsCarPresentationProfile::FParkedDimensions>& Parked = Car->Profile.Parked; Parked.IsSet())
		{
			Inputs.WheelbaseM = Parked->WheelbaseM;
			Inputs.FrontTrackM = Parked->FrontTrackM;
			Inputs.RearTrackM = Parked->RearTrackM;
			Inputs.TireRadiusM = Parked->TyreRadiusM;
			Inputs.TireWidthM = Parked->TyreWidthM > 0.0 ? Parked->TyreWidthM : Inputs.TireWidthM;
			Car->SteeringRatio = Car->Profile.SteeringRatio;
		}
		else
		{
			FOsdsCarDefinition Definition;
			if (!FOsdsCarDefinitionLoader::LoadById(CarId, Definition, OutError))
			{
				{ Out->Error = OutError; return Out; }
			}
			Inputs = FOsdsRigInputs::FromCar(Definition);
		}
		const FString ModelPath = OsdsPresentationProfiles::ModelFullPath(Car->Profile.ModelPath);
		if (!OsdsGltf::Load(ModelPath, Car->Model, OutError))
		{
			{ Out->Error = OutError; return Out; }
		}
		FString RigError;
		const bool bRigged = OsdsCarModelRig::Build(Car->Model, Car->Profile, Inputs, Rigged, RigError);
		Car->Log = Rigged.Log;
		if (bRigged && Car->Profile.WheelDesign.IsSet())
		{
			// The profile's wheel design replaces the model's rims and tyres; discs and calipers stay.
			// Its own untextured materials: a bright silver-painted face, a polished lip, a dark cap.
			auto AddMaterial = [&Car](const TCHAR* Name, const FLinearColor& Base, float Metallic, float Roughness)
			{
				FOsdsGltfMaterial M;
				M.Name = Name;
				M.BaseColorFactor = Base;
				M.MetallicFactor = Metallic;
				M.RoughnessFactor = Roughness;
				return Car->Model.Materials.Add(M);
			};
			OsdsWheelBuilder::FMaterials Materials;
			Materials.Face = AddMaterial(TEXT("osds_wheel_face"), FLinearColor(0.52f, 0.53f, 0.55f), 1.f, 0.38f);
			Materials.Lip = AddMaterial(TEXT("osds_wheel_lip"), FLinearColor(0.91f, 0.91f, 0.92f), 1.f, 0.1f);
			Materials.Cap = AddMaterial(TEXT("osds_wheel_cap"), FLinearColor(0.02f, 0.02f, 0.022f), 0.f, 0.45f);
			// Plain rubber: the model's tyre material carries its own texture and sidewall detail, laid out for its UVs.
			Materials.Tyre = AddMaterial(TEXT("osds_wheel_tyre"), FLinearColor(0.025f, 0.025f, 0.026f), 0.f, 0.85f);
			for (int32 W = 0; W < 4; ++W)
			{
				OsdsWheelBuilder::FMaterials Own = Materials;
				TArray<FOsdsRigSection> Kept;
				for (FOsdsRigSection& Section : Rigged.Wheels[W].Sections)
				{
					if (Section.Role == EOsdsCarMaterialRole::BrakeDisc || Section.Role == EOsdsCarMaterialRole::BrakeCaliper) Kept.Add(MoveTemp(Section));
				}
				OsdsWheelBuilder::BuildMeshWheel(Car->Profile.WheelDesign, Inputs.TireRadiusM * 100.0, Inputs.TireWidthM * 100.0,
					(W == 0 || W == 2) ? -1.0 : 1.0, Own, Kept);
				Rigged.Wheels[W].Sections = MoveTemp(Kept);
			}
			Rigged.Log.Add(FString::Printf(TEXT("wheel design '%s': %.0fx%.1f in, %.1f in lip, %d spokes (%s)"), *Car->Profile.WheelDesign.Style,
				Car->Profile.WheelDesign.RimDiameterIn, Car->Profile.WheelDesign.RimWidthIn, Car->Profile.WheelDesign.LipIn, Car->Profile.WheelDesign.Spokes,
				*Car->Profile.WheelDesign.Source));
			Car->Log = Rigged.Log;
		}
		if (!bRigged)
		{
			OutError = FString::Printf(TEXT("%s: could not fit %s: %s"), *CarId, *ModelPath, *RigError);
			{ Out->Error = OutError; return Out; }
		}
		// Role areas split some author materials: their copies follow the model's own.
		for (const FOsdsRiggedCar::FExtraMaterial& Extra : Rigged.ExtraMaterials)
		{
			FOsdsGltfMaterial Copy = Car->Model.Materials.IsValidIndex(Extra.Source) ? Car->Model.Materials[Extra.Source] : FOsdsGltfMaterial();
			Copy.Name += FString(TEXT("#")) + OsdsCarMaterialRoles::ToString(Extra.Role);
			Car->Model.Materials.Add(Copy);
		}
		if (OsdsCarTextures::IsOn()) ReadVoice(*Car);
		MeasurePictures(*Car, Rigged);
		ReadLiveries(*Car, ModelPath);
		// Geometry now lives in the rig parts; keep only materials and images.
		Car->Model.Primitives.Empty();
		DescribePart(*Out, Rigged.Body, Car->Body);
		for (int32 W = 0; W < 4; ++W)
		{
			DescribePart(*Out, Rigged.Wheels[W], Car->Wheels[W]);
			DescribePart(*Out, Rigged.Uprights[W], Car->Uprights[W]);
			Car->HubsCm[W] = Rigged.HubsCm[W];
		}
		Car->bHasSteeringWheel = Rigged.bHasSteeringWheel;
		if (Rigged.bHasSteeringWheel)
		{
			DescribePart(*Out, Rigged.SteeringWheel, Car->SteeringWheel);
		}
		Car->DriverEyeCm = Inputs.DriverEyeM * 100.0;
		Car->TyreRadiusCm = Inputs.TireRadiusM * 100.0;
		Car->HeadLampsCm = OsdsCarModelRig::HeadLampCentresCm(Rigged);
		Car->MirrorsCm = OsdsCarModelRig::MirrorCentresCm(Rigged);
		Car->Windscreen = OsdsCarModelRig::WindscreenOf(Rigged, Car->DriverEyeCm);
		Car->Log.Add(Car->Windscreen.bValid ? FString::Printf(TEXT("windshield %.0f x %.0f cm from %s cm, %s"), Car->Windscreen.WidthCm, Car->Windscreen.HeightCm,
			*Car->Windscreen.BaseCm.ToString(), Car->Windscreen.bTwoFaces ? TEXT("two faces") : TEXT("one face")) : FString(TEXT("no windshield")));
		Car->Dials = Rigged.Dials;
		// Their places must not move: each mesh goes to its part when it is done.
		Car->DialParts.Reserve(Car->Dials.Num());
		Car->NeedleParts.Reserve(Car->Dials.Num());
		// Each dial's face: a disc in its own frame (X to the dial's 12 o'clock, Z toward the driver),
		// UVs across it for the live face drawn into a render target. Both windings: seen from either side.
		for (int32 D = 0; D < Car->Dials.Num(); ++D)
		{
			const FOsdsRiggedCar::FDial& Dial = Car->Dials[D];
			FOsdsRigPart Part;
			Part.Name = FName(*FString::Printf(TEXT("dial_%d"), D));
			const FVector X = Dial.Up, Z = Dial.Normal, Y = Z ^ X;
			Part.PartToVehicle = FTransform(X, Y, Z, Dial.CentreCm);
			FOsdsRigSection& Section = Part.Sections.AddDefaulted_GetRef();
			Section.MaterialIndex = OsdsCarAssets::DialMaterialIndex(D);
			Section.Role = EOsdsCarMaterialRole::Gauge;
			constexpr int32 Segments = 48;
			const float R = static_cast<float>(Dial.RadiusCm);
			const FOsdsDialSpec* Spec = Car->Profile.Dials.IsValidIndex(Dial.Spec) ? &Car->Profile.Dials[Dial.Spec] : nullptr;
			const bool bLinear = Spec && Spec->IsLinear();
			// A straight scale's face: a strip its length plus a margin, R high either side of the scale.
			const float HalfWide = bLinear ? static_cast<float>(Spec->LengthM * 50.0) + 0.6f * R : R;
			if (bLinear)
			{
				const FVector2f Corners[4] = { {R, -HalfWide}, {R, HalfWide}, {-R, HalfWide}, {-R, -HalfWide} };
				for (const FVector2f& Corner : Corners)
				{
					Section.Positions.Add(FVector3f(Corner.X, Corner.Y, 0.f));
					Section.Normals.Add(FVector3f(0.f, 0.f, 1.f));
					Section.UV0.Add(FVector2f(0.5f + 0.5f * Corner.Y / HalfWide, 0.5f - 0.5f * Corner.X / R));
				}
				// One side only: a second, reversed copy at the same depth drew its edges through the face.
				Section.Indices.Append({0u, 1u, 2u, 0u, 2u, 3u});
			}
			else
			{
				Section.Positions.Add(FVector3f::ZeroVector);
				Section.Normals.Add(FVector3f(0.f, 0.f, 1.f));
				Section.UV0.Add(FVector2f(0.5f, 0.5f));
				for (int32 K = 0; K < Segments; ++K)
				{
					const float A = UE_TWO_PI * K / Segments;
					const float C = FMath::Cos(A), S = FMath::Sin(A);
					Section.Positions.Add(FVector3f(R * C, R * S, 0.f));
					Section.Normals.Add(FVector3f(0.f, 0.f, 1.f));
					// u to the right (+Y), v down (-X): the canvas reads upright on the dial.
					Section.UV0.Add(FVector2f(0.5f + 0.5f * S, 0.5f - 0.5f * C));
				}
				for (int32 K = 0; K < Segments; ++K)
				{
					const uint32 A = 1 + K, B = 1 + (K + 1) % Segments;
					Section.Indices.Append({0u, A, B});
				}
			}
			DescribePart(*Out, Part, Car->DialParts.AddDefaulted_GetRef());

			// The needle: a tapered pointer from a short tail to just inside the ticks, standing 3 mm off
			// the face, and a round hub cap over its root. It turns as a mesh; the face is drawn once.
			FOsdsRigPart Needle;
			Needle.Name = FName(*FString::Printf(TEXT("dial_%d_needle"), D));
			Needle.PartToVehicle = Part.PartToVehicle;
			FOsdsRigSection& Pointer = Needle.Sections.AddDefaulted_GetRef();
			Pointer.MaterialIndex = OsdsCarAssets::NeedleMaterialIndex(D);
			Pointer.Role = EOsdsCarMaterialRole::Gauge;
			const float Lift = 0.3f, Tail = -0.18f * R, Tip = 0.88f * R, RootHalf = FMath::Max(0.045f * R, 0.12f), TipHalf = FMath::Max(0.012f * R, 0.05f);
			auto Vertex = [&Pointer](float X, float Y, float Z, float U, float V)
			{
				Pointer.Positions.Add(FVector3f(X, Y, Z));
				Pointer.Normals.Add(FVector3f(0.f, 0.f, 1.f));
				Pointer.UV0.Add(FVector2f(U, V));
			};
			if (bLinear)
			{
				// A straight scale's pointer: a thin upright bar across the scale, slid along it.
				const float Half = 0.75f * R, Thin = 0.08f;
				Vertex(-Half, -Thin, Lift, 0.f, 0.f);
				Vertex(-Half, Thin, Lift, 1.f, 0.f);
				Vertex(Half, Thin, Lift, 1.f, 1.f);
				Vertex(Half, -Thin, Lift, 0.f, 1.f);
				Pointer.Indices.Append({0u, 1u, 2u, 0u, 2u, 3u, 0u, 2u, 1u, 0u, 3u, 2u});
				DescribePart(*Out, Needle, Car->NeedleParts.AddDefaulted_GetRef());
				Car->Log.Add(FString::Printf(TEXT("dial %d (%s) at %s cm, a straight scale %.1f cm long"), D,
					*Spec->Quantity, *Dial.CentreCm.ToString(), Spec->LengthM * 100.0));
				continue;
			}
			Vertex(Tail, -RootHalf, Lift, 0.f, 0.f);
			Vertex(Tail, RootHalf, Lift, 1.f, 0.f);
			Vertex(Tip, TipHalf, Lift, 1.f, 1.f);
			Vertex(Tip, -TipHalf, Lift, 0.f, 1.f);
			Pointer.Indices.Append({0u, 1u, 2u, 0u, 2u, 3u, 0u, 2u, 1u, 0u, 3u, 2u});
			// The hub cap, a little nearer the driver than the pointer.
			const uint32 Hub = Pointer.Positions.Num();
			const float HubR = FMath::Max(0.09f * R, 0.25f);
			Vertex(0.f, 0.f, Lift + 0.1f, 0.5f, 0.5f);
			constexpr int32 HubSegments = 16;
			for (int32 K = 0; K < HubSegments; ++K)
			{
				const float A = UE_TWO_PI * K / HubSegments;
				Vertex(HubR * FMath::Cos(A), HubR * FMath::Sin(A), Lift + 0.1f, 0.5f, 0.5f);
			}
			for (int32 K = 0; K < HubSegments; ++K)
			{
				const uint32 A = Hub + 1 + K, B = Hub + 1 + (K + 1) % HubSegments;
				Pointer.Indices.Append({Hub, A, B, Hub, B, A});
			}
			DescribePart(*Out, Needle, Car->NeedleParts.AddDefaulted_GetRef());
			Car->Log.Add(FString::Printf(TEXT("dial %d (%s) at %s cm, radius %.1f cm"), D,
				Car->Profile.Dials.IsValidIndex(Dial.Spec) ? *Car->Profile.Dials[Dial.Spec].Quantity : TEXT("?"), *Dial.CentreCm.ToString(), Dial.RadiusCm));
		}
		for (const FVector4& Mirror : Car->MirrorsCm)
		{
			if (Mirror.W > 0.0) Car->Log.Add(FString::Printf(TEXT("mirror glass at %s cm"), *FVector(Mirror).ToString()));
		}
		for (const FVector& Lamp : Car->HeadLampsCm)
		{
			Car->Log.Add(FString::Printf(TEXT("head-lamp beam origin %s cm"), *Lamp.ToString()));
		}
		Car->SteeringRatio = Car->Profile.SteeringRatio;
		Out->PrepareSeconds = FPlatformTime::Seconds() - Start;
		Out->bOk = true;
		return Out;
	}

	/** Builds started on a worker thread (PrepareAsync), by car. Game thread only. */
	TMap<FString, TFuture<TSharedPtr<FPrepared>>> Pending;
	/** Cars whose meshes are being made a step at a time (StepBuild). Game thread only. */
	TMap<FString, TSharedPtr<FPrepared>> Stepping;

	/** The worker's part PrepareAsync started, waited for if it still runs; null when none was started. */
	TSharedPtr<FPrepared> TakePending(const FString& CarId)
	{
		TFuture<TSharedPtr<FPrepared>>* Running = Pending.Find(CarId);
		if (!Running) return nullptr;
		const double WaitStart = FPlatformTime::Seconds();
		TSharedPtr<FPrepared> Prepared = Running->Get();
		Pending.Remove(CarId);
		UE_LOG(LogOsdsCarAssets, Display, TEXT("%s: prepared on a worker thread in %.1f s (waited %.1f s for it)"), *CarId, Prepared ? Prepared->PrepareSeconds : 0.0, FPlatformTime::Seconds() - WaitStart);
		return Prepared;
	}

	/** All its meshes are done: into the cache. */
	TSharedPtr<FOsdsBuiltCar> Store(const FPrepared& Prepared)
	{
		const TSharedPtr<FOsdsBuiltCar> Car = Prepared.Car;
		const double MeshSeconds = FPlatformTime::Seconds() - Prepared.MeshStart;
		Car->BuildSeconds = Prepared.PrepareSeconds + MeshSeconds;
		Car->Log.Add(FString::Printf(TEXT("built in %.1f s: %.1f s glTF and rig, %.1f s meshes (body %d triangles%s)"), Car->BuildSeconds, Prepared.PrepareSeconds,
			MeshSeconds, Car->Body.Triangles, Car->Body.bNanite ? TEXT(", Nanite") : TEXT("")));
		for (const FString& Line : Car->Log)
		{
			UE_LOG(LogOsdsCarAssets, Display, TEXT("%s: %s"), *Car->CarId, *Line);
		}
		Cache.Add(Car->CarId, Car);
		return Car;
	}
}

TSharedPtr<FOsdsBuiltCar> OsdsCarAssets::Get(const FString& CarId, FString& OutError)
{
	using namespace OsdsCarAssetsPrivate;
	if (TSharedPtr<FOsdsBuiltCar>* Found = Cache.Find(CarId))
	{
		return *Found;
	}
	// Where StepBuild left it, or the worker's part when PrepareAsync started it, or all of it here.
	TSharedPtr<FPrepared> Prepared;
	if (!Stepping.RemoveAndCopyValue(CarId, Prepared)) Prepared = TakePending(CarId);
	if (!Prepared) Prepared = PrepareCar(CarId);
	if (!Prepared || !Prepared->bOk)
	{
		OutError = Prepared ? Prepared->Error : FString(TEXT("no build"));
		return nullptr;
	}
	if (Prepared->MeshStart <= 0.0) Prepared->MeshStart = FPlatformTime::Seconds();
	TArray<FMeshJob*> Jobs;
	for (const TUniquePtr<FMeshJob>& Job : Prepared->Jobs) Jobs.Add(Job.Get());
	FinishMeshes(Jobs);
	return Store(*Prepared);
}

bool OsdsCarAssets::StepBuild(const FString& CarId, double BudgetMs)
{
	using namespace OsdsCarAssetsPrivate;
	if (CarId.IsEmpty() || Cache.Contains(CarId)) return true;
	TSharedPtr<FPrepared> Prepared = Stepping.FindRef(CarId);
	if (!Prepared)
	{
		if (!IsReadyToGet(CarId)) return false;
		Prepared = TakePending(CarId);
		if (!Prepared || !Prepared->bOk) return true; // Get says why
		Prepared->MeshStart = FPlatformTime::Seconds();
		// A car given up half way is let go here, once nothing works on it.
		for (auto It = Stepping.CreateIterator(); It; ++It)
		{
			if (It.Value()->IsIdle()) It.RemoveCurrent();
		}
		Stepping.Add(CarId, Prepared);
	}
	const double End = FPlatformTime::Seconds() + BudgetMs / 1000.0;
	bool bDone = true;
	for (const TUniquePtr<FMeshJob>& Job : Prepared->Jobs)
	{
		if (!StepMesh(*Job)) bDone = false;
		if (FPlatformTime::Seconds() > End && &Job != &Prepared->Jobs.Last()) return false;
	}
	if (!bDone) return false;
	Stepping.Remove(CarId);
	Store(*Prepared);
	return true;
}

void OsdsCarAssets::PrepareAsync(const FString& CarId)
{
	using namespace OsdsCarAssetsPrivate;
	if (CarId.IsEmpty() || Cache.Contains(CarId) || Pending.Contains(CarId) || Stepping.Contains(CarId)) return;
	Pending.Add(CarId, Async(EAsyncExecution::ThreadPool, [CarId]() { return PrepareCar(CarId); }));
}

void OsdsCarAssets::DrainPreparations()
{
	using namespace OsdsCarAssetsPrivate;
	OsdsCarTextures::Shutdown();
	OsdsCarMaterials::DrainPictures();
	Stepping.Reset(); // waits for its workers
	if (Pending.IsEmpty()) return;

	// A future uses Unreal's event pool even after its job finishes. Release each future while
	// the pool still exists, including preparations left unused by the jet or an early quit.
	const int32 Count = Pending.Num();
	for (const TPair<FString, TFuture<TSharedPtr<FPrepared>>>& Entry : Pending)
	{
		Entry.Value.Wait();
	}
	Pending.Reset();
	UE_LOG(LogOsdsCarAssets, Display, TEXT("Drained %d unused car preparations before exit"), Count);
}

void OsdsCarAssets::ClearCache()
{
	OsdsCarAssetsPrivate::Cache.Reset();
}

void OsdsCarAssets::Forget(const FString& CarId)
{
	using namespace OsdsCarAssetsPrivate;
	if (const TFuture<TSharedPtr<FPrepared>>* Running = Pending.Find(CarId)) Running->Wait();
	Pending.Remove(CarId);
	Stepping.Remove(CarId); // waits for its workers
	Cache.Remove(CarId);
	OsdsCarTextures::ForgetCar(CarId);
}

bool OsdsCarAssets::IsReadyToGet(const FString& CarId)
{
	using namespace OsdsCarAssetsPrivate;
	if (CarId.IsEmpty() || Cache.Contains(CarId) || Stepping.Contains(CarId)) return true;
	if (const TFuture<TSharedPtr<FPrepared>>* Running = Pending.Find(CarId))
	{
		return Running->IsReady();
	}
	PrepareAsync(CarId);
	return false;
}

bool OsdsCarAssets::IsBuilt(const FString& CarId)
{
	return OsdsCarAssetsPrivate::Cache.Contains(CarId);
}

int64 OsdsCarAssets::ModelBytes(const FString& CarId)
{
	static TMap<FString, int64> Known;
	if (const int64* Found = Known.Find(CarId)) return *Found;
	int64 Bytes = 0;
	FOsdsCarPresentationProfile Profile;
	FString Error;
	if (OsdsPresentationProfiles::Load(CarId, Profile, Error) && !Profile.ModelPath.IsEmpty())
	{
		const FString Model = OsdsPresentationProfiles::ModelFullPath(Profile.ModelPath);
		IFileManager& Files = IFileManager::Get();
		if (FPaths::GetExtension(Model).Equals(TEXT("glb"), ESearchCase::IgnoreCase))
		{
			Bytes = FMath::Max<int64>(Files.FileSize(*Model), 0);
		}
		else
		{
			// A .gltf scene: its geometry lies in the .bin buffers beside it.
			TArray<FString> Buffers;
			Files.FindFilesRecursive(Buffers, *FPaths::GetPath(Model), TEXT("*.bin"), true, false);
			for (const FString& Buffer : Buffers) Bytes += FMath::Max<int64>(Files.FileSize(*Buffer), 0);
		}
	}
	Known.Add(CarId, Bytes);
	return Bytes;
}
