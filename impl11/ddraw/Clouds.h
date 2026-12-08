#pragma once
/*
 * Volumetric clouds: the per-mission, per-region settings ([Clouds] in the mission's .ini), the
 * drift, and the 3D noise textures. The pass itself is PrimarySurface::RenderClouds(), and the
 * shader is CloudsCommon.h.
 */
#include "common.h"
#include "EffectsCommon.h"

// Call once per frame before rendering the clouds: reloads the settings when the mission
// changes (or after RequestCloudsReload()) and advances the drift. True if the given region
// has clouds.
bool UpdateClouds(int region);

// Reloads the [Clouds] settings on the next UpdateClouds() (Ctrl+Alt+L in developer mode)
void RequestCloudsReload();

// Fills the clouds' own fields of the constant buffer (not the view ray's) for the given region,
// the camera's position (XWA units, Camera.Position*), XWA's lights as they light the ships (up
// to 4, the shadow casters first: only the first one shadows the clouds, if it casts shadows)
// and the scene's ambient light
void FillCloudsCB(CloudsCBuffer& cb, int region, const int camPos[3], const CloudLight* lights, int numLights,
	const float sceneAmbient[3]);

// The camera's altitude (m) along the region's FadeAxis (default: world Z), to compare with its
// FadeStart and FadeEnd
double GetCloudsAltitude(int region, const int camPos[3]);

// The region's march resolution divider (Downsample): 1, 2 or 4
int GetCloudsDownsample(int region);

// How far the clouds have drifted so far (m, XWA's world axes): the temporal filter follows them
void GetCloudsDrift(double drift[3]);

// The noise textures (t1: base, t2: detail, t3: the blue noise for the samples' offsets) and
// their sampler (trilinear, wrap), created on first use. False if they couldn't be created.
bool GetCloudsNoise(ID3D11Device* device, ID3D11ShaderResourceView** baseSRV,
	ID3D11ShaderResourceView** detailSRV, ID3D11ShaderResourceView** blueNoiseSRV, ID3D11SamplerState** sampler);
