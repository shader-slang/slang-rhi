struct Params
{
    uint4 value;
};

ConstantBuffer<Params> first : register(b0);
ConstantBuffer<Params> second;
uniform uint offset;
RWStructuredBuffer<uint> result;

[shader("compute")]
[numthreads(1, 1, 1)]
void computeBoth()
{
    result[0] = offset;
    result[1] = first.value.x;
    result[2] = second.value.y;
}

[shader("compute")]
[numthreads(1, 1, 1)]
void computeNeither()
{
    result[0] = offset;
}
