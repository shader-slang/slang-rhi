// Array of structs that mix ordinary data and constant buffers (sub-objects) inside a ParameterBlock.
// On Metal the argument buffer interleaves each element's constant buffer address with its ordinary data.

struct Inner
{
    uint value;
}

struct Elem
{
    uint scale;
    ConstantBuffer<Inner> inner;
    uint bias;
}

struct Block
{
    Elem elems[4];
}

ParameterBlock<Block> block;

RWStructuredBuffer<uint> resultBuffer;

[shader("compute")]
[numthreads(4, 1, 1)]
void computeMain(uint3 tid : SV_DispatchThreadID)
{
    Elem e = block.elems[tid.x];
    resultBuffer[tid.x] = e.inner.value * e.scale + e.bias;
}
