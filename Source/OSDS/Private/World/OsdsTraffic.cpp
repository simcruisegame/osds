// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsTraffic.h"

#include "Algo/BinarySearch.h"
#include "Audio/OsdsEngineSoundComponent.h"
#include "AudioDevice.h"
#include "Camera/PlayerCameraManager.h"
#include "Presentation/OsdsPresentationProfile.h"
#include "Components/BoxComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Presentation/OsdsCarAssets.h"
#include "Presentation/OsdsCarTextures.h"
#include "Audio/OsdsAudioMix.h"
#include "Live/OsdsLiveWorldSubsystem.h"
#include "World/OsdsHitch.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsSignals.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldTile.h"

namespace
{
	TAutoConsoleVariable<int32> CVarTrafficCars(TEXT("osds.Traffic.Cars"), 20,
		TEXT("How many moving cars drive round the player's car (0: none)."));
	TAutoConsoleVariable<float> CVarTrafficShare(TEXT("osds.Traffic.Share"), 1.f,
		TEXT("The share of the usual traffic that drives round you: 0 off, 0.5 Reduced (the player's default), 1 Full."));
	TAutoConsoleVariable<int32> CVarTrafficMeasured(TEXT("osds.Traffic.Measured"), 1,
		TEXT("1: on a counted US road the number of cars follows its measured traffic for this hour and weekday; 0: always osds.Traffic.Cars."));
	TAutoConsoleVariable<int32> CVarTrafficSound(TEXT("osds.Traffic.Sound"), 1,
		TEXT("1: traffic cars within 40 m are heard (their engines, in place); 0: silent traffic."));
	TAutoConsoleVariable<int32> CVarTrafficGridlockRules(TEXT("osds.Traffic.GridlockRules"), 1,
		TEXT("1: crossing cars give way to the right and break a gridlock after 6 s; 0: the old rule (every car waits for any car across its path), for comparison."));
	TAutoConsoleVariable<int32> CVarFeatureTraffic(TEXT("sc.Feature.Traffic"), 1,
		TEXT("1 (default since 4.2): moving traffic in the world (read when the world starts). 0: no traffic and no Traffic setting."));
	constexpr double VoiceRangeM = 40.0;

	/** What is left of a lane change's sideways offset (cm), and the angle the car holds to its lane for it. */
	FVector LaneOffsetNow(const AOsdsTrafficCar& Car)
	{
		if (Car.LaneLengthM <= 0.0 || Car.LaneTravelM >= Car.LaneLengthM) return FVector::ZeroVector;
		return Car.LaneFromCm * (1.0 - FMath::SmoothStep(0.0, 1.0, Car.LaneTravelM / Car.LaneLengthM));
	}
	double LaneAngleDeg(const AOsdsTrafficCar& Car)
	{
		if (Car.LaneLengthM <= 0.0 || Car.LaneTravelM >= Car.LaneLengthM) return 0.0;
		const double U = Car.LaneTravelM / Car.LaneLengthM;
		const FVector2d Slope = FVector2d(Car.LaneFromCm.X, Car.LaneFromCm.Y) * (-6.0 * U * (1.0 - U) / (100.0 * Car.LaneLengthM));
		const double Yaw = FMath::DegreesToRadians(Car.GetActorRotation().Yaw);
		return FMath::RadiansToDegrees(FMath::Atan(FVector2d::DotProduct(Slope, FVector2d(-FMath::Sin(Yaw), FMath::Cos(Yaw)))));
	}

	/** The sharpest turn traffic takes (a sharper one is a U-turn). */
	constexpr double MaxTurnDeg = 150.0;
	constexpr double SpawnMinM = 60.0, SpawnMaxM = 260.0, RemoveM = 320.0;

	uint32 NextRandom(uint32& State)
	{
		State = State * 1664525u + 1013904223u;
		return State >> 8;
	}
	double Unit(uint32& State) { return static_cast<double>(NextRandom(State) & 0xFFFFFF) / 16777216.0; }

	double SignedAngleDeg(const FVector2d& A, const FVector2d& B)
	{
		return FMath::RadiansToDegrees(FMath::Atan2(A.X * B.Y - A.Y * B.X, FVector2d::DotProduct(A, B)));
	}
}

// ---------------------------------------------------------------------------- model

double OsdsTrafficModel::IdmAcceleration(double V, double V0, double GapM, double ClosingMps)
{
	// Urban car parameters (Treiber and Kesting, Traffic Flow Dynamics, table 11.2).
	constexpr double A = 1.4, B = 2.0, S0 = 2.0, T = 1.4;
	double Accel = A * (1.0 - FMath::Pow(FMath::Max(V, 0.0) / FMath::Max(V0, 0.1), 4.0));
	if (GapM >= 0.0)
	{
		const double Desired = S0 + FMath::Max(0.0, V * T + V * ClosingMps / (2.0 * FMath::Sqrt(A * B)));
		Accel -= A * FMath::Square(Desired / FMath::Max(GapM, 0.1));
	}
	return FMath::Clamp(Accel, -9.0, A);
}

double OsdsTrafficModel::GapWindowS(bool bLeftTurn, double WaitedS, bool bPlayer)
{
	if (bLeftTurn) return bPlayer ? 4.5 : WaitedS > 15.0 ? 1.5 : WaitedS > 8.0 ? 2.5 : 4.5;
	return bPlayer ? 5.0 : WaitedS > 20.0 ? 2.0 : WaitedS > 10.0 ? 3.0 : 5.0;
}

bool OsdsTrafficModel::CrossesAtGrade(const TArray<FOsdsRibbon>& Ribbons, int32 Index)
{
	// A motorway never meets another road at grade: where the map data draws it crossing a street
	// at road level (I-75 under Woodward in Detroit, its bridge not raised), its cars would drive
	// across the street. Traffic keeps off such a span. A ramp that joins it is no crossing: only
	// another road's middle (beyond 10 m of its ends) crossing the motorway's line counts, where
	// the two are less than 4.9 m apart in height (a mapped bridge drawn without clearance counts).
	if (!Ribbons.IsValidIndex(Index)) return false;
	const FOsdsRibbon& M = Ribbons[Index];
	if (M.Class != TEXT("motorway") || M.St.Num() < 2) return false;
	FBox2d MBox(ForceInit);
	for (const FOsdsRibbonStation& St : M.St) MBox += St.C;
	for (int32 J = 0; J < Ribbons.Num(); ++J)
	{
		if (J == Index) continue;
		const FOsdsRibbon& O = Ribbons[J];
		if (O.St.Num() < 2 || O.Class.StartsWith(TEXT("motorway"))) continue;
		FBox2d OBox(ForceInit);
		for (const FOsdsRibbonStation& St : O.St) OBox += St.C;
		if (!MBox.Intersect(OBox)) continue;
		const double OLen = O.St.Last().S - O.St[0].S;
		for (int32 A = 0; A + 1 < M.St.Num(); ++A)
		{
			const FVector2d P = M.St[A].C, Q = M.St[A + 1].C;
			for (int32 B = 0; B + 1 < O.St.Num(); ++B)
			{
				const FVector2d U = O.St[B].C, V = O.St[B + 1].C;
				const FVector2d D1 = Q - P, D2 = V - U;
				const double Den = D1.X * D2.Y - D1.Y * D2.X;
				if (FMath::Abs(Den) < 1e-9) continue;
				const FVector2d W = U - P;
				const double Tm = (W.X * D2.Y - W.Y * D2.X) / Den;
				const double To = (W.X * D1.Y - W.Y * D1.X) / Den;
				if (Tm < 0.0 || Tm > 1.0 || To < 0.0 || To > 1.0) continue;
				const double SAlong = FMath::Lerp(O.St[B].S, O.St[B + 1].S, To) - O.St[0].S;
				// A mapped bridge only separates the roads when its deck clears the one below:
				// Woodward's deck over I-75 is drawn at the motorway's own level (no freeway cut in
				// the elevation data). Less than 4.9 m (16 ft, the US minimum) is a crossing.
				const double Zm = FMath::Lerp(M.St[A].Z, M.St[A + 1].Z, Tm);
				const double Zo = FMath::Lerp(O.St[B].Z, O.St[B + 1].Z, To);
				if (FMath::Abs(Zo - Zm) >= 4.9) continue;
				if (SAlong > 10.0 && SAlong < OLen - 10.0) return true;
			}
		}
	}
	return false;
}
bool OsdsTrafficModel::IsTrueDeadEnd(const FOsdsWorldFrame& Frame, const FVector& EndCm, const FVector2d& Heading)
{
	if (!Frame.IsValid()) return false;
	const FIntPoint Tile = Frame.TileAtWorldCm(EndCm);
	// 30 m on, and 30 m to either side: all still in this tile.
	const FVector2d Side(-Heading.Y, Heading.X);
	for (const FVector2d& Step : { Heading, Side, -Side })
	{
		if (Frame.TileAtWorldCm(EndCm + FVector(Step.X, Step.Y, 0.0) * 3000.0) != Tile) return false;
	}
	return true;
}

double OsdsTrafficModel::SpeedLimitMps(const FString& Class)
{
	// mph: motorway 65, trunk 55, primary 40, secondary 35, tertiary 30, residential 25.
	if (Class == TEXT("motorway")) return 29.1;
	if (Class == TEXT("trunk")) return 24.6;
	if (Class == TEXT("primary")) return 17.9;
	if (Class == TEXT("secondary")) return 15.6;
	if (Class == TEXT("tertiary")) return 13.4;
	if (Class == TEXT("living_street")) return 6.7;
	if (Class == TEXT("service")) return 4.5;
	// A race track has no limit; the drive robot's own speed for a lap (its curve speeds slow it).
	if (Class == TEXT("raceway")) return 40.0;
	return 11.2;
}

namespace
{
	/** Station I's parking, in the frame of a driver going Dir (Right is the driver's right). */
	OsdsLanes::FParking DriverParking(const FOsdsRibbon& Ribbon, int32 I, int32 Dir, bool& bOneWay)
	{
		const FOsdsRibbonStation& St = Ribbon.St[I];
		auto Kerbed = [&](int32 Side) { return Ribbon.Sides[Side].Edge.IsValidIndex(I) && Ribbon.Sides[Side].Edge[I] != EOsdsRoadEdge::Rural; };
		const OsdsLanes::FParking Park = OsdsLanes::Parking(Ribbon.Class, St.HalfW, St.Travel, Kerbed(0), Kerbed(1));
		bOneWay = St.Travel != 0;
		if (bOneWay) return Park; // the one-way layout reads the station frame itself
		OsdsLanes::FParking Driver;
		Driver.Right = Dir > 0 ? Park.Right : Park.Left;
		Driver.Left = Dir > 0 ? Park.Left : Park.Right;
		return Driver;
	}
}

double OsdsTrafficModel::LaneOffsetM(const FOsdsRibbon& Ribbon, int32 I, int32 Dir, int32 Lane)
{
	const FOsdsRibbonStation& St = Ribbon.St[I];
	bool bOneWay = false;
	const OsdsLanes::FParking Park = DriverParking(Ribbon, I, Dir, bOneWay);
	int32 Count = 1;
	double Width = 3.0;
	OsdsLanes::TravelLanes(Ribbon.Class, St.HalfW, St.Travel, Park, Count, Width);
	// Lane k from the right lies k widths to the driver's left; the driver's right is R * Dir
	// (on a one-way street Dir is its direction).
	const int32 K = FMath::Clamp(Lane, 0, Count - 1);
	const int32 Way = bOneWay ? St.Travel : Dir;
	return Way * (OsdsLanes::RightLaneCentreM(Ribbon.Class, St.HalfW, St.Travel, Park) - K * Width);
}

void OsdsTrafficModel::FTurnPath::At(double DistM, FVector2d& OutP, FVector2d& OutHeading) const
{
	const double X = FMath::Clamp(DistM, 0.0, LengthM);
	const int32 I = FMath::Clamp(Algo::UpperBound(D, X) - 1, 0, P.Num() - 2);
	const double T = (X - D[I]) / FMath::Max(D[I + 1] - D[I], 1e-9);
	OutP = FMath::Lerp(P[I], P[I + 1], T);
	// The heading runs evenly from one point's tangent to the next, so the body never steps.
	OutHeading = FMath::Lerp(H[I], H[I + 1], T).GetSafeNormal();
}

bool OsdsTrafficModel::MakeTurn(const FVector2d& A, const FVector2d& Ha, const FVector2d& B, const FVector2d& Hb, FTurnPath& Out)
{
	Out = FTurnPath();
	const FVector2d D = B - A;
	if (D.Size() < 0.5) return false;
	// The legs from each end to the corner where the two lanes' lines meet.
	const double Den = FVector2d::CrossProduct(Ha, Hb);
	const double LegA = FMath::Abs(Den) > 0.05 ? FVector2d::CrossProduct(D, Hb) / Den : 0.0;
	const double LegB = FMath::Abs(Den) > 0.05 ? FVector2d::CrossProduct(Ha, D) / Den : 0.0;
	double HandleA = 0.4 * D.Size(), HandleB = HandleA;
	if (LegA > 0.5 && LegB > 0.5)
	{
		const double Theta = FMath::Acos(FMath::Clamp(FVector2d::DotProduct(Ha, Hb), -1.0, 1.0));
		const double K = (4.0 / 3.0) * FMath::Tan(0.25 * Theta) / FMath::Tan(0.5 * Theta); // a Bezier's handles for a circle's arc
		HandleA = K * LegA; HandleB = K * LegB;
	}
	const FVector2d P1 = A + Ha * HandleA, P2 = B - Hb * HandleB;
	constexpr int32 Steps = 32;
	for (int32 I = 0; I <= Steps; ++I)
	{
		const double T = static_cast<double>(I) / Steps, U = 1.0 - T;
		Out.P.Add(A * (U * U * U) + P1 * (3.0 * U * U * T) + P2 * (3.0 * U * T * T) + B * (T * T * T));
		Out.D.Add(I == 0 ? 0.0 : Out.D[I - 1] + FVector2d::Distance(Out.P[I - 1], Out.P[I]));
		const FVector2d V = (P1 - A) * (3.0 * U * U) + (P2 - P1) * (6.0 * U * T) + (B - P2) * (3.0 * T * T);
		Out.H.Add(V.GetSafeNormal());
		const FVector2d Acc = (P2 - P1 * 2.0 + A) * (6.0 * U) + (B - P2 * 2.0 + P1) * (6.0 * T);
		const double Bend = FMath::Abs(FVector2d::CrossProduct(V, Acc));
		if (Bend > 1e-9) Out.MinRadiusM = FMath::Min(Out.MinRadiusM, FMath::Pow(V.Size(), 3.0) / Bend);
	}
	Out.LengthM = Out.D.Last();
	return true;
}

bool OsdsTrafficModel::SteerTurn(const FVector2d& A, const FVector2d& Ha, const FVector2d& N, const FVector2d& Hb, double RadiusM, FTurnPath& Out)
{
	Out = FTurnPath();
	constexpr double Step = 0.25, LookM = 6.0;
	FVector2d P = A;
	double Yaw = FMath::Atan2(Ha.Y, Ha.X);
	Out.P.Add(P); Out.H.Add(Ha); Out.D.Add(0.0);
	for (int32 I = 0; I < 240; ++I)
	{
		// Pure pursuit: the circle through a point on the lane LookM ahead, held to the car's lock.
		const FVector2d Target = N + Hb * (FVector2d::DotProduct(P - N, Hb) + LookM);
		const FVector2d To = Target - P;
		const FVector2d H(FMath::Cos(Yaw), FMath::Sin(Yaw));
		const double Side = FVector2d::CrossProduct(H, To), Ahead = FVector2d::DotProduct(H, To);
		double Bend = 2.0 * Side / FMath::Max(To.SizeSquared(), 1.0);
		if (Ahead < 0.0) Bend = Side < 0.0 ? -1.0 : 1.0; // the lane is behind: full lock round to it
		Bend = FMath::Clamp(Bend, -1.0 / RadiusM, 1.0 / RadiusM);
		Out.MinRadiusM = FMath::Min(Out.MinRadiusM, 1.0 / FMath::Max(FMath::Abs(Bend), 1e-6));
		const double Mid = Yaw + 0.5 * Bend * Step;
		P += FVector2d(FMath::Cos(Mid), FMath::Sin(Mid)) * Step;
		Yaw += Bend * Step;
		Out.P.Add(P); Out.D.Add(Out.D.Last() + Step);
		const FVector2d Now(FMath::Cos(Yaw), FMath::Sin(Yaw));
		Out.H.Add(Now);
		if (FVector2d::DotProduct(Now, Hb) > 0.9995 && FMath::Abs(FVector2d::CrossProduct(Hb, P - N)) < 0.15)
		{
			Out.LengthM = Out.D.Last();
			return true;
		}
	}
	return false;
}

double OsdsTrafficModel::TurnConflictM(const FTurnPath& Turn, double FromM, double SpeedMps, double Reach, const FVector2d& Other, const FVector2d& OtherV)
{
	const double OtherSpeed = OtherV.Size();
	if (OtherSpeed < 1.0) return -1.0; // it stands: the cars waiting for each other would never go
	const FVector2d OtherH = OtherV / OtherSpeed;
	FVector2d P, H;
	Turn.At(FromM, P, H);
	// Already in its lane with it behind: that driver follows.
	if (FVector2d::DotProduct(H, OtherH) > 0.7 && FVector2d::DotProduct(Other - P, H) < 0.0) return -1.0;
	const double Mine = FMath::Max(SpeedMps, 3.0); // pulling away from a stand
	for (double D = FromM; D <= Turn.LengthM; D += 0.5)
	{
		Turn.At(D, P, H);
		const FVector2d To = P - Other;
		// Two cars' half widths and half a metre (estimate).
		if (FMath::Abs(FVector2d::CrossProduct(OtherH, To)) > 2.5) continue;
		const double Along = FVector2d::DotProduct(To, OtherH);
		if (Along < -Reach) continue; // it has passed
		const double Arrives = (Along - Reach) / OtherSpeed, Cleared = (D - FromM + Reach) / Mine + 1.0;
		if (Arrives < Cleared) return D - FromM;
	}
	return -1.0;
}

void OsdsTrafficModel::SwayStep(double& AngleDeg, double& RateDegS, double TargetDeg, double Dt)
{
	constexpr double Omega = UE_DOUBLE_TWO_PI * 1.5, Zeta = 0.35;
	// Short steps: a slow frame must not throw the body about.
	const int32 Steps = FMath::Clamp(FMath::CeilToInt(Dt / 0.01), 1, 20);
	const double H = FMath::Min(Dt, 0.2) / Steps;
	for (int32 I = 0; I < Steps; ++I)
	{
		RateDegS += (Omega * Omega * (TargetDeg - AngleDeg) - 2.0 * Zeta * Omega * RateDegS) * H;
		AngleDeg += RateDegS * H;
	}
}

double OsdsTrafficModel::TurnRadiusM(double TurnDeg)
{
	// A street corner: about 7 m to the right, 11 m to the left across the junction; a bend up to
	// 30 degrees is taken wide (all estimates; a car's smallest is about 5.5 m).
	return FMath::Abs(TurnDeg) <= 30.0 ? 60.0 : TurnDeg > 0.0 ? 7.0 : 11.0;
}

int32 OsdsTrafficModel::WantedCars(int32 Cars, double PerKm, double Share)
{
	const double Part = FMath::Clamp(Share, 0.0, 1.0);
	if (Cars <= 0 || Part < 0.01) return 0;
	// The cars live on the road up to SpawnMaxM both ways from the player, plus the side streets in
	// that circle: 0.6 of the main road's cars again (estimate).
	const double RoadKm = 2.0 * SpawnMaxM / 1000.0, SideStreets = 1.6;
	const double Full = PerKm < 0.0 ? static_cast<double>(Cars) : FMath::Min(PerKm * RoadKm * SideStreets, 2.0 * Cars);
	return FMath::Max(1, FMath::RoundToInt32(Full * Part));
}

int32 OsdsTrafficModel::LaneCount(const FOsdsRibbon& Ribbon, int32 I, int32 Dir)
{
	bool bOneWay = false;
	const OsdsLanes::FParking Park = DriverParking(Ribbon, I, Dir, bOneWay);
	int32 Count = 1;
	double Width = 3.0;
	OsdsLanes::TravelLanes(Ribbon.Class, Ribbon.St[I].HalfW, Ribbon.St[I].Travel, Park, Count, Width);
	return FMath::Max(Count, 1);
}

double OsdsTrafficModel::TravelEndS(const FOsdsRibbon& R, int32 Dir, double S)
{
	const int32 N = R.St.Num();
	double Last = S;
	for (int32 K = 0; K < N; ++K)
	{
		const int32 I = Dir > 0 ? K : N - 1 - K;
		if (Dir * (R.St[I].S - S) < 0.0) continue;
		if (R.St[I].Travel == -Dir) return Last;
		Last = R.St[I].S;
	}
	return Dir > 0 ? R.St.Last().S : R.St[0].S;
}

double OsdsTrafficModel::NextDecisionS(const FOsdsRibbon& R, int32 Dir, double S, double SkipNearS, bool& bEnd)
{
	const int32 N = R.St.Num();
	const double WayEndS = TravelEndS(R, Dir, S);
	auto IsCut = [&](int32 I)
	{
		return (R.Sides[0].Cut.IsValidIndex(I) && R.Sides[0].Cut[I]) || (R.Sides[1].Cut.IsValidIndex(I) && R.Sides[1].Cut[I]);
	};
	for (int32 K = 0; K < N; ++K)
	{
		const int32 I = Dir > 0 ? K : N - 1 - K;
		if (Dir * (R.St[I].S - WayEndS) > 0.0) break;
		if (Dir * (R.St[I].S - S) <= 2.0 || !IsCut(I) || FMath::Abs(R.St[I].S - SkipNearS) < 15.0) continue;
		int32 J = I;
		while (J + Dir >= 0 && J + Dir < N && IsCut(J + Dir))
		{
			J += Dir;
			// The road turns one-way against this car inside the junction: it leaves here, never straight on.
			if (Dir * (R.St[J].S - WayEndS) > 0.0) { bEnd = true; return WayEndS; }
		}
		bEnd = false;
		return 0.5 * (R.St[I].S + R.St[J].S);
	}
	bEnd = true;
	return WayEndS;
}

// ---------------------------------------------------------------------------- car

AOsdsTrafficCar::AOsdsTrafficCar()
{
	PrimaryActorTick.bCanEverTick = false;
	Presentation = CreateDefaultSubobject<UOsdsCarPresentationComponent>(TEXT("Presentation"));
	RootComponent = Presentation;
	Presentation->SetMobility(EComponentMobility::Movable);
	Collision = CreateDefaultSubobject<UBoxComponent>(TEXT("Collision"));
	Collision->SetupAttachment(Presentation);
	Collision->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
	Collision->SetMobility(EComponentMobility::Movable);
}

bool AOsdsTrafficCar::Setup(const FString& InCarId, const FLinearColor& Paint, bool bTrafficPictures)
{
	CarId = InCarId;
	if (bTrafficPictures) Presentation->UseTrafficPictures();
	if (!Presentation->InitializeForCar(CarId))
	{
		return false;
	}
	Presentation->SetPaintColor(Paint);
	Presentation->SetWheelStateProvider(TScriptInterface<IOsdsWheelStateProvider>(this));
	FString Error;
	const TSharedPtr<FOsdsBuiltCar> Built = OsdsCarAssets::Get(CarId, Error);
	if (Built.IsValid() && Built->Body.Mesh.IsValid())
	{
		const FBox Body = Built->Body.Mesh->GetBoundingBox().TransformBy(Built->Body.PartToVehicle);
		Collision->SetRelativeLocation(Body.GetCenter());
		Collision->SetBoxExtent(Body.GetExtent());
		LengthM = Body.GetSize().X / 100.0;
		TyreRadiusCm = Built->TyreRadiusCm;
	}
	return true;
}

bool AOsdsTrafficCar::GetCarVisualState(FOsdsCarVisualState& OutState) const
{
	for (int32 W = 0; W < 4; ++W)
	{
		FOsdsWheelVisualState& Wheel = OutState.Wheels[W];
		Wheel.SpinAngleRad = static_cast<float>(Spin);
		Wheel.SteerAngleRad = W < 2 ? static_cast<float>(SteerRad) : 0.f;
		Wheel.SuspensionTravelCm = static_cast<float>(WheelTravelCm[W]);
	}
	OutState.bBrake = bBraking;
	OutState.bLamps = bLamps;
	return true;
}

// ---------------------------------------------------------------------------- traffic

AOsdsTraffic::AOsdsTraffic()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostPhysics;
}

void AOsdsTraffic::EndPlay(const EEndPlayReason::Type Reason)
{
	ClearCars();
	Super::EndPlay(Reason);
}

void AOsdsTraffic::ClearCars()
{
	for (AOsdsTrafficCar* Car : Cars)
	{
		if (Car) Car->Destroy();
	}
	Cars.Reset();
	SinceStart = 0.0;
}

const FOsdsRibbon* AOsdsTraffic::GetRibbon(const FIntPoint& Tile, int32 Ribbon) const
{
	const AOsdsWorldTile* T = Streamer.IsValid() ? Streamer->GetTile(Tile) : nullptr;
	const FOsdsTileBuild* Build = T ? T->GetBuild() : nullptr;
	return Build && Build->Roads.Ribbons.IsValidIndex(Ribbon) && Build->Roads.Ribbons[Ribbon].St.Num() >= 2 ? &Build->Roads.Ribbons[Ribbon] : nullptr;
}

AOsdsTraffic::FPose AOsdsTraffic::PoseAt(const FIntPoint& Tile, int32 RibbonIndex, int32 Dir, double S, int32 Lane) const
{
	FPose Pose;
	const FOsdsRibbon* R = GetRibbon(Tile, RibbonIndex);
	if (!R) return Pose;
	const TArray<FOsdsRibbonStation>& St = R->St;
	S = FMath::Clamp(S, St[0].S, St.Last().S);
	int32 Lo = 0, Hi = St.Num() - 1;
	while (Hi - Lo > 1)
	{
		const int32 Mid = (Lo + Hi) / 2;
		(St[Mid].S <= S ? Lo : Hi) = Mid;
	}
	const double T = FMath::Clamp((S - St[Lo].S) / FMath::Max(St[Hi].S - St[Lo].S, 1e-6), 0.0, 1.0);
	const FVector2d C = FMath::Lerp(St[Lo].C, St[Hi].C, T);
	const FVector2d Rn = FMath::Lerp(St[Lo].R, St[Hi].R, T).GetSafeNormal();
	const FVector2d Tn = FMath::Lerp(St[Lo].T, St[Hi].T, T).GetSafeNormal();
	const double Offset = FMath::Lerp(OsdsTrafficModel::LaneOffsetM(*R, Lo, Dir, Lane), OsdsTrafficModel::LaneOffsetM(*R, Hi, Dir, Lane), T);
	const double H = FMath::Lerp(R->CarriagewayHeight(Lo, Offset), R->CarriagewayHeight(Hi, Offset), T);
	const FVector2d P = C + Rn * Offset;
	const FVector Origin = Streamer->GetTile(Tile)->GetActorLocation();
	Pose.LocationCm = Origin + FVector(P.X * 100.0, P.Y * 100.0, H * 100.0);
	Pose.Heading = Tn * static_cast<double>(Dir);
	Pose.bValid = true;
	return Pose;
}

bool AOsdsTraffic::IsEnabled()
{
	return CVarFeatureTraffic.GetValueOnGameThread() != 0 || FParse::Param(FCommandLine::Get(), TEXT("OsdsTraffic"));
}

bool AOsdsTraffic::CrossesAtGradeCached(const FIntPoint& Tile, const TArray<FOsdsRibbon>& Ribbons, int32 Index) const
{
	const TPair<FIntPoint, int32> Key(Tile, Index);
	if (const bool* Known = GradeCrossings.Find(Key)) return *Known;
	const bool bCrosses = OsdsTrafficModel::CrossesAtGrade(Ribbons, Index);
	GradeCrossings.Add(Key, bCrosses);
	return bCrosses;
}

bool AOsdsTraffic::ChooseAt(AOsdsTrafficCar& Car, double DecisionS, bool bAtEnd) const
{
	const FOsdsRibbon* R = GetRibbon(Car.Tile, Car.Ribbon);
	if (!R) return false;
	const FPose End = PoseAt(Car.Tile, Car.Ribbon, Car.Dir, DecisionS);
	if (!End.bValid) return false;
	struct FOption { FIntPoint Tile; int32 Ribbon; int32 Dir; double S; double TurnDeg; double Weight; };
	TArray<FOption> Options;
	TArray<FOption> UTurns;
	// At a junction along the ribbon, straight on is the likeliest way.
	// Not where the road turns one-way against this car just past it.
	const double WayEndS = OsdsTrafficModel::TravelEndS(*R, Car.Dir, DecisionS);
	const bool bClosedAhead = FMath::Abs(WayEndS - (Car.Dir > 0 ? R->St.Last().S : R->St[0].S)) > 0.01 && FMath::Abs(WayEndS - DecisionS) < 15.0;
	if (!bAtEnd && !bClosedAhead) Options.Add({ Car.Tile, Car.Ribbon, Car.Dir, DecisionS, 0.0, 3.0 });
	// What meets this end: the same street carrying on (a tile seam) or a crossing road.
	int32 CrossRank = MIN_int32;
	double CrossHalfW = 0.0;
	const AOsdsWorldTile* Here = Streamer->GetTile(Car.Tile);
	for (int32 Dx = -1; Dx <= 1; ++Dx)
	{
		for (int32 Dy = -1; Dy <= 1; ++Dy)
		{
			const FIntPoint TileId(Car.Tile.X + Dx, Car.Tile.Y + Dy);
			const AOsdsWorldTile* T = Streamer->GetTile(TileId);
			const FOsdsTileBuild* Build = T ? T->GetBuild() : nullptr;
			if (!Build || !Here) continue;
			const FVector Local3 = (End.LocationCm - T->GetActorLocation()) / 100.0;
			const FVector2d Local(Local3.X, Local3.Y);
			if (Local.X < -20.0 || Local.Y < -20.0 || Local.X > Build->TileSizeM + 20.0 || Local.Y > Build->TileSizeM + 20.0) continue;
			TArray<TPair<int32, int32>> Segments;
			Build->Roads.GatherSegments(Local, 14.0, Segments);
			TMap<int32, TPair<int32, double>> Best; // ribbon -> (segment, t) of the nearest approach
			TMap<int32, double> BestDist;
			for (const TPair<int32, int32>& Seg : Segments)
			{
				if (TileId == Car.Tile && Seg.Key == Car.Ribbon) continue;
				const FOsdsRibbon& Other = Build->Roads.Ribbons[Seg.Key];
				if (Other.bService || Other.bTrack || Other.Class == TEXT("service") || !Other.St.IsValidIndex(Seg.Value + 1) || CrossesAtGradeCached(TileId, Build->Roads.Ribbons, Seg.Key)) continue;
				const FVector2d A = Other.St[Seg.Value].C, B = Other.St[Seg.Value + 1].C;
				const double Len2 = FMath::Max((B - A).SizeSquared(), 1e-9);
				const double Tt = FMath::Clamp(FVector2d::DotProduct(Local - A, B - A) / Len2, 0.0, 1.0);
				const double D = FVector2d::Distance(Local, FMath::Lerp(A, B, Tt));
				if (D > Other.St[Seg.Value].HalfW + 4.0) continue;
				// Close in plan is not a junction when the other road runs at another level (a
				// street on its bridge over the motorway, the motorway in its cut below).
				const double OtherZ = FMath::Lerp(Other.St[Seg.Value].Z, Other.St[Seg.Value + 1].Z, Tt);
				if (FMath::Abs(OtherZ - Local3.Z) > 3.0) continue;
				if (!BestDist.Contains(Seg.Key) || D < BestDist[Seg.Key])
				{
					BestDist.Add(Seg.Key, D);
					Best.Add(Seg.Key, TPair<int32, double>(Seg.Value, Tt));
				}
			}
			for (const TPair<int32, TPair<int32, double>>& Hit : Best)
			{
				const FOsdsRibbon& Other = Build->Roads.Ribbons[Hit.Key];
				const int32 I = Hit.Value.Key;
				const double Tt = Hit.Value.Value;
				const double EntryS = FMath::Lerp(Other.St[I].S, Other.St[I + 1].S, Tt);
				const FVector2d Tn = FMath::Lerp(Other.St[I].T, Other.St[I + 1].T, Tt).GetSafeNormal();
				const bool bAtItsEnd = EntryS - Other.St[0].S < 2.0 || Other.St.Last().S - EntryS < 2.0;
				const bool bInLine = FMath::Abs(FVector2d::DotProduct(Tn, End.Heading)) > 0.94;
				if (!(bAtItsEnd && bInLine && Other.Name == R->Name))
				{
					CrossRank = FMath::Max(CrossRank, Other.Rank);
					CrossHalfW = FMath::Max(CrossHalfW, Other.St[I].HalfW);
				}
				for (const int32 Dir : { 1, -1 })
				{
					if (Other.St[I].Travel != 0 && Other.St[I].Travel != Dir) continue;
					const double Left = FMath::Abs(OsdsTrafficModel::TravelEndS(Other, Dir, EntryS) - EntryS);
					if (Left < 15.0) continue;
					const FVector2d Heading = Tn * static_cast<double>(Dir);
					const double Turn = SignedAngleDeg(End.Heading, Heading);
					// Doubling back needs a wider road than a street: nobody spins round on the spot.
					if (FMath::Abs(Turn) > MaxTurnDeg) continue;
					if (FMath::Abs(Turn) > 135.0)
					{
						// A hairpin only where the road goes nowhere else.
						UTurns.Add({ TileId, Hit.Key, Dir, EntryS, Turn, 1.0 });
						continue;
					}
					Options.Add({ TileId, Hit.Key, Dir, EntryS, Turn, FMath::Abs(Turn) < 30.0 ? 3.0 : 1.0 });
				}
			}
		}
	}
	if (Options.IsEmpty()) Options = MoveTemp(UTurns);
	if (Options.IsEmpty()) return false;
	// US practice at a junction without signals: the minor approach stops (a stop sign);
	// between equal minor streets every approach does (an all-way stop); the priority road
	// carries on.
	Car.StopState = CrossRank != MIN_int32 && OsdsLanes::ApproachStops(R->Rank, R->bMajor, CrossRank) ? 1 : 0;
	Car.DecisionS = DecisionS;
	Car.bDecisionAtEnd = bAtEnd;
	Car.JunctionCm = End.LocationCm;
	// The painted stop line: before the crosswalk, beyond the crossing carriageway's edge.
	Car.StopBackM = CrossHalfW + OsdsLanes::StopLineSetbackM;
	Car.WaitS = 0.0;
	double Total = 0.0;
	for (const FOption& O : Options) Total += O.Weight;
	uint32 Seed = Car.Seed;
	double Pick = Unit(Seed) * Total;
	Car.Seed = Seed;
	for (const FOption& O : Options)
	{
		Pick -= O.Weight;
		if (Pick <= 0.0)
		{
			Car.NextTile = O.Tile; Car.NextRibbon = O.Ribbon; Car.NextDir = O.Dir; Car.NextS = O.S; Car.NextTurnDeg = O.TurnDeg;
			Car.bNextStraight = O.Tile == Car.Tile && O.Ribbon == Car.Ribbon && O.Dir == Car.Dir;
			Car.bNextChosen = true;
			return true;
		}
	}
	const FOption& O = Options.Last();
	Car.NextTile = O.Tile; Car.NextRibbon = O.Ribbon; Car.NextDir = O.Dir; Car.NextS = O.S; Car.NextTurnDeg = O.TurnDeg;
	Car.bNextStraight = O.Tile == Car.Tile && O.Ribbon == Car.Ribbon && O.Dir == Car.Dir;
	Car.bNextChosen = true;
	return true;
}

AOsdsTraffic::FPose AOsdsTraffic::PathPose(const AOsdsTrafficCar& Car) const
{
	FPose Pose = PoseAt(Car.Tile, Car.Ribbon, Car.Dir, Car.S, Car.Lane);
	if (!Car.bTurning || !Pose.bValid) return Pose;
	const FVector Origin = Streamer->GetTile(Car.Tile)->GetActorLocation();
	const double ExitZ = PoseAt(Car.Tile, Car.Ribbon, Car.Dir, Car.TurnExitS, Car.Lane).LocationCm.Z;
	FVector2d P;
	Car.Turn.At(Car.TurnM, P, Pose.Heading);
	const double T = FMath::SmoothStep(0.0, 1.0, Car.TurnM / FMath::Max(Car.Turn.LengthM, 0.01));
	Pose.LocationCm = FVector(Origin.X + P.X * 100.0, Origin.Y + P.Y * 100.0, FMath::Lerp(Origin.Z + Car.TurnFromZCm, ExitZ, T));
	return Pose;
}

bool AOsdsTraffic::BeginTurn(AOsdsTrafficCar& Car, bool bNow)
{
	const double Deg = FMath::Abs(Car.NextTurnDeg);
	if (Deg < 10.0 || Deg > MaxTurnDeg) return false; // straight on: the small offset eases out
	const FOsdsRibbon* NewR = GetRibbon(Car.NextTile, Car.NextRibbon);
	const FPose Old = PathPose(Car);
	if (!NewR || !Old.bValid) return false;
	// Into the nearest lane of the new road: the right one after a right turn, the left one after a
	// left turn (US practice); on a slight bend, the same lane where it exists.
	const int32 Station = FMath::Clamp(Algo::LowerBound(NewR->St, Car.NextS, [](const FOsdsRibbonStation& St, double V) { return St.S < V; }), 0, NewR->St.Num() - 1);
	const int32 Lanes = OsdsTrafficModel::LaneCount(*NewR, Station, Car.NextDir);
	const int32 NewLane = Car.NextTurnDeg > 30.0 ? 0 : Car.NextTurnDeg < -30.0 ? Lanes - 1 : FMath::Clamp(Car.Lane, 0, Lanes - 1);
	const FPose Entry = PoseAt(Car.NextTile, Car.NextRibbon, Car.NextDir, Car.NextS, NewLane);
	const FVector Origin = Streamer->GetTile(Car.NextTile)->GetActorLocation();
	const FVector FromCm = Old.LocationCm + LaneOffsetNow(Car);
	const FVector2d A((FromCm.X - Origin.X) / 100.0, (FromCm.Y - Origin.Y) / 100.0);
	const FVector2d N((Entry.LocationCm.X - Origin.X) / 100.0, (Entry.LocationCm.Y - Origin.Y) / 100.0);
	const double Den = FVector2d::CrossProduct(Old.Heading, Entry.Heading);
	if (FMath::Abs(Den) < 0.05) return false;
	const double Leg = FVector2d::CrossProduct(N - A, Entry.Heading) / Den; // to the corner of the two lanes
	const double Need = OsdsTrafficModel::TurnRadiusM(Car.NextTurnDeg) * FMath::Tan(FMath::DegreesToRadians(0.5 * Deg));
	if (!bNow && Leg > Need) return false;
	const double Corner = FVector2d::DotProduct(A + Old.Heading * Leg - N, Entry.Heading);
	double ExitS = FMath::Clamp(Car.NextS + Car.NextDir * (Corner + FMath::Max(Leg, 6.0)), NewR->St[0].S, NewR->St.Last().S);
	FPose Exit = PoseAt(Car.NextTile, Car.NextRibbon, Car.NextDir, ExitS, NewLane);
	FVector2d B((Exit.LocationCm.X - Origin.X) / 100.0, (Exit.LocationCm.Y - Origin.Y) / 100.0);
	// Started too near the corner for an arc (it gave way there, or stood at the line): steered round.
	constexpr double LockRadiusM = 5.5; // a car's smallest turn (estimate)
	if (!OsdsTrafficModel::MakeTurn(A, Old.Heading, B, Exit.Heading, Car.Turn) || Car.Turn.MinRadiusM < LockRadiusM)
	{
		if (!OsdsTrafficModel::SteerTurn(A, Old.Heading, N, Entry.Heading, LockRadiusM, Car.Turn)) return false;
		ExitS = FMath::Clamp(Car.NextS + Car.NextDir * FVector2d::DotProduct(Car.Turn.P.Last() - N, Entry.Heading), NewR->St[0].S, NewR->St.Last().S);
		Exit = PoseAt(Car.NextTile, Car.NextRibbon, Car.NextDir, ExitS, NewLane);
		B = FVector2d((Exit.LocationCm.X - Origin.X) / 100.0, (Exit.LocationCm.Y - Origin.Y) / 100.0);
		// The new road may bend: the path leans over to meet the lane where it joins it.
		const FVector2d Miss = B - Car.Turn.P.Last();
		for (int32 I = 0; I < Car.Turn.P.Num(); ++I) Car.Turn.P[I] += Miss * FMath::SmoothStep(0.0, 1.0, Car.Turn.D[I] / Car.Turn.LengthM);
	}
	Car.bTurning = true;
	Car.TurnM = 0.0;
	Car.TurnExitS = ExitS;
	Car.TurnFromZCm = FromCm.Z - Origin.Z;
	Car.Tile = Car.NextTile;
	Car.Ribbon = Car.NextRibbon;
	Car.Dir = Car.NextDir;
	Car.Lane = NewLane;
	Car.S = ExitS;
	// The body keeps the heading it has.
	Car.BlendYawDeg += LaneAngleDeg(Car);
	Car.LaneFromCm = FVector::ZeroVector;
	Car.LaneLengthM = 0.0;
	Car.LastDecisionS = Car.NextS; // the junction it is turning in is not chosen again
	Car.bNextChosen = false;
	Car.StopState = 0;
	Car.bYielding = false;
	++RibbonChanges;
	return true;
}

void AOsdsTraffic::Advance(AOsdsTrafficCar& Car, double Dt, const FVector& PlayerCm, const FVector& PlayerVelCm)
{
	const FOsdsRibbon* R = GetRibbon(Car.Tile, Car.Ribbon);
	if (!R) { Car.Ribbon = INDEX_NONE; return; }
	const FPose Here = PathPose(Car);
	const FVector2d Fwd = Here.Heading;
	// The car ahead in this lane (traffic or the player): bumper-to-bumper gap and closing speed.
	double Gap = -1.0, Closing = 0.0;
	int32 Why = 0, Source = 1; FVector BlockerCm = FVector::ZeroVector;
	auto Consider = [&](const FVector& OtherCm, const FVector2d& OtherVel, double OtherLength)
	{
		const FVector2d D((OtherCm.X - Here.LocationCm.X) / 100.0, (OtherCm.Y - Here.LocationCm.Y) / 100.0);
		const double Along = FVector2d::DotProduct(D, Fwd);
		const double Across = FMath::Abs(D.X * Fwd.Y - D.Y * Fwd.X);
		if (Along <= 0.0 || Along > 80.0 || Across > 1.9) return;
		if (CVarTrafficGridlockRules.GetValueOnGameThread() != 0 && FMath::Abs(OtherCm.Z - Here.LocationCm.Z) > 300.0) return;
		const double G = Along - 0.5 * (Car.LengthM + OtherLength);
		if (Gap < 0.0 || G < Gap)
		{
			Gap = FMath::Max(G, 0.05);
			Closing = Car.Speed - FVector2d::DotProduct(OtherVel, Fwd);
			Why = Source; BlockerCm = OtherCm;
		}
	};
	for (const AOsdsTrafficCar* Other : Cars)
	{
		if (!Other || Other == &Car || Other->Ribbon == INDEX_NONE) continue;
		const FVector Loc = Other->GetActorLocation();
		const FVector2d Heading(FMath::Cos(FMath::DegreesToRadians(Other->GetActorRotation().Yaw)), FMath::Sin(FMath::DegreesToRadians(Other->GetActorRotation().Yaw)));
		Consider(Loc, Heading * Other->Speed, Other->LengthM);
	}
	Source = 2;
	Consider(PlayerCm, FVector2d(PlayerVelCm.X, PlayerVelCm.Y) / 100.0, 4.2);

	// Anything crossing the path just ahead (a car turning or crossing at a junction): brake
	// as for a stopped car where it is.
	const double Probe = FMath::Clamp(Car.Speed * 2.5, 8.0, 25.0);
	const FVector2d HereM(Here.LocationCm.X / 100.0, Here.LocationCm.Y / 100.0);
	// Distance ahead along a path from From (heading H, probe length L) at which Target lies
	// within 3 m of it, or -1.
	auto InPath = [](const FVector2d& From, const FVector2d& H, double L, const FVector2d& Target)
	{
		for (double D = 4.0; D <= L; D += 4.0)
		{
			if (FVector2d::Distance(From + H * D, Target) < 3.0) return D;
		}
		return -1.0;
	};
	// Only a car at an angle crosses the path: one going the same way or coming the other way
	// is in a lane, and a car in this lane is already the car ahead. Two cars that each stand
	// in the other's path would wait for each other for ever: as at an uncontrolled junction,
	// the one with the other on its right gives way and the other goes. A car stood still for
	// 6 s no longer waits for a crossing car that is itself standing (a gridlock breaks the way
	// drivers break one, by creeping through).
	auto Crossing = [&](const FVector& OtherCm, const FVector2d& OtherHeading, double OtherSpeed, double OtherProbe, const AOsdsTrafficCar* OtherCar)
	{
		const bool bRules = CVarTrafficGridlockRules.GetValueOnGameThread() != 0;
		const double Along = FVector2d::DotProduct(OtherHeading, Fwd);
		if (bRules ? FMath::Abs(Along) > 0.7 : Along > 0.5) return;
		// A car on a bridge over this road, or on the road under it, is not in the way.
		if (bRules && FMath::Abs(OtherCm.Z - Here.LocationCm.Z) > 300.0) return;
		const FVector2d OtherM(OtherCm.X / 100.0, OtherCm.Y / 100.0);
		const double D = InPath(HereM, Fwd, Probe, OtherM);
		if (D < 0.0) return;
		if (!bRules)
		{
			const double G = FMath::Max(D - 0.5 * Car.LengthM - 2.0, 0.05);
			if (Gap < 0.0 || G < Gap) { Gap = G; Closing = Car.Speed; Why = 3; BlockerCm = OtherCm; }
			return;
		}
		if (OtherProbe > 0.0 && InPath(OtherM, OtherHeading, OtherProbe, HereM) >= 0.0)
		{
			// One that pulled away from a stop sign waits for the one that had none; else the one on the right goes.
			const bool bMeLate = Car.StopState == 3, bOtherLate = OtherCar && OtherCar->StopState == 3;
			const FVector2d Right(-Fwd.Y, Fwd.X);
			if (bMeLate != bOtherLate ? bOtherLate : FVector2d::DotProduct(OtherM - HereM, Right) < 0.0) return;
		}
		// Three or four cars round a junction can each wait for the next: after 6 s the one that
		// has stood longest (ties by identity) creeps through, and the others wait for it.
		if (Car.StandS > 6.0 && OtherSpeed < 0.3 && OtherCar &&
			(OtherCar->StandS < Car.StandS - 1e-3 || (FMath::IsNearlyEqual(OtherCar->StandS, Car.StandS, 1e-3) && OtherCar > &Car))) return;
		const double G = FMath::Max(D - 0.5 * Car.LengthM - 2.0, 0.05);
		if (Gap < 0.0 || G < Gap) { Gap = G; Closing = Car.Speed; Why = 3; BlockerCm = OtherCm; }
	};
	for (const AOsdsTrafficCar* Other : Cars)
	{
		// A car waiting behind its stop line is not in the way.
		if (!Other || Other == &Car || Other->Ribbon == INDEX_NONE || Other->StopState == 2) continue;
		const double Yaw = FMath::DegreesToRadians(Other->GetActorRotation().Yaw);
		Crossing(Other->GetActorLocation(), FVector2d(FMath::Cos(Yaw), FMath::Sin(Yaw)), Other->Speed, FMath::Clamp(Other->Speed * 2.5, 8.0, 25.0), Other);
	}
	const FVector2d PlayerHeading = FVector2d(PlayerVelCm.X, PlayerVelCm.Y).GetSafeNormal();
	// The player never gives way to traffic by rule here: traffic always waits for the player.
	if (!PlayerHeading.IsNearlyZero()) Crossing(PlayerCm, PlayerHeading, PlayerVelCm.Size2D() / 100.0, -1.0, nullptr);

	// A player braking for a red light will stop at it: nobody waits for them.
	bool bPlayerStops = false;
	const double PlayerMps = PlayerVelCm.Size2D() / 100.0;
	if (const AOsdsSignals* Signals = CachedSignals.Get(); Signals && PlayerMps > 1.0)
	{
		FVector Line;
		bPlayerStops = Signals->IsStopFor(PlayerCm, FVector2D(PlayerHeading), 60.0, Line) && FVector::Dist2D(Line, PlayerCm) / 100.0 > PlayerMps * PlayerMps / 8.0;
	}
	// Going straight on, a driver looks ahead too: someone crossing who will be in the way when this car gets there
	// (4.2; the Owner: traffic "not yielding": only turning cars looked, the rest saw a car once it stood in the path).
	if (!Car.bTurning && Car.StopState != 1 && Car.StopState != 2 && Car.Speed > 0.5)
	{
		OsdsTrafficModel::FTurnPath Ahead;
		const double Look = FMath::Clamp(Car.Speed * 3.0, 10.0, 40.0);
		Ahead.P = { HereM, HereM + Fwd * Look };
		Ahead.H = { Fwd, Fwd };
		Ahead.D = { 0.0, Look };
		Ahead.LengthM = Look;
		auto Will = [&](const FVector& OtherCm, const FVector2d& OtherV, double OtherLength, int32 Reason)
		{
			const double V = OtherV.Size();
			if (V < 1.0 || FMath::Abs(OtherCm.Z - Here.LocationCm.Z) > 300.0 || FMath::Abs(FVector2d::DotProduct(OtherV / V, Fwd)) > 0.85) return;
			const double D = OsdsTrafficModel::TurnConflictM(Ahead, 0.0, Car.Speed, 0.5 * (Car.LengthM + OtherLength), FVector2d(OtherCm.X, OtherCm.Y) / 100.0, OtherV);
			// Across its path already: it clears the road rather than stop broadside in it.
			if (D < 0.5 * Car.LengthM) return;
			const double G = FMath::Max(D - 0.5 * Car.LengthM - 1.0, 0.05);
			if (Gap < 0.0 || G < Gap) { Gap = G; Closing = Car.Speed; Why = Reason; BlockerCm = OtherCm; }
		};
		for (const AOsdsTrafficCar* Other : Cars)
		{
			if (!Other || Other == &Car || Other->Ribbon == INDEX_NONE || Other->bTurning || Other->bYielding || Other->bAtSignal || Other->StopState == 1 || Other->StopState == 2) continue;
			const bool bMeLate = Car.StopState == 3, bOtherLate = Other->StopState == 3;
			const FVector2d To((Other->GetActorLocation().X - Here.LocationCm.X) / 100.0, (Other->GetActorLocation().Y - Here.LocationCm.Y) / 100.0);
			if (bMeLate != bOtherLate ? bOtherLate : FVector2d::DotProduct(To, FVector2d(-Fwd.Y, Fwd.X)) < 0.0) continue;
			const double Yaw = FMath::DegreesToRadians(Other->GetActorRotation().Yaw);
			Will(Other->GetActorLocation(), FVector2d(FMath::Cos(Yaw), FMath::Sin(Yaw)) * Other->Speed, Other->LengthM, 3);
		}
		if (!bPlayerStops) Will(PlayerCm, FVector2d(PlayerVelCm.X, PlayerVelCm.Y) / 100.0, 4.2, 2);
	}

	// Speed: the class's limit, and slower into a turn (about 0.25 g round a corner).
	double V0 = Car.DesiredSpeed;
	const double EndS = OsdsTrafficModel::TravelEndS(*R, Car.Dir, Car.S);
	if (Car.bTurning)
	{
		V0 = FMath::Min(V0, FMath::Sqrt(2.5 * Car.Turn.MinRadiusM));
		// The driver keeps looking while turning, and waits short of a car it would meet. (Ocean Drive: a minivan
		// that set off while the player was slow drove into the player's side at 3.7 m/s.)
		const FVector OriginCm = Streamer->GetTile(Car.Tile)->GetActorLocation();
		auto Meets = [&](const FVector& OtherCm, const FVector2d& OtherV, double OtherLength, int32 Reason)
		{
			if (FMath::Abs(OtherCm.Z - Here.LocationCm.Z) > 300.0) return;
			const double D = OsdsTrafficModel::TurnConflictM(Car.Turn, Car.TurnM, Car.Speed, 0.5 * (Car.LengthM + OtherLength),
				FVector2d((OtherCm.X - OriginCm.X) / 100.0, (OtherCm.Y - OriginCm.Y) / 100.0), OtherV);
			if (D < 0.0) return;
			const double G = FMath::Max(D - 0.5 * Car.LengthM, 0.05);
			if (Gap < 0.0 || G < Gap) { Gap = G; Closing = Car.Speed; Why = Reason; BlockerCm = OtherCm; }
		};
		for (const AOsdsTrafficCar* Other : Cars)
		{
			// Two turning cars settle it by the crossing rule above; one that will stop or gives way is no conflict.
			if (!Other || Other == &Car || Other->Ribbon == INDEX_NONE || Other->bTurning || Other->bYielding || Other->StopState == 1 || Other->StopState == 2) continue;
			const double Yaw = FMath::DegreesToRadians(Other->GetActorRotation().Yaw);
			Meets(Other->GetActorLocation(), FVector2d(FMath::Cos(Yaw), FMath::Sin(Yaw)) * Other->Speed, Other->LengthM, 3);
		}
		Meets(PlayerCm, FVector2d(PlayerVelCm.X, PlayerVelCm.Y) / 100.0, 4.2, 2);
	}
	else if (!Car.bNextChosen)
	{
		bool bEnd = true;
		const double Next = OsdsTrafficModel::NextDecisionS(*R, Car.Dir, Car.S, Car.LastDecisionS, bEnd);
		if (FMath::Abs(Next - Car.S) < 45.0) ChooseAt(Car, Next, bEnd);
	}
	const double Remaining = Car.bNextChosen ? FMath::Abs(Car.DecisionS - Car.S) : FMath::Abs(EndS - Car.S);
	// A true dead end (Fish Pier Road at Stonington, Maine): near the player the car pulls up there; out of
	// sight it drives off the end and is gone.
	if (!Car.bTurning && !Car.bNextChosen && Remaining < 45.0 && FVector::Dist2D(Here.LocationCm, PlayerCm) < 10000.0)
	{
		const FPose End = PoseAt(Car.Tile, Car.Ribbon, Car.Dir, EndS, Car.Lane);
		if (OsdsTrafficModel::IsTrueDeadEnd(Streamer->GetFrame(), End.LocationCm, End.Heading))
		{
			const double G = FMath::Max(Remaining - 0.5 * Car.LengthM, 0.05);
			if (Gap < 0.0 || G < Gap) { Gap = G; Closing = Car.Speed; Why = 4; }
		}
	}
	if (Car.bNextChosen && FMath::Abs(Car.NextTurnDeg) > 30.0)
	{
		const double TurnSpeed = FMath::Lerp(7.0, 4.5, FMath::Clamp((FMath::Abs(Car.NextTurnDeg) - 30.0) / 60.0, 0.0, 1.0));
		// Brake gently to the turn speed over the last stretch.
		V0 = FMath::Min(V0, FMath::Sqrt(TurnSpeed * TurnSpeed + 2.0 * 1.5 * FMath::Max(Remaining - 5.0, 0.0)));
	}
	// A stop: the stop line is a stopped car to the IDM; stopped, wait at least a second
	// and until the junction is clear and nothing on the other roads is about to arrive.
	if (Car.StopState == 1 || Car.StopState == 2)
	{
		const double ToLine = Remaining - Car.StopBackM;
		if (ToLine < 60.0)
		{
			// The stopped car the IDM keeps 2 m (its jam gap) behind stands 2 m past the line:
			// the front bumper stops at the line.
			const double G = FMath::Max(ToLine - 0.5 * Car.LengthM + 2.0, 0.05);
			if (Gap < 0.0 || G < Gap) { Gap = G; Closing = Car.Speed; Why = 4; }
		}
		if (Car.StopState == 1 && Car.Speed < 0.3 && ToLine < 0.5 * Car.LengthM + 1.5)
		{
			Car.StopState = 2;
			Car.WaitS = 0.0;
		}
		if (Car.StopState == 2)
		{
			Car.WaitS += Dt;
			bool bClear = Car.WaitS > 1.2;
			auto Blocks = [&](const FVector& OtherCm, const FVector2d& OtherHeading, double OtherSpeed, const AOsdsTrafficCar* OtherCar)
			{
				const FVector2d ToJ((Car.JunctionCm.X - OtherCm.X) / 100.0, (Car.JunctionCm.Y - OtherCm.Y) / 100.0);
				const double Dist = ToJ.Size();
				// Another car waiting at its own stop line: all-way stop order, first to stop goes first.
				if (OtherCar && OtherCar->StopState == 2)
				{
					// After 10 s a waiting car stops deferring to others that wait too (they wait on something else).
					return Dist < 25.0 && (Car.WaitS < 10.0 || CVarTrafficGridlockRules.GetValueOnGameThread() == 0) && (OtherCar->WaitS > Car.WaitS + 1e-3 || (FMath::IsNearlyEqual(OtherCar->WaitS, Car.WaitS, 1e-3) && OtherCar < &Car));
				}
				// Moving through the junction (not alongside in this lane).
				if (Dist < 10.0 && OtherSpeed > 0.5 && FVector2d::DotProduct(OtherHeading, Fwd) < 0.9) return true;
				// About to arrive on a road that does not stop (within 5 s).
				const bool bTowards = FVector2d::DotProduct(OtherHeading, ToJ) > 0.0;
				const bool bWillStop = OtherCar && OtherCar->StopState == 1;
				// A driver kept waiting takes a shorter gap (5 s, after 10 s 3 s, after 20 s 2 s): a
				// steady stream never holds a stop line for good.
				// Never a shorter gap in front of the player: the player is not a stream to cut into.
				const double Window = OsdsTrafficModel::GapWindowS(false, Car.WaitS, !OtherCar);
				// The player may be speeding up (1.5 m/s^2, an ordinary pull-away; estimate).
				const double Reaches = OtherSpeed * Window + (OtherCar ? 0.0 : 0.5 * 1.5 * Window * Window);
				return bTowards && !bWillStop && OtherSpeed > 1.0 && Dist > 2.0 && Dist < Reaches;
			};
			for (const AOsdsTrafficCar* Other : Cars)
			{
				if (!bClear) break;
				if (!Other || Other == &Car || Other->Ribbon == INDEX_NONE) continue;
				const double Yaw = FMath::DegreesToRadians(Other->GetActorRotation().Yaw);
				if (Blocks(Other->GetActorLocation(), FVector2d(FMath::Cos(Yaw), FMath::Sin(Yaw)), Other->Speed, Other)) bClear = false;
			}
			if (bClear && Blocks(PlayerCm, PlayerHeading, PlayerVelCm.Size2D() / 100.0, nullptr)) bClear = false;
			if (bClear) { Car.StopState = 3; Car.YieldS = Car.WaitS; ++StopsPassed; }
		}
	}
	// A traffic signal ahead showing red (or yellow too late to stop for): its stop line is a
	// stopped car to the IDM, as a stop sign's is; the front bumper stops at the line.
	bool bAtSignal = false;
	Car.bAtSignal = false;
	if (const AOsdsSignals* Signals = Car.bTurning ? nullptr : CachedSignals.Get())
	{
		FVector Line;
		if (Signals->IsStopFor(Here.LocationCm, FVector2D(Fwd), 60.0, Line))
		{
			const double ToLine = FVector2d::DotProduct(FVector2d((Line.X - Here.LocationCm.X) / 100.0, (Line.Y - Here.LocationCm.Y) / 100.0), Fwd);
			if (ToLine > -0.5)
			{
				const double G = FMath::Max(ToLine - 0.5 * Car.LengthM + 2.0, 0.05);
				if (Gap < 0.0 || G < Gap) { Gap = G; Closing = Car.Speed; Why = 4; BlockerCm = FVector::ZeroVector; }
				bAtSignal = true;
				Car.bAtSignal = true;
				++SignalHolds;
			}
		}
	}
	// A left turn gives way to oncoming traffic (traffic going straight or turning right has
	// the right of way): hold just short of the junction's centre while anything coming the
	// other way will reach it within 4.5 s.
	// Any turn also gives way to what crosses (4.2): a right turn to what comes from the left, a left turn to both
	// sides. Cars that stop or are held by a light do not count.
	const bool bTurnAhead = !Car.bTurning && Car.bNextChosen && FMath::Abs(Car.NextTurnDeg) > 30.0 && Car.StopState != 1 && Car.StopState != 2;
	const bool bLeftTurn = bTurnAhead && Car.NextTurnDeg < 0.0;
	if (bTurnAhead && Remaining < 25.0)
	{
		const FPose Centre = PoseAt(Car.Tile, Car.Ribbon, Car.Dir, Car.DecisionS, Car.Lane);
		auto Oncoming = [&](const FVector& OtherCm, const FVector2d& OtherHeading, double OtherSpeed, bool bPlayer = false)
		{
			if (FVector2d::DotProduct(OtherHeading, Fwd) > -0.7 || OtherSpeed < 1.0) return false;
			const FVector2d ToJ((Centre.LocationCm.X - OtherCm.X) / 100.0, (Centre.LocationCm.Y - OtherCm.Y) / 100.0);
			const double Ahead = FVector2d::DotProduct(ToJ, OtherHeading);
			// The gap a left-turner waits for shrinks as it waits in the junction (4.5 s, after 8 s 2.5 s,
			// after 15 s 1.5 s): it never stands across the junction for good while oncoming cars stream
			// past (Stonington, Maine: a Corvette held the robot for a minute).
			const double Window = OsdsTrafficModel::GapWindowS(true, Car.YieldS, bPlayer);
			return Ahead > -2.0 && Ahead < 60.0 && Ahead / OtherSpeed < Window;
		};
		bool bCross = false;
		auto Crosses = [&](const FVector& OtherCm, const FVector2d& OtherHeading, double OtherSpeed, bool bPlayer)
		{
			if (OtherSpeed < 1.0 || FMath::Abs(FVector2d::DotProduct(OtherHeading, Fwd)) > 0.7 || FMath::Abs(OtherCm.Z - Here.LocationCm.Z) > 300.0) return false;
			// Coming from the left it moves to this driver's right.
			if (!bLeftTurn && FVector2d::DotProduct(OtherHeading, FVector2d(-Fwd.Y, Fwd.X)) < 0.0) return false;
			const FVector2d ToJ((Centre.LocationCm.X - OtherCm.X) / 100.0, (Centre.LocationCm.Y - OtherCm.Y) / 100.0);
			const double Ahead = FVector2d::DotProduct(ToJ, OtherHeading);
			// On another road than the one crossed here: no concern.
			if (FMath::Abs(FVector2d::CrossProduct(OtherHeading, ToJ)) > 10.0) return false;
			return Ahead > -2.0 && Ahead < 70.0 && Ahead / OtherSpeed < OsdsTrafficModel::GapWindowS(true, Car.YieldS, bPlayer);
		};
		bool bYield = false;
		for (const AOsdsTrafficCar* Other : Cars)
		{
			if (bYield) break;
			if (!Other || Other == &Car || Other->Ribbon == INDEX_NONE) continue;
			if (!Other->bTurning && !Other->bYielding && !Other->bAtSignal && Other->StopState != 1 && Other->StopState != 2 && !(Other->StopState == 3 && Car.StopState == 0))
			{
				const double A = FMath::DegreesToRadians(Other->GetActorRotation().Yaw);
				// Past the line already it clears the junction rather than stop in it.
				if (Remaining > Car.StopBackM && Crosses(Other->GetActorLocation(), FVector2d(FMath::Cos(A), FMath::Sin(A)), Other->Speed, false)) { bYield = bCross = true; break; }
			}
			if (!bLeftTurn) continue;
			const double Yaw = FMath::DegreesToRadians(Other->GetActorRotation().Yaw);
			bYield = Oncoming(Other->GetActorLocation(), FVector2d(FMath::Cos(Yaw), FMath::Sin(Yaw)), Other->Speed);
		}
		if (!bYield && bLeftTurn) bYield = Oncoming(PlayerCm, PlayerHeading, PlayerMps, true);
		if (!bYield && !bPlayerStops && Crosses(PlayerCm, PlayerHeading, PlayerMps, true)) bYield = bCross = true;
		if (bYield)
		{
			// The stopped car the IDM keeps 2 m behind stands at the junction's centre: the
			// front bumper waits 2 m short of it.
			// For crossing traffic it waits short of the road it would enter.
			const double G = FMath::Max(Remaining - 0.5 * Car.LengthM - (bCross ? FMath::Max(Car.StopBackM - 2.0, 0.0) : 0.0), 0.05);
			if (Gap < 0.0 || G < Gap) { Gap = G; Closing = Car.Speed; Why = 5; }
			if (!Car.bYielding) ++LeftTurnYields;
		}
		Car.bYielding = bYield;
		// Kept while it creeps off, or the gap it just took would count as too short again.
		if (bYield && Car.Speed < 1.0) Car.YieldS += Dt;
	}
	else
	{
		Car.bYielding = false;
		Car.YieldS = 0.0;
	}
	Car.Why = Why; Car.BlockerCm = BlockerCm;
	const double Accel = OsdsTrafficModel::IdmAcceleration(Car.Speed, V0, Gap, Closing);
	Car.Accel = Accel;
	Car.Speed = FMath::Max(0.0, Car.Speed + Accel * Dt);
	const double StoodBefore = Car.StandS;
	Car.StandS = Car.Speed < 0.3 ? Car.StandS + Dt : 0.0;
	if (StoodBefore < 30.0 && Car.StandS >= 30.0)
	{
		UE_LOG(LogTemp, Display, TEXT("OSDS traffic stuck 30 s: car at %s (stop state %d, why %d, %.0f m to its junction) waits for %s"),
			*Car.GetActorLocation().ToCompactString(), Car.StopState, Why, FVector::Dist2D(Car.GetActorLocation(), Car.JunctionCm) / 100.0,
			Why == 2 ? TEXT("the player") : (BlockerCm.IsZero() ? TEXT("its stop line or a gap") : *BlockerCm.ToCompactString()));
	}
	Car.bBraking = Accel < -0.6 || (Car.Speed < 0.2 && Gap >= 0.0 && Gap < 6.0);
	if (Car.bTurning)
	{
		Car.TurnM += Car.Speed * Dt;
		if (Car.TurnM >= Car.Turn.LengthM)
		{
			FVector2d EndP, EndH;
			Car.Turn.At(Car.Turn.LengthM, EndP, EndH);
			Car.bTurning = false;
			Car.BlendYawDeg += SignedAngleDeg(PoseAt(Car.Tile, Car.Ribbon, Car.Dir, Car.TurnExitS, Car.Lane).Heading, EndH);
			Car.S = Car.TurnExitS + Car.Dir * (Car.TurnM - Car.Turn.LengthM);
		}
	}
	else
	{
		Car.S += Car.Dir * Car.Speed * Dt;
		if (Car.bNextChosen && !Car.bNextStraight && Car.StopState != 1 && Car.StopState != 2 && !Car.bYielding && !bAtSignal && BeginTurn(Car, false))
		{
			R = GetRibbon(Car.Tile, Car.Ribbon);
		}
	}

	// Through a junction straight on: carry on along this ribbon.
	if (Car.bNextChosen && Car.bNextStraight && Car.Dir * (Car.S - Car.DecisionS) >= 0.0)
	{
		Car.bNextChosen = false;
		Car.StopState = 0;
		Car.LastDecisionS = Car.DecisionS;
	}
	// Past a turn or the end: onto the chosen successor, the jump eased out.
	const double Over = Car.bTurning ? -1.0 : Car.bNextChosen && !Car.bNextStraight ? Car.Dir * (Car.S - Car.DecisionS) : Car.Dir * (Car.S - EndS);
	if (Over > 0.0)
	{
		if (!Car.bNextChosen && !ChooseAt(Car, EndS, true))
		{
			Car.Ribbon = INDEX_NONE;
			return;
		}
		if (Car.bNextStraight)
		{
			// The end of a ribbon with only the way it came: nowhere to go.
			Car.Ribbon = INDEX_NONE;
			return;
		}
		if (!BeginTurn(Car, true))
		{
			const FPose Old = PoseAt(Car.Tile, Car.Ribbon, Car.Dir, Car.DecisionS, Car.Lane);
			Car.Tile = Car.NextTile;
			Car.Ribbon = Car.NextRibbon;
			Car.Dir = Car.NextDir;
			Car.S = Car.NextS + Car.Dir * Over;
			const double Turned = Car.NextTurnDeg;
			Car.bNextChosen = false;
			Car.StopState = 0;
			Car.LastDecisionS = -1e9;
			++RibbonChanges;
			// Into the nearest lane of the new road: the right one after a right turn, the left
			// one after a left turn (US practice); straight on, the same lane where it exists.
			if (const FOsdsRibbon* NewR = GetRibbon(Car.Tile, Car.Ribbon))
			{
				const int32 Station = FMath::Clamp(Algo::LowerBound(NewR->St, Car.S, [](const FOsdsRibbonStation& St, double V) { return St.S < V; }), 0, NewR->St.Num() - 1);
				const int32 Lanes = OsdsTrafficModel::LaneCount(*NewR, Station, Car.Dir);
				Car.Lane = Turned > 30.0 ? 0 : Turned < -30.0 ? Lanes - 1 : FMath::Clamp(Car.Lane, 0, Lanes - 1);
			}
			const FPose New = PoseAt(Car.Tile, Car.Ribbon, Car.Dir, Car.S, Car.Lane);
			if (!New.bValid) { Car.Ribbon = INDEX_NONE; return; }
			Car.BlendCm += FVector(Old.LocationCm.X - New.LocationCm.X, Old.LocationCm.Y - New.LocationCm.Y, Old.LocationCm.Z - New.LocationCm.Z);
			Car.BlendYawDeg = FRotator::NormalizeAxis(Car.BlendYawDeg + SignedAngleDeg(New.Heading, Old.Heading));
		}
		R = GetRibbon(Car.Tile, Car.Ribbon);
		if (!R) { Car.Ribbon = INDEX_NONE; return; }
	}

	// Lanes: keep to one that exists here, take the turning lane in time, and pass a slow
	// car on the left (else the right) when the next lane is clear.
	if (!Car.bTurning)
	{
		const int32 Station = FMath::Clamp(Algo::LowerBound(R->St, Car.S, [](const FOsdsRibbonStation& St, double V) { return St.S < V; }), 0, R->St.Num() - 1);
		const int32 Lanes = OsdsTrafficModel::LaneCount(*R, Station, Car.Dir);
		int32 Want = FMath::Clamp(Car.Lane, 0, Lanes - 1);
		Car.LaneChangeCooldownS = FMath::Max(0.0, Car.LaneChangeCooldownS - Dt);
		const double ToDecision = Car.bNextChosen ? FMath::Abs(Car.DecisionS - Car.S) : 1e9;
		if (Car.bNextChosen && FMath::Abs(Car.NextTurnDeg) > 30.0 && ToDecision < 80.0)
		{
			Want = Car.NextTurnDeg > 0.0 ? 0 : Lanes - 1; // positive turns are to the right (Unreal's Y is right)
		}
		else if (Lanes > 1 && Car.LaneChangeCooldownS <= 0.0 && ToDecision > 60.0 && Gap >= 0.0 && Gap < 35.0 && Closing > 1.0)
		{
			if (Car.Lane + 1 < Lanes && LaneClear(Car, Car.Lane + 1, PlayerCm)) Want = Car.Lane + 1;
			else if (Car.Lane > 0 && LaneClear(Car, Car.Lane - 1, PlayerCm)) Want = Car.Lane - 1;
		}
		// One lane at a time, and only into a clear one (a lane that ends is left regardless).
		if (Want != Car.Lane)
		{
			const int32 Step = Car.Lane + (Want > Car.Lane ? 1 : -1);
			if (Car.Lane >= Lanes || Car.LaneChangeCooldownS <= 0.0 && LaneClear(Car, Step, PlayerCm))
			{
				const FPose From = PoseAt(Car.Tile, Car.Ribbon, Car.Dir, Car.S, Car.Lane);
				const FPose To = PoseAt(Car.Tile, Car.Ribbon, Car.Dir, Car.S, Car.Lane >= Lanes ? Lanes - 1 : Step);
				// Steered across in about 3 s, over 25 m at least (estimate); what is left of an earlier change goes with it.
				Car.BlendYawDeg += LaneAngleDeg(Car);
				Car.LaneFromCm = LaneOffsetNow(Car) + From.LocationCm - To.LocationCm;
				Car.LaneTravelM = 0.0;
				Car.LaneLengthM = FMath::Max(25.0, 3.0 * Car.Speed);
				Car.Lane = Car.Lane >= Lanes ? Lanes - 1 : Step;
				Car.LaneChangeCooldownS = 6.0;
				++LaneChanges;
			}
		}
	}

	const FPose Now = PathPose(Car);
	if (!Now.bValid) { Car.Ribbon = INDEX_NONE; return; }
	// Offsets ease out with the distance driven (5 m), so a standing car neither slides nor turns.
	const double Ease = FMath::Exp(-Car.Speed * Dt / 5.0);
	Car.BlendCm *= Ease;
	Car.BlendYawDeg *= Ease;
	Car.LaneTravelM += Car.Speed * Dt;
	const double PrevYaw = Car.GetActorRotation().Yaw;
	const double Yaw = FMath::RadiansToDegrees(FMath::Atan2(Now.Heading.Y, Now.Heading.X)) + Car.BlendYawDeg + LaneAngleDeg(Car);
	// The car's origin is between the axles at the body's height: the tyres touch the road
	// a tyre radius under the hubs.
	const double GroundInFrameCm = Car.Presentation->GetStaticHubLocation(0).Z - Car.TyreRadiusCm;
	// Wheels: rolling with the distance, steered by the yaw rate (bicycle model).
	Car.Spin = FMath::Fmod(Car.Spin + Car.Speed * Dt / FMath::Max(Car.TyreRadiusCm / 100.0, 0.1), UE_DOUBLE_TWO_PI);
	const double YawRate = FMath::DegreesToRadians(FRotator::NormalizeAxis(Yaw - PrevYaw)) / FMath::Max(Dt, 1e-3);
	const double WheelbaseM = FMath::Max((Car.Presentation->GetStaticHubLocation(0).X - Car.Presentation->GetStaticHubLocation(2).X) / 100.0, 1.5);
	const double Steer = Car.Speed > 0.5 ? FMath::Atan(WheelbaseM * YawRate / Car.Speed) : Car.SteerRad;
	Car.SteerRad += (FMath::Clamp(Steer, -0.6, 0.6) - Car.SteerRad) * (1.0 - FMath::Exp(-Dt / 0.15));

	// The road's slope, read a wheelbase apart along the lane and eased over 2 m of road, so a joint between two roads is no kink.
	const FPose Fore = PoseAt(Car.Tile, Car.Ribbon, Car.Dir, Car.S + Car.Dir * 0.5 * WheelbaseM, Car.Lane);
	const FPose Aft = PoseAt(Car.Tile, Car.Ribbon, Car.Dir, Car.S - Car.Dir * 0.5 * WheelbaseM, Car.Lane);
	const double RunCm = FVector::Dist2D(Fore.LocationCm, Aft.LocationCm);
	const double SlopeDeg = !Car.bTurning && Fore.bValid && Aft.bValid && RunCm > 50.0
		? FMath::RadiansToDegrees(FMath::Atan2(Fore.LocationCm.Z - Aft.LocationCm.Z, RunCm)) : Car.bTurning ? 0.0 : Car.RoadPitchDeg;
	Car.RoadPitchDeg += (FMath::Clamp(SlopeDeg, -15.0, 15.0) - Car.RoadPitchDeg) * (Car.bPlaced ? 1.0 - FMath::Exp(-Car.Speed * Dt / 2.0) : 1.0);
	Car.bPlaced = true;

	// The body leans about 4 degrees a g out of a bend and dips about 2.5 a g under the brakes (road cars; estimates), plus the
	// small restlessness of any road, more with speed.
	const double AlongG = Car.Speed > 0.2 ? FMath::Clamp(Car.Accel / 9.81, -0.9, 0.5) : 0.0, AcrossG = FMath::Clamp(Car.Speed * YawRate / 9.81, -0.8, 0.8);
	const double Rough = FMath::Clamp(Car.Speed / 25.0, 0.0, 1.0), Along = Car.S + (Car.Seed % 97);
	OsdsTrafficModel::SwayStep(Car.DipDeg, Car.DipRate, 2.5 * AlongG + 0.12 * Rough * FMath::Sin(Along * 0.41), Dt);
	OsdsTrafficModel::SwayStep(Car.LeanDeg, Car.LeanRate, -4.0 * AcrossG + 0.15 * Rough * FMath::Sin(Along * 0.29 + 1.7), Dt);
	// The body turns about the point on the road under its middle; the wheels take up the difference.
	const FQuat Sway(FRotator(Car.DipDeg, 0.0, Car.LeanDeg)), Turned = FQuat(FRotator(Car.RoadPitchDeg, Yaw, 0.0)) * Sway;
	const FVector RoadInFrame(0.0, 0.0, GroundInFrameCm);
	Car.SetActorLocationAndRotation(Now.LocationCm + Car.BlendCm + LaneOffsetNow(Car) - Turned.RotateVector(RoadInFrame), Turned);
	for (int32 W = 0; W < 4; ++W)
	{
		const FVector Hub = Car.Presentation->GetStaticHubLocation(W) - RoadInFrame;
		Car.WheelTravelCm[W] = FMath::Clamp(Hub.Z - Sway.RotateVector(Hub).Z, -9.0, 9.0);
	}
}

void AOsdsTraffic::UpdateVoice(AOsdsTrafficCar& Car, double DistanceM, bool bSound)
{
	// An electric car has no combustion sound.
	const bool bWant = bSound && DistanceM < VoiceRangeM && Car.CarId != TEXT("model3");
	if (!bWant)
	{
		if (Car.Voice && Car.Voice->IsPlaying()) Car.Voice->Stop();
		return;
	}
	if (!Car.Voice)
	{
		OSDS_HITCH_SCOPE("traffic voice");
		Car.Voice = NewObject<UOsdsEngineSoundComponent>(&Car, TEXT("Voice"));
		Car.Voice->SetupAttachment(Car.Presentation);
		Car.Voice->bAllowSpatialization = true;
		Car.Voice->bOverrideAttenuation = true;
		FSoundAttenuationSettings& A = Car.Voice->AttenuationOverrides;
		A.bAttenuate = true;
		A.bSpatialize = true;
		A.DistanceAlgorithm = EAttenuationDistanceModel::NaturalSound;
		A.AttenuationShapeExtents = FVector(300.f, 0.f, 0.f);  // full level within 3 m
		A.FalloffDistance = static_cast<float>(VoiceRangeM * 100.0) - 300.f;
		// The player's engine sits at -12 dB as the Godot mix had it; an engine outside is
		// heard at the same level up close.
		Car.Voice->SetVolumeMultiplier(0.25f * OsdsAudioMix::World() * Car.Voice->GetVoice().LevelTrim());
		FOsdsEngineVoiceSpec Spec;
		bool bVoice = false;
		if (const FOsdsCarPresentationProfile* Profile = Car.Presentation->GetProfile())
		{
			if (Profile->EngineSound.IsSet())
			{
				Spec = Profile->EngineSound->Voice;
				bVoice = true;
			}
		}
		double Unused = 2.0;
		bVoice |= OsdsEngineVoice::LoadCarVoice(Car.CarId, Spec, Unused);
		if (bVoice) Car.Voice->ConfigureVoice(Spec);
		Car.Voice->RegisterComponent();
	}
	// An automatic cruising in a tall gear: about 750 rpm plus 80 per m/s, more while it
	// pulls away; the load follows the acceleration.
	FOsdsInlineFourSynth::FInputs In;
	const double Pull = FMath::Max(Car.Accel, 0.0);
	In.Rpm = FMath::Clamp(750.0 + 80.0 * Car.Speed + 600.0 * Pull, 700.0, 4500.0);
	In.Combustion = FMath::Clamp(0.12 + 0.4 * Pull + 0.01 * Car.Speed, 0.0, 1.0);
	In.ShaftLoad = FMath::Clamp(0.06 + 0.45 * Car.Accel, -1.0, 1.0);
	In.Pedal = FMath::Clamp(Pull / 1.4, 0.0, 1.0);
	In.bCabin = false;
	Car.Voice->SetVolumeMultiplier(0.25f * OsdsAudioMix::World() * Car.Voice->GetVoice().LevelTrim());
	Car.Voice->SetEngineState(In);
	if (!Car.Voice->IsPlaying()) Car.Voice->Start();
}

bool AOsdsTraffic::LaneClear(const AOsdsTrafficCar& Car, int32 Lane, const FVector& PlayerCm) const
{
	const FPose Target = PoseAt(Car.Tile, Car.Ribbon, Car.Dir, Car.S, Lane);
	if (!Target.bValid) return false;
	auto Occupies = [&](const FVector& OtherCm)
	{
		const FVector2d D((OtherCm.X - Target.LocationCm.X) / 100.0, (OtherCm.Y - Target.LocationCm.Y) / 100.0);
		const double Along = FVector2d::DotProduct(D, Target.Heading);
		const double Across = FMath::Abs(D.X * Target.Heading.Y - D.Y * Target.Heading.X);
		return Across < 1.6 && Along > -15.0 && Along < 25.0;
	};
	for (const AOsdsTrafficCar* Other : Cars)
	{
		if (Other && Other != &Car && Other->Ribbon != INDEX_NONE && Occupies(Other->GetActorLocation())) return false;
	}
	return !Occupies(PlayerCm);
}

bool AOsdsTraffic::Spawn(const FVector& FocusCm, const FVector& PlayerFwd, const FVector& CameraCm, const FVector& CameraFwd, bool bAnywhere)
{
	// A random lane position on a public road of a loaded tile, out of the driver's sight.
	TArray<FIntPoint> TileIds;
	for (int32 Dx = -2; Dx <= 2; ++Dx)
	{
		for (int32 Dy = -2; Dy <= 2; ++Dy)
		{
			const FIntPoint Id = Streamer->GetFrame().TileAtWorldCm(FocusCm) + FIntPoint(Dx, Dy);
			if (Streamer->GetTile(Id) && Streamer->GetTile(Id)->GetBuild()) TileIds.Add(Id);
		}
	}
	if (TileIds.IsEmpty()) return false;
	for (int32 Attempt = 0; Attempt < 12; ++Attempt)
	{
		const FIntPoint TileId = TileIds[NextRandom(Random) % TileIds.Num()];
		const FOsdsTileBuild* Build = Streamer->GetTile(TileId)->GetBuild();
		if (Build->Roads.Ribbons.IsEmpty()) continue;
		const int32 RibbonIndex = NextRandom(Random) % Build->Roads.Ribbons.Num();
		const FOsdsRibbon& R = Build->Roads.Ribbons[RibbonIndex];
		if (R.bService || R.bTrack || R.Class == TEXT("service") || R.St.Num() < 2 || R.Length() < 40.0 || CrossesAtGradeCached(TileId, Build->Roads.Ribbons, RibbonIndex)) continue;
		const double S = R.St[0].S + 10.0 + Unit(Random) * (R.Length() - 20.0);
		const int32 SpawnStation = FMath::Clamp(Algo::LowerBound(R.St, S, [](const FOsdsRibbonStation& St, double V) { return St.S < V; }), 0, R.St.Num() - 1);
		// The way of the road where the car appears, not of its middle station.
		const int32 Travel = R.St[SpawnStation].Travel;
		const int32 Dir = Travel != 0 ? Travel : (Unit(Random) < 0.5 ? 1 : -1);
		if (FMath::Abs(OsdsTrafficModel::TravelEndS(R, Dir, S) - S) < 10.0) continue;
		const int32 SpawnLane = static_cast<int32>(NextRandom(Random) % static_cast<uint32>(OsdsTrafficModel::LaneCount(R, SpawnStation, Dir)));
		const FPose Pose = PoseAt(TileId, RibbonIndex, Dir, S, SpawnLane);
		if (!Pose.bValid) continue;
		const double Dist = FVector::Dist(Pose.LocationCm, FocusCm) / 100.0;
		if (Dist < (bAnywhere ? 25.0 : SpawnMinM) || Dist > SpawnMaxM) continue;
		const FVector ToPose = Pose.LocationCm - CameraCm;
		const bool bInSight = FVector::DotProduct(ToPose.GetSafeNormal(), CameraFwd) > 0.2 && ToPose.Size() < 160.0 * 100.0;
		if (!bAnywhere && bInSight) continue;
		// Never in the player's path just ahead (a car appearing there would be in the way
		// before the driver could have seen it arrive).
		const FVector2d Ahead(PlayerFwd.X, PlayerFwd.Y);
		const FVector2d Rel((Pose.LocationCm.X - FocusCm.X) / 100.0, (Pose.LocationCm.Y - FocusCm.Y) / 100.0);
		const double Along = FVector2d::DotProduct(Rel, Ahead.GetSafeNormal());
		if (!Ahead.IsNearlyZero() && Along > 0.0 && Along < 150.0 && FMath::Abs(Rel.X * Ahead.GetSafeNormal().Y - Rel.Y * Ahead.GetSafeNormal().X) < 4.0) continue;
		bool bCrowded = false;
		for (const AOsdsTrafficCar* Other : Cars)
		{
			if (Other && FVector::Dist(Other->GetActorLocation(), Pose.LocationCm) < 15.0 * 100.0) { bCrowded = true; break; }
		}
		if (bCrowded) continue;

		OSDS_HITCH_SCOPE("traffic spawn");
		const double SpawnStart = FPlatformTime::Seconds();
		const FString Model = OsdsParkedCars::CarFor(static_cast<uint8>(NextRandom(Random)));
		// A car whose model or pictures are still on their way does not appear yet: another one may, or this one later.
		// The tests' traffic runs faster than the clock and draws nothing: it takes the car as it is.
		const bool bSteps = OsdsCarTextures::IsOn() && !bTestFocus;
		if (bSteps && OsdsCarTextures::WantCar(Model) != OsdsCarTextures::EState::Ready) return false;
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Params.ObjectFlags |= RF_Transient;
		AOsdsTrafficCar* Car = GetWorld()->SpawnActor<AOsdsTrafficCar>(Pose.LocationCm, FRotator::ZeroRotator, Params);
		if (!Car) return false;
		if (!Car->Setup(Model, OsdsParkedCars::ColourFor(static_cast<uint8>(NextRandom(Random))), bSteps))
		{
			Car->Destroy();
			return false;
		}
		Car->Tile = TileId;
		Car->Ribbon = RibbonIndex;
		Car->Dir = Dir;
		Car->S = S;
		Car->Seed = NextRandom(Random) | 1u;
		Car->Lane = SpawnLane;
		Car->DesiredSpeed = OsdsTrafficModel::SpeedLimitMps(R.Class) * (0.9 + 0.2 * Unit(Random));
		Car->Speed = Car->DesiredSpeed * 0.8;
		Cars.Add(Car);
		++Spawned;
		Advance(*Car, 0.0, FVector(1e12), FVector::ZeroVector);
		UE_LOG(LogTemp, Display, TEXT("OSDS traffic spawn: %s in %.1f ms"), *Car->CarId, (FPlatformTime::Seconds() - SpawnStart) * 1000.0);
		return true;
	}
	return false;
}

int32 AOsdsTraffic::CountWrongWay() const
{
	int32 Count = 0;
	for (const AOsdsTrafficCar* Car : Cars)
	{
		const FOsdsRibbon* R = Car && Car->Ribbon != INDEX_NONE && !Car->bTurning ? GetRibbon(Car->Tile, Car->Ribbon) : nullptr;
		if (!R) continue;
		const int32 Station = FMath::Clamp(Algo::LowerBound(R->St, Car->S, [](const FOsdsRibbonStation& St, double V) { return St.S < V; }), 0, R->St.Num() - 1);
		const int32 Behind = FMath::Clamp(Station - (Car->Dir > 0 ? 1 : 0), 0, R->St.Num() - 1);
		Count += R->St[Behind].Travel == -Car->Dir ? 1 : 0;
	}
	return Count;
}

int32 AOsdsTraffic::CountStuckCars(double Seconds) const
{
	int32 Count = 0;
	for (const AOsdsTrafficCar* Car : Cars)
	{
		Count += Car && Car->Ribbon != INDEX_NONE && Car->StandS > Seconds ? 1 : 0;
	}
	return Count;
}

void AOsdsTraffic::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	// The pictures of each model as soon as it is built: while the place loads, so most cars are ready at the start.
	PicturesCheckS -= DeltaSeconds;
	if (PicturesCheckS <= 0.f && !bTestFocus && OsdsCarTextures::IsOn())
	{
		PicturesCheckS = 0.25f;
		for (const FString& Model : OsdsParkedCars::AllCarIds())
		{
			if (OsdsCarAssets::IsBuilt(Model)) OsdsCarTextures::WantCar(Model);
		}
	}
	APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	const APawn* Player = PC ? PC->GetPawn() : nullptr;
	if (!Streamer.IsValid() || (!Player && !bTestFocus) || !Streamer->GetFrame().IsValid())
	{
		return;
	}
	SinceStart += DeltaSeconds;
	// A floating-origin move shifts everything, the player too: not a placement.
	if (!RebaseHandle.IsValid())
	{
		RebaseHandle = Streamer->OnRebased.AddWeakLambda(this, [this](const FVector& Offset) { LastFocusCm += Offset; });
	}
	if (!CachedSignals.IsValid() && SinceStart - LastSignalLookup > 2.0)
	{
		LastSignalLookup = SinceStart;
		CachedSignals = AOsdsSignals::Find(GetWorld());
	}
	// A test drives traffic round a fixed point with no player car in the way (far off) and a
	// camera looking down from high above, which sees nothing on the streets.
	const FVector Focus = bTestFocus ? TestFocusCm : Player->GetActorLocation();
	const FVector PlayerCm = bTestFocus ? TestFocusCm + FVector(0.0, 0.0, 1.0e6) : Focus;
	const FVector PlayerVel = bTestFocus ? FVector::ZeroVector : Player->GetVelocity();
	const FVector CameraCm = bTestFocus ? TestFocusCm + FVector(0.0, 0.0, 1.0e6)
		: (PC->PlayerCameraManager ? PC->PlayerCameraManager->GetCameraLocation() : Focus);
	const FVector CameraFwd = bTestFocus ? FVector::UpVector
		: (PC->PlayerCameraManager ? PC->PlayerCameraManager->GetCameraRotation().Vector() : Player->GetActorForwardVector());
	const double Dt = FMath::Min(static_cast<double>(DeltaSeconds), 0.1);
	// The player's car was placed (a new start, "Drive here", a recover): it jumped further in
	// one frame than any car drives. Traffic that spawned before it arrived may stand inside
	// it or right against it; those cars go, as if they had driven off a moment earlier.
	if (bHaveLastFocus && FVector::Dist(Focus, LastFocusCm) > 3000.0 + 100.0 * 90.0 * Dt)
	{
		for (int32 I = Cars.Num() - 1; I >= 0; --I)
		{
			if (Cars[I] && FVector::Dist(Cars[I]->GetActorLocation(), Focus) < ClearOnPlaceM * 100.0)
			{
				Cars[I]->Destroy();
				Cars.RemoveAtSwap(I);
				++PlacementClears;
			}
		}
	}
	LastFocusCm = Focus;
	bHaveLastFocus = true;
	const bool bNight = Streamer->GetLightsOn() > 0.5f;
	// Heard only with an audio device (not in headless runs).
	const bool bSound = CVarTrafficSound.GetValueOnGameThread() != 0 && GetWorld()->GetAudioDevice().IsValid();
	for (int32 I = Cars.Num() - 1; I >= 0; --I)
	{
		AOsdsTrafficCar* Car = Cars[I];
		if (Car && Car->Ribbon != INDEX_NONE)
		{
			Car->bLamps = bNight;
			Advance(*Car, Dt, PlayerCm, PlayerVel);
			UpdateVoice(*Car, FVector::Dist(Car->GetActorLocation(), CameraCm) / 100.0, bSound);
		}
		// A queue behind a car or the player that stands for good (you parked in the lane) would
		// grow without end: a car stuck in it for 18 s turns off out of sight, as drivers find
		// another way. Only when nothing can see it go.
		bool bGivesUp = false;
		if (Car && Car->Ribbon != INDEX_NONE && Car->StandS > 18.0 && (Car->Why == 1 || Car->Why == 2) &&
			CVarTrafficGridlockRules.GetValueOnGameThread() != 0)
		{
			const FVector ToCar = Car->GetActorLocation() - CameraCm;
			bGivesUp = ToCar.Size() > 6000.0 || FVector::DotProduct(ToCar.GetSafeNormal(), CameraFwd) < 0.2;
			QueueGiveUps += bGivesUp ? 1 : 0;
		}
		if (!Car || Car->Ribbon == INDEX_NONE || bGivesUp || FVector::Dist(Car->GetActorLocation(), Focus) > RemoveM * 100.0)
		{
			if (Car) Car->Destroy();
			Cars.RemoveAtSwap(I);
		}
	}
	ReportClock -= DeltaSeconds;
	if (ReportClock <= 0.0)
	{
		ReportClock = 5.0;
		int32 Moving = 0, AtStops = 0, Standing = 0, Heard = 0;
		int32 WhyCount[6] = {};
		int32 Stuck = 0;
		int32 StuckWhy[6] = {};
		double Sum = 0.0;
		// Wheels seen rolling: a moving car whose drawn front-left wheel has turned since the last report.
		int32 Rolling = 0;
		double MaxSteerDeg = 0.0;
		for (AOsdsTrafficCar* Car : Cars)
		{
			if (!Car) continue;
			const double Drawn = Car->Presentation->GetDrawnSpinRad(0);
			Rolling += Car->Speed > 1.0 && FMath::Abs(FMath::UnwindRadians(Drawn - Car->ReportedSpinRad)) > 1e-3 ? 1 : 0;
			Car->ReportedSpinRad = Drawn;
			MaxSteerDeg = FMath::Max(MaxSteerDeg, FMath::Abs(FMath::RadiansToDegrees(Car->Presentation->GetDrawnSteerRad(0))));
			Sum += Car->Speed;
			Moving += Car->Speed > 1.0 ? 1 : 0;
			AtStops += Car->StopState == 2 ? 1 : 0;
			Heard += Car->Voice && Car->Voice->IsPlaying() ? 1 : 0;
			if (Car->StandS > 20.0) { ++Stuck; ++StuckWhy[FMath::Clamp(Car->Why, 0, 5)]; }
			if (Car->Speed < 0.3 && Car->StopState != 2)
			{
				++Standing;
				++WhyCount[FMath::Clamp(Car->Why, 0, 5)];
			}
		}
		UE_LOG(LogTemp, Display, TEXT("OSDS traffic wheels: %d of %d moving cars drawn rolling; largest drawn steer %.1f deg"), Rolling, Moving, MaxSteerDeg);
		UE_LOG(LogTemp, Display, TEXT("OSDS traffic: %d cars (%d heard), %d moving, %d waiting at stops, %d standing elsewhere (lane %d, player %d, crossing %d, stop line %d, giving way %d, none %d), mean %.1f m/s, %d ribbon changes, %d lane changes, %d yields at turns, %d going the wrong way, %d spawned, %d stops passed; %d stuck over 20 s (lane %d, player %d, crossing %d, stop line %d, giving way %d, none %d)"),
			Cars.Num(), Heard, Moving, AtStops, Standing, WhyCount[1], WhyCount[2], WhyCount[3], WhyCount[4], WhyCount[5], WhyCount[0], Cars.Num() ? Sum / Cars.Num() : 0.0, RibbonChanges, LaneChanges, LeftTurnYields, CountWrongWay(), Spawned, StopsPassed, Stuck, StuckWhy[1], StuckWhy[2], StuckWhy[3], StuckWhy[4], StuckWhy[5], StuckWhy[0]);
	}
	const int32 CarsSetting = FMath::Max(0, CVarTrafficCars.GetValueOnGameThread());
	const float Share = CVarTrafficShare.GetValueOnGameThread();
	if (SinceStart >= NextMeasureAt)
	{
		NextMeasureAt = SinceStart + 2.0;
		MeasuredPerKm = -1.0;
		float PerKmLane = 0.f, PerHour = 0.f;
		int32 Lanes = 0;
		const UOsdsLiveWorldSubsystem* Live = CVarTrafficMeasured.GetValueOnGameThread() != 0 ? GetWorld()->GetSubsystem<UOsdsLiveWorldSubsystem>() : nullptr;
		if (Live && Live->TrafficAt(Focus, PerKmLane, PerHour, nullptr, &Lanes)) MeasuredPerKm = static_cast<double>(PerKmLane) * FMath::Max(1, Lanes);
	}
	const int32 Want = OsdsTrafficModel::WantedCars(CarsSetting, MeasuredPerKm, Share);
	// The player turned traffic down or off: the extra cars leave at once. On a quieter road nobody
	// vanishes in view: the extra cars drive off and are not replaced.
	const bool bSettingChanged = CarsSetting != LastCars || Share != LastShare;
	LastCars = CarsSetting;
	LastShare = Share;
	while (bSettingChanged && Cars.Num() > Want)
	{
		if (Cars.Last()) Cars.Last()->Destroy();
		Cars.Pop(EAllowShrinking::No);
	}
	for (int32 Tries = 0; Tries < 2 && Cars.Num() < Want; ++Tries)
	{
		Spawn(Focus, Player ? Player->GetActorForwardVector() : FVector::ForwardVector, CameraCm, CameraFwd, SinceStart < 3.0 || bTestFocus);
	}
}
