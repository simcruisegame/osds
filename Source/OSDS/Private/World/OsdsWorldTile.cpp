// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsWorldTile.h"

#include "World/OsdsPuddles.h"
#include "World/OsdsWorldBuildView.h"
#include "World/OsdsHitch.h"
#include "World/OsdsGroundRecipe.h"
#include "World/OsdsRoadMemory.h"
#include "World/OsdsTileDetail.h"
#include "World/OsdsWorldStreamer.h"
#include "Knowledge/OsdsClimate.h"
#include "Vehicle/OsdsSurfaceKind.h"
#include "Vehicle/OsdsSurfaces.h"
#include "World/OsdsSurfaceStrips.h"

#include "World/OsdsCellContext.h"
#include "World/OsdsScan.h"

#include "Misc/Parse.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#endif

#include "Misc/CommandLine.h"
#include "Misc/PackageName.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/UObjectGlobals.h"

#include "CollisionQueryParams.h"
#include "Engine/HitResult.h"
#include "Engine/Texture2D.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "ProceduralMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/Material.h"
#include "StaticMeshResources.h"
#include "RenderUtils.h"
#include "Misc/App.h"
#include "Engine/StaticMesh.h"
#include "Components/BoxComponent.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Presentation/OsdsCarAssets.h"
#include "Presentation/OsdsCarPresentationComponent.h"
#include "Presentation/OsdsCarTextures.h"
#include "UObject/UObjectIterator.h"
#include "World/OsdsGeo.h"
#include "World/OsdsWorldResources.h"
#include "OsdsThin.h"
#include "World/OsdsRealWater.h"
#include "OsdsWallDepth.h"
#include "OsdsVenueMeshes.h"
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsStreetProps.h"
#include "World/OsdsLife.h"

namespace
{
	TAutoConsoleVariable<int32> CVarSigns(TEXT("osds.World.Signs"), 1,
		TEXT("1: the named places' lettering on their buildings (tiles installed after the change); 0: none, for measuring their cost."));
	TAutoConsoleVariable<int32> CVarPaintedRooms(TEXT("osds.World.PaintedRooms"), 1,
		TEXT("The AI-painted rooms behind shop, lobby, home and office windows (data/art/rooms). 0: the drawn rooms. Read when a tile is built."));
	TAutoConsoleVariable<float> CVarPaintedWear(TEXT("osds.World.PaintedWear"), 1.0f,
		TEXT("How strong the AI-painted wear on walls, roads and ground is (data/art/surfaces), 0 to 1. 0: off. Read when a tile is built. -OsdsNoPaintedWear turns it off from the start."));
	TAutoConsoleVariable<int32> CVarPropSteps(TEXT("osds.World.PropSteps"), 1,
		TEXT("How a tile's props go in. 1: in parts, but at once behind the loading screen when osds.Start.InstallMs is 0; 2: always in parts; 0: always at once (4.2). Read when a tile is installed."));

	TAutoConsoleVariable<int32> CVarStreetShadows(TEXT("osds.World.AssetDressing.Shadows"), 1,
		TEXT("Near shadows of the bins, benches, planters and bollards the asset map stands on sidewalks. 1: on; 0: none, as before 4.3, for measuring their cost. Read when a tile is installed."));

	/** What a tile's props wait for (game thread). */
	struct FPropLoad
	{
		bool bSplit = false;
		int32 Waiting = 0;
		double Until = 0.0;
	};

	/** The component one prop model draws with on a tile, still empty; bShadowOnly: the copy that only throws the near shadow. */
	UInstancedStaticMeshComponent* MakePropComponent(AActor* Tile, USceneComponent* Parent, UStaticMesh* PropMesh, const FOsdsCarlaEntry& E, int32 EntryIndex, int32 Pieces,
		double CullM, bool bScatter, bool bNearShadow, bool bShadowOnly)
	{
		// Tens of thousands of close-up scatter pieces a tile: a hierarchical component culls them by
		// cluster, so the ones past 40 m cost nothing (a plain one tests every instance every frame).
		UInstancedStaticMeshComponent* C = bScatter && Pieces > 2000
			? NewObject<UHierarchicalInstancedStaticMeshComponent>(Tile)
			: NewObject<UInstancedStaticMeshComponent>(Tile);
		C->SetMobility(EComponentMobility::Movable);
		C->SetupAttachment(Parent);
		C->SetStaticMesh(PropMesh);
		const bool bCollide = E.bCollide && !bShadowOnly;
		// Two placed CARLA models have no simple collision in their files: SM_Dumpster (behind shops, OsdsScenery::BuildPlant) and
		// SM_DebrisContainer (work zones, off by default). The others keep their own shapes.
		if (bCollide && !E.bFurniture && OsdsCarlaCatalog::MoreOn()) OsdsStreetProps::GiveCollision(PropMesh);
		C->SetCollisionProfileName(bCollide ? UCollisionProfile::BlockAll_ProfileName : UCollisionProfile::NoCollision_ProfileName);
		C->SetCastShadow(bShadowOnly || (E.bShadow && !bNearShadow));
		if (bShadowOnly) C->SetRenderInMainPass(false);
		// Out of the ray-traced scene: thin plants cost the most to trace and change Lumen's light
		// least, and CARLA's foliage master has no ray-tracing variant that compiles.
		C->bVisibleInRayTracing = false;
		if (bScatter)
		{
			// The close-up scatter: no wind sway, no distance field and no Lumen card for each blade;
			// it is too small for any of them to show, and each costs per instance.
			C->SetWorldPositionOffsetDisableDistance(1);
			C->bAffectDistanceFieldLighting = false;
			C->bAffectDynamicIndirectLighting = false;
			C->SetCastShadow(false);
		}
		if (OsdsLife::IsAnimal(E.Kind))
		{
			// Its head and legs move in the material: its shadow is drawn again when it walks, not in every frame it stands.
			C->ShadowCacheInvalidationBehavior = EShadowCacheInvalidationBehavior::Rigid;
			C->SetWorldPositionOffsetDisableDistance(FMath::RoundToInt(OsdsLife::WakeM * 100.0));
		}
		C->SetCullDistances(0, FMath::RoundToInt((bShadowOnly ? FMath::Min(E.ShadowM, CullM) : CullM) * 100.0));
		if (E.bFurniture)
		{
			for (int32 Slot = 0; Slot < PropMesh->GetStaticMaterials().Num(); ++Slot)
			{
				if (UMaterialInterface* M = OsdsStreetProps::Material(EntryIndex, Slot)) C->SetMaterial(Slot, M);
			}
			if (!bShadowOnly) C->SetNumCustomDataFloats(OsdsStreetProps::NumCustomFloats);
		}
		else if (UMaterialInterface* Own = !E.Textures.IsEmpty() && FApp::CanEverRender() ? OsdsStreetProps::OwnMaterial(E.Textures, E.Rough, E.Metal) : nullptr)
		{
			for (int32 Slot = 0; Slot < PropMesh->GetStaticMaterials().Num(); ++Slot) C->SetMaterial(Slot, Own);
		}
		C->RegisterComponent();
		return C;
	}

	/** Adds some of a tile's pieces to their component. */
	void AddPropPieces(UInstancedStaticMeshComponent& C, const UStaticMesh& PropMesh, const FOsdsCarlaEntry& E, const TArray<FOsdsPropInstance>& All, TConstArrayView<int32> Members, bool bShadowOnly)
	{
		// size_m: the model's largest extent brought to that size (pebbles from CARLA's rocks).
		const double Extent = 2.0 * PropMesh.GetBounds().BoxExtent.GetMax();
		const double Fit = E.SizeM > 0.0 && Extent > 1.0 ? E.SizeM * 100.0 / Extent : 1.0;
		const FBox Box = PropMesh.GetBoundingBox();
		TArray<FTransform> Transforms;
		Transforms.Reserve(Members.Num());
		for (const int32 i : Members)
		{
			const FOsdsPropInstance& P = All[i];
			// An asset-map model stands on its bounding box's bottom centre (CARLA pivots sit anywhere: a fence
			// panel's at one end, a sign's at its face), so a builder only needs the spot on the ground.
			const FVector Size = FVector(P.Scale * Fit) * E.ScaleXYZ;
			const FRotator Turn(0.0, P.YawDeg, 0.0);
			FVector At = P.LocationCm;
			if (!E.Where.IsEmpty() && !E.bFurniture) At -= Turn.RotateVector(FVector(Box.GetCenter().X, Box.GetCenter().Y, Box.Min.Z) * Size);
			Transforms.Add(FTransform(Turn, At, Size));
		}
		const int32 Base = C.GetInstanceCount();
		C.AddInstances(Transforms, false, false);
		if (!E.bFurniture || bShadowOnly) return;
		for (int32 k = 0; k < Members.Num(); ++k)
		{
			const FOsdsPropInstance& P = All[Members[k]];
			float Data[OsdsStreetProps::NumCustomFloats];
			OsdsStreetProps::PackTint(FLinearColor(P.Tint1.X, P.Tint1.Y, P.Tint1.Z), P.Tint1.W, FLinearColor(P.Tint2.X, P.Tint2.Y, P.Tint2.Z), P.Tint2.W, Data);
			C.SetCustomData(Base + k, MakeArrayView(Data, OsdsStreetProps::NumCustomFloats), k + 1 == Members.Num());
		}
	}

	// The 4.3 look switches: each also changes the tiles already standing (ApplyLookSwitches), for a quick A/B.
	void ApplyLookSwitches(IConsoleVariable*);
	TAutoConsoleVariable<float> CVarRoadTone(TEXT("osds.World.RoadTone"), 1.0f,
		TEXT("1: roads, pavements and bare ground vary in soft fields; 0: the 4.2 look, whose blown-up stone photograph drew white blotches. Live."),
		FConsoleVariableDelegate::CreateStatic(&ApplyLookSwitches));
	TAutoConsoleVariable<int32> CVarWallStain(TEXT("osds.World.WallStain"), 1,
		TEXT("1: wall stains at true scale, by material; 0: the 4.2 stains; 2: none. Live."),
		FConsoleVariableDelegate::CreateStatic(&ApplyLookSwitches));
	TAutoConsoleVariable<int32> CVarWallDepth(TEXT("osds.World.WallDepth"), 2,
		TEXT("Walls with depth. 2: windows stand back in the wall, shops have doors, sash windows and brick heads; 1: set-back windows only (Low); 0: the 4.3 walls. Live for the shader; plinths, trim, paint and buried windows follow when a tile is built."),
		FConsoleVariableDelegate::CreateStatic(&ApplyLookSwitches));
	TAutoConsoleVariable<int32> CVarBrickTint(TEXT("osds.World.BrickTint"), 1,
		TEXT("1: photographed brick keeps the wall's own colour, with grey joints; 0: the 4.2 ratio, which turned joints cyan and slate walls bright blue. Live."),
		FConsoleVariableDelegate::CreateStatic(&ApplyLookSwitches));
	TAutoConsoleVariable<int32> CVarSteepGround(TEXT("osds.World.SteepGround"), 1,
		TEXT("1: slopes over about 25 degrees take rock, soil and plants laid on from the side, in the photograph's colour; 0: the 4.2 faces. Live."),
		FConsoleVariableDelegate::CreateStatic(&ApplyLookSwitches));
	TAutoConsoleVariable<int32> CVarTurf(TEXT("osds.World.Turf"), 1,
		TEXT("1: where the sharp ground photograph shows plainly green grass (a mown infield, a sports field, a lawn) it leads, stripes and all, and no season turns it straw; 0: the class colour and the season lead there. Live."),
		FConsoleVariableDelegate::CreateStatic(&ApplyLookSwitches));
	TAutoConsoleVariable<float> CVarGroundBump(TEXT("osds.Ground.Bump"), 1.0f,
		TEXT("1: within 25 m the sharp ground picture's cracks, tufts and stones become a little relief, by the ground's class; 0: flat as before. Live."),
		FConsoleVariableDelegate::CreateStatic(&ApplyLookSwitches));
	void SetLookSwitches(UMaterialInstanceDynamic* MID, bool bBrushPainted)
	{
		// The Brush (OsdsBrush) on a tile it painted: the old road stamps, seals and skid cells and the sill streaks step aside.
		MID->SetScalarParameterValue(TEXT("BrushOn"), bBrushPainted && OsdsBrush::ReplacesRoadLayer() ? 1.0f : 0.0f);
		MID->SetScalarParameterValue(TEXT("BrushWallsOn"), bBrushPainted && OsdsBrush::ReplacesWallLayer() ? 1.0f : 0.0f);
		MID->SetScalarParameterValue(TEXT("TurfOn"), CVarTurf.GetValueOnGameThread() != 0 ? 1.0f : 0.0f);
		MID->SetScalarParameterValue(TEXT("RoadTone"), FMath::Clamp(CVarRoadTone.GetValueOnGameThread(), 0.0f, 1.0f));
		MID->SetScalarParameterValue(TEXT("StainMode"), static_cast<float>(FMath::Clamp(CVarWallStain.GetValueOnGameThread(), 0, 2)));
		MID->SetScalarParameterValue(TEXT("WallDepth"), static_cast<float>(OsdsWallDepth::Level()));
		MID->SetScalarParameterValue(TEXT("BrickTint"), CVarBrickTint.GetValueOnGameThread() != 0 ? 1.0f : 0.0f);
		MID->SetScalarParameterValue(TEXT("SteepOn"), CVarSteepGround.GetValueOnGameThread() != 0 ? 1.0f : 0.0f);
		MID->SetScalarParameterValue(TEXT("BumpOn"), FMath::Clamp(CVarGroundBump.GetValueOnGameThread(), 0.0f, 2.0f));
	}
	void ApplyLookSwitches(IConsoleVariable*)
	{
		for (TObjectIterator<AOsdsWorldTile> It; It; ++It)
		{
			if (It->IsTemplate()) continue;
			for (UMaterialInstanceDynamic* MID : It->Materials)
			{
				if (MID) SetLookSwitches(MID, It->HasBrushPaint());
			}
		}
	}
	TAutoConsoleVariable<int32> CVarParkedCars(TEXT("osds.World.ParkedCars"), 1,
		TEXT("1: parked cars in the parking lanes' stalls (drawn runs only); 0: empty stalls."));

	/** Parks where a share's own car cannot (not fitted, or too heavy to build in the background): a light, common model. */
	const TCHAR* const StandInCar = TEXT("model3");

	/**
	 * The cars that park: the bundled models with a fitted presentation. Mostly what a
	 * Miami street holds (a crossover SUV, a minivan, an electric sedan), and the classics
	 * Ocean Drive is known for. (The pickup, the large SUV and the Corvette left in
	 * December 2026: their models came from other games, issue 211.)
	 */
	const TCHAR* ParkedCarFor(uint8 Pick)
	{
		struct FShare { int32 UpTo; const TCHAR* Id; };
		static const FShare Shares[] = {
			// Keep the two roadsters occasional nationwide (estimated mix).
			{ 9, TEXT("nb1999") }, { 16, TEXT("mustang65") }, { 99, TEXT("model3") },
			{ 180, TEXT("odyssey18") }, { 256, TEXT("crv25") },
		};
		for (const FShare& Share : Shares)
		{
			if (Pick < Share.UpTo) return Share.Id;
		}
		return StandInCar;
	}

	/** Cars whose model could not be fitted: tried once per run, then a stand-in parks there. */
	TSet<FString> UnfitCars;

	/**
	 * Body colours in about the shares US cars have them (white 25 %, black 20 %, grey 18 %,
	 * silver 11 %, blue 9 %, red 9 %, then green, orange and yellow), sRGB.
	 */
	FLinearColor ParkedColourFor(uint8 Byte)
	{
		struct FShade { int32 UpTo; FColor Colour; };
		static const FShade Shades[] = {
			{ 64, FColor(232, 232, 226) },  // white
			{ 115, FColor(14, 14, 16) },    // black
			{ 161, FColor(88, 91, 95) },    // grey
			{ 189, FColor(167, 169, 171) }, // silver
			{ 212, FColor(22, 52, 112) },   // blue
			{ 235, FColor(150, 18, 22) },   // red
			{ 245, FColor(31, 74, 54) },    // green
			{ 251, FColor(205, 92, 20) },   // orange
			{ 256, FColor(226, 182, 30) },  // yellow
		};
		for (const FShade& Shade : Shades)
		{
			if (Byte < Shade.UpTo) return FLinearColor(Shade.Colour);
		}
		return FLinearColor(Shades[0].Colour);
	}
}

namespace
{
	// The builder emits both curbs interleaved. Compare the nearest earlier stall
	// along this curb within two spaces, even when the intervening space is empty.
	void VaryParkedRow(TArray<FOsdsParkedCar>& Stalls)
	{
		for (int32 I = 1; I < Stalls.Num(); ++I)
		{
			FOsdsParkedCar& Car = Stalls[I];
			const FOsdsParkedCar* Neighbour = nullptr;
			double BestSq = FMath::Square(1450.0); // cm, two 6.7 m stalls plus bend allowance (estimate)
			const FVector Right = FRotator(0.0, Car.YawDeg + 90.0, 0.0).Vector();
			for (int32 J = I - 1; J >= FMath::Max(0, I - 8); --J)
			{
				const FVector Delta = Stalls[J].LocationCm - Car.LocationCm;
				if (Delta.SizeSquared() < BestSq && FMath::Abs(Delta.Dot(Right)) < 250.0)
				{
					BestSq = Delta.SizeSquared();
					Neighbour = &Stalls[J];
				}
			}
			if (!Neighbour) continue;
			// Compare resolved models: an unloaded heavy model can become a different car.
			const TCHAR* Previous = OsdsParkedCars::CarFor(Neighbour->Pick);
			for (int32 Attempt = 0; Attempt < 3 && FCString::Strcmp(OsdsParkedCars::CarFor(Car.Pick), Previous) == 0; ++Attempt)
			{
				Car.Pick = static_cast<uint8>(Car.Pick + 85);
			}
			// A quarter turn clears even the widest shade band (white, 64 picks).
			if (ParkedColourFor(Car.Colour) == ParkedColourFor(Neighbour->Colour))
			{
				Car.Colour = static_cast<uint8>(Car.Colour + 64);
			}
		}
	}
}

int32 OsdsWallDepth::Level() { return FMath::Clamp(CVarWallDepth.GetValueOnAnyThread(), 0, 2); }

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsParkedRowTest, "OSDS.World.ParkedRow",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FOsdsParkedRowTest::RunTest(const FString&)
{
	TArray<FOsdsParkedCar> Row;
	for (double X : { 0.0, 670.0, 2010.0 })
	{
		for (double Y : { 0.0, 740.0 })
		{
			FOsdsParkedCar& Car = Row.AddDefaulted_GetRef();
			Car.LocationCm = FVector(X, Y, 0.0);
			Car.Pick = 12;
			Car.Colour = 200;
		}
	}
	TArray<FOsdsParkedCar> Repeat = Row;
	VaryParkedRow(Row);
	VaryParkedRow(Repeat);
	for (int32 I = 0; I < Row.Num(); ++I)
	{
		TestTrue(TEXT("Repeatable picks"), Row[I].Pick == Repeat[I].Pick && Row[I].Colour == Repeat[I].Colour);
		if (I < 2) TestTrue(TEXT("First on each curb unchanged"), Row[I].Pick == 12 && Row[I].Colour == 200);
		else
		{
			TestTrue(TEXT("Different models"), FCString::Strcmp(OsdsParkedCars::CarFor(Row[I].Pick), OsdsParkedCars::CarFor(Row[I - 2].Pick)) != 0);
			TestTrue(TEXT("Different paint"), ParkedColourFor(Row[I].Colour) != ParkedColourFor(Row[I - 2].Colour));
		}
	}
	return true;
}
#endif

TArray<FString> OsdsParkedCars::AllCarIds()
{
	TArray<FString> Ids;
	for (int32 Pick = 0; Pick < 256; ++Pick)
	{
		Ids.AddUnique(CarFor(static_cast<uint8>(Pick)));
	}
	return Ids;
}

bool OsdsParkedCars::ArePicturesReady()
{
	bool bReady = true;
	for (const FString& Model : AllCarIds())
	{
		if (OsdsCarTextures::WantCar(Model) == OsdsCarTextures::EState::Waiting) bReady = false;
	}
	return bReady;
}

bool OsdsParkedCars::WouldPopIn(const FVector& PlaceCm, const FVector& CameraCm, const FVector& CameraForward)
{
	// The same view and distances as a traffic car's (AOsdsTraffic::Spawn).
	const FVector To = PlaceCm - CameraCm;
	const double DistM = To.Size() / 100.0;
	return DistM < 25.0 || (DistM < 160.0 && FVector::DotProduct(To.GetSafeNormal(), CameraForward) > 0.2);
}

const TCHAR* OsdsParkedCars::CarFor(uint8 Pick)
{
	const TCHAR* Id = ParkedCarFor(Pick);
	if (UnfitCars.Contains(Id)) return StandInCar;
	// A background car never builds a heavy model on the game thread (the Miatas: 38 MB, a
	// 30 s stall before the start or while driving, 2026-11-14); it takes the next light car of
	// the shares instead, until the player's choice has built the heavy one.
	if (!OsdsCarAssets::IsBuilt(Id) && OsdsCarAssets::ModelBytes(Id) > OsdsCarAssets::BackgroundModelMaxBytes)
	{
		for (int32 Step = 1; Step < 256; Step += 25)
		{
			const TCHAR* Other = ParkedCarFor(static_cast<uint8>(Pick + Step));
			if (!UnfitCars.Contains(Other) && (OsdsCarAssets::IsBuilt(Other) || OsdsCarAssets::ModelBytes(Other) <= OsdsCarAssets::BackgroundModelMaxBytes)) return Other;
		}
		return StandInCar;
	}
	return Id;
}

FLinearColor OsdsParkedCars::ColourFor(uint8 Byte)
{
	return ParkedColourFor(Byte);
}

void AOsdsWorldTile::SurfaceGripAtFace(int32 FaceIndex, float& OutDryGrip, float& OutWetLoss) const
{
	uint8 Kind = 0;
	SurfaceAtFace(FaceIndex, OutDryGrip, OutWetLoss, Kind);
}

namespace
{
	/** EOsdsSurfaceType of a collision face: the builder's per-face type where it made one, else the layer and vertex colour. */
	EOsdsSurfaceType TypeAtFace(const TArray<int32>& FirstFace, const TArray<uint8>& Layer, int32 AsphaltFirstFace, const TBitArray<>& GravelAsphalt,
		const TArray<uint8>& AsphaltType, int32 ConcreteFirstFace, const TArray<uint8>& ConcreteType, int32 FaceIndex)
	{
		int32 Section = INDEX_NONE;
		for (int32 S = FirstFace.Num() - 1; S >= 0; --S)
		{
			if (FaceIndex >= FirstFace[S]) { Section = S; break; }
		}
		if (Section == INDEX_NONE) return EOsdsSurfaceType::Unknown;
		switch (static_cast<EOsdsTileLayer>(Layer[Section]))
		{
		case EOsdsTileLayer::Asphalt:
		{
			const int32 Local = FaceIndex - AsphaltFirstFace;
			if (AsphaltType.IsValidIndex(Local) && AsphaltType[Local] != 0) return static_cast<EOsdsSurfaceType>(AsphaltType[Local]);
			return GravelAsphalt.IsValidIndex(Local) && GravelAsphalt[Local] ? EOsdsSurfaceType::Gravel : EOsdsSurfaceType::DenseAsphalt;
		}
		case EOsdsTileLayer::Concrete:
		{
			// Kerb, gutter and sidewalk: concrete grips as asphalt does (Wong, table 1.3); a race track's kerbs are their own.
			const int32 Local = FaceIndex - ConcreteFirstFace;
			if (ConcreteType.IsValidIndex(Local) && ConcreteType[Local] != 0) return static_cast<EOsdsSurfaceType>(ConcreteType[Local]);
			return EOsdsSurfaceType::ConcreteGround;
		}
		case EOsdsTileLayer::Terrain:
			// Grass and soil off the road (run-off, verges, lawns): data/physics/surfaces.json "Grass" (Wong t1.3, Cenek et al.).
			return EOsdsSurfaceType::Grass;
		default:
			return EOsdsSurfaceType::Unknown;
		}
	}

	/** How many of the shader's sealed cracks a road of this type shows (the shader's own age is in textures; estimates). */
	double CrackAge(EOsdsSurfaceType Type)
	{
		switch (Type)
		{
		case EOsdsSurfaceType::AgedAsphalt: return 0.8;
		case EOsdsSurfaceType::DenseAsphalt: return 0.35;
		case EOsdsSurfaceType::ChipSeal: return 0.3;
		case EOsdsSurfaceType::StoneMastic: return 0.25;
		default: return 0.0; // concrete, race tracks (the shader draws none there), loose ground
		}
	}
}

void AOsdsWorldTile::SurfaceAtFace(int32 FaceIndex, float& OutDryGrip, float& OutWetLoss, uint8& OutKind) const
{
	uint8 Type = 0, Strip = 0;
	float Share = 0.f;
	SurfaceTypeAt(FaceIndex, FVector::ZeroVector, -1.0, Type, Strip, Share);
	const EOsdsSurfaceType T = static_cast<EOsdsSurfaceType>(Type);
	const FOsdsSurfaceRow& Row = OsdsSurfaces::Row(T);
	OutKind = static_cast<uint8>(OsdsSurfaces::FamilyOf(T));
	OutDryGrip = T == EOsdsSurfaceType::Unknown ? 1.f : static_cast<float>(Row.Dry);
	OutWetLoss = T == EOsdsSurfaceType::Unknown ? 0.3f : static_cast<float>(1.0 - Row.Wet60);
}

void AOsdsWorldTile::SurfaceTypeAt(int32 FaceIndex, const FVector& GroundCm, double RadiusM, uint8& OutType, uint8& OutStrip, float& OutStripShare) const
{
	OutType = 0;
	OutStrip = 0;
	OutStripShare = 0.f;
	TSharedPtr<const FSurfaceMap, ESPMode::ThreadSafe> Map;
	{
		FScopeLock Lock(&SurfaceLock);
		Map = SurfaceMap;
	}
	if (!Map.IsValid() || FaceIndex < 0) return;
	const EOsdsSurfaceType Type = TypeAtFace(Map->FirstFace, Map->Layer, Map->AsphaltFirstFace, Map->GravelAsphalt, Map->AsphaltType,
		Map->ConcreteFirstFace, Map->ConcreteType, FaceIndex);
	OutType = static_cast<uint8>(Type);
	if (RadiusM < 0.0 || OsdsSurfaces::FamilyOf(Type) == EOsdsSurfaceKind::Gravel || OsdsSurfaces::FamilyOf(Type) == EOsdsSurfaceKind::Grass
		|| OsdsSurfaces::FamilyOf(Type) == EOsdsSurfaceKind::Dirt || Type == EOsdsSurfaceType::Kerb || Type == EOsdsSurfaceType::Unknown)
	{
		return;
	}
	const FVector Local = (GroundCm - GetActorLocation()) / 100.0;
	const FVector2d P(Local.X, Local.Y);
	// Painted lines first (they lie over everything), then the sealed cracks of an old road.
	if (Map->Paint.IsValid())
	{
		const double OnPaint = Map->Paint->Coverage(P, RadiusM);
		if (OnPaint > 0.0)
		{
			OutStrip = static_cast<uint8>(EOsdsSurfaceType::Paint);
			OutStripShare = static_cast<float>(OnPaint);
			return;
		}
	}
	const double Age = CrackAge(Type);
	if (Age > 0.0)
	{
		const double Share = OsdsSurfaceStrips::CrackShare(P + Map->AnchorM, RadiusM, Age);
		if (Share > 0.0)
		{
			OutStrip = static_cast<uint8>(EOsdsSurfaceType::CrackSeal);
			OutStripShare = static_cast<float>(Share);
		}
	}
}

AOsdsWorldTile::AOsdsWorldTile()
{
	PrimaryActorTick.bCanEverTick = false;
	Mesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("Mesh"));
	Mesh->SetMobility(EComponentMobility::Movable); // the floating origin moves tiles
	Mesh->bUseComplexAsSimpleCollision = true;
	Mesh->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
	Mesh->SetCastShadow(true);
	RootComponent = Mesh;
}

void AOsdsWorldTile::Install(const TSharedRef<FOsdsTileBuild>& InBuild, UOsdsWorldResources* Resources, UTexture2D* Aerial, bool bAsyncCollision, UTexture2D* Photo16)
{
	OSDS_HITCH_SCOPE("tile install: start and render mesh");
	const double InstallStarted = FPlatformTime::Seconds();

	Build = InBuild;
	TileId = InBuild->Tile;
	bCollisionReady = false;
	bCollisionAsked = false;
	bStepWaits = false;
	PendingSteps.Reset();
	CollisionSections.Reset();
	// What runs now is what the tile must have to be drawn (the static mesh, its materials);
	// the rest (collision, ground mask, palms, signs) queues as steps for ContinueInstall, so
	// a tile streaming in costs a few milliseconds a frame instead of up to 140 ms in one.
	Mesh->bUseAsyncCooking = bAsyncCollision;
	Mesh->ClearAllMeshSections();

	// What is drawn: one static mesh of every layer (static draw path, so virtual shadow
	// pages stay cached; in editor builds a mesh distance field, so Lumen sees the street in
	// reflections and shaded sides). The procedural mesh keeps only the collision and is
	// hidden once the static mesh is built. Headless runs draw nothing and skip it.
	if (RenderMesh)
	{
		RenderMesh->DestroyComponent();
		RenderMesh = nullptr;
	}
	RenderSlots.Reset();
	if (Resources && InBuild->RenderData)
	{
		// The worker filled the buffers: here they only become a mesh and go to the GPU.
		UStaticMesh* Static = NewObject<UStaticMesh>(this, *FString::Printf(TEXT("SM_OsdsTile_%d_%d"), TileId.X, TileId.Y), RF_Transient);
		for (int32 Slot = 0; Slot < InBuild->RenderSlots.Num(); ++Slot)
		{
			Static->GetStaticMaterials().Add_GetRef(FStaticMaterial(UMaterial::GetDefaultMaterial(MD_Surface), *FString::Printf(TEXT("Layer%d"), InBuild->RenderSlots[Slot]))).UVChannelData = FMeshUVChannelInfo(1.f);
		}
		Static->SetRenderData(MoveTemp(InBuild->RenderData));
#if RHI_RAYTRACING
		// A mesh built at runtime has no ray tracing representation (the editor's build makes
		// one from the derived-data cache). Without it the engine left every tile out of the
		// ray tracing scene, with an ensure each run, so hardware Lumen saw no streets or
		// buildings (overnight QA 2026-11-17: 110 of 110 runs). The tile's one LOD is used as is.
		if (IsRayTracingAllowed() && Static->bSupportRayTracing)
		{
			Static->GetRenderData()->InitializeRayTracingRepresentationFromRenderingLODs();
		}
#endif
		Static->InitResources();
		Static->CalculateExtendedBounds();
		RenderSlots = InBuild->RenderSlots;
		RenderMesh = NewObject<UStaticMeshComponent>(this, TEXT("RenderMesh"));
		RenderMesh->SetMobility(EComponentMobility::Movable);
		RenderMesh->SetupAttachment(Mesh);
		RenderMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		RenderMesh->SetCastShadow(true);
		RenderMesh->SetStaticMesh(Static);
		RenderMesh->RegisterComponent();
		AddInstanceComponent(RenderMesh);
		// Drawn by the static mesh: the procedural mesh keeps only the collision. Hidden is not
		// enough: a hidden primitive still gets a scene proxy, rebuilt with every section's GPU
		// buffers each time a section is added. Above every detail mode it is never added to the
		// scene (its physics state does not depend on that).
		Mesh->SetVisibility(false, false);
		Mesh->DetailMode = EDetailMode::DM_MAX;
		Mesh->MarkRenderStateDirty();
	}

	// The see-through water, with the ground it lies on: a tile never shows its beds dry first.
	if (WaterMesh) WaterMesh->DestroyComponent();
	WaterMesh = nullptr;
	if (Resources && InBuild->RealWaterData.IsValid())
	{
		UStaticMesh* Static = NewObject<UStaticMesh>(this, NAME_None, RF_Transient);
		Static->GetStaticMaterials().Add_GetRef(FStaticMaterial(UMaterial::GetDefaultMaterial(MD_Surface), TEXT("Water"))).UVChannelData = FMeshUVChannelInfo(1.f);
		Static->bSupportRayTracing = false;
		Static->SetRenderData(MoveTemp(InBuild->RealWaterData));
		Static->InitResources();
		Static->CalculateExtendedBounds();
		UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(this);
		C->SetMobility(EComponentMobility::Movable);
		C->SetupAttachment(Mesh);
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetCastShadow(false);
		C->bVisibleInRayTracing = false;
		C->bAffectDistanceFieldLighting = false;
		C->bAffectDynamicIndirectLighting = false;
		C->SetBoundsScale(1.05f); // the tide lifts the sea a little out of its mesh
		C->SetStaticMesh(Static);
		C->RegisterComponent(); // its material comes with the other layers' below
		AddInstanceComponent(C);
		WaterMesh = C;
	}
	// A coast has a sandy bed.
	const bool bSandyBed = InBuild->RealWater.Colors.ContainsByPredicate([](const FLinearColor& C) { return C.R > 0.5f; });
	InBuild->RealWater = FOsdsMeshData();

	// The surface under each collision face, for the tyres' grip: the procedural mesh numbers
	// its collision faces section by section, in section order.
	TSharedPtr<FSurfaceMap, ESPMode::ThreadSafe> Surfaces = MakeShared<FSurfaceMap, ESPMode::ThreadSafe>();
	int32 FaceCount = 0;
	for (int32 i = 0; i < static_cast<int32>(EOsdsTileLayer::Count); ++i)
	{
		FOsdsMeshData& Layer = InBuild->Layers[i];
		{
			const EOsdsTileLayer SurfaceKind = static_cast<EOsdsTileLayer>(i);
			const bool bSolid = SurfaceKind == EOsdsTileLayer::Terrain || SurfaceKind == EOsdsTileLayer::Asphalt || SurfaceKind == EOsdsTileLayer::Concrete
				|| SurfaceKind == EOsdsTileLayer::Building || SurfaceKind == EOsdsTileLayer::Props;
			if (bSolid && !Layer.IsEmpty())
			{
				Surfaces->FirstFace.Add(FaceCount);
				Surfaces->Layer.Add(static_cast<uint8>(i));
				const int32 Faces = Layer.Indices.Num() / 3;
				if (SurfaceKind == EOsdsTileLayer::Concrete)
				{
					Surfaces->ConcreteFirstFace = FaceCount;
					if (InBuild->ConcreteSurface.Num() == Faces) Surfaces->ConcreteType = InBuild->ConcreteSurface;
				}
				if (SurfaceKind == EOsdsTileLayer::Asphalt)
				{
					if (InBuild->AsphaltSurface.Num() == Faces) Surfaces->AsphaltType = InBuild->AsphaltSurface;
					// Vertex colour R marks gravel (an unpaved road, a rural shoulder).
					Surfaces->AsphaltFirstFace = FaceCount;
					Surfaces->GravelAsphalt.Init(false, Faces);
					if (Layer.UV2.Num() == Layer.Positions.Num())
					{
						Surfaces->RoadFaces = Layer.Indices;
						Surfaces->RoadAcross.SetNumUninitialized(Layer.Positions.Num());
						for (int32 V = 0; V < Layer.Positions.Num(); ++V)
						{
							const FVector2D& Uv = Layer.UV2[V];
							Surfaces->RoadAcross[V] = FVector4f(static_cast<float>(Layer.Positions[V].X * 0.01), static_cast<float>(Layer.Positions[V].Y * 0.01), static_cast<float>((Uv.X - 0.5) * 2.0 * Uv.Y), static_cast<float>(Uv.Y));
						}
					}
					if (Layer.Colors.Num() == Layer.Positions.Num())
					{
						for (int32 F = 0; F < Faces; ++F)
						{
							const float R = (Layer.Colors[Layer.Indices[3 * F]].R + Layer.Colors[Layer.Indices[3 * F + 1]].R + Layer.Colors[Layer.Indices[3 * F + 2]].R) / 3.f;
							Surfaces->GravelAsphalt[F] = R > 0.5f;
						}
					}
				}
				FaceCount += Faces;
			}
		}
		if (Layer.IsEmpty())
		{
			continue;
		}
		if (static_cast<EOsdsTileLayer>(i) == EOsdsTileLayer::Paint)
		{
			// The painted lines a tread can feel (the layer itself has no collision).
			TSharedPtr<FOsdsPaintGrid, ESPMode::ThreadSafe> Paint = MakeShared<FOsdsPaintGrid, ESPMode::ThreadSafe>();
			for (int32 T = 0; T + 2 < Layer.Indices.Num(); T += 3)
			{
				auto P = [&Layer](int32 V) { const FVector& Q = Layer.Positions[V]; return FVector2f(Q.X / 100.0, Q.Y / 100.0); };
				Paint->Add(P(Layer.Indices[T]), P(Layer.Indices[T + 1]), P(Layer.Indices[T + 2]));
			}
			Surfaces->Paint = Paint;
		}
		const EOsdsTileLayer Kind = static_cast<EOsdsTileLayer>(i);
		const bool bCollision = Kind == EOsdsTileLayer::Terrain || Kind == EOsdsTileLayer::Asphalt || Kind == EOsdsTileLayer::Concrete
			|| Kind == EOsdsTileLayer::Building || Kind == EOsdsTileLayer::Props;
		if (RenderMesh && !bCollision)
		{
			// Drawn by the static mesh only.
			Layer.Positions.Empty(); Layer.Normals.Empty(); Layer.Colors.Empty(); Layer.Indices.Empty(); Layer.UV0.Empty(); Layer.UV1.Empty(); Layer.UV2.Empty();
			continue;
		}
		CollisionSections.Add(bCollision ? i : INDEX_NONE);
		PendingSteps.Add([this, InBuild, i]()
		{
			OSDS_HITCH_SCOPE("tile install: mesh section");
			FOsdsMeshData& L = InBuild->Layers[i];
			const TArray<FVector2D> NoUVs;
			if (RenderMesh)
			{
				// Collision only (the static mesh draws): positions and triangles, no normals,
				// tangents, colours or UVs, and no collision yet (cooked once, at the end).
				const TArray<FVector> NoNormals;
				const TArray<FLinearColor> NoColours;
				const TArray<FProcMeshTangent> NoTangents;
				Mesh->CreateMeshSection_LinearColor(i, L.Positions, L.Indices, NoNormals, NoUVs, NoUVs, NoUVs, NoUVs, NoColours, NoTangents, false, false);
			}
			else
			{
				// Headless runs draw nothing but keep the full section (tests read it).
				TArray<FProcMeshTangent> LayerTangents;
				LayerTangents.SetNumUninitialized(L.Normals.Num());
				for (int32 v = 0; v < L.Normals.Num(); ++v)
				{
					const FVector& N = L.Normals[v];
					const FVector T = FMath::Abs(N.Z) < 0.9 ? FVector::CrossProduct(FVector::UpVector, N).GetSafeNormal() : FVector::CrossProduct(N, FVector::RightVector).GetSafeNormal() * -1.0;
					LayerTangents[v] = FProcMeshTangent(T.IsNearlyZero() ? FVector::ForwardVector : T, false);
				}
				const bool bLayerUVs = L.UV0.Num() == L.Positions.Num() && L.UV1.Num() == L.Positions.Num();
				Mesh->CreateMeshSection_LinearColor(i, L.Positions, L.Indices, L.Normals, bLayerUVs ? L.UV0 : NoUVs, bLayerUVs ? L.UV1 : NoUVs, L.UV2.Num() == L.Positions.Num() ? L.UV2 : NoUVs, NoUVs,
					L.Colors, LayerTangents, false, false);
			}
			if (Materials.IsValidIndex(i)) Mesh->SetMaterial(i, Materials[i]);
			// The game thread copy is gone once the section owns it.
			L.Positions.Empty(); L.Normals.Empty(); L.Colors.Empty(); L.Indices.Empty(); L.UV0.Empty(); L.UV1.Empty(); L.UV2.Empty();
		});
	}
	// All collision sections in: one cook and one physics body for the tile (each section
	// with collision used to cook the whole tile again and swap the body).
	PendingSteps.Add([this]()
	{
		OSDS_HITCH_SCOPE("tile install: collision cook");
		for (const int32 Section : CollisionSections)
		{
			if (Section == INDEX_NONE) continue;
			if (FProcMeshSection* S = Mesh->GetProcMeshSection(Section)) S->bEnableCollision = true;
		}
		Mesh->ClearCollisionConvexMeshes(); // public; it rebuilds the collision once
		bCollisionAsked = true;
	});

	Surfaces->AnchorM = OsdsTileBuilder::TextureAnchorM(InBuild->Tile, InBuild->TileSizeM);
	Surfaces->WaterLevels = InBuild->WaterLevels;
	Surfaces->WaterCells = InBuild->WaterCells;
	Surfaces->TileSizeM = InBuild->TileSizeM;
	bBrushPainted = InBuild->Brush.IsValid();
	if (bBrushPainted) Surfaces->Bumps = InBuild->Brush->Bumps;
	{
		FScopeLock Lock(&SurfaceLock);
		SurfaceMap = Surfaces;
	}

	// Parked cars wait for PlaceParkedCars (drawn runs only: they are scenery and obstacles).
	for (AActor* Old : ParkedCars)
	{
		if (Old) Old->Destroy();
	}
	ParkedCars.Reset();
	ParkedWaiting.Reset();
	ParkedHeld.Reset();
	if (Resources && CVarParkedCars.GetValueOnGameThread() != 0) QueueParkedCars(MoveTemp(InBuild->ParkedCars));
	InBuild->ParkedCars.Empty();

	// Palms: one instanced component per variant on this tile.
	for (UInstancedStaticMeshComponent* Old : PalmComponents)
	{
		if (Old) Old->DestroyComponent();
	}
	PalmComponents.Reset();
	if (Resources && !InBuild->PalmInstances.IsEmpty())
	PendingSteps.Add([this, InBuild, Resources]()
	{
		OSDS_HITCH_SCOPE("tile install: palms");
		const AOsdsWorldStreamer* Stream = Cast<AOsdsWorldStreamer>(GetOwner());
		PalmComponents.SetNum(Resources->PalmMeshes.Num());
		for (int32 Variant = 0; Variant < Resources->PalmMeshes.Num(); ++Variant)
		{
			TArray<FTransform> Transforms;
			for (const FOsdsPalmInstance& Palm : InBuild->PalmInstances)
			{
				if (Palm.Variant != Variant) continue;
				const OsdsTileDetail::FPalmDimensions Space = OsdsTileDetail::PalmDimensions(Variant, Palm.Scale);
				if (Stream && Stream->IntersectsBuilding(GetActorLocation() + Palm.LocationCm, Space.RadiusM, Space.HeightM)) continue;
				Transforms.Add(FTransform(FRotator(0.0, Palm.YawDeg, 0.0), Palm.LocationCm, FVector(Palm.Scale)));
			}
			if (Transforms.IsEmpty() || !Resources->PalmMeshes[Variant]) continue;
			UInstancedStaticMeshComponent* Palms = NewObject<UInstancedStaticMeshComponent>(this, *FString::Printf(TEXT("Palms%d"), Variant));
			Palms->SetMobility(EComponentMobility::Movable);
			Palms->SetupAttachment(Mesh);
			Palms->SetStaticMesh(Resources->PalmMeshes[Variant]);
			Palms->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
			Palms->SetCastShadow(true);
			Palms->RegisterComponent();
			Palms->AddInstances(Transforms, false, false);
			AddInstanceComponent(Palms);
			PalmComponents[Variant] = Palms;
		}
		InBuild->PalmInstances.Empty();
	});

	// CARLA models placed by rule: one instanced component per model on this tile, drawn to the
	// model's own distance, shadows and collision as the catalogue says.
	for (UInstancedStaticMeshComponent* Old : PropComponents)
	{
		if (Old) Old->DestroyComponent();
	}
	PropComponents.Reset();
	Herds.Reset();
	// The props of world-props.json, each model in a step of its own once it is loaded: nothing else waits for them.
	{
		const TArray<FOsdsCarlaEntry>& Catalogue = OsdsCarlaCatalog::Entries();
		TMap<int32, TSharedRef<TArray<FOsdsPropInstance>>> Late;
		for (const FOsdsPropInstance& P : InBuild->PropInstances)
		{
			if (!Catalogue.IsValidIndex(P.Entry) || !Catalogue[P.Entry].bLate) continue;
			const TSharedRef<TArray<FOsdsPropInstance>>* Have = Late.Find(P.Entry);
			(Have ? *Have : Late.Add(P.Entry, MakeShared<TArray<FOsdsPropInstance>>()))->Add(P);
		}
		if (Late.Num() > 0) InBuild->PropInstances.RemoveAll([&Catalogue](const FOsdsPropInstance& P) { return Catalogue.IsValidIndex(P.Entry) && Catalogue[P.Entry].bLate; });
		const bool bNow = !Resources || !FApp::CanEverRender(); // those runs install everything at once and never tick
		for (const TPair<int32, TSharedRef<TArray<FOsdsPropInstance>>>& Pair : Late)
		{
			AddInstallStep([this, EntryIndex = Pair.Key, Pieces = Pair.Value, Until = MakeShared<double>(0.0), bNow]() -> bool
			{
				OSDS_HITCH_SCOPE("tile install: late props");
				const OsdsStreetProps::ELoad State = OsdsStreetProps::Want(EntryIndex, bNow);
				if (State == OsdsStreetProps::ELoad::Waiting)
				{
					// At most 15 s (then this tile goes without it), so a stuck file never holds up a start.
					const double Now = FPlatformTime::Seconds();
					if (*Until <= 0.0) *Until = Now + 15.0;
					return Now >= *Until;
				}
				UStaticMesh* PropMesh = State == OsdsStreetProps::ELoad::Ready ? OsdsStreetProps::LateMesh(EntryIndex) : nullptr;
				if (!PropMesh) return true;
				const FOsdsCarlaEntry& Entry = OsdsCarlaCatalog::Entries()[EntryIndex];
				TArray<int32> Members;
				for (int32 i = 0; i < Pieces->Num(); ++i) Members.Add(i);
				const bool bNearShadow = Entry.bShadow && Entry.ShadowM > 0.0;
				if (OsdsLife::IsAnimal(Entry.Kind))
				{
					FHerd& Herd = Herds.AddDefaulted_GetRef();
					Herd.Entry = EntryIndex;
					for (const FOsdsPropInstance& P : *Pieces)
					{
						Herd.Places.Add(FTransform(FRotator(0.0, P.YawDeg, 0.0), P.LocationCm, FVector(P.Scale)));
						Herd.Spots.Add(Build.IsValid() ? Build->Animals.IndexOfByPredicate([&P](const FOsdsAnimalSpot& A) { return A.Entry == P.Entry && A.LocationCm == P.LocationCm; }) : INDEX_NONE);
					}
					for (int32 Copy = 0; Copy < (bNearShadow ? 2 : 1); ++Copy)
					{
						UInstancedStaticMeshComponent* C = MakePropComponent(this, Mesh, PropMesh, Entry, EntryIndex, Members.Num(), Entry.CullM, false, bNearShadow, Copy == 1);
						AddInstanceComponent(C);
						PropComponents.Add(C);
						C->SetNumCustomDataFloats(OsdsStreetProps::NumAnimalFloats);
						C->SetHasPerInstancePrevTransforms(true); // motion vectors when it walks
						TArray<FPrimitiveInstanceId>& Ids = Copy == 1 ? Herd.ShadowIds : Herd.BodyIds;
						float Data[OsdsStreetProps::NumAnimalFloats] = {};
						Data[OsdsStreetProps::NumAnimalFloats - 1] = 1.f; // it shows
						for (const FTransform& At : Herd.Places)
						{
							Ids.Add(C->AddInstanceById(At));
							C->SetCustomDataById(Ids.Last(), TConstArrayView<float>(Data, OsdsStreetProps::NumAnimalFloats));
						}
						(Copy == 1 ? Herd.Shadow : Herd.Body) = C;
					}
					return true;
				}
				for (int32 Copy = 0; Copy < (bNearShadow ? 2 : 1); ++Copy)
				{
					UInstancedStaticMeshComponent* C = MakePropComponent(this, Mesh, PropMesh, Entry, EntryIndex, Members.Num(), Entry.CullM, false, bNearShadow, Copy == 1);
					AddInstanceComponent(C);
					PropComponents.Add(C);
					AddPropPieces(*C, *PropMesh, Entry, *Pieces, Members, Copy == 1);
				}
				return true;
			});
		}
	}
	if (!InBuild->PropInstances.IsEmpty())
	{
		// One step for all of it took 23 to 50 ms while driving (#278). Once the car is placed, moving or not, it goes in by
		// parts: the models asked for off the game thread now, then a few thousand pieces a step. Behind the loading screen
		// all at once was one step of 100 to 508 ms a tile (Kansas and Chicago, 2026-12-22), and the loading screen stood still:
		// it goes in by parts there too, within osds.Start.InstallMs. Each part loads its own model then: the engine's loading
		// off the game thread gets a few ms a frame, and the start would wait for it.
		const TSharedRef<FPropLoad> Load = MakeShared<FPropLoad>();
		bool bAskModels = false;
		{
			const int32 Mode = CVarPropSteps.GetValueOnGameThread();
			const AOsdsWorldStreamer* Stream = Cast<AOsdsWorldStreamer>(GetOwner());
			const bool bStart = Stream && Stream->IsStartPending();
			Load->bSplit = Mode >= 2 || (Mode == 1 && Stream && (!bStart || AOsdsWorldStreamer::StartInstallMs() > 0.0));
			bAskModels = Load->bSplit && (Mode >= 2 || !bStart);
		}
		if (bAskModels)
		{
			const TArray<FOsdsCarlaEntry>& Catalogue = OsdsCarlaCatalog::Entries();
			TBitArray<> Seen(false, Catalogue.Num());
			for (const FOsdsPropInstance& P : InBuild->PropInstances)
			{
				if (!Catalogue.IsValidIndex(P.Entry) || Seen[P.Entry]) continue;
				Seen[P.Entry] = true;
				const FString& Path = Catalogue[P.Entry].Path;
				if (Path.EndsWith(TEXT(".glb")) || FSoftObjectPath(Path).ResolveObject()) continue; // model files load at the start (OsdsStreetProps::Warm)
				++Load->Waiting;
				LoadPackageAsync(FPackageName::ObjectPathToPackageName(Path), FLoadPackageAsyncDelegate::CreateLambda(
					[Load, Entry = P.Entry](const FName&, UPackage*, EAsyncLoadingResult::Type)
				{
					OsdsCarlaCatalog::Mesh(Entry); // in memory now: this keeps it
					--Load->Waiting;
				}));
			}
		}
		AddInstallStep([this, InBuild, Load]() -> bool
		{
			OSDS_HITCH_SCOPE("tile install: props");
			if (Load->Waiting > 0)
			{
				// Models still on their way: look again after the other steps, at most 3 s (then they load here, as before).
				const double Now = FPlatformTime::Seconds();
				if (Load->Until <= 0.0) Load->Until = Now + 3.0;
				if (Now < Load->Until) return false;
			}
			// One component per model and draw distance (the close-up ground scatter is drawn nearer than the verges).
			TMap<TPair<int32, int32>, TArray<int32>> ByEntry;
			for (int32 i = 0; i < InBuild->PropInstances.Num(); ++i)
			{
				const FOsdsPropInstance& P = InBuild->PropInstances[i];
				ByEntry.FindOrAdd(TPair<int32, int32>(P.Entry, FMath::RoundToInt(P.CullM))).Add(i);
			}
			const TArray<FOsdsCarlaEntry>& Catalogue = OsdsCarlaCatalog::Entries();
			TArray<TFunction<void()>> Steps;
			for (TPair<TPair<int32, int32>, TArray<int32>>& Pair : ByEntry)
			{
				const int32 EntryIndex = Pair.Key.Key;
				if (!Catalogue.IsValidIndex(EntryIndex)) continue;
				const FOsdsCarlaEntry& E = Catalogue[EntryIndex];
				// Only the close-up scatter sets its own draw distance; everything else keeps its component as it was.
				const bool bScatter = Pair.Key.Value > 0;
				const double CullM = bScatter ? static_cast<double>(Pair.Key.Value) : E.CullM;
				const TSharedRef<TArray<int32>> Members = MakeShared<TArray<int32>>(MoveTemp(Pair.Value));
				// Street furniture: shadows only near the car (a second, shadow-only copy drawn to
				// ShadowM; Nanite and the virtual shadow map cull it by distance from the camera).
				const bool bNearShadow = !bScatter && E.bShadow && E.ShadowM > 0.0;
				const bool bStreetPiece = !E.bFurniture && (E.Where == TEXT("sidewalk") || E.Where == TEXT("frontage"));
				const bool bShadowCopy = bNearShadow && (!bStreetPiece || CVarStreetShadows.GetValueOnGameThread() != 0);
				for (int32 Copy = 0; Copy < (bShadowCopy ? 2 : 1); ++Copy)
				{
					const bool bShadowOnly = Copy == 1;
					// Pieces a step, about 2 to 4 ms (estimate): a piece with collision also makes a physics body.
					const int32 Chunk = !Load->bSplit ? Members->Num() : E.bCollide && !bShadowOnly ? 100 : 2000;
					const TSharedRef<TWeakObjectPtr<UInstancedStaticMeshComponent>> Made = MakeShared<TWeakObjectPtr<UInstancedStaticMeshComponent>>();
					for (int32 First = 0; First < Members->Num(); First += Chunk)
					{
						const int32 End = FMath::Min(First + Chunk, Members->Num());
						Steps.Add([this, InBuild, Members, Made, EntryIndex, CullM, bScatter, bNearShadow, bShadowOnly, First, End]()
						{
							OSDS_HITCH_SCOPE("tile install: props");
							const FOsdsCarlaEntry& Entry = OsdsCarlaCatalog::Entries()[EntryIndex];
							UStaticMesh* PropMesh = OsdsCarlaCatalog::Mesh(EntryIndex);
							if (!PropMesh) return;
							if (First == 0) *Made = MakePropComponent(this, Mesh, PropMesh, Entry, EntryIndex, Members->Num(), CullM, bScatter, bNearShadow, bShadowOnly);
							UInstancedStaticMeshComponent* C = Made->Get();
							if (!C) return;
							if (First == 0)
							{
								AddInstanceComponent(C);
								PropComponents.Add(C);
							}
							// A hierarchical component sorts its pieces once, after the last part.
							UHierarchicalInstancedStaticMeshComponent* Tree = End - First < Members->Num() ? Cast<UHierarchicalInstancedStaticMeshComponent>(C) : nullptr;
							if (Tree) Tree->bAutoRebuildTreeOnInstanceChanges = false;
							AddPropPieces(*C, *PropMesh, Entry, InBuild->PropInstances, TConstArrayView<int32>(*Members).Slice(First, End - First), bShadowOnly);
							if (Tree && End == Members->Num())
							{
								Tree->bAutoRebuildTreeOnInstanceChanges = true;
								Tree->BuildTreeIfOutdated(true, false);
							}
						});
					}
				}
			}
			Steps.Add([InBuild]() { InBuild->PropInstances.Empty(); });
			if (Load->bSplit) PendingSteps.Insert(MoveTemp(Steps), 0);
			else for (const TFunction<void()>& Step : Steps) Step();
			return true;
		});
	}

	// Fence mesh, cables and overhead wires (OsdsThin): apart from the tile's own mesh, whose cached shadows they would spoil.
	if (ThinMesh) ThinMesh->DestroyComponent();
	ThinMesh = nullptr;
	if (Resources && InBuild->ThinData.IsValid())
	{
		PendingSteps.Add([this, InBuild]()
		{
			OSDS_HITCH_SCOPE("tile install: thin things");
			UMaterialInterface* Material = OsdsThin::DrawnMaterial();
			if (!Material || !InBuild->ThinData.IsValid()) return;
			UStaticMesh* Static = NewObject<UStaticMesh>(this, NAME_None, RF_Transient);
			Static->GetStaticMaterials().Add_GetRef(FStaticMaterial(Material, TEXT("Thin"))).UVChannelData = FMeshUVChannelInfo(1.f);
			Static->bSupportRayTracing = false;
			Static->SetRenderData(MoveTemp(InBuild->ThinData));
			Static->InitResources();
			Static->CalculateExtendedBounds();
			UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(this);
			C->SetMobility(EComponentMobility::Movable);
			C->SetupAttachment(Mesh);
			C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			C->SetCastShadow(false);
			C->bVisibleInRayTracing = false;
			C->bAffectDistanceFieldLighting = false;
			C->bAffectDynamicIndirectLighting = false;
			C->SetTranslucentSortPriority(-10); // behind the car's glass, smoke and rain
			C->SetStaticMesh(Static);
			C->SetMaterial(0, Material);
			C->RegisterComponent();
			AddInstanceComponent(C);
			ThinMesh = C;
		});
	}
	InBuild->Thin = FOsdsMeshData();

	// The Brush's marks and things (OsdsBrush): built on the worker; here the pieces only become meshes, a step each kind.
	for (UPrimitiveComponent* Old : BrushComponents) if (Old) Old->DestroyComponent();
	BrushComponents.Reset();
	BrushFamilies.Reset();
	if (Resources && InBuild->Brush.IsValid() && (!InBuild->Brush->Pieces.IsEmpty() || !InBuild->Brush->Things.IsEmpty()))
	{
		TSharedPtr<FOsdsBrushPaint, ESPMode::ThreadSafe> Paint = InBuild->Brush;
		PendingSteps.Add([this, Paint]()
		{
			OSDS_HITCH_SCOPE("tile install: brush marks");
			UMaterialInterface* Marks = OsdsBrush::MarkMaterial();
			if (!Marks) return;
			for (FOsdsBrushPaint::FPiece& Piece : Paint->Pieces)
			{
				if (!Piece.Data) continue;
				UStaticMesh* Static = NewObject<UStaticMesh>(this, NAME_None, RF_Transient);
				Static->GetStaticMaterials().Add_GetRef(FStaticMaterial(Marks, TEXT("Marks"))).UVChannelData = FMeshUVChannelInfo(1.f);
				Static->bSupportRayTracing = false;
				Static->SetRenderData(MoveTemp(Piece.Data));
				Static->InitResources();
				Static->CalculateExtendedBounds();
				UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(this);
				C->SetMobility(EComponentMobility::Movable);
				C->SetupAttachment(Mesh);
				C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				// Paint on the surface: no shadow, no ray tracing, no distance field; gone past its distance (the shader fades it first).
				C->SetCastShadow(false);
				C->bVisibleInRayTracing = false;
				C->bAffectDistanceFieldLighting = false;
				C->bAffectDynamicIndirectLighting = false;
				C->SetCullDistance(Piece.CullM * 100.f);
				C->SetStaticMesh(Static);
				C->SetMaterial(0, Marks);
				C->RegisterComponent();
				AddInstanceComponent(C);
				BrushComponents.Add(C);
				BrushFamilies.Add(0xFF);
			}
			ApplyBrushSwitches();
		});
		// Things of one mesh, family and distance draw as one instanced component.
		TMap<uint32, TArray<int32>> Groups;
		for (int32 i = 0; i < Paint->Things.Num(); ++i)
		{
			const FOsdsBrushThing& T = Paint->Things[i];
			Groups.FindOrAdd(static_cast<uint32>(T.Kind) | (static_cast<uint32>(T.Family) << 8) | (static_cast<uint32>(FMath::RoundToInt32(T.DrawM)) << 16)).Add(i);
		}
		for (TPair<uint32, TArray<int32>>& Group : Groups)
		{
			const uint32 Key = Group.Key;
			TArray<int32> Members = MoveTemp(Group.Value);
			PendingSteps.Add([this, Paint, Key, Members]()
			{
				OSDS_HITCH_SCOPE("tile install: brush things");
				const OsdsBrush::EThing Kind = static_cast<OsdsBrush::EThing>(Key & 0xFFu);
				UStaticMesh* Thing = OsdsBrush::ThingMesh(Kind);
				if (!Thing) return;
				TArray<FTransform> Transforms;
				Transforms.Reserve(Members.Num());
				for (const int32 i : Members)
				{
					const FOsdsBrushThing& T = Paint->Things[i];
					Transforms.Add(FTransform(FRotator(T.Turn), FVector(T.At) * 100.0, FVector(T.Scale)));
				}
				UHierarchicalInstancedStaticMeshComponent* C = NewObject<UHierarchicalInstancedStaticMeshComponent>(this);
				C->SetMobility(EComponentMobility::Movable);
				C->SetupAttachment(Mesh);
				C->SetStaticMesh(Thing);
				C->SetCollisionEnabled(ECollisionEnabled::NoCollision); // never an obstacle: none lie in a lane, and the stones are small
				// Outcrops and boulders throw a shadow; small stones and scraps would cost more than they show.
				C->SetCastShadow(Kind == OsdsBrush::EThing::OutcropA || Kind == OsdsBrush::EThing::OutcropB);
				C->bVisibleInRayTracing = false;
				C->bAffectDistanceFieldLighting = false;
				C->bAffectDynamicIndirectLighting = false;
				C->SetCullDistances(0, FMath::RoundToInt32((Key >> 16) * 100.0));
				C->NumCustomDataFloats = 3;
				C->RegisterComponent();
				C->AddInstances(Transforms, false, false);
				for (int32 k = 0; k < Members.Num(); ++k)
				{
					const FVector3f& Colour = Paint->Things[Members[k]].Colour;
					const float Data[3] = { Colour.X, Colour.Y, Colour.Z };
					C->SetCustomData(k, MakeArrayView(Data, 3), k + 1 == Members.Num());
				}
				AddInstanceComponent(C);
				BrushComponents.Add(C);
				BrushFamilies.Add(static_cast<uint8>((Key >> 8) & 0xFFu));
				ApplyBrushSwitches();
			});
		}
	}

	// A race venue's repeated things (OsdsTrackVenue): one instanced component and one install step per kind.
	if (Resources && !InBuild->VenueInstances.IsEmpty())
	{
		TArray<int32> Kinds;
		for (const FOsdsVenueInstance& I : InBuild->VenueInstances)
		{
			// A catch fence's posts are the tile's own; its mesh is in Thin.
			if (!InBuild->bThinFences || I.Kind != EOsdsVenueMesh::CatchFence) Kinds.AddUnique(static_cast<int32>(I.Kind));
		}
		for (int32 k = 0; k < Kinds.Num(); ++k)
		{
			const EOsdsVenueMesh Kind = static_cast<EOsdsVenueMesh>(Kinds[k]);
			const bool bLast = k + 1 == Kinds.Num();
			// The mesh in a step of its own: the first tile at a track makes it.
			const EOsdsVenueMesh Drawn = InBuild->bThinFences && Kind == EOsdsVenueMesh::LowFence ? EOsdsVenueMesh::LowFencePosts : Kind;
			PendingSteps.Add([Resources, Drawn]() { OSDS_HITCH_SCOPE("tile install: venue mesh"); Resources->VenueMesh(Drawn); });
			PendingSteps.Add([this, InBuild, Resources, Kind, Drawn, bLast]()
			{
				OSDS_HITCH_SCOPE("tile install: venue");
				const OsdsVenueMeshes::FInfo Info = OsdsVenueMeshes::Info(Kind);
				if (UStaticMesh* VenueMesh = Resources->VenueMesh(Drawn))
				{
					TArray<FTransform> Transforms;
					for (const FOsdsVenueInstance& I : InBuild->VenueInstances)
					{
						if (I.Kind == Kind) Transforms.Add(FTransform(FRotator(I.PitchDeg, I.YawDeg, 0.0), I.LocationCm, FVector(I.Scale)));
					}
					UHierarchicalInstancedStaticMeshComponent* C = NewObject<UHierarchicalInstancedStaticMeshComponent>(this);
					C->SetMobility(EComponentMobility::Movable);
					C->SetupAttachment(Mesh);
					C->SetStaticMesh(VenueMesh);
					C->SetCollisionProfileName(Info.bCollide ? UCollisionProfile::BlockAll_ProfileName : UCollisionProfile::NoCollision_ProfileName);
					C->SetCastShadow(Info.bShadow);
					C->bVisibleInRayTracing = false;
					C->bAffectDistanceFieldLighting = false;
					C->bAffectDynamicIndirectLighting = false;
					C->SetCullDistances(0, FMath::RoundToInt(Info.CullM * 100.0));
					C->RegisterComponent();
					C->AddInstances(Transforms, false, false);
					AddInstanceComponent(C);
					PropComponents.Add(C);
				}
				if (bLast) InBuild->VenueInstances.Empty();
			});
		}
	}

	if (Resources)
	{
		// The ground mask: its mips were built on the worker, so here it is only uploaded (no
		// blank mask for a frame or two any more).
		MaskTexture = InBuild->MaskMips.Num() > 0
			? UOsdsWorldResources::CreateTextureFromMips(this, NAME_None, MoveTemp(InBuild->MaskMips), OsdsGroundMask::Size, OsdsGroundMask::Size, true, false)
			: nullptr;
		RecipeTexture = InBuild->RecipeMips.Num() > 0
			? UOsdsWorldResources::CreateTextureFromMips(this, NAME_None, MoveTemp(InBuild->RecipeMips), OsdsGroundRecipe::Size, OsdsGroundRecipe::Size, true, false)
			: nullptr;
		ScanMatTexture = InBuild->ScanMatMips.Num() > 0
			? UOsdsWorldResources::CreateTextureFromMips(this, NAME_None, MoveTemp(InBuild->ScanMatMips), OsdsScan::Stored, OsdsScan::Stored, false, false)
			: nullptr;
		RoadMemoryTexture = InBuild->RoadMemoryMips.Num() > 0
			? UOsdsWorldResources::CreateTextureFromMips(this, NAME_None, MoveTemp(InBuild->RoadMemoryMips), OsdsRoadMemory::Size, OsdsRoadMemory::Size, true, false)
			: nullptr;
		const FVector2d Anchor = OsdsTileBuilder::TextureAnchorM(TileId, InBuild->TileSizeM);
		const FIntPoint AerialTile = OsdsGeo::AerialTileOf(TileId);
		// With the tile's own zoom-16 photograph: the whole texture is this tile (Cell.z 2).
		const FLinearColor Cell = (Aerial && Photo16) ? FLinearColor(0.f, 0.f, 2.f, 0.f)
			: FLinearColor(TileId.X - AerialTile.X * 4, TileId.Y - AerialTile.Y * 4, Aerial ? 1.f : 0.f, 0.f);
		if (Aerial && Photo16) Aerial = Photo16;
		Materials.Reset();
		for (int32 i = 0; i < static_cast<int32>(EOsdsTileLayer::Count); ++i)
		{
			const bool bRealWater = WaterMesh && i == static_cast<int32>(EOsdsTileLayer::Water) && OsdsRealWater::Material();
			UMaterialInterface* Base = bRealWater ? OsdsRealWater::Material() : Resources->GetLayerMaterial(static_cast<EOsdsTileLayer>(i));
			UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(Base, this);
			// The rain and the tide find it here. Not real water: UOsdsRealWater moves its level slowly, and this list would
			// throw it to the new tide at once and back.
			if (!bRealWater) Resources->AddLayerInstance(static_cast<EOsdsTileLayer>(i), MID);
			MID->SetVectorParameterValue(TEXT("Anchor"), FLinearColor(Anchor.X, Anchor.Y, 0.f, 0.f));
			MID->SetScalarParameterValue(TEXT("TileSizeCm"), InBuild->TileSizeM * 100.0);
			MID->SetVectorParameterValue(TEXT("Cell"), Cell);
			MID->SetTextureParameterValue(TEXT("Mask"), MaskTexture ? MaskTexture.Get() : Resources->BlankTexture.Get());
			MID->SetTextureParameterValue(TEXT("Recipe"), RecipeTexture ? RecipeTexture.Get() : Resources->BlankTexture.Get());
			MID->SetScalarParameterValue(TEXT("RecipeOn"), RecipeTexture ? 1.f : 0.f);
			MID->SetTextureParameterValue(TEXT("RoadMem"), RoadMemoryTexture ? RoadMemoryTexture.Get() : Resources->BlankTexture.Get());
			MID->SetScalarParameterValue(TEXT("RoadMemOn"), RoadMemoryTexture ? 1.f : 0.f);
			MID->SetTextureParameterValue(TEXT("ScanMat"), ScanMatTexture ? ScanMatTexture.Get() : Resources->BlankTexture.Get());
			MID->SetScalarParameterValue(TEXT("ScanMatOn"), ScanMatTexture ? 1.f : 0.f);
			MID->SetTextureParameterValue(TEXT("Aerial"), Aerial ? Aerial : Resources->BlankTexture.Get());
			MID->SetTextureParameterValue(TEXT("Grass"), Resources->GrassTexture);
			MID->SetTextureParameterValue(TEXT("Sand"), Resources->SandTexture);
			MID->SetTextureParameterValue(TEXT("Grain"), Resources->AsphaltTexture);
			MID->SetTextureParameterValue(TEXT("Asphalt"), Resources->AsphaltTexture);
			MID->SetVectorParameterValue(TEXT("GrassMean"), Resources->GrassMean);
			MID->SetVectorParameterValue(TEXT("SandMean"), Resources->SandMean);
			MID->SetVectorParameterValue(TEXT("GrainMean"), Resources->AsphaltMean);
			MID->SetVectorParameterValue(TEXT("AsphaltMean"), Resources->AsphaltMean);
			MID->SetScalarParameterValue(TEXT("Lights"), LightsOn);
			MID->SetScalarParameterValue(TEXT("Day"), DayLevel);
			// The grass field (world-detail-methods.md): on unless -OsdsNoGrassField; the dry
			// share comes from the tile's context record (Köppen class and month), and
			// -OsdsGrassDry=0..1 overrides it.
			static const bool bGrassField = !FParse::Param(FCommandLine::Get(), TEXT("OsdsNoGrassField"));
			static float GrassDryOverride = -1.f;
			static const bool bGrassDryOverride = [] { float V = 0.f; const bool b = FParse::Value(FCommandLine::Get(), TEXT("OsdsGrassDry="), V); GrassDryOverride = FMath::Clamp(V, 0.f, 1.f); return b; }();
			const float GrassDry = bGrassDryOverride ? GrassDryOverride : (InBuild->Context.IsValid() ? FMath::Clamp(InBuild->Context->GrassDry, 0.f, 1.f) : 0.f);
			MID->SetScalarParameterValue(TEXT("GrassField"), bGrassField ? 1.f : 0.f);
			MID->SetScalarParameterValue(TEXT("GrassDry"), GrassDry);
			const FOsdsTileContext* Ctx = InBuild->Context.Get();
			const float Dormant = bGrassDryOverride ? OsdsClimate::DormantShareOfDry(GrassDry)
				: (Ctx ? Ctx->Dormant : 0.0f);
			MID->SetScalarParameterValue(TEXT("Dormant"), Dormant);
			MID->SetScalarParameterValue(TEXT("WildGrass"), Ctx ? OsdsClimate::WildGrassShare(Ctx->Koppen, Ctx->Climate)
				* OsdsClimate::WildGrassBuiltFactor(InBuild->BuildingCount, InBuild->TileSizeM) : 0.0f);
			MID->SetScalarParameterValue(TEXT("WildCured"), Ctx ? OsdsClimate::WildCuredShare(Ctx->Koppen, Ctx->Climate, OsdsGeo::TileRowLatitudeDeg(InBuild->Tile.Y), Ctx->Month) : 0.0f);
			// TINT (the place's own grass, soil, sand and paving hues): the scan's when there is one
			// (an eye may have filled it), else the build's colour match; x1 without a photograph.
			{
				const OsdsScan::FTint* Tints = InBuild->Scan.IsValid() ? InBuild->Scan->Tint : InBuild->Tint;
				auto Tint = [Tints](OsdsScan::EClass C) { const OsdsScan::FTint& T = Tints[static_cast<int32>(C)]; return FLinearColor(T.R / 128.f, T.G / 128.f, T.B / 128.f, 1.f); };
				// Dormant in its season (the same share on the verge the road material blends into).
				MID->SetVectorParameterValue(TEXT("TintGrass"), Tint(OsdsScan::EClass::GrassShort) * OsdsClimate::DormantGrassTint(Dormant));
				MID->SetVectorParameterValue(TEXT("TintSoil"), Tint(OsdsScan::EClass::BareSoil));
				MID->SetVectorParameterValue(TEXT("TintSand"), Tint(OsdsScan::EClass::Sand));
				MID->SetVectorParameterValue(TEXT("TintPaved"), Tint(OsdsScan::EClass::Paving));
			}
			// The AI detail kit (world-detail-methods.md): on unless -OsdsNoDetailLayer.
			static const bool bDetailLayer = !FParse::Param(FCommandLine::Get(), TEXT("OsdsNoDetailLayer"));
			MID->SetTextureParameterValue(TEXT("DetailAlb"), Resources->DetailAlbTexture);
			if (Resources->FieldNoiseTexture) MID->SetTextureParameterValue(TEXT("FieldNoise"), Resources->FieldNoiseTexture);
			MID->SetTextureParameterValue(TEXT("DetailNrm"), Resources->DetailNrmTexture);
			MID->SetScalarParameterValue(TEXT("DetailLayer"), bDetailLayer ? 1.f : 0.f);
			// The AI-painted rooms behind the windows (lab/rooms).
			if (Resources->RoomsTexture && CVarPaintedRooms.GetValueOnGameThread() != 0)
			{
				MID->SetTextureParameterValue(TEXT("Rooms"), Resources->RoomsTexture);
				MID->SetScalarParameterValue(TEXT("RoomsOn"), 1.f);
			}
			// The AI-painted wear (lab/surfaces) on walls, roads and ground; the props share the wall shader and stay as they are.
			static const bool bPaintedWear = !FParse::Param(FCommandLine::Get(), TEXT("OsdsNoPaintedWear"));
			if (bPaintedWear && Resources->WearTexture && (i == static_cast<int32>(EOsdsTileLayer::Building)
				|| i == static_cast<int32>(EOsdsTileLayer::Asphalt) || i == static_cast<int32>(EOsdsTileLayer::Terrain)))
			{
				MID->SetTextureParameterValue(TEXT("Wear"), Resources->WearTexture);
				MID->SetScalarParameterValue(TEXT("WearOn"), FMath::Clamp(CVarPaintedWear.GetValueOnGameThread(), 0.0f, 1.0f));
			}
			// The Material layer (World/OsdsMaterialLayer.h): the buildings only; the props share the shader and keep their look.
			if (i == static_cast<int32>(EOsdsTileLayer::Building) && Resources->MaterialTableTexture)
			{
				MID->SetTextureParameterValue(TEXT("MatTab"), Resources->MaterialTableTexture);
				MID->SetScalarParameterValue(TEXT("MatOn"), 1.f);
				if (Resources->MaterialAlbedoAtlas && Resources->MaterialDataAtlas)
				{
					MID->SetTextureParameterValue(TEXT("AtlasAlb"), Resources->MaterialAlbedoAtlas);
					MID->SetTextureParameterValue(TEXT("AtlasDat"), Resources->MaterialDataAtlas);
					MID->SetScalarParameterValue(TEXT("AtlasOn"), 1.f);
				}
			}
			SetLookSwitches(MID, InBuild->Brush.IsValid());
			if (i == static_cast<int32>(EOsdsTileLayer::Terrain)) MID->SetScalarParameterValue(TEXT("BedSand"), bSandyBed ? 1.f : 0.f);
			Materials.Add(MID);
			if (WaterMesh && i == static_cast<int32>(EOsdsTileLayer::Water))
			{
				WaterMesh->SetMaterial(0, MID);
				if (bRealWater)
				{
					OsdsRealWater::SetPlace(*MID, *InBuild);
					if (const UOsdsRealWater* Weather = GetWorld() ? GetWorld()->GetSubsystem<UOsdsRealWater>() : nullptr) Weather->Feed(*MID);
				}
			}
			const int32 Slot = RenderSlots.IndexOfByKey(i);
			if (RenderMesh && Slot != INDEX_NONE)
			{
				RenderMesh->SetMaterial(Slot, MID);
			}
		}
	}
	if (Resources)
	{
		// First of the steps: the ground mask (the collision sections queued above run after it).
		if (!MaskTexture) PendingSteps.Insert([this, InBuild]()
		{
			OSDS_HITCH_SCOPE("tile install: ground mask");
			MaskTexture = UOsdsWorldResources::CreateTexture(this, NAME_None, InBuild->Mask, OsdsGroundMask::Size, OsdsGroundMask::Size, true, false);
			InBuild->Mask.Empty();
			for (UMaterialInstanceDynamic* MID : Materials)
			{
				if (MID) MID->SetTextureParameterValue(TEXT("Mask"), MaskTexture);
			}
		}, 0);
	}

	// The named places' lettering: one text component each, in the Signs material.
	for (UTextRenderComponent* Old : SignComponents)
	{
		if (Old) Old->DestroyComponent();
	}
	SignComponents.Reset();
	const int32 SignsSlot = static_cast<int32>(EOsdsTileLayer::Signs);
	if (Resources && Materials.IsValidIndex(SignsSlot) && CVarSigns.GetValueOnGameThread() != 0)
	PendingSteps.Add([this, InBuild, SignsSlot]()
	{
		OSDS_HITCH_SCOPE("tile install: signs");
		for (int32 s = 0; s < InBuild->Signs.Num(); ++s)
		{
			const FOsdsSign& Sign = InBuild->Signs[s];
			UTextRenderComponent* Text = NewObject<UTextRenderComponent>(this, *FString::Printf(TEXT("Sign%d"), s));
			Text->SetMobility(EComponentMobility::Movable);
			Text->SetupAttachment(Mesh);
			Text->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Text->SetCastShadow(false);
			Text->SetTextMaterial(Materials[SignsSlot]);
			Text->SetHorizontalAlignment(EHTA_Center);
			Text->SetVerticalAlignment(EVRTA_TextCenter);
			// The glyphs' cap height is about 0.7 of the world size (Roboto).
			Text->SetWorldSize(Sign.LetterCm / 0.7f);
			FString Shown = Sign.Text;
			if (Sign.bStacked)
			{
				// One letter a line, the way the blade signs on the towers read.
				Shown.Reset();
				for (int32 c = 0; c < Sign.Text.Len(); ++c)
				{
					if (FChar::IsWhitespace(Sign.Text[c])) continue;
					if (!Shown.IsEmpty()) Shown += TEXT("<br>"); // the text component's line break
					Shown.AppendChar(Sign.Text[c]);
				}
				Text->SetVertSpacingAdjust(-0.12f * Sign.LetterCm / 0.7f);
			}
			Text->SetText(FText::FromString(Shown));
			const FLinearColor C = Sign.Colour;
			Text->SetTextRenderColor(FLinearColor(C.R, C.G, C.B, Sign.bNeon ? 1.f : 0.5f).ToFColor(false));
			Text->SetRelativeLocationAndRotation(Sign.LocationCm, FRotator(0.0, Sign.YawDeg, 0.0));
			// Narrow (or shorten) the lettering to the room it has.
			const FVector Size = Text->GetTextLocalSize();
			const double Span = Sign.bStacked ? Size.Z : Size.Y;
			if (Span > Sign.MaxSpanCm && Span > 1.0)
			{
				const float Squeeze = static_cast<float>(Sign.MaxSpanCm / Span);
				if (Sign.bStacked) Text->SetWorldSize(Text->WorldSize * Squeeze);
				else Text->SetXScale(Squeeze);
			}
			Text->SetCachedMaxDrawDistance(35000.f);
			Text->RegisterComponent();
			AddInstanceComponent(Text);
			SignComponents.Add(Text);
		}
		UE_LOG(LogTemp, Display, TEXT("OSDS tile %d_%d: %d signs"), TileId.X, TileId.Y, SignComponents.Num());
		InBuild->Signs.Empty();
	});
	Times.NoteStep((FPlatformTime::Seconds() - InstallStarted) * 1000.0); // this call is the first step
	// Headless runs (no Resources) and anything else: everything at once, as before.
	if (!Resources)
	{
		while (PendingSteps.Num() > 0) ContinueInstall(1e9);
	}
}

void AOsdsWorldTile::ShowBuildLayers(int32 Shown, UMaterialInterface* Hidden, UMaterialInterface* Bare)
{
	auto Has = [Shown](EOsdsBuildLayer L) { return Shown > static_cast<int32>(L); };
	auto LayerOf = [](EOsdsTileLayer L)
	{
		switch (L)
		{
		case EOsdsTileLayer::Terrain: return EOsdsBuildLayer::Ground;
		case EOsdsTileLayer::Water: return EOsdsBuildLayer::Photo;
		case EOsdsTileLayer::Asphalt: case EOsdsTileLayer::Concrete: case EOsdsTileLayer::Paint: return EOsdsBuildLayer::Roads;
		case EOsdsTileLayer::Building: return EOsdsBuildLayer::Buildings;
		case EOsdsTileLayer::Foliage: return EOsdsBuildLayer::Trees;
		default: return EOsdsBuildLayer::SmallThings;
		}
	};
	for (int32 Slot = 0; RenderMesh && Slot < RenderSlots.Num(); ++Slot)
	{
		const EOsdsTileLayer Layer = static_cast<EOsdsTileLayer>(RenderSlots[Slot]);
		UMaterialInterface* Own = Materials.IsValidIndex(RenderSlots[Slot]) ? Materials[RenderSlots[Slot]].Get() : nullptr;
		UMaterialInterface* Want = !Has(LayerOf(Layer)) ? Hidden : Layer == EOsdsTileLayer::Terrain && !Has(EOsdsBuildLayer::Photo) ? Bare : Own;
		if (Want && RenderMesh->GetMaterial(Slot) != Want) RenderMesh->SetMaterial(Slot, Want);
	}
	for (UInstancedStaticMeshComponent* Palm : PalmComponents) if (Palm) Palm->SetVisibility(Has(EOsdsBuildLayer::Trees));
	for (UInstancedStaticMeshComponent* Prop : PropComponents) if (Prop) Prop->SetVisibility(Has(EOsdsBuildLayer::SmallThings));
	if (ThinMesh) ThinMesh->SetVisibility(Has(EOsdsBuildLayer::SmallThings));
	if (WaterMesh) WaterMesh->SetVisibility(Has(EOsdsBuildLayer::Photo));
	bBrushShown = Has(EOsdsBuildLayer::SmallThings);
	ApplyBrushSwitches();
	for (UTextRenderComponent* Sign : SignComponents) if (Sign) Sign->SetVisibility(Has(EOsdsBuildLayer::Buildings));
	for (AActor* Car : ParkedCars) if (Car) Car->SetActorHiddenInGame(!Has(EOsdsBuildLayer::Life));
}

void AOsdsWorldTile::SetLightsOn(float Amount, float Day)
{
	const bool bLights = FMath::Abs(Amount - LightsOn) >= 0.01f, bDay = FMath::Abs(Day - DayLevel) >= 0.01f;
	if (!bLights && !bDay)
	{
		return;
	}
	if (bLights) LightsOn = Amount;
	if (bDay) DayLevel = Day;
	// A change of weather goes on for 45 s, in some eighty steps on every tile: only the materials that read these
	// (UOsdsWorldResources), and only what changed.
	for (const EOsdsTileLayer Layer : { EOsdsTileLayer::Building, EOsdsTileLayer::Props, EOsdsTileLayer::Scenery, EOsdsTileLayer::Signs })
	{
		const int32 Index = static_cast<int32>(Layer);
		UMaterialInstanceDynamic* MID = Materials.IsValidIndex(Index) ? Materials[Index].Get() : nullptr;
		if (!MID) continue;
		if (bLights) MID->SetScalarParameterValue(TEXT("Lights"), LightsOn);
		if (bDay && Layer != EOsdsTileLayer::Signs) MID->SetScalarParameterValue(TEXT("Day"), DayLevel);
	}
}

double AOsdsWorldTile::SurfaceHeightAt(const FVector2d& TileMetres) const
{
	if (!Build.IsValid())
	{
		return 0.0;
	}
	FOsdsRoadHit Hit;
	if (Build->Roads.FindCarriageway(TileMetres, Hit))
	{
		return Hit.Height;
	}
	return Build->TerrainHeightAt(TileMetres);
}

void AOsdsWorldTile::AddInstallStep(TFunction<bool()> Step)
{
	PendingSteps.Add([this, Step = MoveTemp(Step)]() { bStepWaits = !Step(); });
}

void AOsdsWorldTile::KeepTimes(const FOsdsTileTimes& InTimes)
{
	Times = InTimes;
	TimesAt = ETimes::Installing;
}

bool AOsdsWorldTile::TakeTimes(FOsdsTileTimes& Out)
{
	if (TimesAt != ETimes::Collision || HasPendingInstall() || !IsCollisionReady()) return false;
	Times.Lap(EOsdsTilePart::Collision);
	TimesAt = ETimes::Told;
	Out = Times;
	return true;
}

double AOsdsWorldTile::ContinueInstall(double BudgetMs)
{
	OSDS_HITCH_SCOPE("tile install: between steps");
	const double Start = FPlatformTime::Seconds();
	double Used = 0.0;
	int32 Waits = 0;
	while (PendingSteps.Num() > 0)
	{
		TFunction<void()> Step = MoveTemp(PendingSteps[0]);
		PendingSteps.RemoveAt(0, EAllowShrinking::No);
		const double StepStart = FPlatformTime::Seconds();
		bStepWaits = false;
		Step();
		const double StepMs = (FPlatformTime::Seconds() - StepStart) * 1000.0;
		Times.NoteStep(StepMs);
		if (bStepWaits)
		{
			// Something it needs is still loading: the other steps go first, and once only waiting ones are left, the next frame.
			PendingSteps.Add(MoveTemp(Step));
			Used = (FPlatformTime::Seconds() - Start) * 1000.0;
			if (++Waits >= PendingSteps.Num() || Used >= BudgetMs) break;
			continue;
		}
		UE_CLOG(StepMs > 20.0, LogTemp, Display, TEXT("OSDS tile %d_%d: an install step took %.1f ms (%d left)"), TileId.X, TileId.Y, StepMs, PendingSteps.Num());
		Used = (FPlatformTime::Seconds() - Start) * 1000.0;
		if (Used >= BudgetMs) break;
	}
	if (TimesAt == ETimes::Installing && PendingSteps.IsEmpty())
	{
		Times.Lap(EOsdsTilePart::Install);
		TimesAt = ETimes::Collision;
	}
	return Used;
}

void AOsdsWorldTile::CullPalmsAgainst(const FOsdsTileBuild& Neighbour)
{
	OSDS_HITCH_SCOPE("palms cleared beside a new tile");
	const FIntPoint Offset = TileId - Neighbour.Tile;
	const FVector2d OffsetM = FVector2d(Offset.X, Offset.Y) * Neighbour.TileSizeM;
	for (int32 Variant = 0; Variant < PalmComponents.Num(); ++Variant)
	{
		UInstancedStaticMeshComponent* Palms = PalmComponents[Variant];
		if (!Palms) continue;
		TArray<int32> Blocked;
		for (int32 Index = Palms->GetInstanceCount() - 1; Index >= 0; --Index)
		{
			FTransform Transform;
			if (!Palms->GetInstanceTransform(Index, Transform)) continue;
			const FVector Base = Transform.GetLocation();
			const FVector2d SiteM = OffsetM + FVector2d(Base.X, Base.Y) * 0.01;
			const double BaseM = Base.Z * 0.01;
			const OsdsTileDetail::FPalmDimensions Space = OsdsTileDetail::PalmDimensions(Variant, Transform.GetScale3D().Z);
			if (Neighbour.IntersectsBuilding(SiteM, Space.RadiusM, BaseM, BaseM + Space.HeightM)) Blocked.Add(Index);
		}
		if (!Blocked.IsEmpty()) Palms->RemoveInstances(Blocked, true);
	}
}

bool AOsdsWorldTile::HasVisibleTerrain() const
{
	if (!Build.IsValid() || IsHidden()) return false;
	if (RenderMesh) return RenderMesh->IsRegistered() && RenderMesh->IsVisible();
	if (!Mesh || !Mesh->IsRegistered() || !Mesh->IsVisible()) return false;
	const FProcMeshSection* Terrain = Mesh->GetProcMeshSection(static_cast<int32>(EOsdsTileLayer::Terrain));
	return Terrain && Terrain->bSectionVisible && !Terrain->ProcIndexBuffer.IsEmpty();
}

bool AOsdsWorldTile::IsCollisionReady() const
{
	if (!bCollisionAsked)
	{
		return false; // collision sections still to come; props, signs and the like may follow later
	}
	if (bCollisionReady || !Build.IsValid() || !Mesh)
	{
		return bCollisionReady;
	}
	OSDS_HITCH_SCOPE("tile collision asked after");
	const double Half = Build->TileSizeM * 50.0;
	const FVector Centre = GetActorLocation() + FVector(Half, Half, 0.0);
	FHitResult Hit;
	const FCollisionQueryParams Params(SCENE_QUERY_STAT(OsdsTileCollisionReady), true);
	// +-10 km covers every US elevation; a hit means the cooked triangles are in the scene.
	bCollisionReady = Mesh->LineTraceComponent(Hit, Centre + FVector(0.0, 0.0, 1.0e6), Centre - FVector(0.0, 0.0, 1.0e6), Params);
	return bCollisionReady;
}

void AOsdsWorldTile::QueueParkedCars(TArray<FOsdsParkedCar>&& Stalls)
{
	ParkedWaiting = MoveTemp(Stalls);
	ParkedHeld.Reset();
	HeldNext = 0;
	VaryParkedRow(ParkedWaiting);
}

bool AOsdsWorldTile::NextParkedCar(FOsdsParkedCar& Out)
{
	using EState = OsdsCarTextures::EState;
	if (!OsdsCarTextures::IsOn())
	{
		TArray<FOsdsParkedCar>& From = ParkedWaiting.IsEmpty() ? ParkedHeld : ParkedWaiting;
		if (From.IsEmpty()) return false;
		Out = From.Pop(EAllowShrinking::No);
		return true;
	}
	// A car that cannot be shown: from now on a stand-in parks in its stalls. False: there is no stand-in either.
	auto StandIn = [](const FString& Model)
	{
		if (Model == StandInCar) return false;
		UnfitCars.Add(Model);
		return true;
	};
	// New stalls: at most eight looks a call, neighbours are different models (VaryParkedRow).
	for (int32 Look = 0; Look < 8 && !ParkedWaiting.IsEmpty(); ++Look)
	{
		Out = ParkedWaiting.Pop(EAllowShrinking::No);
		const FString Model = OsdsParkedCars::CarFor(Out.Pick);
		const EState State = OsdsCarTextures::WantCar(Model);
		if (State == EState::Ready) return true;
		if (State == EState::Waiting) ParkedHeld.Add(Out);
		else if (StandIn(Model)) ParkedWaiting.Add(Out);
	}
	if (ParkedHeld.IsEmpty()) return false;
	// Behind the loading screen there is no pawn yet, and nobody sees a car appear.
	const APlayerController* Player = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	const bool bWatched = Player && Player->GetPawn();
	FVector CameraCm = FVector::ZeroVector;
	FRotator CameraTurn = FRotator::ZeroRotator;
	if (bWatched) Player->GetPlayerViewPoint(CameraCm, CameraTurn);
	const FVector CameraForward = CameraTurn.Vector();
	for (int32 Look = FMath::Min(8, ParkedHeld.Num()); Look > 0 && !ParkedHeld.IsEmpty(); --Look)
	{
		if (HeldNext >= ParkedHeld.Num()) HeldNext = 0;
		Out = ParkedHeld[HeldNext];
		if (bWatched && OsdsParkedCars::WouldPopIn(GetActorTransform().TransformPosition(Out.LocationCm), CameraCm, CameraForward))
		{
			++HeldNext;
			continue;
		}
		const FString Model = OsdsParkedCars::CarFor(Out.Pick);
		const EState State = OsdsCarTextures::WantCar(Model);
		if (State == EState::Waiting || (State == EState::Failed && StandIn(Model)))
		{
			++HeldNext;
			continue;
		}
		ParkedHeld.RemoveAtSwap(HeldNext, EAllowShrinking::No);
		if (State == EState::Ready) return true;
	}
	return false;
}

int32 AOsdsWorldTile::PlaceParkedCars(int32 Budget)
{
	int32 Placed = 0;
	UWorld* World = GetWorld();
	while (Placed < Budget && World)
	{
		const bool bSteps = OsdsCarTextures::IsOn();
		FOsdsParkedCar Stall;
		if (!NextParkedCar(Stall)) break;
		FString CarId = OsdsParkedCars::CarFor(Stall.Pick);
		FString Error;
		TSharedPtr<FOsdsBuiltCar> Built = OsdsCarAssets::Get(CarId, Error);
		if (!Built.IsValid())
		{
			UE_LOG(LogTemp, Warning, TEXT("OSDS parked car %s: %s"), *CarId, *Error);
			UnfitCars.Add(CarId);
			CarId = StandInCar;
			Built = OsdsCarAssets::Get(CarId, Error);
		}
		if (!Built.IsValid() || !Built->Body.Mesh.IsValid())
		{
			continue;
		}
		// The car's frame has its origin between the axles at the body's height; the tyres
		// touch the ground a tyre radius under the hubs.
		const double GroundInFrameCm = Built->HubsCm[0].Z - Built->TyreRadiusCm;
		const FVector Location = GetActorTransform().TransformPosition(Stall.LocationCm - FVector(0.0, 0.0, GroundInFrameCm));
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Params.ObjectFlags |= RF_Transient;
		AOsdsCarPresentationActor* Car = World->SpawnActor<AOsdsCarPresentationActor>(Location, FRotator(0.0, Stall.YawDeg, 0.0), Params);
		if (!Car)
		{
			continue;
		}
		// Parked cars never change: cars of one model and colour share their materials, so they batch.
		Car->Presentation->UseSharedMaterials(ParkedColourFor(Stall.Colour));
		if (bSteps) Car->Presentation->UseTrafficPictures();
		if (!Car->Presentation->InitializeForCar(CarId))
		{
			Car->Destroy();
			continue;
		}
		Car->Presentation->SetParked();
		// Solid: a box round the body.
		const FBox Body = Built->Body.Mesh->GetBoundingBox().TransformBy(Built->Body.PartToVehicle);
		UBoxComponent* Box = NewObject<UBoxComponent>(Car, TEXT("Collision"));
		Box->SetupAttachment(Car->Presentation);
		Box->SetRelativeLocation(Body.GetCenter());
		Box->SetBoxExtent(Body.GetExtent());
		Box->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
		Box->SetMobility(EComponentMobility::Movable);
		Box->RegisterComponent();
		Car->AddInstanceComponent(Box);
		Car->AttachToActor(this, FAttachmentTransformRules::KeepWorldTransform);
		ParkedCars.Add(Car);
		++Placed;
		if (ParkedWaiting.IsEmpty() && ParkedHeld.IsEmpty())
		{
			UE_LOG(LogTemp, Display, TEXT("OSDS tile %d_%d: %d parked cars"), TileId.X, TileId.Y, ParkedCars.Num());
		}
	}
	return Placed;
}

void AOsdsWorldTile::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	for (AActor* Car : ParkedCars)
	{
		if (Car) Car->Destroy();
	}
	ParkedCars.Reset();
	ParkedWaiting.Reset();
	ParkedHeld.Reset();
	Super::EndPlay(EndPlayReason);
}

UMaterialInstanceDynamic* AOsdsWorldTile::GetRealWater() const
{
	return WaterMesh ? Cast<UMaterialInstanceDynamic>(WaterMesh->GetMaterial(0)) : nullptr;
}

double AOsdsWorldTile::WaterDepthM(const FVector& GroundCm) const
{
	TSharedPtr<const FSurfaceMap, ESPMode::ThreadSafe> Map;
	{
		FScopeLock Lock(&SurfaceLock);
		Map = SurfaceMap;
	}
	if (!Map.IsValid() || Map->WaterLevels.IsEmpty() || Map->TileSizeM <= 0.0) return 0.0;
	const FVector Local = (GroundCm - GetActorLocation()) / 100.0;
	const int32 I = FMath::FloorToInt32(Local.X / Map->TileSizeM * Map->WaterCells), J = FMath::FloorToInt32(Local.Y / Map->TileSizeM * Map->WaterCells);
	if (I < 0 || J < 0 || I >= Map->WaterCells || J >= Map->WaterCells) return 0.0;
	return FMath::Max(0.0, static_cast<double>(Map->WaterLevels[J * Map->WaterCells + I]) - Local.Z);
}

double AOsdsWorldTile::PuddleDepthM(int32 FaceIndex, const FVector& GroundCm, const FVector& Normal, double Wetness) const
{
	if (Wetness <= 0.4) return 0.0; // no water stands yet (OsdsPuddles::DepthM)
	TSharedPtr<const FSurfaceMap, ESPMode::ThreadSafe> Map;
	{
		FScopeLock Lock(&SurfaceLock);
		Map = SurfaceMap;
	}
	if (!Map.IsValid()) return 0.0;
	const int32 Face = FaceIndex - Map->AsphaltFirstFace;
	if (Map->AsphaltFirstFace < 0 || !Map->GravelAsphalt.IsValidIndex(Face) || Map->GravelAsphalt[Face]) return 0.0; // the shader draws them on the asphalt layer only
	const FVector Local = (GroundCm - GetActorLocation()) / 100.0;
	double Rut = 0.0;
	const uint8 Type = Map->AsphaltType.IsValidIndex(Face) ? Map->AsphaltType[Face] : 0;
	if (Type != static_cast<uint8>(EOsdsSurfaceType::TrackAsphalt) && Type != static_cast<uint8>(EOsdsSurfaceType::TrackConcrete) && Map->RoadFaces.IsValidIndex(3 * Face + 2))
	{
		const FVector4f& A = Map->RoadAcross[Map->RoadFaces[3 * Face]];
		const FVector4f& B = Map->RoadAcross[Map->RoadFaces[3 * Face + 1]];
		const FVector4f& C = Map->RoadAcross[Map->RoadFaces[3 * Face + 2]];
		const double Ex = B.X - A.X, Ey = B.Y - A.Y, Fx = C.X - A.X, Fy = C.Y - A.Y, Px = Local.X - A.X, Py = Local.Y - A.Y;
		const double Det = Ex * Fy - Ey * Fx;
		if (FMath::Abs(Det) > 1.0e-8)
		{
			const double U = (Px * Fy - Py * Fx) / Det, V = (Ex * Py - Ey * Px) / Det;
			Rut = OsdsPuddles::Rut(A.Z + U * (B.Z - A.Z) + V * (C.Z - A.Z), A.W + U * (B.W - A.W) + V * (C.W - A.W));
		}
	}
	return OsdsPuddles::DepthM(FVector2d(Local.X, Local.Y) + Map->AnchorM, Rut, Wetness, FVector2d(Normal.X, Normal.Y).Size());
}

double AOsdsWorldTile::BrushDipM(const FVector& GroundCm) const
{
	TSharedPtr<const FSurfaceMap, ESPMode::ThreadSafe> Map;
	{
		FScopeLock Lock(&SurfaceLock);
		Map = SurfaceMap;
	}
	if (!Map.IsValid() || Map->Bumps.IsEmpty()) return 0.0;
	const FVector Local = (GroundCm - GetActorLocation()) / 100.0;
	return OsdsBrush::DipM(Map->Bumps, FVector2d(Local.X, Local.Y));
}

void AOsdsWorldTile::ApplyBrushSwitches()
{
	const uint32 On = OsdsBrush::Families();
	for (int32 i = 0; i < BrushComponents.Num(); ++i)
	{
		UPrimitiveComponent* C = BrushComponents[i];
		if (!C) continue;
		// A piece holds marks of every family: the material's FamilyMask hides those switched off.
		const bool bOn = BrushFamilies.IsValidIndex(i) && BrushFamilies[i] != 0xFF ? ((On >> BrushFamilies[i]) & 1u) != 0 : On != 0;
		C->SetVisibility(bOn && bBrushShown);
	}
	for (UMaterialInstanceDynamic* MID : Materials)
	{
		if (MID) SetLookSwitches(MID, bBrushPainted);
	}
}

EOsdsTileLayer AOsdsWorldTile::LayerAtFace(int32 FaceIndex) const
{
	TSharedPtr<const FSurfaceMap, ESPMode::ThreadSafe> Map;
	{
		FScopeLock Lock(&SurfaceLock);
		Map = SurfaceMap;
	}
	if (!Map.IsValid() || FaceIndex < 0)
	{
		return EOsdsTileLayer::Count;
	}
	for (int32 S = Map->FirstFace.Num() - 1; S >= 0; --S)
	{
		if (FaceIndex >= Map->FirstFace[S])
		{
			return static_cast<EOsdsTileLayer>(Map->Layer[S]);
		}
	}
	return EOsdsTileLayer::Count;
}
