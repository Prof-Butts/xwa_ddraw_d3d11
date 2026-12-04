/*
 * TEMPORARY (fog, step 2): a world-anchored test grid. Licensed under the MIT license. See
 * LICENSE.txt
 *
 * Each pixel's view ray is rebuilt from the scene's own projection (the one the GI temporal
 * filter captures), turned into XWA's world axes with the speed effect's matrices, and
 * intersected with the planes x, y, z = k * gridSpacing around the camera. Each crossing picks
 * the plane's two nearest lines, and a line is drawn where the ray passes within lineWidth
 * radians of it (at the ray's closest approach), colored by its direction: X red, Y green,
 * Z blue. The lines fade out with the distance, and the surfaces in the G-buffer hide them.
 * In flat mode, only the scene's viewport is drawn.
 */

#ifdef INSTANCED_RENDERING
Texture2DArray texPos : register(t0); // The positions (metric camera space, Y+ up, Z+ forward)
#define POS_LOAD(p) texPos.Load(int4(p, viewId, 0))
#else
Texture2D texPos : register(t0);
#define POS_LOAD(p) texPos.Load(int3(p, 0))
#endif

// FogGridCBuffer in EffectsCommon.h. b13 is shared with GITemporalCBuffer: each pass binds its
// own buffer before drawing.
cbuffer ConstantBuffer : register(b13)
{
	// VR: inverse(projEyeMatrix[eye]), clip space -> eye space (Z- forward)
	matrix invProjEye[2];
	// 128 bytes
	// The camera's axes (X right, Y up, Z forward) -> XWA's world axes (Z up), as rows
	float4 viewToWorld[3];
	// 176 bytes
	// Flat mode: XWA's projection (TransformProjection() in XwaD3dCommon.hlsl) and the scene's
	// viewport, in pixels (TopLeftX, TopLeftY, Width, Height)
	float4 proj;              // projectionValue1, projectionDeltaX, projectionDeltaY, unused
	float4 vpScale;
	float4 viewport;
	// 224 bytes
	float3 camOfs;            // The camera's world position modulo gridSpacing (m, 0..gridSpacing)
	float  gridSpacing;       // m
	// 240 bytes
	float2 fullSize;          // The screen buffers' size, in pixels
	float  vrMode;            // 1: SteamVR; 0: flat
	float  lineWidth;         // The lines' angular width (radians)
	// 256 bytes
	float  maxDist;           // m: the lines fade out up to here
	float3 fogGridUnused;
	// 272 bytes
};

struct PixelShaderInput
{
	float4 pos    : SV_POSITION;
	float2 uv     : TEXCOORD;
#ifdef INSTANCED_RENDERING
	uint   viewId : SV_RenderTargetArrayIndex;
#endif
};

// The view ray through pixel px, in the camera's axes (X right, Y up, Z forward), normalized
float3 ViewRay(float2 px, uint viewId)
{
	float3 d;
	if (vrMode > 0.5)
	{
		// The eye's projection maps to the whole eye buffer (see SceneViewport() in GITemporalCommon.h).
		// Two points along the ray, so that an eye offset in the projection doesn't matter.
		const float2 ndc = float2(px.x / fullSize.x * 2.0 - 1.0, 1.0 - px.y / fullSize.y * 2.0);
		const float4 a = mul(invProjEye[viewId], float4(ndc, 0.25, 1.0));
		const float4 b = mul(invProjEye[viewId], float4(ndc, 0.75, 1.0));
		d = b.xyz / b.w - a.xyz / a.w;
		d.z = -d.z; // The vertex shaders flip Z before the eye's projection
	}
	else
	{
		// The inverse of ProjectFlat() in GITemporalCommon.h
		const float2 ndc = float2((px.x - viewport.x) / viewport.z * 2.0 - 1.0,
		                          1.0 - (px.y - viewport.y) / viewport.w * 2.0);
		const float2 xy = (ndc / vpScale.z - float2(-1.0, 1.0)) / vpScale.xy;
		const float2 s = (xy - proj.yz) / proj.x; // Popt.xy / Popt.z, OPT scale (Y down)
		d = float3(s.x, -s.y, 1.0);
	}
	return normalize(d);
}

#define FOG_GRID_MAX_PLANES 12

// A line's color by its direction (a unit axis): X red, Y green, Z blue
float3 LineColor(float3 ud)
{
	return ud.x * float3(1.0, 0.15, 0.15) + ud.y * float3(0.15, 1.0, 0.15) + ud.z * float3(0.25, 0.4, 1.0);
}

// Adds the grid line through L0 along the unit axis ud if the ray (from o along d, normalized)
// passes within lineWidth radians of it. The test uses the ray's closest approach to the line:
// where the ray crosses a plane can be much farther away, or the line can be behind the camera,
// when the ray runs nearly parallel to the line (that drew thick stray lines across the view).
void AddLine(float3 o, float3 d, float3 L0, float3 ud, float tMax, inout float3 color)
{
	const float3 n = cross(d, ud);
	const float nn = dot(n, n);
	if (nn < 1e-8) // Parallel to the ray
		return;
	const float3 w0 = L0 - o;
	const float tc = dot(cross(w0, ud), n) / nn; // Where along the ray it's closest to the line
	if (tc <= 0.0 || tc > tMax)                  // Behind the camera, or hidden by a surface
		return;
	const float ang = abs(dot(w0, n)) / sqrt(nn) / tc;
	if (ang >= lineWidth)
		return;
	const float fade = saturate(1.0 - tc / maxDist);
	color = max(color, LineColor(ud) * (1.0 - ang / lineWidth) * fade);
}

float4 main(PixelShaderInput input) : SV_TARGET
{
#ifdef INSTANCED_RENDERING
	const uint viewId = input.viewId;
#else
	const uint viewId = 0;
	// Flat mode: only inside the scene's viewport
	if (any(input.pos.xy < viewport.xy) || any(input.pos.xy >= viewport.xy + viewport.zw))
		return float4(0.0, 0.0, 0.0, 0.0);
#endif
	const float3 dv = ViewRay(input.pos.xy, viewId);
	const float3 d = float3(dot(viewToWorld[0].xyz, dv), dot(viewToWorld[1].xyz, dv), dot(viewToWorld[2].xyz, dv));

	// The nearest surface along this pixel hides the lines behind it. The background is cleared
	// to (0, 0, 32000, 0) (Direct3DDevice.cpp), and surfaces write their coverage in w.
	const float4 Pw = POS_LOAD(int2(input.pos.xy));
	float tMax = maxDist;
	if (Pw.w > 0.0 && Pw.z > 0.0 && Pw.z < 31999.0)
		tMax = min(tMax, length(Pw.xyz));

	float3 color = 0.0;
	[unroll]
	for (uint axis = 0; axis < 3; axis++)
	{
		// The planes' normal and the other two axes, as unit vectors (no indexed writes, so the
		// loop can be unrolled)
		const float3 eA  = float3(axis == 0, axis == 1, axis == 2);
		const float3 eA1 = eA.zxy; // The next axis
		const float3 eA2 = eA.yzx; // The one after
		const float da = dot(d, eA);
		if (abs(da) < 1e-5)
			continue;
		const float stepT = gridSpacing / abs(da);
		// camOfs is in [0, gridSpacing): the first plane ahead is at gridSpacing or at 0
		const float o = dot(camOfs, eA);
		float t = (da > 0.0 ? gridSpacing - o : o) / abs(da);
		[loop]
		for (int k = 0; k < FOG_GRID_MAX_PLANES; k++)
		{
			if (t > maxDist)
				break;
			// The plane's two nearest lines to where the ray crosses it: along eA2 at the nearest
			// multiple of eA1, and along eA1 at the nearest multiple of eA2. Each line lies on two
			// planes, so max() in AddLine() keeps it from being added twice.
			const float3 h = camOfs + t * d;
			const float3 snap = gridSpacing * round(h / gridSpacing) - h;
			AddLine(camOfs, d, h + snap * (eA + eA1), eA2, tMax, color);
			AddLine(camOfs, d, h + snap * (eA + eA2), eA1, tMax, color);
			t += stepT;
		}
	}
	return float4(color, 1.0);
}
