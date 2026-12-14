#include "testing.h"

#include <vector>

using namespace rhi;
using namespace rhi::testing;

// Tests sampling cube and cube array textures with direction vectors.
// Each face is 2x2 texels and every texel holds a unique value (layer * 4 + texel index),
// so the tests check face selection, the (u, v) orientation on each face and the cube index.

static constexpr uint32_t kFaceSize = 2;
static constexpr uint32_t kFaceCount = 6;

struct Float3
{
    float x, y, z;
};

// Direction pointing at (s, t) in [-1, 1] on the given face (D3D/Vulkan cube map convention).
static Float3 faceDirection(uint32_t face, float s, float t)
{
    switch (face)
    {
    case 0:
        return {1.f, -t, -s}; // +X
    case 1:
        return {-1.f, -t, s}; // -X
    case 2:
        return {s, 1.f, t}; // +Y
    case 3:
        return {s, -1.f, -t}; // -Y
    case 4:
        return {s, -t, 1.f}; // +Z
    default:
        return {-s, -t, -1.f}; // -Z
    }
}

static void testSampleCube(IDevice* device, TextureType type, uint32_t arrayLength)
{
    bool isArray = type == TextureType::TextureCubeArray;
    uint32_t cubeCount = isArray ? arrayLength : 1;
    uint32_t layerCount = cubeCount * kFaceCount;

    // Fill each texel with a unique value.
    std::vector<float> texels(layerCount * kFaceSize * kFaceSize);
    for (size_t i = 0; i < texels.size(); i++)
        texels[i] = float(i);
    std::vector<SubresourceData> subresourceData(layerCount);
    for (uint32_t layer = 0; layer < layerCount; layer++)
        subresourceData[layer] = {&texels[layer * kFaceSize * kFaceSize], kFaceSize * sizeof(float), 0};

    TextureDesc textureDesc = {};
    textureDesc.type = type;
    textureDesc.size = {kFaceSize, kFaceSize, 1};
    textureDesc.arrayLength = arrayLength;
    textureDesc.mipCount = 1;
    textureDesc.format = Format::R32Float;
    textureDesc.usage = TextureUsage::ShaderResource;
    ComPtr<ITexture> texture;
    REQUIRE_CALL(device->createTexture(textureDesc, subresourceData.data(), texture.writeRef()));

    SamplerDesc samplerDesc = {};
    samplerDesc.minFilter = TextureFilteringMode::Point;
    samplerDesc.magFilter = TextureFilteringMode::Point;
    samplerDesc.mipFilter = TextureFilteringMode::Point;
    ComPtr<ISampler> sampler;
    REQUIRE_CALL(device->createSampler(samplerDesc, sampler.writeRef()));

    // Sample the center of every texel. Directions are scaled to check that the
    // coordinates are normalized by the major axis.
    std::vector<float> inputs; // float4 per sample
    std::vector<float> expected;
    for (uint32_t cube = 0; cube < cubeCount; cube++)
    {
        float scale = 1.f + cube;
        for (uint32_t face = 0; face < kFaceCount; face++)
        {
            for (uint32_t y = 0; y < kFaceSize; y++)
            {
                for (uint32_t x = 0; x < kFaceSize; x++)
                {
                    float s = 2.f * (x + 0.5f) / kFaceSize - 1.f;
                    float t = 2.f * (y + 0.5f) / kFaceSize - 1.f;
                    Float3 dir = faceDirection(face, s, t);
                    inputs.insert(inputs.end(), {dir.x * scale, dir.y * scale, dir.z * scale, float(cube)});
                    uint32_t layer = cube * kFaceCount + face;
                    expected.push_back(texels[(layer * kFaceSize + y) * kFaceSize + x]);
                }
            }
        }
    }
    uint32_t count = uint32_t(expected.size());

    ComPtr<IBuffer> inputBuffer;
    {
        BufferDesc desc = {};
        desc.size = count * 4 * sizeof(float);
        desc.elementSize = 4 * sizeof(float);
        desc.usage = BufferUsage::ShaderResource;
        REQUIRE_CALL(device->createBuffer(desc, inputs.data(), inputBuffer.writeRef()));
    }
    ComPtr<IBuffer> resultBuffer;
    {
        BufferDesc desc = {};
        desc.size = count * sizeof(float);
        desc.elementSize = sizeof(float);
        desc.usage = BufferUsage::UnorderedAccess | BufferUsage::CopySource;
        REQUIRE_CALL(device->createBuffer(desc, nullptr, resultBuffer.writeRef()));
    }

    ComPtr<IShaderProgram> shaderProgram;
    REQUIRE_CALL(loadProgram(
        device,
        "test-texture-sample-cube",
        isArray ? "sampleCubeArray" : "sampleCube",
        shaderProgram.writeRef()
    ));
    ComputePipelineDesc pipelineDesc = {};
    pipelineDesc.program = shaderProgram;
    ComPtr<IComputePipeline> pipeline;
    REQUIRE_CALL(device->createComputePipeline(pipelineDesc, pipeline.writeRef()));

    auto queue = device->getQueue(QueueType::Graphics);
    auto encoder = queue->createCommandEncoder();
    auto passEncoder = encoder->beginComputePass();
    auto rootObject = passEncoder->bindPipeline(pipeline);
    ShaderCursor cursor(rootObject);
    cursor["inputs"].setBinding(inputBuffer);
    cursor["results"].setBinding(resultBuffer);
    cursor["count"].setData(count);
    cursor["samplerState"].setBinding(sampler);
    cursor[isArray ? "textureCubeArray" : "textureCube"].setBinding(texture);
    passEncoder->dispatchCompute((count + 31) / 32, 1, 1);
    passEncoder->end();
    queue->submit(encoder->finish());
    queue->waitOnHost();

    compareComputeResult(device, resultBuffer, std::span<float>(expected));
}

GPU_TEST_CASE("texture-sample-cube", ALL)
{
    testSampleCube(device, TextureType::TextureCube, 1);
}

GPU_TEST_CASE("texture-sample-cube-array", ALL)
{
    testSampleCube(device, TextureType::TextureCubeArray, 1);
    testSampleCube(device, TextureType::TextureCubeArray, 2);
}
