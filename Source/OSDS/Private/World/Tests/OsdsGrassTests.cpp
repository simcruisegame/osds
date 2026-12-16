// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "World/OsdsGrass.h"
#include "World/OsdsScan.h"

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

#endif
