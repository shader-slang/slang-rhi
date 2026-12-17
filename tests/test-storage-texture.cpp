#include "testing.h"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace rhi;
using namespace rhi::testing;

// Writes a write-only storage texture with a declared format and updates a read-write storage
// texture whose format is inferred from its element type. The shader also uses uniform data.
GPU_TEST_CASE("storage-texture-write", D3D12 | Vulkan | Metal | WGPU)
{
    ComPtr<IShaderProgram> shaderProgram;
    REQUIRE_CALL(loadProgram(device, "test-storage-texture", "computeMain", shaderProgram.writeRef()));

    ComputePipelineDesc pipelineDesc = {};
    pipelineDesc.program = shaderProgram.get();
    ComPtr<IComputePipeline> pipeline;
    REQUIRE_CALL(device->createComputePipeline(pipelineDesc, pipeline.writeRef()));

    const uint32_t size = 4;

    TextureDesc textureDesc = {};
    textureDesc.type = TextureType::Texture2D;
    textureDesc.size = {size, size, 1};
    textureDesc.mipCount = 1;
    textureDesc.format = Format::RGBA16Float;
    textureDesc.usage = TextureUsage::UnorderedAccess | TextureUsage::CopySource;
    ComPtr<ITexture> writeOnly;
    REQUIRE_CALL(device->createTexture(textureDesc, nullptr, writeOnly.writeRef()));

    float initialData[size * size];
    for (uint32_t i = 0; i < size * size; ++i)
        initialData[i] = float(i);
    SubresourceData subresourceData = {initialData, size * sizeof(float), 0};
    textureDesc.format = Format::R32Float;
    textureDesc.usage = TextureUsage::UnorderedAccess | TextureUsage::CopySource | TextureUsage::CopyDestination;
    ComPtr<ITexture> readWrite;
    REQUIRE_CALL(device->createTexture(textureDesc, &subresourceData, readWrite.writeRef()));

    {
        auto queue = device->getQueue(QueueType::Graphics);
        auto commandEncoder = queue->createCommandEncoder();
        auto passEncoder = commandEncoder->beginComputePass();
        ShaderCursor cursor(passEncoder->bindPipeline(pipeline));
        REQUIRE_CALL(cursor["value"].setData(0.25f));
        REQUIRE_CALL(cursor["writeOnly"].setBinding(writeOnly));
        REQUIRE_CALL(cursor["readWrite"].setBinding(readWrite));
        passEncoder->dispatchCompute(1, 1, 1);
        passEncoder->end();
        ComPtr<ICommandBuffer> commands;
        REQUIRE_CALL(commandEncoder->finish(commands.writeRef()));
        REQUIRE_CALL(queue->submit(commands));
        REQUIRE_CALL(queue->waitOnHost());
    }

    // Half-precision bit patterns of (0.25, 0.5, 0.5, 1.0).
    const uint16_t expectedTexel[4] = {0x3400, 0x3800, 0x3800, 0x3C00};
    ComPtr<ISlangBlob> blob;
    SubresourceLayout layout;
    REQUIRE_CALL(device->readTexture(writeOnly, 0, 0, blob.writeRef(), &layout));
    for (uint32_t y = 0; y < size; ++y)
    {
        const uint8_t* row = static_cast<const uint8_t*>(blob->getBufferPointer()) + y * layout.rowPitch;
        for (uint32_t x = 0; x < size; ++x)
        {
            const uint16_t* texel = reinterpret_cast<const uint16_t*>(row) + x * 4;
            for (uint32_t c = 0; c < 4; ++c)
                CHECK_EQ(texel[c], expectedTexel[c]);
        }
    }

    REQUIRE_CALL(device->readTexture(readWrite, 0, 0, blob.writeRef(), &layout));
    for (uint32_t y = 0; y < size; ++y)
    {
        const uint8_t* row = static_cast<const uint8_t*>(blob->getBufferPointer()) + y * layout.rowPitch;
        for (uint32_t x = 0; x < size; ++x)
            CHECK_EQ(reinterpret_cast<const float*>(row)[x], float(y * size + x) + 0.25f);
    }
}

// Reads and writes a four-component storage texture (the RGBA32Float case from
// shader-slang/slang-rhi#1028). On WebGPU this needs the "texture-formats-tier2" feature.
GPU_TEST_CASE("storage-texture-read-write-rgba32float", D3D12 | Vulkan | WGPU)
{
    if (device->getDeviceType() == DeviceType::WGPU && !device->hasFeature(Feature::TextureFormatsTier2))
        SKIP("texture-formats-tier2 not supported");

    FormatSupport formatSupport = FormatSupport::None;
    REQUIRE_CALL(device->getFormatSupport(Format::RGBA32Float, &formatSupport));
    CHECK(is_set(formatSupport, FormatSupport::ShaderUavLoad));
    CHECK(is_set(formatSupport, FormatSupport::ShaderUavStore));

    ComPtr<IShaderProgram> shaderProgram;
    REQUIRE_CALL(loadProgram(device, "test-storage-texture-read-write", "computeMain", shaderProgram.writeRef()));

    ComputePipelineDesc pipelineDesc = {};
    pipelineDesc.program = shaderProgram.get();
    ComPtr<IComputePipeline> pipeline;
    REQUIRE_CALL(device->createComputePipeline(pipelineDesc, pipeline.writeRef()));

    const uint32_t size = 4;

    float initialData[size * size * 4];
    for (uint32_t i = 0; i < size * size; ++i)
    {
        initialData[i * 4 + 0] = float(i);
        initialData[i * 4 + 1] = float(i) * 0.5f;
        initialData[i * 4 + 2] = -float(i);
        initialData[i * 4 + 3] = 1.0f;
    }
    SubresourceData subresourceData = {initialData, size * 4 * sizeof(float), 0};

    TextureDesc textureDesc = {};
    textureDesc.type = TextureType::Texture2D;
    textureDesc.size = {size, size, 1};
    textureDesc.mipCount = 1;
    textureDesc.format = Format::RGBA32Float;
    textureDesc.usage = TextureUsage::UnorderedAccess | TextureUsage::CopySource | TextureUsage::CopyDestination;
    ComPtr<ITexture> texture;
    REQUIRE_CALL(device->createTexture(textureDesc, &subresourceData, texture.writeRef()));

    {
        auto queue = device->getQueue(QueueType::Graphics);
        auto commandEncoder = queue->createCommandEncoder();
        auto passEncoder = commandEncoder->beginComputePass();
        ShaderCursor cursor(passEncoder->bindPipeline(pipeline));
        REQUIRE_CALL(cursor["value"].setData(0.25f));
        REQUIRE_CALL(cursor["texture"].setBinding(texture));
        passEncoder->dispatchCompute(1, 1, 1);
        passEncoder->end();
        ComPtr<ICommandBuffer> commands;
        REQUIRE_CALL(commandEncoder->finish(commands.writeRef()));
        REQUIRE_CALL(queue->submit(commands));
        REQUIRE_CALL(queue->waitOnHost());
    }

    ComPtr<ISlangBlob> blob;
    SubresourceLayout layout;
    REQUIRE_CALL(device->readTexture(texture, 0, 0, blob.writeRef(), &layout));
    for (uint32_t y = 0; y < size; ++y)
    {
        const uint8_t* row = static_cast<const uint8_t*>(blob->getBufferPointer()) + y * layout.rowPitch;
        for (uint32_t x = 0; x < size; ++x)
        {
            const float* texel = reinterpret_cast<const float*>(row) + x * 4;
            const float i = float(y * size + x);
            CHECK_EQ(texel[0], i * 2.0f + 0.25f);
            CHECK_EQ(texel[1], i);
            CHECK_EQ(texel[2], -i * 2.0f);
            CHECK_EQ(texel[3], 3.0f);
        }
    }
}

// Small formats that core WebGPU cannot use as storage textures, but "texture-formats-tier1"
// can (read-only and write-only access). The format support table must agree with what the
// device accepts: a texture with UnorderedAccess usage is created exactly when the format reports
// UAV support, and otherwise fails with SLANG_E_NOT_AVAILABLE instead of a WebGPU validation error.
// Where supported, a compute shader writes the texture and the result is read back.
GPU_TEST_CASE("storage-texture-small-formats", D3D12 | Vulkan | WGPU)
{
    struct Case
    {
        Format format;
        const char* entryPoint;
        const char* inName;
        const char* outName;
        uint32_t channels;
        uint32_t bytesPerChannel;
    };
    const Case cases[] = {
        {Format::R8Unorm, "writeR8", "inR8", "outR8", 1, 1},
        {Format::RG8Unorm, "writeRG8", "inRG8", "outRG8", 2, 1},
        {Format::R16Unorm, "writeR16", "inR16", "outR16", 1, 2},
    };
    const uint32_t size = 4;
    const float value = 0.25f;

    for (const Case& c : cases)
    {
        CAPTURE(getFormatInfo(c.format).name);

        FormatSupport formatSupport = FormatSupport::None;
        REQUIRE_CALL(device->getFormatSupport(c.format, &formatSupport));
        if (!is_set(formatSupport, FormatSupport::Texture))
            continue;
        const bool storageSupported = is_set(formatSupport, FormatSupport::ShaderUavStore);

        // Source texel i holds i * 8 (8-bit) or i * 2048 (16-bit) in every channel.
        const uint32_t texelSize = c.channels * c.bytesPerChannel;
        std::vector<uint8_t> initialData(size * size * texelSize);
        for (uint32_t i = 0; i < size * size; ++i)
        {
            for (uint32_t ch = 0; ch < c.channels; ++ch)
            {
                if (c.bytesPerChannel == 1)
                    initialData[i * texelSize + ch] = uint8_t(i * 8);
                else
                    reinterpret_cast<uint16_t*>(initialData.data())[i * c.channels + ch] = uint16_t(i * 2048);
            }
        }
        SubresourceData subresourceData = {initialData.data(), size * texelSize, 0};

        TextureDesc textureDesc = {};
        textureDesc.type = TextureType::Texture2D;
        textureDesc.size = {size, size, 1};
        textureDesc.mipCount = 1;
        textureDesc.format = c.format;
        textureDesc.usage = TextureUsage::ShaderResource | TextureUsage::CopyDestination;
        ComPtr<ITexture> input;
        REQUIRE_CALL(device->createTexture(textureDesc, &subresourceData, input.writeRef()));

        textureDesc.usage = TextureUsage::UnorderedAccess | TextureUsage::CopySource;
        ComPtr<ITexture> output;
        Result result = device->createTexture(textureDesc, nullptr, output.writeRef());
        if (!storageSupported)
        {
            // The format table says no storage: creation must fail cleanly.
            CHECK_EQ(result, SLANG_E_NOT_AVAILABLE);
            continue;
        }
        REQUIRE_CALL(result);

        // Slang's WGSL backend cannot declare these storage formats yet and substitutes
        // rgba32float (shader-slang/slang#13768), so the shader part only runs elsewhere.
        if (device->getDeviceType() == DeviceType::WGPU)
            continue;

        ComPtr<IShaderProgram> shaderProgram;
        REQUIRE_CALL(loadProgram(device, "test-storage-texture-small-formats", c.entryPoint, shaderProgram.writeRef()));
        ComputePipelineDesc pipelineDesc = {};
        pipelineDesc.program = shaderProgram.get();
        ComPtr<IComputePipeline> pipeline;
        REQUIRE_CALL(device->createComputePipeline(pipelineDesc, pipeline.writeRef()));

        {
            auto queue = device->getQueue(QueueType::Graphics);
            auto commandEncoder = queue->createCommandEncoder();
            auto passEncoder = commandEncoder->beginComputePass();
            ShaderCursor cursor(passEncoder->bindPipeline(pipeline));
            REQUIRE_CALL(cursor["value"].setData(value));
            REQUIRE_CALL(cursor[c.inName].setBinding(input));
            REQUIRE_CALL(cursor[c.outName].setBinding(output));
            passEncoder->dispatchCompute(1, 1, 1);
            passEncoder->end();
            ComPtr<ICommandBuffer> commands;
            REQUIRE_CALL(commandEncoder->finish(commands.writeRef()));
            REQUIRE_CALL(queue->submit(commands));
            REQUIRE_CALL(queue->waitOnHost());
        }

        ComPtr<ISlangBlob> blob;
        SubresourceLayout layout;
        REQUIRE_CALL(device->readTexture(output, 0, 0, blob.writeRef(), &layout));
        for (uint32_t y = 0; y < size; ++y)
        {
            const uint8_t* row = static_cast<const uint8_t*>(blob->getBufferPointer()) + y * layout.rowPitch;
            for (uint32_t x = 0; x < size; ++x)
            {
                const uint32_t i = y * size + x;
                for (uint32_t ch = 0; ch < c.channels; ++ch)
                {
                    // Expected: source + value (channel 1 of rg8 adds 2 * value).
                    const float expected =
                        (c.bytesPerChannel == 1 ? (i * 8) / 255.0f : (i * 2048) / 65535.0f) + value * float(ch + 1);
                    const float maxValue = c.bytesPerChannel == 1 ? 255.0f : 65535.0f;
                    const float actual = c.bytesPerChannel == 1
                                             ? row[x * texelSize + ch] / maxValue
                                             : reinterpret_cast<const uint16_t*>(row + x * texelSize)[ch] / maxValue;
                    CHECK(std::abs(actual - std::min(expected, 1.0f)) <= 1.0f / maxValue);
                }
            }
        }
    }
}
