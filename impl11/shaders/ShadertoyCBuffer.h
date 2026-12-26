#include "shader_common.h"

// ShadertoyCBuffer
cbuffer ConstantBuffer : register(b7)
{
	float iTime, twirl, bloom_strength, srand;
	// 16 bytes
	float2 iResolution;
	uint VRmode;
	float y_center;
	// 32 bytes
	float2 p0, p1; // Limits in uv-coords of the viewport
	// 48 bytes
	matrix viewMat;
	// 112 bytes
	uint Style, hyperspace_phase;
	float tunnel_speed, FOVscale;
	// 128 bytes
	int SunFlareCount;
	float flare_intensity;
	float2 preserveAspectRatioComp;
	// 144 bytes
	float4 SunCoords[MAX_SUN_FLARES];
	// 208 bytes
	float4 SunColor[MAX_SUN_FLARES];
	// 272 bytes
	matrix secondMat;
	// 336 bytes
	// The sun flare's size (FlareSize): its horizontal flare and its bokeh. 1: normal
	float flare_size;
	float3 st_unused;
	// 352 bytes
};
