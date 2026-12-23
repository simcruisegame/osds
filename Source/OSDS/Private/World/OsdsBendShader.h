// Copyright OSDS contributors. All Rights Reserved.

#pragma once

/**
 * OsdsBeings::Bend (World/OsdsBeingBrain.h) for a material's vertex shader, line for line: legs that swing and a head that turns
 * on a model with one pose. In centimetres, in the model's own frame. The start of a Custom node's code; then
 *   Bd.At(p, float4(hip z, foot z, fore x, hind x), float4(leg reach x, swing in rad, lift, neck x), float2(neck z or 0, neck softness),
 *         phase in rad, stride 0-1, move yaw, head yaw)
 */
#define OSDS_BEND_HLSL \
	"struct FBend\n" \
	"{\n" \
	"	float E(float t) { t = saturate(t); return t * t * (3.0 - 2.0 * t); }\n" \
	"	float3 At(float3 p, float4 L, float4 M, float2 N, float ph, float stride, float mv, float hd)\n" \
	"	{\n" \
	"		bool four = abs(L.z - L.w) > 0.1;\n" \
	"		bool fore = !four || abs(p.x - L.z) < abs(p.x - L.w);\n" \
	"		float w = E((L.x - p.z) / max(L.x - L.y, 0.1)) * E((M.x - abs(p.x - (fore ? L.z : L.w))) / (0.35 * max(M.x, 0.1)));\n" \
	"		if (w > 0.0 && stride > 0.0)\n" \
	"		{\n" \
	"			float mine = ph + (p.y > 0.0 ? 3.14159265 : 0.0) + (four && fore ? 1.57079633 : 0.0);\n" \
	"			float a = M.y * stride * w * sin(mine);\n" \
	"			float down = L.x - p.z;\n" \
	"			p.x += sin(a) * down * cos(mv);\n" \
	"			p.y += (p.y > 0.0 ? 1.0 : -1.0) * sin(0.5 * M.y * stride * w * (0.5 - 0.5 * cos(ph))) * down * abs(sin(mv));\n" \
	"			p.z += down * (1.0 - cos(a)) + M.z * stride * w * max(0.0, cos(mine));\n" \
	"		}\n" \
	"		float n = N.x > 0.0 ? E((p.z - N.x) / max(N.y, 0.1)) : E((p.x - M.w) / max(N.y, 0.1));\n" \
	"		float t = hd * n, c = cos(t), s = sin(t), x = p.x - M.w;\n" \
	"		return float3(M.w + x * c - p.y * s, x * s + p.y * c, p.z);\n" \
	"	}\n" \
	"};\n" \
	"FBend Bd;\n"
