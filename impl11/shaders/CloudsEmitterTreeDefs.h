/*
 * The cloud emitters' hierarchy (Emitters with LightVolume = 1): the screen's emitter texels
 * (the GI emitters' test, as in CloudsEmittersCommon.h) summed into a pyramid, a quadtree whose
 * nodes are groups of emitters. The light volume (CloudsFroxels.hlsl) walks it per 8 x 8 block of
 * cells: a node is used as one light when it's small compared to its distance to the block
 * (Barnes-Hut), or smaller than a cell, otherwise its 4 children are, down to the base level. Near
 * emitters stay where they are on the screen (no "crawl" toward a tile's center), far ones are
 * merged, and there's no limit on how many emitters there are. Licensed under the MIT license.
 * See LICENSE.txt
 *
 * Two RGBA32F textures with mips, the base level (mip 0) at 1 / EMITTER_TREE_BLOCK of the scene's
 * resolution, padded to powers of two (so each level is exactly half the previous one), up to a
 * single texel. Each texel holds sums over its emitter texels, each weighted by w (the luminance
 * of its light times its area):
 *   tree0: rgb = the light (color * area, m^2), a = w
 *   tree1: xyz = w * position, w = w * |position|^2 (positions: metric camera space, Z negated)
 * so a node's light-weighted center is tree1.xyz / w, and its spread (the light-weighted RMS
 * distance of its emitters to that center) sqrt(tree1.w / w - |center|^2). Two more hold the
 * bounding box of its emitters (unweighted): treeMin.xyz and treeMax.xyz (empty: +1e30, -1e30).
 * The walk decides by the box, not the spread: a node that holds a ship's windows far away and a
 * corvette's engines nearby has a small spread (the far, much brighter windows outweigh the
 * engines) but a big box, and treating it as one light would move the engines' light to the
 * windows' center.
 */
#ifndef CLOUDS_EMITTER_TREE_DEFS_H
#define CLOUDS_EMITTER_TREE_DEFS_H

// Pixels per base texel, along each axis. The light volume's cells are about 20 pixels wide and
// the walk doesn't open nodes smaller than a cell, so finer texels wouldn't show.
#define EMITTER_TREE_BLOCK 8
#define EMITTER_TREE_THETA 0.5     // A node is one light when its spread < THETA * its distance to the block
#define EMITTER_TREE_MIN_SPREAD 1.0 // ... or when its spread is below this many cell widths (at its distance)
#define EMITTER_TREE_MAX_NODES 128 // The most nodes a block of cells keeps
// A node's range: where its light falls below this (lower than the tiles' EMITTER_CUTOFF: a node
// and its children have different ranges, and the step where one replaces the other is smaller)
#define EMITTER_TREE_CUTOFF 0.0025

#endif
