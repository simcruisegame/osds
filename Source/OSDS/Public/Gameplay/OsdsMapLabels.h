// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

struct FOsdsTileBuild;
class FOsdsRoadNetwork;

/**
 * Names on the round map (issue #172): street names along their roads, route numbers in
 * plates, town and neighbourhood names. Pure, so the headless tests drive it.
 *
 * Two steps. BuildTileCandidates runs once per built tile: it finds, along every named
 * ribbon, anchors in world space where a label can lie straight on the road (and how long
 * that straight run is). Layout runs every frame: it projects the anchors into the heading-up
 * map, keeps the ones that fit, and places them biggest first with no two labels touching, no
 * label over the car, none cut by the rim, and fewer the wider the map (zoom 0 is closest).
 */
namespace OsdsMapLabels
{
	enum class EKind : uint8 { Place, Route, Street };

	/** One spot where a label can lie, in the tile's metres (tile-local until the caller adds the tile origin). */
	struct FCandidate
	{
		FString Text;
		EKind Kind = EKind::Street;
		/** Bigger is placed first within its kind: a place's inverted rank, a road's class rank. */
		int32 Rank = 0;
		FVector2D CentreM = FVector2D::ZeroVector;
		/** The road's direction in world space (radians; the label lies along it). Places: 0. */
		double RoadAngle = 0.0;
		/** The length (m) of road that stays straight round the anchor; places: unlimited. */
		double RunM = 0.0;
		/** The road also has a route number: its name waits for the close zoom steps. */
		bool bHasRef = false;
		/** The same spot every build (tile, ribbon, anchor): the layout keeps the label it showed. */
		uint64 Id = 0;
	};

	/** What the map shows this frame. */
	struct FView
	{
		FVector2D CarM = FVector2D::ZeroVector;
		/** The car's forward and right in world metres (unit vectors). */
		FVector2D Forward = FVector2D(1.0, 0.0);
		FVector2D Right = FVector2D(0.0, 1.0);
		/** Screen point of the car and of the map's middle, the disc radius, pixels per metre. */
		FVector2D CarAt = FVector2D::ZeroVector;
		FVector2D Centre = FVector2D::ZeroVector;
		double Radius = 100.0;
		double PxPerM = 1.0;
		/** The car's arrow: no label may cover it. */
		double CarKeepClearPx = 26.0;
		/** Other marks on the map (the north marker): spots (screen) with a radius that no label may cover. */
		TArray<TPair<FVector2D, double>> KeepClear;
		FVector2D ToScreen(const FVector2D& WorldM) const
		{
			const FVector2D D = WorldM - CarM;
			return CarAt + FVector2D(FVector2D::DotProduct(D, Right), -FVector2D::DotProduct(D, Forward)) * PxPerM;
		}
	};

	struct FPlaced
	{
		FString Text;
		EKind Kind = EKind::Street;
		FVector2D Centre = FVector2D::ZeroVector;
		/** Screen rotation (degrees, clockwise), in -90..90: never upside down. */
		float AngleDeg = 0.f;
		/** The label's plate, unrotated: text plus its padding. */
		FVector2D Size = FVector2D::ZeroVector;
		uint64 Id = 0;
	};

	/** What the zoom step allows (0 closest .. 4 widest). */
	struct FZoomRule
	{
		int32 MaxPlaces = 2;
		int32 MaxRoutes = 3;
		int32 MaxStreets = 5;
		/** Streets below this class rank stay off the map (ClassRank: 7 motorway .. 2 residential). */
		int32 MinStreetRank = 0;
		/** Streets that have a route number show it instead of the name from this zoom step on. */
		int32 NameYieldsToRefFrom = 2;
	};
	OSDS_API FZoomRule RuleForZoom(int32 Zoom);

	/** Label plate size in pixels for a text of that kind (the caller measures with its font). */
	using FMeasure = TFunctionRef<FVector2D(const FString& Text, EKind Kind)>;

	/** What Layout remembers between frames, so labels stay where they were instead of jumping to the next anchor. */
	struct FLayoutState
	{
		/** Text -> the anchor chosen last frame. */
		TMap<FString, uint64> Chosen;
	};

	/** Anchors for every named ribbon, route number and place of one tile build; CentreM is tile-local. */
	OSDS_API void BuildTileCandidates(const FOsdsTileBuild& Build, FIntPoint Tile, TArray<FCandidate>& Out);

	/** Where the labels go. Candidates are in world metres. */
	OSDS_API void Layout(const TArray<FCandidate>& Candidates, const FView& View, int32 Zoom, FMeasure Measure, FLayoutState& State, TArray<FPlaced>& Out);

	/** Whether two placed labels' plates touch (rotated rectangles, Gap pixels apart at least). */
	OSDS_API bool Overlap(const FPlaced& A, const FPlaced& B, double Gap = 0.0);
	/** Whether a placed label lies wholly inside the disc. */
	OSDS_API bool InsideDisc(const FPlaced& L, const FVector2D& Centre, double Radius);

	/** "Washington Street" -> "Washington St": the map's short form. The HUD keeps the full name. */
	OSDS_API FString Abbreviate(const FString& Street);

	/** The road the car is on. */
	struct FRoadHere
	{
		FString Name;
		/** The route number ("I-95"), empty when the road has none. */
		FString Ref;
		/** Distance from the road's edge (m); 0 on the carriageway. */
		double OffM = 0.0;
		/** On a race track's racing surface (not its pit lane). */
		bool bOnTrack = false;
		bool IsValid() const { return !Name.IsEmpty() || !Ref.IsEmpty(); }
	};
	struct FRoadSource
	{
		const FOsdsRoadNetwork* Roads = nullptr;
		FVector2D OriginM = FVector2D::ZeroVector;
	};
	/** One ribbon near the car. */
	struct FRoadTouch
	{
		FString Name;
		FString Ref;
		/** Distance from its edge (m); on it, 0 or a few centimetres (in a curve FOsdsRoadHit::Along is not quite 0). */
		double OffM = 0.0;
		/** The car is on it. Not the same as OffM == 0: see OffM. */
		bool bUnder = false;
		/** The car points along it. */
		bool bAlong = false;
		bool bTrack = false;
		bool bPit = false;
	};
	/**
	 * The ribbon the car is on. One under the car beats one beside it, named or not; a racing surface under the car
	 * beats the pit lane or access road it overlaps. False when there is none, or it is an unnamed road; an unnamed
	 * racing surface is true (NameOnTrack names it).
	 */
	OSDS_API bool PickRoadHere(const TArray<FRoadTouch>& Touches, FRoadHere& Out);
	/** On a racing surface: the track's city and state (data/tracks) in place of the map's way name ("Speedway", or none).
	 *  Beside it, a pit lane's own name stays unless it holds the venue's. */
	OSDS_API void NameOnTrack(double Lon, double Lat, FRoadHere& InOut);
	/** The nearest carriageway within a few metres of the car (the one it points along wins at a junction). */
	OSDS_API bool FindRoadHere(const TArray<FRoadSource>& Sources, const FVector2D& CarM, const FVector2D& Forward, FRoadHere& Out);
}
