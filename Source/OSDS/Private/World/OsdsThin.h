// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

struct FOsdsMeshData;
struct FOsdsTileBuild;
class UMaterialInterface;

/**
 * Wires and wire mesh that fade instead of breaking into dots (#287, osds.World.ThinFade).
 *
 * A wire thinner than a pixel is hit by some pixels' centres and missed by others, so it breaks up and
 * crawls as the view moves; an upscaler cannot mend that, because a frame may hold no sample of it at all.
 * Here a wire is never drawn thinner than the pixel it falls in: the vertex shader widens it to cover whole
 * pixels and the pixel shader gives each its true share of the wire (the usual cure for telephone wires). A fence's mesh is one
 * see-through face whose share of wire is worked out per pixel, and turns into its even mean before the
 * pattern gets finer than the pixels. No dither and no history: the same veil under TSR, FSR and DLSS.
 *
 * The things are kept apart from the tile's layers (FOsdsTileBuild::Thin), as one mesh without shadow, ray
 * tracing or collision: a material that moves vertices would make the whole tile's cached shadows redraw.
 */
namespace OsdsThin
{
	/** The switch, and the material is there (a packaged game without the saved copy draws the old fences and wires). */
	OSDS_API bool IsOn();

	/** The kind in UV1.x of a Props face a car meets but nobody sees: a cable drawn by Thin instead. */
	inline constexpr float SolidOnly = 40.f;

	// Chain-link: 9 gauge wire (0.148 in = 3.76 mm) woven 2 in (50.8 mm) apart, the usual US fence (ASTM A392 names both). A
	// track's catch fence is drawn with the same mesh (estimate: the tracks do not publish theirs).
	inline constexpr double MeshPitchM = 0.0508;
	inline constexpr double MeshWireM = 0.00376;

	/** A straight piece of wire or cable from A to B (tile metres, its middle), ThickM across. */
	OSDS_API void AddWire(FOsdsMeshData& Out, const FVector3d& A, const FVector3d& B, double ThickM, const FLinearColor& Colour);
	/** A face of wire mesh: Foot0-Foot1 along its foot, Up to its top (tile metres). DrawM: gone past this distance (m), before
	 *  the view distance setting. */
	OSDS_API void AddMesh(FOsdsMeshData& Out, const FVector3d& Foot0, const FVector3d& Foot1, const FVector3d& Up, double DrawM, const FLinearColor& Colour);
	/** The mesh of every fence panel placed on the tile (FOsdsTileBuild::VenueInstances). Only the posts of a panel are then drawn as instances. */
	OSDS_API void AddFencePanels(FOsdsTileBuild& Build);
	/** The triangles of Props that are drawn: all but the SolidOnly ones. */
	OSDS_API TArray<int32> DrawnTriangles(const FOsdsMeshData& Props);

	// The shader's sums, for the tests. All lengths in pixels.
	/** The share of a pixel, its middle Off from a wire's, that a wire Wide across covers. */
	OSDS_API double WireShare(double Off, double Wide);
	/** The share of a pixel that one family of parallel wires covers: the pixel at U and F across, both in pitches, a wire W of a pitch wide. */
	OSDS_API double MeshShare(double U, double F, double W);
	/** How wide a round wire looks on the fence's plane, in wires: Slant is the view's lean across the wire over its lean into the fence. */
	OSDS_API double SlantWidth(double Slant);
	/** What is left of a fence's mesh at a distance: all of it, then a fade over the last FadeM to nothing at DrawM (m). A
	 *  low fence's posts are instances the engine stops drawing at DrawM times r.ViewDistanceScale, so the mesh goes by the same sum: no
	 *  sheet of mesh without its posts. */
	inline constexpr double FadeM = 30.0;
	OSDS_API double DrawnShare(double DistanceM, double DrawM, double ViewScale);

	/** The material as built or saved. */
	OSDS_API UMaterialInterface* Material();
	/** The same with this machine's view distance setting, kept up to date: what the tiles draw with (game thread). */
	OSDS_API UMaterialInterface* DrawnMaterial();
	inline constexpr const TCHAR* ViewScaleName = TEXT("ViewScale");
	OSDS_API const TCHAR* MaterialPath();
	/** Make or load the material before the first tile is built (game thread). */
	void Warm();
}
