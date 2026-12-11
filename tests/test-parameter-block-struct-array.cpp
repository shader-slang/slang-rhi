#include "testing.h"

using namespace rhi;
using namespace rhi::testing;

namespace {

ComPtr<IBuffer> createUint4Buffer(IDevice* device, uint32_t value)
{
    uint32_t initialData[] = {value, value, value, value};
    BufferDesc bufferDesc = {};
    bufferDesc.size = sizeof(initialData);
    bufferDesc.format = Format::Undefined;
    bufferDesc.elementSize = sizeof(uint32_t) * 4;
    bufferDesc.usage = BufferUsage::ShaderResource | BufferUsage::CopyDestination | BufferUsage::CopySource;
    bufferDesc.defaultState = ResourceState::ShaderResource;
    bufferDesc.memoryType = MemoryType::DeviceLocal;
    ComPtr<IBuffer> buffer;
    REQUIRE_CALL(device->createBuffer(bufferDesc, (void*)initialData, buffer.writeRef()));
    return buffer;
}

} // namespace

// Each array element holds ordinary data (scale, bias) around a buffer binding. The binding and
// the ordinary data of every element must be written at the element stride of the target layout.
// Excluded: WebGPU (WGSL does not support arrays of resource types) and D3D11 (fxc requires literal indices
// into resource arrays, which the struct array is legalized to).
GPU_TEST_CASE("parameter-block-struct-array", D3D12 | Vulkan | Metal | CPU | CUDA)
{
    if (!device->hasFeature(Feature::ParameterBlock))
        SKIP("no support for parameter blocks");

    ComPtr<IShaderProgram> shaderProgram;
    REQUIRE_CALL(
        loadAndLinkProgram(device, "test-parameter-block-struct-array", "computeMain", shaderProgram.writeRef())
    );

    ComputePipelineDesc pipelineDesc = {};
    pipelineDesc.program = shaderProgram.get();
    ComPtr<IComputePipeline> pipeline;
    REQUIRE_CALL(device->createComputePipeline(pipelineDesc, pipeline.writeRef()));

    std::vector<ComPtr<IBuffer>> dataBuffers;
    for (uint32_t i = 0; i < 4; i++)
        dataBuffers.push_back(createUint4Buffer(device, 10 * (i + 1)));

    uint32_t zeros[4] = {};
    BufferDesc resultDesc = {};
    resultDesc.size = sizeof(zeros);
    resultDesc.format = Format::Undefined;
    resultDesc.elementSize = sizeof(uint32_t);
    resultDesc.usage = BufferUsage::ShaderResource | BufferUsage::UnorderedAccess | BufferUsage::CopyDestination |
                       BufferUsage::CopySource;
    resultDesc.defaultState = ResourceState::UnorderedAccess;
    resultDesc.memoryType = MemoryType::DeviceLocal;
    ComPtr<IBuffer> resultBuffer;
    REQUIRE_CALL(device->createBuffer(resultDesc, zeros, resultBuffer.writeRef()));

    ComPtr<IShaderObject> rootObject;
    REQUIRE_CALL(device->createRootShaderObject(shaderProgram, rootObject.writeRef()));
    ShaderCursor cursor(rootObject);
    cursor["resultBuffer"].setBinding(resultBuffer);
    for (uint32_t i = 0; i < 4; i++)
    {
        auto elem = cursor["block"]["elems"][i];
        elem["scale"].setData(i + 2);
        elem["data"].setBinding(dataBuffers[i]);
        elem["bias"].setData(1000 * i);
    }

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

    // value[i] * scale[i] + bias[i] with value = 10*(i+1), scale = i+2, bias = 1000*i
    compareComputeResult(device, resultBuffer, makeArray<uint32_t>(20u, 1060u, 2120u, 3200u));
}
