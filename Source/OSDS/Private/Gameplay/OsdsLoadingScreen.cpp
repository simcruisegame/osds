// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsLoadingScreen.h"

#include "Engine/Canvas.h"
#include "Engine/Font.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "Gameplay/OsdsControls.h"
#include "Gameplay/OsdsDriveHud.h"
#include "Gameplay/OsdsHudTextLog.h"
#include "Gameplay/OsdsUiPanel.h"
#include "GlobalRenderResources.h"
#include "HAL/IConsoleManager.h"
#include "Rendering/SlateRenderer.h"
#include "World/OsdsWorldStreamer.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include "Windows/WindowsHWrapper.h"
#include "Windows/HideWindowsPlatformTypes.h"
#endif

static TAutoConsoleVariable<int32> CVarLoadingMotion(
	TEXT("osds.Loading.Motion"), -1,
	TEXT("Movement on the loading screen (the pulse round your place, roads that fade in, the fade to the drive). -1: off when Windows' animation effects are off or Head motion is 0. 0: never. 1: always."));

namespace
{
	using OsdsTheme::EWeight;

	/** The dial fills its box; its rings, inwards from the edge. */
	FVector2f DialAt() { return FOsdsLoadingScreen::DialBox().GetCenter(); }
	float DialRadius() { return 0.5f * FOsdsLoadingScreen::DialBox().GetSize().X; }
	constexpr float TickIn = 306.f, TickOut = 330.f, MapR = 292.f;
	/** Tiles from the start to the map's edge when no track is held: the ring of nine reaches at least 1 past the start. */
	constexpr double RingHalf = 1.15;
	/** Line pieces drawn for all tiles together: what a frame can spare (estimate, not measured in the game). */
	constexpr int32 MaxPieces = 3600;
	constexpr double FadeInS = 0.4;

	FLinearColor Night() { return FLinearColor(0.0021f, 0.0024f, 0.0030f); } // #07080A
	FLinearColor Unlit() { return FLinearColor(0.0423f, 0.0497f, 0.0595f); } // #3A3F45

	FCanvasUVTri Tri(const FVector2D& P0, const FLinearColor& C0, const FVector2D& P1, const FLinearColor& C1, const FVector2D& P2, const FLinearColor& C2)
	{
		FCanvasUVTri T;
		T.V0_Pos = P0; T.V1_Pos = P1; T.V2_Pos = P2;
		T.V0_UV = T.V1_UV = T.V2_UV = FVector2D::ZeroVector;
		T.V0_Color = C0; T.V1_Color = C1; T.V2_Color = C2;
		return T;
	}

	void Quad(TArray<FCanvasUVTri>& Out, const FVector2D& P0, const FLinearColor& C0, const FVector2D& P1, const FLinearColor& C1,
		const FVector2D& P2, const FLinearColor& C2, const FVector2D& P3, const FLinearColor& C3)
	{
		Out.Add(Tri(P0, C0, P1, C1, P2, C2));
		Out.Add(Tri(P0, C0, P2, C2, P3, C3));
	}

	FVector2D OnCircle(const FVector2D& C, double Angle, double R) { return C + FVector2D(FMath::Cos(Angle), FMath::Sin(Angle)) * R; }

	/** The part of A to B inside a circle round C; false when there is none. */
	bool ClipToCircle(FVector2D& A, FVector2D& B, const FVector2D& C, double R)
	{
		const FVector2D D = B - A, F = A - C;
		const double QA = D.SizeSquared(), QB = FVector2D::DotProduct(F, D), QC = F.SizeSquared() - R * R;
		if (QA < 1e-9) return false;
		const double Disc = QB * QB - QA * QC;
		if (Disc <= 0.0) return false;
		const double Root = FMath::Sqrt(Disc);
		const double T0 = FMath::Max((-QB - Root) / QA, 0.0), T1 = FMath::Min((-QB + Root) / QA, 1.0);
		if (T0 >= T1) return false;
		const FVector2D From = A;
		A = From + D * T0;
		B = From + D * T1;
		return true;
	}

	bool WindowsAnimates()
	{
#if PLATFORM_WINDOWS
		// Settings > Accessibility > Visual effects > Animation effects (SPI_GETCLIENTAREAANIMATION, winuser.h: 0x1042).
		int bOn = 1; // a BOOL
		if (::SystemParametersInfoW(0x1042, 0, &bOn, 0)) return bOn != 0;
#endif
		return true;
	}

	FSlateFontInfo FontOf(EWeight Weight, float Pixels)
	{
		return FSlateFontInfo(OsdsHudFonts::Get(Weight), FMath::Max(1.f, FMath::RoundToFloat(Pixels * 0.75f)));
	}
}

const TCHAR* FOsdsLoadingScreen::Credits()
{
	return TEXT("\u00A9 OpenStreetMap contributors (ODbL) \u00A9 OpenMapTiles, OpenFreeMap, Overture Maps Foundation. Heights, photos: USGS, USDA, Mapzen. Trees: WRI, Meta (CC BY 4.0).");
}

float FOsdsLoadingScreen::WidthOnScreen(const FString& Words, EWeight Weight, float Px)
{
	if (!FSlateApplication::IsInitialized()) return Words.Len() * Px * 0.55f;
	return FSlateApplication::Get().GetRenderer()->GetFontMeasureService()->Measure(Words, FontOf(Weight, Px), 1.f).X;
}

FOsdsLoadingScreen::FRoadLook FOsdsLoadingScreen::RoadLook(int32 Kind, bool bTrack)
{
	if (Kind >= 2) return { 5.f, OsdsTheme::Amber() };
	if (Kind == 1) return bTrack ? FRoadLook{ 2.4f, FLinearColor(0.27f, 0.285f, 0.30f) } : FRoadLook{ 5.f, FLinearColor(0.79f, 0.82f, 0.84f) };
	return bTrack ? FRoadLook{ 1.6f, FLinearColor(0.085f, 0.092f, 0.10f) } : FRoadLook{ 2.4f, FLinearColor(0.27f, 0.285f, 0.30f) };
}

void FOsdsLoadingScreen::SetAlpha(TArray<FCanvasUVTri>& List, float& Held, float Want)
{
	// Never to nothing: from there no factor leads back.
	Want = FMath::Max(Want, 1e-3f);
	if (Held == Want) return;
	const float By = Want / Held;
	for (FCanvasUVTri& T : List)
	{
		T.V0_Color.A *= By;
		T.V1_Color.A *= By;
		T.V2_Color.A *= By;
	}
	Held = Want;
}

bool FOsdsLoadingScreen::IsOn()
{
	// The streamer owns the switch: it keeps the book that this screen reads.
	static const IConsoleVariable* Look = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Loading.Look"));
	return Look && Look->GetInt() != 0;
}

bool FOsdsLoadingScreen::HasMotion()
{
	static const IConsoleVariable* Head = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Camera.HeadMotion"));
	static const bool bWindows = WindowsAnimates();
	return MayMove(CVarLoadingMotion.GetValueOnGameThread(), bWindows, Head ? Head->GetFloat() : 1.f);
}

// ------------------------------------------------------------------ canvas helpers, in page pixels

void FOsdsLoadingScreen::Rect(float X, float Y, float W, float H, const FLinearColor& Color)
{
	if (W <= 0.f || H <= 0.f) return;
	FCanvasTileItem Item(At(X, Y), FVector2D(W * Page.S, H * Page.S), Fade(Color));
	Item.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Item);
}

void FOsdsLoadingScreen::Metal(int32 Style, float X, float Y, float W, float H, float Radius)
{
	const OsdsUiPanel::EStyle Is = static_cast<OsdsUiPanel::EStyle>(Style);
	const FVector2D P = At(X, Y);
	if (OsdsUiPanel::Draw(Canvas, Is, P.X, P.Y, W * Page.S, H * Page.S, Radius * Page.S, Alpha, Page.S)) return;
	Rect(X, Y, W, H, Is == OsdsUiPanel::EStyle::Aluminium ? OsdsTheme::White() : FLinearColor(0.015f, 0.016f, 0.018f));
}

void FOsdsLoadingScreen::Tris(TArray<FCanvasUVTri>&& List)
{
	if (List.IsEmpty()) return;
	FCanvasTriangleItem Item(List, GWhiteTexture);
	Item.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Item);
}

/** A band of a circle with soft edges (the canvas has no anti-aliasing). R is its middle; screen pixels. */
void FOsdsLoadingScreen::Ring(TArray<FCanvasUVTri>& Out, const FVector2D& C, float R, float Thick, double From, double To, const FLinearColor& Color, int32 Pieces) const
{
	FLinearColor Clear = Color;
	Clear.A = 0.f;
	const float Half = Thick * 0.5f;
	const float Radii[4] = { FMath::Max(R - Half - 0.5f, 0.f), FMath::Max(R - Half + 0.5f, 0.f), R + Half - 0.5f, R + Half + 0.5f };
	const FLinearColor Colors[4] = { Radii[0] <= 0.f ? Color : Clear, Color, Color, Clear };
	for (int32 I = 0; I < Pieces; ++I)
	{
		const double A0 = FMath::Lerp(From, To, double(I) / Pieces), A1 = FMath::Lerp(From, To, double(I + 1) / Pieces);
		for (int32 K = 0; K < 3; ++K)
		{
			if (Radii[K + 1] <= Radii[K]) continue;
			Quad(Out, OnCircle(C, A0, Radii[K]), Colors[K], OnCircle(C, A1, Radii[K]), Colors[K], OnCircle(C, A1, Radii[K + 1]), Colors[K + 1], OnCircle(C, A0, Radii[K + 1]), Colors[K + 1]);
		}
	}
}

/** A line with soft sides; screen pixels. */
void FOsdsLoadingScreen::Stroke(TArray<FCanvasUVTri>& Out, FVector2D A, FVector2D B, float Width, const FLinearColor& Color) const
{
	const FVector2D D = (B - A).GetSafeNormal();
	if (D.IsNearlyZero()) return;
	const FVector2D N(-D.Y, D.X);
	FLinearColor Clear = Color;
	Clear.A = 0.f;
	const FVector2D Core = N * FMath::Max(Width * 0.5f - 0.5f, 0.f), Edge = N * (Width * 0.5f + 0.5f);
	if (Width > 1.5f) Quad(Out, A - Core, Color, B - Core, Color, B + Core, Color, A + Core, Color);
	Quad(Out, A + Core, Color, B + Core, Color, B + Edge, Clear, A + Edge, Clear);
	Quad(Out, A - Core, Color, B - Core, Color, B - Edge, Clear, A - Edge, Clear);
}

float FOsdsLoadingScreen::Measure(const FString& Words, EWeight Weight, float Px) const
{
	return WidthOnScreen(Words, Weight, Px * Page.S) / Page.S;
}

float FOsdsLoadingScreen::Text(const FString& Words, EWeight Weight, float Px, float X, float Y, const FLinearColor& Color, int32 Align)
{
	if (Words.IsEmpty()) return 0.f;
	const float W = Measure(Words, Weight, Px);
	const FVector2D P = At(X - (Align == 1 ? W * 0.5f : Align == 2 ? W : 0.f), Y);
	FCanvasTextItem Item(FVector2D(FMath::RoundToFloat(P.X), FMath::RoundToFloat(P.Y)), FText::FromString(Words), FontOf(Weight, Px * Page.S), Fade(Color));
	Item.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Item);
	OsdsHudTextLog::Note(Words);
	return W;
}

float FOsdsLoadingScreen::CapWidth(const FString& Name, float Px) const
{
	const float H = Px * 1.42f;
	return bPadKeys && Name.Len() == 1 ? H : FMath::Max(H, Measure(Name, EWeight::Bold, Px * 0.86f) + Px * 0.8f);
}

float FOsdsLoadingScreen::Cap(const FString& Name, float X, float Y, float Px)
{
	const float H = Px * 1.42f, Top = Y - Px * 0.14f, W = CapWidth(Name, Px);
	const bool bFace = bPadKeys && Name.Len() == 1;
	if (bFace)
	{
		const TCHAR C = Name[0];
		TArray<FCanvasUVTri> List;
		Ring(List, At(X + H * 0.5f, Top + H * 0.5f), H * 0.25f * Page.S, H * 0.5f * Page.S, 0.0, UE_DOUBLE_TWO_PI,
			Fade(C == TEXT('A') ? OsdsTheme::PadA() : C == TEXT('B') ? OsdsTheme::PadB() : C == TEXT('X') ? OsdsTheme::PadX() : OsdsTheme::PadY()), 32);
		Tris(MoveTemp(List));
		Text(Name, EWeight::Black, Px * 0.92f, X + H * 0.5f, Y + Px * 0.04f, C == TEXT('A') || C == TEXT('Y') ? OsdsTheme::Engraved() : OsdsTheme::White(), 1);
		return W;
	}
	Metal(static_cast<int32>(OsdsUiPanel::EStyle::Aluminium), X, Top, W, H, 8.f);
	Text(Name, EWeight::Bold, Px * 0.86f, X + W * 0.5f, Y + Px * 0.07f, OsdsTheme::Engraved(), 1);
	return W;
}

int32 FOsdsLoadingScreen::Rich(const TArray<OsdsLoadingSteps::FPiece>& Pieces, float Px, float X, float Y, float MaxW, const FLinearColor& Color, bool bDraw)
{
	const float Space = Px * 0.27f;
	float At_ = X;
	int32 Line = 0;
	for (const OsdsLoadingSteps::FPiece& Piece : Pieces)
	{
		const float W = Piece.bKey ? CapWidth(Piece.Text, Px) : Measure(Piece.Text, EWeight::SemiBold, Px);
		// A comma after a key stays with it.
		const bool bGlue = !Piece.bKey && !Piece.Text.IsEmpty() && FString(TEXT(".,:;)")).Contains(Piece.Text.Left(1));
		if (bGlue) At_ -= Space;
		else if (At_ > X && At_ + W > X + MaxW) { At_ = X; ++Line; }
		const float LineY = Y + Line * Px * 1.5f;
		if (bDraw)
		{
			if (Piece.bKey) Cap(Piece.Text, At_, LineY, Px);
			else Text(Piece.Text, EWeight::SemiBold, Px, At_, LineY, Color);
		}
		At_ += W + Space;
	}
	return Line + 1;
}

// ------------------------------------------------------------------ the parts of the page

void FOsdsLoadingScreen::DrawBase()
{
	const float W = Canvas->ClipX, H = Canvas->ClipY;
	// Nothing of the half-built world shows through: this sheet is solid.
	FLinearColor Sheet = Night();
	Sheet.A = Alpha;
	FCanvasTileItem Item(FVector2D(0.f, 0.f), FVector2D(W, H), Sheet);
	Item.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Item);
	// Carbon over it, its milled edge outside the screen, darker towards the words at the bottom.
	const float Out = 8.f * Page.S;
	OsdsUiPanel::Draw(Canvas, OsdsUiPanel::EStyle::Carbon, -Out, -Out, W + 2.f * Out, H + 2.f * Out, 0.f, 0.55f * Alpha, Page.S);
	TArray<FCanvasUVTri> Shade;
	const FLinearColor Top(0.f, 0.f, 0.f, 0.f), Bottom(0.f, 0.f, 0.f, 0.45f * Alpha);
	Quad(Shade, FVector2D(0.f, 0.f), Top, FVector2D(W, 0.f), Top, FVector2D(W, H), Bottom, FVector2D(0.f, H), Bottom);
	Tris(MoveTemp(Shade));
}

void FOsdsLoadingScreen::DrawTitle(const FString& Title)
{
	FString Name, Where;
	OsdsLoadingSteps::SplitTitle(Title, Name, Where);
	const FBox2f Box = TitleBox();
	const float MaxW = Box.GetSize().X - 6.f;
	float Px = 88.f;
	TArray<FString> Lines = { Name };
	auto Widest = [&]()
	{
		float W = 0.f;
		for (const FString& Line : Lines) W = FMath::Max(W, Measure(Line, EWeight::Black, Px));
		return W;
	};
	while (Px > 64.f && Widest() > MaxW) Px -= 4.f;
	TArray<FString> Words;
	Name.ParseIntoArray(Words, TEXT(" "));
	if (Widest() > MaxW && Words.Num() > 1)
	{
		// Two lines, cut where the longer one is shortest.
		float Best = TNumericLimits<float>::Max();
		TArray<FString> BestLines;
		for (int32 Cut = 1; Cut < Words.Num(); ++Cut)
		{
			Lines = { FString::Join(TArrayView<FString>(Words.GetData(), Cut), TEXT(" ")), FString::Join(TArrayView<FString>(Words.GetData() + Cut, Words.Num() - Cut), TEXT(" ")) };
			if (const float W = Widest(); W < Best) { Best = W; BestLines = Lines; }
		}
		Lines = BestLines;
	}
	while (Px > 36.f && Widest() > MaxW) Px -= 4.f;
	float Y = Box.Min.Y;
	for (const FString& Line : Lines)
	{
		Text(Line, EWeight::Black, Px, Box.Min.X, Y, OsdsTheme::White());
		Y += Px * 1.02f;
	}
	float WherePx = 38.f;
	while (WherePx > 26.f && Measure(Where, EWeight::SemiBold, WherePx) > MaxW) WherePx -= 2.f;
	Text(Where, EWeight::SemiBold, WherePx, Box.Min.X + 2.f, Y + 12.f, OsdsTheme::Mist());
}

void FOsdsLoadingScreen::DrawSteps(const OsdsLoadingSteps::FSteps& Steps, bool bJet)
{
	const int32 Active = Steps.Active();
	const FBox2f Box = StepsBox();
	const float RowH = Box.GetSize().Y / OsdsLoadingSteps::Count, X = Box.Min.X;
	for (int32 I = 0; I < OsdsLoadingSteps::Count; ++I)
	{
		const OsdsLoadingSteps::FStep& Step = Steps.Steps[I];
		const float Y = Box.Min.Y + 7.f + I * RowH;
		const bool bOn = I == Active;
		if (bOn) Metal(static_cast<int32>(OsdsUiPanel::EStyle::Aluminium), X, Y - 7.f, Box.GetSize().X, RowH - 4.f, 10.f);
		const FLinearColor Ink = bOn ? OsdsTheme::Engraved() : Step.Done > 0 ? OsdsTheme::White() : OsdsTheme::Mist();
		TArray<FCanvasUVTri> Mark;
		const float Mx = X + 36.f, My = Y + 22.f;
		if (Step.IsDone())
		{
			Stroke(Mark, At(Mx - 11.f, My + 1.f), At(Mx - 3.f, My + 9.f), 5.f * Page.S, Fade(OsdsTheme::Amber()));
			Stroke(Mark, At(Mx - 4.f, My + 9.f), At(Mx + 12.f, My - 9.f), 5.f * Page.S, Fade(OsdsTheme::Amber()));
		}
		else
		{
			Ring(Mark, At(Mx, My), 10.5f * Page.S, 3.f * Page.S, 0.0, UE_DOUBLE_TWO_PI, Fade(bOn ? OsdsTheme::EngravedSoft() : OsdsTheme::Mist(), bOn ? 1.f : 0.5f), 32);
			const double Part = Step.Total > 0 ? double(Step.Done) / Step.Total : 0.0;
			if (Part > 0.0) Ring(Mark, At(Mx, My), 3.5f * Page.S, 7.f * Page.S, -UE_DOUBLE_HALF_PI, -UE_DOUBLE_HALF_PI + UE_DOUBLE_TWO_PI * Part, Fade(bOn ? OsdsTheme::Engraved() : OsdsTheme::Mist()), 24);
		}
		Tris(MoveTemp(Mark));
		Text(OsdsLoadingSteps::Name(I, bJet), EWeight::Bold, 34.f, X + 72.f, Y + 4.f, Ink);
		// No total yet (the map's frame is not set): no number, rather than "0 of 0".
		if (Step.Total > 0) Text(FString::Printf(TEXT("%d of %d"), FMath::Min(Step.Done, Step.Total), Step.Total), EWeight::SemiBold, 30.f, Box.Max.X - 26.f, Y + 7.f, bOn ? OsdsTheme::Engraved() : OsdsTheme::Mist(), 2);
	}
}

void FOsdsLoadingScreen::DrawDial(const OsdsLoadingSteps::FSteps& Steps, const AOsdsGameMode& Mode, double NowS, bool bMotion)
{
	const FVector2D C = At(DialAt().X, DialAt().Y);
	const float S = Page.S, DialR = DialRadius();
	if (!Bezel.IsValid())
	{
		// A turned metal ring, the light running round it, and the dark face.
		BezelAlpha = 1.f;
		TArray<FCanvasUVTri> List;
		constexpr int32 Around = 120;
		auto Light = [](double Angle)
		{
			const double Wide = FMath::Max(0.0, FMath::Cos(2.0 * (Angle + 0.95))), Thin = FMath::Max(0.0, FMath::Cos(2.0 * (Angle - 0.5)));
			return static_cast<float>(0.16 + 0.30 * FMath::Pow(Wide, 3.0) + 0.10 * FMath::Pow(Thin, 8.0));
		};
		auto Shade = [](float L, float A) { return FLinearColor(L * 0.97f, L, L * 1.02f, A); };
		struct FBand { float Outer, Inner, OuterGain, InnerGain, OuterA; };
		// Outer edge fading out over a pixel, the bright chamfer, the brushed ring, a groove, the inner lip.
		const FBand Bands[] = {
			{ DialR + 0.5f / S, DialR - 0.5f / S, 1.6f, 1.6f, 0.f }, { DialR - 0.5f / S, DialR - 4.f, 1.6f, 1.4f, 1.f }, { DialR - 4.f, DialR - 13.f, 1.f, 1.f, 1.f },
			{ DialR - 13.f, DialR - 15.f, 0.12f, 0.12f, 1.f } };
		for (int32 I = 0; I < Around; ++I)
		{
			const double A0 = UE_DOUBLE_TWO_PI * I / Around, A1 = UE_DOUBLE_TWO_PI * (I + 1) / Around;
			for (const FBand& Band : Bands)
			{
				Quad(List, OnCircle(C, A0, Band.Outer * S), Shade(Light(A0) * Band.OuterGain, Band.OuterA), OnCircle(C, A1, Band.Outer * S), Shade(Light(A1) * Band.OuterGain, Band.OuterA),
					OnCircle(C, A1, Band.Inner * S), Shade(Light(A1) * Band.InnerGain, 1.f), OnCircle(C, A0, Band.Inner * S), Shade(Light(A0) * Band.InnerGain, 1.f));
			}
			const FLinearColor Rim = Shade(0.0035f, 1.f);
			List.Add(Tri(C, Shade(0.0095f, 1.f), OnCircle(C, A0, (DialR - 15.f) * S), Rim, OnCircle(C, A1, (DialR - 15.f) * S), Rim));
		}
		Bezel = MakeShared<FCanvasTriangleItem>(List, GWhiteTexture);
		Bezel->BlendMode = SE_BLEND_Translucent;
	}
	SetAlpha(Bezel->TriangleList, BezelAlpha, Alpha);
	Canvas->DrawItem(*Bezel);

	// One mark for every part there is, clockwise from the top in the order of the list. A lit one is longer too, so color alone says nothing.
	TArray<FCanvasUVTri> Marks;
	for (int32 I = 0; I < OsdsLoadingSteps::Count; ++I)
	{
		const OsdsLoadingSteps::FStep& Step = Steps.Steps[I];
		const double From = FMath::DegreesToRadians(-90.0 + 60.0 * I + 4.0), To = FMath::DegreesToRadians(-90.0 + 60.0 * (I + 1) - 4.0);
		const int32 N = FMath::Clamp(Step.Total, 1, 60);
		// A long track has more tiles than there is room for marks: then a mark stands for more than one, and lights when all of them are done.
		const int32 Lit = Step.Total > N ? Step.Done * N / Step.Total : Step.Done;
		const double Gap = FMath::Min(0.012, 0.25 * (To - From) / N);
		for (int32 K = 0; K < N; ++K)
		{
			const bool bLit = K < Lit;
			const float In = bLit ? TickIn : TickIn + 9.f;
			Ring(Marks, C, (In + TickOut) * 0.5f * S, (TickOut - In) * S, FMath::Lerp(From, To, double(K) / N) + Gap * 0.5, FMath::Lerp(From, To, double(K + 1) / N) - Gap * 0.5,
				Fade(!bLit ? Unlit() : Step.IsDone() ? OsdsTheme::White() : OsdsTheme::Amber()), FMath::Max(1, 12 / N));
		}
	}
	Tris(MoveTemp(Marks));

	// Roads that came in are not looked for again while the screen fades out: the drive has begun, and nothing new is made then.
	const AOsdsWorldStreamer* Stream = Mode.GetStreamer();
	if (Alpha >= 1.f && Stream && Stream->GetFrame().IsValid()) DrawRoads(*Stream, Mode.GetStartCm(), Mode.GetStartRadius(), NowS, bMotion);
	for (TPair<FIntPoint, FTileDrawing>& Pair : Tiles)
	{
		FTileDrawing& Drawn = Pair.Value;
		if (!Drawn.Item.IsValid()) continue;
		SetAlpha(Drawn.Item->TriangleList, Drawn.Alpha, static_cast<float>(FMath::Clamp((NowS - Drawn.SinceS) / FadeInS, 0.05, 1.0)) * Alpha);
		Canvas->DrawItem(*Drawn.Item);
	}

	// Where the drive starts.
	if (ViewHalf <= 0.0 || StartAt.Size() > MapR) return;
	const FVector2D Here = C + StartAt * S;
	TArray<FCanvasUVTri> Place;
	const float Beat = bMotion ? static_cast<float>(FMath::Frac((NowS - BeganS) / 1.8)) : 0.35f;
	Ring(Place, Here, (12.f + 18.f * Beat) * S, 2.5f * S, 0.0, UE_DOUBLE_TWO_PI, Fade(OsdsTheme::Amber(), 0.7f * (1.f - Beat)), 40);
	Ring(Place, Here, 6.f * S, 12.f * S, 0.0, UE_DOUBLE_TWO_PI, Fade(Night()), 24);
	Ring(Place, Here, 4.f * S, 8.f * S, 0.0, UE_DOUBLE_TWO_PI, Fade(bTrackView ? OsdsTheme::White() : OsdsTheme::Amber()), 24); // white on the amber track
	Tris(MoveTemp(Place));
}

void FOsdsLoadingScreen::DrawRoads(const AOsdsWorldStreamer& Stream, const FVector& StartCm, int32 Radius, double NowS, bool bMotion)
{
	const TSet<FIntPoint> Wanted = Stream.StartTiles(StartCm, Radius);
	const FVector2d Start = Stream.GetFrame().WorldCmToTileCoord(FVector2d(StartCm.X, StartCm.Y));
	const bool bTrack = Stream.NumHeld() > 0;
	FVector2d Centre = Start;
	double Half = Radius > 0 ? RingHalf : 0.6;
	if (bTrack)
	{
		// The whole track.
		FBox2d Box(ForceInit);
		for (const FIntPoint& T : Wanted) { Box += FVector2d(T.X, T.Y); Box += FVector2d(T.X + 1.0, T.Y + 1.0); }
		Centre = Box.GetCenter();
		Half = FMath::Max(Box.GetExtent().GetMax(), 0.5);
	}
	const OsdsStartProgress::FBookPtr Now = Stream.GetStartBook();
	if (Now != Book || !Centre.Equals(ViewCentre, 1e-4) || !FMath::IsNearlyEqual(Half, ViewHalf, 1e-4))
	{
		Book = Now;
		ViewCentre = Centre;
		ViewHalf = Half;
		Tiles.Reset();
	}
	bTrackView = bTrack;
	StartAt = FVector2D(Start - ViewCentre) * (MapR / ViewHalf);
	if (!Book.IsValid()) return;

	const FVector2D C = At(DialAt().X, DialAt().Y);
	const double Px = MapR * Page.S / ViewHalf;
	const int32 Room = MaxPieces / FMath::Max(Wanted.Num(), 1);
	for (const FIntPoint& T : Wanted)
	{
		if (Tiles.Contains(T)) continue;
		const TSharedPtr<const OsdsStartProgress::FRoads, ESPMode::ThreadSafe> Roads = Book->RoadsOf(T);
		if (!Roads.IsValid()) continue;
		// Made once, when the tile's map is there; after that only its alpha changes.
		FTileDrawing& Drawn = Tiles.Add(T);
		Drawn.SinceS = bMotion ? NowS : NowS - FadeInS;
		TArray<FCanvasUVTri> List;
		int32 Used = 0, Last = 0;
		while (Last < Roads->Num() && Used < Room) Used += (*Roads)[Last++].Points.Num() - 1;
		// Main roads come first in the book and are drawn last, over the streets.
		for (int32 I = Last - 1; I >= 0; --I)
		{
			const OsdsStartProgress::FRoad& Road = (*Roads)[I];
			const FRoadLook Look = RoadLook(Road.Kind, bTrack);
			for (int32 K = 0; K + 1 < Road.Points.Num(); ++K)
			{
				FVector2D A = C + (FVector2D(double(T.X) + Road.Points[K].X, double(T.Y) + Road.Points[K].Y) - FVector2D(ViewCentre)) * Px;
				FVector2D B = C + (FVector2D(double(T.X) + Road.Points[K + 1].X, double(T.Y) + Road.Points[K + 1].Y) - FVector2D(ViewCentre)) * Px;
				if (ClipToCircle(A, B, C, MapR * Page.S)) Stroke(List, A, B, Look.WidthPx * Page.S, Look.Color);
			}
		}
		if (List.IsEmpty()) continue;
		Drawn.Item = MakeShared<FCanvasTriangleItem>(List, GWhiteTexture);
		Drawn.Item->BlendMode = SE_BLEND_Translucent;
	}
}

void FOsdsLoadingScreen::DrawPlate(const AOsdsGameMode::FLoading& Loading, double NowS)
{
	const FBox2f Box = PlateBox();
	Metal(static_cast<int32>(OsdsUiPanel::EStyle::Smoked), Box.Min.X, Box.Min.Y, Box.GetSize().X, Box.GetSize().Y, 14.f);
	const float X = Box.Min.X + 36.f, MaxW = Box.GetSize().X - 76.f;
	if (Loading.bCanDrive && Loading.Photos < Loading.PhotosTotal)
	{
		TArray<OsdsLoadingSteps::FPiece> Line;
		Line.Add({ TEXT("Press"), false });
		Line.Add({ bPadKeys ? TEXT("A") : TEXT("Enter"), true });
		for (const TCHAR* Word : { TEXT("to"), TEXT("drive"), TEXT("now.") }) Line.Add({ Word, false });
		Rich(Line, 36.f, X, Box.Min.Y + 22.f, 1000.f, OsdsTheme::White(), true);
		Text(FString::Printf(TEXT("The ground photos are still getting sharper: %d of %d%s. The rest comes in as you drive."), Loading.Photos, Loading.PhotosTotal,
			Loading.SecondsLeft >= 1.0 ? *FString::Printf(TEXT(", about %d s left"), FMath::CeilToInt(Loading.SecondsLeft)) : TEXT("")), EWeight::SemiBold, 28.f, X, Box.Min.Y + 76.f, OsdsTheme::Mist());
		constexpr float BarW = 456.f;
		const float BarX = Box.Max.X - 42.f - BarW, BarY = Box.Min.Y + 34.f;
		Rect(BarX, BarY, BarW, 12.f, Unlit());
		Rect(BarX, BarY, BarW * Loading.Photos / Loading.PhotosTotal, 12.f, OsdsTheme::Amber());
		return;
	}
	const TArray<int32> Mine = OsdsLoadingSteps::TipsFor(bPadKeys);
	if (Mine.IsEmpty()) return;
	const int32 Turn = FirstTip + FMath::FloorToInt32((NowS - BeganS) / OsdsLoadingSteps::TipSeconds);
	TArray<OsdsLoadingSteps::FPiece> Tip;
	// A key the player has taken away has no name: the next tip then.
	for (int32 I = 0; I < Mine.Num() && Tip.IsEmpty(); ++I) Tip = OsdsLoadingSteps::Pieces(OsdsLoadingSteps::Tips()[Mine[(Turn + I) % Mine.Num()]].Text, bPadKeys);
	const int32 Lines = Rich(Tip, 36.f, X, 0.f, MaxW, OsdsTheme::White(), false);
	Rich(Tip, 36.f, X, Box.Min.Y + 42.f - (Lines - 1) * 27.f, MaxW, OsdsTheme::White(), true);
}

void FOsdsLoadingScreen::Begin(double NowS)
{
	BeganS = NowS;
	Book.Reset();
	Tiles.Reset();
	Bezel.Reset();
	ViewHalf = 0.0;
	// Another tip first each time.
	FirstTip = static_cast<int32>(FPlatformTime::Cycles() & 0xFF);
}

void FOsdsLoadingScreen::Draw(UCanvas* InCanvas, const AOsdsGameMode& Mode, bool bPad, bool bGame, double NowS, float InAlpha)
{
	Canvas = InCanvas;
	if (!Canvas || !GWhiteTexture) return;
	Page = FPage::Fit(Canvas->ClipX, Canvas->ClipY);
	Alpha = InAlpha;
	bPadKeys = bPad;
	if (Page.S != DrawnPage.S || Page.X0 != DrawnPage.X0 || Page.Y0 != DrawnPage.Y0)
	{
		DrawnPage = Page;
		Tiles.Reset();
		Bezel.Reset();
	}
	const bool bMotion = HasMotion();
	const AOsdsGameMode::FLoading Loading = Mode.GetLoading();
	DrawBase();
	DrawTitle(Mode.GetPlace().Title);
	DrawSteps(Loading.Steps, Loading.bJet);
	const int32 Failed = Mode.GetStreamer() ? Mode.GetStreamer()->NumTilesFailed() : 0;
	const FString Status = Loading.RoadHuntStep > 0 ? FString(TEXT("No road right here. Looking further out."))
		: Failed > 0 ? FString::Printf(TEXT("%d %s of the map did not come. Trying again."), Failed, Failed == 1 ? TEXT("piece") : TEXT("pieces"))
		: Loading.Steps.Active() == OsdsLoadingSteps::Count ? FString(TEXT("Ready"))
		: FString::Printf(TEXT("Loading for %d %s"), FMath::FloorToInt32(NowS - BeganS), FMath::FloorToInt32(NowS - BeganS) == 1 ? TEXT("second") : TEXT("seconds"));
	Text(Status, EWeight::SemiBold, 28.f, StatusBox().Min.X + 2.f, StatusBox().Min.Y + 4.f, OsdsTheme::Mist());
	if (!bGame) DrawDial(Loading.Steps, Mode, NowS, bMotion);
	DrawPlate(Loading, NowS);

	// What else the player can do, then whose data this is.
	float X = ActionsBox().Min.X + 2.f;
	const float ActionY = ActionsBox().Min.Y + 6.f;
	auto Action = [this, &X, ActionY](const TArray<FString>& Keys, const TCHAR* Words)
	{
		for (const FString& Key : Keys) if (!Key.IsEmpty()) X += Cap(Key, X, ActionY, 26.f) + 10.f;
		X += Text(Words, EWeight::SemiBold, 26.f, X + 4.f, ActionY, OsdsTheme::White()) + 44.f;
	};
	Action({ bPad ? OsdsControls::Name(TEXT("ToggleAtlas"), OsdsControls::EDevice::Pad) : OsdsControls::Name(TEXT("FindPlace"), OsdsControls::EDevice::Keyboard) }, TEXT("Another place"));
	// The loading game reads these keys themselves, not the player's table.
	Action(bPad ? TArray<FString>{ TEXT("Left stick") } : TArray<FString>{ TEXT("W"), TEXT("S") }, TEXT("Play while you wait"));
	Text(Credits(), EWeight::Regular, SmallestPx, CreditsBox().Min.X + 2.f, CreditsBox().Min.Y + 4.f, OsdsTheme::Mist());
}
