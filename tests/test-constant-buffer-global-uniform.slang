struct Params
{
    uint4 value;
};

ConstantBuffer<Params> first;
ConstantBuffer<Params> second;
uniform uint offset;
RWStructuredBuffer<uint> result;

// Does not use `first`, so a root signature that shifts the register of `second` still declares every register that
// this entry point uses.
[shader("compute")]
[numthreads(1, 1, 1)]
void computeSecond()
{
    result[0] = offset;
    result[1] = second.value.x;
    result[2] = second.value.w;
}

[shader("compute")]
[numthreads(1, 1, 1)]
void computeBoth()
{
    result[0] = offset;
    result[1] = first.value.x;
    result[2] = second.value.y;
}

// The constant buffer of the entry point parameters follows those of the global scope.
[shader("compute")]
[numthreads(1, 1, 1)]
void computeEntryPointUniform(uniform uint extra)
{
    result[0] = offset;
    result[1] = first.value.x;
    result[2] = second.value.y;
    result[3] = extra;
}
