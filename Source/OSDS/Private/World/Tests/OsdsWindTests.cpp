// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"
#include "World/OsdsWind.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsWindTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
	const FVector2f Reach(14400.f, 24000.f);

	OsdsWind::FState Blowing(float SpeedMs)
	{
		OsdsWind::FState S;
		S.Step(FVector2f(0.6f, 0.8f), SpeedMs, 1.6f * SpeedMs, 0.0, 0.f);
		return S;
	}

	/** The farthest and the nearest a 20 m tree's top gets from its still place in two minutes (cm). */
	FVector2f Range(const OsdsWind::FState& S, float DistanceCm, int32 Mode, bool bShadow)
	{
		FVector2f R(1e9f, 0.f);
		for (double T = 100.0; T < 220.0; T += 0.05)
		{
			const float Cm = S.Top(FVector2d(1234.0, -987.0), 20.f, DistanceCm, Reach, T, Mode, bShadow).Size();
			R.X = FMath::Min(R.X, Cm);
			R.Y = FMath::Max(R.Y, Cm);
		}
		return R;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWindTest, "OSDS.World.Wind.Sums", OsdsWindTest::Flags)
bool FOsdsWindTest::RunTest(const FString&)
{
	using namespace OsdsWindTest;
	const TPair<float, int32> Forces[] = { { 0.f, 0 }, { 1.7f, 2 }, { 3.5f, 3 }, { 5.6f, 4 }, { 8.1f, 5 }, { 11.f, 6 }, { 14.f, 7 } };
	for (const TPair<float, int32>& F : Forces) TestEqual(FString::Printf(TEXT("%.1f m/s on the Beaufort scale"), F.Key), OsdsWind::Beaufort(F.Key), F.Value);

	// How much a 20 m tree moves.
	TestTrue(TEXT("calm air: under half a centimetre"), Range(Blowing(0.2f), 1000.f, 1, false).Y < 0.5f);
	const float Light = Range(Blowing(3.5f), 1000.f, 1, false).Y, Fresh = Range(Blowing(8.5f), 1000.f, 1, false).Y, Gale = Range(Blowing(15.f), 1000.f, 1, false).Y;
	TestTrue(FString::Printf(TEXT("force 3 hardly moves a trunk (%.1f cm)"), Light), Light > 1.f && Light < 8.f);
	TestTrue(FString::Printf(TEXT("force 5: it sways (%.1f cm)"), Fresh), Fresh > 12.f && Fresh < 40.f);
	TestTrue(FString::Printf(TEXT("force 7: the whole tree is in motion (%.1f cm)"), Gale), Gale > 1.7f * Fresh && Gale <= OsdsWind::MaxTopCm + 0.1f);
	TestTrue(TEXT("a hurricane stays inside the bounds"), Range(Blowing(30.f), 1000.f, 1, false).Y <= OsdsWind::MaxTopCm + 0.1f);
	// The scale's own speeds: at force 2 (1.6 m/s) leaves rustle and limbs are nearly still, at 3 (3.4) leaves still move the
	// most, at 4 (5.5) small branches move.
	TestTrue(TEXT("leaves rustle before limbs move"), OsdsWind::FlutterCm(1.6f) > 0.5f && OsdsWind::FlutterCm(1.6f) > 2.f * OsdsWind::LimbCm(1.6f));
	TestTrue(TEXT("force 3: leaves still move the most"), OsdsWind::FlutterCm(3.4f) > OsdsWind::LimbCm(3.4f));
	TestTrue(TEXT("force 4: small branches move"), OsdsWind::LimbCm(5.5f) > 2.f && OsdsWind::LimbCm(5.5f) > OsdsWind::FlutterCm(5.5f));
	TestTrue(TEXT("a tall tree sways more slowly"), OsdsWind::SwayHz(30.f) < 0.75f * OsdsWind::SwayHz(12.f));

	// Gusts are carried by the wind, and trees beside each other are out of step.
	const OsdsWind::FState S = Blowing(8.f);
	const FVector2d A(5000.0, 9000.0), B = A + FVector2d(400.0, 0.0);
	TestEqual(TEXT("a gust is 8 m on after a second"), S.Gust(A + S.Velocity, 51.0), S.Gust(A, 50.0), 1e-4f);
	float Swing = 0.f, Apart = 0.f;
	for (double T = 50.0; T < 80.0; T += 0.05)
	{
		Swing = FMath::Max(Swing, FMath::Abs(S.Gust(A, T) - S.Gust(A, 50.0)));
		Apart = FMath::Max(Apart, (S.Top(A, 20.f, 1000.f, Reach, T, 1, false) - S.Top(B, 20.f, 1000.f, Reach, T, 1, false)).Size());
	}
	TestTrue(TEXT("gusts come and go"), Swing > 0.3f);
	TestTrue(TEXT("two trees 4 m apart are out of step"), Apart > 3.f);

	// The weather changes after an hour's drive: nothing jumps. (A field at speed times time would be 1.8 km off.)
	OsdsWind::FState Turned = S;
	TestTrue(TEXT("the wind eases over"), Turned.Step(FVector2f(1.f, 0.f), 14.f, 22.f, 3600.0, 1.f) && Turned.SpeedMs < 9.f);
	TestEqual(TEXT("the same gust stands here"), Turned.Gust(A, 3600.0), S.Gust(A, 3600.0), 1e-3f);
	const FVector2f Jump = Turned.Top(A, 20.f, 1000.f, Reach, 3600.0, 1, false) - S.Top(A, 20.f, 1000.f, Reach, 3600.0, 1, false);
	TestTrue(FString::Printf(TEXT("and the tree is where it was (%.2f cm)"), Jump.Size()), Jump.Size() < 3.f);
	for (int32 i = 1; i < 400; ++i) Turned.Step(FVector2f(1.f, 0.f), 14.f, 22.f, 3600.0 + i, 1.f);
	TestEqual(TEXT("it gets there"), Turned.SpeedMs, 14.f, 0.01f);
	TestFalse(TEXT("then it is quiet: the materials are not sent the same again"), Turned.Step(FVector2f(1.f, 0.f), 14.f, 22.f, 4001.0, 1.f));

	// The floating origin.
	OsdsWind::FState Shifted = S;
	const FVector2d By(-165000.0, 110000.0);
	Shifted.Rebase(By);
	TestTrue(TEXT("a new origin moves no tree"), (Shifted.Top(A + By, 20.f, 1000.f, Reach, 60.0, 1, false) - S.Top(A, 20.f, 1000.f, Reach, 60.0, 1, false)).Size() < 0.05f);

	// The same after hours of driving, with the last digits of a float gone from its place (a rate taken straight from the
	// place threw every tree to another beat).
	int32 Thrown = 0;
	for (int32 i = 0; i < 200; ++i)
	{
		const FVector2d P(-90000.0 + 911.0 * i, 40000.0 - 577.0 * i);
		const FVector2f Off = Shifted.Top(P + By + FVector2d(0.03, -0.02), 20.f, 1000.f, Reach, 10800.0, 1, false) - S.Top(P, 20.f, 1000.f, Reach, 10800.0, 1, false);
		Thrown += Off.Size() > 0.5f ? 1 : 0;
	}
	TestTrue(FString::Printf(TEXT("nor after three hours (%d of 200 trees)"), Thrown), Thrown <= 4);

	// Far off: nothing, and no edge.
	TestEqual(TEXT("still at the end"), Range(Blowing(15.f), Reach.Y, 1, false).Y, 0.f);
	float Last = Range(Blowing(15.f), 1000.f, 1, false).Y;
	for (float D = 13000.f; D <= Reach.Y; D += 500.f)
	{
		const float Cm = Range(Blowing(15.f), D, 1, false).Y;
		TestTrue(TEXT("less with every 5 m, never by a pixel at once"), Cm <= Last + 0.01f && Last - Cm < 9.f);
		Last = Cm;
	}
	const FVector2f Low = OsdsWind::ReachCm(0.4f, false), Ultra = OsdsWind::ReachCm(0.85f, false);
	TestTrue(TEXT("lower settings stop nearer, bushes nearer still"), Low.Y < 0.6f * Ultra.Y && OsdsWind::ReachCm(0.85f, true).Y < 0.5f * Ultra.Y);

	// Shadows: of the still tree with 1, moving with 2.
	const FVector2f Still = Range(S, 1000.f, 1, true), Moving = Range(S, 1000.f, 2, true);
	TestEqual(TEXT("1: the shadow does not move"), Still.X, Still.Y, 1e-3f);
	TestTrue(TEXT("2: it does"), Moving.Y - Moving.X > 5.f);
	// The sun low upwind, downwind and across: no gust puts the tree's top behind its own still shadow.
	for (const FVector2f& Sun : { FVector2f(-0.6f, -0.8f), FVector2f(0.6f, 0.8f), FVector2f(0.8f, -0.6f), FVector2f(-1.f, 0.f) })
	{
		const float Away = -(S.Dir | Sun), Push = S.ShadowPushCm(20.f, Away);
		float Behind = 0.f;
		for (double T = 100.0; T < 220.0; T += 0.05)
			Behind = FMath::Max(Behind, -((S.Top(A, 20.f, 1000.f, Reach, T, 1, false) - S.Top(A, 20.f, 1000.f, Reach, T, 1, true)) | Sun) - Push);
		TestTrue(FString::Printf(TEXT("not dark in a gust (%.1f cm behind, moved %.1f)"), Behind, Push), Behind < 4.f && Push < OsdsWind::MaxPushCm);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLeafLightTest, "OSDS.World.Wind.LeafLight", OsdsWindTest::Flags)
bool FOsdsLeafLightTest::RunTest(const FString&)
{
	using namespace OsdsWind;
	TestEqual(TEXT("switched off: the old colour"), LeafThrough(ELeaf::Broadleaf, 0.f, false, false).A, 0.f);
	const FLinearColor Leaf = LeafThrough(ELeaf::Broadleaf, 0.f, false, true), Needle = LeafThrough(ELeaf::Needle, 0.f, false, true);
	// Transmittance over reflectance in the visible, back from the engine's lobe (1.5) and the clump (0.6): 0.75 and 0.5
	// (Majasalmi and Bright 2019), weighed by the colours our leaves reflect.
	auto Ratio = [](const FLinearColor& T, const FLinearColor& C) { return (T.R * C.R + T.G * C.G + T.B * C.B) / (C.R + C.G + C.B) / 0.9f; };
	TestEqual(TEXT("broadleaf"), Ratio(Leaf, FLinearColor(0.070f, 0.104f, 0.026f)), 0.75f, 0.03f);
	TestEqual(TEXT("needles"), Ratio(Needle, FLinearColor(0.042f, 0.079f, 0.031f)), 0.50f, 0.03f);
	TestTrue(TEXT("yellow-green"), Leaf.G > Leaf.R && Leaf.R > 2.f * Leaf.B);
	const FLinearColor Autumn = LeafThrough(ELeaf::Broadleaf, 1.f, false, true), Spring = LeafThrough(ELeaf::Broadleaf, 1.f, true, true);
	TestTrue(TEXT("autumn is redder, spring is paler"), Autumn.R > Autumn.G && Spring.G > Leaf.G && Spring.G > Spring.R);
	TestTrue(TEXT("needles have no autumn"), LeafThrough(ELeaf::Needle, 1.f, false, true).Equals(Needle));
	const FLinearColor Bare = LeafThrough(ELeaf::Bare, 0.f, false, true);
	TestTrue(TEXT("bare twigs do not glow"), Bare.A == 1.f && Bare.R + Bare.G + Bare.B == 0.f);
	TestTrue(TEXT("little light is left after 10 m of crown"), FMath::Exp(-10.f * CrownLossPerM(ELeaf::Broadleaf)) < 0.1f && CrownLossPerM(ELeaf::Needle) > CrownLossPerM(ELeaf::Broadleaf));
	return true;
}

#endif
