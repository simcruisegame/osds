// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "World/OsdsFreezes.h"
#include "World/OsdsHitch.h"
#include "World/OsdsMemoryLine.h"

namespace
{
	constexpr EAutomationTestFlags FreezeTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;

	/** A freeze that waited after the world's tick: 800 ms, 750 of them after it. */
	OsdsFreezes::FFreeze Waited(double Game, double Render, double Rhi, double Gpu)
	{
		OsdsFreezes::FFreeze Freeze;
		Freeze.Phase = OsdsHitch::EPhase::Driving;
		Freeze.FrameMs = 800.0;
		Freeze.AfterTickMs = 750.0;
		Freeze.SetLargest(OsdsFreezes::AfterTickPart);
		Freeze.SeeThreads(Game, Render, Rhi, Gpu);
		return Freeze;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsFreezeRingTest, "OSDS.World.Freezes.TheRingKeepsTheNewest", FreezeTestFlags)
bool FOsdsFreezeRingTest::RunTest(const FString&)
{
	OsdsFreezes::FRing Ring;
	TestEqual(TEXT("empty"), Ring.Copy().Num(), 0);
	for (int32 I = 0; I < 40; ++I)
	{
		OsdsFreezes::FFreeze Freeze;
		Freeze.FrameMs = 100.0 + I;
		Ring.Add(MoveTemp(Freeze));
		TestEqual(TEXT("the last one is the newest"), Ring.At(Ring.Num() - 1).FrameMs, 100.0 + I);
	}
	const TArray<OsdsFreezes::FFreeze> Kept = Ring.Copy();
	if (TestEqual(TEXT("32 are kept"), Kept.Num(), 32))
	{
		TestEqual(TEXT("the oldest one kept"), Kept[0].FrameMs, 108.0);
		TestEqual(TEXT("the newest one"), Kept[31].FrameMs, 139.0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsFreezeCauseTest, "OSDS.World.Freezes.MadeUpFreezesGetTheRightCause", FreezeTestFlags)
bool FOsdsFreezeCauseTest::RunTest(const FString&)
{
	using OsdsFreezes::EHolder;
	auto Holds = [this](const TCHAR* What, const OsdsFreezes::FFreeze& Freeze, EHolder Who, bool bCause)
	{
		TestEqual(What, FString(OsdsFreezes::Name(Freeze.Holder())), FString(OsdsFreezes::Name(Who)));
		TestEqual(FString::Printf(TEXT("%s: a cause"), What), Freeze.HasCause(), bCause);
		TestEqual(FString::Printf(TEXT("%s: the line says so"), What), !Freeze.Text().Contains(TEXT("NO CAUSE")), bCause);
	};
	Holds(TEXT("the graphics card"), Waited(50.0, 12.0, 20.0, 700.0), EHolder::GraphicsCard, true);
	Holds(TEXT("the render thread"), Waited(50.0, 690.0, 20.0, 18.0), EHolder::RenderThread, true);
	Holds(TEXT("the RHI thread"), Waited(50.0, 30.0, 640.0, 18.0), EHolder::RhiThread, true);
	Holds(TEXT("the RHI thread as long as the card: the card"), Waited(50.0, 30.0, 700.0, 700.0), EHolder::GraphicsCard, true);
	Holds(TEXT("nobody worked for half of it"), Waited(50.0, 200.0, 200.0, 200.0), EHolder::Unknown, false);
	Holds(TEXT("no clock gave a number"), Waited(0.0, 0.0, 0.0, 0.0), EHolder::Unknown, false);
	Holds(TEXT("the game thread after the tick: known who, not what"), Waited(790.0, 20.0, 20.0, 18.0), EHolder::GameThread, false);

	// The times of a long frame come one to three frames late: the largest seen counts.
	OsdsFreezes::FFreeze Late = Waited(50.0, 10.0, 10.0, 18.0);
	Holds(TEXT("at the frame's end"), Late, EHolder::Unknown, false);
	Late.SeeThreads(50.0, 10.0, 10.0, 720.0);
	Late.SeeThreads(9.0, 9.0, 9.0, 19.0);
	Holds(TEXT("two frames later"), Late, EHolder::GraphicsCard, true);

	OsdsFreezes::FFreeze Named;
	Named.FrameMs = 700.0;
	Named.SetLargest(TEXT("tree model"));
	Named.Cause = TEXT("tree model 600 ms");
	Named.SeeThreads(690.0, 700.0, 0.0, 0.0);
	Holds(TEXT("a scope with a name"), Named, EHolder::GameThread, true);
	for (const TCHAR* Part : { OsdsFreezes::InTickPart, OsdsFreezes::BeforeTickPart, OsdsFreezes::NotNamedPart })
	{
		Named.SetLargest(Part);
		Holds(Part, Named, EHolder::GameThread, false);
	}
	// The frame's own parts, as OsdsHitch hands them over: a name that OsdsHitch prints must not pass for a cause.
	OsdsHitch::Reset();
	TestTrue(TEXT("a frame with no notes is the not-named part"), OsdsHitch::Cause(300.0).StartsWith(OsdsFreezes::NotNamedPart));
	OsdsHitch::NoteLoad(TEXT("C:/Users/Some Name/cars/mine.glb"));
	TestFalse(TEXT("no player's folder in the log's cause"), OsdsHitch::Cause(300.0).Contains(TEXT("Some Name")));
	TestFalse(TEXT("nor in the HITCH line"), OsdsHitch::Line(300.0).Contains(TEXT("Some Name")));
	OsdsHitch::Reset();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsFreezeShotTest, "OSDS.World.Freezes.OurOwnScreenshotIsLeftOut", FreezeTestFlags)
bool FOsdsFreezeShotTest::RunTest(const FString&)
{
	OsdsHitch::FLedger Ledger;
	Ledger.Record(OsdsHitch::EPhase::Driving, 861.0, TEXT("our own screenshot 800 ms"), true);
	Ledger.Record(OsdsHitch::EPhase::Driving, 120.0, TEXT("garbage collection 100 ms"));
	const OsdsHitch::FLedger::FPhase& Driving = Ledger.Phases[static_cast<int32>(OsdsHitch::EPhase::Driving)];
	TestEqual(TEXT("both are frames"), Driving.Frames, 2);
	TestEqual(TEXT("one freeze"), Driving.Freezes, 1);
	TestEqual(TEXT("the longest is not the screenshot"), Driving.LongestMs, 120.0);
	const TArray<FString> Lines = Ledger.Lines();
	TestTrue(TEXT("the line says one was left out"), Lines.Num() == 1 && Lines[0].Contains(TEXT("1 of our own screenshots left out")));

	OsdsFreezes::FFreeze Shot = Waited(50.0, 0.0, 0.0, 0.0);
	Shot.SetLargest(OsdsFreezes::OwnShotPart);
	TestTrue(TEXT("it comes after the tick and has no scope of its own"), Shot.bAfterTick && !Shot.bNamed);
	Shot.bScreenshot = Shot.bOwnShot = true;
	TestTrue(TEXT("a screenshot is a cause"), Shot.HasCause());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsFreezeFileTest, "OSDS.World.Freezes.TheFileReadsBack", FreezeTestFlags)
bool FOsdsFreezeFileTest::RunTest(const FString&)
{
	const OsdsFreezes::FAbout About{ TEXT("4.4.0"), TEXT("Ultra"), TEXT("A \"card\"") };
	OsdsFreezes::FFreeze Freeze = Waited(50.0, 12.0, 20.0, 700.0);
	Freeze.Run = TEXT("2026-12-23T08:00:00.000Z");
	Freeze.Drive = 2;
	Freeze.SpeedKmh = 88.0;
	Freeze.TilesInWork = 3;
	Freeze.Cause = TEXT("a \"big\" \\ picture\n700 ms");
	Freeze.Loads = 4;
	Freeze.LastLoad = TEXT("/Game/Carla/SM_Oak");
	Freeze.bGarbage = true;
	Freeze.ShadersLeft = 7;
	Freeze.VideoStepMb = 257.0;
	const FString Text = OsdsFreezes::Json(About, MakeArrayView(&Freeze, 1));
	AddInfo(Text);
	TArray<OsdsFreezes::FFreeze> Back;
	if (TestTrue(TEXT("it reads back"), OsdsFreezes::FromJson(Text, About.Build, Back)) && TestEqual(TEXT("one freeze"), Back.Num(), 1))
	{
		const OsdsFreezes::FFreeze& B = Back[0];
		TestEqual(TEXT("run"), B.Run, Freeze.Run);
		TestEqual(TEXT("drive"), B.Drive, 2);
		TestTrue(TEXT("phase"), B.Phase == OsdsHitch::EPhase::Driving);
		TestEqual(TEXT("length"), B.FrameMs, 800.0);
		TestEqual(TEXT("speed"), B.SpeedKmh, 88.0);
		TestEqual(TEXT("tiles"), B.TilesInWork, 3);
		TestEqual(TEXT("graphics card"), B.GpuMs, 700.0);
		TestTrue(TEXT("the same holder and verdict"), B.Holder() == Freeze.Holder() && B.HasCause());
		TestTrue(TEXT("the video memory's step"), B.VideoStepMb.IsSet() && B.VideoStepMb.GetValue() == 257.0);
		TestFalse(TEXT("a step that is not known stays not known, not 0"), B.RamStepMb.IsSet());
		TestTrue(TEXT("the rest"), B.bGarbage && !B.bFlush && B.Loads == 4 && B.LastLoad == Freeze.LastLoad && B.ShadersLeft == 7);
	}
	TestFalse(TEXT("another version is ignored"), OsdsFreezes::FromJson(Text.Replace(TEXT("\"version\": 1"), TEXT("\"version\": 2")), About.Build, Back) || Back.Num() > 0);
	TestFalse(TEXT("another build is ignored"), OsdsFreezes::FromJson(Text, TEXT("4.3.0"), Back) || Back.Num() > 0);
	TestFalse(TEXT("half a file is ignored"), OsdsFreezes::FromJson(Text.Left(Text.Len() / 2), About.Build, Back) || Back.Num() > 0);

	// 32 of the longest kind, in letters of three bytes each.
	TArray<OsdsFreezes::FFreeze> Many;
	Freeze.Cause = FString::ChrN(5000, TCHAR(0x6F22));
	Freeze.LastLoad = FString::ChrN(5000, TCHAR(0x6F22));
	for (int32 I = 0; I < 40; ++I) Many.Add(Freeze);
	const FString Big = OsdsFreezes::Json(About, Many);
	const int32 Bytes = FTCHARToUTF8(*Big).Length();
	TestTrue(FString::Printf(TEXT("at most 64 KB (%d)"), Bytes), Bytes <= OsdsFreezes::MaxBytes);
	TestTrue(TEXT("still a whole file, 32 at most"), OsdsFreezes::FromJson(Big, About.Build, Back) && Back.Num() > 0 && Back.Num() <= 32);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsFreezePrivacyTest, "OSDS.World.Freezes.NothingOfThePlayerInTheFile", FreezeTestFlags)
bool FOsdsFreezePrivacyTest::RunTest(const FString&)
{
	TestEqual(TEXT("a package keeps its name"), OsdsFreezes::SafeName(TEXT("/Game/Carla/SM_Oak")), FString(TEXT("/Game/Carla/SM_Oak")));
	TestTrue(TEXT("nothing stays nothing"), OsdsFreezes::SafeName(FString()).IsEmpty());
	const FString Inside = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	TestEqual(TEXT("a file of the game: the part inside its folder"), OsdsFreezes::SafeName(Inside + TEXT("Content/World/Oak.uasset")), FString(TEXT("Content/World/Oak.uasset")));
	TestEqual(TEXT("a saved file may name a place"), OsdsFreezes::SafeName(Inside + TEXT("Saved/OSDS/Places/some town.json")), FString(TEXT("a saved file")));
	for (const TCHAR* Path : { TEXT("C:/Users/Some Name/cars/mine.glb"), TEXT("C:\\Users\\Some Name\\cars\\mine.glb"), TEXT("\\\\server\\Some Name\\mine.glb"),
		TEXT("/home/Some Name/mine.glb"), TEXT("/Users/Some Name/mine.glb"), TEXT("Some Name.glb") })
	{
		TestFalse(FString::Printf(TEXT("no name from %s"), Path), OsdsFreezes::SafeName(Path).Contains(TEXT("Some Name")));
	}
	// The file has no field for a place.
	const OsdsFreezes::FFreeze Freeze;
	const FString Text = OsdsFreezes::Json(OsdsFreezes::FAbout(), MakeArrayView(&Freeze, 1));
	for (const TCHAR* Field : { TEXT("\"place\""), TEXT("\"tile\""), TEXT("\"lat\""), TEXT("\"lon\""), TEXT("\"title\"") }) TestFalse(Field, Text.Contains(Field));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsFreezeWriterTest, "OSDS.World.Freezes.TheWriterIsCareful", FreezeTestFlags)
bool FOsdsFreezeWriterTest::RunTest(const FString&)
{
	const FString Dir = FPaths::Combine(FPaths::AutomationTransientDir(), TEXT("Freezes"));
	IFileManager& Files = IFileManager::Get();
	Files.DeleteDirectory(*Dir, false, true);
	const FString File = FPaths::Combine(Dir, TEXT("freezes.json"));
	const OsdsFreezes::FAbout About{ TEXT("4.4.0"), TEXT("High"), TEXT("card") };
	auto Make = [](const TCHAR* Run, double Ms)
	{
		OsdsFreezes::FFreeze Freeze;
		Freeze.Run = Run;
		Freeze.FrameMs = Ms;
		return TArray<OsdsFreezes::FFreeze>{ Freeze };
	};
	auto Read = [&]()
	{
		FString Text;
		TArray<OsdsFreezes::FFreeze> Out;
		FFileHelper::LoadFileToString(Text, *File);
		OsdsFreezes::FromJson(Text, About.Build, Out);
		return Out;
	};
	OsdsFreezes::FWriter First;
	TestTrue(TEXT("the first run writes"), First.Save(File, About, Make(TEXT("one"), 110.0), TEXT("one"), 1));
	OsdsFreezes::FWriter Second;
	TestTrue(TEXT("the second run writes"), Second.Save(File, About, Make(TEXT("two"), 220.0), TEXT("two"), 2));
	TestTrue(TEXT("a slow worker with an older number"), Second.Save(File, About, Make(TEXT("two"), 999.0), TEXT("two"), 1));
	TestTrue(TEXT("the second run again, newer"), Second.Save(File, About, Make(TEXT("two"), 330.0), TEXT("two"), 3));
	const TArray<OsdsFreezes::FFreeze> All = Read();
	if (TestEqual(TEXT("one of each run"), All.Num(), 2))
	{
		TestEqual(TEXT("the earlier run's stays"), All[0].FrameMs, 110.0);
		TestEqual(TEXT("ours is the newest"), All[1].FrameMs, 330.0);
	}
	TArray<FString> Left;
	Files.FindFiles(Left, *FPaths::Combine(Dir, TEXT("*.tmp")), true, false);
	TestEqual(TEXT("no scratch file left"), Left.Num(), 0);

	// A folder stands where the file should go: no error in the log (the test would fail on one), and no second try.
	const FString Blocked = FPaths::Combine(Dir, TEXT("blocked"));
	Files.MakeDirectory(*FPaths::Combine(Blocked, TEXT("in")), true);
	OsdsFreezes::FWriter Unlucky;
	TestFalse(TEXT("it says it did not write"), Unlucky.Save(Blocked, About, Make(TEXT("one"), 110.0), TEXT("one"), 1));
	TestFalse(TEXT("and does not try again"), Unlucky.Save(File, About, Make(TEXT("one"), 110.0), TEXT("one"), 2));
	TestEqual(TEXT("nothing is waited for"), Unlucky.Done(), MAX_int32);
	Files.FindFiles(Left, *FPaths::Combine(Dir, TEXT("*.tmp")), true, false);
	TestEqual(TEXT("no scratch file left there either"), Left.Num(), 0);
	Files.DeleteDirectory(*Dir, false, true);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsMemoryLineTest, "OSDS.World.MemoryLine.TheKindsAddUp", FreezeTestFlags)
bool FOsdsMemoryLineTest::RunTest(const FString&)
{
	constexpr int64 Mega = 1048576;
	OsdsMemory::FCard Card;
	Card.bKnown = true;
	Card.Used = 5000 * Mega;
	Card.Budget = 7200 * Mega;
	auto AddsUp = [&](const OsdsMemory::FKinds& Kinds) { return Kinds.Textures + Kinds.Buffers + FMath::Max<int64>(Kinds.RayTracing, 0) + Kinds.Rest - Kinds.TooMuch == Card.Used && Kinds.Rest >= 0; };
	const OsdsMemory::FKinds Told = OsdsMemory::Kinds(Card, 2000 * Mega, 1500 * Mega, 400 * Mega);
	TestTrue(TEXT("with ray tracing"), AddsUp(Told) && Told.Buffers == 1100 * Mega && Told.Rest == 1500 * Mega && Told.TooMuch == 0);
	const OsdsMemory::FKinds NotTold = OsdsMemory::Kinds(Card, 2000 * Mega, 1500 * Mega, -1);
	TestTrue(TEXT("ray tracing not told apart"), AddsUp(NotTold) && NotTold.Buffers == 1500 * Mega && NotTold.RayTracing < 0);
	const OsdsMemory::FKinds Over = OsdsMemory::Kinds(Card, 4000 * Mega, 1500 * Mega, 400 * Mega);
	TestTrue(TEXT("the rest is never below 0"), AddsUp(Over) && Over.Rest == 0 && Over.TooMuch == 500 * Mega);

	OsdsMemory::FOwners Owners;
	Owners.Tiles = 900 * Mega;
	const FString Known = OsdsMemory::Line(TEXT("30 s"), Card, 5300 * Mega, 8000 * Mega, Told, Owners);
	AddInfo(Known);
	TestTrue(TEXT("the card"), Known.StartsWith(TEXT("MEMORY (30 s): video used 5000 MB, allowed 7200 MB, free 2200 MB, peak 5300 MB; RAM 8000 MB")));
	TestTrue(TEXT("the kinds"), Known.Contains(TEXT("by kind: textures 2000, buffers 1100, ray tracing 400, unknown 1500 MB")));
	TestTrue(TEXT("the owners"), Known.Contains(TEXT("by owner, about: tiles 900, cars 0, props 0, trees 0, other 0 MB")));

	const OsdsMemory::FCard NoCard;
	const FString Unknown = OsdsMemory::Line(TEXT("30 s"), NoCard, 0, 8000 * Mega, OsdsMemory::Kinds(NoCard, 2000 * Mega, 1500 * Mega, -1), Owners);
	AddInfo(Unknown);
	TestTrue(TEXT("a card that gives no number is unknown, not 0"), Unknown.Contains(TEXT("video used unknown, allowed unknown, free unknown")) && Unknown.Contains(TEXT("the rest unknown")) && !Unknown.Contains(TEXT("used 0 MB")));
	return true;
}

#endif
