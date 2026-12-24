// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsTracks.h"

#include "Dom/JsonObject.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OsdsGeo.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTransitions.h"
#include "HAL/PlatformMisc.h"
#include "Misc/Crc.h"

namespace
{
	// Off: osds.World.SeamWeb.Tracks (on) does this job now. Not before OSDS.Network.Tracks.AcrossSteps passes with it on: the first version of these rules left a
	// 13 cm lip at Bristol's bottom edge (docs/transitions.md, Paved joins, rule 7).
	TAutoConsoleVariable<int32> CVarOvalRules(TEXT("osds.World.OvalRules"), 0,
		TEXT("1: on a banked oval only the lap owns the ground; pit links, road courses and streets yield to it. 0 (default): as in 4.2. Read when a Tile is built."));

	// #289: the shelf is part of the source ground (OsdsTileBuilder::ShelveOval), laid before anything is built. It comes
	// from the bundled heights alone, so a Tile's edge gets it in both Tiles, and roads and buildings beside the wall stand
	// on it. Laid on the finished ground instead, it had a notch at every Seam and left them in pits.
	TAutoConsoleVariable<int32> CVarOvalShelf(TEXT("osds.World.OvalShelf"), 1,
		TEXT("1 (default): outside a banked oval's wall the ground stays level to the stands, then eases down to the ground there. 0: the run-off's fill alone, as in 4.2. Read when a Tile is built."));

	// On since 4.4: OSDS.World.SeamWeb.OvalApron measures it at Bristol, Tennessee and Daytona Beach, Florida.
	TAutoConsoleVariable<int32> CVarOvalApron(TEXT("osds.World.OvalApron"), 1,
		TEXT("Pave the apron inside a banked oval's bottom edge, in new tiles (needs osds.World.SeamWeb.Tracks): 1 on (default), 0 off, as in 4.3."));
	// No track's apron width is in data/tracks. Within ApronGroundM (8 m), where the ground holds the oval's surface fully (estimate).
	constexpr double OvalApronWidthM = 6.0;

	double Smooth01(double T)
	{
		T = FMath::Clamp(T, 0.0, 1.0);
		return T * T * (3.0 - 2.0 * T);
	}

	bool ReadLatLon(const TSharedPtr<FJsonObject>& O, const TCHAR* Field, double& OutLon, double& OutLat)
	{
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (!O->TryGetArrayField(Field, A) || A->Num() != 2) return false;
		OutLat = (*A)[0]->AsNumber();
		OutLon = (*A)[1]->AsNumber();
		return FMath::IsFinite(OutLat) && FMath::IsFinite(OutLon) && FMath::Abs(OutLat) <= 82.0 && FMath::Abs(OutLon) <= 180.0;
	}

	// FNV-1a, 64 bit (OsdsTracks::NameHash).
	constexpr uint64 NameHashStart = 0xcbf29ce484222325ull;
	constexpr uint64 NameHashStep(uint64 Hash, TCHAR Ch) { return (Hash ^ static_cast<uint64>(Ch)) * 0x100000001b3ull; }

	/** A list of hashes, each 16 hexadecimal digits. */
	void ReadHashes(const TSharedPtr<FJsonObject>& O, const TCHAR* Field, TArray<uint64>& Out)
	{
		TArray<FString> Texts;
		O->TryGetStringArrayField(Field, Texts);
		for (const FString& Text : Texts) Out.Add(FCString::Strtoui64(*Text, nullptr, 16));
	}

	/** Resampling step of a loop in a tile frame (m). */
	constexpr double LoopStepM = 5.0;               // (estimate)
	constexpr double LoopSmoothM = 20.0;           // the resampled line's smoothing (estimate)
	/** Half the arc over which the loop's curvature is read (m): longer than a dogleg's kink (estimate). */
	constexpr double CurveArcM = 40.0;
	/** Half-width of the banking transition filter, in metres (a visual geometry estimate). */
	constexpr double BankTransitionM = 40.0;
	/** ... and at least this share of the lap (a superspeedway's long ease-in; estimate). */
	constexpr double BankTransitionLapFraction = 0.04;
}

uint64 OsdsTracks::NameHash(const FString& Name)
{
	uint64 Hash = NameHashStart;
	bool bGap = false, bAny = false;
	for (const TCHAR Ch : Name)
	{
		if (!FChar::IsAlnum(Ch)) { bGap = bAny; continue; }
		if (bGap) Hash = NameHashStep(Hash, TEXT(' '));
		Hash = NameHashStep(Hash, FChar::ToLower(Ch));
		bGap = false;
		bAny = true;
	}
	return Hash;
}

bool OsdsTracks::IsRacewayClass(const FString& Class)
{
	return Class == RacewayClass;
}

bool OsdsTracks::IsPitName(const FString& Name)
{
	return Name.Contains(TEXT("pit "), ESearchCase::IgnoreCase) || Name.EndsWith(TEXT("pit"), ESearchCase::IgnoreCase)
		|| Name.Contains(TEXT("pitlane"), ESearchCase::IgnoreCase) || Name.Contains(TEXT("pit-"), ESearchCase::IgnoreCase);
}

bool FOsdsTrack::IsConcreteAt(double Lon, double Lat, double CurvaturePerM) const
{
	if (bConcrete) return true;
	if (bConcreteTurns && FMath::Abs(CurvaturePerM) > 1.0 / ConcreteTurnRadiusM) return true;
	const double Kx = 111320.0 * FMath::Cos(FMath::DegreesToRadians(Lat)), Ky = 110540.0;
	for (const TArray<FVector2d>& Line : ConcreteSectionsLonLat)
	{
		for (int32 i = 0; i + 1 < Line.Num(); ++i)
		{
			const FVector2d A((Line[i].X - Lon) * Kx, (Line[i].Y - Lat) * Ky), B((Line[i + 1].X - Lon) * Kx, (Line[i + 1].Y - Lat) * Ky);
			const FVector2d AB = B - A;
			const double T = FMath::Clamp(-FVector2d::DotProduct(A, AB) / FMath::Max(AB.SizeSquared(), 1.0e-6), 0.0, 1.0);
			if ((A + AB * T).Size() <= ConcreteReachM) return true;
		}
	}
	return false;
}

FString OsdsTracks::DataPath()
{
	return FPaths::Combine(OsdsTileData::RepositoryRoot(), TEXT("data"), TEXT("tracks"), TEXT("tracks.json"));
}

TArray<FOsdsTrack> OsdsTracks::Parse(const FString& Json, FString* OutError)
{
	TArray<FOsdsTrack> Out;
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
	const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid() || !Root->TryGetArrayField(TEXT("tracks"), Rows))
	{
		if (OutError) *OutError = TEXT("tracks.json: expected {\"tracks\": [...]}");
		return Out;
	}
	for (const TSharedPtr<FJsonValue>& V : *Rows)
	{
		const TSharedPtr<FJsonObject> O = V.IsValid() ? V->AsObject() : nullptr;
		if (!O.IsValid()) continue;
		FOsdsTrack T;
		if (!O->TryGetStringField(TEXT("id"), T.Id) || !O->TryGetStringField(TEXT("name"), T.Name)) continue;
		if (!ReadLatLon(O, TEXT("start"), T.StartLon, T.StartLat)) continue;
		O->TryGetStringField(TEXT("place"), T.Place);
		O->TryGetStringField(TEXT("note"), T.Note);
		ReadHashes(O, TEXT("old_names"), T.OldNames);
		ReadHashes(O, TEXT("old_words"), T.OldWords);
		ReadHashes(O, TEXT("old_starts"), T.OldStarts);
		ReadHashes(O, TEXT("old_ids"), T.OldIds);
		O->TryGetStringField(TEXT("street"), T.Street);
		const FString Kind = O->GetStringField(TEXT("kind"));
		T.Kind = Kind == TEXT("oval") ? EOsdsTrackKind::Oval : Kind == TEXT("street") ? EOsdsTrackKind::Street : EOsdsTrackKind::Road;
		O->TryGetNumberField(TEXT("length_mi"), T.LengthMi);
		O->TryGetNumberField(TEXT("mapped_mi"), T.MappedMi);
		T.bHasBearing = O->TryGetNumberField(TEXT("bearing"), T.BearingDeg) && FMath::IsFinite(T.BearingDeg);
		if (!ReadLatLon(O, TEXT("centre"), T.CentreLon, T.CentreLat)) { T.CentreLon = T.StartLon; T.CentreLat = T.StartLat; }
		O->TryGetNumberField(TEXT("width_m"), T.WidthM);
		O->TryGetStringField(TEXT("surface"), T.Surface);
		T.bConcrete = T.Surface == TEXT("concrete");
		double Repave = 0.0;
		if (O->TryGetNumberField(TEXT("repave_year"), Repave) && Repave > 1900.0) T.RepaveYear = static_cast<int32>(Repave);
		const TSharedPtr<FJsonObject>* Concrete = nullptr;
		if (T.Surface == TEXT("mixed") && O->TryGetObjectField(TEXT("concrete"), Concrete))
		{
			(*Concrete)->TryGetBoolField(TEXT("turns"), T.bConcreteTurns);
			const TArray<TSharedPtr<FJsonValue>>* Sections = nullptr;
			if ((*Concrete)->TryGetArrayField(TEXT("sections"), Sections))
			{
				for (const TSharedPtr<FJsonValue>& Section : *Sections)
				{
					TArray<FVector2d>& Line = T.ConcreteSectionsLonLat.AddDefaulted_GetRef();
					for (const TSharedPtr<FJsonValue>& P : Section->AsArray())
					{
						const TArray<TSharedPtr<FJsonValue>>& LL = P->AsArray();
						if (LL.Num() == 2) Line.Add(FVector2d(LL[1]->AsNumber(), LL[0]->AsNumber()));
					}
					if (Line.Num() < 2) T.ConcreteSectionsLonLat.Pop();
				}
			}
		}
		O->TryGetBoolField(TEXT("auto"), T.bMapped);
		T.WidthM = T.WidthM > 0.0 ? FMath::Clamp(T.WidthM, 6.0, 30.0) : 0.0;
		// The driven course: a road course's own line, else an oval's loop (read raw here: the banked loop below
		// needs banking figures, the course does not). A road course on an oval (the Roval) has the oval's loop
		// for its banking only: its course is routed (scripts/tracks/curate.py).
		for (const TCHAR* Field : { TEXT("course"), TEXT("loop") })
		{
			const TArray<TSharedPtr<FJsonValue>>* Course = nullptr;
			if (!T.CourseLonLat.IsEmpty() || (FCString::Strcmp(Field, TEXT("loop")) == 0 && T.Kind != EOsdsTrackKind::Oval)) continue;
			if (!O->TryGetArrayField(Field, Course) || Course->Num() < 8) continue;
			for (const TSharedPtr<FJsonValue>& P : *Course)
			{
				const TArray<TSharedPtr<FJsonValue>>& LL = P->AsArray();
				if (LL.Num() == 2) T.CourseLonLat.Add(FVector2d(LL[1]->AsNumber(), LL[0]->AsNumber()));
			}
		}
		FString BoundsLine;
		T.bYellowInsideLine = O->TryGetStringField(TEXT("out_of_bounds_line"), BoundsLine) && BoundsLine == TEXT("yellow");
		const TArray<TSharedPtr<FJsonValue>>* Loop = nullptr;
		if (O->TryGetNumberField(TEXT("bank_turn_deg"), T.BankTurnDeg) && O->TryGetArrayField(TEXT("loop"), Loop) && Loop->Num() >= 8)
		{
			O->TryGetNumberField(TEXT("bank_front_deg"), T.BankFrontDeg);
			O->TryGetNumberField(TEXT("bank_back_deg"), T.BankBackDeg);
			if (FVector2d At; ReadLatLon(O, TEXT("bank_at"), At.X, At.Y)) T.BankFrontLonLat = At;
			// Progressive banking, [bottom, top] in degrees: the spread across the surface.
			auto ReadSpread = [&O](const TCHAR* Field, double& OutSpread)
			{
				const TArray<TSharedPtr<FJsonValue>>* Range = nullptr;
				double Low = 0.0, High = 0.0;
				if (O->TryGetArrayField(Field, Range) && Range->Num() == 2 && (*Range)[0]->TryGetNumber(Low) && (*Range)[1]->TryGetNumber(High)
					&& Low >= 0.0 && High >= Low && High <= 35.0)
				{
					OutSpread = High - Low;
				}
			};
			ReadSpread(TEXT("bank_turn_range_deg"), T.BankTurnSpreadDeg);
			ReadSpread(TEXT("bank_straight_range_deg"), T.BankStraightSpreadDeg);
			for (const TSharedPtr<FJsonValue>& P : *Loop)
			{
				const TArray<TSharedPtr<FJsonValue>>& LL = P->AsArray();
				if (LL.Num() == 2) T.LoopLonLat.Add(FVector2d(LL[1]->AsNumber(), LL[0]->AsNumber()));
			}
			T.bBanked = T.LoopLonLat.Num() >= 8;
			const TSharedPtr<FJsonObject>* Profile = nullptr;
			const TArray<TSharedPtr<FJsonValue>>* Degrees = nullptr;
			if (T.bBanked && O->TryGetObjectField(TEXT("bank_profile"), Profile) &&
				(*Profile)->TryGetArrayField(TEXT("degrees"), Degrees) && Degrees->Num() >= 8)
			{
				for (const TSharedPtr<FJsonValue>& Sample : *Degrees)
				{
					double Angle = 0.0;
					if (!Sample->TryGetNumber(Angle) || !FMath::IsFinite(Angle) || Angle < 0.0 || Angle > 35.0) // no US oval is banked past 33 deg (Talladega); the margin is an estimate
					{
						T.BankProfileDeg.Reset();
						break;
					}
					T.BankProfileDeg.Add(Angle);
				}
			}
		}
		// A road course's measured cross-slope along its course.
		const TSharedPtr<FJsonObject>* Cross = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* Rise = nullptr;
		if (!T.CourseLonLat.IsEmpty() && O->TryGetObjectField(TEXT("cross_profile"), Cross) && (*Cross)->TryGetArrayField(TEXT("rise_right_deg"), Rise))
		{
			(*Cross)->TryGetNumberField(TEXT("spacing_m"), T.CourseProfileStepM);
			(*Cross)->TryGetNumberField(TEXT("length_m"), T.CourseProfileLengthM);
			for (const TSharedPtr<FJsonValue>& RiseV : *Rise)
			{
				double Deg = 0.0;
				if (!RiseV->TryGetNumber(Deg) || !FMath::IsFinite(Deg) || FMath::Abs(Deg) > 20.0) { T.CourseRiseRightDeg.Reset(); break; } // past any road course's camber (estimate)
				T.CourseRiseRightDeg.Add(Deg);
			}
			if (T.CourseProfileStepM < 1.0) T.CourseRiseRightDeg.Reset();
		}
		const TArray<TSharedPtr<FJsonValue>>* Sources = nullptr;
		if (O->TryGetArrayField(TEXT("sources"), Sources)) for (const TSharedPtr<FJsonValue>& S : *Sources) T.Sources.Add(S->AsString());
		Out.Add(MoveTemp(T));
	}
	return Out;
}

const TArray<FOsdsTrack>& OsdsTracks::All()
{
	static const TArray<FOsdsTrack> Tracks = []()
	{
		FString Json, Error;
		TArray<FOsdsTrack> Loaded;
		if (FFileHelper::LoadFileToString(Json, *DataPath())) Loaded = Parse(Json, &Error);
		if (Loaded.IsEmpty()) UE_LOG(LogTemp, Warning, TEXT("No race tracks from %s %s"), *DataPath(), *Error);
		return Loaded;
	}();
	return Tracks;
}

FString OsdsTracks::MappedDataPath()
{
	return FPaths::Combine(OsdsTileData::RepositoryRoot(), TEXT("data"), TEXT("tracks"), TEXT("raceways.json"));
}

const TArray<FOsdsTrack>& OsdsTracks::Mapped()
{
	static const TArray<FOsdsTrack> Tracks = []()
	{
		FString Json, Error;
		TArray<FOsdsTrack> Loaded;
		if (FFileHelper::LoadFileToString(Json, *MappedDataPath())) Loaded = Parse(Json, &Error);
		// Only what the file says is mapped, and never a curated id twice.
		Loaded.RemoveAll([](const FOsdsTrack& T) { return !T.bMapped || All().ContainsByPredicate([&T](const FOsdsTrack& C) { return C.Id == T.Id; }); });
		UE_LOG(LogTemp, Display, TEXT("OSDS mapped race tracks: %d from %s %s"), Loaded.Num(), *MappedDataPath(), *Error);
		return Loaded;
	}();
	return Tracks;
}

const FOsdsTrack* OsdsTracks::Find(const FString& Id)
{
	auto Same = [&Id](const FOsdsTrack& T) { return T.Id.Equals(Id, ESearchCase::IgnoreCase); };
	if (const FOsdsTrack* T = All().FindByPredicate(Same)) return T;
	if (const FOsdsTrack* T = Mapped().FindByPredicate(Same)) return T;
	const uint64 Hash = NameHash(Id);
	return All().FindByPredicate([Hash](const FOsdsTrack& T) { return T.OldIds.Contains(Hash); });
}

FString OsdsTracks::IdNow(const FString& SavedId)
{
	// The curated tracks alone: the mapped ones never had another id, and their long list is not read for a save.
	const uint64 Hash = NameHash(SavedId);
	const FOsdsTrack* Track = All().FindByPredicate([Hash](const FOsdsTrack& T) { return T.OldIds.Contains(Hash); });
	return Track ? Track->Id : SavedId;
}

const FOsdsTrack* OsdsTracks::Near(double LonDeg, double LatDeg)
{
	const FOsdsTrack* Best = nullptr;
	double BestM = TrackReachM;
	const double Kx = 111320.0 * FMath::Cos(FMath::DegreesToRadians(LatDeg));
	for (const FOsdsTrack& T : All())
	{
		if (!T.IsRaceway()) continue;
		const double D = FMath::Sqrt(FMath::Square((T.CentreLon - LonDeg) * Kx) + FMath::Square((T.CentreLat - LatDeg) * 110540.0));
		if (D < BestM) { BestM = D; Best = &T; }
	}
	return Best;
}

const FOsdsTrack* OsdsTracks::At(double LonDeg, double LatDeg)
{
	// Past the racing surface's edge: the mapped line and the curated one differ by a metre or two, and an apron (estimate).
	constexpr double MarginM = 5.0;
	// Two layouts over one stretch (an oval and its road course) are as near as each other: the first listed keeps it.
	constexpr double SameLineM = 3.0;
	const double Kx = 111320.0 * FMath::Cos(FMath::DegreesToRadians(LatDeg)), Ky = 110540.0;
	const FOsdsTrack* Best = nullptr;
	const FOsdsTrack* Around = nullptr;
	double BestM = TNumericLimits<double>::Max();
	ForEachRaceTrack([&](const FOsdsTrack& T)
	{
		const TArray<FVector2d>& C = T.CourseLonLat;
		if (!T.IsRaceway() || C.Num() < 3) return;
		if (FMath::Square((T.CentreLon - LonDeg) * Kx) + FMath::Square((T.CentreLat - LatDeg) * Ky) > FMath::Square(TrackReachM)) return;
		double Nearest = TNumericLimits<double>::Max();
		bool bInside = false;
		for (int32 i = 0; i < C.Num(); ++i)
		{
			const FVector2d& P = C[i];
			const FVector2d& Q = C[(i + 1) % C.Num()];
			const FVector2d A((P.X - LonDeg) * Kx, (P.Y - LatDeg) * Ky), B((Q.X - LonDeg) * Kx, (Q.Y - LatDeg) * Ky);
			Nearest = FMath::Min(Nearest, FMath::ClosestPointOnSegment2D(FVector2d::ZeroVector, A, B).Size());
			if ((A.Y > 0.0) != (B.Y > 0.0) && A.X - A.Y * (B.X - A.X) / (B.Y - A.Y) > 0.0) bInside = !bInside;
		}
		if (Nearest <= 0.5 * (T.WidthM > 0.0 ? T.WidthM : 14.0) + MarginM)
		{
			if (T.Id == Chosen()) Nearest = -1.0e6;
			if (Nearest < BestM - SameLineM || !Best) { BestM = Nearest; Best = &T; }
		}
		else if (bInside && T.Kind == EOsdsTrackKind::Oval && !Around)
		{
			Around = &T;
		}
	});
	return Best ? Best : Around;
}

namespace
{
	FString& ChosenTrackId()
	{
		static FString Id;
		return Id;
	}
}

const FString& OsdsTracks::Chosen()
{
	return ChosenTrackId();
}

void OsdsTracks::SetChosen(const FString& TrackId)
{
	ChosenTrackId() = TrackId;
}

TSet<FIntPoint> OsdsTracks::CourseTiles(const FOsdsTrack& Track, double MarginM)
{
	TSet<FIntPoint> Out;
	const TArray<FVector2d>& C = Track.CourseLonLat;
	if (C.Num() < 3) return Out;
	const double Margin = MarginM / FMath::Max(OsdsGeo::TileSizeMetres(Track.StartLat), 1.0);
	for (int32 i = 0; i < C.Num(); ++i)
	{
		const FVector2d A = OsdsGeo::LonLatToTile(C[i].X, C[i].Y);
		const FVector2d B = OsdsGeo::LonLatToTile(C[(i + 1) % C.Num()].X, C[(i + 1) % C.Num()].Y);
		const int32 Steps = FMath::Clamp(FMath::CeilToInt(FVector2d::Distance(A, B) / 0.04), 1, 1000);
		for (int32 k = 0; k < Steps; ++k)
		{
			const FVector2d P = FMath::Lerp(A, B, static_cast<double>(k) / Steps);
			for (const double X : { -Margin, Margin }) for (const double Y : { -Margin, Margin })
				Out.Add(FIntPoint(FMath::FloorToInt(P.X + X), FMath::FloorToInt(P.Y + Y)));
		}
	}
	return Out;
}

namespace
{
	/** One word of a text (letters and digits, lower case, or a comma) and where it stands in the text. */
	struct FTrackWord
	{
		FString Word;
		int32 From = 0;
		int32 To = 0;
	};

	TArray<FTrackWord> TrackWordList(const FString& Text)
	{
		TArray<FTrackWord> Out;
		bool bIn = false;
		for (int32 i = 0; i < Text.Len(); ++i)
		{
			const TCHAR Ch = Text[i];
			if (FChar::IsAlnum(Ch))
			{
				if (!bIn) Out.Add({ FString(), i, i });
				Out.Last().Word.AppendChar(FChar::ToLower(Ch));
				Out.Last().To = i + 1;
				bIn = true;
				continue;
			}
			bIn = false;
			if (Ch == TEXT(',')) Out.Add({ TEXT(","), i, i + 1 });
		}
		return Out;
	}

	/** A text as words: lower case, every other mark one space, a space at each end, so a name is found only whole. */
	FString TrackWords(const FString& Text)
	{
		FString Out = TEXT(" ");
		for (const FTrackWord& W : TrackWordList(Text)) if (W.Word != TEXT(",")) Out += W.Word + TEXT(" ");
		return Out;
	}

	/** The curated tracks' old names by hash. */
	struct FOldNames
	{
		TMap<uint64, const FOsdsTrack*> ByHash;
	};
	constexpr int32 MaxOldNameWords = 8;  // the longest name has seven

	const FOldNames& OldTrackNames()
	{
		static const FOldNames Names = []()
		{
			FOldNames Out;
			for (const FOsdsTrack& T : OsdsTracks::All()) for (const uint64 Hash : T.OldNames) Out.ByHash.Add(Hash, &T);
			return Out;
		}();
		return Names;
	}

	/** The longest old name in a text (whole words, any case; the first of two as long), and where it stands. */
	const FOsdsTrack* FindOldName(const FString& Text, int32& OutFrom, int32& OutTo)
	{
		if (Text.IsEmpty()) return nullptr;
		const TArray<FTrackWord> Words = TrackWordList(Text);
		const FOsdsTrack* Best = nullptr;
		int32 BestAt = 0, BestNum = 0;
		for (int32 At = 0; At < Words.Num(); ++At)
		{
			uint64 Hash = NameHashStart;
			for (int32 n = 0; n < MaxOldNameWords && At + n < Words.Num() && Words[At + n].Word != TEXT(","); ++n)
			{
				if (n > 0) Hash = NameHashStep(Hash, TEXT(' '));
				for (const TCHAR Ch : Words[At + n].Word) Hash = NameHashStep(Hash, Ch);
				if (n + 1 <= BestNum) continue;
				if (const FOsdsTrack* const* Track = OldTrackNames().ByHash.Find(Hash)) { Best = *Track; BestAt = At; BestNum = n + 1; }
			}
		}
		if (!Best) return nullptr;
		// The word after the name: a street of its own, not the track. After a comma it is another part ("..., St. Clair").
		const int32 After = BestAt + BestNum;
		const FString Next = Words.IsValidIndex(After) ? Words[After].Word : FString();
		static const TSet<FString> StreetWords = { TEXT("drive"), TEXT("dr"), TEXT("boulevard"), TEXT("blvd"), TEXT("street"), TEXT("st"), TEXT("avenue"),
			TEXT("ave"), TEXT("lane"), TEXT("ln"), TEXT("way"), TEXT("parkway"), TEXT("pkwy"), TEXT("highway"), TEXT("hwy"), TEXT("rd") };
		if (StreetWords.Contains(Next) || (Next == TEXT("road") && !(Words.IsValidIndex(After + 1) && Words[After + 1].Word == TEXT("course")))) return nullptr;
		OutFrom = Words[BestAt].From;
		OutTo = Words[After - 1].To;
		return Best;
	}
}

const FOsdsTrack* OsdsTracks::Named(const FString& Text)
{
	int32 From = 0, To = 0;
	return FindOldName(Text, From, To);
}

FString OsdsTracks::WithCity(const FString& Text)
{
	int32 From = 0, To = 0;
	const FOsdsTrack* Track = FindOldName(Text, From, To);
	return Track ? Text.Left(From) + Track->Place + Text.Mid(To) : Text;
}

bool OsdsTracks::IsOldName(const FString& Text)
{
	const uint64 Hash = NameHash(Text);
	return All().ContainsByPredicate([Hash](const FOsdsTrack& T) { return T.OldNames.Contains(Hash) || T.OldWords.Contains(Hash); });
}

FString OsdsTracks::Shown(const FString& MapName)
{
	const FOsdsTrack* Track = Named(MapName);
	return Track ? Track->Place : MapName;
}

FString OsdsTracks::ShownTitle(const FString& Title)
{
	const FOsdsTrack* Track = Named(Title);
	return Track ? Track->Name : Title;
}

TArray<const FOsdsTrack*> OsdsTracks::Search(const FString& Query)
{
	TArray<const FOsdsTrack*> Out;
	const FString Q = TrackWords(Query);
	if (Q.Len() < 5) return Out;  // three letters at least
	const uint64 Hash = NameHash(Query);
	// Whole matches first, then the start of a name ("Bristol"; an old name's first words), then a name with more after it.
	TArray<const FOsdsTrack*> Starts, Longer;
	for (const FOsdsTrack& T : All())
	{
		bool bWhole = T.OldNames.Contains(Hash) || T.OldWords.Contains(Hash), bStart = Q.Len() >= 6 && T.OldStarts.Contains(Hash);
		for (const FString& Key : { T.Name, T.Place, T.Id })
		{
			const FString K = TrackWords(Key);
			bWhole |= K == Q;
			bStart |= Q.Len() >= 6 && K.StartsWith(Q, ESearchCase::CaseSensitive);
		}
		if (bWhole) Out.Add(&T);
		else if (bStart) Starts.Add(&T);
	}
	if (const FOsdsTrack* T = Named(Query); T && !Out.Contains(T) && !Starts.Contains(T)) Longer.Add(T);
	Out.Append(Starts);
	Out.Append(Longer);
	return Out;
}

FString OsdsTracks::Detail(const FOsdsTrack& Track)
{
	if (Track.Kind == EOsdsTrackKind::Street) return TEXT("Street course");
	if (Track.Kind == EOsdsTrackKind::Road) return TEXT("Road course");
	return Track.bBanked ? FString::Printf(TEXT("Oval, banked %s° in the turns"), *FString::SanitizeFloat(Track.BankTurnDeg, 0)) : FString(TEXT("Oval"));
}

FOsdsPlace OsdsTracks::ToPlace(const FOsdsTrack& Track)
{
	// What kind of track, unless the name says it already.
	const TCHAR* Kind = Track.Kind == EOsdsTrackKind::Oval ? TEXT("Oval") : Track.Kind == EOsdsTrackKind::Street ? TEXT("Street course") : TEXT("Road course");
	const FString Title = Track.Name.EndsWith(TEXT(")")) ? Track.Name : FString::Printf(TEXT("%s · %s"), *Track.Name, Kind);
	FOsdsPlace Place = FOsdsPlace::Make(Track.StartLon, Track.StartLat, Title, Track.IsRaceway() ? FString(RacewayStreet) : Track.Street,
		Track.bHasBearing ? Track.BearingDeg : -1.0);
	Place.TrackId = Track.Id;
	return Place;
}

bool OsdsTracks::MakeFrame(const FOsdsTrack& Track, const FIntPoint& TileId, double TileSizeM, FOsdsTrackFrame& Out)
{
	Out = FOsdsTrackFrame();
	Out.Track = &Track;
	if (!Track.bBanked || Track.LoopLonLat.Num() < 3) return false;
	const FVector2d Origin(TileId.X, TileId.Y);
	auto Local = [&](double Lon, double Lat) { return (OsdsGeo::LonLatToTile(Lon, Lat) - Origin) * TileSizeM; };
	TArray<FVector2d> Raw;
	for (const FVector2d& LL : Track.LoopLonLat) Raw.Add(Local(LL.X, LL.Y));
	if (FVector2d::Distance(Raw[0], Raw.Last()) > 0.5) { const FVector2d First = Raw[0]; Raw.Add(First); }
	// Resample every LoopStepM along the loop.
	TArray<double> S;
	S.Add(0.0);
	for (int32 i = 1; i < Raw.Num(); ++i) S.Add(S.Last() + FVector2d::Distance(Raw[i - 1], Raw[i]));
	const double Length = S.Last();
	if (Length < 200.0) return false;
	const int32 N = FMath::Max(16, FMath::RoundToInt(Length / LoopStepM));
	int32 Seg = 0;
	for (int32 k = 0; k < N; ++k)
	{
		const double At = Length * k / N;
		while (Seg + 2 < S.Num() && S[Seg + 1] < At) ++Seg;
		const double T = (At - S[Seg]) / FMath::Max(S[Seg + 1] - S[Seg], 1e-6);
		Out.Loop.Add(FMath::Lerp(Raw[Seg], Raw[Seg + 1], FMath::Clamp(T, 0.0, 1.0)));
	}
	// The curated loop has a vertex every 40-80 m (up to 1 km on a straight): its corners made a point's
	// distance out from it jump, and with it the one surface's height (kinks of 0.015-0.025 1/m at
	// Kansas, Texas and Iowa). The resampled line is smoothed round the lap (Gaussian, 20 m; it moves a
	// 300 m turn about 0.7 m inward, estimate).
	{
		const double Step = Length / N;
		const int32 Reach = FMath::Clamp(FMath::CeilToInt(3.0 * LoopSmoothM / Step), 1, N / 2);
		TArray<FVector2d> Smoothed;
		Smoothed.SetNum(N);
		for (int32 k = 0; k < N; ++k)
		{
			FVector2d Sum = FVector2d::ZeroVector;
			double Total = 0.0;
			for (int32 o = -Reach; o <= Reach; ++o)
			{
				const double G = FMath::Exp(-0.5 * FMath::Square(o * Step / LoopSmoothM));
				Sum += Out.Loop[((k + o) % N + N) % N] * G;
				Total += G;
			}
			Smoothed[k] = Sum / Total;
		}
		Out.Loop = MoveTemp(Smoothed);
	}
	// Orientation in the tile frame (+Y is south, so the map's counter-clockwise loop turns the other way here).
	double Area2 = 0.0;
	for (int32 k = 0; k < N; ++k) { const FVector2d& A = Out.Loop[k]; const FVector2d& B = Out.Loop[(k + 1) % N]; Area2 += A.X * B.Y - B.X * A.Y; }
	const double Orient = Area2 >= 0.0 ? 1.0 : -1.0;
	Out.Out.SetNum(N);
	for (int32 k = 0; k < N; ++k)
	{
		const FVector2d D = (Out.Loop[(k + 1) % N] - Out.Loop[(k + N - 1) % N]).GetSafeNormal();
		// For a positive (shoelace) loop the outward normal is (D.Y, -D.X).
		Out.Out[k] = FVector2d(D.Y, -D.X) * Orient;
	}
	// The smoothing cuts each turn's inside, by about sigma^2 / 2R (3.2 m in Bristol's 75 m turns): the
	// mapped line, where the racing surface's ribbons are, lies that far out. Measured to the curated
	// polyline itself, signed along the outward normal.
	Out.MappedOut.SetNum(N);
	for (int32 k = 0; k < N; ++k)
	{
		double Best = TNumericLimits<double>::Max();
		FVector2d Near = Out.Loop[k];
		for (int32 i = 0; i + 1 < Raw.Num(); ++i)
		{
			const FVector2d Q = FMath::ClosestPointOnSegment2D(Out.Loop[k], Raw[i], Raw[i + 1]);
			const double D2 = FVector2d::DistSquared(Q, Out.Loop[k]);
			if (D2 < Best) { Best = D2; Near = Q; }
		}
		Out.MappedOut[k] = FVector2d::DotProduct(Near - Out.Loop[k], Out.Out[k]);
	}
	// Smoothed round the lap as the loop is: the curated polyline's corners made it jump by tenths of a
	// metre, and the surface's height at the mapped line with it (a 0.0103 1/m kink at Bristol, over the
	// 0.01 that OSDS.Network.Tracks.SmoothFromStart allows).
	{
		const double Step = Length / N;
		const int32 Reach = FMath::Clamp(FMath::CeilToInt(3.0 * LoopSmoothM / Step), 1, N / 2);
		TArray<double> Smoothed;
		Smoothed.SetNum(N);
		for (int32 k = 0; k < N; ++k)
		{
			double Sum = 0.0, Total = 0.0;
			for (int32 o = -Reach; o <= Reach; ++o)
			{
				const double G = FMath::Exp(-0.5 * FMath::Square(o * Step / LoopSmoothM));
				Sum += Out.MappedOut[((k + o) % N + N) % N] * G;
				Total += G;
			}
			Smoothed[k] = Sum / Total;
		}
		Out.MappedOut = MoveTemp(Smoothed);
	}
	Out.StartM = Local(Track.StartLon, Track.StartLat);
	Out.CentreM = Local(Track.CentreLon, Track.CentreLat);
	const FVector2d FrontLonLat = Track.BankFrontAt(), FrontM = Local(FrontLonLat.X, FrontLonLat.Y);
	int32 FrontK = 0;
	for (int32 k = 0; k < N; ++k) if (FVector2d::DistSquared(Out.Loop[k], FrontM) < FVector2d::DistSquared(Out.Loop[FrontK], FrontM)) FrontK = k;
	const FVector2d First = Out.Loop[0];
	Out.Loop.Add(First);
	for (const FVector2d& P : Out.Loop) Out.Bounds += P;
	for (int32 k = 0; k < N; ++k) Out.MaxSegmentM = FMath::Max(Out.MaxSegmentM, FVector2d::Distance(Out.Loop[k], Out.Loop[k + 1]));

	Out.BankDegrees.Reserve(N);
	if (!Track.BankProfileDeg.IsEmpty())
	{
		const int32 Count = Track.BankProfileDeg.Num();
		for (int32 Index = 0; Index < N; ++Index)
		{
			const double Station = static_cast<double>((Index + N - FrontK) % N) * Count / N;
			const int32 Sample = FMath::FloorToInt(Station);
			Out.BankDegrees.Add(FMath::Lerp(Track.BankProfileDeg[Sample],
				Track.BankProfileDeg[(Sample + 1) % Count], Station - Sample));
		}
		// A measured profile is the crossfall at one line; no progressive figure goes with it.
		Out.BankSpreadDeg.Init(0.0, N);
		return true;
	}

	const int32 Arc = FMath::Max(1, FMath::RoundToInt(CurveArcM / (Length / N)));
	TArray<double> K;
	K.SetNum(N);
	for (int32 k = 0; k < N; ++k)
	{
		const FVector2d A = (Out.Loop[k] - Out.Loop[(k + N - Arc) % N]).GetSafeNormal();
		const FVector2d B = (Out.Loop[(k + Arc) % N] - Out.Loop[k]).GetSafeNormal();
		K[k] = FMath::Acos(FMath::Clamp(FVector2d::DotProduct(A, B), -1.0, 1.0)) / CurveArcM;
	}
	double KMax = 0.0;
	for (const double V : K) KMax = FMath::Max(KMax, V);
	// Full turn banking from 3/4 of the tightest curvature, none under 3/10: a tri-oval's dogleg
	// keeps nearly its frontstretch figure, the turns their own (both shares are estimates).
	for (double& Curvature : K) Curvature = KMax > 1e-6 ? Smooth01((Curvature / KMax - 0.3) / 0.45) : 0.0;
	// The front half: within a quarter of the loop's length of BankFrontAt, along the loop
	// (the frontstretch and half of each turn; the turns take their own figure anyway).
	// Filter both weights around the closed loop. This removes the discontinuity between the
	// front and back halves and softens tight curvature changes in the mapped centerline.
	// The filter grows with the lap: a superspeedway's banking eases in over hundreds of metres, and the
	// mapped line's curvature, read over 80 m, rolled the top edge of Talladega's turns by up to 1.2 m.
	const double TransitionM = FMath::Max(BankTransitionM, BankTransitionLapFraction * Length);
	const int32 Radius = FMath::Clamp(FMath::RoundToInt(TransitionM / (Length / N)), 1, (N - 1) / 2);
	TArray<double> Kernel;
	double KernelTotal = 0.0;
	for (int32 Offset = -Radius; Offset <= Radius; ++Offset)
	{
		const double Weight = 1.0 + FMath::Cos(UE_DOUBLE_PI * Offset / (Radius + 1));
		Kernel.Add(Weight);
		KernelTotal += Weight;
	}
	TArray<FVector2d> Weights;
	Weights.SetNum(N);
	double PeakTurn = 0.0;
	for (int32 Index = 0; Index < N; ++Index)
	{
		FVector2d Sum = FVector2d::ZeroVector;
		for (int32 Offset = -Radius; Offset <= Radius; ++Offset)
		{
			const int32 Sample = (Index + N + Offset) % N;
			const int32 Distance = FMath::Abs(Sample - FrontK);
			const double Weight = Kernel[Offset + Radius];
			Sum.X += Weight * K[Sample];
			if (FMath::Min(Distance, N - Distance) < N / 4) Sum.Y += Weight;
		}
		Weights[Index] = Sum / KernelTotal;
		PeakTurn = FMath::Max(PeakTurn, Weights[Index].X);
	}
	for (const FVector2d& Weight : Weights)
	{
		// Keep the published turn peak on tracks with a short apex.
		const double TurnWeight = PeakTurn > 1e-6 ? Weight.X / PeakTurn : 0.0;
		const double Straight = FMath::Lerp(Track.BankBackDeg, Track.BankFrontDeg, Weight.Y);
		Out.BankDegrees.Add(FMath::Lerp(Straight, Track.BankTurnDeg, TurnWeight));
		Out.BankSpreadDeg.Add(FMath::Lerp(Track.BankStraightSpreadDeg, Track.BankTurnSpreadDeg, TurnWeight));
	}
	return true;
}

bool FOsdsTrackFrame::Nearest(const FVector2d& P, double& OutDist, FVector2d& OutOut, double* OutBankDegrees, int32* OutVertex, double* OutT) const
{
	if (Loop.Num() < 3) return false;
	const int32 N = Loop.Num() - 1;
	double Best = TNumericLimits<double>::Max();
	int32 BestK = 0;
	double BestT = 0.0;
	// Every ground point and road column near an oval asks this. No point of the next M segments is nearer than the
	// distance to Loop[k] less M segment lengths, so the far side of the lap is stepped over; the answer is the same.
	double Bound = TNumericLimits<double>::Max();
	if (MaxSegmentM > 0.0)
	{
		for (int32 k = 0; k < N; k += 16) Bound = FMath::Min(Bound, FVector2d::DistSquared(P, Loop[k]));
		Bound = FMath::Sqrt(Bound) + 1e-6;
	}
	for (int32 k = 0; k < N; ++k)
	{
		const FVector2d A = Loop[k], B = Loop[k + 1];
		if (MaxSegmentM > 0.0)
		{
			const int32 Skip = FMath::FloorToInt32((FVector2d::Distance(P, A) - Bound) / MaxSegmentM);
			if (Skip > 0) { k += Skip - 1; continue; }
		}
		const double L2 = FMath::Max((B - A).SizeSquared(), 1e-9);
		const double T = FMath::Clamp(FVector2d::DotProduct(P - A, B - A) / L2, 0.0, 1.0);
		const double D = FVector2d::DistSquared(P, A + (B - A) * T);
		if (D < Best) { Best = D; BestK = k; BestT = T; }
	}
	const int32 K1 = (BestK + 1) % N;
	OutDist = FMath::Sqrt(Best);
	OutOut = FMath::Lerp(Out[BestK], Out[K1], BestT).GetSafeNormal();
	if (OutBankDegrees) *OutBankDegrees = FMath::Lerp(BankDegrees[BestK], BankDegrees[K1], BestT);
	if (OutVertex) *OutVertex = BestK;
	if (OutT) *OutT = BestT;
	return true;
}

bool OsdsTracks::BankAt(const FOsdsTrackFrame& Frame, const FVector2d& P, const FVector2d& R, double HalfW, double& OutSlope, double& OutWeight, double& OutOutsideSign)
{
	OutSlope = 0.0; OutWeight = 0.0; OutOutsideSign = 0.0;
	if (!Frame.Track || Frame.Loop.Num() < 3) return false;
	const double Reach = HalfW + BankFadeM + 5.0;
	if (!Frame.Bounds.ExpandBy(Reach).IsInside(P)) return false;
	double Dist = 0.0, Deg = 0.0;
	FVector2d OutN;
	if (!Frame.Nearest(P, Dist, OutN, &Deg)) return false;
	// Full on the loop's carriageway; easing out to none BankFadeM past its edge.
	OutWeight = 1.0 - Smooth01((Dist - 0.5 * HalfW) / (0.5 * HalfW + BankFadeM));
	if (OutWeight <= 0.0) return false;
	OutSlope = FMath::Min(FMath::Tan(FMath::DegreesToRadians(FMath::Max(Deg, 0.0))), MaxBankSlope);
	// The station's right normal against the loop's outward normal; a ribbon across the loop (a crossover) takes none.
	const double Align = FVector2d::DotProduct(R, OutN);
	if (FMath::Abs(Align) < 0.5) { OutWeight = 0.0; return false; }
	OutOutsideSign = Align > 0.0 ? 1.0 : -1.0;
	return true;
}

namespace
{
	constexpr double SurfaceSigmaM = 40.0;       // the centre line's fit along the loop (as a track ribbon's profile; estimate)
	constexpr double SurfaceClearSigmaM = 30.0;  // the ground the bank must clear, smoothed (estimate)
	constexpr double SurfaceRiseSigmaM = 25.0;   // the rise, smoothed: shorter made dips the car felt (Kansas turn 2, estimate)
	constexpr double SurfaceMarginM = 0.07;      // the low edge over the ground: shoulder drop and seam clearance (OsdsRoadNetwork; estimate)
	constexpr double SurfaceTukeyM = 3.5;         // a ground sample this far off the fit has no weight: a bridge or tunnel (estimate)
	constexpr double SurfaceFadeM = 45.0;        // a ribbon leaving the oval eases off its surface over this (TrackJoinFadeM; estimate)
	constexpr double ApronGroundM = 8.0;         // the ground inside the bottom edge takes it fully this far (Bristol's pit lane: 6 m; estimate)
	constexpr double SurfaceEdgeSlackM = 1.0;
	constexpr double ShelfHoldM = 7.0;           // outside the top edge the ground stays level this far: the wall and the walkway before the stands (estimate)
	constexpr double ShelfUnderM = 0.03;        // the shelf lies this far under the top edge (the tile builder's OuterGapM)
	constexpr double ShelfInM = 3.5;            // ... and goes on this far in under the banking, over a ground cell's diagonal (3.1 m), so no ground face beside the wall hangs down to the ground under the track
	constexpr double ShelfInUnderM = 0.15;      // ... this far under it, as the ground under every road (the tile builder's road cap)
	constexpr double ShelfCutPastM = 7.0;       // ground over the apron goes under it this far past apron_hold_m: a ground cell's diagonal (3.1 m) and the mapped line's offset (up to 3.2 m at Bristol)
	constexpr double ShelfEaseM = 28.0;          // ... then eases to the ground there over this: Talladega's 9 m high bank at about 1:2 (estimate)

	/**
	 * Metres P lies out from the lap's line at T along loop segment K. The line is a curve that the loop's vertices lie on,
	 * not their 5 m chords: in Bristol's 75 m turns a chord's middle is 4.3 cm inside it, so measured from the chords the
	 * racing surface had a 2 cm wave every 5 m (OSDS.World.SeamWeb.Oval: 2.11 cm off between two ribbon stations).
	 */
	double OutFromLoop(const FOsdsTrackFrame& Frame, const FVector2d& P, int32 K, double T, const FVector2d& OutN)
	{
		const int32 K1 = (K + 1) % (Frame.Loop.Num() - 1);
		const FVector2d Chord = Frame.Loop[K + 1] - Frame.Loop[K];
		// How far a curve through both ends, square to their normals, bows out from the chord.
		const double Bow = 0.5 * T * (1.0 - T) * FVector2d::DotProduct(Frame.Out[K1] - Frame.Out[K], Chord);
		return FVector2d::DotProduct(P - (Frame.Loop[K] + Chord * T), OutN) - Bow;
	}

	/** Local-linear Gaussian fit round a closed loop of evenly spaced values. */
	TArray<double> FitClosed(const TArray<double>& Z, const TArray<double>& W, double StepM, double SigmaM)
	{
		const int32 N = Z.Num();
		const int32 Reach = FMath::Min(N / 2, FMath::CeilToInt(3.0 * SigmaM / StepM));
		TArray<double> Out;
		Out.SetNum(N);
		for (int32 k = 0; k < N; ++k)
		{
			double S0 = 0, S1 = 0, S2 = 0, T0 = 0, T1 = 0;
			for (int32 o = -Reach; o <= Reach; ++o)
			{
				const int32 j = ((k + o) % N + N) % N;
				const double X = o * StepM;
				const double G = FMath::Exp(-0.5 * FMath::Square(X / SigmaM)) * W[j];
				S0 += G; S1 += G * X; S2 += G * X * X; T0 += G * Z[j]; T1 += G * X * Z[j];
			}
			const double Det = S0 * S2 - S1 * S1;
			Out[k] = FMath::Abs(Det) > 1e-9 ? (T0 * S2 - T1 * S1) / Det : (S0 > 0 ? T0 / S0 : Z[k]);
		}
		return Out;
	}

	/** Bump when the fit below (its sampling step across the track, 1 m, estimate) changes: the bundled surfaces are then stale (OSDS.World.Tracks.BundledSurfaces). */
	constexpr int32 SurfaceFitVersion = 1;

	/** One row of data/tracks/surfaces.json: the centre heights and the key of the data they were fitted for. */
	struct FBundledSurface
	{
		FString Key;
		TArray<double> CentreZ;
	};

	/** The file, read once for the session (thread-safe). */
	const TMap<FString, FBundledSurface>& BundledSurfaces()
	{
		static const TMap<FString, FBundledSurface> All = []()
		{
			TMap<FString, FBundledSurface> Out;
			FString Json;
			TSharedPtr<FJsonObject> Root;
			const TSharedPtr<FJsonObject>* Tracks = nullptr;
			if (!FFileHelper::LoadFileToString(Json, *OsdsTracks::SurfaceDataPath())
				|| !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Root) || !Root.IsValid()
				|| !Root->TryGetObjectField(TEXT("tracks"), Tracks))
			{
				UE_LOG(LogTemp, Warning, TEXT("OSDS track surfaces: %s not read; banked tracks keep their ribbons' own heights"), *OsdsTracks::SurfaceDataPath());
				return Out;
			}
			for (const auto& Pair : (*Tracks)->Values)
			{
				const TSharedPtr<FJsonObject> O = Pair.Value.IsValid() ? Pair.Value->AsObject() : nullptr;
				const TArray<TSharedPtr<FJsonValue>>* Z = nullptr;
				FBundledSurface Row;
				if (!O.IsValid() || !O->TryGetStringField(TEXT("key"), Row.Key) || !O->TryGetArrayField(TEXT("centre_z_m"), Z)) continue;
				for (const TSharedPtr<FJsonValue>& V : *Z) Row.CentreZ.Add(V->AsNumber());
				if (Row.CentreZ.Num() >= 4) Out.Add(FString(*Pair.Key), MoveTemp(Row));
			}
			return Out;
		}();
		return All;
	}
}

FString OsdsTracks::SurfaceDataPath()
{
	return FPaths::Combine(OsdsTileData::RepositoryRoot(), TEXT("data"), TEXT("tracks"), TEXT("surfaces.json"));
}

FString OsdsTracks::SurfaceKey(const FOsdsTrack& Track)
{
	FString Text = FString::Printf(TEXT("v%d|%.3f|%.2f|%.2f|%.2f|%.7f,%.7f"), SurfaceFitVersion, Track.WidthM,
		Track.BankTurnDeg, Track.BankFrontDeg, Track.BankBackDeg, Track.BankFrontAt().X, Track.BankFrontAt().Y);
	for (const FVector2d& P : Track.LoopLonLat) Text += FString::Printf(TEXT("|%.7f,%.7f"), P.X, P.Y);
	for (const double Deg : Track.BankProfileDeg) Text += FString::Printf(TEXT("|%.3f"), Deg);
	return FString::Printf(TEXT("%08x"), FCrc::StrCrc32(*Text));
}

TSharedPtr<const FOsdsTrackSurface> OsdsTracks::SurfaceFor(const FOsdsTrackFrame& Frame)
{
	if (!Frame.Track || Frame.Loop.Num() < 4 || FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_TRACK_SURFACE")) == TEXT("0")) return nullptr;
	const FBundledSurface* Row = BundledSurfaces().Find(Frame.Track->Id);
	if (!Row || Row->Key != SurfaceKey(*Frame.Track)) return nullptr;
	// Stored at equal shares of the lap from the loop's first point; a frame's vertex count can differ
	// by one or so with the tile size of the place the drive started at.
	const int32 N = Frame.Loop.Num() - 1;
	const int32 M = Row->CentreZ.Num();
	TSharedPtr<FOsdsTrackSurface> Surface = MakeShared<FOsdsTrackSurface>();
	Surface->CentreZ.SetNum(N);
	for (int32 k = 0; k < N; ++k)
	{
		const double At = static_cast<double>(k) * M / N;
		const int32 j = FMath::FloorToInt(At);
		Surface->CentreZ[k] = FMath::Lerp(Row->CentreZ[j % M], Row->CentreZ[(j + 1) % M], At - j);
	}
	return Surface;
}

bool OsdsTracks::FitSurface(const FOsdsTrackFrame& Frame, TFunctionRef<bool(const FVector2d&, double&)> GroundAt, FOsdsTrackSurface& Out)
{
	Out.CentreZ.Reset();
	if (!Frame.Track || Frame.Loop.Num() < 4) return false;
	const int32 N = Frame.Loop.Num() - 1;
	const double Half = 0.5 * FMath::Max(Frame.Track->WidthM, 1.0);
	TArray<double> Centre, Ones, Slope;
	Centre.SetNum(N); Ones.Init(1.0, N); Slope.SetNum(N);
	for (int32 k = 0; k < N; ++k)
	{
		if (!GroundAt(Frame.Loop[k], Centre[k]))
		{
			UE_LOG(LogTemp, Warning, TEXT("OSDS track surface %s: no ground at loop vertex %d"), *Frame.Track->Id, k);
			return false;
		}
		Slope[k] = FMath::Min(FMath::Tan(FMath::DegreesToRadians(FMath::Max(Frame.BankDegrees[k], 0.0))), OsdsTracks::MaxBankSlope);
	}
	double Lap = 0.0;
	for (int32 k = 0; k < N; ++k) Lap += FVector2d::Distance(Frame.Loop[k], Frame.Loop[k + 1]);
	const double Step = Lap / N;
	// The centre line: a robust local-linear fit round the lap (outliers: a bridge or a tunnel in the model).
	TArray<double> Fit = FitClosed(Centre, Ones, Step, SurfaceSigmaM);
	TArray<double> Robust;
	Robust.SetNum(N);
	for (int32 k = 0; k < N; ++k)
	{
		const double R = (Centre[k] - Fit[k]) / SurfaceTukeyM;
		Robust[k] = FMath::Abs(R) < 1.0 ? FMath::Square(1.0 - R * R) : 0.0;
	}
	Fit = FitClosed(Centre, Robust, Step, SurfaceSigmaM);
	// The bank is built up from its inside edge: the centre rises where the low edge would be under the
	// ground, by at most the half rise and the margin.
	TArray<double> Clears;
	Clears.SetNum(N);
	for (int32 k = 0; k < N; ++k)
	{
		const FVector2d OutN = Frame.Out[k];
		double Need = TNumericLimits<double>::Lowest();
		for (double L = -Half; L <= Half + 1e-6; L += 1.0)
		{
			double Z = 0.0;
			if (GroundAt(Frame.Loop[k] + OutN * L, Z)) Need = FMath::Max(Need, Z - Slope[k] * L);
		}
		Clears[k] = Need > TNumericLimits<double>::Lowest() ? Need : Fit[k];
	}
	const TArray<double> ClearsSmooth = FitClosed(Clears, Ones, Step, SurfaceClearSigmaM);
	TArray<double> Rise;
	Rise.SetNum(N);
	for (int32 k = 0; k < N; ++k) Rise[k] = FMath::Clamp(ClearsSmooth[k] + SurfaceMarginM - Fit[k], 0.0, Slope[k] * Half + SurfaceMarginM);
	const TArray<double> RiseSmooth = FitClosed(Rise, Ones, Step, SurfaceRiseSigmaM);
	Out.CentreZ.SetNum(N);
	for (int32 k = 0; k < N; ++k) Out.CentreZ[k] = Fit[k] + FMath::Max(RiseSmooth[k], 0.0);
	if (!FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_SURFACE_DUMP")).IsEmpty())
	{
		for (int32 k = 0; k < N; ++k)
		{
			UE_LOG(LogTemp, Display, TEXT("OSDS SURFACE DUMP %s %d x %.1f y %.1f ground %.2f fit %.2f clears %.2f rise %.2f z %.2f bank %.1f"), *Frame.Track->Id, k,
				Frame.Loop[k].X, Frame.Loop[k].Y, Centre[k], Fit[k], ClearsSmooth[k], RiseSmooth[k], Out.CentreZ[k], Frame.BankDegrees[k]);
		}
	}
	return true;
}

bool OsdsTracks::SurfaceAt(const FOsdsTrackFrame& Frame, const FOsdsTrackSurface& Surface, const FVector2d& P, double& OutZ, double& OutWeight)
{
	OutZ = 0.0; OutWeight = 0.0;
	if (!Frame.Track || !Surface.IsValid() || Frame.Loop.Num() != Surface.CentreZ.Num() + 1) return false;
	const double Half = 0.5 * FMath::Max(Frame.Track->WidthM, 1.0);
	if (!Frame.Bounds.ExpandBy(Half + OsdsTransitions::PavedJoins().ApronHoldM + SurfaceFadeM + 5.0).IsInside(P)) return false;
	double Dist = 0.0, Deg = 0.0, T = 0.0;
	int32 K = 0;
	FVector2d OutN;
	if (!Frame.Nearest(P, Dist, OutN, &Deg, &K, &T)) return false;
	// A road course leaving the oval eases off its surface over SurfaceFadeM: over BankFadeM (25 m) its edge
	// fell a metre in a few car lengths as it left the banking (waves of 0.7-1.2 m at Kansas and Michigan).
	// The band beside it (apron, pit lane) holds it fully: eased from the edge, Bristol's pit lane stood
	// 0.4 m under the bottom edge with a strip of ground between.
	OutWeight = 1.0 - Smooth01((Dist - Half - OsdsTransitions::PavedJoins().ApronHoldM) / SurfaceFadeM);
	if (OutWeight <= 0.0) { OutWeight = 0.0; return false; }
	const int32 N = Surface.CentreZ.Num();
	// The racing surface spans the mapped line's half width either side (the smoothed loop cuts a turn's
	// inside: clamped to the loop's own half width, Bristol's top 2.7 m was flat). Past its edges the bank
	// does not go on: the surface there is the edge's height, so an apron or a pit lane inside meets the
	// bottom edge level (run on down, Bristol's pit lane stood 1 m under it). The top runs EdgeSlackM
	// further for the map tile's line, which differs from the curated one by about that.
	const double Mapped = Frame.MappedOut.Num() == N ? FMath::Lerp(Frame.MappedOut[K], Frame.MappedOut[(K + 1) % N], T) : 0.0;
	const double Spread = Frame.BankSpreadDeg.Num() == N ? FMath::Lerp(Frame.BankSpreadDeg[K], Frame.BankSpreadDeg[(K + 1) % N], T) : 0.0;
	// The map tile's line differs from the curated one by about a metre (estimate): the top runs
	// SurfaceEdgeSlackM further. Below the bottom edge the bank rounds off to level over apron_round_m, its
	// slope easing to nothing, so a racing ribbon whose edge lies a metre either side of the mapped one, and
	// the apron and pit lane below it, meet with no step and no crease (a hard level at the edge, or 1.5 m up
	// the bank, left 0.24 m steps at Bristol, or folded a crossing road course's chords 0.2 m off the surface).
	const double Across = OutFromLoop(Frame, P, K, T, OutN);
	const double Out = FMath::Clamp(Across, Mapped - Half, Mapped + Half + SurfaceEdgeSlackM);
	// The cross-section is centred on the mapped line, its height at the loop the fitted centre height.
	OutZ = FMath::Lerp(Surface.CentreZ[K], Surface.CentreZ[(K + 1) % N], T)
		+ CrossRise(Deg, Spread, Half, Out - Mapped) - CrossRise(Deg, Spread, Half, -Mapped);
	const double ApronRoundM = OsdsTransitions::PavedJoins().ApronRoundM;
	const double Below = FMath::Min(Mapped - Half - Across, ApronRoundM);
	if (Below > 0.0)
	{
		const double MaxDeg = FMath::RadiansToDegrees(FMath::Atan(MaxBankSlope));
		const double EdgeSlope = FMath::Tan(FMath::DegreesToRadians(FMath::Clamp(Deg - 0.5 * Spread, 0.0, MaxDeg)));
		OutZ -= EdgeSlope * (Below - 0.5 * Below * Below / ApronRoundM);
	}
	return true;
}

bool OsdsTracks::ApronAt(const FOsdsTrackFrame& Frame, const FOsdsTrackSurface& Surface, const FVector2d& P, double& OutZ, double& OutWeight)
{
	OutWeight = 0.0;
	double W = 0.0;
	if (!SurfaceAt(Frame, Surface, P, OutZ, W) || W < 0.999) return false;
	const double Half = 0.5 * FMath::Max(Frame.Track->WidthM, 1.0);
	double Dist = 0.0, Deg = 0.0, T = 0.0;
	int32 K = 0;
	FVector2d OutN;
	if (!Frame.Nearest(P, Dist, OutN, &Deg, &K, &T)) return false;
	const int32 N = Frame.Loop.Num() - 1;
	const double Mapped = Frame.MappedOut.Num() == N ? FMath::Lerp(Frame.MappedOut[K], Frame.MappedOut[(K + 1) % N], T) : 0.0;
	// Metres in from the bottom edge (negative: up the bank, as far as the top edge). Under a ribbon the
	// ground stays under it (the tile builder's road cap); where none covers the surface (a ribbon's edge
	// a metre off the curated line, a gap at a tile seam: Daytona, 0.8 m of hole down to the ground) the
	// ground is the surface.
	const double In = (Mapped - Half) - OutFromLoop(Frame, P, K, T, OutN);
	const double HoldM = OsdsTransitions::PavedJoins().ApronHoldM;
	if (In < -2.0 * Half || In > HoldM) return false;
	OutWeight = 1.0 - Smooth01((In - ApronGroundM) / (HoldM - ApronGroundM));
	return OutWeight > 0.0;
}

bool OsdsTracks::OvalShelfOn()
{
	return CVarOvalShelf.GetValueOnAnyThread() != 0;
}

bool OsdsTracks::TopEdgeAt(const FOsdsTrackFrame& Frame, const FOsdsTrackSurface& Surface, const FVector2d& P, double& OutZ, double& OutPastM)
{
	OutZ = 0.0; OutPastM = 0.0;
	if (!Frame.Track || !Surface.IsValid() || Frame.Loop.Num() != Surface.CentreZ.Num() + 1) return false;
	const double Half = 0.5 * FMath::Max(Frame.Track->WidthM, 1.0);
	if (!Frame.Bounds.ExpandBy(Half + ShelfHoldM + ShelfEaseM + 10.0).IsInside(P)) return false;
	double Dist = 0.0, Deg = 0.0, T = 0.0;
	int32 K = 0;
	FVector2d OutN;
	if (!Frame.Nearest(P, Dist, OutN, &Deg, &K, &T)) return false;
	const int32 N = Surface.CentreZ.Num();
	const double Mapped = Frame.MappedOut.Num() == N ? FMath::Lerp(Frame.MappedOut[K], Frame.MappedOut[(K + 1) % N], T) : 0.0;
	const double Spread = Frame.BankSpreadDeg.Num() == N ? FMath::Lerp(Frame.BankSpreadDeg[K], Frame.BankSpreadDeg[(K + 1) % N], T) : 0.0;
	OutPastM = OutFromLoop(Frame, P, K, T, OutN) - Mapped - Half;
	if (OutPastM < 0.0) return false;
	// The top edge's own height (SurfaceAt runs the bank a metre further, for a ribbon off its line).
	OutZ = FMath::Lerp(Surface.CentreZ[K], Surface.CentreZ[(K + 1) % N], T) + CrossRise(Deg, Spread, Half, Half) - CrossRise(Deg, Spread, Half, -Mapped);
	return true;
}

bool OsdsTracks::ShelfAt(const FOsdsTrackFrame& Frame, const FOsdsTrackSurface& Surface, const FVector2d& P, double& OutZ, double& OutWeight)
{
	OutWeight = 0.0;
	double Past = 0.0;
	if (!TopEdgeAt(Frame, Surface, P, OutZ, Past)) return false;
	OutWeight = 1.0 - Smooth01((Past - ShelfHoldM) / ShelfEaseM);
	return OutWeight > 0.0;
}

bool OsdsTracks::ShelfGroundAt(const FOsdsTrackFrame& Frame, const FOsdsTrackSurface& Surface, const FVector2d& P, double GroundZ, double& OutZ)
{
	OutZ = GroundZ;
	double Z = 0.0, W = 0.0;
	if (ShelfAt(Frame, Surface, P, Z, W))
	{
		OutZ = FMath::Lerp(GroundZ, Z - ShelfUnderM, W);
		return true;
	}
	if (!Frame.Track) return false;
	// The track and the apron inside it: ground that stands higher goes under them, on a tile's edge too, where the ground
	// pass changes nothing and the road would have to be lifted off the oval to clear it.
	// Fully as far in as a pit road holds the surface (SurfaceAt), not only as far as the bare ground does (ApronAt: 8 m),
	// then easing out no further in than the shelf reaches outside (ShelfReachM).
	if (!SurfaceAt(Frame, Surface, P, Z, W)) return false;
	const double In = InFromBottomEdge(Frame, P);
	const double Past = -In - FMath::Max(Frame.Track->WidthM, 1.0);
	if (Past > 0.0) return false;
	const double Under = Z - ShelfInUnderM;
	if (Past >= -ShelfInM) { OutZ = Under; return true; }
	const double FullM = OsdsTransitions::PavedJoins().ApronHoldM + ShelfCutPastM;
	const double Cut = 1.0 - Smooth01((In - FullM) / FMath::Max(ShelfHoldM + ShelfEaseM - FullM, 1.0));
	if (GroundZ <= Under || Cut <= 0.0) return false;
	OutZ = FMath::Lerp(GroundZ, Under, Cut);
	return true;
}

double OsdsTracks::ShelfReachM(const FOsdsTrackFrame& Frame)
{
	double Reach = 0.0;
	for (const double Out : Frame.MappedOut) Reach = FMath::Max(Reach, FMath::Abs(Out));
	return Reach + (Frame.Track ? 0.5 * FMath::Max(Frame.Track->WidthM, 1.0) : 0.0) + ShelfHoldM + ShelfEaseM;
}

bool OsdsTracks::OvalRulesOn()
{
	return CVarOvalRules.GetValueOnAnyThread() != 0;
}

double OsdsTracks::OvalApronM()
{
	return CVarOvalApron.GetValueOnAnyThread() != 0 ? OvalApronWidthM : 0.0;
}

double OsdsTracks::InFromBottomEdge(const FOsdsTrackFrame& Frame, const FVector2d& P)
{
	if (!Frame.Track || Frame.Loop.Num() < 3) return TNumericLimits<double>::Max();
	const double Half = 0.5 * FMath::Max(Frame.Track->WidthM, 1.0);
	double Dist = 0.0, Deg = 0.0, T = 0.0;
	int32 K = 0;
	FVector2d OutN;
	if (!Frame.Nearest(P, Dist, OutN, &Deg, &K, &T)) return TNumericLimits<double>::Max();
	const int32 N = Frame.Loop.Num() - 1;
	const double Mapped = Frame.MappedOut.Num() == N ? FMath::Lerp(Frame.MappedOut[K], Frame.MappedOut[(K + 1) % N], T) : 0.0;
	return (Mapped - Half) - OutFromLoop(Frame, P, K, T, OutN);
}

double OsdsTracks::CrossRise(double MeanDeg, double SpreadDeg, double Half, double X)
{
	// The integral of tan(angle) from the middle out to X, the angle linear across the surface and held
	// at its edge value past either edge (Simpson's rule; the integrand is smooth well below 35 deg).
	const double MaxDeg = FMath::RadiansToDegrees(FMath::Atan(MaxBankSlope));
	auto SlopeAt = [&](double S)
	{
		const double U = FMath::Clamp(S / FMath::Max(2.0 * Half, 1e-3), -0.5, 0.5);
		return FMath::Tan(FMath::DegreesToRadians(FMath::Clamp(MeanDeg + SpreadDeg * U, 0.0, MaxDeg)));
	};
	if (FMath::IsNearlyZero(SpreadDeg)) return SlopeAt(0.0) * X;
	constexpr int32 Steps = 16;
	const double H = X / Steps;
	double Sum = SlopeAt(0.0) + SlopeAt(X);
	for (int32 i = 1; i < Steps; ++i) Sum += (i % 2 ? 4.0 : 2.0) * SlopeAt(i * H);
	return Sum * H / 3.0;
}
