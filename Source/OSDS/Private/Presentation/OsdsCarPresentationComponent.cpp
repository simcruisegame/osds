// Copyright OSDS contributors. All Rights Reserved.

#include "Presentation/OsdsCarPresentationComponent.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsEnvironmentSubsystem.h"
#include "Gameplay/OsdsSpeedUnits.h"
#include "Presentation/OsdsCarClock.h"
#include "Presentation/OsdsCarMirror.h"
#include "Presentation/OsdsGlassRain.h"
#include "ImageUtils.h"
#include "Misc/FileHelper.h"
#include "TextureResource.h"
#include "HAL/IConsoleManager.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Components/PointLightComponent.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "Kismet/KismetRenderingLibrary.h"
#include <limits>

#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Presentation/OsdsCarAssets.h"
#include "Presentation/OsdsCarMaterialLibrary.h"
#include "Presentation/OsdsCarTextures.h"
#include "World/OsdsHitch.h"

namespace OsdsPresentationComponentPrivate
{
	/** The wanted name when it is free under Outer, else a numbered variant. */
	FName FreeName(UObject* Outer, const UClass* Class, FName Wanted)
	{
		return StaticFindObjectFast(nullptr, Outer, Wanted) ? MakeUniqueObjectName(Outer, Class, Wanted) : Wanted;
	}
}
using OsdsPresentationComponentPrivate::FreeName;

static TAutoConsoleVariable<int32> CVarMirrorCloudMatch(
	TEXT("osds.Mirrors.CloudMatch"), 1,
	TEXT("1: the mirrors show the street in the light under the clouds and a grey sky when it is grey. 0: in full sunshine whatever the weather, as in 4.3 (white glass on a grey day)."));

UOsdsCarPresentationComponent::UOsdsCarPresentationComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	// Pose after physics so the wheels match this frame's simulation.
	PrimaryComponentTick.TickGroup = TG_PostPhysics;
	for (FVector& Hub : StaticHubs)
	{
		Hub = FVector::ZeroVector;
	}
}

double UOsdsCarPresentationComponent::SteeringWheelAngleFor(double FrontLeftSteerRad, double FrontRightSteerRad, double Ratio)
{
	return (FrontLeftSteerRad + FrontRightSteerRad) * 0.5 * Ratio;
}

FTransform UOsdsCarPresentationComponent::KnuckleTransform(const FVector& StaticHubCm, const FOsdsWheelVisualState& Wheel, bool bLeftSide)
{
	// Unreal yaw is positive to the right; the state's steer is positive to the left.
	// Positive roll tips the top toward +Y, outboard for a right wheel.
	const FRotator Rotation(0.0, -FMath::RadiansToDegrees(Wheel.SteerAngleRad), FMath::RadiansToDegrees(Wheel.CamberRad) * (bLeftSide ? -1.0 : 1.0));
	return FTransform(Rotation, StaticHubCm + FVector(0.0, 0.0, Wheel.SuspensionTravelCm));
}

FQuat UOsdsCarPresentationComponent::SteeringWheelTurn(double AngleRad)
{
	return FQuat(FVector::ForwardVector, AngleRad);
}

FRotator UOsdsCarPresentationComponent::SpinRotation(float SpinAngleRad)
{
	// Rolling forward moves the top of the wheel forward: a negative pitch about the axle (Y).
	// Wrapped to one turn so an accumulated angle keeps its precision in degrees.
	const double Wrapped = FMath::Fmod(static_cast<double>(SpinAngleRad), UE_DOUBLE_TWO_PI);
	return FRotator(-FMath::RadiansToDegrees(Wrapped), 0.0, 0.0);
}

double UOsdsCarPresentationComponent::GetDrawnSpinRad(int32 Wheel) const
{
	return Spinners.IsValidIndex(Wheel) && Spinners[Wheel] ? -FMath::DegreesToRadians(Spinners[Wheel]->GetRelativeRotation().Pitch) : 0.0;
}

double UOsdsCarPresentationComponent::GetDrawnSteerRad(int32 Wheel) const
{
	return Knuckles.IsValidIndex(Wheel) && Knuckles[Wheel] ? -FMath::DegreesToRadians(Knuckles[Wheel]->GetRelativeRotation().Yaw) : 0.0;
}

void UOsdsCarPresentationComponent::AddAddons()
{
	static UStaticMesh* Cylinder = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	static UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	for (const FOsdsCarPresentationProfile::FAddon& Addon : Built->Profile.Addons)
	{
		UStaticMesh* Mesh = Addon.bBox ? Cube : Cylinder;
		if (!Mesh) continue;
		FTransform Relative;
		if (Addon.bBox)
		{
			// The engine cube is 1 m on a side about its centre.
			Relative = FTransform(FRotator(-Addon.PitchDeg, 0.0, 0.0), Addon.CentreM * 100.0, Addon.SizeM);
		}
		else
		{
			// The engine cylinder is 1 m across and 1 m long along Z, about its centre.
			const FVector Axis = Addon.ToM - Addon.FromM;
			const double Length = Axis.Size();
			if (Length < 1e-3) continue;
			const FQuat Turn = FQuat::FindBetweenNormals(FVector::UpVector, Axis / Length);
			Relative = FTransform(Turn, (Addon.FromM + Addon.ToM) * 50.0, FVector(Addon.RadiusM * 2.0, Addon.RadiusM * 2.0, Length));
		}
		UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(OsdsCarMaterials::GetMaster(EOsdsCarMaster::Opaque), this);
		MID->SetVectorParameterValue(TEXT("BaseColor"), Addon.Colour);
		MID->SetVectorParameterValue(TEXT("Surface"), FLinearColor(static_cast<float>(Addon.Metallic), static_cast<float>(Addon.Roughness), 0.f, 0.05f));
		MID->SetVectorParameterValue(TEXT("Detail"), FLinearColor(0.f, 0.f, 0.f, 1.f));
		MID->SetVectorParameterValue(TEXT("TextureFlags"), FLinearColor(0.f, 0.f, 0.f, 0.f));
		MID->SetVectorParameterValue(TEXT("Extra"), FLinearColor(0.f, 0.f, 0.f, 0.f));
		MID->SetVectorParameterValue(TEXT("Emissive"), FLinearColor(0.f, 0.f, 0.f, 0.f));
		UObject* Outer = GetOwner() ? static_cast<UObject*>(GetOwner()) : static_cast<UObject*>(this);
		UStaticMeshComponent* Part = NewObject<UStaticMeshComponent>(Outer, FreeName(Outer, UStaticMeshComponent::StaticClass(), FName(TEXT("addon"))));
		Part->SetMobility(EComponentMobility::Movable);
		Part->SetupAttachment(this);
		Part->SetRelativeTransform(Relative);
		Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Part->SetCanEverAffectNavigation(false);
		Part->SetStaticMesh(Mesh);
		for (int32 Slot = 0; Slot < Mesh->GetStaticMaterials().Num(); ++Slot)
		{
			Part->SetMaterial(Slot, MID);
		}
		Part->RegisterComponent();
		Parts.Add(Part);
	}
}

void UOsdsCarPresentationComponent::ClearParts()
{
	for (USceneComponent* Part : Parts)
	{
		if (Part)
		{
			Part->DestroyComponent();
		}
	}
	Parts.Reset();
	Knuckles.Reset();
	Spinners.Reset();
	SteeringWheelMesh = nullptr;
	BodyGlass = nullptr;
	GlassRainMaterial = nullptr;
	GlassRain.Reset();
	bGlassRainShown = false;
	Materials.Reset();
	ScreenMaterial = nullptr;
	ScreenRpm = 0.0;
	ScreenSpeed = 0;
	bScreenSpeedMetric = false;
	DialTargets.Reset();
	DialShown.Reset();
	Needles.Reset();
	NeedleRest.Reset();
	RearLamps.Reset();
	FrontLamps.Reset();
	LampLevel = -1;
	WaitingLivery = INDEX_NONE;
}

namespace
{
	/**
	 * Materials that parked cars share: one for each built model, surface and paint (see UseSharedMaterials).
	 * Weak, so a material goes when the last car that draws with it goes. Game thread only.
	 */
	TMap<FString, TWeakObjectPtr<UMaterialInstanceDynamic>> SharedCarMaterials;

	UMaterialInstanceDynamic* FindSharedCarMaterial(const FString& Key)
	{
		if (const TWeakObjectPtr<UMaterialInstanceDynamic>* Found = SharedCarMaterials.Find(Key))
		{
			if (Found->IsValid()) return Found->Get();
			SharedCarMaterials.Remove(Key);
		}
		return nullptr;
	}

	/** Water and dust as the shared materials of each world show them. */
	TMap<TWeakObjectPtr<const UWorld>, FLinearColor> SharedPaintWeather;

	FOsdsCarWeather RoadsideWeather(const UWorld* World)
	{
		const UOsdsEnvironmentSubsystem* Environments = UOsdsEnvironmentSubsystem::Get(World);
		const AOsdsEnvironment* Environment = Environments ? Environments->GetEnvironment() : nullptr;
		return FOsdsCarWeather::Of(Environment ? Environment->GetRoadWetness() : 0.0);
	}

	/** Parked cars have no tick: whichever car ticks first keeps their paint up to date. */
	void UpdateSharedPaintWeather(const UWorld* World, const FLinearColor& Parameter)
	{
		FLinearColor& Shown = SharedPaintWeather.FindOrAdd(World, FLinearColor(-1.f, 0.f, 0.f, 0.f));
		if (Shown == Parameter) return;
		Shown = Parameter;
		for (const TPair<FString, TWeakObjectPtr<UMaterialInstanceDynamic>>& Pair : SharedCarMaterials)
		{
			if (Pair.Value.IsValid() && Pair.Value->GetWorld() == World) FOsdsCarWeather::Set(Pair.Value.Get(), Parameter);
		}
		for (auto It = SharedPaintWeather.CreateIterator(); It; ++It)
		{
			if (!It->Key.IsValid()) It.RemoveCurrent();
		}
	}
}

void UOsdsCarPresentationComponent::UpdatePaintWeather(float DeltaTime)
{
	PaintWeatherCheck -= DeltaTime;
	if (PaintWeatherCheck > 0.f || !Built.IsValid()) return;
	const double Passed = 1.0 - PaintWeatherCheck;
	PaintWeatherCheck = 1.f;
	const FOsdsCarWeather Roadside = RoadsideWeather(GetWorld());
	UpdateSharedPaintWeather(GetWorld(), Roadside.Parameter());
	if (bSharedMaterials) return;
	const UOsdsEnvironmentSubsystem* Environments = UOsdsEnvironmentSubsystem::Get(GetWorld());
	const AOsdsEnvironment* Environment = Environments ? Environments->GetEnvironment() : nullptr;
	if (bPlayerDriven && bOwnPaintWeather && Environment)
	{
		PaintWeather.Step(Passed, FOsdsWeather::RainRateMmPerH(Environment->GetWeather()), LastState.SpeedMps, Environment->GetRoadWetness());
	}
	else
	{
		// Its own from here on, once the player has it.
		PaintWeather = Roadside;
		bOwnPaintWeather = bPlayerDriven;
	}
	const FLinearColor Parameter = PaintWeather.Parameter();
	if (Parameter == ShownPaintWeather) return;
	ShownPaintWeather = Parameter;
	for (const TPair<int32, TObjectPtr<UMaterialInstanceDynamic>>& Pair : Materials)
	{
		if (Built->RoleOf(Pair.Key) == EOsdsCarMaterialRole::Paint) FOsdsCarWeather::Set(Pair.Value, Parameter);
	}
}

void UOsdsCarPresentationComponent::UseSharedMaterials(const FLinearColor& Paint)
{
	bSharedMaterials = true;
	SharedPaint = Paint;
}

UMaterialInstanceDynamic* UOsdsCarPresentationComponent::MaterialFor(int32 MaterialIndex, bool bOwn)
{
	if (TObjectPtr<UMaterialInstanceDynamic>* Found = Materials.Find(MaterialIndex))
	{
		return *Found;
	}
	if (bSharedMaterials && !bOwn)
	{
		// The key holds the car and its built model (a reloaded car is another one), the world and the surface, and the paint
		// for the surfaces that take it: glass, tyres, trim and lamps are the same on a white car and a red one.
		const FOsdsGltfMaterial* KeyAuthor = Built->Model.Materials.IsValidIndex(MaterialIndex) ? &Built->Model.Materials[MaterialIndex] : nullptr;
		const bool bPainted = Built->RoleOf(MaterialIndex) == EOsdsCarMaterialRole::Paint && !(KeyAuthor && Built->Model.ImageFiles.IsValidIndex(KeyAuthor->BaseColorImage));
		const FString Key = FString::Printf(TEXT("%s%s|%p|%p|%d|%08X"), bTrafficPictures ? TEXT("t|") : TEXT(""), *Built->CarId, Built.Get(), GetWorld(), MaterialIndex, bPainted ? SharedPaint.ToFColor(true).ToPackedARGB() : 0u);
		UMaterialInstanceDynamic* Shared = FindSharedCarMaterial(Key);
		if (!Shared)
		{
			UObject* Outer = GetWorld() ? static_cast<UObject*>(GetWorld()) : static_cast<UObject*>(GetTransientPackage());
			Shared = OsdsCarMaterials::MakeInstance(Outer, Built->RoleOf(MaterialIndex), Built->Model, MaterialIndex, Built->Profile, bTrafficPictures);
			// The paint, as SetPaintColor puts it on: plain painted surfaces only (an atlas carries its own colour).
			if (Shared && bPainted)
			{
				Shared->SetVectorParameterValue(TEXT("BaseColor"), SharedPaint);
			}
			// Lamps off, once: a car with shared materials is not in the lamp lists, so ApplyVisualState never sets them.
			const EOsdsCarMaterialRole SharedRole = Built->RoleOf(MaterialIndex);
			if (Shared && (SharedRole == EOsdsCarMaterialRole::LampRear || SharedRole == EOsdsCarMaterialRole::LampFront))
			{
				OsdsCarMaterials::SetLampLevel(Shared, SharedRole, 0.f);
			}
			if (Shared)
			{
				// Entries of cars and worlds that are gone go here, so the map does not grow from world to world.
				for (auto It = SharedCarMaterials.CreateIterator(); It; ++It)
				{
					if (!It->Value.IsValid()) It.RemoveCurrent();
				}
				SharedCarMaterials.Add(Key, Shared);
				FOsdsCarWeather::Set(Shared, RoadsideWeather(GetWorld()).Parameter());
			}
		}
		// No clock, screen, mirror or lamp lists: lamps are set off above, and the one surface a car draws on
		// (a dial's face) asks for its own material (bOwn).
		Materials.Add(MaterialIndex, Shared);
		return Shared;
	}
	const EOsdsCarMaterialRole Role = Built->RoleOf(MaterialIndex);
	UMaterialInstanceDynamic* MID = OsdsCarMaterials::MakeInstance(this, Role, Built->Model, MaterialIndex, Built->Profile, bTrafficPictures);
	auto ColourPicture = [this](const FString& File)
	{
		return bTrafficPictures ? OsdsCarTextures::Find(File, OsdsCarTextures::EKind::Colour) : OsdsCarMaterials::LoadTexture(File, true, false);
	};
	// The dashboard clock: the display's own texture, with the real time drawn over the painted one.
	const TOptional<FOsdsClockSpec>& Clock = Built->Profile.Clock;
	if (MID && Clock.IsSet() && Built->Model.Materials.IsValidIndex(MaterialIndex) && Built->Model.Materials[MaterialIndex].Name == Clock->Material)
	{
		if (UMaterialInterface* ClockBase = OsdsCarClock::Get())
		{
			const FOsdsGltfMaterial& Author = Built->Model.Materials[MaterialIndex];
			UTexture* Texture = Built->Model.ImageFiles.IsValidIndex(Author.BaseColorImage)
				? ColourPicture(Built->Model.ImageFiles[Author.BaseColorImage]) : nullptr;
			UMaterialInstanceDynamic* ClockMID = UMaterialInstanceDynamic::Create(ClockBase, this);
			if (Texture) ClockMID->SetTextureParameterValue(TEXT("BaseTexture"), Texture);
			ClockMID->SetVectorParameterValue(TEXT("BoxMin"), FLinearColor(Clock->Box.X, Clock->Box.Y, 0.f, 0.f));
			ClockMID->SetVectorParameterValue(TEXT("BoxMax"), FLinearColor(Clock->Box.Z, Clock->Box.W, 0.f, 0.f));
			ClockMID->SetVectorParameterValue(TEXT("Clear"), FLinearColor(Clock->Clear.X, Clock->Clear.Y, 0.f, 0.f));
			ClockMID->SetScalarParameterValue(TEXT("FlipV"), Clock->bFlipV ? 1.f : 0.f);
			ClockMID->SetScalarParameterValue(TEXT("RadioTenths"), static_cast<float>(FMath::RoundToInt(Clock->RadioMHz * 10.0)));
			MID = ClockMID;
			ClockMaterial = ClockMID;
			ClockMinutes = -1;
		}
	}
	// Use the profile's own digital layout on its selected material.
	const TOptional<FOsdsScreenSpec>& Screen = Built->Profile.Screen;
	if (MID && Screen.IsSet() && Built->Model.Materials.IsValidIndex(MaterialIndex) && Built->Model.Materials[MaterialIndex].Name == Screen->Material)
	{
		if (UMaterialInterface* ScreenBase = OsdsCarScreen::Get())
		{
			// A packaged game loads the saved material: one from before a parameter was added cannot draw this layout.
			float Known = 0.f;
			if ((Screen->bSpeedOnly && !ScreenBase->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("SpeedOnly")), Known))
				|| (Screen->HasTachBar() && !ScreenBase->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("Gear")), Known)))
			{
				UE_LOG(LogTemp, Warning, TEXT("Speed display material is stale. Rebuild M_OsdsCarScreen with OsdsBuildWorldMaterials."));
				Materials.Add(MaterialIndex, MID);
				return MID;
			}
			const FOsdsGltfMaterial& Author = Built->Model.Materials[MaterialIndex];
			UTexture* Texture = Built->Model.ImageFiles.IsValidIndex(Author.BaseColorImage)
				? ColourPicture(Built->Model.ImageFiles[Author.BaseColorImage]) : nullptr;
			UMaterialInstanceDynamic* ScreenMID = UMaterialInstanceDynamic::Create(ScreenBase, this);
			if (Texture) ScreenMID->SetTextureParameterValue(TEXT("BaseTexture"), Texture);
			const FOsdsScreenSpec& S = *Screen;
			ScreenMID->SetVectorParameterValue(TEXT("TexSize"), FLinearColor(S.TextureSize.X, S.TextureSize.Y, 0.f, 0.f));
			ScreenMID->SetScalarParameterValue(TEXT("FlipV"), S.bFlipV ? 1.f : 0.f);
			// A plain background point: inside the speed box's own corner.
			const double ClearX = (S.SpeedBox.X + 2.0) / S.TextureSize.X, ClearY = (S.SpeedBox.Y + 2.0) / S.TextureSize.Y;
			ScreenMID->SetVectorParameterValue(TEXT("Clear"), FLinearColor(ClearX, S.bFlipV ? 1.0 - ClearY : ClearY, 0.f, 0.f));
			ScreenMID->SetVectorParameterValue(TEXT("Centre"), FLinearColor(S.TachCentre.X, S.TachCentre.Y, 0.f, 0.f));
			ScreenMID->SetVectorParameterValue(TEXT("Band"), FLinearColor(S.TachBand.X, S.TachBand.Y, 0.f, 0.f));
			ScreenMID->SetVectorParameterValue(TEXT("Arc"), FLinearColor(S.TachStartDeg, S.TachDegPerThousand, S.TachPaintedEndDeg, 0.f));
			ScreenMID->SetVectorParameterValue(TEXT("SpeedMin"), FLinearColor(S.SpeedBox.X, S.SpeedBox.Y, 0.f, 0.f));
			ScreenMID->SetVectorParameterValue(TEXT("SpeedMax"), FLinearColor(S.SpeedBox.Z, S.SpeedBox.W, 0.f, 0.f));
			if (S.bSpeedOnly)
			{
				ScreenMID->SetScalarParameterValue(TEXT("SpeedOnly"), 1.f);
			}
			if (S.HasTachBar())
			{
				ScreenMID->SetVectorParameterValue(TEXT("BarMin"), FLinearColor(S.TachBar.X, S.TachBar.Y, 0.f, 0.f));
				ScreenMID->SetVectorParameterValue(TEXT("BarMax"), FLinearColor(S.TachBar.Z, S.TachBar.W, S.TachBarRpm, 0.f));
				ScreenMID->SetVectorParameterValue(TEXT("GearMin"), FLinearColor(S.GearBox.X, S.GearBox.Y, 0.f, 0.f));
				ScreenMID->SetVectorParameterValue(TEXT("GearMax"), FLinearColor(S.GearBox.Z, S.GearBox.W, 0.f, 0.f));
			}
			if (S.HasUnit())
			{
				ScreenMID->SetVectorParameterValue(TEXT("UnitMin"), FLinearColor(S.SpeedUnitBox.X, S.SpeedUnitBox.Y, 0.f, 0.f));
				ScreenMID->SetVectorParameterValue(TEXT("UnitMax"), FLinearColor(S.SpeedUnitBox.Z, S.SpeedUnitBox.W, 0.f, 0.f));
			}
			ScreenMID->SetScalarParameterValue(TEXT("Backlight"), static_cast<float>(S.Backlight));
			MID = ScreenMID;
			ScreenMaterial = ScreenMID;
		}
	}
	// Mirror glass reflects the rearward capture.
	if (Role == EOsdsCarMaterialRole::MirrorGlass)
	{
		if (UMaterialInterface* MirrorBase = OsdsCarMirror::Get())
		{
			MID = UMaterialInstanceDynamic::Create(MirrorBase, this);
			if (MirrorTarget)
			{
				MID->SetTextureParameterValue(TEXT("Capture"), MirrorTarget);
				MID->SetScalarParameterValue(TEXT("HasCapture"), 1.f);
			}
			MirrorMaterials.Add(MID);
		}
	}
	if (Role == EOsdsCarMaterialRole::Paint) FOsdsCarWeather::Set(MID, ShownPaintWeather);
	Materials.Add(MaterialIndex, MID);
	if (Role == EOsdsCarMaterialRole::LampRear)
	{
		RearLamps.Add(MID);
	}
	else if (Role == EOsdsCarMaterialRole::LampFront)
	{
		FrontLamps.Add(MID);
	}
	return MID;
}

UStaticMeshComponent* UOsdsCarPresentationComponent::MakeMeshComponent(USceneComponent* Parent, FName Name, UStaticMesh* Mesh,
	const FTransform& Relative, const TArray<int32>& SectionMaterials)
{
	if (!Mesh)
	{
		return nullptr;
	}
	// Unique names: an actor may carry several cars, and a re-initialised car's
	// old parts keep their names until garbage collection.
	UObject* Outer = GetOwner() ? static_cast<UObject*>(GetOwner()) : static_cast<UObject*>(this);
	UStaticMeshComponent* Component = NewObject<UStaticMeshComponent>(Outer, FreeName(Outer, UStaticMeshComponent::StaticClass(), Name));
	Component->SetMobility(EComponentMobility::Movable);
	Component->SetupAttachment(Parent);
	Component->SetRelativeTransform(Relative);
	Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Component->SetCanEverAffectNavigation(false);
	Component->SetStaticMesh(Mesh);
	bool bAllGlass = SectionMaterials.Num() > 0;
	for (int32 Slot = 0; Slot < SectionMaterials.Num(); ++Slot)
	{
		Component->SetMaterial(Slot, MaterialFor(SectionMaterials[Slot]));
		bAllGlass &= OsdsCarMaterials::MasterFor(Built->RoleOf(SectionMaterials[Slot]), nullptr) == EOsdsCarMaster::Glass;
	}
	// Glass and lenses let the sun into the cabin.
	Component->SetCastShadow(!bAllGlass);
	// No screen-space contact shadows from the car's own parts: from the driver's seat the
	// binnacle, column and dash are a few centimetres apart in depth, and the screen-space march
	// drew black stair-stepped streaks across them in direct sun (release review, Miata binnacle).
	// The virtual shadow map already draws the car's shadows.
	Component->bCastContactShadow = false;
	Component->RegisterComponent();
	Parts.Add(Component);
	return Component;
}

bool UOsdsCarPresentationComponent::InitializeForCar(const FString& InCarId)
{
	ClearParts();
	CarId = InCarId;
	LastError.Reset();
	Built = OsdsCarAssets::Get(InCarId, LastError);
	if (!Built.IsValid())
	{
		UE_LOG(LogTemp, Error, TEXT("OSDS car presentation: %s"), *LastError);
		return false;
	}
	RigLog = Built->Log;
	PaintWeather = RoadsideWeather(GetWorld());
	ShownPaintWeather = PaintWeather.Parameter();
	bOwnPaintWeather = false;
	SteeringRatio = Built->SteeringRatio;
	DriverEyeCm = Built->DriverEyeCm;
	RoofCm = Built->Body.Mesh.IsValid() ? Built->Body.Mesh->GetBoundingBox().Max.Z : 0.0;
	for (int32 W = 0; W < 4; ++W)
	{
		StaticHubs[W] = Built->HubsCm[W];
	}

	auto AddPart = [this](USceneComponent* Parent, const FOsdsBuiltPart& Part, const FTransform& Relative) -> UStaticMeshComponent*
	{
		UStaticMeshComponent* Solid = MakeMeshComponent(Parent, Part.Name, Part.Mesh.Get(), Relative, Part.MeshMaterials);
		MakeMeshComponent(Parent, FName(Part.Name.ToString() + TEXT("_glass")), Part.Glass.Get(), Relative, Part.GlassMaterials);
		return Solid;
	};
	AddPart(this, Built->Body, FTransform::Identity);
	for (USceneComponent* Part : Parts)
	{
		UStaticMeshComponent* Mesh = Cast<UStaticMeshComponent>(Part);
		if (Mesh && Built->Body.Glass.IsValid() && Mesh->GetStaticMesh() == Built->Body.Glass.Get()) BodyGlass = Mesh;
	}
	for (int32 W = 0; W < 4; ++W)
	{
		UObject* Outer = GetOwner() ? static_cast<UObject*>(GetOwner()) : static_cast<UObject*>(this);
		const FName KnuckleName(*FString::Printf(TEXT("%s_knuckle"), *Built->Wheels[W].Name.ToString()));
		USceneComponent* Knuckle = NewObject<USceneComponent>(Outer, FreeName(Outer, USceneComponent::StaticClass(), KnuckleName));
		Knuckle->SetMobility(EComponentMobility::Movable);
		Knuckle->SetupAttachment(this);
		Knuckle->SetRelativeTransform(FTransform(StaticHubs[W]));
		Knuckle->RegisterComponent();
		Parts.Add(Knuckle);
		Knuckles.Add(Knuckle);
		Spinners.Add(AddPart(Knuckle, Built->Wheels[W], FTransform::Identity));
		AddPart(Knuckle, Built->Uprights[W], FTransform::Identity);
	}
	AddAddons();
	if (Built->bHasSteeringWheel)
	{
		SteeringRest = Built->SteeringWheel.PartToVehicle;
		SteeringWheelMesh = AddPart(this, Built->SteeringWheel, SteeringRest);
		if (SteeringWheelMesh)
		{
			// The turning wheel's own shadow drew black jagged tears on its spokes (where the spokes meet
			// the horn pad) in every turned frame, also with its shadow pages redrawn each frame; with the
			// wheel casting no shadow they are gone. Under the cowl the dash's own shadow covers it anyway.
			// -OsdsWheelShadow keeps it on to look at the fault.
			SteeringWheelMesh->ShadowCacheInvalidationBehavior = EShadowCacheInvalidationBehavior::Always;
			SteeringWheelMesh->SetCastShadow(FParse::Param(FCommandLine::Get(), TEXT("OsdsWheelShadow")));
		}
	}
	// The instruments: a live face over each of the model's dials (their needles are part of the
	// dash mesh and cannot turn), drawn into a render target the face's material shows and lights.
	for (int32 D = 0; D < Built->DialParts.Num(); ++D)
	{
		const FOsdsBuiltPart& Part = Built->DialParts[D];
		UTextureRenderTarget2D* Target = NewObject<UTextureRenderTarget2D>(this);
		Target->RenderTargetFormat = RTF_RGBA8_SRGB;
		Target->ClearColor = FLinearColor::Black;
		const int32 SpecIndex = Built->Dials.IsValidIndex(D) ? Built->Dials[D].Spec : -1;
		// A straight scale's face is a strip: its target keeps the strip's shape (512 across).
		const FOsdsDialSpec* LinearSpec = Built->Profile.Dials.IsValidIndex(SpecIndex) && Built->Profile.Dials[SpecIndex].IsLinear() ? &Built->Profile.Dials[SpecIndex] : nullptr;
		const int32 TargetHigh = LinearSpec ? FMath::Clamp(4 * FMath::RoundToInt(128.0 * LinearSpec->Radius / (LinearSpec->LengthM * 0.5 + 0.6 * LinearSpec->Radius)), 32, 512) : 256;
		Target->InitAutoFormat(LinearSpec ? 512 : 256, TargetHigh);
		Target->UpdateResourceImmediate(true);
		DialTargets.Add(Target);
		DialShown.Add(0.0);
		const bool bFace = !Built->Profile.Dials.IsValidIndex(SpecIndex) || Built->Profile.Dials[SpecIndex].bFace;
		// The face's own material comes before its part: the part would take the shared one, and every parked car would show one dial.
		UMaterialInstanceDynamic* Face = bFace ? MaterialFor(OsdsCarAssets::DialMaterialIndex(D), true) : nullptr;
		if (bFace)
		{
			AddPart(this, Part, Part.PartToVehicle);
		}
		if (Face)
		{
			Face->SetTextureParameterValue(TEXT("BaseTexture"), Target);
			Face->SetTextureParameterValue(TEXT("EmissiveTexture"), Target);
			Face->SetVectorParameterValue(TEXT("BaseColor"), FLinearColor(0.8f, 0.8f, 0.8f, 1.f));
			Face->SetVectorParameterValue(TEXT("TextureFlags"), FLinearColor(1.f, 0.f, 0.f, 0.f));
			FLinearColor Extra(0.f, 0.f, 0.f, 0.f);
			Face->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("Extra")), Extra);
			Extra.B = 1.f;
			Face->SetVectorParameterValue(TEXT("Extra"), Extra);
			// The marks white paint lit from behind (about 250 nits, so they read in the shade under the cowl), the face black.
			Face->SetVectorParameterValue(TEXT("Emissive"), FLinearColor(1.f, 1.f, 1.f, 250.f));
		}
		if (bFace)
		{
			DrawDialFace(D);
		}
		// The needle over it, an orange-red pointer lit from behind as the marks are.
		UStaticMeshComponent* Needle = nullptr;
		if (Built->NeedleParts.IsValidIndex(D))
		{
			const FOsdsBuiltPart& NeedlePart = Built->NeedleParts[D];
			Needle = AddPart(this, NeedlePart, NeedlePart.PartToVehicle);
			if (Needle) Needle->SetCastShadow(false);
			if (UMaterialInstanceDynamic* Paint = MaterialFor(OsdsCarAssets::NeedleMaterialIndex(D)))
			{
				Paint->SetVectorParameterValue(TEXT("BaseColor"), FLinearColor(0.9f, 0.22f, 0.04f, 1.f));
				Paint->SetVectorParameterValue(TEXT("TextureFlags"), FLinearColor(0.f, 0.f, 0.f, 0.f));
				Paint->SetVectorParameterValue(TEXT("Emissive"), FLinearColor(1.f, 0.3f, 0.06f, 40.f));
			}
		}
		Needles.Add(Needle);
		NeedleRest.Add(Part.PartToVehicle);
	}
	ApplyVisualState(FOsdsCarVisualState());
	return true;
}

double UOsdsCarPresentationComponent::DialTarget(const FString& Quantity, const FOsdsCarVisualState& State)
{
	if (Quantity == TEXT("speed_mph")) return FMath::Abs(State.SpeedMps) * 2.2369362921;
	if (Quantity == TEXT("speed_kmh")) return FMath::Abs(State.SpeedMps) * 3.6;
	if (Quantity == TEXT("rpm")) return State.bEngineRunning ? State.EngineRpm : 0.0;
	// No cooling or fuel model yet: a warm engine at mid-scale and a tank three-quarters full.
	if (Quantity == TEXT("coolant")) return State.bEngineRunning ? 0.5 : 0.0;
	if (Quantity == TEXT("fuel")) return 0.72;
	// Oil pressure rises with engine speed to the relief valve's pressure.
	if (Quantity == TEXT("oil_pressure")) return State.bEngineRunning ? FMath::Clamp(0.3 + 0.55 * State.EngineRpm / 4000.0, 0.0, 0.85) : 0.0;
	if (Quantity == TEXT("boost_psi")) return State.bEngineRunning ? FMath::Max(State.BoostPsi, 0.f) : 0.0;
	// Not simulated: steady values of a warm, healthy engine, at rest when it is stopped (estimates).
	if (Quantity == TEXT("oil_temp_c")) return State.bEngineRunning ? 95.0 : 0.0;
	if (Quantity == TEXT("volts")) return State.bEngineRunning ? 13.8 : 0.0;
	if (Quantity == TEXT("fuel_psi")) return State.bEngineRunning ? 7.0 : 0.0; // a carburettor's pump
	return 0.0;
}

double UOsdsCarPresentationComponent::GetDialValue(const FString& Quantity) const
{
	for (int32 D = 0; Built.IsValid() && D < Built->Dials.Num() && D < DialShown.Num(); ++D)
	{
		const int32 Spec = Built->Dials[D].Spec;
		if (Built->Profile.Dials.IsValidIndex(Spec) && Built->Profile.Dials[Spec].Quantity == Quantity)
		{
			return DialShown[D];
		}
	}
	return std::numeric_limits<double>::quiet_NaN();
}

double UOsdsCarPresentationComponent::GetScreenSpeed(FString& OutUnit) const
{
	OutUnit.Reset();
	if (!ScreenMaterial || !Built.IsValid() || !Built->Profile.Screen.IsSet() || !Built->Profile.Screen->HasUnit())
	{
		return std::numeric_limits<double>::quiet_NaN();
	}
	OutUnit = OsdsSpeedUnits::Label(bScreenSpeedMetric ? EOsdsSpeedUnits::Kmh : EOsdsSpeedUnits::Mph);
	return ScreenSpeed;
}

double UOsdsCarPresentationComponent::NeedleAngleRad(const FOsdsDialSpec& Dial, double Value)
{
	const double Range = Dial.MaxValue - Dial.MinValue;
	// A needle rests a hair below its stop pin and can swing a little past the last mark.
	const double T = FMath::Abs(Range) > 1e-9 ? FMath::Clamp((Value - Dial.MinValue) / Range, -0.02, 1.02) : 0.0;
	return FMath::DegreesToRadians(Dial.StartDeg + Dial.SweepDeg * T);
}

void UOsdsCarPresentationComponent::UpdateDials(float DeltaTime)
{
	const FOsdsScreenSpec* Screen = ScreenMaterial && Built.IsValid() && Built->Profile.Screen.IsSet() ? &Built->Profile.Screen.GetValue() : nullptr;
	if (Screen && Screen->HasUnit())
	{
		const EOsdsSpeedUnits Units = OsdsSpeedUnits::Get();
		ScreenSpeed = FMath::Min(999, OsdsSpeedUnits::Shown(LastState.SpeedMps, Units));
		bScreenSpeedMetric = Units == EOsdsSpeedUnits::Kmh;
		// Mph is the existing material's digit input. The original layout sets its own unit label.
		ScreenMaterial->SetScalarParameterValue(TEXT("Mph"), static_cast<float>(ScreenSpeed));
		ScreenMaterial->SetScalarParameterValue(TEXT("Metric"), bScreenSpeedMetric ? 1.f : 0.f);
	}
	else if (Screen)
	{
		ScreenMaterial->SetScalarParameterValue(TEXT("Mph"), static_cast<float>(DialTarget(TEXT("speed_mph"), LastState)));
	}
	if (Screen && !Screen->bSpeedOnly)
	{
		// A digital tachometer's arc follows the engine closely (about 0.05 s); the speed as the car's.
		const double Target = DialTarget(TEXT("rpm"), LastState);
		ScreenRpm += (Target - ScreenRpm) * (1.0 - FMath::Exp(-FMath::Max(DeltaTime, 0.f) / 0.05));
		ScreenMaterial->SetScalarParameterValue(TEXT("Rpm"), static_cast<float>(ScreenRpm));
		if (Screen->HasTachBar()) ScreenMaterial->SetScalarParameterValue(TEXT("Gear"), static_cast<float>(LastState.Gear));
	}
	if (!Built.IsValid() || Needles.IsEmpty())
	{
		return;
	}
	// Needles follow with a needle's own lag (about 0.12 s) and turn as meshes: no redraw.
	const double Follow = 1.0 - FMath::Exp(-FMath::Max(DeltaTime, 0.f) / 0.12);
	for (int32 D = 0; D < Needles.Num() && D < Built->Dials.Num(); ++D)
	{
		const int32 Spec = Built->Dials[D].Spec;
		if (!Built->Profile.Dials.IsValidIndex(Spec)) continue;
		const FOsdsDialSpec& Dial = Built->Profile.Dials[Spec];
		// A tachometer's needle is light and fast (it follows a gear change within about a tenth of a
		// second); the others keep the slower needle lag.
		const double DialFollow = Dial.Quantity == TEXT("rpm") ? 1.0 - FMath::Exp(-FMath::Max(DeltaTime, 0.f) / 0.04) : Follow;
		DialShown[D] += (DialTarget(Dial.Quantity, LastState) - DialShown[D]) * DialFollow;
		if (UStaticMeshComponent* Needle = Needles[D])
		{
			if (Dial.IsLinear())
			{
				// A straight scale: the bar slides along the part's +Y (to the right), centred on the scale.
				const double Range = Dial.MaxValue - Dial.MinValue;
				const double T = FMath::Abs(Range) > 1e-9 ? FMath::Clamp((DialShown[D] - Dial.MinValue) / Range, -0.01, 1.01) : 0.0;
				const double AlongCm = (T - 0.5) * Dial.LengthM * 100.0;
				Needle->SetRelativeTransform(FTransform(FVector(0.0, AlongCm, 0.0)) * NeedleRest[D]);
			}
			else
			{
				// The part's +X is 12 o'clock and +Y 3 o'clock, so clockwise is a turn about +Z.
				const FQuat Turn(FVector::UpVector, NeedleAngleRad(Dial, DialShown[D]));
				Needle->SetRelativeTransform(FTransform(Turn) * NeedleRest[D]);
			}
		}
	}
}

void UOsdsCarPresentationComponent::DrawDialFace(int32 Index)
{
	if (!Built.IsValid() || !DialTargets.IsValidIndex(Index) || !DialTargets[Index] || !GEngine) return;
	const int32 Spec = Built->Dials[Index].Spec;
	if (!Built->Profile.Dials.IsValidIndex(Spec)) return;
	const FOsdsDialSpec& Dial = Built->Profile.Dials[Spec];
	UTextureRenderTarget2D* Target = DialTargets[Index];
	UKismetRenderingLibrary::ClearRenderTarget2D(this, Target, FLinearColor::Black);
	UCanvas* Canvas = nullptr;
	FVector2D Size;
	FDrawToRenderTargetContext Context;
	UKismetRenderingLibrary::BeginDrawCanvasToRenderTarget(this, Target, Canvas, Size, Context);
	if (!Canvas)
	{
		return;
	}
	const double Range = Dial.MaxValue - Dial.MinValue;
	const FLinearColor Ink(0.92f, 0.92f, 0.9f, 1.f);
	if (Dial.IsLinear())
	{
		// A straight (ribbon) scale: ticks along a line across the middle, numerals above, a caption below.
		const double Margin = 0.6 * Dial.Radius / (Dial.LengthM + 1.2 * Dial.Radius) * Size.X;
		auto Xof = [&](double V) { return Margin + (Size.X - 2.0 * Margin) * (Range != 0.0 ? (V - Dial.MinValue) / Range : 0.0); };
		const double Mid = Size.Y * 0.55;
		Canvas->K2_DrawLine(FVector2D(Xof(Dial.MinValue), Mid + Size.Y * 0.2), FVector2D(Xof(Dial.MaxValue), Mid + Size.Y * 0.2), 2.f, Ink);
		UFont* LineFont = GEngine->GetLargeFont();
		const int32 Steps = Dial.MajorStep > 0.0 ? FMath::RoundToInt(Range / Dial.MajorStep) : 0;
		for (int32 M = 0; M <= Steps && M <= 60; ++M)
		{
			const double V = Dial.MinValue + M * Dial.MajorStep;
			Canvas->K2_DrawLine(FVector2D(Xof(V), Mid), FVector2D(Xof(V), Mid + Size.Y * 0.2), 5.f, Ink);
			for (int32 K = 1; K <= Dial.MinorPerMajor && M < Steps; ++K)
			{
				const double Vm = V + Dial.MajorStep * K / (Dial.MinorPerMajor + 1);
				Canvas->K2_DrawLine(FVector2D(Xof(Vm), Mid + Size.Y * 0.1), FVector2D(Xof(Vm), Mid + Size.Y * 0.2), 3.f, Ink);
			}
			if (LineFont)
			{
				Canvas->K2_DrawText(LineFont, FString::Printf(TEXT("%d"), FMath::RoundToInt(V / FMath::Max(Dial.LabelDivisor, 1e-6))), FVector2D(Xof(V), Size.Y * 0.28),
					FVector2D(1.4, 1.4), Ink, 0.f, FLinearColor::Transparent, FVector2D::ZeroVector, true, true, false, FLinearColor::Black);
			}
		}
		if (LineFont && !Dial.Caption.IsEmpty())
		{
			Canvas->K2_DrawText(LineFont, Dial.Caption, FVector2D(Size.X * 0.5, Size.Y * 0.9), FVector2D(0.9, 0.9), Ink, 0.f, FLinearColor::Transparent,
				FVector2D::ZeroVector, true, true, false, FLinearColor::Black);
		}
		UKismetRenderingLibrary::EndDrawCanvasToRenderTarget(this, Context);
		return;
	}
	const FVector2D C = Size * 0.5;
	const double R = Size.X * 0.5;
	auto Angle = [&Dial](double V) { return NeedleAngleRad(Dial, V); };
	// Clockwise from 12 o'clock with the canvas's y down.
	auto At = [&](double A, double Fraction) { return C + FVector2D(FMath::Sin(A), -FMath::Cos(A)) * R * Fraction; };
	const FLinearColor Mark(0.92f, 0.92f, 0.9f, 1.f), Red(0.85f, 0.08f, 0.05f, 1.f);
	UFont* Font = GEngine->GetMediumFont();
	// Radius in metres: the small gauges are under 4 cm.
	const bool bSmall = Dial.Radius < 0.04;
	const int32 Majors = Dial.MajorStep > 0.0 ? FMath::RoundToInt(Range / Dial.MajorStep) : 0;
	for (int32 M = 0; M <= Majors && M <= 40; ++M)
	{
		const double V = Dial.MinValue + M * Dial.MajorStep;
		const bool bRed = Dial.RedFrom > 0.0 && V >= Dial.RedFrom - 1e-6;
		const double A = Angle(V);
		Canvas->K2_DrawLine(At(A, 0.80), At(A, 0.96), bSmall ? 5.f : 4.f, bRed ? Red : Mark);
		if (!bSmall && M < Majors)
		{
			for (int32 K = 1; K <= Dial.MinorPerMajor; ++K)
			{
				const double Vm = V + Dial.MajorStep * K / (Dial.MinorPerMajor + 1);
				const bool bRedMinor = Dial.RedFrom > 0.0 && Vm >= Dial.RedFrom - 1e-6;
				Canvas->K2_DrawLine(At(Angle(Vm), 0.88), At(Angle(Vm), 0.96), 2.f, bRedMinor ? Red : Mark);
			}
		}
		if (!bSmall && Font)
		{
			const FString Text = FString::Printf(TEXT("%d"), FMath::RoundToInt(V / FMath::Max(Dial.LabelDivisor, 1e-6)));
			Canvas->K2_DrawText(Font, Text, At(A, 0.62), FVector2D(1.35, 1.35), bRed ? Red : Mark, 0.f, FLinearColor::Transparent,
				FVector2D::ZeroVector, true, true, false, FLinearColor::Black);
		}
	}
	// The red zone as a band just inside the ticks.
	if (Dial.RedFrom > 0.0 && Dial.RedFrom < Dial.MaxValue)
	{
		for (double V = Dial.RedFrom; V < Dial.MaxValue; V += Range / 120.0)
		{
			Canvas->K2_DrawLine(At(Angle(V), 0.97), At(Angle(FMath::Min(V + Range / 120.0, Dial.MaxValue)), 0.97), 5.f, Red);
		}
	}
	if (Font)
	{
		const FVector2D LabelScale = bSmall ? FVector2D(2.6, 2.6) : FVector2D(1.1, 1.1);
		if (!Dial.StartLabel.IsEmpty())
			Canvas->K2_DrawText(Font, Dial.StartLabel, At(Angle(Dial.MinValue), 0.58), LabelScale, Mark, 0.f, FLinearColor::Transparent, FVector2D::ZeroVector, true, true, false, FLinearColor::Black);
		if (!Dial.EndLabel.IsEmpty())
			Canvas->K2_DrawText(Font, Dial.EndLabel, At(Angle(Dial.MaxValue), 0.58), LabelScale, Dial.RedFrom > 0.0 ? Red : Mark, 0.f, FLinearColor::Transparent, FVector2D::ZeroVector, true, true, false, FLinearColor::Black);
		if (!Dial.Caption.IsEmpty())
			Canvas->K2_DrawText(Font, Dial.Caption, C + FVector2D(0.0, R * (bSmall ? 0.42 : 0.38)), bSmall ? FVector2D(1.8, 1.8) : FVector2D(0.95, 0.95), Mark, 0.f,
				FLinearColor::Transparent, FVector2D::ZeroVector, true, true, false, FLinearColor::Black);
	}
	UKismetRenderingLibrary::EndDrawCanvasToRenderTarget(this, Context);
}

void UOsdsCarPresentationComponent::SetWheelStateProvider(TScriptInterface<IOsdsWheelStateProvider> Provider)
{
	StateProvider = Provider;
}

TArray<FVector> UOsdsCarPresentationComponent::GetHeadLampLocations() const
{
	return Built.IsValid() ? Built->HeadLampsCm : TArray<FVector>();
}

const FOsdsCarPresentationProfile* UOsdsCarPresentationComponent::GetProfile() const
{
	return Built.IsValid() ? &Built->Profile : nullptr;
}

bool UOsdsCarPresentationComponent::SetLivery(int32 Index)
{
	if (!Built.IsValid() || bSharedMaterials) return false;
	const bool bSteps = OsdsCarTextures::IsOn();
	const OsdsCarTextures::EState State = bSteps ? OsdsCarTextures::WantLivery(*Built, Index) : OsdsCarTextures::EState::Ready;
	const bool bWait = State == OsdsCarTextures::EState::Waiting;
	bool bAny = false, bPictures = false;
	for (const TPair<int32, TObjectPtr<UMaterialInstanceDynamic>>& Pair : Materials)
	{
		if (!Pair.Value || !Built->Model.Materials.IsValidIndex(Pair.Key)) continue;
		const FOsdsGltfMaterial& Author = Built->Model.Materials[Pair.Key];
		if (const FLinearColor* Colour = Built->Liveries.IsValidIndex(Index) ? Built->Liveries[Index].Find(Author.Name) : nullptr)
		{
			Pair.Value->SetVectorParameterValue(TEXT("BaseColor"), *Colour);
			if (Built->RoleOf(Pair.Key) == EOsdsCarMaterialRole::Paint)
			{
				// Race paint is a solid colour: with the car's own metal flake a white one is silver.
				FLinearColor Surface = Pair.Value->K2_GetVectorParameterValue(TEXT("Surface")), Detail = Pair.Value->K2_GetVectorParameterValue(TEXT("Detail"));
				Surface.R = 0.f;
				Detail.G = 0.f;
				Pair.Value->SetVectorParameterValue(TEXT("Surface"), Surface);
				Pair.Value->SetVectorParameterValue(TEXT("Detail"), Detail);
			}
			bAny = true;
		}
		const FString Livery = OsdsCarTextures::LiveryFile(Built->Model, Author.BaseColorImage, Index);
		if (Livery.IsEmpty()) continue;
		if (bWait)
		{
			bAny = bPictures = true;
			continue;
		}
		UTexture2D* Texture = bSteps ? OsdsCarTextures::Find(Livery, OsdsCarTextures::EKind::Colour) : OsdsCarMaterials::LoadTexture(Livery, true, false);
		if (!Texture) continue;
		Pair.Value->SetTextureParameterValue(TEXT("BaseTexture"), Texture);
		bAny = true;
	}
	// The car's own pictures stay until the livery's are here (TickComponent). The car is never hidden for it: it is solid and may
	// be rolling already, and whether the actor shows is the race's to say (UOsdsRaceSubsystem::DriveRacer).
	WaitingLivery = bWait && bPictures ? Index : INDEX_NONE;
	return bAny;
}

bool UOsdsCarPresentationComponent::SetPaintColor(const FLinearColor& Linear, bool bOverPicture)
{
	if (!Built.IsValid())
	{
		return false;
	}
	if (bSharedMaterials)
	{
		// The paint came with UseSharedMaterials; other cars draw with the same materials.
		return false;
	}
	bool bAny = false;
	for (const TPair<int32, TObjectPtr<UMaterialInstanceDynamic>>& Pair : Materials)
	{
		if (!Pair.Value || Built->RoleOf(Pair.Key) != EOsdsCarMaterialRole::Paint) continue;
		const FOsdsGltfMaterial* Author = Built->Model.Materials.IsValidIndex(Pair.Key) ? &Built->Model.Materials[Pair.Key] : nullptr;
		if (Author && Built->Model.ImageFiles.IsValidIndex(Author->BaseColorImage))
		{
			if (!bOverPicture) continue; // an atlas carries its own colour
			FLinearColor Flags = Pair.Value->K2_GetVectorParameterValue(TEXT("TextureFlags"));
			Flags.R = 0.f;
			Pair.Value->SetVectorParameterValue(TEXT("TextureFlags"), Flags);
		}
		Pair.Value->SetVectorParameterValue(TEXT("BaseColor"), Linear);
		bAny = true;
	}
	return bAny;
}

void UOsdsCarPresentationComponent::SetParked(float GlassNearCm, float GlassFarCm, float DrawDistanceCm)
{
	SetComponentTickEnabled(false);
	if (!Built.IsValid())
	{
		return;
	}
	using R = EOsdsCarMaterialRole;
	auto FarMaterial = [this](int32 MaterialIndex) -> UMaterialInstanceDynamic*
	{
		const R Role = Built->RoleOf(MaterialIndex);
		// The far copy depends on the role only: cars with shared materials share it too.
		const FString Key = FString::Printf(TEXT("far|%p|%d"), GetWorld(), static_cast<int32>(Role));
		if (bSharedMaterials)
		{
			if (UMaterialInstanceDynamic* Shared = FindSharedCarMaterial(Key)) return Shared;
		}
		FLinearColor Base(0.012f, 0.014f, 0.016f), Surface(0.f, 0.06f, 1.f, 0.02f);
		if (Role == R::LampRear) Base = FLinearColor(0.22f, 0.006f, 0.005f);
		else if (Role == R::LampAmber) Base = FLinearColor(0.45f, 0.16f, 0.01f);
		else if (Role == R::LampFront) Base = FLinearColor(0.35f, 0.36f, 0.37f);
		UObject* MaterialOuter = bSharedMaterials && GetWorld() ? static_cast<UObject*>(GetWorld()) : static_cast<UObject*>(this);
		UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(OsdsCarMaterials::GetMaster(EOsdsCarMaster::Opaque), MaterialOuter);
		MID->SetVectorParameterValue(TEXT("BaseColor"), Base);
		MID->SetVectorParameterValue(TEXT("Surface"), Surface);
		MID->SetVectorParameterValue(TEXT("Detail"), FLinearColor(0.f, 0.f, 0.f, 1.f));
		MID->SetVectorParameterValue(TEXT("TextureFlags"), FLinearColor(0.f, 0.f, 0.f, 0.f));
		MID->SetVectorParameterValue(TEXT("Extra"), FLinearColor(0.f, 0.f, 0.f, 0.f));
		MID->SetVectorParameterValue(TEXT("Emissive"), FLinearColor(0.f, 0.f, 0.f, 0.f));
		if (bSharedMaterials) SharedCarMaterials.Add(Key, MID);
		return MID;
	};
	const FOsdsBuiltPart* AllParts[] = { &Built->Body, &Built->Wheels[0], &Built->Wheels[1], &Built->Wheels[2], &Built->Wheels[3],
		&Built->Uprights[0], &Built->Uprights[1], &Built->Uprights[2], &Built->Uprights[3], &Built->SteeringWheel };
	TArray<UStaticMeshComponent*> Existing;
	for (USceneComponent* Component : Parts)
	{
		if (UStaticMeshComponent* Mesh = Cast<UStaticMeshComponent>(Component)) Existing.Add(Mesh);
	}
	for (UStaticMeshComponent* Part : Existing)
	{
		Part->SetCullDistance(DrawDistanceCm);
		Part->bAffectDistanceFieldLighting = false;
		const FOsdsBuiltPart* Glass = nullptr;
		for (const FOsdsBuiltPart* P : AllParts)
		{
			if (P->Glass.IsValid() && P->Glass.Get() == Part->GetStaticMesh()) Glass = P;
		}
		if (Glass)
		{
			Part->SetCullDistance(GlassNearCm);
			UObject* Outer = GetOwner() ? static_cast<UObject*>(GetOwner()) : static_cast<UObject*>(this);
			UStaticMeshComponent* Far = NewObject<UStaticMeshComponent>(Outer, FreeName(Outer, UStaticMeshComponent::StaticClass(), FName(Part->GetName() + TEXT("_far"))));
			Far->SetMobility(EComponentMobility::Movable);
			Far->SetupAttachment(Part->GetAttachParent());
			Far->SetRelativeTransform(Part->GetRelativeTransform());
			Far->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Far->SetCanEverAffectNavigation(false);
			Far->SetStaticMesh(Part->GetStaticMesh());
			for (int32 Slot = 0; Slot < Glass->GlassMaterials.Num(); ++Slot)
			{
				Far->SetMaterial(Slot, FarMaterial(Glass->GlassMaterials[Slot]));
			}
			Far->SetCastShadow(false);
			Far->MinDrawDistance = GlassNearCm;
			Far->SetCullDistance(GlassFarCm);
			Far->bAffectDistanceFieldLighting = false;
			Far->RegisterComponent();
			Parts.Add(Far);
		}
		Part->MarkRenderStateDirty();
	}
}

FVector UOsdsCarPresentationComponent::GetStaticHubLocation(int32 Wheel) const
{
	return Wheel >= 0 && Wheel < 4 ? StaticHubs[Wheel] : FVector::ZeroVector;
}

void UOsdsCarPresentationComponent::ApplyVisualState(const FOsdsCarVisualState& State)
{
	if (!Built.IsValid())
	{
		return;
	}
	for (int32 W = 0; W < Knuckles.Num() && W < 4; ++W)
	{
		const FOsdsWheelVisualState& Wheel = State.Wheels[W];
		Knuckles[W]->SetRelativeTransform(KnuckleTransform(StaticHubs[W], Wheel, W == 0 || W == 2));
		if (Spinners.IsValidIndex(W) && Spinners[W])
		{
			Spinners[W]->SetRelativeRotation(SpinRotation(Wheel.SpinAngleRad));
		}
	}
	const double WheelTarget = State.bHasSteeringWheel ? State.SteeringWheelRad
		: SteeringWheelAngleFor(State.Wheels[0].SteerAngleRad, State.Wheels[1].SteerAngleRad, GetWheelSteeringRatio());
	// The rim on screen never turns faster than hands can (963 deg/s, NHTSA's fastest sustained
	// test-driver input): a reset, a replay settling or a frame hitch would otherwise spin it in
	// one frame and smear a doubled rim across the dash.
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	// (No clock between two states, as in a test or the first frame: straight to the angle.)
	if (SteeringWheelTime < 0.0 || Now <= SteeringWheelTime)
	{
		SteeringWheelAngle = WheelTarget;
	}
	else
	{
		const double Step = FMath::DegreesToRadians(963.0) * FMath::Clamp(Now - SteeringWheelTime, 0.0, 0.1);
		SteeringWheelAngle += FMath::Clamp(WheelTarget - SteeringWheelAngle, -Step, Step);
	}
	SteeringWheelTime = Now;
	if (SteeringWheelMesh)
	{
		// Local X runs along the column away from the driver, Y to his right,
		// Z to the rim's top: a positive angle about X carries the top toward
		// -Y, anticlockwise as the driver sees it (a left turn).
		SteeringWheelMesh->SetRelativeRotation(SteeringRest.GetRotation() * SteeringWheelTurn(SteeringWheelAngle));
	}
	const int32 Level = State.bBrake ? 2 : (State.bLamps ? 1 : 0);
	if (Level != LampLevel)
	{
		LampLevel = Level;
		for (UMaterialInstanceDynamic* Lamp : RearLamps)
		{
			OsdsCarMaterials::SetLampLevel(Lamp, EOsdsCarMaterialRole::LampRear, static_cast<float>(Level));
		}
		for (UMaterialInstanceDynamic* Lamp : FrontLamps)
		{
			OsdsCarMaterials::SetLampLevel(Lamp, EOsdsCarMaterialRole::LampFront, State.bLamps ? 1.f : 0.f);
		}
	}
}

void UOsdsCarPresentationComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	OSDS_HITCH_SCOPE("tick: car look");
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (WaitingLivery != INDEX_NONE && Built.IsValid() && OsdsCarTextures::WantLivery(*Built, WaitingLivery) != OsdsCarTextures::EState::Waiting) SetLivery(WaitingLivery);
	EnvironmentCheck -= DeltaTime;
	if ((ClockMaterial || CabinFill) && EnvironmentCheck <= 0.f)
	{
		EnvironmentCheck = 1.f;
		if (const UOsdsEnvironmentSubsystem* Subsystem = UOsdsEnvironmentSubsystem::Get(GetWorld()))
		{
			if (const AOsdsEnvironment* Environment = Subsystem->GetEnvironment())
			{
				if (CabinFill) UpdateCabinFill(*Environment);
				if (ClockMaterial)
				{
					const FDateTime Local = Environment->GetLocalTime();
					const int32 Minutes = Local.GetHour() * 60 + Local.GetMinute();
					if (Minutes != ClockMinutes)
					{
						ClockMinutes = Minutes;
						ClockMaterial->SetScalarParameterValue(TEXT("Minutes"), static_cast<float>(Minutes));
					}
				}
			}
		}
	}
	if (MirrorCapture && !MirrorMaterials.IsEmpty())
	{
		// Every third frame (about 25 Hz at the High preset): what a mirror shows is small and
		// changes slowly next to the road ahead.
		static IConsoleVariable* Interval = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Mirrors.Interval"));
		const uint32 Every = static_cast<uint32>(FMath::Max(Interval ? Interval->GetInt() : 3, 1));
		if (MirrorCaptures == 1u)
		{
			// The first capture has rendered: show it (until then the glass shows its plain tint,
			// not the black of an empty target: 1.8 s of black glass after a long stall).
			for (UMaterialInstanceDynamic* Mirror : MirrorMaterials) { Mirror->SetScalarParameterValue(TEXT("HasCapture"), 1.f); }
		}
		if (MirrorCaptures < 2u && MirrorCaptures > 0u) ++MirrorCaptures;
		if (MirrorCaptures == 0u || ++MirrorFrame % Every == 0u)
		{
			if (MirrorCaptures == 0u) MirrorCaptures = 1u;
			MirrorCapture->CaptureSceneDeferred();
		}
		// osds.Mirrors.Dump 1: write the mirror's capture to Saved/MirrorCapture.png (once), to inspect it.
		static IConsoleVariable* Dump = IConsoleManager::Get().RegisterConsoleVariable(TEXT("osds.Mirrors.Dump"), 0,
			TEXT("1: write the mirror capture to Saved/MirrorCapture.png once (then resets to 0)."), ECVF_Default);
		if (Dump && Dump->GetInt() != 0 && MirrorTarget && MirrorCaptures >= 2u)
		{
			Dump->Set(0);
			if (FTextureRenderTargetResource* Res = MirrorTarget->GameThread_GetRenderTargetResource())
			{
				TArray<FColor> Px;
				FReadSurfaceDataFlags Flags(RCM_MinMax);
				if (Res->ReadPixels(Px, Flags) && Px.Num() == MirrorTarget->SizeX * MirrorTarget->SizeY)
				{
					for (FColor& C : Px) C.A = 255;
					TArray64<uint8> Png;
					FImageUtils::PNGCompressImageArray(MirrorTarget->SizeX, MirrorTarget->SizeY, TArrayView64<const FColor>(Px.GetData(), Px.Num()), Png);
					FFileHelper::SaveArrayToFile(Png, *FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("MirrorCapture.png")));
					UE_LOG(LogTemp, Display, TEXT("MIRRORDUMP %dx%d"), MirrorTarget->SizeX, MirrorTarget->SizeY);
				}
			}
		}
		const FTransform Eye = MirrorCapture->GetComponentTransform();
		const FVector Fwd = Eye.GetUnitAxis(EAxis::X), Right = Eye.GetUnitAxis(EAxis::Y), Up = Eye.GetUnitAxis(EAxis::Z);
		// Each glass as the driver set it: the line from the eye to the mirror's centre
		// reflects straight back (rear-view) or a little outward (door mirrors, the far one
		// more), slightly down. The passenger-side glass is convex (US: about 1.3 m radius).
		static const FVector Aims[3] = {
			FVector(-1.0, -0.21, -0.05).GetSafeNormal(), FVector(-1.0, 0.0, -0.01).GetSafeNormal(), FVector(-1.0, 0.32, -0.06).GetSafeNormal()};
		static const float Curvature[3] = {0.f, 0.f, 1.f / 130.f};
		const FTransform& Car = GetComponentTransform();
		OsdsCarMirror::FSky MirrorSky;
		if (CVarMirrorCloudMatch.GetValueOnGameThread() != 0)
		{
			const UOsdsEnvironmentSubsystem* Environments = UOsdsEnvironmentSubsystem::Get(GetWorld());
			if (const AOsdsEnvironment* Environment = Environments ? Environments->GetEnvironment() : nullptr)
			{
				MirrorSky = OsdsCarMirror::SkyFor(Environment->GetSunPosition().ApparentElevationDeg, Environment->DrawnCloudCover(), Environment->GetClosedDeck());
			}
		}
		// The eye is where the driver's camera (and the capture) sits.
		const FVector EyeCm = Car.InverseTransformPosition(Eye.GetLocation());
		for (UMaterialInstanceDynamic* Mirror : MirrorMaterials)
		{
			Mirror->SetVectorParameterValue(TEXT("Sky"), FLinearColor(MirrorSky.Ground, MirrorSky.CloudNits, MirrorSky.CloudShare, 0.f));
			Mirror->SetVectorParameterValue(TEXT("Fwd"), FLinearColor(Fwd.X, Fwd.Y, Fwd.Z, 0.f));
			Mirror->SetVectorParameterValue(TEXT("Right"), FLinearColor(Right.X, Right.Y, Right.Z, 0.f));
			Mirror->SetVectorParameterValue(TEXT("Up"), FLinearColor(Up.X, Up.Y, Up.Z, 0.f));
			for (int32 I = 0; I < 3 && Built.IsValid() && Built->MirrorsCm.IsValidIndex(I); ++I)
			{
				const FVector4& M = Built->MirrorsCm[I];
				if (M.W <= 0.0) continue;
				const FVector Centre(M);
				const FVector Normal = ((EyeCm - Centre).GetSafeNormal() + Aims[I]).GetSafeNormal();
				const FVector C = Car.TransformPosition(Centre), N = Car.TransformVectorNoScale(Normal);
				Mirror->SetVectorParameterValue(*FString::Printf(TEXT("C%d"), I), FLinearColor(C.X, C.Y, C.Z, 0.f));
				Mirror->SetVectorParameterValue(*FString::Printf(TEXT("N%d"), I), FLinearColor(N.X, N.Y, N.Z, 0.f));
				Mirror->SetScalarParameterValue(*FString::Printf(TEXT("K%d"), I), Curvature[I]);
			}
		}
	}
	if (StateProvider.GetInterface())
	{
		FOsdsCarVisualState State;
		if (StateProvider->GetCarVisualState(State))
		{
			ApplyVisualState(State);
			LastState = State;
		}
	}
	UpdateDials(DeltaTime);
	if (bPlayerDriven || bGlassRainShown) UpdateGlassRain(DeltaTime);
	UpdatePaintWeather(DeltaTime);
}

void UOsdsCarPresentationComponent::ShowGlassRain(bool bShow)
{
	if (bShow == bGlassRainShown || !BodyGlass || !Built.IsValid()) return;
	if (bShow && !GlassRainMaterial)
	{
		UMaterialInterface* Base = OsdsGlassRain::GetMaterial();
		if (!Base) return;
		GlassRainMaterial = UMaterialInstanceDynamic::Create(Base, this);
	}
	bGlassRainShown = bShow;
	for (int32 Slot = 0; Slot < Built->Body.GlassMaterials.Num() && Slot < BodyGlass->GetNumMaterials(); ++Slot)
	{
		// Windows only: lamp lenses share the mesh.
		const EOsdsCarMaterialRole Role = Built->RoleOf(Built->Body.GlassMaterials[Slot]);
		if (Role != EOsdsCarMaterialRole::Glass && Role != EOsdsCarMaterialRole::GlassDark) continue;
		BodyGlass->SetOverlayMaterial(bShow ? GlassRainMaterial.Get() : nullptr, true, Slot);
	}
}

void UOsdsCarPresentationComponent::UpdateGlassRain(float DeltaTime)
{
	if (!Built.IsValid() || !Built->Windscreen.bValid || !BodyGlass || !OsdsGlassRain::IsOn())
	{
		ShowGlassRain(false);
		return;
	}
	const UOsdsEnvironmentSubsystem* Environments = UOsdsEnvironmentSubsystem::Get(GetWorld());
	const AOsdsEnvironment* Environment = Environments ? Environments->GetEnvironment() : nullptr;
	const double RainMmPerH = Environment ? FOsdsWeather::RainRateMmPerH(Environment->GetWeather()) : 0.0;
	if (!GlassRain.IsValid()) GlassRain = MakeShared<FOsdsGlassRain>();
	// It goes on in the other views too, so the glass is as wet as it should be on the way back to the seat.
	GlassRain->Step(DeltaTime, RainMmPerH, LastState.SpeedMps, OsdsGlassRain::Wipers());
	ShowGlassRain(bSeatView && GlassRain->IsWet());
	if (bGlassRainShown && GlassRainMaterial)
	{
		GlassRain->Apply(*GlassRainMaterial, Built->Windscreen, DriverEyeCm.Y, OsdsGlassRain::Quality());
	}
}

static TAutoConsoleVariable<float> CVarCabinFillScale(
	TEXT("osds.Cabin.FillScale"), 1.0f,
	TEXT("Multiplier on the light that stands in for the sky bounce inside the cabin."),
	ECVF_Default);

static TAutoConsoleVariable<float> CVarCabinNightCandela(
	TEXT("osds.Cabin.NightCandela"), 1.5f,
	TEXT("The dash's own glow: the least light in the cabin, in candelas, so a driver makes out the controls at night."),
	ECVF_Default);

void UOsdsCarPresentationComponent::UpdateCabinFill(const AOsdsEnvironment& Environment)
{
	// Candelas of fill per lux of natural light on the ground: calibrated by eye against matched daylight
	// cockpit captures, where 2x the old fill brought back the controls (estimate). Using the incident
	// natural light keeps the headlamps to the exposure only.
	constexpr double CandelaPerNaturalLux = 0.02865;
	const double Scale = FMath::Max(CVarCabinFillScale.GetValueOnGameThread(), 0.0f);
	// At night the sky gives nothing and the cabin was black: a steady floor stands for the instrument
	// and dash lights (estimate, by eye; a real cabin is lit by them, not by the road).
	const double Daylight = Environment.GetNaturalGroundIlluminanceLux() * CandelaPerNaturalLux;
	const double Night = FMath::Max(CVarCabinNightCandela.GetValueOnGameThread(), 0.0f);
	CabinFill->SetIntensity(static_cast<float>(FMath::Max(Daylight, Night) * Scale));
}

void UOsdsCarPresentationComponent::SetCabinFillLive(bool bLive, USceneComponent* Parent, const FVector& RelativeEyeCm)
{
	if (!bLive)
	{
		if (CabinFill) { CabinFill->DestroyComponent(); CabinFill = nullptr; }
		return;
	}
	// The point light's size, reach and sky tint below are look-development values (estimate).
	if (!CabinFill && Parent)
	{
		// Diffuse sky bounce through the windows and roof openings. A broad source between the
		// seats and dash keeps the controls readable in shade without adding specular glare or
		// feeding the fill back into Lumen.
		CabinFill = NewObject<UPointLightComponent>(GetOwner() ? static_cast<UObject*>(GetOwner()) : static_cast<UObject*>(this), TEXT("CabinFill"));
		CabinFill->SetupAttachment(Parent);
		CabinFill->SetRelativeLocation(FVector(RelativeEyeCm.X + 45.0, 0.0, RelativeEyeCm.Z - 30.0));
		CabinFill->SetMobility(EComponentMobility::Movable);
		CabinFill->SetCastShadows(false);
		CabinFill->SetIntensityUnits(ELightUnits::Candelas);
		CabinFill->SetIntensity(0.f);
		CabinFill->SetAttenuationRadius(130.f);
		CabinFill->SetSourceRadius(35.f);
		CabinFill->SetSoftSourceRadius(35.f);
		CabinFill->SetSpecularScale(0.f);
		CabinFill->SetIndirectLightingIntensity(0.f);
		CabinFill->SetVolumetricScatteringIntensity(0.f);
		CabinFill->bAffectTranslucentLighting = false;
		CabinFill->SetLightColor(FLinearColor(0.85f, 0.92f, 1.0f));
		CabinFill->RegisterComponent();
		if (const UOsdsEnvironmentSubsystem* Subsystem = UOsdsEnvironmentSubsystem::Get(GetWorld()))
		{
			if (const AOsdsEnvironment* Environment = Subsystem->GetEnvironment()) UpdateCabinFill(*Environment);
		}
	}
}

void UOsdsCarPresentationComponent::SetMirrorsLive(bool bLive, USceneComponent* Parent, const FVector& RelativeEyeCm)
{
	if (!bLive)
	{
		if (MirrorCapture) { MirrorCapture->DestroyComponent(); MirrorCapture = nullptr; }
		MirrorCaptures = 0u;
		for (UMaterialInstanceDynamic* Mirror : MirrorMaterials) { Mirror->SetScalarParameterValue(TEXT("HasCapture"), 0.f); }
		return;
	}
	if (MirrorCapture || !Parent)
	{
		return;
	}
	// Wide enough for the three glasses (the door mirrors look outward, the passenger's is
	// convex); 1152 x 480 puts about 11.5 texels in each degree (768 x 320 read as a blocky,
	// blurred picture in the rear-view glass at 1080p: release review 2026-11-14).
	constexpr float FovDeg = 100.f;
	constexpr int32 SizeX = 768, SizeY = 320; // mip-mapped; 576 x 240 read blurred in the glass. The capture cost 6.4-7.3 ms before its shadows, range and LODs were cut (2026-11-15)
	if (!MirrorTarget)
	{
		MirrorTarget = NewObject<UTextureRenderTarget2D>(this);
		MirrorTarget->RenderTargetFormat = RTF_RGBA32f; // its alpha is the depth: a half float ends at 655 m, nearer than the hills (2.6 MB more)
		MirrorTarget->bAutoGenerateMips = true; // the glass samples mips (blocky when small without them)
		MirrorTarget->ClearColor = FLinearColor::Black;
		MirrorTarget->InitAutoFormat(SizeX, SizeY);
		MirrorTarget->UpdateResourceImmediate(true);
	}
	MirrorCapture = NewObject<USceneCaptureComponent2D>(GetOwner() ? static_cast<UObject*>(GetOwner()) : static_cast<UObject*>(this), TEXT("MirrorCapture"));
	MirrorCapture->SetupAttachment(Parent);
	MirrorCapture->SetRelativeLocationAndRotation(RelativeEyeCm, FRotator(0.0, 180.0, 0.0));
	MirrorCapture->FOVAngle = FovDeg;
	// The camera sits in the driver's head: the seat and headrest would fill the view, so
	// the car itself is left out (top down, a roadster's mirror sees the road over the deck).
	if (AActor* Car = GetOwner())
	{
		MirrorCapture->HiddenActors.Add(Car);
	}
	MirrorCapture->TextureTarget = MirrorTarget;
	MirrorCapture->ProfilingEventName = TEXT("OSDS Rear-view Mirrors");
	MirrorCapture->CaptureSource = SCS_SceneColorSceneDepth; // the same picture with the depth in its alpha: the glass tells sky from street
	MirrorCapture->bCaptureEveryFrame = false;
	MirrorCapture->bCaptureOnMovement = false;
	MirrorCapture->bAlwaysPersistRenderingState = true;
	// What a mirror the size of a hand shows: nothing past 300 m, coarser mesh levels.
	MirrorCapture->MaxViewDistanceOverride = 30000.f;
	MirrorCapture->LODDistanceFactor = 2.f;
	// Cheap: no Lumen in the mirror view (direct light, sky light and fog are what it shows).
	FPostProcessSettings& PP = MirrorCapture->PostProcessSettings;
	PP.bOverride_DynamicGlobalIlluminationMethod = true;
	PP.DynamicGlobalIlluminationMethod = EDynamicGlobalIlluminationMethod::None;
	PP.bOverride_ReflectionMethod = true;
	PP.ReflectionMethod = EReflectionMethod::None;
	MirrorCapture->PostProcessBlendWeight = 1.f;
	// Measured at High: 4.7 ms a capture with everything on. Off: the global distance field
	// (0.75 ms: with Lumen off only distance-field AO and far shadows use it; virtual shadow
	// maps cover the mirror's view), distance-field AO and shadows,
	// the volumetric clouds with their shadow map (0.9 ms; the mirror's sky is the
	// atmosphere alone); motion blur, bloom and volumetric fog. Anti-aliasing stays on: without it
	// the glass showed stair-stepped edges. (Set as
	// show-flag settings: registering the capture rebuilds its flags from them.)
	TArray<FEngineShowFlagsSetting> Flags;
	for (const TCHAR* Name : {TEXT("MotionBlur"), TEXT("Bloom"), TEXT("VolumetricFog"), TEXT("DistanceFieldAO"),
		TEXT("RayTracedDistanceFieldShadows"), TEXT("Cloud"), TEXT("AmbientOcclusion"), TEXT("ContactShadows"),
		TEXT("DynamicShadows")}) // no shadow maps in the capture: the virtual shadow pages for a second view were most of its cost
	{
		FEngineShowFlagsSetting Flag;
		Flag.ShowFlagName = Name;
		Flag.Enabled = false;
		Flags.Add(Flag);
	}
	MirrorCapture->SetShowFlagSettings(Flags);
	MirrorCapture->RegisterComponent();
	const float TanHalf = FMath::Tan(FMath::DegreesToRadians(FovDeg * 0.5f));
	for (UMaterialInstanceDynamic* Mirror : MirrorMaterials)
	{
		Mirror->SetTextureParameterValue(TEXT("Capture"), MirrorTarget);
		Mirror->SetScalarParameterValue(TEXT("HasCapture"), 0.f); // until the first capture renders (Tick)
		Mirror->SetScalarParameterValue(TEXT("TanHalf"), TanHalf);
		Mirror->SetScalarParameterValue(TEXT("Aspect"), static_cast<float>(SizeX) / SizeY);
	}
}

AOsdsCarPresentationActor::AOsdsCarPresentationActor()
{
	Presentation = CreateDefaultSubobject<UOsdsCarPresentationComponent>(TEXT("Presentation"));
	RootComponent = Presentation;
	Presentation->SetMobility(EComponentMobility::Movable);
}
