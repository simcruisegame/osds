// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsPeople.h"

#include "Async/Async.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsEnvironmentSubsystem.h"
#include "Environment/OsdsWeather.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "IImageWrapperModule.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionLocalPosition.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionTime.h"
#include "Materials/MaterialExpressionTransform.h"
#include "Materials/MaterialExpressionVertexInterpolator.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "MeshDescription.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Rendering/OsdsShaderSafety.h"
#include "StaticMeshAttributes.h"
#include "UObject/Package.h"
#include "OsdsBendShader.h"
#include "World/OsdsHitch.h"
#include "World/OsdsLife.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTrees.h"
#include "World/OsdsWorldResources.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldTile.h"

#include <atomic>

#if WITH_EDITOR
#include "StaticMeshCompiler.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogOsdsPeople, Log, All);

static TAutoConsoleVariable<int32> CVarPeople(TEXT("osds.World.People"), 0,
	TEXT("People on the sidewalks of busy streets and at race tracks, in no more than moderate rain. 0 (default since 4.4): none; 1: on."));
static TAutoConsoleVariable<int32> CVarPeopleShadows(TEXT("osds.People.FarShadows"), 1,
	TEXT("1 (default): people out to 60 m have a shadow on the ground. 0: only the nearest 16, as in 4.4; the others seem to float."));

namespace OsdsPeoplePrivate
{
	/** The people of data/art/people (scripts/people/pack.py). */
	const TCHAR* PeopleNames[] = {
		TEXT("woman_01"), TEXT("man_01"), TEXT("woman_05"), TEXT("man_04"), TEXT("woman_08"), TEXT("man_06"),
		TEXT("woman_13"), TEXT("man_09"), TEXT("woman_17"), TEXT("man_12"), TEXT("man_16") };
	constexpr int32 NumPeople = UE_ARRAY_COUNT(PeopleNames);
	constexpr int32 Levels = 2;
	/** What draws a person: the near model, the far one with a shadow, the far one without. */
	constexpr int32 Buckets = 3;
	/** Rows of a movement sheet: 32 moments each of cheering, clapping and walking, and one of standing. */
	constexpr int32 LoopRows = 32, SheetRows = 3 * LoopRows + 1;
	/** The most a corner of the mesh moves from where it stands, on one axis (cm; pack.py prints it: 129). */
	constexpr float ReachCm = 140.0f;
	constexpr int32 NumData = 8;

	struct FLevel
	{
		TArray<FVector3f> Positions, Normals;
		TArray<FVector2f> UV;
		TArray<uint16> Indices;
		/** The movement sheets: four half floats and BGRA8 a vertex and row. */
		TArray<uint8> Pos, Nrm;
	};

	struct FPersonFiles
	{
		float Seconds[3] = { 1.f, 1.f, 1.f };
		float WalkMps = 1.2f, HeightM = 1.8f;
		FLevel Level[Levels];
		TArray<TArray<FColor>> Mips;
		int32 W = 0, H = 0;
	};

	bool ReadPerson(const FString& Base, FPersonFiles& Out)
	{
		TArray<uint8> Bytes;
		if (!FFileHelper::LoadFileToArray(Bytes, *(Base + TEXT(".person")), FILEREAD_Silent)) return false;
		int64 At = 0;
		auto Take = [&](void* To, int64 Count)
		{
			if (At + Count > Bytes.Num()) return false;
			FMemory::Memcpy(To, Bytes.GetData() + At, Count);
			At += Count;
			return true;
		};
		ANSICHAR Magic[4];
		if (!Take(Magic, 4) || FMemory::Memcmp(Magic, "OPP1", 4) != 0) return false;
		if (!Take(Out.Seconds, sizeof(Out.Seconds)) || !Take(&Out.WalkMps, 4) || !Take(&Out.HeightM, 4)) return false;
		for (FLevel& L : Out.Level)
		{
			uint32 Head[3] = { 0, 0, 0 };
			if (!Take(Head, sizeof(Head)) || Head[0] == 0 || Head[0] > 4096 || Head[1] > 65535 || Head[2] != static_cast<uint32>(SheetRows)) return false;
			const int32 N = static_cast<int32>(Head[0]);
			L.Positions.SetNumUninitialized(N);
			L.Normals.SetNumUninitialized(N);
			L.UV.SetNumUninitialized(N);
			L.Indices.SetNumUninitialized(static_cast<int32>(Head[1]));
			L.Pos.SetNumUninitialized(N * SheetRows * 8);
			L.Nrm.SetNumUninitialized(N * SheetRows * 4);
			if (!Take(L.Positions.GetData(), N * 12) || !Take(L.Normals.GetData(), N * 12) || !Take(L.UV.GetData(), N * 8)
				|| !Take(L.Indices.GetData(), L.Indices.Num() * 2) || !Take(L.Pos.GetData(), L.Pos.Num()) || !Take(L.Nrm.GetData(), L.Nrm.Num())) return false;
			for (const uint16 I : L.Indices) if (I >= N) return false;
		}
		TArray<FColor> Pixels;
		if (!UOsdsWorldResources::DecodeImageFile(Base + TEXT(".jpg"), Pixels, Out.W, Out.H)) return false;
		UOsdsWorldResources::BuildMipChain(Pixels, Out.W, Out.H, true, Out.Mips);
		return Out.Mips.Num() > 0;
	}

	/** One level's mesh. The second UV holds the vertex's number, as 64 a line: whole numbers this small are exact in a half float. */
	UStaticMesh* BuildPersonMesh(const FLevel& L)
	{
		FMeshDescription Description;
		FStaticMeshAttributes Attributes(Description);
		Attributes.Register();
		TVertexAttributesRef<FVector3f> Positions = Attributes.GetVertexPositions();
		TVertexInstanceAttributesRef<FVector3f> Normals = Attributes.GetVertexInstanceNormals();
		TVertexInstanceAttributesRef<FVector3f> Tangents = Attributes.GetVertexInstanceTangents();
		TVertexInstanceAttributesRef<float> Signs = Attributes.GetVertexInstanceBinormalSigns();
		TVertexInstanceAttributesRef<FVector2f> UVs = Attributes.GetVertexInstanceUVs();
		UVs.SetNumChannels(2);
		TPolygonGroupAttributesRef<FName> SlotNames = Attributes.GetPolygonGroupMaterialSlotNames();
		const FName Slot(TEXT("Person"));
		const FPolygonGroupID Group = Description.CreatePolygonGroup();
		SlotNames[Group] = Slot;
		TArray<FVertexInstanceID> Corners;
		Corners.Reserve(L.Positions.Num());
		for (int32 v = 0; v < L.Positions.Num(); ++v)
		{
			const FVertexID Vertex = Description.CreateVertex();
			Positions[Vertex] = L.Positions[v];
			const FVertexInstanceID Corner = Description.CreateVertexInstance(Vertex);
			const FVector3f N = L.Normals[v].GetSafeNormal(UE_SMALL_NUMBER, FVector3f::UpVector);
			Normals[Corner] = N;
			Tangents[Corner] = FVector3f::CrossProduct(FMath::Abs(N.Z) < 0.9f ? FVector3f::UpVector : FVector3f::ForwardVector, N).GetSafeNormal();
			Signs[Corner] = 1.f;
			UVs.Set(Corner, 0, L.UV[v]);
			UVs.Set(Corner, 1, FVector2f(static_cast<float>(v % 64), static_cast<float>(v / 64)));
			Corners.Add(Corner);
		}
		for (int32 i = 0; i + 2 < L.Indices.Num(); i += 3)
		{
			const int32 A = L.Indices[i], B = L.Indices[i + 1], C = L.Indices[i + 2];
			if (A == B || B == C || A == C) continue;
			Description.CreateTriangle(Group, { Corners[A], Corners[B], Corners[C] });
		}
		UStaticMesh* Mesh = NewObject<UStaticMesh>(GetTransientPackage(), NAME_None, RF_Transient);
		Mesh->GetStaticMaterials().Add_GetRef(FStaticMaterial(UMaterial::GetDefaultMaterial(MD_Surface), Slot)).UVChannelData = FMeshUVChannelInfo(1.f);
		Mesh->bSupportRayTracing = false;
		UStaticMesh::FBuildMeshDescriptionsParams Params;
		Params.bMarkPackageDirty = false;
		Params.bUseHashAsGuid = true;
		Params.bBuildSimpleCollision = false;
		Params.bCommitMeshDescription = true;
#if WITH_EDITOR
		Params.bFastBuild = false;
		Mesh->SetNumSourceModels(1);
		FMeshBuildSettings& Build = Mesh->GetSourceModel(0).BuildSettings;
		Build.bRecomputeNormals = false;
		Build.bRecomputeTangents = false;
		Build.bGenerateLightmapUVs = false;
		Build.bUseFullPrecisionUVs = true;
#else
		Params.bFastBuild = true;
#endif
		const TArray<const FMeshDescription*> Descriptions = { &Description };
		if (!Mesh->BuildFromMeshDescriptions(Descriptions, Params)) return nullptr;
#if WITH_EDITOR
		FStaticMeshCompilingManager::Get().FinishCompilation({ Mesh });
#endif
		return Mesh;
	}

	/** A movement sheet: read at whole texels by the vertex shader, so no mips and no filtering. */
	UTexture2D* MakeSheet(const TArray<uint8>& Bytes, int32 Columns, EPixelFormat Format)
	{
		UTexture2D* Texture = UTexture2D::CreateTransient(Columns, SheetRows, Format);
		if (!Texture) return nullptr;
		FTexture2DMipMap& Mip = Texture->GetPlatformData()->Mips[0];
		void* To = Mip.BulkData.Lock(LOCK_READ_WRITE);
		if (To && Mip.BulkData.GetBulkDataSize() == Bytes.Num()) FMemory::Memcpy(To, Bytes.GetData(), Bytes.Num());
		Mip.BulkData.Unlock();
		Texture->SRGB = false;
		Texture->Filter = TF_Nearest;
		Texture->AddressX = TA_Clamp;
		Texture->AddressY = TA_Clamp;
		Texture->NeverStream = true;
		Texture->UpdateResource();
		return Texture;
	}

	double UnitOf(uint32 H) { return static_cast<double>(MurmurFinalize32(H) & 0xFFFFFF) / static_cast<double>(0xFFFFFF); }

#if WITH_EDITOR
	template <typename T>
	T* AddPersonExpression(UMaterial* Material)
	{
		T* Expression = NewObject<T>(Material);
		Material->GetExpressionCollection().AddExpression(Expression);
		return Expression;
	}
	void AddPersonInput(UMaterialExpressionCustom* Custom, const TCHAR* Name, UMaterialExpression* From, int32 Output = 0)
	{
		FCustomInput Input;
		Input.InputName = Name;
		Input.Input.Connect(Output, From);
		Custom->Inputs.Add(Input);
	}
	/** One of the instance's numbers, by name and reflection as AOsdsGrassField does it (the class is not exported). */
	UMaterialExpression* PersonNumber(UMaterial* Material, uint32 Index)
	{
		if (UClass* Class = FindObject<UClass>(nullptr, TEXT("/Script/Engine.MaterialExpressionPerInstanceCustomData")))
		{
			UMaterialExpression* E = NewObject<UMaterialExpression>(Material, Class);
			Material->GetExpressionCollection().AddExpression(E);
			if (FUInt32Property* I = FindFProperty<FUInt32Property>(Class, TEXT("DataIndex"))) I->SetPropertyValue_InContainer(E, Index);
			return E;
		}
		UMaterialExpressionConstant* C = AddPersonExpression<UMaterialExpressionConstant>(Material);
		C->R = Index == 0 || Index == 5 ? 1.f : 0.f;
		return C;
	}
	UMaterialExpression* PersonTexture(UMaterial* Material, const TCHAR* Name)
	{
		UMaterialExpressionTextureObjectParameter* T = AddPersonExpression<UMaterialExpressionTextureObjectParameter>(Material);
		T->ParameterName = Name;
		T->Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
		T->SamplerType = SAMPLERTYPE_Color;
		return T;
	}
#endif
}

struct AOsdsPeople::FJob
{
	OsdsPeoplePrivate::FPersonFiles People[OsdsPeoplePrivate::NumPeople];
	std::atomic<bool> bCancel{ false };
	/** Set last by the worker: from then on the rest belongs to the game thread. */
	std::atomic<bool> bDone{ false };
	bool bOk = false;
};

// ---- The rules

double OsdsPeople::HourShare(double Hour)
{
	const double H = FMath::Fmod(FMath::Fmod(Hour, 24.0) + 24.0, 24.0);
	static constexpr double At[25] = { 0.05, 0.03, 0.02, 0.01, 0.02, 0.05, 0.15, 0.35, 0.55, 0.5, 0.6, 0.85, 1.0, 0.95, 0.8, 0.8, 0.95, 1.0, 0.8, 0.6, 0.45, 0.3, 0.2, 0.1, 0.05 };
	const int32 I = FMath::Clamp(FMath::FloorToInt32(H), 0, 23);
	return FMath::Lerp(At[I], At[I + 1], H - I);
}

double OsdsPeople::VenueHourShare(double Hour)
{
	const double H = FMath::Fmod(FMath::Fmod(Hour, 24.0) + 24.0, 24.0);
	if (H < 6.0 || H >= 23.0) return 0.0;
	if (H < 8.0) return (H - 6.0) / 2.0;
	return H <= 20.0 ? 1.0 : (23.0 - H) / 3.0;
}

TArray<FVector2d> OsdsPeople::LoopWay(TConstArrayView<FVector2d> Out, TConstArrayView<FVector2d> Back, double& OutStepM)
{
	TArray<FVector2d> Ring(Out.GetData(), Out.Num());
	Ring.Append(Back.GetData(), Back.Num());
	TArray<FVector2d> Way;
	OutStepM = 1.0;
	if (Out.Num() < 2 || Back.Num() < 2) return Way;
	const FVector2d First = Ring[0]; // by value: adding an element of an array to itself is not allowed
	Ring.Add(First);
	// Steps with the length of a chord, not of the line: at a tight end that is what the feet do. The length that closes the ring is searched.
	auto Go = [&Ring](double StepM, TArray<FVector2d>* Put)
	{
		FVector2d P = Ring[0];
		double Steps = 0.0;
		if (Put) Put->Add(P);
		for (int32 i = 1; i < Ring.Num();)
		{
			// Where the ring leaves the circle round P.
			const FVector2d A = Ring[i - 1], D = Ring[i] - A;
			if (FVector2d::DistSquared(Ring[i], P) < StepM * StepM) { ++i; continue; }
			const FVector2d F = A - P;
			const double Aa = D.SizeSquared(), Bb = 2.0 * FVector2d::DotProduct(F, D), Cc = F.SizeSquared() - StepM * StepM;
			const double T = Aa > 1.0e-12 ? (-Bb + FMath::Sqrt(FMath::Max(0.0, Bb * Bb - 4.0 * Aa * Cc))) / (2.0 * Aa) : 1.0;
			P = A + D * FMath::Clamp(T, 0.0, 1.0);
			Steps += 1.0;
			if (Put) Put->Add(P);
			if (Steps > 2000.0) break;
		}
		return Steps + FVector2d::Distance(P, Ring.Last()) / StepM;
	};
	const double Want = FMath::RoundToDouble(Go(1.0, nullptr));
	if (Want < 8.0) return Way;
	double Lo = 0.8, Hi = 1.25;
	for (int32 k = 0; k < 40; ++k)
	{
		const double Mid = 0.5 * (Lo + Hi);
		(Go(Mid, nullptr) > Want ? Lo : Hi) = Mid;
	}
	OutStepM = Hi;
	Go(Hi, &Way);
	if (FVector2d::Distance(Way.Last(), First) > 0.5 * Hi) Way.Add(First); else Way.Last() = First;
	return Way;
}

double OsdsPeople::RainShare(double MmPerH)
{
	// Light rain is up to 2.5 mm/h, heavy rain over 7.6 (American Meteorological Society, Glossary of Meteorology).
	if (MmPerH <= 0.0) return 1.0;
	if (MmPerH > 7.6) return 0.0;
	return MmPerH <= 2.5 ? 0.6 : 0.25;
}

double OsdsPeople::PlaceShare(const FString& Place)
{
	return Place == TEXT("downtown") ? 1.0 : Place == TEXT("main_street") ? 0.7 : Place == TEXT("strip") ? 0.2 : Place == TEXT("suburb") ? 0.05 : 0.0;
}

bool OsdsPeople::InCarReach(const FVector2d& PersonM, const FVector2d& CarM, const FVector2d& VelocityMps)
{
	constexpr double AheadS = 0.6, WideM = 2.2; // half a car, and room
	const FVector2d Way = VelocityMps * AheadS;
	const double Len2 = Way.SizeSquared();
	const double T = Len2 > 1e-6 ? FMath::Clamp(FVector2d::DotProduct(PersonM - CarM, Way) / Len2, 0.0, 1.0) : 0.0;
	return FVector2d::DistSquared(PersonM, CarM + Way * T) < WideM * WideM;
}

bool OsdsPeople::MayAppear(double DistM, bool bInView, bool bFresh)
{
	if (DistM > DrawM) return false;
	return bFresh || DistM >= AppearM || (!bInView && DistM > 8.0);
}

bool OsdsPeople::IsOn() { return CVarPeople.GetValueOnAnyThread() != 0; }

// ---- The material

FString AOsdsPeople::MaterialPath() { return TEXT("/Game/World/Materials/M_OsdsPerson.M_OsdsPerson"); }

UMaterial* AOsdsPeople::BuildMaterial(UObject* Outer, FName Name, EObjectFlags Flags)
{
#if WITH_EDITOR
	using namespace OsdsPeoplePrivate;
	UMaterial* Material = NewObject<UMaterial>(Outer, Name, Flags);
	Material->BlendMode = BLEND_Masked; // only for the fade
	Material->OpacityMaskClipValue = 0.5f;
	Material->bTangentSpaceNormal = false;
	Material->SetUsageByFlag(MATUSAGE_InstancedStaticMeshes, true);

	// The vertex's place now, from the sheets, less where it stands. Data 1: the movement (1 cheer, 2 clap, 3 walk),
	// 2 its start, 3 how often a second, 4 how much of it over plain standing. Standing people shift their weight a little.
	// Movement 4 is a step any way (data 7) with the legs of the standing model; data 6 turns the head (OsdsBendShader.h).
	UMaterialExpressionCustom* Move = AddPersonExpression<UMaterialExpressionCustom>(Material);
	Move->Description = TEXT("OSDS person movement");
	Move->OutputType = CMOT_Float3;
	Move->Inputs.Reset();
	Move->Code = TEXT(OSDS_BEND_HLSL) TEXT(R"HLSL(
float u = (floor(UV1.x + 0.5) + 64.0 * floor(UV1.y + 0.5) + 0.5) / max(Columns, 1.0);
float3 stillN = Texture2DSampleLevel(NrmSheet, NrmSheetSampler, float2(u, 96.5 / 97.0), 0.0).xyz * 2.0 - 1.0;
float a = 6.2831853 * (T * 0.13 + Shade * 37.0);
float h = saturate(LP.z / 180.0);
float3 off = float3(0.9 * sin(a), 1.6 * sin(0.5 * a + 1.7), 0.0) * h * h;
off.z += 0.3 * sin(1.9 * a) * smoothstep(0.6, 0.85, h);
Nrm = stillN;
float head = HeadYaw;
if (Weight > 0.001 && Loop < 3.5)
{
	if (Loop < 2.5) head *= 1.0 - Weight; // arms up beside the head
	float r = frac(T * Rate + Start) * 32.0;
	float r0 = min(floor(r), 31.0), r1 = r0 > 30.5 ? 0.0 : r0 + 1.0, first = 32.0 * floor(clamp(Loop, 1.0, 3.0) - 0.5) + 0.5;
	float2 a0 = float2(u, (first + r0) / 97.0), a1 = float2(u, (first + r1) / 97.0);
	float3 p = lerp(Texture2DSampleLevel(PosSheet, PosSheetSampler, a0, 0.0).xyz, Texture2DSampleLevel(PosSheet, PosSheetSampler, a1, 0.0).xyz, r - r0);
	float3 n = lerp(Texture2DSampleLevel(NrmSheet, NrmSheetSampler, a0, 0.0).xyz, Texture2DSampleLevel(NrmSheet, NrmSheetSampler, a1, 0.0).xyz, r - r0) * 2.0 - 1.0;
	off = lerp(off, p - LP, Weight);
	Nrm = lerp(stillN, n, Weight);
}
float legs = Loop > 3.5 ? Weight : 0.0;
if (legs > 0.001 || abs(head) > 0.001)
{
	float2 neck = float2(0.845, 0.035) * HeightCm;
	off = Bd.At(LP + off, float4(0.53 * HeightCm, 0.39 * HeightCm, 0.0, 0.0), float4(1000.0, 0.38, 6.0, 0.0), neck, 6.2831853 * frac(T * Rate + Start), legs, MoveYaw, head) - LP;
	float turn = head * Bd.E((LP.z - neck.x) / neck.y), c = cos(turn), s = sin(turn);
	Nrm = float3(Nrm.x * c - Nrm.y * s, Nrm.x * s + Nrm.y * c, Nrm.z);
}
return off;
)HLSL");
	Move->AdditionalOutputs.Add({ FName(TEXT("Nrm")), CMOT_Float3 });
	UMaterialExpressionTextureCoordinate* UV1 = AddPersonExpression<UMaterialExpressionTextureCoordinate>(Material);
	UV1->CoordinateIndex = 1;
	UMaterialExpressionScalarParameter* Columns = AddPersonExpression<UMaterialExpressionScalarParameter>(Material);
	Columns->ParameterName = TEXT("Columns");
	Columns->DefaultValue = 1.f;
	AddPersonInput(Move, TEXT("UV1"), UV1);
	AddPersonInput(Move, TEXT("Columns"), Columns);
	AddPersonInput(Move, TEXT("PosSheet"), PersonTexture(Material, TEXT("PosSheet")));
	AddPersonInput(Move, TEXT("NrmSheet"), PersonTexture(Material, TEXT("NrmSheet")));
	AddPersonInput(Move, TEXT("LP"), AddPersonExpression<UMaterialExpressionLocalPosition>(Material));
	AddPersonInput(Move, TEXT("T"), AddPersonExpression<UMaterialExpressionTime>(Material));
	AddPersonInput(Move, TEXT("Loop"), PersonNumber(Material, 1u));
	AddPersonInput(Move, TEXT("Start"), PersonNumber(Material, 2u));
	AddPersonInput(Move, TEXT("Rate"), PersonNumber(Material, 3u));
	AddPersonInput(Move, TEXT("Weight"), PersonNumber(Material, 4u));
	AddPersonInput(Move, TEXT("Shade"), PersonNumber(Material, 5u));
	AddPersonInput(Move, TEXT("HeadYaw"), PersonNumber(Material, 6u));
	AddPersonInput(Move, TEXT("MoveYaw"), PersonNumber(Material, 7u));
	UMaterialExpressionScalarParameter* Height = AddPersonExpression<UMaterialExpressionScalarParameter>(Material);
	Height->ParameterName = TEXT("HeightCm");
	Height->DefaultValue = 175.f;
	AddPersonInput(Move, TEXT("HeightCm"), Height);
	Move->RebuildOutputs();
	UMaterialExpressionTransform* Off = AddPersonExpression<UMaterialExpressionTransform>(Material);
	Off->TransformSourceType = TRANSFORMSOURCE_Local;
	Off->TransformType = TRANSFORM_World;
	Off->Input.Connect(0, Move);
	Material->MaxWorldPositionOffsetDisplacement = ReachCm * UE_SQRT_2 * 1.05f; // turned with the person, on the world's axes
	Material->GetEditorOnlyData()->WorldPositionOffset.Connect(0, Off);
	UMaterialExpressionTransform* NrmWorld = AddPersonExpression<UMaterialExpressionTransform>(Material);
	NrmWorld->TransformSourceType = TRANSFORMSOURCE_Local;
	NrmWorld->TransformType = TRANSFORM_World;
	NrmWorld->Input.Connect(1, Move);
	UMaterialExpressionVertexInterpolator* PerVertex = AddPersonExpression<UMaterialExpressionVertexInterpolator>(Material);
	PerVertex->Input.Connect(0, NrmWorld);
	Material->GetEditorOnlyData()->Normal.Connect(0, PerVertex);

	// Data 0: how much of the person shows (the trees' dither), 5: a little lighter or darker.
	UMaterialExpressionCustom* Look = AddPersonExpression<UMaterialExpressionCustom>(Material);
	Look->Description = TEXT("OSDS person");
	Look->OutputType = CMOT_Float3;
	Look->Inputs.Reset();
	Look->Code = TEXT(R"HLSL(
float2 sp = Parameters.SvPosition.xy + float2(View.StateFrameIndexMod8 * 7.0, View.StateFrameIndexMod8 * 3.0);
float n = frac(52.9829189 * frac(dot(sp, float2(0.06711056, 0.00583715))));
Mask = n < Fade ? 1.0 : 0.0;
return Texture2DSample(Base, BaseSampler, UV).rgb * Shade;
)HLSL");
	Look->AdditionalOutputs.Add({ FName(TEXT("Mask")), CMOT_Float1 });
	AddPersonInput(Look, TEXT("UV"), AddPersonExpression<UMaterialExpressionTextureCoordinate>(Material));
	AddPersonInput(Look, TEXT("Base"), PersonTexture(Material, TEXT("Base")));
	AddPersonInput(Look, TEXT("Fade"), PersonNumber(Material, 0u));
	AddPersonInput(Look, TEXT("Shade"), PersonNumber(Material, 5u));
	Look->RebuildOutputs();
	Material->GetEditorOnlyData()->BaseColor.Connect(0, Look);
	Material->GetEditorOnlyData()->OpacityMask.Connect(1, Look);
	UMaterialExpressionConstant* Rough = AddPersonExpression<UMaterialExpressionConstant>(Material);
	Rough->R = 0.8f;
	Material->GetEditorOnlyData()->Roughness.Connect(0, Rough);
	UMaterialExpressionConstant* Spec = AddPersonExpression<UMaterialExpressionConstant>(Material);
	Spec->R = 0.35f; // cloth, for the most part (estimate)
	Material->GetEditorOnlyData()->Specular.Connect(0, Spec);
	Material->PreEditChange(nullptr);
	OsdsShaderSafety::PatchForRayTracing(Material);
	Material->PostEditChange();
	return Material;
#else
	return nullptr;
#endif
}

// ---- In the game

AOsdsPeople::AOsdsPeople()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent->SetMobility(EComponentMobility::Movable);
}

void AOsdsPeople::EndPlay(const EEndPlayReason::Type Reason)
{
	if (Job.IsValid()) Job->bCancel = true; // the worker holds its own reference
	if (AOsdsWorldStreamer* Stream = Streamer.Get()) Stream->OnRebased.Remove(RebaseHandle);
	Super::EndPlay(Reason);
}

bool AOsdsPeople::InstallNext()
{
	OSDS_HITCH_SCOPE("people: one part");
	using namespace OsdsPeoplePrivate;
	const int32 Person = Installed / (Levels + 1), Step = Installed % (Levels + 1);
	FPersonFiles& From = Job->People[Person];
	++Installed;
	if (Step == Levels)
	{
		UTexture2D* Base = UOsdsWorldResources::CreateTextureFromMips(this, NAME_None, MoveTemp(From.Mips), From.W, From.H, true, true);
		if (!Base) return false;
		Textures.Add(Base);
		for (int32 L = 0; L < Levels; ++L)
		{
			if (UMaterialInstanceDynamic* Mid = Cast<UMaterialInstanceDynamic>(Parts[Person * Buckets + L]->GetMaterial(0))) Mid->SetTextureParameterValue(TEXT("Base"), Base);
		}
		return true;
	}
	FLevel& L = From.Level[Step];
	const int32 Columns = L.Positions.Num();
	UStaticMesh* Mesh = BuildPersonMesh(L);
	UTexture2D* Pos = MakeSheet(L.Pos, Columns, PF_FloatRGBA);
	UTexture2D* Nrm = MakeSheet(L.Nrm, Columns, PF_B8G8R8A8);
	if (!Mesh || !Pos || !Nrm) return false;
	Textures.Add(Pos);
	Textures.Add(Nrm);
	UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(Material, this);
	Mid->SetTextureParameterValue(TEXT("PosSheet"), Pos);
	Mid->SetTextureParameterValue(TEXT("NrmSheet"), Nrm);
	Mid->SetScalarParameterValue(TEXT("Columns"), static_cast<float>(Columns));
	Mid->SetScalarParameterValue(TEXT("HeightCm"), From.HeightM * 100.f);
	// The far model twice: with a shadow and without, as a shadow is a component's and not an instance's.
	for (int32 k = 0; k < (Step == 0 ? 1 : 2); ++k)
	{
		UInstancedStaticMeshComponent* C = NewObject<UInstancedStaticMeshComponent>(this);
		C->SetMobility(EComponentMobility::Movable);
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetGenerateOverlapEvents(false);
		C->SetCanEverAffectNavigation(false);
		C->SetNumCustomDataFloats(NumData);
		C->SetHasPerInstancePrevTransforms(true); // motion vectors for those who walk
		C->bAffectDistanceFieldLighting = false;
		C->bAffectDynamicIndirectLighting = false;
		C->bVisibleInRayTracing = false;
		C->SetCastShadow(k == 0);
		C->SetStaticMesh(Mesh);
		C->SetMaterial(0, Mid);
		C->SetupAttachment(RootComponent);
		C->RegisterComponent();
		Parts.Add(C);
	}
	L = FLevel();
	return true;
}

bool AOsdsPeople::Load(bool bLoadingScreen)
{
	using namespace OsdsPeoplePrivate;
	if (bReady || bFailed) return bReady;
	if (!Material)
	{
#if WITH_EDITOR
		Material = BuildMaterial(this, TEXT("M_OsdsPerson"), RF_Transient);
#else
		Material = LoadObject<UMaterialInterface>(nullptr, *MaterialPath(), nullptr, LOAD_NoWarn | LOAD_Quiet);
#endif
		if (!Material)
		{
			bFailed = true;
			UE_LOG(LogOsdsPeople, Error, TEXT("No material for people (run the OsdsBuildWorldMaterials commandlet)"));
			return false;
		}
	}
	if (!Job.IsValid())
	{
		// A worker may use this module but not load it.
		FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
		Job = MakeShared<FJob, ESPMode::ThreadSafe>();
		const FString Folder = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), TEXT("data/art/people")));
		Async(EAsyncExecution::ThreadPool, [Work = Job, Folder]()
		{
			bool bOk = true;
			for (int32 i = 0; i < NumPeople && bOk && !Work->bCancel; ++i) bOk = ReadPerson(FPaths::Combine(Folder, PeopleNames[i]), Work->People[i]);
			Work->bOk = bOk;
			Work->bDone = true;
		});
		return false;
	}
	if (!Job->bDone) return false;
	bFailed = !Job->bOk;
	// One part a frame while driving; behind the loading screen a few.
	const double Start = FPlatformTime::Seconds();
	while (!bFailed && Installed < NumPeople * (Levels + 1))
	{
		bFailed = !InstallNext();
		if (!bLoadingScreen || FPlatformTime::Seconds() - Start > 0.006) break;
	}
	if (bFailed)
	{
		UE_LOG(LogOsdsPeople, Warning, TEXT("The people in data/art/people could not be read: none are shown"));
		return false;
	}
	bReady = Installed == NumPeople * (Levels + 1);
	if (bReady) UE_LOG(LogOsdsPeople, Display, TEXT("%d people are ready"), NumPeople);
	return bReady;
}

UInstancedStaticMeshComponent* AOsdsPeople::Part(const FShown& P) const
{
	return Parts[P.Model * OsdsPeoplePrivate::Buckets + P.Level];
}

void AOsdsPeople::Add(FShown& P)
{
	if (P.At.GetScale3D().X != P.Scale) P.At = FTransform(FRotator(0.0, P.YawDeg, 0.0), P.FeetCm, FVector(P.Scale));
	P.Was = P.At;
	P.bMovedLast = false;
	P.Id = Part(P)->AddInstanceById(P.At);
	Part(P)->SetPreviousTransformById(P.Id, P.At);
	Draw(P);
}

/** Its numbers, and its place when that is new: where it was a frame ago goes with it, and once more when it has stopped. */
void AOsdsPeople::Draw(FShown& P)
{
	using namespace OsdsPeoplePrivate;
	UInstancedStaticMeshComponent* C = Part(P);
	const bool bMoved = !P.At.Equals(P.Was, 0.0001);
	if (bMoved || P.bMovedLast)
	{
		C->UpdateInstanceTransformById(P.Id, P.At);
		C->SetPreviousTransformById(P.Id, P.Was);
	}
	P.bMovedLast = bMoved;
	P.Was = P.At;
	const float Data[NumData] = { P.Fade * P.Show, P.Loop, P.Phase, P.Rate, P.Weight, P.Shade, P.HeadYaw, P.MoveYaw };
	C->SetCustomDataById(P.Id, TArrayView<const float>(Data, NumData));
}

/** Somebody on the same way walks or stands right in front of it. */
bool AOsdsPeople::IsBehindOne(const FShown& P) const
{
	const double RoundCm = P.StepCm * (P.PathCm.Num() - 1);
	for (const FShown& Q : Shown)
	{
		if (Q.Key == P.Key || !Q.bLoop || Q.bAway || Q.Key.X != P.Key.X || Q.Key.Y != P.Key.Y || Q.PathCm.Num() != P.PathCm.Num() || Q.PathCm[0] != P.PathCm[0]) continue;
		const double Ahead = FMath::Fmod(Q.AlongCm - P.AlongCm + RoundCm, RoundCm);
		// Two at one point: the one with the higher number waits.
		if (Ahead < 100.0 * OsdsPeople::BehindM && (Ahead > 0.0 || P.Key.Z > Q.Key.Z)) return true;
	}
	return false;
}

/** Along its way, by itself. */
void AOsdsPeople::Walk(FShown& P, float Dt, double Now)
{
	P.PauseS -= Dt;
	// Turning round is done standing.
	const float Turn = FMath::Abs(FMath::FindDeltaAngleDegrees(P.YawDeg, P.WantYawDeg));
	const bool bGo = P.PauseS <= 0.0 && Turn < 50.f && !(P.bLoop && IsBehindOne(P));
	// On the spot it turns with short steps (movement 4), as a turn on still feet looks like a doll on a disc.
	const bool bSteps = !bGo && P.PauseS < 1.6 && Turn > 2.f;
	if (P.Loop == 4.f || (bSteps && P.Weight <= 0.f))
	{
		P.Weight = FMath::FInterpConstantTo(P.Weight, bSteps ? 0.45f : 0.f, Dt, 3.f);
		if (P.Loop != 4.f) { P.Loop = 4.f; P.OwnPhase = P.Phase; P.Phase = 0.f; P.Rate = 1.5f; P.MoveYaw = 0.f; }
		if (bSteps) P.YawDeg = FMath::FixedTurn(P.YawDeg, P.WantYawDeg, 120.f * Dt);
		else if (P.Weight <= 0.f) { P.Loop = 3.f; P.Phase = P.OwnPhase; P.Rate = P.OwnRate; }
		P.At = FTransform(FRotator(0.0, P.YawDeg, 0.0), P.FeetCm, FVector(P.Scale));
		return;
	}
	P.Weight = FMath::FInterpConstantTo(P.Weight, bGo ? 1.f : 0.f, Dt, 2.5f);
	const OsdsPeoplePrivate::FPersonFiles& Files = Job->People[P.Model];
	P.AlongCm += P.Way * P.Weight * 100.0 * Files.WalkMps * P.Scale * P.Rate * Files.Seconds[2] * Dt;
	const double End = P.StepCm * (P.PathCm.Num() - 1);
	if (P.bLoop) P.AlongCm = FMath::Fmod(P.AlongCm + End, End);
	else if ((P.Way > 0 && P.AlongCm >= End) || (P.Way < 0 && P.AlongCm <= 0.0))
	{
		P.Way = -P.Way;
		P.PauseS = 3.0 + 5.0 * OsdsPeoplePrivate::UnitOf(static_cast<uint32>(P.Key.Z) * 7u + static_cast<uint32>(Now));
	}
	P.AlongCm = FMath::Clamp(P.AlongCm, 0.0, End);
	const double Step = P.AlongCm / P.StepCm;
	const int32 K = FMath::Clamp(FMath::FloorToInt(Step), 0, P.PathCm.Num() - 2);
	const FVector3f Q0 = P.PathCm[K], Q1 = P.PathCm[K + 1];
	if (P.Weight > 0.5f) P.OffCm = FMath::VInterpConstantTo(P.OffCm, FVector::ZeroVector, Dt, 30.f);
	P.FeetCm = P.TileCm + FVector(FMath::Lerp(Q0, Q1, static_cast<float>(Step - K))) + P.OffCm;
	P.WantYawDeg = FMath::RadiansToDegrees(FMath::Atan2((Q1.Y - Q0.Y) * P.Way, (Q1.X - Q0.X) * P.Way));
	if (P.bLoop && Step - K > 0.5)
	{
		// It turns into the next step while it still makes this one.
		const FVector3f Q2 = P.PathCm[K + 2 < P.PathCm.Num() ? K + 2 : 1];
		const float Next = FMath::RadiansToDegrees(FMath::Atan2(Q2.Y - Q1.Y, Q2.X - Q1.X));
		P.WantYawDeg += FMath::FindDeltaAngleDegrees(P.WantYawDeg, Next) * static_cast<float>(Step - K - 0.5);
	}
	if (P.Weight > 0.5f) P.YawDeg = FMath::FixedTurn(P.YawDeg, P.WantYawDeg, (P.bLoop ? 240.f : 90.f) * Dt);
	P.At = FTransform(FRotator(0.0, P.YawDeg, 0.0), P.FeetCm, FVector(P.Scale));
}

void AOsdsPeople::Join(FShown& P, AOsdsLife& Mind)
{
	const FVector Corner = GetActorLocation() + P.TileCm;
	const bool bWalks = P.PathCm.Num() > 1;
	if (bWalks) P.Point = FMath::Clamp(FMath::RoundToInt(P.AlongCm / P.StepCm), 0, P.PathRooms.Num() - 1);
	const bool bRoom = !bWalks || P.PathRooms.IsValidIndex(P.Point);
	OsdsBeings::FSpawn S;
	S.Kind = P.bStreet ? OsdsBeings::EKind::Person : OsdsBeings::EKind::Crowd;
	S.Legs = OsdsBeings::ELegs::Moving;
	S.bFenced = !P.bStreet;
	if (bRoom && !P.bStand) S.Room = Mind.RoomAt(bWalks ? P.PathRooms[P.Point].Room : P.Room.Room, Corner, 0.25, P.bStreet ? Trees.Get() : nullptr);
	else S.Room.Home = Mind.ToBrain(GetActorLocation() + P.FeetCm);
	S.Yaw = FMath::DegreesToRadians(P.YawDeg);
	S.RadiusM = 0.25;
	S.WalkMps = Job->People[P.Model].WalkMps * P.Scale;
	S.Seed = P.Seed;
	S.Z = Mind.ZToBrain(GetActorLocation().Z + P.FeetCm.Z);
	P.Being = Mind.Brain().Add(S);
	P.bAway = false;
	if (bWalks) P.Room.Room = S.Room; // on the brain's ground, unlike a standing person's
}

/** The brain was switched off: back to its place and its own movement. */
void AOsdsPeople::Leave(FShown& P)
{
	if (AOsdsLife* Mind = Life.Get()) Mind->Brain().Remove(P.Being);
	P.Being = INDEX_NONE;
	P.bAway = false;
	P.OffCm = FVector::ZeroVector;
	P.HeadYaw = P.MoveYaw = 0.f;
	P.Show = 1.f;
	P.Loop = P.OwnLoop;
	P.Rate = P.OwnRate;
	P.Weight = P.OwnWeight;
	if (P.PathCm.Num() > 1) return; // Walk puts it on its way
	P.FeetCm = P.HomeCm;
	P.YawDeg = P.HomeYawDeg;
	P.At = P.Was = FTransform(FRotator(0.0, P.YawDeg, 0.0), P.FeetCm, FVector(P.Scale));
	P.bMovedLast = true;
}

/** As its mind has it now. */
void AOsdsPeople::Follow(FShown& P, AOsdsLife& Mind, float Dt, double Now)
{
	const OsdsBeings::FLook& L = Mind.Brain().Get(P.Being);
	const OsdsPeoplePrivate::FPersonFiles& Files = Job->People[P.Model];
	const FVector Here = GetActorLocation();
	const bool bWalks = P.PathCm.Num() > 1;
	P.HeadYaw = L.HeadYaw;
	P.MoveYaw = L.MoveYaw;
	P.Show = L.Show;
	if (bWalks && Mind.Brain().IsFree(P.Being))
	{
		if (P.bAway)
		{
			// On again from the point it left, with whatever it is off it.
			P.bAway = false;
			P.AlongCm = P.StepCm * P.Point;
			P.OffCm = P.FeetCm - (P.TileCm + FVector(P.PathCm[P.Point]));
			P.PauseS = 0.5;
			if (P.Loop != 3.f) { P.Loop = 3.f; P.Weight = 0.f; }
			P.Rate = P.OwnRate;
		}
		if (P.PauseS <= 0.0 && Mind.Brain().IsCarAt(P.Being, Mind.ToBrain(Here + P.FeetCm) + OsdsBeings::Heading(FMath::DegreesToRadians(P.WantYawDeg))))
		{
			if (!P.bLoop) P.Way = -P.Way; // a car stands on the sidewalk: the other way, then; on a round way it waits
			P.PauseS = 1.8;
		}
		Walk(P, Dt, Now);
		const int32 Point = FMath::Clamp(FMath::RoundToInt(P.AlongCm / P.StepCm), 0, P.PathCm.Num() - 1);
		if (Point != P.Point && P.PathRooms.IsValidIndex(Point))
		{
			P.Point = Point;
			P.Room.Room = Mind.RoomAt(P.PathRooms[Point].Room, Here + P.TileCm, 0.25, Trees.Get());
		}
		Mind.Brain().Carry(P.Being, P.Room.Room, Mind.ToBrain(Here + P.FeetCm), FMath::DegreesToRadians(P.YawDeg), Mind.ZToBrain(Here.Z + P.FeetCm.Z));
		return;
	}
	P.bAway |= bWalks;

	// Where it stands: its ground is one plane round its place (OsdsBeingRooms).
	const FVector Home = bWalks ? P.TileCm + FVector(P.PathCm[FMath::Clamp(P.Point, 0, P.PathCm.Num() - 1)]) : P.HomeCm;
	const FVector2f Slope = !bWalks ? P.Room.Slope : P.PathRooms.IsValidIndex(P.Point) ? P.PathRooms[P.Point].Slope : FVector2f::ZeroVector;
	const FVector2D World = Mind.FromBrain(L.P);
	P.FeetCm.X = World.X - Here.X;
	P.FeetCm.Y = World.Y - Here.Y;
	P.FeetCm.Z = Home.Z + (P.FeetCm.X - Home.X) * Slope.X + (P.FeetCm.Y - Home.Y) * Slope.Y;
	P.YawDeg = FMath::RadiansToDegrees(L.Yaw);

	// Which movement, and how much of it: one goes before the next comes.
	const float Want = L.Pose == OsdsBeings::EPose::Clap ? 2.f : L.Pose == OsdsBeings::EPose::Walk ? 3.f : L.Pose != OsdsBeings::EPose::Stand ? 1.f : L.Stride > 0.f ? 4.f : 0.f;
	if (P.Loop != Want)
	{
		P.Weight = Want == 0.f || P.Loop == 0.f ? FMath::FInterpConstantTo(P.Weight, 0.f, Dt, 3.f) : FMath::FInterpConstantTo(P.Weight, 0.f, Dt, 8.f);
		if (P.Weight <= 0.f)
		{
			P.Loop = Want;
			if (Want == 1.f || Want == 2.f)
			{
				P.Rate = (0.9f + 0.2f * static_cast<float>(OsdsPeoplePrivate::UnitOf(P.Seed + 8u))) / FMath::Max(Files.Seconds[FMath::RoundToInt(Want) - 1], 0.3f);
				P.Phase = static_cast<float>(OsdsPeoplePrivate::UnitOf(P.Seed + 3u));
			}
			else P.Phase = P.Rate = 0.f;
		}
	}
	if (P.Loop == Want && Want > 0.f) P.Weight = Want == 4.f ? L.Stride : FMath::FInterpConstantTo(P.Weight, 1.f, Dt, Want == 3.f ? 6.f : 3.f);
	if (P.Loop >= 3.f)
	{
		// The movement goes as fast as the ground: its phase goes on from where it is.
		const double StrideM = P.Loop == 3.f ? FMath::Max(Files.WalkMps * P.Scale * Files.Seconds[2], 0.5) : FMath::Lerp(0.5, 1.3, static_cast<double>(L.Stride)); // m a stride of the short steps (estimate)
		const double Rate = FMath::Min(L.SpeedMps / StrideM, 3.5);
		P.Phase = OsdsLife::LoopStart(FMath::Frac(FMath::Frac(Now * P.Rate) + P.Phase), Rate, Now);
		P.Rate = static_cast<float>(Rate);
	}
	FRotator Turn = OsdsLife::Turned(L);
	P.At = FTransform(Turn, P.FeetCm + FVector(0.0, 0.0, 100.0 * L.HopM + (P.Loop == 4.f ? L.BobM * 100.0 : 0.0)), FVector(P.Scale));
}

void AOsdsPeople::Take(int32 Index)
{
	if (Shown[Index].Being != INDEX_NONE)
	{
		if (AOsdsLife* Mind = Life.Get()) Mind->Brain().Remove(Shown[Index].Being);
	}
	Part(Shown[Index])->RemoveInstanceById(Shown[Index].Id);
	Shown.RemoveAtSwap(Index);
}

void AOsdsPeople::Clear()
{
	for (int32 i = Shown.Num() - 1; i >= 0; --i) Take(i);
}

void AOsdsPeople::Scan(const FVector& Eye, const FVector& Look, const FVector& CarCm, const FVector& CarVel)
{
	OSDS_HITCH_SCOPE("people: who shows");
	using namespace OsdsPeople;
	using namespace OsdsPeoplePrivate;
	AOsdsWorldStreamer* Stream = Streamer.Get();
	const double Now = GetWorld()->GetTimeSeconds();
	const bool bPending = Stream->IsStartPending();
	if (bPending || FVector::Dist2D(Eye, LastEye) > 15000.0) FreshUntilS = Now + 1.0; // a start, or the car was put somewhere else
	LastEye = Eye;
	const bool bFresh = Now < FreshUntilS;

	double Share = 1.0, VenueShare = 1.0;
	if (const UOsdsEnvironmentSubsystem* Subsystem = UOsdsEnvironmentSubsystem::Get(GetWorld()))
	{
		if (const AOsdsEnvironment* Environment = Subsystem->GetEnvironment())
		{
			const double Hour = Environment->GetLocalTime().GetTimeOfDay().GetTotalHours();
			const double Rain = RainShare(FOsdsWeather::RainRateMmPerH(Environment->GetWeather())) * (Environment->GetWeather().bSnowing ? 0.4 : 1.0);
			Share = HourShare(Hour) * Rain;
			VenueShare = VenueHourShare(Hour) * Rain;
		}
	}

	const FVector Here = GetActorLocation();
	const FVector2D Ahead = FVector2D(Look.X, Look.Y).GetSafeNormal();
	auto InView = [&](const FVector& WorldCm)
	{
		const FVector2D To = FVector2D(WorldCm.X - Eye.X, WorldCm.Y - Eye.Y);
		return FVector2D::DotProduct(To, Ahead) > 0.45 * To.Size();
	};
	struct FCandidate
	{
		FIntVector Key;
		const FOsdsPersonSpot* Spot;
		const AOsdsWorldTile* Tile;
		FVector WorldCm;
		double D = 0.0;
		bool bInView = false;
	};
	TArray<FCandidate> Street, Venue;
	TSet<FIntVector> Have;
	TSet<FIntPoint> Stand;
	for (const FShown& P : Shown) Have.Add(P.Key);
	const FIntPoint Middle = Stream->GetFrame().TileAtWorldCm(Eye);
	bool bAny = false;
	for (int32 dy = -1; dy <= 1; ++dy)
	for (int32 dx = -1; dx <= 1; ++dx)
	{
		const FIntPoint Id(Middle.X + dx, Middle.Y + dy);
		const AOsdsWorldTile* Tile = Stream->GetTile(Id);
		const FOsdsTileBuild* Build = Tile ? Tile->GetBuild() : nullptr;
		if (!Build) continue;
		Stand.Add(Id);
		bAny |= Build->PeopleSpots.Num() > 0;
		if ((Share <= 0.0 && VenueShare <= 0.0) || !bReady) continue;
		const FVector Corner = Tile->GetActorLocation();
		for (int32 s = 0; s < Build->PeopleSpots.Num(); ++s)
		{
			const FOsdsPersonSpot& Spot = Build->PeopleSpots[s];
			if (Spot.Rank >= Spot.Share * (Spot.Kind == EOsdsPersonSpot::Venue ? VenueShare : Share)) continue;
			FCandidate C{ FIntVector(Id.X, Id.Y, s), &Spot, Tile, Corner + Spot.LocationCm };
			C.D = FVector::Dist(C.WorldCm, Eye) * 0.01;
			if (C.D > DrawM || Have.Contains(C.Key)) continue;
			C.bInView = InView(C.WorldCm);
			if (!MayAppear(C.D, C.bInView, bFresh)) continue;
			const bool bVenue = Spot.Kind == EOsdsPersonSpot::Venue;
			(bVenue ? Venue : Street).Add(C);
		}
	}
	// Nobody to show anywhere near: nothing is loaded.
	if (!bReady)
	{
		if (bAny && FMath::Max(Share, VenueShare) > 0.0 && !Job.IsValid()) Load(bPending);
		return;
	}

	int32 Counts[2] = { 0, 0 }, Walkers = 0; // street, venue
	for (int32 i = Shown.Num() - 1; i >= 0; --i)
	{
		FShown& P = Shown[i];
		if (!Stand.Contains(FIntPoint(P.Key.X, P.Key.Y))) { Take(i); continue; }
		const FVector WorldCm = Here + P.FeetCm;
		const double D = FVector::Dist(WorldCm, Eye) * 0.01;
		if (D > DrawM + 40.0) { Take(i); continue; }
		if (D > DrawM + 8.0 || (P.bStreet ? Share : VenueShare) <= 0.0) P.bLeaving = true;
		if (P.bLeaving) continue;
		++Counts[P.bStreet ? 0 : 1];
		Walkers += P.PathCm.Num() > 1;
	}

	if (!Trees.IsValid()) if (TActorIterator<AOsdsTrees> It(GetWorld()); It) Trees = *It;
	int32 Room = bFresh ? MaxStreet + MaxVenue : 24; // new ones a scan
	for (TArray<FCandidate>* List : { &Street, &Venue })
	{
		const bool bStreet = List == &Street;
		const int32 Most = bStreet ? MaxStreet : MaxVenue;
		// By rank, so the same ones come back at the same place, spread out over the whole stand and not in a clump.
		List->Sort([](const FCandidate& A, const FCandidate& B) { return A.Spot->Rank != B.Spot->Rank ? A.Spot->Rank < B.Spot->Rank : A.Key.Z < B.Key.Z; });
		for (const FCandidate& C : *List)
		{
			if (Room <= 0) break;
			int32& Count = Counts[bStreet ? 0 : 1];
			if (Count >= Most)
			{
				if (!C.bInView) continue;
				// Full: somebody behind the camera makes room.
				int32 Behind = INDEX_NONE;
				double Far = 30.0;
				for (int32 i = 0; i < Shown.Num(); ++i)
				{
					if (Shown[i].bStreet != bStreet || Shown[i].bLeaving || InView(Here + Shown[i].FeetCm)) continue;
					const double D = FVector::Dist(Here + Shown[i].FeetCm, Eye) * 0.01;
					if (D > Far) { Far = D; Behind = i; }
				}
				if (Behind == INDEX_NONE) break;
				Walkers -= Shown[Behind].PathCm.Num() > 1;
				Take(Behind);
				--Count;
			}
			const FOsdsPersonSpot& Spot = *C.Spot;
			const bool bWalks = Spot.PathCm.Num() > 1;
			if (bWalks && Walkers >= MaxWalkers) continue;
			const FVector Corner = C.Tile->GetActorLocation();
			if (InCarReach(FVector2d(C.WorldCm.X, C.WorldCm.Y) * 0.01, FVector2d(CarCm.X, CarCm.Y) * 0.01, FVector2d(CarVel.X, CarVel.Y) * 0.01)) continue;
			if (bStreet)
			{
				// Not in the trunk of a tree the canopy map planted here (the tile's plan knows the rest).
				bool bBlocked = false;
				if (Trees.IsValid())
				{
					if (bWalks) bBlocked = Spot.PathCm.ContainsByPredicate([&](const FVector3f& Q) { return Trees->HasTrunkNear(Corner + FVector(Q), 45.0); });
					else bBlocked = Trees->HasTrunkNear(C.WorldCm, 35.0);
				}
				if (bBlocked) continue;
			}
			const uint32 H = Spot.Hash;
			FShown P;
			P.Key = C.Key;
			P.FeetCm = C.WorldCm - Here;
			P.TileCm = Corner - Here;
			P.YawDeg = P.WantYawDeg = Spot.YawDeg;
			P.Scale = static_cast<float>(0.96 + 0.07 * UnitOf(H + 1u));
			P.Shade = static_cast<float>(0.82 + 0.26 * UnitOf(H + 2u));
			P.Phase = static_cast<float>(UnitOf(H + 3u));
			P.Model = static_cast<int32>(MurmurFinalize32(H + 4u) % static_cast<uint32>(NumPeople));
			{
				// No twins side by side: the first model from its own on that nobody near by has.
				uint32 Near = 0;
				for (const FShown& Q : Shown) if (FVector::DistSquared2D(Q.FeetCm, P.FeetCm) < FMath::Square(TwinM * 100.0)) Near |= 1u << Q.Model;
				for (int32 k = 0; k < NumPeople && (Near >> P.Model & 1u); ++k) P.Model = (P.Model + 1) % NumPeople;
			}
			P.bStreet = bStreet;
			P.Fade = bFresh || !C.bInView ? 1.f : 0.f;
			const double Dice = UnitOf(H + 5u);
			int32 Loop = 0;
			if (bWalks)
			{
				Loop = 3;
				P.PathCm = Spot.PathCm;
				P.bLoop = P.PathCm[0] == P.PathCm.Last();
				P.StepCm = P.bLoop ? static_cast<float>(FVector3f::Dist2D(P.PathCm[0], P.PathCm[1])) : 100.f;
				int32 At = 0; // it starts at its own place on the way
				for (int32 k = 1; k < P.PathCm.Num(); ++k)
				{
					if (FVector::DistSquared2D(FVector(P.PathCm[k]), Spot.LocationCm) < FVector::DistSquared2D(FVector(P.PathCm[At]), Spot.LocationCm)) At = k;
				}
				P.AlongCm = P.StepCm * At;
				P.Way = P.bLoop || UnitOf(H + 7u) < 0.5 ? 1 : -1;
				P.Weight = 1.f;
			}
			else if (!bStreet)
			{
				Loop = Dice < 0.35 ? 1 : Dice < 0.6 ? 2 : 0;
				P.Weight = Loop > 0 ? 1.f : 0.f;
			}
			P.Loop = static_cast<float>(Loop);
			P.Rate = Loop > 0 ? static_cast<float>((0.9 + 0.2 * UnitOf(H + 8u)) / FMath::Max(Job->People[P.Model].Seconds[Loop - 1], 0.3f)) : 1.f;
			if (P.bLoop)
			{
				// All on one way go at one pace, so nobody walks through the one in front. People walk at 1.31 m/s outdoors on average
				// (meta-analysis); this is the fastest that suits every model's own loop (1.03 to 1.33 m/s) sped up by no more than a fifth.
				const FPersonFiles& Files = Job->People[P.Model];
				P.Rate = static_cast<float>(FMath::Clamp(LoopMps / FMath::Max(Files.WalkMps * P.Scale, 0.3), 0.85, 1.2) / FMath::Max(Files.Seconds[2], 0.3f));
			}
			if (bWalks)
			{
				const int32 K = FMath::Clamp(FMath::FloorToInt(P.AlongCm / P.StepCm), 0, P.PathCm.Num() - 2);
				const FVector3f Q0 = P.PathCm[K], Q1 = P.PathCm[K + 1];
				P.FeetCm = P.TileCm + FVector(FMath::Lerp(Q0, Q1, static_cast<float>(P.AlongCm / P.StepCm - K)));
				P.YawDeg = P.WantYawDeg = FMath::RadiansToDegrees(FMath::Atan2((Q1.Y - Q0.Y) * P.Way, (Q1.X - Q0.X) * P.Way));
				++Walkers;
			}
			P.Seed = H;
			P.HomeCm = P.FeetCm;
			P.HomeYawDeg = P.YawDeg;
			P.OwnLoop = P.Loop;
			P.OwnRate = P.Rate;
			P.OwnWeight = P.Weight;
			P.Room = bWalks ? FOsdsBeingRoom() : Spot.Room;
			P.PathRooms = Spot.PathRooms;
			P.bStand = Spot.bOnStand;
			if (Life.IsValid() && Life->IsAwake())
			{
				if (!bWalks) { P.Loop = 0.f; P.Weight = 0.f; } // it cheers when a car comes past
				Join(P, *Life);
			}
			Add(P);
			Shown.Add(MoveTemp(P));
			++Count;
			--Room;
		}
	}

	// The nearest few get the near model.
	TArray<TPair<double, int32>> Near;
	for (int32 i = 0; i < Shown.Num(); ++i)
	{
		const double D = FVector::Dist(Here + Shown[i].FeetCm, Eye) * 0.01;
		Near.Emplace(D, i);
	}
	Near.Sort([](const TPair<double, int32>& A, const TPair<double, int32>& B) { return A.Key < B.Key; });
	TArray<int32> Wants;
	Wants.Init(2, Shown.Num());
	const bool bFarShadows = CVarPeopleShadows.GetValueOnGameThread() != 0;
	for (int32 k = 0; k < FMath::Min(Near.Num(), MaxNear + MaxFarShadows); ++k)
	{
		const int32 i = Near[k].Value, Has = Shown[i].Level;
		if (k < MaxNear && Near[k].Key < NearM + (Has == 0 ? 4.0 : 0.0)) Wants[i] = 0;
		else if (bFarShadows && Near[k].Key < ShadowM + (Has == 1 ? 6.0 : 0.0)) Wants[i] = 1;
	}
	for (int32 i = 0; i < Shown.Num(); ++i)
	{
		FShown& P = Shown[i];
		const int32 Level = Wants[i];
		if (Level == P.Level) continue;
		Part(P)->RemoveInstanceById(P.Id);
		P.Level = Level;
		Add(P);
	}
}

void AOsdsPeople::Tick(float DeltaSeconds)
{
	OSDS_HITCH_SCOPE("tick: people");
	Super::Tick(DeltaSeconds);
	AOsdsWorldStreamer* Stream = Streamer.Get();
	if (!Stream || !Stream->GetFrame().IsValid() || !FApp::CanEverRender()) return;
	if (!RebaseHandle.IsValid())
	{
		RebaseHandle = Stream->OnRebased.AddWeakLambda(this, [this](const FVector& OffsetCm)
		{
			SetActorLocation(GetActorLocation() + OffsetCm, false, nullptr, ETeleportType::TeleportPhysics);
			if (LastEye.X < 1e29) LastEye += OffsetCm;
		});
	}
	if (!OsdsPeople::IsOn())
	{
		Clear();
		return;
	}
	FVector CarVel = FVector::ZeroVector;
	const FVector CarCm = Stream->CurrentFocus(CarVel);
	FVector Eye = CarCm, Look = FVector::ForwardVector;
	if (const APlayerController* Player = GetWorld()->GetFirstPlayerController(); Player && Player->PlayerCameraManager && !Stream->IsStartPending())
	{
		Eye = Player->PlayerCameraManager->GetCameraLocation();
		Look = Player->PlayerCameraManager->GetCameraRotation().Vector();
	}
	const double Now = GetWorld()->GetTimeSeconds();
#if !WITH_EDITOR
	// The material is read behind the loading screen, not at the first busy street.
	if (!Material && !bFailed && Stream->IsStartPending()) Material = LoadObject<UMaterialInterface>(nullptr, *MaterialPath(), nullptr, LOAD_NoWarn | LOAD_Quiet);
#endif
	// The parts come one a frame once they are wanted.
	if (!bReady && Job.IsValid()) Load(Stream->IsStartPending());
	if (Now >= NextScanS || Now < NextScanS - 1.0)
	{
		NextScanS = Now + 0.25;
		Scan(Eye, Look, CarCm, CarVel);
	}
	if (!bReady) return;

	const FVector Here = GetActorLocation();
	const float Dt = FMath::Min(DeltaSeconds, 0.1f);
	AOsdsLife* Mind = Life.IsValid() && Life->IsAwake() ? Life.Get() : nullptr;
	const FVector2d CarM = FVector2d(CarCm.X, CarCm.Y) * 0.01, VelM = FVector2d(CarVel.X, CarVel.Y) * 0.01;
	for (int32 i = Shown.Num() - 1; i >= 0; --i)
	{
		FShown& P = Shown[i];
		bool bChanged = P.bMovedLast;
		if (Mind && P.Being == INDEX_NONE)
		{
			Join(P, *Mind);
			P.Weight = FMath::Min(P.Weight, 0.99f); // what it did by itself ends
		}
		else if (!Mind && P.Being != INDEX_NONE) { Leave(P); bChanged = true; }
		if (!Mind && !P.bHurry && FMath::Abs(P.FeetCm.Z + Here.Z - CarCm.Z) < 400.0 && OsdsPeople::InCarReach(FVector2d(P.FeetCm.X + Here.X, P.FeetCm.Y + Here.Y) * 0.01, CarM, VelM))
		{
			P.bLeaving = P.bHurry = true;
		}
		const float Want = P.bLeaving ? 0.f : 1.f;
		if (P.Fade != Want)
		{
			P.Fade = FMath::FInterpConstantTo(P.Fade, Want, Dt, P.bHurry ? 8.f : 1.6f);
			bChanged = true;
			if (P.bLeaving && P.Fade <= 0.f) { Take(i); continue; }
		}
		if (P.Being != INDEX_NONE)
		{
			// Who stands and sees nothing new costs this one look.
			const bool bBlends = P.Loop != 0.f && P.Weight < 1.f;
			if (P.PathCm.Num() > 1 || bBlends || Mind->HasChanged(P.Being)) { Follow(P, *Mind, Dt, Now); bChanged = true; }
		}
		else if (P.PathCm.Num() > 1)
		{
			Walk(P, Dt, Now);
			bChanged = true;
		}
		if (bChanged) Draw(P);
	}
}
