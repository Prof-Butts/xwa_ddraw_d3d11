/*
 * Volumetric clouds (step 1: shapes, flat ambient light). Licensed under the MIT license. See
 * LICENSE.txt
 *
 * Each pixel's ray (WorldRayCommon.h) starts at the camera and marches through a world-anchored
 * density field up to the cloud range or the nearest surface in the G-buffer, whichever is
 * closer. The density comes from two tileable 3D noise textures (Clouds.cpp): a large base shape
 * (equalized, so Coverage is the fraction of space filled) and small detail that erodes the
 * edges. The color and opacity are accumulated front to back, and the result is blended over the
 * scene as premultiplied alpha.
 *
 * The camera's position reaches the shader already wrapped into each texture's tile (baseOrigin,
 * detailOrigin, computed in double precision on the CPU), so the shader only adds small offsets.
 */

#ifdef INSTANCED_RENDERING
Texture2DArray texPos : register(t0); // The positions (metric camera space, Y+ up, Z+ forward)
#define POS_LOAD(p) texPos.Load(int4(p, viewId, 0))
#else
Texture2D texPos : register(t0);
#define POS_LOAD(p) texPos.Load(int3(p, 0))
#endif
Texture3D texBase   : register(t1); // The base shape, equalized to 0..1
Texture3D texDetail : register(t2); // The detail (Worley), 0..1
#ifndef INSTANCED_RENDERING
// Flat mode: the reticle, which the lighting pass already blended into the scene (premultiplied
// alpha) when reticleInScene is set. VR draws the reticle after the clouds (RenderExternalHUD()).
Texture2D texReticle : register(t3);
#endif
SamplerState samWrap : register(s0); // Trilinear, wrap

// CloudsCBuffer in EffectsCommon.h. b13 is shared with the other full-screen passes that use it
// (GITemporalCBuffer, FogGridCBuffer): each pass binds its own buffer before drawing.
cbuffer ConstantBuffer : register(b13)
{
	// The view ray (WorldRayCommon.h)
	matrix invProjEye[2];
	// 128 bytes
	float4 viewToWorld[3];
	// 176 bytes
	float4 proj;
	float4 vpScale;
	float4 viewport;
	// 224 bytes
	float2 fullSize;
	float  vrMode;
	float  cloudSteps;     // The number of samples along the ray
	// 240 bytes
	float3 baseOrigin;     // The camera's position in the base texture's tile (0..1)
	float  baseInvTile;    // 1 / the base texture's tile size (1/m)
	// 256 bytes
	float3 detailOrigin;   // The same for the detail texture
	float  detailInvTile;
	// 272 bytes
	float3 cloudColor;     // Color * Brightness
	float  coverage;       // 0..1: the fraction of space that is cloud
	// 288 bytes
	float  softness;       // The width of the edges, in base-noise units
	float  detail;         // 0..1: how much the detail erodes the edges
	float  extinction;     // 1/m at full density
	float  range;          // m: how far the clouds are drawn
	// 304 bytes
	float  rangeFadeStart; // m: the clouds fade out from here to the range
	float  reticleInScene; // Flat mode: 1 if the lighting pass blended the reticle into the scene (texReticle)
	float2 cloudsUnused;
	// 320 bytes
};

#include "WorldRayCommon.h"

struct PixelShaderInput
{
	float4 pos    : SV_POSITION;
	float2 uv     : TEXCOORD;
#ifdef INSTANCED_RENDERING
	uint   viewId : SV_RenderTargetArrayIndex;
#endif
};

// A per-pixel offset (0..1) for the first sample, so the steps don't show as bands
float InterleavedGradientNoise(float2 px)
{
	return frac(52.9829189 * frac(dot(px, float2(0.06711056, 0.00583715))));
}

// The cloud density (0..1) at a point, given as an offset from the camera (m)
float Density(float3 ofs)
{
	const float b = texBase.SampleLevel(samWrap, baseOrigin + ofs * baseInvTile, 0).r;
	// The base noise is equalized: b > 1 - coverage over exactly that fraction of space
	const float lo = 1.0 - coverage;
	float d = saturate((b - lo) / max(min(softness, coverage), 0.01));
	if (d > 0.0 && detail > 0.0)
	{
		// The detail eats away the thin parts (the edges) and leaves the cores mostly alone
		const float erode = detail * (1.0 - texDetail.SampleLevel(samWrap, detailOrigin + ofs * detailInvTile, 0).r);
		d = saturate((d - erode) / max(1.0 - erode, 1e-3));
	}
	return d;
}

#define CLOUDS_MAX_STEPS 128

float4 main(PixelShaderInput input) : SV_TARGET
{
#ifdef INSTANCED_RENDERING
	const uint viewId = input.viewId;
#else
	const uint viewId = 0;
#endif
	if (OutsideSceneViewport(input.pos.xy))
		return float4(0.0, 0.0, 0.0, 0.0);
	const float3 d = WorldRay(input.pos.xy, viewId);

	// The nearest surface along this pixel ends the march. The background is cleared to
	// (0, 0, 32000, 0) (Direct3DDevice.cpp), and surfaces write their coverage in w.
	const float4 Pw = POS_LOAD(int2(input.pos.xy));
	float tEnd = range;
	if (Pw.w > 0.0 && Pw.z > 0.0 && Pw.z < 31999.0)
		tEnd = min(tEnd, length(Pw.xyz));

	// The samples are spread quadratically, t = range * u^2: dense near the camera, where the
	// clouds cover the most pixels, and sparse far away
	const float jitter = InterleavedGradientNoise(input.pos.xy);
	const float fadeLen = max(range - rangeFadeStart, 1.0);
	float T = 1.0;        // The transmittance so far
	float3 L = 0.0;       // The light scattered toward the camera so far
	float tPrev = 0.0;
	[loop]
	for (int i = 0; i < CLOUDS_MAX_STEPS; i++)
	{
		if (i >= (int)cloudSteps)
			break;
		const float u = (i + jitter) / cloudSteps;
		const float t = min(range * u * u, tEnd);
		const float dt = t - tPrev;
		tPrev = t;
		if (dt > 0.0)
		{
			const float dens = Density(t * d) * saturate((range - t) / fadeLen);
			if (dens > 0.0)
			{
				const float a = 1.0 - exp(-extinction * dens * dt);
				// Step 1: a flat, ambient light
				L += T * a * cloudColor;
				T *= 1.0 - a;
				if (T < 0.01)
					break;
			}
		}
		if (t >= tEnd)
			break;
	}
	// Premultiplied alpha: the blend adds L and keeps T of the scene
	float4 result = float4(L, 1.0 - T);
#ifndef INSTANCED_RENDERING
	// The reticle is already in the scene: thin the clouds where it's opaque, so it stays on top.
	// Exact where the reticle is fully opaque or absent; close enough on its antialiased edges.
	if (reticleInScene > 0.5)
		result *= 1.0 - texReticle.SampleLevel(samWrap, input.uv, 0).a;
#endif
	return result;
}
