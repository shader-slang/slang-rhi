struct Params
{
    uint4 value;
};

ConstantBuffer<Params> elements[3];
RWStructuredBuffer<uint> result;

[shader("compute")]
[numthreads(1, 1, 1)]
void computeMain()
{
    result[0] = elements[0].value.x;
    result[1] = elements[1].value.y;
    result[2] = elements[2].value.z;
}
