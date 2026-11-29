// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "Gameplay/OsdsGaragePaint.h"
#include "Gameplay/OsdsPauseMenu.h"
#include "HAL/FileManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Presentation/OsdsCarPresentationComponent.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsGaragePaintSaveLoad, "OSDS.Garage.Paint.SaveLoad",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOsdsGaragePaintSaveLoad::RunTest(const FString& Parameters)
{
	const FString Miata(TEXT("nb2001_lowered"));
	const FString OtherCar(TEXT("mini15s"));
	const FString Dir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation"), FGuid::NewGuid().ToString());
	ON_SCOPE_EXIT { IFileManager::Get().DeleteDirectory(*Dir, false, true); };

	TestEqual(TEXT("Missing save defaults to the owner's paint"), OsdsGaragePaint::LoadChoice(Miata, Dir), 0);
	const auto Palette = OsdsGaragePaint::Choices(Miata);
	const int32 Red = Palette.IndexOfByPredicate([](const OsdsGaragePaint::FChoice& Choice) { return Choice.Id == TEXT("classic-red"); });
	if (!TestTrue(TEXT("The Miata has Classic Red"), Red > 0)) return false;
	TestTrue(TEXT("Save Classic Red"), OsdsGaragePaint::SaveChoice(Miata, Dir, Red));
	FString Saved;
	const FString Path = FPaths::Combine(Dir, TEXT("garage-paint-nb2001_lowered.txt"));
	TestTrue(TEXT("Choice was written to disk"), FFileHelper::LoadFileToString(Saved, *Path));
	TestEqual(TEXT("The file stores a stable palette id"), Saved, FString(TEXT("classic-red")));
	TestEqual(TEXT("Reload the Miata's choice"), OsdsGaragePaint::LoadChoice(Miata, Dir), Red);
	TestEqual(TEXT("Another car loads its default"), OsdsGaragePaint::LoadChoice(OtherCar, Dir), 0);
	TestFalse(TEXT("Unsupported cars cannot save a Miata choice"), OsdsGaragePaint::SaveChoice(OtherCar, Dir, Red));
	TestFalse(TEXT("An invalid choice cannot replace the save"), OsdsGaragePaint::SaveChoice(Miata, Dir, INDEX_NONE));
	TestEqual(TEXT("The last valid choice survives"), OsdsGaragePaint::LoadChoice(Miata, Dir), Red);

	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("OsdsGaragePaintTest"));
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	ON_SCOPE_EXIT { GEngine->DestroyWorldContext(World); World->DestroyWorld(false); };
	World->InitializeActorsForPlay(FURL());
	AOsdsCarPresentationActor* Actor = World->SpawnActor<AOsdsCarPresentationActor>();
	if (TestNotNull(TEXT("Miata presentation actor"), Actor) &&
		TestTrue(TEXT("Miata presentation loads"), Actor->Presentation->InitializeForCar(Miata)))
	{
		const FLinearColor Original = FLinearColor::FromSRGBColor(FColor::FromHex(TEXT("12301F")));
		const FLinearColor ClassicRed = FLinearColor::FromSRGBColor(FColor::FromHex(TEXT("B41520")));
		TArray<UStaticMeshComponent*> Meshes;
		Actor->GetComponents(Meshes);
		TSet<UMaterialInstanceDynamic*> PaintMaterials;
		const FHashedMaterialParameterInfo BaseColor(TEXT("BaseColor"));
		for (UStaticMeshComponent* Mesh : Meshes)
		{
			for (UMaterialInterface* Material : Mesh->GetMaterials())
			{
				UMaterialInstanceDynamic* Dynamic = Cast<UMaterialInstanceDynamic>(Material);
				FLinearColor Color;
				if (Dynamic && Dynamic->GetVectorParameterValue(BaseColor, Color) && Color.Equals(Original))
				{
					PaintMaterials.Add(Dynamic);
				}
			}
		}
		TestTrue(TEXT("The assembled car starts with the owner's green material"), !PaintMaterials.IsEmpty());
		TestTrue(TEXT("Saved Classic Red reaches a paint material"),
			OsdsGaragePaint::ApplyChoice(*Actor->Presentation, OsdsGaragePaint::LoadChoice(Miata, Dir)));
		for (const UMaterialInstanceDynamic* Material : PaintMaterials)
		{
			FLinearColor Color;
			TestTrue(TEXT("The green material turns Classic Red"), Material->GetVectorParameterValue(BaseColor, Color) && Color.Equals(ClassicRed));
		}
		TestTrue(TEXT("Owner's default can be restored"), OsdsGaragePaint::ApplyChoice(*Actor->Presentation, 0));
		for (const UMaterialInstanceDynamic* Material : PaintMaterials)
		{
			FLinearColor Color;
			TestTrue(TEXT("Reset restores the green material"), Material->GetVectorParameterValue(BaseColor, Color) && Color.Equals(Original));
		}
	}

	TestTrue(TEXT("Save reset to the default"), OsdsGaragePaint::SaveChoice(Miata, Dir, 0));
	TestEqual(TEXT("Restart still uses the owner's paint"), OsdsGaragePaint::LoadChoice(Miata, Dir), 0);
	TestTrue(TEXT("Write a retired palette id"), FFileHelper::SaveStringToFile(TEXT("retired"), *Path));
	TestEqual(TEXT("Unknown palette id falls back to the owner's paint"), OsdsGaragePaint::LoadChoice(Miata, Dir), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsGaragePaintPad, "OSDS.Garage.Paint.Pad",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOsdsGaragePaintPad::RunTest(const FString& Parameters)
{
	if (!TestTrue(TEXT("Slate is available"), FSlateApplication::IsInitialized())) return false;
	TArray<TPair<EOsdsMenuRow, int32>> Actions;
	const TSharedRef<SOsdsPauseMenu> Menu = SNew(SOsdsPauseMenu)
		.GetState_Lambda([]() { return FOsdsMenuState(); })
		.OnAction_Lambda([&Actions](EOsdsMenuRow Row, int32 Dir) { Actions.Emplace(Row, Dir); });
	auto Press = [&Menu](const FKey& Key)
	{
		return Menu->OnKeyDown(FGeometry(), FKeyEvent(Key, FModifierKeysState(), 0, false, 0, 0)).IsEventHandled();
	};

	Press(EKeys::Gamepad_RightShoulder);
	for (int32 Row = 0; Row < 5; ++Row) Press(EKeys::Gamepad_DPad_Down);
	TestEqual(TEXT("Gamepad reaches Body paint from the Drive menu"), Menu->GetSelectedRow(), EOsdsMenuRow::Paint);
	TestTrue(TEXT("Right on Body paint is handled"), Press(EKeys::Gamepad_DPad_Right));
	TestTrue(TEXT("Right asks the controller for the next paint"),
		Actions.Num() == 1 && Actions[0].Key == EOsdsMenuRow::Paint && Actions[0].Value == 1);
	return true;
}

#endif
