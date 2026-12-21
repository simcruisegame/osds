// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsTrackGrip.h"
#include "Tests/VehicleBenchWorld.h"
#include "Vehicle/CarDefinition.h"
#include "Vehicle/OsdsSurfaces.h"
#include "Vehicle/OsdsTyreHeat.h"
#include "Vehicle/OsdsVehicleSim.h"
#include "World/OsdsSurfaceStrips.h"
#include "World/OsdsTracks.h"

namespace
{
	constexpr EAutomationTestFlags SurfaceTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	FOsdsSurfaceGrip GripOf(EOsdsSurfaceType Type, double Kmh, double Wet, EOsdsSurfaceType Strip = EOsdsSurfaceType::Unknown, double Share = 0.0)
	{
		FOsdsSurfaceInput In;
		In.Type = Type;
		In.SpeedMps = Kmh / 3.6;
		In.WetShare = Wet;
		In.Strip = Strip;
		In.StripShare = Share;
		return OsdsSurfaces::Evaluate(In);
	}

	/** A flat road at Z = 0 of one surface type. */
	struct FTypedRoad
	{
		uint8 Type = 0;
		bool operator()(const FVector3d& StartM, const FVector3d& EndM, FOsdsGroundHit& OutHit) const
		{
			if (StartM.Z < 0.0 || EndM.Z > 0.0) return false;
			OutHit.PointM = FMath::Lerp(StartM, EndM, StartM.Z / (StartM.Z - EndM.Z));
			OutHit.NormalM = FVector3d::UnitZ();
			OutHit.SurfaceType = Type;
			OutHit.SurfaceKind = static_cast<uint8>(OsdsSurfaces::FamilyOf(static_cast<EOsdsSurfaceType>(Type)));
			return true;
		}
	};

	/**
	 * Coasts the car, foot off, from SpeedMps until it stops or MaxS passes: in neutral, or with bTopGear in its highest gear
	 * with the clutch up. Returns the distance (m) and the mean deceleration (g) over the first second. The gearbox is manual
	 * here: the automatic has no neutral and ignores the clutch pedal, so its engine drags the car (0.09 g instead of 0.04 g).
	 */
	double Coast(const FOsdsCarDefinition& Car, EOsdsSurfaceType Type, double SpeedMps, double& OutFirstSecondG, double MaxS = 30.0, bool bTopGear = false)
	{
		FOsdsVehicleSim Sim;
		Sim.Initialize(Car);
		Sim.bSteeringAssist = false;
		Sim.ResetState();
		Sim.SetManual(true, 0.0); // at a standstill: neutral
		if (bTopGear) Sim.SelectRatio(Car.ForwardGearRatios.Num());
		Sim.SetRolling(SpeedMps);
		if (bTopGear)
		{
			// The engine turns with the road from the start, so it neither stalls nor jerks the car.
			Sim.State.EngineOmegaRadPerSecond = SpeedMps / Sim.GetTireRadiusM() * Car.ForwardGearRatios.Last() * Car.FinalDriveRatio;
			Sim.State.EngineRpm = Sim.State.EngineOmegaRadPerSecond * 60.0 / UE_DOUBLE_TWO_PI;
		}
		FTypedRoad Road;
		Road.Type = static_cast<uint8>(Type);
		FOsdsBodyForces Forces;
		FOsdsVehicleControls Controls;
		const double Dt = 1.0 / 360.0;
		double V = SpeedMps, X = 0.0, T = -0.5;
		OutFirstSecondG = 0.0;
		// Half a second held at the speed first, so the wheels spin up to the road.
		while (V > 0.5 && T < MaxS)
		{
			FOsdsBodyState Body;
			Body.PositionM = -Sim.GetReferenceOriginLocalM();
			Body.CenterOfMassM = Body.PositionM + Sim.GetCenterOfMassLocalM();
			Body.LinearVelocityMps = FVector3d(V, 0.0, 0.0);
			Sim.Step(Dt, 1, Controls, Body, Road, Forces);
			const double A = Forces.ForceN.X / FMath::Max(Car.MassKg, 1.0);
			T += Dt;
			if (T <= 0.0) continue;
			if (T < 1.0) OutFirstSecondG += -A / 9.80665 * Dt;
			V += A * Dt;
			X += V * Dt;
		}
		return X;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSurfaceTableTest, "OSDS.Vehicle.Surface.Table", SurfaceTestFlags)
bool FOsdsSurfaceTableTest::RunTest(const FString& Parameters)
{
	TestTrue(TEXT("data/physics/surfaces.json loads"), OsdsSurfaces::IsLoaded());
	for (int32 I = 1; I < static_cast<int32>(EOsdsSurfaceType::Count); ++I)
	{
		const EOsdsSurfaceType T = static_cast<EOsdsSurfaceType>(I);
		TestEqual(FString::Printf(TEXT("%s round-trips its name"), OsdsSurfaces::Name(T)), OsdsSurfaces::FromName(OsdsSurfaces::Name(T)), T);
		const FOsdsSurfaceRow& R = OsdsSurfaces::Row(T);
		TestTrue(FString::Printf(TEXT("%s: grip in reason"), OsdsSurfaces::Name(T)), R.Dry > 0.3 && R.Dry < 1.3 && R.Wet60 > 0.3 && R.Wet60 <= 1.0);
	}
	// ASTM E1960 (IFI): Sp = 14.2 + 89.7 MPD; MPD 0.5 mm gives 59.05 km/h.
	TestTrue(TEXT("IFI speed constant"), FMath::IsNearlyEqual(OsdsSurfaces::SpeedConstantKmh(0.5), 59.05, 1e-6));
	// The families the sound, marks and haptics read.
	TestEqual(TEXT("track concrete is concrete"), OsdsSurfaces::FamilyOf(EOsdsSurfaceType::TrackConcrete), EOsdsSurfaceKind::Concrete);
	TestEqual(TEXT("track asphalt is asphalt"), OsdsSurfaces::FamilyOf(EOsdsSurfaceType::TrackAsphalt), EOsdsSurfaceKind::Asphalt);
	TestEqual(TEXT("a gravel trap is gravel"), OsdsSurfaces::FamilyOf(EOsdsSurfaceType::GravelTrap), EOsdsSurfaceKind::Gravel);
	// A bad table is refused, not half read.
	TArray<FOsdsSurfaceRow> Rows;
	FOsdsSurfaceModel Model;
	FString Error;
	TestFalse(TEXT("an empty table is refused"), OsdsSurfaces::Parse(TEXT("{\"version\":1,\"surfaces\":{}}"), Rows, Model, Error));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSurfaceWetSpeedTest, "OSDS.Vehicle.Surface.WetSpeed", SurfaceTestFlags)
bool FOsdsSurfaceWetSpeedTest::RunTest(const FString& Parameters)
{
	// Dry grip does not depend on speed; wet grip falls with it, faster on a smooth (low macrotexture) surface (PIARC
	// F(S) = F60 exp((60 - S) / Sp), Sp from the macrotexture, ASTM E1960).
	const double Dry40 = GripOf(EOsdsSurfaceType::DenseAsphalt, 40.0, 0.0).Peak, Dry120 = GripOf(EOsdsSurfaceType::DenseAsphalt, 120.0, 0.0).Peak;
	TestTrue(TEXT("dry: the same at any speed"), FMath::IsNearlyEqual(Dry40, Dry120, 1e-9));
	for (const EOsdsSurfaceType T : { EOsdsSurfaceType::AgedAsphalt, EOsdsSurfaceType::DenseAsphalt, EOsdsSurfaceType::OpenGraded })
	{
		const FOsdsSurfaceGrip A = GripOf(T, 40.0, 1.0), B = GripOf(T, 120.0, 1.0);
		AddInfo(FString::Printf(TEXT("SURFACE %s wet: peak %.3f at 40, %.3f at 120 km/h; slide %.3f, %.3f"), OsdsSurfaces::Name(T),
			A.Peak, B.Peak, A.Peak * A.SlideRatio, B.Peak * B.SlideRatio));
		TestTrue(FString::Printf(TEXT("%s: wet grip falls with speed"), OsdsSurfaces::Name(T)), B.Peak < A.Peak);
	}
	auto Loss = [](EOsdsSurfaceType T) { return GripOf(T, 120.0, 1.0).Peak / GripOf(T, 40.0, 1.0).Peak; };
	TestTrue(TEXT("polished (MPD 0.5) loses more with speed than open-graded (MPD 2.0)"), Loss(EOsdsSurfaceType::AgedAsphalt) < Loss(EOsdsSurfaceType::OpenGraded));
	// The locked-wheel (sliding) friction falls faster than the peak (Sp for slide, 2.5 Sp for peak: estimate).
	const FOsdsSurfaceGrip S40 = GripOf(EOsdsSurfaceType::AgedAsphalt, 40.0, 1.0), S120 = GripOf(EOsdsSurfaceType::AgedAsphalt, 120.0, 1.0);
	TestTrue(TEXT("wet: the slide falls faster than the peak"), S120.SlideRatio < S40.SlideRatio);
	// A water film: deeper on smooth road and a flat cross slope (Gallaway 1979), so aquaplaning comes sooner.
	const double FilmFlat = OsdsSurfaces::WaterFilmMm(0.5, 26.0, 0.25, 0.01), FilmCrowned = OsdsSurfaces::WaterFilmMm(0.5, 26.0, 0.25, 0.03);
	const double FilmOpen = OsdsSurfaces::WaterFilmMm(2.0, 26.0, 0.25, 0.02), FilmDense = OsdsSurfaces::WaterFilmMm(0.7, 26.0, 0.25, 0.02);
	AddInfo(FString::Printf(TEXT("SURFACE water film (6 mm/h, 8 m to drain): 1%% slope %.2f mm, 3%% %.2f mm; open-graded %.2f, dense %.2f"),
		FilmFlat, FilmCrowned, FilmOpen, FilmDense));
	TestTrue(TEXT("film: deeper on a flatter road"), FilmFlat > FilmCrowned);
	TestTrue(TEXT("film: shallower over coarse texture"), FilmOpen < FilmDense);
	TestTrue(TEXT("aquaplaning wetness: less on open-graded"),
		OsdsSurfaces::AquaplaneWetness(EOsdsSurfaceType::OpenGraded, 1.0, 0.02) < OsdsSurfaces::AquaplaneWetness(EOsdsSurfaceType::AgedAsphalt, 1.0, 0.02));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSurfaceKindsTest, "OSDS.Vehicle.Surface.Kinds", SurfaceTestFlags)
bool FOsdsSurfaceKindsTest::RunTest(const FString& Parameters)
{
	// Concrete against asphalt: about the same dry, the concrete track a little smoother (less grip) than track asphalt.
	const double Asphalt = GripOf(EOsdsSurfaceType::TrackAsphalt, 100.0, 0.0).Peak, Concrete = GripOf(EOsdsSurfaceType::TrackConcrete, 100.0, 0.0).Peak;
	AddInfo(FString::Printf(TEXT("SURFACE dry peak: track asphalt %.3f, track concrete %.3f, road %.3f, gravel trap %.3f, grass %.3f"),
		Asphalt, Concrete, GripOf(EOsdsSurfaceType::DenseAsphalt, 100.0, 0.0).Peak, GripOf(EOsdsSurfaceType::GravelTrap, 100.0, 0.0).Peak,
		GripOf(EOsdsSurfaceType::Grass, 100.0, 0.0).Peak));
	TestTrue(TEXT("concrete track grips less than track asphalt"), Concrete < Asphalt);
	TestTrue(TEXT("concrete slides away sooner"), GripOf(EOsdsSurfaceType::TrackConcrete, 100.0, 0.0).SlideRatio < GripOf(EOsdsSurfaceType::TrackAsphalt, 100.0, 0.0).SlideRatio);
	TestTrue(TEXT("grass and gravel grip far less than road"), GripOf(EOsdsSurfaceType::Grass, 50.0, 0.0).Peak < 0.75 && GripOf(EOsdsSurfaceType::GravelTrap, 50.0, 0.0).Peak < 0.75);
	TestTrue(TEXT("loose gravel holds on when sliding (ploughing)"), GripOf(EOsdsSurfaceType::Gravel, 50.0, 0.0).SlideRatio > 1.0);
	// Paint lines: a little less dry, much less wet (estimate from the spec's BPN figures).
	const double DryRoad = GripOf(EOsdsSurfaceType::DenseAsphalt, 50.0, 0.0).Peak, DryPaint = GripOf(EOsdsSurfaceType::DenseAsphalt, 50.0, 0.0, EOsdsSurfaceType::Paint, 1.0).Peak;
	const double WetRoad = GripOf(EOsdsSurfaceType::DenseAsphalt, 50.0, 1.0).Peak, WetPaint = GripOf(EOsdsSurfaceType::DenseAsphalt, 50.0, 1.0, EOsdsSurfaceType::Paint, 1.0).Peak;
	AddInfo(FString::Printf(TEXT("SURFACE paint: dry %.3f vs road %.3f, wet %.3f vs road %.3f"), DryPaint, DryRoad, WetPaint, WetRoad));
	TestTrue(TEXT("paint: less grip dry"), DryPaint < DryRoad);
	TestTrue(TEXT("paint: the wet loss is bigger than the dry"), WetPaint / WetRoad < DryPaint / DryRoad);
	TestTrue(TEXT("half a tyre on a line: between"), FMath::IsNearlyEqual(GripOf(EOsdsSurfaceType::DenseAsphalt, 50.0, 1.0, EOsdsSurfaceType::Paint, 0.5).Peak, 0.5 * (WetRoad + WetPaint), 1e-6));
	TestTrue(TEXT("crack sealant: slick when wet"), GripOf(EOsdsSurfaceType::DenseAsphalt, 50.0, 1.0, EOsdsSurfaceType::CrackSeal, 1.0).Peak < WetPaint);
	TestTrue(TEXT("a steel plate: slick when wet"), GripOf(EOsdsSurfaceType::SteelPlate, 50.0, 1.0).Peak < 0.5);
	// Hot binder: asphalt at 55 C grips a few % less; concrete half as much.
	FOsdsSurfaceInput Hot;
	Hot.Type = EOsdsSurfaceType::DenseAsphalt;
	Hot.RoadC = 55.0;
	const double HotAsphalt = OsdsSurfaces::Evaluate(Hot).Peak;
	Hot.Type = EOsdsSurfaceType::ConcreteTined;
	const double HotConcrete = OsdsSurfaces::Evaluate(Hot).Peak;
	TestTrue(TEXT("hot asphalt grips a little less"), HotAsphalt < 0.98 && HotAsphalt > 0.9);
	TestTrue(TEXT("hot concrete loses less"), HotConcrete > HotAsphalt);
	// A race track's age: fresh is quicker than old (estimate: Autosport, a new surface about a second a lap).
	FOsdsSurfaceInput Age;
	Age.Type = EOsdsSurfaceType::TrackAsphalt;
	Age.TrackAgeYears = 0.5;
	const double Fresh = OsdsSurfaces::Evaluate(Age).Peak;
	Age.TrackAgeYears = 20.0;
	const double Old = OsdsSurfaces::Evaluate(Age).Peak;
	TestTrue(TEXT("a fresh track grips more than a 20-year-old one"), Fresh > Old + 0.05);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSurfaceRubberTest, "OSDS.Vehicle.Surface.Rubber", SurfaceTestFlags)
bool FOsdsSurfaceRubberTest::RunTest(const FString& Parameters)
{
	auto TrackGrip = [](double Rubber, double Marbles, double Wet)
	{
		FOsdsSurfaceInput In;
		In.Type = EOsdsSurfaceType::TrackAsphalt;
		In.SpeedMps = 30.0;
		In.WetShare = Wet;
		In.Rubber = Rubber;
		In.Marbles = Marbles;
		return OsdsSurfaces::Evaluate(In).Peak;
	};
	const double Line = TrackGrip(1.0, 0.0, 0.0), Off = TrackGrip(0.0, 0.0, 0.0), Marbles = TrackGrip(0.0, 1.0, 0.0);
	AddInfo(FString::Printf(TEXT("SURFACE dry: racing line %.3f, off line %.3f, marbles %.3f; wet: line %.3f, off %.3f"), Line, Off, Marbles,
		TrackGrip(1.0, 0.0, 1.0), TrackGrip(0.0, 0.0, 1.0)));
	TestTrue(TEXT("the racing line grips more than off it"), Line > Off);
	TestTrue(TEXT("marbles grip far less"), Marbles < 0.8 * Off);
	TestTrue(TEXT("wet: the rubbered line is slicker than off it"), TrackGrip(1.0, 0.0, 1.0) < TrackGrip(0.0, 0.0, 1.0));

	// The session: green at the start, rubbers in over the laps, faster on concrete; rain washes it back.
	const double Green = OsdsSurfaces::Model().RubberGreen;
	double Asphalt = Green, Concrete = Green;
	for (int32 I = 0; I < 100; ++I)
	{
		Asphalt = OsdsTrackGrip::StepLevel(Asphalt, 1.0, 0.0, 30.0, false, false);
		Concrete = OsdsTrackGrip::StepLevel(Concrete, 1.0, 0.0, 30.0, true, false);
	}
	AddInfo(FString::Printf(TEXT("SURFACE rubber after 100 car-laps: asphalt %.2f, concrete %.2f (green %.2f)"), Asphalt, Concrete, Green));
	TestTrue(TEXT("rubbers in over the laps"), Asphalt > Green + 0.2 && Asphalt < 1.0);
	TestTrue(TEXT("concrete rubbers in faster"), Concrete > Asphalt);
	const double Caution = OsdsTrackGrip::StepLevel(Concrete, 10.0, 0.0, 60.0, true, true);
	TestTrue(TEXT("a caution on concrete picks rubber up"), Caution < Concrete);
	double Rain = 1.0;
	for (int32 I = 0; I < 60; ++I) Rain = OsdsTrackGrip::StepLevel(Rain, 0.0, 1.0, 60.0, false, false);
	TestTrue(TEXT("an hour of rain washes it back near green"), Rain < Green + 0.05);

	// Martinsville's map: the line rubbers, beside the line less; the drawn colours agree with what the tyres feel.
	const FOsdsTrack* Track = OsdsTracks::Find(TEXT("martinsville"));
	if (!TestNotNull(TEXT("martinsville is in the data"), Track)) return true;
	TestTrue(TEXT("martinsville is mixed with concrete turns"), Track->Surface == TEXT("mixed") && Track->bConcreteTurns);
	TestTrue(TEXT("martinsville: a turn is concrete"), Track->IsConcreteAt(Track->StartLon, Track->StartLat, 1.0 / 60.0));
	TestFalse(TEXT("martinsville: a straight is asphalt"), Track->IsConcreteAt(Track->StartLon, Track->StartLat, 0.0));
	const TSharedPtr<const FOsdsTrackRubberMap, ESPMode::ThreadSafe> Map = OsdsTrackGrip::MapFor(*Track);
	if (!TestTrue(TEXT("martinsville's rubber map builds"), Map.IsValid())) return true;
	double MaxOn = 0.0, MaxOff = 0.0, MaxMarbles = 0.0;
	for (int32 I = 0; I < Map->Line.Line.Num(); ++I)
	{
		const FVector2d P = Map->Line.Line[I], Left = Map->Line.Left[I];
		auto Sample = [&Map](const FVector2d& Local, double& R, double& M)
		{
			const double Lon = Map->Lon0 + Local.X / Map->MetresPerDegLon, Lat = Map->Lat0 + Local.Y / Map->MetresPerDegLat;
			return Map->Sample(Lon, Lat, R, M);
		};
		double R = 0.0, M = 0.0;
		if (Sample(P, R, M)) MaxOn = FMath::Max(MaxOn, R);
		for (const double Side : { -3.5, 3.5 })
		{
			if (Sample(P + Left * Side, R, M)) { MaxOff = FMath::Max(MaxOff, R); MaxMarbles = FMath::Max(MaxMarbles, M); }
		}
	}
	AddInfo(FString::Printf(TEXT("SURFACE martinsville map: %d points, rubber on line %.2f, 3.5 m off %.2f, marbles %.2f"),
		Map->Line.Line.Num(), MaxOn, MaxOff, MaxMarbles));
	TestTrue(TEXT("map: rubber on the line"), MaxOn > 0.8);
	TestTrue(TEXT("map: less 3.5 m off the line"), MaxOff < 0.5 * MaxOn);
	TestTrue(TEXT("map: marbles off the line at the exits"), MaxMarbles > 0.2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSurfaceRoadHeatTest, "OSDS.Vehicle.Surface.RoadHeat", SurfaceTestFlags)
bool FOsdsSurfaceRoadHeatTest::RunTest(const FString& Parameters)
{
	// A clear summer noon at 30 C air: dark asphalt reaches about 50-60 C (FHWA LTPP surface temperatures, estimate);
	// light concrete stays cooler; at night or wet it is about the air.
	const double Asphalt = OsdsSurfaces::RoadTemperatureC(30.0, 75.0, 0.0, OsdsSurfaces::Row(EOsdsSurfaceType::DenseAsphalt).Albedo, 0.0);
	const double Concrete = OsdsSurfaces::RoadTemperatureC(30.0, 75.0, 0.0, OsdsSurfaces::Row(EOsdsSurfaceType::ConcreteTined).Albedo, 0.0);
	const double Cloudy = OsdsSurfaces::RoadTemperatureC(30.0, 75.0, 1.0, OsdsSurfaces::Row(EOsdsSurfaceType::DenseAsphalt).Albedo, 0.0);
	const double Night = OsdsSurfaces::RoadTemperatureC(20.0, -10.0, 0.0, 0.1, 0.0);
	const double Wet = OsdsSurfaces::RoadTemperatureC(30.0, 75.0, 0.0, 0.1, 1.0);
	AddInfo(FString::Printf(TEXT("SURFACE road heat at 30 C noon: asphalt %.1f, concrete %.1f, overcast %.1f, wet %.1f; night at 20 C %.1f"),
		Asphalt, Concrete, Cloudy, Wet, Night));
	TestTrue(TEXT("sunny asphalt 50-60 C"), Asphalt > 50.0 && Asphalt < 60.0);
	TestTrue(TEXT("concrete cooler"), Concrete < Asphalt - 4.0);
	TestTrue(TEXT("cloud cools it"), Cloudy < Asphalt - 10.0);
	TestTrue(TEXT("wet cools it"), Wet < Asphalt - 10.0);
	TestTrue(TEXT("night: the air"), FMath::IsNearlyEqual(Night, 20.0, 1e-9));

	// The tyre on a hot road warms more than on a road at the air's temperature.
	FOsdsCarDefinition Car;
	Car.TireSectionWidthM = 0.225;
	Car.TireAspectRatio = 0.45;
	Car.RimDiameterIn = 17.0;
	FOsdsWheelHeat Cool = OsdsTyreHeat::AtAir(30.0), Warm = Cool;
	OsdsTyreHeat::FInput In;
	In.AirC = 30.0; In.SpeedMps = 25.0; In.LoadN = 3500.0; In.bContact = true;
	OsdsTyreHeat::FInput HotIn = In;
	HotIn.RoadC = Asphalt;
	for (double T = 0.0; T < 600.0; T += 0.05)
	{
		OsdsTyreHeat::Step(Cool, Car, In, 0.05);
		OsdsTyreHeat::Step(Warm, Car, HotIn, 0.05);
	}
	AddInfo(FString::Printf(TEXT("SURFACE tyre after 10 min at 25 m/s: tread %.1f C on a road at the air, %.1f C on %.0f C asphalt"), Cool.SurfaceC, Warm.SurfaceC, Asphalt));
	TestTrue(TEXT("the sun on the road warms the tyre"), Warm.SurfaceC > Cool.SurfaceC + 3.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSurfaceMapDataTest, "OSDS.Vehicle.Surface.MapData", SurfaceTestFlags)
bool FOsdsSurfaceMapDataTest::RunTest(const FString& Parameters)
{
	// OpenStreetMap surface=* and smoothness=* (wiki Key:surface, Key:smoothness).
	TestEqual(TEXT("asphalt"), OsdsSurfaces::FromOsm(TEXT("asphalt"), TEXT(""), TEXT("residential"), false), EOsdsSurfaceType::DenseAsphalt);
	TestEqual(TEXT("asphalt, smoothness bad"), OsdsSurfaces::FromOsm(TEXT("asphalt"), TEXT("bad"), TEXT("residential"), false), EOsdsSurfaceType::AgedAsphalt);
	TestEqual(TEXT("concrete"), OsdsSurfaces::FromOsm(TEXT("concrete"), TEXT(""), TEXT("motorway"), false), EOsdsSurfaceType::ConcreteTined);
	TestEqual(TEXT("concrete:plates"), OsdsSurfaces::FromOsm(TEXT("concrete:plates"), TEXT(""), TEXT("primary"), false), EOsdsSurfaceType::ConcreteTined);
	TestEqual(TEXT("chipseal"), OsdsSurfaces::FromOsm(TEXT("chipseal"), TEXT(""), TEXT("tertiary"), false), EOsdsSurfaceType::ChipSeal);
	TestEqual(TEXT("bricks"), OsdsSurfaces::FromOsm(TEXT("bricks"), TEXT(""), TEXT("residential"), false), EOsdsSurfaceType::Sett);
	TestEqual(TEXT("gravel"), OsdsSurfaces::FromOsm(TEXT("gravel"), TEXT(""), TEXT("unclassified"), true), EOsdsSurfaceType::Gravel);
	TestEqual(TEXT("dirt"), OsdsSurfaces::FromOsm(TEXT("dirt"), TEXT(""), TEXT("track"), true), EOsdsSurfaceType::Dirt);
	TestEqual(TEXT("untagged track"), OsdsSurfaces::FromOsm(TEXT(""), TEXT(""), TEXT("track"), false), EOsdsSurfaceType::Gravel);
	TestEqual(TEXT("untagged street"), OsdsSurfaces::FromOsm(TEXT(""), TEXT(""), TEXT("residential"), false), EOsdsSurfaceType::DenseAsphalt);

	// Sealed cracks under part of the tread: a share between 0 and 1, none on a new road.
	double Sum = 0.0;
	int32 Hits = 0;
	for (int32 I = 0; I < 2000; ++I)
	{
		const double Share = OsdsSurfaceStrips::CrackShare(FVector2d(I * 0.37, I * 0.11), 0.04, 1.0);
		TestTrue(TEXT("crack share in 0..1"), Share >= 0.0 && Share <= 1.0);
		Sum += Share;
		Hits += Share > 0.0 ? 1 : 0;
	}
	AddInfo(FString::Printf(TEXT("SURFACE sealed cracks: %d of 2000 tread points touch one, mean share %.4f"), Hits, Sum / 2000.0));
	TestTrue(TEXT("cracks are found, but on a small part of the road"), Hits > 0 && Sum / 2000.0 < 0.2);
	TestEqual(TEXT("no cracks on a new road"), OsdsSurfaceStrips::CrackShare(FVector2d(3.0, 4.0), 0.04, 0.0), 0.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSurfaceGravelTrapTest, "OSDS.Vehicle.Surface.GravelTrap", SurfaceTestFlags)
bool FOsdsSurfaceGravelTrapTest::RunTest(const FString& Parameters)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("nb1999"), Car)) return true;
	// Coasting in neutral from 100 km/h: on asphalt only the air and rolling slow the car; a gravel trap ploughs about
	// 0.3 g more (Ambroz et al. 2020; gravel beds 0.3-0.5 g). Grass rolls some five times harder (Wong, table 1.2).
	double AsphaltG = 0.0, TopGearG = 0.0, TrapG = 0.0, GrassG = 0.0, TrapSlowG = 0.0;
	const double AsphaltM = Coast(Car, EOsdsSurfaceType::DenseAsphalt, 100.0 / 3.6, AsphaltG, 5.0);
	Coast(Car, EOsdsSurfaceType::DenseAsphalt, 100.0 / 3.6, TopGearG, 2.0, true);
	const double TrapM = Coast(Car, EOsdsSurfaceType::GravelTrap, 100.0 / 3.6, TrapG);
	Coast(Car, EOsdsSurfaceType::Grass, 100.0 / 3.6, GrassG, 2.0);
	Coast(Car, EOsdsSurfaceType::GravelTrap, 40.0 / 3.6, TrapSlowG, 2.0);
	AddInfo(FString::Printf(TEXT("SURFACE coast from 100 km/h: first second %.3f g on asphalt in neutral, %.3f g in top gear, %.3f g on grass, %.3f g in a gravel trap (stops in %.0f m); from 40 km/h in gravel %.3f g"),
		AsphaltG, TopGearG, GrassG, TrapG, TrapM, TrapSlowG));
	// Air 0.5 x 1.225 x 0.65 m2 x v^2 = 307 N and rolling 0.012 m g = 123 N on 1043 kg (and its wheels' inertia): 0.040 g.
	TestTrue(FString::Printf(TEXT("neutral on asphalt: 0.035-0.050 g (%.3f)"), AsphaltG), AsphaltG > 0.035 && AsphaltG < 0.050);
	// Top gear adds the closed engine's drag, 28 N m of friction and 11 N m or so of pumping at 3200 rpm: 0.08-0.09 g by the same sum.
	TestTrue(FString::Printf(TEXT("foot off in top gear: 0.06-0.10 g (%.3f)"), TopGearG), TopGearG > 0.06 && TopGearG < 0.10);
	TestTrue(TEXT("gravel trap: about 0.3 g more than asphalt"), TrapG - AsphaltG > 0.25 && TrapG - AsphaltG < 0.40);
	TestTrue(TEXT("gravel trap: stops from 100 km/h in 90-160 m"), TrapM > 90.0 && TrapM < 160.0);
	// Wong table 1.2: a rolling coefficient of 0.08 on medium-hard soil against 0.015 on concrete, 0.065 g more; scaled to this
	// car's 0.012 tyres 0.052 g more. The band spans both, less the 5 % the turning wheels' inertia takes.
	TestTrue(FString::Printf(TEXT("grass rolls 0.045-0.070 g harder than asphalt (%.3f)"), GrassG - AsphaltG), GrassG - AsphaltG > 0.045 && GrassG - AsphaltG < 0.070);
	TestTrue(TEXT("gravel trap: the drag holds at low speed"), TrapSlowG > 0.25);
	(void)AsphaltM;
	return true;
}

#endif
