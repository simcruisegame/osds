// Copyright OSDS contributors. All Rights Reserved.

#include "Presentation/OsdsCarTextures.h"

#include "Async/Async.h"
#include "Async/ParallelFor.h"
#include "Containers/Ticker.h"
#include "Engine/Texture2D.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "IImageWrapperModule.h"
#include "Misc/CoreMisc.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Presentation/OsdsCarAssets.h"
#include "Presentation/OsdsCarMaterialLibrary.h"
#include "TextureResource.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "World/OsdsGroundSkin.h"
#include "World/OsdsHitch.h"
#include "World/OsdsWorldResources.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsCarTextures, Log, All);

static TAutoConsoleVariable<int32> CVarTextureSteps(TEXT("osds.Traffic.TextureSteps"), 1,
	TEXT("1: the pictures of traffic cars, parked cars and race liveries are read and packed on a worker: a car shows once they are here, a rival in its body's own colours until its livery is (#280). 0: they are read on the game thread the first time a car shows, as before."));

namespace OsdsCarTexturesPrivate
{
	using namespace OsdsCarTextures;

	struct FJob
	{
		FString File;
		EKind Kind = EKind::Colour;
		double SpanM = 0.0;
		/** Its place in the row: a livery before traffic, then the smaller file. */
		bool bFirst = false;
		int64 FileBytes = 0;
		std::atomic<bool> bCancel { false };
		/** Set last by the worker: from then on the rest belongs to the game thread. */
		std::atomic<bool> bDone { false };
		bool bOk = false;
		double Ms = 0.0;
		FPicture Picture;
	};

	struct FEntry
	{
		EState State = EState::Waiting;
		TSet<FString> Owners;
		TSharedPtr<FJob, ESPMode::ThreadSafe> Job;
		TStrongObjectPtr<UTexture2D> Texture;
	};

	struct FOwner
	{
		/** The car's model does not build. */
		bool bBroken = false;
		TArray<FString> Keys;
	};

	// Game thread only.
	TMap<FString, FEntry> Entries;
	TMap<FString, FOwner> Owners;
	TArray<FString> Queue;
	/** One file at a time: a 4096 picture holds about 150 MB while it is unpacked (calculated). */
	TSharedPtr<FJob, ESPMode::ThreadSafe> Running;
	FString RunningKey;
	FTSTicker::FDelegateHandle Ticker;
	bool bTicking = false;

	std::atomic<int32> NumRead { 0 }, NumReadOnGameThread { 0 };
	int32 NumMade = 0;

	FString KeyOf(const FString& File, EKind Kind)
	{
		return File + (Kind == EKind::Colour ? TEXT("|c") : Kind == EKind::Normal ? TEXT("|n") : TEXT("|m"));
	}

	FString LiveryOwner(const FString& CarId) { return CarId + TEXT("|livery"); }

	/** A small file goes before a large one: a 4096 picture of a rare car does not hold up the common cars. */
	void Enqueue(const FString& Key, const FJob& Job)
	{
		int32 At = 0;
		for (; At < Queue.Num(); ++At)
		{
			const FJob& Other = *Entries.FindChecked(Queue[At]).Job;
			if (Job.bFirst != Other.bFirst ? Job.bFirst : Job.FileBytes < Other.FileBytes) break;
		}
		Queue.Insert(Key, At);
	}

	UTexture2D* MakeTexture(const FPicture& Picture)
	{
		UTexture2D* Texture = NewObject<UTexture2D>(GetTransientPackage(), NAME_None, RF_Transient);
		FTexturePlatformData* Data = new FTexturePlatformData();
		Data->SizeX = Picture.Width;
		Data->SizeY = Picture.Height;
		Data->SetNumSlices(1);
		Data->PixelFormat = Picture.Format;
		Texture->SetPlatformData(Data);
		Texture->bNotOfflineProcessed = true;
		int32 W = Picture.Width, H = Picture.Height;
		for (const TArray<uint8>& Level : Picture.Mips)
		{
			FTexture2DMipMap* Mip = new FTexture2DMipMap(W, H, 1);
			Data->Mips.Add(Mip);
			Mip->BulkData.Lock(LOCK_READ_WRITE);
			void* Dest = Mip->BulkData.Realloc(Level.Num());
			FMemory::Memcpy(Dest, Level.GetData(), Level.Num());
			Mip->BulkData.Unlock();
			W = FMath::Max(1, W / 2);
			H = FMath::Max(1, H / 2);
		}
		// Before the one upload: the card's format follows it.
		Texture->SRGB = Picture.bSRGB;
		Texture->AddressX = TA_Wrap;
		Texture->AddressY = TA_Wrap;
		Texture->LODGroup = TEXTUREGROUP_World;
		Texture->NeverStream = true;
		Texture->UpdateResource();
		return Texture;
	}

	void KeepPumping()
	{
		if (bTicking) return;
		bTicking = true;
		Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float)
		{
			OsdsCarTextures::Pump();
			bTicking = !OsdsCarTextures::IsIdle();
			return bTicking;
		}));
	}

	EState StateOf(const FOwner& Owner)
	{
		if (Owner.bBroken) return EState::Failed;
		bool bFailed = false;
		for (const FString& Key : Owner.Keys)
		{
			const FEntry* Entry = Entries.Find(Key);
			if (!Entry || Entry->State == EState::Waiting) return EState::Waiting;
			bFailed |= Entry->State == EState::Failed;
		}
		return bFailed ? EState::Failed : EState::Ready;
	}

	double SpanOf(const FOsdsBuiltCar& Car, int32 Image)
	{
		return Car.ImageSpanM.IsValidIndex(Image) ? Car.ImageSpanM[Image] : 0.0;
	}
}

bool OsdsCarTextures::IsOn()
{
	return CVarTextureSteps.GetValueOnAnyThread() != 0;
}

int64 OsdsCarTextures::FPicture::Bytes() const
{
	int64 Sum = 0;
	for (const TArray<uint8>& Mip : Mips) Sum += Mip.Num();
	return Sum;
}

// ---- Pure

int32 OsdsCarTextures::SideFor(int32 Width, int32 Height, double SpanM)
{
	int32 Side = FMath::Max(Width, Height);
	while (Side > MaxSide) Side /= 2;
	if (SpanM > 0.0)
	{
		const double Need = SpanM * PixelsPerMetre;
		while (Side / 2 >= MinSide && Side / 2 >= Need) Side /= 2;
	}
	return FMath::Max(Side, 1);
}

double OsdsCarTextures::MeasureSpanM(const TArray<const FOsdsRigSection*>& Sections)
{
	double Area = 0.0, Sum = 0.0;
	for (const FOsdsRigSection* Section : Sections)
	{
		if (!Section || Section->UV0.Num() != Section->Positions.Num()) continue;
		for (int32 i = 0; i + 2 < Section->Indices.Num(); i += 3)
		{
			const int32 A = static_cast<int32>(Section->Indices[i]), B = static_cast<int32>(Section->Indices[i + 1]), C = static_cast<int32>(Section->Indices[i + 2]);
			if (!Section->Positions.IsValidIndex(A) || !Section->Positions.IsValidIndex(B) || !Section->Positions.IsValidIndex(C)) continue;
			const double Cm2 = 0.5 * FVector3f::CrossProduct(Section->Positions[B] - Section->Positions[A], Section->Positions[C] - Section->Positions[A]).Size();
			const FVector2f U = Section->UV0[B] - Section->UV0[A], V = Section->UV0[C] - Section->UV0[A];
			const double Uv = 0.5 * FMath::Abs(static_cast<double>(U.X) * V.Y - static_cast<double>(U.Y) * V.X);
			if (Cm2 <= 0.0 || Uv < 1e-12) continue; // one colour of the picture: any size does
			Area += Cm2;
			Sum += Cm2 * FMath::Min(FMath::Sqrt(Cm2 / Uv) / 100.0, 20.0);
		}
	}
	return Area > 0.0 ? Sum / Area : 0.0;
}

void OsdsCarTextures::PackChannel(const uint8 In[16], uint8 Out[8])
{
	int32 Lo = 255, Hi = 0;
	for (int32 i = 0; i < 16; ++i) { Lo = FMath::Min<int32>(Lo, In[i]); Hi = FMath::Max<int32>(Hi, In[i]); }
	uint64 Bits = 0;
	if (Hi > Lo)
	{
		for (int32 i = 0; i < 16; ++i)
		{
			// Eight steps from Hi (code 0) down to Lo (code 1); the six between are codes 2 to 7.
			const int32 Step = ((Hi - In[i]) * 14 + (Hi - Lo)) / (2 * (Hi - Lo));
			const uint64 Code = Step == 0 ? 0 : Step >= 7 ? 1 : static_cast<uint64>(Step + 1);
			Bits |= Code << (3 * i);
		}
	}
	Out[0] = static_cast<uint8>(Hi);
	Out[1] = static_cast<uint8>(Lo);
	for (int32 b = 0; b < 6; ++b) Out[2 + b] = static_cast<uint8>((Bits >> (8 * b)) & 255);
}

void OsdsCarTextures::UnpackChannel(const uint8 In[8], uint8 Out[16])
{
	uint64 Bits = 0;
	for (int32 b = 0; b < 6; ++b) Bits |= static_cast<uint64>(In[2 + b]) << (8 * b);
	const int32 A = In[0], B = In[1];
	for (int32 i = 0; i < 16; ++i)
	{
		const int32 Code = static_cast<int32>((Bits >> (3 * i)) & 7);
		if (Code < 2) Out[i] = In[Code];
		else if (A > B) Out[i] = static_cast<uint8>(((8 - Code) * A + (Code - 1) * B + 3) / 7);
		else Out[i] = Code == 6 ? 0 : Code == 7 ? 255 : static_cast<uint8>(((6 - Code) * A + (Code - 1) * B + 2) / 5);
	}
}

bool OsdsCarTextures::Pack(TArray<FColor>&& Pixels, int32 Width, int32 Height, EKind Kind, int32 Side, FPicture& Out)
{
	Out = FPicture();
	if (Width <= 0 || Height <= 0 || Pixels.Num() != Width * Height) return false;
	if (Kind == EKind::Normal)
	{
		// glTF normal maps are +Y up; Unreal reads DirectX green.
		for (FColor& C : Pixels) C.G = static_cast<uint8>(255 - C.G);
	}
	TArray<TArray<FColor>> Chain;
	UOsdsWorldResources::BuildMipChain(Pixels, Width, Height, Kind == EKind::Colour, Chain);
	Pixels.Empty();
	int32 W = Width, H = Height, Drop = 0;
	while (Drop + 1 < Chain.Num() && FMath::Max(W, H) > Side)
	{
		W = FMath::Max(1, W / 2);
		H = FMath::Max(1, H / 2);
		++Drop;
	}
	if (Kind == EKind::Normal)
	{
		// The mean of some directions is shorter than one: at full length again, as Unreal's own texture build does.
		for (int32 Level = FMath::Max(Drop, 1); Level < Chain.Num(); ++Level)
		{
			for (FColor& C : Chain[Level])
			{
				const FVector3f N(C.R / 127.5f - 1.f, C.G / 127.5f - 1.f, C.B / 127.5f - 1.f);
				if (N.Z <= 0.f) continue; // no direction in it
				const FVector3f U = N.GetSafeNormal();
				C.R = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt((U.X + 1.f) * 127.5f), 0, 255));
				C.G = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt((U.Y + 1.f) * 127.5f), 0, 255));
			}
		}
	}
	const bool bBlocks = W >= 4 && H >= 4 && W % 4 == 0 && H % 4 == 0; // the card wants whole blocks in the largest level
	const bool bAlpha = Kind == EKind::Colour && Chain[Drop].ContainsByPredicate([](const FColor& C) { return C.A < 255; });
	Out.Width = W;
	Out.Height = H;
	Out.bSRGB = Kind == EKind::Colour;
	Out.Format = !bBlocks ? PF_B8G8R8A8 : Kind == EKind::Normal ? PF_BC5 : bAlpha ? PF_DXT5 : PF_DXT1;
	const int32 BlockBytes = Out.Format == PF_DXT1 ? 8 : 16;
	for (int32 Level = Drop; Level < Chain.Num(); ++Level)
	{
		TArray<FColor>& From = Chain[Level];
		TArray<uint8>& To = Out.Mips.AddDefaulted_GetRef();
		if (!bBlocks)
		{
			To.Append(reinterpret_cast<const uint8*>(From.GetData()), From.Num() * static_cast<int32>(sizeof(FColor)));
		}
		else
		{
			const int32 Bw = (W + 3) / 4, Bh = (H + 3) / 4;
			To.SetNumUninitialized(Bw * Bh * BlockBytes);
			ParallelFor(Bh, [&](int32 by)
			{
				FColor Block[16];
				uint8 One[16];
				for (int32 bx = 0; bx < Bw; ++bx)
				{
					for (int32 i = 0; i < 16; ++i) Block[i] = From[FMath::Min(by * 4 + i / 4, H - 1) * W + FMath::Min(bx * 4 + i % 4, W - 1)];
					uint8* Dest = &To[(by * Bw + bx) * BlockBytes];
					if (Out.Format == PF_BC5)
					{
						for (int32 i = 0; i < 16; ++i) One[i] = Block[i].R;
						PackChannel(One, Dest);
						for (int32 i = 0; i < 16; ++i) One[i] = Block[i].G;
						PackChannel(One, Dest + 8);
						continue;
					}
					if (Out.Format == PF_DXT5)
					{
						for (int32 i = 0; i < 16; ++i) One[i] = Block[i].A;
						PackChannel(One, Dest);
						Dest += 8;
					}
					OsdsGroundSkin::PackBlock(Block, Dest);
				}
			}, Bh < 16 ? EParallelForFlags::ForceSingleThread : EParallelForFlags::None);
		}
		From.Empty();
		W = FMath::Max(1, W / 2);
		H = FMath::Max(1, H / 2);
	}
	return true;
}

bool OsdsCarTextures::Read(const FString& File, EKind Kind, double SpanM, FPicture& Out, const std::atomic<bool>* Stop)
{
	auto Stopped = [Stop]() { return IsEngineExitRequested() || (Stop && Stop->load()); };
	if (Stopped()) return false;
	++OsdsCarTexturesPrivate::NumRead;
	if (IsInGameThread()) ++OsdsCarTexturesPrivate::NumReadOnGameThread;
	TArray<FColor> Pixels;
	int32 W = 0, H = 0;
	// The file's own numbers: for normals and masks no colour curve is taken off them.
	if (!UOsdsWorldResources::DecodeImageFile(File, Pixels, W, H) || Stopped()) return false;
	return Pack(MoveTemp(Pixels), W, H, Kind, SideFor(W, H, SpanM), Out) && !Stopped();
}

// ---- In the game

TArray<OsdsCarTextures::FWanted> OsdsCarTextures::PicturesOf(const FOsdsBuiltCar& Car)
{
	using R = EOsdsCarMaterialRole;
	TArray<FWanted> Out;
	auto Add = [&](int32 Image, EKind Kind)
	{
		if (!Car.Model.ImageFiles.IsValidIndex(Image) || Car.Model.ImageFiles[Image].IsEmpty()) return;
		const FString& File = Car.Model.ImageFiles[Image];
		if (Out.ContainsByPredicate([&](const FWanted& W) { return W.Kind == Kind && W.File == File; })) return;
		Out.Add({ File, Kind, OsdsCarTexturesPrivate::SpanOf(Car, Image) });
	};
	// The same choices as OsdsCarMaterials::MakeInstance.
	for (const TPair<int32, EOsdsCarMaterialRole>& Pair : Car.Roles)
	{
		if (!Car.Model.Materials.IsValidIndex(Pair.Key)) continue; // a dial's face or needle
		const FOsdsGltfMaterial& Author = Car.Model.Materials[Pair.Key];
		const R Role = Pair.Value;
		if (OsdsCarMaterials::MasterFor(Role, &Author) == EOsdsCarMaster::Glass)
		{
			if (Role != R::Glass && Role != R::GlassDark) Add(Author.BaseColorImage, EKind::Colour);
		}
		else
		{
			if (Role != R::WheelAlloy && Role != R::Chrome && Role != R::BareMetal && Role != R::BrakeDisc && Role != R::MirrorGlass)
			{
				Add(Author.BaseColorImage, EKind::Colour);
				Add(Author.NormalImage, EKind::Normal);
				if (Role == R::Authored) Add(Author.MetallicRoughnessImage, EKind::Mask);
			}
			if (Author.EmissiveFactor.GetMax() > 0.f) Add(Author.EmissiveImage, EKind::Colour);
		}
		const bool bClock = Car.Profile.Clock.IsSet() && Author.Name == Car.Profile.Clock->Material;
		const bool bScreen = Car.Profile.Screen.IsSet() && Author.Name == Car.Profile.Screen->Material;
		if (bClock || bScreen) Add(Author.BaseColorImage, EKind::Colour);
	}
	return Out;
}

OsdsCarTextures::EState OsdsCarTextures::Want(const FString& Owner, const TArray<FWanted>& Pictures, bool bFirst)
{
	using namespace OsdsCarTexturesPrivate;
	check(IsInGameThread());
	if (const FOwner* Known = Owners.Find(Owner)) return StateOf(*Known);
	// A worker may use this module but not load it.
	FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
	FOwner& New = Owners.Add(Owner);
	for (const FWanted& Picture : Pictures)
	{
		const FString Key = KeyOf(Picture.File, Picture.Kind);
		New.Keys.AddUnique(Key);
		FEntry& Entry = Entries.FindOrAdd(Key);
		Entry.Owners.Add(Owner);
		if (Entry.State != EState::Waiting || Entry.Job.IsValid()) continue;
		Entry.Job = MakeShared<FJob, ESPMode::ThreadSafe>();
		Entry.Job->File = Picture.File;
		Entry.Job->Kind = Picture.Kind;
		Entry.Job->SpanM = Picture.SpanM;
		Entry.Job->bFirst = bFirst;
		Entry.Job->FileBytes = IFileManager::Get().FileSize(*Picture.File);
		Enqueue(Key, *Entry.Job);
	}
	if (!IsIdle()) KeepPumping();
	return StateOf(New);
}

OsdsCarTextures::EState OsdsCarTextures::WantCar(const FString& CarId)
{
	using namespace OsdsCarTexturesPrivate;
	if (!IsOn()) return EState::Ready;
	if (const FOwner* Known = Owners.Find(CarId)) return StateOf(*Known);
	if (!OsdsCarAssets::IsReadyToGet(CarId)) return EState::Waiting;
	FString Error;
	const TSharedPtr<FOsdsBuiltCar> Built = OsdsCarAssets::Get(CarId, Error);
	if (!Built.IsValid())
	{
		UE_LOG(LogOsdsCarTextures, Warning, TEXT("%s is not shown: %s"), *CarId, *Error);
		Owners.Add(CarId).bBroken = true;
		return EState::Failed;
	}
	return Want(CarId, PicturesOf(*Built));
}

FString OsdsCarTextures::LiveryFile(const FOsdsGltfModel& Model, int32 Image, int32 Index)
{
	if (Index < 0 || !Model.ImageFiles.IsValidIndex(Image) || !Model.ImageStems.IsValidIndex(Image) || Model.ImageStems[Image].IsEmpty()) return FString();
	const FString File = FString::Printf(TEXT("%s-livery%d.%s"), *Model.ImageStems[Image], Index, *FPaths::GetExtension(Model.ImageFiles[Image]));
	return FPaths::FileExists(File) ? File : FString();
}

OsdsCarTextures::EState OsdsCarTextures::WantLivery(const FOsdsBuiltCar& Car, int32 Index)
{
	using namespace OsdsCarTexturesPrivate;
	const FString Owner = LiveryOwner(Car.CarId) + FString::FromInt(Index);
	if (const FOwner* Known = Owners.Find(Owner)) return StateOf(*Known);
	TArray<FWanted> Pictures;
	for (const TPair<int32, EOsdsCarMaterialRole>& Pair : Car.Roles)
	{
		// The body's picture, or a race number's on a plate of its own.
		if (!Car.Model.Materials.IsValidIndex(Pair.Key)) continue;
		const int32 Image = Car.Model.Materials[Pair.Key].BaseColorImage;
		const FString File = LiveryFile(Car.Model, Image, Index);
		if (File.IsEmpty() || Pictures.ContainsByPredicate([&File](const FWanted& W) { return W.File == File; })) continue;
		Pictures.Add({ File, EKind::Colour, SpanOf(Car, Image) });
	}
	return Want(Owner, Pictures, true);
}

void OsdsCarTextures::Cancel(const FString& Owner)
{
	using namespace OsdsCarTexturesPrivate;
	FOwner Gone;
	if (!Owners.RemoveAndCopyValue(Owner, Gone)) return;
	for (const FString& Key : Gone.Keys)
	{
		FEntry* Entry = Entries.Find(Key);
		if (!Entry) continue;
		Entry->Owners.Remove(Owner);
		if (!Entry->Owners.IsEmpty()) continue;
		if (Entry->Job.IsValid()) Entry->Job->bCancel = true;
		Queue.Remove(Key);
		Entries.Remove(Key); // cars that draw with the texture keep it
	}
}

void OsdsCarTextures::ForgetCar(const FString& CarId)
{
	Cancel(CarId);
	TArray<FString> Names;
	OsdsCarTexturesPrivate::Owners.GetKeys(Names);
	for (const FString& Name : Names)
	{
		if (Name.StartsWith(OsdsCarTexturesPrivate::LiveryOwner(CarId), ESearchCase::CaseSensitive)) Cancel(Name);
	}
}

UTexture2D* OsdsCarTextures::Find(const FString& File, EKind Kind)
{
	using namespace OsdsCarTexturesPrivate;
	const FEntry* Entry = Entries.Find(KeyOf(File, Kind));
	if (Entry && Entry->State == EState::Ready) return Entry->Texture.Get();
	UE_LOG(LogOsdsCarTextures, Verbose, TEXT("%s was looked for before it was ready"), *File);
	return nullptr;
}

bool OsdsCarTextures::Pump()
{
	using namespace OsdsCarTexturesPrivate;
	check(IsInGameThread());
	bool bMade = false;
	if (Running.IsValid() && Running->bDone)
	{
		const TSharedPtr<FJob, ESPMode::ThreadSafe> Done = Running;
		Running.Reset();
		// A cancelled one has no entry, or a newer one of the same file.
		FEntry* Entry = Done->bCancel ? nullptr : Entries.Find(RunningKey);
		if (Entry && Entry->Job == Done)
		{
			Entry->Job.Reset();
			Entry->State = EState::Failed;
			if (Done->bOk)
			{
				OSDS_HITCH_SCOPE("traffic texture");
				const double Start = FPlatformTime::Seconds();
				Entry->Texture.Reset(MakeTexture(Done->Picture));
				Entry->State = EState::Ready;
				++NumMade;
				bMade = true;
				UE_LOG(LogOsdsCarTextures, Display, TEXT("Traffic picture %s: %d x %d %s, %.1f MB, %.0f ms on a worker, %.2f ms on the game thread"), *Done->File,
					Done->Picture.Width, Done->Picture.Height, GetPixelFormatString(Done->Picture.Format), Done->Picture.Bytes() / 1048576.0, Done->Ms, (FPlatformTime::Seconds() - Start) * 1000.0);
			}
			else
			{
				UE_LOG(LogOsdsCarTextures, Warning, TEXT("Could not read %s: the cars that need it are not shown"), *Done->File);
			}
		}
	}
	if (!Running.IsValid() && !Queue.IsEmpty())
	{
		RunningKey = Queue[0];
		Queue.RemoveAt(0);
		Running = Entries.FindChecked(RunningKey).Job;
		Async(EAsyncExecution::ThreadPool, [Job = Running]()
		{
			const double Start = FPlatformTime::Seconds();
			Job->bOk = Read(Job->File, Job->Kind, Job->SpanM, Job->Picture, &Job->bCancel);
			Job->Ms = (FPlatformTime::Seconds() - Start) * 1000.0;
			Job->bDone = true;
		});
	}
	return bMade;
}

bool OsdsCarTextures::IsIdle()
{
	return !OsdsCarTexturesPrivate::Running.IsValid() && OsdsCarTexturesPrivate::Queue.IsEmpty();
}

void OsdsCarTextures::Shutdown()
{
	using namespace OsdsCarTexturesPrivate;
	if (bTicking) FTSTicker::RemoveTicker(Ticker);
	bTicking = false;
	Queue.Reset();
	if (Running.IsValid())
	{
		Running->bCancel = true;
		const double Until = FPlatformTime::Seconds() + 5.0;
		while (!Running->bDone && FPlatformTime::Seconds() < Until) FPlatformProcess::Sleep(0.002f);
		Running.Reset();
	}
	Owners.Reset();
	Entries.Reset();
}

OsdsCarTextures::FCounts OsdsCarTextures::Counts()
{
	FCounts Out;
	Out.Read = OsdsCarTexturesPrivate::NumRead;
	Out.ReadOnGameThread = OsdsCarTexturesPrivate::NumReadOnGameThread;
	Out.Made = OsdsCarTexturesPrivate::NumMade;
	return Out;
}
