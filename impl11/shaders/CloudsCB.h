/*
 * The volumetric clouds' constant buffer (CloudsCBuffer in EffectsCommon.h), the positions (t0)
 * and the full-screen passes' input, shared by the march (CloudsCommon.h) and the upscale
 * (CloudsUpsampleCommon.h). Licensed under the MIT license. See LICENSE.txt
 */

#ifdef INSTANCED_RENDERING
Texture2DArray texPos : register(t0); // The positions (metric camera space, Y+ up, Z+ forward)
#define POS_LOAD(p) texPos.Load(int4(p, viewId, 0))
#else
Texture2D texPos : register(t0);
#define POS_LOAD(p) texPos.Load(int3(p, 0))
#endif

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
	// The march (CloudsCommon.h) runs at 1 / marchScale of the resolution, each texel q for the
	// screen pixel q * marchScale + marchOffset; the upscale (CloudsUpsampleCommon.h) brings it back
	float  marchScale;     // 1: full resolution, 2: half, 4: quarter
	float2 marchOffset;    // Pixels, 0..marchScale - 1
	float  blueNoise;      // 1: the samples' per-pixel offset comes from the blue noise (CloudsCommon.h)
	// 592 bytes
	// The temporal filter (CloudsTemporalCommon.h): the previous frame's camera and projection
	matrix prevProjEye[2]; // VR: the eyes' projections (eye space, Z- forward -> clip space)
	// 720 bytes
	float4 reprojView[3];  // Rows: this frame's camera axes -> the previous frame's (xyz), and the translation (w, m)
	// 768 bytes
	float4 prevProj;       // Flat mode: the previous frame's proj, vpScale and viewport
	float4 prevVpScale;
	float4 prevViewport;
	// 816 bytes
	float  frameJitter;    // 0..1: added to the samples' per-pixel offsets, different every frame
	float  historyWeight;  // How much of the history the temporal filter keeps (0: none)
	float  historyValid;   // 1: the history holds the previous frame
	float  temporalUnused;
	// 832 bytes
	// The cloud emitters (CloudsEmitterTreeDefs.h): only with the light volume
	float  emitterLights;   // 1: the emitters light the clouds (through the light volume)
	float  emitterStrength; // EmitterStrength, with the built-in scale
	float  lightVolume;     // LightVolume: 1: the dynamic lights come from the light volume (CloudsFroxelDefs.h)
	float  numDynamicLights; // The lights in the light clusters' buffer (LightClustersDefs.h)
	// 848 bytes
	float  fogExtinction;      // MinOpacity: the least extinction anywhere (1/m), the lower layer's
	float  upperFogExtinction; // UpperMinOpacity: the upper layer's
	float  emitterTreeTop;     // The emitters' hierarchy (CloudsEmitterTreeDefs.h): its top level (a single texel)
	float  emitterTreeOn;      // 1: the light volume takes the emitters from the hierarchy, not the 16 tiles' lights
	// 864 bytes
	// With the light volume, the march still evaluates the cone lights per step (the volume can't
	// resolve their sharp edges near the ships): their indices in the dynamic lights' buffer
	// (LightClustersDefs.h), nearest first, 4 per uint4, and how many
	uint4  marchCones[4];
	// 928 bytes
	float  numMarchCones;
	float3 marchConesUnused;
	// 944 bytes
	// Evolve (Clouds.cpp): the coverage goes up or down by the base noise sampled twice at a large
	// scale, each copy sliding slowly in its own direction. 0: off.
	float3 evolveOrigin1;  // The camera's position in the field's first copy (0..1)
	float  evolveInvTile;  // 1 / the field's tile size (1/m)
	// 960 bytes
	float3 evolveOrigin2;  // ...and in the second copy
	float  evolve;         // How much the coverage goes up or down
	// 976 bytes
};

struct PixelShaderInput
{
	float4 pos    : SV_POSITION;
	float2 uv     : TEXCOORD;
#ifdef INSTANCED_RENDERING
	uint   viewId : SV_RenderTargetArrayIndex;
#endif
};

// The screen pixel that the march's texel q stands for
int2 MarchPixel(int2 q)
{
	return min(q * (int)marchScale + int2(marchOffset), int2(fullSize) - 1);
}

// How far the clouds go along a pixel's ray: to the nearest surface, or to the clouds' range.
// The background is cleared to (0, 0, 32000, 0) (Direct3DDevice.cpp), and the surfaces write
// their coverage in w.
float SurfaceDistance(int2 px, uint viewId)
{
	const float4 Pw = POS_LOAD(px);
	if (Pw.w > 0.0 && Pw.z > 0.0 && Pw.z < 31999.0)
		return min(length(Pw.xyz), range);
	return range;
}
