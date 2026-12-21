// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

struct FOsdsCarDefinition;

/**
 * One wheel's heat, four lumped temperatures (deg C): the tread's surface skin, the tread and
 * carcass bulk (the core), the inflation air, and the brake disc.
 *
 * The tyre heats from the power its forces spend sliding in the contact patch (split between
 * the tyre and the road) and from rolling hysteresis (the rolling resistance's power, all in
 * the carcass), and cools to the air (faster with speed) and to the road. The air inside
 * follows the carcass; its pressure follows the gas law from the fill (cold) pressure. The
 * disc heats from the brake's power and cools to the air by convection and radiation.
 *
 * The grip is 1 at the tyre's best temperature, so a car measured on warm tyres (every
 * magazine and skidpad number) keeps its measured grip there; cold or overheated tyres grip
 * less. A hot disc fades the brake.
 */
struct OSDS_API FOsdsWheelHeat
{
	double SurfaceC = 20.0;
	double CoreC = 20.0;
	double GasC = 20.0;
	double BrakeC = 20.0;
	/** Tread used, 0 new to 1 worn to the cords (and on past 1 into the carcass). */
	double TreadWear = 0.0;
};

namespace OsdsTyreHeat
{
	/** What one wheel did over a step. */
	struct FInput
	{
		double AirC = 20.0;
		/** The road's surface temperature (C); below -500: the air's. */
		double RoadC = -1000.0;
		/** Speed of the wheel centre over the road (m/s). */
		double SpeedMps = 0.0;
		/** Tyre force times the contact patch's sliding speed, both directions (W). */
		double SlidePowerW = 0.0;
		/** Normal load (N); with the speed and the rolling resistance coefficient, the hysteresis power. */
		double LoadN = 0.0;
		/** Brake torque times wheel spin (W). */
		double BrakePowerW = 0.0;
		/** The set (cold) pressure over the placard's: a soft tyre flexes more and its rolling
		 *  hysteresis warms the carcass more (PressureRollExponent). */
		double PressureRatio = 1.0;
		/** Water on the road, 0 dry to 1 soaked: the film and the spray cool the tread. */
		double Wetness = 0.0;
		bool bContact = false;
		bool bFront = true;
	};

	/** Rolling resistance against the fill pressure, RR ~ p^a, the form of SAE J2452's fit
	 *  (P^a Z^b (a + bV + cV^2)); a = -0.4 is a typical passenger-tyre value (estimate: the fitted
	 *  coefficients are in the paid standard; -0.3 to -0.5 in published fits). */
	constexpr double PressureRollExponent = -0.4;

	/** Fill temperature: the placard's "cold" pressure is set at about room temperature (estimate). */
	constexpr double FillC = 20.0;

	/** Step one wheel's four temperatures by Dt seconds (explicit, stable for Dt under about 0.5 s). */
	OSDS_API void Step(FOsdsWheelHeat& Heat, const FOsdsCarDefinition& Car, const FInput& In, double DtS);

	/** The tread's grip at its temperature, 1 at the car's best tyre temperature. */
	OSDS_API double GripScale(const FOsdsCarDefinition& Car, const FOsdsWheelHeat& Heat);

	/** The grip left at this much wear: 1 new, 1 - TyreWornGripLoss worn out, then falling fast on the cords. */
	OSDS_API double WearGripScale(const FOsdsCarDefinition& Car, double TreadWear);
	/** Gauge pressure (psi) of a tyre filled to ColdPsi at FillC, with its air at GasC. */
	OSDS_API double HotPressurePsi(double ColdPsi, double GasC);

	/** The brake's torque share left at this disc temperature (1 cool, down to the fade floor). */
	OSDS_API double BrakeFadeScale(const FOsdsCarDefinition& Car, double DiscC);

	/** Warm: tyres at their best temperature, discs at a working 150 C (what a measured car drove on). */
	OSDS_API FOsdsWheelHeat Warm(const FOsdsCarDefinition& Car);
	/** Parked: everything at the air temperature. */
	OSDS_API FOsdsWheelHeat AtAir(double AirC);
	/** A parked car: everything at the air's temperature, the tyres at their blankets' if the car has them. */
	OSDS_API FOsdsWheelHeat Parked(const FOsdsCarDefinition& Car, double AirC);
}
