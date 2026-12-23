// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsWorldBuildView.h"

#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Gameplay/OsdsFilmCamera.h"
#include "HAL/IConsoleManager.h"
#include "Live/OsdsLiveSky.h"
#include "Materials/Material.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "ProceduralMeshComponent.h"
#include "World/OsdsBridges.h"
#include "World/OsdsGrassField.h"
#include "World/OsdsGuardRails.h"
#include "World/OsdsPeople.h"
#include "World/OsdsRegionalTerrain.h"
#include "World/OsdsSignals.h"
#include "World/OsdsTraffic.h"
#include "World/OsdsTrees.h"
#include "World/OsdsWorldTile.h"

#include "World/OsdsHitch.h"
#if WITH_EDITOR
#include "Materials/MaterialExpressionAdd.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogOsdsWorldBuild, Log, All);

static TAutoConsoleVariable<int32> CVarBuildLayers(
	TEXT("osds.World.BuildLayers"), OsdsWorldBuild::LayerCount,
	TEXT("World build view, for films: how many layers of the place show. 1 ground height, 2 aerial photo, 3 roads, 4 buildings, 5 trees, 6 small things, 7 (default) life: everything."));

namespace OsdsWorldBuild
{
	int32 LayersAt(double ClockS, double StepS)
	{
		// The whole place until the film is about to begin, so every layer is loaded; the bare ground
		// 4 s before the first frame, so the light has settled on it.
		if (ClockS < -4.0 || StepS <= 0.0) return LayerCount;
		return FMath::Clamp(1 + FMath::FloorToInt32(FMath::Max(ClockS, 0.0) / StepS), 1, LayerCount);
	}

	const TCHAR* Title(EOsdsBuildLayer Layer)
	{
		static const TCHAR* Names[] = { TEXT("GROUND HEIGHT"), TEXT("AERIAL PHOTO"), TEXT("ROADS"), TEXT("BUILDINGS"), TEXT("TREES"), TEXT("SMALL THINGS"), TEXT("LIFE") };
		return Layer < EOsdsBuildLayer::Count ? Names[static_cast<int32>(Layer)] : TEXT("");
	}

	const TCHAR* Source(EOsdsBuildLayer Layer)
	{
		static const TCHAR* Names[] = { TEXT("US Geological Survey elevation"), TEXT("USGS and USDA photographs"), TEXT("OpenStreetMap"),
			TEXT("OpenStreetMap, Overture, US Army engineers"), TEXT("Meta and WRI tree heights"), TEXT("Placed by rules from the map"), TEXT("Simulated traffic") };
		return Layer < EOsdsBuildLayer::Count ? Names[static_cast<int32>(Layer)] : TEXT("");
	}
}

int32 UOsdsWorldBuildView::Shown()
{
	return FMath::Clamp(CVarBuildLayers.GetValueOnGameThread(), 1, OsdsWorldBuild::LayerCount);
}

bool UOsdsWorldBuildView::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UOsdsWorldBuildView::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UOsdsWorldBuildView, STATGROUP_Tickables);
}

UMaterialInterface* UOsdsWorldBuildView::Hidden()
{
#if WITH_EDITOR
	if (!HiddenMaterial.IsValid())
	{
		// Nothing passes its mask, in the picture or in a shadow map.
		UMaterial* Material = NewObject<UMaterial>(GetTransientPackage(), TEXT("M_OsdsBuildHidden"), RF_Transient);
		Material->BlendMode = BLEND_Masked;
		Material->SetShadingModel(MSM_Unlit);
		auto* Zero = NewObject<UMaterialExpressionConstant>(Material);
		Material->GetExpressionCollection().AddExpression(Zero);
		Zero->R = 0.f;
		Material->GetEditorOnlyData()->OpacityMask.Connect(0, Zero);
		Material->PostEditChange();
		HiddenMaterial.Reset(Material);
	}
#endif
	return HiddenMaterial.Get();
}

UMaterialInterface* UOsdsWorldBuildView::Relief()
{
#if WITH_EDITOR
	if (!ReliefMaterial.IsValid())
	{
		// Bare ground as a plain model: pale clay with a contour line every metre and a stronger one every five.
		// The lines are the world's own height, so they are the elevation data and nothing else.
		UMaterial* Material = NewObject<UMaterial>(GetTransientPackage(), TEXT("M_OsdsBuildRelief"), RF_Transient);
		auto* Position = NewObject<UMaterialExpressionWorldPosition>(Material);
		Material->GetExpressionCollection().AddExpression(Position);
		auto* Contours = NewObject<UMaterialExpressionCustom>(Material);
		Material->GetExpressionCollection().AddExpression(Contours);
		Contours->OutputType = CMOT_Float3;
		Contours->Inputs.Reset();
		FCustomInput& In = Contours->Inputs.AddDefaulted_GetRef();
		In.InputName = TEXT("P");
		In.Input.Connect(0, Position);
		Contours->Code = TEXT(
			"float z = P.z / 100.0; float w = max(fwidth(z), 1e-4);\n"
			"float one = abs(frac(z + 0.5) - 0.5) / w, five = abs(frac(z / 5.0 + 0.5) - 0.5) * 5.0 / w;\n"
			"float fade1 = saturate(1.0 - w * 3.0), fade5 = saturate(1.0 - w * 0.6);\n"
			"float a = saturate(1.4 - one) * 0.55 * fade1, b = saturate(2.2 - five) * 0.9 * fade5;\n"
			"return lerp(float3(0.36, 0.34, 0.30), float3(0.05, 0.16, 0.36), max(a, b));");
		Material->GetEditorOnlyData()->BaseColor.Connect(0, Contours);
		auto* Rough = NewObject<UMaterialExpressionConstant>(Material);
		Material->GetExpressionCollection().AddExpression(Rough);
		Rough->R = 0.9f;
		Material->GetEditorOnlyData()->Roughness.Connect(0, Rough);
		Material->PostEditChange();
		ReliefMaterial.Reset(Material);
	}
#endif
	return ReliefMaterial.Get();
}

void UOsdsWorldBuildView::Apply(int32 Layers)
{
	UWorld* World = GetWorld();
	UMaterialInterface* None = Hidden();
	UMaterialInterface* Bare = Relief();
	if (!None || !Bare) return;
	auto Has = [Layers](EOsdsBuildLayer L) { return Layers > static_cast<int32>(L); };
	auto Show = [World]<typename T>(TSubclassOf<T>, bool bShow) { for (TActorIterator<T> It(World); It; ++It) if (It->IsHidden() == bShow) It->SetActorHiddenInGame(!bShow); };
	for (TActorIterator<AOsdsWorldTile> It(World); It; ++It) It->ShowBuildLayers(Layers, None, Bare);
	for (TActorIterator<AOsdsRegionalTerrain> It(World); It; ++It)
	{
		UProceduralMeshComponent* Land = It->FindComponentByClass<UProceduralMeshComponent>();
		if (!Land || Land->GetNumSections() == 0) continue;
		if (!Has(EOsdsBuildLayer::Photo))
		{
			if (Land->GetMaterial(0) != Bare) LandMaterial = Land->GetMaterial(0);
			for (int32 s = 0; s < Land->GetNumSections(); ++s) Land->SetMaterial(s, Bare);
		}
		else if (Land->GetMaterial(0) == Bare && LandMaterial.IsValid())
		{
			for (int32 s = 0; s < Land->GetNumSections(); ++s) Land->SetMaterial(s, LandMaterial.Get());
		}
	}
	Show(TSubclassOf<AOsdsBridges>(), Has(EOsdsBuildLayer::Roads));
	Show(TSubclassOf<AOsdsTrees>(), Has(EOsdsBuildLayer::Trees));
	Show(TSubclassOf<AOsdsGrassField>(), Has(EOsdsBuildLayer::SmallThings));
	Show(TSubclassOf<AOsdsGuardRails>(), Has(EOsdsBuildLayer::SmallThings));
	Show(TSubclassOf<AOsdsSignals>(), Has(EOsdsBuildLayer::SmallThings));
	Show(TSubclassOf<AOsdsPeople>(), Has(EOsdsBuildLayer::Life));
	Show(TSubclassOf<AOsdsTrafficCar>(), Has(EOsdsBuildLayer::Life));
	if (const APlayerController* Player = World->GetFirstPlayerController())
	{
		if (APawn* Pawn = Player->GetPawn(); Pawn && Pawn->IsHidden() == Has(EOsdsBuildLayer::Life)) Pawn->SetActorHiddenInGame(!Has(EOsdsBuildLayer::Life));
	}
}

void UOsdsWorldBuildView::Tick(float DeltaTime)
{
	OSDS_HITCH_SCOPE("tick: build view");
	Super::Tick(DeltaTime);
	if (!FApp::CanEverRender()) return;
	if (FilmStepS < 0.0)
	{
		FilmStepS = 0.0;
		FParse::Value(FCommandLine::Get(), TEXT("OsdsWorldBuild="), FilmStepS);
	}
	if (FilmStepS > 0.0) CVarBuildLayers->Set(OsdsWorldBuild::LayersAt(FOsdsFilmCamera::ClockS(), FilmStepS), ECVF_SetByCode);
	const int32 Want = Shown();
	SinceApplyS += DeltaTime;
	if (Want == Applied && (Want == OsdsWorldBuild::LayerCount || SinceApplyS < 0.25)) return;
	// Again four times a second while layers are hidden: tiles and cars still come.
	SinceApplyS = 0.0;
	if (Want != Applied) UE_LOG(LogOsdsWorldBuild, Display, TEXT("WORLD BUILD %d of %d layers: %s"), Want, OsdsWorldBuild::LayerCount, OsdsWorldBuild::Title(static_cast<EOsdsBuildLayer>(Want - 1)));
	Applied = Want;
	Apply(Want);
}
