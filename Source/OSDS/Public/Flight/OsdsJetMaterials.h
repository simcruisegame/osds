// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class UMaterialInterface;

/**
 * The jet's vapour material (smoke, contrails, wingtip trails, wing vapour): a soft, lit,
 * translucent cloud whose opacity is the vertex alpha, faded at the ribbon's edges (UV.x).
 * Parameters: Strength (scalar, multiplies the opacity), EdgeFade (1 for ribbons, 0 for sheets).
 * Built in code in editor builds; a cooked game loads /Game/Flight/Materials/M_OsdsJetVapour.
 */
namespace OsdsJetMaterials
{
	OSDS_API UMaterialInterface* GetVapour();
	/** False when only the dithered ghost fallback is there. */
	OSDS_API bool IsSoftVapour();
}
