// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"
#include "World/OsdsMaterialLayer.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsWorldResources.h"
#include "Misc/Paths.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsMaterialLayerTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsMaterialLayerTableTest, "OSDS.World.MaterialLayer.Table", OsdsMaterialLayerTest::Flags)
bool FOsdsMaterialLayerTableTest::RunTest(const FString& Parameters)
{
	using namespace OsdsMaterialLayer;
	const TArray<FRow>& T = Table();
	if (!TestEqual(TEXT("one entry per row"), T.Num(), static_cast<int32>(Count))) return false;
	// Every row reads its knowledge entry, and the row of an id is the id of a row.
	for (int32 R = 1; R < Count; ++R)
	{
		TestFalse(*FString::Printf(TEXT("row %d has an id"), R), T[R].Id.IsNone());
		TestEqual(TEXT("RowOf(IdOf(R))"), RowOf(IdOf(R)), R);
		TestTrue(TEXT("a roughness in 0-1"), T[R].Roughness >= 0.f && T[R].Roughness <= 1.f);
	}
	// The numbers are the knowledge file's, not the code's: brick is physicallybased's diffuse red-brown, glass F0 is 0.043,
	// galvanized steel is a metal whose base colour is its F0 colour.
	TestTrue(TEXT("brick is red"), T[BrickCommon].Albedo.R > 2.f * T[BrickCommon].Albedo.B);
	TestEqual(TEXT("glass F0"), T[GlassCurtain].F0, 0.043f, 0.001f);
	TestTrue(TEXT("galvanized steel is metal"), T[SteelGalvanized].bMetal);
	TestFalse(TEXT("brick is not"), T[BrickCommon].bMetal);
	TestTrue(TEXT("painted metal is smoother than stucco"), T[MetalPainted].Roughness < T[StuccoSmooth].Roughness);
	TestTrue(TEXT("vinyl is smoother than brick"), T[VinylSiding].Roughness < T[BrickCommon].Roughness);
	// Wet darkens the porous materials and leaves the glass.
	TestTrue(TEXT("wet brick is darker"), T[BrickCommon].WetAlbedoScale < 0.9f);
	TestEqual(TEXT("wet glass keeps its colour"), T[GlassCurtain].WetAlbedoScale, 1.f, 0.01f);
	// The texels fit the shader's decode: F0 x 10, roughness, metal in alpha; the atlas cell + 1 over 16.
	TArray<FColor> Texels;
	BuildTexels(Texels);
	TestEqual(TEXT("table texels"), Texels.Num(), TableRows * TableTexelsPerRow);
	TestEqual(TEXT("glass F0 x 10 in red"), Texels[GlassCurtain * 3 + 0].R / 255.f, 0.43f, 0.01f);
	TestEqual(TEXT("steel is metal in alpha"), static_cast<int32>(Texels[SteelGalvanized * 3 + 0].A), 255);
	TestEqual(TEXT("brick has no cell"), static_cast<int32>(Texels[BrickCommon * 3 + 2].R), 0);
	TestTrue(TEXT("stucco has the plaster cell"), Texels[StuccoSmooth * 3 + 2].R > 0);
	// Nothing but metal and glass may shine: the shader never takes a dry wall or roof below the floor the table carries.
	for (int32 R = 1; R < Count; ++R)
	{
		const bool bMayShine = T[R].bMetal || R == GlassCurtain;
		const float Floor = Texels[R * 3 + 0].A / 255.f / 0.4f;
		if (T[R].bMetal) continue;
		TestTrue(*FString::Printf(TEXT("%s is matte (floor %.2f)"), *T[R].Id.ToString(), Floor), bMayShine ? Floor < 0.01f : Floor >= (R == VinylSiding ? 0.64f : R <= StoneLimestone ? 0.84f : 0.77f));
		TestTrue(TEXT("a floor never reads as metal"), Texels[R * 3 + 0].A < 120);
	}
	// Every cell a row names is a set the atlas builds.
	for (int32 R = 1; R < Count; ++R)
	{
		if (T[R].Cell >= 0) TestFalse(TEXT("a cell has a set"), AtlasSetOfCell(T[R].Cell).IsEmpty());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsMaterialLayerCodeTest, "OSDS.World.MaterialLayer.Code", OsdsMaterialLayerTest::Flags)
bool FOsdsMaterialLayerCodeTest::RunTest(const FString& Parameters)
{
	using namespace OsdsMaterialLayer;
	// The code (coarse kind + 8 x row) rides in the integer of UV1.y with the building's seed in the fraction, in 4096 bins.
	for (int32 Coarse = 0; Coarse < 7; ++Coarse)
	{
		for (int32 Row = 0; Row < Count; ++Row)
		{
			for (float Seed : { 0.f, 0.0001f, 0.31f, 0.5f, 0.9999f })
			{
				const float Packed = OsdsWallMaterial::Pack(Code(Coarse, Row), Seed);
				const int32 Floor = FMath::FloorToInt(Packed);
				if (CoarseOf(Floor) != Coarse || RowOfCode(Floor) != Row)
				{
					AddError(FString::Printf(TEXT("coarse %d row %d seed %g came back as %d / %d"), Coarse, Row, Seed, CoarseOf(Floor), RowOfCode(Floor)));
					return false;
				}
				const float Bin = FMath::FloorToFloat(FMath::Frac(Packed) * 4096.f);
				if (FMath::Abs(Bin - FMath::FloorToFloat(Seed * 4096.f)) > 0.5f && Seed < 0.999f)
				{
					AddError(FString::Printf(TEXT("seed %g lost its bin at code %d: %g"), Seed, Floor, Bin));
					return false;
				}
			}
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsMaterialLayerResolveTest, "OSDS.World.MaterialLayer.Resolve", OsdsMaterialLayerTest::Flags)
bool FOsdsMaterialLayerResolveTest::RunTest(const FString& Parameters)
{
	using namespace OsdsMaterialLayer;
	// Data first: the mapped material names the entry, whatever the rules say.
	FChoice C;
	C.CoarseWall = 0; C.Band = 2; C.Hash = 12345;
	C.MaterialFact = TEXT("material:brick");  TestEqual(TEXT("mapped brick"), WallRow(C), static_cast<int32>(BrickCommon));
	C.MaterialFact = TEXT("material:vinyl_siding"); TestEqual(TEXT("mapped vinyl"), WallRow(C), static_cast<int32>(VinylSiding));
	C.MaterialFact = TEXT("material:wood"); TestEqual(TEXT("mapped wood"), WallRow(C), static_cast<int32>(WoodSidingPainted));
	C.MaterialFact = TEXT("material:glass"); // not a wall material: the rules decide
	TestEqual(TEXT("glass falls to the rules (render here)"), WallRow(C) >= StuccoSmooth && WallRow(C) <= StuccoSandFinish, true);
	C.MaterialFact = TEXT("material:concrete"); TestEqual(TEXT("mapped concrete"), WallRow(C), static_cast<int32>(ConcreteCast));
	C.MaterialFact = TEXT("material:steel"); TestEqual(TEXT("mapped steel"), WallRow(C), static_cast<int32>(MetalPainted));
	C.MaterialFact = TEXT("material:stone"); TestEqual(TEXT("mapped stone"), WallRow(C), static_cast<int32>(StoneLimestone));
	C.MaterialFact = NAME_None;
	// The rules: the coarse kind keeps its meaning, the finish follows the place.
	C.CoarseWall = 1; TestEqual(TEXT("brick wall"), WallRow(C), static_cast<int32>(BrickCommon));
	C.CoarseWall = 5; TestEqual(TEXT("cast concrete wall"), WallRow(C), static_cast<int32>(ConcreteCast));
	C.CoarseWall = 3; TestEqual(TEXT("block wall"), WallRow(C), static_cast<int32>(ConcretePainted));
	// Stucco in the desert and the tropics is mostly sand finish; in the North almost never.
	auto SandShare = [](int32 Band)
	{
		int32 N = 0;
		for (uint32 i = 0; i < 2000; ++i)
		{
			FChoice X; X.CoarseWall = 0; X.Band = Band; X.Hash = i * 2654435761u;
			N += WallRow(X) == StuccoSandFinish ? 1 : 0;
		}
		return N / 2000.0;
	};
	TestTrue(TEXT("desert stucco is mostly sand finish"), SandShare(2) > 0.4);
	TestTrue(TEXT("northern render is rarely sand finish"), SandShare(0) < 0.25);
	// Siding is vinyl or painted wood, both.
	int32 Vinyl = 0, Wood = 0;
	for (uint32 i = 0; i < 1000; ++i)
	{
		FChoice X; X.CoarseWall = 2; X.Band = 0; X.Hash = i * 2654435761u;
		const int32 R = WallRow(X);
		Vinyl += R == VinylSiding; Wood += R == WoodSidingPainted;
		if (R != VinylSiding && R != WoodSidingPainted) { AddError(TEXT("siding resolved to something else")); return false; }
	}
	TestTrue(TEXT("northern siding is mostly vinyl, some wood"), Vinyl > Wood && Wood > 100);
	// Roofs.
	FRoofChoice R;
	R.bPitched = true; TestEqual(TEXT("a pitched house roof is shingle"), RoofRow(R), static_cast<int32>(RoofAsphaltShingle));
	R.bPitched = false; TestEqual(TEXT("a flat roof is membrane"), RoofRow(R), static_cast<int32>(RoofMembrane));
	R.RoofMaterial = TEXT("roof_tiles"); TestEqual(TEXT("mapped tile"), RoofRow(R), static_cast<int32>(RoofTileClay));
	R.RoofMaterial = TEXT("metal"); TestEqual(TEXT("mapped metal"), RoofRow(R), static_cast<int32>(MetalPainted));
	return true;
}

// Not everything answers light the same (4.1): each ground scan carries its own shine map in the kit's blue channel.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsGroundShineTest, "OSDS.World.MaterialLayer.GroundShine", OsdsMaterialLayerTest::Flags)
bool FOsdsGroundShineTest::RunTest(const FString& Parameters)
{
	TArray<FColor> Pixels;
	int32 W = 0, H = 0;
	const FString Path = FPaths::Combine(OsdsTileData::RepositoryRoot(), TEXT("data/art/detail-kit/detail-normal.png"));
	if (!TestTrue(TEXT("the kit loads"), UOsdsWorldResources::DecodeImageFile(Path, Pixels, W, H)) || !TestEqual(TEXT("4 slices of 512 across"), W, 2048)) return false;
	struct FShine { double Mean = 0.0, Spread = 0.0; };
	auto Shine = [&](int32 Slice)
	{
		double Sum = 0.0, Sq = 0.0;
		for (int32 Y = 0; Y < 512; ++Y) for (int32 X = 0; X < 512; ++X)
		{
			const double R = FLinearColor(Pixels[((Slice / 4) * 512 + Y) * W + (Slice % 4) * 512 + X]).B;
			Sum += R; Sq += R * R;
		}
		const double N = 512.0 * 512.0, Mean = Sum / N;
		return FShine{ Mean, FMath::Sqrt(FMath::Max(Sq / N - Mean * Mean, 0.0)) };
	};
	const FShine Soil = Shine(4), Lawn = Shine(16), Pebbles = Shine(23), RedSoil = Shine(29), Asphalt = Shine(0);
	TestTrue(TEXT("dirt is dull"), Soil.Mean > 0.85 && RedSoil.Mean > 0.85);
	TestTrue(TEXT("a lawn's waxy blades are smoother than dirt"), Lawn.Mean < Soil.Mean - 0.15);
	TestTrue(TEXT("water-worn stones are smoother than dirt"), Pebbles.Mean < Soil.Mean - 0.2);
	TestTrue(TEXT("one patch of stones holds smooth and dull spots"), Pebbles.Spread > 0.05);
	TestTrue(TEXT("a slice without a scan says so"), Asphalt.Mean > 0.99);
	return true;
}

#endif
