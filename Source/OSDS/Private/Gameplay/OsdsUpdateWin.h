// Copyright OSDS contributors. All Rights Reserved.

#pragma once

// What the in-game update asks of Windows: one HTTPS download to a file, SHA-256, a file nobody can
// change while we hold it, and the start of one program without a shell. Plain C++ and Win32 only, no
// Unreal types, so that it also builds alone (lab/update-check). OsdsUpdateSystem.cpp calls it.

#if defined(_WIN32)

#include <atomic>

namespace OsdsUpdateWin
{
	enum class EFetch : int
	{
		/** The file has all its bytes. */
		Done,
		/** The stop event was set. */
		Stopped,
		/** No network, a break, a busy server: worth another try, the bytes so far are kept. */
		Broken,
		/** A redirect to an address that is not allowed. */
		BadAddress,
		/** A no: not allowed, not found, a proxy that wants a sign-in. It says nothing about the bytes so far. */
		Refused,
		/** The server's file is not the size that was announced: it is another file. */
		BadAnswer,
		DiskFull,
		/** The file cannot be written: another copy of the game has it, or it is not a plain file. */
		NoFile,
	};

	/**
	 * Looks at one address: true when it may be asked, with its host and the rest. bFirst: the address the
	 * game made itself; else one a server sent us to. Path points into Url.
	 */
	using FSplit = bool (*)(const wchar_t* Url, bool bFirst, wchar_t* OutHost, int HostLen, const wchar_t** OutPath);

	struct FFetch
	{
		const wchar_t* Url = nullptr;
		const wchar_t* File = nullptr;
		const wchar_t* Agent = nullptr;
		/** The size the whole file must have (bytes). */
		long long Size = 0;
		FSplit Split = nullptr;
		/** A manual-reset event: set it, and the download ends at once. */
		void* Stop = nullptr;
		/** Bytes in the file so far; written as they come. */
		std::atomic<long long>* Have = nullptr;
	};

	/** Downloads to File, on from the bytes it has. HTTPS only, port 443, Windows' own certificate check. Blocks: call it on a thread of its own. */
	EFetch Fetch(const FFetch& What);

	void* MakeStop();
	void SetStop(void* Stop);
	void FreeStop(void* Stop);

	/** Opens a plain file so that nobody can write, rename or delete it while it is open; null when that is not possible. */
	void* OpenLocked(const wchar_t* File);
	/**
	 * The same, and the rename of a finished download, tried for about five seconds: an antivirus or a sync tool
	 * can have a new file open for a moment. They end at once when Stop is set.
	 */
	void* OpenLockedSoon(const wchar_t* File, void* Stop);
	bool RenameSoon(const wchar_t* From, const wchar_t* To, void* Stop);
	void CloseLocked(void* Locked);
	/** SHA-256 of the open file in lower-case hex. False when it was stopped or could not be read. */
	bool Hash(void* Locked, void* Stop, std::atomic<long long>* Done, char (&OutHex)[65]);

	/** ECDSA P-256 over the SHA-256 of Text. Key: X and Y, Signature: r and s, each 128 hex digits; anything else is a no. */
	bool IsSigned(const char* Text, unsigned long Length, const char* KeyHex, const char* SignatureHex);

	/**
	 * Starts the locked file itself (not whatever its name says) with these arguments. No shell. The new
	 * program gets the lock too, so the file stays as it was checked until that program ends.
	 */
	bool StartLocked(void* Locked, const wchar_t* Arguments, unsigned long& OutError);

	/** The size of a plain file, -1 when there is none. */
	long long PlainFileSize(const wchar_t* File);
	/** Makes one folder (its parent must exist). True when it is there and is a real folder, not a link to another. */
	bool MakePlainFolder(const wchar_t* Folder);
	bool CanWriteIn(const wchar_t* Folder);
	long long FreeBytes(const wchar_t* Folder);
	bool OnSameDrive(const wchar_t* A, const wchar_t* B);
	/** Another process runs the same program file as this one. */
	bool IsSecondCopyRunning();
	/** The player chose "Run as administrator" (or the same for the shortcut). */
	bool IsRunAsAdmin();
	/** Where the installer put the game, from its uninstall entry; empty when there is none. bAllUsers: the entry for everybody on the PC. */
	bool InstalledFolder(const wchar_t* UninstallKey, bool bAllUsers, wchar_t* Out, int OutLen);
	unsigned long ThisProcess();
}

#endif
