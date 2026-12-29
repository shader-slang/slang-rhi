struct Inner
{
    uint4 value;
};

struct Outer
{
    uint4 value;
    StructuredBuffer<uint> buffer;
    ConstantBuffer<Inner> inner;
};

ConstantBuffer<Outer> outer : register(b0, space3);
uniform uint offset;
RWStructuredBuffer<uint> result;

[shader("compute")]
[numthreads(1, 1, 1)]
void computeMain()
{
    result[0] = offset;
    result[1] = outer.value.x;
    result[2] = outer.buffer[1];
    result[3] = outer.inner.value.z;
}
