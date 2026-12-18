/*
 * The dynamic lights' clusters (LightClustersDefs.h): each thread finds the lights whose range
 * (a sphere) reaches its cluster's bounding box and, for a spotlight, whose cone reaches it. A thread group is a row of CLUSTERS_X clusters,
 * which load the lights into groupshared memory together. Flat mode and VR (one set of clusters
 * per eye: the dispatch's z is eye * CLUSTERS_Z + slice). Licensed under the MIT license.
 * See LICENSE.txt
 */
#include "LightClustersCB.h"
#include "WorldRayCommon.h"
#include "LightClustersDefs.h"

Buffer<float4> dynamicLights : register(t0); // DYNAMIC_LIGHT_FLOAT4S per light
RWBuffer<uint> clusters : register(u0);

groupshared float4 gsLights[CLUSTERS_X]; // xyz: the position, w: the range^2
groupshared float4 gsCones[CLUSTERS_X];  // xyz: the cone's axis (away from the light), w: its cosine (0: none)

// False if a spotlight's cone surely misses a sphere (center c, radius R): the light is at P,
// its cone opens along axis (unit length) with half angle acos(coneCos) < 90 degrees, and its
// light ends at range (0: no limit). The cone test is a conservative sphere-cone test (Wronski,
// "Cull that cone!").
bool ConeReachesSphere(float3 P, float3 axis, float coneCos, float range, float3 c, float R)
{
	const float3 V = c - P;
	const float vLenSq = dot(V, V);
	const float along = dot(V, axis);
	const float coneSin = sqrt(saturate(1.0 - coneCos * coneCos));
	const float closest = coneCos * sqrt(max(vLenSq - along * along, 0.0)) - along * coneSin;
	if (closest > R || along < -R)
		return false;
	return range <= 0.0 || along <= range + R;
}

[numthreads(CLUSTERS_X, 1, 1)]
void main(uint3 id : SV_DispatchThreadID, uint gi : SV_GroupIndex)
{
	const uint x = id.x, y = id.y;
	const uint eye = id.z / CLUSTERS_Z, z = id.z % CLUSTERS_Z;

	// The cluster's bounding box, in the lights' coordinates (Z negated): its four corner rays
	// at the slice's start and end, and its center ray at the end (the end is a spherical cap)
	const float2 sceneMin = vrMode > 0.5 ? float2(0.0, 0.0) : viewport.xy;
	const float2 sceneSize = vrMode > 0.5 ? fullSize : viewport.zw;
	const float2 tiles = float2(CLUSTERS_X, CLUSTERS_Y);
	const float2 p0 = sceneMin + sceneSize * float2(x, y) / tiles;
	const float2 p1 = sceneMin + sceneSize * float2(x + 1, y + 1) / tiles;
	const float t0 = ClusterSliceStart(z), t1 = ClusterSliceStart(z + 1);
	float3 bmin = 1e30, bmax = -1e30;
	[unroll]
	for (int c = 0; c < 5; c++)
	{
		const float2 p = c == 4 ? 0.5 * (p0 + p1) : float2((c & 1) ? p1.x : p0.x, (c & 2) ? p1.y : p0.y);
		float3 r = ViewRay(p, eye);
		r.z = -r.z;
		const float3 a = r * t1;
		bmin = min(bmin, a);
		bmax = max(bmax, a);
		if (c < 4)
		{
			const float3 b = r * t0;
			bmin = min(bmin, b);
			bmax = max(bmax, b);
		}
	}

	const uint numLights = min((uint)numDynamicLights, MAX_DYNAMIC_LIGHTS);
	const uint base = ClusterOffset(x, y, z, eye);
	uint count = 0;
	for (uint start = 0; start < numLights; start += CLUSTERS_X)
	{
		GroupMemoryBarrierWithGroupSync();
		if (start + gi < numLights)
		{
			const DynamicLight l = LoadDynamicLight(dynamicLights, start + gi);
			gsLights[gi] = float4(l.posFalloff.xyz, l.colorRangeSqr.w);
			// The lighting's cone: dot(normalize(P - X), dir) >= coneCos, so it opens along -dir.
			// Wider cones (coneCos <= 0) aren't tested.
			const float coneCos = l.dirConeCos.w;
			gsCones[gi] = coneCos > 0.0 ? float4(-normalize(l.dirConeCos.xyz), coneCos) : 0.0;
		}
		GroupMemoryBarrierWithGroupSync();
		const uint n = min((uint)CLUSTERS_X, numLights - start);
		for (uint k = 0; k < n; k++)
		{
			const float4 L = gsLights[k];
			bool hit = true;
			if (L.w > 0.0)
			{
				// The squared distance from the light to the box
				const float3 d = max(max(bmin - L.xyz, 0.0), L.xyz - bmax);
				hit = dot(d, d) <= L.w;
			}
			const float4 cone = gsCones[k];
			if (hit && cone.w > 0.0)
				hit = ConeReachesSphere(L.xyz, cone.xyz, cone.w, L.w > 0.0 ? sqrt(L.w) : 0.0,
					0.5 * (bmin + bmax), 0.5 * length(bmax - bmin));
			if (hit)
			{
				// The lights are sorted nearest first: past the limit, the farthest are dropped
				if (count < MAX_LIGHTS_PER_CLUSTER)
					clusters[base + 1 + count] = start + k;
				count++;
			}
		}
	}
	// The real count, even past the limit (the debug view shows it)
	clusters[base] = count;
}
