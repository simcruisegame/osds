// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsMemoryLine.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/MeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMemory.h"
#include "Materials/MaterialInstance.h"
#include "Misc/App.h"
#include "Misc/CoreDelegates.h"
#include "Presentation/OsdsCarPresentationComponent.h"
#include "ProceduralMeshComponent.h"
#include "RHI.h"
#include "RHIGlobals.h"
#include "UObject/ObjectKey.h"
#include "Vehicle/OsdsVehicle.h"
#include "World/OsdsHitch.h"
#include "World/OsdsTraffic.h"
#include "World/OsdsTrees.h"
#include "World/OsdsWorldTile.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include <dxgi1_4.h>
#include "Windows/HideWindowsPlatformTypes.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogOsdsMemory, Display, All);

static TAutoConsoleVariable<int32> CVarMemoryLine(TEXT("osds.Memory.Line"), 1,
	TEXT("1: a MEMORY line in the log when loading ends, 30 s later and at the end of a drive: video memory by kind and by owner; 2: with ray tracing told apart in each of them (can hold up a frame, not in a shipped game); 0: none."));

namespace
{
	int64 GPeak = 0;

#if PLATFORM_WINDOWS
	/** The adapter the renderer runs on, kept: making a DXGI factory on every question is slow. */
	IDXGIAdapter3* GAdapter = nullptr;
	bool bAsked = false;

	void OpenAdapter()
	{
		bAsked = true;
		IDXGIFactory1* Factory = nullptr;
		if (FAILED(::CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&Factory)))) return;
		IDXGIAdapter1* Adapter = nullptr;
		for (uint32 I = 0; !GAdapter && Factory->EnumAdapters1(I, &Adapter) == S_OK; ++I)
		{
			DXGI_ADAPTER_DESC1 Desc;
			if (SUCCEEDED(Adapter->GetDesc1(&Desc)) && Desc.VendorId == GRHIVendorId && Desc.DeviceId == GRHIDeviceId
				&& FAILED(Adapter->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&GAdapter)))) GAdapter = nullptr;
			Adapter->Release();
		}
		Factory->Release();
		if (!GAdapter) return;
		FCoreDelegates::OnEnginePreExit.AddLambda([]()
		{
			if (GAdapter) GAdapter->Release();
			GAdapter = nullptr;
		});
	}
#endif

	double Mb(int64 Bytes) { return static_cast<double>(Bytes) / 1048576.0; }

	/** What the renderer has built for ray tracing; below 0: not known. It walks every resource there is. */
	int64 RayTracingBytes()
	{
#if RHI_ENABLE_RESOURCE_INFO
		if (!FApp::CanEverRender()) return -1;
		TArray<TSharedPtr<FRHIResourceStats>> All;
		RHIGetTrackedResourceStats(All);
		int64 Sum = 0;
		for (const TSharedPtr<FRHIResourceStats>& One : All)
		{
			if (One.IsValid() && One->bRayTracingAccelerationStructure && !One->bTransient) Sum += static_cast<int64>(One->SizeInBytes);
		}
		return Sum;
#else
		return -1;
#endif
	}

	/** Adds up what the parts in the world hold. A mesh or picture that several use goes to the first one found. */
	class FOwnerSum
	{
	public:
		void Begin(UWorld* World)
		{
			Work.Reset();
			Seen.Reset();
			Next = 0;
			Sum = OsdsMemory::FOwners();
			if (!World) return;
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				const AActor* Actor = *It;
				const bool bTile = Actor->IsA<AOsdsWorldTile>();
				const bool bCar = Actor->IsA<AOsdsVehicle>() || Actor->IsA<AOsdsTrafficCar>() || Actor->IsA<AOsdsCarPresentationActor>();
				const bool bTree = Actor->IsA<AOsdsTrees>();
				Actor->ForEachComponent<UMeshComponent>(false, [&](UMeshComponent* Part)
				{
					const bool bProp = bTile && Part->IsA<UInstancedStaticMeshComponent>();
					Work.Add({ Part, bProp ? &OsdsMemory::FOwners::Props : bTile ? &OsdsMemory::FOwners::Tiles : bCar ? &OsdsMemory::FOwners::Cars
						: bTree ? &OsdsMemory::FOwners::Trees : &OsdsMemory::FOwners::Other });
				});
			}
		}

		/** True when all is counted. */
		bool Step(double BudgetS)
		{
			const double Until = FPlatformTime::Seconds() + BudgetS;
			while (Next < Work.Num())
			{
				const FPart& Part = Work[Next++];
				if (UMeshComponent* Component = Part.Component.Get()) Sum.*(Part.Owner) += Count(*Component);
				if (FPlatformTime::Seconds() >= Until) break;
			}
			return Next >= Work.Num();
		}

		OsdsMemory::FOwners Sum;

	private:
		struct FPart
		{
			TWeakObjectPtr<UMeshComponent> Component;
			int64 OsdsMemory::FOwners::* Owner;
		};
		TArray<FPart> Work;
		TSet<FObjectKey> Seen;
		int32 Next = 0;

		bool IsNew(const UObject* Object)
		{
			bool bSeen = false;
			Seen.Add(FObjectKey(Object), &bSeen);
			return !bSeen;
		}

		int64 Count(UMeshComponent& Component)
		{
			int64 Bytes = 0;
			if (const UStaticMeshComponent* Static = Cast<UStaticMeshComponent>(&Component))
			{
				UStaticMesh* Mesh = Static->GetStaticMesh();
				if (Mesh && !Mesh->IsCompiling() && IsNew(Mesh)) Bytes += static_cast<int64>(Mesh->GetResourceSizeBytes(EResourceSizeMode::Exclusive));
			}
			else if (UProceduralMeshComponent* Made = Cast<UProceduralMeshComponent>(&Component); Made && Made->IsVisible())
			{
				for (int32 I = 0; I < Made->GetNumSections(); ++I)
				{
					const FProcMeshSection* Section = Made->GetProcMeshSection(I);
					// Position 12, tangents 8, four half-float UVs 16 and colour 4 bytes a corner; 4 bytes an index (estimate).
					if (Section) Bytes += static_cast<int64>(Section->ProcVertexBuffer.Num()) * 40 + static_cast<int64>(Section->ProcIndexBuffer.Num()) * 4;
				}
			}
			for (int32 I = 0; I < Component.GetNumMaterials(); ++I)
			{
				// Only the pictures that an instance sets: a base material's own are few and shared.
				const UMaterialInstance* Instance = Cast<UMaterialInstance>(Component.GetMaterial(I));
				while (Instance && IsNew(Instance))
				{
					for (const FTextureParameterValue& Value : Instance->TextureParameterValues)
					{
						UTexture* Texture = Value.ParameterValue;
						if (!Texture || !IsNew(Texture)) continue;
#if WITH_EDITOR
						if (Texture->IsCompiling()) continue;
#endif
						Bytes += static_cast<int64>(Texture->GetResourceSizeBytes(EResourceSizeMode::Exclusive));
					}
					Instance = Cast<UMaterialInstance>(Instance->Parent);
				}
			}
			return Bytes;
		}
	};

	/** One line under way: the kinds as they were when it was asked for, and the owners as far as counted. */
	struct FLineToCome
	{
		bool bOn = false;
		const TCHAR* When = TEXT("");
		OsdsMemory::FCard Card;
		OsdsMemory::FKinds Kinds;
		int64 Ram = 0;
		FOwnerSum Owners;

		void Begin(UWorld* World, const TCHAR* InWhen, bool bRayTracing)
		{
			Step(0.0, true); // a line still under way is not lost
			bOn = true;
			When = InWhen;
			Card = OsdsMemory::ReadCard();
			Ram = static_cast<int64>(FPlatformMemory::GetStats().UsedPhysical);
			const int64 Textures = static_cast<int64>(GRHIGlobals.StreamingTextureMemorySizeInKB + GRHIGlobals.NonStreamingTextureMemorySizeInKB) * 1024;
			const int64 Buffers = static_cast<int64>(GRHIGlobals.BufferMemorySize + GRHIGlobals.UniformBufferMemorySize);
			Kinds = OsdsMemory::Kinds(Card, Textures, Buffers, bRayTracing ? RayTracingBytes() : -1);
			Owners.Begin(World);
		}

		/** bLast: print it now, and say so if some parts were not counted. */
		void Step(double BudgetS, bool bLast = false)
		{
			if (!bOn) return;
			const bool bAll = Owners.Step(BudgetS);
			if (!bAll && !bLast) return;
			bOn = false;
			UE_LOG(LogOsdsMemory, Display, TEXT("%s%s"), *OsdsMemory::Line(When, Card, OsdsMemory::PeakUsed(), Ram, Kinds, Owners.Sum),
				bAll ? TEXT("") : TEXT(" (not every part was counted)"));
		}
	};
	FLineToCome GLine;
	/** A drive is under way, and when its second line is due (0: it was given). */
	bool bDriving = false;
	double GSecondLineAt = 0.0;

	/** 0 also in a game without a log: nobody would read the line. */
	int32 LineSwitch()
	{
		return UE_LOG_ACTIVE(LogOsdsMemory, Display) ? CVarMemoryLine.GetValueOnGameThread() : 0;
	}
}

OsdsMemory::FCard OsdsMemory::ReadCard()
{
	FCard Card;
#if PLATFORM_WINDOWS
	if (!bAsked && IsInGameThread() && GDynamicRHI) OpenAdapter();
	DXGI_QUERY_VIDEO_MEMORY_INFO Info;
	if (GAdapter && SUCCEEDED(GAdapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &Info)))
	{
		Card.bKnown = true;
		Card.Used = static_cast<int64>(Info.CurrentUsage);
		Card.Budget = static_cast<int64>(Info.Budget);
		GPeak = FMath::Max(GPeak, Card.Used);
	}
#endif
	return Card;
}

int64 OsdsMemory::PeakUsed()
{
	return GPeak;
}

OsdsMemory::FKinds OsdsMemory::Kinds(const FCard& Card, int64 Textures, int64 AllBuffers, int64 RayTracing)
{
	FKinds Out;
	Out.Textures = FMath::Max<int64>(Textures, 0);
	const int64 All = FMath::Max<int64>(AllBuffers, 0);
	// Ray tracing's memory is in the renderer's count of buffers.
	Out.RayTracing = RayTracing < 0 ? -1 : FMath::Min(RayTracing, All);
	Out.Buffers = All - FMath::Max<int64>(Out.RayTracing, 0);
	if (Card.bKnown)
	{
		const int64 Left = Card.Used - Out.Textures - All;
		Out.Rest = FMath::Max<int64>(Left, 0);
		Out.TooMuch = FMath::Max<int64>(-Left, 0);
	}
	return Out;
}

FString OsdsMemory::Line(const TCHAR* When, const FCard& Card, int64 Peak, int64 RamBytes, const FKinds& ByKind, const FOwners& ByOwner)
{
	FString Out = FString::Printf(TEXT("MEMORY (%s): "), When);
	Out += Card.bKnown
		? FString::Printf(TEXT("video used %.0f MB, allowed %.0f MB, free %.0f MB, peak %.0f MB"), Mb(Card.Used), Mb(Card.Budget), Mb(Card.Budget - Card.Used), Mb(FMath::Max(Peak, Card.Used)))
		: FString(TEXT("video used unknown, allowed unknown, free unknown, peak unknown"));
	Out += FString::Printf(TEXT("; RAM %.0f MB; by kind: textures %.0f, "), Mb(RamBytes), Mb(ByKind.Textures));
	Out += ByKind.RayTracing < 0 ? FString::Printf(TEXT("buffers with ray tracing %.0f"), Mb(ByKind.Buffers))
		: FString::Printf(TEXT("buffers %.0f, ray tracing %.0f"), Mb(ByKind.Buffers), Mb(ByKind.RayTracing));
	Out += Card.bKnown ? FString::Printf(TEXT(", unknown %.0f MB"), Mb(ByKind.Rest)) : FString(TEXT(", the rest unknown"));
	if (ByKind.TooMuch > 0) Out += FString::Printf(TEXT(" (the kinds count %.0f MB too much)"), Mb(ByKind.TooMuch));
	Out += FString::Printf(TEXT("; by owner, about: tiles %.0f, cars %.0f, props %.0f, trees %.0f, other %.0f MB"),
		Mb(ByOwner.Tiles), Mb(ByOwner.Cars), Mb(ByOwner.Props), Mb(ByOwner.Trees), Mb(ByOwner.Other));
	return Out;
}

void OsdsMemory::Loaded(UWorld* World)
{
	const int32 Switch = LineSwitch();
	if (Switch == 0) return;
	OSDS_HITCH_SCOPE("memory line");
	bDriving = true;
	GSecondLineAt = FPlatformTime::Seconds() + 30.0;
	GLine.Begin(World, TEXT("loading ended"), Switch >= 2);
}

void OsdsMemory::Tick(UWorld* World)
{
	if (!bDriving) return;
	if (GSecondLineAt > 0.0 && FPlatformTime::Seconds() >= GSecondLineAt)
	{
		OSDS_HITCH_SCOPE("memory line");
		GSecondLineAt = 0.0;
		const int32 Switch = LineSwitch();
		if (Switch != 0) GLine.Begin(World, TEXT("30 s"), Switch >= 2);
	}
	if (!GLine.bOn) return;
	OSDS_HITCH_SCOPE("memory line");
	GLine.Step(0.0003); // a third of a millisecond a frame
}

void OsdsMemory::Ended(UWorld* World)
{
	if (!bDriving) return;
	bDriving = false;
	GSecondLineAt = 0.0;
	OSDS_HITCH_SCOPE("memory line");
	GLine.Step(0.0, true); // a line still under way first
	if (LineSwitch() == 0) return;
	GLine.Begin(World, TEXT("the end"), true);
	GLine.Step(0.1, true); // the player waits for this one (0.1 s at most: a guess at what nobody minds here)
}
