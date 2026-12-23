// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "World/OsdsLife.h"
#include "World/OsdsPeople.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTileDetail.h"

namespace OsdsPeopleTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;
	constexpr double SideM = 500.0;

	/** An avenue along y = 250 m between two double rows of towers 6 m behind its edge, crossed in the middle; bTown false: the same roads in empty country. */
	FOsdsTileData Place(bool bTown)
	{
		FOsdsTileData Data;
		Data.Id = FIntPoint(16816, 24357);
		Data.Grid = 4;
		Data.Heights.Init(180.0f, 25);
		FOsdsRoadRow& Avenue = Data.Roads.AddDefaulted_GetRef();
		Avenue.Class = TEXT("secondary"); Avenue.Name = TEXT("Test Avenue"); Avenue.WidthM = 14.0; Avenue.Points = { { 0.0, 0.5 }, { 1.0, 0.5 } };
		FOsdsRoadRow& Cross = Data.Roads.AddDefaulted_GetRef();
		Cross.Class = TEXT("minor"); Cross.Name = TEXT("Test Street"); Cross.WidthM = 9.0; Cross.Points = { { 0.5, 0.0 }, { 0.5, 1.0 } };
		for (int32 k = 0; k < (bTown ? 14 : 0); ++k)
		{
			const double X0 = 4.0 + 33.0 * k + (k >= 7 ? 34.0 : 0.0);
			for (const double Y0 : { 263.0, 303.0, 207.0, 167.0 })
			{
				FOsdsBuildingRow& Row = Data.Buildings.AddDefaulted_GetRef();
				Row.Ring = { FVector2d(X0, Y0) / SideM, FVector2d(X0 + 29.0, Y0) / SideM, FVector2d(X0 + 29.0, Y0 + 30.0) / SideM, FVector2d(X0, Y0 + 30.0) / SideM };
				Row.Centre = FVector2d(X0 + 14.5, Y0 + 15.0) / SideM;
				Row.HeightM = 40.0;
				Row.Use = TEXT("commercial");
				Data.BuildingCentres.Add(Row.Ring[0]);
				Data.BuildingFootprints.Add(Row.Ring);
			}
		}
		return Data;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPeopleRulesTest, "OSDS.World.People.Rules", OsdsPeopleTest::Flags)
bool FOsdsPeopleRulesTest::RunTest(const FString&)
{
	using namespace OsdsPeople;
	TestEqual(TEXT("all by day"), HourShare(13.0), 1.0);
	TestTrue(TEXT("fewer in the evening"), HourShare(21.5) > 0.0 && HourShare(21.5) < 1.0);
	for (const double H : { 23.0, 23.9, 0.0, 3.0, 5.9, 24.0 }) TestEqual(TEXT("none late at night"), HourShare(H), 0.0);
	TestEqual(TEXT("dry"), RainShare(0.0), 1.0);
	TestTrue(TEXT("fewer in rain, fewer still in more"), RainShare(1.5) < 1.0 && RainShare(4.0) < RainShare(1.5) && RainShare(4.0) > 0.0);
	TestEqual(TEXT("none in heavy rain"), RainShare(10.0), 0.0);
	for (const TCHAR* Quiet : { TEXT("rural"), TEXT("highway"), TEXT("suburb"), TEXT("park"), TEXT("race_venue"), TEXT("") }) TestEqual(Quiet, PlaceShare(Quiet), 0.0);
	TestTrue(TEXT("downtown is the busiest"), PlaceShare(TEXT("downtown")) > PlaceShare(TEXT("main_street")) && PlaceShare(TEXT("main_street")) > PlaceShare(TEXT("strip")));
	// A car that passes in its lane, 2.8 m from the person, leaves him; one that comes at him takes him away.
	const FVector2d Person(10.0, 2.8);
	TestFalse(TEXT("passing"), InCarReach(Person, FVector2d(0.0, 0.0), FVector2d(20.0, 0.0)));
	TestTrue(TEXT("onto the walk"), InCarReach(Person, FVector2d(0.0, 0.0), FVector2d(20.0, 5.0)));
	TestTrue(TEXT("beside him, at rest"), InCarReach(Person, FVector2d(10.0, 1.0), FVector2d::ZeroVector));
	TestFalse(TEXT("nobody comes up in view near by"), MayAppear(20.0, true, false));
	TestTrue(TEXT("far off, behind, or at a start"), MayAppear(60.0, true, false) && MayAppear(20.0, false, false) && MayAppear(20.0, true, true));
	TestFalse(TEXT("nor past the last distance"), MayAppear(DrawM + 1.0, false, true));
	TestTrue(TEXT("few"), MaxStreet + MaxVenue <= 150 && MaxNear <= 16 && MaxWalkers <= MaxStreet);
	TArray<FString> Files;
	IFileManager::Get().FindFiles(Files, *FPaths::Combine(FPaths::ProjectDir(), TEXT("data/art/people/*.person")), true, false);
	TestEqual(TEXT("the people's files"), Files.Num(), 11);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLifeJoinTest, "OSDS.World.Beings.Joined", OsdsPeopleTest::Flags)
bool FOsdsLifeJoinTest::RunTest(const FString&)
{
	TestTrue(TEXT("the brain is on"), OsdsLife::IsBrainOn());
	TestTrue(TEXT("cows and dogs are alive"), OsdsLife::IsAnimal(TEXT("pasture_cow")) && OsdsLife::IsAnimal(TEXT("yard_dog")));
	TestFalse(TEXT("a bench is not"), OsdsLife::IsAnimal(TEXT("bench")));
	// A loop that changes its speed goes on from where it is.
	double Worst = 0.0;
	for (const double Now : { 0.0, 12.34, 3601.7 })
	{
		for (const double Rate : { 0.0, 0.4, 1.3, 3.5 })
		{
			const double Phase = FMath::Frac(Now * Rate + OsdsLife::LoopStart(0.62, Rate, Now));
			Worst = FMath::Max(Worst, FMath::Abs(Phase - 0.62));
		}
	}
	TestTrue(TEXT("no jump in the legs"), Worst < 0.001);
	// It leans the way it goes: forward and to the right.
	OsdsBeings::FLook L;
	L.Lean = 0.1f;
	const FVector Ahead = OsdsLife::Turned(L).RotateVector(FVector::UpVector);
	L.MoveYaw = UE_HALF_PI;
	const FVector Right = OsdsLife::Turned(L).RotateVector(FVector::UpVector);
	TestTrue(TEXT("leans ahead"), Ahead.X > 0.05 && FMath::Abs(Ahead.Y) < 0.01);
	TestTrue(TEXT("leans to the right"), Right.Y > 0.05 && FMath::Abs(Right.X) < 0.01);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPeoplePlacesTest, "OSDS.World.People.Places", OsdsPeopleTest::Flags)
bool FOsdsPeoplePlacesTest::RunTest(const FString&)
{
	using namespace OsdsPeopleTest;
	TestEqual(TEXT("nobody in empty country"), OsdsTileBuilder::Build(Place(false), SideM)->PeopleSpots.Num(), 0);
	const FOsdsTileData Data = Place(true);
	const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, SideM);
	int32 OnRoad = 0, InWall = 0, OffGround = 0, OffDrawn = 0, Standing = 0, Points = 0;
	double WorstFeetM = 0.0;
	// The highest face drawn near the feet, read from the meshes themselves and not from the lookup that placed them.
	auto DrawnAt = [&](const FVector& Cm)
	{
		double Top = -1.0e9;
		for (const EOsdsTileLayer Layer : { EOsdsTileLayer::Terrain, EOsdsTileLayer::Asphalt, EOsdsTileLayer::Concrete })
		{
			const FOsdsMeshData& M = B->Layer(Layer);
			for (int32 t = 0; t + 2 < M.Indices.Num(); t += 3)
			{
				const FVector A = M.Positions[M.Indices[t]], E = M.Positions[M.Indices[t + 1]] - A, F = M.Positions[M.Indices[t + 2]] - A;
				const double Px = Cm.X - A.X, Py = Cm.Y - A.Y;
				if (M.Normals[M.Indices[t]].Z < 0.5 || FMath::Max(FMath::Abs(Px), FMath::Abs(Py)) > 3000.0) continue;
				const double Det = E.X * F.Y - E.Y * F.X;
				if (FMath::Abs(Det) < 1.0e-3) continue;
				const double U = (Px * F.Y - Py * F.X) / Det, V = (E.X * Py - E.Y * Px) / Det, Z = A.Z + U * E.Z + V * F.Z;
				if (U >= -1.0e-4 && V >= -1.0e-4 && U + V <= 1.0001 && FMath::Abs(Z - Cm.Z) < 150.0) Top = FMath::Max(Top, Z);
			}
		}
		return Top;
	};
	auto Check = [&](const FVector& Cm)
	{
		const FVector2d P(Cm.X * 0.01, Cm.Y * 0.01);
		FOsdsRoadHit Hit;
		++Points;
		OnRoad += B->Roads.FindCarriageway(P, Hit, INDEX_NONE, 1.0);
		InWall += OsdsTileDetail::IsInsideBuilding(Data, SideM, P);
		OffGround += FMath::Abs(B->StandingHeightAt(P, Cm.Z * 0.01) - Cm.Z * 0.01) > 0.15;
		const double Off = DrawnAt(Cm) - Cm.Z;
		OffDrawn += FMath::Abs(Off) > 5.0;
		if (FMath::Abs(Off) > FMath::Abs(WorstFeetM) * 100.0) WorstFeetM = Off * 0.01;
	};
	for (const FOsdsPersonSpot& Q : B->PeopleSpots)
	{
		Check(Q.LocationCm);
		for (const FVector3f& P : Q.PathCm) Check(FVector(P));
		Standing += Q.PathCm.IsEmpty();
		TestTrue(TEXT("a street's place"), Q.Kind == EOsdsPersonSpot::Street && Q.Share > 0.f && Q.Rank < 1.f);
	}
	// Where they may go when a car comes: never onto the road, into a wall or off the tile.
	int32 Free = 0, RoomOnRoad = 0, RoomInWall = 0, RoomOff = 0;
	auto Look = [&](const FOsdsBeingRoom& R)
	{
		for (int32 i = 0; i < 24; ++i)
		{
			for (double M = 0.5; M < 5.0; M += 0.5)
			{
				const OsdsBeings::Vec Q = R.Room.Home + OsdsBeings::Heading(UE_DOUBLE_TWO_PI * i / 24.0) * M;
				if (!R.Room.Has(Q)) break;
				const FVector2d P(Q.X, Q.Y);
				FOsdsRoadHit Hit;
				++Free;
				RoomOnRoad += B->Roads.FindCarriageway(P, Hit, INDEX_NONE, 0.0);
				RoomInWall += OsdsTileDetail::IsInsideBuilding(Data, SideM, P);
				RoomOff += P.X < 0.0 || P.Y < 0.0 || P.X > SideM || P.Y > SideM;
			}
		}
	};
	for (const FOsdsPersonSpot& Q : B->PeopleSpots)
	{
		Look(Q.Room);
		for (const FOsdsBeingRoom& R : Q.PathRooms) Look(R);
		TestEqual(TEXT("a walker has ground at every point of his way"), Q.PathRooms.Num(), Q.PathCm.Num());
		TestTrue(TEXT("round the place itself"), FMath::Abs(Q.Room.Room.Home.X - Q.LocationCm.X * 0.01) < 0.01 && FMath::Abs(Q.Room.Room.Home.Y - Q.LocationCm.Y * 0.01) < 0.01);
	}
	TestEqual(TEXT("no free ground on a road"), RoomOnRoad, 0);
	TestEqual(TEXT("no free ground in a wall"), RoomInWall, 0);
	TestEqual(TEXT("no free ground off the tile"), RoomOff, 0);
	if (B->PeopleSpots.Num() > 0) TestTrue(TEXT("they have somewhere to go"), Free > 4 * B->PeopleSpots.Num());
	AddInfo(FString::Printf(TEXT("%d places, %d of them for people who stand"), B->PeopleSpots.Num(), Standing));
	TestEqual(TEXT("none on a road"), OnRoad, 0);
	TestEqual(TEXT("none in a wall"), InWall, 0);
	TestEqual(TEXT("feet on the ground"), OffGround, 0);
	TestEqual(TEXT("feet within 5 cm of the ground as drawn"), OffDrawn, 0);
	AddInfo(FString::Printf(TEXT("%d points; the drawn ground is at most %.3f m from the feet"), Points, WorstFeetM));
	TestTrue(TEXT("within the caps"), Standing <= OsdsPeople::MaxStreetSpots + 1 && B->PeopleSpots.Num() - Standing <= OsdsPeople::MaxWalkSpots);
	if (Points == 0) AddWarning(TEXT("no cell context in this build: no walk had people to check"));
	return true;
}

#endif
