// Copyright OSDS contributors. All Rights Reserved.

#include "Atlas/OsdsHostPause.h"

#include "Dom/JsonObject.h"
#include "HAL/PlatformTime.h"
#include "Interfaces/IHttpResponse.h"
#include "Misc/DateTime.h"
#include "Misc/ScopeLock.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsHostPause, Log, All);

namespace OsdsHostPause
{
	// The map helper's own numbers (atlas-cache.mjs): 15 s doubling, a minute without a Retry-After, 6 h at most.
	constexpr double FirstWait = 15.0, FirstWaitUntold = 60.0, LongestOwnWait = 3600.0, LongestRetryAfter = 6.0 * 3600.0;

	struct FHostState
	{
		int32 Refusals = 0;
		double Until = 0.0;
	};
	static FCriticalSection StateLock;
	static TMap<FString, FHostState> States;
	static double SkippedSeconds = 0.0; // tests
	static double PauseClock() { return FPlatformTime::Seconds() + SkippedSeconds; }

	static bool IsThisComputer(const FString& Host) { return Host.IsEmpty() || Host == TEXT("localhost") || Host.StartsWith(TEXT("127.")); }

	FString HostOf(const FString& Url)
	{
		int32 Start = Url.Find(TEXT("://"));
		Start = Start == INDEX_NONE ? 0 : Start + 3;
		int32 End = Start;
		while (End < Url.Len() && Url[End] != TEXT('/') && Url[End] != TEXT('?') && Url[End] != TEXT('#') && Url[End] != TEXT(':')) ++End;
		return Url.Mid(Start, End - Start).ToLower();
	}

	double RetryAfterSeconds(const FString& Header, const FDateTime& NowUtc)
	{
		const FString Text = Header.TrimStartAndEnd();
		if (Text.IsEmpty()) return -1.0;
		bool bDigits = true;
		for (const TCHAR C : Text) bDigits &= C >= TEXT('0') && C <= TEXT('9');
		if (bDigits) return Text.Len() > 9 ? LongestRetryAfter : static_cast<double>(FCString::Atoi64(*Text));
		FDateTime When;
		return FDateTime::ParseHttpDate(Text, When) ? FMath::Max(0.0, (When - NowUtc).GetTotalSeconds()) : -1.0;
	}

	double WaitSeconds(int32 Refusals, double RetryAfter, double Chance)
	{
		const double Doubled = FMath::Pow(2.0, static_cast<double>(FMath::Clamp(Refusals - 1, 0, 12)));
		const double Own = FMath::Min(LongestOwnWait, (RetryAfter >= 0.0 ? FirstWait : FirstWaitUntold) * Doubled);
		// The chance only ever makes it longer: never back before the host said.
		return FMath::Max(Own, FMath::Min(RetryAfter, LongestRetryAfter)) * (1.0 + 0.25 * FMath::Clamp(Chance, 0.0, 1.0));
	}

	int32 RefusalCode(int32 Code, const TArray<uint8>& Body)
	{
		if (Code == 429 || Code == 503) return Code;
		if (Code != 200 || Body.IsEmpty() || Body.Num() > 4096 || Body[0] != '{') return 0;
		const FUTF8ToTCHAR Text(reinterpret_cast<const ANSICHAR*>(Body.GetData()), Body.Num());
		TSharedPtr<FJsonObject> Root;
		const TSharedPtr<FJsonObject>* Error = nullptr;
		int32 Inner = 0;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(FString::ConstructFromPtrSize(Text.Get(), Text.Length())), Root) || !Root.IsValid()
			|| !Root->TryGetObjectField(TEXT("error"), Error) || !(*Error)->TryGetNumberField(TEXT("code"), Inner)) return 0;
		return Inner == 429 || Inner == 503 ? Inner : 0;
	}

	double SecondsLeft(const FString& Url)
	{
		const FString Host = HostOf(Url);
		FScopeLock Guard(&StateLock);
		const FHostState* State = States.Find(Host);
		return State ? FMath::Max(0.0, State->Until - PauseClock()) : 0.0;
	}

	bool IsPaused(const FString& Url) { return SecondsLeft(Url) > 0.0; }

	bool Heard(const FString& Url, int32 Code, const FString& RetryAfter, const TArray<uint8>& Body, const FString& Date)
	{
		const FString Host = HostOf(Url);
		const int32 Refused = RefusalCode(Code, Body);
		if (IsThisComputer(Host)) return Refused != 0;
		double Wait = 0.0;
		// Both dates from the host's clock: this PC's may be hours wrong.
		FDateTime HostNow;
		if (!FDateTime::ParseHttpDate(Date.TrimStartAndEnd(), HostNow)) HostNow = FDateTime::UtcNow();
		{
			FScopeLock Guard(&StateLock);
			const double Now = PauseClock();
			if (Refused == 0)
			{
				// Asked before the pause and answered in it: the pause stays.
				const FHostState* Old = States.Find(Host);
				if (Code >= 200 && Code < 300 && Old && Old->Until <= Now) States.Remove(Host);
				return false;
			}
			FHostState& State = States.FindOrAdd(Host);
			// Several requests under way get the same refusal: that is one, not several in a row.
			if (State.Until <= Now) ++State.Refusals;
			Wait = WaitSeconds(State.Refusals, RetryAfterSeconds(RetryAfter, HostNow), FMath::FRand());
			State.Until = FMath::Max(State.Until, Now + Wait);
		}
		UE_LOG(LogOsdsHostPause, Display, TEXT("%s asks us to slow down (%d): left alone for %.0f s"), *Host, Refused, Wait);
		return true;
	}

	bool Heard(const FString& Url, const TSharedPtr<IHttpResponse, ESPMode::ThreadSafe>& Response)
	{
		return Response.IsValid() && Heard(Url, Response->GetResponseCode(), Response->GetHeader(TEXT("Retry-After")), Response->GetContent(), Response->GetHeader(TEXT("Date")));
	}

	void Forget(const FString& Url)
	{
		const FString Host = HostOf(Url);
		FScopeLock Guard(&StateLock);
		States.Remove(Host);
	}

	void SkipSeconds(double Seconds)
	{
		FScopeLock Guard(&StateLock);
		SkippedSeconds += Seconds;
	}
}
