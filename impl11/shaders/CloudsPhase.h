/*
 * The clouds' phase function, shared by the march (CloudsCommon.h) and the light volume
 * (CloudsFroxels.hlsl). Licensed under the MIT license. See LICENSE.txt
 */
#ifndef CLOUDS_PHASE_H
#define CLOUDS_PHASE_H

// Henyey-Greenstein, scaled so that an isotropic phase is 1 (the 1 / 4 pi is left out). c is the
// cosine between the view ray and the direction toward the light: 1 when looking at the light.
float HG(float c, float g)
{
	const float g2 = g * g;
	return (1.0 - g2) / pow(max(1.0 + g2 - 2.0 * g * c, 1e-4), 1.5);
}

// A strong forward lobe (phaseG) and a weak backward one, which keeps the side facing the light
// from going flat
float Phase(float c, float g)
{
	return lerp(HG(c, -0.2), HG(c, g), 0.8);
}

#endif
