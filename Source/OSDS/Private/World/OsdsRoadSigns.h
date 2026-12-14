// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

namespace OsdsTileDetail { struct FContext; }
struct FOsdsMeshData;
struct FOsdsRibbon;

/**
 * US road signs on a tile (Props layer), by the Manual on Uniform Traffic Control Devices
 * (MUTCD; its sign designs are US public domain). Values read from the Texas MUTCD 2025
 * (which carries the federal 11th edition's text for these sections), Chapter 2C:
 *
 *   Speed Limit (R2-1)        the mapped maxspeed of the road's cell, else the class default
 *   Curve / Turn (W1-2, W1-1) before a curve whose advisory speed is 10 mph or more under the
 *                             limit; a Turn sign at 30 mph advisory or less (2C.07)
 *   Reverse (W1-4, W1-3)      two opposite curves less than 600 ft apart (2C.07)
 *   Winding Road (W1-5)       three or more curves each less than 600 ft apart (2C.07)
 *   Advisory Speed (W13-1P)   under the warning sign from a 10 mph difference (Table 2C-4 C)
 *   Chevrons (W1-8)           round the outside of a curve from a 20 mph difference (Table 2C-4 B)
 *   Street name (D3-1)        green blades on a stop sign's post
 *
 * Everything is a rule over the tile's ribbons and its context record, so it works at any
 * US place. A sign stands on the driver's right, faces the approaching traffic, and never
 * stands in a carriageway, a building or water. Letters and numbers are drawn as strokes
 * (upper case only).
 */
namespace OsdsRoadSigns
{
	/**
	 * The advisory speed of a curve (mph, a multiple of 5, 10 to 80): the highest speed whose
	 * side friction demand V^2 / (15 R) - e stays within the ball-bank criteria of MUTCD 2C.59
	 * (16 degrees to 20 mph, 14 degrees at 25-30, 12 degrees from 35), taken as 0.28, 0.24 and
	 * 0.21 g (estimate: the usual conversion of ball-bank degrees to lateral acceleration).
	 */
	int32 AdvisoryMph(double RadiusM, double Superelevation);

	/** The limit where none is mapped (mph). Built-up values as the traffic model's; rural values are (estimate): state statutory limits differ. */
	int32 DefaultLimitMph(const FString& Class, bool bBuiltUp);
	/** The posted limit (mph, to 5): the mapped maxspeed when there is one, else the default. */
	int32 LimitMph(int32 MappedKph, const FString& Class, bool bBuiltUp);

	/**
	 * How far before a curve its warning sign stands (m): MUTCD Table 2C-3 Condition B, by its
	 * own footnote 4 (2.5 s reaction, 10 ft/s2 deceleration, less 250 ft legibility), to 25 ft,
	 * at least 100 ft.
	 */
	double AdvanceM(int32 LimitMph, int32 AdvisoryMph);

	/** Chevron spacing on a curve by its advisory speed (m): MUTCD Table 2C-5, 40 to 200 ft. */
	double ChevronSpacingM(int32 AdvisoryMph);

	struct FCurveDevices
	{
		bool bSign = false;
		bool bPlaque = false;
		bool bChevrons = false;
		bool bTurn = false;      // W1-1 / W1-3 instead of W1-2 / W1-4
	};
	/** What a curve gets (MUTCD 2C.06, Table 2C-4): nothing at a limit of 20 mph or less or on built-up local streets. */
	FCurveDevices DevicesFor(const FString& Class, bool bBuiltUp, int32 LimitMph, int32 AdvisoryMph);

	/** A street name as a blade's legend: upper case, the suffix and a leading direction abbreviated (USPS Publication 28), at most 16 characters. */
	FString BladeText(const FString& Name);

	struct FCurve
	{
		double S0 = 0.0;         // stations of the curve's ends
		double S1 = 0.0;
		double RadiusM = 0.0;    // its sharpest 20 m
		double TurnRad = 0.0;    // + turns right travelling +S
		double Superelevation = 0.0;
		int32 AdvisoryMph = 0;
	};
	/** The curves of a ribbon in station order: runs under 400 m radius that turn 12 degrees or more. */
	void FindCurves(const FOsdsRibbon& Ribbon, TArray<FCurve>& Out);

	enum class ESymbol : uint8 { Curve, Turn, ReverseCurve, ReverseTurn, Winding };

	/** R2-1 on a post at BaseM (tile m): its bottom MountM above EdgeZM, WidthM wide (24 in on conventional roads), facing Facing. */
	void AddSpeedLimit(FOsdsMeshData& Props, const FVector2d& BaseM, double GroundZM, double EdgeZM, double MountM, const FVector2d& Facing, int32 Mph, double WidthM);
	/** A 30 in W1 diamond, with a W13-1P plaque under it when PlaqueMph > 0. */
	void AddWarning(FOsdsMeshData& Props, const FVector2d& BaseM, double GroundZM, double EdgeZM, double MountM, const FVector2d& Facing, ESymbol Symbol, bool bRight, int32 PlaqueMph);
	/** An 18 x 24 in W1-8, its bottom 4 ft above EdgeZM; two faces back to back on a two-way road. */
	void AddChevron(FOsdsMeshData& Props, const FVector2d& BaseM, double GroundZM, double EdgeZM, const FVector2d& Facing, bool bRight, bool bTwoSided);
	/** Two D3-1 blades on a post top (tile m): each along the street it names, lettered on both faces. */
	void AddStreetBlades(FOsdsMeshData& Props, const FVector2d& PostM, double TopZM, const FString& Own, const FVector2d& OwnDir, const FString& Cross, const FVector2d& CrossDir);

	struct FStats
	{
		int32 SpeedLimits = 0;
		int32 Warnings = 0;
		int32 Chevrons = 0;
		int32 Refused = 0;       // spots in a carriageway, a building, water or off the tile
	};
	/** Speed limit, curve warning and chevron signs of the tile (osds.World.RoadSigns 0: none). */
	void Build(const OsdsTileDetail::FContext& Context, FStats* OutStats = nullptr);
}
