// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "World/OsdsCellContext.h"
#include "World/OsdsGrass.h"
#include "World/OsdsGrassSeeds.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsScan.h"
#include "World/OsdsTileBuilder.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsGrassSeedTest, "OSDS.World.Grass.TileSeeds",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsGrassSeedTest::RunTest(const FString& Parameters)
{
	using namespace OsdsGrassSeeds;
	TArray<FColor> Map;
	Map.Init(FColor(uint8(OsdsGrass::EKind::Lawn), 255, 0), OsdsGrass::MapSize * OsdsGrass::MapSize);
	const FIntVector4 Key(18180, 27907, 1, 1);
	TestEqual(TEXT("full lawn retains all ranks"), Bake(Key, 16.0, Map), ~0u);
	const uint32 Partial = Bake(Key, 12.0, Map);
	TestTrue(TEXT("outer cell trimmed at the tile edge"), Partial != 0u && Partial != ~0u);
	for (uint32 I = 0; I < 32; ++I)
	{
		const FVector2d P = Position(FVector2d(8.0, 8.0), Seed(Key) + I * 0x9E3779B9u);
		TestEqual(TEXT("tile and near positions agree"), !!(Partial & (1u << I)), P.X < 12.0 && P.Y < 12.0);
	}
	Map.Init(FColor::Black, Map.Num());
	TestEqual(TEXT("no grass on bare ground"), Bake(Key, 16.0, Map), 0u);
	return true;
}

// No grass on a paved turnaround: a cul-de-sac is a pad, not a ribbon (the Owner, 2026-12-19: grass on the roads).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsGrassPadTest, "OSDS.World.Grass.TurnaroundsStayClear",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsGrassPadTest::RunTest(const FString& Parameters)
{
	using namespace OsdsGrass;
	TArray<FColor> Map;
	Map.Init(FColor(uint8(EKind::Lawn), 255, 0), MapSize * MapSize);
	constexpr double CellM = 1.0, MarginM = 3.0;
	FOsdsRoadPad Pad;
	Pad.Centre = FVector2d(100.0, 120.0);
	Pad.Radii.Init(12.0, 24);
	MarkRoadPads(Map, CellM, MarginM, { Pad });
	int32 Unguarded = 0, Grown = 0;
	for (int32 y = 0; y < MapSize; ++y) for (int32 x = 0; x < MapSize; ++x)
	{
		const FColor& M = Map[y * MapSize + x];
		const double D = FVector2d::Distance(FVector2d(x + 0.5, y + 0.5), Pad.Centre);
		if (D < 12.0 + MarginM - 0.5 && M.B == 0) ++Unguarded;
		if (D < 10.0 && M.G != 0) ++Grown;
	}
	TestEqual(TEXT("every cell on or beside the turnaround is checked blade by blade"), Unguarded, 0);
	TestEqual(TEXT("nothing grows well inside it"), Grown, 0);
	TestEqual(TEXT("the lawn further off keeps its cover"), static_cast<int32>(Map[120 * MapSize + 130].G), 255);
	TestEqual(TEXT("... and is not slowed by road checks"), static_cast<int32>(Map[120 * MapSize + 130].B), 0);
	return true;
}

// Which grass grows where (OsdsGrass::Classify): the rules the grass map is baked from.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsGrassClassifyTest, "OSDS.World.Grass.Classify",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsGrassClassifyTest::RunTest(const FString& Parameters)
{
	using namespace OsdsGrass;
	float Cover = 0.f;
	FCellIn Field; Field.Veg = 1.f;
	TestEqual(TEXT("a green field grows field grass"), static_cast<int32>(Classify(Field, Cover)), static_cast<int32>(EKind::Field));
	TestTrue(TEXT("... at full cover"), Cover > 0.9f);

	FCellIn Yard = Field; Yard.bBuiltUp = true;
	TestEqual(TEXT("a yard is mown lawn"), static_cast<int32>(Classify(Yard, Cover)), static_cast<int32>(EKind::Lawn));

	FCellIn Summer = Field; Summer.GrassDry = 0.8f;
	TestEqual(TEXT("a field in a dry season is cured"), static_cast<int32>(Classify(Summer, Cover)), static_cast<int32>(EKind::Cured));

	FCellIn Steppe = Field; Steppe.bArid = true; Steppe.Veg = 0.5f;
	TestEqual(TEXT("arid land grows bunchgrass"), static_cast<int32>(Classify(Steppe, Cover)), static_cast<int32>(EKind::Bunch));

	FCellIn Ridge = Field; Ridge.Slope = 0.8f;
	TestEqual(TEXT("a steep ridge grows bunchgrass"), static_cast<int32>(Classify(Ridge, Cover)), static_cast<int32>(EKind::Bunch));
	TestTrue(TEXT("... thinner"), Cover < 0.7f);

	FCellIn Cliff = Field; Cliff.Slope = 1.3f;
	TestEqual(TEXT("a cliff grows none"), static_cast<int32>(Classify(Cliff, Cover)), static_cast<int32>(EKind::None));

	FCellIn Road = Field; Road.Paved = 1.f;
	TestEqual(TEXT("a paved path grows none"), static_cast<int32>(Classify(Road, Cover)), static_cast<int32>(EKind::None));

	FCellIn Lake = Field; Lake.Water = 1.f;
	TestEqual(TEXT("water grows none"), static_cast<int32>(Classify(Lake, Cover)), static_cast<int32>(EKind::None));

	FCellIn Rock = Field; Rock.ScanClass = static_cast<uint8>(OsdsScan::EClass::Rock);
	TestEqual(TEXT("rock the scan saw grows none"), static_cast<int32>(Classify(Rock, Cover)), static_cast<int32>(EKind::None));

	FCellIn Tall = Yard; Tall.ScanClass = static_cast<uint8>(OsdsScan::EClass::GrassTall);
	TestEqual(TEXT("an unmown lot the scan saw is field grass"), static_cast<int32>(Classify(Tall, Cover)), static_cast<int32>(EKind::Field));

	// Ground with no mapped land cover: the photograph decides (the ground shader's herb rule).
	const FLinearColor Green(0.06f, 0.10f, 0.04f), Straw(0.22f, 0.18f, 0.11f), Grey(0.20f, 0.20f, 0.20f), Blue(0.05f, 0.08f, 0.15f);
	TestTrue(TEXT("unmapped green ground grows grass"), WildCover(&Green, 1.f, 0.9f) > 0.7f);
	TestTrue(TEXT("... in a suburb too"), WildCover(&Green, 1.f, 0.f) > 0.7f);
	TestTrue(TEXT("unmapped tan ground grows grass in the country"), WildCover(&Straw, 1.f, 0.9f) > 0.7f);
	TestEqual(TEXT("... but a tan lot in a town is bare"), WildCover(&Straw, 1.f, 0.f), 0.f);
	TestEqual(TEXT("grey ground grows none"), WildCover(&Grey, 1.f, 0.9f), 0.f);
	TestEqual(TEXT("blue ground grows none"), WildCover(&Blue, 1.f, 0.9f), 0.f);
	TestEqual(TEXT("mapped ground adds none"), WildCover(&Green, 0.f, 0.9f), 0.f);
	TestTrue(TEXT("without a photograph the climate decides"), WildCover(nullptr, 1.f, 0.9f) > 0.4f);

	TestTrue(TEXT("tall fescue is taller than lawn"), Spec(EKind::Field).HeightMaxM > 5.f * Spec(EKind::Lawn).HeightMaxM);

	for (int32 K = 1; K < static_cast<int32>(EKind::Count); ++K)
	{
		TestTrue(TEXT("all grass kinds start fading beyond one eighth mile"), Spec(static_cast<EKind>(K)).RadiusM * 0.9f >= 201.168f);
	}
	const float VergeHeight = Spec(EKind::Field).HeightMaxM * 1.4f * 0.35f;
	const float VergeRadius = CardClearanceM(1.25f * 0.6f, VergeHeight);
	TestTrue(TEXT("a mown card clears the pavement even at full spread in wind"),
		VergeRadius >= FVector2f(0.4f, 0.05f).Size() * 0.75f * 2.4f + 0.33f * VergeHeight);
	TestTrue(TEXT("shorter clumps can grow nearer the pavement"), CardClearanceM(0.5f, 0.1f) < VergeRadius);
	TestEqual(TEXT("green field grass"), CardCell(EKind::Field, 0.1f, 0.9f, 0.f), 0);
	TestEqual(TEXT("a field gone dry draws dry plants"), CardCell(EKind::Field, 0.8f, 0.9f, 0.3f), 5);
	TestEqual(TEXT("bunchgrass"), CardCell(EKind::Bunch, 0.5f, 0.9f, 0.99f), 11);
	TestEqual(TEXT("weeds in a green field"), CardCell(EKind::Field, 0.f, 0.05f, 0.5f), 14);
	TestTrue(TEXT("no weeds in cured grass"), CardCell(EKind::Cured, 0.9f, 0.f, 0.5f) < 12);

	// Patches: the mean keeps to the cover, and thin cover is dense spots with bare ground between, not an even sprinkle.
	for (const float C : { 0.15f, 0.5f, 0.9f })
	{
		double Sum = 0.0; int32 Clear = 0, Total = 0;
		for (int32 y = 0; y < 160; ++y) for (int32 x = 0; x < 160; ++x)
		{
			const float S = PatchShare(C, FVector2d(5.0e6 + x * 0.31, 9.0e6 + y * 0.31));
			Sum += S; ++Total;
			if (S < 0.1f || S > 0.9f) ++Clear;
		}
		TestTrue(*FString::Printf(TEXT("cover %.2f keeps its mean (%.2f)"), C, Sum / Total), FMath::Abs(Sum / Total - C) < 0.1);
		TestTrue(*FString::Printf(TEXT("cover %.2f is patches (%d of %d clear)"), C, Clear, Total), Clear > Total * 3 / 4);
	}
	TestEqual(TEXT("no cover, no grass"), PatchShare(0.f, FVector2d(3.0, 4.0)), 0.f);
	TestEqual(TEXT("full cover has no holes"), PatchShare(1.f, FVector2d(3.0, 4.0)), 1.f);

	// Blades take the ground's tone: on pale tan ground a dark green tuft gets lighter and warmer.
	const FLinearColor DarkGreen(0.050f, 0.095f, 0.028f), Toned = ToneToGround(DarkGreen, FLinearColor(0.22f, 0.18f, 0.11f));
	TestTrue(TEXT("toned grass is lighter on pale ground"), Toned.GetLuminance() > 1.3f * DarkGreen.GetLuminance());
	TestTrue(TEXT("... and warmer"), Toned.R / Toned.G > DarkGreen.R / DarkGreen.G);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsGrassTrackTest, "OSDS.World.Grass.TrackGroundsAreTurf",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsGrassTrackTest::RunTest(const FString& Parameters)
{
	// A straight down the middle of a 640 m tile of sand: Florida (Beck 14, Cfa) and California (9, Csb).
	const int32 S = OsdsGroundMask::Size;
	const double Side = 640.0;
	auto Grounds = [&](uint8 Koppen, bool bTrack, double OutM)
	{
		FOsdsTileBuild B;
		TSharedRef<FOsdsTileContext, ESPMode::ThreadSafe> Context = MakeShared<FOsdsTileContext, ESPMode::ThreadSafe>();
		Context->Koppen = Koppen;
		B.Context = Context;
		FOsdsRibbon& R = B.Roads.Ribbons.AddDefaulted_GetRef();
		R.bTrack = bTrack;
		for (int32 i = 0; i <= 64; ++i) R.St.AddDefaulted_GetRef().C = FVector2d(i * 10.0, Side / 2.0);
		B.Mask.Init(FColor(0, 200, 0, 0), S * S);
		OsdsGrass::TurfTrackGrounds(B, Side);
		return B.Mask[FMath::FloorToInt((0.5 + OutM / Side) * S) * S + S / 2];
	};
	TestTrue(TEXT("Florida's verge is turf"), Grounds(14, true, 40.0).R > 200 && Grounds(14, true, 40.0).G < 40);
	TestEqual(TEXT("far from the track nothing changes"), Grounds(14, true, 200.0), FColor(0, 200, 0, 0));
	TestEqual(TEXT("an ordinary road changes nothing"), Grounds(14, false, 40.0), FColor(0, 200, 0, 0));
	TestEqual(TEXT("California's dry hills stay dry"), Grounds(9, true, 40.0), FColor(0, 200, 0, 0));
	return true;
}

#endif
