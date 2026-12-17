// test-storage-texture-small-formats.slang - Write-only storage textures in the formats that
// WebGPU's "texture-formats-tier1" feature makes usable as storage (r8unorm, rg8unorm, r16unorm).
// Each texel is the sampled source texel plus a uniform value.

uniform float value;

[format("r8")]
uniform WTexture2D<float> outR8;
uniform Texture2D<float> inR8;

[shader("compute")]
[numthreads(4, 4, 1)]
void writeR8(uint3 tid: SV_DispatchThreadID)
{
    outR8.Store(tid.xy, inR8.Load(int3(tid.xy, 0)) + value);
}

[format("rg8")]
uniform WTexture2D<float2> outRG8;
uniform Texture2D<float2> inRG8;

[shader("compute")]
[numthreads(4, 4, 1)]
void writeRG8(uint3 tid: SV_DispatchThreadID)
{
    outRG8.Store(tid.xy, inRG8.Load(int3(tid.xy, 0)) + float2(value, 2.0 * value));
}

[format("r16")]
uniform WTexture2D<float> outR16;
uniform Texture2D<float> inR16;

[shader("compute")]
[numthreads(4, 4, 1)]
void writeR16(uint3 tid: SV_DispatchThreadID)
{
    outR16.Store(tid.xy, inR16.Load(int3(tid.xy, 0)) + value);
}
