// xyz: direction, w: cube index (cube arrays only)
uniform StructuredBuffer<float4> inputs;
uniform RWStructuredBuffer<float> results;
uniform uint count;
uniform SamplerState samplerState;

uniform TextureCube<float> textureCube;
uniform TextureCubeArray<float> textureCubeArray;

[shader("compute")]
[numthreads(32, 1, 1)]
void sampleCube(uint tid: SV_DispatchThreadID)
{
    if (tid >= count)
        return;
    results[tid] = textureCube.SampleLevel(samplerState, inputs[tid].xyz, 0);
}

[shader("compute")]
[numthreads(32, 1, 1)]
void sampleCubeArray(uint tid: SV_DispatchThreadID)
{
    if (tid >= count)
        return;
    results[tid] = textureCubeArray.SampleLevel(samplerState, inputs[tid], 0);
}
