/*
 * The clouds' light volume (LightVolume = 1): a frustum-shaped grid of FROXELS_X x FROXELS_Y cells
 * over the scene (each eye's buffer in VR) and FROXELS_Z slices along the view ray, spaced
 * logarithmically from FROXEL_NEAR to the clouds' range. Each cell holds the dynamic lights'
 * light scattered toward the camera at its center (CloudsFroxels.hlsl), and the march reads it
 * with one trilinear fetch per step (CloudsCommon.h). VR: one 3D texture, the eyes' slices one
 * after the other. Licensed under the MIT license. See LICENSE.txt
 */
#ifndef CLOUDS_FROXEL_DEFS_H
#define CLOUDS_FROXEL_DEFS_H

#define FROXELS_X 128
#define FROXELS_Y 72
#define FROXELS_Z 64
#define FROXEL_NEAR 1.0 // m

// Where (in slices, continuous) a distance t along the view ray falls, for a volume that ends at far
float FroxelSliceCoord(float t, float far)
{
	return log(max(t, FROXEL_NEAR) / FROXEL_NEAR) * (FROXELS_Z / log(max(far, 2.0 * FROXEL_NEAR) / FROXEL_NEAR));
}

// The distance along the view ray at slice coordinate s (the inverse of FroxelSliceCoord())
float FroxelSliceDistance(float s, float far)
{
	return FROXEL_NEAR * exp(s * (log(max(far, 2.0 * FROXEL_NEAR) / FROXEL_NEAR) / FROXELS_Z));
}

#endif
