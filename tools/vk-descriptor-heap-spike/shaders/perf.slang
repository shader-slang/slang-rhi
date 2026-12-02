// Q3: descriptor-heavy kernel to compare heap memory placement.
[[vk::binding(0, 0)]] RWStructuredBuffer<uint> output;
[[vk::binding(1, 0)]] StructuredBuffer<uint> bufs[256];

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID)
{
    uint acc = 0;
    for (uint i = 0; i < 256; i++)
        acc += bufs[NonUniformResourceIndex((tid.x * 7 + i * 13) & 255)][0];
    output[tid.x] = acc;
}
