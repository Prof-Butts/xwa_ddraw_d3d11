/*
 * The dynamic lights' clusters' constant buffer (LightClustersCBuffer in EffectsCommon.h). Its
 * first fields are the view ray's (WorldRayCommon.h), filled by FillWorldRayCB(). Licensed under
 * the MIT license. See LICENSE.txt
 */
cbuffer ConstantBuffer : register(b13)
{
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
	float  numDynamicLights; // The lights in the light buffer
	// 240 bytes
	float  clusterDebug;     // The debug view: 1 on
	float3 clusterUnused;
	// 256 bytes
};
