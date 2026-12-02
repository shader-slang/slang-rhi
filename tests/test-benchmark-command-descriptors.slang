// Descriptor-heavy variant of test-benchmark-command: 65 descriptors per dispatch.

struct ManyBuffersData
{
    StructuredBuffer<float> inputs[64];
    RWStructuredBuffer<float> res;
    int count;
}
ParameterBlock<ManyBuffersData> data;

[shader("compute")]
[numthreads(32, 1, 1)]
void sumKernel(uint3 thread: SV_DispatchThreadID)
{
    if (thread.x < data.count)
    {
        float sum = 0;
        [ForceUnroll]
        for (int i = 0; i < 64; i++)
            sum += data.inputs[i][thread.x];
        data.res[thread.x] = sum;
    }
}
