// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Environment/OsdsWeather.h"
#include "Live/OsdsLiveData.h"
#include "Materials/MaterialInterface.h"
#include "Presentation/OsdsCarMaterialLibrary.h"
#include "Presentation/OsdsCarMirror.h"
#include "Presentation/OsdsCarModelRig.h"
#include "Presentation/OsdsCarWeather.h"
#include "Presentation/OsdsGlassRain.h"
#include "Presentation/OsdsGltfModel.h"
#include "Presentation/OsdsPresentationProfile.h"
#include "Vehicle/CarDefinition.h"
#include "Vehicle/CarDefinitionLoader.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsCarWeatherLookTests
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter;
}

// The white mirror of 2026-12-23: under a grey sky the capture, which draws no clouds, showed the street in full sun.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsMirrorCloudMatchTest, "OSDS.Presentation.Mirror.CloudMatch", OsdsCarWeatherLookTests::Flags)
bool FOsdsMirrorCloudMatchTest::RunTest(const FString&)
{
	for (const double Elevation : {10.0, 35.0, 70.0})
	{
		const OsdsCarMirror::FSky Clear = OsdsCarMirror::SkyFor(Elevation, 0.0), Grey = OsdsCarMirror::SkyFor(Elevation, 1.0);
		TestTrue(TEXT("a clear sky leaves the street as captured"), FMath::IsNearlyEqual(Clear.Ground, 1.f, 1e-3f));
		TestEqual(TEXT("and its blue sky"), Clear.CloudShare, 0.f);
		TestTrue(TEXT("overcast: the street is far darker"), Grey.Ground < 0.4f && Grey.Ground > 0.1f);
		TestEqual(TEXT("overcast: the sky is all cloud"), Grey.CloudShare, 1.f);
		TestTrue(TEXT("a grey sky in the daylight range"), Grey.CloudNits > 500.f && Grey.CloudNits < 9000.f);
		// The closed deck of osds.Look.Haze has taken the sun out of the scene, and so out of the capture, already.
		const OsdsCarMirror::FSky Deck = OsdsCarMirror::SkyFor(Elevation, 1.0, 1.0), Half = OsdsCarMirror::SkyFor(Elevation, 1.0, 0.5);
		TestTrue(TEXT("under the closed deck the street is not dimmed twice"), Deck.Ground > 0.95f && Deck.Ground <= 1.f);
		TestEqual(TEXT("and the deck's own clouds stay in sight"), Deck.CloudShare, 0.f);
		TestTrue(TEXT("in between while it closes"), Half.Ground > Grey.Ground && Half.Ground < Deck.Ground);
	}
	TestEqual(TEXT("night: lamps and moon stay as captured"), OsdsCarMirror::SkyFor(-3.0, 1.0).Ground, 1.f);
	float Last = 1.f;
	double Elevation = 0.0;
	for (; Elevation < 20.0; Elevation += 0.1)
	{
		const float Now = OsdsCarMirror::SkyFor(Elevation, 1.0).Ground;
		TestTrue(TEXT("sunrise brings no step"), FMath::Abs(Now - Last) < 0.05f);
		Last = Now;
	}
	return true;
}

// How hard it rains, from the words of a weather report.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRainRateTest, "OSDS.Environment.Weather.RainRate", OsdsCarWeatherLookTests::Flags)
bool FOsdsRainRateTest::RunTest(const FString&)
{
	// A wind set by hand: no gusts of the report before it, and real water takes it, a calm too.
	FOsdsWeatherConditions Windy;
	TestEqual(TEXT("nobody knows the wind: a light breeze on the water"), FOsdsWeather::WaterWindMs(Windy), 3.f);
	Windy.WindGustMs = 20.f;
	FOsdsWeather::SetWind(Windy, 8.f);
	TestTrue(TEXT("the wind that was set, without old gusts"), FOsdsWeather::WaterWindMs(Windy) == 8.f && Windy.WindGustMs == 0.f);
	FOsdsWeather::SetWind(Windy, 0.f);
	TestEqual(TEXT("a calm that was set"), FOsdsWeather::WaterWindMs(Windy), 0.f);
	TestEqual(TEXT("light rain"), FOsdsWeather::RainRateOfWx(TEXT("-RA BR")), 1.5f);
	TestEqual(TEXT("rain"), FOsdsWeather::RainRateOfWx(TEXT("RA")), 4.f);
	TestEqual(TEXT("a heavy thunderstorm"), FOsdsWeather::RainRateOfWx(TEXT("+TSRA")), 10.f);
	TestTrue(TEXT("drizzle is less"), FOsdsWeather::RainRateOfWx(TEXT("DZ")) < 1.f);
	TestEqual(TEXT("snow is no rain"), FOsdsWeather::RainRateOfWx(TEXT("-SN")), 0.f);
	TestTrue(TEXT("Open-Meteo: light, moderate, heavy"), FOsdsWeather::RainRateOfWmo(61) < FOsdsWeather::RainRateOfWmo(63) && FOsdsWeather::RainRateOfWmo(63) < FOsdsWeather::RainRateOfWmo(65));
	FOsdsWeatherConditions Weather;
	TestEqual(TEXT("dry"), FOsdsWeather::RainRateMmPerH(Weather), 0.0);
	Weather.bRaining = true;
	TestEqual(TEXT("rain nobody measured is moderate"), FOsdsWeather::RainRateMmPerH(Weather), 4.0);
	FOsdsLiveWeather Live;
	Live.bValid = true;
	Live.WmoCode = 3;
	Live.PrecipitationMm = 0.1f;
	const FOsdsWeatherConditions Drizzle = FOsdsLiveData::Fuse(&Live, nullptr, nullptr, FOsdsWeatherConditions());
	TestTrue(TEXT("a trace of rain under a dry code is drizzle"), Drizzle.bRaining && FOsdsWeather::RainRateMmPerH(Drizzle) < 1.0);
	Live.WmoCode = 65;
	TestEqual(TEXT("heavy rain stays heavy"), FOsdsLiveData::Fuse(&Live, nullptr, nullptr, FOsdsWeatherConditions()).RainMmPerH, 10.f);
	return true;
}

// Drops gather, blades clear, the wipers follow the rain, and the glass dries.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsGlassRainTest, "OSDS.Presentation.GlassRain.WipersFollowTheRain", OsdsCarWeatherLookTests::Flags)
bool FOsdsGlassRainTest::RunTest(const FString&)
{
	double Stroke = 0.0;
	auto Auto = [&Stroke](double Rain, double Speed) { return FOsdsGlassRain::WiperPeriodS(EOsdsWipers::Auto, FOsdsGlassRain::CaughtMmPerH(Rain, Speed), Stroke); };
	TestEqual(TEXT("dry: they rest"), Auto(0.0, 30.0), 0.0);
	TestTrue(TEXT("light rain: pauses"), Auto(1.5, 0.0) > 2.0);
	TestTrue(TEXT("faster in the same rain: oftener"), Auto(4.0, 20.0) < Auto(4.0, 0.0));
	TestTrue(TEXT("heavy rain at speed: the high speed"), Auto(10.0, 25.0) < 1.0);
	const double Low = FOsdsGlassRain::WiperPeriodS(EOsdsWipers::Low, 0.0, Stroke), High = FOsdsGlassRain::WiperPeriodS(EOsdsWipers::High, 0.0, Stroke);
	TestTrue(TEXT("FMVSS 104: 20 a minute or more, 45 or more, 15 apart"), 60.0 / Low >= 20.0 && 60.0 / High >= 45.0 && 60.0 / High - 60.0 / Low >= 15.0);
	TestTrue(TEXT("water runs down when slow and up when fast"), FOsdsGlassRain::RunCmPerS(5.0) < 0.0 && FOsdsGlassRain::RunCmPerS(35.0) > 0.0);

	FOsdsGlassRain Glass;
	TestFalse(TEXT("a new car is dry"), Glass.IsWet());
	const double Dt = 1.0 / 30.0;
	for (int32 I = 0; I < 30; ++I) Glass.Step(Dt, 0.0, 10.0, EOsdsWipers::Auto);
	TestFalse(TEXT("dry weather keeps it dry and still"), Glass.IsWet());
	double Longest = 0.0;
	for (int32 I = 0; I < 900; ++I)
	{
		Glass.Step(Dt, 4.0, 15.0, EOsdsWipers::Auto);
		if (I > 150) Longest = FMath::Max(Longest, Glass.SinceWipeS(0.5));
	}
	TestTrue(TEXT("rain wets it"), Glass.IsWet() && Glass.CaughtSinceDry > 1.0);
	TestTrue(FString::Printf(TEXT("the middle of the sweep is never longer unwiped than a stroke (%.2f s)"), Longest), Longest < 1.5);
	// The blade is where the sum says: just passed means no time since.
	for (double T = 0.05; T < Glass.StrokeS; T += 0.05)
	{
		FOsdsGlassRain At = Glass;
		At.StrokeTimeS = T;
		At.LastStrokeTimeS = T + Glass.StrokeS;
		const double Share = FOsdsGlassRain::BladeShare(T - 1e-4, At.StrokeS);
		TestTrue(TEXT("no time since the blade passed where it is"), At.SinceWipeS(Share) < 0.01);
	}
	for (int32 I = 0; I < 300; ++I) Glass.Step(Dt, 4.0, 15.0, EOsdsWipers::Off);
	TestTrue(TEXT("off: they stop and the drops stay"), Glass.SinceWipeS(0.5) > 5.0);
	for (int32 I = 0; I < 30 * 300; ++I) Glass.Step(Dt, 0.0, 0.0, EOsdsWipers::Auto);
	TestFalse(TEXT("five dry minutes: dry glass, wipers at rest"), Glass.IsWet());
	TestEqual(TEXT("and nothing left to draw"), Glass.CaughtSinceDry, 0.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWindscreenTest, "OSDS.Presentation.GlassRain.FindsTheWindshield", OsdsCarWeatherLookTests::Flags)
bool FOsdsWindscreenTest::RunTest(const FString&)
{
	// A made-up car: a raked pane with both faces, a side window, a rear window, a lamp and a glass roof.
	FOsdsRiggedCar Made;
	auto Pane = [&Made](const FVector& A, const FVector& B, const FVector& C, const FVector& D, EOsdsCarMaterialRole Role, bool bFlip)
	{
		FOsdsRigSection& S = Made.Body.Sections.AddDefaulted_GetRef();
		S.Role = Role;
		const FVector N = ((B - A) ^ (C - A)).GetSafeNormal() * (bFlip ? -1.0 : 1.0);
		for (const FVector& P : {A, B, C, D}) { S.Positions.Add(FVector3f(P)); S.Normals.Add(FVector3f(N)); }
		if (bFlip) S.Indices.Append({0u, 2u, 1u, 0u, 3u, 2u}); else S.Indices.Append({0u, 1u, 2u, 0u, 2u, 3u});
	};
	using R = EOsdsCarMaterialRole;
	for (const bool bFlip : {false, true}) Pane(FVector(70, -65, 80), FVector(70, 65, 80), FVector(20, 60, 120), FVector(20, -60, 120), R::Glass, bFlip);
	Pane(FVector(40, 70, 80), FVector(-60, 70, 80), FVector(-60, 62, 118), FVector(10, 62, 118), R::Glass, false);
	Pane(FVector(-120, -60, 85), FVector(-120, 60, 85), FVector(-90, 60, 118), FVector(-90, -60, 118), R::Glass, false);
	Pane(FVector(15, -55, 122), FVector(15, 55, 122), FVector(-80, 55, 122), FVector(-80, -55, 122), R::GlassDark, false);
	Pane(FVector(200, 50, 60), FVector(200, 80, 60), FVector(190, 80, 75), FVector(190, 50, 75), R::LampFront, false);
	const FOsdsWindscreen W = OsdsCarModelRig::WindscreenOf(Made, FVector(-40, -35, 105));
	TestTrue(TEXT("found"), W.bValid);
	TestTrue(TEXT("its size along the slope"), FMath::IsNearlyEqual(W.WidthCm, 130.0, 1.0) && FMath::IsNearlyEqual(W.HeightCm, FMath::Sqrt(50.0 * 50.0 + 40.0 * 40.0), 1.0));
	TestTrue(TEXT("its lower edge"), W.BaseCm.Equals(FVector(70, 0, 80), 1.0));
	TestTrue(TEXT("it faces forward and up"), W.Normal.X > 0.5 && W.Normal.Z > 0.5);
	TestTrue(TEXT("both faces seen"), W.bTwoFaces);
	Made.Body.Sections.RemoveAt(0, 2);
	TestFalse(TEXT("no windshield, no rain on one"), OsdsCarModelRig::WindscreenOf(Made, FVector(-40, -35, 105)).bValid);

	// The real cars: what was found is in the test's log.
	for (const TCHAR* CarId : {TEXT("nb2001_lowered"), TEXT("crv25"), TEXT("model3"), TEXT("porsche992"), TEXT("formulacar")})
	{
		FOsdsCarDefinition Car;
		FOsdsCarPresentationProfile Profile;
		FOsdsGltfModel Model;
		FOsdsRiggedCar Rigged;
		FString Error;
		if (!FOsdsCarDefinitionLoader::LoadById(CarId, Car, Error) || !OsdsPresentationProfiles::Load(CarId, Profile, Error)
			|| !OsdsGltf::Load(FPaths::Combine(FPaths::ProjectDir(), Profile.ModelPath), Model, Error)
			|| !OsdsCarModelRig::Build(Model, Profile, FOsdsRigInputs::FromCar(Car), Rigged, Error))
		{
			AddError(FString(CarId) + TEXT(": ") + Error);
			continue;
		}
		const FOsdsWindscreen Real = OsdsCarModelRig::WindscreenOf(Rigged, FOsdsRigInputs::FromCar(Car).DriverEyeM * 100.0);
		AddInfo(FString::Printf(TEXT("%s: %s, %.0f x %.0f cm, lower edge %s, %s"), CarId, Real.bValid ? TEXT("windshield") : TEXT("none"), Real.WidthCm, Real.HeightCm,
			*Real.BaseCm.ToString(), Real.bTwoFaces ? TEXT("two faces") : TEXT("one face")));
		if (FString(CarId).StartsWith(TEXT("nb")))
		{
			TestTrue(TEXT("the Miata's windshield is 110 to 160 cm wide and 35 to 90 cm along its slope"), Real.bValid && Real.WidthCm > 110.0 && Real.WidthCm < 160.0
				&& Real.HeightCm > 35.0 && Real.HeightCm < 90.0);
		}
	}
	return true;
}

// Rain stands on the paint and dries; dust gathers with the distance and washes off.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarPaintWeatherTest, "OSDS.Presentation.PaintWeather", OsdsCarWeatherLookTests::Flags)
bool FOsdsCarPaintWeatherTest::RunTest(const FString&)
{
	FOsdsCarWeather Car;
	TestTrue(TEXT("a car comes dry and as dusty as its data says"), Car.Wet == 0.0 && Car.Dust == 1.0);
	for (int32 S = 0; S < 3600; ++S) Car.Step(1.0, 0.0, 25.0, 0.0);
	TestTrue(TEXT("90 km of dry road: dustier"), Car.Dust > 1.5 && Car.Dust <= FOsdsCarWeather::MostDust);
	const double Dusty = Car.Dust;
	for (int32 S = 0; S < 60; ++S) Car.Step(1.0, 4.0, 15.0, 0.5);
	TestTrue(TEXT("a minute of rain: wet all over"), Car.Wet > 0.9);
	TestTrue(TEXT("and only a little cleaner"), Car.Dust < Dusty && Car.Dust > 1.0);
	for (int32 S = 0; S < 1800; ++S) Car.Step(1.0, 4.0, 15.0, 1.0);
	TestTrue(TEXT("half an hour of rain: clean"), Car.Dust < 0.5 && Car.Dust >= FOsdsCarWeather::CleanDust);
	FOsdsCarWeather Parked = Car;
	for (int32 S = 0; S < 120; ++S) { Car.Step(1.0, 0.0, 30.0, 0.6); Parked.Step(1.0, 0.0, 0.0, 0.6); }
	TestTrue(TEXT("it dries sooner on the move"), Car.Wet < 0.1 && Parked.Wet > 0.6);
	TestTrue(TEXT("other cars follow the road's water"), FOsdsCarWeather::Of(0.0).Wet == 0.0 && FOsdsCarWeather::Of(0.85).Wet > 0.9);

	// The material takes it, and by itself looks as it did before.
	UMaterialInterface* Master = OsdsCarMaterials::GetMaster(EOsdsCarMaster::Opaque);
	FLinearColor Default(ForceInit);
	TestTrue(TEXT("the paint material has the parameter"), Master && Master->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("Weather")), Default));
	TestTrue(TEXT("and starts dry, with today's dust"), Default.Equals(FLinearColor(0.f, 1.f, 0.f, 0.f)));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
