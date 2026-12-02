// Q5a: acceleration structure through a mapped binding (descriptor written via vkWriteResourceDescriptorsEXT).
[[vk::binding(0, 0)]] RWStructuredBuffer<uint> output;
[[vk::binding(1, 0)]] RaytracingAccelerationStructure scene;

[shader("compute")]
[numthreads(1, 1, 1)]
void main()
{
    RayDesc ray;
    ray.Origin = float3(0.25, 0.25, -1);
    ray.Direction = float3(0, 0, 1);
    ray.TMin = 0;
    ray.TMax = 100;
    RayQuery<RAY_FLAG_NONE> q;
    q.TraceRayInline(scene, RAY_FLAG_NONE, 0xff, ray);
    q.Proceed();
    output[0] = q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 1 : 0;
}
