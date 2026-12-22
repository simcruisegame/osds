// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsReview.h"

#include <limits>

#include "Async/Async.h"
#include "Camera/PlayerCameraManager.h"
#include "Gameplay/OsdsPlayerCameraManager.h"
#include "DynamicResolutionState.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Environment/OsdsGraphics.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Application/IInputProcessor.h"
#include "GameFramework/GameUserSettings.h"
#include "GenericPlatform/GenericApplication.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "UnrealClient.h"
#include "Engine/World.h"
#include "Gameplay/OsdsPlayerController.h"
#include "HAL/FileManager.h"
#include "ImageUtils.h"
#include "Knowledge/OsdsPlaceGraphSubsystem.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Presentation/OsdsCarPresentationComponent.h"
#include "Presentation/OsdsPresentationProfile.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsReview, Log, All);
namespace
{
	/**
	 * A watched test run: the viewer's mouse, keyboard and pad do not reach the game (the robot's
	 * input goes to the player controller directly, not through Slate). Esc passes. Each blocked
	 * event is logged with the time ("REVIEW USERINPUT"), mouse moves and sticks at most once a second.
	 */
	class FOsdsReviewInputGuard : public IInputProcessor
	{
	public:
		virtual void Tick(const float DeltaTime, FSlateApplication& SlateApp, TSharedRef<ICursor> Cursor) override {}
		virtual bool HandleKeyDownEvent(FSlateApplication& SlateApp, const FKeyEvent& InKeyEvent) override
		{
			Note(*InKeyEvent.GetKey().ToString(), true);
			return InKeyEvent.GetKey() != EKeys::Escape;
		}
		virtual bool HandleKeyUpEvent(FSlateApplication& SlateApp, const FKeyEvent& InKeyEvent) override { return InKeyEvent.GetKey() != EKeys::Escape; }
		virtual bool HandleAnalogInputEvent(FSlateApplication& SlateApp, const FAnalogInputEvent& InAnalogInputEvent) override
		{
			if (FMath::Abs(InAnalogInputEvent.GetAnalogValue()) > 0.25f) Note(*InAnalogInputEvent.GetKey().ToString(), false);
			return true;
		}
		virtual bool HandleMouseMoveEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent) override
		{
			if (!MouseEvent.GetCursorDelta().IsNearlyZero()) Note(TEXT("mouse-move"), false);
			return true;
		}
		virtual bool HandleMouseButtonDownEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent) override { Note(*MouseEvent.GetEffectingButton().ToString(), true); return true; }
		virtual bool HandleMouseButtonUpEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent) override { return true; }
		virtual bool HandleMouseButtonDoubleClickEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent) override { return true; }
		virtual bool HandleMouseWheelOrGestureEvent(FSlateApplication& SlateApp, const FPointerEvent& InWheelEvent, const FPointerEvent* InGestureEvent) override { Note(TEXT("mouse-wheel"), false); return true; }
		virtual const TCHAR* GetDebugName() const override { return TEXT("OsdsReviewInputGuard"); }

	private:
		void Note(const TCHAR* What, bool bEveryTime)
		{
			const double Now = FPlatformTime::Seconds();
			if (!bEveryTime && Now - LastNoteS < 1.0) return;
			LastNoteS = Now;
			UE_LOG(LogOsdsReview, Display, TEXT("REVIEW USERINPUT t=%.1f %s (blocked%s)"), Now - GStartTime, What, FCString::Strcmp(What, TEXT("Escape")) == 0 ? TEXT(", passed") : TEXT(""));
		}
		double LastNoteS = 0.0;
	};
}

void FOsdsReviewRecorder::StartGuard()
{
	if (!FSlateApplication::IsInitialized() || Guard.IsValid()) return;
	Guard = MakeShared<FOsdsReviewInputGuard>();
	FSlateApplication::Get().RegisterInputPreProcessor(Guard, 0);
	FocusHandle = FSlateApplication::Get().OnApplicationActivationStateChanged().AddLambda([](const bool bActive)
	{
		UE_LOG(LogOsdsReview, Display, TEXT("REVIEW FOCUS t=%.1f %s"), FPlatformTime::Seconds() - GStartTime, bActive ? TEXT("gained") : TEXT("lost"));
	});
	// A visible run in a borderless window at the screen's own size: a focus change cannot minimise it or change the mode.
	if (FParse::Param(FCommandLine::Get(), TEXT("OsdsBorderless")) && GEngine && GEngine->GameUserSettings)
	{
		FDisplayMetrics Metrics;
		FSlateApplication::Get().GetCachedDisplayMetrics(Metrics);
		UGameUserSettings* Settings = GEngine->GameUserSettings;
		// -OsdsWindowRes=WxH (scripts: preflight.ps1 -Resolution): a chosen size smaller than the screen, in a window of that
		// size, so the GPU draws the pixels the preset was tuned for (issue #69). Absent or not smaller: the screen's own size.
		FIntPoint Chosen(0, 0);
		FString ChosenText;
		if (FParse::Value(FCommandLine::Get(), TEXT("OsdsWindowRes="), ChosenText))
		{
			FString W, H;
			if (ChosenText.Split(TEXT("x"), &W, &H)) Chosen = FIntPoint(FCString::Atoi(*W), FCString::Atoi(*H));
		}
		const bool bChosenSmaller = Chosen.X > 0 && Chosen.Y > 0 && Metrics.PrimaryDisplayWidth > 0
			&& (Chosen.X < Metrics.PrimaryDisplayWidth || Chosen.Y < Metrics.PrimaryDisplayHeight);
		if (bChosenSmaller)
		{
			Settings->SetFullscreenMode(EWindowMode::Windowed);
			Settings->SetScreenResolution(Chosen);
			Settings->ApplyResolutionSettings(false);
			UE_LOG(LogOsdsReview, Display, TEXT("REVIEW DISPLAY windowed %dx%d (screen %dx%d)"), Chosen.X, Chosen.Y, Metrics.PrimaryDisplayWidth, Metrics.PrimaryDisplayHeight);
		}
		else
		{
			Settings->SetFullscreenMode(EWindowMode::WindowedFullscreen);
			if (Metrics.PrimaryDisplayWidth > 0) Settings->SetScreenResolution(FIntPoint(Metrics.PrimaryDisplayWidth, Metrics.PrimaryDisplayHeight));
			Settings->ApplyResolutionSettings(false);
			UE_LOG(LogOsdsReview, Display, TEXT("REVIEW DISPLAY borderless %dx%d"), Metrics.PrimaryDisplayWidth, Metrics.PrimaryDisplayHeight);
		}
	}
	// The game keeps its pace when it is not the foreground window.
	if (IConsoleVariable* Idle = IConsoleManager::Get().FindConsoleVariable(TEXT("t.IdleWhenNotForeground"))) Idle->Set(0, ECVF_SetByConsole);
	UE_LOG(LogOsdsReview, Display, TEXT("Review: the viewer's input is blocked and logged (Esc passes); focus changes are logged"));
}

void FOsdsReviewRecorder::StopGuard()
{
	if (!FSlateApplication::IsInitialized()) return;
	if (Guard.IsValid()) FSlateApplication::Get().UnregisterInputPreProcessor(Guard);
	Guard.Reset();
	if (FocusHandle.IsValid()) FSlateApplication::Get().OnApplicationActivationStateChanged().Remove(FocusHandle);
	FocusHandle.Reset();
}


namespace
{
	constexpr float TimedShotEveryS = 5.f;
	constexpr int32 MaxEventShots = 40;

	double Median(TArray<double> Values)
	{
		if (Values.IsEmpty()) return 0.0;
		Values.Sort();
		return Values[Values.Num() / 2];
	}

	double Percentile(TArray<double> Values, double Q)
	{
		if (Values.IsEmpty()) return 0.0;
		Values.Sort();
		return Values[FMath::Clamp(FMath::CeilToInt32(Q * Values.Num()) - 1, 0, Values.Num() - 1)];
	}

	FString Num(double V)
	{
		return FMath::IsFinite(V) ? FString::Printf(TEXT("%.3f"), V) : FString(TEXT("null"));
	}

	FString Box(const FVector2D& Min, const FVector2D& Max)
	{
		return FString::Printf(TEXT("[%.0f, %.0f, %.0f, %.0f]"), Min.X, Min.Y, Max.X, Max.Y);
	}

	/** The speedometer's unit and displayed value (NaN without a speedometer). */
	double DisplayedSpeed(const UOsdsCarPresentationComponent* Model, FString& OutUnit)
	{
		OutUnit.Reset();
		if (!Model) return std::numeric_limits<double>::quiet_NaN();
		const double Digital = Model->GetScreenSpeed(OutUnit);
		if (FMath::IsFinite(Digital)) return Digital;
		const double Mph = Model->GetDialValue(TEXT("speed_mph"));
		if (FMath::IsFinite(Mph)) { OutUnit = TEXT("mph"); return Mph; }
		const double Kmh = Model->GetDialValue(TEXT("speed_kmh"));
		if (FMath::IsFinite(Kmh)) { OutUnit = TEXT("km/h"); return Kmh; }
		return std::numeric_limits<double>::quiet_NaN();
	}
}

namespace OsdsReviewRules
{
	bool HasSpeedometer(const FOsdsCarPresentationProfile& Profile)
	{
		return Profile.Screen.IsSet() || Profile.Dials.ContainsByPredicate([](const FOsdsDialSpec& Dial)
			{ return Dial.Quantity == TEXT("speed_mph") || Dial.Quantity == TEXT("speed_kmh"); });
	}

	bool HasTachometer(const FOsdsCarPresentationProfile& Profile)
	{
		return (Profile.Screen.IsSet() && !Profile.Screen->bSpeedOnly)
			|| Profile.Dials.ContainsByPredicate([](const FOsdsDialSpec& Dial) { return Dial.Quantity == TEXT("rpm"); });
	}

	double SteeringRatio(const TArray<FVector2D>& RimDegWheelDeg, double MinWheelDeg)
	{
		TArray<double> Ratios;
		for (const FVector2D& S : RimDegWheelDeg)
		{
			if (FMath::Abs(S.Y) > MinWheelDeg) Ratios.Add(FMath::Abs(S.X) / FMath::Abs(S.Y));
		}
		return Median(MoveTemp(Ratios));
	}

	double LockToLockTurns(double FullLockRoadWheelDeg, double Ratio)
	{
		return 2.0 * FMath::Abs(FullLockRoadWheelDeg) * Ratio / 360.0;
	}

	bool GaugeIsWrong(double Needle, double True)
	{
		return FMath::Abs(Needle - True) > FMath::Max(MaxGaugeErrorFloor, MaxGaugeErrorShare * FMath::Abs(True));
	}

	bool RpmIsSteady(double Rpm, double LastRpm, double DeltaSeconds)
	{
		return DeltaSeconds > 0.0 && FMath::Abs(Rpm - LastRpm) < MaxSteadyRpmRate * DeltaSeconds;
	}

	bool RpmGaugeIsWrong(double NeedleRpm, double TrueRpm)
	{
		return FMath::Abs(NeedleRpm - TrueRpm) > FMath::Max(150.0, 0.05 * TrueRpm);
	}
}

void FOsdsReviewRecorder::Begin(const FString& InOutputDir)
{
	bOn = true;
	OutputDir = InOutputDir;
	IFileManager::Get().MakeDirectory(*FPaths::Combine(OutputDir, TEXT("review")), true);
	NextTimedS = 0.f;
	// The real preset picture: dynamic resolution off, so the 3D picture stays at the preset's screen
	// percentage (Apply sets it) for visual inspection. Console priority, so the
	// preset (game-setting priority) cannot turn it back on. -OsdsPlayerRes keeps the player's.
	if (!FParse::Param(FCommandLine::Get(), TEXT("OsdsPlayerRes")))
	{
		if (IConsoleVariable* DynRes = IConsoleManager::Get().FindConsoleVariable(TEXT("r.DynamicRes.OperationMode"))) DynRes->Set(0, ECVF_SetByConsole);
	}
	StartGuard();
	UE_LOG(LogOsdsReview, Display, TEXT("Review: full-size frames, sidecars and close-up boxes -> %s/review"), *OutputDir);
}

void FOsdsReviewRecorder::BeginTiming(const FString& InOutputDir)
{
	bTimingOnly = true;
	OutputDir = InOutputDir;
	StartGuard();
}

void FOsdsReviewRecorder::Event(const FString& Name, float DriveSeconds)
{
	if (!bOn) return;
	Events.Add(FString::Printf(TEXT("%.1f s %s"), DriveSeconds, *Name));
	if (DriveSeconds - LastEventS < 1.f || Shots.Num() + ShotJobs.Num() >= MaxEventShots + 20 || !PendingName.IsEmpty()) return;
	LastEventS = DriveSeconds;
	// Names go into file names: letters, digits and dashes only.
	FString Safe;
	for (const TCHAR C : Name.ToLower()) Safe.AppendChar(FChar::IsAlnum(C) && C < 128 ? C : TEXT('-'));
	PendingName = Safe.Left(40);
}

void FOsdsReviewRecorder::Tick(AOsdsPlayerController& Player, float DriveSeconds, float DeltaSeconds, float Stick)
{
	if (bTimingOnly)
	{
		SampleResolution();
		return;
	}
	if (!bOn) return;
	CollectShots(false);
	SampleResolution();
	// The frame pacing each second: a focus change or other load shows here.
	++PaceFrames;
	PaceMaxMs = FMath::Max(PaceMaxMs, DeltaSeconds * 1000.f);
	if (DriveSeconds >= NextPaceS)
	{
		UE_LOG(LogOsdsReview, Display, TEXT("REVIEW PACE t=%.0f frames=%d max_ms=%.1f"), DriveSeconds, PaceFrames, PaceMaxMs);
		PaceFrames = 0;
		PaceMaxMs = 0.f;
		NextPaceS = DriveSeconds + 1.f;
	}
	StickNow = Stick;
	if (DriveSeconds >= NextTimedS && PendingName.IsEmpty())
	{
		PendingName = DriveSeconds < 0.5f ? TEXT("start") : TEXT("timed");
		NextTimedS = DriveSeconds + TimedShotEveryS;
	}

	// A place card the co-driver shows.
	PlaceClock += DeltaSeconds;
	if (PlaceClock > 0.5f)
	{
		PlaceClock = 0.f;
		if (const UOsdsPlaceGraphSubsystem* Graph = UOsdsPlaceGraphSubsystem::Get(Player.GetWorld()))
		{
			FOsdsPlaceCard Card;
			if (Graph->GetPlaceCard(Card) && Card.Title != LastPlaceCard)
			{
				LastPlaceCard = Card.Title;
				Event(TEXT("place-card ") + Card.Title, DriveSeconds);
			}
		}
	}

	const AOsdsVehicle* Car = Cast<AOsdsVehicle>(Player.GetPawn());
	const UOsdsCarPresentationComponent* Model = Car ? Car->GetCarModel() : nullptr;
	if (!Model || DeltaSeconds <= 0.f) return;
	if (CarId.IsEmpty())
	{
		CarId = Car->GetRealCar().Id;
		FullLockDeg = FMath::RadiansToDegrees(Car->GetVehicleSetup().ParkingRackAngleRad);
		ProfileRatio = Model->GetSteeringRatio();
		if (const FOsdsCarPresentationProfile* Profile = Model->GetProfile())
		{
			bHasSpeedometer = OsdsReviewRules::HasSpeedometer(*Profile);
			bHasTachometer = OsdsReviewRules::HasTachometer(*Profile);
		}
	}

	// Steering: what the driver sees the rim do against what the road wheels do.
	const double RimDeg = FMath::RadiansToDegrees(Model->GetSteeringWheelAngleRad());
	const double WheelDeg = FMath::RadiansToDegrees(0.5 * (Model->GetDrawnSteerRad(0) + Model->GetDrawnSteerRad(1)));
	RimWheel.Add(FVector2D(RimDeg, WheelDeg));
	if (bHasRim) MaxRimRateDps = FMath::Max(MaxRimRateDps, FMath::Abs(RimDeg - LastRimDeg) / DeltaSeconds);
	LastRimDeg = RimDeg;
	bHasRim = true;
	MaxRimDeg = FMath::Max(MaxRimDeg, FMath::Abs(RimDeg));
	MaxWheelDeg = FMath::Max(MaxWheelDeg, FMath::Abs(WheelDeg));

	// Gauges, when the speed is steady (a needle lags a fast change on purpose).
	const FOsdsDriveTelemetry& T = Player.GetTelemetry();
	const double SpeedMps = FMath::Abs(T.BodyVelocityMps.X);
	const double Accel = FMath::Abs(SpeedMps - LastSpeedMps) / DeltaSeconds;
	LastSpeedMps = SpeedMps;
	const bool bRpmSteady = OsdsReviewRules::RpmIsSteady(T.EngineSpeedRpm, LastRpm, DeltaSeconds);
	LastRpm = T.EngineSpeedRpm;
	FString Unit;
	const double NeedleV = DisplayedSpeed(Model, Unit);
	const double NeedleRpm = Model->GetDialValue(TEXT("rpm"));
	if (SpeedMps > 2.0 && Accel < 0.5)
	{
		++GaugeSamples;
		if (FMath::IsFinite(NeedleV))
		{
			SpeedUnit = Unit;
			const double TrueV = Unit == TEXT("mph") ? SpeedMps * 2.2369362921 : SpeedMps * 3.6;
			SpeedErrors.Add(FMath::Abs(NeedleV - TrueV));
			SpeedWrongSamples += OsdsReviewRules::GaugeIsWrong(NeedleV, TrueV) ? 1 : 0;
		}
		if (FMath::IsFinite(NeedleRpm) && bRpmSteady)
		{
			++RpmGaugeSamples;
			RpmErrors.Add(FMath::Abs(NeedleRpm - T.EngineSpeedRpm));
			RpmWrongSamples += OsdsReviewRules::RpmGaugeIsWrong(NeedleRpm, T.EngineSpeedRpm) ? 1 : 0;
		}
		// Wheelspin at a steady road speed is why the engine speed jumps about: say it beside the tachometer's numbers.
		bool bSpinning = false;
		for (const FOsdsDriveWheelTelemetry& Wheel : T.Wheels)
		{
			if (!Wheel.bDriven || !Wheel.bContact) continue;
			MaxDrivenSlipRatio = FMath::Max(MaxDrivenSlipRatio, Wheel.SlipRatio);
			bSpinning |= Wheel.SlipRatio > Wheel.PeakSlipRatio;
		}
		WheelspinSamples += bSpinning ? 1 : 0;
	}
}

FOsdsReviewRecorder::FShot FOsdsReviewRecorder::PrepareShot(AOsdsPlayerController& Player, float DriveSeconds)
{
	if (!bOn || PendingName.IsEmpty() || ShotJobs.Num() >= MaxPendingShots) return {};
	const AOsdsVehicle* Car = Cast<AOsdsVehicle>(Player.GetPawn());
	const UOsdsCarPresentationComponent* Model = Car ? Car->GetCarModel() : nullptr;
	const FOsdsDriveTelemetry& T = Player.GetTelemetry();
	int32 W = 0, H = 0;
	Player.GetViewportSize(W, H);
	const double SpeedMps = FMath::Abs(T.BodyVelocityMps.X);
	FString Unit;
	const double NeedleV = DisplayedSpeed(Model, Unit);
	const double TrueV = Unit == TEXT("km/h") ? SpeedMps * 3.6 : SpeedMps * 2.2369362921;
	const double NeedleRpm = Model ? Model->GetDialValue(TEXT("rpm")) : std::numeric_limits<double>::quiet_NaN();
	const double RimDeg = Model ? FMath::RadiansToDegrees(Model->GetSteeringWheelAngleRad()) : 0.0;
	const double WheelDeg = Model ? FMath::RadiansToDegrees(0.5 * (Model->GetDrawnSteerRad(0) + Model->GetDrawnSteerRad(1))) : 0.0;

	// Close-up boxes: the steering wheel and the cluster behind it from the wheel's place on screen;
	// the mirrors and the windscreen as fixed parts of the driver's-seat view.
	FString WheelBox = TEXT("null"), ClusterBox = TEXT("null");
	// From outside (the player's views of issue #285) there is no wheel, dial or mirror to crop.
	const AOsdsPlayerCameraManager* Camera = Cast<AOsdsPlayerCameraManager>(Player.PlayerCameraManager);
	const bool bSeat = !Camera || Camera->GetShownView() == EOsdsView::Driver;
	if (bSeat && Model && Model->HasSteeringWheel() && Player.PlayerCameraManager)
	{
		const FVector Centre = Model->GetComponentTransform().TransformPosition(Model->GetSteeringWheelRestTransform().GetLocation());
		const FRotator View = Player.PlayerCameraManager->GetCameraRotation();
		const double RadiusCm = 19.0;
		FVector2D C, R, U;
		if (Player.ProjectWorldLocationToScreen(Centre, C) && Player.ProjectWorldLocationToScreen(Centre + FRotationMatrix(View).GetUnitAxis(EAxis::Y) * RadiusCm, R)
			&& Player.ProjectWorldLocationToScreen(Centre + FRotationMatrix(View).GetUnitAxis(EAxis::Z) * RadiusCm, U))
		{
			const double Rx = FMath::Max(FMath::Abs(R.X - C.X), 20.0) * 1.15;
			const double Ry = FMath::Max(FMath::Abs(U.Y - C.Y), 20.0) * 1.15;
			auto Clamp = [W, H](FVector2D P) { return FVector2D(FMath::Clamp(P.X, 0.0, double(W)), FMath::Clamp(P.Y, 0.0, double(H))); };
			WheelBox = Box(Clamp(C - FVector2D(Rx, Ry)), Clamp(C + FVector2D(Rx, Ry)));
			// The cluster sits behind the wheel's upper half, seen through the rim.
			ClusterBox = Box(Clamp(C - FVector2D(Rx * 1.1, Ry * 1.4)), Clamp(C + FVector2D(Rx * 1.1, Ry * 0.1)));
		}
	}
	const FString Mirrors = !bSeat ? FString(TEXT("\"mirror_inside\": null, \"mirror_left\": null, \"mirror_right\": null, \"windscreen\": null")) : FString::Printf(TEXT("\"mirror_inside\": %s, \"mirror_left\": %s, \"mirror_right\": %s, \"windscreen\": %s"),
		*Box(FVector2D(0.50 * W, 0.28 * H), FVector2D(0.98 * W, 0.58 * H)), *Box(FVector2D(0.0, 0.55 * H), FVector2D(0.22 * W, 0.95 * H)),
		*Box(FVector2D(0.78 * W, 0.55 * H), FVector2D(1.0 * W, 0.95 * H)), *Box(FVector2D(0.12 * W, 0.20 * H), FVector2D(0.95 * W, 0.70 * H)));

	FShot Shot;
	Shot.Name = FString::Printf(TEXT("%03d-%05.1fs-%s"), ShotIndex++, DriveSeconds, *PendingName);
	Shot.Sidecar = FString::Printf(TEXT("{\n  \"name\": \"%s\", \"t\": %.2f, \"event\": \"%s\", \"width\": %d, \"height\": %d,\n")
		TEXT("  \"speed_unit\": \"%s\", \"speed_true\": %s, \"speed_needle\": %s, \"rpm_true\": %.0f, \"rpm_needle\": %s, \"gear\": %d,\n")
		TEXT("  \"stick\": %s, \"rack_deg\": %s, \"road_wheel_deg\": %s, \"rim_deg\": %s,\n")
		TEXT("  \"lat\": %.6f, \"lon\": %.6f, \"heading_deg\": %.1f, \"path_m\": %.1f,\n")
		TEXT("  \"boxes\": {\"wheel\": %s, \"cluster\": %s, %s}\n}\n"),
		*Shot.Name, DriveSeconds, *PendingName, W, H, Unit.IsEmpty() ? TEXT("none") : *Unit, *Num(TrueV), *Num(NeedleV), T.EngineSpeedRpm, *Num(NeedleRpm), T.Gear,
		*Num(StickNow), *Num(FMath::RadiansToDegrees(Player.GetLastCommand().RackAngleRad)), *Num(WheelDeg), *Num(RimDeg),
		PosLat, PosLon, PosHeadingDeg, PosPathM,
		*WheelBox, *ClusterBox, *Mirrors);
	PendingName.Reset();
	return Shot;
}

void FOsdsReviewRecorder::OnFrame(FShot Shot, int32 Width, int32 Height, const TArray<FColor>& Pixels)
{
	if (Shot.Name.IsEmpty()) return;
	const FString Base = FPaths::Combine(OutputDir, TEXT("review"), Shot.Name);
	ShotJobs.Add(Async(EAsyncExecution::ThreadPool,
		[Copy = TArray<FColor>(Pixels), Width, Height, Base, Shot = MoveTemp(Shot)]() mutable
		{
			TArray64<uint8> Png;
			FImageUtils::PNGCompressImageArray(Width, Height, TArrayView64<const FColor>(Copy.GetData(), Copy.Num()), Png);
			if (!Png.IsEmpty() && FFileHelper::SaveArrayToFile(Png, *(Base + TEXT(".png")))
				&& FFileHelper::SaveStringToFile(Shot.Sidecar, *(Base + TEXT(".json")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
			{
				return MoveTemp(Shot.Name);
			}
			return FString();
		}).Share());
}

void FOsdsReviewRecorder::CollectShots(bool bWait)
{
	// Publish completed pairs in capture order. The final receipt waits after the timed drive.
	int32 Completed = 0;
	for (const TSharedFuture<FString>& Job : ShotJobs)
	{
		if (!bWait && !Job.IsReady()) break;
		FString Name = Job.Get();
		if (!Name.IsEmpty()) Shots.Add(MoveTemp(Name));
		++Completed;
	}
	ShotJobs.RemoveAt(0, Completed, EAllowShrinking::No);
}

void FOsdsReviewRecorder::EndCapture()
{
	StopGuard();
	CollectShots(true);
	bOn = false;
	bTimingOnly = false;
}

void FOsdsReviewRecorder::Finish(const FString& Verdict, const FString& Reasons)
{
	if (bTimingOnly)
	{
		FFileHelper::SaveStringToFile(SettingsJson(true, true), *FPaths::Combine(OutputDir, TEXT("settings.json")),
			FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
		EndCapture();
		return;
	}
	if (!bOn) return;
	EndCapture();
	using namespace OsdsReviewRules;
	const double Ratio = SteeringRatio(RimWheel);
	const double Turns = LockToLockTurns(FullLockDeg, Ratio);
	const double ProfileTurns = LockToLockTurns(FullLockDeg, ProfileRatio);
	FString EventList, ShotList;
	for (const FString& E : Events) EventList += FString::Printf(TEXT("%s\"%s\""), EventList.IsEmpty() ? TEXT("") : TEXT(", "), *E.ReplaceCharWithEscapedChar());
	for (const FString& S : Shots) ShotList += FString::Printf(TEXT("%s\"%s\""), ShotList.IsEmpty() ? TEXT("") : TEXT(", "), *S);
	const FString Json = FString::Printf(TEXT("{\n  \"car\": \"%s\", \"preflight\": \"%s\", \"preflight_reasons\": \"%s\",\n")
		TEXT("  \"steering\": {\"rim_deg_per_road_wheel_deg\": %.2f, \"car_data_ratio\": %.2f, \"full_lock_road_wheel_deg\": %.1f, \"lock_to_lock_turns\": %.2f, \"car_data_lock_to_lock_turns\": %.2f, \"max_rim_deg\": %.1f, \"max_road_wheel_deg\": %.1f, \"max_rim_speed_dps\": %.0f, \"samples\": %d},\n")
		TEXT("  \"gauges\": {\"has_speed_dial\": %s, \"has_rpm_dial\": %s, \"samples\": %d, \"speed_samples\": %d, \"speed_unit\": \"%s\", \"speed_median_error\": %.2f, \"speed_p95_error\": %.2f, \"speed_wrong_samples\": %d, \"rpm_median_error\": %.0f, \"rpm_p95_error\": %.0f, \"rpm_wrong_samples\": %d, \"rpm_samples\": %d, \"wheelspin_samples\": %d, \"max_driven_slip_ratio\": %.2f},\n")
		TEXT("  \"settings\": %s,\n  \"events\": [%s],\n  \"shots\": [%s]\n}\n"),
		*CarId, *Verdict, *Reasons.ReplaceCharWithEscapedChar(),
		Ratio, ProfileRatio, FullLockDeg, Turns, ProfileTurns, MaxRimDeg, MaxWheelDeg, MaxRimRateDps, RimWheel.Num(),
		bHasSpeedometer ? TEXT("true") : TEXT("false"), bHasTachometer ? TEXT("true") : TEXT("false"), GaugeSamples, SpeedErrors.Num(), SpeedUnit.IsEmpty() ? TEXT("none") : *SpeedUnit, Median(SpeedErrors), Percentile(SpeedErrors, 0.95), SpeedWrongSamples,
		Median(RpmErrors), Percentile(RpmErrors, 0.95), RpmWrongSamples, RpmGaugeSamples, WheelspinSamples, MaxDrivenSlipRatio, *SettingsJson(true), *EventList, *ShotList);
	FFileHelper::SaveStringToFile(Json, *FPaths::Combine(OutputDir, TEXT("review.json")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	UE_LOG(LogOsdsReview, Display, TEXT("REVIEW STEERING car=%s rim_per_wheel=%.2f (car data %.2f) lock_to_lock=%.2f turns (car data %.2f) max_rim_speed=%.0f deg/s"),
		*CarId, Ratio, ProfileRatio, Turns, ProfileTurns, MaxRimRateDps);
	UE_LOG(LogOsdsReview, Display, TEXT("REVIEW GAUGES car=%s speed (%s) median_error=%.2f p95=%.2f wrong=%d of %d; rpm median_error=%.0f p95=%.0f wrong=%d of %d steady; wheelspin in %d of %d, slip ratio at most %.2f"),
		*CarId, *SpeedUnit, Median(SpeedErrors), Percentile(SpeedErrors, 0.95), SpeedWrongSamples, GaugeSamples, Median(RpmErrors), Percentile(RpmErrors, 0.95), RpmWrongSamples,
		RpmGaugeSamples, WheelspinSamples, GaugeSamples, MaxDrivenSlipRatio);
}

void FOsdsReviewRecorder::SampleResolution()
{
	if (!GEngine) return;
	FDynamicResolutionStateInfos Infos;
	GEngine->GetDynamicResolutionCurrentStateInfos(Infos);
	float Fraction = Infos.Status == EDynamicResolutionStatus::Enabled ? Infos.ResolutionFractionApproximations[GDynamicPrimaryResolutionFraction] : -1.f;
	if (Fraction <= 0.f)
	{
		const IConsoleVariable* Pct = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ScreenPercentage"));
		Fraction = Pct ? Pct->GetFloat() / 100.f : 1.f;
	}
	ResFractionMin = ResFractionSamples ? FMath::Min(ResFractionMin, Fraction) : Fraction;
	ResFractionMax = ResFractionSamples ? FMath::Max(ResFractionMax, Fraction) : Fraction;
	ResFractionSum += Fraction;
	++ResFractionSamples;
}

FString FOsdsReviewRecorder::SettingsJson(bool bLog, bool bGameplay)
{
	IConsoleManager& Cvars = IConsoleManager::Get();
	auto Float = [&Cvars](const TCHAR* Name) { const IConsoleVariable* V = Cvars.FindConsoleVariable(Name); return V ? V->GetFloat() : -1.f; };
	const EOsdsGraphicsPreset Preset = FOsdsGraphics::Current();
	const FOsdsPresetSpec Spec = FOsdsGraphics::Spec(Preset);
	const FOsdsPresetSpec Top = FOsdsGraphics::Spec(EOsdsGraphicsPreset::Ultra);
	static const TCHAR* Groups[] = { TEXT("ViewDistance"), TEXT("AntiAliasing"), TEXT("Shadow"), TEXT("GlobalIllumination"), TEXT("Reflection"),
		TEXT("PostProcess"), TEXT("Texture"), TEXT("Effects"), TEXT("Foliage"), TEXT("Shading"), TEXT("Landscape") };
	FString SgJson, SgLog;
	bool bGroupsTop = true;
	for (const TCHAR* G : Groups)
	{
		const int32 Level = FMath::RoundToInt(Float(*FString::Printf(TEXT("sg.%sQuality"), G)));
		// Ultra lights the world at High's level (GiLevel), so that group is checked against it.
		const int32 Want = FCString::Strcmp(G, TEXT("GlobalIllumination")) == 0 ? Top.GiLevel() : Top.ScalabilityLevel;
		bGroupsTop &= bGameplay ? Level == Want : Level >= Want;
		SgJson += FString::Printf(TEXT("%s\"%s\": %d"), SgJson.IsEmpty() ? TEXT("") : TEXT(", "), G, Level);
		SgLog += FString::Printf(TEXT("%s%s:%d"), SgLog.IsEmpty() ? TEXT("") : TEXT(","), G, Level);
	}
	FIntPoint Size(0, 0);
	if (GEngine && GEngine->GameViewport && GEngine->GameViewport->Viewport) Size = GEngine->GameViewport->Viewport->GetSizeXY();
	// The screen's own resolution: from the script (an off-screen game has no display), else the primary display.
	FIntPoint Native(0, 0);
	FString NativeText;
	if (FParse::Value(FCommandLine::Get(), TEXT("OsdsNativeRes="), NativeText))
	{
		FString W, H;
		if (NativeText.Split(TEXT("x"), &W, &H)) Native = FIntPoint(FCString::Atoi(*W), FCString::Atoi(*H));
	}
	if (Native.X <= 0)
	{
		if (FSlateApplication::IsInitialized())
		{
			FDisplayMetrics Metrics;
			FSlateApplication::Get().GetCachedDisplayMetrics(Metrics);
			Native = FIntPoint(Metrics.PrimaryDisplayWidth, Metrics.PrimaryDisplayHeight);
		}
	}
	const float ScreenPct = Float(TEXT("r.ScreenPercentage"));
	const bool bDynRes = Float(TEXT("r.DynamicRes.OperationMode")) > 0.f;
	const float DynMin = Float(TEXT("r.DynamicRes.MinScreenPercentage"));
	const float DynMax = Float(TEXT("r.DynamicRes.MaxScreenPercentage"));
	const float MeanPct = ResFractionSamples ? float(100.0 * ResFractionSum / ResFractionSamples) : ScreenPct;
	const float MinPct = ResFractionSamples ? ResFractionMin * 100.f : ScreenPct;
	const float MaxPct = ResFractionSamples ? ResFractionMax * 100.f : ScreenPct;
	const bool bLiveMirrors = Float(TEXT("osds.Mirrors")) > 0.f;
	const int32 MirrorInterval = FMath::RoundToInt(Float(TEXT("osds.Mirrors.Interval")));
	const TCHAR* Mode = bGameplay ? TEXT("gameplay") : TEXT("visual");
	const bool bTopPreset = Preset == EOsdsGraphicsPreset::Ultra;
	const bool bNative = Native.X > 0 && Size.X >= Native.X && Size.Y >= Native.Y;
	// The percentage the engine really drew at (sampled each frame), not only the setting.
	const bool bPct = ScreenPct >= Top.ScreenPercentage - 0.01f && MeanPct >= Top.ScreenPercentage - 0.5f;
	const bool bShippedResolution = bDynRes && ResFractionSamples > 0
		&& FMath::IsNearlyEqual(ScreenPct, Top.ScreenPercentage, 0.01f)
		&& FMath::IsNearlyEqual(DynMin, FOsdsGraphics::DynamicResolutionFloor(Top.ScreenPercentage), 0.01f)
		&& FMath::IsNearlyEqual(DynMax, Top.ScreenPercentage, 0.01f)
		&& MinPct >= DynMin - 0.5f && MaxPct <= DynMax + 0.5f;
	const bool bValid = bTopPreset && bGroupsTop && bNative && (bGameplay ? bShippedResolution : bPct);
	FString Why;
	if (!bTopPreset) Why += TEXT("preset-below-ultra,");
	if (!bGroupsTop) Why += bGameplay ? TEXT("scalability-differs-from-ultra,") : TEXT("sg-below-top,");
	if (!bNative) Why += TEXT("below-native-resolution,");
	if (bGameplay && !bShippedResolution) Why += TEXT("resolution-differs-from-shipped-ultra,");
	if (!bGameplay && !bPct) Why += FString::Printf(TEXT("screen-percentage-below-preset-%.0f-actual,"), MeanPct);
	Why.RemoveFromEnd(TEXT(","));
	if (bLog)
	{
		UE_LOG(LogOsdsReview, Display, TEXT("REVIEW SETTINGS preset=%s resolution=%dx%d native=%dx%d screen_pct=%.0f preset_pct=%.0f dynres=%s min=%.0f max=%.0f mean_actual_pct=%.1f actual_min=%.1f actual_max=%.1f sg=%s needs=ultra,%dx%d,%.0f mode=%s mirrors=%s interval=%d valid=%s why=%s"),
			*FOsdsGraphics::Name(Preset), Size.X, Size.Y, Native.X, Native.Y, ScreenPct, Spec.ScreenPercentage, bDynRes ? TEXT("on") : TEXT("off"), DynMin, DynMax,
			MeanPct, MinPct, MaxPct, *SgLog, Native.X, Native.Y, Top.ScreenPercentage, Mode, bLiveMirrors ? TEXT("on") : TEXT("off"),
			MirrorInterval, bValid ? TEXT("yes") : TEXT("no"), Why.IsEmpty() ? TEXT("-") : *Why);
	}
	return FString::Printf(TEXT("{\"preset\": \"%s\", \"resolution\": \"%dx%d\", \"native\": \"%dx%d\", \"screen_percentage\": %.1f, \"preset_screen_percentage\": %.1f, \"dynamic_resolution\": %s, \"dynamic_min_percentage\": %.1f, \"dynamic_max_percentage\": %.1f, \"mean_actual_percentage\": %.1f, \"min_actual_percentage\": %.1f, \"max_actual_percentage\": %.1f, \"sg\": {%s}, \"mode\": \"%s\", \"live_mirrors\": %s, \"mirror_interval\": %d, \"valid_for_sign_off\": %s, \"why\": \"%s\"}"),
		*FOsdsGraphics::Name(Preset), Size.X, Size.Y, Native.X, Native.Y, ScreenPct, Spec.ScreenPercentage, bDynRes ? TEXT("true") : TEXT("false"), DynMin, DynMax, MeanPct,
		MinPct, MaxPct, *SgJson, Mode, bLiveMirrors ? TEXT("true") : TEXT("false"), MirrorInterval, bValid ? TEXT("true") : TEXT("false"), *Why);
}
