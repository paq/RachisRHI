// Copies the texels of an 8x8 texture into a buffer, row by row, without filtering.
Texture2D<float4> source : register(t0, space0);
RWStructuredBuffer<float4> texels : register(u1, space0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    texels[id.y * 8 + id.x] = source.Load(int3(id.xy, 0));
}
