// Copyright OSDS contributors. All Rights Reserved.

// "Add your car" (pause menu, Your car): choose a .glb, choose how it drives, drive it. The work is in
// Vehicle/OsdsCarImport; these are its screens.

#include "Gameplay/OsdsPlayerController.h"

#include "Async/Async.h"
#include "Containers/Ticker.h"
#include "Engine/World.h"
#include "Gameplay/OsdsGameMode.h"
#include "Gameplay/OsdsPauseMenu.h"
#include "Gameplay/OsdsPlayerCameraManager.h"
#include "Gameplay/OsdsHUD.h"
#include "Gameplay/OsdsPreferences.h"
#include "Gameplay/OsdsRaceStart.h"
#include "Gameplay/OsdsRaceSubsystem.h"
#include "HAL/PlatformProcess.h"
#include "Misc/Paths.h"
#include "OsdsGameInstance.h"
#include "Presentation/OsdsCarAssets.h"
#include "Presentation/OsdsCarMaterialLibrary.h"
#include "Presentation/OsdsCarTextures.h"
#include "Vehicle/OsdsCarImport.h"

namespace
{
	SOsdsListMenu::FItem CarItem(OsdsTheme::EIcon Icon, const FString& Title, const FString& Note, const FString& Value = FString())
	{
		SOsdsListMenu::FItem Item;
		Item.Icon = Icon;
		Item.Title = Title;
		Item.Note = Note;
		Item.Value = Value;
		return Item;
	}

	const TCHAR* CarClassText(const FString& CarId, const FOsdsCarDefinition& Car)
	{
		if (Car.bPlayerCar) return TEXT("A car you added");
		if (CarId == TEXT("driftcar")) return TEXT("Drift car");
		return OsdsRaceStart::ClassOf(CarId) == EOsdsRaceCarClass::Road ? TEXT("Road car") : TEXT("Race car");
	}

	FString Megabytes(int64 Bytes) { return FString::Printf(TEXT("%.0f MB"), FMath::Max(1.0, Bytes / 1048576.0)); }
}

void AOsdsPlayerController::OpenAddCar(const FString& Problem)
{
	CloseOverlays();
	enum class EDo : uint8 { Pick, Model, Mine, Site };
	TArray<TPair<EDo, FString>> Does;
	TArray<SOsdsListMenu::FItem> Items;
	const UOsdsGameInstance* Instance = GetGameInstance<UOsdsGameInstance>();

	Items.Add(CarItem(OsdsTheme::EIcon::Search, TEXT("Choose a file"), TEXT("Find your car's .glb file on this PC")));
	Does.Emplace(EDo::Pick, FString());
	for (const OsdsCarImport::FFoundModel& Model : OsdsCarImport::FindModels(5))
	{
		Items.Add(CarItem(OsdsTheme::EIcon::Star, Model.Name, TEXT("New in your downloads: ") + FPaths::GetCleanFilename(Model.Path).Left(60), Megabytes(Model.Bytes)));
		Does.Emplace(EDo::Model, Model.Path);
	}
	for (const FString& Id : OsdsCarImport::ImportedIds())
	{
		const FOsdsCarDefinition* Car = Instance ? Instance->FindCarDefinition(Id) : nullptr;
		Items.Add(CarItem(OsdsTheme::EIcon::Car, Car ? Car->Name : Id, TEXT("Your car: drive it, turn it or remove it")));
		Does.Emplace(EDo::Mine, Id);
	}
	Items.Add(CarItem(OsdsTheme::EIcon::Map, TEXT("Make a car with Meshy"), TEXT("Opens meshy.ai in your web browser. Describe a car, then download it as GLB")));
	Does.Emplace(EDo::Site, FString());

	TSharedRef<SOsdsListMenu> List = SNew(SOsdsListMenu)
		.Title(TEXT("Add your car"))
		.Help(Problem.IsEmpty() ? TEXT("Pick a 3D model of a car. The game finds its wheels and fits it for you.") : Problem)
		.Footer(TEXT("Works with any .glb model of a car standing on four wheels. Your file stays on this PC."))
		.Items(Items)
		.bPad(bUsingGamepad)
		.OnChoose_Lambda([this, Does](int32 Index)
		{
			if (!Does.IsValidIndex(Index)) return;
			const FString Text = Does[Index].Value;
			switch (Does[Index].Key)
			{
			case EDo::Pick:
				if (const FString File = OsdsCarImport::PickFile(); !File.IsEmpty()) OpenAddCarDrives(File);
				break;
			case EDo::Model: OpenAddCarDrives(Text); break;
			case EDo::Mine: OpenAddedCar(Text); break;
			case EDo::Site: FPlatformProcess::LaunchURL(TEXT("https://www.meshy.ai"), nullptr, nullptr); break;
			}
		})
		.OnBack_Lambda([this]() { LeaveSubScreen(); });
	ListPanel = List;
	ShowOverlay(List, List);
}

void AOsdsPlayerController::OpenCarList()
{
	AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	const UOsdsGameInstance* Instance = GetGameInstance<UOsdsGameInstance>();
	if (!Mode || !Instance) return;
	CloseOverlays();
	const FString Now = Mode->GetCarId();
	TArray<FString> Ids;
	TArray<SOsdsListMenu::FItem> Items;
	for (const FString& Id : Instance->GetAvailableCarIds())
	{
		const FOsdsCarDefinition* Car = Instance->FindCarDefinition(Id);
		if (!Car) continue;
		Ids.Add(Id);
		Items.Add(CarItem(Id == Now ? OsdsTheme::EIcon::Star : OsdsTheme::EIcon::Car, Car->Name,
			Id == Now ? TEXT("You are driving it") : CarClassText(Id, *Car), FString::Printf(TEXT("%.0f lb"), Car->MassKg * 2.20462)));
	}
	TSharedRef<SOsdsListMenu> List = SNew(SOsdsListMenu)
		.Title(TEXT("Choose your car"))
		.Help(TEXT("Only the car you pick is loaded. You keep your place on the road."))
		.Items(Items)
		.bPad(bUsingGamepad)
		.OnChoose_Lambda([this, Ids](int32 Index)
		{
			if (!Ids.IsValidIndex(Index)) return;
			CloseOverlays();
			SwitchCar(Ids[Index]);
		})
		.OnBack_Lambda([this]() { LeaveSubScreen(); });
	ListPanel = List;
	ShowOverlay(List, List);
}

void AOsdsPlayerController::SwitchCar(const FString& CarId, bool bRemember)
{
	const AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	const UOsdsGameInstance* Instance = GetGameInstance<UOsdsGameInstance>();
	const FOsdsCarDefinition* Car = Instance ? Instance->FindCarDefinition(CarId) : nullptr;
	StopCarSwitch(); // the last one asked for counts, also when it is the car being driven
	if (!Mode || !Car || CarId == Mode->GetCarId()) return;
	CarLoading = CarId;
	bCarReady = false;
	ShowMessage(FString::Printf(TEXT("Loading %s..."), *Car->Name), 60.f);

	struct FSwitch
	{
		FString CarId, From;
		int32 Serial = 0;
		bool bRemember = false, bRace = false, bListed = false;
		TArray<OsdsCarTextures::FWanted> Pictures; // still to load, the last first
	};
	const TSharedRef<FSwitch> S = MakeShared<FSwitch>();
	S->CarId = CarId;
	S->From = Mode->GetCarId();
	S->Serial = CarSwitchSerial;
	S->bRemember = bRemember;
	auto IsRacing = [](const UWorld* World)
	{
		const UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(World);
		return Race && (Race->IsOn() || Race->IsRaceAsked());
	};
	S->bRace = IsRacing(GetWorld());
	// The world may be paused behind a menu, and its timers with it: the core ticker is not.
	const TWeakObjectPtr<AOsdsPlayerController> Weak(this);
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Weak, S, IsRacing](float)
	{
		AOsdsPlayerController* Self = Weak.Get();
		if (!Self || Self->CarSwitchSerial != S->Serial) return false;
		UWorld* World = Self->GetWorld();
		AOsdsGameMode* Drive = World ? World->GetAuthGameMode<AOsdsGameMode>() : nullptr;
		const UOsdsGameInstance* Cars = Self->GetGameInstance<UOsdsGameInstance>();
		const FOsdsCarDefinition* New = Cars ? Cars->FindCarDefinition(S->CarId) : nullptr;
		// Given up: the place was left (no car), another car came by another way, a race began, or the car was removed.
		if (!Drive || !New || World->bIsTearingDown || !Self->GetPawn() || Drive->GetCarId() != S->From
			|| (IsRacing(World) && !S->bRace))
		{
			Self->StopCarSwitch();
			return false;
		}
		constexpr double BudgetMs = 6.0; // a frame (estimate: under half a frame at 60 fps)
		if (!OsdsCarAssets::StepBuild(S->CarId, BudgetMs)) return true;
		if (!S->bListed)
		{
			S->bListed = true;
			FString Error;
			if (const TSharedPtr<FOsdsBuiltCar> Built = OsdsCarAssets::Get(S->CarId, Error)) S->Pictures = OsdsCarTextures::PicturesOf(*Built);
		}
		// Its pictures: read on workers, three ahead, and made into textures here.
		using EKind = OsdsCarTextures::EKind;
		const double End = FPlatformTime::Seconds() + BudgetMs / 1000.0;
		while (!S->Pictures.IsEmpty())
		{
			for (int32 I = S->Pictures.Num() - 1; I >= FMath::Max(S->Pictures.Num() - 3, 0); --I)
			{
				const OsdsCarTextures::FWanted& Ahead = S->Pictures[I];
				OsdsCarMaterials::ReadTextureAsync(Ahead.File, Ahead.Kind == EKind::Colour, Ahead.Kind == EKind::Normal);
			}
			const OsdsCarTextures::FWanted& Next = S->Pictures.Last();
			if (!OsdsCarMaterials::IsTextureRead(Next.File, Next.Kind == EKind::Colour, Next.Kind == EKind::Normal)) return true;
			OsdsCarMaterials::LoadTexture(Next.File, Next.Kind == EKind::Colour, Next.Kind == EKind::Normal);
			S->Pictures.Pop();
			if (FPlatformTime::Seconds() > End) return true;
		}
		// Not under a menu, and not while the present car is being put down.
		if (Self->IsOverlayOpen() || !Drive->IsDriveReady())
		{
			// It waits for the menu, not for the disk: no "Loading ..." any more (the menu's Car row says it is ready).
			if (!Self->bCarReady)
			{
				Self->bCarReady = true;
				if (AOsdsHUD* Hud = Self->GetSimHUD(); Hud && Hud->GetMessage().StartsWith(TEXT("Loading "))) Hud->ShowMessage(TEXT("The car is ready"), 1.f);
			}
			return true;
		}
		Self->StopCarSwitch();
		if (S->bRemember) OsdsPreferences::SetString(TEXT("car"), S->CarId);
		Drive->RespawnCar(Self, S->CarId);
		Self->ShowMessage(FString::Printf(TEXT("Car · %s"), *New->Name), 3.f);
		return false;
	}));
}

void AOsdsPlayerController::StopCarSwitch()
{
	++CarSwitchSerial;
	if (CarLoading.IsEmpty()) return;
	CarLoading.Reset();
	bCarReady = false;
	// In place of its own message only: a race's stays. (An empty one would drop the race's queue.)
	if (AOsdsHUD* Hud = GetSimHUD(); Hud && Hud->GetMessage().StartsWith(TEXT("Loading "))) Hud->ShowMessage(TEXT("Keeping your car"), 2.f);
}

void AOsdsPlayerController::OpenAddCarDrives(const FString& File)
{
	CloseOverlays();
	TArray<FString> Ids;
	TArray<SOsdsListMenu::FItem> Items;
	if (const UOsdsGameInstance* Instance = GetGameInstance<UOsdsGameInstance>())
	{
		for (const FString& Id : Instance->GetAvailableCarIds())
		{
			const FOsdsCarDefinition* Car = Instance->FindCarDefinition(Id);
			if (!Car || Car->bPlayerCar) continue;
			Ids.Add(Id);
			Items.Add(CarItem(OsdsTheme::EIcon::Car, Car->Name, TEXT("Same engine, grip, gearbox and sound"), FString::Printf(TEXT("%.0f lb"), Car->MassKg * 2.20462)));
		}
	}
	TSharedRef<SOsdsListMenu> List = SNew(SOsdsListMenu)
		.Title(TEXT("How should it drive?"))
		.Help(FString::Printf(TEXT("%s will drive and sound like the car you pick, and be about its size."), *OsdsCarImport::NameFromFile(File)))
		.Items(Items)
		.bPad(bUsingGamepad)
		.OnChoose_Lambda([this, Ids, File](int32 Index) { if (Ids.IsValidIndex(Index)) StartAddCar(File, Ids[Index]); })
		.OnBack_Lambda([this]() { OpenAddCar(); });
	ListPanel = List;
	ShowOverlay(List, List);
}

void AOsdsPlayerController::StartAddCar(const FString& File, const FString& BaseCarId)
{
	if (bAddingCar) return;
	bAddingCar = true;
	const TSharedRef<SWidget> Busy = ShowCarBusy(TEXT("Fitting your car"), TEXT("Finding the wheels and the front. A big model can take a minute."));
	const TWeakObjectPtr<AOsdsPlayerController> Weak(this);
	const TWeakPtr<SWidget> WeakBusy(Busy);
	Async(EAsyncExecution::Thread, [Weak, WeakBusy, File, BaseCarId]()
	{
		const OsdsCarImport::FResult Result = OsdsCarImport::Import(File, BaseCarId);
		AsyncTask(ENamedThreads::GameThread, [Weak, WeakBusy, Result]()
		{
			AOsdsPlayerController* Self = Weak.Get();
			if (!Self) return;
			Self->bAddingCar = false;
			// Left with B meanwhile: the car is still added, and the drive goes on undisturbed.
			const bool bWatching = WeakBusy.IsValid() && Self->ListPanel == WeakBusy.Pin();
			if (!Result.bOk)
			{
				if (bWatching) Self->OpenAddCar(Result.Problem);
				else Self->ShowMessage(Result.Problem, 6.f);
				return;
			}
			FString Error;
			UOsdsGameInstance* Instance = Self->GetGameInstance<UOsdsGameInstance>();
			if (!Instance || !Instance->ReloadCarDefinition(Result.Id, Error)) return;
			if (bWatching) Self->DriveAddedCar(Result.Id);
			else Self->ShowMessage(Result.Name + TEXT(" is ready: Menu, Your car"), 5.f);
		});
	});
}

TSharedRef<SWidget> AOsdsPlayerController::ShowCarBusy(const FString& Title, const FString& Help)
{
	CloseOverlays();
	TSharedRef<SOsdsListMenu> Busy = SNew(SOsdsListMenu)
		.Title(Title)
		.Help(Help)
		.Items({ CarItem(OsdsTheme::EIcon::Car, TEXT("Please wait"), TEXT("B goes back to the menu; the game carries on with your car")) })
		.bPad(bUsingGamepad)
		.OnBack_Lambda([this]() { LeaveSubScreen(); });
	ListPanel = Busy;
	ShowOverlay(Busy, Busy);
	return Busy;
}

void AOsdsPlayerController::DriveAddedCar(const FString& CarId)
{
	const TWeakPtr<SWidget> Busy(ShowCarBusy(TEXT("Bringing your car"), TEXT("Nearly there.")));
	OsdsCarAssets::PrepareAsync(CarId);
	// The world is paused behind the menu, so its timers stand still: the core ticker does not.
	const TWeakObjectPtr<AOsdsPlayerController> Weak(this);
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Weak, Busy, CarId](float)
	{
		AOsdsPlayerController* Self = Weak.Get();
		if (!Self || !Busy.IsValid() || Self->ListPanel != Busy.Pin()) return false;
		if (!OsdsCarAssets::IsReadyToGet(CarId)) return true;
		AOsdsGameMode* Mode = Self->GetWorld() ? Self->GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
		if (!Mode) return false;
		Self->CloseOverlays();
		Mode->RespawnCar(Self, CarId);
		OsdsPreferences::SetString(TEXT("car"), CarId);
		// Show it: from behind.
		if (AOsdsPlayerCameraManager* Camera = Self->GetSimCamera()) Camera->SetView(EOsdsView::Chase);
		const UOsdsGameInstance* Instance = Self->GetGameInstance<UOsdsGameInstance>();
		const FOsdsCarDefinition* Car = Instance ? Instance->FindCarDefinition(CarId) : nullptr;
		Self->ShowMessage(FString::Printf(TEXT("%s · facing the wrong way? Menu, Your car, Add your car"), Car ? *Car->Name : *CarId), 7.f);
		return false;
	}), 0.1f);
}

void AOsdsPlayerController::OpenAddedCar(const FString& CarId)
{
	CloseOverlays();
	const UOsdsGameInstance* Instance = GetGameInstance<UOsdsGameInstance>();
	const FOsdsCarDefinition* Car = Instance ? Instance->FindCarDefinition(CarId) : nullptr;
	const FString Name = Car ? Car->Name : CarId;
	TSharedRef<SOsdsListMenu> List = SNew(SOsdsListMenu)
		.Title(Name)
		.Help(TEXT("A car you added."))
		.Items({
			CarItem(OsdsTheme::EIcon::Drive, TEXT("Drive it"), TEXT("Change to this car here")),
			CarItem(OsdsTheme::EIcon::Route, TEXT("Turn it round"), TEXT("If it drives backwards: swap the front and the back")),
			CarItem(OsdsTheme::EIcon::Route, TEXT("Stand it up"), TEXT("If it lies on its side or its roof: try the next way up")),
			CarItem(OsdsTheme::EIcon::Back, TEXT("Remove it"), TEXT("Takes it out of the game. Your own file stays where it is")) })
		.bPad(bUsingGamepad)
		.OnChoose_Lambda([this, CarId](int32 Index)
		{
			FString Error;
			if (Index == 0) DriveAddedCar(CarId);
			else if (Index == 1)
			{
				if (!OsdsCarImport::TurnRound(CarId, Error)) { ShowMessage(TEXT("That didn't work: ") + Error, 4.f); return; }
				OsdsCarAssets::Forget(CarId);
				DriveAddedCar(CarId);
			}
			else if (Index == 2) StandCarUp(CarId);
			else if (Index == 3) OpenRemoveCar(CarId);
		})
		.OnBack_Lambda([this]() { OpenAddCar(); });
	ListPanel = List;
	ShowOverlay(List, List);
}

void AOsdsPlayerController::StandCarUp(const FString& CarId)
{
	if (bAddingCar) return;
	bAddingCar = true;
	const TWeakPtr<SWidget> WeakBusy(ShowCarBusy(TEXT("Standing it up"), TEXT("Looking for another side with four wheels under it. A big model can take a minute.")));
	const TWeakObjectPtr<AOsdsPlayerController> Weak(this);
	Async(EAsyncExecution::Thread, [Weak, WeakBusy, CarId]()
	{
		FString Error;
		const bool bOk = OsdsCarImport::StandUp(CarId, Error);
		AsyncTask(ENamedThreads::GameThread, [Weak, WeakBusy, CarId, bOk, Error]()
		{
			if (bOk) OsdsCarAssets::Forget(CarId);
			AOsdsPlayerController* Self = Weak.Get();
			if (!Self) return;
			Self->bAddingCar = false;
			const bool bWatching = WeakBusy.IsValid() && Self->ListPanel == WeakBusy.Pin();
			if (bOk && bWatching) { Self->DriveAddedCar(CarId); return; }
			if (bWatching) Self->OpenAddedCar(CarId);
			if (!bOk) Self->ShowMessage(TEXT("That didn't work: ") + Error, 4.f);
		});
	});
}

void AOsdsPlayerController::OpenRemoveCar(const FString& CarId)
{
	CloseOverlays();
	const UOsdsGameInstance* Known = GetGameInstance<UOsdsGameInstance>();
	const FOsdsCarDefinition* Car = Known ? Known->FindCarDefinition(CarId) : nullptr;
	TSharedRef<SOsdsListMenu> List = SNew(SOsdsListMenu)
		.Title(FString::Printf(TEXT("Remove %s?"), Car ? *Car->Name : *CarId))
		.Help(TEXT("You can add it again from your own file."))
		.Items({
			CarItem(OsdsTheme::EIcon::Car, TEXT("Keep it"), TEXT("Back to the car")),
			CarItem(OsdsTheme::EIcon::Back, TEXT("Remove it"), TEXT("Delete the game's copy")) })
		.bPad(bUsingGamepad)
		.OnChoose_Lambda([this, CarId](int32 Index)
		{
			if (Index != 1) { OpenAddedCar(CarId); return; }
			UOsdsGameInstance* Instance = GetGameInstance<UOsdsGameInstance>();
			AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
			if (!Instance || !Mode) return;
			// Out of it first: into the game's first car.
			if (Mode->GetCarId() == CarId)
			{
				const TArray<FString> Ids = Instance->GetAvailableCarIds();
				const FString* Other = Ids.FindByPredicate([&CarId](const FString& Id) { return Id != CarId; });
				if (!Other) return;
				const FString Next = *Other;
				Mode->RespawnCar(this, Next);
				OsdsPreferences::SetString(TEXT("car"), Next);
			}
			FString Error;
			OsdsCarAssets::Forget(CarId);
			if (!OsdsCarImport::Remove(CarId, Error)) { OpenAddCar(TEXT("The car couldn't be removed: ") + Error); return; }
			Instance->ForgetPlayerCar(CarId);
			OpenAddCar();
		})
		.OnBack_Lambda([this, CarId]() { OpenAddedCar(CarId); });
	ListPanel = List;
	ShowOverlay(List, List);
}
