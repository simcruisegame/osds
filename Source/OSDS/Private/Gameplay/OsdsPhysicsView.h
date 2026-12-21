// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "CanvasTypes.h"
#include "Gameplay/OsdsUiTheme.h"

class AOsdsHUD;
class AOsdsVehicle;
class UCanvas;

/**
 * The physics view: the forces the simulation puts on the player's car, drawn over the car as it drives.
 * On the ground under each tyre the most grip it can give (the ring) and the grip it gives now (the arrow),
 * a bar for the load on it, its slip angle and tread temperature; the total force at the centre of mass;
 * downforce at each axle, drag, and the slipstream in a wake. Every number is the vehicle telemetry's.
 *
 * osds.Hud.Physics, key P, the pause menu's Settings (remembered as physics_view), or -OsdsPhysicsView.
 * Drawn on the HUD's canvas, so the light of the scene does not change its colours; in the driver's seat and on
 * the bonnet, where the wheels are out of sight, the same drawing is in a small panel at the left.
 */
class FOsdsPhysicsView
{
public:
	static bool IsOn();
	static void SetOn(bool bOn, bool bRemember = true);

	void Draw(AOsdsHUD& Hud);

private:
	struct FWheel
	{
		double ForwardN = 0.0, SideN = 0.0, LimitForwardN = 0.0, LimitSideN = 0.0, LoadN = 0.0, Share = 0.0, SlipDeg = 0.0;
		double ShownLoadN = 0.0, ShownSlipDeg = 0.0, ShownTreadC = 20.0;
		FVector Normal = FVector::UpVector;
	};
	struct FRow { FString Text; FLinearColor Color; float Px = 28.f; };
	struct FPlate
	{
		int32 Key = 0;
		FVector2D Anchor = FVector2D::ZeroVector, Way = FVector2D(0.0, -1.0);
		double Gap = 0.0, Depth = 0.0;
		TArray<FRow> Rows;
	};

	void Sample(const AOsdsVehicle& Car, double Dt);
	void DrawCar(const FTransform& Body);
	void DrawPlates(double Dt);
	/** The whole car's numbers, off the car. */
	void DrawList();
	void DrawLegend();
	bool Project(const FVector& World, FVector2D& Out) const;
	float P(float Px) const { return Px * Scale; }

	void Triangle(const FVector2D& A, const FVector2D& B, const FVector2D& C, const FLinearColor& Ca, const FLinearColor& Cb, const FLinearColor& Cc);
	void Box(const FVector2D& Lo, const FVector2D& Hi, const FLinearColor& Color);
	/** A line with soft edges (one pixel of fade each side), so it does not crawl. */
	void Line(const FVector2D& A, const FVector2D& B, float Width, const FLinearColor& Color);
	/** An arrow between two points of the world, with a dark rim so it reads on any road. */
	void Arrow(const FVector& From, const FVector& To, float Width, const FLinearColor& Color);
	void Flush();
	FVector2D Measure(const FString& In, float Px) const;
	void Text(const FString& In, float Px, float CentreX, float Y, const FLinearColor& Color);

	UCanvas* Canvas = nullptr;
	float Scale = 1.f;
	/** Line widths follow the car's size on the screen a little. */
	float Pen = 1.f;
	TArray<FCanvasUVTri> Tris;

	FWheel Wheels[4];
	FVector MountsCm[4], CentreOfMassCm = FVector::ZeroVector;
	double TireRadiusM = 0.3, ShapeS = 0.0;
	double ContactDropCm[4] = {}, SteerDeg[4] = {};
	double MassKg = 1000.0, WeightOnWheelN[4] = {}, RefLoadN = 3000.0, RefGripN = 3000.0;
	FVector TotalLocalN = FVector::ZeroVector, DragLocalN = FVector::ZeroVector;
	double ShownTotalN = 0.0, DownforceN[2] = {}, ShownDownforceN[2] = {}, ShownDragN = 0.0, DragShare = 1.0;
	TWeakObjectPtr<const AOsdsVehicle> Of;

	TArray<FPlate> Plates;
	FBox2D CarBox = FBox2D(ForceInit);
	TMap<int32, FVector2D> PlateOffsets;
	/** The size of a text at a size (quarter pixels). */
	mutable TMap<TPair<FString, int32>, FVector2D> Measured;
	bool bCut = true;
	FVector LastEyeLocal = FVector::ZeroVector;

	bool bInset = false;
	FTransform InsetBody;
	FVector2D InsetCentre = FVector2D::ZeroVector;

	double OnForS = 0.0;
	double CostSumMs = 0.0, SampleSumMs = 0.0, ShapesSumMs = 0.0, CostMaxMs = 0.0, CostLogS = 0.0;
	int32 CostFrames = 0;
};
