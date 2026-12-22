// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

#include <atomic>

/**
 * The local AI detail engine: a neural super-resolution network that runs on the
 * player's own GPU through Unreal's Neural Network Engine (NNE, ONNX Runtime with
 * DirectML), with no cloud and no key.
 *
 * It adds detail to the aerial photographs the ground is shaded with: each zoom-14
 * photograph (1024 px for 2.2 km, about 2 m a pixel) goes through Real-ESRGAN General
 * x4v3 (BSD-3, Xintao Wang et al.; ONNX export by Qualcomm AI Hub) in 128 px windows
 * with an 8 px overlap, and comes out at OutputScale times the pixels. That runs once
 * per photograph, on a worker thread while the tile streams in, and the result is
 * kept under Saved/NeuralDetail, so a place costs its inference only the first time
 * and nothing while you drive.
 *
 * Model: data/ai/real-esrgan-general-x4v3.onnx (weights embedded by
 * scripts/ai/embed_onnx_external.py). Command line: -OsdsNoNeural turns it off,
 * -OsdsNeuralScale=2|4 sets the kept resolution (default 2: 2048 px photographs).
 * Console: OSDS.Neural.Bench <image> times one photograph and logs the GPU cost.
 *
 * Licence: code and weights BSD 3-Clause (licenses/Real-ESRGAN-BSD-3-Clause.txt); the project's
 * rule is the makers' licence for the weights. Without the model file, or with no NNE runtime,
 * aerial photographs get a classic unsharp mask instead (UnsharpMask).
 */
class OSDS_API FOsdsNeuralDetail
{
public:
	static FOsdsNeuralDetail& Get();

	/** Loads the model on the GPU runtime. Game thread (it creates a UObject). False when unavailable. */
	bool Initialize();

	bool IsReady() const { return bReady; }

	/**
	 * Replaces Pixels (Width x Height, BGRA) with the enhanced photograph of SourcePath when the
	 * cache has it (any thread). Otherwise it leaves the pixels alone, so the tile shows at once,
	 * queues the photograph for the background worker and returns false; OnEnhanced reports
	 * the result on the game thread. Wanted (any thread, unset: always) is asked before the work and
	 * again just before the result is shown: false once the tile draws something better.
	 */
	bool EnhanceAerial(const FString& SourcePath, TArray<FColor>& Pixels, int32& Width, int32& Height, TFunction<bool()> Wanted = nullptr);

	/** Game thread: a sharper photograph is here; false while no tile draws the old one yet (key = its file name, as the streamer's AerialKey). */
	TFunction<bool(const FString& Key, TArray<TArray<FColor>>& Mips, int32 Width, int32 Height)> OnEnhanced;

	/**
	 * GPU share the background worker may take: after each window it rests (1 / Duty - 1) times
	 * the window's own time, so the frame rate keeps most of the GPU. 1 = no rest.
	 */
	float Duty = 0.35f;

	/**
	 * The game sets it while nobody drives (the main menu, a place still loading): the worker then uses the
	 * whole GPU, about 0.9 s a photograph on an RTX 2070 against 26 s on the CPU. While driving it stays on the CPU.
	 */
	std::atomic<bool> bFrameIsFree{false};

	/** Photographs waiting or in work, photographs done since the start, and the seconds the last one took. Any thread. */
	int32 NumWaiting();
	int32 NumDone() const { return Done; }
	double SecondsEach() const { return LastSeconds; }
	/** It has the GPU to run on while nobody drives (the CPU alone takes too long to wait for). */
	bool HasGpu() const;

	/** Runs the network over an image without the cache. Seconds of inference in OutSeconds. */
	bool Upscale(const TArray<FColor>& In, int32 Width, int32 Height, TArray<FColor>& Out, int32& OutWidth, int32& OutHeight, double& OutSeconds, int32 KeepScale = 0);

	/**
	 * The same network over a bigger window, for the ground pictures (World/OsdsGroundUpscale) while nobody drives:
	 * fewer, larger runs keep the card busy. Worker thread. OpenBig is false without a card or with too little free
	 * video memory; CloseBig gives the memory back for the drive.
	 */
	static constexpr int32 BigWindow = 288;
	static constexpr int32 BigPad = 16;
	bool OpenBig();
	bool RunBig(const TArray<float>& In, TArray<float>& Out);
	void CloseBig();
	bool IsStopping() const { return bStopping; }
	/** What Windows lets this game still take on the card, bytes; a large number when it cannot be asked. Any thread. */
	static int64 FreeVideoMemory(int64* OutUsed = nullptr);

	/** Window and overlap of the tiled inference, input pixels. */
	static constexpr int32 Window = 128;
	static constexpr int32 Overlap = 8;
	static constexpr int32 ModelScale = 4;

	/** Number of network runs for an image (windows of Window - 2 * Overlap core pixels). */
	static int32 WindowCount(int32 Width, int32 Height);

	/** Box-filters an image down by an integer factor. */
	static void Downsample(const TArray<FColor>& In, int32 Width, int32 Height, int32 Factor, TArray<FColor>& Out);

	/**
	 * The fallback when the model is not there or no NNE runtime loads: a classic luminance-only
	 * unsharp mask (the photograph minus a Gaussian blur of SigmaPx, times Amount, added back,
	 * leaving differences under Threshold alone as JPEG noise). Pure, any thread; about 15 ms for
	 * a 1024 px photograph.
	 */
	static void UnsharpMask(TArray<FColor>& Pixels, int32 Width, int32 Height, float Amount, float SigmaPx = 1.0f, int32 Threshold = 3);

	FString Describe() const;

private:
	FString CachePath(const FString& SourcePath) const;
	void RunWorker();
	void Process(const FString& SourcePath);
	/** False once nobody wants the photograph (EnhanceAerial's Wanted). */
	bool IsWanted(const FString& SourcePath);

	FCriticalSection QueueLock;
	TArray<FString> Queue;
	TSet<FString> Queued;
	TMap<FString, TFunction<bool()>> Wants; // by source path, the newest asker's
	bool bWorkerRunning = false;
	/** Set when the game starts to quit: the worker stops between windows (see StopForExit). */
	std::atomic<bool> bStopping{false};
	void StopForExit();

	bool bTried = false;
	bool bReady = false;
	bool bSharpenFallback = false;
	int32 OutputScale = 2;
	FString RuntimeName;
	FCriticalSection RunLock;
	TSharedPtr<class FOsdsNeuralModel> Model;
	/** Loaded on the game thread in Initialize; the worker only uses it. */
	class IImageWrapperModule* ImageWrappers = nullptr;
	std::atomic<int32> Done{0};
	std::atomic<double> LastSeconds{1.0};
	double TotalSeconds = 0.0;
	int32 Images = 0;
};
