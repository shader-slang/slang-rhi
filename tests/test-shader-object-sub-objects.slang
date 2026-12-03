// Parameters for test-shader-object-sub-objects.cpp: a 2D array of structured buffers and a
// single structured buffer, 7 structured buffers in total, and a constant buffer, whose
// sub-object is always created with the root object.

struct Params
{
    float scale;
};

uniform StructuredBuffer<float> buffers[3][2];
uniform RWStructuredBuffer<float> result;
uniform ConstantBuffer<Params> params;

[shader("compute")]
[numthreads(1, 1, 1)]
void computeMain()
{
    float sum = 0;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 2; j++)
            sum += buffers[i][j][0];
    result[0] = sum * params.scale;
}
