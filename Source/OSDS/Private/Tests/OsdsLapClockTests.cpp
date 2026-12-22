// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Async/TaskGraphInterfaces.h"
#include "Engine/World.h"
#include "GameFramework/WorldSettings.h"
#include "Gameplay/OsdsLapClock.h"
#include "Gameplay/OsdsLapTimer.h"
#include "Tests/VehicleBenchWorld.h"
#include "Tests/VehicleBenches.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"

namespace OsdsLapClockTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;
	/** The game's physics step (Config/DefaultEngine.ini, AsyncFixedTimeStepSize). */
	constexpr double StepS = 1.0 / 360.0;
	constexpr double RadiusM = 300.0;
	constexpr double SpeedMps = 45.0;
	/** The drive: from 50 m before the line, one lap, and 20 m on. */
	constexpr double StartM = -50.0;
	const double LapM = 2.0 * UE_DOUBLE_PI * RadiusM;
	const double ExpectedLapS = LapM / SpeedMps;

	/** How many physics steps the game hands over in each frame, frame by frame. */
	using FSchedule = TFunction<int32(int32 Frame)>;

	struct FLap
	{
		int32 Laps = 0;
		double LapS = 0.0;
		bool bValid = false;
		FString Reason;
	};

	/** A circular track (the line at its southmost point, racing east) driven at a steady speed, as the physics would step it. */
	struct FDrive
	{
		FOsdsLapTimer Timer;
		FOsdsLapClock Clock;
		FOsdsLapGate Gate;
		double DegPerMLon = 0.0, DegPerMLat = 0.0;
		/** Where the gate's origin is in the world (m): moves when the world's origin does. */
		FVector3d OriginM = FVector3d(1200.0, -800.0, 30.0);
		/** The physics has not taken the world's last move yet: it still makes poses about this origin. */
		FVector3d PhysicsOriginM = OriginM;

		FDrive()
		{
			Gate.TrackId = TEXT("circle");
			Gate.OriginLon = -121.75;
			Gate.OriginLat = 36.58;
			Gate.BearingDeg = 90.0;
			Gate.HalfWidthM = 7.0;
			Gate.LapLengthM = LapM;
			Timer.SetGate(Gate);
			DegPerMLon = 1.0e-3 / Timer.ToLocal(Gate.OriginLon + 1.0e-3, Gate.OriginLat).X;
			DegPerMLat = 1.0e-3 / Timer.ToLocal(Gate.OriginLon, Gate.OriginLat + 1.0e-3).Y;
		}

		FVector3d LocalAt(int64 Step) const
		{
			const double S = StartM + SpeedMps * double(Step) * StepS;
			const double A = S / RadiusM - 0.5 * UE_DOUBLE_PI;
			return FVector3d(RadiusM * FMath::Cos(A), RadiusM + RadiusM * FMath::Sin(A), 0.0);
		}

		FOsdsStepPose PoseAt(int64 Step) const
		{
			FOsdsStepPose Pose;
			Pose.Step = Step;
			Pose.StepS = StepS;
			Pose.PositionM = PhysicsOriginM + LocalAt(Step);
			Pose.ForwardSpeedMps = SpeedMps;
			return Pose;
		}

		void Feed(TConstArrayView<FOsdsStepPose> Poses)
		{
			Clock.Feed(Poses, true,
				[this](const FVector3d& WorldM, double& Lon, double& Lat)
				{
					Lon = Gate.OriginLon + (WorldM.X - OriginM.X) * DegPerMLon;
					Lat = Gate.OriginLat + (WorldM.Y - OriginM.Y) * DegPerMLat;
				},
				[this](const FOsdsLapSample& Sample) { Timer.Update(Sample); });
		}

		FLap Result() const
		{
			FLap Out;
			Out.Laps = Timer.CompletedLaps();
			Out.LapS = Timer.LastLapS();
			Out.bValid = Timer.IsLastValid();
			Out.Reason = Timer.LastInvalidReason();
			return Out;
		}
	};

	int64 TotalSteps() { return FMath::CeilToInt64((LapM + 70.0) / (SpeedMps * StepS)); }

	/** The whole drive, the steps handed over frame by frame as the schedule says. */
	FLap Run(const FSchedule& StepsInFrame, TFunctionRef<void(FDrive&, int64 Step)> BeforeFrame = [](FDrive&, int64) {})
	{
		FDrive Drive;
		const int64 Total = TotalSteps();
		int64 Step = 0;
		TArray<FOsdsStepPose> Poses;
		for (int32 Frame = 0; Step < Total; ++Frame)
		{
			BeforeFrame(Drive, Step);
			Poses.Reset();
			const int32 N = FMath::Max(0, StepsInFrame(Frame));
			for (int32 k = 0; k < N && Step < Total; ++k) Poses.Add(Drive.PoseAt(Step++));
			Drive.Feed(Poses);
		}
		return Drive.Result();
	}

	/** The old way, for contrast: one look a frame, timed by the game's clock (the frame times added up). */
	FLap RunOnGameTime(TFunctionRef<double(int32 Frame)> FrameSeconds)
	{
		FDrive Drive;
		double GameS = 0.0, PhysicsS = 0.0;
		const double EndS = double(TotalSteps()) * StepS;
		for (int32 Frame = 0; PhysicsS < EndS; ++Frame)
		{
			const double Dt = FrameSeconds(Frame);
			GameS += Dt;
			PhysicsS += Dt;   // the physics the car drove through
			const FVector3d P = Drive.LocalAt(FMath::RoundToInt64(PhysicsS / StepS));
			FOsdsLapSample Sample;
			Sample.TimeS = GameS;
			Sample.Lon = Drive.Gate.OriginLon + P.X * Drive.DegPerMLon;
			Sample.Lat = Drive.Gate.OriginLat + P.Y * Drive.DegPerMLat;
			Sample.ForwardSpeedMps = SpeedMps;
			Drive.Timer.Update(Sample);
		}
		return Drive.Result();
	}
}

/**
 * Test (a): a 0.66 s frame in the middle of the lap. The physics steps it held all arrive in the next
 * frame, so the lap is the same to well under 1 ms and still counts.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLapClockStallTest, "OSDS.Gameplay.LapClock.AStallGivesTheSameLap", OsdsLapClockTest::Flags)
bool FOsdsLapClockStallTest::RunTest(const FString&)
{
	using namespace OsdsLapClockTest;
	const FLap Smooth = Run([](int32) { return 6; });   // 60 frames a second
	if (!TestEqual(TEXT("one lap, no stall"), Smooth.Laps, 1)) return false;
	TestTrue(TEXT("the lap with no stall counts"), Smooth.bValid);
	TestTrue(FString::Printf(TEXT("the lap is its length over its speed: %.4f s, expected %.4f s"), Smooth.LapS, ExpectedLapS),
		FMath::Abs(Smooth.LapS - ExpectedLapS) < 0.001);

	// Frame 1200 (20 s into a 42 s lap) takes 0.66 s: no steps arrive in it, then 238 at once.
	const int32 StallSteps = FMath::RoundToInt32(0.66 / StepS);
	const FLap Stalled = Run([StallSteps](int32 Frame) { return Frame == 1200 ? 0 : Frame == 1201 ? StallSteps + 6 : 6; });
	TestEqual(TEXT("one lap, with the stall"), Stalled.Laps, 1);
	TestTrue(FString::Printf(TEXT("the lap with a 0.66 s frame still counts (%s)"), *Stalled.Reason), Stalled.bValid);
	TestTrue(FString::Printf(TEXT("the same lap time within 1 ms: %.5f s against %.5f s"), Stalled.LapS, Smooth.LapS),
		FMath::Abs(Stalled.LapS - Smooth.LapS) < 0.001);

	// The stall right on the line: the crossing is still between two physics steps.
	const int32 LineFrame = FMath::FloorToInt32(50.0 / (SpeedMps * StepS) / 6.0) - 1;
	const FLap OnLine = Run([StallSteps, LineFrame](int32 Frame) { return Frame == LineFrame ? 0 : Frame == LineFrame + 1 ? StallSteps + 6 : 6; });
	TestTrue(FString::Printf(TEXT("a stall over the start line: the same lap within 1 ms (%.5f s)"), OnLine.LapS),
		OnLine.Laps == 1 && OnLine.bValid && FMath::Abs(OnLine.LapS - Smooth.LapS) < 0.001);

	// Uneven frames (15 to 144 a second, in turn): the same.
	const FLap Uneven = Run([](int32 Frame) { static const int32 N[] = { 24, 3, 12, 2, 7, 6, 3, 9 }; return N[Frame % 8]; });
	TestTrue(TEXT("uneven frames: the same lap within 1 ms"), Uneven.Laps == 1 && Uneven.bValid && FMath::Abs(Uneven.LapS - Smooth.LapS) < 0.001);

	// For contrast, the clock this replaces (one look a frame, on game time) drops the lap for the same stall.
	const FLap Old = RunOnGameTime([](int32 Frame) { return Frame == 1200 ? 0.66 : 1.0 / 60.0; });
	TestTrue(TEXT("the game-time clock did not count the lap with the stall (timing gap)"), Old.Laps == 1 && !Old.bValid && Old.Reason == TEXT("timing gap"));
	return true;
}

/** Test (b): time dilation 0.5 (half the physics steps in each frame). The same lap time. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLapClockSlowMotionTest, "OSDS.Gameplay.LapClock.SlowMotionGivesTheSameLap", OsdsLapClockTest::Flags)
bool FOsdsLapClockSlowMotionTest::RunTest(const FString&)
{
	using namespace OsdsLapClockTest;
	const FLap Full = Run([](int32) { return 6; });
	const FLap Half = Run([](int32) { return 3; });
	TestTrue(TEXT("both laps count"), Full.Laps == 1 && Half.Laps == 1 && Full.bValid && Half.bValid);
	TestTrue(FString::Printf(TEXT("the same lap time within 1 ms: %.5f s at dilation 0.5, %.5f s at 1"), Half.LapS, Full.LapS),
		FMath::Abs(Half.LapS - Full.LapS) < 0.001);
	// A tenth speed, and a frame with one step in it.
	const FLap Tenth = Run([](int32 Frame) { return Frame % 5 == 0 ? 3 : 0; });
	TestTrue(TEXT("dilation 0.1: the same lap within 1 ms"), Tenth.Laps == 1 && Tenth.bValid && FMath::Abs(Tenth.LapS - Full.LapS) < 0.001);
	return true;
}

/** The floating origin, a real reset, and lost steps (rule 8). */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLapClockMovesTest, "OSDS.Gameplay.LapClock.WorldMovesResetsAndLostSteps", OsdsLapClockTest::Flags)
bool FOsdsLapClockMovesTest::RunTest(const FString&)
{
	using namespace OsdsLapClockTest;
	const FLap Smooth = Run([](int32) { return 6; });
	const int64 Mid = TotalSteps() / 2;
	const FVector3d Shift(-2300.0, 1700.0, 0.0);

	// The world moves mid-lap; the physics takes the move four steps into the next frame.
	for (const int32 Late : { 0, 4, 6, 9 })
	{
		bool bMoved = false;
		int64 MovedAt = 0;
		FDrive Drive;
		const int64 Total = TotalSteps();
		TArray<FOsdsStepPose> Poses;
		for (int64 Step = 0; Step < Total; )
		{
			if (!bMoved && Step >= Mid)
			{
				bMoved = true;
				MovedAt = Step + Late;
				Drive.OriginM += Shift;
				Drive.Clock.NoteWorldShift(Shift);
			}
			Poses.Reset();
			for (int32 k = 0; k < 6 && Step < Total; ++k, ++Step)
			{
				if (bMoved && Step >= MovedAt) Drive.PhysicsOriginM = Drive.OriginM;
				Poses.Add(Drive.PoseAt(Step));
			}
			Drive.Feed(Poses);
		}
		const FLap Got = Drive.Result();
		TestTrue(FString::Printf(TEXT("the world's move (%d steps late in the physics) is not a reset: lap %s, %.5f s against %.5f s"), Late, *Got.Reason, Got.LapS, Smooth.LapS),
			Got.Laps == 1 && Got.bValid && FMath::Abs(Got.LapS - Smooth.LapS) < 0.001);
	}

	// The game moves the car 150 m with no move of the world: rule 5, the lap does not count.
	{
		FDrive Drive;
		const int64 Total = TotalSteps();
		TArray<FOsdsStepPose> Poses;
		for (int64 Step = 0; Step < Total; ++Step)
		{
			FOsdsStepPose Pose = Drive.PoseAt(Step);
			if (Step == Mid) Pose.PositionM += FVector3d(150.0, 0.0, 0.0);
			Poses.Reset();
			Poses.Add(Pose);
			Drive.Feed(Poses);
		}
		const FLap Got = Drive.Result();
		TestTrue(FString::Printf(TEXT("a car the game moved: the lap does not count (%s)"), *Got.Reason), Got.Laps == 1 && !Got.bValid && Got.Reason == TEXT("reset"));
	}

	// Put back on the road 5 m away (the driver's Recover): too near to see as a jump, so the pose says it. Unmarked, the lap would count.
	for (const bool bMarked : { true, false })
	{
		FDrive Drive;
		const int64 Total = TotalSteps();
		TArray<FOsdsStepPose> Poses;
		for (int64 Step = 0; Step < Total; ++Step)
		{
			FOsdsStepPose Pose = Drive.PoseAt(Step);
			if (Step == Mid)
			{
				Pose.PositionM += FVector3d(5.0, 0.0, 0.0);
				Pose.bReset = bMarked;
			}
			Poses.Reset();
			Poses.Add(Pose);
			Drive.Feed(Poses);
		}
		const FLap Got = Drive.Result();
		TestTrue(FString::Printf(TEXT("a 5 m move, %s: %s (%s)"), bMarked ? TEXT("a reset") : TEXT("not a reset"), Got.bValid ? TEXT("counts") : TEXT("does not count"), *Got.Reason),
			Got.Laps == 1 && Got.bValid != bMarked && (!bMarked || Got.Reason == TEXT("reset")));
	}

	// Steps lost (the game took none for longer than the physics keeps): rule 8.
	{
		FDrive Drive;
		const int64 Total = TotalSteps();
		TArray<FOsdsStepPose> Poses;
		for (int64 Step = 0; Step < Total; ++Step)
		{
			if (Step > Mid && Step <= Mid + 400) continue;   // 1.1 s of steps never arrive
			Poses.Reset();
			Poses.Add(Drive.PoseAt(Step));
			Drive.Feed(Poses);
		}
		const FLap Got = Drive.Result();
		TestTrue(FString::Printf(TEXT("lost steps: the lap does not count (%s)"), *Got.Reason), Got.Laps == 1 && !Got.bValid && Got.Reason == TEXT("timing gap"));
	}
	return true;
}

/** A reset of the car marks its first pose at the new place, and only that one. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVehicleResetPoseTest, "OSDS.Vehicle.ResetMarksItsPose", OsdsLapClockTest::Flags)
bool FOsdsVehicleResetPoseTest::RunTest(const FString&)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("nb2001"), Car)) return false;
	FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0);
	AOsdsVehicle* Vehicle = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.03), [](FOsdsVehicleDriverContext& C) { C.Controls = FOsdsVehicleControls(); });
	if (!TestNotNull(TEXT("bench car"), Vehicle)) return false;
	UOsdsVehicleMovementComponent* Movement = Vehicle->GetVehicleMovement();
	Movement->SetPoseTrace(true);
	TArray<FOsdsStepPose> Poses, All;
	auto RunFrames = [&](int32 Frames)
	{
		All.Reset();
		int32 N = 0;
		Bench.RunUntil([&]() { Movement->TakeStepPoses(Poses); All.Append(Poses); return N++ >= Frames; }, 5.0);
	};
	RunFrames(20);   // the car's own start may be a reset
	RunFrames(20);
	TestTrue(TEXT("a car left alone: poses, none marked"), All.Num() > 0 && !All.ContainsByPredicate([](const FOsdsStepPose& P) { return P.bReset; }));
	const double FromX = Vehicle->GetActorLocation().X / 100.0;
	FTransform To = Vehicle->GetActorTransform();
	To.AddToTranslation(FVector(500.0, 0.0, 0.0));
	Movement->ResetVehicle(To);
	RunFrames(20);
	int32 Marked = 0;
	double AtX = 0.0;
	for (const FOsdsStepPose& P : All) if (P.bReset) { ++Marked; AtX = P.PositionM.X; }
	TestEqual(TEXT("one pose marked"), Marked, 1);
	TestTrue(FString::Printf(TEXT("it is the one at the new place, 5 m on (%.2f m)"), AtX - FromX), FMath::Abs(AtX - FromX - 5.0) < 0.1);
	return true;
}

/**
 * The feed itself, in a physics world: a car pulls away on the bench plane, and the time (steps times the
 * fixed step) at which its poses pass 40 m is the same with steady frames, with a 0.66 s frame on the way,
 * and at time dilation 0.5. Every physics step has its pose, in order.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVehicleStepPosesTest, "OSDS.Vehicle.StepPoses", OsdsLapClockTest::Flags)
bool FOsdsVehicleStepPosesTest::RunTest(const FString&)
{
	using namespace OsdsLapClockTest;
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("nb2001"), Car)) return false;
	constexpr double MarkM = 40.0;
	struct FRun { double AtS = -1.0; int64 Poses = 0; int64 Holes = 0; int32 Frames = 0; int32 MostInOneFrame = 0; };
	auto Drive = [&](double StallS, float Dilation) -> FRun
	{
		FRun R;
		FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0);
		AOsdsVehicle* Vehicle = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.03), [](FOsdsVehicleDriverContext& C)
		{
			C.Controls = FOsdsVehicleControls();
			if (C.SimTimeS >= 0.5) C.Controls.Throttle = 0.6;
		});
		if (!TestNotNull(TEXT("bench car"), Vehicle)) return R;
		UOsdsVehicleMovementComponent* Movement = Vehicle->GetVehicleMovement();
		Movement->SetPoseTrace(true);
		if (Dilation != 1.f) Bench.GetWorld()->GetWorldSettings()->SetTimeDilation(Dilation);
		TArray<FOsdsStepPose> Poses;
		FOsdsStepPose Prev;
		bool bHavePrev = false;
		const double StartX = Vehicle->GetActorLocation().X / 100.0;
		auto Take = [&]()
		{
			FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
			Movement->TakeStepPoses(Poses);
			R.MostInOneFrame = FMath::Max(R.MostInOneFrame, Poses.Num());
			for (const FOsdsStepPose& Pose : Poses)
			{
				++R.Poses;
				if (bHavePrev && Pose.Step != Prev.Step + 1) ++R.Holes;
				const double X0 = Prev.PositionM.X - StartX, X1 = Pose.PositionM.X - StartX;
				if (bHavePrev && R.AtS < 0.0 && X0 < MarkM && X1 >= MarkM)
				{
					R.AtS = FMath::Lerp(FOsdsLapClock::TimeOf(Prev), FOsdsLapClock::TimeOf(Pose), (MarkM - X0) / (X1 - X0));
				}
				Prev = Pose;
				bHavePrev = true;
			}
			++R.Frames;
		};
		// Two seconds of steady frames, then (for the stall) one frame of StallS, then on to the mark.
		Bench.RunUntil([&]() { Take(); return bHavePrev && FOsdsLapClock::TimeOf(Prev) >= 2.0; }, 20.0);
		if (StallS > 0.0)
		{
			int32 Calls = 0;
			Bench.RunUntil([&]() { return Calls++ > 0; }, 10.0, StallS);
		}
		Bench.RunUntil([&]() { Take(); return R.AtS >= 0.0; }, 60.0);
		return R;
	};
	const FRun Steady = Drive(0.0, 1.f);
	const FRun Stall = Drive(0.66, 1.f);
	const FRun Slow = Drive(0.0, 0.5f);
	if (!TestTrue(TEXT("the car passed the 40 m mark in every run"), Steady.AtS > 0.0 && Stall.AtS > 0.0 && Slow.AtS > 0.0)) return false;
	AddInfo(FString::Printf(TEXT("40 m at %.5f s steady (%d frames), %.5f s with a 0.66 s frame (%d poses in one frame), %.5f s at dilation 0.5 (%d frames)"),
		Steady.AtS, Steady.Frames, Stall.AtS, Stall.MostInOneFrame, Slow.AtS, Slow.Frames));
	TestEqual(TEXT("steady frames: every physics step has its pose"), Steady.Holes, int64(0));
	TestEqual(TEXT("a 0.66 s frame: every physics step has its pose"), Stall.Holes, int64(0));
	TestEqual(TEXT("dilation 0.5: every physics step has its pose"), Slow.Holes, int64(0));
	TestTrue(FString::Printf(TEXT("a 0.66 s frame: the same time within 1 ms (%.5f against %.5f s)"), Stall.AtS, Steady.AtS), FMath::Abs(Stall.AtS - Steady.AtS) < 0.001);
	TestTrue(FString::Printf(TEXT("dilation 0.5: the same time within 1 ms (%.5f against %.5f s)"), Slow.AtS, Steady.AtS), FMath::Abs(Slow.AtS - Steady.AtS) < 0.001);
	// The runs were what they say: the stall frame held many steps, and slow motion took about twice the frames.
	TestTrue(FString::Printf(TEXT("the 0.66 s frame held its physics steps (%d in one frame)"), Stall.MostInOneFrame), Stall.MostInOneFrame > 30);
	TestTrue(FString::Printf(TEXT("dilation 0.5 took about twice the frames (%d against %d)"), Slow.Frames, Steady.Frames), Slow.Frames > 1.7 * Steady.Frames);
	return true;
}

#endif
