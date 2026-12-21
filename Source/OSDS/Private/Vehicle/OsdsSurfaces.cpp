// Copyright OSDS contributors. All Rights Reserved.

#include "Vehicle/OsdsSurfaces.h"

#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OsdsTileData.h"

namespace
{
	const TCHAR* const TypeNames[] = {
		TEXT("Unknown"), TEXT("DenseAsphalt"), TEXT("AgedAsphalt"), TEXT("OpenGraded"), TEXT("StoneMastic"), TEXT("ChipSeal"),
		TEXT("HighFriction"), TEXT("ConcreteTined"), TEXT("ConcreteGround"), TEXT("Sett"), TEXT("Paint"), TEXT("CrackSeal"),
		TEXT("SteelPlate"), TEXT("TrackAsphalt"), TEXT("TrackConcrete"), TEXT("Kerb"), TEXT("PaintedRunoff"), TEXT("ArtificialGrass"),
		TEXT("Gravel"), TEXT("GravelTrap"), TEXT("Grass"), TEXT("Dirt") };
	static_assert(UE_ARRAY_COUNT(TypeNames) == static_cast<int32>(EOsdsSurfaceType::Count), "a name for every surface type");

	EOsdsSurfaceKind FamilyFromName(const FString& Name)
	{
		if (Name == TEXT("concrete")) return EOsdsSurfaceKind::Concrete;
		if (Name == TEXT("gravel")) return EOsdsSurfaceKind::Gravel;
		if (Name == TEXT("grass")) return EOsdsSurfaceKind::Grass;
		if (Name == TEXT("dirt")) return EOsdsSurfaceKind::Dirt;
		return EOsdsSurfaceKind::Asphalt;
	}

	struct FTable
	{
		TArray<FOsdsSurfaceRow> Rows;
		FOsdsSurfaceModel Model;
		bool bLoaded = false;
	};

	const FTable& Table()
	{
		static const FTable Loaded = []()
		{
			FTable T;
			FString Json, Error;
			if (FFileHelper::LoadFileToString(Json, *OsdsSurfaces::DataPath()) && OsdsSurfaces::Parse(Json, T.Rows, T.Model, Error))
			{
				T.bLoaded = true;
			}
			else
			{
				// Neutral rows: every surface grips and rolls as dense asphalt (the game as it was).
				T.Rows.Init(FOsdsSurfaceRow(), static_cast<int32>(EOsdsSurfaceType::Count));
				UE_LOG(LogTemp, Warning, TEXT("OSDS surfaces: %s not read (%s); every surface reads as dense asphalt"), *OsdsSurfaces::DataPath(), *Error);
			}
			return T;
		}();
		return Loaded;
	}

	double Num(const TSharedPtr<FJsonObject>& O, const TCHAR* Field, double Default)
	{
		double V = Default;
		return O->TryGetNumberField(Field, V) && FMath::IsFinite(V) ? V : Default;
	}
}

FString OsdsSurfaces::DataPath()
{
	return FPaths::Combine(OsdsTileData::RepositoryRoot(), TEXT("data"), TEXT("physics"), TEXT("surfaces.json"));
}

const TCHAR* OsdsSurfaces::Name(EOsdsSurfaceType Type)
{
	const int32 I = static_cast<int32>(Type);
	return I >= 0 && I < UE_ARRAY_COUNT(TypeNames) ? TypeNames[I] : TEXT("Unknown");
}

EOsdsSurfaceType OsdsSurfaces::FromName(const FString& Name)
{
	for (int32 I = 0; I < UE_ARRAY_COUNT(TypeNames); ++I)
	{
		if (Name.Equals(TypeNames[I], ESearchCase::IgnoreCase)) return static_cast<EOsdsSurfaceType>(I);
	}
	return EOsdsSurfaceType::Unknown;
}

bool OsdsSurfaces::Parse(const FString& Json, TArray<FOsdsSurfaceRow>& OutRows, FOsdsSurfaceModel& OutModel, FString& OutError)
{
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
	const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid() || !Root->TryGetArrayField(TEXT("surfaces"), List))
	{
		OutError = TEXT("expected {\"surfaces\": [...]}");
		return false;
	}
	OutRows.Init(FOsdsSurfaceRow(), static_cast<int32>(EOsdsSurfaceType::Count));
	TBitArray<> Seen(false, OutRows.Num());
	for (const TSharedPtr<FJsonValue>& V : *List)
	{
		const TSharedPtr<FJsonObject> O = V.IsValid() ? V->AsObject() : nullptr;
		FString Id;
		if (!O.IsValid() || !O->TryGetStringField(TEXT("id"), Id))
		{
			OutError = TEXT("a row without an id");
			return false;
		}
		const EOsdsSurfaceType Type = FromName(Id);
		if (Type == EOsdsSurfaceType::Unknown)
		{
			OutError = FString::Printf(TEXT("unknown surface id %s"), *Id);
			return false;
		}
		FOsdsSurfaceRow& R = OutRows[static_cast<int32>(Type)];
		FString Family;
		O->TryGetStringField(TEXT("family"), Family);
		R.Family = FamilyFromName(Family);
		O->TryGetBoolField(TEXT("relative"), R.bRelative);
		R.Dry = Num(O, TEXT("dry"), 1.0);
		R.Slide = Num(O, TEXT("slide"), 1.0);
		R.MpdMm = Num(O, TEXT("mpd_mm"), 0.0); // null: no speed curve
		R.Wet60 = Num(O, TEXT("wet60"), 0.7);
		R.Crr = Num(O, TEXT("crr"), 1.0);
		R.DragG = Num(O, TEXT("drag_g"), 0.0);
		R.Temp = Num(O, TEXT("temp"), 1.0);
		R.Albedo = Num(O, TEXT("albedo"), 0.1);
		R.Rumble = Num(O, TEXT("rumble"), 0.1);
		R.Hiss = Num(O, TEXT("hiss"), 1.0);
		R.Film = Num(O, TEXT("film"), 1.0);
		if (R.Dry <= 0.0 || R.Dry > 2.0 || R.Wet60 <= 0.0 || R.Wet60 > 1.0 || R.Slide <= 0.0 || R.Crr <= 0.0 || R.MpdMm < 0.0)
		{
			OutError = FString::Printf(TEXT("%s: a value out of range"), *Id);
			return false;
		}
		Seen[static_cast<int32>(Type)] = true;
	}
	for (int32 I = 1; I < OutRows.Num(); ++I)
	{
		if (!Seen[I])
		{
			OutError = FString::Printf(TEXT("no row for %s"), TypeNames[I]);
			return false;
		}
	}
	const TSharedPtr<FJsonObject>* ModelObject = nullptr;
	if (Root->TryGetObjectField(TEXT("model"), ModelObject))
	{
		const TSharedPtr<FJsonObject>& M = *ModelObject;
		FOsdsSurfaceModel& D = OutModel;
		D.PeakSpeedScale = Num(M, TEXT("peak_speed_scale"), D.PeakSpeedScale);
		const TSharedPtr<FJsonObject>* Sub = nullptr;
		if (M->TryGetObjectField(TEXT("track_age"), Sub))
		{
			D.TrackFresh = Num(*Sub, TEXT("fresh"), D.TrackFresh);
			D.TrackPerYear = Num(*Sub, TEXT("per_year"), D.TrackPerYear);
			D.TrackFloor = Num(*Sub, TEXT("floor"), D.TrackFloor);
		}
		if (M->TryGetObjectField(TEXT("hot_bleed"), Sub))
		{
			D.HotFromC = Num(*Sub, TEXT("from_c"), D.HotFromC);
			D.HotPerC = Num(*Sub, TEXT("per_c"), D.HotPerC);
		}
		if (M->TryGetObjectField(TEXT("rubber"), Sub))
		{
			D.RubberDryGain = Num(*Sub, TEXT("dry_gain"), D.RubberDryGain);
			D.RubberWetLoss = Num(*Sub, TEXT("wet_loss"), D.RubberWetLoss);
			D.MarblesLoss = Num(*Sub, TEXT("marbles_loss"), D.MarblesLoss);
			D.RubberGreen = Num(*Sub, TEXT("green"), D.RubberGreen);
			D.CarLapsToFull = Num(*Sub, TEXT("car_laps_to_full"), D.CarLapsToFull);
			D.ConcreteBuild = Num(*Sub, TEXT("concrete_build"), D.ConcreteBuild);
			D.ConcreteWipe = Num(*Sub, TEXT("concrete_wipe"), D.ConcreteWipe);
		}
		if (M->TryGetObjectField(TEXT("sun"), Sub))
		{
			D.SunGainC = Num(*Sub, TEXT("gain_c"), D.SunGainC);
			D.SunWetKeep = Num(*Sub, TEXT("wet_keep"), D.SunWetKeep);
		}
		if (M->TryGetObjectField(TEXT("film"), Sub))
		{
			D.FilmRainInPerH = Num(*Sub, TEXT("rain_in_per_h"), D.FilmRainInPerH);
			D.FilmDrainFt = Num(*Sub, TEXT("drain_ft"), D.FilmDrainFt);
			D.FilmCrossSlope = Num(*Sub, TEXT("cross_slope"), D.FilmCrossSlope);
			D.FilmDeepMm = Num(*Sub, TEXT("deep_mm"), D.FilmDeepMm);
		}
	}
	return true;
}

const FOsdsSurfaceRow& OsdsSurfaces::Row(EOsdsSurfaceType Type)
{
	const FTable& T = Table();
	const int32 I = static_cast<int32>(Type == EOsdsSurfaceType::Unknown ? EOsdsSurfaceType::DenseAsphalt : Type);
	return T.Rows.IsValidIndex(I) ? T.Rows[I] : T.Rows[0];
}

const FOsdsSurfaceModel& OsdsSurfaces::Model()
{
	return Table().Model;
}

bool OsdsSurfaces::IsLoaded()
{
	return Table().bLoaded;
}

EOsdsSurfaceKind OsdsSurfaces::FamilyOf(EOsdsSurfaceType Type)
{
	return Type == EOsdsSurfaceType::Unknown ? EOsdsSurfaceKind::Unknown : Row(Type).Family;
}

double OsdsSurfaces::WetRatio(const FOsdsSurfaceRow& R, double SpeedKmh, bool bPeak)
{
	// A wet surface never grips as it does dry, even at a walk: water lubricates the stone's microtexture. The cap,
	// half the loss at 60 km/h, is an estimate.
	const double Cap = 1.0 - 0.5 * (1.0 - R.Wet60);
	if (R.MpdMm <= 0.0) return R.Wet60;
	const double Sp = SpeedConstantKmh(R.MpdMm) * (bPeak ? Model().PeakSpeedScale : 1.0);
	return FMath::Clamp(R.Wet60 * FMath::Exp((60.0 - FMath::Abs(SpeedKmh)) / Sp), 0.05, Cap);
}

double OsdsSurfaces::TrackAgeScale(double Years)
{
	const FOsdsSurfaceModel& M = Model();
	if (Years < 0.0) return M.TrackFresh;
	return FMath::Max(M.TrackFresh + M.TrackPerYear * Years, M.TrackFloor);
}

double OsdsSurfaces::RubberScale(double Rubber, double Marbles, double WetShare)
{
	const FOsdsSurfaceModel& M = Model();
	const double R = FMath::Clamp(Rubber, 0.0, 1.0), W = FMath::Clamp(WetShare, 0.0, 1.0);
	return (1.0 + M.RubberDryGain * R * (1.0 - W) - M.RubberWetLoss * R * W) * (1.0 - M.MarblesLoss * FMath::Clamp(Marbles, 0.0, 1.0));
}

FOsdsSurfaceGrip OsdsSurfaces::Evaluate(const FOsdsSurfaceInput& In)
{
	FOsdsSurfaceGrip Out;
	const FOsdsSurfaceRow& R = Row(In.Type);
	const FOsdsSurfaceModel& M = Model();
	const double Kmh = FMath::Abs(In.SpeedMps) * 3.6;
	const double W = FMath::Clamp(In.WetShare, 0.0, 1.0);
	double Peak = R.Dry * (1.0 - W * (1.0 - WetRatio(R, Kmh, true)));
	double Slide = R.Dry * R.Slide * (1.0 - W * (1.0 - WetRatio(R, Kmh, false)));
	// A thin strip under part of the tread: paint and sealant multiply the road under them, a plate is its own surface.
	if (In.Strip != EOsdsSurfaceType::Unknown && In.StripShare > 0.0)
	{
		const FOsdsSurfaceRow& S = Row(In.Strip);
		const double Share = FMath::Clamp(In.StripShare, 0.0, 1.0);
		double StripPeak, StripSlide;
		if (S.bRelative)
		{
			const double Wet = 1.0 - W * (1.0 - S.Wet60);
			StripPeak = Peak * S.Dry * Wet;
			StripSlide = Slide * S.Dry * S.Slide * Wet;
		}
		else
		{
			StripPeak = S.Dry * (1.0 - W * (1.0 - WetRatio(S, Kmh, true)));
			StripSlide = S.Dry * S.Slide * (1.0 - W * (1.0 - WetRatio(S, Kmh, false)));
		}
		Peak = FMath::Lerp(Peak, StripPeak, Share);
		Slide = FMath::Lerp(Slide, StripSlide, Share);
	}
	// Hot binder bleeds oil (asphalt; concrete half, gravel and grass not at all).
	const double Hot = 1.0 - M.HotPerC * R.Temp * FMath::Max(In.RoadC - M.HotFromC, 0.0);
	double Scale = FMath::Clamp(Hot, 0.7, 1.0);
	// A race track's age: its row is the fresh surface.
	if (In.TrackAgeYears >= 0.0 && (In.Type == EOsdsSurfaceType::TrackAsphalt || In.Type == EOsdsSurfaceType::TrackConcrete))
	{
		Scale *= TrackAgeScale(In.TrackAgeYears) / FMath::Max(M.TrackFresh, 0.1);
	}
	Scale *= RubberScale(In.Rubber, In.Marbles, W);
	Peak *= Scale;
	Slide *= Scale;
	Out.Peak = FMath::Max(Peak, 0.02);
	Out.SlideRatio = FMath::Clamp(Slide / Out.Peak, 0.3, 1.5);
	Out.Crr = R.Crr;
	Out.DragG = R.DragG;
	return Out;
}

double OsdsSurfaces::SunShare(double SunElevationDeg, double CloudCover)
{
	return FMath::Max(FMath::Sin(FMath::DegreesToRadians(SunElevationDeg)), 0.0)
		* (1.0 - 0.75 * FMath::Pow(FMath::Clamp(CloudCover, 0.0, 1.0), 3.4)); // Kasten and Czeplak 1980
}

double OsdsSurfaces::RoadTemperatureFromSun(double AirC, double Share, double Albedo, double Wetness)
{
	const FOsdsSurfaceModel& M = Model();
	const double Wet = 1.0 - (1.0 - M.SunWetKeep) * FMath::Clamp(Wetness, 0.0, 1.0);
	return AirC + FMath::Clamp(Share, 0.0, 1.0) * (1.0 - FMath::Clamp(Albedo, 0.0, 1.0)) * M.SunGainC * Wet;
}

double OsdsSurfaces::RoadTemperatureC(double AirC, double SunElevationDeg, double CloudCover, double Albedo, double Wetness)
{
	return RoadTemperatureFromSun(AirC, SunShare(SunElevationDeg, CloudCover), Albedo, Wetness);
}

double OsdsSurfaces::WaterFilmMm(double MpdMm, double DrainFt, double RainInPerH, double CrossSlope)
{
	if (RainInPerH <= 0.0 || DrainFt <= 0.0) return 0.0;
	const double Txd = FMath::Max(MpdMm, 0.05) / 25.4;
	const double Wft = 0.01485 * FMath::Pow(Txd, 0.11) * FMath::Pow(DrainFt, 0.43) * FMath::Pow(RainInPerH, 0.59)
		* FMath::Pow(FMath::Clamp(CrossSlope, 0.003, 0.7), -0.42) - Txd;
	return FMath::Max(Wft, 0.0) * 25.4;
}

double OsdsSurfaces::AquaplaneWetness(EOsdsSurfaceType Type, double Wetness, double CrossSlope)
{
	// OsdsWaterForces::AquaplaneGrip sees no film below wetness 0.5 and the deepest at 1.
	if (Wetness <= 0.5) return Wetness;
	const FOsdsSurfaceRow& R = Row(Type);
	const FOsdsSurfaceModel& M = Model();
	const double Film = WaterFilmMm(R.MpdMm > 0.0 ? R.MpdMm : 0.7, M.FilmDrainFt, M.FilmRainInPerH, CrossSlope) * R.Film;
	return 0.5 + (Wetness - 0.5) * FMath::Clamp(Film / FMath::Max(M.FilmDeepMm, 0.1), 0.0, 1.0);
}

EOsdsSurfaceType OsdsSurfaces::FromOsm(const FString& SurfaceIn, const FString& SmoothnessIn, const FString& Highway, bool bUnpaved)
{
	const FString Surface = SurfaceIn.ToLower().TrimStartAndEnd();
	const FString Smooth = SmoothnessIn.ToLower().TrimStartAndEnd();
	// smoothness=* (excellent ... impassable): intermediate and worse read as an aged, polished surface (estimate).
	const bool bWorn = Smooth == TEXT("intermediate") || Smooth == TEXT("bad") || Smooth == TEXT("very_bad") || Smooth == TEXT("horrible")
		|| Smooth == TEXT("very_horrible");
	auto Is = [&Surface](std::initializer_list<const TCHAR*> Names)
	{
		for (const TCHAR* N : Names) if (Surface == N) return true;
		return false;
	};
	// OSM wiki Key:surface (63 documented values; the mapping is an estimate).
	if (Is({ TEXT("asphalt"), TEXT("paved") })) return bWorn ? EOsdsSurfaceType::AgedAsphalt : EOsdsSurfaceType::DenseAsphalt;
	if (Is({ TEXT("concrete"), TEXT("concrete:plates"), TEXT("concrete:lanes") })) return EOsdsSurfaceType::ConcreteTined;
	if (Is({ TEXT("chipseal") })) return EOsdsSurfaceType::ChipSeal;
	if (Is({ TEXT("paving_stones"), TEXT("paving_stones:lanes"), TEXT("sett"), TEXT("cobblestone"), TEXT("unhewn_cobblestone"), TEXT("bricks"), TEXT("brick"), TEXT("wood") }))
		return EOsdsSurfaceType::Sett;
	if (Is({ TEXT("compacted"), TEXT("fine_gravel"), TEXT("gravel"), TEXT("unpaved"), TEXT("pebblestone"), TEXT("rock") })) return EOsdsSurfaceType::Gravel;
	if (Is({ TEXT("dirt"), TEXT("earth"), TEXT("ground"), TEXT("mud"), TEXT("sand") })) return EOsdsSurfaceType::Dirt;
	if (Is({ TEXT("grass"), TEXT("grass_paver") })) return EOsdsSurfaceType::Grass;
	if (Is({ TEXT("metal"), TEXT("metal_grid") })) return EOsdsSurfaceType::SteelPlate;
	if (Is({ TEXT("artificial_turf") })) return EOsdsSurfaceType::ArtificialGrass;
	// Not mapped: the ribbon's own paved/unpaved, an old surface where the map says it is worn.
	if (bUnpaved || Highway == TEXT("track")) return EOsdsSurfaceType::Gravel;
	return bWorn ? EOsdsSurfaceType::AgedAsphalt : EOsdsSurfaceType::DenseAsphalt;
}
