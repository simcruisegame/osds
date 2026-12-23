// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"
#include "Audio/OsdsNatureSynth.h"
#include "Dom/JsonObject.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#if WITH_DEV_AUTOMATION_TESTS

// Birds, insects and leaves (osds.Audio.Nature): each caller in its band and no steady tone, the rules of
// time, season, weather and place, and the car over it all. No device, no renderer.
namespace OsdsNatureTests
{
	using FNature = FOsdsNatureSynth;
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter;

	const TCHAR* Name(int32 Voice)
	{
		static const TCHAR* Names[] = { TEXT("cardinal"), TEXT("robin"), TEXT("blackbird"), TEXT("dove"), TEXT("field cricket"), TEXT("tree cricket"), TEXT("katydid"), TEXT("peeper") };
		return Names[Voice];
	}

	double Db(double Power) { return 10.0 * FMath::LogX(10.0, FMath::Max(Power, 1e-30)); }

	/** Interleaved stereo after Settle seconds. */
	TArray<float> Listen(const FNature::FInputs& In, double Seconds, double Settle = 0.0)
	{
		FNature Synth;
		TArray<float> Buffer, Out;
		const int32 Block = 512, Skip = static_cast<int32>(Settle * FNature::SampleRate / Block), Blocks = static_cast<int32>(Seconds * FNature::SampleRate / Block);
		Buffer.SetNumZeroed(Block * 2);
		Out.Reserve(Blocks * Block * 2);
		for (int32 B = 0; B < Skip + Blocks; ++B)
		{
			Synth.Render(Buffer.GetData(), Block, In);
			if (B >= Skip) Out.Append(Buffer);
		}
		return Out;
	}

	double MeanPower(const TArray<float>& X)
	{
		double E = 0.0;
		for (const float V : X) E += static_cast<double>(V) * V;
		return X.Num() > 0 ? E / X.Num() : 0.0;
	}

	double Peak(const TArray<float>& X)
	{
		double P = 0.0;
		for (const float V : X) P = FMath::IsFinite(V) ? FMath::Max(P, static_cast<double>(FMath::Abs(V))) : 1e9;
		return P;
	}

	constexpr int32 Window = 4096;

	/** The mean power spectrum of both ears summed to one (Hann, 4096 samples, 5.4 Hz a bin). */
	TArray<double> Spectrum(const TArray<float>& Stereo)
	{
		TArray<double> Sum, Re, Im;
		Sum.SetNumZeroed(Window / 2);
		Re.SetNumZeroed(Window);
		Im.SetNumZeroed(Window);
		const int32 Frames = Stereo.Num() / 2;
		int32 Count = 0;
		for (int32 From = 0; From + Window <= Frames; From += Window, ++Count)
		{
			for (int32 I = 0, J = 0; I < Window; ++I)
			{
				// Bit-reversed order for the FFT below.
				const int32 F = From + I;
				Re[J] = (static_cast<double>(Stereo[F * 2]) + Stereo[F * 2 + 1]) * (.5 - .5 * FMath::Cos(UE_DOUBLE_TWO_PI * I / Window));
				Im[J] = 0.0;
				int32 Bit = Window >> 1;
				for (; Bit > 0 && (J & Bit); Bit >>= 1) J ^= Bit;
				J |= Bit;
			}
			for (int32 Len = 2; Len <= Window; Len <<= 1)
			{
				const double A = -UE_DOUBLE_TWO_PI / Len, Wr = FMath::Cos(A), Wi = FMath::Sin(A);
				for (int32 I = 0; I < Window; I += Len)
				{
					double Cr = 1.0, Ci = 0.0;
					for (int32 K = 0; K < Len / 2; ++K)
					{
						const int32 P = I + K, Q = P + Len / 2;
						const double Tr = Re[Q] * Cr - Im[Q] * Ci, Ti = Re[Q] * Ci + Im[Q] * Cr;
						Re[Q] = Re[P] - Tr;
						Im[Q] = Im[P] - Ti;
						Re[P] += Tr;
						Im[P] += Ti;
						const double Nr = Cr * Wr - Ci * Wi;
						Ci = Cr * Wi + Ci * Wr;
						Cr = Nr;
					}
				}
			}
			for (int32 K = 0; K < Window / 2; ++K) Sum[K] += Re[K] * Re[K] + Im[K] * Im[K];
		}
		for (double& V : Sum) V /= FMath::Max(Count, 1);
		return Sum;
	}

	double Band(const TArray<double>& Power, double LowHz, double HighHz)
	{
		double E = 0.0;
		for (int32 K = 0; K < Power.Num(); ++K)
		{
			const double Hz = static_cast<double>(K) * FNature::SampleRate / Window;
			if (Hz >= LowHz && Hz <= HighHz) E += Power[K];
		}
		return E;
	}

	/** 40 N, 90 W in May: sunrise at an hour angle of -108 degrees. */
	OsdsNature::FConditions Dawn()
	{
		OsdsNature::FConditions C;
		C.bKnown = true;
		C.Month = 5;
		C.SunDeclinationDeg = 20.0;
		C.SunHourAngleDeg = -103.0;
		C.SunElevationDeg = 3.4;
		C.TemperatureC = 14.0;
		C.WindMps = 1.5;
		return C;
	}

	OsdsNature::FConditions Midday()
	{
		OsdsNature::FConditions C = Dawn();
		C.Month = 6;
		C.SunHourAngleDeg = 0.0;
		C.SunElevationDeg = 70.0;
		C.TemperatureC = 24.0;
		C.WindMps = 3.0;
		return C;
	}

	OsdsNature::FConditions SummerNight()
	{
		OsdsNature::FConditions C = Dawn();
		C.Month = 8;
		C.SunHourAngleDeg = 165.0;
		C.SunElevationDeg = -30.0;
		C.TemperatureC = 24.0;
		return C;
	}

	FNature::FInputs Standing(const OsdsNature::FConditions& C)
	{
		FNature::FInputs In;
		In.Levels = OsdsNature::LevelsFor(C);
		In.bCabin = false;
		return In;
	}

	double Sum(const OsdsNature::FLevels& L, EOsdsNatureVoice From, EOsdsNatureVoice To)
	{
		double S = 0.0;
		for (int32 V = static_cast<int32>(From); V <= static_cast<int32>(To); ++V) S += L.Voice[V];
		return S;
	}

	double Birds(const OsdsNature::FConditions& C) { return Sum(OsdsNature::LevelsFor(C), EOsdsNatureVoice::Cardinal, EOsdsNatureVoice::Dove); }
	double Insects(const OsdsNature::FConditions& C) { return Sum(OsdsNature::LevelsFor(C), EOsdsNatureVoice::FieldCricket, EOsdsNatureVoice::Katydid); }
	double Frogs(const OsdsNature::FConditions& C) { return Sum(OsdsNature::LevelsFor(C), EOsdsNatureVoice::Peeper, EOsdsNatureVoice::Peeper); }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsNatureSpectrumTest, "OSDS.Audio.Nature.Spectrum", OsdsNatureTests::Flags)
bool FOsdsNatureSpectrumTest::RunTest(const FString& Parameters)
{
	using namespace OsdsNatureTests;
	// One caller of each kind alone.
	for (int32 V = 0; V < OsdsNature::NumVoices; ++V)
	{
		const EOsdsNatureVoice Voice = static_cast<EOsdsNatureVoice>(V);
		FNature::FInputs In;
		In.bCabin = false;
		In.Levels.Place = 1.0;
		In.Levels.TemperatureC = 24.0;
		In.Levels.Voice[V] = .9 / OsdsNature::MaxCallers(Voice);
		const TArray<float> X = Listen(In, 90.0);
		double Low = 0.0, High = 0.0;
		OsdsNature::BandHz(Voice, Low, High);
		const TArray<double> Power = Spectrum(X);
		const double Share = Band(Power, Low, High) / FMath::Max(Band(Power, 0.0, 12000.0), 1e-30);
		// A call, not a tone: a good part of the 20 ms windows is far under the loudest.
		const int32 Step = FNature::SampleRate / 50 * 2;
		TArray<double> Windows;
		double Loudest = 0.0;
		for (int32 I = 0; I + Step <= X.Num(); I += Step)
		{
			double E = 0.0;
			for (int32 K = 0; K < Step; ++K) E += static_cast<double>(X[I + K]) * X[I + K];
			Windows.Add(E);
			Loudest = FMath::Max(Loudest, E);
		}
		int32 Quiet = 0;
		for (const double E : Windows) Quiet += E < Loudest * .0025 ? 1 : 0; // 26 dB down
		const double QuietShare = static_cast<double>(Quiet) / FMath::Max(Windows.Num(), 1);
		AddInfo(FString::Printf(TEXT("%-14s %.1f %% in %.0f-%.0f Hz, rms %.1f dBFS, peak %.3f, quiet %.0f %% of the time"), Name(V), 100.0 * Share, Low, High, Db(MeanPower(X)), Peak(X), 100.0 * QuietShare));
		TestTrue(FString::Printf(TEXT("%s is heard"), Name(V)), Peak(X) > .003);
		TestTrue(FString::Printf(TEXT("%s stays in its band (%.3f over .95)"), Name(V), Share), Share > .95);
		TestTrue(FString::Printf(TEXT("%s is no steady tone (quiet %.2f of the time)"), Name(V), QuietShare), QuietShare > .2);
	}

	// Everything at once, driving slowly through it: no clipping, no bad sample.
	{
		FNature Synth;
		FNature::FInputs In;
		In.bCabin = false;
		In.Levels.Place = 1.0;
		In.Levels.Leaves = .03;
		for (double& L : In.Levels.Voice) L = 1.0;
		TArray<float> Buffer;
		Buffer.SetNumZeroed(512 * 2);
		double Top = 0.0;
		int32 Most = 0;
		const double From = FPlatformTime::Seconds();
		const int32 Blocks = 60 * FNature::SampleRate / 512;
		for (int32 B = 0; B < Blocks; ++B)
		{
			In.EarM.X += 3.0 * 512 / FNature::SampleRate;
			Synth.Render(Buffer.GetData(), 512, In);
			Top = FMath::Max(Top, Peak(Buffer));
			Most = FMath::Max(Most, Synth.NumSinging());
		}
		AddInfo(FString::Printf(TEXT("all callers: peak %.3f, up to %d at once, %.2f ms of processor a second of sound"), Top, Most, (FPlatformTime::Seconds() - From) * 1000.0 / 60.0));
		TestTrue(FString::Printf(TEXT("no clipping (peak %.3f)"), Top), Top > .01 && Top < .5); // the soft limit starts at .5: over it the mix is too loud
		TestTrue(TEXT("never more callers than the fixed number"), Most <= FNature::MaxSingers);
	}

	// A moved origin (kilometres in one frame) is not heard.
	{
		FNature Stay, Move;
		FNature::FInputs A = Standing(Dawn());
		TArray<float> Xa, Xb;
		Xa.SetNumZeroed(512 * 2);
		Xb.SetNumZeroed(512 * 2);
		double Worst = 0.0;
		for (int32 B = 0; B < 400; ++B)
		{
			FNature::FInputs Moved = A;
			if (B >= 200) Moved.EarM = FVector2d(-2400.0, 1200.0);
			Stay.Render(Xa.GetData(), 512, A);
			Move.Render(Xb.GetData(), 512, Moved);
			for (int32 I = 0; I < Xa.Num(); ++I) Worst = FMath::Max(Worst, static_cast<double>(FMath::Abs(Xa[I] - Xb[I])));
		}
		TestTrue(FString::Printf(TEXT("the same sound after the origin moves (difference %.6f)"), Worst), Worst < 1e-4);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsNatureRulesTest, "OSDS.Audio.Nature.Rules", OsdsNatureTests::Flags)
bool FOsdsNatureRulesTest::RunTest(const FString& Parameters)
{
	using namespace OsdsNatureTests;
	AddInfo(FString::Printf(TEXT("birds: dawn %.2f, midday %.2f, night %.2f; insects on a summer night %.2f"), Birds(Dawn()), Birds(Midday()), Birds(SummerNight()), Insects(SummerNight())));
	TestTrue(TEXT("birds call at dawn"), Birds(Dawn()) > 2.0);
	TestTrue(TEXT("few birds at midday, but some"), Birds(Midday()) > .05 && Birds(Midday()) < .4 * Birds(Dawn()));
	TestEqual(TEXT("no birds at night"), Birds(SummerNight()), 0.0);
	TestTrue(TEXT("crickets and katydids on a warm summer night"), Insects(SummerNight()) > 2.0);
	TestEqual(TEXT("no insects by day"), Insects(Midday()), 0.0);

	OsdsNature::FConditions C = SummerNight();
	C.TemperatureC = 0.0;
	TestEqual(TEXT("no crickets at 0 C"), Insects(C), 0.0);
	C = SummerNight();
	C.Month = 1;
	TestEqual(TEXT("no crickets in a northern January"), Insects(C), 0.0);
	C = Dawn();
	C.bRaining = true;
	TestTrue(TEXT("fewer birds in rain"), Birds(C) < .5 * Birds(Dawn()));
	C = Dawn();
	C.Month = 1;
	TestTrue(TEXT("fewer birds in winter"), Birds(C) < .5 * Birds(Dawn()));

	C = Dawn();
	TestTrue(TEXT("mourning doves in the lower 48"), Sum(OsdsNature::LevelsFor(C), EOsdsNatureVoice::Dove, EOsdsNatureVoice::Dove) > .5);
	C.LatitudeDeg = 61.2;
	C.LongitudeDeg = -149.9;
	TestEqual(TEXT("no mourning doves in Alaska"), Sum(OsdsNature::LevelsFor(C), EOsdsNatureVoice::Dove, EOsdsNatureVoice::Dove), 0.0);

	C = SummerNight();
	C.Month = 4;
	C.TemperatureC = 12.0;
	TestEqual(TEXT("no frogs without water"), Frogs(C), 0.0);
	C.bWaterNear = true;
	TestTrue(TEXT("spring frogs near water"), Frogs(C) > .5);
	C.Month = 9;
	TestEqual(TEXT("no spring frogs in September"), Frogs(C), 0.0);

	// The city against the country, by ear.
	for (const bool bNight : { false, true })
	{
		OsdsNature::FConditions Country = bNight ? SummerNight() : Dawn();
		Country.WindMps = 0.0;
		OsdsNature::FConditions City = Country;
		City.Town = City.City = 1.0;
		const double Down = Db(MeanPower(Listen(Standing(Country), 40.0, 5.0))) - Db(MeanPower(Listen(Standing(City), 40.0, 5.0)));
		AddInfo(FString::Printf(TEXT("%s: a dense city is %.1f dB under the country"), bNight ? TEXT("night") : TEXT("dawn"), Down));
		TestTrue(TEXT("the city is at least 10 dB quieter than the country"), Down > 10.0);
	}

	// Nothing known: silence, and no error.
	TestTrue(TEXT("silent without data"), Peak(Listen(Standing(OsdsNature::FConditions()), 5.0)) < 1e-6);

	// Dolbear's law: 40 chirps a minute at 50 F, 148 at 77 F, none at 40 F.
	TestTrue(TEXT("Dolbear at 10 C"), FMath::IsNearlyEqual(OsdsNature::DolbearChirpsPerMinute(10.0), 40.0, .01));
	TestTrue(TEXT("Dolbear at 25 C"), FMath::IsNearlyEqual(OsdsNature::DolbearChirpsPerMinute(25.0), 148.0, .01));
	TestTrue(TEXT("Dolbear at 0 C"), OsdsNature::DolbearChirpsPerMinute(0.0) == 0.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsNatureMaskingTest, "OSDS.Audio.Nature.Masking", OsdsNatureTests::Flags)
bool FOsdsNatureMaskingTest::RunTest(const FString& Parameters)
{
	using namespace OsdsNatureTests;
	// The road and the wind in the cabin at 100 km/h.
	TArray<float> Road;
	{
		FOsdsRoadNoiseSynth Synth;
		FOsdsRoadNoiseSynth::FInputs In;
		In.SpeedMps = 100.0 / 3.6;
		TArray<float> Buffer;
		Buffer.SetNumZeroed(512 * 2);
		for (int32 B = 0; B < 200; ++B)
		{
			Synth.Render(Buffer.GetData(), 512, In);
			if (B >= 40) Road.Append(Buffer);
		}
	}
	const double RoadHigh = Band(Spectrum(Road), 1000.0, 7000.0);
	for (const bool bNight : { false, true })
	{
		const TCHAR* When = bNight ? TEXT("summer night") : TEXT("dawn");
		FNature::FInputs In = Standing(bNight ? SummerNight() : Dawn());
		const double Outside = Db(MeanPower(Listen(In, 20.0, 5.0)));
		In.bCabin = true;
		const double Inside = Db(MeanPower(Listen(In, 20.0, 5.0)));
		In.SpeedMps = 100.0 / 3.6;
		In.EngineShare = .3;
		const TArray<float> Fast = Listen(In, 20.0, 5.0);
		const double Under = Db(MeanPower(Road)) - Db(MeanPower(Fast));
		// The road is loudest far below the birds: ask in their own octaves too.
		const double UnderHigh = Db(RoadHigh) - Db(Band(Spectrum(Fast), 1000.0, 7000.0));
		AddInfo(FString::Printf(TEXT("%s: outside %.1f dBFS, in the cabin %.1f; at 100 km/h %.1f dB under the road, %.1f dB in 1-7 kHz"), When, Outside, Inside, Under, UnderHigh));
		TestTrue(TEXT("quieter in the closed cabin"), Inside < Outside - 6.0);
		TestTrue(TEXT("at 100 km/h at least 20 dB under the road noise"), Under >= 20.0);
		TestTrue(TEXT("and in the birds' own octaves"), UnderHigh >= 20.0);
	}
	double Last = -1.0;
	for (const double Kmh : { 0.0, 20.0, 50.0, 100.0, 160.0, 250.0 })
	{
		const double Down = OsdsNature::CarMaskDb(Kmh / 3.6, -1.0);
		TestTrue(FString::Printf(TEXT("further down at %.0f km/h (%.0f dB)"), Kmh, Down), Down > Last);
		Last = Down;
	}
	TestTrue(TEXT("a lap at 250 km/h is silent"), Last > 100.0);
	TestTrue(TEXT("a revving engine covers it"), OsdsNature::CarMaskDb(0.0, 1.0) > OsdsNature::CarMaskDb(0.0, 0.0) && OsdsNature::CarMaskDb(0.0, 0.0) > 0.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsNatureRecordingsTest, "OSDS.Audio.Nature.Recordings", OsdsNatureTests::Flags)
bool FOsdsNatureRecordingsTest::RunTest(const FString& Parameters)
{
	using namespace OsdsNatureTests;
	FOsdsNatureBank Bank;
	FString Error, Text;
	if (!TestTrue(TEXT("the recordings load"), Bank.Load(FOsdsNatureBank::DefaultDir(), true, Error))) { AddError(Error); return false; }
	TestEqual(TEXT("40 files"), Bank.Sounds.Num(), 40);
	TestTrue(TEXT("under 24 MB in memory"), Bank.NumBytes() < 24 * 1024 * 1024);

	auto RuleAt = [&Bank](const FString& Id) { return Bank.Rules.IndexOfByPredicate([&Id](const FOsdsNatureRule& R) { return R.Id == Id; }); };

	// The worked places of rules.json.
	TSharedPtr<FJsonObject> Root;
	TestTrue(TEXT("rules.json reads"), FFileHelper::LoadFileToString(Text, *FPaths::Combine(FOsdsNatureBank::DefaultDir(), TEXT("rules.json"))));
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid()) return false;
	const TArray<TSharedPtr<FJsonValue>>* Examples = nullptr;
	if (!TestTrue(TEXT("worked places"), Root->TryGetArrayField(TEXT("worked_examples"), Examples) && Examples && Examples->Num() > 0)) return false;
	for (const TSharedPtr<FJsonValue>& Value : *Examples)
	{
		const TSharedPtr<FJsonObject> Example = Value->AsObject();
		const TSharedPtr<FJsonObject> Given = Example->GetObjectField(TEXT("inputs")), Expected = Example->GetObjectField(TEXT("levels"));
		const FString Place = Example->GetStringField(TEXT("place"));
		auto Get = [&Given](const TCHAR* Field) { double X = 0.0; Given->TryGetNumberField(Field, X); return X; };
		const FString Weather = Given->GetStringField(TEXT("wx"));
		OsdsNature::FConditions C;
		C.bKnown = true;
		C.LatitudeDeg = Get(TEXT("lat"));
		C.LongitudeDeg = Get(TEXT("lon"));
		C.Month = static_cast<int32>(Get(TEXT("month")));
		C.SunElevationDeg = Get(TEXT("sun"));
		C.TemperatureC = Get(TEXT("t"));
		C.WindMps = Get(TEXT("wind"));
		C.bRaining = Weather == TEXT("rain") || Weather == TEXT("thunder");
		C.RainMmPerH = !C.bRaining ? 0.0 : Get(TEXT("heavy_rain")) > 0.0 ? 10.0 : 1.5;
		C.bThunder = Get(TEXT("thunder")) > 0.0;
		C.Arid = Get(TEXT("desert"));
		C.Town = Get(TEXT("town"));
		C.City = Get(TEXT("city"));
		C.LeafOff = Get(TEXT("bare"));
		C.bWaterNear = Get(TEXT("fresh")) > 0.0;
		C.bSeaNear = Get(TEXT("sea_near")) > 0.0;
		C.bRunningWater = Get(TEXT("running_water")) > 0.0;
		C.bOpenField = Get(TEXT("open_field")) > 0.0;
		float Levels[FOsdsNatureBank::MaxRules];
		Bank.LevelsFor(C, OsdsNature::BasesAt(C, Get(TEXT("dawn")), 0.0), Levels);
		for (int32 I = 0; I < Bank.Rules.Num(); ++I)
		{
			double Want = 0.0;
			Expected->TryGetNumberField(Bank.Rules[I].Id, Want);
			TestTrue(FString::Printf(TEXT("%s: %s %.2f, wanted %.2f"), *Place, *Bank.Rules[I].Id, Levels[I], Want), FMath::Abs(Levels[I] - Want) < .012);
		}
	}

	// A canal has no surf, a bay's is softer.
	{
		OsdsNature::FConditions C = Midday();
		C.bSeaNear = true;
		float Coast[FOsdsNatureBank::MaxRules], Canal[FOsdsNatureBank::MaxRules];
		Bank.LevelsFor(C, OsdsNature::BasesFor(C), Coast);
		C.SeaOpen = 0.0;
		Bank.LevelsFor(C, OsdsNature::BasesFor(C), Canal);
		const int32 Surf = RuleAt(TEXT("surf"));
		TestTrue(TEXT("surf on the coast, none on a canal"), Bank.Rules.IsValidIndex(Surf) && Coast[Surf] > .9f && Canal[Surf] == 0.f);
	}

	// A recorded robin takes its share from the code-made one.
	{
		const OsdsNature::FConditions C = Dawn();
		OsdsNature::FLevels Before = OsdsNature::LevelsFor(C), After = Before;
		float Levels[FOsdsNatureBank::MaxRules];
		Bank.LevelsFor(C, OsdsNature::BasesFor(C), Levels);
		Bank.ShareWith(After, Levels);
		const int32 Robin = static_cast<int32>(EOsdsNatureVoice::Robin), Dove = static_cast<int32>(EOsdsNatureVoice::Dove);
		TestTrue(TEXT("half the code-made robins"), FMath::IsNearlyEqual(After.Voice[Robin], .5 * Before.Voice[Robin], 1e-6));
		TestEqual(TEXT("the dove has no recording and stays"), After.Voice[Dove], Before.Voice[Dove]);
	}

	// Everything at once, for two minutes of slow driving: the caps hold and nothing clips.
	{
		FNature Synth;
		FNature::FInputs In;
		In.bCabin = false;
		In.Levels.Place = 1.0;
		In.Recordings.Bank = &Bank;
		In.Recordings.Hurry = 20.0;
		int32 Beds = 0;
		for (int32 I = 0; I < Bank.Rules.Num(); ++I) In.Recordings.Level[I] = Bank.Rules[I].Play != FOsdsNatureRule::EPlay::Bed || Beds++ < FOsdsNatureBank::MaxBeds ? 1.f : 0.f;
		TArray<float> Buffer;
		Buffer.SetNumZeroed(512 * 2);
		double Top = 0.0, Power = 0.0;
		int32 MostCalls = 0, MostBeds = 0;
		const int32 Blocks = 120 * FNature::SampleRate / 512;
		const double From = FPlatformTime::Seconds();
		for (int32 B = 0; B < Blocks; ++B)
		{
			In.EarM.X += 3.0 * 512 / FNature::SampleRate;
			In.Recordings.ShoreM = In.EarM + FVector2d(0.0, 80.0);
			In.Recordings.StreamM = In.EarM + FVector2d(0.0, -20.0);
			Synth.Render(Buffer.GetData(), 512, In);
			Top = FMath::Max(Top, Peak(Buffer));
			Power += MeanPower(Buffer) / Blocks;
			MostCalls = FMath::Max(MostCalls, Synth.GetPlayer().NumPlaying());
			MostBeds = FMath::Max(MostBeds, Synth.GetPlayer().NumBeds());
		}
		AddInfo(FString::Printf(TEXT("all recordings: rms %.1f dBFS, peak %.3f, up to %d calls and %d beds, %.2f ms of processor a second of sound"), Db(Power), Top, MostCalls, MostBeds, (FPlatformTime::Seconds() - From) * 1000.0 / 120.0));
		TestTrue(TEXT("they are heard"), Power > 1e-6);
		TestTrue(FString::Printf(TEXT("no clipping (peak %.3f)"), Top), Top < .81);
		TestTrue(TEXT("several calls, never over eight"), MostCalls > 2 && MostCalls <= FOsdsNaturePlayer::MaxVoices);
		TestEqual(TEXT("three beds"), MostBeds, FOsdsNatureBank::MaxBeds);

		// Switched off: all gone after two seconds.
		In.Recordings.bOn = false;
		for (int32 B = 0; B < 2 * FNature::SampleRate / 512; ++B) Synth.Render(Buffer.GetData(), 512, In);
		TestTrue(TEXT("silent when switched off"), Peak(Buffer) < 1e-6 && Synth.GetPlayer().NumPlaying() == 0 && Synth.GetPlayer().NumBeds() == 0);

		// The car covers them: a rainless lap at speed is silent.
		FNature::FInputs Fast = In;
		Fast.Recordings.bOn = true;
		Fast.SpeedMps = 160.0 / 3.6;
		for (int32 I = 0; I < Bank.Rules.Num(); ++I) if (Bank.Rules[I].bHalfFade) Fast.Recordings.Level[I] = 0.f;
		TestTrue(TEXT("silent at 160 km/h"), Peak(Listen(Fast, 5.0, 10.0)) < 1e-4);
	}
	return true;
}

// Listening files: Saved/Audio/nature-<scene>.wav, 20 s each at the game's own level. The first three stand outside with the engine
// off; the -seat ones are what is left in the driver's seat, stopped and idling (the engine itself is not in the file).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsNatureWavTest, "OSDS.Audio.Nature.Wav", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOsdsNatureWavTest::RunTest(const FString& Parameters)
{
	using namespace OsdsNatureTests;
	struct FScene { const TCHAR* File; OsdsNature::FConditions At; bool bSeat; };
	FScene Scenes[] = { { TEXT("nature-dawn-country.wav"), Dawn(), false }, { TEXT("nature-midday-suburb.wav"), Midday(), false }, { TEXT("nature-summer-night.wav"), SummerNight(), false },
		{ TEXT("nature-dawn-country-seat.wav"), Dawn(), true }, { TEXT("nature-summer-night-seat.wav"), SummerNight(), true } };
	Scenes[1].At.Town = 1.0;
	for (const FScene& Scene : Scenes)
	{
		FNature::FInputs In = Standing(Scene.At);
		In.bCabin = Scene.bSeat;
		In.EngineShare = Scene.bSeat ? 0.0 : -1.0;
		const TArray<float> X = Listen(In, 20.0, 10.0);
		const uint32 Rate = FNature::SampleRate;
		TArray<uint8> Wav;
		auto U32 = [&Wav](uint32 V) { for (int32 B = 0; B < 4; ++B) Wav.Add((V >> (8 * B)) & 255); };
		auto U16 = [&Wav](uint16 V) { Wav.Add(V & 255); Wav.Add(V >> 8); };
		Wav.Append((const uint8*)"RIFF", 4); U32(36 + X.Num() * 2); Wav.Append((const uint8*)"WAVEfmt ", 8);
		U32(16); U16(1); U16(2); U32(Rate); U32(Rate * 4); U16(4); U16(16); Wav.Append((const uint8*)"data", 4); U32(X.Num() * 2);
		for (const float S : X) U16(static_cast<uint16>(static_cast<int16>(FMath::Clamp(S, -1.f, 1.f) * 32767.f)));
		const FString Path = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Audio"), Scene.File);
		TestTrue(FString::Printf(TEXT("wrote %s"), Scene.File), FFileHelper::SaveArrayToFile(Wav, *Path));
		AddInfo(FString::Printf(TEXT("%s: rms %.1f dBFS, peak %.3f"), Scene.File, Db(MeanPower(X)), Peak(X)));
		TestTrue(FString::Printf(TEXT("%s is not silent and does not clip"), Scene.File), Peak(X) > .001 && Peak(X) < .5);
	}
	return true;
}

#endif
