// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsLapClock.h"
#include "Gameplay/OsdsLapTimer.h"
#include "Gameplay/OsdsStartBox.h"
#include "Gameplay/OsdsRacingLine.h"
#include "Fonts/SlateFontInfo.h"
#include "Gameplay/OsdsMapLabels.h"
#include "Gameplay/OsdsUiTheme.h"
#include "World/OsdsRoadNetwork.h"

class AOsdsHUD;
struct FOsdsTileBuild;
class UCanvas;
class UWorld;
class UOsdsRouteSubsystem;
struct FCanvasUVTri;
class AOsdsWorldStreamer;

/**
 * The 2.0.2 HUD (docs/ui/ui-spec.md, mockup 5), drawn on the HUD's canvas:
 * speed, gear and rev bar at the bottom left; with a route, the guide-sign
 * turn panel at the top, magenta chevrons on the road in the driven lane, an
 * arrow board at the next turn and the course on a round map that turns with
 * the car. osds.Hud.Look 0 brings the earlier HUD back.
 */
class FOsdsDriveHud
{
public:
	static bool IsEnabled();

	/**
	 * The round map: only while the GPS has a route (the default), or always
	 * (osds.Hud.MapAlways, remembered as hud_map_always). In the driver's seat it
	 * sits at 75 % in the top-left corner, over the A-pillar and the sky, clear of the dash and the mirror.
	 */
	static bool IsMapAlways();
	static void SetMapAlways(bool bAlways, bool bRemember = true);

	/**
	 * The turn helpers at a race track (osds.Lap.Helpers, remembered as track_helpers; -OsdsHelpers=N):
	 * 0 none (the default), 1 the next-corner card, 2 the card and the racing line on the road.
	 */
	static int32 GetTrackHelpers();
	static void SetTrackHelpers(int32 Level, bool bRemember = true);
	/** The racing line of the track the car is at (invalid away from tracks or with the helpers off). */
	const FOsdsRacingLine& GetTrackLine() const { return TrackLine; }

	/** The tyre card's text sizes (px at 1080p): the temperature, and everything else on the card. */
	static constexpr float TyreTempPx = 30.f;
	static constexpr float TyreTextPx = 26.f;
	/** A tyre's state as a word beside its temperature (the colour says the same): COLD, OK or HOT. */
	static const TCHAR* TyreStateWord(double Grip, double TreadC, double BestC);
	/** The racing line's band for the braking a point asks for, as a share of the car's brakes: 0 go, 1 ease off, 2 brake. */
	static int32 TrackLineBand(double Need) { return Need >= 0.75 ? 2 : Need >= 0.35 ? 1 : 0; }
	/** That braking: the share of the road left (m) this car needs to slow from its speed to the plan's there, with its own
	 *  brakes and downforce at each speed on the way down, as the plan has it. */
	static double TrackLineNeed(const FOsdsLineCar& Car, double SpeedMps, double PlanMps, double RoadM)
	{
		return SpeedMps > PlanMps ? Car.StopDistance(SpeedMps, PlanMps) / FMath::Max(RoadM, 1.0) : 0.0;
	}
	/**
	 * Is the line's quad that starts at this line point drawn? The brake band is dashed (every other 4 m
	 * step, fixed on the road) and the ease-off band has one gap in four, so the three bands differ by
	 * shape and not only by red, amber and green.
	 */
	static bool TrackLineQuadDrawn(int32 Band, int32 LinePoint) { return Band == 2 ? (LinePoint & 1) == 0 : Band == 1 ? (LinePoint & 3) != 3 : true; }
	/** The brake band's dashes are this much wider than the line, so they read as bars across the car's path. */
	static constexpr double TrackLineBrakeWiden = 2.0;

	/** The paint material of the racing line and the start box: lit, its colour the "Colour" parameter. One shared copy, made or
	 *  loaded on the first call (UOsdsWorldResources::Initialise, before the drive starts); null if the packaged copy is missing. */
	static class UMaterialInterface* LinePaintMaterial();

	void Draw(AOsdsHUD& Hud, float DeltaTimeS);

	/** What the map's names cost (gather, layout and drawing), for the review frames and the log. */
	struct FMapLabelStats
	{
		double SumMs = 0.0;
		double MaxMs = 0.0;
		int32 Frames = 0;
		int32 Labels = 0;
		int32 Candidates = 0;
		void Reset() { *this = FMapLabelStats(); }
		double AverageMs() const { return Frames > 0 ? SumMs / Frames : 0.0; }
	};
	const FMapLabelStats& GetMapLabelStats() const { return LabelStats; }
	FMapLabelStats& EditMapLabelStats() { return LabelStats; }
	/** The labels placed on the map in the last frame (tests and captures read them). */
	const TArray<OsdsMapLabels::FPlaced>& GetPlacedLabels() const { return Placed; }
	/** Lap timing on the race track the car is at (no gate away from tracks). */
	const FOsdsLapTimer& GetLapTimer() const { return LapTimer; }
	/**
	 * The start box of the track the car is at, as a ground point and the racing direction (Restart puts the car
	 * there). False away from tracks, before the box is placed, or when its ground is not built.
	 */
	bool GetStartBoxPose(const UWorld* World, FVector& OutGroundCm, FRotator& OutHeading) const;
	/** Drops the lap that runs (a restart): the clock starts again at the next crossing of the line. */
	/** Restart put the car in the start box: the lap that ran is dropped and the box waits for the car to leave it. */
	void AbandonLap() { LapTimer.AbandonLap(); StartBox.Disarm(); }
	/** The road the HUD shows now (empty when none). */
	const OsdsMapLabels::FRoadHere& GetRoadHere() const { return RoadNow; }

	/** What the clocks at the place read (AOsdsEnvironment::GetLocalTime); without a sky, UTC and the longitude's zone. */
	static FDateTime LocalTime(const UWorld* World, double Lon);
	/** The ground the lap ghost stands on, up to 80 m under From: the first thing hit that is not a car (traffic, parked, driven). */
	static bool GhostGround(const UWorld& World, const FVector& From, const struct FCollisionQueryParams& Ignore, struct FHitResult& Out);

private:
	/** A road station near the car, in world metres. */
	struct FStation
	{
		FOsdsRibbonStation St;
		FVector2D C = FVector2D::ZeroVector;
		double TileZCm = 0.0;
	};

	void DrawSpeed(AOsdsHUD& Hud, float Alpha);

	// The text fit check (osds.Hud.FitCheck 1): each frame it keeps the boxes and the text drawn,
	// and the next frame logs once each text that goes out of its box or on another text or shape.
	struct FFitRect
	{
		FBox2D Box;
		FString Text;
	};
	void NoteFit(const FBox2D& Box, const FString& Text);
	void CheckFit();
	TArray<FFitRect> FitRects;
	TSet<FString> FitLogged;
	bool bFitPaused = false;
	void DrawTurnSign(const UOsdsRouteSubsystem& Gps);
	void DrawArrival(const FString& Text);
	void DrawStatus(const FString& Text, float Y);
	void DrawMessage(const FString& Text, float Y);
	void DrawRoundMap(AOsdsHUD& Hud, const UOsdsRouteSubsystem* Gps, float Alpha);
	void DrawRoadGuides(AOsdsHUD& Hud, const UOsdsRouteSubsystem& Gps);
	/** Picks the race track the car is at (its start/finish line within LapTrackReachM) and feeds the lap timer. */
	void UpdateLapTimer(AOsdsHUD& Hud);
	/** The ghost: this car's best lap here, replayed as a see-through car at the running lap's time. */
	void UpdateLapGhost(UWorld* World, const struct FOsdsWorldFrame& Frame, const class APawn* Car);
	/** One line at the top right while at a track: the running lap, the last and the best. Returns the card's bottom (0 when none). */
	float DrawLapTimer(AOsdsHUD& Hud);
	/** The four tyres' tread temperature and pressure (and a hot brake) under the lap card: at a track, or always with osds.Hud.Tyres 1. */
	void DrawTyres(AOsdsHUD& Hud, float Top);
	/** Builds the racing line when the track or the car changes, finds the car on it and the road height under it ahead. */
	void UpdateTrackLine(AOsdsHUD& Hud);
	/** The racing line on the road ahead, coloured by the braking it asks for at the car's speed (cleared when not bVisible). */
	void DrawTrackLine(AOsdsHUD& Hud, bool bVisible);
	/** The next corner at the top centre: its number and direction, where to brake and the speed to carry. */
	void DrawCornerCard(AOsdsHUD& Hud);
	/** LinePaintMaterial, or the tiles' road paint without it. */
	static class UMaterialInterface* LinePaintBase(class UOsdsWorldResources* Resources);
	/** The start box of the track the car is at: lays its paint when the car is near, and opens the track menu when the car stops in it. */
	void UpdateStartBox(AOsdsHUD& Hud, float DeltaS);
	void LayStartBox(AOsdsHUD& Hud, const FVector2d& CentreM, const FVector2d& Dir, const FVector2d& Right);
	/** The beacon over the start box: a column of light into the sky, seen from across the track. */
	void UpdateStartBeam(AOsdsHUD& Hud, const FVector& CentreCm, bool bShow);
	/** The start box's marker over the road (its name and the distance), and what a stop does while the car rolls in it. */
	void DrawStartBox(AOsdsHUD& Hud);
	/** The ring that fills while Recover (View, R) is held toward a restart (Fraction 0 to 1; nothing at 0). */
	void DrawRestartHold(float Fraction);
	/** On a race track now (on its surface, or a lap running): the track's telemetry shows. Within reach of a track on a public road is not that. */
	bool IsOnTrackNow() const { return LapTimer.HasTrackGate() && (bLapOnTrack || LapTimer.IsTiming()); }
	/** A race: the place, the lap and the gaps under the lap card; returns its bottom (Top when no race). */
	float DrawRaceCard(AOsdsHUD& Hud, float Top);
	/** A race's start lights at the top centre and, for a while after the flag, the results. */
	void DrawRaceCentre(AOsdsHUD& Hud);
	/** A small flag on the race card (1 white, 2 chequered). */
	void DrawRaceFlag(int32 Kind, float X, float Y, float W, float H);
	/** The name (and route number) of the road the car is on: a large plate above the speed card. */
	void DrawRoadName(AOsdsHUD& Hud);
	/** Street, route and place names on the round map, heading up, none touching. */
	void DrawMapLabels(const AOsdsWorldStreamer& Stream, const FIntPoint& Here, const OsdsMapLabels::FView& View, int32 Zoom, float Alpha);
	void DrawRotatedLabel(const OsdsMapLabels::FPlaced& Label, float Alpha);
	/** The co-driver's card: X is its left edge (bLeft) or its right edge; Edge is its bottom, or its top when bFromTop. */
	void DrawPlaceCard(AOsdsHUD& Hud, float X, float Edge, bool bFromTop, bool bLeft);
	/** The camera is in the driver's seat (the dash and its instruments are on screen). */
	static bool IsCockpitView(const AOsdsHUD& Hud);
	void GatherStations(AOsdsHUD& Hud, const FVector2D& CarM);
	/** World height (cm) of the road surface at a point in world metres, from the nearest ribbon station. */
	bool RoadHeightCm(const FVector2D& PointM, double& OutZCm) const;

	// Canvas helpers in pixels at 1080p (scaled to the canvas).
	float P(float Px) const { return Px * Scale; }
	void Rect(float X, float Y, float W, float H, const FLinearColor& Color);
	/** A widget's panel: smoked aluminium with a milled edge (bMetal: solid aluminium, for a plate with dark text). */
	void Panel(float X, float Y, float W, float H, float R, float Alpha = 1.f, bool bMetal = false);
	void RoundRect(float X, float Y, float W, float H, float R, const FLinearColor& Color);
	void Disc(const FVector2D& C, float R, const FLinearColor& Color, int32 Segments = 40);
	void Line(const FVector2D& A, const FVector2D& B, const FLinearColor& Color, float Thickness);
	void Strokes(const TArray<TArray<FVector2D>>& In, const FVector2D& Origin, float Size, const FLinearColor& Color, float Thickness);
	void Quad(const FVector2D& A, const FVector2D& B, const FVector2D& C, const FVector2D& D, const FLinearColor& Color);
	FVector2D Measure(const FString& Text, OsdsTheme::EWeight Weight, float Px) const;
	/** The size TextAt draws with bTabular: every digit as wide as a 0 (a 1 alone is much narrower). */
	FVector2D MeasureTabular(const FString& Text, OsdsTheme::EWeight Weight, float Px) const;
	/** The text, shortened with an ellipsis when it is wider than MaxW (pixels on the canvas). */
	FString FitText(const FString& Text, OsdsTheme::EWeight Weight, float Px, float MaxW) const;
	/**
	 * Text at X, Y (top); Align 0 left, 1 centre, 2 right. Digits get one width when bTabular.
	 * Drawn at its real point size (the canvas rasterises a runtime font at the font info's
	 * size, not at the item's scale) on whole pixels, with a hard 2 px shadow.
	 */
	float TextAt(const FString& Text, OsdsTheme::EWeight Weight, float Px, float X, float Y, const FLinearColor& Color, int32 Align = 0, bool bTabular = false, bool bShadow = true);

	UCanvas* Canvas = nullptr;
	float Scale = 1.f;
	double Clock = 0.0;
	TArray<FStation> Stations;
	double StationsTime = -100.0;
	FVector2D StationsAt = FVector2D::ZeroVector;
	float SmoothLateral = 0.f;
	float RouteAlpha = 0.f;
	/** This frame: the width the map holds in a top corner (the turn sign keeps clear of it on both sides). */
	float TopCornerReserveX = 0.f;
	/** The lap card's left edge this frame (0: no lap card): from the driver's seat the race card sits beside it, not under it. */
	float LapCardLeftX = 0.f;

	// Names on the map: the anchors of each built tile (made once), what was shown last frame, the cost.
	struct FLabelTile
	{
		const FOsdsTileBuild* Build = nullptr;
		int32 Ribbons = 0;
		TArray<OsdsMapLabels::FCandidate> Candidates;
	};
	/** By tile: a rebuilt tile (even at the same address) shows by its ribbon count and is made again. */
	TMap<FIntPoint, FLabelTile> LabelCache;
	TArray<OsdsMapLabels::FCandidate> LabelCandidates;
	TArray<OsdsMapLabels::FPlaced> Placed;
	OsdsMapLabels::FLayoutState LabelState;
	TMap<FString, FVector2D> LabelSizes;
	float LabelSizesScale = 0.f;
	FMapLabelStats LabelStats;

	// The road under the car, looked up ten times a second and held for a moment where there is none.
	OsdsMapLabels::FRoadHere RoadNow;
	double RoadLookedAt = -100.0;
	double RoadSeenAt = -100.0;

	// Lap timing: the gate of the track the car is at, checked once a second.
	FOsdsLapTimer LapTimer;
	double LapTrackCheckedAt = -100.0;
	double LapSurfaceCheckedAt = -100.0;
	/** A famous road whose route is on: its start and finish lines as the gate. True while the car is on a timed road. */
	bool UpdateRoadGate(const UWorld* World, double Lon, double Lat);
	bool bLapOnTrack = true;
	bool bLapWasOnTrack = true;
	TWeakObjectPtr<class AActor> LapGhost;
	FString LapGhostCarId;
	/** A car whose ghost could not be built (not tried again). */
	FString LapGhostFailed;
	double LapGhostLiftCm = 0.0;
	double LapGhostZ = 0.0;
	TWeakObjectPtr<const APawn> LapPawn;
	/** The car the timer's reference and sector bests are for (the lap book's key with the track). */
	FString LapCarId;
	/** The planned lap the medals are measured against here (s), 0 for none (OsdsMedals). */
	double LapMedalLineS = 0.0;
	/** The lap's clock: physics steps, not game time (OsdsLapClock.h). */
	FOsdsLapClock LapClock;
	TArray<FOsdsStepPose> LapPoses;
	/** The world's origin tile when the clock was last fed: a change is a move of the world the clock is told of. */
	FIntPoint LapOriginTile = FIntPoint(MAX_int32, MAX_int32);
	double LapMessageUntil = 0.0;
	FString LapMessage;

	// The turn helpers: the racing line of the track and car (key "track|car"), its points in the world.
	// The start box behind the line (OsdsDriveHudStartBox.cpp).
	FOsdsStartBox StartBox;
	FString StartBoxKey;
	TWeakObjectPtr<class AActor> StartBoxActor;
	TWeakObjectPtr<class UProceduralMeshComponent> StartBoxMesh;
	/** The box's centre in the world (cm; the road's height once the paint is laid). */
	FVector StartBoxCentreCm = FVector::ZeroVector;
	bool bStartBoxLaid = false;
	bool bInStartBox = false;
	/** The box's centre and the racing direction there, in the lap timer's local metres (east, north of the line). */
	FVector2d StartBoxCentreM = FVector2d::ZeroVector;
	FVector2d StartBoxDir = FVector2d(0.0, 1.0);
	bool bStartBoxMissLogged = false;
	double StartBoxTriedAt = -100.0;
	double StartBoxAskedAt = 0.0;
	bool bStartBoxWarned = false;
	/** The car's distance to the box's centre (m), < 0 with no box. */
	double StartBoxDistM = -1.0;
	// The beacon (OsdsDriveHudStartBox.cpp): its holder, its mesh, and the ground under it (world cm, re-found each second).
	TWeakObjectPtr<class AActor> StartBeamActor;
	TWeakObjectPtr<class UProceduralMeshComponent> StartBeamMesh;
	double StartBeamGroundZ = 0.0;
	bool bStartBeamGround = false;
	double StartBeamTriedAt = -100.0;

	FOsdsRacingLine TrackLine;
	FOsdsLineCar TrackLineCar;
	FString TrackLineKey;
	TArray<FVector> TrackLineCm;
	/** Where the line's first point was in the world when TrackLineCm was laid (the world origin moves: OsdsWorldStreamer rebases it every 2 km). */
	FVector2d TrackLineOriginLonLat = FVector2d::ZeroVector;
	FVector TrackLineOriginCm = FVector::ZeroVector;
	/** The road's normal under each line point (traced with TrackLineCm). */
	TArray<FVector> TrackLineUp;
	/** The line on the road: a thin strip of road paint (lit, under the cars and the car's own body). */
	TWeakObjectPtr<class AActor> TrackLineActor;
	TWeakObjectPtr<class UProceduralMeshComponent> TrackLineMesh;
	int32 TrackLineMeshPoints = 0;
	double TrackLineTracedAt = -100.0;
	int32 TrackLineTracedFrom = INDEX_NONE;
	int32 TrackLineHint = INDEX_NONE;
	/** This frame: the car's nearest line point (none away from the line), its distance along it and its speed. */
	int32 TrackLineAt = INDEX_NONE;
	double TrackLineS = 0.0;
	double TrackLineSpeedMps = 0.0;
	/** The line's dashes' batch in the world's persistent line batcher. */
};

/** Overpass as runtime UFonts for the canvas (FCanvasTextItem does not draw Slate composite fonts here). */
class UFont;
namespace OsdsHudFonts
{
	UFont* Get(OsdsTheme::EWeight Weight);
}
