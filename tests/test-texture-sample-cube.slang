// xyz: direction, w: cube index (cube arrays only)
uniform StructuredBuffer<float4> inputs;
// mip level relative to the view
uniform StructuredBuffer<float> levels;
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
    results[tid] = textureCube.SampleLevel(samplerState, inputs[tid].xyz, levels[tid]);
}

[shader("compute")]
[numthreads(32, 1, 1)]
void sampleCubeArray(uint tid: SV_DispatchThreadID)
{
    if (tid >= count)
        return;
    results[tid] = textureCubeArray.SampleLevel(samplerState, inputs[tid], levels[tid]);
}
