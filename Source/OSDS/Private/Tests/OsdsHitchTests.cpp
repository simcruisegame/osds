// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Dom/JsonValue.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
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

// 4.4: a freeze says its cause in one short text, and what was loaded in it; the ledger keeps the longest of each phase.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsHitchCauseTest, "OSDS.World.Hitch.TheLongestFreezeHasACause",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsHitchCauseTest::RunTest(const FString&)
{
	OsdsHitch::Reset();
	OsdsHitch::Note(TEXT("tree model"), 600.0);
	OsdsHitch::Note(TEXT("hud"), 3.0);
	OsdsHitch::NoteLoad(TEXT("/Game/Carla/SM_Oak"));
	OsdsHitch::NoteLoad(TEXT("/Game/Carla/T_Bark"));
	TestTrue(TEXT("a short frame has no cause"), OsdsHitch::Cause(16.0).IsEmpty());
	const FString Cause = OsdsHitch::Cause(800.0);
	AddInfo(Cause);
	TestTrue(TEXT("the largest part first"), Cause.StartsWith(TEXT("tree model 600 ms; not named 197 ms")));
	TestFalse(TEXT("nothing small"), Cause.Contains(TEXT("hud")));
	TestTrue(TEXT("what it loaded, with the first name"), Cause.EndsWith(TEXT("2 packages, the first /Game/Carla/SM_Oak")));
	const FString Line = OsdsHitch::Line(800.0);
	TestTrue(TEXT("the log line has the packages too"), Line.Contains(TEXT("2 packages, the first /Game/Carla/SM_Oak;")));
	TestTrue(TEXT("and still ends with the rest"), Line.EndsWith(TEXT("not named 197.0 ms")));
	OsdsHitch::Reset();
	TestTrue(TEXT("nothing named says so"), OsdsHitch::Cause(300.0).StartsWith(TEXT("not named 300 ms")));
	TestFalse(TEXT("the packages are of one frame only"), OsdsHitch::Cause(300.0).Contains(TEXT("packages")));

	// The switch: off, the line is 4.3's and no frame has a cause; on again, both are back.
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Start.FreezeLog"));
	if (TestNotNull(TEXT("the switch"), Switch))
	{
		const int32 Was = Switch->GetInt();
		for (const bool bOn : { false, true })
		{
			Switch->SetWithCurrentPriority(bOn ? 1 : 0);
			OsdsHitch::Reset();
			OsdsHitch::Note(TEXT("tree model"), 600.0);
			OsdsHitch::NoteLoad(TEXT("/Game/Carla/SM_Oak"));
			const FString Text = OsdsHitch::Line(800.0);
			TestTrue(TEXT("the HITCH line stays"), Text.StartsWith(TEXT("HITCH frame 800.0 ms: tree model 600.0 ms;")) && Text.EndsWith(TEXT("not named 200.0 ms")));
			TestEqual(TEXT("the packages in it"), Text.Contains(TEXT("packages")), bOn);
			TestEqual(TEXT("a cause"), !OsdsHitch::Cause(800.0).IsEmpty(), bOn);
		}
		Switch->SetWithCurrentPriority(Was);
		OsdsHitch::Reset();
	}

	OsdsHitch::FLedger Ledger;
	Ledger.Record(OsdsHitch::EPhase::Off, 9000.0, TEXT("the editor"));
	Ledger.Record(OsdsHitch::EPhase::Loading, 3530.0, TEXT("tree model 2100 ms"));
	Ledger.Record(OsdsHitch::EPhase::Loading, 60.0, TEXT("hud 55 ms"));
	Ledger.Record(OsdsHitch::EPhase::Driving, 16.0, FString());
	Ledger.Record(OsdsHitch::EPhase::Driving, 809.0, TEXT("a \"big\" picture"));
	Ledger.Record(OsdsHitch::EPhase::Driving, 120.0, TEXT("garbage collection 100 ms"));
	const TArray<FString> Lines = Ledger.Lines();
	if (TestEqual(TEXT("a line for each phase that had frames, none for off"), Lines.Num(), 2))
	{
		AddInfo(Lines[0]);
		AddInfo(Lines[1]);
		TestTrue(TEXT("loading: the longest with its cause"), Lines[0].StartsWith(TEXT("loading: 2 frames")) && Lines[0].EndsWith(TEXT("LONGEST 3530 ms, cause: tree model 2100 ms")));
		TestTrue(TEXT("driving: two freezes"), Lines[1].StartsWith(TEXT("driving: 3 frames")) && Lines[1].Contains(TEXT("2 over 100 ms; LONGEST 809 ms")));
	}
	TSharedPtr<FJsonValue> Json;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Ledger.Json());
	if (TestTrue(TEXT("the JSON is valid, quotes in a cause or not"), FJsonSerializer::Deserialize(Reader, Json) && Json.IsValid()))
	{
		TestEqual(TEXT("two phases in it"), Json->AsArray().Num(), 2);
	}
	return true;
}

#endif
