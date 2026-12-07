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
 * The light at each sample: the scene's ambient light, plus XWA's global lights as they light
 * the ships (the shadow casters first) with a two-lobe Henyey-Greenstein phase function (a bright
 * rim when looking toward a light). The first light, if it casts shadows, is also shadowed by the
 * cloud itself: a few base-density samples toward it give the optical depth, and two "octaves"
 * of attenuation (Wrenninge's approximation of multiple scattering) keep thick clouds from going
 * black. The lasers, explosions and light emitters are integrated analytically along each step
 * (DynamicLightsOverStep()), only for the ones whose range the pixel's ray goes through.
 *
 * Optionally, two layers (FadeStart, FadeEnd): along an axis, the coverage and the extinction
 * blend from the lower layer's to the upper one's (LayerAt()). When one layer has no clouds, each
 * ray is clipped to the other side of the plane, so its samples aren't spent on empty space.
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
	float4 lightColor[4];  // rgb: the light's color * LightStrength
	// 480 bytes
	float4 dynamicLightCloudStrength[4]; // Per dynamic light (LightPoint*, 4 per float4): light_cloud_strength
	// 544 bytes
	float3 fadeAxis;       // The layers' "up" (FadeAxis), unit length, in XWA's world axes
	float  fadeCamAlt;     // m: the camera's altitude along fadeAxis minus FadeStart
	// 560 bytes
	float  fadeInvWidth;   // 1 / (FadeEnd - FadeStart), 1/m
	float  upperCoverage;  // The coverage past FadeEnd
	float  upperExtinction; // The extinction past FadeEnd (1/m)
	float  fadeEnabled;    // 1: the clouds change from the lower layer to the upper one along fadeAxis
	// 576 bytes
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

// The layers (FadeStart, FadeEnd): the coverage and the extinction at a point, given as an offset
// from the camera (m). The lower layer's below FadeStart, the upper one's past FadeEnd, and a
// smooth blend in between. Blending the coverage (not just the density) makes the clouds shrink
// and break up toward the upper layer, like the top of a cloud deck.
struct Layer
{
	float coverage;
	float extinction;
};

Layer LayerAt(float3 ofs)
{
	Layer l;
	l.coverage = coverage;
	l.extinction = extinction;
	if (fadeEnabled > 0.5)
	{
		const float f = smoothstep(0.0, 1.0, (fadeCamAlt + dot(ofs, fadeAxis)) * fadeInvWidth);
		l.coverage = lerp(coverage, upperCoverage, f);
		l.extinction = lerp(extinction, upperExtinction, f);
	}
	return l;
}

// The cloud's base shape (0..1) at a point, given as an offset from the camera (m), without the
// detail, for a coverage cov. The shadow samples use it: the detail would cost a lot there for
// little difference.
float BaseDensity(float3 ofs, float cov)
{
	if (cov <= 0.0)
		return 0.0;
	const float b = texBase.SampleLevel(samWrap, baseOrigin + ofs * baseInvTile, 0).r;
	// The base noise is equalized: b > 1 - coverage over exactly that fraction of space
	const float lo = 1.0 - cov;
	return saturate((b - lo) / max(min(softness, cov), 0.01));
}

// The cloud density (0..1) at a point, given as an offset from the camera (m), for a coverage cov
float Density(float3 ofs, float cov)
{
	float d = BaseDensity(ofs, cov);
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
		const float3 p = ofs + s * lightDir[0].xyz;
		const Layer l = LayerAt(p);
		depth += l.extinction * BaseDensity(p, l.coverage) * (s - prev);
		prev = s;
	}
	return depth;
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

// The lasers, explosions and light-emitting materials (g_LaserList in ddraw) are in the
// coordinates of ComputeDynamicLights() (PBRAddV2Common.h): metric camera space with Z negated.
// The view ray is t * dirNeg in those coordinates (the camera is at the origin).

// The lights whose range the view ray goes through before tEnd, as a bit mask (num_lasers <= 16).
// Computed once per pixel, so each step only looks at those.
uint DynamicLightMask(float3 dirNeg, float tEnd)
{
	uint mask = 0;
	[loop]
	for (uint i = 0; i < num_lasers; i++)
	{
		const float3 P = LightPoint[i].xyz;
		const float tc = dot(P, dirNeg);            // Where the ray passes closest to the light
		const float h2 = dot(P, P) - tc * tc;       // How close, squared
		const float rangeSqr = LightPointColor[i].w; // 0: no limit
		if (rangeSqr > 0.0)
		{
			if (h2 >= rangeSqr)
				continue;
			const float halfChord = sqrt(rangeSqr - h2);
			if (tc + halfChord <= 0.0 || tc - halfChord >= tEnd)
				continue;
		}
		mask |= 1u << i;
	}
	return mask;
}

// The dynamic lights' light scattered over the step [t0, t1] of the view ray, per unit of
// extinction and cloud color, relative to the transmittance at t0 (sigma: the step's
// extinction, taken as constant over it). Each light's falloff is integrated exactly along the
// step, so a light smaller than the step still adds all its light (sampling it at one point
// missed it, or made it flicker):
//   falloff / d^2:         integral of 1 / (h^2 + (t - tc)^2) = (atan((b - tc) / h) - atan((a - tc) / h)) / h
//   lasers, 1 / (1 + k d^2): the same, with h^2 + 1 / k, times 1 / k
// where tc is where the ray passes closest to the light and h how close. The step is clipped
// to the light's range (instead of ComputeDynamicLights()' fade to 0 there, where the light is
// already too faint to see). The cone, the phase and the transmittance are taken where the
// step passes closest to the light.
float3 DynamicLightsOverStep(uint mask, float3 dirNeg, float t0, float t1, float sigma)
{
	float3 sum = 0.0;
	uint m = mask;
	[loop]
	while (m != 0)
	{
		const uint i = firstbitlow(m);
		m &= m - 1;
		const float3 P = LightPoint[i].xyz;
		const float tc = dot(P, dirNeg);
		const float h2 = max(dot(P, P) - tc * tc, 0.0);
		// The part of the step inside the light's range
		float a = t0, b = t1;
		const float rangeSqr = LightPointColor[i].w;
		if (rangeSqr > 0.0)
		{
			const float halfChord = sqrt(max(rangeSqr - h2, 0.0));
			a = max(a, tc - halfChord);
			b = min(b, tc + halfChord);
		}
		if (b <= a)
			continue;

		const float falloff = LightPoint[i].w;
		float integral;
		if (falloff == 0.0)
		{
			// Lasers: depthAttenuation / (1 + k d^2), where the depth attenuation fades with the
			// laser's distance to the camera
			const float Z = -P.z;
			const float depthAttenuation = max(0.15 * smoothstep(L_FADEOUT_A_1, L_FADEOUT_A_0, Z),
				0.1 * smoothstep(L_FADEOUT_B_1, L_FADEOUT_B_0, Z));
			const float k = sqr_attenuation;
			if (k > 0.0)
			{
				const float h = sqrt(max(h2 + 1.0 / k, 1.0));
				integral = depthAttenuation / k * (atan((b - tc) / h) - atan((a - tc) / h)) / h;
			}
			else
				integral = depthAttenuation * (b - a); // No falloff
		}
		else
		{
			// Explosions and other lights: falloff / d^2. Within a meter of the light, its light
			// stops growing (h >= 1).
			const float h = sqrt(max(h2, 1.0));
			integral = falloff * (atan((b - tc) / h) - atan((a - tc) / h)) / h;
		}

		// Where the step passes closest to the light: the cone, the phase and the transmittance
		const float tm = clamp(tc, a, b);
		const float3 L = normalize(P - tm * dirNeg); // Toward the light
		float cone = 1.0;
		const float coneCos = LightPointDirection[i].w;
		if (coneCos != 0.0)
			cone = smoothstep(coneCos, 1.0, max(dot(L, LightPointDirection[i].xyz), 0.0));
		// light_cloud_strength: the material's own scale for the clouds
		const float cloudStrength = dynamicLightCloudStrength[i >> 2][i & 3];
		sum += exp(-sigma * (tm - t0)) * integral * cone * cloudStrength * Phase(dot(dirNeg, L), phaseG) * LightPointColor[i].rgb;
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

	// The nearest surface along this pixel ends the march. The background is cleared to
	// (0, 0, 32000, 0) (Direct3DDevice.cpp), and surfaces write their coverage in w.
	const float4 Pw = POS_LOAD(int2(input.pos.xy));
	float tEnd = range;
	if (Pw.w > 0.0 && Pw.z > 0.0 && Pw.z < 31999.0)
		tEnd = min(tEnd, length(Pw.xyz));

	// The layers: when one of them is empty (coverage 0), only the part of the ray on the other
	// side of the plane can have clouds. The samples are spread over that part [tStart, tStop],
	// and the pixel is skipped when there's none (above a cloud deck, looking up).
	float tStart = 0.0, tStop = range;
	if (fadeEnabled > 0.5)
	{
		const float da = dot(d, fadeAxis); // How fast the altitude changes along the ray
		// Altitudes relative to FadeStart: alt(t) = fadeCamAlt + t * da. The lower layer ends at
		// 0 (FadeStart) and the upper one starts at 1 / fadeInvWidth (FadeEnd).
		if (upperCoverage <= 0.0)
		{
			// Clouds only below FadeEnd: alt(t) < 1 / fadeInvWidth
			const float rel = 1.0 / fadeInvWidth - fadeCamAlt;
			if (abs(da) < 1e-6)
				tStop = rel > 0.0 ? tStop : 0.0;
			else if (da > 0.0)
				tStop = min(tStop, rel / da);
			else
				tStart = max(tStart, rel / da);
		}
		if (coverage <= 0.0)
		{
			// Clouds only above FadeStart: alt(t) > 0
			const float rel = -fadeCamAlt;
			if (abs(da) < 1e-6)
				tStop = rel < 0.0 ? tStop : 0.0;
			else if (da > 0.0)
				tStart = max(tStart, rel / da);
			else
				tStop = min(tStop, rel / da);
		}
	}
	// The march ends at the layers' end or at the nearest surface
	tEnd = min(tEnd, tStop);
	if (tStart >= tEnd)
		return float4(0.0, 0.0, 0.0, 0.0);

	// The dynamic lights this pixel's ray passes through
	const uint lightMask = (num_lasers > 0 && dynamicLightStrength > 0.0) ? DynamicLightMask(dvNeg, tEnd) : 0;

	// The samples are spread quadratically, t = tStart + len * u^2: dense near the camera (or
	// where the clouds start), where the clouds cover the most pixels, and sparse far away. len
	// ignores the surfaces, so that the samples don't crowd in front of a ship and shift as it
	// moves.
	const float len = tStop - tStart;
	const float jitter = InterleavedGradientNoise(input.pos.xy);
	const float fadeLen = max(range - rangeFadeStart, 1.0);
	// The lighting is linear: the color is given in sRGB when the scene is tonemapped
	const float3 albedo = tonemap > 0.5 ? SRGBToLinear(cloudColor) : cloudColor;
	float T = 1.0;        // The transmittance so far
	float3 L = 0.0;       // The light scattered toward the camera so far
	float tPrev = tStart;
	[loop]
	for (int i = 0; i < CLOUDS_MAX_STEPS; i++)
	{
		if (i >= (int)cloudSteps)
			break;
		const float u = (i + jitter) / cloudSteps;
		const float t = min(tStart + len * u * u, tEnd);
		const float t0 = tPrev; // The step is [t0, t]
		const float dt = t - t0;
		tPrev = t;
		if (dt > 0.0)
		{
			const float3 ofs = t * d;
			const Layer layer = LayerAt(ofs);
			const float dens = Density(ofs, layer.coverage) * saturate((range - t) / fadeLen);
			if (dens > 0.0)
			{
				// The light scattered over this step. The sun's and the ambient light are taken
				// as constant along it, so a (the step's opacity) is their exact integral. The
				// dynamic lights are integrated along the step.
				const float sigma = layer.extinction * dens;
				const float a = 1.0 - exp(-sigma * dt);
				float3 scattered = a * InScattered(ofs, d);
				if (lightMask != 0)
					scattered += sigma * DynamicLightsOverStep(lightMask, dvNeg, t0, t, sigma);
				L += T * albedo * scattered;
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
