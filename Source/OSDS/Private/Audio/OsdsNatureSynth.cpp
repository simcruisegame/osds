// Copyright OSDS contributors. All Rights Reserved.

#include "Audio/OsdsNatureSynth.h"

// Facts used (looked up 2026-12-22, most of them in search results, not on the full page or paper; only numbers,
// no recordings and no spectrogram copies):
// - Northern cardinal: whistles between 1 and 8 kHz; "what" syllables of about 0.1 s rising from 2 to 4 kHz and
//   "cheer" syllables of about 0.6 s falling from 6 to 2 kHz (Birds of the World, Northern Cardinal, Sounds).
// - American robin: about 10 clear whistles from a few syllables, fewer than a dozen phrases a song (Cornell Lab,
//   Bird Academy); about 1300 songs an hour (Journey North, a rough count). Its 1.8-3.2 kHz band is an estimate.
// - Red-winged blackbird: brief introductory notes, then a longer trill that reaches about 6 kHz; its peak energy, and
//   the part that carries over distance, is in 2.5-4.0 kHz (Brenowitz 1982, summary only).
//   The lengths and the trill's rate are estimates.
// - Mourning dove: five notes at 390 Hz, the second at 650 Hz (sonogram of a Maine bird, fssbirding.org.uk).
//   The lengths are estimates.
// - Fall field cricket: 4.7 kHz at 24.4 C (Singing Insects of North America, SINA, as quoted in search
//   results; page not read, and a second search did not find it again); 2-3 chirps a second of 3-5
//   pulses (Wikipedia, Gryllus pennsylvanicus). Its pulse rate is an estimate.
// - Snowy tree cricket: 2.7 kHz, chirps of 8 or 5 pulses at 52 a second in groups 2,3,3 or 2,3, at 25 C (SINA,
//   as quoted in search results; page not read). Another source gives 3 kHz (Espace pour la vie).
//   Chirps a minute follow Dolbear's law: T(F) = 50 + (N - 40) / 4 (Dolbear 1897).
// - Common true katydid: chirps of two or more pulse trains, three make "ka-ty-did" (BioAcoustica). Its 4 kHz
//   middle, its lengths and its rate are estimates.
// - Spring peeper: 2.9 kHz on average, 2.5-3.5 (Hanna et al. 2014); a note about once a second (US National Park
//   Service); faster and shorter when warm (Hanna et al. 2014). The length is an estimate.
// - Wind in vegetation lies mostly in 0.5-10 kHz (Boersma and Etienne, Institute of Acoustics). The level is an estimate.
// Loudness, distances, seasons, ranges and every other number here are estimates.
namespace OsdsNatureDetail
{
	struct FKind
	{
		double LowHz;
		double HighHz;
		double Peak;     // of a note 10 m away
		double NearM;    // from the car's path
		double FarM;
		int32 Max;
	};

	const FKind& Kind(EOsdsNatureVoice Voice)
	{
		static const FKind Kinds[OsdsNature::NumVoices] = {
			{ 1800.0, 6500.0, .28, 12.0, 60.0, 2 },   // cardinal
			{ 1700.0, 3400.0, .24, 10.0, 60.0, 3 },   // robin
			{ 2000.0, 4200.0, .24, 12.0, 70.0, 2 },   // blackbird
			{ 330.0, 720.0, .18, 20.0, 80.0, 1 },     // dove
			{ 4300.0, 5100.0, .10, 6.0, 30.0, 3 },    // field cricket
			{ 2400.0, 3000.0, .09, 8.0, 40.0, 3 },   // tree cricket
			{ 2500.0, 6000.0, .14, 15.0, 50.0, 3 },   // katydid
			{ 2400.0, 3500.0, .20, 30.0, 110.0, 4 },  // peeper
		};
		return Kinds[static_cast<int32>(Voice)];
	}

	double Step(double From, double To, double X)
	{
		const double T = FMath::Clamp((X - From) / (To - From), 0.0, 1.0);
		return T * T * (3.0 - 2.0 * T);
	}

	double Pole(double Hz) { return 1.0 - FMath::Exp(-UE_DOUBLE_TWO_PI * Hz / FOsdsNatureSynth::SampleRate); }

	/** The pace of an insect's muscles: 1 at 25 C, straight down to nothing at 4 C (estimate, after Dolbear's line). */
	double Pace(double TemperatureC) { return FMath::Clamp((TemperatureC - 4.0) / 21.0, .3, 1.6); }

	constexpr int32 ChunkFrames = 256;
	constexpr double GoneM = 170.0;       // a caller this far off is left behind
	constexpr double JumpM = 50.0;
}

double OsdsNature::DolbearChirpsPerMinute(double TemperatureC)
{
	const double F = TemperatureC * 1.8 + 32.0;
	return FMath::Max(0.0, 4.0 * F - 160.0);
}

double OsdsNature::CarMaskDb(double SpeedMps, double EngineShare)
{
	const double Speed = FMath::Abs(SpeedMps);
	// 45 dB down at 100 km/h, and gone from 160 km/h on: a lap at speed is silent (estimates).
	double Db = 45.0 * Speed / (100.0 / 3.6);
	if (Speed > 35.0) Db += 60.0 * OsdsNatureDetail::Step(35.0, 160.0 / 3.6, Speed);
	// An idling engine covers a little, one held at the limiter nearly all (estimates).
	if (EngineShare >= 0.0) Db += 3.0 + 21.0 * FMath::Clamp(EngineShare, 0.0, 1.0);
	return Db;
}

void OsdsNature::BandHz(EOsdsNatureVoice Voice, double& OutLow, double& OutHigh)
{
	OutLow = OsdsNatureDetail::Kind(Voice).LowHz;
	OutHigh = OsdsNatureDetail::Kind(Voice).HighHz;
}

int32 OsdsNature::MaxCallers(EOsdsNatureVoice Voice) { return OsdsNatureDetail::Kind(Voice).Max; }

OsdsNature::FBases OsdsNature::BasesFor(const FConditions& In)
{
	using OsdsNatureDetail::Step;
	// Hours after sunrise and before sunset, from the sun's own arc.
	const double CosHalfDay = -FMath::Tan(FMath::DegreesToRadians(FMath::Clamp(In.LatitudeDeg, -80.0, 80.0))) * FMath::Tan(FMath::DegreesToRadians(In.SunDeclinationDeg));
	const double HalfDayDeg = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(CosHalfDay, -1.0, 1.0)));
	const double AfterRiseH = (In.SunHourAngleDeg + HalfDayDeg) / 15.0, BeforeSetH = (HalfDayDeg - In.SunHourAngleDeg) / 15.0;
	return BasesAt(In, Step(-.8, -.2, AfterRiseH) * (1.0 - Step(1.0, 6.0, AfterRiseH)), .3 * (1.0 - Step(.5, 2.0, BeforeSetH)));
}

OsdsNature::FBases OsdsNature::BasesAt(const FConditions& In, double Dawn, double Dusk)
{
	using OsdsNatureDetail::Step;
	FBases Out;
	const double City = FMath::Clamp(In.City, 0.0, 1.0);
	const double Wind = 1.0 - .6 * Step(6.0, 14.0, In.WindMps);
	const double Dark = 1.0 - Step(-8.0, -2.0, In.SunElevationDeg);
	// Birds: none before civil twilight, a peak round sunrise, few by midday, a small rise before sunset.
	double Bird = Step(-6.0, -2.0, In.SunElevationDeg);
	if (In.bRaining) Bird *= .2;
	if (In.bSnowing) Bird *= .2;
	Bird *= .3 + .7 * Step(-10.0, 5.0, In.TemperatureC);
	Bird *= Wind;
	Bird *= 1.0 - .7 * City;
	Out.Bird = Bird * (.12 + .88 * FMath::Max(Dawn, Dusk));
	Out.DawnBird = Bird * Dawn;
	Out.Day = Step(-2.0, 4.0, In.SunElevationDeg) * Wind;
	Out.Night = Dark * Wind;
	Out.Insect = Dark * (In.bRaining || In.bSnowing ? .25 : 1.0) * (1.0 - .7 * City);
	Out.Frog = Dark * (1.0 - .7 * City); // frogs call in the rain too
	return Out;
}

OsdsNature::FLevels OsdsNature::LevelsFor(const FConditions& In)
{
	using OsdsNatureDetail::Step;
	FLevels Out;
	if (!In.bKnown) return Out;
	Out.TemperatureC = In.TemperatureC;
	const int32 M = FMath::Clamp(In.Month, 1, 12) - 1;
	const double Lat = In.LatitudeDeg, Lon = In.LongitudeDeg;
	const double Town = FMath::Clamp(In.Town, 0.0, 1.0), City = FMath::Clamp(In.City, 0.0, 1.0), Arid = FMath::Clamp(In.Arid, 0.0, 1.0);

	static const double BirdMonth[12] = { .15, .25, .6, .9, 1.0, 1.0, .8, .5, .35, .3, .2, .15 };
	const FBases Bases = BasesFor(In);
	const double Bird = Bases.Bird * BirdMonth[M];

	const bool bHawaii = Lon < -150.0 && Lat < 25.0;
	const bool bCardinal = Lon > -104.0 || (Lat < 34.5 && Lon > -114.5) || bHawaii; // the East, the Southwest; brought to Hawaii
	auto Set = [&Out](EOsdsNatureVoice Voice, double Level) { Out.Voice[static_cast<int32>(Voice)] = FMath::Clamp(Level, 0.0, 1.0); };
	Set(EOsdsNatureVoice::Cardinal, bCardinal ? Bird * FMath::Lerp(.7, 1.0, Town) * (1.0 - .5 * Arid) : 0.0);
	Set(EOsdsNatureVoice::Robin, bHawaii ? 0.0 : Bird * FMath::Lerp(.7, 1.0, Town) * (1.0 - .9 * Arid));
	Set(EOsdsNatureVoice::Blackbird, bHawaii ? 0.0 : Bird * FMath::Lerp(1.0, .15, Town) * (1.0 - .9 * Arid));
	// North of 50 degrees is Alaska: mourning doves are accidental in most of it (Nome Nugget, 2025) and uncommon in the
	// southeast (Condor 75, 1973), so none call there (estimate).
	Set(EOsdsNatureVoice::Dove, bHawaii || Lat > 50.0 ? 0.0 : Bird * FMath::Lerp(.8, .9, Town));

	// Insects: warm nights from summer to the first cold; nearly all year in the far south.
	static const double CricketMonth[12] = { 0.0, 0.0, 0.0, .1, .3, .5, .8, 1.0, 1.0, .6, .1, 0.0 };
	static const double KatydidMonth[12] = { 0.0, 0.0, 0.0, 0.0, 0.0, .2, .9, 1.0, .8, .3, 0.0, 0.0 };
	static const double PeeperMonth[12] = { 0.0, .2, .8, 1.0, .6, .1, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 };
	const double Ground = Bases.Insect;
	const double Season = FMath::Max(CricketMonth[M], Lat < 31.0 ? .5 : 0.0);
	Set(EOsdsNatureVoice::FieldCricket, Ground * Season * Step(9.0, 18.0, In.TemperatureC) * (1.0 - .5 * Arid));
	Set(EOsdsNatureVoice::TreeCricket, Lat > 31.0 ? Ground * CricketMonth[M] * Step(10.0, 18.0, In.TemperatureC) * (1.0 - .8 * Arid) : 0.0);
	Set(EOsdsNatureVoice::Katydid, Lon > -98.0 ? Ground * KatydidMonth[M] * Step(13.0, 21.0, In.TemperatureC) * (1.0 - Arid) : 0.0);
	Set(EOsdsNatureVoice::Peeper, In.bWaterNear && Lon > -97.0 && Lat > 29.0
		? Bases.Frog * PeeperMonth[M] * Step(3.0, 10.0, In.TemperatureC) : 0.0);

	Out.Place = FMath::Lerp(FMath::Lerp(1.0, .8, Town), .12, City);
	// Rustling starts near 1 m/s and grows with the wind.
	Out.Leaves = FMath::Min(.012 * FMath::Pow(FMath::Max(In.WindMps - .5, 0.0) / 6.0, 1.5), .03) * (1.0 - .75 * FMath::Clamp(In.LeafOff, 0.0, 1.0)) * (1.0 - .8 * Arid);
	return Out;
}

FOsdsNatureSynth::FOsdsNatureSynth(uint32 Seed)
	: State(Seed | 1u)
{
	for (FOsdsCabinFilter& F : Cabin) F.Set(FOsdsRoadNoiseSynth::Cabin43CutoffHz, SampleRate);
	for (int32 I = 0; I < 8; ++I) Random();
}

double FOsdsNatureSynth::Noise()
{
	State ^= State << 13;
	State ^= State >> 17;
	State ^= State << 5;
	return static_cast<double>(State) / 2147483648.0 - 1.0;
}

double FOsdsNatureSynth::Random() { return .5 * (Noise() + 1.0); }

int32 FOsdsNatureSynth::NumSinging() const
{
	int32 N = 0;
	for (const FSinger& S : Singers) N += S.bActive ? 1 : 0;
	return N;
}

void FOsdsNatureSynth::Render(float* Out, int32 Frames, const FInputs& In)
{
	for (int32 Done = 0; Done < Frames; Done += OsdsNatureDetail::ChunkFrames)
	{
		RenderChunk(Out + Done * 2, FMath::Min(OsdsNatureDetail::ChunkFrames, Frames - Done), In);
	}
}

void FOsdsNatureSynth::EarGains(const FSinger& S, const FInputs& In, double& OutL, double& OutR) const
{
	const FVector2d To = S.PosM - In.EarM;
	const double D = FMath::Max(To.Size(), 1.0);
	// Pressure falls with the distance; the air and the leaves take some more from high calls.
	const double G = 10.0 / FMath::Max(D, 6.0) * FMath::Pow(10.0, -S.AirDbPerM * D / 20.0);
	const double Side = .8 * (To.X * -FMath::Sin(In.ViewRad) + To.Y * FMath::Cos(In.ViewRad)) / D; // +1 to the right
	OutL = G * FMath::Sqrt(.5 * (1.0 - Side));
	OutR = G * FMath::Sqrt(.5 * (1.0 + Side));
}

void FOsdsNatureSynth::Settle(FSinger& S, const FInputs& In)
{
	const OsdsNatureDetail::FKind& K = OsdsNatureDetail::Kind(S.Voice);
	// A place beside the road: to one side of the car's way, and further ahead the faster it goes.
	const double Away = FMath::Lerp(K.NearM, K.FarM, Random());
	const double Beside = Random() < .5 ? -Away : Away;
	const double Along = -40.0 + 100.0 * Random() + FMath::Min(FMath::Abs(In.SpeedMps) * 3.0, 60.0);
	const FVector2d Ahead(FMath::Cos(In.HeadingRad), FMath::Sin(In.HeadingRad)), Right(-Ahead.Y, Ahead.X);
	S.PosM = In.EarM + Ahead * Along + Right * Beside;
	S.Tune = 1.0 + .03 * Noise();
	S.Print = Random();
	S.Style = Random() < .5 ? 0 : 1;
	S.Note = 0;
	S.Notes = 1;
	S.SongsLeft = 6 + static_cast<int32>(Random() * 14.0);
	S.At = S.Length = S.GapAfter = 0;
	S.Phase = S.Warble = 0.0;
	const double Middle = FMath::Sqrt(K.LowHz * K.HighHz);
	S.AirDbPerM = .03 * FMath::Pow(Middle / 4000.0, 1.5);
	// Nobody starts together, and where few call the first one takes its time.
	S.Wait = static_cast<int32>(SampleRate * (.1 + 2.5 * Random() / FMath::Clamp(In.Levels.Voice[static_cast<int32>(S.Voice)], .1, 1.0)));
	EarGains(S, In, S.GainL, S.GainR);
	S.bActive = true;
}

void FOsdsNatureSynth::Populate(const FInputs& In)
{
	int32 Have[OsdsNature::NumVoices] = {};
	int32 Free = INDEX_NONE;
	for (int32 I = 0; I < MaxSingers; ++I)
	{
		FSinger& S = Singers[I];
		if (!S.bActive) { Free = I; continue; }
		const int32 V = static_cast<int32>(S.Voice);
		const double Level = In.Levels.Voice[V];
		const int32 Want = Level > .01 ? FMath::CeilToInt32(Level * OsdsNature::MaxCallers(S.Voice)) : 0;
		const bool bGone = FVector2d::Distance(S.PosM, In.EarM) > OsdsNatureDetail::GoneM;
		// Only a caller between two notes leaves: no click.
		if (S.Wait > 0 && (bGone || Have[V] >= Want || S.SongsLeft <= 0))
		{
			S.bActive = false;
			Free = I;
			continue;
		}
		++Have[V];
	}
	// One newcomer a chunk, the kinds in turn.
	for (int32 K = 0; K < OsdsNature::NumVoices && Free != INDEX_NONE; ++K)
	{
		const int32 V = (FirstVoice + K) % OsdsNature::NumVoices;
		const EOsdsNatureVoice Voice = static_cast<EOsdsNatureVoice>(V);
		const double Level = In.Levels.Voice[V];
		if (Level <= .01 || Have[V] >= FMath::CeilToInt32(Level * OsdsNature::MaxCallers(Voice))) continue;
		Singers[Free].Voice = Voice;
		Settle(Singers[Free], In);
		FirstVoice = (V + 1) % OsdsNature::NumVoices;
		break;
	}
}

void FOsdsNatureSynth::SetNote(FSinger& S, double Seconds, double GapSeconds, double FromHz, double ToHz, double Level)
{
	S.At = 0;
	S.Length = FMath::Max(16, static_cast<int32>(Seconds * SampleRate));
	S.GapAfter = FMath::Max(1, static_cast<int32>(GapSeconds * SampleRate));
	S.Hz = FromHz * S.Tune;
	S.HzStep = FMath::Pow(ToHz / FromHz, 1.0 / S.Length);
	S.Amp = Level * OsdsNatureDetail::Kind(S.Voice).Peak;
	S.Edge = FMath::Clamp(S.Length * .3, 1.0, .03 * SampleRate);
	S.Second = 0.0;
	S.WarbleStep = S.WarbleFm = S.WarbleAm = S.Rough = 0.0;
}

void FOsdsNatureSynth::NextNote(FSinger& S, const FInputs& In)
{
	const int32 N = S.Note;
	const double Level = FMath::Max(In.Levels.Voice[static_cast<int32>(S.Voice)], .06);
	const double Pace = OsdsNatureDetail::Pace(In.Levels.TemperatureC);
	const double Loose = Random(); // how long this pause is
	switch (S.Voice)
	{
	case EOsdsNatureVoice::Cardinal:
	{
		if (N == 0) S.Notes = 8 + static_cast<int32>(Random() * 3.99);
		const bool bLast = N + 1 >= S.Notes;
		const double Pause = (4.0 + 5.0 * Loose) / Level;
		if (S.Style == 1 && N < 3) SetNote(S, .6, .12, 6000.0, 2000.0, 1.0);
		else SetNote(S, .1, bLast ? Pause : .08, 2000.0, 4000.0, .9);
		S.Second = .04;
		break;
	}
	case EOsdsNatureVoice::Robin:
	{
		if (N == 0) S.Notes = 6 + static_cast<int32>(Random() * 5.99);
		const bool bLast = N + 1 >= S.Notes;
		// A few syllables of its own, in any order.
		const double Which = FMath::Frac(S.Print + .618034 * FMath::FloorToDouble(Random() * 4.0));
		const double Hz = 2000.0 + 750.0 * Which;
		const double Gap = bLast ? (1.2 + 1.8 * Loose) / Level : (N % 3 == 2 ? .32 : .06);
		SetNote(S, .15 + .1 * Which, Gap, Hz, Hz * (FMath::Frac(Which * 7.0) < .5 ? 1.14 : .9), .7 + .3 * Random());
		S.WarbleStep = 22.0 / SampleRate;
		S.WarbleFm = .02;
		S.Second = .05;
		break;
	}
	case EOsdsNatureVoice::Blackbird:
	{
		S.Notes = 3;
		if (N == 0) SetNote(S, .1, .04, 2300.0, 2600.0, .5);
		else if (N == 1) SetNote(S, .13, .04, 3300.0, 2800.0, .7);
		else
		{
			SetNote(S, .85, (6.0 + 6.0 * Loose) / Level, 3250.0, 3050.0, 1.0);
			S.WarbleStep = 38.0 / SampleRate;
			S.WarbleFm = .13;
			S.WarbleAm = .7;
			S.Edge = .08 * SampleRate;
		}
		break;
	}
	case EOsdsNatureVoice::Dove:
	{
		S.Notes = 5;
		if (N == 0) SetNote(S, .45, .02, 385.0, 400.0, .6);
		else if (N == 1) SetNote(S, .22, .3, 650.0, 600.0, .7);
		else SetNote(S, .5, N == 4 ? (8.0 + 8.0 * Loose) / Level : .3, 395.0, 385.0, 1.0);
		S.Edge = .07 * SampleRate;
		S.Second = .05;
		break;
	}
	case EOsdsNatureVoice::FieldCricket:
	{
		S.Notes = 3 + static_cast<int32>(S.Print * 2.99);
		const double Pulse = .042 / Pace, Period = (.4 + .08 * (Loose - .5)) / Pace;
		const double Rest = FMath::Max(Period - S.Notes * Pulse, .05) + .45 * Pulse;
		SetNote(S, .55 * Pulse, N + 1 >= S.Notes ? Rest : .45 * Pulse, 4700.0, 4650.0, .75 + .25 * FMath::Min(N, 2) / 2.0);
		break;
	}
	case EOsdsNatureVoice::TreeCricket:
	{
		S.Notes = S.Style == 0 ? 8 : 5;
		const double Pulse = 1.0 / (52.0 * Pace);
		const double Chirp = S.Notes * Pulse + (S.Notes == 8 ? 1.2 : .6) * Pulse;
		const double Period = 60.0 / FMath::Max(OsdsNature::DolbearChirpsPerMinute(In.Levels.TemperatureC), 20.0) * (.97 + .06 * Loose);
		const bool bGroupEnds = N == 1 || (S.Notes == 8 && N == 4);
		const double Rest = FMath::Max(Period - Chirp, .05) + .4 * Pulse;
		SetNote(S, .6 * Pulse, N + 1 >= S.Notes ? Rest : (bGroupEnds ? 1.0 : .4) * Pulse, 2700.0, 2700.0, 1.0);
		break;
	}
	case EOsdsNatureVoice::Katydid:
	{
		S.Notes = S.Style == 0 ? 3 : 2;
		SetNote(S, .1 / Pace, N + 1 >= S.Notes ? (.5 + .3 * Loose) / Pace : .06 / Pace, 4100.0, 3900.0, N == 1 ? .75 : 1.0);
		S.WarbleStep = 160.0 / SampleRate; // the file's teeth
		S.WarbleAm = .8;
		S.Rough = .05;
		break;
	}
	case EOsdsNatureVoice::Peeper:
	default:
	{
		S.Notes = 1;
		const double Warm = FMath::Clamp(In.Levels.TemperatureC / 15.0, .4, 1.6);
		SetNote(S, .14 / FMath::Sqrt(Warm), (.75 + .3 * Loose) / Warm, 2800.0, 3000.0, 1.0);
		break;
	}
	}
	if (++S.Note >= S.Notes)
	{
		S.Note = 0;
		--S.SongsLeft;
		// Insects and frogs stay where they are for many calls.
		if (S.Voice >= EOsdsNatureVoice::FieldCricket && S.SongsLeft <= 0) S.SongsLeft = Random() < .02 ? 0 : 1;
	}
}

void FOsdsNatureSynth::RenderChunk(float* Out, int32 Frames, const FInputs& In)
{
	if (Frames < 1) return;
	if (bHasEar)
	{
		const FVector2d Moved = In.EarM - LastEarM;
		if (Moved.SizeSquared() > OsdsNatureDetail::JumpM * OsdsNatureDetail::JumpM)
		{
			for (FSinger& S : Singers) S.PosM += Moved;
			Player.Shift(Moved);
		}
	}
	LastEarM = In.EarM;
	bHasEar = true;
	Populate(In);

	FMemory::Memzero(Out, sizeof(float) * Frames * 2);
	for (FSinger& S : Singers)
	{
		if (!S.bActive) continue;
		double ToL = 0.0, ToR = 0.0;
		EarGains(S, In, ToL, ToR);
		const double StepL = (ToL - S.GainL) / Frames, StepR = (ToR - S.GainR) / Frames;
		for (int32 I = 0; I < Frames; ++I)
		{
			S.GainL += StepL;
			S.GainR += StepR;
			if (S.Wait > 0)
			{
				--S.Wait;
				continue;
			}
			if (S.At >= S.Length) NextNote(S, In);
			const double FromEnd = FMath::Min(S.At + .5, S.Length - S.At - .5) / S.Edge;
			const double E = FMath::Min(FromEnd, 1.0);
			double Level = S.Amp * E * E * (3.0 - 2.0 * E);
			double Hz = S.Hz;
			if (S.WarbleStep > 0.0)
			{
				S.Warble = FMath::Frac(S.Warble + S.WarbleStep);
				const double W = FMath::Sin(UE_DOUBLE_TWO_PI * S.Warble);
				Hz *= 1.0 + S.WarbleFm * W;
				Level *= 1.0 - S.WarbleAm * .5 * (1.0 - W);
			}
			S.Phase = FMath::Frac(S.Phase + Hz / SampleRate + (S.Rough > 0.0 ? S.Rough * Noise() : 0.0));
			const double P = UE_DOUBLE_TWO_PI * S.Phase;
			const double X = Level * (FMath::Sin(P) + (S.Second > 0.0 ? S.Second * FMath::Sin(2.0 * P) : 0.0));
			S.Hz *= S.HzStep;
			Out[I * 2] += static_cast<float>(X * S.GainL);
			Out[I * 2 + 1] += static_cast<float>(X * S.GainR);
			if (++S.At >= S.Length) S.Wait = S.GapAfter;
		}
	}

	// The leaves, the car's own sound over it all, and the cabin.
	const double MaskDb = OsdsNature::CarMaskDb(In.SpeedMps, In.EngineShare);
	const double GainTo = In.Levels.Place * FMath::Pow(10.0, -MaskDb / 20.0);
	// The recordings, with their own share of that.
	float Recorded[OsdsNatureDetail::ChunkFrames * 2];
	FMemory::Memzero(Recorded, sizeof(float) * Frames * 2);
	FOsdsNaturePlayer::FEar Ear;
	Ear.EarM = In.EarM;
	Ear.HeadingRad = In.HeadingRad;
	Ear.ViewRad = In.ViewRad;
	Ear.SpeedMps = In.SpeedMps;
	Ear.MaskDb = MaskDb;
	Ear.Place = In.Levels.Place;
	Player.Render(Recorded, Frames, In.Recordings, Ear);
	const double Slow = 1.0 - FMath::Exp(-1.0 / (SampleRate * .15));
	const double HpA = OsdsNatureDetail::Pole(700.0), LpA = OsdsNatureDetail::Pole(4000.0), GustA = OsdsNatureDetail::Pole(.25);
	constexpr double LeafMakeup = 3.86; // brings the shaped noise to an RMS of one
	for (int32 I = 0; I < Frames; ++I)
	{
		Gain += (GainTo - Gain) * Slow;
		CabinMix += ((In.bCabin ? 1.0 : 0.0) - CabinMix) * Slow;
		LeafLevel += (In.Levels.Leaves - LeafLevel) * Slow;
		Gust += GustA * (Noise() - Gust);
		const double Swell = FMath::Clamp(1.0 + 120.0 * Gust, .3, 2.0);
		for (int32 C = 0; C < 2; ++C)
		{
			const double N = Noise();
			LeafHp[C] += HpA * (N - LeafHp[C]);
			LeafLp1[C] += LpA * (N - LeafHp[C] - LeafLp1[C]);
			LeafLp2[C] += LpA * (LeafLp1[C] - LeafLp2[C]);
			const double Dry = (Out[I * 2 + C] + LeafLp2[C] * LeafMakeup * LeafLevel * Swell) * Gain + Recorded[I * 2 + C];
			const double Inside = Cabin[C].Process(static_cast<float>(Dry)) * CabinGain;
			const double X = FMath::Lerp(Dry, Inside, CabinMix);
			// Straight up to 0.5; a pile of near calls is bent softly under 0.8.
			const double A = FMath::Abs(X);
			Out[I * 2 + C] = static_cast<float>(A <= .5 ? X : FMath::Sign(X) * (.5 + .3 * FMath::Tanh((A - .5) / .3)));
		}
	}
}
