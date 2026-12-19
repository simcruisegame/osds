// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsGrassField.h"
#include "World/OsdsGrass.h"
#include "OsdsGrassSeeds.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldTile.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsCellContext.h"
#include "World/OsdsHitch.h"
#include "World/OsdsTileData.h"
#include "World/OsdsWorldResources.h"
#include "Async/Async.h"
#include "Engine/Texture2D.h"
#include "Misc/Paths.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Rendering/OsdsShaderSafety.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsEnvironmentSubsystem.h"
#include "Environment/OsdsGraphics.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionCameraPositionWS.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionLocalPosition.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionTime.h"
#include "Materials/MaterialExpressionTransform.h"
#include "Materials/MaterialExpressionTransformPosition.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/App.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsGrass, Log, All);

namespace
{
	TAutoConsoleVariable<int32> CVarGrass(TEXT("osds.World.Grass"), 1, TEXT("1 (default): grass blades round the camera (OsdsGrass); 0: none."));
	TAutoConsoleVariable<int32> CVarGrassCards(TEXT("osds.World.GrassCards"), 1, TEXT("1 (default): field grass from the plant sheet; 0: plain blades. Read once at the start."));
	TAutoConsoleVariable<float> CVarGrassDensity(TEXT("osds.World.GrassDensity"), 1.0f, TEXT("Scales the grass tufts a square metre (0.25-2)."));
	TAutoConsoleVariable<float> CVarGrassBudgetMs(TEXT("osds.World.GrassBudgetMs"), 1.5f, TEXT("Game-thread milliseconds a frame for growing grass cells."));

	using namespace OsdsGrassSeeds;
	/** The tuft meshes' own heights (OsdsGrass::TuftMesh): the instance scale makes a kind's height from them. */
	constexpr float MeshHeightM[static_cast<int32>(OsdsGrass::EKind::Count)] = { 1.f, 0.08f, 0.70f, 0.60f, 0.35f };

	/**
	 * Tufts thin out with distance and grow wider instead (Ghost of Tsushima, GDC 2021): the same cover, fewer blades.
	 * The blade material holds the same curve (ThinCode): keep the two equal.
	 */
	constexpr double NearBladesM = 12.0, NearCardsM = 20.0;
	float Thin(double DistM, double NearM)
	{
		// Finish filling in before the foreground. Match the vertex shader below.
		const double D = FMath::Max(0.0, DistM / NearM - 0.15);
		return static_cast<float>(FMath::Max(0.012, 1.0 / (1.0 + D * D)));
	}

	/** The share of the full density a cell needs: that of its near edge (half a cell's diagonal nearer than its middle). */
	float CellShare(double CentreDistM, double NearerM, double NearM) { return Thin(FMath::Max(0.0, CentreDistM - 0.71 * CellM - NearerM), NearM); }

	/** A smooth value in 0..1 that varies over PeriodM metres of ground: patches. */
	float Patch(const FVector2d& WorldM, double PeriodM, uint32 Salt)
	{
		const FVector2d Q = WorldM / PeriodM;
		const int32 X = FMath::FloorToInt32(Q.X), Y = FMath::FloorToInt32(Q.Y);
		const float Fx = FMath::SmoothStep(0.f, 1.f, static_cast<float>(Q.X - X)), Fy = FMath::SmoothStep(0.f, 1.f, static_cast<float>(Q.Y - Y));
		auto At = [Salt](int32 I, int32 J) { return Unit(static_cast<uint32>(I) * 73856093u ^ static_cast<uint32>(J) * 19349663u ^ Salt); };
		return FMath::Lerp(FMath::Lerp(At(X, Y), At(X + 1, Y), Fx), FMath::Lerp(At(X, Y + 1), At(X + 1, Y + 1), Fx), Fy);
	}

#if WITH_EDITOR
	template <typename T>
	T* AddExpression(UMaterial* Material)
	{
		T* Expression = NewObject<T>(Material);
		Material->GetExpressionCollection().AddExpression(Expression);
		return Expression;
	}
	void AddInput(UMaterialExpressionCustom* Custom, const TCHAR* Name, UMaterialExpression* From, int32 Output = 0)
	{
		FCustomInput Input;
		Input.InputName = Name;
		Input.Input.Connect(Output, From);
		Custom->Inputs.Add(Input);
	}
	UMaterialExpression* ScalarParam(UMaterial* Material, const TCHAR* Name, float Default)
	{
		UMaterialExpressionScalarParameter* P = AddExpression<UMaterialExpressionScalarParameter>(Material);
		P->ParameterName = Name;
		P->DefaultValue = Default;
		return P;
	}
	/** The instance's colour (per-instance data 0-2), by name and reflection as AOsdsTrees does it. */
	UMaterialExpression* InstanceColour(UMaterial* Material)
	{
		if (UClass* Class = FindObject<UClass>(nullptr, TEXT("/Script/Engine.MaterialExpressionPerInstanceCustomData3Vector")))
		{
			UMaterialExpression* E = NewObject<UMaterialExpression>(Material, Class);
			Material->GetExpressionCollection().AddExpression(E);
			if (FStructProperty* P = FindFProperty<FStructProperty>(Class, TEXT("ConstDefaultValue"))) *P->ContainerPtrToValuePtr<FLinearColor>(E) = FLinearColor(0.06f, 0.1f, 0.03f);
			if (FUInt32Property* I = FindFProperty<FUInt32Property>(Class, TEXT("DataIndex"))) I->SetPropertyValue_InContainer(E, 0u);
			return E;
		}
		UMaterialExpressionConstant3Vector* C = AddExpression<UMaterialExpressionConstant3Vector>(Material);
		C->Constant = FLinearColor(0.06f, 0.1f, 0.03f);
		return C;
	}
	/** One of the instance's numbers: 3 its rank among its cell's tufts, 4 its cell on the plant sheet. */
	UMaterialExpression* InstanceNumber(UMaterial* Material, uint32 Index)
	{
		if (UClass* Class = FindObject<UClass>(nullptr, TEXT("/Script/Engine.MaterialExpressionPerInstanceCustomData")))
		{
			UMaterialExpression* E = NewObject<UMaterialExpression>(Material, Class);
			Material->GetExpressionCollection().AddExpression(E);
			if (FUInt32Property* I = FindFProperty<FUInt32Property>(Class, TEXT("DataIndex"))) I->SetPropertyValue_InContainer(E, Index);
			return E;
		}
		UMaterialExpressionConstant* C = AddExpression<UMaterialExpressionConstant>(Material);
		C->R = 0.f;
		return C;
	}
#endif
}

AOsdsGrassField::AOsdsGrassField()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

FString AOsdsGrassField::MaterialPath(bool bCards)
{
	return bCards ? TEXT("/Game/World/Materials/M_OsdsGrassCard.M_OsdsGrassCard") : TEXT("/Game/World/Materials/M_OsdsGrassBlade.M_OsdsGrassBlade");
}

UMaterial* AOsdsGrassField::BuildMaterial(UObject* Outer, FName Name, EObjectFlags Flags, bool bCards)
{
#if WITH_EDITOR
	UMaterial* Material = NewObject<UMaterial>(Outer, Name, Flags);
	Material->BlendMode = bCards ? BLEND_Masked : BLEND_Opaque;
	Material->OpacityMaskClipValue = 0.5f;
	Material->TwoSided = true;
	Material->SetShadingModel(MSM_TwoSidedFoliage);
	Material->SetUsageByFlag(MATUSAGE_InstancedStaticMeshes, true);
	// The blade: darker toward its root, where the tuft shades itself (a lawn's base is 0.3-0.5 of its tips in
	// photographs; estimate), light through it as through a leaf. Dry grass at the place's cured share is in the
	// instance colour. Roughness 0.7 and specular 0.3 (F0 ~0.024: a waxy leaf cuticle, IOR about 1.45; estimate).
	UMaterialExpressionCustom* Custom = AddExpression<UMaterialExpressionCustom>(Material);
	Custom->Inputs.Reset();
	Custom->OutputType = CMOT_Float3;
	Custom->Description = TEXT("OSDS grass blade");
	// The cards: a clump's cell on the plant sheet, each card the next version of the same row. The sheet holds albedo over
	// its row's mean (over 4), so the instance colour stays the mean. Coverage is sharpened to a pixel's width and grows a
	// quarter a mip, or far grass would thin away in the smaller mips.
	if (bCards) Custom->Code = TEXT(R"HLSL(
float card = floor(UV.x), u = UV.x - card, t = saturate(UV.y);
float row = floor(Cell * 0.25 + 0.01), ver = fmod(Cell + card + 0.01, 4.0);
float2 a = float2(floor(ver) + clamp(u, 0.01, 0.99), row + clamp(1.0 - t, 0.02, 0.995)) * 0.25;
float2 dx = float2(ddx(UV.x), -ddx(UV.y)) * 0.25, dy = float2(ddy(UV.x), -ddy(UV.y)) * 0.25;
float4 s = Texture2DSampleGrad(Plants, PlantsSampler, a, dx, dy);
float mip = max(0.0, log2(max(length(dx), length(dy)) * 2048.0 + 1e-6));
float cov = s.a * (1.0 + 0.25 * mip);
Mask = saturate((cov - 0.45) / max(fwidth(cov), 0.02) + 0.5);
float3 c = min(Col * s.rgb * 4.0, 0.75) * lerp(0.45, 1.08, pow(t, 0.6));
Sss = c * 0.5 * t;
Roughness = 0.75;
Nrm = float3(0.0, 0.0, Parameters.TwoSidedSign);
return c;
)HLSL");
	else Custom->Code = TEXT(R"HLSL(
float t = saturate(UV.y);
float base = lerp(0.38, 1.05, pow(t, 0.7));
Sss = Col * 0.55 * t;
Roughness = 0.7;
// The blades' normals lean to the sky; a two-sided surface turns them to the eye, which lit every blade seen from
// behind from below. Turned back.
Nrm = float3(0.0, 0.0, Parameters.TwoSidedSign);
return Col * base;
)HLSL");
	Custom->AdditionalOutputs.Add({ FName(TEXT("Sss")), CMOT_Float3 });
	Custom->AdditionalOutputs.Add({ FName(TEXT("Roughness")), CMOT_Float1 });
	Custom->AdditionalOutputs.Add({ FName(TEXT("Nrm")), CMOT_Float3 });
	AddInput(Custom, TEXT("UV"), AddExpression<UMaterialExpressionTextureCoordinate>(Material));
	AddInput(Custom, TEXT("Col"), InstanceColour(Material));
	if (bCards)
	{
		Custom->AdditionalOutputs.Add({ FName(TEXT("Mask")), CMOT_Float1 });
		UMaterialExpressionTextureObjectParameter* Plants = AddExpression<UMaterialExpressionTextureObjectParameter>(Material);
		Plants->ParameterName = TEXT("Plants");
		Plants->Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
		Plants->SamplerType = SAMPLERTYPE_Color;
		AddInput(Custom, TEXT("Plants"), Plants);
		AddInput(Custom, TEXT("Cell"), InstanceNumber(Material, 4u));
	}
	Custom->RebuildOutputs();
	Material->GetEditorOnlyData()->BaseColor.Connect(0, Custom);
	Material->GetEditorOnlyData()->SubsurfaceColor.Connect(1, Custom);
	Material->GetEditorOnlyData()->Roughness.Connect(2, Custom);
	if (bCards) Material->GetEditorOnlyData()->OpacityMask.Connect(4, Custom);
	UMaterialExpressionConstant* Spec = AddExpression<UMaterialExpressionConstant>(Material);
	Spec->R = bCards ? 0.1f : 0.3f; // a clump's leaves shade each other's shine: at 0.3 shaded grass went grey with sky (estimate)
	Material->GetEditorOnlyData()->Specular.Connect(0, Spec);
	Material->GetEditorOnlyData()->Normal.Connect(3, Custom);

	// Wind and the ring's edge. The blade bends with the square of its height (estimates for the look: about
	// 0.13 m of sway at a 0.7 m tip in a 5 m/s wind, never more than a third of the height), gusting out of step
	// from tuft to tuft; over the last 10 % of the kind's radius the tuft sinks into its root, so the ring never pops.
	UMaterialExpressionTransform* Rel = AddExpression<UMaterialExpressionTransform>(Material);
	Rel->TransformSourceType = TRANSFORMSOURCE_Local;
	Rel->TransformType = TRANSFORM_World;
	Rel->Input.Connect(0, AddExpression<UMaterialExpressionLocalPosition>(Material));
	UMaterialExpressionConstant3Vector* Zero = AddExpression<UMaterialExpressionConstant3Vector>(Material);
	Zero->Constant = FLinearColor::Black;
	UMaterialExpressionTransformPosition* Origin = AddExpression<UMaterialExpressionTransformPosition>(Material);
	Origin->TransformSourceType = TRANSFORMPOSSOURCE_Local;
	Origin->TransformType = TRANSFORMPOSSOURCE_World;
	Origin->Input.Connect(0, Zero);
	UMaterialExpressionVectorParameter* Wind = AddExpression<UMaterialExpressionVectorParameter>(Material);
	Wind->ParameterName = TEXT("TreeWind");
	Wind->DefaultValue = FLinearColor::Transparent;
	UMaterialExpressionCustom* Offset = AddExpression<UMaterialExpressionCustom>(Material);
	Offset->Description = TEXT("Grass wind and ring edge");
	Offset->OutputType = CMOT_Float3;
	Offset->Inputs.Reset();
	Offset->Code = TEXT(R"HLSL(
float z = max(Rel.z, 0.0) * 0.01;
float phase = dot(OriginWS.xy, float2(0.0131, 0.0173));
float gust = 0.62 + 0.28 * sin(T * 2.1 + phase) + 0.10 * sin(T * 4.7 - 1.3 * phase);
float bendM = min((0.07 * Wind.z + 0.02) * z * z / 0.49 * gust, 0.33 * z);
float2 dir = length(Wind.xy) > 0.01 ? Wind.xy : float2(0.7, 0.7);
float3 off = float3(dir * bendM, -0.35 * bendM * bendM / max(z, 0.01)) * 100.0;
float d = length(OriginWS.xy - Cam.xy) * 0.01;
// The share of the full density seen at this distance (Thin() in OsdsGrassField.cpp). Each tuft has its own rank
// 0-1: it grows out of the ground as the share passes its rank, so the grass thickens ahead with nothing popping in,
// and the tufts that stand far off are drawn wider to keep the same cover.
float rangeD = max(0.0, d / NearM - 0.15);
float share = max(0.012, 1.0 / (1.0 + rangeD * rangeD));
float grow = 1.0 - smoothstep(share, 1.22 * share, Rank);
float keep = grow * (1.0 - smoothstep(0.9 * RadiusM, RadiusM, d));
float spread = min(2.4, rsqrt(share));
return (off + float3(Rel.xy * (spread - 1.0), 0.0)) * keep - Rel * (1.0 - keep);
)HLSL");
	AddInput(Offset, TEXT("Rel"), Rel);
	AddInput(Offset, TEXT("OriginWS"), Origin);
	AddInput(Offset, TEXT("Cam"), AddExpression<UMaterialExpressionCameraPositionWS>(Material));
	AddInput(Offset, TEXT("T"), AddExpression<UMaterialExpressionTime>(Material));
	AddInput(Offset, TEXT("Wind"), Wind);
	AddInput(Offset, TEXT("NearM"), ScalarParam(Material, TEXT("NearM"), static_cast<float>(bCards ? NearCardsM : NearBladesM)));
	AddInput(Offset, TEXT("RadiusM"), ScalarParam(Material, TEXT("RadiusM"), 60.f));
	AddInput(Offset, TEXT("Rank"), InstanceNumber(Material, 3u));
	Offset->RebuildOutputs();
	Material->MaxWorldPositionOffsetDisplacement = 90.0f;
	Material->GetEditorOnlyData()->WorldPositionOffset.Connect(0, Offset);
	Material->PreEditChange(nullptr);
	OsdsShaderSafety::PatchForRayTracing(Material);
	Material->PostEditChange();
	return Material;
#else
	return nullptr;
#endif
}

bool AOsdsGrassField::EnsureMaterials()
{
	if (bMaterialsTried) return Materials.Num() == static_cast<int32>(OsdsGrass::EKind::Count);
	// The plant sheet is read off the game thread (2048 px: about a tenth of a second); no grass until it is here.
	if (!PlantSheet.IsValid())
	{
		PlantSheet = MakeShared<FPlantSheet, ESPMode::ThreadSafe>();
		Async(EAsyncExecution::ThreadPool, [Sheet = PlantSheet]()
		{
			TArray<FColor> Pixels;
			if (CVarGrassCards.GetValueOnAnyThread() != 0
				&& UOsdsWorldResources::DecodeImageFile(FPaths::Combine(OsdsTileData::RepositoryRoot(), TEXT("data/art/plants/grass-cards.png")), Pixels, Sheet->W, Sheet->H))
				UOsdsWorldResources::BuildMipChain(Pixels, Sheet->W, Sheet->H, true, Sheet->Mips);
			Sheet->bDone = true;
		});
	}
	if (!PlantSheet->bDone) return false;
	bMaterialsTried = true;
	UMaterialInterface* Base = nullptr;
	UMaterialInterface* Cards = nullptr;
	if (PlantSheet->Mips.Num() > 0) Plants = UOsdsWorldResources::CreateTextureFromMips(this, TEXT("T_OsdsPlantSheet"), MoveTemp(PlantSheet->Mips), PlantSheet->W, PlantSheet->H, true, false);
#if WITH_EDITOR
	Base = BuildMaterial(this, TEXT("M_OsdsGrassBlade"), RF_Transient);
	if (Plants) Cards = BuildMaterial(this, TEXT("M_OsdsGrassCard"), RF_Transient, true);
#else
	Base = LoadObject<UMaterialInterface>(nullptr, *MaterialPath(), nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (Plants) Cards = LoadObject<UMaterialInterface>(nullptr, *MaterialPath(true), nullptr, LOAD_NoWarn | LOAD_Quiet);
#endif
	bCards = Cards != nullptr;
	UE_LOG(LogOsdsGrass, Display, TEXT("Grass drawn from %s"), bCards ? TEXT("the plant sheet") : TEXT("blades (no plant sheet)"));
	if (!Base)
	{
		UE_LOG(LogOsdsGrass, Error, TEXT("No grass material (run the OsdsBuildWorldMaterials commandlet)"));
		return false;
	}
	for (int32 k = 0; k < static_cast<int32>(OsdsGrass::EKind::Count); ++k)
	{
		const bool bCardKind = bCards && OsdsGrass::CardMesh(static_cast<OsdsGrass::EKind>(k)) != nullptr;
		UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(bCardKind ? Cards : Base, this);
		if (bCardKind) MID->SetTextureParameterValue(TEXT("Plants"), Plants);
		MID->SetScalarParameterValue(TEXT("RadiusM"), OsdsGrass::Spec(static_cast<OsdsGrass::EKind>(k)).RadiusM);
		Materials.Add(MID);
	}
	return true;
}

UInstancedStaticMeshComponent* AOsdsGrassField::TakeComponent(AOsdsWorldTile* Tile)
{
	UInstancedStaticMeshComponent* C = nullptr;
	while (Pool.Num() > 0 && !C) C = Pool.Pop();
	if (!C)
	{
		C = NewObject<UInstancedStaticMeshComponent>(this);
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetGenerateOverlapEvents(false);
		C->SetCanEverAffectNavigation(false);
		C->NumCustomDataFloats = 5;
		C->bAffectDistanceFieldLighting = false;
		C->bVisibleInRayTracing = false;
		C->SetMobility(EComponentMobility::Movable);
		C->RegisterComponent();
	}
	C->AttachToComponent(Tile->GetRootComponent(), FAttachmentTransformRules::SnapToTargetNotIncludingScale);
	C->SetVisibility(true);
	return C;
}

void AOsdsGrassField::DropCell(FCell& Cell)
{
	for (UInstancedStaticMeshComponent* C : Cell.Parts)
	{
		if (!C) continue;
		C->ClearInstances();
		C->SetVisibility(false);
		C->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
		Pool.Add(C);
	}
	Tufts -= Cell.Tufts;
	Cell.Parts.Reset();
	Cell.Tufts = 0;
	Cell.Share = 0.f;
}

void AOsdsGrassField::GrowCell(const FIntVector4& Key, AOsdsWorldTile* Tile, const FVector2d& CameraLocalM, double InCellM)
{
	using namespace OsdsGrass;
	FCell& Cell = Cells.Add(Key);
	Cell.Tile = Tile;
	const FOsdsTileBuild* B = Tile->GetBuild();
	const AOsdsWorldStreamer* Stream = Streamer.Get();
	if (!B || !Stream || B->GrassMap.Num() != MapSize * MapSize) return;
	const double Side = Stream->GetFrame().TileSizeM;
	const FVector2d C0(Key.Z * InCellM, Key.W * InCellM);
	const double Dist = (C0 + FVector2d(InCellM * 0.5) - CameraLocalM).Size();
	// 10 m nearer than it is now, so a cell the camera drives towards does not grow again every few metres.
	// Grow a longer lead at distance so far cells do not rebuild every ten metres.
	const double Lead = FMath::Clamp(Dist * 0.2, 10.0, 32.0);
	const float Share = CellShare(Dist, Lead, bCards ? NearCardsM : NearBladesM);
	const float BladeShare = CellShare(Dist, Lead, NearBladesM);
	Cell.Share = Share;
	// All of it cost 1.5 ms p95 in a town of lawns at High (4.0.0: half as many tufts); 0.6 saves most of that.
	const float Preset = FOsdsGraphics::Current() == EOsdsGraphicsPreset::Ultra ? 1.f : 0.6f;
	const float Density = FMath::Clamp(CVarGrassDensity.GetValueOnGameThread() * Preset, 0.25f, 2.f);
	// Candidates for the densest kind here, at full density; each takes its own kind's share. A candidate's place
	// depends on its number alone, so a cell grown again denser keeps every tuft it had; its number over the whole is
	// its rank, which the material compares with the share it wants at its distance (1.22: the grow-in band).
	const float Full = static_cast<float>(InCellM * InCellM) * Spec(EKind::Lawn).TuftsPerM2 * Density;
	const int32 Candidates = FMath::Min(2000, FMath::CeilToInt(Full * FMath::Min(1.f, 1.22f * Share)));
	TArray<FTransform> Xf[static_cast<int32>(EKind::Count)];
	TArray<FLinearColor> Col[static_cast<int32>(EKind::Count)]; // alpha: the rank
	TArray<float> Plant[static_cast<int32>(EKind::Count)];
	const float Dry = B->Context.IsValid() ? FMath::Max(B->Context->GrassDry, B->Context->Dormant) : 0.f;
	const uint32 FirstSeed = OsdsGrassSeeds::Seed(Key);
	const int32 CellIndex = Key.W * FMath::CeilToInt(Side / CellM) + Key.Z;
	const bool bBaked = B->GrassSeeds.IsValidIndex(CellIndex);
	const uint32 Bits = bBaked ? B->GrassSeeds[CellIndex] : ~0u;
	if (Bits == 0 && Candidates <= 32) return;
	// A road along the tile's edge belongs to the neighbour's network, but its pavement reaches over the line.
	constexpr double EdgeM = 20.0; // half of the widest road (40 m)
	struct FNeighbour { const FOsdsRoadNetwork* Roads; FVector2d Offset; };
	TArray<FNeighbour, TInlineAllocator<3>> Neighbours;
	for (int32 dy = -1; dy <= 1; ++dy)
	{
		for (int32 dx = -1; dx <= 1; ++dx)
		{
			if (dx == 0 && dy == 0) continue;
			if ((dx < 0 && C0.X > EdgeM) || (dx > 0 && C0.X + InCellM < Side - EdgeM) || (dy < 0 && C0.Y > EdgeM) || (dy > 0 && C0.Y + InCellM < Side - EdgeM)) continue;
			const AOsdsWorldTile* T = Stream->GetTile(FIntPoint(Key.X + dx, Key.Y + dy));
			if (T && T->GetBuild()) Neighbours.Add({ &T->GetBuild()->Roads, FVector2d(dx * Side, dy * Side) });
		}
	}
	for (int32 n = 0; n < Candidates; ++n)
	{
		if (n < 32 && !(Bits & (1u << n))) continue;
		const uint32 H = FirstSeed + static_cast<uint32>(n) * 0x9E3779B9u;
		const FVector2d P = OsdsGrassSeeds::Position(C0, H);
		if (P.X < 0.0 || P.Y < 0.0 || P.X >= Side || P.Y >= Side) continue;
		const int32 mx = FMath::Clamp(FMath::FloorToInt(P.X / Side * MapSize), 0, MapSize - 1);
		const int32 my = FMath::Clamp(FMath::FloorToInt(P.Y / Side * MapSize), 0, MapSize - 1);
		const FColor M = B->GrassMap[my * MapSize + mx];
		const EKind Kind = static_cast<EKind>(M.R);
		if (Kind == EKind::None || M.G == 0) continue;
		const FKindSpec& S = Spec(Kind);
		if (Dist > S.RadiusM + InCellM + 24.0) continue;
		if (Kind == EKind::Lawn && n >= 1.22f * BladeShare * Full) continue;
		// The kind's share of the candidates: its tufts a square metre against the lawn's. Cover comes in patches, not
		// as single tufts spread evenly (the Owner, 2026-12-16: "it just looks random").
		const FVector2d W(Key.X * Side + P.X, Key.Y * Side + P.Y); // the world grid: a rebase does not move the pattern
		if ((!bBaked || n >= 32) && !OsdsGrassSeeds::Grows(M, W, H)) continue;
		const float Tall = Patch(W, 5.7, 0x27D4EB2Fu), Dead = Patch(W, 2.3, 0x165667B1u);
		float HeightM = FMath::Lerp(S.HeightMinM, S.HeightMaxM, FMath::Pow(Unit(H ^ 0x68E31DA4u), 0.8f)) * (0.6f + 0.8f * Tall);
		// Road agencies mow the strip beside the pavement (about one mower's width; estimate): short along the road,
		// the tall grass stands behind it.
		if (M.B != 0) HeightM *= Kind == EKind::Lawn ? 1.3f : 0.35f; // a lawn's edge is what the mower misses
		const float Z = HeightM / MeshHeightM[static_cast<int32>(Kind)];
		float XY = FMath::Lerp(0.8f, 1.25f, Unit(H ^ 0x1B56C4E9u)) * FMath::Lerp(0.7f, 1.f, FMath::Min(Z, 1.f));
		if (M.B != 0)
		{
			const bool bCard = bCards && Kind != EKind::Lawn;
			if (bCard) XY *= 0.6f; // Smaller clumps on the mown verge (estimate).
			const double Shoulder = M.B == 254 ? OsdsRoadSection::RuralShoulderM : 0.0;
			const double Clearance = Shoulder + (bCard ? CardClearanceM(XY, HeightM) : 0.25);
			FOsdsRoadHit Hit;
			if (B->Roads.FindCarriageway(P, Hit, INDEX_NONE, Clearance)) continue;
		}
		if (!Neighbours.IsEmpty())
		{
			const double Clearance = bCards && Kind != EKind::Lawn ? CardClearanceM(XY, HeightM) : 0.25;
			bool bOnRoad = false;
			for (const FNeighbour& Nb : Neighbours)
			{
				FOsdsRoadHit Hit;
				if (Nb.Roads->FindCarriageway(P - Nb.Offset, Hit, INDEX_NONE, Clearance)) { bOnRoad = true; break; }
			}
			if (bOnRoad) continue;
		}
		const FVector Loc(P.X * 100.0, P.Y * 100.0, B->TerrainHeightAt(P) * 100.0 - 1.0);
		Xf[static_cast<int32>(Kind)].Add(FTransform(FRotator(0.0, 360.0 * Unit(H ^ 0x7F4A7C15u), 0.0), Loc, FVector(XY, XY, Z)));
		// Colour: the kind's green, cured to the place's share now, each tuft a little different (+-12 % in value,
		// a touch of hue; estimate from field photographs).
		// Patches of dead stems and seed heads through the green, whatever the season (the look; estimate).
		const float Cure = Kind == EKind::Cured ? FMath::Lerp(0.6f, 1.f, Unit(H ^ 0x3C6EF372u))
			: FMath::Clamp(Dry + 0.25f * (Unit(H ^ 0x3C6EF372u) - 0.5f) + (Kind == EKind::Lawn ? 0.f : FMath::Max(0.f, Dead - 0.6f) * 1.5f), 0.f, 1.f) * (Kind == EKind::Lawn ? 0.7f : 1.f);
		FLinearColor Cc = FMath::Lerp(S.Green, S.Cured, Cure) * FMath::Lerp(0.88f, 1.12f, Unit(H ^ 0xA54FF53Au));
		// The ground's own tone under the tuft, so blades and ground are one lawn.
		if (B->GrassTone.Num() == B->GrassMap.Num())
		{
			const FColor Tone = B->GrassTone[my * MapSize + mx];
			if (Tone.A > 0) Cc = ToneToGround(Cc, FLinearColor::FromSRGBColor(Tone));
		}
		Cc.R *= FMath::Lerp(0.94f, 1.06f, Unit(H ^ 0x510E527Fu));
		Cc.A = static_cast<float>(n) / Full;
		Col[static_cast<int32>(Kind)].Add(Cc);
		Plant[static_cast<int32>(Kind)].Add(static_cast<float>(CardCell(Kind, Cure, Unit(H ^ 0x9B05688Cu), Unit(H ^ 0x1F83D9ABu))));
	}
	for (int32 k = 1; k < static_cast<int32>(EKind::Count); ++k)
	{
		if (Xf[k].IsEmpty()) continue;
		UStaticMesh* Mesh = bCards ? CardMesh(static_cast<EKind>(k)) : nullptr;
		if (!Mesh) Mesh = TuftMesh(static_cast<EKind>(k));
		if (!Mesh) continue;
		UInstancedStaticMeshComponent* Ism = TakeComponent(Tile);
		Ism->SetStaticMesh(Mesh);
		Ism->SetMaterial(0, Materials[k]);
		// Shadows from the near tall grass only (the far blades' shadows are below a pixel; lawn's self-shadow is in the material).
		Ism->SetCastShadow(k != static_cast<int32>(EKind::Lawn) && Dist < 24.0); // Only nearby clumps cast shadows.
		Ism->AddInstances(Xf[k], false, false, false);
		for (int32 i = 0; i < Col[k].Num(); ++i)
		{
			Ism->SetCustomData(i, { Col[k][i].R, Col[k][i].G, Col[k][i].B, Col[k][i].A, Plant[k][i] }, false);
		}
		Ism->MarkRenderStateDirty();
		Cell.Parts.Add(Ism);
		Cell.Tufts += Xf[k].Num();
	}
	Tufts += Cell.Tufts;
}

void AOsdsGrassField::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	AOsdsWorldStreamer* Stream = Streamer.Get();
	if (!Stream || !Stream->GetFrame().IsValid() || !FApp::CanEverRender()) return;
	if (CVarGrass.GetValueOnGameThread() == 0)
	{
		for (auto& Pair : Cells) DropCell(Pair.Value);
		Cells.Reset();
		return;
	}
	if (!EnsureMaterials()) { if (bMaterialsTried) SetActorTickEnabled(false); return; }
	APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	if (!PC || !PC->PlayerCameraManager) return;
	FVector Velocity;
	const FVector Cam = PC->GetPawn() ? PC->PlayerCameraManager->GetCameraLocation() : Stream->CurrentFocus(Velocity);
	OSDS_HITCH_SCOPE("grass field");

	// The wind, as the trees take it.
	if (const UOsdsEnvironmentSubsystem* Subsystem = UOsdsEnvironmentSubsystem::Get(GetWorld()))
	{
		if (const AOsdsEnvironment* Environment = Subsystem->GetEnvironment())
		{
			const FOsdsWeatherConditions& Weather = Environment->GetWeather();
			const double Downwind = FMath::DegreesToRadians(Weather.WindFromDeg + Environment->NorthYawDeg + 180.0);
			const FLinearColor Wind(FMath::Sin(Downwind), -FMath::Cos(Downwind), FMath::Clamp(Weather.WindSpeedMs, 0.0f, 30.0f), 0.0f);
			if (!AppliedWind.Equals(Wind))
			{
				AppliedWind = Wind;
				for (UMaterialInstanceDynamic* M : Materials) if (M) M->SetVectorParameterValue(TEXT("TreeWind"), Wind);
			}
		}
	}

	const FOsdsWorldFrame& Frame = Stream->GetFrame();
	const FIntPoint CamTile = Frame.TileAtWorldCm(Cam);
	double MaxR = 0.0;
	for (int32 k = 1; k < static_cast<int32>(OsdsGrass::EKind::Count); ++k) MaxR = FMath::Max(MaxR, static_cast<double>(OsdsGrass::Spec(static_cast<OsdsGrass::EKind>(k)).RadiusM));
	// Warm up the instances outside the shader fade. The first visible frame needs no upload.
	const double Keep = MaxR + CellM + 24.0;

	// Drop cells out of reach or whose tile went away.
	for (auto It = Cells.CreateIterator(); It; ++It)
	{
		AOsdsWorldTile* Tile = It->Value.Tile.Get();
		bool bDrop = !Tile || Stream->GetTile(FIntPoint(It->Key.X, It->Key.Y)) != Tile;
		if (!bDrop)
		{
			const FVector L = (Cam - Tile->GetActorLocation()) / 100.0;
			const FVector2d Centre((It->Key.Z + 0.5) * CellM, (It->Key.W + 0.5) * CellM);
			bDrop = (Centre - FVector2d(L.X, L.Y)).Size() > Keep + CellM;
		}
		if (bDrop) { DropCell(It->Value); It.RemoveCurrent(); }
	}

	// Grow the nearest missing cells first, within the frame's budget.
	struct FWant { FIntVector4 Key; AOsdsWorldTile* Tile; FVector2d CamLocal; double D; };
	TArray<FWant> Want;
	for (int32 dy = -1; dy <= 1; ++dy)
	{
		for (int32 dx = -1; dx <= 1; ++dx)
		{
			const FIntPoint Id = CamTile + FIntPoint(dx, dy);
			AOsdsWorldTile* Tile = Stream->GetTile(Id);
			if (!Tile || !Tile->GetBuild() || Tile->GetBuild()->GrassMap.IsEmpty()) continue;
			const FVector L = (Cam - Tile->GetActorLocation()) / 100.0;
			const FVector2d CamLocal(L.X, L.Y);
			const int32 NC = FMath::CeilToInt(Frame.TileSizeM / CellM);
			const int32 X0 = FMath::Max(0, FMath::FloorToInt((CamLocal.X - Keep) / CellM)), X1 = FMath::Min(NC - 1, FMath::FloorToInt((CamLocal.X + Keep) / CellM));
			const int32 Y0 = FMath::Max(0, FMath::FloorToInt((CamLocal.Y - Keep) / CellM)), Y1 = FMath::Min(NC - 1, FMath::FloorToInt((CamLocal.Y + Keep) / CellM));
			for (int32 cy = Y0; cy <= Y1; ++cy)
			{
				for (int32 cx = X0; cx <= X1; ++cx)
				{
					const FIntVector4 Key(Id.X, Id.Y, cx, cy);
					const double D = (FVector2d((cx + 0.5) * CellM, (cy + 0.5) * CellM) - CamLocal).Size();
					if (D > Keep) continue;
					// Grown already, and still dense enough for how near it is now.
					const FCell* Old = Cells.Find(Key);
					if (Old && CellShare(D, 2.0, bCards ? NearCardsM : NearBladesM) <= Old->Share) continue;
					Want.Add({ Key, Tile, CamLocal, D });
				}
			}
		}
	}
	Want.Sort([](const FWant& A, const FWant& B) { return A.D < B.D; });
	// Count only cells still pending after this frame's work. Density updates keep
	// the previous instances until replacement, so track these separately.
	const double Until = FPlatformTime::Seconds() + CVarGrassBudgetMs.GetValueOnGameThread() * 0.001;
	int32 Completed = 0;
	for (const FWant& W : Want)
	{
		if (FCell* Old = Cells.Find(W.Key)) { DropCell(*Old); Cells.Remove(W.Key); }
		GrowCell(W.Key, W.Tile, W.CamLocal, CellM);
		++Completed;
		if (FPlatformTime::Seconds() > Until) break;
	}
	// A status line every 5 s: which tiles have a grass map, how many cells and tufts stand (the 4.0 "no grass" check).
	if (FPlatformTime::Seconds() > NextStatusS)
	{
		NextStatusS = FPlatformTime::Seconds() + 5.0;
		int32 WithMap = 0, Near = 0;
		for (int32 dy = -1; dy <= 1; ++dy) for (int32 dx = -1; dx <= 1; ++dx)
		{
			if (const AOsdsWorldTile* T = Stream->GetTile(CamTile + FIntPoint(dx, dy))) { ++Near; if (T->GetBuild() && !T->GetBuild()->GrassMap.IsEmpty()) ++WithMap; }
		}
		double Missing = -1.0;
		for (int32 I = Completed; I < Want.Num(); ++I)
		{
			if (!Cells.Contains(Want[I].Key)) { Missing = Want[I].D; break; }
		}
		UE_LOG(LogOsdsGrass, Display, TEXT("GRASS tiles=%d with_map=%d cells=%d tufts=%d wanted=%d materials=%d nearest_pending_m=%.1f missing_m=%.1f"), Near, WithMap, Cells.Num(), Tufts, Want.Num() - Completed, Materials.Num(), Completed == Want.Num() ? -1.0 : Want[Completed].D, Missing);
	}

}

void AOsdsGrassField::EndPlay(const EEndPlayReason::Type Reason)
{
	for (auto& Pair : Cells) DropCell(Pair.Value);
	Cells.Reset();
	Super::EndPlay(Reason);
}
