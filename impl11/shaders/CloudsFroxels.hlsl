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
 * Each cell is integrated twice: up to the farthest surface in its patch of the screen and up to
 * the nearest one (CloudsFroxelSurfaceCommon.h), into two volumes. The per-step lights stop at
 * the pixel's surface, and without this the light of a lamp on a hull reached the clouds in front
 * of the hull through the cells' depth. The march blends the two by its pixel's depth: a pixel
 * on the nearest surface reads the nearest's volume, so the light behind a ship doesn't leak onto
 * its hull where a cell also sees the sky (a silhouette), and a pixel on the background reads the
 * farthest's, which keeps the light behind the ship.
 * The nearest cone lights (marked in extra.y, MAX_MARCH_CONES of them) are left out: the march
 * evaluates them per step, per pixel, because their sharp edges near the ships are much smaller
 * than a cell (they lit or missed whole cells, and leaked onto the hulls at the silhouettes).
 * The cloud emitters aren't in the clusters. With the emitters' hierarchy (emitterTreeOn,
 * CloudsEmitterTreeDefs.h), each 8 x 8 block of cells walks it once (Barnes-Hut: a node is one
 * light when its spread is small compared to its distance to the block, or smaller than a cell,
 * otherwise its children are), and its cells evaluate the nodes it kept. Without it, the
 * block tests the 16 tiles' lights against its bounding box, and its cells evaluate the ones that
 * reach it.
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
// The nearest (x) and farthest (y) surfaces per cell column. x: the cell's column, y: its row + eye * FROXELS_Y
Texture2D<float2> froxelSurface : register(t4);
// The emitters' hierarchy (emitterTreeOn): its two textures, with all their levels
#include "CloudsEmitterTreeDefs.h"
Texture2D<float4> emitterTree0 : register(t5);
Texture2D<float4> emitterTree1 : register(t6);
Texture2D<float4> emitterTreeMin : register(t7); // xyz: its nodes' bounding boxes
Texture2D<float4> emitterTreeMax : register(t8);
RWTexture3D<float4> froxels : register(u0);     // Up to the farthest surface (a: its distance)
RWTexture3D<float4> froxelsNear : register(u1); // Up to the nearest surface (a: its distance)

// The cloud emitters that reach this group's block of cells
groupshared uint gsNumEmitters;
groupshared uint gsEmitters[CLOUD_EMITTER_LIGHTS];
groupshared float3 gsBoxMin, gsBoxMax;
// A cell's width per meter of distance, at the block's center
groupshared float gsCellPerMeter;
// The hierarchy's nodes this block keeps: xyz: the center; w: >= 0: the spread^2, added to the
// falloff's softening (a blob of emitters, seen from inside or nearby), < 0: -the spread^2 of a
// node that's small for its distance (a point, with the far-field correction); rgb: the light
// (with EmitterStrength), a: its range^2 from the center (with the spread)
groupshared uint gsTreeCount;
groupshared float4 gsTreeNodePos[EMITTER_TREE_MAX_NODES];
groupshared float4 gsTreeNodeLight[EMITTER_TREE_MAX_NODES];
// The walk: the nodes of the current level (gsFront[level & 1]) and of the next one, and this
// level's nodes that want to be opened (with their own data, in case they can't be)
groupshared uint gsFrontCount[2];
groupshared uint gsFront[2][EMITTER_TREE_MAX_NODES];
groupshared uint gsOpenCount;
groupshared uint gsOpenNode[EMITTER_TREE_MAX_NODES];
groupshared float gsOpenMetric[EMITTER_TREE_MAX_NODES];
groupshared float4 gsOpenPos[EMITTER_TREE_MAX_NODES];
groupshared float4 gsOpenLight[EMITTER_TREE_MAX_NODES];

#define FROXEL_GROUP_THREADS 64

// A node of the hierarchy: its texel (14 bits each); its level is the walk's
uint PackTreeNode(uint x, uint y)
{
	return (x << 14) | y;
}

// Keeps a node for this block's cells
void KeepTreeNode(float4 pos, float4 light)
{
	uint slot;
	InterlockedAdd(gsTreeCount, 1, slot);
	gsTreeNodePos[slot] = pos;
	gsTreeNodeLight[slot] = light;
}

// All the group's threads walk the emitters' hierarchy for this block (its bounding box in
// gsBoxMin, gsBoxMax) and keep its nodes in gsTree*, one level at a time from the top. A node is
// kept when its emitters' bounding box is small compared to its distance to the block's (its
// diagonal < THETA * that distance), or smaller than about a cell (the light volume can't resolve
// it anyway), or at the base level;
// otherwise its 4 children go to the next level. When they don't all fit in the list, the nodes
// that are the biggest for their distance are opened first, and the rest are kept as they are
// (blobs), so the budget is spent where it matters and evenly, not on whichever part of the tree
// comes first. The nodes whose light can't reach the block are skipped, with their children.
// Every thread must call it (barriers).
void WalkEmitterTree(uint gi)
{
	const float theta2 = EMITTER_TREE_THETA * EMITTER_TREE_THETA;
	const float minSpread = EMITTER_TREE_MIN_SPREAD * gsCellPerMeter;
	const int top = (int)emitterTreeTop;
	if (gi == 0)
	{
		gsFront[top & 1][0] = PackTreeNode(0, 0);
		gsFrontCount[top & 1] = 1;
		gsFrontCount[(top & 1) ^ 1] = 0;
		gsOpenCount = 0;
	}
	GroupMemoryBarrierWithGroupSync();
	[loop]
	for (int level = top; level >= 0; level--)
	{
		const uint cur = level & 1, next = cur ^ 1;
		const uint n = gsFrontCount[cur];
		// 1. This level's nodes: skipped, kept, or candidates for opening
		// (A fixed loop, not from gi: fxc wants the barriers below in uniform flow control)
		[unroll]
		for (uint i0 = 0; i0 < EMITTER_TREE_MAX_NODES; i0 += FROXEL_GROUP_THREADS)
		{
			const uint i = i0 + gi;
			if (i < n)
			{
				const uint node = gsFront[cur][i];
				const uint x = node >> 14, y = node & 0x3FFF;
				const float4 t0 = emitterTree0.Load(int3(x, y, level));
				const float4 t1 = emitterTree1.Load(int3(x, y, level));
				const float wt = max(t0.a, 1e-30); // 0: no emitters (skipped below)
				const float3 c = t1.xyz / wt;
				const float r2 = max(t1.w / wt - dot(c, c), 0.0);
				// Its range: where its light falls below EMITTER_TREE_CUTOFF, from any of its emitters
				const float range = sqrt(t0.a * emitterStrength / EMITTER_TREE_CUTOFF);
				// Its emitters' bounding box: its size (the diagonal) and its distance to this block's box
				const float3 nMin = emitterTreeMin.Load(int3(x, y, level)).xyz;
				const float3 nMax = emitterTreeMax.Load(int3(x, y, level)).xyz;
				const float3 ext = max(nMax - nMin, 0.0);
				const float size2 = dot(ext, ext);
				const float3 sep = max(max(gsBoxMin - nMax, nMin - gsBoxMax), 0.0);
				const float dSep2 = dot(sep, sep);
				// No emitters, or too faint to reach this block from any of them: skipped (no
				// continue: the barriers below)
				const bool skip = t0.a <= 0.0 || dSep2 >= range * range;
				// Its range from its center: enough to cover all of its box
				const float rangeR = range + length(max(c - nMin, nMax - c));
				const float4 light = float4(t0.rgb * emitterStrength, rangeR * rangeR);
				const float cellSize = minSpread * length(c);
				if (!skip)
				{
					if (level == 0 || size2 <= cellSize * cellSize)
						KeepTreeNode(float4(c, r2), light); // Small: a blob
					else if (size2 <= theta2 * dSep2)
						KeepTreeNode(float4(c, -r2), light); // Small for its distance: a point
					else
					{
						uint slot;
						InterlockedAdd(gsOpenCount, 1, slot);
						gsOpenNode[slot] = node;
						gsOpenMetric[slot] = size2 / max(dSep2, cellSize * cellSize);
						gsOpenPos[slot] = float4(c, r2);
						gsOpenLight[slot] = light;
					}
				}
			}
		}
		GroupMemoryBarrierWithGroupSync();
		// 2. Opening: as many as fit (each one takes 4 places instead of 1), the biggest first
		const uint numOpen = gsOpenCount;
		const uint kept = gsTreeCount;
		// kept + numOpen <= EMITTER_TREE_MAX_NODES (the previous level made room for them)
		const uint maxOpen = (EMITTER_TREE_MAX_NODES - kept - numOpen) / 3;
		GroupMemoryBarrierWithGroupSync(); // Everyone has read gsTreeCount before it grows below
		[unroll]
		for (uint j0 = 0; j0 < EMITTER_TREE_MAX_NODES; j0 += FROXEL_GROUP_THREADS)
		{
			const uint j = j0 + gi;
			if (j < numOpen)
			{
				bool open = true;
				if (numOpen > maxOpen)
				{
					// Its rank (ties: by index)
					const float metric = gsOpenMetric[j];
					uint rank = 0;
					[loop]
					for (uint q = 0; q < numOpen; q++)
					{
						const float mq = gsOpenMetric[q];
						rank += (mq > metric || (mq == metric && q < j)) ? 1 : 0;
					}
					open = rank < maxOpen;
				}
				if (open)
				{
					const uint node = gsOpenNode[j];
					const uint cx = (node >> 14) * 2, cy = (node & 0x3FFF) * 2;
					uint slot;
					InterlockedAdd(gsFrontCount[next], 4, slot);
					gsFront[next][slot + 0] = PackTreeNode(cx, cy);
					gsFront[next][slot + 1] = PackTreeNode(cx + 1, cy);
					gsFront[next][slot + 2] = PackTreeNode(cx, cy + 1);
					gsFront[next][slot + 3] = PackTreeNode(cx + 1, cy + 1);
				}
				else
					KeepTreeNode(gsOpenPos[j], gsOpenLight[j]); // No room: a blob
			}
		}
		GroupMemoryBarrierWithGroupSync();
		if (gi == 0)
		{
			gsFrontCount[cur] = 0;
			gsOpenCount = 0;
		}
		GroupMemoryBarrierWithGroupSync();
	}
}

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

// The integrals of 1 / (h^2 + (t - tc)^2) over [a, b] (x) and over [a, min(b, bNear)] (y)
float2 FalloffIntegrals(float tc, float h, float a, float b, float bNear)
{
	const float atA = atan((a - tc) / h);
	return float2(atan((b - tc) / h) - atA, atan((clamp(bNear, a, b) - tc) / h) - atA) / h;
}

#define CONE_SAMPLES 4 // Along the cell's segment (CellCone())

// A cone light's factor for a cell: averaged along its segment [a, b] by the falloff's weight (the
// points are spread evenly in the angle atan((t - tc) / h), so each one carries the same share of
// the light) and across the cell (+- the half-angle under which the light sees half the cell's
// width). One point (where the segment passes closest to the light) made a cell near the cone's
// apex, where the direction to the light swings across the cell, lit or dark as a whole, and whole
// cells popped in and out as the camera moved.
float CellCone(float3 P, float3 dirNeg, float3 axis, float coneCos, float tc, float h, float a, float b,
	float halfWidth)
{
	const float angA = atan((a - tc) / h), angB = atan((b - tc) / h);
	float sum = 0.0;
	[unroll]
	for (int i = 0; i < CONE_SAMPLES; i++)
	{
		const float t = tc + h * tan(lerp(angA, angB, (i + 0.5) / CONE_SAMPLES));
		const float3 v = P - t * dirNeg; // Toward the light
		const float d = max(length(v), 1e-4);
		const float phi = acos(clamp(dot(v, axis) / d, -1.0, 1.0));
		const float alpha = atan(halfWidth / d);
		[unroll]
		for (int j = -1; j <= 1; j++)
			sum += smoothstep(coneCos, 1.0, max(cos(min(abs(phi + j * alpha), 3.14159265)), 0.0));
	}
	return sum / (3.0 * CONE_SAMPLES);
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
		// A cell's width per meter there (the rays are normalized)
		const float2 bc = 0.5 * (b0 + b1);
		gsCellPerMeter = length(ViewRay(bc + float2(sceneSize.x / FROXELS_X, 0.0), eye) - ViewRay(bc, eye));
		gsNumEmitters = 0;
		gsTreeCount = 0;
	}
	GroupMemoryBarrierWithGroupSync();
	if (emitterTreeOn > 0.5)
	{
		WalkEmitterTree(gi);
	}
	else if (emitterLights > 0.5 && gi < CLOUD_EMITTER_LIGHTS)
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

	// Two versions of the cell: integrated up to the farthest surface in its patch of the screen
	// (for the pixels that see the background or the farthest surface) and up to the nearest one
	// (for the pixels on the nearest surface): the march blends them by its pixel's own depth
	const float2 surface = froxelSurface[uint2(id.x, id.y + eye * FROXELS_Y)]; // x: the nearest, y: the farthest
	const float tb = min(tbSlice, surface.y);
	const float tbNear = min(tbSlice, surface.x);
	// a: the surfaces, for the march's blend (the same in all the column's slices; RGBA16F)
	const float2 surfaceOut = min(surface, 60000.0);
	if (tb <= ta)
	{
		froxels[id] = float4(0.0, 0.0, 0.0, surfaceOut.y);
		froxelsNear[id] = float4(0.0, 0.0, 0.0, surfaceOut.x);
		return;
	}
	// About half the cell's width there
	const float3 rx = ViewRay(p + float2(sceneSize.x / FROXELS_X, 0.0), eye);
	const float halfWidth = 0.5 * t * length(rx - r);
	const float R2 = halfWidth * halfWidth;

	// x: up to the farthest surface, y: up to the nearest one
	float3 sum = 0.0, sumNear = 0.0;
	// The dynamic lights in this cell's cluster (the one at its center)
	if (dynamicLightStrength > 0.0)
	{
		const uint2 tile = min(uint2(id.xy * uint2(CLUSTERS_X, CLUSTERS_Y) / uint2(FROXELS_X, FROXELS_Y)),
			uint2(CLUSTERS_X - 1, CLUSTERS_Y - 1));
		const uint base = ClusterOffset(tile.x, tile.y, ClusterSlice(t), eye);
		const uint count = min(clusters[base], MAX_LIGHTS_PER_CLUSTER);
		float3 lasers = 0.0, lasersNear = 0.0;
		[loop]
		for (uint n = 0; n < count; n++)
		{
			const DynamicLight l = LoadDynamicLight(dynamicLights, clusters[base + 1 + n]);
			if (l.extra.y > 0.5)
				continue; // A cone that the march evaluates per step (marchCones)
			const float3 P = l.posFalloff.xyz;
			const float tc = dot(P, dirNeg);
			const float h2 = max(dot(P, P) - tc * tc, 0.0);
			float a, b;
			if (!SegmentInRange(tc, h2, l.colorRangeSqr.w, ta, tb, a, b))
				continue;
			float2 integral;
			if (l.posFalloff.w == 0.0)
			{
				// Lasers: depthAttenuation / (1 + k d^2), where the depth attenuation fades with the
				// laser's distance to the camera
				const float Z = -P.z;
				const float depthAttenuation = max(0.15 * smoothstep(L_FADEOUT_A_1, L_FADEOUT_A_0, Z),
					0.1 * smoothstep(L_FADEOUT_B_1, L_FADEOUT_B_0, Z));
				const float kq = sqr_attenuation;
				if (kq > 0.0)
					integral = depthAttenuation / kq * FalloffIntegrals(tc, sqrt(max(h2 + R2 + 1.0 / kq, 1.0)), a, b, tbNear);
				else
					integral = depthAttenuation * float2(b - a, clamp(tbNear, a, b) - a); // No falloff
			}
			else
			{
				// Explosions and other lights: falloff / d^2, which stops growing within a meter
				integral = l.posFalloff.w * FalloffIntegrals(tc, sqrt(max(h2 + R2, 1.0)), a, b, tbNear);
			}
			// Where the segment passes closest to the light: the cone and the phase
			const float tm = clamp(tc, a, b);
			const float3 L = normalize(P - tm * dirNeg); // Toward the light
			float cone = 1.0;
			const float coneCos = l.dirConeCos.w;
			if (coneCos != 0.0)
				cone = CellCone(P, dirNeg, l.dirConeCos.xyz, coneCos, tc, sqrt(max(h2 + R2, 1.0)), a, b, halfWidth);
			// extra.x: light_cloud_strength, the material's own scale for the clouds
			const float3 c = cone * l.extra.x * Phase(dot(dirNeg, L), phaseG) * l.colorRangeSqr.rgb;
			lasers += integral.x * c;
			lasersNear += integral.y * c;
		}
		sum += laser_light_intensity * dynamicLightStrength * lasers;
		sumNear += laser_light_intensity * dynamicLightStrength * lasersNear;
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
		const float2 integral = FalloffIntegrals(tc, sqrt(max(h2 + R2, 1.0)), a, b, tbNear);
		const float3 L = normalize(P - clamp(tc, a, b) * dirNeg);
		const float3 c = Phase(dot(dirNeg, L), phaseG) * l.color.rgb;
		sum += integral.x * c;
		sumNear += integral.y * c;
	}
	// The emitters' hierarchy: the nodes this block kept
	const uint numNodes = gsTreeCount;
	[loop]
	for (uint m = 0; m < numNodes; m++)
	{
		const float4 Pn = gsTreeNodePos[m];
		const float4 Ln = gsTreeNodeLight[m];
		const float tc = dot(Pn.xyz, dirNeg);
		const float h2 = max(dot(Pn.xyz, Pn.xyz) - tc * tc, 0.0);
		float a, b;
		if (!SegmentInRange(tc, h2, Ln.w, ta, tb, a, b))
			continue;
		float2 integral = FalloffIntegrals(tc, sqrt(max(h2 + R2 + max(Pn.w, 0.0), 1.0)), a, b, tbNear);
		const float tm = clamp(tc, a, b);
		if (Pn.w < 0.0)
		{
			// A group of emitters seen from afar: the average of 1 / d^2 over its emitters is about
			// (1 + spread^2 / (3 d^2)) / d^2 (1 / d^2 isn't harmonic), with d its distance to the
			// segment's closest point (at least spread / THETA: at most 8% with THETA = 0.5)
			const float d2 = h2 + (tm - tc) * (tm - tc);
			integral *= 1.0 + min(-Pn.w / (3.0 * max(d2, 1e-6)),
				EMITTER_TREE_THETA * EMITTER_TREE_THETA / 3.0);
		}
		const float3 L = normalize(Pn.xyz - tm * dirNeg);
		const float3 c = Phase(dot(dirNeg, L), phaseG) * Ln.rgb;
		sum += integral.x * c;
		sumNear += integral.y * c;
	}
	// The averages over the slice's parts
	froxels[id] = float4(sum / (tb - ta), surfaceOut.y);
	froxelsNear[id] = float4(tbNear > ta ? sumNear / (tbNear - ta) : 0.0, surfaceOut.x);
}
