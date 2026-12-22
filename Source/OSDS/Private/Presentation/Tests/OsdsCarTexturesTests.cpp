// Copyright OSDS contributors. All Rights Reserved.

#include "Presentation/OsdsCarTextures.h"

#include "Engine/Texture2D.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Presentation/OsdsCarAssets.h"
#include "Presentation/OsdsCarMaterialLibrary.h"
#include "Presentation/OsdsCarModelRig.h"
#include "UObject/Package.h"
#include "World/OsdsGroundSkin.h"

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
	Want(Three, { { FileBig, EKind::Colour, 0.0 }, { FileB, EKind::Colour, 0.0 } });
	Pump(); // the big one is being read
	Cancel(Three);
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
	for (const TCHAR* Id : { TEXT("crv25"), TEXT("odyssey18") })
	{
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
		}
		Cancel(Owner);
	}
	return true;
}

#endif
