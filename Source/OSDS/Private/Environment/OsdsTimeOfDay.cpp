// Copyright OSDS contributors. All Rights Reserved.

#include "Environment/OsdsTimeOfDay.h"

#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsSolarPosition.h"
#include "Gameplay/OsdsPreferences.h"
#include "Gameplay/OsdsRoute.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

#include <atomic>

static TAutoConsoleVariable<int32> CVarMyClock(
	TEXT("osds.Time.MyClock"), 1,
	TEXT("1: a drive follows Settings > Time of day (at first the clock of this PC) and today's season. 0: every drive starts at 10:00 local sun time, in summer unless you chose a season, as in 4.3. It counts from the next place you go to."));

namespace
{
	const TCHAR* TimePreferenceKey = TEXT("time_of_day");
	std::atomic<int32> ChosenTime{ -1 };

	FTimespan Seconds(int32 S) { return FTimespan::FromSeconds(static_cast<double>(S)); }

	FDateTime NthSunday(int32 Year, int32 Month, int32 N)
	{
		FDateTime Day(Year, Month, 1);
		while (Day.GetDayOfWeek() != EDayOfWeek::Sunday) Day += FTimespan::FromDays(1.0);
		return Day + FTimespan::FromDays(7.0 * (N - 1));
	}
}

namespace OsdsTimeOfDay
{
	int32 Get()
	{
		int32 T = ChosenTime.load();
		if (T < 0)
		{
			T = OsdsPreferences::GetInt(TimePreferenceKey, MyClock, 0, Count - 1);
			ChosenTime.store(T);
		}
		return T;
	}

	void Set(int32 Choice)
	{
		const int32 T = FMath::Clamp(Choice, 0, Count - 1);
		ChosenTime.store(T);
		OsdsPreferences::SetInt(TimePreferenceKey, T);
	}

	FString Name(int32 Choice)
	{
		static const TCHAR* Names[FirstHour] = { TEXT("My clock"), TEXT("Place's time now"), TEXT("Morning"), TEXT("Noon"), TEXT("Sunset"), TEXT("Night") };
		const int32 T = FMath::Clamp(Choice, 0, Count - 1);
		if (T < FirstHour) return Names[T];
		const int32 Hour = T - FirstHour, H12 = Hour % 12 == 0 ? 12 : Hour % 12;
		return FString::Printf(TEXT("%d %s"), H12, Hour < 12 ? TEXT("AM") : TEXT("PM"));
	}

	int32 Parse(const FString& Text)
	{
		static const TCHAR* Words[FirstHour] = { TEXT("mine"), TEXT("place"), TEXT("morning"), TEXT("noon"), TEXT("sunset"), TEXT("night") };
		for (int32 i = 0; i < FirstHour; ++i)
		{
			if (Text.Equals(Words[i], ESearchCase::IgnoreCase)) return i;
		}
		if (Text.IsEmpty() || Text.Len() > 2) return INDEX_NONE;
		for (const TCHAR C : Text)
		{
			if (!FChar::IsDigit(C)) return INDEX_NONE;
		}
		const int32 Hour = FCString::Atoi(*Text);
		return Hour < 24 ? FirstHour + Hour : INDEX_NONE;
	}

	bool IsMyClockOn()
	{
		return CVarMyClock.GetValueOnAnyThread() != 0;
	}

	bool IsFixedCommandLine(const TCHAR* CommandLine)
	{
		// What a player may add to a shortcut (docs/reference/controls.md, docs/unreal-building.md). Everything else that
		// starts with -Osds belongs to a script, a film or a check.
		static const TCHAR* PlayerOptions[] = {
			TEXT("OsdsWorld"), TEXT("OsdsCar"), TEXT("OsdsGraphics"), TEXT("OsdsStart"), TEXT("OsdsStartRoad"), TEXT("OsdsTrack"),
			TEXT("OsdsRandomStart"), TEXT("OsdsStartScreen"), TEXT("OsdsView"), TEXT("OsdsHelpers"), TEXT("OsdsPhysicsView"),
			TEXT("OsdsUpscaler"), TEXT("OsdsReflex"), TEXT("OsdsNeural"), TEXT("OsdsNoNeural"), TEXT("OsdsNoLive"), TEXT("OsdsLive"),
			TEXT("OsdsNoUpdateCheck"), TEXT("OsdsLatestVersion"), TEXT("OsdsRace"), TEXT("OsdsRaceCars"), TEXT("OsdsSportJet"), TEXT("OsdsTime"),
		};
		static const TCHAR* CheckOptions[] = { TEXT("unattended"), TEXT("nullrhi"), TEXT("ExecCmds") };
		const TCHAR* Cursor = CommandLine;
		FString Token;
		while (FParse::Token(Cursor, Token, false))
		{
			// The whole option may stand in quotes ("-OsdsFilm=C:\a b"); Token takes those away.
			if (!Token.RemoveFromStart(TEXT("-"))) continue;
			int32 Equals = INDEX_NONE;
			const FString Option = Token.FindChar(TEXT('='), Equals) ? Token.Left(Equals) : Token;
			auto Is = [&Option](const TCHAR* Known) { return Option.Equals(Known, ESearchCase::IgnoreCase); };
			for (const TCHAR* Check : CheckOptions)
			{
				if (Is(Check)) return true;
			}
			if (!Option.StartsWith(TEXT("Osds"), ESearchCase::IgnoreCase)) continue;
			bool bPlayer = false;
			for (const TCHAR* Known : PlayerOptions) bPlayer |= Is(Known);
			if (!bPlayer) return true;
		}
		return false;
	}

	bool IsFixedStart()
	{
		if (GIsEditor || GIsAutomationTesting) return true;
		static const bool bFixed = IsFixedCommandLine(FCommandLine::Get())
			|| !FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_QA_PREFS_DIR")).IsEmpty();
		return bFixed;
	}

	int32 LaunchChoice(const TCHAR* CommandLine)
	{
		FString Word;
		return FParse::Value(CommandLine, TEXT("OsdsTime="), Word) ? Parse(Word) : static_cast<int32>(INDEX_NONE);
	}

	bool IsLockedByLaunch(const TCHAR* CommandLine, bool bFixedStart)
	{
		FString Iso;
		FDateTime Utc;
		return bFixedStart || FParse::Param(CommandLine, TEXT("OsdsRealTime")) || LaunchChoice(CommandLine) != INDEX_NONE
			|| (FParse::Value(CommandLine, TEXT("OsdsUtc="), Iso, false) && FDateTime::ParseIso8601(*Iso, Utc));
	}

	FString RowText(const AOsdsEnvironment* Sky)
	{
		if (!Sky) return Name(Get());
		return Sky->GetTimeChoice() == INDEX_NONE ? FString(TEXT("Fixed")) : Name(Sky->GetTimeChoice());
	}

	FString MenuStep(int32 Dir, AOsdsEnvironment* Sky, bool bLocked)
	{
		Set((Get() + (Dir < 0 ? Count - 1 : 1)) % Count);
		const FString Choice = Name(Get());
		if (bLocked) return FString::Printf(TEXT("Time of day: %s, from the next start (a launch option set the time of this one)"), *Choice);
		if (!IsMyClockOn()) return FString::Printf(TEXT("Time of day: %s, saved. osds.Time.MyClock is 0: drives start at 10 AM sun time"), *Choice);
		if (!Sky) return FString::Printf(TEXT("Time of day: %s"), *Choice);
		Sky->StartFromSettings();
		return FString::Printf(TEXT("Time of day: %s. It is %s there."), *Choice, *OsdsRouteText::Clock(Sky->GetLocalTime()));
	}

	FString NightHint(int32 Choice, double SunElevationDeg)
	{
		// The height at which the headlights come on by themselves (AOsdsVehicle::AreLampsWanted).
		if (SunElevationDeg >= -1.0 || (Choice != MyClock && Choice != PlaceNow)) return FString();
		return FString::Printf(TEXT("It is night %s. For daylight: Menu, Settings, Time of day"), Choice == MyClock ? TEXT("on your clock") : TEXT("there now"));
	}

	FZone ZoneAt(double Lat, double Lon)
	{
		auto Hours = [](int32 H, bool bDst) { return FZone{ H * 3600, bDst }; };
		if (Lat > 18.5 && Lat < 22.5 && Lon < -154.0 && Lon > -161.0) return Hours(-10, false);       // Hawaii
		if (Lat > 17.5 && Lat < 18.7 && Lon < -64.0 && Lon > -68.0) return Hours(-4, false);          // Puerto Rico, Virgin Islands
		if (!(Lat > 18.0 && Lat < 72.0 && Lon < -66.0 && Lon > -180.0)) return Hours(FMath::RoundToInt32(Lon / 15.0), false);
		if (Lat > 31.3 && Lat < 37.0 && Lon > -114.8 && Lon < -109.05) return Hours(-7, false);       // Arizona keeps standard time
		// Checked against the state of the 1,135 tracks in data/tracks: one on the California line is an hour off.
		if (Lat < 32.9 && Lon < -85.08 && Lon > -101.0) return Hours(-6, true);                      // Alabama's edge, west Florida
		if (Lon > -85.5) return Hours(-5, true);
		const bool bIndiana = Lat > 37.8 && Lat < 41.76 && Lon > -87.5 && !(Lat > 40.9 && Lon < -86.9) && !(Lat < 38.6 && Lon < -86.8);
		const bool bMichigan = (Lat >= 41.76 && Lat < 45.9 && Lon > -86.8) || (Lat > 46.4 && Lon > -89.9);
		const bool bLouisville = Lat > 37.4 && Lat <= 37.8 && Lon > -86.2;
		if (bIndiana || bMichigan || bLouisville) return Hours(-5, true);
		if (Lon > -101.0) return Hours(-6, true);
		const bool bWestTexas = (Lat < 36.5 && Lon > -103.04) || (Lat < 32.0 && Lon > -104.9);
		const bool bNorthDakota = Lat > 47.6 && Lon > -104.05;
		if (bWestTexas || bNorthDakota) return Hours(-6, true);
		const bool bNevada = Lat > 37.0 && Lat < 42.0 && Lon < -114.05;
		const bool bSouthIdaho = Lat > 42.0 && Lat < 45.5 && Lon > -117.03;
		if ((Lon > -114.5 && !bNevada) || bSouthIdaho) return Hours(-7, true);
		return Hours(Lon > -130.0 ? -8 : -9, true);
	}

	bool IsDaylightTime(const FDateTime& Utc, const FZone& Zone)
	{
		if (!Zone.bDaylightSaving) return false;
		const FDateTime Standard = Utc + Seconds(Zone.StandardSeconds);
		const int32 Year = Standard.GetYear();
		return Standard >= NthSunday(Year, 3, 2) + FTimespan::FromHours(2.0) && Standard < NthSunday(Year, 11, 1) + FTimespan::FromHours(1.0);
	}

	int32 OffsetSeconds(const FDateTime& Utc, const FZone& Zone)
	{
		return Zone.StandardSeconds + (IsDaylightTime(Utc, Zone) ? 3600 : 0);
	}

	FDateTime ToLocal(const FDateTime& Utc, const FZone& Zone)
	{
		return Utc + Seconds(OffsetSeconds(Utc, Zone));
	}

	FDateTime ToUtc(const FDateTime& Local, const FZone& Zone)
	{
		const FDateTime AsDaylight = Local - Seconds(Zone.StandardSeconds + 3600);
		return IsDaylightTime(AsDaylight, Zone) ? AsDaylight : Local - Seconds(Zone.StandardSeconds);
	}

	FDateTime InSeason(const FDateTime& Local, int32 Month)
	{
		return Month < 1 || Month > 12 || Month == Local.GetMonth() ? Local : FDateTime(Local.GetYear(), Month, 15) + Local.GetTimeOfDay();
	}

	FDateTime MyClockNow(int32 Month)
	{
		return InSeason(FDateTime::Now(), Month);
	}

	FDateTime StartUtc(int32 Choice, double Lat, double Lon, const FZone& Zone, const FDateTime& Date)
	{
		const FDateTime Day = Date.GetDate();
		// Mean sun time at the place.
		auto SunTime = [&Day, Lon](double Hour) { return Day + FTimespan::FromHours(Hour - Lon / 15.0); };
		auto Height = [Lat, Lon](const FDateTime& Utc) { return FOsdsSolarPosition::Sun(Lat, Lon, Utc).ApparentElevationDeg; };
		switch (Choice)
		{
		case Morning: return SunTime(10.0);
		case Noon: return ToUtc(Day + FTimespan::FromHours(12.0), Zone);
		case Sunset:
		{
			constexpr double WantDeg = 3.0;
			FDateTime Best = SunTime(12.0);
			double BestOff = FMath::Abs(Height(Best) - WantDeg);
			for (int32 Minute = 2; Minute <= 12 * 60; Minute += 2)
			{
				const FDateTime At = SunTime(12.0 + Minute / 60.0);
				const double Off = FMath::Abs(Height(At) - WantDeg);
				if (Off < BestOff) { Best = At; BestOff = Off; }
			}
			return Best;
		}
		case Night:
		{
			const FDateTime Evening = SunTime(22.0);
			return Height(Evening) < -8.0 ? Evening : SunTime(24.0);
		}
		default: return ToUtc(Day + FTimespan::FromHours(static_cast<double>(FMath::Clamp(Choice - FirstHour, 0, 23))), Zone);
		}
	}
}
