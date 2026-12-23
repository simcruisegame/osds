// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && !UE_BUILD_SHIPPING

#include "Gameplay/OsdsPauseMenu.h"
#include "Gameplay/OsdsStartScreen.h"
#include "Gameplay/OsdsUpdate.h"
#include "Gameplay/OsdsUpdateFake.h"
#include "Gameplay/OsdsUpdateKey.h"
#include "Gameplay/OsdsUpdateMenu.h"
#include "Gameplay/OsdsUpdateWin.h"
#include "Gameplay/OsdsVersionCheck.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

#include <atomic>

// No test here asks the network, downloads anything or starts a program. The Windows part with a
// real server and a real child process has its own check: lab/update-check/run.ps1.

namespace OsdsUpdateTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
	using EResult = IOsdsUpdateSystem::EResult;

	const TCHAR* Sum = TEXT("0c224e27b79a98f413e1ec835a260051099fb229d83146e04b8a9de3c826f683");
	const TCHAR* OtherSum = TEXT("6d0798ac3f7faa2d9d57b2869c0a63760857691a4ffee7f1f1bbc1dd9174cd85");

	/** GitHub's answer for a release with one setup, in the form of 4.3.0's. */
	FString Answer(const FString& Tag, const FString& Name, const FString& Url, const FString& Digest, const FString& Size, const FString& Extra = FString())
	{
		return FString::Printf(TEXT("{\"tag_name\":\"%s\",\"draft\":false,\"prerelease\":false,\"body\":\"# OSDS 4.5\\r\\n\\r\\nText.\\r\\n\\r\\n- **One clean road.** Long text.\\r\\n- **Start lines** at nine ovals.\\r\\n\",")
			TEXT("\"assets\":[{\"name\":\"%s\",\"browser_download_url\":\"%s\",\"digest\":\"%s\",\"size\":%s,\"state\":\"uploaded\"}%s]}"), *Tag, *Name, *Url, *Digest, *Size, *Extra);
	}
	FString GoodAnswer()
	{
		return Answer(TEXT("v4.5.0"), TEXT("OSDS-4.5.0-windows-x64-setup.exe"), TEXT("https://github.com/simcruisegame/osds/releases/download/v4.5.0/OSDS-4.5.0-windows-x64-setup.exe"),
			FString(TEXT("sha256:")) + Sum, TEXT("1819195162"));
	}

	/** An updater with an offer of 4.5.0 for a 4.4.0, on a PC that is not there. */
	struct FRig
	{
		TSharedRef<FOsdsFakeUpdateState> Pc = MakeShared<FOsdsFakeUpdateState>();
		TUniquePtr<FOsdsUpdater> Updater;
		double NowS = 100.0;

		FRig()
		{
			Pc->DiskSha256 = Sum;
			Again();
		}
		/** The game starts again: the files stay, the updater is new. */
		void Again()
		{
			Updater = MakeUnique<FOsdsUpdater>(MakeUnique<FOsdsFakeUpdateSystem>(Pc));
		}
		void Offer() { Updater->SetOffer(OsdsUpdate::ParseRelease(GoodAnswer()), TEXT("4.4.0")); }
		void Tick(double Seconds = 0.25) { NowS += Seconds; Updater->Tick(NowS); }
		void ToReady()
		{
			Offer();
			Updater->UpdateNow(NowS);
			Pc->Finish();
			Tick();
			Pc->Finish();
			Tick();
		}
		EOsdsUpdateStep Step() const { return Updater->GetStep(); }
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsUpdateReleaseTest, "OSDS.UI.Update.Release", OsdsUpdateTest::Flags)
bool FOsdsUpdateReleaseTest::RunTest(const FString&)
{
	using namespace OsdsUpdateTest;
	const FOsdsRelease Good = OsdsUpdate::ParseRelease(GoodAnswer());
	TestEqual(TEXT("the version"), Good.Version, FString(TEXT("4.5.0")));
	TestTrue(TEXT("it has a setup"), Good.HasSetup());
	TestEqual(TEXT("its size"), Good.Size, static_cast<int64>(1819195162));
	TestEqual(TEXT("its SHA-256"), Good.Sha256, FString(Sum));
	TestEqual(TEXT("what is new, in a line"), Good.WhatsNew, FString(TEXT("One clean road. Start lines.")));

	const FString Name = TEXT("OSDS-4.5.0-windows-x64-setup.exe"), Digest = FString(TEXT("sha256:")) + Sum, Size = TEXT("1819195162");
	const FString Url = TEXT("https://github.com/simcruisegame/osds/releases/download/v4.5.0/") + Name;
	auto Refused = [&](const TCHAR* What, const FString& Json)
	{
		const FOsdsRelease R = OsdsUpdate::ParseRelease(Json);
		TestTrue(What, R.Version == TEXT("4.5.0") && !R.HasSetup() && R.Url.IsEmpty());
	};
	Refused(TEXT("a setup on another host"), Answer(TEXT("v4.5.0"), Name, TEXT("https://example.org/") + Name, Digest, Size));
	Refused(TEXT("a setup of another repository"), Answer(TEXT("v4.5.0"), Name, TEXT("https://github.com/someone/osds/releases/download/v4.5.0/") + Name, Digest, Size));
	Refused(TEXT("a setup of another version"), Answer(TEXT("v4.5.0"), Name, TEXT("https://github.com/simcruisegame/osds/releases/download/v4.0.0/") + Name, Digest, Size));
	Refused(TEXT("a name with a path in it"), Answer(TEXT("v4.5.0"), TEXT("../OSDS-4.5.0-windows-x64-setup.exe"), Url, Digest, Size));
	Refused(TEXT("another file"), Answer(TEXT("v4.5.0"), TEXT("tool.exe"), Url, Digest, Size));
	Refused(TEXT("no digest"), Answer(TEXT("v4.5.0"), Name, Url, TEXT(""), Size));
	Refused(TEXT("a digest of another kind"), Answer(TEXT("v4.5.0"), Name, Url, FString(TEXT("sha512:")) + Sum, Size));
	Refused(TEXT("a short digest"), Answer(TEXT("v4.5.0"), Name, Url, TEXT("sha256:0c22"), Size));
	Refused(TEXT("no size"), Answer(TEXT("v4.5.0"), Name, Url, Digest, TEXT("0")));
	Refused(TEXT("a size that cannot be"), Answer(TEXT("v4.5.0"), Name, Url, Digest, TEXT("99999999999999")));
	Refused(TEXT("a tag of another form"), Answer(TEXT("4.5.0"), Name, Url, Digest, Size));
	TestTrue(TEXT("a tag with words is no release"), OsdsUpdate::ParseRelease(Answer(TEXT("v4.5.0-beta"), Name, Url, Digest, Size)).Version.IsEmpty());
	TestTrue(TEXT("not JSON"), OsdsUpdate::ParseRelease(TEXT("<html>")).Version.IsEmpty());
	TestTrue(TEXT("a pre-release"), OsdsUpdate::ParseRelease(GoodAnswer().Replace(TEXT("\"prerelease\":false"), TEXT("\"prerelease\":true"))).Version.IsEmpty());

	// The Light install takes the Light setup when there is one.
	const FString Light = TEXT("OSDS-4.5.0-windows-x64-light-setup.exe");
	const FString Both = Answer(TEXT("v4.5.0"), Name, Url, Digest, Size, FString::Printf(TEXT(",{\"name\":\"%s\",\"browser_download_url\":\"https://github.com/simcruisegame/osds/releases/download/v4.5.0/%s\",\"digest\":\"sha256:%s\",\"size\":1000,\"state\":\"uploaded\"}"), *Light, *Light, OtherSum));
	TestTrue(TEXT("Light gets Light"), OsdsUpdate::ParseRelease(Both, true).Url.EndsWith(Light));
	TestTrue(TEXT("the full game gets the full one"), OsdsUpdate::ParseRelease(Both, false).Url.EndsWith(Name));
	TestTrue(TEXT("Light gets the full one when there is no other"), OsdsUpdate::ParseRelease(GoodAnswer(), true).HasSetup());

	// The project's signature, in a comment of the release's text that no page shows.
	const FString Hex = FString(Sum) + OtherSum;
	auto WithText = [](const FString& Line) { return OsdsUpdate::ParseRelease(GoodAnswer().Replace(TEXT("at nine ovals."), *(FString(TEXT("at nine ovals.\\r\\n\\r\\n")) + Line))); };
	TestEqual(TEXT("the signature of this file"), WithText(TEXT("<!-- osds-update-signature ") + Name + TEXT(" ") + Hex + TEXT(" -->")).Signature, Hex);
	TestTrue(TEXT("the signature of another file is none"), WithText(TEXT("<!-- osds-update-signature ") + Light + TEXT(" ") + Hex + TEXT(" -->")).Signature.IsEmpty());
	TestTrue(TEXT("a short signature is none"), WithText(TEXT("<!-- osds-update-signature ") + Name + TEXT(" ") + Hex.Left(100) + TEXT(" -->")).Signature.IsEmpty());
	TestTrue(TEXT("no signature"), Good.Signature.IsEmpty());
	TestEqual(TEXT("what is signed, as scripts/sign-update.ps1 writes it"), OsdsUpdate::SignedText(Good), FString::Printf(TEXT("OSDS update 1\n4.5.0\n%s\n1819195162\n%s\n"), *Name, Sum));
	TestTrue(TEXT("a signature is not what is new"), OsdsUpdate::WhatsNewLine(TEXT("<!-- osds-update-signature x -->\n")).IsEmpty());
	const int32 KeyLength = FString(ANSI_TO_TCHAR(OsdsUpdateKeyHex)).Len();
	TestTrue(TEXT("the key is whole, or not there yet"), KeyLength == 128 || KeyLength == 0);
	if (KeyLength == 0) AddInfo(TEXT("No signing key yet (scripts/sign-update.ps1 -NewKey): this build only opens the release page."));

	TestEqual(TEXT("links and signs go"), OsdsUpdate::WhatsNewLine(TEXT("## New\n\nSee [the page](https://x.org/a) for `all` of *it*.")), FString(TEXT("See the page for all of it.")));
	TestTrue(TEXT("a long line is cut"), OsdsUpdate::WhatsNewLine(FString::ChrN(500, TEXT('a'))).Len() <= 140);
	TestTrue(TEXT("no text, no line"), OsdsUpdate::WhatsNewLine(TEXT("# Title\n")).IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsUpdateAddressTest, "OSDS.UI.Update.OnlyGitHubsFiles", OsdsUpdateTest::Flags)
bool FOsdsUpdateAddressTest::RunTest(const FString&)
{
	auto Ask = [](const TCHAR* Url, bool bFirst)
	{
		FStringView Host, Path;
		return OsdsUpdate::SplitAllowed(Url, bFirst, Host, Path);
	};
	FStringView Host, Path;
	TestTrue(TEXT("our release file"), OsdsUpdate::SplitAllowed(TEXT("https://github.com/simcruisegame/osds/releases/download/v4.5.0/a.exe"), true, Host, Path)
		&& FString(Host) == TEXT("github.com") && FString(Path) == TEXT("/simcruisegame/osds/releases/download/v4.5.0/a.exe"));
	TestTrue(TEXT("GitHub's file host after a redirect"), OsdsUpdate::SplitAllowed(TEXT("https://release-assets.githubusercontent.com/x/1?sig=a%2Bb&se=2"), false, Host, Path)
		&& FString(Host) == TEXT("release-assets.githubusercontent.com") && FString(Path) == TEXT("/x/1?sig=a%2Bb&se=2"));
	TestTrue(TEXT("its older one"), Ask(TEXT("https://objects.githubusercontent.com/x"), false));
	for (const TCHAR* Bad : {
		TEXT("http://release-assets.githubusercontent.com/x"), TEXT("https://raw.githubusercontent.com/x/y"), TEXT("https://github.com/simcruisegame/osds/releases/download/v4.5.0/a.exe"),
		TEXT("https://release-assets.githubusercontent.com.example.org/x"), TEXT("https://example.org/release-assets.githubusercontent.com/x"),
		TEXT("https://release-assets.githubusercontent.com@example.org/x"), TEXT("https://user:pw@release-assets.githubusercontent.com/x"),
		TEXT("https://release-assets.githubusercontent.com:8443/x"), TEXT("https://release-assets.githubusercontent.com"), TEXT("https://RELEASE-ASSETS.githubusercontent.com/x"),
		TEXT("https://release-assets.githubusercontent.com\\@example.org/x"), TEXT("https://release-assets.githubusercontent.com/x y"), TEXT("//release-assets.githubusercontent.com/x"),
		TEXT("/x"), TEXT("file:///C:/x"), TEXT("https:///x"), TEXT("") })
	{
		TestFalse(FString::Printf(TEXT("not after a redirect: %s"), Bad), Ask(Bad, false));
	}
	for (const TCHAR* Bad : {
		TEXT("https://github.com/someone/osds/releases/download/v4.5.0/a.exe"), TEXT("https://github.com/simcruisegame/osds-fake/releases/download/a.exe"),
		TEXT("https://github.com/simcruisegame/osds/releases/download/../../../../someone/x"), TEXT("https://release-assets.githubusercontent.com/x"),
		TEXT("http://github.com/simcruisegame/osds/releases/download/v4.5.0/a.exe"), TEXT("https://github.com/simcruisegame/osds/raw/main/a.exe") })
	{
		TestFalse(FString::Printf(TEXT("not the first address: %s"), Bad), Ask(Bad, true));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsUpdateRulesTest, "OSDS.UI.Update.Rules", OsdsUpdateTest::Flags)
bool FOsdsUpdateRulesTest::RunTest(const FString&)
{
	FOsdsInstallFacts F;
	F.Folder = TEXT("C:/Users/A B/AppData/Local/Programs/OSDS/");
	F.PerUserFolder = TEXT("c:\\users\\a b\\AppData\\Local\\Programs\\OSDS\\");
	TestEqual(TEXT("for me only"), OsdsUpdate::KindOf(F), EOsdsInstallKind::PerUser);
	auto With = [&F](TFunctionRef<void(FOsdsInstallFacts&)> Change) { FOsdsInstallFacts C = F; Change(C); return OsdsUpdate::KindOf(C); };
	TestEqual(TEXT("a zip: no entry"), With([](FOsdsInstallFacts& C) { C.PerUserFolder.Reset(); }), EOsdsInstallKind::Portable);
	TestEqual(TEXT("a zip beside an install"), With([](FOsdsInstallFacts& C) { C.Folder = TEXT("D:/Games/OSDS"); }), EOsdsInstallKind::Portable);
	TestEqual(TEXT("for all users"), With([](FOsdsInstallFacts& C) { C.AllUsersFolder = C.Folder; C.PerUserFolder.Reset(); }), EOsdsInstallKind::AllUsers);
	TestEqual(TEXT("read-only"), With([](FOsdsInstallFacts& C) { C.bCanWrite = false; }), EOsdsInstallKind::ReadOnly);
	TestEqual(TEXT("as administrator"), With([](FOsdsInstallFacts& C) { C.bRunAsAdmin = true; }), EOsdsInstallKind::RunAsAdmin);
	TestEqual(TEXT("the editor"), With([](FOsdsInstallFacts& C) { C.bEditor = true; }), EOsdsInstallKind::Editor);
	TestEqual(TEXT("another system"), With([](FOsdsInstallFacts& C) { C.bWindows = false; }), EOsdsInstallKind::OtherSystem);
	TestEqual(TEXT("no folder known"), With([](FOsdsInstallFacts& C) { C.Folder.Reset(); C.PerUserFolder.Reset(); C.AllUsersFolder.Reset(); }), EOsdsInstallKind::Portable);
	for (const EOsdsInstallKind K : { EOsdsInstallKind::AllUsers, EOsdsInstallKind::Portable, EOsdsInstallKind::Editor, EOsdsInstallKind::ReadOnly, EOsdsInstallKind::RunAsAdmin, EOsdsInstallKind::OtherSystem })
	{
		TestFalse(TEXT("every other copy is told what to do"), OsdsUpdate::Advice(K).IsEmpty());
	}

	const FString Args = OsdsUpdate::SetupArguments(F.Folder, 1234);
	TestTrue(TEXT("the folder, without a last backslash that would eat the quote"), Args.EndsWith(TEXT("/DIR=\"C:\\Users\\A B\\AppData\\Local\\Programs\\OSDS\"")));
	for (const TCHAR* Part : { TEXT("/SILENT "), TEXT("/NOCANCEL "), TEXT("/CURRENTUSER "), TEXT("/NORESTART "), TEXT("/OsdsUpdate=1 "), TEXT("/OsdsWaitFor=1234 ") })
	{
		TestTrue(FString::Printf(TEXT("the setup gets %s"), Part), Args.Contains(Part, ESearchCase::CaseSensitive));
	}
	for (const TCHAR* Bad : { TEXT(""), TEXT("C:\\"), TEXT("\\\\server\\share\\OSDS"), TEXT("C:\\a\" /DIR=\"C:\\b"), TEXT("OSDS"), TEXT("C:\\a\nb") })
	{
		TestTrue(FString::Printf(TEXT("no command line for %s"), Bad), OsdsUpdate::SetupArguments(Bad, 1234).IsEmpty());
	}
	// The installer knows the same words.
	FString Iss;
	const FString IssFile = FPaths::ProjectDir() / TEXT("packaging/windows/osds.iss");
	if (TestTrue(TEXT("the installer script is here"), FFileHelper::LoadFileToString(Iss, *IssFile)))
	{
		TestTrue(TEXT("the installer waits for the game"), Iss.Contains(TEXT("{param:OsdsWaitFor|0}")) && Iss.Contains(TEXT("{param:OsdsUpdate|0}")));
		TestTrue(TEXT("the installer's id is the one the game looks for"), Iss.Contains(TEXT("#define AppIdGuid \"6E2B8B53-4C0F-4D63-9A4B-5C1D2F0E7A91\"")));
		TestTrue(TEXT("the setup's name is the one the game looks for"), Iss.Contains(TEXT("OutputBaseFilename=OSDS-{#AppVersion}-windows-x64{#Edition}-setup")));
	}

	TestEqual(TEXT("GB"), OsdsUpdate::SizeText(1819195162), FString(TEXT("1.8 GB")));
	TestEqual(TEXT("MB"), OsdsUpdate::SizeText(760400000), FString(TEXT("760 MB")));
	TestEqual(TEXT("progress"), OsdsUpdate::ProgressText(900000000, 1800000000, 12.0e6), FString(TEXT("50 %, 900 MB of 1.8 GB, 12 MB/s, about 1 min left")));
	TestEqual(TEXT("progress before the speed is known"), OsdsUpdate::ProgressText(0, 1800000000, 0.0), FString(TEXT("0 %, 0 MB of 1.8 GB")));
	TestTrue(TEXT("the waits grow and end"), OsdsUpdate::RetryDelayS(1) < OsdsUpdate::RetryDelayS(2) && OsdsUpdate::RetryDelayS(6) > 0.0 && OsdsUpdate::RetryDelayS(7) < 0.0);

	FOsdsUpdateNote Note, Back;
	Note.Version = TEXT("4.5.0");
	Note.Sha256 = OsdsUpdateTest::Sum;
	Note.Size = 1819195162;
	Note.bStarted = true;
	TestTrue(TEXT("the note reads back"), OsdsUpdate::NoteFromJson(OsdsUpdate::NoteToJson(Note), Back) && Back.Version == Note.Version && Back.Sha256 == Note.Sha256 && Back.Size == Note.Size && Back.bStarted);
	for (const TCHAR* Bad : { TEXT(""), TEXT("{}"), TEXT("{\"version\":\"..\\\\x\",\"sha256\":\"0\",\"size\":1}") }) TestFalse(TEXT("a bad note is none"), OsdsUpdate::NoteFromJson(Bad, Back));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsUpdateStepsTest, "OSDS.UI.Update.Steps", OsdsUpdateTest::Flags)
bool FOsdsUpdateStepsTest::RunTest(const FString&)
{
	using namespace OsdsUpdateTest;
	{
		FRig R;
		R.Offer();
		for (int32 i = 0; i < 50; ++i) R.Tick(10.0);
		TestTrue(TEXT("an offer alone downloads nothing"), R.Updater->CanUpdate() && R.Pc->Downloads == 0 && !R.Pc->Note.IsSet());
		TestFalse(TEXT("nor can it install"), R.Updater->Install());

		R.Updater->UpdateNow(R.NowS);
		TestTrue(TEXT("Update now downloads the release's file"), R.Step() == EOsdsUpdateStep::Downloading && R.Pc->Downloads == 1 && R.Pc->AskedUrl.EndsWith(TEXT("/v4.5.0/OSDS-4.5.0-windows-x64-setup.exe")));
		R.Pc->Work.Bytes = 500000000;
		R.Tick(10.0);
		TestTrue(TEXT("it says how far it is and how fast"), R.Updater->GetProgress().StartsWith(TEXT("27 %, 500 MB of 1.8 GB, 50 MB/s")));
		R.Updater->UpdateNow(R.NowS);
		TestEqual(TEXT("a second press does not start a second one"), R.Pc->Downloads, 1);
		R.Pc->Finish();
		R.Tick();
		TestTrue(TEXT("then it checks the file"), R.Step() == EOsdsUpdateStep::Checking && R.Pc->Hashes == 1);
		TestFalse(TEXT("not to be installed before the check is done"), R.Updater->Install());
		R.Pc->Finish();
		R.Tick();
		TestTrue(TEXT("then it waits, with the file locked"), R.Step() == EOsdsUpdateStep::Ready && R.Pc->bLocked);
		for (int32 i = 0; i < 50; ++i) R.Tick(60.0);
		TestTrue(TEXT("and starts nothing by itself"), R.Step() == EOsdsUpdateStep::Ready && R.Pc->Setups == 0);
		TestTrue(TEXT("Close and install starts the setup"), R.Updater->Install() && R.Pc->Setups == 1 && R.Step() == EOsdsUpdateStep::Started);
		TestTrue(TEXT("the note says so"), R.Pc->Note.IsSet() && R.Pc->Note->bStarted);
	}
	{
		// The new version starts: its setup goes, also when Windows holds it for a moment.
		FRig R;
		R.ToReady();
		R.Updater->Install();
		R.Pc->Work = IOsdsUpdateSystem::FWork();
		R.Again();
		R.Pc->bFilesLocked = true;
		R.Updater->CleanUp(TEXT("4.5.0"));
		R.Tick(10.0);
		TestTrue(TEXT("still held"), R.Pc->Saved > 0);
		R.Pc->bFilesLocked = false;
		R.Tick(10.0);
		TestTrue(TEXT("deleted"), R.Pc->Saved == 0 && !R.Pc->Note.IsSet());
		const int32 Deletes = R.Pc->Deletes;
		R.Tick(10.0);
		TestEqual(TEXT("once"), R.Pc->Deletes, Deletes);
	}
	{
		// The setup did not finish: the old version starts again.
		FRig R;
		R.ToReady();
		R.Updater->Install();
		R.Again();
		R.Updater->CleanUp(TEXT("4.4.0"));
		R.Offer();
		TestTrue(TEXT("it says that the update did not finish"), R.Updater->GetProblem().Contains(TEXT("did not finish")) && R.Updater->CanUpdate());
		R.Updater->UpdateNow(R.NowS);
		TestEqual(TEXT("the file is still here for another try"), R.Pc->Work.Bytes, static_cast<int64>(1819195162));
	}
	{
		FRig R;
		R.ToReady();
		R.Pc->bSetupStarts = false;
		TestFalse(TEXT("Windows refuses the setup: the game does not close"), R.Updater->Install());
		TestTrue(TEXT("it can be tried again, and nothing was started"), R.Step() == EOsdsUpdateStep::Ready && !R.Updater->GetProblem().IsEmpty() && !R.Pc->Note->bStarted);
		R.Pc->bSetupStarts = true;
		R.Pc->Facts.bSecondCopy = true;
		TestFalse(TEXT("not while a second copy runs"), R.Updater->Install());
		R.Pc->Facts.bSecondCopy = false;
		R.Pc->FreeWhereGameIs = 1000;
		TestFalse(TEXT("not without room"), R.Updater->Install());
		TestEqual(TEXT("no setup ran"), R.Pc->Setups, 0);
		R.Updater->Cancel();
		TestTrue(TEXT("the download can be thrown away"), R.Step() == EOsdsUpdateStep::Idle && R.Pc->Saved == 0 && !R.Pc->bLocked);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsUpdateBreaksTest, "OSDS.UI.Update.BreaksAndBadFiles", OsdsUpdateTest::Flags)
bool FOsdsUpdateBreaksTest::RunTest(const FString&)
{
	using namespace OsdsUpdateTest;
	{
		FRig R;
		R.Offer();
		R.Updater->UpdateNow(R.NowS);
		R.Pc->EndsAt = 700000000;
		R.Pc->EndsWith = EResult::Broken;
		R.Pc->Finish();
		R.Pc->Work.Bytes = 700000000;
		R.Tick();
		TestEqual(TEXT("a break: it waits"), R.Step(), EOsdsUpdateStep::Waiting);
		R.Tick(3.0);
		TestTrue(TEXT("and goes on from the bytes it has"), R.Step() == EOsdsUpdateStep::Downloading && R.Pc->Downloads == 2 && R.Pc->Work.Bytes == 700000000);
		// Offline for good: no byte more.
		for (int32 i = 0; i < 200 && R.Step() != EOsdsUpdateStep::Failed; ++i) { R.Pc->Finish(); R.Tick(5.0); }
		TestTrue(TEXT("offline: it gives up after some tries and keeps the bytes"), R.Step() == EOsdsUpdateStep::Failed && R.Pc->Downloads < 12 && R.Pc->Saved == 700000000);
		R.Pc->EndsAt = -1;
		R.Pc->EndsWith = EResult::Good;
		R.Updater->UpdateNow(R.NowS);
		TestTrue(TEXT("Try again goes on from there"), R.Step() == EOsdsUpdateStep::Downloading && R.Pc->Work.Bytes == 700000000);

		// The game closes and starts again in the middle.
		R.Pc->Work.Bytes = 900000000;
		R.Again();
		R.Updater->CleanUp(TEXT("4.4.0"));
		R.Offer();
		TestTrue(TEXT("a new start downloads nothing by itself"), R.Step() == EOsdsUpdateStep::Idle && !R.Pc->Work.bBusy);
		R.Updater->UpdateNow(R.NowS);
		TestTrue(TEXT("and goes on when asked"), R.Pc->Work.bBusy && R.Pc->Work.Bytes == 900000000);
		R.Updater->Cancel();
		TestTrue(TEXT("Cancel stops it and deletes it"), R.Step() == EOsdsUpdateStep::Idle && !R.Pc->Work.bBusy && R.Pc->Saved == 0 && !R.Pc->Note.IsSet());
	}
	{
		FRig R;
		R.Pc->DiskSha256 = OtherSum;
		R.ToReady();
		TestTrue(TEXT("a wrong SHA-256: deleted, never started"), R.Step() == EOsdsUpdateStep::Failed && R.Pc->Saved == 0 && !R.Updater->Install() && R.Pc->Setups == 0);
	}
	for (const EResult No : { EResult::BadAddress, EResult::Refused, EResult::InUse, EResult::NoFile })
	{
		FRig R;
		R.Offer();
		R.Updater->UpdateNow(R.NowS);
		R.Pc->EndsAt = 1700000000;
		R.Pc->EndsWith = No;
		R.Pc->Finish();
		R.Tick();
		TestTrue(TEXT("a no, or a file that is in use: it stops, and keeps the bytes and their note"), R.Step() == EOsdsUpdateStep::Failed && R.Pc->Saved == 1700000000 && R.Pc->Note.IsSet() && R.Pc->Downloads == 1);
		R.Updater->UpdateNow(R.NowS);
		TestTrue(TEXT("and goes on from them"), R.Step() == EOsdsUpdateStep::Downloading && R.Pc->Work.Bytes == 1700000000);
	}
	for (const EResult NotRead : { EResult::InUse, EResult::NoFile })
	{
		FRig R;
		R.Pc->HashEndsWith = NotRead;
		R.ToReady();
		TestTrue(TEXT("the finished file could not be read: kept, not called damaged, not started"), R.Step() == EOsdsUpdateStep::Failed && R.Pc->Saved == 1819195162
			&& R.Updater->GetProblem().Contains(TEXT("Another program")) && !R.Updater->Install() && R.Pc->Setups == 0);
		R.Pc->HashEndsWith = EResult::Good;
		R.Updater->UpdateNow(R.NowS);
		R.Pc->Finish();
		R.Tick();
		R.Pc->Finish();
		R.Tick();
		TestEqual(TEXT("and it is ready when the file is free"), R.Step(), EOsdsUpdateStep::Ready);
	}
	{
		FRig R;
		R.Offer();
		R.Updater->UpdateNow(R.NowS);
		R.Pc->EndsWith = EResult::BadAnswer;
		R.Pc->Finish();
		R.Tick();
		TestTrue(TEXT("another file than announced: it stops, tries no more and keeps nothing"), R.Step() == EOsdsUpdateStep::Failed && R.Pc->Saved == 0 && R.Pc->Downloads == 1);
	}
	{
		FRig R;
		R.Offer();
		R.Updater->UpdateNow(R.NowS);
		R.Pc->EndsAt = 5000;
		R.Pc->EndsWith = EResult::DiskFull;
		R.Pc->Finish();
		R.Tick();
		TestTrue(TEXT("a full drive: it says so and keeps the bytes"), R.Step() == EOsdsUpdateStep::Failed && R.Updater->GetProblem().Contains(TEXT("full")) && R.Pc->Saved == 5000);
	}
	{
		// Saved bytes of another version, or of a file that was replaced since.
		FRig R;
		R.Pc->Saved = 1000;
		FOsdsUpdateNote Old;
		Old.Version = TEXT("4.5.0");
		Old.Sha256 = OtherSum;
		Old.Size = 1819195162;
		R.Pc->Note = Old;
		R.Offer();
		TestEqual(TEXT("they are thrown away"), R.Pc->Saved, static_cast<int64>(0));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsUpdateWhoTest, "OSDS.UI.Update.WhoMayUpdate", OsdsUpdateTest::Flags)
bool FOsdsUpdateWhoTest::RunTest(const FString&)
{
	using namespace OsdsUpdateTest;
	for (const TCHAR* Mine : { TEXT("4.5.0"), TEXT("4.6.0"), TEXT("5.0") })
	{
		FRig R;
		R.Updater->SetOffer(OsdsUpdate::ParseRelease(GoodAnswer()), Mine);
		R.Updater->UpdateNow(R.NowS);
		TestTrue(FString::Printf(TEXT("no offer and no way down from %s"), Mine), !R.Updater->HasOffer() && R.Pc->Downloads == 0);
	}
	{
		FRig R;
		R.Pc->Facts.PerUserFolder.Reset();
		R.Offer();
		R.Updater->UpdateNow(R.NowS);
		TestTrue(TEXT("a zip copy gets the page, not a download"), R.Updater->HasOffer() && !R.Updater->CanUpdate() && R.Pc->Downloads == 0);
		R.Pc->Saved = 10;
		R.Updater->CleanUp(TEXT("4.4.0"));
		TestEqual(TEXT("and leaves an installed copy's download alone"), R.Pc->Saved, static_cast<int64>(10));
	}
	{
		FRig R;
		R.Pc->bSigned = false;
		R.Offer();
		R.Updater->UpdateNow(R.NowS);
		TestTrue(TEXT("no signature of the project: the page, not a download"), R.Updater->HasOffer() && !R.Updater->CanUpdate() && R.Pc->Downloads == 0 && R.Step() == EOsdsUpdateStep::Idle);
	}
	{
		// What happened is told once, however late.
		FRig R;
		R.ToReady();
		TestTrue(TEXT("ready is news"), R.Updater->HasNews());
		for (int32 i = 0; i < 50; ++i) R.Tick(60.0);
		TestTrue(TEXT("still after a long race"), R.Updater->HasNews());
		R.Updater->NewsTold();
		R.Tick();
		TestFalse(TEXT("told once"), R.Updater->HasNews());
	}
	{
		FRig R;
		R.Offer();
		TestFalse(TEXT("an offer is no news of the download"), R.Updater->HasNews());
		R.Updater->UpdateNow(R.NowS);
		R.Pc->EndsWith = EResult::DiskFull;
		R.Pc->Finish();
		R.Tick();
		TestTrue(TEXT("a stop is news"), R.Updater->HasNews());
		R.Updater->Cancel();
		TestFalse(TEXT("not after the player threw it away"), R.Updater->HasNews());
	}
	{
		FRig R;
		R.Offer();
		R.Pc->Facts.bSecondCopy = true;
		R.Updater->UpdateNow(R.NowS);
		TestTrue(TEXT("two copies at once: close the other"), R.Step() == EOsdsUpdateStep::Failed && R.Pc->Downloads == 0 && R.Updater->GetProblem().Contains(TEXT("twice")));
	}
	{
		FRig R;
		R.Offer();
		R.Pc->FreeWhereGameIs = 3000000000;
		R.Updater->UpdateNow(R.NowS);
		TestTrue(TEXT("no room: it says how much, before the first byte"), R.Step() == EOsdsUpdateStep::Failed && R.Pc->Downloads == 0 && R.Updater->GetProblem().Contains(TEXT("5.7 GB")) && R.Updater->GetProblem().Contains(TEXT("3.0 GB")));
		R.Pc->bOneDrive = false;
		R.Pc->FreeWhereGameIs = 4000000000;
		R.Pc->Free = 1000000000;
		R.Updater->UpdateNow(R.NowS);
		TestTrue(TEXT("two drives: each has its own need"), R.Pc->Downloads == 0 && R.Updater->GetProblem().Contains(TEXT("user folder")));
		R.Pc->Free = 3000000000;
		R.Updater->UpdateNow(R.NowS);
		TestEqual(TEXT("and enough on both is enough"), R.Pc->Downloads, 1);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsUpdateScreenTest, "OSDS.UI.Update.Screens", OsdsUpdateTest::Flags)
bool FOsdsUpdateScreenTest::RunTest(const FString&)
{
	using namespace OsdsUpdateTest;
	OsdsUpdateMenu::FView V;
	V.Current = TEXT("4.4.0");
	auto Rows = [&V]()
	{
		TArray<EOsdsUpdateRow> Out;
		for (const OsdsUpdateMenu::FRow& R : OsdsUpdateMenu::Make(V).Rows) Out.Add(R.Row);
		return Out;
	};
	for (const EOsdsVersionState S : { EOsdsVersionState::NotAsked, EOsdsVersionState::Asking, EOsdsVersionState::NoAnswer, EOsdsVersionState::UpToDate })
	{
		V.State = S;
		TestTrue(TEXT("the version is on the screen"), OsdsUpdateMenu::Make(V).Title.Contains(TEXT("4.4.0")));
		TestFalse(TEXT("nothing to update to"), Rows().Contains(EOsdsUpdateRow::Update));
		TestEqual(TEXT("Check now, unless it is asking"), Rows().Contains(EOsdsUpdateRow::CheckNow), S != EOsdsVersionState::Asking);
	}
	V.State = EOsdsVersionState::Newer;
	V.Offer = OsdsUpdate::ParseRelease(GoodAnswer());
	V.bCanUpdate = true;
	{
		const OsdsUpdateMenu::FPage P = OsdsUpdateMenu::Make(V);
		TestTrue(TEXT("both versions and the size"), P.Title.Contains(TEXT("4.5.0")) && P.Help.Contains(TEXT("4.4.0")) && P.Help.Contains(TEXT("1.8 GB")));
		TestTrue(TEXT("what is new"), P.Rows[0].Item.Detail.Contains(TEXT("One clean road.")));
		TestTrue(TEXT("Update now, Later, See what's new"), Rows() == TArray<EOsdsUpdateRow>({ EOsdsUpdateRow::Update, EOsdsUpdateRow::Later, EOsdsUpdateRow::WhatsNew }));
	}
	for (const EOsdsUpdateStep S : { EOsdsUpdateStep::Downloading, EOsdsUpdateStep::Waiting, EOsdsUpdateStep::Checking })
	{
		V.Step = S;
		TestTrue(TEXT("while it works: play on, or cancel"), Rows()[0] == EOsdsUpdateRow::KeepPlaying && Rows()[1] == EOsdsUpdateRow::Cancel && !Rows().Contains(EOsdsUpdateRow::Install));
	}
	V.Step = EOsdsUpdateStep::Ready;
	V.bInRace = true;
	TestTrue(TEXT("a stray A does not close the game"), Rows()[0] == EOsdsUpdateRow::Later && Rows().Contains(EOsdsUpdateRow::Install));
	TestTrue(TEXT("in a race it says that the race ends"), OsdsUpdateMenu::Make(V).Help.Contains(TEXT("race")));
	V.Step = EOsdsUpdateStep::Failed;
	V.Problem = TEXT("The drive is full.");
	TestTrue(TEXT("why it stopped"), OsdsUpdateMenu::Make(V).Rows[0].Item.Detail.StartsWith(V.Problem));
	V.Step = EOsdsUpdateStep::Idle;
	V.bCanUpdate = false;
	V.Kind = EOsdsInstallKind::Portable;
	TestTrue(TEXT("a zip copy: the page and what to do"), Rows()[0] == EOsdsUpdateRow::Page && !Rows().Contains(EOsdsUpdateRow::Update) && OsdsUpdateMenu::Make(V).Rows[0].Item.Detail.Contains(TEXT("zip")));

	// The start screen and the pause menu.
	auto StartHas = [](const FString& Notice) { return OsdsStartScreen::Rows(TEXT("Ocean Drive"), TEXT("Car"), Notice).ContainsByPredicate([](const OsdsStartScreen::FRow& R) { return R.Row == EOsdsStartRow::Update; }); };
	TestFalse(TEXT("no new version, no row"), StartHas(FString()));
	TestTrue(TEXT("a new version has a row"), StartHas(OsdsUpdateMenu::Notice(TEXT("4.5.0"), TEXT("4.4.0"))));
	const FString Offered = OsdsUpdateMenu::Notice(TEXT("4.5.0"), TEXT("4.4.0"));
	auto Note = [&Offered](EOsdsUpdateStep S) { return OsdsUpdateMenu::StartNote(S, TEXT("4.5.0"), Offered); };
	TestEqual(TEXT("the start screen offers it"), Note(EOsdsUpdateStep::Idle), Offered);
	TestTrue(TEXT("then follows it"), Note(EOsdsUpdateStep::Downloading).Contains(TEXT("downloading")) && Note(EOsdsUpdateStep::Ready).Contains(TEXT("Install")) && Note(EOsdsUpdateStep::Failed).Contains(TEXT("stopped")));
	TestTrue(TEXT("a line in the drive only for ready and stopped"), !OsdsUpdateMenu::News(EOsdsUpdateStep::Ready, TEXT("4.5.0")).IsEmpty() && !OsdsUpdateMenu::News(EOsdsUpdateStep::Failed, TEXT("4.5.0")).IsEmpty()
		&& OsdsUpdateMenu::News(EOsdsUpdateStep::Downloading, TEXT("4.5.0")).IsEmpty());
	TestEqual(TEXT("Continue stays first"), OsdsStartScreen::Rows(TEXT("Ocean Drive"), TEXT("Car"), TEXT("x"))[0].Row, EOsdsStartRow::Continue);
	TestTrue(TEXT("Settings has the version"), SOsdsPauseMenu::Rows(3).ContainsByPredicate([](const SOsdsPauseMenu::FRowInfo& R) { return R.Row == EOsdsMenuRow::Version; }));
	TestTrue(TEXT("the version text"), OsdsUpdateMenu::VersionText().EndsWith(UOsdsVersionSubsystem::CurrentVersion()) && !UOsdsVersionSubsystem::CurrentVersion().IsEmpty());
	return true;
}

#if PLATFORM_WINDOWS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsUpdateFileTest, "OSDS.UI.Update.FileOnDisk", OsdsUpdateTest::Flags)
bool FOsdsUpdateFileTest::RunTest(const FString&)
{
	const FString Dir = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Automation") / TEXT("Update"));
	const FString File = Dir / TEXT("abc.bin");
	if (!TestTrue(TEXT("a small file"), FFileHelper::SaveStringToFile(TEXT("abc"), *File, FFileHelper::EEncodingOptions::ForceAnsi))) return false;
	char Hex[65];
	void* Locked = OsdsUpdateWin::OpenLocked(*File);
	std::atomic<long long> Bytes{ 0 };
	TestTrue(TEXT("SHA-256 of abc (FIPS 180-2)"), OsdsUpdateWin::Hash(Locked, nullptr, &Bytes, Hex)
		&& FString(ANSI_TO_TCHAR(Hex)) == TEXT("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") && Bytes == 3);
	TestFalse(TEXT("a locked file cannot be swapped"), IPlatformFile::GetPlatformPhysical().DeleteFile(*File));
	OsdsUpdateWin::CloseLocked(Locked);
	TestTrue(TEXT("and is free again after it"), IPlatformFile::GetPlatformPhysical().DeleteFile(*File));
	TestTrue(TEXT("no file, no lock"), OsdsUpdateWin::OpenLocked(*File) == nullptr);
	IFileManager::Get().DeleteDirectory(*Dir);
	return true;
}
#endif

#endif
