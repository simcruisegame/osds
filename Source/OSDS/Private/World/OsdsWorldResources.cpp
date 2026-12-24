// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsWorldResources.h"
#include "World/OsdsWind.h"
#include "Environment/OsdsHaze.h"
#include "Environment/OsdsRain.h"
#include "Gameplay/OsdsDriveHud.h"
#include "Gameplay/OsdsDunk.h"
#include "Gameplay/OsdsTyreEffects.h"
#include "Gameplay/OsdsTyreMarks.h"
#include "World/OsdsBrush.h"
#include "World/OsdsGroundSkin.h"
#include "World/OsdsTileBuilder.h"
#include "Rendering/OsdsShaderSafety.h"
#include "Environment/OsdsIdView.h"

#include "Async/ParallelFor.h"
#include <atomic>
#include "Engine/Texture2D.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/FileHelper.h"
#include "Modules/ModuleManager.h"
#include "TextureResource.h"
#include "UObject/Package.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTileDetail.h"
#include "OsdsSkidMark.h"
#include "OsdsThin.h"
#include "World/OsdsRealWater.h"
#include "OsdsVenueMeshes.h"
#include "World/OsdsMaterialLayer.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "MeshDescription.h"
#include "PhysicsEngine/BodySetup.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshOperations.h"
#if WITH_EDITOR
#include "StaticMeshCompiler.h"
#endif

#if WITH_EDITOR
#include "Materials/MaterialExpressionCameraVectorWS.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionFontSampleParameter.h"
#include "Engine/Font.h"
#include "Materials/MaterialExpressionLocalPosition.h"
#include "Materials/MaterialExpressionPixelDepth.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionTime.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionVertexColor.h"
#include "Materials/MaterialExpressionVertexNormalWS.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogOsdsWorldResources, Log, All);

namespace OsdsWorldMaterials
{
	FString LayerName(EOsdsTileLayer Layer)
	{
		switch (Layer)
		{
		case EOsdsTileLayer::Terrain: return TEXT("Ground");
		case EOsdsTileLayer::Asphalt: return TEXT("Asphalt");
		case EOsdsTileLayer::Concrete: return TEXT("Concrete");
		case EOsdsTileLayer::Paint: return TEXT("Paint");
		case EOsdsTileLayer::Water: return TEXT("Water");
		case EOsdsTileLayer::Building: return TEXT("Building");
		case EOsdsTileLayer::Props: return TEXT("Props");
		case EOsdsTileLayer::Foliage: return TEXT("Foliage");
		case EOsdsTileLayer::Signs: return TEXT("Signs");
		case EOsdsTileLayer::Scenery: return TEXT("Scenery");
		case EOsdsTileLayer::Crowd: return TEXT("Crowd");
		default: return TEXT("Unknown");
		}
	}

	FString AssetPath(EOsdsTileLayer Layer)
	{
		const FString Name = TEXT("M_OSDS") + LayerName(Layer);
		return FString::Printf(TEXT("/Game/World/Materials/%s.%s"), *Name, *Name);
	}

#if WITH_EDITOR
	namespace
	{
		// The grass field's shared helpers (docs/research/world-detail-methods.md): hashed value
		// noise and the meso layer, used by the ground (lawns, 1x) and the regional landscape
		// (hillsides, at a larger size). Prepended to a Custom node's code, so one text serves both.
		// Seamless across tiles (docs/team/reviews/2026-11-14-scan-engine.md, P0): the surface metres
		// m carry the tile's anchor fmod(tile x size, 1664 m), computed exactly on the CPU, so the
		// two sides of a border differ by a whole number of 1664 m. Every pattern period divides
		// 1664 m (QP), and every hashed lattice key wraps with its own period (n cells per 1664 m),
		// so each pattern continues across the border. The hash is integer pcg2d (Jarzynski and
		// Olano, JCGT 9(3), 2020): exact on every GPU, unlike frac(sin(...)) on large arguments.
		// A struct (Custom node code is a function body): prepended once to each material.
		const TCHAR* SeamCode = TEXT(R"HLSL(
struct FSC
{
	float P() { return 1664.0; }
	float QP(float t) { return 1664.0 / max(round(1664.0 / t), 1.0); }
	uint2 Pcg(uint2 v)
	{
		v = v * 1664525u + 1013904223u;
		v.x += v.y * 1664525u; v.y += v.x * 1664525u;
		v = v ^ (v >> 16u);
		v.x += v.y * 1664525u; v.y += v.x * 1664525u;
		v = v ^ (v >> 16u);
		return v;
	}
	// A lattice cell's random value in [0, 1): the key wrapped by n cells (0: no wrap), salted by s.
	float Hash(float2 cell, float s, float n)
	{
		if (n > 0.5) cell -= floor(cell / n) * n;
		uint2 k = uint2(int2(cell)) + uint2(asuint(s), asuint(s) * 747796405u);
		return float(Pcg(k).x >> 8u) * (1.0 / 16777216.0);
	}
};
)HLSL");
		const TCHAR* GrassFieldCode = TEXT(R"HLSL(
struct FGF
{
	float H(float2 p, float s) { FSC sc; return sc.Hash(p, s, 0.0); }
	// Six values in [0, 1) (10 bits each) from one hash: a grass blade's random draws.
	void H6(float2 c, float s, out float3 a, out float3 b)
	{
		FSC sc;
		uint2 v = sc.Pcg(uint2(int2(c)) + uint2(asuint(s), asuint(s) * 747796405u));
		a = float3(float(v.x >> 22u), float((v.x >> 12u) & 1023u), float((v.x >> 2u) & 1023u)) * (1.0 / 1024.0);
		b = float3(float(v.y >> 22u), float((v.y >> 12u) & 1023u), float((v.y >> 2u) & 1023u)) * (1.0 / 1024.0);
	}
	// The field noise (UOsdsWorldResources::FieldNoise, made once on the CPU): four channels
	// of three-octave value noise (x1, x2, x4; weights 0.571, 0.286, 0.143), 256 base cells a
	// repeat. NS: the texture scale for f cells a unit, made a whole number of repeats per period
	// P (the anchor period in p's units; 0 where p is not tile-anchored), so the pattern
	// continues across tile borders. One fetch replaces the 12 hashes of three octaves.
	float NS(float f, float P) { return (P > 0.0 ? max(round(f * P / 256.0), 1.0) * 256.0 / P : f) / 256.0; }
	float4 T(Texture2D Nz, SamplerState NzS, float2 p, float2 dpx, float2 dpy, float f, float P, float2 o)
	{
		float s = NS(f, P);
		return Nz.SampleGrad(NzS, p * s + o, dpx * s, dpy * s);
	}
	// Meso: clumps (0.3-1 units), patches of yellower or bluer grass (2-8), clover and dry
	// patches (GrassDry from the season; 0 = growing; out dr). A multiplier around 1 on the grass
	// albedo. wSmall and wLarge fade the small (clumps, clover) and large (patches, dry) parts,
	// so a far surface does not alias them (the noise's mips do the rest). Two fetches: clumps
	// and clover share the small scale (channels r, b), patches and dry patches the large (g, a).
	// dpx, dpy: the screen derivatives of p, taken outside any branch.
	float3 Meso(Texture2D Nz, SamplerState NzS, float2 p, float2 dpx, float2 dpy, float dry, float wSmall, float wLarge, out float clump, out float dr, float P = 0.0)
	{
		float4 a = T(Nz, NzS, p, dpx, dpy, 2.2, P, float2(0.0, 0.0));
		float4 b = T(Nz, NzS, p, dpx, dpy, 1.0 / 6.5, P, float2(0.37, 0.61));
		clump = a.r;
		float gpatch = b.g;
		float clover = saturate((a.b - 0.70) * 12.0) * wSmall;
		dr = saturate((b.a - (0.62 - 0.25 * dry)) * 3.0) * max(dry, 0.15) * wLarge;
		float3 meso = (1.0 + (0.24 * clump - 0.12) * wSmall) * lerp(float3(1, 1, 1), float3(1.25, 1.08, 1.15), gpatch * 0.6 * wLarge);
		meso = lerp(meso, float3(0.7, 0.8, 0.6), clover);
		return meso; // the dry share dr is applied by the caller: lawn and hillside albedos differ
	}
};
)HLSL");
		// The fine-detail layer (docs/research/world-detail-methods.md, "The AI detail kit"): eight
		// slices made once, offline, by an open image model (lab/detail-kit), stored as albedo
		// ratios with mean 1 (data/art/detail-kit), so absolute colour still comes from the
		// aerial photograph or the class colour and the kit only adds what a photograph of the
		// material shows up close. Hex tiling: three rotated, offset lookups per map, so a slice
		// never repeats. Slices: 0 asphalt, 1 concrete, 2 stucco, 3 brick, 4 soil, 5 sand,
		// 6 leaf litter, 7 bark.
		const TCHAR* DetailKitCode = TEXT(R"HLSL(
struct FDK
{
	// The last lookup's shine (lab/detail-kit/scan_shine.py): its roughness, how high the spot stands (0 hollow,
	// 1 top), and how much of the two to use (0 far away, or for a slice without a shine map).
	float Rgh, Top, ShineW;
	// The hex lattice uses the skew 15/13 (for 2/sqrt 3): with a rational skew a shift of 26 cells
	// in x maps the lattice onto itself, so it can repeat exactly with the anchor period.
	// A cell key (i, j) wraps by the lattice's period: (30 N, 15 N) and (0, 26 N), N = P / (26 scale).
	float H(float2 c, float s, float N)
	{
		if (N > 0.5)
		{
			float k = floor(c.x / (30.0 * N));
			c -= k * float2(30.0 * N, 15.0 * N);
			c.y -= floor(c.y / (26.0 * N)) * 26.0 * N;
		}
		FSC sc;
		return sc.Hash(c, s, 0.0);
	}
	// A cell's rotation and offset draws (x, then y and z) from one hash: 24, 24 and 16 bits.
	float3 H3(float2 c, float s, float N)
	{
		if (N > 0.5)
		{
			float k = floor(c.x / (30.0 * N));
			c -= k * float2(30.0 * N, 15.0 * N);
			c.y -= floor(c.y / (26.0 * N)) * 26.0 * N;
		}
		FSC sc;
		uint2 v = sc.Pcg(uint2(int2(c)) + uint2(asuint(s), asuint(s) * 747796405u));
		return float3(float(v.x >> 8u) * (1.0 / 16777216.0), float(v.y >> 8u) * (1.0 / 16777216.0),
			float((v.x & 255u) | ((v.y & 255u) << 8u)) * (1.0 / 65536.0));
	}
	// p: surface metres; scale: metres one slice covers; fpx: metres per pixel; depthCm: pixel
	// depth. Returns the albedo ratio (1 = no change) and, in nOut, the surface slope in p's axes.
	// The layer fades in from 0.5 m, out by 40 m, and out before a slice is under ~30 pixels
	// (its mip chain is clamped at 32 px a slice, so it never mixes slices or aliases).
	float3 Sample(Texture2D Alb, SamplerState AlbS, Texture2D Nor, SamplerState NorS, float slice, float2 p, float scale,
		float fpx, float depthCm, float on, out float2 nOut)
	{
		// The gate reads the pixel's narrow side (or a fifth of its long one): on ground seen from a seat or a
		// chase camera the long side is 5-20 times the narrow, and gating on it shut the scans off 6 m ahead (4.0).
		float la = length(ddx(p)), lb = length(ddy(p));
		return SampleD(Alb, AlbS, Nor, NorS, slice, p, scale, min(fpx, max(min(la, lb), 0.2 * max(la, lb))), depthCm, on, 50.0, 4000.0, nOut);
	}
	// The same, fading in from nearCm (over nearCm) and out by farCm (over a quarter of it): the
	// terrain's larger octaves of one slice (the terrain texture engine, OsdsWorldResources ground).
	float3 SampleD(Texture2D Alb, SamplerState AlbS, Texture2D Nor, SamplerState NorS, float slice, float2 p, float scale,
		float fpx, float depthCm, float on, float nearCm, float farCm, out float2 nOut)
	{
		scale = 1664.0 / (26.0 * max(round(1664.0 / (26.0 * scale)), 1.0));
		float w = on * saturate((depthCm - nearCm) / nearCm) * saturate((farCm - depthCm) / (0.25 * farCm)) * saturate(2.0 - fpx * 60.0 / scale);
		nOut = float2(0.0, 0.0);
		Rgh = 0.9; Top = 0.5; ShineW = 0.0;
		float2 q = p / scale;
		float2 gx = ddx(q), gy = ddy(q);
		[branch] if (w <= 0.0) return float3(1.0, 1.0, 1.0);
		float2 cell = float2(fmod(slice, 4.0), floor(slice / 4.0));
		const float2 CS = float2(0.25, 0.125), INNER = float2(480.0 / 512.0, 480.0 / 512.0), TEX = float2(2048.0, 4096.0); // 4 x 8 slices
		// clamp the footprint to mip 4 (16 atlas texels a pixel)
		gx *= min(1.0, 16.0 / max(length(gx * CS * INNER * TEX), 1e-4));
		gy *= min(1.0, 16.0 / max(length(gy * CS * INNER * TEX), 1e-4));
		float2 sk = float2(q.x * (15.0 / 13.0), q.y + (15.0 / 26.0) * q.x);
		float2 hb = floor(sk), fr = frac(sk);
		float3 acc = 0.0; float2 nacc = 0.0; float ws = 0.0, w2 = 0.0; float2 sacc = 0.0;
		const float NP = round(1664.0 / (26.0 * scale)); // lattice periods per anchor period
		[unroll] for (int i = 0; i < 3; ++i)
		{
			float2 cc = hb + (i == 0 ? float2(0, 0) : (i == 1 ? float2(1, 0) : float2(0, 1)));
			if (fr.x + fr.y > 1.0) cc = hb + (i == 0 ? float2(1, 1) : (i == 1 ? float2(1, 0) : float2(0, 1)));
			float2 cq = float2(cc.x * (13.0 / 15.0), cc.y - 0.5 * cc.x);
			float wi = pow(saturate(1.0 - 0.95 * length(q - cq)), 3.0);
			// Brick (3) and bark (7) have a direction (courses, furrows): never rotated; brick
			// is not offset either (a bond is a regular pattern, plain tiling is what a wall is).
			float3 hr = H3(cc, 3.0, NP);
			float an = (slice == 3.0 || slice == 7.0) ? 0.0 : hr.x * 6.2832, ca = cos(an), sa = sin(an);
			float2x2 R = float2x2(ca, -sa, sa, ca);
			// Rotated about the cell's own centre: a whole-period shift of q leaves q - cq unchanged.
			float2 r = mul(R, q - cq) + (slice == 3.0 ? float2(0.0, 0.0) : hr.yz);
			float2 uv = (cell + (16.0 / 512.0) + frac(r) * INNER) * CS;
			float2 dx = mul(R, gx) * INNER * CS, dy = mul(R, gy) * INNER * CS;
			float4 at = Alb.SampleGrad(AlbS, uv, dx, dy);
			float3 nr = Nor.SampleGrad(NorS, uv, dx, dy).rgb;
			acc += wi * (at.rgb + 0.5);
			float2 nt = nr.rg * 2.0 - 1.0;
			sacc += wi * float2(nr.b, at.a);
			nacc += wi * mul(nt, R); // back from the rotated lookup to p's axes
			ws += wi; w2 += wi * wi;
		}
		float3 ratio = acc / max(ws, 1e-4);
		ratio = 1.0 + (ratio - 1.0) * ws / max(sqrt(w2), 1e-4); // keep the contrast blending would lose
		nOut = nacc / max(ws, 1e-4) * w;
		Rgh = sacc.x / max(ws, 1e-4); Top = sacc.y / max(ws, 1e-4);
		ShineW = Rgh > 0.985 ? 0.0 : w;
		return lerp(float3(1.0, 1.0, 1.0), clamp(ratio, 0.5, 1.5), w);
	}
};
)HLSL");
		// AI-painted wear (lab/surfaces; ADR 0009): stains, streaks, patches and worn spots 0.1 to 5 m across, painted once,
		// offline, by an open image model and stored as ratios over a surface's own colour (data/art/surfaces). 4 x 4 tiles:
		// walls 0 stucco, 1 concrete, 2 peeling paint, 3 soot; roads 4 old, 5 fair, 6 cracked, 7 concrete; ground 8 lawn,
		// 9 field, 10 dry grass, 11 desert, 12 dirt, 13 forest floor.
		const TCHAR* WearCode = TEXT(R"HLSL(
struct FWR
{
	float Light; // the last lookup: 0 stained or damp, 0.5 plain, 1 worn and dry
	float4 Tap(Texture2D T, SamplerState S, float tile, float2 q, float2 gx, float2 gy)
	{
		const float CS = 0.25, INNER = 480.0 / 512.0;
		// Never past mip 4: a tile's 16 px border is one texel there.
		gx *= CS * INNER; gy *= CS * INNER;
		gx *= min(1.0, 16.0 / max(length(gx) * 2048.0, 1e-4));
		gy *= min(1.0, 16.0 / max(length(gy) * 2048.0, 1e-4));
		float2 uv = (float2(fmod(tile, 4.0), floor(tile / 4.0)) + 16.0 / 512.0 + frac(q) * INNER) * CS;
		float4 t = T.SampleGrad(S, uv, gx, gy);
		return float4(t.rgb * 2.0, t.a);
	}
	// Gone before a tile is under about 40 pixels.
	float Fade(float2 gx, float2 gy) { return saturate(2.0 - 40.0 * min(length(gx), length(gy))); }
	float3 Out(float4 t, float w) { Light = lerp(0.5, t.a, w); return lerp(float3(1.0, 1.0, 1.0), t.rgb, w); }
	// A wall: p is metres along it and down it, so streaks run down. Two upright lookups, the second mirrored, taken in
	// patches with a ragged edge; key: the building's own random number, so no two walls show the same stains.
	float3 Wall(Texture2D T, SamplerState S, float tile, float2 p, float metres, float key, float patches, float w)
	{
		float2 q = p / metres, gx = ddx(q), gy = ddy(q);
		w *= Fade(gx, gy);
		Light = 0.5;
		[branch] if (w <= 0.0) return float3(1.0, 1.0, 1.0);
		float4 a = Tap(T, S, tile, q + frac(key * float2(17.13, 5.71)), gx, gy);
		float4 b = Tap(T, S, tile, float2(-q.x, q.y) * 0.83 + frac(key * float2(7.37, 11.9)), float2(-gx.x, gx.y) * 0.83, float2(-gy.x, gy.y) * 0.83);
		return Out(lerp(a, b, smoothstep(0.4, 0.6, patches + 0.3 * (a.a - b.a))), w);
	}
	// Open ground or a road, seen from above: three turned lookups on a hex lattice that divides the world anchor, so it
	// meets itself at a tile border and never shows a repeat.
	float3 Flat(Texture2D T, SamplerState S, float tile, float2 p, float metres, float2 gx, float2 gy, float w)
	{
		const float N = max(round(1664.0 / (26.0 * metres)), 1.0), scale = 1664.0 / (26.0 * N);
		float2 q = p / scale; gx /= scale; gy /= scale;
		w *= Fade(gx, gy);
		Light = 0.5;
		[branch] if (w <= 0.0) return float3(1.0, 1.0, 1.0);
		FSC sc;
		float2 sk = float2(q.x * (15.0 / 13.0), q.y + (15.0 / 26.0) * q.x), hb = floor(sk), fr = frac(sk);
		float4 acc = 0.0; float ws = 0.0, w2 = 0.0;
		[unroll] for (int i = 0; i < 3; ++i)
		{
			float2 cc = hb + (i == 0 ? (fr.x + fr.y > 1.0 ? float2(1, 1) : float2(0, 0)) : (i == 1 ? float2(1, 0) : float2(0, 1)));
			float2 cq = float2(cc.x * (13.0 / 15.0), cc.y - 0.5 * cc.x);
			float wi = pow(saturate(1.0 - 0.95 * length(q - cq)), 4.0);
			float2 c = cc; float k = floor(c.x / (30.0 * N));
			c -= k * float2(30.0 * N, 15.0 * N);
			c.y -= floor(c.y / (26.0 * N)) * 26.0 * N;
			float an = sc.Hash(c, 61.0, 0.0) * 6.2832, ca = cos(an), sa = sin(an);
			float2x2 R = float2x2(ca, -sa, sa, ca);
			float2 r = mul(R, q - cq) + float2(sc.Hash(c, 62.0, 0.0), sc.Hash(c, 63.0, 0.0));
			acc += wi * Tap(T, S, tile, r, mul(R, gx), mul(R, gy));
			ws += wi; w2 += wi * wi;
		}
		acc /= max(ws, 1e-4);
		// Keep the contrast that blending would lose.
		float keep = ws / max(sqrt(w2), 1e-4);
		acc.rgb = clamp(1.0 + (acc.rgb - 1.0) * keep, 0.35, 1.8);
		return Out(acc, w);
	}
};
)HLSL");
		// Keep the palette shared between the terrain and the gravel fading into it.
		const TCHAR* GroundPaletteCode = TEXT(R"HLSL(
struct FGroundPalette
{
	float3 Mix(float veg, float sand, float paved, float bare, float3 grassTint, float3 soilTint, float3 sandTint, float3 pavedTint)
	{
		return float3(0.15, 0.14, 0.11) * soilTint * bare + float3(0.052, 0.088, 0.026) * grassTint * veg
			+ float3(0.50, 0.45, 0.35) * sandTint * sand + float3(0.27, 0.26, 0.24) * pavedTint * paved;
	}
};
)HLSL");
		const TCHAR* GroundCode = TEXT(R"HLSL(
const float3 W = float3(0.2126, 0.7152, 0.0722);
FSC sc; // SeamCode
const float3 GN = normalize(VN); // the ground's own shape, before any layer below tilts VN
float2 uv = LP.xy / TileSizeCm;
float2 m = LP.xy * 0.01 + Anchor.xy;
float4 mask = saturate(Texture2DSample(Mask, MaskSampler, uv));
// G and B both: a paved lot (OsdsGroundLots), not sand.
float lot = pow(min(mask.g, mask.b), 1.0 / 2.2);
mask.g -= min(mask.g, mask.b);
mask.rgb = pow(mask.rgb, 1.0 / 2.2); // stored as an sRGB texture; alpha is linear
// Cell.z 2: Aerial is the tile's own zoom-16 photograph (about 0.5 m a pixel), else a quarter of the
// zoom-14 one (about 2 m a pixel) at Cell.xy.
float aq = Cell.z > 1.5 ? 1.0 : 0.25;
float3 photo = Texture2DSample(Aerial, AerialSampler, (Cell.xy + uv) * aq).rgb;
// A sharper photograph from the AI detail engine fades in over the old one (AerialBlend 0 -> 1 over
// 1.5 s), so the ground never changes in one frame; at 1 the old photograph is not sampled.
if (AerialBlend < 0.999) photo = lerp(Texture2DSample(AerialPrev, AerialPrevSampler, (Cell.xy + uv) * aq).rgb, photo, saturate(AerialBlend));
// Near the car one photograph pixel (0.5-2 m) covers dozens of screen pixels: its 1-3 m blotches of
// shadow and shrub then read as smears down a bank (Laguna Seca, the Owner's frames). There the
// photograph only gives the colour of the ground about 8 m around (a coarser mip) and the scanned
// ground kit below gives the detail. photoMag: 0 while a photograph pixel is under 4 screen pixels,
// 1 from 12 (estimates, by eye on the Laguna Seca captures).
uint photoW, photoH;
Aerial.GetDimensions(photoW, photoH); // 1024, or 2048 once the AI detail engine has sharpened it
float photoPx = TileSizeCm * 0.01 / (max(float(photoW), 1.0) * aq);
// The narrow side of the pixel's footprint: at a grazing view a pixel is long down the road and
// thin across it, and the smear shows across.
float photoMag = saturate((photoPx / max(min(length(ddx(m)), length(ddy(m))), 1e-4) - 4.0) / 8.0);
// The ground skin (OsdsGroundSkin, under 0.4 m a pixel) keeps most of its own detail there (estimate).
float skin = photoPx < 0.4 ? 1.0 : 0.0;
float3 wide = Texture2DSampleLevel(Aerial, AerialSampler, (Cell.xy + uv) * aq, clamp(log2(8.0 / photoPx), 0.0, 8.0)).rgb;
// Up close its 0.25 m pixels would be soft blobs: a ragged offset (two sizes, 0.3 m at most) tears their edges the
// way grass, gravel and dirt really meet. Its hue counts for less than its tone: parked cars, umbrellas and paint are in it.
[branch] if (skin * photoMag > 0.0)
{
	FGF jf;
	float2 jx = ddx(m), jy = ddy(m);
	float2 j = (jf.T(FieldNoise, FieldNoiseSampler, m, jx, jy, 1.0 / 0.45, 1664.0, float2(0.07, 0.39)).rg - 0.5) * 0.8
		+ (jf.T(FieldNoise, FieldNoiseSampler, m, jx, jy, 1.0 / 0.11, 1664.0, float2(0.61, 0.83)).ba - 0.5) * 0.35;
	photo = Texture2DSampleGrad(Aerial, AerialSampler, (Cell.xy + uv + j * photoMag * min(1.0, photoPx / 0.25) * 100.0 / TileSizeCm) * aq, ddx(uv) * aq, ddy(uv) * aq).rgb;
}
float3 fine = clamp(photo / max(wide, 0.004), 0.45, 1.9);
fine = lerp(float3(1.0, 1.0, 1.0), lerp(dot(fine, float3(0.3333, 0.3333, 0.3333)), fine, 0.35), skin);
photo = lerp(photo, wide, max(photoMag, skin));
)HLSL" /* MSVC's caps again */ R"HLSL(float3 g1 = Texture2DSample(Grass, GrassSampler, m / sc.QP(2.3)).rgb / max(GrassMean.rgb, 0.001);
float3 g2 = Texture2DSample(Grass, GrassSampler, m / sc.QP(9.7) + 0.31).rgb / max(GrassMean.rgb, 0.001);
// Two scales at an irrational ratio and a rotation, so the 512 px photograph never reads as a grid.
float3 s1 = Texture2DSample(Sand, SandSampler, m / sc.QP(2.9)).rgb / max(SandMean.rgb, 0.001);
float3 s2 = Texture2DSample(Sand, SandSampler, float2(m.x * 0.8 - m.y * 0.6, m.x * 0.6 + m.y * 0.8) / (sc.QP(5.0 * 7.37) / 5.0) + 0.17).rgb / max(SandMean.rgb, 0.001);
s1 = lerp(float3(1.0, 1.0, 1.0), s1, 0.5);
float3 p1 = Texture2DSample(Grain, GrainSampler, m / sc.QP(3.1)).rgb / max(GrainMean.rgb, 0.001);
float3 p2 = Texture2DSample(Grain, GrainSampler, m / sc.QP(23.0) + 0.53).rgb / max(GrainMean.rgb, 0.001);
// The same blown-up stones as the road's (osds.World.RoadTone): a soft field instead of white specks.
if (RoadTone > 0.0)
{
	FEB tn;
	float tpx = max(length(fwidth(m)), 1e-4);
	float soft = 1.0 + 0.6 * (tn.N(m, 11.0, 87.0, tpx) + 0.5 * tn.N(m, 3.7, 88.0, tpx));
	p2 = lerp(p2, float3(soft, soft, soft), RoadTone);
}
// A mapped park or meadow is turf only where the photograph is green: a tribal park in the
// desert, dry rangeland or a winter field keeps the colour the photograph shows.
float green = saturate((photo.g - max(photo.r, photo.b)) * 25.0 + 0.6);
// In a wet place's growing season a park is green whatever the photograph's month or haze (estimate).
float growing = WildGrass * saturate(1.0 - 2.0 * WildCured);
float veg = mask.r * (Cell.z > 0.5 ? max(green, growing) : 1.0);
float sand = mask.g * (1.0 - veg);
// Under see-through water (OsdsRealWater) and at its edge the painted dark water gives way to a bed: VA is 1 on dry ground
// and wherever the water is still painted (pools, osds.World.RealWater 0), 0.5 at the shore, 0 under water.
float bed = saturate((0.5 - VA) * 2.5), shoreWet = saturate((1.0 - VA) * 2.0);
float water = mask.a * saturate(VA * 4.0 - 3.0);
float paved = mask.b * (1.0 - water);
float bare = saturate(1.0 - veg - sand - paved);
// Unmapped natural ground is mostly wild grass outside the deserts (WildGrass, OsdsClimate::
// WildGrassShare): where the map has no land cover and the photograph shows plants (warm or green,
// not grey rock or gravel), it is grass: green where the photograph is green, cured straw where it
// is tan. Without this a California hillside in its dry season was bare soil lit to the photograph's
// brightness, a near-white beige (Laguna Seca, albedo 0.28-0.31 against 0.10-0.25 for dry grass,
// USGS Spectral Library).
float pmx = max(photo.r, max(photo.g, photo.b)), pmn = min(photo.r, min(photo.g, photo.b));
float psat = (pmx - pmn) / max(pmx, 1e-4);
// A lot the photograph shows green is grass in a town too (WildGrass is 0 in a suburb). Keep this
// equal to OsdsGrass::WildCover: the blades stand where this paints grass.
float seenGreen = saturate((photo.g - max(photo.r, photo.b)) * 40.0);
float herb = Cell.z > 0.5 ? bare * max(WildGrass, seenGreen) * saturate((psat - 0.05) * 8.0) * step(photo.b, max(photo.r, photo.g)) : 0.0;
// The season leads (WildCured, OsdsClimate::WildCuredShare: the photograph may be from another
// month); the photograph's own green keeps 35 % so green swales and patches still show (estimate).
float cured = herb * lerp(1.0 - green, WildCured, 0.65 + 0.3 * growing);
veg += herb;
bare -= herb;
// The place's own soil, grass, sand and paving hues (TINT: the photograph's colour match or an
// eye's; x1 without it). Keep these class colours equal to OsdsScan::GroundClassColour.
FGroundPalette palette;
float3 classColor = palette.Mix(veg, sand, paved, bare, TintGrass.rgb, TintSoil.rgb, TintSand.rgb, TintPaved.rgb);
// Cured grass is straw, linear albedo (0.19, 0.155, 0.105) (OsdsClimate::DormantGrassTint), not the green class.
classColor += cured * (float3(0.19, 0.155, 0.105) - float3(0.052, 0.088, 0.026) * TintGrass.rgb);
// The photograph is taken from above: white roofs, sand and glare. Ground seen from the
// street is darker (grass ~0.1, concrete ~0.3, sand ~0.35 albedo), so highlights compress.
float3 shot = photo * AerialGain;
// Blue and violet casts in a city's photograph are tower shadows and haze, not ground:
// bare ground, pavement and sidewalks are warm or neutral, so they keep only their tone.
float cast = saturate((shot.b - shot.r) * 25.0);
shot = lerp(shot, dot(shot, W) * float3(1.03, 1.0, 0.95), cast * 0.9);
float sl = max(dot(shot, W), 0.0001);
// Under a closed canopy the photograph is dark crowns; the ground there is leaf litter and
// needles, brown and shaded, not lawn.
float forest = veg * saturate((0.075 - sl) / 0.035);
classColor = lerp(classColor, float3(0.062, 0.052, 0.036), forest);
float target = sl < 0.16 ? sl : 0.16 + (sl - 0.16) * 0.4;
shot *= target / sl;
// The zoom-14 photograph is about 10 m a pixel: on lawns and sand its blur would be the
// ground itself. There the land-cover colour (St. Augustine turf, Miami Beach's quartz and
// shell sand) leads and the photograph only shades it.
float classL = max(dot(classColor, W), 0.0001);
// The photograph's own tone and hue lead where the land cover is one wide class (a field, a pasture): the
	// class colour alone made every farm field one beige (#197). A pixel of the photograph is 10 m, so the
	// 0.6 and 0.45 keep a lawn's turf colour and only pass on what a whole field shows (all four
	// weights and the clamps are estimates, tuned on the Nebraska and Kansas views).
	float3 led = classColor * lerp(1.0, clamp(sl / classL, 0.5, lerp(1.8, 1.25, growing * veg)), 0.6) * lerp(float3(1.0, 1.0, 1.0), clamp((shot / sl) / (classColor / classL + 1e-4), 0.6, 1.6), lerp(0.45, 0.25, veg));
float lead = saturate(0.9 * veg + 0.7 * sand);
// The class colour leads only while the photograph agrees with it: a cell the land cover calls sand or
// lawn but the photograph shows as dark scrub (Laguna Seca's chaparral and oaks, about 0.1 against beach
// sand's 0.45) keeps the photograph, or the whole hill turned white (the Owner's frame, 2026-12-12).
// Two stops apart the class colour stops leading (estimate).
// Grass is held to it less: a hazy or winter photograph is a stop or two paler than any lawn, and that
// alone turned verges, infields and yards cream (the Owner: no green grass, 2026-12-15).
lead *= saturate(1.0 - max(abs(log2(sl / classL)) - 0.5 * veg, 0.0) * lerp(0.5, 0.2, veg));
// Maintained turf (osds.World.Turf): where the sharp photograph (Cell.z 2, the 0.3-0.6 m ground skin) shows the
// ground plainly green (a mown infield, a sports field, a kept lawn), that photograph is the truth of the day it was
// taken: it leads in hue and in its mowing stripes, held near turf's albedo (green grass about 0.09 in the visible,
// USGS Spectral Library; estimate), and neither the class colour nor the season below turns it straw or scrub.
// Before this a mown, striped infield (Daytona's, green in its NAIP photograph) came out olive scrub: the class colour
// led (its TINT read from the 10 m zoom-14 photograph) and winter dormancy, worn spots and tufts went over it.
float pl = max(dot(photo, W), 1e-4);
float turf = TurfOn * (Cell.z > 1.5 ? veg * saturate(((photo.g - max(photo.r, photo.b)) / pl - 0.08) * 6.0) * saturate((pl - 0.015) * 40.0) : 0.0);
lead *= 1.0 - turf;
float3 baseColor = Cell.z > 0.5 ? lerp(shot, led, lead) * fine : classColor;
baseColor = lerp(baseColor, photo * clamp(0.09 / pl, 0.55, 1.1) * fine, turf);
// A sidewalk is narrower than the photograph's pixel, which shows the trees, cars and roofs around it: it keeps
// the photograph's tone and none of its hue (4.2; Ocean Drive's pavement was green and orange).
baseColor = lerp(baseColor, float3(0.27, 0.26, 0.24) * clamp(dot(TintPaved.rgb, W), 0.7, 1.3) * clamp(sl / 0.22, 0.85, 1.15), 0.9 * paved);
// A lot is wide: it keeps the photograph's own tone and marks (asphalt 0.05-0.10, worn 0.12-0.18, concrete 0.25-0.35, estimates)
// with a quarter of its hue (oil, rust and the faded cars stay a tone, not a colour).
float3 lotSeen = shot * fine;
float lotL = max(dot(lotSeen, W), 1e-4);
baseColor = lerp(baseColor, clamp(lotL, 0.05, 0.32) * lerp(float3(1.0, 1.0, 1.0), lotSeen / lotL, 0.25), lot * (1.0 - water));
)HLSL" /* MSVC caps one literal at 16 KB, the first (wide) one at 8 K characters */ R"HLSL(// Wild cured grass keeps its own straw hue: from above, the photograph of a dry hillside is a pale
// grey-beige (glare and 10 m blur), and letting it lead gave linear (0.25, 0.25, 0.19), white in sun.
// Summer-cured grass (not the greyer winter-dormant straw of DormantGrassTint) is about 0.09 blue,
// 0.15 green, 0.21 red (USGS Spectral Library dry grass, band means; estimate). The photograph keeps
// only a little of its tone (x0.85-1.15) so the slopes still vary.
float3 curedStraw = float3(0.205, 0.152, 0.088) * clamp(sl / 0.16, 0.85, 1.15);
baseColor = lerp(baseColor, curedStraw, saturate(cured * 1.1));
float3 grass = g1 * lerp(1.0, g2, 0.5);
float fpx = length(fwidth(m)); // ground metres per pixel (outside the branch, so the derivative is defined)
float2 dmx = ddx(m), dmy = ddy(m); // for the field noise's fetches inside the branches
)HLSL" /* MSVC caps one literal at 16 KB */ R"HLSL(// Grass field (docs/research/world-detail-methods.md): a lawn is not one photograph. Three
// sizes the eye reads: no-repeat micro texture (hex tiling: three rotated, offset lookups),
// meso variation (clumps 0.3-1 m, patches of yellower or bluer grass 2-8 m, clover, dry
// patches), and near the car real depth: eight shells of procedural blades marched in the
// pixel, so blades stand up, hide each other and shade their own bases. All ALU; the
// meso field keeps the mean, so the colour the photograph and the grade set does not move.
if (GrassField > 0.5 && veg > 0.01)
{
	FGF gf; // the grass field helpers (GrassFieldCode)
	float2 gm = m; // tile-anchored metres (the hash is exact at any size: FSC::Hash)
	// micro: hex tiling of the CC0 grass photograph at about 1.7 m (a rational hex lattice whose
	// period divides the anchor period; see FDK.H)
	const float HexM = 1664.0 / (26.0 * round(1664.0 / (26.0 * 1.7)));
	const float HexN = round(1664.0 / (26.0 * HexM));
	FDK hk;
	float2 q = gm / HexM;
	float2 sk = float2(q.x * (15.0 / 13.0), q.y + (15.0 / 26.0) * q.x);
	float2 hexBase = floor(sk), fr = frac(sk);
	float3 acc = 0.0; float wsum = 0.0, w2 = 0.0;
	[unroll] for (int k = 0; k < 3; ++k)
	{
		float2 cc = hexBase + (k == 0 ? float2(0, 0) : (k == 1 ? float2(1, 0) : float2(0, 1)));
		if (fr.x + fr.y > 1.0) cc = hexBase + (k == 0 ? float2(1, 1) : (k == 1 ? float2(1, 0) : float2(0, 1)));
		float2 cq = float2(cc.x * (13.0 / 15.0), cc.y - 0.5 * cc.x);
		float w = pow(saturate(1.0 - 0.95 * length(q - cq)), 3.0);
		float3 hr = hk.H3(cc, 3.0, HexN);
		float an = hr.x * 6.2832;
		float2 ql = q - cq; // rotated about the cell's centre (seamless, as FDK)
		float2 r = float2(ql.x * cos(an) - ql.y * sin(an), ql.x * sin(an) + ql.y * cos(an)) + hr.yz;
		acc += w * Texture2DSampleGrad(Grass, GrassSampler, r, ddx(q), ddy(q)).rgb / max(GrassMean.rgb, 0.001);
		wsum += w; w2 += w * w;
	}
	float3 micro = acc / max(wsum, 1e-4);
	micro = 1.0 + (micro - 1.0) * wsum / max(sqrt(w2), 1e-4); // keep the contrast blending would lose
	// meso: clumps, patches, clover, dry patches (GrassDry from the season; 0 = growing)
	float clump, dryShare;
	float3 meso = gf.Meso(FieldNoise, FieldNoiseSampler, gm, dmx, dmy, GrassDry, 1.0, 1.0, clump, dryShare, 1664.0);
	// Dry patches stand out as straw on green grass; on a dormant lawn, already straw, they barely do.
	// (On straw the patches are only a little paler or yellower: 1.15, 1.12, 1.05, estimate.)
	// Whether the ground is still green decides it, not the calendar alone: a Mediterranean summer
	// (Laguna Seca in August) is dry without being "dormant", and the green-to-straw ratios on its
	// already golden grass drew it grey-white (the Owner's frame, 2026-12-12). Cured wild grass
	// (WildCuredShare) and dormancy still turn it straw.
	float baseL = max(dot(baseColor, W), 1e-4);
	float stillGreen = saturate((baseColor.g - max(baseColor.r, baseColor.b)) / baseL * 4.0);
	meso = lerp(meso, lerp(float3(2.6, 1.6, 2.4), float3(1.15, 1.12, 1.05), max(max(Dormant, cured / max(veg, 1e-3)), 1.0 - stillGreen)), dryShare);
	grass = micro * meso;
	// nearW: parallax blade shells within 22 m
	float nearW = saturate((2200.0 - Depth) / 400.0);
	if (nearW > 0.0)
	{
		// Only well inside the lawn (the 10 m mask is soft at a path's edge), and only while a
		// blade is wider than a pixel: thinner than that it would shimmer, so it fades to its mean.
		nearW *= saturate((veg - 0.3) * 3.0) * saturate(2.0 - fpx / 0.008); // blades are 6-10 mm (estimate): a pixel past 1.6 cm turns hit-or-miss into speckle (#197)
	}
	if (nearW > 0.0)
	{
		float3 dir = -CV;                     // camera to surface (world = tile axes)
		float2 slope = dir.xy / min(dir.z, -0.05) * 0.01; // metres sideways per cm of height
		float Hb = 8.0 * (1.0 + 0.4 * GrassDry);  // tallest blade, cm
		// One leaning, tapering, flat blade per 2 cm cell on two offset grids; the eight height
		// slices start at a per-pixel random offset so the slices do not show as steps.
		float2 jk = floor(gm * 1013.0); float jit = sc.Hash(jk, 71.0, 1013.0 * 1664.0);
		// One hash per blade cell gives all six of its draws (FGF.H6), and the march stops at the
		// first slice that hits a blade (most pixels hit within the top few).
		float shade = 0.55; bool hit = false;
		[loop] for (int s = 0; s < 8 && !hit; ++s)
		{
			float z = Hb * (1.0 - (s + jit) / 8.0);
			float2 pz = (gm + slope * z) * 50.0; // 2 cm cells: St. Augustine blades are 6-10 mm wide
			[unroll] for (int g = 0; g < 2; ++g)
			{
				float2 pc = pz + (g == 0 ? float2(0, 0) : float2(0.5, 0.5));
				float2 ci = floor(pc), ck = ci - floor(ci / (50.0 * 1664.0)) * (50.0 * 1664.0); // 2 cm cells, wrapped by the anchor period
				float3 ra, rb;
				gf.H6(ck, 80.0 + g * 9.0, ra, rb);
				float bh = Hb * (0.55 + 0.45 * ra.x) * (0.8 + 0.4 * clump);
				float t = z / bh;
				float an = ra.y * 3.1416;
				float2 ax = float2(cos(an), sin(an));
				float2 bc = ci + 0.3 + 0.4 * float2(ra.z, rb.x) + ax * (rb.y - 0.5) * 0.6 * t * t;
				float2 d = pc - bc;
				float across = abs(dot(d, float2(-ax.y, ax.x))), along = abs(dot(d, ax));
				if (!hit && t < 1.0 && across < 0.22 * (1.0 - t) && along < 0.03 + 0.05 * (1.0 - t))
				{
					shade = (0.5 + 0.75 * t) * (0.85 + 0.3 * rb.z);
					hit = true;
				}
			}
		}
		grass *= lerp(1.0, shade * 1.1, nearW);
	}
}
// The soil and paving grain is the asphalt photograph: dark aggregate about a centimetre across
// (estimate). Where a pixel covers more than 2 cm it is gone (a coverage fade, not left to the mips and the
// upscaler's negative mip bias), or it reads as fine black speckle over every field (#197).
float grainW = saturate(2.0 - fpx / 0.02);
float3 detail = (lerp(float3(1.0, 1.0, 1.0), p1, grainW) * lerp(1.0, p2, 0.4)) * (bare + paved) + grass * veg + s1 * lerp(1.0, s2, 0.6) * sand;
float shR = 0.9, shT = 0.5, shW = 0.0; // the scans' shine here: roughness, height, weight (FDK)
float clumpMul = 1.0; // the clump field (pass 2b), applied after the detail's damping below
// The AI detail kit (DetailKitCode): the dominant ground class picks its slice (bare soil,
// pavement concrete, sand, leaf litter under a canopy); lawns keep the grass field. Its slope
// tilts VN, which the normal output below takes.
{
	FDK dk; float2 dn;
	// Slices (lab/detail-kit/make_kit.py; 4 soil, 5 sand, 6 forest litter, 8 grass, 9 meadow, 10 gravel,
	// 11 scree, 12 crop soil, 13 wetland, 14 cracked mud, 15 stony grass): CC0 photo scans.
	float kslope = saturate((1.0 - VN.z) * 4.0);
	// 16 on (4.0): 16 lawn, 17 rock wall, 18 streaked rock, 19 pine needles, 20 green forest floor,
	// 21 desert gravel, 22 sandstone, 23 river stones, 24 thin grass, 25 weeds, 26 grass on rock,
	// 27 verge, 28 stony desert, 29 red soil, 30 lichen rock. More than one scan per kind of ground:
	// patches 10-40 m across pick among them, with a ragged edge, so no field is one pattern.
	FGF kf;
	float4 kA = kf.T(FieldNoise, FieldNoiseSampler, m, dmx, dmy, 1.0 / 27.0, 1664.0, float2(0.23, 0.67));
	float4 kB = kf.T(FieldNoise, FieldNoiseSampler, m, dmx, dmy, 1.0 / 1.9, 1664.0, float2(0.59, 0.11));
	float pick = kA.g + (kB.r - 0.5) * 0.18, pick2 = kA.a + (kB.b - 0.5) * 0.18;
	float drySoil = pick > 0.56 ? 21.0 : (pick2 > 0.6 ? 28.0 : 14.0);
	float wetSoil = pick > 0.56 ? 4.0 : 12.0;
	float ksl = kslope > 0.6 ? (pick > 0.5 ? 11.0 : 28.0) : (GrassDry > 0.7 ? drySoil : (GrassDry < 0.3 ? wetSoil : (pick > 0.56 ? 21.0 : 4.0))), kw = bare;
	// Grass: turf, verge and weeds where it grows; thin and leafy grass where it is dry; stones on slopes.
	float gslPick = kslope > 0.4 ? (pick > 0.5 ? 26.0 : 15.0)
		: (GrassDry > 0.5 ? (pick > 0.52 ? 24.0 : 9.0) : (pick > 0.6 ? 25.0 : (pick2 > 0.55 ? 27.0 : (pick2 < 0.4 ? 24.0 : 16.0))));
	float fslPick = pick > 0.58 ? 20.0 : (pick2 > 0.55 ? 19.0 : 6.0);
	if (paved > kw) { ksl = lot > 0.5 && sl < 0.12 ? 0.0 : 1.0; kw = paved; } // a dark lot is asphalt
	if (sand > kw) { ksl = 5.0; kw = sand; }
	if (forest > kw) { ksl = fslPick; kw = forest; }
	kw = max(saturate(kw * 1.5), 0.8 * photoMag * (1.0 - veg) * (1.0 - water)); // the kit carries the near detail the photograph cannot
	// The material map (-OsdsScanMaterials): where the scan read this ~1 m cell from the photograph
	// with some confidence, its class's scan replaces the land cover's choice (point-read: the slices
	// are indices). 512 cells and an 8-cell guard a side (OsdsScan::Cells, Guard).
	float smSlice = 255.0;
	if (ScanMatOn > 0.5)
	{
		float4 sm = ScanMat.Load(int3(int2(clamp(uv, 0.0, 0.9999) * 512.0) + 8, 0));
		float s0 = round(sm.r * 255.0);
		if (s0 < 15.5 && sm.a > 0.35) { smSlice = s0; ksl = s0; kw = max(kw, 0.85 * (1.0 - water)); }
	}
	float3 kr = dk.Sample(DetailAlb, DetailAlbSampler, DetailNrm, DetailNrmSampler, ksl, m, ksl == 1.0 ? 1.5 : 1.2, fpx, Depth, DetailLayer, dn);
	detail *= lerp(float3(1.0, 1.0, 1.0), kr, kw);
	VN = normalize(VN + float3(dn * kw, 0.0));
	shR = dk.Rgh; shT = dk.Top; shW = dk.ShineW * saturate(kw);
	)HLSL" /* MSVC caps one literal at 16 KB */ R"HLSL(// Grass gets a scanned relief too (its colour stays the grass field's): meadow where the season
	// dries it, stones in it on slopes, wet ground in a humid climate's hollows.
	float gw = saturate(veg * (1.0 - forest) * 1.5);
	if (gw > 0.01)
	{
		float2 gn;
		float gsl = smSlice < 15.5 ? smSlice : gslPick;
		float3 gr = dk.Sample(DetailAlb, DetailAlbSampler, DetailNrm, DetailNrmSampler, gsl, m + 0.37, 0.9, fpx, Depth, DetailLayer, gn);
		// The scan keeps most of its own colour (4.0): yellow, brown and blue-green blades and weeds side by
		// side are what makes turf read as grass and not as green paint.
		// Mown so fine the scans go flat a few metres out: their contrast is raised (estimate).
		gr = pow(max(lerp(dot(gr, W) * float3(1.0, 1.0, 1.0), gr, 0.7), 0.05), 1.8);
		detail *= lerp(float3(1.0, 1.0, 1.0), lerp(float3(1.0, 1.0, 1.0), gr, lerp(0.8, 1.0, photoMag)), gw);
		VN = normalize(VN + float3(gn * gw, 0.0));
		float gs = gw * dk.ShineW;
		shR = lerp(shR, dk.Rgh, gs); shT = lerp(shT, dk.Top, gs); shW = max(shW, gs);
	}
	// Terrain texture engine, the far octaves (the Owner: "terrain still has no texture"). The scans
	// above stop at 40 m, where the ground is only the 0.5-2 m photograph and reads as smooth. Two
	// larger octaves of the same class's scan carry its pattern out: one slice per 6.4 m from 15 m to
	// 300 m, one per 37 m from 50 m to 3 km (clumps, stones, bare patches and tufts become the field's
	// mottling at those sizes). Each fades in where the one below has room, so no size repeats on
	// screen; luminance only, so the photograph keeps the colour. About 0.2 ms (estimate: 12 fetches).
	{
		float fsl = smSlice < 15.5 ? smSlice : (veg > max(max(bare, sand), paved) ? gslPick : ksl);
		float fw = (1.0 - water) * (1.0 - 0.7 * paved);
		float2 n1, n2;
		// The short axis gates them (3.2 item 3): fpx is the long axis of the pixel's footprint, which on
		// ground seen from a seat is 5-20 times the short one, so its gate shut both octaves at about 20 m.
		float fpxS = max(min(length(dmx), length(dmy)), 1e-4);
		float3 f1 = dk.SampleD(DetailAlb, DetailAlbSampler, DetailNrm, DetailNrmSampler, fsl, m + 0.11, 6.4, fpxS, Depth, DetailLayer, 1500.0, 30000.0, n1);
		float3 f2 = dk.SampleD(DetailAlb, DetailAlbSampler, DetailNrm, DetailNrmSampler, fsl, m + 0.53, 37.0, fpxS, Depth, DetailLayer, 5000.0, 300000.0, n2);
		detail *= lerp(1.0, dot(f1, W), 0.8 * fw) * lerp(1.0, dot(f2, W), 0.6 * fw);
		VN = normalize(VN + float3((n1 * 0.5 + n2 * 0.25) * fw, 0.0));
		// AI-painted wear (WearCode): bare spots, clumps, ruts and dry patches some metres across, the size between the
		// scans above and the photograph's pixels.
		[branch] if (WearOn > 0.0 && water < 0.95)
		{
			FWR wr;
			float most = max(max(veg, bare), max(sand, paved));
			float wt = forest > 0.5 ? 13.0 : (paved >= most ? 7.0 : (veg >= most ? (GrassDry > 0.55 ? 10.0 : (pick > 0.54 ? 9.0 : 8.0)) : (GrassDry > 0.55 || sand >= most ? 11.0 : 12.0)));
			detail *= wr.Flat(Wear, WearSampler, wt, m, 12.8, dmx, dmy, 0.8 * WearOn * (1.0 - water));
			shR = saturate(shR + (wr.Light - 0.5) * 0.1);
		}
		// Clumps at the scale the eye resolves (pass 2b). Past about 20 m a scan's own grain is finer than
		// a pixel and its mips average it to grey; a real dry hillside still reads as texture because its
		// grass grows in tussocks and shrubs with shaded gaps between, about 0.3-4 m apart (estimate,
		// California annual grassland and chaparral). So the clump field is picked per pixel at about six
		// pixels a clump, between world-anchored octaves 0.25 m to 4 m apart (two fetches, crossfaded
		// by distance, so it never swims), and given a hard edge: lit tops, shaded gaps.
		// The footprint's geometric mean, and derivatives with the anisotropy clamped to 2:1, so a grazing
		// bank is not blurred by the long axis of a trilinear (isotropic) fetch.
		float la = length(dmx), lb = length(dmy);
		float cpx = max(sqrt(la * lb), 1e-4);
		float2 cdx = dmx * min(1.0, 2.0 * cpx / max(la, 1e-5)), cdy = dmy * min(1.0, 2.0 * cpx / max(lb, 1e-5));
		float cL = clamp(log2(cpx * 6.0), -2.0, 2.0);
		float cw = saturate((cpx - 0.012) / 0.02) * saturate((3.0 - log2(cpx * 6.0)) * 1.0) * (1.0 - water) * (1.0 - paved);
		[branch] if (cw > 0.0)
		{
			FGF fc;
			float o0 = floor(cL), ct = cL - o0;
			float c0 = fc.T(FieldNoise, FieldNoiseSampler, m, cdx, cdy, exp2(-o0), 1664.0, float2(0.37, 0.19)).b;
			float c1 = fc.T(FieldNoise, FieldNoiseSampler, m, cdx, cdy, exp2(-o0 - 1.0), 1664.0, float2(0.61, 0.47)).b;
			float cn = smoothstep(0.32, 0.68, lerp(c0, c1, ct));
			// Dry grass and scrub: strong (tussocks); green lawn weaker (estimate).
			float cs = (0.7 * veg * lerp(0.8, 1.0, GrassDry) + 0.3 * bare + 0.2 * sand) * cw;
			clumpMul = lerp(1.0, lerp(0.55, 1.3, cn), cs);
		}
	}
}
float dl = dot(detail, W);
float3 hue = lerp(float3(1.0, 1.0, 1.0), clamp(detail / max(dl, 0.001), 0.5, 1.8), 0.6 * veg + 0.15 * sand + 0.35 * bare);
float pattern = lerp(1.0, dl, 0.85 * veg + 0.5 * sand + 0.7 * (bare + paved)); // the albedo cap below leaves it its range
baseColor *= pattern * hue;
// Thin and worn grass shows the earth between the blades (the patchy scans), and no two patches of a
// verge are the same green: 0.85-1.15 of the hue, yellower to bluer (estimate, by eye on real verges).
if (veg > 0.01)
{
	FGF vf;
	float4 vN = vf.T(FieldNoise, FieldNoiseSampler, m, dmx, dmy, 1.0 / 13.0, 1664.0, float2(0.91, 0.29));
	baseColor *= lerp(float3(1.0, 1.0, 1.0), lerp(float3(1.16, 1.02, 0.82), float3(0.86, 0.99, 1.08), smoothstep(0.35, 0.65, vN.g)), veg * (1.0 - forest) * 0.8);
}
)HLSL");
		// The rest of the ground (MSVC caps a joined literal at 64 KB).
		const TCHAR* GroundCodeRest = TEXT(R"HLSL(// Weathering (generative-realism loop 4; the Owner: "organic imperfection, weathering, randomness"). Real
// ground is never one cover: a lawn has worn and bare spots, a field edge has tufts, bare soil has damp
// hollows, stones and a crust. Three world-anchored noises (2.7 m, 9 m, 31 m; periods that divide the
// anchor, so both tiles of a seam agree) mix the tile's own classes by rules of aridity (GrassDry),
// slope and cover. Shares and colours are (estimate), checked against photoreal edits and Street View
// by eye (docs/research/graphics-plan.md, section 8). About 0.1 ms: two fetches and a stone hash.
{
	FGF wf;
	float4 nA = wf.T(FieldNoise, FieldNoiseSampler, m, dmx, dmy, 1.0 / 2.7, 1664.0, float2(0.41, 0.17));
	float4 nB = wf.T(FieldNoise, FieldNoiseSampler, m, dmx, dmy, 1.0 / 31.0, 1664.0, float2(0.77, 0.53));
	float n1 = nA.r, n2 = nA.b * 0.6 + nB.g * 0.4, n3 = nB.a;
	float slope = saturate((1.0 - VN.z) * 4.0); // 0 flat, 1 at about 40 degrees
	float wet = 1.0 - GrassDry;
	float3 soil = palette.Mix(0.0, 0.0, 0.0, 1.0, TintGrass.rgb, TintSoil.rgb, TintSand.rgb, TintPaved.rgb);
	// 1. Worn and bare spots in grass: more where it is dry and on slopes, in clusters (n1 inside n3).
	float bareShare = lerp(0.04, 0.22, GrassDry) + 0.12 * slope;
	float worn = smoothstep(1.0 - bareShare, 1.0 - bareShare + 0.08, n1 * 0.6 + n3 * 0.4) * veg * (1.0 - forest) * (1.0 - 0.85 * turf);
	baseColor = lerp(baseColor, soil * lerp(0.8, 1.15, n2), worn * (1.0 - water));
	// 2. Tufts and weeds on bare soil and gravel where it ever rains (not on pavement or desert sand).
	float tuft = smoothstep(0.62, 0.72, n1) * bare * saturate(wet * 1.5) * (1.0 - slope);
	float3 weed = lerp(float3(0.05, 0.075, 0.03), float3(0.13, 0.11, 0.07), saturate(GrassDry + Dormant));
	baseColor = lerp(baseColor, weed, tuft * 0.8 * (1.0 - water));
	// 3. Moisture: hollows and shaded patches of soil are darker (wet soil reflects about 0.6x, Lobell and
	// Asner 2002), more so in humid climates; dry crust is paler and greyer.
	float damp = smoothstep(0.35, 0.15, n2) * wet * (bare + sand * 0.5 + veg * 0.3);
	float crust = smoothstep(0.65, 0.85, n2) * GrassDry * (bare + sand);
	baseColor *= lerp(1.0, 0.62, damp);
	baseColor = lerp(baseColor, dot(baseColor, W) * float3(1.08, 1.05, 1.0) * 1.15, crust * 0.5);
	// 4. Stones on bare ground, slopes and gravel, within 20 m: 6.4 cm cells, a few per square metre.
	float nearS = saturate((2000.0 - Depth) / 500.0) * saturate(2.0 - fpx / 0.03);
	if (nearS > 0.0)
	{
		float2 sc6 = m / 0.064; // 6.4 cm cells: 26000 of them per 1664 m anchor period
		float2 si = floor(sc6), sf = frac(sc6) - 0.5;
		float h = sc.Hash(si, 37.0, 26000.0);
		float rad = 0.18 + 0.25 * frac(h * 7.13);
		float stone = step(1.0 - (0.06 + 0.25 * slope) * (bare + 0.4 * sand + 0.2 * veg * GrassDry), h) * (1.0 - smoothstep(rad - 0.08, rad, length(sf)));
		float3 rockc = float3(0.20, 0.19, 0.17) * lerp(0.7, 1.4, frac(h * 31.7));
		baseColor = lerp(baseColor, rockc, stone * nearS * (1.0 - water));
	}
}
)HLSL" /* MSVC caps one literal at 16 KB */ R"HLSL(// Steep ground (road cuts, banks, gullies): bare soil from 30 degrees, rock from 35 to 45,
// rock with horizontal bedding bands. Within 60 m the grain is sampled triplanar so a cut face
// is not stretched; farther away a pixel covers centimetres of face, the grain averages out
// and the face keeps only its mottling (two field-noise fetches). Colours from the rule palette
// (drier climates have paler, redder soil; the GEOL chunk's SSURGO soil and SGMC rock colours
// replace it when they arrive).
float side = 0.0; // how much of the pixel the side-laid face below covers
float2 dzx = float2(ddx(LP.z), ddy(LP.z)) * 0.01; // outside the branch, so the derivative is defined
[branch] if (SteepOn > 0.5 && GN.z < 0.906 && water < 0.95)
{
	// osds.World.SteepGround. Everything above is laid from straight overhead: the photograph, the scans and the wear.
	// On a slope of A degrees they stretch by 1 / cos A (1.1 at 25, 1.4 at 45, 2.9 at 70), so a cliff was smeared into
	// streaks. From 25 to 40 degrees a face takes over whose pattern is laid on from the side (two upright planes, by
	// the ground's own normal); the photograph gives it only its colour, read 16 m wide so its streaks are gone.
	// Angles, sizes and shares are (estimate).
	float z = LP.z * 0.01;
	float2 pX = float2(m.y, z), pY = float2(m.x, z);
	float2 pXx = float2(dmx.y, dzx.x), pXy = float2(dmy.y, dzx.y), pYx = float2(dmx.x, dzx.x), pYy = float2(dmy.x, dzx.y);
	float2 pw = pow(abs(GN.xy), 3.0); pw /= max(pw.x + pw.y, 1e-5);
	FGF sf;
	float4 bX = sf.T(FieldNoise, FieldNoiseSampler, pX, pXx, pXy, 1.0 / 6.5, 1664.0, float2(0.13, 0.71));
	float4 bY = sf.T(FieldNoise, FieldNoiseSampler, pY, pYx, pYy, 1.0 / 6.5, 1664.0, float2(0.31, 0.47));
	float4 cX = sf.T(FieldNoise, FieldNoiseSampler, pX, pXx, pXy, 1.0 / 1.6, 1664.0, float2(0.83, 0.29));
	float4 cY = sf.T(FieldNoise, FieldNoiseSampler, pY, pYx, pYy, 1.0 / 1.6, 1664.0, float2(0.57, 0.93));
	float4 mb = bX * pw.x + bY * pw.y, mc = cX * pw.x + cY * pw.y;
	float rag = (mb.g - 0.5) * 0.65 + (mc.a - 0.5) * 0.35;
	side = smoothstep(0.906, 0.766, GN.z + 0.08 * rag); // 25 to 40 degrees
	// Plants hold a slope to about 45 degrees and are gone by 60; rock shows from about 38.
	float plant = saturate(veg * 1.2) * smoothstep(0.5, 0.707, GN.z + 0.25 * rag);
	float rockW = smoothstep(0.79, 0.67, GN.z + 0.2 * rag);
	float sl1 = plant > 0.5 ? (GrassDry > 0.5 ? 15.0 : 26.0)
		: (rockW > 0.5 ? (GrassDry > 0.6 ? (mb.a > 0.5 ? 22.0 : 17.0) : (mb.a > 0.58 ? 30.0 : (mb.a > 0.48 ? 18.0 : 17.0)))
		: (GrassDry > 0.6 ? 21.0 : (mb.a > 0.52 ? 11.0 : 4.0)));
	float nearM = plant > 0.5 ? 1.6 : 3.7, farM = plant > 0.5 ? 7.0 : 17.0; // metres one slice covers
	float3 rat = float3(0.0, 0.0, 0.0), tilt = float3(0.0, 0.0, 0.0);
	float sRgh = 0.0, sTop = 0.0, sShine = 0.0;
	[unroll] for (int ax = 0; ax < 2; ++ax)
	{
		float wA = ax == 0 ? pw.x : pw.y;
		float2 pA = ax == 0 ? pX : pY;
		float2 dA = ax == 0 ? pXx : pYx, dB = ax == 0 ? pXy : pYy;
		float fA = max(min(length(dA), length(dB)), 0.2 * max(length(dA), length(dB)));
		float onA = wA > 0.03 ? DetailLayer : 0.0; // the plane that hardly counts costs nothing
		FDK fk; float2 k1, k2;
		float3 r1 = fk.SampleD(DetailAlb, DetailAlbSampler, DetailNrm, DetailNrmSampler, sl1, pA, nearM, fA, Depth, onA, 50.0, 20000.0, k1);
		sRgh += fk.Rgh * wA; sTop += fk.Top * wA; sShine += fk.ShineW * wA;
		float3 r2 = fk.SampleD(DetailAlb, DetailAlbSampler, DetailNrm, DetailNrmSampler, sl1, pA + 0.37, farM, fA, Depth, onA, 1200.0, 200000.0, k2);
		rat += wA * lerp(dot(r1, W).xxx, r1, 0.6) * lerp(1.0, dot(r2, W), 0.7);
		float2 kA = k1 + 0.6 * k2;
		tilt += wA * (ax == 0 ? float3(0.0, kA.x, kA.y) : float3(kA.x, 0.0, kA.y));
	}
	// The photograph's colour here, 16 m wide, treated as the flat ground's is above (casts, glare).
	float3 tone = classColor;
	if (Cell.z > 0.5)
	{
		tone = Texture2DSampleLevel(Aerial, AerialSampler, (Cell.xy + uv) * aq, clamp(log2(16.0 / photoPx), 0.0, 8.0)).rgb * AerialGain;
		tone = lerp(tone, dot(tone, W) * float3(1.03, 1.0, 0.95), saturate((tone.b - tone.r) * 25.0) * 0.9);
	}
	float tL = max(dot(tone, W), 1e-4);
	float tT = clamp(tL < 0.16 ? tL : 0.16 + (tL - 0.16) * 0.4, 0.06, 0.30); // a cliff's own shadow is light, not colour
	tone *= tT / tL;
	// Rock and earth are not green: there the photograph's plants give their brightness and little of their hue.
	float greenT = saturate((tone.g - max(tone.r, tone.b)) / tT * 6.0) * (1.0 - saturate(plant * 2.0));
	tone = lerp(tone, tT * lerp(float3(1.04, 1.0, 0.90), float3(1.18, 0.98, 0.72), 1.0 - rockW), 0.85 * greenT);
	// Beds run level across a rock face; plain mottling elsewhere.
	FEB be;
	float bpx = max(max(length(pXx), length(pXy)), 1e-4);
	float across = pw.x > pw.y ? m.y : m.x;
	float bed = be.N(float2(z + 0.35 * rag, 0.05 * across), 0.9, 91.0, bpx) + 0.6 * be.N(float2(z + 0.2 * rag, 0.08 * across), 0.31, 92.0, bpx);
	float3 face = tone * rat * (1.0 + 0.35 * bed * rockW) * lerp(0.82, 1.18, saturate(0.5 + rag));
	side *= 1.0 - water;
	baseColor = lerp(baseColor, face, side);
	VN = normalize(lerp(VN, normalize(GN + tilt), side));
	shR = lerp(shR, sRgh, side); shT = lerp(shT, sTop, side); shW = lerp(shW, sShine, side);
	// What the flat layers below still do (straw, the clumps, the albedo cap of turf) is for the plants only.
	float bared = side * (1.0 - saturate(plant * 1.5));
	clumpMul = lerp(clumpMul, 1.0, side);
	pattern = lerp(pattern, 1.0, side);
	cured *= 1.0 - bared; bare += veg * bared; veg *= 1.0 - bared;
}
)HLSL" /* MSVC caps one literal at 16 KB */ R"HLSL(if (SteepOn < 0.5) // the 4.2 faces
{
	float steep = saturate((0.866 - VN.z) / 0.047);   // cos 30 -> cos 35 degrees
	float rocky = saturate((0.819 - VN.z) / 0.112);   // cos 35 -> cos 45 degrees
	[branch] if (steep > 0.0)
	{
		float z = LP.z * 0.01;
		float grain = 1.0;
		float nearW = saturate((6000.0 - Depth) / 1000.0); // the triplanar grain to 50 m, gone by 60 m
		[branch] if (nearW > 0.0)
		{
			float3 an = abs(normalize(VN)); an /= max(an.x + an.y + an.z, 1e-4);
			float Tg = sc.QP(1.9), gm0 = max(dot(GrainMean.rgb, W), 0.001);
			float gx = dot(Texture2DSample(Grain, GrainSampler, float2(m.y, z) / Tg).rgb, W) / gm0;
			float gy = dot(Texture2DSample(Grain, GrainSampler, float2(m.x, z) / Tg).rgb, W) / gm0;
			float gz = dot(Texture2DSample(Grain, GrainSampler, m / Tg).rgb, W) / gm0;
			grain = lerp(1.0, gx * an.x + gy * an.y + gz * an.z, nearW);
		}
		float strata = 0.82 + 0.18 * sc.Hash(float2(floor(z / 0.35), 0.0), 9.0, 0.0);
		// Exposed soil is dark where it rains (humus, iron) and pale only in dry climates.
		float3 soil = lerp(float3(0.095, 0.072, 0.050), float3(0.26, 0.19, 0.13), GrassDry * GrassDry);
		float3 rock = float3(0.20, 0.19, 0.17) * strata;
		// Large-scale mottling (6.5 m and 1.6 m, periods that divide the anchor): a bank is never one tone.
		FGF fm;
		float mot = fm.T(FieldNoise, FieldNoiseSampler, m, dmx, dmy, 1.0 / 6.5, 1664.0, float2(0.13, 0.71)).g * 0.65
			+ fm.T(FieldNoise, FieldNoiseSampler, m, dmx, dmy, 1.0 / 1.6, 1664.0, float2(0.83, 0.29)).a * 0.35;
		float3 face = lerp(soil, rock, rocky) * lerp(1.0, grain, 0.9) * lerp(0.72, 1.25, mot);
		// A scanned rock wall (4.0): cracked and streaked faces where it rains, sandstone where it is dry,
		// lichen on some, at 3.7 m a slice, laid up the face, so a cut reads as stone and not as smooth clay.
		{
			FDK rk; float2 rn;
			float2 rp = abs(VN.x) > abs(VN.y) ? float2(m.y, z) : float2(m.x, z);
			float rsl = GrassDry > 0.6 ? (mot > 0.5 ? 22.0 : 17.0) : (mot > 0.58 ? 30.0 : (mot > 0.48 ? 18.0 : 17.0));
			float3 rr = rk.SampleD(DetailAlb, DetailAlbSampler, DetailNrm, DetailNrmSampler, rsl, rp, 3.7, fpx, Depth, DetailLayer, 50.0, 20000.0, rn);
			face *= lerp(float3(1.0, 1.0, 1.0), rr, lerp(0.5, 1.0, rocky));
			shR = lerp(shR, rk.Rgh, steep); shT = lerp(shT, rk.Top, steep); shW = lerp(shW, rk.ShineW, steep);
		}
		// A vegetated slope stays partly plants until it is steep enough to be rock: grass and
		// weeds hold on in patches (the mottling), bare soil shows between them.
		float bareShare = lerp(saturate(1.0 - 0.75 * veg + (mot - 0.5) * 1.2), 1.0, rocky);
		baseColor = lerp(baseColor, face, steep * bareShare * (1.0 - water));
	}
}
// Terrain texture engine, pass 2: relief you see at 40 m to 3 km. Colour detail blurs away there (a
// pixel covers 0.2-1 m); what makes a real hillside read as textured is light on its shape: shrubs,
// oak crowns and grass clumps stand up and throw shade. The aerial photograph tells where they are:
// on vegetated and bare ground, darker is taller (crowns and shrubs over grass and soil), so the
// photograph's log luminance is a height field, about 1 m of height per e-fold of brightness
// (estimate), and its slope tilts the normal the sun lights. Sampled at the mip the pixel covers,
// so it never aliases; off on water and pavement. Four fetches (about 0.1 ms, estimate).
{
	float tex = 1.0 / max(float(photoW), 1.0);
	float2 tuv = (Cell.xy + uv) * aq;
	float plod = clamp(log2(max(min(length(ddx(m)), length(ddy(m))) / photoPx, 1.0)), clamp(log2(0.5 / photoPx), 0.0, 2.0), 6.0); // crowns, not the skin's every mark
	float ts = tex * exp2(plod); // one texel of that mip
	float hx1 = log(max(dot(Texture2DSampleLevel(Aerial, AerialSampler, tuv + float2(ts, 0.0), plod).rgb, W), 1e-3));
	float hx0 = log(max(dot(Texture2DSampleLevel(Aerial, AerialSampler, tuv - float2(ts, 0.0), plod).rgb, W), 1e-3));
	float hy1 = log(max(dot(Texture2DSampleLevel(Aerial, AerialSampler, tuv + float2(0.0, ts), plod).rgb, W), 1e-3));
	float hy0 = log(max(dot(Texture2DSampleLevel(Aerial, AerialSampler, tuv - float2(0.0, ts), plod).rgb, W), 1e-3));
	float span = 2.0 * photoPx * exp2(plod); // metres between the two taps
	float2 grad = -float2(hx1 - hx0, hy1 - hy0) / span * 1.0; // metres of height per metre (darker is taller)
	grad = clamp(grad, -0.6, 0.6);
	float rw = (1.0 - water) * (1.0 - paved) * (Cell.z > 0.5 ? 1.0 : 0.0) * saturate((300000.0 - Depth) / 100000.0) * (1.0 - side);
	VN = normalize(VN - float3(grad * rw, 0.0));
}
// Bump (4.3, osds.Ground.Bump): within 25 m the sharp ground picture's own fine marks become relief, the way the class
// under them is shaped, never a height from brightness alone. Pavement: only what is darker than the metre around it is
// low (cracks, joints, potholes); paint and the light stay flat. Grass, soil and sand: lighter specks stand up (tufts,
// clods, stones). Millimetres per unit of contrast are estimates. Three fetches.
float bumpR = 0.0;
[branch] if (BumpOn > 0.0 && Cell.z > 1.5 && photoPx < 0.2 && Depth < 2500.0 && water < 0.95)
{
	float2 buv = (Cell.xy + uv) * aq;
	float bt = 1.0 / max(float(photoW), 1.0);
	float bw = max(dot(Texture2DSampleLevel(Aerial, AerialSampler, buv, 3.0).rgb, W), 1e-3); // about a metre round
	float3 bd = float3(dot(Texture2DSampleLevel(Aerial, AerialSampler, buv, 0.0).rgb, W), dot(Texture2DSampleLevel(Aerial, AerialSampler, buv + float2(bt, 0.0), 0.0).rgb, W),
		dot(Texture2DSampleLevel(Aerial, AerialSampler, buv + float2(0.0, bt), 0.0).rgb, W)) / bw - 1.0;
	float3 bh = paved * min(bd, 0.0) * 0.015 + (veg * 0.012 + bare * 0.008 + sand * 0.004) * clamp(bd, -0.5, 0.5);
	float2 bg = clamp(float2(bh.y - bh.x, bh.z - bh.x) / photoPx, -0.5, 0.5);
	// Only while a picture pixel spans several screen pixels both ways (no shimmer), fading out to 25 m.
	float bon = BumpOn * saturate(photoPx / max(max(length(dmx), length(dmy)), 1e-4) - 1.0) * saturate((2500.0 - Depth) / 800.0) * (1.0 - water) * (1.0 - side);
	VN = normalize(VN - float3(bg * bon, 0.0));
	bumpR = 0.1 * saturate(-bd.x * 4.0) * paved * bon; // the crack holds dust: rougher
}
// Winter dormancy (Dormant, OsdsClimate::DormantShare): anything green, from the class colour or
// from a summer photograph, turns straw: the same hue as DormantGrassTint (1.2, 0.98, 0.66) at
// 1.6x the photograph's luminance, capped at 0.16 (green grass reflects about 0.07 of visible
// light, dry 0.1-0.25: estimates, USGS Spectral Library). Greenness is 1 where green leads red
// and blue by a quarter of the luminance (estimate). Straw is not green, so the class colour
// the CPU already turned (TintGrass) is not turned twice.
{
	float Lg = max(dot(baseColor, W), 1e-4);
	float greenness = saturate((baseColor.g - baseColor.r) / Lg * 4.0) * saturate((baseColor.g - baseColor.b) / Lg * 4.0);
	float3 straw = float3(1.2, 0.98, 0.66) * min(Lg * 1.6, 0.16);
	baseColor = lerp(baseColor, straw, greenness * Dormant * (1.0 - water) * (1.0 - turf));
}
// Wild cured grass, after the grass field and the detail kit have shaded it: their variation stays as
// tone, the hue is straw's and the luminance at most 0.17 (dry grass 0.1-0.25, USGS; the 0.17 is an
// estimate: brighter read white in sun at Laguna Seca).
{
	float Lc = max(dot(baseColor, W), 1e-4);
	float3 strawHue = curedStraw / max(dot(curedStraw, W), 1e-4);
	baseColor = lerp(baseColor, strawHue * min(Lc, 0.17), saturate(cured * 1.1) * (1.0 - water));
}
// Albedo limits (docs/team/research/realtime-context.md, item 4): lawns and meadows keep a
// grass albedo (luminance 0.18 at most) and a natural saturation (0.55 at most), so a field
// never turns neon; the photograph's tone and the class colour keep their hue.
{
	float Lb = max(dot(baseColor, W), 1e-4);
	float mx = max(baseColor.r, max(baseColor.g, baseColor.b)), mn = min(baseColor.r, min(baseColor.g, baseColor.b));
	float sat = (mx - mn) / max(mx, 1e-4);
	float sMax = lerp(1.0, 0.55, veg);
	// The exact pull toward grey that leaves saturation sMax (c' = L + k (c - L)).
	float den = (mx - mn) - sMax * (mx - Lb);
	baseColor = Lb + (baseColor - Lb) * (sat > sMax && den > 1e-5 ? saturate(sMax * Lb / den) : 1.0);
	// The cap is a green canopy's: cured and dry grass reflect more, about 0.25-0.35 in the visible
	// (estimate, USGS Spectral Library dry grass), so a dry field may sit higher (3.2 item 2).
	float vegCap = lerp(0.18, 0.30, saturate(max(GrassDry, cured / max(veg, 1e-3))));
	// The cap is for the ground's mean: taken after the pattern it cut every lit blade to one flat green (4.0).
	baseColor *= min(1.0, lerp(0.8, vegCap, veg) * clamp(pattern, 0.4, 1.8) / Lb);
}
// The clumps go on after the albedo cap: a pale dry hill sits at the cap, and a cap applied after them
// flattened their lit half and with it the whole pattern (seen 2026-12-12, Laguna Seca bank).
baseColor *= clumpMul;
// The ground recipe (OsdsGroundRecipe, lab/look/tile-projector.md; RecipeOn 0 without one): one texel
// per 0.54 m, built on the tile worker from what the tile placed. R wear (grass trodden thin beside paths
// and in patches), G grime (wall bases, kerbs), B litter (the ring under a palm), A edge (near a cover
// boundary, where the cover frays). Noise breaks each one up below the texel. Colours and weights are
// estimates, tuned on the Ocean Drive park against the owner's targets.
if (RecipeOn > 0.5)
{
	float4 rec = saturate(Texture2DSample(Recipe, RecipeSampler, uv));
	rec.rgb = pow(rec.rgb, 1.0 / 2.2); // stored sRGB as the mask; alpha is linear
	FEB rb; float rpx = max(fpx, 1e-4);
	float n1 = rb.N(m, 1.7, 61.0, rpx), n2 = rb.N(m, 0.45, 62.0, rpx);
	float wear = saturate(rec.r + rec.a * saturate(0.35 + n1) * 0.6);
	wear = saturate((wear - 0.25 + 0.45 * n1 + 0.25 * n2) * 1.8) * saturate(veg * 1.4) * (1.0 - saturate(paved * 2.0)) * (1.0 - water); // the path itself stays paving
	float3 trod = float3(0.115, 0.095, 0.068) * lerp(float3(1.0, 1.0, 1.0), p1, 0.5);
	baseColor = lerp(baseColor, trod, wear * RecipeGain * 0.85);
	float lit = saturate((rec.b - 0.3 + 0.55 * n2 + 0.35 * n1) * 1.6) * (1.0 - water) * (1.0 - saturate(paved * 2.0)); // ragged, not a disc
	float3 litterCol = float3(0.105, 0.080, 0.050) * lerp(0.75, 1.25, saturate(0.5 + n2 * 1.5));
	baseColor = lerp(baseColor, litterCol, lit * RecipeGain * 0.8);
	float grime = saturate(rec.g * (0.6 + 0.8 * n1));
	baseColor *= 1.0 - 0.38 * grime * RecipeGain;
}
// Inland water seen from a car reads dark, not teal: open water reflects about 6 % of sunlight (the
// usual albedo figure for lakes, estimate here), and a pond in dry country is olive-brown with sediment
// and algae (estimate). The teal stood out as bright pools beside Laguna Seca (2026-12-05).
baseColor = lerp(baseColor, float3(0.028, 0.045, 0.040), water);
// The bed: brown silt, sandier where the place's own ground is sand, in soft patches with darker weed and litter.
// Dry colours: the wet rule further down takes them to about 0.08 for mud and 0.2 for sand (estimates).
if (shoreWet > 0.001) // dry ground's alpha of 1 can come out a hair under it
{
	FEB bb; float bpx = max(fpx, 1e-4);
	float patch = bb.N(m, 4.3, 81.0, bpx) + 0.5 * bb.N(m, 0.9, 82.0, bpx);
	float3 silt = lerp(float3(0.145, 0.120, 0.078), float3(0.36, 0.31, 0.215), saturate(BedSand + mask.g));
	silt *= clamp(1.0 + 0.9 * patch, 0.45, 1.5) * lerp(1.0, p1, 0.4);
	baseColor = lerp(baseColor, silt, saturate(bed * 1.6 + 0.8 * saturate(shoreWet - 0.75 + patch) * step(0.001, shoreWet)) );
}
)HLSL" /* MSVC caps one literal at 16 KB */ R"HLSL(// Transitions (ADR 0008, docs/transitions.md): where a road meets the ground the road's material spills onto it.
// UV0 = (metres beyond the road's built edge, blend width), UV1 = (raggedness, fade), UV2 = (spill reach, 1 where a
// Transition reaches this vertex), VC.rgb the spill's gravel, soil and turf shares (turf is the ground's own cover:
// it paints nothing). The edge of the spill is broken by world-anchored noise (the asphalt's field, #129), so no
// line is straight and both Tiles of a Seam draw the same one (ADR 0005). The colours, wavelengths and weights
// below are (estimate); the widths, reach and shares come from the Transition row.
float spillCover = 0.0;
if (TransitionBlend > 0.5 && UV2.y > 0.001) // UV2.y interpolates 0..1: not a hard gate, the distance (UV0.x, 99 where no road reaches) ends the spill
{
	FEB eb;
	float tpx = max(fpx, 1e-4); // fpx is taken outside every branch above (derivatives need uniform control flow)
	float wob = eb.N(m, 3.1, 51.0, tpx) + 0.6 * eb.N(m, 0.9, 52.0, tpx) + 0.35 * eb.N(m, 0.27, 53.0, tpx);
	float clump = eb.N(m, 1.3, 54.0, tpx) + 0.5 * eb.N(m, 0.35, 55.0, tpx);
	float dd = UV0.x - UV1.x * 2.0 * wob;
	float s = 1.0 - smoothstep(UV0.y, UV0.y + max(UV1.y, 0.05), dd);
	s *= 1.0 - smoothstep(0.7 * UV2.x, UV2.x, UV0.x);
	float painted = saturate(VC.r + VC.g);
	float3 gravelCol = float3(0.26, 0.23, 0.19) * lerp(1.0, p1, 0.5);
	float3 soilCol = palette.Mix(0.0, 0.0, 0.0, 1.0, TintGrass.rgb, TintSoil.rgb, TintSand.rgb, TintPaved.rgb) * lerp(1.0, p1, 0.35);
	float3 spillCol = (gravelCol * VC.r + soilCol * VC.g) / max(VC.r + VC.g, 1e-3);
	// Patchy, not a uniform dusting: it breaks into clumps and thins outward.
	spillCover = s * painted * saturate(0.75 + 1.3 * clump) * (1.0 - water);
	baseColor = lerp(baseColor, spillCol, spillCover);
}
// Snow lying now (MODIS snow cover, set per tile by AOsdsRegionalTerrain): settled snow
// over the ground, thinner where grass and shrubs poke through.
baseColor = lerp(baseColor, float3(0.80, 0.83, 0.86), SnowCover * (1.0 - water) * (1.0 - 0.35 * veg));
Roughness = lerp(lerp(lerp(0.9, 0.97, veg), 0.86, sand), 0.08, water);
Roughness = lerp(Roughness, 0.95, spillCover * saturate(VC.r * 2.0));
Roughness = saturate(Roughness + bumpR);
Roughness = lerp(Roughness, 0.92, saturate((0.866 - VN.z) / 0.047) * (1.0 - water));
// Grazing sheen (AsphaltCode): grass 0.35 as before; bare soil 0.18 and paving 0.15 are porous (F90 0.72 and 0.6),
// sand 0.3, water 0.25 (F0 0.02), settled snow 0.5 (estimates).
Spec = lerp(lerp(lerp(lerp(0.18, 0.35, veg), 0.3, sand), 0.15, paved), 0.25, water);
// Not everything answers light the same (4.1). Close up, each scan brings its own shine: a pebble's smooth
// top, a waxy blade and the matte earth between them are different surfaces inside one patch of ground.
// The hollows are filled with fines and shade each other, so they lose most of their glint.
// ShineOn 0 (-OsdsNoSurfaceShine) is the one-roughness ground of 4.0, for before and after.
{
	float sw = shW * ShineOn * (1.0 - water) * (1.0 - saturate(SnowCover)) * (1.0 - spillCover) * (1.0 - saturate(paved * 2.0));
	float dry = saturate(cured + GrassDry * veg);
	// Dead straw has lost its wax and dusty ground its polish: duller than the green blade (estimate).
	Roughness = lerp(Roughness, clamp(shR + 0.12 * dry, 0.45, 0.97), sw);
	// Smooth spots glint, hollows and loose earth do not. Bare earth stays the dullest thing in the view.
	float glint = lerp(0.3, 1.5, smoothstep(0.25, 0.75, shT)) * lerp(1.5, 0.6, saturate((Roughness - 0.6) / 0.35));
	Spec = lerp(Spec, clamp(Spec * glint, 0.04, 0.5), sw);
	// Rain reaches the ground beside the road too. Earth drinks it and turns dark and slick, grass only beads,
	// sand stays dull (data/knowledge/materials.json: wet albedo 0.5 soil, 0.7 turf; wet roughness 0.35-0.4,
	// all estimates); water stands in the hollows of bare earth once it is soaked.
	// So does the edge of a lake or the sea: a dark band, ragged, that dries out over 2 or 3 m.
	float damp = max(saturate(Wet * 2.0), smoothstep(0.15, 0.8, shoreWet)) * ShineOn * (1.0 - water) * (1.0 - saturate(SnowCover));
	if (damp > 0.0)
	{
		float soak = lerp(lerp(0.55, 0.75, veg), 0.6, paved);
		baseColor *= lerp(1.0, soak, damp);
		Roughness = lerp(Roughness, min(Roughness, lerp(lerp(0.42, 0.5, veg), 0.3, paved)), damp);
		Spec = lerp(Spec, 0.4, damp);
		FEB wb; float wpx = max(fpx, 1e-4);
		float hollow = wb.N(m, 2.6, 71.0, wpx) + 0.5 * wb.N(m, 0.7, 72.0, wpx) + 0.3 * (0.5 - shT) * shW;
		float pool = saturate((Wet - 0.5) * 2.0) * smoothstep(0.16, 0.26, hollow) * saturate(bare * 1.5) * saturate((VN.z - 0.97) / 0.02);
		baseColor *= lerp(1.0, 0.7, pool);
		Roughness = lerp(Roughness, 0.06, pool);
		Spec = lerp(Spec, 0.25, pool);
		VN = normalize(lerp(VN, float3(0.0, 0.0, 1.0), pool));
	}
}
Spec = lerp(Spec, 0.5, SnowCover * (1.0 - water));
Nrm = normalize(VN);
// The id view's ground class (osds.Look.IdView): 1 grass, 2 cured grass, 3 bare soil, 4 sand, 5 paved, 6 water.
IdClass = water > 0.5 ? 6.0 : (veg >= max(bare, max(sand, paved)) ? (cured > 0.5 * veg ? 2.0 : 1.0)
	: (paved >= max(bare, sand) ? 5.0 : (sand >= bare ? 4.0 : 3.0)));
return max(baseColor, 0.0);
)HLSL");

		// Broken pavement edges (#129): value noise of world metres, wrapped at the texture anchor's period so
		// both Tiles of a Seam draw the same line.
		const TCHAR* EdgeNoiseCode = TEXT(R"HLSL(
struct FEB
{
	// -0.5..0.5 on a lattice of about wl metres; faded to 0 where a pixel (px metres) cannot hold it.
	float N(float2 m, float wl, float salt, float px)
	{
		FSC sc;
		float n = round(sc.P() / wl);
		float2 q = m * (n / sc.P());
		float2 i = floor(q), f = frac(q);
		f = f * f * (3.0 - 2.0 * f);
		float v = lerp(lerp(sc.Hash(i, salt, n), sc.Hash(i + float2(1.0, 0.0), salt, n), f.x),
			lerp(sc.Hash(i + float2(0.0, 1.0), salt, n), sc.Hash(i + float2(1.0, 1.0), salt, n), f.x), f.y);
		return (v - 0.5) * (1.0 - smoothstep(0.35 * wl, 0.8 * wl, px));
	}
};
)HLSL");
		const TCHAR* AsphaltCode = TEXT(R"HLSL(
const float3 W = float3(0.2126, 0.7152, 0.0722);
FSC sc; // SeamCode
float2 m = LP.xy * 0.01 + Anchor.xy;
float meanL = max(dot(AsphaltMean.rgb, W), 0.001);
float2 uv = m / sc.QP(2.6);
float a = dot(Texture2DSample(Asphalt, AsphaltSampler, uv).rgb, W) / meanL;
float ax = dot(Texture2DSample(Asphalt, AsphaltSampler, uv + float2(0.0012, 0.0)).rgb, W) / meanL;
float ay = dot(Texture2DSample(Asphalt, AsphaltSampler, uv + float2(0.0, 0.0012)).rgb, W) / meanL;
float macro = dot(Texture2DSample(Asphalt, AsphaltSampler, m / sc.QP(23.0) + 0.41).rgb, W) / meanL;
float macro2 = dot(Texture2DSample(Asphalt, AsphaltSampler, m / sc.QP(61.0) + 0.77).rgb, W) / meanL;
float macroW = 0.30, macro2W = 0.25;
// The road's broad tone (osds.World.RoadTone). macro and macro2 blow the aggregate photograph up 9 and 23 times, so
// its centimetre stones became white blotches 0.1-0.5 m wide on every road (measured offline: those two layers alone
// reach 2.0 and 1.7 times the mean, the painted wear 1.2). With RoadTone they are soft fields of the same spread,
// so the rules below that read them keep their thresholds, and they move the colour by about 4 % (estimate).
if (RoadTone > 0.0)
{
	FEB tn;
	float tpx = max(length(fwidth(m)), 1e-4);
	float soft = 1.0 + 0.9 * (tn.N(m, 17.0, 81.0, tpx) + 0.5 * tn.N(m, 5.3, 82.0, tpx));
	float soft2 = 1.0 + 1.1 * (tn.N(m, 47.0, 83.0, tpx) + 0.4 * tn.N(m, 13.0, 84.0, tpx));
	macro = lerp(macro, soft, RoadTone);
	macro2 = lerp(macro2, soft2, RoadTone);
	macroW = lerp(macroW, 0.14, RoadTone); macro2W = lerp(macro2W, 0.12, RoadTone);
}
float v = lerp(1.0, macro, macroW) * lerp(1.0, macro2, macro2W);
float fine = lerp(1.0, a, 0.45);
// Pavement age by stretch (graphics review 2026-12-05): fresh asphalt is near black, albedo 0.04-0.07, and greys
// to 0.10-0.14 as the binder oxidises and the aggregate shows (Pomerantz et al., LBNL cool pavements; estimate for
// the split). A field a few hundred metres across picks each stretch's age, weighted toward aged roads.
// Read at a coarse mip so a stretch keeps one age for a hundred metres or more (full detail drew 10-20 m blotches,
// 2026-12-05 Big Sur A/B).
float macro3 = dot(Texture2DSampleLevel(Asphalt, AsphaltSampler, m / sc.QP(1597.0) + 0.13, 6.0).rgb, W) / meanL;
float paveAge = smoothstep(0.9, 1.06, macro3);
// Road Memory (World/OsdsRoadMemory.h): where the US government has surveyed this road, its real age, cracks and
// traffic replace the guess (R age, G cracks, B traffic, A surveyed); the field above still varies it a little.
float4 mem = Texture2DSampleLevel(RoadMem, RoadMemSampler, LP.xy / TileSizeCm, 0.0);
float known = saturate(mem.a * RoadMemOn);
mem.rgb = pow(saturate(mem.rgb / max(mem.a, 0.01)), 1.0 / 2.2);
paveAge = lerp(paveAge, saturate(mem.r + 0.25 * (paveAge - 0.5)), known);
float3 col = Tint.rgb * (lerp(0.055, 0.125, paveAge) / 0.085) * fine * v;
)HLSL") TEXT(R"HLSL(
// A concrete pavement (vertex alpha 0.85, read from the aerial photograph; generative-realism loop 3;
// VC.g stays the graded gravel shoulder): aged
// portland-cement concrete, albedo about 0.25-0.35 (Pomerantz et al., LBNL; estimate for the
// mix), lighter and greyer than asphalt, with transverse contraction joints every 4.5 m (AASHTO
// jointed plain concrete pavement spacing, 4-6 m), dark sealed lines a centimetre wide.
{
	float3 pcc = float3(0.30, 0.295, 0.275) * lerp(1.0, a, 0.22) * lerp(1.0, macro, 0.67 * macroW) * lerp(1.0, macro2, 0.6 * macro2W);
	float joint = 0.0;
	const float pccRoad = (VA > 0.8 && VA < 0.9) ? 1.0 : 0.0;
	if (pccRoad > 0.5)
	{
		// Joints across the road: the world grid's nearer axis to the road (the ribbon's own
		// station is not in the material), drawn as a filtered line so it neither shimmers nor vanishes.
		// The across-road direction is the gradient of UV0.x (metres to the edge) in world metres; the
		// joints run along it. Its sign flips at the crown, which mirrors nothing: the joints sit at
		// whole multiples of 4.5 m either way.
		float2 jmx = ddx(m), jmy = ddy(m);
		float2 jdd = float2(ddx(UV0.x), ddy(UV0.x));
		float jdet = jmx.x * jmy.y - jmx.y * jmy.x;
		float2 acrossDir = float2(jdd.x * jmy.y - jdd.y * jmx.y, jdd.y * jmx.x - jdd.x * jmx.x) * (abs(jdet) > 1e-12 ? 1.0 / jdet : 0.0);
		acrossDir = length(acrossDir) > 1e-4 ? normalize(acrossDir) : float2(1.0, 0.0);
		float along = dot(m, float2(-acrossDir.y, acrossDir.x));
		float jw = max(fwidth(along), 1e-4);
		float jd = abs(frac(along / 4.5 + 0.5) - 0.5) * 4.5;
		joint = saturate(1.0 - jd / max(0.012, jw)) * (1.0 - smoothstep(0.05, 0.25, jw));
	}
	col = lerp(col, pcc * lerp(1.0, 0.55, joint), pccRoad);
}
)HLSL") TEXT(R"HLSL(
float3 gravel = float3(0.26, 0.23, 0.19) * lerp(1.0, a, 1.0);
// Broken edges (#129; UV0 = metres out from the ribbon's edge and the paved width beyond it, UV1 =
// amplitude and gravel shoulder). The pavement ends on a ragged line about the true edge: slow wander
// (seen far off), bites and crumbs (seen close). All lengths are (estimate).
float grav = VA < 0.75 ? 0.0 : VC.r;   // on a race track R carries the marbles (below)
float amp = UV1.x * EdgeBreak;
float soil = 0.0, ravel = 0.0, dust = 0.0;
float2 lip = 0.0;
float verge = 0.0;
Cut = 1.0;
float px = max(length(fwidth(m)), 1e-4);
// The way out across the edge, in world metres (the gradient of UV0.x), for the rounded lip.
float2 mx = ddx(m), my = ddy(m);
float2 dd = float2(ddx(UV0.x), ddy(UV0.x));
float det = mx.x * my.y - mx.y * my.x;
float2 outward = float2(dd.x * my.y - dd.y * mx.y, dd.y * mx.x - dd.x * my.x) * (abs(det) > 1e-12 ? 1.0 / det : 0.0);
outward /= max(length(outward), 1e-4);
if (amp > 0.001 && UV0.x > -1.6)
{
	FEB eb;
	float d = UV0.x, wide = UV0.y;
	float aa = max(0.7 * px, 0.006);
	float wob = eb.N(m, 6.5, 31.0, px) + 0.8 * eb.N(m, 1.7, 32.0, px) + 0.6 * eb.N(m, 0.45, 33.0, px) + 0.3 * eb.N(m, 0.11, 34.0, px);
	// Broken-off chunks, a few per ten metres.
	float bite = saturate((eb.N(m, 0.9, 35.0, px) + 0.6 * eb.N(m, 0.3, 36.0, px) - 0.22) * 4.0);
	float e = amp * max(0.4 + 2.2 * wob - 1.6 * bite, -1.5);
	float chip = eb.N(m, 0.07, 37.0, px);
	float past = smoothstep(-aa, aa, d - e - chip * 0.07);
	// UV1.y: a paved road's gravel shoulder; the shader moves where its gravel begins.
	if (UV1.y > 0.5) grav = past;
	else if (wide >= 0.3 && VC.r < 0.5) grav = 0.75 * past; // a town street's verge: gravel and dirt past the edge
	// Loose crumbs of the broken pavement lie just beyond it.
	float crumb = past * saturate((eb.N(m, 0.09, 45.0, px) - 0.22) * 8.0) * saturate(1.0 - (d - e) / 0.18);
	if (UV1.y > 0.5) grav *= 1.0 - crumb;
	// Worn material, not a cut line: the pavement's lip is rounded, rolling down over its last 5 cm.
	float roll = saturate(1.0 - abs(d - e + 0.02) / 0.05) * (1.0 - smoothstep(0.015, 0.06, px));
	if (wide >= 0.3) lip = outward * 0.7 * roll;
	// The pavement's last centimetres ravel; grit and dust lie along the inside of it.
	ravel = (1.0 - past) * saturate(1.0 - (e - d) / 0.07) * saturate(0.6 + 2.0 * chip);
	float blot = eb.N(m, 2.3, 38.0, px) + 0.5 * eb.N(m, 0.35, 39.0, px);
	dust = (1.0 - past) * saturate(1.0 - (e - d) / (0.25 + amp * 2.0)) * saturate(0.45 + 1.4 * blot);
	// An unpaved road has no pavement to end: only its outer edge is worn.
	if (VC.r > 0.5 && UV1.y < 0.5) { ravel = 0.0; dust = 0.0; lip = 0.0; }
	if (wide < 0.3)
	{
		// Against a gutter: dirt washed to the kerb line.
		dust = saturate((d + (0.10 + 0.35 * blot) * amp / 0.22) / 0.10) * saturate(0.6 + blot);
		ravel = 0.0;
	}
	else
	{
		// The paved strip's own outer edge: grass and soil creep over it, so the ground shows through
		// ragged (Cut); the last decimetres before it are soiled.
		float outer = eb.N(m, 4.1, 41.0, px) + 0.9 * eb.N(m, 1.1, 42.0, px) + 0.7 * eb.N(m, 0.28, 43.0, px) + 0.4 * eb.N(m, 0.08, 44.0, px);
		// Only a shallow bite of the mesh itself (at most 12 cm): where the ground still lies lower than the
		// road (#128), a deeper cut or a hole would show as a black gap.
		float depth = min(amp * 0.5 * max(1.0 + 2.2 * outer, 0.0), 0.12);
		float limit = wide - depth;
		Cut = d < limit ? 1.0 : 0.0;
		// Grass and soil creep over the last decimetres in ragged tongues and tufts, in the colour of the
		// ground cover there (the verge blend below), so what creeps follows the place.
		float tuft = eb.N(m, 0.55, 46.0, px) + 0.7 * eb.N(m, 0.13, 47.0, px);
		float reach = 0.3 + amp * 1.5 * max(0.8 + 1.8 * outer, 0.0);
		verge = 0.75 * max(smoothstep(-0.22, 0.18, d - (limit - reach) + 0.3 * tuft),
			0.8 * smoothstep(0.24, 0.5, tuft) * step(limit - reach - 0.35, d) * step(e + 0.05, d));
		soil *= saturate(d / 0.2);
		verge *= saturate(d / 0.2);
		// The paved strip's outer lip rounds off into the ground.
		lip = max(saturate(1.0 - (limit - d) / 0.07), 0.0) * (1.0 - smoothstep(0.015, 0.06, px)) * outward * 0.8 + lip;
		soil = saturate(1.0 - (limit - d) / 0.3) * saturate(0.75 + blot);
		// A graded shoulder (wider than the flat strip) bends down at 1.2 m: patches of soil and a rough surface
		// lie across the bend, so its crease does not read as a ruled line.
		if (wide > 1.5)
		{
			float bend = eb.N(m, 3.1, 48.0, px) + 0.7 * eb.N(m, 0.6, 49.0, px) + 0.4 * eb.N(m, 0.15, 50.0, px);
			float across = saturate(1.0 - abs(d - 1.2 - 0.6 * bend) / 0.45);
			soil = max(soil, 0.7 * across * saturate(0.35 + 1.8 * bend));
			lip += float2(eb.N(m, 0.4, 56.0, px), eb.N(m, 0.4, 57.0, px)) * 0.5 * saturate(1.0 - abs(d - 1.2) / 0.35);
		}
	}
}
col = lerp(col, gravel, grav);
col *= lerp(1.0, 0.7, ravel);
col = lerp(col, float3(0.20, 0.16, 0.11) * lerp(1.0, a, 0.8), saturate(0.55 * dust + 0.8 * soil));
// Dry asphalt about 0.78-0.86 (graphics review: 0.8-0.9 read as chalk at grazing angles; 0.66 read wet; the Owner
// 2026-12-13 at 0.7: "the road shouldn't reflect at all"; measured asphalt BRDFs show no strong specular peak,
// Meister 2000, EGO goniometer; the value is an estimate between the two).
Roughness = saturate(0.78 + 0.08 * (1.0 - a) + 0.1 * grav + 0.18 * max(dust, soil));
)HLSL") TEXT(R"HLSL(
// A race track (OsdsTileBuilder: alpha 0.5 racing asphalt, 0.25 concrete, 1 a road; B the rubbered-in groove). Racing
// asphalt is a dense, even mix of hard aggregate, resurfaced every few years: darker, coarser in the
// close-up grain, without the patched cracks of a public road. Concrete tracks (Bristol, Dover) are
// light grey slabs. The groove is laid down by tyre rubber: darker and a little glossier.
float track = VA < 0.75 ? 1.0 : 0.0;
float concreteTrack = VA < 0.375 ? 1.0 : 0.0;
col = lerp(col, Tint.rgb * lerp(1.0, a, 0.6) * lerp(1.0, macro, 0.12) * 0.86, track * (1.0 - concreteTrack));
col = lerp(col, float3(0.29, 0.285, 0.265) * lerp(1.0, a, 0.25) * lerp(1.0, macro, 0.18), concreteTrack); // aged concrete 0.26-0.30 (estimate)
// The groove (OsdsTrackGrip, the rubber the tyres feel): G the offset from the racing line (+-32 m over 0-1), B the
// rubber along the lap; the groove is a bell 1.2 m wide (one sigma, OsdsTrackRubber::AcrossSigmaM) about the line,
// and TrackRubber the session's rubber (green after rain, full after a weekend's laps). G 0: B as it is (pit lanes).
float lineOff = (VC.g - 0.5) * 64.0;
float grooveBell = exp(-0.5 * (lineOff / 1.2) * (lineOff / 1.2)) * (0.55 + 0.45 * sc.Hash(floor(m * 3.0), 31.0, 0.0));
float groove = track * (VC.g > 0.004 ? VC.b * grooveBell * saturate(TrackRubber) : VC.b);
col *= lerp(1.0, lerp(0.62, 0.45, concreteTrack), groove);
Roughness = lerp(Roughness, lerp(0.74, 0.8, concreteTrack), track);
Roughness = lerp(Roughness, 0.66, groove);
)HLSL") TEXT(R"HLSL(
// Marbles: rubber crumbs and grit thrown off the line at a corner's exit (R on a track ribbon, at most 0.45): a dark,
// matt scatter of pellets a few millimetres across, seen as a speckled band (sizes and cover are estimates).
float marbles = track * saturate(VC.r / 0.45) * saturate(TrackRubber);
float pellets = smoothstep(0.55, 0.8, sc.Hash(floor(m * 90.0), 32.0, 0.0)) * 0.7 + 0.3 * sc.Hash(floor(m * 12.0), 33.0, 0.0);
col *= 1.0 - 0.55 * marbles * pellets;
Roughness = lerp(Roughness, 0.92, marbles);
// Grazing sheen (the Owner 2026-12-14: "the roads seem to be reflecting light"). Asphalt is a porous mix: the
// stone tops carry the light and the voids between them (macrotexture 0.5-1.5 mm deep) shadow and mask each other
// at a low angle, so a real road keeps no strong specular peak toward the sun (Meister 2000, EGO goniometer).
// One GGX lobe over a flat micro-normal cannot see the voids: at 75-85 deg from the normal its Fresnel climbs to
// 0.3-0.6 and the road ahead turned whiter than the sky (Ankeny pre-flight, 2026-12-14: road 214/255, sky 185).
// UE reads a Specular under 0.4 (F0 under 0.02) as occlusion: F90 = 50 * F0. So the dry road's Specular is the
// share of the surface that can still reflect at a grazing angle: fresh binder 0.2 (F90 0.8), aged and open
// 0.12 (F90 0.48), loose gravel 0.1, soil 0.15 (estimates). Water fills the voids, so the wet rule below takes it
// back to 0.5 and standing water to 0.25. The same rule is in the concrete, paint and ground materials.
float tyrePolish = 0.0;
float specDry = lerp(0.2, 0.12, paveAge);
specDry = lerp(specDry, 0.18, (VA > 0.8 && VA < 0.9) ? 1.0 : 0.0);   // broom-finished concrete pavement
specDry = lerp(specDry, lerp(0.16, 0.18, concreteTrack), track);    // dense racing asphalt, track concrete
specDry = lerp(specDry, 0.3, groove);                                // the rubbered-in groove fills the voids
specDry = lerp(specDry, 0.1, marbles);                               // loose marbles are matt
specDry = lerp(specDry, 0.1, grav);
specDry = lerp(specDry, 0.15, saturate(max(dust, soil)));
)HLSL") TEXT(R"HLSL(
// Lane wear (the Owner 2026-12-13: the roads are "too perfect"). Traffic wears every lane in two
// wheel paths and drips oil down its middle; nothing is placed by hand. UV2 is the carriageway's
// across coordinate (x 0..1 edge to edge, y the half width in metres, OsdsTileBuilder #159). Lanes are
// 3.65 m (FHWA 12 ft standard) counted out from the centre line; wheel paths sit 0.85 m either side of
// a lane's centre (a car's track about 1.55 m, Miata NB 1.41 to C8 1.69 m) and about 0.7 m wide with
// the drivers' wander (estimate). On an aged, grey road the paths are darker (rubber and the oxidised
// skin worn off) and smoother; on a fresh, black one the binder wears off the stone tops and they are
// a little lighter (estimates from road photographs). Wider roads carry more traffic and wear more.
{
	float halfW = UV2.y;
	if (halfW > 1.5 && track < 0.5)
	{
		float xr = abs(UV2.x - 0.5) * 2.0 * halfW;                 // metres from the centre line
		float lanesPerSide = max(1.0, round(halfW / 3.65));
		float laneW = halfW / lanesPerSide;
		float xin = (frac(xr / laneW) - 0.5) * laneW;               // metres from this lane's centre
		float wobble = clamp((macro2 - 1.0) / 0.1, -1.0, 1.0);               // the paths wander a little along the road
		float wp = exp(-pow((abs(xin + 0.1 * wobble) - 0.85) / 0.36, 2.0));
		float oil = exp(-pow((xin - 0.05 * wobble) / 0.32, 2.0)) * saturate(0.4 + 0.9 * (macro - 0.9));
		float traffic = lerp(lerp(0.45, 1.0, saturate((halfW - 3.0) / 8.0)), lerp(0.12, 1.35, saturate(mem.b)), known);
		float pcc = (VA > 0.8 && VA < 0.9) ? 1.0 : 0.0;
		float wpTone = lerp(lerp(1.07, 0.84, paveAge), 0.86, pcc);  // fresh black: lighter; aged or concrete: darker
		// Scuffed shoulders of the wheel paths. Reuse the aggregate and broad wear
		// fields so the paired marks break up without another sample (art estimates).
		float scuff = saturate(0.52 + 0.55 * (macro2 - 1.0) + 0.32 * (1.0 - a));
		float wear = saturate(wp * traffic * (0.78 + 0.85 * scuff));
		col *= lerp(1.0, wpTone - 0.05 * paveAge, wear);
		col *= lerp(1.0, lerp(0.86, 0.8, pcc), oil * traffic * (1.0 - grav));
		// Tyres polish the stone tops (fine texture) but leave the voids between them, so a wheel path is a little
		// smoother than the lane and no more open to a grazing sun: a dry road keeps no strong peak toward it (Meister
		// 2000, above). At 0.10 smoother and a Specular of 0.22 (F90 0.88 against 0.48) the paths ahead came back two to
		// four times as bright as the lane and near the paint (Michigan Avenue, 2026-12-22). Now 0.03 smoother with the
		// lane's own Specular: 0.9 to 1.25 times the lane and a quarter of the paint for a sun 8 to 35 degrees high (one
		// GGX lobe worked by hand; 0.03 is an estimate). tyrePolish itself still thins the water film below.
		tyrePolish = wear * (1.0 - saturate(max(grav, max(dust, soil))));
		Roughness = clamp(Roughness - 0.03 * tyrePolish + 0.035 * clamp(1.0 - macro, -1.0, 1.0), 0.60, 1.0);
	}
	else if (halfW > 1.5)
	{
		// A race track's rubber (4.0; its photoreal edit against ours, Daytona and Martinsville, 2026-12-15): not one
		// smooth dark band but hundreds of tyre lines laid over each other, wandering along the groove, heavy where cars
		// brake and slide and thin elsewhere, with a pale dust of marbles off the line (all estimates). The lines follow
		// the ribbon because they are drawn in its across coordinate; a slow world noise moves and breaks them.
		#define SC_RN(q, o) (lerp(lerp(sc.Hash(floor(q), o, 0.0), sc.Hash(floor(q) + float2(1.0, 0.0), o, 0.0), smoothstep(0.0, 1.0, frac(q).x)), lerp(sc.Hash(floor(q) + float2(0.0, 1.0), o, 0.0), sc.Hash(floor(q) + float2(1.0, 1.0), o, 0.0), smoothstep(0.0, 1.0, frac(q).x)), smoothstep(0.0, 1.0, frac(q).y)))
		float2 rm = m / 23.0;
		float ac = (UV2.x - 0.5) * 2.0 * halfW + 1.6 * (SC_RN(rm, 21.0) - 0.5);
		float acPx = max(fwidth(ac), 1e-4);
		float heavy = smoothstep(0.35, 0.8, SC_RN(m / 37.0, 22.0));
		float l1 = SC_RN(float2(ac / 0.24, 0.5), 23.0), l2 = SC_RN(float2((ac + 1.1 * SC_RN(m / 14.0, 24.0)) / 0.3, 0.5), 25.0);
		float lines = lerp(0.35, saturate(smoothstep(0.5, 0.8, l1) * 0.6 + smoothstep(0.62, 0.85, l2) * 0.7 * heavy), saturate(1.5 - acPx / 0.2));
		float onLine = saturate(0.25 + VC.b * (VC.g > 0.004 ? grooveBell : 1.0));
		col *= 1.0 - lerp(0.22, 0.42, heavy) * lines * onLine;
		col = lerp(col, float3(0.17, 0.16, 0.145), 0.22 * (1.0 - saturate(VC.b * (VC.g > 0.004 ? grooveBell : 1.0) * 1.6)) * SC_RN(m / 5.0, 26.0));
		Roughness = lerp(Roughness, 0.64, 0.5 * lines * onLine);
		#undef SC_RN
	}
}
)HLSL") TEXT(R"HLSL(
// AI-painted wear (WearCode): patches, sealed cracks, drips and worn spots, more on older roads. Which picture a stretch
// shows follows its age, broken up over some 60 m, so one road passes through several (shares are estimates).
[branch] if (WearOn > 0.0 && grav < 0.95)
{
	FWR wr;
	float wAge = saturate(lerp(paveAge, saturate(1.3 * mem.g), known) + (macro2 - 1.0) * 1.5);
	float wt = (VA > 0.8 && VA < 0.9) || concreteTrack > 0.5 ? 7.0 : (track > 0.5 || wAge < 0.45 ? 5.0 : (wAge < 0.8 ? 4.0 : 6.0));
	float3 wc = wr.Flat(Wear, WearSampler, wt, m, 8.0, mx, my, WearOn * (1.0 - 0.5 * BrushOn) * (1.0 - grav) * lerp(lerp(0.4, 0.9, wAge), 0.4, track));
	col *= wc;
	Roughness = clamp(Roughness + (wr.Light - 0.5) * 0.12, 0.55, 1.0);
}
// Skid marks (4.0): pairs of rubber lines that tell what happened here. Each 26 m cell of the world may carry one: a
// straight brake streak, a car that ran wide, a spin, or a short black burnout. They follow the road because they are
// drawn in its across coordinate (UV2), and end by their distance from the mark's centre: both run on from face to face,
// so the edges are smooth in a turn (OsdsSkidMark.h). Many on a race track, few on a public road
// and more where Road Memory knows the traffic is heavy (shares are estimates).
{
	float halfS = UV2.y;
	float skL = (UV2.x - 0.5) * 2.0 * halfS;                    // metres from the centre line
	float sp = max(length(float2(ddx(skL), ddy(skL))), 1e-4);   // metres a pixel across the mark
	if (halfS > 1.5 && grav < 0.5)
	{
		float2 sc0 = floor(m / 26.0);
		uint sh = (uint(int(sc0.x)) * 73856093u) ^ (uint(int(sc0.y)) * 19349663u);
		sh = (sh + 77u) * 1274126177u; sh ^= sh >> 13; sh *= 2654435761u; sh ^= sh >> 16;
		float s0 = float(sh & 1023u) / 1023.0, s1 = float((sh >> 10) & 1023u) / 1023.0, s2 = float((sh >> 20) & 1023u) / 1023.0;
		if (s0 < (track > 0.5 ? 0.62 : (1.0 - BrushOn) * lerp(0.07, 0.03 + 0.14 * saturate(mem.b), known)))
		{
			float2 sd = m - (sc0 + 0.5 + (float2(s1, s2) - 0.5) * 0.12) * 26.0;
			float sk = frac(s0 * 13.7 + s2 * 5.3);
			float len = sk < 0.45 ? 8.0 + 3.4 * s1 : (sk < 0.85 ? 10.0 : 4.0);            // half the length, m: at most 11.4, so a mark stays in its cell
			float skBend = sk < 0.45 ? 0.004 * (s2 - 0.5) : (sk < 0.75 ? 0.025 * (s2 > 0.5 ? 1.0 : -1.0) : (sk < 0.85 ? 0.035 * (s2 > 0.5 ? 1.0 : -1.0) : 0.0));
			float skL0 = (frac(s1 * 7.9 + s2 * 3.1) - 0.5) * 2.0 * (halfS - 1.2);          // its lane, both tracks on the road
			float skR2 = dot(sd, sd);
			float u = saturate(skR2 / (len * len));                                       // 0 at the middle, 1 at the ends
			float skGap = lerp(0.78, sk > 0.75 && sk < 0.85 ? 0.35 : 0.72, u);              // a spinning car's tracks close up
			float wide = sk < 0.85 ? 0.10 : 0.14;
			float off = )HLSL") OSDS_SKID_TEXT(OSDS_SKID_OFF(abs, sqrt)) TEXT(R"HLSL(;
			float mark = saturate((wide - off) / sp + 0.5) * saturate(2.0 * wide / sp);
			mark *= 1.0 - smoothstep(0.55, 1.0, u);
			mark *= (skL > skL0 + 0.5 * skBend * skR2 ? 1.0 : 0.6 + 0.4 * s1) * (0.55 + 0.45 * a) * lerp(0.45, 0.8, s2);
			col *= 1.0 - 0.72 * mark;
			Roughness = lerp(Roughness, 0.6, 0.6 * mark);
		}
	}
}
// Sealed cracks ("tar snakes"): on the older stretches of a paved road, thin meandering lines of
// black crack sealant, a few metres apart. Drawn as the 0.5 contour of a two-octave value noise,
// 5 cm wide, filtered by the pixel's footprint (coverage, not aliasing) and faded out where a
// pixel covers more than a few centimetres, so they shimmer neither near nor far. Arithmetic only.
{
	#define SC_TH(c) (float(((uint(int((c).x)) * 73856093u) ^ (uint(int((c).y)) * 19349663u)) * 1274126177u >> 8) / 16777216.0)
	#define SC_VN(q, o) (lerp(lerp(SC_TH(floor(q) + o), SC_TH(floor(q) + o + float2(1.0, 0.0)), smoothstep(0.0, 1.0, frac(q).x)), lerp(SC_TH(floor(q) + o + float2(0.0, 1.0)), SC_TH(floor(q) + o + float2(1.0, 1.0)), smoothstep(0.0, 1.0, frac(q).x)), smoothstep(0.0, 1.0, frac(q).y)))
	float2 tq = m / 3.7;
	float fld = 0.72 * SC_VN(tq, float2(0.0, 0.0)) + 0.28 * SC_VN(tq * 2.6 + float2(3.1, 7.7), float2(11.0, 5.0));
	// The stretch's own age (paveAge), broken into patches by macro2. Until 2026-12-15 macro2 alone decided, and it
	// sits near 1, so an old road drew its sealed cracks at about 15 % (Delta UT against its photoreal edit).
	float age = lerp(lerp(0.2, 1.0, paveAge) * saturate(0.55 + (macro2 - 0.97) * 5.0), saturate(1.8 * mem.g) * saturate(0.75 + (macro2 - 0.97) * 4.0), known) * (1.0 - grav) * (VA < 0.75 ? 0.0 : 1.0) * ((VA > 0.8 && VA < 0.9) ? 0.0 : 1.0);
	// The footprint that matters is the one across the crack: a crack running down the road stays a few
	// centimetres across a pixel long after the pixel is a metre long (it vanished at 12 m with the isotropic
	// size). The field's gradient in metres comes from its screen gradient and the pixel's metres (mx, my, det).
	float2 fs = float2(ddx(fld), ddy(fld));
	float2 gm = float2(fs.x * my.y - fs.y * mx.y, fs.y * mx.x - fs.x * my.x) * (abs(det) > 1e-12 ? 1.0 / det : 0.0);
	float across = max(fwidth(fld) / max(length(gm), 1e-4), 1e-4); // metres per pixel across the crack
	float hwpx = 0.025 / across; // a sealant band about 5 cm wide (estimate)
	float dpx = abs(fld - 0.5) / max(fwidth(fld), 1e-6);
	float tar = saturate(hwpx + 0.5 - dpx) * saturate(2.0 * hwpx) * (1.0 - smoothstep(0.12, 0.45, across)) * age * (1.0 - BrushOn);
	col = lerp(col, Tint.rgb * 0.38, tar);
	Roughness = lerp(Roughness, 0.55, tar);
	specDry = lerp(specDry, 0.35, tar); // sealant is smooth bitumen, no voids (estimate)
	#undef SC_VN
	#undef SC_TH
}
)HLSL") TEXT(R"HLSL(
// CARLA road decals, stamped by rule on a world-space grid so they hold still and need no
// placement data: each 6 m cell may carry one stamp (alligator cracking, a crack-sealing patch, a
// stain, or a long crack), turned and offset by the cell's hash, more of them on older stretches
// (macro2, as the tar snakes) and none on the gravel edge. A stamp stays inside its cell.
// Off under the Brush (osds.Brush, OsdsBrush), whose table places these marks at their causes. Without it (2026-12-20,
// the Times Square sheet: metre-wide black line drawings) the stamps are drawn at about half their old size and
// strength: a real crack is 3-19 mm wide and a little darker than the mat (FHWA Distress Identification Manual,
// low to moderate severity), a sealed one a dull band some 5-10 cm wide (estimate).
if (RoadDecalsOn > 0.5 && BrushOn < 0.5)
{
	float decRough = 0.0;
	float2 cell = floor(m / 6.0);
	uint hh = (uint(int(cell.x)) * 73856093u) ^ (uint(int(cell.y)) * 19349663u);
	hh = hh * 1274126177u; hh ^= hh >> 13; hh *= 2654435761u;
	float r0 = float(hh & 1023u) / 1023.0, r1 = float((hh >> 10) & 1023u) / 1023.0, r2 = float((hh >> 20) & 1023u) / 1023.0;
	float older = lerp(saturate((macro2 - 0.9) * 4.0), saturate(1.3 * mem.g), known);
	float chance = lerp(lerp(0.35, 0.75, older), lerp(0.06, 0.95, older), known) * (1.0 - grav) * (VA < 0.75 ? 0.1 : 1.0);
	if (r0 < chance)
	{
		float ang = r1 * 6.2831853;
		float2 cs = float2(cos(ang), sin(ang));
		float2 c = (cell + 0.5 + (float2(r1, r2) - 0.5) * 0.25) * 6.0;
		float2 d = m - c;
		float2 q = float2(dot(d, cs), dot(d, float2(-cs.y, cs.x)));
		float kind = frac(r0 * 7.31 + r2 * 3.17);
		float size = kind < 0.35 ? 1.8 : (kind < 0.6 ? 2.4 : (kind < 0.85 ? 1.6 : 2.2));
		float2 duv = q / size + 0.5;
		// A race track carries no alligator or long cracks (racing asphalt, above): only a few seals and stains.
		bool trackCrack = VA < 0.75 && (kind < 0.35 || kind >= 0.85);
		if (!trackCrack && all(duv > 0.0) && all(duv < 1.0))
		{
			float edge = saturate(min(min(duv.x, 1.0 - duv.x), min(duv.y, 1.0 - duv.y)) * 12.0);
			if (kind < 0.35)
			{
				float k = Texture2DSample(DecAlligator, DecAlligatorSampler, duv).r * edge * lerp(0.75, 1.0, older);
				col *= lerp(1.0, 0.78, k); decRough = max(decRough, 0.05 * k);
			}
			else if (kind < 0.6)
			{
				float k = Texture2DSample(DecSeal, DecSealSampler, float2(duv.x * 0.2 + 0.4, duv.y)).r * edge;
				col = lerp(col, Tint.rgb * 0.55, 0.6 * k); decRough = min(decRough, -0.15 * k);
			}
			else if (kind < 0.85)
			{
				float k = Texture2DSample(DecStain, DecStainSampler, duv).r * edge;
				col *= lerp(1.0, 0.8, k); decRough = min(decRough, -0.1 * k);
			}
			else
			{
				float k = Texture2DSample(DecCrack, DecCrackSampler, duv).r * edge;
				col *= lerp(1.0, 0.75, k); decRough = max(decRough, 0.04 * k);
			}
		}
	}
	Roughness = saturate(Roughness + decRough);
}
float3 g = float3(-(ax - a), -(ay - a), 0.0) * Bump;
g += float3(lip, 0.0);
// The AI detail kit (DetailKitCode): aggregate and cracks up close; the gravel edge is soil.
{
	FDK dk; float2 dn;
	float3 kr = dk.Sample(DetailAlb, DetailAlbSampler, DetailNrm, DetailNrmSampler, grav > 0.5 ? 4.0 : 0.0, m, 1.0, length(fwidth(m)), Depth, DetailLayer, dn);
	col *= kr;
	g += float3(dn * 0.6, 0.0);
}
Nrm = normalize(VN + g);
// Rain (Wet 0..1, the environment's road water, from the live weather): water fills the
// pores and darkens the stone (dark asphalt to about 0.6 of its dry albedo, Lekner and Dorf
// 1988), the surface turns glossy, and on a soaked road water stands in the low spots.
float damp = saturate(Wet * 2.0);
// The old uniform 0.15 wet roughness made gravel as glossy as paint. Use the
// road's actual slope, existing aggregate fields and tyre polish. Art estimates.
float loose = saturate(max(grav, max(dust, soil)));
float drainage = smoothstep(0.035, 0.12, length(VN.xy));
float low = macro * lerp(1.0, macro2, 0.5);
// The wheel paths of an ordinary road lie a little lower and hold water first (OsdsPuddles::Rut has the same lines: keep both alike).
if (UV2.y > 1.5 && track < 0.5)
{
	float rutLane = UV2.y / max(1.0, round(UV2.y / 3.65));
	float rutIn = (frac(abs(UV2.x - 0.5) * 2.0 * UV2.y / rutLane) - 0.5) * rutLane;
	low -= 0.10 * exp(-pow((abs(rutIn) - 0.85) / 0.36, 2.0));
}
float puddle = saturate((Wet - 0.4) * 2.5) * (1.0 - smoothstep(0.82, 0.93, low)) * (1.0 - drainage) * (1.0 - loose);
float film = saturate(damp * (0.9 + 0.10 * tyrePolish + 0.25 * clamp(1.0 - low, -0.5, 0.5)));
float filmRough = lerp(clamp(0.26 + 0.08 * (1.0 - a) - 0.10 * tyrePolish, 0.14, 0.37), 0.62, loose);
col *= lerp(1.0, lerp(0.60, 0.74, loose), damp) * lerp(1.0, 0.85, puddle);
Roughness = lerp(lerp(Roughness, filmRough, film), 0.055, puddle);
Nrm = normalize(VN + g * (1.0 - puddle) * (1.0 - 0.30 * film * (1.0 - loose)));
Spec = lerp(lerp(specDry, lerp(0.31, 0.18, loose), film), 0.25, puddle);
)HLSL") TEXT(R"HLSL(
// The graded gravel strip blends into the tile's land cover at its outer edge.
// Existing world-space aggregate variation breaks up the blend between the two surfaces.
float2 vergeUv = LP.xy / TileSizeCm;
float2 vergeDx = ddx(vergeUv), vergeDy = ddy(vergeUv);
float cover01 = max(VA < 0.75 ? 0.0 : VC.g, verge);   // on a race track G is the racing line's offset
if (cover01 > 0.001)
{
	float4 cover = saturate(Texture2DSampleGrad(Mask, MaskSampler, vergeUv, vergeDx, vergeDy));
	cover.rgb = pow(cover.rgb, 1.0 / 2.2);
	float veg = cover.r, sand = (cover.g - min(cover.g, cover.b)) * (1.0 - veg), paved = cover.b * (1.0 - cover.a); // G with B: a lot, not sand
	float bare = saturate(1.0 - veg - sand - paved);
	// Wild grass reaches the road's edge by the ground shader's own rule (GroundCode, herb): without it every
	// verge on unmapped land was a pale strip of bare soil in front of the grass (2026-12-15).
	float cured = 0.0;
	if (Cell.z > 0.5)
	{
		float vq = Cell.z > 1.5 ? 1.0 : 0.25;
		float3 vp = Texture2DSampleLevel(Aerial, AerialSampler, (Cell.xy + vergeUv) * vq, Cell.z > 1.5 ? 4.0 : 2.0).rgb;
		float vmx = max(vp.r, max(vp.g, vp.b)), vmn = min(vp.r, min(vp.g, vp.b));
		float herb = bare * max(WildGrass, saturate((vp.g - max(vp.r, vp.b)) * 40.0)) * saturate(((vmx - vmn) / max(vmx, 1e-4) - 0.05) * 8.0) * step(vp.b, max(vp.r, vp.g));
		cured = herb * lerp(1.0 - saturate((vp.g - max(vp.r, vp.b)) * 25.0 + 0.6), WildCured, 0.65 + 0.3 * WildGrass * saturate(1.0 - 2.0 * WildCured));
		veg += herb; bare -= herb;
	}
	FGroundPalette palette;
	float3 ground = palette.Mix(veg, sand, paved, bare, TintGrass.rgb, TintSoil.rgb, TintSand.rgb, TintPaved.rgb);
	ground += cured * (float3(0.19, 0.155, 0.105) - float3(0.052, 0.088, 0.026) * TintGrass.rgb);
	// The verge must be the colour of the ground it meets (#197): the terrain leads with the aerial
	// photograph, darkens it to street level, turns green to straw in winter and caps a lawn's
	// saturation (GroundCode). The bare class palette is a saturated green that, on dry or
	// photo-led ground, read as a neon band along the road edge; follow the terrain's own steps.
	{
		float3 pic = Texture2DSampleGrad(Aerial, AerialSampler, (Cell.xy + vergeUv) * (Cell.z > 1.5 ? 1.0 : 0.25), vergeDx * (Cell.z > 1.5 ? 1.0 : 0.25), vergeDy * (Cell.z > 1.5 ? 1.0 : 0.25)).rgb * AerialGain;
		float pl = max(dot(pic, W), 0.0001);
		float tgt = pl < 0.16 ? pl : 0.16 + (pl - 0.16) * 0.4;
		pic *= tgt / pl;
		float gl = max(dot(ground, W), 0.0001);
		float3 led = ground * lerp(1.0, clamp(pl / gl, 0.5, 1.8), 0.6) * lerp(float3(1.0, 1.0, 1.0), clamp((pic / pl) / (ground / gl + 1e-4), 0.6, 1.6), lerp(0.45, 0.25, veg));
		float lead = saturate(0.9 * veg + 0.7 * sand);
		lead *= saturate(1.0 - max(abs(log2(pl / gl)) - 0.5 * veg, 0.0) * lerp(0.5, 0.2, veg));
		ground = Cell.z > 0.5 ? lerp(pic, led, lead) : ground;
		ground = lerp(ground, float3(0.205, 0.152, 0.088) * clamp(pl / 0.16, 0.85, 1.15), saturate(cured * 1.1));
		float Lg = max(dot(ground, W), 1e-4);
		float greenness = saturate((ground.g - ground.r) / Lg * 4.0) * saturate((ground.g - ground.b) / Lg * 4.0);
		ground = lerp(ground, float3(1.2, 0.98, 0.66) * min(Lg * 1.6, 0.16), greenness * Dormant);
		float Lb = max(dot(ground, W), 1e-4);
		float chromaMax = max(ground.r, max(ground.g, ground.b)), chromaMin = min(ground.r, min(ground.g, ground.b));
		float sMax = lerp(1.0, 0.45, veg); // a verge is a little less saturated than a lawn (0.55): trampled, dusty (estimate)
		float sat = (chromaMax - chromaMin) / max(chromaMax, 1e-4);
		float den = (chromaMax - chromaMin) - sMax * (chromaMax - Lb);
		ground = Lb + (ground - Lb) * (sat > sMax && den > 1e-5 ? saturate(sMax * Lb / den) : 1.0);
		ground *= min(1.0, lerp(0.8, 0.18, veg) / Lb);
	}
	ground *= clamp(lerp(1.0, a, 0.35), 0.72, 1.28);
	float edge = saturate(cover01 + cover01 * (1.0 - cover01) * clamp(a + macro - 2.0, -0.65, 0.65));
	float blend = smoothstep(0.0, 1.0, edge) * (1.0 - cover.a);
	col = lerp(col, ground, blend);
	Roughness = lerp(Roughness, lerp(0.9, 0.97, veg), blend);
	Spec = lerp(Spec, lerp(lerp(0.18, 0.35, veg), 0.15, paved), blend); // as the ground (GroundCode)
}
return max(col, 0.0);
)HLSL");

		const TCHAR* ConcreteCode = TEXT(R"HLSL(
const float3 W = float3(0.2126, 0.7152, 0.0722);
FSC sc; // SeamCode
float2 m = LP.xy * 0.01 + Anchor.xy;
float vertical = 1.0 - saturate(abs(VN.z) * 2.0 - 0.5);
float2 uv = lerp(m, float2(m.x + m.y, LP.z * 0.01), vertical) / sc.QP(1.9);
float meanL = max(dot(GrainMean.rgb, W), 0.001);
float a = dot(Texture2DSample(Grain, GrainSampler, uv).rgb, W) / meanL;
float ax = dot(Texture2DSample(Grain, GrainSampler, uv + float2(0.0015, 0.0)).rgb, W) / meanL;
float ay = dot(Texture2DSample(Grain, GrainSampler, uv + float2(0.0, 0.0015)).rgb, W) / meanL;
float macro = dot(Texture2DSample(Grain, GrainSampler, m / sc.QP(17.0) + 0.29).rgb, W) / meanL;
// The same fault as the road's (osds.World.RoadTone): the 17 m reading of the stone photograph drew white specks
// 0.1-0.4 m wide on every pavement. A soft field instead, about 4 % (estimate).
if (RoadTone > 0.0)
{
	FEB tn;
	float tpx = max(length(fwidth(m)), 1e-4);
	macro = lerp(macro, 1.0 + 0.5 * (tn.N(m, 7.0, 85.0, tpx) + 0.5 * tn.N(m, 1.9, 86.0, tpx)), RoadTone);
}
float3 col = Tint.rgb * lerp(1.0, a, 0.30) * lerp(1.0, macro, 0.25);
col *= lerp(1.0, 0.72, VC.g);   // gutter pan grime
col *= lerp(1.0, 1.06, VC.b);   // curb
Roughness = saturate(0.84 + 0.08 * (1.0 - a));
// Broken edges (#129): the street's asphalt laps raggedly onto the gutter pan (UV0.x = metres into it),
// and grit settles against the curb face. All lengths are (estimate).
if (EdgeBreak > 0.5)
{
	FEB eb;
	float px = max(length(fwidth(m)), 1e-4);
	float aa = max(0.7 * px, 0.005);
	float blot = eb.N(m, 2.3, 51.0, px) + 0.6 * eb.N(m, 0.45, 52.0, px) + 0.3 * eb.N(m, 0.09, 53.0, px);
	float3 dirt = float3(0.17, 0.14, 0.10) * lerp(1.0, a, 0.8);
	if (VC.g > 0.5 && UV1.x > 0.001)
	{
		float lap = (0.015 + 0.13 * max(blot + 0.15, 0.0)) * UV1.x / 0.22; // wider on lesser roads (amplitude by class)
		float over = 1.0 - smoothstep(-aa, aa, UV0.x - lap);
		float grit = saturate((UV0.x - 0.34 + 0.28 * blot) / 0.07) * saturate(0.65 + blot);
		col = lerp(col, float3(0.085, 0.083, 0.08) * lerp(1.0, a, 0.7), over);
		col = lerp(col, dirt, 0.8 * grit);
		Roughness = saturate(Roughness + 0.1 * grit);
	}
}
float3 g = float3(-(ax - a), -(ay - a), 0.0) * Bump * (1.0 - vertical);
// Rain: concrete is lighter and more porous than asphalt, so it darkens less in ratio but visibly (to about
// 0.7 of its dry albedo; Lekner and Dorf 1988 for the form, estimate for concrete) and a damp film is glossy
// (roughness about 0.15 on the flat; walls stay drier).
float damp = saturate(Wet * 2.0) * (1.0 - 0.7 * vertical);
col *= lerp(1.0, 0.7, damp);
Roughness = lerp(Roughness, 0.15, damp);
// Grazing sheen (AsphaltCode): broom-finished concrete is porous too; dry 0.22 (F90 0.88; estimate), damp 0.5.
Spec = lerp(0.22, 0.5, damp);
Nrm = normalize(VN + g * (1.0 - 0.6 * damp));
return max(col, 0.0);
)HLSL");

		const TCHAR* PaintCode = TEXT(R"HLSL(
const float3 W = float3(0.2126, 0.7152, 0.0722);
FSC sc; // SeamCode
float2 m = LP.xy * 0.01 + Anchor.xy;
float meanL = max(dot(GrainMean.rgb, W), 0.001);
float a = dot(Texture2DSample(Grain, GrainSampler, m / sc.QP(2.6)).rgb, W) / meanL;
float worn = dot(Texture2DSample(Grain, GrainSampler, m / sc.QP(9.0) + 0.61).rgb, W) / meanL;
float keep = saturate(0.55 + 0.45 * a) * saturate(0.8 + 0.2 * worn);
// Paint ages by stretch (the Owner 2026-12-13: "too perfect"): lines are repainted every 1-4 years and fade
// and lose beads in between, a worn line reflecting about half of a fresh one (FHWA retroreflectivity studies
// for the life; estimate for the albedo). A field a few hundred metres across picks each stretch's age, and an
// old line wears through to the asphalt in patches where tyres cross it.
float paintAge = smoothstep(0.92, 1.08, dot(Texture2DSampleLevel(Grain, GrainSampler, m / sc.QP(1213.0) + 0.29, 6.0).rgb, W) / meanL);
// Where the road is surveyed (Road Memory) its real traffic wears the lines: busy ones go first (estimate).
float4 mem = Texture2DSampleLevel(RoadMem, RoadMemSampler, LP.xy / TileSizeCm, 0.0);
mem.rgb = pow(saturate(mem.rgb / max(mem.a, 0.01)), 1.0 / 2.2);
paintAge = lerp(paintAge, saturate(0.45 * paintAge + 0.35 * mem.r + 0.35 * mem.b), saturate(mem.a * RoadMemOn));
float through = smoothstep(0.62, 0.45, worn * lerp(1.15, 0.92, paintAge) * lerp(1.0, a, 0.5));
keep *= lerp(1.0, 0.62, paintAge) * lerp(1.0, 0.25, through * paintAge);
Roughness = 0.6 + 0.2 * (1.0 - keep);
// Rain: road paint is less porous than the asphalt round it and darkens only a little (to about 0.85), but the
// water film over it is glossy (estimates).
float damp = saturate(Wet * 2.0);
Roughness = lerp(Roughness, 0.15, damp);
// Grazing sheen (AsphaltCode): paint takes the road's texture and its glass beads scatter; dry 0.25 (F90 1.0, a
// little less at normal incidence than plain paint; estimate), damp 0.5.
Spec = lerp(0.25, 0.5, damp);
Nrm = normalize(VN);
// Worn binder shows neutral road stone instead of turning yellow pigment black.
float chalk = paintAge * saturate(0.18 + 0.65 * (1.0 - worn));
float3 pigment = lerp(VC.rgb, dot(VC.rgb, W).xxx, chalk);
float chips = paintAge * (1.0 - smoothstep(0.54, 0.96, a * worn));
return lerp(pigment * keep, float3(0.19, 0.18, 0.17) * a, chips * 0.68) * lerp(1.0, 0.85, damp);
)HLSL");

		const TCHAR* WaterCode = TEXT(R"HLSL(
float2 p = LP.xy * 0.01 + Anchor.xy;
float2 grad = float2(0.0, 0.0);
// The live sea (Live/OsdsLiveWorldSubsystem): the swell runs along WaveDir and its
// slopes grow with the measured wave height (WaveScale 1 = the 0.3 m of a calm Miami day).
float2 wd = normalize(WaveDir.xy + float2(1e-4, 0.0));
float2x2 turn = float2x2(wd.x, -wd.y, wd.y, wd.x);
const float2 D[6] = { float2(0.91, 0.41), float2(0.6, -0.8), float2(-0.3, 0.95), float2(0.99, -0.12), float2(-0.7, -0.71), float2(0.2, 0.98) };
const float L[6] = { 9.0, 5.3, 3.1, 1.7, 1.1, 0.63 };
const float A[6] = { 0.05, 0.03, 0.017, 0.009, 0.005, 0.003 };
for (int i = 0; i < 6; i++)
{
	float k = 6.2831853 / L[i];
	float w = sqrt(9.81 * k);
	float2 d = mul(turn, D[i]);
	float ph = dot(d, p) * k - w * Time;
	grad += d * (A[i] * WaveScale * k * cos(ph));
}
Nrm = normalize(float3(-grad.x, -grad.y, 1.0));
Roughness = 0.04;
return lerp(float3(0.010, 0.040, 0.045), float3(0.012, 0.055, 0.055), VC.r);
)HLSL");

		// Buildings, street furniture and palm trunks: one shader, branching on the surface
		// kind in UV1.x (OsdsSurfaceKind); UV0 is (metres along the face, metres above
		// the building's ground). Windows, shopfronts, stucco and neon are drawn here, not modelled.
		// Walls with depth (OsdsWallDepth, osds.World.WallDepth): an opening in a wall, seen from outside. The view ray enters at
		// p on the wall's face and runs in by rd (along the wall, up, inward) until it meets a side of the opening or the glass,
		// D behind the face. One division and a few adds: the same at every distance, so a window never changes as the car
		// comes near; far off, where the opening is under a pixel, the share of glass left between its sides.
		const TCHAR* WallDepthCode = TEXT(R"HLSL(
struct FWD
{
	float2 g;     // where the ray meets the plane of the glass
	float glass;  // how much of the pixel is glass and frame; the rest of the opening is its sides
	float jamb;   // 1 the side met is a jamb, 0 the sill or the head
	float up;     // 1 a sill (or the near side of a jamb: rd.x > 0), 0 a head
	float inward; // how far in the side is met, 0 at the face, 1 at the glass
	void Trace(float2 p, float2 lo, float2 hi, float3 rd, float D, float2 fp, float farK)
	{
		float2 s = rd.xy * (D / rd.z);
		g = p + s;
		float2 c = saturate((g - lo) / fp + 0.5) * saturate((hi - g) / fp + 0.5);
		float2 m = saturate(1.0 - abs(s) / max(hi - lo, 0.05));
		glass = lerp(c.x * c.y, m.x * m.y, farK);
		float2 d = max(float2(rd.x > 0.0 ? hi.x - p.x : p.x - lo.x, rd.y > 0.0 ? hi.y - p.y : p.y - lo.y), 0.0) / max(abs(rd.xy), 1e-4);
		jamb = d.x < d.y ? 1.0 : 0.0;
		up = jamb > 0.5 ? step(0.0, rd.x) : step(rd.y, 0.0);
		inward = saturate(min(d.x, d.y) * rd.z / D);
	}
	// Whether the sun reaches the point q, z in from the wall's face: the way back out to it (L: along, up, outward) must leave
	// through the opening. Its edge is as soft as the pixel and the sun's own width.
	float Sun(float2 q, float z, float2 lo, float2 hi, float3 L, float2 fp)
	{
		if (L.z < 0.02) return 0.0;
		float2 e = q + L.xy * (z / L.z), w = fp + 0.004 + 0.01 * z / L.z;
		float2 c = saturate((e - lo) / w + 0.5) * saturate((hi - e) / w + 0.5);
		return c.x * c.y;
	}
	// A joint jw wide every P metres, filtered over the pixel's footprint and gone to its mean share far off.
	float Joint(float t, float P, float jw, float fp)
	{
		return lerp(saturate((0.5 * jw - abs(frac(t / P + 0.5) - 0.5) * P) / fp + 0.5), jw / P, saturate(fp / jw - 1.0));
	}
};
)HLSL");
		const TCHAR* BuildingCode = TEXT(R"HLSL(
const float3 W = float3(0.2126, 0.7152, 0.0722);
float kind = round(UV1.x);
// The seed is constant on a building, but interpolation leaves it a few 1e-7 off across a
// triangle, and the hashes below multiply it by about 1e7: quantised, every pixel of a
// window draws the same random number (unquantised, lit windows speckled at night).
// The integer part of UV1.y is the wall's material (OsdsWallMaterial; 0 painted render), the
// fraction the building's seed, written mid-bin (OsdsWallMaterial::Pack) so neither edge is near.
float seed = floor(frac(UV1.y) * 4096.0) / 4096.0;
// UV1.y's integer is coarse + 8 x row: the coursing kind the shader draws, and the row of the surface's
// Material knowledge entry in MatTab (OsdsMaterialLayer; row 0 none).
float codeI = floor(UV1.y);
float wallMat = fmod(codeI, 8.0);
float mrow = floor(codeI / 8.0);
float along = UV0.x;
float h = UV0.y;
float meanL = max(dot(GrainMean.rgb, W), 0.001);
float2 m = LP.xy * 0.01 + Anchor.xy;
float vertical = 1.0 - saturate(abs(VN.z) * 2.0 - 0.5);
float2 tuv = lerp(m, float2(along + seed * 37.0, h), vertical);
float grain = dot(Texture2DSample(Grain, GrainSampler, tuv / 1.3).rgb, W) / meanL;
float stain = dot(Texture2DSample(Grain, GrainSampler, float2(along * 0.11, h * 0.035) + seed * 5.3).rgb, W) / meanL;
// osds.World.WallStain (StainMode 0: as 4.2; 1: true scale and by material; 2: no stains). The reading above is the
// stone photograph blown up to 9 x 28 m, and the clouds further down reached 55 %: at building size that is dirty
// concrete, whatever the wall is. In mode 1 stains are streaks and patches a person could cover, and each material takes its own
// share: cast concrete and block show most, painted siding and metal shed rain (all shares are estimates).
float stainK = 1.0;
if (StainMode > 0.5)
{
	stainK = StainMode > 1.5 ? 0.0 : (wallMat < 0.5 ? 0.30 : (wallMat < 1.5 ? 0.35 : (wallMat < 2.5 ? 0.15 : (wallMat < 3.5 ? 0.45 : (wallMat < 4.5 ? 0.45 : (wallMat < 5.5 ? 0.65 : 0.18))))));
	FSC ss;
	float2 sq = float2((along + seed * 611.0) / 1.7, h / 3.1), si = floor(sq), sw = smoothstep(0.0, 1.0, frac(sq));
	stain = 0.75 + 0.5 * lerp(lerp(ss.Hash(si, 21.0, 0.0), ss.Hash(si + float2(1.0, 0.0), 21.0, 0.0), sw.x),
		lerp(ss.Hash(si + float2(0.0, 1.0), 21.0, 0.0), ss.Hash(si + float2(1.0, 1.0), 21.0, 0.0), sw.x), sw.y);
}
// Broad stains darken the finish. The splash zone on a wall is applied below, with its
// local reach and strength varying along the wall and by building.
// Stains only darken (never lift a wall above its weathered-paint albedo).
float3 stucco = VC.rgb * lerp(1.0, grain, 0.09) * lerp(1.0, min(stain, 1.0), 0.25 * stainK);
)HLSL") TEXT(R"HLSL(
// ---- The Material layer (#178, ADR 0008). This surface's Material knowledge entry, a row of MatTab:
// its F0, roughness and wet response drive the light, and a CC0 scan from the atlas gives it the real
// material's grain, normal relief and roughness variation (a ratio over the wall's own colour).
float layOn = 0.0;
float4 mt0 = float4(0.0, 0.0, 0.0, 0.0), mt1 = float4(0.0, 0.0, 0.0, 0.0), mt2 = float4(0.0, 0.0, 0.0, 0.0);
float2 lTilt = float2(0.0, 0.0);
float2 bump = float2(0.0, 0.0); // the drawn relief (joints, laps, ribs): slope along the wall and up it
float lRatR = 1.0, lCav = 0.0;
float ageL = frac(seed * 5.1 + 0.37);
float2 wuv = lerp(m, float2(along + seed * 37.0, -h), vertical);
// A pitched roof's rows run along its eave and its courses up the slope: the way down is the normal's.
if (kind > 1.5 && kind < 2.5 && VN.z > 0.25 && VN.z < 0.985)
{
	float2 down = normalize(VN.xy);
	wuv = float2(dot(LP.xy, float2(-down.y, down.x)), dot(LP.xy, down) / VN.z) * 0.01;
}
float2 wgx = ddx(wuv), wgy = ddy(wuv);
if (MatOn > 0.5 && mrow > 0.5 && (kind < 2.5 || (kind > 10.5 && kind < 13.5)))
{
	layOn = 1.0;
	float tv = (mrow + 0.5) / 32.0;
	mt0 = Texture2DSampleLevel(MatTab, MatTabSampler, float2(0.1667, tv), 0);
	mt1 = Texture2DSampleLevel(MatTab, MatTabSampler, float2(0.5, tv), 0);
	mt2 = Texture2DSampleLevel(MatTab, MatTabSampler, float2(0.8333, tv), 0);
	float cellIdx = round(mt2.r * 16.0) - 1.0;
	if (AtlasOn > 0.5 && cellIdx > -0.5)
	{
		float tileM = max(mt2.g * 4.0, 0.2);
		float lodRaw = log2(max(length(wgx), length(wgy)) / tileM * 1024.0 + 1e-6);
		float lFade = 1.0 - smoothstep(3.0, 6.0, lodRaw); // the scan's detail is gone when a pixel spans 8+ texels
		if (lFade > 0.01)
		{
			float2 auv = wuv / tileM;
			float lod = clamp(lodRaw, 0.0, 5.0);
			const float2 ONE = float2(0.25, 1.0 / 3.0);
			float2 org = float2(fmod(cellIdx, 4.0), floor(cellIdx / 4.0)) * ONE;
			// Boards, sheets, tiles, shingles and blocks are laid in rows: never turned.
			float laid = cellIdx > 2.5 && cellIdx < 10.5 && abs(cellIdx - 6.0) > 0.5 ? 1.0 : 0.0;
			// Two samples, the second turned 37 degrees and rescaled and offset by the building, blended by a
			// slow noise: the scan's tile never shows as a grid across a long wall.
			float2 uvB = float2(auv.x * 0.8 - auv.y * 0.6, auv.x * 0.6 + auv.y * 0.8) * 0.71 + float2(0.37, 0.61) + seed * 3.0;
			float2 cA = org + (frac(auv) * 0.998 + 0.001) * ONE;
			float2 cB = org + (frac(uvB) * 0.998 + 0.001) * ONE;
			float wmix = saturate((stain - 0.8) * 2.5) * (1.0 - laid);
			float4 aA = Texture2DSampleLevel(AtlasAlb, AtlasAlbSampler, cA, lod);
			float4 aB = Texture2DSampleLevel(AtlasAlb, AtlasAlbSampler, cB, lod);
			float4 dA = Texture2DSampleLevel(AtlasDat, AtlasDatSampler, cA, lod);
			float4 dB = Texture2DSampleLevel(AtlasDat, AtlasDatSampler, cB, lod);
			float3 rat = lerp(aA.rgb, aB.rgb, wmix) * 2.0;
			float4 dd = lerp(dA, dB, wmix);
			float2 nA = dA.rg * 2.0 - 1.0, nB = dB.rg * 2.0 - 1.0;
			nB = float2(0.8 * nB.x + 0.6 * nB.y, -0.6 * nB.x + 0.8 * nB.y); // back from the turned sample
			// Not at a grazing view: a scan's relief on a surface seen edge-on only glitters (soffits, reveals).
			float ndv = smoothstep(0.12, 0.5, abs(dot(normalize(CV), normalize(VN))));
			lTilt = lerp(nA, nB, wmix) * mt2.b * lFade * ndv;
			lRatR = lerp(1.0, dd.b * 2.0, saturate(mt0.b * 2.0) * lFade);
			lCav = saturate((0.5 - dd.a) * 2.0) * mt2.a * lFade * ndv; // low spots in the scan collect dirt
			stucco *= lerp(float3(1.0, 1.0, 1.0), rat, lFade * (mt0.a > 0.5 ? 0.5 : 1.0));
			stucco *= 1.0 - 0.35 * lCav;
		}
	}
	// Aged and dusty (the table's numbers, this building's age): older walls and roofs are a little duller, dust
	// settles on what faces up (estimates).
	stucco *= lerp(1.0, mt1.b * 2.5, ageL);
	stucco = lerp(stucco, float3(0.3, 0.25, 0.18), mt1.a * ageL * 0.3 * lerp(1.0, 0.25, vertical));
}
// Photographed weathering (CARLA concrete) over the painted wall: render and stucco a little of it,
// cast concrete (5) the whole of it, as a ratio over the wall's own colour.
if (ConcreteOn > 0.5 && kind < 0.5 && (wallMat < 0.5 || (wallMat > 4.5 && wallMat < 5.5)))
{
	float3 weather = Texture2DSample(Concrete, ConcreteSampler, float2(along + seed * 5.31, -h) / 3.5).rgb / max(ConcreteMean.rgb, 0.02);
	stucco *= lerp(1.0, weather, StainMode > 0.5 ? stainK : (wallMat > 4.5 ? 1.0 : 0.45));
}
)HLSL") TEXT(R"HLSL(
// What a wall is built of, drawn over its colour: brick coursing (US modular brick, 3 courses to
// 8 in: 67.7 mm, 203 mm long with 9.5 mm joints, running bond), lap siding (127 mm exposure, the
// shadow under each butt), concrete block (406 x 203 mm), ashlar stone, cast concrete panels with
// their reveals, ribbed metal panels (305 mm). Joints and laps are filtered over the pixel's
// footprint and fade to their mean share with distance, so a far wall keeps its average colour and
// never shimmers. Walls only: trim, roofs and furniture stay as they are.
float3 rib = float3(0.0, 0.0, 0.0); // x: a rough wall (block, concrete), y: painted metal
if (wallMat > 0.5 && (kind < 0.5 || (kind > 10.5 && kind < 13.5)))
{
	float fpx = max(fwidth(along), 1e-4), fpy = max(fwidth(h), 1e-4);
	#define SC_JOINT(t, P, jw, fp) lerp(saturate((0.5 * (jw) - abs(frac((t) / (P) + 0.5) - 0.5) * (P)) / (fp) + 0.5), (jw) / (P), saturate((fp) / (jw) - 1.0))
	float3 built = stucco;
	float3 mortar = lerp(stucco, float3(0.36, 0.35, 0.33), 0.65);
	// The slope of a joint cut into the face (a recess of depth dep, its edges eased over bev): the relief the
	// raking sun shows, from the same module as the drawn joints. Gone when a pixel spans a joint's edge.
	#define SC_SLOPE(t, P, jw, bev, dep, fp) ((dep) * 6.0 * saturate((abs(frac((t) / (P) + 0.5) - 0.5) * (P) - 0.5 * (jw)) / (bev)) * (1.0 - saturate((abs(frac((t) / (P) + 0.5) - 0.5) * (P) - 0.5 * (jw)) / (bev))) / (bev) * sign(frac((t) / (P) + 0.5) - 0.5) * saturate(1.0 - (fp) / (2.0 * (bev))))
	if (wallMat < 1.5 || (wallMat > 2.5 && wallMat < 4.5))
	{
		// Unit masonry: brick 1, block 3, stone 4.
		float ch = wallMat < 1.5 ? 0.0677 : (wallMat < 3.5 ? 0.2032 : 0.305);
		float cl = wallMat < 1.5 ? 0.2032 : (wallMat < 3.5 ? 0.4064 : 0.61);
		float jw = wallMat < 3.5 ? 0.0095 : 0.012;
		float course = floor(h / ch);
		float shift = wallMat < 3.5 ? 0.5 * fmod(abs(course), 2.0) : frac(sin(course * 7.31 + seed * 91.0) * 43758.5453);
		float u = along / cl + shift;
		float rb = frac(sin(dot(float2(floor(u), course) + seed * 31.0, float2(12.9898, 78.233))) * 43758.5453);
		float spread = wallMat < 1.5 ? 0.16 : (wallMat < 3.5 ? 0.06 : 0.12);
		float varies = saturate(1.0 - max(fpx, fpy) / (0.5 * ch)); // one unit's colour, until a unit is under a pixel
		float3 unit = stucco * (1.0 + spread * (rb * 2.0 - 1.0) * varies) * 1.04;
		float jy = SC_JOINT(h, ch, jw, fpy);
		float jx = SC_JOINT(u * cl, cl, jw, fpx);
		// Stone has its own blocks and joints in the scan.
		float drawn = wallMat > 3.5 && layOn > 0.5 && AtlasOn > 0.5 ? 0.0 : 1.0;
		jx *= drawn; jy *= drawn;
		built = lerp(lerp(stucco, unit, drawn), mortar, saturate(jx + jy - jx * jy));
		// Brick and block joints are recessed 8 mm with a 4 mm eased edge; ashlar's 10 mm (estimates).
		float rdep = wallMat < 3.5 ? 0.008 : 0.01;
		bump = float2(SC_SLOPE(u * cl, cl, jw, 0.004, rdep, fpx) * (1.0 - jy), SC_SLOPE(h, ch, jw, 0.004, rdep, fpy) * (1.0 - jx)) * layOn * drawn;
		// Each unit is a little pillow: its faces domed (about 14 degrees at the edge) and tilted a little by lot, so every brick
		// catches a raking sun on one side and shades on the other (estimate).
		float fu = frac(u) - 0.5, fv = frac(h / ch) - 0.5;
		float inUnit = (1.0 - saturate(jx + jy - jx * jy)) * varies * layOn * drawn;
		bump += float2(-fu * 0.5 + (rb - 0.5) * 0.2, -fv * 0.5 + (frac(rb * 7.1) - 0.5) * 0.2) * inUnit;
		if (wallMat < 1.5 && BrickOn > 0.5)
		{
			// Photographed brick (CARLA): its bricks and joints as a ratio over the wall's own colour,
			// each building's wall shifted along the tile so neighbours do not match.
			float3 tex = Texture2DSample(Brick, BrickSampler, float2(along + seed * 7.13, -h) / 2.031).rgb;
			if (BrickTint > 0.5)
			{
				// The picture unmixed into its two colours, linear: the red brick face (its blue 0.0969 of its red, luminance
				// 0.0626) and the grey joint (0.347, 0.323, 0.309); medians of the 2048 px original. The share of joint j and
				// the light and dark of the face u come from it, the colours from the wall. Both are straight sums of the
				// picture, so its small mips give the same average. As a ratio per channel (below), the grey joint is ten
				// times bluer than the red mean: it drew cyan joints and turned a slate wall bright blue (#271).
				float j = saturate((tex.b - 0.0969 * tex.r) / 0.2759);
				float u = j < 0.9 ? clamp((dot(tex, W) - j * 0.3272) / ((1.0 - j) * 0.0626), 0.5, 1.6) : 1.0;
				built = lerp(stucco * u, mortar, j);
			}
			else built = stucco * tex / max(BrickMean.rgb, 0.02);
		}
		rib.x = wallMat > 2.5 ? 1.0 : 0.0;
	}
	else if (wallMat < 2.5)
	{
		// Lap siding: each board's face a little darker up under the board above, a shadow line
		// under each butt edge.
		float t = frac(h / 0.127);
		float d = (1.0 - t) * 0.127;
		float band = saturate((0.014 - d) / fpy + 0.5);
		float far = saturate(fpy / 0.03 - 1.0);
		built = stucco * lerp((1.0 - 0.07 * (1.0 - t)) * (1.0 - 0.32 * band), 0.93, far);
		// Each board leans out toward its butt (about 5 degrees), the butt edge a step back in.
		bump = float2(0.0, -0.09 + 0.9 * band) * (1.0 - far) * layOn;
	}
	else if (wallMat < 5.5)
	{
		// Cast concrete panels: 3 m wide, a storey tall, with 20 mm reveals.
		float panel = SC_JOINT(along, 3.0, 0.02, fpx);
		float level = SC_JOINT(h, 3.6, 0.02, fpy);
		built = stucco * (1.0 - 0.4 * saturate(panel + level - panel * level));
		bump = float2(SC_SLOPE(along, 3.0, 0.02, 0.008, 0.012, fpx), SC_SLOPE(h, 3.6, 0.02, 0.008, 0.012, fpy)) * layOn;
		rib.x = 1.0;
	}
	else
	{
		// Ribbed metal panels: a raised rib every 305 mm, its two edges in light and shade.
		float s = frac(along / 0.305) * 0.305;
		float lo = saturate((0.012 - abs(s - 0.02)) / fpx + 0.5), hi = saturate((0.012 - abs(s - 0.07)) / fpx + 0.5);
		float far = saturate(fpx / 0.03 - 1.0);
		built = stucco * lerp(1.0 + 0.12 * lo - 0.22 * hi, 0.97, far);
		bump = float2(0.7 * (lo - hi) * (1.0 - far), 0.0) * layOn;
		rib.y = 1.0;
	}
	#undef SC_JOINT
	#undef SC_SLOPE
	stucco = built;
}
)HLSL") TEXT(R"HLSL(
float3 col = stucco;
float rough = 0.88;
float wearRough = 0.0; // what the AI-painted wear does to the shine
float metal = 0.0;
float3 emis = float3(0.0, 0.0, 0.0);
// The window a room is drawn behind, set by the facade branches (rPane 0: none).
float rPane = 0.0, rx = 0.0, ry = 0.0, rBay = 1.0, rX0 = 0.0, rW = 1.0, rY0 = 0.0, rY1 = 1.0;
float rR = 0.0, rLit = 0.0, rTint = 0.0, rFy = 1e-4;
bool rShop = false;
float3 wdN = float3(0.0, 0.0, 1.0); // an opening's side: the way it faces, and how much of the pixel it is
float wdSide = 0.0, wdLit = 1.0, wdFrame = 1.0; // and the sun that reaches the plane of the glass, and what is left of the light on the frame
if (kind < 0.5 || (kind > 10.5 && kind < 13.5))
{
	// The storey height rides in the vertex alpha (2.4 m + 4 m x alpha); opaque white is the
	// usual 3.1 m. Main Street's 19th-century blocks run 4-4.5 m storeys.
	const float storey = VA > 0.995 ? 3.1 : 2.4 + 4.0 * VA;
	float level = floor(max(h, 0.0) / storey);
	float y = h - level * storey;
	FSC sc;
	float buildingKey = seed * 4096.0;
	float age = sc.Hash(float2(buildingKey, 0.0), 14.0, 0.0);
	float floorFinish = sc.Hash(float2(buildingKey, level), 31.0, 0.0);
	// Art estimates: 0.6–1.4 m of splash staining, 10–28% at the foot of the wall,
	// up to 8% paint variation between floors, and 0.70 maximum linear wall reflectance.
	float splashHeight = lerp(0.6, 1.4, smoothstep(0.75, 1.25, stain));
	float splash = (1.0 - smoothstep(0.0, splashHeight, h)) * lerp(0.10, 0.28, age) * lerp(1.0, stainK, 0.6);
	float floorFade = 1.0 - smoothstep(0.15, 0.6, fwidth(h) / storey);
	stucco *= (1.0 - splash) * lerp(0.96, lerp(0.92, 1.0, floorFinish), floorFade);
)HLSL") TEXT(R"HLSL(
	// What years do to a plain wall (4.0; the Owner: "plastiky, a bit fake, empty"). Delta UT's side walls varied
	// by 1 % across the frame where its photoreal edit varied by 80 %. All amounts are estimates, scaled by age:
	// sun fade and damp in clouds 2-7 m across, rain streaks 0.1-0.5 m wide down the face, and paint rolled over
	// graffiti and repairs in blocks that never quite match. Each fades to its mean before it is under a pixel.
	if (vertical > 0.5)
	{
		#define SC_WN(q, o) (lerp(lerp(sc.Hash(floor(q), o, 0.0), sc.Hash(floor(q) + float2(1.0, 0.0), o, 0.0), smoothstep(0.0, 1.0, frac(q).x)), lerp(sc.Hash(floor(q) + float2(0.0, 1.0), o, 0.0), sc.Hash(floor(q) + float2(1.0, 1.0), o, 0.0), smoothstep(0.0, 1.0, frac(q).x)), smoothstep(0.0, 1.0, frac(q).y)))
		float2 wq = float2(along + seed * 911.0, h);
		float fpw = max(fwidth(along), fwidth(h));
		float worn = lerp(0.35, 1.0, age);
		float cloud = 0.65 * SC_WN(wq / float2(6.7, 4.1), 3.0) + 0.35 * SC_WN(wq / float2(2.3, 1.7), 4.0);
		// The painted wear carries the stains; the drawn clouds and streaks below then only vary it from stretch to stretch.
		const float drawn = lerp(1.0, 0.45, saturate(WearOn)) * stainK;
		stucco *= 1.0 + (cloud - 0.5) * 0.55 * worn * drawn;
		[branch] if (WearOn > 0.0)
		{
			FWR wr;
			// Render and block: streaked stucco, or old peeling paint on one building in three; cast concrete its own;
			// brick and stone soot; siding and metal only a little of it (shares are estimates).
			float wk = sc.Hash(float2(buildingKey, 5.0), 71.0, 0.0);
			float wt = wallMat > 4.5 && wallMat < 5.5 ? 1.0 : ((wallMat < 0.5 || (wallMat > 2.5 && wallMat < 3.5)) ? (wk < (StainMode > 0.5 ? (age > 0.75 ? 0.12 : 0.0) : 0.33) ? 2.0 : 0.0) : 3.0);
			float ws = StainMode > 0.5 ? stainK : (((wallMat > 1.5 && wallMat < 2.5) || wallMat > 5.5) ? 0.4 : 0.9);
			float3 wc = wr.Wall(Wear, WearSampler, wt, float2(along, -h), lerp(5.0, 7.5, frac(wk * 7.7)) * (StainMode > 0.5 ? 0.6 : 1.0), wk, cloud, WearOn * ws * lerp(0.45, 1.0, age));
			stucco *= wc;
			wearRough = (wr.Light - 0.5) * 0.16; // damp and grime lie smoother than dry chalky paint (estimate)
		}
		// Faded paint also loses its colour.
		stucco = lerp(stucco, dot(stucco, W).xxx * float3(1.03, 1.0, 0.95), saturate((cloud - 0.45) * 1.6) * 0.45 * worn * stainK);
		// Rain streaks: each a column with its own start, strength and wander, strongest on the dirty stretches.
		float wander = 0.12 * (SC_WN(float2(wq.x * 0.9, h * 0.7), 5.0) - 0.5);
		float fine = SC_WN(float2((wq.x + wander) / 0.22, h / 5.0), 6.0);
		float broad = SC_WN(float2((wq.x + wander) / 0.9, h / 7.0), 7.0);
		float dirty = smoothstep(0.35, 0.8, SC_WN(float2(wq.x / 5.3, 0.5), 8.0));
		float streakF = lerp(0.3, smoothstep(0.52, 0.85, fine), saturate(1.5 - fpw / 0.15)) * 0.6 + smoothstep(0.5, 0.9, broad) * 0.4;
		stucco *= lerp(float3(1.0, 1.0, 1.0), float3(0.60, 0.57, 0.53), streakF * lerp(0.25, 1.0, dirty) * worn * drawn);
		// Damp and soil climb the foot of the wall to an uneven line.
		float climb = (0.25 + 0.9 * SC_WN(float2(wq.x / 1.1, 0.5), 9.0)) * (StainMode > 0.5 ? 0.5 : 1.0);
		stucco *= lerp(float3(1.0, 1.0, 1.0), float3(0.62, 0.56, 0.48), (1.0 - smoothstep(0.1 * climb, climb, h)) * 0.65 * worn * lerp(1.0, stainK, 0.7));
		// Paint-overs, on render, block and concrete: one 7 m stretch in three has a rolled block.
		if (wallMat < 0.5 || (wallMat > 2.5 && wallMat < 3.5) || (wallMat > 4.5 && wallMat < 5.5))
		{
			float pc = floor(wq.x / 7.0);
			float4 pr = float4(sc.Hash(float2(pc, 1.0), 41.0, 0.0), sc.Hash(float2(pc, 2.0), 41.0, 0.0), sc.Hash(float2(pc, 3.0), 41.0, 0.0), sc.Hash(float2(pc, 4.0), 41.0, 0.0));
			float2 ps = float2(0.6 + 1.6 * pr.y, 0.4 + 0.7 * pr.z);
			float2 pp = abs(float2(wq.x - pc * 7.0 - lerp(2.3, 4.7, pr.w), h - 0.5 - ps.y - 0.5 * pr.w)) - ps;
			float roll = 0.07 * (SC_WN(wq / 0.16, 10.0) - 0.5); // the roller's ragged edge
			float paintOver = saturate(0.5 - (max(pp.x, pp.y) + roll) / max(fpw, 0.01)) * step(pr.x, StainMode > 0.5 ? (StainMode > 1.5 ? -1.0 : 0.03 * worn) : 0.34 * worn + 0.08);
			stucco = lerp(stucco, VC.rgb * (pr.y < 0.5 ? float3(0.80, 0.79, 0.78) : float3(1.10, 1.09, 1.05)), paintOver * 0.85);
		}
		#undef SC_WN
	}
	stucco *= min(1.0, 0.70 / max(max(stucco.r, max(stucco.g, stucco.b)), 1e-4));
)HLSL");
		// The windows. One literal may hold 65,535 bytes and a character here is two (C2026), so the wall shader is three,
		// joined where the node is made.
		const TCHAR* BuildingCodeWindows = TEXT(R"HLSL(
	float bayW = 2.5 + 0.8 * frac(seed * 7.13);
	float x = frac(along / bayW + 0.5) * bayW;
	float winW = bayW * (0.46 + 0.16 * frac(seed * 3.71));
	float x0 = 0.5 * (bayW - winW);
	float y0 = 0.95, y1 = storey - 0.68;
	bool shop = kind > 10.5 && kind < 12.5 && level < 0.5;
	if (shop)
	{
		bayW = 3.6; x = frac(along / bayW + 0.5) * bayW; winW = 3.1; x0 = 0.25; y0 = 0.35; y1 = storey - 0.45;
	}
	const bool wd1 = WallDepth > 0.5 && vertical > 0.5, wd2 = wd1 && WallDepth > 1.5;
	// How far the glass stands back, metres: a face brick is 3 5/8 in (92 mm) thick and the frame stands behind it; block and
	// cast walls about the same, stone more, stucco, siding and sheet metal less (estimates), +-15 % by building.
	float wdD = (wallMat < 0.5 ? 0.09 : (wallMat < 1.5 ? 0.12 : (wallMat < 2.5 ? 0.035 : (wallMat < 3.5 ? 0.12 : (wallMat < 4.5 ? 0.18 : (wallMat < 5.5 ? 0.15 : 0.05)))))) * lerp(0.85, 1.15, frac(seed * 19.7));
	float shopDoor = 0.0;
	float winBay = bayW; // the stretch of wall this pane is averaged over far off
	float shopBay = floor(along / bayW + 0.5);
	const bool wdShop = shop && wd2 && UV2.x > 1.8;
	if (wdShop)
	{
		// Whole bays from end to end of the front, about 3.6 m each; every second one has the shop's door between two narrow
		// panes (OsdsWallDepth::ShopDoors works out the same, and opens the plinth there).
		float bays = max(floor(2.0 * UV2.x / 3.6 + 0.5), 1.0);
		bayW = 2.0 * UV2.x / bays;
		shopBay = clamp(floor((along + UV2.x) / bayW), 0.0, bays - 1.0);
		x = along + UV2.x - shopBay * bayW;
		winW = bayW - 0.5;
		winBay = bayW;
		wdD = 0.13;
		if (bays < 1.5 || fmod(shopBay + floor(seed * 4096.0 + 0.5), 2.0) < 0.5)
		{
			float cx = x - 0.5 * bayW;
			if (abs(cx) < 0.6) { shopDoor = 1.0; x0 = 0.5 * bayW - 0.55; winW = 1.1; y0 = 0.02; wdD = 0.45; winBay = 1.2; }
			else { winW = 0.5 * bayW - 0.9; x0 = cx < 0.0 ? 0.25 : 0.5 * bayW + 0.65; winBay = 0.5 * bayW - 0.6; }
		}
	}
	// The wall's role (the fraction of UV1.x, OsdsWindowRole): the share of its bays that
	// have a window, the same bays up every storey (side and back walls 0-60 %, garages none), and
	// on houses the windows in pairs, 0.3 m apart. No fraction: every bay, as on a street front.
	float roleF = UV1.x - kind;
	float keepWin = 1.0;
	if (roleF > 0.005 && !shop)
	{
		float code = floor(roleF * 48.0);
		float share = fmod(code, 10.0) / 9.0;
		float bay = floor(along / bayW + 0.5);
		bool pairs = code > 9.5;
		float key = pairs ? floor(bay * 0.5) : bay;
		// In whole numbers, as the tile builder works it out (OsdsWindowRole::HasWindow): the real frames stand round these panes.
		uint ka = uint(int(key) + 28900) % 289u;
		uint kc = (ka * ka * 34u + ka + uint(seed * 4096.0 + 0.5)) % 289u;
		float rk = (float((kc * kc * 34u + kc) % 289u) + 0.5) / 289.0;
		keepWin = share > 0.995 ? 1.0 : step(rk, share);
		if (pairs) x0 = fmod(abs(bay), 2.0) < 0.5 ? bayW - winW - 0.15 : 0.15;
	}
	// No window is cut by the wall's end (UV2.x: half the facade's span; 0.5 where none is given).
	if (!shop && UV2.x > 0.6)
	{
		float w0 = (floor(along / bayW + 0.5) - 0.5) * bayW + x0;
		keepWin *= step(-UV2.x + 0.12, w0) * step(w0 + winW, UV2.x - 0.12);
	}
	// Edges filtered over the pixel's footprint: a window a few pixels across (down the
	// street) must not alias into a speckle under the temporal jitter.
	float fx = max(fwidth(along), 1e-4), fy = max(fwidth(h), 1e-4), fm = max(fx, fy);
	float inWin = saturate((x - x0) / fx + 0.5) * saturate((x0 + winW - x) / fx + 0.5) * saturate((y - y0) / fy + 0.5) * saturate((y1 - y) / fy + 0.5) * step(0.0, h);
	// Far away (a pixel wider than half a window) the four edge filters multiply down to almost
	// nothing and a facade turned plain wall colour (flat grey towers in Detroit): there the
	// window's share of its bay and storey instead, so a far facade keeps its glass.
	float winSize = max(min(winW, y1 - y0), 0.1);
	float farWin = saturate((2.0 * fm - winSize) / winSize);
	inWin = lerp(inWin, (winW / winBay) * saturate((y1 - y0) / storey) * step(0.0, h), farWin);
	inWin *= keepWin;
	// Into the opening: from here gx, gy are where the ray meets the glass.
	float gx = x, gy = y;
	float glassK = 1.0;
	float3 sideC = stucco;
	float3 wV = -normalize(CV), wN = normalize(VN);
	float3 wT = normalize(cross(float3(0.0, 0.0, 1.0), wN) + float3(1e-5, 1e-5, 0.0));
	wT *= dot(ddx(LP), wT) * ddx(along) + dot(ddy(LP), wT) * ddy(along) < 0.0 ? -1.0 : 1.0; // along runs +T
	[branch] if (wd1 && inWin > 0.0)
	{
		FWD wd;
		float2 lo = float2(x0, y0), hi = float2(x0 + winW, y1);
		float3 rd = float3(dot(wV, wT), wV.z, max(-dot(wV, wN), 0.03));
		wd.Trace(float2(x, y), lo, hi, rd, wdD, float2(fx, fy), farWin);
		gx = wd.g.x; gy = wd.g.y; glassK = wd.glass;
		wdSide = inWin * (1.0 - glassK);
		// Which way that side faces, leaning out a little: light from the street reaches it, the depth of the slot does not.
		wdN = normalize(wN * 0.4 + (wd.jamb > 0.5 ? wT * (1.0 - 2.0 * wd.up) : float3(0.0, 0.0, 2.0 * wd.up - 1.0)));
)HLSL") /* one wide literal holds about 8,000 characters (C2026) */ TEXT(R"HLSL(
		// The wall's own stuff turns the corner; the sill is a pale slab. Less sky deeper in, least under the head (estimates).
		sideC = stucco;
		if (wd.jamb < 0.5 && wd.up > 0.5) sideC = 0.45 * stucco + float3(0.27, 0.255, 0.23) * min(1.0, 1.6 * dot(stucco, W) + 0.35);
		sideC *= wd.jamb > 0.5 ? lerp(0.95, 0.60, wd.inward) : (wd.up > 0.5 ? lerp(1.0, 0.70, wd.inward) : lerp(0.75, 0.45, wd.inward));
		// The shadow the head and the jamb throw into the opening. The shadow maps see a flat wall, so it is worked out here: only
		// under a clear sun, read from the daylight on the ground (Day, of 90 klx) against what the sun's height would give. (Not under about 15 degrees: Day stops at 0.2 there and cannot tell a cloud.)
		float3 sunD = ResolvedView.AtmosphereLightDirection[0].xyz;
		float clear = smoothstep(0.45, 0.8, Day / max(sunD.z * 1.1, 0.25)) * smoothstep(0.2, 0.35, sunD.z) * (1.0 - farWin);
		float3 sunL = float3(dot(sunD, wT), sunD.z, dot(sunD, wN));
		wdLit = 1.0 - clear * (1.0 - wd.Sun(wd.g, wdD, lo, hi, sunL, float2(fx, fy)));
		wdFrame = lerp(1.0, lerp(0.4, 1.0, wdLit), saturate(4.0 * sunL.z)); // a wall turned from the sun has no sun to lose
		float in1 = wd.inward * wdD;
		sideC *= lerp(1.0, wd.Sun(float2(x, y) + rd.xy * (in1 / rd.z), in1, lo, hi, sunL, float2(fx, fy)), clear * 0.6 * saturate(4.0 * dot(wdN, sunD))); // a side turned from the sun is dark by itself
	}
	float edge = min(min(gx - x0, x0 + winW - gx), min(gy - y0, y1 - gy));
	// Frames and mullions thinner than a pixel fade to their share of the window.
	float thin = saturate(1.5 - fm / 0.06);
	float frame = inWin * lerp(0.15, saturate((0.055 - edge) / fm + 0.5), thin);
	float mullion = inWin * lerp(0.05, saturate((0.025 - abs(gx - (x0 + 0.5 * winW))) / fx + 0.5), thin) * (shop ? 0.0 : 1.0);
	if (wd2)
	{
		if (!shop)
		{
			// Sash windows that slide up, with a rail across the middle: most on brick and siding, some elsewhere; the rest slide
			// sideways (the upright above) or, one building in seven, are a single pane (shares are estimates).
			float wtype = frac(seed * 23.17);
			float hung = step(wtype, wallMat > 0.5 && wallMat < 2.5 ? 0.62 : 0.25);
			float rail = inWin * lerp(0.05, saturate((0.03 - abs(gy - 0.5 * (y0 + y1))) / fy + 0.5), thin);
			mullion = lerp(mullion * step(wtype, 0.86), rail, hung);
		}
		else
		{
			// A shop front: a bar at the door's head, 2.2 m, an upright in the wide panes, and on the door a kick rail and a pull.
			float bars = y1 > 2.7 ? saturate((0.03 - abs(gy - 2.2)) / fy + 0.5) : 0.0;
			bars = max(bars, winW > 2.0 ? saturate((0.025 - abs(gx - x0 - 0.5 * winW)) / fx + 0.5) : 0.0);
			bars = max(bars, shopDoor * saturate((0.27 - gy) / fy + 0.5));
			bars = max(bars, shopDoor * saturate((0.10 - min(gx - x0, x0 + winW - gx)) / fx + 0.5) * step(gy, 2.2));
			mullion = inWin * lerp(0.08, bars, thin);
		}
	}
	frame = saturate(frame + mullion) * glassK;
	float reveal = inWin * glassK * (1.0 - smoothstep(0.0, wd1 ? 0.25 : 0.14, y1 - gy));
	float2 cell = float2(shop ? shopBay : floor(along / bayW + 0.5), level);
	float r = frac(sin(dot(cell + seed * 17.0, float2(12.9898, 78.233))) * 43758.5453);
	// The pane itself has next to no diffuse colour: what it shows is the street's reflection
	// (its specular) and the room behind it (emissive, below). One window in four is tinted.
	float tinted = step(0.72, r);
	float3 glass = lerp(float3(0.006, 0.007, 0.008), VC.rgb * 0.12, tinted * 0.55);
	float pane = max(inWin * glassK - frame, 0.0);
	if (!wd1) pane = inWin * (1.0 - frame);
	col = lerp(stucco, glass, pane);
	// Brick stands on end over a window (a soldier course, 203 mm), on brick buildings old and new (three in five: estimate).
	if (wd2 && wallMat > 0.5 && wallMat < 1.5 && !shop && frac(seed * 41.3) < 0.6)
	{
		float2 hp = float2(x - x0 + 0.1, y - y1);
		float on = saturate(hp.x / fx + 0.5) * saturate((winW + 0.2 - hp.x) / fx + 0.5) * saturate(hp.y / fy + 0.5) * saturate((0.203 - hp.y) / fy + 0.5) * keepWin * (1.0 - inWin) * saturate(1.5 - fm / 0.1);
		FWD wj;
		float jo = max(wj.Joint(hp.x, 0.0677, 0.0095, fx), wj.Joint(hp.y - 0.203, 0.203, 0.0095, fy));
		float lot = frac(sin(floor(hp.x / 0.0677 + 0.5) * 12.9898 + seed * 91.0) * 43758.5453) * 2.0 - 1.0;
		float3 brick = VC.rgb * 0.9 * (1.0 + 0.16 * lot * saturate(1.5 - fx / 0.034));
		col = lerp(col, lerp(brick, lerp(brick, float3(0.36, 0.35, 0.33), 0.65), jo), on);
	}
	// Dry runoff marks trace the ends of real sills. Their width, reach and strength are
	// art estimates and vary by bay. Filter the narrow marks before they fall below a pixel.
	float below = y0 - y;
	float runLength = lerp(0.40, 0.90, frac(r * 7.9));
	float drainage = saturate(below / runLength);
	float width = lerp(0.10, 0.03, drainage);
	float drift = (r - 0.5) * 0.16 * drainage;
	float leftRun = abs(x - x0 - winW * 0.12 - drift);
	float rightRun = abs(x - x0 - winW * 0.88 + drift);
	float distanceToRun = min(leftRun, rightRun);
	float across = 1.0 - smoothstep(0.0, width + fx, distanceToRun);
	float under = saturate(below / fy + 0.5) * (1.0 - smoothstep(0.0, 1.0, drainage));
	float strength = lerp(0.12, 0.34, age) * lerp(0.2, 1.0, frac(r * 5.3)) * max(1.0 - BrushOn, wd1 ? 0.5 : 0.0);
	float streak = across * under * strength * keepWin * (1.0 - inWin) * saturate(width / fx);
	col *= 1.0 - streak;
	// And a soft grey apron under the whole sill, where the rain drips off it (3-12 % by age and material: estimate).
	if (wd1 && !shop)
	{
		float apron = saturate((min(x - x0, x0 + winW - x) + 0.1) / 0.12) * saturate(below / fy + 0.5) * (1.0 - smoothstep(0.0, lerp(0.5, 1.1, frac(r * 3.1)), below));
		col *= 1.0 - apron * keepWin * lerp(0.05, 0.22, age) * lerp(0.4, 1.0, frac(r * 6.7)) * saturate(stainK * 1.5);
	}
)HLSL") TEXT(R"HLSL(
	// What hangs on a plain wall: a bay left without a window at street level may hold a steel service door, an
	// electric meter with its conduit, or a louvred vent (the share and sizes are estimates; a door is 0.91 x
	// 2.03 m, the usual US hollow-metal size). Flat paint with a drawn shadow line: free next to real parts.
	// (Role code 10, no windows and "pairs": a foot of wall the ground climbs, which has none of these.)
	if (roleF > 0.005 && abs(floor(roleF * 48.0) - 10.0) > 0.5 && !shop && level < 0.5 && keepWin < 0.5 && vertical > 0.5 && h > 0.0)
	{
		float wbay = floor(along / bayW + 0.5);
		float pick = sc.Hash(float2(wbay, buildingKey), 57.0, 0.0), tone = sc.Hash(float2(wbay, buildingKey), 58.0, 0.0);
		float cx = x - bayW * 0.5;
		#define SC_BOX(px, py, hx, hy) (saturate(((hx) - abs(px)) / fx + 0.5) * saturate(((hy) - abs(py)) / fy + 0.5))
		float part = 0.0, dark = 0.0;
		float3 pcol = float3(0.30, 0.31, 0.31);
		if (pick < 0.20)
		{
			part = SC_BOX(cx, h - 1.04, 0.51, 1.04);
			pcol = tone < 0.4 ? VC.rgb * 0.55 : (tone < 0.7 ? float3(0.17, 0.12, 0.09) : float3(0.33, 0.34, 0.33));
			dark = part - SC_BOX(cx, h - 1.015, 0.455, 1.015);                        // the frame's gap
			dark = max(dark * 0.55, SC_BOX(cx - 0.37, h - 1.0, 0.05, 0.025));           // the lever
			pcol *= lerp(0.6, 1.0, smoothstep(0.0, 0.5, h)) * lerp(0.9, 1.05, grain);   // kicked and scuffed at the foot
		}
		else if (pick < 0.42)
		{
			float box = SC_BOX(cx, h - 1.5, 0.15, 0.24), pipe = SC_BOX(cx, h - 2.4, 0.025, 0.9);
			part = saturate(box + pipe);
			float2 dial = float2(cx, h - 1.58);
			dark = max(SC_BOX(cx - 0.02, h - 1.23, 0.15, 0.03) * (1.0 - box) * 0.6, saturate((0.085 - length(dial)) / fm + 0.5) * 0.45);
			part = max(part, SC_BOX(cx - 0.02, h - 1.23, 0.15, 0.03) * 0.6);
		}
		else if (pick < 0.56)
		{
			part = SC_BOX(cx, h - 2.35, 0.36, 0.22);
			dark = part * lerp(0.4, step(0.5, frac(h / 0.055)) * 0.8, saturate(1.5 - fy / 0.02));
			// Rust and grime below it.
			col *= 1.0 - 0.3 * SC_BOX(cx, h - 1.55, 0.3, 0.6) * smoothstep(0.95, 2.1, h) * lerp(0.5, 1.0, stain);
		}
		#undef SC_BOX
		part *= 1.0 - inWin;
		col = lerp(col, pcol * (1.0 - 0.85 * saturate(dark / max(part, 0.01))), part);
	}
	// Frames: pale on a pale wall, a dark bronze on a dark one (white frames on brick read as a
	// glowing grid by day).
	float3 frameC = lerp(float3(0.26, 0.25, 0.23), float3(0.75, 0.75, 0.72), saturate(dot(VC.rgb, W) * 2.5));
	// A shop's frames are aluminium, dark bronze or bare, whatever the wall (half and half: estimate).
	if (wd2 && shop) frameC = frac(seed * 37.9) < 0.5 ? float3(0.045, 0.038, 0.032) : float3(0.42, 0.42, 0.41);
	frameC *= wdFrame;
	col = lerp(col, frameC, frame);
	col *= 1.0 - 0.45 * reveal * (wd1 ? 0.7 : 1.0 - frame);
	// The posts between a shop's door and its side panes, and then the opening's own sides.
	if (wdShop && winW < 2.0)
	{
		float post = saturate((0.60 + 0.5 * fx - abs(abs(x - 0.5 * bayW) - 0.6) - 0.55) / fx) * saturate(0.1 / fx) * saturate((y1 - y) / fy + 0.5) * keepWin * (1.0 - inWin);
		col = lerp(col, frameC, post);
	}
	col = lerp(col, wallMat > 1.5 && wallMat < 2.5 && !shop ? sideC * 0.4 + frameC * 0.5 : sideC, wdSide);
	// A narrow sill and its contact shadow. Filter against the same pixel footprint
	// as the pane and fade out before the trim becomes subpixel (art estimates).
	float sillSpan = saturate((min(x - x0, x0 + winW - x) + 0.08) / fx + 0.5) * keepWin * thin;
	float sillLip = saturate((0.032 - abs(below - 0.032)) / fy + 0.5);
	float underSill = saturate((below - 0.064) / fy + 0.5) * saturate(1.0 - (below - 0.064) / 0.14);
	col = lerp(col, 0.45 * stucco + float3(0.27, 0.255, 0.23), sillSpan * sillLip);
	col *= 1.0 - 0.42 * sillSpan * underSill;
	rough = lerp(0.9, 0.04, pane);
	float lit = shop ? step(r, 0.72) : step(r, 0.36);
	rough = lerp(rough, 0.95, pane * lit * Lights); // a lit room shows its light, not a noisy mirror

	rPane = pane; rx = gx; ry = gy; rBay = bayW; rX0 = x0; rW = winW; rY0 = y0; rY1 = y1;
	rR = r; rLit = lit; rTint = tinted; rFy = fy; rShop = shop;
	// Art Deco street fronts at night: coloured uplights at the foot of the facade, one
	// every 3.6 m, washing the stucco (about 310 lux at the base, falling off upward), on
	// three hotels in five; pink, violet, cyan, teal or warm white per hotel.
	if (kind > 11.5)
	{
		float pick = frac(seed * 13.37);
		float3 tints[5] = { float3(1.0, 0.22, 0.62), float3(0.55, 0.28, 1.0), float3(0.18, 0.75, 1.0), float3(0.15, 1.0, 0.72), float3(1.0, 0.72, 0.45) };
		float3 wc = tints[(int)floor(frac(seed * 5.71) * 4.999)];
		float fx = (frac(along / 3.6) - 0.5) * 3.6;
		float spread = 0.28 + 0.2 * max(h, 0.0);
		float cone = exp(-(fx * fx) / (spread * spread));
		float fall = exp(-max(h, 0.0) / 5.0) * smoothstep(0.05, 0.5, h);
		emis += step(pick, 0.6) * Lights * stucco * wc * 100.0 * cone * fall * (1.0 - pane);
	}
}
)HLSL");
		const TCHAR* BuildingCodeRest = TEXT(R"HLSL(
else if (kind < 1.5) { col *= lerp(0.78, 1.0, smoothstep(0.0, 1.2, h)); rough = 0.86; }
else if (kind < 2.5) { col = layOn > 0.5 ? stucco * lerp(1.0, grain, 0.25) : VC.rgb * lerp(1.0, grain, 0.35); rough = 0.93; }
else if (kind < 3.5) { col = VC.rgb * 0.55 + 0.35; rough = 0.25; emis = VC.rgb * (300.0 + 2500.0 * Lights); }
else if (kind < 4.5)
{
	float bars = step(frac(along / 1.8), 0.035) + step(abs(h - 2.75), 0.04);
	bars = saturate(bars);
	col = lerp(float3(0.006, 0.007, 0.008), float3(0.75, 0.75, 0.72), bars);
	rough = lerp(0.04, 0.5, bars);
	// A lobby or cafe behind the porch glass, lit all day like a shop (a few closed at night).
	float pr = frac(sin(dot(float2(floor(along / 1.8), 0.0) + seed * 17.0, float2(12.9898, 78.233))) * 43758.5453);
	rPane = 1.0 - bars; rx = frac(along / 1.8) * 1.8; ry = h; rBay = 1.8; rX0 = 0.0; rW = 1.8; rY0 = 0.0; rY1 = 2.75;
	rR = pr; rLit = step(pr, 0.72); rTint = 0.0; rFy = max(fwidth(h), 1e-4); rShop = true;
	rough = lerp(rough, 0.95, rPane * rLit * Lights);
}
else if (kind < 5.5) { col = VC.rgb * lerp(1.0, grain, 0.25); rough = 0.5; }
else if (kind < 6.5) { col = VC.rgb * lerp(1.0, grain, 0.12); rough = 0.42; metal = 0.6; }
else if (kind < 7.5)
{
	float ring = smoothstep(0.7, 0.95, frac(h / 0.085 + 0.25 * sin(along * 6.2832)));
	col = VC.rgb * lerp(1.0, grain, 0.3) * (1.0 - 0.32 * ring) * lerp(0.8, 1.0, saturate(h / 1.5));
	rough = 0.95;
}
else if (kind < 8.5) { col = float3(0.8, 0.78, 0.72); rough = 0.2; emis = Lights * float3(1.0, 0.8, 0.58) * 9000.0; }
else if (kind < 9.5) { col = float3(0.03, 0.045, 0.05); rough = 0.05; }
// Painted metal panels are smoother than render, block and concrete rougher (not the glass).
rough = lerp(rough, lerp(0.95, 0.5, rib.y), saturate(rib.x + rib.y) * (1.0 - rPane));
rough = saturate(rough + wearRough * (1.0 - rPane));
// ---- Corners (4.0; the Owner: buildings' edges were "too hard and perfect"). UV2 (OsdsWallCorner): x half the
// facade's span (along runs -x..x), y its two ends' flags (1 start outside, 2 start inside, 4 and 8 the end; 16:
// along runs against up x normal).
// No real arris is a ruled line. Stucco is formed over a corner bead (bullnose beads: 3/4 in, 19 mm radius) and
// cast concrete over a 3/4 in chamfer strip; brick, block and stone arrises are worn a few mm, siding meets a
// corner board, metal panels a folded trim (estimates). The rounded arris turns the normal toward the other face,
// so a corner catches the sun over a few pixels instead of one; its paint chips, hands and bumpers grime its
// foot, and an inside corner holds dirt (estimates).
float cTilt = 0.0, cMirror = 1.0; // the normal's lean along the wall (+ toward the end)
float cFlags = round(UV2.y);
if (EdgeWear > 0.5 && cFlags > 0.5 && vertical > 0.5 && (kind < 1.5 || (kind > 10.5 && kind < 13.5)))
{
	float cHalf = UV2.x;
	float cdS = along + cHalf, cdE = cHalf - along; // metres to the facade's start and end
	float cfS = fmod(cFlags, 4.0), cfE = floor(fmod(cFlags, 16.0) / 4.0);
	cMirror = cFlags > 15.5 ? -1.0 : 1.0;
	float cVexS = step(0.5, cfS) * step(cfS, 1.5), cCaveS = step(1.5, cfS);
	float cVexE = step(0.5, cfE) * step(cfE, 1.5), cCaveE = step(1.5, cfE);
	// Render and concrete 19 mm; brick, block and stone 8; siding 6; metal 4.
	float cRad = (wallMat < 0.5 || (wallMat > 4.5 && wallMat < 5.5)) ? 0.019 : (wallMat < 1.5 || wallMat > 2.5 && wallMat < 4.5 ? 0.008 : (wallMat < 2.5 ? 0.006 : 0.004));
	// The arris wanders up the corner over 10-30 cm (plaster and worn masonry are never straight; estimate +-40 %).
	// The grain texture is 1024 texels a repeat: h * 0.05 puts a texel every 2 cm up the corner.
	float cWob = dot(Texture2DSampleLevel(Grain, GrainSampler, float2(h * 0.05, seed * 11.0 + 0.37), 3).rgb, W) / meanL;
	cRad *= lerp(0.6, 1.4, saturate(cWob - 0.5));
	float cFp = max(fwidth(along), 1e-4);
	float cVis = saturate(1.5 - cFp / cRad); // gone once the round is under a pixel
	// A quarter round of radius cRad on the mesh's sharp corner: on this face the normal turns up to 45 degrees,
	// sin(turn) = 1 - d / cRad.
	float cAS = min(asin(saturate(1.0 - cdS / cRad)), 0.7854) * cVexS;
	float cAE = min(asin(saturate(1.0 - cdE / cRad)), 0.7854) * cVexE;
	cTilt = (tan(cAE) - tan(cAS)) * cVis * (1.0 - rPane);
	float cdV = min(lerp(1e4, cdS, cVexS), lerp(1e4, cdE, cVexE)); // to the nearest outside corner
	float cdC = min(lerp(1e4, cdS, cCaveS), lerp(1e4, cdE, cCaveE)); // to the nearest inside corner
	// Chips along an outside arris, most within reach of hands and bumpers: the render shows grey under the paint,
	// masonry its broken face. Spots 1-4 cm into the face; faded where they would be under a pixel.
	// A texel every 5 mm up the corner, read at mip 1: chips 1-4 cm tall.
	float cChipN = dot(Texture2DSampleLevel(Grain, GrainSampler, float2(h * 0.2, seed * 7.7 + 0.11), 1).rgb, W) / meanL;
	float cReach = lerp(1.0, 0.35, smoothstep(1.0, 2.5, h));
	float cChip = (1.0 - smoothstep(0.01, 0.04, cdV)) * smoothstep(1.12, 1.4, cChipN) * cReach * saturate(1.5 - cFp / 0.02);
	float3 cUnder = wallMat < 0.5 ? float3(0.42, 0.41, 0.38) : col * 0.8;
	col = lerp(col, cUnder, cChip * 0.6 * (1.0 - rPane));
	rough = lerp(rough, min(rough + 0.1, 1.0), cChip);
	// Grime at an outside corner's foot (10 % darker under 0.3-1.6 m) and in an inside corner (10 % within 0.3 m).
	float cGrime = (1.0 - smoothstep(0.0, 0.12, cdV)) * (1.0 - smoothstep(0.3, 1.6, h)) * 0.10 + (1.0 - smoothstep(0.0, 0.3, cdC)) * 0.10;
	// Weathering band up the whole outside corner: wind eddies at the edge drop dirt and rain wets it longest, so the
	// last 0.25 m of each face reads darker from the street (8-10 % in screen values, full from 0.2 m; estimate from
	// photos of render and brick corners). The colour here is linear, and the tone curve's shoulder flattens a sunlit
	// wall: on screen 10 % linear measured 3-4 % darker, 16 % measured 5 % (Marietta, about 40 m); 22 % is for 6-8 %.
	// No fade with distance: it is a colour change a quarter of a metre wide, still several pixels at 60 m, which is
	// what makes a corner read as an object rather than a ruled line.
	float cBand = (1.0 - smoothstep(0.2, 0.26, cdV)) * 0.22;
	col *= (1.0 - cGrime * (1.0 - rPane)) * (1.0 - cBand * (1.0 - rPane));
}
// Grazing sheen (the rule in AsphaltCode): a rough, porous face shadows its own low-angle highlight.
float spec = lerp(0.5, 0.2, smoothstep(0.6, 0.85, rough) * (1.0 - rPane));
if (layOn > 0.5)
{
	// The knowledge's roughness, moved by the scan's own variation and by age (dust roughens), and the wet
	// response (the table's wet roughness and darkening) while the weather feed says it is raining.
	float r0 = clamp(mt0.g * lRatR, 0.05, 1.0);
	r0 = lerp(r0, 1.0, mt1.a * ageL * 0.3);
	float wetL = saturate(Wet);
	r0 = lerp(r0, mt1.g, wetL);
	// Unglazed mineral walls (concrete, render, brick, stone) are matte, roughness about 0.8-0.95
	// (estimate); a low table value or scan ratio made concrete boxes shine (the Owner, 2026-12-12).
	// Metals and glazes (F0 above a dielectric's 0.04; mt0.r is F0 x 10) keep theirs.
	// The floor is the table's (OsdsMaterialLayer::MatteFloor). Water runs off a wall; a roof stays wetter. Bare
	// metal dulls with age (estimates).
	float rMin = mt0.a / 0.4;
	if (mt0.a < 0.5) r0 = max(r0, lerp(rMin, 0.5, wetL * (1.0 - vertical)));
	else r0 = max(r0, lerp(0.45, 0.65, ageL));
	rough = lerp(r0, rough, rPane); // the panes keep their glass roughness
	col *= lerp(1.0, mt1.r * 2.5, wetL * (1.0 - rPane));
	metal = step(0.5, mt0.a) * (1.0 - rPane);
	float porous = smoothstep(0.5, 0.8, r0) * (1.0 - 0.5 * wetL);
	spec = mt0.a > 0.5 ? 0.5 : saturate(mt0.r * 0.1 / 0.08) * lerp(1.0, 0.4, porous) * (1.0 - 0.5 * lCav);
}
if (MatOn > 0.5 && rPane > 0.0)
{
	// A pane reflects what the glass row says: F0 of each of its two surfaces (0.043), so about 8 % outdoors
	// (Vitro, exterior reflectance of tinted units 7-11 %).
	float4 mtG = Texture2DSampleLevel(MatTab, MatTabSampler, float2(0.1667, 16.5 / 32.0), 0);
	spec = lerp(spec, saturate(mtG.r * 0.1 * 2.0 / 0.08), rPane);
}
Spec = spec;
)HLSL") TEXT(R"HLSL(
// Behind any window (set above), a room traced in the shader (interior mapping): the cell
// is the bay across, the storey up and 4-6 m deep (a shop 7-9 m).
if (rPane > 0.0)
{
	// The view ray from the pane meets the back wall, a side wall, the floor or the ceiling,
	// so the room moves with parallax as the car passes.
	float3 V = -normalize(CV);
	float3 N = normalize(VN);
	float3 T = normalize(cross(float3(0.0, 0.0, 1.0), N) + float3(1e-5, 1e-5, 0.0));
	T *= dot(ddx(LP), T) * ddx(along) + dot(ddy(LP), T) * ddy(along) < 0.0 ? -1.0 : 1.0; // along runs +T
	float3 rd = float3(dot(V, T), V.z, max(-dot(V, N), 0.03));
	// The ceiling is over the window's head: in a tall storey (a 4 m shop front, glass to 3.55 m) the
	// pane above a 3 m ceiling traced backwards out of the room (t < 0) and the daylight term grew
	// with exp(+depth): a white bar across the top of every shop window, blown out from far off,
	// where the view is nearly level (Bronx playtest 2026-12-13).
	float ceilH = max(rShop ? 3.0 : 2.8, rY1 + 0.12);
	if (RoomsOn > 0.5 && rShop)
	{
		// A shop runs behind several panes: 6.5 m wide (estimate), not a closet behind each pane.
		float unit;
		if (WallDepth > 1.5 && kind > 10.5 && UV2.x > 1.8)
		{
			// With depth, two of the front's bays: its walls stand behind the piers and it has one door.
			unit = floor((along + UV2.x) / (2.0 * rBay));
			rx += along + UV2.x - frac((along + UV2.x) / rBay) * rBay - unit * 2.0 * rBay;
			rBay *= 2.0;
		}
		else
		{
			unit = floor(along / 6.5);
			rBay = 6.5;
			rx = along - unit * rBay;
		}
		rR = frac(sin(dot(float2(unit, seed * 17.0), float2(12.9898, 78.233))) * 43758.5453);
		// The whole shop is lit or closed, not pane by pane, and its glass goes with it.
		rLit = step(rR, 0.8);
		rough = lerp(rough, lerp(0.04, 0.95, rLit * Lights), rPane);
	}
	// A painted shop is 4-5 m deep (estimate): a driver sees it at a slant, where deeper side walls only stretch.
	float deep = (rShop ? (RoomsOn > 0.5 ? 4.0 : 7.0) : 4.0) + (rShop && RoomsOn > 0.5 ? 1.0 : 2.0) * frac(rR * 7.7);
	float tx = rd.x > 0.0 ? (rBay - rx) / rd.x : (rd.x < 0.0 ? -rx / rd.x : 1e4);
	float ty = rd.y > 0.0 ? (ceilH - ry) / rd.y : (rd.y < 0.0 ? -ry / rd.y : 1e4);
	float tz = deep / rd.z;
	float t = max(min(min(tx, ty), tz), 0.0);
	float3 hit = float3(rx, ry, 0.0) + t * rd;
	float r2 = frac(rR * 91.7), r3 = frac(rR * 53.3), r4 = frac(rR * 17.9);
	float3 wallC = lerp(float3(0.62, 0.6, 0.55), float3(0.68, 0.6, 0.48), r2);
	wallC = lerp(wallC, VC.rgb, step(0.8, r3) * 0.5);
	float3 surf = wallC;
	float shade = 1.0;
	if (t == ty)
	{
		surf = rd.y > 0.0 ? float3(0.78, 0.77, 0.74) : (r3 < 0.5 ? float3(0.28, 0.18, 0.11) : float3(0.4, 0.38, 0.35)); // ceiling; wood or tile floor
	}
	else if (t == tx)
	{
		shade = 0.8;
	}
	else
	{
		// The back wall: a sofa, desk or shelving along its foot, a picture on some; a shop's
		// shelves run its height.
		float fx0 = rBay * (0.12 + 0.3 * r2), fx1 = fx0 + rBay * (0.35 + 0.25 * r3);
		float furn = step(fx0, hit.x) * step(hit.x, fx1) * step(hit.y, rShop ? 2.1 : 0.85);
		surf = lerp(surf, lerp(float3(0.12, 0.1, 0.09), float3(0.36, 0.31, 0.26), r3), furn);
		if (rShop) surf *= 1.0 - 0.4 * step(0.6, frac(hit.y / 0.42)) * step(hit.y, 2.1);
		float pic = step(abs(hit.x - rBay * 0.5), 0.35) * step(abs(hit.y - 1.6), 0.25) * step(0.55, r2) * (rShop ? 0.0 : 1.0);
		surf = lerp(surf, lerp(float3(0.15, 0.2, 0.3), float3(0.5, 0.35, 0.2), r3), pic);
	}
	// Illuminance on what the ray meets (lux): daylight through the window falls off with depth,
	// from a daylight factor of 10-20 % at the glass (about 5000 lux under a clear sky) to 1-2 %
	// at the back (about 1000 at 5 m); the room's lamps, on in shops all day (a few closed at
	// night) and in one home in three at night.
	float dayLux = (5000.0 * exp(-hit.z / 3.0) + 400.0) * (t == ty && rd.y > 0.0 ? 0.55 : 1.0) * Day;
	// Lamps differ room to room (a lit home 25-260 lux, log-uniform; one in eight only the cool
	// flicker-free glow of a television, 6 lux), and one lamp under the ceiling in the middle of
	// the room lights it unevenly (inverse square, normalised to its level 1.5 m away), so a
	// lit window at night shows a room rather than a flat sheet of light.
	// Shops and cafes run from a dim warm restaurant (about 175 lux) to bright retail (900).
	float level = (rShop ? 700.0 : 130.0) * exp2(lerp(rShop ? -2.0 : -2.4, rShop ? 0.4 : 1.0, frac(rR * 41.3)));
	float3 lampTint = lerp(float3(1.0, 0.72, 0.45), float3(1.0, 0.86, 0.7), frac(rR * 3.3));
	if (!rShop && frac(rR * 23.9) < 0.125) { level = 6.0; lampTint = float3(0.55, 0.7, 1.0); }
	// After dark the camera opens up for a street of 10-20 lux: at their full level shop windows were blank white sheets,
	// where a photograph holds them some stops down and shows the shelves (a twentieth; estimate).
	float lamp = rShop ? level * lerp(1.0, 0.05 * rLit, Lights) : level * rLit * Lights;
	float3 toLamp = float3(0.5 * rBay, ceilH - 0.35, 0.5 * deep) - hit;
	float near = rShop ? 1.0 : 2.25 / (dot(toLamp, toLamp) + 0.4); // a shop has rows of fixtures
	// Daylight in the room at 0.4: through a pane, from the sunny street, a room reads dim; at full
	// strength the panes glowed white by day (Detroit review).
	float3 room = surf * shade * ((1.0 - Lights) * dayLux * 0.4 * float3(0.95, 1.0, 1.05) + lamp * near * lampTint) / 3.14159;
)HLSL") TEXT(R"HLSL(
	if (RoomsOn > 0.5)
	{
		// AI-painted rooms (4.2; lab/rooms, data/art/rooms: 4 x 4 pictures, twelve shops and lobbies, then four homes
		// and offices). Each is a one-point view into a room from its open front. Folded over the traced room - every
		// point on its walls, floor and ceiling takes the pixel that sees it from the picture's own viewpoint - it
		// keeps true parallax. The viewpoint stands 0.82 of the room's depth in front, which gives the back wall 45 %
		// of the picture's width, as the model paints it (estimate).
		float pick = rShop ? floor(frac(rR * 29.3) * 11.999) : 12.0 + floor(frac(rR * 29.3) * 3.999);
		float fold = 0.82 / (0.82 + hit.z / deep);
		float2 pu = float2(0.5 + (hit.x / rBay - 0.5) * fold, 0.5 - (hit.y / ceilH - 0.5) * fold);
		if (frac(rR * 61.7) < 0.5) pu.x = 1.0 - pu.x;
		// The pixel's footprint on the wall, floor or ceiling it sees, from its footprint on the glass: the picture's own
		// derivatives jump between rooms and walls, and one mip for a slanted view smeared every shop sideways.
		float4 g = float4(ddx(along), ddx(h), ddy(along), ddy(h)) * 1.3; // the room lies further than its glass (estimate)
		float3 ga, gb;
		if (t == tx) { float k = 1.0 / (abs(rd.x) < 1e-4 ? 1e-4 : rd.x); ga = float3(0.0, g.y - rd.y * k * g.x, -rd.z * k * g.x); gb = float3(0.0, g.w - rd.y * k * g.z, -rd.z * k * g.z); }
		else if (t == ty) { float k = 1.0 / (abs(rd.y) < 1e-4 ? 1e-4 : rd.y); ga = float3(g.x - rd.x * k * g.y, 0.0, -rd.z * k * g.y); gb = float3(g.z - rd.x * k * g.w, 0.0, -rd.z * k * g.w); }
		else { ga = float3(g.xy, 0.0); gb = float3(g.zw, 0.0); }
		float2 size = float2(rBay, ceilH), off = float2(hit.x / rBay - 0.5, hit.y / ceilH - 0.5) * fold * fold / (0.82 * deep);
		ga.xy = clamp(ga.xy / size * fold - off * ga.z, -0.12, 0.12);
		gb.xy = clamp(gb.xy / size * fold - off * gb.z, -0.12, 0.12);
		float inset = 0.004 + 0.5 * max(max(abs(ga.x), abs(ga.y)), max(abs(gb.x), abs(gb.y)));
		pu = (clamp(pu, inset, 1.0 - inset) + float2(fmod(pick, 4.0), floor(pick / 4.0))) * 0.25;
		float3 ph = Texture2DSampleGrad(Rooms, RoomsSampler, pu, ga.xy * 0.25, gb.xy * 0.25).rgb;
		// The picture holds its own lamps and shadows, so it is shown as light. By day a shop's lamps and the daylight
		// near the glass read through the pane to a driver whose eye adapts to it, which one exposure for the whole
		// frame does not do: 2400 cd/m2 for white by day in a shop, 1100 in a home (estimates, above the physical few hundred).
		float dayL = (rShop ? 2400.0 : 1100.0) * lerp(0.7, 1.25, r2) * lerp(1.0, 0.7, hit.z / deep) * Day;
		room = ph * ((1.0 - Lights) * dayL + lamp * lampTint * 0.45);
	}
	room *= lerp(0.75, 1.0, wdLit);
	// Blinds or curtains just inside the glass (homes and offices, not shops).
	float u = (rx - rX0) / rW, v = (ry - rY0) / (rY1 - rY0);
	float cover = 0.0;
	float3 coverC = float3(0.82, 0.8, 0.74);
	if (!rShop)
	{
		if (r4 < 0.35)
		{
			// Venetian blinds let down part way; their slats average out with distance.
			float slat = lerp(0.85, step(frac(ry / 0.05), 0.8), saturate(1.5 - rFy / 0.02));
			cover = step(1.0 - (0.3 + 0.7 * frac(r4 * 7.3)), v) * slat;
		}
		else if (r4 < 0.65)
		{
			float c = 0.15 + 0.3 * frac(r4 * 5.1);
			cover = saturate(step(u, c) + step(1.0 - c, u));
			coverC = lerp(float3(0.78, 0.74, 0.66), lerp(float3(0.45, 0.2, 0.18), float3(0.2, 0.3, 0.4), r2), step(0.6, frac(r4 * 3.7)));
			coverC *= 0.85 + 0.15 * sin(u * 70.0);
		}
	}
	float3 coverLum = coverC * ((1.0 - Lights) * 6000.0 * Day * lerp(0.4, 1.0, wdLit) + lamp * 0.6 * lampTint) / 3.14159;
	room = lerp(room, coverLum, cover);
	// Clear glass passes about 85 %, the tinted panes a quarter.
	emis += rPane * room * lerp(0.85, 0.25, rTint);
}
Roughness = rough;
Metal = metal;
Emis = emis;
// No wall is a perfect plane (owner, 2.1.1: "things are never perfectly square"): render and
// stucco undulate a few millimetres over a metre or two, cast concrete a little, masonry less, and
// a raking light shows it. A tilt of up to about 1.5 degrees from two crossed slow waves along and
// up the wall, phased by the building's seed; walls only, gone where the wall is under a pixel.
{
	float3 nrm = normalize(VN);
	if (kind < 0.5 && vertical > 0.5)
	{
		float3 tA = normalize(float3(-nrm.y, nrm.x, 0.0) + 1e-5);
		float amp = (wallMat < 0.5 ? 0.026 : (wallMat > 4.5 && wallMat < 5.5 ? 0.016 : 0.008)) * saturate(1.0 - max(fwidth(along), fwidth(h)) / 0.5);
		float ph = seed * 61.0;
		float da = cos(along * 1.9 + ph) * sin(h * 0.8 + ph * 0.7) + 0.45 * cos(along * 4.3 + h * 2.9 + ph * 1.3);
		float dh = sin(along * 1.9 + ph) * cos(h * 0.8 + ph * 0.7) + 0.45 * cos(along * 3.1 - h * 3.7 + ph * 2.1);
		nrm = normalize(nrm + tA * (amp * da) + float3(0.0, 0.0, 1.0) * (amp * dh));
	}
	if (layOn > 0.5)
	{
		// The scan's normal relief and the drawn joints' slopes, along the wall (+T) and up it, or east and north on a roof.
		float3 Tw = normalize(cross(float3(0.0, 0.0, 1.0), nrm) + float3(1e-5, 1e-5, 0.0));
		Tw *= dot(ddx(LP), Tw) * ddx(along) + dot(ddy(LP), Tw) * ddy(along) < 0.0 ? -1.0 : 1.0;
		float3 Tx = lerp(float3(1.0, 0.0, 0.0), Tw, vertical);
		float3 By = lerp(float3(0.0, -1.0, 0.0), float3(0.0, 0.0, 1.0), vertical);
		nrm = normalize(nrm + (Tx * (lTilt.x - bump.x) + By * (lTilt.y - bump.y)) * (1.0 - rPane)); // glass is flat
	}
	if (abs(cTilt) > 1e-4)
	{
		// The rounded corner (above): lean along the wall toward the corner. +along is up x normal, or its
		// opposite on a footprint wound the other way (no screen derivatives: they straddle the corner).
		float3 Tc = normalize(cross(float3(0.0, 0.0, 1.0), normalize(VN)) + float3(1e-5, 1e-5, 0.0)) * cMirror;
		nrm = normalize(nrm + Tc * cTilt);
	}
	nrm = normalize(lerp(nrm, wdN, wdSide)); // the side of an opening faces its own way
	Nrm = nrm;
	// Relief under a pixel becomes roughness (Tokuyoshi and Kaplanyan 2021, JCGT 10(2): sigma^2 1/(2 pi), kappa 0.18).
	float3 nx = ddx(nrm), ny = ddy(nrm);
	float nv = min(0.3183 * max(dot(nx, nx), dot(ny, ny)), 0.18) * (1.0 - rPane);
	Roughness = sqrt(sqrt(saturate(Roughness * Roughness * Roughness * Roughness + nv)));
}
return max(col, 0.0);
)HLSL");

		// Lettering (text components): the glyph's distance field cuts the letter out. Neon
		// tubes (vertex alpha 1) glow day and night like the facades' neon (kind 3); painted
		// letters (alpha 0.5) are lit at night by the lamps that light the facade.
		const TCHAR* SignsCode = TEXT(R"HLSL(
float d = Glyph;
float w = max(fwidth(d), 1e-4);
Mask = saturate((d - 0.5) / w + 0.5);
float3 c = VC.rgb;
Nrm = normalize(VN);
if (VA > 0.75)
{
	Roughness = 0.25;
	// By day a lit tube still reads in its own colour against sunlit stucco (photographs of
	// Ocean Drive at noon): brighter than the facades' thin neon, and less washed out.
	Emis = c * (1200.0 + 1600.0 * Lights) * lerp(0.6, 1.0, smoothstep(0.5, 0.65, d));
	return c * 0.75 + 0.12;
}
Roughness = 0.45;
Emis = c * Lights * 60.0;
return c;
)HLSL");

		// Palm fronds: pinnate leaflets cut out of a V-shaped card, ragged and torn.
		// A grandstand's crowd, painted seat by seat on the swept rake (OsdsTrackVenue): no geometry a person.
		// UV0 x seats along the row (0.5 m each), y rows up the band; UV1 x the stand's seed, y how full the
		// stands are (osds.Track.Crowd); UV2 x the band, y its rows; the vertex colour is the seat colour.
		// Each seat has a stable hash, so a seat keeps its person at every distance. Who sits where follows a
		// slow density field with whole groups of seats left empty; shirts are mostly white, grey, navy and
		// black with a few bright ones (estimate, from race-day photos: track-reality.md D1); heads and legs
		// are darker than shirts, and each row's riser is in shadow. Past a few pixels a seat the shader
		// shows the seat's mean colour, then the stand's: no confetti, no shimmer.
		const TCHAR* CrowdCode = TEXT(R"HLSL(
struct FCrowdHash
{
	uint H(uint x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }
	float U(uint x) { return (H(x) & 0xFFFFFFu) / 16777216.0; }
	float At(int2 c, uint s) { return U(H(uint(c.x + 1048576) * 0x9E3779B1u ^ H(uint(c.y + 65536) + s))); }
	float Noise(float2 p, uint s)
	{
		float2 i = floor(p), f = p - i;
		f = f * f * (3.0 - 2.0 * f);
		int2 c = int2(i);
		return lerp(lerp(At(c, s), At(c + int2(1, 0), s), f.x), lerp(At(c + int2(0, 1), s), At(c + int2(1, 1), s), f.x), f.y);
	}
};
FCrowdHash K;
float2 uv = UV0;
uint seed = uint(UV1.x * 65536.0) + uint(UV2.x + 0.5) * 7919u;
float fill = saturate(UV1.y);
float2 cell = floor(uv);
float2 f = uv - cell;
int2 ci = int2(cell);
uint h = K.H(uint(ci.x + 1048576) * 0x9E3779B1u ^ K.H(uint(ci.y + 4096) + seed));
// Aisles: two seats wide after every 22 (estimate: US stadium rows run 20 to 26 seats between aisles).
int ax = ((ci.x % 24) + 24) % 24;
bool aisle = ax >= 22;
// Who came: a slow field (blocks of about 18 m by 7 rows), groups of six seats left empty together.
float dens = K.Noise(float2(uv.x / 36.0, uv.y / 7.0), seed);
float p = saturate(fill * (0.45 + 1.1 * dens));
float pField = p; // before the empty groups: what a far look averages
float grp = K.U(K.H(uint(floor(uv.x / 6.0) + 1048576.0) * 31u ^ uint(ci.y + 4096) * 0x85EBCA6Bu ^ seed));
p *= grp < 0.06 + 0.25 * (1.0 - fill) ? 0.0 : 1.0;
bool occ = !aisle && K.U(h) < p;
// Colours (sRGB picked, made linear).
float r = K.U(h ^ 0xA511E9B3u);
float3 shirt = r < 0.20 ? float3(0.72, 0.71, 0.69) : r < 0.33 ? float3(0.56, 0.57, 0.59) : r < 0.47 ? float3(0.15, 0.19, 0.31)
	: r < 0.61 ? float3(0.09, 0.09, 0.10) : r < 0.69 ? float3(0.30, 0.31, 0.33) : r < 0.76 ? float3(0.58, 0.51, 0.40)
	: r < 0.80 ? float3(0.60, 0.15, 0.13) : r < 0.84 ? float3(0.70, 0.36, 0.13) : r < 0.87 ? float3(0.74, 0.62, 0.20)
	: r < 0.91 ? float3(0.21, 0.38, 0.24) : r < 0.96 ? float3(0.34, 0.50, 0.68) : float3(0.68, 0.44, 0.54);
shirt = pow(shirt, 2.2) * (0.8 + 0.3 * K.U(h ^ 0x1B873593u));
// Muted: each shirt halfway to the crowd's grey, so no one seat flashes (shirts are cloth in the stand's shade).
shirt = lerp(pow(float3(0.36, 0.36, 0.37), 2.2), shirt, 0.6);
float sk = K.U(h ^ 0x68E31DA4u);
float3 skin = pow(sk < 0.4 ? float3(0.80, 0.63, 0.52) : sk < 0.7 ? float3(0.69, 0.51, 0.39) : sk < 0.88 ? float3(0.49, 0.33, 0.24) : float3(0.32, 0.23, 0.18), 2.2);
float hr = K.U(h ^ 0x2C1B3C6Du);
float3 hair = pow(hr < 0.5 ? float3(0.12, 0.09, 0.07) : hr < 0.8 ? float3(0.27, 0.19, 0.12) : float3(0.55, 0.45, 0.30), 2.2);
float cp = K.U(h ^ 0x297A2D39u);
float3 cap = pow(cp < 0.4 ? float3(0.12, 0.13, 0.18) : cp < 0.7 ? float3(0.82, 0.81, 0.78) : cp < 0.85 ? float3(0.55, 0.14, 0.12) : float3(0.42, 0.40, 0.33), 2.2);
bool bCap = cp < 0.36;
float lg = K.U(h ^ 0x5BD1E995u);
float3 legs = pow(lg < 0.45 ? float3(0.16, 0.20, 0.30) : lg < 0.7 ? float3(0.45, 0.40, 0.32) : float3(0.10, 0.10, 0.11), 2.2);
float3 seat = VC.rgb;
float3 tread = pow(float3(0.47, 0.46, 0.44), 2.2);
float3 stairs = pow(float3(0.46, 0.45, 0.43), 2.2);
// The row's riser in shadow at the front, a darker gap at the back under the next row's people.
float row = lerp(0.55, 1.0, smoothstep(0.0, 0.08, f.y)) * lerp(1.0, 0.8, smoothstep(0.9, 1.0, f.y));
// Close: a person seen from the front and below (legs, torso, head), else the seat.
float x = f.x - 0.5 + (K.U(h ^ 0x9E3779B9u) - 0.5) * 0.1;
float3 near;
if (aisle)
{
	near = stairs * (frac(f.y * 2.0) < 0.1 ? 0.7 : 1.0);
}
else if (occ)
{
	near = tread;
	if (f.y > 0.06 && f.y < 0.42 && abs(x) < 0.32) near = legs;
	float torso = 0.36 - 0.06 * saturate((f.y - 0.42) / 0.36);
	if (f.y >= 0.40 && f.y < 0.80 && abs(x) < torso) near = shirt * lerp(0.72, 1.05, saturate((f.y - 0.4) / 0.4));
	float2 hd = float2(x / 0.16, (f.y - 0.885) / 0.1);
	if (dot(hd, hd) < 1.0) near = bCap && hd.y > -0.1 ? cap : (hd.y > 0.35 ? hair : skin * 0.85);
	else if (abs(x) >= torso && f.y > 0.45 && f.y < 0.85) near = seat * 0.8;
}
else
{
	near = f.y < 0.45 ? tread : f.y < 0.6 ? seat * 0.75 : f.y < 0.88 ? seat : tread * 0.8;
}
near *= row;
// Mid: a seat's mean colour. Far: the stand's mean at the local density.
float3 personMean = 0.55 * shirt + 0.22 * legs + 0.13 * (bCap ? cap : skin * 0.85) + 0.10 * tread;
float3 cellMean = (aisle ? stairs : occ ? personMean : 0.45 * tread + 0.55 * seat) * 0.88;
float3 crowdMean = pow(float3(0.40, 0.40, 0.41), 2.2) * 0.9;
float3 farMean = lerp(0.45 * tread + 0.55 * seat, crowdMean, pField * (22.0 / 24.0)) * 0.88;
// Far, a crowd is mottled, not flat: patches of about eight people (4 seats by 2 rows) lean toward one shirt of the
// palette and the slow density field darkens the thin parts, so a stand 150 m off still reads as people.
float rp = K.U(K.H(uint(floor(uv.x / 4.0) + 1048576.0) * 0x9E3779B1u ^ K.H(uint(floor(uv.y / 2.0) + 4096.0) + seed * 3u)));
float3 patch = rp < 0.30 ? float3(0.80, 0.80, 0.78) : rp < 0.55 ? float3(0.30, 0.34, 0.46) : rp < 0.70 ? float3(0.25, 0.25, 0.26)
	: rp < 0.80 ? float3(0.70, 0.62, 0.50) : rp < 0.88 ? float3(0.75, 0.40, 0.33) : rp < 0.94 ? float3(0.45, 0.60, 0.78) : float3(0.55, 0.65, 0.45);
farMean *= lerp(float3(1.0, 1.0, 1.0), patch / 0.6, 0.35 * pField) * lerp(0.85, 1.08, dens);
float2 w = fwidth(uv);
float px = max(w.x, w.y);
// Averaged early (a seat under ten pixels): the seat's mean, then the stand's, before any one seat can sparkle.
float3 col = lerp(near, cellMean, smoothstep(0.12, 0.28, px));
col = lerp(col, farMean, smoothstep(0.24, 0.65, px));
Roughness = 0.9;
Nrm = normalize(VN);
return col;
)HLSL");

		const TCHAR* FoliageCode = TEXT(R"HLSL(
float s = UV0.x;
float v = abs(UV0.y);
float seed = floor(UV1.y * 4096.0 + 0.5) / 4096.0; // quantised (see the building shader)
float t = s * 90.0 - v * 7.0;
float idx = floor(t);
float r = frac(sin((idx + seed * 131.0) * 12.9898) * 43758.5453);
float leaf = step(frac(t), 0.62 + 0.2 * r);
float reach = 0.72 + 0.28 * r;
float mask = leaf * step(v, reach) * step(0.03, r);
mask = max(mask, step(v, 0.04) * step(s, 0.97));
Mask = mask;
float3 col = VC.rgb * (0.8 + 0.4 * r) * lerp(1.05, 0.85, v);
col = lerp(col, float3(0.42, 0.36, 0.19), smoothstep(0.82, 1.0, v / reach) * 0.55);
Sss = col * float3(0.8, 1.0, 0.35);
Roughness = 0.55;
Nrm = normalize(VN);
return col;
)HLSL");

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

		UMaterialExpression* TextureParam(UMaterial* Material, const TCHAR* Name, UTexture* Default)
		{
			UMaterialExpressionTextureObjectParameter* P = AddExpression<UMaterialExpressionTextureObjectParameter>(Material);
			P->ParameterName = Name;
			P->Texture = Default;
			P->SamplerType = SAMPLERTYPE_Color;
			return P;
		}

		UMaterialExpression* VectorParam(UMaterial* Material, const TCHAR* Name, const FLinearColor& Default)
		{
			UMaterialExpressionVectorParameter* P = AddExpression<UMaterialExpressionVectorParameter>(Material);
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

		UMaterialExpression* ScalarParam(UMaterial* Material, const TCHAR* Name, float Default)
		{
			UMaterialExpressionScalarParameter* P = AddExpression<UMaterialExpressionScalarParameter>(Material);
			P->ParameterName = Name;
			P->DefaultValue = Default;
			return P;
		}
	}

	UMaterial* BuildMaterial(UObject* Outer, FName Name, EOsdsTileLayer Layer, EObjectFlags Flags)
	{
		UTexture* DefaultTexture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
		UMaterial* Material = NewObject<UMaterial>(Outer, Name, Flags);
		Material->bTangentSpaceNormal = false;

		UMaterialExpressionCustom* Custom = AddExpression<UMaterialExpressionCustom>(Material);
		Custom->OutputType = CMOT_Float3;
		Custom->Inputs.Reset();
		Custom->Description = TEXT("OSDS ") + LayerName(Layer);
		Custom->AdditionalOutputs.Add({ FName(TEXT("Roughness")), CMOT_Float1 });
		Custom->AdditionalOutputs.Add({ FName(TEXT("Nrm")), CMOT_Float3 });

		AddInput(Custom, TEXT("LP"), AddExpression<UMaterialExpressionLocalPosition>(Material));
		AddInput(Custom, TEXT("VN"), AddExpression<UMaterialExpressionVertexNormalWS>(Material));
		UMaterialExpressionVertexColor* VertexColor = AddExpression<UMaterialExpressionVertexColor>(Material);
		AddInput(Custom, TEXT("VC"), VertexColor);          // RGB
		AddInput(Custom, TEXT("VA"), VertexColor, 4);       // alpha (output 4)
		AddInput(Custom, TEXT("Anchor"), VectorParam(Material, TEXT("Anchor"), FLinearColor(0, 0, 0, 0)));
		// The AI detail kit (DetailKitCode): two atlases and the on switch (-OsdsNoDetailLayer).
		// Road and ground only (kept small: walls, kerbs and bark are left as they were).
		if (Layer == EOsdsTileLayer::Terrain || Layer == EOsdsTileLayer::Asphalt)
		{
			AddInput(Custom, TEXT("DetailAlb"), TextureParam(Material, TEXT("DetailAlb"), DefaultTexture));
			AddInput(Custom, TEXT("DetailNrm"), TextureParam(Material, TEXT("DetailNrm"), DefaultTexture));
			AddInput(Custom, TEXT("DetailLayer"), ScalarParam(Material, TEXT("DetailLayer"), 0.f));
			AddInput(Custom, TEXT("Wear"), TextureParam(Material, TEXT("Wear"), DefaultTexture));
			AddInput(Custom, TEXT("WearOn"), ScalarParam(Material, TEXT("WearOn"), 0.f));
			if (Layer != EOsdsTileLayer::Terrain)
			{
				AddInput(Custom, TEXT("Depth"), AddExpression<UMaterialExpressionPixelDepth>(Material));
			}
		}

		const bool bEdgeBreak = !FParse::Param(FCommandLine::Get(), TEXT("OsdsNoEdgeBreak"));
		switch (Layer)
		{
		case EOsdsTileLayer::Terrain:
		{
			Custom->Code = FString(SeamCode) + EdgeNoiseCode + GrassFieldCode + DetailKitCode + WearCode + GroundPaletteCode + GroundCode + GroundCodeRest;
			// The specular by ground class (GroundCode's grazing-sheen rule); wired after RebuildOutputs below.
			Custom->AdditionalOutputs.Add({ FName(TEXT("Spec")), CMOT_Float1 });
			Custom->AdditionalOutputs.Add({ FName(TEXT("IdClass")), CMOT_Float1 }); // the id view's ground class (IdViewCode)
			AddInput(Custom, TEXT("UV0"), TexCoord(Material, 0));
			AddInput(Custom, TEXT("UV1"), TexCoord(Material, 1));
			AddInput(Custom, TEXT("UV2"), TexCoord(Material, 2));
			AddInput(Custom, TEXT("Wet"), ScalarParam(Material, TEXT("Wet"), 0.f));
			AddInput(Custom, TEXT("BedSand"), ScalarParam(Material, TEXT("BedSand"), 0.f)); // OsdsRealWater: 1 on a sea coast
			AddInput(Custom, TEXT("ShineOn"), ScalarParam(Material, TEXT("ShineOn"), FParse::Param(FCommandLine::Get(), TEXT("OsdsNoSurfaceShine")) ? 0.f : 1.f));
			AddInput(Custom, TEXT("TransitionBlend"), ScalarParam(Material, TEXT("TransitionBlend"), FParse::Param(FCommandLine::Get(), TEXT("OsdsNoTransitions")) ? 0.f : 1.f));
		}
			AddInput(Custom, TEXT("TileSizeCm"), ScalarParam(Material, TEXT("TileSizeCm"), 55000.f));
			AddInput(Custom, TEXT("Cell"), VectorParam(Material, TEXT("Cell"), FLinearColor(0, 0, 0, 0)));
			AddInput(Custom, TEXT("AerialGain"), ScalarParam(Material, TEXT("AerialGain"), 1.f));
			AddInput(Custom, TEXT("TintGrass"), VectorParam(Material, TEXT("TintGrass"), FLinearColor(1, 1, 1, 1)));
			AddInput(Custom, TEXT("TintSoil"), VectorParam(Material, TEXT("TintSoil"), FLinearColor(1, 1, 1, 1)));
			AddInput(Custom, TEXT("TintSand"), VectorParam(Material, TEXT("TintSand"), FLinearColor(1, 1, 1, 1)));
			AddInput(Custom, TEXT("TintPaved"), VectorParam(Material, TEXT("TintPaved"), FLinearColor(1, 1, 1, 1)));
			AddInput(Custom, TEXT("SnowCover"), ScalarParam(Material, TEXT("SnowCover"), 0.f));
			AddInput(Custom, TEXT("SteepOn"), ScalarParam(Material, TEXT("SteepOn"), 1.f));   // osds.World.SteepGround
			AddInput(Custom, TEXT("BumpOn"), ScalarParam(Material, TEXT("BumpOn"), 1.f));     // osds.Ground.Bump
			AddInput(Custom, TEXT("RoadTone"), ScalarParam(Material, TEXT("RoadTone"), 1.f)); // osds.World.RoadTone
			AddInput(Custom, TEXT("Mask"), TextureParam(Material, TEXT("Mask"), DefaultTexture));
			AddInput(Custom, TEXT("Recipe"), TextureParam(Material, TEXT("Recipe"), DefaultTexture));
			AddInput(Custom, TEXT("RecipeOn"), ScalarParam(Material, TEXT("RecipeOn"), 0.f));
			AddInput(Custom, TEXT("ScanMat"), TextureParam(Material, TEXT("ScanMat"), DefaultTexture));
			AddInput(Custom, TEXT("ScanMatOn"), ScalarParam(Material, TEXT("ScanMatOn"), 0.f));
			AddInput(Custom, TEXT("RecipeGain"), ScalarParam(Material, TEXT("RecipeGain"), 1.f));
			AddInput(Custom, TEXT("Aerial"), TextureParam(Material, TEXT("Aerial"), DefaultTexture));
			AddInput(Custom, TEXT("AerialPrev"), TextureParam(Material, TEXT("AerialPrev"), DefaultTexture));
			AddInput(Custom, TEXT("AerialBlend"), ScalarParam(Material, TEXT("AerialBlend"), 1.f));
			AddInput(Custom, TEXT("Grass"), TextureParam(Material, TEXT("Grass"), DefaultTexture));
			AddInput(Custom, TEXT("Sand"), TextureParam(Material, TEXT("Sand"), DefaultTexture));
			AddInput(Custom, TEXT("Grain"), TextureParam(Material, TEXT("Grain"), DefaultTexture));
			AddInput(Custom, TEXT("GrassMean"), VectorParam(Material, TEXT("GrassMean"), FLinearColor(0.2f, 0.2f, 0.2f)));
			AddInput(Custom, TEXT("SandMean"), VectorParam(Material, TEXT("SandMean"), FLinearColor(0.2f, 0.2f, 0.2f)));
			AddInput(Custom, TEXT("GrainMean"), VectorParam(Material, TEXT("GrainMean"), FLinearColor(0.2f, 0.2f, 0.2f)));
			AddInput(Custom, TEXT("GrassField"), ScalarParam(Material, TEXT("GrassField"), 0.f));
			AddInput(Custom, TEXT("GrassDry"), ScalarParam(Material, TEXT("GrassDry"), 0.f));
			AddInput(Custom, TEXT("Dormant"), ScalarParam(Material, TEXT("Dormant"), 0.f));
			AddInput(Custom, TEXT("WildGrass"), ScalarParam(Material, TEXT("WildGrass"), 0.f));
			AddInput(Custom, TEXT("WildCured"), ScalarParam(Material, TEXT("WildCured"), 0.f));
			AddInput(Custom, TEXT("TurfOn"), ScalarParam(Material, TEXT("TurfOn"), 1.f)); // osds.World.Turf
			AddInput(Custom, TEXT("FieldNoise"), TextureParam(Material, TEXT("FieldNoise"), DefaultTexture));
			AddInput(Custom, TEXT("CV"), AddExpression<UMaterialExpressionCameraVectorWS>(Material));
			AddInput(Custom, TEXT("Depth"), AddExpression<UMaterialExpressionPixelDepth>(Material));
			break;
		case EOsdsTileLayer::Asphalt:
			Custom->Code = FString(SeamCode) + EdgeNoiseCode + DetailKitCode + WearCode + GroundPaletteCode + AsphaltCode;
			Custom->AdditionalOutputs.Add({ FName(TEXT("Spec")), CMOT_Float1 });
			Custom->RebuildOutputs();
			Material->GetEditorOnlyData()->Specular.Connect(3, Custom);
			// Broken edges (#129): on unless -OsdsNoEdgeBreak, which also leaves the road opaque as before.
			Custom->AdditionalOutputs.Add({ FName(TEXT("Cut")), CMOT_Float1 });
			Custom->RebuildOutputs();
			if (bEdgeBreak)
			{
				Material->BlendMode = BLEND_Masked;
				Material->GetEditorOnlyData()->OpacityMask.Connect(4, Custom);
			}
			AddInput(Custom, TEXT("UV0"), TexCoord(Material, 0));
			AddInput(Custom, TEXT("UV1"), TexCoord(Material, 1));
			// Across-road coordinate (#159): x 0..1 from the -R edge to the +R edge, y the half width in metres.
			AddInput(Custom, TEXT("UV2"), TexCoord(Material, 2));
			AddInput(Custom, TEXT("EdgeBreak"), ScalarParam(Material, TEXT("EdgeBreak"), bEdgeBreak ? 1.f : 0.f));
			AddInput(Custom, TEXT("RoadTone"), ScalarParam(Material, TEXT("RoadTone"), 1.f)); // osds.World.RoadTone
			AddInput(Custom, TEXT("RoadMem"), TextureParam(Material, TEXT("RoadMem"), DefaultTexture));
			AddInput(Custom, TEXT("RoadMemOn"), ScalarParam(Material, TEXT("RoadMemOn"), 0.f));
			AddInput(Custom, TEXT("Asphalt"), TextureParam(Material, TEXT("Asphalt"), DefaultTexture));
			AddInput(Custom, TEXT("AsphaltMean"), VectorParam(Material, TEXT("AsphaltMean"), FLinearColor(0.2f, 0.2f, 0.2f)));
			AddInput(Custom, TEXT("Tint"), VectorParam(Material, TEXT("Tint"), FLinearColor(0.085f, 0.083f, 0.08f)));
			AddInput(Custom, TEXT("Bump"), ScalarParam(Material, TEXT("Bump"), 0.25f));
			AddInput(Custom, TEXT("Wet"), ScalarParam(Material, TEXT("Wet"), 0.f));
			// A race track's session rubber (UOsdsTrackGripSubsystem: green after rain, 1 after a weekend's laps).
			AddInput(Custom, TEXT("TrackRubber"), ScalarParam(Material, TEXT("TrackRubber"), 1.f));
			AddInput(Custom, TEXT("TileSizeCm"), ScalarParam(Material, TEXT("TileSizeCm"), 55000.f));
			AddInput(Custom, TEXT("Mask"), TextureParam(Material, TEXT("Mask"), DefaultTexture));
			// The verge blends into the ground's own colour (#197): the aerial photograph, its tile cell and the season.
			AddInput(Custom, TEXT("Aerial"), TextureParam(Material, TEXT("Aerial"), DefaultTexture));
			AddInput(Custom, TEXT("Cell"), VectorParam(Material, TEXT("Cell"), FLinearColor(0, 0, 0, 0)));
			AddInput(Custom, TEXT("AerialGain"), ScalarParam(Material, TEXT("AerialGain"), 1.f));
			AddInput(Custom, TEXT("Dormant"), ScalarParam(Material, TEXT("Dormant"), 0.f));
			AddInput(Custom, TEXT("WildGrass"), ScalarParam(Material, TEXT("WildGrass"), 0.f));
			AddInput(Custom, TEXT("WildCured"), ScalarParam(Material, TEXT("WildCured"), 0.f));
			for (const TCHAR* Name : { TEXT("TintGrass"), TEXT("TintSoil"), TEXT("TintSand"), TEXT("TintPaved") })
			{
				AddInput(Custom, Name, VectorParam(Material, Name, FLinearColor::White));
			}
			{
				// CARLA's road decal masks (CC-BY 4.0, Static/FX/Decals/Road): alligator cracking, crack
				// sealing, a stain and a single long crack, stamped along every road by rule in
				// AsphaltCode. Without the art the stamps are off (RoadDecalsOn 0).
				const TCHAR* Paths[4] = {
					TEXT("/Game/Carla/Static/FX/Decals/Road/Cracks/Textures/T_cracks01_msk.T_cracks01_msk"),
					TEXT("/Game/Carla/Static/FX/Decals/Road/TarSnakes/Textures/T_tarsnakeBig01_msk.T_tarsnakeBig01_msk"),
					TEXT("/Game/Carla/Static/FX/Decals/Road/RoadDirt/Textures/T_DecRoad01_msk.T_DecRoad01_msk"),
					TEXT("/Game/Carla/Static/FX/Decals/Road/Cracks/Textures/T_DecRodCrack02_msk.T_DecRodCrack02_msk") };
				const TCHAR* Names[4] = { TEXT("DecAlligator"), TEXT("DecSeal"), TEXT("DecStain"), TEXT("DecCrack") };
				bool bAll = true;
				for (int32 i = 0; i < 4; ++i)
				{
					UTexture* T = LoadObject<UTexture>(nullptr, Paths[i], nullptr, LOAD_NoWarn | LOAD_Quiet);
					bAll &= T != nullptr;
					AddInput(Custom, Names[i], TextureParam(Material, Names[i], T ? T : DefaultTexture));
				}
				AddInput(Custom, TEXT("RoadDecalsOn"), ScalarParam(Material, TEXT("RoadDecalsOn"), bAll ? 1.f : 0.f));
				AddInput(Custom, TEXT("BrushOn"), ScalarParam(Material, TEXT("BrushOn"), 0.f)); // osds.Brush.Road: the old stamps, seals and skids step aside
			}
			break;
		case EOsdsTileLayer::Concrete:
			Custom->Code = FString(SeamCode) + EdgeNoiseCode + ConcreteCode;
			Custom->AdditionalOutputs.Add({ FName(TEXT("Spec")), CMOT_Float1 }); // the grazing-sheen rule (AsphaltCode)
			AddInput(Custom, TEXT("UV0"), TexCoord(Material, 0));
			AddInput(Custom, TEXT("UV1"), TexCoord(Material, 1));
			AddInput(Custom, TEXT("EdgeBreak"), ScalarParam(Material, TEXT("EdgeBreak"), bEdgeBreak ? 1.f : 0.f));
			AddInput(Custom, TEXT("Grain"), TextureParam(Material, TEXT("Grain"), DefaultTexture));
			AddInput(Custom, TEXT("GrainMean"), VectorParam(Material, TEXT("GrainMean"), FLinearColor(0.2f, 0.2f, 0.2f)));
			AddInput(Custom, TEXT("RoadTone"), ScalarParam(Material, TEXT("RoadTone"), 1.f)); // osds.World.RoadTone
			AddInput(Custom, TEXT("Tint"), VectorParam(Material, TEXT("Tint"), FLinearColor(0.34f, 0.33f, 0.31f)));
			AddInput(Custom, TEXT("Bump"), ScalarParam(Material, TEXT("Bump"), 0.15f));
			AddInput(Custom, TEXT("Wet"), ScalarParam(Material, TEXT("Wet"), 0.f));
			break;
		case EOsdsTileLayer::Paint:
			Custom->Code = FString(SeamCode) + PaintCode;
			Custom->AdditionalOutputs.Add({ FName(TEXT("Spec")), CMOT_Float1 }); // the grazing-sheen rule (AsphaltCode)
			AddInput(Custom, TEXT("RoadMem"), TextureParam(Material, TEXT("RoadMem"), DefaultTexture));
			AddInput(Custom, TEXT("RoadMemOn"), ScalarParam(Material, TEXT("RoadMemOn"), 0.f));
			AddInput(Custom, TEXT("TileSizeCm"), ScalarParam(Material, TEXT("TileSizeCm"), 55000.f));
			AddInput(Custom, TEXT("Grain"), TextureParam(Material, TEXT("Grain"), DefaultTexture));
			AddInput(Custom, TEXT("GrainMean"), VectorParam(Material, TEXT("GrainMean"), FLinearColor(0.2f, 0.2f, 0.2f)));
			AddInput(Custom, TEXT("Wet"), ScalarParam(Material, TEXT("Wet"), 0.f));
			break;
		case EOsdsTileLayer::Building:
		case EOsdsTileLayer::Props:
		case EOsdsTileLayer::Scenery:
		{
			Custom->Code = FString(SeamCode) + WearCode + WallDepthCode + BuildingCode + BuildingCodeWindows + BuildingCodeRest;
			Custom->AdditionalOutputs.Add({ FName(TEXT("Metal")), CMOT_Float1 });
			Custom->AdditionalOutputs.Add({ FName(TEXT("Emis")), CMOT_Float3 });
			Custom->AdditionalOutputs.Add({ FName(TEXT("Spec")), CMOT_Float1 });
			AddInput(Custom, TEXT("Grain"), TextureParam(Material, TEXT("Grain"), DefaultTexture));
			AddInput(Custom, TEXT("GrainMean"), VectorParam(Material, TEXT("GrainMean"), FLinearColor(0.2f, 0.2f, 0.2f)));
			// The Material layer (OsdsMaterialLayer): the knowledge table and the CC0 atlases, on for the building layer only.
			AddInput(Custom, TEXT("MatTab"), TextureParam(Material, TEXT("MatTab"), DefaultTexture));
			AddInput(Custom, TEXT("AtlasAlb"), TextureParam(Material, TEXT("AtlasAlb"), DefaultTexture));
			AddInput(Custom, TEXT("AtlasDat"), TextureParam(Material, TEXT("AtlasDat"), DefaultTexture));
			AddInput(Custom, TEXT("MatOn"), ScalarParam(Material, TEXT("MatOn"), 0.f));
			AddInput(Custom, TEXT("AtlasOn"), ScalarParam(Material, TEXT("AtlasOn"), 0.f));
			AddInput(Custom, TEXT("Wet"), ScalarParam(Material, TEXT("Wet"), 0.f));
			// The AI-painted rooms behind the windows (data/art/rooms).
			AddInput(Custom, TEXT("Rooms"), TextureParam(Material, TEXT("Rooms"), DefaultTexture));
			AddInput(Custom, TEXT("RoomsOn"), ScalarParam(Material, TEXT("RoomsOn"), 0.f));
			AddInput(Custom, TEXT("Wear"), TextureParam(Material, TEXT("Wear"), DefaultTexture));
			AddInput(Custom, TEXT("WearOn"), ScalarParam(Material, TEXT("WearOn"), 0.f));
			AddInput(Custom, TEXT("StainMode"), ScalarParam(Material, TEXT("StainMode"), 1.f)); // osds.World.WallStain
			AddInput(Custom, TEXT("WallDepth"), ScalarParam(Material, TEXT("WallDepth"), 0.f)); // osds.World.WallDepth: 0, 1 or 2
			AddInput(Custom, TEXT("BrushOn"), ScalarParam(Material, TEXT("BrushWallsOn"), 0.f)); // osds.Brush.Walls: the sill streaks step aside
			AddInput(Custom, TEXT("UV0"), TexCoord(Material, 0));
			AddInput(Custom, TEXT("UV1"), TexCoord(Material, 1));
			AddInput(Custom, TEXT("Day"), ScalarParam(Material, TEXT("Day"), 1.f));
			// A wall's corners (OsdsWallCorner): half the facade's span and its corner flags.
			AddInput(Custom, TEXT("UV2"), TexCoord(Material, 2));
			AddInput(Custom, TEXT("EdgeWear"), ScalarParam(Material, TEXT("EdgeWear"), OsdsWallCorner::IsOn() ? 1.f : 0.f));
			AddInput(Custom, TEXT("Lights"), ScalarParam(Material, TEXT("Lights"), 0.f));
			AddInput(Custom, TEXT("CV"), AddExpression<UMaterialExpressionCameraVectorWS>(Material)); // the rooms behind the windows
			{
				// CARLA's photographed running-bond brick (CC-BY 4.0, Content/Carla, fetched by
				// scripts/fetch-carla.ps1): 30 courses a tile, so 2.03 m at US modular coursing. Without
				// the art the drawn coursing stays (BrickOn 0).
				UTexture* Brick = LoadObject<UTexture>(nullptr, TEXT("/Game/Carla/Static/GenericMaterials/Facade/Textures/T_Brick_02_d.T_Brick_02_d"), nullptr, LOAD_NoWarn | LOAD_Quiet);
				AddInput(Custom, TEXT("Brick"), TextureParam(Material, TEXT("Brick"), Brick ? Brick : DefaultTexture));
				AddInput(Custom, TEXT("BrickOn"), ScalarParam(Material, TEXT("BrickOn"), Brick ? 1.f : 0.f));
				AddInput(Custom, TEXT("BrickTint"), ScalarParam(Material, TEXT("BrickTint"), 1.f)); // osds.World.BrickTint
				// The 4.2 ratio's divisor, kept for BrickTint 0. It is the mean of the sRGB numbers (113.7, 71.0, 47.9), not
				// of the light: the true linear mean is (0.173, 0.077, 0.049), so the ratio is 1.7 times too strong in blue.
				AddInput(Custom, TEXT("BrickMean"), VectorParam(Material, TEXT("BrickMean"), FLinearColor(FColor(114, 71, 48))));
				// CARLA's weathered concrete (T_Facade05, 4096 px, its stains about half a metre across):
				// cast concrete walls take it in full, painted render and stucco a little of it.
				UTexture* Concrete = LoadObject<UTexture>(nullptr, TEXT("/Game/Carla/Static/GenericMaterials/Facade/Textures/T_Facade05_d.T_Facade05_d"), nullptr, LOAD_NoWarn | LOAD_Quiet);
				AddInput(Custom, TEXT("Concrete"), TextureParam(Material, TEXT("Concrete"), Concrete ? Concrete : DefaultTexture));
				AddInput(Custom, TEXT("ConcreteOn"), ScalarParam(Material, TEXT("ConcreteOn"), Concrete ? 1.f : 0.f));
				AddInput(Custom, TEXT("ConcreteMean"), VectorParam(Material, TEXT("ConcreteMean"), FLinearColor(FColor(170, 163, 158))));
			}
			Custom->RebuildOutputs();
			Material->GetEditorOnlyData()->Metallic.Connect(3, Custom);
			Material->GetEditorOnlyData()->EmissiveColor.Connect(4, Custom);
			Material->GetEditorOnlyData()->Specular.Connect(5, Custom);
			break;
		}
		case EOsdsTileLayer::Crowd:
			Custom->Code = CrowdCode;
			AddInput(Custom, TEXT("UV0"), TexCoord(Material, 0));
			AddInput(Custom, TEXT("UV1"), TexCoord(Material, 1));
			AddInput(Custom, TEXT("UV2"), TexCoord(Material, 2));
			break;
		case EOsdsTileLayer::Foliage:
		{
			Custom->Code = FoliageCode;
			Custom->AdditionalOutputs.Add({ FName(TEXT("Mask")), CMOT_Float1 });
			Custom->AdditionalOutputs.Add({ FName(TEXT("Sss")), CMOT_Float3 });
			AddInput(Custom, TEXT("UV0"), TexCoord(Material, 0));
			AddInput(Custom, TEXT("UV1"), TexCoord(Material, 1));
			Material->BlendMode = BLEND_Masked;
			Material->TwoSided = true;
			Material->SetShadingModel(MSM_TwoSidedFoliage);
			Custom->RebuildOutputs();
			Material->GetEditorOnlyData()->OpacityMask.Connect(3, Custom);
			Material->GetEditorOnlyData()->SubsurfaceColor.Connect(4, Custom);
			{
				// The live wind (Live/OsdsLiveWorldSubsystem): drag grows with the square of the
				// wind speed, so a frond's tip bends about 1.1 cm per (m/s)^2 (30 cm in a 5 m/s
				// breeze, 1.1 m at 10 m/s), along the wind, dipping as it bends; gusts come and go
				// over seconds and the leaflets flutter faster as the wind rises. Each palm has
				// its own phase from where it stands.
				UMaterialExpressionCustom* Sway = AddExpression<UMaterialExpressionCustom>(Material);
				Sway->OutputType = CMOT_Float3;
				Sway->Inputs.Reset();
				Sway->Description = TEXT("OSDS wind sway");
				// With osds.World.Wind the gusts are the trees' (OsdsWind) and the leaflets' beat is steady: with the wind in it,
				// a change of weather threw every leaflet.
				Sway->Code = OsdsWind::GustCode() + TEXT(R"HLSL(
float s = saturate(UV0.x);
if (Now.w > 0.5)
{
	float ph = dot(OriginWS.xy, float2(0.0013, 0.0017));
	float b = min(1.1 * Now.z * Now.z, 160.0) * s * s * (0.3 + 0.7 * g + 0.1 * sin(T * 1.7 + ph));
	float f = sin(T * 8.0 + s * 9.0 + ph * 7.0) * min(0.8 * Now.z, 12.0) * s;
	return float3(Now.xy * b, -0.25 * b + f);
}
float v = max(WindMs, 0.0);
float2 dir = WindDir.xy;
float phase = dot(OriginWS.xy, float2(0.0013, 0.0017));
float gust = 0.65 + 0.35 * sin(T * 1.7 + phase) * sin(T * 0.37 + phase * 0.5);
float bend = min(1.1 * v * v, 160.0) * s * s * gust;
float flutter = sin(T * (6.0 + 0.4 * v) + s * 9.0 + phase * 7.0) * min(0.8 * v, 12.0) * s;
return float3(dir * bend, -0.25 * bend + flutter);
)HLSL");
				AddInput(Sway, TEXT("UV0"), TexCoord(Material, 0));
				AddInput(Sway, TEXT("OriginWS"), AddExpression<UMaterialExpressionWorldPosition>(Material)); // the vertex, as before
				AddInput(Sway, TEXT("T"), AddExpression<UMaterialExpressionTime>(Material));
				AddInput(Sway, TEXT("Now"), VectorParam(Material, TEXT("WindNow"), FLinearColor::Transparent), 5);
				AddInput(Sway, TEXT("Field"), VectorParam(Material, TEXT("WindField"), FLinearColor::Transparent), 5);
				AddInput(Sway, TEXT("WindMs"), ScalarParam(Material, TEXT("WindMs"), 0.f));
				AddInput(Sway, TEXT("WindDir"), VectorParam(Material, TEXT("WindDir"), FLinearColor(1.f, 0.f, 0.f, 0.f)));
				Sway->RebuildOutputs();
				Material->GetEditorOnlyData()->WorldPositionOffset.Connect(0, Sway);
			}
			break;
		}
		case EOsdsTileLayer::Signs:
		{
			Custom->Code = SignsCode;
			Custom->AdditionalOutputs.Add({ FName(TEXT("Mask")), CMOT_Float1 });
			Custom->AdditionalOutputs.Add({ FName(TEXT("Emis")), CMOT_Float3 });
			UMaterialExpressionFontSampleParameter* Glyph = AddExpression<UMaterialExpressionFontSampleParameter>(Material);
			Glyph->ParameterName = TEXT("Font"); // the name text components set their font pages by
			Glyph->Font = LoadObject<UFont>(nullptr, TEXT("/Engine/EngineFonts/RobotoDistanceField.RobotoDistanceField"));
			Glyph->FontTexturePage = 0;
			AddInput(Custom, TEXT("Glyph"), Glyph, 4); // the alpha: the distance field
			AddInput(Custom, TEXT("Lights"), ScalarParam(Material, TEXT("Lights"), 0.f));
			Material->BlendMode = BLEND_Masked;
			Custom->RebuildOutputs();
			Material->GetEditorOnlyData()->OpacityMask.Connect(3, Custom);
			Material->GetEditorOnlyData()->EmissiveColor.Connect(4, Custom);
			break;
		}
		case EOsdsTileLayer::Water:
		{
			Custom->Code = WaterCode;
			AddInput(Custom, TEXT("Time"), AddExpression<UMaterialExpressionTime>(Material));
			AddInput(Custom, TEXT("WaveScale"), ScalarParam(Material, TEXT("WaveScale"), 1.f));
			AddInput(Custom, TEXT("WaveDir"), VectorParam(Material, TEXT("WaveDir"), FLinearColor(1.f, 0.f, 0.f, 0.f)));
			{
				// The live tide lifts the open sea (the surface built at mean sea level, about
				// -10 cm in the map's NAVD88 heights), not lakes and pools.
				UMaterialExpressionCustom* Tide = AddExpression<UMaterialExpressionCustom>(Material);
				Tide->OutputType = CMOT_Float3;
				Tide->Inputs.Reset();
				Tide->Description = TEXT("OSDS tide");
				Tide->Code = TEXT("return float3(0.0, 0.0, abs(LP.z + 10.0) < 8.0 ? SeaLevelCm : 0.0);");
				AddInput(Tide, TEXT("LP"), AddExpression<UMaterialExpressionLocalPosition>(Material));
				AddInput(Tide, TEXT("SeaLevelCm"), ScalarParam(Material, TEXT("SeaLevelCm"), 0.f));
				Tide->RebuildOutputs();
				Material->GetEditorOnlyData()->WorldPositionOffset.Connect(0, Tide);
			}
			UMaterialExpressionConstant* Specular = AddExpression<UMaterialExpressionConstant>(Material);
			Specular->R = 0.25f; // F0 ~ 0.02, water
			Material->GetEditorOnlyData()->Specular.Connect(0, Specular);
			break;
		}
		default:
			break;
		}
		Custom->RebuildOutputs();
		// Ground, kerbs and paint give their own Specular (the grazing-sheen rule in AsphaltCode); the road and
		// the building layers wire theirs above.
		if (Layer == EOsdsTileLayer::Terrain || Layer == EOsdsTileLayer::Concrete || Layer == EOsdsTileLayer::Paint)
		{
			const int32 SpecOut = Custom->AdditionalOutputs.IndexOfByPredicate([](const FCustomOutput& O) { return O.OutputName == TEXT("Spec"); });
			check(SpecOut != INDEX_NONE);
			Material->GetEditorOnlyData()->Specular.Connect(SpecOut + 1, Custom);
		}
		// The palms are instanced static meshes drawn with the props (bark) and foliage materials.
		if (Layer == EOsdsTileLayer::Props || Layer == EOsdsTileLayer::Foliage)
		{
			Material->SetUsageByFlag(MATUSAGE_InstancedStaticMeshes, true);
		}
		// The id view (osds.Look.IdView, OsdsIdView): each layer's base colour becomes its id colour, so the
		// BaseColor buffer is a surface-id map for the offline repaint (lab/look/baked-ai-detail.md).
		{
			UMaterialExpressionCustom* IdMix = AddExpression<UMaterialExpressionCustom>(Material);
			IdMix->OutputType = CMOT_Float3;
			IdMix->Inputs.Reset();
			IdMix->Description = TEXT("OSDS id view");
			AddInput(IdMix, TEXT("C"), Custom, 0);
			AddInput(IdMix, TEXT("IdView"), ScalarParam(Material, TEXT("IdView"), 0.f));
			const FLinearColor Id = OsdsIdView::LayerColour(Layer);
			if (Layer == EOsdsTileLayer::Terrain)
			{
				AddInput(IdMix, TEXT("Sub"), Custom, Custom->AdditionalOutputs.Num()); // IdClass is the last output
				IdMix->Code = TEXT("if (IdView < 0.5) return C;\n")
					TEXT("int k = (int)round(Sub);\n")
					TEXT("return k == 1 ? float3(0.0, 0.6, 0.0) : k == 2 ? float3(0.6, 0.5, 0.0) : k == 3 ? float3(0.4, 0.2, 0.0)\n")
					TEXT("  : k == 4 ? float3(0.8, 0.8, 0.0) : k == 5 ? float3(0.5, 0.5, 0.5) : float3(0.0, 0.0, 0.6);");
			}
			else
			{
				AddInput(IdMix, TEXT("IdColour"), VectorParam(Material, TEXT("IdColour"), Id));
				IdMix->Code = TEXT("return IdView > 0.5 ? IdColour.rgb : C;");
			}
			Material->GetEditorOnlyData()->BaseColor.Connect(0, IdMix);
		}
		Material->GetEditorOnlyData()->Roughness.Connect(1, Custom);
		Material->GetEditorOnlyData()->Normal.Connect(2, Custom);
		Material->PreEditChange(nullptr);
		OsdsShaderSafety::PatchForRayTracing(Material);
		Material->PostEditChange();
		return Material;
	}
#endif
}

#if WITH_EDITOR
const TCHAR* UOsdsWorldResources::GrassFieldHlsl()
{
	// The landscape's grass field needs the seam helpers it calls (SeamCode) in front.
	static const FString Code = FString(OsdsWorldMaterials::SeamCode) + OsdsWorldMaterials::GrassFieldCode;
	return *Code;
}
#endif

void UOsdsWorldResources::Initialise()
{
	FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));

	LayerMaterials.SetNum(static_cast<int32>(EOsdsTileLayer::Count));
	for (int32 i = 0; i < LayerMaterials.Num(); ++i)
	{
		const EOsdsTileLayer Layer = static_cast<EOsdsTileLayer>(i);
		// Editor builds make it from the code (a saved copy would hide a change); packaged
		// builds load the copy the OsdsBuildWorldMaterials commandlet saved.
		UMaterialInterface* Material = nullptr;
#if !WITH_EDITOR
		Material = LoadObject<UMaterialInterface>(nullptr, *OsdsWorldMaterials::AssetPath(Layer), nullptr, LOAD_NoWarn | LOAD_Quiet);
#endif
#if WITH_EDITOR
		// Headless runs (automation with -nullrhi) draw nothing: no shader compiles for them.
		if (!Material && FApp::CanEverRender())
		{
			Material = OsdsWorldMaterials::BuildMaterial(this, FName(*(TEXT("M_OSDS") + OsdsWorldMaterials::LayerName(Layer))), Layer, RF_Transient);
		}
#endif
		if (!Material)
		{
			UE_CLOG(FApp::CanEverRender(), LogOsdsWorldResources, Error, TEXT("No material for %s (run the OsdsBuildWorldMaterials commandlet)"), *OsdsWorldMaterials::LayerName(Layer));
			Material = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/EngineMaterials/DefaultMaterial.DefaultMaterial"));
		}
		LayerMaterials[i] = Material;
	}

	auto LoadDetail = [this](const FString& Relative, const TCHAR* Name, FLinearColor& OutMean) -> UTexture2D*
	{
		TArray<FColor> Pixels;
		int32 W = 0, H = 0;
		const FString Path = FPaths::Combine(OsdsTileData::RepositoryRoot(), Relative);
		if (!DecodeImageFile(Path, Pixels, W, H))
		{
			UE_LOG(LogOsdsWorldResources, Warning, TEXT("Missing detail texture %s"), *Path);
			return nullptr;
		}
		OutMean = MeanLinear(Pixels);
		return CreateTexture(this, Name, Pixels, W, H, true, true);
	};
	AsphaltTexture = LoadDetail(TEXT("data/art/ground/asphalt.jpg"), TEXT("T_OsdsAsphalt"), AsphaltMean);
	// The lawn's micro texture: ambientCG Grass004 (CC0, a 2K blade-level scan, scripts/fetch-cc0.ps1
	// -Resolution 2k) when fetched, else the 640 px photograph kept in git.
	GrassTexture = FPaths::FileExists(FPaths::Combine(OsdsTileData::RepositoryRoot(), TEXT("data/art/cc0/ambientcg/Grass004/Grass004_2K-JPG_Color.jpg")))
		? LoadDetail(TEXT("data/art/cc0/ambientcg/Grass004/Grass004_2K-JPG_Color.jpg"), TEXT("T_OsdsGrass"), GrassMean)
		: LoadDetail(TEXT("data/art/ground/grass-detail.jpg"), TEXT("T_OsdsGrass"), GrassMean);
	SandTexture = LoadDetail(TEXT("data/art/ground/mineral-ground.png"), TEXT("T_OsdsSand"), SandMean);
	// The AI detail kit (lab/detail-kit, docs/research/world-detail-methods.md): albedo ratios and
	// normals, 4 x 2 slices; when missing, a flat stand-in (ratio 1, flat normal) keeps it inert.
	auto LoadKit = [this](const TCHAR* Relative, const TCHAR* Name) -> UTexture2D*
	{
		TArray<FColor> Pixels;
		int32 W = 0, H = 0;
		const FString Path = FPaths::Combine(OsdsTileData::RepositoryRoot(), Relative);
		if (!DecodeImageFile(Path, Pixels, W, H))
		{
			UE_LOG(LogOsdsWorldResources, Warning, TEXT("Missing detail kit %s"), *Path);
			return nullptr;
		}
		return CreateTexture(this, Name, Pixels, W, H, true, true);
	};
	DetailAlbTexture = LoadKit(TEXT("data/art/detail-kit/detail-albedo.png"), TEXT("T_OsdsDetailAlb"));
	DetailNrmTexture = LoadKit(TEXT("data/art/detail-kit/detail-normal.png"), TEXT("T_OsdsDetailNrm"));
	RoomsTexture = LoadKit(TEXT("data/art/rooms/rooms.png"), TEXT("T_OsdsRooms")); // missing: the drawn rooms stay
	WearTexture = LoadKit(TEXT("data/art/surfaces/wear.png"), TEXT("T_OsdsWear")); // missing: the drawn wear stays
	if (!DetailAlbTexture || !DetailNrmTexture)
	{
		TArray<FColor> Flat;
		Flat.Init(FColor(188, 188, 188, 128), 4 * 4); // sRGB 188 = linear 0.5: ratio 1, normal flat
		DetailAlbTexture = CreateTexture(this, TEXT("T_OsdsDetailAlbFlat"), Flat, 4, 4, true, true);
		DetailNrmTexture = DetailAlbTexture;
	}
	{
		TArray<FColor> Noise;
		MakeFieldNoise(FieldNoiseSize, Noise);
		FieldNoiseTexture = CreateTexture(this, TEXT("T_OsdsFieldNoise"), Noise, FieldNoiseSize, FieldNoiseSize, true, true);
	}
	TArray<FColor> Grey;
	Grey.Init(FColor(128, 128, 128, 255), 4 * 4);
	BlankTexture = CreateTexture(this, TEXT("T_OsdsBlank"), Grey, 4, 4, true, true);
	BuildMaterialLayerTextures();
	if (!AsphaltTexture) { AsphaltTexture = BlankTexture; AsphaltMean = MeanLinear(Grey); }
	if (!GrassTexture) { GrassTexture = BlankTexture; GrassMean = MeanLinear(Grey); }
	if (!SandTexture) { SandTexture = BlankTexture; SandMean = MeanLinear(Grey); }

	if (FApp::CanEverRender())
	{
		BuildPalmMeshes();
		// The materials a drive meets later (potholes, tyre marks and smoke, rain, water on the lens, the racing line): made or loaded
		// here, before the start. Made on first use, each stopped the drive; the Brush's took 637 ms (#278).
		const double WarmStart = FPlatformTime::Seconds();
		OsdsBrush::Warm();
		UOsdsTyreMarks::GetMaterial();
		UOsdsTyreEffects::GetMaterial();
		OsdsRain::GetMaterial();
		OsdsOvercast::GetMaterial();
		FOsdsDunk::GetMaterial();
		FOsdsDriveHud::LinePaintMaterial();
		OsdsThin::Warm();
		OsdsRealWater::Warm();
		UE_LOG(LogOsdsWorldResources, Display, TEXT("Drive materials ready in %.0f ms"), (FPlatformTime::Seconds() - WarmStart) * 1000.0);
	}
}

namespace OsdsWorldMaterials
{
	void DescribeLods(const TArray<FOsdsMeshData>& Lods, TArray<TUniquePtr<FMeshDescription>>& Out)
	{
		const FName Slot(TEXT("Slot0"));
		for (const FOsdsMeshData& Part : Lods)
		{
			FMeshDescription& Description = *Out.Add_GetRef(MakeUnique<FMeshDescription>());
			FStaticMeshAttributes Attributes(Description);
			Attributes.Register();
			TVertexAttributesRef<FVector3f> Positions = Attributes.GetVertexPositions();
			TVertexInstanceAttributesRef<FVector3f> Normals = Attributes.GetVertexInstanceNormals();
			TVertexInstanceAttributesRef<FVector4f> Colors = Attributes.GetVertexInstanceColors();
			TVertexInstanceAttributesRef<FVector2f> UVs = Attributes.GetVertexInstanceUVs();
			UVs.SetNumChannels(3);
			const FPolygonGroupID Group = Description.CreatePolygonGroup();
			Attributes.GetPolygonGroupMaterialSlotNames()[Group] = Slot;
			TArray<FVertexInstanceID> Instances;
			Instances.SetNum(Part.Positions.Num());
			for (int32 V = 0; V < Part.Positions.Num(); ++V)
			{
				const FVertexID Vertex = Description.CreateVertex();
				Positions[Vertex] = FVector3f(Part.Positions[V]);
				const FVertexInstanceID Instance = Description.CreateVertexInstance(Vertex);
				Normals[Instance] = FVector3f(Part.Normals[V]);
				const FLinearColor& C = Part.Colors[V];
				Colors[Instance] = FVector4f(C.R, C.G, C.B, C.A);
				UVs.Set(Instance, 0, FVector2f(Part.UV0.IsValidIndex(V) ? Part.UV0[V] : FVector2D::ZeroVector));
				UVs.Set(Instance, 1, FVector2f(Part.UV1.IsValidIndex(V) ? Part.UV1[V] : FVector2D::ZeroVector));
				UVs.Set(Instance, 2, FVector2f(Part.UV2.IsValidIndex(V) ? Part.UV2[V] : FVector2D(FOsdsMeshData::AcrossOffRoad, 0.0)));
				Instances[V] = Instance;
			}
			for (int32 I = 0; I + 2 < Part.Indices.Num(); I += 3)
			{
				const int32 A = Part.Indices[I], B = Part.Indices[I + 1], C = Part.Indices[I + 2];
				if (A != B && B != C && A != C) Description.CreateTriangle(Group, { Instances[A], Instances[B], Instances[C] });
			}
			FStaticMeshOperations::ComputeTriangleTangentsAndNormals(Description);
			FStaticMeshOperations::ComputeTangentsAndNormals(Description, EComputeNTBsFlags::Tangents | EComputeNTBsFlags::WeightedNTBs);
		}
	}

	UStaticMesh* BuildRuntimeLods(const FName Name, const TArray<FOsdsMeshData>& Lods)
	{
		TArray<TUniquePtr<FMeshDescription>> Described;
		DescribeLods(Lods, Described);
		return BuildRuntimeLods(Name, Described);
	}

	UStaticMesh* BuildRuntimeLods(const FName Name, const TArray<TUniquePtr<FMeshDescription>>& Lods)
	{
		UStaticMesh* Mesh = NewObject<UStaticMesh>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), Name), RF_Transient);
		Mesh->GetStaticMaterials().Add_GetRef(FStaticMaterial(UMaterial::GetDefaultMaterial(MD_Surface), FName(TEXT("Slot0")))).UVChannelData = FMeshUVChannelInfo(1.f);
		Mesh->bSupportRayTracing = false;
		TArray<const FMeshDescription*> Descriptions;
		for (const TUniquePtr<FMeshDescription>& L : Lods) Descriptions.Add(L.Get());
		UStaticMesh::FBuildMeshDescriptionsParams Params;
		Params.bMarkPackageDirty = false;
		Params.bUseHashAsGuid = true;
		Params.bBuildSimpleCollision = false;
		Params.bCommitMeshDescription = true;
		Params.bAllowCpuAccess = false;
		Params.bFastBuild = true;
		return Mesh->BuildFromMeshDescriptions(Descriptions, Params) ? Mesh : nullptr;
	}

	UStaticMesh* BuildRuntimeMesh(const FName Name, const TArray<const FOsdsMeshData*>& Parts, bool bWaitForCompile, bool bFullBuild)
	{
		FMeshDescription Description;
		FStaticMeshAttributes Attributes(Description);
		Attributes.Register();
		TVertexAttributesRef<FVector3f> Positions = Attributes.GetVertexPositions();
		TVertexInstanceAttributesRef<FVector3f> Normals = Attributes.GetVertexInstanceNormals();
		TVertexInstanceAttributesRef<FVector4f> Colors = Attributes.GetVertexInstanceColors();
		TVertexInstanceAttributesRef<FVector2f> UVs = Attributes.GetVertexInstanceUVs();
		UVs.SetNumChannels(3);
		TPolygonGroupAttributesRef<FName> SlotNames = Attributes.GetPolygonGroupMaterialSlotNames();
		UStaticMesh* Mesh = NewObject<UStaticMesh>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), Name), RF_Transient);
		TArray<FVertexInstanceID> Instances;
		for (int32 S = 0; S < Parts.Num(); ++S)
		{
			const FOsdsMeshData& Part = *Parts[S];
			const FPolygonGroupID Group = Description.CreatePolygonGroup();
			const FName Slot(*FString::Printf(TEXT("Slot%d"), S));
			SlotNames[Group] = Slot;
			Mesh->GetStaticMaterials().Add_GetRef(FStaticMaterial(UMaterial::GetDefaultMaterial(MD_Surface), Slot)).UVChannelData = FMeshUVChannelInfo(1.f);
			Instances.SetNum(Part.Positions.Num());
			for (int32 V = 0; V < Part.Positions.Num(); ++V)
			{
				const FVertexID Vertex = Description.CreateVertex();
				Positions[Vertex] = FVector3f(Part.Positions[V]);
				const FVertexInstanceID Instance = Description.CreateVertexInstance(Vertex);
				Normals[Instance] = FVector3f(Part.Normals[V]);
				const FLinearColor& C = Part.Colors[V];
				Colors[Instance] = FVector4f(C.R, C.G, C.B, C.A);
				UVs.Set(Instance, 0, FVector2f(Part.UV0.IsValidIndex(V) ? Part.UV0[V] : FVector2D::ZeroVector));
				UVs.Set(Instance, 1, FVector2f(Part.UV1.IsValidIndex(V) ? Part.UV1[V] : FVector2D::ZeroVector));
				UVs.Set(Instance, 2, FVector2f(Part.UV2.IsValidIndex(V) ? Part.UV2[V] : FVector2D(FOsdsMeshData::AcrossOffRoad, 0.0)));
				Instances[V] = Instance;
			}
			for (int32 I = 0; I + 2 < Part.Indices.Num(); I += 3)
			{
				const int32 A = Part.Indices[I], B = Part.Indices[I + 1], C = Part.Indices[I + 2];
				if (A == B || B == C || A == C) continue;
				Description.CreateTriangle(Group, { Instances[A], Instances[B], Instances[C] });
			}
		}
		// Hardware Lumen (High and Ultra) traces these meshes: outside the editor they get no
		// distance field, so without ray-tracing geometry Lumen could not see the world at all.
		Mesh->bSupportRayTracing = true;
		UStaticMesh::FBuildMeshDescriptionsParams Params;
		Params.bMarkPackageDirty = false;
		Params.bUseHashAsGuid = true;
		Params.bBuildSimpleCollision = false;
		Params.bCommitMeshDescription = true;
		Params.bAllowCpuAccess = false;
#if WITH_EDITOR
		if (bFullBuild)
		{
		// The full build keeps the authored normals and makes a mesh distance field (Lumen).
		Params.bFastBuild = false;
		Mesh->SetNumSourceModels(1);
		FMeshBuildSettings& Build = Mesh->GetSourceModel(0).BuildSettings;
		Build.bRecomputeNormals = false;
		Build.bRecomputeTangents = true;
		Build.bUseMikkTSpace = true;
		Build.bGenerateLightmapUVs = false;
		Build.bRemoveDegenerates = true;
		Build.bUseFullPrecisionUVs = true;
		}
		else
		{
			Params.bFastBuild = true;
			FStaticMeshOperations::ComputeTriangleTangentsAndNormals(Description);
			FStaticMeshOperations::ComputeTangentsAndNormals(Description, EComputeNTBsFlags::Tangents | EComputeNTBsFlags::WeightedNTBs);
		}
#else
		Params.bFastBuild = true;
		FStaticMeshOperations::ComputeTriangleTangentsAndNormals(Description);
			FStaticMeshOperations::ComputeTangentsAndNormals(Description, EComputeNTBsFlags::Tangents | EComputeNTBsFlags::WeightedNTBs);
#endif
		TArray<const FMeshDescription*> Descriptions = { &Description };
		if (!Mesh->BuildFromMeshDescriptions(Descriptions, Params))
		{
			return nullptr;
		}
#if WITH_EDITOR
		if (bWaitForCompile)
		{
			FStaticMeshCompilingManager::Get().FinishCompilation({ Mesh });
		}
#endif
		// A fast build (outside the editor, or the trees) makes no mesh cards (#164).
#if WITH_EDITOR
		if (!bFullBuild)
#endif
		{
			OsdsTileBuilder::AddLumenCards(*Mesh->GetRenderData());
		}
		return Mesh;
	}
}

UStaticMesh* UOsdsWorldResources::VenueMesh(EOsdsVenueMesh Kind)
{
	const int32 K = static_cast<int32>(Kind);
	if (K < 0 || K >= static_cast<int32>(EOsdsVenueMesh::Count)) return nullptr;
	VenueMeshes.SetNum(static_cast<int32>(EOsdsVenueMesh::Count));
	if (VenueMeshes[K]) return VenueMeshes[K];
	const OsdsVenueMeshes::FInfo Info = OsdsVenueMeshes::Info(Kind);
	TArray<FOsdsMeshData> Lods;
	Lods.SetNum(Info.Lods);
	for (int32 L = 0; L < Info.Lods; ++L) OsdsVenueMeshes::Build(Kind, L, Lods[L]);
	UStaticMesh* Mesh = OsdsWorldMaterials::BuildRuntimeLods(*FString::Printf(TEXT("SM_OsdsVenue%d"), K), Lods);
	if (!Mesh)
	{
		UE_LOG(LogOsdsWorldResources, Error, TEXT("Race venue mesh %d did not build"), K);
		return nullptr;
	}
	TArray<FStaticMaterial>& Slots = Mesh->GetStaticMaterials();
	if (Slots.Num() < 1) Slots.SetNum(1);
	Slots[0].MaterialInterface = PalmBarkMaterial; // the prop material with the shared grain, as the palms' trunks
	const double RadiusM = Mesh->GetBounds().SphereRadius / 100.0;
	if (FStaticMeshRenderData* Data = Mesh->GetRenderData())
	{
		// A mesh's screen size at a distance, 90 degrees across at 16:9: 1.78 r / d.
		Data->ScreenSize[0].Default = 4.f;
		for (int32 L = 1; L < Info.Lods; ++L) Data->ScreenSize[L].Default = static_cast<float>(1.78 * RadiusM / Info.LodAtM[L - 1]);
	}
	Mesh->CreateBodySetup();
	if (UBodySetup* Body = Mesh->GetBodySetup())
	{
		Body->CollisionTraceFlag = CTF_UseSimpleAsComplex;
		if (Info.bCollide)
		{
			const FBox Box = Mesh->GetBounds().GetBox();
			FKBoxElem Elem(Box.GetSize().X, Box.GetSize().Y, Box.GetSize().Z);
			Elem.Center = Box.GetCenter();
			Body->AggGeom.BoxElems.Add(Elem);
			Body->CreatePhysicsMeshes();
		}
	}
	VenueMeshes[K] = Mesh;
	return Mesh;
}

void UOsdsWorldResources::BuildPalmMeshes()
{
	PalmBarkMaterial = UMaterialInstanceDynamic::Create(GetLayerMaterial(EOsdsTileLayer::Props), this);
	PalmBarkMaterial->SetTextureParameterValue(TEXT("Grain"), AsphaltTexture);
	PalmBarkMaterial->SetVectorParameterValue(TEXT("GrainMean"), AsphaltMean);
	UMaterialInterface* Foliage = GetLayerMaterial(EOsdsTileLayer::Foliage);
	PalmFrondMaterial = Foliage ? UMaterialInstanceDynamic::Create(Foliage, this) : nullptr;
	OsdsWind::Follow(PalmFrondMaterial); // the same gusts as the trees and the grass
	PalmMeshes.Reset();
	for (int32 Variant = 0; Variant < OsdsTileDetail::PalmVariants; ++Variant)
	{
		FOsdsMeshData Trunk, Fronds;
		OsdsTileDetail::BuildPalmVariant(Variant, Trunk, Fronds);
		UStaticMesh* Mesh = OsdsWorldMaterials::BuildRuntimeMesh(*FString::Printf(TEXT("SM_OsdsPalm%d"), Variant), { &Trunk, &Fronds }, true, true);
		if (!Mesh)
		{
			UE_LOG(LogOsdsWorldResources, Error, TEXT("Palm variant %d did not build"), Variant);
			continue;
		}
		// UStaticMesh::SetMaterial is editor-only; a packaged build sets the slots directly
		// (the mesh is not drawn yet, so its render proxy picks them up).
		TArray<FStaticMaterial>& Slots = Mesh->GetStaticMaterials();
		if (Slots.Num() < 2)
		{
			Slots.SetNum(2);
		}
		Slots[0].MaterialInterface = PalmBarkMaterial;
		Slots[1].MaterialInterface = PalmFrondMaterial;
		// Collision: the bole and the lower trunk (the fronds are well above a car).
		Mesh->CreateBodySetup();
		if (UBodySetup* Body = Mesh->GetBodySetup())
		{
			Body->CollisionTraceFlag = CTF_UseSimpleAsComplex;
			FKSphylElem Capsule(22.f, 260.f);
			Capsule.Center = FVector(0.0, 0.0, 150.0);
			Body->AggGeom.SphylElems.Add(Capsule);
			Body->CreatePhysicsMeshes();
		}
		PalmMeshes.Add(Mesh);
	}
	UE_LOG(LogOsdsWorldResources, Display, TEXT("Built %d palm meshes"), PalmMeshes.Num());
}

UMaterialInterface* UOsdsWorldResources::GetLayerMaterial(EOsdsTileLayer Layer) const
{
	const int32 Index = static_cast<int32>(Layer);
	return LayerMaterials.IsValidIndex(Index) ? LayerMaterials[Index].Get() : nullptr;
}

void UOsdsWorldResources::AddLayerInstance(EOsdsTileLayer Layer, UMaterialInstanceDynamic* Instance)
{
	const int32 Index = static_cast<int32>(Layer);
	if (!Instance || Index < 0 || Index >= static_cast<int32>(EOsdsTileLayer::Count)) return;
	TArray<TWeakObjectPtr<UMaterialInstanceDynamic>>& List = LayerInstances[Index];
	// The tiles that left: their instances go from the list here, so it stays as long as the loaded tiles need.
	List.RemoveAllSwap([](const TWeakObjectPtr<UMaterialInstanceDynamic>& M) { return !M.IsValid(); });
	List.AddUnique(Instance);
	ApplySurfaceWeather(SurfaceWeather, Layer, *Instance);
}

void UOsdsWorldResources::ForEachLayerInstance(EOsdsTileLayer Layer, TFunctionRef<void(UMaterialInstanceDynamic&)> Do)
{
	const int32 Index = static_cast<int32>(Layer);
	if (Index < 0 || Index >= static_cast<int32>(EOsdsTileLayer::Count)) return;
	for (const TWeakObjectPtr<UMaterialInstanceDynamic>& M : LayerInstances[Index])
	{
		if (UMaterialInstanceDynamic* Instance = M.Get()) Do(*Instance);
	}
}

bool UOsdsWorldResources::ApplySurfaceWeather(const FOsdsSurfaceWeather& Weather, EOsdsTileLayer Layer, UMaterialInstanceDynamic& Instance)
{
	switch (Layer)
	{
	// Kerbs, gutters, walks and the road paint get as wet as the asphalt they sit in; the walls, earth and grass take the same rain.
	case EOsdsTileLayer::Asphalt:
	case EOsdsTileLayer::Building:
	case EOsdsTileLayer::Concrete:
	case EOsdsTileLayer::Paint:
	case EOsdsTileLayer::Terrain:
		if (!Weather.Wet.IsSet()) return false;
		Instance.SetScalarParameterValue(TEXT("Wet"), *Weather.Wet);
		return true;
	case EOsdsTileLayer::Water:
		if (!Weather.Sea.IsSet()) return false;
		Instance.SetScalarParameterValue(TEXT("SeaLevelCm"), Weather.Sea->LevelCm);
		Instance.SetScalarParameterValue(TEXT("WaveScale"), Weather.Sea->WaveScale);
		Instance.SetVectorParameterValue(TEXT("WaveDir"), Weather.Sea->WaveDir);
		return true;
	default:
		return false;
	}
}

int32 UOsdsWorldResources::SetSurfaceWeather(const FOsdsSurfaceWeather& Weather)
{
	if (Weather == SurfaceWeather) return 0;
	SurfaceWeather = Weather;
	int32 Written = 0;
	for (int32 Index = 0; Index < static_cast<int32>(EOsdsTileLayer::Count); ++Index)
	{
		const EOsdsTileLayer Layer = static_cast<EOsdsTileLayer>(Index);
		ForEachLayerInstance(Layer, [&](UMaterialInstanceDynamic& M) { Written += ApplySurfaceWeather(Weather, Layer, M) ? 1 : 0; });
	}
	return Written;
}

UTexture2D* UOsdsWorldResources::FindAerial(const FString& Key) const
{
	const TObjectPtr<UTexture2D>* Found = Aerials.Find(Key);
	return Found ? Found->Get() : nullptr;
}

UTexture2D* UOsdsWorldResources::AddAerial(const FString& Key, const TArray<FColor>& Pixels, int32 Width, int32 Height)
{
	if (UTexture2D* Existing = FindAerial(Key))
	{
		return Existing;
	}
	UTexture2D* Texture = CreateTexture(this, NAME_None, Pixels, Width, Height, true, false);
	if (Texture)
	{
		Aerials.Add(Key, Texture);
	}
	return Texture;
}

UTexture2D* UOsdsWorldResources::ReplaceAerial(const FString& Key, const TArray<FColor>& Pixels, int32 Width, int32 Height, UTexture2D*& OutNew)
{
	OutNew = nullptr;
	UTexture2D* Old = FindAerial(Key);
	if (!Old)
	{
		return nullptr;
	}
	OutNew = CreateTexture(this, NAME_None, Pixels, Width, Height, true, false);
	if (OutNew)
	{
		Aerials.Add(Key, OutNew);
	}
	return Old;
}

UTexture2D* UOsdsWorldResources::AddAerialMips(const FString& Key, TArray<TArray<FColor>>&& Mips, int32 Width, int32 Height)
{
	if (UTexture2D* Existing = FindAerial(Key))
	{
		return Existing;
	}
	UTexture2D* Texture = CreateTextureFromMips(this, NAME_None, MoveTemp(Mips), Width, Height, true, false);
	if (Texture)
	{
		Aerials.Add(Key, Texture);
	}
	return Texture;
}

UTexture2D* UOsdsWorldResources::ReplaceAerialMips(const FString& Key, TArray<TArray<FColor>>&& Mips, int32 Width, int32 Height, UTexture2D*& OutNew)
{
	OutNew = nullptr;
	UTexture2D* Old = FindAerial(Key);
	if (!Old)
	{
		return nullptr;
	}
	OutNew = CreateTextureFromMips(this, NAME_None, MoveTemp(Mips), Width, Height, true, false);
	if (OutNew)
	{
		Aerials.Add(Key, OutNew);
	}
	return Old;
}

void UOsdsWorldResources::TrimAerials(const TSet<FString>& Keep)
{
	for (auto It = Aerials.CreateIterator(); It; ++It)
	{
		if (!Keep.Contains(It.Key()))
		{
			It.RemoveCurrent();
		}
	}
}

bool UOsdsWorldResources::DecodeImageFile(const FString& Path, TArray<FColor>& OutPixels, int32& OutWidth, int32& OutHeight)
{
	TArray<uint8> Bytes;
	if (Path.IsEmpty() || !FFileHelper::LoadFileToArray(Bytes, *Path, FILEREAD_Silent) || Bytes.Num() < 8)
	{
		return false;
	}
	IImageWrapperModule* Module = FModuleManager::GetModulePtr<IImageWrapperModule>(TEXT("ImageWrapper"));
	if (!Module)
	{
		if (!IsInGameThread())
		{
			return false;
		}
		Module = &FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
	}
	const EImageFormat Format = Module->DetectImageFormat(Bytes.GetData(), Bytes.Num());
	if (Format == EImageFormat::Invalid)
	{
		return false;
	}
	TSharedPtr<IImageWrapper> Wrapper = Module->CreateImageWrapper(Format);
	TArray<uint8> Raw;
	if (!Wrapper.IsValid() || !Wrapper->SetCompressed(Bytes.GetData(), Bytes.Num()) || !Wrapper->GetRaw(ERGBFormat::BGRA, 8, Raw))
	{
		return false;
	}
	OutWidth = Wrapper->GetWidth();
	OutHeight = Wrapper->GetHeight();
	if (Raw.Num() != OutWidth * OutHeight * 4)
	{
		return false;
	}
	OutPixels.SetNumUninitialized(OutWidth * OutHeight);
	FMemory::Memcpy(OutPixels.GetData(), Raw.GetData(), Raw.Num());
	return true;
}

void UOsdsWorldResources::BuildMaterialLayerTextures()
{
	MaterialTableTexture = nullptr; MaterialAlbedoAtlas = nullptr; MaterialDataAtlas = nullptr;
	MaterialScansNotLoaded = 0;
	if (!OsdsMaterialLayer::IsOn() || !FApp::CanEverRender()) return;
	const double Start = FPlatformTime::Seconds();
	// sRGB-encode a linear 0-1 value, so a texture sampled as colour gives it back (the data in these
	// textures is not colour, and the material's colour sampler decodes sRGB).
	auto Encode = [](float V) { return FLinearColor(V, V, V).ToFColor(true).R; };
	auto Byte = [](float V) { return static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(V * 255.f), 0, 255)); };
	{
		TArray<FColor> Texels;
		OsdsMaterialLayer::BuildTexels(Texels);
		for (FColor& C : Texels)
		{
			C = FColor(Encode(C.R / 255.f), Encode(C.G / 255.f), Encode(C.B / 255.f), C.A);
		}
		MaterialTableTexture = CreateTexture(this, TEXT("T_OsdsMaterialTable"), Texels, OsdsMaterialLayer::TableTexelsPerRow, OsdsMaterialLayer::TableRows, true, false);
		if (MaterialTableTexture)
		{
			MaterialTableTexture->Filter = TF_Nearest;
			MaterialTableTexture->UpdateResource();
		}
	}
	// The atlases: 4 x 3 cells of 1024 px, one scan each (Poly Haven, CC0, fetched into data/art/cc0).
	using namespace OsdsMaterialLayer;
	const int32 Cell = AtlasCellPx, W = AtlasColumns * Cell, H = AtlasRows * Cell;
	TArray<FColor> Alb, Dat;
	Alb.Init(FColor(Encode(0.5f), Encode(0.5f), Encode(0.5f), 255), W * H);        // ratio 1 (stored half)
	Dat.Init(FColor(Encode(0.5f), Encode(0.5f), Encode(0.5f), Byte(0.5f)), W * H); // flat normal, ratio 1, mid height
	std::atomic<int32> Loaded{ 0 };
	std::atomic<int32> Whole{ 0 }; // the sets with all five maps
	ParallelFor(AtlasCells, [&](int32 C)
	{
		const FString Set = AtlasSetOfCell(C);
		if (Set.IsEmpty()) return;
		const FString Dir = FPaths::Combine(OsdsTileData::RepositoryRoot(), TEXT("data/art/cc0/polyhaven"), Set);
		auto Read = [&](const TCHAR* Kind, TArray<FColor>& Out) -> bool
		{
			int32 SW = 0, SH = 0;
			TArray<FColor> Src;
			if (!DecodeImageFile(FPaths::Combine(Dir, FString::Printf(TEXT("%s_%s_1k.jpg"), *Set, Kind)), Src, SW, SH)) return false;
			Out.SetNumUninitialized(Cell * Cell);
			for (int32 y = 0; y < Cell; ++y)
				for (int32 x = 0; x < Cell; ++x)
					Out[y * Cell + x] = Src[(y * SH / Cell) * SW + (x * SW / Cell)];
			return true;
		};
		TArray<FColor> Diff, Nor, Rough, Ao, Disp;
		if (!Read(TEXT("diff"), Diff) || !Read(TEXT("nor_gl"), Nor) || !Read(TEXT("rough"), Rough)) return;
		const bool bAo = Read(TEXT("ao"), Ao), bDisp = Read(TEXT("disp"), Disp);
		// The albedo scan as a ratio over its own mean (the wall keeps its own measured colour), the cavities
		// a little darker by the scan's occlusion; the roughness likewise as a ratio.
		TArray<FLinearColor> Lin;
		Lin.SetNumUninitialized(Cell * Cell);
		double Sum[3] = { 0, 0, 0 }, RoughSum = 0.0;
		for (int32 i = 0; i < Cell * Cell; ++i)
		{
			FLinearColor L(Diff[i]);
			if (bAo) L *= FMath::Lerp(1.f, Ao[i].R / 255.f, 0.6f);
			Lin[i] = L;
			Sum[0] += L.R; Sum[1] += L.G; Sum[2] += L.B;
			RoughSum += Rough[i].R / 255.0;
		}
		const float N = static_cast<float>(Cell) * Cell;
		const FLinearColor Mean(Sum[0] / N, Sum[1] / N, Sum[2] / N);
		const float RoughMean = FMath::Max(static_cast<float>(RoughSum / N), 0.02f);
		const int32 X0 = (C % AtlasColumns) * Cell, Y0 = (C / AtlasColumns) * Cell;
		for (int32 y = 0; y < Cell; ++y)
		{
			for (int32 x = 0; x < Cell; ++x)
			{
				const int32 i = y * Cell + x;
				const FLinearColor& L = Lin[i];
				Alb[(Y0 + y) * W + X0 + x] = FColor(Encode(FMath::Clamp(L.R / FMath::Max(Mean.R, 0.01f) * 0.5f, 0.f, 1.f)),
					Encode(FMath::Clamp(L.G / FMath::Max(Mean.G, 0.01f) * 0.5f, 0.f, 1.f)), Encode(FMath::Clamp(L.B / FMath::Max(Mean.B, 0.01f) * 0.5f, 0.f, 1.f)), 255);
				Dat[(Y0 + y) * W + X0 + x] = FColor(Encode(Nor[i].R / 255.f), Encode(Nor[i].G / 255.f),
					Encode(FMath::Clamp(Rough[i].R / 255.f / RoughMean * 0.5f, 0.f, 1.f)), bDisp ? Disp[i].R : Byte(0.5f));
			}
		}
		++Loaded;
		if (bAo && bDisp) ++Whole;
	});
	int32 Named = 0;
	for (int32 C = 0; C < AtlasCells; ++C) Named += AtlasSetOfCell(C).IsEmpty() ? 0 : 1;
	MaterialScansNotLoaded = Named - Whole.load();
	if (MaterialScansNotLoaded > 0 && Loaded.load() > 0)
	{
		UE_LOG(LogOsdsWorldResources, Warning, TEXT("Material layer: %d of %d scan sets have a map that is missing or cannot be read (scripts/fetch-cc0.ps1)"), MaterialScansNotLoaded, Named);
	}
	if (Loaded.load() == 0)
	{
		UE_LOG(LogOsdsWorldResources, Warning, TEXT("Material layer: no scans under data/art/cc0/polyhaven (scripts/fetch-cc0.ps1): the walls keep the knowledge's numbers without the scans' detail"));
		return;
	}
	MaterialAlbedoAtlas = CreateTexture(this, TEXT("T_OsdsMaterialAlbedoAtlas"), Alb, W, H, true, false);
	MaterialDataAtlas = CreateTexture(this, TEXT("T_OsdsMaterialDataAtlas"), Dat, W, H, true, false);
	if (!MaterialAlbedoAtlas || !MaterialDataAtlas) MaterialScansNotLoaded = Named;
	UE_LOG(LogOsdsWorldResources, Display, TEXT("Material layer: %d of %d scans in the atlases, %.2f s"), Loaded.load(), AtlasCells, FPlatformTime::Seconds() - Start);
}

FLinearColor UOsdsWorldResources::MeanLinear(const TArray<FColor>& Pixels)
{
	if (Pixels.Num() == 0)
	{
		return FLinearColor(0.2f, 0.2f, 0.2f);
	}
	double R = 0, G = 0, B = 0;
	for (const FColor& C : Pixels)
	{
		const FLinearColor L(C); // sRGB decode
		R += L.R; G += L.G; B += L.B;
	}
	return FLinearColor(R / Pixels.Num(), G / Pixels.Num(), B / Pixels.Num(), 1.0);
}

float UOsdsWorldResources::FieldNoiseValue(int32 Size, int32 Channel, int32 X, int32 Y)
{
	// A lattice value in [0, 1) per (channel, octave, cell); cells wrap by the octave's count.
	auto Lattice = [Channel](int32 Octave, int32 I, int32 J) -> float
	{
		uint32 H = static_cast<uint32>(I) * 0x8da6b343u ^ static_cast<uint32>(J) * 0xd8163841u ^ static_cast<uint32>(Channel * 4 + Octave + 1) * 0xcb1ab31fu;
		H ^= H >> 16; H *= 0x7feb352du; H ^= H >> 15; H *= 0x846ca68bu; H ^= H >> 16;
		return (H >> 8) * (1.0f / 16777216.0f);
	};
	static const float Weight[3] = { 0.571f, 0.286f, 0.143f };
	float Sum = 0.0f;
	for (int32 Octave = 0; Octave < 3; ++Octave)
	{
		const int32 Cells = 256 << Octave;
		const double Px = (X + 0.5) * Cells / Size, Py = (Y + 0.5) * Cells / Size;
		const int32 I = FMath::FloorToInt(Px), J = FMath::FloorToInt(Py);
		const float Fx = static_cast<float>(Px - I), Fy = static_cast<float>(Py - J);
		const float Ux = Fx * Fx * (3.0f - 2.0f * Fx), Uy = Fy * Fy * (3.0f - 2.0f * Fy);
		auto W = [Cells](int32 K) { return ((K % Cells) + Cells) % Cells; };
		const float A = Lattice(Octave, W(I), W(J)), B = Lattice(Octave, W(I + 1), W(J));
		const float C = Lattice(Octave, W(I), W(J + 1)), D = Lattice(Octave, W(I + 1), W(J + 1));
		Sum += Weight[Octave] * FMath::Lerp(FMath::Lerp(A, B, Ux), FMath::Lerp(C, D, Ux), Uy);
	}
	return FMath::Clamp(Sum, 0.0f, 1.0f);
}

void UOsdsWorldResources::MakeFieldNoise(int32 Size, TArray<FColor>& OutPixels)
{
	OutPixels.SetNumUninitialized(Size * Size);
	ParallelFor(Size, [Size, &OutPixels](int32 Y)
	{
		for (int32 X = 0; X < Size; ++X)
		{
			auto Srgb = [](float V) { return FLinearColor(V, V, V).ToFColor(true).R; };
			OutPixels[Y * Size + X] = FColor(Srgb(FieldNoiseValue(Size, 0, X, Y)), Srgb(FieldNoiseValue(Size, 1, X, Y)), Srgb(FieldNoiseValue(Size, 2, X, Y)),
				static_cast<uint8>(FMath::RoundToInt(FieldNoiseValue(Size, 3, X, Y) * 255.0f)));
		}
	});
}

UTexture2D* UOsdsWorldResources::CreateTexture(UObject* Outer, FName Name, const TArray<FColor>& Pixels, int32 Width, int32 Height, bool bSRGB, bool bWrap)
{
	if (Width <= 0 || Height <= 0 || Pixels.Num() != Width * Height)
	{
		return nullptr;
	}
	TArray<TArray<FColor>> Mips;
	BuildMipChain(Pixels, Width, Height, bSRGB, Mips);
	return CreateTextureFromMips(Outer, Name, MoveTemp(Mips), Width, Height, bSRGB, bWrap);
}

void UOsdsWorldResources::BuildMipChain(const TArray<FColor>& Pixels, int32 Width, int32 Height, bool bSRGB, TArray<TArray<FColor>>& OutMips)
{
	OutMips.Reset();
	if (Width <= 0 || Height <= 0 || Pixels.Num() != Width * Height)
	{
		return;
	}
	// Box-filtered mip chain (in sRGB-decoded space for colour images).
	OutMips.Add(Pixels);
	int32 W = Width, H = Height;
	while (W > 1 || H > 1)
	{
		const TArray<FColor>& Level = OutMips.Last();
		const int32 NW = FMath::Max(1, W / 2), NH = FMath::Max(1, H / 2);
		TArray<FColor> Next;
		Next.SetNumUninitialized(NW * NH);
		for (int32 y = 0; y < NH; ++y)
		{
			for (int32 x = 0; x < NW; ++x)
			{
				FLinearColor Sum(0, 0, 0, 0);
				for (int32 dy = 0; dy < 2; ++dy)
				{
					for (int32 dx = 0; dx < 2; ++dx)
					{
						const FColor& C = Level[FMath::Min(2 * y + dy, H - 1) * W + FMath::Min(2 * x + dx, W - 1)];
						Sum += bSRGB ? FLinearColor(C) : FLinearColor(C.R / 255.f, C.G / 255.f, C.B / 255.f, C.A / 255.f);
					}
				}
				Sum *= 0.25f;
				Next[y * NW + x] = bSRGB ? Sum.ToFColor(true) : FColor(FMath::RoundToInt(Sum.R * 255.f), FMath::RoundToInt(Sum.G * 255.f), FMath::RoundToInt(Sum.B * 255.f), FMath::RoundToInt(Sum.A * 255.f));
				if (bSRGB)
				{
					Next[y * NW + x].A = static_cast<uint8>(FMath::RoundToInt(Sum.A * 255.f));
				}
			}
		}
		OutMips.Add(MoveTemp(Next));
		W = NW;
		H = NH;
	}
}

UTexture2D* UOsdsWorldResources::CreateTextureFromMips(UObject* Outer, FName Name, TArray<TArray<FColor>>&& Mips, int32 Width, int32 Height, bool bSRGB, bool bWrap)
{
	if (Width <= 0 || Height <= 0 || Mips.IsEmpty())
	{
		return nullptr;
	}
	// A chain packed into BC1 blocks (OsdsGroundSkin::Pack) is known by its size.
	const bool bPacked = Width >= 8 && Height >= 8 && Mips[0].Num() == OsdsGroundSkin::PackedColours(Width, Height);
	if (!bPacked && Mips[0].Num() != Width * Height)
	{
		return nullptr;
	}
	UTexture2D* Texture = NewObject<UTexture2D>(Outer ? Outer : GetTransientPackage(), Name, RF_Transient);
	FTexturePlatformData* Data = new FTexturePlatformData();
	Data->SizeX = Width;
	Data->SizeY = Height;
	Data->SetNumSlices(1);
	Data->PixelFormat = bPacked ? PF_DXT1 : PF_B8G8R8A8;
	Texture->SetPlatformData(Data);
	Texture->bNotOfflineProcessed = true;
	int32 W = Width, H = Height;
	for (const TArray<FColor>& Level : Mips)
	{
		FTexture2DMipMap* Mip = new FTexture2DMipMap(W, H, 1);
		Data->Mips.Add(Mip);
		Mip->BulkData.Lock(LOCK_READ_WRITE);
		void* Dest = Mip->BulkData.Realloc(static_cast<int64>(Level.Num()) * 4);
		FMemory::Memcpy(Dest, Level.GetData(), static_cast<int64>(Level.Num()) * 4);
		Mip->BulkData.Unlock();
		W = FMath::Max(1, W / 2);
		H = FMath::Max(1, H / 2);
	}
	Texture->SRGB = bSRGB;
	Texture->AddressX = bWrap ? TA_Wrap : TA_Clamp;
	Texture->AddressY = bWrap ? TA_Wrap : TA_Clamp;
	Texture->LODGroup = TEXTUREGROUP_World;
	Texture->NeverStream = true;
	Texture->UpdateResource();
	return Texture;
}
