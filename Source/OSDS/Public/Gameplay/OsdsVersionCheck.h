// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "Containers/Ticker.h"
#include "CoreMinimal.h"
#include "Gameplay/OsdsUpdate.h"
#include "Interfaces/IHttpRequest.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "OsdsVersionCheck.generated.h"

/** The rule of the "new version available" line: version text in, an answer out. No network. */
struct OSDS_API FOsdsVersionCheck
{
	/** "v3.1.0", "3.1" or "3.1.0-rc1" to its numbers (up to four). False for text that is no version. */
	static bool Parse(const FString& Text, TArray<int32>& OutParts);

	/** "4.5.0": a version with digits and dots only, safe to build a name or an address from. */
	static bool IsPlain(const FString& Text);

	/** True when Latest is a later version than Current. False when either is no version. */
	static bool IsNewer(const FString& Latest, const FString& Current);

	/** The version in the body of GitHub's "latest release" answer ("tag_name"), without a leading v. Empty when there is none, or for a draft or a pre-release ("v4.5.0-rc1" too, whatever its flag says) and for a tag with more in it than numbers. */
	static FString ParseLatest(const FString& JsonBody);

	/** The line the menu shows, or empty when Latest is not newer than Current. */
	static FString MenuLine(const FString& Latest, const FString& Current);

	/** The only pages the game opens in the browser: the project's "latest release" page and the page of one release, letter for letter. */
	static bool IsReleasePage(const FString& Url);

	/** The release's page, made here from its version: no address in GitHub's answer is ever opened. Empty when the tag is not "v" and that version. */
	static FString ParseReleasePage(const FString& JsonBody);

	/**
	 * The whole rule for one answer of the releases page: the menu's line and the page to open. Both stay
	 * empty, and nothing is shown, when there was no answer (offline, timed out), when the site said no
	 * (rate limit, error), when the body is not what is expected, or when the release is not newer.
	 * A newer release with a tag of another form gets the line and the project's fixed "latest release" page.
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
 * It also has the updater (FOsdsUpdater), which does nothing before the player
 * chooses Update now. Not in the shipped game: -OsdsLatestVersion=<x.y.z> gives
 * the answer without the network, with an update that is only acted out.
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

	/** Opens the release's page in the browser. With no newer release known: the project's latest one. False (and nothing opens) when it is not a page of the project. */
	bool OpenReleasePage() const;

	/** What the check found, and when it asks again because the player wants to know now. */
	EOsdsVersionState GetState() const { return State; }
	void CheckNow();

	/** The update itself; there from Initialize to Deinitialize. */
	FOsdsUpdater* GetUpdater() const { return Updater.Get(); }
	/** "Later": the start screen stops offering it until the next start of the game, or until the player chooses Update now after all. */
	void SetLater(bool bInLater = true) { bLater = bInLater; }
	/** The notice on the start screen, which follows the update's steps; empty for none. */
	FString GetStartNotice() const;
	/** Said when what the menus show has changed: an answer came, the update went a step on. Not for each byte. */
	FSimpleMulticastDelegate OnChanged;

	/** The player's choice (Settings, "Check for updates"; on by default). It counts from the next start of the game. */
	static bool IsCheckEnabled();
	static void SetCheckEnabled(bool bEnabled);

	/** The time limit of the one request (s). */
	static constexpr float TimeLimitS = 5.f;

	/** The version this build is (ProjectVersion in DefaultGame.ini). */
	static FString CurrentVersion();

private:
	bool Tick(float DeltaTime);
	void Ask();
#if !UE_BUILD_SHIPPING
	void ActOut(const FString& Latest);
#endif

	EOsdsVersionState State = EOsdsVersionState::NotAsked;
	TUniquePtr<FOsdsUpdater> Updater;
	bool bLater = false;
	FTSTicker::FDelegateHandle Ticker;
	int32 ShownKey = 0;
	FString MenuLine;
	FString ReleasePage;
	FHttpRequestPtr Request;
};
