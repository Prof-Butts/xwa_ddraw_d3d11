/*
 * Volumetric clouds, the temporal filter: blends each frame's march (CloudsCommon.h) with the
 * accumulated history, at the march's resolution. Licensed under the MIT license. See LICENSE.txt
 *
 * The march's samples start at a per-pixel offset that moves every frame (frameJitter), so each
 * frame samples different points along the ray, and the history averages them: the grain of a
 * single frame fades out over about 1 / (1 - historyWeight) frames.
 *
 * Reprojection: the clouds are fixed in the world (plus the drift), so only the camera moves
 * them on the screen. The march writes the cloud's depth along each ray (where its light comes
 * from); that point, in the previous frame's camera (reprojView, which includes the camera's
 * motion and the drift), projected with the previous frame's projection, gives the texel to
 * read the history from.
 *
 * Ghosting: the reprojection only follows the camera, so where a ship moves over the clouds,
 * the history holds what the ship covered. Each texel also keeps where its march stopped (the
 * nearest surface, or the range), and a history texel only counts if that matches this
 * texel's (CloudsSameSurface()): where a ship was and isn't anymore, or the other way around,
 * the history is dropped. The history is also clipped to the colors around the texel in this
 * frame (the mean +- CLOUDS_CLIP_GAMMA standard deviations of its 3x3 neighbors on the same
 * surface), so when something else changes (a flash) the old value can't linger. And it's
 * dropped where the previous frame didn't see the point (off-screen, behind the camera).
 */

#include "CloudsCB.h"
#ifdef INSTANCED_RENDERING
Texture2DArray        texCur      : register(t1); // This frame's march: premultiplied color, alpha = coverage
Texture2DArray<float2> texCurDepth : register(t2); // m: the cloud's depth along the ray, where the march stopped
Texture2DArray        texHistory  : register(t3); // The previous frame's result
Texture2DArray<float2> texPrevDepth : register(t4); // The previous frame's texCurDepth
#define LOW_LOAD(tex, q) tex.Load(int4(q, viewId, 0))
#else
Texture2D             texCur      : register(t1);
Texture2D<float2>     texCurDepth : register(t2);
Texture2D             texHistory  : register(t3);
Texture2D<float2>     texPrevDepth : register(t4);
#define LOW_LOAD(tex, q) tex.Load(int3(q, 0))
#endif

#include "WorldRayCommon.h"

#define CLOUDS_CLIP_GAMMA 1.25

// True if two marches stopped at the same surface: within 10% + 2 m (a surface's distance
// changes a little from frame to frame as the camera or the ship moves)
bool CloudsSameSurface(float a, float b)
{
	return abs(a - b) <= 0.1 * min(a, b) + 2.0;
}

// The previous frame's screen position (pixels) of a point in the previous frame's camera axes
// (X right, Y up, Z forward). False if it was behind the camera.
bool ProjectPrevious(float3 pv, uint viewId, out float2 px)
{
	px = 0.0;
	if (vrMode > 0.5)
	{
		// The eye's projection works in eye space, Z- forward (see ViewRay())
		const float4 clip = mul(prevProjEye[viewId], float4(pv.xy, -pv.z, 1.0));
		if (clip.w <= 1e-4)
			return false;
		const float2 ndc = clip.xy / clip.w;
		px = float2((ndc.x + 1.0) * 0.5 * fullSize.x, (1.0 - ndc.y) * 0.5 * fullSize.y);
	}
	else
	{
		// ViewRay()'s flat mode, forward, with the previous frame's projection
		if (pv.z <= 1e-3)
			return false;
		const float2 s = float2(pv.x, -pv.y) / pv.z;
		const float2 xy = s * prevProj.x + prevProj.yz;
		const float2 ndc = (xy * prevVpScale.xy + float2(-1.0, 1.0)) * prevVpScale.z;
		px = prevViewport.xy + float2((ndc.x + 1.0) * 0.5 * prevViewport.z, (1.0 - ndc.y) * 0.5 * prevViewport.w);
		if (any(px < prevViewport.xy) || any(px >= prevViewport.xy + prevViewport.zw))
			return false;
	}
	return true;
}

float4 main(PixelShaderInput input) : SV_TARGET
{
#ifdef INSTANCED_RENDERING
	const uint viewId = input.viewId;
#else
	const uint viewId = 0;
#endif
	const int2 q = int2(input.pos.xy);
	const float4 cur = LOW_LOAD(texCur, q);
	const int2 px = MarchPixel(q);
	if (historyValid < 0.5 || historyWeight <= 0.0 || OutsideSceneViewport(px + 0.5))
		return cur;

	uint lowW, lowH, lowSlices;
#ifdef INSTANCED_RENDERING
	texCur.GetDimensions(lowW, lowH, lowSlices);
#else
	texCur.GetDimensions(lowW, lowH);
#endif
	const int2 lowMax = int2(lowW, lowH) - 1;

	// Where this texel's cloud was on the screen in the previous frame
	const float2 curDepth = LOW_LOAD(texCurDepth, q);
	const float3 p = ViewRay(px + 0.5, viewId) * curDepth.x;
	const float3 pv = float3(dot(reprojView[0], float4(p, 1.0)), dot(reprojView[1], float4(p, 1.0)),
		dot(reprojView[2], float4(p, 1.0)));
	float2 prevPx;
	if (!ProjectPrevious(pv, viewId, prevPx))
		return cur;
	// In texels (texel q stands for the pixel q * marchScale + marchOffset), then bilinear
	const float2 f = (prevPx - 0.5 - marchOffset) / marchScale;
	if (any(f < -0.5) || any(f > float2(lowMax) + 0.5))
		return cur;
	// Bilinear, with only the history texels whose march stopped at the same surface as this one
	const int2 q0 = int2(floor(f));
	const float2 b = f - q0;
	float4 hist = 0.0;
	float histW = 0.0;
	[unroll]
	for (int k = 0; k < 4; k++)
	{
		const int2 o = int2(k & 1, k >> 1);
		const int2 qh = clamp(q0 + o, 0, lowMax);
		if (CloudsSameSurface(LOW_LOAD(texPrevDepth, qh).y, curDepth.y))
		{
			const float w = (o.x ? b.x : 1.0 - b.x) * (o.y ? b.y : 1.0 - b.y);
			hist += w * LOW_LOAD(texHistory, qh);
			histW += w;
		}
	}
	// None of them (a ship was there, or wasn't): start over from this frame
	if (histW < 0.05)
		return cur;
	hist /= histW;

	// Clip the history to this frame's neighborhood on the same surface (variance clipping): a
	// ship's edge would make the range too wide to catch anything
	float4 m1 = 0.0, m2 = 0.0;
	float n = 0.0;
	[unroll]
	for (int dy = -1; dy <= 1; dy++)
	{
		[unroll]
		for (int dx = -1; dx <= 1; dx++)
		{
			const int2 qn = clamp(q + int2(dx, dy), 0, lowMax);
			if (CloudsSameSurface(LOW_LOAD(texCurDepth, qn).y, curDepth.y))
			{
				const float4 c = LOW_LOAD(texCur, qn);
				m1 += c;
				m2 += c * c;
				n += 1.0;
			}
		}
	}
	m1 /= n; // n >= 1: the texel itself
	m2 /= n;
	const float4 sigma = sqrt(max(m2 - m1 * m1, 0.0));
	hist = clamp(hist, m1 - CLOUDS_CLIP_GAMMA * sigma, m1 + CLOUDS_CLIP_GAMMA * sigma);

	return lerp(cur, hist, historyWeight);
}
