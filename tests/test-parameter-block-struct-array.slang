// Array of structs that mix ordinary data and resources inside a ParameterBlock.
// On Metal the argument buffer interleaves each element's resource with its ordinary data.

struct Elem
{
    uint scale;
    StructuredBuffer<uint4> data;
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
    resultBuffer[gid.x] = e.data[0].x * e.scale + e.bias;
}
