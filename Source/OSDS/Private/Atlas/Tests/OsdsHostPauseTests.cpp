// Copyright OSDS contributors. All Rights Reserved.

#include "Atlas/OsdsHostPause.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Knowledge/OsdsPlaceFacts.h"
#include "Knowledge/OsdsPlaceFactsCommandlet.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "World/OsdsGroundSkin.h"
#include "World/OsdsRoadMemory.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	TArray<uint8> BodyBytes(const char* Text)
	{
		return TArray<uint8>(reinterpret_cast<const uint8*>(Text), FCStringAnsi::Strlen(Text));
	}
}

// No network: the answers are made up here, and the hosts of the first test do not exist (.invalid).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsHostPauseTest, "OSDS.Atlas.HostPause",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsHostPauseTest::RunTest(const FString& Parameters)
{
	using namespace OsdsHostPause;
	TestEqual(TEXT("the host of an address"), HostOf(TEXT("https://Maps.Example.invalid:443/a/b?c=https://other/")), FString(TEXT("maps.example.invalid")));

	// Retry-After: seconds, a date, or nothing useful.
	const FDateTime Now(2026, 12, 21, 12, 0, 0);
	TestEqual(TEXT("seconds"), RetryAfterSeconds(TEXT(" 120 "), Now), 120.0);
	TestEqual(TEXT("a date"), RetryAfterSeconds(TEXT("Mon, 21 Dec 2026 12:05:00 GMT"), Now), 300.0, 0.01);
	TestEqual(TEXT("a date gone by"), RetryAfterSeconds(TEXT("Mon, 21 Dec 2026 11:00:00 GMT"), Now), 0.0);
	TestTrue(TEXT("none"), RetryAfterSeconds(FString(), Now) < 0.0);
	TestTrue(TEXT("nonsense"), RetryAfterSeconds(TEXT("-5 soon"), Now) < 0.0);

	// The wait: as told, a minute when not told, longer each time, never without end.
	TestEqual(TEXT("as told"), WaitSeconds(1, 120.0, 0.0), 120.0);
	TestEqual(TEXT("not told"), WaitSeconds(1, -1.0, 0.0), 60.0);
	TestEqual(TEXT("the third time"), WaitSeconds(3, -1.0, 0.0), 240.0);
	TestEqual(TEXT("told 0 s again and again"), WaitSeconds(4, 0.0, 0.0), 120.0);
	TestEqual(TEXT("an hour at most of our own"), WaitSeconds(50, -1.0, 0.0), 3600.0);
	TestEqual(TEXT("6 hours at most when told"), WaitSeconds(1, 1.0e9, 0.0), 6.0 * 3600.0);
	TestEqual(TEXT("spread out, never sooner"), WaitSeconds(1, 120.0, 1.0), 150.0);

	// ArcGIS reports it with code 200 too.
	TestEqual(TEXT("429 inside a 200"), RefusalCode(200, BodyBytes("{\"error\":{\"code\":429,\"message\":\"Too many requests\"}}")), 429);
	TestEqual(TEXT("another error"), RefusalCode(200, BodyBytes("{\"error\":{\"code\":400}}")), 0);
	TestEqual(TEXT("an answer"), RefusalCode(200, BodyBytes("{\"features\":[]}")), 0);
	TestEqual(TEXT("a server error is not a refusal"), RefusalCode(500, {}), 0);

	const FString A = TEXT("https://a.invalid/one"), A2 = TEXT("https://a.invalid/two"), B = TEXT("https://b.invalid/one");
	Forget(A);
	Forget(B);
	TestTrue(TEXT("refused"), Heard(A, 429, TEXT("100"), {}));
	TestTrue(TEXT("the whole host waits"), IsPaused(A2));
	TestFalse(TEXT("another host does not"), IsPaused(B));
	TestTrue(TEXT("a second refusal from the same moment"), Heard(A2, 503, TEXT("100"), {}));
	TestTrue(TEXT("is not a longer wait"), SecondsLeft(A) <= 125.0);
	TestFalse(TEXT("a late answer"), Heard(A, 200, FString(), {}));
	TestTrue(TEXT("does not end the pause"), IsPaused(A));
	SkipSeconds(126.0);
	TestFalse(TEXT("over"), IsPaused(A));
	Heard(A, 429, FString(), {});
	TestTrue(TEXT("the second in a row waits two minutes"), SecondsLeft(A) > 119.0);
	SkipSeconds(151.0);
	Heard(A, 200, FString(), {});
	Heard(A, 429, FString(), {});
	TestTrue(TEXT("a good answer starts the count again"), SecondsLeft(A) <= 75.0);
	TestFalse(TEXT("no answer at all is no refusal"), Heard(B, nullptr));
	TestTrue(TEXT("a local model says no"), Heard(TEXT("http://127.0.0.1:11434/api/chat"), 503, FString(), {}));
	TestFalse(TEXT("but is never paused"), IsPaused(TEXT("http://127.0.0.1:11434/api/chat")));
	Forget(A);
	// Two minutes by the host's clock, which is 25 years behind this PC's.
	Heard(A, 503, TEXT("Mon, 01 Jan 2001 12:02:00 GMT"), {}, TEXT("Mon, 01 Jan 2001 12:00:00 GMT"));
	TestTrue(TEXT("a date is read by the host's own clock"), SecondsLeft(A) > 119.0 && SecondsLeft(A) <= 150.0);
	Forget(A);
	Heard(A, 503, TEXT("Mon, 01 Jan 2001 12:02:00 GMT"), {}, TEXT("no date"));
	TestTrue(TEXT("without one, by this PC's"), SecondsLeft(A) > 14.0 && SecondsLeft(A) <= 18.75);
	Forget(A);
	return true;
}

// The tiles build on, at once, while the services wait. Nothing is sent: requests are held, or the host is paused.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsHostPauseWorldTest, "OSDS.Atlas.HostPauseWorld",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsHostPauseWorldTest::RunTest(const FString& Parameters)
{
	const FString Dir = FPaths::Combine(FPaths::AutomationTransientDir(), TEXT("NoAnswers"));
	const FIntPoint Tile(15860, 24510);

	const FString Roads = OsdsRoadMemory::Url(Tile);
	OsdsHostPause::Heard(Roads, 429, TEXT("60"), {});
	const auto Memory = OsdsRoadMemory::Begin(Tile, Dir);
	if (TestTrue(TEXT("a road job"), Memory.IsValid()))
	{
		TArray<OsdsRoadMemory::FRecord> Records;
		const double Start = FPlatformTime::Seconds();
		TestFalse(TEXT("no records in the pause"), OsdsRoadMemory::Finish(*Memory, 3.0, Records));
		TestTrue(TEXT("and no waiting for them"), FPlatformTime::Seconds() - Start < 1.0);
	}
	OsdsHostPause::Forget(Roads);

	OsdsGroundSkin::HoldRequests(true);
	const auto Skin = OsdsGroundSkin::Begin(Tile, Dir);
	if (TestTrue(TEXT("a photo job"), Skin.IsValid()))
	{
		const FString First = OsdsGroundSkin::ServiceUrl(0), Second = OsdsGroundSkin::ServiceUrl(1);
		OsdsHostPause::Forget(First);
		OsdsHostPause::Forget(Second);
		for (int32 i = 0; i < 5; ++i) OsdsGroundSkin::Answered(Skin, 1, false, true);
		TestFalse(TEXT("a refusal is not the tile's fault"), OsdsGroundSkin::IsDone(*Skin));
		OsdsHostPause::Heard(First, 503, TEXT("60"), {});
		TestTrue(TEXT("the other service can still give it"), OsdsGroundSkin::CanCome(*Skin));
		TestFalse(TEXT("so the basemap is not sharpened"), OsdsGroundSkin::GoesWithout(*Skin));
		OsdsHostPause::Heard(Second, 429, TEXT("60"), {});
		TestFalse(TEXT("both wait: no picture for now"), OsdsGroundSkin::CanCome(*Skin));
		TestTrue(TEXT("so the basemap is sharpened"), OsdsGroundSkin::GoesWithout(*Skin));
		TArray<FColor> Pixels;
		int32 W = 0, H = 0;
		const double Start = FPlatformTime::Seconds();
		TestEqual(TEXT("the build goes on without"), OsdsGroundSkin::Finish(*Skin, 3.0, Pixels, W, H), 0);
		TestTrue(TEXT("at once"), FPlatformTime::Seconds() - Start < 1.0);
		OsdsHostPause::SkipSeconds(76.0);
		TestTrue(TEXT("and it can come after the pause"), OsdsGroundSkin::CanCome(*Skin));
		OsdsHostPause::Forget(First);
		OsdsHostPause::Forget(Second);
	}
	OsdsGroundSkin::Want({}, Dir);
	OsdsGroundSkin::HoldRequests(false);
	return true;
}

// The bake in a long pause: the tile's file stays as it is, and no time is slept away. Both hosts are paused, so nothing can be sent.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsHostPauseBakeTest, "OSDS.Atlas.HostPauseBake",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOsdsHostPauseBakeTest::RunTest(const FString& Parameters)
{
	const FString Path = OsdsPlaceFacts::BundledPath(FIntPoint(18178, 27905));
	FString Before, After;
	if (!TestTrue(TEXT("a bundled tile"), FFileHelper::LoadFileToString(Before, *Path))) return false;
	const TCHAR* Variable = TEXT("OSDS_OVERPASS_URL");
	const FString Server = TEXT("https://overpass.invalid/api/interpreter"), Wikidata = OsdsPlaceFacts::WikidataUrl(FString());
	const FString OldServer = FPlatformMisc::GetEnvironmentVariable(Variable);
	FPlatformMisc::SetEnvironmentVar(Variable, *Server);
	OsdsHostPause::Heard(Server, 429, TEXT("3600"), {});
	OsdsHostPause::Heard(Wikidata, 429, TEXT("3600"), {});
	AddExpectedMessage(TEXT("asked for a long pause"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
	AddExpectedMessage(TEXT("the file is kept as it is"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
	const double Start = FPlatformTime::Seconds();
	TestEqual(TEXT("the bake says it is not complete"), NewObject<UOsdsPlaceFactsCommandlet>()->Main(TEXT("-Tiles=18178_27905 -All")), 1);
	TestTrue(TEXT("at once"), FPlatformTime::Seconds() - Start < 4.0);
	OsdsHostPause::Forget(Server);
	OsdsHostPause::Forget(Wikidata);
	FPlatformMisc::SetEnvironmentVar(Variable, *OldServer);
	TestTrue(TEXT("the file is still there"), FFileHelper::LoadFileToString(After, *Path));
	TestTrue(TEXT("and unchanged"), After == Before);
	return true;
}

#endif
