/*
 * The cloud emitters' constants (CloudsEmitterTreeBaseCommon.h): which emitter texels light the
 * clouds. Licensed under the MIT license. See LICENSE.txt
 */
#ifndef CLOUDS_EMITTER_DEFS_H
#define CLOUDS_EMITTER_DEFS_H

// m: closer texels are the cockpit's, and are left out
#define EMITTER_MIN_DIST 3.0
// The emitters fade out over this fraction of the scene's width (or height) near its edges
#define EMITTER_EDGE_FADE 0.05

#endif
