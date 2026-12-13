// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Interfaces/IHttpRequest.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "OsdsVersionCheck.generated.h"

/** The rule of the "new version available" line: version text in, an answer out. No network. */
struct OSDS_API FOsdsVersionCheck
{
	/** "v3.1.0", "3.1" or "3.1.0-rc1" to its numbers (up to four). False for text that is no version. */
	static bool Parse(const FString& Text, TArray<int32>& OutParts);

	/** True when Latest is a later version than Current. False when either is no version. */
	static bool IsNewer(const FString& Latest, const FString& Current);

	/** The version in the body of GitHub's "latest release" answer ("tag_name"), without a leading v. Empty when there is none, or for a draft or a pre-release. */
	static FString ParseLatest(const FString& JsonBody);

	/** The line the menu shows, or empty when Latest is not newer than Current. */
	static FString MenuLine(const FString& Latest, const FString& Current);

	/** The only pages the game opens in the browser: those of the project's own repository on GitHub, over HTTPS. */
	static bool IsReleasePage(const FString& Url);

	/** The release's page ("html_url") in the body of GitHub's answer, or empty when there is none or it is not a page of the project (IsReleasePage). */
	static FString ParseReleasePage(const FString& JsonBody);

	/**
	 * The whole rule for one answer of the releases page: the menu's line and the page to open. Both stay
	 * empty, and nothing is shown, when there was no answer (offline, timed out), when the site said no
	 * (rate limit, error), when the body is not what is expected, or when the release is not newer.
	 * A newer release whose page is not allowed gets the line and the project's fixed "latest release" page.
	 */
	static void Answer(bool bGotAnswer, int32 HttpCode, const FString& Body, const FString& Current, FString& OutLine, FString& OutPage);

	/** The project's "latest release" page: what the menu's row opens when the answer names no page. */
	static const TCHAR* LatestPage() { return TEXT("https://github.com/simcruisegame/osds/releases/latest"); }
};

/**
 * Asks once per launch for the latest release of the game and keeps the answer
 * for the menu. One GET to the public releases page of the project's
 * repository; nothing about the player or the PC is sent. Off with the
 * Settings row "Check for updates" (preference update_check), with
 * -OsdsNoUpdateCheck, with OSDS_MAP_OFFLINE=1, in unattended runs and in tests.
 * -OsdsLatestVersion=<x.y.z> gives the answer without the network (look tests).
 */
UCLASS()
class OSDS_API UOsdsVersionSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	/** The line for the menu; empty until a newer version is known. */
	const FString& GetMenuLine() const { return MenuLine; }

	/** The release's page for the menu's row; empty until a newer version is known. */
	const FString& GetReleasePage() const { return ReleasePage; }

	/** Opens the release's page in the browser. False (and nothing opens) when there is none or it is not a page of the project. */
	bool OpenReleasePage() const;

	/** The player's choice (Settings, "Check for updates"; on by default). It counts from the next start of the game. */
	static bool IsCheckEnabled();
	static void SetCheckEnabled(bool bEnabled);

	/** The time limit of the one request (s). */
	static constexpr float TimeLimitS = 5.f;

	/** The version this build is (ProjectVersion in DefaultGame.ini). */
	static FString CurrentVersion();

private:
	void SetLatest(const FString& Latest, const TCHAR* From);

	FString MenuLine;
	FString ReleasePage;
	FHttpRequestPtr Request;
};
