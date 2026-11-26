// SIMTARY: volumetric clouds for the SECOND eye of a stereo pair, taken from the first.
//
// Ray marching clouds per eye gives each eye its own quarter-res noise and its own temporal
// history, so the two eyes see different cloud detail and the brain cannot fuse them. Clouds
// are far enough that both eyes look along the same DIRECTION at the same cloud, so this
// eye's half-res cloud buffer (the reprojection output the upsample pass composites) is
// filled from the first eye's finished one, looked up by direction:
//
//   - the first eye saw sky (or far geometry) there   -> its cloud value
//   - near geometry blocked the first eye there (cockpit frame, canopy edge: parallax), or
//     the direction is outside its view                -> the direction-based cloudmap,
//                                                          identical for both eyes
//   - THIS eye's own geometry is nearer than the cloud -> no cloud
//
// t0/t1: the first eye's texture_reproject / texture_reproject_depth (this frame's output);
// g_xTransform: the first eye's view-projection without jitter. Camera CB = this eye.

#include "globals.hlsli"
#include "ShaderInterop_Postprocess.h"

PUSHCONSTANT(postprocess, PostProcess);

Texture2D<float4> source_cloud : register(t0);
Texture2D<float2> source_depth : register(t1);

RWTexture2D<float4> output : register(u0);
RWTexture2D<float2> output_depth : register(u1);

static const float NEAR_GEOMETRY = 2000.0;   // m: a first-eye ray stopped nearer than this cut the clouds short

float4 Cloudmap(float3 V)
{
	if (V.y > 0 && GetScene().texture_cloudmap >= 0)
		return bindless_textures[descriptor_index(GetScene().texture_cloudmap)].SampleLevel(sampler_linear_clamp, encode_hemioct(V.xzy) * 0.5 + 0.5, 0);
	return 0;
}

[numthreads(POSTPROCESS_BLOCKSIZE, POSTPROCESS_BLOCKSIZE, 1)]
void main(uint3 DTid : SV_DispatchThreadID)
{
	if (any(DTid.xy >= (uint2)postprocess.resolution))
		return;
	const float2 uv = (DTid.xy + 0.5f) * postprocess.resolution_rcp;

	// This eye's ray through the pixel.
	const float4 unprojected = mul(GetCamera().inverse_view_projection, float4(uv_to_clipspace(uv), 0, 1));
	const float3 V = normalize(unprojected.xyz / unprojected.w - GetCamera().position);

	// This eye's own geometry along it (half-res depth mip, like the cloud render).
	const float depth = texture_depth.SampleLevel(sampler_point_clamp, uv, 1).r;
	const float tOwn = depth == 0.0 ? FLT_MAX : length(reconstruct_position(uv, depth) - GetCamera().position);

	// Where the same direction lands in the first eye (w = 0: a point at infinity).
	const float4 clip = mul(g_xTransform, float4(V, 0));
	float4 cloud = 0;
	float2 cloudDepth = float2(0, FLT_MAX);
	bool fallback = true;
	if (clip.w > 1e-5)
	{
		const float2 suv = clipspace_to_uv(clip.xy / clip.w);
		if (all(suv >= 0) && all(suv <= 1))
		{
			const float2 sd = source_depth.SampleLevel(sampler_point_clamp, suv, 0);
			if (sd.y >= NEAR_GEOMETRY)   // the first eye looked past anything near
			{
				cloud = source_cloud.SampleLevel(sampler_linear_clamp, suv, 0);
				cloudDepth = sd;
				fallback = false;
			}
		}
	}
	if (fallback)
	{
		cloud = Cloudmap(V);
		cloudDepth = float2(cloud.a > 0 ? 10000.0 : 0.0, FLT_MAX);
	}

	// Never over this eye's own nearer geometry.
	if (tOwn < FLT_MAX && (cloudDepth.x <= 0.0 || tOwn < cloudDepth.x))
	{
		cloud = 0;
	}
	cloudDepth.y = tOwn;

	output[DTid.xy] = cloud;
	output_depth[DTid.xy] = cloudDepth;
}
