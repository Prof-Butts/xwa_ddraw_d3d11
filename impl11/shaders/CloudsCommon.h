/*
 * Volumetric clouds. Licensed under the MIT license. See LICENSE.txt
 *
 * Each pixel's ray (WorldRayCommon.h) starts at the camera and marches through a world-anchored
 * density field up to the cloud range or the nearest surface in the G-buffer, whichever is
 * closer. The density comes from two tileable 3D noise textures (Clouds.cpp): a large base shape
 * (equalized, so Coverage is the fraction of space filled) and small detail that erodes the
 * edges. The color and opacity are accumulated front to back, and the result is blended over the
 * scene as premultiplied alpha.
 *
 * The light at each sample: an ambient fill, plus XWA's global lights (the brightest first) with
 * a two-lobe Henyey-Greenstein phase function (a bright rim when looking toward a light). The
 * brightest light is also shadowed by the cloud itself: a few base-density samples toward it
 * give the optical depth, and two "octaves" of attenuation (Wrenninge's approximation of
 * multiple scattering) keep thick clouds from going black.
 *
 * The camera's position reaches the shader already wrapped into each texture's tile (baseOrigin,
 * detailOrigin, computed in double precision on the CPU), so the shader only adds small offsets.
 */

#ifdef INSTANCED_RENDERING
Texture2DArray texPos : register(t0); // The positions (metric camera space, Y+ up, Z+ forward)
#define POS_LOAD(p) texPos.Load(int4(p, viewId, 0))
#else
Texture2D texPos : register(t0);
#define POS_LOAD(p) texPos.Load(int3(p, 0))
#endif
Texture3D texBase   : register(t1); // The base shape, equalized to 0..1
Texture3D texDetail : register(t2); // The detail (Worley), 0..1
#ifndef INSTANCED_RENDERING
// Flat mode: the reticle, which the lighting pass already blended into the scene (premultiplied
// alpha) when reticleInScene is set. VR draws the reticle after the clouds (RenderExternalHUD()).
Texture2D texReticle : register(t3);
#endif
SamplerState samWrap : register(s0); // Trilinear, wrap

// CloudsCBuffer in EffectsCommon.h. b13 is shared with the other full-screen passes that use it
// (GITemporalCBuffer, FogGridCBuffer): each pass binds its own buffer before drawing.
cbuffer ConstantBuffer : register(b13)
{
	// The view ray (WorldRayCommon.h)
	matrix invProjEye[2];
	// 128 bytes
	float4 viewToWorld[3];
	// 176 bytes
	float4 proj;
	float4 vpScale;
	float4 viewport;
	// 224 bytes
	float2 fullSize;
	float  vrMode;
	float  cloudSteps;     // The number of samples along the ray
	// 240 bytes
	float3 baseOrigin;     // The camera's position in the base texture's tile (0..1)
	float  baseInvTile;    // 1 / the base texture's tile size (1/m)
	// 256 bytes
	float3 detailOrigin;   // The same for the detail texture
	float  detailInvTile;
	// 272 bytes
	float3 cloudColor;     // The cloud's color (its albedo)
	float  coverage;       // 0..1: the fraction of space that is cloud
	// 288 bytes
	float  softness;       // The width of the edges, in base-noise units
	float  detail;         // 0..1: how much the detail erodes the edges
	float  extinction;     // 1/m at full density
	float  range;          // m: how far the clouds are drawn
	// 304 bytes
	float  rangeFadeStart; // m: the clouds fade out from here to the range
	float  reticleInScene; // Flat mode: 1 if the lighting pass blended the reticle into the scene (texReticle)
	float  lightSteps;     // Samples toward the brightest light, for its shadow (0: no shadow)
	float  lightDist;      // m: how far toward that light the shadow samples reach
	// 320 bytes
	float3 ambientLight;   // The fill light
	float  phaseG;         // The forward lobe's Henyey-Greenstein g (ForwardScattering)
	// 336 bytes
	float  numLights;      // The lights in lightDir/lightColor (the brightest first)
	float  tonemap;        // 1: the scene is already tonemapped (the new PBR shading): do the same here
	float  exposure;       // Its exposure (exposure_mult)
	float  dynamicLightStrength; // Scales the lasers', explosions' and light emitters' light (0: off)
	// 352 bytes
	float4 lightDir[4];    // xyz: toward the light, in XWA's world axes
	float4 lightColor[4];  // rgb: the light's color * SunStrength
	// 480 bytes
};

#include "WorldRayCommon.h"
#include "PBRShadingV2.h"   // SRGBToLinear(), LinearToSRGB(), ACESFitted()
#include "shading_system.h" // b4: the lasers', explosions' and light emitters' lights (LightPoint*, num_lasers)

#define CLOUDS_MAX_LIGHT_STEPS 8

// The lasers' light fades with their distance to the camera, as in ComputeDynamicLights()
// (PBRAddV2Common.h): quickly for the cockpit flash, slowly for distant lasers
#ifndef L_FADEOUT_A_0
#define L_FADEOUT_A_0 30.0
#define L_FADEOUT_A_1 50.0
#define L_FADEOUT_B_0 50.0
#define L_FADEOUT_B_1 1000.0
#endif

struct PixelShaderInput
{
	float4 pos    : SV_POSITION;
	float2 uv     : TEXCOORD;
#ifdef INSTANCED_RENDERING
	uint   viewId : SV_RenderTargetArrayIndex;
#endif
};

// A per-pixel offset (0..1) for the first sample, so the steps don't show as bands
float InterleavedGradientNoise(float2 px)
{
	return frac(52.9829189 * frac(dot(px, float2(0.06711056, 0.00583715))));
}

// The cloud's base shape (0..1) at a point, given as an offset from the camera (m), without the
// detail. The shadow samples use it: the detail would cost a lot there for little difference.
float BaseDensity(float3 ofs)
{
	const float b = texBase.SampleLevel(samWrap, baseOrigin + ofs * baseInvTile, 0).r;
	// The base noise is equalized: b > 1 - coverage over exactly that fraction of space
	const float lo = 1.0 - coverage;
	return saturate((b - lo) / max(min(softness, coverage), 0.01));
}

// The cloud density (0..1) at a point, given as an offset from the camera (m)
float Density(float3 ofs)
{
	float d = BaseDensity(ofs);
	if (d > 0.0 && detail > 0.0)
	{
		// The detail eats away the thin parts (the edges) and leaves the cores mostly alone
		const float erode = detail * (1.0 - texDetail.SampleLevel(samWrap, detailOrigin + ofs * detailInvTile, 0).r);
		d = saturate((d - erode) / max(1.0 - erode, 1e-3));
	}
	return d;
}

// Henyey-Greenstein, scaled so that an isotropic phase is 1 (the 1 / 4 pi is left out). c is the
// cosine between the view ray and the direction toward the light: 1 when looking at the light.
float HG(float c, float g)
{
	const float g2 = g * g;
	return (1.0 - g2) / pow(max(1.0 + g2 - 2.0 * g * c, 1e-4), 1.5);
}

// A strong forward lobe (phaseG) and a weak backward one, which keeps the side facing the light
// from going flat
float Phase(float c, float g)
{
	return lerp(HG(c, -0.2), HG(c, g), 0.8);
}

// The optical depth from ofs toward the brightest light (lightDir[0]), from a few base-density
// samples spread quadratically up to lightDist
float LightOpticalDepth(float3 ofs)
{
	float depth = 0.0, prev = 0.0;
	[loop]
	for (int k = 0; k < CLOUDS_MAX_LIGHT_STEPS; k++)
	{
		if (k >= (int)lightSteps)
			break;
		const float u = (k + 1.0) / lightSteps;
		const float s = lightDist * u * u;
		depth += BaseDensity(ofs + s * lightDir[0].xyz) * (s - prev);
		prev = s;
	}
	return extinction * depth;
}

// The light that a sample at ofs scatters toward the camera, per unit of cloud color, for a view
// ray d
float3 InScattered(float3 ofs, float3 d)
{
	float3 light = ambientLight;
	if (numLights > 0.5)
	{
		// The brightest light, shadowed by the cloud. Two octaves: the second one is weaker,
		// reaches deeper and spreads more, like light that scattered several times.
		const float c = dot(d, lightDir[0].xyz);
		const float tau = lightSteps > 0.5 ? LightOpticalDepth(ofs) : 0.0;
		const float s = Phase(c, phaseG) * exp(-tau) + 0.5 * Phase(c, 0.5 * phaseG) * exp(-0.5 * tau);
		light += lightColor[0].rgb * s;
	}
	// The other lights, without a shadow
	[unroll]
	for (int i = 1; i < 4; i++)
		if (i < (int)numLights)
			light += lightColor[i].rgb * Phase(dot(d, lightDir[i].xyz), phaseG);
	return light;
}

// The light of the lasers, explosions and light-emitting materials (g_LaserList in ddraw) at a
// sample, per unit of cloud color, without shadows. The same attenuation, range and cone as
// ComputeDynamicLights() (PBRAddV2Common.h), in its coordinates: metric camera space with Z
// negated. The phase function takes the place of the surfaces' N.L. posNeg: the sample,
// dirNeg: the view ray, both in those coordinates.
float3 DynamicLights(float3 posNeg, float3 dirNeg)
{
	float3 sum = 0.0;
	[loop]
	for (uint i = 0; i < num_lasers; i++)
	{
		float3 L = LightPoint[i].xyz - posNeg;
		const float rangeSqr = LightPointColor[i].w; // 0: no limit
		const float distSqr = dot(L, L);
		[branch]
		if (rangeSqr > 0.0 && distSqr >= rangeSqr)
			continue;
		L *= rsqrt(max(distSqr, 1e-6));
		// Within a meter of the light, its light stops growing: a sample can land right on it
		const float d2 = max(distSqr, 1.0);
		const float Z = -LightPoint[i].z; // The light's depth
		const float falloff = LightPoint[i].w;
		float attenuation;
		if (falloff == 0.0)
		{
			// Lasers
			const float depthAttenuation = max(0.15 * smoothstep(L_FADEOUT_A_1, L_FADEOUT_A_0, Z),
				0.1 * smoothstep(L_FADEOUT_B_1, L_FADEOUT_B_0, Z));
			attenuation = depthAttenuation / (1.0 + sqr_attenuation * d2);
		}
		else
			attenuation = falloff / d2; // Explosions and other lights
		if (rangeSqr > 0.0)
		{
			// Fades to 0 at the range, as in ComputeDynamicLights()
			const float x = distSqr / rangeSqr;
			const float window = saturate(1.0 - x * x);
			attenuation *= window * window;
		}
		// Cone lights
		const float coneCos = LightPointDirection[i].w;
		if (coneCos != 0.0)
			attenuation *= smoothstep(coneCos, 1.0, max(dot(L, LightPointDirection[i].xyz), 0.0));
		sum += attenuation * Phase(dot(dirNeg, L), phaseG) * LightPointColor[i].rgb;
	}
	return laser_light_intensity * dynamicLightStrength * sum;
}

#define CLOUDS_MAX_STEPS 128

float4 main(PixelShaderInput input) : SV_TARGET
{
#ifdef INSTANCED_RENDERING
	const uint viewId = input.viewId;
#else
	const uint viewId = 0;
#endif
	if (OutsideSceneViewport(input.pos.xy))
		return float4(0.0, 0.0, 0.0, 0.0);
	// The view ray in the camera's axes and in the world's
	const float3 dv = ViewRay(input.pos.xy, viewId);
	const float3 d = float3(dot(viewToWorld[0].xyz, dv), dot(viewToWorld[1].xyz, dv), dot(viewToWorld[2].xyz, dv));
	// The dynamic lights' coordinates: the camera's axes with Z negated
	const float3 dvNeg = float3(dv.xy, -dv.z);
	const bool bDynamicLights = num_lasers > 0 && dynamicLightStrength > 0.0;

	// The nearest surface along this pixel ends the march. The background is cleared to
	// (0, 0, 32000, 0) (Direct3DDevice.cpp), and surfaces write their coverage in w.
	const float4 Pw = POS_LOAD(int2(input.pos.xy));
	float tEnd = range;
	if (Pw.w > 0.0 && Pw.z > 0.0 && Pw.z < 31999.0)
		tEnd = min(tEnd, length(Pw.xyz));

	// The samples are spread quadratically, t = range * u^2: dense near the camera, where the
	// clouds cover the most pixels, and sparse far away
	const float jitter = InterleavedGradientNoise(input.pos.xy);
	const float fadeLen = max(range - rangeFadeStart, 1.0);
	// The lighting is linear: the color is given in sRGB when the scene is tonemapped
	const float3 albedo = tonemap > 0.5 ? SRGBToLinear(cloudColor) : cloudColor;
	float T = 1.0;        // The transmittance so far
	float3 L = 0.0;       // The light scattered toward the camera so far
	float tPrev = 0.0;
	[loop]
	for (int i = 0; i < CLOUDS_MAX_STEPS; i++)
	{
		if (i >= (int)cloudSteps)
			break;
		const float u = (i + jitter) / cloudSteps;
		const float t = min(range * u * u, tEnd);
		const float dt = t - tPrev;
		tPrev = t;
		if (dt > 0.0)
		{
			const float3 ofs = t * d;
			const float dens = Density(ofs) * saturate((range - t) / fadeLen);
			if (dens > 0.0)
			{
				// The light scattered over this step: the in-scattered light is taken as constant
				// along it, so a (the step's opacity) is its exact integral
				const float a = 1.0 - exp(-extinction * dens * dt);
				float3 light = InScattered(ofs, d);
				if (bDynamicLights)
					light += DynamicLights(t * dvNeg, dvNeg);
				L += T * a * albedo * light;
				T *= 1.0 - a;
				if (T < 0.01)
					break;
			}
		}
		if (t >= tEnd)
			break;
	}
	// Premultiplied alpha: the blend adds L and keeps T of the scene
	float4 result = float4(L, 1.0 - T);
	if (tonemap > 0.5 && result.a > 0.0)
	{
		// The scene is exposed, tonemapped and in sRGB already (PBRAddV2Common.h): do the same to
		// the clouds' average color, then premultiply it again
		const float3 c = result.rgb / result.a;
		result.rgb = LinearToSRGB(ACESFitted(exposure * c)) * result.a;
	}
#ifndef INSTANCED_RENDERING
	// The reticle is already in the scene: thin the clouds where it's opaque, so it stays on top.
	// Exact where the reticle is fully opaque or absent; close enough on its antialiased edges.
	if (reticleInScene > 0.5)
		result *= 1.0 - texReticle.SampleLevel(samWrap, input.uv, 0).a;
#endif
	return result;
}
