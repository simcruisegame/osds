// Copyright OSDS contributors. All Rights Reserved.

// Baked AI detail (lab/look/baked-ai-detail.md, prototype): `osds.Look.Bake <dir>` lays a bake made by
// lab/look/bake_corner.py (bake.png: albedo with coverage in alpha; bake.json: its rectangle in zoom-16
// tile coordinates) over the ground as a decal that replaces the base colour, so the lighting, the time
// of day and the shadows stay the renderer's. `osds.Look.Bake off` removes it. Not rebased with the
// world: a prototype for one corner, near the start.

#include "Components/DecalComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/DecalActor.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Gameplay/OsdsGameMode.h"
#include "HAL/IConsoleManager.h"
#include "ImageUtils.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OsdsGeo.h"
#include "World/OsdsWorldStreamer.h"
#if WITH_EDITOR
#include "Materials/MaterialExpressionAppendVector.h"
#include "Materials/MaterialExpressionComponentMask.h"
#include "Materials/MaterialExpressionDivide.h"
#include "Materials/MaterialExpressionSubtract.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogOsdsBakedDetail, Log, All);

namespace
{
	const FName BakeTag(TEXT("OsdsBakedDetail"));

	UMaterialInterface* BakeDecalMaterial()
	{
		static TWeakObjectPtr<UMaterial> Cached;
		if (Cached.IsValid()) { return Cached.Get(); }
#if WITH_EDITOR
		UMaterial* M = NewObject<UMaterial>(GetTransientPackage(), TEXT("M_OsdsBakedDetailDecal"), RF_Transient);
		M->MaterialDomain = MD_DeferredDecal;
		M->BlendMode = BLEND_Translucent;
		// UV from the world position (Rect = x0, y0, width, height in world cm), so the decal's own
		// axes and rotation never matter: texture columns run along world +X, rows along world +Y.
		auto Add = [M](UMaterialExpression* E) { M->GetExpressionCollection().AddExpression(E); return E; };
		UMaterialExpressionWorldPosition* Wp = Cast<UMaterialExpressionWorldPosition>(Add(NewObject<UMaterialExpressionWorldPosition>(M)));
		UMaterialExpressionComponentMask* WpXy = Cast<UMaterialExpressionComponentMask>(Add(NewObject<UMaterialExpressionComponentMask>(M)));
		WpXy->R = 1; WpXy->G = 1; WpXy->B = 0; WpXy->A = 0;
		WpXy->Input.Connect(0, Wp);
		UMaterialExpressionVectorParameter* Rect = Cast<UMaterialExpressionVectorParameter>(Add(NewObject<UMaterialExpressionVectorParameter>(M)));
		Rect->ParameterName = TEXT("Rect");
		Rect->DefaultValue = FLinearColor(0, 0, 100, 100);
		UMaterialExpressionComponentMask* RectXy = Cast<UMaterialExpressionComponentMask>(Add(NewObject<UMaterialExpressionComponentMask>(M)));
		RectXy->R = 1; RectXy->G = 1; RectXy->B = 0; RectXy->A = 0;
		RectXy->Input.Connect(0, Rect);
		UMaterialExpressionComponentMask* RectWh = Cast<UMaterialExpressionComponentMask>(Add(NewObject<UMaterialExpressionComponentMask>(M)));
		RectWh->R = 0; RectWh->G = 0; RectWh->B = 1; RectWh->A = 1;
		RectWh->Input.Connect(0, Rect);
		UMaterialExpressionSubtract* Rel = Cast<UMaterialExpressionSubtract>(Add(NewObject<UMaterialExpressionSubtract>(M)));
		Rel->A.Connect(0, WpXy);
		Rel->B.Connect(0, RectXy);
		UMaterialExpressionDivide* Uv = Cast<UMaterialExpressionDivide>(Add(NewObject<UMaterialExpressionDivide>(M)));
		Uv->A.Connect(0, Rel);
		Uv->B.Connect(0, RectWh);
		UMaterialExpressionTextureSampleParameter2D* Tex = NewObject<UMaterialExpressionTextureSampleParameter2D>(M);
		Tex->Coordinates.Connect(0, Uv);
		Tex->ParameterName = TEXT("Bake");
		Tex->Texture = LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
		Tex->SamplerType = SAMPLERTYPE_Color;
		M->GetExpressionCollection().AddExpression(Tex);
		M->GetEditorOnlyData()->BaseColor.Connect(0, Tex);
		M->GetEditorOnlyData()->Opacity.Connect(4, Tex); // alpha: coverage
		M->PreEditChange(nullptr);
		M->PostEditChange();
		Cached = M;
		return M;
#else
		return nullptr;
#endif
	}

	void Remove(UWorld* World)
	{
		for (TActorIterator<ADecalActor> It(World); It; ++It)
		{
			if (It->Tags.Contains(BakeTag)) { It->Destroy(); }
		}
	}

	void Place(UWorld* World, const FString& Dir)
	{
		Remove(World);
		FString Json;
		TSharedPtr<FJsonObject> Root;
		if (!FFileHelper::LoadFileToString(Json, *FPaths::Combine(Dir, TEXT("bake.json"))) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Root) || !Root)
		{
			UE_LOG(LogOsdsBakedDetail, Error, TEXT("No bake.json in %s"), *Dir);
			return;
		}
		const TArray<TSharedPtr<FJsonValue>>& R = Root->GetArrayField(TEXT("tile_rect"));
		if (R.Num() != 4) { return; }
		const AOsdsGameMode* Mode = World->GetAuthGameMode<AOsdsGameMode>();
		const AOsdsWorldStreamer* Stream = Mode ? Mode->GetStreamer() : nullptr;
		if (!Stream || !Stream->GetFrame().IsValid()) { UE_LOG(LogOsdsBakedDetail, Error, TEXT("Bake needs the streamed world")); return; }
		const FVector2d A = Stream->GetFrame().TileCoordToWorldCm(FVector2d(R[0]->AsNumber(), R[1]->AsNumber()));
		const FVector2d B = Stream->GetFrame().TileCoordToWorldCm(FVector2d(R[2]->AsNumber(), R[3]->AsNumber()));
		UTexture2D* Tex = FImageUtils::ImportFileAsTexture2D(FPaths::Combine(Dir, TEXT("bake.png")));
		UMaterialInterface* Base = BakeDecalMaterial();
		if (!Tex || !Base) { UE_LOG(LogOsdsBakedDetail, Error, TEXT("Bake texture or decal material missing (%s)"), *Dir); return; }
		Tex->AddressX = TA_Clamp;
		Tex->AddressY = TA_Clamp;
		Tex->UpdateResource();
		UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(Base, World);
		MID->SetTextureParameterValue(TEXT("Bake"), Tex);
		MID->SetVectorParameterValue(TEXT("Rect"), FLinearColor(FMath::Min(A.X, B.X), FMath::Min(A.Y, B.Y), FMath::Abs(B.X - A.X), FMath::Abs(B.Y - A.Y)));
		const FVector2d Centre = (A + B) * 0.5;
		double GroundCm = 0.0;
		Stream->SurfaceHeightAt(FVector(Centre.X, Centre.Y, 0.0), GroundCm);
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		// Pointing down (pitch -90): the decal's X is the projection axis; the box only bounds the bake
		// (the material places the texture by world position), so it is square-sized to cover both axes.
		ADecalActor* Decal = World->SpawnActor<ADecalActor>(FVector(Centre.X, Centre.Y, GroundCm), FRotator(-90.0, 0.0, 0.0), Params);
		if (!Decal) { return; }
		Decal->Tags.Add(BakeTag);
		UDecalComponent* D = Decal->GetDecal();
		D->SetDecalMaterial(MID);
		const double Half = 0.5 * FMath::Max(FMath::Abs(B.X - A.X), FMath::Abs(B.Y - A.Y));
		D->DecalSize = FVector(3000.0, Half, Half);
		D->SetFadeScreenSize(0.0f);
		D->MarkRenderStateDirty();
		UE_LOG(LogOsdsBakedDetail, Display, TEXT("Bake %s: %.0f x %.0f m at %s, texture %dx%d"), *Dir,
			FMath::Abs(B.X - A.X) / 100.0, FMath::Abs(B.Y - A.Y) / 100.0, *Decal->GetActorLocation().ToString(), Tex->GetSizeX(), Tex->GetSizeY());
	}
}

static FAutoConsoleCommandWithWorldAndArgs GOsdsBakeCommand(
	TEXT("osds.Look.Bake"),
	TEXT("osds.Look.Bake <dir>: lay the baked AI ground detail of lab/look/bake_corner.py over the ground; osds.Look.Bake off: remove it."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		if (!World) { return; }
		if (Args.Num() == 0 || Args[0].Equals(TEXT("off"), ESearchCase::IgnoreCase)) { Remove(World); return; }
		Place(World, FString::Join(Args, TEXT(" ")));
	}));
