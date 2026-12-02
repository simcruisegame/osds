// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsRoadsideClutter.h"

#include "Dom/JsonObject.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsCellContext.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTileDetail.h"

namespace
{
	TAutoConsoleVariable<float> CVarClutter(TEXT("osds.World.Clutter"), 1.0f,
		TEXT("Roadside and yard clutter (CARLA models by rule, data/carla/clutter.json), tiles built after the change. 0: none; 0.5 halves every density; 2 doubles."));

	uint32 Hash(uint32 A, uint32 B) { return HashCombine(A * 2654435761u, B + 0x9E3779B9u); }
	double Unit(uint32 H) { return static_cast<double>((H >> 8) & 0xFFFFFF) / 16777216.0; }

	/** Total instances a tile's prop list may hold (the verges stop at 9000 on their own). */
	constexpr int32 MaxPropInstances = 14000;

	OsdsRoadsideClutter::ESetting ParseSetting(const FString& S, bool& bOk)
	{
		bOk = true;
		if (S == TEXT("city")) return OsdsRoadsideClutter::ESetting::City;
		if (S == TEXT("suburb")) return OsdsRoadsideClutter::ESetting::Suburb;
		if (S == TEXT("rural")) return OsdsRoadsideClutter::ESetting::Rural;
		if (S == TEXT("any")) return OsdsRoadsideClutter::ESetting::Any;
		bOk = false;
		return OsdsRoadsideClutter::ESetting::Any;
	}
}

bool OsdsRoadsideClutter::ParseRules(const FString& Json, TArray<FRule>& Out, FString& Error)
{
	Out.Reset();
	TSharedPtr<FJsonObject> Root;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Root) || !Root.IsValid()) { Error = TEXT("not JSON"); return false; }
	const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
	if (!Root->TryGetArrayField(TEXT("rules"), Rows)) { Error = TEXT("no rules array"); return false; }
	for (const TSharedPtr<FJsonValue>& V : *Rows)
	{
		const TSharedPtr<FJsonObject>* O = nullptr;
		if (!V.IsValid() || !V->TryGetObject(O)) { Error = TEXT("a rule is not an object"); return false; }
		FRule R;
		FString Setting;
		(*O)->TryGetStringField(TEXT("id"), R.Id);
		(*O)->TryGetStringField(TEXT("setting"), Setting);
		(*O)->TryGetStringField(TEXT("kind"), R.Kind);
		(*O)->TryGetStringField(TEXT("source"), R.Source);
		(*O)->TryGetStringField(TEXT("facing"), R.Facing);
		(*O)->TryGetStringArrayField(TEXT("key_prefixes"), R.KeyPrefixes);
		(*O)->TryGetStringArrayField(TEXT("land_uses"), R.LandUses);
		(*O)->TryGetNumberField(TEXT("per_100m"), R.Per100M);
		(*O)->TryGetBoolField(TEXT("run"), R.bRun);
		(*O)->TryGetNumberField(TEXT("run_share"), R.RunShare);
		(*O)->TryGetNumberField(TEXT("spacing_m"), R.SpacingM);
		const TArray<TSharedPtr<FJsonValue>>* Offset = nullptr;
		if ((*O)->TryGetArrayField(TEXT("offset_m"), Offset) && Offset->Num() == 2)
		{
			R.OffsetMin = (*Offset)[0]->AsNumber();
			R.OffsetMax = (*Offset)[1]->AsNumber();
		}
		bool bOk = false;
		R.Setting = ParseSetting(Setting, bOk);
		if (R.Id.IsEmpty() || !bOk || R.Kind.IsEmpty()) { Error = FString::Printf(TEXT("rule '%s': id, setting and kind are required"), *R.Id); return false; }
		if (R.Source.IsEmpty()) { Error = FString::Printf(TEXT("rule '%s' names no source (a source, or \"(estimate)\")"), *R.Id); return false; }
		if (R.OffsetMax < R.OffsetMin || R.OffsetMin < 0.0) { Error = FString::Printf(TEXT("rule '%s': bad offset_m"), *R.Id); return false; }
		if (!R.bRun && R.Per100M <= 0.0) { Error = FString::Printf(TEXT("rule '%s': per_100m must be above 0"), *R.Id); return false; }
		if (R.bRun && (R.RunShare <= 0.0 || R.RunShare > 1.0)) { Error = FString::Printf(TEXT("rule '%s': run_share must be in (0, 1]"), *R.Id); return false; }
		Out.Add(MoveTemp(R));
	}
	return true;
}

const TArray<OsdsRoadsideClutter::FRule>& OsdsRoadsideClutter::Rules()
{
	static const TArray<FRule> Loaded = []
	{
		TArray<FRule> Out;
		FString Text, Error;
		if (!FFileHelper::LoadFileToString(Text, *FPaths::Combine(FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()), TEXT("data"), TEXT("carla"), TEXT("clutter.json")))) return Out;
		if (!ParseRules(Text, Out, Error))
		{
			UE_LOG(LogTemp, Warning, TEXT("Roadside clutter: data/carla/clutter.json: %s"), *Error);
			Out.Reset();
		}
		return Out;
	}();
	return Loaded;
}

OsdsRoadsideClutter::ESetting OsdsRoadsideClutter::SettingOf(const FOsdsCellSide& Side)
{
	if (static_cast<EOsdsRoadEdge>(Side.Edge) == EOsdsRoadEdge::Rural) return ESetting::Rural;
	if (Side.LandUse == FName(TEXT("commercial")) || Side.LandUse == FName(TEXT("built"))) return ESetting::City;
	return ESetting::Suburb;
}

int32 OsdsRoadsideClutter::CountFor(double Expected, double UnitRandom)
{
	if (Expected <= 0.0) return 0;
	const double Whole = FMath::FloorToDouble(Expected);
	return static_cast<int32>(Whole) + (UnitRandom < Expected - Whole ? 1 : 0);
}

void OsdsRoadsideClutter::Build(const OsdsTileDetail::FContext& X, FStats* OutStats)
{
	const float Scale = CVarClutter.GetValueOnAnyThread();
	if (Scale <= 0.0f || !X.Cells) return;
	const TArray<FRule>& AllRules = Rules();
	if (AllRules.IsEmpty() || OsdsCarlaCatalog::Entries().IsEmpty()) return;
	const FString Band = OsdsCarlaCatalog::BandAt(X.LatDeg, X.LonDeg);
	const TArray<FOsdsCarlaEntry>& Catalogue = OsdsCarlaCatalog::Entries();
	const FOsdsRoadNetwork& Roads = X.B.Roads;
	FStats Stats;

	// The models of each rule's kind that belong in this climate band.
	TArray<TArray<int32>> Pools;
	for (const FRule& R : AllRules)
	{
		TArray<int32> Pool;
		for (const int32 I : OsdsCarlaCatalog::Find(R.Kind, Band))
		{
			bool bKeep = R.KeyPrefixes.IsEmpty();
			for (const FString& P : R.KeyPrefixes) bKeep |= Catalogue[I].Key.StartsWith(P);
			if (bKeep) Pool.Add(I);
		}
		// Each distinct model is one instanced component on the tile (a game-thread cost when the tile
		// appears): a tile uses at most MaxModelsPerRule of a rule's pool, chosen by the tile's seed, so
		// the variety comes from tile to tile and not from dozens of components on one.
		constexpr int32 MaxModelsPerRule = 3;
		if (Pool.Num() > MaxModelsPerRule)
		{
			TArray<int32> Few;
			for (int32 K = 0; Few.Num() < MaxModelsPerRule && K < 32; ++K)
			{
				Few.AddUnique(Pool[Hash(Hash(X.Cells->TileSeed, static_cast<uint32>(Pools.Num()) + 211u), static_cast<uint32>(K)) % Pool.Num()]);
			}
			Pool = MoveTemp(Few);
		}
		Pools.Add(MoveTemp(Pool));
	}
	auto PoolOf = [&](const FString& Kind) -> const TArray<int32>*
	{
		for (int32 i = 0; i < AllRules.Num(); ++i) if (AllRules[i].Kind == Kind && !Pools[i].IsEmpty()) return &Pools[i];
		return nullptr;
	};

	auto Place = [&](int32 Entry, const FVector2d& P, double GroundZ, double YawDeg, uint32 H)
	{
		const FOsdsCarlaEntry& E = Catalogue[Entry];
		FOsdsPropInstance I;
		I.Entry = Entry;
		I.YawDeg = static_cast<float>(YawDeg);
		I.Scale = static_cast<float>(FMath::Lerp(E.MinScale, E.MaxScale, Unit(Hash(H, 91))));
		// The model's lowest point rests on the ground (a pivot at the centre or the top still works); 2 cm into it.
		I.LocationCm = FVector(P.X * 100.0, P.Y * 100.0, (GroundZ - E.MinZM * I.Scale - 0.02) * 100.0);
		X.B.PropInstances.Add(I);
		++Stats.Placed;
	};

	// Poles OSM maps stand where they are mapped; the rules fill in only on a tile that maps none.
	const TArray<int32>* PolePool = PoolOf(TEXT("pole"));
	for (const FOsdsPlacedPoint& Pt : X.Cells->Points)
	{
		if (!PolePool || (Pt.Kind != FName(TEXT("power_pole")) && Pt.Kind != FName(TEXT("utility_pole")))) continue;
		if (Pt.PositionM.X < 0.5 || Pt.PositionM.Y < 0.5 || Pt.PositionM.X > X.Side - 0.5 || Pt.PositionM.Y > X.Side - 0.5) continue;
		if (OsdsTileDetail::IsInsideBuilding(X.Data, X.Side, Pt.PositionM)) continue;
		const uint32 H = Hash(X.Cells->TileSeed, static_cast<uint32>(Pt.Point) + 4001u);
		Place((*PolePool)[Hash(H, 1) % PolePool->Num()], Pt.PositionM, X.B.TerrainHeightAt(Pt.PositionM), 360.0 * Unit(Hash(H, 2)), H);
		++Stats.MappedPoles;
		++Stats.Poles;
	}

	for (const FOsdsCellContext& Cell : X.Cells->Cells)
	{
		if (!Roads.Ribbons.IsValidIndex(Cell.Ribbon)) continue;
		const FOsdsRibbon& Ribbon = Roads.Ribbons[Cell.Ribbon];
		if (Ribbon.bService || Ribbon.bTrack || Ribbon.St.Num() < 2) continue;
		const double CellLen = Cell.S1 - Cell.S0;
		if (CellLen < 1.0) continue;
		for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
		{
			const FOsdsCellSide& CellSide = Cell.Sides[SideIndex];
			const ESetting Setting = SettingOf(CellSide);
			const double Sgn = SideIndex == 0 ? -1.0 : 1.0;
			for (int32 RuleIndex = 0; RuleIndex < AllRules.Num(); ++RuleIndex)
			{
				const FRule& R = AllRules[RuleIndex];
				if (R.Setting != ESetting::Any && R.Setting != Setting) continue;
				if (Pools[RuleIndex].IsEmpty()) continue;
				if (R.Kind == TEXT("pole") && Stats.MappedPoles > 0) continue;
				if (!R.LandUses.IsEmpty() && !R.LandUses.Contains(CellSide.LandUse.ToString())) continue;
				const TArray<int32>& Pool = Pools[RuleIndex];
				// One seed per cell, rule and side: the same on every rebuild of the tile.
				const uint32 Seed = Hash(Hash(Cell.Seed, static_cast<uint32>(RuleIndex) * 977u + 13u), static_cast<uint32>(SideIndex) + 5u);

				// The point at station S, lateral offset Off beyond the paved edge: position, ground height and the station's frame.
				auto At = [&](double S, double Off, FVector2d& P, double& Z, FVector2d& Tan, FVector2d& Right, bool& bCut) -> bool
				{
					int32 K = 0;
					while (K + 2 < Ribbon.St.Num() && Ribbon.St[K + 1].S < S) ++K;
					const FOsdsRibbonStation& A = Ribbon.St[K];
					const FOsdsRibbonStation& B = Ribbon.St[K + 1];
					const double Span = B.S - A.S;
					const double Tt = Span > 1e-6 ? FMath::Clamp((S - A.S) / Span, 0.0, 1.0) : 0.0;
					const FOsdsRibbonSide& Rs = Ribbon.Sides[SideIndex];
					if (!Rs.Edge.IsValidIndex(K)) return false;
					bCut = Rs.Cut.IsValidIndex(K) && (Rs.Cut[K] || (Rs.Cut.IsValidIndex(K + 1) && Rs.Cut[K + 1]));
					const EOsdsRoadEdge Edge = Rs.Edge[K];
					Right = FMath::Lerp(A.R, B.R, Tt).GetSafeNormal();
					Tan = FMath::Lerp(A.T, B.T, Tt).GetSafeNormal();
					const double HalfW = FMath::Lerp(A.HalfW, B.HalfW, Tt);
					using namespace OsdsRoadSection;
					const double Band2 = Edge == EOsdsRoadEdge::Kerb ? GutterM + CurbBatterM + CurbTopM : Edge == EOsdsRoadEdge::Town ? TownEdgeM : RuralShoulderM;
					P = FMath::Lerp(A.C, B.C, Tt) + Right * Sgn * (HalfW + Band2 + Off);
					const double Edge0 = FMath::Lerp(A.Height(HalfW * Sgn), B.Height(HalfW * Sgn), Tt);
					const double Walk = Edge == EOsdsRoadEdge::Kerb ? Edge0 - GutterDropM + CurbFaceM + SidewalkSlope * Off
						: Edge == EOsdsRoadEdge::Town ? Edge0 - TownEdgeDropM : Edge0 - RuralShoulderDropM;
					const double WalkW = Edge == EOsdsRoadEdge::Kerb && Rs.SidewalkM.IsValidIndex(K) ? Rs.SidewalkM[K] : 0.0;
					Z = (X.B.TerrainN > 0 && Off > WalkW + 0.3) ? X.B.TerrainHeightAt(P) : Walk;
					return true;
				};
				auto Usable = [&](const FVector2d& P)
				{
					if (P.X < 0.5 || P.Y < 0.5 || P.X > X.Side - 0.5 || P.Y > X.Side - 0.5) return false;
					FOsdsRoadHit Hit;
					if (Roads.FindCarriageway(P, Hit, INDEX_NONE, 1.0)) return false;
					if ((X.IsWater && X.IsWater(P)) || (X.IsPavedPath && X.IsPavedPath(P))) return false;
					return !OsdsTileDetail::IsInsideBuilding(X.Data, X.Side, P);
				};

				if (R.bRun)
				{
					// A run is on a share of the ways (seeded by the way), the same model all along it.
					const uint32 WayKey = Hash(Cell.WayId != 0 ? static_cast<uint32>(Cell.WayId ^ (Cell.WayId >> 32)) : Cell.Seed >> 3, static_cast<uint32>(RuleIndex) * 31u + static_cast<uint32>(SideIndex));
					if (Unit(WayKey) >= R.RunShare * FMath::Min(Scale, 1.0f)) continue;
					const int32 Entry = Pool[Hash(WayKey, 7) % Pool.Num()];
					const FOsdsCarlaEntry& E = Catalogue[Entry];
					const bool bLongY = E.SizeM.Y > E.SizeM.X;
					const double Len = R.SpacingM > 0.0 ? R.SpacingM : FMath::Max(1.0, bLongY ? E.SizeM.Y : E.SizeM.X);
					const double Off = FMath::Lerp(R.OffsetMin, R.OffsetMax, Unit(Hash(WayKey, 9)));
					for (double S = FMath::CeilToDouble(Cell.S0 / Len) * Len; S < Cell.S1 && X.B.PropInstances.Num() < MaxPropInstances; S += Len)
					{
						FVector2d P, Tan, Right;
						double Z = 0.0;
						bool bCut = false;
						if (!At(S + Len * 0.5, Off, P, Z, Tan, Right, bCut) || bCut || !Usable(P)) continue;
						const double Yaw = FMath::RadiansToDegrees(FMath::Atan2(Tan.Y, Tan.X)) + (bLongY ? 90.0 : 0.0);
						Place(Entry, P, Z, Yaw, Hash(Seed, static_cast<uint32>(S * 4.0)));
					}
					continue;
				}

				const int32 Count = CountFor(R.Per100M * CellLen / 100.0 * Scale, Unit(Hash(Seed, 3)));
				for (int32 N = 0; N < Count && X.B.PropInstances.Num() < MaxPropInstances; ++N)
				{
					const uint32 H = Hash(Seed, static_cast<uint32>(N) + 100u);
					const double S = Cell.S0 + Unit(Hash(H, 1)) * CellLen;
					const double Off = FMath::Lerp(R.OffsetMin, R.OffsetMax, Unit(Hash(H, 2)));
					FVector2d P, Tan, Right;
					double Z = 0.0;
					bool bCut = false;
					if (!At(S, Off, P, Z, Tan, Right, bCut) || bCut || !Usable(P)) continue;
					const FOsdsCarlaEntry& E = Catalogue[Pool[Hash(H, 4) % Pool.Num()]];
					double Yaw = 360.0 * Unit(Hash(H, 5));
					const bool bLongY = E.SizeM.Y > E.SizeM.X;
					if (R.Facing == TEXT("along")) Yaw = FMath::RadiansToDegrees(FMath::Atan2(Tan.Y, Tan.X)) + (bLongY ? 90.0 : 0.0) + (Unit(Hash(H, 6)) < 0.5 ? 0.0 : 180.0);
					else if (R.Facing == TEXT("across")) Yaw = FMath::RadiansToDegrees(FMath::Atan2(-Right.Y * Sgn, -Right.X * Sgn)) + 8.0 * (Unit(Hash(H, 6)) - 0.5);
					Place(Pool[Hash(H, 4) % Pool.Num()], P, Z, Yaw, H);
					if (R.Kind == TEXT("pole")) ++Stats.Poles;
				}
			}
		}
	}
	if (OutStats) *OutStats = Stats;
	UE_LOG(LogTemp, Verbose, TEXT("Roadside clutter tile %d,%d: %d placed (%d poles, %d mapped), %s band"), X.Data.Id.X, X.Data.Id.Y, Stats.Placed, Stats.Poles, Stats.MappedPoles, *Band);
}
