// Copyright OSDS contributors. All Rights Reserved.

#include "Presentation/OsdsCarTextures.h"

#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "Gameplay/OsdsRaceSubsystem.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Presentation/OsdsCarAssets.h"
#include "Presentation/OsdsCarMaterialLibrary.h"
#include "Presentation/OsdsCarModelRig.h"
#include "Presentation/OsdsCarPresentationComponent.h"
#include "UObject/Package.h"
#include "World/OsdsGroundSkin.h"
#include "World/OsdsWorldResources.h"
#include "World/OsdsWorldTile.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	using namespace OsdsCarTextures;

	constexpr EAutomationTestFlags TextureFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter;

	/** A new PNG in the tests' folder; empty when it could not be written. */
	FString WritePng(const TCHAR* Name, TArray<FColor>& Pixels, int32 W, int32 H)
	{
		const FString File = FPaths::Combine(FPaths::AutomationTransientDir(), TEXT("CarTextures"), Name);
		TArray64<uint8> Bytes;
		const FImageView View(Pixels.GetData(), W, H, 1, ERawImageFormat::BGRA8, EGammaSpace::sRGB);
		return FImageUtils::CompressImage(Bytes, TEXT("png"), View) && FFileHelper::SaveArrayToFile(Bytes, *File) ? File : FString();
	}

	TArray<FColor> Plain(FColor Colour, int32 Num)
	{
		TArray<FColor> Out;
		Out.Init(Colour, Num);
		return Out;
	}

	/** Steps the pictures as the game's frames do, at most 60 s. No step makes more than one texture. */
	bool PumpUntilIdle()
	{
		const double Until = FPlatformTime::Seconds() + 60.0;
		while (!IsIdle() && FPlatformTime::Seconds() < Until)
		{
			Pump();
			FPlatformProcess::Sleep(0.001f);
		}
		return IsIdle();
	}

	FVector3f NormalAt(const FPicture& P, int32 Level, int32 Texel)
	{
		uint8 R[16], G[16];
		UnpackChannel(&P.Mips[Level][0], R);
		UnpackChannel(&P.Mips[Level][8], G);
		const float X = R[Texel] / 127.5f - 1.f, Y = G[Texel] / 127.5f - 1.f;
		return FVector3f(X, Y, FMath::Sqrt(FMath::Max(0.f, 1.f - X * X - Y * Y)));
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarTexturesPixelsTest, "OSDS.Presentation.CarTextures.PixelsAndMips", TextureFlags)
bool FOsdsCarTexturesPixelsTest::RunTest(const FString&)
{
	// Left half dark red, right half light grey; every block is one colour until the 4 x 4 level.
	const FColor Left(120, 20, 24, 255), Right(200, 204, 198, 255);
	TArray<FColor> Pixels;
	for (int32 i = 0; i < 64 * 64; ++i) Pixels.Add(i % 64 < 32 ? Left : Right);
	const FString File = WritePng(TEXT("halves.png"), Pixels, 64, 64);
	FPicture P;
	if (!TestTrue(TEXT("a PNG is read and packed"), !File.IsEmpty() && Read(File, EKind::Colour, 0.0, P))) return false;
	TestTrue(TEXT("opaque colour is BC1, sRGB"), P.Format == PF_DXT1 && P.bSRGB && P.Width == 64 && P.Height == 64);
	if (!TestEqual(TEXT("mips down to one texel"), P.Mips.Num(), 7)) return false;
	TestEqual(TEXT("64 px: 16 x 16 blocks of 8 bytes"), P.Mips[0].Num(), 2048);
	TestEqual(TEXT("1 px: one block"), P.Mips[6].Num(), 8);
	auto Near = [](const FColor& A, const FColor& B, int32 Step) { return FMath::Abs(A.R - B.R) <= Step && FMath::Abs(A.G - B.G) <= Step && FMath::Abs(A.B - B.B) <= Step; };
	FColor Block[16];
	OsdsGroundSkin::UnpackBlock(&P.Mips[0][0], Block);
	TestTrue(TEXT("the left colour"), Near(Block[5], Left, 8));
	OsdsGroundSkin::UnpackBlock(&P.Mips[0][15 * 8], Block);
	TestTrue(TEXT("the right colour"), Near(Block[5], Right, 8));
	// The last mip is the mean of the light, not of the numbers.
	const FColor Mean = ((FLinearColor(Left) + FLinearColor(Right)) * 0.5f).ToFColor(true);
	OsdsGroundSkin::UnpackBlock(&P.Mips[6][0], Block);
	TestTrue(FString::Printf(TEXT("one texel is the mean light (%d %d %d, wanted %d %d %d)"), Block[0].R, Block[0].G, Block[0].B, Mean.R, Mean.G, Mean.B), Near(Block[0], Mean, 9));

	// A mask is averaged as numbers and is not sRGB.
	FPicture Mask;
	TestTrue(TEXT("the same file as a mask"), Read(File, EKind::Mask, 0.0, Mask));
	OsdsGroundSkin::UnpackBlock(&Mask.Mips.Last()[0], Block);
	TestTrue(TEXT("a mask is linear"), !Mask.bSRGB && Mask.Format == PF_DXT1 && Near(Block[0], FColor(160, 112, 111), 8));

	// Alpha: BC3, and the alpha comes back.
	TArray<FColor> Glass;
	for (int32 i = 0; i < 16; ++i) Glass.Add(FColor(90, 90, 90, static_cast<uint8>(i * 17)));
	FPicture A;
	TestTrue(TEXT("with alpha"), Pack(MoveTemp(Glass), 4, 4, EKind::Colour, 4, A) && A.Format == PF_DXT5 && A.Mips[0].Num() == 16);
	uint8 Alpha[16];
	UnpackChannel(A.Mips[0].GetData(), Alpha);
	int32 Worst = 0;
	for (int32 i = 0; i < 16; ++i) Worst = FMath::Max(Worst, FMath::Abs(Alpha[i] - i * 17));
	TestTrue(FString::Printf(TEXT("alpha 0 to 255 in eight steps (worst %d)"), Worst), Worst <= 19);

	// A size that is not whole blocks stays plain BGRA.
	FPicture Odd;
	TestTrue(TEXT("6 x 5 px"), Pack(Plain(Left, 30), 6, 5, EKind::Colour, 64, Odd) && Odd.Format == PF_B8G8R8A8 && Odd.Mips[0].Num() == 120);
	TestFalse(TEXT("no file, no picture"), Read(File + TEXT(".none"), EKind::Colour, 0.0, Odd));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarTexturesNormalTest, "OSDS.Presentation.CarTextures.NormalMap", TextureFlags)
bool FOsdsCarTexturesNormalTest::RunTest(const FString&)
{
	// glTF: +Y is up, so a slope to +Y has a large green. Unreal wants it the other way round.
	auto Texel = [](const FVector3f& N) { return FColor(static_cast<uint8>(FMath::RoundToInt((N.X + 1.f) * 127.5f)), static_cast<uint8>(FMath::RoundToInt((N.Y + 1.f) * 127.5f)), static_cast<uint8>(FMath::RoundToInt((N.Z + 1.f) * 127.5f)), 255); };
	const FVector3f Up(0.3f, 0.6f, FMath::Sqrt(1.f - 0.45f));
	TArray<FColor> One = Plain(Texel(Up), 64 * 64);
	const FString File = WritePng(TEXT("normal.png"), One, 64, 64);
	FPicture P;
	if (!TestTrue(TEXT("read from a file"), !File.IsEmpty() && Read(File, EKind::Normal, 0.0, P))) return false;
	TestTrue(TEXT("BC5, linear"), P.Format == PF_BC5 && !P.bSRGB && P.Mips[0].Num() == 16 * 16 * 16);
	const FVector3f Got = NormalAt(P, 0, 7);
	TestTrue(FString::Printf(TEXT("red kept, green turned, no colour curve (%.3f %.3f)"), Got.X, Got.Y), FMath::Abs(Got.X - 0.3f) < 0.01f && FMath::Abs(Got.Y + 0.6f) < 0.01f);

	// Columns that lean 45 degrees left and 15 degrees right: the mean direction leans, and is one long again.
	const FVector3f L(-FMath::Sin(UE_PI / 4.f), 0.f, FMath::Cos(UE_PI / 4.f)), R(FMath::Sin(UE_PI / 12.f), 0.f, FMath::Cos(UE_PI / 12.f));
	TArray<FColor> Two;
	for (int32 i = 0; i < 64; ++i) Two.Add(Texel(i % 2 ? R : L));
	TestTrue(TEXT("packed"), Pack(MoveTemp(Two), 8, 8, EKind::Normal, 8, P));
	const FVector3f Want = (L + R).GetSafeNormal(), Mean = NormalAt(P, 1, 0);
	TestTrue(FString::Printf(TEXT("the mip is the mean direction (%.3f, wanted %.3f)"), Mean.X, Want.X), FMath::Abs(Mean.X - Want.X) < 0.015f);

	// The channel packer: eight even steps between the ends, so at most a fourteenth of the range off.
	uint8 In[16], Bytes[8], Back[16];
	for (int32 i = 0; i < 16; ++i) In[i] = static_cast<uint8>(40 + (i * 37) % 141);
	PackChannel(In, Bytes);
	UnpackChannel(Bytes, Back);
	int32 Worst = 0;
	for (int32 i = 0; i < 16; ++i) Worst = FMath::Max(Worst, FMath::Abs(In[i] - Back[i]));
	TestTrue(FString::Printf(TEXT("a channel comes back (worst %d)"), Worst), Worst <= 11);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarTexturesSizeTest, "OSDS.Presentation.CarTextures.Size", TextureFlags)
bool FOsdsCarTexturesSizeTest::RunTest(const FString&)
{
	TestEqual(TEXT("a 4096 body picture over 7 m of car"), SideFor(4096, 4096, 7.3), 2048);
	TestEqual(TEXT("over 2 m"), SideFor(4096, 4096, 2.0), 1024);
	TestEqual(TEXT("over 10 cm"), SideFor(4096, 4096, 0.1), 64);
	TestEqual(TEXT("never larger than the file"), SideFor(256, 256, 7.3), 256);
	TestEqual(TEXT("not known: only the cap"), SideFor(4096, 2048, 0.0), 2048);
	for (const double Span : { 0.3, 1.0, 2.0, 4.0 })
	{
		TestTrue(TEXT("the texels the screen shows are there"), SideFor(4096, 4096, Span) >= Span * PixelsPerMetre);
	}

	// A metre square that uses half the picture each way: the whole width is two metres.
	FOsdsRigSection Square;
	Square.Positions = { FVector3f(0, 0, 0), FVector3f(100, 0, 0), FVector3f(100, 100, 0), FVector3f(0, 100, 0) };
	Square.UV0 = { FVector2f(0, 0), FVector2f(0.5f, 0), FVector2f(0.5f, 0.5f), FVector2f(0, 0.5f) };
	Square.Indices = { 0, 1, 2, 0, 2, 3 };
	TestNearlyEqual(TEXT("metres a picture width"), MeasureSpanM({ &Square }), 2.0, 1e-4);

	// The memory of a 4096 picture kept at 2048, in bytes: 64 MiB of BGRA before.
	FPicture P;
	TestTrue(TEXT("packed"), Pack(Plain(FColor(80, 80, 80, 255), 4096 * 4096), 4096, 4096, EKind::Mask, 2048, P));
	TestTrue(TEXT("2048 with 12 mips"), P.Width == 2048 && P.Mips.Num() == 12);
	TestTrue(FString::Printf(TEXT("2.7 MiB (%.2f)"), P.Bytes() / 1048576.0), P.Bytes() > 2796000 && P.Bytes() < 2797000);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarTexturesQueueTest, "OSDS.Presentation.CarTextures.Queue", TextureFlags)
bool FOsdsCarTexturesQueueTest::RunTest(const FString&)
{
	if (!TestTrue(TEXT("nothing is left from before"), PumpUntilIdle())) return false;
	TArray<FColor> A = Plain(FColor(200, 30, 30), 256 * 256), B = Plain(FColor(30, 200, 30), 256 * 256), Big = Plain(FColor(30, 30, 200), 2048 * 2048);
	const FString FileA = WritePng(TEXT("a.png"), A, 256, 256), FileB = WritePng(TEXT("b.png"), B, 256, 256), FileBig = WritePng(TEXT("big.png"), Big, 2048, 2048);
	if (!TestTrue(TEXT("the test's files"), !FileA.IsEmpty() && !FileB.IsEmpty() && !FileBig.IsEmpty())) return false;
	const FString One = TEXT("test-one"), Two = TEXT("test-two"), Three = TEXT("test-three");
	const FCounts Before = Counts();

	// Two cars that share a picture: one read, one texture.
	TestTrue(TEXT("asked for, not here yet"), Want(One, { { FileA, EKind::Colour, 0.0 }, { FileB, EKind::Colour, 0.0 } }) == EState::Waiting);
	TestTrue(TEXT("the second car waits too"), Want(Two, { { FileA, EKind::Colour, 0.0 } }) == EState::Waiting);
	TestNull(TEXT("no texture before it is ready"), Find(FileA, EKind::Colour));
	TestTrue(TEXT("done"), PumpUntilIdle());
	TestTrue(TEXT("both ready"), Want(One, {}) == EState::Ready && Want(Two, {}) == EState::Ready);
	TestEqual(TEXT("two files read, not three"), Counts().Read - Before.Read, 2);
	TestEqual(TEXT("two textures made"), Counts().Made - Before.Made, 2);
	TestEqual(TEXT("none on the game thread"), Counts().ReadOnGameThread, Before.ReadOnGameThread);
	const UTexture2D* Texture = Find(FileA, EKind::Colour);
	if (TestNotNull(TEXT("the texture"), Texture)) TestTrue(TEXT("its format"), Texture->GetPixelFormat() == PF_DXT1 && Texture->SRGB && Texture->GetSizeX() == 256);
	Cancel(One);
	TestNotNull(TEXT("the shared picture stays for the second car"), Find(FileA, EKind::Colour));
	TestNull(TEXT("the first car's own goes"), Find(FileB, EKind::Colour));
	Cancel(Two);
	TestNull(TEXT("the last car gone, the picture goes"), Find(FileA, EKind::Colour));

	// Cancelled while it loads, and while it waits in the row.
	const int32 Made = Counts().Made;
	Want(Three, { { FileBig, EKind::Colour, 0.0 } });
	Pump(); // the big one is being read
	Want(Two, { { FileB, EKind::Colour, 0.0 } });
	Cancel(Three);
	Cancel(Two);
	TestTrue(TEXT("stops"), PumpUntilIdle());
	TestEqual(TEXT("a cancelled picture makes no texture"), Counts().Made, Made);
	TestNull(TEXT("and is not kept"), Find(FileBig, EKind::Colour));

	// Asked for again at once: the old read does not answer for the new one.
	Want(Three, { { FileA, EKind::Colour, 0.0 } });
	Pump();
	Cancel(Three);
	Want(Three, { { FileA, EKind::Colour, 0.0 } });
	TestTrue(TEXT("done again"), PumpUntilIdle());
	TestTrue(TEXT("ready again"), Want(Three, {}) == EState::Ready && Find(FileA, EKind::Colour) != nullptr);
	Cancel(Three);

	// The row: what a race waits for goes first (here a big one), then the smaller file, whoever asked first.
	Want(Three, { { FileBig, EKind::Colour, 0.0 }, { FileB, EKind::Colour, 0.0 } });
	Want(Two, { { FileBig, EKind::Mask, 0.0 } }, true);
	FString Order;
	const double Until = FPlatformTime::Seconds() + 60.0;
	while (!IsIdle() && FPlatformTime::Seconds() < Until)
	{
		if (Pump()) Order += FString::Printf(TEXT("%d%d%d "), Find(FileBig, EKind::Mask) ? 1 : 0, Find(FileB, EKind::Colour) ? 1 : 0, Find(FileBig, EKind::Colour) ? 1 : 0);
		FPlatformProcess::Sleep(0.001f);
	}
	TestEqual(TEXT("first, small, big"), Order, FString(TEXT("100 110 111 ")));
	Cancel(Three);
	Cancel(Two);

	// A file that is not there: the car is told, and does not wait for ever.
	AddExpectedError(TEXT("Could not read"), EAutomationExpectedErrorFlags::Contains, 1);
	Want(Three, { { FileA + TEXT(".none"), EKind::Colour, 0.0 } });
	PumpUntilIdle();
	TestTrue(TEXT("failed"), Want(Three, {}) == EState::Failed);
	Cancel(Three);
	return true;
}

/** A background car's materials get the same pictures and switches as the full ones. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarTexturesMaterialsTest, "OSDS.Presentation.CarTextures.SameMaterials", TextureFlags)
bool FOsdsCarTexturesMaterialsTest::RunTest(const FString&)
{
	// The Mustang is the one with normal and metallic-roughness maps.
	for (const TCHAR* Id : { TEXT("crv25"), TEXT("odyssey18"), TEXT("mustang65") })
	{
		int32 Normals = 0, Masks = 0;
		FString Error;
		const TSharedPtr<FOsdsBuiltCar> Car = OsdsCarAssets::Get(Id, Error);
		if (!TestTrue(FString::Printf(TEXT("%s builds: %s"), Id, *Error), Car.IsValid())) continue;
		const FString Owner = FString(TEXT("test-")) + Id;
		const TArray<FWanted> Pictures = PicturesOf(*Car);
		TestTrue(TEXT("it has pictures"), !Pictures.IsEmpty());
		Want(Owner, Pictures);
		PumpUntilIdle();
		TestTrue(TEXT("all ready"), Want(Owner, {}) == EState::Ready);
		for (const TPair<int32, EOsdsCarMaterialRole>& Pair : Car->Roles)
		{
			const UMaterialInstanceDynamic* Full = OsdsCarMaterials::MakeInstance(GetTransientPackage(), Pair.Value, Car->Model, Pair.Key, Car->Profile);
			const UMaterialInstanceDynamic* Packed = OsdsCarMaterials::MakeInstance(GetTransientPackage(), Pair.Value, Car->Model, Pair.Key, Car->Profile, true);
			if (!Full || !Packed) continue;
			bool bSame = Full->TextureParameterValues.Num() == Packed->TextureParameterValues.Num() && Full->VectorParameterValues.Num() == Packed->VectorParameterValues.Num();
			for (int32 i = 0; bSame && i < Full->TextureParameterValues.Num(); ++i) bSame = Full->TextureParameterValues[i].ParameterInfo == Packed->TextureParameterValues[i].ParameterInfo;
			for (int32 i = 0; bSame && i < Full->VectorParameterValues.Num(); ++i) bSame = Full->VectorParameterValues[i].ParameterValue.Equals(Packed->VectorParameterValues[i].ParameterValue);
			TestTrue(FString::Printf(TEXT("%s material %d"), Id, Pair.Key), bSame);
			for (const FTextureParameterValue& Value : Packed->TextureParameterValues)
			{
				const UTexture2D* Texture = Cast<UTexture2D>(Value.ParameterValue);
				if (!TestNotNull(TEXT("a picture"), Texture)) continue;
				if (Value.ParameterInfo.Name == FName(TEXT("NormalTexture")))
				{
					++Normals;
					TestTrue(TEXT("a normal map is BC5 and linear"), Texture->GetPixelFormat() == PF_BC5 && !Texture->SRGB);
				}
				else if (Value.ParameterInfo.Name == FName(TEXT("MetallicRoughnessTexture")))
				{
					++Masks;
					TestTrue(TEXT("a mask is BC1 and linear"), Texture->GetPixelFormat() == PF_DXT1 && !Texture->SRGB);
				}
				else TestTrue(TEXT("a colour is sRGB"), Texture->SRGB != 0);
			}
		}
		if (FCString::Strcmp(Id, TEXT("mustang65")) == 0) TestTrue(FString::Printf(TEXT("the Mustang draws with both (%d normal, %d mask)"), Normals, Masks), Normals > 0 && Masks > 0);
		Cancel(Owner);
	}
	return true;
}

namespace
{
	/** An empty game world with no player. */
	struct FBareWorld
	{
		UWorld* World = nullptr;
		FBareWorld()
		{
			World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("OsdsCarTexturesTest"));
			GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
			World->InitializeActorsForPlay(FURL());
		}
		~FBareWorld()
		{
			GEngine->DestroyWorldContext(World);
			World->DestroyWorld(false);
		}
	};

	/** How many of the car's material slots draw with this colour picture. */
	int32 NumDrawnWith(const AActor& Actor, const UTexture* Texture)
	{
		int32 Num = 0;
		TArray<UStaticMeshComponent*> Meshes;
		Actor.GetComponents<UStaticMeshComponent>(Meshes);
		for (const UStaticMeshComponent* Mesh : Meshes)
		{
			for (UMaterialInterface* Material : Mesh->GetMaterials())
			{
				UMaterialInstanceDynamic* Instance = Cast<UMaterialInstanceDynamic>(Material);
				if (Instance && Texture && Instance->K2_GetTextureParameterValue(TEXT("BaseTexture")) == Texture) ++Num;
			}
		}
		return Num;
	}
}

/**
 * No model carries livery files now, so the test makes three beside the body's own picture (the cache folder a .glb's
 * pictures are unpacked to) and takes them away again. A rival is there at once, and its livery comes when it is
 * read; whether the actor shows stays the race's to say.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarTexturesLiveryTest, "OSDS.Presentation.CarTextures.Livery", TextureFlags)
bool FOsdsCarTexturesLiveryTest::RunTest(const FString&)
{
	const FString Id = TEXT("nextgenstock");
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Traffic.TextureSteps"));
	if (!TestNotNull(TEXT("the switch"), Switch) || !TestTrue(TEXT("nothing is left from before"), PumpUntilIdle())) return false;
	const int32 Was = Switch->GetInt();
	TArray<FString> Made;
	ON_SCOPE_EXIT
	{
		Switch->Set(Was, ECVF_SetByCode);
		ForgetCar(Id);
		for (const FString& File : Made) IFileManager::Get().Delete(*File, false, false, true);
	};
	Switch->Set(1, ECVF_SetByCode);
	FString Error;
	const TSharedPtr<FOsdsBuiltCar> Built = OsdsCarAssets::Get(Id, Error);
	if (!TestTrue(TEXT("the car builds: ") + Error, Built.IsValid())) return false;
	// The body's picture is inside the .glb; its liveries lie beside the .glb under the picture's name.
	FString Body;
	int32 BodyImage = INDEX_NONE;
	for (const TPair<int32, EOsdsCarMaterialRole>& Pair : Built->Roles)
	{
		if (Pair.Value != EOsdsCarMaterialRole::Paint || !Built->Model.Materials.IsValidIndex(Pair.Key)) continue;
		const int32 Image = Built->Model.Materials[Pair.Key].BaseColorImage;
		if (LiveryFile(Built->Model, Image, 3).IsEmpty()) continue;
		Body = Built->Model.ImageFiles[Image];
		BodyImage = Image;
	}
	if (!TestFalse(TEXT("it has liveries"), Body.IsEmpty())) return false;
	const FString Livery3 = LiveryFile(Built->Model, BodyImage, 3), Livery4 = LiveryFile(Built->Model, BodyImage, 4), Livery5 = LiveryFile(Built->Model, BodyImage, 5);
	TestTrue(TEXT("beside the model, under a name that stays: ") + Livery3, Livery3.EndsWith(TEXT("data/art/cars/nextgenstock/paint_colour-livery3.png")));
	TestTrue(TEXT("no livery 99"), LiveryFile(Built->Model, BodyImage, 99).IsEmpty());
	ForgetCar(Id);

	FBareWorld Bare;
	auto Make = [&]() -> AOsdsCarPresentationActor*
	{
		AOsdsCarPresentationActor* Actor = Bare.World->SpawnActor<AOsdsCarPresentationActor>();
		return Actor && Actor->Presentation->InitializeForCar(Id) ? Actor : nullptr;
	};
	auto Step = [](AOsdsCarPresentationActor* Actor) { Actor->Presentation->TickComponent(0.016f, LEVELTICK_All, &Actor->Presentation->PrimaryComponentTick); };
	AOsdsCarPresentationActor* Rival = Make();
	AOsdsCarPresentationActor* Unseen = Make();
	if (!TestTrue(TEXT("two rivals"), Rival && Unseen)) return false;
	const UTexture2D* Base = OsdsCarMaterials::LoadTexture(Body, true, false);
	const int32 ReadHere = Counts().ReadOnGameThread;

	TestTrue(TEXT("it has livery 3"), Rival->Presentation->SetLivery(3));
	TestTrue(TEXT("livery 4 for the other"), Unseen->Presentation->SetLivery(4));
	Unseen->SetActorHiddenInGame(true); // the race drives it unseen, off the loaded ground
	Step(Rival);
	const int32 Slots = NumDrawnWith(*Rival, Base);
	TestTrue(TEXT("while it waits: seen, in the body's own colours"), !Rival->IsHidden() && Slots > 0);
	TestNull(TEXT("the livery is not here yet"), Find(Livery3, EKind::Colour));

	TestTrue(TEXT("read"), PumpUntilIdle());
	Step(Rival);
	Step(Unseen);
	TestTrue(TEXT("still seen"), !Rival->IsHidden());
	TestEqual(TEXT("every slot of the body wears livery 3"), NumDrawnWith(*Rival, Find(Livery3, EKind::Colour)), Slots);
	TestEqual(TEXT("the body's own picture is gone"), NumDrawnWith(*Rival, Base), 0);
	TestEqual(TEXT("the other wears livery 4"), NumDrawnWith(*Unseen, Find(Livery4, EKind::Colour)), Slots);
	TestTrue(TEXT("and stays unseen: that is the race's to say"), Unseen->IsHidden());
	TestEqual(TEXT("no livery was read on the game thread"), Counts().ReadOnGameThread, ReadHere);

	// The switch off: the livery is on at once, as before.
	Switch->Set(0, ECVF_SetByCode);
	AOsdsCarPresentationActor* Old = Make();
	if (!TestNotNull(TEXT("a rival the old way"), Old)) return false;
	TestTrue(TEXT("livery 5"), Old->Presentation->SetLivery(5));
	TestEqual(TEXT("on at once"), NumDrawnWith(*Old, OsdsCarMaterials::LoadTexture(Livery5, true, false)), Slots);
	return true;
}

/** Every race car has a paint for each number on the race board, no two alike; the older GT car takes the plain colour. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarTexturesFieldTest, "OSDS.Presentation.CarTextures.RaceField", TextureFlags)
bool FOsdsCarTexturesFieldTest::RunTest(const FString&)
{
	const TConstArrayView<int32> Numbers = UOsdsRaceSubsystem::FieldNumbers();
	const TConstArrayView<const TCHAR*> Colours = UOsdsRaceSubsystem::FieldColours();
	const TConstArrayView<FLinearColor> Paints = UOsdsRaceSubsystem::FieldPaints();
	TestEqual(TEXT("twelve paints in the field"), Numbers.Num(), 12);
	auto Apart = [](const FColor& A, const FColor& B) { return FMath::Max3(FMath::Abs(A.R - B.R), FMath::Abs(A.G - B.G), FMath::Abs(A.B - B.B)) > 24; };
	for (int32 i = 0; i < Paints.Num(); ++i)
	{
		for (int32 j = 0; j < i; ++j)
		{
			TestTrue(FString::Printf(TEXT("%s is not %s"), Colours[i], Colours[j]), Apart(Paints[i].ToFColor(true), Paints[j].ToFColor(true)) && Numbers[i] != Numbers[j]);
		}
	}
	for (const TCHAR* Id : { TEXT("stockcar"), TEXT("nextgenstock"), TEXT("ovalcar"), TEXT("prototype"), TEXT("formulacar") })
	{
		FString Error;
		const TSharedPtr<FOsdsBuiltCar> Car = OsdsCarAssets::Get(Id, Error);
		if (!TestTrue(FString::Printf(TEXT("%s builds: %s"), Id, *Error), Car.IsValid())) continue;
		if (!TestEqual(FString::Printf(TEXT("%s: a livery for every number"), Id), Car->Liveries.Num(), Numbers.Num())) continue;
		int32 Image = INDEX_NONE;
		bool bBodyPicture = false;
		for (const TPair<int32, EOsdsCarMaterialRole>& Pair : Car->Roles)
		{
			if (!Car->Model.Materials.IsValidIndex(Pair.Key)) continue;
			const int32 Base = Car->Model.Materials[Pair.Key].BaseColorImage;
			if (LiveryFile(Car->Model, Base, 0).IsEmpty()) continue;
			Image = Base;
			bBodyPicture = Pair.Value == EOsdsCarMaterialRole::Paint;
		}
		if (!TestTrue(FString::Printf(TEXT("%s: a picture with the number"), Id), Image != INDEX_NONE)) continue;
		TArray<TArray<FColor>> Seen;
		for (int32 k = 0; k < Numbers.Num(); ++k)
		{
			const FString What = FString::Printf(TEXT("%s, %s %d"), Id, Colours[k], Numbers[k]);
			TestTrue(What + TEXT(": the board's number and word"), Car->Liveries[k].Number == Numbers[k] && Car->Liveries[k].Colour == Colours[k]);
			const FLinearColor* Body = Car->Liveries[k].Find(TEXT("car_paint"));
			TestTrue(What + TEXT(": the body's colour"), bBodyPicture || (Body && !Apart(Body->ToFColor(true), Paints[k].ToFColor(true))));
			TArray<FColor> Pixels, Few;
			int32 W = 0, H = 0;
			const FString File = LiveryFile(Car->Model, Image, k);
			if (!TestTrue(What + TEXT(": its picture"), !File.IsEmpty() && UOsdsWorldResources::DecodeImageFile(File, Pixels, W, H) && W == H && W >= 128 && W <= MaxSide)) break;
			for (int32 y = 0; y < 128; ++y) for (int32 x = 0; x < 128; ++x) Few.Add(Pixels[y * (H / 128) * W + x * (W / 128)]);
			for (int32 j = 0; j < Seen.Num(); ++j)
			{
				int32 Num = 0;
				for (int32 i = 0; i < Few.Num(); ++i) Num += Apart(Few[i], Seen[j][i]) ? 1 : 0;
				TestTrue(FString::Printf(TEXT("%s is not the picture of %d (%d texels of %d differ)"), *What, Numbers[j], Num, Few.Num()), Num > Few.Num() / 100);
			}
			Seen.Add(MoveTemp(Few));
		}
	}

	FBareWorld Bare;
	auto Drawn = [](const AActor& Actor, const TCHAR* Parameter)
	{
		TArray<FLinearColor> Out;
		TArray<UStaticMeshComponent*> Meshes;
		Actor.GetComponents<UStaticMeshComponent>(Meshes);
		for (const UStaticMeshComponent* Mesh : Meshes)
		{
			for (UMaterialInterface* Material : Mesh->GetMaterials())
			{
				if (UMaterialInstanceDynamic* Instance = Cast<UMaterialInstanceDynamic>(Material)) Out.Add(Instance->K2_GetVectorParameterValue(Parameter));
			}
		}
		return Out;
	};
	// A car of plain colours wears the body's colour at once.
	AOsdsCarPresentationActor* Formula = Bare.World->SpawnActor<AOsdsCarPresentationActor>();
	if (TestTrue(TEXT("a formula car"), Formula && Formula->Presentation->InitializeForCar(TEXT("formulacar"))))
	{
		TestTrue(TEXT("it has livery 10"), Formula->Presentation->SetLivery(10));
		TestTrue(TEXT("its body is painted"), Drawn(*Formula, TEXT("BaseColor")).ContainsByPredicate([&Paints](const FLinearColor& C) { return C.Equals(Paints[10], 0.01f); }));
	}
	// No livery: the plain colour, over the car's own picture when asked.
	const FLinearColor Plum(0.3f, 0.01f, 0.2f);
	for (const TCHAR* Id : { TEXT("gt1"), TEXT("stockcar") })
	{
		AOsdsCarPresentationActor* Actor = Bare.World->SpawnActor<AOsdsCarPresentationActor>();
		if (!TestTrue(FString::Printf(TEXT("%s is there"), Id), Actor && Actor->Presentation->InitializeForCar(Id))) continue;
		TestFalse(FString::Printf(TEXT("%s has no livery 99"), Id), Actor->Presentation->SetLivery(99));
		TestTrue(FString::Printf(TEXT("%s takes a colour"), Id), Actor->Presentation->SetPaintColor(Plum, true));
		TestTrue(FString::Printf(TEXT("%s wears it"), Id), Drawn(*Actor, TEXT("BaseColor")).ContainsByPredicate([&Plum](const FLinearColor& C) { return C.Equals(Plum, 0.001f); }));
	}
	for (const TCHAR* Id : { TEXT("stockcar"), TEXT("formulacar") }) ForgetCar(Id);
	return true;
}

/** A stall whose car has no pictures yet is held, not lost and not filled with a bare car. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarTexturesParkedTest, "OSDS.Presentation.CarTextures.ParkedCarsWait", TextureFlags)
bool FOsdsCarTexturesParkedTest::RunTest(const FString&)
{
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Traffic.TextureSteps"));
	if (!TestNotNull(TEXT("the switch"), Switch) || !TestTrue(TEXT("nothing is left from before"), PumpUntilIdle())) return false;
	const int32 Was = Switch->GetInt();
	ON_SCOPE_EXIT { Switch->Set(Was, ECVF_SetByCode); };
	Switch->Set(1, ECVF_SetByCode);
	FString Error;
	for (const FString& Id : OsdsParkedCars::AllCarIds()) TestTrue(Id + TEXT(" builds: ") + Error, OsdsCarAssets::Get(Id, Error).IsValid());
	constexpr uint8 Crossover = 200, Minivan = 140;
	const FString A = OsdsParkedCars::CarFor(Crossover), B = OsdsParkedCars::CarFor(Minivan);
	if (!TestTrue(TEXT("two models with pictures"), A == TEXT("crv25") && B == TEXT("odyssey18"))) return false;

	// Twelve stalls, 100 m apart: more than one call looks at, and too far apart to be varied.
	auto Row = [&]()
	{
		TArray<FOsdsParkedCar> Stalls;
		for (int32 i = 0; i < 12; ++i)
		{
			FOsdsParkedCar& Stall = Stalls.AddDefaulted_GetRef();
			Stall.LocationCm = FVector(i * 10000.0, 0.0, 0.0);
			Stall.Pick = i % 2 ? Crossover : Minivan;
		}
		return Stalls;
	};
	FBareWorld Bare;
	AOsdsWorldTile* Tile = Bare.World->SpawnActor<AOsdsWorldTile>();
	if (!TestNotNull(TEXT("a tile"), Tile)) return false;

	ForgetCar(A);
	ForgetCar(B);
	Tile->QueueParkedCars(Row());
	TestFalse(TEXT("the loading screen has something to wait for"), OsdsParkedCars::ArePicturesReady());
	for (int32 Frame = 0; Frame < 5; ++Frame) TestEqual(TEXT("none while the pictures are read"), Tile->PlaceParkedCars(3), 0);
	TestTrue(TEXT("read"), PumpUntilIdle());
	TestTrue(TEXT("the loading screen may go"), OsdsParkedCars::ArePicturesReady());
	TestEqual(TEXT("three a frame"), Tile->PlaceParkedCars(3), 3);
	for (int32 Frame = 0; Frame < 10; ++Frame) Tile->PlaceParkedCars(3);
	TestEqual(TEXT("every stall is filled"), Tile->ParkedCars.Num(), 12);
	int32 Crossovers = 0;
	const TArray<FWanted> Pictures = PicturesOf(*OsdsCarAssets::Get(A, Error));
	for (const AActor* Car : Tile->ParkedCars)
	{
		if (Car && Pictures.ContainsByPredicate([&](const FWanted& P) { return NumDrawnWith(*Car, Find(P.File, P.Kind)) > 0; })) ++Crossovers;
	}
	TestEqual(TEXT("each with its own car's pictures"), Crossovers, 6);
	Tile->Destroy();

	// The switch off: nothing waits.
	Switch->Set(0, ECVF_SetByCode);
	ForgetCar(A);
	ForgetCar(B);
	TestTrue(TEXT("off: the loading screen does not wait"), OsdsParkedCars::ArePicturesReady());
	AOsdsWorldTile* Old = Bare.World->SpawnActor<AOsdsWorldTile>();
	if (!TestNotNull(TEXT("another tile"), Old)) return false;
	Old->QueueParkedCars(Row());
	TestEqual(TEXT("off: all at once, as before"), Old->PlaceParkedCars(100), 12);
	Old->Destroy();

	// Where a held stall may be filled while the player drives.
	const FVector Eye(0.0, 0.0, 120.0), Ahead = FVector::ForwardVector;
	TestTrue(TEXT("not in view, 100 m ahead"), OsdsParkedCars::WouldPopIn(FVector(10000.0, 1000.0, 0.0), Eye, Ahead));
	TestTrue(TEXT("not beside or behind the car, 10 m"), OsdsParkedCars::WouldPopIn(FVector(0.0, 1000.0, 0.0), Eye, Ahead) && OsdsParkedCars::WouldPopIn(FVector(-1000.0, 0.0, 0.0), Eye, Ahead));
	TestFalse(TEXT("behind, 60 m"), OsdsParkedCars::WouldPopIn(FVector(-6000.0, 0.0, 0.0), Eye, Ahead));
	TestFalse(TEXT("ahead, 300 m"), OsdsParkedCars::WouldPopIn(FVector(30000.0, 0.0, 0.0), Eye, Ahead));
	return true;
}

#endif
