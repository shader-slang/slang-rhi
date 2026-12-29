struct Params
{
    uint4 value;
};

struct Outer
{
    uint4 value;
    ConstantBuffer<Params> elements[2];
    ConstantBuffer<Params> last;
};

ConstantBuffer<Outer> buffer;
ParameterBlock<Outer> block;
RWStructuredBuffer<uint> result;

void writeResult(uint4 value)
{
    for (uint i = 0; i < 4; ++i)
        result[i] = value[i];
}

[shader("compute")]
[numthreads(1, 1, 1)]
void computeBuffer()
{
    writeResult(uint4(
        buffer.value.x,
        buffer.elements[0].value.y,
        buffer.elements[1].value.z,
        buffer.last.value.w));
}

[shader("compute")]
[numthreads(1, 1, 1)]
void computeBlock()
{
    writeResult(uint4(
        block.value.x,
        block.elements[0].value.y,
        block.elements[1].value.z,
        block.last.value.w));
}
