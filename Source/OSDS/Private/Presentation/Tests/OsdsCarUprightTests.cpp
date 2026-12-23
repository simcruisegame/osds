// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"
#include "Presentation/OsdsCarModelRig.h"
#include "Presentation/OsdsCarUpright.h"
#include "Presentation/OsdsGltfModel.h"
#include "Presentation/OsdsPresentationProfile.h"

#include <limits>

#if WITH_DEV_AUTOMATION_TESTS

// Which side of a model is up: made-up vehicles from boxes and round wheels, laid on each of their six sides.
namespace OsdsCarUprightTests
{
	using ESide = OsdsCarUpright::ESide;
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter;

	/** Metres: x along the vehicle, y up, z across. */
	struct FVehicle
	{
		const TCHAR* Name;
		TArray<FBox> Body;
		double FrontX, RearX, HalfTrack, WheelR, WheelHalf;
	};

	struct FMesh
	{
		TArray<FVector> Positions;
		TArray<uint32> Indices;
	};

	FBox At(const FVector& Centre, const FVector& Half) { return FBox(Centre - Half, Centre + Half); }

	TArray<FVehicle> Vehicles()
	{
		return {
			{ TEXT("car"), { At({ 0, 0.62, 0 }, { 2.2, 0.42, 0.88 }), At({ -0.2, 1.15, 0 }, { 1.1, 0.3, 0.7 }) }, 1.35, -1.35, 0.78, 0.32, 0.11 },
			{ TEXT("van, taller than wide"), { At({ -0.4, 1.45, 0 }, { 2.2, 1.15, 1.0 }), At({ 1.9, 0.85, 0 }, { 0.7, 0.55, 0.98 }) }, 1.6, -1.6, 0.85, 0.35, 0.11 },
			{ TEXT("narrow box truck, three metres tall"), { At({ -0.9, 1.9, 0 }, { 2.0, 1.2, 1.0 }), At({ 2.1, 1.3, 0 }, { 0.8, 0.95, 0.95 }) }, 2.1, -1.7, 0.82, 0.42, 0.13 },
			{ TEXT("lifted 4x4"), { At({ 0, 1.25, 0 }, { 2.05, 0.35, 0.8 }), At({ -0.4, 1.85, 0 }, { 1.3, 0.35, 0.75 }) }, 1.25, -1.25, 0.8, 0.48, 0.16 },
			{ TEXT("tuk-tuk, short and tall"), { At({ 0, 0.6, 0 }, { 1.25, 0.3, 0.6 }), At({ 0, 1.3, 0 }, { 1.1, 0.5, 0.6 }) }, 0.85, -0.85, 0.52, 0.24, 0.07 },
		};
	}

	void AddBox(FMesh& Mesh, const FBox& Box)
	{
		const uint32 N = Mesh.Positions.Num();
		for (int32 K = 0; K < 8; ++K) Mesh.Positions.Add(FVector(K & 1 ? Box.Max.X : Box.Min.X, K & 2 ? Box.Max.Y : Box.Min.Y, K & 4 ? Box.Max.Z : Box.Min.Z));
		const uint32 Quads[6][4] = { { 0, 1, 3, 2 }, { 4, 5, 7, 6 }, { 0, 1, 5, 4 }, { 2, 3, 7, 6 }, { 0, 2, 6, 4 }, { 1, 3, 7, 5 } };
		for (const uint32(&Q)[4] : Quads) for (const int32 Corner : { 0, 1, 2, 0, 2, 3 }) Mesh.Indices.Add(N + Q[Corner]);
	}

	void AddWheel(FMesh& Mesh, double X, double Z, double R, double Half)
	{
		constexpr uint32 Steps = 24;
		const uint32 N = Mesh.Positions.Num();
		for (const double Side : { -1.0, 1.0 })
		{
			Mesh.Positions.Add(FVector(X, R, Z + Side * Half));
			for (uint32 K = 0; K < Steps; ++K)
			{
				const double Angle = 2.0 * UE_DOUBLE_PI * (K + 0.5) / Steps;
				Mesh.Positions.Add(FVector(X + R * FMath::Sin(Angle), R - R * FMath::Cos(Angle), Z + Side * Half));
			}
		}
		for (uint32 K = 0; K < Steps; ++K)
		{
			const uint32 A = N + 1 + K, B = N + 1 + (K + 1) % Steps, O = Steps + 1;
			for (const uint32 I : { N, A, B, N + O, A + O, B + O, A, B, B + O, A, B + O, A + O }) Mesh.Indices.Add(I);
		}
	}

	/** One mesh, or the body and four wheels apart; saved with the side Up of the file on top. */
	TArray<FMesh> Make(const FVehicle& V, bool bApart, ESide Up, bool bAlongX)
	{
		TArray<FMesh> Out;
		Out.SetNum(bApart ? 5 : 1);
		for (int32 W = 0; W < 4; ++W) AddWheel(Out[bApart ? W : 0], W < 2 ? V.FrontX : V.RearX, W % 2 ? V.HalfTrack : -V.HalfTrack, V.WheelR, V.WheelHalf);
		for (const FBox& Box : V.Body) AddBox(Out.Last(), Box);
		const FQuat Lay = OsdsCarUpright::TurnFor(Up).Inverse() * FQuat(FVector(0, 1, 0), bAlongX ? 0.0 : UE_DOUBLE_HALF_PI);
		for (FMesh& Mesh : Out) for (FVector& P : Mesh.Positions) P = Lay.RotateVector(P);
		return Out;
	}

	OsdsCarUpright::FChoice Choose(const TArray<FMesh>& Meshes, bool bTyres = false)
	{
		TArray<OsdsCarUpright::FPart> Parts;
		for (int32 I = 0; I < Meshes.Num(); ++I)
		{
			OsdsCarUpright::FPart& Part = Parts.AddDefaulted_GetRef();
			Part.Positions = Meshes[I].Positions;
			Part.Indices = Meshes[I].Indices;
			const bool bWheel = Meshes.Num() == 5 && I < 4;
			Part.NamedWheel = bWheel && !bTyres ? I : INDEX_NONE;
			Part.bTyre = bWheel && bTyres;
		}
		return OsdsCarUpright::Choose(Parts);
	}

	constexpr double Endless = std::numeric_limits<double>::infinity(), NotANumber = std::numeric_limits<double>::quiet_NaN();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarUprightSidesTest, "OSDS.Presentation.Upright.EveryVehicleOnEverySide", OsdsCarUprightTests::Flags)
bool FOsdsCarUprightSidesTest::RunTest(const FString& Parameters)
{
	using namespace OsdsCarUprightTests;
	for (const FVehicle& V : Vehicles())
	{
		for (int32 Side = 0; Side < int32(ESide::Count); ++Side)
		{
			for (const bool bAlongX : { true, false })
			{
				const ESide Up = ESide(Side);
				const OsdsCarUpright::FChoice Welded = Choose(Make(V, false, Up, bAlongX));
				const OsdsCarUpright::FChoice Named = Choose(Make(V, true, Up, bAlongX));
				const OsdsCarUpright::FChoice Tyres = Choose(Make(V, true, Up, bAlongX), true);
				for (const TPair<const TCHAR*, OsdsCarUpright::FChoice>& Each : { MakeTuple(TEXT("in one piece"), Welded), MakeTuple(TEXT("named wheels"), Named), MakeTuple(TEXT("tyre material"), Tyres) })
				{
					TestTrue(FString::Printf(TEXT("%s, %s, %s up: found %s (%s)"), V.Name, Each.Key, OsdsCarUpright::ToString(Up), OsdsCarUpright::ToString(Each.Value.Up), Each.Value.Evidence), Each.Value.Up == Up);
				}
			}
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarUprightNoWheelsTest, "OSDS.Presentation.Upright.WithoutWheelsTheFileIsRight", OsdsCarUprightTests::Flags)
bool FOsdsCarUprightNoWheelsTest::RunTest(const FString& Parameters)
{
	using namespace OsdsCarUprightTests;
	// A tall body without wheels, and a car on a stand: nothing to go by, so glTF's own up stands.
	TArray<FMesh> Tall;
	AddBox(Tall.AddDefaulted_GetRef(), At({ 0, 1.5, 0 }, { 2.5, 1.5, 0.9 }));
	TestTrue(TEXT("a tall box keeps +y"), Choose(Tall).Up == ESide::PlusY);
	for (const double Bad : { Endless, -Endless, NotANumber })
	{
		for (int32 Axis = 0; Axis < 3; ++Axis)
		{
			TArray<FMesh> Broken = Tall;
			Broken[0].Positions[7][Axis] = Bad;
			TestTrue(TEXT("a broken position keeps +y"), Choose(Broken).Up == ESide::PlusY);
		}
	}
	TArray<FMesh> Stand = Make(Vehicles()[0], false, ESide::PlusY, true);
	AddBox(Stand[0], At({ 0, -0.05, 0 }, { 2.4, 0.06, 1.1 }));
	TestTrue(TEXT("a car on a stand keeps +y"), Choose(Stand).Up == ESide::PlusY);
	TestTrue(TEXT("an empty model keeps +y"), OsdsCarUpright::Choose({}).Up == ESide::PlusY);
	for (int32 Side = 0; Side < int32(ESide::Count); ++Side)
	{
		ESide Back = ESide::Count;
		TestTrue(TEXT("side names round-trip"), OsdsCarUpright::FromString(OsdsCarUpright::ToString(ESide(Side)), Back) && Back == ESide(Side));
	}
	return true;
}

// The rig refuses what has no left and right wheels, and a broken file; a three-wheeler has one real pair and stays.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarUprightNotACarTest, "OSDS.Presentation.Upright.BikesAndBrokenFilesAreRefused", OsdsCarUprightTests::Flags)
bool FOsdsCarUprightNotACarTest::RunTest(const FString& Parameters)
{
	using namespace OsdsCarUprightTests;
	FMesh Bike;
	AddWheel(Bike, 0.72, 0.0, 0.31, 0.06);
	AddWheel(Bike, -0.72, 0.0, 0.31, 0.1);
	AddBox(Bike, At({ 0, 0.75, 0 }, { 0.6, 0.25, 0.15 }));
	AddBox(Bike, At({ 0.45, 1.05, 0 }, { 0.05, 0.05, 0.36 }));
	FMesh ThreeWheeler;
	AddWheel(ThreeWheeler, 0.9, 0.0, 0.3, 0.07);
	AddWheel(ThreeWheeler, -0.8, 0.55, 0.3, 0.07);
	AddWheel(ThreeWheeler, -0.8, -0.55, 0.3, 0.07);
	AddBox(ThreeWheeler, At({ 0, 0.75, 0 }, { 1.2, 0.3, 0.62 }));
	FMesh Broken = Make(Vehicles()[0], false, ESide::PlusY, true)[0];
	Broken.Positions.Last().Y = Endless;
	auto Fits = [](const FMesh& Mesh, bool bCutWheels, FString& OutError)
	{
		FOsdsGltfModel Model;
		FOsdsGltfPrimitive& Primitive = Model.Primitives.AddDefaulted_GetRef();
		for (const FVector& P : Mesh.Positions) Primitive.Positions.Add(FVector3f(P));
		Primitive.Indices = Mesh.Indices;
		FOsdsCarPresentationProfile Profile;
		Profile.bSteeringWheelNone = true;
		Profile.bFitTrack = false;
		Profile.bCutWheels = bCutWheels;
		FOsdsRiggedCar Rig;
		return OsdsCarModelRig::Build(Model, Profile, FOsdsRigInputs(), Rig, OutError);
	};
	FString Error;
	for (const bool bCutWheels : { true, false })
	{
		TestFalse(TEXT("a motorbike is not a car"), Fits(Bike, bCutWheels, Error));
		TestTrue(TEXT("and it says why: ") + Error, Error.Contains(TEXT("four wheels")));
		TestFalse(TEXT("a broken file is refused"), Fits(Broken, bCutWheels, Error));
		TestTrue(TEXT("and it says why: ") + Error, Error.Contains(TEXT("finite")));
	}
	const bool bThree = Fits(ThreeWheeler, true, Error);
	TestTrue(TEXT("a three-wheeler still fits: ") + Error, bThree);
	return true;
}

// The whole rig: each vehicle comes out as tall and as wide as it was made, on its wheels, whichever side the file had up.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarUprightRigTest, "OSDS.Presentation.Upright.TheRigStandsThemUp", OsdsCarUprightTests::Flags)
bool FOsdsCarUprightRigTest::RunTest(const FString& Parameters)
{
	using namespace OsdsCarUprightTests;
	const TCHAR* const WheelNames[] = { TEXT(" wheel_fl"), TEXT(" wheel_fr"), TEXT(" wheel_rl"), TEXT(" wheel_rr") };
	for (const FVehicle& V : Vehicles())
	{
		FBox Made(ForceInit);
		for (const FBox& Box : V.Body) Made += Box;
		const double HalfWidth = FMath::Max(Made.Max.Z, V.HalfTrack + V.WheelHalf);
		const double Shape = Made.Max.Y / (2.0 * HalfWidth); // height over width
		for (int32 Side = 0; Side < int32(ESide::Count); ++Side)
		{
			for (const bool bNamed : { true, false })
			{
				const FString What = FString::Printf(TEXT("%s, %s, %s up: "), V.Name, bNamed ? TEXT("named wheels") : TEXT("in one piece"), OsdsCarUpright::ToString(ESide(Side)));
				const TArray<FMesh> Meshes = Make(V, bNamed, ESide(Side), true);
				FOsdsGltfModel Model;
				for (int32 I = 0; I < Meshes.Num(); ++I)
				{
					FOsdsGltfPrimitive& Primitive = Model.Primitives.AddDefaulted_GetRef();
					Primitive.OwnerLabel = bNamed && I < 4 ? WheelNames[I] : TEXT(" shell");
					for (const FVector& P : Meshes[I].Positions) Primitive.Positions.Add(FVector3f(P));
					Primitive.Indices = Meshes[I].Indices;
				}
				FOsdsCarPresentationProfile Profile;
				Profile.bSteeringWheelNone = true;
				Profile.bFitTrack = false;
				Profile.bCutWheels = !bNamed;
				FOsdsRiggedCar Rig;
				FString Error;
				if (!TestTrue(What + TEXT("it fits ") + Error, OsdsCarModelRig::Build(Model, Profile, FOsdsRigInputs(), Rig, Error))) { AddInfo(Error); continue; }
				TestTrue(What + TEXT("the side"), Rig.Up == ESide(Side));
				const double Got = Rig.ModelHeightM / Rig.ModelWidthM;
				// Welded wheels take the car's own tyre size, so the roof is only near its height.
				TestTrue(What + FString::Printf(TEXT("height over width %.2f, made as %.2f"), Got, Shape), FMath::Abs(Got / Shape - 1.0) < (bNamed ? 0.03 : 0.12));
				TestTrue(What + TEXT("the log says what decided"), Rig.Log.ContainsByPredicate([](const FString& Line) { return Line.StartsWith(TEXT("upright: ")); }));
			}
		}
	}
	return true;
}

#endif
