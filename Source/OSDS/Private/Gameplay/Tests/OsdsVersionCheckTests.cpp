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
	TestEqual(TEXT("the menu line"), FOsdsVersionCheck::MenuLine(TEXT("v3.1.0"), TEXT("3.0.0")), FString(TEXT("OSDS 3.1.0 is ready. You have 3.0.0.")));
	TestTrue(TEXT("no line when up to date"), FOsdsVersionCheck::MenuLine(TEXT("3.0.0"), TEXT("3.0.0")).IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVersionParseLatestTest, "OSDS.UI.VersionCheck.ParseLatest", OsdsVersionCheckTest::Flags)
bool FOsdsVersionParseLatestTest::RunTest(const FString&)
{
	TestEqual(TEXT("the tag of a release"), FOsdsVersionCheck::ParseLatest(TEXT("{\"tag_name\":\"v3.1.0\",\"draft\":false,\"prerelease\":false,\"name\":\"OSDS 3.1.0\"}")), FString(TEXT("3.1.0")));
	TestTrue(TEXT("a pre-release is not offered"), FOsdsVersionCheck::ParseLatest(TEXT("{\"tag_name\":\"v3.1.0\",\"prerelease\":true}")).IsEmpty());
	TestTrue(TEXT("a pre-release by its name is not offered either"), FOsdsVersionCheck::ParseLatest(TEXT("{\"tag_name\":\"v3.1.0-rc1\",\"prerelease\":false}")).IsEmpty());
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVersionPageTest, "OSDS.UI.VersionCheck.OnlyTheProjectsPagesOpen", OsdsVersionCheckTest::Flags)
bool FOsdsVersionPageTest::RunTest(const FString& Parameters)
{
	TestTrue(TEXT("a release page of the project"), FOsdsVersionCheck::IsReleasePage(TEXT("https://github.com/simcruisegame/osds/releases/tag/v3.2.0")));
	TestTrue(TEXT("the fixed latest page"), FOsdsVersionCheck::IsReleasePage(FOsdsVersionCheck::LatestPage()));
	TestFalse(TEXT("http is refused"), FOsdsVersionCheck::IsReleasePage(TEXT("http://github.com/simcruisegame/osds/releases/tag/v3.2.0")));
	TestFalse(TEXT("another repository"), FOsdsVersionCheck::IsReleasePage(TEXT("https://github.com/someone/osds/releases/tag/v3.2.0")));
	TestFalse(TEXT("a look-alike repository name"), FOsdsVersionCheck::IsReleasePage(TEXT("https://github.com/simcruisegame/osds-fake/releases")));
	TestFalse(TEXT("a look-alike host"), FOsdsVersionCheck::IsReleasePage(TEXT("https://github.com.example.org/simcruisegame/osds/")));
	TestFalse(TEXT("a user part before another host"), FOsdsVersionCheck::IsReleasePage(TEXT("https://github.com/simcruisegame/osds/@example.org/x")));
	TestFalse(TEXT("a path that climbs out"), FOsdsVersionCheck::IsReleasePage(TEXT("https://github.com/simcruisegame/osds/../../someone/else")));
	for (const TCHAR* Bad : {
		TEXT("https://github.com/simcruisegame/osds/%2e%2e/%2e%2e/evil/repo/releases/download/v9/x.exe"), TEXT("https://github.com/simcruisegame/osds/releases/tag/.%2e/x"),
		TEXT("https://github.com/simcruisegame/osds/releases/tag/v3.2.0/%2e%2e"), TEXT("https://github.com/simcruisegame/osds/releases/tag/v3.2.0?x=1"),
		TEXT("https://github.com/simcruisegame/osds/releases/tag/v3.2.0#x"), TEXT("https://github.com/simcruisegame/osds/files/1/x.exe"),
		TEXT("https://github.com/simcruisegame/osds/releases/download/v3.2.0/x.exe"), TEXT("https://github.com/simcruisegame/osds/releases/tag/v"),
		TEXT("https://github.com/simcruisegame/osds/") })
	{
		TestFalse(FString::Printf(TEXT("not a release page: %s"), Bad), FOsdsVersionCheck::IsReleasePage(Bad));
	}
	TestFalse(TEXT("a second command after a space"), FOsdsVersionCheck::IsReleasePage(TEXT("https://github.com/simcruisegame/osds/ calc.exe")));
	TestFalse(TEXT("a quote"), FOsdsVersionCheck::IsReleasePage(TEXT("https://github.com/simcruisegame/osds/\" & calc")));
	TestFalse(TEXT("a file"), FOsdsVersionCheck::IsReleasePage(TEXT("file:///C:/Windows/System32/calc.exe")));
	TestFalse(TEXT("empty"), FOsdsVersionCheck::IsReleasePage(TEXT("")));
	TestEqual(TEXT("the page of an answer"), FOsdsVersionCheck::ParseReleasePage(TEXT("{\"tag_name\":\"v3.2.0\",\"html_url\":\"https://github.com/simcruisegame/osds/releases/tag/v3.2.0\"}")),
		FString(TEXT("https://github.com/simcruisegame/osds/releases/tag/v3.2.0")));
	TestEqual(TEXT("an address in an answer is never used"), FOsdsVersionCheck::ParseReleasePage(TEXT("{\"tag_name\":\"v3.2.0\",\"html_url\":\"https://github.com/simcruisegame/osds/%2e%2e/%2e%2e/evil/repo\"}")),
		FString(TEXT("https://github.com/simcruisegame/osds/releases/tag/v3.2.0")));
	TestTrue(TEXT("a tag of another form has no page"), FOsdsVersionCheck::ParseReleasePage(TEXT("{\"tag_name\":\"3.2.0\"}")).IsEmpty());
	TestTrue(TEXT("a tag with more than numbers is no release"), FOsdsVersionCheck::ParseLatest(TEXT("{\"tag_name\":\"v3.2.0+/../x\"}")).IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVersionAnswerTest, "OSDS.UI.VersionCheck.NoAnswerShowsNothing", OsdsVersionCheckTest::Flags)
bool FOsdsVersionAnswerTest::RunTest(const FString& Parameters)
{
	const FString Good = TEXT("{\"tag_name\":\"v3.2.0\",\"draft\":false,\"prerelease\":false,\"html_url\":\"https://github.com/simcruisegame/osds/releases/tag/v3.2.0\"}");
	FString Line = TEXT("old"), Page = TEXT("old");
	FOsdsVersionCheck::Answer(false, 0, FString(), TEXT("3.1.0"), Line, Page);
	TestTrue(TEXT("offline: no line and no page"), Line.IsEmpty() && Page.IsEmpty());
	FOsdsVersionCheck::Answer(true, 403, TEXT("{\"message\":\"API rate limit exceeded\"}"), TEXT("3.1.0"), Line, Page);
	TestTrue(TEXT("rate limit: nothing"), Line.IsEmpty() && Page.IsEmpty());
	FOsdsVersionCheck::Answer(true, 403, Good, TEXT("3.1.0"), Line, Page);
	TestTrue(TEXT("an error code with a good body: nothing"), Line.IsEmpty() && Page.IsEmpty());
	FOsdsVersionCheck::Answer(true, 200, TEXT("<html>busy</html>"), TEXT("3.1.0"), Line, Page);
	TestTrue(TEXT("not JSON: nothing"), Line.IsEmpty() && Page.IsEmpty());
	FOsdsVersionCheck::Answer(true, 200, TEXT("{\"tag_name\":\"v3.2.0-rc1\",\"prerelease\":true}"), TEXT("3.1.0"), Line, Page);
	TestTrue(TEXT("a pre-release: nothing"), Line.IsEmpty() && Page.IsEmpty());
	FOsdsVersionCheck::Answer(true, 200, Good, TEXT("3.2.0"), Line, Page);
	TestTrue(TEXT("up to date: nothing"), Line.IsEmpty() && Page.IsEmpty());
	FOsdsVersionCheck::Answer(true, 200, Good, TEXT("3.1.0"), Line, Page);
	TestEqual(TEXT("a newer release: the line"), Line, FString(TEXT("OSDS 3.2.0 is ready. You have 3.1.0.")));
	TestEqual(TEXT("a newer release: its page"), Page, FString(TEXT("https://github.com/simcruisegame/osds/releases/tag/v3.2.0")));
	FOsdsVersionCheck::Answer(true, 200, TEXT("{\"tag_name\":\"v3.2.0\",\"html_url\":\"https://example.org/get\"}"), TEXT("3.1.0"), Line, Page);
	TestEqual(TEXT("a page elsewhere: the release's own page in its place"), Page, FString(TEXT("https://github.com/simcruisegame/osds/releases/tag/v3.2.0")));
	FOsdsVersionCheck::Answer(true, 200, TEXT("{\"tag_name\":\"3.2.0\"}"), TEXT("3.1.0"), Line, Page);
	TestEqual(TEXT("a tag of another form: the project's latest page"), Page, FString(FOsdsVersionCheck::LatestPage()));
	TestTrue(TEXT("the time limit is about 5 s"), UOsdsVersionSubsystem::TimeLimitS <= 5.f);
	return true;
}

#endif
