// Copyright OSDS contributors. All Rights Reserved.
//
// Checks the Windows part of the in-game update alone, without Unreal and without an installer
// (lab/update-check/run.ps1). With "net" it also downloads the 194-byte checksum file of release
// 4.3.0 from GitHub, through its real redirect. It never downloads a setup.

#include "OsdsUpdateWin.h"

#include <windows.h>
#include <cstdio>
#include <cwchar>
#include <string>
#include <thread>

using namespace OsdsUpdateWin;

static int Failed = 0;
static void Check(bool bGood, const char* What)
{
	printf("%s  %s\n", bGood ? "ok    " : "FAILED", What);
	if (!bGood) ++Failed;
}

static void Write(const std::wstring& File, const std::string& Text)
{
	const HANDLE H = CreateFileW(File.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
	DWORD Put = 0;
	WriteFile(H, Text.data(), (DWORD)Text.size(), &Put, nullptr);
	CloseHandle(H);
}

static std::string HashOf(const std::wstring& File)
{
	char Hex[65];
	void* Locked = OpenLocked(File.c_str());
	const bool bGood = Hash(Locked, nullptr, nullptr, Hex);
	CloseLocked(Locked);
	return bGood ? Hex : "";
}

// The game's own list is OsdsUpdate::SplitAllowed; this is the same rule in short.
static bool Split(const wchar_t* Url, bool bFirst, wchar_t* Host, int HostLen, const wchar_t** Path)
{
	if (wcsncmp(Url, L"https://", 8) != 0) return false;
	const wchar_t* Slash = wcschr(Url + 8, L'/');
	if (!Slash || Slash - (Url + 8) >= HostLen) return false;
	wcsncpy_s(Host, HostLen, Url + 8, Slash - (Url + 8));
	*Path = Slash;
	wprintf(L"        %s\n", Host);
	return wcscmp(Host, bFirst ? L"github.com" : L"release-assets.githubusercontent.com") == 0;
}
static bool SplitNoRedirect(const wchar_t* Url, bool bFirst, wchar_t* Host, int HostLen, const wchar_t** Path) { return bFirst && Split(Url, bFirst, Host, HostLen, Path); }

int wmain(int Count, wchar_t** Args)
{
	if (Count > 2 && wcscmp(Args[1], L"child") == 0)
	{
		// Started by StartLocked: hold on until the parent has let its own lock go and looked at the file.
		wprintf(L"        child: %s | %s\n", Args[2], GetCommandLineW());
		Sleep(1500);
		return 0;
	}
	if (Count > 3 && wcscmp(Args[1], L"signed") == 0)
	{
		// scripts/sign-update.ps1 signed a file with "abc" in it. The text is that of OsdsUpdate::SignedText.
		const auto Narrow = [](const wchar_t* Wide) { std::string Out; for (; *Wide; ++Wide) Out += static_cast<char>(*Wide); return Out; };
		const std::string Start = "<!-- osds-update-signature OSDS-4.5.0-windows-x64-setup.exe ", Key = Narrow(Args[2]), Line = Narrow(Args[3]);
		const std::string Text = "OSDS update 1\n4.5.0\nOSDS-4.5.0-windows-x64-setup.exe\n3\nba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad\n";
		Check(Line.compare(0, Start.size(), Start) == 0 && Line.size() == Start.size() + 128 + 4, "the line for the release's text");
		const std::string Sig = Line.substr(Start.size(), 128);
		const auto Signed = [](const std::string& T, const std::string& K, const std::string& S) { return IsSigned(T.data(), (unsigned long)T.size(), K.c_str(), S.c_str()); };
		Check(Signed(Text, Key, Sig), "the script's signature is good");
		std::string Other = Text;
		Other[Other.find("4.5.0")] = '5';
		Check(!Signed(Other, Key, Sig), "another version is refused");
		std::string Bad = Sig;
		Bad[5] = Bad[5] == '0' ? '1' : '0';
		Check(!Signed(Text, Key, Bad), "a changed signature is refused");
		std::string BadKey = Key;
		BadKey[5] = BadKey[5] == '0' ? '1' : '0';
		Check(!Signed(Text, BadKey, Sig), "another key is refused");
		Check(!Signed(Text, "", Sig) && !Signed(Text, Key, "") && !Signed(Text, Key, std::string(128, '0')) && !Signed(Text, std::string(128, '0'), Sig), "no key, no signature, zeros: refused");
		return Failed ? 1 : 0;
	}
	wchar_t Temp[MAX_PATH], Self[MAX_PATH];
	GetTempPathW(MAX_PATH, Temp);
	GetModuleFileNameW(nullptr, Self, MAX_PATH);
	const std::wstring Folder = std::wstring(Temp) + L"osds-update-check-" + std::to_wstring(GetCurrentProcessId());
	Check(MakePlainFolder(Folder.c_str()), "makes its folder");
	Check(MakePlainFolder(Folder.c_str()), "and takes it when it is there");
	Check(CanWriteIn(Folder.c_str()), "can write in it");
	wchar_t Windows[MAX_PATH];
	GetWindowsDirectoryW(Windows, MAX_PATH);
	if (!IsRunAsAdmin()) Check(!CanWriteIn(Windows), "cannot write in the Windows folder");
	Check(FreeBytes(Folder.c_str()) > 0 && OnSameDrive(Folder.c_str(), Temp), "free space and drive");
	Check(!IsSecondCopyRunning(), "no second copy");

	const std::wstring Abc = Folder + L"\\abc.txt";
	Write(Abc, "abc");
	Check(PlainFileSize(Abc.c_str()) == 3 && PlainFileSize((Folder + L"\\none").c_str()) == -1, "file sizes");
	Check(HashOf(Abc) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 of abc (FIPS 180-2)");

	void* Locked = OpenLocked(Abc.c_str());
	Check(Locked != nullptr, "locks a plain file");
	Check(CreateFileW(Abc.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr) == INVALID_HANDLE_VALUE, "locked: nobody can write");
	Check(!DeleteFileW(Abc.c_str()), "locked: nobody can delete");
	Check(!MoveFileW(Abc.c_str(), (Folder + L"\\other").c_str()), "locked: nobody can rename");
	Check(!MoveFileW(Folder.c_str(), (Folder + L"-moved").c_str()), "locked: nor move its folder away");
	CloseLocked(Locked);
	CreateHardLinkW((Folder + L"\\second-name").c_str(), Abc.c_str(), nullptr);
	Check(OpenLocked(Abc.c_str()) == nullptr, "a file with a second name is refused");
	DeleteFileW((Folder + L"\\second-name").c_str());
	Check(OpenLocked(Folder.c_str()) == nullptr, "a folder is refused");

	{
		// Another program has the file open for writing for a second, as an antivirus or a sync tool can.
		const std::wstring Moved = Folder + L"\\moved.txt";
		const auto Hold = [&Abc] { return CreateFileW(Abc.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr); };
		HANDLE Held = Hold();
		Check(OpenLocked(Abc.c_str()) == nullptr, "a file that is open elsewhere is not locked at once");
		std::thread([&Held] { Sleep(1000); CloseHandle(Held); }).detach();
		Locked = OpenLockedSoon(Abc.c_str(), nullptr);
		Check(Locked != nullptr, "but as soon as it is free");
		CloseLocked(Locked);
		Held = Hold();
		std::thread([&Held] { Sleep(1000); CloseHandle(Held); }).detach();
		Check(RenameSoon(Abc.c_str(), Moved.c_str(), nullptr) && MoveFileW(Moved.c_str(), Abc.c_str()), "and so with its rename");
		Held = Hold();
		void* Stop = MakeStop();
		SetStop(Stop);
		const ULONGLONG Before = GetTickCount64();
		Check(!OpenLockedSoon(Abc.c_str(), Stop) && !RenameSoon(Abc.c_str(), Moved.c_str(), Stop) && GetTickCount64() - Before < 400, "the stop event ends both waits at once");
		FreeStop(Stop);
		CloseHandle(Held);
	}

	const std::wstring Program = Folder + L"\\child program.exe";
	CopyFileW(Self, Program.c_str(), FALSE);
	Locked = OpenLocked(Program.c_str());
	unsigned long Error = 0;
	Check(StartLocked(Locked, L"child \"C:\\A folder\\OSDS\"", Error), "starts the locked program");
	CloseLocked(Locked);
	Sleep(500);
	const HANDLE Swap = CreateFileW(Program.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
	Check(Swap == INVALID_HANDLE_VALUE && !MoveFileW(Program.c_str(), (Folder + L"\\moved.exe").c_str()), "the lock goes with it: no change and no rename while it runs, after we let go");
	Sleep(2000);
	Check(DeleteFileW(Program.c_str()) != 0, "and it can be deleted when it ended");
	Locked = OpenLocked(Abc.c_str());
	Check(!StartLocked(Locked, L"", Error) && Error == ERROR_BAD_EXE_FORMAT, "a file that is no program does not start");
	CloseLocked(Locked);

	std::atomic<long long> Have{ 0 };
	FFetch What;
	What.Agent = L"OSDS-update-check";
	What.Stop = MakeStop();
	What.Have = &Have;
	const std::wstring Sums = Folder + L"\\sums.txt";
	What.File = Sums.c_str();
	What.Size = 194;
	What.Split = &Split;
	What.Url = L"http://github.com/x";
	Check(Fetch(What) == EFetch::BadAddress, "http is refused");
	What.Url = L"https://example.org/x";
	Check(Fetch(What) == EFetch::BadAddress, "another host is refused");

	if (Count > 1 && wcscmp(Args[1], L"net") == 0)
	{
		const char* Known = "edcc9fc4892436e8fe2d6c054b211b11a138b6ce24c4a798beaa4fd6895bbeee"; // GitHub's digest of the file
		What.Url = L"https://github.com/simcruisegame/osds/releases/download/v4.3.0/OSDS-4.3.0-SHA256SUMS.txt";
		What.Split = &SplitNoRedirect;
		Check(Fetch(What) == EFetch::BadAddress, "a redirect that is not allowed is not followed");
		What.Split = &Split;
		Check(Fetch(What) == EFetch::Done && Have == 194 && HashOf(Sums) == Known, "downloads a small release file through GitHub's redirect");
		const HANDLE H = CreateFileW(Sums.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
		SetFilePointer(H, 100, nullptr, FILE_BEGIN);
		SetEndOfFile(H);
		CloseHandle(H);
		Check(Fetch(What) == EFetch::Done && HashOf(Sums) == Known, "goes on from byte 100");
		Write(Sums, std::string(300, 'x'));
		Check(Fetch(What) == EFetch::Done && HashOf(Sums) == Known, "a file that is too long starts again");
		DeleteFileW(Sums.c_str());
		What.Size = 195;
		Check(Fetch(What) == EFetch::BadAnswer, "a size that is not the announced one is refused");
		What.Size = 194;
		What.Url = L"https://github.com/simcruisegame/osds/releases/download/v4.3.0/no-such-file";
		Write(Sums, "part");
		Check(Fetch(What) == EFetch::Refused && PlainFileSize(Sums.c_str()) == 4, "a missing file is a no, and the bytes so far stay");
		DeleteFileW(Sums.c_str());
		What.Url = L"https://github.com/simcruisegame/osds/releases/download/v4.3.0/OSDS-4.3.0-SHA256SUMS.txt";
		SetStop(What.Stop);
		const ULONGLONG Before = GetTickCount64();
		Check(Fetch(What) == EFetch::Stopped && GetTickCount64() - Before < 1000, "the stop event ends it at once");
	}
	FreeStop(What.Stop);
	DeleteFileW(Sums.c_str());
	DeleteFileW(Abc.c_str());
	Check(RemoveDirectoryW(Folder.c_str()) != 0, "cleans up");
	printf("%s\n", Failed ? "UPDATE CHECK FAILED" : "UPDATE CHECK OK");
	return Failed ? 1 : 0;
}
