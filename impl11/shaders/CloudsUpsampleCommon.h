/*
 * Volumetric clouds, the upscale: the march (CloudsCommon.h) runs at 1 / marchScale of the
 * resolution, and this pass blends its result into the scene at full resolution. Licensed under
 * the MIT license. See LICENSE.txt
 *
 * Each screen pixel mixes the four nearest low-resolution texels (bilinear), each weighted by how
 * close the depth it was marched to is to this pixel's own: the clouds in front of a ship don't
 * bleed onto the space next to it, and the other way around. When none of the four is close (a
 * thin part of a ship that the march missed), the closest one is used.
 */

#include "CloudsCB.h"
#ifdef INSTANCED_RENDERING
Texture2DArray texClouds : register(t1); // The march's result: premultiplied color, alpha = coverage
#define CLOUDS_LOAD(q) texClouds.Load(int4(q, viewId, 0))
#else
Texture2D texClouds : register(t1);
#define CLOUDS_LOAD(q) texClouds.Load(int3(q, 0))
// Flat mode: the reticle, which the lighting pass already blended into the scene (premultiplied
// alpha) when reticleInScene is set. VR draws the reticle after the clouds (RenderExternalHUD()).
Texture2D texReticle : register(t3);
#endif
SamplerState samWrap : register(s0);

#include "WorldRayCommon.h"

// How quickly a texel's weight drops with the relative difference between its depth and the
// pixel's: 10% apart -> e^-2
#define CLOUDS_UPSAMPLE_DEPTH_SHARPNESS 20.0

float4 main(PixelShaderInput input) : SV_TARGET
{
#ifdef INSTANCED_RENDERING
	const uint viewId = input.viewId;
#else
	const uint viewId = 0;
#endif
	const int2 px = int2(input.pos.xy);
	if (OutsideSceneViewport(input.pos.xy))
		return float4(0.0, 0.0, 0.0, 0.0);

	float4 result;
	if (marchScale < 1.5)
		result = CLOUDS_LOAD(px);
	else
	{
		uint lowW, lowH, lowSlices;
#ifdef INSTANCED_RENDERING
		texClouds.GetDimensions(lowW, lowH, lowSlices);
#else
		texClouds.GetDimensions(lowW, lowH);
#endif
		const int2 lowMax = int2(lowW, lowH) - 1;
		const float depth = SurfaceDistance(px, viewId);
		// Texel q stands for the pixel q * marchScale + marchOffset: this pixel's position in texels
		const float2 f = (input.pos.xy - 0.5 - marchOffset) / marchScale;
		const int2 q0 = int2(floor(f));
		const float2 b = f - q0;
		float4 sum = 0.0;
		float sumW = 0.0;
		float4 closest = 0.0;
		float closestDiff = 1e30;
		[unroll]
		for (int k = 0; k < 4; k++)
		{
			const int2 o = int2(k & 1, k >> 1);
			const int2 q = clamp(q0 + o, 0, lowMax);
			const float4 c = CLOUDS_LOAD(q);
			const float diff = abs(SurfaceDistance(MarchPixel(q), viewId) - depth) / max(depth, 1.0);
			const float bw = (o.x ? b.x : 1.0 - b.x) * (o.y ? b.y : 1.0 - b.y);
			const float w = bw * exp(-CLOUDS_UPSAMPLE_DEPTH_SHARPNESS * diff);
			sum += w * c;
			sumW += w;
			if (diff < closestDiff)
			{
				closestDiff = diff;
				closest = c;
			}
		}
		result = sumW > 1e-3 ? sum / sumW : closest;
	}
#ifndef INSTANCED_RENDERING
	// The reticle is already in the scene: thin the clouds where it's opaque, so it stays on top.
	// Exact where the reticle is fully opaque or absent; close enough on its antialiased edges.
	if (reticleInScene > 0.5)
		result *= 1.0 - texReticle.SampleLevel(samWrap, input.uv, 0).a;
#endif
	return result;
}
