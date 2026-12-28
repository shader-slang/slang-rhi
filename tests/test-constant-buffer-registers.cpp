#include "testing.h"

#include <functional>

using namespace rhi;
using namespace rhi::testing;

namespace {

struct UInt4
{
    uint32_t x, y, z, w;
};

} // namespace

static void testConstantBufferRegisters(
    IDevice* device,
    const char* moduleName,
    const char* entryPointName,
    const std::function<void(ShaderCursor)>& setParameters,
    std::array<uint32_t, 4> expectedResult
)
{
    ComPtr<IShaderProgram> shaderProgram;
    REQUIRE_CALL(loadProgram(device, moduleName, entryPointName, shaderProgram.writeRef()));

    ComputePipelineDesc pipelineDesc = {};
    pipelineDesc.program = shaderProgram.get();
    ComPtr<IComputePipeline> pipeline;
    REQUIRE_CALL(device->createComputePipeline(pipelineDesc, pipeline.writeRef()));

    uint32_t initialData[] = {0, 0, 0, 0};
    BufferDesc bufferDesc = {};
    bufferDesc.size = sizeof(initialData);
    bufferDesc.elementSize = sizeof(uint32_t);
    bufferDesc.usage = BufferUsage::UnorderedAccess | BufferUsage::CopySource;
    bufferDesc.defaultState = ResourceState::UnorderedAccess;
    bufferDesc.memoryType = MemoryType::DeviceLocal;

    ComPtr<IBuffer> resultBuffer;
    REQUIRE_CALL(device->createBuffer(bufferDesc, initialData, resultBuffer.writeRef()));

    ComPtr<IShaderObject> rootObject;
    REQUIRE_CALL(device->createRootShaderObject(shaderProgram, rootObject.writeRef()));
    ShaderCursor cursor(rootObject);
    cursor["result"].setBinding(resultBuffer);
    setParameters(cursor);

    {
        auto queue = device->getQueue(QueueType::Graphics);
        auto commandEncoder = queue->createCommandEncoder();

        auto passEncoder = commandEncoder->beginComputePass();
        passEncoder->bindPipeline(pipeline, rootObject);
        passEncoder->dispatchCompute(1, 1, 1);
        passEncoder->end();

        queue->submit(commandEncoder->finish());
        queue->waitOnHost();
    }

    compareComputeResult(device, resultBuffer, expectedResult);
}

static void setGlobalParameters(ShaderCursor cursor)
{
    cursor["first"]["value"].setData(UInt4{11, 12, 13, 14});
    cursor["second"]["value"].setData(UInt4{21, 22, 23, 24});
    cursor["offset"].setData(uint32_t(100));
}

// The implicit constant buffer of the global uniforms takes a register before those of the explicit constant buffers.
// These tests check that each constant buffer still reaches the shader under its own name.

GPU_TEST_CASE("constant-buffer-global-uniform-first-unused", ALL)
{
    testConstantBufferRegisters(
        device,
        "test-constant-buffer-global-uniform",
        "computeSecond",
        setGlobalParameters,
        makeArray<uint32_t>(100u, 21u, 24u, 0u)
    );
}

GPU_TEST_CASE("constant-buffer-global-uniform", ALL)
{
    testConstantBufferRegisters(
        device,
        "test-constant-buffer-global-uniform",
        "computeBoth",
        setGlobalParameters,
        makeArray<uint32_t>(100u, 11u, 22u, 0u)
    );
}

GPU_TEST_CASE("constant-buffer-global-uniform-entry-point", ALL)
{
    testConstantBufferRegisters(
        device,
        "test-constant-buffer-global-uniform",
        "computeEntryPointUniform",
        [](ShaderCursor cursor)
        {
            setGlobalParameters(cursor);
            cursor["extra"].setData(uint32_t(51));
        },
        makeArray<uint32_t>(100u, 11u, 22u, 51u)
    );
}

// The explicit `register(b0)` of the first constant buffer moves the implicit one to a later register. The D3D11
// backend always binds the implicit buffer to register 0.

GPU_TEST_CASE("constant-buffer-explicit-register", D3D12)
{
    testConstantBufferRegisters(
        device,
        "test-constant-buffer-explicit-register",
        "computeBoth",
        setGlobalParameters,
        makeArray<uint32_t>(100u, 11u, 22u, 0u)
    );
}

// Two ranges of the root signature must not declare the same register, even when the shader uses neither buffer.
GPU_TEST_CASE("constant-buffer-explicit-register-unused", D3D12)
{
    testConstantBufferRegisters(
        device,
        "test-constant-buffer-explicit-register",
        "computeNeither",
        setGlobalParameters,
        makeArray<uint32_t>(100u, 0u, 0u, 0u)
    );
}

// An explicit space applies to the constant buffer and to those inside it, but not to its other resources.
GPU_TEST_CASE("constant-buffer-explicit-space", D3D12)
{
    uint32_t bufferData[] = {51, 52, 53, 54};
    BufferDesc bufferDesc = {};
    bufferDesc.size = sizeof(bufferData);
    bufferDesc.elementSize = sizeof(uint32_t);
    bufferDesc.usage = BufferUsage::ShaderResource;
    bufferDesc.defaultState = ResourceState::ShaderResource;

    ComPtr<IBuffer> buffer;
    REQUIRE_CALL(device->createBuffer(bufferDesc, bufferData, buffer.writeRef()));

    testConstantBufferRegisters(
        device,
        "test-constant-buffer-explicit-space",
        "computeMain",
        [&](ShaderCursor cursor)
        {
            cursor["outer"]["value"].setData(UInt4{31, 32, 33, 34});
            cursor["outer"]["buffer"].setBinding(buffer);
            cursor["outer"]["inner"]["value"].setData(UInt4{41, 42, 43, 44});
            cursor["offset"].setData(uint32_t(100));
        },
        makeArray<uint32_t>(100u, 31u, 52u, 43u)
    );
}

// D3D11 binds the inner constant buffer to the register of the outer one.
GPU_TEST_CASE("constant-buffer-nested", ALL & ~D3D11)
{
    testConstantBufferRegisters(
        device,
        "test-constant-buffer-nested",
        "computeMain",
        [](ShaderCursor cursor)
        {
            cursor["outer"]["value"].setData(UInt4{31, 32, 33, 34});
            cursor["outer"]["inner"]["value"].setData(UInt4{41, 42, 43, 44});
        },
        makeArray<uint32_t>(31u, 34u, 41u, 44u)
    );
}
