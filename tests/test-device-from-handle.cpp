#include "testing.h"

#if SLANG_RHI_ENABLE_VULKAN
#include "vulkan/vk-api.h"
#endif

#include <string>
#include <vector>

using namespace rhi;
using namespace rhi::testing;

// Runs a trivial compute shader on the given device and checks the result.
static void checkComputeTrivial(IDevice* device)
{
    ComPtr<IShaderProgram> shaderProgram;
    REQUIRE_CALL(loadProgram(device, "test-compute-trivial", "computeMain", shaderProgram.writeRef()));

    ComputePipelineDesc pipelineDesc = {};
    pipelineDesc.program = shaderProgram.get();
    ComPtr<IComputePipeline> pipeline;
    REQUIRE_CALL(device->createComputePipeline(pipelineDesc, pipeline.writeRef()));

    const int numberCount = 4;
    float initialData[] = {0.0f, 1.0f, 2.0f, 3.0f};
    BufferDesc bufferDesc = {};
    bufferDesc.size = numberCount * sizeof(float);
    bufferDesc.format = Format::Undefined;
    bufferDesc.elementSize = sizeof(float);
    bufferDesc.usage = BufferUsage::ShaderResource | BufferUsage::UnorderedAccess | BufferUsage::CopyDestination |
                       BufferUsage::CopySource;
    bufferDesc.defaultState = ResourceState::UnorderedAccess;
    bufferDesc.memoryType = MemoryType::DeviceLocal;

    ComPtr<IBuffer> buffer;
    REQUIRE_CALL(device->createBuffer(bufferDesc, (void*)initialData, buffer.writeRef()));

    // We have done all the set up work, now it is time to start recording a command buffer for
    // GPU execution.
    {
        auto queue = device->getQueue(QueueType::Graphics);
        auto commandEncoder = queue->createCommandEncoder();

        auto passEncoder = commandEncoder->beginComputePass();
        auto rootObject = passEncoder->bindPipeline(pipeline);
        ShaderCursor(rootObject)["buffer"].setBinding(buffer);
        passEncoder->dispatchCompute(1, 1, 1);
        passEncoder->end();

        queue->submit(commandEncoder->finish());
        queue->waitOnHost();
    }

    compareComputeResult(device, buffer, makeArray<float>(1.0f, 2.0f, 3.0f, 4.0f));
}

#if SLANG_RHI_ENABLE_VULKAN
// Draws a triangle with a render pipeline in a render pass (which uses dynamic rendering on Vulkan).
static void checkRenderPassDraw(IDevice* device)
{
    // Positions come from a vertex buffer: SV_VertexID would need the shaderDrawParameters feature.
    const char* shaderSource = R"(
        [shader("vertex")]
        float4 vertexMain(float2 position: POSITION) : SV_Position
        {
            return float4(position, 0, 1);
        }

        [shader("fragment")]
        float4 fragmentMain() : SV_Target
        {
            return float4(1.0, 0.0, 0.0, 1.0);
        }
    )";
    ComPtr<IShaderProgram> shaderProgram;
    REQUIRE_CALL(
        loadRenderProgramFromSource(device, shaderSource, "vertexMain", "fragmentMain", shaderProgram.writeRef())
    );

    const uint32_t kSize = 8;
    TextureDesc textureDesc = {};
    textureDesc.size = {kSize, kSize, 1};
    textureDesc.format = Format::RGBA8Unorm;
    textureDesc.usage = TextureUsage::RenderTarget | TextureUsage::CopySource;
    textureDesc.defaultState = ResourceState::RenderTarget;
    ComPtr<ITexture> texture;
    REQUIRE_CALL(device->createTexture(textureDesc, nullptr, texture.writeRef()));

    // A triangle that covers the whole render target.
    const float vertices[] = {-1.0f, -1.0f, 3.0f, -1.0f, -1.0f, 3.0f};
    BufferDesc bufferDesc = {};
    bufferDesc.size = sizeof(vertices);
    bufferDesc.usage = BufferUsage::VertexBuffer;
    bufferDesc.defaultState = ResourceState::VertexBuffer;
    ComPtr<IBuffer> vertexBuffer;
    REQUIRE_CALL(device->createBuffer(bufferDesc, vertices, vertexBuffer.writeRef()));

    VertexStreamDesc vertexStream = {2 * sizeof(float), InputSlotClass::PerVertex, 0};
    InputElementDesc inputElement = {"POSITION", 0, Format::RG32Float, 0, 0};
    InputLayoutDesc inputLayoutDesc = {};
    inputLayoutDesc.inputElementCount = 1;
    inputLayoutDesc.inputElements = &inputElement;
    inputLayoutDesc.vertexStreamCount = 1;
    inputLayoutDesc.vertexStreams = &vertexStream;
    ComPtr<IInputLayout> inputLayout;
    REQUIRE_CALL(device->createInputLayout(inputLayoutDesc, inputLayout.writeRef()));

    // Creating the pipeline also checks that only enabled core features (like depthClamp) are used.
    ColorTargetDesc colorTarget = {};
    colorTarget.format = Format::RGBA8Unorm;
    RenderPipelineDesc pipelineDesc = {};
    pipelineDesc.program = shaderProgram.get();
    pipelineDesc.inputLayout = inputLayout;
    pipelineDesc.rasterizer.cullMode = CullMode::None;
    pipelineDesc.targets = &colorTarget;
    pipelineDesc.targetCount = 1;
    ComPtr<IRenderPipeline> pipeline;
    REQUIRE_CALL(device->createRenderPipeline(pipelineDesc, pipeline.writeRef()));

    auto queue = device->getQueue(QueueType::Graphics);
    auto encoder = queue->createCommandEncoder();
    RenderPassColorAttachment color = {};
    color.view = texture->getDefaultView();
    RenderPassDesc passDesc = {};
    passDesc.colorAttachments = &color;
    passDesc.colorAttachmentCount = 1;
    auto pass = encoder->beginRenderPass(passDesc);
    pass->bindPipeline(pipeline);
    RenderState state = {};
    state.viewports[0] = Viewport::fromSize(kSize, kSize);
    state.viewportCount = 1;
    state.scissorRects[0] = ScissorRect::fromSize(kSize, kSize);
    state.scissorRectCount = 1;
    state.vertexBuffers[0] = vertexBuffer;
    state.vertexBufferCount = 1;
    pass->setRenderState(state);
    DrawArguments args = {};
    args.vertexCount = 3;
    pass->draw(args);
    pass->end();
    REQUIRE_CALL(queue->submit(encoder->finish()));
    REQUIRE_CALL(queue->waitOnHost());

    ComPtr<ISlangBlob> data;
    SubresourceLayout layout;
    REQUIRE_CALL(device->readTexture(texture, 0, 0, data.writeRef(), &layout));
    const uint8_t* pixel = static_cast<const uint8_t*>(data->getBufferPointer());
    CHECK(pixel[0] == 255);
    CHECK(pixel[1] == 0);
    CHECK(pixel[2] == 0);
    CHECK(pixel[3] == 255);
}
#endif

GPU_TEST_CASE("device-from-handle", D3D12 | Vulkan | CUDA)
{
    DeviceNativeHandles handles;
    CHECK_CALL(device->getNativeDeviceHandles(&handles));

    ComPtr<IDevice> newDevice;
    DeviceDesc newDeviceDesc = {};
    newDeviceDesc.deviceType = device->getDeviceType();
    newDeviceDesc.existingDeviceHandles.handles[0] = handles.handles[0];
    // For Vulkan, only import the instance and physical device: importing a VkDevice requires the VkDeviceCreateInfo
    // it was created with (see device-from-handle-vulkan-enabled-features).
    if (newDeviceDesc.deviceType == DeviceType::Vulkan)
        newDeviceDesc.existingDeviceHandles.handles[1] = handles.handles[1];
    newDeviceDesc.slang.slangGlobalSession = device->getSlangSession()->getGlobalSession();
    auto searchPaths = getSlangSearchPaths();
    newDeviceDesc.slang.searchPaths = searchPaths.data();
    newDeviceDesc.slang.searchPathCount = searchPaths.size();
    // Use the same OptiX version as the testing device.
    if (newDeviceDesc.deviceType == DeviceType::CUDA)
        newDeviceDesc.requiredOptixVersion = options().optixVersion;
    CHECK_CALL(getRHI()->createDevice(newDeviceDesc, newDevice.writeRef()));

    checkComputeTrivial(newDevice);
}

#if SLANG_RHI_ENABLE_VULKAN

namespace {

// Collects the error messages reported by a device.
class ErrorCollector : public IDebugCallback
{
public:
    std::vector<std::string> errors;

    virtual SLANG_NO_THROW void SLANG_MCALL handleMessage(
        DebugMessageType type,
        DebugMessageSource source,
        const char* message
    ) override
    {
        SLANG_UNUSED(source);
        if (type == DebugMessageType::Error)
            errors.push_back(message);
    }

    bool contains(const char* text) const
    {
        for (const auto& error : errors)
            if (error.find(text) != std::string::npos)
                return true;
        return false;
    }
};

// Creates VkDevices with a chosen set of extensions and features, on the instance and physical device of an existing
// slang-rhi device, and imports them into new slang-rhi devices.
class VulkanDeviceImporter
{
public:
    vk::VulkanApi api;

    ~VulkanDeviceImporter()
    {
        for (VkDevice vkDevice : m_vkDevices)
            api.vkDestroyDevice(vkDevice, nullptr);
    }

    Result init(IDevice* sourceDevice)
    {
        m_sourceDevice = sourceDevice;
        SLANG_RETURN_ON_FAIL(sourceDevice->getNativeDeviceHandles(&m_handles));
        SLANG_RETURN_ON_FAIL(m_module.init());
        SLANG_RETURN_ON_FAIL(api.initGlobalProcs(m_module));
        SLANG_RETURN_ON_FAIL(api.initInstanceProcs((VkInstance)m_handles.handles[0].value));
        SLANG_RETURN_ON_FAIL(api.initPhysicalDevice((VkPhysicalDevice)m_handles.handles[1].value));
        return SLANG_OK;
    }

    bool hasExtension(const char* name)
    {
        uint32_t count = 0;
        api.vkEnumerateDeviceExtensionProperties(api.m_physicalDevice, nullptr, &count, nullptr);
        std::vector<VkExtensionProperties> extensions(count);
        api.vkEnumerateDeviceExtensionProperties(api.m_physicalDevice, nullptr, &count, extensions.data());
        for (const auto& extension : extensions)
            if (std::string(extension.extensionName) == name)
                return true;
        return false;
    }

    // Creates a VkDevice with the given extensions and feature structures (the pNext chain of VkDeviceCreateInfo)
    // and imports it. The imported device must be released before the importer is destroyed.
    ComPtr<IDevice> createAndImport(
        const std::vector<const char*>& extensions,
        void* featureChain,
        IDebugCallback* debugCallback,
        bool passCreateInfo = true
    )
    {
        float queuePriority = 1.0f;
        VkDeviceQueueCreateInfo queueCreateInfo = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queueCreateInfo.queueFamilyIndex = uint32_t(api.findQueue(VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT));
        queueCreateInfo.queueCount = 1;
        queueCreateInfo.pQueuePriorities = &queuePriority;

        VkDeviceCreateInfo createInfo = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        createInfo.pNext = featureChain;
        createInfo.queueCreateInfoCount = 1;
        createInfo.pQueueCreateInfos = &queueCreateInfo;
        createInfo.enabledExtensionCount = uint32_t(extensions.size());
        createInfo.ppEnabledExtensionNames = extensions.data();

        VkDevice vkDevice = VK_NULL_HANDLE;
        REQUIRE(api.vkCreateDevice(api.m_physicalDevice, &createInfo, nullptr, &vkDevice) == VK_SUCCESS);
        m_vkDevices.push_back(vkDevice);

        VulkanDeviceExtendedDesc extendedDesc = {};
        extendedDesc.existingDeviceCreateInfo = passCreateInfo ? &createInfo : nullptr;
        // The VkDevice is created on slang-rhi's instance, which targets at most Vulkan 1.3.
        extendedDesc.existingDeviceApiVersion = VK_API_VERSION_1_3;

        DeviceDesc desc = {};
        desc.next = &extendedDesc;
        desc.deviceType = DeviceType::Vulkan;
        desc.existingDeviceHandles.handles[0] = m_handles.handles[0];
        desc.existingDeviceHandles.handles[1] = m_handles.handles[1];
        desc.existingDeviceHandles.handles[2].type = NativeHandleType::VkDevice;
        desc.existingDeviceHandles.handles[2].value = (uint64_t)vkDevice;
        desc.debugCallback = debugCallback;
        desc.slang.slangGlobalSession = m_sourceDevice->getSlangSession()->getGlobalSession();
        auto searchPaths = getSlangSearchPaths();
        desc.slang.searchPaths = searchPaths.data();
        desc.slang.searchPathCount = searchPaths.size();

        ComPtr<IDevice> device;
        getRHI()->createDevice(desc, device.writeRef());
        return device;
    }

private:
    IDevice* m_sourceDevice = nullptr;
    DeviceNativeHandles m_handles;
    vk::VulkanModule m_module;
    std::vector<VkDevice> m_vkDevices;
};

} // namespace

// Imports VkDevices that only have some of the supported features enabled, and checks that slang-rhi only reports
// (and uses) the features that were enabled.
GPU_TEST_CASE("device-from-handle-vulkan-enabled-features", Vulkan)
{
    // Declared first so that it outlives the imported devices.
    VulkanDeviceImporter importer;
    REQUIRE_CALL(importer.init(device));
    vk::VulkanApi& api = importer.api;

    if (api.m_deviceProperties.apiVersion < VK_API_VERSION_1_3)
        SKIP("requires Vulkan 1.3");

    VkPhysicalDeviceVulkan13Features supported13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceVulkan12Features supported12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    supported12.pNext = &supported13;
    VkPhysicalDeviceFeatures2 supported = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    supported.pNext = &supported12;
    api.vkGetPhysicalDeviceFeatures2(api.m_physicalDevice, &supported);
    REQUIRE(supported12.timelineSemaphore);
    REQUIRE(supported13.dynamicRendering);

    // The features slang-rhi requires on an imported device.
    VkPhysicalDeviceVulkan13Features required13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    required13.dynamicRendering = VK_TRUE;

    ErrorCollector errors;
    ComPtr<IDevice> imported;

    SUBCASE("minimal")
    {
        // Only enable the features slang-rhi requires.
        VkPhysicalDeviceVulkan12Features enabled12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        enabled12.timelineSemaphore = VK_TRUE;
        enabled12.pNext = &required13;
        imported = importer.createAndImport({}, &enabled12, &errors);
        REQUIRE(imported);

        for (Feature feature : {
                 Feature::Surface,
                 Feature::Double,
                 Feature::Half,
                 Feature::Int16,
                 Feature::Int64,
                 Feature::AtomicFloat,
                 Feature::AtomicInt64,
                 Feature::ShaderResourceMinLod,
                 Feature::Bindless,
                 Feature::CustomBorderColor,
                 Feature::ConservativeRasterization,
                 Feature::ViewportArrayIndex,
                 Feature::MultiView,
                 Feature::FragmentShadingRate,
                 Feature::Barycentrics,
                 Feature::MeshShader,
                 Feature::AccelerationStructure,
                 Feature::RayTracing,
                 Feature::RayQuery,
                 Feature::RealtimeClock,
                 Feature::CooperativeVector,
                 Feature::CooperativeMatrix,
                 Feature::TimestampCalibration,
                 Feature::PipelineCache,
             })
        {
            CAPTURE(feature);
            CHECK_FALSE(imported->hasFeature(feature));
        }
        for (Capability capability : {
                 Capability::spvMinLod,
                 Capability::spvInt64Atomics,
                 Capability::spvPhysicalStorageBufferKHR,
                 Capability::spvRayQueryKHR,
                 Capability::spvVariablePointersKHR,
                 Capability::spvDemoteToHelperInvocation,
                 Capability::SPV_EXT_descriptor_indexing,
             })
        {
            CAPTURE(capability);
            CHECK_FALSE(imported->hasCapability(capability));
        }

        // Uses descriptor pools sized for the enabled features only, which validation checks.
        checkComputeTrivial(imported);
        checkRenderPassDraw(imported);
    }

    SUBCASE("selected")
    {
        // Enable a few of the supported features, both core and from an extension.
        VkPhysicalDeviceVulkan12Features enabled12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        enabled12.timelineSemaphore = VK_TRUE;
        enabled12.shaderFloat16 = supported12.shaderFloat16;
        enabled12.shaderBufferInt64Atomics = supported12.shaderBufferInt64Atomics;
        enabled12.bufferDeviceAddress = supported12.bufferDeviceAddress;
        enabled12.pNext = &required13;
        VkPhysicalDeviceFeatures2 enabled = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        enabled.features.shaderInt64 = supported.features.shaderInt64;
        enabled.pNext = &enabled12;

        std::vector<const char*> extensions;
        VkPhysicalDeviceCustomBorderColorFeaturesEXT customBorderColor = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT
        };
        bool hasCustomBorderColor = false;
        if (importer.hasExtension(VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME))
        {
            VkPhysicalDeviceCustomBorderColorFeaturesEXT supportedCustomBorderColor = {
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT
            };
            VkPhysicalDeviceFeatures2 query = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
            query.pNext = &supportedCustomBorderColor;
            api.vkGetPhysicalDeviceFeatures2(api.m_physicalDevice, &query);
            if (supportedCustomBorderColor.customBorderColors)
            {
                customBorderColor.customBorderColors = VK_TRUE;
                customBorderColor.pNext = enabled12.pNext;
                enabled12.pNext = &customBorderColor;
                extensions.push_back(VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME);
                hasCustomBorderColor = true;
            }
        }

        imported = importer.createAndImport(extensions, &enabled, &errors);
        REQUIRE(imported);

        CHECK(imported->hasFeature(Feature::Int64) == bool(supported.features.shaderInt64));
        CHECK(imported->hasFeature(Feature::Half) == bool(supported12.shaderFloat16));
        CHECK(imported->hasFeature(Feature::AtomicInt64) == bool(supported12.shaderBufferInt64Atomics));
        CHECK(
            imported->hasCapability(Capability::spvPhysicalStorageBufferKHR) == bool(supported12.bufferDeviceAddress)
        );
        CHECK(imported->hasFeature(Feature::CustomBorderColor) == hasCustomBorderColor);
        CHECK_FALSE(imported->hasFeature(Feature::Double));
        CHECK_FALSE(imported->hasFeature(Feature::Int16));

        checkComputeTrivial(imported);
    }

    SUBCASE("promoted-structures")
    {
        // Enable features through the structures of the extensions that were promoted to Vulkan 1.2 and 1.3,
        // instead of VkPhysicalDeviceVulkan12Features and VkPhysicalDeviceVulkan13Features.
        VkPhysicalDeviceDynamicRenderingFeatures dynamicRendering = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES
        };
        dynamicRendering.dynamicRendering = VK_TRUE;
        VkPhysicalDeviceTimelineSemaphoreFeatures timelineSemaphore = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES
        };
        timelineSemaphore.timelineSemaphore = VK_TRUE;
        timelineSemaphore.pNext = &dynamicRendering;
        VkPhysicalDeviceShaderFloat16Int8Features float16Int8 = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES
        };
        float16Int8.shaderFloat16 = supported12.shaderFloat16;
        float16Int8.pNext = &timelineSemaphore;
        // Descriptor indexing features, enabled without enabling VK_EXT_descriptor_indexing.
        VkPhysicalDeviceDescriptorIndexingFeatures descriptorIndexing = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES
        };
        descriptorIndexing.runtimeDescriptorArray = supported12.runtimeDescriptorArray;
        descriptorIndexing.pNext = &float16Int8;

        imported = importer.createAndImport({}, &descriptorIndexing, &errors);
        REQUIRE(imported);

        CHECK(imported->hasFeature(Feature::Half) == bool(supported12.shaderFloat16));
        CHECK_FALSE(imported->hasFeature(Feature::AtomicInt64));
        CHECK(imported->hasCapability(Capability::SPV_EXT_descriptor_indexing));

        checkComputeTrivial(imported);
        checkRenderPassDraw(imported);
    }

    SUBCASE("missing-timeline-semaphore")
    {
        // slang-rhi requires timeline semaphores, so importing a device without them must fail.
        imported = importer.createAndImport({}, &required13, &errors);
        CHECK_FALSE(imported);
        CHECK(errors.contains("timelineSemaphore"));
        errors.errors.clear();
    }

    SUBCASE("missing-dynamic-rendering")
    {
        // slang-rhi requires dynamic rendering, so importing a device without it must fail.
        VkPhysicalDeviceVulkan12Features enabled12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        enabled12.timelineSemaphore = VK_TRUE;
        imported = importer.createAndImport({}, &enabled12, &errors);
        CHECK_FALSE(imported);
        CHECK(errors.contains("dynamicRendering"));
        errors.errors.clear();
    }

    SUBCASE("missing-create-info")
    {
        // Importing a VkDevice without describing how it was created must fail.
        VkPhysicalDeviceVulkan12Features enabled12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        enabled12.timelineSemaphore = VK_TRUE;
        enabled12.pNext = &required13;
        imported = importer.createAndImport({}, &enabled12, &errors, false);
        CHECK_FALSE(imported);
        CHECK(errors.contains("existingDeviceCreateInfo"));
        errors.errors.clear();
    }

    imported.setNull();
    for (const auto& error : errors.errors)
        MESSAGE(error);
    CHECK(errors.errors.empty());
}

#endif // SLANG_RHI_ENABLE_VULKAN
