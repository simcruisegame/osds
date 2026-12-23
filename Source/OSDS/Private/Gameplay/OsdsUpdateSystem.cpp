// Copyright OSDS contributors. All Rights Reserved.

// The update's work on this PC: the files, the threads and the Windows calls (OsdsUpdateWin).

#include "Gameplay/OsdsUpdate.h"

#include "OsdsUpdateKey.h"
#include "OsdsUpdateWin.h"

#include "Async/Async.h"
#include "Atlas/OsdsUserAgent.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

#include <atomic>

bool IsOsdsLightInstall()
{
	// The files as they lie on the disk, not as the pak files show them.
	TArray<FString> Paks;
	IPlatformFile::GetPlatformPhysical().FindFiles(Paks, *(FPaths::ProjectContentDir() / TEXT("Paks")), nullptr);
	return Paks.Num() > 0 && !Paks.ContainsByPredicate([](const FString& Name) { return FPaths::GetCleanFilename(Name).StartsWith(TEXT("pakchunk1-")); });
}

#if PLATFORM_WINDOWS

namespace
{
	/** The installer's entry in Windows (packaging/windows/osds.iss, AppId). */
	const TCHAR* UninstallKey = TEXT("{6E2B8B53-4C0F-4D63-9A4B-5C1D2F0E7A91}_is1");

	/** The rule of the addresses, as the download thread asks it. */
	bool SplitForFetch(const wchar_t* Url, bool bFirst, wchar_t* OutHost, int HostLen, const wchar_t** OutPath)
	{
		FStringView Host, Path;
		if (!OsdsUpdate::SplitAllowed(FStringView(Url), bFirst, Host, Path) || Host.Len() >= HostLen) return false;
		FMemory::Memcpy(OutHost, Host.GetData(), Host.Len() * sizeof(wchar_t));
		OutHost[Host.Len()] = 0;
		*OutPath = Path.GetData();  // to the end of Url
		return true;
	}

	class FWindowsUpdateSystem final : public IOsdsUpdateSystem
	{
	public:
		FWindowsUpdateSystem()
		{
			Root = FPaths::ConvertRelativePathToFull(FPaths::RootDir());
			// %LOCALAPPDATA%\OSDS\Saved\Update: only this user (and Windows) can write there, whatever the command
			// line says about the Saved folder, and the uninstaller clears it with the other caches.
			Base = FPaths::ConvertRelativePathToFull(FString(FPlatformProcess::UserSettingsDir()) / TEXT("OSDS"));
			Folder = Base / TEXT("Saved") / TEXT("Update");
			PartFile = Native(Folder / TEXT("OSDS-update-setup.part"));
			SetupFile = Native(Folder / TEXT("OSDS-update-setup.exe"));
			NoteFile = Native(Folder / TEXT("OSDS-update.json"));
		}
		virtual ~FWindowsUpdateSystem() override { Stop(); }

		virtual FOsdsInstallFacts Facts() override
		{
			FOsdsInstallFacts F;
			F.bEditor = !UE_BUILD_SHIPPING || GIsEditor;
			F.Folder = Root;
			TCHAR Text[1024];
			if (OsdsUpdateWin::InstalledFolder(UninstallKey, false, Text, UE_ARRAY_COUNT(Text))) F.PerUserFolder = Text;
			if (OsdsUpdateWin::InstalledFolder(UninstallKey, true, Text, UE_ARRAY_COUNT(Text))) F.AllUsersFolder = Text;
			F.bRunAsAdmin = OsdsUpdateWin::IsRunAsAdmin();
			F.bSecondCopy = OsdsUpdateWin::IsSecondCopyRunning();
			F.bCanWrite = OsdsUpdateWin::CanWriteIn(*Native(Root));
			return F;
		}

		virtual int64 FreeBytes(bool bWhereGameIs) override { return OsdsUpdateWin::FreeBytes(*Native(bWhereGameIs ? Root : FString(FPlatformProcess::UserSettingsDir()))); }
		virtual bool IsOneDrive() override { return OsdsUpdateWin::OnSameDrive(*Native(Root), *Native(FPlatformProcess::UserSettingsDir())); }

		virtual bool IsSigned(const FOsdsRelease& Release) override
		{
			const FTCHARToUTF8 Text(*OsdsUpdate::SignedText(Release)), Signature(*Release.Signature);
			return OsdsUpdateWin::IsSigned(Text.Get(), static_cast<unsigned long>(Text.Length()), OsdsUpdateKeyHex, Signature.Get());
		}

		virtual bool ReadNote(FOsdsUpdateNote& Out) override
		{
			FString Json;
			const long long Size = OsdsUpdateWin::PlainFileSize(*NoteFile);
			return Size > 0 && Size < 4096 && FFileHelper::LoadFileToString(Json, *NoteFile) && OsdsUpdate::NoteFromJson(Json, Out);
		}
		virtual bool WriteNote(const FOsdsUpdateNote& Note) override
		{
			return MakeFolder() && FFileHelper::SaveStringToFile(OsdsUpdate::NoteToJson(Note), *NoteFile, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
		}

		virtual int64 SavedBytes() override
		{
			return FMath::Max<int64>(0, FMath::Max(OsdsUpdateWin::PlainFileSize(*SetupFile), OsdsUpdateWin::PlainFileSize(*PartFile)));
		}

		virtual bool DeleteFiles() override
		{
			Stop();
			IPlatformFile& Disk = IPlatformFile::GetPlatformPhysical();
			bool bGone = true;
			for (const FString& File : { PartFile, SetupFile, NoteFile })
			{
				if (Disk.FileExists(*File) && !Disk.DeleteFile(*File)) bGone = false;
			}
			// Only when nothing else is in it.
			if (bGone) Disk.DeleteDirectory(*Folder);
			return bGone;
		}

		virtual void StartDownload(const FString& Url, int64 Size) override
		{
			Begin([Url, Size, bFolder = MakeFolder(), Part = PartFile, Setup = SetupFile, Agent = FString(OsdsUserAgent::Get())](FJob& Job)
			{
				IPlatformFile& Disk = IPlatformFile::GetPlatformPhysical();
				if (!bFolder) return EResult::NoFile;
				if (OsdsUpdateWin::PlainFileSize(*Setup) == Size)
				{
					Job.Bytes = Size;
					return EResult::Good;
				}
				if (Disk.FileExists(*Setup) && !Disk.DeleteFile(*Setup)) return EResult::NoFile;
				OsdsUpdateWin::FFetch What;
				What.Url = *Url;
				What.File = *Part;
				What.Agent = *Agent;
				What.Size = Size;
				What.Split = &SplitForFetch;
				What.Stop = Job.StopEvent;
				What.Have = &Job.Bytes;
				switch (OsdsUpdateWin::Fetch(What))
				{
				case OsdsUpdateWin::EFetch::Done: return OsdsUpdateWin::RenameSoon(*Part, *Setup, Job.StopEvent) ? EResult::Good : EResult::InUse;
				case OsdsUpdateWin::EFetch::BadAddress: return EResult::BadAddress;
				case OsdsUpdateWin::EFetch::Refused: return EResult::Refused;
				case OsdsUpdateWin::EFetch::BadAnswer: return EResult::BadAnswer;
				case OsdsUpdateWin::EFetch::DiskFull: return EResult::DiskFull;
				case OsdsUpdateWin::EFetch::NoFile: return EResult::NoFile;
				default: return EResult::Broken;
				}
			});
		}

		virtual void StartHash() override
		{
			Begin([Setup = SetupFile](FJob& Job)
			{
				// Locked first, read after: what is read here is what starts later.
				Job.Locked = OsdsUpdateWin::OpenLockedSoon(*Setup, Job.StopEvent);
				char Hex[65];
				if (!Job.Locked || !OsdsUpdateWin::Hash(Job.Locked, Job.StopEvent, &Job.Bytes, Hex)) return EResult::InUse;
				Job.Sha256 = FString(ANSI_TO_TCHAR(Hex));
				return EResult::Good;
			});
		}

		virtual FWork Work() override
		{
			FWork Out;
			if (!Now.IsValid()) return Out;
			Out.bBusy = !Now->bDone;
			Out.Bytes = Now->Bytes;
			if (!Out.bBusy)
			{
				Out.Result = Now->Result;
				Out.Sha256 = Now->Sha256;
			}
			return Out;
		}

		virtual void Stop() override
		{
			if (!Now.IsValid()) return;
			OsdsUpdateWin::SetStop(Now->StopEvent);
			// It looks at the event between two short steps, and a wait for the network ends with it.
			if (Thread.IsValid()) Thread.Wait();
			Thread = TFuture<void>();
			Now.Reset();
		}

		virtual bool StartSetup() override
		{
			const FString Arguments = OsdsUpdate::SetupArguments(Root, OsdsUpdateWin::ThisProcess());
			if (!Now.IsValid() || !Now->bDone || !Now->Locked || Arguments.IsEmpty()) return false;
			unsigned long Error = 0;
			const bool bStarted = OsdsUpdateWin::StartLocked(Now->Locked, *Arguments, Error);
			if (!bStarted) UE_LOG(LogTemp, Display, TEXT("Update: the setup did not start, Windows error %u"), static_cast<uint32>(Error));
			return bStarted;
		}

	private:
		struct FJob
		{
			void* StopEvent = OsdsUpdateWin::MakeStop();
			/** The checked file, held until the job goes. */
			void* Locked = nullptr;
			std::atomic<long long> Bytes{ 0 };
			std::atomic<bool> bDone{ false };
			/** Written before bDone. */
			EResult Result = EResult::Broken;
			FString Sha256;

			~FJob()
			{
				OsdsUpdateWin::CloseLocked(Locked);
				OsdsUpdateWin::FreeStop(StopEvent);
			}
		};

		static FString Native(const FString& Path)
		{
			FString Out = Path.Replace(TEXT("/"), TEXT("\\"));
			while (Out.Len() > 3 && Out.EndsWith(TEXT("\\"))) Out.LeftChopInline(1);
			return Out;
		}

		bool MakeFolder() const
		{
			for (const FString& One : { Base, Base / TEXT("Saved"), Folder }) if (!OsdsUpdateWin::MakePlainFolder(*Native(One))) return false;
			return true;
		}

		void Begin(TUniqueFunction<EResult(FJob&)> Do)
		{
			Stop();
			Now = MakeShared<FJob, ESPMode::ThreadSafe>();
			Thread = AsyncThread([Job = Now, Do = MoveTemp(Do)]() mutable
			{
				Job->Result = Do(*Job);
				Job->bDone = true;
				// The thread's own object can live on for a moment: it must not hold the lock.
				Job.Reset();
			}, 0, TPri_BelowNormal);
		}

		FString Root, Base, Folder, PartFile, SetupFile, NoteFile;
		TSharedPtr<FJob, ESPMode::ThreadSafe> Now;
		TFuture<void> Thread;
	};
}

TUniquePtr<IOsdsUpdateSystem> MakeOsdsUpdateSystem()
{
	return MakeUnique<FWindowsUpdateSystem>();
}

#else

namespace
{
	/** No installer of ours on this system: the menu opens the release page. */
	class FNoUpdateSystem final : public IOsdsUpdateSystem
	{
	public:
		virtual FOsdsInstallFacts Facts() override { FOsdsInstallFacts F; F.bWindows = false; return F; }
		virtual int64 FreeBytes(bool) override { return -1; }
		virtual bool IsOneDrive() override { return true; }
		virtual bool IsSigned(const FOsdsRelease&) override { return false; }
		virtual bool ReadNote(FOsdsUpdateNote&) override { return false; }
		virtual bool WriteNote(const FOsdsUpdateNote&) override { return false; }
		virtual int64 SavedBytes() override { return 0; }
		virtual bool DeleteFiles() override { return true; }
		virtual void StartDownload(const FString&, int64) override {}
		virtual void StartHash() override {}
		virtual FWork Work() override { FWork W; W.Result = EResult::NoFile; return W; }
		virtual void Stop() override {}
		virtual bool StartSetup() override { return false; }
	};
}

TUniquePtr<IOsdsUpdateSystem> MakeOsdsUpdateSystem()
{
	return MakeUnique<FNoUpdateSystem>();
}

#endif
