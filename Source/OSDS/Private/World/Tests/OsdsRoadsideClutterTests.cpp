// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "World/OsdsRoadsideClutter.h"

// The rules file (data/carla/clutter.json) parses, every rule names a source and a known kind, and the
// small pure functions behave: the setting of a cell side, and a whole count that keeps the mean.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsClutterRulesTest, "OSDS.World.RoadsideClutter.Rules",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsClutterRulesTest::RunTest(const FString& Parameters)
{
	FString Text;
	TestTrue(TEXT("data/carla/clutter.json is there"), FFileHelper::LoadFileToString(Text, *FPaths::Combine(FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()), TEXT("data"), TEXT("carla"), TEXT("clutter.json"))));
	TArray<OsdsRoadsideClutter::FRule> Rules;
	FString Error;
	TestTrue(*FString::Printf(TEXT("clutter.json parses (%s)"), *Error), OsdsRoadsideClutter::ParseRules(Text, Rules, Error));
	TestTrue(TEXT("there are rules"), Rules.Num() >= 10);
	const TSet<FString> Kinds = { TEXT("grass"), TEXT("bush"), TEXT("tree"), TEXT("rock"), TEXT("debris"), TEXT("bin"), TEXT("cone"), TEXT("barrier"),
		TEXT("works"), TEXT("yard"), TEXT("hay"), TEXT("pole"), TEXT("fence"), TEXT("leaves") };
	TSet<FString> Ids;
	for (const OsdsRoadsideClutter::FRule& R : Rules)
	{
		TestTrue(*FString::Printf(TEXT("rule %s: a kind the catalogue knows"), *R.Id), Kinds.Contains(R.Kind));
		TestTrue(*FString::Printf(TEXT("rule %s: its id is unique"), *R.Id), !Ids.Contains(R.Id));
		Ids.Add(R.Id);
		TestTrue(*FString::Printf(TEXT("rule %s: a source or an (estimate)"), *R.Id), R.Source.Contains(TEXT("(estimate)")) || R.Source.Contains(TEXT("http")) || R.Source.Contains(TEXT("mapped")));
	}

	// A rule without a source is refused.
	TArray<OsdsRoadsideClutter::FRule> Bad;
	TestFalse(TEXT("a rule with no source is refused"), OsdsRoadsideClutter::ParseRules(
		TEXT("{\"rules\":[{\"id\":\"x\",\"setting\":\"city\",\"kind\":\"bin\",\"per_100m\":1.0}]}"), Bad, Error));
	TestFalse(TEXT("a bad setting is refused"), OsdsRoadsideClutter::ParseRules(
		TEXT("{\"rules\":[{\"id\":\"x\",\"setting\":\"moon\",\"kind\":\"bin\",\"per_100m\":1.0,\"source\":\"(estimate)\"}]}"), Bad, Error));

	// The count keeps the mean: 0.3 expected is one in 30 % of draws, 2.4 is two or three.
	int32 Total = 0;
	for (int32 i = 0; i < 1000; ++i) Total += OsdsRoadsideClutter::CountFor(0.3, (i + 0.5) / 1000.0);
	TestEqual(TEXT("0.3 expected over 1000 even draws"), Total, 300);
	TestEqual(TEXT("2.4 expected with a low draw"), OsdsRoadsideClutter::CountFor(2.4, 0.1), 3);
	TestEqual(TEXT("2.4 expected with a high draw"), OsdsRoadsideClutter::CountFor(2.4, 0.9), 2);
	TestEqual(TEXT("nothing expected, nothing placed"), OsdsRoadsideClutter::CountFor(0.0, 0.0), 0);

	// The setting of a cell side.
	FOsdsCellSide Side;
	Side.Edge = 0;
	TestTrue(TEXT("a rural shoulder is Rural"), OsdsRoadsideClutter::SettingOf(Side) == OsdsRoadsideClutter::ESetting::Rural);
	Side.Edge = 2;
	Side.LandUse = FName(TEXT("commercial"));
	TestTrue(TEXT("a kerb on commercial land is City"), OsdsRoadsideClutter::SettingOf(Side) == OsdsRoadsideClutter::ESetting::City);
	Side.LandUse = FName(TEXT("residential"));
	TestTrue(TEXT("a kerb on residential land is Suburb"), OsdsRoadsideClutter::SettingOf(Side) == OsdsRoadsideClutter::ESetting::Suburb);
	Side.Edge = 1;
	Side.LandUse = FName(TEXT("built"));
	TestTrue(TEXT("a town edge on built land is City"), OsdsRoadsideClutter::SettingOf(Side) == OsdsRoadsideClutter::ESetting::City);
	return true;
}

#endif
