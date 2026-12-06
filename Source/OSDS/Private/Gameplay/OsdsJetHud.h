// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class AOsdsHUD;
class AOsdsSportJetPawn;
class UCanvas;

/**
 * The sport jet's instruments, drawn on the HUD canvas:
 * a primary flight display (attitude, speed and altitude tapes, vertical speed, heading),
 * a heading-up navigation map with the route, the next route point, the approach
 * guidance on the last leg, the engine panel and the stall and ground warnings.
 */
class FOsdsJetHud
{
public:
	void Draw(AOsdsHUD& Hud, const AOsdsSportJetPawn& Jet, float DeltaTimeS);

	/** Map ranges in nautical miles; the jet's M key steps through them. */
	static constexpr double MapRangesNm[] = { 2.0, 5.0, 10.0, 20.0, 40.0 };

private:
	void DrawAttitude(const AOsdsSportJetPawn& Jet, const FVector2D& C, float HalfW, float HalfH);
	void DrawSpeedTape(const AOsdsSportJetPawn& Jet, float X, float CY, float W, float HalfH);
	void DrawAltitudeTape(const AOsdsSportJetPawn& Jet, float X, float CY, float W, float HalfH);
	void DrawHeadingTape(const AOsdsSportJetPawn& Jet, float CX, float Y, float HalfW, float H);
	void DrawNavMap(const AOsdsSportJetPawn& Jet, float X, float Y, float W, float H);
	void DrawEnginePanel(const AOsdsSportJetPawn& Jet, float X, float Bottom);
	void DrawNextPoint(const AOsdsSportJetPawn& Jet);
	void DrawWorldMarker(const AOsdsSportJetPawn& Jet);
	void DrawWarnings(const AOsdsSportJetPawn& Jet);

	void Rect(float X, float Y, float W, float H, const FLinearColor& Color);
	void Frame(float X, float Y, float W, float H, const FLinearColor& Color, float Thick);
	void Line(const FVector2D& A, const FVector2D& B, const FLinearColor& Color, float Thick);
	void Fill(TConstArrayView<FVector2D> Polygon, const FLinearColor& Color);
	void Diamond(const FVector2D& C, float R, const FLinearColor& Color, bool bFilled);
	/** Align: -1 left, 0 centre, 1 right. */
	void Text(const FString& Str, bool bBold, float Points, float X, float Y, const FLinearColor& Color, int32 Align = -1);

	AOsdsHUD* Hud = nullptr;
	UCanvas* Canvas = nullptr;
	float S = 1.f;
	double Clock = 0.0;
	float HelpOpen = 1.f;
	float LastDt = 1.f / 60.f;
	FString ShownRoute;
	double SignChangedAt = -10.0;
};
