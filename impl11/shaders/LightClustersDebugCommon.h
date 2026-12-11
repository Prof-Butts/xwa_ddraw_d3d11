/*
 * TEMPORARY (Ctrl+Alt+C, developer mode): the dynamic lights' clusters as a heat map, over the
 * scene. Each pixel shows how many lights reach its cluster: the one at its surface's distance,
 * or for the background, the busiest one along its ray. Blue: 1, then green, yellow, red: 16 or
 * more; magenta: more than MAX_LIGHTS_PER_CLUSTER (the farthest ones are dropped). The tiles'
 * borders are drawn in gray. Licensed under the MIT license. See LICENSE.txt
 */
#include "LightClustersCB.h"
#ifdef INSTANCED_RENDERING
Texture2DArray texPos : register(t0);
#define POS_LOAD(p) texPos.Load(int4(p, viewId, 0))
#else
Texture2D texPos : register(t0);
#define POS_LOAD(p) texPos.Load(int3(p, 0))
#endif
#include "WorldRayCommon.h"
#include "LightClustersDefs.h"

StructuredBuffer<uint> clusters : register(t1);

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
#ifdef INSTANCED_RENDERING
	const uint viewId = input.viewId;
#else
	const uint viewId = 0;
#endif
	const float2 p = input.pos.xy;
	if (OutsideSceneViewport(p))
		return 0.0;
	const float2 sceneMin = vrMode > 0.5 ? float2(0.0, 0.0) : viewport.xy;
	const float2 sceneSize = vrMode > 0.5 ? fullSize : viewport.zw;
	const float2 tiles = float2(CLUSTERS_X, CLUSTERS_Y);
	const float2 tf = (p - sceneMin) / sceneSize * tiles;
	const int2 tile = clamp(int2(floor(tf)), 0, int2(tiles) - 1);

	uint count = 0;
	const float4 Pw = POS_LOAD(int2(p));
	if (Pw.w > 0.0 && Pw.z > 0.0 && Pw.z < 31999.0)
		count = clusters[ClusterOffset(tile.x, tile.y, ClusterSlice(length(Pw.xyz)), viewId)];
	else
	{
		[loop]
		for (int z = 0; z < CLUSTERS_Z; z++)
			count = max(count, clusters[ClusterOffset(tile.x, tile.y, z, viewId)]);
	}

	float4 o = 0.0;
	if (count > MAX_LIGHTS_PER_CLUSTER)
		o = float4(1.0, 0.0, 1.0, 0.6);
	else if (count > 0)
	{
		// Blue (1) -> green -> yellow -> red (16 or more)
		const float h = saturate((count - 1.0) / 15.0);
		const float3 c = saturate(float3(2.0 * h - 0.5, 1.5 - abs(2.0 * h - 1.0) * 1.5, 1.0 - 2.0 * h));
		o = float4(c, 0.5);
	}
	// The tiles' borders
	const float2 fr = frac(tf) * sceneSize / tiles;
	if (min(fr.x, fr.y) < 1.0)
		o = lerp(o, float4(0.5, 0.5, 0.5, 1.0), 0.4);
	// Premultiplied alpha
	return float4(o.rgb * o.a, o.a);
}
