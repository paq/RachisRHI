// Covers the whole target with 50% white, for blending through sRGB and UNORM views of one texture.

[shader("vertex")]
float4 viewFormatBlendVertex(uint vertexId : SV_VertexID) : SV_Position
{
    const float2 positions[3] = {
        float2(-1.0, -1.0),
        float2(3.0, -1.0),
        float2(-1.0, 3.0),
    };
    return float4(positions[vertexId], 0.0, 1.0);
}

[shader("pixel")]
float4 viewFormatBlendPixel() : SV_Target0
{
    return float4(1.0, 1.0, 1.0, 0.5);
}
