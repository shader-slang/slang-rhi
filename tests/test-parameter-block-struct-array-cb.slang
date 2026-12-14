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
[numthreads(1, 1, 1)]
void computeMain(uint3 gid : SV_GroupID)
{
    Elem e = block.elems[gid.x];
    resultBuffer[gid.x] = e.inner.value * e.scale + e.bias;
}
