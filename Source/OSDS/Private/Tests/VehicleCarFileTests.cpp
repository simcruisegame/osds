// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Vehicle/CarDefinition.h"
#include "Vehicle/CarDefinitionLoader.h"

// Car files for the 3.0 cars that have no model yet (ticket #41) load through the strict loader
// and carry their published mass, wheelbase and gear count. Expected values are the published
// figures (Porsche 2020 US spec sheet 3,382 lb PDK; Audi/Car and Driver TT 3.2 test car 3,255 lb).

namespace
{
	constexpr EAutomationTestFlags CarFileFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	bool RunCarFileTest(FAutomationTestBase& Test, const TCHAR* CarId, double MassKg, double WheelbaseM, int32 Gears, const TCHAR* Layout)
	{
		FOsdsCarDefinition Car;
		FString Error;
		if (!Test.TestTrue(FString::Printf(TEXT("%s loads"), CarId), FOsdsCarDefinitionLoader::LoadById(CarId, Car, Error)))
		{
			Test.AddError(Error);
			return false;
		}
		Test.TestEqual(TEXT("mass_kg"), Car.MassKg, MassKg, 1.0);
		Test.TestEqual(TEXT("wheelbase_m"), Car.WheelbaseM, WheelbaseM, 0.001);
		Test.TestEqual(TEXT("gear count"), Car.ForwardGearRatios.Num(), Gears);
		Test.TestEqual(TEXT("layout"), Car.DrivetrainLayout, FString(Layout));
		const double EngineCeilingRpm = Car.MaximumEngineSpeedRadPerSecond * 60.0 / UE_DOUBLE_TWO_PI;
		Test.TestTrue(TEXT("engine integration ceiling leaves room for the fuel cut and full-throttle upshift"),
			EngineCeilingRpm > FMath::Max(Car.FuelCutSpeedRpm, Car.AutomaticUpshiftSpeedRpm));
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarFilePorsche992Test, "OSDS.Vehicle.CarFile.porsche992", CarFileFlags)
bool FOsdsCarFilePorsche992Test::RunTest(const FString& Parameters)
{
	return RunCarFileTest(*this, TEXT("porsche992"), 1534.0, 2.45, 8, TEXT("rwd"));
}

// The Carbon Coupe (our own car on a published car's driving figures): 2,465 lb, 2,380 mm and six speeds (lab/cars/carboncoupe-research.md).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarFileCarbonCoupeTest, "OSDS.Vehicle.CarFile.carboncoupe", CarFileFlags)
bool FOsdsCarFileCarbonCoupeTest::RunTest(const FString& Parameters)
{
	return RunCarFileTest(*this, TEXT("carboncoupe"), 1118.0, 2.38, 6, TEXT("rwd"));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarFileAuditTTTest, "OSDS.Vehicle.CarFile.audittt", CarFileFlags)
bool FOsdsCarFileAuditTTTest::RunTest(const FString& Parameters)
{
	return RunCarFileTest(*this, TEXT("audittt"), 1476.0, 2.468, 6, TEXT("awd"));
}

// The race cars, the lowered roadster and the CR-V have no road test: their targets are estimates and say so.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarFileTargetsMeasuredTest, "OSDS.Vehicle.CarFile.TargetsMeasured", CarFileFlags)
bool FOsdsCarFileTargetsMeasuredTest::RunTest(const FString& Parameters)
{
	auto Measured = [this](const TCHAR* CarId, bool bExpected)
	{
		FOsdsCarDefinition Car;
		FString Error;
		if (!FOsdsCarDefinitionLoader::LoadById(CarId, Car, Error))
		{
			AddError(Error);
			return;
		}
		TestEqual(FString::Printf(TEXT("%s: targets measured"), CarId), Car.bTargetsMeasured, bExpected);
	};
	for (const TCHAR* CarId : { TEXT("formulacar"), TEXT("gt1"), TEXT("nextgenstock"), TEXT("ovalcar"), TEXT("prototype"), TEXT("stockcar"),
		TEXT("nb2001_lowered"), TEXT("crv25") })
	{
		Measured(CarId, false);
	}
	Measured(TEXT("nb1999"), true);
	Measured(TEXT("porsche992"), true);
	Measured(TEXT("carboncoupe"), true);
	return true;
}

// The stock car: 3,400 lb plus a 200 lb driver, 110 in wheelbase, four-speed (the published rules of the 2000s cars).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarFileStockCarTest, "OSDS.Vehicle.CarFile.stockcar", CarFileFlags)
bool FOsdsCarFileStockCarTest::RunTest(const FString& Parameters)
{
	return RunCarFileTest(*this, TEXT("stockcar"), 1633.0, 2.794, 4, TEXT("rwd"));
}

// The newer stock car: 3,400 lb with driver and fuel, 110 in wheelbase, five-speed (the published rules, 2022 on).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarFileNextGenStockTest, "OSDS.Vehicle.CarFile.nextgenstock", CarFileFlags)
bool FOsdsCarFileNextGenStockTest::RunTest(const FString& Parameters)
{
	return RunCarFileTest(*this, TEXT("nextgenstock"), 1542.0, 2.794, 5, TEXT("rwd"));
}

// The open-wheel car: 1,700 lb plus a 185 lb driver, 120 in wheelbase, six-speed (the published class figures).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarFileOvalCarTest, "OSDS.Vehicle.CarFile.ovalcar", CarFileFlags)
bool FOsdsCarFileOvalCarTest::RunTest(const FString& Parameters)
{
	return RunCarFileTest(*this, TEXT("ovalcar"), 855.0, 3.048, 6, TEXT("rwd"));
}

// The Le Mans prototype: 930 kg plus an 80 kg driver, 3,005 mm wheelbase, six-speed (the published class figures).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarFilePrototypeTest, "OSDS.Vehicle.CarFile.prototype", CarFileFlags)
bool FOsdsCarFilePrototypeTest::RunTest(const FString& Parameters)
{
	return RunCarFileTest(*this, TEXT("prototype"), 1010.0, 3.005, 6, TEXT("rwd"));
}

// The GT1 car (1,150 kg plus an 80 kg driver, 2,685 mm wheelbase) and the formula car (798 kg with the driver by rule, eight gears).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarFileGt1Test, "OSDS.Vehicle.CarFile.gt1", CarFileFlags)
bool FOsdsCarFileGt1Test::RunTest(const FString& Parameters)
{
	return RunCarFileTest(*this, TEXT("gt1"), 1230.0, 2.685, 6, TEXT("rwd"));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarFileFormulaCarTest, "OSDS.Vehicle.CarFile.formulacar", CarFileFlags)
bool FOsdsCarFileFormulaCarTest::RunTest(const FString& Parameters)
{
	return RunCarFileTest(*this, TEXT("formulacar"), 798.0, 3.522, 8, TEXT("rwd"));
}

#endif
