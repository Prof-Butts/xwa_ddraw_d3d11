/*
 * The soft-shadow filter of the RT shadow mask (raytracing_enable_soft_shadows), at the
 * mask's resolution (1 / RTShadowMaskSizeFactor), for the new PBR shading. Licensed under the
 * MIT license. See LICENSE.txt
 *
 * The mask (RTShadowMaskPSCommon.h) has the shadow in x and the depth of the pixel it was
 * traced from in y. This is the same filter the lighting pass used to run at every pixel
 * (until commit 4462c1a4), but dense: a Gaussian of the 7x7 texels around, where the taps on
 * another surface (a depth more than RTSoftShadowThresholdMult * z away) use the darkest
 * value of the 3x3 texels around on this texel's surface instead, so the shadows don't get a
 * lit halo at the edges of objects. The old filter had 5x5 taps 2 texels apart (9x9 texels
 * wide): it skipped every other row and column, so it turned a shadow one or two texels thick
 * into parallel copies of it, 2 texels apart (stripes). At every screen pixel it took about
 * 60 texture reads, and the screen pixels of one mask texel all ran it on almost the same
 * data; here it runs once per texel, and the lighting pass upsamples the result
 * (SoftShadowUpsample()).
 *
 * The pass is limited by the bytes the texture reads return. At 3200x1880 with
 * RTShadowMaskSizeFactor = 4: 0.18 ms with these 7x7 Loads, 0.25 ms with 9x9 Loads (the old
 * filter's width), 0.14 ms with the old 5x5 taps, and 0.31 ms with 9x9 Gathers (4 texels per
 * read, but the shadow and the depth need one Gather each, which returns more bytes than the
 * Loads). The 7x7 drops the 9x9's outer ring, whose weight is about 2% at
 * raytracing_soft_shadow_sharpness = 0.5 and almost none at 1; at 0 (a flat blur) the soft
 * edges are a bit narrower. For a 9x9 at about the 7x7's cost or less: a compute shader that
 * loads its tile of the mask (and a 4-texel border) to groupshared memory once.
 *
 * Output: x = the filtered shadow, y = the texel's depth (copied from the mask), for the
 * upsample's depth test.
 */
#include "RTCommon.h"

#ifdef INSTANCED_RENDERING
Texture2DArray rtShadowMask : register(t0);
#define MASK_LOAD(p) rtShadowMask.Load(int4(p, viewId, 0)).xy
#else
Texture2D rtShadowMask : register(t0);
#define MASK_LOAD(p) rtShadowMask.Load(int3(p, 0)).xy
#endif

struct PixelShaderInput
{
	float4 pos    : SV_POSITION;
	float2 uv     : TEXCOORD;
#ifdef INSTANCED_RENDERING
	uint   viewId : SV_RenderTargetArrayIndex;
#endif
};

float4 main(PixelShaderInput input) : SV_TARGET
{
	uint maskW, maskH;
#ifdef INSTANCED_RENDERING
	const uint viewId = input.viewId;
	uint maskElems;
	rtShadowMask.GetDimensions(maskW, maskH, maskElems);
#else
	rtShadowMask.GetDimensions(maskW, maskH);
#endif
	const int2 maxPx = int2(maskW, maskH) - 1;
	const int2 px = int2(input.pos.xy);
	const float2 center = MASK_LOAD(px);
	const float z = center.y;

	// Objects far away should have bigger thresholds too
	const float threshold = RTSoftShadowThresholdMult * z;
	// The darkest value around on this texel's surface, for the taps on other surfaces. The
	// darkest of all the texels around took the shadow of the surface behind (or in front of)
	// an edge, and the taps replaced by it spread that shadow over this side of the edge.
	float rtMin = center.x;
	[unroll]
	for (int dy = -1; dy <= 1; dy++)
	{
		[unroll]
		for (int dx = -1; dx <= 1; dx++)
		{
			const float2 tap = MASK_LOAD(clamp(px + int2(dx, dy), int2(0, 0), maxPx));
			if (abs(z - tap.y) < threshold)
				rtMin = min(rtMin, tap.x);
		}
	}

	// The Gaussian, the same as the old filter's exp(-RTGaussFactor * (i^2 + j^2)) with i and j
	// in its steps (2 texels): exp(-RTGaussFactor * (u^2 + v^2) / 4) with u and v in texels,
	// cut at 3 texels (the weights are normalized). It's separable: the product of the 1D
	// weights of u and v.
	float w[4];
	[unroll]
	for (int a = 0; a <= 3; a++)
		w[a] = exp(-RTGaussFactor * 0.25 * (float)(a * a));
	float rtVal = 0;
	float Gsum = 0;
	[unroll]
	for (int v = -3; v <= 3; v++)
	{
		[unroll]
		for (int u = -3; u <= 3; u++)
		{
			const float2 tap = MASK_LOAD(clamp(px + int2(u, v), int2(0, 0), maxPx));
			const float G = w[abs(u)] * w[abs(v)];
			rtVal += G * (abs(z - tap.y) < threshold ? tap.x : rtMin);
			Gsum += G;
		}
	}
	return float4(rtVal / Gsum, z, 0, 1);
}
