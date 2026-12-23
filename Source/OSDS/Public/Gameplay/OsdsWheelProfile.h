// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsWheelReading.h"

/**
 * USB wheels, pedals, shifters and handbrakes as plain numbers, and what each axis and button of them does. Nothing here
 * talks to Windows (OsdsDirectInput does), so the setup and the mapping can be tested without a device.
 */

/** One USB driving device as it is now. */
struct FOsdsUsbDevice
{
	static constexpr int32 AxisCount = 8;
	static constexpr int32 ButtonCount = 128;

	/** The same device on the same PC keeps it (DirectInput's instance GUID). */
	FString Id;
	FString Name;
	uint16 Vendor = 0;
	uint16 Product = 0;
	/** The device calls itself a steering wheel. */
	bool bWheel = false;
	bool bForceFeedback = false;
	/** X, Y, Z, Rx, Ry, Rz and two sliders, 0 to 1. */
	double Axes[AxisCount] = {};
	/**
	 * The device has sent a report. Until then DirectInput gives the middle of every axis, which would be half throttle
	 * on a pedal nobody touches, so its pedals count as up.
	 */
	bool bLive = false;
	uint32 Buttons[ButtonCount / 32] = {};

	bool IsDown(int32 Button) const
	{
		return Button >= 0 && Button < ButtonCount && (Buttons[Button / 32] & (1u << (Button % 32))) != 0;
	}
};

/** One axis of one device, from its rest to its end; it may run either way, and two pedals may share an axis. */
struct FOsdsUsbAxis
{
	FString Device;
	int32 Axis = INDEX_NONE;
	double Rest = 0.0;
	double Full = 1.0;
	bool IsSet() const { return Axis != INDEX_NONE; }
};

struct FOsdsUsbButton
{
	FString Device;
	int32 Button = INDEX_NONE;
	bool IsSet() const { return Button != INDEX_NONE; }
};

/** What every axis and button does. Saved as one line of JSON (preference "wheel_profile"). */
struct OSDS_API FOsdsWheelProfile
{
	/** The rim: Rest is straight ahead, Full the right lock, SteerLeft the left lock. */
	FOsdsUsbAxis Steer;
	double SteerLeft = 0.0;
	FOsdsUsbAxis Throttle, Brake, Clutch, Handbrake;
	FOsdsUsbButton NextGear, PreviousGear;
	/** An H shifter's switches: reverse, then first and up. */
	static constexpr int32 GearCount = 9;
	FOsdsUsbButton Gears[GearCount];
	/** The rim's turn from lock to lock, degrees: DirectInput does not say it. 900 is the usual setting. */
	double RotationDeg = 900.0;
	/** The part of a pedal's travel at each end that counts as nothing and as all of it. */
	double PedalDeadZone = 0.02;

	bool HasShifter() const;
	FString ToJson() const;
	/** False (and unchanged) for a line that is not a profile. */
	bool FromJson(const FString& Text);

	/** A profile for a wheel nobody has set up: known layouts by maker, else the rim only. */
	static FOsdsWheelProfile Guess(const FOsdsUsbDevice& Wheel);
};

/** What Merge keeps from one frame to the next. */
struct FOsdsWheelMergeState
{
	/** The paddles of the last frame, so each press counts once. */
	bool bNext = false;
	bool bPrevious = false;
	bool bPrimed = false;
	/** A wheel nobody has set up, where its axes stood in its first report, and whether it has been turned or pressed since. */
	FString UnsetWheel;
	double UnsetFrom[FOsdsUsbDevice::AxisCount] = {};
	bool bUnsetUsed = false;
};

namespace OsdsWheelInput
{
	/** The device with these USB ids (0 and 0: no such device). Two wheels of one model count as one. */
	OSDS_API bool IsSameModel(const FOsdsUsbDevice& Device, uint16 Vendor, uint16 Product);

	/**
	 * Whether to open the device for our window alone, which force feedback needs: only the one that steers, and only once it
	 * has moved. By then GameInput has seen it move too, if it can, and would have taken it.
	 */
	OSDS_API bool TakesForces(const FOsdsUsbDevice& Device, const FString& SteeringId);

	/** 0 at rest to 1 at the end, with the dead zone; 0 for a device that is unplugged or has not sent anything yet. */
	OSDS_API double ReadPedal(const FOsdsUsbAxis& Axis, TConstArrayView<FOsdsUsbDevice> Devices, double DeadZone);

	/**
	 * One reading from what GameInput has (Game, or null) and the other USB devices. GameInput's wheel steers when there is
	 * one; pedals, a handbrake and a shifter with a USB plug of their own take over what the profile gives them. The same
	 * wheel seen through both (GameVendor, GameProduct) is read once. A wheel nobody has set up counts only once it is
	 * used: until then the pad and the keys steer. False without a wheel. OutSteering is the id of the
	 * USB device that steers, empty when that is GameInput's.
	 */
	OSDS_API bool Merge(const FOsdsWheelReading* Game, uint16 GameVendor, uint16 GameProduct, const FOsdsWheelProfile& Profile,
		TConstArrayView<FOsdsUsbDevice> Devices, FOsdsWheelMergeState& State, FOsdsWheelReading& Out, FString& OutSteering);
}

/**
 * An H shifter's lever against the gear the car is in: when to ask for a gear. Many wheels say they have a shifter when
 * none is plugged in, so the lever counts only once it has moved, and not after a paddle took over.
 */
struct OSDS_API FOsdsPatternShifter
{
	/**
	 * True when the car should be asked for Lever now: the lever moved, or the car refused it before (the clutch was up, or
	 * the car was too fast) and it is worth another try, once a second at most.
	 */
	bool Update(int32 Lever, int32 CarGear, bool bCanShift, double DeltaTimeS);
	/** The driver shifted another way: the lever waits until it moves again. */
	void Yield() { bInUse = false; }

private:
	bool bInUse = false;
	int32 LastLever = MIN_int32;
	double SinceAskS = 0.0;
};

/** The setup: asks for one movement after another and finds which axis or button made it. */
enum class EOsdsWheelStep : uint8
{
	Wake, Left, Right, Centre, Throttle, Brake, Clutch, Handbrake, NextGear, PreviousGear,
	Gear1, Gear2, Gear3, Gear4, Gear5, Gear6, Reverse,
	// Over: saved, nothing moved, the driver stopped it, or GameInput has the wheel and there is nothing else.
	Done, GaveUp, Stopped, NotNeeded
};

class OSDS_API FOsdsWheelSetup
{
public:
	/**
	 * Start keeps the rotation and dead zone of an earlier profile. bGameWheel: GameInput already reads the wheel, so only
	 * pedals, a handbrake and a shifter with a USB plug of their own are asked for, and each may be missing.
	 */
	void Start(const FOsdsWheelProfile& Earlier, bool bGameWheel = false);
	/** The driver has had enough: nothing of it is used. */
	void Stop();
	/** One frame. True when the step changed, so the caller shows the new one. */
	bool Update(TConstArrayView<FOsdsUsbDevice> Devices, double DeltaTimeS);
	EOsdsWheelStep GetStep() const { return Step; }
	bool IsRunning() const { return Step < EOsdsWheelStep::Done; }
	/** What the driver should do now, in plain words. */
	FString GetPrompt() const;
	const FOsdsWheelProfile& GetProfile() const { return Profile; }

private:
	/** A device as it was with everything let go. */
	using FRest = FOsdsUsbDevice;

	void Next(EOsdsWheelStep To);
	/** Something beside the rim was found. */
	bool FoundAny() const;
	/** The axis farthest from its rest, of those that may be used in this step. */
	bool FindMoved(TConstArrayView<FOsdsUsbDevice> Devices, bool bSkipSteer, FOsdsUsbAxis& Out) const;
	bool FindPressed(TConstArrayView<FOsdsUsbDevice> Devices, FOsdsUsbButton& Out) const;
	/** Whether an earlier step took this axis in this direction, or this button. */
	bool IsTaken(const FString& Device, int32 Axis, bool bUp) const;
	bool IsTaken(const FString& Device, int32 Button) const;
	/** True once Value has held still for HoldS. */
	bool IsHeld(double Value, double HoldS, double DeltaTimeS);

	FOsdsWheelProfile Profile;
	EOsdsWheelStep Step = EOsdsWheelStep::Done;
	TArray<FRest> Rest;
	double StepS = 0.0;
	double HeldS = 0.0;
	double HeldValue = 0.0;
	/** The pedal being pressed, and how far it got. */
	FOsdsUsbAxis Found;
	bool bWoke = false;
	bool bGameWheel = false;
	/** Every device's axes added up when the setup began, to see that something was moved; below 0 not read yet. */
	double FirstSum = -1.0;
};
