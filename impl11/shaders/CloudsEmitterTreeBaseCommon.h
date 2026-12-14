/*
 * The cloud emitters' hierarchy (CloudsEmitterTreeDefs.h), its base level: each thread sums the
 * emitter texels of its EMITTER_TREE_BLOCK x EMITTER_TREE_BLOCK pixels of the scene. The same test
 * and light as the tiles (CloudsEmittersCommon.h): the cockpit (closer than EMITTER_MIN_DIST) is
 * left out and the texels near the scene's edges fade out. VR: the left eye. Licensed under the
 * MIT license. See LICENSE.txt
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

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	const float2 sceneMin = vrMode > 0.5 ? float2(0.0, 0.0) : viewport.xy;
	const float2 sceneSize = vrMode > 0.5 ? fullSize : viewport.zw;
	const int2 p0 = int2(sceneMin) + int2(id.xy) * EMITTER_TREE_BLOCK;
	const int2 sceneEnd = int2(sceneMin + sceneSize);
	float3 light = 0.0;
	float w = 0.0;
	float3 wp = 0.0;
	float3 bmin = 1e30, bmax = -1e30;
	float wp2 = 0.0;
	if (all(p0 < sceneEnd))
	{
		// The pixels' solid angle, the same for the whole block
		const float2 c = p0 + 0.5 * EMITTER_TREE_BLOCK;
		const float3 r0 = ViewRay(c, 0), rx = ViewRay(c + float2(1.0, 0.0), 0), ry = ViewRay(c + float2(0.0, 1.0), 0);
		const float solidAngle = length(cross(rx - r0, ry - r0));
		[unroll]
		for (int j = 0; j < EMITTER_TREE_BLOCK; j++)
		{
			[unroll]
			for (int i = 0; i < EMITTER_TREE_BLOCK; i++)
			{
				const int2 px = p0 + int2(i, j);
				if (any(px >= sceneEnd))
					continue;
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
				// Its area: d^2 times the pixel's solid angle
				L *= d2 * solidAngle;
				const float l = dot(L, float3(0.2126, 0.7152, 0.0722));
				// The lights' coordinates: Z negated (see ComputeDynamicLights())
				const float3 P = float3(Pw.xy, -Pw.z);
				light += L;
				if (l > 0.0)
				{
					bmin = min(bmin, P);
					bmax = max(bmax, P);
				}
				w += l;
				wp += l * P;
				wp2 += l * dot(P, P);
			}
		}
	}
	tree0[id.xy] = float4(light, w);
	treeMin[id.xy] = float4(bmin, 0.0);
	treeMax[id.xy] = float4(bmax, 0.0);
	tree1[id.xy] = float4(wp, wp2);
}
