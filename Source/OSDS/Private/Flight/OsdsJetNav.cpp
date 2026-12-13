// Copyright OSDS contributors. All Rights Reserved.

#include "Flight/OsdsJetNav.h"

#include "Flight/OsdsSportJetPawn.h"

namespace OsdsJetNav
{
	double Wrap360(double Deg)
	{
		const double W = FMath::Fmod(Deg, 360.0);
		return W < 0.0 ? W + 360.0 : W;
	}

	double Wrap180(double Deg)
	{
		const double W = Wrap360(Deg);
		return W > 180.0 ? W - 360.0 : W;
	}

	double CompassDeg(const FVector& WorldDirection)
	{
		// Yaw 0 is +X (east) and yaw 90 is +Y (south); north is 0 on a compass.
		return Wrap360(FMath::RadiansToDegrees(FMath::Atan2(WorldDirection.Y, WorldDirection.X)) + 90.0);
	}

	double BearingDeg(const FVector& FromCm, const FVector& ToCm)
	{
		return CompassDeg(ToCm - FromCm);
	}

	double GroundDistanceM(const FVector& FromCm, const FVector& ToCm)
	{
		return FVector::Dist2D(FromCm, ToCm) * 0.01;
	}

	FApproach Approach(const FVector& TouchdownCm, double RunwayHeadingDeg, const FVector& JetCm, double GlideDeg)
	{
		FApproach Out;
		Out.DistanceM = GroundDistanceM(TouchdownCm, JetCm);
		// The bearing from the touchdown point back to the jet, against the reciprocal of the runway.
		const double FromRunway = BearingDeg(TouchdownCm, JetCm);
		const double Reciprocal = Wrap360(RunwayHeadingDeg + 180.0);
		const double Off = Wrap180(FromRunway - Reciprocal);
		Out.bOnApproachSide = FMath::Abs(Off) < 90.0;
		// Seen from the touchdown point with the runway behind, the jet's left is the bearing's right.
		Out.CourseErrorDeg = -Off;
		const double HeightM = (JetCm.Z - TouchdownCm.Z) * 0.01;
		Out.GlideErrorDeg = FMath::RadiansToDegrees(FMath::Atan2(HeightM, FMath::Max(Out.DistanceM, 1.0))) - GlideDeg;
		return Out;
	}

	FAtmosphere StandardAtmosphere(double AltitudeM)
	{
		constexpr double R = 287.053, Gamma = 1.4, G0 = 9.80665;
		const double H = FMath::Clamp(AltitudeM, -500.0, 20000.0);
		FAtmosphere Out;
		if (H <= 11000.0)
		{
			Out.TempK = 288.15 - 0.0065 * H;
			Out.PressurePa = 101325.0 * FMath::Pow(Out.TempK / 288.15, G0 / (0.0065 * R));
		}
		else
		{
			Out.TempK = 216.65;
			Out.PressurePa = 22632.06 * FMath::Exp(-G0 * (H - 11000.0) / (R * 216.65));
		}
		Out.DensityKgM3 = Out.PressurePa / (R * Out.TempK);
		Out.SpeedOfSoundMps = FMath::Sqrt(Gamma * R * Out.TempK);
		return Out;
	}

	double IndicatedFromTrue(double TrueMps, double DensityKgM3)
	{
		return TrueMps * FMath::Sqrt(FMath::Max(DensityKgM3, 0.0) / 1.225);
	}
}

FOsdsJetRoute FOsdsJetRoute::SalinaCircuit()
{
	// Runway 17/35 at Salina is 1,288 ft above sea level. The loop is flown at 4,500 ft and
	// the final fix is 6 nm north of the touchdown point at 3,200 ft: 1,900 ft above it is
	// close to a 3-degree path (6 nm x 318 ft/nm).
	FOsdsJetRoute Route;
	Route.Name = TEXT("Salina circuit");
	Route.Points = {
		{ TEXT("SOUTH"), -97.6457, 38.6880, 4500.0 },
		{ TEXT("WEST"), -97.8800, 38.7400, 4500.0 },
		{ TEXT("NORTH"), -97.8200, 38.9300, 4500.0 },
		{ TEXT("FINAL"), AOsdsSportJetPawn::StartLongitude, AOsdsSportJetPawn::StartLatitude + 0.1000, 3200.0 },
		{ TEXT("RWY 17"), AOsdsSportJetPawn::StartLongitude, AOsdsSportJetPawn::StartLatitude, 1288.0, true },
	};
	return Route;
}

TConstArrayView<FOsdsJetWaypoint> FOsdsJetRoute::Places()
{
	// Positions from OpenStreetMap (Nominatim, 2026-12-06). A fly-over height of about 2,000 ft above the ground.
	static const FOsdsJetWaypoint List[] = {
		{ TEXT("SALINA"), -97.6114, 38.8403, 3500.0 },
		{ TEXT("CORONADO HEIGHTS"), -97.7032, 38.6121, 3500.0 },
		{ TEXT("LINDSBORG"), -97.6745, 38.5736, 3500.0 },
		{ TEXT("KANOPOLIS DAM"), -97.9678, 38.6201, 3500.0 },
		{ TEXT("MUSHROOM ROCK"), -98.0306, 38.7260, 3500.0 },
		{ TEXT("WILSON DAM"), -98.4947, 38.9662, 3800.0 },
		{ TEXT("ABILENE"), -97.2108, 38.9115, 3200.0 },
	};
	return List;
}

FOsdsJetRoute FOsdsJetRoute::ToPlace(int32 PlaceIndex)
{
	const TConstArrayView<FOsdsJetWaypoint> List = Places();
	if (!List.IsValidIndex(PlaceIndex)) return SalinaCircuit();
	FOsdsJetRoute Circuit = SalinaCircuit();
	FOsdsJetRoute Route;
	Route.Name = List[PlaceIndex].Name;
	Route.Points = { List[PlaceIndex], Circuit.Points[Circuit.Points.Num() - 2], Circuit.Points.Last() };
	return Route;
}

bool FOsdsJetRoute::Update(double DistanceToActiveM)
{
	if (DistanceToActiveM < CaptureM && Active + 1 < Points.Num())
	{
		++Active;
		return true;
	}
	return false;
}
