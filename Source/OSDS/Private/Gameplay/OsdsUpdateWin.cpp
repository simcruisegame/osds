// Copyright OSDS contributors. All Rights Reserved.

#include "OsdsUpdateWin.h"

#if defined(_WIN32)

#if defined(WITH_ENGINE)
#include "CoreMinimal.h"
#include "Windows/WindowsHWrapper.h"
#include "Windows/AllowWindowsPlatformTypes.h"
#define OSDS_SYSTEM_INCLUDES_START THIRD_PARTY_INCLUDES_START
#define OSDS_SYSTEM_INCLUDES_END THIRD_PARTY_INCLUDES_END
#else
#define OSDS_SYSTEM_INCLUDES_START
#define OSDS_SYSTEM_INCLUDES_END
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

OSDS_SYSTEM_INCLUDES_START
#include <winhttp.h>
#include <bcrypt.h>
#include <tlhelp32.h>
OSDS_SYSTEM_INCLUDES_END
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <memory>
#include <string>

namespace OsdsUpdateWin
{
	namespace
	{
		constexpr DWORD ReadBytes = 256 * 1024;
		constexpr DWORD HashBytes = 1024 * 1024;
		constexpr int MaxHops = 5;
		/** Longer than WinHTTP's own limits below: only for an answer that never comes. */
		constexpr DWORD WaitMs = 60000;

		/** One request's messages from WinHTTP's threads. */
		struct FSignal
		{
			HANDLE Happened = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
			HANDLE Closed = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
			std::atomic<DWORD> Error{ 0 };
			std::atomic<DWORD> Read{ 0 };

			~FSignal()
			{
				::CloseHandle(Happened);
				::CloseHandle(Closed);
			}
		};

		void CALLBACK OnStatus(HINTERNET, DWORD_PTR Context, DWORD Status, LPVOID Info, DWORD InfoLength)
		{
			FSignal* Signal = reinterpret_cast<FSignal*>(Context);
			if (!Signal) return;
			switch (Status)
			{
			case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
			case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
				::SetEvent(Signal->Happened);
				break;
			case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
				Signal->Read = InfoLength;
				::SetEvent(Signal->Happened);
				break;
			case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
				Signal->Error = static_cast<const WINHTTP_ASYNC_RESULT*>(Info)->dwError;
				::SetEvent(Signal->Happened);
				break;
			case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
				// The last message there is: nothing touches Signal after it.
				::SetEvent(Signal->Closed);
				break;
			default: break;
			}
		}

		/** A connection and its one request. The request is closed, and WinHTTP is done with it, before this goes. */
		struct FRequest
		{
			// First, so that they go last: WinHTTP writes to both until the request is closed.
			FSignal Signal;
			std::unique_ptr<BYTE[]> Buffer{ new BYTE[ReadBytes] };
			HINTERNET Connection = nullptr;
			HINTERNET Request = nullptr;
			bool bSignals = false;

			~FRequest()
			{
				if (Request)
				{
					::WinHttpCloseHandle(Request);
					if (bSignals) ::WaitForSingleObject(Signal.Closed, INFINITE);
				}
				if (Connection) ::WinHttpCloseHandle(Connection);
			}
		};

		enum class EWait { Ready, Stopped, Broken };

		EWait WaitFor(FSignal& Signal, HANDLE Stop)
		{
			const HANDLE Both[2] = { Stop, Signal.Happened };
			switch (::WaitForMultipleObjects(2, Both, FALSE, WaitMs))
			{
			case WAIT_OBJECT_0: return EWait::Stopped;
			case WAIT_OBJECT_0 + 1: return Signal.Error == 0 ? EWait::Ready : EWait::Broken;
			default: return EWait::Broken;
			}
		}

		std::wstring Header(HINTERNET Request, DWORD Which)
		{
			wchar_t Text[4096];
			DWORD Bytes = sizeof(Text) - sizeof(wchar_t);
			if (!::WinHttpQueryHeaders(Request, Which, WINHTTP_HEADER_NAME_BY_INDEX, Text, &Bytes, WINHTTP_NO_HEADER_INDEX)) return std::wstring();
			return std::wstring(Text, Bytes / sizeof(wchar_t));
		}

		/** A file, not a link to one, and with no second name somewhere else. */
		bool IsPlain(HANDLE File)
		{
			BY_HANDLE_FILE_INFORMATION Info;
			return ::GetFileInformationByHandle(File, &Info) && !(Info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) && Info.nNumberOfLinks == 1;
		}

		bool CutAt(HANDLE File, long long At)
		{
			LARGE_INTEGER Where;
			Where.QuadPart = At;
			return ::SetFilePointerEx(File, Where, nullptr, FILE_BEGIN) && ::SetEndOfFile(File);
		}

		/** One try: the address, its redirects, and the bytes. */
		EFetch FetchInto(const FFetch& What, HINTERNET Session, HANDLE File, long long From)
		{
			std::wstring Url = What.Url;
			for (int Hop = 0; Hop <= MaxHops; ++Hop)
			{
				wchar_t Host[256] = {};
				const wchar_t* Path = nullptr;
				if (!What.Split(Url.c_str(), Hop == 0, Host, 256, &Path)) return EFetch::BadAddress;

				FRequest R;
				R.Connection = ::WinHttpConnect(Session, Host, INTERNET_DEFAULT_HTTPS_PORT, 0);
				if (!R.Connection) return EFetch::Broken;
				R.Request = ::WinHttpOpenRequest(R.Connection, L"GET", Path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
				if (!R.Request) return EFetch::Broken;
				// No redirect that we have not looked at, no cookies, no Windows sign-in sent to anybody.
				DWORD Off = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
				DWORD_PTR Context = reinterpret_cast<DWORD_PTR>(&R.Signal);
				if (!::WinHttpSetOption(R.Request, WINHTTP_OPTION_DISABLE_FEATURE, &Off, sizeof(Off))
					|| !::WinHttpSetOption(R.Request, WINHTTP_OPTION_CONTEXT_VALUE, &Context, sizeof(Context))) return EFetch::Broken;
				if (::WinHttpSetStatusCallback(R.Request, &OnStatus, WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0) == WINHTTP_INVALID_STATUS_CALLBACK) return EFetch::Broken;
				R.bSignals = true;

				std::wstring Range;
				if (From > 0) Range = L"Range: bytes=" + std::to_wstring(From) + L"-";
				if (!::WinHttpSendRequest(R.Request, Range.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : Range.c_str(), Range.empty() ? 0 : static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, Context)) return EFetch::Broken;
				EWait Wait = WaitFor(R.Signal, What.Stop);
				if (Wait == EWait::Ready && !::WinHttpReceiveResponse(R.Request, nullptr)) Wait = EWait::Broken;
				if (Wait == EWait::Ready) Wait = WaitFor(R.Signal, What.Stop);
				if (Wait != EWait::Ready) return Wait == EWait::Stopped ? EFetch::Stopped : EFetch::Broken;

				DWORD Code = 0, CodeBytes = sizeof(Code);
				if (!::WinHttpQueryHeaders(R.Request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &Code, &CodeBytes, WINHTTP_NO_HEADER_INDEX)) return EFetch::Broken;
				if (Code == 301 || Code == 302 || Code == 303 || Code == 307 || Code == 308)
				{
					Url = Header(R.Request, WINHTTP_QUERY_LOCATION);
					continue;
				}
				if (Code == 206 && From > 0)
				{
					// "bytes 1000-1999/2000": the rest of this very file.
					if (Header(R.Request, WINHTTP_QUERY_CONTENT_RANGE) != L"bytes " + std::to_wstring(From) + L"-" + std::to_wstring(What.Size - 1) + L"/" + std::to_wstring(What.Size)) return EFetch::BadAnswer;
				}
				else if (Code == 200)
				{
					// The whole file, asked for or not.
					From = 0;
					const std::wstring Length = Header(R.Request, WINHTTP_QUERY_CONTENT_LENGTH);
					if (!Length.empty() && Length != std::to_wstring(What.Size)) return EFetch::BadAnswer;
				}
				// 416: the server's file ends before the bytes we have.
				else if (Code == 416 && From > 0) return EFetch::BadAnswer;
				else return Code == 408 || Code == 429 || Code >= 500 ? EFetch::Broken : EFetch::Refused;

				if (!CutAt(File, From)) return EFetch::NoFile;
				long long Have = From;
				*What.Have = Have;
				while (true)
				{
					if (!::WinHttpReadData(R.Request, R.Buffer.get(), ReadBytes, nullptr)) return EFetch::Broken;
					Wait = WaitFor(R.Signal, What.Stop);
					if (Wait != EWait::Ready) return Wait == EWait::Stopped ? EFetch::Stopped : EFetch::Broken;
					const DWORD Got = R.Signal.Read;
					if (Got == 0) break;
					if (Have + Got > What.Size) return EFetch::BadAnswer;
					DWORD Put = 0;
					if (!::WriteFile(File, R.Buffer.get(), Got, &Put, nullptr) || Put != Got)
					{
						const DWORD Error = ::GetLastError();
						return Error == ERROR_DISK_FULL || Error == ERROR_HANDLE_DISK_FULL ? EFetch::DiskFull : EFetch::NoFile;
					}
					Have += Got;
					*What.Have = Have;
				}
				return Have == What.Size ? EFetch::Done : EFetch::Broken;
			}
			return EFetch::BadAddress;
		}
	}

	EFetch Fetch(const FFetch& What)
	{
		if (!What.Url || !What.File || !What.Split || !What.Stop || !What.Have || What.Size <= 0) return EFetch::BadAnswer;
		// Others may read it, nobody else may write it: a second copy of the game stops here.
		const HANDLE File = ::CreateFileW(What.File, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
		if (File == INVALID_HANDLE_VALUE) return EFetch::NoFile;
		EFetch Result = EFetch::NoFile;
		LARGE_INTEGER Now;
		if (IsPlain(File) && ::GetFileSizeEx(File, &Now))
		{
			const long long From = Now.QuadPart > What.Size ? 0 : Now.QuadPart;
			*What.Have = From;
			if (From == What.Size) Result = EFetch::Done;
			else if (const HINTERNET Session = ::WinHttpOpen(What.Agent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC))
			{
				DWORD Tls = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
				if (!::WinHttpSetOption(Session, WINHTTP_OPTION_SECURE_PROTOCOLS, &Tls, sizeof(Tls)))
				{
					// A Windows 10 that does not know TLS 1.3.
					Tls = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
					::WinHttpSetOption(Session, WINHTTP_OPTION_SECURE_PROTOCOLS, &Tls, sizeof(Tls));
				}
				::WinHttpSetTimeouts(Session, 15000, 15000, 30000, 30000);
				Result = FetchInto(What, Session, File, From);
				::WinHttpCloseHandle(Session);
			}
			else Result = EFetch::Broken;
			if (Result == EFetch::Done && !::FlushFileBuffers(File)) Result = EFetch::DiskFull;
		}
		::CloseHandle(File);
		return Result;
	}

	void* MakeStop() { return ::CreateEventW(nullptr, TRUE, FALSE, nullptr); }
	void SetStop(void* Stop) { if (Stop) ::SetEvent(Stop); }
	void FreeStop(void* Stop) { if (Stop) ::CloseHandle(Stop); }

	void* OpenLocked(const wchar_t* File)
	{
		const HANDLE Handle = ::CreateFileW(File, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
		if (Handle == INVALID_HANDLE_VALUE) return nullptr;
		if (IsPlain(Handle)) return Handle;
		::CloseHandle(Handle);
		return nullptr;
	}

	namespace
	{
		constexpr int SoonTries = 10;
		constexpr DWORD SoonMs = 500;
		/** False: stopped. */
		bool WaitSoon(void* Stop)
		{
			if (Stop) return ::WaitForSingleObject(Stop, SoonMs) != WAIT_OBJECT_0;
			::Sleep(SoonMs);
			return true;
		}
	}

	void* OpenLockedSoon(const wchar_t* File, void* Stop)
	{
		for (int Try = 1;; ++Try)
		{
			if (void* Locked = OpenLocked(File)) return Locked;
			if (Try == SoonTries || !WaitSoon(Stop)) return nullptr;
		}
	}

	bool RenameSoon(const wchar_t* From, const wchar_t* To, void* Stop)
	{
		for (int Try = 1;; ++Try)
		{
			if (::MoveFileExW(From, To, 0)) return true;
			if (Try == SoonTries || !WaitSoon(Stop)) return false;
		}
	}

	void CloseLocked(void* Locked) { if (Locked) ::CloseHandle(Locked); }

	bool Hash(void* Locked, void* Stop, std::atomic<long long>* Done, char (&OutHex)[65])
	{
		OutHex[0] = 0;
		LARGE_INTEGER Start;
		Start.QuadPart = 0;
		if (!Locked || !::SetFilePointerEx(Locked, Start, nullptr, FILE_BEGIN)) return false;
		BCRYPT_ALG_HANDLE Algorithm = nullptr;
		BCRYPT_HASH_HANDLE Sum = nullptr;
		bool bGood = BCRYPT_SUCCESS(::BCryptOpenAlgorithmProvider(&Algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0))
			&& BCRYPT_SUCCESS(::BCryptCreateHash(Algorithm, &Sum, nullptr, 0, nullptr, 0, 0));
		const std::unique_ptr<BYTE[]> Buffer(new BYTE[HashBytes]);
		long long Read = 0;
		while (bGood)
		{
			DWORD Got = 0;
			bGood = (!Stop || ::WaitForSingleObject(Stop, 0) != WAIT_OBJECT_0) && ::ReadFile(Locked, Buffer.get(), HashBytes, &Got, nullptr);
			if (!bGood || Got == 0) break;
			bGood = BCRYPT_SUCCESS(::BCryptHashData(Sum, Buffer.get(), Got, 0));
			Read += Got;
			if (Done) *Done = Read;
		}
		BYTE Digest[32] = {};
		bGood = bGood && BCRYPT_SUCCESS(::BCryptFinishHash(Sum, Digest, sizeof(Digest), 0));
		if (Sum) ::BCryptDestroyHash(Sum);
		if (Algorithm) ::BCryptCloseAlgorithmProvider(Algorithm, 0);
		if (!bGood) return false;
		static const char Digits[] = "0123456789abcdef";
		for (int i = 0; i < 32; ++i)
		{
			OutHex[2 * i] = Digits[Digest[i] >> 4];
			OutHex[2 * i + 1] = Digits[Digest[i] & 15];
		}
		OutHex[64] = 0;
		return true;
	}

	namespace
	{
		bool FromHex(const char* Hex, BYTE (&Out)[64])
		{
			if (!Hex || strlen(Hex) != 128) return false;
			for (int i = 0; i < 128; ++i)
			{
				const char C = Hex[i];
				const int Value = C >= '0' && C <= '9' ? C - '0' : C >= 'a' && C <= 'f' ? C - 'a' + 10 : -1;
				if (Value < 0) return false;
				Out[i / 2] = static_cast<BYTE>(i % 2 ? Out[i / 2] | Value : Value << 4);
			}
			return true;
		}
	}

	bool IsSigned(const char* Text, unsigned long Length, const char* KeyHex, const char* SignatureHex)
	{
		struct
		{
			BCRYPT_ECCKEY_BLOB Head;
			BYTE Point[64];
		} Blob = {};
		BYTE Signature[64], Digest[32];
		if (!Text || !FromHex(KeyHex, Blob.Point) || !FromHex(SignatureHex, Signature)) return false;
		Blob.Head.dwMagic = BCRYPT_ECDSA_PUBLIC_P256_MAGIC;
		Blob.Head.cbKey = 32;
		BCRYPT_ALG_HANDLE Sha = nullptr, Ecdsa = nullptr;
		BCRYPT_HASH_HANDLE Sum = nullptr;
		BCRYPT_KEY_HANDLE Key = nullptr;
		const bool bGood = BCRYPT_SUCCESS(::BCryptOpenAlgorithmProvider(&Sha, BCRYPT_SHA256_ALGORITHM, nullptr, 0))
			&& BCRYPT_SUCCESS(::BCryptCreateHash(Sha, &Sum, nullptr, 0, nullptr, 0, 0))
			&& BCRYPT_SUCCESS(::BCryptHashData(Sum, reinterpret_cast<PUCHAR>(const_cast<char*>(Text)), Length, 0))
			&& BCRYPT_SUCCESS(::BCryptFinishHash(Sum, Digest, sizeof(Digest), 0))
			&& BCRYPT_SUCCESS(::BCryptOpenAlgorithmProvider(&Ecdsa, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0))
			&& BCRYPT_SUCCESS(::BCryptImportKeyPair(Ecdsa, nullptr, BCRYPT_ECCPUBLIC_BLOB, &Key, reinterpret_cast<PUCHAR>(&Blob), sizeof(Blob), 0))
			&& ::BCryptVerifySignature(Key, nullptr, Digest, sizeof(Digest), Signature, sizeof(Signature), 0) == 0;
		if (Key) ::BCryptDestroyKey(Key);
		if (Sum) ::BCryptDestroyHash(Sum);
		if (Ecdsa) ::BCryptCloseAlgorithmProvider(Ecdsa, 0);
		if (Sha) ::BCryptCloseAlgorithmProvider(Sha, 0);
		return bGood;
	}

	bool StartLocked(void* Locked, const wchar_t* Arguments, unsigned long& OutError)
	{
		OutError = ERROR_INVALID_PARAMETER;
		wchar_t Name[2048];
		const DWORD Length = Locked ? ::GetFinalPathNameByHandleW(Locked, Name, 2048, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS) : 0;
		// "\\?\C:\...": a drive of this PC, never a network folder ("\\?\UNC\...").
		if (Length < 8 || Length >= 2048 || wcsncmp(Name, L"\\\\?\\", 4) != 0 || Name[5] != L':') return false;
		const std::wstring Program(Name + 4);
		std::wstring Line = L"\"" + Program + L"\" " + Arguments;
		if (Program.size() >= MAX_PATH || Line.size() >= 32000) return false;
		wchar_t Folder[MAX_PATH];
		if (!::GetSystemDirectoryW(Folder, MAX_PATH)) return false;

		HANDLE Shared = nullptr;
		if (!::DuplicateHandle(::GetCurrentProcess(), Locked, ::GetCurrentProcess(), &Shared, 0, TRUE, DUPLICATE_SAME_ACCESS))
		{
			OutError = ::GetLastError();
			return false;
		}
		// Only this one handle goes to the new program, none of the game's others.
		SIZE_T Bytes = 0;
		::InitializeProcThreadAttributeList(nullptr, 1, 0, &Bytes);
		const std::unique_ptr<BYTE[]> Memory(new BYTE[Bytes]);
		STARTUPINFOEXW Start = {};
		Start.StartupInfo.cb = sizeof(Start);
		Start.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(Memory.get());
		bool bStarted = false;
		if (::InitializeProcThreadAttributeList(Start.lpAttributeList, 1, 0, &Bytes))
		{
			PROCESS_INFORMATION Process = {};
			bStarted = ::UpdateProcThreadAttribute(Start.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &Shared, sizeof(Shared), nullptr, nullptr)
				&& ::CreateProcessW(Program.c_str(), &Line[0], nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT, nullptr, Folder, &Start.StartupInfo, &Process);
			OutError = bStarted ? 0 : ::GetLastError();
			if (bStarted)
			{
				::CloseHandle(Process.hThread);
				::CloseHandle(Process.hProcess);
			}
			::DeleteProcThreadAttributeList(Start.lpAttributeList);
		}
		else OutError = ::GetLastError();
		::CloseHandle(Shared);
		return bStarted;
	}

	long long PlainFileSize(const wchar_t* File)
	{
		WIN32_FILE_ATTRIBUTE_DATA Data;
		if (!::GetFileAttributesExW(File, GetFileExInfoStandard, &Data) || (Data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) return -1;
		return (static_cast<long long>(Data.nFileSizeHigh) << 32) | Data.nFileSizeLow;
	}

	bool MakePlainFolder(const wchar_t* Folder)
	{
		::CreateDirectoryW(Folder, nullptr);
		const DWORD Is = ::GetFileAttributesW(Folder);
		return Is != INVALID_FILE_ATTRIBUTES && (Is & FILE_ATTRIBUTE_DIRECTORY) && !(Is & FILE_ATTRIBUTE_REPARSE_POINT);
	}

	bool CanWriteIn(const wchar_t* Folder)
	{
		const std::wstring Name = std::wstring(Folder) + L"\\osds-write-test-" + std::to_wstring(::GetCurrentProcessId()) + L".tmp";
		const HANDLE File = ::CreateFileW(Name.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
		if (File == INVALID_HANDLE_VALUE) return false;
		::CloseHandle(File);
		return true;
	}

	long long FreeBytes(const wchar_t* Folder)
	{
		ULARGE_INTEGER Free;
		return ::GetDiskFreeSpaceExW(Folder, &Free, nullptr, nullptr) ? static_cast<long long>(Free.QuadPart) : -1;
	}

	bool OnSameDrive(const wchar_t* A, const wchar_t* B)
	{
		wchar_t RootA[MAX_PATH], RootB[MAX_PATH];
		return ::GetVolumePathNameW(A, RootA, MAX_PATH) && ::GetVolumePathNameW(B, RootB, MAX_PATH) && _wcsicmp(RootA, RootB) == 0;
	}

	bool IsSecondCopyRunning()
	{
		const DWORD Me = ::GetCurrentProcessId();
		wchar_t Mine[2048];
		DWORD MineLength = 2048;
		if (!::QueryFullProcessImageNameW(::GetCurrentProcess(), 0, Mine, &MineLength)) return false;
		const wchar_t* Slash = wcsrchr(Mine, L'\\');
		const wchar_t* Name = Slash ? Slash + 1 : Mine;
		const HANDLE List = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
		if (List == INVALID_HANDLE_VALUE) return false;
		bool bFound = false;
		PROCESSENTRY32W Entry = {};
		Entry.dwSize = sizeof(Entry);
		for (BOOL bMore = ::Process32FirstW(List, &Entry); bMore && !bFound; bMore = ::Process32NextW(List, &Entry))
		{
			if (Entry.th32ProcessID == Me || _wcsicmp(Entry.szExeFile, Name) != 0) continue;
			if (const HANDLE Other = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Entry.th32ProcessID))
			{
				wchar_t Theirs[2048];
				DWORD TheirsLength = 2048;
				bFound = ::QueryFullProcessImageNameW(Other, 0, Theirs, &TheirsLength) && _wcsicmp(Mine, Theirs) == 0;
				::CloseHandle(Other);
			}
		}
		::CloseHandle(List);
		return bFound;
	}

	bool IsRunAsAdmin()
	{
		HANDLE Token = nullptr;
		if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &Token)) return false;
		TOKEN_ELEVATION_TYPE Type = TokenElevationTypeDefault;
		DWORD Bytes = 0;
		const bool bGot = ::GetTokenInformation(Token, TokenElevationType, &Type, sizeof(Type), &Bytes) != 0;
		::CloseHandle(Token);
		return bGot && Type == TokenElevationTypeFull;
	}

	bool InstalledFolder(const wchar_t* UninstallKey, bool bAllUsers, wchar_t* Out, int OutLen)
	{
		const std::wstring Key = std::wstring(L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\") + UninstallKey;
		DWORD Bytes = static_cast<DWORD>(OutLen) * sizeof(wchar_t);
		Out[0] = 0;
		return ::RegGetValueW(bAllUsers ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER, Key.c_str(), L"InstallLocation", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, Out, &Bytes) == ERROR_SUCCESS && Out[0] != 0;
	}

	unsigned long ThisProcess() { return ::GetCurrentProcessId(); }
}

#if defined(WITH_ENGINE)
#include "Windows/HideWindowsPlatformTypes.h"
#endif

#endif
