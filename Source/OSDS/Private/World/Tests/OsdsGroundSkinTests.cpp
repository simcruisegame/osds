// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"
#include "World/OsdsGroundSkin.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsGroundSkinTest, "OSDS.World.GroundSkin",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter)
bool FOsdsGroundSkinTest::RunTest(const FString&)
{
	// A block of two greys comes back as it went in, within the 5-6-5 steps.
	FColor In[16], Out[16];
	uint8 Bytes[8];
	for (int32 i = 0; i < 16; ++i) In[i] = i % 4 < 2 ? FColor(60, 64, 58) : FColor(190, 186, 170);
	OsdsGroundSkin::PackBlock(In, Bytes);
	OsdsGroundSkin::UnpackBlock(Bytes, Out);
	int32 Worst = 0;
	for (int32 i = 0; i < 16; ++i) Worst = FMath::Max(Worst, FMath::Max3(FMath::Abs(In[i].R - Out[i].R), FMath::Abs(In[i].G - Out[i].G), FMath::Abs(In[i].B - Out[i].B)));
	TestTrue(FString::Printf(TEXT("a block keeps its colours (worst step %d)"), Worst), Worst <= 12);

	// The skin takes the base's colour and keeps its own detail.
	constexpr int32 S = 256, B = 64;
	TArray<FColor> Skin, Base;
	for (int32 y = 0; y < S; ++y) for (int32 x = 0; x < S; ++x) { const uint8 V = (x + y) % 2 ? 140 : 100; Skin.Add(FColor(V, V, V, 255)); }
	Base.Init(FColor(96, 130, 70, 255), B * B);
	OsdsGroundSkin::MatchColours(Skin, S, Base, B);
	double R = 0.0, G = 0.0;
	for (const FColor& C : Skin) { R += C.R; G += C.G; }
	TestTrue(TEXT("the mean is the base's"), FMath::Abs(R / Skin.Num() - 96.0) < 3.0 && FMath::Abs(G / Skin.Num() - 130.0) < 3.0);
	TestTrue(TEXT("the detail stays"), FMath::Abs(Skin[0].G - Skin[1].G) > 30);

	TArray<FColor> Black;
	Black.Init(FColor(0, 0, 0, 255), 10000);
	TestFalse(TEXT("an empty frame is no photograph"), OsdsGroundSkin::IsPhotograph(Black));
	TestTrue(TEXT("a field is"), OsdsGroundSkin::IsPhotograph(Skin));

	TArray<TArray<FColor>> Mips = { Base, TArray<FColor>(Base.GetData(), 32 * 32) };
	OsdsGroundSkin::Pack(Mips, B, B);
	TestEqual(TEXT("packed to an eighth"), Mips[0].Num(), B * B / 8);

	// Parked: the car's tile first, then its neighbours. Driving east: the road ahead is asked for too.
	const TArray<FIntPoint> Parked = OsdsGroundSkin::Around(FVector2d(10.5, 20.5), FVector2d(10.5, 20.5));
	TestEqual(TEXT("parked, the ring"), Parked.Num(), 9);
	TestEqual(TEXT("the car's tile first"), Parked[0], FIntPoint(10, 20));
	const TArray<FIntPoint> East = OsdsGroundSkin::Around(FVector2d(10.5, 20.5), FVector2d(12.5, 20.5));
	TestTrue(TEXT("four tiles ahead are asked for"), East.Contains(FIntPoint(14, 20)));
	TestTrue(TEXT("ahead before behind"), East.IndexOfByKey(FIntPoint(11, 20)) < East.IndexOfByKey(FIntPoint(9, 20)));
	return true;
}

#endif
