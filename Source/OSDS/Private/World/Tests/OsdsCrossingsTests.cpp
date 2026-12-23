// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsCrossings.h"

#include "HAL/IConsoleManager.h"
#include "Misc/AutomationTest.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileData.h"

#if WITH_DEV_AUTOMATION_TESTS

/** Two roads that cross in plan: over, under or join (OsdsCrossings). Flat ground at 20 m, so only the rule can part them. */
namespace OsdsCrossingsTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
	constexpr double GroundM = 20.0;
	constexpr double DeckM = 20.3; // what 4.3.0 got for a deck between two abutments on flat ground

	struct FSwitch
	{
		IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.Crossings"));
		int32 Was = Var ? Var->GetInt() : 1;
		explicit FSwitch(int32 Value) { if (Var) Var->Set(Value, ECVF_SetByCode); }
		~FSwitch() { if (Var) Var->Set(Was, ECVF_SetByCode); }
	};

	FOsdsTileData Ground()
	{
		FOsdsTileData Data;
		Data.Id = FIntPoint(18000, 26000);
		Data.Grid = 8;
		Data.Heights.Init(static_cast<float>(GroundM), (Data.Grid + 1) * (Data.Grid + 1));
		return Data;
	}

	FOsdsRoadRow& Road(FOsdsTileData& Data, const TCHAR* Class, const FVector2d& A, const FVector2d& B, double WidthM = 8.0)
	{
		FOsdsRoadRow& Row = Data.Roads.AddDefaulted_GetRef();
		Row.Class = Class;
		Row.Name = Class;
		Row.Points = { A, B };
		Row.WidthM = WidthM;
		return Row;
	}

	/** A road from A to B with a mapped bridge from C to D on it. */
	void Bridge(FOsdsTileData& Data, const TCHAR* Class, const FVector2d& A, const FVector2d& C, const FVector2d& D, const FVector2d& B, int32 Layer)
	{
		Road(Data, Class, A, C);
		Road(Data, Class, C, D).bBridge = true;
		Road(Data, Class, D, B);
		FOsdsBridgeDeck& Deck = Data.Bridges.AddDefaulted_GetRef();
		Deck.Class = Class;
		Deck.Name = Class;
		Deck.Points = { C, D };
		Deck.WidthM = 8.0;
		Deck.HeightsM = { DeckM, DeckM };
		Deck.Layer = Layer;
	}

	void Freeway(FOsdsTileData& Data, bool bMarked)
	{
		FOsdsRoadRow& Row = Road(Data, TEXT("motorway"), FVector2d(0.0, 0.5), FVector2d(1.0, 0.5), 11.4);
		Row.OneWay = 1;
		Row.bFreeway = bMarked;
	}

	FOsdsRoadNetwork Build(const FOsdsTileData& Data, double SideM, int32 On)
	{
		const FSwitch Switch(On);
		FOsdsRoadNetwork Roads;
		Roads.Build(Data, SideM);
		return Roads;
	}

	int32 Ribbon(const FOsdsRoadNetwork& Roads, const TCHAR* Class)
	{
		return Roads.Ribbons.IndexOfByPredicate([Class](const FOsdsRibbon& R) { return R.Class == Class; });
	}

	const FOsdsRibbonStation* Nearest(const FOsdsRoadNetwork& Roads, const TCHAR* Class, const FVector2d& P)
	{
		const int32 R = Ribbon(Roads, Class);
		const FOsdsRibbonStation* Best = nullptr;
		if (R == INDEX_NONE) return Best;
		for (const FOsdsRibbonStation& St : Roads.Ribbons[R].St)
		{
			if (!Best || FVector2d::DistSquared(St.C, P) < FVector2d::DistSquared(Best->C, P)) Best = &St;
		}
		return Best;
	}

	/** Surface to surface at P, or -1000 when a road is missing. */
	double Gap(const FOsdsRoadNetwork& Roads, const TCHAR* Over, const TCHAR* Under, const FVector2d& P)
	{
		const FOsdsRibbonStation* A = Nearest(Roads, Over, P);
		const FOsdsRibbonStation* B = Nearest(Roads, Under, P);
		return A && B ? A->HC - B->HC : -1000.0;
	}

	double SteepestGrade(const FOsdsRibbon& R)
	{
		double Worst = 0.0;
		for (int32 I = 0; I + 1 < R.St.Num(); ++I)
		{
			const double Along = R.St[I + 1].S - R.St[I].S;
			if (Along > 0.1) Worst = FMath::Max(Worst, FMath::Abs(R.St[I + 1].HC - R.St[I].HC) / Along);
		}
		return Worst;
	}

	/** The steepest slope the rule added to any road's own. */
	double SteepestAdded(const FOsdsRoadNetwork& Roads)
	{
		double Worst = 0.0;
		for (const FOsdsRibbon& R : Roads.Ribbons)
		{
			for (int32 I = 0; I + 1 < R.St.Num(); ++I)
			{
				const double Along = R.St[I + 1].S - R.St[I].S, Up = FMath::Abs(R.St[I + 1].LiftM - R.St[I].LiftM);
				if (Up > 1e-9) Worst = FMath::Max(Worst, Up / FMath::Max(Along, 1e-6));
			}
		}
		return Worst;
	}
	constexpr double MostAdded = OsdsCrossings::MaxGrade + 1e-6;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCrossingRule, "OSDS.World.Crossings.Rule", OsdsCrossingsTest::Flags)
bool FOsdsCrossingRule::RunTest(const FString& Parameters)
{
	using OsdsCrossings::FSide;
	struct FCase { const TCHAR* Name; FSide A, B; EOsdsCross What; EOsdsCrossWhy Why; };
	const FCase Cases[] = {
		{ TEXT("a bridge at the road's own height"), { 1, 20.3, false }, { 0, 20.0, true }, EOsdsCross::Over, EOsdsCrossWhy::Tags },
		{ TEXT("a sunken road"), { 0, 20.0, false }, { -1, 20.0, false }, EOsdsCross::Over, EOsdsCrossWhy::Tags },
		{ TEXT("a stack: the tag before the heights"), { 1, 32.0, false }, { 2, 26.0, false }, EOsdsCross::Under, EOsdsCrossWhy::Tags },
		{ TEXT("a tag that is wrong"), { 1, 20.0, false }, { 0, 25.0, false }, EOsdsCross::Under, EOsdsCrossWhy::WrongTags },
		{ TEXT("no tags, 6 m apart"), { 0, 26.0, false }, { 0, 20.0, false }, EOsdsCross::Over, EOsdsCrossWhy::Heights },
		{ TEXT("two bridges on one layer, 2 m apart"), { 1, 26.0, false }, { 1, 28.0, false }, EOsdsCross::Under, EOsdsCrossWhy::Heights },
		{ TEXT("no tags over a freeway"), { 0, 20.0, false }, { 0, 20.2, true }, EOsdsCross::Over, EOsdsCrossWhy::Freeway },
		{ TEXT("a freeway that measures higher"), { 0, 20.0, false }, { 0, 22.0, true }, EOsdsCross::Under, EOsdsCrossWhy::Freeway },
		{ TEXT("two streets"), { 0, 20.0, false }, { 0, 21.0, false }, EOsdsCross::Join, EOsdsCrossWhy::OneLevel },
		{ TEXT("a junction on a deck"), { 1, 26.0, false }, { 1, 26.1, false }, EOsdsCross::Join, EOsdsCrossWhy::OneLevel },
	};
	for (const FCase& C : Cases)
	{
		EOsdsCrossWhy Why = EOsdsCrossWhy::OneLevel;
		TestTrue(FString::Printf(TEXT("%s"), C.Name), OsdsCrossings::Decide(C.A, C.B, &Why) == C.What);
		TestTrue(FString::Printf(TEXT("%s: the reason"), C.Name), Why == C.Why);
		const EOsdsCross Back = C.What == EOsdsCross::Join ? EOsdsCross::Join : C.What == EOsdsCross::Over ? EOsdsCross::Under : EOsdsCross::Over;
		TestTrue(FString::Printf(TEXT("%s: the other way round"), C.Name), OsdsCrossings::Decide(C.B, C.A) == Back);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCrossingOverpass, "OSDS.World.Crossings.Overpass", OsdsCrossingsTest::Flags)
bool FOsdsCrossingOverpass::RunTest(const FString& Parameters)
{
	using namespace OsdsCrossingsTest;
	constexpr double SideM = 600.0;
	const FVector2d P(300.0, 300.0);
	FOsdsTileData Data = Ground();
	Freeway(Data, true);
	Bridge(Data, TEXT("minor"), FVector2d(0.5, 0.0), FVector2d(0.5, 0.46), FVector2d(0.5, 0.54), FVector2d(0.5, 1.0), 1);
	const FOsdsRoadNetwork Off = Build(Data, SideM, 0), On = Build(Data, SideM, 1);
	const int32 Over = Ribbon(On, TEXT("minor")), Under = Ribbon(On, TEXT("motorway")), UnderOff = Ribbon(Off, TEXT("motorway"));
	if (!TestTrue(TEXT("both roads are built"), Over != INDEX_NONE && Under != INDEX_NONE && UnderOff != INDEX_NONE)) return false;
	TestTrue(TEXT("4.3: the bridge was pulled down onto the freeway"), FMath::Abs(Gap(Off, TEXT("minor"), TEXT("motorway"), P)) < 1.0);
	const double Clear = Gap(On, TEXT("minor"), TEXT("motorway"), P);
	TestTrue(FString::Printf(TEXT("the bridge clears the freeway (%.2f m)"), Clear), Clear > OsdsCrossings::ClearM - 0.1 && Clear < OsdsCrossings::ClearM + 0.5);

	// The road below runs through as if the bridge were not there.
	const TArray<FOsdsRibbonStation>& Low = On.Ribbons[Under].St;
	const TArray<FOsdsRibbonStation>& LowOff = Off.Ribbons[UnderOff].St;
	double Moved = 0.0;
	bool bCut = false;
	for (int32 I = 0; I < FMath::Min(Low.Num(), LowOff.Num()); ++I)
	{
		for (int32 c = 0; c < 5; ++c) Moved = FMath::Max(Moved, FMath::Abs(Low[I].Column(c) - LowOff[I].Column(c)));
		bCut |= On.Ribbons[Under].Sides[0].Cut[I] != 0 || On.Ribbons[Under].Sides[1].Cut[I] != 0;
	}
	TestTrue(TEXT("the freeway keeps its stations"), Low.Num() == LowOff.Num());
	TestTrue(TEXT("the freeway is not moved"), Moved < 0.001);
	TestFalse(TEXT("the freeway's edges are whole"), bCut);

	// The deck is whole: rails on both sides and its slab over its whole length.
	const FOsdsRibbon& Deck = On.Ribbons[Over];
	int32 DeckStations = 0, Missing = 0;
	for (int32 I = 0; I + 1 < Deck.St.Num(); ++I)
	{
		if (!Deck.St[I].bBridge || !Deck.St[I + 1].bBridge) continue;
		++DeckStations;
		if (!On.ParapetAt(Over, I, -1) || !On.ParapetAt(Over, I, 1) || !On.DeckUndersideAt(Over, I)) ++Missing;
	}
	TestTrue(TEXT("there is a deck"), DeckStations > 10);
	TestEqual(TEXT("no gap in its rails or its slab"), Missing, 0);
	const double Grade = SteepestGrade(Deck);
	TestTrue(FString::Printf(TEXT("its ramps are no steeper than 10 %% (%.1f %%)"), 100.0 * Grade), Grade < 0.10);
	TestTrue(TEXT("the rule adds no more slope than it may"), SteepestAdded(On) > 0.0 && SteepestAdded(On) <= MostAdded);
	int32 LowDecks = 0;
	for (const FOsdsCrossing& C : On.Crossings) LowDecks += C.bLow ? 1 : 0;
	TestEqual(TEXT("a truck fits under it"), LowDecks, 0);
	TestTrue(TEXT("the tile's edge is not moved"), FMath::Abs(Deck.St[0].HC - GroundM) < 0.3 && FMath::Abs(Deck.St.Last().HC - GroundM) < 0.3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCrossingNoTags, "OSDS.World.Crossings.NoTags", OsdsCrossingsTest::Flags)
bool FOsdsCrossingNoTags::RunTest(const FString& Parameters)
{
	using namespace OsdsCrossingsTest;
	const FVector2d P(300.0, 300.0);
	for (const bool bMarked : { false, true })
	{
		FOsdsTileData Data = Ground();
		Freeway(Data, bMarked);
		Road(Data, TEXT("minor"), FVector2d(0.5, 0.0), FVector2d(0.5, 1.0));
		const FOsdsRoadNetwork Roads = Build(Data, 600.0, 1);
		const double Clear = Gap(Roads, TEXT("minor"), TEXT("motorway"), P);
		const FOsdsRibbonStation* Deck = Nearest(Roads, TEXT("minor"), P);
		if (!TestTrue(TEXT("both roads are built"), Deck && Clear > -999.0)) return false;
		if (bMarked)
		{
			TestTrue(FString::Printf(TEXT("a street over a freeway without a bridge tag is a bridge (%.2f m)"), Clear), Clear > OsdsCrossings::ClearM - 0.1);
			TestTrue(TEXT("... with a deck"), Deck->bBridge);
		}
		else
		{
			TestTrue(TEXT("an older helper says nothing of freeways: they join, as in 4.3"), FMath::Abs(Clear) < 0.5);
			TestFalse(TEXT("... without a deck"), Deck->bBridge);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCrossingStack, "OSDS.World.Crossings.Stack", OsdsCrossingsTest::Flags)
bool FOsdsCrossingStack::RunTest(const FString& Parameters)
{
	using namespace OsdsCrossingsTest;
	const FVector2d P(300.0, 300.0);
	// Three levels at one place, and both decks at the ground's height.
	FOsdsTileData Data = Ground();
	Freeway(Data, true);
	Bridge(Data, TEXT("secondary"), FVector2d(0.1, 0.0), FVector2d(0.42, 0.4), FVector2d(0.58, 0.6), FVector2d(0.9, 1.0), 2);
	Bridge(Data, TEXT("minor"), FVector2d(0.5, 0.0), FVector2d(0.5, 0.46), FVector2d(0.5, 0.54), FVector2d(0.5, 1.0), 1);
	const FOsdsRoadNetwork Roads = Build(Data, 600.0, 1);
	const double First = Gap(Roads, TEXT("minor"), TEXT("motorway"), P), Second = Gap(Roads, TEXT("secondary"), TEXT("minor"), P);
	TestTrue(FString::Printf(TEXT("layer 1 over the freeway (%.2f m)"), First), First > OsdsCrossings::ClearM - 0.1);
	TestTrue(FString::Printf(TEXT("layer 2 over layer 1 (%.2f m)"), Second), Second > OsdsCrossings::ClearM - 0.1);
	const double Added = SteepestAdded(Roads);
	TestTrue(FString::Printf(TEXT("a stack adds no more slope than one bridge may (%.1f %%)"), 100.0 * Added), Added > 0.0 && Added <= MostAdded);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCrossingJoins, "OSDS.World.Crossings.Joins", OsdsCrossingsTest::Flags)
bool FOsdsCrossingJoins::RunTest(const FString& Parameters)
{
	using namespace OsdsCrossingsTest;
	{
		// Two streets: the same roads with the rule on and off.
		FOsdsTileData Data = Ground();
		Road(Data, TEXT("tertiary"), FVector2d(0.0, 0.5), FVector2d(1.0, 0.5));
		Road(Data, TEXT("minor"), FVector2d(0.5, 0.0), FVector2d(0.5, 1.0));
		const FOsdsRoadNetwork Off = Build(Data, 200.0, 0), On = Build(Data, 200.0, 1);
		TestTrue(TEXT("one crossing, one level"), On.Crossings.Num() == 1 && On.Crossings[0].bJoin && On.Crossings[0].Why == EOsdsCrossWhy::OneLevel);
		double Moved = Off.Ribbons.Num() == On.Ribbons.Num() ? 0.0 : 1000.0;
		for (int32 R = 0; R < FMath::Min(Off.Ribbons.Num(), On.Ribbons.Num()); ++R)
		{
			if (Off.Ribbons[R].St.Num() != On.Ribbons[R].St.Num()) { Moved = 1000.0; continue; }
			for (int32 I = 0; I < On.Ribbons[R].St.Num(); ++I) Moved = FMath::Max(Moved, FMath::Abs(On.Ribbons[R].St[I].HC - Off.Ribbons[R].St[I].HC));
		}
		TestTrue(TEXT("a street junction is as it was"), Moved < 1e-6);
	}
	{
		// A bridge with 50 m to climb in: it cannot clear the road, so it joins it and never hangs in the cars' way.
		FOsdsTileData Data = Ground();
		Freeway(Data, true);
		Bridge(Data, TEXT("minor"), FVector2d(0.5, 0.0), FVector2d(0.5, 0.35), FVector2d(0.5, 0.65), FVector2d(0.5, 1.0), 1);
		const FOsdsRoadNetwork Roads = Build(Data, 100.0, 1);
		TestTrue(TEXT("no room: it joins"), Roads.Crossings.Num() == 1 && Roads.Crossings[0].bJoin && Roads.Crossings[0].Why == EOsdsCrossWhy::NoRoom);
		TestTrue(TEXT("... on one level"), FMath::Abs(Gap(Roads, TEXT("minor"), TEXT("motorway"), FVector2d(50.0, 50.0))) < 0.5);
	}
	{
		// A side street 90 m from the crossing: the climb begins past it.
		FOsdsTileData Data = Ground();
		Freeway(Data, true);
		Bridge(Data, TEXT("minor"), FVector2d(0.5, 0.0), FVector2d(0.5, 0.46), FVector2d(0.5, 0.54), FVector2d(0.5, 1.0), 1);
		Road(Data, TEXT("service"), FVector2d(0.8, 0.35), FVector2d(0.5, 0.35), 4.6);
		const FOsdsRoadNetwork Off = Build(Data, 600.0, 0), On = Build(Data, 600.0, 1);
		const FVector2d Corner(300.0, 210.0);
		const FOsdsRibbonStation* A = Nearest(On, TEXT("minor"), Corner);
		const FOsdsRibbonStation* B = Nearest(Off, TEXT("minor"), Corner);
		TestTrue(TEXT("the junction stays where it was"), A && B && FMath::Abs(A->HC - B->HC) < 0.02);
		TestTrue(TEXT("the bridge still clears the least a car needs"), Gap(On, TEXT("minor"), TEXT("motorway"), FVector2d(300.0, 300.0)) >= OsdsCrossings::KeepApartM - 0.05);
		TestTrue(TEXT("... and climbs no steeper than it may"), SteepestAdded(On) <= MostAdded);
	}
	{
		// A side street 76 m from the crossing leaves about 68 m to climb in: 3.6 m at 8 %, not the 5.2 m it wants. Climbs
		// that were added up round by round reached 5.2 m all the same, at over 11 %.
		FOsdsTileData Data = Ground();
		Freeway(Data, true);
		Bridge(Data, TEXT("minor"), FVector2d(0.5, 0.0), FVector2d(0.5, 0.46), FVector2d(0.5, 0.54), FVector2d(0.5, 1.0), 1);
		const double Side = 224.0 / 600.0;
		Road(Data, TEXT("service"), FVector2d(0.8, Side), FVector2d(0.5, Side), 4.6);
		const FOsdsRoadNetwork Roads = Build(Data, 600.0, 1);
		const double Added = SteepestAdded(Roads), Clear = Gap(Roads, TEXT("minor"), TEXT("motorway"), FVector2d(300.0, 300.0));
		TestTrue(FString::Printf(TEXT("little room: the climb keeps to its slope (%.1f %%)"), 100.0 * Added), Added > 0.0 && Added <= MostAdded);
		TestTrue(FString::Printf(TEXT("... so the bridge stays lower (%.2f m)"), Clear), Clear > OsdsCrossings::KeepApartM - 0.05 && Clear < OsdsCrossings::ClearM - 0.5);
		int32 Low = 0;
		for (const FOsdsCrossing& C : Roads.Crossings) Low += !C.bJoin && C.bLow ? 1 : 0;
		TestEqual(TEXT("... and is counted as too low for a truck"), Low, 1);
	}
	{
		// One bridge over both halves of a freeway, a side street 40 m before the first. The first half has no room, so it
		// joins; that leaves none for the second, and no climb may stay behind at the join.
		FOsdsTileData Data = Ground();
		for (const double Y : { 288.0 / 600.0, 312.0 / 600.0 })
		{
			FOsdsRoadRow& Half = Road(Data, TEXT("motorway"), FVector2d(0.0, Y), FVector2d(1.0, Y), 11.4);
			Half.OneWay = 1;
			Half.bFreeway = true;
		}
		Bridge(Data, TEXT("minor"), FVector2d(0.5, 0.0), FVector2d(0.5, 0.43), FVector2d(0.5, 0.57), FVector2d(0.5, 1.0), 1);
		const double Side = 248.0 / 600.0;
		Road(Data, TEXT("service"), FVector2d(0.8, Side), FVector2d(0.5, Side), 4.6);
		const FOsdsRoadNetwork Roads = Build(Data, 600.0, 1);
		int32 NoRoom = 0, Apart = 0;
		for (const FOsdsCrossing& C : Roads.Crossings)
		{
			if (!C.bJoin) ++Apart;
			else if (C.Why == EOsdsCrossWhy::NoRoom) ++NoRoom;
		}
		TestTrue(TEXT("two halves, no room: both join"), NoRoom == 2 && Apart == 0);
		TestTrue(TEXT("... and nothing is left raised"), SteepestAdded(Roads) == 0.0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCrossingLevels, "OSDS.World.Crossings.HelperLevels", OsdsCrossingsTest::Flags)
bool FOsdsCrossingLevels::RunTest(const FString& Parameters)
{
	FOsdsTileData Data;
	FString Error;
	const TCHAR* Json = TEXT("{\"id\":[1,2],\"grid\":1,\"h\":[0,0,0,0],\"roads\":[[\"minor\",0,\"\",[[0,0],[1,1]],8],[\"motorway\",1,\"\",[[0,1],[1,0]],11.4],[\"minor\",0,\"\",[[0,0.5],[1,0.5]],8,\"\",\"bridge\"]],\"road_levels\":[[1,0,1],[2,3,0],[9,1,0]]}");
	if (!TestTrue(TEXT("the tile parses"), OsdsTileData::Parse(Json, Data, Error)) || !TestEqual(TEXT("three roads"), Data.Roads.Num(), 3)) return false;
	TestTrue(TEXT("a road with nothing said"), Data.Roads[0].Level == 0 && !Data.Roads[0].bFreeway);
	TestTrue(TEXT("a freeway"), Data.Roads[1].Level == 0 && Data.Roads[1].bFreeway);
	TestTrue(TEXT("a layer 3 bridge"), Data.Roads[2].Level == 3 && Data.Roads[2].bBridge);
	return true;
}

#endif
