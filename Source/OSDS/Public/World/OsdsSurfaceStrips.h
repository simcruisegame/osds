// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * Thin strips a tyre feels but no collision face carries: painted lines (the Paint layer is drawn over the road
 * and does not collide) and sealed cracks ("tar snakes", drawn by the asphalt shader from a world noise). The
 * physics asks for the share of a tread footprint on a strip; the answer follows what is drawn. Any thread.
 */
struct OSDS_API FOsdsPaintGrid
{
	/** Cell size (m) of the lookup grid. */
	static constexpr double CellM = 2.0;
	/** Triangles in tile metres (x, y), three points each. */
	TArray<FVector2f> Tri;
	TMap<FIntPoint, TArray<int32>> Cells;

	void Add(const FVector2f& A, const FVector2f& B, const FVector2f& C);
	bool IsEmpty() const { return Tri.IsEmpty(); }
	/** Whether a point (tile metres) lies on paint. */
	bool Contains(const FVector2d& P) const;
	/** Share (0-1) of a footprint RadiusM about P that lies on paint (nine samples). */
	double Coverage(const FVector2d& P, double RadiusM) const;
};

namespace OsdsSurfaceStrips
{
	/** The asphalt shader's sealed-crack field at world texture metres M (OsdsWorldResources, "Sealed cracks"): a crack where it is 0.5. */
	OSDS_API double CrackField(const FVector2d& M);
	/** Distance (m) from M to the nearest sealed crack line, from the field and its gradient (large when far). */
	OSDS_API double CrackDistanceM(const FVector2d& M);
	/** Half width of a sealant band (m): about 5 cm wide (the shader's estimate). */
	inline constexpr double CrackHalfWidthM = 0.025;
	/**
	 * Share (0-1) of a footprint RadiusM about M on sealant, times Age (0-1: how many of the field's cracks a road
	 * this old has sealed; the shader's own age comes from textures the physics does not read: an estimate here).
	 */
	OSDS_API double CrackShare(const FVector2d& M, double RadiusM, double Age);
}
