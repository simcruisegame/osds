// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "World/OsdsTileBuilder.h"

/**
 * The meshes a race venue has by the hundred (EOsdsVenueMesh, OsdsTileBuilder.h), each one small and our
 * own (no brand, no badge), drawn as instances with simpler meshes further away. Centimetres; x along,
 * y back (away from what it faces; a vehicle's nose is at -x), z up, the origin on the ground (a seat
 * block: the front foot of its first row).
 */
namespace OsdsVenueMeshes
{
	// A block of seats: 10 places across and 4 rows, with the aisle's stairs on its +x side (estimates:
	// 0.5 m a seat, rows 0.8 m deep and 0.4 m up, an aisle of 1.2 m, the usual US bleacher sizes).
	inline constexpr int32 SeatsAcross = 10;
	inline constexpr int32 SeatRows = 4;
	inline constexpr double SeatM = 0.5;
	inline constexpr double RowDeepM = 0.8;
	inline constexpr double RowUpM = 0.4;
	inline constexpr double AisleM = 1.2;
	inline constexpr double BlockWideM = SeatsAcross * SeatM + AisleM;
	inline constexpr double BlockDeepM = SeatRows * RowDeepM;
	inline constexpr double BlockUpM = SeatRows * RowUpM;
	inline constexpr double FencePanelM = 3.7;  // a post every 12 ft, as OsdsTrackDetail
	inline constexpr double CatchFenceM = 5.45; // above a 1.25 m wall: OsdsTrackDetail's 6.7 m
	inline constexpr double LowFencePanelM = 3.0;
	inline constexpr double LowFenceM = 1.8;    // a 6 ft chain-link fence
	inline constexpr double TyreWallM = 2.0;

	struct FInfo
	{
		int32 Lods = 1;
		double LodAtM[2] = { 0.0, 0.0 }; // where the second and the third mesh take over
		double CullM = 400.0;
		bool bShadow = false;
		bool bCollide = false;           // a box round it stops a car
	};
	OSDS_API FInfo Info(EOsdsVenueMesh Kind);
	/** The mesh of a kind at a level of detail (0 the nearest). */
	OSDS_API void Build(EOsdsVenueMesh Kind, int32 Lod, FOsdsMeshData& Out);

	/** Boxes, faces and tubes with the texture coordinates the building material reads. Metres in. */
	struct FWriter
	{
		FOsdsMeshData& M;
		float Seed = 0.4f;
		void Quad(const FVector3d& A, const FVector3d& B, const FVector3d& C, const FVector3d& D, const FVector3d& Facing, const FLinearColor& Colour, float Kind) const;
		void Tri(const FVector3d& A, const FVector3d& B, const FVector3d& C, const FVector3d& Facing, const FLinearColor& Colour, float Kind) const;
		/** A box standing on Foot (the middle of its base): half sizes along Along and across it, its height.
		 *  Faces: 1 front (-y), 2 back (+y), 4 -x, 8 +x, 16 top, 32 bottom. */
		void Box(const FVector3d& Foot, const FVector2d& Along, double HalfLong, double HalfWide, double High, const FLinearColor& Colour, float Kind, uint32 Faces = 31u) const;
		void Tube(const FVector3d& A, const FVector3d& B, double Radius, int32 Sides, const FLinearColor& Colour, float Kind, bool bEnds = false) const;
	};
	OSDS_API FLinearColor Rgb(uint8 R, uint8 G, uint8 B);
	/** The next hash, and a steady 0..1 from one. */
	OSDS_API uint32 Mix(uint32 A, uint32 B);
	OSDS_API double Unit(uint32 H);
}
