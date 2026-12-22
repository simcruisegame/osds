// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsSkidMark.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsSkidMarkTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext
		| EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter;

	/** A race track's turn as the tile builder lays it: a row of faces every 2 m, five points across, two triangles a quad.
	 *  Seen from above, as the shader's metres are, so its banking changes nothing here. */
	struct FTurn
	{
		double RadiusM = 75.0;
		double HalfWidthM = 8.0;

		FVector2d Corner(int32 Row, int32 Column) const
		{
			const double Angle = Row * 2.0 / RadiusM, Out = RadiusM + (Column - 2) * 0.5 * HalfWidthM;
			return FVector2d(FMath::Cos(Angle), FMath::Sin(Angle)) * Out;
		}

		/** What a pixel at P gets: the across coordinate blended over its triangle (m), and that face's own across direction. */
		bool At(const FVector2d& P, double& OutLateral, FVector2d& OutAcross) const
		{
			const int32 Mid = FMath::FloorToInt(FMath::Atan2(P.Y, P.X) * RadiusM / 2.0);
			for (const int32 Row : { Mid, Mid - 1, Mid + 1 })
			for (int32 Column = 0; Column < 4; ++Column)
			for (int32 Half = 0; Half < 2; ++Half)
			{
				const FVector2d A = Half == 0 ? Corner(Row, Column) : Corner(Row, Column + 1);
				const FVector2d B = Half == 0 ? Corner(Row, Column + 1) : Corner(Row + 1, Column + 1);
				const FVector2d C = Corner(Row + 1, Column);
				const double Va = (Half == 0 ? Column - 2 : Column - 1) * 0.5 * HalfWidthM, Vb = (Column - 1) * 0.5 * HalfWidthM, Vc = (Column - 2) * 0.5 * HalfWidthM;
				const double Den = (B.Y - C.Y) * (A.X - C.X) + (C.X - B.X) * (A.Y - C.Y);
				const double Wa = ((B.Y - C.Y) * (P.X - C.X) + (C.X - B.X) * (P.Y - C.Y)) / Den;
				const double Wb = ((C.Y - A.Y) * (P.X - C.X) + (A.X - C.X) * (P.Y - C.Y)) / Den;
				if (Wa < -1e-9 || Wb < -1e-9 || Wa + Wb > 1.0 + 1e-9) continue;
				OutLateral = Wa * Va + Wb * Vb + (1.0 - Wa - Wb) * Vc;
				OutAcross = FVector2d((B.Y - C.Y) * (Va - Vc) + (C.Y - A.Y) * (Vb - Vc), (C.X - B.X) * (Va - Vc) + (A.X - C.X) * (Vb - Vc)) / Den;
				OutAcross.Normalize();
				return true;
			}
			return false;
		}
	};

	struct FBand
	{
		int32 Cuts = 0;          // places along the mark where both edges of the outer band were found
		int32 Missing = 0;       // ... and where not
		double StepM = 0.0;      // the most an edge leaves the straight line through its neighbours 0.1 m either side
		double WidthLowM = 1e9, WidthHighM = 0.0;
	};

	/** Follows the outer band of a mark every 0.1 m along the turn. Off is the distance from the band's middle, over all the road. */
	FBand Follow(const FTurn& Turn, double PlaceM, double GapM, double HalfBandM, double LongM, TFunctionRef<bool(const FVector2d&, double&)> Off)
	{
		FBand Out;
		TArray<FVector2d> Edges; // inner, outer radius
		const int32 N = FMath::FloorToInt(LongM / 0.1);
		for (int32 i = -N; i <= N; ++i)
		{
			const double Angle = i * 0.1 / (Turn.RadiusM + PlaceM);
			const FVector2d Way(FMath::Cos(Angle), FMath::Sin(Angle));
			auto Outside = [&](double Radius)
			{
				double V = 0.0;
				return !Off(Way * Radius, V) || V > HalfBandM;
			};
			// From the road's outer edge inward: the outer band is the first one met (a bend takes it up to 1.4 m in).
			double Found[2] = { 0.0, 0.0 };
			int32 Have = 0;
			bool bWas = true;
			for (double Radius = Turn.RadiusM + Turn.HalfWidthM - 0.05; Radius > Turn.RadiusM + PlaceM - GapM - 2.0 && Have < 2; Radius -= 0.02)
			{
				const bool bIs = Outside(Radius);
				if (bIs != bWas)
				{
					double Near = Radius + 0.02, Far = Radius;
					for (int32 k = 0; k < 20; ++k)
					{
						const double Middle = 0.5 * (Near + Far);
						(Outside(Middle) == bWas ? Near : Far) = Middle;
					}
					Found[Have++] = 0.5 * (Near + Far);
				}
				bWas = bIs;
			}
			if (Have < 2) { ++Out.Missing; Edges.Reset(); continue; }
			++Out.Cuts;
			Edges.Add(FVector2d(Found[1], Found[0]));
			if (Edges.Num() < 3) continue;
			const FVector2d &A = Edges.Last(2), &B = Edges.Last(1), &C = Edges.Last(0);
			Out.StepM = FMath::Max3(Out.StepM, FMath::Abs(B.X - 0.5 * (A.X + C.X)), FMath::Abs(B.Y - 0.5 * (A.Y + C.Y)));
			// Square to the band, which may cross the road at an angle.
			const double Slope = (C.Y - A.Y) / 0.2;
			const double Width = (B.Y - B.X) / FMath::Sqrt(1.0 + Slope * Slope);
			Out.WidthLowM = FMath::Min(Out.WidthLowM, Width);
			Out.WidthHighM = FMath::Max(Out.WidthHighM, Width);
		}
		return Out;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSkidMarkEdgesTest, "OSDS.World.SkidMarks.StraightEdges", OsdsSkidMarkTest::Flags)
bool FOsdsSkidMarkEdgesTest::RunTest(const FString&)
{
	// Skid marks painted by the road shader had edges like saw teeth in Bristol's turns (2026-12-22). The shader's own
	// formula (OSDS_SKID_OFF) on a turn's real faces: the band's edges run on smoothly and it keeps its width.
	// Only that formula is shared. Its inputs (skL, skR2, skGap) are written again here, so a change to them in
	// OsdsWorldResources.cpp is not seen by this test.
	using namespace OsdsSkidMarkTest;
	constexpr double MaxStepM = 0.01, HalfBandM = 0.10, GapM = 0.75, LongM = 9.0;
	// The gap at the mark's middle and at its ends, 10 m out: steady, and a spinning car's tracks that close up.
	constexpr double SpinHalfM = 10.0, SpinGapM = 0.78, SpinEndGapM = 0.35;
	for (const bool bSpin : { false, true })
	for (const double RadiusM : { 40.0, 75.0, 200.0 })
	for (const double BendPerM : { 0.0, 0.002, 0.025, -0.025, 0.035, -0.035 })
	for (const double CentreM : { -4.0, 0.0, 4.0 })
	{
		const FTurn Turn{ RadiusM, 8.0 };
		const FVector2d Centre(RadiusM + CentreM, 0.0);
		const double PlaceM = 0.5;
		const FBand Band = Follow(Turn, PlaceM, GapM, HalfBandM, LongM, [&](const FVector2d& P, double& Out)
		{
			double skL = 0.0;
			FVector2d Across;
			if (!Turn.At(P, skL, Across)) return false;
			const double skL0 = PlaceM, skBend = BendPerM, skR2 = (P - Centre).SizeSquared();
			const double skGap = bSpin ? FMath::Lerp(SpinGapM, SpinEndGapM, FMath::Min(skR2 / (SpinHalfM * SpinHalfM), 1.0)) : GapM;
			Out = OSDS_SKID_OFF(FMath::Abs, FMath::Sqrt);
			return true;
		});
		const FString What = FString::Printf(TEXT("%s, %.0f m turn, bend %.3f, centre %+.0f m"), bSpin ? TEXT("closing tracks") : TEXT("steady tracks"), RadiusM, BendPerM, CentreM);
		TestEqual(What + TEXT(": the band is whole along the mark"), Band.Missing, 0);
		TestTrue(FString::Printf(TEXT("%s: no edge steps more than %.0f mm in 0.1 m (%.1f mm)"), *What, MaxStepM * 1000.0, Band.StepM * 1000.0), Band.Cuts > 100 && Band.StepM <= MaxStepM);
		TestTrue(FString::Printf(TEXT("%s: one width all along (%.3f to %.3f m)"), *What, Band.WidthLowM, Band.WidthHighM), Band.WidthHighM <= 1.15 * Band.WidthLowM);
		TestTrue(FString::Printf(TEXT("%s: about a tyre wide (%.3f to %.3f m)"), *What, Band.WidthLowM, Band.WidthHighM), Band.WidthLowM > 0.14 && Band.WidthHighM < 0.30);
	}

	// The measure sees the fault: the old way, each face's own across direction from the mark's centre.
	const FTurn Bristol{ 75.0, 8.0 };
	const FVector2d Centre(75.0, 0.0);
	const FBand Old = Follow(Bristol, 0.0, GapM, HalfBandM, LongM, [&](const FVector2d& P, double& Out)
	{
		double Lateral = 0.0;
		FVector2d Across;
		if (!Bristol.At(P, Lateral, Across)) return false;
		Out = FMath::Abs(FMath::Abs(FVector2d::DotProduct(P - Centre, Across)) - GapM);
		return true;
	});
	TestTrue(FString::Printf(TEXT("the old marks' saw teeth are found (%.0f mm steps)"), Old.StepM * 1000.0), Old.StepM > 0.05);
	return true;
}

#endif
