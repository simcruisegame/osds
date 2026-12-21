// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

struct FOsdsRoadPad;
struct FOsdsTileBuild;
struct FOsdsTileData;
struct FOsdsAerialImage;
class UStaticMesh;

/**
 * Grass you can see blades of (the Owner, 2026-12-13: "why is it flat and not more blades of grass or dirt ...
 * grass like tall fescue, field grass, mountain ridges"). Every tile build bakes a grass map from what it already
 * knows: the ground mask's vegetation, sand, paths and water (the aerial photograph and the land cover), the tile
 * scan's classes where there is one (short grass, tall grass, dry grass, shrub, rock), the ground's slope, how
 * built-up a spot is, and the place's climate and season (Koppen class, cured and dormant shares, OsdsClimate).
 * AOsdsGrassField grows real blade tufts from the map round the camera (Ghost of Tsushima's method, GDC 2021:
 * geometry blades near the player, thinner and wider with distance, nothing beyond the ring).
 * Nothing is placed by hand: it works at any place in the US.
 */
namespace OsdsGrass
{
	enum class EKind : uint8
	{
		None = 0,
		/** Mown lawn by houses and in towns: 5-10 cm, dense. */
		Lawn = 1,
		/** Pasture, hay and road verge: tall fescue and mixed field grass, 0.35-0.9 m. */
		Field = 2,
		/** The same grass cured in a dry season or a dry climate: straw coloured. */
		Cured = 3,
		/** Bunchgrass of arid land and steep ridges: sparse clumps with bare dirt between. */
		Bunch = 4,
		Count = 5
	};

	/** What one kind looks like and how much of it grows. Sources per value in OsdsGrass.cpp. */
	struct FKindSpec
	{
		float HeightMinM = 0.f, HeightMaxM = 0.f;
		/** Tufts a square metre where the cover is full, at the camera. */
		float TuftsPerM2 = 0.f;
		/** How far from the camera the kind is grown (metres). */
		float RadiusM = 0.f;
		/** Linear albedo, green and cured. */
		FLinearColor Green, Cured;
	};
	OSDS_API const FKindSpec& Spec(EKind Kind);

	/** One map cell's facts. */
	struct FCellIn
	{
		float Veg = 0.f, Sand = 0.f, Paved = 0.f, Water = 0.f;
		/** Rise over run of the ground. */
		float Slope = 0.f;
		/** OsdsScan::EClass of the cell, 0 when there is no scan. */
		uint8 ScanClass = 0;
		/** A building within about 25 m: a yard or a town lot, mown. */
		bool bBuiltUp = false;
		/** Koppen B (desert or steppe). */
		bool bArid = false;
		/** The place's cured share now (OsdsClimate::GrassDry). */
		float GrassDry = 0.f;
	};
	/** The kind that grows there and its cover (0-1). */
	OSDS_API EKind Classify(const FCellIn& In, float& OutCover);

	/** The map: MapSize^2 cells over the tile, north-west origin, y south. R kind, G cover 0-255, B 254 near a rural shoulder, 255 at other road edges. */
	inline constexpr int32 MapSize = 512;
	/**
	 * Wild grass on ground the map has no land cover for, 0-1: the ground shader's herb (OsdsWorldResources GroundCode),
	 * so blades stand where the ground is painted as grass. Photo is the photograph's linear colour there, null without
	 * one. WildShare is OsdsClimate::WildGrassShare x WildGrassBuiltFactor. Keep the two equal.
	 */
	OSDS_API float WildCover(const FLinearColor* Photo, float Bare, float WildShare);

	/**
	 * Grass grows in patches, not as evenly scattered pins: the share of full growth (0-1) at a spot (metres on the
	 * world grid) where the map says Cover. Thin cover is a few dense patches with ground between them; the mean over
	 * a field stays close to Cover.
	 */
	OSDS_API float PatchShare(float Cover, const FVector2d& WorldM);
	/**
	 * A tuft's colour on the ground it stands on: the kind's own colour pulled toward the photograph's hue and
	 * brightness there, so blades and ground are one lawn and not dark pins on pale paint.
	 */
	OSDS_API FLinearColor ToneToGround(const FLinearColor& Kind, const FLinearColor& Photo);

	/**
	 * Keeps grass off paved turnarounds (FOsdsRoadPad: cul-de-sacs and small loops), which are not ribbons: cells well
	 * inside lose their cover, cells round the edge are checked blade by blade (B 255). MarginM: how far a tuft can reach.
	 */
	OSDS_API void MarkRoadPads(TArray<FColor>& Map, double CellM, double MarginM, const TArray<FOsdsRoadPad>& Pads);

	/** Turns bare or sandy land cover round a race track into turf in B.Mask, where summers are green (worker thread; before the mask's mips). */
	OSDS_API void TurfTrackGrounds(FOsdsTileBuild& B, double TileSizeM);

	/** Bakes B.GrassMap (worker thread; after the mask is final). Photo: the tile's zoom-14 photograph, may be null. */
	/** Sharp: the tile's own ground photograph (OsdsGroundSkin, 0.3-0.6 m a pixel) when there is one: the blades take their tone from it. */
	OSDS_API void BuildMap(const FOsdsTileData& Data, FOsdsTileBuild& B, double TileSizeM, const FOsdsAerialImage* Photo = nullptr, const FOsdsAerialImage* Sharp = nullptr);

	/** One tuft of blades (local cm, foot at the origin, 1 m tall, about 0.3 m across), built once. */
	OSDS_API UStaticMesh* TuftMesh(EKind Kind);

	/**
	 * Real plants (data/art/plants/grass-cards.png, from Poly Haven scans, CC0; lab/grass-cards): four versions each of
	 * field grass, cured grass, bunchgrass and weeds with flowers, on three crossed cards. CardCell picks a clump's
	 * cell (row x 4 + version) from what grows there; Cure is its dry share, Roll and Pick are random in 0-1.
	 */
	OSDS_API int32 CardCell(EKind Kind, float Cure, float Roll, float Pick);
	/** Crossed cards as tall as the kind's tuft: UV x = card number + across, y = foot to tip. Null for lawn (blades). */
	OSDS_API UStaticMesh* CardMesh(EKind Kind);

	/** Furthest tip of a crossed card at full distance spread and wind bend, in metres. */
	inline float CardClearanceM(float WidthScale, float HeightM)
	{
		// Half width and root offset in CardMesh, spread and bend caps in the grass vertex shader.
		return FMath::Sqrt(0.40f * 0.40f + 0.05f * 0.05f) * WidthScale * 2.4f + 0.33f * HeightM;
	}
}
