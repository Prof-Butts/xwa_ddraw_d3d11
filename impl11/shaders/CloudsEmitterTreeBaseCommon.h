/*
 * The cloud emitters' hierarchy (CloudsEmitterTreeDefs.h), its base level: the sums over the
 * emitter texels of each EMITTER_TREE_BLOCK x EMITTER_TREE_BLOCK block of the scene's pixels. The
 * same test and light as the GI emitters (EmitterTexelLight()): the cockpit (closer than
 * EMITTER_MIN_DIST) is left out and the texels near the scene's edges fade out. VR: the left eye.
 * Licensed under the MIT license. See LICENSE.txt
 *
 * Each thread adds up a SUB_BLOCK x SUB_BLOCK block of pixels in a loop (the texture cache keeps
 * nearby pixels together, so it reads well), and the 2 x 2 threads of each base texel are added
 * up in groupshared memory (one barrier). A thread group is BASE_GROUP_TEXELS x BASE_GROUP_TEXELS
 * base texels. The pixels' solid angle is the same over a block: it's applied once, to the sums.
 */
#include "CloudsCB.h"       // b13 (the view ray's fields) and texPos (t0)
#include "WorldRayCommon.h"
#include "PBRShadingV2.h"   // SRGBToLinear()
#include "shading_system.h" // b4: gi_lava_intensity
#include "CloudsEmitterDefs.h"
#include "CloudsEmitterTreeDefs.h"

#ifdef INSTANCED_RENDERING
Texture2DArray texColor    : register(t1);
Texture2DArray texSSMask   : register(t2);
Texture2DArray texSSAOMask : register(t3);
#define EMITTER_LOAD(tex, p) tex.Load(int4(p, 0, 0)) // The left eye
#else
Texture2D texColor    : register(t1);
Texture2D texSSMask   : register(t2);
Texture2D texSSAOMask : register(t3);
#define EMITTER_LOAD(tex, p) tex.Load(int3(p, 0))
#endif

RWTexture2D<float4> tree0 : register(u0);
RWTexture2D<float4> tree1 : register(u1);
RWTexture2D<float4> treeMin : register(u2); // xyz: the emitters' bounding box
RWTexture2D<float4> treeMax : register(u3);

#define SUB_BLOCK (EMITTER_TREE_BLOCK / 2)   // Pixels per thread, along each axis
#define BASE_GROUP_TEXELS 4                  // Base texels per thread group, along each axis
#define BASE_GROUP_THREADS (2 * BASE_GROUP_TEXELS)

// Per thread, then each texel's sums (in its top-left thread's slot)
groupshared float4 gsLight[BASE_GROUP_THREADS * BASE_GROUP_THREADS]; // rgb: the light, a: w (before the solid angle)
groupshared float4 gsPos[BASE_GROUP_THREADS * BASE_GROUP_THREADS];   // xyz: w * position, w: w * |position|^2
groupshared float3 gsMin[BASE_GROUP_THREADS * BASE_GROUP_THREADS];
groupshared float3 gsMax[BASE_GROUP_THREADS * BASE_GROUP_THREADS];

[numthreads(BASE_GROUP_THREADS, BASE_GROUP_THREADS, 1)]
void main(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID, uint gi : SV_GroupIndex)
{
	const float2 sceneMin = vrMode > 0.5 ? float2(0.0, 0.0) : viewport.xy;
	const float2 sceneSize = vrMode > 0.5 ? fullSize : viewport.zw;
	const int2 sceneEnd = int2(sceneMin + sceneSize);
	// This thread's block of pixels
	const int2 p0 = int2(sceneMin) + (int2(group.xy) * BASE_GROUP_THREADS + int2(thread.xy)) * SUB_BLOCK;

	float4 light = 0.0; // rgb: the light, a: w
	float4 wp = 0.0;    // xyz: w * position, w: w * |position|^2
	float3 bmin = 1e30, bmax = -1e30;
	[unroll]
	for (int j = 0; j < SUB_BLOCK; j++)
	{
		[unroll]
		for (int i = 0; i < SUB_BLOCK; i++)
		{
			const int2 px = p0 + int2(i, j);
			if (any(px >= sceneEnd))
				continue;
			// Most texels aren't emitters: the mask first
			const float4 ssMask = EMITTER_LOAD(texSSMask, px);
			if (ssMask.z < 0.9 || ssMask.a <= 0.0)
				continue;
			const float4 Pw = EMITTER_LOAD(texPos, px);
			const float d2 = dot(Pw.xyz, Pw.xyz);
			// Not the background, nor the cockpit
			if (Pw.w <= 0.0 || Pw.z <= 0.0 || Pw.z >= 31999.0 || d2 < EMITTER_MIN_DIST * EMITTER_MIN_DIST)
				continue;
			// The same light as the GI emitters' (EmitterTexelLight() in PBRAddV2Common.h)
			const float material = EMITTER_LOAD(texSSAOMask, px).x;
			const float intensity = material >= LAVA_EMITTER_MASK_MIN ? gi_lava_intensity : 1.0;
			float3 L = intensity * smoothstep(0.9, 1.0, ssMask.z) * saturate(ssMask.a) *
				SRGBToLinear(EMITTER_LOAD(texColor, px).rgb);
			// Fading out near the scene's edges
			const float2 e = min(px + 0.5 - sceneMin, sceneMin + sceneSize - (px + 0.5)) / sceneSize;
			L *= smoothstep(0.0, EMITTER_EDGE_FADE, min(e.x, e.y));
			// Its area: d^2 times the pixel's solid angle (applied to the sums below)
			L *= d2;
			const float l = dot(L, float3(0.2126, 0.7152, 0.0722));
			// The lights' coordinates: Z negated (see ComputeDynamicLights())
			const float3 P = float3(Pw.xy, -Pw.z);
			light += float4(L, l);
			wp += float4(l * P, l * dot(P, P));
			if (l > 0.0)
			{
				bmin = min(bmin, P);
				bmax = max(bmax, P);
			}
		}
	}
	gsLight[gi] = light;
	gsPos[gi] = wp;
	gsMin[gi] = bmin;
	gsMax[gi] = bmax;
	GroupMemoryBarrierWithGroupSync();
	// The top-left thread of each 2 x 2 adds up its texel and writes it
	if ((thread.x & 1) == 0 && (thread.y & 1) == 0)
	{
		const uint r = gi + 1, d = gi + BASE_GROUP_THREADS, dr = d + 1;
		const int2 t = int2(group.xy * BASE_GROUP_TEXELS + (thread.xy >> 1));
		// The pixels' solid angle, at the block's center (the same for the whole block)
		const float2 c = int2(sceneMin) + t * EMITTER_TREE_BLOCK + 0.5 * EMITTER_TREE_BLOCK;
		const float3 r0 = ViewRay(c, 0), rx = ViewRay(c + float2(1.0, 0.0), 0), ry = ViewRay(c + float2(0.0, 1.0), 0);
		const float solidAngle = length(cross(rx - r0, ry - r0));
		tree0[t] = (gsLight[gi] + gsLight[r] + gsLight[d] + gsLight[dr]) * solidAngle;
		tree1[t] = (gsPos[gi] + gsPos[r] + gsPos[d] + gsPos[dr]) * solidAngle;
		treeMin[t] = float4(min(min(gsMin[gi], gsMin[r]), min(gsMin[d], gsMin[dr])), 0.0);
		treeMax[t] = float4(max(max(gsMax[gi], gsMax[r]), max(gsMax[d], gsMax[dr])), 0.0);
	}
}
