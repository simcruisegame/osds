// Copyright OSDS contributors. All Rights Reserved.

// How the Brush's marks and things are drawn (ADR 0012). A mark is a cut-out of the surface it lies on (OsdsBrush.cpp),
// drawn with a mesh decal material: it writes colour, roughness and normal into the decal buffer over the lit surface,
// so it takes the surface's light, shadow and reflections and costs nothing where there is no mark. One shader
// branch per shape draws it from its own metres (UV0), its half size (UV2), its id and seed (UV1) and the table's
// colour and strength (the vertex colour). Every shape is filtered by the pixel's footprint and fades out with
// distance, so nothing shimmers. Things are a few faceted meshes of our own, instanced, coloured per instance.

#include "World/OsdsBrush.h"

#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "HAL/IConsoleManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/App.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectIterator.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsWorldResources.h"
#include "World/OsdsWorldTile.h"

#if WITH_EDITOR
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionLocalPosition.h"
#include "Materials/MaterialExpressionPixelDepth.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionVertexColor.h"
#include "Materials/MaterialExpressionVertexNormalWS.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#endif

namespace
{
	void OnDebug(IConsoleVariable*) { OsdsBrush::ApplySwitches(); }
	TAutoConsoleVariable<int32> CVarDebug(TEXT("osds.Brush.Debug"), 0,
		TEXT("1: every mark of the Brush drawn solid in a colour of its rule (data/knowledge/brush.json), to see what it put where. Live."),
		FConsoleVariableDelegate::CreateStatic(&OnDebug));

	float WetNow = 0.f;

#if WITH_EDITOR
	template <typename T>
	T* AddExpression(UMaterial* Material)
	{
		T* Expression = NewObject<T>(Material);
		Material->GetExpressionCollection().AddExpression(Expression);
		return Expression;
	}
	void AddInput(UMaterialExpressionCustom* Custom, const TCHAR* Name, UMaterialExpression* Expression, int32 OutputIndex = 0)
	{
		FCustomInput Input;
		Input.InputName = Name;
		Input.Input.Connect(OutputIndex, Expression);
		Custom->Inputs.Add(Input);
	}
	UMaterialExpression* Scalar(UMaterial* Material, const TCHAR* Name, float Default)
	{
		UMaterialExpressionScalarParameter* P = AddExpression<UMaterialExpressionScalarParameter>(Material);
		P->ParameterName = Name;
		P->DefaultValue = Default;
		return P;
	}
	UMaterialExpression* TexCoord(UMaterial* Material, int32 Index)
	{
		UMaterialExpressionTextureCoordinate* T = AddExpression<UMaterialExpressionTextureCoordinate>(Material);
		T->CoordinateIndex = Index;
		return T;
	}

	/**
	 * The marks. UV0: metres along (u) and across (v) the mark from its centre; UV1.x: shape + 32 x rule + 4096 x family,
	 * UV1.y: its seed; UV2: its half length and half width (m); vertex colour: the table's colour and strength.
	 * Widths and depths name their source where the table does (FHWA Distress Identification Manual); the rest are estimates.
	 */
	const TCHAR* MarkCode = TEXT(R"HLSL(
Opa = 0.0; Rough = 0.8; Nrm = VN;
float fam = floor(UV1.x / 4096.0 + 0.0001);
float rest = UV1.x - fam * 4096.0;
float rule = floor(rest / 32.0 + 0.0001);
float shape = floor(rest - rule * 32.0 + 0.5);
float seed = UV1.y;
uint fmask = (uint)(FamilyMask + 0.5);
if (((fmask >> (uint)fam) & 1u) == 0u) return float3(0.0, 0.0, 0.0);
float2 hs = max(UV2, float2(0.005, 0.005));
float2 q = UV0;
float2 n = q / hs;
float big = max(hs.x, hs.y);
// Gone well before the piece is culled: a small mark by 45 m, a crack of a few metres by some 250 m, a cliff's gully by 700 m.
float fadeEnd = clamp(big * 90.0, 45.0, 700.0) * 100.0;
float fade = 1.0 - smoothstep(0.55 * fadeEnd, fadeEnd, Depth);
if (fade <= 0.0) return float3(0.0, 0.0, 0.0);

struct FBR
{
	float H(float2 p) { p = frac(p * float2(0.1031, 0.1030)); p += dot(p, p.yx + 33.33); return frac((p.x + p.y) * p.x); }
	float N(float2 p)
	{
		float2 i = floor(p), f = frac(p);
		float2 u = f * f * (3.0 - 2.0 * f);
		return lerp(lerp(H(i), H(i + float2(1.0, 0.0)), u.x), lerp(H(i + float2(0.0, 1.0)), H(i + float2(1.0, 1.0)), u.x), u.y);
	}
	float F(float2 p) { return 0.55 * N(p) + 0.3 * N(p * 2.13 + 7.1) + 0.15 * N(p * 4.37 + 3.7); }
	// How much of a pixel px wide a line w wide covers, d from its middle: its share of the pixel once it is thinner.
	float Line(float d, float w, float px) { return saturate((0.5 * w - abs(d)) / px + 0.5) * saturate(w / px); }
	// Half the gap between the nearest two cell centres: 0 on a border between cells.
	float Edge(float2 p)
	{
		float2 i = floor(p), f = frac(p);
		float d1 = 8.0, d2 = 8.0;
		[unroll] for (int y = -1; y <= 1; y++)
		[unroll] for (int x = -1; x <= 1; x++)
		{
			float2 g = float2(x, y);
			float2 o = float2(H(i + g), H(i + g + 17.3));
			float d = length(g + o - f);
			if (d < d1) { d2 = d1; d1 = d; } else if (d < d2) { d2 = d; }
		}
		return 0.5 * (d2 - d1);
	}
	// A blob: 1 inside an irregular outline that reaches the quad's edge nowhere.
	float Blob(float2 n, float seed, float soft, float ragged)
	{
		float r = length(n) + (F(n * 1.7 + seed) - 0.5) * ragged;
		return 1.0 - smoothstep(1.0 - soft - 0.18, 0.82, r);
	}
};
FBR br;

float k = 0.0;              // coverage
float3 c = VC;              // colour
float r = 0.8;              // roughness
float2 tilt = float2(0.0, 0.0); // the surface's slope in the mark's u and v (height per metre)
bool holds = false;         // holds rain: cracks, holes
bool washes = false;        // rain washes it off: dust, leaves, splash
bool film = false;          // under the water film: stains, skids, patches
float pxv = max(fwidth(q.y), 1e-5);
float pxu = max(fwidth(q.x), 1e-5);
float pxq = max(length(fwidth(q)), 1e-5);
float wobble = (br.F(float2(q.x / 0.9, seed)) - 0.5) * 2.0 * hs.y * 0.55 + (br.N(float2(q.x / 0.17, seed + 3.0)) - 0.5) * 2.0 * hs.y * 0.12;
float tipU = 1.0 - smoothstep(0.7, 1.0, abs(n.x));

)HLSL") TEXT(R"HLSL([branch] switch ((int)shape)
{
case 0:
{
	// A crack: 3-19 mm wide (FHWA DIM: low severity up to 6 mm, moderate 6-19 mm), a wandering line with a branch,
	// and its raveled lips a little darker; a little darker than the mat, not black.
	float w = lerp(0.003, 0.019, frac(seed * 0.618));
	float wt = w * lerp(0.35, 1.0, tipU);
	k = max(br.Line(q.y - wobble, wt, pxv), 0.3 * br.Line(q.y - wobble, 4.0 * wt, pxv)) * tipU;
	float bu = (frac(seed * 3.7) - 0.5) * hs.x;
	float bslope = frac(seed * 5.1) > 0.5 ? 0.55 : -0.55;
	float along = q.x - bu;
	float bpath = wobble + along * bslope + (br.N(float2(q.x / 0.13, seed + 9.0)) - 0.5) * 0.06;
	float bwin = step(0.0, along) * (1.0 - smoothstep(0.15 * hs.x, 0.45 * hs.x, along));
	k = max(k, br.Line(q.y - bpath, 0.7 * wt, pxv) * bwin * step(abs(bpath), hs.y));
	r = 0.9; holds = true;
} break;
case 1:
{
	// Alligator cracking: cells under 0.3 m on a side (FHWA DIM), cracks some 6-12 mm, in a patch along the wheel path.
	float cell = 0.2;
	float e = br.Edge(q / cell + seed * 13.0);
	float pxc = max(length(fwidth(q / cell)), 1e-4);
	float area = br.Blob(n, seed, 0.25, 0.5);
	k = br.Line(e, 0.01 / cell, pxc) * area;
	k = max(k, 0.12 * area);
	r = 0.9; holds = true;
} break;
case 2:
{
	// A sealed crack ("tar snake"): a dull band of sealant 5-10 cm wide (estimate) over a crack, smooth bitumen.
	float w = lerp(0.05, 0.1, frac(seed * 0.618)) * lerp(0.5, 1.0, tipU);
	k = br.Line(q.y - wobble, w, pxv) * tipU;
	r = 0.5; film = true;
} break;
case 3:
{
	// A patch: a rectangle of newer surface with ragged edges and a sealed seam round it on a road.
	float2 rag = (float2(br.N(q * 3.0 + seed), br.N(q * 3.0 + seed + 5.0)) - 0.5) * 0.08 / hs;
	float inside = 1.0 - max(abs(n.x) + rag.x, abs(n.y) + rag.y);
	float pxn = max(length(fwidth(n)), 1e-4);
	k = saturate(inside / max(pxn, 0.03 / big) + 0.5) * step(-0.2, inside);
	c = VC * lerp(0.9, 1.1, br.N(q * 2.0 + seed));
	float seam = br.Line(inside * big, 0.012, pxq) * (fam < 0.5 ? 1.0 : 0.0);
	c = lerp(c, VC * 0.55, seam);
	k = max(k, seam);
	r = 0.75; film = true;
} break;
case 4:
{
	// A pothole: a bowl with a broken rim and the aggregate showing (the tyres feel it, OsdsBrush::DipM).
	float rr = length(n) + (br.F(n * 2.2 + seed) - 0.5) * 0.35;
	float pxn = max(length(fwidth(n)), 1e-4);
	float hole = saturate((0.86 - rr) / max(pxn, 0.06) + 0.5);
	float wall = smoothstep(0.55, 0.86, rr) * hole;
	c = VC * lerp(0.75, 1.2, br.N(q / 0.025 + seed)) * lerp(1.0, 0.6, wall);
	float grit = (1.0 - smoothstep(0.86, 1.0, rr)) * (1.0 - hole) * step(br.H(floor(q / 0.03) + seed), 0.3);
	k = max(hole, 0.6 * grit);
	tilt = n / hs * 0.08 * hole;
	r = 0.85; holds = true;
} break;
case 5:
{
	// A stain: oil or rust soaked in, darkest in the middle.
	k = br.Blob(n, seed, 0.6, 0.6) * lerp(0.6, 1.0, br.F(q * 4.0 + seed));
	r = 0.5; film = true;
} break;
case 6:
{
	// Drips or gum: small round spots, one or none in every 11 cm along the mark.
	float cs = 0.11;
	float cu = floor(q.x / cs);
	float hj = br.H(float2(cu, seed));
	float2 cc = float2((cu + 0.5) * cs, (hj - 0.5) * hs.y * 1.4);
	float rad = lerp(0.012, 0.04, br.H(float2(cu, seed + 9.0)));
	float d = length(q - cc);
	k = saturate((rad - d) / pxq + 0.5) * saturate(2.0 * rad / pxq) * step(br.H(float2(cu, seed + 4.0)), 0.7) * tipU;
	r = 0.55; film = true;
} break;
case 7:
{
	// Dust, grit or dry soil: soft and broken; on a road it gathers toward the edge or kerb (+v).
	k = br.Blob(n, seed, 0.7, 0.7) * lerp(0.4, 1.0, br.F(q / 0.35 + seed));
	if (fam < 0.5) k *= lerp(0.35, 1.0, saturate(n.y * 0.5 + 0.5));
	r = 0.95; washes = true;
} break;
case 8:
{
	// A run down a face (u runs down): narrow where it starts, wider and fainter below.
	float t = saturate(n.x * 0.5 + 0.5);
	float cols = br.F(float2(q.y / max(hs.y * 0.35, 0.02), seed));
	float fan = 1.0 - smoothstep(0.3, 1.0, abs(n.y) / lerp(0.45, 1.0, t));
	k = fan * smoothstep(0.0, 0.08, t) * pow(1.0 - t, 0.7) * lerp(0.35, 1.0, cols);
	r = 0.85;
} break;
case 9:
{
	// A spall or chip: a broken hollow with a hard edge, the fresh inside a little lighter.
	float rr = length(n) + (br.F(n * 2.5 + seed) - 0.5) * 0.55;
	float pxn = max(length(fwidth(n)), 1e-4);
	k = saturate((0.8 - rr) / pxn + 0.5);
	c = VC * lerp(0.85, 1.15, br.N(q / 0.02 + seed));
	float lip = br.Line(rr - 0.8, 0.08, pxn);
	c = lerp(c, VC * 0.5, lip);
	k = max(k, lip);
	tilt = n / hs * 0.05 * k;
	r = 0.9;
} break;
case 10:
{
	// Lichen: crusts in spots and rosettes.
	float sp = br.F(q / 0.18 + seed);
	k = smoothstep(0.52, 0.66, sp) * br.Blob(n, seed, 0.5, 0.5);
	c = VC * lerp(0.8, 1.2, br.N(q / 0.05 + seed));
	r = 0.9;
} break;
case 11:
{
	// Skid marks: a pair of rubber tracks 0.2 m wide (estimate), darker the way the car went (+u).
	float t = saturate(n.x * 0.5 + 0.5);
	float d = abs(abs(q.y) - (hs.y - 0.12));
	float tr = saturate((0.1 - d) / pxv + 0.5);
	float tread = lerp(0.55, 1.0, br.N(float2(q.x / 0.05, q.y / 0.03) + seed));
	k = tr * tread * smoothstep(0.0, 0.35, t) * (1.0 - smoothstep(0.85, 1.0, t));
	r = 0.6; film = true;
} break;
)HLSL") TEXT(R"HLSL(case 12:
{
	// Scrapes along a barrier: fine scratches along u.
	float lines = br.N(float2(q.x / 3.0, q.y / 0.006 + seed));
	k = smoothstep(0.62, 0.8, lines) * tipU * (1.0 - smoothstep(0.6, 1.0, abs(n.y)));
	r = 0.7;
} break;
case 13:
{
	// A gully or rill down a slope (u runs down): a wandering channel, darker and damper in its bed.
	float wander = (br.F(float2(q.x / max(hs.x * 0.5, 0.1), seed)) - 0.5) * hs.y * 0.6;
	float d = abs(q.y - wander) / hs.y;
	float ch = 1.0 - smoothstep(0.15, 0.85, d + (br.N(q / 0.4 + seed) - 0.5) * 0.3);
	k = ch * tipU;
	c = VC * lerp(0.7, 1.1, br.N(q / 0.15 + seed));
	tilt.y = sign(q.y - wander) * 0.5 * ch;
	r = 0.9;
} break;
case 14:
{
	// Ledges: the beds of the rock (u runs down the face), a lit top edge and a shadow under each.
	float b = q.x / 0.38 + (br.F(float2(q.y / 2.0, seed)) - 0.5) * 2.0;
	float s = frac(b);
	float top = 1.0 - smoothstep(0.0, 0.12, s);
	float under = smoothstep(0.72, 1.0, s);
	float area = br.Blob(n, seed, 0.4, 0.6);
	k = area * max(top, under);
	c = lerp(VC * 0.4, VC * 1.15, top / max(top + under, 1e-3));
	tilt.x = (0.8 * under - 0.6 * top) * area;
	r = 0.9;
} break;
case 15:
{
	// Fallen leaves: one in some 7 cm cells, more toward the kerb (+v).
	float2 g = q / 0.07;
	float2 gi = floor(g);
	float2 o = float2(br.H(gi + seed + 1.3), br.H(gi + seed + 2.7));
	float d = length(frac(g) - 0.2 - 0.6 * o);
	float dens = br.Blob(n, seed, 0.6, 0.6) * smoothstep(-0.6, 1.0, n.y);
	float pxg = max(length(fwidth(g)), 1e-3);
	k = step(br.H(gi + seed), 0.9 * dens) * saturate((0.28 - d) / pxg + 0.5);
	k = lerp(k, 0.35 * dens, saturate(pxg * 2.0 - 0.5)); // their mean once a leaf is under a pixel
	c = VC * lerp(0.6, 1.5, br.H(gi + seed + 5.0)) * float3(1.0, lerp(0.8, 1.25, br.H(gi + seed + 6.0)), 1.0);
	r = 0.8; washes = true;
} break;
case 16:
{
	// A broken edge: the paved edge (+v) gone ragged to soil and gravel.
	float jag = (br.F(float2(q.x / 0.35, seed)) - 0.5) * 2.0 * hs.y * 0.6;
	float d = q.y - (hs.y * 0.1 + jag);
	k = saturate(d / pxv + 0.5) * tipU;
	c = VC * lerp(0.8, 1.2, br.N(q / 0.04 + seed));
	c = lerp(c, VC * 0.45, br.Line(d, 0.02, pxv));
	tilt.y = 0.3 * k;
	r = 0.95;
} break;
case 17:
{
	// A bridge deck joint across the road: a steel strip with the gap in it.
	float band = saturate((hs.y - abs(q.y)) / pxv + 0.5);
	float gap = br.Line(q.y, 0.015, pxv);
	c = lerp(float3(0.16, 0.16, 0.17), VC, gap); // weathered steel about 0.16 (estimate)
	k = band * (1.0 - smoothstep(0.97, 1.0, abs(n.x)));
	r = lerp(0.45, 0.9, gap);
} break;
case 18:
{
	// A lifted slab: a lit lip along the joint and its shadow on the low side.
	float sh = saturate(-q.y / pxv + 0.5) * (1.0 - smoothstep(0.0, hs.y, -q.y));
	float lip = br.Line(q.y - 0.004, 0.008, pxv);
	k = max(0.8 * sh, lip) * tipU;
	c = lerp(VC, float3(0.32, 0.31, 0.29), lip / max(k, 1e-3));
	r = 0.85;
} break;
case 19:
{
	// Peeling paint: the wood or the coat under it in flakes, a dark edge round each.
	float p = br.F(q / 0.25 + seed) + (1.0 - length(n)) * 0.4;
	float pxp = max(fwidth(p), 1e-4);
	float hole = saturate((p - 0.62) / pxp + 0.5) * (1.0 - smoothstep(0.7, 1.0, length(n)));
	float edge = br.Line(p - 0.62, 0.03, pxp) * (1.0 - smoothstep(0.7, 1.0, length(n)));
	c = lerp(VC, VC * 0.4, edge / max(max(hole, edge), 1e-3));
	k = max(hole, edge);
	r = 0.85;
} break;
case 20:
{
	// Rain splash at the foot of a wall (v runs up): strongest at the ground, specks above.
	float t = saturate(n.y * 0.5 + 0.5);
	float spl = pow(1.0 - t, 1.6) * lerp(0.5, 1.0, br.F(float2(q.x / 0.12, q.y / 0.05) + seed));
	float specks = step(br.H(floor(q / 0.015) + seed), 0.12 * (1.0 - t));
	k = max(spl, specks * saturate(0.015 / pxq)) * (1.0 - smoothstep(0.8, 1.0, abs(n.x)));
	r = 0.9; washes = true;
} break;
case 21:
{
	// Tyre tracks across a verge: two worn ruts along u.
	float d = abs(abs(q.y) - hs.y * 0.7);
	k = (1.0 - smoothstep(0.06, 0.16, d)) * lerp(0.5, 1.0, br.F(q / 0.3 + seed)) * tipU;
	r = 0.95;
} break;
case 22:
{
	// Weeds in a crack at the walk's edge: small tufts along u.
	float2 g = float2(q.x / 0.06, q.y / 0.03);
	float2 gi = floor(g);
	float d = length(frac(g) - 0.5);
	float pxg = max(length(fwidth(g)), 1e-3);
	k = step(br.H(gi + seed), 0.55) * saturate((0.45 - d) / pxg + 0.5) * tipU * (1.0 - smoothstep(0.5, 1.0, abs(n.y)));
	k = lerp(k, 0.3 * tipU, saturate(pxg * 2.0 - 0.5));
	c = VC * lerp(0.7, 1.4, br.H(gi + seed + 2.0));
	r = 0.85;
} break;
default:
{
	// Shingles gone (u runs down the roof): tabs 0.337 m wide in courses 0.143 m deep (13-1/4 in by 5-5/8 in, the usual
	// laminated shingle; ARMA), the felt dark where a few are missing, a shadow under the course above.
	float row = floor(q.x / 0.143);
	float off = frac(row * 0.5) * 0.337;
	float col = floor((q.y + off) / 0.337);
	float gone = step(br.H(float2(row, col) + seed), 0.7) * br.Blob(n, seed, 0.3, 0.4);
	float shadow = br.Line(frac(q.x / 0.143) * 0.143, 0.02, pxu) * gone;
	k = max(gone, shadow);
	c = lerp(VC, VC * 0.5, shadow);
	r = 0.9;
} break;
}

)HLSL") TEXT(R"HLSL(
if (Debug > 0.5)
{
	float h = frac(rule * 0.618 + fam * 0.13);
	c = saturate(abs(frac(h + float3(0.0, 0.667, 0.333)) * 6.0 - 3.0) - 1.0) * 0.6 + 0.05;
	k = k > 0.02 ? 0.9 : 0.0;
}

// The rain (Wet, the road water as the asphalt reads it): damp darkens and smooths what it touches; standing water
// fills holes and cracks, dark and mirror smooth and flat, as the puddles round them (AsphaltCode); dust, leaves and
// splash wash off, and the film over the road takes the edge off stains and skids. A wall gets no puddle.
float damp = saturate(Wet * 2.0);
float puddle = saturate((Wet - 0.4) * 2.5) * saturate((VN.z - 0.9) * 10.0);
if (washes) k *= 1.0 - 0.85 * damp;
if (film) k *= 1.0 - 0.6 * puddle;
if (holds)
{
	c = lerp(c, c * 0.45, damp);
	r = lerp(r, 0.055, max(0.6 * damp, puddle));
	tilt *= 1.0 - damp;
}
else
{
	c *= lerp(1.0, 0.68, damp);
	r = lerp(lerp(r, max(0.14, r * 0.45), damp), 0.055, puddle);
}

// The mark's u and v in the world, from the screen derivatives of its metres and of the world position.
float3 mx = ddx(WP), my = ddy(WP);
float2 qx = ddx(q), qy = ddy(q);
float det = qx.x * qy.y - qx.y * qy.x;
float3 tu = abs(det) > 1e-12 ? (mx * qy.y - my * qx.y) / det : float3(0.0, 0.0, 0.0);
float3 tv = abs(det) > 1e-12 ? (my * qx.x - mx * qy.x) / det : float3(0.0, 0.0, 0.0);
tu = length(tu) > 1e-6 ? normalize(tu) : float3(0.0, 0.0, 0.0);
tv = length(tv) > 1e-6 ? normalize(tv) : float3(0.0, 0.0, 0.0);
Nrm = normalize(VN - tilt.x * tu - tilt.y * tv);
Rough = r;
float border = saturate((1.0 - max(abs(n.x), abs(n.y))) * 12.0);
Opa = saturate(k * VA * fade * border);
return c;
)HLSL");

	/** A thing: the instance's colour on the mesh's own light and dark, broken up a little. */
	const TCHAR* ThingCode = TEXT(R"HLSL(
float2 p = LP.xy / 9.0 + LP.z / 13.0;
float2 i = floor(p), f = frac(p);
float2 u = f * f * (3.0 - 2.0 * f);
float4 h = frac(sin(float4(dot(i, float2(127.1, 311.7)), dot(i + float2(1.0, 0.0), float2(127.1, 311.7)), dot(i + float2(0.0, 1.0), float2(127.1, 311.7)), dot(i + float2(1.0, 1.0), float2(127.1, 311.7)))) * 43758.5453);
float v = lerp(lerp(h.x, h.y, u.x), lerp(h.z, h.w, u.x), u.y);
Rough = lerp(0.78, 0.92, v);
return IC * VC * lerp(0.85, 1.12, v);
)HLSL");

	UMaterial* BuildMark(UObject* Outer, FName Name, EObjectFlags Flags)
	{
		UMaterial* Material = NewObject<UMaterial>(Outer, Name, Flags);
		Material->MaterialDomain = MD_DeferredDecal;
		Material->BlendMode = BLEND_Translucent;
		Material->bTangentSpaceNormal = false;
		UMaterialExpressionCustom* Custom = AddExpression<UMaterialExpressionCustom>(Material);
		Custom->Description = TEXT("OSDS Brush marks");
		Custom->OutputType = CMOT_Float3;
		Custom->Inputs.Reset();
		Custom->Code = MarkCode;
		Custom->AdditionalOutputs.Add({ FName(TEXT("Opa")), CMOT_Float1 });
		Custom->AdditionalOutputs.Add({ FName(TEXT("Rough")), CMOT_Float1 });
		Custom->AdditionalOutputs.Add({ FName(TEXT("Nrm")), CMOT_Float3 });
		AddInput(Custom, TEXT("UV0"), TexCoord(Material, 0));
		AddInput(Custom, TEXT("UV1"), TexCoord(Material, 1));
		AddInput(Custom, TEXT("UV2"), TexCoord(Material, 2));
		UMaterialExpressionVertexColor* Colour = AddExpression<UMaterialExpressionVertexColor>(Material);
		AddInput(Custom, TEXT("VC"), Colour);
		AddInput(Custom, TEXT("VA"), Colour, 4);
		AddInput(Custom, TEXT("VN"), AddExpression<UMaterialExpressionVertexNormalWS>(Material));
		AddInput(Custom, TEXT("WP"), AddExpression<UMaterialExpressionWorldPosition>(Material));
		AddInput(Custom, TEXT("Depth"), AddExpression<UMaterialExpressionPixelDepth>(Material));
		AddInput(Custom, TEXT("Wet"), Scalar(Material, TEXT("Wet"), 0.f));
		AddInput(Custom, TEXT("FamilyMask"), Scalar(Material, TEXT("FamilyMask"), 63.f));
		AddInput(Custom, TEXT("Debug"), Scalar(Material, TEXT("Debug"), 0.f));
		Custom->RebuildOutputs();
		UMaterialEditorOnlyData* Data = Material->GetEditorOnlyData();
		Data->BaseColor.Connect(0, Custom);
		Data->Opacity.Connect(1, Custom);
		Data->Roughness.Connect(2, Custom);
		Data->Normal.Connect(3, Custom);
		Material->PostEditChange();
		return Material;
	}

	UMaterial* BuildThingMaterial(UObject* Outer, FName Name, EObjectFlags Flags)
	{
		UMaterial* Material = NewObject<UMaterial>(Outer, Name, Flags);
		Material->SetUsageByFlag(MATUSAGE_InstancedStaticMeshes, true);
		UMaterialExpressionCustom* Custom = AddExpression<UMaterialExpressionCustom>(Material);
		Custom->Description = TEXT("OSDS Brush things");
		Custom->OutputType = CMOT_Float3;
		Custom->Inputs.Reset();
		Custom->Code = ThingCode;
		Custom->AdditionalOutputs.Add({ FName(TEXT("Rough")), CMOT_Float1 });
		UMaterialExpression* Instance = nullptr;
		if (UClass* Class = FindObject<UClass>(nullptr, TEXT("/Script/Engine.MaterialExpressionPerInstanceCustomData3Vector")))
		{
			Instance = NewObject<UMaterialExpression>(Material, Class);
			Material->GetExpressionCollection().AddExpression(Instance);
			if (FStructProperty* P = FindFProperty<FStructProperty>(Class, TEXT("ConstDefaultValue"))) *P->ContainerPtrToValuePtr<FLinearColor>(Instance) = FLinearColor(0.2f, 0.19f, 0.17f);
			if (FUInt32Property* I = FindFProperty<FUInt32Property>(Class, TEXT("DataIndex"))) I->SetPropertyValue_InContainer(Instance, 0u);
		}
		else
		{
			UMaterialExpressionConstant3Vector* C = AddExpression<UMaterialExpressionConstant3Vector>(Material);
			C->Constant = FLinearColor(0.2f, 0.19f, 0.17f);
			Instance = C;
		}
		AddInput(Custom, TEXT("IC"), Instance);
		AddInput(Custom, TEXT("VC"), AddExpression<UMaterialExpressionVertexColor>(Material));
		AddInput(Custom, TEXT("LP"), AddExpression<UMaterialExpressionLocalPosition>(Material));
		Custom->RebuildOutputs();
		UMaterialEditorOnlyData* Data = Material->GetEditorOnlyData();
		Data->BaseColor.Connect(0, Custom);
		Data->Roughness.Connect(1, Custom);
		Material->PostEditChange();
		return Material;
	}
#endif

	UMaterialInterface* Master(bool bMark)
	{
		static TStrongObjectPtr<UMaterialInterface> Cached[2];
		TStrongObjectPtr<UMaterialInterface>& Slot = Cached[bMark ? 0 : 1];
		if (!Slot.IsValid())
		{
#if WITH_EDITOR
			Slot.Reset(bMark ? BuildMark(GetTransientPackage(), TEXT("M_OsdsBrushMarkBuild"), RF_Transient) : BuildThingMaterial(GetTransientPackage(), TEXT("M_OsdsBrushThingBuild"), RF_Transient));
#else
			Slot.Reset(LoadObject<UMaterialInterface>(nullptr, bMark ? *OsdsBrush::MarkMaterialPath() : *OsdsBrush::ThingMaterialPath()));
#endif
		}
		return Slot.Get();
	}

	// --- the things' shapes, 1 m across (cm) ---

	void Facet(FOsdsMeshData& Out, const FVector& A, const FVector& B, const FVector& C, float LightA, float LightB, float LightC)
	{
		const FVector N = FVector::CrossProduct(B - A, C - A).GetSafeNormal();
		const int32 Ia = Out.Add(A, N, FLinearColor(LightA, LightA, LightA));
		const int32 Ib = Out.Add(B, N, FLinearColor(LightB, LightB, LightB));
		const int32 Ic = Out.Add(C, N, FLinearColor(LightC, LightC, LightC));
		Out.Tri(Ia, Ib, Ic, N);
	}

	/** A broken stone or a block of bedded rock: an icosphere cut by planes, flat faced; darker toward its foot. */
	void Rock(FOsdsMeshData& Out, int32 Lod, uint32 Seed, bool bBedded)
	{
		static const double T = (1.0 + FMath::Sqrt(5.0)) / 2.0;
		TArray<FVector> V = { {-1, T, 0}, {1, T, 0}, {-1, -T, 0}, {1, -T, 0}, {0, -1, T}, {0, 1, T}, {0, -1, -T}, {0, 1, -T}, {T, 0, -1}, {T, 0, 1}, {-T, 0, -1}, {-T, 0, 1} };
		TArray<FIntVector> F = { {0, 11, 5}, {0, 5, 1}, {0, 1, 7}, {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4}, {11, 10, 2}, {10, 7, 6}, {7, 1, 8},
			{3, 9, 4}, {3, 4, 2}, {3, 2, 6}, {3, 6, 8}, {3, 8, 9}, {4, 9, 5}, {2, 4, 11}, {6, 2, 10}, {8, 6, 7}, {9, 8, 1} };
		for (FVector& P : V) P.Normalize();
		for (int32 s = 0; s < (Lod == 0 ? 1 : 0); ++s)
		{
			TArray<FIntVector> Next;
			TMap<uint64, int32> Mid;
			auto Middle = [&](int32 A, int32 B)
			{
				const uint64 Key = A < B ? (uint64(A) << 32) | uint32(B) : (uint64(B) << 32) | uint32(A);
				if (const int32* Found = Mid.Find(Key)) return *Found;
				return Mid.Add(Key, V.Add(((V[A] + V[B]) * 0.5).GetSafeNormal()));
			};
			for (const FIntVector& Tri : F)
			{
				const int32 Ab = Middle(Tri.X, Tri.Y), Bc = Middle(Tri.Y, Tri.Z), Ca = Middle(Tri.Z, Tri.X);
				Next.Add({ Tri.X, Ab, Ca }); Next.Add({ Tri.Y, Bc, Ab }); Next.Add({ Tri.Z, Ca, Bc }); Next.Add({ Ab, Bc, Ca });
			}
			F = MoveTemp(Next);
		}
		// The cutting planes, the same for every LOD of one seed.
		FRandomStream Rng(static_cast<int32>(Seed));
		TArray<FVector4> Planes;
		for (int32 p = 0; p < 14; ++p) Planes.Add(FVector4(Rng.GetUnitVector(), Rng.FRandRange(0.72, 0.95)));
		if (bBedded)
		{
			// Beds: a flat top and a step or two on the face (estimate of a weathered outcrop).
			Planes.Add(FVector4(FVector(0, 0, 1), 0.55));
			Planes.Add(FVector4(FVector(0.6, 0.1, 0.79).GetSafeNormal(), 0.62));
			Planes.Add(FVector4(FVector(-0.3, 0.7, 0.65).GetSafeNormal(), 0.66));
		}
		for (FVector& P : V)
		{
			double Reach = 1.0;
			for (const FVector4& Pl : Planes)
			{
				const double D = FVector::DotProduct(P, FVector(Pl));
				if (D > 1e-3) Reach = FMath::Min(Reach, Pl.W / D);
			}
			P *= Reach;
		}
		// 1 m across; a stone stands 0.3 below its origin to 0.7 above it in height units, an outcrop 0.7 below to 0.45 above,
		// so both sink into a slope; the scale's z is its height.
		const double Z0 = bBedded ? -0.7 : -0.3, Z1 = bBedded ? 0.45 : 0.7;
		for (FVector& P : V) P = FVector(P.X * 50.0, P.Y * 50.0, FMath::GetMappedRangeValueUnclamped(FVector2d(-1.0, 1.0), FVector2d(Z0, Z1), P.Z) * 100.0);
		auto Light = [&](const FVector& P) { return static_cast<float>(FMath::GetMappedRangeValueClamped(FVector2d(Z0 * 100.0, Z1 * 100.0), FVector2d(0.55, 1.0), P.Z)); };
		for (const FIntVector& Tri : F) Facet(Out, V[Tri.X], V[Tri.Y], V[Tri.Z], Light(V[Tri.X]), Light(V[Tri.Y]), Light(V[Tri.Z]));
	}

	/** A strip of tread thrown from a lorry's tyre: 1 m along an arc, 0.2 m wide, 12 mm thick, lying on its back (estimate). */
	void Scrap(FOsdsMeshData& Out)
	{
		constexpr int32 Steps = 8;
		for (int32 s = 0; s < Steps; ++s)
		{
			for (int32 Side = 0; Side < 2; ++Side)
			{
				auto At = [&](int32 k, double Y, double Lift)
				{
					const double A = (k / double(Steps) - 0.5) * 1.6;
					return FVector(FMath::Sin(A) * 62.0, Y + FMath::Sin(k * 1.7) * 1.5, (1.0 - FMath::Cos(A)) * 18.0 + Lift);
				};
				const double L = Side ? 1.2 : 0.0;
				const FVector A = At(s, -10.0, L), B = At(s + 1, -10.0, L), C = At(s + 1, 10.0, L), D = At(s, 10.0, L);
				if (Side) { Facet(Out, A, C, B, 1.f, 1.f, 1.f); Facet(Out, A, D, C, 1.f, 1.f, 1.f); }
				else { Facet(Out, A, B, C, 0.6f, 0.6f, 0.6f); Facet(Out, A, C, D, 0.6f, 0.6f, 0.6f); }
			}
		}
	}

	/** A twig: 1 m, 12 mm thick, bent, with a side shoot; six sided. */
	void Twig(FOsdsMeshData& Out)
	{
		auto Stick = [&](const FVector& From, const FVector& To, double R0, double R1, double Bend)
		{
			constexpr int32 Sides = 6, Segs = 4;
			const FVector Dir = (To - From).GetSafeNormal();
			const FVector Side = FVector::CrossProduct(Dir, FVector::UpVector).GetSafeNormal();
			const FVector Up = FVector::CrossProduct(Side, Dir);
			auto Ring = [&](int32 s, int32 a)
			{
				const double t = s / double(Segs), Ang = a * UE_DOUBLE_TWO_PI / Sides;
				const FVector C = FMath::Lerp(From, To, t) + Side * (FMath::Sin(t * UE_DOUBLE_PI) * Bend);
				return C + (Side * FMath::Cos(Ang) + Up * FMath::Sin(Ang)) * FMath::Lerp(R0, R1, t);
			};
			for (int32 s = 0; s < Segs; ++s)
			for (int32 a = 0; a < Sides; ++a)
			{
				const FVector A = Ring(s, a), B = Ring(s + 1, a), C = Ring(s + 1, a + 1), D = Ring(s, a + 1);
				Facet(Out, A, B, C, 0.9f, 0.9f, 0.9f);
				Facet(Out, A, C, D, 0.9f, 0.9f, 0.9f);
			}
		};
		Stick(FVector(-50, 0, 0.8), FVector(50, 0, 0.6), 0.6, 0.3, 4.0);
		Stick(FVector(5, 2, 0.7), FVector(30, 18, 0.5), 0.35, 0.15, -2.0);
	}
}

namespace OsdsBrush
{
	FString MarkMaterialPath() { return TEXT("/Game/World/Materials/M_OsdsBrushMark.M_OsdsBrushMark"); }
	FString ThingMaterialPath() { return TEXT("/Game/World/Materials/M_OsdsBrushThing.M_OsdsBrushThing"); }
	UMaterialInterface* MarkMaster() { return Master(true); }
	UMaterialInterface* ThingMaster() { return Master(false); }

	UMaterialInstanceDynamic* MarkMaterial()
	{
		static TStrongObjectPtr<UMaterialInstanceDynamic> Shared;
		if (!Shared.IsValid())
		{
			UMaterialInterface* Parent = MarkMaster();
			if (!Parent) return nullptr;
			Shared.Reset(UMaterialInstanceDynamic::Create(Parent, GetTransientPackage(), TEXT("MID_OsdsBrushMarks")));
			Shared->SetScalarParameterValue(TEXT("FamilyMask"), static_cast<float>(Families()));
			Shared->SetScalarParameterValue(TEXT("Debug"), CVarDebug.GetValueOnGameThread() != 0 ? 1.f : 0.f);
			Shared->SetScalarParameterValue(TEXT("Wet"), WetNow);
		}
		return Shared.Get();
	}

	void BuildThing(EThing Kind, int32 Lod, FOsdsMeshData& Out)
	{
		switch (Kind)
		{
		case EThing::StoneA: Rock(Out, Lod, 11u, false); break;
		case EThing::StoneB: Rock(Out, Lod, 23u, false); break;
		case EThing::OutcropA: Rock(Out, Lod, 37u, true); break;
		case EThing::OutcropB: Rock(Out, Lod, 41u, true); break;
		case EThing::TyreScrap: Scrap(Out); break;
		case EThing::Twig: Twig(Out); break;
		default: break;
		}
	}

	UStaticMesh* ThingMesh(EThing Kind)
	{
		static TStrongObjectPtr<UStaticMesh> Meshes[static_cast<int32>(EThing::Count)];
		const int32 K = static_cast<int32>(Kind);
		if (K < 0 || K >= static_cast<int32>(EThing::Count)) return nullptr;
		if (!Meshes[K].IsValid())
		{
			const bool bRock = Kind == EThing::StoneA || Kind == EThing::StoneB || Kind == EThing::OutcropA || Kind == EThing::OutcropB;
			TArray<FOsdsMeshData> Lods;
			Lods.SetNum(bRock ? 2 : 1);
			for (int32 L = 0; L < Lods.Num(); ++L) BuildThing(Kind, L, Lods[L]);
			UStaticMesh* Mesh = OsdsWorldMaterials::BuildRuntimeLods(*FString::Printf(TEXT("SM_OsdsBrushThing%d"), K), Lods);
			if (!Mesh) return nullptr;
			TArray<FStaticMaterial>& Slots = Mesh->GetStaticMaterials();
			if (Slots.Num() < 1) Slots.SetNum(1);
			Slots[0].MaterialInterface = ThingMaster();
			if (FStaticMeshRenderData* Data = Mesh->GetRenderData())
			{
				// The coarse rock from about 30 m for a 1 m stone (1.78 r / d at 90 degrees across).
				Data->ScreenSize[0].Default = 4.f;
				if (Lods.Num() > 1) Data->ScreenSize[1].Default = static_cast<float>(1.78 * (Mesh->GetBounds().SphereRadius / 100.0) / 30.0);
			}
			Meshes[K].Reset(Mesh);
		}
		return Meshes[K].Get();
	}

	void Warm()
	{
		check(IsInGameThread());
		MarkMaterial();
		for (int32 K = 0; K < static_cast<int32>(EThing::Count); ++K) ThingMesh(static_cast<EThing>(K));
	}

	void SetWet(float Wet)
	{
		WetNow = FMath::Clamp(Wet, 0.f, 1.f);
		if (UMaterialInstanceDynamic* M = FApp::CanEverRender() ? MarkMaterial() : nullptr) M->SetScalarParameterValue(TEXT("Wet"), WetNow);
	}

	void ApplySwitches()
	{
		if (!IsInGameThread()) return;
		if (FApp::CanEverRender())
		{
			if (UMaterialInstanceDynamic* M = MarkMaterial())
			{
				M->SetScalarParameterValue(TEXT("FamilyMask"), static_cast<float>(Families()));
				M->SetScalarParameterValue(TEXT("Debug"), CVarDebug.GetValueOnGameThread() != 0 ? 1.f : 0.f);
			}
		}
		for (TObjectIterator<AOsdsWorldTile> It; It; ++It)
		{
			if (!It->IsTemplate()) It->ApplyBrushSwitches();
		}
	}
}
