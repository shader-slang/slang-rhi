// Parameters for test-shader-cursor.cpp: arrays of uniforms, a 2D resource array,
// an array of structs mixing resources and uniforms, and a matrix.

struct S
{
    Texture2D<float> t;
    float4 v;
};

uniform float4 values[4];
uniform StructuredBuffer<float> buffers[3][2];
uniform S structs[3];
uniform float4x4 m;
uniform RWStructuredBuffer<float> result;

[shader("compute")]
[numthreads(1, 1, 1)]
void computeMain()
{
    float sum = 0;
    for (int i = 0; i < 4; i++)
        sum += values[i].x;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 2; j++)
            sum += buffers[i][j][0];
    for (int i = 0; i < 3; i++)
        sum += structs[i].t.Load(int3(0, 0, 0)) + structs[i].v.x;
    sum += m[1][2];
    result[0] = sum;
}
