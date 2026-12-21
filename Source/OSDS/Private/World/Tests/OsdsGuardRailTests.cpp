// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "World/OsdsGuardRails.h"

// The W-beam model's pieces: end to end along the rail's line, the beam's face on the line toward the road, its top at
// 0.79 m, its feet in the ground and its posts about the US 1.905 m apart.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsGuardRailPiecesTest, "OSDS.World.GuardRailPieces",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsGuardRailPiecesTest::RunTest(const FString& Parameters)
{
	const FBox Model(FVector(-155.5, -20.0, 0.0), FVector(155.5, 10.7, 76.5)); // SM_Guardrail02's size
	const FVector Corners[2] = { FVector(Model.Min.X, Model.Max.Y, Model.Max.Z), FVector(Model.Max.X, Model.Max.Y, Model.Max.Z) };
	// A curving, climbing line: 60 m of road going about +X, a station every 5 m.
	TArray<FVector> Line;
	for (int32 k = 0; k <= 12; ++k) Line.Add(FVector(500.0 * k, 300.0 * FMath::Sin(k * 0.3), 40.0 * k));
	for (int32 Side = -1; Side <= 1; Side += 2)
	{
		const TArray<FTransform> Pieces = AOsdsGuardRails::ModelPieces(Line, Side, Model);
		if (!TestTrue(TEXT("60 m of rail is 16 or 17 pieces of two post spacings"), Pieces.Num() == 16 || Pieces.Num() == 17)) return false;
		FVector Last = Line[0];
		for (const FTransform& T : Pieces)
		{
			FVector Ends[2] = { T.TransformPosition(Corners[0]), T.TransformPosition(Corners[1]) };
			if (Side > 0) Swap(Ends[0], Ends[1]);
			if (FVector::Dist2D(Ends[0], Last) > 12.0) AddError(FString::Printf(TEXT("a gap of %.0f cm between two pieces"), FVector::Dist2D(Ends[0], Last)));
			Last = Ends[1];
			const double Post = T.GetScale3D().X * 1.555;
			if (Post < 1.75 || Post > 2.05) AddError(FString::Printf(TEXT("posts %.2f m apart"), Post));
			// The road is on the line's left (Side +1) or right (-1): -Y or +Y for a road going +X.
			TestTrue(TEXT("the beam faces the road"), T.TransformVectorNoScale(FVector::YAxisVector).Y * Side < -0.5);
			TestTrue(TEXT("upright"), T.TransformVectorNoScale(FVector::ZAxisVector).Z > 0.95);
		}
		TestTrue(TEXT("the rail reaches the line's end"), FVector::Dist2D(Last, Line.Last()) < 12.0);
	}
	// On the level its top is at the US height.
	const TArray<FTransform> Level = AOsdsGuardRails::ModelPieces({ FVector(0, 0, 1000.0), FVector(3810.0, 0, 1000.0) }, 1, Model);
	TestEqual(TEXT("38 m is ten pieces"), Level.Num(), 10);
	if (Level.Num() > 0)
	{
		TestEqual(TEXT("the top at 0.79 m"), Level[0].TransformPosition(Corners[0]).Z, 1079.0, 0.1);
		TestEqual(TEXT("the face on the line"), Level[0].TransformPosition(Corners[0]).Y, 0.0, 0.1);
		TestTrue(TEXT("the feet in the ground"), Level[0].TransformPosition(Model.Min).Z < 1000.0);
	}
	TestEqual(TEXT("no line, no rail"), AOsdsGuardRails::ModelPieces({}, 1, Model).Num(), 0);
	return true;
}

#endif
