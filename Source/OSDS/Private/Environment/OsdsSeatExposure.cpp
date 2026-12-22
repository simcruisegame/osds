// Copyright OSDS contributors. All Rights Reserved.

#include "Environment/OsdsSeatExposure.h"

#include "Camera/PlayerCameraManager.h"
#include "Components/PostProcessComponent.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsSolarPosition.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "SceneView.h"
#include "UnrealClient.h"

namespace
{
	TAutoConsoleVariable<float> CVarSeatCloseStops(
		TEXT("osds.Look.SeatCloseStops"), 0.0f,
		TEXT("The driver's seat by day: how far over the grey card the camera may close down against a bright view, in stops, 0 (default, as before) to 2. Candidates of #286: 0.7 and 1.0. Read at the next sky update."));

	TAutoConsoleVariable<int32> CVarSeatBiasZero(
		TEXT("osds.Look.SeatBiasZero"), 0,
		TEXT("1: no exposure compensation from the driver's seat by day (osds.Look.SeatStops has no effect). 0 (default): as before. The second candidate of #286. Read at the next sky update."));
}

float OsdsSeatExposure::TopStops(float CloseStops, bool bDriverView, float Day, float SeatStops)
{
	return FMath::Lerp(CloseStops, FMath::Max(CloseStops, FMath::Clamp(SeatStops, 0.0f, 2.0f)), bDriverView ? Day : 0.0f);
}

float OsdsSeatExposure::Bias(float Compensation, float DaylightCompensation, bool bDriverView, float Day, float SeatStops, bool bSeatZero)
{
	const float Outside = Compensation + DaylightCompensation * Day;
	if (!bDriverView) return Outside;
	return bSeatZero ? Outside * (1.0f - Day) : Outside + FMath::Clamp(SeatStops, -1.0f, 1.5f) * Day;
}

float OsdsSeatExposure::SeatCloseStops() { return CVarSeatCloseStops.GetValueOnGameThread(); }
bool OsdsSeatExposure::IsSeatBiasZero() { return CVarSeatBiasZero.GetValueOnGameThread() != 0; }

double OsdsSeatExposure::AngleBetweenDeg(double A, double B)
{
	return FMath::Abs(FRotator::NormalizeAxis(A - B));
}

FDateTime OsdsSeatExposure::SunTime(double LatDeg, double LonDeg, const FDateTime& Day, double HeadingDeg, bool bAhead)
{
	const double Want = bAhead ? HeadingDeg : HeadingDeg + 180.0;
	FDateTime Best = Day;
	double BestOff = TNumericLimits<double>::Max();
	for (int32 Minute = 0; Minute < 24 * 60; Minute += 5)
	{
		const FDateTime T = Day.GetDate() + FTimespan::FromMinutes(Minute);
		const FOsdsSkyPosition Sun = FOsdsSolarPosition::Sun(LatDeg, LonDeg, T);
		if (Sun.ApparentElevationDeg < 10.0 || Sun.ApparentElevationDeg > 55.0) continue;
		const double Off = AngleBetweenDeg(Sun.AzimuthDeg, Want);
		if (Off < BestOff) { BestOff = Off; Best = T; }
	}
	return Best;
}

bool OsdsSeatExposure::FReading::IsSettled() const
{
	return FMath::Abs(FMath::Clamp(MeteredEv, BandLowEv, BandHighEv) - FinalEv) < 0.1;
}

bool OsdsSeatExposure::FromRenderer(double ExposureScale, double AverageLuminance, FReading& InOut)
{
	if (ExposureScale <= 0.0 || AverageLuminance <= 0.0) return false;
	// PostProcessEyeAdaptation.usf: scale = 2^bias / 2^EV, and the band holds average / 0.18, with the engine's lens
	// attenuation of 0.78 (1 cd/m2 is 1 at EV100 0), which the project leaves alone.
	InOut.MeteredEv = FMath::Log2(AverageLuminance / 0.18);
	InOut.FinalEv = InOut.BiasStops - FMath::Log2(ExposureScale);
	return true;
}

bool OsdsSeatExposure::Read(APlayerController* Player, const AOsdsEnvironment& Environment, FReading& Out)
{
	ULocalPlayer* Local = Player ? Player->GetLocalPlayer() : nullptr;
	UGameViewportClient* Client = Local ? Local->ViewportClient.Get() : nullptr;
	if (!Client || !Client->Viewport || !Player->PlayerCameraManager || !Environment.Camera) return false;
	const FPostProcessSettings& S = Environment.Camera->Settings;
	Out.BandLowEv = S.AutoExposureMinBrightness;
	Out.BandHighEv = S.AutoExposureMaxBrightness;
	Out.BiasStops = S.AutoExposureBias;
	double SunAzimuth = 0.0;
	FOsdsSolarPosition::FromWorldDirection(Environment.GetSunDirection(), SunAzimuth, Out.SunElevationDeg);
	// Compass heading from yaw: the world's X runs east and Y south.
	Out.SunOffViewDeg = AngleBetweenDeg(SunAzimuth, Player->PlayerCameraManager->GetCameraRotation().Yaw + 90.0);

	// The view's lasting state holds the exposure; a view made here only reads it (nothing is drawn).
	FSceneViewFamilyContext Family(FSceneViewFamily::ConstructionValues(Client->Viewport, Player->GetWorld()->Scene, Client->EngineShowFlags).SetRealtimeUpdate(true));
	FVector At;
	FRotator Look;
	const FSceneView* View = Local->CalcSceneView(&Family, At, Look, Client->Viewport);
	return View && FromRenderer(View->GetLastEyeAdaptationExposure(), View->GetLastAverageSceneLuminance(), Out);
}

FString OsdsSeatExposure::Line(const FReading& R)
{
	return FString::Printf(TEXT("metered %.2f final %.2f band %.2f..%.2f bias %.2f | sun el %.1f off view %.1f %s | %s"),
		R.MeteredEv, R.FinalEv, R.BandLowEv, R.BandHighEv, R.BiasStops, R.SunElevationDeg, R.SunOffViewDeg,
		R.SunOffViewDeg <= 40.0 ? TEXT("ahead") : R.SunOffViewDeg >= 140.0 ? TEXT("behind") : TEXT("side"),
		R.IsSettled() ? TEXT("settled") : TEXT("still moving"));
}
