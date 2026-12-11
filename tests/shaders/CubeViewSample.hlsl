// Compute shader for PortablePipelineRelaxationContractTests.cpp.

TextureCube<float4> cubeFaces : register(t0, space0);
TextureCubeArray<float4> cubeArrayFaces : register(t1, space0);
Texture2D<float4> singleFace : register(t4, space0);
SamplerState pointSampler : register(s2, space0);
RWStructuredBuffer<float4> sampledFaces : register(u3, space0);

// Samples the centre of every face of the cube view and of cube 1 in the cube-array view.
[numthreads(6, 1, 1)]
void sampleCubeFaces(uint3 id : SV_DispatchThreadID)
{
    const float3 directions[6] = {
        float3(1.0, 0.0, 0.0),
        float3(-1.0, 0.0, 0.0),
        float3(0.0, 1.0, 0.0),
        float3(0.0, -1.0, 0.0),
        float3(0.0, 0.0, 1.0),
        float3(0.0, 0.0, -1.0),
    };
    const float3 direction = directions[id.x];
    sampledFaces[id.x] = cubeFaces.SampleLevel(pointSampler, direction, 0.0);
    sampledFaces[6 + id.x] = cubeArrayFaces.SampleLevel(pointSampler, float4(direction, 1.0), 0.0);
    if (id.x == 0)
    {
        sampledFaces[12] = singleFace.SampleLevel(pointSampler, float2(0.5, 0.5), 0.0);
    }
}
