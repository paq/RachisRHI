#ifdef RACHIS_TEST_MSAA_ARRAY
Texture2DMSArray<float4> source : register(t0, space0);
#else
Texture2DMS<float4> source : register(t0, space0);
#endif
RWStructuredBuffer<float4> texels : register(u1, space0);

// Slang 2026.21 lowers HLSL Load with signed coordinates. Metal's read takes uint2.
#ifdef RACHIS_METAL
#ifdef RACHIS_TEST_MSAA_ARRAY
float4 readSample(Texture2DMSArray<float4> image, uint2 pixel, uint layer, uint sampleIndex)
{
    __intrinsic_asm "$0.read($1, $2, $3)";
}
#else
float4 readSample(Texture2DMS<float4> image, uint2 pixel, uint sampleIndex)
{
    __intrinsic_asm "$0.read($1, $2)";
}
#endif
#endif

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
#if defined(RACHIS_METAL) && defined(RACHIS_TEST_MSAA_ARRAY)
    float4 value = readSample(source, id.xy, 1, 1);
#elif defined(RACHIS_METAL)
    float4 value = readSample(source, id.xy, 1);
#elif defined(RACHIS_TEST_MSAA_ARRAY)
    float4 value = source.Load(int3(id.xy, 1), 1);
#else
    float4 value = source.Load(int2(id.xy), 1);
#endif
    texels[id.y * 8 + id.x] = value;
}
