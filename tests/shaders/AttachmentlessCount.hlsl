// Pixel shader for PortableAttachmentlessDepthClampContractTests.cpp.

RWByteAddressBuffer fragmentCounts : register(u0, space0);

static const uint maxAreaWidth = 16;
static const uint invocationWord = 128;

// Ors each invocation's coverage into its pixel's word and counts invocations. A backend may run the shader once per
// pixel or once per sample in a multisampled scope; either way each pixel's word ends up holding every covered sample.
void countFragmentPixel(float4 position : SV_Position, uint coverage : SV_Coverage)
{
    const uint2 pixel = uint2(position.xy);
    fragmentCounts.InterlockedOr((pixel.y * maxAreaWidth + pixel.x) * 4, coverage);
    fragmentCounts.InterlockedAdd(invocationWord * 4, 1);
}
