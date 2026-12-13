// Copyright OSDS contributors. All Rights Reserved.

#include "Environment/OsdsColourLook.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsColourLookTests
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsColourLookPickTest, "OSDS.Environment.ColourLook.Pick", OsdsColourLookTests::Flags)
bool FOsdsColourLookPickTest::RunTest(const FString&)
{
	const FString Json = TEXT(R"({"classes": {
		"Csb": {"saturation": 1.2, "contrast": 1.1, "gain": [1.02, 1.0, 0.98]},
		"Csa": {"saturation": 1.0, "contrast": 1.0, "gain": [1.0, 1.0, 1.0]},
		"Dfa": {"saturation": 9.0, "contrast": 0.1, "gain": [2.0, 0.0, 1.0]}}})");
	TMap<FString, FOsdsColourLook> Looks;
	FString Error;
	TestTrue(TEXT("parses"), OsdsColourLooks::Parse(Json, Looks, Error));
	TestEqual(TEXT("three classes"), Looks.Num(), 3);

	const FOsdsColourLook Csb = OsdsColourLooks::Pick(Looks, TEXT("Csb"));
	TestEqual(TEXT("the class itself"), Csb.Saturation, 1.2f);
	// A class with no fit takes its group's mean (C: Csb and Csa).
	const FOsdsColourLook Cfa = OsdsColourLooks::Pick(Looks, TEXT("Cfa"));
	TestTrue(TEXT("group mean saturation"), FMath::IsNearlyEqual(Cfa.Saturation, 1.1f, 1e-4f));
	TestTrue(TEXT("group mean named"), Cfa.Name.StartsWith(TEXT("C ")));
	// No data for the group: neutral.
	TestTrue(TEXT("no group: neutral"), OsdsColourLooks::Pick(Looks, TEXT("Af")).IsNeutral());
	TestTrue(TEXT("unknown place: neutral"), OsdsColourLooks::Pick(Looks, FString()).IsNeutral());
	// A hand edit cannot repaint a climate: values are clamped.
	const FOsdsColourLook Dfa = OsdsColourLooks::Pick(Looks, TEXT("Dfa"));
	TestTrue(TEXT("saturation clamped"), Dfa.Saturation <= 1.4f && Dfa.Contrast >= 0.8f && Dfa.Gain.R <= 1.1f && Dfa.Gain.G >= 0.9f);
	// Strength 0 is neutral, 0.5 half way.
	TestTrue(TEXT("strength 0 neutral"), Csb.Scaled(0.0f).IsNeutral() && Csb.Scaled(0.0f).Saturation == 1.0f);
	TestTrue(TEXT("strength half"), FMath::IsNearlyEqual(Csb.Scaled(0.5f).Saturation, 1.1f, 1e-4f));
	// A "default" entry covers a group with no fit, and an unknown place.
	TMap<FString, FOsdsColourLook> WithDefault;
	TestTrue(TEXT("parses with default"), OsdsColourLooks::Parse(TEXT(R"({"classes": {"default": {"saturation": 1.1, "contrast": 1.05}, "Dfa": {"saturation": 1.2}}})"), WithDefault, Error));
	TestTrue(TEXT("no group: default"), FMath::IsNearlyEqual(OsdsColourLooks::Pick(WithDefault, TEXT("Af")).Saturation, 1.1f, 1e-4f));
	TestTrue(TEXT("unknown place: default"), FMath::IsNearlyEqual(OsdsColourLooks::Pick(WithDefault, FString()).Contrast, 1.05f, 1e-4f));
	TestTrue(TEXT("own fit wins"), FMath::IsNearlyEqual(OsdsColourLooks::Pick(WithDefault, TEXT("Dfa")).Saturation, 1.2f, 1e-4f));
	TestTrue(TEXT("default is not in the D group mean"), FMath::IsNearlyEqual(OsdsColourLooks::Pick(WithDefault, TEXT("Dfb")).Saturation, 1.2f, 1e-4f));
	// Broken files are refused.
	TestFalse(TEXT("not JSON"), OsdsColourLooks::Parse(TEXT("{"), Looks, Error));
	TestFalse(TEXT("no classes"), OsdsColourLooks::Parse(TEXT("{}"), Looks, Error));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsColourLookDataTest, "OSDS.Environment.ColourLook.BundledData", OsdsColourLookTests::Flags)
bool FOsdsColourLookDataTest::RunTest(const FString&)
{
	FString Json, Error;
	if (!FFileHelper::LoadFileToString(Json, *OsdsColourLooks::DataPath()))
	{
		AddInfo(TEXT("No data/look/looks.json: every place is neutral."));
		return true;
	}
	TMap<FString, FOsdsColourLook> Looks;
	TestTrue(FString::Printf(TEXT("data/look/looks.json parses (%s)"), *Error), OsdsColourLooks::Parse(Json, Looks, Error));
	TestTrue(TEXT("at least one class"), Looks.Num() > 0);
	return true;
}

#endif
