// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsDriveHud.h"
#include "Gameplay/OsdsUiPanel.h"
#include "Gameplay/OsdsHudTextLog.h"

#include "CanvasItem.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/Canvas.h"
#include "Engine/Font.h"
#include "Fonts/CompositeFont.h"
#include "UObject/Package.h"
#include "Engine/World.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsEnvironmentSubsystem.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "Gameplay/OsdsFamousRoads.h"
#include "Gameplay/OsdsGameMode.h"
#include "Gameplay/OsdsHUD.h"
#include "Gameplay/OsdsLapBook.h"
#include "Gameplay/OsdsMedals.h"
#include "Gameplay/OsdsPlayerCameraManager.h"
#include "Gameplay/OsdsPlayerController.h"
#include "Gameplay/OsdsPreferences.h"
#include "Gameplay/OsdsRaceSubsystem.h"
#include "Gameplay/OsdsRouteSubsystem.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Presentation/OsdsCarMaterialLibrary.h"
#include "Presentation/OsdsCarPresentationComponent.h"
#include "Vehicle/CarDefinitionLoader.h"
#include "CanvasTypes.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Knowledge/OsdsPlaceGraphSubsystem.h"
#include "Live/OsdsLiveWorldSubsystem.h"
#include "Rendering/SlateRenderer.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTracks.h"
#include "World/OsdsTraffic.h"
#include "Vehicle/OsdsTyreHeat.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldTile.h"

using namespace OsdsTheme;

DEFINE_LOG_CATEGORY_STATIC(LogOsdsLap, Log, All);

static TAutoConsoleVariable<int32> CVarHudFitCheck(
	TEXT("osds.Hud.FitCheck"), 0,
	TEXT("1: log (HUDFIT) each HUD text that goes out of its card or onto another text or shape. For the HUD shots."));

static TAutoConsoleVariable<int32> CVarHudTyres(
	TEXT("osds.Hud.Tyres"), 2,
	TEXT("Tyre temperatures and pressures at the top right. 2: at a race track (with the lap timer), 1: always, 0: off."));

static TAutoConsoleVariable<int32> CVarHudLapTimer(
	TEXT("osds.Hud.LapTimer"), 1,
	TEXT("1: a lap timer at the top right while the car is at a race track or on a famous road. 0: off."));

static TAutoConsoleVariable<int32> CVarLapGhost(
	TEXT("osds.Lap.Ghost"), 1,
	TEXT("1: race a see-through ghost of this car's best lap at the track, or best run on the famous road (from the lap book). 0: none."));

static TAutoConsoleVariable<int32> CVarLapRoads(
	TEXT("osds.Lap.Roads"), 1,
	TEXT("1: time the four famous roads from their start line to their finish line, with a best time and a ghost. 0: race tracks only."));

namespace
{
	/** A track's line within this of the car switches its lap timer on (m); off again past LapTrackLeaveM. */
	constexpr double LapTrackReachM = 2500.0;  // estimate: a road course's far side is 1-2 km from its line
	constexpr double LapTrackLeaveM = 4000.0;
	/** A famous road's timer goes off when the car is this far from the road (m). */
	constexpr double LapRoadLeaveM = 2000.0;  // estimate: a look-out and back keeps it
	/** A kerb's width past the paved edge still counts as on the track (m). */
	constexpr double LapKerbM = 1.5;            // estimate: kerbs are 1-1.5 m wide
}

static TAutoConsoleVariable<int32> CVarHudLook(
	TEXT("osds.Hud.Look"), 1,
	TEXT("1: the guide-sign HUD with the GPS (2.0.2). 0: the earlier HUD."));

static TAutoConsoleVariable<int32> CVarHudMapAlways(
	TEXT("osds.Hud.MapAlways"), 0,
	TEXT("1: the round map is always on the HUD. 0: only while the GPS has a route (Settings > Map)."));

static TAutoConsoleVariable<int32> CVarHudMapLabels(
	TEXT("osds.Hud.MapLabels"), 1,
	TEXT("1: street names, route numbers and place names on the round map. 0: roads only."));

static TAutoConsoleVariable<int32> CVarHudRoadName(
	TEXT("osds.Hud.RoadName"), 1,
	TEXT("1: the name or number of the road the car is on, in a plate above the speed. 0: off."));

static TAutoConsoleVariable<float> CVarHudTestRestartHold(
	TEXT("osds.Hud.TestRestartHold"), 0.f,
	TEXT("Captures only: the HUD shows the hold-to-restart ring this full (0 to 1; 0: only while Recover is held)."));
static TAutoConsoleVariable<int32> CVarHudTestSpeed(
	TEXT("osds.Hud.TestSpeed"), -1,
	TEXT("Captures only: the HUD shows this speed instead of the car's (-1: the car's)."));

namespace
{
	FLinearColor A(FLinearColor C, float Alpha) { C.A *= Alpha; return C; }

	FCanvasUVTri Tri(const FVector2D& P0, const FVector2D& P1, const FVector2D& P2, const FLinearColor& Color)
	{
		FCanvasUVTri T;
		T.V0_Pos = P0; T.V1_Pos = P1; T.V2_Pos = P2;
		T.V0_UV = T.V1_UV = T.V2_UV = FVector2D::ZeroVector;
		T.V0_Color = T.V1_Color = T.V2_Color = Color;
		return T;
	}

	/** Clip segment A-B to a circle; false when nothing is inside. */
	bool ClipToCircle(FVector2D& A, FVector2D& B, const FVector2D& C, double R)
	{
		const FVector2D D = B - A, F = A - C;
		const double a = D.SizeSquared(), b = 2.0 * FVector2D::DotProduct(F, D), c = F.SizeSquared() - R * R;
		if (a < 1e-9) return c <= 0.0;
		const double Disc = b * b - 4.0 * a * c;
		if (Disc <= 0.0) return false;
		const double Sq = FMath::Sqrt(Disc);
		const double T0 = FMath::Max((-b - Sq) / (2.0 * a), 0.0), T1 = FMath::Min((-b + Sq) / (2.0 * a), 1.0);
		if (T0 >= T1) return false;
		const FVector2D A0 = A;
		A = A0 + D * T0;
		B = A0 + D * T1;
		return true;
	}

	bool IsTurn(EOsdsTurn T)
	{
		return T != EOsdsTurn::Continue && T != EOsdsTurn::Depart && T != EOsdsTurn::Arrive;
	}

	bool IsRightTurn(EOsdsTurn T)
	{
		return T == EOsdsTurn::Right || T == EOsdsTurn::SlightRight || T == EOsdsTurn::SharpRight;
	}
}

bool FOsdsDriveHud::IsEnabled()
{
	return CVarHudLook.GetValueOnGameThread() != 0;
}

bool FOsdsDriveHud::IsMapAlways()
{
	return CVarHudMapAlways.GetValueOnGameThread() != 0;
}

void FOsdsDriveHud::SetMapAlways(bool bAlways, bool bRemember)
{
	CVarHudMapAlways->Set(bAlways ? 1 : 0, ECVF_SetByCode);
	if (bRemember) OsdsPreferences::SetBool(TEXT("hud_map_always"), bAlways);
}

bool FOsdsDriveHud::IsCockpitView(const AOsdsHUD& Hud)
{
	const AOsdsPlayerCameraManager* Camera = Hud.PlayerOwner ? Cast<AOsdsPlayerCameraManager>(Hud.PlayerOwner->PlayerCameraManager) : nullptr;
	return Camera && Camera->GetShownView() == EOsdsView::Driver;
}

FDateTime FOsdsDriveHud::LocalTime(const UWorld* World, double Lon)
{
	// One clock for the HUD, the menu, the dashboard and the traffic: the environment's.
	if (const UOsdsEnvironmentSubsystem* Env = UOsdsEnvironmentSubsystem::Get(World))
	{
		if (const AOsdsEnvironment* Sky = Env->GetEnvironment()) return Sky->GetLocalTime();
	}
	return FDateTime::UtcNow() + FTimespan::FromHours(static_cast<double>(FMath::RoundToInt(Lon / 15.0)));
}

// ------------------------------------------------------------------ canvas helpers

void FOsdsDriveHud::Rect(float X, float Y, float W, float H, const FLinearColor& Color)
{
	NoteFit(FBox2D(FVector2D(X, Y), FVector2D(X + W, Y + H)), FString());
	FCanvasTileItem Item(FVector2D(X, Y), FVector2D(W, H), Color);
	Item.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Item);
}

void FOsdsDriveHud::Panel(float X, float Y, float W, float H, float R, float Alpha, bool bMetal)
{
	const OsdsUiPanel::EStyle Style = bMetal ? OsdsUiPanel::EStyle::Aluminium : OsdsUiPanel::EStyle::Smoked;
	if (!OsdsUiPanel::Draw(Canvas, Style, X, Y, W, H, R, Alpha, Scale))
	{
		RoundRect(X, Y, W, H, R, bMetal ? A(White(), Alpha) : Glass(0.78f * Alpha));
		return;
	}
	NoteFit(FBox2D(FVector2D(X, Y), FVector2D(X + W, Y + H)), FString());
}

void FOsdsDriveHud::RoundRect(float X, float Y, float W, float H, float R, const FLinearColor& Color)
{
	NoteFit(FBox2D(FVector2D(X, Y), FVector2D(X + W, Y + H)), FString());
	R = FMath::Min(R, FMath::Min(W, H) * 0.5f);
	TArray<FCanvasUVTri> Tris;
	auto Box = [&](float X0, float Y0, float X1, float Y1)
	{
		Tris.Add(Tri(FVector2D(X0, Y0), FVector2D(X1, Y0), FVector2D(X1, Y1), Color));
		Tris.Add(Tri(FVector2D(X0, Y0), FVector2D(X1, Y1), FVector2D(X0, Y1), Color));
	};
	Box(X + R, Y, X + W - R, Y + H);
	Box(X, Y + R, X + R, Y + H - R);
	Box(X + W - R, Y + R, X + W, Y + H - R);
	const FVector2D Corners[4] = { FVector2D(X + R, Y + R), FVector2D(X + W - R, Y + R), FVector2D(X + W - R, Y + H - R), FVector2D(X + R, Y + H - R) };
	for (int32 k = 0; k < 4; ++k)
	{
		const double Start = UE_DOUBLE_PI + k * UE_DOUBLE_HALF_PI;
		for (int32 i = 0; i < 6; ++i)
		{
			const double T0 = Start + UE_DOUBLE_HALF_PI * i / 6.0, T1 = Start + UE_DOUBLE_HALF_PI * (i + 1) / 6.0;
			Tris.Add(Tri(Corners[k], Corners[k] + FVector2D(FMath::Cos(T0), FMath::Sin(T0)) * R, Corners[k] + FVector2D(FMath::Cos(T1), FMath::Sin(T1)) * R, Color));
		}
	}
	FCanvasTriangleItem Item(Tris, GWhiteTexture);
	Item.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Item);
}

void FOsdsDriveHud::Disc(const FVector2D& C, float R, const FLinearColor& Color, int32 Segments)
{
	TArray<FCanvasUVTri> Tris;
	for (int32 i = 0; i < Segments; ++i)
	{
		const double T0 = UE_DOUBLE_TWO_PI * i / Segments, T1 = UE_DOUBLE_TWO_PI * (i + 1) / Segments;
		Tris.Add(Tri(C, C + FVector2D(FMath::Cos(T0), FMath::Sin(T0)) * R, C + FVector2D(FMath::Cos(T1), FMath::Sin(T1)) * R, Color));
	}
	FCanvasTriangleItem Item(Tris, GWhiteTexture);
	Item.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Item);
}

void FOsdsDriveHud::Quad(const FVector2D& Q0, const FVector2D& Q1, const FVector2D& Q2, const FVector2D& Q3, const FLinearColor& Color)
{
	TArray<FCanvasUVTri> Tris = { Tri(Q0, Q1, Q2, Color), Tri(Q0, Q2, Q3, Color) };
	FCanvasTriangleItem Item(Tris, GWhiteTexture);
	Item.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Item);
}

void FOsdsDriveHud::Line(const FVector2D& P0, const FVector2D& P1, const FLinearColor& Color, float Thickness)
{
	// A quad, so a thick line has square ends and no gaps at joins under round caps.
	const FVector2D D = (P1 - P0).GetSafeNormal();
	if (D.IsNearlyZero()) return;
	const FVector2D N(-D.Y * Thickness * 0.5, D.X * Thickness * 0.5);
	Quad(P0 + N, P1 + N, P1 - N, P0 - N, Color);
}

void FOsdsDriveHud::Strokes(const TArray<TArray<FVector2D>>& In, const FVector2D& Origin, float Size, const FLinearColor& Color, float Thickness)
{
	for (const TArray<FVector2D>& Stroke : In)
	{
		for (int32 i = 0; i + 1 < Stroke.Num(); ++i)
		{
			Line(Origin + Stroke[i] * Size, Origin + Stroke[i + 1] * Size, Color, Thickness);
		}
		// Round the joins.
		for (int32 i = 1; i + 1 < Stroke.Num(); ++i) Disc(Origin + Stroke[i] * Size, Thickness * 0.5f, Color, 10);
	}
}

namespace OsdsHudFonts
{
	UFont* Get(EWeight Weight)
	{
		static UFont* Fonts[5] = { nullptr, nullptr, nullptr, nullptr, nullptr };
		UFont*& Slot = Fonts[static_cast<int32>(Weight)];
		if (!Slot)
		{
			Slot = NewObject<UFont>(GetTransientPackage());
			// Kept for the whole run: the HUD draws with it every frame.
			Slot->AddToRoot();
			Slot->FontCacheType = EFontCacheType::Runtime;
			Slot->LegacyFontSize = 24;
			if (HasOverpass())
			{
				Slot->CompositeFont = FCompositeFont(FName(TEXT("OverpassHud")), FontPath(Weight), EFontHinting::Default, EFontLoadingPolicy::LazyLoad);
			}
			else if (const UFont* Roboto = LoadObject<UFont>(nullptr, TEXT("/Engine/EngineFonts/Roboto.Roboto")))
			{
				Slot->CompositeFont = Roboto->CompositeFont;
			}
		}
		return Slot;
	}
}

namespace
{
	/**
	 * The font at the size it is drawn (0.75 pt a pixel, the screen's pixels at the HUD scale),
	 * whole points. The canvas rasterises a runtime font at its font info's size; the item's
	 * Scale only stretches that bitmap, which is what blurred the 132 px speed (a 24 pt glyph
	 * stretched about four times).
	 */
	FSlateFontInfo HudFontInfo(EWeight Weight, float ScaledPx)
	{
		return FSlateFontInfo(OsdsHudFonts::Get(Weight), FMath::Max(1.f, FMath::RoundToFloat(ScaledPx * 0.75f)));
	}
}

FString FOsdsDriveHud::FitText(const FString& Text, EWeight Weight, float Px, float MaxW) const
{
	if (MaxW <= 0.f) return FString();
	if (Measure(Text, Weight, Px).X <= MaxW) return Text;
	// The longest start of the text that fits with the ellipsis after it.
	int32 Lo = 0, Hi = Text.Len();
	while (Lo < Hi)
	{
		const int32 Mid = (Lo + Hi + 1) / 2;
		if (Measure(Text.Left(Mid).TrimEnd() + TEXT("\u2026"), Weight, Px).X <= MaxW) Lo = Mid; else Hi = Mid - 1;
	}
	return Lo > 0 ? Text.Left(Lo).TrimEnd() + TEXT("\u2026") : FString();
}

FVector2D FOsdsDriveHud::Measure(const FString& Text, EWeight Weight, float Px) const
{
	if (Text.IsEmpty() || !Canvas || !FSlateApplication::IsInitialized()) return FVector2D::ZeroVector;
	const TSharedRef<FSlateFontMeasure> FontMeasure = FSlateApplication::Get().GetRenderer()->GetFontMeasureService();
	return FontMeasure->Measure(Text, HudFontInfo(Weight, P(Px)), 1.f);
}

FVector2D FOsdsDriveHud::MeasureTabular(const FString& Text, EWeight Weight, float Px) const
{
	if (Text.IsEmpty()) return FVector2D::ZeroVector;
	const double Digit = Measure(TEXT("0"), Weight, Px).X;
	double W = 0.0;
	for (const TCHAR Ch : Text) W += FChar::IsDigit(Ch) ? Digit : Measure(FString(1, &Ch), Weight, Px).X;
	return FVector2D(W, Measure(Text, Weight, Px).Y);
}

float FOsdsDriveHud::TextAt(const FString& Text, EWeight Weight, float Px, float X, float Y, const FLinearColor& Color, int32 Align, bool bTabular, bool bShadow)
{
	if (Text.IsEmpty() || !Canvas) return 0.f;
	OsdsHudTextLog::Note(Text);
	const FSlateFontInfo FontInfo = HudFontInfo(Weight, P(Px));
	// A hard shadow: whole pixels (at least 2) straight down, nearly opaque.
	const float ShadowPx = FMath::Max(2.f, FMath::RoundToFloat(P(2.f)));
	auto Item = [&](const FString& Part, float AtX)
	{
		// On whole pixels: a glyph between pixels is filtered soft.
		FCanvasTextItem T(FVector2D(FMath::RoundToFloat(AtX), FMath::RoundToFloat(Y)), FText::FromString(Part), FontInfo, Color);
		if (bShadow) T.EnableShadow(FLinearColor(0.f, 0.f, 0.f, 0.85f * Color.A), FVector2D(0.f, ShadowPx));
		Canvas->DrawItem(T);
	};
	if (!bTabular)
	{
		const float W = Measure(Text, Weight, Px).X;
		const float Left = Align == 0 ? X : Align == 1 ? X - W * 0.5f : X - W;
		Item(Text, Left);
		NoteFit(FBox2D(FVector2D(Left, Y), FVector2D(Left + W, Y + Measure(Text, Weight, Px).Y)), Text);
		return W;
	}
	// One width for every digit, so the speed does not jitter as it changes.
	const float Digit = Measure(TEXT("0"), Weight, Px).X;
	const FVector2D Size = MeasureTabular(Text, Weight, Px);
	const float W = Size.X;
	float At = Align == 0 ? X : Align == 1 ? X - W * 0.5f : X - W;
	NoteFit(FBox2D(FVector2D(At, Y), FVector2D(At + W, Y + Size.Y)), Text);
	for (const TCHAR Ch : Text)
	{
		const FString One(1, &Ch);
		const float Own = Measure(One, Weight, Px).X;
		const float Cell = FChar::IsDigit(Ch) ? Digit : Own;
		Item(One, At + (Cell - Own) * 0.5f);
		At += Cell;
	}
	return W;
}

// ------------------------------------------------------------------ the text fit check

void FOsdsDriveHud::NoteFit(const FBox2D& Box, const FString& Text)
{
	if (bFitPaused || CVarHudFitCheck.GetValueOnGameThread() <= 0) return;
	// Thin lines and small dots are not cards: they hold no text.
	if (Text.IsEmpty() && (Box.GetSize().X < P(4.f) || Box.GetSize().Y < P(4.f))) return;
	FitRects.Add({ Box, Text });
}

void FOsdsDriveHud::CheckFit()
{
	if (FitRects.IsEmpty() || !Canvas) { FitRects.Reset(); return; }
	// The glyph box of a font has some air above and below the letters: 1 px and 12 % of the height are let through.
	auto Ink = [&](const FBox2D& B)
	{
		const float Air = B.GetSize().Y * 0.12f;
		return FBox2D(FVector2D(B.Min.X + 1.f, B.Min.Y + Air), FVector2D(B.Max.X - 1.f, B.Max.Y - Air));
	};
	auto Overlaps = [](const FBox2D& A, const FBox2D& B)
	{
		return A.Min.X < B.Max.X && B.Min.X < A.Max.X && A.Min.Y < B.Max.Y && B.Min.Y < A.Max.Y;
	};
	auto Inside = [](const FBox2D& Inner, const FBox2D& Outer)
	{
		return Inner.Min.X >= Outer.Min.X && Inner.Min.Y >= Outer.Min.Y && Inner.Max.X <= Outer.Max.X && Inner.Max.Y <= Outer.Max.Y;
	};
	auto Log = [&](const FString& Line)
	{
		if (FitLogged.Contains(Line) || FitLogged.Num() > 512) return;
		FitLogged.Add(Line);
		UE_LOG(LogTemp, Warning, TEXT("HUDFIT %dx%d %s"), FMath::RoundToInt32(Canvas->ClipX), FMath::RoundToInt32(Canvas->ClipY), *Line);
	};
	const FBox2D Screen(FVector2D::ZeroVector, FVector2D(Canvas->ClipX, Canvas->ClipY));
	for (int32 i = 0; i < FitRects.Num(); ++i)
	{
		const FFitRect& T = FitRects[i];
		if (T.Text.IsEmpty()) continue;
		const FBox2D TI = Ink(T.Box);
		// Numbers change every frame: the log names the text with its digits as #.
		FString Name = T.Text;
		for (TCHAR& Ch : Name) if (FChar::IsDigit(Ch)) Ch = TEXT('#');
		if (!Inside(TI, Screen)) Log(FString::Printf(TEXT("off screen: \"%s\""), *Name));
		// Its card: the smallest box that holds the middle of the text.
		int32 Card = INDEX_NONE;
		for (int32 j = 0; j < FitRects.Num(); ++j)
		{
			const FFitRect& B = FitRects[j];
			if (!B.Text.IsEmpty() || !B.Box.IsInside(TI.GetCenter())) continue;
			if (Card == INDEX_NONE || B.Box.GetArea() < FitRects[Card].Box.GetArea()) Card = j;
		}
		if (Card != INDEX_NONE && !Inside(TI, FitRects[Card].Box))
		{
			const FBox2D& C = FitRects[Card].Box;
			Log(FString::Printf(TEXT("out of its card: \"%s\" text %.0f..%.0f x %.0f..%.0f, card %.0f..%.0f x %.0f..%.0f"), *Name,
				TI.Min.X, TI.Max.X, TI.Min.Y, TI.Max.Y, C.Min.X, C.Max.X, C.Min.Y, C.Max.Y));
		}
		for (int32 j = 0; j < FitRects.Num(); ++j)
		{
			if (j == i || j == Card) continue;
			const FFitRect& B = FitRects[j];
			if (B.Text.IsEmpty())
			{
				// A shape on the text: a bar or a badge in the same card, not a card that holds both.
				if (Overlaps(TI, B.Box) && !Inside(TI, B.Box) && (Card == INDEX_NONE || Inside(B.Box, FitRects[Card].Box)) && B.Box.GetArea() < TI.GetArea() * 40.f)
				{
					Log(FString::Printf(TEXT("on a shape: \"%s\" text %.0f..%.0f x %.0f..%.0f, shape %.0f..%.0f x %.0f..%.0f"), *Name,
						TI.Min.X, TI.Max.X, TI.Min.Y, TI.Max.Y, B.Box.Min.X, B.Box.Max.X, B.Box.Min.Y, B.Box.Max.Y));
				}
			}
			else if (j > i && B.Text != T.Text && Overlaps(TI, Ink(B.Box)))
			{
				FString Other = B.Text;
				for (TCHAR& Ch : Other) if (FChar::IsDigit(Ch)) Ch = TEXT('#');
				Log(FString::Printf(TEXT("on another text: \"%s\" and \"%s\""), *Name, *Other));
			}
		}
	}
	FitRects.Reset();
}

// ------------------------------------------------------------------ the frame

void FOsdsDriveHud::Draw(AOsdsHUD& Hud, float DeltaTimeS)
{
	Canvas = Hud.Canvas;
	if (!Canvas) return;
	CheckFit();
	Scale = Canvas->ClipY / 1080.f;
	Clock += DeltaTimeS;
	TopCornerReserveX = 0.f;
	UWorld* World = Hud.GetWorld();
	const UOsdsRouteSubsystem* Gps = UOsdsRouteSubsystem::Get(World);
	const bool bRoute = Gps && Gps->HasRoute();
	RouteAlpha = bRoute ? FMath::Min(1.f, RouteAlpha + DeltaTimeS * 2.f) : 0.f;
	const bool bShow = Hud.bHasVehicle && Hud.Level != EOsdsHudLevel::Off;
	// The clock keeps running with the HUD turned off (a driver who hides it still laps).
	if (Hud.bHasVehicle) UpdateLapTimer(Hud);
	if (Hud.bHasVehicle) UpdateTrackLine(Hud);
	else TrackLineAt = INDEX_NONE;
	// The start box works with the HUD turned off too (its paint is on the road).
	if (Hud.bHasVehicle && !Hud.bOnTestPad) UpdateStartBox(Hud, DeltaTimeS);
	else StartBoxDistM = -1.0;
	// The racing line lies on the road in the world: drawn every frame while the HUD shows, cleared otherwise.
	DrawTrackLine(Hud, bShow);

	if (bShow)
	{
		// No HUD card fades (a blind review: a fading card reads as a fault, and the map let the
		// Corvette's centre screen show through). Glance is the smaller card, always solid.
		const float Alpha = 1.f;
		if (bRoute) DrawRoadGuides(Hud, *Gps);
		// At a track, the next-corner card where the turn sign goes.
		if (!bRoute) DrawCornerCard(Hud);
		DrawRaceCentre(Hud);
		DrawStartBox(Hud);
		DrawSpeed(Hud, Alpha);
		DrawRoadName(Hud);
		DrawTyres(Hud, DrawRaceCard(Hud, DrawLapTimer(Hud)));
		DrawRoundMap(Hud, Gps, Alpha);
	}

	// A menu covers the top of the screen: the turn sign waits.
	const AOsdsPlayerController* Driver = Cast<AOsdsPlayerController>(Hud.PlayerOwner);
	if (Driver && Driver->IsOverlayOpen()) return;
	// Shown at any HUD level: it answers a button the driver is holding.
	if (Driver) DrawRestartHold(FMath::Max(Driver->GetRestartHoldFraction(), CVarHudTestRestartHold.GetValueOnGameThread()));
	float TopY = P(28.f);
	if (Gps && !Gps->GetRoute().GetArrivalMessage().IsEmpty())
	{
		DrawArrival(Gps->GetRoute().GetArrivalMessage());
		TopY += P(150.f);
	}
	else if (bRoute && Hud.Level != EOsdsHudLevel::Off)
	{
		DrawTurnSign(*Gps);
		TopY += P(150.f);
	}
	if (Gps && !Gps->GetStatus().IsEmpty())
	{
		DrawStatus(Gps->GetStatus(), TopY);
		TopY += P(58.f);
	}
	if (!Hud.Message.IsEmpty())
	{
		// Clear of the race card and the lap timer at the top right: a long race call lay over "P9/9".
		if (const UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(Hud.GetWorld()); Race && Race->IsOn()) TopY = FMath::Max(TopY, P(132.f));
		DrawMessage(Hud.Message, TopY);
	}
}

void FOsdsDriveHud::DrawRestartHold(float Fraction)
{
	if (Fraction <= 0.f || !Canvas) return;
	// Under the middle of the screen, clear of the road ahead and of the speed card.
	const FVector2D C(Canvas->ClipX * 0.5f, Canvas->ClipY * 0.66f);
	const float Outer = P(46.f), Inner = P(35.f);
	auto Arc = [&](float From, float To, const FLinearColor& Color)
	{
		// From the top, clockwise; 4.5 degrees a segment.
		const int32 Segments = FMath::Max(1, FMath::CeilToInt32((To - From) * 80.f));
		TArray<FCanvasUVTri> Tris;
		for (int32 i = 0; i < Segments; ++i)
		{
			const double T0 = UE_DOUBLE_TWO_PI * FMath::Lerp(From, To, float(i) / Segments) - UE_DOUBLE_HALF_PI;
			const double T1 = UE_DOUBLE_TWO_PI * FMath::Lerp(From, To, float(i + 1) / Segments) - UE_DOUBLE_HALF_PI;
			const FVector2D D0(FMath::Cos(T0), FMath::Sin(T0)), D1(FMath::Cos(T1), FMath::Sin(T1));
			Tris.Add(Tri(C + D0 * Inner, C + D0 * Outer, C + D1 * Outer, Color));
			Tris.Add(Tri(C + D0 * Inner, C + D1 * Outer, C + D1 * Inner, Color));
		}
		FCanvasTriangleItem Item(Tris, GWhiteTexture);
		Item.BlendMode = SE_BLEND_Translucent;
		Canvas->DrawItem(Item);
	};
	Disc(C, Outer + P(6.f), Glass(0.9f), 48);
	Arc(0.f, 1.f, A(Mist(), 0.35f));
	Arc(0.f, FMath::Clamp(Fraction, 0.f, 1.f), White());
	TextAt(TEXT("RESTART"), EWeight::Bold, 26.f, C.X, C.Y + Outer + P(14.f), White(), 1, false, true);
}

// ------------------------------------------------------------------ speed, gear, rev bar

void FOsdsDriveHud::DrawSpeed(AOsdsHUD& Hud, float Alpha)
{
	// At a race track the card is the full one at any HUD level: the g-g meter is race telemetry.
	const bool bFull = Hud.Level == EOsdsHudLevel::Full || IsOnTrackNow();
	const float X = P(56.f);
	const float Bottom = Canvas->ClipY - P(48.f);
	const float CardW = P(bFull ? 720.f : 470.f), CardH = P(bFull ? 236.f : 200.f);
	const float CardY = Bottom - CardH;
	Panel(X - P(24.f), CardY, CardW, CardH, P(16.f), Alpha);

	// The number: 132 px Overpass Black (900), three tabular digit cells, right-aligned. The
	// speed and the gear never fade: in Glance only the card and the small print do.
	const float NumberRight = X + Measure(TEXT("000"), EWeight::Black, 132.f).X;
	const float NumberY = CardY - P(6.f);
	const int32 TestSpeed = CVarHudTestSpeed.GetValueOnGameThread();
	const int32 Speed = TestSpeed >= 0 ? TestSpeed : Hud.Readout.Speed;
	TextAt(FString::FromInt(Speed), EWeight::Black, 132.f, NumberRight, NumberY, White(), 2, true);
	const float SideX = NumberRight + P(18.f);
	// A manual shift flashes the gear: 30 % larger and white, back to amber over 0.25 s.
	const double NowS = Hud.GetWorld() ? Hud.GetWorld()->GetRealTimeSeconds() : 0.0;
	if (Hud.Gear != Hud.DrawnGear)
	{
		if (Hud.DrawnGear != MIN_int32 && Hud.bManual) Hud.GearChangedAtS = NowS;
		Hud.DrawnGear = Hud.Gear;
	}
	const float GearFlash = static_cast<float>(FMath::Clamp(1.0 - (NowS - Hud.GearChangedAtS) / 0.25, 0.0, 1.0));
	TextAt(OsdsHudRules::GearText(Hud.Gear, Hud.bManual, Hud.bOneSpeed), EWeight::ExtraBold, 56.f * (1.f + 0.3f * GearFlash), SideX,
		CardY + P(26.f) - P(10.f) * GearFlash, FMath::Lerp(Amber(), White(), GearFlash));
	TextAt(OsdsSpeedUnits::Label(Hud.Readout.Units), EWeight::Bold, 26.f, SideX + P(2.f), CardY + P(94.f), A(Mist(), Alpha));
	if (Hud.bAbs)
	{
		const float W = Measure(TEXT("ABS"), EWeight::Black, 20.f).X + P(16.f);
		RoundRect(SideX + P(80.f), CardY + P(38.f), W, P(30.f), P(6.f), A(Amber(), Alpha));
		TextAt(TEXT("ABS"), EWeight::Black, 20.f, SideX + P(88.f), CardY + P(38.f), A(Engraved(), Alpha), 0, false, false);
	}
	// Stability control acting: its light flashes at 2 Hz, as the dash lamp does.
	if (Hud.bEsc && FMath::Frac(NowS * 4.0) < 0.5)
	{
		const float Left = SideX + P(80.f) + (Hud.bAbs ? Measure(TEXT("ABS"), EWeight::Black, 20.f).X + P(26.f) : 0.f);
		const float W = Measure(TEXT("ESC"), EWeight::Black, 20.f).X + P(16.f);
		RoundRect(Left, CardY + P(38.f), W, P(30.f), P(6.f), A(Amber(), Alpha));
		TextAt(TEXT("ESC"), EWeight::Black, 20.f, Left + P(8.f), CardY + P(38.f), A(Engraved(), Alpha), 0, false, false);
	}

	// The rev bar: up to 360 px, white fill, the red zone from the shift point to the redline. Its
	// label (and the boost label) goes after it, inside the card: left of the g-g meter on the full
	// card, 24 px in from the edge on the small one. The room is for the widest label, so the bar
	// does not change length as the revs change.
	const float CardRight = bFull ? X - P(24.f) + CardW - P(96.f) - P(72.f) - P(16.f) : X - P(24.f) + CardW - P(24.f);
	const float LabelW = FMath::Max3(Measure(TEXT("8888 rpm"), EWeight::SemiBold, 20.f).X,
		Hud.MaxBoostPsi > 0.0 ? Measure(TEXT("-88 inHg"), EWeight::SemiBold, 20.f).X : 0.f,
		Hud.MaxBoostPsi > 0.0 ? Measure(TEXT("88 psi"), EWeight::SemiBold, 20.f).X : 0.f);
	const float BarX = X, BarY = CardY + P(160.f), BarH = P(12.f);
	const float BarW = FMath::Clamp(CardRight - LabelW - P(14.f) - BarX, P(160.f), P(360.f));
	const double Redline = FMath::Max(Hud.RedlineRpm, 1000.0);
	const float Fill = static_cast<float>(FMath::Clamp(Hud.Rpm / Redline, 0.0, 1.0));
	const float Zone = static_cast<float>(FMath::Clamp((Hud.UpshiftRpm - 300.0) / Redline, 0.5, 0.97));
	RoundRect(BarX, BarY, BarW, BarH, BarH * 0.5f, A(FLinearColor(1.f, 1.f, 1.f, 0.18f), Alpha));
	RoundRect(BarX + BarW * Zone, BarY, BarW * (1.f - Zone), BarH, BarH * 0.5f, A(FLinearColor(RedZone().R, RedZone().G, RedZone().B, 0.45f), Alpha));
	if (Fill > 0.01f)
	{
		const FLinearColor FillColor = Fill >= Zone ? RedZone() : White();
		RoundRect(BarX, BarY, BarW * Fill, BarH, BarH * 0.5f, A(FillColor, Alpha));
	}
	TextAt(FString::Printf(TEXT("%d rpm"), Hud.Readout.Rpm), EWeight::SemiBold, 20.f, BarX + BarW + P(14.f), BarY - P(8.f), A(Mist(), Alpha));

	// The boost gauge, on a turbo car: a second bar under the revs, from -10 psi (vacuum, closed
	// throttle) to the full boost, the zero marked; the reading in psi beside it, as the dash gauge reads.
	if (Hud.MaxBoostPsi > 0.0)
	{
		const float GY = BarY + P(22.f), GH = P(8.f);
		const double Lo = -10.0, Hi = FMath::Max(Hud.MaxBoostPsi, 5.0) * 1.1;
		const float Zero = static_cast<float>(-Lo / (Hi - Lo));
		const float At = static_cast<float>(FMath::Clamp((Hud.BoostGaugePsi - Lo) / (Hi - Lo), 0.0, 1.0));
		RoundRect(BarX, GY, BarW, GH, GH * 0.5f, A(FLinearColor(1.f, 1.f, 1.f, 0.14f), Alpha));
		if (At > Zero + 0.005f)
		{
			RoundRect(BarX + BarW * Zero, GY, BarW * (At - Zero), GH, GH * 0.5f, A(Amber(), Alpha));
		}
		else if (At < Zero - 0.005f)
		{
			RoundRect(BarX + BarW * At, GY, BarW * (Zero - At), GH, GH * 0.5f, A(Mist(), Alpha));
		}
		RoundRect(BarX + BarW * Zero - P(1.f), GY - P(3.f), P(2.f), GH + P(6.f), P(1.f), A(White(), Alpha));
		const FString Psi = Hud.BoostGaugePsi >= 0.0 ? FString::Printf(TEXT("%.0f psi"), Hud.BoostGaugePsi)
			: FString::Printf(TEXT("%.0f inHg"), -Hud.BoostGaugePsi * 2.036);
		TextAt(Psi, EWeight::SemiBold, 20.f, BarX + BarW + P(14.f), GY - P(10.f), A(Hud.BoostGaugePsi > 0.5 ? Amber() : Mist(), Alpha));
	}

	if (bFull)
	{
		// Full: the car and the gearbox, and the g-g meter with the car's limits.
		const FString Mode = Hud.bManual ? TEXT("Manual") : TEXT("Automatic");
		TextAt(FString::Printf(TEXT("%s, %s"), *Hud.CarName, *Mode), EWeight::SemiBold, 21.f, BarX, BarY + P(Hud.MaxBoostPsi > 0.0 ? 44.f : 28.f), A(White(), Alpha));
		Hud.DrawGMeter(FVector2D(X - P(24.f) + CardW - P(96.f), CardY + CardH * 0.5f), P(72.f), Alpha);
	}
}

// ------------------------------------------------------------------ the turn sign

void FOsdsDriveHud::DrawTurnSign(const UOsdsRouteSubsystem& Gps)
{
	const FOsdsRoute& Route = Gps.GetRoute();
	const FOsdsRouteProgress& Progress = Route.GetProgress();
	const FOsdsRouteStep* Next = Route.GetStep(Progress.NextStep);
	if (!Next) return;
	const float Alpha = RouteAlpha;
	FString Number, Unit;
	OsdsRouteText::DistanceParts(Progress.ToNextStepM, Number, Unit);
	FString Instruction = OsdsRouteText::Instruction(Next->Turn, Next->Street);
	const FOsdsRouteStep* Then = Route.GetThenStep(500.0);

	const float H = P(132.f);
	const float ArrowW = H;
	// Centred, and clear of the map when it is in a top corner (the driver's seat).
	const float MaxW = Canvas->ClipX - FMath::Max(P(80.f), 2.f * TopCornerReserveX);
	const float NumberW = Measure(Number + TEXT(" ") + Unit, EWeight::ExtraBold, 56.f).X;
	float TextW = FMath::Max(Measure(Instruction, EWeight::Bold, 32.f).X, NumberW) + P(56.f);
	const FString ThenStreet = Then ? (Then->Street.IsEmpty() ? OsdsRouteText::TurnVerb(Then->Turn) : Then->Street) : FString();
	float ThenW = Then ? P(64.f) + P(44.f) + Measure(ThenStreet, EWeight::Bold, 26.f).X + P(40.f) : 0.f;
	// Too wide for the room (a small window, a long street name): the "Then" panel goes first,
	// then the instruction gets shorter, with an ellipsis. No text goes past the sign.
	if (ArrowW + TextW + ThenW > MaxW) { Then = nullptr; ThenW = 0.f; }
	if (ArrowW + TextW > MaxW)
	{
		Instruction = FitText(Instruction, EWeight::Bold, 32.f, MaxW - ArrowW - P(56.f));
		TextW = FMath::Max(Measure(Instruction, EWeight::Bold, 32.f).X, NumberW) + P(56.f);
	}
	const float W = FMath::Min(ArrowW + TextW + ThenW, MaxW);
	const float X = (Canvas->ClipX - W) * 0.5f, Y = P(28.f);

	Panel(X, Y, W, H, P(14.f), Alpha);
	const FLinearColor Border = A(White(), Alpha);
	// The turn after this one, past a milled line.
	if (Then) Line(FVector2D(X + W - ThenW, Y + P(20.f)), FVector2D(X + W - ThenW, Y + H - P(20.f)), A(Mist(), 0.6f * Alpha), P(2.f));

	TArray<TArray<FVector2D>> Arrow;
	TurnStrokes(Next->Turn, Arrow);
	Strokes(Arrow, FVector2D(X + P(22.f), Y + P(22.f)), H - P(44.f), Border, P(11.f));

	const float TX = X + ArrowW + P(8.f);
	const float NumW = TextAt(Number, EWeight::ExtraBold, 56.f, TX, Y + P(14.f), Border, 0, true);
	TextAt(Unit, EWeight::Bold, 30.f, TX + NumW + P(8.f), Y + P(36.f), Border);
	TextAt(Instruction, EWeight::Bold, 32.f, TX, Y + P(78.f), Border);

	if (Then)
	{
		const float CX = X + W - ThenW + P(20.f);
		TextAt(TEXT("Then"), EWeight::SemiBold, 22.f, CX, Y + P(50.f), A(FLinearColor(1.f, 1.f, 1.f, 0.8f), Alpha));
		TArray<TArray<FVector2D>> Small;
		TurnStrokes(Then->Turn, Small);
		Strokes(Small, FVector2D(CX + P(58.f), Y + P(44.f)), P(44.f), Border, P(5.f));
		TextAt(ThenStreet, EWeight::Bold, 26.f, CX + P(112.f), Y + P(48.f), Border);
	}
}

void FOsdsDriveHud::DrawArrival(const FString& Text)
{
	const float H = P(110.f);
	const float W = Measure(Text, EWeight::ExtraBold, 40.f).X + P(150.f);
	const float X = (Canvas->ClipX - W) * 0.5f, Y = P(28.f);
	Panel(X, Y, W, H, P(14.f));
	TArray<TArray<FVector2D>> Flag;
	IconStrokes(EIcon::Flag, Flag);
	Strokes(Flag, FVector2D(X + P(30.f), Y + P(25.f)), P(60.f), Amber(), P(6.f));
	TextAt(Text, EWeight::ExtraBold, 40.f, X + P(110.f), Y + P(30.f), White());
}

void FOsdsDriveHud::DrawStatus(const FString& Text, float Y)
{
	const FVector2D Size = Measure(Text, EWeight::SemiBold, 24.f);
	const float W = Size.X + P(48.f), H = P(46.f);
	const float X = (Canvas->ClipX - W) * 0.5f;
	Panel(X, Y, W, H, H * 0.5f);
	Disc(FVector2D(X + P(20.f), Y + H * 0.5f), P(6.f), A(Course(), 0.6f + 0.4f * FMath::Abs(FMath::Sin(static_cast<float>(Clock) * 3.f))));
	TextAt(Text, EWeight::SemiBold, 24.f, X + P(34.f), Y + P(8.f), White());
}

void FOsdsDriveHud::DrawMessage(const FString& Text, float Y)
{
	// At most half the screen wide: a long race call would run into the race card and the lap timer at the right.
	const float Most = Canvas->ClipX * 0.5f - P(48.f);
	TArray<FString> Words, Lines;
	if (Measure(Text, EWeight::SemiBold, 26.f).X <= Most) Lines.Add(Text);
	else Text.ParseIntoArray(Words, TEXT(" "));
	float Widest = 0.f;
	for (const FString& Word : Words)
	{
		const FString Longer = Lines.IsEmpty() ? Word : Lines.Last() + TEXT(" ") + Word;
		if (Lines.IsEmpty()) Lines.Add(Word);
		else if (Measure(Longer, EWeight::SemiBold, 26.f).X <= Most) Lines.Last() = Longer;
		else Lines.Add(Word);
	}
	for (const FString& Line : Lines) Widest = FMath::Max(Widest, float(Measure(Line, EWeight::SemiBold, 26.f).X));
	const float W = Widest + P(48.f), LineH = P(34.f), H = P(16.f) + Lines.Num() * LineH;
	Panel((Canvas->ClipX - W) * 0.5f, Y, W, H, P(12.f));
	for (int32 i = 0; i < Lines.Num(); ++i) TextAt(Lines[i], EWeight::SemiBold, 26.f, Canvas->ClipX * 0.5f, Y + P(9.f) + i * LineH, White(), 1);
}

// ------------------------------------------------------------------ chevrons and the arrow board

void FOsdsDriveHud::GatherStations(AOsdsHUD& Hud, const FVector2D& CarM)
{
	if (Clock - StationsTime < 0.5 && FVector2D::Distance(CarM, StationsAt) < 15.0) return;
	StationsTime = Clock;
	StationsAt = CarM;
	Stations.Reset();
	const AOsdsGameMode* Mode = Hud.GetWorld() ? Hud.GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	const AOsdsWorldStreamer* Stream = Mode ? Mode->GetStreamer() : nullptr;
	if (!Stream || !Stream->GetFrame().IsValid()) return;
	const FIntPoint Here = Stream->GetFrame().TileAtWorldCm(FVector(CarM * 100.0, 0.0));
	for (int32 dx = -1; dx <= 1; ++dx)
	{
		for (int32 dy = -1; dy <= 1; ++dy)
		{
			const AOsdsWorldTile* Tile = Stream->GetTile(Here + FIntPoint(dx, dy));
			const FOsdsTileBuild* Build = Tile ? Tile->GetBuild() : nullptr;
			if (!Build) continue;
			const FVector Origin = Tile->GetActorLocation();
			const FVector2D OriginM = FVector2D(Origin.X, Origin.Y) / 100.0;
			for (const FOsdsRibbon& Ribbon : Build->Roads.Ribbons)
			{
				for (const FOsdsRibbonStation& St : Ribbon.St)
				{
					const FVector2D C = OriginM + FVector2D(St.C.X, St.C.Y);
					if (FVector2D::DistSquared(C, CarM) > 160.0 * 160.0) continue;
					FStation S;
					S.St = St;
					S.C = C;
					S.TileZCm = Origin.Z;
					Stations.Add(S);
				}
			}
		}
	}
}

bool FOsdsDriveHud::RoadHeightCm(const FVector2D& PointM, double& OutZCm) const
{
	const FStation* Best = nullptr;
	double BestD = TNumericLimits<double>::Max();
	for (const FStation& S : Stations)
	{
		// Across the road counts less than along it: a junction's crossing road is not "under" the point.
		const FVector2D D = PointM - S.C;
		const double Lat = FVector2D::DotProduct(D, FVector2D(S.St.R.X, S.St.R.Y));
		const double Lon = FVector2D::DotProduct(D, FVector2D(S.St.T.X, S.St.T.Y));
		const double Out = FMath::Max(0.0, FMath::Abs(Lat) - S.St.HalfW);
		const double Score = Lon * Lon + Out * Out * 4.0;
		if (Score < BestD) { BestD = Score; Best = &S; }
	}
	if (!Best || BestD > 9.0 * 9.0) return false;
	const double L = FVector2D::DotProduct(PointM - Best->C, FVector2D(Best->St.R.X, Best->St.R.Y));
	OutZCm = Best->TileZCm + Best->St.Height(L) * 100.0;
	return true;
}

void FOsdsDriveHud::DrawRoadGuides(AOsdsHUD& Hud, const UOsdsRouteSubsystem& Gps)
{
	const APlayerController* PC = Hud.PlayerOwner;
	const APlayerCameraManager* Camera = PC ? PC->PlayerCameraManager : nullptr;
	FVector2D CarM;
	if (!Camera || !Gps.GetCarM(CarM)) return;
	const FOsdsRoute& Route = Gps.GetRoute();
	const FOsdsRouteProgress& Progress = Route.GetProgress();
	const FOsdsRouteLeg* Leg = Route.GetLeg();
	if (!Leg || Leg->CumM.Num() < 2) return;
	GatherStations(Hud, CarM);
	const FVector Eye = Camera->GetCameraLocation();
	const FVector Look = Camera->GetCameraRotation().Vector();
	auto Screen = [&](const FVector& WorldCm, FVector2D& Out)
	{
		if (FVector::DotProduct(WorldCm - Eye, Look) < 30.0) return false;
		const FVector S = Canvas->Project(WorldCm, false);
		Out = FVector2D(S.X, S.Y);
		return true;
	};

	// The driven lane: the car's own offset from the route line, smoothed and held inside the road.
	const float Dt = 1.f / 60.f;
	SmoothLateral += (static_cast<float>(Progress.LateralM) - SmoothLateral) * (1.f - FMath::Exp(-Dt / 0.4f));
	const double Lateral = FMath::Clamp(static_cast<double>(SmoothLateral), -6.0, 6.0);

	// Chevrons every 4 m of the route (fixed to the road like paint), 5 to 60 m ahead, fading.
	const double Along = Progress.AlongM;
	const double LegEnd = Leg->CumM.Last();
	for (double S = FMath::CeilToDouble((Along + 5.0) / 4.0) * 4.0; S <= Along + 60.0 && S <= LegEnd - 2.0; S += 4.0)
	{
		FVector2D M, Dir;
		if (!Route.PointAt(S, M, Dir)) break;
		const FVector2D Right(-Dir.Y, Dir.X);
		const FVector2D C = M + Right * Lateral;
		double Z = 0.0;
		if (!RoadHeightCm(C, Z)) continue;
		const double Ahead = S - Along;
		const float Alpha = RouteAlpha * 0.88f * static_cast<float>(FMath::Clamp((Ahead - 5.0) / 5.0, 0.0, 1.0) * FMath::Clamp((60.0 - Ahead) / 25.0, 0.0, 1.0));
		if (Alpha <= 0.01f) continue;
		const double Half = 0.85, Depth = 0.45, Thick = 0.38;
		auto W = [&](const FVector2D& P2) { return FVector(P2.X * 100.0, P2.Y * 100.0, Z + 4.0); };
		const FVector2D Tip = C + Dir * Depth, LeftBack = C - Dir * Depth - Right * Half, RightBack = C - Dir * Depth + Right * Half;
		FVector2D S0, S1, S2, S3, S4, S5;
		if (!Screen(W(LeftBack), S0) || !Screen(W(Tip), S1) || !Screen(W(Tip - Dir * Thick), S2) || !Screen(W(LeftBack - Dir * Thick), S3)
			|| !Screen(W(RightBack), S4) || !Screen(W(RightBack - Dir * Thick), S5)) continue;
		const FLinearColor Color = A(Course(), Alpha);
		Quad(S0, S1, S2, S3, Color);
		Quad(S1, S4, S5, S2, Color);
	}

	// The arrow board at the corner of the next turn, beyond the junction, facing the car.
	const FOsdsRouteStep* Next = Route.GetStep(Progress.NextStep);
	if (!Next || !IsTurn(Next->Turn) || Progress.ToNextStepM > 220.0) return;
	FVector2D TurnM, OutDir, InM, InDir;
	if (!Route.PointAt(Next->AtM, TurnM, OutDir) || !Route.PointAt(FMath::Max(Next->AtM - 12.0, 0.0), InM, InDir)) return;
	InDir = (TurnM - InM).GetSafeNormal();
	if (InDir.IsNearlyZero()) return;
	const FVector2D InRight(-InDir.Y, InDir.X);
	const FVector2D Board = TurnM + InDir * 9.0 + InRight * (IsRightTurn(Next->Turn) ? 1.5 : -1.5);
	double Z = 0.0;
	if (!RoadHeightCm(TurnM, Z)) return;
	const float Alpha = RouteAlpha * static_cast<float>(FMath::Clamp((220.0 - Progress.ToNextStepM) / 70.0, 0.0, 1.0));
	const double HalfW = 1.4, Bottom = Z + 110.0, Height = 140.0;
	auto Corner = [&](double U, double V) { const FVector2D P2 = Board + InRight * ((U - 0.5) * 2.0 * HalfW); return FVector(P2.X * 100.0, P2.Y * 100.0, Bottom + V * Height); };
	FVector2D BL, BR, TR, TL, PostTop, PostFoot;
	if (!Screen(Corner(0, 0), BL) || !Screen(Corner(1, 0), BR) || !Screen(Corner(1, 1), TR) || !Screen(Corner(0, 1), TL)
		|| !Screen(Corner(0.5, 0), PostTop) || !Screen(FVector(Board.X * 100.0, Board.Y * 100.0, Z), PostFoot)) return;
	Line(PostFoot, PostTop, A(FLinearColor(0.75f, 0.77f, 0.76f, 1.f), Alpha), FMath::Max(2.f, FVector2D::Distance(BL, BR) * 0.04f));
	Quad(BL, BR, TR, TL, A(Course(), Alpha));
	const float Edge = FMath::Max(1.5f, FVector2D::Distance(BL, BR) * 0.035f);
	const FLinearColor Ink = A(White(), Alpha);
	Line(BL, BR, Ink, Edge); Line(BR, TR, Ink, Edge); Line(TR, TL, Ink, Edge); Line(TL, BL, Ink, Edge);
	// Two chevrons pointing the way of the turn.
	const bool bRight = IsRightTurn(Next->Turn);
	for (int32 k = 0; k < 2; ++k)
	{
		const double U0 = 0.30 + 0.24 * k;
		const double Tip = bRight ? U0 + 0.14 : U0 - 0.14 + 0.28;
		const double Back = bRight ? U0 : U0 + 0.28;
		FVector2D P0, P1, P2;
		if (Screen(Corner(Back, 0.18), P0) && Screen(Corner(Tip, 0.5), P1) && Screen(Corner(Back, 0.82), P2))
		{
			Line(P0, P1, Ink, Edge * 2.2f);
			Line(P1, P2, Ink, Edge * 2.2f);
		}
	}
}

// ------------------------------------------------------------------ the round map

void FOsdsDriveHud::DrawRoundMap(AOsdsHUD& Hud, const UOsdsRouteSubsystem* Gps, float Alpha)
{
	const AOsdsGameMode* Mode = Hud.GetWorld() ? Hud.GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	const AOsdsWorldStreamer* Stream = Mode ? Mode->GetStreamer() : nullptr;
	const APawn* Car = Hud.GetOwningPawn();
	if (!Stream || !Car || !Stream->GetFrame().IsValid()) return;
	const bool bRoute = Gps && Gps->HasRoute();
	// Settings > Map: with a route only (the default), or always.
	const bool bDrawMap = bRoute || IsMapAlways();
	// From the driver's seat the bottom of the screen is the dash (gauges, clock, the centre
	// screen) and the rear-view mirror hangs at the top, centre to right (the Corvette's at the
	// top-right edge). The map goes to the top-left corner at 75 %, over the A-pillar and the
	// sky, inside the 5 % title-safe margin; the route lines go under it and the co-driver's card
	// to its right, below the turn sign. Checked in the Miata, Mustang and Corvette
	// (scripts/hud-shots.ps1). The other views keep the map at the bottom right.
	const bool bCockpit = IsCockpitView(Hud);
	const float R = P(165.f) * (bCockpit ? 0.75f : 1.f);
	const float SafeX = FMath::RoundToFloat(Canvas->ClipX * 0.05f), SafeY = FMath::RoundToFloat(Canvas->ClipY * 0.05f);
	const FVector2D Centre = bCockpit
		? FVector2D(FMath::RoundToFloat(SafeX + R), FMath::RoundToFloat(SafeY + R))
		: FVector2D(Canvas->ClipX - P(64.f) - R, Canvas->ClipY - P(bRoute ? 128.f : 56.f) - R);
	TopCornerReserveX = bCockpit && bDrawMap ? SafeX + 2.f * R + P(24.f) : 0.f;
	// The turn sign's bottom (DrawTurnSign: 28 + 132 px) and a gap.
	const float BelowSign = P(176.f);
	if (!bDrawMap)
	{
		// No map: the co-driver's card takes its corner.
		if (!Hud.bOnTestPad)
		{
			if (bCockpit) DrawPlaceCard(Hud, SafeX, SafeY, true, true);
			else DrawPlaceCard(Hud, Canvas->ClipX - P(64.f), Canvas->ClipY - P(56.f), false, false);
		}
		return;
	}
	// A turned aluminium bezel, as on a gauge.
	Panel(Centre.X - R - P(8.f), Centre.Y - R - P(8.f), 2.f * R + P(16.f), 2.f * R + P(16.f), R + P(8.f), Alpha, true);
	// An opaque backing: nothing behind the map (a screen, a sign) shows through its roads.
	Disc(Centre, R, A(Glass(1.f), Alpha), 64);

	static const float PxPerM[] = { 1.2f, 0.75f, 0.45f, 0.26f, 0.14f };
	const double S = PxPerM[FMath::Clamp(Hud.MinimapZoom, 0, 4)] * Scale;
	const FVector CarCm = Car->GetActorLocation();
	const FVector2D CarM(CarCm.X / 100.0, CarCm.Y / 100.0);
	const double Yaw = FMath::DegreesToRadians(Car->GetActorRotation().Yaw);
	const FVector2D F(FMath::Cos(Yaw), FMath::Sin(Yaw));
	const FVector2D Rt(-F.Y, F.X);
	// World north is -y (y runs south): the N on the rim.
	const FVector2D North = FVector2D(FVector2D::DotProduct(FVector2D(0.0, -1.0), Rt), -FVector2D::DotProduct(FVector2D(0.0, -1.0), F)).GetSafeNormal();
	const FVector2D NAt = Centre + North * (R - P(18.f));
	// The car sits a little below the centre, so more of the road ahead shows.
	const FVector2D CarAt = Centre + FVector2D(0.0, R * 0.22);
	auto ToScreen = [&](const FVector2D& WorldM)
	{
		const FVector2D D = WorldM - CarM;
		return CarAt + FVector2D(FVector2D::DotProduct(D, Rt), -FVector2D::DotProduct(D, F)) * S;
	};
	const double Clip = R - P(5.f);
	const double RangeM = (R * 2.0) / S;
	const FIntPoint Here = Stream->GetFrame().TileAtWorldCm(CarCm);
	for (int32 dx = -1; dx <= 1; ++dx)
	{
		for (int32 dy = -1; dy <= 1; ++dy)
		{
			const AOsdsWorldTile* Tile = Stream->GetTile(Here + FIntPoint(dx, dy));
			const FOsdsTileBuild* Build = Tile ? Tile->GetBuild() : nullptr;
			if (!Build) continue;
			const FVector2D Origin = FVector2D(Tile->GetActorLocation().X, Tile->GetActorLocation().Y) / 100.0;
			for (const FOsdsRibbon& Ribbon : Build->Roads.Ribbons)
			{
				if (Ribbon.St.Num() < 2) continue;
				const bool bWide = Ribbon.St[0].HalfW * 2.0 > 9.0;
				const FLinearColor Color = A(bWide ? FLinearColor(0.80f, 0.83f, 0.80f, 0.95f) : FLinearColor(0.58f, 0.63f, 0.60f, 0.9f), Alpha);
				const float Thick = FMath::Clamp(static_cast<float>(Ribbon.St[0].HalfW * 2.0 * 0.45 * S), P(2.f), P(9.f));
				for (int32 i = 0; i + 1 < Ribbon.St.Num(); ++i)
				{
					const FVector2D WA = Origin + FVector2D(Ribbon.St[i].C.X, Ribbon.St[i].C.Y);
					if (FVector2D::DistSquared(WA, CarM) > RangeM * RangeM) continue;
					FVector2D Pa = ToScreen(WA), Pb = ToScreen(Origin + FVector2D(Ribbon.St[i + 1].C.X, Ribbon.St[i + 1].C.Y));
					if (!ClipToCircle(Pa, Pb, Centre, Clip)) continue;
					Line(Pa, Pb, Color, Thick);
				}
			}
		}
	}

	if (bRoute)
	{
		// The course: the rest of the active leg bright, the later legs dimmer.
		const FOsdsRoute& Route = Gps->GetRoute();
		const TArray<FOsdsRouteLeg>& Legs = Route.GetLegs();
		for (int32 L = Route.GetActiveLeg(); L < Legs.Num(); ++L)
		{
			const FOsdsRouteLeg& Leg = Legs[L];
			const bool bActive = L == Route.GetActiveLeg();
			const FLinearColor Color = A(Course(), (bActive ? 1.f : 0.55f) * RouteAlpha);
			for (int32 i = 0; i + 1 < Leg.M.Num(); ++i)
			{
				if (bActive && Leg.CumM[i + 1] < Route.GetProgress().AlongM) continue;
				FVector2D Pa = ToScreen(bActive && Leg.CumM[i] < Route.GetProgress().AlongM ? CarM : Leg.M[i]);
				FVector2D Pb = ToScreen(Leg.M[i + 1]);
				if (!ClipToCircle(Pa, Pb, Centre, Clip)) continue;
				Line(Pa, Pb, Color, P(8.f));
				Disc(Pb, P(4.f), Color, 10);
			}
		}
		// Stops: amber discs with their numbers. A stop held on the rim moves along it, clear of the N.
		const TArray<FOsdsRouteStop>& Stops = Route.GetStops();
		for (int32 i = Route.GetActiveLeg() + 1; i < Stops.Num() && Legs.IsValidIndex(i - 1); ++i)
		{
			if (Legs[i - 1].M.Num() == 0) continue;
			FVector2D At = ToScreen(Legs[i - 1].M.Last());
			const FVector2D D = At - Centre;
			if (D.Size() > Clip - P(12.f)) At = Centre + D.GetSafeNormal() * (Clip - P(12.f));
			const FVector2D FromN = At - NAt;
			if (FromN.Size() < P(34.f))
			{
				// Turn the disc about the centre, away from the N, until 34 px are between them.
				const double Side = FVector2D::CrossProduct(North, (At - Centre).GetSafeNormal()) >= 0.0 ? 1.0 : -1.0;
				const double Ring = FMath::Max((At - Centre).Size(), 1.0);
				const double Need = 2.0 * FMath::Asin(FMath::Min(1.0, P(34.f) / (2.0 * Ring)));
				const double Angle = FMath::Atan2(North.Y, North.X) + Side * Need;
				At = Centre + FVector2D(FMath::Cos(Angle), FMath::Sin(Angle)) * Ring;
			}
			Disc(At, P(14.f), A(FLinearColor(0.06f, 0.07f, 0.08f, 0.9f), Alpha));
			Disc(At, P(11.f), A(Amber(), Alpha));
			TextAt(FString::FromInt(i), EWeight::Black, 16.f, At.X, At.Y - P(10.f), A(Engraved(), Alpha), 1, false, false);
		}
	}

	if (CVarHudMapLabels.GetValueOnGameThread() != 0 && !Hud.bOnTestPad)
	{
		OsdsMapLabels::FView View;
		View.CarM = CarM;
		View.Forward = F;
		View.Right = Rt;
		View.CarAt = CarAt;
		View.Centre = Centre;
		View.Radius = Clip;
		View.PxPerM = S;
		View.CarKeepClearPx = P(24.f);
		// The north marker on the rim.
		const FVector2D NorthDir = FVector2D(FVector2D::DotProduct(FVector2D(0.0, -1.0), Rt), -FVector2D::DotProduct(FVector2D(0.0, -1.0), F)).GetSafeNormal();
		View.KeepClear.Add({ Centre + NorthDir * (R - P(18.f)), P(14.f) });
		DrawMapLabels(*Stream, Here, View, FMath::Clamp(Hud.MinimapZoom, 0, 4), Alpha);
	}

	// The car: a white arrow pointing up.
	const FLinearColor Ink = A(White(), Alpha);
	const FVector2D Tip = CarAt + FVector2D(0.f, -P(15.f)), Left = CarAt + FVector2D(-P(11.f), P(11.f)), Right = CarAt + FVector2D(P(11.f), P(11.f)), Notch = CarAt + FVector2D(0.f, P(5.f));
	TArray<FCanvasUVTri> Arrow = { Tri(Tip, Right, Notch, Ink), Tri(Tip, Notch, Left, Ink) };
	FCanvasTriangleItem ArrowItem(Arrow, GWhiteTexture);
	ArrowItem.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(ArrowItem);
	// North on the rim (NAt is found before the stops, which keep clear of it).
	TextAt(TEXT("N"), EWeight::Black, 20.f, NAt.X, NAt.Y - P(12.f), A(Mist(), Alpha), 1);

	if (bRoute)
	{
		const FOsdsRoute& Route = Gps->GetRoute();
		const FOsdsRouteStop* Stop = Route.GetNextStop();
		const FOsdsRouteProgress& Progress = Route.GetProgress();
		// Under the map: right-aligned to it at the bottom right, left-aligned in the driver's seat.
		const int32 Align = bCockpit ? 0 : 2;
		const float TX = bCockpit ? Centre.X - R : Centre.X + R, TY = Centre.Y + R + P(26.f);
		double Lon = 0.0, Lat = 0.0;
		Gps->GetFrame().WorldCmToLonLat(CarCm, Lon, Lat);
		const FDateTime Arrive = LocalTime(Hud.GetWorld(), Lon) + FTimespan::FromSeconds(Progress.LegRemainingS);
		const FString ToStop = FString::Printf(TEXT("to %s, %s"), Stop ? *Stop->Title : TEXT("the stop"), *OsdsRouteText::Clock(Arrive));
		const float TripW = FMath::Max(Measure(ToStop, EWeight::SemiBold, 22.f).X, Measure(OsdsRouteText::Distance(Progress.LegRemainingM), EWeight::ExtraBold, 40.f).X) + P(32.f);
		Panel(bCockpit ? TX - P(16.f) : TX + P(16.f) - TripW, TY - P(8.f), TripW, P(bCockpit ? 88.f : 96.f), P(14.f), Alpha);
		TextAt(OsdsRouteText::Distance(Progress.LegRemainingM), EWeight::ExtraBold, bCockpit ? 34.f : 40.f, TX, TY, White(), Align, true);
		TextAt(ToStop, EWeight::SemiBold, 22.f, TX, TY + P(bCockpit ? 44.f : 52.f), Mist(), Align);
	}
	if (Hud.bOnTestPad) return;
	// In the driver's seat the card is right of the map, below the turn sign; elsewhere it stands on top of the map.
	if (bCockpit) DrawPlaceCard(Hud, Centre.X + R + P(20.f), FMath::Max(BelowSign, Centre.Y - R), true, true);
	else DrawPlaceCard(Hud, Canvas->ClipX - P(64.f), Centre.Y - R - P(22.f), false, false);
}

void FOsdsDriveHud::DrawPlaceCard(AOsdsHUD& Hud, float X, float Edge, bool bFromTop, bool bLeft)
{
	const UOsdsPlaceGraphSubsystem* Graph = UOsdsPlaceGraphSubsystem::Get(Hud.GetWorld());
	FOsdsPlaceCard Card;
	if (!Graph || !Graph->GetPlaceCard(Card)) return;
	const FVector2D T = Measure(Card.Title, EWeight::ExtraBold, 26.f), L = Measure(Card.Line, EWeight::SemiBold, 20.f), N = Measure(Card.Note, EWeight::Regular, 17.f);
	const float W = FMath::Max3(T.X, L.X, N.X) + P(40.f);
	const float H = T.Y + L.Y + N.Y + P(30.f);
	const float Bottom = bFromTop ? Edge + H : Edge;
	// X is the card's left edge when bLeft, else its right edge; the text follows that side.
	const float Left = bLeft ? X : X - W;
	const float TextX = bLeft ? Left + P(20.f) : Left + W - P(20.f);
	const int32 Align = bLeft ? 0 : 2;
	Panel(Left, Bottom - H, W, H, P(12.f), Card.Alpha);
	float Y = Bottom - H + P(12.f);
	TextAt(Card.Title, EWeight::ExtraBold, 26.f, TextX, Y, A(White(), Card.Alpha), Align);
	Y += T.Y + P(2.f);
	TextAt(Card.Line, EWeight::SemiBold, 20.f, TextX, Y, A(Amber(), Card.Alpha), Align);
	Y += L.Y + P(2.f);
	TextAt(Card.Note, EWeight::Regular, 17.f, TextX, Y, A(Mist(), Card.Alpha), Align);
}

// ------------------------------------------------------------------ names: the map and the road plate

void FOsdsDriveHud::DrawMapLabels(const AOsdsWorldStreamer& Stream, const FIntPoint& Here, const OsdsMapLabels::FView& View, int32 Zoom, float Alpha)
{
	const double T0 = FPlatformTime::Seconds();
	using namespace OsdsMapLabels;
	if (LabelSizesScale != Scale)
	{
		LabelSizes.Reset();
		LabelSizesScale = Scale;
	}
	const FZoomRule Rule = RuleForZoom(Zoom);
	const double RangeM = View.Radius * 1.15 / FMath::Max(View.PxPerM, 1.0e-6);
	LabelCandidates.Reset();
	TSet<FIntPoint> Live;
	for (int32 dx = -1; dx <= 1; ++dx)
	{
		for (int32 dy = -1; dy <= 1; ++dy)
		{
			const FIntPoint Id = Here + FIntPoint(dx, dy);
			const AOsdsWorldTile* Tile = Stream.GetTile(Id);
			const FOsdsTileBuild* Build = Tile ? Tile->GetBuild() : nullptr;
			if (!Build) continue;
			Live.Add(Id);
			FLabelTile& Cached = LabelCache.FindOrAdd(Id);
			if (Cached.Build != Build || Cached.Ribbons != Build->Roads.Ribbons.Num())
			{
				Cached.Build = Build;
				Cached.Ribbons = Build->Roads.Ribbons.Num();
				Cached.Candidates.Reset();
				BuildTileCandidates(*Build, Id, Cached.Candidates);
			}
			const FVector2D Origin = FVector2D(Tile->GetActorLocation().X, Tile->GetActorLocation().Y) / 100.0;
			for (const FCandidate& C : Cached.Candidates)
			{
				if (C.Kind == EKind::Street && C.Rank < Rule.MinStreetRank) continue;
				if (FVector2D::DistSquared(C.CentreM + Origin, View.CarM) > RangeM * RangeM) continue;
				FCandidate& Moved = LabelCandidates.Add_GetRef(C);
				Moved.CentreM += Origin;
			}
		}
	}
	for (auto It = LabelCache.CreateIterator(); It; ++It)
	{
		if (!Live.Contains(It.Key())) It.RemoveCurrent();
	}
	auto MeasureLabel = [this](const FString& Text, EKind Kind) -> FVector2D
	{
		const FString Key = FString::Printf(TEXT("%d|%s"), static_cast<int32>(Kind), *Text);
		if (const FVector2D* Known = LabelSizes.Find(Key)) return *Known;
		const FVector2D Size = Kind == EKind::Route ? Measure(Text, EWeight::Black, 22.f) + FVector2D(P(16.f), P(6.f))
			: Kind == EKind::Place ? Measure(Text, EWeight::ExtraBold, 24.f) + FVector2D(P(14.f), P(4.f))
			: Measure(Text, EWeight::SemiBold, 19.f) + FVector2D(P(10.f), P(4.f));
		return LabelSizes.Add(Key, Size);
	};
	Layout(LabelCandidates, View, Zoom, MeasureLabel, LabelState, Placed);
	// Streets first, so a town's name is never under a street's plate.
	for (int32 i = Placed.Num() - 1; i >= 0; --i) DrawRotatedLabel(Placed[i], Alpha);

	const double Ms = (FPlatformTime::Seconds() - T0) * 1000.0;
	LabelStats.SumMs += Ms;
	LabelStats.MaxMs = FMath::Max(LabelStats.MaxMs, Ms);
	++LabelStats.Frames;
	LabelStats.Labels = Placed.Num();
	LabelStats.Candidates = LabelCandidates.Num();
}

void FOsdsDriveHud::DrawRotatedLabel(const OsdsMapLabels::FPlaced& Label, float Alpha)
{
	using namespace OsdsMapLabels;
	FCanvas* Raw = Canvas->Canvas;
	if (!Raw) return;
	const FMatrix Place = FRotationMatrix(FRotator(0.f, Label.AngleDeg, 0.f)) * FTranslationMatrix(FVector(Label.Centre.X, Label.Centre.Y, 0.0));
	Raw->PushRelativeTransform(Place);
	// The map names have their own no-touch layout, in turned coordinates: the fit check leaves them.
	TGuardValue<bool> NoFit(bFitPaused, true);
	const float W = static_cast<float>(Label.Size.X), H = static_cast<float>(Label.Size.Y);
	if (Label.Kind == EKind::Route)
	{
		// A plain rounded plate with the number: white, dark text (no shield artwork).
		RoundRect(-W * 0.5f - P(2.f), -H * 0.5f - P(2.f), W + P(4.f), H + P(4.f), P(9.f), A(Engraved(), Alpha));
		RoundRect(-W * 0.5f, -H * 0.5f, W, H, P(7.f), A(White(), Alpha));
		TextAt(Label.Text, EWeight::Black, 22.f, 0.f, -Measure(Label.Text, EWeight::Black, 22.f).Y * 0.5f, A(Engraved(), Alpha), 1, false, false);
	}
	else if (Label.Kind == EKind::Place)
	{
		RoundRect(-W * 0.5f, -H * 0.5f, W, H, P(8.f), A(Glass(0.86f), Alpha));
		TextAt(Label.Text, EWeight::ExtraBold, 24.f, 0.f, -Measure(Label.Text, EWeight::ExtraBold, 24.f).Y * 0.5f, A(White(), Alpha), 1, false, false);
	}
	else
	{
		RoundRect(-W * 0.5f, -H * 0.5f, W, H, P(6.f), A(Glass(0.8f), Alpha));
		TextAt(Label.Text, EWeight::SemiBold, 19.f, 0.f, -Measure(Label.Text, EWeight::SemiBold, 19.f).Y * 0.5f, A(White(), Alpha), 1, false, false);
	}
	Raw->PopTransform();
}

void FOsdsDriveHud::DrawRoadName(AOsdsHUD& Hud)
{
	if (CVarHudRoadName.GetValueOnGameThread() == 0 || Hud.bOnTestPad) return;
	using namespace OsdsMapLabels;
	const AOsdsGameMode* Mode = Hud.GetWorld() ? Hud.GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	const AOsdsWorldStreamer* Stream = Mode ? Mode->GetStreamer() : nullptr;
	const APawn* Car = Hud.GetOwningPawn();
	if (!Stream || !Car || !Stream->GetFrame().IsValid()) return;
	// Ten times a second is plenty for a name; the last one stays a moment where the road has none.
	if (Clock - RoadLookedAt >= 0.1)
	{
		RoadLookedAt = Clock;
		const FVector CarCm = Car->GetActorLocation();
		const double Yaw = FMath::DegreesToRadians(Car->GetActorRotation().Yaw);
		TArray<FRoadSource> Sources;
		const FIntPoint Here = Stream->GetFrame().TileAtWorldCm(CarCm);
		for (int32 dx = -1; dx <= 1; ++dx)
		{
			for (int32 dy = -1; dy <= 1; ++dy)
			{
				const AOsdsWorldTile* Tile = Stream->GetTile(Here + FIntPoint(dx, dy));
				const FOsdsTileBuild* Build = Tile ? Tile->GetBuild() : nullptr;
				if (!Build) continue;
				Sources.Add({ &Build->Roads, FVector2D(Tile->GetActorLocation().X, Tile->GetActorLocation().Y) / 100.0 });
			}
		}
		FRoadHere Found;
		if (FindRoadHere(Sources, FVector2D(CarCm.X, CarCm.Y) / 100.0, FVector2D(FMath::Cos(Yaw), FMath::Sin(Yaw)), Found))
		{
			double Lon = 0.0, Lat = 0.0;
			Stream->GetFrame().WorldCmToLonLat(CarCm, Lon, Lat);
			NameOnTrack(Lon, Lat, Found);
			// An unnamed racing surface of no known track: the last name stays its moment.
			if (Found.IsValid())
			{
				RoadNow = Found;
				RoadSeenAt = Clock;
			}
		}
	}
	if (!RoadNow.IsValid() || Clock - RoadSeenAt > 1.5) return;

	// Above the speed card, at its left edge: the card's own geometry (DrawSpeed).
	const bool bFull = Hud.Level == EOsdsHudLevel::Full || IsOnTrackNow();
	const float CardTop = Canvas->ClipY - P(48.f) - P(bFull ? 236.f : 200.f);
	const float Px = 30.f, RefPx = 28.f;
	const FVector2D NameSize = RoadNow.Name.IsEmpty() ? FVector2D::ZeroVector : Measure(RoadNow.Name, EWeight::Bold, Px);
	const FVector2D RefSize = RoadNow.Ref.IsEmpty() ? FVector2D::ZeroVector : Measure(RoadNow.Ref, EWeight::Black, RefPx);
	const float RefW = RoadNow.Ref.IsEmpty() ? 0.f : RefSize.X + P(24.f);
	const float Gap = (RefW > 0.f && NameSize.X > 0.f) ? P(14.f) : 0.f;
	const float H = P(56.f);
	const float W = FMath::Min(P(16.f) + RefW + Gap + NameSize.X + P(18.f), Canvas->ClipX * 0.5f);
	const float X = P(32.f), Y = CardTop - P(12.f) - H;
	Panel(X, Y, W, H, P(14.f));
	float At = X + P(10.f);
	if (RefW > 0.f)
	{
		Panel(At, Y + P(7.f), RefW, H - P(14.f), P(9.f), 1.f, true);
		TextAt(RoadNow.Ref, EWeight::Black, RefPx, At + RefW * 0.5f, Y + (H - RefSize.Y) * 0.5f, Engraved(), 1, false, false);
		At += RefW + Gap;
	}
	else
	{
		At = X + P(16.f);
	}
	if (NameSize.X > 0.f) TextAt(RoadNow.Name, EWeight::Bold, Px, At, Y + (H - NameSize.Y) * 0.5f, White(), 0, false, false);
}

// ------------------------------------------------------------------ lap timer

bool FOsdsDriveHud::UpdateRoadGate(const UWorld* World, double Lon, double Lat)
{
	if (CVarLapRoads.GetValueOnGameThread() == 0) return false;
	const UOsdsRouteSubsystem* Gps = UOsdsRouteSubsystem::Get(World);
	const FOsdsFamousRoad* Road = Gps && Gps->HasRoute() && Gps->GetRoute().GetLegs().Num() == 1 ? OsdsFamousRoads::OfRoute(Gps->GetRoute().GetStops()) : nullptr;
	if (Road && (!LapTimer.HasGate() || LapTimer.GetGate().TrackId != Road->Id))
	{
		FOsdsLapBook& Book = FOsdsLapBook::Get();
		const TArray<FVector2D>& Route = Gps->GetRoute().GetLegs()[0].LonLat;
		// The book keeps a road's start and finish lines where it keeps a track's split lines.
		TArray<FOsdsLapSplit> Lines;
		const bool bKept = Book.FindSplits(Road->Id, Lines);
		FOsdsLapGate Gate;
		bool bMade = OsdsFamousRoads::MakeGate(*Road, Route, Lines, Gate);
		if (!bMade && bKept)
		{
			// The road moved on the map since: new lines, and the times between the old ones are older times.
			Lines.Reset();
			bMade = OsdsFamousRoads::MakeGate(*Road, Route, Lines, Gate);
			if (bMade) Book.MarkOlder(Road->Id);
		}
		if (!bMade) return LapTimer.HasRoadGate() && LapTimer.RoadDistanceM(Lon, Lat) < LapRoadLeaveM;
		if (Lines.Num() != 2)
		{
			FOsdsLapSplit Start;
			Start.Lon = Gate.OriginLon;
			Start.Lat = Gate.OriginLat;
			Start.BearingDeg = Gate.BearingDeg;
			Book.SetSplits(Road->Id, { Start, Gate.Finish });
		}
		LapTimer.SetGate(Gate);
		LapPawn.Reset();
		LapCarId.Reset();
		UE_LOG(LogOsdsLap, Display, TEXT("ROAD GATE %s: start %.6f,%.6f bearing %.1f, finish %.6f,%.6f bearing %.1f, %.0f m, %d points, lines %s"),
			*Gate.TrackId, Gate.OriginLat, Gate.OriginLon, Gate.BearingDeg, Gate.Finish.Lat, Gate.Finish.Lon, Gate.Finish.BearingDeg,
			Gate.LapLengthM, Gate.Course.Num(), Lines.Num() == 2 ? TEXT("kept") : TEXT("new"));
		return true;
	}
	return LapTimer.HasRoadGate() && LapTimer.RoadDistanceM(Lon, Lat) < LapRoadLeaveM;
}

void FOsdsDriveHud::UpdateLapTimer(AOsdsHUD& Hud)
{
	if (CVarHudLapTimer.GetValueOnGameThread() == 0 || Hud.bOnTestPad)
	{
		if (LapTimer.HasGate()) LapTimer.Clear();
		if (AActor* Ghost = LapGhost.Get()) Ghost->SetActorHiddenInGame(true);
		return;
	}
	UWorld* World = Hud.GetWorld();
	const AOsdsGameMode* Mode = World ? World->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	const AOsdsWorldStreamer* Stream = Mode ? Mode->GetStreamer() : nullptr;
	const APawn* Car = Hud.GetOwningPawn();
	if (!Stream || !Car || !Stream->GetFrame().IsValid()) return;
	const FOsdsWorldFrame& Frame = Stream->GetFrame();
	const FVector CarCm = Car->GetActorLocation();
	double Lon = 0.0, Lat = 0.0;
	Frame.WorldCmToLonLat(CarCm, Lon, Lat);

	// Which track: the nearest start/finish line in reach, looked for once a second.
	if (Clock - LapTrackCheckedAt >= 1.0)
	{
		LapTrackCheckedAt = Clock;
		// Two tracks share a start (the Charlotte oval and its Roval, the Indianapolis oval and its
		// road course): the one the driver chose in the menu (or with -OsdsTrack) wins, then the one
		// already timing, then the nearest.
		const FOsdsTrack* Best = nullptr;
		double BestScore = TNumericLimits<double>::Max();
		const FString& Chosen = OsdsTracks::Chosen();
		// Curated tracks and every race track the map has (each gets a lap gate, a start box and the beacon).
		OsdsTracks::ForEachRaceTrack([&](const FOsdsTrack& T)
		{
			if (!T.IsRaceway() || !T.bHasBearing) return;
			const double CosLat = FMath::Cos(FMath::DegreesToRadians(T.StartLat));
			const double M = FVector2d((Lon - T.StartLon) * 111320.0 * CosLat, (Lat - T.StartLat) * 110574.0).Size();
			const bool bCurrent = LapTimer.HasGate() && LapTimer.GetGate().TrackId == T.Id;
			if (M >= (bCurrent ? LapTrackLeaveM : LapTrackReachM)) return;
			const double Score = M - (T.Id == Chosen ? 1.0e7 : 0.0) - (bCurrent ? 1.0e3 : 0.0);
			if (Score < BestScore)
			{
				Best = &T;
				BestScore = Score;
			}
		});
		if (!Best)
		{
			if (!UpdateRoadGate(World, Lon, Lat) && LapTimer.HasGate()) LapTimer.Clear();
		}
		else if (!LapTimer.HasGate() || LapTimer.GetGate().TrackId != Best->Id)
		{
			FOsdsLapGate Gate;
			Gate.TrackId = Best->Id;
			Gate.OriginLon = Best->StartLon;
			Gate.OriginLat = Best->StartLat;
			Gate.BearingDeg = Best->BearingDeg;
			Gate.HalfWidthM = 0.5 * Best->WidthM;
			Gate.LapLengthM = (Best->MappedMi > 0.0 ? Best->MappedMi : Best->LengthMi) * 1609.344;
			if (FOsdsLapBook::Get().SetStartLine(Gate)) UE_LOG(LogOsdsLap, Display, TEXT("LAP BOOK %s: the start line has moved; sector lines and lap paths dropped, times kept"), *Gate.TrackId);
			FOsdsLapBook::Get().FindSplits(Gate.TrackId, Gate.Splits);
			LapTimer.SetGate(Gate);
			LapPawn.Reset();
			LapCarId.Reset();  // the book's best for this car is set below
			UE_LOG(LogOsdsLap, Display, TEXT("LAP GATE %s: line %.6f,%.6f bearing %.1f, half width %.1f m, lap %.0f m"),
				*Gate.TrackId, Gate.OriginLat, Gate.OriginLon, Gate.BearingDeg, Gate.HalfWidthM, Gate.LapLengthM);
		}
	}
	if (!LapTimer.HasGate()) return;
	const bool bRoad = LapTimer.HasRoadGate();

	// The car's best here, from the lap book: on a new gate and when the car changes.
	const AOsdsVehicle* LapVehicle = Cast<AOsdsVehicle>(Car);
	const UOsdsVehicleMovementComponent* LapMovement = LapVehicle ? LapVehicle->GetVehicleMovement() : nullptr;
	const FString CarId = LapMovement ? LapMovement->GetCarDefinition().Id : FString(TEXT("car"));
	if (CarId != LapCarId)
	{
		LapCarId = CarId;
		const FOsdsLapRecord* Rec = FOsdsLapBook::Get().Find(LapTimer.GetGate().TrackId, CarId);
		LapTimer.SetReference(Rec ? Rec->ToReference() : FOsdsLapReference());
		const double NoSectors[3] = {0.0, 0.0, 0.0};
		LapTimer.SetBestSectors(Rec ? Rec->BestSectorS : NoSectors);
		// The medal times come from the stock car's line, so a tune does not move them.
		LapMedalLineS = LapVehicle && !bRoad ? OsdsMedals::LineTimeS(LapTimer.GetGate().TrackId, &LapVehicle->GetRealCar()) : 0.0;
		UE_LOG(LogOsdsLap, Display, TEXT("LAP BOOK %s|%s: best %s, %d path points, splits %s"), *LapTimer.GetGate().TrackId, *CarId,
			Rec ? *FOsdsLapTimer::Format(Rec->LapS) : TEXT("none"), Rec ? Rec->Trace.Num() : 0, LapTimer.HasSplits() ? TEXT("yes") : TEXT("no"));
		const FOsdsLapRecord* Older = Rec ? nullptr : FOsdsLapBook::Get().FindOlder(LapTimer.GetGate().TrackId, CarId);
		if (Older)
		{
			// The driver had a best here: say where it went.
			LapMessage = FString::Printf(TEXT("Old best %s: the car or the road has changed since"), *FOsdsLapTimer::Format(Older->LapS));
			LapMessageUntil = Clock + 8.0;
		}
	}

	// On the racing surface (a kerb's width past its edge), ten times a second.
	if (bRoad) bLapOnTrack = bLapWasOnTrack = true;  // a road has its own rule (FOsdsLapTimer, rule 10)
	else if (Clock - LapSurfaceCheckedAt >= 0.1)
	{
		LapSurfaceCheckedAt = Clock;
		const FIntPoint Here = Frame.TileAtWorldCm(CarCm);
		bLapOnTrack = UOsdsRaceSubsystem::IsOnRacingSurface(*Stream, CarCm, LapKerbM);
		// Where a lap leaves the racing surface, once per excursion: the place, and what the car is on.
		if (!bLapOnTrack && bLapWasOnTrack && LapTimer.IsTiming())
		{
			FString What = TEXT("nothing within 30 m");
			if (const AOsdsWorldTile* Tile = Stream->GetTile(Here))
			{
				if (const FOsdsTileBuild* Build = Tile->GetBuild())
				{
					const FVector2d P = FVector2d(CarCm.X - Tile->GetActorLocation().X, CarCm.Y - Tile->GetActorLocation().Y) / 100.0;
					FOsdsRoadHit Hit;
					if (Build->Roads.FindNearest(P, 30.0, Hit) && Build->Roads.Ribbons.IsValidIndex(Hit.Ribbon))
					{
						const FOsdsRibbon& R = Build->Roads.Ribbons[Hit.Ribbon];
						What = FString::Printf(TEXT("%s \"%s\"%s, %.1f m from its centre"), *R.Class, *R.Name, R.bTrack ? TEXT(" (track)") : TEXT(""), FMath::Abs(Hit.Lateral));
					}
				}
			}
			UE_LOG(LogOsdsLap, Display, TEXT("LAP off track at %.6f,%.6f: nearest %s"), Lat, Lon, *What);
		}
		bLapWasOnTrack = bLapOnTrack;
	}

	// The clock is the physics: one sample for each physics step since the last frame, timed by the count
	// of steps (FOsdsLapClock). The game's time is not read, so a long frame or slow motion changes no lap time.
	if (!LapMovement) return;
	LapMovement->SetPoseTrace(true);
	if (LapPawn.Get() != Car)
	{
		// Another car: its steps count from somewhere else, and the lap that ran cannot count (rule 5).
		LapClock.Reset();
		LapPawn = Car;
		LapOriginTile = Frame.OriginTile;
	}
	if (Frame.OriginTile != LapOriginTile)
	{
		// The world moved (the floating origin): where the old origin is now is how far.
		LapClock.NoteWorldShift(Frame.TileOriginCm(LapOriginTile) / 100.0);
		LapOriginTile = Frame.OriginTile;
	}
	LapMovement->TakeStepPoses(LapPoses);

	bool bRacing = false;
	// On a race's grid the lap that was running is over: no "this lap will not count" through the countdown.
	if (const UOsdsRaceSubsystem* GridRace = UOsdsRaceSubsystem::Get(World))
	{
		const EOsdsRacePhase GridPhase = GridRace->GetPhase();
		if (LapTimer.IsTiming() && (GridPhase == EOsdsRacePhase::Waiting || GridPhase == EOsdsRacePhase::Countdown || GridPhase == EOsdsRacePhase::Pacing)) LapTimer.AbandonLap();
		bRacing = GridRace->IsOn();
	}
	auto ToLonLat = [&Frame](const FVector3d& WorldM, double& OutLon, double& OutLat) { Frame.WorldCmToLonLat(FVector(WorldM * 100.0), OutLon, OutLat); };
	LapClock.Feed(LapPoses, bLapOnTrack, ToLonLat, [&](const FOsdsLapSample& Pose)
	{
	FOsdsLapSample Sample = Pose;
	Sample.bRace = bRacing;
	const EOsdsLapEvent Event = LapTimer.Update(Sample);
	if (Event == EOsdsLapEvent::Completed)
	{
		const FString Time = FOsdsLapTimer::Format(LapTimer.LastLapS());
		UE_LOG(LogOsdsLap, Display, TEXT("LAP %s %d %s %s %s%s sectors %.3f %.3f %.3f"), *LapTimer.GetGate().TrackId, LapTimer.CompletedLaps(), *Time,
			LapTimer.IsLastValid() ? TEXT("valid") : TEXT("invalid"), *LapTimer.LastInvalidReason(), LapTimer.IsLastRace() ? TEXT("race lap") : TEXT(""),
			LapTimer.LastSectorS(0), LapTimer.LastSectorS(1), LapTimer.LastSectorS(2));
		FOsdsLapBook& Book = FOsdsLapBook::Get();
		bool bWrite = false;
		if (LapTimer.ConsumeMadeSplits())
		{
			Book.SetSplits(LapTimer.GetGate().TrackId, LapTimer.GetGate().Splits);
			bWrite = true;
		}
		if (LapTimer.IsLastValid() && !LapTimer.IsLastRace())
		{
			FOsdsLapRecord Rec;
			Rec.TrackId = LapTimer.GetGate().TrackId;
			Rec.CarId = LapCarId;
			Rec.CarName = LapMovement ? LapMovement->GetCarDefinition().Name : LapCarId;
			Rec.LapS = LapTimer.LastLapS();
			for (int32 i = 0; i < 3; ++i)
			{
				Rec.SectorS[i] = LapTimer.LastSectorS(i);
				Rec.BestSectorS[i] = LapTimer.BestSectorS(i);
			}
			Rec.Date = FDateTime::UtcNow().ToIso8601();
			Rec.Trace = LapTimer.LastTrace();
			Book.Keep(Rec);
			bWrite = true;
		}
		if (bWrite) Book.Save();
		const TCHAR* What = bRoad ? TEXT("Run") : TEXT("Lap");
		LapMessage = LapTimer.IsLastValid()
			? (LapTimer.BestLapS() == LapTimer.LastLapS() ? FString::Printf(TEXT("%s %s, best"), What, *Time) : FString::Printf(TEXT("%s %s"), What, *Time))
			: FString::Printf(TEXT("%s %s not counted: %s"), What, *Time, *LapTimer.LastInvalidReason());
		if (LapTimer.IsLastValid() && !LapTimer.IsLastRace())
		{
			const FString Medal = OsdsMedals::Name(OsdsMedals::Of(LapTimer.LastLapS(), LapMedalLineS));
			if (!Medal.IsEmpty()) LapMessage += FString::Printf(TEXT(" · %s"), *Medal);
		}
		LapMessageUntil = Clock + 6.0;
	}
	else if (Event == EOsdsLapEvent::Started)
	{
		UE_LOG(LogOsdsLap, Display, TEXT("LAP %s start"), *LapTimer.GetGate().TrackId);
	}
	else if (Event == EOsdsLapEvent::Cancelled)
	{
		UE_LOG(LogOsdsLap, Display, TEXT("LAP %s cancelled: wrong way"), *LapTimer.GetGate().TrackId);
		LapMessage = bRoad ? TEXT("Wrong way: run cancelled") : TEXT("Wrong way: lap cancelled");
		LapMessageUntil = Clock + 4.0;
	}
	});
	UpdateLapGhost(World, Frame, Car);
}

bool FOsdsDriveHud::GhostGround(const UWorld& World, const FVector& From, const FCollisionQueryParams& Ignore, FHitResult& Out)
{
	FCollisionQueryParams Query = Ignore;
	// A few cars at most can be over one spot (a truck, a pile-up).
	for (int32 Try = 0; Try < 8; ++Try)
	{
		if (!World.LineTraceSingleByChannel(Out, From, From - FVector(0.0, 0.0, 8000.0), ECC_Visibility, Query)) return false;
		const AActor* On = Out.GetActor();
		if (!On || !(On->IsA<AOsdsTrafficCar>() || On->IsA<AOsdsVehicle>() || On->IsA<AOsdsCarPresentationActor>())) return true;
		Query.AddIgnoredActor(On);
	}
	return false;
}

void FOsdsDriveHud::UpdateLapGhost(UWorld* World, const FOsdsWorldFrame& Frame, const APawn* Car)
{
	AOsdsCarPresentationActor* Ghost = Cast<AOsdsCarPresentationActor>(LapGhost.Get());
	FVector2d M, Dir;
	const bool bWant = CVarLapGhost.GetValueOnGameThread() != 0 && World && Car && !LapCarId.IsEmpty() && LapTimer.IsTiming()
		&& LapTimer.ReferenceAt(LapTimer.CurrentLapS(), M, Dir);
	// The car itself is built as soon as the track is known, out of sight: built at the line, it froze the race for half a second.
	if (!bWant && (CVarLapGhost.GetValueOnGameThread() == 0 || !World || !Car || LapCarId.IsEmpty() || !LapTimer.HasGate()))
	{
		if (Ghost) Ghost->SetActorHiddenInGame(true);
		return;
	}
	if (Ghost && LapGhostCarId != LapCarId)
	{
		Ghost->Destroy();
		Ghost = nullptr;
	}
	if (!Ghost)
	{
		if (LapGhostFailed == LapCarId) return;
		UMaterialInterface* Master = OsdsCarMaterials::GetMaster(EOsdsCarMaster::Ghost);
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Params.ObjectFlags |= RF_Transient;
		Ghost = Master ? World->SpawnActor<AOsdsCarPresentationActor>(FVector::ZeroVector, FRotator::ZeroRotator, Params) : nullptr;
		if (!Ghost || !Ghost->Presentation->InitializeForCar(LapCarId))
		{
			UE_LOG(LogOsdsLap, Warning, TEXT("LAP GHOST %s: not built (%s)"), *LapCarId, Ghost ? *Ghost->Presentation->GetLastError() : TEXT("no ghost material"));
			if (Ghost) Ghost->Destroy();
			LapGhostFailed = LapCarId;
			return;
		}
		Ghost->Tags.Add(TEXT("OsdsLapGhost"));
		Ghost->SetActorEnableCollision(false);
		// One see-through colour on every part, no shadow, nothing to hit.
		UMaterialInstanceDynamic* Look = UMaterialInstanceDynamic::Create(Master, Ghost);
		TArray<UPrimitiveComponent*> Parts;
		Ghost->GetComponents(Parts);
		for (UPrimitiveComponent* Part : Parts)
		{
			Part->SetCastShadow(false);
			Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			for (int32 Slot = 0; Slot < Part->GetNumMaterials(); ++Slot) Part->SetMaterial(Slot, Look);
		}
		// On its tyres, as the turntable stands a car: the hub over the loaded radius (3 % in the patch).
		FOsdsCarDefinition Definition;
		FString Error;
		LapGhostLiftCm = FOsdsCarDefinitionLoader::LoadById(LapCarId, Definition, Error)
			? Definition.TireFreeRadiusM() * 100.0 * 0.97 - Ghost->Presentation->GetStaticHubLocation(0).Z : 0.0;
		LapGhost = Ghost;
		LapGhostCarId = LapCarId;
		LapGhostZ = Car->GetActorLocation().Z;
		UE_LOG(LogOsdsLap, Display, TEXT("LAP GHOST %s ready at %s"), *LapCarId, *LapTimer.GetGate().TrackId);
	}
	if (!bWant)
	{
		Ghost->SetActorHiddenInGame(true);
		return;
	}
	const FVector2d LL = LapTimer.ToLonLat(M);
	const FVector2d LA = LapTimer.ToLonLat(M + Dir * 5.0);
	FVector At = Frame.LonLatToWorldCm(LL.X, LL.Y, 0.0);
	const FVector Ahead = Frame.LonLatToWorldCm(LA.X, LA.Y, 0.0);
	// The ground under it: down from a little over the car (or the ghost's last height), under any tree's crown.
	FCollisionQueryParams Query(SCENE_QUERY_STAT(OsdsLapGhost), false, Car);
	Query.AddIgnoredActor(Ghost);
	const double From = FMath::Max(Car->GetActorLocation().Z, LapGhostZ) + 400.0;
	FHitResult Hit;
	FVector Up = FVector::UpVector;
	if (GhostGround(*World, FVector(At.X, At.Y, From), Query, Hit))
	{
		LapGhostZ = Hit.ImpactPoint.Z;
		// Leaning with the road under it (a banked oval, a crest), as the car did.
		if (Hit.ImpactNormal.Z > 0.7) Up = Hit.ImpactNormal;
	}
	else
	{
		// Nothing under it from there: far ahead on a climb, the last height is under the hill. The surface the tile was built with.
		const AOsdsGameMode* Mode = World->GetAuthGameMode<AOsdsGameMode>();
		const AOsdsWorldStreamer* Stream = Mode ? Mode->GetStreamer() : nullptr;
		double Z = 0.0;
		if (!Stream || !Stream->SurfaceHeightAt(At, Z))
		{
			Ghost->SetActorHiddenInGame(true);  // no ground loaded there yet
			return;
		}
		LapGhostZ = Z;
	}
	const FVector Forward = FVector(Ahead.X - At.X, Ahead.Y - At.Y, 0.0).GetSafeNormal();
	At.Z = LapGhostZ;
	At += Up * LapGhostLiftCm;
	Ghost->SetActorLocationAndRotation(At, FRotationMatrix::MakeFromZX(Up, Forward).Rotator());
	// Not drawn over the driver's own seat (the two cars in one place).
	Ghost->SetActorHiddenInGame(FVector::Dist2D(At, Car->GetActorLocation()) < 350.0);
}

namespace
{
	/** A sector or a delta faster than the best lap: green (the timing screens' convention). */
	FLinearColor LapFaster() { return FLinearColor(0.10f, 0.55f, 0.22f, 0.92f); }
	/** This car's fastest sector here: purple (the timing screens' convention). */
	FLinearColor LapBestSector() { return FLinearColor(0.45f, 0.20f, 0.75f, 0.92f); }
}

float FOsdsDriveHud::DrawLapTimer(AOsdsHUD& Hud)
{
	LapCardLeftX = 0.f;
	if (!LapTimer.HasGate()) return 0.f;
	const float Px = 28.f, NotePx = 22.f;
	const bool bRoad = LapTimer.HasRoadGate();
	FString Text = LapTimer.IsTiming()
		? FString::Printf(TEXT("%s %s"), bRoad ? TEXT("RUN") : TEXT("LAP"), *FOsdsLapTimer::Format(LapTimer.CurrentLapS()))
		: FString(bRoad ? TEXT("The clock starts at the start of the road") : TEXT("Cross the line to start the clock"));
	if (LapTimer.CompletedLaps() > 0)
	{
		Text += FString::Printf(TEXT("    LAST %s%s"), *FOsdsLapTimer::Format(LapTimer.LastLapS()), LapTimer.IsLastValid() ? TEXT("") : TEXT("*"));
	}
	if (LapTimer.BestLapS() > 0.0)
	{
		Text += FString::Printf(TEXT("    BEST %s"), *FOsdsLapTimer::Format(LapTimer.BestLapS()));
	}
	const bool bInvalid = LapTimer.IsTiming() && !LapTimer.RunningInvalidReason().IsEmpty();
	const bool bMessage = Clock < LapMessageUntil;
	const FString Note = bMessage ? LapMessage
		: (bInvalid ? FString::Printf(TEXT("This %s will not count: %s"), bRoad ? TEXT("run") : TEXT("lap"), *LapTimer.RunningInvalidReason()) : FString());
	// The rows are drawn tabular (one width for every digit): measured the same way, or a time
	// overran its box.
	auto Tabular = [this](const FString& T, EWeight Weight, float AtPx)
	{
		FVector2D Out = Measure(T, Weight, AtPx);
		const float Digit = Measure(TEXT("0"), Weight, AtPx).X;
		float Wd = 0.f;
		for (const TCHAR Ch : T) Wd += FChar::IsDigit(Ch) ? Digit : Measure(FString(1, &Ch), Weight, AtPx).X;
		Out.X = Wd;
		return Out;
	};
	const FVector2D Size = Tabular(Text, EWeight::Bold, Px);
	const FVector2D NoteSize = Note.IsEmpty() ? FVector2D::ZeroVector : Measure(Note, EWeight::SemiBold, NotePx);

	// The second row: the delta to the best lap at this point of the track, and the three sectors
	// (purple: this car's fastest here; green: faster than the best lap's; amber: slower). Right
	// after the line, the lap just ended keeps its sectors on show while its message is up.
	const float ChipPx = 22.f;
	double Delta = 0.0;
	const bool bDelta = LapTimer.GetDeltaS(Delta);
	const bool bShowLast = LapTimer.SectorsDone() == 0 && bMessage && LapTimer.LastSectorS(0) > 0.0;
	const bool bSectors = LapTimer.HasSplits();
	TArray<TPair<FString, FLinearColor>> Chips;
	if (bDelta)
	{
		Chips.Emplace(FString::Printf(TEXT("%s%.3f"), Delta >= 0.0 ? TEXT("+") : TEXT("-"), FMath::Abs(Delta)),
			Delta > 0.0005 ? Amber() : Delta < -0.0005 ? LapFaster() : Glass(0.6f));
	}
	if (bSectors)
	{
		for (int32 i = 0; i < 3; ++i)
		{
			const double S = bShowLast ? LapTimer.LastSectorS(i) : (i < LapTimer.SectorsDone() ? LapTimer.SectorS(i) : 0.0);
			const EOsdsSectorMark Mark = bShowLast ? LapTimer.LastSectorMark(i) : LapTimer.SectorMark(i);
			const FLinearColor Fill = S <= 0.0 ? Glass(0.35f) : Mark == EOsdsSectorMark::Best ? LapBestSector()
				: Mark == EOsdsSectorMark::Faster ? LapFaster() : Mark == EOsdsSectorMark::Slower ? Amber() : Glass(0.6f);
			Chips.Emplace(S > 0.0 ? FString::Printf(TEXT("S%d %s"), i + 1, *FOsdsLapTimer::Format(S)) : FString::Printf(TEXT("S%d"), i + 1), Fill);
		}
	}
	float ChipsW = 0.f;
	TArray<FVector2D> ChipSizes;
	for (const TPair<FString, FLinearColor>& C : Chips)
	{
		ChipSizes.Add(Tabular(C.Key, EWeight::Bold, ChipPx));
		ChipsW += ChipSizes.Last().X + P(20.f) + P(8.f);
	}
	const float ChipH = P(36.f);
	const float W = FMath::Max3(float(Size.X), float(NoteSize.X), ChipsW - P(8.f)) + P(36.f);
	const float LineH = P(52.f);
	const float ChipsRowH = Chips.Num() > 0 ? ChipH + P(10.f) : 0.f;
	const float H = LineH + ChipsRowH + (Note.IsEmpty() ? 0.f : NoteSize.Y + P(10.f));
	const float X = Canvas->ClipX - P(32.f) - W, Y = P(bRoad ? 172.f : 28.f);  // on a road, under the row of the turn sign (P(28) + P(132)): a long street name reaches this far
	LapCardLeftX = X;
	Panel(X, Y, W, H, P(14.f));
	TextAt(Text, EWeight::Bold, Px, X + P(18.f), Y + (LineH - Size.Y) * 0.5f, bInvalid ? Amber() : White(), 0, true, false);
	float CX = X + P(18.f);
	for (int32 i = 0; i < Chips.Num(); ++i)
	{
		const float CW = ChipSizes[i].X + P(20.f);
		RoundRect(CX, Y + LineH, CW, ChipH, P(8.f), Chips[i].Value);
		TextAt(Chips[i].Key, EWeight::Bold, ChipPx, CX + P(10.f), Y + LineH + (ChipH - ChipSizes[i].Y) * 0.5f, White(), 0, true, false);
		CX += CW + P(8.f);
	}
	if (!Note.IsEmpty())
	{
		const bool bWarn = bMessage ? !LapTimer.IsLastValid() && (LapMessage.StartsWith(TEXT("Lap")) || LapMessage.StartsWith(TEXT("Run"))) : bInvalid;
		TextAt(Note, EWeight::SemiBold, NotePx, X + P(18.f), Y + LineH + ChipsRowH - P(4.f), bWarn ? Amber() : White(), 0, false, false);
	}
	return Y + H;
}

const TCHAR* FOsdsDriveHud::TyreStateWord(double Grip, double TreadC, double BestC)
{
	// As the colour: within 2 % of full grip the tyre is in its window; outside it, colder or hotter than its best.
	return Grip >= 0.98 ? TEXT("OK") : TreadC < BestC ? TEXT("COLD") : TEXT("HOT");
}

void FOsdsDriveHud::DrawTyres(AOsdsHUD& Hud, float Top)
{
	const int32 Mode = CVarHudTyres.GetValueOnGameThread();
	if (Mode == 0 || (Mode == 2 && !LapTimer.HasTrackGate())) return;
	const AOsdsVehicle* Vehicle = Cast<AOsdsVehicle>(Hud.GetOwningPawn());
	const UOsdsVehicleMovementComponent* Movement = Vehicle ? Vehicle->GetVehicleMovement() : nullptr;
	if (!Movement) return;
	const FOsdsVehicleTelemetry T = Movement->GetTelemetry();
	if (T.Wheels.Num() < 4) return;
	const double BestC = Movement->GetCarDefinition().TyreBestTempC;
	const double FadeC = Movement->GetCarDefinition().BrakeFadeStartC;
	const bool bImperial = Hud.GetReadout().Units == EOsdsSpeedUnits::Mph;
	auto Temp = [bImperial](double C) { return FString::Printf(TEXT("%d\u00B0"), FMath::RoundToInt(bImperial ? C * 1.8 + 32.0 : C)); };
	auto Pressure = [bImperial](double Psi) { return bImperial ? FString::Printf(TEXT("%.1f psi"), Psi) : FString::Printf(TEXT("%.2f bar"), Psi * 0.0689476); };

	// A cell: the tread's temperature and its state word, the pressure, and the brake's temperature when
	// it shows. Every figure is TyreTextPx (26 px at 1080p) or more: the 17 px row was not readable from
	// a sofa (the 2026-12-12 review).
	const bool bAnyBrake = IsOnTrackNow() || T.Wheels.ContainsByPredicate([FadeC](const FOsdsWheelTelemetry& Wh) { return Wh.BrakeC > FadeC - 100.0; });
	const float RowH = P(TyreTextPx + 6.f);
	const float CellW = P(236.f), CellH = P(TyreTempPx + 8.f) + RowH * (bAnyBrake ? 2.f : 1.f) + P(8.f), Pad = P(16.f);
	const float W = 2.f * CellW + 2.f * Pad, H = P(34.f) + 2.f * CellH + Pad;
	const float X = Canvas->ClipX - P(32.f) - W;
	// From the driver's seat the rear-view mirror hangs just under the lap and race cards (the Miata's
	// at 71-81 % of the width, 19-28 % of the height at 1080p): a card there hides the cars behind.
	// The tyres go to the bottom right instead, over the passenger side of the dash, level with the
	// speed card. The other views have the map there and keep the tyres under the race card.
	const float Y = IsCockpitView(Hud) ? Canvas->ClipY - P(48.f) - H : (Top > 0.f ? Top : P(28.f)) + P(12.f);
	Panel(X, Y, W, H, P(14.f));
	TextAt(TEXT("TYRES"), EWeight::Bold, 18.f, X + Pad, Y + P(8.f), Mist(), 0, false, false);
	for (int32 i = 0; i < 4; ++i)
	{
		const FOsdsWheelTelemetry& Wh = T.Wheels[i];
		// The tread's working temperature, as GripScale weighs it, coloured by the grip it gives (the
		// same curve the tyre force uses): white within 2 % of full grip, blue colder, amber hotter,
		// red where the hot tyre has lost 5 % or more.
		const double TreadC = 0.7 * Wh.TreadC + 0.3 * Wh.CarcassC;
		FOsdsWheelHeat Heat;
		Heat.SurfaceC = Wh.TreadC;
		Heat.CoreC = Wh.CarcassC;
		const double Grip = OsdsTyreHeat::GripScale(Movement->GetCarDefinition(), Heat);
		const FLinearColor Color = Grip >= 0.98 ? White() : TreadC < BestC ? PadX() : Grip < 0.95 ? RedZone() : Amber();
		const float CX = X + Pad + (i % 2) * CellW, CY = Y + P(34.f) + (i / 2) * CellH;
		const float TempW = TextAt(Temp(TreadC), EWeight::Bold, TyreTempPx, CX, CY, Color, 0, false, false);
		// The state in a word too, so it does not rest on the colour alone.
		TextAt(TyreStateWord(Grip, TreadC, BestC), EWeight::Bold, TyreTextPx, CX + TempW + P(10.f), CY + P(TyreTempPx - TyreTextPx), Color, 0, false, false);
		TextAt(Pressure(Wh.PressurePsi), EWeight::SemiBold, TyreTextPx, CX, CY + P(TyreTempPx + 8.f), Mist(), 0, false, false);
		// At a track the brake's temperature always shows; on the road only a hot brake.
		if (Wh.BrakeC > FadeC - 100.0 || IsOnTrackNow())
		{
			TextAt(FString::Printf(TEXT("brake %s%s"), *Temp(Wh.BrakeC), Wh.BrakeC > FadeC ? TEXT(" HOT") : TEXT("")), EWeight::SemiBold, TyreTextPx, CX,
				CY + P(TyreTempPx + 8.f) + RowH, Wh.BrakeC > FadeC ? RedZone() : Wh.BrakeC > FadeC - 100.0 ? Amber() : Mist(), 0, false, false);
		}
	}
}
