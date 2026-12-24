// Copyright OSDS contributors. All Rights Reserved.

#include "OsdsBeingRooms.h"

#include "HAL/PlatformTime.h"
#include "Knowledge/OsdsRoadsideData.h"
#include "OsdsTileDetail.h"
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsGeo.h"
#include "World/OsdsLife.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"

namespace OsdsBeingRoomsPrivate
{
	using OsdsBeings::FRoom;
	OsdsBeings::Vec To(const FVector2d& P) { return { P.X, P.Y }; }
	FVector2d From(const OsdsBeings::Vec& P) { return FVector2d(P.X, P.Y); }

	/** Something that stands, as a line with a thickness (a post: both ends the same). */
	struct FThing { FVector2d A, B; double RadiusM = 0.3; };

	void CutAll(FRoom& Room, TConstArrayView<FThing> Things, double BeingM, double ReachM)
	{
		const FVector2d Home = From(Room.Home);
		for (const FThing& T : Things)
		{
			const double Far = ReachM + T.RadiusM + BeingM + 0.5 * FVector2d::Distance(T.A, T.B);
			if (FVector2d::DistSquared(Home, 0.5 * (T.A + T.B)) < Far * Far) Room.Cut(To(T.A), To(T.B), T.RadiusM + BeingM);
		}
	}

	/** What a point of the ground is to people, asked once for each half metre: neighbours on a sidewalk ask about the same ones. */
	struct FGroundAt { float Z = 0.f; bool bFree = false; };

	/** The slope of the ground where a person stands, along each axis; at the edge of a step the side without it counts. */
	FVector2f SlopeAt(const FOsdsTileBuild& Build, const FVector2d& P, double Z)
	{
		auto Along = [&](const FVector2d& Axis)
		{
			constexpr double H = 0.5;
			const double A = (Build.StandingHeightAt(P + Axis * H, Z) - Z) / H, B = (Z - Build.StandingHeightAt(P - Axis * H, Z)) / H;
			return static_cast<float>(FMath::Clamp(FMath::Abs(A - B) < 0.06 ? 0.5 * (A + B) : FMath::Abs(A) < FMath::Abs(B) ? A : B, -0.2, 0.2));
		};
		return FVector2f(Along(FVector2d(1.0, 0.0)), Along(FVector2d(0.0, 1.0)));
	}
}

void OsdsBeingRooms::Bake(const OsdsTileDetail::FContext& X)
{
	using namespace OsdsBeingRoomsPrivate;
	const TArray<FOsdsCarlaEntry>& Catalogue = OsdsCarlaCatalog::Entries();
	X.B.Animals.Reset();
	for (int32 i = 0; i < X.B.PropInstances.Num(); ++i)
	{
		const FOsdsPropInstance& I = X.B.PropInstances[i];
		if (!Catalogue.IsValidIndex(I.Entry) || !OsdsLife::IsAnimal(Catalogue[I.Entry].Kind)) continue;
		FOsdsAnimalSpot& A = X.B.Animals.AddDefaulted_GetRef();
		A.Entry = I.Entry;
		A.LocationCm = I.LocationCm;
	}
	if (X.B.PeopleSpots.IsEmpty() && X.B.Animals.IsEmpty()) return;
	const double StartS = FPlatformTime::Seconds();

	TArray<FThing> Things;
	auto Post = [&Things](const FVector2d& P, double RadiusM) { Things.Add({ P, P, RadiusM }); };
	for (const FOsdsPropInstance& I : X.B.PropInstances)
	{
		if (!Catalogue.IsValidIndex(I.Entry)) continue;
		const FOsdsCarlaEntry& E = Catalogue[I.Entry];
		if (E.Kind == TEXT("litter") || OsdsLife::IsAnimal(E.Kind) || (!E.bFurniture && E.Where.IsEmpty())) continue;
		const FVector2d P(I.LocationCm.X * 0.01, I.LocationCm.Y * 0.01);
		if (E.LengthM > 0.5)
		{
			// A fence or wall panel: its line both ways, as a panel's pivot may be at its end or its middle.
			const double A = FMath::DegreesToRadians(I.YawDeg - E.YawDeg);
			const FVector2d D(FMath::Cos(A), FMath::Sin(A));
			Things.Add({ P - D * (0.5 * E.LengthM * I.Scale), P + D * (0.5 * E.LengthM * I.Scale), 0.2 });
		}
		else Post(P, FMath::Clamp(E.RadiusM * I.Scale, 0.15, 2.5));
	}
	for (const FOsdsStreetPiece& Q : X.B.StreetPieces)
	{
		if (Q.Kind != TEXT("driveway") && Q.Kind != TEXT("bus_stop") && Q.Kind != TEXT("cow") && !OsdsLife::IsAnimal(Q.Kind.ToString())) Post(Q.P, FMath::Clamp(Q.RadiusM, 0.15, 1.5));
	}
	for (const FVector& L : X.B.LampBasesCm) Post(FVector2d(L.X, L.Y) * 0.01, 0.25);
	for (const FVector2d& P : X.B.PolesM) Post(P, 0.3);
	for (const FOsdsStreetTree& T : X.B.StreetTrees) Post(T.P, 0.35);
	for (const TPair<FVector2d, FVector2d>& F : X.B.GuessedFences) Things.Add({ F.Key, F.Value, 0.1 });
	for (const FOsdsVenueInstance& I : X.B.VenueInstances)
	{
		// Radii as OsdsTrackVenue::ClearPeople has them; the low fence is each watcher's own line (FOsdsPersonSpot::Back).
		if (I.Kind < EOsdsVenueMesh::TyreWall || I.Kind == EOsdsVenueMesh::LowFencePosts || I.Kind == EOsdsVenueMesh::LowFence) continue;
		Post(FVector2d(I.LocationCm.X, I.LocationCm.Y) * 0.01, I.Kind >= EOsdsVenueMesh::HaulerWhite ? 11.0 : I.Kind >= EOsdsVenueMesh::MotorhomeWhite ? 5.5 : I.Kind == EOsdsVenueMesh::TyreWall ? 1.5 : 3.0);
	}
	FOsdsRoadside Roadside;
	if (OsdsRoadsideData::ForTile(X.Data.Id, Roadside))
	{
		const FVector2d Corner(X.Data.Id.X, X.Data.Id.Y);
		for (const FOsdsRoadsideWay& W : Roadside.Barriers)
		{
			for (int32 i = 1; i < W.LonLat.Num(); ++i)
			{
				Things.Add({ (OsdsGeo::LonLatToTile(W.LonLat[i - 1].X, W.LonLat[i - 1].Y) - Corner) * X.Side, (OsdsGeo::LonLatToTile(W.LonLat[i].X, W.LonLat[i].Y) - Corner) * X.Side, 0.15 });
			}
		}
	}

	const TSharedRef<const OsdsTileDetail::FGroundPlan> Plan = OsdsTileDetail::GroundPlan(X);
	const FOsdsRoadNetwork& Roads = X.B.Roads;

	// ---- People: paved or not, off the road, the drawn ground on one plane with where they stand (no step, no kerb).
	constexpr double SnapM = 0.5, PersonRadiusM = 0.25, StepUpM = 0.07;
	TMap<FIntPoint, FGroundAt> Ground;
	auto GroundAt = [&](const FVector2d& P, double NearZ) -> const FGroundAt&
	{
		const FIntPoint Key(FMath::RoundToInt(P.X / SnapM), FMath::RoundToInt(P.Y / SnapM));
		if (const FGroundAt* Known = Ground.Find(Key)) return *Known;
		FGroundAt G;
		const FVector2d Q = FVector2d(Key) * SnapM;
		bool bRoad = false;
		if (Q.X > 0.5 && Q.Y > 0.5 && Q.X < X.Side - 0.5 && Q.Y < X.Side - 0.5 && !(X.IsWater && X.IsWater(Q)) && Roads.CanStandAt(Q, 0.6, false))
		{
			G.bFree = true;
			for (const FVector2d& D : { FVector2d(0.0, 0.0), FVector2d(0.55, 0.0), FVector2d(-0.55, 0.0), FVector2d(0.0, 0.55), FVector2d(0.0, -0.55) }) G.bFree &= !Plan->Walls().ContainsAtGround(Q + D);
			if (G.bFree) G.Z = static_cast<float>(X.B.StandingHeightAt(Q, NearZ, &bRoad));
			G.bFree &= !bRoad;
		}
		return Ground.Add(Key, G);
	};
	auto Person = [&](const FVector& FeetCm, const FVector2f& Back)
	{
		FOsdsBeingRoom R;
		const FVector2d Home(FeetCm.X * 0.01, FeetCm.Y * 0.01);
		const double Z = FeetCm.Z * 0.01;
		R.Slope = SlopeAt(X.B, Home, Z);
		R.Room = FRoom::Bake(To(Home), PersonM, 0.45, [&](const OsdsBeings::Vec& V)
		{
			const FVector2d P = From(V), D = P - Home;
			if (D.SizeSquared() < 0.01) return true;
			if (!Back.IsZero() && FVector2d::DotProduct(D, FVector2d(Back)) < -0.2) return false; // not through the fence in front
			const double Plane = Z + D.X * R.Slope.X + D.Y * R.Slope.Y;
			const FGroundAt& G = GroundAt(P, Plane);
			const FVector2d At = FVector2d(FMath::RoundToDouble(P.X / SnapM), FMath::RoundToDouble(P.Y / SnapM)) * SnapM - P; // from here to where it was asked
			return G.bFree && FMath::Abs(G.Z - Plane - At.X * R.Slope.X - At.Y * R.Slope.Y) < StepUpM + 0.02 * D.Size();
		});
		CutAll(R.Room, Things, PersonRadiusM, PersonM);
		return R;
	};
	const FOsdsPersonSpot* Before = nullptr;
	for (FOsdsPersonSpot& Q : X.B.PeopleSpots)
	{
		if (Q.bOnStand)
		{
			Q.Room.Room.Home = To(FVector2d(Q.LocationCm.X, Q.LocationCm.Y) * 0.01); // no way to go among the seats, and no car
			continue;
		}
		Q.Room = Person(Q.LocationCm, Q.Back);
		if (Q.PathCm.IsEmpty()) continue;
		// Several go round the same way: its rooms are made once.
		if (Before && Before->PathCm == Q.PathCm) { Q.PathRooms = Before->PathRooms; continue; }
		Before = &Q;
		Q.PathRooms.Reset(Q.PathCm.Num());
		for (const FVector3f& P : Q.PathCm) Q.PathRooms.Add(Person(FVector(P), FVector2f::ZeroVector));
	}

	// ---- Animals: open ground, no slope a cow would slip on, inside every fence line that is known.
	for (FOsdsAnimalSpot& A : X.B.Animals)
	{
		const FString& Kind = Catalogue[A.Entry].Kind;
		const bool bCow = OsdsLife::KindOf(Kind) == OsdsBeings::EKind::Cow;
		const double RadiusM = OsdsLife::RadiusM(Catalogue[A.Entry]), ReachM = bCow ? CowM : DogM;
		const FVector2d Home(A.LocationCm.X * 0.01, A.LocationCm.Y * 0.01);
		A.Room.Room = FRoom::Bake(To(Home), ReachM, bCow ? 1.25 : 0.6, [&](const OsdsBeings::Vec& V)
		{
			const FVector2d P = From(V);
			if (FVector2d::DistSquared(P, Home) < 0.01) return true;
			if (P.X < 2.0 || P.Y < 2.0 || P.X > X.Side - 2.0 || P.Y > X.Side - 2.0) return false;
			if (!Plan->MayStand(P, bCow ? 6.0 : 1.0, bCow ? OsdsTileDetail::FGroundPlan::OffPath : OsdsTileDetail::FGroundPlan::OnDrive)) return false;
			for (int32 k = 0; k < 4; ++k)
			{
				const double Turn = UE_DOUBLE_HALF_PI * k;
				if (Plan->Walls().Contains(P + FVector2d(FMath::Cos(Turn), FMath::Sin(Turn)) * (RadiusM + 0.3))) return false;
			}
			if (X.B.TerrainN <= 0) return true;
			const FVector2d G(X.B.TerrainHeightAt(P + FVector2d(0.7, 0.0)) - X.B.TerrainHeightAt(P - FVector2d(0.7, 0.0)), X.B.TerrainHeightAt(P + FVector2d(0.0, 0.7)) - X.B.TerrainHeightAt(P - FVector2d(0.0, 0.7)));
			return G.SizeSquared() < FMath::Square(1.4 * 0.28);
		});
		CutAll(A.Room.Room, Things, RadiusM, ReachM);
	}
	UE_LOG(LogTemp, Display, TEXT("OSDS tile %d,%d: free ground for %d people and %d animals in %.1f ms"), X.Data.Id.X, X.Data.Id.Y, X.B.PeopleSpots.Num(), X.B.Animals.Num(),
		(FPlatformTime::Seconds() - StartS) * 1000.0);
}

void OsdsBeingRooms::CutLate(FOsdsTileBuild& B)
{
	using namespace OsdsBeingRoomsPrivate;
	if (B.PeopleSpots.IsEmpty() && B.Animals.IsEmpty()) return;
	TArray<FThing> Things;
	for (const FVector& S : B.SignPointsCm) { const FVector2d P(S.X * 0.01, S.Y * 0.01); Things.Add({ P, P, 0.2 }); }
	for (const FOsdsParkedCar& Car : B.ParkedCars)
	{
		const FVector2d P(Car.LocationCm.X * 0.01, Car.LocationCm.Y * 0.01);
		const double A = FMath::DegreesToRadians(Car.YawDeg);
		const FVector2d D(FMath::Cos(A), FMath::Sin(A));
		Things.Add({ P - D * 1.6, P + D * 1.6, 1.05 });
	}
	for (FOsdsPersonSpot& Q : B.PeopleSpots)
	{
		if (Q.bOnStand) continue;
		CutAll(Q.Room.Room, Things, 0.25, OsdsBeingRooms::PersonM);
		for (FOsdsBeingRoom& R : Q.PathRooms) CutAll(R.Room, Things, 0.25, OsdsBeingRooms::PersonM);
	}
	for (FOsdsAnimalSpot& A : B.Animals) CutAll(A.Room.Room, Things, OsdsLife::RadiusM(OsdsCarlaCatalog::Entries()[A.Entry]), OsdsBeingRooms::CowM);
}

void OsdsBeingRooms::Settle(FOsdsTileBuild& B)
{
	using namespace OsdsBeingRoomsPrivate;
	if (B.PeopleSpots.IsEmpty()) return; // an animal takes its height from the ground when it is shown (OsdsLife)
	int32 Moved = 0;
	double Most = 0.0;
	auto Feet = [&](double Xcm, double Ycm, double Zcm, FOsdsBeingRoom* Room)
	{
		const FVector2d P(Xcm * 0.01, Ycm * 0.01);
		double Z = B.StandingHeightAt(P, Zcm * 0.01);
		if (Z - Zcm * 0.01 > 0.6) Z = B.TerrainHeightAt(P); // the top of a race track's wall (0.81 m and up), not ground: a watcher may be close to one
		const double By = Z - Zcm * 0.01;
		if (Room) Room->Slope = SlopeAt(B, P, Z);
		Moved += FMath::Abs(By) > 0.02;
		if (FMath::Abs(By) > FMath::Abs(Most)) Most = By;
		return Z * 100.0;
	};
	for (FOsdsPersonSpot& Q : B.PeopleSpots)
	{
		if (Q.bOnStand) continue; // on the stand's own steps
		Q.LocationCm.Z = Feet(Q.LocationCm.X, Q.LocationCm.Y, Q.LocationCm.Z, &Q.Room);
		for (int32 i = 0; i < Q.PathCm.Num(); ++i)
		{
			FVector3f& P = Q.PathCm[i];
			P.Z = static_cast<float>(Feet(P.X, P.Y, P.Z, Q.PathRooms.IsValidIndex(i) ? &Q.PathRooms[i] : nullptr));
		}
	}
	B.DropStandingIndex();
	if (Moved > 0) UE_LOG(LogTemp, Display, TEXT("OSDS tile %d,%d: feet back on the ground at %d places, %.0f cm at most"), B.Tile.X, B.Tile.Y, Moved, Most * 100.0);
}
