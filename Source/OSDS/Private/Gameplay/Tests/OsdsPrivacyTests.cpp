// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Dom/JsonObject.h"
#include "Gameplay/OsdsPreferences.h"
#include "HAL/FileManager.h"
#include "Internationalization/Regex.h"
#include "Misc/Crc.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Vehicle/CarDefinitionLoader.h"

/*
 * Privacy (project owner, 2026-11-14): no person's name, e-mail address or account name may appear
 * in the game or in the repository. The words are kept here only as CRC-32 values (FCrc::MemCrc32 of
 * the lower-case UTF-8 word), so this test does not write them either. It reads every text file of
 * the checkout (not Saved, Intermediate, Binaries, DerivedDataCache, node_modules, build, tools, or a
 * folder that is another git repository), splits it into words of letters and digits, and fails on
 * each word whose CRC is in the list, with the file and the line. Add a word: put its CRC in PrivateWordCrcs.
 * Map data and third-party texts (data/tiles, data/map, data/knowledge/places, data/observed, licenses,
 * helper/vendor) are not read: a street or an author there may have the same name.
 *
 * NoLocalFiles (issue #267): the data that ships (Content and data, .json) names no folder of somebody's PC and
 * no photo file as a camera or phone names it; both came in with a note on where a shape was read from.
 */
namespace
{
	const uint32 PrivateWordCrcs[] = {
		0xFEF0BE8Fu, // the project owner's first name
		0xAFE23AF2u, // the project owner's e-mail domain
		0x23586CDAu, // the project owner's account name
		0x3A1A6340u, // the project owner's other account name
	};

	uint32 WordCrc(const FString& Word)
	{
		const FTCHARToUTF8 Utf8(*Word.ToLower());
		return FCrc::MemCrc32(Utf8.Get(), Utf8.Length());
	}

	bool IsPrivate(uint32 Crc)
	{
		for (const uint32 Private : PrivateWordCrcs)
		{
			if (Private == Crc) return true;
		}
		return false;
	}

	bool IsTextFile(const FString& Path)
	{
		static const TCHAR* Extensions[] = {
			TEXT("md"), TEXT("txt"), TEXT("json"), TEXT("jsonl"), TEXT("ini"), TEXT("cpp"), TEXT("h"), TEXT("cs"), TEXT("ps1"),
			TEXT("sh"), TEXT("py"), TEXT("mjs"), TEXT("js"), TEXT("html"), TEXT("css"), TEXT("xml"), TEXT("yml"), TEXT("yaml"),
			TEXT("iss"), TEXT("csv"), TEXT("uproject"), TEXT("gitignore"), TEXT("gitattributes"), TEXT("editorconfig"),
		};
		const FString Extension = FPaths::GetExtension(Path).ToLower();
		for (const TCHAR* Text : Extensions)
		{
			if (Extension == Text) return true;
		}
		return false;
	}

	void FindFiles(const FString& Root, const FString& Dir, bool bTop, TArray<FString>& Out)
	{
		static const TCHAR* SkipPaths[] = {
			TEXT("data/tiles"), TEXT("data/map"), TEXT("data/knowledge/places"), TEXT("data/observed"), TEXT("licenses"), TEXT("helper/vendor"),
		};
		const FString Relative = Dir.RightChop(Root.Len()).Replace(TEXT("\\"), TEXT("/")).TrimChar(TEXT('/'));
		for (const TCHAR* S : SkipPaths)
		{
			if (Relative.Equals(S, ESearchCase::IgnoreCase)) return;
		}
		static const TCHAR* Skip[] = {
			TEXT("Saved"), TEXT("Intermediate"), TEXT("Binaries"), TEXT("DerivedDataCache"), TEXT("node_modules"), TEXT("build"),
			TEXT("tools"), TEXT(".git"), TEXT(".vs"), TEXT(".cache"), TEXT("__pycache__"),
		};
		if (!bTop && FPaths::DirectoryExists(FPaths::Combine(Dir, TEXT(".git")))) return; // another repository
		if (!bTop && FPaths::FileExists(FPaths::Combine(Dir, TEXT(".git")))) return;      // another worktree
		TArray<FString> Names;
		IFileManager::Get().FindFiles(Names, *FPaths::Combine(Dir, TEXT("*")), /*Files=*/ true, /*Directories=*/ false);
		for (const FString& Name : Names)
		{
			if (IsTextFile(Name)) Out.Add(FPaths::Combine(Dir, Name));
		}
		Names.Reset();
		IFileManager::Get().FindFiles(Names, *FPaths::Combine(Dir, TEXT("*")), /*Files=*/ false, /*Directories=*/ true);
		for (const FString& Name : Names)
		{
			bool bSkip = false;
			for (const TCHAR* S : Skip) bSkip |= Name.Equals(S, ESearchCase::IgnoreCase);
			if (!bSkip) FindFiles(Root, FPaths::Combine(Dir, Name), false, Out);
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPrivacyNoPrivateWordsTest, "OSDS.Privacy.NoPrivateWords",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsPrivacyNoPrivateWordsTest::RunTest(const FString& Parameters)
{
	const FString Root = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	TArray<FString> Files;
	FindFiles(Root, Root, true, Files);
	TestTrue(TEXT("found the checkout's text files"), Files.Num() > 100);
	int32 Hits = 0;
	for (const FString& File : Files)
	{
		if (IFileManager::Get().FileSize(*File) > 20 * 1024 * 1024) continue;
		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *File)) continue;
		// The owner explicitly signed the 4.1 story. Allow just that standalone
		// first-name signature once, leaving all other words and files checked.
		bool bSignatureAvailable = File.RightChop(Root.Len()) == TEXT("docs/release/notes/4.1.0.md");
		int32 Line = 1;
		FString Word;
		for (int32 i = 0; i <= Text.Len(); ++i)
		{
			const TCHAR C = i < Text.Len() ? Text[i] : TEXT(' ');
			if (FChar::IsAlnum(C))
			{
				Word.AppendChar(C);
				continue;
			}
			if (Word.Len() >= 4 && Word.Len() <= 24 && IsPrivate(WordCrc(Word)))
			{
				const int32 Start = i - Word.Len();
				if (bSignatureAvailable && WordCrc(Word) == 0xFEF0BE8Fu && Start >= 3 &&
					Text.Mid(Start - 3, 3) == TEXT("\n— ") && (C == TEXT('\r') || C == TEXT('\n')))
				{
					bSignatureAvailable = false;
				}
				else
				{
					AddError(FString::Printf(TEXT("%s:%d has a private word (a person's name, e-mail or account); write \"the project owner\" or \"Miata\""),
						*File.RightChop(Root.Len()), Line));
					++Hits;
				}
			}
			Word.Reset();
			if (C == TEXT('\n')) ++Line;
		}
	}
	AddInfo(FString::Printf(TEXT("PRIVACY %d files read, %d private words"), Files.Num(), Hits));
	return true;
}

/*
 * A renamed car keeps the player's choices: the saved "car" and "seat_<id>" move to the new id, once,
 * and nothing else changes. The built-in table points at car files that exist, and CarIdCrc is the
 * standard CRC-32 (the table's values were made with zlib.crc32 of the UTF-8 id).
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPreferencesRenamedCarTest, "OSDS.Gameplay.Preferences.RenamedCarIds",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsPreferencesRenamedCarTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("CarIdCrc is zlib's CRC-32"), OsdsPreferences::CarIdCrc(TEXT("nb2001_lowered")), 0x020BBE52u);
	TestEqual(TEXT("CarIdCrc of a test id"), OsdsPreferences::CarIdCrc(TEXT("old_test_car")), 0x6558FE77u);

	const TArray<FString> Cars = FOsdsCarDefinitionLoader::FindAvailableIds();
	for (const TPair<uint32, FString>& Renamed : OsdsPreferences::RenamedCarIds())
	{
		TestTrue(FString::Printf(TEXT("the renamed car %s exists"), *Renamed.Value), Cars.Contains(Renamed.Value));
		for (const FString& Car : Cars)
		{
			TestNotEqual(FString::Printf(TEXT("no car file still has the retired id of %s"), *Renamed.Value), OsdsPreferences::CarIdCrc(Car), Renamed.Key);
		}
	}

	const TMap<uint32, FString> Table = { { OsdsPreferences::CarIdCrc(TEXT("old_test_car")), TEXT("new_test_car") } };
	FJsonObject Doc;
	Doc.SetStringField(TEXT("car"), TEXT("old_test_car"));
	Doc.SetStringField(TEXT("seat_old_test_car"), TEXT("10,20,30,0"));
	Doc.SetStringField(TEXT("seat_mustang65"), TEXT("1,2,3,4"));
	Doc.SetStringField(TEXT("gearbox"), TEXT("manual"));
	TestTrue(TEXT("the first load migrates"), OsdsPreferences::MigrateCarIds(Doc, Table));
	FString Value;
	TestTrue(TEXT("car moved"), Doc.TryGetStringField(TEXT("car"), Value) && Value == TEXT("new_test_car"));
	TestTrue(TEXT("seat moved"), Doc.TryGetStringField(TEXT("seat_new_test_car"), Value) && Value == TEXT("10,20,30,0"));
	TestFalse(TEXT("old seat key gone"), Doc.HasField(TEXT("seat_old_test_car")));
	TestTrue(TEXT("other seats kept"), Doc.TryGetStringField(TEXT("seat_mustang65"), Value) && Value == TEXT("1,2,3,4"));
	TestTrue(TEXT("other choices kept"), Doc.TryGetStringField(TEXT("gearbox"), Value) && Value == TEXT("manual"));
	TestFalse(TEXT("the second load changes nothing"), OsdsPreferences::MigrateCarIds(Doc, Table));

	FJsonObject Both;
	Both.SetStringField(TEXT("seat_old_test_car"), TEXT("1,1,1,1"));
	Both.SetStringField(TEXT("seat_new_test_car"), TEXT("2,2,2,2"));
	OsdsPreferences::MigrateCarIds(Both, Table);
	TestTrue(TEXT("a seat already saved for the new id wins"), Both.TryGetStringField(TEXT("seat_new_test_car"), Value) && Value == TEXT("2,2,2,2"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPrivacyNoLocalFilesTest, "OSDS.Privacy.NoLocalFiles",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsPrivacyNoLocalFilesTest::RunTest(const FString& Parameters)
{
	// A drive letter that no letter or digit comes before ("https://" is none), then a slash; a home folder; a camera's file name.
	const FRegexPattern Local(TEXT("(^|[^A-Za-z0-9])[A-Za-z]:[\\\\/]+[A-Za-z0-9_]|[\\\\/](Users|home)[\\\\/]+[A-Za-z0-9_]|(IMG|DSC|DSCN|PXL|DJI)_?[0-9]{4}"));
	// A public web address may have a "home" page (arcgis.com/home/item.html): it is taken out of the line first.
	const FRegexPattern Web(TEXT("https?://[^\\s\"'<>]+"));
	auto Finds = [&Local, &Web](const FString& Line)
	{
		FString Rest;
		int32 From = 0;
		FRegexMatcher Address(Web, Line);
		while (Address.FindNext())
		{
			Rest += Line.Mid(From, Address.GetMatchBeginning() - From) + TEXT(" ");
			From = Address.GetMatchEnding();
		}
		Rest += Line.Mid(From);
		FRegexMatcher Match(Local, Rest);
		return Match.FindNext();
	};
	for (const TCHAR* Bad : { TEXT("(D:\\\\folder\\\\photos)"), TEXT("C:/folder/x.png"), TEXT("see /home/me/x"), TEXT("close-up of IMG_0001"),
		TEXT("https://example.org/a and C:/folder/x.png"), TEXT("file:///home/me/x") })
	{
		TestTrue(FString::Printf(TEXT("the rule sees %s"), Bad), Finds(Bad));
	}
	for (const TCHAR* Good : { TEXT("https://example.org/a"), TEXT("\"https://example.org/home/item.html?id=1\","), TEXT("ratio 3:1/2"), TEXT("data/art/x.png"), TEXT("owner's reference photos") })
	{
		TestFalse(FString::Printf(TEXT("the rule leaves %s"), Good), Finds(Good));
	}

	const FString Root = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	TArray<FString> Files;
	for (const TCHAR* Folder : { TEXT("Content"), TEXT("data") }) FindFiles(Root, FPaths::Combine(Root, Folder), false, Files);
	bool bCars = false;
	int32 Read = 0;
	for (const FString& File : Files)
	{
		if (FPaths::GetExtension(File).ToLower() != TEXT("json") || IFileManager::Get().FileSize(*File) > 20 * 1024 * 1024) continue;
		TArray<FString> Lines;
		if (!FFileHelper::LoadFileToStringArray(Lines, *File)) continue;
		++Read;
		bCars |= File.EndsWith(TEXT("Vehicles/CarPresentation.json"));
		for (int32 i = 0; i < Lines.Num(); ++i)
		{
			// The line is not written to the log: it may hold what must stay private.
			if (Finds(Lines[i])) AddError(FString::Printf(TEXT("%s:%d names a folder or a photo of somebody's PC"), *File.RightChop(Root.Len()), i + 1));
		}
	}
	TestTrue(FString::Printf(TEXT("the shipped data was read (%d files)"), Read), Read > 20);
	TestTrue(TEXT("with Content/Vehicles/CarPresentation.json"), bCars);
	return true;
}

#endif
