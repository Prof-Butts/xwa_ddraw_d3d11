#include "RTCommon.h"
#include "../shading_system.h"
#include "../shadow_mapping_common.h"
#include "../GeomNormal.h"

#ifdef INSTANCED_RENDERING
// The (Smooth) Normals buffer
Texture2DArray texNormal : register(t0);
SamplerState sampler0    : register(s0);

// The position/depth buffer
Texture2DArray texPos : register(t1);

// The geometric normals: the normals before normal mapping (GeomNormal.h, pbr_geometric_normals)
Texture2DArray texGeomNormal : register(t2);
#else
// The (Smooth) Normals buffer
Texture2D texNormal   : register(t0);
SamplerState sampler0 : register(s0);

// The position/depth buffer
Texture2D texPos : register(t1);

// The geometric normals: the normals before normal mapping (GeomNormal.h, pbr_geometric_normals)
Texture2D texGeomNormal : register(t2);
#endif

struct PixelShaderInput
{
	float4 pos    : SV_POSITION;
	float2 uv     : TEXCOORD;
#ifdef INSTANCED_RENDERING
    uint   viewId : SV_RenderTargetArrayIndex;
#endif
};

struct PixelShaderOutput
{
	float4 color : SV_TARGET0;
};

PixelShaderOutput main(PixelShaderInput input)
{
	PixelShaderOutput output;

	// DEBUG
	//output.color = 1.0;
	//return output;
	// DEBUG

	// One full-resolution pixel, the one at (or next to) the texel's center. A bilinear sample
	// of the position and normal buffers blended the pixels on both sides of the edges of
	// objects: at RTShadowMaskSizeFactor = 2 or 4 the texels' centers are at the corners of 4
	// pixels, so the rays started from points in the air between the surfaces, and their
	// shadows bled over the edges.
	const int2 fullPx = int2(input.pos.xy * (float)RTShadowMaskSizeFactor);
#ifdef INSTANCED_RENDERING
	const float3 P      = texPos.Load(int4(fullPx, input.viewId, 0)).xyz;
	const float4 Normal = texNormal.Load(int4(fullPx, input.viewId, 0));
#else
	const float3 P      = texPos.Load(int3(fullPx, 0)).xyz;
	const float4 Normal = texNormal.Load(int3(fullPx, 0));
#endif
	// The normal buffer has the normal-mapped normals. The rays need the geometry's: whether the
	// surface faces the light, and the offset of their origin (a bumped normal can push it
	// sideways into the geometry next to it). N when there's no geometric normal
	// (pbr_geometric_normals = 0, or a surface whose shader doesn't write it).
	float3 N = Normal.xyz;
	if (geom_normals > 0.5)
	{
#ifdef INSTANCED_RENDERING
		const float2 geomEnc = texGeomNormal.Load(int4(fullPx, input.viewId, 0)).xy;
#else
		const float2 geomEnc = texGeomNormal.Load(int3(fullPx, 0)).xy;
#endif
		float3 Ng;
		if (GeomNormalDecode(geomEnc, Ng))
			N = Ng;
	}

	float rt_shadow_factor = 1.0f;
	// The mask's y is the depth of the pixel the shadow was traced from: the soft-shadow
	// filter (RTSoftShadowFilterCommon.h) compares the depths of its taps with it, and the
	// lighting pass's upsample (SoftShadowUpsample() in PBRAddV2Common.h) too, so they don't
	// read the full-resolution position buffer. (It used to be the distance to the occluder,
	// which nothing read.)

	// If I remove the following, then the bloom mask is messed up!
	// The skybox gets alpha = 0, but when MSAA is on, alpha goes from 0 to 0.5
	if (Normal.w < 0.475) {
#ifdef RT_DIAG_HEAT
		output.color = float4(0, 0, 0, 1); // No rays
#else
		output.color = float4(rt_shadow_factor, P.z, 0, 1);
#endif
		return output;
	}

	// Raytraced shadows
	for (uint i = 0; i < LightCount; i++)
	{
		float shadow_factor = 1.0;
		float black_level, dummyMinZ, dummyMaxZ;
		get_black_level_and_minmaxZ(i, black_level, dummyMinZ, dummyMaxZ);
		// Skip lights that won't project black-enough shadows
		if (black_level > 0.95)
			continue;

		const float3 L = LightVector[i].xyz;
		const float dotLFlatN = dot(L, N); // The "flat" normal is needed here (without Normal Mapping)
		// "hover" prevents noise by displacing the origin of the ray away from the surface
		// The displacement is directly proportional to the depth of the surface
		// The position buffer's Z increases with depth
		// The normal buffer's Z+ points towards the camera
		// We have to invert N.z:
		const float3 hover = 0.01 * P.z * float3(N.x, N.y, -N.z);
		// Don't do raytracing on surfaces that face away from the light source
		if (dotLFlatN > 0.01)
		{
			Ray ray;
			ray.origin = P + hover; // Metric, Y+ is up, Z+ is forward.
			ray.dir = float3(L.x, -L.y, -L.z);
			ray.max_dist = RT_MAX_DIST;

#ifdef RT_DIAG_NO_TRACE
			// TEMPORARY diagnostic (Ctrl+Alt+T): no traversal, every ray misses, to measure the
			// pass's fixed cost
			Intersection inters;
			inters.TriID = -1;
#else
			Intersection inters = TLASTraceRaySimpleHit(ray);
#endif
			if (inters.TriID > -1)
				rt_shadow_factor *= black_level;
		}
		else
		{
			rt_shadow_factor *= black_level;
		}
	}

#ifdef RT_DIAG_HEAT
	// TEMPORARY diagnostic (Ctrl+Alt+T): the nodes popped and the triangles tested by this
	// pixel's rays, instead of the shadow (the lighting pass shows them, rt_debug)
	output.color = float4(g_RTNodeVisits, g_RTTriangleTests, 0, 1);
#else
	output.color = float4(rt_shadow_factor, P.z, 0, 1);
#endif
	return output;
}
