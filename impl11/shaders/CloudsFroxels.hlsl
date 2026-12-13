/*
 * The clouds' light volume (LightVolume = 1, CloudsFroxelDefs.h): each thread is one cell, and
 * adds up the light that the dynamic lights (lasers, explosions, light-emitting materials) and
 * the cloud emitters send toward the camera at its center, per unit of extinction and cloud
 * color: the march multiplies it by each step's opacity, as it does with the sun's light. Only
 * the lights listed in the cell's cluster (LightClustersBuild.hlsl) are evaluated, so the cost
 * per cell doesn't grow with the number of lights in the scene. Flat mode and VR (the dispatch's
 * z is eye * FROXELS_Z + slice). Licensed under the MIT license. See LICENSE.txt
 *
 * A cell stands for a volume, not a point, and the cells are much deeper than they're wide (the
 * slices are spaced logarithmically). So each light's falloff is integrated exactly along the
 * cell's center ray, over the slice's depth (clipped to the light's range), and the cell stores
 * the average: the light that the march adds up along a ray stays right, even next to a light,
 * instead of the cell's center value being spread over the whole slice. Across the ray, the
 * falloff is softened by about half the cell's width (h^2 + R^2), which keeps a light that's
 * smaller than a cell from flickering as it moves across the cell centers. The cone and the
 * phase are taken where the segment passes closest to the light, as in the march's per-step
 * lights (DynamicLightsOverStep() in CloudsCommon.h).
 *
 * Each cell is integrated only up to the farthest surface in its patch of the screen
 * (CloudsFroxelSurfaceCommon.h): the per-step lights stop at the surface too, and without this
 * the light of a lamp on a hull reached the clouds in front of the hull.
 * The cloud emitters aren't in the clusters: each 8 x 8 block of cells tests them against its
 * bounding box once, and its cells only evaluate the ones that reach it.
 */
#include "CloudsCB.h"       // b13: the view ray, range, phaseG, dynamicLightStrength, the emitters
#include "WorldRayCommon.h"
#include "shading_system.h" // b4: laser_light_intensity, sqr_attenuation
#include "LightClustersDefs.h"
#include "CloudsEmitterDefs.h"
#include "CloudsFroxelDefs.h"
#include "CloudsPhase.h"

Buffer<float4> dynamicLights : register(t1); // DYNAMIC_LIGHT_FLOAT4S per light
Buffer<uint> clusters : register(t2);
StructuredBuffer<CloudEmitterLight> cloudEmitters : register(t3);
Texture2D<float> froxelSurface : register(t4); // x: the cell's column, y: its row + eye * FROXELS_Y
RWTexture3D<float4> froxels : register(u0);

// The cloud emitters that reach this group's block of cells
groupshared uint gsNumEmitters;
groupshared uint gsEmitters[CLOUD_EMITTER_LIGHTS];
groupshared float3 gsBoxMin, gsBoxMax;

// The lasers' light fades with their distance to the camera, as in ComputeDynamicLights()
#ifndef L_FADEOUT_A_0
#define L_FADEOUT_A_0 30.0
#define L_FADEOUT_A_1 50.0
#define L_FADEOUT_B_0 50.0
#define L_FADEOUT_B_1 1000.0
#endif

// The part [a, b] of the segment [ta, tb] of the ray t * dirNeg inside a light's range (a sphere
// around P; rangeSqr 0: no limit). tc is where the ray passes closest to P, h2 how close (squared).
// False if the segment misses it.
bool SegmentInRange(float tc, float h2, float rangeSqr, float ta, float tb, out float a, out float b)
{
	a = ta;
	b = tb;
	if (rangeSqr > 0.0)
	{
		if (h2 >= rangeSqr)
			return false;
		const float halfChord = sqrt(rangeSqr - h2);
		a = max(a, tc - halfChord);
		b = min(b, tc + halfChord);
	}
	return b > a;
}

// The integral of 1 / (h^2 + (t - tc)^2) over [a, b]
float FalloffIntegral(float tc, float h, float a, float b)
{
	return (atan((b - tc) / h) - atan((a - tc) / h)) / h;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 gid : SV_GroupID, uint gi : SV_GroupIndex)
{
	// FROXELS_X and FROXELS_Y are multiples of 8: every thread is a cell
	const uint eye = id.z / FROXELS_Z, k = id.z % FROXELS_Z;

	// The cell's center: its view ray, and its distance along it
	const float2 sceneMin = vrMode > 0.5 ? float2(0.0, 0.0) : viewport.xy;
	const float2 sceneSize = vrMode > 0.5 ? fullSize : viewport.zw;
	const float2 cells = float2(FROXELS_X, FROXELS_Y);
	const float2 p = sceneMin + sceneSize * (id.xy + 0.5) / cells;
	const float3 r = ViewRay(p, eye);
	const float3 dirNeg = float3(r.xy, -r.z); // The lights' coordinates: Z negated
	// The slice along the ray: [ta, tb], and its center t
	const float ta = k == 0 ? 0.0 : FroxelSliceDistance(k, range);
	const float tbSlice = FroxelSliceDistance(k + 1, range);
	const float t = FroxelSliceDistance(k + 0.5, range);

	// The cloud emitters that reach this block of cells (its bounding box over the slice)
	if (gi == 0)
	{
		const float2 b0 = sceneMin + sceneSize * (gid.xy * 8) / cells;
		const float2 b1 = sceneMin + sceneSize * (gid.xy * 8 + 8) / cells;
		float3 bmin = 1e30, bmax = -1e30;
		[unroll]
		for (int c = 0; c < 5; c++)
		{
			const float2 q = c == 4 ? 0.5 * (b0 + b1) : float2((c & 1) ? b1.x : b0.x, (c & 2) ? b1.y : b0.y);
			float3 rq = ViewRay(q, eye);
			rq.z = -rq.z;
			bmin = min(bmin, rq * tbSlice);
			bmax = max(bmax, rq * tbSlice);
			if (c < 4)
			{
				bmin = min(bmin, rq * ta);
				bmax = max(bmax, rq * ta);
			}
		}
		gsBoxMin = bmin;
		gsBoxMax = bmax;
		gsNumEmitters = 0;
	}
	GroupMemoryBarrierWithGroupSync();
	if (emitterLights > 0.5 && gi < CLOUD_EMITTER_LIGHTS)
	{
		const float4 Pr = cloudEmitters[gi].posRangeSqr;
		const float3 d = max(max(gsBoxMin - Pr.xyz, 0.0), Pr.xyz - gsBoxMax);
		if (Pr.w > 0.0 && dot(d, d) < Pr.w)
		{
			uint slot;
			InterlockedAdd(gsNumEmitters, 1, slot);
			gsEmitters[slot] = gi;
		}
	}
	GroupMemoryBarrierWithGroupSync();

	// Only up to the farthest surface in this cell's patch of the screen
	const float tb = min(tbSlice, froxelSurface[uint2(id.x, id.y + eye * FROXELS_Y)]);
	if (tb <= ta)
	{
		froxels[id] = 0.0;
		return;
	}
	const float invDepth = 1.0 / (tb - ta);
	// About half the cell's width there
	const float3 rx = ViewRay(p + float2(sceneSize.x / FROXELS_X, 0.0), eye);
	const float halfWidth = 0.5 * t * length(rx - r);
	const float R2 = halfWidth * halfWidth;

	float3 sum = 0.0;
	// The dynamic lights in this cell's cluster (the one at its center)
	if (dynamicLightStrength > 0.0)
	{
		const uint2 tile = min(uint2(id.xy * uint2(CLUSTERS_X, CLUSTERS_Y) / uint2(FROXELS_X, FROXELS_Y)),
			uint2(CLUSTERS_X - 1, CLUSTERS_Y - 1));
		const uint base = ClusterOffset(tile.x, tile.y, ClusterSlice(t), eye);
		const uint count = min(clusters[base], MAX_LIGHTS_PER_CLUSTER);
		float3 lasers = 0.0;
		[loop]
		for (uint n = 0; n < count; n++)
		{
			const DynamicLight l = LoadDynamicLight(dynamicLights, clusters[base + 1 + n]);
			const float3 P = l.posFalloff.xyz;
			const float tc = dot(P, dirNeg);
			const float h2 = max(dot(P, P) - tc * tc, 0.0);
			float a, b;
			if (!SegmentInRange(tc, h2, l.colorRangeSqr.w, ta, tb, a, b))
				continue;
			float integral;
			if (l.posFalloff.w == 0.0)
			{
				// Lasers: depthAttenuation / (1 + k d^2), where the depth attenuation fades with the
				// laser's distance to the camera
				const float Z = -P.z;
				const float depthAttenuation = max(0.15 * smoothstep(L_FADEOUT_A_1, L_FADEOUT_A_0, Z),
					0.1 * smoothstep(L_FADEOUT_B_1, L_FADEOUT_B_0, Z));
				const float kq = sqr_attenuation;
				if (kq > 0.0)
					integral = depthAttenuation / kq * FalloffIntegral(tc, sqrt(max(h2 + R2 + 1.0 / kq, 1.0)), a, b);
				else
					integral = depthAttenuation * (b - a); // No falloff
			}
			else
			{
				// Explosions and other lights: falloff / d^2, which stops growing within a meter
				integral = l.posFalloff.w * FalloffIntegral(tc, sqrt(max(h2 + R2, 1.0)), a, b);
			}
			// Where the segment passes closest to the light: the cone and the phase
			const float tm = clamp(tc, a, b);
			const float3 L = normalize(P - tm * dirNeg); // Toward the light
			float cone = 1.0;
			const float coneCos = l.dirConeCos.w;
			if (coneCos != 0.0)
				cone = smoothstep(coneCos, 1.0, max(dot(L, l.dirConeCos.xyz), 0.0));
			// extra.x: light_cloud_strength, the material's own scale for the clouds
			lasers += integral * cone * l.extra.x * Phase(dot(dirNeg, L), phaseG) * l.colorRangeSqr.rgb;
		}
		sum += laser_light_intensity * dynamicLightStrength * lasers;
	}
	// The cloud emitters (Emitters) that reach this block: 1 / d^2 lights with their own strength,
	// already in their color
	const uint numEmitters = gsNumEmitters;
	[loop]
	for (uint e = 0; e < numEmitters; e++)
	{
		const CloudEmitterLight l = cloudEmitters[gsEmitters[e]];
		const float rangeSqr = l.posRangeSqr.w;
		const float3 P = l.posRangeSqr.xyz;
		const float tc = dot(P, dirNeg);
		const float h2 = max(dot(P, P) - tc * tc, 0.0);
		float a, b;
		if (!SegmentInRange(tc, h2, rangeSqr, ta, tb, a, b))
			continue;
		const float integral = FalloffIntegral(tc, sqrt(max(h2 + R2, 1.0)), a, b);
		const float3 L = normalize(P - clamp(tc, a, b) * dirNeg);
		sum += integral * Phase(dot(dirNeg, L), phaseG) * l.color.rgb;
	}
	// The average over the slice
	froxels[id] = float4(sum * invDepth, 0.0);
}
