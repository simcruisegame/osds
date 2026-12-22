// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * The skid marks painted on roads and race tracks by the road shader (OsdsWorldResources.cpp): a pair of rubber bands.
 *
 * Metres off the middle of the nearer band, from
 *   skL    the across-road coordinate (m from the centre line, UV2), one value where two faces meet
 *   skL0   the pair's own place across the road
 *   skBend the pair's bend (1/m), 0 straight along the road
 *   skR2   the squared distance to the mark's centre (m2)
 *   skGap  half the distance between the two bands
 * Every input runs on without a jump from one road face to the next, so the bands' edges do too. Until 2026-12-22 the place
 * across and along the road was measured with each face's own across direction. That turns by about 1.5 deg every 2 m in a
 * 75 m turn, so 8 m from the mark's centre a 0.2 m band stepped 0.2 m sideways at every row of faces: saw teeth at Bristol.
 *
 * One text for the shader and for its test (OSDS.World.SkidMarks.StraightEdges): an expression that is both HLSL and C++.
 * The inputs are not shared: the shader and the test each work them out. Keep skL on UV2, never on a face's own direction.
 * AbsF and SqrtF are the two functions; keep it free of commas, for OSDS_SKID_TEXT.
 */
#define OSDS_SKID_OFF(AbsF, SqrtF) (AbsF(AbsF((skL - skL0 - 0.5 * skBend * skR2) / SqrtF(1.0 + skBend * skBend * skR2)) - skGap))

#define OSDS_SKID_TEXT_OF(Code) TEXT(#Code)
/** The expanded code as a TEXT literal, to stand between two parts of a shader's text. */
#define OSDS_SKID_TEXT(Code) OSDS_SKID_TEXT_OF(Code)
