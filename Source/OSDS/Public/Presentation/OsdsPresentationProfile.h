// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Audio/OsdsEngineVoice.h"
#include "Presentation/OsdsWheelBuilder.h"
#include "Presentation/OsdsCarMaterialRoles.h"
#include "Presentation/OsdsCarUpright.h"

/** A box (vehicle frame: X forward, Y right, Z up, metres) whose wholly contained parts are badges. */
struct FOsdsBadgeArea
{
	FString Note;
	/** Only parts of this author material, or any material when empty. */
	FString Material;
	bool bHasBox = false;
	FBox Box = FBox(ForceInit);
};

/**
 * A box (vehicle frame, metres) whose wholly contained parts take another
 * role: for models that draw several kinds of surface with one texture-atlas
 * material (a tail-lamp lens inside the body's atlas cannot light otherwise).
 */
struct FOsdsRoleArea
{
	FString Note;
	/** Only parts of this author material, or any material when empty. */
	FString Material;
	EOsdsCarMaterialRole Role = EOsdsCarMaterialRole::Authored;
	FBox Box = FBox(ForceInit);
};

/**
 * Mesh islands that make up a car's steering wheel: every connected part (welded at 0.5 mm) made
 * only of these author materials and lying wholly inside the box (vehicle frame, metres).
 */
struct FOsdsWheelIslands
{
	TArray<FString> Materials;
	FBox Box = FBox(ForceInit);
};

/** The finish a car's paint role is given. Colours are linear. */
struct FOsdsPaintFinish
{
	FString Name = TEXT("Paint");
	FLinearColor BaseColor = FLinearColor(0.3f, 0.3f, 0.3f);
	/** 0 solid colour .. 1 strongly metallic base coat. */
	float Metallic = 0.f;
	/** Base-coat roughness under the clear coat. */
	float BaseRoughness = 0.4f;
	/** Visibility of the metallic/mica flakes, 0..1. */
	float Flake = 0.f;
	float ClearCoatRoughness = 0.03f;
	/** Orange-peel strength of the clear coat, 0..1. */
	float OrangePeel = 0.35f;
	FString Source;
};

/**
 * Per-car presentation data read from Content/Vehicles/CarPresentation.json:
 * which downloaded model the car uses, how its author materials map to
 * material roles, its paint, badge areas and steering-wheel ratio. Physics
 * data stays in data/cars/<id>.json; this file holds only how the car looks.
 */
/** A dashboard clock drawn over the model's display texture (OsdsCarClock). */
struct FOsdsClockSpec
{
	/** Author material name of the display that carries the painted time. */
	FString Material;
	/** The digits' box in the texture: u0, v0, u1, v1 (0..1, v down). */
	FVector4 Box = FVector4(0.0, 0.0, 1.0, 1.0);
	/** A texture point of plain LCD background. */
	FVector2D Clear = FVector2D(0.5, 0.5);
	/** The mesh shows the texture upside down. */
	bool bFlipV = false;
	/**
	 * A radio display sharing the texture on its wrapped copy (V below 0): the FM station
	 * it is tuned to, MHz (0: the copy shows the clock too).
	 */
	double RadioMHz = 0.0;
};

/**
 * A digital instrument screen (the C8's cluster): the model's painted picture with the live speed in
 * digits and the tachometer's lit arc drawn over it by a material (no per-frame drawing). Positions
 * are texture pixels as the screen reads (v up when bFlipV), angles clockwise from 12 o'clock.
 */
struct FOsdsScreenSpec
{
	FString Material;
	FVector2D TextureSize = FVector2D(1024.0, 512.0);
	bool bFlipV = false;
	/** The tachometer: centre, the lit band's inner and outer radius, the angle of 0 r/min and degrees per 1000 r/min. */
	FVector2D TachCentre = FVector2D::ZeroVector;
	FVector2D TachBand = FVector2D(0.0, 0.0);
	double TachStartDeg = -135.0;
	double TachDegPerThousand = 37.5;
	/** The painted (static) lit arc to erase first, from TachStartDeg to this angle. */
	double TachPaintedEndDeg = -90.0;
	/** The speed digits' box: x0, y0, x1, y1. */
	FVector4 SpeedBox = FVector4(0.0, 0.0, 0.0, 0.0);
	/** An untextured display with speed and unit only. The default retains the authored cluster. */
	bool bSpeedOnly = false;
	/** Set: the speed is in the player's unit, named in this box. Not set: mph, as the picture says. */
	FVector4 SpeedUnitBox = FVector4(0.0, 0.0, 0.0, 0.0);
	bool HasUnit() const { return SpeedUnitBox.Z > SpeedUnitBox.X; }
	/** A straight tachometer in place of the arc: the bar's box from 0 r/min (left) to TachBarRpm (right). Its box and the speed's are left empty in the picture. */
	FVector4 TachBar = FVector4(0.0, 0.0, 0.0, 0.0);
	double TachBarRpm = 0.0;
	bool HasTachBar() const { return TachBarRpm > 0.0; }
	/** With a straight tachometer: the box of the gear in use (R, N, 1 to 8); not set: none. */
	FVector4 GearBox = FVector4(0.0, 0.0, 0.0, 0.0);
	/** Nits of the screen's own light. */
	double Backlight = 120.0;
};

/**
 * A dashboard dial drawn live over the model's own (whose needle is part of the dash mesh): a face
 * with ticks, numerals and a needle at the car's value, just in front of the model's dial hub.
 * Centre, normal, radius and offset in the vehicle frame (Godot axes: x right, y up, z rearward; metres), as a steering-wheel rim is given.
 */
struct FOsdsDialSpec
{
	/** speed_mph, speed_kmh, rpm, boost_psi, oil_temp_c, volts, fuel_psi; 0 to 1 of the scale: coolant, fuel, oil_pressure. */
	FString Quantity;
	FVector Centre = FVector::ZeroVector;
	/** Toward the driver. */
	FVector Normal = FVector(0, 0, 1);
	/** The face's radius, m. */
	double Radius = 0.05;
	/** Where the face is drawn along the normal from the centre (the model's hub), m. */
	double Offset = 0.0015;
	/** Scale: the value at the start and the end of the sweep. */
	double MinValue = 0.0;
	double MaxValue = 1.0;
	/** Needle sweep: start angle clockwise from 12 o'clock as the driver sees it, and its span, degrees. */
	double StartDeg = -135.0;
	double SweepDeg = 270.0;
	/** Ticks: major every MajorStep (labelled, divided by LabelDivisor), MinorPerMajor between. */
	double MajorStep = 1.0;
	int32 MinorPerMajor = 1;
	double LabelDivisor = 1.0;
	/** Red from this value (0 = none). */
	double RedFrom = 0.0;
	/** Words at the ends instead of numerals (C/H, E/F, L/H), and a caption under the hub. */
	FString StartLabel;
	FString EndLabel;
	FString Caption;
	/** Draw a face over the model's dial (its own needle is welded in); false keeps the model's face and adds only the needle. */
	bool bFace = true;
	/** The model material its own (fixed) needle is made of: the rig removes that needle (parts of it touching the hub). */
	FString HideModelNeedle;
	/** Above 0: a straight (ribbon) scale this long (m) across the dial's face, the needle a bar that slides along it; Radius is then half the face's height. */
	double LengthM = 0.0;
	bool IsLinear() const { return LengthM > 0.0; }
};
struct FOsdsCarPresentationProfile
{
	FString CarId;
	/** glTF path relative to the project directory. */
	FString ModelPath;
	FString Credit;
	/** Set when the model faces backwards relative to geometric wheel discovery. */
	TOptional<bool> bFlip;
	/** The model file's side that is up ("up": "+y", "+z", ...). Unset: the rig finds it from the wheels. */
	TOptional<OsdsCarUpright::ESide> Up;
	bool bRelabelWheels = false;
	/**
	 * The wheels are welded to the body in one mesh (a car made by an AI model maker): measure each tyre from the
	 * model's own outline and cut it out triangle by triangle, where other models are cut by connected parts.
	 */
	bool bCutWheels = false;
	/** Scale the model across the car so its track matches the car data (within 10 %). */
	bool bFitTrack = true;
	/** Find and remove maker emblems on the nose, tail and wheel centres by shape and place. */
	bool bAutoBadges = true;
	/** Steering-wheel turns per road-wheel turn (the maker's overall ratio). */
	double SteeringRatio = 15.0;
	FString SteeringRatioSource;
	FOsdsPaintFinish Paint;
	/** Author material name (exact) -> role. */
	TMap<FString, EOsdsCarMaterialRole> Roles;
	/** Per-role base colour overrides (linear), e.g. cloth or interior plastic shade. */
	TMap<EOsdsCarMaterialRole, FLinearColor> RoleTints;
	TArray<FOsdsBadgeArea> BadgeAreas;
	TArray<FOsdsRoleArea> RoleAreas;
	/** Extra case-insensitive regex applied to surface labels to hide them. */
	FString HidePattern;

	/**
	 * For a car that only parks (no driving data in data/cars): the dimensions the model
	 * is fitted to (metres), from the maker's specifications.
	 */
	struct FParkedDimensions
	{
		double WheelbaseM = 0.0, FrontTrackM = 0.0, RearTrackM = 0.0, TyreRadiusM = 0.0, TyreWidthM = 0.0;
		FString Source;
	};
	TOptional<FParkedDimensions> Parked;

	/**
	 * The engine's voice ("engine_sound"): its layout (inline four, V6, cross-plane V8 with
	 * the bank of each firing event in firing order, 0 the nearer pipe; or electric), tone,
	 * turbo, motor and recorded loops (FOsdsEngineVoiceSpec).
	 */
	struct FEngineSound
	{
		FOsdsEngineVoiceSpec Voice;
		TArray<int32> BankOfEvent;
		double NearGain = 1.0;
		double FarGain = 0.62;
		/** Engine (intake) to the driver's ear, m: 2 for a front engine ahead of the dash; a mid engine
		 *  behind the seats is nearer and its intake louder in the cabin (inverse distance). */
		double CabinEngineDistanceM = 2.0;
		FString Source;
	};
	TOptional<FEngineSound> EngineSound;

	/** Set when the model's dashboard has a clock to drive. */
	TOptional<FOsdsClockSpec> Clock;
	/** A digital instrument screen with live speed and tachometer. */
	TOptional<FOsdsScreenSpec> Screen;

	/** Dials drawn live over the model's (speedometer, tachometer, gauges). */
	TArray<FOsdsDialSpec> Dials;

	/** Steering-wheel override: node-name substring, explicit rim (vehicle frame, metres) or none. */
	FString SteeringWheelNode;
	bool bSteeringWheelNone = false;
	bool bHasSteeringWheelRim = false;
	FVector SteeringWheelCentreM = FVector::ZeroVector;
	/** Column axis toward the driver. */
	FVector SteeringWheelAxis = FVector(-1, 0, 0);
	double SteeringWheelRadiusM = 0.19;
	/** A yoke (flat top and bottom), not a round rim: half width, half height and corner cut of its outline, m. Unset for round wheels. */
	TOptional<FVector> SteeringWheelYokeM;
	/**
	 * The wheel itself (rim, spokes, hub, horn pad). With this or SteeringWheelNode, exactly those
	 * triangles turn; with neither, the rig guesses them from a disc around the rim.
	 */
	TArray<FOsdsWheelIslands> SteeringWheelParts;

	/**
	 * Parts the model lacks, drawn from simple shapes (an owner's roll bar, wing): a tube
	 * between two points, or a box at a centre, in the vehicle frame (X forward, Y right,
	 * Z up, metres, origin midway between the axles on the ground).
	 */
	struct FAddon
	{
		FString Name;
		bool bBox = false;
		FVector FromM = FVector::ZeroVector;
		FVector ToM = FVector::ZeroVector;
		double RadiusM = 0.02;
		FVector CentreM = FVector::ZeroVector;
		FVector SizeM = FVector(0.1);
		/** Box rotation about the car's Y axis, degrees (a wing's angle of attack, nose down positive). */
		double PitchDeg = 0.0;
		FLinearColor Colour = FLinearColor(0.02f, 0.02f, 0.02f);
		double Metallic = 0.0;
		double Roughness = 0.45;
	};
	TArray<FAddon> Addons;

	/** A wheel design that replaces the model's rims and tyres (the brake discs stay). */
	FOsdsWheelDesign WheelDesign;

	/** The role for an author material: the profile's override, else the name guess. */
	EOsdsCarMaterialRole RoleFor(const FString& MaterialName, const FString& OwnerLabel) const;
};

namespace OsdsPresentationProfiles
{
	/** Path of the profile file (Content/Vehicles/CarPresentation.json). */
	OSDS_API FString ProfilePath();
	OSDS_API bool Load(const FString& CarId, FOsdsCarPresentationProfile& OutProfile, FString& OutError);
	OSDS_API TArray<FString> AvailableIds();
	/** Absolute path of a profile's model: project-relative for the game's cars, already absolute for player cars. */
	OSDS_API FString ModelFullPath(const FString& ModelPath);
	/** "#rrggbb" (sRGB) or [r,g,b] linear -> linear colour. */
	OSDS_API bool ParseColor(const FString& Text, FLinearColor& OutColor);
}
