// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * One resolved paved mesh for a connected region where paved pieces meet (a junction, a merge,
 * a ramp's gore, a cul-de-sac): the footprints of the pieces are united, gaps narrower than the
 * gap distance are closed, the result is triangulated with its holes (constrained Delaunay) and
 * one height field is solved over it. The Seam Web (OsdsSeamWeb) gathers the pieces and puts the
 * result in the Tile's road layer. Pure geometry: no Tile, no UObject; safe on any thread.
 * All lengths are Tile-local centimetres.
 */
namespace OsdsPaveRegion
{
	/** A member face: a triangle of one paved piece, its owner (a ribbon, or INDEX_NONE) and its priority. */
	struct FTri
	{
		FVector P[3];
		int32 Owner = INDEX_NONE;
		int32 Score = 0;
		/** The paved piece it is part of. Pieces are ranked by score, then a road before a fill, then by area,
		 *  then by this number: one owner at every point, also where two roads of one class meet. */
		int32 Piece = 0;
	};

	struct FIn
	{
		/** The member faces, in any order. */
		TArray<FTri> Tris;
		/** The original vertices the result keeps where it meets them (a strip's row, a curb's line). */
		TArray<FVector> Points;
		/** Per point: its height is fixed (it is shared with a face outside the region). */
		TBitArray<> Hard;
		/** Pieces nearer than this are joined into one surface (a morphological closing). */
		double GapCm = 100.0;
		/** The Tile's side: a vertex on the Tile's edge keeps its height (the seam contract). */
		double SideCm = 0.0;
		/** The length over which a yielding surface eases to its owner's height (the height solve's decay). */
		double BlendCm = 200.0;
		/** The most the join may change a yielding piece's grade (a slope, not percent); over it the region fails. */
		double MaxBend = 0.12;
		/** Give up after this much work (faces and edges looked at, terms solved: counted, so every PC gives the same answer); 0: no limit. */
		int64 LimitWork = 0;
	};

	struct FOut
	{
		TArray<FVector> Verts;
		/** Per vertex: the FIn::Points index it is, or INDEX_NONE (a new vertex). */
		TArray<int32> Point;
		/** Per vertex: the member face its attributes come from (the one it lies in, else the nearest). */
		TArray<int32> From;
		/** Faces looking up (Unreal's winding: (C - A) x (B - A) points up). */
		TArray<FIntVector> Faces;
		/** Per face: the owner of the member face under its centre (else the nearest). */
		TArray<int32> FaceOwner;
		/** Per face: the member face under its centre (its surface type and owner come from there). */
		TArray<int32> FaceFrom;
		/** Outer rings and holes of the region. */
		TArray<TArray<FVector2d>> Rings;
		/** Area the closing added (cm^2): the gaps that were filled. */
		double ClosedCm2 = 0.0;
		/** The largest height change of any vertex (cm), and the solve's iterations. */
		double MaxMoveCm = 0.0;
		int32 Iterations = 0;
		/** The work it took, in FIn::LimitWork's units. */
		int64 Work = 0;
		/** The largest change of grade the join put on a yielding piece (a slope). The owner's is always none. */
		double WorstBend = 0.0;
		/** Why it failed; null when it did not. */
		const TCHAR* Fail = nullptr;
	};

	/** Build one region; false: it failed (FOut::Fail says why; the caller keeps the original pieces). */
	bool Build(const FIn& In, FOut& Out);
}
