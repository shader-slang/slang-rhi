#include "testing.h"

#include <vector>

using namespace rhi;
using namespace rhi::testing;

// Tests sampling cube and cube array textures with direction vectors.
// Each face is 2x2 texels at the last mip level and every texel of the texture holds a unique value,
// so the tests check face selection, the (u, v) orientation on each face, the cube index and the mip level.

static constexpr uint32_t kLastMipFaceSize = 2;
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

// Samples a view of the mip levels from firstMip to the last one, at each of its levels.
static void testSampleCube(
    IDevice* device,
    TextureType type,
    uint32_t arrayLength,
    uint32_t mipCount = 1,
    uint32_t firstMip = 0
)
{
    bool isArray = type == TextureType::TextureCubeArray;
    uint32_t cubeCount = isArray ? arrayLength : 1;
    uint32_t layerCount = cubeCount * kFaceCount;
    uint32_t faceSize = kLastMipFaceSize << (mipCount - 1);

    // Fill each texel with a unique value.
    std::vector<std::vector<float>> texels(layerCount * mipCount);
    std::vector<SubresourceData> subresourceData(texels.size());
    float nextValue = 0.f;
    for (uint32_t layer = 0; layer < layerCount; layer++)
    {
        for (uint32_t mip = 0; mip < mipCount; mip++)
        {
            uint32_t mipSize = faceSize >> mip;
            uint32_t subresource = layer * mipCount + mip;
            texels[subresource].resize(mipSize * mipSize);
            for (float& texel : texels[subresource])
                texel = nextValue++;
            subresourceData[subresource] = {texels[subresource].data(), mipSize * sizeof(float), 0};
        }
    }

    TextureDesc textureDesc = {};
    textureDesc.type = type;
    textureDesc.size = {faceSize, faceSize, 1};
    textureDesc.arrayLength = arrayLength;
    textureDesc.mipCount = mipCount;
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

    ComPtr<ITextureView> view;
    if (firstMip == 0)
    {
        REQUIRE_CALL(texture->getDefaultView(view.writeRef()));
    }
    else
    {
        TextureViewDesc viewDesc = {};
        viewDesc.subresourceRange.mip = firstMip;
        // CUDA samples with the sampler of the view and ignores the sampler binding.
        viewDesc.sampler = sampler;
        REQUIRE_CALL(texture->createView(viewDesc, view.writeRef()));
    }

    // Sample the center of every texel. Directions are scaled to check that the
    // coordinates are normalized by the major axis.
    std::vector<float> inputs; // float4 per sample
    std::vector<float> levels;
    std::vector<float> expected;
    for (uint32_t cube = 0; cube < cubeCount; cube++)
    {
        float scale = 1.f + cube;
        for (uint32_t face = 0; face < kFaceCount; face++)
        {
            for (uint32_t mip = firstMip; mip < mipCount; mip++)
            {
                uint32_t mipSize = faceSize >> mip;
                uint32_t subresource = (cube * kFaceCount + face) * mipCount + mip;
                for (uint32_t y = 0; y < mipSize; y++)
                {
                    for (uint32_t x = 0; x < mipSize; x++)
                    {
                        float s = 2.f * (x + 0.5f) / mipSize - 1.f;
                        float t = 2.f * (y + 0.5f) / mipSize - 1.f;
                        Float3 dir = faceDirection(face, s, t);
                        inputs.insert(inputs.end(), {dir.x * scale, dir.y * scale, dir.z * scale, float(cube)});
                        levels.push_back(float(mip - firstMip));
                        expected.push_back(texels[subresource][y * mipSize + x]);
                    }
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
    ComPtr<IBuffer> levelBuffer;
    {
        BufferDesc desc = {};
        desc.size = count * sizeof(float);
        desc.elementSize = sizeof(float);
        desc.usage = BufferUsage::ShaderResource;
        REQUIRE_CALL(device->createBuffer(desc, levels.data(), levelBuffer.writeRef()));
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
    cursor["levels"].setBinding(levelBuffer);
    cursor["results"].setBinding(resultBuffer);
    cursor["count"].setData(count);
    cursor["samplerState"].setBinding(sampler);
    cursor[isArray ? "textureCubeArray" : "textureCube"].setBinding(view);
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

// The CPU backend ignores the subresource range of a view when sampling.
GPU_TEST_CASE("texture-sample-cube-view-mips", ALL & ~CPU)
{
    testSampleCube(device, TextureType::TextureCube, 1, 3, 1);
}

GPU_TEST_CASE("texture-sample-cube-array-view-mips", ALL & ~CPU)
{
    testSampleCube(device, TextureType::TextureCubeArray, 1, 3, 1);
    testSampleCube(device, TextureType::TextureCubeArray, 2, 3, 1);
}

// A CUDA texture object always reads all faces of a cube that is not an array.
GPU_TEST_CASE("texture-view-cube-faces", CUDA)
{
    TextureDesc textureDesc = {};
    textureDesc.type = TextureType::TextureCube;
    textureDesc.size = {4, 4, 1};
    textureDesc.mipCount = 2;
    textureDesc.format = Format::R32Float;
    textureDesc.usage = TextureUsage::ShaderResource;
    ComPtr<ITexture> texture;
    REQUIRE_CALL(device->createTexture(textureDesc, nullptr, texture.writeRef()));

    SubresourceRange partialRanges[] = {{0, 1, 0, kAllMips}, {2, kAllLayers, 0, kAllMips}, {0, 5, 1, 1}};
    for (const SubresourceRange& range : partialRanges)
    {
        TextureViewDesc viewDesc = {};
        viewDesc.subresourceRange = range;
        ComPtr<ITextureView> view;
        CHECK(texture->createView(viewDesc, view.writeRef()) == SLANG_E_NOT_AVAILABLE);
        CHECK(!view);
    }

    TextureViewDesc viewDesc = {};
    viewDesc.subresourceRange = {0, kFaceCount, 1, 1};
    ComPtr<ITextureView> view;
    CHECK_CALL(texture->createView(viewDesc, view.writeRef()));
}
