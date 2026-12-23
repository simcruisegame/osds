// Copyright OSDS contributors. All Rights Reserved.

#include "Environment/OsdsWeather.h"

#include "Dom/JsonObject.h"
#include "HAL/IConsoleManager.h"
#include "Internationalization/Regex.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

static TAutoConsoleVariable<int32> CVarWetLikeSeen(
	TEXT("osds.Physics.WetLikeSeen"), 1,
	TEXT("1: tyre grip falls as fast as the road visibly darkens in rain. 0: grip falls in a straight line with the road water."));

namespace
{
	bool MatchesPrecipitation(const FString& Wx, const TCHAR* Pattern)
	{
		const FRegexPattern Regex(Pattern);
		FRegexMatcher Matcher(Regex, Wx);
		return Matcher.FindNext();
	}
}

bool FOsdsWeather::IsRainWx(const FString& Wx)
{
	return MatchesPrecipitation(Wx, TEXT("(^|[\\s+-])(FZ)?(SH|TS)?(RA|DZ)"));
}

bool FOsdsWeather::IsSnowWx(const FString& Wx)
{
	return MatchesPrecipitation(Wx, TEXT("(^|[\\s+-])(SH|TS)?(SN|SG|PL|GR|GS)"));
}

bool FOsdsWeather::IsThunderWx(const FString& Wx) { return Wx.Contains(TEXT("TS"), ESearchCase::CaseSensitive); }

void FOsdsWeather::SetWind(FOsdsWeatherConditions& Weather, float SpeedMs)
{
	Weather.WindSpeedMs = FMath::Max(SpeedMs, 0.0f);
	Weather.WindGustMs = 0.0f;
	Weather.bWindSet = true;
}

float FOsdsWeather::WaterWindMs(const FOsdsWeatherConditions& Weather)
{
	return FMath::Clamp(Weather.bObserved || Weather.bWindSet || Weather.WindSpeedMs > 0.0f ? Weather.WindSpeedMs : 3.0f, 0.0f, 25.0f);
}

double FOsdsWeather::RainRateMmPerH(const FOsdsWeatherConditions& Weather)
{
	if (!Weather.bRaining) return 0.0;
	return Weather.RainMmPerH > 0.0f ? Weather.RainMmPerH : 4.0;
}

float FOsdsWeather::RainRateOfWx(const FString& Wx)
{
	if (!IsRainWx(Wx)) return 0.0f;
	const bool bLight = MatchesPrecipitation(Wx, TEXT("-(FZ)?(SH|TS)?(RA|DZ)")), bHeavy = MatchesPrecipitation(Wx, TEXT("\\+(FZ)?(SH|TS)?(RA|DZ)"));
	if (!MatchesPrecipitation(Wx, TEXT("RA"))) return bLight ? 0.25f : bHeavy ? 1.0f : 0.5f;
	return bLight ? 1.5f : bHeavy ? 10.0f : 4.0f;
}

float FOsdsWeather::RainRateOfWmo(int32 WmoCode)
{
	switch (WmoCode)
	{
	case 51: return 0.25f;
	case 53: case 56: return 0.5f;
	case 55: case 57: return 1.0f;
	case 61: case 66: case 80: return 1.5f;
	case 63: case 81: return 4.0f;
	case 65: case 67: case 82: case 95: case 96: case 97: case 98: case 99: return 10.0f;
	default: return 0.0f;
	}
}

bool FOsdsWeather::ParseConditionsJson(const FString& Json, FOsdsWeatherConditions& Out, FString& OutError)
{
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		OutError = TEXT("conditions are not a JSON object");
		return false;
	}

	if (Root->Values.IsEmpty())
	{
		// No station within reach: keep the default sky.
		return true;
	}

	double Cloud = 0.0;
	if (!Root->TryGetNumberField(TEXT("cloud"), Cloud) || Cloud < 0.0 || Cloud > 1.0)
	{
		OutError = TEXT("conditions need a cloud fraction between 0 and 1");
		return false;
	}
	Out.CloudCover = static_cast<float>(Cloud);

	double Visibility = 0.0;
	if (Root->TryGetNumberField(TEXT("visibility_m"), Visibility) && Visibility > 0.0)
	{
		// METAR tops out at 10 SM ("10SM" means at least that); a reported cap is not a measured haze.
		Out.VisibilityM = Visibility >= 16000.0 ? FMath::Max(static_cast<float>(Visibility), 40000.0f) : static_cast<float>(Visibility);
	}

	bool bClear = false;
	Root->TryGetBoolField(TEXT("clear_sky"), bClear);
	Out.bClearSky = bClear;

	bool bWet = false;
	Root->TryGetBoolField(TEXT("wet"), bWet);
	FString Wx;
	if (Root->TryGetStringField(TEXT("wx"), Wx) && !Wx.IsEmpty())
	{
		Out.bRaining = IsRainWx(Wx);
		Out.RainMmPerH = RainRateOfWx(Wx);
		Out.bSnowing = IsSnowWx(Wx);
		Out.bThunder = IsThunderWx(Wx);
	}
	else
	{
		// Without the raw string the helper's flag cannot tell rain from snow; treat it as rain.
		Out.bRaining = bWet;
		Out.bSnowing = false;
	}

	Root->TryGetStringField(TEXT("station"), Out.Station);
	Root->TryGetStringField(TEXT("description"), Out.Description);
	double Km = 0.0;
	if (Root->TryGetNumberField(TEXT("km"), Km))
	{
		Out.StationKm = static_cast<float>(Km);
	}
	Out.bObserved = true;
	return true;
}

float FOsdsWeather::StepRoadWetness(float Wetness, bool bRaining, float DeltaSeconds)
{
	const float Target = bRaining ? 1.0f : 0.0f;
	const float TimeConstant = bRaining ? 180.0f : 900.0f;
	const float Alpha = 1.0f - FMath::Exp(-FMath::Max(DeltaSeconds, 0.0f) / TimeConstant);
	return FMath::Clamp(FMath::Lerp(Wetness, Target, Alpha), 0.0f, 1.0f);
}

FOsdsWeatherConditions FOsdsWeather::WithRainSky(const FOsdsWeatherConditions& Conditions)
{
	FOsdsWeatherConditions Out = Conditions;
	if (!Out.bRaining) return Out;
	Out.CloudCover = 1.0f;
	Out.bClearSky = false;
	if (!Out.bObserved) Out.VisibilityM = FMath::Min(Out.VisibilityM, 10000.0f);
	return Out;
}

float FOsdsWeather::WetGripShare(float Wetness, bool bLikeSeen)
{
	return FMath::Clamp(bLikeSeen ? Wetness * 2.0f : Wetness, 0.0f, 1.0f);
}

float FOsdsWeather::WetGripShare(float Wetness)
{
	return WetGripShare(Wetness, CVarWetLikeSeen.GetValueOnAnyThread() != 0);
}

float FOsdsWeather::CloudMaterialCoverage(float CloudCover)
{
	// Epic's simple cloud material (m_SimpleVolumetricCloud) treats Cloud_GlobalCoverage as an
	// offset on its weather texture: -0.5 is a clear sky, 0.3 a solid deck (0.2 still let the sun through). The knots were
	// read off a sweep of lab captures (docs/unreal-architecture.md): CLR, FEW, SCT, BKN, OVC.
	static const FVector2f Knots[] = {{0.0f, -0.5f}, {0.19f, -0.25f}, {0.44f, -0.12f}, {0.78f, 0.0f}, {1.0f, 0.35f}};
	const float Cover = FMath::Clamp(CloudCover, 0.0f, 1.0f);
	for (int32 Index = 1; Index < UE_ARRAY_COUNT(Knots); ++Index)
	{
		if (Cover <= Knots[Index].X)
		{
			const float Alpha = (Cover - Knots[Index - 1].X) / (Knots[Index].X - Knots[Index - 1].X);
			return FMath::Lerp(Knots[Index - 1].Y, Knots[Index].Y, Alpha);
		}
	}
	return Knots[UE_ARRAY_COUNT(Knots) - 1].Y;
}
