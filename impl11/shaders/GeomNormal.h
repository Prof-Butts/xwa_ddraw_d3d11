#ifndef GEOM_NORMAL_H
#define GEOM_NORMAL_H

/*
 * The geometric normal buffer (pbr_geometric_normals): the vertex normal before normal mapping,
 * in the space of the G-buffer's normals (Z+ towards the camera). The G-buffer shaders of the
 * ships write it to SV_TARGET7 (R8G8_UNORM) and the new PBR shading reads it: normal maps can't
 * make a surface face a light more than its geometry does (see pbr_normal_map_terminator).
 *
 * Octahedral encoding: the normal is divided by |x| + |y| + |z|, which puts it on an octahedron;
 * the upper half (z >= 0) is flattened into the center of a square and the lower half is folded
 * into its corners. Two values cover the whole sphere with an even precision: with 8 bits each,
 * the direction is off by less than a degree.
 *
 * (0, 0) means "not written" (the buffer is cleared to it every frame): it would be a normal
 * pointing straight away from the camera, which no visible surface has. The encoder never
 * returns it (x >= 1/255).
 */

float2 GeomNormalOctWrap(float2 v)
{
	return (1.0 - abs(v.yx)) * float2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0);
}

// A unit normal -> two UNORM values
float2 GeomNormalEncode(float3 n)
{
	n /= max(abs(n.x) + abs(n.y) + abs(n.z), 1e-6);
	float2 e = n.z >= 0.0 ? n.xy : GeomNormalOctWrap(n.xy);
	e = e * 0.5 + 0.5;
	return max(e, float2(1.0 / 255.0, 0.0));
}

// Two UNORM values -> a unit normal. False if nothing was written there.
bool GeomNormalDecode(float2 e, out float3 n)
{
	n = 0.0;
	if (e.x < 0.5 / 255.0)
		return false;
	const float2 f = e * 2.0 - 1.0;
	n = float3(f, 1.0 - abs(f.x) - abs(f.y));
	const float t = saturate(-n.z);
	n.xy += float2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
	n = normalize(n);
	return true;
}

#endif
