// Vertex shaders for PortableAttachmentlessDepthClampContractTests.cpp.

// One triangle that covers the whole viewport.
float4 fullscreenVertex(uint vertexId : SV_VertexID) : SV_Position
{
    const float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    return float4(corner * 2.0 - 1.0, 0.5, 1.0);
}

// Covers the left half of the viewport at z = 1.5, beyond the far plane, and the right half at z = -1.5, before the
// near plane.
float4 outsideDepthRangeVertex(uint vertexId : SV_VertexID) : SV_Position
{
    const float2 corners[6] = {
        float2(0.0, 0.0),
        float2(0.0, 1.0),
        float2(1.0, 1.0),
        float2(0.0, 0.0),
        float2(1.0, 1.0),
        float2(1.0, 0.0),
    };
    const bool farHalf = vertexId < 6;
    const float2 corner = corners[vertexId % 6];
    const float x = (farHalf ? -1.0 : 0.0) + corner.x;
    return float4(x, corner.y * 2.0 - 1.0, farHalf ? 1.5 : -1.5, 1.0);
}

void depthOnlyPixel()
{
}
