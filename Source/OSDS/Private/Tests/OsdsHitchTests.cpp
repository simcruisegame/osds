// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/PlatformProcess.h"
#include "World/OsdsHitch.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsHitchLineTest, "OSDS.World.Hitch.TheLineNamesWhatRan",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsHitchLineTest::RunTest(const FString&)
{
	OsdsHitch::Reset();
	OsdsHitch::Note(TEXT("tiles evicted"), 20.0, 2);
	OsdsHitch::Note(TEXT("tiles evicted"), 18.0, 1);
	OsdsHitch::Note(TEXT("tile install: collision cook"), 240.0);
	OsdsHitch::Note(TEXT("signals rebuild"), 0.2);

	// A frame at or under the limit: no line.
	TestTrue(TEXT("a 50 ms frame is not a Hitch"), OsdsHitch::Line(50.0).IsEmpty());
	TestTrue(TEXT("a 16 ms frame is not a Hitch"), OsdsHitch::Line(16.7).IsEmpty());

	// A long frame: one line, the biggest first, counts shown, small ones left out, the rest "not named".
	const FString L = OsdsHitch::Line(312.0);
	AddInfo(L);
	TestTrue(TEXT("starts with the frame time"), L.StartsWith(TEXT("HITCH frame 312.0 ms:")));
	TestTrue(TEXT("names the cook with its time"), L.Contains(TEXT("tile install: collision cook 240.0 ms;")));
	TestTrue(TEXT("adds up the evictions and counts them"), L.Contains(TEXT("tiles evicted x3 38.0 ms;")));
	TestTrue(TEXT("biggest first"), L.Find(TEXT("collision cook")) < L.Find(TEXT("tiles evicted")));
	TestFalse(TEXT("leaves out what took under 1 ms"), L.Contains(TEXT("signals rebuild")));
	TestTrue(TEXT("the rest is not named"), L.EndsWith(TEXT("not named 33.8 ms")));
	TestFalse(TEXT("one line"), L.Contains(TEXT("\n")));

	// Scopes: a scope inside another counts once.
	OsdsHitch::Reset();
	{
		OSDS_HITCH_SCOPE("outer work");
		FPlatformProcess::Sleep(0.030f);
		{
			OSDS_HITCH_SCOPE("inner work");
			FPlatformProcess::Sleep(0.040f);
		}
	}
	const FString S = OsdsHitch::Line(100.0);
	AddInfo(S);
	auto MsOf = [&S](const TCHAR* Name)
	{
		const int32 At = S.Find(Name);
		return At == INDEX_NONE ? -1.0 : FCString::Atod(*S.Mid(At + FCString::Strlen(Name)));
	};
	const double Outer = MsOf(TEXT("outer work")), Inner = MsOf(TEXT("inner work"));
	TestTrue(FString::Printf(TEXT("inner about 40 ms (%.1f)"), Inner), Inner >= 39.0 && Inner < 70.0);
	TestTrue(FString::Printf(TEXT("outer about 30 ms, without the inner (%.1f)"), Outer), Outer >= 29.0 && Outer < 60.0);
	OsdsHitch::Reset();
	return true;
}

#endif
