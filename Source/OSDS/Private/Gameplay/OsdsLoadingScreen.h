// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "CanvasItem.h"
#include "Gameplay/OsdsGameMode.h"
#include "Gameplay/OsdsLoadingSteps.h"
#include "Gameplay/OsdsUiTheme.h"
#include "World/OsdsStartProgress.h"

class UCanvas;
class AOsdsWorldStreamer;

/**
 * The loading screen of 4.4 (osds.Loading.Look): the place's name, six steps counted from the real loading state, a dial
 * with a mark for every part and the real roads inside it as the workers read them, and one driving tip at a time.
 *
 * All of it is drawn by code on the HUD's canvas; there is no picture file. Sizes are pixels on a 1920 x 1080 page that is
 * fitted in the middle of the screen. The mock-ups were drawn with the same numbers.
 */
class FOsdsLoadingScreen
{
public:
	/** The page on a screen of this size. */
	struct FPage
	{
		float S = 1.f, X0 = 0.f, Y0 = 0.f;
		static FPage Fit(float ClipX, float ClipY)
		{
			FPage P;
			P.S = FMath::Max(FMath::Min(ClipX / 1920.f, ClipY / 1080.f), 0.05f);
			P.X0 = (ClipX - 1920.f * P.S) * 0.5f;
			P.Y0 = (ClipY - 1080.f * P.S) * 0.5f;
			return P;
		}
	};
	/** The parts of the page: the drawing takes every place from them, and the test holds that none lies on another. */
	static FBox2f TitleBox() { return FBox2f(FVector2f(104.f, 84.f), FVector2f(940.f, 318.f)); }
	static FBox2f StepsBox() { return FBox2f(FVector2f(92.f, 327.f), FVector2f(782.f, 699.f)); }
	static FBox2f StatusBox() { return FBox2f(FVector2f(104.f, 714.f), FVector2f(940.f, 762.f)); }
	static FBox2f DialBox() { return FBox2f(FVector2f(1040.f, 78.f), FVector2f(1744.f, 782.f)); }
	/** The loading game's court, its score and its hint, in the dial's place. */
	static FBox2f GameBox() { return FBox2f(FVector2f(960.f, 110.f), FVector2f(1824.f, 760.f)); }
	static FBox2f PlateBox() { return FBox2f(FVector2f(92.f, 816.f), FVector2f(1828.f, 940.f)); }
	static FBox2f ActionsBox() { return FBox2f(FVector2f(104.f, 956.f), FVector2f(1828.f, 1002.f)); }
	static FBox2f CreditsBox() { return FBox2f(FVector2f(104.f, 1016.f), FVector2f(1850.f, 1050.f)); }
	/** The smallest text on the page (the credits). */
	static constexpr float SmallestPx = 22.f;
	static const TCHAR* Credits();
	/** How wide words are on the screen, Px screen pixels high (about 0.55 of the height a letter where there is no Slate). */
	static float WidthOnScreen(const FString& Words, OsdsTheme::EWeight Weight, float Px);

	/** A road on the dial's map. Kind: OsdsStartProgress::FRoad. bTrack: the drive is on a race track, whose course must stand out. */
	struct FRoadLook
	{
		float WidthPx = 0.f;
		FLinearColor Color;
	};
	static FRoadLook RoadLook(int32 Kind, bool bTrack);
	/** A drawn list from one alpha to another without making it again: a fade costs no new triangles. */
	static void SetAlpha(TArray<FCanvasUVTri>& List, float& Held, float Want);

	static bool IsOn();
	/** osds.Loading.Motion: may things move on this screen? */
	static bool HasMotion();
	/** The rule, pure. Setting: -1 follow the PC and the game, 0 never, 1 always. */
	static bool MayMove(int32 Setting, bool bWindowsAnimates, float HeadMotion) { return Setting < 0 ? bWindowsAnimates && HeadMotion > 0.f : Setting > 0; }

	/** Forget the last place. */
	void Begin(double NowS);
	/** bGame: the player plays the loading game, which takes the dial's place (the HUD draws it). */
	void Draw(UCanvas* InCanvas, const AOsdsGameMode& Mode, bool bPad, bool bGame, double NowS, float InAlpha);

private:
	struct FTileDrawing
	{
		TSharedPtr<FCanvasTriangleItem> Item;
		double SinceS = 0.0;
		float Alpha = 1.f;
	};

	UCanvas* Canvas = nullptr;
	FPage Page;
	float Alpha = 1.f;
	bool bPadKeys = false;
	double BeganS = 0.0;
	int32 FirstTip = 0;

	/** The map's place and size, the start on it (page pixels from the dial's middle), and what it was drawn for. */
	FVector2d ViewCentre = FVector2d::ZeroVector;
	double ViewHalf = 0.0;
	FVector2D StartAt = FVector2D::ZeroVector;
	bool bTrackView = false;
	FPage DrawnPage;
	OsdsStartProgress::FBookPtr Book;
	TMap<FIntPoint, FTileDrawing> Tiles;
	TSharedPtr<FCanvasTriangleItem> Bezel;
	float BezelAlpha = 1.f;

	FVector2D At(float X, float Y) const { return FVector2D(Page.X0 + X * Page.S, Page.Y0 + Y * Page.S); }
	FLinearColor Fade(FLinearColor C, float By = 1.f) const { C.A *= Alpha * By; return C; }
	void Rect(float X, float Y, float W, float H, const FLinearColor& Color);
	void Metal(int32 Style, float X, float Y, float W, float H, float Radius);
	void Tris(TArray<FCanvasUVTri>&& List);
	void Ring(TArray<FCanvasUVTri>& Out, const FVector2D& C, float R, float Thick, double From, double To, const FLinearColor& Color, int32 Pieces) const;
	void Stroke(TArray<FCanvasUVTri>& Out, FVector2D A, FVector2D B, float Width, const FLinearColor& Color) const;
	float Measure(const FString& Text, OsdsTheme::EWeight Weight, float Px) const;
	/** Y: the top of the line. Align: 0 left, 1 middle, 2 right. Returns the width on the page. */
	float Text(const FString& Words, OsdsTheme::EWeight Weight, float Px, float X, float Y, const FLinearColor& Color, int32 Align = 0);
	float CapWidth(const FString& Name, float Px) const;
	float Cap(const FString& Name, float X, float Y, float Px);
	/** Words and keys, wrapped. Returns the lines used. */
	int32 Rich(const TArray<OsdsLoadingSteps::FPiece>& Pieces, float Px, float X, float Y, float MaxW, const FLinearColor& Color, bool bDraw);

	void DrawBase();
	void DrawTitle(const FString& Title);
	void DrawSteps(const OsdsLoadingSteps::FSteps& Steps, bool bJet);
	void DrawDial(const OsdsLoadingSteps::FSteps& Steps, const AOsdsGameMode& Mode, double NowS, bool bMotion);
	void DrawRoads(const AOsdsWorldStreamer& Stream, const FVector& StartCm, int32 Radius, double NowS, bool bMotion);
	void DrawPlate(const AOsdsGameMode::FLoading& Loading, double NowS);
};
