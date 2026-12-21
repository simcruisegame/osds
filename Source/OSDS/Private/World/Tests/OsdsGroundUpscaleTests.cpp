// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"
#include "World/OsdsGroundLots.h"
#include "World/OsdsGroundSkin.h"
#include "World/OsdsGroundUpscale.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	/** A stand-in for the network: each input pixel becomes 4 x 4 of itself, plus Offset (0 to 1) times the window's number. */
	OsdsGroundUpscale::FNetwork Nearest(int32 W, float Offset = 0.f, float RedShift = 0.f)
	{
		return [W, Offset, RedShift, Count = 0](const TArray<float>& In, TArray<float>& Out) mutable
		{
			constexpr int32 Scale = OsdsGroundUpscale::Scale;
			const int32 Ow = W * Scale, Plane = W * W, OutPlane = Ow * Ow;
			const float Add = Offset * Count++;
			for (int32 c = 0; c < 3; ++c) for (int32 y = 0; y < Ow; ++y) for (int32 x = 0; x < Ow; ++x)
				Out[c * OutPlane + y * Ow + x] = In[c * Plane + (y / Scale) * W + x / Scale] + Add + (c == 0 ? RedShift : 0.f);
			return true;
		};
	}

	/** A soft photograph: a gradient with a little texture. */
	TArray<FColor> Field()
	{
		constexpr int32 Source = OsdsGroundUpscale::Source;
		TArray<FColor> P;
		P.SetNumUninitialized(Source * Source);
		for (int32 y = 0; y < Source; ++y) for (int32 x = 0; x < Source; ++x)
		{
			const uint8 T = static_cast<uint8>(((x * 7 + y * 13) % 11) * 2);
			P[y * Source + x] = FColor(static_cast<uint8>(60 + x / 8 + T), static_cast<uint8>(80 + y / 8 + T), static_cast<uint8>(70 + T), 255);
		}
		return P;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsGroundUpscaleTest, "OSDS.World.GroundUpscale",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter)
bool FOsdsGroundUpscaleTest::RunTest(const FString&)
{
	using namespace OsdsGroundUpscale;
	// The clock: no tile starts that would end past the limit.
	TestTrue(TEXT("a tile that ends in time starts"), Fits(27.0, 2.0, 30.0));
	TestFalse(TEXT("one that would end late does not"), Fits(28.5, 2.0, 30.0));
	TestFalse(TEXT("a limit of 0 starts none"), Fits(0.0, 1.0, 0.0));

	// The order: the car's own tile, then ahead before behind.
	const TArray<FIntPoint> Tiles = { FIntPoint(9, 10), FIntPoint(11, 10), FIntPoint(10, 10), FIntPoint(10, 13) };
	const FVector2d Focus(10.5, 10.5), Ahead(12.5, 10.5);
	TestEqual(TEXT("its own tile first"), PickNext(Tiles, Focus, Ahead), 2);
	TArray<FIntPoint> Rest = Tiles;
	Rest.RemoveAt(2);
	TestTrue(TEXT("then the one ahead"), Rest[PickNext(Rest, Focus, Ahead)] == FIntPoint(11, 10));
	TestEqual(TEXT("nothing to pick"), PickNext(TArray<FIntPoint>(), Focus, Ahead), INDEX_NONE);

	// The kept picture's name: one per tile, version, lots switch and source file.
	const FString Key = CacheName(FIntPoint(17745, 24794), 1, true, 123456, 789);
	TestEqual(TEXT("the same again"), CacheName(FIntPoint(17745, 24794), 1, true, 123456, 789), Key);
	TestNotEqual(TEXT("a new version"), CacheName(FIntPoint(17745, 24794), 2, true, 123456, 789), Key);
	TestNotEqual(TEXT("a new photograph"), CacheName(FIntPoint(17745, 24794), 1, true, 123457, 789), Key);
	TestNotEqual(TEXT("lots off"), CacheName(FIntPoint(17745, 24794), 1, false, 123456, 789), Key);
	TestNotEqual(TEXT("another tile"), CacheName(FIntPoint(17746, 24794), 1, true, 123456, 789), Key);

	// The windows meet without a seam: each window drawn 8 levels lighter than the one before fades into it.
	constexpr int32 W = 288, Pad = 16;
	const TArray<FColor> In = Field();
	TArray<TArray<float>> Windows;
	TestTrue(TEXT("the windows run"), RunWindows(In, W, Pad, Nearest(W, 8.f / 255.f), Windows));
	TestEqual(TEXT("16 windows"), Windows.Num(), 16);
	TArray<FColor> Out;
	JoinWindows(Windows, W, Pad, Out);
	int32 Step = 0;
	const int32 Border = (W - 2 * Pad) * Scale; // the first border, across x
	TArray<TArray<float>> Plain;
	RunWindows(In, W, Pad, Nearest(W), Plain);
	TArray<FColor> Flat;
	JoinWindows(Plain, W, Pad, Flat);
	for (int32 y = 0; y < 200; ++y) for (int32 x = Border - 40; x < Border + 40; ++x)
	{
		const int32 D0 = Out[y * Size + x].G - Flat[y * Size + x].G, D1 = Out[y * Size + x + 1].G - Flat[y * Size + x + 1].G;
		Step = FMath::Max(Step, FMath::Abs(D1 - D0));
	}
	TestTrue(FString::Printf(TEXT("no seam: the 8-level difference fades in steps of at most 1 (%d)"), Step), Step <= 1);
	int32 Worst = 0;
	for (int32 y = 0; y < Size; y += 37) for (int32 x = 0; x < Size; x += 41)
		Worst = FMath::Max(Worst, FMath::Abs(Flat[y * Size + x].G - In[(y / Scale) * Source + x / Scale].G));
	TestTrue(FString::Printf(TEXT("the windows land where they belong (%d)"), Worst), Worst <= 1);

	// The self-check takes a faithful picture and refuses one whose colour drifted.
	const FCheck Good = Check(Flat, In);
	TestTrue(FString::Printf(TEXT("a faithful picture is kept (%.2f)"), Good.Mean), Good.bOk && Good.Mean < 1.0);
	TArray<TArray<float>> Red;
	RunWindows(In, W, Pad, Nearest(W, 0.f, 40.f / 255.f), Red);
	TArray<FColor> Drifted;
	JoinWindows(Red, W, Pad, Drifted);
	const FCheck Bad = Check(Drifted, In);
	TestFalse(FString::Printf(TEXT("a drifted one is not (%.1f)"), Bad.Mean), Bad.bOk);

	// The colour is kept: whatever the network did, every 4 x 4 block averages back to the photograph.
	TArray<FColor> Held = Drifted;
	for (int32 i = 0; i < Held.Num(); i += 3) Held[i].G = static_cast<uint8>(FMath::Min(255, Held[i].G + 30)); // and some invented detail
	HoldTo(Held, In, Source);
	int32 Off = 0;
	for (int32 by = 0; by < Source; by += 17) for (int32 bx = 0; bx < Source; bx += 13)
	{
		int32 R = 0, G = 0;
		for (int32 y = 0; y < Scale; ++y) for (int32 x = 0; x < Scale; ++x) { R += Held[(by * Scale + y) * Size + bx * Scale + x].R; G += Held[(by * Scale + y) * Size + bx * Scale + x].G; }
		Off = FMath::Max(Off, FMath::Max(FMath::Abs((R + 8) / 16 - In[by * Source + bx].R), FMath::Abs((G + 8) / 16 - In[by * Source + bx].G)));
	}
	TestTrue(FString::Printf(TEXT("the photograph's colours come back (%d)"), Off), Off <= 1);

	// The mips go to BC1: a whole chain, an eighth of the memory.
	TArray<TArray<FColor>> Mips;
	MakeMips(MoveTemp(Held), Size, Mips);
	TestEqual(TEXT("13 levels"), Mips.Num(), 13);
	TestEqual(TEXT("packed"), static_cast<int64>(Mips[0].Num()), OsdsGroundSkin::PackedColours(Size, Size));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsGroundLotsTest, "OSDS.World.GroundLots",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter)
bool FOsdsGroundLotsTest::RunTest(const FString&)
{
	using namespace OsdsGroundLots;
	constexpr int32 N = OsdsGroundLots::Size;
	// A lawn; a road across it; a store with a grey lot in front holding a row of dark and white cars; a grey lawn-free
	// spot far from any building (a dry field: not a lot).
	TArray<FColor> Photo;
	Photo.Init(FColor(62, 112, 48, 255), N * N);
	FPlace Place;
	Place.PxM = 0.45;
	Place.Roof.Init(0, N * N); Place.Near.Init(0, N * N); Place.Road.Init(0, N * N); Place.Mapped.Init(0, N * N);
	auto Box = [&](int32 X0, int32 Y0, int32 X1, int32 Y1, TFunctionRef<void(int32)> Do) { for (int32 y = Y0; y < Y1; ++y) for (int32 x = X0; x < X1; ++x) Do(y * N + x); };
	auto Grain = [](int32 i) { return static_cast<uint8>((i * 2654435761u >> 28) & 3); };
	Box(0, 500, N, 520, [&](int32 i) { Photo[i] = FColor(120 + Grain(i), 121 + Grain(i), 118 + Grain(i), 255); Place.Road[i] = 1; });
	Box(200, 200, 400, 300, [&](int32 i) { Photo[i] = FColor(200, 200, 205, 255); Place.Roof[i] = 1; });
	Box(150, 300, 450, 480, [&](int32 i) { Photo[i] = FColor(118 + Grain(i), 119 + Grain(i), 116 + Grain(i), 255); });
	Box(100, 150, 500, 500, [&](int32 i) { Place.Near[i] = 1; });
	for (int32 c = 0; c < 8; ++c) Box(180 + c * 30, 360, 184 + c * 30, 370, [&](int32 i) { Photo[i] = c % 2 ? FColor(30, 30, 34, 255) : FColor(235, 235, 235, 255); });
	Box(700, 100, 800, 200, [&](int32 i) { Photo[i] = FColor(118, 119, 116, 255); }); // grey, but no building near
	TArray<uint8> Lot;
	const double Share = Find(Photo, N, Place, Lot);
	TestTrue(FString::Printf(TEXT("the lot is found (%.3f of the tile)"), Share), Lot[400 * N + 300] == 1 && Share > 0.03);
	TestTrue(TEXT("with the cars on it"), Lot[365 * N + 182] == 1 && Lot[365 * N + 212] == 1);
	TestTrue(TEXT("the lawn is no lot"), Lot[100 * N + 900] == 0 && Lot[320 * N + 120] == 0);
	TestTrue(TEXT("the roof is no lot"), Lot[250 * N + 300] == 0);
	TestTrue(TEXT("a grey field far from buildings is no lot"), Lot[150 * N + 750] == 0);

	// The cars go, the lot around them stays.
	TArray<FColor> Faded = Photo;
	const int32 Cars = FadeCars(Faded, N, Lot, Place.PxM);
	TestTrue(FString::Printf(TEXT("the cars are faded (%d groups)"), Cars), Cars >= 4);
	TestTrue(FString::Printf(TEXT("a dark car is pavement now (%d)"), Faded[365 * N + 212].G), FMath::Abs(Faded[365 * N + 212].G - 119) < 20);
	TestTrue(FString::Printf(TEXT("a white one too (%d)"), Faded[365 * N + 182].G), FMath::Abs(Faded[365 * N + 182].G - 119) < 20);
	TestEqual(TEXT("the lot's open pavement is untouched"), Faded[440 * N + 300].G, Photo[440 * N + 300].G);
	TestEqual(TEXT("the lawn is untouched"), Faded[100 * N + 900].G, Photo[100 * N + 900].G);

	// Into the ground mask: a mapped lawn and a sidewalk stay; mapped parking wins over a lawn.
	TArray<FColor> Mask;
	Mask.Init(FColor(0, 0, 0, 0), N * N);
	Mask[400 * N + 160] = FColor(255, 0, 0, 0);
	Mask[400 * N + 170] = FColor(0, 0, 255, 0);
	Mask[400 * N + 180] = FColor(255, 0, 0, 0);
	Place.Mapped[400 * N + 180] = 1;
	Paint(Lot, Place, Mask);
	TestEqual(TEXT("a lot is G and B"), Mask[400 * N + 300], FColor(0, 255, 255, 0));
	TestEqual(TEXT("a mapped lawn stays"), Mask[400 * N + 160], FColor(255, 0, 0, 0));
	TestEqual(TEXT("a sidewalk stays"), Mask[400 * N + 170], FColor(0, 0, 255, 0));
	TestEqual(TEXT("mapped parking wins"), Mask[400 * N + 180], FColor(0, 255, 255, 0));
	TArray<uint8> Back;
	FromMask(Mask, Back);
	TestTrue(TEXT("and comes back out"), Back[400 * N + 300] == 1 && Back[400 * N + 160] == 0 && Back[400 * N + 170] == 0);

	// Without a photograph (offline, no flight): the mapped lots alone.
	TArray<uint8> Bare;
	Find(TArray<FColor>(), 0, Place, Bare);
	TestTrue(TEXT("offline: only what the map says"), Bare[400 * N + 180] == 1 && Bare[400 * N + 300] == 0);

	// Bay lines only inside the mapped lot, and only on a sharp picture.
	constexpr int32 S = 4096;
	TArray<FColor> Sharp;
	Sharp.Init(FColor(100, 100, 100, 255), S * S);
	TArray<uint8> All;
	All.Init(1, N * N);
	const TArray<TArray<FVector2d>> Rings = { { FVector2d(0.25, 0.25), FVector2d(0.30, 0.25), FVector2d(0.30, 0.30), FVector2d(0.25, 0.30) } };
	DrawBays(Sharp, S, 460.0, Rings, All);
	int32 Inside = 0, Outside = 0;
	for (int32 i = 0; i < S * S; i += 7) { const FIntPoint P(i % S, i / S); (P.X >= S / 4 - 2 && P.X <= S * 3 / 10 + 2 && P.Y >= S / 4 - 2 && P.Y <= S * 3 / 10 + 2 ? Inside : Outside) += Sharp[i].G != 100; }
	TestTrue(FString::Printf(TEXT("bays in the lot (%d), none outside (%d)"), Inside, Outside), Inside > 100 && Outside == 0);
	TArray<FColor> Soft;
	Soft.Init(FColor(100, 100, 100, 255), N * N);
	DrawBays(Soft, N, 460.0, Rings, All);
	TestFalse(TEXT("none on a 0.45 m picture"), Soft.ContainsByPredicate([](const FColor& C) { return C.G != 100; }));
	return true;
}

#endif
