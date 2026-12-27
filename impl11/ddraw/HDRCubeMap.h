#pragma once
/*
 * HDR cubemaps: a cubemap folder with six Radiance .hdr faces (instead of JPGs) drives the lighting.
 * The .hdr files are converted once into a cache next to them, and rebuilt when they (or the
 * settings) change:
 *
 *   <cubemap>\cache\sky\*.jpg    what's displayed: exposed, clamped, sRGB. Each one has its .hdr
 *                                face's name (Name_Right.0.hdr -> Name_Right.0.jpg).
 *   <cubemap>\cache\light.dds    the sky without its sun, 256x256 per face, RGBA16F with mips: the
 *                                source of the prefiltered reflections
 *   <cubemap>\cache\light.txt    the sun (direction, color, size) and the sky's SH without it
 *
 * The sun is taken out of the sky's lighting because the SH ambient and the reflections have no
 * shadows: it lights the ships as a directional light instead, like XWA's sun.
 *
 * The cache can be distributed without the .hdr files: a cubemap folder that has only the cache
 * works like the original HDR cubemap (but its HDRExposure and HDRSunThreshold are fixed: they're
 * the ones the cache was made with).
 * The plan: c:\temp\hdr-cubemap-plan.md
 */
#include <string>

struct HDRCubeMapInfo
{
	bool  bHasSun = false;
	// Cube space: the D3D cubemap convention (faces +X, -X, +Y, -Y, +Z, -Z: Right, Left, Top,
	// Bottom, Front, Back), the same as ComputeCubeMapSH()
	float sunDir[3] = { 0, 0, 0 };
	// Linear RGB: the irradiance on a surface that faces the sun
	float sunColor[3] = { 0, 0, 0 };
	// sr: the sun's disk (its texels above half its peak)
	float sunSolidAngle = 0;
	// 0..1: the sun's share of all the sky's light
	float sunEnergyFraction = 0;
	// The sky without its sun as 9 spherical-harmonic coefficients (linear RGB), already
	// convolved with the cosine lobe and divided by PI, like ComputeCubeMapSH()'s
	float skySH[9][3] = {};
};

// The mission's settings that the cache is made with: changing them rebuilds it
struct HDRCacheSettings
{
	// HDRExposure: multiplies the sky before it's clamped to 1 in the JPGs (it doesn't change the
	// lighting)
	float exposure = 1.0f;
	// HDRSunThreshold: the brightest spot is a sun if it has at least this share of the sky's
	// light (0..1). 0: always a sun; more than 1: never.
	float sunThreshold = 0.05f;
};

// True if path is a folder with six .hdr faces, or (without them) a complete cache
bool IsHDRCubeMapFolder(const std::string& path);

// Makes sure that path's cache is up to date (builds it if it's missing or stale) and reads it.
// Without .hdr files, the cache is used as it is. skyPath: the folder with the six JPGs, for
// LoadCubeMap(); lightDDSPath: light.dds. false if the cache couldn't be built or read (the reason
// is logged).
bool PrepareHDRCubeMap(const std::string& path, const HDRCacheSettings& settings,
	std::string& skyPath, std::string& lightDDSPath, HDRCubeMapInfo& info);
