/*
 * A pixel's view ray, for the full-screen passes that work in world space (the clouds, the
 * world test grid). Licensed under the MIT license. See LICENSE.txt
 *
 * Include it after a cbuffer that declares these fields (FillWorldRayCB() in ddraw fills them):
 *   matrix invProjEye[2];     VR: inverse(projEyeMatrix[eye]), clip space -> eye space (Z- forward)
 *   float4 viewToWorld[3];    Rows: the camera's axes (X right, Y up, Z forward) -> XWA's world axes (Z up)
 *   float4 proj;              Flat mode: projectionValue1, projectionDeltaX, projectionDeltaY (TransformProjection())
 *   float4 vpScale;           Flat mode: viewportScale
 *   float4 viewport;          Flat mode: the scene's viewport, in pixels (TopLeftX, TopLeftY, Width, Height)
 *   float2 fullSize;          The screen buffers' size, in pixels
 *   float  vrMode;            1: SteamVR; 0: flat
 */

// The view ray through pixel px, in the camera's axes (X right, Y up, Z forward), normalized
float3 ViewRay(float2 px, uint viewId)
{
	float3 d;
	if (vrMode > 0.5)
	{
		// The eye's projection maps to the whole eye buffer (see SceneViewport() in GITemporalCommon.h).
		// Two points along the ray, so that an eye offset in the projection doesn't matter.
		const float2 ndc = float2(px.x / fullSize.x * 2.0 - 1.0, 1.0 - px.y / fullSize.y * 2.0);
		const float4 a = mul(invProjEye[viewId], float4(ndc, 0.25, 1.0));
		const float4 b = mul(invProjEye[viewId], float4(ndc, 0.75, 1.0));
		d = b.xyz / b.w - a.xyz / a.w;
		d.z = -d.z; // The vertex shaders flip Z before the eye's projection
	}
	else
	{
		// The inverse of ProjectFlat() in GITemporalCommon.h
		const float2 ndc = float2((px.x - viewport.x) / viewport.z * 2.0 - 1.0,
		                          1.0 - (px.y - viewport.y) / viewport.w * 2.0);
		const float2 xy = (ndc / vpScale.z - float2(-1.0, 1.0)) / vpScale.xy;
		const float2 s = (xy - proj.yz) / proj.x; // Popt.xy / Popt.z, OPT scale (Y down)
		d = float3(s.x, -s.y, 1.0);
	}
	return normalize(d);
}

// The same ray in XWA's world axes
float3 WorldRay(float2 px, uint viewId)
{
	const float3 dv = ViewRay(px, viewId);
	return float3(dot(viewToWorld[0].xyz, dv), dot(viewToWorld[1].xyz, dv), dot(viewToWorld[2].xyz, dv));
}

// Flat mode: true outside the scene's viewport (VR draws the whole eye buffer)
bool OutsideSceneViewport(float2 px)
{
	return vrMode < 0.5 && (any(px < viewport.xy) || any(px >= viewport.xy + viewport.zw));
}
