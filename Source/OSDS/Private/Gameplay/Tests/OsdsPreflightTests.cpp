// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsCameraModels.h"
#include "Gameplay/OsdsPreflight.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace OsdsPreflightTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;

	/** A good drive: 60 s, 800 m, on the road, clean pictures. */
	FOsdsPreflightStats Good()
	{
		FOsdsPreflightStats S;
		S.DriveSeconds = 60.f;
		S.DistanceM = 800.f;
		S.MeanSpeedMps = 13.f;
		S.Frames = 590;
		S.SkySamples = 4000;
		S.SkyWhitePercent = 3.f;
		S.bViewCheckRan = true;
		S.bViewCheckPassed = true;
		return S;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPreflightJudgeTest, "OSDS.Gameplay.Preflight.Judge", OsdsPreflightTest::Flags)
bool FOsdsPreflightJudgeTest::RunTest(const FString& Parameters)
{
	using namespace OsdsPreflightTest;
	TestEqual(TEXT("a good drive passes"), OsdsPreflightRules::Judge(Good()), FString());

	auto Fails = [this](const TCHAR* What, const FOsdsPreflightStats& S, const TCHAR* Reason)
	{
		TestTrue(What, OsdsPreflightRules::Judge(S).Contains(Reason));
	};
	FOsdsPreflightStats S = Good(); S.SkyWhitePercent = 60.f; Fails(TEXT("white sky"), S, TEXT("white-sky"));
	S = Good(); S.TilePopIns = 1; Fails(TEXT("a tile built in front of the car"), S, TEXT("tile-pop-in"));
	S = Good(); S.CarPopIns = 3; Fails(TEXT("cars appearing"), S, TEXT("car-pop-in"));
	S = Good(); S.RoadSteps = 1; S.MaxStepCm = 12.f; Fails(TEXT("a step in the road"), S, TEXT("road-steps"));
	S = Good(); S.RoadGaps = 1; Fails(TEXT("a gap in the road"), S, TEXT("road-gaps"));
	S = Good(); S.BorderJolts = 1; Fails(TEXT("a jolt at a tile border"), S, TEXT("jolts-at-tile-borders"));
	S = Good(); S.StuckTraffic = 2; Fails(TEXT("stuck traffic"), S, TEXT("stuck-traffic"));
	S = Good(); S.OffRoadSeconds = 5.f; Fails(TEXT("off the road"), S, TEXT("left-the-road"));
	S = Good(); S.bFellBack = true; Fails(TEXT("fell back to Miami Beach"), S, TEXT("fell-back"));
	S = Good(); S.bViewCheckPassed = false; S.ViewCheckReasons = TEXT("a,b"); Fails(TEXT("the view check failed"), S, TEXT("viewcheck-fail(a+b)"));
	S = Good(); S.DistanceM = 20.f; S.MeanSpeedMps = 0.4f; Fails(TEXT("the robot did not drive"), S, TEXT("robot-moved-only"));
	// Slow frames are not a robot fault (#116): the sim clamps its step, so a 4 fps game covers 264 m
	// in 60 s of wall time while the robot drives at its normal 11.6 m/s of simulated time.
	S = Good(); S.DistanceM = 264.f; S.MeanSpeedMps = 11.6f;
	TestFalse(TEXT("a slow-frame run at a normal simulated speed is not 'robot moved only'"), OsdsPreflightRules::Judge(S).Contains(TEXT("robot-moved-only")));
	S = Good(); S.Frames = 40; Fails(TEXT("the recording failed"), S, TEXT("few-frames"));

	S = Good(); S.CarPopIns = 2; S.Jolts = 4; S.SkySamples = 10; S.SkyWhitePercent = 90.f;
	TestEqual(TEXT("two car pop-ins, jolts away from borders and too few sky samples pass"), OsdsPreflightRules::Judge(S), FString());

	// Car control and frame times.
	S = Good(); S.PeakRearSlipDeg = 40.f; Fails(TEXT("a spin (rear slip)"), S, TEXT("spin-rear-slip-40deg"));
	S = Good(); S.ReversedSeconds = 1.f; Fails(TEXT("a slide backwards"), S, TEXT("spin-"));
	S = Good(); S.PeakRearSlipDeg = 40.f; S.bForcedSpin = true; Fails(TEXT("the forced spin is named"), S, TEXT("-forced"));
	S = Good(); S.OffRoadSeconds = 1.5f; Fails(TEXT("1.5 s off the surface"), S, TEXT("left-the-road"));
	S = Good(); S.MaxOffRibbonM = 6.f; S.OffRibbonSeconds = 2.f; Fails(TEXT("a run-off past the edge"), S, TEXT("ran-off-6.0m"));
	S = Good(); S.TimedFrames = 2000; S.FrameP95Ms = 80.f; Fails(TEXT("slow frames"), S, TEXT("slow-frames-p95-80.0ms"));
	// The gate is 30 frames a second (#264): a drive at 37.7 ms used to pass under a 50 ms limit.
	S = Good(); S.TimedFrames = 2000; S.FrameP95Ms = 37.7f; Fails(TEXT("37.7 ms is too slow"), S, TEXT("slow-frames-p95-37.7ms"));
	S = Good(); S.TimedFrames = 2000; S.FrameP95Ms = 33.4f; Fails(TEXT("just over 33.3 ms"), S, TEXT("slow-frames-p95-33.4ms"));
	S = Good(); S.TimedFrames = 2000; S.FrameP95Ms = 33.2f;
	TestEqual(TEXT("just under 33.3 ms passes"), OsdsPreflightRules::Judge(S), FString());
	S = Good(); S.TimedFrames = 2000; S.Hitches = 1; Fails(TEXT("one freeze"), S, TEXT("hitches-1-over-100ms"));
	S = Good(); S.MissingScans = 61; Fails(TEXT("no photo scans"), S, TEXT("missing-scans-61"));
	S = Good(); S.ScansNotLoaded = 12; Fails(TEXT("the scan atlas was not made"), S, TEXT("scans-not-loaded-12"));
	S = Good(); S.ScansNotLoaded = 1; Fails(TEXT("one damaged scan set"), S, TEXT("scans-not-loaded-1"));
	S = Good(); S.TimedFrames = 2000; S.Hitches = 9; Fails(TEXT("hitches"), S, TEXT("hitches-9"));
	S = Good(); S.PeakRearSlipDeg = 9.f; S.ReversedSeconds = 0.2f; S.OffRoadSeconds = 0.2f; S.MaxOffRibbonM = 2.5f; S.OffRibbonSeconds = 0.3f;
	S.TimedFrames = 2000; S.FrameP95Ms = 20.f; S.Hitches = 0;
	TestEqual(TEXT("a lively but controlled drive passes"), OsdsPreflightRules::Judge(S), FString());
	S = Good(); S.TimedFrames = 50; S.FrameP95Ms = 200.f;
	TestEqual(TEXT("the p95 of too few timed frames is not judged"), OsdsPreflightRules::Judge(S), FString());
	S.Hitches = 1; Fails(TEXT("but a freeze among them is"), S, TEXT("hitches-1"));

	TArray<float> Ms;
	for (int32 I = 0; I < 100; ++I) Ms.Add(I < 94 ? 16.7f : (I < 97 ? 60.f : 150.f));
	FOsdsPreflightStats F;
	OsdsPreflightRules::MeasureFrames(Ms, F);
	TestEqual(TEXT("timed frames"), F.TimedFrames, 100);
	TestEqual(TEXT("p95 of 94 fast, 3 slow, 3 hitches"), F.FrameP95Ms, 60.f);
	TestEqual(TEXT("the median"), F.FrameP50Ms, 16.7f);
	TestEqual(TEXT("over 50 ms"), F.SlowFrames, 6);
	TestEqual(TEXT("over 100 ms"), F.Hitches, 3);
	return true;
}

// Issue #264: every release drive of 4.3 ran without the photo scans, and nothing failed.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPreflightScansTest, "OSDS.Gameplay.Preflight.Scans", OsdsPreflightTest::Flags)
bool FOsdsPreflightScansTest::RunTest(const FString& Parameters)
{
	const TArray<FString> Scans = OsdsPreflightRules::RequiredScans();
	TestEqual(TEXT("the lawn and five maps for each of the twelve wall sets"), Scans.Num(), 61);
	const FString Root = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Tests/PreflightScans")));
	IFileManager& Files = IFileManager::Get();
	Files.DeleteDirectory(*Root, false, true);
	TestEqual(TEXT("an empty checkout misses them all"), OsdsPreflightRules::CountMissingScans(Root), Scans.Num());
	for (const FString& Scan : Scans)
	{
		if (!TestTrue(TEXT("a stand-in scan is written"), FFileHelper::SaveStringToFile(TEXT("x"), *FPaths::Combine(Root, TEXT("data/art/cc0"), Scan)))) return false;
	}
	TestEqual(TEXT("a full set misses none"), OsdsPreflightRules::CountMissingScans(Root), 0);
	Files.Delete(*FPaths::Combine(Root, TEXT("data/art/cc0"), Scans.Last()));
	TestEqual(TEXT("one deleted scan is seen"), OsdsPreflightRules::CountMissingScans(Root), 1);
	Files.DeleteDirectory(*Root, false, true);
	return true;
}

// Issue #69: every Preflight run reported timed_frames 0 because frames a screenshot touched were
// left out, and at 10 fps with a screenshot every 0.1 s that was every frame.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPreflightFrameTimesTest, "OSDS.Gameplay.Preflight.FrameTimes", OsdsPreflightTest::Flags)
bool FOsdsPreflightFrameTimesTest::RunTest(const FString& Parameters)
{
	using namespace OsdsPreflightRules;
	// The evidence run: 60 s of drive at about 100 ms a frame (game thread 40 ms), a screenshot on every frame.
	FOsdsFrameTimes Times;
	float DriveS = 0.f;
	for (int32 I = 0; I < 600; ++I)
	{
		DriveS += 0.1f;
		const bool bHitch = (I % 100) == 99;
		Times.Record(DriveS, bHitch ? 250.f : 100.f, 40.f);
	}
	FOsdsPreflightStats S;
	Times.Fill(S);
	TestTrue(TEXT("frames after the warm-up are timed"), S.TimedFrames > 500);
	TestEqual(TEXT("p95 of the total frame time"), S.FrameP95Ms, 100.f);
	TestEqual(TEXT("p95 of the game-thread time"), S.GameP95Ms, 40.f);
	TestEqual(TEXT("worst frame"), S.WorstFrameMs, 250.f);
	TestEqual(TEXT("frames over 50 ms are all of them, warm-up included"), S.SlowFrames, 600);
	TestEqual(TEXT("hitches over 100 ms are counted"), S.Hitches, 6);
	TestEqual(TEXT("none of them in the warm-up"), S.WarmupHitches, 0);
	TestEqual(TEXT("all frames are kept, warm-up included"), Times.AllFrames(), 600);

	// The warm-up is left out of the p95 only: a freeze in it fails the drive and keeps its time (#264).
	FOsdsFrameTimes Warm;
	Warm.Record(1.f, 900.f, 10.f);
	Warm.Record(OsdsPreflightRules::FrameWarmupS + 0.1f, 16.f, 8.f);
	FOsdsPreflightStats W;
	Warm.Fill(W);
	TestEqual(TEXT("one frame after the warm-up"), W.TimedFrames, 1);
	TestEqual(TEXT("the warm-up stall is not in p95"), W.FrameP95Ms, 16.f);
	TestEqual(TEXT("but it is a freeze"), W.Hitches, 1);
	TestEqual(TEXT("and the worst frame"), W.WorstFrameMs, 900.f);
	TestEqual(TEXT("counted as one of the warm-up"), W.WarmupHitches, 1);
	if (TestEqual(TEXT("with its time"), W.HitchTimes.Num(), 1))
	{
		TestEqual(TEXT("at drive second 1"), W.HitchTimes[0].X, 1.f);
		TestEqual(TEXT("900 ms long"), W.HitchTimes[0].Y, 900.f);
	}
	FOsdsPreflightStats Early = OsdsPreflightTest::Good();
	Warm.Fill(Early);
	TestTrue(TEXT("a freeze in the first 5 s fails the drive"), Judge(Early).Contains(TEXT("hitches-1-over-100ms")));

	// A freeze while the player can drive and the robot still waits counts too, on the clock of the drive.
	FOsdsFrameTimes Before;
	Before.RecordBeforeDrive(0.5f, 700.f);
	Before.RecordBeforeDrive(2.f, 16.f);
	Before.Record(0.1f, 300.f, 8.f);
	FOsdsPreflightStats P;
	Before.Fill(P);
	TestEqual(TEXT("both freezes are counted"), P.Hitches, 2);
	TestEqual(TEXT("no frame before the drive is in p95"), P.TimedFrames, 0);
	if (TestEqual(TEXT("both have a time"), P.HitchTimes.Num(), 2))
	{
		TestEqual(TEXT("the first 1.5 s before the drive"), P.HitchTimes[0].X, -1.5f);
		TestEqual(TEXT("the second just after its start"), P.HitchTimes[1].X, 0.1f);
	}

	// Behind the loading screen a freeze is reported apart and not judged; from the first frame after it every one is.
	FOsdsFrameTimes Loading;
	Loading.RecordLoading(100.0, 1143.f);
	Loading.RecordLoading(100.2, 195.f);
	Loading.RecordLoading(100.25, 50.f);
	Loading.RecordBeforeDrive(100.4, 150.f);
	Loading.RecordBeforeDrive(102.0, 16.f);
	FOsdsPreflightStats L = OsdsPreflightTest::Good();
	Loading.Fill(L);
	TestEqual(TEXT("one freeze after the loading screen"), L.Hitches, 1);
	TestEqual(TEXT("it is the worst frame a player saw"), L.WorstFrameMs, 150.f);
	TestTrue(TEXT("and it fails the drive"), Judge(L).Contains(TEXT("hitches-1-over-100ms")));
	if (TestEqual(TEXT("both loading freezes are reported"), L.LoadingHitchTimes.Num(), 2))
	{
		TestEqual(TEXT("the first 0.25 s before the screen went"), L.LoadingHitchTimes[0].X, -0.25f, 0.001f);
		TestEqual(TEXT("1143 ms long"), L.LoadingHitchTimes[0].Y, 1143.f);
	}

	// Each freeze keeps its cause, in the file and in one line (the packaged game writes no log).
	FOsdsFrameTimes Named;
	Named.RecordLoading(200.0, 640.f, TEXT("tree model 600 ms"));
	Named.RecordLoading(201.0, 16.f, TEXT("not a freeze"));
	Named.RecordBeforeDrive(202.0, 150.f, TEXT("signals rebuild 140 ms"));
	Named.Record(3.f, 809.f, 8.f, INDEX_NONE, TEXT("car texture x3 780 ms"));
	Named.Record(4.f, 120.f, 8.f);
	FOsdsPreflightStats N;
	Named.Fill(N);
	TestEqual(TEXT("a cause for each freeze"), N.HitchCauses.Num(), N.HitchTimes.Num());
	TestEqual(TEXT("and for each behind the loading screen"), N.LoadingHitchCauses.Num(), N.LoadingHitchTimes.Num());
	const FString Longest = OsdsPreflightText::Longest(N.HitchTimes, N.HitchCauses);
	TestEqual(TEXT("the longest in the drive, with its cause"), Longest, FString(TEXT("809 ms at 3.0 s, cause: car texture x3 780 ms")));
	TestTrue(TEXT("the file has the cause"), OsdsPreflightText::Freezes(N.HitchTimes, N.HitchCauses, 0, 40).Contains(TEXT("{\"at_s\": 3.0, \"ms\": 809, \"cause\": \"car texture x3 780 ms\"}, {\"at_s\": 4.0, \"ms\": 120}")));
	TestTrue(TEXT("no freeze, no text"), OsdsPreflightText::Longest({}, {}).IsEmpty());

	// The wait can break off (a shader compile starts for one frame): the times stay those of one clock.
	FOsdsFrameTimes Broken;
	const double Clock = 16777216.0 + 5000.0; // the engine's clock on Windows starts here, past what a float can hold
	Broken.RecordBeforeDrive(Clock + 9.0, 300.f);
	// A break at 10 s; the wait goes on at 12 s and the drive starts at 14 s.
	Broken.RecordBeforeDrive(Clock + 12.0, 16.f);
	Broken.RecordBeforeDrive(Clock + 14.0, 16.f);
	Broken.Record(6.f, 200.f, 8.f);
	FOsdsPreflightStats Q;
	Broken.Fill(Q);
	if (TestEqual(TEXT("both freezes round a break have a time"), Q.HitchTimes.Num(), 2))
	{
		TestEqual(TEXT("the one before the break is 5 s before the drive"), Q.HitchTimes[0].X, -5.f, 0.001f);
		TestEqual(TEXT("the one in the drive keeps its drive second"), Q.HitchTimes[1].X, 6.f, 0.001f);
	}
	TestEqual(TEXT("only the first came before drive second 5"), Q.WarmupHitches, 1);

	// Only the frames a start check works in are left out; its wait (6 s and more) is not.
	TestFalse(TEXT("no check has worked yet"), IsCheckFrame(1, 0));
	TestTrue(TEXT("the frame before this one was the check's"), IsCheckFrame(101, 100));
	TestTrue(TEXT("the check ticked before us in this frame"), IsCheckFrame(100, 100));
	TestFalse(TEXT("one frame later the times count again"), IsCheckFrame(102, 100));

	// Nothing recorded: zeros, not a crash.
	FOsdsFrameTimes None;
	FOsdsPreflightStats Empty;
	None.Fill(Empty);
	TestEqual(TEXT("no frames, no timed frames"), Empty.TimedFrames, 0);

	// A slow drive now fails the run (before: 0 timed frames, so it passed).
	FOsdsPreflightStats Slow = OsdsPreflightTest::Good();
	Times.Fill(Slow);
	TestTrue(TEXT("a 10 fps drive fails on slow frames"), Judge(Slow).Contains(TEXT("slow-frames-p95")));
	return true;
}

// Issue #285: a review drive shows the views players use, and each view has to be fast enough by itself.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPreflightViewsTest, "OSDS.Gameplay.Preflight.Views", OsdsPreflightTest::Flags)
bool FOsdsPreflightViewsTest::RunTest(const FString& Parameters)
{
	using namespace OsdsPreflightRules;
	FOsdsPreflightStats S = OsdsPreflightTest::Good();
	TestEqual(TEXT("a drive from one view has no leg"), LegAt(S.Views, 10.f, 60.f), static_cast<int32>(INDEX_NONE));
	S.Views = PlayerViews();
	if (!TestEqual(TEXT("far, high and the seat"), S.Views.Num(), 3)) return false;
	TestTrue(TEXT("first from far behind"), S.Views[0].View == EOsdsView::FarChase);
	TestTrue(TEXT("then from above"), S.Views[1].View == EOsdsView::Drone);
	TestTrue(TEXT("and a few frames from the seat"), S.Views[2].View == EOsdsView::Driver);
	TestEqual(TEXT("the start"), LegAt(S.Views, 0.f, 60.f), 0);
	TestEqual(TEXT("at 24 s of 60"), LegAt(S.Views, 24.f, 60.f), 1);
	TestEqual(TEXT("at 50 s"), LegAt(S.Views, 50.f, 60.f), 2);
	TestEqual(TEXT("past the end it stays in the last"), LegAt(S.Views, 61.f, 60.f), 2);

	// 60 s at 40 frames a second; the high view takes 40 ms a frame and the others 20.
	FOsdsFrameTimes Times;
	for (int32 I = 0; I < 2400; ++I)
	{
		const float T = I / 40.f;
		const int32 Leg = LegAt(S.Views, T, 60.f);
		Times.Record(T, Leg == 1 ? 40.f : 20.f, 10.f, Leg);
	}
	Times.Fill(S);
	TestEqual(TEXT("far p95"), S.Views[0].FrameP95Ms, 20.f);
	TestEqual(TEXT("high p95"), S.Views[1].FrameP95Ms, 40.f);
	TestEqual(TEXT("seat p95"), S.Views[2].FrameP95Ms, 20.f);
	TestEqual(TEXT("every timed frame belongs to one view"), S.Views[0].TimedFrames + S.Views[1].TimedFrames + S.Views[2].TimedFrames, S.TimedFrames);
	const FString Why = Judge(S);
	TestTrue(TEXT("the slow view is named"), Why.Contains(TEXT("slow-frames-high-p95-40.0ms")));
	TestFalse(TEXT("the fast ones are not"), Why.Contains(TEXT("slow-frames-far")) || Why.Contains(TEXT("slow-frames-seat")));

	S.Views[2].TimedFrames = 12;
	TestTrue(TEXT("a view with too few frames is not called fast"), Judge(S).Contains(TEXT("view-seat-timed-only-12-frames")));

	// Each picture is taken with the camera of the view that draws it, however the frames fall on the changes. The
	// camera moves after the tick, so on a tick the robot still reads where it was on the one before.
	int32 OnChange = 0;
	for (const float Fps : { 24.f, 30.f, 37.f, 45.f, 60.f })
	{
		int32 Now = LegAt(S.Views, 0.f, 60.f), Pictures = 0, Wrong = 0;
		float Clock = 0.f;
		for (int32 I = 1; I < 60 * Fps; ++I)
		{
			const int32 CameraLeg = Now;
			Now = LegAt(S.Views, I / Fps, 60.f);
			Clock += 1.f / Fps;
			OnChange += Now != CameraLeg && IsPictureDue(Clock, 0.1f, false) ? 1 : 0;
			if (!IsPictureDue(Clock, 0.1f, Now != CameraLeg)) continue;
			Clock = 0.f;
			++Pictures;
			Wrong += Now != CameraLeg ? 1 : 0;
		}
		TestEqual(FString::Printf(TEXT("no picture with the old view's camera at %.0f frames a second"), Fps), Wrong, 0);
		TestTrue(TEXT("and the pictures go on"), Pictures > 400);
	}
	TestTrue(TEXT("a change did fall on a tick with a picture due"), OnChange > 0);
	return true;
}

// Preflight must feed every drive frame to FOsdsFrameTimes and must not skip the frames it captures.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPreflightFrameWiringTest, "OSDS.Gameplay.Preflight.FrameTimesWired", OsdsPreflightTest::Flags)
bool FOsdsPreflightFrameWiringTest::RunTest(const FString& Parameters)
{
	const FString Path = FPaths::Combine(FPaths::ProjectDir(), TEXT("Source/OSDS/Private/Gameplay/OsdsPreflight.cpp"));
	FString Source;
	if (!FFileHelper::LoadFileToString(Source, *Path))
	{
		AddInfo(TEXT("OsdsPreflight.cpp is not next to the binaries (packaged build); wiring not checked"));
		return true;
	}
	TestTrue(TEXT("the drive tick records every frame"), Source.Contains(TEXT("FrameTimes.Record(")));
	TestTrue(TEXT("the frames before the robot drives off are recorded too"), Source.Contains(TEXT("RecordFrameBeforeDrive(Now)")));
	TestTrue(TEXT("the wait for the view check counts too"), Source.Contains(TEXT("bCanDrive = bPlaced && !bShadersBusy;")));
	TestTrue(TEXT("the frames a start check works in do not"), Source.Contains(TEXT("IsCheckFrame(GFrameCounter")));
	TestTrue(TEXT("the game thread time is read"), Source.Contains(TEXT("GGameThreadTime")));
	TestTrue(TEXT("the result is filled from the recorder"), Source.Contains(TEXT("FrameTimes.Fill(Stats)")));
	TestFalse(TEXT("frames a screenshot touched are not left out of the timing"), Source.Contains(TEXT("CaptureSkip")));
	TestTrue(TEXT("the json carries the game-thread p95"), Source.Contains(TEXT("game_p95_ms")));
	// Issue #285: time to the old view, then the new view, then the picture.
	const int32 TimeAt = Source.Find(TEXT("FrameTimes.Record(")), ViewAt = Source.Find(TEXT("bNewView = UpdateLeg(Player)")), PictureAt = Source.Find(TEXT("RequestFrame(Player)"));
	TestTrue(TEXT("the view changes after the frame's time is recorded and before a picture is asked for"), TimeAt != INDEX_NONE && ViewAt > TimeAt && PictureAt > ViewAt);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPreflightStepsTest, "OSDS.Gameplay.Preflight.Steps", OsdsPreflightTest::Flags)
bool FOsdsPreflightStepsTest::RunTest(const FString& Parameters)
{
	// A 4 % grade with a crest, sampled every 0.4 m: no step.
	TArray<FVector2f> Smooth;
	for (int32 I = 0; I < 200; ++I)
	{
		const float X = I * 0.4f;
		Smooth.Add(FVector2f(X, 0.04f * X - 0.0005f * X * X));
	}
	float MaxCm = 0.f;
	TestEqual(TEXT("a smooth road has no step"), OsdsPreflightRules::CountSteps(Smooth, MaxCm), 0);
	TestTrue(TEXT("and the largest jump is small"), MaxCm < 1.f);

	// The same road with a 12 cm step at 40 m.
	TArray<FVector2f> Stepped = Smooth;
	for (FVector2f& P : Stepped)
	{
		if (P.X >= 40.f) P.Y += 0.12f;
	}
	TestEqual(TEXT("one step"), OsdsPreflightRules::CountSteps(Stepped, MaxCm), 1);
	TestTrue(TEXT("of about 12 cm"), FMath::Abs(MaxCm - 12.f) < 1.f);

	// Samples far apart are not compared.
	TArray<FVector2f> Sparse = { FVector2f(0.f, 0.f), FVector2f(5.f, 0.3f), FVector2f(10.f, 0.f) };
	TestEqual(TEXT("samples 5 m apart are not judged"), OsdsPreflightRules::CountSteps(Sparse, MaxCm), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPreflightEdgeLipTest, "OSDS.Gameplay.Preflight.EdgeLip", OsdsPreflightTest::Flags)
bool FOsdsPreflightEdgeLipTest::RunTest(const FString& Parameters)
{
	FOsdsPreflightStats Stats;
	OsdsPreflightRules::SummariseEdgeLip({}, Stats);
	TestEqual(TEXT("no samples"), Stats.EdgeLipSamples, 0);
	TestEqual(TEXT("and a zero mean"), Stats.EdgeLipMeanCm, 0.f);

	// A raised slab: 12 cm proud on the left, 8 cm on the right, one 20 cm drop-off.
	TArray<float> Lips;
	for (int32 I = 0; I < 50; ++I) Lips.Add(I % 2 ? 12.f : 8.f);
	Lips.Add(-20.f);
	OsdsPreflightRules::SummariseEdgeLip(Lips, Stats);
	TestEqual(TEXT("samples"), Stats.EdgeLipSamples, 51);
	TestEqual(TEXT("largest lip"), Stats.EdgeLipMaxCm, 12.f);
	TestEqual(TEXT("smallest (the drop-off)"), Stats.EdgeLipMinCm, -20.f);
	TestTrue(TEXT("mean is about 9.4 cm"), FMath::Abs(Stats.EdgeLipMeanCm - 9.4f) < 0.2f);
	TestEqual(TEXT("p95 of the absolute lip"), Stats.EdgeLipP95Cm, 12.f);

	// A road in the terrain: flush, within a centimetre.
	TArray<float> Flush = { 0.5f, -0.4f, 0.2f, 0.f };
	OsdsPreflightRules::SummariseEdgeLip(Flush, Stats);
	TestTrue(TEXT("a flush edge reads under 1 cm"), Stats.EdgeLipMaxCm < 1.f && Stats.EdgeLipMinCm > -1.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPreflightEdgeJagTest, "OSDS.Gameplay.Preflight.EdgeJag", OsdsPreflightTest::Flags)
bool FOsdsPreflightEdgeJagTest::RunTest(const FString& Parameters)
{
	FOsdsPreflightStats Stats;
	OsdsPreflightRules::SummariseEdgeJag({}, {}, Stats);
	TestEqual(TEXT("no samples"), Stats.EdgeJagSamples, 0);

	// A smooth edge: 100 stations 0.5 m apart, drifting 0.1 cm per station.
	TArray<FVector2f> Smooth, Stair;
	for (int32 I = 0; I < 100; ++I)
	{
		Smooth.Add(FVector2f(0.5f * I, 0.1f * I * 0.01f));
		// A stair-step edge: the join jumps 6 cm in and out every 2 m (4 stations).
		Stair.Add(FVector2f(0.5f * I, (I / 4) % 2 ? 6.f : 0.f));
	}
	OsdsPreflightRules::SummariseEdgeJag(Smooth, {}, Stats);
	TestTrue(TEXT("a smooth edge has near-zero rms"), Stats.EdgeJagRmsCm < 0.2f);
	TestEqual(TEXT("and no reversals"), Stats.EdgeJagReversalsPer10m, 0.f);
	OsdsPreflightRules::SummariseEdgeJag(Stair, {}, Stats);
	TestTrue(TEXT("a stair-step edge scores a large rms"), Stats.EdgeJagRmsCm > 2.5f);
	TestTrue(TEXT("and a 3 cm largest deviation from its mean line"), FMath::Abs(Stats.EdgeJagMaxCm - 3.f) < 0.3f);
	TestTrue(TEXT("and the 3 cm mean offset is reported apart"), FMath::Abs(Stats.EdgeJagOffsetCm - 3.f) < 0.3f);
	TestTrue(TEXT("and about 5 reversals per 10 m (a 4 m period)"), Stats.EdgeJagReversalsPer10m > 4.f && Stats.EdgeJagReversalsPer10m < 6.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPreflightFlashTest, "OSDS.Gameplay.Preflight.Flashes", OsdsPreflightTest::Flags)
bool FOsdsPreflightFlashTest::RunTest(const FString& Parameters)
{
	TArray<float> Diffs;
	TArray<bool> Turning;
	for (int32 I = 0; I < 100; ++I)
	{
		Diffs.Add(4.f + (I % 3));
		Turning.Add(false);
	}
	float Median = 0.f;
	TestEqual(TEXT("an even drive has no flash"), OsdsPreflightRules::CountFlashes(Diffs, Turning, Median), 0);
	TestEqual(TEXT("median"), Median, 5.f);
	Diffs[50] = 60.f;
	Diffs[70] = 60.f;
	Turning[70] = true;
	TestEqual(TEXT("one flash; the one while turning is not counted"), OsdsPreflightRules::CountFlashes(Diffs, Turning, Median), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPreflightTrafficTest, "OSDS.Gameplay.Preflight.Traffic", OsdsPreflightTest::Flags)
bool FOsdsPreflightTrafficTest::RunTest(const FString& Parameters)
{
	using namespace OsdsPreflightRules;
	// Turn round: 180 deg in 2 s across the +-180 seam is one; a 90 deg junction turn in 3 s and a
	// slow 180 deg loop over 6 s are not.
	TArray<FVector2d> UTurn;
	for (int32 I = 0; I <= 20; ++I) UTurn.Add(FVector2d(I * 0.1, FMath::UnwindDegrees(170.0 + 9.0 * I)));
	TestTrue(TEXT("a U-turn in 2 s across the seam"), IsTurnRound(UTurn));
	TArray<FVector2d> Corner;
	for (int32 I = 0; I <= 30; ++I) Corner.Add(FVector2d(I * 0.1, -3.0 * I));
	TestFalse(TEXT("a right-angle turn at a junction"), IsTurnRound(Corner));
	TArray<FVector2d> Loop;
	for (int32 I = 0; I <= 60; ++I) Loop.Add(FVector2d(I * 0.1, FMath::UnwindDegrees(3.0 * I)));
	TestFalse(TEXT("a slow loop round a ramp"), IsTurnRound(Loop));

	// Cut-in: a car crossing 3 m from our bumper while we drive at 10 m/s; the same while we stand;
	// a car ahead in our lane, same heading, that we close on; a car changing into our lane from the side.
	TestTrue(TEXT("a crossing car within one car length"), IsCutIn(OwnHalfLengthM + 2.25 + 3.0, 0.5, 0.5, 90.0, 10.0, 4.5));
	TestFalse(TEXT("a crossing car while we wait at the line"), IsCutIn(OwnHalfLengthM + 2.25 + 3.0, 0.5, 0.5, 90.0, 0.0, 4.5));
	TestFalse(TEXT("the car ahead in our lane"), IsCutIn(OwnHalfLengthM + 2.25 + 3.0, 0.2, 0.2, 2.0, 10.0, 4.5));
	TestTrue(TEXT("a lane change into our lane, 2 m ahead"), IsCutIn(OwnHalfLengthM + 2.25 + 2.0, 1.2, 3.0, 8.0, 10.0, 4.5));
	TestFalse(TEXT("a crossing car 10 m ahead"), IsCutIn(OwnHalfLengthM + 2.25 + 10.0, 0.0, 0.0, 90.0, 10.0, 4.5));
	TestFalse(TEXT("a car in the next lane"), IsCutIn(OwnHalfLengthM + 2.25 + 2.0, 3.5, 3.5, 0.0, 10.0, 4.5));

	// Overlap of the bodies.
	TestTrue(TEXT("a car through ours"), Overlaps(1.0, 0.3, 4.5));
	TestFalse(TEXT("a car passing in the next lane"), Overlaps(0.0, 3.4, 4.5));
	TestFalse(TEXT("a car just in front"), Overlaps(5.0, 0.0, 4.5));

	// At grade: a motorway car across our road at our level; the same 7 m below (an overpass); a primary road.
	TestTrue(TEXT("motorway traffic across our road"), IsAtGradeMotorway(TEXT("motorway"), 20.0, 2.0, 0.3, 88.0));
	TestFalse(TEXT("motorway traffic under our bridge"), IsAtGradeMotorway(TEXT("motorway"), 20.0, 2.0, -7.0, 88.0));
	TestFalse(TEXT("a crossing street"), IsAtGradeMotorway(TEXT("primary"), 20.0, 2.0, 0.3, 88.0));
	TestFalse(TEXT("a motorway alongside"), IsAtGradeMotorway(TEXT("motorway"), 20.0, 6.0, 0.3, 5.0));

	FOsdsPreflightStats S = OsdsPreflightTest::Good();
	S.TrafficCutIns = 1; TestTrue(TEXT("a cut-in fails"), Judge(S).Contains(TEXT("traffic-cut-in-1")));
	S = OsdsPreflightTest::Good(); S.TrafficOverlaps = 1; TestTrue(TEXT("a car through ours fails"), Judge(S).Contains(TEXT("traffic-through-our-car")));
	S = OsdsPreflightTest::Good(); S.TrafficTurnRounds = 2; TestTrue(TEXT("turn-rounds fail"), Judge(S).Contains(TEXT("traffic-turn-round-2")));
	S = OsdsPreflightTest::Good(); S.TrafficAtGrade = 1; TestTrue(TEXT("motorway at grade fails"), Judge(S).Contains(TEXT("motorway-traffic-at-grade")));
	S = OsdsPreflightTest::Good(); S.JunctionHoldAskedS = 10.f; S.JunctionHoldS = 0.f; TestTrue(TEXT("no stop line found fails"), Judge(S).Contains(TEXT("junction-hold-0s-of-10s")));
	S = OsdsPreflightTest::Good(); S.JunctionHoldAskedS = 10.f; S.JunctionHoldS = 10.f; TestEqual(TEXT("a held junction passes"), Judge(S), FString());
	return true;
}

#endif
