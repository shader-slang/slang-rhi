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
[numthreads(1, 1, 1)]
void computeMain(uint3 gid : SV_GroupID)
{
    Elem e = block.elems[gid.x];
    float loaded = e.tex.Load(int3(0, 0, 0)).x;
    float sampled = e.tex.SampleLevel(e.samp, float2(0.5, 0.5), 0).x;
    resultBuffer[gid.x] = (loaded + sampled) * e.scale + e.bias;
}
