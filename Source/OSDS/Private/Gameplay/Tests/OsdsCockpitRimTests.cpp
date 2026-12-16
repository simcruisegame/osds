// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsCockpitTest.h"
#include "Misc/Paths.h"
#include "Presentation/OsdsCarModelRig.h"
#include "Presentation/OsdsGltfModel.h"
#include "Presentation/OsdsPresentationProfile.h"
#include "Vehicle/CarDefinition.h"
#include "Vehicle/CarDefinitionLoader.h"

/*
 * The cockpit steer test's rim measure (OsdsCockpitRules::MeasureRim) on the three cars'
 * rigged steering wheels, headless: it must find the rim square to the column and centred on it,
 * as the rig check does (OSDS.Presentation: WHEELAXIS lines). Before the outer-edge rule the
 * cockpit test read the Miata at 12.9 deg / 2.2 cm, where the rig check and the frames show
 * about 1 deg / 0.05 cm. Logs "COCKPITRIM <car> tilt .. deg, centre .. cm off the axis".
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCockpitRimOnRigTest, "OSDS.Gameplay.Cockpit.RimOnTheRiggedWheels",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsCockpitRimOnRigTest::RunTest(const FString& Parameters)
{
	for (const FString& CarId : {FString(TEXT("nb1999")), FString(TEXT("mustang65")), FString(TEXT("porsche992"))})
	{
		FOsdsCarDefinition Car;
		FOsdsCarPresentationProfile Profile;
		FOsdsGltfModel Model;
		FOsdsRiggedCar Rigged;
		FString Error;
		if (!FOsdsCarDefinitionLoader::LoadById(CarId, Car, Error) || !OsdsPresentationProfiles::Load(CarId, Profile, Error) ||
			!OsdsGltf::Load(FPaths::Combine(FPaths::ProjectDir(), Profile.ModelPath), Model, Error) ||
			!OsdsCarModelRig::Build(Model, Profile, FOsdsRigInputs::FromCar(Car), Rigged, Error))
		{
			AddError(CarId + TEXT(": ") + Error);
			continue;
		}
		if (!Rigged.bHasSteeringWheel)
		{
			AddWarning(CarId + TEXT(": no steering wheel"));
			continue;
		}
		// Every vertex of the wheel in its own frame (X along the column, the pivot at the origin, cm).
		TArray<FVector> Points;
		for (const FOsdsRigSection& Section : Rigged.SteeringWheel.Sections)
		{
			for (const FVector3f& P : Section.Positions) Points.Add(FVector(P));
		}
		double TiltDeg = 0.0, OffsetCm = 0.0, RadiusCm = 0.0;
		int32 Edge = 0;
		const bool bOk = OsdsCockpitRules::MeasureRim(Points, TiltDeg, OffsetCm, RadiusCm, Edge);
		AddInfo(FString::Printf(TEXT("COCKPITRIM %s: tilt %.2f deg, centre %.2f cm off the axis, radius %.1f cm (rig %.1f cm), %d edge points of %d vertices"),
			*CarId, TiltDeg, OffsetCm, RadiusCm, Rigged.SteeringWheelRadiusM * 100.0, Edge, Points.Num()));
		TestTrue(CarId + TEXT(": the rim's outer edge is found"), bOk);
		TestTrue(FString::Printf(TEXT("%s: the rim radius is the rig's within 1.5 cm (%.1f against %.1f)"), *CarId, RadiusCm, Rigged.SteeringWheelRadiusM * 100.0),
			FMath::Abs(RadiusCm - Rigged.SteeringWheelRadiusM * 100.0) <= 1.5);
		TestTrue(FString::Printf(TEXT("%s: the rim is square to the column (%.2f deg, at most %.1f)"), *CarId, TiltDeg, OsdsCockpitRules::MaxRimTiltDeg), TiltDeg <= OsdsCockpitRules::MaxRimTiltDeg);
		TestTrue(FString::Printf(TEXT("%s: the rim is centred on the column (%.2f cm, at most %.1f)"), *CarId, OffsetCm, OsdsCockpitRules::MaxRimAxisOffsetCm), OffsetCm <= OsdsCockpitRules::MaxRimAxisOffsetCm);
	}
	return true;
}

/*
 * The race cars' yokes, measured as the cockpit test measures them: on the column, square to it, the declared size.
 * The same wheel moved 1 cm, or turned 5 deg off the column, must be caught.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCockpitYokeOnRigTest, "OSDS.Gameplay.Cockpit.YokeOnTheRiggedWheels",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsCockpitYokeOnRigTest::RunTest(const FString& Parameters)
{
	using namespace OsdsCockpitRules;
	for (const FString& CarId : {FString(TEXT("gt1")), FString(TEXT("prototype")), FString(TEXT("ovalcar")), FString(TEXT("formulacar"))})
	{
		FOsdsCarDefinition Car;
		FOsdsCarPresentationProfile Profile;
		FOsdsGltfModel Model;
		FOsdsRiggedCar Rigged;
		FString Error;
		if (!FOsdsCarDefinitionLoader::LoadById(CarId, Car, Error) || !OsdsPresentationProfiles::Load(CarId, Profile, Error) ||
			!OsdsGltf::Load(FPaths::Combine(FPaths::ProjectDir(), Profile.ModelPath), Model, Error) ||
			!OsdsCarModelRig::Build(Model, Profile, FOsdsRigInputs::FromCar(Car), Rigged, Error))
		{
			AddError(CarId + TEXT(": ") + Error);
			continue;
		}
		if (!TestTrue(CarId + TEXT(": declares a yoke"), Profile.SteeringWheelYokeM.IsSet())) continue;
		TArray<FVector> Points;
		for (const FOsdsRigSection& Section : Rigged.SteeringWheel.Sections)
		{
			for (const FVector3f& P : Section.Positions) Points.Add(FVector(P));
		}
		auto Measure = [](const TArray<FVector>& At, double& Tilt, double& Off, double& W, double& H) { return MeasureYoke(At, Tilt, Off, W, H); };
		double Tilt = 0.0, Off = 0.0, W = 0.0, H = 0.0;
		if (!TestTrue(CarId + TEXT(": the yoke has four sides"), Measure(Points, Tilt, Off, W, H))) continue;
		AddInfo(FString::Printf(TEXT("COCKPITYOKE %s: tilt %.2f deg, centre %.2f cm off the axis, half size %.1f x %.1f cm"), *CarId, Tilt, Off, W, H));
		TestTrue(FString::Printf(TEXT("%s: square to the column (%.2f deg)"), *CarId, Tilt), Tilt <= MaxRimTiltDeg);
		TestTrue(FString::Printf(TEXT("%s: centred on the column (%.2f cm)"), *CarId, Off), Off <= MaxRimAxisOffsetCm);
		const FVector Yoke = 100.0 * Profile.SteeringWheelYokeM.GetValue();
		TestTrue(FString::Printf(TEXT("%s: the declared size within 1.2 cm (%.1f x %.1f)"), *CarId, W, H), FMath::Abs(W - Yoke.X) <= 1.2 && FMath::Abs(H - Yoke.Y) <= 1.2);
		double T2 = 0.0, O2 = 0.0, W2 = 0.0, H2 = 0.0;
		for (const FVector& Move : {FVector(0, 1, 0), FVector(0, 0, 1)})
		{
			TArray<FVector> Moved = Points;
			for (FVector& P : Moved) P += Move;
			TestTrue(CarId + TEXT(": a wheel 1 cm off the column is caught"), Measure(Moved, T2, O2, W2, H2) && O2 > MaxRimAxisOffsetCm);
		}
		for (const FVector& About : {FVector::YAxisVector, FVector::ZAxisVector})
		{
			for (const double Deg : {-5.0, 5.0})
			{
				TArray<FVector> Turned = Points;
				const FQuat Turn(About, FMath::DegreesToRadians(Deg));
				for (FVector& P : Turned) P = Turn.RotateVector(P);
				TestTrue(FString::Printf(TEXT("%s: a wheel %.0f deg off the column is caught (%.2f)"), *CarId, Deg, T2), Measure(Turned, T2, O2, W2, H2) && T2 > MaxRimTiltDeg);
			}
		}
	}
	return true;
}

#endif
