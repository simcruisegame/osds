// Copyright OSDS contributors. All Rights Reserved.

#include "Presentation/OsdsCarClock.h"
#include "Environment/OsdsTimeOfDay.h"
#include "Rendering/OsdsShaderSafety.h"

#include "Materials/Material.h"
#include "UObject/StrongObjectPtr.h"

#if WITH_EDITOR
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#endif

namespace
{
	// UV: the mesh's texture coordinates. BoxMin, BoxMax: the digits' box in the texture (u, v);
	// FlipV: 1 when the mesh shows the texture upside down (as the NB's does). Minutes after
	// midnight in Minutes; Backlight in nits. The box is cleared to the LCD's background (read
	// at Clear) and the time drawn as H:MM or HH:MM in dark segments, right-aligned like the
	// real clock.
	const TCHAR* ClockCode = TEXT(R"HLSL(
float3 bg = Texture2DSample(Tex, TexSampler, Clear.xy).rgb;
float3 col = Texture2DSample(Tex, TexSampler, UV).rgb;
// A mesh may map the texture more than once (wrapped): the box is tested in the first
// copy, and a second display on the texture's wrapped copy (V below 0) can be a radio.
float2 q = (frac(UV) - BoxMin.xy) / (BoxMax.xy - BoxMin.xy);
const bool radio = RadioTenths > 0.5 && UV.y < 0.0;
if (all(q >= 0.0) && all(q <= 1.0))
{
	col = bg;
	if (FlipV > 0.5) q.y = 1.0 - q.y;
	int m = (int)round(Minutes);
	int h = (m / 60) % 12; if (h == 0) h = 12;
	int mm = m % 60;
	int digits[4] = { h / 10, h % 10, mm / 10, mm % 10 };
	// Cells across the box: tens of hours (narrow), hours, colon, tens of minutes, minutes.
	float x0[5] = { 0.00, 0.14, 0.40, 0.50, 0.76 };
	float x1[5] = { 0.10, 0.36, 0.46, 0.72, 0.98 };
	if (radio)
	{
		// The tuned FM station: hundreds (narrow 1), tens, ones, a decimal point, tenths.
		int f = (int)round(RadioTenths);
		digits[0] = (f / 1000) % 10; digits[1] = (f / 100) % 10; digits[2] = (f / 10) % 10; digits[3] = f % 10;
		x0[0] = 0.00; x1[0] = 0.10; x0[1] = 0.14; x1[1] = 0.36; x0[2] = 0.40; x1[2] = 0.62; x0[3] = 0.64; x1[3] = 0.72; x0[4] = 0.76; x1[4] = 0.98;
	}
	const int masks[10] = { 0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F };
	float ink = 0.0;
	for (int c = 0; c < 5; c++)
	{
		if (q.x < x0[c] || q.x > x1[c]) continue;
		float2 p = float2((q.x - x0[c]) / (x1[c] - x0[c]), (q.y - 0.12) / 0.76);
		if (p.y < 0.0 || p.y > 1.0) continue;
		if (!radio && c == 2)
		{
			ink = max(ink, step(length((p - float2(0.5, 0.32)) * float2(1.0, 2.2)), 0.22));
			ink = max(ink, step(length((p - float2(0.5, 0.68)) * float2(1.0, 2.2)), 0.22));
			continue;
		}
		if (radio && c == 3)
		{
			ink = max(ink, step(length((p - float2(0.5, 0.92)) * float2(1.0, 2.2)), 0.3));
			continue;
		}
		int d = radio ? (c < 3 ? digits[c] : digits[3]) : (c < 2 ? digits[c] : digits[c - 1]);
		if (c == 0) { if (d == 0) continue; p.x = 0.6 + p.x * 0.4; }
		int mask = masks[d];
		const float t = 0.09, tv = 0.13;
		// a top, b top-right, c bottom-right, d bottom, e bottom-left, f top-left, g middle
		float s = 0.0;
		s += ((mask >> 0) & 1) * step(abs(p.y - 0.05), t) * step(abs(p.x - 0.5), 0.32);
		s += ((mask >> 1) & 1) * step(abs(p.x - 0.88), tv) * step(abs(p.y - 0.27), 0.2);
		s += ((mask >> 2) & 1) * step(abs(p.x - 0.88), tv) * step(abs(p.y - 0.73), 0.2);
		s += ((mask >> 3) & 1) * step(abs(p.y - 0.95), t) * step(abs(p.x - 0.5), 0.32);
		s += ((mask >> 4) & 1) * step(abs(p.x - 0.12), tv) * step(abs(p.y - 0.73), 0.2);
		s += ((mask >> 5) & 1) * step(abs(p.x - 0.12), tv) * step(abs(p.y - 0.27), 0.2);
		s += ((mask >> 6) & 1) * step(abs(p.y - 0.5), t) * step(abs(p.x - 0.5), 0.32);
		ink = max(ink, saturate(s));
	}
	col = lerp(col, Ink.rgb, ink);
}
Emis = col * Backlight;
return col;
)HLSL");

	// A digital cluster: pixel coordinates as the screen reads (y down), angles clockwise from
	// 12 o'clock. The painted lit arc (light grey, unsaturated) is erased to the background, the
	// live arc drawn from 0 r/min to Rpm, and the speed written in seven-segment digits centred
	// in its box. Arc: start angle, degrees per 1000 r/min, the painted arc's end angle.
	// BarMax.z above 0: a straight bar instead, 0 r/min at BarMin.x and BarMax.z r/min at BarMax.x,
	// with the speed's unit and the gear (-1 reverse, 0 neutral) written too.
	const TCHAR* ScreenCode = TEXT(R"HLSL(
float2 px = float2(frac(UV.x) * TexSize.x, (FlipV > 0.5 ? 1.0 - frac(UV.y) : frac(UV.y)) * TexSize.y);
float3 bg = float3(0.005, 0.005, 0.007);
float3 col = bg;
if (SpeedOnly < 0.5)
{
	col = Texture2DSample(Tex, TexSampler, UV).rgb;
	bg = Texture2DSample(Tex, TexSampler, Clear.xy).rgb;
}
if (SpeedOnly < 0.5 && BarMax.z > 0.5)
{
	float barEnd = lerp(BarMin.x, BarMax.x, saturate(Rpm / BarMax.z));
	float inBar = step(BarMin.y, px.y) * step(px.y, BarMax.y) * step(BarMin.x, px.x) * (1.0 - smoothstep(barEnd - 1.0, barEnd + 1.0, px.x));
	col = lerp(col, float3(0.93, 0.93, 0.93), inBar * step(0.5, Rpm));
	float2 g = (px - GearMin.xy) / max(GearMax.xy - GearMin.xy, float2(1.0, 1.0));
	if (GearMax.x > GearMin.x && all(g >= 0.0) && all(g < 1.0))
	{
		// Five-by-seven glyphs: R, N, 1 to 8.
		const uint gearRows[70] = {
			30, 17, 17, 30, 20, 18, 17,
			17, 17, 25, 21, 19, 17, 17,
			4, 12, 4, 4, 4, 4, 14,
			14, 17, 1, 2, 4, 8, 31,
			31, 2, 4, 2, 1, 17, 14,
			2, 6, 10, 18, 31, 2, 2,
			31, 16, 30, 1, 1, 17, 14,
			6, 8, 16, 30, 17, 17, 14,
			31, 1, 2, 4, 8, 8, 8,
			14, 17, 17, 14, 17, 17, 14
		};
		int glyph = (int)round(clamp(Gear, -1.0, 8.0)) + 1;
		if (((gearRows[glyph * 7 + (int)floor(g.y * 7.0)] >> (4 - (int)floor(g.x * 5.0))) & 1u) != 0u)
		{
			col = float3(0.95, 0.95, 0.95);
		}
	}
}
else if (SpeedOnly < 0.5)
{
	float2 d = px - Centre.xy;
	float r = length(d);
	float ang = degrees(atan2(d.x, -d.y));
	float luma = dot(col, float3(0.3, 0.59, 0.11));
	float sat = max(col.r, max(col.g, col.b)) - min(col.r, min(col.g, col.b));
	if (r > Band.x - 4.0 && r < Band.y + 3.0 && ang > Arc.x - 8.0 && ang < Arc.z + 6.0 && luma > 0.25 && sat < 0.25)
	{
		col = bg;
	}
	float endAng = Arc.x + Arc.y * Rpm / 1000.0;
	float inBand = smoothstep(Band.x - 1.0, Band.x + 1.0, r) * (1.0 - smoothstep(Band.y - 1.0, Band.y + 1.0, r));
	float inAng = smoothstep(Arc.x - 0.4, Arc.x + 0.4, ang) * (1.0 - smoothstep(endAng - 0.4, endAng + 0.4, ang));
	col = lerp(col, float3(0.93, 0.93, 0.93), inBand * inAng * step(0.5, Rpm));
}
float2 q = (px - SpeedMin.xy) / (SpeedMax.xy - SpeedMin.xy);
if (all(q >= 0.0) && all(q <= 1.0))
{
	col = bg;
	int v = (int)round(clamp(Mph, 0.0, 999.0));
	int n = v >= 100 ? 3 : (v >= 10 ? 2 : 1);
	int digits[3] = { (v / 100) % 10, (v / 10) % 10, v % 10 };
	const int masks[10] = { 0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F };
	float cell = 0.31;
	float left = 0.5 - 0.5 * cell * n;
	float ink = 0.0;
	for (int c = 0; c < 3; c++)
	{
		if (c < 3 - n) continue;
		float x0 = left + cell * (c - (3 - n));
		float2 p = float2((q.x - x0) / (cell * 0.86), q.y);
		if (p.x < 0.0 || p.x > 1.0) continue;
		int mask = masks[digits[c]];
		const float t = 0.07, tv = 0.12;
		// Segments with edges a screen pixel wide (fwidth): hard steps aliased into garble at the
		// few pixels a cluster digit covers from the seat (Jasper review).
		float fx = max(fwidth(p.x), 1e-4), fy = max(fwidth(p.y), 1e-4);
		float s = 0.0;
		s += ((mask >> 0) & 1) * saturate((t - abs(p.y - 0.05)) / fy + 0.5) * saturate((0.34 - abs(p.x - 0.5)) / fx + 0.5);
		s += ((mask >> 1) & 1) * saturate((tv - abs(p.x - 0.88)) / fx + 0.5) * saturate((0.2 - abs(p.y - 0.27)) / fy + 0.5);
		s += ((mask >> 2) & 1) * saturate((tv - abs(p.x - 0.88)) / fx + 0.5) * saturate((0.2 - abs(p.y - 0.73)) / fy + 0.5);
		s += ((mask >> 3) & 1) * saturate((t - abs(p.y - 0.95)) / fy + 0.5) * saturate((0.34 - abs(p.x - 0.5)) / fx + 0.5);
		s += ((mask >> 4) & 1) * saturate((tv - abs(p.x - 0.12)) / fx + 0.5) * saturate((0.2 - abs(p.y - 0.73)) / fy + 0.5);
		s += ((mask >> 5) & 1) * saturate((tv - abs(p.x - 0.12)) / fx + 0.5) * saturate((0.2 - abs(p.y - 0.27)) / fy + 0.5);
		s += ((mask >> 6) & 1) * saturate((t - abs(p.y - 0.5)) / fy + 0.5) * saturate((0.34 - abs(p.x - 0.5)) / fx + 0.5);
		ink = max(ink, saturate(s));
	}
	col = lerp(col, float3(0.95, 0.95, 0.95), ink);
}
if (SpeedOnly > 0.5 || BarMax.z > 0.5)
{
	float2 unit = (px - UnitMin.xy) / (UnitMax.xy - UnitMin.xy);
	// Five-by-seven lowercase glyphs (m, p, h, k, slash), with one column of spacing.
	float textX = unit.x * 4.0 - (Metric > 0.5 ? 0.0 : 0.5);
	int textLength = Metric > 0.5 ? 4 : 3;
	if (textX >= 0.0 && textX < textLength && unit.y >= 0.0 && unit.y < 1.0)
	{
		int4 letters = Metric > 0.5 ? int4(3, 0, 4, 2) : int4(0, 1, 2, 0);
		int letter = letters[(int)floor(textX)];
		const uint rows[35] = {
			0, 0, 26, 21, 21, 21, 21,
			0, 0, 30, 17, 30, 16, 16,
			16, 16, 30, 17, 17, 17, 17,
			16, 18, 20, 24, 20, 18, 17,
			1, 1, 2, 4, 8, 16, 16
		};
		int row = (int)floor(unit.y * 7.0);
		int column = (int)floor(frac(textX) * 6.0);
		if (column < 5 && ((rows[letter * 7 + row] >> (4 - column)) & 1u) != 0u)
		{
			col = float3(0.85, 0.85, 0.85);
		}
	}
}
Emis = col * Backlight;
return col;
)HLSL");
}

namespace OsdsCarClock
{
	int32 LocalMinutes(const FDateTime& Utc, double LatitudeDeg, double LongitudeDeg)
	{
		const FDateTime Local = OsdsTimeOfDay::ToLocal(Utc, OsdsTimeOfDay::ZoneAt(LatitudeDeg, LongitudeDeg));
		return Local.GetHour() * 60 + Local.GetMinute();
	}

	FString Format12(int32 Minutes)
	{
		int32 H = (Minutes / 60) % 12;
		if (H == 0) H = 12;
		return FString::Printf(TEXT("%d:%02d"), H, Minutes % 60);
	}

	UMaterialInterface* Get()
	{
		static TStrongObjectPtr<UMaterialInterface> Cached;
		if (Cached.IsValid())
		{
			return Cached.Get();
		}
		// Editor builds make it from the code (a saved copy would hide a change); packaged
		// builds load the copy the OsdsBuildWorldMaterials commandlet saved.
		UMaterialInterface* Material = nullptr;
#if !WITH_EDITOR
		Material = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Vehicle/Materials/M_OsdsCarClock.M_OsdsCarClock"), nullptr, LOAD_NoWarn | LOAD_Quiet);
#endif
#if WITH_EDITOR
		if (!Material && (FApp::CanEverRender() || IsRunningCommandlet()))
		{
			UMaterial* Built = NewObject<UMaterial>(GetTransientPackage(), TEXT("M_OsdsCarClock"), RF_Transient);
			// The display is a section of a Nanite cabin part: a material without Nanite usage
			// sends the whole part to its coarse fallback mesh.
			Built->SetUsageByFlag(MATUSAGE_Nanite, true);
			UMaterialExpressionCustom* Custom = NewObject<UMaterialExpressionCustom>(Built);
			Built->GetExpressionCollection().AddExpression(Custom);
			Custom->OutputType = CMOT_Float3;
			Custom->Description = TEXT("OSDS dashboard clock");
			Custom->Code = ClockCode;
			Custom->Inputs.Reset();
			Custom->AdditionalOutputs.Add({ FName(TEXT("Emis")), CMOT_Float3 });
			auto Input = [&](const TCHAR* Name, UMaterialExpression* Expression)
			{
				FCustomInput In;
				In.InputName = Name;
				In.Input.Connect(0, Expression);
				Custom->Inputs.Add(In);
			};
			auto Add = [&](auto* Expression) { Built->GetExpressionCollection().AddExpression(Expression); return Expression; };
			auto Scalar = [&](const TCHAR* Name, float Value)
			{
				UMaterialExpressionScalarParameter* P = Add(NewObject<UMaterialExpressionScalarParameter>(Built));
				P->ParameterName = Name;
				P->DefaultValue = Value;
				return P;
			};
			auto Vector = [&](const TCHAR* Name, const FLinearColor& Value)
			{
				UMaterialExpressionVectorParameter* P = Add(NewObject<UMaterialExpressionVectorParameter>(Built));
				P->ParameterName = Name;
				P->DefaultValue = Value;
				return P;
			};
			UMaterialExpressionTextureObjectParameter* Tex = Add(NewObject<UMaterialExpressionTextureObjectParameter>(Built));
			Tex->ParameterName = TEXT("BaseTexture");
			Tex->Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
			Input(TEXT("Tex"), Tex);
			Input(TEXT("UV"), Add(NewObject<UMaterialExpressionTextureCoordinate>(Built)));
			Input(TEXT("BoxMin"), Vector(TEXT("BoxMin"), FLinearColor(0.6f, 0.1f, 0.f, 0.f)));
			Input(TEXT("BoxMax"), Vector(TEXT("BoxMax"), FLinearColor(0.97f, 0.9f, 0.f, 0.f)));
			Input(TEXT("Clear"), Vector(TEXT("Clear"), FLinearColor(0.3f, 0.5f, 0.f, 0.f)));
			Input(TEXT("Ink"), Vector(TEXT("Ink"), FLinearColor(0.012f, 0.03f, 0.02f, 1.f)));
			Input(TEXT("FlipV"), Scalar(TEXT("FlipV"), 0.f));
			Input(TEXT("Minutes"), Scalar(TEXT("Minutes"), 615.f));
			Input(TEXT("Backlight"), Scalar(TEXT("Backlight"), 25.f));
			Input(TEXT("RadioTenths"), Scalar(TEXT("RadioTenths"), 0.f));
			Custom->RebuildOutputs();
			Built->GetEditorOnlyData()->BaseColor.Connect(0, Custom);
			Built->GetEditorOnlyData()->EmissiveColor.Connect(1, Custom);
			Built->GetEditorOnlyData()->Roughness.Connect(0, Scalar(TEXT("Roughness"), 0.35f));
			Built->PreEditChange(nullptr);
			OsdsShaderSafety::PatchForRayTracing(Built);
			Built->PostEditChange();
			Material = Built;
		}
#endif
		if (Material)
		{
			Cached.Reset(Material);
		}
		return Material;
	}
}

namespace OsdsCarScreen
{
	UMaterialInterface* Get()
	{
		static TStrongObjectPtr<UMaterialInterface> Cached;
		if (Cached.IsValid())
		{
			return Cached.Get();
		}
		UMaterialInterface* Material = nullptr;
#if !WITH_EDITOR
		Material = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Vehicle/Materials/M_OsdsCarScreen.M_OsdsCarScreen"), nullptr, LOAD_NoWarn | LOAD_Quiet);
#endif
#if WITH_EDITOR
		if (!Material && (FApp::CanEverRender() || IsRunningCommandlet()))
		{
			UMaterial* Built = NewObject<UMaterial>(GetTransientPackage(), TEXT("M_OsdsCarScreen"), RF_Transient);
			Built->SetUsageByFlag(MATUSAGE_Nanite, true);
			UMaterialExpressionCustom* Custom = NewObject<UMaterialExpressionCustom>(Built);
			Built->GetExpressionCollection().AddExpression(Custom);
			Custom->OutputType = CMOT_Float3;
			Custom->Description = TEXT("OSDS digital cluster");
			Custom->Code = ScreenCode;
			Custom->Inputs.Reset();
			Custom->AdditionalOutputs.Add({ FName(TEXT("Emis")), CMOT_Float3 });
			auto Input = [&](const TCHAR* Name, UMaterialExpression* Expression)
			{
				FCustomInput In;
				In.InputName = Name;
				In.Input.Connect(0, Expression);
				Custom->Inputs.Add(In);
			};
			auto Add = [&](auto* Expression) { Built->GetExpressionCollection().AddExpression(Expression); return Expression; };
			auto Scalar = [&](const TCHAR* Name, float Value)
			{
				UMaterialExpressionScalarParameter* P = Add(NewObject<UMaterialExpressionScalarParameter>(Built));
				P->ParameterName = Name;
				P->DefaultValue = Value;
				return P;
			};
			auto Vector = [&](const TCHAR* Name, const FLinearColor& Value)
			{
				UMaterialExpressionVectorParameter* P = Add(NewObject<UMaterialExpressionVectorParameter>(Built));
				P->ParameterName = Name;
				P->DefaultValue = Value;
				return P;
			};
			UMaterialExpressionTextureObjectParameter* Tex = Add(NewObject<UMaterialExpressionTextureObjectParameter>(Built));
			Tex->ParameterName = TEXT("BaseTexture");
			Tex->Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
			Input(TEXT("Tex"), Tex);
			Input(TEXT("UV"), Add(NewObject<UMaterialExpressionTextureCoordinate>(Built)));
			Input(TEXT("TexSize"), Vector(TEXT("TexSize"), FLinearColor(1024.f, 512.f, 0.f, 0.f)));
			Input(TEXT("FlipV"), Scalar(TEXT("FlipV"), 0.f));
			Input(TEXT("Clear"), Vector(TEXT("Clear"), FLinearColor(0.5f, 0.5f, 0.f, 0.f)));
			Input(TEXT("Centre"), Vector(TEXT("Centre"), FLinearColor(512.f, 256.f, 0.f, 0.f)));
			Input(TEXT("Band"), Vector(TEXT("Band"), FLinearColor(120.f, 135.f, 0.f, 0.f)));
			Input(TEXT("Arc"), Vector(TEXT("Arc"), FLinearColor(-135.f, 37.5f, -100.f, 0.f)));
			Input(TEXT("SpeedMin"), Vector(TEXT("SpeedMin"), FLinearColor(470.f, 240.f, 0.f, 0.f)));
			Input(TEXT("SpeedMax"), Vector(TEXT("SpeedMax"), FLinearColor(556.f, 290.f, 0.f, 0.f)));
			Input(TEXT("Mph"), Scalar(TEXT("Mph"), 0.f));
			Input(TEXT("SpeedOnly"), Scalar(TEXT("SpeedOnly"), 0.f));
			Input(TEXT("Metric"), Scalar(TEXT("Metric"), 0.f));
			Input(TEXT("UnitMin"), Vector(TEXT("UnitMin"), FLinearColor(0.f, 0.f, 0.f, 0.f)));
			Input(TEXT("UnitMax"), Vector(TEXT("UnitMax"), FLinearColor(1.f, 1.f, 0.f, 0.f)));
			Input(TEXT("Rpm"), Scalar(TEXT("Rpm"), 0.f));
			Input(TEXT("BarMin"), Vector(TEXT("BarMin"), FLinearColor(0.f, 0.f, 0.f, 0.f)));
			Input(TEXT("BarMax"), Vector(TEXT("BarMax"), FLinearColor(0.f, 0.f, 0.f, 0.f)));
			Input(TEXT("GearMin"), Vector(TEXT("GearMin"), FLinearColor(0.f, 0.f, 0.f, 0.f)));
			Input(TEXT("GearMax"), Vector(TEXT("GearMax"), FLinearColor(0.f, 0.f, 0.f, 0.f)));
			Input(TEXT("Gear"), Scalar(TEXT("Gear"), 0.f));
			Input(TEXT("Backlight"), Scalar(TEXT("Backlight"), 120.f));
			Custom->RebuildOutputs();
			Built->GetEditorOnlyData()->BaseColor.Connect(0, Custom);
			Built->GetEditorOnlyData()->EmissiveColor.Connect(1, Custom);
			Built->GetEditorOnlyData()->Roughness.Connect(0, Scalar(TEXT("Roughness"), 0.2f));
			Built->PreEditChange(nullptr);
			OsdsShaderSafety::PatchForRayTracing(Built);
			Built->PostEditChange();
			Material = Built;
		}
#endif
		if (Material)
		{
			Cached.Reset(Material);
		}
		return Material;
	}
}
