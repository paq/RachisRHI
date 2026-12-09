struct VertexOutput
{
    float4 position : SV_Position;
};

VertexOutput vertexMain(uint vertexId : SV_VertexID)
{
    const float2 positions[6] = {
        float2(-1.0F, -1.0F),
        float2(-1.0F, 1.0F),
        float2(0.0F, 1.0F),
        float2(-1.0F, -1.0F),
        float2(0.0F, 1.0F),
        float2(0.0F, -1.0F),
    };
    const float depth = vertexId < 6 ? 0.25F : 0.5F;
    VertexOutput output;
    output.position = float4(positions[vertexId % 6], depth, 1.0F);
    return output;
}

float4 pixelMain() : SV_Target0
{
    return float4(1.0F, 1.0F, 1.0F, 1.0F);
}
