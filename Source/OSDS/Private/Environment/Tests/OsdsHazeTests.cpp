// Copyright OSDS contributors. All Rights Reserved.

#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/PostProcessComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/VolumetricCloudComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Environment/OsdsDaylightModel.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsHaze.h"
#include "Environment/OsdsWeather.h"
#include "HAL/IConsoleManager.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsHazeTests
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter;

	/** How far one sees with this haze over clean air, km (Koschmieder, 2 percent contrast). */
	double ViewKm(const FOsdsHaze::FAir& Air)
	{
		return 3.912 / (Air.SurfacePerKm + 0.0116);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsHazeAirTest, "OSDS.Environment.Haze.Air", OsdsHazeTests::Flags)
bool FOsdsHazeAirTest::RunTest(const FString&)
{
	using OsdsHazeTests::ViewKm;
	// Atlanta and Phoenix, both reported as "10 miles or more" (40 km here).
	const FOsdsHaze::FAir Damp = FOsdsHaze::Air(40.0, 90.0, 0.0, 33.75, -84.39, 30.0);
	const FOsdsHaze::FAir East = FOsdsHaze::Air(40.0, 50.0, 0.0, 33.75, -84.39, 30.0);
	const FOsdsHaze::FAir Desert = FOsdsHaze::Air(40.0, 20.0, 0.0, 33.45, -112.07, 30.0);
	TestTrue(FString::Printf(TEXT("a damp Atlanta day %.0f km"), ViewKm(Damp)), ViewKm(Damp) > 25.0 && ViewKm(Damp) < 60.0);
	TestTrue(FString::Printf(TEXT("an average eastern day %.0f km"), ViewKm(East)), ViewKm(East) > 90.0 && ViewKm(East) < 130.0);
	TestTrue(FString::Printf(TEXT("the desert %.0f km"), ViewKm(Desert)), ViewKm(Desert) > 170.0);
	TestTrue(TEXT("dry haze is bluer than damp haze"), Desert.Angstrom > Damp.Angstrom + 0.3);

	// A real report counts, wherever it is; smoke shows in the desert too.
	TestTrue(TEXT("10 km of view stays 10 km"), FMath::Abs(ViewKm(FOsdsHaze::Air(10.0, 20.0, 0.0, 33.45, -112.07, 30.0)) - 10.0) < 0.1);
	TestTrue(TEXT("smoke hides the desert hills"), ViewKm(FOsdsHaze::Air(40.0, 20.0, 0.6, 33.45, -112.07, 30.0)) < 20.0);
	// No step on the way from the capped 40 km down.
	double Last = FOsdsHaze::Air(40.0, 20.0, 0.0, 33.45, -112.07, 30.0).SurfacePerKm;
	for (double Km = 39.5; Km >= 8.0; Km -= 0.5)
	{
		const double Now = FOsdsHaze::Air(Km, 20.0, 0.0, 33.45, -112.07, 30.0).SurfacePerKm;
		TestTrue(FString::Printf(TEXT("smooth at %.1f km"), Km), Now >= Last && Now - Last < 0.04);
		Last = Now;
	}
	TestTrue(TEXT("Seattle is damp, Spokane dry"), FOsdsHaze::DryClimate(47.6, -122.33) < 0.1 && FOsdsHaze::DryClimate(47.66, -117.43) > 0.9);

	// What Unreal draws with these numbers (HeightFogCommon.ush: exp2, and ln 2 in the line integral) is what was asked for.
	const double DensityPerCm = FOsdsHaze::FogDensity(0.5) / 1000.0;
	const double LeftAfter1Km = FMath::Pow(2.0, -DensityPerCm * FMath::Loge(2.0) * 100000.0);
	TestTrue(FString::Printf(TEXT("0.5 per km leaves %.3f after 1 km"), LeftAfter1Km), FMath::Abs(LeftAfter1Km - FMath::Exp(-0.5)) < 0.001);
	const double AtScaleHeight = FMath::Pow(2.0, -FOsdsHaze::FogFalloff(150.0) / 1000.0 * 15000.0);
	TestTrue(TEXT("a third is left at the scale height"), FMath::Abs(AtScaleHeight - FMath::Exp(-1.0)) < 0.001);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsHazeMistTest, "OSDS.Environment.Haze.MistAndRays", OsdsHazeTests::Flags)
bool FOsdsHazeMistTest::RunTest(const FString&)
{
	TestTrue(TEXT("a calm damp sunrise has mist"), FOsdsHaze::MorningMist(97.0, 0.5, 0.1, false, 3.0, 80.0) > 0.95);
	TestEqual(TEXT("none at noon"), FOsdsHaze::MorningMist(97.0, 0.5, 0.1, false, 50.0, 170.0), 0.0);
	TestEqual(TEXT("none in the evening"), FOsdsHaze::MorningMist(97.0, 0.5, 0.1, false, 3.0, 280.0), 0.0);
	TestEqual(TEXT("none in wind"), FOsdsHaze::MorningMist(97.0, 5.0, 0.1, false, 3.0, 80.0), 0.0);
	TestEqual(TEXT("none in dry air"), FOsdsHaze::MorningMist(50.0, 0.5, 0.1, false, 3.0, 80.0), 0.0);
	TestEqual(TEXT("none in rain"), FOsdsHaze::MorningMist(97.0, 0.5, 0.1, true, 3.0, 80.0), 0.0);

	TestTrue(TEXT("a low sun has rays"), FOsdsHaze::RayStrength(8.0, 80.0, 0.0) > 0.05f);
	TestEqual(TEXT("a high sun has none"), FOsdsHaze::RayStrength(50.0, 80.0, 0.0), 0.0f);
	TestEqual(TEXT("a closed deck has none"), FOsdsHaze::RayStrength(8.0, 80.0, 1.0), 0.0f);

	// CIE overcast sky: three times as bright overhead as at the horizon, and the whole sky gives the ground its lux.
	TestTrue(TEXT("overhead 3 : 1"), FMath::IsNearlyEqual(FOsdsHaze::OvercastLuminance(10000.0, 90.0) / FOsdsHaze::OvercastLuminance(10000.0, 0.0), 3.0, 1.0e-6));
	double Lux = 0.0;
	for (int32 Deg = 0; Deg < 90; ++Deg)
	{
		const double El = FMath::DegreesToRadians(Deg + 0.5);
		Lux += FOsdsHaze::OvercastLuminance(10000.0, Deg + 0.5) * FMath::Sin(El) * FMath::Cos(El) * 2.0 * UE_DOUBLE_PI * FMath::DegreesToRadians(1.0);
	}
	TestTrue(FString::Printf(TEXT("the sky adds up to %.0f of 10000 lux"), Lux), FMath::Abs(Lux - 10000.0) < 20.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsHazeRainSkyTest, "OSDS.Environment.Haze.RainSky", OsdsHazeTests::Flags)
bool FOsdsHazeRainSkyTest::RunTest(const FString&)
{
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Look.Haze"));
	if (!TestNotNull(TEXT("osds.Look.Haze"), Switch)) return false;
	const int32 Was = Switch->GetInt();
	Switch->Set(1);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("OsdsHazeRainSkyTest"));
	if (!TestNotNull(TEXT("world"), World)) { Switch->Set(Was); return false; }
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	if (AOsdsEnvironment* Env = World->SpawnActor<AOsdsEnvironment>())
	{
		const UExponentialHeightFogComponent* Fog = Env->FindComponentByClass<UExponentialHeightFogComponent>();
		const UVolumetricCloudComponent* Clouds = Env->FindComponentByClass<UVolumetricCloudComponent>();
		const USkyAtmosphereComponent* Air = Env->FindComponentByClass<USkyAtmosphereComponent>();
		FOsdsWeatherConditions Rain;
		Rain.bRaining = true;
		Rain = FOsdsWeather::WithRainSky(Rain);
		Env->SetPlace(41.88, -87.63);
		Env->SetUtcTime(FDateTime(2025, 6, 21, 18, 0, 0)); // noon in Chicago
		const float FairSun = Env->Sun->Intensity;
		TestEqual(TEXT("fair weather has no deck"), Env->GetClosedDeck(), 0.0f);
		Env->SetWeather(Rain);
		TestEqual(TEXT("rain while arriving: the deck is there"), Env->GetClosedDeck(), 1.0f);
		TestTrue(TEXT("no sunlight through it"), Env->Sun->Intensity > 0.0f && Env->Sun->Intensity < 0.01f * FairSun && !Env->Sun->CastShadows);
		TestFalse(TEXT("nor clouds to draw behind it"), Clouds->IsVisible());
		TestEqual(TEXT("the sun-lit haze is off"), Air->MieScatteringScale, 0.0f);
		// The haze has the light of the sky behind it.
		const double Horizon = FOsdsHaze::OvercastLuminance(FOsdsDaylightModel::HorizontalIlluminanceLux(Env->GetSunPosition().ApparentElevationDeg, 1.0), 0.0);
		TestTrue(TEXT("the haze is drawn in the deck's light"), Fog->FogDensity > 0.0f && FMath::Abs(Fog->FogInscatteringLuminance.G - Horizon) < 0.02 * Horizon);
		TestFalse(TEXT("no volumetric fog by day under a deck"), Fog->bEnableVolumetricFog);
		Env->SetUtcTime(FDateTime(2025, 6, 22, 5, 0, 0)); // midnight
		TestTrue(TEXT("lamps glow in the rain at night"), Fog->bEnableVolumetricFog && FOsdsHaze::LampScatter() > 1.0f);

		// During a drive the deck comes slowly.
		Env->SetWeather(FOsdsWeatherConditions());
		Env->SetUtcTime(FDateTime(2025, 6, 21, 18, 0, 0));
		Env->Tick(61.0f);
		const double FairGround = Env->GetNaturalGroundIlluminanceLux();
		Env->SetWeather(Rain);
		TestEqual(TEXT("no jump when rain starts"), Env->GetClosedDeck(), 0.0f);
		TestTrue(TEXT("nor in the light that rooms and shaded walls go by"), Env->GetNaturalGroundIlluminanceLux() > 0.95 * FairGround);
		Env->Tick(10.0f);
		TestTrue(TEXT("it closes in"), Env->GetClosedDeck() > 0.1f && Env->GetClosedDeck() < 0.5f && Clouds->IsVisible());
		Env->Tick(60.0f);
		TestEqual(TEXT("and is whole after a minute"), Env->GetClosedDeck(), 1.0f);

		// Rain on a misty dawn: neither the mist goes nor the lamps' glow comes in one frame.
		FOsdsWeatherConditions Calm;
		Calm.HumidityPct = 97.0f;
		Calm.WindSpeedMs = 0.5f;
		Env->SetWeather(Calm);
		Env->SetUtcTime(FDateTime(2025, 6, 21, 10, 40, 0)); // the sun about 2 degrees up in Chicago
		const float Mist = Fog->SecondFogData.FogDensity;
		TestTrue(TEXT("a misty dawn"), Mist > 0.02f && Fog->bEnableVolumetricFog);
		TestEqual(TEXT("no boost without rain"), FOsdsHaze::LampScatter(), 1.0f);
		Env->SetWeather(Rain);
		TestTrue(TEXT("the mist does not vanish at the first drop"), Fog->SecondFogData.FogDensity > 0.9f * Mist);
		TestTrue(TEXT("the lamps do not flare at the first drop"), FOsdsHaze::LampScatter() < 1.5f);
		Env->Tick(60.0f);
		TestTrue(TEXT("after a minute it is gone"), Fog->SecondFogData.FogDensity < 0.02f * Mist && FOsdsHaze::LampScatter() > 4.0f);
		// Thick air by day in the desert, no fog of our own: nothing to pay for at night.
		FOsdsWeatherConditions Hazy;
		Hazy.VisibilityM = 10000.0f;
		Hazy.HumidityPct = 40.0f;
		Env->SetWeather(Hazy);
		Env->SetUtcTime(FDateTime(2025, 6, 22, 5, 0, 0));
		TestFalse(TEXT("no volumetric fog without fog"), Fog->bEnableVolumetricFog);
		Env->SetUtcTime(FDateTime(2025, 6, 21, 18, 0, 0));

		Switch->Set(0);
		Env->Tick(1.0f);
		TestTrue(TEXT("switched off: the old sky at once"), Env->GetClosedDeck() == 0.0f && Clouds->IsVisible() && Env->Sun->Intensity > 0.9f * FairSun && Air->MieScatteringScale > 0.0f);
		TestEqual(TEXT("and no second fog"), Fog->SecondFogData.FogDensity, 0.0f);
	}
	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(false);
	Switch->Set(Was);
	FOsdsHaze::SetLampScatter(1.0f);
	return true;
}

#endif
