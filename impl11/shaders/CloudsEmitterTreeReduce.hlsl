/*
 * The cloud emitters' hierarchy (CloudsEmitterTreeDefs.h): a level from the previous one, each
 * texel the sum of its 2 x 2 children (tree0, tree1: sums) and the union of their bounding boxes
 * (treeMin, treeMax). Licensed under the MIT license. See LICENSE.txt
 */
Texture2D<float4> child0 : register(t0); // The previous (finer) level
Texture2D<float4> child1 : register(t1);
Texture2D<float4> childMin : register(t2);
Texture2D<float4> childMax : register(t3);
RWTexture2D<float4> tree0 : register(u0);
RWTexture2D<float4> tree1 : register(u1);
RWTexture2D<float4> treeMin : register(u2);
RWTexture2D<float4> treeMax : register(u3);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	uint w, h, cw, ch;
	tree0.GetDimensions(w, h);
	if (id.x >= w || id.y >= h)
		return;
	child0.GetDimensions(cw, ch);
	float4 s0 = 0.0, s1 = 0.0;
	float3 bmin = 1e30, bmax = -1e30;
	[unroll]
	for (int k = 0; k < 4; k++)
	{
		const int2 c = int2(id.xy) * 2 + int2(k & 1, k >> 1);
		// The child level can be narrower than twice this one (a 1-texel-wide level)
		if (c.x < (int)cw && c.y < (int)ch)
		{
			s0 += child0.Load(int3(c, 0));
			s1 += child1.Load(int3(c, 0));
			bmin = min(bmin, childMin.Load(int3(c, 0)).xyz);
			bmax = max(bmax, childMax.Load(int3(c, 0)).xyz);
		}
	}
	tree0[id.xy] = s0;
	tree1[id.xy] = s1;
	treeMin[id.xy] = float4(bmin, 0.0);
	treeMax[id.xy] = float4(bmax, 0.0);
}
