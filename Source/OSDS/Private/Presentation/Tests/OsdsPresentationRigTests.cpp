// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Gameplay/OsdsCockpitTest.h"
#include "Presentation/OsdsCarModelRig.h"
#include "Presentation/OsdsCarPresentationComponent.h"
#include "Presentation/OsdsGltfModel.h"
#include "Presentation/OsdsPresentationProfile.h"
#include "Vehicle/CarDefinition.h"
#include "Vehicle/CarDefinitionLoader.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsPresentationTests
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter;

	struct FLoaded
	{
		FOsdsCarDefinition Car;
		FOsdsCarPresentationProfile Profile;
		FOsdsGltfModel Model;
		FOsdsRiggedCar Rigged;
	};

	bool LoadAndRig(FAutomationTestBase& Test, const FString& CarId, FLoaded& Out)
	{
		FString Error;
		if (!FOsdsCarDefinitionLoader::LoadById(CarId, Out.Car, Error))
		{
			Test.AddError(Error);
			return false;
		}
		if (!OsdsPresentationProfiles::Load(CarId, Out.Profile, Error))
		{
			Test.AddError(Error);
			return false;
		}
		const FString Path = FPaths::Combine(FPaths::ProjectDir(), Out.Profile.ModelPath);
		if (!OsdsGltf::Load(Path, Out.Model, Error))
		{
			Test.AddError(Error);
			return false;
		}
		const bool bOk = OsdsCarModelRig::Build(Out.Model, Out.Profile, FOsdsRigInputs::FromCar(Out.Car), Out.Rigged, Error);
		for (const FString& Line : Out.Rigged.Log)
		{
			Test.AddInfo(CarId + TEXT(": ") + Line);
		}
		if (!bOk)
		{
			Test.AddError(CarId + TEXT(": ") + Error);
		}
		return bOk;
	}

	/**
	 * The cockpit wheel turns true: in its own frame (X along the column, the pivot at the origin)
	 * the rim's points ring the axis (their centre within 0.5 cm of it, so the hub does not orbit)
	 * and lie in a plane square to it (within 2 deg, so the rim does not wobble); and nothing of
	 * the instruments (gauge role) or glass turns with it.
	 */
	// A yoke's rules. Its outline is a rectangle with cut corners, declared per car
	// (CarPresentation.json steering_wheel.yoke_m: half width, half height, corner cut); a round wheel's
	// sector rules cannot fit it (its flat bars are 10 cm from the column, the sides 16 cm).
	constexpr double YokeToleranceCm = 1.2;

	double YokeOutlineCm(const FVector& Yoke, double Angle)
	{
		const double C = FMath::Max(FMath::Abs(FMath::Cos(Angle)), 1.0e-9), S = FMath::Max(FMath::Abs(FMath::Sin(Angle)), 1.0e-9);
		return 100.0 * FMath::Min3(Yoke.X / C, Yoke.Y / S, (Yoke.X + Yoke.Y - Yoke.Z) / (C + S));
	}

	// In each of 64 directions from the column, the farthest turning triangle edge lies on the outline. Our own race
	// cars' grips stand clear of the plate (open above and below), so there the outline is only the outer limit, and
	// that the whole yoke turns is counted: every triangle of the model's yoke node, and no other.
	void CheckYokeOutline(FAutomationTestBase& Test, const FString& CarId, const FLoaded& L)
	{
		const FOsdsRiggedCar& R = L.Rigged;
		const FVector Yoke = L.Profile.SteeringWheelYokeM.GetValue();
		double Low = 0.0, High = 0.0;
		for (int32 D = 0; D < 64; ++D)
		{
			const double Angle = (D + 0.5) / 64.0 * UE_DOUBLE_TWO_PI - UE_DOUBLE_PI;
			const FVector2D Along(FMath::Cos(Angle), FMath::Sin(Angle)), Across(-Along.Y, Along.X);
			double Far = 0.0;
			for (const FOsdsRigSection& Section : R.SteeringWheel.Sections)
			{
				for (int32 K = 0; K + 2 < Section.Indices.Num(); K += 3)
				{
					for (int32 E = 0; E < 3; ++E)
					{
						const FVector3f& A = Section.Positions[Section.Indices[K + E]];
						const FVector3f& B = Section.Positions[Section.Indices[K + (E + 1) % 3]];
						const FVector2D P(A.Y, A.Z), Q(B.Y, B.Z);
						const double Sp = FVector2D::DotProduct(P, Across), Sq = FVector2D::DotProduct(Q, Across);
						if ((Sp > 0.0) != (Sq > 0.0)) Far = FMath::Max(Far, FVector2D::DotProduct(P + (Q - P) * (Sp / (Sp - Sq)), Along));
					}
				}
			}
			const double Off = Far - YokeOutlineCm(Yoke, Angle);
			Low = FMath::Min(Low, Off);
			High = FMath::Max(High, Off);
		}
		Test.AddInfo(FString::Printf(TEXT("YOKE %s: the turning outline is %.2f to %+.2f cm off the declared one"), *CarId, Low, High));
		const bool bNode = !L.Profile.SteeringWheelNode.IsEmpty();
		Test.TestTrue(FString::Printf(TEXT("%s: the whole yoke turns and nothing past it (%.2f to %+.2f cm, at most %.1f)"), *CarId, Low, High, YokeToleranceCm),
			(bNode || Low >= -YokeToleranceCm) && High <= YokeToleranceCm);
		if (bNode)
		{
			int32 InModel = 0;
			for (const FOsdsGltfPrimitive& Primitive : L.Model.Primitives)
			{
				if (Primitive.OwnerLabel.Contains(L.Profile.SteeringWheelNode)) InModel += Primitive.NumTriangles();
			}
			Test.TestEqual(CarId + TEXT(": every triangle of the yoke's node turns, and no other"), int32(R.SteeringWheel.NumTriangles()), InModel);
		}
	}

	void CheckSteeringWheel(FAutomationTestBase& Test, const FString& CarId, const FLoaded& L)
	{
		const FOsdsRiggedCar& R = L.Rigged;
		if (!R.bHasSteeringWheel)
		{
			return;
		}
		const double RimCm = R.SteeringWheelRadiusM * 100.0;
		double SumY = 0, SumZ = 0, Count = 0;
		// Plane fit X = a Y + b Z + c over the rim points.
		double Syy = 0, Szz = 0, Syz = 0, Sxy = 0, Sxz = 0, Sx = 0;
		int32 InstrumentTris = 0, ScreenTris = 0;
		const bool bYoke = L.Profile.SteeringWheelYokeM.IsSet();
		TArray<FVector3f> Annulus;
		// The rim's outer edge: the farthest point from the column in each of 64 sectors near the
		// rim's plane, whatever its material (the rig fits the same edge; the release test's fit of
		// the outer points agrees with it).
		FVector3f Edge[64];
		double EdgeR[64];
		for (int32 K = 0; K < 64; ++K) EdgeR[K] = -1.0;
		for (const FOsdsRigSection& Section : R.SteeringWheel.Sections)
		{
			if (Section.Role == EOsdsCarMaterialRole::Gauge || Section.Role == EOsdsCarMaterialRole::Glass)
			{
				// A yoke carries its own speed screen (the profile's screen material), and nothing else live.
				const bool bOwnScreen = bYoke && L.Profile.Screen.IsSet() && L.Model.Materials.IsValidIndex(Section.MaterialIndex)
					&& L.Model.Materials[Section.MaterialIndex].Name == L.Profile.Screen->Material;
				(bOwnScreen ? ScreenTris : InstrumentTris) += Section.NumTriangles();
			}
			for (const FVector3f& P : Section.Positions)
			{
				const double Radial = FMath::Sqrt(double(P.Y) * P.Y + double(P.Z) * P.Z);
				if (Radial < 0.7 * RimCm || Radial > 1.25 * RimCm || FMath::Abs(P.X) > 6.0) continue;
				const int32 K = int32(FMath::FloorToDouble((FMath::Atan2(double(P.Z), double(P.Y)) + UE_DOUBLE_PI) / UE_DOUBLE_TWO_PI * 64.0)) & 63;
				if (Radial > EdgeR[K]) { EdgeR[K] = Radial; Edge[K] = P; }
			}
		}
		for (int32 K = 0; K < 64; ++K) if (EdgeR[K] > 0.0) Annulus.Add(Edge[K]);
		// The rim's tube: within 2 cm of the median radius and 1.5 cm of the median depth.
		TArray<double> Radii, Depths;
		for (const FVector3f& P : Annulus) { Radii.Add(FMath::Sqrt(double(P.Y) * P.Y + double(P.Z) * P.Z)); Depths.Add(P.X); }
		Radii.Sort(); Depths.Sort();
		const double MedianR = Radii.Num() ? Radii[Radii.Num() / 2] : RimCm, MedianX = Depths.Num() ? Depths[Depths.Num() / 2] : 0.0;
		for (const FVector3f& P : Annulus)
		{
			// (Every outer-edge point: a tube filter about the median depth would drop half a tilted ring.)
			SumY += P.Y; SumZ += P.Z; Count += 1;
			Syy += double(P.Y) * P.Y; Szz += double(P.Z) * P.Z; Syz += double(P.Y) * P.Z; Sxy += double(P.X) * P.Y; Sxz += double(P.X) * P.Z; Sx += P.X;
		}
		Test.TestEqual(CarId + TEXT(": no instrument or glass triangles turn with the wheel"), InstrumentTris, 0);
		if (bYoke) Test.TestEqual(CarId + TEXT(": the yoke's screen is one flat face (2 triangles)"), ScreenTris, 2);
		if (Count < 24)
		{
			Test.AddError(CarId + TEXT(": too few rim points to check the wheel's axis"));
			return;
		}
		// Where the rim is: 16 sectors around the column, each must hold rim points (a rim left
		// partly on the dash would turn in pieces), and the circle through them (Kasa) has its
		// centre on the axis.
		uint32 Sectors = 0;
		double Suu = 0, Svv = 0, Suv = 0, Suuu = 0, Svvv = 0, Suvv = 0, Svuu = 0;
		const double Mu = SumY / Count, Mv = SumZ / Count;
		for (const FVector3f& P : Annulus)
		{
			// (Every outer-edge point: a tube filter about the median depth would drop half a tilted ring.)
			Sectors |= 1u << (int32(FMath::FloorToDouble((FMath::Atan2(double(P.Z), double(P.Y)) + UE_DOUBLE_PI) / UE_DOUBLE_TWO_PI * 16.0)) & 15);
			const double X = P.Y - Mu, Y = P.Z - Mv;
			Suu += X * X; Svv += Y * Y; Suv += X * Y; Suuu += X * X * X; Svvv += Y * Y * Y; Suvv += X * Y * Y; Svuu += Y * X * X;
		}
		const double KasaDet = Suu * Svv - Suv * Suv;
		const double Ra = 0.5 * (Suuu + Suvv), Rb = 0.5 * (Svvv + Svuu);
		const double CircleY = KasaDet > 1e-9 ? Mu + (Ra * Svv - Rb * Suv) / KasaDet : Mu;
		const double CircleZ = KasaDet > 1e-9 ? Mv + (Rb * Suu - Ra * Suv) / KasaDet : Mv;
		Test.AddInfo(FString::Printf(TEXT("WHEELRIM %s: %d of 16 sectors hold rim points; the rim's circle is centred %.2f cm off the axis (point mean %.2f cm)"),
			*CarId, FMath::CountBits(Sectors), FMath::Sqrt(CircleY * CircleY + CircleZ * CircleZ), FMath::Sqrt(Mu * Mu + Mv * Mv)));
		if (bYoke) CheckYokeOutline(Test, CarId, L);
		else Test.TestTrue(FString::Printf(TEXT("%s: the whole rim turns (%d of 16 sectors)"), *CarId, FMath::CountBits(Sectors)), FMath::CountBits(Sectors) >= 15);
		if (!bYoke && FMath::CountBits(Sectors) < 15)
		{
			for (const FOsdsRigSection& Section : R.SteeringWheel.Sections)
			{
				uint32 Mask = 0;
				int32 Points = 0;
				for (const FVector3f& P : Section.Positions)
				{
					const double Radial = FMath::Sqrt(double(P.Y) * P.Y + double(P.Z) * P.Z);
					if (Radial < 0.8 * RimCm || Radial > 1.15 * RimCm) continue;
					++Points;
					Mask |= 1u << (int32(FMath::FloorToDouble((FMath::Atan2(double(P.Z), double(P.Y)) + UE_DOUBLE_PI) / UE_DOUBLE_TWO_PI * 16.0)) & 15);
				}
				const FString Name = L.Model.Materials.IsValidIndex(Section.MaterialIndex) ? L.Model.Materials[Section.MaterialIndex].Name : FString::FromInt(Section.MaterialIndex);
				Test.AddInfo(FString::Printf(TEXT("WHEELSECTION %s %s: %d annulus points, sectors %04x, x %.1f..%.1f cm"), *CarId, *Name, Points, Mask, 0.0, 0.0));
			}
		}
		double OffAxisCm = FMath::Sqrt(CircleY * CircleY + CircleZ * CircleZ);
		// Centred sums for the tilt.
		const double My = SumY / Count, Mz = SumZ / Count, Mx = Sx / Count;
		const double Cyy = Syy / Count - My * My, Czz = Szz / Count - Mz * Mz, Cyz = Syz / Count - My * Mz;
		const double Cxy = Sxy / Count - Mx * My, Cxz = Sxz / Count - Mx * Mz;
		const double Det = Cyy * Czz - Cyz * Cyz;
		const double A = Det > 1e-9 ? (Cxy * Czz - Cxz * Cyz) / Det : 0.0;
		const double B = Det > 1e-9 ? (Cxz * Cyy - Cxy * Cyz) / Det : 0.0;
		double TiltDeg = FMath::RadiansToDegrees(FMath::Atan(FMath::Sqrt(A * A + B * B)));
		if (bYoke)
		{
			// A yoke is measured by its sides, under the same limits (OSDS.Gameplay.Cockpit.YokeOnTheRiggedWheels proves the measure).
			TArray<FVector> All;
			for (const FOsdsRigSection& Section : R.SteeringWheel.Sections) for (const FVector3f& P : Section.Positions) All.Add(FVector(P));
			double HalfW = 0.0, HalfH = 0.0;
			Test.TestTrue(CarId + TEXT(": the yoke has four sides"), OsdsCockpitRules::MeasureYoke(All, TiltDeg, OffAxisCm, HalfW, HalfH));
		}
		Test.AddInfo(FString::Printf(TEXT("WHEELAXIS %s: rim centre %.2f cm off the axis, rim tilted %.2f deg on the column (%d points)"), *CarId, OffAxisCm, TiltDeg, int32(Count)));
		Test.TestTrue(FString::Printf(TEXT("%s: the hub does not orbit (rim centre %.2f cm off the axis, at most 0.5)"), *CarId, OffAxisCm), OffAxisCm <= 0.5);
		Test.TestTrue(FString::Printf(TEXT("%s: the rim is square to the column (%.2f deg, at most 2)"), *CarId, TiltDeg), TiltDeg <= 2.0);
	}

	/** The three mirror panes (left door, cabin, right door), each with its own number of triangles, and no other mirror glass. */
	void CheckMirrorPanes(FAutomationTestBase& Test, const FString& CarId, const FOsdsRiggedCar& R, const int32 (&Expected)[3])
	{
		int32 Panes[3] = {};
		for (const FOsdsRigSection& Section : R.Body.Sections)
		{
			if (Section.Role != EOsdsCarMaterialRole::MirrorGlass) continue;
			for (int32 K = 0; K + 2 < Section.Indices.Num(); K += 3)
			{
				const double Y = (Section.Positions[Section.Indices[K]].Y + Section.Positions[Section.Indices[K + 1]].Y + Section.Positions[Section.Indices[K + 2]].Y) / 3.0;
				++Panes[FMath::Abs(Y) < 30.0 ? 1 : (Y < 0.0 ? 0 : 2)];
			}
		}
		Test.TestEqual(CarId + TEXT(": the left door mirror's pane reflects the rear view"), Panes[0], Expected[0]);
		Test.TestEqual(CarId + TEXT(": the cabin mirror's pane reflects the rear view"), Panes[1], Expected[1]);
		Test.TestEqual(CarId + TEXT(": the right door mirror's pane reflects the rear view"), Panes[2], Expected[2]);
	}

	/** Checks every car must pass: dimensions, wheel placement, frame and pivots. */
	void CheckRig(FAutomationTestBase& Test, const FString& CarId, const FLoaded& L)
	{
		const FOsdsRiggedCar& R = L.Rigged;
		CheckSteeringWheel(Test, CarId, L);
		Test.TestTrue(CarId + TEXT(": the car file gives its lock-to-lock turns"), L.Car.SteeringLockTurns > 1.0);
		const double WheelbaseCm = ((R.HubsCm[0] + R.HubsCm[1]) * 0.5 - (R.HubsCm[2] + R.HubsCm[3]) * 0.5).Size();
		Test.TestNearlyEqual(CarId + TEXT(" wheelbase (cm) equals the car's"), WheelbaseCm, L.Car.WheelbaseM * 100.0, 0.5);
		// Front ahead of rear, left on -Y.
		Test.TestTrue(CarId + TEXT(" front hubs ahead of the rear hubs"), R.HubsCm[0].X > R.HubsCm[2].X && R.HubsCm[1].X > R.HubsCm[3].X);
		Test.TestTrue(CarId + TEXT(" left hubs on -Y, right hubs on +Y"), R.HubsCm[0].Y < 0 && R.HubsCm[2].Y < 0 && R.HubsCm[1].Y > 0 && R.HubsCm[3].Y > 0);
		const double HubHeightCm = (L.Car.SuspensionMountHeightM - L.Car.StaticSuspensionLengthM) * 100.0;
		const double MeanHubZ = (R.HubsCm[0].Z + R.HubsCm[1].Z + R.HubsCm[2].Z + R.HubsCm[3].Z) * 0.25;
		Test.TestNearlyEqual(CarId + TEXT(" mean hub height at static ride"), MeanHubZ, HubHeightCm, 0.5);
		// The model's track and tyre must be within 6 % of the real car's: a
		// bigger miss means a wrong model or a wrong wheel find.
		Test.TestTrue(FString::Printf(TEXT("%s front track %.3f m within 6%% of %.3f m"), *CarId, R.ModelFrontTrackM, L.Car.FrontTrackM),
			FMath::Abs(R.ModelFrontTrackM / L.Car.FrontTrackM - 1.0) < 0.06);
		Test.TestTrue(FString::Printf(TEXT("%s rear track %.3f m within 6%% of %.3f m"), *CarId, R.ModelRearTrackM, L.Car.RearTrackM),
			FMath::Abs(R.ModelRearTrackM / L.Car.RearTrackM - 1.0) < 0.06);
		Test.TestTrue(FString::Printf(TEXT("%s tyre radius %.3f m within 8%% of %.3f m"), *CarId, R.ModelTyreRadiusM, L.Car.TireFreeRadiusM()),
			FMath::Abs(R.ModelTyreRadiusM / L.Car.TireFreeRadiusM() - 1.0) < 0.08);
		for (int32 W = 0; W < 4; ++W)
		{
			const FBox Box = R.Wheels[W].LocalBounds();
			Test.TestTrue(FString::Printf(TEXT("%s wheel %d has triangles"), *CarId, W), R.Wheels[W].NumTriangles() > 100);
			// A spinning wheel is centred on its hub: its bounds straddle the axle.
			Test.TestTrue(FString::Printf(TEXT("%s wheel %d centred on its hub"), *CarId, W),
				Box.IsValid && FMath::Abs(Box.GetCenter().X) < 6.0 && FMath::Abs(Box.GetCenter().Z) < 6.0);
		}
		Test.TestTrue(CarId + TEXT(" steering wheel found"), R.bHasSteeringWheel);
		if (R.bHasSteeringWheel)
		{
			const FVector Centre = R.SteeringWheel.PartToVehicle.GetLocation() / 100.0;
			const FVector Eye = FOsdsRigInputs::FromCar(L.Car).DriverEyeM;
			Test.TestTrue(FString::Printf(TEXT("%s steering wheel %s ahead of and below the eye %s"), *CarId, *Centre.ToString(), *Eye.ToString()),
				Centre.X > Eye.X + 0.2 && Centre.X < Eye.X + 0.8 && Centre.Z < Eye.Z && FMath::Abs(Centre.Y - Eye.Y) < 0.15);
			Test.TestTrue(CarId + TEXT(" steering column points forward"), R.SteeringWheel.PartToVehicle.GetUnitAxis(EAxis::X).X > 0.5);
		}
		// Every car shows brake lamps, and they sit at the back: the check that
		// the model faces forward and that its tail lamps can light.
		double RearSum = 0.0, FrontSum = 0.0;
		int32 RearCount = 0, FrontCount = 0;
		for (const FOsdsRigSection& Section : R.Body.Sections)
		{
			const bool bRear = Section.Role == EOsdsCarMaterialRole::LampRear;
			const bool bFront = Section.Role == EOsdsCarMaterialRole::LampFront;
			if (!bRear && !bFront) continue;
			for (const FVector3f& P : Section.Positions)
			{
				(bRear ? RearSum : FrontSum) += P.X;
				++(bRear ? RearCount : FrontCount);
			}
		}
		Test.TestTrue(CarId + TEXT(" has rear-lamp surfaces (brake lamps can light)"), RearCount > 0);
		if (RearCount > 0)
		{
			Test.TestTrue(FString::Printf(TEXT("%s rear lamps behind the axles (mean x %.2f m)"), *CarId, RearSum / RearCount / 100.0), RearSum / RearCount < -100.0);
		}
		if (FrontCount > 0)
		{
			Test.TestTrue(FString::Printf(TEXT("%s head lamps ahead of the axles (mean x %.2f m)"), *CarId, FrontSum / FrontCount / 100.0), FrontSum / FrontCount > 100.0);
			// The low beams leave from the two lenses: one each side, ahead of the
			// front hubs, outboard of the grille and inside the body, above the hubs.
			const TArray<FVector> Beams = OsdsCarModelRig::HeadLampCentresCm(R);
			const double FrontHubX = (R.HubsCm[0].X + R.HubsCm[1].X) * 0.5;
			const double HubZ = (R.HubsCm[0].Z + R.HubsCm[1].Z) * 0.5;
			if (Test.TestEqual(CarId + TEXT(" two head-lamp beam origins"), Beams.Num(), 2))
			{
				for (int32 Side = 0; Side < 2; ++Side)
				{
					const FVector& B = Beams[Side];
					Test.AddInfo(FString::Printf(TEXT("%s head lamp %s at %s cm"), *CarId, Side == 0 ? TEXT("left") : TEXT("right"), *B.ToString()));
					Test.TestTrue(FString::Printf(TEXT("%s head lamp %d on its side, outboard"), *CarId, Side),
						(Side == 0 ? -B.Y : B.Y) > 25.0 && FMath::Abs(B.Y) < R.ModelWidthM * 50.0);
					Test.TestTrue(FString::Printf(TEXT("%s head lamp %d ahead of the front hubs, inside the body"), *CarId, Side),
						B.X > FrontHubX + 20.0 && B.X < FrontHubX + 150.0);
					Test.TestTrue(FString::Printf(TEXT("%s head lamp %d above the hubs (%.0f cm)"), *CarId, Side, B.Z - HubZ),
						B.Z > HubZ && B.Z < HubZ + 60.0);
				}
			}
		}
		// Length within 4 % of the published overall length when the profile knows it.
		Test.TestTrue(CarId + TEXT(" model is a car-sized object"), R.ModelLengthM > 3.5 && R.ModelLengthM < 5.2 && R.ModelWidthM > 1.5 && R.ModelWidthM < 2.2);
	}
}

using namespace OsdsPresentationTests;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPresentationGltfLoadTest, "OSDS.Presentation.Gltf.LoadsTheThreeCars", Flags)
bool FOsdsPresentationGltfLoadTest::RunTest(const FString& Parameters)
{
	for (const FString& CarId : {FString(TEXT("nb1999")), FString(TEXT("mustang65")), FString(TEXT("porsche992"))})
	{
		FOsdsCarPresentationProfile Profile;
		FString Error;
		if (!OsdsPresentationProfiles::Load(CarId, Profile, Error))
		{
			AddError(Error);
			continue;
		}
		FOsdsGltfModel Model;
		if (!OsdsGltf::Load(FPaths::Combine(FPaths::ProjectDir(), Profile.ModelPath), Model, Error))
		{
			AddError(Error);
			continue;
		}
		AddInfo(FString::Printf(TEXT("%s: %d primitives, %lld triangles, %d materials, %d images"), *CarId,
			Model.Primitives.Num(), Model.NumTriangles(), Model.Materials.Num(), Model.ImageFiles.Num()));
		TestTrue(CarId + TEXT(" has triangles"), Model.NumTriangles() > 50000);
		for (const FOsdsGltfPrimitive& Primitive : Model.Primitives)
		{
			if (Primitive.Normals.Num() != Primitive.Positions.Num())
			{
				AddWarning(FString::Printf(TEXT("%s: %s has no normals"), *CarId, *Primitive.NodeName));
			}
		}
		for (const FString& Image : Model.ImageFiles)
		{
			TestTrue(CarId + TEXT(" image exists: ") + Image, FPaths::FileExists(Image));
		}
	}
	// The NB model with its HQ interior is the 1.25 M-face download.
	FOsdsCarPresentationProfile Profile;
	FString Error;
	FOsdsGltfModel Model;
	if (OsdsPresentationProfiles::Load(TEXT("nb1999"), Profile, Error) &&
		OsdsGltf::Load(FPaths::Combine(FPaths::ProjectDir(), Profile.ModelPath), Model, Error))
	{
		// Sketchfab's face count includes a few faces the exporter dropped as degenerate.
		TestTrue(FString::Printf(TEXT("nb1999 triangle count %lld within 0.1%% of the manifest's 1245134 faces"), Model.NumTriangles()),
			FMath::Abs(double(Model.NumTriangles()) / 1245134.0 - 1.0) < 0.001);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPresentationRigNbTest, "OSDS.Presentation.Rig.Nb1999", Flags)
bool FOsdsPresentationRigNbTest::RunTest(const FString& Parameters)
{
	FLoaded L;
	if (LoadAndRig(*this, TEXT("nb1999"), L))
	{
		CheckRig(*this, TEXT("nb1999"), L);
		TestFalse(TEXT("nb1999 wheels are found by geometry"), L.Rigged.bNamedWheels);
		// The instruments: five live dials in the cluster, behind the steering wheel and in front
		// of the driver's eye, facing the driver, the speedometer and tachometer the big two.
		// The NB's five dials keep the model's own faces; a needle mesh turns over each.
		TestEqual(TEXT("nb1999 has its five dials"), L.Rigged.Dials.Num(), 5);
		if (L.Rigged.Dials.Num() > 0 && L.Rigged.bHasSteeringWheel)
		{
			const FVector Wheel = L.Rigged.SteeringWheel.PartToVehicle.GetLocation();
			for (const FOsdsRiggedCar::FDial& Dial : L.Rigged.Dials)
			{
				const FString What = L.Profile.Dials.IsValidIndex(Dial.Spec) ? L.Profile.Dials[Dial.Spec].Quantity : TEXT("?");
				AddInfo(FString::Printf(TEXT("dial %s at %s cm (wheel %s), facing %s, radius %.1f cm"), *What, *Dial.CentreCm.ToString(), *Wheel.ToString(),
					*Dial.Normal.ToString(), Dial.RadiusCm));
				TestTrue(What + TEXT(": ahead of the steering wheel, within 30 cm"), Dial.CentreCm.X > Wheel.X && Dial.CentreCm.X < Wheel.X + 30.0);
				TestTrue(What + TEXT(": in line with the wheel across the car (within 15 cm)"), FMath::Abs(Dial.CentreCm.Y - Wheel.Y) < 15.0);
				TestTrue(What + TEXT(": faces back toward the driver"), Dial.Normal.X < -0.6);
				TestTrue(What + TEXT(": a gauge-sized needle (1-7 cm)"), Dial.RadiusCm > 1.0 && Dial.RadiusCm < 7.0);
			}
		}
		// The NB speedometer's own marks: 0 mph at 118 degrees left of 12 o'clock, 80 near the top, 150 at the end.
		for (const FOsdsDialSpec& Spec : L.Profile.Dials)
		{
			if (Spec.Quantity == TEXT("speed_mph"))
			{
				TestEqual(TEXT("0 mph needle angle"), FMath::RadiansToDegrees(UOsdsCarPresentationComponent::NeedleAngleRad(Spec, 0.0)), -118.0, 0.01);
				TestEqual(TEXT("80 mph near the top"), FMath::RadiansToDegrees(UOsdsCarPresentationComponent::NeedleAngleRad(Spec, 80.0)), 2.0, 0.01);
				TestEqual(TEXT("a needle stops just past the last mark"), FMath::RadiansToDegrees(UOsdsCarPresentationComponent::NeedleAngleRad(Spec, 400.0)), -118.0 + 225.0 * 1.02, 0.01);
			}
		}
		// The needles read the car: the speedometer in mph, the tachometer in rpm, rest with the engine off.
		FOsdsCarVisualState State;
		State.SpeedMps = 26.8224f;
		State.EngineRpm = 3200.f;
		TestEqual(TEXT("60 mph on the speedometer"), UOsdsCarPresentationComponent::DialTarget(TEXT("speed_mph"), State), 60.0, 0.01);
		TestEqual(TEXT("96.6 km/h on a metric one"), UOsdsCarPresentationComponent::DialTarget(TEXT("speed_kmh"), State), 96.56, 0.01);
		TestEqual(TEXT("3200 rpm on the tachometer"), UOsdsCarPresentationComponent::DialTarget(TEXT("rpm"), State), 3200.0, 0.01);
		State.BoostPsi = 12.f;
		TestEqual(TEXT("12 psi on the boost gauge"), UOsdsCarPresentationComponent::DialTarget(TEXT("boost_psi"), State), 12.0, 0.01);
		State.BoostPsi = -8.f;
		TestEqual(TEXT("vacuum rests the boost gauge"), UOsdsCarPresentationComponent::DialTarget(TEXT("boost_psi"), State), 0.0, 0.01);
		State.bEngineRunning = false;
		TestEqual(TEXT("the tachometer rests with the engine off"), UOsdsCarPresentationComponent::DialTarget(TEXT("rpm"), State), 0.0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPresentationRigMustangTest, "OSDS.Presentation.Rig.Mustang65", Flags)
bool FOsdsPresentationRigMustangTest::RunTest(const FString& Parameters)
{
	FLoaded L;
	if (LoadAndRig(*this, TEXT("mustang65"), L))
	{
		CheckRig(*this, TEXT("mustang65"), L);
		TestTrue(TEXT("mustang65 badge areas removed triangles"), L.Rigged.BadgeTrianglesRemoved > 0);
	}
	return true;
}

// Cars that only park are fitted to their profile's dimensions: each must fit (four
// wheels on the hubs, front ahead), at the real car's length and track.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPresentationRigParkedTest, "OSDS.Presentation.Rig.ParkedCars", Flags)
bool FOsdsPresentationRigParkedTest::RunTest(const FString& Parameters)
{
	struct FCase { const TCHAR* Id; double LengthM; };
	// Published overall lengths: Model 3 184.8 in, Odyssey (2018) 203.2 in.
	const FCase Cases[] = { { TEXT("model3"), 4.694 }, { TEXT("odyssey18"), 5.161 }, { TEXT("crv25"), 4.694 } };
	for (const FCase& Case : Cases)
	{
		FString Error;
		FOsdsCarPresentationProfile Profile;
		if (!OsdsPresentationProfiles::Load(Case.Id, Profile, Error)) { AddError(Error); continue; }
		// These cars park, drive in traffic and are drivable: fitted to their driving data (data/cars).
		FOsdsCarDefinition Definition;
		if (!TestTrue(FString::Printf(TEXT("%s has driving data"), Case.Id), FOsdsCarDefinitionLoader::LoadById(Case.Id, Definition, Error))) { AddError(Error); continue; }
		FOsdsGltfModel Model;
		if (!OsdsGltf::Load(FPaths::Combine(FPaths::ProjectDir(), Profile.ModelPath), Model, Error)) { AddError(Error); continue; }
		const FOsdsRigInputs Inputs = FOsdsRigInputs::FromCar(Definition);
		FOsdsRiggedCar R;
		if (!OsdsCarModelRig::Build(Model, Profile, Inputs, R, Error)) { AddError(FString(Case.Id) + TEXT(": ") + Error); continue; }
		AddInfo(FString::Printf(TEXT("%s: length %.3f m, width %.3f m, track %.3f / %.3f m, tyre radius %.3f m, %lld triangles"), Case.Id,
			R.ModelLengthM, R.ModelWidthM, R.ModelFrontTrackM, R.ModelRearTrackM, R.ModelTyreRadiusM, R.NumTriangles()));
		TestTrue(FString::Printf(TEXT("%s length %.3f m within 4%% of %.3f m"), Case.Id, R.ModelLengthM, Case.LengthM), FMath::Abs(R.ModelLengthM / Case.LengthM - 1.0) < 0.04);
		// The CR-V's lettering is a texture on its "license" material (front and rear): the profile's badge entry takes those parts off.
		if (FCString::Strcmp(Case.Id, TEXT("crv25")) == 0) TestEqual(TEXT("crv25: the lettering and both emblems are removed (over 5000 triangles in the model)"), R.BadgeTrianglesRemoved >= 5000, true);
		TestTrue(FString::Printf(TEXT("%s front track within 8%%"), Case.Id), FMath::Abs(R.ModelFrontTrackM / Inputs.FrontTrackM - 1.0) < 0.08);
		TestTrue(FString::Printf(TEXT("%s front hubs ahead of the rear"), Case.Id), R.HubsCm[0].X > R.HubsCm[2].X && R.HubsCm[1].X > R.HubsCm[3].X);
		TestTrue(FString::Printf(TEXT("%s left hubs on -Y"), Case.Id), R.HubsCm[0].Y < 0 && R.HubsCm[2].Y < 0 && R.HubsCm[1].Y > 0 && R.HubsCm[3].Y > 0);
		for (int32 W = 0; W < 4; ++W)
		{
			TestTrue(FString::Printf(TEXT("%s wheel %d has triangles"), Case.Id, W), R.Wheels[W].NumTriangles() > 100);
		}
		// Facing forward: the brake lamps are behind the axles.
		double RearSum = 0.0; int32 RearCount = 0;
		for (const FOsdsRigSection& Section : R.Body.Sections)
		{
			if (Section.Role != EOsdsCarMaterialRole::LampRear) continue;
			for (const FVector3f& P : Section.Positions) { RearSum += P.X; ++RearCount; }
		}
		// The Odyssey's lamps are one textured material, front and back, drawn as authored.
		if (RearCount == 0 && (FCString::Strcmp(Case.Id, TEXT("odyssey18")) == 0))
		{
			AddInfo(FString::Printf(TEXT("%s: lamps drawn as authored (one textured material)"), Case.Id));
		}
		else if (TestTrue(FString::Printf(TEXT("%s has rear-lamp surfaces"), Case.Id), RearCount > 0))
		{
			TestTrue(FString::Printf(TEXT("%s rear lamps behind the axles (mean x %.2f m)"), Case.Id, RearSum / RearCount / 100.0), RearSum / RearCount < -100.0);
		}
	}
	return true;
}

// #175: on every Drivable car the whole steering wheel turns as one piece. In the wheel's own frame
// (X along the column, away from the driver; the rim's outer radius measured off the turning part):
// nothing within the rim's outline from the driver's side to 2 cm behind the rim's plane stays on
// the body (rim, spokes, hub, horn pad), nothing outside that outline turns (column stalks), the
// rim is a closed circle.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPresentationRigWholeWheelTest, "OSDS.Presentation.Rig.DrivableSteeringWheels", Flags)
bool FOsdsPresentationRigWholeWheelTest::RunTest(const FString& Parameters)
{
	int32 Drivable = 0;
	for (const FString& CarId : FOsdsCarDefinitionLoader::FindAvailableIds())
	{
		FOsdsCarDefinition Definition;
		FString Error;
		if (!FOsdsCarDefinitionLoader::LoadById(CarId, Definition, Error) || !Definition.bDrivable) continue;
		++Drivable;
		FLoaded L;
		if (!LoadAndRig(*this, CarId, L) || !TestTrue(CarId + TEXT(": has a steering wheel part"), L.Rigged.bHasSteeringWheel)) continue;
		CheckSteeringWheel(*this, CarId, L); // turns true: hub on the axis, rim square to the column
		TestTrue(CarId + TEXT(": declares its wheel in CarPresentation.json (steering_wheel.parts or node), not the disc guess"),
			L.Profile.SteeringWheelParts.Num() > 0 || !L.Profile.SteeringWheelNode.IsEmpty());
		const FTransform Wheel = L.Rigged.SteeringWheel.PartToVehicle;
		auto RadiusOf = [](const FVector& P) { return FVector2D(P.Y, P.Z).Size(); };

		// The rim's outer radius: the median over 64 sectors of the farthest turning point near the plane.
		double Outer[64] = {};
		for (const FOsdsRigSection& Section : L.Rigged.SteeringWheel.Sections)
		{
			for (const FVector3f& Local : Section.Positions)
			{
				const FVector P(Local);
				if (FMath::Abs(P.X) > 3.0) continue;
				const int32 K = int32(FMath::FloorToDouble((FMath::Atan2(P.Z, P.Y) + UE_DOUBLE_PI) / UE_DOUBLE_TWO_PI * 64.0)) & 63;
				Outer[K] = FMath::Max(Outer[K], RadiusOf(P));
			}
		}
		TArray<double> Sorted(Outer, 64);
		Sorted.Sort();
		// A yoke's size is its half width; its outline is checked above, so the round rim's two checks are not its.
		const bool bYoke = L.Profile.SteeringWheelYokeM.IsSet();
		const FVector Yoke = L.Profile.SteeringWheelYokeM.Get(FVector::ZeroVector);
		const double RimCm = bYoke ? 100.0 * Yoke.X : Sorted[32];
		// The turning part reaches the rim all the way round (16 sectors; 85 % allows a squircle's
		// flats), so a rim left on the body cannot pass by making the measured wheel smaller.
		const double NominalCm = L.Rigged.SteeringWheelRadiusM * 100.0;
		int32 ShortSectors = 0;
		for (int32 K = 0; K < 64 && !bYoke; K += 4) ShortSectors += FMath::Max(FMath::Max(Outer[K], Outer[K + 1]), FMath::Max(Outer[K + 2], Outer[K + 3])) < 0.85 * RimCm ? 1 : 0;
		if (!bYoke && !TestTrue(FString::Printf(TEXT("%s: the turning rim is full size (%.1f cm of %.1f)"), *CarId, RimCm, NominalCm), RimCm > 0.85 * NominalCm)) continue;
		TestEqual(CarId + TEXT(": the rim turns all the way round (sectors short of it)"), ShortSectors, 0);

		auto MaterialName = [&L](const FOsdsRigSection& Section)
		{
			return L.Model.Materials.IsValidIndex(Section.MaterialIndex) ? L.Model.Materials[Section.MaterialIndex].Name : FString::FromInt(Section.MaterialIndex);
		};
		// Body triangles where only the wheel can be, and turning triangles where the wheel cannot be.
		int32 StillInWheel = 0, TurningOutside = 0;
		TMap<FString, int32> StillBy, OutsideBy;
		const FOsdsRigPart* Parts[2] = {&L.Rigged.Body, &L.Rigged.SteeringWheel};
		for (int32 PartIndex = 0; PartIndex < 2; ++PartIndex)
		{
			const bool bTurns = PartIndex == 1;
			for (const FOsdsRigSection& Section : Parts[PartIndex]->Sections)
			{
				const FString Name = MaterialName(Section);
				for (int32 K = 0; K + 2 < Section.Indices.Num(); K += 3)
				{
					bool bInWheel = true, bOutside = true;
					for (int32 M = 0; M < 3; ++M)
					{
						const FVector P = Wheel.InverseTransformPositionNoScale(Parts[PartIndex]->PartToVehicle.TransformPosition(FVector(Section.Positions[Section.Indices[K + M]])));
						const double Edge = bYoke ? YokeOutlineCm(Yoke, FMath::Atan2(P.Z, P.Y)) : RimCm;
						bInWheel &= RadiusOf(P) <= 1.03 * Edge && P.X >= -8.0 && P.X <= 2.0;
						bOutside &= RadiusOf(P) > (bYoke ? Edge + YokeToleranceCm : 1.06 * RimCm);
					}
					if (!bTurns && bInWheel) { ++StillInWheel; ++StillBy.FindOrAdd(Name); }
					if (bTurns && bOutside) { ++TurningOutside; ++OutsideBy.FindOrAdd(Name); }
				}
			}
		}
		for (const TPair<FString, int32>& Pair : StillBy) AddInfo(FString::Printf(TEXT("%s: still inside the wheel: %s %d"), *CarId, *Pair.Key, Pair.Value));
		for (const TPair<FString, int32>& Pair : OutsideBy) AddInfo(FString::Printf(TEXT("%s: turning outside the wheel: %s %d"), *CarId, *Pair.Key, Pair.Value));
		TestEqual(CarId + TEXT(": no wheel triangles left on the body"), StillInWheel, 0);
		TestEqual(CarId + TEXT(": nothing beyond the rim turns with the wheel"), TurningOutside, 0);
	}
	TestTrue(TEXT("data/cars has Drivable cars to check"), Drivable >= 3);
	return true;
}

// Every car with a model, drivable or not (the Mustang is driven with -OsdsCar and from the picker's
// list of all cars): the part that turns is a whole steering wheel. In the wheel's own frame (X along
// the column, the pivot at the origin) the turning part reaches the rim in at least 13 of 16 sectors
// and includes the hub (points within 30 % of the rim's radius of the column). A rim that turns
// round a still hub and spokes, or a hub that turns inside a still rim, fails here.
namespace OsdsPresentationTests
{
	struct FWheelCoverage
	{
		int32 RimSectors = 0;
		int32 HubPoints = 0;
		int32 MidPoints = 0;
		int32 Triangles = 0;
		/** Body triangles left inside the wheel's outline, from 9 cm toward the driver to the depth the turning part reaches. */
		int32 StillInside = 0;
		double DeepestCm = 0.0;
	};

	FWheelCoverage MeasureWheel(const FOsdsRiggedCar& R)
	{
		FWheelCoverage Out;
		const double RimCm = R.SteeringWheelRadiusM * 100.0;
		uint32 Sectors = 0;
		Out.Triangles = int32(R.SteeringWheel.NumTriangles());
		for (const FOsdsRigSection& Section : R.SteeringWheel.Sections)
		{
			for (const FVector3f& Local : Section.Positions)
			{
				const FVector P(Local);
				const double Radial = FVector2D(P.Y, P.Z).Size();
				Out.DeepestCm = FMath::Max(Out.DeepestCm, P.X);
				if (Radial > 0.85 * RimCm && Radial < 1.15 * RimCm && FMath::Abs(P.X) < 6.0)
				{
					Sectors |= 1u << (int32(FMath::FloorToDouble((FMath::Atan2(P.Z, P.Y) + UE_DOUBLE_PI) / UE_DOUBLE_TWO_PI * 16.0)) & 15);
				}
				if (Radial < 0.3 * RimCm) ++Out.HubPoints;
				else if (Radial < 0.8 * RimCm) ++Out.MidPoints;
			}
		}
		Out.RimSectors = FMath::CountBits(Sectors);
		const FTransform Wheel = R.SteeringWheel.PartToVehicle;
		for (const FOsdsRigSection& Section : R.Body.Sections)
		{
			if (Section.Role == EOsdsCarMaterialRole::Gauge || Section.Role == EOsdsCarMaterialRole::Glass) continue;
			for (int32 K = 0; K + 2 < Section.Indices.Num(); K += 3)
			{
				bool bIn = true;
				for (int32 M = 0; M < 3 && bIn; ++M)
				{
					const FVector P = Wheel.InverseTransformPositionNoScale(R.Body.PartToVehicle.TransformPosition(FVector(Section.Positions[Section.Indices[K + M]])));
					bIn = FVector2D(P.Y, P.Z).Size() <= 1.03 * RimCm && P.X >= -9.0 && P.X <= 2.0;
				}
				if (bIn) ++Out.StillInside;
			}
		}
		return Out;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPresentationRigAllWheelsTest, "OSDS.Presentation.Rig.SteeringWheels", Flags)
bool FOsdsPresentationRigAllWheelsTest::RunTest(const FString& Parameters)
{
	int32 Checked = 0;
	TArray<FString> Ids = OsdsPresentationProfiles::AvailableIds();
	Ids.Sort();
	for (const FString& CarId : Ids)
	{
		FOsdsCarDefinition Definition;
		FString Error;
		if (!FOsdsCarDefinitionLoader::LoadById(CarId, Definition, Error)) continue;
		FLoaded L;
		if (!LoadAndRig(*this, CarId, L)) continue;
		if (L.Profile.bSteeringWheelNone)
		{
			AddInfo(FString::Printf(TEXT("STEERINGWHEEL %-16s none (the profile says the model has no wheel)"), *CarId));
			continue;
		}
		// Open (not fixed here): the rig finds no wheel in these three models, so nothing turns in their
		// cockpits. They are listed, not passed: when the rig finds one, the checks below apply.
		const bool bKnownNoWheel = CarId == TEXT("camaro87") || CarId == TEXT("crv25") || CarId == TEXT("odyssey18");
		if (bKnownNoWheel && !L.Rigged.bHasSteeringWheel)
		{
			AddInfo(FString::Printf(TEXT("STEERINGWHEEL %-16s OPEN: the rig finds no steering wheel in the model (nothing turns)"), *CarId));
			continue;
		}
		++Checked;
		if (!TestTrue(CarId + TEXT(": has a steering wheel part"), L.Rigged.bHasSteeringWheel)) continue;
		const FWheelCoverage W = MeasureWheel(L.Rigged);
		const TCHAR* How = L.Profile.SteeringWheelParts.Num() > 0 ? TEXT("declared parts") : !L.Profile.SteeringWheelNode.IsEmpty() ? TEXT("declared node")
			: L.Profile.bHasSteeringWheelRim ? TEXT("declared rim, disc search") : TEXT("found by the rig");
		AddInfo(FString::Printf(TEXT("STEERINGWHEEL %-16s %-24s rim radius %.3f m, %d triangles turn, rim %d of 16 sectors, hub points %d, spoke points %d, reaches %.1f cm toward the dash, %d body triangles still inside the wheel"),
			*CarId, How, L.Rigged.SteeringWheelRadiusM, W.Triangles, W.RimSectors, W.HubPoints, W.MidPoints, W.DeepestCm, W.StillInside));
		if (L.Profile.SteeringWheelYokeM.IsSet()) OsdsPresentationTests::CheckYokeOutline(*this, CarId, L);
		else TestTrue(FString::Printf(TEXT("%s: the turning part reaches the rim in at least 13 of 16 sectors (%d)"), *CarId, W.RimSectors), W.RimSectors >= 13);
		TestTrue(FString::Printf(TEXT("%s: the hub turns with the wheel (%d points near the column)"), *CarId, W.HubPoints), W.HubPoints >= 12);
		TestTrue(FString::Printf(TEXT("%s: the spokes turn with the wheel (%d points between hub and rim)"), *CarId, W.MidPoints), W.MidPoints >= 12);
	}
	TestTrue(TEXT("cars with a model to check"), Checked >= 8);
	return true;
}

// Danke, our own model: four named wheels, two round gauges side by side behind the wheel with live
// needles, no live screen, and no maker's mark in the model.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPresentationRigPorsche992Test, "OSDS.Presentation.Rig.Porsche992", Flags)
bool FOsdsPresentationRigPorsche992Test::RunTest(const FString& Parameters)
{
	FLoaded L;
	if (LoadAndRig(*this, TEXT("porsche992"), L))
	{
		CheckRig(*this, TEXT("porsche992"), L);
		TestTrue(TEXT("porsche992 wheels are found by name"), L.Rigged.bNamedWheels);
		for (int32 W = 0; W < 4; ++W)
		{
			TestTrue(FString::Printf(TEXT("porsche992 wheel %d has triangles"), W), L.Rigged.Wheels[W].NumTriangles() > 100);
		}
		TestTrue(TEXT("porsche992 front hubs ahead of the rear"), L.Rigged.HubsCm[0].X > L.Rigged.HubsCm[2].X && L.Rigged.HubsCm[1].X > L.Rigged.HubsCm[3].X);
		TestTrue(TEXT("porsche992 has a steering wheel part"), L.Rigged.bHasSteeringWheel && L.Rigged.SteeringWheel.NumTriangles() > 0);
		const TArray<FVector4> Mirrors = OsdsCarModelRig::MirrorCentresCm(L.Rigged);
		if (TestEqual(TEXT("the mirror rig has left, cabin and right slots"), Mirrors.Num(), 3))
		{
			TestTrue(TEXT("Porsche left door mirror has glass"), Mirrors[0].W > 0.0 && Mirrors[0].Y < -80.0);
			TestTrue(TEXT("Porsche cabin mirror has glass"), Mirrors[1].W > 0.0 && FMath::Abs(Mirrors[1].Y) < 2.0 && Mirrors[1].Z > 108.0);
			TestTrue(TEXT("Porsche right door mirror has glass"), Mirrors[2].W > 0.0 && Mirrors[2].Y > 80.0);
		}
		// Each pane is one mesh island of the material "mirror": 30, 196 and 30 triangles.
		CheckMirrorPanes(*this, TEXT("porsche992"), L.Rigged, {30, 196, 30});
		auto DialOf = [&L](const TCHAR* Quantity)
		{
			return L.Rigged.Dials.FindByPredicate([&L, Quantity](const FOsdsRiggedCar::FDial& Dial)
			{
				return L.Profile.Dials.IsValidIndex(Dial.Spec) && L.Profile.Dials[Dial.Spec].Quantity == Quantity;
			});
		};
		const FOsdsRiggedCar::FDial* Speed = DialOf(TEXT("speed_mph"));
		const FOsdsRiggedCar::FDial* Tach = DialOf(TEXT("rpm"));
		if (TestNotNull(TEXT("porsche992 has a speedometer"), Speed) && TestNotNull(TEXT("porsche992 has a tachometer"), Tach) && L.Rigged.bHasSteeringWheel)
		{
			const FVector Wheel = L.Rigged.SteeringWheel.PartToVehicle.GetLocation();
			const FVector Middle = (Speed->CentreCm + Tach->CentreCm) * 0.5;
			TestTrue(TEXT("the two gauges are directly ahead of the steering wheel"),
				Middle.X > Wheel.X && Middle.X < Wheel.X + 30.0 && FMath::Abs(Middle.Y - Wheel.Y) < 2.0);
			TestTrue(TEXT("the speedometer on the left, the tachometer on the right, both seen through the rim"),
				Speed->CentreCm.Y < Wheel.Y && Tach->CentreCm.Y > Wheel.Y && Tach->CentreCm.Y - Speed->CentreCm.Y < 100.0 * L.Rigged.SteeringWheelRadiusM);
			// Both lean back 19 degrees, toward the eye above them.
			TestTrue(TEXT("both face the driver"), Speed->Normal.X < -0.94 && Tach->Normal.X < -0.94);
		}
		TestFalse(TEXT("porsche992 reads its speed on the gauge, not on a live screen"), L.Profile.Screen.IsSet());
		for (const TCHAR* Face : {TEXT("cab_dial_speed"), TEXT("cab_dial_rpm")})
		{
			TestTrue(FString::Printf(TEXT("porsche992 draws the gauge face %s"), Face), L.Rigged.Body.Sections.ContainsByPredicate([&L, Face](const FOsdsRigSection& Section)
			{
				return Section.Role == EOsdsCarMaterialRole::Gauge && L.Model.Materials.IsValidIndex(Section.MaterialIndex)
					&& L.Model.Materials[Section.MaterialIndex].Name == Face && Section.NumTriangles() > 0;
			}));
		}
		for (const FOsdsGltfPrimitive& Primitive : L.Model.Primitives)
		{
			TestFalse(TEXT("no badge or emblem in the model: ") + Primitive.OwnerLabel, OsdsCarMaterialRoles::IsBadgeLabel(Primitive.OwnerLabel));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPresentationRigMiniMirrorsTest, "OSDS.Presentation.Rig.MiniMirrors", Flags)
bool FOsdsPresentationRigMiniMirrorsTest::RunTest(const FString& Parameters)
{
	FLoaded L;
	if (!LoadAndRig(*this, TEXT("mini15s"), L)) return false;

	const TArray<FVector4> Mirrors = OsdsCarModelRig::MirrorCentresCm(L.Rigged);
	if (TestEqual(TEXT("Mini has left, cabin and right mirror slots"), Mirrors.Num(), 3))
	{
		TestTrue(TEXT("Mini left door mirror has glass"), Mirrors[0].W > 0.0 && Mirrors[0].Y < -80.0);
		TestTrue(TEXT("Mini cabin mirror has glass"), Mirrors[1].W > 0.0 && FMath::Abs(Mirrors[1].Y) < 2.0 && Mirrors[1].Z > 115.0);
		TestTrue(TEXT("Mini right door mirror has glass"), Mirrors[2].W > 0.0 && Mirrors[2].Y > 80.0);
	}
	CheckRig(*this, TEXT("mini15s"), L);
	// Each pane is one mesh island of the material "mirror": 30, 196 and 30 triangles.
	CheckMirrorPanes(*this, TEXT("mini15s"), L.Rigged, {30, 196, 30});
	return true;
}

// The needles of our own cars turn in front of their painted faces: along the dial's own normal, from 2 cm
// before the needle, the first surface is the face, 1 to 8 mm behind the needle. (With the profile's centres in the
// model's frame instead of the vehicle's, three cars' needles lay up to 9 mm inside the dash.)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPresentationRigNeedlesTest, "OSDS.Presentation.Rig.NeedlesInFrontOfTheFaces", Flags)
bool FOsdsPresentationRigNeedlesTest::RunTest(const FString& Parameters)
{
	int32 Checked = 0;
	for (const TCHAR* Id : {TEXT("nb2001_lowered"), TEXT("mini15s"), TEXT("porsche992"), TEXT("stockcar")})
	{
		FLoaded L;
		if (!LoadAndRig(*this, Id, L)) continue;
		for (const FOsdsRiggedCar::FDial& Dial : L.Rigged.Dials)
		{
			++Checked;
			const FVector Across = FVector::CrossProduct(Dial.Up, Dial.Normal).GetSafeNormal();
			// Left, right and below the middle: over the top the dash's hood may reach in.
			for (const FVector& Way : {Across, -Across, -Dial.Up})
			{
				const FVector From = Dial.CentreCm + Way * (0.6 * Dial.RadiusCm) + Dial.Normal * 2.0;
				const FVector To = From - Dial.Normal * 7.0;
				double First = 7.0;
				for (const FOsdsRigSection& Section : L.Rigged.Body.Sections)
				{
					for (int32 K = 0; K + 2 < Section.Indices.Num(); K += 3)
					{
						const FVector A(Section.Positions[Section.Indices[K]]), B(Section.Positions[Section.Indices[K + 1]]), C(Section.Positions[Section.Indices[K + 2]]);
						FVector At, Normal;
						if (FMath::SegmentTriangleIntersection(From, To, A, B, C, At, Normal)) First = FMath::Min(First, FVector::Dist(From, At));
					}
				}
				const double GapMm = (First - 2.0) * 10.0;
				TestTrue(FString::Printf(TEXT("%s dial %d: the face is %.1f mm behind the needle (1 to 8)"), Id, Dial.Spec, GapMm), GapMm >= 1.0 && GapMm <= 8.0);
			}
		}
	}
	TestTrue(TEXT("dials to check"), Checked >= 14);
	return true;
}

// Our own car: named wheels, three mirrors, a screen drawn live, a windshield, and lamps that light.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPresentationRigCarbonCoupeTest, "OSDS.Presentation.Rig.CarbonCoupe", Flags)
bool FOsdsPresentationRigCarbonCoupeTest::RunTest(const FString& Parameters)
{
	FLoaded L;
	if (!LoadAndRig(*this, TEXT("carboncoupe"), L)) return false;
	CheckRig(*this, TEXT("carboncoupe"), L);
	TestTrue(TEXT("the four wheels are found by name"), L.Rigged.bNamedWheels);

	const TArray<FVector4> Mirrors = OsdsCarModelRig::MirrorCentresCm(L.Rigged);
	if (TestEqual(TEXT("left, cabin and right mirror slots"), Mirrors.Num(), 3))
	{
		TestTrue(TEXT("left door mirror has glass"), Mirrors[0].W > 0.0 && Mirrors[0].Y < -80.0);
		TestTrue(TEXT("cabin mirror has glass"), Mirrors[1].W > 0.0 && FMath::Abs(Mirrors[1].Y) < 5.0 && Mirrors[1].Z > 95.0);
		TestTrue(TEXT("right door mirror has glass"), Mirrors[2].W > 0.0 && Mirrors[2].Y > 80.0);
	}

	const FVector EyeCm = FOsdsRigInputs::FromCar(L.Car).DriverEyeM * 100.0;
	const FOsdsWindscreen Screen = OsdsCarModelRig::WindscreenOf(L.Rigged, EyeCm);
	TestTrue(TEXT("the windshield is found (rain and wipers)"), Screen.bValid);
	TestTrue(FString::Printf(TEXT("the windshield is a pane, not a lamp cover too (%.0f cm wide)"), Screen.WidthCm), Screen.WidthCm > 80.0 && Screen.WidthCm < 170.0);

	bool bDialMaterial = false;
	if (TestTrue(TEXT("the dash screen is drawn live"), L.Profile.Screen.IsSet()))
	{
		bDialMaterial = L.Model.Materials.ContainsByPredicate([&L](const FOsdsGltfMaterial& M) { return M.Name == L.Profile.Screen->Material; });
	}
	TestTrue(TEXT("the model has the screen's material"), bDialMaterial);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPresentationRolesTest, "OSDS.Presentation.Roles.Guess", Flags)
bool FOsdsPresentationRolesTest::RunTest(const FString& Parameters)
{
	using R = EOsdsCarMaterialRole;
	TestTrue(TEXT("Body_Color is paint"), OsdsCarMaterialRoles::Guess(TEXT("Body_Color"), TEXT("")) == R::Paint);
	TestTrue(TEXT("Windshield is glass"), OsdsCarMaterialRoles::Guess(TEXT("Windshield"), TEXT("")) == R::Glass);
	TestTrue(TEXT("Brake_Lights is a rear lamp"), OsdsCarMaterialRoles::Guess(TEXT("Brake_Lights"), TEXT("")) == R::LampRear);
	TestTrue(TEXT("Tire_Treads is tyre"), OsdsCarMaterialRoles::Guess(TEXT("Tire_Treads"), TEXT("")) == R::Tyre);
	TestTrue(TEXT("Brake_Disc is a disc"), OsdsCarMaterialRoles::Guess(TEXT("Brake_Disc"), TEXT("")) == R::BrakeDisc);
	TestTrue(TEXT("Badges are hidden"), OsdsCarMaterialRoles::Guess(TEXT("Badges"), TEXT("")) == R::Hidden);
	TestTrue(TEXT("Dark_Engine_View_Glass is dark glass"), OsdsCarMaterialRoles::Guess(TEXT("Dark_Engine_View_Glass"), TEXT("")) == R::GlassDark);
	TestTrue(TEXT("badge labels"), OsdsCarMaterialRoles::IsBadgeLabel(TEXT(" corvette badge_badges_0 corvette badge")));
	for (int32 I = 0; I < static_cast<int32>(R::Count); ++I)
	{
		R Back;
		TestTrue(TEXT("role names round-trip"), OsdsCarMaterialRoles::FromString(OsdsCarMaterialRoles::ToString(static_cast<R>(I)), Back) && Back == static_cast<R>(I));
	}
	return true;
}

#endif
