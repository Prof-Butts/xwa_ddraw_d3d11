/*
 * The dynamic lights' clusters: the constants and the light struct, shared by the cluster pass
 * (LightClustersBuild.hlsl), its debug view and the passes that read the clusters. Licensed
 * under the MIT license. See LICENSE.txt
 *
 * The view is split into CLUSTERS_X x CLUSTERS_Y tiles (the scene's viewport in flat mode, each
 * eye's buffer in VR) and CLUSTERS_Z slices along the view ray, spaced logarithmically from
 * CLUSTER_NEAR to CLUSTER_FAR (the last one goes on forever). Each cluster lists the dynamic
 * lights whose range reaches it (at most MAX_LIGHTS_PER_CLUSTER, the nearest first): its count,
 * then their indices in the light buffer.
 *
 * Both buffers are typed, not structured, so that the lighting shaders (shader model 4.1, which
 * can't read structured buffers) read them too: the lights are a Buffer<float4>, DYNAMIC_LIGHT_FLOAT4S
 * per light (LoadDynamicLight()), and the clusters a Buffer<uint> (RWBuffer<uint> in the cluster pass).
 */
#ifndef LIGHT_CLUSTERS_DEFS_H
#define LIGHT_CLUSTERS_DEFS_H

#define MAX_DYNAMIC_LIGHTS 256 // MAX_DYNAMIC_LIGHTS in ddraw (EffectsCommon.h)
#define CLUSTERS_X 32
#define CLUSTERS_Y 18
#define CLUSTERS_Z 32
#define CLUSTERS_PER_EYE (CLUSTERS_X * CLUSTERS_Y * CLUSTERS_Z)
#define MAX_LIGHTS_PER_CLUSTER 32
#define CLUSTER_STRIDE (MAX_LIGHTS_PER_CLUSTER + 1) // uints per cluster: the count, then the indices
#define CLUSTER_NEAR 0.5     // m
#define CLUSTER_FAR 32768.0  // m

// DynamicLightGPU in ddraw: one dynamic light (a laser, an explosion, a light-emitting material)
struct DynamicLight
{
	float4 posFalloff;    // xyz: metric camera space with Z negated (like LightPoint); w: falloff (0: a laser)
	float4 colorRangeSqr; // rgb: the color; w: the range^2 (0: no limit)
	float4 dirConeCos;    // xyz: the cone's direction; w: its cosine (0: no cone)
	float4 extra;         // x: light_cloud_strength
};
#define DYNAMIC_LIGHT_FLOAT4S 4

DynamicLight LoadDynamicLight(Buffer<float4> lights, uint i)
{
	DynamicLight l;
	l.posFalloff    = lights.Load(i * DYNAMIC_LIGHT_FLOAT4S + 0);
	l.colorRangeSqr = lights.Load(i * DYNAMIC_LIGHT_FLOAT4S + 1);
	l.dirConeCos    = lights.Load(i * DYNAMIC_LIGHT_FLOAT4S + 2);
	l.extra         = lights.Load(i * DYNAMIC_LIGHT_FLOAT4S + 3);
	return l;
}

// The slice that a distance t along the view ray falls in
int ClusterSlice(float t)
{
	const float s = log(max(t, CLUSTER_NEAR) / CLUSTER_NEAR) * (CLUSTERS_Z / log(CLUSTER_FAR / CLUSTER_NEAR));
	return clamp(int(floor(s)), 0, CLUSTERS_Z - 1);
}

// Where slice z starts along the view ray (the first one starts at the camera)
float ClusterSliceStart(int z)
{
	if (z <= 0)
		return 0.0;
	if (z >= CLUSTERS_Z)
		return 1e7; // The last slice goes on forever
	return CLUSTER_NEAR * exp(z * (log(CLUSTER_FAR / CLUSTER_NEAR) / CLUSTERS_Z));
}

// The cluster's first uint in the cluster buffer
uint ClusterOffset(uint x, uint y, uint z, uint eye)
{
	return (((eye * CLUSTERS_Z + z) * CLUSTERS_Y + y) * CLUSTERS_X + x) * CLUSTER_STRIDE;
}

#endif
