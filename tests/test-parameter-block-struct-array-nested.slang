// Nested array of structs with several resources per element and ordinary data around the array.
// On Metal the argument buffer interleaves each element's resources with its ordinary data.

struct Elem
{
    uint a;
    StructuredBuffer<uint> buf0;
    uint b;
    StructuredBuffer<uint> buf1;
    uint c;
}

struct Block
{
    uint header;
    Elem elems[2][3];
    uint footer;
}

ParameterBlock<Block> block;

RWStructuredBuffer<uint> resultBuffer;

[shader("compute")]
[numthreads(1, 1, 1)]
void computeMain(uint3 gid : SV_GroupID)
{
    Elem e = block.elems[gid.x / 3][gid.x % 3];
    resultBuffer[gid.x] = e.buf0[0] * e.a + e.buf1[0] * e.b + e.c + block.header + block.footer;
}
