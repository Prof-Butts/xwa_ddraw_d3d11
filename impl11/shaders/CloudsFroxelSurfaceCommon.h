/*
 * The clouds' light volume (CloudsFroxelDefs.h): for each column of cells, the nearest and the
 * farthest surfaces in its patch of the screen (8 x 8 samples of the positions; the clouds' range
 * where the background shows). The light volume integrates each cell up to both, so the light of
 * a lamp on a hull doesn't reach the clouds in front of the hull through the cells' depth, and
 * the march picks the one that fits its pixel (CloudsFroxels.hlsl). Licensed under the MIT
 * license. See LICENSE.txt
 */
#include "CloudsCB.h" // b13 (the viewport, range) and texPos (t0), SurfaceDistance()
#include "CloudsFroxelDefs.h"

// x: the cell's column, y: its row + eye * FROXELS_Y
RWTexture2D<float2> froxelSurface : register(u0); // x: the nearest, y: the farthest

#define SURFACE_SAMPLES 8

// A thread group per cell column, a thread per sample (64 independent reads, so the GPU can hide
// their latency), combined in groupshared memory
groupshared float gsNearest[SURFACE_SAMPLES * SURFACE_SAMPLES];
groupshared float gsFarthest[SURFACE_SAMPLES * SURFACE_SAMPLES];

[numthreads(SURFACE_SAMPLES, SURFACE_SAMPLES, 1)]
void main(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID, uint gi : SV_GroupIndex)
{
	const uint viewId = gid.z;
	const float2 sceneMin = vrMode > 0.5 ? float2(0.0, 0.0) : viewport.xy;
	const float2 sceneSize = vrMode > 0.5 ? fullSize : viewport.zw;
	const float2 cells = float2(FROXELS_X, FROXELS_Y);
	const float2 c0 = sceneMin + sceneSize * gid.xy / cells;
	const float2 c1 = sceneMin + sceneSize * (gid.xy + 1) / cells;
	const float2 p = lerp(c0, c1, (tid.xy + 0.5) / SURFACE_SAMPLES);
	const float d = SurfaceDistance(int2(p), viewId);
	gsNearest[gi] = d;
	gsFarthest[gi] = d;
	GroupMemoryBarrierWithGroupSync();
	[unroll]
	for (uint s = SURFACE_SAMPLES * SURFACE_SAMPLES / 2; s > 0; s >>= 1)
	{
		if (gi < s)
		{
			gsNearest[gi] = min(gsNearest[gi], gsNearest[gi + s]);
			gsFarthest[gi] = max(gsFarthest[gi], gsFarthest[gi + s]);
		}
		GroupMemoryBarrierWithGroupSync();
	}
	if (gi == 0)
		froxelSurface[uint2(gid.x, gid.y + viewId * FROXELS_Y)] = float2(gsNearest[0], gsFarthest[0]);
}
