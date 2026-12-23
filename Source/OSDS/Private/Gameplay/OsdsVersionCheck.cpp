// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsVersionCheck.h"

#include "Atlas/OsdsUserAgent.h"
#include "Dom/JsonObject.h"
#include "Gameplay/OsdsPreferences.h"
#include "Gameplay/OsdsUpdateMenu.h"
#include "OsdsUpdateFake.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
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

bool FOsdsVersionCheck::IsPlain(const FString& Text)
{
	TArray<int32> Parts;
	if (Text.IsEmpty() || !Parse(Text, Parts)) return false;
	for (const TCHAR C : Text) if (C != TEXT('.') && !(C >= TEXT('0') && C <= TEXT('9'))) return false;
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
	Tag.TrimStartAndEndInline();
	if (Tag.StartsWith(TEXT("v"), ESearchCase::IgnoreCase)) Tag.RightChopInline(1);
	return IsPlain(Tag) ? Tag : FString();
}

FString FOsdsVersionCheck::MenuLine(const FString& Latest, const FString& Current)
{
	if (!IsNewer(Latest, Current)) return FString();
	FString Shown = Latest.TrimStartAndEnd();
	if (Shown.StartsWith(TEXT("v"), ESearchCase::IgnoreCase)) Shown.RightChopInline(1);
	return OsdsUpdateMenu::Notice(Shown, Current);
}

static const TCHAR* ReleasePageStart = TEXT("https://github.com/simcruisegame/osds/releases/tag/v");

bool FOsdsVersionCheck::IsReleasePage(const FString& Url)
{
	if (Url.Equals(LatestPage(), ESearchCase::CaseSensitive)) return true;
	// Only a version may follow: a browser reads "%2e%2e" as "..", and other paths of the repository hold files of strangers.
	FString Version = Url;
	return Version.RemoveFromStart(ReleasePageStart, ESearchCase::CaseSensitive) && IsPlain(Version);
}

FString FOsdsVersionCheck::ParseReleasePage(const FString& JsonBody)
{
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonBody);
	FString Tag;
	const FString Version = ParseLatest(JsonBody);
	if (Version.IsEmpty() || !FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid() || !Root->TryGetStringField(TEXT("tag_name"), Tag)) return FString();
	return Tag.Equals(TEXT("v") + Version, ESearchCase::CaseSensitive) ? ReleasePageStart + Version : FString();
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
	// The page of the newer release, or with none the newest one's.
	const FString Page = ReleasePage.IsEmpty() ? FString(FOsdsVersionCheck::LatestPage()) : ReleasePage;
	if (!FOsdsVersionCheck::IsReleasePage(Page)) return false;
	FString Error;
	FPlatformProcess::LaunchURL(*Page, nullptr, &Error);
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

#if !UE_BUILD_SHIPPING
void UOsdsVersionSubsystem::ActOut(const FString& Latest)
{
	// To look at the screens: no network, no file, no setup (OsdsUpdateFake.h).
	const FString Current = CurrentVersion();
	const TSharedRef<FOsdsFakeUpdateState> Fake = MakeShared<FOsdsFakeUpdateState>();
	Fake->BytesPerSecond = 120.0e6;
	Fake->bSetupStarts = false;
	Fake->DiskSha256 = FString::ChrN(64, TEXT('0'));
	Updater = MakeUnique<FOsdsUpdater>(MakeUnique<FOsdsFakeUpdateSystem>(Fake));
	FOsdsRelease Release;
	Release.Version = Latest;
	Release.WhatsNew = TEXT("One clean road surface. Start lines in the right place.");
	Release.Url = TEXT("https://github.com/simcruisegame/osds/");
	Release.Sha256 = Fake->DiskSha256;
	Release.Size = 1819195162;  // the setup of 4.3.0
	Updater->SetOffer(Release, Current);
	MenuLine = FOsdsVersionCheck::MenuLine(Latest, Current);
	ReleasePage = MenuLine.IsEmpty() ? FString() : FString(FOsdsVersionCheck::LatestPage());
	State = MenuLine.IsEmpty() ? EOsdsVersionState::UpToDate : EOsdsVersionState::Newer;
	UE_LOG(LogOsdsVersion, Display, TEXT("Version check (given on the command line, acted out): latest %s, this build %s: %s"), *Latest, *Current,
		MenuLine.IsEmpty() ? TEXT("nothing to show") : *MenuLine);
}
#endif

FString UOsdsVersionSubsystem::GetStartNotice() const
{
	if (bLater || State != EOsdsVersionState::Newer) return FString();
	return OsdsUpdateMenu::StartNote(Updater.IsValid() ? Updater->GetStep() : EOsdsUpdateStep::Idle, Updater.IsValid() ? Updater->GetOffer().Version : FString(), MenuLine);
}

bool UOsdsVersionSubsystem::Tick(float DeltaTime)
{
	if (Updater.IsValid()) Updater->Tick(FPlatformTime::Seconds());
	const int32 Key = static_cast<int32>(State) * 100 + (Updater.IsValid() ? static_cast<int32>(Updater->GetStep()) : 0) * 10 + (bLater ? 1 : 0);
	if (Key != ShownKey)
	{
		ShownKey = Key;
		OnChanged.Broadcast();
	}
	return true;
}

void UOsdsVersionSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	const TCHAR* Cmd = FCommandLine::Get();
	Updater = MakeUnique<FOsdsUpdater>(MakeOsdsUpdateSystem());
	Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &UOsdsVersionSubsystem::Tick), 0.25f);
#if !UE_BUILD_SHIPPING
	FString Given;
	if (FParse::Value(Cmd, TEXT("OsdsLatestVersion="), Given))
	{
		ActOut(Given);
		return;
	}
#endif
	if (!FApp::IsUnattended() && !GIsAutomationTesting && !IsRunningCommandlet()) Updater->CleanUp(CurrentVersion());
	if (FParse::Param(Cmd, TEXT("OsdsNoUpdateCheck")) || FApp::IsUnattended() || GIsAutomationTesting || IsRunningCommandlet()
		|| FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_MAP_OFFLINE")) == TEXT("1") || !IsCheckEnabled())
	{
		return;
	}
	Ask();
}

void UOsdsVersionSubsystem::CheckNow()
{
	const bool bUpdating = Updater.IsValid() && Updater->GetStep() != EOsdsUpdateStep::Idle && Updater->GetStep() != EOsdsUpdateStep::Failed;
	if (Request.IsValid() || bUpdating) return;
	if (FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_MAP_OFFLINE")) == TEXT("1"))
	{
		State = EOsdsVersionState::NoAnswer;
		return;
	}
	Ask();
}

void UOsdsVersionSubsystem::Ask()
{
	State = EOsdsVersionState::Asking;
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
		const bool bGot = bOk && Response.IsValid() && Response->GetEffectiveURL().StartsWith(TEXT("https://api.github.com/"), ESearchCase::CaseSensitive);
		const int32 Code = Response.IsValid() ? Response->GetResponseCode() : 0;
		const FString Body = bGot ? Response->GetContentAsString() : FString();
		FOsdsVersionCheck::Answer(bGot, Code, Body, CurrentVersion(), MenuLine, ReleasePage);
		State = !MenuLine.IsEmpty() ? EOsdsVersionState::Newer : bGot && Code == 200 && !FOsdsVersionCheck::ParseLatest(Body).IsEmpty() ? EOsdsVersionState::UpToDate : EOsdsVersionState::NoAnswer;
		if (State == EOsdsVersionState::Newer && Updater.IsValid()) Updater->SetOffer(OsdsUpdate::ParseRelease(Body, IsOsdsLightInstall()), CurrentVersion());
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
	FTSTicker::RemoveTicker(Ticker);
	OnChanged.Clear();
	// Stops a download and keeps it: the next start goes on from there.
	Updater.Reset();
	Super::Deinitialize();
}
