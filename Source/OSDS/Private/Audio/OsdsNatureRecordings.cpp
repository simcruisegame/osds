// Copyright OSDS contributors. All Rights Reserved.

#include "Audio/OsdsNatureRecordings.h"

#include "Audio/OsdsEngineVoice.h"
#include "Audio/OsdsNatureSynth.h"
#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace OsdsNatureBankDetail
{
	using FRule = FOsdsNatureRule;

	double Smooth(double From, double To, double X)
	{
		const double T = FMath::Clamp((X - From) / FMath::Max(To - From, 1e-6), 0.0, 1.0);
		return T * T * (3.0 - 2.0 * T);
	}

	TSharedPtr<FJsonObject> ReadJson(const FString& Path, FString& OutError)
	{
		FString Text;
		TSharedPtr<FJsonObject> Root;
		if (!FFileHelper::LoadFileToString(Text, *Path)) OutError = Path + TEXT(": cannot read");
		else if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid()) OutError = Path + TEXT(": not JSON");
		return OutError.IsEmpty() ? Root : nullptr;
	}

	/** Count numbers into Out; false when the field is null, missing or of another length. */
	bool Numbers(const FJsonObject& O, const TCHAR* Field, double* Out, int32 Count)
	{
		const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
		if (!O.TryGetArrayField(Field, List) || !List || List->Num() != Count) return false;
		for (int32 I = 0; I < Count; ++I) if (!(*List)[I]->TryGetNumber(Out[I])) return false;
		return true;
	}

	TArray<FString> Words(const FJsonObject& O, const TCHAR* Field)
	{
		TArray<FString> Out;
		O.TryGetStringArrayField(Field, Out);
		return Out;
	}

	FRule::EBase BaseOf(const FString& S)
	{
		if (S == TEXT("day")) return FRule::EBase::Day;
		if (S == TEXT("night")) return FRule::EBase::Night;
		if (S == TEXT("bird")) return FRule::EBase::Bird;
		if (S == TEXT("dawn")) return FRule::EBase::Dawn;
		if (S == TEXT("insect")) return FRule::EBase::Insect;
		if (S == TEXT("frog")) return FRule::EBase::Frog;
		return FRule::EBase::Any;
	}

	int32 VoiceOf(const FString& S)
	{
		if (S == TEXT("leaves")) return FRule::LeavesVoice;
		if (S == TEXT("Robin")) return static_cast<int32>(EOsdsNatureVoice::Robin);
		if (S == TEXT("Blackbird")) return static_cast<int32>(EOsdsNatureVoice::Blackbird);
		if (S == TEXT("FieldCricket")) return static_cast<int32>(EOsdsNatureVoice::FieldCricket);
		return FRule::NoVoice;
	}

	double LevelOf(const FRule& R, const OsdsNature::FConditions& In, const OsdsNature::FBases& B)
	{
		if (!In.bKnown) return 0.0;
		bool bHere = false;
		const FVector2d LonLat(In.LongitudeDeg, In.LatitudeDeg);
		for (const FBox2d& Box : R.Regions) bHere |= Box.IsInsideOrOn(LonLat);
		if (!bHere) return 0.0;

		uint8 Has = 0;
		if (In.bSeaNear) Has |= FRule::NeedSea;
		if (In.bRunningWater) Has |= FRule::NeedRunning;
		if (In.bOpenField) Has |= FRule::NeedField;
		if (In.bRaining && In.RainMmPerH >= 4.0) Has |= FRule::NeedHeavyRain; // moderate rain and more (estimate)
		if (In.bThunder) Has |= FRule::NeedThunder;
		if (In.bStopped) Has |= FRule::NeedStopped;
		if ((R.Needs & ~Has) != 0) return 0.0;

		double L = 1.0;
		double Month = R.Months[FMath::Clamp(In.Month, 1, 12) - 1];
		switch (R.Base)
		{
		case FRule::EBase::Day: L = B.Day; break;
		case FRule::EBase::Night: L = B.Night; break;
		case FRule::EBase::Bird: L = B.Bird; break;
		case FRule::EBase::Dawn: L = B.DawnBird; break;
		case FRule::EBase::Insect: L = B.Insect; if (In.LatitudeDeg < 31.0) Month = FMath::Max(Month, .5); break;
		case FRule::EBase::Frog: L = B.Frog; break;
		default: break;
		}
		L *= Month;
		if (R.bTemp) L *= Smooth(R.TempC[0], R.TempC[1], In.TemperatureC);
		// The root: light and strong wind add in power, with no dip between them.
		if (R.bWind) L *= FMath::Sqrt(Smooth(R.WindMps[0], R.WindMps[1], In.WindMps) * (1.0 - (In.WindMps > R.WindMps[2] ? Smooth(R.WindMps[2], R.WindMps[3], In.WindMps) : 0.0)));
		if (R.Weather != 0)
		{
			uint8 Now = 0;
			if (In.bRaining) Now |= FRule::WeatherRain;
			if (In.bSnowing) Now |= FRule::WeatherSnow;
			if (Now == 0) Now = FRule::WeatherDry;
			if (In.bThunder) Now |= FRule::WeatherThunder;
			if ((R.Weather & Now) == 0) L *= (R.Weather & FRule::WeatherDry) != 0 ? .2 : 0.0;
			// Drizzle is softer than rain (estimate).
			if (R.Weather == FRule::WeatherRain && In.RainMmPerH > 0.0) L *= FMath::Clamp(FMath::Sqrt(In.RainMmPerH / 1.5), .35, 1.0);
		}
		L *= FMath::Lerp(1.0, R.Desert, FMath::Clamp(In.Arid, 0.0, 1.0));
		L *= FMath::Lerp(1.0, R.Town, FMath::Clamp(In.Town, 0.0, 1.0));
		L *= FMath::Lerp(1.0, R.City, FMath::Clamp(In.City, 0.0, 1.0));
		L *= 1.0 - R.LeafOff * FMath::Clamp(In.LeafOff, 0.0, 1.0);
		if (R.Water == FRule::EWater::Fresh && !In.bWaterNear) return 0.0;
		if (R.Water == FRule::EWater::FreshPreferred && !In.bWaterNear) L *= .33;
		if (R.Water == FRule::EWater::Sea)
		{
			if (!In.bSeaNear) return 0.0;
			// The surf of a bay is 8 dB under an open coast's; a canal has none.
			if (R.bLine) L *= In.SeaOpen <= 0.0 ? 0.0 : FMath::Lerp(.4, 1.0, FMath::Clamp(In.SeaOpen, 0.0, 1.0));
		}
		return L < .02 ? 0.0 : FMath::Min(L, 1.0);
	}

	constexpr double SampleRate = 22050.0;
}

FString FOsdsNatureBank::DefaultDir()
{
	return FPaths::Combine(FPaths::ProjectDir(), TEXT("data"), TEXT("sound"), TEXT("nature"));
}

int64 FOsdsNatureBank::NumBytes() const
{
	int64 Sum = 0;
	for (const FSound& S : Sounds) Sum += S.Samples.Num() * static_cast<int64>(sizeof(int16));
	return Sum;
}

bool FOsdsNatureBank::Load(const FString& Dir, bool bWithSound, FString& OutError)
{
	using namespace OsdsNatureBankDetail;
	OutError.Reset();
	Rules.Reset();
	Sounds.Reset();
	Order.Reset();
	const TSharedPtr<FJsonObject> Root = ReadJson(FPaths::Combine(Dir, TEXT("rules.json")), OutError);
	if (!Root) return false;
	const TSharedPtr<FJsonObject> Manifest = ReadJson(FPaths::Combine(Dir, TEXT("manifest.json")), OutError);
	if (!Manifest) return false;

	TMap<FString, double> SecondHeads;
	const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
	if (Manifest->TryGetArrayField(TEXT("items"), List) && List)
	{
		for (const TSharedPtr<FJsonValue>& Value : *List)
		{
			const TSharedPtr<FJsonObject>* Item = nullptr;
			FString Name;
			if (!Value->TryGetObject(Item) || !Item || !(*Item)->TryGetStringField(TEXT("name"), Name)) continue;
			double Seconds = 0.0;
			(*Item)->TryGetNumberField(TEXT("second_head_s"), Seconds);
			SecondHeads.Add(Name, Seconds);
		}
	}

	List = nullptr;
	if (!Root->TryGetArrayField(TEXT("rules"), List) || !List || List->Num() == 0 || List->Num() > MaxRules)
	{
		OutError = FString::Printf(TEXT("rules.json: needs 1-%d rules"), MaxRules);
		return false;
	}
	TMap<FString, int32> SoundAt;
	for (const TSharedPtr<FJsonValue>& Value : *List)
	{
		const TSharedPtr<FJsonObject>* Object = nullptr;
		if (!Value->TryGetObject(Object) || !Object) { OutError = TEXT("rules.json: a rule is no object"); return false; }
		const FJsonObject& O = **Object;
		FOsdsNatureRule R;
		FString Text;
		O.TryGetStringField(TEXT("id"), R.Id);
		O.TryGetStringField(TEXT("play"), Text);
		R.Play = Text == TEXT("point") ? FOsdsNatureRule::EPlay::Point : Text == TEXT("sky") ? FOsdsNatureRule::EPlay::Sky : FOsdsNatureRule::EPlay::Bed;
		Text.Reset();
		O.TryGetStringField(TEXT("base"), Text);
		R.Base = BaseOf(Text);
		Text.Reset();
		O.TryGetStringField(TEXT("water"), Text);
		R.Water = Text == TEXT("fresh") ? FOsdsNatureRule::EWater::Fresh : Text == TEXT("fresh_preferred") ? FOsdsNatureRule::EWater::FreshPreferred :
			Text == TEXT("sea") ? FOsdsNatureRule::EWater::Sea : FOsdsNatureRule::EWater::Any;
		O.TryGetNumberField(TEXT("priority"), R.Priority);
		const TArray<TSharedPtr<FJsonValue>>* Boxes = nullptr;
		if (O.TryGetArrayField(TEXT("region"), Boxes) && Boxes)
		{
			for (const TSharedPtr<FJsonValue>& BoxValue : *Boxes)
			{
				const TArray<TSharedPtr<FJsonValue>>* Box = nullptr;
				if (!BoxValue->TryGetArray(Box) || !Box || Box->Num() != 4) continue;
				R.Regions.Add(FBox2d(FVector2d((*Box)[0]->AsNumber(), (*Box)[1]->AsNumber()), FVector2d((*Box)[2]->AsNumber(), (*Box)[3]->AsNumber())));
			}
		}
		if (R.Regions.IsEmpty() || !Numbers(O, TEXT("months"), R.Months, 12)) { OutError = R.Id + TEXT(": needs a region and 12 months"); return false; }
		R.bTemp = Numbers(O, TEXT("temp_c"), R.TempC, 2);
		R.bWind = Numbers(O, TEXT("wind_mps"), R.WindMps, 4);
		for (const FString& W : Words(O, TEXT("weather")))
		{
			R.Weather |= W == TEXT("dry") ? FOsdsNatureRule::WeatherDry : W == TEXT("rain") ? FOsdsNatureRule::WeatherRain :
				W == TEXT("snow") ? FOsdsNatureRule::WeatherSnow : W == TEXT("thunder") ? FOsdsNatureRule::WeatherThunder : 0;
		}
		for (const FString& W : Words(O, TEXT("needs")))
		{
			R.Needs |= W == TEXT("sea_near") ? FOsdsNatureRule::NeedSea : W == TEXT("running_water") ? FOsdsNatureRule::NeedRunning :
				W == TEXT("open_field") ? FOsdsNatureRule::NeedField : W == TEXT("heavy_rain") ? FOsdsNatureRule::NeedHeavyRain :
				W == TEXT("thunder") ? FOsdsNatureRule::NeedThunder : W == TEXT("stopped") ? FOsdsNatureRule::NeedStopped : FOsdsNatureRule::NeedUnknown;
		}
		O.TryGetNumberField(TEXT("desert"), R.Desert);
		O.TryGetNumberField(TEXT("town"), R.Town);
		O.TryGetNumberField(TEXT("city"), R.City);
		O.TryGetNumberField(TEXT("leaf_off"), R.LeafOff);
		R.bLoop = !Numbers(O, TEXT("gap_s"), R.GapS, 2);
		Numbers(O, TEXT("distance_m"), R.DistanceM, 2);
		O.TryGetNumberField(TEXT("drop_m"), R.DropM);
		O.TryGetNumberField(TEXT("air_db_per_m"), R.AirDbPerM);
		O.TryGetNumberField(TEXT("max_at_once"), R.MaxAtOnce);
		double GainDb = 0.0;
		O.TryGetNumberField(TEXT("gain_db"), GainDb);
		R.Gain = FMath::Pow(10.0, FMath::Min(GainDb, 24.0) / 20.0);
		O.TryGetBoolField(TEXT("place"), R.bPlace);
		Text.Reset();
		O.TryGetStringField(TEXT("speed_fade"), Text);
		R.bHalfFade = Text == TEXT("half");
		Text.Reset();
		O.TryGetStringField(TEXT("distance_law"), Text);
		R.bLine = Text.StartsWith(TEXT("sqrt"));
		const TSharedPtr<FJsonObject>* Synth = nullptr;
		if (O.TryGetObjectField(TEXT("synth"), Synth) && Synth)
		{
			Text.Reset();
			(*Synth)->TryGetStringField(TEXT("voice"), Text);
			R.SynthVoice = VoiceOf(Text);
			(*Synth)->TryGetNumberField(TEXT("share"), R.SynthShare);
		}
		if (R.Id == TEXT("geese")) R.MoveMps = 17.0; // a flock in flight

		for (const FString& Name : Words(O, TEXT("sounds")))
		{
			if (const int32* Known = SoundAt.Find(Name)) { R.Sounds.Add(*Known); continue; }
			FSound S;
			S.File = Name + TEXT(".wav");
			if (bWithSound)
			{
				TArray<float> Wave;
				if (!OsdsReadWav(FPaths::Combine(Dir, S.File), Wave, S.Rate, OutError)) return false;
				S.Samples.SetNumUninitialized(Wave.Num());
				for (int32 I = 0; I < Wave.Num(); ++I) S.Samples[I] = static_cast<int16>(FMath::Clamp(FMath::RoundToInt32(Wave[I] * 32768.f), -32768, 32767));
				S.SecondHead = static_cast<int32>(SecondHeads.FindRef(Name) * S.Rate) % S.Samples.Num();
			}
			const int32 At = Sounds.Add(MoveTemp(S));
			SoundAt.Add(Name, At);
			R.Sounds.Add(At);
		}
		if (R.Sounds.IsEmpty()) { OutError = R.Id + TEXT(": no sounds"); return false; }
		Order.Add(Rules.Add(MoveTemp(R)));
	}
	Order.StableSort([this](int32 A, int32 B) { return Rules[A].Priority < Rules[B].Priority; });
	return true;
}

void FOsdsNatureBank::LevelsFor(const OsdsNature::FConditions& In, const OsdsNature::FBases& Bases, float* Out) const
{
	for (int32 I = 0; I < MaxRules; ++I) Out[I] = I < Rules.Num() ? static_cast<float>(OsdsNatureBankDetail::LevelOf(Rules[I], In, Bases)) : 0.f;
	// Three beds: the lowest priority number, then the loudest.
	for (;;)
	{
		int32 Count = 0, Last = INDEX_NONE;
		for (int32 I = 0; I < Rules.Num(); ++I)
		{
			if (Rules[I].Play != FOsdsNatureRule::EPlay::Bed || Out[I] <= 0.f) continue;
			++Count;
			if (Last == INDEX_NONE || Rules[I].Priority > Rules[Last].Priority || (Rules[I].Priority == Rules[Last].Priority && Out[I] < Out[Last])) Last = I;
		}
		if (Count <= MaxBeds) break;
		Out[Last] = 0.f;
	}
}

void FOsdsNatureBank::ShareWith(OsdsNature::FLevels& Levels, const float* RuleLevels) const
{
	double Leaves = 0.0;
	for (int32 I = 0; I < Rules.Num(); ++I)
	{
		const FOsdsNatureRule& R = Rules[I];
		if (RuleLevels[I] <= 0.f || R.SynthVoice == FOsdsNatureRule::NoVoice) continue;
		if (R.SynthVoice == FOsdsNatureRule::LeavesVoice) Leaves = FMath::Max(Leaves, R.SynthShare * RuleLevels[I]);
		else if (R.SynthVoice >= 0 && R.SynthVoice < OsdsNature::NumVoices) Levels.Voice[R.SynthVoice] *= 1.0 - R.SynthShare;
	}
	Levels.Leaves *= FMath::Sqrt(FMath::Max(1.0 - Leaves, 0.0)); // a share of the power
}

double FOsdsNaturePlayer::Random()
{
	State ^= State << 13;
	State ^= State >> 17;
	State ^= State << 5;
	return static_cast<double>(State) / 4294967296.0;
}

int32 FOsdsNaturePlayer::NumPlaying() const
{
	int32 N = 0;
	for (const FVoice& V : Voices) N += V.Rule != INDEX_NONE ? 1 : 0;
	return N;
}

int32 FOsdsNaturePlayer::NumBeds() const
{
	int32 N = 0;
	for (const FBed& B : Beds) N += B.Loud > 0.0 ? 1 : 0;
	return N;
}

void FOsdsNaturePlayer::Shift(const FVector2d& Moved)
{
	for (FVoice& V : Voices) V.PosM += Moved;
}

void FOsdsNaturePlayer::Start(FVoice& V, int32 RuleAt, const FInputs& In, const FEar& Ear)
{
	const FOsdsNatureRule& R = In.Bank->Rules[RuleAt];
	int32 Pick = FMath::Min(static_cast<int32>(Random() * R.Sounds.Num()), R.Sounds.Num() - 1);
	if (R.Sounds.Num() > 1 && R.Sounds[Pick] == LastSound[RuleAt]) Pick = (Pick + 1) % R.Sounds.Num();
	const int32 SoundIndex = R.Sounds[Pick];
	LastSound[RuleAt] = SoundIndex;
	const FOsdsNatureBank::FSound& S = In.Bank->Sounds[SoundIndex];

	FVoice Fresh;
	Fresh.Rule = RuleAt;
	Fresh.Sound = SoundIndex;
	Fresh.Step = S.Rate / OsdsNatureBankDetail::SampleRate;
	if (R.bLoop)
	{
		Fresh.At = Random() * (S.Samples.Num() - 1);
		// Two callers of one recording sing half of it apart.
		for (const FVoice& Other : Voices)
		{
			if (Other.Rule == RuleAt && Other.Sound == SoundIndex) Fresh.At = FMath::Fmod(Other.At + .5 * S.Samples.Num(), static_cast<double>(S.Samples.Num()));
		}
		Fresh.Loud = In.Level[RuleAt];
	}
	if (R.Play == FOsdsNatureRule::EPlay::Sky)
	{
		Fresh.Side = -.3 + .6 * Random();
	}
	else
	{
		Fresh.Step *= 1.0 + .06 * (Random() - .5);
		if (R.bLine) Fresh.PosM = In.ShoreM;
		else if ((R.Needs & FOsdsNatureRule::NeedRunning) != 0) Fresh.PosM = In.StreamM;
		else
		{
			// Beside the road, further ahead the faster the car goes: as the code-made callers.
			const double Away = FMath::Lerp(R.DistanceM[0], R.DistanceM[1], Random()) * (Random() < .5 ? -1.0 : 1.0);
			const double Along = -40.0 + 100.0 * Random() + FMath::Min(FMath::Abs(Ear.SpeedMps) * 3.0, 60.0);
			const FVector2d Ahead(FMath::Cos(Ear.HeadingRad), FMath::Sin(Ear.HeadingRad)), Right(-Ahead.Y, Ahead.X);
			Fresh.PosM = Ear.EarM + Ahead * Along + Right * Away;
			const double Way = UE_DOUBLE_TWO_PI * Random();
			Fresh.VelMps = FVector2d(FMath::Cos(Way), FMath::Sin(Way)) * R.MoveMps;
		}
	}
	V = Fresh;
}

void FOsdsNaturePlayer::Render(float* Out, int32 Frames, const FInputs& In, const FEar& Ear)
{
	using EPlay = FOsdsNatureRule::EPlay;
	if (!In.Bank || Frames < 1) return;
	const FOsdsNatureBank& Bank = *In.Bank;
	const int32 NumRules = FMath::Min(Bank.Rules.Num(), FOsdsNatureBank::MaxRules);
	if (Playing != In.Bank)
	{
		Playing = In.Bank;
		for (FVoice& V : Voices) V = FVoice();
		for (FBed& B : Beds) B = FBed();
		for (int32 I = 0; I < NumRules; ++I)
		{
			Due[I] = Bank.Rules[I].bLoop ? Random() : Random() * Bank.Rules[I].GapS[1];
			LastSound[I] = INDEX_NONE;
		}
		PlaceNow = Ear.Place;
	}
	const double Dt = Frames / OsdsNatureBankDetail::SampleRate;
	const double Quick = 1.0 - FMath::Exp(-Dt / .15);
	FullFade += (FMath::Pow(10.0, -Ear.MaskDb / 20.0) - FullFade) * Quick;
	HalfFade += (FMath::Pow(10.0, -Ear.MaskDb / 40.0) - HalfFade) * Quick;
	PlaceNow += (Ear.Place - PlaceNow) * (1.0 - FMath::Exp(-Dt / 1.0)); // 3 s to the new place
	auto Common = [&](const FOsdsNatureRule& R) { return R.Gain * In.Gain * (R.bPlace ? PlaceNow : 1.0) * (R.bHalfFade ? HalfFade : FullFade); };

	// The beds.
	for (int32 I = 0; I < NumRules; ++I)
	{
		const FOsdsNatureRule& R = Bank.Rules[I];
		if (R.Play != EPlay::Bed) continue;
		FBed& B = Beds[I];
		const double Want = In.bOn ? In.Level[I] : 0.0;
		if (Want <= 0.0 && B.Loud <= 0.0) continue;
		const FOsdsNatureBank::FSound& S = Bank.Sounds[R.Sounds[0]];
		const int32 N = S.Samples.Num();
		if (N < 2) continue;
		if (B.Loud <= 0.0 && B.Gain <= 0.0) B.At = static_cast<int32>(Random() * (N - 1));
		const double Move = Dt / (!In.bOn ? 1.0 : R.bHalfFade ? 6.0 : 4.0);
		B.Loud = B.Loud < Want ? FMath::Min(B.Loud + Move, Want) : FMath::Max(B.Loud - Move, Want);
		const double To = B.Loud * Common(R) / 32768.0;
		const double Step = (To - B.Gain) / Frames;
		int32 A = B.At, C = (B.At + S.SecondHead) % N;
		const int16* Data = S.Samples.GetData();
		for (int32 F = 0; F < Frames; ++F)
		{
			B.Gain += Step;
			const double Xa = Data[A], Xb = Data[C];
			Out[F * 2] += static_cast<float>(.686 * (Xa + .25 * Xb) * B.Gain);
			Out[F * 2 + 1] += static_cast<float>(.686 * (Xb + .25 * Xa) * B.Gain);
			if (++A >= N) A = 0;
			if (++C >= N) C = 0;
		}
		B.At = A;
		B.Gain = B.Loud > 0.0 ? To : 0.0;
	}

	// Newcomers: one a chunk, the most important rule first.
	int32 Free = INDEX_NONE;
	int32 Have[FOsdsNatureBank::MaxRules] = {};
	for (int32 I = 0; I < MaxVoices; ++I)
	{
		if (Voices[I].Rule == INDEX_NONE) Free = I;
		else ++Have[Voices[I].Rule];
	}
	for (const int32 I : Bank.Order)
	{
		const FOsdsNatureRule& R = Bank.Rules[I];
		if (R.Play == EPlay::Bed || !In.bOn || In.Level[I] <= 0.f) continue;
		// A rare caller's pause runs slower: the level is how often it calls.
		if (Have[I] < R.MaxAtOnce) Due[I] -= Dt * (R.bLoop ? 1.0 : In.Level[I] * FMath::Max(In.Hurry, 1.0));
		if (Due[I] > 0.0 || Have[I] >= R.MaxAtOnce || Free == INDEX_NONE) continue;
		Start(Voices[Free], I, In, Ear);
		Free = INDEX_NONE;
		Due[I] = R.bLoop ? 1.0 : FMath::Lerp(R.GapS[0], R.GapS[1], Random());
	}

	for (FVoice& V : Voices)
	{
		if (V.Rule == INDEX_NONE) continue;
		const FOsdsNatureRule& R = Bank.Rules[V.Rule];
		const FOsdsNatureBank::FSound& S = Bank.Sounds[V.Sound];
		const int32 N = S.Samples.Num();
		if (N < 2) { V.Rule = INDEX_NONE; continue; }
		double L = 1.0, Rt = 1.0, D = 0.0;
		if (R.Play == EPlay::Sky)
		{
			L = FMath::Sqrt(.5 * (1.0 - V.Side));
			Rt = FMath::Sqrt(.5 * (1.0 + V.Side));
		}
		else
		{
			// The nearest point of the water slides along as the car drives.
			if (R.bLine) V.PosM += (In.ShoreM - V.PosM) * (1.0 - FMath::Exp(-Dt / .7));
			else if ((R.Needs & FOsdsNatureRule::NeedRunning) != 0) V.PosM += (In.StreamM - V.PosM) * (1.0 - FMath::Exp(-Dt / .7));
			else V.PosM += V.VelMps * Dt;
			const FVector2d To = V.PosM - Ear.EarM;
			D = FMath::Max(To.Size(), 1.0);
			const double Law = 10.0 / FMath::Max(D, 6.0);
			const double G = (R.bLine ? FMath::Sqrt(Law) : Law) * FMath::Pow(10.0, -R.AirDbPerM * D / 20.0);
			const double Side = .8 * (To.X * -FMath::Sin(Ear.ViewRad) + To.Y * FMath::Cos(Ear.ViewRad)) / D; // +1 to the right
			L = G * FMath::Sqrt(.5 * (1.0 - Side));
			Rt = G * FMath::Sqrt(.5 * (1.0 + Side));
		}
		if (!In.bOn || (R.bLoop && In.Level[V.Rule] <= 0.f) || D > R.DropM) V.bLeaving = true;
		V.Fade = FMath::Clamp(V.Fade + (V.bLeaving ? -Dt : Dt / (R.bLoop ? 1.5 : .02)), 0.0, 1.0);
		if (R.bLoop && !V.bLeaving) V.Loud += (In.Level[V.Rule] - V.Loud) * (1.0 - FMath::Exp(-Dt / 1.5));
		const double G = V.Fade * V.Loud * Common(R) / 32768.0;
		const double ToL = L * G, ToR = Rt * G;
		const double StepL = (ToL - V.GainL) / Frames, StepR = (ToR - V.GainR) / Frames;
		const int16* Data = S.Samples.GetData();
		bool bEnded = false;
		for (int32 F = 0; F < Frames; ++F)
		{
			const int32 I0 = FMath::Min(static_cast<int32>(V.At), N - 1);
			const int32 I1 = I0 + 1 < N ? I0 + 1 : R.bLoop ? 0 : I0;
			const double X = FMath::Lerp(static_cast<double>(Data[I0]), static_cast<double>(Data[I1]), V.At - I0);
			V.GainL += StepL;
			V.GainR += StepR;
			Out[F * 2] += static_cast<float>(X * V.GainL);
			Out[F * 2 + 1] += static_cast<float>(X * V.GainR);
			V.At += V.Step;
			if (V.At >= N)
			{
				if (!R.bLoop) { bEnded = true; break; }
				V.At -= N;
			}
		}
		if (bEnded || (V.bLeaving && V.Fade <= 0.0)) V.Rule = INDEX_NONE;
	}
}
