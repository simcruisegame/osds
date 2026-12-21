// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "World/OsdsTrees.h"

#include "Engine/StaticMesh.h"
#include "Engine/Texture.h"
#include "Materials/MaterialInterface.h"
#include "World/OsdsCarlaCatalog.h"

// The regional conifer share each crown's own look then moves (OsdsTrees.cpp): conifer
// forests in the Pacific Northwest, broadleaf in the low deserts and most of the East.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTreeConiferShareTest, "OSDS.World.Trees.ConiferShare",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsTreeConiferShareTest::RunTest(const FString& Parameters)
{
	TestTrue(TEXT("Oregon Cascades are conifer forest"), AOsdsTrees::ConiferShare(45.5, -122.0, 300.0) >= 0.85);
	TestTrue(TEXT("Phoenix is mesquite and palo verde"), AOsdsTrees::ConiferShare(33.45, -112.07, 340.0) <= 0.15);
	TestTrue(TEXT("Las Vegas is desert broadleaf"), AOsdsTrees::ConiferShare(36.17, -115.14, 610.0) <= 0.15);
	TestTrue(TEXT("Flagstaff (2100 m) is ponderosa pine"), AOsdsTrees::ConiferShare(35.2, -111.65, 2100.0) >= 0.85);
	TestTrue(TEXT("Ohio is mostly broadleaf"), AOsdsTrees::ConiferShare(40.0, -83.0, 250.0) <= 0.2);
	return true;
}

// A CARLA model stands in as the near tree only where it fits the measured height and crown without being pulled.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTreePickModelTest, "OSDS.World.Trees.PickModel",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsTreePickModelTest::RunTest(const FString& Parameters)
{
	// A tall oak (23 x 24 x 37 m) and a round ash (16 x 17 x 15 m).
	const TArray<AOsdsTrees::FTreeModel> Two = { { FVector(23.4, 24.4, 37.1) }, { FVector(15.7, 17.3, 15.3) } };
	FVector Scale;
	for (uint32 Hash = 0; Hash < 512; Hash += 32)
	{
		TestEqual(TEXT("a tall narrow crown is the oak"), AOsdsTrees::PickModel(Two, 10.0, 10.0, 25.0, Hash, Scale), 0);
		TestEqual(TEXT("a low wide crown is the ash"), AOsdsTrees::PickModel(Two, 22.0, 22.0, 16.0, Hash, Scale), 1);
		TestEqual(TEXT("the drawn height is the measured one"), Scale.Z * 15.3, 16.0, 0.01);
	}
	TestEqual(TEXT("a pole of a tree keeps our own mesh"), AOsdsTrees::PickModel(Two, 2.0, 2.0, 30.0, 7u, Scale), static_cast<int32>(INDEX_NONE));
	TestEqual(TEXT("no models (the art is missing): our own mesh"), AOsdsTrees::PickModel({}, 10.0, 10.0, 25.0, 7u, Scale), static_cast<int32>(INDEX_NONE));
	TSet<int32> Seen;
	for (double Long = 2.0; Long < 30.0; Long += 1.5)
	for (double Height = 4.0; Height < 45.0; Height += 2.0)
	for (uint32 Hash = 0; Hash < 128; Hash += 32)
	{
		const double Short = 0.8 * Long;
		const int32 Pick = AOsdsTrees::PickModel(Two, Long, Short, Height, Hash, Scale);
		if (Pick == INDEX_NONE) continue;
		Seen.Add(Pick);
		const double Across = FMath::Max(Scale.X, Scale.Y) / Scale.Z, Narrow = FMath::Min(Scale.X, Scale.Y) / Scale.Z;
		if (Across > AOsdsTrees::ModelStretchMax + 1e-6 || Narrow < 1.0 / AOsdsTrees::ModelStretchMax - 1e-6) AddError(FString::Printf(TEXT("%.0f x %.0f m tree pulled %.2f / %.2f"), Long, Height, Across, Narrow));
		if (Scale.X * Two[Pick].SizeM.X > AOsdsTrees::ModelWidenMax * Long + 1e-6) AddError(FString::Printf(TEXT("%.0f x %.0f m tree drawn %.1f m wide"), Long, Height, Scale.X * Two[Pick].SizeM.X));
	}
	TestEqual(TEXT("both models are used"), Seen.Num(), 2);
	return true;
}

#if WITH_EDITOR
// Every tree model of the catalogue: its named maps are on its materials, the bare ones carry no leaves, and a model
// without Nanite has the level of detail asked for.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTreeModelsTest, "OSDS.World.Trees.Models",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOsdsTreeModelsTest::RunTest(const FString& Parameters)
{
	int32 Checked = 0;
	const TArray<FOsdsCarlaEntry>& All = OsdsCarlaCatalog::Entries();
	for (int32 i = 0; i < All.Num(); ++i)
	{
		const FOsdsCarlaEntry& E = All[i];
		if (!E.Kind.StartsWith(TEXT("tree_"))) continue;
		++Checked;
		TestEqual(*(E.Key + TEXT(": leaves only on a model that is in leaf")), E.LeafMaps.IsEmpty(), E.Kind == TEXT("tree_bare"));
		UStaticMesh* Mesh = OsdsCarlaCatalog::Mesh(i);
		if (!TestNotNull(*(E.Key + TEXT(" loads")), Mesh)) continue;
		TestTrue(*(E.Key + TEXT(": the level of detail exists")), Mesh->IsNaniteEnabled() || E.Lod < Mesh->GetNumLODs());
		TSet<FString> Names;
		for (const FStaticMaterial& Slot : Mesh->GetStaticMaterials())
		{
			if (!Slot.MaterialInterface) continue;
			TArray<FMaterialParameterInfo> Infos;
			TArray<FGuid> Ids;
			Slot.MaterialInterface->GetAllTextureParameterInfo(Infos, Ids);
			for (const FMaterialParameterInfo& Info : Infos)
			{
				UTexture* T = nullptr;
				if (Slot.MaterialInterface->GetTextureParameterValue(Info, T) && T) Names.Add(T->GetName());
			}
		}
		for (const auto& M : E.LeafMaps) TestTrue(*(E.Key + TEXT(" carries ") + M.Key), Names.Contains(M.Key));
		for (const auto& M : E.BarkMaps) TestTrue(*(E.Key + TEXT(" carries ") + M.Key), Names.Contains(M.Key));
	}
	if (Checked == 0) AddInfo(TEXT("Content/Carla is not fetched: our own trees only"));
	return true;
}
#endif

#endif
