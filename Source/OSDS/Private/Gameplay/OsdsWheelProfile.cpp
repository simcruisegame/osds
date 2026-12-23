// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsWheelProfile.h"

#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
	// The setup's own limits (tuning estimates).
	constexpr double MovedShare = 0.3;       // an axis that went this far from rest was moved on purpose
	constexpr double BackShare = 0.1;        // a pedal this near its rest is let go
	constexpr double StillBand = 0.02;       // an axis inside this is held still
	constexpr double HoldAtLockS = 0.6;
	constexpr double QuietS = 1.5;
	constexpr double SkipAfterS = 8.0;       // what not every wheel has
	constexpr double GiveUpAfterS = 45.0;
	constexpr double FullMargin = 0.97;      // a little less than the hardest press is full, so full can be reached again
	constexpr double LeverAskEveryS = 1.0;

	const FOsdsUsbDevice* FindDevice(TConstArrayView<FOsdsUsbDevice> Devices, const FString& Id)
	{
		if (Id.IsEmpty()) return nullptr;
		for (const FOsdsUsbDevice& Device : Devices)
		{
			if (Device.Id == Id) return &Device;
		}
		return nullptr;
	}

	bool IsDown(const FOsdsUsbButton& Button, TConstArrayView<FOsdsUsbDevice> Devices)
	{
		const FOsdsUsbDevice* Device = Button.IsSet() ? FindDevice(Devices, Button.Device) : nullptr;
		return Device && Device->IsDown(Button.Button);
	}

	/** An axis that moved by this much of its travel is in use, not noise: 18 degrees of a 900-degree rim (estimate). */
	constexpr double UsedShare = 0.02;

	double ReadSteer(const FOsdsWheelProfile& Profile, const FOsdsUsbDevice& Device)
	{
		if (!Device.bLive || Profile.Steer.Axis < 0 || Profile.Steer.Axis >= FOsdsUsbDevice::AxisCount) return 0.0;
		const double FromCentre = Device.Axes[Profile.Steer.Axis] - Profile.Steer.Rest;
		const double ToRight = Profile.Steer.Full - Profile.Steer.Rest;
		const double ToLeft = Profile.SteerLeft - Profile.Steer.Rest;
		const bool bRight = FromCentre * ToRight > 0.0;
		const double Span = FMath::Abs(bRight ? ToRight : ToLeft);
		return Span > 1.0e-3 ? FMath::Clamp((bRight ? 1.0 : -1.0) * FMath::Abs(FromCentre) / Span, -1.0, 1.0) : 0.0;
	}

	TSharedRef<FJsonObject> AxisJson(const FOsdsUsbAxis& Axis)
	{
		TSharedRef<FJsonObject> Out = MakeShared<FJsonObject>();
		Out->SetStringField(TEXT("device"), Axis.Device);
		Out->SetNumberField(TEXT("axis"), Axis.Axis);
		Out->SetNumberField(TEXT("rest"), Axis.Rest);
		Out->SetNumberField(TEXT("full"), Axis.Full);
		return Out;
	}

	TSharedRef<FJsonObject> ButtonJson(const FOsdsUsbButton& Button)
	{
		TSharedRef<FJsonObject> Out = MakeShared<FJsonObject>();
		Out->SetStringField(TEXT("device"), Button.Device);
		Out->SetNumberField(TEXT("button"), Button.Button);
		return Out;
	}

	bool ReadNumber(const FJsonObject& Json, const TCHAR* Key, double Min, double Max, double& Out)
	{
		double Value = 0.0;
		if (!Json.TryGetNumberField(Key, Value) || !FMath::IsFinite(Value) || Value < Min || Value > Max) return false;
		Out = Value;
		return true;
	}

	/** Left unset when the field is missing; false when it is there and wrong. */
	bool ReadAxis(const FJsonObject& Json, const TCHAR* Key, FOsdsUsbAxis& Out)
	{
		const TSharedPtr<FJsonObject>* Field = nullptr;
		if (!Json.TryGetObjectField(Key, Field) || !Field || !Field->IsValid()) return true;
		double Axis = 0.0;
		if (!(*Field)->TryGetStringField(TEXT("device"), Out.Device) || !ReadNumber(**Field, TEXT("axis"), 0.0, FOsdsUsbDevice::AxisCount - 1, Axis) ||
			!ReadNumber(**Field, TEXT("rest"), 0.0, 1.0, Out.Rest) || !ReadNumber(**Field, TEXT("full"), 0.0, 1.0, Out.Full)) return false;
		Out.Axis = FMath::RoundToInt32(Axis);
		return true;
	}

	bool ReadButton(const FJsonObject& Json, const TCHAR* Key, FOsdsUsbButton& Out)
	{
		const TSharedPtr<FJsonObject>* Field = nullptr;
		if (!Json.TryGetObjectField(Key, Field) || !Field || !Field->IsValid()) return true;
		double Button = 0.0;
		if (!(*Field)->TryGetStringField(TEXT("device"), Out.Device) || !ReadNumber(**Field, TEXT("button"), 0.0, FOsdsUsbDevice::ButtonCount - 1, Button)) return false;
		Out.Button = FMath::RoundToInt32(Button);
		return true;
	}
}

bool FOsdsWheelProfile::HasShifter() const
{
	for (const FOsdsUsbButton& Gear : Gears)
	{
		if (Gear.IsSet()) return true;
	}
	return false;
}

FString FOsdsWheelProfile::ToJson() const
{
	const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetNumberField(TEXT("version"), 1);
	Root->SetNumberField(TEXT("rotation_deg"), RotationDeg);
	Root->SetNumberField(TEXT("pedal_dead_zone"), PedalDeadZone);
	Root->SetNumberField(TEXT("steer_left"), SteerLeft);
	auto PutAxis = [&Root](const TCHAR* Key, const FOsdsUsbAxis& Axis) { if (Axis.IsSet()) Root->SetObjectField(Key, AxisJson(Axis)); };
	PutAxis(TEXT("steer"), Steer);
	PutAxis(TEXT("throttle"), Throttle);
	PutAxis(TEXT("brake"), Brake);
	PutAxis(TEXT("clutch"), Clutch);
	PutAxis(TEXT("handbrake"), Handbrake);
	auto PutButton = [&Root](const FString& Key, const FOsdsUsbButton& Button) { if (Button.IsSet()) Root->SetObjectField(Key, ButtonJson(Button)); };
	PutButton(TEXT("next_gear"), NextGear);
	PutButton(TEXT("previous_gear"), PreviousGear);
	for (int32 i = 0; i < GearCount; ++i) PutButton(FString::Printf(TEXT("gear_%d"), i), Gears[i]);
	FString Text;
	const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Text);
	FJsonSerializer::Serialize(Root, Writer);
	return Text;
}

bool FOsdsWheelProfile::FromJson(const FString& Text)
{
	TSharedPtr<FJsonObject> Root;
	if (Text.IsEmpty() || !FJsonSerializer::Deserialize(TJsonReaderFactory<TCHAR>::Create(Text), Root) || !Root.IsValid()) return false;
	double Version = 0.0;
	FOsdsWheelProfile Read;
	if (!ReadNumber(*Root, TEXT("version"), 1.0, 1.0, Version) || !ReadNumber(*Root, TEXT("rotation_deg"), 90.0, 2520.0, Read.RotationDeg) ||
		!ReadNumber(*Root, TEXT("pedal_dead_zone"), 0.0, 0.3, Read.PedalDeadZone) || !ReadNumber(*Root, TEXT("steer_left"), 0.0, 1.0, Read.SteerLeft)) return false;
	if (!ReadAxis(*Root, TEXT("steer"), Read.Steer) || !ReadAxis(*Root, TEXT("throttle"), Read.Throttle) || !ReadAxis(*Root, TEXT("brake"), Read.Brake) ||
		!ReadAxis(*Root, TEXT("clutch"), Read.Clutch) || !ReadAxis(*Root, TEXT("handbrake"), Read.Handbrake) ||
		!ReadButton(*Root, TEXT("next_gear"), Read.NextGear) || !ReadButton(*Root, TEXT("previous_gear"), Read.PreviousGear)) return false;
	for (int32 i = 0; i < GearCount; ++i)
	{
		if (!ReadButton(*Root, *FString::Printf(TEXT("gear_%d"), i), Read.Gears[i])) return false;
	}
	*this = Read;
	return true;
}

FOsdsWheelProfile FOsdsWheelProfile::Guess(const FOsdsUsbDevice& Wheel)
{
	FOsdsWheelProfile Out;
	auto Axis = [&Wheel](int32 Index, double Rest, double Full)
	{
		FOsdsUsbAxis A;
		A.Device = Wheel.Id;
		A.Axis = Index;
		A.Rest = Rest;
		A.Full = Full;
		return A;
	};
	// Every racing wheel turns the X axis, left to right.
	Out.Steer = Axis(0, 0.5, 1.0);
	Out.SteerLeft = 0.0;
	// Logitech (USB vendor 046d; G25, G27, G29): throttle on Y, brake on Rz, clutch on the first slider, each high when let
	// go; the right paddle is button 5 and the left one button 6. From players' tables, not tried on a wheel (estimate).
	if (Wheel.Vendor == 0x046d)
	{
		Out.Throttle = Axis(1, 1.0, 0.0);
		Out.Brake = Axis(5, 1.0, 0.0);
		Out.Clutch = Axis(6, 1.0, 0.0);
		Out.NextGear = { Wheel.Id, 4 };
		Out.PreviousGear = { Wheel.Id, 5 };
	}
	// Other makers' pedals sit on different axes for each model, and a wrong guess is a car that drives off by itself. The
	// setup finds them.
	return Out;
}

bool OsdsWheelInput::IsSameModel(const FOsdsUsbDevice& Device, uint16 Vendor, uint16 Product)
{
	return (Vendor != 0 || Product != 0) && Device.Vendor == Vendor && Device.Product == Product;
}

bool OsdsWheelInput::TakesForces(const FOsdsUsbDevice& Device, const FString& SteeringId)
{
	return Device.bForceFeedback && Device.bLive && !SteeringId.IsEmpty() && Device.Id == SteeringId;
}

double OsdsWheelInput::ReadPedal(const FOsdsUsbAxis& Axis, TConstArrayView<FOsdsUsbDevice> Devices, double DeadZone)
{
	const FOsdsUsbDevice* Device = Axis.IsSet() && Axis.Axis < FOsdsUsbDevice::AxisCount ? FindDevice(Devices, Axis.Device) : nullptr;
	const double Span = Axis.Full - Axis.Rest;
	if (!Device || !Device->bLive || FMath::Abs(Span) < 1.0e-3) return 0.0;
	const double Share = (Device->Axes[Axis.Axis] - Axis.Rest) / Span;
	const double Dead = FMath::Clamp(DeadZone, 0.0, 0.3);
	return FMath::Clamp((Share - Dead) / (1.0 - 2.0 * Dead), 0.0, 1.0);
}

bool OsdsWheelInput::Merge(const FOsdsWheelReading* Game, uint16 GameVendor, uint16 GameProduct, const FOsdsWheelProfile& Profile,
	TConstArrayView<FOsdsUsbDevice> AllDevices, FOsdsWheelMergeState& State, FOsdsWheelReading& Out, FString& OutSteering)
{
	OutSteering.Reset();
	TArray<FOsdsUsbDevice> Devices;
	for (const FOsdsUsbDevice& Device : AllDevices)
	{
		// GameInput already reads this one.
		if (Game && IsSameModel(Device, GameVendor, GameProduct)) continue;
		Devices.Add(Device);
	}
	FOsdsWheelProfile Used = Profile;
	if (Game)
	{
		Out = *Game;
	}
	else
	{
		Out = FOsdsWheelReading();
		const FOsdsUsbDevice* Wheel = Profile.Steer.IsSet() ? FindDevice(Devices, Profile.Steer.Device) : nullptr;
		if (!Wheel)
		{
			// No wheel from the profile: the first other one, with what is known of its maker. Pedals of their own stay as set.
			const FOsdsUsbDevice* Other = Devices.FindByPredicate([](const FOsdsUsbDevice& Device) { return Device.bWheel; });
			if (!Other)
			{
				State = FOsdsWheelMergeState();
				return false;
			}
			// One that only lies there must not hold the steering straight for a player with a pad or keys.
			if (State.UnsetWheel != Other->Id)
			{
				State = FOsdsWheelMergeState();
				if (!Other->bLive) return false;
				State.UnsetWheel = Other->Id;
				for (int32 i = 0; i < FOsdsUsbDevice::AxisCount; ++i) State.UnsetFrom[i] = Other->Axes[i];
			}
			for (int32 i = 0; i < FOsdsUsbDevice::AxisCount && Other->bLive && !State.bUnsetUsed; ++i)
			{
				State.bUnsetUsed = FMath::Abs(Other->Axes[i] - State.UnsetFrom[i]) > UsedShare;
			}
			if (!State.bUnsetUsed) return false;
			Wheel = Other;
			Used = FOsdsWheelProfile::Guess(*Other);
			Used.RotationDeg = Profile.RotationDeg;
			Used.PedalDeadZone = Profile.PedalDeadZone;
			auto Keep = [&Devices](const auto& Set, auto& Into) { if (Set.IsSet() && FindDevice(Devices, Set.Device)) Into = Set; };
			Keep(Profile.Throttle, Used.Throttle);
			Keep(Profile.Brake, Used.Brake);
			Keep(Profile.Clutch, Used.Clutch);
			Keep(Profile.Handbrake, Used.Handbrake);
			Keep(Profile.NextGear, Used.NextGear);
			Keep(Profile.PreviousGear, Used.PreviousGear);
			for (int32 i = 0; i < FOsdsWheelProfile::GearCount; ++i) Keep(Profile.Gears[i], Used.Gears[i]);
		}
		OutSteering = Wheel->Id;
		Out.Wheel = ReadSteer(Used, *Wheel);
		Out.HalfRotationDeg = 0.5 * Used.RotationDeg;
	}
	auto Pedal = [&Devices, &Used](const FOsdsUsbAxis& Axis, double& Into)
	{
		if (!Axis.IsSet() || !FindDevice(Devices, Axis.Device)) return false;
		Into = ReadPedal(Axis, Devices, Used.PedalDeadZone);
		return true;
	};
	Pedal(Used.Throttle, Out.Throttle);
	Pedal(Used.Brake, Out.Brake);
	Out.bHasClutch |= Pedal(Used.Clutch, Out.Clutch);
	Pedal(Used.Handbrake, Out.Handbrake);

	const bool bNext = IsDown(Used.NextGear, Devices), bPrevious = IsDown(Used.PreviousGear, Devices);
	Out.bNextGear |= bNext && !State.bNext && State.bPrimed;
	Out.bPreviousGear |= bPrevious && !State.bPrevious && State.bPrimed;
	State.bNext = bNext;
	State.bPrevious = bPrevious;
	State.bPrimed = true;

	bool bUsbShifter = false;
	for (int32 i = 0; i < FOsdsWheelProfile::GearCount; ++i)
	{
		const FOsdsUsbButton& Gear = Used.Gears[i];
		if (!Gear.IsSet() || !FindDevice(Devices, Gear.Device)) continue;
		if (!bUsbShifter)
		{
			// The lever is in neutral unless one of its switches is down.
			bUsbShifter = true;
			Out.bHasPatternShifter = true;
			Out.PatternShifterGear = 0;
		}
		if (IsDown(Gear, Devices)) Out.PatternShifterGear = i == 0 ? -1 : i;
	}
	return true;
}

bool FOsdsPatternShifter::Update(int32 Lever, int32 CarGear, bool bCanShift, double DeltaTimeS)
{
	SinceAskS += DeltaTimeS;
	const bool bFirst = LastLever == MIN_int32;
	const bool bMoved = !bFirst && Lever != LastLever;
	LastLever = Lever;
	if (bFirst)
	{
		SinceAskS = 0.0;
		return false;
	}
	bInUse |= bMoved;
	if (Lever == CarGear || !bInUse) return false;
	if (bMoved || (bCanShift && SinceAskS >= LeverAskEveryS))
	{
		SinceAskS = 0.0;
		return true;
	}
	return false;
}

void FOsdsWheelSetup::Start(const FOsdsWheelProfile& Earlier, bool bInGameWheel)
{
	bGameWheel = bInGameWheel;
	Profile = FOsdsWheelProfile();
	if (bGameWheel)
	{
		// Another wheel that was set up before keeps its rim.
		Profile.Steer = Earlier.Steer;
		Profile.SteerLeft = Earlier.SteerLeft;
	}
	Profile.RotationDeg = Earlier.RotationDeg;
	Profile.PedalDeadZone = Earlier.PedalDeadZone;
	Rest.Reset();
	bWoke = false;
	FirstSum = -1.0;
	Next(EOsdsWheelStep::Wake);
}

void FOsdsWheelSetup::Stop()
{
	if (IsRunning()) Next(EOsdsWheelStep::Stopped);
}

bool FOsdsWheelSetup::FoundAny() const
{
	return Profile.Throttle.IsSet() || Profile.Brake.IsSet() || Profile.Clutch.IsSet() || Profile.Handbrake.IsSet() ||
		Profile.NextGear.IsSet() || Profile.PreviousGear.IsSet() || Profile.HasShifter();
}

void FOsdsWheelSetup::Next(EOsdsWheelStep To)
{
	Step = To;
	StepS = 0.0;
	HeldS = 0.0;
	HeldValue = -1.0;
	Found = FOsdsUsbAxis();
}

bool FOsdsWheelSetup::IsTaken(const FString& Device, int32 Axis, bool bUp) const
{
	for (const FOsdsUsbAxis* Used : { &Profile.Throttle, &Profile.Brake, &Profile.Clutch, &Profile.Handbrake })
	{
		if (Used->Axis == Axis && Used->Device == Device && (Used->Full > Used->Rest) == bUp) return true;
	}
	return false;
}

bool FOsdsWheelSetup::IsTaken(const FString& Device, int32 Button) const
{
	auto Same = [&Device, Button](const FOsdsUsbButton& Used) { return Used.Button == Button && Used.Device == Device; };
	if (Same(Profile.NextGear) || Same(Profile.PreviousGear)) return true;
	for (const FOsdsUsbButton& Gear : Profile.Gears)
	{
		if (Same(Gear)) return true;
	}
	return false;
}

bool FOsdsWheelSetup::FindMoved(TConstArrayView<FOsdsUsbDevice> Devices, bool bSkipSteer, FOsdsUsbAxis& Out) const
{
	double Most = MovedShare;
	bool bFound = false;
	for (const FOsdsUsbDevice& Device : Devices)
	{
		const FOsdsUsbDevice* Was = Device.bLive ? FindDevice(Rest, Device.Id) : nullptr;
		if (!Was) continue;
		for (int32 i = 0; i < FOsdsUsbDevice::AxisCount; ++i)
		{
			const double Moved = Device.Axes[i] - Was->Axes[i];
			if (FMath::Abs(Moved) <= Most) continue;
			if (bSkipSteer && ((i == Profile.Steer.Axis && Device.Id == Profile.Steer.Device) || IsTaken(Device.Id, i, Moved > 0.0))) continue;
			Most = FMath::Abs(Moved);
			Out.Device = Device.Id;
			Out.Axis = i;
			Out.Rest = Was->Axes[i];
			Out.Full = Device.Axes[i];
			bFound = true;
		}
	}
	return bFound;
}

bool FOsdsWheelSetup::FindPressed(TConstArrayView<FOsdsUsbDevice> Devices, FOsdsUsbButton& Out) const
{
	for (const FOsdsUsbDevice& Device : Devices)
	{
		const FOsdsUsbDevice* Was = FindDevice(Rest, Device.Id);
		for (int32 i = 0; i < FOsdsUsbDevice::ButtonCount; ++i)
		{
			if (!Device.IsDown(i) || (Was && Was->IsDown(i)) || IsTaken(Device.Id, i)) continue;
			Out.Device = Device.Id;
			Out.Button = i;
			return true;
		}
	}
	return false;
}

bool FOsdsWheelSetup::IsHeld(double Value, double HoldS, double DeltaTimeS)
{
	if (FMath::Abs(Value - HeldValue) > StillBand)
	{
		HeldValue = Value;
		HeldS = 0.0;
		return false;
	}
	HeldS += DeltaTimeS;
	return HeldS >= HoldS;
}

bool FOsdsWheelSetup::Update(TConstArrayView<FOsdsUsbDevice> Devices, double DeltaTimeS)
{
	if (!IsRunning()) return false;
	StepS += DeltaTimeS;
	const EOsdsWheelStep Now = Step;
	auto After = [Now](int32 Steps = 1) { return static_cast<EOsdsWheelStep>(static_cast<uint8>(Now) + Steps); };

	if (Now == EOsdsWheelStep::Wake)
	{
		// Every device sends its first report, then all is let go: that is the rest every later step measures from.
		double Sum = 0.0;
		bool bAnyLive = false, bAnyDown = false;
		for (const FOsdsUsbDevice& Device : Devices)
		{
			bAnyLive |= Device.bLive;
			for (const double Axis : Device.Axes) Sum += Axis;
			for (const uint32 Buttons : Device.Buttons) bAnyDown |= Buttons != 0;
		}
		if (FirstSum < 0.0) FirstSum = Sum;
		if (bAnyLive && FMath::Abs(Sum - FirstSum) > MovedShare) bWoke = true;
		// Beside GameInput's wheel there may be only a gear lever, which has no axis to move.
		if (bGameWheel && bAnyLive && bAnyDown) bWoke = true;
		if (bGameWheel && Devices.IsEmpty() && StepS > SkipAfterS)
		{
			Next(EOsdsWheelStep::NotNeeded);
			return true;
		}
		if (bWoke && StepS > 2.0 * QuietS && IsHeld(Sum, QuietS, DeltaTimeS))
		{
			for (const FOsdsUsbDevice& Device : Devices)
			{
				if (Device.bLive) Rest.Add(Device);
			}
			Next(bGameWheel ? EOsdsWheelStep::Throttle : After());
			return true;
		}
	}
	else
	{
		// One that wakes later: its first report is as near to rest as we will see it.
		for (const FOsdsUsbDevice& Device : Devices)
		{
			if (Device.bLive && !FindDevice(Rest, Device.Id)) Rest.Add(Device);
		}
	}

	switch (Now)
	{
	case EOsdsWheelStep::Left:
	{
		FOsdsUsbAxis Moved;
		if (FindMoved(Devices, false, Moved) && IsHeld(Moved.Full, HoldAtLockS, DeltaTimeS))
		{
			Profile.Steer = Moved;
			Profile.SteerLeft = Moved.Full;
			Next(After());
			return true;
		}
		break;
	}
	case EOsdsWheelStep::Right:
	{
		const FOsdsUsbDevice* Device = FindDevice(Devices, Profile.Steer.Device);
		const double At = Device ? Device->Axes[Profile.Steer.Axis] : Profile.SteerLeft;
		// Past the middle, on the other side from the left lock.
		const bool bAcross = FMath::Abs(At - Profile.SteerLeft) > 2.0 * MovedShare;
		if (bAcross && IsHeld(At, HoldAtLockS, DeltaTimeS))
		{
			Profile.Steer.Full = At;
			Next(After());
			return true;
		}
		break;
	}
	case EOsdsWheelStep::Centre:
	{
		const FOsdsUsbDevice* Device = FindDevice(Devices, Profile.Steer.Device);
		const double Middle = 0.5 * (Profile.SteerLeft + Profile.Steer.Full);
		const double At = Device ? Device->Axes[Profile.Steer.Axis] : Profile.SteerLeft;
		if (FMath::Abs(At - Middle) < BackShare && IsHeld(At, HoldAtLockS, DeltaTimeS))
		{
			Profile.Steer.Rest = At;
			Next(After());
			return true;
		}
		break;
	}
	case EOsdsWheelStep::Throttle:
	case EOsdsWheelStep::Brake:
	case EOsdsWheelStep::Clutch:
	case EOsdsWheelStep::Handbrake:
	{
		if (!Found.IsSet())
		{
			FindMoved(Devices, true, Found);
		}
		else if (const FOsdsUsbDevice* Device = FindDevice(Devices, Found.Device))
		{
			// The farthest it goes, until it is let go.
			const double At = Device->Axes[Found.Axis];
			const double Way = Found.Full > Found.Rest ? 1.0 : -1.0;
			if ((At - Found.Full) * Way > 0.0) Found.Full = At;
			if ((At - Found.Rest) * Way < BackShare)
			{
				Found.Full = Found.Rest + (Found.Full - Found.Rest) * FullMargin;
				FOsdsUsbAxis& Into = Now == EOsdsWheelStep::Throttle ? Profile.Throttle : Now == EOsdsWheelStep::Brake ? Profile.Brake
					: Now == EOsdsWheelStep::Clutch ? Profile.Clutch : Profile.Handbrake;
				Into = Found;
				Next(After());
				return true;
			}
		}
		break;
	}
	case EOsdsWheelStep::NextGear:
	case EOsdsWheelStep::PreviousGear:
	case EOsdsWheelStep::Gear1:
	case EOsdsWheelStep::Gear2:
	case EOsdsWheelStep::Gear3:
	case EOsdsWheelStep::Gear4:
	case EOsdsWheelStep::Gear5:
	case EOsdsWheelStep::Gear6:
	case EOsdsWheelStep::Reverse:
	{
		FOsdsUsbButton Pressed;
		if (FindPressed(Devices, Pressed))
		{
			FOsdsUsbButton& Into = Now == EOsdsWheelStep::NextGear ? Profile.NextGear : Now == EOsdsWheelStep::PreviousGear ? Profile.PreviousGear
				: Now == EOsdsWheelStep::Reverse ? Profile.Gears[0] : Profile.Gears[1 + static_cast<int32>(Now) - static_cast<int32>(EOsdsWheelStep::Gear1)];
			Into = Pressed;
			Next(After());
			return true;
		}
		break;
	}
	default: break;
	}

	// What not every wheel has is skipped after a while; without a wheel, throttle or brake there is no profile.
	const bool bOptional = Now >= (bGameWheel ? EOsdsWheelStep::Throttle : EOsdsWheelStep::Clutch);
	if (bOptional && !Found.IsSet() && StepS > SkipAfterS)
	{
		// No first gear: no H shifter.
		Next(Now != EOsdsWheelStep::Gear1 ? After() : FoundAny() ? EOsdsWheelStep::Done : EOsdsWheelStep::GaveUp);
		return true;
	}
	if (StepS > GiveUpAfterS)
	{
		Next(EOsdsWheelStep::GaveUp);
		return true;
	}
	return false;
}

FString FOsdsWheelSetup::GetPrompt() const
{
	switch (Step)
	{
	case EOsdsWheelStep::Wake: return bGameWheel ? TEXT("Your wheel works already. For pedals or a gear lever with a USB plug of their own: move each once, then let go")
		: TEXT("Turn the wheel a little, press each pedal once, then let go of everything");
	case EOsdsWheelStep::Left: return TEXT("Turn the wheel all the way left and hold it");
	case EOsdsWheelStep::Right: return TEXT("Turn the wheel all the way right and hold it");
	case EOsdsWheelStep::Centre: return TEXT("Put the wheel straight and hold it");
	case EOsdsWheelStep::Throttle: return bGameWheel ? TEXT("Press the gas pedal all the way, then let go. Pedals plugged into the wheel? Wait.")
		: TEXT("Press the gas pedal all the way, then let go");
	case EOsdsWheelStep::Brake: return bGameWheel ? TEXT("Press the brake as hard as you want full braking to be, then let go. Plugged into the wheel? Wait.")
		: TEXT("Press the brake as hard as you want full braking to be, then let go");
	case EOsdsWheelStep::Clutch: return TEXT("Press the clutch all the way, then let go. No clutch? Wait.");
	case EOsdsWheelStep::Handbrake: return TEXT("Pull the handbrake, then let go. No handbrake? Wait.");
	case EOsdsWheelStep::NextGear: return TEXT("Pull the paddle for a higher gear. No paddles? Wait.");
	case EOsdsWheelStep::PreviousGear: return TEXT("Pull the paddle for a lower gear. No paddles? Wait.");
	case EOsdsWheelStep::Gear1: return TEXT("Put the gear lever in 1st. No gear lever? Wait.");
	case EOsdsWheelStep::Gear2: return TEXT("Now 2nd");
	case EOsdsWheelStep::Gear3: return TEXT("Now 3rd");
	case EOsdsWheelStep::Gear4: return TEXT("Now 4th");
	case EOsdsWheelStep::Gear5: return TEXT("Now 5th");
	case EOsdsWheelStep::Gear6: return TEXT("Now 6th. No 6th? Wait.");
	case EOsdsWheelStep::Reverse: return TEXT("Now reverse. No reverse? Wait.");
	case EOsdsWheelStep::Done: return TEXT("Your wheel is set up and saved");
	case EOsdsWheelStep::Stopped: return TEXT("Wheel setup stopped. Nothing was changed.");
	case EOsdsWheelStep::NotNeeded: return TEXT("Your wheel works already, and no other USB pedals or shifter were found. Nothing to set up.");
	default: return TEXT("Nothing moved, so the setup stopped. Your wheel works as before.");
	}
}
