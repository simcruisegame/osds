// Copyright OSDS contributors. All Rights Reserved.

#include "Live/OsdsNeuralDetail.h"

#include "Live/OsdsSavedPlaces.h"

#include "Async/Async.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "NNE.h"
#include "NNEModelData.h"
#include "NNERuntimeCPU.h"
#include "NNERuntimeGPU.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "World/OsdsWorldResources.h"

#if PLATFORM_WINDOWS
#include "RHI.h"
#include "Windows/AllowWindowsPlatformTypes.h"
#include <dxgi1_4.h>
#include "Windows/HideWindowsPlatformTypes.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogOsdsNeural, Log, All);

class FOsdsNeuralModel
{
public:
	TStrongObjectPtr<UNNEModelData> Data;
	TSharedPtr<UE::NNE::IModelGPU> GpuModel;
	TSharedPtr<UE::NNE::IModelInstanceGPU> Gpu;
	TSharedPtr<UE::NNE::IModelCPU> CpuModel;
	TSharedPtr<UE::NNE::IModelInstanceCPU> Cpu;
	TStrongObjectPtr<UNNEModelData> BigData;
	TSharedPtr<UE::NNE::IModelGPU> BigModel;
	TSharedPtr<UE::NNE::IModelInstanceGPU> Big;

	UE::NNE::IModelInstanceRunSync* Instance(bool bGpuFree) const
	{
		return Gpu.IsValid() && (bGpuFree || !Cpu.IsValid()) ? static_cast<UE::NNE::IModelInstanceRunSync*>(Gpu.Get()) : static_cast<UE::NNE::IModelInstanceRunSync*>(Cpu.Get());
	}
};

namespace OsdsNeuralPrivate
{
	FAutoConsoleCommand GBench(
		TEXT("OSDS.Neural.Bench"),
		TEXT("OSDS.Neural.Bench [image file]: run the AI detail engine on one aerial photograph (no cache) and log the time"),
		FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
		{
			FOsdsNeuralDetail& Neural = FOsdsNeuralDetail::Get();
			if (!Neural.Initialize())
			{
				UE_LOG(LogOsdsNeural, Warning, TEXT("AI detail engine not available: %s"), *Neural.Describe());
				return;
			}
			const FString Path = Args.Num() > 0 ? Args[0] : FPaths::ProjectDir() / TEXT("data/tiles/aerial/a-4545-6976.jpg");
			TArray<FColor> In, Out;
			int32 W = 0, H = 0, OW = 0, OH = 0;
			double Seconds = 0.0;
			if (!UOsdsWorldResources::DecodeImageFile(Path, In, W, H) || !Neural.Upscale(In, W, H, Out, OW, OH, Seconds))
			{
				UE_LOG(LogOsdsNeural, Warning, TEXT("Bench failed on %s"), *Path);
				return;
			}
			UE_LOG(LogOsdsNeural, Display, TEXT("Bench: %s %dx%d -> %dx%d in %.2f s (%d windows, %.1f ms each). %s"), *FPaths::GetCleanFilename(Path), W, H, OW, OH,
				Seconds, FOsdsNeuralDetail::WindowCount(W, H), Seconds * 1000.0 / FMath::Max(FOsdsNeuralDetail::WindowCount(W, H), 1), *Neural.Describe());
			IImageWrapperModule& Wrappers = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
			TSharedPtr<IImageWrapper> Jpeg = Wrappers.CreateImageWrapper(EImageFormat::JPEG);
			if (Jpeg && Jpeg->SetRaw(Out.GetData(), Out.Num() * sizeof(FColor), OW, OH, ERGBFormat::BGRA, 8))
			{
				const FString Saved = FPaths::ProjectSavedDir() / TEXT("NeuralDetail") / (FPaths::GetBaseFilename(Path) + TEXT("-bench.jpg"));
				FFileHelper::SaveArrayToFile(Jpeg->GetCompressed(95), *Saved);
				UE_LOG(LogOsdsNeural, Display, TEXT("Bench result: %s"), *Saved);
			}
		}));
}

FOsdsNeuralDetail& FOsdsNeuralDetail::Get()
{
	// Never destroyed (release bug R6): a function-static instance was destroyed by the C
	// runtime at process exit, after the engine had shut down. Its ONNX Runtime environment then
	// waited for its thread pool's workers, which were themselves waiting for the loader lock the
	// exiting thread held, so a Shipping game hung for ever after its window closed. The OS
	// frees the memory and the threads when the process ends.
	static FOsdsNeuralDetail* Instance = new FOsdsNeuralDetail();
	return *Instance;
}

int32 FOsdsNeuralDetail::WindowCount(int32 Width, int32 Height)
{
	const int32 Core = Window - 2 * Overlap;
	return FMath::DivideAndRoundUp(Width, Core) * FMath::DivideAndRoundUp(Height, Core);
}

bool FOsdsNeuralDetail::Initialize()
{
	check(IsInGameThread());
	if (bTried)
	{
		return bReady;
	}
	bTried = true;
	// Quitting while a photograph is being enhanced crashed the game on its way out (2.1 release
	// smoke test: the worker called into the image and inference modules as the engine unloaded
	// them). Stop the worker first and give it a moment to finish the window it is on.
	FCoreDelegates::OnPreExit.AddRaw(this, &FOsdsNeuralDetail::StopForExit);
	const TCHAR* Cmd = FCommandLine::Get();
	if (FParse::Param(Cmd, TEXT("OsdsNoNeural")) && !FParse::Param(Cmd, TEXT("OsdsNeural"))) // -OsdsNeural turns it back on for a drive test
	{
		RuntimeName = TEXT("off (-OsdsNoNeural)");
		return false;
	}
	int32 Scale = OutputScale;
	if (FParse::Value(Cmd, TEXT("OsdsNeuralScale="), Scale) && (Scale == 1 || Scale == 2 || Scale == 4))
	{
		OutputScale = Scale;
	}

	const FString ModelPath = FPaths::ProjectDir() / TEXT("data/ai/real-esrgan-general-x4v3.onnx");
	TArray64<uint8> Bytes;
	if (!FFileHelper::LoadFileToArray(Bytes, *ModelPath))
	{
		RuntimeName = TEXT("no model file: classic sharpening");
		bSharpenFallback = true;
		UE_LOG(LogOsdsNeural, Display, TEXT("AI detail engine off (no %s): aerial photographs get a classic unsharp mask"), *ModelPath);
		return false;
	}

	Model = MakeShared<FOsdsNeuralModel>();
	Model->Data.Reset(NewObject<UNNEModelData>(GetTransientPackage(), NAME_None, RF_Transient));
	Model->Data->Init(TEXT("onnx"), Bytes);

	// Where it runs: the GPU while nobody drives (bFrameIsFree), else the CPU and system RAM, so the
	// frame keeps the whole GPU. -OsdsNeuralDevice=cpu or gpu holds it to one. Either falls back to the other.
	FString Device = TEXT("auto");
	FParse::Value(Cmd, TEXT("OsdsNeuralDevice="), Device);
	auto TryGpu = [this]()
	{
		if (TWeakInterfacePtr<INNERuntimeGPU> Gpu = UE::NNE::GetRuntime<INNERuntimeGPU>(TEXT("NNERuntimeORTDml")); Gpu.IsValid()
			&& Gpu->CanCreateModelGPU(Model->Data.Get()) == INNERuntimeGPU::ECanCreateModelGPUStatus::Ok)
		{
			Model->GpuModel = Gpu->CreateModelGPU(Model->Data.Get());
			Model->Gpu = Model->GpuModel.IsValid() ? Model->GpuModel->CreateModelInstanceGPU() : nullptr;
			RuntimeName = TEXT("NNERuntimeORTDml (GPU)");
		}
	};
	auto TryCpu = [this]()
	{
		if (TWeakInterfacePtr<INNERuntimeCPU> Cpu = UE::NNE::GetRuntime<INNERuntimeCPU>(TEXT("NNERuntimeORTCpu")); Cpu.IsValid()
			&& Cpu->CanCreateModelCPU(Model->Data.Get()) == INNERuntimeCPU::ECanCreateModelCPUStatus::Ok)
		{
			Model->CpuModel = Cpu->CreateModelCPU(Model->Data.Get());
			Model->Cpu = Model->CpuModel.IsValid() ? Model->CpuModel->CreateModelInstanceCPU() : nullptr;
			RuntimeName = TEXT("NNERuntimeORTCpu (CPU and RAM)");
		}
	};
	if (Device.Equals(TEXT("gpu"), ESearchCase::IgnoreCase))
	{
		TryGpu();
		if (!Model->Gpu.IsValid()) { TryCpu(); }
	}
	else
	{
		TryCpu();
		if (!Model->Cpu.IsValid()) { TryGpu(); }
		else if (Device.Equals(TEXT("auto"), ESearchCase::IgnoreCase) && FApp::CanEverRender())
		{
			TryGpu();
			if (Model->Gpu.IsValid()) RuntimeName = TEXT("the GPU while loading, the CPU while driving");
		}
	}
	if (!Model->Instance(false))
	{
		UE_LOG(LogOsdsNeural, Display, TEXT("AI detail engine off: no NNE GPU runtime (runtimes: %s)"),
			*FString::Join(UE::NNE::GetAllRuntimeNames(), TEXT(", ")));
		RuntimeName = TEXT("no NNE runtime: classic sharpening");
		bSharpenFallback = true;
		Model.Reset();
		return false;
	}
	const uint32 Shape[] = {1, 3, static_cast<uint32>(Window), static_cast<uint32>(Window)};
	auto Accepts = [&Shape](UE::NNE::IModelInstanceRunSync* I) { return I->SetInputTensorShapes({UE::NNE::FTensorShape::Make(Shape)}) == UE::NNE::EResultStatus::Ok; };
	if (!Accepts(Model->Instance(false)) || !Accepts(Model->Instance(true)))
	{
		UE_LOG(LogOsdsNeural, Warning, TEXT("AI detail engine: the model refused a 1x3x%dx%d input"), Window, Window);
		Model.Reset();
		return false;
	}
	// The big window: the file fixes the window's size in its shapes, so the same network is loaded a second time with those
	// numbers changed (128 and 512 become BigWindow and four times that, each two bytes long as before). The card's part
	// of it is made in OpenBig.
	if (Model->Gpu.IsValid())
	{
		auto Dims = [](int32 Side)
		{
			const uint8 Lo = static_cast<uint8>((Side & 127) | 128), Hi = static_cast<uint8>(Side >> 7);
			return TArray<uint8>{ 0x0A, 0x03, 0x08, Lo, Hi, 0x0A, 0x03, 0x08, Lo, Hi }; // height and width of a tensor's shape
		};
		const TPair<TArray<uint8>, TArray<uint8>> Change[2] = { { Dims(Window), Dims(BigWindow) }, { Dims(Window * ModelScale), Dims(BigWindow * ModelScale) } };
		int32 Found = 0;
		for (int64 i = 0; i + 10 <= Bytes.Num(); ++i)
		{
			if (Bytes[i] != 0x0A || Bytes[i + 1] != 0x03) continue;
			for (const auto& Ch : Change)
			{
				if (FMemory::Memcmp(&Bytes[i], Ch.Key.GetData(), 10) != 0) continue;
				FMemory::Memcpy(&Bytes[i], Ch.Value.GetData(), 10);
				++Found;
				i += 9;
				break;
			}
		}
		if (Found >= 2)
		{
			Model->BigData.Reset(NewObject<UNNEModelData>(GetTransientPackage(), NAME_None, RF_Transient));
			Model->BigData->Init(TEXT("onnx"), Bytes);
			if (TWeakInterfacePtr<INNERuntimeGPU> Gpu = UE::NNE::GetRuntime<INNERuntimeGPU>(TEXT("NNERuntimeORTDml")); Gpu.IsValid()) Model->BigModel = Gpu->CreateModelGPU(Model->BigData.Get());
		}
	}
	// The worker encodes JPEGs with ImageWrapper; a module may only be loaded on the game thread.
	ImageWrappers = &FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
	bReady = true;
	UE_LOG(LogOsdsNeural, Display, TEXT("AI detail engine ready: Real-ESRGAN General x4v3 on %s, aerial photographs kept at %dx."), *RuntimeName, OutputScale);
	return true;
}

bool FOsdsNeuralDetail::Upscale(const TArray<FColor>& In, int32 Width, int32 Height, TArray<FColor>& Out, int32& OutWidth, int32& OutHeight, double& OutSeconds, int32 KeepScale)
{
	if (!bReady || !Model.IsValid() || Width <= 0 || Height <= 0 || In.Num() != Width * Height)
	{
		return false;
	}
	FScopeLock Guard(&RunLock);
	const int32 Core = Window - 2 * Overlap;
	const int32 OW = Width * ModelScale, OH = Height * ModelScale, OutWindow = Window * ModelScale;
	TArray<FColor> Full;
	Full.SetNumUninitialized(OW * OH);
	TArray<float> Input, Output;
	Input.SetNumUninitialized(3 * Window * Window);
	Output.SetNumUninitialized(3 * OutWindow * OutWindow);
	const int32 Plane = Window * Window, OutPlane = OutWindow * OutWindow;

	const double Start = FPlatformTime::Seconds();
	for (int32 CY = 0; CY < Height; CY += Core)
	{
		for (int32 CX = 0; CX < Width; CX += Core)
		{
			if (bStopping) return false;
			const int32 SX = CX - Overlap, SY = CY - Overlap;
			for (int32 Y = 0; Y < Window; ++Y)
			{
				const int32 IY = FMath::Clamp(SY + Y, 0, Height - 1);
				for (int32 X = 0; X < Window; ++X)
				{
					const FColor& C = In[IY * Width + FMath::Clamp(SX + X, 0, Width - 1)];
					const int32 I = Y * Window + X;
					Input[I] = C.R / 255.0f;
					Input[Plane + I] = C.G / 255.0f;
					Input[2 * Plane + I] = C.B / 255.0f;
				}
			}
			const UE::NNE::FTensorBindingCPU InBinding{Input.GetData(), static_cast<uint64>(Input.Num() * sizeof(float))};
			const UE::NNE::FTensorBindingCPU OutBinding{Output.GetData(), static_cast<uint64>(Output.Num() * sizeof(float))};
			const double RunStart = FPlatformTime::Seconds();
			const bool bFree = bFrameIsFree; // looked at for every window: a drive can start in the middle of a photograph
			UE::NNE::IModelInstanceRunSync* Instance = Model->Instance(bFree);
			bool bRan = Instance->RunSync({InBinding}, {OutBinding}) == UE::NNE::EResultStatus::Ok;
			if (!bRan && Model->Cpu.IsValid() && Instance != Model->Cpu.Get()) bRan = Model->Cpu->RunSync({InBinding}, {OutBinding}) == UE::NNE::EResultStatus::Ok;
			if (!bRan)
			{
				UE_LOG(LogOsdsNeural, Warning, TEXT("AI detail engine: inference failed"));
				return false;
			}
			// (The ground pictures are many: KeepScale. They leave most of the CPU to the drive too.)
			if (Duty < 0.999f && !bFree && !IsInGameThread() && (KeepScale > 0 || Instance == Model->Gpu.Get()))
			{
				// Leave the GPU to the frame between windows.
				FPlatformProcess::Sleep(static_cast<float>((FPlatformTime::Seconds() - RunStart) * (1.0 / FMath::Max(Duty, 0.05f) - 1.0)));
			}
			// Keep the core of the window: the overlap hides the network's edge effects.
			const int32 CoreW = FMath::Min(Core, Width - CX), CoreH = FMath::Min(Core, Height - CY);
			for (int32 Y = 0; Y < CoreH * ModelScale; ++Y)
			{
				const int32 WY = Overlap * ModelScale + Y;
				FColor* Row = &Full[(CY * ModelScale + Y) * OW + CX * ModelScale];
				for (int32 X = 0; X < CoreW * ModelScale; ++X)
				{
					const int32 I = WY * OutWindow + Overlap * ModelScale + X;
					Row[X] = FColor(
						static_cast<uint8>(FMath::Clamp(Output[I] * 255.0f + 0.5f, 0.0f, 255.0f)),
						static_cast<uint8>(FMath::Clamp(Output[OutPlane + I] * 255.0f + 0.5f, 0.0f, 255.0f)),
						static_cast<uint8>(FMath::Clamp(Output[2 * OutPlane + I] * 255.0f + 0.5f, 0.0f, 255.0f)), 255);
				}
			}
		}
	}
	OutSeconds = FPlatformTime::Seconds() - Start;
	TotalSeconds += OutSeconds;
	Images++;

	const int32 Factor = ModelScale / FMath::Clamp(KeepScale > 0 ? KeepScale : OutputScale, 1, ModelScale);
	if (Factor > 1)
	{
		Downsample(Full, OW, OH, Factor, Out);
		OutWidth = OW / Factor;
		OutHeight = OH / Factor;
	}
	else
	{
		Out = MoveTemp(Full);
		OutWidth = OW;
		OutHeight = OH;
	}
	return true;
}

bool FOsdsNeuralDetail::OpenBig()
{
	if (!bReady || !Model.IsValid() || !Model->BigModel.IsValid()) return false;
	if (Model->Big.IsValid()) return true;
	// The network's own buffers and the place's textures still to come have to fit: never into swapping (estimate).
	if (FreeVideoMemory() < (1200ll << 20))
	{
		UE_LOG(LogOsdsNeural, Display, TEXT("AI detail engine: too little free video memory for the ground pictures"));
		return false;
	}
	const double Start = FPlatformTime::Seconds();
	TSharedPtr<UE::NNE::IModelInstanceGPU> Big = Model->BigModel->CreateModelInstanceGPU();
	const uint32 Shape[] = { 1, 3, static_cast<uint32>(BigWindow), static_cast<uint32>(BigWindow) };
	if (!Big.IsValid() || Big->SetInputTensorShapes({ UE::NNE::FTensorShape::Make(Shape) }) != UE::NNE::EResultStatus::Ok) return false;
	Model->Big = Big;
	UE_LOG(LogOsdsNeural, Display, TEXT("AI detail engine: %d px windows ready in %.2f s"), BigWindow, FPlatformTime::Seconds() - Start);
	return true;
}

bool FOsdsNeuralDetail::RunBig(const TArray<float>& In, TArray<float>& Out)
{
	if (bStopping || !Model.IsValid() || !Model->Big.IsValid() || In.Num() != 3 * BigWindow * BigWindow || Out.Num() != In.Num() * ModelScale * ModelScale) return false;
	const UE::NNE::FTensorBindingCPU From{ const_cast<float*>(In.GetData()), static_cast<uint64>(In.Num() * sizeof(float)) };
	const UE::NNE::FTensorBindingCPU To{ Out.GetData(), static_cast<uint64>(Out.Num() * sizeof(float)) };
	return Model->Big->RunSync({ From }, { To }) == UE::NNE::EResultStatus::Ok;
}

void FOsdsNeuralDetail::CloseBig()
{
	if (Model.IsValid()) Model->Big.Reset();
}

int64 FOsdsNeuralDetail::FreeVideoMemory(int64* OutUsed)
{
	if (OutUsed) *OutUsed = 0;
	int64 Free = MAX_int64;
#if PLATFORM_WINDOWS
	IDXGIFactory1* Factory = nullptr;
	if (FAILED(::CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&Factory)))) return Free;
	IDXGIAdapter1* Adapter = nullptr;
	for (uint32 i = 0; Factory->EnumAdapters1(i, &Adapter) == S_OK; ++i)
	{
		DXGI_ADAPTER_DESC1 Desc;
		IDXGIAdapter3* Three = nullptr;
		DXGI_QUERY_VIDEO_MEMORY_INFO Info;
		const bool bOurs = SUCCEEDED(Adapter->GetDesc1(&Desc)) && Desc.VendorId == GRHIVendorId && Desc.DeviceId == GRHIDeviceId;
		if (bOurs && SUCCEEDED(Adapter->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&Three))))
		{
			if (SUCCEEDED(Three->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &Info)))
			{
				Free = static_cast<int64>(Info.Budget) - static_cast<int64>(Info.CurrentUsage);
				if (OutUsed) *OutUsed = static_cast<int64>(Info.CurrentUsage);
			}
			Three->Release();
		}
		Adapter->Release();
		if (bOurs) break;
	}
	Factory->Release();
#endif
	return Free;
}

void FOsdsNeuralDetail::Downsample(const TArray<FColor>& In, int32 Width, int32 Height, int32 Factor, TArray<FColor>& Out)
{
	const int32 W = Width / Factor, H = Height / Factor, N = Factor * Factor;
	Out.SetNumUninitialized(W * H);
	for (int32 Y = 0; Y < H; ++Y)
	{
		for (int32 X = 0; X < W; ++X)
		{
			uint32 R = 0, G = 0, B = 0, A = 0;
			for (int32 DY = 0; DY < Factor; ++DY)
			{
				const FColor* Row = &In[(Y * Factor + DY) * Width + X * Factor];
				for (int32 DX = 0; DX < Factor; ++DX)
				{
					R += Row[DX].R; G += Row[DX].G; B += Row[DX].B; A += Row[DX].A;
				}
			}
			Out[Y * W + X] = FColor((R + N / 2) / N, (G + N / 2) / N, (B + N / 2) / N, (A + N / 2) / N);
		}
	}
}

FString FOsdsNeuralDetail::CachePath(const FString& SourcePath) const
{
	// The source file's size and time stamp are in the name: a new photograph is enhanced again.
	const FFileStatData Stat = IFileManager::Get().GetStatData(*SourcePath);
	return FPaths::ProjectSavedDir() / TEXT("NeuralDetail") / FString::Printf(TEXT("%s-x%d-%llx.jpg"), *FPaths::GetBaseFilename(SourcePath), OutputScale,
		static_cast<unsigned long long>(Stat.FileSize ^ Stat.ModificationTime.GetTicks()));
}

bool FOsdsNeuralDetail::EnhanceAerial(const FString& SourcePath, TArray<FColor>& Pixels, int32& Width, int32& Height, TFunction<bool()> Wanted)
{
	if (!bReady)
	{
		// Without the network the photograph still gets a classic unsharp mask, in place.
		if (bSharpenFallback && Pixels.Num() == Width * Height)
		{
			UnsharpMask(Pixels, Width, Height, 0.6f);
			return true;
		}
		return false;
	}
	if (Pixels.IsEmpty() || OutputScale <= 1)
	{
		return false;
	}
	const FString Cached = CachePath(SourcePath);
	TArray<FColor> Enhanced;
	int32 W = 0, H = 0;
	if (IFileManager::Get().FileExists(*Cached) && UOsdsWorldResources::DecodeImageFile(Cached, Enhanced, W, H) && W == Width * OutputScale && H == Height * OutputScale)
	{
		Pixels = MoveTemp(Enhanced);
		Width = W;
		Height = H;
		OsdsSavedPlaces::Touch(Cached); // visited: its keep time starts again
		return true;
	}
	FScopeLock Guard(&QueueLock);
	if (Wanted) Wants.Add(SourcePath, MoveTemp(Wanted)); // the newest asker's: a tile may be built again meanwhile
	if (!bStopping && !Queued.Contains(SourcePath))
	{
		Queued.Add(SourcePath);
		Queue.Add(SourcePath);
		if (!bWorkerRunning)
		{
			bWorkerRunning = true;
			Async(EAsyncExecution::Thread, [this]() { RunWorker(); });
		}
	}
	return false;
}

bool FOsdsNeuralDetail::IsWanted(const FString& SourcePath)
{
	TFunction<bool()> Wanted;
	{
		FScopeLock Guard(&QueueLock);
		if (const TFunction<bool()>* Found = Wants.Find(SourcePath)) Wanted = *Found;
	}
	return !Wanted || Wanted();
}

int32 FOsdsNeuralDetail::NumWaiting()
{
	FScopeLock Guard(&QueueLock);
	return Queued.Num();
}

bool FOsdsNeuralDetail::HasGpu() const
{
	return bReady && Model.IsValid() && Model->Gpu.IsValid();
}

void FOsdsNeuralDetail::StopForExit()
{
	bStopping = true;
	const double Until = FPlatformTime::Seconds() + 20.0;
	for (;;)
	{
		{
			FScopeLock Guard(&QueueLock);
			if (!bWorkerRunning) return;
		}
		if (FPlatformTime::Seconds() > Until)
		{
			UE_LOG(LogOsdsNeural, Warning, TEXT("AI detail engine: the worker did not stop within 20 s of quitting"));
			return;
		}
		FPlatformProcess::Sleep(0.01f);
	}
}

void FOsdsNeuralDetail::RunWorker()
{
	for (;;)
	{
		FString Path;
		{
			FScopeLock Guard(&QueueLock);
			if (Queue.IsEmpty() || bStopping)
			{
				bWorkerRunning = false;
				return;
			}
			// Newest first: the photograph the car has just reached matters most.
			Path = Queue.Pop();
		}
		if (IsWanted(Path))
		{
			const double Start = FPlatformTime::Seconds();
			Process(Path);
			LastSeconds = FPlatformTime::Seconds() - Start;
		}
		++Done;
		FScopeLock Guard(&QueueLock);
		Queued.Remove(Path);
	}
}

void FOsdsNeuralDetail::Process(const FString& SourcePath)
{
	TArray<FColor> In, Out;
	int32 W = 0, H = 0, OW = 0, OH = 0;
	double Seconds = 0.0;
	const double Start = FPlatformTime::Seconds();
	if (bStopping || !UOsdsWorldResources::DecodeImageFile(SourcePath, In, W, H) || !Upscale(In, W, H, Out, OW, OH, Seconds) || bStopping)
	{
		return;
	}
	UE_LOG(LogOsdsNeural, Display, TEXT("AI detail: %s %dx%d -> %dx%d, %.1f s of inference on %s, %.1f s in all"), *FPaths::GetCleanFilename(SourcePath),
		W, H, OW, OH, Seconds, *RuntimeName, FPlatformTime::Seconds() - Start);
	TSharedPtr<IImageWrapper> Jpeg = ImageWrappers ? ImageWrappers->CreateImageWrapper(EImageFormat::JPEG) : nullptr;
	if (Jpeg && Jpeg->SetRaw(Out.GetData(), Out.Num() * sizeof(FColor), OW, OH, ERGBFormat::BGRA, 8))
	{
		FFileHelper::SaveArrayToFile(Jpeg->GetCompressed(92), *CachePath(SourcePath));
	}
	const FString Key = FPaths::GetCleanFilename(SourcePath);
	// The texture's mip chain here, on the worker: the game thread only copies it in.
	TSharedRef<TArray<TArray<FColor>>> Mips = MakeShared<TArray<TArray<FColor>>>();
	UOsdsWorldResources::BuildMipChain(Out, OW, OH, true, *Mips);
	AsyncTask(ENamedThreads::GameThread, [this, SourcePath, Key, Mips, OW, OH]()
	{
		if (OnEnhanced && IsWanted(SourcePath))
		{
			OnEnhanced(Key, *Mips, OW, OH);
		}
	});
}

void FOsdsNeuralDetail::UnsharpMask(TArray<FColor>& Pixels, int32 Width, int32 Height, float InAmount, float SigmaPx, int32 Threshold)
{
	if (Width < 3 || Height < 3 || Pixels.Num() != Width * Height || InAmount <= 0.0f)
	{
		return;
	}
	// Luminance (Rec. 709 weights on the 8-bit values), blurred by a separable Gaussian.
	const int32 N = Width * Height;
	TArray<float> Luma, Tmp, Blur;
	Luma.SetNumUninitialized(N);
	Tmp.SetNumUninitialized(N);
	Blur.SetNumUninitialized(N);
	for (int32 I = 0; I < N; ++I)
	{
		const FColor& C = Pixels[I];
		Luma[I] = 0.2126f * C.R + 0.7152f * C.G + 0.0722f * C.B;
	}
	const int32 Radius = FMath::Max(1, FMath::CeilToInt(SigmaPx * 2.5f));
	TArray<float> Kernel;
	float Sum = 0.0f;
	for (int32 K = -Radius; K <= Radius; ++K)
	{
		const float V = FMath::Exp(-0.5f * FMath::Square(K / SigmaPx));
		Kernel.Add(V);
		Sum += V;
	}
	for (float& V : Kernel)
	{
		V /= Sum;
	}
	for (int32 Y = 0; Y < Height; ++Y)
	{
		for (int32 X = 0; X < Width; ++X)
		{
			float Acc = 0.0f;
			for (int32 K = -Radius; K <= Radius; ++K)
			{
				Acc += Kernel[K + Radius] * Luma[Y * Width + FMath::Clamp(X + K, 0, Width - 1)];
			}
			Tmp[Y * Width + X] = Acc;
		}
	}
	for (int32 Y = 0; Y < Height; ++Y)
	{
		for (int32 X = 0; X < Width; ++X)
		{
			float Acc = 0.0f;
			for (int32 K = -Radius; K <= Radius; ++K)
			{
				Acc += Kernel[K + Radius] * Tmp[FMath::Clamp(Y + K, 0, Height - 1) * Width + X];
			}
			Blur[Y * Width + X] = Acc;
		}
	}
	// The luminance detail goes back on every channel (no colour fringes); small differences are
	// JPEG noise and stay as they are.
	for (int32 I = 0; I < N; ++I)
	{
		const float Detail = Luma[I] - Blur[I];
		if (FMath::Abs(Detail) < Threshold)
		{
			continue;
		}
		const float Add = InAmount * Detail;
		FColor& C = Pixels[I];
		C.R = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(C.R + Add), 0, 255));
		C.G = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(C.G + Add), 0, 255));
		C.B = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(C.B + Add), 0, 255));
	}
}

FString FOsdsNeuralDetail::Describe() const
{
	return FString::Printf(TEXT("AI detail engine: %s, %d photographs, %.1f s of inference in total"), RuntimeName.IsEmpty() ? TEXT("not started") : *RuntimeName,
		Images, TotalSeconds);
}
