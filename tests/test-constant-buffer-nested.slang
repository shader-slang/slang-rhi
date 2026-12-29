struct Inner
{
    uint4 value;
};

struct Outer
{
    uint4 value;
    ConstantBuffer<Inner> inner;
};

ConstantBuffer<Outer> outer;
RWStructuredBuffer<uint> result;

[shader("compute")]
[numthreads(1, 1, 1)]
void computeMain()
{
    result[0] = outer.value.x;
    result[1] = outer.value.w;
    result[2] = outer.inner.value.x;
    result[3] = outer.inner.value.w;
}
