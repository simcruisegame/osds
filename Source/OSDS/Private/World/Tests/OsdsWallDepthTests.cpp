// Copyright OSDS contributors. All Rights Reserved.

#include "HAL/IConsoleManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTileDetail.h"
#include "World/OsdsWallDepth.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsWallDepthTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
	FLinearColor Hex(const TCHAR* H) { return FLinearColor::FromSRGBColor(FColor::FromHex(H)); }

	/** One building on a tile 500 m wide whose ground rises SlopeM from west to east, beside a street or in a field. */
	FOsdsTileData OneBuilding(const TCHAR* Use, const TCHAR* Colour, float SlopeM, bool bStreet)
	{
		FOsdsTileData Data;
		Data.Id = FIntPoint(10480, 25330);
		Data.Grid = 4;
		for (int32 y = 0; y < 5; ++y) for (int32 x = 0; x < 5; ++x) Data.Heights.Add(20.0f + SlopeM * x / 4.0f);
		if (bStreet)
		{
			FOsdsRoadRow& Road = Data.Roads.AddDefaulted_GetRef();
			Road.Class = TEXT("secondary"); Road.WidthM = 10.0; Road.Points = { { 0.1, 0.5 }, { 0.9, 0.5 } };
		}
		FOsdsBuildingRow& Row = Data.Buildings.AddDefaulted_GetRef();
		Row.Ring = { FVector2d(220.0, 232.0) / 500.0, FVector2d(262.0, 232.0) / 500.0, FVector2d(262.0, 212.0) / 500.0, FVector2d(220.0, 212.0) / 500.0 };
		Row.Centre = FVector2d(241.0, 222.0) / 500.0;
		Row.HeightM = 13.0; Row.Use = Use; Row.WallColour = Colour; Row.YearBuilt = 1965;
		return Data;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWallDepthPaintTest, "OSDS.World.WallDepth.Paint", OsdsWallDepthTest::Flags)
bool FOsdsWallDepthPaintTest::RunTest(const FString& Parameters)
{
	using namespace OsdsWallDepthTest;
	// Screen colours mapped on real buildings come down to paints; colours a wall really has stay as they are.
	for (const TCHAR* H : { TEXT("FFFF00"), TEXT("FFA500"), TEXT("008080"), TEXT("FF0000"), TEXT("00FF00") })
	{
		const FColor Out = OsdsWallDepth::RealPaint(Hex(H)).ToFColorSRGB();
		const int32 Hi = FMath::Max3(Out.R, Out.G, Out.B), Lo = FMath::Min3(Out.R, Out.G, Out.B);
		TestTrue(*FString::Printf(TEXT("%s is no longer a screen colour (%d of %d)"), H, Hi - Lo, Hi), Hi > 60 && Hi - Lo < 0.64 * Hi);
	}
	const FColor Lemon = OsdsWallDepth::RealPaint(Hex(TEXT("FAFAD2"))).ToFColorSRGB();
	TestTrue(TEXT("light goldenrod yellow leans to ochre: red over green"), Lemon.R > Lemon.G + 5 && Lemon.G > Lemon.B);
	for (const TCHAR* H : { TEXT("8B4838"), TEXT("ECE9E1"), TEXT("C9CBC7"), TEXT("E4DFD4"), TEXT("53575A"), TEXT("A0634B") })
	{
		TestTrue(*FString::Printf(TEXT("%s stays"), H), OsdsWallDepth::RealPaint(Hex(H)).Equals(Hex(H), 1e-4f));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWallDepthRulesTest, "OSDS.World.WallDepth.Rules", OsdsWallDepthTest::Flags)
bool FOsdsWallDepthRulesTest::RunTest(const FString& Parameters)
{
	for (double Len = 1.0; Len < 90.0; Len += 0.37)
	for (const int32 Seed : { 0, 1, 77, 4095 })
	{
		TArray<FVector2d> Doors;
		OsdsWallDepth::ShopDoors(Len, Seed, Doors);
		if (Len <= 3.6) { TestEqual(TEXT("no door on a narrow front"), Doors.Num(), 0); continue; }
		double Last = 0.4;
		for (const FVector2d& D : Doors)
		{
			TestTrue(TEXT("a whole door clear of the ends and of the last"), D.X > Last && D.Y < Len - 0.4 && FMath::IsNearlyEqual(D.Y - D.X, OsdsWallDepth::ShopDoorM, 1e-6));
			Last = D.Y;
		}
		if (Len > 7.2) TestTrue(TEXT("a shop has a way in"), Doors.Num() > 0);
	}
	TestEqual(TEXT("level ground hides nothing"), OsdsWallDepth::RowsUnderGround(20.0, 20.0, 3.1), 0);
	TestEqual(TEXT("a sill just clear"), OsdsWallDepth::RowsUnderGround(20.0, 20.7, 3.1), 0);
	TestEqual(TEXT("a sill in the ground"), OsdsWallDepth::RowsUnderGround(20.0, 21.0, 3.1), 1);
	TestEqual(TEXT("two storeys down"), OsdsWallDepth::RowsUnderGround(20.0, 24.2, 3.1), 2);

	// The shader must know the switch, or the packaged game draws the old walls (run OsdsBuildWorldMaterials).
	if (IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.WallDepth")))
	{
		const int32 Was = Switch->GetInt();
		Switch->Set(0, ECVF_SetByCode); TestEqual(TEXT("0 is the old walls"), OsdsWallDepth::Level(), 0);
		Switch->Set(9, ECVF_SetByCode); TestEqual(TEXT("held to 2"), OsdsWallDepth::Level(), 2);
		Switch->Set(Was, ECVF_SetByCode);
	}
	else AddError(TEXT("no osds.World.WallDepth"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWallDepthTileTest, "OSDS.World.WallDepth.Tile", OsdsWallDepthTest::Flags)
bool FOsdsWallDepthTileTest::RunTest(const FString& Parameters)
{
	using namespace OsdsWallDepthTest;
	namespace Kind = OsdsSurfaceKind;
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.WallDepth"));
	if (!TestNotNull(TEXT("the switch"), Switch)) return false;
	const int32 Was = Switch->GetInt();
	ON_SCOPE_EXIT { Switch->Set(Was, ECVF_SetByCode); };

	struct FSeen { int32 Triangles = 0; int32 Buried = 0; int32 Lemon = 0; int32 Walls = 0; };
	auto Look = [Switch](const FOsdsTileData& Data, int32 Level)
	{
		Switch->Set(Level, ECVF_SetByCode);
		const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, 500.0);
		const FOsdsMeshData& M = B->Layer(EOsdsTileLayer::Building);
		FSeen Out;
		Out.Triangles = M.Indices.Num() / 3;
		for (int32 t = 0; t + 2 < M.Indices.Num(); t += 3)
		{
			const int32 I0 = M.Indices[t];
			const float K = FMath::FloorToFloat(M.UV1[I0].X + 0.001f), Role = M.UV1[I0].X - K;
			if (K != Kind::Wall && K != Kind::WallFront) continue;
			++Out.Walls;
			const FColor C = FLinearColor(M.Colors[I0].R, M.Colors[I0].G, M.Colors[I0].B).ToFColorSRGB();
			Out.Lemon += C.G >= C.R && C.G > C.B + 15;
			// A wall with windows whose lowest pane stands in the ground: the first storey is in the face and the ground is over its sill.
			if (K != Kind::Wall || (Role > 0.005f && FMath::FloorToInt(Role * 48.f) % 10 == 0)) continue;
			double Low = 1e9, X0 = 1e9, X1 = -1e9, Y = 0.0;
			for (int32 v = 0; v < 3; ++v)
			{
				const int32 I = M.Indices[t + v];
				Low = FMath::Min(Low, static_cast<double>(M.UV0[I].Y));
				X0 = FMath::Min(X0, static_cast<double>(M.Positions[I].X)); X1 = FMath::Max(X1, static_cast<double>(M.Positions[I].X));
				Y = M.Positions[I].Y;
			}
			if (Low < 0.5 && X1 - X0 > 1000.0) // more than 10 m of windows from the floor up on a slope, in centimetres
			{
				const double Grade0 = B->TerrainHeightAt(FVector2d(X0, Y) / 100.0), Grade1 = B->TerrainHeightAt(FVector2d(X1, Y) / 100.0);
				Out.Buried += FMath::Abs(Grade1 - Grade0) > 1.6;
			}
		}
		return Out;
	};

	// Yellow of a web page on a flat site.
	const FOsdsTileData Yellow = OneBuilding(TEXT("apartments"), TEXT("#fafad2"), 0.0f, true);
	const FSeen Y0 = Look(Yellow, 0), Y2 = Look(Yellow, 2);
	TestTrue(TEXT("the old wall is the web's yellow"), Y0.Walls > 0 && Y0.Lemon > 0);
	TestEqual(TEXT("no lemon wall with depth on"), Y2.Lemon, 0);
	TestTrue(*FString::Printf(TEXT("hardly more triangles (%d, %d)"), Y0.Triangles, Y2.Triangles), Y2.Triangles <= Y0.Triangles + 60);

	// A long block across a hill (50 m in 500: 1 in 10).
	const FOsdsTileData Hill = OneBuilding(TEXT("apartments"), TEXT(""), 50.0f, false);
	const FSeen H0 = Look(Hill, 0), H2 = Look(Hill, 2);
	AddInfo(FString::Printf(TEXT("hill block: %d faces with windows in the ground before, %d after; %d and %d triangles"), H0.Buried, H2.Buried, H0.Triangles, H2.Triangles));
	TestTrue(TEXT("the old block had windows in the ground"), H0.Buried > 0);
	TestEqual(TEXT("none now"), H2.Buried, 0);
	TestTrue(TEXT("few triangles for it"), H2.Triangles <= H0.Triangles + 120);
	return true;
}

#endif
