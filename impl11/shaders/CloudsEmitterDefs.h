/*
 * The cloud emitters' constants and buffers (CloudsEmittersCommon.h, CloudsCommon.h). The
 * structs' sizes match the buffers PrimarySurface::RenderClouds() creates (32 bytes each).
 * Licensed under the MIT license. See LICENSE.txt
 */
#ifndef CLOUDS_EMITTER_DEFS_H
#define CLOUDS_EMITTER_DEFS_H

#define EMITTER_TILES_X 16
#define EMITTER_TILES_Y 9
#define EMITTER_TILES (EMITTER_TILES_X * EMITTER_TILES_Y)
// The lights the march reads. The march keeps them in the bits 16..31 of its light mask (the
// lasers and explosions use 0..15), so there can be at most 16.
#define CLOUD_EMITTER_LIGHTS 16
// m: closer texels are the cockpit's, and are left out
#define EMITTER_MIN_DIST 3.0
// The emitters fade out over this fraction of the scene's width (or height) near its edges
#define EMITTER_EDGE_FADE 0.05
// An emitter light's range ends where its light (luminance / d^2, with EmitterStrength) falls
// below this
#define EMITTER_CUTOFF 0.01

struct CloudEmitterTile
{
	float4 light; // rgb: the light (the texels' light times their area in m^2), a: its luminance
	float4 pos;   // xyz: the light-weighted position (metric camera space, Z negated); w: unused
};

struct CloudEmitterLight
{
	float4 posRangeSqr; // xyz: the position (metric camera space, Z negated); w: the range^2 (0: off)
	float4 color;       // rgb: the light, with EmitterStrength; w: unused
};

#endif
