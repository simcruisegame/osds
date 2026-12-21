// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsBrush.h"

#include "Algo/Find.h"
#include "Dom/JsonObject.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OsdsBridges.h"
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsCellContext.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRoadMemory.h"
#include "World/OsdsTileBuilder.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsBrush, Log, All);

namespace
{
	using namespace OsdsBrush;

	void OnSwitch(IConsoleVariable*) { OsdsBrush::ApplySwitches(); }
	FConsoleVariableDelegate Live() { return FConsoleVariableDelegate::CreateStatic(&OnSwitch); }
	TAutoConsoleVariable<int32> CVarBrush(TEXT("osds.Brush"), 1,
		TEXT("The Brush of God: 1 paints a few marks of wear and weather where they belong (data/knowledge/brush.json); 0: none, and the old road stamps and sill streaks come back. Live; a tile built at 0 stays bare until it is built again."), Live());
	TAutoConsoleVariable<float> CVarDensity(TEXT("osds.Brush.Density"), 1.0f,
		TEXT("How many marks: 1 is the sparse level of the table, 0 to 4. Read when a tile is built."));
	TAutoConsoleVariable<int32> CVarRoad(TEXT("osds.Brush.Road"), 1, TEXT("Marks on roads and sidewalks. Live."), Live());
	TAutoConsoleVariable<int32> CVarWalls(TEXT("osds.Brush.Walls"), 1, TEXT("Marks on walls and bridge barriers. Live."), Live());
	TAutoConsoleVariable<int32> CVarRoofs(TEXT("osds.Brush.Roofs"), 1, TEXT("Marks on roofs. Live."), Live());
	TAutoConsoleVariable<int32> CVarCliffs(TEXT("osds.Brush.Cliffs"), 1, TEXT("Rock, gullies, ledges, streaks and scree on steep ground. Live."), Live());
	TAutoConsoleVariable<int32> CVarGround(TEXT("osds.Brush.Ground"), 1, TEXT("Marks and stones on grass, soil and sand. Live."), Live());
	TAutoConsoleVariable<int32> CVarDebris(TEXT("osds.Brush.Debris"), 1, TEXT("Stones, twigs and tyre scraps on road shoulders, never in a lane. Live."), Live());
	TAutoConsoleVariable<int32> CVarBumps(TEXT("osds.Brush.Bumps"), 1, TEXT("The player's tyres feel the painted potholes (at most 38 mm deep, never on a race track). Live."));

	const TCHAR* const FamilyIds[] = { TEXT("road"), TEXT("walls"), TEXT("roofs"), TEXT("cliffs"), TEXT("ground"), TEXT("debris") };
	const TCHAR* const HostIds[] = { TEXT("asphalt"), TEXT("concrete_road"), TEXT("gravel_road"), TEXT("sidewalk"), TEXT("shoulder"), TEXT("bridge_end"), TEXT("barrier"), TEXT("wall"),
		TEXT("roof_pitched"), TEXT("roof_flat"), TEXT("cliff"), TEXT("cliff_foot"), TEXT("grass"), TEXT("soil"), TEXT("sand") };
	struct FShapeId { const TCHAR* Id; EShape Shape; };
	const FShapeId ShapeIds[] = { { TEXT("crack"), EShape::Crack }, { TEXT("alligator"), EShape::Alligator }, { TEXT("seal"), EShape::Seal }, { TEXT("patch"), EShape::Patch },
		{ TEXT("pothole"), EShape::Pothole }, { TEXT("stain"), EShape::Stain }, { TEXT("spots"), EShape::Spots }, { TEXT("dust"), EShape::Dust }, { TEXT("streak"), EShape::Streak },
		{ TEXT("spall"), EShape::Spall }, { TEXT("lichen"), EShape::Lichen }, { TEXT("skid"), EShape::Skid }, { TEXT("scrape"), EShape::Scrape }, { TEXT("gully"), EShape::Gully },
		{ TEXT("strata"), EShape::Strata }, { TEXT("leaves"), EShape::Leaves }, { TEXT("edge_break"), EShape::EdgeBreak }, { TEXT("deck_joint"), EShape::Joint }, { TEXT("joint_lip"), EShape::JointLip },
		{ TEXT("peel"), EShape::Peel }, { TEXT("splash"), EShape::Splash }, { TEXT("tracks"), EShape::Tracks }, { TEXT("weeds"), EShape::Weeds }, { TEXT("shingles"), EShape::Shingles }, { TEXT("patch_paint"), EShape::Patch } };
	const TCHAR* const InputIds[] = { TEXT("age"), TEXT("cracks"), TEXT("traffic"), TEXT("freeze"), TEXT("rain"), TEXT("sun"), TEXT("autumn"), TEXT("stop"), TEXT("driveway"), TEXT("tree"),
		TEXT("commercial"), TEXT("speed_kph"), TEXT("slope_above"), TEXT("building_age"), TEXT("slope_deg"), TEXT("relief_m"), TEXT("road_m") };
	const TCHAR* const AtIds[] = { TEXT("free"), TEXT("wheel_path"), TEXT("lane_centre"), TEXT("lane_edge"), TEXT("edge"), TEXT("kerb"), TEXT("middle"), TEXT("outer_edge"), TEXT("span"), TEXT("top"),
		TEXT("body_height"), TEXT("sill_end"), TEXT("clear"), TEXT("low"), TEXT("foot"), TEXT("window_corner") };
	const TCHAR* const LieIds[] = { TEXT("any"), TEXT("along"), TEXT("across"), TEXT("down"), TEXT("level"), TEXT("diagonal") };
	const TCHAR* const NeverIds[] = { TEXT("junction"), TEXT("bridge"), TEXT("kerb"), TEXT("lane"), TEXT("walk"), TEXT("verge"), TEXT("window"), TEXT("door") };
	const TCHAR* const WallIds[] = { TEXT("render"), TEXT("brick"), TEXT("siding"), TEXT("block"), TEXT("stone"), TEXT("concrete"), TEXT("metal") };
	static_assert(UE_ARRAY_COUNT(HostIds) == static_cast<int32>(EHost::Count) && UE_ARRAY_COUNT(InputIds) == static_cast<int32>(EInput::Count) && UE_ARRAY_COUNT(FamilyIds) == static_cast<int32>(EFamily::Count), "brush ids");

	template <int32 N>
	int32 IndexOf(const TCHAR* const (&Ids)[N], const FString& Id)
	{
		for (int32 i = 0; i < N; ++i) if (Id == Ids[i]) return i;
		return INDEX_NONE;
	}

	uint32 Mix(uint32 A, uint32 B)
	{
		uint32 H = (A * 0x9E3779B1u) ^ (B + 0x7F4A7C15u + (A << 6) + (A >> 2));
		H ^= H >> 16; H *= 0x7FEB352Du; H ^= H >> 15; H *= 0x846CA68Bu; H ^= H >> 16;
		return H;
	}
	uint32 HashAt(int64 X, int64 Y, uint32 Salt) { return Mix(Mix(static_cast<uint32>(X), static_cast<uint32>(Y)), Salt); }
	double Unit(uint32 H) { return H / 4294967296.0; }
	/** The k-th die of a place. */
	double Die(uint32 H, uint32 K) { return Unit(Mix(H, K * 7919u + 13u)); }
	double Pick(const FVector2d& Range, double T) { return FMath::Lerp(Range.X, Range.Y, T); }

	double ValueNoise(double X, double Y, uint32 Salt)
	{
		const double Fx = FMath::Floor(X), Fy = FMath::Floor(Y);
		const int64 I = static_cast<int64>(Fx), J = static_cast<int64>(Fy);
		const double U = FMath::SmoothStep(0.0, 1.0, X - Fx), V = FMath::SmoothStep(0.0, 1.0, Y - Fy);
		return FMath::Lerp(FMath::Lerp(Unit(HashAt(I, J, Salt)), Unit(HashAt(I + 1, J, Salt)), U), FMath::Lerp(Unit(HashAt(I, J + 1, Salt)), Unit(HashAt(I + 1, J + 1, Salt)), U), V);
	}

	constexpr double EdgeKeepM = 0.05;      // a mark's corners stay this far inside the tile
	constexpr double CliffDeg = 38.0;       // steeper than loose rock lies (its angle of repose is some 30-37 degrees; estimate)
	constexpr double CliffReliefM = 4.5;    // a face this tall over 8 m; lower is a road's bank
	constexpr double GroundReachM = 60.0;   // ground farther from a road is left alone
	constexpr double WallReachM = 60.0;     // so is a wall
	constexpr double WalkInM = OsdsRoadSection::GutterM + OsdsRoadSection::CurbBatterM + OsdsRoadSection::CurbTopM;
	constexpr double FlatRoofZ = 0.97;

	struct FSite
	{
		EHost Host = EHost::Count;
		FVector2d P = FVector2d::ZeroVector;
		FVector2d T = FVector2d(1.0, 0.0), R = FVector2d(0.0, 1.0);
		FVector N = FVector::UpVector;
		FVector2d Down = FVector2d(1.0, 0.0);
		FOsdsRoadHit Hit;
		double WalkM = 0.0;
		/** Beyond the paved edge, m (negative on the road). */
		double Beyond = 0.0;
		bool bBridge = false, bKerb = false, bSurveyed = false;
		float In[static_cast<int32>(EInput::Count)] = {};
		float& operator[](EInput I) { return In[static_cast<int32>(I)]; }
		float operator[](EInput I) const { return In[static_cast<int32>(I)]; }
	};

	struct FPainter
	{
		FOsdsTileBuild& B;
		const FPaintOptions& O;
		const FTable& Tab;
		FOsdsBrushPaint& Out;
		const double Side;
		const double CellM;
		const double LatDeg;
		const FOsdsTileContext* Ctx;
		const uint32 On;
		float Freeze = 0.f, Rain = 0.5f, Sun = 0.5f, Autumn = 0.f;
		bool bArid = false;
		TArray<int32> Shrubs;

		FPainter(FOsdsTileBuild& InB, const FPaintOptions& InO, FOsdsBrushPaint& InOut)
			: B(InB), O(InO), Tab(Table()), Out(InOut), Side(InB.TileSizeM), CellM(InB.TileSizeM / Cells), LatDeg(OsdsGeo::TileRowLatitudeDeg(InB.Tile.Y)), Ctx(InB.Context.Get()), On(InO.Families)
		{
			const uint8 K = Ctx ? Ctx->Koppen : 0;
			Freeze = FreezeOf(K, LatDeg);
			// How wet a year is, by class (estimates): the tropics 1, humid and continental 0.65-0.8, dry summers 0.45, steppe 0.2, desert 0.05.
			Rain = K == 0 ? 0.6f : K <= 3 ? 1.f : K <= 5 ? 0.05f : K <= 7 ? 0.2f : K <= 10 ? 0.45f : K <= 16 ? 0.8f : 0.65f;
			Sun = 1.f - 0.7f * Rain;
			bArid = K >= 4 && K <= 7;
			const int32 Month = Ctx ? Ctx->Month : 7;
			Autumn = Month >= 9 && Month <= 11 ? 1.f : 0.f;
			double Lon = 0.0, Lat = 0.0;
			OsdsGeo::TileToLonLat(FVector2d(B.Tile.X + 0.5, B.Tile.Y + 0.5), Lon, Lat);
			Shrubs = OsdsCarlaCatalog::Find(TEXT("bush"), OsdsCarlaCatalog::BandAt(Lat, Lon));
		}

		// --- reading the place ---

		/** The nearest road within Reach, looked for close in first: the same answer, as a road found nearer than a reach is the nearest of all. */
		bool Nearest(const FVector2d& P, double Reach, FOsdsRoadHit& Hit) const
		{
			for (const double R : { 6.0, 20.0, 40.0 }) if (R < Reach && B.Roads.FindNearest(P, R, Hit)) return true;
			return B.Roads.FindNearest(P, Reach, Hit);
		}
		FVector2d CellOf(const FVector2d& P) const { return FVector2d(B.Tile.X, B.Tile.Y) * Cells + P / Side * Cells; }
		double Cluster(const FVector2d& P) const { const FVector2d C = CellOf(P); return ClusterAt(C.X, C.Y, Tab); }
		uint32 PlaceHash(const FVector2d& P, uint32 Salt) const { const FVector2d C = CellOf(P) * 16.0; return HashAt(FMath::RoundToInt64(C.X), FMath::RoundToInt64(C.Y), Salt); }
		bool Inside(const FVector2d& P, double Keep = EdgeKeepM) const { return P.X >= Keep && P.Y >= Keep && P.X <= Side - Keep && P.Y <= Side - Keep; }
		FColor MaskAt(const FVector2d& P) const
		{
			const int32 S = OsdsGroundMask::Size;
			if (B.Mask.Num() != S * S) return FColor(0, 0, 0, 0);
			return B.Mask[FMath::Clamp(FMath::FloorToInt32(P.Y / Side * S), 0, S - 1) * S + FMath::Clamp(FMath::FloorToInt32(P.X / Side * S), 0, S - 1)];
		}
		FVector GroundNormal(const FVector2d& P, double H = 1.5) const
		{
			const FVector2d Q(FMath::Clamp(P.X, H, Side - H), FMath::Clamp(P.Y, H, Side - H));
			const double Dx = (B.TerrainHeightAt(Q + FVector2d(H, 0)) - B.TerrainHeightAt(Q - FVector2d(H, 0))) / (2.0 * H);
			const double Dy = (B.TerrainHeightAt(Q + FVector2d(0, H)) - B.TerrainHeightAt(Q - FVector2d(0, H))) / (2.0 * H);
			return FVector(-Dx, -Dy, 1.0).GetSafeNormal();
		}
		static double DegOf(const FVector& N) { return FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(N.Z, -1.0, 1.0))); }

		/** The photograph's colour (linear) there; false without one. */
		bool PhotoAt(const FVector2d& P, FLinearColor& C) const
		{
			const FOsdsAerialImage* A = O.Photo;
			if (!A || A->Width <= 0 || A->Pixels.Num() != A->Width * A->Height) return false;
			const FIntPoint Z = OsdsGeo::AerialTileOf(B.Tile);
			const int32 X = FMath::Clamp(FMath::FloorToInt32((P.X / Side + B.Tile.X - Z.X * 4) / 4.0 * A->Width), 0, A->Width - 1);
			const int32 Y = FMath::Clamp(FMath::FloorToInt32((P.Y / Side + B.Tile.Y - Z.Y * 4) / 4.0 * A->Height), 0, A->Height - 1);
			C = FLinearColor::FromSRGBColor(A->Pixels[Y * A->Width + X]);
			return true;
		}

		/** What the odds read beside and on a road. */
		void RoadInputs(FSite& S) const
		{
			const FOsdsRibbon& Rb = B.Roads.Ribbons[S.Hit.Ribbon];
			const FOsdsRibbonStation& St = Rb.St[S.Hit.Station];
			const FString& Cl = Rb.Class;
			const FOsdsCellContext* Cc = Ctx ? Ctx->At(S.Hit.Ribbon, St.S + S.Hit.T * 2.0) : nullptr;
			const FVector2d C = CellOf(S.P);
			// Not surveyed: a guess for the neighbourhood, some 350 m across (estimate); a mapped smoothness is better.
			float Age = static_cast<float>(0.12 + 0.75 * ValueNoise(C.X / 85.0, C.Y / 85.0, 0xA6Eu));
			if (Cc && !Cc->Smoothness.IsNone())
			{
				const FString Sm = Cc->Smoothness.ToString();
				Age = Sm == TEXT("excellent") ? 0.05f : Sm == TEXT("good") ? 0.25f : Sm == TEXT("intermediate") ? 0.6f : 0.85f;
			}
			float Cracks = Age * Age * 0.6f;
			float Traffic = Cl.StartsWith(TEXT("motorway")) ? 0.85f : Cl.StartsWith(TEXT("trunk")) ? 0.8f : Cl.StartsWith(TEXT("primary")) ? 0.7f : Cl.StartsWith(TEXT("secondary")) ? 0.55f
				: Cl.StartsWith(TEXT("tertiary")) ? 0.45f : Cl == TEXT("service") ? 0.12f : 0.25f;
			if (B.RoadMemoryMips.Num() > 0 && B.RoadMemoryMips[0].Num() == OsdsRoadMemory::Size * OsdsRoadMemory::Size && !Rb.bService)
			{
				const int32 M = OsdsRoadMemory::Size;
				const FColor R = B.RoadMemoryMips[0][FMath::Clamp(FMath::FloorToInt32(S.P.Y / Side * M), 0, M - 1) * M + FMath::Clamp(FMath::FloorToInt32(S.P.X / Side * M), 0, M - 1)];
				if (R.A > 0) { S.bSurveyed = true; Age = R.R / 255.f; Cracks = R.G / 255.f; Traffic = R.B / 255.f; }
			}
			S[EInput::Age] = Age; S[EInput::Cracks] = Cracks; S[EInput::Traffic] = Traffic;
			S[EInput::SpeedKph] = Cc && Cc->MaxSpeedKph > 0 ? Cc->MaxSpeedKph : Cl == TEXT("motorway") ? 105.f : Cl == TEXT("trunk") ? 90.f : Cl == TEXT("primary") ? 70.f : 50.f;
			const int32 SideOf = S.Hit.Lateral >= 0.0 ? 1 : 0;
			const FName Land = Cc ? Cc->Sides[SideOf].LandUse : NAME_None;
			S[EInput::Commercial] = Land == FName(TEXT("commercial")) ? 1.f : 0.f;
			// Trees are planted after this runs: leafy ground beside the road stands for them (estimate).
			const FVector2d Out2 = S.R * (SideOf ? 1.0 : -1.0);
			const double ToEdge = S.Hit.HalfW - FMath::Abs(S.Hit.Lateral);
			int32 Leafy = 0;
			for (const double D : { 2.5, 4.5, 7.0 }) { const FVector2d Q = S.P + Out2 * (ToEdge + D); Leafy += Inside(Q) && MaskAt(Q).R > 140 ? 1 : 0; }
			S[EInput::Tree] = (bArid ? 0.25f : 1.f) * Leafy / 3.f;
			// A junction ahead, the way this side drives.
			const double Way = St.Travel != 0 ? St.Travel : (SideOf ? 1.0 : -1.0);
			for (const double D : { 3.0, 7.0, 11.0 })
			{
				FOsdsRoadHit X;
				if (B.Roads.FindCarriageway(S.P + S.T * (Way * D), X, S.Hit.Ribbon, 0.0, FMath::Min(Rb.Rank, 3), S.Hit.Height, 2.0)
					&& B.Roads.Ribbons.IsValidIndex(X.Ribbon) && !B.Roads.Ribbons[X.Ribbon].bService) { S[EInput::Stop] = D < 8.0 ? 1.f : 0.5f; break; }
			}
			// An unpaved way or a drive running into this side.
			for (const double D : { -3.0, 0.0, 3.0 })
			{
				FOsdsRoadHit X;
				if (B.Roads.FindNearest(S.P + S.T * D + Out2 * (ToEdge + 1.5), 3.0, X, S.Hit.Ribbon) && B.Roads.Ribbons.IsValidIndex(X.Ribbon))
				{
					const FOsdsRibbon& Other = B.Roads.Ribbons[X.Ribbon];
					if (Other.bUnpaved) S[EInput::Driveway] = 1.f;
					else if (Other.bService) S[EInput::Driveway] = FMath::Max(S[EInput::Driveway], 0.3f);
				}
			}
			const FVector2d Up = S.P + Out2 * (ToEdge + 4.0);
			if (Inside(Up)) S[EInput::SlopeAbove] = B.TerrainHeightAt(Up) > S.Hit.Height + 1.5 ? 1.f : 0.f;
		}

		bool Classify(const FVector2d& P, FSite& S) const
		{
			S.P = P;
			S[EInput::Freeze] = Freeze; S[EInput::Rain] = Rain; S[EInput::Sun] = Sun; S[EInput::Autumn] = Autumn;
			S[EInput::BuildingAge] = 0.5f;
			const FOsdsRoadNetwork& Roads = B.Roads;
			const bool bRoad = Roads.FindCarriageway(P, S.Hit) && Roads.Ribbons.IsValidIndex(S.Hit.Ribbon) && Roads.Ribbons[S.Hit.Ribbon].St.IsValidIndex(S.Hit.Station); // a pad alone: left clean
			const bool bNear = !bRoad && Nearest(P, GroundReachM, S.Hit) && Roads.Ribbons.IsValidIndex(S.Hit.Ribbon) && Roads.Ribbons[S.Hit.Ribbon].St.IsValidIndex(S.Hit.Station);
			if (bRoad || bNear)
			{
				const FOsdsRibbon& Rb = Roads.Ribbons[S.Hit.Ribbon];
				const FOsdsRibbonStation& St = Rb.St[S.Hit.Station];
				S.T = St.T; S.R = St.R; S.bBridge = St.bBridge;
				S.Beyond = FMath::Abs(S.Hit.Lateral) - S.Hit.HalfW;
				const int32 SideOf = S.Hit.Lateral >= 0.0 ? 1 : 0;
				const FOsdsRibbonSide& Sd = Rb.Sides[SideOf];
				const bool bSide = Sd.Edge.IsValidIndex(S.Hit.Station) && !(Sd.Cut.IsValidIndex(S.Hit.Station) && Sd.Cut[S.Hit.Station]);
				S.bKerb = bSide && Sd.Edge[S.Hit.Station] == EOsdsRoadEdge::Kerb;
				S.WalkM = S.bKerb && Sd.SidewalkM.IsValidIndex(S.Hit.Station) ? Sd.SidewalkM[S.Hit.Station] : 0.0;
				if (bRoad)
				{
					if (Rb.bTrack || Rb.bPit) return false; // a race track has its own surface and stays smooth
					const FOsdsCellContext* Cc = Ctx ? Ctx->At(S.Hit.Ribbon, St.S) : nullptr;
					S.Host = Rb.bUnpaved ? EHost::GravelRoad : Cc && Cc->Surface == FName(TEXT("concrete")) ? EHost::ConcreteRoad : EHost::Asphalt;
					return true;
				}
				if (Rb.bTrack && S.Beyond < 30.0) return false; // the venue's own ground
				if (FMath::Abs(S.Hit.Along) < 0.01 && bSide && !S.bBridge)
				{
					if (S.bKerb && S.WalkM > 0.8 && S.Beyond > WalkInM && S.Beyond < WalkInM + S.WalkM) { S.Host = EHost::Sidewalk; return true; }
					if (!S.bKerb && S.Beyond < OsdsRoadSection::RuralShoulderM && Sd.Edge[S.Hit.Station] == EOsdsRoadEdge::Rural) { S.Host = EHost::Shoulder; return true; }
				}
				if (S.Beyond < 1.3 + (S.bKerb ? WalkInM + S.WalkM : 0.0)) return false;
			}
			S[EInput::RoadM] = bNear ? static_cast<float>(S.Beyond) : 1000.f;
			// The ground.
			const FColor M = MaskAt(P);
			if (M.A > 100 || M.B > 100) return false; // water, paving
			S.N = GroundNormal(P);
			const double Deg = DegOf(S.N);
			S[EInput::SlopeDeg] = static_cast<float>(Deg);
			S.Down = FVector2d(S.N.X, S.N.Y).GetSafeNormal();
			if (S.Down.IsNearlyZero()) S.Down = FVector2d(1.0, 0.0);
			auto Relief = [&](const FVector2d& Q, const FVector2d& D) { const FVector2d Hi = Q - D * 4.0, Lo = Q + D * 4.0; return Inside(Hi) && Inside(Lo) ? B.TerrainHeightAt(Hi) - B.TerrainHeightAt(Lo) : 0.0; };
			if (Deg >= CliffDeg)
			{
				const double Tall = Relief(P, S.Down);
				if (Tall < CliffReliefM) return false;
				// How tall the whole face is, 24 m up and down.
				const FVector2d Hi = P - S.Down * 12.0, Lo = P + S.Down * 12.0;
				S[EInput::ReliefM] = static_cast<float>(FMath::Max(Tall, Inside(Hi) && Inside(Lo) ? B.TerrainHeightAt(Hi) - B.TerrainHeightAt(Lo) : 0.0));
				S.Host = EHost::Cliff;
				return true;
			}
			if (Deg < 30.0)
			{
				for (int32 k = 0; k < 8; ++k)
				{
					const double A = k * UE_DOUBLE_PI / 4.0;
					const FVector2d Q = P + FVector2d(FMath::Cos(A), FMath::Sin(A)) * 5.0;
					if (!Inside(Q, 5.0) || B.TerrainHeightAt(Q) < B.TerrainHeightAt(P) + 1.5) continue;
					const FVector Nq = GroundNormal(Q);
					if (DegOf(Nq) < CliffDeg) continue;
					const FVector2d D = FVector2d(Nq.X, Nq.Y).GetSafeNormal();
					const double Tall = Relief(Q - D * 2.0, D);
					if (Tall < CliffReliefM - 1.0) continue;
					S[EInput::ReliefM] = static_cast<float>(Tall);
					S.Down = D;
					S.Host = EHost::CliffFoot;
					return true;
				}
			}
			if (!bNear || S.Beyond > GroundReachM) return false;
			S.Host = M.R > 128 ? EHost::Grass : M.G > 128 ? EHost::Sand : EHost::Soil;
			return true;
		}

		// --- choosing ---

		float OddsOf(const FRule& R, const FSite& S) const
		{
			float F = 1.f;
			for (const FOdds& X : R.Odds) { F *= X.At(S[X.If]); if (F <= 0.f) return 0.f; }
			return FMath::Min(F, static_cast<float>(MaxOdds));
		}
		/** The rule this throw lands on among the surface's rules, or none. */
		int32 Choose(const FSite& S, double U, double Field, double AreaM2, double LengthM, uint8 WallBit = 0xFF) const
		{
			double Sum = 0.0;
			for (const int32 r : Tab.Of[static_cast<int32>(S.Host)])
			{
				const FRule& R = Tab.Rules[r];
				if (!(On >> static_cast<int32>(R.Family) & 1u) || !(R.Walls & WallBit)) continue;
				if (R.bDistress && S.bSurveyed && S[EInput::Cracks] <= 0.06f) continue; // surveyed and whole: clean
				double Expect = 0.0;
				if (LengthM > 0.0) Expect = R.Density * LengthM / 100.0;
				else if (R.ReachM > 0.0)
				{
					// A rule along a line: the cells within its reach share out the line's marks.
					const double D = S.Host == EHost::Sidewalk ? WalkInM + S.WalkM - S.Beyond : S.Host == EHost::Shoulder ? 0.0 : -S.Beyond;
					if (D < 0.0 || D > R.ReachM) continue;
					Expect = R.Density / (100.0 * R.ReachM) * AreaM2;
				}
				else Expect = R.Density * AreaM2 / 1000.0;
				Sum += Expect * Field * OddsOf(R, S);
				if (U < Sum) return r;
			}
			return INDEX_NONE;
		}

		// --- placing ---

		FColor ColourOf(const FRule& R, uint32 H, const FLinearColor* Host = nullptr) const
		{
			FLinearColor C = R.Colour;
			if (R.bHostTone && Host) C = *Host * static_cast<float>(Die(H, 31) < 0.5 ? 0.86 : 1.08);
			C = C * static_cast<float>(0.88 + 0.24 * Die(H, 32));
			C.A = FMath::Lerp(R.Strength.X, R.Strength.Y, static_cast<float>(Die(H, 33)));
			C.R = FMath::Clamp(C.R, 0.f, 1.f); C.G = FMath::Clamp(C.G, 0.f, 1.f); C.B = FMath::Clamp(C.B, 0.f, 1.f);
			return C.ToFColor(false);
		}
		bool Crowded(const FOsdsBrushMark& M) const
		{
			for (int32 i = Out.Marks.Num() - 1; i >= 0; --i)
			{
				const FOsdsBrushMark& X = Out.Marks[i];
				if (X.Host != M.Host || (M.Family == EFamily::Cliffs && X.Rule != M.Rule)) continue; // a crack may run through a ledge
				const float Reach = 0.8f * (FMath::Max(M.Half.X, M.Half.Y) + FMath::Max(X.Half.X, X.Half.Y));
				if (FVector3f::DistSquared(X.Centre, M.Centre) < FMath::Square(FMath::Min(Reach, 8.f))) return true;
			}
			return false;
		}
		bool Keep(FOsdsBrushMark& M, int32 Rule, EHost Host, uint32 H)
		{
			const FRule& R = Tab.Rules[Rule];
			M.Rule = static_cast<int16>(Rule); M.Shape = R.Shape; M.Family = R.Family; M.Host = Host;
			M.Rank = Mix(H, 77u); M.Seed = static_cast<float>(Die(H, 34) * 64.0);
			if (Crowded(M)) return false;
			Out.Marks.Add(M);
			return true;
		}

		void RoadMark(int32 Rule, const FSite& S, uint32 H)
		{
			const FRule& R = Tab.Rules[Rule];
			if ((R.Never & NeverBridge) && S.bBridge) return;
			if ((R.Never & NeverKerb) && S.bKerb) return;
			if (R.At == EAt::Kerb && !S.bKerb) return;
			const FOsdsRibbon& Rb = B.Roads.Ribbons[S.Hit.Ribbon];
			const FOsdsRibbonStation& St = Rb.St[S.Hit.Station];
			const double Sgn = S.Hit.Lateral >= 0.0 ? 1.0 : -1.0;
			double HalfU = 0.5 * Pick(R.Along, Die(H, 1)), HalfV = 0.5 * Pick(R.Across, Die(H, 2));
			double Angle = R.Lie == ELie::Across ? 0.5 * UE_DOUBLE_PI : R.Lie == ELie::Along ? 0.0 : FMath::Lerp(-0.6, 0.6, Die(H, 3));
			if (S.Host == EHost::Sidewalk && R.Lie == ELie::Any) Angle = FMath::Lerp(0.0, UE_DOUBLE_PI, Die(H, 3));
			if (R.Lie == ELie::Along || R.Lie == ELie::Across) Angle += FMath::Lerp(-0.06, 0.06, Die(H, 4)) * (R.ReachM > 0.0 || R.At == EAt::WheelPath ? 0.0 : 1.0);
			double L = S.Hit.Lateral, Lo = -S.Hit.HalfW, Hi = S.Hit.HalfW;
			if (S.Host == EHost::Sidewalk)
			{
				Lo = S.Hit.HalfW + WalkInM + 0.02; Hi = S.Hit.HalfW + WalkInM + S.WalkM - 0.02;
				if (R.Lie == ELie::Across) HalfU = FMath::Min(HalfU, 0.5 * (Hi - Lo) - 0.04);
			}
			const double Ext = FMath::Abs(FMath::Sin(Angle)) * HalfU + FMath::Abs(FMath::Cos(Angle)) * HalfV;
			if (S.Host == EHost::Sidewalk)
			{
				if (2.0 * Ext > Hi - Lo) return;
				const double Want = R.At == EAt::OuterEdge ? Hi - Ext : 0.5 * (Lo + Hi) + (Die(H, 5) - 0.5) * 0.3 * S.WalkM;
				L = FMath::Clamp(Want, Lo + Ext, Hi - Ext) * Sgn;
			}
			else if (R.At == EAt::Edge) L = Sgn * (S.Hit.HalfW - HalfV + (R.Shape == EShape::EdgeBreak ? 0.02 : 0.0));
			else if (R.At == EAt::Kerb) L = Sgn * (S.Hit.HalfW - HalfV);
			else
			{
				// The lanes as they are painted.
				auto Built = [&](int32 k) { const FOsdsRibbonSide& Sd = Rb.Sides[k]; return Sd.Edge.IsValidIndex(S.Hit.Station) && Sd.Edge[S.Hit.Station] != EOsdsRoadEdge::Rural; };
				const OsdsLanes::FParking Pk = OsdsLanes::Parking(Rb.Class, S.Hit.HalfW, St.Travel, Built(0), Built(1));
				const double Way = St.Travel != 0 ? St.Travel : Sgn;
				int32 Lanes = 1; double LaneM = 3.3;
				OsdsLanes::TravelLanes(Rb.Class, S.Hit.HalfW, St.Travel, Pk, Lanes, LaneM);
				double At = OsdsLanes::RightLaneCentreM(Rb.Class, S.Hit.HalfW, St.Travel, Pk) - LaneM * static_cast<int32>(Die(H, 6) * FMath::Max(Lanes, 1));
				if (R.At == EAt::WheelPath) At += (Die(H, 7) < 0.5 ? -1.0 : 1.0) * 0.8 + (Die(H, 8) - 0.5) * 0.2; // a car's track is some 1.6 m
				else if (R.At == EAt::LaneEdge) At += (Die(H, 7) < 0.5 ? -0.5 : 0.5) * LaneM + (Die(H, 8) - 0.5) * 0.5;
				else if (R.At == EAt::LaneCentre) At += (Die(H, 8) - 0.5) * 0.4;
				if (2.0 * Ext > Hi - Lo - 0.1) return;
				L = FMath::Clamp(Way * At, Lo + Ext + 0.05, Hi - Ext - 0.05);
			}
			const FVector2d P = S.P + S.R * (L - S.Hit.Lateral);
			const FVector2d U = S.T * FMath::Cos(Angle) + S.R * FMath::Sin(Angle), V(-U.Y, U.X);
			for (int32 k = 0; k < 4; ++k) if (!Inside(P + U * ((k & 1) ? HalfU : -HalfU) + V * ((k & 2) ? HalfV : -HalfV))) return;
			if (R.Never & NeverJunction)
			{
				FOsdsRoadHit X;
				for (const double D : { -HalfU, 0.0, HalfU }) if (B.Roads.FindCarriageway(P + U * D, X, S.Hit.Ribbon, 0.4 + HalfV)) return;
			}
			const FOsdsRoadHit Mid = B.Roads.Project(S.Hit.Ribbon, S.Hit.Station, P);
			double Z = Mid.Height;
			if (S.Host == EHost::Sidewalk) Z = Rb.CarriagewayHeight(S.Hit.Station, Sgn * S.Hit.HalfW) - OsdsRoadSection::GutterDropM + OsdsRoadSection::CurbFaceM;
			FOsdsBrushMark M;
			M.Centre = FVector3f(P.X, P.Y, Z);
			M.U = FVector3f(U.X, U.Y, 0.f); M.V = FVector3f(V.X, V.Y, 0.f);
			// Edge shapes break from +V inward: V looks off the road.
			if ((R.At == EAt::Edge || R.At == EAt::Kerb || R.At == EAt::OuterEdge) && FVector2d::DotProduct(V, S.R) * Sgn < 0.0) { M.U = -M.U; M.V = -M.V; }
			// Skids grow darker the way the car went.
			if (R.Shape == EShape::Skid && FVector2d::DotProduct(U, S.T) * (St.Travel != 0 ? St.Travel : Sgn) < 0.0) { M.U = -M.U; M.V = -M.V; }
			M.Half = FVector2f(HalfU, HalfV);
			M.Colour = ColourOf(R, H);
			if (Keep(M, Rule, S.Host, H) && R.Shape == EShape::Pothole)
			{
				// No deeper than a 0.31 m tyre sinks into a hole this long.
				const double Deep = FMath::Min(Pick(R.DepthMm, Die(H, 9)) * 0.001, TyreSinkM(2.0 * FMath::Min(HalfU, HalfV), 0.31));
				Out.Bumps.Add({ FVector2f(P.X, P.Y), static_cast<float>(FMath::Min(HalfU, HalfV)), static_cast<float>(Deep) });
			}
		}

		void GroundMark(int32 Rule, const FSite& S, uint32 H)
		{
			const FRule& R = Tab.Rules[Rule];
			const double HalfU = 0.5 * Pick(R.Along, Die(H, 1)), HalfV = 0.5 * Pick(R.Across, Die(H, 2));
			const FVector N = GroundNormal(S.P, FMath::Clamp(FMath::Max(HalfU, HalfV), 1.5, 8.0));
			FVector2d Dir = S.Down;
			if (R.Lie == ELie::Any) { const double A = Die(H, 3) * UE_DOUBLE_TWO_PI; Dir = FVector2d(FMath::Cos(A), FMath::Sin(A)); }
			else if (R.Lie == ELie::Along) Dir = S.T;
			else Dir = Dir.GetRotated((Die(H, 3) - 0.5) * 20.0);
			FVector U(Dir.X, Dir.Y, 0.0);
			U = (U - N * FVector::DotProduct(U, N)).GetSafeNormal();
			if (U.IsNearlyZero()) return;
			const FVector V = FVector::CrossProduct(N, U);
			const double Reach = FMath::Sqrt(HalfU * HalfU + HalfV * HalfV);
			if (!Inside(S.P, Reach + EdgeKeepM)) return;
			if ((R.Never & (NeverLane | NeverWalk)) && !B.Roads.CanStandAt(S.P, FMath::Min(Reach, 2.0), false)) return;
			const double Z = B.TerrainHeightAt(S.P);
			if (S.Host != EHost::Cliff && B.IntersectsBuilding(S.P, HalfV, Z, Z + 1.0)) return;
			FOsdsBrushMark M;
			M.Centre = FVector3f(S.P.X, S.P.Y, Z);
			M.U = FVector3f(U); M.V = FVector3f(V); M.N = FVector3f(N);
			M.Half = FVector2f(HalfU, HalfV);
			M.Colour = ColourOf(R, H);
			FLinearColor Ph;
			if (R.Shape == EShape::Dust && PhotoAt(S.P, Ph)) // the place's own soil under the table's
			{
				const uint8 A = M.Colour.A;
				M.Colour = FMath::Lerp(M.Colour.ReinterpretAsLinear(), Ph, 0.35f).ToFColor(false);
				M.Colour.A = A;
			}
			Keep(M, Rule, S.Host, H);
		}

		void Scatter(int32 Rule, const FSite& S, uint32 H)
		{
			const FRule& R = Tab.Rules[Rule];
			const int32 N = R.Count.X + static_cast<int32>(Die(H, 11) * (R.Count.Y - R.Count.X + 1));
			for (int32 k = 0; k < N; ++k)
			{
				const uint32 Hk = Mix(H, 1000u + k);
				const double A = Die(Hk, 1) * UE_DOUBLE_TWO_PI, Rad = k == 0 ? 0.0 : R.SpreadM * FMath::Sqrt(Die(Hk, 2));
				const FVector2d P = S.P + FVector2d(FMath::Cos(A), FMath::Sin(A)) * Rad;
				// Small ones are many, big ones few.
				const double Grow = FMath::Square(Die(Hk, 3));
				const double Long = Pick(R.Along, Grow), Wide = FMath::Min(Pick(R.Across, Grow) * (0.8 + 0.4 * Die(Hk, 4)), 1.2 * Long);
				const double Size = 0.5 * FMath::Max(Long, Wide);
				if (!Inside(P, Size + EdgeKeepM)) continue;
				FOsdsRoadHit Near;
				double Z = 0.0;
				if (S.Host == EHost::Shoulder)
				{
					// On the gravel, clear of the lane's edge and of every other road.
					if (!B.Roads.CanStandAt(P, 0.15 + Size)) continue;
					Near = B.Roads.Project(S.Hit.Ribbon, S.Hit.Station, P);
					const double Off = FMath::Abs(Near.Lateral) - Near.HalfW;
					if (Off > OsdsRoadSection::RuralShoulderM - Size || FMath::Abs(Near.Along) > 0.01) continue;
					Z = Near.Height - OsdsRoadSection::RuralShoulderDropM * Off / OsdsRoadSection::RuralShoulderM;
				}
				else
				{
					const double Clear = (R.Never & NeverVerge) ? 4.0 + Size : OsdsRoadSection::RuralShoulderM + 0.1 + Size;
					if (!B.Roads.CanStandAt(P, Clear)) continue;
					if (Nearest(P, 14.0, Near) && B.Roads.Ribbons.IsValidIndex(Near.Ribbon))
					{
						const FOsdsRibbonSide& Sd = B.Roads.Ribbons[Near.Ribbon].Sides[Near.Lateral >= 0.0 ? 1 : 0];
						if (Sd.Edge.IsValidIndex(Near.Station) && Sd.Edge[Near.Station] == EOsdsRoadEdge::Kerb
							&& FMath::Abs(Near.Lateral) - Near.HalfW < WalkInM + Sd.SidewalkM[Near.Station] + 0.2 + Size) continue;
					}
					const FColor Mk = MaskAt(P);
					if (Mk.A > 100 || Mk.B > 100) continue;
					Z = B.TerrainHeightAt(P);
					if (B.IntersectsBuilding(P, Size, Z, Z + 1.0)) continue;
				}
				if (R.Thing == EThing::Shrub)
				{
					if (Shrubs.IsEmpty()) return;
					FOsdsPropInstance I;
					I.Entry = Shrubs[Mix(Hk, 5) % Shrubs.Num()];
					const FOsdsCarlaEntry& E = OsdsCarlaCatalog::Entries()[I.Entry];
					I.LocationCm = FVector(P.X * 100.0, P.Y * 100.0, Z * 100.0 - 6.0);
					I.YawDeg = static_cast<float>(Die(Hk, 6) * 360.0);
					I.Scale = static_cast<float>(FMath::Lerp(E.MinScale, E.MaxScale, Die(Hk, 7)) * 0.8);
					I.CullM = static_cast<float>(R.DrawM);
					B.PropInstances.Add(I);
					continue;
				}
				FOsdsBrushThing T;
				const bool bOutcrop = R.Thing == EThing::OutcropA, bStone = R.Thing == EThing::StoneA;
				T.Kind = bStone && Die(Hk, 8) < 0.5 ? EThing::StoneB : bOutcrop && Die(Hk, 8) < 0.5 ? EThing::OutcropB : R.Thing;
				const double High = bOutcrop ? Wide * (0.7 + 0.4 * Die(Hk, 9)) : Wide * (0.55 + 0.35 * Die(Hk, 9));
				T.Scale = bOutcrop || bStone ? FVector3f(Long, Wide, High) : FVector3f(static_cast<float>(Long)); // unit meshes of 1 m
				const double Yaw = R.Lie == ELie::Level ? FMath::RadiansToDegrees(FMath::Atan2(S.Down.Y, S.Down.X)) + (Die(Hk, 10) - 0.5) * 40.0 : Die(Hk, 10) * 360.0;
				const FVector Gn = S.Host == EHost::Shoulder ? FVector::UpVector : GroundNormal(P, 0.75);
				// A stone lies on its ground; an outcrop's beds stay near level, tipped a little.
				const FQuat Q(FVector::UpVector, FMath::DegreesToRadians(Yaw));
				const FQuat Tip = bOutcrop ? FQuat(FVector(-S.Down.Y, S.Down.X, 0.0), FMath::DegreesToRadians(8.0 * Die(Hk, 12) - 4.0)) : FQuat::FindBetweenNormals(FVector::UpVector, Gn);
				T.Turn = FRotator3f((Tip * Q).Rotator());
				// Scraps lie on the ground; rocks are sunk by their meshes (OsdsBrushDraw: a stone 30 %, an outcrop 60 % of its height).
				T.At = FVector3f(P.X, P.Y, Z + (bOutcrop || bStone ? 0.0 : 0.012)); // the rock meshes reach below their origin into the slope
				FLinearColor C = R.Colour;
				FLinearColor Ph;
				if ((bOutcrop || bStone) && PhotoAt(P, Ph) && Ph.G < FMath::Max(Ph.R, Ph.B) * 1.06f) // a green pixel is the plants, not the rock
				{
					// Half the place's own rock and soil, its brightness held to rock's (about 0.1 to 0.35; estimate).
					const float Lum = FMath::Max(Ph.GetLuminance(), 0.01f);
					C = FMath::Lerp(C, Ph * (FMath::Clamp(Lum, 0.1f, 0.35f) / Lum), 0.55f);
				}
				C = C * static_cast<float>(0.8 + 0.4 * Die(Hk, 13));
				T.Colour = FVector3f(C.R, C.G, C.B);
				T.DrawM = static_cast<float>(R.DrawM);
				T.Rule = static_cast<int16>(Rule); T.Family = R.Family; T.Rank = Mix(Hk, 78u);
				Out.Things.Add(T);
			}
		}

		// --- the passes ---

		void Surface()
		{
			const double Area = CellM * CellM;
			// The most any surface's rules come to in one cell before odds and clusters: the first throw is against it.
			double Bound = 0.0;
			for (int32 h = 0; h < static_cast<int32>(EHost::Count); ++h)
			{
				const EHost Host = static_cast<EHost>(h);
				if (Host == EHost::Wall || Host == EHost::Barrier || Host == EHost::BridgeEnd || Host == EHost::RoofPitched || Host == EHost::RoofFlat) continue;
				double Sum = 0.0;
				for (const int32 r : Tab.Of[h])
				{
					const FRule& R = Tab.Rules[r];
					if (On >> static_cast<int32>(R.Family) & 1u) Sum += (R.ReachM > 0.0 ? R.Density / (100.0 * R.ReachM) : R.Density / 1000.0) * Area * R.MaxOdds;
				}
				Bound = FMath::Max(Bound, Sum);
			}
			for (int32 J = 0; J < Cells; ++J)
			for (int32 I = 0; I < Cells; ++I)
			{
				const int64 Gx = static_cast<int64>(B.Tile.X) * Cells + I, Gy = static_cast<int64>(B.Tile.Y) * Cells + J;
				const uint32 H = HashAt(Gx, Gy, 0xB06u);
				const double U = Unit(H);
				if (U >= Bound * O.Density * MaxCluster) continue;
				const double Field = ClusterAt(Gx + 0.5, Gy + 0.5, Tab) * O.Density;
				if (U >= Bound * Field) continue;
				++Out.Looked;
				const FVector2d P((I + 0.08 + 0.84 * Die(H, 21)) * CellM, (J + 0.08 + 0.84 * Die(H, 22)) * CellM);
				FSite S;
				if (!Classify(P, S)) continue;
				const bool bOnRoad = S.Host == EHost::Asphalt || S.Host == EHost::ConcreteRoad || S.Host == EHost::GravelRoad || S.Host == EHost::Sidewalk || S.Host == EHost::Shoulder;
				if (bOnRoad) RoadInputs(S);
				const int32 Rule = Choose(S, U, Field, Area, 0.0);
				if (Rule == INDEX_NONE) continue;
				if (Tab.Rules[Rule].Thing != EThing::None) Scatter(Rule, S, H);
				else if (bOnRoad) RoadMark(Rule, S, H);
				else GroundMark(Rule, S, H);
			}
		}

		void Walls()
		{
			if (!(On >> static_cast<int32>(EFamily::Walls) & 1u)) return;
			double Bound = 0.0;
			for (const int32 r : Tab.Of[static_cast<int32>(EHost::Wall)]) Bound += Tab.Rules[r].Density * Tab.Rules[r].MaxOdds / 100.0;
			for (const FOsdsBrushWall& W : B.BrushWalls)
			{
				const double Len = FVector2d::Distance(W.A, W.C);
				if (Len < 1.0) continue;
				const FVector2d T = (W.C - W.A) / Len;
				const int32 Parts = FMath::Max(1, FMath::CeilToInt32(Len / 6.0));
				const double PartM = Len / Parts;
				for (int32 p = 0; p < Parts; ++p)
				{
					const FVector2d Mid = W.A + T * ((p + 0.5) * PartM);
					if (!Inside(Mid, 0.5)) continue;
					const uint32 H = PlaceHash(Mid + W.N * 0.4, 0x3A11u);
					const double U = Unit(H);
					if (U >= Bound * PartM * O.Density * MaxCluster) continue;
					const double Field = Cluster(Mid) * O.Density;
					if (U >= Bound * PartM * Field) continue;
					FSite S;
					if (!Nearest(Mid, WallReachM, S.Hit)) continue;
					S.Host = EHost::Wall;
					S[EInput::Freeze] = Freeze; S[EInput::Rain] = Rain; S[EInput::Sun] = Sun; S[EInput::BuildingAge] = W.Age;
					const int32 Rule = Choose(S, U, Field, 0.0, PartM, static_cast<uint8>(1u << W.Material));
					if (Rule != INDEX_NONE) WallMark(Rule, W, T, Len, p * PartM, (p + 1) * PartM, H);
				}
			}
		}

		/** The windows of a wall, as the shader and the frames have them: Visit(S0, S1, Z0, Z1), metres along the wall and over its ground. */
		template <typename F>
		static void Windows(const FOsdsBrushWall& W, double Len, double S0, double S1, F&& Visit)
		{
			const int32 B0 = FMath::FloorToInt32((S0 - 0.5 * Len) / W.BayM) - 1, B1 = FMath::CeilToInt32((S1 - 0.5 * Len) / W.BayM) + 1;
			for (int32 Bay = B0; Bay <= B1; ++Bay)
			{
				if (!OsdsWindowRole::HasWindow(Bay, W.SeedBin, W.Share, W.bPairs)) continue;
				const double X0 = W.bPairs ? ((FMath::Abs(Bay) % 2) == 0 ? W.BayM - W.WindowM - 0.15 : 0.15) : 0.5 * (W.BayM - W.WindowM);
				const double A = (Bay - 0.5) * W.BayM + X0 + 0.5 * Len, C = A + W.WindowM;
				if (C < 0.0 || A > Len) continue;
				for (int32 Row = W.bShop ? 1 : 0; Row < W.Rows; ++Row) Visit(A, C, Row * W.StoreyM + 0.95, (Row + 1) * W.StoreyM - 0.68);
			}
		}

		void WallMark(int32 Rule, const FOsdsBrushWall& W, const FVector2d& T, double Len, double From, double To, uint32 H)
		{
			const FRule& R = Tab.Rules[Rule];
			const double Rise = W.TopM - W.GroundM - (W.bPitched ? 0.32 : 0.06);
			const double Foot = FMath::Max(W.PlinthM, 0.15) + 0.03;
			for (int32 Try = 0; Try < 6; ++Try)
			{
				const uint32 Ht = Mix(H, 500u + Try);
				double HalfU = 0.5 * Pick(R.Along, Die(Ht, 1));
				const double HalfV = 0.5 * Pick(R.Across, Die(Ht, 2));
				const bool bDown = R.Lie == ELie::Down;
				// In the wall's own plane: s along it, z over its ground; U turned Turn from +s toward +z.
				double Cs = FMath::Lerp(From, To, Die(Ht, 3)), Cz = 0.0, Turn = bDown ? -0.5 * UE_DOUBLE_PI : 0.0, Out2 = 0.008;
				double Hs = bDown ? HalfV : HalfU, Hz = bDown ? HalfU : HalfV;
				bool bWindows = (R.Never & NeverWindow) != 0;
				switch (R.At)
				{
				case EAt::Top:
					HalfU = FMath::Min(HalfU, 0.4 * (Rise - Foot));
					Hz = bDown ? HalfU : Hz;
					Cz = Rise - Hz;
					break;
				case EAt::SillEnd:
				case EAt::WindowCorner:
				{
					TArray<FVector4d, TInlineAllocator<24>> Ws;
					Windows(W, Len, From, To, [&](double A, double C, double Z0, double Z1) { if (A > 0.15 && C < Len - 0.15 && Z1 < Rise && 0.5 * (A + C) >= From && 0.5 * (A + C) <= To) Ws.Add(FVector4d(A, C, Z0, Z1)); });
					if (Ws.IsEmpty()) return;
					const FVector4d& X = Ws[Mix(Ht, 4) % Ws.Num()];
					const bool bLeft = Die(Ht, 5) < 0.5;
					if (R.At == EAt::SillEnd)
					{
						Cs = bLeft ? X.X + 0.04 : X.Y - 0.04;
						Cz = X.Z - 0.07 - Hz;
					}
					else
					{
						// Out of a lower corner downward or an upper one upward, 35 to 60 degrees.
						const bool bUp = Die(Ht, 6) < 0.5;
						const double Lean = FMath::DegreesToRadians(FMath::Lerp(35.0, 60.0, Die(Ht, 7)));
						const double Ds = (bLeft ? -1.0 : 1.0) * FMath::Cos(Lean), Dz = (bUp ? 1.0 : -1.0) * FMath::Sin(Lean);
						Turn = FMath::Atan2(Dz, Ds);
						HalfU = FMath::Min(HalfU, 0.45);
						constexpr double Gap = 0.13; // past the casing
						Cs = (bLeft ? X.X : X.Y) + Ds * (HalfU + Gap); Cz = (bUp ? X.W : X.Z) + Dz * (HalfU + Gap);
						Hs = FMath::Abs(Ds) * HalfU + 0.03; Hz = FMath::Abs(Dz) * HalfU + 0.03;
					}
					break;
				}
				case EAt::Foot:
				{
					const FVector2d Q = W.A + T * Cs + W.N * 0.2;
					if (!Inside(Q) || (W.bShop && W.PlinthM < 0.3)) return;
					Cz = FMath::Max(0.0, B.TerrainHeightAt(Q) - W.GroundM) + Hz - 0.02;
					Out2 = 0.034; // over the plinth, which stands 25 mm proud
					bWindows = false;
					break;
				}
				case EAt::Low: Cz = Foot + Hz + Die(Ht, 8) * FMath::Max(0.0, FMath::Min(Rise - Foot - 2.0 * Hz, 2.8)); break;
				default: Cz = Foot + Hz + Die(Ht, 8) * FMath::Max(0.0, Rise - Foot - 2.0 * Hz); break;
				}
				if (Cs - Hs < 0.1 || Cs + Hs > Len - 0.1 || Cz + Hz > Rise + 0.01 || (R.At != EAt::Foot && Cz - Hz < Foot - 0.01)) continue;
				if (W.Door1 > W.Door0 && Cs + Hs > W.Door0 - 0.15 && Cs - Hs < W.Door1 + 0.15 && Cz - Hz < 2.4) continue;
				if (W.bShop && R.At != EAt::Foot && Cz - Hz < W.StoreyM - 0.45) continue; // shop glass and its sign band
				if (bWindows)
				{
					bool bHit = false;
					const double Pad = R.At == EAt::WindowCorner || R.At == EAt::SillEnd ? 0.0 : 0.12;
					Windows(W, Len, Cs - Hs, Cs + Hs, [&](double A, double C, double Z0, double Z1) { bHit |= Cs + Hs > A - Pad && Cs - Hs < C + Pad && Cz + Hz > Z0 - Pad && Cz - Hz < Z1 + Pad; });
					if (bHit) continue;
				}
				const FVector2d Q = W.A + T * Cs + W.N * Out2;
				if (!Inside(Q, Hs + EdgeKeepM)) return;
				FOsdsBrushMark M;
				const FVector Along(T.X, T.Y, 0.0), Up(0.0, 0.0, 1.0);
				M.Centre = FVector3f(Q.X, Q.Y, W.GroundM + Cz);
				M.U = FVector3f(Along * FMath::Cos(Turn) + Up * FMath::Sin(Turn));
				M.V = FVector3f(Along * -FMath::Sin(Turn) + Up * FMath::Cos(Turn));
				M.N = FVector3f(W.N.X, W.N.Y, 0.f);
				M.Half = FVector2f(HalfU, HalfV);
				M.Colour = ColourOf(R, Ht, &W.Colour);
				Keep(M, Rule, EHost::Wall, H);
				return;
			}
		}

		void Roofs()
		{
			if (!(On >> static_cast<int32>(EFamily::Roofs) & 1u)) return;
			const FOsdsMeshData& L = B.Layer(EOsdsTileLayer::Building);
			if (L.UV1.Num() != L.Positions.Num()) return;
			double Bound = 0.0;
			for (const EHost h : { EHost::RoofPitched, EHost::RoofFlat }) { double Sum = 0.0; for (const int32 r : Tab.Of[static_cast<int32>(h)]) Sum += Tab.Rules[r].Density * Tab.Rules[r].MaxOdds / 1000.0; Bound = FMath::Max(Bound, Sum); }
			for (int32 t = 0; t + 2 < L.Indices.Num(); t += 3)
			{
				const int32 Ia = L.Indices[t];
				if (FMath::RoundToInt32(L.UV1[Ia].X) != static_cast<int32>(OsdsSurfaceKind::Roof)) continue;
				const FVector A = L.Positions[Ia] / 100.0, Bp = L.Positions[L.Indices[t + 1]] / 100.0, C = L.Positions[L.Indices[t + 2]] / 100.0;
				FVector N = FVector::CrossProduct(Bp - A, C - A);
				const double Area = 0.5 * N.Size();
				if (Area < 4.0) continue;
				N /= 2.0 * Area;
				if (N.Z < 0.0) N = -N;
				if (N.Z < 0.4) continue;
				const FVector Mid = (A + Bp + C) / 3.0;
				const FVector2d M2(Mid.X, Mid.Y);
				const uint32 H = PlaceHash(M2, 0x700Fu);
				const double U = Unit(H);
				if (U >= Bound * Area * O.Density * MaxCluster) continue;
				const double Field = Cluster(M2) * O.Density;
				FSite S;
				if (U >= Bound * Area * Field || !B.Roads.FindNearest(M2, WallReachM, S.Hit)) continue;
				S.Host = N.Z > FlatRoofZ ? EHost::RoofFlat : EHost::RoofPitched;
				S[EInput::Rain] = Rain;
				S[EInput::BuildingAge] = static_cast<float>(0.25 + 0.5 * Die(H, 40));
				const int32 Rule = Choose(S, U, Field, Area, 0.0);
				if (Rule == INDEX_NONE) continue;
				const FRule& R = Tab.Rules[Rule];
				double Wa = Die(H, 41), Wb = Die(H, 42);
				if (Wa + Wb > 1.0) { Wa = 1.0 - Wa; Wb = 1.0 - Wb; }
				const FVector P = A + (Bp - A) * (0.15 + 0.7 * Wa) + (C - A) * (0.15 + 0.7 * Wb) * 0.999;
				// Down the slope, or along an edge on a flat roof.
				FVector Uv = FVector(N.X, N.Y, 0.0).GetSafeNormal();
				if (S.Host == EHost::RoofFlat || Uv.IsNearlyZero()) Uv = (Bp - A).GetSafeNormal();
				Uv = (Uv - N * FVector::DotProduct(Uv, N)).GetSafeNormal();
				FOsdsBrushMark M;
				M.Centre = FVector3f(P); M.U = FVector3f(Uv); M.N = FVector3f(N); M.V = FVector3f(FVector::CrossProduct(N, Uv));
				M.Half = FVector2f(0.5 * Pick(R.Along, Die(H, 1)), 0.5 * Pick(R.Across, Die(H, 2)));
				if (!Inside(FVector2d(P.X, P.Y), M.Half.Size())) continue;
				M.Colour = ColourOf(R, H);
				Keep(M, Rule, S.Host, H);
			}
		}

		void Bridges()
		{
			static const bool bNoDecks = FParse::Param(FCommandLine::Get(), TEXT("OsdsNoBridgeDecks"));
			const bool bWalls = (On >> static_cast<int32>(EFamily::Walls) & 1u) && !bNoDecks;
			const bool bRoad = (On >> static_cast<int32>(EFamily::Road) & 1u) != 0;
			for (int32 r = 0; r < B.Roads.Ribbons.Num(); ++r)
			{
				const FOsdsRibbon& Rb = B.Roads.Ribbons[r];
				if (Rb.bTrack) continue;
				for (int32 k = 0; k + 1 < Rb.St.Num(); ++k)
				{
					const FOsdsRibbonStation& S0 = Rb.St[k];
					const FOsdsRibbonStation& S1 = Rb.St[k + 1];
					if (S0.bBridge != S1.bBridge && bRoad)
					{
						const FOsdsRibbonStation& E = S0.bBridge ? S0 : S1;
						for (const int32 Rule : Tab.Of[static_cast<int32>(EHost::BridgeEnd)])
						{
							const FRule& R = Tab.Rules[Rule];
							const uint32 H = PlaceHash(E.C, 0xB41Du);
							if (Unit(H) >= R.Density * FMath::Min(1.0, O.Density)) continue;
							FOsdsRoadHit X;
							if (!Inside(E.C - E.R * E.HalfW) || !Inside(E.C + E.R * E.HalfW) || B.Roads.FindCarriageway(E.C, X, r, 0.5, MIN_int32, E.HC, 1.5)) continue;
							FOsdsBrushMark M;
							M.Centre = FVector3f(E.C.X, E.C.Y, E.HC);
							M.U = FVector3f(E.R.X, E.R.Y, 0.f); M.V = FVector3f(-E.R.Y, E.R.X, 0.f);
							M.Half = FVector2f(E.HalfW - 0.05, 0.5 * Pick(R.Across, Die(H, 2)));
							M.Colour = ColourOf(R, H);
							Keep(M, Rule, EHost::BridgeEnd, H);
						}
					}
					if (!bWalls || !S0.bBridge || !S1.bBridge) continue;
					for (int32 Edge = -1; Edge <= 1; Edge += 2)
					{
						const FVector2d E0 = S0.C + S0.R * (Edge * S0.HalfW), E1 = S1.C + S1.R * (Edge * S1.HalfW);
						const double Len = FVector2d::Distance(E0, E1);
						const FVector2d Mid = (E0 + E1) * 0.5;
						if (Len < 0.8 || !Inside(Mid, 1.5)) continue;
						const uint32 H = PlaceHash(Mid, 0xBA44u);
						const double Field = Cluster(Mid) * O.Density;
						FSite S;
						S.Host = EHost::Barrier;
						S[EInput::Rain] = Rain; S[EInput::Traffic] = 0.5f;
						const int32 Rule = Choose(S, Unit(H), Field, 0.0, Len);
						if (Rule == INDEX_NONE || !B.Roads.ParapetAt(r, k, Edge)) continue;
						const FRule& R = Tab.Rules[Rule];
						const FVector2d T = (E1 - E0) / Len;
						const FVector In = FVector(-Edge * 0.5 * (S0.R.X + S1.R.X), -Edge * 0.5 * (S0.R.Y + S1.R.Y), 0.0).GetSafeNormal();
						const double Z0 = S0.Height(Edge * S0.HalfW), Z1 = S1.Height(Edge * S1.HalfW), Z = 0.5 * (Z0 + Z1);
						FOsdsBrushMark M;
						const double Cap = 0.5 * Len - 0.05;
						const FVector Along = FVector(T.X, T.Y, (Z1 - Z0) / Len).GetSafeNormal();
						if (R.Lie == ELie::Down)
						{
							const double Hu = FMath::Min(0.5 * Pick(R.Along, Die(H, 1)), 0.5 * AOsdsBridges::ParapetM - 0.02);
							M.Half = FVector2f(Hu, FMath::Min(0.5 * Pick(R.Across, Die(H, 2)), Cap));
							M.U = FVector3f(0.f, 0.f, -1.f); M.V = FVector3f(Along);
							M.Centre = FVector3f(Mid.X, Mid.Y, Z + AOsdsBridges::ParapetM - Hu);
						}
						else
						{
							M.Half = FVector2f(FMath::Min(0.5 * Pick(R.Along, Die(H, 1)), Cap), 0.5 * Pick(R.Across, Die(H, 2)));
							M.U = FVector3f(Along); M.V = FVector3f(0.f, 0.f, 1.f);
							M.Centre = FVector3f(Mid.X, Mid.Y, Z + FMath::Lerp(0.45, 0.7, Die(H, 3)));
						}
						M.N = FVector3f(In);
						M.Centre += FVector3f(In * 0.008);
						M.Colour = ColourOf(R, H);
						Keep(M, Rule, EHost::Barrier, H);
					}
				}
			}
		}

		/** Over a family's cap the marks with the highest die go, the same ones every time. */
		void Cap()
		{
			for (int32 f = 0; f < static_cast<int32>(EFamily::Count); ++f)
			{
				const EFamily Fam = static_cast<EFamily>(f);
				TArray<uint32> Ranks;
				for (const FOsdsBrushMark& M : Out.Marks) if (M.Family == Fam) Ranks.Add(M.Rank);
				if (Ranks.Num() <= Tab.Caps[f]) continue;
				Ranks.Sort();
				const uint32 Last = Ranks[Tab.Caps[f]];
				Out.Marks.RemoveAll([&](const FOsdsBrushMark& M) { return M.Family == Fam && M.Rank >= Last; });
			}
			TArray<uint32> Debris, All;
			for (const FOsdsBrushThing& T : Out.Things) (T.Family == EFamily::Debris ? Debris : All).Add(T.Rank);
			Debris.Sort(); All.Sort();
			const int32 DebrisCap = Tab.Caps[static_cast<int32>(EFamily::Debris)];
			const uint32 LastD = Debris.Num() > DebrisCap ? Debris[DebrisCap] : MAX_uint32, LastA = All.Num() > Tab.StoneCap ? All[Tab.StoneCap] : MAX_uint32;
			Out.Things.RemoveAll([&](const FOsdsBrushThing& T) { return T.Rank >= (T.Family == EFamily::Debris ? LastD : LastA); });
			// Things of one mesh and one distance draw together.
			Out.Things.Sort([](const FOsdsBrushThing& A, const FOsdsBrushThing& C) { return A.Kind != C.Kind ? A.Kind < C.Kind : A.DrawM != C.DrawM ? A.DrawM < C.DrawM : A.Rank < C.Rank; });
			// A bump only where its pothole is drawn.
			Out.Bumps.RemoveAll([&](const FOsdsBrushBump& X)
			{
				return !Out.Marks.ContainsByPredicate([&](const FOsdsBrushMark& M) { return M.Shape == EShape::Pothole && FVector2f::DistSquared(FVector2f(M.Centre.X, M.Centre.Y), X.At) < 1e-6f; });
			});
		}

		// --- cutting the marks out of the surface ---

		static constexpr int32 Grid = 3;
		static constexpr int32 PieceCount = Grid * Grid + 1;

		int32 PieceOf(const FOsdsBrushMark& M) const
		{
			if (M.Family == EFamily::Cliffs) return Grid * Grid;
			return FMath::Clamp(FMath::FloorToInt32(M.Centre.Y / Side * Grid), 0, Grid - 1) * Grid + FMath::Clamp(FMath::FloorToInt32(M.Centre.X / Side * Grid), 0, Grid - 1);
		}

		struct FCorner { FVector P; FVector N; double U, V; };

		static void Emit(FOsdsMeshData& To, const FOsdsBrushMark& M, TConstArrayView<FCorner> Poly, double LiftM)
		{
			const FLinearColor C = M.Colour.ReinterpretAsLinear();
			// UV1.x: shape + 32 x rule + 4096 x family, whole numbers a float holds exactly.
			const FVector2D Id(static_cast<int32>(M.Shape) + 32 * M.Rule + 4096 * static_cast<int32>(M.Family), M.Seed);
			const int32 First = To.Positions.Num();
			for (const FCorner& K : Poly)
			{
				To.Add((K.P + K.N * LiftM) * 100.0, K.N, C, FVector2D(K.U, K.V), Id);
				To.UV2.Add(FVector2D(M.Half.X, M.Half.Y));
			}
			for (int32 k = 2; k < Poly.Num(); ++k) To.Tri(First, First + k - 1, First + k, FVector(M.N));
		}

		static void ClipTo(const FOsdsMeshData& L, int32 t, const FOsdsBrushMark& M, FOsdsMeshData& To)
		{
			const FVector Ce(M.Centre), U(M.U), V(M.V), N(M.N);
			TArray<FCorner, TInlineAllocator<9>> Poly, Next;
			double D0 = 1e9, D1 = -1e9, U0 = 1e9, U1 = -1e9, V0 = 1e9, V1 = -1e9;
			for (int32 k = 0; k < 3; ++k)
			{
				const int32 I = L.Indices[t + k];
				const FVector P = L.Positions[I] / 100.0, R = P - Ce;
				const FCorner K{ P, L.Normals.IsValidIndex(I) ? L.Normals[I] : N, FVector::DotProduct(R, U), FVector::DotProduct(R, V) };
				const double D = FVector::DotProduct(R, N);
				D0 = FMath::Min(D0, D); D1 = FMath::Max(D1, D);
				U0 = FMath::Min(U0, K.U); U1 = FMath::Max(U1, K.U); V0 = FMath::Min(V0, K.V); V1 = FMath::Max(V1, K.V);
				Poly.Add(K);
			}
			const double Hu = M.Half.X, Hv = M.Half.Y;
			if (U0 > Hu || U1 < -Hu || V0 > Hv || V1 < -Hv) return;
			const bool bTerrain = M.Host >= EHost::Cliff;
			const double Deep = bTerrain ? 1.0 + 0.5 * FMath::Max(Hu, Hv) : 0.35;
			if (D0 > Deep || D1 < -Deep) return;
			FVector Tn = FVector::CrossProduct(Poly[1].P - Poly[0].P, Poly[2].P - Poly[0].P);
			if (!Tn.Normalize() || FMath::Abs(FVector::DotProduct(Tn, N)) < (bTerrain ? 0.35 : 0.8)) return;
			for (int32 Plane = 0; Plane < 4 && Poly.Num() > 2; ++Plane)
			{
				auto Dist = [&](const FCorner& K) { return Plane == 0 ? Hu - K.U : Plane == 1 ? Hu + K.U : Plane == 2 ? Hv - K.V : Hv + K.V; };
				Next.Reset();
				for (int32 k = 0; k < Poly.Num(); ++k)
				{
					const FCorner& P0 = Poly[k];
					const FCorner& P1 = Poly[(k + 1) % Poly.Num()];
					const double A = Dist(P0), C = Dist(P1);
					if (A >= 0.0) Next.Add(P0);
					if ((A > 0.0 && C < 0.0) || (A < 0.0 && C > 0.0))
					{
						const double T = A / (A - C);
						Next.Add({ FMath::Lerp(P0.P, P1.P, T), FMath::Lerp(P0.N, P1.N, T).GetSafeNormal(), FMath::Lerp(P0.U, P1.U, T), FMath::Lerp(P0.V, P1.V, T) });
					}
				}
				Swap(Poly, Next);
			}
			// Over the road paint, which lies 6 mm up (OsdsTileBuilder, MarkLiftM); ground and roofs a little more.
			if (Poly.Num() > 2) Emit(To, M, Poly, bTerrain ? 0.02 : 0.008);
		}

		void Cut(TArray<FOsdsMeshData>& Pieces) const
		{
			Pieces.SetNum(PieceCount);
			constexpr EOsdsTileLayer Layers[] = { EOsdsTileLayer::Asphalt, EOsdsTileLayer::Concrete, EOsdsTileLayer::Terrain, EOsdsTileLayer::Building };
			auto LayerOf = [](EHost H)
			{
				switch (H)
				{
				case EHost::Sidewalk: return EOsdsTileLayer::Concrete;
				case EHost::RoofPitched: case EHost::RoofFlat: return EOsdsTileLayer::Building;
				case EHost::Cliff: case EHost::CliffFoot: case EHost::Grass: case EHost::Soil: case EHost::Sand: return EOsdsTileLayer::Terrain;
				default: return EOsdsTileLayer::Asphalt;
				}
			};
			constexpr double BinM = 8.0;
			const int32 NB = FMath::CeilToInt32(Side / BinM) + 1;
			TArray<TArray<int32>> Bins;
			for (const EOsdsTileLayer Layer : Layers)
			{
				Bins.Reset(); Bins.SetNum(NB * NB);
				bool bAny = false;
				for (int32 i = 0; i < Out.Marks.Num(); ++i)
				{
					const FOsdsBrushMark& M = Out.Marks[i];
					if (M.Host == EHost::Wall || M.Host == EHost::Barrier || LayerOf(M.Host) != Layer) continue;
					const double Rx = FMath::Abs(M.U.X) * M.Half.X + FMath::Abs(M.V.X) * M.Half.Y + 0.1, Ry = FMath::Abs(M.U.Y) * M.Half.X + FMath::Abs(M.V.Y) * M.Half.Y + 0.1;
					for (int32 y = FMath::Max(0, FMath::FloorToInt32((M.Centre.Y - Ry) / BinM)); y <= FMath::Min(NB - 1, FMath::FloorToInt32((M.Centre.Y + Ry) / BinM)); ++y)
					for (int32 x = FMath::Max(0, FMath::FloorToInt32((M.Centre.X - Rx) / BinM)); x <= FMath::Min(NB - 1, FMath::FloorToInt32((M.Centre.X + Rx) / BinM)); ++x) { Bins[y * NB + x].Add(i); bAny = true; }
				}
				if (!bAny) continue;
				const FOsdsMeshData& L = B.Layer(Layer);
				const bool bRoofOnly = Layer == EOsdsTileLayer::Building && L.UV1.Num() == L.Positions.Num();
				TArray<int32> Last; Last.Init(INDEX_NONE, Out.Marks.Num());
				for (int32 t = 0; t + 2 < L.Indices.Num(); t += 3)
				{
					const FVector& A = L.Positions[L.Indices[t]];
					const FVector& Bp = L.Positions[L.Indices[t + 1]];
					const FVector& C = L.Positions[L.Indices[t + 2]];
					const int32 X0 = FMath::Max(0, FMath::FloorToInt32(FMath::Min3(A.X, Bp.X, C.X) / (BinM * 100.0))), X1 = FMath::Min(NB - 1, FMath::FloorToInt32(FMath::Max3(A.X, Bp.X, C.X) / (BinM * 100.0)));
					const int32 Y0 = FMath::Max(0, FMath::FloorToInt32(FMath::Min3(A.Y, Bp.Y, C.Y) / (BinM * 100.0))), Y1 = FMath::Min(NB - 1, FMath::FloorToInt32(FMath::Max3(A.Y, Bp.Y, C.Y) / (BinM * 100.0)));
					for (int32 y = Y0; y <= Y1; ++y)
					for (int32 x = X0; x <= X1; ++x)
					for (const int32 i : Bins[y * NB + x])
					{
						if (Last[i] == t) continue;
						Last[i] = t;
						if (bRoofOnly && FMath::RoundToInt32(L.UV1[L.Indices[t]].X) != static_cast<int32>(OsdsSurfaceKind::Roof)) continue;
						ClipTo(L, t, Out.Marks[i], Pieces[PieceOf(Out.Marks[i])]);
					}
				}
			}
			for (const FOsdsBrushMark& M : Out.Marks)
			{
				if (M.Host != EHost::Wall && M.Host != EHost::Barrier) continue;
				const FVector Ce(M.Centre), U = FVector(M.U) * M.Half.X, V = FVector(M.V) * M.Half.Y, N(M.N);
				const FCorner Q[4] = { { Ce - U - V, N, -M.Half.X, -M.Half.Y }, { Ce + U - V, N, M.Half.X, -M.Half.Y }, { Ce + U + V, N, M.Half.X, M.Half.Y }, { Ce - U + V, N, -M.Half.X, M.Half.Y } };
				Emit(Pieces[PieceOf(M)], M, Q, 0.0);
			}
		}

		void Run()
		{
			Surface();
			Walls();
			Roofs();
			Bridges();
			Cap();
			TArray<FOsdsMeshData> Pieces;
			Cut(Pieces);
			for (int32 p = 0; p < Pieces.Num(); ++p)
			{
				FOsdsMeshData& M = Pieces[p];
				if (M.IsEmpty()) continue;
				FOsdsBrushPaint::FPiece& Piece = Out.Pieces.AddDefaulted_GetRef();
				Piece.Triangles = M.NumTriangles();
				// Near marks are gone in the shader by 260 m; a piece is culled by its centre, so its half diagonal on top.
				Piece.CullM = p == Grid * Grid ? static_cast<float>(900.0 + 0.71 * Side) : static_cast<float>(260.0 + 0.71 * Side / Grid);
				Out.Triangles += Piece.Triangles;
				Out.Bytes += M.Positions.Num() * 48ll + M.Indices.Num() * 4ll; // GPU: position 12, tangents 8, three full UVs 24, colour 4
				if (O.bRenderData) Piece.Data = OsdsTileBuilder::MakeRenderData({ &M }, false);
			}
			if (O.OutMeshes) *O.OutMeshes = MoveTemp(Pieces);
			Out.Marks.Shrink(); Out.Things.Shrink(); Out.Bumps.Shrink();
			Out.Bytes += Out.Marks.GetAllocatedSize() + Out.Things.GetAllocatedSize() + Out.Bumps.GetAllocatedSize();
			for (const FOsdsBrushMark& M : Out.Marks) ++Out.PerFamily[static_cast<int32>(M.Family)];
			for (const FOsdsBrushThing& T : Out.Things) ++Out.PerFamily[static_cast<int32>(T.Family)];
		}
	};
}

namespace OsdsBrush
{
	const FRule* FTable::Find(const TCHAR* Id) const { return Rules.FindByPredicate([Id](const FRule& R) { return R.Id == Id; }); }

	bool Parse(const FString& Text, FTable& Out, FString& OutError)
	{
		Out = FTable();
		TSharedPtr<FJsonObject> Root;
		const TSharedPtr<FJsonObject>* Marks = nullptr;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid() || !Root->TryGetObjectField(TEXT("marks"), Marks)) { OutError = TEXT("not a table of marks"); return false; }
		auto Leaf = [](const TSharedPtr<FJsonObject>& O, const TCHAR* Field, double& V)
		{
			const TSharedPtr<FJsonObject>* L = nullptr;
			FString Source;
			return O.IsValid() && O->TryGetObjectField(Field, L) && (*L)->TryGetNumberField(TEXT("value"), V) && (*L)->TryGetStringField(TEXT("source"), Source) && !Source.IsEmpty();
		};
		const TSharedPtr<FJsonObject>* Caps = nullptr;
		const TSharedPtr<FJsonObject>* Cluster = nullptr;
		if (!Root->TryGetObjectField(TEXT("caps_per_tile"), Caps) || !Root->TryGetObjectField(TEXT("cluster_m"), Cluster)) { OutError = TEXT("no caps_per_tile or cluster_m"); return false; }
		if (!Leaf(*Cluster, TEXT("wide"), Out.ClusterWideM) || !Leaf(*Cluster, TEXT("fine"), Out.ClusterFineM) || Out.ClusterFineM < 4.0 || Out.ClusterWideM < 4.0) { OutError = TEXT("cluster_m"); return false; }
		double V = 0.0;
		for (int32 f = 0; f < static_cast<int32>(EFamily::Count); ++f)
		{
			if (!Leaf(*Caps, FamilyIds[f], V)) { OutError = FString::Printf(TEXT("caps_per_tile.%s"), FamilyIds[f]); return false; }
			Out.Caps[f] = static_cast<int32>(V);
		}
		if (!Leaf(*Caps, TEXT("stones"), V)) { OutError = TEXT("caps_per_tile.stones"); return false; }
		Out.StoneCap = static_cast<int32>(V);
		auto Range = [](const TSharedPtr<FJsonObject>& O, const TCHAR* Field, FVector2d& To)
		{
			const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
			if (!O.IsValid() || !O->TryGetArrayField(Field, A) || A->Num() != 2) return false;
			To = FVector2d((*A)[0]->AsNumber(), (*A)[1]->AsNumber());
			return To.X <= To.Y && To.X >= 0.0;
		};
		for (const auto& Pair : (*Marks)->Values)
		{
			const FString Id(Pair.Key);
			auto Bad = [&](const TCHAR* What) { OutError = FString::Printf(TEXT("%s: %s"), *Id, What); return false; };
			const TSharedPtr<FJsonObject> O = Pair.Value->AsObject();
			if (!O.IsValid()) return Bad(TEXT("not a row"));
			FRule R;
			R.Id = Id;
			FString S;
			int32 K = O->TryGetStringField(TEXT("family"), S) ? IndexOf(FamilyIds, S) : INDEX_NONE;
			if (K == INDEX_NONE) return Bad(TEXT("family"));
			R.Family = static_cast<EFamily>(K);
			K = O->TryGetStringField(TEXT("on"), S) ? IndexOf(HostIds, S) : INDEX_NONE;
			if (K == INDEX_NONE) return Bad(TEXT("on"));
			R.On = static_cast<EHost>(K);
			if (O->TryGetStringField(TEXT("mesh"), S))
			{
				R.Thing = S == TEXT("stone") ? EThing::StoneA : S == TEXT("outcrop") ? EThing::OutcropA : S == TEXT("tyre_scrap") ? EThing::TyreScrap : S == TEXT("twig") ? EThing::Twig : S == TEXT("shrub") ? EThing::Shrub : EThing::None;
				if (R.Thing == EThing::None || !O->TryGetNumberField(TEXT("draw_m"), R.DrawM) || R.DrawM <= 0.0) return Bad(TEXT("mesh or draw_m"));
			}
			else
			{
				const FShapeId* Found = O->TryGetStringField(TEXT("shape"), S) ? Algo::FindByPredicate(ShapeIds, [&](const FShapeId& X) { return S == X.Id; }) : nullptr;
				if (!Found) return Bad(TEXT("shape"));
				R.Shape = Found->Shape;
				R.bHostTone = S == TEXT("patch_paint") && O->HasField(TEXT("tone"));
			}
			const TSharedPtr<FJsonObject>* D = nullptr;
			if (!Leaf(O, TEXT("density"), R.Density) || R.Density <= 0.0 || !O->TryGetObjectField(TEXT("density"), D) || !(*D)->TryGetStringField(TEXT("per"), S)) return Bad(TEXT("density {value, source, per}"));
			const bool bLine = S == TEXT("100 m"), bWhole = R.On == EHost::Wall || R.On == EHost::Barrier;
			if (bLine && !bWhole && (!O->TryGetNumberField(TEXT("reach_m"), R.ReachM) || R.ReachM <= 0.0)) return Bad(TEXT("a mark per 100 m needs reach_m"));
			if ((bWhole && !bLine) || (R.On == EHost::BridgeEnd) != (S == TEXT("end")) || (!bLine && S != TEXT("1000 m2") && S != TEXT("end"))) return Bad(TEXT("density per"));
			const TSharedPtr<FJsonObject>* Z = nullptr;
			if (!O->TryGetObjectField(TEXT("size_m"), Z) || !Range(*Z, TEXT("along"), R.Along) || !Range(*Z, TEXT("across"), R.Across) || !(*Z)->TryGetStringField(TEXT("source"), S) || S.IsEmpty()) return Bad(TEXT("size_m {along, across, source}"));
			FVector2d St;
			if (!Range(O, TEXT("strength"), St) || St.Y > 1.0) return Bad(TEXT("strength"));
			R.Strength = FVector2f(St);
			const TArray<TSharedPtr<FJsonValue>>* C = nullptr;
			if (!O->TryGetArrayField(TEXT("colour"), C) || C->Num() != 3) return Bad(TEXT("colour"));
			R.Colour = FLinearColor((*C)[0]->AsNumber(), (*C)[1]->AsNumber(), (*C)[2]->AsNumber());
			const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
			if (!O->TryGetArrayField(TEXT("odds"), A)) return Bad(TEXT("odds"));
			double Most = 1.0;
			for (const TSharedPtr<FJsonValue>& X : *A)
			{
				const TSharedPtr<FJsonObject> F = X->AsObject();
				const TArray<TSharedPtr<FJsonValue>>* P0 = nullptr;
				const TArray<TSharedPtr<FJsonValue>>* P1 = nullptr;
				K = F.IsValid() && F->TryGetStringField(TEXT("if"), S) ? IndexOf(InputIds, S) : INDEX_NONE;
				if (K == INDEX_NONE || !F->TryGetArrayField(TEXT("from"), P0) || !F->TryGetArrayField(TEXT("to"), P1) || P0->Num() != 2 || P1->Num() != 2) return Bad(TEXT("odds {if, from, to}"));
				FOdds& Od = R.Odds.AddDefaulted_GetRef();
				Od.If = static_cast<EInput>(K);
				Od.X0 = (*P0)[0]->AsNumber(); Od.Y0 = (*P0)[1]->AsNumber(); Od.X1 = (*P1)[0]->AsNumber(); Od.Y1 = (*P1)[1]->AsNumber();
				if (Od.X1 <= Od.X0 || Od.Y0 < 0.f || Od.Y1 < 0.f) return Bad(TEXT("odds run from a smaller input to a larger"));
				Most *= FMath::Max(Od.Y0, Od.Y1);
			}
			R.MaxOdds = FMath::Min(Most, MaxOdds);
			if (!O->TryGetArrayField(TEXT("never"), A)) return Bad(TEXT("never"));
			for (const TSharedPtr<FJsonValue>& X : *A) { K = IndexOf(NeverIds, X->AsString()); if (K == INDEX_NONE) return Bad(TEXT("never")); R.Never |= static_cast<uint8>(1u << K); }
			K = O->TryGetStringField(TEXT("at"), S) ? IndexOf(AtIds, S) : INDEX_NONE;
			if (K == INDEX_NONE) return Bad(TEXT("at"));
			R.At = static_cast<EAt>(K);
			K = O->TryGetStringField(TEXT("lie"), S) ? IndexOf(LieIds, S) : INDEX_NONE;
			if (K == INDEX_NONE) return Bad(TEXT("lie"));
			R.Lie = static_cast<ELie>(K);
			O->TryGetBoolField(TEXT("distress"), R.bDistress);
			if (O->TryGetArrayField(TEXT("walls"), A))
			{
				R.Walls = 0;
				for (const TSharedPtr<FJsonValue>& X : *A) { K = IndexOf(WallIds, X->AsString()); if (K == INDEX_NONE) return Bad(TEXT("walls")); R.Walls |= static_cast<uint8>(1u << K); }
			}
			const TSharedPtr<FJsonObject>* Dm = nullptr;
			if (R.Shape == EShape::Pothole && R.Thing == EThing::None && (!O->TryGetObjectField(TEXT("depth_mm"), Dm) || !Range(*Dm, TEXT("value"), R.DepthMm) || R.DepthMm.Y > 50.0)) return Bad(TEXT("depth_mm, at most 50"));
			FVector2d N;
			if (Range(O, TEXT("count"), N)) R.Count = FIntPoint(static_cast<int32>(N.X), static_cast<int32>(N.Y));
			O->TryGetNumberField(TEXT("spread_m"), R.SpreadM);
			const int32 Index = Out.Rules.Add(R);
			Out.Of[static_cast<int32>(R.On)].Add(Index);
		}
		return Out.Rules.Num() > 0;
	}

	const FTable& Table()
	{
		static const FTable Loaded = []()
		{
			FTable T;
			const FString Path = FPaths::Combine(FPaths::ProjectDir(), TEXT("data"), TEXT("knowledge"), TEXT("brush.json"));
			FString Text, Error = TEXT("cannot be read");
			if (!FFileHelper::LoadFileToString(Text, *Path) || !Parse(Text, T, Error))
			{
				UE_LOG(LogOsdsBrush, Error, TEXT("%s: %s. Nothing is painted."), *Path, *Error);
				T = FTable();
			}
			return T;
		}();
		return Loaded;
	}

	double ClusterAt(double CellX, double CellY, const FTable& T)
	{
		constexpr double CellM = 4.0; // about, at these latitudes
		const double N = 0.65 * ValueNoise(CellX * CellM / T.ClusterWideM, CellY * CellM / T.ClusterWideM, 0xC1u)
			+ 0.35 * ValueNoise(CellX * CellM / T.ClusterFineM, CellY * CellM / T.ClusterFineM, 0xC2u);
		return MaxCluster * FMath::SmoothStep(0.40, 0.84, N);
	}

	float FreezeOf(uint8 K, double LatDeg)
	{
		// Beck class numbers: 1-3 tropical, 4 and 6 hot dry, 5 and 7 cold dry, 8-10 Mediterranean, 11-16 temperate, 17-28 continental, 29-30 polar.
		if (K >= 17) return 1.f;
		if (K == 5 || K == 7) return 0.7f;
		if (K == 0 || (K >= 11 && K <= 16)) return static_cast<float>(FMath::GetMappedRangeValueClamped(FVector2d(33.0, 41.0), FVector2d(0.05, 0.75), FMath::Abs(LatDeg)));
		if (K >= 8) return 0.1f;
		return 0.f;
	}

	uint32 Families()
	{
		if (CVarBrush.GetValueOnAnyThread() == 0) return 0;
		return (CVarRoad.GetValueOnAnyThread() != 0 ? 1u : 0u) | (CVarWalls.GetValueOnAnyThread() != 0 ? 2u : 0u) | (CVarRoofs.GetValueOnAnyThread() != 0 ? 4u : 0u)
			| (CVarCliffs.GetValueOnAnyThread() != 0 ? 8u : 0u) | (CVarGround.GetValueOnAnyThread() != 0 ? 16u : 0u) | (CVarDebris.GetValueOnAnyThread() != 0 ? 32u : 0u);
	}
	double Density() { return FMath::Clamp(CVarDensity.GetValueOnAnyThread(), 0.f, 4.f); }
	bool BumpsOn() { return CVarBumps.GetValueOnAnyThread() != 0 && (Families() & 1u) != 0; }
	bool ReplacesRoadLayer() { return (Families() & 1u) != 0; }
	bool ReplacesWallLayer() { return (Families() & 2u) != 0; }

	void Paint(FOsdsTileBuild& Build, const FPaintOptions& Options)
	{
		const double Start = FPlatformTime::Seconds();
		Build.Brush.Reset();
		if (Build.TileSizeM > 0.0 && Build.TerrainN > 0 && Options.Families != 0 && Options.Density > 0.0 && Table().Rules.Num() > 0)
		{
			TSharedRef<FOsdsBrushPaint, ESPMode::ThreadSafe> Painted = MakeShared<FOsdsBrushPaint, ESPMode::ThreadSafe>();
			FPainter(Build, Options, *Painted).Run();
			Painted->Ms = (FPlatformTime::Seconds() - Start) * 1000.0;
			Build.Brush = Painted;
			UE_LOG(LogOsdsBrush, Display, TEXT("Tile %d_%d: %d marks, %d things (road %d, walls %d, roofs %d, cliffs %d, ground %d, debris %d), %d potholes, %d triangles in %d pieces, %.0f KB, %.1f ms, %d of %d cells looked at"),
				Build.Tile.X, Build.Tile.Y, Painted->Marks.Num(), Painted->Things.Num(), Painted->PerFamily[0], Painted->PerFamily[1], Painted->PerFamily[2], Painted->PerFamily[3], Painted->PerFamily[4], Painted->PerFamily[5],
				Painted->Bumps.Num(), Painted->Triangles, Painted->Pieces.Num(), Painted->Bytes / 1024.0, Painted->Ms, Painted->Looked, Cells * Cells);
		}
		Build.BrushWalls.Empty();
	}

	double DipM(const TArray<FOsdsBrushBump>& Bumps, const FVector2d& P)
	{
		double Dip = 0.0;
		for (const FOsdsBrushBump& X : Bumps)
		{
			const double D2 = FVector2d::DistSquared(FVector2d(X.At), P);
			if (D2 < static_cast<double>(X.Radius) * X.Radius) Dip = FMath::Max(Dip, X.Depth * (1.0 - FMath::SmoothStep(0.25, 1.0, FMath::Sqrt(D2) / X.Radius)));
		}
		return Dip;
	}
}
