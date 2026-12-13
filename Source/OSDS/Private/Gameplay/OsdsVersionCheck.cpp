// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsVersionCheck.h"

#include "Atlas/OsdsUserAgent.h"
#include "Dom/JsonObject.h"
#include "Gameplay/OsdsPreferences.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformMisc.h"
#include "HttpModule.h"
#include "Interfaces/IHttpResponse.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/CoreMisc.h"
#include "Misc/Parse.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsVersion, Log, All);

bool FOsdsVersionCheck::Parse(const FString& Text, TArray<int32>& OutParts)
{
	OutParts.Reset();
	FString S = Text.TrimStartAndEnd();
	if (S.StartsWith(TEXT("v"), ESearchCase::IgnoreCase)) S.RightChopInline(1);
	// "3.1.0-rc1" and "3.1.0+build5": the numbers before the first - or +.
	int32 Cut = INDEX_NONE;
	if (S.FindChar(TEXT('-'), Cut)) S.LeftInline(Cut);
	if (S.FindChar(TEXT('+'), Cut)) S.LeftInline(Cut);
	TArray<FString> Parts;
	S.ParseIntoArray(Parts, TEXT("."), false);
	if (Parts.Num() < 1 || Parts.Num() > 4) return false;
	for (const FString& Part : Parts)
	{
		if (Part.IsEmpty() || Part.Len() > 6) return false;
		for (const TCHAR C : Part)
		{
			if (!FChar::IsDigit(C)) return false;
		}
		OutParts.Add(FCString::Atoi(*Part));
	}
	return true;
}

bool FOsdsVersionCheck::IsNewer(const FString& Latest, const FString& Current)
{
	TArray<int32> A, B;
	if (!Parse(Latest, A) || !Parse(Current, B)) return false;
	for (int32 I = 0; I < FMath::Max(A.Num(), B.Num()); ++I)
	{
		const int32 L = A.IsValidIndex(I) ? A[I] : 0;
		const int32 C = B.IsValidIndex(I) ? B[I] : 0;
		if (L != C) return L > C;
	}
	return false;
}

FString FOsdsVersionCheck::ParseLatest(const FString& JsonBody)
{
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonBody);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid()) return FString();
	bool bDraft = false, bPre = false;
	Root->TryGetBoolField(TEXT("draft"), bDraft);
	Root->TryGetBoolField(TEXT("prerelease"), bPre);
	FString Tag;
	if (bDraft || bPre || !Root->TryGetStringField(TEXT("tag_name"), Tag)) return FString();
	TArray<int32> Parts;
	if (!Parse(Tag, Parts)) return FString();
	Tag.TrimStartAndEndInline();
	if (Tag.StartsWith(TEXT("v"), ESearchCase::IgnoreCase)) Tag.RightChopInline(1);
	return Tag;
}

FString FOsdsVersionCheck::MenuLine(const FString& Latest, const FString& Current)
{
	if (!IsNewer(Latest, Current)) return FString();
	FString Shown = Latest.TrimStartAndEnd();
	if (Shown.StartsWith(TEXT("v"), ESearchCase::IgnoreCase)) Shown.RightChopInline(1);
	return FString::Printf(TEXT("Version %s is available (you have %s)"), *Shown, *Current);
}

bool FOsdsVersionCheck::IsReleasePage(const FString& Url)
{
	// The exact start, lower case as GitHub writes it, and nothing that could end the address early or
	// start a second one.
	if (!Url.StartsWith(TEXT("https://github.com/simcruisegame/osds/"), ESearchCase::CaseSensitive) || Url.Len() > 200) return false;
	for (const TCHAR C : Url)
	{
		if (C <= 32 || C >= 127 || C == TEXT('"') || C == TEXT('\\') || C == TEXT('@') || C == TEXT('<') || C == TEXT('>')) return false;
	}
	return !Url.Contains(TEXT(".."));
}

FString FOsdsVersionCheck::ParseReleasePage(const FString& JsonBody)
{
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonBody);
	FString Url;
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid() || !Root->TryGetStringField(TEXT("html_url"), Url)) return FString();
	return IsReleasePage(Url) ? Url : FString();
}

void FOsdsVersionCheck::Answer(bool bGotAnswer, int32 HttpCode, const FString& Body, const FString& Current, FString& OutLine, FString& OutPage)
{
	OutLine.Reset();
	OutPage.Reset();
	if (!bGotAnswer || HttpCode != 200) return;
	OutLine = MenuLine(ParseLatest(Body), Current);
	if (OutLine.IsEmpty()) return;
	OutPage = ParseReleasePage(Body);
	if (OutPage.IsEmpty()) OutPage = LatestPage();
}

bool UOsdsVersionSubsystem::OpenReleasePage() const
{
	if (!FOsdsVersionCheck::IsReleasePage(ReleasePage)) return false;
	FString Error;
	FPlatformProcess::LaunchURL(*ReleasePage, nullptr, &Error);
	if (!Error.IsEmpty()) UE_LOG(LogOsdsVersion, Display, TEXT("Version check: the browser did not open (%s)"), *Error);
	return Error.IsEmpty();
}

bool UOsdsVersionSubsystem::IsCheckEnabled()
{
	return OsdsPreferences::GetBool(TEXT("update_check"), true);
}

void UOsdsVersionSubsystem::SetCheckEnabled(bool bEnabled)
{
	OsdsPreferences::SetBool(TEXT("update_check"), bEnabled);
}

FString UOsdsVersionSubsystem::CurrentVersion()
{
	FString Version;
	GConfig->GetString(TEXT("/Script/EngineSettings.GeneralProjectSettings"), TEXT("ProjectVersion"), Version, GGameIni);
	return Version;
}

void UOsdsVersionSubsystem::SetLatest(const FString& Latest, const TCHAR* From)
{
	const FString Current = CurrentVersion();
	MenuLine = FOsdsVersionCheck::MenuLine(Latest, Current);
	ReleasePage = MenuLine.IsEmpty() ? FString() : FString(FOsdsVersionCheck::LatestPage());
	UE_LOG(LogOsdsVersion, Display, TEXT("Version check (%s): latest %s, this build %s: %s"), From, *Latest, *Current,
		MenuLine.IsEmpty() ? TEXT("nothing to show") : *MenuLine);
}

void UOsdsVersionSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	const TCHAR* Cmd = FCommandLine::Get();
	FString Given;
	if (FParse::Value(Cmd, TEXT("OsdsLatestVersion="), Given))
	{
		SetLatest(Given, TEXT("given on the command line"));
		return;
	}
	if (FParse::Param(Cmd, TEXT("OsdsNoUpdateCheck")) || FApp::IsUnattended() || GIsAutomationTesting || IsRunningCommandlet()
		|| FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_MAP_OFFLINE")) == TEXT("1") || !IsCheckEnabled())
	{
		return;
	}
	Request = FHttpModule::Get().CreateRequest();
	Request->SetVerb(TEXT("GET"));
	Request->SetURL(TEXT("https://api.github.com/repos/simcruisegame/osds/releases/latest"));
	Request->SetHeader(TEXT("User-Agent"), OsdsUserAgent::Get());
	Request->SetHeader(TEXT("Accept"), TEXT("application/vnd.github+json"));
	Request->SetTimeout(TimeLimitS);
	Request->OnProcessRequestComplete().BindWeakLambda(this, [this](FHttpRequestPtr, FHttpResponsePtr Response, bool bOk)
	{
		Request.Reset();
		// No network, the site said no, or an answer that is not a release: the menu shows nothing and the game goes on.
		const bool bGot = bOk && Response.IsValid();
		const int32 Code = Response.IsValid() ? Response->GetResponseCode() : 0;
		FOsdsVersionCheck::Answer(bGot, Code, bGot ? Response->GetContentAsString() : FString(), CurrentVersion(), MenuLine, ReleasePage);
		UE_LOG(LogOsdsVersion, Display, TEXT("Version check (from the releases page, answer %d): %s"), Code, MenuLine.IsEmpty() ? TEXT("nothing to show") : *MenuLine);
	});
	Request->ProcessRequest();
}

void UOsdsVersionSubsystem::Deinitialize()
{
	if (Request.IsValid())
	{
		Request->OnProcessRequestComplete().Unbind();
		Request->CancelRequest();
		Request.Reset();
	}
	Super::Deinitialize();
}
