#pragma once

#include "Matrices.h"
#include "../shaders/material_defs.h"
#include "../shaders/shader_common.h"
#include "common.h"


#ifndef EFFECTS_CONST
#define EFFECTS_CONST
const int MAX_TEXTURE_NAME = 128;
const float PI = 3.141593f;
const float DEG2RAD = PI / 180.0f;
const float RAD2DEG = 180.0f / PI;
#endif

// General types and globals

class Direct3DTexture;

struct uvfloat4 {
	float x0, y0, x1, y1;
};

struct float3 {
	float x, y, z;

	float3()
	{
		x = y = z = 0.0f;
	}

	float3(float x, float y, float z)
	{
		this->x = x;
		this->y = y;
		this->z = z;
	}

	float3(const float data[4])
	{
		x = data[0];
		y = data[1];
		z = data[2];
	}

	float3(const Vector4 &P)
	{
		this->x = P[0];
		this->y = P[1];
		this->z = P[2];
	}

	float3(const Vector3& P)
	{
		this->x = P[0];
		this->y = P[1];
		this->z = P[2];
	}

	float3 xyz()
	{
		return float3(x, y, z);
	}

	inline float& operator[] (uint32_t index) { return (&x)[index]; }

	inline float3 operator+(const float3& rhs)
	{
		return float3(this->x + rhs.x, this->y + rhs.y, this->z + rhs.z);
	}

	inline float3 operator-(const float3& rhs)
	{
		return float3(this->x - rhs.x, this->y - rhs.y, this->z - rhs.z);
	}

	inline float3 operator*(const float3& rhs)
	{
		return float3(this->x * rhs.x, this->y * rhs.y, this->z * rhs.z);
	}

	inline float3& operator*=(const float rhs)
	{
		this->x *= rhs;
		this->y *= rhs;
		this->z *= rhs;

		return *this;
	}
};

inline float3 operator*(const float s, const float3& rhs)
{
	return float3(s * rhs.x, s * rhs.y, s * rhs.z);
}

inline float3 operator/(const float s, const float3& rhs)
{
	return float3(s / rhs.x, s / rhs.y, s / rhs.z);
}

struct float4 {
	float x, y, z, w;

	inline float& operator[] (uint32_t index) { return (&x)[index]; }

	float4()
	{
		x = y = z = w = 0.0f;
	}

	float4(float x, float y, float z)
	{
		this->x = x;
		this->y = y;
		this->z = z;
		this->w = 1.0f;
	}

	float4(float x, float y, float z, float w)
	{
		this->x = x;
		this->y = y;
		this->z = z;
		this->w = w;
	}

	float4(float3 P, float w)
	{
		this->x = P.x;
		this->y = P.y;
		this->z = P.z;
		this->w = w;
	}

	float4(uvfloat4 P)
	{
		x = P.x0;
		y = P.y0;
		z = P.x1;
		w = P.y1;
	}
};

struct float2 {
	float x, y;

	float2()
	{
	}

	float2(float x, float y)
	{
		this->x = x;
		this->y = y;
	}

	float2(float* P)
	{
		this->x = P[0];
		this->y = P[1];
	}

	float2(Vector4 P)
	{
		this->x = P.x;
		this->y = P.y;
	}

	inline float& operator[] (uint32_t index) { return (&x)[index]; }
};

// Holds the current 3D reconstruction constants, register b6
typedef struct MetricReconstructionCBStruct {
	float mr_aspect_ratio;   // Same as sm_aspect_ratio (g_fCurInGameAspectRatio), remove sm_* later
	float mr_FOVscale;       // Same as sm_FOVscale NOT the same as g_ShadertoyBuffer.FOVscale
	float mr_y_center;       // Same as sm_y_center NOT the same as g_ShadertoyBuffer.y_center
	float mr_z_metric_mult;  // Probably NOT the same as sm_z_factor

	float mr_cur_metric_scale, mr_shadow_OBJ_scale, mr_screen_aspect_ratio, mr_debug_value;

	//float mr_vr_aspect_ratio_comp[2]; // This is used with shaders that work with the postproc vertexbuf, like the reticle shader
	float mr_vr_aspect_ratio, mr_unused0;
	float mv_vr_vertexbuf_aspect_ratio_comp[2]; // This is used to render the HUD
} MetricReconstructionCB;

typedef struct BloomConfigStruct {
	float fSaturationStrength, fCockpitStrength, fEngineGlowStrength, fSparksStrength;
	float fLightMapsStrength, fLasersStrength, fHyperStreakStrength, fHyperTunnelStrength;
	float fTurboLasersStrength, fLensFlareStrength, fExplosionsStrength, fSunsStrength;
	float fCockpitSparksStrength, fMissileStrength, fSkydomeLightStrength, fBracketStrength;
	float fHitEffectsStrength;
	float uvStepSize1, uvStepSize2;
	int iNumPasses;
} BloomConfig;

// Must match MAX_BLOOM_PASSES and MAX_BLOOM_LEVELS in shaders/bloom/BloomCBuffer.h
#define MAX_BLOOM_LEVELS 9

typedef struct BloomPixelShaderCBStruct {
	float pixelSizeX, pixelSizeY, general_bloom_strength, amplifyFactor;
	// 16 bytes
	float bloomStrength, uvStepSize, saturationStrength;
	int unused1;
	// 32 bytes
	int unused2;
	float unused3, depth_weight;
	int debug;
	// 48 bytes
	// The fields below are only used by the bloom shaders. Other shaders share the fields
	// above, so new bloom fields must be added at the end.
	// Blur passes: the input is sampled at clamp(input.uv * uvScale, uvMin, uvMax)
	float uvScaleX, uvScaleY, uvMinX, uvMinY;
	// 64 bytes
	float uvMaxX, uvMaxY;
	int numLevels; // Combine pass: number of bloom levels
	float unused4;
	// 80 bytes
	// Combine pass, one entry per bloom level: xy = UV scale, zw = minimum UV
	float levelUV[MAX_BLOOM_LEVELS][4];
	// 224 bytes
	// Combine pass: strength of each bloom level, packed 4 per float4
	float levelStrength[12];
	// 272 bytes
} BloomPixelShaderCBuffer;

struct SSAOPixelShaderCBuffer {
	float screenSizeX, screenSizeY, indirect_intensity, bias;
	// 16 bytes
	float intensity, near_sample_radius, black_level;
	int samples;
	// 32 bytes
	int z_division;
	float bentNormalInit, max_dist, power;
	// 48 bytes
	int debug;
	float moire_offset, amplifyFactor;
	int fn_enable;
	// 64 bytes
	float fn_max_xymult, cubeMapSpecInt, fn_sharpness, cubeMapAmbientInt;
	// 80 bytes
	float far_sample_radius, cubeMapAmbientMin, cubeMapMipLevel, amplifyFactor2;
	// 96 bytes
	float x0, y0, x1, y1; // Viewport limits in uv space
	// 112 bytes
	float enable_dist_fade, ssaops_unused1, ssaops_unused2, shadow_epsilon;
	// 128 bytes
	float ssaops_unused3, shadow_step_size, shadow_steps, aspect_ratio;
	// 144 bytes
	float vpScale[4];
	// 160 bytes
	int cubeMappingEnabled;
	float shadow_k, Bz_mult, moire_scale;
	// 176 bytes
};

struct ShadertoyCBuffer {
	// twirl: renamed to ExplosionScale in ExplosionShader.hlsl
	float iTime, twirl, bloom_strength, srand;
	// 16 bytes
	float iResolution[2];
	// 0: Non-VR, 1: DirectSBS, 2: SteamVR, 3: Render DefaultStarfield.dds (used in ExternalHUD.ps)
	// Set to 1 when the Hyperspace Effect is in the HS_POST_HYPER_EXIT_ST state
	// Used in the SunShader too.
	int VRmode;
	float y_center;
	// 32 bytes
	float x0, y0, x1, y1; // Limits in uv-coords of the viewport
	// 48 bytes
	Matrix4 viewMat; // The view rotation matrix
	// 4*4 = 16 elements, 16 * 4 = 64 bytes
	// 48 + 64 = 112 bytes
	// Style: Enables the flare when jumping into hyperspace and other details
	// 0: Standard (no flare)
	// 1: Flare (Disney style)
	// 2: Interdiction
	// Renamed to ExplosionBlendMode in ExplosionShader
	int Style;
	int hyperspace_phase; // 1 = HYPER_ENTRY, 2 = HYPER_TUNNEL, 3 = HYPER_EXIT, 4 = POST_HYPER_EXIT (same as HypespacePhaseEnum)
	// tunnel_speed: renamed to ExplosionTime in ExplosionShader.hlsl
	float tunnel_speed, FOVscale;
	// 128 bytes
	int SunFlareCount;
	float flare_intensity;
	float preserveAspectRatioComp[2]; // Used to compensate for the distortion introduced when PreserveAspectRatio = 0 in DDraw.cfg
	// 144 bytes
	//float SunX, SunY, SunZ, flare_intensity;
	float4 SunCoords[MAX_SUN_FLARES];
	// 208 bytes
	float4 SunColor[MAX_SUN_FLARES];
	// 272 bytes
	Matrix4 secondMat;
	// 336 bytes
	// The sun flare's size (FlareSize in the mission's [SkyBoxes]): its horizontal flare and its
	// bokeh. 1: normal, 0.5: half the size.
	float flare_size;
	float st_unused[3];
	// 352 bytes
};

typedef struct OPTMeshTransformCBufferStruct {
	Matrix4 MeshTransform;
	// 64 bytes
} OPTMeshTransformCBuffer;

// Let's make this Constant Buffer the same size as the ShadertoyCBuffer
// so that we can reuse the same CB slot -- after all, we can't manipulate
// anything while travelling through hyperspace anyway...
struct LaserPointerCBuffer {
	int TriggerState[2]; // 0 = Not pressed, 1 = Pressed
	float iResolution[2];
	// 16 bytes
	float x0, y0, x1, y1; // Limits in uv-coords of the viewport
	// 32 bytes
	int bContOrigin[2], bHoveringOnActiveElem[2];
	// 48 bytes
	float4 contOrigin[2][2];
	// 112 bytes
	float4 intersection[2][2];
	// 176 bytes
	float uv[2][2];
	// 192 bytes
	int bDebugMode, unused0;
	float cursor_radius[2];
	// 208 bytes
	float inters_radius[2];
	int bDisplayLine[2];
	// 224 bytes
	int bIntersection[2];
	float lp_aspect_ratio[2];
	// 240 bytes
	float2 v0L, v1L; // DEBUG
	// 256 bytes
	float2 v2L, v0R;
	// 272 bytes
	float2 v1R, v2R;
	// 288 bytes
};

/* 3D Constant Buffers */
struct VertexShaderCBuffer {
	float viewportScale[4];
	// 16 bytes
	float s_V0x08B94CC;
	float s_V0x05B46B4;
	float s_V0x05B46B4_Offset;
	bool  bIsMapIcon;
	// 32 bytes
	float4 ProjectionParameters;
	// 48 bytes
	float aspect_ratio;
	uint32_t apply_uv_comp;
	float z_override, sz_override;
	// 64 bytes
	float mult_z_override, bPreventTransform, bFullTransform, scale_override;
	// 80 bytes
	bool useTechRoomAspectRatio;
	float techRoomAspectRatio, vsunused_0, vsunused_1;
	// 96 bytes
};

typedef struct VertexShaderMatrixCBStruct {
	Matrix4 projEye[2];
	Matrix4 viewMat;
	Matrix4 fullViewMat;
	// 256 bytes
	float Znear, Zfar, DeltaX, DeltaY;
	// 272 bytes
} VertexShaderMatrixCB;

typedef struct PSShadingSystemCBStruct {
	float3 MainLight;
	uint32_t LightCount;
	// 16 bytes
	float4 MainColor;
	// 32 bytes
	float4 LightVector[MAX_XWA_LIGHTS];
	// 32+128 = 160 bytes
	float4 LightColor[MAX_XWA_LIGHTS];
	// 160+128 = 288 bytes
	float spec_intensity, glossiness, spec_bloom_intensity, bloom_glossiness_mult;
	// 304 bytes
	float saturation_boost, lightness_boost, ssdo_enabled;
	uint32_t ss_debug;
	// 320 bytes
	float sso_disable, sqr_attenuation, laser_light_intensity;
	uint32_t num_lasers;
	// 336 bytes
	float4 LightPoint[MAX_CB_POINT_LIGHTS];
	// 16 * 16 = 256
	// 592 bytes
	float4 LightPointColor[MAX_CB_POINT_LIGHTS];
	// 16 * 16 = 256
	// 848 bytes
	float4 LightPointDirection[MAX_CB_POINT_LIGHTS];
	// 16 * 16 = 256
	// 1104 bytes
	float ambient, headlights_angle_cos, HDR_white_point;
	uint32_t HDREnabled;
	// 1120 bytes
	// Read by the Deferred and PBR shading. SetLights() fills them with the settings of the
	// active mode: exposure, ambient_color and min_albedo, or their pbr_* versions.
	float exposure_mult;         // Overall brightness
	float ambient_tint[3];       // Multiplies the ambient light
	// 1136 bytes
	float albedo_floor;          // The albedo of black areas: dark colors are lifted to this
	// Color grading, only used when ssao_type = PBR_GI (pbr_grade_*). Neutral: all 1.
	float grade_contrast;        // Contrast around mid-gray, on the final colors
	float grade_saturation;      // 0 = gray, 1 = unchanged
	float gtao_enabled;          // 1 when the GTAO buffer (bent normal + AO) is bound to t1
	// 1152 bytes
	float grade_shadows[3];      // Tint for the dark tones; it changes the color, not the brightness
	float gtao_scale;            // 1: GTAO at full resolution, 2: at half resolution
	// 1168 bytes
	float grade_highlights[3];   // Tint for the bright tones
	float gtao_coarse_enabled;   // 1 when the coarse GTAO buffer is bound to t8
	// 1184 bytes
	float gtao_debug;            // pbr_gtao_debug: 0 off, 1 fine AO, 2 coarse AO, 3 both, 4 bent normal
	float gtao_multibounce;      // Multi-bounce AO strength (pbr_gtao_multibounce), 0 when it's off
	float gtao_light_occlusion;  // GTAO occlusion of the laser/dynamic lights (pbr_gtao_light_occlusion)
	float rt_debug;           // TEMPORARY (Ctrl+Alt+T): 1 shows the RT shadow mask's heat map
	// 1200 bytes
	float env_ambient_mult;      // pbr_cubemap_ambient: multiplies the cubemap's ambient light (AmbientInt)
	float env_specular_mult;     // pbr_cubemap_specular: multiplies the cubemap's reflections (Specular)
	float env_debug;             // pbr_cubemap_debug: 0 off, 1 reflected sky, 2 reflections, 3 ambient
	float env_sh_valid;          // 1 when env_sh holds the cubemap's irradiance
	// 1216 bytes
	// The cubemap's irradiance as 9 spherical-harmonic coefficients (rgb, linear), already
	// convolved with the cosine lobe and divided by PI. See ComputeCubeMapSH().
	float env_sh[9][4];
	// 1360 bytes
	float env_prefilter;         // 1: the reflections use the prefiltered cubemap (t22, pbr_cubemap_prefilter)
	float gtao_cone_spec_occlusion; // 1: cone-based specular occlusion (pbr_gtao_specular_occlusion)
	float gi_enabled;            // 1: the indirect light is on (pbr_gi_enabled); the bounce light is bound to t9
	float gi_debug;              // pbr_gi_debug: 0 off, 1 the bounce light, 2 the raw indirect light, 3 the filtered one, 4 its contribution
	// 1376 bytes
	float gi_intensity;          // pbr_gi_intensity: multiplies the indirect light
	float gi_emitter_boost;      // pbr_gi_emitter_boost: multiplies the light of the emitters in the bounce light
	float gi_emitters;           // 1: the emitters have their own light buffer and gather (pbr_gi_emitters, t12-t13)
	float gi_emitter_scale;      // The emitter light's resolution, 1 / scale (pbr_gi_emitter_scale)
	// 1392 bytes
	float gi_albedo;          // pbr_gi_albedo: how much the albedo tints the indirect light (1: physically correct, 0: none)
	float gi_metallicity;     // pbr_gi_metallicity: how much the metallicity removes it (1: physically correct, 0: none)
	float gi_filtered_shadow;  // pbr_gi_filtered_shadows: 1, the bounce light reads the filtered RT shadow mask (t24)
	float gi_lava_intensity;  // pbr_gi_lava_intensity: multiplies the lava's light as an emitter (LAVA_EMITTER_MASK)
	// 1408 bytes
	float cluster_scene_rect[4]; // The light clusters' scene: xy its top-left, zw its size (pixels; LightClustersDefs.h)
	// 1424 bytes
	float clustered_lights;      // 1: the dynamic lights come from the light clusters (t26, t27), not LightPoint* (pbr_clustered_lights)
	float geom_normals;          // 1: the geometric normals are bound (t28 in the lighting pass, GeomNormal.h; pbr_geometric_normals)
	float geom_normal_terminator; // pbr_normal_map_terminator: see NormalMappedNdotL() (PBRAddV2Common.h)
	float geom_normal_unused;
	// 1440 bytes
} PSShadingSystemCB;

// The settings of the GTAO passes (ssao_type = PBR_GI). See GTAOCBuffer.h.
typedef struct GTAOCBufferStruct {
	float buffer_size[2];        // Size of the full-resolution buffers, in pixels
	float radius;                // Meters
	float intensity;             // Power applied to the visibility
	// 16 bytes
	float min_radius_px, max_radius_px;
	uint32_t slices, steps;
	// 32 bytes
	float falloff;               // Fraction of the radius where the occluders fade out
	float denoise_depth;         // Relative depth difference the denoise filter tolerates
	float scale;                 // 1: full resolution, 2: half resolution
	float angle_bias;            // Radians: occluders this close to the tangent plane are ignored
	// 48 bytes
	float height_bias;           // In 16-bit position steps: bumps this tall are ignored
	float gi_thickness;          // Indirect light: assumed thickness of the surfaces, in meters
	float bounce_scale;          // Indirect light: the bounce light's resolution, 1 / scale
	float thickness;             // Bitmask AO: assumed thickness of the occluders, in meters
	// 64 bytes
	float blur_dir[2];           // Indirect light's wider filter: (1, 0) or (0, 1)
	float blur_radius;           // Its radius, in pixels of its buffer (pbr_gi_blur_radius)
	float gi_presence;           // Indirect light: 1 skips the pixels with no light nearby (the emitters' gather)
	// 80 bytes
	float mips;                  // 1 reads the distant samples from _giGeomMipsBuf (pbr_gtao_mips, pbr_gi_emitter_mips)
	float mip_offset;            // Samples closer than 2^offset pixels (at half resolution) read the full resolution
	float geom_level;            // Denoise and GI filters: the level of _giGeomMipsBuf at their resolution; -1: none
	float light_mips;            // Indirect light: 1 when the gathered light has mips (the emitters')
	// 96 bytes
	float noise_offset;          // Added to the gather's 4x4 noise pattern (0..15): changes every frame with the temporal filter
	float unusedG[3];
	// 112 bytes
} GTAOCBuffer;

// The indirect light's temporal filter (GITemporalCommon.h, register b13; GIMotion.h)
typedef struct GITemporalCBufferStruct {
	float attachedRow[3][4];   // The candidate motions: P_prev = (dot(row[i], float4(P, 1)))
	float worldRow[3][4];
	// 96 bytes
	float attachedSphere[4];   // The attached object's center (metric camera space) and radius; radius <= 0: none
	// 112 bytes
	float worldValid;
	float historyValid;
	float giScale;
	float debugMode;
	// 128 bytes
	float fullSize[2];
	float histSize[2];
	// 144 bytes
	float depthTolerance;
	float vrMode;
	float temporalWeight;      // How much of the history is kept (pbr_gi_temporal_weight)
	float accumulate;          // 1: blend with the history (pbr_gi_temporal); 0: pass the light through
	// 160 bytes
	float prevProj[4];         // Flat mode: projectionValue1, projectionDeltaX, projectionDeltaY
	float prevViewportScale[4];
	float curProj[4];
	float curViewportScale[4];
	// 224 bytes
	float prevViewport[4];     // The scene's viewport: TopLeftX, TopLeftY, Width, Height (pixels)
	float curViewport[4];
	// 256 bytes
	float prevProjView[2][16]; // VR: projEyeMatrix[eye] * view matrix (Matrix4 layout)
	float curProjView[2][16];
	// 512 bytes
} GITemporalCBuffer;

// TEMPORARY (fog, step 2): the world-anchored test grid (FogGridCommon.h). It shares register
// b13 with GITemporalCBuffer: each pass binds its own buffer before drawing.
typedef struct FogGridCBufferStruct {
	float invProjEye[2][16];   // VR: inverse(projEyeMatrix[eye]) (Matrix4 layout)
	// 128 bytes
	float viewToWorld[3][4];   // Rows: the camera's axes (X right, Y up, Z forward) -> XWA's world axes
	// 176 bytes
	float proj[4];             // Flat mode: projectionValue1, projectionDeltaX, projectionDeltaY
	float viewportScale[4];
	float viewport[4];         // The scene's viewport: TopLeftX, TopLeftY, Width, Height (pixels)
	// 224 bytes
	float camOfs[3];           // The camera's world position modulo gridSpacing (m)
	float gridSpacing;
	// 240 bytes
	float fullSize[2];
	float vrMode;
	float lineWidth;           // radians
	// 256 bytes
	float maxDist;
	float unused[3];
	// 272 bytes
} FogGridCBuffer;

// Volumetric clouds (CloudsCommon.h, Clouds.cpp). It shares register b13 with GITemporalCBuffer
// and FogGridCBuffer: each pass binds its own buffer before drawing. The first fields are the
// view ray's (WorldRayCommon.h), filled by FillWorldRayCB().
// The dynamic lights (lasers, explosions, light-emitting materials) that SetLights() keeps each
// frame: all of them go to the light clusters (LightClustersDefs.h), the first (the nearest)
// MAX_CB_POINT_LIGHTS to the shading system's constant buffer
#define MAX_DYNAMIC_LIGHTS 256

// DynamicLight in LightClustersDefs.h
typedef struct DynamicLightGPUStruct {
	float posFalloff[4];    // xyz: metric camera space with Z negated (like LightPoint); w: falloff (0: a laser)
	float colorRangeSqr[4]; // rgb: the color; w: the range^2 (0: no limit)
	float dirConeCos[4];    // xyz: the cone's direction; w: its cosine (0: no cone)
	float extra[4];         // x: light_cloud_strength
} DynamicLightGPU;

// LightClustersCB.h. The first fields are the view ray's (WorldRayCommon.h), filled by FillWorldRayCB().
typedef struct LightClustersCBufferStruct {
	float invProjEye[2][16];
	// 128 bytes
	float viewToWorld[3][4];
	// 176 bytes
	float proj[4];
	float viewportScale[4];
	float viewport[4];
	// 224 bytes
	float fullSize[2];
	float vrMode;
	float numDynamicLights;
	// 240 bytes
	float clusterUnused[4];
	// 256 bytes
} LightClustersCBuffer;

typedef struct CloudsCBufferStruct {
	float invProjEye[2][16];   // VR: inverse(projEyeMatrix[eye]) (Matrix4 layout)
	// 128 bytes
	float viewToWorld[3][4];   // Rows: the camera's axes (X right, Y up, Z forward) -> XWA's world axes
	// 176 bytes
	float proj[4];             // Flat mode: projectionValue1, projectionDeltaX, projectionDeltaY
	float viewportScale[4];
	float viewport[4];         // The scene's viewport: TopLeftX, TopLeftY, Width, Height (pixels)
	// 224 bytes
	float fullSize[2];
	float vrMode;
	float cloudSteps;          // The number of samples along the ray
	// 240 bytes
	float baseOrigin[3];       // The camera's position in the base texture's tile (0..1)
	float baseInvTile;         // 1 / the base texture's tile size (1/m)
	// 256 bytes
	float detailOrigin[3];
	float detailInvTile;
	// 272 bytes
	float cloudColor[3];       // The cloud's color (albedo)
	float coverage;
	// 288 bytes
	float softness;
	float detail;
	float extinction;          // 1/m at full density
	float range;               // m
	// 304 bytes
	float rangeFadeStart;      // m
	float reticleInScene;      // Flat mode: 1 if the lighting pass blended the reticle into the scene
	float lightSteps;          // Samples toward the brightest light, for its shadow (0: no shadow)
	float lightDist;           // m: how far those samples reach
	// 320 bytes
	float ambientLight[3];     // The fill light
	float phaseG;              // The forward lobe's Henyey-Greenstein g
	// 336 bytes
	float numLights;           // The lights below, the brightest first
	float tonemap;             // 1: the scene is already tonemapped (the new PBR shading)
	float exposure;            // Its exposure (exposure_mult)
	float dynamicLightStrength; // Scales the lasers', explosions' and light emitters' light (0: off)
	// 352 bytes
	float lightDir[4][4];      // xyz: toward the light, in XWA's world axes
	float lightColor[4][4];    // rgb: the light's color * LightStrength
	// 480 bytes
	float dynamicLightCloudStrength[MAX_CB_POINT_LIGHTS]; // Per dynamic light (LightPoint*): light_cloud_strength
	// 544 bytes
	float fadeAxis[3];         // The layers' "up" (FadeAxis), unit length, in XWA's world axes
	float fadeCamAlt;          // m: the camera's altitude along fadeAxis minus FadeStart
	// 560 bytes
	float fadeInvWidth;        // 1 / (FadeEnd - FadeStart), 1/m
	float upperCoverage;       // The coverage past FadeEnd
	float upperExtinction;     // The extinction past FadeEnd (1/m)
	float fadeEnabled;         // 1: the clouds change from the lower layer to the upper one along fadeAxis
	// 576 bytes
	// The march runs at 1 / marchScale of the resolution, each texel q for the screen pixel
	// q * marchScale + marchOffset; the upscale pass brings it back (CloudsUpsampleCommon.h)
	float marchScale;          // 1: full resolution, 2: half, 4: quarter
	float marchOffset[2];      // Pixels, 0..marchScale - 1
	float blueNoise;           // 1: the samples' per-pixel offset comes from the blue noise (t3)
	// 592 bytes
	// The temporal filter (CloudsTemporalCommon.h): the previous frame's camera and projection
	float prevProjEye[2][16];  // VR: the eyes' projections (Matrix4 layout)
	// 720 bytes
	float reprojView[3][4];    // Rows: this frame's camera axes -> the previous frame's (xyz), and the translation (w, m)
	// 768 bytes
	float prevProj[4];         // Flat mode: the previous frame's proj, viewportScale and viewport
	float prevViewportScale[4];
	float prevViewport[4];
	// 816 bytes
	float frameJitter;         // 0..1: added to the samples' per-pixel offsets, different every frame
	float historyWeight;       // How much of the history the temporal filter keeps (0: none)
	float historyValid;        // 1: the history holds the previous frame
	float temporalUnused;
	// 832 bytes
	// The cloud emitters (CloudsEmitterTreeDefs.h): only with the light volume
	float emitterLights;       // 1: the emitters light the clouds (through the light volume)
	float emitterStrength;     // EmitterStrength, with the built-in scale
	float lightVolume;         // LightVolume: 1: the dynamic lights come from the light volume (CloudsFroxelDefs.h)
	float numDynamicLights;    // The lights in the light clusters' buffer (LightClustersDefs.h)
	// 848 bytes
	float fogExtinction;       // MinOpacity: the least extinction anywhere (1/m), the lower layer's
	float upperFogExtinction;  // UpperMinOpacity: the upper layer's
	float emitterTreeTop;      // The emitters' hierarchy (CloudsEmitterTreeDefs.h): its top level (a single texel)
	float emitterTreeOn;       // 1: the light volume takes the emitters from the hierarchy, not the 16 tiles' lights
	// 864 bytes
	// With the light volume, the march still evaluates the cone lights per step: their indices in
	// the dynamic lights' buffer, nearest first (MAX_MARCH_CONES), and how many
	uint32_t marchCones[16];
	// 928 bytes
	float numMarchCones;
	float marchConesUnused[3];
	// 944 bytes
	// Evolve: the coverage field's two copies (the camera's position in their tiles, 0..1)
	float evolveOrigin1[3];
	float evolveInvTile;       // 1 / the field's tile size (1/m)
	// 960 bytes
	float evolveOrigin2[3];
	float evolve;              // How much the coverage goes up or down (0: off)
	// 976 bytes
} CloudsCBuffer;
#define MAX_MARCH_CONES 16 // CloudsCBuffer::marchCones

// A light for the clouds: XWA's global lights, as the ships are lit (Clouds.cpp)
struct CloudLight
{
	float dir[3];      // Toward the light, in XWA's world axes (normalized)
	float color[3];    // As it lights the ships: g_ShadingSys_PSBuffer.LightColor, 25% for the non-shadow casters
	bool shadowCaster; // Black level <= 0.95: the sun(s). The others are backdrops (planets, nebulae...).
};

typedef struct RTConstantsBufferStruct {
	uint32_t bRTEnable;
	uint32_t bRTAllowShadowMapping;
	uint32_t RTUnused0;
	uint32_t RTGetBestIntersection;
	// 16 bytes
	uint32_t RTEnableSoftShadows;
	uint32_t RTShadowMaskSizeFactor;
	float    RTShadowMaskPixelSizeX;
	float    RTShadowMaskPixelSizeY;
	// 32 bytes
	float    RTSoftShadowThreshold;
	float    RTGaussFactor;
	float    RTUnused1[2];
	// 48 bytes
} RTConstantsBuffer;

struct VRGeometryCBuffer {
	uint32_t numStickyRegions;
	uint32_t clicked[2];
	uint32_t renderBracket;
	// 16 bytes
	float4   stickyRegions[MAX_VRKEYB_REGIONS];
	// 80 bytes
	float4   clickRegions[2];
	// 112 bytes
	float    strokeWidth;
	float3   bracketColor;
	// 128 bytes
	//float4   U;;
	float    u0, v0;
	float    u1, v1;
	// 144 bytes
	Matrix4  viewMat;
	// 208 bytes
	float4   F;
	// 224 bytes
};

typedef struct {
	/* Exclusive Flags. Only one flag can be set at the same time */
	uint32_t ExclusiveMask : 8;
	/* Bitfields */
	uint32_t bBlastMark   : 1;
	uint32_t bLinearBloom : 1;
	uint32_t bGrayscale   : 1; // SPECIAL_CONTROL_GRAYSCALE_BIT: OnlyGrayscale (Ctrl+W), kept when ExclusiveMask changes
	uint32_t UnusedBits   : 21;
} special_control_bitfield;

// See PixelShaderTextureCommon.h for an explanation of these settings
struct PixelShaderCBuffer {
	float brightness;			// Used to control the brightness of some elements -- mostly for ReShade compatibility
	uint32_t DynCockpitSlots;
	uint32_t bUseCoverTexture;
	uint32_t bInHyperspace;
	// 16 bytes

	uint32_t bIsLaser;
	float fOverlayBloomPower;
	uint32_t bIsEngineGlow;
	uint32_t GreebleControl;
	// 32 bytes

	float fBloomStrength;
	float fPosNormalAlpha;
	float fSSAOMaskVal;
	float fSSAOAlphaMult;
	// 48 bytes

	uint32_t bIsShadeless;
	float fGlossiness, fSpecInt, fNMIntensity;
	// 64 bytes

	float fSpecVal, fDisableDiffuse;
	special_control_bitfield special_control;
	float fAmbient;
	// 80 bytes

	float4 AuxColor;
	// 96 bytes
	float2 Offset;
	float AspectRatio;
	uint32_t Clamp;
	// 112 bytes
	float GreebleDist1, GreebleDist2;
	float GreebleScale1, GreebleScale2;
	// 128 bytes

	float GreebleMix1, GreebleMix2;
	float2 UVDispMapResolution;
	// 144 bytes

	float4 AuxColorLight;
	// 160 bytes
	special_control_bitfield special_control_light;
	uint32_t RenderingFlags;
	uint32_t unused0;
	uint32_t OverlayCtrl;
	// 176 bytes

	float rand0;
	float rand1;
	float rand2;
	bool  bIsTransparent;
	// 192 bytes

	float2 uvSrc0;
	float2 uvSrc1;
	// 208 bytes

	float2 uvOffset;
	float2 uvScale;
	// 224 bytes
};

// Pixel Shader constant buffer for the Dynamic Cockpit
typedef struct DCPixelShaderCBStruct {
	uvfloat4 src[MAX_DC_COORDS_PER_TEXTURE];
	// 4 * MAX_DC_COORDS * 4 = 192
	uvfloat4 dst[MAX_DC_COORDS_PER_TEXTURE];
	// 4 * MAX_DC_COORDS * 4 = 192
	// 384 bytes thus far
	uint32_t bgColor[MAX_DC_COORDS_PER_TEXTURE]; // 32-bit Background colors
	// 4 * MAX_DC_COORDS = 48
	// 432 bytes thus far

	float ct_brightness, dc_brightness;
	uint32_t noisy_holo; // If set to 1, the hologram shader will be noisy!
	uint32_t transparent; // If set to 1, the background will be transparent
	// 448 bytes
	uint32_t use_damage_texture; // If set to 1, force the use of the damage texture
	uint32_t dc_unused[3];
	// 464 bytes
} DCPixelShaderCBuffer;

/* 2D Constant Buffers */
struct MainShadersCBuffer {
	float scale, aspect_ratio, parallax, brightness;
	float use_3D, inv_scale, techRoomRatio, unused0;
};

typedef struct BarrelPixelShaderCBStruct {
	float k1, k2, k3;
	int unused;
} BarrelPixelShaderCBuffer;

#define MAX_HEAP_ELEMS 32
class VectorColor {
public:
	Vector3 P;
	Vector3 col;
	Vector3 dir;
	float falloff;
	float angle;
	float cloudStrength; // Scales its light on the volumetric clouds only (light_cloud_strength)
};

class SmallestK {
public:
	// Insert-sort-like algorithm to keep the k smallest elements from a constant flow
	VectorColor _elems[MAX_DYNAMIC_LIGHTS];
	int _size;

public:
	SmallestK() {
		clear();
	}

	inline void clear() {
		_size = 0;
	}

	void insert(Vector3 P, Vector3 col, Vector3 dir={}, float falloff=0.0f, float angle=0.0f, float cloudStrength=1.0f);
	void remove_duplicates();
};

typedef enum {
	GLOBAL_FOV,
	XWAHACKER_FOV,
	XWAHACKER_LARGE_FOV
} FOVtype;

extern FOVtype g_CurrentFOVType;
extern FOVtype g_CurrentFOV;
extern bool g_bCustomFOVApplied;

extern VertexShaderCBuffer g_VSCBuffer;
extern PixelShaderCBuffer g_PSCBuffer;
extern MetricReconstructionCB g_MetricRecCBuffer;
extern float g_fAspectRatio, g_fGlobalScale, g_fBrightness, g_fGUIElemsScale, g_fHUDDepth, g_fFloatingGUIDepth;
extern float g_fCurScreenWidth, g_fCurScreenHeight, g_fCurScreenWidthRcp, g_fCurScreenHeightRcp;
extern float g_fCurInGameWidth, g_fCurInGameHeight, g_fCurInGameAspectRatio;
extern float g_fMetricMult;
extern int g_WindowWidth, g_WindowHeight;
extern D3D11_VIEWPORT g_nonVRViewport;

void DisplayTimedMessage(uint32_t seconds, int row, const char* msg);
void DisplayTimedMessageV(uint32_t seconds, int row, const char* format, ...);

bool SavePOVOffsetToIniFile();
bool LoadPOVOffsetFromIniFile();
bool SaveHoloOffsetToIniFile();
bool LoadHoloOffsetFromIniFile();
// Independent 2D HUD offset persistence
bool SaveHUDOffsetToIniFile();
bool LoadHUDOffsetFromIniFile();
void EulerAnglesToRUF(
	float angX, float angY, float angZ,
	Vector4& R, Vector4& U, Vector4& F);
Vector3 RotationMatrixToEulerAngles(Matrix4& R);
bool SaveCubeMapRotationToIniFile(int region,
	float angX, float angY, float angZ,
	float ovrAngX, float ovrAngY, float ovrAngZ);
bool LoadHUDColorFromIniFile();
void ApplyCustomHUDColor();
