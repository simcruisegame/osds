// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsGrassField.h"
#include "World/OsdsGrass.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldTile.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsCellContext.h"
#include "World/OsdsHitch.h"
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
	TAutoConsoleVariable<float> CVarGrassDensity(TEXT("osds.World.GrassDensity"), 1.0f, TEXT("Scales the grass tufts a square metre (0.25-2)."));
	TAutoConsoleVariable<float> CVarGrassBudgetMs(TEXT("osds.World.GrassBudgetMs"), 1.5f, TEXT("Game-thread milliseconds a frame for growing grass cells."));

	constexpr double CellM = 8.0;
	/** The tuft meshes' own heights (OsdsGrass::TuftMesh): the instance scale makes a kind's height from them. */
	constexpr float MeshHeightM[static_cast<int32>(OsdsGrass::EKind::Count)] = { 1.f, 0.08f, 0.70f, 0.60f, 0.35f };

	uint32 Mix(uint32 H)
	{
		H ^= H >> 16; H *= 0x7feb352dU; H ^= H >> 15; H *= 0x846ca68bU; H ^= H >> 16;
		return H;
	}
	float Unit(uint32 H) { return static_cast<float>(Mix(H) >> 8) / 16777216.f; }

	/**
	 * Tufts thin out with distance and grow wider instead (Ghost of Tsushima, GDC 2021): the same cover, fewer blades.
	 * The blade material holds the same curve (ThinCode): keep the two equal.
	 */
	float Thin(double DistM) { return static_cast<float>(FMath::Max(0.06, 1.0 / (1.0 + FMath::Square(DistM / 12.0)))); }

	/** The share of the full density a cell needs: that of its near edge (half a cell's diagonal nearer than its middle). */
	float CellShare(double CentreDistM, double NearerM) { return Thin(FMath::Max(0.0, CentreDistM - 0.71 * CellM - NearerM)); }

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
	/** The instance's rank among its cell's tufts (per-instance data 3). */
	UMaterialExpression* InstanceRank(UMaterial* Material)
	{
		if (UClass* Class = FindObject<UClass>(nullptr, TEXT("/Script/Engine.MaterialExpressionPerInstanceCustomData")))
		{
			UMaterialExpression* E = NewObject<UMaterialExpression>(Material, Class);
			Material->GetExpressionCollection().AddExpression(E);
			if (FUInt32Property* I = FindFProperty<FUInt32Property>(Class, TEXT("DataIndex"))) I->SetPropertyValue_InContainer(E, 3u);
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

FString AOsdsGrassField::MaterialPath() { return TEXT("/Game/World/Materials/M_OsdsGrassBlade.M_OsdsGrassBlade"); }

UMaterial* AOsdsGrassField::BuildMaterial(UObject* Outer, FName Name, EObjectFlags Flags)
{
#if WITH_EDITOR
	UMaterial* Material = NewObject<UMaterial>(Outer, Name, Flags);
	Material->BlendMode = BLEND_Opaque;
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
	Custom->Code = TEXT(R"HLSL(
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
	Custom->RebuildOutputs();
	Material->GetEditorOnlyData()->BaseColor.Connect(0, Custom);
	Material->GetEditorOnlyData()->SubsurfaceColor.Connect(1, Custom);
	Material->GetEditorOnlyData()->Roughness.Connect(2, Custom);
	UMaterialExpressionConstant* Spec = AddExpression<UMaterialExpressionConstant>(Material);
	Spec->R = 0.3f;
	Material->GetEditorOnlyData()->Specular.Connect(0, Spec);
	Material->GetEditorOnlyData()->Normal.Connect(3, Custom);

	// Wind and the ring's edge. The blade bends with the square of its height (estimates for the look: about
	// 0.13 m of sway at a 0.7 m tip in a 5 m/s wind, never more than a third of the height), gusting out of step
	// from tuft to tuft; over the last 30 % of the kind's radius the tuft sinks into its root, so the ring never pops.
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
float share = max(0.06, 1.0 / (1.0 + (d / 12.0) * (d / 12.0)));
float grow = saturate((1.15 * share - Rank) / (0.2 * share));
float keep = grow * (1.0 - smoothstep(0.7 * RadiusM, RadiusM, d));
float spread = min(2.4, rsqrt(share));
return (off + float3(Rel.xy * (spread - 1.0), 0.0)) * keep - Rel * (1.0 - keep);
)HLSL");
	AddInput(Offset, TEXT("Rel"), Rel);
	AddInput(Offset, TEXT("OriginWS"), Origin);
	AddInput(Offset, TEXT("Cam"), AddExpression<UMaterialExpressionCameraPositionWS>(Material));
	AddInput(Offset, TEXT("T"), AddExpression<UMaterialExpressionTime>(Material));
	AddInput(Offset, TEXT("Wind"), Wind);
	AddInput(Offset, TEXT("RadiusM"), ScalarParam(Material, TEXT("RadiusM"), 60.f));
	AddInput(Offset, TEXT("Rank"), InstanceRank(Material));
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
	bMaterialsTried = true;
	UMaterialInterface* Base = nullptr;
#if WITH_EDITOR
	Base = BuildMaterial(this, TEXT("M_OsdsGrassBlade"), RF_Transient);
#else
	Base = LoadObject<UMaterialInterface>(nullptr, *MaterialPath(), nullptr, LOAD_NoWarn | LOAD_Quiet);
#endif
	if (!Base)
	{
		UE_LOG(LogOsdsGrass, Error, TEXT("No grass material (run the OsdsBuildWorldMaterials commandlet)"));
		return false;
	}
	for (int32 k = 0; k < static_cast<int32>(OsdsGrass::EKind::Count); ++k)
	{
		UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(Base, this);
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
		C->NumCustomDataFloats = 4;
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
	const float Share = CellShare(Dist, 10.0);
	Cell.Share = Share;
	// All of it cost 1.5 ms p95 in a town of lawns at High (4.0.0: half as many tufts); 0.6 saves most of that.
	const float Preset = FOsdsGraphics::Current() == EOsdsGraphicsPreset::Ultra ? 1.f : 0.6f;
	const float Density = FMath::Clamp(CVarGrassDensity.GetValueOnGameThread() * Preset, 0.25f, 2.f);
	// Candidates for the densest kind here, at full density; each takes its own kind's share. A candidate's place
	// depends on its number alone, so a cell grown again denser keeps every tuft it had; its number over the whole is
	// its rank, which the material compares with the share it wants at its distance (1.15: the grow-in band).
	const float Full = static_cast<float>(InCellM * InCellM) * Spec(EKind::Lawn).TuftsPerM2 * Density;
	const int32 Candidates = FMath::Min(2000, FMath::CeilToInt(Full * FMath::Min(1.f, 1.15f * Share)));
	TArray<FTransform> Xf[static_cast<int32>(EKind::Count)];
	TArray<FLinearColor> Col[static_cast<int32>(EKind::Count)]; // alpha: the rank
	const float Dry = B->Context.IsValid() ? FMath::Max(B->Context->GrassDry, B->Context->Dormant) : 0.f;
	const uint32 Seed = Mix(static_cast<uint32>(Key.X * 73856093) ^ static_cast<uint32>(Key.Y * 19349663) ^ static_cast<uint32>(Key.Z * 83492791) ^ static_cast<uint32>(Key.W * 2654435761u));
	for (int32 n = 0; n < Candidates; ++n)
	{
		const uint32 H = Seed + static_cast<uint32>(n) * 0x9E3779B9u;
		const FVector2d P = C0 + FVector2d(Unit(H) * InCellM, Unit(H ^ 0x51ED270Bu) * InCellM);
		if (P.X < 0.0 || P.Y < 0.0 || P.X >= Side || P.Y >= Side) continue;
		const int32 mx = FMath::Clamp(FMath::FloorToInt(P.X / Side * MapSize), 0, MapSize - 1);
		const int32 my = FMath::Clamp(FMath::FloorToInt(P.Y / Side * MapSize), 0, MapSize - 1);
		const FColor M = B->GrassMap[my * MapSize + mx];
		const EKind Kind = static_cast<EKind>(M.R);
		if (Kind == EKind::None || M.G == 0) continue;
		const FKindSpec& S = Spec(Kind);
		if (Dist > S.RadiusM + InCellM) continue;
		// The kind's share of the candidates: its tufts a square metre against the lawn's. Cover comes in patches, not
		// as single tufts spread evenly (the Owner, 2026-12-16: "it just looks random").
		const FVector2d W(Key.X * Side + P.X, Key.Y * Side + P.Y); // the world grid: a rebase does not move the pattern
		const float Tall = Patch(W, 5.7, 0x27D4EB2Fu), Dead = Patch(W, 2.3, 0x165667B1u);
		const float Keep = S.TuftsPerM2 / Spec(EKind::Lawn).TuftsPerM2 * PatchShare(M.G / 255.f, W);
		if (Unit(H ^ 0x2545F491u) >= Keep) continue;
		if (M.B == 255)
		{
			FOsdsRoadHit Hit;
			if (B->Roads.FindCarriageway(P, Hit, INDEX_NONE, 0.25)) continue;
		}
		float HeightM = FMath::Lerp(S.HeightMinM, S.HeightMaxM, FMath::Pow(Unit(H ^ 0x68E31DA4u), 0.8f)) * (0.6f + 0.8f * Tall);
		// Road agencies mow the strip beside the pavement (about one mower's width; estimate): short along the road,
		// the tall grass stands behind it.
		if (M.B == 255) HeightM *= Kind == EKind::Lawn ? 1.3f : 0.35f; // a lawn's edge is what the mower misses
		const float Z = HeightM / MeshHeightM[static_cast<int32>(Kind)];
		const float XY = FMath::Lerp(0.8f, 1.25f, Unit(H ^ 0x1B56C4E9u)) * FMath::Lerp(0.7f, 1.f, FMath::Min(Z, 1.f));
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
	}
	for (int32 k = 1; k < static_cast<int32>(EKind::Count); ++k)
	{
		if (Xf[k].IsEmpty()) continue;
		UStaticMesh* Mesh = TuftMesh(static_cast<EKind>(k));
		if (!Mesh) continue;
		UInstancedStaticMeshComponent* Ism = TakeComponent(Tile);
		Ism->SetStaticMesh(Mesh);
		Ism->SetMaterial(0, Materials[k]);
		// Shadows from the near tall grass only (the far blades' shadows are below a pixel; lawn's self-shadow is in the material).
		Ism->SetCastShadow(k != static_cast<int32>(EKind::Lawn) && Share > 0.3f); // about the nearest 20 m
		Ism->AddInstances(Xf[k], false, false, false);
		for (int32 i = 0; i < Col[k].Num(); ++i)
		{
			Ism->SetCustomData(i, { Col[k][i].R, Col[k][i].G, Col[k][i].B, Col[k][i].A }, false);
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
	if (!EnsureMaterials()) { SetActorTickEnabled(false); return; }
	APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	if (!PC || !PC->PlayerCameraManager) return;
	const FVector Cam = PC->PlayerCameraManager->GetCameraLocation();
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
	const double Keep = MaxR + CellM;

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
					if (Old && CellShare(D, 0.0) <= Old->Share) continue;
					Want.Add({ Key, Tile, CamLocal, D });
				}
			}
		}
	}
	Want.Sort([](const FWant& A, const FWant& B) { return A.D < B.D; });
	// A status line every 5 s: which tiles have a grass map, how many cells and tufts stand (the 4.0 "no grass" check).
	if (FPlatformTime::Seconds() > NextStatusS)
	{
		NextStatusS = FPlatformTime::Seconds() + 5.0;
		int32 WithMap = 0, Near = 0;
		for (int32 dy = -1; dy <= 1; ++dy) for (int32 dx = -1; dx <= 1; ++dx)
		{
			if (const AOsdsWorldTile* T = Stream->GetTile(CamTile + FIntPoint(dx, dy))) { ++Near; if (T->GetBuild() && !T->GetBuild()->GrassMap.IsEmpty()) ++WithMap; }
		}
		UE_LOG(LogOsdsGrass, Display, TEXT("GRASS tiles=%d with_map=%d cells=%d tufts=%d wanted=%d materials=%d"), Near, WithMap, Cells.Num(), Tufts, Want.Num(), Materials.Num());
	}
	const double Until = FPlatformTime::Seconds() + CVarGrassBudgetMs.GetValueOnGameThread() * 0.001;
	for (const FWant& W : Want)
	{
		if (FCell* Old = Cells.Find(W.Key)) { DropCell(*Old); Cells.Remove(W.Key); } // drawn again this same frame, denser
		GrowCell(W.Key, W.Tile, W.CamLocal, CellM);
		if (FPlatformTime::Seconds() > Until) break;
	}
}

void AOsdsGrassField::EndPlay(const EEndPlayReason::Type Reason)
{
	for (auto& Pair : Cells) DropCell(Pair.Value);
	Cells.Reset();
	Super::EndPlay(Reason);
}
