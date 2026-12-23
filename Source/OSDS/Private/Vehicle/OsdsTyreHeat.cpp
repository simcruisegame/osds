// Copyright OSDS contributors. All Rights Reserved.

#include "Vehicle/OsdsTyreHeat.h"

#include "Vehicle/CarDefinition.h"
#include "Vehicle/OsdsVehicleDynamics.h"

namespace
{
	// Rubber: density 1150 kg/m3 and specific heat 1900 J/(kg K), conductivity 0.25 W/(m K)
	// (typical filled tread compounds, Engineering Toolbox tables; estimate for any one tyre).
	constexpr double RubberDensity = 1150.0;
	constexpr double RubberHeatJPerKgK = 1900.0;
	constexpr double RubberConductivity = 0.25;
	/** The surface skin that sets friction: the outer 2 mm of tread (estimate). */
	constexpr double SkinM = 0.002;
	/** From the skin to the middle of the tread and belts (estimate). */
	constexpr double SkinToCoreM = 0.005;
	/** Tread, belts and sidewalls per square metre of tread band: a 10 kg 225/45R17 has about 0.41 m2 (estimate). */
	constexpr double TyreKgPerTreadM2 = 24.0;
	/** Sidewall area cooled by the air, against the tread band's (estimate). */
	constexpr double SidewallOverTread = 0.8;
	/** Air: R 287.05 J/(kg K), cv 718 J/(kg K); the cavity holds about 0.07 m3 per m2 of tread band (estimate). */
	constexpr double CavityM3PerTreadM2 = 0.07;
	constexpr double AirCvJPerKgK = 718.0;
	/** Inner liner to the air inside, W/(m2 K) (estimate: slow forced convection of the trapped air). */
	constexpr double LinerH = 20.0;
	/** Most of the sliding power is lost in the rubber's hysteresis, the rest warms the road (80/20, estimate);
	 *  of the tyre's share, 60 % warms the skin. With the road contact below, a road tyre lapping a track
	 *  (10 kW per tyre in the corners, 2 kW on the straights) reaches a 70-75 C carcass in about 10 min, the
	 *  60-90 C a pyrometer reads on street tyres after a track session (estimate; the calibration case is in
	 *  OSDS.Vehicle.TyreHeat.Drive). */
	constexpr double SlideIntoTyre = 0.8;
	constexpr double SlideIntoSkin = 0.6;
	/** The skin against the road, rolling (W/K per m2 of band; estimate: the patch's share of each turn). */
	constexpr double RoadContactWPerKM2 = 60.0;
	/** A soaked road: the water film between the tread and the road, and the spray over the band, take
	 *  heat as well as the road (4x the road contact, 1.5x the air at full wetness; estimate: wet-race
	 *  tyres run some 30-40 K cooler than dry ones on the same lap). */
	constexpr double WetRoadContactGain = 3.0;
	constexpr double WetAirGain = 0.5;
	/** Disc area to the air, m2 per kg of disc: a vented cast iron one (estimate). A carbon disc is a quarter of the weight
	 *  for its size, so its car file gives the area itself. */
	constexpr double DiscM2PerKg = 0.04;
	/** Oxidised cast iron emissivity (estimate, 0.5-0.6 in handbooks); Stefan-Boltzmann constant. */
	constexpr double DiscEmissivity = 0.55;
	// Disc to wheel rim to the tyre's air: the hub, the bell and the rim conduct and radiate the
	// brake's heat into the wheel (race teams use the brake ducts to steer it into the tyres).
	// 3 W/K (estimate: a few kW from a 1000 C carbon disc, a few hundred W from a 300 C road disc).
	constexpr double DiscToRimWPerK = 3.0;
	constexpr double Sigma = 5.670374e-8;
	constexpr double ZeroC = 273.15;
	constexpr double AtmospherePsi = 14.696;

	/** Forced convection to the air, W/(m2 K): still air about 10, about 100 at 30 m/s (estimate, flat-plate scale). */
	double AirH(double SpeedMps, double Scale)
	{
		return 10.0 + Scale * FMath::Pow(FMath::Max(SpeedMps, 0.0), 0.8);
	}
}

namespace OsdsTyreHeat
{
	void Step(FOsdsWheelHeat& Heat, const FOsdsCarDefinition& Car, const FInput& In, double DtS)
	{
		if (!(DtS > 0.0)) return;
		// Wear: the tread's volume loss in proportion to the friction energy (Schallamach and Turner,
		// "The wear of slipping wheels", Wear 3 (1960); Grosch's abradability), all of the slide power.
		Heat.TreadWear += FMath::Max(In.SlidePowerW, 0.0) * DtS / (FMath::Max(Car.TyreTreadEnergyMJ, 0.1) * 1.0e6);
		const double R = FMath::Max(Car.TireFreeRadiusM(), 0.2);
		const double W = FMath::Max(OsdsDynamics::TyreWidthM(Car, In.bFront ? 0 : 1), 0.12);
		const double Band = UE_DOUBLE_TWO_PI * R * W;
		const double SkinHeat = Band * SkinM * RubberDensity * RubberHeatJPerKgK;
		const double CoreHeat = FMath::Max(Band * TyreKgPerTreadM2 * RubberHeatJPerKgK - SkinHeat, SkinHeat);
		const double GasPa = (HotPressurePsi(32.0, FillC) + AtmospherePsi) * 6894.76;
		const double GasHeat = GasPa * Band * CavityM3PerTreadM2 / (287.05 * (FillC + ZeroC)) * AirCvJPerKgK;

		const double SkinToCore = RubberConductivity * Band / SkinToCoreM;
		const double Wet = FMath::Clamp(In.Wetness, 0.0, 1.0);
		const double SkinToAir = AirH(In.SpeedMps, 7.0) * Band * (1.0 + WetAirGain * Wet);
		const double SkinToRoad = In.bContact ? RoadContactWPerKM2 * Band * FMath::Clamp(In.SpeedMps / 5.0, 0.2, 1.0) * (1.0 + WetRoadContactGain * Wet) : 0.0;
		const double CoreToAir = AirH(In.SpeedMps, 7.0) * Band * SidewallOverTread;
		const double CoreToGas = LinerH * Band * 1.4;

		const double Slide = FMath::Max(In.SlidePowerW, 0.0) * SlideIntoTyre;
		const double SoftRoll = FMath::Pow(FMath::Clamp(In.PressureRatio, 0.3, 3.0), PressureRollExponent);
		// The same number that slows the car (osds.Vehicle.RoadLoad). The certified part that grows with speed is left out:
		// how much of it is the tyres' and how much the bearings', pads' and gears' is not known.
		const double Roll = In.bContact ? OsdsDynamics::RollingCoefficient(Car) * FMath::Max(In.LoadN, 0.0) * FMath::Abs(In.SpeedMps) * SoftRoll : 0.0;
		// The road in the sun is warmer than the air (OsdsSurfaces::RoadTemperatureC), at night about the same.
		const double RoadC = In.RoadC > -500.0 ? In.RoadC : In.AirC;

		// The disc: brake power in; convection (a vented disc at speed, estimate) and radiation out.
		const double DiscKg = FMath::Max(In.bFront ? Car.FrontBrakeDiscKg : Car.RearBrakeDiscKg, 1.0);
		const double DiscHeat = DiscKg * FMath::Max(Car.BrakeDiscHeatJPerKgK, 100.0);
		// Radiation is left at the area by weight: the holes of a carbon disc glow at each other, not at the air.
		const double DiscArea = DiscKg * DiscM2PerKg;
		const double DiscAirM2 = In.bFront ? Car.FrontBrakeDiscAreaM2 : Car.RearBrakeDiscAreaM2;
		const double DiscToAir = AirH(In.SpeedMps, 3.5) * (DiscAirM2 > 0.0 ? DiscAirM2 : DiscArea);
		const double Ta = In.AirC + ZeroC;

		// Substeps keep the fastest node (the skin or the air inside, seconds) stable at any frame time.
		const double Fastest = FMath::Min(SkinHeat / FMath::Max(SkinToCore + SkinToAir + SkinToRoad, 1.0),
			GasHeat / FMath::Max(CoreToGas, 1.0));
		const int32 N = FMath::Clamp(FMath::CeilToInt(DtS / FMath::Max(0.2 * Fastest, 1.0e-3)), 1, 64);
		const double H = DtS / N;
		for (int32 i = 0; i < N; ++i)
		{
			const double QSkin = Slide * SlideIntoSkin - SkinToCore * (Heat.SurfaceC - Heat.CoreC)
				- SkinToAir * (Heat.SurfaceC - In.AirC) - SkinToRoad * (Heat.SurfaceC - RoadC);
			const double QCore = Slide * (1.0 - SlideIntoSkin) + Roll + SkinToCore * (Heat.SurfaceC - Heat.CoreC)
				- CoreToAir * (Heat.CoreC - In.AirC) - CoreToGas * (Heat.CoreC - Heat.GasC);
			// One way: a cool rim's loss to the air is already in the sidewall's convection (estimate).
			const double QRim = DiscToRimWPerK * FMath::Max(Heat.BrakeC - Heat.GasC, 0.0);
			const double QGas = CoreToGas * (Heat.CoreC - Heat.GasC) + QRim;
			const double Tk = Heat.BrakeC + ZeroC;
			const double QDisc = FMath::Max(In.BrakePowerW, 0.0) - DiscToAir * (Heat.BrakeC - In.AirC)
				- DiscEmissivity * Sigma * DiscArea * (Tk * Tk * Tk * Tk - Ta * Ta * Ta * Ta) - QRim;
			Heat.SurfaceC += QSkin * H / SkinHeat;
			Heat.CoreC += QCore * H / CoreHeat;
			Heat.GasC += QGas * H / GasHeat;
			Heat.BrakeC = FMath::Max(Heat.BrakeC + QDisc * H / DiscHeat, In.AirC - 1.0);
		}
	}

	double GripScale(const FOsdsCarDefinition& Car, const FOsdsWheelHeat& Heat)
	{
		// The skin sets the friction, the bulk under it its stiffness (70/30, estimate).
		const double T = 0.7 * Heat.SurfaceC + 0.3 * Heat.CoreC;
		// Full grip inside the working window; 10 % less a cold (or hot) window outside it
		// (estimate). arXiv 2305.18422 measures about 10 % peak grip between cold and hot tyres.
		const double Half = FMath::Max(Car.TyreWindowHalfC, 0.0);
		const double D = FMath::Sign(T - Car.TyreBestTempC) * FMath::Max(FMath::Abs(T - Car.TyreBestTempC) - Half, 0.0);
		const double Window = D < 0.0 ? Car.TyreColdWindowC : Car.TyreHotWindowC;
		const double X = D / FMath::Max(Window, 1.0);
		return FMath::Clamp(1.0 - 0.1 * X * X, 0.7, 1.0) * WearGripScale(Car, Heat.TreadWear);
	}

	double WearGripScale(const FOsdsCarDefinition& Car, double TreadWear)
	{
		// Linear over the tread (estimate), then on the cords half the grip per tread's worth more, to a 0.5 floor (estimate).
		const double Loss = FMath::Clamp(Car.TyreWornGripLoss, 0.0, 0.5);
		const double W = FMath::Max(TreadWear, 0.0);
		return FMath::Max(1.0 - Loss * FMath::Min(W, 1.0) - 0.5 * FMath::Max(W - 1.0, 0.0), 0.5);
	}

	double HotPressurePsi(double ColdPsi, double GasC)
	{
		// Gay-Lussac at a fixed volume: absolute pressure in proportion to absolute temperature.
		return (ColdPsi + AtmospherePsi) * (GasC + ZeroC) / (FillC + ZeroC) - AtmospherePsi;
	}

	double BrakeFadeScale(const FOsdsCarDefinition& Car, double DiscC)
	{
		const double Span = FMath::Max(Car.BrakeFadeEndC - Car.BrakeFadeStartC, 1.0);
		const double F = FMath::Clamp((DiscC - Car.BrakeFadeStartC) / Span, 0.0, 1.0);
		const double Hot = 1.0 - (1.0 - Car.BrakeFadeFloor) * F;
		// A cold carbon disc and pad: friction rises with temperature into the working range.
		if (Car.BrakeColdFullC > 20.0)
		{
			const double Warmth = FMath::Clamp((DiscC - 20.0) / (Car.BrakeColdFullC - 20.0), 0.0, 1.0);
			return Hot * FMath::Lerp(FMath::Clamp(Car.BrakeColdScale, 0.1, 1.0), 1.0, Warmth);
		}
		return Hot;
	}

	FOsdsWheelHeat Warm(const FOsdsCarDefinition& Car)
	{
		FOsdsWheelHeat H;
		H.SurfaceC = H.CoreC = Car.TyreBestTempC;
		H.GasC = Car.TyreBestTempC;
		// Carbon works hot: a measured car's discs were in their working range.
		H.BrakeC = FMath::Max(150.0, Car.BrakeColdFullC);
		return H;
	}

	FOsdsWheelHeat AtAir(double AirC)
	{
		FOsdsWheelHeat H;
		H.SurfaceC = H.CoreC = H.GasC = H.BrakeC = AirC;
		return H;
	}

	FOsdsWheelHeat Parked(const FOsdsCarDefinition& Car, double AirC)
	{
		FOsdsWheelHeat H = AtAir(AirC);
		if (Car.TyreBlanketC > AirC)
		{
			H.SurfaceC = H.CoreC = H.GasC = Car.TyreBlanketC;
		}
		return H;
	}
}
