// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsThin.h"
#include "World/OsdsVenueMeshes.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "StaticMeshResources.h"
#include "World/OsdsTileBuilder.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsThinTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext
		| EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter;
}

// The sums the shader does (#287): a wire of any width, panned in small steps, always gives the picture the same amount
// of wire; the mesh turns into its even mean before its pattern is finer than two pixels.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsThinShareTest, "OSDS.World.Thin.Share", OsdsThinTest::Flags)
bool FOsdsThinShareTest::RunTest(const FString&)
{
	for (const double Wide : { 0.03, 0.3, 0.9, 1.0, 2.6 })
	{
		double Low = 1e9, High = -1e9;
		for (int32 Pan = 0; Pan < 40; ++Pan)
		{
			double Sum = 0.0;
			for (int32 Px = -4; Px <= 4; ++Px) Sum += OsdsThin::WireShare(Px + Pan / 40.0, Wide);
			Low = FMath::Min(Low, Sum); High = FMath::Max(High, Sum);
		}
		TestTrue(FString::Printf(TEXT("a wire %.2f px wide keeps its weight in a pan (%.4f to %.4f)"), Wide, Low, High), FMath::Abs(Low - Wide) < 1e-6 && FMath::Abs(High - Wide) < 1e-6);
		TestEqual(TEXT("nothing a pixel past its edge, where the ribbon ends"), OsdsThin::WireShare(0.5 * Wide + 1.0, Wide), 0.0);
	}
	const double W = OsdsThin::MeshWireM / OsdsThin::MeshPitchM;
	for (const double F : { 0.5, 0.8, 1.0, 3.7, 40.0 })
	{
		for (int32 Pan = 0; Pan < 50; ++Pan)
		{
			if (FMath::Abs(OsdsThin::MeshShare(Pan * 0.0373, F, W) - W) > 1e-9) { AddError(FString::Printf(TEXT("the far mesh is not even at %.1f pitches a pixel"), F)); break; }
		}
	}
	// Near, the pattern shows, and its mean is still the wire's share.
	double Mean = 0.0, Top = 0.0;
	for (int32 i = 0; i < 1000; ++i) { const double S = OsdsThin::MeshShare(i / 1000.0, 0.02, W); Mean += S / 1000.0; Top = FMath::Max(Top, S); }
	TestTrue(FString::Printf(TEXT("the near mesh shows its wires (%.2f)"), Top), Top > 0.99);
	TestTrue(FString::Printf(TEXT("and weighs the same (%.4f, %.4f)"), Mean, W), FMath::Abs(Mean - W) < 0.002);
	const double Face = 1.0 - FMath::Square(1.0 - W);
	TestTrue(FString::Printf(TEXT("seen square on the fence hides 10 to 20 %% (%.3f)"), Face), Face > 0.10 && Face < 0.20);
	TestTrue(TEXT("and more at a slant"), OsdsThin::SlantWidth(2.0) > 2.0 && OsdsThin::SlantWidth(0.0) == 1.0);

	// Far off, the mesh is gone no later than its posts, at every view distance setting.
	const double PostsM = OsdsVenueMeshes::Info(EOsdsVenueMesh::LowFencePosts).CullM;
	for (const double Scale : { 0.4, 0.6, 0.8, 0.85, 1.0 })
	{
		TestEqual(TEXT("nothing where the posts stop"), OsdsThin::DrawnShare(PostsM * Scale, PostsM, Scale), 0.0);
		TestEqual(TEXT("nothing far past them"), OsdsThin::DrawnShare(500.0, PostsM, Scale), 0.0);
		TestTrue(TEXT("half gone half way"), FMath::Abs(OsdsThin::DrawnShare(PostsM * Scale - 0.5 * OsdsThin::FadeM, PostsM, Scale) - 0.5) < 1e-9);
		TestEqual(TEXT("whole near the car"), OsdsThin::DrawnShare(PostsM * Scale - OsdsThin::FadeM, PostsM, Scale), 1.0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsThinGeometryTest, "OSDS.World.Thin.Geometry", OsdsThinTest::Flags)
bool FOsdsThinGeometryTest::RunTest(const FString&)
{
	FOsdsMeshData Wire;
	OsdsThin::AddWire(Wire, FVector3d(10, 5, 8), FVector3d(30, 5, 7.5), 0.022, FLinearColor::Black);
	TestEqual(TEXT("a wire is one quad"), Wire.NumTriangles(), 2);
	TestTrue(TEXT("with every coordinate"), Wire.UV0.Num() == 4 && Wire.UV1.Num() == 4 && Wire.UV2.Num() == 4);
	for (int32 v = 0; v < Wire.Positions.Num(); ++v)
	{
		// What the shader takes off to find the middle: side x half the thickness, straight up.
		const double MidZ = Wire.Positions[v].Z - Wire.UV0[v].Y * Wire.UV1[v].Y * 100.0;
		TestTrue(TEXT("its middle is on the line"), FMath::Abs(MidZ - (Wire.Positions[v].X < 2000.0 ? 800.0 : 750.0)) < 0.01);
		TestTrue(TEXT("its normal lies flat and square to it"), FMath::Abs(Wire.Normals[v].X) < 1e-6 && FMath::Abs(Wire.Normals[v].Z) < 1e-6);
	}

	FOsdsTileBuild Build;
	FOsdsVenueInstance I;
	I.Kind = EOsdsVenueMesh::CatchFence;
	I.LocationCm = FVector(1000.0, 2000.0, 300.0);
	I.YawDeg = 90.f;
	Build.VenueInstances.Add(I);
	I.Kind = EOsdsVenueMesh::TyreWall;
	Build.VenueInstances.Add(I);
	OsdsThin::AddFencePanels(Build);
	TestEqual(TEXT("one face for the fence, none for the tyres"), Build.Thin.NumTriangles(), 2);
	const FBox Box(Build.Thin.Positions);
	TestTrue(TEXT("as long and as high as the panel, where it stands"), Box.GetCenter().Equals(FVector(1000.0, 2000.0, 300.0 + 50.0 * OsdsVenueMeshes::CatchFenceM), 0.5)
		&& FMath::Abs(Box.GetSize().Y - 100.0 * OsdsVenueMeshes::FencePanelM) < 0.5 && FMath::Abs(Box.GetSize().Z - 100.0 * OsdsVenueMeshes::CatchFenceM) < 0.5);

	// Each panel carries the distance its posts, or its old model, were drawn to; past it the shader folds the top on the foot.
	I.Kind = EOsdsVenueMesh::LowFence;
	FOsdsTileBuild Low;
	Low.VenueInstances.Add(I);
	OsdsThin::AddFencePanels(Low);
	for (const FOsdsMeshData* Mesh : { &Build.Thin, &Low.Thin })
	{
		const EOsdsVenueMesh Kind = Mesh == &Low.Thin ? EOsdsVenueMesh::LowFencePosts : EOsdsVenueMesh::CatchFence;
		for (int32 v = 0; v < Mesh->Positions.Num(); ++v)
		{
			TestEqual(TEXT("its draw distance"), static_cast<double>(Mesh->UV1[v].Y), OsdsVenueMeshes::Info(Kind).CullM);
			TestTrue(TEXT("its height is over its foot"), FMath::Abs(Mesh->Positions[v].Z - Mesh->UV0[v].Y * 100.0 - 300.0) < 0.01);
		}
	}

	// A cable's own faces stay for the collision and leave the picture.
	FOsdsMeshData Props;
	for (const float Kind : { OsdsSurfaceKind::Metal, OsdsThin::SolidOnly })
	{
		int32 V[3];
		for (int32 k = 0; k < 3; ++k) V[k] = Props.Add(FVector(k == 1, k == 2, Kind), FVector::UpVector, FLinearColor::White, FVector2D::ZeroVector, FVector2D(Kind, 0.0));
		Props.Tri(V[0], V[1], V[2], FVector::UpVector);
	}
	const TArray<int32> Drawn = OsdsThin::DrawnTriangles(Props);
	TestTrue(TEXT("only the metal is drawn"), Props.Indices.Num() == 6 && Drawn.Num() == 3 && Drawn[0] == 0);
	return true;
}

#if WITH_EDITOR
// A packaged game loads the saved copy; without it the old fences are drawn (OsdsThin::IsOn).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsThinMaterialTest, "OSDS.World.Thin.SavedMaterial", OsdsThinTest::Flags)
bool FOsdsThinMaterialTest::RunTest(const FString&)
{
	const UMaterial* Saved = LoadObject<UMaterial>(nullptr, OsdsThin::MaterialPath(), nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!TestNotNull(TEXT("the saved material (else run the OsdsBuildWorldMaterials commandlet and commit the file)"), Saved)) return false;
	TestTrue(TEXT("is see-through and drawn before the upscaler"), Saved->BlendMode == BLEND_Translucent && Saved->TranslucencyPass == MTP_BeforeDOF);
	float Scale = 0.f;
	TestTrue(TEXT("takes the view distance setting"), Saved->GetScalarParameterValue(FHashedMaterialParameterInfo(OsdsThin::ViewScaleName), Scale));
	const IConsoleVariable* Setting = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ViewDistanceScale"));
	const UMaterialInterface* Drawn = OsdsThin::DrawnMaterial();
	TestTrue(TEXT("and what the tiles draw with has this machine's"), Drawn && Setting && Drawn->GetScalarParameterValue(FHashedMaterialParameterInfo(OsdsThin::ViewScaleName), Scale)
		&& FMath::IsNearlyEqual(Scale, Setting->GetFloat(), 1e-4f));
	return true;
}
#endif

#endif
