// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"
#include "World/OsdsGroundSkin.h"
#include "World/OsdsTileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/Paths.h"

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

	// The answers are faked: nothing is sent. The folder holds no pictures.
	OsdsGroundSkin::HoldRequests(true);
	const FString Dir = FPaths::Combine(FPaths::AutomationTransientDir(), TEXT("NoPhotos"));
	TSharedRef<FThreadSafeCounter> Got = MakeShared<FThreadSafeCounter>();
	auto Take = [Got](int32 Level) { Got->Set(Level); };
	auto Wait = [&Got](int32 Level) { for (int32 i = 0; i < 200 && Got->GetValue() != Level; ++i) FPlatformProcess::Sleep(0.01f); return Got->GetValue() == Level; };

	// The sharp picture lands after the build read the small one, before it asked to be told: it is still handed over.
	const FIntPoint Town(15854, 24500), Sea(15855, 24500);
	const auto Job = OsdsGroundSkin::Begin(Town, Dir);
	if (!TestTrue(TEXT("a job"), Job.IsValid())) return false;
	OsdsGroundSkin::Answered(Job, 1, true);
	OsdsGroundSkin::Answered(Job, 2, true);
	OsdsGroundSkin::Await(Job, 1, Take);
	TestTrue(TEXT("the sharp picture reaches the drawn tile"), Wait(2));

	// No photograph: three tries, then none until the wait is over, however often the tile is wanted.
	Got->Set(0);
	const auto Empty = OsdsGroundSkin::Begin(Sea, Dir);
	OsdsGroundSkin::Await(Empty, 0, Take);
	for (int32 i = 0; i < 3; ++i) OsdsGroundSkin::Answered(Empty, 1, false);
	TestTrue(TEXT("given up"), OsdsGroundSkin::IsDone(*Empty));
	OsdsGroundSkin::Want({ Town }, Dir);
	OsdsGroundSkin::Want({ Sea }, Dir);
	TestTrue(TEXT("the same job after leaving and coming back"), OsdsGroundSkin::Begin(Sea, Dir) == Empty);
	TestTrue(TEXT("not asked for again yet"), OsdsGroundSkin::IsDone(*Empty));
	OsdsGroundSkin::Await(Empty, 0, Take);
	OsdsGroundSkin::SkipSeconds(121.0);
	OsdsGroundSkin::Want({ Sea }, Dir);
	TestFalse(TEXT("asked for again after the wait"), OsdsGroundSkin::IsDone(*Empty));
	OsdsGroundSkin::Answered(Empty, 1, true);
	TestTrue(TEXT("a later success reaches the screen"), Wait(1));
	OsdsGroundSkin::Want({}, Dir);
	OsdsGroundSkin::HoldRequests(false);

	// A minute at 60 mph due east in Iowa (26.8 m/s over 459 m tiles), after the start's own tiles.
	FOsdsTileManager Manager;
	TSet<FIntPoint> Built, Asked;
	int32 AtStartBuilt = 0, AtStartAsked = 0;
	const double PerSecond = 26.8 / 459.0, AheadS = 8.0;
	for (int32 Second = 0; Second <= 60; ++Second)
	{
		const FVector2d At(10.5 + Second * PerSecond, 20.5), To(At.X + PerSecond * AheadS, At.Y);
		Manager.SetFocus(At, To);
		Manager.TakeEvictions();
		for (TArray<FOsdsTileJobTicket> Tickets = Manager.TakeRequests(Second); !Tickets.IsEmpty(); Tickets = Manager.TakeRequests(Second))
		{
			for (const FOsdsTileJobTicket& Ticket : Tickets) { Built.Add(Ticket.Tile); Manager.Complete(Ticket, true, Second); }
		}
		Asked.Append(OsdsGroundSkin::Around(At, To));
		if (Second == 0) { AtStartBuilt = Built.Num(); AtStartAsked = Asked.Num(); }
	}
	const int32 Before = Built.Num() - AtStartBuilt, Now = 2 * (Asked.Num() - AtStartAsked);
	AddInfo(FString::Printf(TEXT("60 mph minute: 4.0.0 %d requests (%d at the start), now %d (%d at the start)"), Before, AtStartBuilt, Now, 2 * AtStartAsked));
	UE_LOG(LogTemp, Display, TEXT("PHOTOREQUESTS before=%d start=%d now=%d start=%d"), Before, AtStartBuilt, Now, 2 * AtStartAsked);
	TestTrue(TEXT("no more than three times as many requests"), Now <= 3 * Before);
	return true;
}

#endif
