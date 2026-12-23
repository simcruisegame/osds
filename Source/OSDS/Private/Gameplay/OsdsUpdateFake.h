// Copyright OSDS contributors. All Rights Reserved.

#pragma once

// A PC and a server that are not there: for the tests, and to look at the update's screens with
// -OsdsLatestVersion. It writes no file, asks no network and starts no program. Not in the shipped game.

#if !UE_BUILD_SHIPPING

#include "Gameplay/OsdsUpdate.h"
#include "HAL/PlatformTime.h"

struct FOsdsFakeUpdateState
{
	FOsdsInstallFacts Facts;
	int64 Free = 100LL * 1000 * 1000 * 1000;
	int64 FreeWhereGameIs = 100LL * 1000 * 1000 * 1000;
	bool bOneDrive = true;
	TOptional<FOsdsUpdateNote> Note;
	/** Bytes of the download on disk. */
	int64 Saved = 0;
	/** What its SHA-256 is. */
	FString DiskSha256;
	/** The next download's bytes on disk when it ends (-1: the whole file), and how it ends. */
	int64 EndsAt = -1;
	IOsdsUpdateSystem::EResult EndsWith = IOsdsUpdateSystem::EResult::Good;
	IOsdsUpdateSystem::EResult HashEndsWith = IOsdsUpdateSystem::EResult::Good;
	bool bSigned = true;
	bool bSetupStarts = true;
	bool bFilesLocked = false;
	/** > 0: the download and the check go on by themselves, this many bytes a second. */
	double BytesPerSecond = 0.0;

	int32 Downloads = 0, Hashes = 0, Setups = 0, Deletes = 0;
	FString AskedUrl;
	IOsdsUpdateSystem::FWork Work;
	bool bLocked = false;

	FOsdsFakeUpdateState()
	{
		Facts.Folder = Facts.PerUserFolder = TEXT("C:/Users/Player/AppData/Local/Programs/OSDS");
	}
	/** The running work ends. */
	void Finish()
	{
		if (!Work.bBusy) return;
		if (!bHashing)
		{
			Saved = EndsAt < 0 ? Size : EndsAt;
			Work.Result = EndsWith;
		}
		else
		{
			Work.Result = HashEndsWith;
			bLocked = HashEndsWith == IOsdsUpdateSystem::EResult::Good;
			if (bLocked) Work.Sha256 = DiskSha256;
		}
		Work.Bytes = Saved;
		Work.bBusy = false;
	}

	bool bHashing = false;
	int64 Size = 0;
	double StartedAtS = 0.0;
	int64 StartedAtBytes = 0;
};

class FOsdsFakeUpdateSystem final : public IOsdsUpdateSystem
{
public:
	explicit FOsdsFakeUpdateSystem(const TSharedRef<FOsdsFakeUpdateState>& InState) : S(InState) {}

	virtual FOsdsInstallFacts Facts() override { return S->Facts; }
	virtual int64 FreeBytes(bool bWhereGameIs) override { return bWhereGameIs ? S->FreeWhereGameIs : S->Free; }
	virtual bool IsOneDrive() override { return S->bOneDrive; }
	virtual bool IsSigned(const FOsdsRelease&) override { return S->bSigned; }
	virtual bool ReadNote(FOsdsUpdateNote& Out) override { if (S->Note.IsSet()) Out = S->Note.GetValue(); return S->Note.IsSet(); }
	virtual bool WriteNote(const FOsdsUpdateNote& Note) override { S->Note = Note; return true; }
	virtual int64 SavedBytes() override { return S->Saved; }
	virtual bool DeleteFiles() override
	{
		++S->Deletes;
		if (S->bFilesLocked) return false;
		S->Saved = 0;
		S->Note.Reset();
		return true;
	}
	virtual void StartDownload(const FString& Url, int64 Size) override
	{
		++S->Downloads;
		S->AskedUrl = Url;
		S->Size = Size;
		Start(false, S->Saved);
	}
	virtual void StartHash() override
	{
		++S->Hashes;
		Start(true, 0);
	}
	virtual FWork Work() override
	{
		if (S->Work.bBusy && S->BytesPerSecond > 0.0)
		{
			// The check of a file is quicker than its download.
			const double Speed = S->BytesPerSecond * (S->bHashing ? 10.0 : 1.0);
			S->Work.Bytes = S->StartedAtBytes + static_cast<int64>((FPlatformTime::Seconds() - S->StartedAtS) * Speed);
			if (S->Work.Bytes >= S->Size) S->Finish();
		}
		return S->Work;
	}
	virtual void Stop() override
	{
		if (S->Work.bBusy && !S->bHashing) S->Saved = S->Work.Bytes;
		S->Work = FWork();
		S->bLocked = false;
	}
	virtual bool StartSetup() override
	{
		if (!S->bLocked || !S->bSetupStarts) return false;
		++S->Setups;
		return true;
	}

private:
	void Start(bool bHashing, int64 From)
	{
		S->bHashing = bHashing;
		S->StartedAtS = FPlatformTime::Seconds();
		S->StartedAtBytes = From;
		S->Work = FWork();
		S->Work.bBusy = true;
		S->Work.Bytes = From;
	}

	TSharedRef<FOsdsFakeUpdateState> S;
};

#endif
