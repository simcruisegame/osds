// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsJetHud.h"

#include "CanvasItem.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/Canvas.h"
#include "Flight/OsdsJetNav.h"
#include "Flight/OsdsSportJetPawn.h"
#include "GameFramework/PlayerController.h"
#include "Gameplay/OsdsHUD.h"
#include "World/OsdsWorldStreamer.h"

namespace
{
	const FLinearColor White(0.95f, 0.96f, 0.95f, 1.f);
	const FLinearColor Grey(0.62f, 0.66f, 0.66f, 1.f);
	const FLinearColor Panel(0.012f, 0.016f, 0.022f, 0.80f);
	const FLinearColor Sky(0.09f, 0.33f, 0.68f, 0.92f);
	const FLinearColor Earth(0.40f, 0.25f, 0.11f, 0.92f);
	const FLinearColor Magenta(0.98f, 0.33f, 0.95f, 1.f);
	const FLinearColor Green(0.38f, 0.95f, 0.45f, 1.f);
	const FLinearColor Cyan(0.35f, 0.88f, 1.f, 1.f);
	const FLinearColor Yellow(1.f, 0.86f, 0.2f, 1.f);
	const FLinearColor Amber(1.f, 0.62f, 0.12f, 1.f);
	const FLinearColor Red(1.f, 0.2f, 0.16f, 1.f);

	FCanvasUVTri Tri(const FVector2D& P0, const FVector2D& P1, const FVector2D& P2, const FLinearColor& Color)
	{
		FCanvasUVTri T;
		T.V0_Pos = P0; T.V1_Pos = P1; T.V2_Pos = P2;
		T.V0_UV = T.V1_UV = T.V2_UV = FVector2D::ZeroVector;
		T.V0_Color = T.V1_Color = T.V2_Color = Color;
		return T;
	}

	/** Liang-Barsky: clip A-B to the box; false when nothing is inside. */
	bool ClipToBox(FVector2D& A, FVector2D& B, const FVector2D& Min, const FVector2D& Max)
	{
		const FVector2D D = B - A;
		double T0 = 0.0, T1 = 1.0;
		const double P[4] = { -D.X, D.X, -D.Y, D.Y };
		const double Q[4] = { A.X - Min.X, Max.X - A.X, A.Y - Min.Y, Max.Y - A.Y };
		for (int32 i = 0; i < 4; ++i)
		{
			if (FMath::IsNearlyZero(P[i]))
			{
				if (Q[i] < 0.0) return false;
				continue;
			}
			const double T = Q[i] / P[i];
			if (P[i] < 0.0) T0 = FMath::Max(T0, T);
			else T1 = FMath::Min(T1, T);
			if (T0 > T1) return false;
		}
		const FVector2D Start = A;
		A = Start + D * T0;
		B = Start + D * T1;
		return true;
	}

	/** The part of a convex polygon on the side of the line where Dot(P - Origin, Normal) <= 0. */
	TArray<FVector2D> ClipBelow(TConstArrayView<FVector2D> Polygon, const FVector2D& Origin, const FVector2D& Normal)
	{
		TArray<FVector2D> Out;
		for (int32 i = 0; i < Polygon.Num(); ++i)
		{
			const FVector2D& P = Polygon[i];
			const FVector2D& Q = Polygon[(i + 1) % Polygon.Num()];
			const double Dp = FVector2D::DotProduct(P - Origin, Normal);
			const double Dq = FVector2D::DotProduct(Q - Origin, Normal);
			if (Dp <= 0.0) Out.Add(P);
			if ((Dp < 0.0) != (Dq < 0.0)) Out.Add(P + (Q - P) * (Dp / (Dp - Dq)));
		}
		return Out;
	}

	FString Thousands(int32 Value)
	{
		const FString Digits = FString::FromInt(FMath::Abs(Value));
		FString Out;
		for (int32 i = 0; i < Digits.Len(); ++i)
		{
			if (i > 0 && (Digits.Len() - i) % 3 == 0) Out.AppendChar(TEXT(','));
			Out.AppendChar(Digits[i]);
		}
		return Value < 0 ? TEXT("-") + Out : Out;
	}

	FString HeadingLabel(int32 Deg)
	{
		switch (Deg)
		{
		case 0: return TEXT("N");
		case 90: return TEXT("E");
		case 180: return TEXT("S");
		case 270: return TEXT("W");
		default: return FString::Printf(TEXT("%02d"), Deg / 10);
		}
	}
}

void FOsdsJetHud::Rect(float X, float Y, float W, float H, const FLinearColor& Color)
{
	FCanvasTileItem Item(FVector2D(X, Y), FVector2D(W, H), Color);
	Item.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Item);
}

void FOsdsJetHud::Frame(float X, float Y, float W, float H, const FLinearColor& Color, float Thick)
{
	Line(FVector2D(X, Y), FVector2D(X + W, Y), Color, Thick);
	Line(FVector2D(X + W, Y), FVector2D(X + W, Y + H), Color, Thick);
	Line(FVector2D(X + W, Y + H), FVector2D(X, Y + H), Color, Thick);
	Line(FVector2D(X, Y + H), FVector2D(X, Y), Color, Thick);
}

void FOsdsJetHud::Line(const FVector2D& A, const FVector2D& B, const FLinearColor& Color, float Thick)
{
	const FVector2D D = B - A;
	const double Len = D.Size();
	if (Len < 0.01) return;
	// A quad, so thick lines join without gaps.
	const FVector2D N = FVector2D(-D.Y, D.X) / Len * (Thick * 0.5);
	const FVector2D E = D / Len * (Thick * 0.5);
	TArray<FCanvasUVTri> Tris = { Tri(A - E + N, B + E + N, B + E - N, Color), Tri(A - E + N, B + E - N, A - E - N, Color) };
	FCanvasTriangleItem Item(Tris, GWhiteTexture);
	Item.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Item);
}

void FOsdsJetHud::Fill(TConstArrayView<FVector2D> Polygon, const FLinearColor& Color)
{
	if (Polygon.Num() < 3) return;
	TArray<FCanvasUVTri> Tris;
	for (int32 i = 1; i + 1 < Polygon.Num(); ++i) Tris.Add(Tri(Polygon[0], Polygon[i], Polygon[i + 1], Color));
	FCanvasTriangleItem Item(Tris, GWhiteTexture);
	Item.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Item);
}

void FOsdsJetHud::Diamond(const FVector2D& C, float R, const FLinearColor& Color, bool bFilled)
{
	const FVector2D P[4] = { C + FVector2D(0, -R), C + FVector2D(R, 0), C + FVector2D(0, R), C + FVector2D(-R, 0) };
	if (bFilled)
	{
		Fill(P, Color);
		return;
	}
	for (int32 i = 0; i < 4; ++i) Line(P[i], P[(i + 1) % 4], Color, 2.f * S);
}

void FOsdsJetHud::Text(const FString& Str, bool bBold, float Points, float X, float Y, const FLinearColor& Color, int32 Align)
{
	if (Align == 0) X -= static_cast<float>(Hud->MeasureText(Str, bBold, Points).X) * 0.5f;
	Hud->DrawTextAt(Str, bBold, Points, X, Y, Color, Align > 0);
}

void FOsdsJetHud::Draw(AOsdsHUD& InHud, const AOsdsSportJetPawn& Jet, float DeltaTimeS)
{
	Hud = &InHud;
	Canvas = InHud.Canvas;
	if (!Canvas) return;
	S = Canvas->ClipY / 900.f;
	Clock += DeltaTimeS;

	// Layout: the middle of the screen stays clear for the jet and the world.
	// Top left: where to go (the destination sign). Top right: the flight display.
	// Bottom right: the map. Bottom left: the engine strip; the controls only on H.
	DrawWorldMarker(Jet);

	const float HalfW = 92.f * S, HalfH = 80.f * S, TapeW = 58.f * S;
	const float RightExtent = HalfW + TapeW + 42.f * S;
	const FVector2D C(Canvas->ClipX - 28.f * S - RightExtent, 28.f * S + 30.f * S + HalfH);
	const float Left = C.X - HalfW - TapeW - 22.f * S;
	Rect(Left, C.Y - HalfH - 30.f * S, C.X + RightExtent - Left, 2.f * HalfH + 74.f * S, Panel);
	DrawAttitude(Jet, C, HalfW, HalfH);
	DrawSpeedTape(Jet, C.X - HalfW - TapeW - 8.f * S, C.Y, TapeW, HalfH);
	DrawAltitudeTape(Jet, C.X + HalfW + 8.f * S, C.Y, TapeW, HalfH);
	DrawHeadingTape(Jet, C.X, C.Y + HalfH + 8.f * S, HalfW, 28.f * S);
	const FString Top = FString::Printf(TEXT("M %.2f     GS %d     G %.1f"), Jet.MachNumber(), FMath::RoundToInt(Jet.GroundSpeedKnots()), Jet.LoadFactor());
	Text(Top, false, 11.f * S, C.X, C.Y - HalfH - 24.f * S, Jet.MachNumber() > 0.77 ? Amber : Grey, 0);

	const float MapW = 300.f * S, MapH = 240.f * S;
	DrawNavMap(Jet, Canvas->ClipX - MapW - 28.f * S, Canvas->ClipY - MapH - 28.f * S, MapW, MapH);
	DrawEnginePanel(Jet, 28.f * S, Canvas->ClipY - 28.f * S);
	DrawNextPoint(Jet);
	DrawWarnings(Jet);
}
void FOsdsJetHud::DrawAttitude(const AOsdsSportJetPawn& Jet, const FVector2D& C, float HalfW, float HalfH)
{
	const FRotator Att = Jet.GetJet().Attitude.Rotator();
	const double PxPerDeg = 4.0 * S;
	const double Roll = FMath::DegreesToRadians(Att.Roll);
	// Screen axes of the horizon (y is down): a right bank turns the horizon anticlockwise.
	const FVector2D Along(FMath::Cos(Roll), -FMath::Sin(Roll));
	const FVector2D Up(-FMath::Sin(Roll), -FMath::Cos(Roll));
	const FVector2D Horizon = C - Up * (Att.Pitch * PxPerDeg);
	const FVector2D Min(C.X - HalfW, C.Y - HalfH), Max(C.X + HalfW, C.Y + HalfH);
	const FVector2D Box[4] = { Min, FVector2D(Max.X, Min.Y), Max, FVector2D(Min.X, Max.Y) };
	Fill(Box, Sky);
	Fill(ClipBelow(Box, Horizon, Up), Earth);

	auto Ladder = [&](double Deg, double HalfLen, const FLinearColor& Color, float Thick)
	{
		const FVector2D Mid = Horizon + Up * (Deg * PxPerDeg);
		FVector2D A = Mid - Along * HalfLen, B = Mid + Along * HalfLen;
		if (ClipToBox(A, B, Min, Max)) Line(A, B, Color, Thick);
		return Mid;
	};
	{
		FVector2D A = Horizon - Along * 2000.0, B = Horizon + Along * 2000.0;
		if (ClipToBox(A, B, Min, Max)) Line(A, B, White, 2.f * S);
	}
	for (int32 Deg = -80; Deg <= 80; Deg += 5)
	{
		if (Deg == 0 || FMath::Abs(Deg - Att.Pitch) > 24.0) continue;
		const bool bMajor = Deg % 10 == 0;
		const FVector2D Mid = Ladder(Deg, (bMajor ? 34.0 : 15.0) * S, White, 1.5f * S);
		if (bMajor)
		{
			for (double Side : { -1.0, 1.0 })
			{
				const FVector2D At = Mid + Along * (Side * 50.0 * S) - FVector2D(0.0, 7.0 * S);
				if (At.X > Min.X + 4 && At.X < Max.X - 4 && At.Y > Min.Y + 2 && At.Y < Max.Y - 14) Text(FString::FromInt(FMath::Abs(Deg)), false, 10.f * S, At.X, At.Y, White, 0);
			}
		}
	}

	// The bank scale: ticks at 10, 20, 30, 45 and 60 degrees, and the sky pointer.
	const FVector2D Pivot(C.X, C.Y + 10.f * S);
	const double ArcR = HalfH - 2.0 * S;
	for (double Tick : { -60.0, -45.0, -30.0, -20.0, -10.0, 0.0, 10.0, 20.0, 30.0, 45.0, 60.0 })
	{
		const double A = FMath::DegreesToRadians(Tick);
		const FVector2D Dir(FMath::Sin(A), -FMath::Cos(A));
		const double Len = (FMath::Abs(Tick) == 30.0 || Tick == 0.0 || FMath::Abs(Tick) == 60.0 ? 12.0 : 7.0) * S;
		Line(Pivot + Dir * ArcR, Pivot + Dir * (ArcR - Len), White, 1.5f * S);
	}
	{
		const FVector2D Dir = -Up;
		const FVector2D Tip = Pivot - Dir * (ArcR - 13.0 * S);
		const FVector2D Side = FVector2D(-Dir.Y, Dir.X) * (6.0 * S);
		const FVector2D Base = Tip - Dir * (10.0 * S);
		const FVector2D Pointer[3] = { Tip, Base + Side, Base - Side };
		Fill(Pointer, FMath::Abs(Att.Roll) > 45.0 ? Amber : White);
	}

	// The flight path marker: where the jet really goes (angle of attack, sideslip).
	if (Jet.GetFlight().AirspeedMps > 20.0)
	{
		const FVector Local = Jet.GetJet().Attitude.UnrotateVector(Jet.GetJet().VelocityMps);
		const double UpDeg = FMath::RadiansToDegrees(FMath::Atan2(Local.Z, FMath::Max(Local.X, 1.0)));
		const double RightDeg = FMath::RadiansToDegrees(FMath::Atan2(Local.Y, FMath::Max(Local.X, 1.0)));
		const FVector2D Fpm = C + FVector2D(FMath::Clamp(RightDeg * PxPerDeg, -HalfW + 20.0 * S, HalfW - 20.0 * S), FMath::Clamp(-UpDeg * PxPerDeg, -HalfH + 12.0 * S, HalfH - 12.0 * S));
		const float R = 6.f * S;
		for (int32 i = 0; i < 12; ++i)
		{
			const double A0 = UE_DOUBLE_TWO_PI * i / 12, A1 = UE_DOUBLE_TWO_PI * (i + 1) / 12;
			Line(Fpm + FVector2D(FMath::Cos(A0), FMath::Sin(A0)) * R, Fpm + FVector2D(FMath::Cos(A1), FMath::Sin(A1)) * R, Green, 2.f * S);
		}
		Line(Fpm + FVector2D(R, 0), Fpm + FVector2D(R + 12.f * S, 0), Green, 2.f * S);
		Line(Fpm - FVector2D(R, 0), Fpm - FVector2D(R + 12.f * S, 0), Green, 2.f * S);
		Line(Fpm - FVector2D(0, R), Fpm - FVector2D(0, R + 8.f * S), Green, 2.f * S);
	}

	// The fixed aircraft symbol.
	const float W = 4.f * S;
	Line(C + FVector2D(-70 * S, 0), C + FVector2D(-28 * S, 0), Yellow, W);
	Line(C + FVector2D(-28 * S, 0), C + FVector2D(-28 * S, 9 * S), Yellow, W);
	Line(C + FVector2D(70 * S, 0), C + FVector2D(28 * S, 0), Yellow, W);
	Line(C + FVector2D(28 * S, 0), C + FVector2D(28 * S, 9 * S), Yellow, W);
	Rect(C.X - 3 * S, C.Y - 3 * S, 6 * S, 6 * S, Yellow);

	// On the last leg: the approach guidance to the runway, a diamond for the centreline and one for the glide path.
	if (Jet.GetRoute().IsOnFinal())
	{
		const OsdsJetNav::FApproach App = OsdsJetNav::Approach(Jet.RunwayTouchdownCm(), Jet.RunwayHeading(), Jet.GetActorLocation());
		if (App.bOnApproachSide && App.DistanceM < 30000.0)
		{
			const float LocY = Max.Y - 12.f * S;
			for (int32 Dot = -2; Dot <= 2; ++Dot) if (Dot) Rect(C.X + Dot * 34.f * S - 2.f * S, LocY - 2.f * S, 4.f * S, 4.f * S, White);
			// Full scale 2.5 degrees for the centreline and 0.7 degree for the glide path, as an ILS shows.
			const float LocX = C.X + static_cast<float>(FMath::Clamp(App.CourseErrorDeg / 2.5, -1.0, 1.0)) * 68.f * S;
			Diamond(FVector2D(LocX, LocY), 7.f * S, Magenta, true);
			const float GsX = Max.X - 12.f * S;
			for (int32 Dot = -2; Dot <= 2; ++Dot) if (Dot) Rect(GsX - 2.f * S, C.Y + Dot * 34.f * S - 2.f * S, 4.f * S, 4.f * S, White);
			const float GsY = C.Y + static_cast<float>(FMath::Clamp(App.GlideErrorDeg / 0.7, -1.0, 1.0)) * 68.f * S;
			Diamond(FVector2D(GsX, GsY), 7.f * S, Magenta, true);
			Text(TEXT("RWY 17  LOC  G/S"), true, 10.f * S, Min.X + 6.f * S, Min.Y + 4.f * S, Magenta);
		}
	}
	Frame(Min.X, Min.Y, 2 * HalfW, 2 * HalfH, FLinearColor(0, 0, 0, 0.6f), 1.5f * S);
}

void FOsdsJetHud::DrawSpeedTape(const AOsdsSportJetPawn& Jet, float X, float CY, float W, float HalfH)
{
	const double Ias = Jet.IndicatedKnots();
	const double PxPerKt = 2.4 * S;
	Rect(X, CY - HalfH, W, 2 * HalfH, FLinearColor(0.05f, 0.06f, 0.08f, 0.85f));
	// Stall speed at 1 g (CL max 1.48, 4,900 kg, 29 m2) is about 83 kt indicated; the top of the white arc is 140 kt.
	const double StallKt = 83.0, NeverKt = 350.0;
	auto KtY = [&](double Kt) { return CY - static_cast<float>((Kt - Ias) * PxPerKt); };
	const float Top = CY - HalfH, Bottom = CY + HalfH;
	auto Band = [&](double From, double To, const FLinearColor& Color)
	{
		const float Y0 = FMath::Clamp(KtY(To), Top, Bottom), Y1 = FMath::Clamp(KtY(From), Top, Bottom);
		if (Y1 > Y0) Rect(X + W - 7.f * S, Y0, 6.f * S, Y1 - Y0, Color);
	};
	Band(0.0, StallKt, Red);
	Band(StallKt, 140.0, White);
	Band(NeverKt, 2000.0, Red);
	for (int32 Kt = FMath::Max(0, FMath::FloorToInt((Ias - 50.0) / 10.0) * 10); Kt <= Ias + 50.0; Kt += 10)
	{
		const float Y = KtY(Kt);
		if (Y < Top + 2 || Y > Bottom - 2) continue;
		Line(FVector2D(X + W - 18.f * S, Y), FVector2D(X + W - 8.f * S, Y), White, 1.5f * S);
		if (Kt % 20 == 0 && FMath::Abs(Y - CY) > 14.f * S && Y > Top + 8 && Y < Bottom - 10) Text(FString::FromInt(Kt), false, 11.f * S, X + W - 22.f * S, Y - 8.f * S, White, 1);
	}
	Rect(X + 2.f * S, CY - 13.f * S, W - 10.f * S, 26.f * S, FLinearColor(0, 0, 0, 0.95f));
	Frame(X + 2.f * S, CY - 13.f * S, W - 10.f * S, 26.f * S, White, 1.5f * S);
	Text(FString::FromInt(FMath::RoundToInt(Ias)), true, 15.f * S, X + W - 14.f * S, CY - 11.f * S, Ias < StallKt + 5 && !Jet.IsOnGround() ? Amber : White, 1);
	Text(FString::Printf(TEXT("TAS %d"), FMath::RoundToInt(Jet.AirspeedKnots())), false, 10.f * S, X + W * 0.5f, Bottom + 4.f * S, Grey, 0);
	Text(TEXT("KT"), false, 10.f * S, X + W * 0.5f, Top - 16.f * S, Grey, 0);
}

void FOsdsJetHud::DrawAltitudeTape(const AOsdsSportJetPawn& Jet, float X, float CY, float W, float HalfH)
{
	const double Alt = Jet.AltitudeFeet();
	const double PxPerFt = 0.24 * S;
	const float Top = CY - HalfH, Bottom = CY + HalfH;
	Rect(X, Top, W, 2 * HalfH, FLinearColor(0.05f, 0.06f, 0.08f, 0.85f));
	auto FtY = [&](double Ft) { return CY - static_cast<float>((Ft - Alt) * PxPerFt); };
	for (int32 Ft = FMath::FloorToInt((Alt - 450.0) / 100.0) * 100; Ft <= Alt + 450.0; Ft += 100)
	{
		const float Y = FtY(Ft);
		if (Y < Top + 2 || Y > Bottom - 2) continue;
		Line(FVector2D(X + 1.f * S, Y), FVector2D(X + (Ft % 500 == 0 ? 14.f : 8.f) * S, Y), White, 1.5f * S);
		if (Ft % 500 == 0 && FMath::Abs(Y - CY) > 14.f * S && Y > Top + 8 && Y < Bottom - 10) Text(FString::FromInt(Ft), false, 11.f * S, X + 18.f * S, Y - 8.f * S, White);
	}
	// The height the route asks for here.
	if (const FOsdsJetWaypoint* Point = Jet.GetRoute().ActivePoint())
	{
		const float Y = FMath::Clamp(FtY(Point->AltitudeFt), Top + 4.f * S, Bottom - 4.f * S);
		const FVector2D Bug[3] = { FVector2D(X + 1.f * S, Y), FVector2D(X + 9.f * S, Y - 7.f * S), FVector2D(X + 9.f * S, Y + 7.f * S) };
		Fill(Bug, Magenta);
		Text(Thousands(FMath::RoundToInt(Point->AltitudeFt)), false, 10.f * S, X + W * 0.5f, Top - 16.f * S, Magenta, 0);
	}
	// The ground under the jet, when it is near.
	const double Radio = Jet.RadioAltitudeFeet();
	if (Radio >= 0.0)
	{
		const float GroundY = FtY(Alt - Radio);
		if (GroundY < Bottom) Rect(X, FMath::Max(GroundY, Top), 5.f * S, Bottom - FMath::Max(GroundY, Top), Earth);
	}
	Rect(X + 4.f * S, CY - 13.f * S, W - 6.f * S, 26.f * S, FLinearColor(0, 0, 0, 0.95f));
	Frame(X + 4.f * S, CY - 13.f * S, W - 6.f * S, 26.f * S, White, 1.5f * S);
	Text(Thousands(FMath::RoundToInt(Alt / 10.0) * 10), true, 15.f * S, X + W - 6.f * S, CY - 11.f * S, White, 1);
	if (Radio >= 0.0 && Radio < 2500.0) Text(FString::Printf(TEXT("RA %d"), FMath::RoundToInt(Radio / 10.0) * 10), true, 11.f * S, X + W * 0.5f, Bottom + 4.f * S, Radio < 500.0 && !Jet.IsOnGround() ? Amber : Green, 0);

	// The vertical speed: a bar from the middle, about 2,000 ft/min at three quarters of the scale.
	const double Vs = Jet.VerticalSpeedFpm();
	const float Vx = X + W + 6.f * S;
	Rect(Vx, Top, 14.f * S, 2 * HalfH, FLinearColor(0.05f, 0.06f, 0.08f, 0.85f));
	const float Bar = static_cast<float>(FMath::Sign(Vs) * FMath::Min(FMath::Sqrt(FMath::Abs(Vs) / 3500.0), 1.0)) * (HalfH - 4.f * S);
	Line(FVector2D(Vx + 1.f * S, CY), FVector2D(Vx + 13.f * S, CY), Grey, 1.5f * S);
	Line(FVector2D(Vx + 7.f * S, CY), FVector2D(Vx + 7.f * S, CY - Bar), Green, 4.f * S);
	if (FMath::Abs(Vs) >= 100.0) Text(FString::Printf(TEXT("%s%s"), Vs > 0 ? TEXT("+") : TEXT(""), *Thousands(FMath::RoundToInt(Vs / 50.0) * 50)), false, 10.f * S, Vx + 7.f * S, Vs > 0 ? Top - 16.f * S : Bottom + 18.f * S, Green, 0);
}

void FOsdsJetHud::DrawHeadingTape(const AOsdsSportJetPawn& Jet, float CX, float Y, float HalfW, float H)
{
	const double Heading = Jet.CompassHeading();
	const double PxPerDeg = 3.0 * S;
	Rect(CX - HalfW, Y, 2 * HalfW, H, FLinearColor(0.05f, 0.06f, 0.08f, 0.85f));
	auto DegX = [&](double Deg) { return CX + static_cast<float>(OsdsJetNav::Wrap180(Deg - Heading) * PxPerDeg); };
	for (int32 Deg = 0; Deg < 360; Deg += 5)
	{
		const float X = DegX(Deg);
		if (X < CX - HalfW + 3 || X > CX + HalfW - 3) continue;
		const bool bTen = Deg % 10 == 0;
		Line(FVector2D(X, Y), FVector2D(X, Y + (bTen ? 8.f : 4.f) * S), White, 1.5f * S);
		if (Deg % 30 == 0 && FMath::Abs(X - CX) > 22.f * S) Text(HeadingLabel(Deg), Deg % 90 == 0, 11.f * S, X, Y + 9.f * S, White, 0);
	}
	// The bearing to the next point, and the ground track.
	if (Jet.GetRoute().ActivePoint())
	{
		const double Bearing = OsdsJetNav::BearingDeg(Jet.GetActorLocation(), Jet.RoutePointCm(Jet.GetRoute().Active));
		const float X = FMath::Clamp(DegX(Bearing), CX - HalfW + 6.f * S, CX + HalfW - 6.f * S);
		const FVector2D Bug[3] = { FVector2D(X, Y + 1.f * S), FVector2D(X - 7.f * S, Y + 11.f * S), FVector2D(X + 7.f * S, Y + 11.f * S) };
		Fill(Bug, Magenta);
	}
	if (Jet.GroundSpeedKnots() > 20.0)
	{
		const float X = DegX(Jet.TrackHeading());
		if (X > CX - HalfW && X < CX + HalfW) Diamond(FVector2D(X, Y + H - 6.f * S), 4.f * S, Green, false);
	}
	Rect(CX - 22.f * S, Y - 4.f * S, 44.f * S, 21.f * S, FLinearColor(0, 0, 0, 0.95f));
	Frame(CX - 22.f * S, Y - 4.f * S, 44.f * S, 21.f * S, White, 1.5f * S);
	Text(FString::Printf(TEXT("%03d"), FMath::RoundToInt(Heading) % 360), true, 13.f * S, CX, Y - 3.f * S, White, 0);
}

void FOsdsJetHud::DrawNavMap(const AOsdsSportJetPawn& Jet, float X, float Y, float W, float H)
{
	Rect(X, Y, W, H, Panel);
	const FVector2D Min(X + 2.f, Y + 2.f), Max(X + W - 2.f, Y + H - 2.f);
	const FVector2D Centre(X + W * 0.5f, Y + H * 0.66f);
	const double RangeNm = MapRangesNm[FMath::Clamp(Jet.GetMapRange(), 0, static_cast<int32>(UE_ARRAY_COUNT(MapRangesNm)) - 1)];
	// The range is the distance from the jet to the top of the map.
	const double PxPerM = (Centre.Y - Y - 14.0 * S) / (RangeNm * OsdsJetNav::MetresPerNm);
	const FVector Here = Jet.GetActorLocation();
	const double Heading = FMath::DegreesToRadians(Jet.CompassHeading());
	auto ToMap = [&](const FVector& WorldCm)
	{
		const double East = (WorldCm.X - Here.X) * 0.01, North = -(WorldCm.Y - Here.Y) * 0.01;
		const double Right = East * FMath::Cos(Heading) - North * FMath::Sin(Heading);
		const double Ahead = East * FMath::Sin(Heading) + North * FMath::Cos(Heading);
		return Centre + FVector2D(Right, -Ahead) * PxPerM;
	};
	auto Segment = [&](const FVector2D& A0, const FVector2D& B0, const FLinearColor& Color, float Thick)
	{
		FVector2D A = A0, B = B0;
		if (ClipToBox(A, B, Min, Max)) Line(A, B, Color, Thick);
	};

	// Range rings at half and full range.
	for (double Ring : { 0.5, 1.0 })
	{
		const double R = Ring * RangeNm * OsdsJetNav::MetresPerNm * PxPerM;
		for (int32 i = 0; i < 48; i += 2)
		{
			const double A0 = UE_DOUBLE_TWO_PI * i / 48, A1 = UE_DOUBLE_TWO_PI * (i + 1) / 48;
			Segment(Centre + FVector2D(FMath::Cos(A0), FMath::Sin(A0)) * R, Centre + FVector2D(FMath::Cos(A1), FMath::Sin(A1)) * R, FLinearColor(1, 1, 1, 0.25f), 1.f * S);
		}
	}
	// North.
	{
		const FVector2D N = Centre + FVector2D(-FMath::Sin(Heading), -FMath::Cos(Heading)) * (RangeNm * 0.5 * OsdsJetNav::MetresPerNm * PxPerM);
		if (N.X > Min.X + 6 && N.X < Max.X - 6 && N.Y > Min.Y + 6 && N.Y < Max.Y - 10) Text(TEXT("N"), true, 11.f * S, N.X, N.Y - 8.f * S, Cyan, 0);
	}

	// The runway.
	if (const AOsdsWorldStreamer* Stream = Jet.GetStreamer())
	{
		const FOsdsWorldFrame& WorldFrame = Stream->GetFrame();
		const FVector North = WorldFrame.LonLatToWorldCm(AOsdsSportJetPawn::StartLongitude, AOsdsSportJetPawn::StartLatitude + 0.00108);
		const FVector South = WorldFrame.LonLatToWorldCm(AOsdsSportJetPawn::RunwayEndLongitude, AOsdsSportJetPawn::RunwayEndLatitude - 0.00108);
		Segment(ToMap(North), ToMap(South), White, FMath::Max(3.f * S, static_cast<float>(45.0 * PxPerM)));
	}

	// The route: passed legs grey, the active leg bright, later legs thin.
	const FOsdsJetRoute& Route = Jet.GetRoute();
	FVector2D Previous = Centre;
	for (int32 i = Route.Active; i < Route.Points.Num(); ++i)
	{
		const FVector2D P = ToMap(Jet.RoutePointCm(i));
		Segment(Previous, P, i == Route.Active ? Magenta : FLinearColor(Magenta.R, Magenta.G, Magenta.B, 0.55f), (i == Route.Active ? 3.f : 2.f) * S);
		Previous = P;
	}
	for (int32 i = 0; i < Route.Points.Num(); ++i)
	{
		const FVector2D P = ToMap(Jet.RoutePointCm(i));
		if (P.X < Min.X + 4 || P.X > Max.X - 4 || P.Y < Min.Y + 4 || P.Y > Max.Y - 4) continue;
		const FLinearColor Color = i < Route.Active ? Grey : (i == Route.Active ? Magenta : White);
		Diamond(P, 5.f * S, Color, i == Route.Active);
		Text(Route.Points[i].Name, i == Route.Active, 10.f * S, P.X + 8.f * S, P.Y - 7.f * S, Color);
	}

	// Where the jet will be in 60 s on its present track.
	if (Jet.GroundSpeedKnots() > 20.0)
	{
		const FVector Ahead = Here + Jet.GetJet().VelocityMps * 6000.0;
		Segment(Centre, ToMap(Ahead), Green, 1.5f * S);
	}
	// The jet.
	const FVector2D Plane[] = { Centre + FVector2D(0, -11) * S, Centre + FVector2D(9, 7) * S, Centre + FVector2D(0, 3) * S, Centre + FVector2D(-9, 7) * S };
	Fill(Plane, Yellow);

	Text(FString::Printf(TEXT("%03d°  HDG UP"), FMath::RoundToInt(Jet.CompassHeading()) % 360), true, 11.f * S, X + 8.f * S, Y + 5.f * S, White);
	Text(FString::Printf(TEXT("%g NM  (M)"), RangeNm), false, 10.f * S, X + W - 8.f * S, Y + 6.f * S, Grey, 1);
	Frame(X, Y, W, H, FLinearColor(1, 1, 1, 0.18f), 1.f * S);
}

void FOsdsJetHud::DrawEnginePanel(const AOsdsSportJetPawn& Jet, float X, float Bottom)
{
	// The controls show for the first 12 s of a flight and while H is on; then they fold away.
	const bool bHelp = Jet.IsHelpShown();
	HelpOpen += ((bHelp ? 1.f : 0.f) - HelpOpen) * (1.f - FMath::Exp(-LastDt / 0.12f));
	const float W = 270.f * S;
	const float HelpH = 118.f * S * HelpOpen;
	const float H = 96.f * S + HelpH;
	const float Y = Bottom - H;
	Rect(X, Y, W, H, Panel);
	// N1: the fan speed follows the spooled thrust (idle about 22 %).
	const double N1 = 22.0 + 78.0 * Jet.GetJet().EngineSpool();
	const float BarX = X + 12.f * S, BarY = Y + 30.f * S, BarW = W - 96.f * S, BarH = 12.f * S;
	Text(TEXT("Engine"), true, 11.f * S, BarX, Y + 8.f * S, Grey);
	Text(FString::Printf(TEXT("N1 %d%%"), FMath::RoundToInt(N1)), true, 13.f * S, X + W - 12.f * S, Y + 24.f * S, N1 > 98.0 ? Amber : White, 1);
	Rect(BarX, BarY, BarW, BarH, FLinearColor(1, 1, 1, 0.12f));
	Rect(BarX, BarY, BarW * static_cast<float>(N1 / 100.0), BarH, Green);
	const float Caret = BarX + BarW * static_cast<float>((22.0 + 78.0 * Jet.ThrottlePercent() / 100.0) / 100.0);
	const FVector2D Mark[3] = { FVector2D(Caret, BarY - 1.f * S), FVector2D(Caret - 5.f * S, BarY - 9.f * S), FVector2D(Caret + 5.f * S, BarY - 9.f * S) };
	Fill(Mark, Cyan);
	const float RowY = BarY + 22.f * S;
	Text(FString::Printf(TEXT("Throttle %d%%"), Jet.ThrottlePercent()), false, 11.f * S, BarX, RowY, Cyan);
	Text(FString::Printf(TEXT("Outside %d°C"), FMath::RoundToInt(Jet.OutsideAirTempC())), false, 11.f * S, X + W - 12.f * S, RowY, Grey, 1);
	const TCHAR* Gear = Jet.GearState() > 0.99 ? TEXT("Gear down") : Jet.GearState() < 0.01 ? TEXT("Gear up") : TEXT("Gear moving");
	const FLinearColor GearColor = Jet.GearState() > 0.99 ? Green : Jet.GearState() < 0.01 ? White : Amber;
	Text(Gear, true, 11.f * S, BarX, RowY + 20.f * S, GearColor);
	if (Jet.IsBraking()) Text(TEXT("Brakes"), true, 11.f * S, X + W - 12.f * S, RowY + 20.f * S, Amber, 1);
	else if (Jet.IsSmokeOn()) Text(TEXT("Smoke on"), true, 11.f * S, X + W - 12.f * S, RowY + 20.f * S, Cyan, 1);
	else Text(TEXT("H  controls"), false, 10.f * S, X + W - 12.f * S, RowY + 21.f * S, Grey, 1);

	if (HelpOpen < 0.05f) return;
	const FLinearColor HintColor(0.82f, 0.84f, 0.84f, HelpOpen);
	const TCHAR* Lines[][2] = {
		{ TEXT("W  S"), TEXT("throttle") },
		{ TEXT("Arrows"), TEXT("pitch and roll") },
		{ TEXT("Q  E"), TEXT("rudder") },
		{ TEXT("G"), TEXT("landing gear") },
		{ TEXT("N"), TEXT("next place to fly to") },
		{ TEXT("M  T"), TEXT("map range, smoke") },
		{ TEXT("R"), TEXT("restart on the runway") },
	};
	const float HintY = Y + 96.f * S;
	for (int32 i = 0; i < UE_ARRAY_COUNT(Lines); ++i)
	{
		const float LineY = HintY + i * 16.f * S;
		if (LineY + 14.f * S > Bottom) break;
		Text(Lines[i][0], true, 10.f * S, BarX, LineY, HintColor);
		Text(Lines[i][1], false, 10.f * S, BarX + 62.f * S, LineY, HintColor);
	}
}
void FOsdsJetHud::DrawNextPoint(const AOsdsSportJetPawn& Jet)
{
	// The destination sign, in the colours of an airfield direction sign: yellow on black.
	const FOsdsJetWaypoint* Point = Jet.GetRoute().ActivePoint();
	if (!Point) return;
	const FVector Target = Jet.RoutePointCm(Jet.GetRoute().Active);
	const double DistM = OsdsJetNav::GroundDistanceM(Jet.GetActorLocation(), Target);
	const double Bearing = OsdsJetNav::BearingDeg(Jet.GetActorLocation(), Target);
	const double Turn = OsdsJetNav::Wrap180(Bearing - Jet.CompassHeading());
	const double GsMps = Jet.GroundSpeedKnots() / 1.943844;
	FString Ete = TEXT("");
	if (GsMps > 10.0)
	{
		const int32 Seconds = FMath::RoundToInt(DistM / GsMps);
		Ete = FString::Printf(TEXT("   %d:%02d"), Seconds / 60, Seconds % 60);
	}
	if (Jet.GetRoute().Name != ShownRoute)
	{
		ShownRoute = Jet.GetRoute().Name;
		SignChangedAt = Clock;
	}
	// A new destination slides the sign in (220 ms, ease out) so the change is seen.
	const float T = FMath::Clamp(static_cast<float>((Clock - SignChangedAt) / 0.22), 0.f, 1.f);
	const float Ease = 1.f - FMath::Pow(1.f - T, 3.f);
	const FLinearColor SignYellow(0.98f, 0.78f, 0.f, 1.f), SignBlack(0.02f, 0.02f, 0.02f, 0.9f);
	const float W = 390.f * S, H = 76.f * S;
	const float X = 28.f * S - (1.f - Ease) * 40.f * S, Y = 28.f * S;
	Rect(X, Y, W, H, FLinearColor(SignBlack.R, SignBlack.G, SignBlack.B, 0.9f * Ease));
	Frame(X + 3.f * S, Y + 3.f * S, W - 6.f * S, H - 6.f * S, FLinearColor(SignYellow.R, SignYellow.G, SignYellow.B, Ease), 2.f * S);
	// The arrow: which way to turn to the next point (up is straight ahead).
	const FVector2D ArrowC(X + 40.f * S, Y + H * 0.5f);
	const double A = FMath::DegreesToRadians(Turn);
	const FVector2D Fwd(FMath::Sin(A), -FMath::Cos(A)), Side(-Fwd.Y, Fwd.X);
	const FVector2D Head[3] = { ArrowC + Fwd * (20.0 * S), ArrowC + Side * (13.0 * S), ArrowC - Side * (13.0 * S) };
	Fill(Head, SignYellow);
	Line(ArrowC, ArrowC - Fwd * (18.0 * S), SignYellow, 7.f * S);
	Text(Point->Name, true, 19.f * S, X + 74.f * S, Y + 10.f * S, SignYellow);
	const FString Detail = FString::Printf(TEXT("%.1f nm   %03d°   %s ft%s"), DistM / OsdsJetNav::MetresPerNm, FMath::RoundToInt(Bearing) % 360,
		*Thousands(FMath::RoundToInt(Point->AltitudeFt)), *Ete);
	Text(Detail, false, 12.f * S, X + 74.f * S, Y + 44.f * S, White);
	Text(TEXT("N  next place"), false, 10.f * S, X + 4.f * S, Y + H + 6.f * S, Grey);
}
void FOsdsJetHud::DrawWorldMarker(const AOsdsSportJetPawn& Jet)
{
	const APlayerController* Player = Hud->PlayerOwner;
	const APlayerCameraManager* Camera = Player ? Player->PlayerCameraManager.Get() : nullptr;
	const FOsdsJetWaypoint* Point = Jet.GetRoute().ActivePoint();
	if (!Camera || !Point) return;
	const FVector Target = Jet.RoutePointCm(Jet.GetRoute().Active);
	const FVector Eye = Camera->GetCameraLocation();
	const FVector2D Mid(Canvas->ClipX * 0.5f, Canvas->ClipY * 0.5f);
	const double Nm = OsdsJetNav::GroundDistanceM(Jet.GetActorLocation(), Target) / OsdsJetNav::MetresPerNm;
	const FString Label = FString::Printf(TEXT("%s  %.1f nm"), *Point->Name, Nm);
	const bool bAhead = FVector::DotProduct(Target - Eye, Camera->GetCameraRotation().Vector()) > 100.0;
	const FVector Screen = Canvas->Project(Target, false);
	const FVector2D P(Screen.X, Screen.Y);
	const float Margin = 60.f * S;
	if (bAhead && P.X > Margin && P.Y > Margin && P.X < Canvas->ClipX - Margin && P.Y < Canvas->ClipY - Margin)
	{
		Diamond(P, 11.f * S, Magenta, false);
		Diamond(P, 3.f * S, Magenta, true);
		Text(Label, true, 11.f * S, P.X, P.Y + 14.f * S, Magenta, 0);
		return;
	}
	// Off the screen: an arrow on a ring round the middle, pointing the way to turn.
	const double Turn = FMath::DegreesToRadians(OsdsJetNav::Wrap180(OsdsJetNav::BearingDeg(Jet.GetActorLocation(), Target) - Jet.CompassHeading()));
	const FVector2D Dir(FMath::Sin(Turn), -FMath::Cos(Turn));
	const FVector2D At = Mid + FVector2D(Dir.X * Canvas->ClipY * 0.40, Dir.Y * Canvas->ClipY * 0.30);
	const FVector2D Side(-Dir.Y, Dir.X);
	const FVector2D Head[3] = { At + Dir * (16.0 * S), At + Side * (10.0 * S) - Dir * (4.0 * S), At - Side * (10.0 * S) - Dir * (4.0 * S) };
	Fill(Head, Magenta);
	Text(Label, true, 10.f * S, At.X, At.Y + (Dir.Y > 0.3 ? -30.f : 14.f) * S, Magenta, 0);
}
void FOsdsJetHud::DrawWarnings(const AOsdsSportJetPawn& Jet)
{
	const bool bFlash = FMath::Fmod(Clock, 0.8) < 0.5;
	auto Box = [&](const FString& Str, const FLinearColor& Color)
	{
		const float W = 190.f * S, H = 38.f * S, X = Canvas->ClipX * 0.5f - W * 0.5f, Y = Canvas->ClipY * 0.16f;
		Rect(X, Y, W, H, FLinearColor(0, 0, 0, 0.55f));
		Frame(X, Y, W, H, Color, 3.f * S);
		Text(Str, true, 19.f * S, X + W * 0.5f, Y + 6.f * S, Color, 0);
	};
	if (Jet.HasCrashed()) Box(TEXT("CRASHED  -  R"), Red);
	else if (Jet.IsPullUpWarning()) { if (bFlash) Box(TEXT("PULL UP"), Red); }
	else if (Jet.IsStallWarning()) { if (bFlash) Box(TEXT("STALL"), Amber); }
	else if (Jet.IndicatedKnots() > 350.0 || Jet.MachNumber() > 0.80) Box(TEXT("OVERSPEED"), Red);
}
