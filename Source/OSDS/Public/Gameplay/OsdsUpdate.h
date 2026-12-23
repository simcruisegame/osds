// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Misc/CoreMiscDefines.h"
#include "Templates/UniquePtr.h"

/** What this start of the game knows about newer versions. */
enum class EOsdsVersionState : uint8 { NotAsked, Asking, NoAnswer, UpToDate, Newer };

/** One release of the game, as GitHub's answer describes it and after every check of ours. */
struct FOsdsRelease
{
	/** "4.5.0"; empty: no release that may be offered. */
	FString Version;
	/** One line, plain text; can be empty. */
	FString WhatsNew;
	/** The setup's address, size and SHA-256 (64 lower-case hex digits). */
	FString Url;
	FString Sha256;
	int64 Size = 0;
	/** The project's signature of this setup from the release's text (128 hex digits); empty when there is none. */
	FString Signature;

	/** The game can download and check its setup itself. */
	bool HasSetup() const { return !Url.IsEmpty() && Size > 0 && Sha256.Len() == 64; }
};

/** How this copy of the game came to be on the PC: only PerUser updates itself. */
enum class EOsdsInstallKind : uint8 { PerUser, AllUsers, Portable, Editor, ReadOnly, RunAsAdmin, OtherSystem };

/** What the PC says about this copy. */
struct FOsdsInstallFacts
{
	bool bWindows = true;
	bool bEditor = false;
	/** The folder with OSDS.exe. */
	FString Folder;
	/** Where the installer's own entries say the game is: "for me only" and "for all users"; empty for none. */
	FString PerUserFolder;
	FString AllUsersFolder;
	bool bCanWrite = true;
	bool bRunAsAdmin = false;
	bool bSecondCopy = false;
};

/** What a download on disk belongs to, kept beside it so that a break or a new start goes on with it. */
struct FOsdsUpdateNote
{
	FString Version;
	FString Sha256;
	int64 Size = 0;
	/** The setup was started: the same old version after that means it did not finish. */
	bool bStarted = false;
};

/** The rules of the in-game update: text in, an answer out. No network, no files. */
namespace OsdsUpdate
{
	/** osds.Update.InGame (default 1): 0 leaves only the row that opens the release page. */
	OSDS_API bool IsOn();

	/**
	 * The release in the body of GitHub's "latest release" answer. No version for a draft, a pre-release or a
	 * tag that is not exactly numbers ("v4.5.0"). The setup is taken only when its name and address are the
	 * ones we make ourselves from the version, and GitHub gives its size and SHA-256.
	 * bLight: this copy is the Light install; its own setup is used when the release has one.
	 */
	OSDS_API FOsdsRelease ParseRelease(const FString& JsonBody, bool bLight = false);
	/**
	 * What the project signs for one setup: its version, file name, size and SHA-256 (scripts/sign-update.ps1).
	 * The key is not on GitHub, so somebody who can change a release there still cannot make a setup that the game starts.
	 */
	OSDS_API FString SignedText(const FOsdsRelease& Release);
	OSDS_API FString SetupName(const FString& Version, bool bLight);
	/** One plain line from the release's text: what stands in bold at the start of its first list entries. */
	OSDS_API FString WhatsNewLine(const FString& Markdown);

	/**
	 * May the download ask this address? bFirst: our own release files on github.com. Else, after a redirect,
	 * GitHub's hosts for release files. HTTPS only, no port, no user name, nothing odd in it.
	 */
	OSDS_API bool SplitAllowed(FStringView Url, bool bFirst, FStringView& OutHost, FStringView& OutPath);

	OSDS_API EOsdsInstallKind KindOf(const FOsdsInstallFacts& Facts);
	/** Why this copy does not update itself, and what to do; empty for PerUser. */
	OSDS_API FString Advice(EOsdsInstallKind Kind);

	/** The setup's command line: silent with its progress window, for this user, into this folder, after this process has ended. Empty when the folder cannot be named safely. */
	OSDS_API FString SetupArguments(const FString& Folder, uint32 GameProcess);

	/** Free space the update needs (bytes): the rest of the download, and room for the new files beside the old ones. */
	OSDS_API int64 DownloadNeeds(int64 Size, int64 Saved);
	OSDS_API int64 InstallNeeds(int64 Size);

	/** "1.8 GB", "760 MB". */
	OSDS_API FString SizeText(int64 Bytes);
	/** "42 %, 760 MB of 1.8 GB, 12 MB/s, about 2 min left". */
	OSDS_API FString ProgressText(int64 Have, int64 Size, double BytesPerSecond);
	/** Seconds to wait before try number Try (from 1) after a break; < 0: give up. */
	OSDS_API double RetryDelayS(int32 Try);

	OSDS_API FString NoteToJson(const FOsdsUpdateNote& Note);
	OSDS_API bool NoteFromJson(const FString& Json, FOsdsUpdateNote& Out);
}

/** What the update asks of the PC and the network. The game has one for Windows (OsdsUpdateSystem.cpp); the tests have a fake. */
class IOsdsUpdateSystem
{
public:
	enum class EResult : uint8
	{
		Good,
		/** A break: worth another try by itself. */
		Broken,
		/** The way led to an address that is not allowed, or the answer was a no. Says nothing about the bytes on disk. */
		BadAddress,
		Refused,
		/** The server's file is another one than announced. */
		BadAnswer,
		DiskFull,
		NoFile,
		/** The finished download cannot be opened, read or renamed now: another program has it. */
		InUse,
	};
	struct FWork
	{
		bool bBusy = false;
		int64 Bytes = 0;
		EResult Result = EResult::Good;
		/** After StartHash. */
		FString Sha256;
	};

	virtual ~IOsdsUpdateSystem() = default;
	virtual FOsdsInstallFacts Facts() = 0;
	/** Free bytes where the download goes, or where the game is; < 0: not known. */
	virtual int64 FreeBytes(bool bWhereGameIs) = 0;
	virtual bool IsOneDrive() = 0;
	/** The release carries the project's own signature (OsdsUpdateKey.h). */
	virtual bool IsSigned(const FOsdsRelease& Release) = 0;
	virtual bool ReadNote(FOsdsUpdateNote& Out) = 0;
	virtual bool WriteNote(const FOsdsUpdateNote& Note) = 0;
	/** Bytes of the download on disk. */
	virtual int64 SavedBytes() = 0;
	/** Deletes the download and its note: only the files we name ourselves. False when one is still there. */
	virtual bool DeleteFiles() = 0;
	/** Both work on a thread of their own; Work() says how it goes. StartHash also locks the file until Stop. */
	virtual void StartDownload(const FString& Url, int64 Size) = 0;
	virtual void StartHash() = 0;
	virtual FWork Work() = 0;
	/** Ends the work at once and lets go of the file, which stays on disk. */
	virtual void Stop() = 0;
	/** Starts the locked setup. False: it did not start, and nothing has changed. */
	virtual bool StartSetup() = 0;
};

enum class EOsdsUpdateStep : uint8
{
	/** Nothing runs: there may be an offer. */
	Idle,
	Downloading,
	/** A break: it tries again by itself. */
	Waiting,
	Checking,
	/** Downloaded and checked; it waits for the player's word. */
	Ready,
	/** The setup runs and waits for the game to close. */
	Started,
	/** It stopped; GetProblem says why. The player can try again. */
	Failed,
};

/**
 * The update from the offer to the start of the setup. Nothing is downloaded before UpdateNow and nothing is
 * installed before Install, and only the player's choices in the menu call those. Game thread only.
 */
class OSDS_API FOsdsUpdater
{
public:
	explicit FOsdsUpdater(TUniquePtr<IOsdsUpdateSystem> InSystem);
	~FOsdsUpdater();
	UE_NONCOPYABLE(FOsdsUpdater);

	/** The game has started: a setup that did its work is deleted (now, or in Tick once Windows lets go of it), an unfinished download stays. */
	void CleanUp(const FString& CurrentVersion);
	/** The newest release is known. Nothing happens when it is not newer than Current. Without the project's signature only its page is offered. */
	void SetOffer(const FOsdsRelease& Release, const FString& CurrentVersion);

	bool HasOffer() const { return !Offer.Version.IsEmpty(); }
	const FOsdsRelease& GetOffer() const { return Offer; }
	EOsdsInstallKind GetKind() const { return Kind; }
	/** The game can do this update itself (else: the release page). */
	bool CanUpdate() const { return HasOffer() && Offer.HasSetup() && Kind == EOsdsInstallKind::PerUser; }

	/** The player's choices. */
	void UpdateNow(double NowS);
	void Cancel();
	/** True: the setup has started and the game must close now. */
	bool Install();

	void Tick(double NowS);
	/** The game ends: stops the work, keeps the download. */
	void Shutdown();

	EOsdsUpdateStep GetStep() const { return Step; }
	bool IsWorking() const { return Step == EOsdsUpdateStep::Downloading || Step == EOsdsUpdateStep::Waiting || Step == EOsdsUpdateStep::Checking; }
	const FString& GetProblem() const { return Problem; }
	/** The download became ready, or the update stopped, and the player has not been told yet. */
	bool HasNews() const { return bNews; }
	void NewsTold() { bNews = false; }
	/** What it does now, for the screen; changes all the time. */
	FString GetProgress() const;

private:
	void Fail(const FString& Why);
	void Download(double NowS);
	void OnDownloaded(IOsdsUpdateSystem::EResult Result, double NowS);
	/** Empty, or what is missing where. */
	FString SpaceProblem(bool bDownload) const;
	bool IsOffer(const FOsdsUpdateNote& Note) const;

	TUniquePtr<IOsdsUpdateSystem> System;
	FOsdsRelease Offer;
	EOsdsInstallKind Kind = EOsdsInstallKind::OtherSystem;
	EOsdsUpdateStep Step = EOsdsUpdateStep::Idle;
	FString Problem;
	int64 Have = 0;
	int64 HaveAtTry = 0;
	int32 Tries = 0;
	double RetryAtS = 0.0;
	double SpeedAtS = 0.0;
	int64 SpeedAtBytes = 0;
	double BytesPerSecond = 0.0;
	bool bNews = false;
	bool bDeleteLater = false;
	double DeleteAtS = 0.0;
};

/** The one for this PC. */
TUniquePtr<IOsdsUpdateSystem> MakeOsdsUpdateSystem();
/** Is this copy the Light install (no pakchunk1, the asset map's Full-tier models)? */
bool IsOsdsLightInstall();
