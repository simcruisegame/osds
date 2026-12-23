// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsDirectInput.h"

#include "HAL/PlatformTime.h"

#if OSDS_WITH_DIRECTINPUT

#include "Framework/Application/SlateApplication.h"
#include "GenericPlatform/GenericWindow.h"
#include "Null/NullPlatformApplicationMisc.h"
#include "Microsoft/COMPointer.h"
#include "Widgets/SWindow.h"
#include "Windows/WindowsApplication.h"

#include "Windows/AllowWindowsPlatformTypes.h"
THIRD_PARTY_INCLUDES_START
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>
#include <dbt.h>
THIRD_PARTY_INCLUDES_END

DEFINE_LOG_CATEGORY_STATIC(LogOsdsDirectInput, Log, All);

namespace
{
	constexpr LONG AxisMax = 65535;
	/** After Windows says that a device came or went, its drivers need a moment (estimate). */
	constexpr double SettleS = 1.0;
	constexpr double RetryAcquireS = 0.5;
	/** Read-only since another window had it: how often to ask for its forces again. */
	constexpr double RetryForceS = 2.0;
	/** A force is sent when it changed by this much of full: each one is a USB write. */
	constexpr double ForceStep = 0.004;

	/** The eight axes of FOsdsUsbDevice in DIJOYSTATE2. */
	const DWORD AxisOffsets[FOsdsUsbDevice::AxisCount] = {
		static_cast<DWORD>(FIELD_OFFSET(DIJOYSTATE2, lX)), static_cast<DWORD>(FIELD_OFFSET(DIJOYSTATE2, lY)), static_cast<DWORD>(FIELD_OFFSET(DIJOYSTATE2, lZ)),
		static_cast<DWORD>(FIELD_OFFSET(DIJOYSTATE2, lRx)), static_cast<DWORD>(FIELD_OFFSET(DIJOYSTATE2, lRy)), static_cast<DWORD>(FIELD_OFFSET(DIJOYSTATE2, lRz)),
		static_cast<DWORD>(FIELD_OFFSET(DIJOYSTATE2, rglSlider)), static_cast<DWORD>(FIELD_OFFSET(DIJOYSTATE2, rglSlider) + sizeof(LONG)) };

	struct FUsbDevice
	{
		TComPtr<IDirectInputDevice8W> Device;
		TComPtr<IDirectInputEffect> Spring;
		TComPtr<IDirectInputEffect> Damper;
		TComPtr<IDirectInputEffect> Constant;
		FOsdsUsbDevice Info;
		DIJOYSTATE2 First = {};
		bool bHasFirst = false;
		bool bAcquired = false;
		/** Exclusive to this window, which force feedback needs. */
		bool bExclusive = false;
		/** It steers and takes the forces (OsdsWheelInput::TakesForces). */
		bool bWantForces = false;
		double RetryAt = 0.0;
		double Sent[3] = {};
	};

	HWND GameWindow()
	{
		if (!FSlateApplication::IsInitialized()) return nullptr;
		const TSharedPtr<SWindow> Window = FSlateApplication::Get().GetActiveTopLevelWindow();
		return Window.IsValid() && Window->GetNativeWindow().IsValid() ? static_cast<HWND>(Window->GetNativeWindow()->GetOSWindowHandle()) : nullptr;
	}

	BOOL CALLBACK NoteDevice(LPCDIDEVICEINSTANCEW Instance, LPVOID List)
	{
		const DWORD Type = GET_DIDEVICE_TYPE(Instance->dwDevType);
		if (Type != DI8DEVTYPE_GAMEPAD) static_cast<TArray<DIDEVICEINSTANCEW>*>(List)->Add(*Instance);
		return DIENUM_CONTINUE;
	}
}

struct FOsdsDirectInput::FImpl : public IWindowsMessageHandler
{
	TComPtr<IDirectInput8W> Direct;
	TArray<TUniquePtr<FUsbDevice>> Devices;
	/** When to ask for the list again; below 0 not at all. */
	double ListAt = 0.0;
	bool bListening = false;

	FImpl()
	{
		const HRESULT Result = DirectInput8Create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W, reinterpret_cast<void**>(&Direct), nullptr);
		if (FAILED(Result)) UE_LOG(LogOsdsDirectInput, Warning, TEXT("DirectInput did not start (0x%08x)."), static_cast<uint32>(Result));
		if (FWindowsApplication* App = Application())
		{
			App->AddMessageHandler(*this);
			bListening = true;
		}
	}

	virtual ~FImpl()
	{
		if (bListening)
		{
			if (FWindowsApplication* App = Application()) App->RemoveMessageHandler(*this);
		}
		for (const TUniquePtr<FUsbDevice>& Device : Devices) Release(*Device);
	}

	static FWindowsApplication* Application()
	{
		if (!FSlateApplication::IsInitialized() || FNullPlatformApplicationMisc::IsUsingNullApplication()) return nullptr;
		return static_cast<FWindowsApplication*>(FSlateApplication::Get().GetPlatformApplication().Get());
	}

	virtual bool ProcessMessage(HWND, uint32 Message, WPARAM Kind, LPARAM, int32&) override
	{
		// Windows sends this one to every window when any device comes or goes.
		if (Message == WM_DEVICECHANGE && Kind == DBT_DEVNODES_CHANGED) ListAt = FPlatformTime::Seconds() + SettleS;
		return false;
	}

	static void StopEffects(FUsbDevice& Device)
	{
		auto StopEffect = [](TComPtr<IDirectInputEffect>& Effect)
		{
			if (Effect) Effect->Stop();
			Effect.Reset();
		};
		StopEffect(Device.Spring);
		StopEffect(Device.Damper);
		StopEffect(Device.Constant);
	}

	static void Release(FUsbDevice& Device)
	{
		StopEffects(Device);
		if (Device.Device) Device.Device->Unacquire();
		Device.Device.Reset();
	}

	/** Back to Windows and to whoever else reads it, as if it had never been opened. */
	static void LetGo(FUsbDevice& Device)
	{
		if (!Device.bAcquired && !Device.bHasFirst) return;
		StopEffects(Device);
		Device.Device->Unacquire();
		Device.bAcquired = Device.bExclusive = Device.bWantForces = false;
		Device.bHasFirst = Device.Info.bLive = false;
		Device.RetryAt = 0.0;
	}

	void List()
	{
		ListAt = -1.0;
		if (!Direct) return;
		TArray<DIDEVICEINSTANCEW> Found;
		Direct->EnumDevices(DI8DEVCLASS_GAMECTRL, &NoteDevice, &Found, DIEDFL_ATTACHEDONLY);
		auto IdOf = [](const DIDEVICEINSTANCEW& Instance)
		{
			const GUID& G = Instance.guidInstance;
			return FString::Printf(TEXT("%08x-%04x-%04x-%02x%02x%02x%02x%02x%02x%02x%02x"), static_cast<uint32>(G.Data1), static_cast<uint32>(G.Data2), static_cast<uint32>(G.Data3),
				static_cast<uint32>(G.Data4[0]), static_cast<uint32>(G.Data4[1]), static_cast<uint32>(G.Data4[2]), static_cast<uint32>(G.Data4[3]),
				static_cast<uint32>(G.Data4[4]), static_cast<uint32>(G.Data4[5]), static_cast<uint32>(G.Data4[6]), static_cast<uint32>(G.Data4[7]));
		};
		// Gone ones first, then the new ones; a device that stayed keeps its state.
		for (int32 i = Devices.Num() - 1; i >= 0; --i)
		{
			const FString& Id = Devices[i]->Info.Id;
			if (Found.ContainsByPredicate([&](const DIDEVICEINSTANCEW& Instance) { return IdOf(Instance) == Id; })) continue;
			UE_LOG(LogOsdsDirectInput, Display, TEXT("USB device gone: %s"), *Devices[i]->Info.Name);
			Release(*Devices[i]);
			Devices.RemoveAt(i);
		}
		for (const DIDEVICEINSTANCEW& Instance : Found)
		{
			const FString Id = IdOf(Instance);
			if (Devices.ContainsByPredicate([&Id](const TUniquePtr<FUsbDevice>& Device) { return Device->Info.Id == Id; })) continue;
			Open(Instance, Id);
		}
	}

	void Open(const DIDEVICEINSTANCEW& Instance, const FString& Id)
	{
		TUniquePtr<FUsbDevice> New = MakeUnique<FUsbDevice>();
		if (FAILED(Direct->CreateDevice(Instance.guidInstance, &New->Device, nullptr)) || !New->Device) return;
		DIPROPGUIDANDPATH Path = {};
		Path.diph.dwSize = sizeof(Path);
		Path.diph.dwHeaderSize = sizeof(DIPROPHEADER);
		Path.diph.dwHow = DIPH_DEVICE;
		// An Xbox controller under another name: XInput reads it (Microsoft: its path has IG_ in it).
		if (SUCCEEDED(New->Device->GetProperty(DIPROP_GUIDANDPATH, &Path.diph)) && FString(Path.wszPath).Contains(TEXT("&ig_"))) return;
		if (FAILED(New->Device->SetDataFormat(&c_dfDIJoystick2))) return;
		DIPROPRANGE Range = {};
		Range.diph.dwSize = sizeof(Range);
		Range.diph.dwHeaderSize = sizeof(DIPROPHEADER);
		Range.diph.dwHow = DIPH_DEVICE;
		Range.lMin = 0;
		Range.lMax = AxisMax;
		New->Device->SetProperty(DIPROP_RANGE, &Range.diph);

		New->Info.Id = Id;
		New->Info.Name = FString(Instance.tszProductName).TrimStartAndEnd();
		// A HID product GUID starts with the USB ids: product in the high word, vendor in the low one.
		New->Info.Vendor = static_cast<uint16>(Instance.guidProduct.Data1 & 0xffff);
		New->Info.Product = static_cast<uint16>(Instance.guidProduct.Data1 >> 16);
		New->Info.bWheel = GET_DIDEVICE_TYPE(Instance.dwDevType) == DI8DEVTYPE_DRIVING;
		DIDEVCAPS Caps = {};
		Caps.dwSize = sizeof(Caps);
		New->Info.bForceFeedback = SUCCEEDED(New->Device->GetCapabilities(&Caps)) && (Caps.dwFlags & DIDC_FORCEFEEDBACK) != 0;
		UE_LOG(LogOsdsDirectInput, Display, TEXT("USB device: %s (%04x:%04x)%s%s, %u axes, %u buttons"), *New->Info.Name, New->Info.Vendor, New->Info.Product,
			New->Info.bWheel ? TEXT(", a wheel") : TEXT(""), New->Info.bForceFeedback ? TEXT(", force feedback") : TEXT(""),
			static_cast<uint32>(Caps.dwAxes), static_cast<uint32>(Caps.dwButtons));
		Devices.Add(MoveTemp(New));
	}

	/** Force feedback needs the device for this window alone while it is in front; reading does not. */
	static bool Acquire(FUsbDevice& Device, double Now)
	{
		if (Device.bAcquired) return true;
		if (Now < Device.RetryAt) return false;
		Device.RetryAt = Now + RetryAcquireS;
		const HWND Window = GameWindow();
		if (!Window) return false;
		Device.Device->Unacquire();
		Device.bExclusive = Device.bWantForces && SUCCEEDED(Device.Device->SetCooperativeLevel(Window, DISCL_EXCLUSIVE | DISCL_FOREGROUND));
		if (Device.bExclusive)
		{
			// The driver's own centring spring off: the game's forces take its place.
			DIPROPDWORD Centre = {};
			Centre.diph.dwSize = sizeof(Centre);
			Centre.diph.dwHeaderSize = sizeof(DIPROPHEADER);
			Centre.diph.dwHow = DIPH_DEVICE;
			Centre.dwData = DIPROPAUTOCENTER_OFF;
			Device.Device->SetProperty(DIPROP_AUTOCENTER, &Centre.diph);
			Device.bExclusive = SUCCEEDED(Device.Device->Acquire());
		}
		if (!Device.bExclusive)
		{
			if (FAILED(Device.Device->SetCooperativeLevel(Window, DISCL_NONEXCLUSIVE | DISCL_BACKGROUND)) || FAILED(Device.Device->Acquire())) return false;
		}
		Device.bAcquired = true;
		if (Device.bExclusive) StartEffects(Device);
		return true;
	}

	static DIEFFECT EffectOf(DWORD* Axis, LONG* Direction, void* Params, DWORD ParamsSize)
	{
		DIEFFECT Effect = {};
		Effect.dwSize = sizeof(Effect);
		Effect.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
		Effect.dwDuration = INFINITE;
		Effect.dwGain = DI_FFNOMINALMAX;
		Effect.dwTriggerButton = DIEB_NOTRIGGER;
		Effect.cAxes = 1;
		Effect.rgdwAxes = Axis;
		Effect.rglDirection = Direction;
		Effect.cbTypeSpecificParams = ParamsSize;
		Effect.lpvTypeSpecificParams = Params;
		return Effect;
	}

	static void StartEffects(FUsbDevice& Device)
	{
		DWORD Axis = static_cast<DWORD>(FIELD_OFFSET(DIJOYSTATE2, lX));
		LONG Direction = 0;
		DICONDITION Condition = {};
		Condition.dwPositiveSaturation = Condition.dwNegativeSaturation = DI_FFNOMINALMAX;
		DICONSTANTFORCE Force = {};
		const DIEFFECT ConditionEffect = EffectOf(&Axis, &Direction, &Condition, sizeof(Condition));
		const DIEFFECT ForceEffect = EffectOf(&Axis, &Direction, &Force, sizeof(Force));
		if (!Device.Spring) Device.Device->CreateEffect(GUID_Spring, &ConditionEffect, &Device.Spring, nullptr);
		if (!Device.Damper) Device.Device->CreateEffect(GUID_Damper, &ConditionEffect, &Device.Damper, nullptr);
		if (!Device.Constant) Device.Device->CreateEffect(GUID_ConstantForce, &ForceEffect, &Device.Constant, nullptr);
		// Another program, or a window that was away, may have stopped them.
		if (Device.Spring) Device.Spring->Start(1, 0);
		if (Device.Damper) Device.Damper->Start(1, 0);
		if (Device.Constant) Device.Constant->Start(1, 0);
		// Send all three again.
		for (double& Sent : Device.Sent) Sent = -10.0;
	}

	static void Send(FUsbDevice& Device, const double (&Want)[3])
	{
		if (!Device.bAcquired || !Device.bExclusive) return;
		DWORD Axis = static_cast<DWORD>(FIELD_OFFSET(DIJOYSTATE2, lX));
		LONG Direction = 0;
		IDirectInputEffect* Effects[3] = { Device.Spring.Get(), Device.Damper.Get(), Device.Constant.Get() };
		for (int32 i = 0; i < 3; ++i)
		{
			// Zero is always sent: a stopped game leaves no force on the rim.
			if (!Effects[i] || (FMath::Abs(Want[i] - Device.Sent[i]) < ForceStep && (Want[i] != 0.0 || Device.Sent[i] == 0.0))) continue;
			const LONG Size = static_cast<LONG>(FMath::RoundToInt32(FMath::Clamp(Want[i], -1.0, 1.0) * DI_FFNOMINALMAX));
			DICONDITION Condition = {};
			Condition.lPositiveCoefficient = Condition.lNegativeCoefficient = Size;
			Condition.dwPositiveSaturation = Condition.dwNegativeSaturation = DI_FFNOMINALMAX;
			DICONSTANTFORCE Force = {};
			Force.lMagnitude = Size;
			const DIEFFECT Effect = i < 2 ? EffectOf(&Axis, &Direction, &Condition, sizeof(Condition)) : EffectOf(&Axis, &Direction, &Force, sizeof(Force));
			if (SUCCEEDED(Effects[i]->SetParameters(&Effect, DIEP_TYPESPECIFICPARAMS))) Device.Sent[i] = Want[i];
		}
	}

	void Read(FUsbDevice& Device, double Now)
	{
		// Another one steers now: no longer for this window alone.
		if (Device.bAcquired && Device.bExclusive && !Device.bWantForces)
		{
			StopEffects(Device);
			Device.bAcquired = false;
		}
		// It steers now, or the window is back in front after Alt+Tab: take the forces.
		if (Device.bAcquired && Device.bWantForces && !Device.bExclusive && Now >= Device.RetryAt + RetryForceS)
		{
			const HWND Window = GameWindow();
			if (Window && GetForegroundWindow() == Window) Device.bAcquired = false;
		}
		if (!Acquire(Device, Now)) return;
		DIJOYSTATE2 State = {};
		Device.Device->Poll();
		const HRESULT Result = Device.Device->GetDeviceState(sizeof(State), &State);
		if (FAILED(Result))
		{
			// Alt+Tab, or unplugged: let go, try again soon, and look at the list when it was the plug.
			Device.bAcquired = false;
			if (Result == DIERR_UNPLUGGED && ListAt < 0.0) ListAt = Now + SettleS;
			return;
		}
		if (!Device.bHasFirst)
		{
			Device.First = State;
			Device.bHasFirst = true;
		}
		Device.Info.bLive = Device.Info.bLive || FMemory::Memcmp(&State, &Device.First, sizeof(State)) != 0;
		for (int32 i = 0; i < FOsdsUsbDevice::AxisCount; ++i)
		{
			LONG Value = 0;
			FMemory::Memcpy(&Value, reinterpret_cast<const uint8*>(&State) + AxisOffsets[i], sizeof(Value));
			Device.Info.Axes[i] = FMath::Clamp(static_cast<double>(Value) / AxisMax, 0.0, 1.0);
		}
		FMemory::Memzero(Device.Info.Buttons, sizeof(Device.Info.Buttons));
		for (int32 i = 0; i < FOsdsUsbDevice::ButtonCount; ++i)
		{
			if (State.rgbButtons[i] & 0x80) Device.Info.Buttons[i / 32] |= 1u << (i % 32);
		}
	}
};

FOsdsDirectInput::FOsdsDirectInput() : Impl(MakeUnique<FImpl>()) {}
FOsdsDirectInput::~FOsdsDirectInput() = default;

void FOsdsDirectInput::Poll(TArray<FOsdsUsbDevice>& Out, uint16 GameVendor, uint16 GameProduct)
{
	const double Now = FPlatformTime::Seconds();
	if (Impl->ListAt >= 0.0 && Now >= Impl->ListAt) Impl->List();
	Out.Reset();
	for (const TUniquePtr<FUsbDevice>& Device : Impl->Devices)
	{
		// GameInput may find its wheel later than we do.
		if (OsdsWheelInput::IsSameModel(Device->Info, GameVendor, GameProduct))
		{
			FImpl::LetGo(*Device);
			continue;
		}
		Impl->Read(*Device, Now);
		Out.Add(Device->Info);
		// While it cannot be read (another window is in front) nothing is pressed.
		if (!Device->bAcquired)
		{
			Out.Last().bLive = false;
			FMemory::Memzero(Out.Last().Buttons, sizeof(Out.Last().Buttons));
		}
	}
}

void FOsdsDirectInput::SetForces(const FString& DeviceId, double Spring, double Damper, double Constant)
{
	for (const TUniquePtr<FUsbDevice>& Device : Impl->Devices)
	{
		const bool bThis = Device->Info.Id == DeviceId;
		Device->bWantForces = OsdsWheelInput::TakesForces(Device->Info, DeviceId);
		const double Want[3] = { bThis ? Spring : 0.0, bThis ? Damper : 0.0, bThis ? Constant : 0.0 };
		FImpl::Send(*Device, Want);
	}
}

#include "Windows/HideWindowsPlatformTypes.h"

#else

struct FOsdsDirectInput::FImpl {};
FOsdsDirectInput::FOsdsDirectInput() = default;
FOsdsDirectInput::~FOsdsDirectInput() = default;
void FOsdsDirectInput::Poll(TArray<FOsdsUsbDevice>& Out, uint16, uint16) { Out.Reset(); }
void FOsdsDirectInput::SetForces(const FString&, double, double, double) {}

#endif
