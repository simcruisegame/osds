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
};

/**
 * Asks once per launch for the latest release of the game and keeps the answer
 * for the menu. One GET to the public releases page of the project's
 * repository; nothing about the player or the PC is sent. Off with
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

	/** The version this build is (ProjectVersion in DefaultGame.ini). */
	static FString CurrentVersion();

private:
	void SetLatest(const FString& Latest, const TCHAR* From);

	FString MenuLine;
	FHttpRequestPtr Request;
};
