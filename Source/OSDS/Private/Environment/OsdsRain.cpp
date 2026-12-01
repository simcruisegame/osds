// Copyright OSDS contributors. All Rights Reserved.

#include "Environment/OsdsRain.h"

#include "Camera/PlayerCameraManager.h"
#include "Engine/World.h"
#include "Environment/OsdsEnvironment.h"
#include "GameFramework/PlayerController.h"
#include "Materials/Material.h"
#include "ProceduralMeshComponent.h"
#include "UObject/StrongObjectPtr.h"

#if WITH_EDITOR
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionEyeAdaptationInverse.h"
#include "Materials/MaterialExpressionVertexColor.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogOsdsRain, Log, All);

namespace
{
	// The streaks are a picture of rain near the camera, not a rainfall rate: the drop count, the box
	// round the camera, each streak's length, width, fade and opacity are look-development values (estimate).
	constexpr int32 DropCount = 720;             // (estimate)
	constexpr double HalfWidthCm = 1400.0;       // (estimate)
	constexpr double HalfHeightCm = 700.0;       // (estimate)
	// Representative raindrop fall speed (estimate). Keep it independent of the sky clock.
	constexpr double FallSpeedCmS = 720.0;

	double WrapPosition(double Value, double HalfExtent)
	{
		const double Extent = 2.0 * HalfExtent;
		return Value - Extent * FMath::FloorToDouble((Value + HalfExtent) / Extent);
	}
}

const TCHAR* OsdsRain::MaterialPath()
{
	return TEXT("/Game/World/Materials/M_OsdsRain.M_OsdsRain");
}

UMaterialInterface* OsdsRain::GetMaterial()
{
#if WITH_EDITOR
	static TStrongObjectPtr<UMaterial> Cached;
	if (!Cached.IsValid())
	{
		UMaterial* Material = NewObject<UMaterial>(GetTransientPackage(), TEXT("M_OsdsRainPreview"), RF_Transient);
		Material->BlendMode = BLEND_Translucent;
		Material->SetShadingModel(MSM_Unlit);
		Material->TwoSided = true;

		auto Add = [Material](auto* Expression)
		{
			Material->GetExpressionCollection().AddExpression(Expression);
			return Expression;
		};
		auto* Color = Add(NewObject<UMaterialExpressionVertexColor>(Material));
		auto* Brightness = Add(NewObject<UMaterialExpressionConstant>(Material));
		Brightness->R = 1.8f; // streak brightness against exposure (estimate)
		auto* Exposure = Add(NewObject<UMaterialExpressionEyeAdaptationInverse>(Material));
		Exposure->LightValueInput.Connect(0, Brightness);
		Material->GetEditorOnlyData()->EmissiveColor.Connect(0, Exposure);
		Material->GetEditorOnlyData()->Opacity.Connect(4, Color);
		Material->PostEditChange();
		Cached.Reset(Material);
	}
	return Cached.Get();
#else
	static const TStrongObjectPtr<UMaterialInterface> Material(LoadObject<UMaterialInterface>(nullptr, MaterialPath()));
	return Material.Get();
#endif
}

void AOsdsEnvironment::UpdateRain(float DeltaSeconds)
{
	if (!Weather.bRaining)
	{
		if (RainMesh && RainMesh->IsVisible())
		{
			RainMesh->SetVisibility(false);
		}
		return;
	}
	if (!FApp::CanEverRender())
	{
		return;
	}
	const APlayerController* Controller = GetWorld()->GetFirstPlayerController();
	const APlayerCameraManager* View = Controller && Controller->IsLocalController() ? Controller->PlayerCameraManager : nullptr;
	if (!View)
	{
		return;
	}

	if (!RainMesh)
	{
		UMaterialInterface* Material = OsdsRain::GetMaterial();
		if (!Material)
		{
			return;
		}
		RainMesh = NewObject<UProceduralMeshComponent>(this, TEXT("RainStreaks"));
		RainMesh->SetupAttachment(Root);
		RainMesh->SetMobility(EComponentMobility::Movable);
		RainMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		RainMesh->SetCastShadow(false);
		RainMesh->SetVisibleInRayTracing(false);
		RainMesh->SetMaterial(0, Material);
		RainMesh->RegisterComponent();
		RainVertices.SetNumUninitialized(DropCount * 4);
		RainColors.SetNumUninitialized(DropCount * 4);
		UE_LOG(LogOsdsRain, Display, TEXT("Rain streaks active: %d drops"), DropCount);
	}

	// World-aligned positions keep drops in place when the viewer turns or changes camera.
	const double Downwind = FMath::DegreesToRadians(Weather.WindFromDeg + NorthYawDeg + 180.0);
	const double WindCmS = 100.0 * FMath::Clamp(static_cast<double>(Weather.WindSpeedMs), 0.0, 20.0); // drops drift with the wind, to 20 m/s (estimate)
	const FVector Velocity(FMath::Sin(Downwind) * WindCmS, -FMath::Cos(Downwind) * WindCmS, -FallSpeedCmS);
	RainTravel += Velocity * DeltaSeconds;
	RainTravel.X = WrapPosition(RainTravel.X, HalfWidthCm);
	RainTravel.Y = WrapPosition(RainTravel.Y, HalfWidthCm);
	RainTravel.Z = WrapPosition(RainTravel.Z, HalfHeightCm);

	const FVector Eye = View->GetCameraLocation();
	const FVector Offset = RainTravel - Eye;
	const FVector Upstream = -Velocity.GetSafeNormal();
	const float Daylight = FMath::Clamp((ReferenceEV100 - 2.0f) / 8.0f, 0.0f, 1.0f); // night EV 2, day EV 10 (estimate)
	FRandomStream Random(8917);
	for (int32 Drop = 0; Drop < DropCount; ++Drop)
	{
		const double X = WrapPosition(Random.FRandRange(-HalfWidthCm, HalfWidthCm) + Offset.X, HalfWidthCm);
		const double Y = WrapPosition(Random.FRandRange(-HalfWidthCm, HalfWidthCm) + Offset.Y, HalfWidthCm);
		const double Z = WrapPosition(Random.FRandRange(-HalfHeightCm, HalfHeightCm) + Offset.Z, HalfHeightCm);
		const FVector Head(X, Y, Z);
		const FVector Tail = Head + Upstream * Random.FRandRange(18.0, 36.0); // streak length, cm (estimate)
		const FVector Side = FVector::CrossProduct(Head, Upstream).GetSafeNormal() * Random.FRandRange(0.35, 0.65);
		const double Edge = FMath::Min3(HalfWidthCm - FMath::Abs(Head.X), HalfWidthCm - FMath::Abs(Head.Y), HalfHeightCm - FMath::Abs(Head.Z));
		const double Fade = FMath::Clamp((Head.Size() - 160.0) / 200.0, 0.0, 1.0) * FMath::Clamp(Edge / 180.0, 0.0, 1.0);
		const uint8 Alpha = static_cast<uint8>(Fade * FMath::Lerp(32.0f, 108.0f, Daylight));
		const int32 I = Drop * 4;
		RainVertices[I] = Head - Side;
		RainVertices[I + 1] = Head + Side;
		RainVertices[I + 2] = Tail + Side;
		RainVertices[I + 3] = Tail - Side;
		RainColors[I] = RainColors[I + 1] = FColor(255, 255, 255, Alpha);
		RainColors[I + 2] = RainColors[I + 3] = FColor(255, 255, 255, 0);
	}

	RainMesh->SetWorldLocation(Eye);
	if (RainMesh->GetNumSections() == 0)
	{
		TArray<int32> Triangles;
		Triangles.Reserve(DropCount * 6);
		for (int32 I = 0; I < RainVertices.Num(); I += 4)
		{
			Triangles.Append({ I, I + 1, I + 2, I, I + 2, I + 3 });
		}
		RainMesh->CreateMeshSection(0, RainVertices, Triangles, {}, {}, RainColors, {}, false);
	}
	else
	{
		RainMesh->UpdateMeshSection(0, RainVertices, {}, {}, RainColors, {});
	}
	RainMesh->SetVisibility(true);
}
