// Shaders for PortablePipelineRelaxationContractTests.cpp.

struct VertexOutput
{
    float4 position : SV_Position;
    float4 color : TEXCOORD0;
};

struct PixelPush
{
    float4 addend;
};

#if defined(RACHIS_METAL) || defined(__spirv__)
[[vk::push_constant]]
#endif
ConstantBuffer<PixelPush> pixelPush : register(b0, space4);

// Reads a per-vertex position and a color that the test feeds from a zero-stride buffer. Reads no push constants.
VertexOutput constantColorVertex(float2 position : TEXCOORD0, float4 color : TEXCOORD1)
{
    VertexOutput output;
    output.position = float4(position, 0.0, 1.0);
    output.color = color;
    return output;
}

// Declares an input it never reads; the Metal compiler marks that attribute inactive.
VertexOutput unreadInputVertex(float2 position : TEXCOORD0, float4 color : TEXCOORD1, float4 unread : TEXCOORD2)
{
    VertexOutput output;
    output.position = float4(position, 0.0, 1.0);
    output.color = color;
    return output;
}

// Reads only the first 16 push-constant bytes.
float4 pushAddPixel(VertexOutput input) : SV_Target0
{
    return input.color + pixelPush.addend;
}
