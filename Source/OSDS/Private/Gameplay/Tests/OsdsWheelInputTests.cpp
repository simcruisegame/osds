// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsWheelProfile.h"

namespace OsdsWheelInputTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;

	/** A device that has sent a report, every axis in the middle. */
	FOsdsUsbDevice Device(const TCHAR* Id, uint16 Vendor, uint16 Product, bool bWheel)
	{
		FOsdsUsbDevice Out;
		Out.Id = Id;
		Out.Name = Id;
		Out.Vendor = Vendor;
		Out.Product = Product;
		Out.bWheel = bWheel;
		Out.bLive = true;
		for (double& Axis : Out.Axes) Axis = 0.5;
		return Out;
	}

	FOsdsUsbAxis Axis(const TCHAR* Id, int32 Index, double Rest, double Full)
	{
		FOsdsUsbAxis Out;
		Out.Device = Id;
		Out.Axis = Index;
		Out.Rest = Rest;
		Out.Full = Full;
		return Out;
	}

	void SetButton(FOsdsUsbDevice& Of, int32 Button, bool bDown)
	{
		const uint32 Bit = 1u << (Button % 32);
		if (bDown) Of.Buttons[Button / 32] |= Bit;
		else Of.Buttons[Button / 32] &= ~Bit;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWheelPedalTest, "OSDS.Gameplay.Wheel.Pedal", OsdsWheelInputTest::Flags)
bool FOsdsWheelPedalTest::RunTest(const FString& Parameters)
{
	using namespace OsdsWheelInputTest;
	TArray<FOsdsUsbDevice> Devices = { Device(TEXT("pedals"), 1, 2, false) };
	// A pedal that reads high when it is let go, as most do.
	const FOsdsUsbAxis Gas = Axis(TEXT("pedals"), 1, 1.0, 0.0);
	Devices[0].bLive = false;
	TestEqual(TEXT("before its first report a pedal is up, not half way"), OsdsWheelInput::ReadPedal(Gas, Devices, 0.02), 0.0);
	Devices[0].bLive = true;
	TestEqual(TEXT("half way"), OsdsWheelInput::ReadPedal(Gas, Devices, 0.02), 0.5, 1.0e-6);
	Devices[0].Axes[1] = 0.99;
	TestEqual(TEXT("the dead zone: a pedal that does not quite come back is up"), OsdsWheelInput::ReadPedal(Gas, Devices, 0.02), 0.0);
	Devices[0].Axes[1] = 0.01;
	TestEqual(TEXT("nearly down is full"), OsdsWheelInput::ReadPedal(Gas, Devices, 0.02), 1.0);
	Devices.Reset();
	TestEqual(TEXT("unplugged: up"), OsdsWheelInput::ReadPedal(Gas, Devices, 0.02), 0.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWheelMergeTest, "OSDS.Gameplay.Wheel.Merge", OsdsWheelInputTest::Flags)
bool FOsdsWheelMergeTest::RunTest(const FString& Parameters)
{
	using namespace OsdsWheelInputTest;
	FOsdsWheelReading Out;
	FOsdsWheelMergeState State;
	FString Steering;

	// Pedals and a shifter with plugs of their own beside a wheel that GameInput reads.
	FOsdsWheelReading Game;
	Game.Wheel = 0.25;
	Game.Throttle = 1.0;
	Game.HalfRotationDeg = 540.0;
	FOsdsWheelProfile Profile;
	Profile.Throttle = Axis(TEXT("pedals"), 0, 0.0, 1.0);
	Profile.Clutch = Axis(TEXT("pedals"), 2, 0.0, 1.0);
	Profile.Gears[0] = { TEXT("shifter"), 7 };
	Profile.Gears[3] = { TEXT("shifter"), 2 };
	TArray<FOsdsUsbDevice> Devices = { Device(TEXT("pedals"), 3, 4, false), Device(TEXT("shifter"), 3, 5, false), Device(TEXT("same wheel"), 1, 1, true) };
	SetButton(Devices[1], 2, true);
	TestTrue(TEXT("a wheel"), OsdsWheelInput::Merge(&Game, 1, 1, Profile, Devices, State, Out, Steering));
	TestTrue(TEXT("GameInput's wheel steers"), Steering.IsEmpty() && Out.Wheel == 0.25 && Out.HalfRotationDeg == 540.0);
	TestEqual(TEXT("the USB throttle, not the wheel's own"), Out.Throttle, 0.5, 1.0e-6);
	TestTrue(TEXT("and it brings a clutch"), Out.bHasClutch && FMath::IsNearlyEqual(Out.Clutch, 0.5, 1.0e-6));
	TestTrue(TEXT("the lever is in 3rd"), Out.bHasPatternShifter && Out.PatternShifterGear == 3);
	SetButton(Devices[1], 2, false);
	OsdsWheelInput::Merge(&Game, 1, 1, Profile, Devices, State, Out, Steering);
	TestEqual(TEXT("between gears: neutral"), Out.PatternShifterGear, 0);
	SetButton(Devices[1], 7, true);
	OsdsWheelInput::Merge(&Game, 1, 1, Profile, Devices, State, Out, Steering);
	TestEqual(TEXT("reverse"), Out.PatternShifterGear, -1);

	// Pedals alone do not drive.
	TArray<FOsdsUsbDevice> Pedals = { Device(TEXT("pedals"), 3, 4, false) };
	TestFalse(TEXT("no wheel, no reading"), OsdsWheelInput::Merge(nullptr, 0, 0, Profile, Pedals, State, Out, Steering));

	// A Logitech wheel nobody set up: its known layout, and each pull of a paddle counts once.
	TArray<FOsdsUsbDevice> Logitech = { Device(TEXT("g29"), 0x046d, 0xc24f, true) };
	Logitech[0].Axes[1] = Logitech[0].Axes[5] = Logitech[0].Axes[6] = 1.0;
	Logitech[0].bLive = false;
	State = FOsdsWheelMergeState();
	TestFalse(TEXT("asleep: the pad keeps the steering"), OsdsWheelInput::Merge(nullptr, 0, 0, FOsdsWheelProfile(), Logitech, State, Out, Steering));
	Logitech[0].bLive = true;
	TestFalse(TEXT("its first report is not use"), OsdsWheelInput::Merge(nullptr, 0, 0, FOsdsWheelProfile(), Logitech, State, Out, Steering));
	Logitech[0].Axes[0] = 0.505;
	TestFalse(TEXT("nor is noise"), OsdsWheelInput::Merge(nullptr, 0, 0, FOsdsWheelProfile(), Logitech, State, Out, Steering));
	Logitech[0].Axes[0] = 0.75;
	Logitech[0].Axes[5] = 0.0;
	TestTrue(TEXT("the G29 is a wheel"), OsdsWheelInput::Merge(nullptr, 0, 0, FOsdsWheelProfile(), Logitech, State, Out, Steering));
	TestTrue(TEXT("it steers, half way right"), Steering == TEXT("g29") && FMath::IsNearlyEqual(Out.Wheel, 0.5, 1.0e-6) && Out.HalfRotationDeg == 450.0);
	TestTrue(TEXT("gas up, brake down"), Out.Throttle == 0.0 && Out.Brake == 1.0);
	SetButton(Logitech[0], 4, true);
	OsdsWheelInput::Merge(nullptr, 0, 0, FOsdsWheelProfile(), Logitech, State, Out, Steering);
	TestTrue(TEXT("a paddle pulled"), Out.bNextGear && !Out.bPreviousGear);
	OsdsWheelInput::Merge(nullptr, 0, 0, FOsdsWheelProfile(), Logitech, State, Out, Steering);
	TestFalse(TEXT("and held: once only"), Out.bNextGear);

	// Another maker's wheel: the rim only, because a wrong guess at the pedals drives off by itself.
	TArray<FOsdsUsbDevice> Unknown = { Device(TEXT("other"), 0x1234, 1, true) };
	OsdsWheelInput::Merge(nullptr, 0, 0, FOsdsWheelProfile(), Unknown, State, Out, Steering);
	Unknown[0].Axes[0] = 0.6;
	TestTrue(TEXT("an unknown wheel steers once turned"), OsdsWheelInput::Merge(nullptr, 0, 0, FOsdsWheelProfile(), Unknown, State, Out, Steering));
	TestTrue(TEXT("with no pedal pressed"), Out.Throttle == 0.0 && Out.Brake == 0.0 && Out.Clutch == 0.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWheelSetupTest, "OSDS.Gameplay.Wheel.Setup", OsdsWheelInputTest::Flags)
bool FOsdsWheelSetupTest::RunTest(const FString& Parameters)
{
	using namespace OsdsWheelInputTest;
	constexpr double Dt = 1.0 / 60.0;
	// A wheel on X, and pedals with a plug of their own that are asleep until pressed: gas on Y and brake on Z, high when let go.
	TArray<FOsdsUsbDevice> Devices = { Device(TEXT("wheel"), 9, 1, true), Device(TEXT("pedals"), 9, 2, false) };
	Devices[1].bLive = false;
	FOsdsWheelProfile Earlier;
	Earlier.RotationDeg = 540.0;
	FOsdsWheelSetup Setup;
	Setup.Start(Earlier);
	auto Run = [&](double Seconds) { for (double T = 0.0; T < Seconds; T += Dt) Setup.Update(Devices, Dt); };
	auto Push = [&](int32 DeviceIndex, int32 AxisIndex, double To) { Devices[DeviceIndex].Axes[AxisIndex] = To; };

	Run(5.0);
	TestEqual(TEXT("nothing moved: still waiting"), static_cast<int32>(Setup.GetStep()), static_cast<int32>(EOsdsWheelStep::Wake));
	Devices[1].bLive = true;
	Push(1, 1, 0.2);
	Push(1, 2, 1.0);
	Run(0.3);
	Push(1, 1, 1.0);
	Run(2.0);
	TestEqual(TEXT("all let go: turn left"), static_cast<int32>(Setup.GetStep()), static_cast<int32>(EOsdsWheelStep::Left));
	Push(0, 0, 0.0);
	Run(1.0);
	Push(0, 0, 1.0);
	Run(1.0);
	Push(0, 0, 0.51);
	Run(1.0);
	TestEqual(TEXT("then the gas"), static_cast<int32>(Setup.GetStep()), static_cast<int32>(EOsdsWheelStep::Throttle));
	Push(1, 1, 0.0);
	Run(0.3);
	Push(1, 1, 1.0);
	Run(0.1);
	// The gas again by mistake is not the brake.
	Push(1, 1, 0.0);
	Run(0.3);
	Push(1, 1, 1.0);
	Run(0.1);
	TestEqual(TEXT("still asks for the brake"), static_cast<int32>(Setup.GetStep()), static_cast<int32>(EOsdsWheelStep::Brake));
	Push(1, 2, 0.4);
	Run(0.3);
	Push(1, 2, 1.0);
	Run(0.1);
	// No clutch, handbrake, paddles or lever: each is skipped.
	Run(45.0);
	TestEqual(TEXT("done"), static_cast<int32>(Setup.GetStep()), static_cast<int32>(EOsdsWheelStep::Done));

	const FOsdsWheelProfile& Made = Setup.GetProfile();
	TestTrue(TEXT("the rim is X of the wheel"), Made.Steer.Device == TEXT("wheel") && Made.Steer.Axis == 0 && Made.SteerLeft == 0.0 && Made.Steer.Full == 1.0);
	TestEqual(TEXT("straight ahead as held"), Made.Steer.Rest, 0.51, 1.0e-6);
	TestTrue(TEXT("the gas is Y of the pedals"), Made.Throttle.Device == TEXT("pedals") && Made.Throttle.Axis == 1);
	TestTrue(TEXT("the brake is Z"), Made.Brake.Device == TEXT("pedals") && Made.Brake.Axis == 2);
	TestFalse(TEXT("no clutch"), Made.Clutch.IsSet());
	TestEqual(TEXT("the rotation is kept"), Made.RotationDeg, 540.0);

	// The brake pressed as hard as in the setup is all of it.
	Push(1, 2, 0.4);
	FOsdsWheelReading Out;
	FOsdsWheelMergeState State;
	FString Steering;
	TestTrue(TEXT("it drives"), OsdsWheelInput::Merge(nullptr, 0, 0, Made, Devices, State, Out, Steering));
	TestEqual(TEXT("full brake"), Out.Brake, 1.0);
	TestEqual(TEXT("no gas"), Out.Throttle, 0.0);

	// Saved and read back.
	FOsdsWheelProfile Again;
	TestTrue(TEXT("the saved line reads back"), Again.FromJson(Made.ToJson()));
	TestEqual(TEXT("the same"), Again.ToJson(), Made.ToJson());
	TestFalse(TEXT("a broken line does not"), Again.FromJson(TEXT("{\"version\":1,\"rotation_deg\":1e99}")));
	TestEqual(TEXT("and changes nothing"), Again.ToJson(), Made.ToJson());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWheelBesideGameInputTest, "OSDS.Gameplay.Wheel.BesideGameInput", OsdsWheelInputTest::Flags)
bool FOsdsWheelBesideGameInputTest::RunTest(const FString& Parameters)
{
	using namespace OsdsWheelInputTest;
	constexpr double Dt = 1.0 / 60.0;
	// Which devices are left alone, and which one is opened for our window alone.
	FOsdsUsbDevice Rim = Device(TEXT("rim"), 9, 1, true);
	Rim.bForceFeedback = true;
	TestTrue(TEXT("GameInput's own wheel is left alone"), OsdsWheelInput::IsSameModel(Rim, 9, 1));
	TestFalse(TEXT("another model is not"), OsdsWheelInput::IsSameModel(Rim, 9, 2));
	TestFalse(TEXT("GameInput has none"), OsdsWheelInput::IsSameModel(Device(TEXT("no ids"), 0, 0, true), 0, 0));
	TestTrue(TEXT("the wheel that steers takes the forces"), OsdsWheelInput::TakesForces(Rim, TEXT("rim")));
	TestFalse(TEXT("not while GameInput's wheel steers"), OsdsWheelInput::TakesForces(Rim, FString()));
	TestFalse(TEXT("not beside another that steers"), OsdsWheelInput::TakesForces(Rim, TEXT("other")));
	Rim.bLive = false;
	TestFalse(TEXT("not before it has moved: GameInput may still find it"), OsdsWheelInput::TakesForces(Rim, TEXT("rim")));

	FOsdsWheelSetup Setup;
	TArray<FOsdsUsbDevice> Devices;
	auto Run = [&](double Seconds) { for (double T = 0.0; T < Seconds; T += Dt) Setup.Update(Devices, Dt); };
	auto Step = [&Setup]() { return static_cast<int32>(Setup.GetStep()); };

	// A wheel through GameInput and nothing else: it says so, and does not hold the car for 45 s.
	Setup.Start(FOsdsWheelProfile(), true);
	Run(9.0);
	TestEqual(TEXT("nothing to set up"), Step(), static_cast<int32>(EOsdsWheelStep::NotNeeded));
	TestFalse(TEXT("and over"), Setup.IsRunning());

	// With pedals of their own beside it: the rim is not asked for.
	Devices = { Device(TEXT("pedals"), 9, 2, false) };
	Devices[0].Axes[1] = Devices[0].Axes[2] = 1.0;
	Setup.Start(FOsdsWheelProfile(), true);
	Run(0.1);
	Devices[0].Axes[1] = 0.0;
	Run(0.3);
	Devices[0].Axes[1] = 1.0;
	Run(5.0);
	TestEqual(TEXT("straight to the gas"), Step(), static_cast<int32>(EOsdsWheelStep::Throttle));
	Devices[0].Axes[1] = 0.0;
	Run(0.3);
	Devices[0].Axes[1] = 1.0;
	Run(0.1);
	Devices[0].Axes[2] = 0.0;
	Run(0.3);
	Devices[0].Axes[2] = 1.0;
	Run(50.0);
	TestEqual(TEXT("done"), Step(), static_cast<int32>(EOsdsWheelStep::Done));
	const FOsdsWheelProfile Made = Setup.GetProfile();
	TestTrue(TEXT("the pedals, and no rim"), Made.Throttle.Axis == 1 && Made.Brake.Axis == 2 && !Made.Steer.IsSet());
	Devices[0].Axes[1] = 0.0;
	FOsdsWheelReading Game, Out;
	Game.Wheel = 0.25;
	FOsdsWheelMergeState State;
	FString Steering;
	OsdsWheelInput::Merge(&Game, 9, 1, Made, Devices, State, Out, Steering);
	TestTrue(TEXT("GameInput's wheel steers and the USB pedal is the gas"), Out.Wheel == 0.25 && Out.Throttle == 1.0 && Steering.IsEmpty());
	Devices[0].Axes[1] = 1.0;

	// A gear lever only: no axis moves, and the pedals of the wheel are skipped.
	Devices = { Device(TEXT("shifter"), 9, 3, false) };
	Setup.Start(FOsdsWheelProfile(), true);
	Run(0.1);
	SetButton(Devices[0], 1, true);
	Run(0.3);
	SetButton(Devices[0], 1, false);
	Run(5.0);
	TestEqual(TEXT("the lever wakes it"), Step(), static_cast<int32>(EOsdsWheelStep::Throttle));
	Run(70.0);
	TestEqual(TEXT("nothing found is not saved"), Step(), static_cast<int32>(EOsdsWheelStep::GaveUp));

	// Esc: over at once, and stays over.
	Setup.Start(FOsdsWheelProfile());
	Run(1.0);
	Setup.Stop();
	TestFalse(TEXT("stopped"), Setup.IsRunning());
	Run(60.0);
	TestEqual(TEXT("and it stays so"), Step(), static_cast<int32>(EOsdsWheelStep::Stopped));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWheelLeverTest, "OSDS.Gameplay.Wheel.Lever", OsdsWheelInputTest::Flags)
bool FOsdsWheelLeverTest::RunTest(const FString& Parameters)
{
	// Read but never used in 4.3: an H shifter did nothing.
	FOsdsPatternShifter Lever;
	bool bAsked = false;
	for (int32 i = 0; i < 300; ++i) bAsked |= Lever.Update(0, 2, true, 1.0 / 60.0);
	TestFalse(TEXT("a lever that never moved leaves the paddles alone"), bAsked);
	TestTrue(TEXT("into 3rd: asks at once"), Lever.Update(3, 2, false, 1.0 / 60.0));
	TestFalse(TEXT("once"), Lever.Update(3, 2, false, 1.0 / 60.0));
	for (int32 i = 0; i < 120; ++i) bAsked |= Lever.Update(3, 2, false, 1.0 / 60.0);
	TestFalse(TEXT("refused with the clutch up: waits"), bAsked);
	TestTrue(TEXT("the clutch goes down: asks again"), Lever.Update(3, 2, true, 1.0 / 60.0));
	TestFalse(TEXT("in gear: nothing to ask"), Lever.Update(3, 3, true, 5.0));
	Lever.Yield();
	TestFalse(TEXT("a paddle took over"), Lever.Update(3, 4, true, 5.0));
	TestTrue(TEXT("until the lever moves"), Lever.Update(0, 4, true, 1.0 / 60.0));
	return true;
}

#endif
