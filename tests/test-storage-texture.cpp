#include "testing.h"

#if SLANG_RHI_ENABLE_VULKAN
#include "vulkan/vk-utils.h"
#endif

#include <algorithm>
#include <cmath>
#include <string>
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
// can (read-only and write-only access). Where the format support table reports storage support,
// creating a storage texture must succeed, and on D3D12 and Vulkan a compute shader writes it and
// the result is read back. Formats without storage support are skipped (see
// texture-storage-usage-validation for the rejection).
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
        const std::string formatName = getFormatInfo(c.format).name;
        CAPTURE(formatName);

        FormatSupport formatSupport = FormatSupport::None;
        REQUIRE_CALL(device->getFormatSupport(c.format, &formatSupport));
        if (!is_set(formatSupport, FormatSupport::Texture))
            continue;
        if (!is_set(formatSupport, FormatSupport::ShaderUavStore))
            continue;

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
        REQUIRE_CALL(device->createTexture(textureDesc, nullptr, output.writeRef()));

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

// The debug layer rejects a texture with UnorderedAccess usage when the format support table reports
// neither ShaderUavLoad nor ShaderUavStore for its format, instead of passing it to the backend API.
GPU_TEST_CASE("texture-storage-usage-validation", ALL)
{
    // Find a format the device can sample from but not use as a storage texture.
    Format format = Format::Undefined;
    for (size_t i = 1; i < size_t(Format::_Count) && format == Format::Undefined; ++i)
    {
        const Format candidate = Format(i);
        const FormatInfo& info = getFormatInfo(candidate);
        if (info.hasDepth || info.hasStencil)
            continue;
        FormatSupport formatSupport = FormatSupport::None;
        if (SLANG_FAILED(device->getFormatSupport(candidate, &formatSupport)))
            continue;
        if (is_set(formatSupport, FormatSupport::Texture) && !is_set(formatSupport, FormatSupport::ShaderUavLoad) &&
            !is_set(formatSupport, FormatSupport::ShaderUavStore))
            format = candidate;
    }
    if (format == Format::Undefined)
        SKIP("every texture format supports storage on this device");
    const std::string formatName = getFormatInfo(format).name;
    CAPTURE(formatName);

    struct CaptureErrors : IDebugCallback
    {
        std::string layerErrors;
        std::string otherErrors;
        void SLANG_MCALL handleMessage(DebugMessageType type, DebugMessageSource source, const char* message) override
        {
            if (type != DebugMessageType::Error)
                return;
            (source == DebugMessageSource::Layer ? layerErrors : otherErrors) += std::string(message) + "\n";
        }
    };
    CaptureErrors callback;

    // A device with the debug layer and a callback that captures the expected error.
    DeviceDesc deviceDesc = {};
    deviceDesc.deviceType = device->getDeviceType();
    deviceDesc.adapter = getSelectedDeviceAdapter(deviceDesc.deviceType);
    deviceDesc.enableValidation = true;
    deviceDesc.debugCallback = &callback;
    ComPtr<IDevice> validationDevice;
    REQUIRE_CALL(getRHI()->createDevice(deviceDesc, validationDevice.writeRef()));

    TextureDesc textureDesc = {};
    textureDesc.type = TextureType::Texture2D;
    textureDesc.size = {4, 4, 1};
    textureDesc.mipCount = 1;
    textureDesc.format = format;
    textureDesc.usage = TextureUsage::ShaderResource | TextureUsage::UnorderedAccess;
    ComPtr<ITexture> texture;
    CHECK_EQ(validationDevice->createTexture(textureDesc, nullptr, texture.writeRef()), SLANG_E_INVALID_ARG);
    CHECK(callback.layerErrors.find("UnorderedAccess") != std::string::npos);
    CHECK_EQ(callback.otherErrors, "");

    // getTextureMemoryRequirements validates the same descriptor and must give the same answer.
    if (validationDevice->hasFeature(Feature::ResourceHeaps))
    {
        callback.layerErrors.clear();
        ResourceMemoryRequirements requirements = {};
        CHECK_EQ(validationDevice->getTextureMemoryRequirements(textureDesc, &requirements), SLANG_E_INVALID_ARG);
        CHECK(callback.layerErrors.find("UnorderedAccess") != std::string::npos);
        CHECK_EQ(callback.otherErrors, "");
    }

    // The same texture without storage usage is valid.
    callback.layerErrors.clear();
    textureDesc.usage = TextureUsage::ShaderResource;
    CHECK_CALL(validationDevice->createTexture(textureDesc, nullptr, texture.writeRef()));
    CHECK_EQ(callback.layerErrors, "");
    if (validationDevice->hasFeature(Feature::ResourceHeaps))
    {
        ResourceMemoryRequirements requirements = {};
        CHECK_CALL(validationDevice->getTextureMemoryRequirements(textureDesc, &requirements));
        CHECK_EQ(callback.layerErrors, "");
    }
    CHECK_EQ(callback.otherErrors, "");
}

#if SLANG_RHI_ENABLE_VULKAN
// The Vulkan format support table agrees with the format's optimal-tiling features: a format the driver supports as a
// storage image reports ShaderUavLoad and ShaderUavStore, and one it can sample reports ShaderLoad, even when the
// format lacks other features. A storage-only format (R64Uint and R64Sint on some adapters, which have no
// SAMPLED_IMAGE feature) used to report FormatSupport::None: the image-format query asked for SAMPLED usage, failed,
// and cleared the whole entry, so the debug layer rejected storage textures the driver accepts.
GPU_TEST_CASE("format-support-vulkan-matches-format-features", Vulkan)
{
    DeviceNativeHandles handles;
    REQUIRE_CALL(device->getNativeDeviceHandles(&handles));
    vk::VulkanModule module;
    REQUIRE_CALL(module.init());
    vk::VulkanApi api;
    REQUIRE_CALL(api.initGlobalProcs(module));
    REQUIRE_CALL(api.initInstanceProcs((VkInstance)handles.handles[0].value));
    REQUIRE_CALL(api.initPhysicalDevice((VkPhysicalDevice)handles.handles[1].value));

    for (size_t i = 1; i < size_t(Format::_Count); ++i)
    {
        const Format format = Format(i);
        const VkFormat vkFormat = vk::getVkFormat(format);
        if (vkFormat == VK_FORMAT_UNDEFINED)
            continue;
        VkFormatProperties props = {};
        api.vkGetPhysicalDeviceFormatProperties(api.m_physicalDevice, vkFormat, &props);
        const VkFormatFeatureFlags otf = props.optimalTilingFeatures;
        FormatSupport formatSupport = FormatSupport::None;
        REQUIRE_CALL(device->getFormatSupport(format, &formatSupport));
        const std::string formatName = getFormatInfo(format).name;
        CAPTURE(formatName);
        CHECK_EQ(is_set(formatSupport, FormatSupport::Texture), otf != 0);
        if (otf & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)
        {
            CHECK(is_set(formatSupport, FormatSupport::ShaderUavLoad));
            CHECK(is_set(formatSupport, FormatSupport::ShaderUavStore));
        }
        if (otf & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)
            CHECK(is_set(formatSupport, FormatSupport::ShaderLoad));
    }
}
#endif

// WebGPU reports ShaderSample only for formats with sample type "float" (or "depth"). The 16-bit normalized formats
// that "texture-formats-tier1" adds are "unfilterable-float": they can be loaded and used as storage, not sampled
// with a filtering sampler, and an "unfilterable-float" texture does not match a binding laid out as "float".
// Integer formats are never filterable.
GPU_TEST_CASE("format-support-wgpu-sample-needs-filterable", WGPU)
{
    const Format loadOnly[] = {Format::R32Uint, Format::RGBA8Uint, Format::RGBA16Sint};
    for (Format format : loadOnly)
    {
        const std::string formatName = getFormatInfo(format).name;
        CAPTURE(formatName);
        FormatSupport formatSupport = FormatSupport::None;
        REQUIRE_CALL(device->getFormatSupport(format, &formatSupport));
        CHECK(is_set(formatSupport, FormatSupport::ShaderLoad));
        CHECK_FALSE(is_set(formatSupport, FormatSupport::ShaderSample));
    }

    // Filterable formats keep ShaderSample.
    FormatSupport rgba8Support = FormatSupport::None;
    REQUIRE_CALL(device->getFormatSupport(Format::RGBA8Unorm, &rgba8Support));
    CHECK(is_set(rgba8Support, FormatSupport::ShaderSample));
    FormatSupport depthSupport = FormatSupport::None;
    REQUIRE_CALL(device->getFormatSupport(Format::D32Float, &depthSupport));
    CHECK(is_set(depthSupport, FormatSupport::ShaderSample));

    if (!device->hasFeature(Feature::TextureFormatsTier1))
        return;
    const Format norm16[] = {
        Format::R16Unorm,
        Format::R16Snorm,
        Format::RG16Unorm,
        Format::RG16Snorm,
        Format::RGBA16Unorm,
        Format::RGBA16Snorm,
    };
    for (Format format : norm16)
    {
        const std::string formatName = getFormatInfo(format).name;
        CAPTURE(formatName);
        FormatSupport formatSupport = FormatSupport::None;
        REQUIRE_CALL(device->getFormatSupport(format, &formatSupport));
        if (!is_set(formatSupport, FormatSupport::Texture))
            continue; // WASM builds have no enum for them
        CHECK(is_set(formatSupport, FormatSupport::ShaderLoad));
        CHECK_FALSE(is_set(formatSupport, FormatSupport::ShaderSample));
    }
}

// "texture-formats-tier1" also makes r8snorm, rg8snorm and rgba8snorm renderable, blendable, multisampled and
// resolvable (https://www.w3.org/TR/webgpu/#texture-formats-tier1). The format table must report it, and a render
// pass must clear such a texture to a negative value.
GPU_TEST_CASE("format-support-wgpu-tier1-snorm-render", WGPU)
{
    if (!device->hasFeature(Feature::TextureFormatsTier1))
        SKIP("texture-formats-tier1 not supported");

    struct Case
    {
        Format format;
        uint32_t channels;
    };
    const Case cases[] = {{Format::R8Snorm, 1}, {Format::RG8Snorm, 2}, {Format::RGBA8Snorm, 4}};
    const FormatSupport renderSupport = FormatSupport::RenderTarget | FormatSupport::Blendable |
                                        FormatSupport::Multisampling | FormatSupport::Resolvable;
    for (const Case& c : cases)
    {
        const std::string formatName = getFormatInfo(c.format).name;
        CAPTURE(formatName);
        FormatSupport formatSupport = FormatSupport::None;
        REQUIRE_CALL(device->getFormatSupport(c.format, &formatSupport));
        CHECK((formatSupport & renderSupport) == renderSupport);
        if (!is_set(formatSupport, FormatSupport::RenderTarget))
            continue;

        const uint32_t size = 4;
        TextureDesc textureDesc = {};
        textureDesc.type = TextureType::Texture2D;
        textureDesc.size = {size, size, 1};
        textureDesc.mipCount = 1;
        textureDesc.format = c.format;
        textureDesc.usage = TextureUsage::RenderTarget | TextureUsage::CopySource;
        textureDesc.defaultState = ResourceState::RenderTarget;
        ComPtr<ITexture> texture;
        REQUIRE_CALL(device->createTexture(textureDesc, nullptr, texture.writeRef()));
        ComPtr<ITextureView> view;
        REQUIRE_CALL(device->createTextureView(texture, {}, view.writeRef()));

        auto queue = device->getQueue(QueueType::Graphics);
        auto commandEncoder = queue->createCommandEncoder();
        RenderPassColorAttachment colorAttachment = {};
        colorAttachment.view = view;
        colorAttachment.loadOp = LoadOp::Clear;
        colorAttachment.storeOp = StoreOp::Store;
        const float clearValue[4] = {-0.5f, 0.25f, -1.0f, 1.0f};
        for (int i = 0; i < 4; ++i)
            colorAttachment.clearValue[i] = clearValue[i];
        RenderPassDesc renderPass = {};
        renderPass.colorAttachments = &colorAttachment;
        renderPass.colorAttachmentCount = 1;
        auto passEncoder = commandEncoder->beginRenderPass(renderPass);
        passEncoder->end();
        ComPtr<ICommandBuffer> commands;
        REQUIRE_CALL(commandEncoder->finish(commands.writeRef()));
        REQUIRE_CALL(queue->submit(commands));
        REQUIRE_CALL(queue->waitOnHost());

        ComPtr<ISlangBlob> blob;
        SubresourceLayout layout;
        REQUIRE_CALL(device->readTexture(texture, 0, 0, blob.writeRef(), &layout));
        for (uint32_t y = 0; y < size; ++y)
        {
            const int8_t* row = reinterpret_cast<const int8_t*>(
                static_cast<const uint8_t*>(blob->getBufferPointer()) + y * layout.rowPitch
            );
            for (uint32_t x = 0; x < size; ++x)
                for (uint32_t ch = 0; ch < c.channels; ++ch)
                    CHECK(std::abs(row[x * c.channels + ch] / 127.0f - clearValue[ch]) <= 1.0f / 127.0f);
        }
    }
}

// A load-only Texture2D<float> binding of a format WebGPU calls "unfilterable-float" (the tier-1 16-bit normalized
// formats) must work wherever the format table reports ShaderLoad: Texture2D<float>.Load returns the stored values.
GPU_TEST_CASE("texture-load-wgpu-unfilterable-float", WGPU)
{
    if (!device->hasFeature(Feature::TextureFormatsTier1))
        SKIP("texture-formats-tier1 not supported");
    FormatSupport formatSupport = FormatSupport::None;
    REQUIRE_CALL(device->getFormatSupport(Format::R16Unorm, &formatSupport));
    if (!is_set(formatSupport, FormatSupport::Texture) || !is_set(formatSupport, FormatSupport::ShaderLoad))
        SKIP("R16Unorm cannot be loaded in shaders");

    const uint32_t size = 4;
    std::vector<uint16_t> initialData(size * size);
    for (uint32_t i = 0; i < size * size; ++i)
        initialData[i] = uint16_t(i * 4096);
    SubresourceData subresourceData = {initialData.data(), size * sizeof(uint16_t), 0};
    TextureDesc textureDesc = {};
    textureDesc.type = TextureType::Texture2D;
    textureDesc.size = {size, size, 1};
    textureDesc.mipCount = 1;
    textureDesc.format = Format::R16Unorm;
    textureDesc.usage = TextureUsage::ShaderResource | TextureUsage::CopyDestination;
    ComPtr<ITexture> texture;
    REQUIRE_CALL(device->createTexture(textureDesc, &subresourceData, texture.writeRef()));

    const char* source = R"(
        [shader("compute")]
        [numthreads(4, 4, 1)]
        void computeMain(uint3 tid: SV_DispatchThreadID, Texture2D<float> texture, RWStructuredBuffer<float> result)
        {
            result[tid.y * 4 + tid.x] = texture.Load(int3(tid.xy, 0));
        }
    )";
    ComPtr<IShaderProgram> program;
    REQUIRE_CALL(loadComputeProgramFromSource(device, source, program.writeRef()));
    ComputePipelineDesc pipelineDesc = {};
    pipelineDesc.program = program.get();
    ComPtr<IComputePipeline> pipeline;
    REQUIRE_CALL(device->createComputePipeline(pipelineDesc, pipeline.writeRef()));

    BufferDesc bufferDesc = {};
    bufferDesc.size = size * size * sizeof(float);
    bufferDesc.elementSize = sizeof(float);
    bufferDesc.usage = BufferUsage::UnorderedAccess | BufferUsage::CopySource;
    bufferDesc.defaultState = ResourceState::UnorderedAccess;
    ComPtr<IBuffer> buffer;
    REQUIRE_CALL(device->createBuffer(bufferDesc, nullptr, buffer.writeRef()));

    auto queue = device->getQueue(QueueType::Graphics);
    auto commandEncoder = queue->createCommandEncoder();
    auto passEncoder = commandEncoder->beginComputePass();
    ShaderCursor cursor(passEncoder->bindPipeline(pipeline));
    REQUIRE_CALL(cursor["texture"].setBinding(texture));
    REQUIRE_CALL(cursor["result"].setBinding(buffer));
    passEncoder->dispatchCompute(1, 1, 1);
    passEncoder->end();
    ComPtr<ICommandBuffer> commands;
    REQUIRE_CALL(commandEncoder->finish(commands.writeRef()));
    REQUIRE_CALL(queue->submit(commands));
    REQUIRE_CALL(queue->waitOnHost());

    ComPtr<ISlangBlob> blob;
    REQUIRE_CALL(device->readBuffer(buffer, 0, bufferDesc.size, blob.writeRef()));
    const float* result = static_cast<const float*>(blob->getBufferPointer());
    for (uint32_t i = 0; i < size * size; ++i)
        CHECK(std::abs(result[i] - initialData[i] / 65535.0f) <= 1.0f / 65535.0f);
}
