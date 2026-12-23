// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/IConsoleManager.h"
#include "Misc/ScopeExit.h"
#include "Tests/VehicleBenchWorld.h"
#include "Vehicle/CarDefinition.h"
#include "Vehicle/OsdsTyreHeat.h"

namespace
{
	constexpr EAutomationTestFlags HeatTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	/** A mid-size sports car: 225/45R17, 1400 kg (defaults elsewhere). */
	FOsdsCarDefinition HeatCar()
	{
		FOsdsCarDefinition Car;
		Car.TireSectionWidthM = 0.225;
		Car.TireAspectRatio = 0.45;
		Car.RimDiameterIn = 17.0;
		return Car;
	}

	void Run(FOsdsWheelHeat& Heat, const FOsdsCarDefinition& Car, const OsdsTyreHeat::FInput& In, double Seconds, double Step = 1.0 / 60.0)
	{
		for (double T = 0.0; T < Seconds; T += Step) OsdsTyreHeat::Step(Heat, Car, In, Step);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTyreHeatGripTest, "OSDS.Vehicle.TyreHeat.Grip", HeatTestFlags)
bool FOsdsTyreHeatGripTest::RunTest(const FString& Parameters)
{
	const FOsdsCarDefinition Car = HeatCar();
	TestEqual(TEXT("full grip at the best temperature (the measured car)"), OsdsTyreHeat::GripScale(Car, OsdsTyreHeat::Warm(Car)), 1.0, 1.0e-9);
	const double Cold = OsdsTyreHeat::GripScale(Car, OsdsTyreHeat::AtAir(20.0));
	AddInfo(FString::Printf(TEXT("TYREHEAT grip cold 20 C %.3f, 0 C %.3f, a hot window over %.3f"), Cold,
		OsdsTyreHeat::GripScale(Car, OsdsTyreHeat::AtAir(0.0)), OsdsTyreHeat::GripScale(Car, OsdsTyreHeat::AtAir(Car.TyreBestTempC + Car.TyreWindowHalfC + Car.TyreHotWindowC))));
	TestTrue(TEXT("cold tyres grip a few % less (about 10 % cold to hot, arXiv 2305.18422)"), Cold > 0.90 && Cold < 0.98);
	TestEqual(TEXT("a hot window over, 10 % less"), OsdsTyreHeat::GripScale(Car, OsdsTyreHeat::AtAir(Car.TyreBestTempC + Car.TyreWindowHalfC + Car.TyreHotWindowC)), 0.9, 1.0e-6);
	TestEqual(TEXT("full grip across the working window"), OsdsTyreHeat::GripScale(Car, OsdsTyreHeat::AtAir(Car.TyreBestTempC + Car.TyreWindowHalfC)), 1.0, 1.0e-9);
	TestEqual(TEXT("never below the floor"), OsdsTyreHeat::GripScale(Car, OsdsTyreHeat::AtAir(400.0)), 0.7, 1.0e-9);

	// Gas law: 30 psi cold at 20 C is 30; at 70 C about 37.6 (the rule of thumb: 1 psi per 10 F).
	TestEqual(TEXT("cold pressure"), OsdsTyreHeat::HotPressurePsi(30.0, OsdsTyreHeat::FillC), 30.0, 1.0e-9);
	TestEqual(TEXT("hot pressure"), OsdsTyreHeat::HotPressurePsi(30.0, 70.0), 37.62, 0.02);

	TestEqual(TEXT("cool brakes work fully"), OsdsTyreHeat::BrakeFadeScale(Car, 300.0), 1.0);
	TestEqual(TEXT("past the fade end, the floor"), OsdsTyreHeat::BrakeFadeScale(Car, 900.0), Car.BrakeFadeFloor, 1.0e-9);
	return true;
}

/**
 * The formula car's carbon disc through 20 hard stops, 85 to 25 m/s at 3 g, one each 14 s: under its fade. By the iron rule
 * (460 J/(kg K), 0.04 m2 a kg) the same light disc runs past its fade's end, which is how the lap test lost that car.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTyreHeatCarbonTest, "OSDS.Vehicle.TyreHeat.CarbonDisc", HeatTestFlags)
bool FOsdsTyreHeatCarbonTest::RunTest(const FString& Parameters)
{
	auto Peak = [](const FOsdsCarDefinition& Car)
	{
		FOsdsWheelHeat H = OsdsTyreHeat::Warm(Car);
		OsdsTyreHeat::FInput In;
		In.AirC = 20.0; In.LoadN = 4000.0; In.bContact = true; In.bFront = true;
		const double Step = 1.0 / 120.0;
		double Hottest = 0.0;
		for (int32 Stop = 0; Stop < 20; ++Stop)
		{
			for (double T = 0.0; T < 14.0; T += Step)
			{
				In.SpeedMps = T < 2.0 ? 85.0 - 30.0 * T : FMath::Min(25.0 + 7.0 * (T - 2.0), 80.0);
				// 800 kg at 30 m/s^2, four fifths of it by the brakes (the air does the rest), 55 % at the front, half of that a disc.
				In.BrakePowerW = T < 2.0 ? 800.0 * 30.0 * In.SpeedMps * 0.8 * 0.55 * 0.5 : 0.0;
				OsdsTyreHeat::Step(H, Car, In, Step);
				Hottest = FMath::Max(Hottest, H.BrakeC);
			}
		}
		return Hottest;
	};
	for (const TCHAR* Id : { TEXT("formulacar"), TEXT("prototype"), TEXT("ovalcar") })
	{
		FOsdsCarDefinition Car;
		if (!OsdsLoadBenchCar(*this, Id, Car)) return false;
		FOsdsCarDefinition Iron = Car;
		Iron.BrakeDiscHeatJPerKgK = 460.0;
		Iron.FrontBrakeDiscAreaM2 = Iron.RearBrakeDiscAreaM2 = 0.0;
		const double C = Peak(Car), F = Peak(Iron);
		AddInfo(FString::Printf(TEXT("TYREHEAT %s, 20 stops: carbon disc %.0f C at most (fades from %.0f C), by the iron rule %.0f C"), Id, C, Car.BrakeFadeStartC, F));
		TestTrue(FString::Printf(TEXT("%s: the disc works hot, over 400 C"), Id), C > 400.0);
		TestTrue(FString::Printf(TEXT("%s: the disc stays under its fade"), Id), C < Car.BrakeFadeStartC);
		TestTrue(FString::Printf(TEXT("%s: the iron rule is what overheated it"), Id), F > Car.BrakeFadeEndC);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTyreHeatDriveTest, "OSDS.Vehicle.TyreHeat.Drive", HeatTestFlags)
bool FOsdsTyreHeatDriveTest::RunTest(const FString& Parameters)
{
	const FOsdsCarDefinition Car = HeatCar();
	{
		// Highway cruise, 30 m/s for 30 min on a 20 C day: rolling hysteresis alone warms a road
		// tyre to some 20-30 C over the air (estimate: TPMS readings on a highway trip).
		FOsdsWheelHeat H = OsdsTyreHeat::AtAir(20.0);
		OsdsTyreHeat::FInput In;
		In.AirC = 20.0; In.SpeedMps = 30.0; In.LoadN = 3500.0; In.bContact = true;
		Run(H, Car, In, 1800.0, 0.05);
		AddInfo(FString::Printf(TEXT("TYREHEAT highway: tread %.1f C, carcass %.1f C, air inside %.1f C, %.1f psi"), H.SurfaceC, H.CoreC, H.GasC,
			OsdsTyreHeat::HotPressurePsi(30.0, H.GasC)));
		TestTrue(TEXT("highway: carcass 10-40 C over the air"), H.CoreC > 30.0 && H.CoreC < 60.0);
		TestTrue(TEXT("highway: the air inside follows the carcass"), FMath::Abs(H.GasC - H.CoreC) < 3.0);
		TestTrue(TEXT("highway: a few psi up"), OsdsTyreHeat::HotPressurePsi(30.0, H.GasC) > 31.0);
	}
	{
		// Hard cornering (1 g on a 3500 N corner, the patch sliding 1.5 m/s): the skin heats
		// in seconds, ahead of the carcass.
		FOsdsWheelHeat H = OsdsTyreHeat::AtAir(20.0);
		OsdsTyreHeat::FInput In;
		In.AirC = 20.0; In.SpeedMps = 25.0; In.LoadN = 3500.0; In.bContact = true; In.SlidePowerW = 3500.0 * 1.5;
		Run(H, Car, In, 10.0);
		AddInfo(FString::Printf(TEXT("TYREHEAT 10 s at 1 g: tread %.1f C, carcass %.1f C"), H.SurfaceC, H.CoreC));
		TestTrue(TEXT("cornering: the skin leads"), H.SurfaceC > H.CoreC + 5.0);
		TestTrue(TEXT("cornering: the skin warms, but stays in reason"), H.SurfaceC > 30.0 && H.SurfaceC < 120.0);
	}
	{
		// One stop from 100 km/h in a 1400 kg car, 70 % on the front axle, in 3 s: 540 kJ, 189 kJ
		// per front disc (8 kg of iron, 460 J/(kg K)): about 51 K, a little less with cooling.
		FOsdsWheelHeat H = OsdsTyreHeat::AtAir(20.0);
		OsdsTyreHeat::FInput In;
		In.AirC = 20.0; In.bContact = true; In.LoadN = 4500.0;
		const double Energy = 0.5 * 1400.0 * FMath::Square(100.0 / 3.6) * 0.7 * 0.5;
		const double Step = 1.0 / 120.0;
		for (double T = 0.0; T < 3.0; T += Step)
		{
			In.SpeedMps = 100.0 / 3.6 * (1.0 - T / 3.0);
			In.BrakePowerW = 2.0 * Energy / 3.0 * (1.0 - T / 3.0);  // power falls with speed
			OsdsTyreHeat::Step(H, Car, In, Step);
		}
		AddInfo(FString::Printf(TEXT("TYREHEAT one stop from 100 km/h: front disc %.1f C"), H.BrakeC));
		TestTrue(TEXT("one stop: the disc warms 40-55 K"), H.BrakeC > 60.0 && H.BrakeC < 75.0);

		// Ten stops from 160 km/h a minute apart, driving at 30 m/s between: the disc climbs
		// toward fade (road pads fade near 450 C), as on a long mountain descent.
		H = OsdsTyreHeat::AtAir(20.0);
		const double BigEnergy = 0.5 * 1400.0 * FMath::Square(160.0 / 3.6) * 0.7 * 0.5;
		double Peak = 0.0;
		for (int32 Stop = 0; Stop < 10; ++Stop)
		{
			for (double T = 0.0; T < 5.0; T += Step)
			{
				In.SpeedMps = 160.0 / 3.6 * (1.0 - T / 5.0);
				In.BrakePowerW = 2.0 * BigEnergy / 5.0 * (1.0 - T / 5.0);
				OsdsTyreHeat::Step(H, Car, In, Step);
			}
			Peak = FMath::Max(Peak, H.BrakeC);
			In.BrakePowerW = 0.0; In.SpeedMps = 30.0;
			Run(H, Car, In, 55.0, 0.05);
		}
		AddInfo(FString::Printf(TEXT("TYREHEAT ten stops from 160 km/h: disc peak %.0f C, fade %.2f"), Peak, OsdsTyreHeat::BrakeFadeScale(Car, Peak)));
		TestTrue(TEXT("repeated stops: the disc gets hot"), Peak > 300.0 && Peak < 900.0);
	}
	{
		// A track session: 5 s cornering at 10 kW of sliding per tyre, 5 s on a straight at 2 kW, 35 m/s,
		// for 10 min: the carcass reaches the 60-90 C of street tyres off a track (estimate), and the
		// grip comes up to within a few % of the best.
		FOsdsWheelHeat H = OsdsTyreHeat::AtAir(20.0);
		OsdsTyreHeat::FInput In;
		In.AirC = 20.0; In.SpeedMps = 35.0; In.LoadN = 3500.0; In.bContact = true;
		const double GripCold = OsdsTyreHeat::GripScale(Car, H);
		for (int32 Lap = 0; Lap < 60; ++Lap)
		{
			In.SlidePowerW = 10000.0; Run(H, Car, In, 5.0);
			In.SlidePowerW = 2000.0; Run(H, Car, In, 5.0);
		}
		AddInfo(FString::Printf(TEXT("TYREHEAT 10 min on track: tread %.1f C, carcass %.1f C, grip %.3f (cold %.3f)"), H.SurfaceC, H.CoreC,
			OsdsTyreHeat::GripScale(Car, H), GripCold));
		TestTrue(TEXT("track: the carcass comes up to 60-90 C"), H.CoreC > 60.0 && H.CoreC < 90.0);
		TestTrue(TEXT("track: the grip comes up"), OsdsTyreHeat::GripScale(Car, H) > GripCold + 0.02);
	}
	{
		// Cooling: a disc at 500 C cools toward the air at speed.
		FOsdsWheelHeat H = OsdsTyreHeat::AtAir(20.0);
		H.BrakeC = 500.0;
		OsdsTyreHeat::FInput In;
		In.AirC = 20.0; In.SpeedMps = 30.0; In.bContact = true; In.LoadN = 3500.0;
		Run(H, Car, In, 120.0, 0.05);
		AddInfo(FString::Printf(TEXT("TYREHEAT disc 500 C after 2 min at 30 m/s: %.0f C"), H.BrakeC));
		TestTrue(TEXT("cooling: under 300 C in two minutes"), H.BrakeC < 300.0 && H.BrakeC > 40.0);
	}
	{
		// Stable at a long frame (0.25 s) as at a short one.
		FOsdsWheelHeat A = OsdsTyreHeat::AtAir(20.0), B = A;
		OsdsTyreHeat::FInput In;
		In.AirC = 20.0; In.SpeedMps = 25.0; In.LoadN = 3500.0; In.bContact = true; In.SlidePowerW = 4000.0;
		Run(A, Car, In, 30.0, 1.0 / 360.0);
		Run(B, Car, In, 30.0, 0.25);
		TestTrue(TEXT("long frames: the same skin temperature within 1 K"), FMath::Abs(A.SurfaceC - B.SurfaceC) < 1.0);
	}
	return true;
}

// The heat of rolling uses the number that slows the car. At first 4.4 kept the old one here, also for the 911 and the Mini.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTyreHeatRollingTest, "OSDS.Vehicle.TyreHeat.Rolling", HeatTestFlags)
bool FOsdsTyreHeatRollingTest::RunTest(const FString& Parameters)
{
	IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Vehicle.RoadLoad"));
	if (!TestNotNull(TEXT("osds.Vehicle.RoadLoad exists"), Var)) return false;
	const int32 Before = Var->GetInt();
	ON_SCOPE_EXIT { Var->Set(Before, ECVF_SetByCode); };
	const FOsdsCarDefinition Plain = HeatCar();
	FOsdsCarDefinition Certified = Plain;
	Certified.RoadLoadRollingCoefficient = 1.5 * Plain.RollingResistanceCoefficient;
	FOsdsCarDefinition Same = Plain;
	Same.RollingResistanceCoefficient = Certified.RoadLoadRollingCoefficient;
	auto Cruise = [](const FOsdsCarDefinition& Car)
	{
		FOsdsWheelHeat H = OsdsTyreHeat::AtAir(20.0);
		OsdsTyreHeat::FInput In;
		In.AirC = 20.0; In.SpeedMps = 30.0; In.LoadN = 3500.0; In.bContact = true;
		Run(H, Car, In, 600.0, 0.05);
		return H.CoreC;
	};
	Var->Set(1, ECVF_SetByCode);
	const double OnC = Cruise(Certified);
	const double PlainC = Cruise(Plain);
	AddInfo(FString::Printf(TEXT("TYREHEAT 10 min at 30 m/s: carcass %.1f C, with half as much rolling resistance again %.1f C"), PlainC, OnC));
	TestTrue(TEXT("more rolling resistance, a warmer carcass"), OnC > PlainC + 1.0);
	TestEqual(TEXT("as a car with that number in rolling_resistance"), OnC, Cruise(Same), 1.0e-9);
	Var->Set(0, ECVF_SetByCode);
	TestEqual(TEXT("off: rolling_resistance, as in 4.3"), Cruise(Certified), PlainC, 1.0e-9);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTyreHeatPressureWetTest, "OSDS.Vehicle.TyreHeat.PressureAndWet", HeatTestFlags)
bool FOsdsTyreHeatPressureWetTest::RunTest(const FString& Parameters)
{
	const FOsdsCarDefinition Car = HeatCar();
	// The track session of OSDS.Vehicle.TyreHeat.Drive, with the tyre set at 18 psi against a 26 psi
	// placard, then at the placard: the soft tyre's carcass runs hotter from its rolling hysteresis.
	auto Session = [&](double PressureRatio, double Wetness, double Seconds)
	{
		FOsdsWheelHeat H = OsdsTyreHeat::AtAir(20.0);
		OsdsTyreHeat::FInput In;
		In.AirC = 20.0; In.SpeedMps = 35.0; In.LoadN = 3500.0; In.bContact = true;
		In.PressureRatio = PressureRatio; In.Wetness = Wetness;
		for (double T = 0.0; T < Seconds; T += 10.0)
		{
			In.SlidePowerW = 10000.0; Run(H, Car, In, 5.0);
			In.SlidePowerW = 2000.0; Run(H, Car, In, 5.0);
		}
		return H;
	};
	const FOsdsWheelHeat Soft = Session(18.0 / 26.0, 0.0, 600.0);
	const FOsdsWheelHeat Set = Session(1.0, 0.0, 600.0);
	const FOsdsWheelHeat SoftLong = Session(18.0 / 26.0, 0.0, 1800.0);
	const FOsdsWheelHeat SetLong = Session(1.0, 0.0, 1800.0);
	AddInfo(FString::Printf(TEXT("TYREHEAT 18 psi against 26 psi: carcass %.1f / %.1f C after 10 min (+%.1f K), +%.1f K after 30 min"),
		Soft.CoreC, Set.CoreC, Soft.CoreC - Set.CoreC, SoftLong.CoreC - SetLong.CoreC));
	TestTrue(TEXT("soft: the carcass runs hotter after 10 min"), Soft.CoreC > Set.CoreC + 2.5);
	TestTrue(TEXT("soft: 3 K+ hotter once settled"), SoftLong.CoreC > SetLong.CoreC + 3.0);
	TestTrue(TEXT("soft: but not absurdly (rolling heat is a few hundred W)"), SoftLong.CoreC < SetLong.CoreC + 10.0);

	// The same session in the rain: the water and spray cool the tread well below the dry one.
	const FOsdsWheelHeat Wet = Session(1.0, 1.0, 600.0);
	AddInfo(FString::Printf(TEXT("TYREHEAT wet: tread %.1f C, carcass %.1f C (dry %.1f / %.1f C)"), Wet.SurfaceC, Wet.CoreC, Set.SurfaceC, Set.CoreC));
	TestTrue(TEXT("wet: the tread runs cooler"), Wet.SurfaceC < Set.SurfaceC - 10.0);
	TestTrue(TEXT("wet: and the carcass"), Wet.CoreC < Set.CoreC - 5.0);
	return true;
}

#endif
