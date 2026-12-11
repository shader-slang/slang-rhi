// Array of structs that mix ordinary data, textures and samplers inside a ParameterBlock.
// On Metal the argument buffer interleaves each element's texture and sampler IDs with its ordinary data.

struct Elem
{
    float scale;
    Texture2D<float4> tex;
    SamplerState samp;
    float bias;
}

struct Block
{
    Elem elems[4];
}

ParameterBlock<Block> block;

RWStructuredBuffer<float> resultBuffer;

[shader("compute")]
[numthreads(4, 1, 1)]
void computeMain(uint3 tid : SV_DispatchThreadID)
{
    Elem e = block.elems[tid.x];
    float loaded = e.tex.Load(int3(0, 0, 0)).x;
    float sampled = e.tex.SampleLevel(e.samp, float2(0.5, 0.5), 0).x;
    resultBuffer[tid.x] = (loaded + sampled) * e.scale + e.bias;
}
