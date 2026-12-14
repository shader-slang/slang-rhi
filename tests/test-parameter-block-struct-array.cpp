#include "testing.h"

using namespace rhi;
using namespace rhi::testing;

// These tests cover arrays of structs that mix ordinary data and resources inside a ParameterBlock.
// On Metal, argument buffers interleave each struct's resources with its ordinary data, so the resources
// and the ordinary data of every element must be written at the element stride of the argument buffer layout.
//
// Excluded backends:
// - WebGPU: WGSL does not support arrays of resource types.
// - D3D11: the struct arrays are legalized to resource arrays, and fxc requires literal indices into those.

namespace {

ComPtr<IBuffer> createStructuredBuffer(IDevice* device, const void* data, size_t size, size_t elementSize)
{
    BufferDesc bufferDesc = {};
    bufferDesc.size = size;
    bufferDesc.format = Format::Undefined;
    bufferDesc.elementSize = elementSize;
    bufferDesc.usage = BufferUsage::ShaderResource | BufferUsage::CopyDestination | BufferUsage::CopySource;
    bufferDesc.defaultState = ResourceState::ShaderResource;
    bufferDesc.memoryType = MemoryType::DeviceLocal;
    ComPtr<IBuffer> buffer;
    REQUIRE_CALL(device->createBuffer(bufferDesc, data, buffer.writeRef()));
    return buffer;
}

ComPtr<IBuffer> createResultBuffer(IDevice* device, uint32_t count)
{
    std::vector<uint32_t> zeros(count, 0);
    BufferDesc bufferDesc = {};
    bufferDesc.size = count * sizeof(uint32_t);
    bufferDesc.format = Format::Undefined;
    bufferDesc.elementSize = sizeof(uint32_t);
    bufferDesc.usage = BufferUsage::ShaderResource | BufferUsage::UnorderedAccess | BufferUsage::CopyDestination |
                       BufferUsage::CopySource;
    bufferDesc.defaultState = ResourceState::UnorderedAccess;
    bufferDesc.memoryType = MemoryType::DeviceLocal;
    ComPtr<IBuffer> buffer;
    REQUIRE_CALL(device->createBuffer(bufferDesc, zeros.data(), buffer.writeRef()));
    return buffer;
}

ComPtr<IComputePipeline> createPipeline(IDevice* device, const char* moduleName, ComPtr<IShaderProgram>& outProgram)
{
    REQUIRE_CALL(loadAndLinkProgram(device, moduleName, "computeMain", outProgram.writeRef()));
    ComputePipelineDesc pipelineDesc = {};
    pipelineDesc.program = outProgram.get();
    ComPtr<IComputePipeline> pipeline;
    REQUIRE_CALL(device->createComputePipeline(pipelineDesc, pipeline.writeRef()));
    return pipeline;
}

// Dispatches one workgroup of a single thread per array element. The shaders index the resource arrays with the
// group ID, so the index is uniform within each workgroup and no NonUniformResourceIndex is needed.
void dispatch(IDevice* device, IComputePipeline* pipeline, IShaderObject* rootObject, uint32_t elementCount)
{
    auto queue = device->getQueue(QueueType::Graphics);
    auto commandEncoder = queue->createCommandEncoder();
    auto passEncoder = commandEncoder->beginComputePass();
    passEncoder->bindPipeline(pipeline, rootObject);
    passEncoder->dispatchCompute(elementCount, 1, 1);
    passEncoder->end();
    queue->submit(commandEncoder->finish());
    queue->waitOnHost();
}

} // namespace

// Each array element holds ordinary data (scale, bias) around a buffer binding.
GPU_TEST_CASE("parameter-block-struct-array", D3D12 | Vulkan | Metal | CPU | CUDA)
{
    if (!device->hasFeature(Feature::ParameterBlock))
        SKIP("no support for parameter blocks");

    ComPtr<IShaderProgram> shaderProgram;
    ComPtr<IComputePipeline> pipeline = createPipeline(device, "test-parameter-block-struct-array", shaderProgram);

    std::vector<ComPtr<IBuffer>> dataBuffers;
    for (uint32_t i = 0; i < 4; i++)
    {
        uint32_t value = 10 * (i + 1);
        uint32_t data[] = {value, value, value, value};
        dataBuffers.push_back(createStructuredBuffer(device, data, sizeof(data), sizeof(data)));
    }
    ComPtr<IBuffer> resultBuffer = createResultBuffer(device, 4);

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

    dispatch(device, pipeline, rootObject, 4);

    // value[i] * scale[i] + bias[i] with value = 10*(i+1), scale = i+2, bias = 1000*i
    compareComputeResult(device, resultBuffer, makeArray<uint32_t>(20u, 1060u, 2120u, 3200u));
}

// A 2D array of structs with two buffer bindings per element, and ordinary data before and after the array.
// TODO: Vulkan is excluded because Slang drops the descriptor bindings of 2D resource arrays in SPIR-V:
// https://github.com/shader-slang/slang/issues/15056
GPU_TEST_CASE("parameter-block-struct-array-nested", D3D12 | Metal | CPU | CUDA)
{
    if (!device->hasFeature(Feature::ParameterBlock))
        SKIP("no support for parameter blocks");

    ComPtr<IShaderProgram> shaderProgram;
    ComPtr<IComputePipeline> pipeline =
        createPipeline(device, "test-parameter-block-struct-array-nested", shaderProgram);

    std::vector<ComPtr<IBuffer>> buffers0;
    std::vector<ComPtr<IBuffer>> buffers1;
    for (uint32_t k = 0; k < 6; k++)
    {
        uint32_t value0 = 10 * (k + 1);
        uint32_t value1 = 100 * (k + 1);
        buffers0.push_back(createStructuredBuffer(device, &value0, sizeof(value0), sizeof(value0)));
        buffers1.push_back(createStructuredBuffer(device, &value1, sizeof(value1), sizeof(value1)));
    }
    ComPtr<IBuffer> resultBuffer = createResultBuffer(device, 6);

    ComPtr<IShaderObject> rootObject;
    REQUIRE_CALL(device->createRootShaderObject(shaderProgram, rootObject.writeRef()));
    ShaderCursor cursor(rootObject);
    cursor["resultBuffer"].setBinding(resultBuffer);
    cursor["block"]["header"].setData(7u);
    cursor["block"]["footer"].setData(50000u);
    for (uint32_t i = 0; i < 2; i++)
    {
        for (uint32_t j = 0; j < 3; j++)
        {
            uint32_t k = i * 3 + j;
            auto elem = cursor["block"]["elems"][i][j];
            elem["a"].setData(k + 1);
            elem["buf0"].setBinding(buffers0[k]);
            elem["b"].setData(2u);
            elem["buf1"].setBinding(buffers1[k]);
            elem["c"].setData(1000 * k);
        }
    }

    dispatch(device, pipeline, rootObject, 6);

    // buf0[k] * a[k] + buf1[k] * b[k] + c[k] + header + footer
    // with buf0 = 10*(k+1), a = k+1, buf1 = 100*(k+1), b = 2, c = 1000*k, header = 7, footer = 50000
    compareComputeResult(device, resultBuffer, makeArray<uint32_t>(50217u, 51447u, 52697u, 53967u, 55257u, 56567u));
}

// Each array element holds ordinary data (scale, bias) around a constant buffer, which is a sub-object
// with its own argument buffer on Metal.
// TODO: Constant buffers in arrays of structs are broken on other backends: CPU crashes when binding,
// D3D12 crashes when creating the pipeline or root object, Vulkan fails pipeline layout validation
// (VUID-VkComputePipelineCreateInfo-layout-07991).
GPU_TEST_CASE("parameter-block-struct-array-cb", Metal)
{
    if (!device->hasFeature(Feature::ParameterBlock))
        SKIP("no support for parameter blocks");

    ComPtr<IShaderProgram> shaderProgram;
    ComPtr<IComputePipeline> pipeline = createPipeline(device, "test-parameter-block-struct-array-cb", shaderProgram);

    ComPtr<IBuffer> resultBuffer = createResultBuffer(device, 4);

    ComPtr<IShaderObject> rootObject;
    REQUIRE_CALL(device->createRootShaderObject(shaderProgram, rootObject.writeRef()));
    ShaderCursor cursor(rootObject);
    cursor["resultBuffer"].setBinding(resultBuffer);
    for (uint32_t i = 0; i < 4; i++)
    {
        auto elem = cursor["block"]["elems"][i];
        elem["scale"].setData(i + 2);
        elem["inner"]["value"].setData(10 * (i + 1));
        elem["bias"].setData(1000 * i);
    }

    dispatch(device, pipeline, rootObject, 4);

    // inner.value[i] * scale[i] + bias[i] with inner.value = 10*(i+1), scale = i+2, bias = 1000*i
    compareComputeResult(device, resultBuffer, makeArray<uint32_t>(20u, 1060u, 2120u, 3200u));
}

// Each array element holds ordinary data (scale, bias) around a texture and a sampler.
GPU_TEST_CASE("parameter-block-struct-array-texture", D3D12 | Vulkan | Metal)
{
    if (device->getDeviceType() == DeviceType::Vulkan && SLANG_APPLE_FAMILY)
        SKIP("not supported on MoltenVK");
    if (!device->hasFeature(Feature::ParameterBlock))
        SKIP("no support for parameter blocks");

    ComPtr<IShaderProgram> shaderProgram;
    ComPtr<IComputePipeline> pipeline =
        createPipeline(device, "test-parameter-block-struct-array-texture", shaderProgram);

    std::vector<ComPtr<ITexture>> textures;
    for (uint32_t i = 0; i < 4; i++)
    {
        TextureDesc textureDesc = {};
        textureDesc.type = TextureType::Texture2D;
        textureDesc.format = Format::RGBA32Float;
        textureDesc.size = {1, 1, 1};
        textureDesc.mipCount = 1;
        textureDesc.memoryType = MemoryType::DeviceLocal;
        textureDesc.usage = TextureUsage::ShaderResource | TextureUsage::CopyDestination;
        textureDesc.defaultState = ResourceState::ShaderResource;
        float value = float(i + 1);
        float data[] = {value, value, value, value};
        SubresourceData subresourceData = {data, sizeof(data), sizeof(data)};
        ComPtr<ITexture> texture;
        REQUIRE_CALL(device->createTexture(textureDesc, &subresourceData, texture.writeRef()));
        textures.push_back(texture);
    }

    ComPtr<ISampler> sampler;
    {
        SamplerDesc samplerDesc = {};
        samplerDesc.minFilter = TextureFilteringMode::Point;
        samplerDesc.magFilter = TextureFilteringMode::Point;
        samplerDesc.mipFilter = TextureFilteringMode::Point;
        REQUIRE_CALL(device->createSampler(samplerDesc, sampler.writeRef()));
    }

    ComPtr<IBuffer> resultBuffer = createResultBuffer(device, 4);

    ComPtr<IShaderObject> rootObject;
    REQUIRE_CALL(device->createRootShaderObject(shaderProgram, rootObject.writeRef()));
    ShaderCursor cursor(rootObject);
    cursor["resultBuffer"].setBinding(resultBuffer);
    for (uint32_t i = 0; i < 4; i++)
    {
        auto elem = cursor["block"]["elems"][i];
        elem["scale"].setData(float(i + 2));
        elem["tex"].setBinding(textures[i]);
        elem["samp"].setBinding(sampler);
        elem["bias"].setData(100.f * i);
    }

    dispatch(device, pipeline, rootObject, 4);

    // (load + sample) * scale[i] + bias[i] with texel = i+1, scale = i+2, bias = 100*i
    compareComputeResult(device, resultBuffer, makeArray<float>(4.f, 112.f, 224.f, 340.f));
}
