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
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "EngineUtils.h"
#include "World/OsdsRegionalTerrain.h"
#include "World/OsdsWorldTile.h"
#include "Components/PrimitiveComponent.h"
#include "Gameplay/OsdsGameMode.h"
#include "HAL/IConsoleManager.h"
#include "Containers/Ticker.h"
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
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionScalarParameter.h"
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
		// UV from the world position (Rect = x0, y0 and RectSize = width, height in world cm), so the decal's own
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
		// A vector parameter's first output is RGB only, so the size is a second parameter.
		UMaterialExpressionVectorParameter* RectSize = Cast<UMaterialExpressionVectorParameter>(Add(NewObject<UMaterialExpressionVectorParameter>(M)));
		RectSize->ParameterName = TEXT("RectSize");
		RectSize->DefaultValue = FLinearColor(100, 100, 0, 0);
		UMaterialExpressionComponentMask* RectWh = Cast<UMaterialExpressionComponentMask>(Add(NewObject<UMaterialExpressionComponentMask>(M)));
		RectWh->R = 1; RectWh->G = 1; RectWh->B = 0; RectWh->A = 0;
		RectWh->Input.Connect(0, RectSize);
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
		// osds.Look.BakeDebug 1: a 1 m grid of the UV instead of the bake (checks the placement).
		UMaterialExpressionScalarParameter* Dbg = Cast<UMaterialExpressionScalarParameter>(Add(NewObject<UMaterialExpressionScalarParameter>(M)));
		Dbg->ParameterName = TEXT("Debug");
		Dbg->DefaultValue = 0.f;
		auto Custom = [&](const TCHAR* Code, ECustomMaterialOutputType Type)
		{
			UMaterialExpressionCustom* C = Cast<UMaterialExpressionCustom>(Add(NewObject<UMaterialExpressionCustom>(M)));
			C->Inputs.Reset();
			C->OutputType = Type;
			C->Code = Code;
			FCustomInput I0; I0.InputName = TEXT("T"); I0.Input.Connect(0, Tex); C->Inputs.Add(I0);
			FCustomInput I1; I1.InputName = TEXT("A"); I1.Input.Connect(4, Tex); C->Inputs.Add(I1);
			FCustomInput I2; I2.InputName = TEXT("U"); I2.Input.Connect(0, Uv); C->Inputs.Add(I2);
			FCustomInput I3; I3.InputName = TEXT("D"); I3.Input.Connect(0, Dbg); C->Inputs.Add(I3);
			return C;
		};
		M->GetEditorOnlyData()->BaseColor.Connect(0, Custom(TEXT("return D > 0.5 ? float3(frac(U * 50.0), any(U < 0.0) || any(U > 1.0) ? 1.0 : 0.0) : T.rgb;"), CMOT_Float3));
		M->GetEditorOnlyData()->Opacity.Connect(0, Custom(TEXT("return D > 0.5 ? 1.0 : A;"), CMOT_Float1)); // alpha: coverage
		M->PreEditChange(nullptr);
		M->PostEditChange();
		Cached = M;
		return M;
#else
		return nullptr;
#endif
	}

	// Only the ground takes the bake (a decal projects onto everything in its box): every actor that is
	// not a world tile or the far landscape stops receiving decals: the cars, the cockpit, trees and props.
	// The first drive (2026-12-06) turned the Miata's cockpit grey inside the box when only the car's
	// own actors were cleared. Run once a second while a bake is placed, for actors spawned later.
	void KeepOnlyGround(UWorld* World)
	{
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (It->IsA<AOsdsWorldTile>() || It->IsA<AOsdsRegionalTerrain>() || It->IsA<ADecalActor>()) { continue; }
			TArray<UPrimitiveComponent*> Prims;
			It->GetComponents(Prims);
			for (UPrimitiveComponent* P : Prims) { if (P->bReceivesDecals) { P->SetReceivesDecals(false); } }
		}
	}

	bool HasBake(UWorld* World)
	{
		for (TActorIterator<ADecalActor> It(World); It; ++It) { if (It->Tags.Contains(BakeTag)) { return true; } }
		return false;
	}

	void KeepOnlyGroundWhileBaked(UWorld* World)
	{
		KeepOnlyGround(World);
		TWeakObjectPtr<UWorld> Weak(World);
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Weak](float)
		{
			UWorld* W = Weak.Get();
			if (!W || !HasBake(W)) { return false; }
			KeepOnlyGround(W);
			return true;
		}), 1.0f);
	}

	void Remove(UWorld* World)
	{
		for (TActorIterator<ADecalActor> It(World); It; ++It)
		{
			if (It->Tags.Contains(BakeTag)) { It->Destroy(); }
		}
	}

	bool Place(UWorld* World, const FString& Dir, bool bQuietUntilReady);

	// From -ExecCmds the world has not streamed yet: try again every second for five minutes.
	void PlaceWhenReady(UWorld* World, const FString& Dir)
	{
		if (Place(World, Dir, true)) { return; }
		TWeakObjectPtr<UWorld> Weak(World);
		const double Until = FPlatformTime::Seconds() + 300.0;
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Weak, Dir, Until](float)
		{
			UWorld* W = Weak.Get();
			if (!W) { return false; }
			const bool bLast = FPlatformTime::Seconds() > Until;
			return !Place(W, Dir, !bLast) && !bLast;
		}), 1.0f);
	}

	bool Place(UWorld* World, const FString& Dir, bool bQuietUntilReady)
	{
		Remove(World);
		FString Json;
		TSharedPtr<FJsonObject> Root;
		if (!FFileHelper::LoadFileToString(Json, *FPaths::Combine(Dir, TEXT("bake.json"))) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Root) || !Root)
		{
			UE_LOG(LogOsdsBakedDetail, Error, TEXT("No bake.json in %s"), *Dir);
			return true;
		}
		const TArray<TSharedPtr<FJsonValue>>& R = Root->GetArrayField(TEXT("tile_rect"));
		if (R.Num() != 4) { return true; }
		const AOsdsGameMode* Mode = World->GetAuthGameMode<AOsdsGameMode>();
		const AOsdsWorldStreamer* Stream = Mode ? Mode->GetStreamer() : nullptr;
		double Probe = 0.0;
		const bool bReady = Stream && Stream->GetFrame().IsValid()
			&& Stream->SurfaceHeightAt(FVector(Stream->GetFrame().TileCoordToWorldCm(FVector2d(0.5 * (R[0]->AsNumber() + R[2]->AsNumber()), 0.5 * (R[1]->AsNumber() + R[3]->AsNumber()))), 0.0), Probe);
		if (!bReady)
		{
			if (!bQuietUntilReady) { UE_LOG(LogOsdsBakedDetail, Error, TEXT("Bake %s: the world around it never loaded"), *Dir); return true; }
			return false;
		}
		const FVector2d A = Stream->GetFrame().TileCoordToWorldCm(FVector2d(R[0]->AsNumber(), R[1]->AsNumber()));
		const FVector2d B = Stream->GetFrame().TileCoordToWorldCm(FVector2d(R[2]->AsNumber(), R[3]->AsNumber()));
		UTexture2D* Tex = FImageUtils::ImportFileAsTexture2D(FPaths::Combine(Dir, TEXT("bake.png")));
		UMaterialInterface* Base = BakeDecalMaterial();
		if (!Tex || !Base) { UE_LOG(LogOsdsBakedDetail, Error, TEXT("Bake texture or decal material missing (%s)"), *Dir); return true; }
		Tex->AddressX = TA_Clamp;
		Tex->AddressY = TA_Clamp;
		Tex->UpdateResource();
		UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(Base, World);
		MID->SetTextureParameterValue(TEXT("Bake"), Tex);
		MID->SetVectorParameterValue(TEXT("Rect"), FLinearColor(FMath::Min(A.X, B.X), FMath::Min(A.Y, B.Y), 0.0, 0.0));
		MID->SetVectorParameterValue(TEXT("RectSize"), FLinearColor(FMath::Abs(B.X - A.X), FMath::Abs(B.Y - A.Y), 0.0, 0.0));
		const FVector2d Centre = (A + B) * 0.5;
		double GroundCm = 0.0;
		Stream->SurfaceHeightAt(FVector(Centre.X, Centre.Y, 0.0), GroundCm);
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		// Pointing down (pitch -90): the decal's X is the projection axis; the box only bounds the bake
		// (the material places the texture by world position), so it is square-sized to cover both axes.
		ADecalActor* Decal = World->SpawnActor<ADecalActor>(FVector(Centre.X, Centre.Y, GroundCm), FRotator(-90.0, 0.0, 0.0), Params);
		if (!Decal) { return true; }
		Decal->Tags.Add(BakeTag);
		KeepOnlyGroundWhileBaked(World);
		UDecalComponent* D = Decal->GetDecal();
		D->SetDecalMaterial(MID);
		const double Half = 0.5 * FMath::Max(FMath::Abs(B.X - A.X), FMath::Abs(B.Y - A.Y));
		D->DecalSize = FVector(3000.0, Half, Half);
		D->SetFadeScreenSize(0.0f);
		D->MarkRenderStateDirty();
		UE_LOG(LogOsdsBakedDetail, Display, TEXT("Bake %s: %.0f x %.0f m at %s, texture %dx%d"), *Dir,
			FMath::Abs(B.X - A.X) / 100.0, FMath::Abs(B.Y - A.Y) / 100.0, *Decal->GetActorLocation().ToString(), Tex->GetSizeX(), Tex->GetSizeY());
		return true;
	}
}

static FAutoConsoleCommandWithWorldAndArgs GOsdsBakeDebugCommand(
	TEXT("osds.Look.BakeDebug"),
	TEXT("osds.Look.BakeDebug 1|0: show the bake decal's UV as a grid (blue outside the bake) instead of the bake."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		if (!World) { return; }
		const float On = Args.Num() > 0 ? FCString::Atof(*Args[0]) : 1.f;
		for (TActorIterator<ADecalActor> It(World); It; ++It)
		{
			if (!It->Tags.Contains(BakeTag)) { continue; }
			if (UMaterialInstanceDynamic* Mid = Cast<UMaterialInstanceDynamic>(It->GetDecal()->GetDecalMaterial())) { Mid->SetScalarParameterValue(TEXT("Debug"), On); }
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GOsdsBakeCommand(
	TEXT("osds.Look.Bake"),
	TEXT("osds.Look.Bake <dir>: lay the baked AI ground detail of lab/look/bake_corner.py over the ground; osds.Look.Bake off: remove it."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		if (!World) { return; }
		if (Args.Num() == 0 || Args[0].Equals(TEXT("off"), ESearchCase::IgnoreCase)) { Remove(World); return; }
		PlaceWhenReady(World, FString::Join(Args, TEXT(" ")));
	}));

// -OsdsBake=<dir>: lay a bake when the game world starts (a path with no spaces; the drive tests).
namespace
{
	struct FOsdsBakeFromCommandLine
	{
		FOsdsBakeFromCommandLine()
		{
			FWorldDelegates::OnPostWorldInitialization.AddLambda([](UWorld* World, const UWorld::InitializationValues)
			{
				FString Dir;
				if (World && World->IsGameWorld() && FParse::Value(FCommandLine::Get(), TEXT("OsdsBake="), Dir))
				{
					PlaceWhenReady(World, Dir);
				}
			});
		}
	} GOsdsBakeFromCommandLine;
}
