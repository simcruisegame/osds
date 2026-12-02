// Copyright OSDS contributors. All Rights Reserved.

// DLSS Super Resolution (NVIDIA NGX, D3D12) behind the engine's third-party temporal upscaler.
// Inputs: HDR scene colour before tonemap and UI, reversed-Z depth, motion vectors at render size
// (OsdsDlssMotionVectors.usf), the engine's jitter and pre-exposure; DLSS estimates exposure itself.

#include "OsdsDlss.h"
#include "OsdsUpscaler.h"

#if OSDS_WITH_DLSS

#include "Async/Async.h"
#include "GlobalShader.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "ID3D12DynamicRHI.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "RenderGraphUtils.h"
#include "RenderingThread.h"
#include "Runtime/Launch/Resources/Version.h"
#include "RHI.h"
#include "SceneView.h"
#include "SceneViewExtension.h"
#include "ShaderParameterStruct.h"
#include "TemporalUpscaler.h"

THIRD_PARTY_INCLUDES_START
#include "Windows/AllowWindowsPlatformTypes.h"
#include "nvsdk_ngx.h"
#include "nvsdk_ngx_helpers.h"
#include "Windows/HideWindowsPlatformTypes.h"
THIRD_PARTY_INCLUDES_END

DEFINE_LOG_CATEGORY_STATIC(LogOsdsDlss, Log, All);

extern TAutoConsoleVariable<FString> CVarOsdsUpscaler;
extern TAutoConsoleVariable<FString> CVarOsdsDlssPreset;

namespace
{
	// OSDS's NGX project id: any fixed GUID identifies a custom integration to NGX.
	const char* ProjectId = "6f1c9d52-2b7e-4c3a-9a61-0d5e8b7f4a29";

	class FOsdsDlssMotionVectorsCS : public FGlobalShader
	{
	public:
		DECLARE_GLOBAL_SHADER(FOsdsDlssMotionVectorsCS);
		SHADER_USE_PARAMETER_STRUCT(FOsdsDlssMotionVectorsCS, FGlobalShader);

		BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
			SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
			SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneDepthTexture)
			SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneVelocityTexture)
			SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float2>, OutMotionVectors)
			SHADER_PARAMETER(FUintVector2, ViewMin)
			SHADER_PARAMETER(FUintVector2, ViewSize)
		END_SHADER_PARAMETER_STRUCT()

		static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
		{
			return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
		}
	};
	IMPLEMENT_GLOBAL_SHADER(FOsdsDlssMotionVectorsCS, "/OsdsShaders/OsdsDlssMotionVectors.usf", "MainCS", SF_Compute);

	BEGIN_SHADER_PARAMETER_STRUCT(FOsdsDlssPassParameters, )
		RDG_TEXTURE_ACCESS(Color, ERHIAccess::SRVCompute)
		RDG_TEXTURE_ACCESS(Depth, ERHIAccess::SRVCompute)
		RDG_TEXTURE_ACCESS(MotionVectors, ERHIAccess::SRVCompute)
		RDG_TEXTURE_ACCESS(Output, ERHIAccess::UAVCompute)
	END_SHADER_PARAMETER_STRUCT()

	NVSDK_NGX_PerfQuality_Value QualityFor(float Fraction)
	{
		const FString Mode = OsdsUpscaler::QualityModeName(Fraction);
		if (Mode == TEXT("dlaa")) return NVSDK_NGX_PerfQuality_Value_DLAA;
		if (Mode == TEXT("quality")) return NVSDK_NGX_PerfQuality_Value_MaxQuality;
		if (Mode == TEXT("balanced")) return NVSDK_NGX_PerfQuality_Value_Balanced;
		if (Mode == TEXT("performance")) return NVSDK_NGX_PerfQuality_Value_MaxPerf;
		return NVSDK_NGX_PerfQuality_Value_UltraPerformance;
	}

	/** NGX and its one DLSS feature (the player's view). Used on the RHI thread after Initialize. */
	struct FNgx
	{
		ID3D12Device* Device = nullptr;
		NVSDK_NGX_Parameter* Parameters = nullptr;
		NVSDK_NGX_Handle* Feature = nullptr;
		FIntPoint CreatedInput = FIntPoint::ZeroValue;
		FIntPoint CreatedOutput = FIntPoint::ZeroValue;
		int32 CreatedPreset = -1;
		// Set when the feature cannot be created or evaluated: TSR from the next frame on.
		std::atomic<bool> bFailed{false};
		bool bResetNext = true;

		void ReleaseFeature()
		{
			if (Feature)
			{
				NVSDK_NGX_D3D12_ReleaseFeature(Feature);
				Feature = nullptr;
			}
		}
	};
	FNgx Ngx;

	struct FDispatch
	{
		FRHITexture* Color = nullptr;
		FRHITexture* Depth = nullptr;
		FRHITexture* MotionVectors = nullptr;
		FRHITexture* Output = nullptr;
		FIntPoint InputMin;
		FIntPoint InputSize;
		FIntPoint DepthMin;
		FIntPoint OutputSize;
		FVector2f Jitter;
		float PreExposure = 1.0f;
		float DeltaMs = 16.7f; // one 60 Hz frame until the view family says otherwise (estimate)
		int32 Preset = 0;
		bool bReset = false;
	};

	void Fail(const TCHAR* What, NVSDK_NGX_Result Result)
	{
		Ngx.bFailed = true;
		UE_LOG(LogOsdsDlss, Error, TEXT("DLSS %s failed (0x%08x %s); using TSR from now on"), What, static_cast<uint32>(Result), GetNGXResultAsString(Result));
		// The graphics preset takes its TSR resolution and sharpening back; frames already in flight show the last output.
		AsyncTask(ENamedThreads::GameThread, []() { OsdsUpscaler::OnDlssFailed().Broadcast(); });
	}

	/** (Re)creates the feature when the output, the model or the render size's range changes. */
	bool EnsureFeature(ID3D12GraphicsCommandList* List, const FDispatch& D)
	{
		// Dynamic resolution moves the render size a little under the size the feature was made for; the frame guard's
		// floor is 85 % of the preset's (OsdsGraphics.cpp), so 0.8 keeps it from recreating the feature every frame (estimate).
		const bool bFits = D.InputSize.X <= Ngx.CreatedInput.X && D.InputSize.Y <= Ngx.CreatedInput.Y &&
			D.InputSize.X >= Ngx.CreatedInput.X * 0.8f && D.InputSize.Y >= Ngx.CreatedInput.Y * 0.8f;
		if (Ngx.Feature && bFits && D.OutputSize == Ngx.CreatedOutput && D.Preset == Ngx.CreatedPreset)
		{
			return true;
		}
		if (Ngx.Feature)
		{
			// Rare (a preset change or a resize): wait for the frames still using the old feature.
			GetID3D12DynamicRHI()->RHIRunOnQueue(ED3D12RHIRunOnQueueType::Graphics, [](ID3D12CommandQueue* Queue)
			{
				TRefCountPtr<ID3D12Fence> Fence;
				if (SUCCEEDED(Ngx.Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(Fence.GetInitReference()))))
				{
					Queue->Signal(Fence, 1);
					Fence->SetEventOnCompletion(1, nullptr);
				}
			}, true);
			Ngx.ReleaseFeature();
		}

		NVSDK_NGX_DLSS_Create_Params Create = {};
		Create.Feature.InWidth = D.InputSize.X;
		Create.Feature.InHeight = D.InputSize.Y;
		Create.Feature.InTargetWidth = D.OutputSize.X;
		Create.Feature.InTargetHeight = D.OutputSize.Y;
		Create.Feature.InPerfQualityValue = QualityFor(static_cast<float>(D.InputSize.X) / D.OutputSize.X);
		Create.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
			NVSDK_NGX_DLSS_Feature_Flags_DepthInverted | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
		for (const char* Hint : { NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality,
			NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance,
			NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance })
		{
			NVSDK_NGX_Parameter_SetUI(Ngx.Parameters, Hint, D.Preset);
		}
		const NVSDK_NGX_Result Result = NGX_D3D12_CREATE_DLSS_EXT(List, 1, 1, &Ngx.Feature, Ngx.Parameters, &Create);
		if (NVSDK_NGX_FAILED(Result))
		{
			Ngx.Feature = nullptr;
			Fail(TEXT("feature creation"), Result);
			return false;
		}
		Ngx.CreatedInput = D.InputSize;
		Ngx.CreatedOutput = D.OutputSize;
		Ngx.CreatedPreset = D.Preset;
		Ngx.bResetNext = true;
		UE_LOG(LogOsdsDlss, Display, TEXT("DLSS feature: render %dx%d -> output %dx%d (also the present size), %s mode, preset hint %d, HDR scene colour before tonemap and UI, inverted depth, low-res motion vectors, auto exposure; tonemap, UI and HUD draw after DLSS at the output size"),
			D.InputSize.X, D.InputSize.Y, D.OutputSize.X, D.OutputSize.Y,
			OsdsUpscaler::QualityModeName(static_cast<float>(D.InputSize.X) / D.OutputSize.X), D.Preset);
		return true;
	}

	void Evaluate(FRHICommandList& RHICmdList, const FDispatch& D)
	{
		ID3D12DynamicRHI* RHI = GetID3D12DynamicRHI();
		ID3D12GraphicsCommandList* List = RHI->RHIGetGraphicsCommandList(RHICmdList, 0);
		if (!Ngx.bFailed && EnsureFeature(List, D))
		{
			NVSDK_NGX_D3D12_DLSS_Eval_Params Eval = {};
			Eval.Feature.pInColor = RHI->RHIGetResource(D.Color);
			Eval.Feature.pInOutput = RHI->RHIGetResource(D.Output);
			Eval.pInDepth = RHI->RHIGetResource(D.Depth);
			Eval.pInMotionVectors = RHI->RHIGetResource(D.MotionVectors);
			Eval.InJitterOffsetX = D.Jitter.X;
			Eval.InJitterOffsetY = D.Jitter.Y;
			Eval.InRenderSubrectDimensions = { static_cast<unsigned int>(D.InputSize.X), static_cast<unsigned int>(D.InputSize.Y) };
			Eval.InColorSubrectBase = { static_cast<unsigned int>(D.InputMin.X), static_cast<unsigned int>(D.InputMin.Y) };
			Eval.InDepthSubrectBase = { static_cast<unsigned int>(D.DepthMin.X), static_cast<unsigned int>(D.DepthMin.Y) };
			Eval.InMVScaleX = 1.0f;
			Eval.InMVScaleY = 1.0f;
			Eval.InPreExposure = D.PreExposure;
			Eval.InExposureScale = 1.0f;
			Eval.InFrameTimeDeltaInMsec = D.DeltaMs;
			Eval.InReset = (D.bReset || Ngx.bResetNext) ? 1 : 0;
			const NVSDK_NGX_Result Result = NGX_D3D12_EVALUATE_DLSS_EXT(List, Ngx.Feature, Ngx.Parameters, &Eval);
			if (NVSDK_NGX_FAILED(Result))
			{
				Fail(TEXT("evaluate"), Result);
			}
			Ngx.bResetNext = false;
		}
		// NGX sets its own pipeline and descriptor heaps on the command list.
		RHI->RHIFinishExternalComputeWork(RHICmdList, 0, List);
	}

	class FOsdsDlssHistory final : public UE::Renderer::Private::ITemporalUpscaler::IHistory
	{
	public:
		static const TCHAR* Name() { static const TCHAR* DebugName = TEXT("OsdsDLSS"); return DebugName; }
		virtual const TCHAR* GetDebugName() const override { return Name(); }
		// The history itself lives inside NGX; this only says the last frame was DLSS's.
		virtual uint64 GetGPUSizeBytes() const override { return 0; }
		virtual void AddRef() const override { References.Increment(); }
		virtual FReturnedRefCountValue Release() const override
		{
			const int32 Left = References.Decrement();
			if (Left == 0) delete this;
			return FReturnedRefCountValue{static_cast<uint32>(Left)};
		}
		virtual FReturnedRefCountValue GetRefCount() const override { return FReturnedRefCountValue{static_cast<uint32>(References.GetValue())}; }

	private:
		mutable FThreadSafeCounter References;
	};

	class FOsdsDlssUpscaler final : public UE::Renderer::Private::ITemporalUpscaler
	{
	public:
		explicit FOsdsDlssUpscaler(int32 InPreset) : Preset(InPreset) {}

		virtual const TCHAR* GetDebugName() const override { return FOsdsDlssHistory::Name(); }
		// DLSS Ultra Performance renders a third of the output's width (DLSS Programming Guide).
		virtual float GetMinUpsampleResolutionFraction() const override { return 0.333f; }
		virtual float GetMaxUpsampleResolutionFraction() const override { return 1.0f; }
		virtual ITemporalUpscaler* Fork_GameThread(const FSceneViewFamily&) const override { return new FOsdsDlssUpscaler(Preset); }

		virtual FOutputs AddPasses(FRDGBuilder& GraphBuilder, const FSceneView& View, const FInputs& Inputs) const override
		{
			check(View.bIsViewInfo);
			const FIntRect InputRect = Inputs.SceneColor.ViewRect;
			const FIntPoint OutputSize = Inputs.OutputViewRect.Size();

			const FRDGTextureRef Output = GraphBuilder.CreateTexture(
				FRDGTextureDesc::Create2D(OutputSize, PF_FloatRGBA, FClearValueBinding::Black, TexCreate_ShaderResource | TexCreate_UAV),
				TEXT("OsdsDlss.Output"));
			const FRDGTextureRef MotionVectors = GraphBuilder.CreateTexture(
				FRDGTextureDesc::Create2D(InputRect.Size(), PF_G16R16F, FClearValueBinding::Black, TexCreate_ShaderResource | TexCreate_UAV),
				TEXT("OsdsDlss.MotionVectors"));

			{
				FOsdsDlssMotionVectorsCS::FParameters* Parameters = GraphBuilder.AllocParameters<FOsdsDlssMotionVectorsCS::FParameters>();
				Parameters->View = View.ViewUniformBuffer;
				Parameters->SceneDepthTexture = Inputs.SceneDepth.Texture;
				Parameters->SceneVelocityTexture = Inputs.SceneVelocity.Texture;
				Parameters->OutMotionVectors = GraphBuilder.CreateUAV(MotionVectors);
				Parameters->ViewMin = FUintVector2(Inputs.SceneDepth.ViewRect.Min.X, Inputs.SceneDepth.ViewRect.Min.Y);
				Parameters->ViewSize = FUintVector2(InputRect.Width(), InputRect.Height());
				TShaderMapRef<FOsdsDlssMotionVectorsCS> Shader(GetGlobalShaderMap(View.GetFeatureLevel()));
				FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("OsdsDlss motion vectors"), Shader, Parameters,
					FComputeShaderUtils::GetGroupCount(InputRect.Size(), 8));
			}

			FOsdsDlssPassParameters* PassParameters = GraphBuilder.AllocParameters<FOsdsDlssPassParameters>();
			PassParameters->Color = Inputs.SceneColor.Texture;
			PassParameters->Depth = Inputs.SceneDepth.Texture;
			PassParameters->MotionVectors = MotionVectors;
			PassParameters->Output = Output;

			FDispatch Dispatch;
			Dispatch.InputMin = InputRect.Min;
			Dispatch.InputSize = InputRect.Size();
			Dispatch.DepthMin = Inputs.SceneDepth.ViewRect.Min;
			Dispatch.OutputSize = OutputSize;
			Dispatch.Jitter = Inputs.TemporalJitterPixels;
			Dispatch.PreExposure = Inputs.PreExposure;
			Dispatch.DeltaMs = View.Family->Time.GetDeltaRealTimeSeconds() * 1000.0f;
			Dispatch.Preset = Preset;
			Dispatch.bReset = View.bCameraCut || !Inputs.PrevHistory.IsValid();

			GraphBuilder.AddPass(
				RDG_EVENT_NAME("DLSS %dx%d -> %dx%d", InputRect.Width(), InputRect.Height(), OutputSize.X, OutputSize.Y),
				PassParameters,
				ERDGPassFlags::Compute | ERDGPassFlags::NeverCull,
				[PassParameters, Dispatch](FRHICommandListImmediate& RHICmdList)
				{
					PassParameters->Color->MarkResourceAsUsed();
					PassParameters->Depth->MarkResourceAsUsed();
					PassParameters->MotionVectors->MarkResourceAsUsed();
					PassParameters->Output->MarkResourceAsUsed();
					FDispatch D = Dispatch;
					D.Color = PassParameters->Color->GetRHI();
					D.Depth = PassParameters->Depth->GetRHI();
					D.MotionVectors = PassParameters->MotionVectors->GetRHI();
					D.Output = PassParameters->Output->GetRHI();
					RHICmdList.EnqueueLambda(TEXT("OsdsDlss"), [D](FRHICommandListBase& ExecutingCmdList)
					{
						Evaluate(static_cast<FRHICommandList&>(ExecutingCmdList), D);
					});
				});

			FOutputs Outputs;
			Outputs.FullRes = FScreenPassTexture(Output, Inputs.OutputViewRect);
			Outputs.NewHistory = new FOsdsDlssHistory();
			return Outputs;
		}

	private:
		int32 Preset = 0;
	};

	class FOsdsDlssViewExtension final : public FSceneViewExtensionBase
	{
	public:
		explicit FOsdsDlssViewExtension(const FAutoRegister& AutoRegister) : FSceneViewExtensionBase(AutoRegister) {}

		virtual void SetupViewFamily(FSceneViewFamily&) override {}
		virtual void SetupView(FSceneViewFamily&, FSceneView&) override {}

		virtual void BeginRenderViewFamily(FSceneViewFamily& ViewFamily) override
		{
			if (Ngx.bFailed || ViewFamily.GetTemporalUpscalerInterface() != nullptr ||
				!CVarOsdsUpscaler.GetValueOnGameThread().Equals(TEXT("dlss"), ESearchCase::IgnoreCase) ||
				!ViewFamily.EngineShowFlags.TemporalAA || !ViewFamily.EngineShowFlags.PostProcessing)
			{
				return;
			}
			// Only the player's view: mirrors and other captures keep their own anti-aliasing.
			if (ViewFamily.Views.Num() != 1 || ViewFamily.Views[0]->bIsSceneCapture ||
				ViewFamily.Views[0]->PrimaryScreenPercentageMethod != EPrimaryScreenPercentageMethod::TemporalUpscale)
			{
				return;
			}
			ViewFamily.SetTemporalUpscalerInterface(new FOsdsDlssUpscaler(OsdsUpscaler::ParseDlssPreset(CVarOsdsDlssPreset.GetValueOnGameThread())));
		}
	};
	TSharedPtr<FOsdsDlssViewExtension, ESPMode::ThreadSafe> ViewExtension;
}

bool OsdsDlss::Initialize(FString& OutWhyNot)
{
	if (!FApp::CanEverRender() || GDynamicRHI == nullptr)
	{
		OutWhyNot = TEXT("nothing is rendered");
		return false;
	}
	if (!IsRHID3D12())
	{
		OutWhyNot = TEXT("the renderer is not Direct3D 12");
		return false;
	}
	if (!IsRHIDeviceNVIDIA())
	{
		OutWhyNot = TEXT("the GPU is not NVIDIA");
		return false;
	}

	// The DLL: scripts/fetch-dlss.ps1's folder in a source checkout, next to the game in a package.
	const FString Fetched = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("ThirdParty/DLSS/bin"));
	const FString NextToExe = FPaths::GetPath(FPlatformProcess::ExecutablePath());
	if (!IFileManager::Get().FileExists(*(Fetched / TEXT("nvngx_dlss.dll"))) && !IFileManager::Get().FileExists(*(NextToExe / TEXT("nvngx_dlss.dll"))))
	{
		OutWhyNot = TEXT("nvngx_dlss.dll is not there (scripts/fetch-dlss.ps1)");
		return false;
	}
	const FString NgxDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("NGX"));
	IFileManager::Get().MakeDirectory(*NgxDir, true);
	FString FetchedNative = Fetched;
	FPaths::MakePlatformFilename(FetchedNative);
	const wchar_t* SearchPath = *FetchedNative;
	NVSDK_NGX_FeatureCommonInfo Info = {};
	Info.PathListInfo.Path = &SearchPath;
	Info.PathListInfo.Length = 1;

	Ngx.Device = GetID3D12DynamicRHI()->RHIGetDevice(0);
	NVSDK_NGX_Result Result = NVSDK_NGX_D3D12_Init_with_ProjectID(ProjectId, NVSDK_NGX_ENGINE_TYPE_UNREAL, TCHAR_TO_ANSI(ENGINE_VERSION_STRING), *NgxDir, Ngx.Device, &Info);
	if (NVSDK_NGX_FAILED(Result))
	{
		OutWhyNot = FString::Printf(TEXT("NGX did not start (0x%08x %s)"), static_cast<uint32>(Result), GetNGXResultAsString(Result));
		return false;
	}
	Result = NVSDK_NGX_D3D12_GetCapabilityParameters(&Ngx.Parameters);
	int Available = 0;
	if (NVSDK_NGX_SUCCEED(Result))
	{
		Ngx.Parameters->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &Available);
	}
	if (!Available)
	{
		int NeedsDriver = 0;
		if (Ngx.Parameters) Ngx.Parameters->Get(NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &NeedsDriver);
		OutWhyNot = NeedsDriver ? TEXT("DLSS needs a newer NVIDIA driver") : TEXT("DLSS is not available on this GPU");
		Shutdown();
		return false;
	}
	ViewExtension = FSceneViewExtensions::NewExtension<FOsdsDlssViewExtension>();
	return true;
}

bool OsdsDlss::HasFailed()
{
	return Ngx.bFailed;
}

void OsdsDlss::Shutdown()
{
	ViewExtension.Reset();
	if (!Ngx.Device) return;
	FlushRenderingCommands();
	ENQUEUE_RENDER_COMMAND(OsdsDlssShutdown)([](FRHICommandListImmediate& RHICmdList)
	{
		RHICmdList.SubmitAndBlockUntilGPUIdle();
		Ngx.ReleaseFeature();
		if (Ngx.Parameters) NVSDK_NGX_D3D12_DestroyParameters(Ngx.Parameters);
		Ngx.Parameters = nullptr;
		NVSDK_NGX_D3D12_Shutdown1(Ngx.Device);
		Ngx.Device = nullptr;
	});
	FlushRenderingCommands();
}

#else // OSDS_WITH_DLSS

bool OsdsDlss::Initialize(FString& OutWhyNot)
{
	OutWhyNot = TEXT("built without the DLSS SDK (scripts/fetch-dlss.ps1)");
	return false;
}

void OsdsDlss::Shutdown() {}

bool OsdsDlss::HasFailed()
{
	return false;
}

#endif
