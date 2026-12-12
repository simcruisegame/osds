// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsVersionCheck.h"

namespace OsdsVersionCheckTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVersionNewerTest, "OSDS.UI.VersionCheck.Newer", OsdsVersionCheckTest::Flags)
bool FOsdsVersionNewerTest::RunTest(const FString&)
{
	TestTrue(TEXT("3.1.0 is newer than 3.0.0"), FOsdsVersionCheck::IsNewer(TEXT("3.1.0"), TEXT("3.0.0")));
	TestTrue(TEXT("a leading v is ignored"), FOsdsVersionCheck::IsNewer(TEXT("v3.0.1"), TEXT("3.0.0")));
	TestTrue(TEXT("numbers, not text: 3.10.0 is newer than 3.9.0"), FOsdsVersionCheck::IsNewer(TEXT("3.10.0"), TEXT("3.9.0")));
	TestTrue(TEXT("4.0 is newer than 3.9.9"), FOsdsVersionCheck::IsNewer(TEXT("4.0"), TEXT("3.9.9")));
	TestFalse(TEXT("the same version is not newer"), FOsdsVersionCheck::IsNewer(TEXT("v3.0.0"), TEXT("3.0.0")));
	TestFalse(TEXT("3.0 and 3.0.0 are the same"), FOsdsVersionCheck::IsNewer(TEXT("3.0.0"), TEXT("3.0")));
	TestFalse(TEXT("an older release is not newer"), FOsdsVersionCheck::IsNewer(TEXT("2.0.3"), TEXT("3.0.0")));
	TestFalse(TEXT("text that is no version is never newer"), FOsdsVersionCheck::IsNewer(TEXT("latest"), TEXT("3.0.0")));
	TestFalse(TEXT("an empty answer is never newer"), FOsdsVersionCheck::IsNewer(TEXT(""), TEXT("3.0.0")));
	TestFalse(TEXT("no build version: nothing is shown"), FOsdsVersionCheck::IsNewer(TEXT("3.1.0"), TEXT("")));
	TestFalse(TEXT("3..1 is no version"), FOsdsVersionCheck::IsNewer(TEXT("3..1"), TEXT("3.0.0")));
	TestFalse(TEXT("a number too long to be a version is refused"), FOsdsVersionCheck::IsNewer(TEXT("99999999999.0"), TEXT("3.0.0")));
	TestEqual(TEXT("the menu line"), FOsdsVersionCheck::MenuLine(TEXT("v3.1.0"), TEXT("3.0.0")), FString(TEXT("Version 3.1.0 is available (you have 3.0.0)")));
	TestTrue(TEXT("no line when up to date"), FOsdsVersionCheck::MenuLine(TEXT("3.0.0"), TEXT("3.0.0")).IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVersionParseLatestTest, "OSDS.UI.VersionCheck.ParseLatest", OsdsVersionCheckTest::Flags)
bool FOsdsVersionParseLatestTest::RunTest(const FString&)
{
	TestEqual(TEXT("the tag of a release"), FOsdsVersionCheck::ParseLatest(TEXT("{\"tag_name\":\"v3.1.0\",\"draft\":false,\"prerelease\":false,\"name\":\"OSDS 3.1.0\"}")), FString(TEXT("3.1.0")));
	TestTrue(TEXT("a pre-release is not offered"), FOsdsVersionCheck::ParseLatest(TEXT("{\"tag_name\":\"v3.1.0\",\"prerelease\":true}")).IsEmpty());
	TestTrue(TEXT("a draft is not offered"), FOsdsVersionCheck::ParseLatest(TEXT("{\"tag_name\":\"v3.1.0\",\"draft\":true}")).IsEmpty());
	TestTrue(TEXT("an error answer has no version"), FOsdsVersionCheck::ParseLatest(TEXT("{\"message\":\"Not Found\"}")).IsEmpty());
	TestTrue(TEXT("a tag that is no version"), FOsdsVersionCheck::ParseLatest(TEXT("{\"tag_name\":\"nightly\"}")).IsEmpty());
	TestTrue(TEXT("a page that is not JSON"), FOsdsVersionCheck::ParseLatest(TEXT("<html>busy</html>")).IsEmpty());
	TestTrue(TEXT("an empty body"), FOsdsVersionCheck::ParseLatest(TEXT("")).IsEmpty());
	TestTrue(TEXT("this build has a version"), !UOsdsVersionSubsystem::CurrentVersion().IsEmpty());
	TArray<int32> Parts;
	TestTrue(TEXT("this build's version is a version"), FOsdsVersionCheck::Parse(UOsdsVersionSubsystem::CurrentVersion(), Parts));
	return true;
}

#endif
