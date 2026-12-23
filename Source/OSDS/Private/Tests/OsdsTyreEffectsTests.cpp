// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsRacingLine.h"
#include "Gameplay/OsdsTyreEffects.h"
#include "HAL/IConsoleManager.h"
#include "Tests/VehicleBenchWorld.h"
#include "Vehicle/CarDefinition.h"
#include "Vehicle/OsdsVehicleSim.h"
#include "Vehicle/OsdsVehicleTelemetry.h"

namespace
{
	constexpr EAutomationTestFlags EffectFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
	constexpr double Radius = 0.3;

	FOsdsWheelTelemetry Loaded()
	{
		FOsdsWheelTelemetry Wheel;
		Wheel.bContact = true;
		Wheel.LoadN = 4000.0;
		Wheel.PeakSlipRatio = 0.1;
		Wheel.TreadC = 90.0;
		Wheel.SurfaceKind = static_cast<uint8>(EOsdsSurfaceKind::Asphalt);
		return Wheel;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTyreEffectsRulesTest, "OSDS.Gameplay.TyreEffects.Rules", EffectFlags)
bool FOsdsTyreEffectsRulesTest::RunTest(const FString&)
{
	using namespace OsdsTyreFx;
	FOsdsWheelTelemetry Wheel = Loaded();

	// The slide itself.
	Wheel.AngularSpeedRadPerSecond = 20.0 / Radius;
	TestTrue(TEXT("a rolling tyre does not slide"), SlideMps(Wheel, 20.0, Radius) < 1e-6);
	Wheel.AngularSpeedRadPerSecond = 0.0;
	TestTrue(TEXT("a locked one slides at road speed"), FMath::IsNearlyEqual(SlideMps(Wheel, 25.0, Radius), 25.0, 1e-6));
	Wheel.AngularSpeedRadPerSecond = 15.0 / Radius;
	TestTrue(TEXT("a burnout slides on the spot"), FMath::IsNearlyEqual(SlideMps(Wheel, 0.0, Radius), 15.0, 1e-6));

	// Smoke.
	Wheel = Loaded();
	Wheel.SlipRatio = -1.0;
	Wheel.LongitudinalForceN = -3800.0;
	const double Locked = Smoke(Wheel, 25.0, 25.0, 0.0);
	TestTrue(FString::Printf(TEXT("a locked wheel at 90 km/h smokes (%.2f)"), Locked), Locked > 0.5);
	TestEqual(TEXT("not on a wet road"), Smoke(Wheel, 25.0, 25.0, 0.6), 0.0);
	TestTrue(TEXT("barely at walking pace"), Smoke(Wheel, 2.0, 2.0, 0.0) < 0.03);
	Wheel.TreadC = 20.0;
	TestTrue(TEXT("a cold tread smokes less"), Smoke(Wheel, 25.0, 25.0, 0.0) < Locked);
	Wheel = Loaded();
	Wheel.SlipRatio = 0.02;
	Wheel.LongitudinalForceN = 2000.0;
	TestEqual(TEXT("a gripping tyre does not smoke"), Smoke(Wheel, 30.0, 0.6, 0.0), 0.0);

	// A burnout: standing, the driven wheel spinning 15 m/s at its rim against 5 kN.
	Wheel = Loaded();
	Wheel.AngularSpeedRadPerSecond = 15.0 / Radius;
	Wheel.SlipRatio = 5.0;
	Wheel.LongitudinalForceN = 5000.0;
	const double Burnout = Smoke(Wheel, 0.0, SlideMps(Wheel, 0.0, Radius), 0.0);
	TestTrue(FString::Printf(TEXT("a burnout smokes (%.2f)"), Burnout), Burnout > 0.5);
	// A car sliding 25 degrees sideways at 30 m/s against 6 kN: a spin.
	Wheel = Loaded();
	Wheel.AngularSpeedRadPerSecond = 30.0 / Radius;
	Wheel.SlipAngleDeg = 25.0;
	Wheel.LateralForceN = 6000.0;
	const double Spin = Smoke(Wheel, 30.0, SlideMps(Wheel, 30.0, Radius), 0.0);
	TestTrue(FString::Printf(TEXT("a car sliding sideways smokes (%.2f)"), Spin), Spin > 0.5);
	// A gentle corner: 3 degrees of slip, well under the tyre's 8 degree peak.
	Wheel.SlipAngleDeg = 3.0;
	Wheel.LateralForceN = 3000.0;
	TestEqual(TEXT("a gentle corner does not smoke"), Smoke(Wheel, 25.0, SlideMps(Wheel, 25.0, Radius), 0.0), 0.0);
	// Just past the peak: a wisp at most.
	Wheel.SlipAngleDeg = 10.0;
	Wheel.LateralForceN = 5000.0;
	const double Edge = Smoke(Wheel, 25.0, SlideMps(Wheel, 25.0, Radius), 0.0);
	TestTrue(FString::Printf(TEXT("on the limit only a wisp (%.2f)"), Edge), Edge < 0.2);

	// Spray.
	TestEqual(TEXT("no spray on a dry road"), Spray(0.0, 35.0), 0.0);
	TestEqual(TEXT("none from a crawling car"), Spray(1.0, 3.0), 0.0);
	TestTrue(TEXT("more with speed"), Spray(0.8, 28.0) > Spray(0.8, 15.0));
	TestTrue(TEXT("more with water"), Spray(0.5, 25.0) > Spray(0.25, 25.0));
	TestTrue(TEXT("a soaked highway is full"), Spray(0.85, 31.0) > 0.99);

	// Dust.
	TestEqual(TEXT("no dust on asphalt"), Dust(EOsdsSurfaceKind::Asphalt, 25.0, 0.0, 0.0), 0.0);
	TestEqual(TEXT("none from an unknown ground"), Dust(EOsdsSurfaceKind::Unknown, 25.0, 0.0, 0.0), 0.0);
	TestEqual(TEXT("none in rain"), Dust(EOsdsSurfaceKind::Gravel, 25.0, 0.0, 0.5), 0.0);
	TestEqual(TEXT("none from a parked car"), Dust(EOsdsSurfaceKind::Gravel, 0.0, 0.0, 0.0), 0.0);
	TestTrue(TEXT("AP-42: four times the speed, eight times the dust each second"),
		FMath::IsNearlyEqual(Dust(EOsdsSurfaceKind::Gravel, 20.0, 0.0, 0.0) / Dust(EOsdsSurfaceKind::Gravel, 5.0, 0.0, 0.0), 8.0, 1e-6));
	TestTrue(TEXT("grass gives less than gravel"), Dust(EOsdsSurfaceKind::Grass, 20.0, 0.0, 0.0) < Dust(EOsdsSurfaceKind::Gravel, 20.0, 0.0, 0.0));
	TestTrue(TEXT("a wheel spinning on the spot digs"), Dust(EOsdsSurfaceKind::Dirt, 0.0, 12.0, 0.0) > 0.2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTyreEffectsWaterTest, "OSDS.Gameplay.TyreEffects.Water", EffectFlags)
bool FOsdsTyreEffectsWaterTest::RunTest(const FString&)
{
	using namespace OsdsTyreFx;
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Fx.TyreSpray"));
	if (!TestNotNull(TEXT("the spray switch"), Switch)) return false;
	const int32 SwitchWas = Switch->GetInt();
	Switch->SetWithCurrentPriority(1);

	// A lake bed on a dry day: the ground counts as grass, which gave faint dust.
	const FTyreWater Dry;
	FOsdsWheelTelemetry Wheel = Loaded();
	Wheel.SurfaceKind = static_cast<uint8>(EOsdsSurfaceKind::Grass);
	const FThrown Land = Thrown(Wheel, 15.0, 0.0, 0.0, Dry);
	TestTrue(TEXT("dry grass still gives dust"), Land.Kind == EKind::Dust && Land.Strength > 0.03);
	Wheel.WaterDepthM = 0.2;
	const FThrown Lake = Thrown(Wheel, 15.0, 0.0, 0.0, Dry);
	TestTrue(FString::Printf(TEXT("in a lake it throws water (%.2f)"), Lake.Strength), Lake.Kind == EKind::Splash && Lake.Strength > 0.9 && Lake.PerSecond > 0.0);
	TestTrue(TEXT("less when slow"), Thrown(Wheel, 3.0, 0.0, 0.0, Dry).Strength < Lake.Strength);
	TestTrue(TEXT("a wheel spinning on the spot throws it too"), Thrown(Wheel, 0.0, 8.0, 0.0, Dry).Strength > 0.3);
	TestEqual(TEXT("a wheel at rest does not"), Thrown(Wheel, 0.0, 0.0, 0.0, Dry).Strength, 0.0);
	TestTrue(TEXT("a wheel wholly under water throws nothing up"), Splash(2.0, 15.0) == 0.0 && Splash(0.5, 15.0) > 0.9);
	Wheel.WaterDepthM = 0.02;
	const FThrown Shallow = Thrown(Wheel, 15.0, 0.0, 0.0, Dry);
	TestTrue(TEXT("less where it is shallow, never dust"), Shallow.Kind == EKind::Splash && Shallow.Strength > 0.1 && Shallow.Strength < Lake.Strength);
	Switch->SetWithCurrentPriority(0);
	const FThrown Off = Thrown(Wheel, 15.0, 0.0, 0.0, Dry);
	TestTrue(TEXT("switched off: no water, and no dust either"), Off.Kind != EKind::Dust && Off.Strength == 0.0);
	Switch->SetWithCurrentPriority(1);

	// Out of it onto a dry road at 10 m/s.
	FTyreWater Water;
	TestFalse(TEXT("a tyre starts dry"), Water.IsWet());
	Water.Step(0.2, 0.1, 0.01);
	Wheel = Loaded();
	const FThrown First = Thrown(Wheel, 10.0, 0.0, 0.0, Water);
	TestTrue(FString::Printf(TEXT("the first metre still sprays, a little (%.2f)"), First.Strength), First.Kind == EKind::Spray && First.Strength > 0.2 && First.Strength < Lake.Strength);
	Wheel.SurfaceKind = static_cast<uint8>(EOsdsSurfaceKind::Gravel);
	TestTrue(TEXT("on gravel too, not dust"), Thrown(Wheel, 10.0, 0.0, 0.0, Water).Kind == EKind::Spray);
	Wheel = Loaded();
	double Last = First.Strength;
	for (int32 I = 0; I < 50; ++I)
	{
		Water.Step(0.0, 0.1, 0.01);
		const double Now = Thrown(Wheel, 10.0, 0.0, 0.0, Water).Strength;
		TestTrue(TEXT("it fades with every metre"), Now < Last);
		Last = Now;
	}
	for (int32 I = 0; I < 60; ++I) Water.Step(0.0, 0.1, 0.01);
	TestEqual(TEXT("after 11 m the road is dry again"), Thrown(Wheel, 10.0, 0.0, 0.0, Water).Strength, 0.0);
	TestTrue(TEXT("but the tyre still drips"), Water.IsWet() && Water.DripShare() > 0.5);
	for (int32 I = 0; I < 300; ++I) Water.Step(0.0, 0.0, 0.01);
	TestFalse(TEXT("a few seconds later it is dry"), Water.IsWet());
	Switch->SetWithCurrentPriority(SwitchWas);

	// A reset is seen by the car's own move (its tyres may be in the air); driving fast at a low frame rate is not one.
	TestTrue(TEXT("put back on the road 20 m away"), WasPlaced(FVector::ZeroVector, FVector(2000.0, 0.0, 0.0), FVector::ZeroVector, 1.0 / 60.0));
	TestFalse(TEXT("250 km/h at 10 frames a second is driving"), WasPlaced(FVector::ZeroVector, FVector(700.0, 0.0, 0.0), FVector(7000.0, 0.0, 0.0), 0.1));

	// A drip falls, and is gone at about the ground.
	FRandomStream Random(7);
	UOsdsTyreEffects::FPuff Drop = UOsdsTyreEffects::Make(EKind::Drip, EOsdsSurfaceKind::Asphalt, 1.0, FVector::ZeroVector, FVector::ZeroVector, Random);
	const double From = Drop.AtCm.Z;
	TestTrue(TEXT("a drip is small"), Drop.EndM < 0.1f);
	while (Drop.AgeS < Drop.LifeS) Drop.Step(1.f / 60.f, FVector::ZeroVector);
	TestTrue(FString::Printf(TEXT("it falls (%.0f to %.0f cm)"), From, Drop.AtCm.Z), From > 30.0 && Drop.AtCm.Z < 0.5 * From && Drop.AtCm.Z > -5.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWheelWaterDepthTest, "OSDS.Vehicle.WheelWaterDepth", EffectFlags)
bool FOsdsWheelWaterDepthTest::RunTest(const FString&)
{
	// Each wheel reports the water over its own ground: here the left side stands in 0.2 m, the right on land.
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("nb1999"), Car)) return false;
	FOsdsVehicleSim Sim;
	Sim.Initialize(Car);
	Sim.ResetState();
	FOsdsBodyState Body;
	Body.PositionM = -Sim.GetReferenceOriginLocalM();
	Body.CenterOfMassM = Body.PositionM + Sim.GetCenterOfMassLocalM();
	double LeftDepthM = 0.2;
	auto Bed = [&LeftDepthM](const FVector3d& StartM, const FVector3d& EndM, FOsdsGroundHit& OutHit)
	{
		if (StartM.Z < 0.0 || EndM.Z > 0.0) return false;
		OutHit.PointM = FMath::Lerp(StartM, EndM, StartM.Z / (StartM.Z - EndM.Z));
		OutHit.NormalM = FVector3d::UnitZ();
		OutHit.SurfaceKind = static_cast<uint8>(EOsdsSurfaceKind::Grass);
		OutHit.WaterDepthM = OutHit.PointM.Y < 0.0 ? LeftDepthM : 0.0;
		return true;
	};
	FOsdsVehicleControls Controls;
	FOsdsBodyForces Forces;
	Sim.Step(1.0 / 360.0, 1, Controls, Body, Bed, Forces);
	for (int32 I = 0; I < 4; ++I)
	{
		TestTrue(TEXT("the wheel stands on the bed"), Sim.State.Wheels[I].bContact);
		TestEqual(TEXT("and knows how deep it is"), Sim.State.Wheels[I].WaterDepthM, I % 2 == 0 ? 0.2 : 0.0);
	}
	LeftDepthM = 0.0;
	Sim.Step(1.0 / 360.0, 1, Controls, Body, Bed, Forces);
	TestEqual(TEXT("out of the water: none"), Sim.State.Wheels[0].WaterDepthM, 0.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTyreEffectsBudgetTest, "OSDS.Gameplay.TyreEffects.Budget", EffectFlags)
bool FOsdsTyreEffectsBudgetTest::RunTest(const FString&)
{
	using namespace OsdsTyreFx;
	TestEqual(TEXT("under the budget nothing shrinks"), CoverageScale(0.8, 1.25), 1.0);
	// Shrinking the sizes by the scale brings the area to the budget.
	TestTrue(TEXT("over it the area comes back to it"), FMath::IsNearlyEqual(5.0 * FMath::Square(CoverageScale(5.0, 1.25)), 1.25, 1e-9));
	TestEqual(TEXT("no budget, no puffs"), CoverageScale(1.0, 0.0), 0.0);
	TestTrue(TEXT("twice as far, a quarter of the screen"), FMath::IsNearlyEqual(ScreenShare(2.0, 10.0, 0.7, 0.4), 4.0 * ScreenShare(2.0, 20.0, 0.7, 0.4), 1e-9));
	TestEqual(TEXT("never more than the whole screen"), ScreenShare(50.0, 1.0, 0.7, 0.4), 1.0);

	// A puff's life: it grows, it fades to nothing, and the air takes it over.
	FRandomStream Random(7);
	const FVector Wind(300.0, 0.0, 0.0);
	for (const EKind Kind : { EKind::Spray, EKind::Smoke, EKind::Dust, EKind::Splash })
	{
		UOsdsTyreEffects::FPuff P = UOsdsTyreEffects::Make(Kind, EOsdsSurfaceKind::Gravel, 1.0, FVector::ZeroVector, FVector(0.0, 3000.0, 0.0), Random);
		const float StartSize = P.SizeM();
		const FVector StartVelocity = P.VelocityCm;
		TestTrue(TEXT("it lives some seconds at most"), P.LifeS > 0.5f && P.LifeS < 8.f);
		float Peak = 0.f;
		while (P.AgeS < P.LifeS)
		{
			P.Step(1.f / 60.f, Wind);
			Peak = FMath::Max(Peak, P.Alpha());
		}
		// Smoke reads plainly; spray and dust stay softer.
		TestTrue(TEXT("it shows, softly"), Peak > 0.1f && Peak < (Kind == EKind::Smoke ? 0.75f : 0.5f));
		TestTrue(TEXT("it grows"), P.SizeM() > 2.f * StartSize);
		TestTrue(TEXT("it ends clear"), P.Alpha() < 0.01f);
		TestTrue(TEXT("the air slows it to the wind"), (P.VelocityCm - Wind).Size() < 0.15 * (StartVelocity - Wind).Size());
		TestTrue(TEXT("it never sinks"), P.AtCm.Z > 0.0);
	}
	// A full lock-up's smoke hangs longer and spreads wider than a light slide's.
	const UOsdsTyreEffects::FPuff Thick = UOsdsTyreEffects::Make(EKind::Smoke, EOsdsSurfaceKind::Asphalt, 1.0, FVector::ZeroVector, FVector::ZeroVector, Random);
	const UOsdsTyreEffects::FPuff Wisp = UOsdsTyreEffects::Make(EKind::Smoke, EOsdsSurfaceKind::Asphalt, 0.15, FVector::ZeroVector, FVector::ZeroVector, Random);
	TestTrue(FString::Printf(TEXT("thick smoke lingers (%.1f s against %.1f s)"), Thick.LifeS, Wisp.LifeS), Thick.LifeS > 4.f && Wisp.LifeS < 3.f);
	TestTrue(TEXT("and spreads wider"), Thick.EndM > 1.5f * Wisp.EndM);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWetLineCarTest, "OSDS.Gameplay.RacingLine.WetCar", EffectFlags)
bool FOsdsWetLineCarTest::RunTest(const FString&)
{
	const FOsdsLineCar Dry;
	const FOsdsLineCar Wet = Dry.InRain(1.0);
	TestEqual(TEXT("a dry road changes nothing"), Dry.InRain(0.0).GripG, Dry.GripG);
	TestTrue(TEXT("a soaked one takes 30 % of the grip"), FMath::IsNearlyEqual(Wet.GripG, 0.7 * Dry.GripG, 1e-9));
	TestTrue(TEXT("and of the brakes"), FMath::IsNearlyEqual(Wet.BrakeG, 0.7 * Dry.BrakeG, 1e-9));
	TestEqual(TEXT("the engine stays"), Wet.WheelPowerW, Dry.WheelPowerW);
	return true;
}

#endif
