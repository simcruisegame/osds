// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsWheelProfile.h"
#include "Gameplay/OsdsWheelReading.h"
#include "Templates/UniquePtr.h"

class FOsdsDirectInput;

/** Linear near the centre. Above a quarter of rated torque (tuning estimate), compress
 * smoothly towards full scale so changes in tyre load still reach a low-torque wheel. */
inline double OsdsWheelForce(double RimNm, double RatedNm)
{
	if (!FMath::IsFinite(RimNm) || !FMath::IsFinite(RatedNm) || RatedNm <= 0.0) return 0.0;
	const double Magnitude = FMath::Abs(RimNm) / RatedNm;
	constexpr double Knee = 0.25;
	if (Magnitude <= Knee) return RimNm / RatedNm;
	const double Range = 1.0 - Knee;
	return FMath::Sign(RimNm) * (1.0 - Range * Range / (Range + Magnitude - Knee));
}

/**
 * The first racing wheel GameInput reports (Logitech, Thrustmaster, Fanatec and other wheels with
 * a GameInput or Xbox-compatible driver), and with osds.Wheel.DirectInput the wheels, pedals and shifters that only
 * have a DirectInput driver. Either may be plugged in at any time. It reads the wheel and its pedals directly, so the rim
 * turns the car's steering 1:1 at its real ratio, and drives the wheel's force-feedback motor: a
 * centring spring and a damper whose strength the caller sets each frame, plus a constant force
 * (the tyres' aligning torque, once the physics provides it). Without GameInput (other
 * platforms, or no wheel connected) Poll returns false and nothing happens.
 */
class OSDS_API FOsdsWheelDevice
{
public:
	FOsdsWheelDevice();
	~FOsdsWheelDevice();

	/** Read the wheel; false when none is connected. */
	bool Poll(FOsdsWheelReading& Out);

	/**
	 * Force feedback, each 0..1 of the motor's strength: Spring pulls the rim to centre in
	 * proportion to its angle, Damper resists its speed, Constant pushes it (+ to the right).
	 */
	void SetForces(double Spring, double Damper, double Constant);

	/** Stop every effect (paused game, menus, no car). */
	void Stop();

	/** A one-line description of the wheel for the log and the HUD; empty with none. */
	const FString& GetName() const { return Name; }

	/** GameInput reads the wheel, so the setup need not ask for it. False with osds.Wheel.DirectInput 2. */
	bool HasGameInputWheel() const { return GameVendor != 0 || GameProduct != 0; }
	/** The USB devices DirectInput has now, without GameInput's wheel (none with osds.Wheel.DirectInput 0), as the last Poll left them. */
	TConstArrayView<FOsdsUsbDevice> GetUsbDevices() const { return UsbDevices; }
	const FOsdsWheelProfile& GetProfile() const { return Profile; }
	/** Use this profile from now on, and remember it on this PC. */
	void SetProfile(const FOsdsWheelProfile& NewProfile);

private:
	bool PollGameInput(FOsdsWheelReading& Out);
	void ReleaseGameInput();
	void SetGameInputForces(double Spring, double Damper, double Constant);

	struct FImpl;
	TUniquePtr<FImpl> Impl;
	/** What is steering now, and GameInput's wheel. */
	FString Name;
	FString GameName;
	uint16 GameVendor = 0;
	uint16 GameProduct = 0;

	TUniquePtr<FOsdsDirectInput> Direct;
	TArray<FOsdsUsbDevice> UsbDevices;
	FOsdsWheelProfile Profile;
	bool bProfileRead = false;
	FOsdsWheelMergeState MergeState;
	/** The USB device that steers and takes the forces; empty when that is GameInput's wheel. */
	FString Steering;
};
