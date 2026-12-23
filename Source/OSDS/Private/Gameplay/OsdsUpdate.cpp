// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsUpdate.h"

#include "Dom/JsonObject.h"
#include "Gameplay/OsdsVersionCheck.h"
#include "HAL/IConsoleManager.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "String/Find.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsUpdate, Log, All);

static TAutoConsoleVariable<int32> CVarUpdateInGame(
	TEXT("osds.Update.InGame"), 1,
	TEXT("1: the menu can download, check and install a new version when the player asks for it. 0: it only opens the release page."),
	ECVF_Default);

namespace
{
	/** More than any setup of ours (4.3.0: 1.8 GB); a larger number in the answer is a mistake. */
	constexpr int64 MaxSetupBytes = 16LL * 1000 * 1000 * 1000;
	constexpr int64 SpareBytes = 256LL * 1000 * 1000;
	const TCHAR* InUseText = TEXT("Another program, such as an antivirus, has the download open. Wait a moment, then try again. The download is kept.");
	const TCHAR* DownloadRoot = TEXT("https://github.com/simcruisegame/osds/releases/download/");

	bool IsSha256(const FString& Text)
	{
		if (Text.Len() != 64) return false;
		for (const TCHAR C : Text) if (!((C >= TEXT('0') && C <= TEXT('9')) || (C >= TEXT('a') && C <= TEXT('f')))) return false;
		return true;
	}

	/** The signature for one file in the release's text: "<!-- osds-update-signature <file name> <128 hex digits> -->". */
	FString FindSignature(const FString& Body, const FString& Name)
	{
		const FString Mark = FString(TEXT("<!-- osds-update-signature ")) + Name + TEXT(" ");
		const int32 At = Body.Find(Mark, ESearchCase::CaseSensitive);
		const FString Hex = At == INDEX_NONE ? FString() : Body.Mid(At + Mark.Len(), 128);
		return Hex.Len() == 128 && IsSha256(Hex.Left(64)) && IsSha256(Hex.Right(64)) ? Hex : FString();
	}

	/** Without Markdown's signs and with nothing a screen cannot show in one line. */
	FString PlainText(const FString& Markdown)
	{
		FString Out;
		bool bAddress = false;
		for (int32 i = 0; i < Markdown.Len(); ++i)
		{
			const TCHAR C = Markdown[i];
			// "[words](address)": the words.
			if (C == TEXT(']') && i + 1 < Markdown.Len() && Markdown[i + 1] == TEXT('(')) { bAddress = true; continue; }
			if (bAddress) { bAddress = C != TEXT(')'); continue; }
			if (C == TEXT('*') || C == TEXT('`') || C == TEXT('[') || C == TEXT('#')) continue;
			Out.AppendChar(C < 32 || C == 127 ? TEXT(' ') : C);
		}
		return Out.TrimStartAndEnd();
	}

	FString Tidy(const FString& Folder)
	{
		FString Out = Folder.TrimStartAndEnd().Replace(TEXT("/"), TEXT("\\"));
		while (Out.EndsWith(TEXT("\\"))) Out.LeftChopInline(1);
		return Out;
	}
}

bool OsdsUpdate::IsOn()
{
	return CVarUpdateInGame.GetValueOnGameThread() != 0;
}

FString OsdsUpdate::SetupName(const FString& Version, bool bLight)
{
	return FString::Printf(TEXT("OSDS-%s-windows-x64%s-setup.exe"), *Version, bLight ? TEXT("-light") : TEXT(""));
}

FString OsdsUpdate::SignedText(const FOsdsRelease& Release)
{
	int32 Slash = INDEX_NONE;
	Release.Url.FindLastChar(TEXT('/'), Slash);
	return FString::Printf(TEXT("OSDS update 1\n%s\n%s\n%lld\n%s\n"), *Release.Version, *Release.Url.RightChop(Slash + 1), Release.Size, *Release.Sha256);
}

FString OsdsUpdate::WhatsNewLine(const FString& Markdown)
{
	constexpr int32 MaxLen = 140;
	TArray<FString> Lines;
	Markdown.ParseIntoArrayLines(Lines);
	FString Out;
	for (const FString& Line : Lines)
	{
		const FString T = Line.TrimStartAndEnd();
		if (!T.StartsWith(TEXT("- **")) && !T.StartsWith(TEXT("* **"))) continue;
		const int32 End = T.Find(TEXT("**"), ESearchCase::CaseSensitive, ESearchDir::FromStart, 4);
		if (End == INDEX_NONE) continue;
		FString Lead = PlainText(T.Mid(4, End - 4));
		if (Lead.EndsWith(TEXT(":"))) Lead.LeftChopInline(1);
		if (Lead.IsEmpty()) continue;
		if (!Lead.EndsWith(TEXT("."))) Lead += TEXT(".");
		if (Out.Len() + 1 + Lead.Len() > MaxLen) break;
		if (!Out.IsEmpty()) Out += TEXT(" ");
		Out += Lead;
	}
	if (!Out.IsEmpty()) return Out;
	// No such list: the first line of plain text.
	for (const FString& Line : Lines)
	{
		if (Line.TrimStart().StartsWith(TEXT("#")) || Line.TrimStart().StartsWith(TEXT("<!--"))) continue;
		const FString Text = PlainText(Line);
		if (!Text.IsEmpty()) return Text.Len() > MaxLen ? Text.Left(MaxLen - 3).TrimEnd() + TEXT("...") : Text;
	}
	return FString();
}

FOsdsRelease OsdsUpdate::ParseRelease(const FString& JsonBody, bool bLight)
{
	FOsdsRelease Out;
	const FString Version = FOsdsVersionCheck::ParseLatest(JsonBody);
	if (Version.IsEmpty()) return Out;
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonBody);
	FString Tag;
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid() || !Root->TryGetStringField(TEXT("tag_name"), Tag)) return Out;
	Out.Version = Version;
	FString Body;
	if (Root->TryGetStringField(TEXT("body"), Body)) Out.WhatsNew = WhatsNewLine(Body);

	const TArray<TSharedPtr<FJsonValue>>* Assets = nullptr;
	// Our tags are "v4.5.0"; another form gives no address of ours.
	if (!Tag.Equals(TEXT("v") + Version, ESearchCase::CaseSensitive) || !Root->TryGetArrayField(TEXT("assets"), Assets)) return Out;
	for (const bool bLightFile : { true, false })
	{
		if (bLightFile && !bLight) continue;
		const FString Name = SetupName(Version, bLightFile);
		const FString Url = FString(DownloadRoot) + Tag + TEXT("/") + Name;
		for (const TSharedPtr<FJsonValue>& Value : *Assets)
		{
			const TSharedPtr<FJsonObject>* Asset = nullptr;
			FString GivenName, GivenUrl, State, Digest;
			int64 Size = 0;
			if (!Value.IsValid() || !Value->TryGetObject(Asset) || !Asset || !Asset->IsValid()) continue;
			if (!(*Asset)->TryGetStringField(TEXT("name"), GivenName) || !GivenName.Equals(Name, ESearchCase::CaseSensitive)) continue;
			if (!(*Asset)->TryGetStringField(TEXT("browser_download_url"), GivenUrl) || !GivenUrl.Equals(Url, ESearchCase::CaseSensitive)) continue;
			if (!(*Asset)->TryGetStringField(TEXT("state"), State) || State != TEXT("uploaded")) continue;
			if (!(*Asset)->TryGetStringField(TEXT("digest"), Digest) || !Digest.RemoveFromStart(TEXT("sha256:"), ESearchCase::CaseSensitive) || !IsSha256(Digest)) continue;
			if (!(*Asset)->TryGetNumberField(TEXT("size"), Size) || Size <= 0 || Size > MaxSetupBytes) continue;
			Out.Url = Url;
			Out.Sha256 = Digest;
			Out.Size = Size;
			Out.Signature = FindSignature(Body, Name);
			return Out;
		}
	}
	return Out;
}

bool OsdsUpdate::SplitAllowed(FStringView Url, bool bFirst, FStringView& OutHost, FStringView& OutPath)
{
	const FStringView Scheme = TEXTVIEW("https://");
	if (Url.Len() > 4000 || !Url.StartsWith(Scheme, ESearchCase::CaseSensitive)) return false;
	for (const TCHAR C : Url)
	{
		if (C <= 32 || C >= 127 || C == TEXT('"') || C == TEXT('\\') || C == TEXT('<') || C == TEXT('>') || C == TEXT('#')) return false;
	}
	const FStringView Rest = Url.RightChop(Scheme.Len());
	int32 Slash = INDEX_NONE;
	if (!Rest.FindChar(TEXT('/'), Slash)) return false;
	// The whole host, letter for letter: a port, a user name or a longer name is another host.
	const FStringView Host = Rest.Left(Slash), Path = Rest.RightChop(Slash);
	if (bFirst)
	{
		if (!Url.StartsWith(FStringView(DownloadRoot), ESearchCase::CaseSensitive) || UE::String::FindFirst(Path, TEXTVIEW("..")) != INDEX_NONE) return false;
	}
	else if (!Host.Equals(TEXTVIEW("release-assets.githubusercontent.com"), ESearchCase::CaseSensitive)
		&& !Host.Equals(TEXTVIEW("objects.githubusercontent.com"), ESearchCase::CaseSensitive)) return false;
	OutHost = Host;
	OutPath = Path;
	return true;
}

EOsdsInstallKind OsdsUpdate::KindOf(const FOsdsInstallFacts& F)
{
	if (!F.bWindows) return EOsdsInstallKind::OtherSystem;
	if (F.bEditor) return EOsdsInstallKind::Editor;
	const FString Here = Tidy(F.Folder);
	auto Is = [&Here](const FString& Folder) { return !Here.IsEmpty() && Here.Equals(Tidy(Folder), ESearchCase::IgnoreCase); };
	if (Is(F.AllUsersFolder)) return EOsdsInstallKind::AllUsers;
	if (!Is(F.PerUserFolder)) return EOsdsInstallKind::Portable;
	if (F.bRunAsAdmin) return EOsdsInstallKind::RunAsAdmin;
	return F.bCanWrite ? EOsdsInstallKind::PerUser : EOsdsInstallKind::ReadOnly;
}

FString OsdsUpdate::Advice(EOsdsInstallKind Kind)
{
	switch (Kind)
	{
	case EOsdsInstallKind::AllUsers: return TEXT("OSDS is installed for everybody on this PC, so Windows asks for an administrator. Open the download page, get the setup and run it. It updates this copy.");
	case EOsdsInstallKind::Portable: return TEXT("This copy was not put here by the installer. Open the download page and get the new zip. Unzip it to a new folder. Your settings and lap times stay.");
	case EOsdsInstallKind::Editor: return TEXT("This copy runs from the project. Get the new source with git, or open the download page for the finished game.");
	case EOsdsInstallKind::ReadOnly: return TEXT("The game may not write in its own folder. Open the download page, get the setup and run it.");
	case EOsdsInstallKind::RunAsAdmin: return TEXT("The game was started as administrator. Close it, start it the normal way, and update from here. Or open the download page and run the setup yourself.");
	case EOsdsInstallKind::OtherSystem: return TEXT("Open the download page to get it.");
	default: return FString();
	}
}

FString OsdsUpdate::SetupArguments(const FString& Folder, uint32 GameProcess)
{
	const FString Dir = Tidy(Folder);
	// "C:\...": a folder on a drive of this PC, and nothing that could end the quotes.
	if (Dir.Len() < 4 || Dir.Len() > 200 || !FChar::IsAlpha(Dir[0]) || Dir[1] != TEXT(':') || Dir[2] != TEXT('\\') || GameProcess == 0) return FString();
	for (const TCHAR C : Dir) if (C < 32 || C == TEXT('"')) return FString();
	// /SILENT keeps the progress window and the setup's own messages. /NOCANCEL: half an update is no game.
	return FString::Printf(TEXT("/SP- /SILENT /NOCANCEL /NORESTART /CURRENTUSER /CLOSEAPPLICATIONS /NORESTARTAPPLICATIONS /LOG /OsdsUpdate=1 /OsdsWaitFor=%u /DIR=\"%s\""), GameProcess, *Dir);
}

int64 OsdsUpdate::DownloadNeeds(int64 Size, int64 Saved)
{
	return FMath::Max<int64>(Size - Saved, 0) + SpareBytes;
}

int64 OsdsUpdate::InstallNeeds(int64 Size)
{
	// The setup writes each new file beside the old one, and the largest is most of the game (estimate).
	return 2 * Size;
}

FString OsdsUpdate::SizeText(int64 Bytes)
{
	const double Mb = FMath::Max<int64>(Bytes, 0) / 1.0e6;
	return Mb >= 999.5 ? FString::Printf(TEXT("%.1f GB"), Mb / 1000.0) : FString::Printf(TEXT("%d MB"), FMath::RoundToInt32(Mb));
}

FString OsdsUpdate::ProgressText(int64 Have, int64 Size, double BytesPerSecond)
{
	const int32 Percent = Size > 0 ? static_cast<int32>(FMath::Clamp<double>(100.0 * Have / Size, 0.0, 100.0)) : 0;
	FString Out = FString::Printf(TEXT("%d %%, %s of %s"), Percent, *SizeText(Have), *SizeText(Size));
	if (BytesPerSecond >= 1000.0)
	{
		const double Mbs = BytesPerSecond / 1.0e6;
		Out += Mbs >= 9.95 ? FString::Printf(TEXT(", %.0f MB/s"), Mbs) : FString::Printf(TEXT(", %.1f MB/s"), Mbs);
		const double LeftS = FMath::Max<int64>(Size - Have, 0) / BytesPerSecond;
		Out += LeftS < 60.0 ? FString(TEXT(", less than a minute left")) : LeftS < 5400.0 ? FString::Printf(TEXT(", about %d min left"), FMath::RoundToInt32(LeftS / 60.0))
			: FString::Printf(TEXT(", about %d hours left"), FMath::RoundToInt32(LeftS / 3600.0));
	}
	return Out;
}

double OsdsUpdate::RetryDelayS(int32 Try)
{
	static const double Delays[] = { 2.0, 5.0, 10.0, 20.0, 40.0, 60.0 };
	return Try >= 1 && Try <= static_cast<int32>(UE_ARRAY_COUNT(Delays)) ? Delays[Try - 1] : -1.0;
}

FString OsdsUpdate::NoteToJson(const FOsdsUpdateNote& Note)
{
	const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetStringField(TEXT("version"), Note.Version);
	Root->SetStringField(TEXT("sha256"), Note.Sha256);
	Root->SetNumberField(TEXT("size"), static_cast<double>(Note.Size));
	Root->SetBoolField(TEXT("started"), Note.bStarted);
	FString Out;
	const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Out);
	FJsonSerializer::Serialize(Root, Writer);
	return Out;
}

bool OsdsUpdate::NoteFromJson(const FString& Json, FOsdsUpdateNote& Out)
{
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
	FOsdsUpdateNote Note;
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid()
		|| !Root->TryGetStringField(TEXT("version"), Note.Version) || !FOsdsVersionCheck::IsPlain(Note.Version)
		|| !Root->TryGetStringField(TEXT("sha256"), Note.Sha256) || !IsSha256(Note.Sha256)
		|| !Root->TryGetNumberField(TEXT("size"), Note.Size) || Note.Size <= 0) return false;
	Root->TryGetBoolField(TEXT("started"), Note.bStarted);
	Out = Note;
	return true;
}

// ====================================================================== the steps

FOsdsUpdater::FOsdsUpdater(TUniquePtr<IOsdsUpdateSystem> InSystem) : System(MoveTemp(InSystem))
{
	check(System.IsValid());
}

FOsdsUpdater::~FOsdsUpdater()
{
	Shutdown();
}

bool FOsdsUpdater::IsOffer(const FOsdsUpdateNote& Note) const
{
	return Note.Version == Offer.Version && Note.Sha256 == Offer.Sha256 && Note.Size == Offer.Size;
}

void FOsdsUpdater::CleanUp(const FString& CurrentVersion)
{
	const FOsdsInstallFacts Facts = System->Facts();
	// Only the kind of copy that downloads has something to clear, and never under another copy's feet.
	if (IsWorking() || Step == EOsdsUpdateStep::Ready || Facts.bSecondCopy || OsdsUpdate::KindOf(Facts) != EOsdsInstallKind::PerUser) return;
	FOsdsUpdateNote Note;
	const bool bKeep = System->ReadNote(Note) && FOsdsVersionCheck::IsNewer(Note.Version, CurrentVersion);
	// The setup that has just put this version here can still be closing: Tick tries again.
	bDeleteLater = !bKeep && !System->DeleteFiles();
}

void FOsdsUpdater::SetOffer(const FOsdsRelease& Release, const FString& CurrentVersion)
{
	if ((Step != EOsdsUpdateStep::Idle && Step != EOsdsUpdateStep::Failed) || !FOsdsVersionCheck::IsNewer(Release.Version, CurrentVersion)) return;
	Offer = Release;
	if (Offer.HasSetup() && !System->IsSigned(Offer))
	{
		UE_LOG(LogOsdsUpdate, Display, TEXT("Update: OSDS %s does not have the project's signature, so only its page is offered"), *Offer.Version);
		Offer.Url.Reset();
	}
	bNews = false;
	const FOsdsInstallFacts Facts = System->Facts();
	Kind = OsdsUpdate::KindOf(Facts);
	Step = EOsdsUpdateStep::Idle;
	Problem.Reset();
	FOsdsUpdateNote Note;
	if (!CanUpdate() || Facts.bSecondCopy || !System->ReadNote(Note)) return;
	// A download of another version, or of a file that was replaced since, is of no use.
	if (!IsOffer(Note)) System->DeleteFiles();
	else if (Note.bStarted) Problem = FString::Printf(TEXT("The last update did not finish. You still have %s."), *CurrentVersion);
}

FString FOsdsUpdater::SpaceProblem(bool bDownload) const
{
	const int64 ForInstall = OsdsUpdate::InstallNeeds(Offer.Size);
	auto Short = [this](int64 Needs, bool bWhereGameIs) -> FString
	{
		const int64 Free = System->FreeBytes(bWhereGameIs);
		if (Free < 0 || Free >= Needs) return FString();
		return FString::Printf(TEXT("Not enough free space on the drive %s. The update needs %s, and %s is free."),
			bWhereGameIs ? TEXT("with the game") : TEXT("with your Windows user folder"), *OsdsUpdate::SizeText(Needs), *OsdsUpdate::SizeText(Free));
	};
	if (!bDownload) return Short(ForInstall, true);
	const int64 ForDownload = OsdsUpdate::DownloadNeeds(Offer.Size, System->SavedBytes());
	if (System->IsOneDrive()) return Short(ForDownload + ForInstall, true);
	const FString First = Short(ForDownload, false);
	return First.IsEmpty() ? Short(ForInstall, true) : First;
}

void FOsdsUpdater::Fail(const FString& Why)
{
	System->Stop();
	Step = EOsdsUpdateStep::Failed;
	Problem = Why;
	bNews = true;
	UE_LOG(LogOsdsUpdate, Display, TEXT("Update: %s"), *Why);
}

void FOsdsUpdater::UpdateNow(double NowS)
{
	if ((Step != EOsdsUpdateStep::Idle && Step != EOsdsUpdateStep::Failed) || !HasOffer() || !Offer.HasSetup()) return;
	Problem.Reset();
	bNews = false;
	// Asked again: the game may have been moved, or a second copy started, since the offer came.
	const FOsdsInstallFacts Facts = System->Facts();
	Kind = OsdsUpdate::KindOf(Facts);
	if (Kind != EOsdsInstallKind::PerUser) return Fail(OsdsUpdate::Advice(Kind));
	if (Facts.bSecondCopy) return Fail(TEXT("OSDS is open twice. Close the other one, then try again."));
	FOsdsUpdateNote Note;
	if (!System->ReadNote(Note) || !IsOffer(Note)) System->DeleteFiles();
	if (const FString Space = SpaceProblem(true); !Space.IsEmpty()) return Fail(Space);
	Note.Version = Offer.Version;
	Note.Sha256 = Offer.Sha256;
	Note.Size = Offer.Size;
	Note.bStarted = false;
	if (!System->WriteNote(Note)) return Fail(TEXT("The game could not write the download to your PC."));
	bDeleteLater = false;
	Tries = 0;
	UE_LOG(LogOsdsUpdate, Display, TEXT("Update: downloading OSDS %s, %s, %lld bytes are here already"), *Offer.Version, *OsdsUpdate::SizeText(Offer.Size), System->SavedBytes());
	Download(NowS);
}

void FOsdsUpdater::Download(double NowS)
{
	Have = HaveAtTry = SpeedAtBytes = System->SavedBytes();
	SpeedAtS = NowS;
	BytesPerSecond = 0.0;
	Step = EOsdsUpdateStep::Downloading;
	System->StartDownload(Offer.Url, Offer.Size);
}

void FOsdsUpdater::Cancel()
{
	if (!IsWorking() && Step != EOsdsUpdateStep::Ready && Step != EOsdsUpdateStep::Failed) return;
	System->Stop();
	bDeleteLater = !System->DeleteFiles();
	Step = EOsdsUpdateStep::Idle;
	Problem.Reset();
	bNews = false;
	Have = 0;
	UE_LOG(LogOsdsUpdate, Display, TEXT("Update: cancelled, the download is deleted"));
}

void FOsdsUpdater::OnDownloaded(IOsdsUpdateSystem::EResult Result, double NowS)
{
	using EResult = IOsdsUpdateSystem::EResult;
	switch (Result)
	{
	case EResult::Good:
		Step = EOsdsUpdateStep::Checking;
		Have = 0;
		System->StartHash();
		return;
	case EResult::Broken:
	{
		// A try that brought something starts the count again.
		if (Have > HaveAtTry) Tries = 0;
		const double Delay = OsdsUpdate::RetryDelayS(++Tries);
		if (Delay < 0.0) return Fail(TEXT("The download stopped. Is this PC online? What you have so far is kept."));
		Step = EOsdsUpdateStep::Waiting;
		RetryAtS = NowS + Delay;
		UE_LOG(LogOsdsUpdate, Display, TEXT("Update: a break after %lld bytes, try %d in %.0f s"), Have, Tries, Delay);
		return;
	}
	case EResult::DiskFull: return Fail(TEXT("The drive is full. Make some room, then try again. What you have so far is kept."));
	case EResult::NoFile: return Fail(TEXT("The game could not write the download to your PC. Another program may have the file open. What you have so far is kept."));
	case EResult::InUse: return Fail(InUseText);
	case EResult::BadAddress:
	case EResult::Refused:
		// GitHub, or something on the way to it, said no. The bytes on disk are not the reason, and the SHA-256 judges them later.
		return Fail(TEXT("GitHub or your network did not let the game have the file. Try again later, or open the release page. What you have so far is kept."));
	default:
		// The server's file is not the one that the release said: nothing of it is kept.
		System->Stop();
		System->DeleteFiles();
		return Fail(TEXT("GitHub did not give the file that was announced. Try again later, or open the release page."));
	}
}

void FOsdsUpdater::Tick(double NowS)
{
	if (bDeleteLater && NowS >= DeleteAtS)
	{
		DeleteAtS = NowS + 5.0;
		bDeleteLater = !System->DeleteFiles();
	}
	if (Step == EOsdsUpdateStep::Waiting && NowS >= RetryAtS) Download(NowS);
	else if (Step == EOsdsUpdateStep::Downloading)
	{
		const IOsdsUpdateSystem::FWork Work = System->Work();
		Have = Work.Bytes;
		if (const double Dt = NowS - SpeedAtS; Dt >= 1.0)
		{
			const double Now = FMath::Max<int64>(Have - SpeedAtBytes, 0) / Dt;
			BytesPerSecond = BytesPerSecond > 0.0 ? FMath::Lerp(BytesPerSecond, Now, 0.25) : Now;
			SpeedAtS = NowS;
			SpeedAtBytes = Have;
		}
		if (!Work.bBusy) OnDownloaded(Work.Result, NowS);
	}
	else if (Step == EOsdsUpdateStep::Checking)
	{
		const IOsdsUpdateSystem::FWork Work = System->Work();
		Have = Work.Bytes;
		if (Work.bBusy) return;
		// Not read is not the same as wrong: an antivirus may have the new file open. It stays.
		if (Work.Result != IOsdsUpdateSystem::EResult::Good) return Fail(InUseText);
		if (Work.Bytes == Offer.Size && Work.Sha256 == Offer.Sha256)
		{
			// The file stays locked from here until the setup has ended, or the game.
			Step = EOsdsUpdateStep::Ready;
			bNews = true;
			UE_LOG(LogOsdsUpdate, Display, TEXT("Update: OSDS %s is downloaded and its SHA-256 is right"), *Offer.Version);
			return;
		}
		System->Stop();
		System->DeleteFiles();
		Fail(TEXT("The download was damaged, so the game deleted it. Your version still works. Try again."));
	}
}

bool FOsdsUpdater::Install()
{
	if (Step != EOsdsUpdateStep::Ready) return false;
	Problem.Reset();
	const FOsdsInstallFacts Facts = System->Facts();
	if (Facts.bSecondCopy)
	{
		Problem = TEXT("OSDS is open twice. Close the other one first.");
		return false;
	}
	if (const EOsdsInstallKind Now = OsdsUpdate::KindOf(Facts); Now != EOsdsInstallKind::PerUser)
	{
		Problem = OsdsUpdate::Advice(Now);
		return false;
	}
	Problem = SpaceProblem(false);
	if (!Problem.IsEmpty()) return false;
	FOsdsUpdateNote Note;
	Note.Version = Offer.Version;
	Note.Sha256 = Offer.Sha256;
	Note.Size = Offer.Size;
	Note.bStarted = true;
	System->WriteNote(Note);
	if (System->StartSetup())
	{
		Step = EOsdsUpdateStep::Started;
		bNews = false;
		UE_LOG(LogOsdsUpdate, Display, TEXT("Update: the setup of OSDS %s has started; the game closes"), *Offer.Version);
		return true;
	}
	Note.bStarted = false;
	System->WriteNote(Note);
	Problem = TEXT("Windows did not start the setup. Nothing has changed and your version still works. Try again, or open the download page.");
	UE_LOG(LogOsdsUpdate, Display, TEXT("Update: %s"), *Problem);
	return false;
}

void FOsdsUpdater::Shutdown()
{
	System->Stop();
	if (Step != EOsdsUpdateStep::Started) Step = EOsdsUpdateStep::Idle;
}

FString FOsdsUpdater::GetProgress() const
{
	switch (Step)
	{
	case EOsdsUpdateStep::Downloading: return OsdsUpdate::ProgressText(Have, Offer.Size, BytesPerSecond);
	case EOsdsUpdateStep::Waiting: return OsdsUpdate::ProgressText(Have, Offer.Size, 0.0) + TEXT(". No connection, it goes on by itself");
	case EOsdsUpdateStep::Checking: return FString::Printf(TEXT("Checking the download, %d %%"), Offer.Size > 0 ? static_cast<int32>(100.0 * Have / Offer.Size) : 0);
	default: return FString();
	}
}
