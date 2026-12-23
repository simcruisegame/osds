// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsWheelProfile.h"
#include "Templates/UniquePtr.h"

/**
 * USB wheels, pedals, shifters and handbrakes through DirectInput 8, for those that GameInput does not report as a racing
 * wheel. Gamepads are left out. Game thread only. Nothing happens on other platforms.
 *
 * Windows is asked for the list of devices once, and again when it says that one came or went: the list takes too long to
 * ask for each frame.
 */
class FOsdsDirectInput
{
public:
	FOsdsDirectInput();
	~FOsdsDirectInput();

	/** Every device as it is now, but not GameInput's wheel (its USB ids, 0 for none): that one is let go and left alone. */
	void Poll(TArray<FOsdsUsbDevice>& Out, uint16 GameVendor, uint16 GameProduct);
	/** Force feedback on one device, as FOsdsWheelDevice::SetForces; the others get none. Only this
	 *  device, once it has moved, is opened for our window alone; every other one is only read. */
	void SetForces(const FString& DeviceId, double Spring, double Damper, double Constant);

private:
	struct FImpl;
	TUniquePtr<FImpl> Impl;
};
