// test-storage-texture-read-write.slang - Reads and writes a four-component storage texture.
// On WebGPU this requires the "texture-formats-tier2" feature, as core WebGPU only allows
// read-write access for the r32 formats.

uniform float value;
uniform RWTexture2D<float4> texture;

[shader("compute")]
[numthreads(4, 4, 1)]
void computeMain(uint3 tid: SV_DispatchThreadID)
{
    texture[tid.xy] = texture[tid.xy] * 2.0 + float4(value, 0.0, 0.0, 1.0);
}
