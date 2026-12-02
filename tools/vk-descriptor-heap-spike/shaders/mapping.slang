// Q1/Q2/Q4/D4: set/binding shader mapped onto the heaps with HEAP_WITH_PUSH_INDEX.
// Set 0: storage buffer, sampled image array, storage buffer array, sampler, combined image sampler.
// Set 1: uniform buffer, sampled image.
#ifndef OUT_BASE
#define OUT_BASE 0
#endif

struct PC { uint value; uint pad0; uint pad1; uint pad2; };
[[vk::push_constant]] ConstantBuffer<PC> pc;

[[vk::binding(0, 0)]] RWStructuredBuffer<uint> output;
[[vk::binding(1, 0)]] Texture2D<float4> texArr[3];
[[vk::binding(2, 0)]] StructuredBuffer<uint> bufArr[2];
[[vk::binding(3, 0)]] SamplerState samp;
[[vk::binding(4, 0)]] Sampler2D<float4> combined;

struct Params { uint a; uint b; };
[[vk::binding(0, 1)]] ConstantBuffer<Params> cb;
[[vk::binding(1, 1)]] Texture2D<float4> t;

[shader("compute")]
[numthreads(1, 1, 1)]
void main()
{
    uint o = OUT_BASE;
    output[o + 0] = pc.value;
    output[o + 1] = uint(texArr[0].Load(int3(0, 0, 0)).x);
    output[o + 2] = uint(texArr[1].Load(int3(0, 0, 0)).x);
    output[o + 3] = uint(texArr[2].Load(int3(0, 0, 0)).x);
    output[o + 4] = bufArr[0][0];
    output[o + 5] = bufArr[1][0];
    output[o + 6] = uint(texArr[1].SampleLevel(samp, float2(0.5, 0.5), 0).x);
    output[o + 7] = uint(combined.SampleLevel(float2(0.5, 0.5), 0).x);
    output[o + 8] = cb.a;
    output[o + 9] = cb.b;
    output[o + 10] = uint(t.Load(int3(0, 0, 0)).x);
}
