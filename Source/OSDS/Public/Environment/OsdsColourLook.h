// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * The per-place colour look: a small camera grade fitted from real photographs of places in the
 * same Köppen climate class (lab/look/fit_look.py, data/look/looks.json). The engine folds it into
 * the tone-mapping LUT it builds anyway, so it costs nothing per pixel.
 *
 * The class picks the look because it decides most of what a photo of a place looks like
 * (haze, ground and vegetation colour, sun height): a place with no fitted class falls back to
 * its main group (A, B, C, D, E: the mean of that group's classes), and to neutral without data.
 */
struct OSDS_API FOsdsColourLook
{
	FString Name;
	float Saturation = 1.0f;
	float Contrast = 1.0f;
	FLinearColor Gain = FLinearColor::White;

	bool IsNeutral() const { return Name.IsEmpty(); }

	/** This look moved toward neutral by Strength (0 = neutral, 1 = the look). */
	FOsdsColourLook Scaled(float Strength) const;
};

namespace OsdsColourLooks
{
	/** data/look/looks.json under the project directory. */
	OSDS_API FString DataPath();

	/** Parses looks.json; false with an error on a broken file (a missing class is not an error). */
	OSDS_API bool Parse(const FString& Json, TMap<FString, FOsdsColourLook>& OutByClass, FString& OutError);

	/** The look for a Köppen code ("Csb") from these classes: the class, else its group's mean, else neutral. */
	OSDS_API FOsdsColourLook Pick(const TMap<FString, FOsdsColourLook>& ByClass, const FString& KoppenCode);

	/** The look at a place from the bundled file (loaded once; thread-safe after the first call on the game thread). */
	OSDS_API FOsdsColourLook At(double LatDeg, double LonDeg);
}
