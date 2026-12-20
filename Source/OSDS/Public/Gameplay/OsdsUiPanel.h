// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Misc/Attribute.h"

class FCanvas;
class UCanvas;
class UMaterialInterface;
struct FSlateBrush;

/**
 * The cockpit look of every menu and every panel on the road: clear-coated carbon twill, brushed aluminium and
 * smoked aluminium, each with a milled edge lit from above. One UI material (M_OsdsUiPanel) draws them at any
 * size, for Slate and for the Canvas HUD, with no pictures to load.
 */
namespace OsdsUiPanel
{
	enum class EStyle : uint8
	{
		/** A button at rest, a card in a menu. */
		Carbon,
		/** What the player is on, and what is chosen: dark text goes on it (OsdsTheme::Engraved). */
		Aluminium,
		/** See-through, for panels over the road. */
		Smoked,
	};

	OSDS_API UMaterialInterface* GetMaterial();

	/** A Slate brush; Radius in pixels at 1080p. Tint colours aluminium as anodising does. Flat colours where nothing renders. */
	OSDS_API const FSlateBrush* Brush(EStyle Style, float Radius, const FLinearColor& Tint = FLinearColor::White);
	/** The same as an attribute: follows the size of the window. */
	OSDS_API TAttribute<const FSlateBrush*> Attr(EStyle Style, float Radius);
	/** On a Canvas, in its pixels; Scale is canvas pixels for one pixel at 1080p. False when there is no material (draw a flat one). */
	OSDS_API bool Draw(UCanvas* Canvas, EStyle Style, float X, float Y, float W, float H, float Radius, float Alpha, float Scale);
}
