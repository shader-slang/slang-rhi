struct Params
{
    uint4 value;
};

ConstantBuffer<Params> elements[2];
ConstantBuffer<Params> last;
uniform uint offset;
RWStructuredBuffer<uint> result;

[shader("compute")]
[numthreads(1, 1, 1)]
void computeAll()
{
    result[0] = offset;
    result[1] = elements[0].value.x;
    result[2] = elements[1].value.y;
    result[3] = last.value.z;
}

[shader("compute")]
[numthreads(1, 1, 1)]
void computeLast()
{
    result[0] = offset;
    result[1] = last.value.x;
    result[2] = last.value.w;
}
