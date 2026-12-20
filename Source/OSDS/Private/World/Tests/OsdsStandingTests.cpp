#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileDetail.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStandingGroundTest, "OSDS.World.StandingGround",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsStandingGroundTest::RunTest(const FString& Parameters)
{
	// A stop sign at 300 m (Ohio) and at 1 m (Miami): its face 2.13 m over its own ground, its foot in it.
	for (const double Ground : { 1.0, 300.0 })
	{
		FOsdsMeshData Mesh;
		OsdsTileDetail::AddStopSign(Mesh, FVector2d(5.0, 5.0), Ground, FVector2d(1.0, 0.0));
		double Low = 1e9, High = -1e9, FaceLow = 1e9;
		for (int32 V = 0; V < Mesh.Positions.Num(); ++V)
		{
			const double Z = Mesh.Positions[V].Z * 0.01 - Ground;
			Low = FMath::Min(Low, Z);
			High = FMath::Max(High, Z);
			if (FMath::Abs(Mesh.Positions[V].X - 503.6) < 0.5) FaceLow = FMath::Min(FaceLow, Z);
		}
		TestTrue(FString::Printf(TEXT("foot in the ground (%.2f m)"), Low), Low < -0.3 && Low > -2.0);
		TestTrue(FString::Printf(TEXT("top at 2.9 m (%.2f m)"), High), FMath::IsNearlyEqual(High, 2.892, 0.03));
		TestTrue(FString::Printf(TEXT("face 2.13 m up (%.2f m)"), FaceLow), FMath::IsNearlyEqual(FaceLow, 2.13, 0.03));
	}
	// Standing height: the walk where one is drawn, the terrain beside it, never the deck overhead.
	FOsdsTileBuild Tile;
	Tile.TileSizeM = 40.0;
	Tile.TerrainN = 1;
	Tile.TerrainHeights = { 10.f, 10.f, 10.f, 10.f };
	FOsdsMeshData& Walk = Tile.Layer(EOsdsTileLayer::Concrete);
	auto Slab = [&Walk](double X0, double X1, double Z)
	{
		const int32 A = Walk.Add(FVector(X0, 0, Z) * 100.0, FVector::UpVector, FLinearColor::White), B = Walk.Add(FVector(X1, 0, Z) * 100.0, FVector::UpVector, FLinearColor::White);
		const int32 C = Walk.Add(FVector(X1, 40, Z) * 100.0, FVector::UpVector, FLinearColor::White), D = Walk.Add(FVector(X0, 40, Z) * 100.0, FVector::UpVector, FLinearColor::White);
		Walk.Quad(A, B, C, D, FVector::UpVector);
	};
	Slab(0.0, 10.0, 10.2);
	Slab(0.0, 40.0, 16.0);
	TestTrue(TEXT("on the walk"), FMath::IsNearlyEqual(Tile.StandingHeightAt(FVector2d(5, 20), 10.0), 10.2, 1e-3));
	TestTrue(TEXT("beside the walk"), FMath::IsNearlyEqual(Tile.StandingHeightAt(FVector2d(20, 20), 10.2), 10.0, 1e-3));
	TestTrue(TEXT("on the bridge when asked there"), FMath::IsNearlyEqual(Tile.StandingHeightAt(FVector2d(20, 20), 15.9), 16.0, 1e-3));
	// The rules for signs and mailboxes.
	TestTrue(TEXT("a sign is never under its ground"), OsdsStanding::SignBaseM(5.4, 5.0) >= 5.4);
	TestTrue(TEXT("nor far over it"), OsdsStanding::SignBaseM(4.1, 5.0) <= 4.6 + 1e-9);
	TestTrue(TEXT("a mailbox stands in its ground"), OsdsStanding::MailboxRoadM(5.0, 5.5) <= 5.0 && OsdsStanding::MailboxRoadM(5.0, 4.0) >= 4.75 - 1e-9);
	TestFalse(TEXT("nothing in a ditch"), OsdsStanding::CanPlant(3.5, 5.0));
	// The window pattern keeps about its share, and pairs stay together.
	for (int32 Q = 0; Q <= 9; ++Q)
	{
		int32 Kept = 0;
		for (int32 Seed = 0; Seed < 400; ++Seed) for (int32 Bay = -5; Bay < 5; ++Bay) Kept += OsdsWindowRole::HasWindow(Bay, Seed * 10, Q, false);
		TestTrue(FString::Printf(TEXT("share %d/9 kept %.3f"), Q, Kept / 4000.0), FMath::Abs(Kept / 4000.0 - Q / 9.0) < 0.06);
	}
	for (int32 Bay = -6; Bay <= 6; Bay += 2) TestEqual(TEXT("a pair"), OsdsWindowRole::HasWindow(Bay, 77, 5, true), OsdsWindowRole::HasWindow(Bay + 1, 77, 5, true));
	return true;
}
#endif
