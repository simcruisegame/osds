// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "OsdsRealWater.generated.h"

struct FOsdsMeshData;
struct FOsdsTileBuild;
struct FOsdsTileData;
class AOsdsWorldTile;
class UMaterialInterface;
class UMaterialInstanceDynamic;

/**
 * Water you can see into (osds.World.RealWater): lakes, ponds, rivers and the sea, drawn with the engine's single layer
 * water instead of one opaque painted sheet.
 *
 * The sheet itself, its level and the bed (0.6 m under it) stay what the tile builder made: the car's drag and the wheels do
 * not change. The map says nothing about depth, so the water only LOOKS deeper away from the shore: it takes up more light
 * per metre there (LookDepthM). The distance to the shore is measured to the water polygons themselves, which every tile of
 * one map piece shares, so both sides of a tile border get the same water.
 *
 * It is a mesh of its own: the engine runs its water passes only while a water mesh is in view.
 */
namespace OsdsRealWater
{
	/** The switch, and the material is there (a package without the saved copy draws the old water). Any thread. */
	OSDS_API bool IsOn();

	/** The map's polygons reach 1/16 of a tile past a map piece's edge: farther shores are unknown on one side of it, so nobody asks. */
	inline constexpr double ReachM = 32.0;
	/** The bed the tile builder makes, under the water's level (m). */
	inline constexpr double BedM = 0.6;

	/** The water at the corners of Cells x Cells squares over a tile, row by row from the north-west. */
	struct OSDS_API FSurvey
	{
		int32 Cells = 0;
		/** To the nearest shore (m): positive on water, negative on land, at most ReachM either way. */
		TArray<float> ShoreM;
		/** Shares of sea (R), river (G) and pond (B); what is left is lake. Mixed over about 25 m where two kinds meet. */
		TArray<FLinearColor> Kind;
		/** The way the wind has over the water (m): OpenM where the map cut the water off. */
		TArray<float> FetchM;
	};
	OSDS_API FSurvey Survey(const FOsdsTileData& Data, double SideM, int32 Cells);
	/** Only the distance to the shore, over N x N squares and up to MaxM: for the wet ground. */
	OSDS_API TArray<float> ShoreDistance(const FOsdsTileData& Data, double SideM, int32 N, double MaxM);

	/** Water the map piece cuts off is at least this wide (estimate); the sea's waves come from its own data. */
	inline constexpr double OpenM = 1500.0;

	/** The sheet of the tile's WaterLevels: UV0 (shore, fetch), colour the kinds. Corners are shared. */
	OSDS_API void BuildMesh(const FOsdsTileBuild& Build, const FSurvey& Survey, FOsdsMeshData& Out);

	/** The ground's vertex alpha at a distance to the shore: 1 dry, down to 0.5 at the water's edge, 0 under water. */
	OSDS_API float GroundAlpha(double ShoreM, bool bUnderWater);

	// The shader's sums, for the tests.
	/** How deep the water looks (m) at a distance from the shore: a lake's bank falls 1 in 8, the sea's 1 in 20 (estimates). */
	OSDS_API double LookDepthM(double ShoreM, double SeaShare);
	/** The significant height (m) wind makes over a fetch: 0.0016 U^2/g (gF/U^2)^0.5 (JONSWAP, Hasselmann 1973), fully grown 0.22 U^2/g. */
	OSDS_API double WaveHeightM(double WindMs, double FetchM);
	/** The longest strong waves (m) of that wind and fetch (JONSWAP peak frequency 22 (g^2 / U F)^(1/3)). */
	OSDS_API double PeakLengthM(double WindMs, double FetchM);
	/** How much of the open wind reaches water that wide: banks and trees shelter a pond (estimate). */
	OSDS_API double Shelter(double FetchM);

	/**
	 * The air temperature (C) at and under which still water here carries ice this month, or NoIce. Only the cold climates
	 * (Koeppen D and E) in their ice months: Minnesota's lakes in January, never Miami's (estimates).
	 */
	inline constexpr double NoIce = -200.0;
	OSDS_API double IceBelowC(uint8 Koppen, int32 Month, double LatDeg);
	/** How clear the sea is (Secchi depth, m): 8 in the warm south, 3 elsewhere (estimates). */
	OSDS_API double SeaSecchiM(double LatDeg);

	/** The material as built or saved. */
	OSDS_API UMaterialInterface* Material();
	OSDS_API const TCHAR* MaterialPath();
	/** Make or load the material before the first tile is built (game thread). */
	void Warm();
	/** What a tile's place decides, once (game thread). */
	void SetPlace(UMaterialInstanceDynamic& Water, const FOsdsTileBuild& Build);
}

/** Gives the water of the standing tiles today's wind, waves, rain and frost, and the rings a car makes in it. */
UCLASS()
class OSDS_API UOsdsRealWater : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	/** A tile just got its water: it starts with the weather that is on already. */
	void Feed(UMaterialInstanceDynamic& Water) const;

	static constexpr int32 TrailPoints = 8;

private:
	void TakeWeather(float DeltaTime);
	void TakeTrail(float DeltaTime);

	struct FNow
	{
		FLinearColor Wind = FLinearColor(1.f, 0.f, 3.f, 0.f);  // the way it blows (x east, y south), m/s, rain 0..1
		FLinearColor Sea = FLinearColor(1.f, 0.f, 0.3f, 8.f);  // the way the swell runs, its height (m), its length (m)
		float SeaLevelCm = 0.f, AirC = 20.f, Calm = 1.f, Waves = 12.f;
		bool operator==(const FNow&) const = default;
	};
	FNow Now, Sent;
	bool bStarted = false;
	/** The directions the waves turn to. They turn while the water is calm: turning them under way would make every wave jump. */
	FVector2f WindTo = FVector2f(1.f, 0.f), SeaTo = FVector2f(1.f, 0.f);

	struct FPoint { FVector2d LocalM; float Age = 0.f, Strength = 0.f; };
	/** Where a car went through the water, in metres of the tile it was on. */
	TArray<FPoint> Trail;
	TWeakObjectPtr<AOsdsWorldTile> TrailTile;
	int32 NextPoint = 0;
	bool bTrailShown = false;
	double SinceS = 0.0;
};
