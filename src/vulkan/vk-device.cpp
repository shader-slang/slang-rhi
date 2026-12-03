#include "vk-device.h"
#include "vk-resource-heap.h"
#include "vk-backend.h"
#include "vk-command.h"
#include "vk-buffer.h"
#include "vk-texture.h"
#include "vk-command.h"
#include "vk-fence.h"
#include "vk-query.h"
#include "vk-sampler.h"
#include "vk-shader-object-layout.h"
#include "vk-shader-object.h"
#include "vk-shader-program.h"
#include "vk-shader-table.h"
#include "vk-input-layout.h"
#include "vk-acceleration-structure.h"
#include "vk-utils.h"

#include "aftermath.h"
#include "cooperative-vector-utils.h"
#include "synthetic-resource-bindings.h"

#include "core/common.h"
#include "core/short_vector.h"
#include "core/static_vector.h"
#include "core/deferred.h"
#include "core/platform.h"

#include <algorithm>
#include <set>
#include <string>
#include <vector>

namespace rhi::vk {

static constexpr VkSubgroupFeatureFlags kWaveOpsSubgroupFeatureMask =
    VK_SUBGROUP_FEATURE_BASIC_BIT | VK_SUBGROUP_FEATURE_VOTE_BIT | VK_SUBGROUP_FEATURE_ARITHMETIC_BIT |
    VK_SUBGROUP_FEATURE_BALLOT_BIT | VK_SUBGROUP_FEATURE_SHUFFLE_BIT | VK_SUBGROUP_FEATURE_SHUFFLE_RELATIVE_BIT |
    VK_SUBGROUP_FEATURE_CLUSTERED_BIT | VK_SUBGROUP_FEATURE_QUAD_BIT | VK_SUBGROUP_FEATURE_PARTITIONED_BIT_NV;

static Result queryCalibratedTimestampSupport(
    VulkanApi& api,
    const std::set<std::string>& extensionNames,
    CalibratedTimestampSupport& outSupport
)
{
    outSupport = {};

    const char* calibratedTimestampExtension = nullptr;
    if (extensionNames.count(VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME))
    {
        calibratedTimestampExtension = VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME;
    }
    else if (extensionNames.count(VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME))
    {
        calibratedTimestampExtension = VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME;
    }

    if (!calibratedTimestampExtension || !api.vkGetPhysicalDeviceCalibrateableTimeDomainsKHR)
    {
        return SLANG_OK;
    }

    uint32_t timeDomainCount = 0;
    SLANG_VK_RETURN_ON_FAIL(
        api.vkGetPhysicalDeviceCalibrateableTimeDomainsKHR(api.m_physicalDevice, &timeDomainCount, nullptr)
    );
    if (timeDomainCount == 0)
    {
        return SLANG_OK;
    }

    std::vector<VkTimeDomainKHR> timeDomains(timeDomainCount);
    SLANG_VK_RETURN_ON_FAIL(
        api.vkGetPhysicalDeviceCalibrateableTimeDomainsKHR(api.m_physicalDevice, &timeDomainCount, timeDomains.data())
    );

    const auto hasTimeDomain = [&](VkTimeDomainKHR domain)
    {
        return std::find(timeDomains.begin(), timeDomains.end(), domain) != timeDomains.end();
    };
    if (!hasTimeDomain(VK_TIME_DOMAIN_DEVICE_KHR))
    {
        return SLANG_OK;
    }

    struct Candidate
    {
        VkTimeDomainKHR vkDomain;
        CpuTimestampDomain cpuTimestampDomain;
        uint64_t cpuTimestampFrequency;
    };

    const CpuTimestampDomain cpuTimestampDomain = getCpuTimestampDomain();
    const uint64_t cpuTimestampFrequency = getCpuTimestampFrequency();
    if (cpuTimestampDomain == CpuTimestampDomain::Unknown || cpuTimestampFrequency == 0)
    {
        return SLANG_OK;
    }

    short_vector<Candidate, 3> candidates;
#if SLANG_WINDOWS_FAMILY
    if (cpuTimestampDomain == CpuTimestampDomain::QueryPerformanceCounter)
    {
        candidates.push_back({
            VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_KHR,
            CpuTimestampDomain::QueryPerformanceCounter,
            cpuTimestampFrequency,
        });
    }
#endif
#if SLANG_LINUX_FAMILY
    if (cpuTimestampDomain == CpuTimestampDomain::ClockMonotonicRaw)
    {
        candidates.push_back({
            VK_TIME_DOMAIN_CLOCK_MONOTONIC_RAW_KHR,
            CpuTimestampDomain::ClockMonotonicRaw,
            cpuTimestampFrequency,
        });
    }
    else if (cpuTimestampDomain == CpuTimestampDomain::ClockMonotonic)
    {
        candidates.push_back({
            VK_TIME_DOMAIN_CLOCK_MONOTONIC_KHR,
            CpuTimestampDomain::ClockMonotonic,
            cpuTimestampFrequency,
        });
    }
#endif

    for (const Candidate& candidate : candidates)
    {
        if (candidate.cpuTimestampFrequency != 0 && hasTimeDomain(candidate.vkDomain))
        {
            outSupport.available = true;
            outSupport.deviceExtensionName = calibratedTimestampExtension;
            outSupport.hostTimeDomain = candidate.vkDomain;
            outSupport.cpuTimestampDomain = candidate.cpuTimestampDomain;
            outSupport.cpuTimestampFrequency = candidate.cpuTimestampFrequency;
            break;
        }
    }

    return SLANG_OK;
}

DeviceImpl::DeviceImpl() {}

DeviceImpl::~DeviceImpl()
{
    // Wait and release command buffers before releasing their device-owned heaps.
    if (m_queue)
    {
        m_queue->waitAndReleaseCommandBuffers();
    }

    // Check the device queue is valid else, we can't wait on it..
    if (m_deviceQueue.isValid())
    {
        waitForGpu();
    }

    m_shaderObjectLayoutCache = decltype(m_shaderObjectLayoutCache)();
    m_shaderCache.free();
    m_uploadHeap.release();
    m_readbackHeap.release();

    if (m_api.vkDestroySampler)
    {
        m_api.vkDestroySampler(m_device, m_defaultSampler, nullptr);
    }

    if (m_queue)
    {
        m_queue->shutdown();
        m_queue.setNull();
    }
    m_deviceQueue.destroy();
    m_bindlessDescriptorSet.setNull();
    // After the queue shutdown released the command buffers and their heap arenas.
    m_descriptorHeapManager.setNull();

    descriptorSetAllocator.close();

    m_memoryAllocator.shutdown();

    if (m_device != VK_NULL_HANDLE)
    {
        if (!m_existingDeviceHandles.handles[2])
            m_api.vkDestroyDevice(m_device, nullptr);
        m_device = VK_NULL_HANDLE;
        if (m_debugReportCallback != VK_NULL_HANDLE)
            m_api.vkDestroyDebugUtilsMessengerEXT(m_api.m_instance, m_debugReportCallback, nullptr);
        if (m_api.m_instance != VK_NULL_HANDLE && !m_existingDeviceHandles.handles[0])
            m_api.vkDestroyInstance(m_api.m_instance, nullptr);
    }
}

void DeviceImpl::deferDelete(Resource* resource)
{
    SLANG_RHI_ASSERT(m_queue != nullptr);
    m_queue->deferDelete(resource);
}

VkBool32 DeviceImpl::handleDebugMessage(
    VkDebugUtilsMessageSeverityFlagBitsEXT messageSeverity,
    VkDebugUtilsMessageTypeFlagsEXT messageTypes,
    const VkDebugUtilsMessengerCallbackDataEXT* pCallbackData
)
{
    // Ignore: Undefined-Value-StorageImage-FormatMismatch-ImageView
    // https://docs.vulkan.org/spec/latest/chapters/textures.html#textures-format-validation
    // This happens because Slang does emit OpTypeImage with a format derived from the TextureXD<T> T type:
    // uint -> R32_UINT, uint2 -> R32G32_UINT, uint4 -> R32G32B32A32_UINT etc.
    // which might not be the actual type of the format of the image view.
    // Slang should be emitting unknown format, unless the format is explicitly set using the [[format("xxx")]]
    // attribute.
    if (pCallbackData->messageIdNumber == 20145586)
    {
        return VK_FALSE;
    }
    // Ignore: VUID-StandaloneSpirv-None-10684
    // https://vulkan.lunarg.com/doc/view/1.4.313.1/windows/antora/spec/latest/appendices/spirvenv.html#VUID-StandaloneSpirv-None-10684
    // Not quite clear why this is happening, but for now we will ignore it.
    if (pCallbackData->messageIdNumber == -1307510846)
    {
        return VK_FALSE;
    }

    // Ignore: VUID-VkWriteDescriptorSetAccelerationStructureKHR-pAccelerationStructures-03580
    // https://vulkan.lunarg.com/doc/view/1.4.321.1/windows/antora/spec/latest/chapters/descriptorsets.html#VUID-VkWriteDescriptorSetAccelerationStructureKHR-pAccelerationStructures-03580
    // Vulkan spec requires the nullDescriptor feature in VK_EXT_robustness2 to allow null-descriptors for acceleration
    // structures but currently complains even when nullDescriptor is available and enabled.
    if (pCallbackData->messageIdNumber == -1248876731)
    {
        return VK_FALSE;
    }

    // Ignore: VUID-VkShaderModuleCreateInfo-pCode-08737:
    // https://vulkan.lunarg.com/doc/view/1.4.321.1/windows/antora/spec/latest/chapters/shaders.html#VUID-VkShaderModuleCreateInfo-pCode-08737
    // This validation error is triggered by incorrect SPIR-V outputted by Slang:
    // https://github.com/shader-slang/slang/issues/11841
    if (pCallbackData->messageIdNumber == -1520283006)
    {
        return VK_FALSE;
    }

    DebugMessageType msgType = DebugMessageType::Info;

    const char* severity = "message";
    if (messageSeverity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)
    {
        severity = "warning";
        msgType = DebugMessageType::Warning;
    }
    if (messageSeverity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
    {
        severity = "error";
        msgType = DebugMessageType::Error;
    }

    // Message can be really big (it can be assembler dump for example)
    // Use a dynamic buffer to store
    Size bufferSize = strlen(pCallbackData->pMessage) + 1024;
    std::vector<char> bufferArray;
    bufferArray.resize(bufferSize);
    char* buffer = bufferArray.data();

    snprintf(
        buffer,
        bufferSize,
        "%s: %d - %s:\n%s\n",
        severity,
        pCallbackData->messageIdNumber,
        pCallbackData->pMessageIdName,
        pCallbackData->pMessage
    );

    handleMessage(msgType, DebugMessageSource::Driver, buffer);
    return VK_FALSE;
}

VKAPI_ATTR VkBool32 VKAPI_CALL DeviceImpl::debugMessageCallback(
    VkDebugUtilsMessageSeverityFlagBitsEXT messageSeverity,
    VkDebugUtilsMessageTypeFlagsEXT messageTypes,
    const VkDebugUtilsMessengerCallbackDataEXT* pCallbackData,
    void* pUserData
)
{
    return ((DeviceImpl*)pUserData)->handleDebugMessage(messageSeverity, messageTypes, pCallbackData);
}

void DeviceImpl::reportShaderAbortMessage()
{
    // No-op unless the full shader-abort round-trip was enabled at device creation (Feature::ShaderAbort)
    // and we still hold a device handle to query.
    if (!hasFeature(Feature::ShaderAbort) || m_device == VK_NULL_HANDLE)
        return;

    // vkGetDeviceFaultDebugInfoKHR is an error-path entry point, so load it on demand rather than
    // through the device proc table.
    auto vkGetDeviceFaultDebugInfoKHR =
        (PFN_vkGetDeviceFaultDebugInfoKHR)m_api.vkGetDeviceProcAddr(m_device, "vkGetDeviceFaultDebugInfoKHR");
    if (!vkGetDeviceFaultDebugInfoKHR)
        return;

    // Chain VkDeviceFaultShaderAbortMessageInfoKHR so the driver fills in the message produced by
    // OpAbortKHR. Use the standard two-call pattern: query the size first, then retrieve the data.
    VkDeviceFaultShaderAbortMessageInfoKHR abortInfo = {VK_STRUCTURE_TYPE_DEVICE_FAULT_SHADER_ABORT_MESSAGE_INFO_KHR};
    VkDeviceFaultDebugInfoKHR debugInfo = {VK_STRUCTURE_TYPE_DEVICE_FAULT_DEBUG_INFO_KHR};
    debugInfo.pNext = &abortInfo;

    if (vkGetDeviceFaultDebugInfoKHR(m_device, &debugInfo) != VK_SUCCESS || abortInfo.messageDataSize == 0)
        return;

    std::vector<char> buffer(abortInfo.messageDataSize);
    abortInfo.pMessageData = buffer.data();
    if (vkGetDeviceFaultDebugInfoKHR(m_device, &debugInfo) != VK_SUCCESS)
        return;

    // The message data is not guaranteed to be null-terminated; bound it to the reported size.
    std::string message(buffer.data(), buffer.size());
    handleMessage(DebugMessageType::Error, DebugMessageSource::Driver, ("Shader abort: " + message).c_str());
}

Result DeviceImpl::getNativeDeviceHandles(DeviceNativeHandles* outHandles)
{
    outHandles->handles[0].type = NativeHandleType::VkInstance;
    outHandles->handles[0].value = (uint64_t)m_api.m_instance;
    outHandles->handles[1].type = NativeHandleType::VkPhysicalDevice;
    outHandles->handles[1].value = (uint64_t)m_api.m_physicalDevice;
    outHandles->handles[2].type = NativeHandleType::VkDevice;
    outHandles->handles[2].value = (uint64_t)m_api.m_device;
    return SLANG_OK;
}

template<typename T>
static bool _hasAnySetBits(const T& val, size_t offset)
{
    const uint8_t* ptr = reinterpret_cast<const uint8_t*>(&val);
    for (size_t i = offset; i < sizeof(val); i++)
        if (ptr[i])
            return true;
    return false;
}

Result DeviceImpl::initVulkanInstance(
    const DeviceDesc& desc,
    const VulkanDeviceExtendedDesc* extendedDesc,
    const DebugLayerOptions& debugLayerOptions
)
{
    // Initialize Vulkan instance.
    VkInstance instance = VK_NULL_HANDLE;
    if (!desc.existingDeviceHandles.handles[0])
    {
        VkApplicationInfo applicationInfo = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
        applicationInfo.pApplicationName = "slang-rhi";
        applicationInfo.pEngineName = "slang-rhi";
        applicationInfo.apiVersion = VK_API_VERSION_1_1;
        applicationInfo.engineVersion = 1;
        applicationInfo.applicationVersion = 1;

        // Query the available instance extensions
        uint32_t extensionCount = 0;
        m_api.vkEnumerateInstanceExtensionProperties(NULL, &extensionCount, NULL);
        std::vector<VkExtensionProperties> extensions;
        extensions.resize(extensionCount);
        m_api.vkEnumerateInstanceExtensionProperties(NULL, &extensionCount, extensions.data());
        std::set<std::string> extensionNames;
        for (const auto& e : extensions)
            extensionNames.emplace(e.extensionName);

        std::vector<const char*> instanceExtensions;

#if SLANG_APPLE_FAMILY
        instanceExtensions.push_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
#endif
        instanceExtensions.push_back(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME);
        instanceExtensions.push_back(VK_KHR_EXTERNAL_MEMORY_CAPABILITIES_EXTENSION_NAME);
        instanceExtensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
        // Note: this extension is not yet supported by nvidia drivers, disable for now.
        // instanceExtensions.push_back("VK_GOOGLE_surfaceless_query");
#if SLANG_WINDOWS_FAMILY
        instanceExtensions.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
#elif SLANG_APPLE_FAMILY
        instanceExtensions.push_back(VK_EXT_METAL_SURFACE_EXTENSION_NAME);
#elif SLANG_LINUX_FAMILY
#if SLANG_ANDROID
        instanceExtensions.push_back(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME);
#else
        if (extensionNames.count(VK_KHR_XLIB_SURFACE_EXTENSION_NAME))
            instanceExtensions.push_back(VK_KHR_XLIB_SURFACE_EXTENSION_NAME);
        if (extensionNames.count(VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME))
            instanceExtensions.push_back(VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME);
#endif
#endif

        if (debugLayerOptions.isDebugLayersEnabled())
        {
            instanceExtensions.push_back(VK_EXT_DEBUG_REPORT_EXTENSION_NAME);
            instanceExtensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);

            if (debugLayerOptions.GPUAssistedValidation)
                instanceExtensions.push_back(VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME);
        }

        // Add user-provided instance extensions, skipping duplicates.
        if (extendedDesc && extendedDesc->instanceExtensionCount > 0)
        {
            std::set<std::string> existingExtensions(instanceExtensions.begin(), instanceExtensions.end());
            for (uint32_t i = 0; i < extendedDesc->instanceExtensionCount; ++i)
            {
                if (extendedDesc->instanceExtensions[i] &&
                    existingExtensions.find(extendedDesc->instanceExtensions[i]) == existingExtensions.end())
                {
                    instanceExtensions.push_back(extendedDesc->instanceExtensions[i]);
                    existingExtensions.insert(extendedDesc->instanceExtensions[i]);
                }
            }
        }

        VkInstanceCreateInfo instanceCreateInfo = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
#if SLANG_APPLE_FAMILY
        instanceCreateInfo.flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
#endif
        instanceCreateInfo.pApplicationInfo = &applicationInfo;
        instanceCreateInfo.enabledExtensionCount = (uint32_t)instanceExtensions.size();
        instanceCreateInfo.ppEnabledExtensionNames = instanceExtensions.data();

        const char* layerNames[] = {nullptr};

        VkValidationFeaturesEXT validationFeatures = {};
        std::vector<VkValidationFeatureEnableEXT> enabledValidationFeatures = {};
        std::vector<VkValidationFeatureDisableEXT> disabledValidationFeatures = {};
        if (debugLayerOptions.isDebugLayersEnabled())
        {
            if (debugLayerOptions.GPUAssistedValidation)
            {
                enabledValidationFeatures.push_back(VK_VALIDATION_FEATURE_ENABLE_GPU_ASSISTED_EXT);
                enabledValidationFeatures.push_back(VK_VALIDATION_FEATURE_ENABLE_GPU_ASSISTED_RESERVE_BINDING_SLOT_EXT);
            }

            if (!debugLayerOptions.coreValidation)
            {
                disabledValidationFeatures.push_back(VK_VALIDATION_FEATURE_DISABLE_CORE_CHECKS_EXT);
            }
            else
            {
                // Cannot use DebugPrintf if `CoreValidation` is disabled
                if (extendedDesc && extendedDesc->enableDebugPrintf)
                    enabledValidationFeatures.push_back(VK_VALIDATION_FEATURE_ENABLE_DEBUG_PRINTF_EXT);
            }

            uint32_t layerCount;
            m_api.vkEnumerateInstanceLayerProperties(&layerCount, nullptr);

            std::vector<VkLayerProperties> availableLayers;
            availableLayers.resize(layerCount);
            m_api.vkEnumerateInstanceLayerProperties(&layerCount, availableLayers.data());

            for (auto& layer : availableLayers)
            {
                if (strncmp(layer.layerName, "VK_LAYER_KHRONOS_validation", sizeof("VK_LAYER_KHRONOS_validation")) == 0)
                {
                    layerNames[0] = "VK_LAYER_KHRONOS_validation";
                    break;
                }
            }
            if (layerNames[0])
            {
                instanceCreateInfo.enabledLayerCount = SLANG_COUNT_OF(layerNames);
                instanceCreateInfo.ppEnabledLayerNames = layerNames;

                validationFeatures.sType = VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT;
                validationFeatures.enabledValidationFeatureCount = enabledValidationFeatures.size();
                validationFeatures.pEnabledValidationFeatures = enabledValidationFeatures.data();
                validationFeatures.disabledValidationFeatureCount = disabledValidationFeatures.size();
                validationFeatures.pDisabledValidationFeatures = disabledValidationFeatures.data();
                instanceCreateInfo.pNext = &validationFeatures;
            }
        }
        uint32_t apiVersionsToTry[] = {
            // VK_API_VERSION_1_4,
            VK_API_VERSION_1_3,
            VK_API_VERSION_1_2,
            VK_API_VERSION_1_1,
            VK_API_VERSION_1_0,
        };
        for (auto apiVersion : apiVersionsToTry)
        {
            applicationInfo.apiVersion = apiVersion;
            // If r is VK_ERROR_LAYER_NOT_PRESENT, it's almost certainly
            // because the layer shared library failed to load (we check that
            // the layer is known earlier). It might, for example, be absent
            // from the system library search path, and not referenced with an
            // absolute path in VkLayer_khronos_validation.json.
            const auto r = m_api.vkCreateInstance(&instanceCreateInfo, nullptr, &instance);
            if (r == VK_SUCCESS)
            {
                m_instanceApiVersion = apiVersion;
                break;
            }
        }
    }
    else
    {
        if (desc.existingDeviceHandles.handles[0].type != NativeHandleType::VkInstance)
        {
            return SLANG_FAIL;
        }
        instance = (VkInstance)desc.existingDeviceHandles.handles[0].value;
    }
    if (!instance)
    {
        return SLANG_FAIL;
    }
    SLANG_RETURN_ON_FAIL(m_api.initInstanceProcs(instance));

    if ((desc.enableRayTracingValidation || debugLayerOptions.isDebugLayersEnabled()) &&
        m_api.vkCreateDebugUtilsMessengerEXT)
    {
        VkDebugUtilsMessengerCreateInfoEXT messengerCreateInfo = {
            VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT
        };
        messengerCreateInfo.messageSeverity |= VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT;
        messengerCreateInfo.messageSeverity |= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT;
        messengerCreateInfo.messageSeverity |= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        messengerCreateInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                          VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                          VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        messengerCreateInfo.pfnUserCallback = &debugMessageCallback;
        messengerCreateInfo.pUserData = this;

        SLANG_VK_RETURN_ON_FAIL_REPORT(
            m_api.vkCreateDebugUtilsMessengerEXT(instance, &messengerCreateInfo, nullptr, &m_debugReportCallback),
            this
        );
    }
    return SLANG_OK;
}

Result DeviceImpl::initVulkanDevice(
    const DeviceDesc& desc,
    const VulkanDeviceExtendedDesc* extendedDesc,
    BackendImpl* backend,
    std::vector<Feature>& availableFeatures,
    std::vector<Capability>& availableCapabilities
)
{
    SLANG_RHI_ASSERT(m_api.m_instance != VK_NULL_HANDLE);

    availableFeatures.clear();
    availableCapabilities.clear();

    // Initialize Vulkan physical device.
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    if (!desc.existingDeviceHandles.handles[1])
    {
        const AdapterImpl* adapter = nullptr;
        SLANG_RETURN_ON_FAIL(selectAdapter(this, backend->getAdapters(), desc, adapter));

        uint32_t physicalDeviceCount = 0;
        SLANG_VK_RETURN_ON_FAIL_REPORT(
            m_api.vkEnumeratePhysicalDevices(m_api.m_instance, &physicalDeviceCount, nullptr),
            this
        );
        std::vector<VkPhysicalDevice> physicalDevices(physicalDeviceCount);
        SLANG_VK_RETURN_ON_FAIL_REPORT(
            m_api.vkEnumeratePhysicalDevices(m_api.m_instance, &physicalDeviceCount, physicalDevices.data()),
            this
        );

        // Find the physical device that matches the selected adapter UUID.
        for (uint32_t i = 0; i < physicalDeviceCount; i++)
        {
            VkPhysicalDeviceIDProperties idProps = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
            VkPhysicalDeviceProperties2 props = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
            props.pNext = &idProps;
            m_api.vkGetPhysicalDeviceProperties2(physicalDevices[i], &props);
            if (memcmp(adapter->m_deviceUUID, idProps.deviceUUID, VK_UUID_SIZE) == 0)
            {
                physicalDevice = physicalDevices[i];
                break;
            }
        }
    }
    else
    {
        if (desc.existingDeviceHandles.handles[1].type != NativeHandleType::VkPhysicalDevice)
        {
            return SLANG_FAIL;
        }
        physicalDevice = (VkPhysicalDevice)desc.existingDeviceHandles.handles[1].value;
    }
    if (!physicalDevice)
    {
        return SLANG_FAIL;
    }
    SLANG_RETURN_ON_FAIL(m_api.initPhysicalDevice(physicalDevice));

    // Query the available extensions
    uint32_t extensionCount = 0;
    m_api.vkEnumerateDeviceExtensionProperties(m_api.m_physicalDevice, NULL, &extensionCount, NULL);
    std::vector<VkExtensionProperties> extensions;
    extensions.resize(extensionCount);
    m_api.vkEnumerateDeviceExtensionProperties(m_api.m_physicalDevice, NULL, &extensionCount, extensions.data());
    std::set<std::string> extensionNames;
    for (const auto& e : extensions)
        extensionNames.emplace(e.extensionName);

    std::vector<const char*> deviceExtensions;
    deviceExtensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    deviceExtensions.push_back(VK_KHR_SHADER_NON_SEMANTIC_INFO_EXTENSION_NAME);
    availableCapabilities.push_back(Capability::SPV_KHR_non_semantic_info);
    availableCapabilities.push_back(Capability::spvNonSemanticInfoKHR);

    VkDeviceCreateInfo deviceCreateInfo = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    deviceCreateInfo.queueCreateInfoCount = 1;
    deviceCreateInfo.pEnabledFeatures = &m_api.m_deviceFeatures;

    // Get the device features (doesn't use, but useful when debugging)
    if (m_api.vkGetPhysicalDeviceFeatures2)
    {
        VkPhysicalDeviceFeatures2 deviceFeatures2 = {};
        deviceFeatures2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        m_api.vkGetPhysicalDeviceFeatures2(m_api.m_physicalDevice, &deviceFeatures2);
    }

    // Keep the enabled feature structure alive until vkCreateDevice consumes its pNext chain.
    VkPhysicalDevicePortabilitySubsetFeaturesKHR portabilitySubsetFeatures = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_FEATURES_KHR
    };
    if (extensionNames.count(VK_KHR_PORTABILITY_SUBSET_EXTENSION_NAME))
    {
        deviceExtensions.push_back(VK_KHR_PORTABILITY_SUBSET_EXTENSION_NAME);
        // Physical support does not establish which features an imported device enabled.
        m_supportsImageView2DOn3DImage = false;
        if (!desc.existingDeviceHandles.handles[2] && m_api.vkGetPhysicalDeviceFeatures2)
        {
            VkPhysicalDevicePortabilitySubsetFeaturesKHR supported = {
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_FEATURES_KHR
            };
            VkPhysicalDeviceFeatures2 deviceFeatures2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
            deviceFeatures2.pNext = &supported;
            m_api.vkGetPhysicalDeviceFeatures2(m_api.m_physicalDevice, &deviceFeatures2);
            portabilitySubsetFeatures.imageView2DOn3DImage = supported.imageView2DOn3DImage;
            portabilitySubsetFeatures.pNext = const_cast<void*>(deviceCreateInfo.pNext);
            deviceCreateInfo.pNext = &portabilitySubsetFeatures;
            m_supportsImageView2DOn3DImage = portabilitySubsetFeatures.imageView2DOn3DImage;
        }
    }

    VkPhysicalDeviceProperties basicProps = {};
    m_api.vkGetPhysicalDeviceProperties(m_api.m_physicalDevice, &basicProps);

    // Get the API version
    const uint32_t majorVersion = VK_VERSION_MAJOR(basicProps.apiVersion);
    const uint32_t minorVersion = VK_VERSION_MINOR(basicProps.apiVersion);
    m_hasSubgroupSizeControl = VK_MAKE_VERSION(majorVersion, minorVersion, 0) >= VK_API_VERSION_1_3 ||
                               extensionNames.count(VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME) != 0;

    auto& extendedFeatures = m_api.m_extendedFeatures;

#define EXTEND_DESC_CHAIN(head_, desc_)                                                                                \
    {                                                                                                                  \
        desc_.pNext = head_.pNext;                                                                                     \
        head_.pNext = &desc_;                                                                                          \
    }

    // API version check, can't use vkGetPhysicalDeviceProperties2 yet since this device might not
    // support it
    if (VK_MAKE_VERSION(majorVersion, minorVersion, 0) >= VK_API_VERSION_1_1 && m_api.vkGetPhysicalDeviceProperties2 &&
        m_api.vkGetPhysicalDeviceFeatures2)
    {
        // Get device features
        VkPhysicalDeviceFeatures2 deviceFeatures2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};

        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.inlineUniformBlockFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.rayTracingPipelineFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.rayQueryFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.rayTracingPositionFetchFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.rayTracingMotionBlurFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.rayTracingInvocationReorderFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.accelerationStructureFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.opacityMicromapFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.variablePointersFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.computeShaderDerivativesFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.extendedDynamicStateFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.storage16BitFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.robustness2Features);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.clockFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.atomicFloatFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.atomicFloat2Features);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.imageInt64AtomicFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.meshShaderFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.multiviewFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.fragmentShadingRateFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.rayTracingValidationFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.shaderDrawParametersFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.dynamicRenderingFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.customBorderColorFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.dynamicRenderingLocalReadFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.formats4444Features);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.shaderMaximalReconvergenceFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.shaderQuadControlFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.shaderIntegerDotProductFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.cooperativeVectorFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.rayTracingLinearSweptSpheresFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.clusterAccelerationStructureFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.cooperativeMatrix1Features);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.shaderFloat8Features);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.descriptorIndexingFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.mutableDescriptorTypeFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.pipelineBinaryFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.shaderSubgroupRotateFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.shaderReplicatedCompositesFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.fragmentShaderBarycentricFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.vertexAttributeRobustnessFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.fragmentShaderInterlockFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.shaderDemoteToHelperInvocationFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.shaderSubgroupPartitionedFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.shaderBfloat16Features);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.cooperativeMatrix2Features);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.shaderAbortFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.faultFeatures);
        EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.shaderConstantDataFeatures);
        if (extensionNames.count(VK_EXT_DESCRIPTOR_HEAP_EXTENSION_NAME))
        {
            EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.descriptorHeapFeatures);
        }
        // On Vulkan 1.4 devices, maintenance5 is read from vulkan14Features instead (see below).
        if (extensionNames.count(VK_KHR_MAINTENANCE_5_EXTENSION_NAME) &&
            VK_MAKE_VERSION(majorVersion, minorVersion, 0) < VK_API_VERSION_1_4)
        {
            EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.maintenance5Features);
        }

        if (VK_MAKE_VERSION(majorVersion, minorVersion, 0) >= VK_API_VERSION_1_2)
        {
            EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.vulkan12Features);
        }

        if (VK_MAKE_VERSION(majorVersion, minorVersion, 0) >= VK_API_VERSION_1_3)
        {
            EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.vulkan13Features);
        }

        if (VK_MAKE_VERSION(majorVersion, minorVersion, 0) >= VK_API_VERSION_1_4)
        {
            EXTEND_DESC_CHAIN(deviceFeatures2, extendedFeatures.vulkan14Features);
        }

        m_api.vkGetPhysicalDeviceFeatures2(m_api.m_physicalDevice, &deviceFeatures2);

        if (VK_MAKE_VERSION(majorVersion, minorVersion, 0) >= VK_API_VERSION_1_4)
        {
            extendedFeatures.maintenance5Features.maintenance5 = extendedFeatures.vulkan14Features.maintenance5;
        }

        if (deviceFeatures2.features.shaderResourceMinLod)
        {
            availableFeatures.push_back(Feature::ShaderResourceMinLod);
            availableCapabilities.push_back(Capability::spvMinLod);
        }
        if (deviceFeatures2.features.shaderFloat64)
        {
            availableFeatures.push_back(Feature::Double);
        }
        if (deviceFeatures2.features.shaderInt64)
        {
            availableFeatures.push_back(Feature::Int64);
        }
        if (deviceFeatures2.features.shaderInt16)
        {
            availableFeatures.push_back(Feature::Int16);
        }
        // If we have float16 features then enable
        if (extendedFeatures.vulkan12Features.shaderFloat16)
        {
            availableFeatures.push_back(Feature::Half);
        }

        const auto addFeatureExtension = [&](const bool feature, auto& featureStruct, const char* extension = nullptr)
        {
            if (!feature)
                return false;
            if (extension)
            {
                if (!extensionNames.count(extension))
                    return false;
                deviceExtensions.push_back(extension);
            }
            featureStruct.pNext = (void*)deviceCreateInfo.pNext;
            deviceCreateInfo.pNext = &featureStruct;
            return true;
        };

        // SIMPLE_EXTENSION_FEATURE(struct, feature member name, extension, code)
        // will check for the presence of the boolean feature member in struct and the availability of the extensions.
        // If they are both present then the extension is added, the struct linked into the deviceCreateInfo chain
        // and the code block is executed.
#define SIMPLE_EXTENSION_FEATURE(s, m, e, code)                                                                        \
    {                                                                                                                  \
        if (addFeatureExtension(s.m, s, e))                                                                            \
        {                                                                                                              \
            code                                                                                                       \
        }                                                                                                              \
    }

        // VK_KHR_shader_abort lets a shader call abort() (lowered by Slang to OpAbortKHR). Executing
        // it ceases the invocation and loses the device; the abort message is then retrievable only
        // via VK_KHR_device_fault (vkGetDeviceFaultDebugInfoKHR + VkDeviceFaultShaderAbortMessageInfoKHR).
        // VK_KHR_shader_abort hard-depends on both VK_KHR_device_fault and VK_KHR_shader_constant_data,
        // so the three must be enabled together. Feature::ShaderAbort is reported only when the whole
        // round-trip (abort + fault-message retrieval) is available, since that is what the dependent
        // runtime test (shader-slang/slang#11790) needs.
        if (extensionNames.count(VK_KHR_SHADER_ABORT_EXTENSION_NAME) &&
            extensionNames.count(VK_KHR_DEVICE_FAULT_EXTENSION_NAME) &&
            extensionNames.count(VK_KHR_SHADER_CONSTANT_DATA_EXTENSION_NAME) &&
            extendedFeatures.shaderAbortFeatures.shaderAbort && extendedFeatures.faultFeatures.deviceFault &&
            extendedFeatures.shaderConstantDataFeatures.shaderConstantData)
        {
            // Enable all three extensions/features together (shader_abort hard-depends on the other
            // two), chaining each queried feature struct into the device-create chain. The gate above
            // has already verified each feature bit, so every call here succeeds.
            addFeatureExtension(
                extendedFeatures.shaderConstantDataFeatures.shaderConstantData,
                extendedFeatures.shaderConstantDataFeatures,
                VK_KHR_SHADER_CONSTANT_DATA_EXTENSION_NAME
            );
            addFeatureExtension(
                extendedFeatures.faultFeatures.deviceFault,
                extendedFeatures.faultFeatures,
                VK_KHR_DEVICE_FAULT_EXTENSION_NAME
            );
            addFeatureExtension(
                extendedFeatures.shaderAbortFeatures.shaderAbort,
                extendedFeatures.shaderAbortFeatures,
                VK_KHR_SHADER_ABORT_EXTENSION_NAME
            );
            availableFeatures.push_back(Feature::ShaderAbort);
            availableCapabilities.push_back(Capability::SPV_KHR_abort);
            availableCapabilities.push_back(Capability::spvAbort);
        }

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.shaderDrawParametersFeatures,
            shaderDrawParameters,
            VK_KHR_SHADER_DRAW_PARAMETERS_EXTENSION_NAME,
            {}
        );

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.dynamicRenderingFeatures,
            dynamicRendering,
            VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME,
            {/* "dynamic-rendering" */}
        );

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.dynamicRenderingLocalReadFeatures,
            dynamicRenderingLocalRead,
            VK_KHR_DYNAMIC_RENDERING_LOCAL_READ_EXTENSION_NAME,
            {/* "dynamic-rendering" */}
        );

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.formats4444Features,
            formatA4R4G4B4,
            VK_EXT_4444_FORMATS_EXTENSION_NAME,
            {/* "b4g4r4a4-format" */}
        );

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.storage16BitFeatures,
            storageBuffer16BitAccess,
            VK_KHR_16BIT_STORAGE_EXTENSION_NAME,
            {/* "16-bit-storage" */}
        );

        // Enable each atomic extension when any of its features is supported. In particular, float32
        // min/max does not depend on float16 atomics. Report shader capabilities for buffer operations;
        // shared and image atomics still require their own storage-class-specific feature checks.
        const auto reportAtomicCapability = [&](bool supported, Capability extension, Capability capability)
        {
            if (supported)
            {
                availableCapabilities.push_back(extension);
                availableCapabilities.push_back(capability);
            }
        };
        const auto& atomicFloat = extendedFeatures.atomicFloatFeatures;
        const bool atomicFloatEnabled = addFeatureExtension(
            _hasAnySetBits(
                atomicFloat,
                offsetof(VkPhysicalDeviceShaderAtomicFloatFeaturesEXT, shaderBufferFloat32Atomics)
            ),
            extendedFeatures.atomicFloatFeatures,
            VK_EXT_SHADER_ATOMIC_FLOAT_EXTENSION_NAME
        );
        if (atomicFloatEnabled)
        {
            if (atomicFloat.shaderBufferFloat32Atomics)
                availableFeatures.push_back(Feature::AtomicFloat);
            reportAtomicCapability(
                atomicFloat.shaderBufferFloat32AtomicAdd,
                Capability::SPV_EXT_shader_atomic_float_add,
                Capability::spvAtomicFloat32AddEXT
            );
            reportAtomicCapability(
                atomicFloat.shaderBufferFloat64AtomicAdd,
                Capability::SPV_EXT_shader_atomic_float_add,
                Capability::spvAtomicFloat64AddEXT
            );
        }

        const auto& atomicFloat2 = extendedFeatures.atomicFloat2Features;
        if (addFeatureExtension(
                extensionNames.count(VK_EXT_SHADER_ATOMIC_FLOAT_EXTENSION_NAME) &&
                    _hasAnySetBits(
                        atomicFloat2,
                        offsetof(VkPhysicalDeviceShaderAtomicFloat2FeaturesEXT, shaderBufferFloat16Atomics)
                    ),
                extendedFeatures.atomicFloat2Features,
                VK_EXT_SHADER_ATOMIC_FLOAT_2_EXTENSION_NAME
            ))
        {
            // VK_EXT_shader_atomic_float2 depends on VK_EXT_shader_atomic_float even if none of
            // the latter's optional feature bits is supported.
            if (!atomicFloatEnabled)
                deviceExtensions.push_back(VK_EXT_SHADER_ATOMIC_FLOAT_EXTENSION_NAME);
            if (atomicFloat2.shaderBufferFloat16Atomics)
                availableFeatures.push_back(Feature::AtomicFloat);
            reportAtomicCapability(
                atomicFloat2.shaderBufferFloat16AtomicAdd,
                Capability::SPV_EXT_shader_atomic_float16_add,
                Capability::spvAtomicFloat16AddEXT
            );
            reportAtomicCapability(
                atomicFloat2.shaderBufferFloat16AtomicMinMax,
                Capability::SPV_EXT_shader_atomic_float_min_max,
                Capability::spvAtomicFloat16MinMaxEXT
            );
            reportAtomicCapability(
                atomicFloat2.shaderBufferFloat32AtomicMinMax,
                Capability::SPV_EXT_shader_atomic_float_min_max,
                Capability::spvAtomicFloat32MinMaxEXT
            );
            reportAtomicCapability(
                atomicFloat2.shaderBufferFloat64AtomicMinMax,
                Capability::SPV_EXT_shader_atomic_float_min_max,
                Capability::spvAtomicFloat64MinMaxEXT
            );
        }

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.imageInt64AtomicFeatures,
            shaderImageInt64Atomics,
            VK_EXT_SHADER_IMAGE_ATOMIC_INT64_EXTENSION_NAME,
            {/* "image-atomic-int64" */}
        );

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.extendedDynamicStateFeatures,
            extendedDynamicState,
            VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME,
            {
                // Physical support does not establish which extensions an imported device enabled.
                m_hasExtendedDynamicState = !desc.existingDeviceHandles.handles[2];
                if (m_hasExtendedDynamicState && m_api.m_deviceFeatures.multiViewport &&
                    (extendedFeatures.vulkan12Features.shaderOutputViewportIndex ||
                     extensionNames.count(VK_EXT_SHADER_VIEWPORT_INDEX_LAYER_EXTENSION_NAME)))
                    availableFeatures.push_back(Feature::ViewportArrayIndex);
            }
        );

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.customBorderColorFeatures,
            customBorderColors,
            VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME,
            { availableFeatures.push_back(Feature::CustomBorderColor); }
        );

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.vertexAttributeRobustnessFeatures,
            vertexAttributeRobustness,
            VK_EXT_VERTEX_ATTRIBUTE_ROBUSTNESS_EXTENSION_NAME,
            {/* Enable vertex attribute robustness to avoid validation errors */}
        );

        // Instances currently target at most Vulkan 1.3, so rotation still requires the KHR
        // extension even when the physical device supports Vulkan 1.4.
        if (addFeatureExtension(
                extendedFeatures.shaderSubgroupRotateFeatures.shaderSubgroupRotate,
                extendedFeatures.shaderSubgroupRotateFeatures,
                VK_KHR_SHADER_SUBGROUP_ROTATE_EXTENSION_NAME
            ))
        {
            availableCapabilities.push_back(Capability::SPV_KHR_subgroup_rotate);
            availableCapabilities.push_back(Capability::spvSubgroupRotateKHR);
            availableCapabilities.push_back(Capability::spvGroupNonUniformRotateKHR);
        }

        VkPhysicalDeviceProperties2 extendedProps = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        // See DeviceDesc::enableRayTracing for rationale.
        if (desc.enableRayTracing && extendedFeatures.accelerationStructureFeatures.accelerationStructure &&
            extensionNames.count(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) &&
            extensionNames.count(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME))
        {
            extendedFeatures.accelerationStructureFeatures.pNext = (void*)deviceCreateInfo.pNext;
            deviceCreateInfo.pNext = &extendedFeatures.accelerationStructureFeatures;
            deviceExtensions.push_back(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
            deviceExtensions.push_back(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
            availableFeatures.push_back(Feature::AccelerationStructure);
            EXTEND_DESC_CHAIN(extendedProps, m_api.m_accelerationStructureProperties);

            const bool hasSynchronization2 = VK_MAKE_VERSION(majorVersion, minorVersion, 0) >= VK_API_VERSION_1_3 ||
                                             extensionNames.count(VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME);
            if (hasSynchronization2)
            {
                SIMPLE_EXTENSION_FEATURE(
                    extendedFeatures.opacityMicromapFeatures,
                    micromap,
                    VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME,
                    {
                        if (VK_MAKE_VERSION(majorVersion, minorVersion, 0) < VK_API_VERSION_1_3)
                            deviceExtensions.push_back(VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME);
                        availableFeatures.push_back(Feature::OpacityMicromap);
                    }
                );
            }

            // These both depend on VK_KHR_acceleration_structure

            SIMPLE_EXTENSION_FEATURE(
                extendedFeatures.rayTracingPipelineFeatures,
                rayTracingPipeline,
                VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME,
                {
                    availableFeatures.push_back(Feature::RayTracing);
                    availableCapabilities.push_back(Capability::SPV_KHR_ray_tracing);
                    availableCapabilities.push_back(Capability::spvRayTracingKHR);
                }
            );

            SIMPLE_EXTENSION_FEATURE(
                extendedFeatures.rayTracingPositionFetchFeatures,
                rayTracingPositionFetch,
                VK_KHR_RAY_TRACING_POSITION_FETCH_EXTENSION_NAME,
                {
                    availableCapabilities.push_back(Capability::SPV_KHR_ray_tracing_position_fetch);
                    availableCapabilities.push_back(Capability::spvRayTracingPositionFetchKHR);
                    if (extendedFeatures.rayQueryFeatures.rayQuery)
                    {
                        availableCapabilities.push_back(Capability::spvRayQueryPositionFetchKHR);
                    }
                }
            );

            SIMPLE_EXTENSION_FEATURE(extendedFeatures.rayQueryFeatures, rayQuery, VK_KHR_RAY_QUERY_EXTENSION_NAME, {
                availableFeatures.push_back(Feature::RayQuery);
                availableCapabilities.push_back(Capability::SPV_KHR_ray_query);
                availableCapabilities.push_back(Capability::spvRayQueryKHR);
            });

            if ((extendedFeatures.rayTracingLinearSweptSpheresFeatures.spheres ||
                 extendedFeatures.rayTracingLinearSweptSpheresFeatures.linearSweptSpheres) &&
                extensionNames.count(VK_NV_RAY_TRACING_LINEAR_SWEPT_SPHERES_EXTENSION_NAME))
            {
                extendedFeatures.rayTracingLinearSweptSpheresFeatures.pNext = (void*)deviceCreateInfo.pNext;
                deviceCreateInfo.pNext = &extendedFeatures.rayTracingLinearSweptSpheresFeatures;
                deviceExtensions.push_back(VK_NV_RAY_TRACING_LINEAR_SWEPT_SPHERES_EXTENSION_NAME);
                if (extendedFeatures.rayTracingLinearSweptSpheresFeatures.spheres)
                {
                    availableFeatures.push_back(Feature::AccelerationStructureSpheres);
                    availableCapabilities.push_back(Capability::SPV_NV_linear_swept_spheres);
                    availableCapabilities.push_back(Capability::spvRayTracingSpheresGeometryNV);
                }
                if (extendedFeatures.rayTracingLinearSweptSpheresFeatures.linearSweptSpheres)
                {
                    availableFeatures.push_back(Feature::AccelerationStructureLinearSweptSpheres);
                    availableCapabilities.push_back(Capability::SPV_NV_linear_swept_spheres);
                    availableCapabilities.push_back(Capability::spvRayTracingLinearSweptSpheresGeometryNV);
                }
            }

            SIMPLE_EXTENSION_FEATURE(
                extendedFeatures.clusterAccelerationStructureFeatures,
                clusterAccelerationStructure,
                VK_NV_CLUSTER_ACCELERATION_STRUCTURE_EXTENSION_NAME,
                {
                    availableFeatures.push_back(Feature::ClusterAccelerationStructure);
                    EXTEND_DESC_CHAIN(extendedProps, m_api.m_clusterAccelerationStructureProperties);
                    availableCapabilities.push_back(Capability::SPV_NV_cluster_acceleration_structure);
                    availableCapabilities.push_back(Capability::spvRayTracingClusterAccelerationStructureNV);
                }
            );
        }

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.inlineUniformBlockFeatures,
            inlineUniformBlock,
            VK_EXT_INLINE_UNIFORM_BLOCK_EXTENSION_NAME,
            {/* "inline-uniform-block" */}
        );

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.robustness2Features,
            nullDescriptor,
            VK_EXT_ROBUSTNESS_2_EXTENSION_NAME,
            {/* "robustness2" */}
        );

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.clockFeatures,
            shaderDeviceClock,
            VK_KHR_SHADER_CLOCK_EXTENSION_NAME,
            {
                availableFeatures.push_back(Feature::RealtimeClock);
                availableCapabilities.push_back(Capability::SPV_KHR_shader_clock);
                availableCapabilities.push_back(Capability::spvShaderClockKHR);
            }
        );

        SIMPLE_EXTENSION_FEATURE(extendedFeatures.meshShaderFeatures, meshShader, VK_EXT_MESH_SHADER_EXTENSION_NAME, {
            availableFeatures.push_back(Feature::MeshShader);
            availableCapabilities.push_back(Capability::SPV_EXT_mesh_shader);
            availableCapabilities.push_back(Capability::spvMeshShadingEXT);
        });

        SIMPLE_EXTENSION_FEATURE(extendedFeatures.multiviewFeatures, multiview, VK_KHR_MULTIVIEW_EXTENSION_NAME, {
            availableFeatures.push_back(Feature::MultiView);
        });

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.fragmentShadingRateFeatures,
            primitiveFragmentShadingRate,
            VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME,
            { availableFeatures.push_back(Feature::FragmentShadingRate); }
        );

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.rayTracingInvocationReorderFeatures,
            rayTracingInvocationReorder,
            VK_NV_RAY_TRACING_INVOCATION_REORDER_EXTENSION_NAME,
            {
                availableFeatures.push_back(Feature::ShaderExecutionReordering);
                availableCapabilities.push_back(Capability::SPV_NV_shader_invocation_reorder);
                availableCapabilities.push_back(Capability::spvShaderInvocationReorderNV);
                availableCapabilities.push_back(Capability::spirv_nv);
            }
        );

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.variablePointersFeatures,
            variablePointers,
            VK_KHR_VARIABLE_POINTERS_EXTENSION_NAME,
            {
                availableCapabilities.push_back(Capability::SPV_KHR_variable_pointers);
                availableCapabilities.push_back(Capability::spvVariablePointersKHR);
            }
        );

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.computeShaderDerivativesFeatures,
            computeDerivativeGroupQuads,
            VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME,
            {
                availableCapabilities.push_back(Capability::SPV_KHR_compute_shader_derivatives);
                availableCapabilities.push_back(Capability::spvComputeShaderDerivativesKHR);
            }
        );
        // Also enable VK_NV_compute_shader_derivatives even if VK_KHR_compute_shader_derivatives is available.
        // This avoids warnings from the validation layer if the NV specific intrinsics are used.
        if (extensionNames.count(VK_NV_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME))
        {
            deviceExtensions.push_back(VK_NV_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME);
        }

        if (desc.enableRayTracingValidation)
        {
            // If unsupported, fail
            if (!extendedFeatures.rayTracingValidationFeatures.rayTracingValidation)
            {
                printWarning("Raytracing validation requested but not available.\n");
            }
            else
            {
                SIMPLE_EXTENSION_FEATURE(
                    extendedFeatures.rayTracingValidationFeatures,
                    rayTracingValidation,
                    VK_NV_RAY_TRACING_VALIDATION_EXTENSION_NAME,
                    { availableFeatures.push_back(Feature::RayTracingValidation); }
                );
            }
        }

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.shaderMaximalReconvergenceFeatures,
            shaderMaximalReconvergence,
            VK_KHR_SHADER_MAXIMAL_RECONVERGENCE_EXTENSION_NAME,
            {
                availableCapabilities.push_back(Capability::SPV_KHR_maximal_reconvergence);
                availableCapabilities.push_back(Capability::spvMaximalReconvergenceKHR);
            }
        );

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.shaderQuadControlFeatures,
            shaderQuadControl,
            VK_KHR_SHADER_QUAD_CONTROL_EXTENSION_NAME,
            {
                availableCapabilities.push_back(Capability::SPV_KHR_quad_control);
                availableCapabilities.push_back(Capability::spvQuadControlKHR);
            }
        );

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.shaderIntegerDotProductFeatures,
            shaderIntegerDotProduct,
            VK_KHR_SHADER_INTEGER_DOT_PRODUCT_EXTENSION_NAME,
            {/* "integer-dot-product" */}
        );

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.cooperativeVectorFeatures,
            cooperativeVector,
            VK_NV_COOPERATIVE_VECTOR_EXTENSION_NAME,
            {
                availableFeatures.push_back(Feature::CooperativeVector);
                availableCapabilities.push_back(Capability::SPV_NV_cooperative_vector);
                availableCapabilities.push_back(Capability::spvCooperativeVectorNV);
                if (extendedFeatures.cooperativeVectorFeatures.cooperativeVectorTraining)
                {
                    availableCapabilities.push_back(Capability::spvCooperativeVectorTrainingNV);
                }
            }
        );

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.cooperativeMatrix1Features,
            cooperativeMatrix,
            VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME,
            {
                availableFeatures.push_back(Feature::CooperativeMatrix);
                availableCapabilities.push_back(Capability::SPV_KHR_cooperative_matrix);
                availableCapabilities.push_back(Capability::spvCooperativeMatrixKHR);
            }
        );

        // VK_EXT_shader_float8 is required for cooperative matrix types FloatE4M3 and FloatE5M2.
        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.shaderFloat8Features,
            shaderFloat8,
            VK_EXT_SHADER_FLOAT8_EXTENSION_NAME,
            {
                availableFeatures.push_back(Feature::Float8);
                availableCapabilities.push_back(Capability::SPV_EXT_float8);
                availableCapabilities.push_back(Capability::spvFloat8EXT);
            }
        );

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.shaderBfloat16Features,
            shaderBFloat16Type,
            VK_KHR_SHADER_BFLOAT16_EXTENSION_NAME,
            {
                availableFeatures.push_back(Feature::Bfloat16);
                availableCapabilities.push_back(Capability::SPV_KHR_bfloat16);
                availableCapabilities.push_back(Capability::spvBFloat16KHR);
            }
        );

        // VK_NV_cooperative_matrix2 has independent feature bits - one does not imply another - so
        // each is reported on its own bit and the extension is enabled whenever any exposed bit is
        // supported. The gate lists exactly the bits mapped to a Feature/Capability below (flexible
        // dimensions has no SPIR-V capability and is not exposed, so it is not part of the gate). It
        // also depends on VK_KHR_cooperative_matrix (its capabilities require SPV_KHR_cooperative_matrix),
        // so it is enabled only when that dependency is also enabled - keeping the enabled-extension
        // list valid. The queried struct is inserted into the device pNext chain exactly once; a
        // second insertion would self-link its pNext.
        {
            const auto& coopMat2 = extendedFeatures.cooperativeMatrix2Features;
            const bool anyCoopMat2Feature =
                coopMat2.cooperativeMatrixWorkgroupScope || coopMat2.cooperativeMatrixReductions ||
                coopMat2.cooperativeMatrixConversions || coopMat2.cooperativeMatrixPerElementOperations ||
                coopMat2.cooperativeMatrixTensorAddressing || coopMat2.cooperativeMatrixBlockLoads;
            // The KHR block above enables VK_KHR_cooperative_matrix under exactly this condition.
            const bool khrCoopMatrixEnabled = extendedFeatures.cooperativeMatrix1Features.cooperativeMatrix &&
                                              extensionNames.count(VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME) > 0;
            if (khrCoopMatrixEnabled && addFeatureExtension(
                                            anyCoopMat2Feature,
                                            extendedFeatures.cooperativeMatrix2Features,
                                            VK_NV_COOPERATIVE_MATRIX_2_EXTENSION_NAME
                                        ))
            {
                if (coopMat2.cooperativeMatrixWorkgroupScope)
                {
                    availableFeatures.push_back(Feature::CooperativeMatrix2);
                    availableCapabilities.push_back(Capability::SPV_NV_cooperative_matrix2);
                }
                if (coopMat2.cooperativeMatrixReductions)
                {
                    availableFeatures.push_back(Feature::CooperativeMatrixReductions);
                    availableCapabilities.push_back(Capability::spvCooperativeMatrixReductionsNV);
                }
                if (coopMat2.cooperativeMatrixConversions)
                {
                    availableFeatures.push_back(Feature::CooperativeMatrixConversions);
                    availableCapabilities.push_back(Capability::spvCooperativeMatrixConversionsNV);
                }
                if (coopMat2.cooperativeMatrixPerElementOperations)
                {
                    availableFeatures.push_back(Feature::CooperativeMatrixPerElementOperations);
                    availableCapabilities.push_back(Capability::spvCooperativeMatrixPerElementOperationsNV);
                }
                if (coopMat2.cooperativeMatrixTensorAddressing)
                {
                    availableFeatures.push_back(Feature::CooperativeMatrixTensorAddressing);
                    // This bit enables both the CooperativeMatrixTensorAddressingNV and the standalone
                    // TensorAddressingNV SPIR-V capability (TensorView/TensorLayout), so advertise both.
                    availableCapabilities.push_back(Capability::spvCooperativeMatrixTensorAddressingNV);
                    availableCapabilities.push_back(Capability::spvTensorAddressingNV);
                }
                if (coopMat2.cooperativeMatrixBlockLoads)
                {
                    availableFeatures.push_back(Feature::CooperativeMatrixBlockLoads);
                    availableCapabilities.push_back(Capability::spvCooperativeMatrixBlockLoadsNV);
                }
            }
        }

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.mutableDescriptorTypeFeatures,
            mutableDescriptorType,
            VK_EXT_MUTABLE_DESCRIPTOR_TYPE_EXTENSION_NAME,
            {}
        );

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.pipelineBinaryFeatures,
            pipelineBinaries,
            VK_KHR_PIPELINE_BINARY_EXTENSION_NAME,
            { deviceExtensions.push_back(VK_KHR_MAINTENANCE_5_EXTENSION_NAME); }
        );

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.shaderReplicatedCompositesFeatures,
            shaderReplicatedComposites,
            VK_EXT_SHADER_REPLICATED_COMPOSITES_EXTENSION_NAME,
            {
                availableCapabilities.push_back(Capability::SPV_EXT_replicated_composites);
                availableCapabilities.push_back(Capability::spvReplicatedCompositesEXT);
            }
        );

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.fragmentShaderBarycentricFeatures,
            fragmentShaderBarycentric,
            VK_KHR_FRAGMENT_SHADER_BARYCENTRIC_EXTENSION_NAME,
            {
                availableFeatures.push_back(Feature::Barycentrics);
                availableCapabilities.push_back(Capability::SPV_KHR_fragment_shader_barycentric);
                availableCapabilities.push_back(Capability::spvFragmentBarycentricKHR);
            }
        );

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.shaderDemoteToHelperInvocationFeatures,
            shaderDemoteToHelperInvocation,
            VK_EXT_SHADER_DEMOTE_TO_HELPER_INVOCATION_EXTENSION_NAME,
            {
                availableCapabilities.push_back(Capability::SPV_EXT_demote_to_helper_invocation);
                availableCapabilities.push_back(Capability::spvDemoteToHelperInvocationEXT);
            }
        );

        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.rayTracingMotionBlurFeatures,
            rayTracingMotionBlur,
            VK_NV_RAY_TRACING_MOTION_BLUR_EXTENSION_NAME,
            {
                availableFeatures.push_back(Feature::RayTracingMotionBlur);
                availableCapabilities.push_back(Capability::SPV_NV_ray_tracing_motion_blur);
                availableCapabilities.push_back(Capability::spvRayTracingMotionBlurNV);
            }
        );

        // The EXT version needs both the extension and the shaderSubgroupPartitioned feature. The NV version is
        // enabled further below, because it reports its support through a subgroup property instead of a feature.
        // Feature::SubgroupPartitionedEXT is the EXT version, which is the one that Slang uses by default.
        SIMPLE_EXTENSION_FEATURE(
            extendedFeatures.shaderSubgroupPartitionedFeatures,
            shaderSubgroupPartitioned,
            VK_EXT_SHADER_SUBGROUP_PARTITIONED_EXTENSION_NAME,
            { availableFeatures.push_back(Feature::SubgroupPartitionedEXT); }
        );

#undef SIMPLE_EXTENSION_FEATURE

        // Descriptor heaps are opt-in (VulkanDeviceExtendedDesc::enableDescriptorHeap).
        // They need maintenance5 (pipeline create flags 2) and buffer device addresses.
        if (extendedDesc && extendedDesc->enableDescriptorHeap)
        {
            const char* unavailableReason = nullptr;
            if (desc.existingDeviceHandles.handles[2])
                unavailableReason = "not supported with existing device handles";
            else if (!extensionNames.count(VK_EXT_DESCRIPTOR_HEAP_EXTENSION_NAME) ||
                     !extendedFeatures.descriptorHeapFeatures.descriptorHeap)
                unavailableReason = "VK_EXT_descriptor_heap is not supported";
            else if (!extendedFeatures.vulkan12Features.bufferDeviceAddress)
                unavailableReason = "bufferDeviceAddress is not supported";
            else if (!extensionNames.count(VK_KHR_MAINTENANCE_5_EXTENSION_NAME) ||
                     !extendedFeatures.maintenance5Features.maintenance5)
                unavailableReason = "VK_KHR_maintenance5 is not supported";

            if (unavailableReason)
            {
                printWarning(
                    "Descriptor heaps were requested but are not available (%s). Using descriptor sets.\n",
                    unavailableReason
                );
            }
            else
            {
                // The maintenance5 extension may already be enabled (pipeline binaries).
                if (std::find_if(
                        deviceExtensions.begin(),
                        deviceExtensions.end(),
                        [](const char* name)
                        {
                            return std::strcmp(name, VK_KHR_MAINTENANCE_5_EXTENSION_NAME) == 0;
                        }
                    ) == deviceExtensions.end())
                {
                    deviceExtensions.push_back(VK_KHR_MAINTENANCE_5_EXTENSION_NAME);
                }
                extendedFeatures.maintenance5Features = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR};
                extendedFeatures.maintenance5Features.maintenance5 = VK_TRUE;
                addFeatureExtension(true, extendedFeatures.maintenance5Features);

                extendedFeatures.descriptorHeapFeatures.descriptorHeapCaptureReplay = VK_FALSE;
                addFeatureExtension(
                    true,
                    extendedFeatures.descriptorHeapFeatures,
                    VK_EXT_DESCRIPTOR_HEAP_EXTENSION_NAME
                );
                m_descriptorHeapEnabled = true;
            }
        }

        SLANG_RETURN_ON_FAIL(queryCalibratedTimestampSupport(m_api, extensionNames, m_calibratedTimestampSupport));
        if (m_calibratedTimestampSupport.available && !desc.existingDeviceHandles.handles[2])
        {
            deviceExtensions.push_back(m_calibratedTimestampSupport.deviceExtensionName);
        }

        if (extendedFeatures.vulkan12Features.shaderBufferInt64Atomics)
        {
            availableFeatures.push_back(Feature::AtomicInt64);
            availableCapabilities.push_back(Capability::spvInt64Atomics);
        }

        if (extendedFeatures.vulkan12Features.bufferDeviceAddress)
        {
            availableCapabilities.push_back(Capability::SPV_EXT_physical_storage_buffer);
            availableCapabilities.push_back(Capability::SPV_KHR_physical_storage_buffer);
            availableCapabilities.push_back(Capability::spvPhysicalStorageBufferEXT);
            availableCapabilities.push_back(Capability::spvPhysicalStorageBufferKHR);
        }
        if (extendedFeatures.vulkan12Features.vulkanMemoryModel)
        {
            availableCapabilities.push_back(Capability::SPV_KHR_vulkan_memory_model);
            availableCapabilities.push_back(Capability::spvVulkanMemoryModelKHR);
            if (extendedFeatures.vulkan12Features.vulkanMemoryModelDeviceScope)
            {
                availableCapabilities.push_back(Capability::spvVulkanMemoryModelDeviceScopeKHR);
            }
        }

        if (_hasAnySetBits(
                extendedFeatures.vulkan12Features,
                offsetof(VkPhysicalDeviceVulkan12Features, pNext) + sizeof(void*)
            ))
        {
            extendedFeatures.vulkan12Features.pNext = (void*)deviceCreateInfo.pNext;
            deviceCreateInfo.pNext = &extendedFeatures.vulkan12Features;
        }

        VkPhysicalDeviceRayTracingPipelinePropertiesKHR rtpProps = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR
        };
        VkPhysicalDeviceSubgroupProperties subgroupProps = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};

        EXTEND_DESC_CHAIN(extendedProps, rtpProps);
        EXTEND_DESC_CHAIN(extendedProps, subgroupProps);

        m_api.vkGetPhysicalDeviceProperties2(m_api.m_physicalDevice, &extendedProps);
        m_api.m_rayTracingPipelineProperties = rtpProps;

        // Report subgroup capabilities independently of the approximate WaveOps feature.
        static constexpr std::pair<VkSubgroupFeatureFlagBits, Capability> subgroupCapabilities[] = {
            {VK_SUBGROUP_FEATURE_BASIC_BIT, Capability::spvGroupNonUniform},
            {VK_SUBGROUP_FEATURE_VOTE_BIT, Capability::spvGroupNonUniformVote},
            {VK_SUBGROUP_FEATURE_ARITHMETIC_BIT, Capability::spvGroupNonUniformArithmetic},
            {VK_SUBGROUP_FEATURE_BALLOT_BIT, Capability::spvGroupNonUniformBallot},
            {VK_SUBGROUP_FEATURE_SHUFFLE_BIT, Capability::spvGroupNonUniformShuffle},
            {VK_SUBGROUP_FEATURE_SHUFFLE_RELATIVE_BIT, Capability::spvGroupNonUniformShuffleRelative},
            {VK_SUBGROUP_FEATURE_CLUSTERED_BIT, Capability::spvGroupNonUniformClustered},
            {VK_SUBGROUP_FEATURE_QUAD_BIT, Capability::spvGroupNonUniformQuad},
        };
        for (const auto& [operation, capability] : subgroupCapabilities)
        {
            if (subgroupProps.supportedOperations & operation)
            {
                availableCapabilities.push_back(capability);
            }
        }

        // Approximate DX12's WaveOps boolean
        if (subgroupProps.supportedOperations & kWaveOpsSubgroupFeatureMask)
        {
            availableFeatures.push_back(Feature::WaveOps);
        }

        if (extensionNames.count("VK_KHR_external_memory"))
        {
            deviceExtensions.push_back(VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME);
#if SLANG_WINDOWS_FAMILY
            if (extensionNames.count("VK_KHR_external_memory_win32"))
            {
                deviceExtensions.push_back(VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME);
            }
#else
            if (extensionNames.count("VK_KHR_external_memory_fd"))
            {
                deviceExtensions.push_back(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
            }
#endif
        }
        if (extensionNames.count(VK_KHR_EXTERNAL_SEMAPHORE_EXTENSION_NAME))
        {
            deviceExtensions.push_back(VK_KHR_EXTERNAL_SEMAPHORE_EXTENSION_NAME);
#if SLANG_WINDOWS_FAMILY
            if (extensionNames.count(VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME))
            {
                deviceExtensions.push_back(VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME);
            }
#else
            if (extensionNames.count(VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME))
            {
                deviceExtensions.push_back(VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
            }
#endif
        }
        if (extensionNames.count(VK_EXT_CONSERVATIVE_RASTERIZATION_EXTENSION_NAME))
        {
            deviceExtensions.push_back(VK_EXT_CONSERVATIVE_RASTERIZATION_EXTENSION_NAME);
            availableFeatures.push_back(Feature::ConservativeRasterization);
            availableCapabilities.push_back(Capability::SPV_EXT_fragment_fully_covered);
            availableCapabilities.push_back(Capability::spvFragmentFullyCoveredEXT);
        }
        if (extensionNames.count(VK_EXT_FRAGMENT_SHADER_INTERLOCK_EXTENSION_NAME))
        {
            deviceExtensions.push_back(VK_EXT_FRAGMENT_SHADER_INTERLOCK_EXTENSION_NAME);
            // availableFeatures.push_back(Feature::RasterizerOrderedViews); TODO should this be enabled?
            availableCapabilities.push_back(Capability::SPV_EXT_fragment_shader_interlock);
            if (extendedFeatures.fragmentShaderInterlockFeatures.fragmentShaderPixelInterlock)
            {
                availableCapabilities.push_back(Capability::spvFragmentShaderPixelInterlockEXT);
            }
        }
        if (extensionNames.count(VK_EXT_SHADER_VIEWPORT_INDEX_LAYER_EXTENSION_NAME))
        {
            deviceExtensions.push_back(VK_EXT_SHADER_VIEWPORT_INDEX_LAYER_EXTENSION_NAME);
        }
        // See DeviceDesc::enableCUDALaunchFromGfx for rationale.
        if (desc.enableCUDALaunchFromGfx && extensionNames.count(VK_NVX_BINARY_IMPORT_EXTENSION_NAME))
        {
            deviceExtensions.push_back(VK_NVX_BINARY_IMPORT_EXTENSION_NAME);
        }
        if (extensionNames.count(VK_NVX_IMAGE_VIEW_HANDLE_EXTENSION_NAME))
        {
            deviceExtensions.push_back(VK_NVX_IMAGE_VIEW_HANDLE_EXTENSION_NAME);
        }
        if (extensionNames.count(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME))
        {
            deviceExtensions.push_back(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME);
        }
        if (extensionNames.count(VK_NV_SHADER_SUBGROUP_PARTITIONED_EXTENSION_NAME))
        {
            deviceExtensions.push_back(VK_NV_SHADER_SUBGROUP_PARTITIONED_EXTENSION_NAME);
            if (subgroupProps.supportedOperations & VK_SUBGROUP_FEATURE_PARTITIONED_BIT_NV)
            {
                availableCapabilities.push_back(Capability::SPV_NV_shader_subgroup_partitioned);
                availableCapabilities.push_back(Capability::spvGroupNonUniformPartitionedNV);
            }
        }
    }

    if (extendedFeatures.vulkan12Features.descriptorIndexing)
    {
        availableCapabilities.push_back(Capability::SPV_EXT_descriptor_indexing);
    }

    if (extendedFeatures.vulkan12Features.descriptorIndexing &&
        extendedFeatures.descriptorIndexingFeatures.shaderSampledImageArrayNonUniformIndexing &&
        extendedFeatures.descriptorIndexingFeatures.shaderStorageBufferArrayNonUniformIndexing &&
        extendedFeatures.descriptorIndexingFeatures.shaderStorageImageArrayNonUniformIndexing &&
        extendedFeatures.descriptorIndexingFeatures.shaderUniformTexelBufferArrayNonUniformIndexing &&
        extendedFeatures.descriptorIndexingFeatures.shaderStorageTexelBufferArrayNonUniformIndexing &&
        extendedFeatures.descriptorIndexingFeatures.descriptorBindingSampledImageUpdateAfterBind &&
        extendedFeatures.descriptorIndexingFeatures.descriptorBindingStorageImageUpdateAfterBind &&
        extendedFeatures.descriptorIndexingFeatures.descriptorBindingStorageBufferUpdateAfterBind &&
        extendedFeatures.descriptorIndexingFeatures.descriptorBindingUniformTexelBufferUpdateAfterBind &&
        extendedFeatures.descriptorIndexingFeatures.descriptorBindingStorageTexelBufferUpdateAfterBind &&
        extendedFeatures.descriptorIndexingFeatures.descriptorBindingUpdateUnusedWhilePending &&
        extendedFeatures.descriptorIndexingFeatures.descriptorBindingPartiallyBound &&
        extendedFeatures.mutableDescriptorTypeFeatures.mutableDescriptorType)
    {
        availableFeatures.push_back(Feature::Bindless);
    }

    if (extendedFeatures.vulkan13Features.shaderDemoteToHelperInvocation)
    {
        availableCapabilities.push_back(Capability::spvDemoteToHelperInvocation);
    }

    // Detect SPIRV version
    availableCapabilities.push_back(Capability::_spirv_1_0);
    if (VK_MAKE_VERSION(majorVersion, minorVersion, 0) >= VK_API_VERSION_1_1)
    {
        availableCapabilities.push_back(Capability::_spirv_1_1);
        availableCapabilities.push_back(Capability::_spirv_1_2);
        availableCapabilities.push_back(Capability::_spirv_1_3);
    }
    if (VK_MAKE_VERSION(majorVersion, minorVersion, 0) >= VK_API_VERSION_1_2)
    {
        availableCapabilities.push_back(Capability::_spirv_1_4);
        availableCapabilities.push_back(Capability::_spirv_1_5);
    }
    if (VK_MAKE_VERSION(majorVersion, minorVersion, 0) >= VK_API_VERSION_1_3)
    {
        availableCapabilities.push_back(Capability::_spirv_1_6);
    }

    int queueFamilyIndex = m_api.findQueue(VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT);
    SLANG_RHI_ASSERT(queueFamilyIndex >= 0);
    m_queueFamilyIndex = queueFamilyIndex;

#if SLANG_RHI_ENABLE_AFTERMATH
    VkDeviceDiagnosticsConfigCreateInfoNV aftermathInfo = {};

    if (desc.enableAftermath)
    {
        // Enable NV_device_diagnostic_checkpoints extension to be able to use Aftermath event markers.
        deviceExtensions.push_back(VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME);

        // Enable NV_device_diagnostics_config extension to configure Aftermath features.
        deviceExtensions.push_back(VK_NV_DEVICE_DIAGNOSTICS_CONFIG_EXTENSION_NAME);

        VkDeviceDiagnosticsConfigFlagsNV aftermathFlags = 0;
        if (is_set(desc.aftermathFlags, AftermathFlags::EnableMarkers))
            aftermathFlags |= VK_DEVICE_DIAGNOSTICS_CONFIG_ENABLE_AUTOMATIC_CHECKPOINTS_BIT_NV;
        if (is_set(desc.aftermathFlags, AftermathFlags::EnableResourceTracking))
            aftermathFlags |= VK_DEVICE_DIAGNOSTICS_CONFIG_ENABLE_RESOURCE_TRACKING_BIT_NV;
        if (is_set(desc.aftermathFlags, AftermathFlags::GenerateShaderDebugInfo))
            aftermathFlags |= VK_DEVICE_DIAGNOSTICS_CONFIG_ENABLE_SHADER_DEBUG_INFO_BIT_NV;
        if (is_set(desc.aftermathFlags, AftermathFlags::EnableShaderErrorReporting))
            aftermathFlags |= VK_DEVICE_DIAGNOSTICS_CONFIG_ENABLE_SHADER_ERROR_REPORTING_BIT_NV;

        aftermathInfo.sType = VK_STRUCTURE_TYPE_DEVICE_DIAGNOSTICS_CONFIG_CREATE_INFO_NV;
        aftermathInfo.flags = aftermathFlags;

        aftermathInfo.pNext = deviceCreateInfo.pNext;
        deviceCreateInfo.pNext = &aftermathInfo;

        m_aftermathCrashDumper = AftermathCrashDumper::getOrCreate();
    }
#else
    if (desc.enableAftermath)
    {
        printWarning("Aftermath requested but not enabled in build.\n");
    }
#endif

    // Create Vulkan device.
    if (!desc.existingDeviceHandles.handles[2])
    {
        float queuePriority = 0.0f;
        VkDeviceQueueCreateInfo queueCreateInfo = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queueCreateInfo.queueFamilyIndex = m_queueFamilyIndex;
        queueCreateInfo.queueCount = 1;
        queueCreateInfo.pQueuePriorities = &queuePriority;

        deviceCreateInfo.pQueueCreateInfos = &queueCreateInfo;

        // Add user-provided device extensions, skipping duplicates.
        if (extendedDesc && extendedDesc->deviceExtensionCount > 0)
        {
            std::set<std::string> existingExtensions(deviceExtensions.begin(), deviceExtensions.end());
            for (uint32_t i = 0; i < extendedDesc->deviceExtensionCount; ++i)
            {
                if (extendedDesc->deviceExtensions[i] &&
                    existingExtensions.find(extendedDesc->deviceExtensions[i]) == existingExtensions.end())
                {
                    deviceExtensions.push_back(extendedDesc->deviceExtensions[i]);
                    existingExtensions.insert(extendedDesc->deviceExtensions[i]);
                }
            }
        }

        deviceCreateInfo.enabledExtensionCount = uint32_t(deviceExtensions.size());
        deviceCreateInfo.ppEnabledExtensionNames = deviceExtensions.data();

        if (m_api.vkCreateDevice(m_api.m_physicalDevice, &deviceCreateInfo, nullptr, &m_device) != VK_SUCCESS)
            return SLANG_FAIL;
    }
    else
    {
        if (desc.existingDeviceHandles.handles[2].type != NativeHandleType::VkDevice)
        {
            return SLANG_FAIL;
        }
        m_device = (VkDevice)desc.existingDeviceHandles.handles[2].value;
    }
    if (!m_device)
    {
        return SLANG_FAIL;
    }
    m_api.initDerivedDeviceProperties();
    SLANG_RETURN_ON_FAIL(m_api.initDeviceProcs(m_device));

    if (m_calibratedTimestampSupport.available && m_api.vkGetCalibratedTimestampsKHR)
    {
        availableFeatures.push_back(Feature::TimestampCalibration);
    }
    else
    {
        m_calibratedTimestampSupport = {};
    }

    if (m_api.m_extendedFeatures.pipelineBinaryFeatures.pipelineBinaries && m_api.vkGetPipelineKeyKHR &&
        m_api.vkCreatePipelineBinariesKHR && m_api.vkGetPipelineBinaryDataKHR && m_api.vkDestroyPipelineBinaryKHR &&
        m_api.vkReleaseCapturedPipelineDataKHR)
    {
        availableFeatures.push_back(Feature::PipelineCache);
    }

#if SLANG_PROCESSOR_ARM_64
    // Ray tracing pipelines are currently broken on ARM64 lavapipe. Keep feature detection and device
    // creation unchanged, but do not advertise the affected features or shader capabilities.
    if (m_api.vkGetPhysicalDeviceProperties2 && (VK_MAKE_VERSION(majorVersion, minorVersion, 0) >= VK_API_VERSION_1_2 ||
                                                 extensionNames.count(VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME)))
    {
        VkPhysicalDeviceDriverProperties driverProps = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
        VkPhysicalDeviceProperties2 props = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        EXTEND_DESC_CHAIN(props, driverProps);
        m_api.vkGetPhysicalDeviceProperties2(m_api.m_physicalDevice, &props);
        if (driverProps.driverID == VK_DRIVER_ID_MESA_LLVMPIPE)
        {
            auto remove = [](auto& values, auto value)
            {
                values.erase(std::remove(values.begin(), values.end(), value), values.end());
            };

            for (Feature feature : {
                     Feature::AccelerationStructure,
                     Feature::AccelerationStructureSpheres,
                     Feature::AccelerationStructureLinearSweptSpheres,
                     Feature::RayTracing,
                     Feature::RayQuery,
                     Feature::ShaderExecutionReordering,
                     Feature::RayTracingMotionBlur,
                     Feature::RayTracingValidation,
                     Feature::ClusterAccelerationStructure,
                 })
            {
                remove(availableFeatures, feature);
            }

            for (Capability capability : {
                     Capability::SPV_KHR_ray_tracing,
                     Capability::SPV_KHR_ray_query,
                     Capability::SPV_KHR_ray_tracing_position_fetch,
                     Capability::SPV_NV_ray_tracing_motion_blur,
                     Capability::SPV_NV_shader_invocation_reorder,
                     Capability::SPV_NV_cluster_acceleration_structure,
                     Capability::SPV_NV_linear_swept_spheres,
                     Capability::spvRayTracingMotionBlurNV,
                     Capability::spvRayTracingKHR,
                     Capability::spvRayTracingPositionFetchKHR,
                     Capability::spvRayQueryKHR,
                     Capability::spvRayQueryPositionFetchKHR,
                     Capability::spvShaderInvocationReorderNV,
                     Capability::spirv_nv,
                     Capability::spvRayTracingClusterAccelerationStructureNV,
                     Capability::spvRayTracingLinearSweptSpheresGeometryNV,
                     Capability::spvRayTracingSpheresGeometryNV,
                 })
            {
                remove(availableCapabilities, capability);
            }
        }
    }
#endif

    return SLANG_OK;
}

/// Parameters of the sampler used for empty sampler bindings.
static VkSamplerCreateInfo getDefaultSamplerCreateInfo()
{
    VkSamplerCreateInfo samplerInfo = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    samplerInfo.magFilter = VK_FILTER_NEAREST;
    samplerInfo.minFilter = VK_FILTER_NEAREST;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    samplerInfo.anisotropyEnable = VK_FALSE;
    samplerInfo.maxAnisotropy = 1;
    samplerInfo.borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK;
    samplerInfo.unnormalizedCoordinates = VK_FALSE;
    samplerInfo.compareEnable = VK_FALSE;
    samplerInfo.compareOp = VK_COMPARE_OP_NEVER;
    samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    samplerInfo.minLod = 0.0f;
    samplerInfo.maxLod = 0.0f;
    return samplerInfo;
}

Result DeviceImpl::initialize(const DeviceDesc& desc, BackendImpl* backend)
{
    SLANG_RETURN_ON_FAIL(Device::initialize(desc));

    // During shutdown we need to know if existing device handles were used.
    m_existingDeviceHandles = desc.existingDeviceHandles;

    // Process chained descs
    const VulkanDeviceExtendedDesc* extendedDesc = nullptr;
    for (const ChainedStructHeader* header = static_cast<const ChainedStructHeader*>(desc.next); header;
         header = static_cast<const ChainedStructHeader*>(header->next))
    {
        switch (header->type)
        {
        case StructType::VulkanDeviceExtendedDesc:
            extendedDesc = reinterpret_cast<const VulkanDeviceExtendedDesc*>(header);
            break;
        default:
            break;
        }
    }

    // Initialize Vulkan API and loader.
    SLANG_RETURN_ON_FAIL(m_module.init());
    SLANG_RETURN_ON_FAIL(m_api.initGlobalProcs(m_module));
    descriptorSetAllocator.m_api = &m_api;

    // Initialize Vulkan instance.
    DebugLayerOptions debugLayerOptions = getRHI()->getDebugLayerOptions();
    Result instanceResult = initVulkanInstance(desc, extendedDesc, debugLayerOptions);
    // If instance creation failed due to missing debug layers,
    // disable debug layers and try again (if they were optional).
    if (SLANG_FAILED(instanceResult) && debugLayerOptions.isDebugLayersEnabled())
    {
        bool debugLayersRequired = debugLayerOptions.required;
        printMessage(
            debugLayersRequired ? DebugMessageType::Error : DebugMessageType::Warning,
            DebugMessageSource::Layer,
            "Debug layers requested but not available.\n"
        );
        if (debugLayersRequired)
            return SLANG_FAIL;
        debugLayerOptions = {};
        instanceResult = initVulkanInstance(desc, extendedDesc, debugLayerOptions);
    }
    if (SLANG_FAILED(instanceResult))
    {
        printError("Failed to create Vulkan instance.\n");
        return instanceResult;
    }

    // Initialize Vulkan device and query available features and capabilities.
    std::vector<Feature> availableFeatures;
    std::vector<Capability> availableCapabilities;
    SLANG_RETURN_ON_FAIL(initVulkanDevice(desc, extendedDesc, backend, availableFeatures, availableCapabilities));

    VkPhysicalDeviceIDProperties idProps = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
    VkPhysicalDeviceSubgroupProperties subgroupProps = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
    VkPhysicalDeviceSubgroupSizeControlProperties subgroupSizeControlProps = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_PROPERTIES
    };
    VkPhysicalDeviceProperties2 props = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    EXTEND_DESC_CHAIN(props, idProps);
    EXTEND_DESC_CHAIN(props, subgroupProps);
    if (m_hasSubgroupSizeControl)
    {
        EXTEND_DESC_CHAIN(props, subgroupSizeControlProps);
    }
    m_api.vkGetPhysicalDeviceProperties2(m_api.m_physicalDevice, &props);
    const VkPhysicalDeviceProperties& basicProps = props.properties;

    // Initialize device info.
    {
        m_info.deviceType = DeviceType::Vulkan;
        m_info.apiName = "Vulkan";

        // Query adapter name.
        m_adapterName = basicProps.deviceName;
        m_info.adapterName = m_adapterName.data();

        // Query adapeter LUID.
        m_info.adapterLUID = getAdapterLUID(idProps);

        // Query timestamp frequency.
        m_info.timestampFrequency = uint64_t(1e9 / basicProps.limits.timestampPeriod);

        // Query device limits.
        DeviceLimits limits = {};
        limits.maxBufferSize = 0x80000000ull; // Assume 2GB
        limits.maxTextureDimension1D = basicProps.limits.maxImageDimension1D;
        limits.maxTextureDimension2D = basicProps.limits.maxImageDimension2D;
        limits.maxTextureDimension3D = basicProps.limits.maxImageDimension3D;
        limits.maxTextureDimensionCube = basicProps.limits.maxImageDimensionCube;
        limits.maxTextureLayers = basicProps.limits.maxImageArrayLayers;

        limits.maxVertexInputElements = basicProps.limits.maxVertexInputAttributes;
        limits.maxVertexInputElementOffset = basicProps.limits.maxVertexInputAttributeOffset;
        limits.maxVertexStreams = basicProps.limits.maxVertexInputBindings;
        limits.maxVertexStreamStride = basicProps.limits.maxVertexInputBindingStride;

        limits.maxComputeThreadsPerGroup = basicProps.limits.maxComputeWorkGroupInvocations;
        limits.maxComputeThreadGroupSize[0] = basicProps.limits.maxComputeWorkGroupSize[0];
        limits.maxComputeThreadGroupSize[1] = basicProps.limits.maxComputeWorkGroupSize[1];
        limits.maxComputeThreadGroupSize[2] = basicProps.limits.maxComputeWorkGroupSize[2];
        limits.maxComputeDispatchThreadGroups[0] = basicProps.limits.maxComputeWorkGroupCount[0];
        limits.maxComputeDispatchThreadGroups[1] = basicProps.limits.maxComputeWorkGroupCount[1];
        limits.maxComputeDispatchThreadGroups[2] = basicProps.limits.maxComputeWorkGroupCount[2];

        limits.maxViewports = basicProps.limits.maxViewports;
        limits.maxViewportDimensions[0] = basicProps.limits.maxViewportDimensions[0];
        limits.maxViewportDimensions[1] = basicProps.limits.maxViewportDimensions[1];
        limits.maxFramebufferDimensions[0] = basicProps.limits.maxFramebufferWidth;
        limits.maxFramebufferDimensions[1] = basicProps.limits.maxFramebufferHeight;
        limits.maxFramebufferDimensions[2] = basicProps.limits.maxFramebufferLayers;

        limits.maxShaderVisibleSamplers = basicProps.limits.maxPerStageDescriptorSamplers;

        if (subgroupProps.subgroupSize > 0 && (subgroupProps.supportedOperations & kWaveOpsSubgroupFeatureMask))
        {
            if (m_hasSubgroupSizeControl && subgroupSizeControlProps.minSubgroupSize > 0 &&
                subgroupSizeControlProps.maxSubgroupSize >= subgroupSizeControlProps.minSubgroupSize)
            {
                limits.minWaveSize = subgroupSizeControlProps.minSubgroupSize;
                limits.maxWaveSize = subgroupSizeControlProps.maxSubgroupSize;
            }
            else
            {
                limits.minWaveSize = subgroupProps.subgroupSize;
                limits.maxWaveSize = subgroupProps.subgroupSize;
            }
        }

        m_info.limits = limits;
    }

    // Initialize features & capabilities.
    bool isSoftwareDevice = (basicProps.deviceType == VK_PHYSICAL_DEVICE_TYPE_OTHER) ||
                            (basicProps.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU);
    addFeature(isSoftwareDevice ? Feature::SoftwareDevice : Feature::HardwareDevice);
    addFeature(Feature::Surface);
    addFeature(Feature::ParameterBlock);
    addFeature(Feature::Rasterization);
    addFeature(Feature::CombinedTextureSampler);
    addFeature(Feature::TimestampQuery);
    addFeature(Feature::ResourceHeaps);
    addFeature(Feature::ResourceAliasing);
    if (m_descriptorHeapEnabled)
        addFeature(Feature::DescriptorHeap);
    for (auto feature : availableFeatures)
    {
        addFeature(feature);
    }

    addCapability(Capability::spirv);
    for (auto capability : availableCapabilities)
    {
        addCapability(capability);
    }

    // Derive approximate DX12 shader model.
    {
        Feature featureTable[] = {
            // SM 6.6
            Feature::SM_6_6,
            Feature::AtomicFloat,
            Feature::AtomicInt64,
            // SM 6.5
            Feature::SM_6_5,
            Feature::RayQuery,
            Feature::MeshShader,
            // SM 6.4
            Feature::SM_6_4,
            Feature::FragmentShadingRate,
            // TODO: Check VK_NV_shader_image_footprint?
            // Feature::SamplerFeedback,
            // SM 6.3
            Feature::SM_6_3,
            Feature::RayTracing,
            // SM 6.2
            Feature::SM_6_2,
            Feature::Half,
            // SM 6.1
            Feature::SM_6_1,
            Feature::Barycentrics,
            Feature::MultiView,
            // SM 6.0
            Feature::SM_6_0,
            Feature::Int64,
            Feature::WaveOps,
        };

        for (int i = SLANG_COUNT_OF(featureTable) - 1; i >= 0; --i)
        {
            Feature feature = featureTable[i];
            if (int(feature) >= int(Feature::SM_6_0) && int(feature) <= int(Feature::SM_6_10))
            {
                addFeature(feature);
            }
            else if (!hasFeature(feature))
            {
                break;
            }
        }
    }

    // Initialize format support table.
    for (size_t formatIndex = 0; formatIndex < size_t(Format::_Count); ++formatIndex)
    {
        Format format = Format(formatIndex);
        FormatSupport formatSupport = FormatSupport::None;

#define UPDATE_FLAGS(vkFlags, vkMask, formatSupportFlags)                                                              \
    formatSupport |= (vkFlags & vkMask) ? formatSupportFlags : FormatSupport::None;

        VkFormat vkFormat = getVkFormat(format);

        VkFormatProperties2 props2 = {VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2};
        m_api.vkGetPhysicalDeviceFormatProperties2(m_api.m_physicalDevice, vkFormat, &props2);

        VkFormatFeatureFlags bf = props2.formatProperties.bufferFeatures;
        VkFormatFeatureFlags ltf = props2.formatProperties.linearTilingFeatures;
        VkFormatFeatureFlags otf = props2.formatProperties.optimalTilingFeatures;

        UPDATE_FLAGS(ltf, VK_FORMAT_FEATURE_2_TRANSFER_SRC_BIT, FormatSupport::CopySource);
        UPDATE_FLAGS(ltf, VK_FORMAT_FEATURE_2_TRANSFER_DST_BIT, FormatSupport::CopyDestination);

        if (otf)
        {
            formatSupport |= FormatSupport::Texture;

            UPDATE_FLAGS(otf, VK_FORMAT_FEATURE_2_COLOR_ATTACHMENT_BIT, FormatSupport::RenderTarget);
            UPDATE_FLAGS(otf, VK_FORMAT_FEATURE_2_COLOR_ATTACHMENT_BLEND_BIT, FormatSupport::Blendable);
            UPDATE_FLAGS(otf, VK_FORMAT_FEATURE_2_DEPTH_STENCIL_ATTACHMENT_BIT, FormatSupport::DepthStencil);

            UPDATE_FLAGS(otf, VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_BIT, FormatSupport::ShaderLoad);
            UPDATE_FLAGS(otf, VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_FILTER_LINEAR_BIT, FormatSupport::ShaderSample);
            UPDATE_FLAGS(
                otf,
                VK_FORMAT_FEATURE_2_STORAGE_IMAGE_BIT,
                FormatSupport::ShaderUavLoad | FormatSupport::ShaderUavStore
            );
            UPDATE_FLAGS(otf, VK_FORMAT_FEATURE_2_STORAGE_IMAGE_ATOMIC_BIT, FormatSupport::ShaderAtomic);

            VkPhysicalDeviceImageFormatInfo2 imageInfo = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2};
            imageInfo.format = vkFormat;
            imageInfo.type = VK_IMAGE_TYPE_2D;
            imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
            imageInfo.flags = 0; // TODO: kinda needed, but unknown here

            imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            if (is_set(formatSupport, FormatSupport::Texture))
                imageInfo.usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
            if (is_set(formatSupport, FormatSupport::RenderTarget))
                imageInfo.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
            if (is_set(formatSupport, FormatSupport::DepthStencil))
                imageInfo.usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;

            VkImageFormatProperties2 imageProps = {VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
            if (m_api.vkGetPhysicalDeviceImageFormatProperties2(m_api.m_physicalDevice, &imageInfo, &imageProps) !=
                VK_SUCCESS)
            {
                m_formatSupport[formatIndex] = FormatSupport::None;
                continue;
            }

            if (imageProps.imageFormatProperties.sampleCounts > 1)
            {
                formatSupport |= FormatSupport::Multisampling;
                if (imageProps.imageFormatProperties.sampleCounts & VK_SAMPLE_COUNT_1_BIT)
                {
                    formatSupport |= FormatSupport::Resolvable;
                }
            }
        }
        if (bf)
        {
            formatSupport |= FormatSupport::Buffer;

            UPDATE_FLAGS(bf, VK_FORMAT_FEATURE_2_UNIFORM_TEXEL_BUFFER_BIT, FormatSupport::ShaderLoad);
            UPDATE_FLAGS(
                bf,
                VK_FORMAT_FEATURE_2_STORAGE_TEXEL_BUFFER_BIT,
                FormatSupport::ShaderUavLoad | FormatSupport::ShaderUavStore
            );
            UPDATE_FLAGS(bf, VK_FORMAT_FEATURE_2_STORAGE_TEXEL_BUFFER_ATOMIC_BIT, FormatSupport::ShaderAtomic);

            UPDATE_FLAGS(bf, VK_FORMAT_FEATURE_2_VERTEX_BUFFER_BIT, FormatSupport::VertexBuffer);
            if (format == Format::R32Uint || format == Format::R16Uint)
            {
                formatSupport |= FormatSupport::IndexBuffer;
            }
        }

#undef UPDATE_FLAGS

        m_formatSupport[formatIndex] = formatSupport;
    }

    // Initialize the memory allocator. VMA uses core functions up to the given version,
    // so it must not exceed the version the instance was created with.
    SLANG_RETURN_ON_FAIL(m_memoryAllocator.init(this, min(m_instanceApiVersion, basicProps.apiVersion)));

    // Initialize slang context.
    SLANG_RETURN_ON_FAIL(m_slangContext.initialize(
        desc.slang,
        SLANG_SPIRV,
        nullptr,
        getCapabilities(),
        std::array{slang::PreprocessorMacroDesc{"__VULKAN__", "1"}}
    ));

    // Create default sampler.
    {
        VkSamplerCreateInfo samplerInfo = getDefaultSamplerCreateInfo();
        SLANG_VK_RETURN_ON_FAIL_REPORT(m_api.vkCreateSampler(m_device, &samplerInfo, nullptr, &m_defaultSampler), this);
    }

    // Create descriptor heaps if VK_EXT_descriptor_heap was enabled.
    if (m_descriptorHeapEnabled)
    {
        VkPhysicalDeviceProperties2 heapProps = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        heapProps.pNext = &m_api.m_descriptorHeapProperties;
        m_api.m_descriptorHeapProperties.pNext = nullptr;
        m_api.vkGetPhysicalDeviceProperties2(m_api.m_physicalDevice, &heapProps);

        SLANG_RETURN_ON_FAIL(
            DescriptorHeapManager::create(
                this,
                extendedDesc ? extendedDesc->descriptorHeapResourceSlotCount : 0,
                extendedDesc ? extendedDesc->descriptorHeapSamplerSlotCount : 0,
                getDefaultSamplerCreateInfo(),
                m_descriptorHeapManager.writeRef()
            )
        );
        DescriptorHeap* resourceHeap = m_descriptorHeapManager->getResourceHeap();
        DescriptorHeap* samplerHeap = m_descriptorHeapManager->getSamplerHeap();
        printInfo(
            "Descriptor heaps enabled: %u resource slots of %u bytes, %u sampler slots of %u bytes.\n",
            resourceHeap->getSlotCount(),
            resourceHeap->getSlotSize(),
            samplerHeap->getSlotCount(),
            samplerHeap->getSlotSize()
        );
    }

    // Create bindless descriptor set if needed.
    if (hasFeature(Feature::Bindless))
    {
        m_bindlessDescriptorSet = new BindlessDescriptorSet(this, desc.bindless);
        SLANG_RETURN_ON_FAIL(m_bindlessDescriptorSet->initialize());
    }

    {
        VkQueue queue;
        m_api.vkGetDeviceQueue(m_device, m_queueFamilyIndex, 0, &queue);
        SLANG_RETURN_ON_FAIL(m_deviceQueue.init(m_api, queue, m_queueFamilyIndex));
    }

    m_queue = new CommandQueueImpl(this, QueueType::Graphics);
    m_queue->init(m_deviceQueue.getQueue(), m_queueFamilyIndex);

    SLANG_RETURN_ON_FAIL(checkRequiredFeatures(desc));

    return SLANG_OK;
}

void DeviceImpl::waitForGpu()
{
    m_deviceQueue.flushAndWait();
}

Result DeviceImpl::getQueue(QueueType type, ICommandQueue** outQueue)
{
    if (type != QueueType::Graphics)
    {
        return SLANG_E_INVALID_ARG;
    }
    returnComPtrCopy(outQueue, m_queue);
    return SLANG_OK;
}

Result DeviceImpl::readBuffer(IBuffer* buffer, Offset offset, Size size, void* outData)
{
    BufferImpl* bufferImpl = checked_cast<BufferImpl*>(buffer);
    if (offset + size > bufferImpl->m_desc.size)
    {
        return SLANG_FAIL;
    }

    // Create a staging buffer (ReadBack memory prefers cached memory, as the CPU reads from it).
    VkBuffer staging = VK_NULL_HANDLE;
    VmaAllocation stagingAllocation = VK_NULL_HANDLE;
    AllocationDesc stagingAllocationDesc;
    stagingAllocationDesc.memoryType = MemoryType::ReadBack;
    SLANG_RETURN_ON_FAIL(allocateVkBuffer(
        this,
        size,
        VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        stagingAllocationDesc,
        &staging,
        &stagingAllocation
    ));
    SLANG_RHI_DEFERRED({ m_memoryAllocator.destroyBuffer(staging, stagingAllocation); });

    // Copy from real buffer to staging buffer
    VkCommandBuffer commandBuffer = m_deviceQueue.getCommandBuffer();

    VkBufferMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    barrier.srcAccessMask = calcAccessFlags(bufferImpl->m_desc.defaultState);
    barrier.dstAccessMask = calcAccessFlags(ResourceState::CopySource);
    barrier.buffer = bufferImpl->m_buffer;
    barrier.offset = 0;
    barrier.size = bufferImpl->m_desc.size;

    VkPipelineStageFlags srcStageFlags =
        calcPipelineStageFlags(m_api.m_supportedShaderStageFlags, bufferImpl->m_desc.defaultState, true);
    VkPipelineStageFlags dstStageFlags =
        calcPipelineStageFlags(m_api.m_supportedShaderStageFlags, ResourceState::CopySource, false);

    m_api.vkCmdPipelineBarrier(
        commandBuffer,
        srcStageFlags,
        dstStageFlags,
        VkDependencyFlags(0),
        0,
        nullptr,
        1,
        &barrier,
        0,
        nullptr
    );

    VkBufferCopy copyInfo = {};
    copyInfo.size = size;
    copyInfo.srcOffset = offset;
    m_api.vkCmdCopyBuffer(commandBuffer, bufferImpl->m_buffer, staging, 1, &copyInfo);

    std::swap(barrier.srcAccessMask, barrier.dstAccessMask);
    std::swap(srcStageFlags, dstStageFlags);

    m_api.vkCmdPipelineBarrier(
        commandBuffer,
        srcStageFlags,
        dstStageFlags,
        VkDependencyFlags(0),
        0,
        nullptr,
        1,
        &barrier,
        0,
        nullptr
    );

    m_deviceQueue.flushAndWait();

    // Write out the data from the buffer
    std::memcpy(outData, m_memoryAllocator.getAllocationInfo(stagingAllocation).pMappedData, size);

    return SLANG_OK;
}

Result DeviceImpl::getAccelerationStructureSizes(
    const AccelerationStructureBuildDesc& desc,
    AccelerationStructureSizes* outSizes
)
{
    if (!m_api.vkGetAccelerationStructureBuildSizesKHR)
    {
        return SLANG_E_NOT_AVAILABLE;
    }
    VkAccelerationStructureBuildSizesInfoKHR sizeInfo = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    AccelerationStructureBuildDescConverter converter;
    SLANG_RETURN_ON_FAIL(converter.convert(desc, m_debugCallback));
    m_api.vkGetAccelerationStructureBuildSizesKHR(
        m_api.m_device,
        VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
        &converter.buildInfo,
        converter.primitiveCounts.data(),
        &sizeInfo
    );
    outSizes->accelerationStructureSize = sizeInfo.accelerationStructureSize;
    outSizes->scratchSize = sizeInfo.buildScratchSize;
    outSizes->updateScratchSize = sizeInfo.updateScratchSize;
    return SLANG_OK;
}

Result DeviceImpl::getMicromapSizes(const MicromapBuildDesc& desc, MicromapSizes* outSizes)
{
    if (!m_api.vkGetMicromapBuildSizesEXT)
        return SLANG_E_NOT_AVAILABLE;
    MicromapBuildDescConverter converter;
    SLANG_RETURN_ON_FAIL(converter.convert(desc));
    VkMicromapBuildSizesInfoEXT info = {VK_STRUCTURE_TYPE_MICROMAP_BUILD_SIZES_INFO_EXT};
    m_api.vkGetMicromapBuildSizesEXT(
        m_device,
        VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
        &converter.buildInfo,
        &info
    );
    outSizes->micromapSize = info.micromapSize;
    outSizes->scratchSize = info.buildScratchSize;
    return SLANG_OK;
}

Result DeviceImpl::getClusterOperationSizes(const ClusterOperationParams& params, ClusterOperationSizes* outSizes)
{
    if (!m_api.vkGetClusterAccelerationStructureBuildSizesNV)
    {
        return SLANG_E_NOT_AVAILABLE;
    }

    VkClusterAccelerationStructureClustersBottomLevelInputNV bottomLevelInput;
    VkClusterAccelerationStructureTriangleClusterInputNV triangleClusterInput;
    VkClusterAccelerationStructureMoveObjectsInputNV moveObjectsInput;
    VkClusterAccelerationStructureInputInfoNV info =
        translateClusterOperationParams(params, bottomLevelInput, triangleClusterInput, moveObjectsInput);
    VkAccelerationStructureBuildSizesInfoKHR sizeInfo = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    m_api.vkGetClusterAccelerationStructureBuildSizesNV(m_device, &info, &sizeInfo);

    outSizes->resultSize = sizeInfo.accelerationStructureSize;
    outSizes->scratchSize = sizeInfo.buildScratchSize;

    return SLANG_OK;
}

Result DeviceImpl::createAccelerationStructure(
    const AccelerationStructureDesc& desc,
    IAccelerationStructure** outAccelerationStructure
)
{
    if (!m_api.vkCreateAccelerationStructureKHR)
    {
        return SLANG_E_NOT_AVAILABLE;
    }
    RefPtr<AccelerationStructureImpl> result = new AccelerationStructureImpl(this, desc);
    BufferDesc bufferDesc = {};
    bufferDesc.size = desc.size;
    bufferDesc.memoryType = MemoryType::DeviceLocal;
    bufferDesc.usage = BufferUsage::AccelerationStructure;
    bufferDesc.defaultState = ResourceState::AccelerationStructureRead;
    RefPtr<BufferImpl> buffer;
    SLANG_RETURN_ON_FAIL(createBuffer(bufferDesc, nullptr, (IBuffer**)buffer.writeRef()));
    result->m_buffer = buffer;
    VkAccelerationStructureCreateInfoKHR createInfo = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    VkAccelerationStructureMotionInfoNV motionInfo = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_MOTION_INFO_NV};
    createInfo.buffer = result->m_buffer->m_buffer;
    createInfo.offset = 0;
    createInfo.size = desc.size;
    createInfo.type = translateAccelerationStructureKind(desc.kind);
    if (is_set(desc.flags, AccelerationStructureBuildFlags::CreateMotion))
    {
        createInfo.createFlags |= VK_ACCELERATION_STRUCTURE_CREATE_MOTION_BIT_NV;
        if (desc.motionInfo.enabled)
        {
            if (desc.motionInfo.maxInstances == 0)
            {
                return SLANG_E_INVALID_ARG;
            }

            motionInfo.pNext = nullptr;
            motionInfo.maxInstances = desc.motionInfo.maxInstances;

            // VK reserved this field but it isn't used yet.
            motionInfo.flags = 0;

            createInfo.pNext = &motionInfo;
        }
    }
    SLANG_VK_RETURN_ON_FAIL_REPORT(
        m_api.vkCreateAccelerationStructureKHR(m_api.m_device, &createInfo, nullptr, &result->m_vkHandle),
        this
    );
    returnComPtr(outAccelerationStructure, result);
    return SLANG_OK;
}

Result DeviceImpl::createMicromap(const MicromapDesc& desc, IMicromap** outMicromap)
{
    if (!m_api.vkCreateMicromapEXT)
        return SLANG_E_NOT_AVAILABLE;
    RefPtr<MicromapImpl> result = new MicromapImpl(this, desc);
    BufferDesc bufferDesc = {};
    bufferDesc.size = desc.size;
    bufferDesc.memoryType = MemoryType::DeviceLocal;
    bufferDesc.usage = BufferUsage::MicromapStorage;
    bufferDesc.defaultState = ResourceState::MicromapRead;
    RefPtr<BufferImpl> buffer;
    SLANG_RETURN_ON_FAIL(createBuffer(bufferDesc, nullptr, (IBuffer**)buffer.writeRef()));
    result->m_buffer = buffer;
    VkMicromapCreateInfoEXT createInfo = {VK_STRUCTURE_TYPE_MICROMAP_CREATE_INFO_EXT};
    createInfo.buffer = result->m_buffer->m_buffer;
    createInfo.size = desc.size;
    createInfo.type = VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT;
    SLANG_VK_RETURN_ON_FAIL(m_api.vkCreateMicromapEXT(m_device, &createInfo, nullptr, &result->m_vkHandle));
    returnComPtr(outMicromap, result);
    return SLANG_OK;
}

uint32_t DeviceImpl::getQueueFamilyIndex(QueueType queueType)
{
    switch (queueType)
    {
    case QueueType::Graphics:
    default:
        return m_queueFamilyIndex;
    }
}

void DeviceImpl::_labelObject(uint64_t object, VkObjectType objectType, const char* label)
{
    if (label && m_api.vkSetDebugUtilsObjectNameEXT)
    {
        VkDebugUtilsObjectNameInfoEXT nameInfo = {VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT};
        nameInfo.objectHandle = object;
        nameInfo.objectType = objectType;
        nameInfo.pObjectName = label;
        m_api.vkSetDebugUtilsObjectNameEXT(m_api.m_device, &nameInfo);
    }
}

Result DeviceImpl::createResourceHeap(const ResourceHeapDesc& desc, IResourceHeap** outHeap)
{
    SLANG_RETURN_ON_FAIL(validateResourceHeapDesc(this, desc));
    RefPtr<ResourceHeapImpl> heap = new ResourceHeapImpl(this, desc);
    SLANG_RETURN_ON_FAIL(heap->init());
    returnComPtr(outHeap, heap);
    return SLANG_OK;
}

Result DeviceImpl::getBufferMemoryRequirements(const BufferDesc& desc_, ResourceMemoryRequirements* outRequirements)
{
    resetResourceMemoryRequirements(outRequirements);
    BufferDesc desc = fixupBufferDesc(desc_);
    VkBufferUsageFlags usage = getBufferUsageFlags(m_api, desc);
    VkBuffer buffer = VK_NULL_HANDLE;
    SLANG_RETURN_ON_FAIL(createVkBuffer(m_api, desc.size, usage, &buffer));
    VkMemoryRequirements reqs = {};
    VkMemoryDedicatedRequirements dedicatedReqs = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
    if (m_api.vkGetBufferMemoryRequirements2)
    {
        VkBufferMemoryRequirementsInfo2 info = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2};
        info.buffer = buffer;
        VkMemoryRequirements2 reqs2 = {VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
        reqs2.pNext = &dedicatedReqs;
        m_api.vkGetBufferMemoryRequirements2(m_device, &info, &reqs2);
        reqs = reqs2.memoryRequirements;
    }
    else
    {
        m_api.vkGetBufferMemoryRequirements(m_device, buffer, &reqs);
    }
    m_api.vkDestroyBuffer(m_device, buffer, nullptr);

    const Size granularity = max<Size>(m_api.m_deviceProperties.limits.bufferImageGranularity, 1);
    outRequirements->size = math::calcAligned((Size)reqs.size, granularity);
    outRequirements->alignment =
        (Size)max<VkDeviceSize>({reqs.alignment, granularity, getBufferDeviceAddressAlignment(m_api, usage)});
    outRequirements->heapAlignment = 1;
    outRequirements->memoryType = desc.memoryType;
    outRequirements->usage = getResourceHeapUsage(desc);
    if (is_set(desc.usage, BufferUsage::Shared) || dedicatedReqs.requiresDedicatedAllocation)
        outRequirements->flags |= ResourceMemoryRequirementFlags::RequiresDedicatedAllocation;
    if (dedicatedReqs.prefersDedicatedAllocation)
        outRequirements->flags |= ResourceMemoryRequirementFlags::PrefersDedicatedAllocation;
    setResourceHeapCompatibility(*outRequirements, this, reqs.memoryTypeBits);
    return SLANG_OK;
}

Result DeviceImpl::checkTexturePlacementSupported(const TextureDesc& desc)
{
    if (desc.memoryType != MemoryType::DeviceLocal)
        return SLANG_E_NOT_AVAILABLE;
    if (desc.type == TextureType::Texture3D && is_set(desc.usage, TextureUsage::RenderTarget) &&
        !m_supportsImageView2DOn3DImage)
        return SLANG_E_NOT_AVAILABLE;
    return SLANG_OK;
}

Result DeviceImpl::getTextureMemoryRequirements(const TextureDesc& desc_, ResourceMemoryRequirements* outRequirements)
{
    resetResourceMemoryRequirements(outRequirements);
    TextureDesc desc = fixupTextureDesc(desc_);
    SLANG_RETURN_ON_FAIL(checkTexturePlacementSupported(desc));
    VkImageCreateInfo imageInfo = {};
    SLANG_RETURN_ON_FAIL(getVkImageCreateInfo(desc, true, &imageInfo));

    VkExternalMemoryImageCreateInfo externalMemoryImageCreateInfo = {
        VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO
    };
    if (is_set(desc.usage, TextureUsage::Shared))
    {
        externalMemoryImageCreateInfo.handleTypes = kSharedMemoryHandleType;
        imageInfo.pNext = &externalMemoryImageCreateInfo;
    }

    VkImage image = VK_NULL_HANDLE;
    SLANG_VK_RETURN_ON_FAIL_REPORT(m_api.vkCreateImage(m_device, &imageInfo, nullptr, &image), this);
    VkMemoryRequirements reqs = {};
    VkMemoryDedicatedRequirements dedicatedReqs = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
    if (m_api.vkGetImageMemoryRequirements2)
    {
        VkImageMemoryRequirementsInfo2 info = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2};
        info.image = image;
        VkMemoryRequirements2 reqs2 = {VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
        reqs2.pNext = &dedicatedReqs;
        m_api.vkGetImageMemoryRequirements2(m_device, &info, &reqs2);
        reqs = reqs2.memoryRequirements;
    }
    else
    {
        m_api.vkGetImageMemoryRequirements(m_device, image, &reqs);
    }
    m_api.vkDestroyImage(m_device, image, nullptr);

    const Size granularity = max<Size>(m_api.m_deviceProperties.limits.bufferImageGranularity, 1);
    outRequirements->size = math::calcAligned((Size)reqs.size, granularity);
    outRequirements->alignment = max<Size>((Size)reqs.alignment, granularity);
    outRequirements->heapAlignment = 1;
    outRequirements->memoryType = desc.memoryType;
    outRequirements->usage = getResourceHeapUsage(desc);
    if (is_set(desc.usage, TextureUsage::Shared) || dedicatedReqs.requiresDedicatedAllocation)
        outRequirements->flags |= ResourceMemoryRequirementFlags::RequiresDedicatedAllocation;
    if (dedicatedReqs.prefersDedicatedAllocation)
        outRequirements->flags |= ResourceMemoryRequirementFlags::PrefersDedicatedAllocation;
    setResourceHeapCompatibility(*outRequirements, this, reqs.memoryTypeBits);
    return SLANG_OK;
}

Result DeviceImpl::getTextureAllocationInfo(const TextureDesc& desc_, Size* outSize, Size* outAlignment)
{
    TextureDesc desc = fixupTextureDesc(desc_);

    VkImageCreateInfo imageInfo = {};
    SLANG_RETURN_ON_FAIL(getVkImageCreateInfo(desc, false, &imageInfo));

    VkImage image;
    SLANG_VK_RETURN_ON_FAIL_REPORT(m_api.vkCreateImage(m_device, &imageInfo, nullptr, &image), this);

    VkMemoryRequirements memRequirements;
    m_api.vkGetImageMemoryRequirements(m_device, image, &memRequirements);

    *outSize = (Size)memRequirements.size;
    *outAlignment = (Size)memRequirements.alignment;

    m_api.vkDestroyImage(m_device, image, nullptr);
    return SLANG_OK;
}

Result DeviceImpl::getTextureRowAlignment(Format format, Size* outAlignment)
{
    Size blockSize = getFormatInfo(format).blockSizeInBytes;
    if (blockSize == 0)
        blockSize = 1;

    switch (format)
    {
    case Format::D16Unorm:
    case Format::D32Float:
    case Format::D32FloatS8Uint:
        *outAlignment = math::calcAligned(4, blockSize);
        break;
    default:
        // VkBufferImageCopy expresses bufferRowLength in texels, so the byte
        // row pitch must represent a whole number of format blocks.
        *outAlignment = blockSize;
        break;
    }
    return SLANG_OK;
}

Result DeviceImpl::getTextureBufferOffsetAlignment(Format format, Size* outAlignment)
{
    const FormatInfo& formatInfo = getFormatInfo(format);
    if (formatInfo.blockSizeInBytes == 0)
        return SLANG_E_INVALID_ARG;
    *outAlignment = formatInfo.kind == FormatKind::DepthStencil ? 4 : formatInfo.blockSizeInBytes;
    return SLANG_OK;
}

Result DeviceImpl::isCooperativeMatrixSupported(const CooperativeMatrixDesc& desc, bool* outSupported)
{
    if (!outSupported)
        return SLANG_E_INVALID_ARG;

    *outSupported = false;

    if (desc.m == 0 || desc.n == 0 || desc.k == 0)
        return SLANG_OK;

    if (!m_api.m_extendedFeatures.cooperativeMatrix1Features.cooperativeMatrix ||
        !m_api.vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR)
    {
        return SLANG_OK;
    }

    if (!m_cooperativeMatrixPropertiesInitialized)
    {
        m_cooperativeMatrixPropertiesInitialized = true;
        m_cooperativeMatrixFixedProperties.clear();
        m_cooperativeMatrixFlexibleProperties.clear();

        uint32_t count = 0;
        m_api.vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR(m_api.m_physicalDevice, &count, nullptr);
        if (count == 0)
            return SLANG_OK;

        std::vector<VkCooperativeMatrixPropertiesKHR> props(count);
        for (uint32_t i = 0; i < count; ++i)
        {
            props[i].sType = VK_STRUCTURE_TYPE_COOPERATIVE_MATRIX_PROPERTIES_KHR;
            props[i].pNext = nullptr;
        }

        m_api.vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR(m_api.m_physicalDevice, &count, props.data());

        for (uint32_t i = 0; i < count; ++i)
        {
            CooperativeMatrixComponentType aType;
            CooperativeMatrixComponentType bType;
            CooperativeMatrixComponentType cType;
            CooperativeMatrixComponentType resultType;
            CooperativeMatrixScope scope;
            if (!translateCooperativeMatrixComponentType(props[i].AType, aType) ||
                !translateCooperativeMatrixComponentType(props[i].BType, bType) ||
                !translateCooperativeMatrixComponentType(props[i].CType, cType) ||
                !translateCooperativeMatrixComponentType(props[i].ResultType, resultType) ||
                !translateCooperativeMatrixScope(props[i].scope, scope))
            {
                continue;
            }

            CooperativeMatrixDesc fixedProp = {};
            fixedProp.m = props[i].MSize;
            fixedProp.n = props[i].NSize;
            fixedProp.k = props[i].KSize;
            fixedProp.aType = aType;
            fixedProp.bType = bType;
            fixedProp.cType = cType;
            fixedProp.resultType = resultType;
            fixedProp.scope = scope;
            m_cooperativeMatrixFixedProperties.push_back(fixedProp);
        }

        if (m_api.m_extendedFeatures.cooperativeMatrix2Features.cooperativeMatrixFlexibleDimensions &&
            m_api.vkGetPhysicalDeviceCooperativeMatrixFlexibleDimensionsPropertiesNV)
        {
            uint32_t flexCount = 0;
            m_api.vkGetPhysicalDeviceCooperativeMatrixFlexibleDimensionsPropertiesNV(
                m_api.m_physicalDevice,
                &flexCount,
                nullptr
            );
            if (flexCount > 0)
            {
                std::vector<VkCooperativeMatrixFlexibleDimensionsPropertiesNV> flexProps(
                    flexCount,
                    {VK_STRUCTURE_TYPE_COOPERATIVE_MATRIX_FLEXIBLE_DIMENSIONS_PROPERTIES_NV}
                );
                m_api.vkGetPhysicalDeviceCooperativeMatrixFlexibleDimensionsPropertiesNV(
                    m_api.m_physicalDevice,
                    &flexCount,
                    flexProps.data()
                );
                for (uint32_t i = 0; i < flexCount; ++i)
                {
                    CooperativeMatrixComponentType aType;
                    CooperativeMatrixComponentType bType;
                    CooperativeMatrixComponentType cType;
                    CooperativeMatrixComponentType resultType;
                    CooperativeMatrixScope scope;
                    if (!translateCooperativeMatrixComponentType(flexProps[i].AType, aType) ||
                        !translateCooperativeMatrixComponentType(flexProps[i].BType, bType) ||
                        !translateCooperativeMatrixComponentType(flexProps[i].CType, cType) ||
                        !translateCooperativeMatrixComponentType(flexProps[i].ResultType, resultType) ||
                        !translateCooperativeMatrixScope(flexProps[i].scope, scope))
                    {
                        continue;
                    }

                    if (flexProps[i].MGranularity == 0 || flexProps[i].NGranularity == 0 ||
                        flexProps[i].KGranularity == 0)
                    {
                        continue;
                    }

                    SLANG_RHI_ASSERT(math::isPowerOf2(flexProps[i].MGranularity));
                    SLANG_RHI_ASSERT(math::isPowerOf2(flexProps[i].NGranularity));
                    SLANG_RHI_ASSERT(math::isPowerOf2(flexProps[i].KGranularity));

                    CooperativeMatrixFlexibleProperty flexProp = {};
                    flexProp.mGranularity = flexProps[i].MGranularity;
                    flexProp.nGranularity = flexProps[i].NGranularity;
                    flexProp.kGranularity = flexProps[i].KGranularity;
                    flexProp.aType = aType;
                    flexProp.bType = bType;
                    flexProp.cType = cType;
                    flexProp.resultType = resultType;
                    flexProp.scope = scope;
                    m_cooperativeMatrixFlexibleProperties.push_back(flexProp);
                }
            }
        }
    }

    for (const auto& prop : m_cooperativeMatrixFixedProperties)
    {
        if (prop.scope != desc.scope)
            continue;
        if (prop.aType != desc.aType || prop.bType != desc.bType || prop.cType != desc.cType ||
            prop.resultType != desc.resultType)
            continue;
        if (prop.m == desc.m && prop.n == desc.n && prop.k == desc.k)
        {
            *outSupported = true;
            return SLANG_OK;
        }
    }

    for (const auto& prop : m_cooperativeMatrixFlexibleProperties)
    {
        if (prop.scope != desc.scope)
            continue;
        if (prop.aType != desc.aType || prop.bType != desc.bType || prop.cType != desc.cType ||
            prop.resultType != desc.resultType)
            continue;
        if (prop.mGranularity == 0 || prop.nGranularity == 0 || prop.kGranularity == 0)
            continue;
        if (desc.m < prop.mGranularity || desc.n < prop.nGranularity || desc.k < prop.kGranularity)
            continue;
        if ((desc.m & (prop.mGranularity - 1)) != 0 || (desc.n & (prop.nGranularity - 1)) != 0 ||
            (desc.k & (prop.kGranularity - 1)) != 0)
            continue;
        *outSupported = true;
        return SLANG_OK;
    }

    return SLANG_OK;
}

Result DeviceImpl::getCooperativeVectorProperties(CooperativeVectorProperties* properties, uint32_t* propertiesCount)
{
    if (!m_api.m_extendedFeatures.cooperativeVectorFeatures.cooperativeVector ||
        !m_api.vkGetPhysicalDeviceCooperativeVectorPropertiesNV)
        return SLANG_E_NOT_AVAILABLE;

    if (m_cooperativeVectorProperties.empty())
    {
        uint32_t vkPropertyCount = 0;
        m_api.vkGetPhysicalDeviceCooperativeVectorPropertiesNV(m_api.m_physicalDevice, &vkPropertyCount, nullptr);
        std::vector<VkCooperativeVectorPropertiesNV> vkProperties(
            vkPropertyCount,
            {VK_STRUCTURE_TYPE_COOPERATIVE_VECTOR_PROPERTIES_NV}
        );
        SLANG_VK_RETURN_ON_FAIL_REPORT(
            m_api.vkGetPhysicalDeviceCooperativeVectorPropertiesNV(
                m_api.m_physicalDevice,
                &vkPropertyCount,
                vkProperties.data()
            ),
            this
        );
        for (const auto& vkProps : vkProperties)
        {
            CooperativeVectorProperties props;
            props.inputType = translateCooperativeVectorComponentType(vkProps.inputType);
            props.inputInterpretation = translateCooperativeVectorComponentType(vkProps.inputInterpretation);
            props.matrixInterpretation = translateCooperativeVectorComponentType(vkProps.matrixInterpretation);
            props.biasInterpretation = translateCooperativeVectorComponentType(vkProps.biasInterpretation);
            props.resultType = translateCooperativeVectorComponentType(vkProps.resultType);
            props.transpose = vkProps.transpose;
            m_cooperativeVectorProperties.push_back(props);
        }
    }

    return Device::getCooperativeVectorProperties(properties, propertiesCount);
}

Result DeviceImpl::getCooperativeVectorMatrixSize(
    uint32_t rowCount,
    uint32_t colCount,
    CooperativeVectorComponentType componentType,
    CooperativeVectorMatrixLayout layout,
    size_t rowColumnStride,
    size_t* outSize
)
{
    if (!m_api.m_extendedFeatures.cooperativeVectorFeatures.cooperativeVector ||
        !m_api.vkConvertCooperativeVectorMatrixNV)
        return SLANG_E_NOT_AVAILABLE;

    if (rowColumnStride == 0)
    {
        rowColumnStride = getTightRowColumnStride(rowCount, colCount, componentType, layout);
    }

    VkConvertCooperativeVectorMatrixInfoNV info = {VK_STRUCTURE_TYPE_CONVERT_COOPERATIVE_VECTOR_MATRIX_INFO_NV};
    info.pDstSize = outSize;
    info.srcComponentType = translateCooperativeVectorComponentType(componentType);
    info.dstComponentType = translateCooperativeVectorComponentType(componentType);
    info.numRows = rowCount;
    info.numColumns = colCount;
    info.srcLayout = translateCooperativeVectorMatrixLayout(layout);
    info.srcStride = rowColumnStride;
    info.dstLayout = translateCooperativeVectorMatrixLayout(layout);
    info.dstStride = rowColumnStride;
    SLANG_VK_RETURN_ON_FAIL_REPORT(m_api.vkConvertCooperativeVectorMatrixNV(m_api.m_device, &info), this);
    return SLANG_OK;
}

Result DeviceImpl::convertCooperativeVectorMatrix(
    void* dstBuffer,
    size_t dstBufferSize,
    const CooperativeVectorMatrixDesc* dstDescs,
    const void* srcBuffer,
    size_t srcBufferSize,
    const CooperativeVectorMatrixDesc* srcDescs,
    uint32_t matrixCount
)
{
    if (!m_api.m_extendedFeatures.cooperativeVectorFeatures.cooperativeVector ||
        !m_api.vkConvertCooperativeVectorMatrixNV)
        return SLANG_E_NOT_AVAILABLE;

    for (uint32_t i = 0; i < matrixCount; ++i)
    {
        const CooperativeVectorMatrixDesc& dstDesc = dstDescs[i];
        const CooperativeVectorMatrixDesc& srcDesc = srcDescs[i];
        VkConvertCooperativeVectorMatrixInfoNV info = {VK_STRUCTURE_TYPE_CONVERT_COOPERATIVE_VECTOR_MATRIX_INFO_NV};
        info.srcSize = srcDesc.size;
        info.srcData.hostAddress = (const uint8_t*)srcBuffer + srcDesc.offset;
        info.pDstSize = (size_t*)&dstDesc.size;
        info.dstData.hostAddress = (uint8_t*)dstBuffer + dstDesc.offset;
        info.srcComponentType = translateCooperativeVectorComponentType(srcDesc.componentType);
        info.dstComponentType = translateCooperativeVectorComponentType(dstDesc.componentType);
        info.numRows = srcDesc.rowCount;
        info.numColumns = srcDesc.colCount;
        info.srcLayout = translateCooperativeVectorMatrixLayout(srcDesc.layout);
        info.srcStride = srcDesc.rowColumnStride;
        info.dstLayout = translateCooperativeVectorMatrixLayout(dstDesc.layout);
        info.dstStride = dstDesc.rowColumnStride;
        SLANG_VK_RETURN_ON_FAIL_REPORT(m_api.vkConvertCooperativeVectorMatrixNV(m_api.m_device, &info), this);
    }
    return SLANG_OK;
}

Result DeviceImpl::createInputLayout(const InputLayoutDesc& desc, IInputLayout** outLayout)
{
    RefPtr<InputLayoutImpl> layout(new InputLayoutImpl);

    std::vector<VkVertexInputAttributeDescription>& dstAttributes = layout->m_attributeDescs;
    std::vector<VkVertexInputBindingDescription>& dstStreams = layout->m_streamDescs;

    dstAttributes.resize(desc.inputElementCount);
    dstStreams.resize(desc.vertexStreamCount);

    for (uint32_t i = 0; i < desc.vertexStreamCount; i++)
    {
        const VertexStreamDesc& srcStream = desc.vertexStreams[i];
        VkVertexInputBindingDescription& dstStream = dstStreams[i];
        dstStream.stride = srcStream.stride;
        dstStream.binding = i;
        dstStream.inputRate = (srcStream.slotClass == InputSlotClass::PerInstance) ? VK_VERTEX_INPUT_RATE_INSTANCE
                                                                                   : VK_VERTEX_INPUT_RATE_VERTEX;
    }

    for (uint32_t i = 0; i < desc.inputElementCount; ++i)
    {
        const InputElementDesc& srcDesc = desc.inputElements[i];
        VkVertexInputAttributeDescription& dstDesc = dstAttributes[i];

        dstDesc.location = i;
        dstDesc.binding = srcDesc.bufferSlotIndex;
        dstDesc.format = getVkFormat(srcDesc.format);
        if (dstDesc.format == VK_FORMAT_UNDEFINED)
        {
            return SLANG_FAIL;
        }
        dstDesc.offset = srcDesc.offset;
    }

    // Work out the overall size
    returnComPtr(outLayout, layout);
    return SLANG_OK;
}

Result DeviceImpl::createShaderProgram(
    const ShaderProgramDesc& desc,
    IShaderProgram** outProgram,
    ISlangBlob** outDiagnosticBlob
)
{
    RefPtr<ShaderProgramImpl> shaderProgram = new ShaderProgramImpl(this, desc);
    SLANG_RETURN_ON_FAIL(shaderProgram->init());
    SLANG_RETURN_ON_FAIL(
        RootShaderObjectLayoutImpl::create(
            this,
            shaderProgram->linkedProgram,
            shaderProgram->linkedProgram->getLayout(),
            shaderProgram->getSyntheticResourceBindingState(),
            shaderProgram->m_rootShaderObjectLayout.writeRef()
        )
    );
    returnComPtr(outProgram, shaderProgram);
    return SLANG_OK;
}

Result DeviceImpl::createShaderObjectLayout(
    slang::ISession* session,
    slang::TypeLayoutReflection* typeLayout,
    ShaderObjectLayout** outLayout
)
{
    RefPtr<ShaderObjectLayoutImpl> layout;
    SLANG_RETURN_ON_FAIL(ShaderObjectLayoutImpl::createForElementType(this, session, typeLayout, layout.writeRef()));
    returnRefPtr(outLayout, layout);
    return SLANG_OK;
}

Result DeviceImpl::createRootShaderObjectLayout(
    slang::IComponentType* program,
    slang::ProgramLayout* programLayout,
    ShaderObjectLayout** outLayout
)
{
    return SLANG_FAIL;
}

Result DeviceImpl::createShaderTable(const ShaderTableDesc& desc, IShaderTable** outShaderTable)
{
    RefPtr<ShaderTableImpl> result = new ShaderTableImpl(this, desc);
    returnComPtr(outShaderTable, result);
    return SLANG_OK;
}

Result DeviceImpl::waitForFences(
    uint32_t fenceCount,
    IFence** fences,
    const uint64_t* fenceValues,
    bool waitForAll,
    uint64_t timeout
)
{
    short_vector<VkSemaphore> semaphores;
    for (uint32_t i = 0; i < fenceCount; ++i)
    {
        auto fenceImpl = checked_cast<FenceImpl*>(fences[i]);
        semaphores.push_back(fenceImpl->m_semaphore);
    }
    VkSemaphoreWaitInfo waitInfo;
    waitInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
    waitInfo.pNext = NULL;
    waitInfo.flags = waitForAll ? 0 : VK_SEMAPHORE_WAIT_ANY_BIT;
    waitInfo.semaphoreCount = fenceCount;
    waitInfo.pSemaphores = semaphores.data();
    waitInfo.pValues = fenceValues;
    auto result = m_api.vkWaitSemaphores(m_api.m_device, &waitInfo, timeout);
    if (result == VK_TIMEOUT)
        return SLANG_E_TIME_OUT;
    if (result != VK_SUCCESS)
    {
        // Report the failure instead of dropping it silently, so that device loss (and any
        // shader-abort message it carries) is surfaced when a caller waits on timeline fences
        // after an aborting dispatch rather than via the command queue.
        reportVulkanError(result, "vkWaitSemaphores", SLANG_RHI_SOURCE_LOCATION(), this);
        return SLANG_FAIL;
    }
    return SLANG_OK;
}

} // namespace rhi::vk
