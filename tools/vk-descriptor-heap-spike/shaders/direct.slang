// Q6 + Q5b: Slang direct heap indexing (-capability spvDescriptorHeapEXT) mixed with set/binding parameters.
struct Handles
{
    StructuredBuffer<uint>.Handle buf;
    Texture2D<float4>.Handle tex;
    SamplerState.Handle samp;
    Sampler2D<float4>.Handle comb;
#ifdef WITH_AS
    RaytracingAccelerationStructure.Handle scene;
#endif
};

[[vk::binding(0, 0)]] RWStructuredBuffer<uint> output;
[[vk::binding(1, 0)]] ConstantBuffer<Handles> h;

[shader("compute")]
[numthreads(1, 1, 1)]
void main()
{
    output[0] = h.buf[0];
    output[1] = uint(h.tex.Load(int3(0, 0, 0)).x);
    output[2] = uint(h.tex.SampleLevel(h.samp, float2(0.5, 0.5), 0).x);
    output[3] = uint(h.comb.SampleLevel(float2(0.5, 0.5), 0).x);
#ifdef WITH_AS
    RayDesc ray;
    ray.Origin = float3(0.25, 0.25, -1);
    ray.Direction = float3(0, 0, 1);
    ray.TMin = 0;
    ray.TMax = 100;
    RayQuery<RAY_FLAG_NONE> q;
    q.TraceRayInline(h.scene, RAY_FLAG_NONE, 0xff, ray);
    q.Proceed();
    output[4] = q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 1 : 0;
#endif
}
