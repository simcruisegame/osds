// Copyright OSDS contributors. All Rights Reserved.

#include "MaterialDomain.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/AutomationTest.h"
#include "UObject/Package.h"
#include "World/OsdsWorldResources.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsSurfaceWeatherTest
{
	/** The value set on the instance itself; -1 when it has none. */
	float Own(const UMaterialInstanceDynamic* M, const TCHAR* Name)
	{
		for (const FScalarParameterValue& P : M->ScalarParameterValues)
		{
			if (P.ParameterInfo.Name == FName(Name)) return P.ParameterValue;
		}
		return -1.0f;
	}
}

// The rain and the tide go to the tiles' own materials by a list, not by a search of every object (a freeze of about
// 0.1 s every 3 s in Chicago, 2026-12-23), and a steady sky writes nothing at all.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSurfaceWeatherTest, "OSDS.World.SurfaceWeather",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsSurfaceWeatherTest::RunTest(const FString&)
{
	using namespace OsdsSurfaceWeatherTest;
	UOsdsWorldResources* Resources = NewObject<UOsdsWorldResources>(GetTransientPackage());
	UMaterialInterface* Base = UMaterial::GetDefaultMaterial(MD_Surface);
	auto Make = [&](EOsdsTileLayer Layer)
	{
		UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(Base, Resources);
		Resources->AddLayerInstance(Layer, M);
		return M;
	};
	UMaterialInstanceDynamic* Road = Make(EOsdsTileLayer::Asphalt);
	UMaterialInstanceDynamic* Sea = Make(EOsdsTileLayer::Water);
	UMaterialInstanceDynamic* Props = Make(EOsdsTileLayer::Props);
	TestEqual(TEXT("before any weather the road keeps its own look"), Own(Road, TEXT("Wet")), -1.0f);

	FOsdsSurfaceWeather Rain;
	Rain.Wet = 0.6f;
	TestEqual(TEXT("rain: the road only"), Resources->SetSurfaceWeather(Rain), 1);
	TestEqual(TEXT("the road is wet"), Own(Road, TEXT("Wet")), 0.6f);
	TestEqual(TEXT("the props are not"), Own(Props, TEXT("Wet")), -1.0f);
	TestEqual(TEXT("no sea data: the sea keeps its own level"), Own(Sea, TEXT("SeaLevelCm")), -1.0f);
	TestEqual(TEXT("the same rain again writes nothing"), Resources->SetSurfaceWeather(Rain), 0);

	// A tile that comes later is wet from its first frame.
	UMaterialInstanceDynamic* Later = Make(EOsdsTileLayer::Terrain);
	TestEqual(TEXT("a later tile"), Own(Later, TEXT("Wet")), 0.6f);

	Rain.Sea = FOsdsSeaSurface{ 53.0f, 2.0f, FLinearColor(0.f, 1.f, 0.f, 0.f) };
	TestTrue(TEXT("a new tide is written"), Resources->SetSurfaceWeather(Rain) > 0);
	TestEqual(TEXT("the sea level"), Own(Sea, TEXT("SeaLevelCm")), 53.0f);
	TestEqual(TEXT("the waves"), Own(Sea, TEXT("WaveScale")), 2.0f);

	// The same instance twice is one entry.
	Resources->AddLayerInstance(EOsdsTileLayer::Asphalt, Road);
	int32 Roads = 0;
	Resources->ForEachLayerInstance(EOsdsTileLayer::Asphalt, [&Roads](UMaterialInstanceDynamic&) { ++Roads; });
	TestEqual(TEXT("one road"), Roads, 1);
	return true;
}

#endif
