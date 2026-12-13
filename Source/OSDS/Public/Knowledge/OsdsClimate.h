// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * Köppen-Geiger climate class at a place, from the bundled global class grid
 * data/climate/koppen-1991-2020.png: Beck et al. (2023), "High-resolution (1 km)
 * Köppen-Geiger maps for 1901-2099 based on constrained CMIP6 projections",
 * Scientific Data 10, 724, doi:10.6084/m9.figshare.21789074, CC BY 4.0. The 1 km
 * 1991-2020 map is cut down by majority class (land cells only) to the grid in the
 * file (lab/koppen/make_grid.py); one 8-bit grey pixel per cell, the value is
 * Beck's class number (1 Af ... 30 EF, 0 sea or no data). Row 0 is 90 N, column 0
 * is 180 W. When the file is missing every query answers 0 and callers keep the
 * old latitude band.
 *
 * Thread-safe: the grid is decoded once (on the first query, on whichever thread
 * asks) into run lengths per row (about 2 MB for the whole world).
 */
namespace OsdsClimate
{
	/** Beck's class number at a point (0 when unknown). A sea cell takes the nearest land class within 3 cells. */
	OSDS_API uint8 KoppenAt(double LatDeg, double LonDeg);

	/** "Af", "Cfa" ... for a class number, empty for 0 or out of range. */
	OSDS_API const TCHAR* KoppenCode(uint8 Class);

	/** The class number of "Cfa" (0 when unknown). */
	OSDS_API uint8 KoppenFromCode(const FString& Code);

	/**
	 * The place-graph climate fact of a class: Af/Am/Aw climate:tropical, B* climate:arid,
	 * Cs* climate:mediterranean, Cfa/Cwa climate:humid_subtropical, Cfb/Cfc/Cwb/Cwc
	 * climate:oceanic, Dxa/Dxb climate:humid_continental, Dxc/Dxd climate:subarctic,
	 * ET/EF climate:polar. NAME_None for 0.
	 */
	OSDS_API FName ClimateFact(uint8 Class);

	/** The old rough band (|lat| < 23.5 tropical, < 35 humid subtropical, < 55 humid continental, else subarctic). */
	OSDS_API FName LatitudeBandFact(double LatDeg);

	/** True when the grid file was found and decoded. */
	OSDS_API bool HasGrid();
	OSDS_API FString GridPath();
	/** Where the class comes from, for "why" strings and the data-sources page. */
	OSDS_API const TCHAR* Source();

	/** For tests: decode a grid from PNG bytes instead of the file (replaces the loaded one). */
	OSDS_API bool LoadGridForTest(const TArray<uint8>& Png);
	/** For tests: forget the test grid; the next query loads the file again. */
	OSDS_API void ResetGrid();

	/**
	 * The season at a place and month (1-12): season:winter/spring/summer/autumn outside the
	 * tropics (flipped in the south); for tropical classes season:wet or season:dry (Af wet
	 * all year; Am/Aw wet May-October north of the equator, November-April south).
	 */
	OSDS_API FName Season(uint8 Class, FName ClimateFallback, double LatDeg, int32 Month);

	/**
	 * Share of dry, dormant grass (0 green ... 1 straw) for a class and month: the grass
	 * field material's GrassDry. Estimates from the seasonal cycle of each class (warm-season
	 * lawns of Cfa go dormant tan in winter; Cs dries in summer; deserts stay dry).
	 */
	OSDS_API float GrassDry(uint8 Class, FName ClimateFallback, double LatDeg, int32 Month);

	/**
	 * Share of the grass colour that is dormant straw in a cold winter, 0..1: GrassDry above 0.25,
	 * all from 0.65 (both estimates), for the humid temperate and continental classes (Cw, Cf and
	 * D: class 11 to 28). 0 for the tropics, the arid and Mediterranean classes (dry seasons) and
	 * the polar ones: there the aerial photograph already shows the dry grass, and the green left
	 * in it is irrigated or evergreen. The shaders take it as the material scalar Dormant.
	 */
	OSDS_API float DormantShare(uint8 Class, FName ClimateFallback, double LatDeg, int32 Month);

	/**
	 * Share of unmapped natural ground (no land cover in the map, not rock or gravel in the photograph)
	 * that is wild grass, 0..1: the ground shader's WildGrass. Grassland and grassy hills cover most
	 * unbuilt land outside the deserts; the hot and cold deserts (BW) are mostly bare between shrubs,
	 * steppe (BS) partly. Estimates from the land-cover mix of each climate (no table yet; for #178).
	 */
	OSDS_API float WildGrassShare(uint8 Class, FName ClimateFallback);

	/**
	 * How much of WildGrassShare holds where the tile is built up, 0..1, from its building density:
	 * unmapped ground between houses and shops is yards, lots and sidewalks, not wild grass. 1 up to
	 * 50 buildings a km2 (farms, ranches, a race track's paddock), 0 from 300 (suburbs; estimates).
	 */
	OSDS_API float WildGrassBuiltFactor(int32 Buildings, double TileSizeM);

	/**
	 * Share of wild (unwatered) grass that is cured straw this month, 0..1: the ground shader's
	 * WildCured, which leads the photograph's own green (taken in another season). Wild grass cures
	 * later and greens later than a watered lawn (GrassDry): California's annual grasses dry in May and
	 * June and stay gold until the first autumn rains germinate them, green by January (UC ANR,
	 * California annual grassland phenology; monthly values are estimates). Other climates use GrassDry.
	 */
	OSDS_API float WildCuredShare(uint8 Class, FName ClimateFallback, double LatDeg, int32 Month);

	/** The same line from a GrassDry value, for the -OsdsGrassDry override. */
	OSDS_API float DormantShareOfDry(float GrassDry);

	/**
	 * Share of deciduous broadleaf trees bare of leaves at a place and month (0 in leaf, 1 bare),
	 * by Köppen class family (generative-realism loop 2). Estimates after the USA National
	 * Phenology Network leaf-out and leaf-fall maps and MODIS land-surface phenology; the trees
	 * draw their twig look above 0.5.
	 */
	OSDS_API float LeafOffShare(uint8 Class, FName ClimateFallback, double LatDeg, int32 Month);

	/**
	 * Multiplier on the green grass class colour for a dormant share. At 1 it gives straw of
	 * linear albedo (0.19, 0.155, 0.105), weathered and greyer than fresh straw (luminance 0.159,
	 * 2.1 times the green class colour's): an estimate inside dry-grass visible reflectance of
	 * about 0.1-0.25 (USGS Spectral Library, dry grass). The shaders turn green seen in a summer
	 * photograph to the same hue at 1.6 times the photograph's luminance, capped at 0.16.
	 * For #178: data/knowledge/materials.json has no dormant grass yet; this value belongs there.
	 */
	OSDS_API FLinearColor DormantGrassTint(float Dormant);
}
