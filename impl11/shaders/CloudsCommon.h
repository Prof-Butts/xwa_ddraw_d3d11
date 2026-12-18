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
 * (DynamicLightsOverStep()), only over the part of the ray inside each light's range and, for
 * a spotlight, its cone (DynamicLightSpans()).
 *
 * Optionally, two layers (FadeStart, FadeEnd): along an axis, the coverage and the extinction
 * blend from the lower layer's to the upper one's (LayerAt()). When one layer has no clouds, each
 * ray is clipped to the other side of the plane, so its samples aren't spent on empty space.
 *
 * The camera's position reaches the shader already wrapped into each texture's tile (baseOrigin,
 * detailOrigin, computed in double precision on the CPU), so the shader only adds small offsets.
 */

#include "CloudsCB.h"
Texture3D texBase   : register(t1); // The base shape, equalized to 0..1
Texture3D texDetail : register(t2); // The detail (Worley), 0..1
Texture2D<float> texBlueNoise : register(t3); // 64 x 64 blue noise, 0..1, tiled over the screen
#include "CloudsEmitterDefs.h"
// The cloud emitters' lights (CloudsEmittersCommon.h), when emitterLights is 1
StructuredBuffer<CloudEmitterLight> cloudEmitters : register(t4);
// The light volume (LightVolume = 1, CloudsFroxelDefs.h): the dynamic lights' and the emitters'
// light, read instead of evaluating them per step
#include "CloudsFroxelDefs.h"
Texture3D<float4> texFroxels : register(t5);     // Up to each cell column's farthest surface (a: its distance)
Texture3D<float4> texFroxelsNear : register(t6); // Up to its nearest surface (a: its distance)
// With the light volume, the cone lights are still evaluated per step: the dynamic lights' buffer
// (LightClustersDefs.h), indexed by marchCones
#include "LightClustersDefs.h"
Buffer<float4> marchLights : register(t7);
SamplerState samClamp : register(s1); // Trilinear, clamp
SamplerState samWrap : register(s0); // Trilinear, wrap

#include "WorldRayCommon.h"
#include "PBRShadingV2.h"   // SRGBToLinear(), LinearToSRGB(), ACESFitted()
#include "shading_system.h" // b4: the lasers', explosions' and light emitters' lights (LightPoint*, num_lasers)

#define CLOUDS_MAX_LIGHT_STEPS 8
// The dynamic lights' slots in the light mask: the lasers and explosions (LightPoint*) in 0..15,
// the cloud emitters in 16..31
#define CLOUD_EMITTER_SLOT MAX_CB_POINT_LIGHTS
#define CLOUD_LIGHT_SLOTS (MAX_CB_POINT_LIGHTS + CLOUD_EMITTER_LIGHTS)

// The lasers' light fades with their distance to the camera, as in ComputeDynamicLights()
// (PBRAddV2Common.h): quickly for the cockpit flash, slowly for distant lasers
#ifndef L_FADEOUT_A_0
#define L_FADEOUT_A_0 30.0
#define L_FADEOUT_A_1 50.0
#define L_FADEOUT_B_0 50.0
#define L_FADEOUT_B_1 1000.0
#endif

// A per-pixel offset (0..1) for the first sample, so the steps don't show as bands
float InterleavedGradientNoise(float2 px)
{
	return frac(52.9829189 * frac(dot(px, float2(0.06711056, 0.00583715))));
}

// The layers (FadeStart, FadeEnd): the coverage, the extinction and the fog at a point, given as
// an offset from the camera (m). The lower layer's below FadeStart, the upper one's past FadeEnd,
// and a smooth blend in between. Blending the coverage (not just the density) makes the clouds
// shrink and break up toward the upper layer, like the top of a cloud deck.
struct Layer
{
	float coverage;
	float extinction;
	float fog; // MinOpacity: the least extinction (1/m), even between the clouds
};

Layer LayerAt(float3 ofs)
{
	Layer l;
	l.coverage = coverage;
	l.extinction = extinction;
	l.fog = fogExtinction;
	if (fadeEnabled > 0.5)
	{
		const float f = smoothstep(0.0, 1.0, (fadeCamAlt + dot(ofs, fadeAxis)) * fadeInvWidth);
		l.coverage = lerp(coverage, upperCoverage, f);
		l.extinction = lerp(extinction, upperExtinction, f);
		l.fog = lerp(fogExtinction, upperFogExtinction, f);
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

#include "CloudsPhase.h" // HG(), Phase()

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
		depth += max(l.extinction * BaseDensity(p, l.coverage), l.fog) * (s - prev);
		prev = s;
	}
	return depth;
}

// The light that a sample at ofs scatters toward the camera, per unit of cloud color, for a view
// ray d
// selfShadow: false skips the shadow toward the brightest light (the fog between the clouds)
float3 InScattered(float3 ofs, float3 d, bool selfShadow)
{
	float3 light = ambientLight;
	if (numLights > 0.5)
	{
		// The brightest light, shadowed by the cloud. Two octaves: the second one is weaker,
		// reaches deeper and spreads more, like light that scattered several times.
		const float c = dot(d, lightDir[0].xyz);
		const float tau = selfShadow && lightSteps > 0.5 ? LightOpticalDepth(ofs) : 0.0;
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

// The part [lo, hi] of the view ray t * dirNeg inside a spotlight's cone: the points X where
// the direction toward the light, normalize(P - X), is within the cone around coneDir
// (dot >= coneCos, where the shading's smoothstep is 0). A cone narrower than 180 degrees is
// convex, so the ray enters and leaves it at most once. Returns false if the ray misses it.
// With W = X - P and A = -coneDir, the cone is dot(W, A) >= coneCos * |W|: the forward
// nappe of dot(W, A)^2 - coneCos^2 |W|^2 >= 0, a quadratic in t.
bool RayConeSpan(float3 P, float3 dirNeg, float3 coneDir, float coneCos, out float lo, out float hi)
{
	lo = -1e30;
	hi = 1e30;
	const float3 A = -coneDir;
	const float dA = dot(dirNeg, A), pA = dot(P, A);
	const float c2 = coneCos * coneCos;
	// f(t) = qa t^2 + 2 qb t + qc
	const float qa = dA * dA - c2 * dot(dirNeg, dirNeg);
	const float qb = c2 * dot(dirNeg, P) - dA * pA;
	const float qc = pA * pA - c2 * dot(P, P);
	const float disc = qb * qb - qa * qc;
	if (abs(qa) < 1e-6)
		return true; // The ray runs along the cone's side: keep the sphere's chord
	if (qa > 0.0)
	{
		// The ray's direction is within the cone's angle: it's inside one nappe from -inf to t1,
		// and inside the other from t2 to +inf. The forward nappe is the one it heads into.
		if (disc <= 0.0)
			return true; // Through the apex: in the cone (or on its axis) on one side of it
		const float r = sqrt(disc);
		const float t1 = (-qb - r) / qa, t2 = (-qb + r) / qa;
		if (dA > 0.0)
			lo = t2;
		else
			hi = t1;
		return true;
	}
	// The ray's direction is outside the cone's angle: it crosses a nappe over [t1, t2], if at all
	if (disc <= 0.0)
		return false;
	const float r = sqrt(disc);
	const float t1 = (-qb + r) / qa, t2 = (-qb - r) / qa; // qa < 0: t1 <= t2
	// Is that the forward nappe? (dot(W, A) > 0 at the middle)
	if ((0.5 * (t1 + t2)) * dA - pA <= 0.0)
		return false;
	lo = t1;
	hi = t2;
	return true;
}

// The part [lo, hi] of the view ray t * dirNeg inside a sphere around P, clipped to lo, hi.
// False if the ray misses it.
bool RaySphereSpan(float3 P, float3 dirNeg, float rangeSqr, inout float lo, inout float hi)
{
	const float tc = dot(P, dirNeg);      // Where the ray passes closest to the light
	const float h2 = dot(P, P) - tc * tc; // How close, squared
	if (h2 >= rangeSqr)
		return false;
	const float halfChord = sqrt(rangeSqr - h2);
	lo = max(lo, tc - halfChord);
	hi = min(hi, tc + halfChord);
	return hi > lo;
}

// The per-step path's light i: without the light volume, the shading system's (LightPoint*, the
// nearest MAX_CB_POINT_LIGHTS); with it, only the cone lights (marchCones, from the dynamic
// lights' buffer): the volume has the rest, but it can't resolve the cones' sharp edges
struct StepLight
{
	float4 posFalloff;    // xyz: metric camera space with Z negated; w: falloff (0: a laser)
	float4 colorRangeSqr; // rgb: the color; w: the range^2 (0: no limit)
	float4 dirConeCos;    // xyz: the cone's direction; w: its cosine (0: no cone)
	float  cloudStrength; // light_cloud_strength
};

uint NumStepLights()
{
	return lightVolume > 0.5 ? (uint)numMarchCones : num_lasers;
}

StepLight GetStepLight(uint i)
{
	StepLight l;
	if (lightVolume > 0.5)
	{
		const DynamicLight d = LoadDynamicLight(marchLights, marchCones[i >> 2][i & 3]);
		l.posFalloff = d.posFalloff;
		l.colorRangeSqr = d.colorRangeSqr;
		l.dirConeCos = d.dirConeCos;
		l.cloudStrength = d.extra.x;
	}
	else
	{
		l.posFalloff = LightPoint[i];
		l.colorRangeSqr = LightPointColor[i];
		l.dirConeCos = LightPointDirection[i];
		l.cloudStrength = dynamicLightCloudStrength[i >> 2][i & 3];
	}
	return l;
}

// The dynamic lights this pixel's ray passes through between tStart and tEnd, as a bit mask
// (the lasers and explosions in the bits 0..15, the cloud emitters in 16..31), and for each one
// the part [lo, hi] of the ray that its light reaches: inside its range (a sphere) and, for a
// spotlight, its cone. span is where any of them does. Computed once per pixel, so each step
// only looks at those lights, and only where they reach.
uint DynamicLightSpans(float3 dirNeg, float tStart, float tEnd, bool lasers, bool emitters,
	out float2 lightSpan[CLOUD_LIGHT_SLOTS], out float2 span)
{
	uint mask = 0;
	span = float2(1e30, -1e30);
	[unroll]
	for (int k = 0; k < CLOUD_LIGHT_SLOTS; k++)
		lightSpan[k] = 0.0;
	// The cloud emitters: point lights with a range
	if (emitters)
	{
		[loop]
		for (uint e = 0; e < CLOUD_EMITTER_LIGHTS; e++)
		{
			const float4 Pr = cloudEmitters[e].posRangeSqr;
			float lo = tStart, hi = tEnd;
			if (Pr.w <= 0.0 || !RaySphereSpan(Pr.xyz, dirNeg, Pr.w, lo, hi))
				continue;
			lightSpan[CLOUD_EMITTER_SLOT + e] = float2(lo, hi);
			span = float2(min(span.x, lo), max(span.y, hi));
			mask |= 1u << (CLOUD_EMITTER_SLOT + e);
		}
	}
	if (!lasers)
		return mask;
	const uint numLights = NumStepLights();
	[loop]
	for (uint i = 0; i < MAX_CB_POINT_LIGHTS; i++)
	{
		if (i >= numLights)
			continue;
		const StepLight l = GetStepLight(i);
		const float3 P = l.posFalloff.xyz;
		float lo = tStart, hi = tEnd;
		// Its range
		const float rangeSqr = l.colorRangeSqr.w; // 0: no limit
		if (rangeSqr > 0.0 && !RaySphereSpan(P, dirNeg, rangeSqr, lo, hi))
			continue;
		// Its cone. Wider cones (coneCos < 0) aren't convex: only their range is used.
		const float coneCos = l.dirConeCos.w;
		if (coneCos > 0.0)
		{
			float cLo, cHi;
			if (!RayConeSpan(P, dirNeg, l.dirConeCos.xyz, coneCos, cLo, cHi))
				continue;
			lo = max(lo, cLo);
			hi = min(hi, cHi);
		}
		if (hi <= lo)
			continue;
		lightSpan[i] = float2(lo, hi);
		span = float2(min(span.x, lo), max(span.y, hi));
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
// already too faint to see) and to its cone (DynamicLightSpans()). The cone, the phase and the
// transmittance are taken where the step passes closest to the light.
// The cloud emitters (the slots from CLOUD_EMITTER_SLOT on) are falloff / d^2 lights with their
// own strength (EmitterStrength, already in their color), not DynamicLightStrength.
float3 DynamicLightsOverStep(uint mask, float2 lightSpan[CLOUD_LIGHT_SLOTS], float3 dirNeg, float t0, float t1, float sigma)
{
	float3 sum = 0.0, emitted = 0.0;
	uint m = mask;
	[loop]
	while (m != 0)
	{
		const uint i = firstbitlow(m);
		m &= m - 1;
		// The part of the step that the light reaches (its range and its cone)
		const float a = max(t0, lightSpan[i].x), b = min(t1, lightSpan[i].y);
		if (b <= a)
			continue;
		if (i >= CLOUD_EMITTER_SLOT)
		{
			const CloudEmitterLight e = cloudEmitters[i - CLOUD_EMITTER_SLOT];
			const float3 Pe = e.posRangeSqr.xyz;
			const float tce = dot(Pe, dirNeg);
			// Within a meter of the light, its light stops growing (h >= 1)
			const float he = sqrt(max(dot(Pe, Pe) - tce * tce, 1.0));
			const float integralE = (atan((b - tce) / he) - atan((a - tce) / he)) / he;
			const float tme = clamp(tce, a, b);
			const float3 Le = normalize(Pe - tme * dirNeg);
			emitted += exp(-sigma * (tme - t0)) * integralE * Phase(dot(dirNeg, Le), phaseG) * e.color.rgb;
			continue;
		}
		const StepLight l = GetStepLight(i);
		const float3 P = l.posFalloff.xyz;
		const float tc = dot(P, dirNeg);
		const float h2 = max(dot(P, P) - tc * tc, 0.0);

		const float falloff = l.posFalloff.w;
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
		const float coneCos = l.dirConeCos.w;
		if (coneCos != 0.0)
			cone = smoothstep(coneCos, 1.0, max(dot(L, l.dirConeCos.xyz), 0.0));
		// light_cloud_strength: the material's own scale for the clouds
		sum += exp(-sigma * (tm - t0)) * integral * cone * l.cloudStrength * Phase(dot(dirNeg, L), phaseG) * l.colorRangeSqr.rgb;
	}
	return laser_light_intensity * dynamicLightStrength * sum + emitted;
}

#define CLOUDS_MAX_STEPS 128

struct CloudsOutput
{
	float4 color : SV_TARGET0; // Premultiplied color, alpha = coverage
	// For the temporal filter, in m: x = the cloud's depth along the ray (where its light comes
	// from), y = where the march stopped (the nearest surface, or the range)
	float2 depth : SV_TARGET1;
};

CloudsOutput NoClouds(float surface)
{
	CloudsOutput o;
	o.color = 0.0;
	o.depth = surface;
	return o;
}

CloudsOutput main(PixelShaderInput input)
{
#ifdef INSTANCED_RENDERING
	const uint viewId = input.viewId;
#else
	const uint viewId = 0;
#endif
	// This texel's screen pixel (the march may run at a lower resolution)
	const int2 px = MarchPixel(int2(input.pos.xy));
	const float2 fpx = px + 0.5;
	if (OutsideSceneViewport(fpx))
		return NoClouds(range);
	// The view ray in the camera's axes and in the world's
	const float3 dv = ViewRay(fpx, viewId);
	const float3 d = float3(dot(viewToWorld[0].xyz, dv), dot(viewToWorld[1].xyz, dv), dot(viewToWorld[2].xyz, dv));
	// The dynamic lights' coordinates: the camera's axes with Z negated
	const float3 dvNeg = float3(dv.xy, -dv.z);

	// The nearest surface along this pixel ends the march
	float tEnd = SurfaceDistance(px, viewId);
	const float tSurface = tEnd;

	// The layers: when one of them is empty (coverage 0), only the part of the ray on the other
	// side of the plane can have clouds. The samples are spread over that part [tStart, tStop],
	// and the pixel is skipped when there's none (above a cloud deck, looking up).
	float tStart = 0.0, tStop = range;
	if (fadeEnabled > 0.5)
	{
		const float da = dot(d, fadeAxis); // How fast the altitude changes along the ray
		// Altitudes relative to FadeStart: alt(t) = fadeCamAlt + t * da. The lower layer ends at
		// 0 (FadeStart) and the upper one starts at 1 / fadeInvWidth (FadeEnd).
		if (upperCoverage <= 0.0 && upperFogExtinction <= 0.0)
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
		if (coverage <= 0.0 && fogExtinction <= 0.0)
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
		return NoClouds(tSurface);

	// The dynamic lights this pixel's ray passes through, and where they reach along it
	float2 lightSpan[CLOUD_LIGHT_SLOTS];
	float2 lightsSpan = float2(1e30, -1e30);
	const bool bLightVolume = lightVolume > 0.5;
	// (With the light volume, only the cone lights: NumStepLights())
	const uint lightMask = DynamicLightSpans(dvNeg, tStart, tEnd,
		NumStepLights() > 0 && dynamicLightStrength > 0.0,
		!bLightVolume && emitterLights > 0.5, lightSpan, lightsSpan);
	// The light volume: this pixel's position in it (u, v), and its eye's slices
	const float2 froxelSceneMin = vrMode > 0.5 ? float2(0.0, 0.0) : viewport.xy;
	const float2 froxelSceneSize = vrMode > 0.5 ? fullSize : viewport.zw;
	const float2 froxelUV = (fpx - froxelSceneMin) / froxelSceneSize;
	const float froxelEyes = vrMode > 0.5 ? 2.0 : 1.0;
	// The volumes' blend for this pixel: 0 on the nearest surface of its patch of the screen (no
	// light from behind it), 1 on the farthest or on the background (CloudsFroxels.hlsl). Their
	// alphas hold the surfaces' distances, the same in all of a column's slices.
	float froxelFar = 1.0;
	if (bLightVolume)
	{
		const float3 uvw = float3(froxelUV, (viewId + 0.5) / froxelEyes);
		const float nearest = texFroxelsNear.SampleLevel(samClamp, uvw, 0).a;
		const float farthest = texFroxels.SampleLevel(samClamp, uvw, 0).a;
		froxelFar = saturate((tSurface - nearest) / max(farthest - nearest, 1.0));
	}

	// The samples are spread quadratically, t = tStart + len * u^2: dense near the camera (or
	// where the clouds start), where the clouds cover the most pixels, and sparse far away. len
	// ignores the surfaces, so that the samples don't crowd in front of a ship and shift as it
	// moves.
	const float len = tStop - tStart;
	// The first sample's offset along the ray, per pixel. Blue noise spreads it evenly with no
	// clumps, so the leftover noise is as fine-grained as it can be.
	// With the temporal filter, the offsets move by the golden ratio every frame (frameJitter),
	// so the frames sample different points along the ray and their average converges.
	const float jitter = frac((blueNoise > 0.5 ? texBlueNoise.Load(int3(int2(input.pos.xy) & 63, 0)) :
		InterleavedGradientNoise(input.pos.xy)) + frameJitter);
	const float fadeLen = max(range - rangeFadeStart, 1.0);
	// The lighting is linear: the color is given in sRGB when the scene is tonemapped
	const float3 albedo = tonemap > 0.5 ? SRGBToLinear(cloudColor) : cloudColor;
	float T = 1.0;        // The transmittance so far
	float3 L = 0.0;       // The light scattered toward the camera so far
	float tPrev = tStart;
	float depthW = 0.0, depthSum = 0.0; // The cloud's depth: t weighted by each step's contribution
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
			// The cloud's extinction, and at least the fog's (MinOpacity), fading out before the range
			const float cloudSigma = layer.extinction * Density(ofs, layer.coverage);
			const float sigma = max(cloudSigma, layer.fog) * saturate((range - t) / fadeLen);
			if (sigma > 0.0)
			{
				// The light scattered over this step. The sun's and the ambient light are taken
				// as constant along it, so a (the step's opacity) is their exact integral. The
				// dynamic lights are integrated along the step. The fog between the clouds skips
				// the shadow toward the sun (its cost).
				const float a = 1.0 - exp(-sigma * dt);
				float3 scattered = a * InScattered(ofs, d, cloudSigma > 0.0);
				// Only the steps where some dynamic light reaches
				if (lightMask != 0 && t > lightsSpan.x && t0 < lightsSpan.y)
					scattered += sigma * DynamicLightsOverStep(lightMask, lightSpan, dvNeg, t0, t, sigma);
				// The light volume: the dynamic lights' light at this sample, constant over the
				// step like the sun's
				if (bLightVolume)
				{
					const float s = clamp(FroxelSliceCoord(t, range), 0.5, FROXELS_Z - 0.5);
					const float w = (viewId * FROXELS_Z + s) / (FROXELS_Z * froxelEyes);
					const float3 uvw = float3(froxelUV, w);
					float3 lv = 0.0;
					if (froxelFar > 0.0)
						lv += froxelFar * texFroxels.SampleLevel(samClamp, uvw, 0).rgb;
					if (froxelFar < 1.0)
						lv += (1.0 - froxelFar) * texFroxelsNear.SampleLevel(samClamp, uvw, 0).rgb;
					scattered += a * lv;
				}
				L += T * albedo * scattered;
				depthW += T * a;
				depthSum += T * a * t;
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
	CloudsOutput o;
	o.color = result;
	o.depth = float2(depthW > 1e-4 ? depthSum / depthW : tSurface, tSurface);
	return o;
}
