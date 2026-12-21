// Multiplies an M x K float16 matrix with a K-element float16 vector and adds an M-element float16 bias,
// using cooperative vectors. There is one entry point per matrix layout, since the layout must be a
// compile-time constant.

static const int K = 16;
static const int M = 8;

ByteAddressBuffer inputBuffer;
ByteAddressBuffer matrixBuffer;
ByteAddressBuffer biasBuffer;
RWStructuredBuffer<float> resultBuffer;

CoopVec<half, K> loadInput()
{
    CoopVec<half, K> input;
    for (int i = 0; i < K; ++i)
        input[i] = inputBuffer.Load<half>(i * 2);
    return input;
}

void storeResult(CoopVec<half, M> result)
{
    for (int i = 0; i < M; ++i)
        resultBuffer[i] = float(result[i]);
}

[shader("compute")]
[numthreads(1, 1, 1)]
void mulAddRowMajor()
{
    let result = coopVecMatMulAdd<half, M>(
        loadInput(),
        CoopVecComponentType.Float16,
        matrixBuffer,
        0,
        CoopVecComponentType.Float16,
        biasBuffer,
        0,
        CoopVecComponentType.Float16,
        CoopVecMatrixLayout.RowMajor,
        false,
        K * 2
    );
    storeResult(result);
}

[shader("compute")]
[numthreads(1, 1, 1)]
void mulAddInferencingOptimal()
{
    let result = coopVecMatMulAdd<half, M>(
        loadInput(),
        CoopVecComponentType.Float16,
        matrixBuffer,
        0,
        CoopVecComponentType.Float16,
        biasBuffer,
        0,
        CoopVecComponentType.Float16,
        CoopVecMatrixLayout.InferencingOptimal,
        false,
        0
    );
    storeResult(result);
}
