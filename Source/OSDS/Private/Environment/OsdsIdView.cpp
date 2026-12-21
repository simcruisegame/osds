// Copyright OSDS contributors. All Rights Reserved.

#include "Environment/OsdsIdView.h"

#include "Components/PrimitiveComponent.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "World/OsdsBridges.h"
#include "World/OsdsGuardRails.h"
#include "World/OsdsRegionalTerrain.h"
#include "World/OsdsSignals.h"
#include "World/OsdsTrees.h"
#include "World/OsdsWorldTile.h"
#include "World/OsdsTraffic.h"
#include "Vehicle/OsdsVehicle.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsIdView, Log, All);

namespace OsdsIdView
{
	FLinearColor LayerColour(EOsdsTileLayer Layer)
	{
		// Distinct, saturated colours, far apart (the ground's own classes come from its shader).
		switch (Layer)
		{
		case EOsdsTileLayer::Asphalt: return FLinearColor(0.2f, 0.2f, 0.2f);
		case EOsdsTileLayer::Concrete: return FLinearColor(0.8f, 0.8f, 0.8f);
		case EOsdsTileLayer::Paint: return FLinearColor(1.0f, 0.0f, 0.0f);
		case EOsdsTileLayer::Water: return FLinearColor(0.0f, 0.0f, 0.6f);
		case EOsdsTileLayer::Building: return FLinearColor(0.6f, 0.0f, 0.6f);
		case EOsdsTileLayer::Scenery:
		case EOsdsTileLayer::Props: return FLinearColor(0.0f, 0.6f, 0.6f);
		case EOsdsTileLayer::Foliage: return FLinearColor(0.0f, 0.3f, 0.0f);
		case EOsdsTileLayer::Signs: return FLinearColor(1.0f, 1.0f, 1.0f);
		case EOsdsTileLayer::Crowd: return FLinearColor(1.0f, 0.5f, 0.0f);
		default: return FLinearColor(0.0f, 0.6f, 0.0f);
		}
	}

	int32 StencilFor(const AActor* Actor)
	{
		// An actor attached to another (a car's presentation, a wheel) takes its root's id.
		const AActor* Root = Actor;
		while (Root && Root->GetAttachParentActor()) { Root = Root->GetAttachParentActor(); }
		if (!Root) { return 0; }
		if (Root->IsA<AOsdsTrafficCar>()) { return TrafficCar; }
		if (Root->IsA<AOsdsVehicle>() || Root->IsA<APawn>()) { return PlayerCar; }
		if (Root->IsA<AOsdsTrees>()) { return Tree; }
		if (Root->IsA<AOsdsGuardRails>()) { return Barrier; }
		if (Root->IsA<AOsdsBridges>()) { return Bridge; }
		if (Root->IsA<AOsdsSignals>()) { return Signal; }
		if (Root->IsA<AOsdsRegionalTerrain>()) { return FarLandscape; }
		return 0;
	}

	int32 Apply(UWorld* World, bool bOn)
	{
		if (!World) { return 0; }
		if (bOn)
		{
			// Custom depth with stencil, so the stencil buffer can be dumped.
			if (IConsoleVariable* CustomDepth = IConsoleManager::Get().FindConsoleVariable(TEXT("r.CustomDepth")))
			{
				CustomDepth->Set(3, ECVF_SetByConsole);
			}
		}
		int32 Changed = 0;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			AActor* Actor = *It;
			if (AOsdsWorldTile* Tile = Cast<AOsdsWorldTile>(Actor))
			{
				for (UMaterialInstanceDynamic* MID : Tile->Materials)
				{
					if (MID) { MID->SetScalarParameterValue(TEXT("IdView"), bOn ? 1.0f : 0.0f); }
				}
				++Changed;
				continue;
			}
			const int32 Stencil = StencilFor(Actor);
			if (Stencil <= 0) { continue; }
			TInlineComponentArray<UPrimitiveComponent*> Prims(Actor);
			for (UPrimitiveComponent* Prim : Prims)
			{
				Prim->SetRenderCustomDepth(bOn);
				Prim->SetCustomDepthStencilValue(bOn ? Stencil : 0);
			}
			++Changed;
		}
		UE_LOG(LogOsdsIdView, Display, TEXT("Id view %s: %d actors"), bOn ? TEXT("on") : TEXT("off"), Changed);
		return Changed;
	}
}

static FAutoConsoleCommandWithWorldAndArgs GOsdsIdViewCommand(
	TEXT("osds.Look.IdView"),
	TEXT("1: world tiles draw their surface ids as base colour and cars, trees and barriers write the custom stencil (for the offline repaint); 0: off."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		OsdsIdView::Apply(World, Args.Num() == 0 || FCString::Atoi(*Args[0]) != 0);
	}));
