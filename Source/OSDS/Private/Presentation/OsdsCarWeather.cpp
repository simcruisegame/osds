// Copyright OSDS contributors. All Rights Reserved.

#include "Presentation/OsdsCarWeather.h"

#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"

static TAutoConsoleVariable<int32> CVarRichPaint(
	TEXT("osds.Cars.RichPaint"), 1,
	TEXT("1: metallic paint keeps its depth from afar, rain stands on the paint and dries, dust gathers as you drive and washes off. 0: as in 4.3."));

bool FOsdsCarWeather::IsOn()
{
	return CVarRichPaint.GetValueOnGameThread() != 0;
}

void FOsdsCarWeather::Step(double DeltaS, double RainMmPerH, double SpeedMps, double RoadWetness)
{
	// All times and distances here are estimates.
	DeltaS = FMath::Max(DeltaS, 0.0);
	const double Speed = FMath::Abs(SpeedMps);
	if (RainMmPerH > 0.0)
	{
		// Covered in half a minute of moderate rain; most of the dust gone after some ten minutes of it.
		Wet += (1.0 - Wet) * (1.0 - FMath::Exp(-DeltaS * RainMmPerH / 60.0));
		Dust = CleanDust + (Dust - CleanDust) * FMath::Exp(-DeltaS * RainMmPerH / 1200.0);
		return;
	}
	// Dry after 10 minutes standing, about 2 at 110 km/h.
	Wet = FMath::Max(Wet - DeltaS * (1.0 / 600.0 + Speed / 30.0 / 150.0), 0.0);
	// As dusty again as it came after some 50 km, twice that after 130 km. A wet road throws no dust.
	Dust = FMath::Min(Dust + Speed * DeltaS / 80000.0 * (1.0 - FMath::Clamp(RoadWetness * 2.0, 0.0, 1.0)), MostDust);
}

FOsdsCarWeather FOsdsCarWeather::Of(double RoadWetness)
{
	FOsdsCarWeather Out;
	Out.Wet = FMath::Clamp(RoadWetness * 1.4 - 0.05, 0.0, 1.0);
	Out.Dust = FMath::Lerp(1.0, 0.55, FMath::Clamp(RoadWetness, 0.0, 1.0));
	return Out;
}

FLinearColor FOsdsCarWeather::Parameter() const
{
	if (!IsOn()) return FLinearColor(0.f, 1.f, 0.f, 0.f);
	auto Steps = [](double Value) { return static_cast<float>(FMath::RoundToDouble(Value * 32.0) / 32.0); };
	return FLinearColor(Steps(Wet), Steps(Dust), 0.f, 1.f);
}

void FOsdsCarWeather::Set(UMaterialInstanceDynamic* Material, const FLinearColor& Parameter)
{
	if (Material) Material->SetVectorParameterValue(TEXT("Weather"), Parameter);
}
