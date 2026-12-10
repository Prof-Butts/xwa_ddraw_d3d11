/*
 * The cloud emitters (Emitters in the mission's [Clouds]): the illuminated texels on the screen
 * (engine glows, windows, lights, displays, lava) light the clouds. Licensed under the MIT
 * license. See LICENSE.txt
 *
 * Two compute passes, before the march (PrimarySurface::RenderClouds()):
 * 1. The tiles (CloudsEmitterTiles.hlsl, CloudsEmitterTilesVR.hlsl): the scene is split into
 *    EMITTER_TILES_X x EMITTER_TILES_Y tiles, one thread group each. A tile adds up the light of
 *    its emitter texels (the same test as the GI emitters, EmitterTexelLight()), each one times
 *    its area in m^2 (its distance^2 times the pixel's solid angle), and their light-weighted
 *    average position. VR uses the left eye's image for both eyes.
 * 2. The selection (CloudsEmitterSelect.hlsl): the CLOUD_EMITTER_LIGHTS brightest tiles become
 *    point lights for the march (CloudsCommon.h), which integrates them along each step like the
 *    explosions. The cut is soft: every light loses the brightness of the first tile left out,
 *    so a light near the cut fades out before another one replaces it, instead of popping.
 * Texels closer than EMITTER_MIN_DIST are left out: they're the cockpit's, whose light the hull
 * keeps inside. The texels near the scene's edges fade out (EMITTER_EDGE_FADE), so an emitter's
 * light doesn't pop when it leaves the screen.
 */

#include "CloudsEmitterDefs.h"

#ifdef CLOUD_EMITTER_TILES

#include "CloudsCB.h"       // b13 (the view ray's fields) and texPos (t0)
#include "WorldRayCommon.h"
#include "PBRShadingV2.h"   // SRGBToLinear()
#include "shading_system.h" // b4: gi_lava_intensity

#ifdef INSTANCED_RENDERING
Texture2DArray texColor    : register(t1); // The color buffer (the scene's colors before the lighting)
Texture2DArray texSSMask   : register(t2); // The shading system's mask (z: shadeless, a: coverage)
Texture2DArray texSSAOMask : register(t3); // The material mask (x: the lava flag)
#define EMITTER_LOAD(tex, p) tex.Load(int4(p, 0, 0)) // The left eye
#else
Texture2D texColor    : register(t1);
Texture2D texSSMask   : register(t2);
Texture2D texSSAOMask : register(t3);
#define EMITTER_LOAD(tex, p) tex.Load(int3(p, 0))
#endif

RWStructuredBuffer<CloudEmitterTile> tiles : register(u0);

#define TILE_THREADS_X 16
#define TILE_THREADS_Y 16
#define TILE_THREADS (TILE_THREADS_X * TILE_THREADS_Y)

groupshared float4 gsLight[TILE_THREADS]; // rgb: the light (* m^2 / the solid angle), a: its luminance
groupshared float3 gsPos[TILE_THREADS];   // The positions times the luminance

[numthreads(TILE_THREADS_X, TILE_THREADS_Y, 1)]
void main(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID, uint index : SV_GroupIndex)
{
	// The scene: the viewport in flat mode, the whole eye buffer in VR
	const float2 sceneMin = vrMode > 0.5 ? float2(0.0, 0.0) : viewport.xy;
	const float2 sceneSize = vrMode > 0.5 ? fullSize : viewport.zw;
	const int2 tileMin = int2(sceneMin + sceneSize * group.xy / float2(EMITTER_TILES_X, EMITTER_TILES_Y));
	const int2 tileMax = min(int2(sceneMin + sceneSize * (group.xy + 1) / float2(EMITTER_TILES_X, EMITTER_TILES_Y)),
		int2(fullSize));

	float3 light = 0.0;
	float lum = 0.0;
	float3 pos = 0.0;
	[loop]
	for (int y = tileMin.y + (int)thread.y; y < tileMax.y; y += TILE_THREADS_Y)
	{
		[loop]
		for (int x = tileMin.x + (int)thread.x; x < tileMax.x; x += TILE_THREADS_X)
		{
			const int2 px = int2(x, y);
			// Most texels aren't emitters: the mask first
			const float4 ssMask = EMITTER_LOAD(texSSMask, px);
			if (ssMask.z < 0.9 || ssMask.a <= 0.0)
				continue;
			const float4 Pw = EMITTER_LOAD(texPos, px);
			if (Pw.w <= 0.0 || Pw.z <= 0.0 || Pw.z >= 31999.0)
				continue; // The background
			const float d2 = dot(Pw.xyz, Pw.xyz);
			if (d2 < EMITTER_MIN_DIST * EMITTER_MIN_DIST)
				continue; // The cockpit
			// The same light as the GI emitters' (EmitterTexelLight() in PBRAddV2Common.h)
			const float material = EMITTER_LOAD(texSSAOMask, px).x;
			const float intensity = material >= LAVA_EMITTER_MASK_MIN ? gi_lava_intensity : 1.0;
			float3 L = intensity * smoothstep(0.9, 1.0, ssMask.z) * saturate(ssMask.a) *
				SRGBToLinear(EMITTER_LOAD(texColor, px).rgb);
			// Fading out near the scene's edges
			const float2 e = min(px + 0.5 - sceneMin, sceneMin + sceneSize - (px + 0.5)) / sceneSize;
			L *= smoothstep(0.0, EMITTER_EDGE_FADE, min(e.x, e.y));
			// The texel's area is d^2 times the pixel's solid angle (the same for the whole tile)
			L *= d2;
			const float l = dot(L, float3(0.2126, 0.7152, 0.0722));
			light += L;
			lum += l;
			// The dynamic lights' coordinates: Z negated (see ComputeDynamicLights())
			pos += l * float3(Pw.xy, -Pw.z);
		}
	}
	gsLight[index] = float4(light, lum);
	gsPos[index] = pos;
	GroupMemoryBarrierWithGroupSync();
	[unroll]
	for (uint s = TILE_THREADS / 2; s > 0; s >>= 1)
	{
		if (index < s)
		{
			gsLight[index] += gsLight[index + s];
			gsPos[index] += gsPos[index + s];
		}
		GroupMemoryBarrierWithGroupSync();
	}
	if (index == 0)
	{
		// The pixel's solid angle at the tile's center
		const float2 c = 0.5 * (tileMin + tileMax);
		const float3 r0 = ViewRay(c, 0), rx = ViewRay(c + float2(1.0, 0.0), 0), ry = ViewRay(c + float2(0.0, 1.0), 0);
		const float solidAngle = length(cross(rx - r0, ry - r0));
		CloudEmitterTile t;
		const float4 sum = gsLight[0];
		t.light = float4(sum.rgb * solidAngle, sum.a * solidAngle);
		t.pos = float4(sum.a > 0.0 ? gsPos[0] / sum.a : 0.0, 0.0);
		tiles[group.y * EMITTER_TILES_X + group.x] = t;
	}
}

#endif // CLOUD_EMITTER_TILES

#ifdef CLOUD_EMITTER_SELECT

#include "CloudsCB.h" // b13: range, emitterStrength

StructuredBuffer<CloudEmitterTile> tilesIn : register(t0);
RWStructuredBuffer<CloudEmitterLight> lights : register(u0);

// One thread: there are only EMITTER_TILES tiles, and it keeps the brightest ones by insertion
[numthreads(1, 1, 1)]
void main()
{
	// The brightest CLOUD_EMITTER_LIGHTS + 1 tiles: the last one sets the soft cut
	uint best[CLOUD_EMITTER_LIGHTS + 1];
	float bestLum[CLOUD_EMITTER_LIGHTS + 1];
	[unroll]
	for (int k = 0; k <= CLOUD_EMITTER_LIGHTS; k++)
	{
		best[k] = 0;
		bestLum[k] = 0.0;
	}
	[loop]
	for (uint i = 0; i < EMITTER_TILES; i++)
	{
		const float l = tilesIn[i].light.a;
		if (l <= bestLum[CLOUD_EMITTER_LIGHTS])
			continue;
		// Insert it, keeping the list sorted (brightest first)
		uint cur = i;
		float curLum = l;
		[unroll]
		for (int k = 0; k <= CLOUD_EMITTER_LIGHTS; k++)
		{
			if (curLum > bestLum[k])
			{
				const uint tb = best[k];
				const float tl = bestLum[k];
				best[k] = cur;
				bestLum[k] = curLum;
				cur = tb;
				curLum = tl;
			}
		}
	}
	const float cut = bestLum[CLOUD_EMITTER_LIGHTS];
	[unroll]
	for (int j = 0; j < CLOUD_EMITTER_LIGHTS; j++)
	{
		CloudEmitterLight o;
		o.posRangeSqr = 0.0;
		o.color = 0.0;
		const float l = bestLum[j];
		if (l > cut)
		{
			const CloudEmitterTile t = tilesIn[best[j]];
			// The soft cut, and EmitterStrength
			const float scale = (l - cut) / l * emitterStrength;
			o.color = float4(t.light.rgb * scale, 0.0);
			// Its range: where its light falls below EMITTER_CUTOFF (at most the clouds' range)
			const float r2 = min((l - cut) * emitterStrength / EMITTER_CUTOFF, range * range);
			o.posRangeSqr = float4(t.pos.xyz, r2);
		}
		lights[j] = o;
	}
}

#endif // CLOUD_EMITTER_SELECT
