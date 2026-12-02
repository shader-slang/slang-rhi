// Phase 0 verification spike for VK_EXT_descriptor_heap (see docs/vulkan-descriptor-heap.md).
//
// Standalone raw-Vulkan program. Answers:
//   Q1/D3  HEAP_WITH_PUSH_INDEX with one mapping entry per binding (arrays, samplers, combined image samplers)
//   Q2     one uniform slot stride S = max(image, buffer descriptor size) shared by images and buffers
//   D4     push data overflow fallback via HEAP_WITH_INDIRECT_INDEX
//   Q4     does push data survive vkCmdBindPipeline?
//   Q3     heap memory placement: BAR (device-local + host-visible), system memory, device-local via staging copy
//   Q5     acceleration structures: mapped heap descriptor, and Slang's direct heap path (raw uint64 in the heap)
//   Q6     Slang -capability spvDescriptorHeapEXT mixed with set/binding parameters, uint2 handle layout
//
// Usage: spike.exe [--no-validation] [--shader-dir <dir>]

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

// ----------------------------------------------------------------------------
// Basics

static void fail(const char* fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    fprintf(stderr, "FATAL: ");
    vfprintf(stderr, fmt, args);
    fprintf(stderr, "\n");
    va_end(args);
    exit(1);
}

#define VK_CHECK(x)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        VkResult r_ = (x);                                                                                             \
        if (r_ != VK_SUCCESS)                                                                                          \
            fail("%s failed: %d (%s:%d)", #x, int(r_), __FILE__, __LINE__);                                            \
    }                                                                                                                  \
    while (0)

static uint64_t alignUp(uint64_t v, uint64_t a)
{
    return (v + a - 1) / a * a;
}

struct Results
{
    struct Entry
    {
        std::string name;
        bool pass;
        std::string detail;
    };
    std::vector<Entry> entries;
    void add(const std::string& name, bool pass, const std::string& detail = {})
    {
        entries.push_back({name, pass, detail});
        printf("[%s] %s%s%s\n", pass ? "PASS" : "FAIL", name.c_str(), detail.empty() ? "" : " - ", detail.c_str());
    }
};

static Results gResults;
static int gValidationErrors = 0;
static int gValidationWarnings = 0;

// ----------------------------------------------------------------------------
// Context

struct Context
{
    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    uint32_t queueFamily = 0;
    VkQueue queue = VK_NULL_HANDLE;
    VkCommandPool commandPool = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties props = {};
    VkPhysicalDeviceMemoryProperties memProps = {};
    VkPhysicalDeviceDescriptorHeapPropertiesEXT heapProps = {};
    VkPhysicalDeviceAccelerationStructurePropertiesKHR asProps = {};
    bool hasRayQuery = false;
    bool hasUntypedPointers = false;
    std::string shaderDir = "out";

    PFN_vkWriteSamplerDescriptorsEXT vkWriteSamplerDescriptorsEXT = nullptr;
    PFN_vkWriteResourceDescriptorsEXT vkWriteResourceDescriptorsEXT = nullptr;
    PFN_vkCmdBindSamplerHeapEXT vkCmdBindSamplerHeapEXT = nullptr;
    PFN_vkCmdBindResourceHeapEXT vkCmdBindResourceHeapEXT = nullptr;
    PFN_vkCmdPushDataEXT vkCmdPushDataEXT = nullptr;
    PFN_vkGetPhysicalDeviceDescriptorSizeEXT vkGetPhysicalDeviceDescriptorSizeEXT = nullptr;
    PFN_vkGetAccelerationStructureBuildSizesKHR vkGetAccelerationStructureBuildSizesKHR = nullptr;
    PFN_vkCreateAccelerationStructureKHR vkCreateAccelerationStructureKHR = nullptr;
    PFN_vkDestroyAccelerationStructureKHR vkDestroyAccelerationStructureKHR = nullptr;
    PFN_vkCmdBuildAccelerationStructuresKHR vkCmdBuildAccelerationStructuresKHR = nullptr;
    PFN_vkGetAccelerationStructureDeviceAddressKHR vkGetAccelerationStructureDeviceAddressKHR = nullptr;
};

static Context ctx;

static VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT,
    const VkDebugUtilsMessengerCallbackDataEXT* data,
    void*
)
{
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
    {
        gValidationErrors++;
        printf("  [VALIDATION ERROR] %s\n", data->pMessage);
    }
    else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)
    {
        gValidationWarnings++;
        printf("  [VALIDATION WARNING] %s\n", data->pMessage);
    }
    return VK_FALSE;
}

static bool hasDeviceExtension(VkPhysicalDevice pd, const char* name)
{
    uint32_t count = 0;
    vkEnumerateDeviceExtensionProperties(pd, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> exts(count);
    vkEnumerateDeviceExtensionProperties(pd, nullptr, &count, exts.data());
    for (auto& e : exts)
        if (strcmp(e.extensionName, name) == 0)
            return true;
    return false;
}

static void initContext(bool enableValidation)
{
    // Instance
    std::vector<const char*> layers;
    std::vector<const char*> instanceExts;
    if (enableValidation)
    {
        uint32_t count = 0;
        vkEnumerateInstanceLayerProperties(&count, nullptr);
        std::vector<VkLayerProperties> props(count);
        vkEnumerateInstanceLayerProperties(&count, props.data());
        bool found = false;
        for (auto& p : props)
            if (strcmp(p.layerName, "VK_LAYER_KHRONOS_validation") == 0)
                found = true;
        if (found)
        {
            layers.push_back("VK_LAYER_KHRONOS_validation");
            instanceExts.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        }
        else
        {
            printf("WARNING: validation layer not found, running without validation\n");
        }
    }

    VkApplicationInfo appInfo = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    appInfo.pApplicationName = "vk-descriptor-heap-spike";
    appInfo.apiVersion = VK_API_VERSION_1_4;

    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &appInfo;
    ici.enabledLayerCount = uint32_t(layers.size());
    ici.ppEnabledLayerNames = layers.data();
    ici.enabledExtensionCount = uint32_t(instanceExts.size());
    ici.ppEnabledExtensionNames = instanceExts.data();
    VK_CHECK(vkCreateInstance(&ici, nullptr, &ctx.instance));

    if (!layers.empty())
    {
        auto createMessenger =
            (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(ctx.instance, "vkCreateDebugUtilsMessengerEXT");
        VkDebugUtilsMessengerCreateInfoEXT mci = {VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        mci.messageSeverity =
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT;
        mci.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
        mci.pfnUserCallback = debugCallback;
        VK_CHECK(createMessenger(ctx.instance, &mci, nullptr, &ctx.messenger));
    }

    // Physical device: first one with the extension.
    uint32_t pdCount = 0;
    vkEnumeratePhysicalDevices(ctx.instance, &pdCount, nullptr);
    std::vector<VkPhysicalDevice> pds(pdCount);
    vkEnumeratePhysicalDevices(ctx.instance, &pdCount, pds.data());
    for (auto pd : pds)
    {
        if (hasDeviceExtension(pd, VK_EXT_DESCRIPTOR_HEAP_EXTENSION_NAME))
        {
            ctx.physicalDevice = pd;
            break;
        }
    }
    if (!ctx.physicalDevice)
        fail("no device supports %s", VK_EXT_DESCRIPTOR_HEAP_EXTENSION_NAME);

    ctx.hasRayQuery = hasDeviceExtension(ctx.physicalDevice, VK_KHR_RAY_QUERY_EXTENSION_NAME) &&
                      hasDeviceExtension(ctx.physicalDevice, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) &&
                      hasDeviceExtension(ctx.physicalDevice, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
    ctx.hasUntypedPointers = hasDeviceExtension(ctx.physicalDevice, VK_KHR_SHADER_UNTYPED_POINTERS_EXTENSION_NAME);

    ctx.asProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
    ctx.heapProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_HEAP_PROPERTIES_EXT;
    ctx.heapProps.pNext = ctx.hasRayQuery ? &ctx.asProps : nullptr;
    VkPhysicalDeviceProperties2 props2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    props2.pNext = &ctx.heapProps;
    vkGetPhysicalDeviceProperties2(ctx.physicalDevice, &props2);
    ctx.props = props2.properties;
    vkGetPhysicalDeviceMemoryProperties(ctx.physicalDevice, &ctx.memProps);

    // Queue family with compute.
    uint32_t qfCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(ctx.physicalDevice, &qfCount, nullptr);
    std::vector<VkQueueFamilyProperties> qfs(qfCount);
    vkGetPhysicalDeviceQueueFamilyProperties(ctx.physicalDevice, &qfCount, qfs.data());
    ctx.queueFamily = UINT32_MAX;
    for (uint32_t i = 0; i < qfCount; i++)
        if ((qfs[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && (qfs[i].queueFlags & VK_QUEUE_COMPUTE_BIT))
        {
            ctx.queueFamily = i;
            break;
        }
    if (ctx.queueFamily == UINT32_MAX)
        fail("no graphics+compute queue");

    // Device
    std::vector<const char*> deviceExts = {VK_EXT_DESCRIPTOR_HEAP_EXTENSION_NAME};
    if (ctx.hasUntypedPointers)
        deviceExts.push_back(VK_KHR_SHADER_UNTYPED_POINTERS_EXTENSION_NAME);
    if (ctx.hasRayQuery)
    {
        deviceExts.push_back(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
        deviceExts.push_back(VK_KHR_RAY_QUERY_EXTENSION_NAME);
        deviceExts.push_back(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
    }

    VkPhysicalDeviceDescriptorHeapFeaturesEXT heapFeatures = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_HEAP_FEATURES_EXT
    };
    heapFeatures.descriptorHeap = VK_TRUE;

    VkPhysicalDeviceShaderUntypedPointersFeaturesKHR untypedFeatures = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_UNTYPED_POINTERS_FEATURES_KHR
    };
    untypedFeatures.shaderUntypedPointers = VK_TRUE;

    VkPhysicalDeviceAccelerationStructureFeaturesKHR asFeatures = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR
    };
    asFeatures.accelerationStructure = VK_TRUE;
    VkPhysicalDeviceRayQueryFeaturesKHR rqFeatures = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
    rqFeatures.rayQuery = VK_TRUE;

    VkPhysicalDeviceVulkan14Features v14 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES};
    v14.maintenance5 = VK_TRUE;
    VkPhysicalDeviceVulkan13Features v13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    v13.synchronization2 = VK_TRUE;
    VkPhysicalDeviceVulkan12Features v12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    v12.bufferDeviceAddress = VK_TRUE;
    v12.runtimeDescriptorArray = VK_TRUE;
    v12.shaderStorageBufferArrayNonUniformIndexing = VK_TRUE;
    v12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
    v12.hostQueryReset = VK_TRUE;
    VkPhysicalDeviceFeatures2 features2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    features2.features.shaderInt64 = VK_TRUE;

    // Chain: features2 -> v12 -> v13 -> v14 -> heap -> [untyped] -> [as -> rq]
    features2.pNext = &v12;
    v12.pNext = &v13;
    v13.pNext = &v14;
    v14.pNext = &heapFeatures;
    void** tail = &heapFeatures.pNext;
    if (ctx.hasUntypedPointers)
    {
        *tail = &untypedFeatures;
        tail = &untypedFeatures.pNext;
    }
    if (ctx.hasRayQuery)
    {
        *tail = &asFeatures;
        asFeatures.pNext = &rqFeatures;
        tail = &rqFeatures.pNext;
    }

    float priority = 1.0f;
    VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = ctx.queueFamily;
    qci.queueCount = 1;
    qci.pQueuePriorities = &priority;

    VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.pNext = &features2;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = uint32_t(deviceExts.size());
    dci.ppEnabledExtensionNames = deviceExts.data();
    VK_CHECK(vkCreateDevice(ctx.physicalDevice, &dci, nullptr, &ctx.device));
    vkGetDeviceQueue(ctx.device, ctx.queueFamily, 0, &ctx.queue);

    VkCommandPoolCreateInfo cpci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = ctx.queueFamily;
    VK_CHECK(vkCreateCommandPool(ctx.device, &cpci, nullptr, &ctx.commandPool));

#define LOAD_DEVICE_FN(name)                                                                                           \
    ctx.name = (PFN_##name)vkGetDeviceProcAddr(ctx.device, #name);                                                     \
    if (!ctx.name)                                                                                                     \
        fail("failed to load " #name);
    LOAD_DEVICE_FN(vkWriteSamplerDescriptorsEXT);
    LOAD_DEVICE_FN(vkWriteResourceDescriptorsEXT);
    LOAD_DEVICE_FN(vkCmdBindSamplerHeapEXT);
    LOAD_DEVICE_FN(vkCmdBindResourceHeapEXT);
    LOAD_DEVICE_FN(vkCmdPushDataEXT);
    if (ctx.hasRayQuery)
    {
        LOAD_DEVICE_FN(vkGetAccelerationStructureBuildSizesKHR);
        LOAD_DEVICE_FN(vkCreateAccelerationStructureKHR);
        LOAD_DEVICE_FN(vkDestroyAccelerationStructureKHR);
        LOAD_DEVICE_FN(vkCmdBuildAccelerationStructuresKHR);
        LOAD_DEVICE_FN(vkGetAccelerationStructureDeviceAddressKHR);
    }
#undef LOAD_DEVICE_FN
    ctx.vkGetPhysicalDeviceDescriptorSizeEXT = (PFN_vkGetPhysicalDeviceDescriptorSizeEXT)
        vkGetInstanceProcAddr(ctx.instance, "vkGetPhysicalDeviceDescriptorSizeEXT");
}

// ----------------------------------------------------------------------------
// Resources

static int findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags required, VkMemoryPropertyFlags forbidden = 0)
{
    for (uint32_t i = 0; i < ctx.memProps.memoryTypeCount; i++)
    {
        VkMemoryPropertyFlags f = ctx.memProps.memoryTypes[i].propertyFlags;
        if ((typeBits & (1u << i)) && (f & required) == required && (f & forbidden) == 0)
            return int(i);
    }
    return -1;
}

struct Buffer
{
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* mapped = nullptr;
    VkDeviceAddress address = 0;
    VkDeviceSize size = 0;
};

static bool createBuffer(
    Buffer& out,
    VkDeviceSize size,
    VkBufferUsageFlags usage,
    VkMemoryPropertyFlags required,
    VkMemoryPropertyFlags forbidden = 0
)
{
    out = {};
    out.size = size;
    usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = size;
    bci.usage = usage;
    VK_CHECK(vkCreateBuffer(ctx.device, &bci, nullptr, &out.buffer));

    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(ctx.device, out.buffer, &req);
    int type = findMemoryType(req.memoryTypeBits, required, forbidden);
    if (type < 0)
    {
        vkDestroyBuffer(ctx.device, out.buffer, nullptr);
        out = {};
        return false;
    }
    VkMemoryAllocateFlagsInfo flagsInfo = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
    flagsInfo.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.pNext = &flagsInfo;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = uint32_t(type);
    if (vkAllocateMemory(ctx.device, &mai, nullptr, &out.memory) != VK_SUCCESS)
    {
        vkDestroyBuffer(ctx.device, out.buffer, nullptr);
        out = {};
        return false;
    }
    VK_CHECK(vkBindBufferMemory(ctx.device, out.buffer, out.memory, 0));
    if (ctx.memProps.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
        VK_CHECK(vkMapMemory(ctx.device, out.memory, 0, VK_WHOLE_SIZE, 0, &out.mapped));
    VkBufferDeviceAddressInfo bdai = {VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
    bdai.buffer = out.buffer;
    out.address = vkGetBufferDeviceAddress(ctx.device, &bdai);
    return true;
}

static Buffer createHostBuffer(VkDeviceSize size, VkBufferUsageFlags usage)
{
    Buffer b;
    if (!createBuffer(b, size, usage, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
        fail("failed to create host buffer");
    memset(b.mapped, 0, size_t(size));
    return b;
}

static void destroyBuffer(Buffer& b)
{
    if (b.buffer)
        vkDestroyBuffer(ctx.device, b.buffer, nullptr);
    if (b.memory)
        vkFreeMemory(ctx.device, b.memory, nullptr);
    b = {};
}

static void oneShot(const std::function<void(VkCommandBuffer)>& record)
{
    VkCommandBufferAllocateInfo cbai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cbai.commandPool = ctx.commandPool;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1;
    VkCommandBuffer cb;
    VK_CHECK(vkAllocateCommandBuffers(ctx.device, &cbai, &cb));
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(cb, &bi));
    record(cb);
    VK_CHECK(vkEndCommandBuffer(cb));
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cb;
    VK_CHECK(vkQueueSubmit(ctx.queue, 1, &si, VK_NULL_HANDLE));
    VK_CHECK(vkQueueWaitIdle(ctx.queue));
    vkFreeCommandBuffers(ctx.device, ctx.commandPool, 1, &cb);
}

static void memoryBarrier(
    VkCommandBuffer cb,
    VkPipelineStageFlags2 srcStage,
    VkAccessFlags2 srcAccess,
    VkPipelineStageFlags2 dstStage,
    VkAccessFlags2 dstAccess
)
{
    VkMemoryBarrier2 mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    mb.srcStageMask = srcStage;
    mb.srcAccessMask = srcAccess;
    mb.dstStageMask = dstStage;
    mb.dstAccessMask = dstAccess;
    VkDependencyInfo di = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.memoryBarrierCount = 1;
    di.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cb, &di);
}

static void computeBarrier(VkCommandBuffer cb)
{
    memoryBarrier(
        cb,
        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        VK_ACCESS_2_SHADER_WRITE_BIT,
        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT
    );
}

struct Texture
{
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_R32G32B32A32_SFLOAT;
};

// 1x1 RGBA32F texture with all channels = value, left in SHADER_READ_ONLY_OPTIMAL.
static Texture createTexture(float value)
{
    Texture t;
    VkImageCreateInfo ici = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = t.format;
    ici.extent = {1, 1, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VK_CHECK(vkCreateImage(ctx.device, &ici, nullptr, &t.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx.device, t.image, &req);
    VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = uint32_t(findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT));
    VK_CHECK(vkAllocateMemory(ctx.device, &mai, nullptr, &t.memory));
    VK_CHECK(vkBindImageMemory(ctx.device, t.image, t.memory, 0));

    Buffer staging = createHostBuffer(16, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    float px[4] = {value, value, value, value};
    memcpy(staging.mapped, px, sizeof(px));
    oneShot(
        [&](VkCommandBuffer cb)
        {
            VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
            b.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
            b.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
            b.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
            b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = t.image;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            VkDependencyInfo di = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
            di.imageMemoryBarrierCount = 1;
            di.pImageMemoryBarriers = &b;
            vkCmdPipelineBarrier2(cb, &di);

            VkBufferImageCopy copy = {};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = {1, 1, 1};
            vkCmdCopyBufferToImage(cb, staging.buffer, t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

            b.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
            b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
            b.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
            b.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            vkCmdPipelineBarrier2(cb, &di);
        }
    );
    destroyBuffer(staging);
    return t;
}

static void destroyTexture(Texture& t)
{
    vkDestroyImage(ctx.device, t.image, nullptr);
    vkFreeMemory(ctx.device, t.memory, nullptr);
    t = {};
}

// ----------------------------------------------------------------------------
// Heaps

enum class HeapPlacement
{
    Bar,          // DEVICE_LOCAL | HOST_VISIBLE (written directly)
    SystemMemory, // HOST_VISIBLE, not DEVICE_LOCAL (written directly)
    DeviceStaged, // DEVICE_LOCAL, not HOST_VISIBLE (written via a CPU shadow + vkCmdCopyBuffer)
};

static const char* placementName(HeapPlacement p)
{
    switch (p)
    {
    case HeapPlacement::Bar:
        return "bar";
    case HeapPlacement::SystemMemory:
        return "sysmem";
    case HeapPlacement::DeviceStaged:
        return "devlocal-staged";
    }
    return "?";
}

struct Heap
{
    Buffer buffer;
    Buffer staging; // DeviceStaged only
    std::vector<uint8_t> shadow;
    uint64_t stride = 0;
    uint64_t slotCount = 0;
    uint64_t reservedOffset = 0;
    uint64_t reservedSize = 0;
    HeapPlacement placement = HeapPlacement::Bar;

    uint8_t* cpu(uint64_t byteOffset) { return shadow.data() + byteOffset; }
    uint8_t* slot(uint64_t index) { return cpu(index * stride); }
};

static bool createHeap(
    Heap& heap,
    uint64_t stride,
    uint64_t slotCount,
    uint64_t minReserved,
    uint64_t alignment,
    HeapPlacement placement
)
{
    heap = {};
    heap.stride = stride;
    heap.slotCount = slotCount;
    heap.placement = placement;
    // Reserved range at the end, so absolute slot indices are independent of the reserved size.
    heap.reservedOffset = alignUp(stride * slotCount, std::max<uint64_t>(alignment, 256));
    heap.reservedSize = minReserved;
    uint64_t size = heap.reservedOffset + heap.reservedSize;
    heap.shadow.assign(size_t(size), 0);

    VkBufferUsageFlags usage = VK_BUFFER_USAGE_DESCRIPTOR_HEAP_BIT_EXT;
    bool ok = false;
    switch (placement)
    {
    case HeapPlacement::Bar:
        ok = createBuffer(
            heap.buffer,
            size,
            usage,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
        );
        break;
    case HeapPlacement::SystemMemory:
        ok = createBuffer(
            heap.buffer,
            size,
            usage,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
        );
        break;
    case HeapPlacement::DeviceStaged:
        ok = createBuffer(
            heap.buffer,
            size,
            usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
        );
        if (ok)
            heap.staging = createHostBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        break;
    }
    if (!ok)
        return false;
    if (heap.buffer.address % alignment != 0)
        fail("heap address 0x%llx not aligned to %llu", (unsigned long long)heap.buffer.address, alignment);
    return true;
}

// Make the CPU shadow visible to the GPU. For DeviceStaged, records a copy + barrier into cb.
static void flushHeap(Heap& heap, VkCommandBuffer cb, VkAccessFlags2 heapReadAccess)
{
    // Only the application part; the reserved range is never touched.
    size_t appSize = size_t(heap.reservedOffset);
    if (heap.placement == HeapPlacement::DeviceStaged)
    {
        memcpy(heap.staging.mapped, heap.shadow.data(), appSize);
        VkBufferCopy region = {0, 0, appSize};
        vkCmdCopyBuffer(cb, heap.staging.buffer, heap.buffer.buffer, 1, &region);
        memoryBarrier(
            cb,
            VK_PIPELINE_STAGE_2_COPY_BIT,
            VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            heapReadAccess
        );
    }
    else
    {
        memcpy(heap.buffer.mapped, heap.shadow.data(), appSize);
    }
}

static void destroyHeap(Heap& heap)
{
    destroyBuffer(heap.buffer);
    destroyBuffer(heap.staging);
    heap = {};
}

static VkBindHeapInfoEXT heapBindInfo(const Heap& heap)
{
    VkBindHeapInfoEXT info = {VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT};
    info.heapRange.address = heap.buffer.address;
    info.heapRange.size = heap.buffer.size;
    info.reservedRangeOffset = heap.reservedOffset;
    info.reservedRangeSize = heap.reservedSize;
    return info;
}

struct Heaps
{
    Heap resource;
    Heap sampler;
    uint64_t S = 0;  // resource slot stride
    uint64_t SS = 0; // sampler slot stride
};

static bool createHeaps(
    Heaps& heaps,
    HeapPlacement placement,
    uint64_t resourceSlots = 4096,
    uint64_t samplerSlots = 64
)
{
    auto& hp = ctx.heapProps;
    heaps.S = std::max(hp.imageDescriptorSize, hp.bufferDescriptorSize);
    heaps.SS = hp.samplerDescriptorSize;
    if (!createHeap(
            heaps.resource,
            heaps.S,
            resourceSlots,
            hp.minResourceHeapReservedRange,
            hp.resourceHeapAlignment,
            placement
        ))
        return false;
    if (!createHeap(
            heaps.sampler,
            heaps.SS,
            samplerSlots,
            hp.minSamplerHeapReservedRange,
            hp.samplerHeapAlignment,
            placement
        ))
    {
        destroyHeap(heaps.resource);
        return false;
    }
    return true;
}

static void destroyHeaps(Heaps& heaps)
{
    destroyHeap(heaps.resource);
    destroyHeap(heaps.sampler);
}

static void flushHeaps(Heaps& heaps, VkCommandBuffer cb)
{
    flushHeap(heaps.resource, cb, VK_ACCESS_2_RESOURCE_HEAP_READ_BIT_EXT);
    flushHeap(heaps.sampler, cb, VK_ACCESS_2_SAMPLER_HEAP_READ_BIT_EXT);
}

static void bindHeaps(Heaps& heaps, VkCommandBuffer cb)
{
    VkBindHeapInfoEXT r = heapBindInfo(heaps.resource);
    VkBindHeapInfoEXT s = heapBindInfo(heaps.sampler);
    ctx.vkCmdBindResourceHeapEXT(cb, &r);
    ctx.vkCmdBindSamplerHeapEXT(cb, &s);
}

// Descriptor writers (write into the CPU shadow).

static void writeBufferDescriptor(
    Heaps& heaps,
    uint64_t slot,
    VkDescriptorType type,
    VkDeviceAddress addr,
    VkDeviceSize size
)
{
    VkDeviceAddressRangeEXT range = {addr, size};
    VkResourceDescriptorInfoEXT info = {VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT};
    info.type = type;
    info.data.pAddressRange = &range;
    VkHostAddressRangeEXT dst = {heaps.resource.slot(slot), size_t(heaps.S)};
    VK_CHECK(ctx.vkWriteResourceDescriptorsEXT(ctx.device, 1, &info, &dst));
}

static void writeImageDescriptor(Heaps& heaps, uint64_t slot, const Texture& tex)
{
    VkImageViewCreateInfo view = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = tex.image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = tex.format;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageDescriptorInfoEXT img = {VK_STRUCTURE_TYPE_IMAGE_DESCRIPTOR_INFO_EXT};
    img.pView = &view;
    img.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkResourceDescriptorInfoEXT info = {VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT};
    info.type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    info.data.pImage = &img;
    VkHostAddressRangeEXT dst = {heaps.resource.slot(slot), size_t(heaps.S)};
    VK_CHECK(ctx.vkWriteResourceDescriptorsEXT(ctx.device, 1, &info, &dst));
}

static void writeSamplerDescriptor(Heaps& heaps, uint64_t slot)
{
    VkSamplerCreateInfo sci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = VK_FILTER_NEAREST;
    sci.minFilter = VK_FILTER_NEAREST;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.maxLod = VK_LOD_CLAMP_NONE;
    VkHostAddressRangeEXT dst = {heaps.sampler.slot(slot), size_t(heaps.SS)};
    VK_CHECK(ctx.vkWriteSamplerDescriptorsEXT(ctx.device, 1, &sci, &dst));
}

// ----------------------------------------------------------------------------
// Pipelines

static std::vector<uint32_t> loadSpirv(const char* name)
{
    std::string path = ctx.shaderDir + "/" + name;
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f)
        fail("cannot open %s", path.c_str());
    size_t size = size_t(f.tellg());
    std::vector<uint32_t> code(size / 4);
    f.seekg(0);
    f.read(reinterpret_cast<char*>(code.data()), std::streamsize(size));
    return code;
}

static VkPipeline createHeapComputePipeline(
    const char* spirvName,
    const std::vector<VkDescriptorSetAndBindingMappingEXT>& mappings
)
{
    std::vector<uint32_t> code = loadSpirv(spirvName);
    VkShaderModuleCreateInfo smci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smci.codeSize = code.size() * 4;
    smci.pCode = code.data();
    VkShaderModule module;
    VK_CHECK(vkCreateShaderModule(ctx.device, &smci, nullptr, &module));

    VkShaderDescriptorSetAndBindingMappingInfoEXT mappingInfo = {
        VK_STRUCTURE_TYPE_SHADER_DESCRIPTOR_SET_AND_BINDING_MAPPING_INFO_EXT
    };
    mappingInfo.mappingCount = uint32_t(mappings.size());
    mappingInfo.pMappings = mappings.data();

    VkPipelineCreateFlags2CreateInfo flags2 = {VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO};
    flags2.flags = VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT;

    VkComputePipelineCreateInfo cpci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cpci.pNext = &flags2;
    cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpci.stage.pNext = &mappingInfo;
    cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpci.stage.module = module;
    cpci.stage.pName = "main";
    cpci.layout = VK_NULL_HANDLE;
    VkPipeline pipeline;
    VK_CHECK(vkCreateComputePipelines(ctx.device, VK_NULL_HANDLE, 1, &cpci, nullptr, &pipeline));
    vkDestroyShaderModule(ctx.device, module, nullptr);
    return pipeline;
}

static VkDescriptorSetAndBindingMappingEXT pushIndexMapping(
    uint32_t set,
    uint32_t binding,
    uint32_t heapOffset,
    uint32_t pushOffset,
    uint32_t stride
)
{
    VkDescriptorSetAndBindingMappingEXT m = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_AND_BINDING_MAPPING_EXT};
    m.descriptorSet = set;
    m.firstBinding = binding;
    m.bindingCount = 1;
    m.resourceMask = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
    m.source = VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_PUSH_INDEX_EXT;
    m.sourceData.pushIndex.heapOffset = heapOffset;
    m.sourceData.pushIndex.pushOffset = pushOffset;
    m.sourceData.pushIndex.heapIndexStride = stride;
    m.sourceData.pushIndex.heapArrayStride = stride;
    return m;
}

static VkDescriptorSetAndBindingMappingEXT indirectIndexMapping(
    uint32_t set,
    uint32_t binding,
    uint32_t heapOffset,
    uint32_t pushOffset,
    uint32_t addressOffset,
    uint32_t stride
)
{
    VkDescriptorSetAndBindingMappingEXT m = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_AND_BINDING_MAPPING_EXT};
    m.descriptorSet = set;
    m.firstBinding = binding;
    m.bindingCount = 1;
    m.resourceMask = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
    m.source = VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_INDIRECT_INDEX_EXT;
    m.sourceData.indirectIndex.heapOffset = heapOffset;
    m.sourceData.indirectIndex.pushOffset = pushOffset;
    m.sourceData.indirectIndex.addressOffset = addressOffset;
    m.sourceData.indirectIndex.heapIndexStride = stride;
    m.sourceData.indirectIndex.heapArrayStride = stride;
    return m;
}

static void pushData(VkCommandBuffer cb, uint32_t offset, const void* data, size_t size)
{
    VkPushDataInfoEXT info = {VK_STRUCTURE_TYPE_PUSH_DATA_INFO_EXT};
    info.offset = offset;
    info.data.address = data;
    info.data.size = size;
    ctx.vkCmdPushDataEXT(cb, &info);
}

static std::string formatValues(const uint32_t* values, size_t count)
{
    std::string s = "[";
    for (size_t i = 0; i < count; i++)
    {
        if (i)
            s += ",";
        s += std::to_string(values[i]);
    }
    return s + "]";
}

static bool checkValues(const uint32_t* actual, const uint32_t* expected, size_t count, std::string& detail)
{
    bool ok = memcmp(actual, expected, count * 4) == 0;
    detail = "got " + formatValues(actual, count);
    if (!ok)
        detail += " expected " + formatValues(expected, count);
    return ok;
}

// ----------------------------------------------------------------------------
// Test: mapping.slang (Q1, Q2, D4, Q4)

struct MappingResources
{
    Buffer output;
    Buffer bufs[2];
    Buffer cb;
    Texture texArr[3];
    Texture combined;
    Texture t;

    void create()
    {
        output = createHostBuffer(64 * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        for (int i = 0; i < 2; i++)
        {
            bufs[i] = createHostBuffer(256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            ((uint32_t*)bufs[i].mapped)[0] = 400 + i;
        }
        cb = createHostBuffer(256, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        ((uint32_t*)cb.mapped)[0] = 500;
        ((uint32_t*)cb.mapped)[1] = 501;
        for (int i = 0; i < 3; i++)
            texArr[i] = createTexture(100.0f + i);
        combined = createTexture(200.0f);
        t = createTexture(300.0f);
    }
    void destroy()
    {
        destroyBuffer(output);
        for (auto& b : bufs)
            destroyBuffer(b);
        destroyBuffer(cb);
        for (auto& x : texArr)
            destroyTexture(x);
        destroyTexture(combined);
        destroyTexture(t);
    }
};

// Absolute heap layout used by the mapping tests (non-zero bases exercise the push index).
static const uint32_t kSet0ResourceBase = 10; // set 0 resource table
static const uint32_t kSet0SamplerBase = 3;   // set 0 sampler table
static const uint32_t kSet1ResourceBase = 50; // set 1 resource table
// Slot offsets within the tables:
//   set 0 resource: b0 output +0, b1 texArr +1..+3, b2 bufArr +4..+5, b4 combined image +6
//   set 0 sampler:  b3 samp +0, b4 combined sampler +1
//   set 1 resource: b0 cb +0, b1 t +1

static void writeMappingDescriptors(Heaps& heaps, MappingResources& r)
{
    writeBufferDescriptor(
        heaps,
        kSet0ResourceBase + 0,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        r.output.address,
        r.output.size
    );
    for (int i = 0; i < 3; i++)
        writeImageDescriptor(heaps, kSet0ResourceBase + 1 + i, r.texArr[i]);
    for (int i = 0; i < 2; i++)
        writeBufferDescriptor(
            heaps,
            kSet0ResourceBase + 4 + i,
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            r.bufs[i].address,
            r.bufs[i].size
        );
    writeImageDescriptor(heaps, kSet0ResourceBase + 6, r.combined);
    writeSamplerDescriptor(heaps, kSet0SamplerBase + 0);
    writeSamplerDescriptor(heaps, kSet0SamplerBase + 1);
    writeBufferDescriptor(heaps, kSet1ResourceBase + 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, r.cb.address, r.cb.size);
    writeImageDescriptor(heaps, kSet1ResourceBase + 1, r.t);
}

// Push data layout: [0,16) user push constant block, [16] set0 resource base, [20] set0 sampler base,
// [24] set1 resource base.
static std::vector<VkDescriptorSetAndBindingMappingEXT> pushIndexMappings(const Heaps& heaps)
{
    uint32_t S = uint32_t(heaps.S), SS = uint32_t(heaps.SS);
    std::vector<VkDescriptorSetAndBindingMappingEXT> m;
    m.push_back(pushIndexMapping(0, 0, 0 * S, 16, S));
    m.push_back(pushIndexMapping(0, 1, 1 * S, 16, S));
    m.push_back(pushIndexMapping(0, 2, 4 * S, 16, S));
    m.push_back(pushIndexMapping(0, 3, 0 * SS, 20, SS));  // sampler -> sampler heap
    auto comb = pushIndexMapping(0, 4, 6 * S, 16, S);     // combined: image from resource table ...
    comb.sourceData.pushIndex.samplerHeapOffset = 1 * SS; // ... sampler from sampler table
    comb.sourceData.pushIndex.samplerPushOffset = 20;
    comb.sourceData.pushIndex.samplerHeapIndexStride = SS;
    comb.sourceData.pushIndex.samplerHeapArrayStride = SS;
    m.push_back(comb);
    m.push_back(pushIndexMapping(1, 0, 0 * S, 24, S));
    m.push_back(pushIndexMapping(1, 1, 1 * S, 24, S));
    return m;
}

// Indirect variant: push data [16,24) = address of a buffer holding {set0 res, set0 smp, set1 res}.
static std::vector<VkDescriptorSetAndBindingMappingEXT> indirectIndexMappings(const Heaps& heaps)
{
    uint32_t S = uint32_t(heaps.S), SS = uint32_t(heaps.SS);
    std::vector<VkDescriptorSetAndBindingMappingEXT> m;
    m.push_back(indirectIndexMapping(0, 0, 0 * S, 16, 0, S));
    m.push_back(indirectIndexMapping(0, 1, 1 * S, 16, 0, S));
    m.push_back(indirectIndexMapping(0, 2, 4 * S, 16, 0, S));
    m.push_back(indirectIndexMapping(0, 3, 0 * SS, 16, 4, SS));
    auto comb = indirectIndexMapping(0, 4, 6 * S, 16, 0, S);
    comb.sourceData.indirectIndex.samplerHeapOffset = 1 * SS;
    comb.sourceData.indirectIndex.samplerPushOffset = 16;
    comb.sourceData.indirectIndex.samplerAddressOffset = 4;
    comb.sourceData.indirectIndex.samplerHeapIndexStride = SS;
    comb.sourceData.indirectIndex.samplerHeapArrayStride = SS;
    m.push_back(comb);
    m.push_back(indirectIndexMapping(1, 0, 0 * S, 16, 8, S));
    m.push_back(indirectIndexMapping(1, 1, 1 * S, 16, 8, S));
    return m;
}

static const uint32_t kMappingExpected[11] = {42, 100, 101, 102, 400, 401, 101, 200, 500, 501, 300};

static void testMapping(HeapPlacement placement)
{
    std::string suffix = std::string(" [") + placementName(placement) + "]";
    Heaps heaps;
    if (!createHeaps(heaps, placement))
    {
        printf("[SKIP] mapping tests%s - no suitable memory type\n", suffix.c_str());
        return;
    }
    MappingResources r;
    r.create();
    writeMappingDescriptors(heaps, r);

    uint32_t pc[4] = {42, 0, 0, 0};
    uint32_t tableBases[3] = {kSet0ResourceBase, kSet0SamplerBase, kSet1ResourceBase};

    // Q1/Q2/D4: push-indexed tables
    {
        int errorsBefore = gValidationErrors;
        VkPipeline p = createHeapComputePipeline("mapping.spv", pushIndexMappings(heaps));
        memset(r.output.mapped, 0, size_t(r.output.size));
        oneShot(
            [&](VkCommandBuffer cb)
            {
                flushHeaps(heaps, cb);
                bindHeaps(heaps, cb);
                vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p);
                pushData(cb, 0, pc, sizeof(pc));
                pushData(cb, 16, tableBases, sizeof(tableBases));
                vkCmdDispatch(cb, 1, 1, 1);
            }
        );
        std::string detail;
        bool ok = checkValues((uint32_t*)r.output.mapped, kMappingExpected, 11, detail);
        int errs = gValidationErrors - errorsBefore;
        if (errs)
            detail += " (" + std::to_string(errs) + " validation errors)";
        gResults
            .add("Q1/Q2 push-index tables, per-binding mappings, S=" + std::to_string(heaps.S) + suffix, ok, detail);
        vkDestroyPipeline(ctx.device, p, nullptr);
    }

    // D4 overflow fallback: indirect index
    {
        int errorsBefore = gValidationErrors;
        Buffer indices = createHostBuffer(256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        memcpy(indices.mapped, tableBases, sizeof(tableBases));
        VkPipeline p = createHeapComputePipeline("mapping.spv", indirectIndexMappings(heaps));
        memset(r.output.mapped, 0, size_t(r.output.size));
        oneShot(
            [&](VkCommandBuffer cb)
            {
                flushHeaps(heaps, cb);
                bindHeaps(heaps, cb);
                vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p);
                pushData(cb, 0, pc, sizeof(pc));
                pushData(cb, 16, &indices.address, 8);
                vkCmdDispatch(cb, 1, 1, 1);
            }
        );
        std::string detail;
        bool ok = checkValues((uint32_t*)r.output.mapped, kMappingExpected, 11, detail);
        int errs = gValidationErrors - errorsBefore;
        if (errs)
            detail += " (" + std::to_string(errs) + " validation errors)";
        gResults.add("D4 indirect-index fallback" + suffix, ok, detail);
        vkDestroyPipeline(ctx.device, p, nullptr);
        destroyBuffer(indices);
    }

    // Q4: push data persistence across pipeline binds (observational; the spec does not say).
    if (placement == HeapPlacement::Bar || placement == HeapPlacement::SystemMemory)
    {
        auto mappings = pushIndexMappings(heaps);
        VkPipeline p0 = createHeapComputePipeline("mapping.spv", mappings);
        VkPipeline p16 = createHeapComputePipeline("mapping16.spv", mappings);

        // (a) push, dispatch with p0, bind p16, dispatch without re-pushing
        memset(r.output.mapped, 0, size_t(r.output.size));
        oneShot(
            [&](VkCommandBuffer cb)
            {
                flushHeaps(heaps, cb);
                bindHeaps(heaps, cb);
                vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p0);
                pushData(cb, 0, pc, sizeof(pc));
                pushData(cb, 16, tableBases, sizeof(tableBases));
                vkCmdDispatch(cb, 1, 1, 1);
                computeBarrier(cb);
                vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p16);
                vkCmdDispatch(cb, 1, 1, 1);
            }
        );
        std::string detail;
        bool ok = checkValues((uint32_t*)r.output.mapped + 16, kMappingExpected, 11, detail);
        printf(
            "[INFO] Q4a push data after a pipeline re-bind%s: %s (%s)\n",
            suffix.c_str(),
            ok ? "persisted" : "lost",
            detail.c_str()
        );

        // (b) push before the first pipeline bind
        memset(r.output.mapped, 0, size_t(r.output.size));
        oneShot(
            [&](VkCommandBuffer cb)
            {
                flushHeaps(heaps, cb);
                bindHeaps(heaps, cb);
                pushData(cb, 0, pc, sizeof(pc));
                pushData(cb, 16, tableBases, sizeof(tableBases));
                vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p0);
                vkCmdDispatch(cb, 1, 1, 1);
            }
        );
        ok = checkValues((uint32_t*)r.output.mapped, kMappingExpected, 11, detail);
        printf(
            "[INFO] Q4b push data before the first pipeline bind%s: %s (%s)\n",
            suffix.c_str(),
            ok ? "persisted" : "lost",
            detail.c_str()
        );

        vkDestroyPipeline(ctx.device, p0, nullptr);
        vkDestroyPipeline(ctx.device, p16, nullptr);
    }

    r.destroy();
    destroyHeaps(heaps);
}

// ----------------------------------------------------------------------------
// Test: perf.slang (Q3)

static void testPerf(HeapPlacement placement)
{
    std::string suffix = std::string(" [") + placementName(placement) + "]";
    Heaps heaps;
    if (!createHeaps(heaps, placement))
    {
        printf("[SKIP] perf%s - no suitable memory type\n", suffix.c_str());
        return;
    }
    const uint32_t threads = 64 * 4096;
    Buffer output = createHostBuffer(threads * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    uint64_t align = std::max<uint64_t>(ctx.props.limits.minStorageBufferOffsetAlignment, 4);
    Buffer data = createHostBuffer(256 * align, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    for (uint32_t i = 0; i < 256; i++)
        *(uint32_t*)((uint8_t*)data.mapped + i * align) = i;

    const uint32_t base = 100;
    writeBufferDescriptor(heaps, base, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, output.address, output.size);
    for (uint32_t i = 0; i < 256; i++)
        writeBufferDescriptor(heaps, base + 1 + i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, data.address + i * align, 4);

    uint32_t S = uint32_t(heaps.S);
    std::vector<VkDescriptorSetAndBindingMappingEXT> mappings = {
        pushIndexMapping(0, 0, 0, 0, S),
        pushIndexMapping(0, 1, 1 * S, 0, S),
    };
    VkPipeline p = createHeapComputePipeline("perf.spv", mappings);

    VkQueryPool qp;
    VkQueryPoolCreateInfo qpci = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    qpci.queryType = VK_QUERY_TYPE_TIMESTAMP;
    qpci.queryCount = 2;
    VK_CHECK(vkCreateQueryPool(ctx.device, &qpci, nullptr, &qp));

    std::vector<double> times;
    for (int iter = 0; iter < 11; iter++)
    {
        oneShot(
            [&](VkCommandBuffer cb)
            {
                vkCmdResetQueryPool(cb, qp, 0, 2);
                flushHeaps(heaps, cb);
                bindHeaps(heaps, cb);
                vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p);
                pushData(cb, 0, &base, 4);
                vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, qp, 0);
                vkCmdDispatch(cb, threads / 64, 1, 1);
                vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, qp, 1);
            }
        );
        uint64_t ts[2];
        VK_CHECK(vkGetQueryPoolResults(
            ctx.device,
            qp,
            0,
            2,
            sizeof(ts),
            ts,
            8,
            VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT
        ));
        if (iter > 0)
            times.push_back(double(ts[1] - ts[0]) * ctx.props.limits.timestampPeriod * 1e-6);
    }
    std::sort(times.begin(), times.end());

    // Validate a few results.
    bool ok = true;
    for (uint32_t tid : {0u, 1u, 12345u, threads - 1})
    {
        uint32_t expected = 0;
        for (uint32_t i = 0; i < 256; i++)
            expected += (tid * 7 + i * 13) & 255;
        if (((uint32_t*)output.mapped)[tid] != expected)
            ok = false;
    }
    char detail[128];
    snprintf(
        detail,
        sizeof(detail),
        "median %.3f ms (min %.3f, max %.3f)",
        times[times.size() / 2],
        times.front(),
        times.back()
    );
    gResults.add("Q3 descriptor-heavy kernel" + suffix, ok, detail);

    vkDestroyQueryPool(ctx.device, qp, nullptr);
    vkDestroyPipeline(ctx.device, p, nullptr);
    destroyBuffer(output);
    destroyBuffer(data);
    destroyHeaps(heaps);
}

// ----------------------------------------------------------------------------
// Acceleration structures (Q5)

struct AccelStruct
{
    Buffer buffer;
    VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
    VkDeviceAddress address = 0;
    VkDeviceSize size = 0;
};

static void buildAS(
    AccelStruct& out,
    VkAccelerationStructureTypeKHR type,
    VkAccelerationStructureGeometryKHR& geometry,
    uint32_t primitiveCount
)
{
    VkAccelerationStructureBuildGeometryInfoKHR build = {
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR
    };
    build.type = type;
    build.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    build.geometryCount = 1;
    build.pGeometries = &geometry;

    VkAccelerationStructureBuildSizesInfoKHR sizes = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    ctx.vkGetAccelerationStructureBuildSizesKHR(
        ctx.device,
        VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
        &build,
        &primitiveCount,
        &sizes
    );

    out.size = sizes.accelerationStructureSize;
    if (!createBuffer(
            out.buffer,
            sizes.accelerationStructureSize,
            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
        ))
        fail("AS buffer");
    VkAccelerationStructureCreateInfoKHR asci = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    asci.buffer = out.buffer.buffer;
    asci.size = sizes.accelerationStructureSize;
    asci.type = type;
    VK_CHECK(ctx.vkCreateAccelerationStructureKHR(ctx.device, &asci, nullptr, &out.handle));
    VkAccelerationStructureDeviceAddressInfoKHR adi = {
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR
    };
    adi.accelerationStructure = out.handle;
    out.address = ctx.vkGetAccelerationStructureDeviceAddressKHR(ctx.device, &adi);

    uint64_t scratchAlign = std::max<uint64_t>(ctx.asProps.minAccelerationStructureScratchOffsetAlignment, 1);
    Buffer scratch;
    if (!createBuffer(
            scratch,
            sizes.buildScratchSize + scratchAlign,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
        ))
        fail("scratch buffer");
    build.dstAccelerationStructure = out.handle;
    build.scratchData.deviceAddress = alignUp(scratch.address, scratchAlign);
    VkAccelerationStructureBuildRangeInfoKHR range = {primitiveCount, 0, 0, 0};
    const VkAccelerationStructureBuildRangeInfoKHR* pRange = &range;
    oneShot(
        [&](VkCommandBuffer cb)
        {
            ctx.vkCmdBuildAccelerationStructuresKHR(cb, 1, &build, &pRange);
            memoryBarrier(
                cb,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR
            );
        }
    );
    destroyBuffer(scratch);
}

struct Scene
{
    Buffer vertices;
    Buffer instances;
    AccelStruct blas;
    AccelStruct tlas;

    void create()
    {
        const VkBufferUsageFlags inputUsage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
        vertices = createHostBuffer(9 * 4, inputUsage);
        float v[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
        memcpy(vertices.mapped, v, sizeof(v));

        VkAccelerationStructureGeometryKHR geom = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
        geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        geom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
        auto& tri = geom.geometry.triangles;
        tri.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
        tri.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
        tri.vertexData.deviceAddress = vertices.address;
        tri.vertexStride = 12;
        tri.maxVertex = 2;
        tri.indexType = VK_INDEX_TYPE_NONE_KHR;
        buildAS(blas, VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, geom, 1);

        instances = createHostBuffer(sizeof(VkAccelerationStructureInstanceKHR), inputUsage);
        VkAccelerationStructureInstanceKHR inst = {};
        inst.transform.matrix[0][0] = inst.transform.matrix[1][1] = inst.transform.matrix[2][2] = 1.0f;
        inst.mask = 0xff;
        inst.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        inst.accelerationStructureReference = blas.address;
        memcpy(instances.mapped, &inst, sizeof(inst));

        VkAccelerationStructureGeometryKHR igeom = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
        igeom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
        igeom.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
        igeom.geometry.instances.data.deviceAddress = instances.address;
        buildAS(tlas, VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, igeom, 1);
    }
    void destroy()
    {
        ctx.vkDestroyAccelerationStructureKHR(ctx.device, tlas.handle, nullptr);
        ctx.vkDestroyAccelerationStructureKHR(ctx.device, blas.handle, nullptr);
        destroyBuffer(tlas.buffer);
        destroyBuffer(blas.buffer);
        destroyBuffer(vertices);
        destroyBuffer(instances);
    }
};

static void testAccelerationStructureMapped(Scene& scene)
{
    int errorsBefore = gValidationErrors;
    Heaps heaps;
    if (!createHeaps(heaps, HeapPlacement::Bar) && !createHeaps(heaps, HeapPlacement::SystemMemory))
        fail("heaps");
    Buffer output = createHostBuffer(256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    const uint32_t base = 20;
    writeBufferDescriptor(heaps, base, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, output.address, output.size);
    writeBufferDescriptor(
        heaps,
        base + 1,
        VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
        scene.tlas.address,
        scene.tlas.size
    );
    uint32_t S = uint32_t(heaps.S);
    VkPipeline p =
        createHeapComputePipeline("as_mapped.spv", {pushIndexMapping(0, 0, 0, 0, S), pushIndexMapping(0, 1, S, 0, S)});
    oneShot(
        [&](VkCommandBuffer cb)
        {
            flushHeaps(heaps, cb);
            bindHeaps(heaps, cb);
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p);
            pushData(cb, 0, &base, 4);
            vkCmdDispatch(cb, 1, 1, 1);
        }
    );
    uint32_t hit = ((uint32_t*)output.mapped)[0];
    int errs = gValidationErrors - errorsBefore;
    std::string detail = "hit=" + std::to_string(hit);
    if (errs)
        detail += " (" + std::to_string(errs) + " validation errors)";
    gResults.add("Q5a acceleration structure via mapped heap descriptor", hit == 1, detail);
    vkDestroyPipeline(ctx.device, p, nullptr);
    destroyBuffer(output);
    destroyHeaps(heaps);
}

// ----------------------------------------------------------------------------
// Test: direct.slang (Q6, Q5b-d)

// How Slang's direct-heap acceleration structure handles are compiled and stored:
//   Raw:         Slang's current output: uint64 load at byte offset index * 8, then
//   OpConvertUToAccelerationStructureKHR.
//                Heap holds the raw TLAS device address.
//   DescSizeOf:  OpLoad of OpTypeAccelerationStructureKHR, stride OpConstantSizeOfEXT(AS).
//                Heap holds the driver's AS descriptor (vkWriteResourceDescriptorsEXT).
//   DescUnified: OpLoad of OpTypeAccelerationStructureKHR, stride max(sizeof(image), sizeof(buffer)) = S.
//                Heap holds the driver's AS descriptor at a normal slot.
enum class AsVariant
{
    Raw,
    DescSizeOf,
    DescUnified,
};
static AsVariant gAsVariant = AsVariant::Raw;

static void testDirect(Scene* scene)
{
    int errorsBefore = gValidationErrors;
    Heaps heaps;
    if (!createHeaps(heaps, HeapPlacement::Bar) && !createHeaps(heaps, HeapPlacement::SystemMemory))
        fail("heaps");
    Buffer output = createHostBuffer(256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    Buffer handles = createHostBuffer(256, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    Buffer buf = createHostBuffer(256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    ((uint32_t*)buf.mapped)[0] = 400;
    Texture tex = createTexture(100.0f);
    Texture comb = createTexture(200.0f);

    // Mapped (set/binding) tables
    const uint32_t base = 30;
    writeBufferDescriptor(heaps, base + 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, output.address, output.size);
    writeBufferDescriptor(heaps, base + 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, handles.address, handles.size);
    // Bindless-style slots (absolute indices, uniform stride S)
    const uint32_t bufSlot = 200, texSlot = 201, combSlot = 202, sampSlot = 5, combSampSlot = 6;
    writeBufferDescriptor(heaps, bufSlot, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, buf.address, buf.size);
    writeImageDescriptor(heaps, texSlot, tex);
    writeImageDescriptor(heaps, combSlot, comb);
    writeSamplerDescriptor(heaps, sampSlot);
    writeSamplerDescriptor(heaps, combSampSlot);
    // Acceleration structure: Slang reads a raw uint64 at byte offset index * 8 of the resource heap.
    const uint32_t asSlot = 210;
    uint32_t asIndex = asSlot;
    if (scene)
    {
        uint64_t asDescSize = ctx.vkGetPhysicalDeviceDescriptorSizeEXT
                                  ? ctx.vkGetPhysicalDeviceDescriptorSizeEXT(
                                        ctx.physicalDevice,
                                        VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR
                                    )
                                  : 8;
        switch (gAsVariant)
        {
        case AsVariant::Raw:
            asIndex = uint32_t(asSlot * heaps.S / 8);
            memcpy(heaps.resource.cpu(uint64_t(asIndex) * 8), &scene->tlas.address, 8);
            break;
        case AsVariant::DescSizeOf:
            asIndex = uint32_t(asSlot * heaps.S / asDescSize);
            writeBufferDescriptor(
                heaps,
                asSlot,
                VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
                scene->tlas.address,
                scene->tlas.size
            );
            break;
        case AsVariant::DescUnified:
            asIndex = asSlot;
            writeBufferDescriptor(
                heaps,
                asSlot,
                VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
                scene->tlas.address,
                scene->tlas.size
            );
            break;
        }
        uint8_t desc[256] = {};
        VkDeviceAddressRangeEXT range = {scene->tlas.address, scene->tlas.size};
        VkResourceDescriptorInfoEXT info = {VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT};
        info.type = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        info.data.pAddressRange = &range;
        VkHostAddressRangeEXT dst = {desc, size_t(heaps.S)};
        VK_CHECK(ctx.vkWriteResourceDescriptorsEXT(ctx.device, 1, &info, &dst));
        uint64_t descBytes;
        memcpy(&descBytes, desc, 8);
        printf(
            "[INFO] Q5b tlas address 0x%llx, driver AS descriptor first 8 bytes 0x%llx\n",
            (unsigned long long)scene->tlas.address,
            (unsigned long long)descBytes
        );
    }

    uint32_t h[10] = {bufSlot, 0, texSlot, 0, sampSlot, 0, combSlot, combSampSlot, asIndex, 0};
    memcpy(handles.mapped, h, sizeof(h));

    uint32_t S = uint32_t(heaps.S);
    const char* spirvName = "direct.spv";
    if (scene)
        spirvName = gAsVariant == AsVariant::Raw          ? "direct_as.spv"
                    : gAsVariant == AsVariant::DescSizeOf ? "direct_as_desc_sizeof.spv"
                                                          : "direct_as_desc_unified.spv";
    VkPipeline p =
        createHeapComputePipeline(spirvName, {pushIndexMapping(0, 0, 0, 0, S), pushIndexMapping(0, 1, S, 0, S)});
    oneShot(
        [&](VkCommandBuffer cb)
        {
            flushHeaps(heaps, cb);
            bindHeaps(heaps, cb);
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p);
            pushData(cb, 0, &base, 4);
            vkCmdDispatch(cb, 1, 1, 1);
        }
    );
    const uint32_t* out = (const uint32_t*)output.mapped;
    uint32_t expected[4] = {400, 100, 100, 200};
    std::string detail;
    bool ok = checkValues(out, expected, 4, detail);
    int errs = gValidationErrors - errorsBefore;
    if (errs)
        detail += " (" + std::to_string(errs) + " validation errors)";
    gResults.add("Q6 Slang direct heap indexing (uint2 handles, unified stride) + mapped bindings", ok, detail);
    if (scene)
    {
        const char* name = gAsVariant == AsVariant::Raw
                               ? "Q5b direct heap AS, Slang's form (uint64 load + OpConvertUToAccelerationStructureKHR)"
                           : gAsVariant == AsVariant::DescSizeOf
                               ? "Q5c direct heap AS, descriptor-typed load, stride OpConstantSizeOfEXT(AS)"
                               : "Q5d direct heap AS, descriptor-typed load, unified stride S";
        gResults.add(name, out[4] == 1, "hit=" + std::to_string(out[4]) + ", heap index " + std::to_string(asIndex));
    }

    vkDestroyPipeline(ctx.device, p, nullptr);
    destroyBuffer(output);
    destroyBuffer(handles);
    destroyBuffer(buf);
    destroyTexture(tex);
    destroyTexture(comb);
    destroyHeaps(heaps);
}

// ----------------------------------------------------------------------------

int main(int argc, char** argv)
{
    bool validation = true;
    for (int i = 1; i < argc; i++)
    {
        if (strcmp(argv[i], "--no-validation") == 0)
            validation = false;
        else if (strcmp(argv[i], "--shader-dir") == 0 && i + 1 < argc)
            ctx.shaderDir = argv[++i];
        else if (strcmp(argv[i], "--as-variant") == 0 && i + 1 < argc)
        {
            const char* v = argv[++i];
            if (strcmp(v, "raw") == 0)
                gAsVariant = AsVariant::Raw;
            else if (strcmp(v, "desc-sizeof") == 0)
                gAsVariant = AsVariant::DescSizeOf;
            else if (strcmp(v, "desc-unified") == 0)
                gAsVariant = AsVariant::DescUnified;
            else
                fail("unknown --as-variant %s", v);
        }
    }

    initContext(validation);

    auto& hp = ctx.heapProps;
    printf(
        "Device: %s (driver 0x%x, api %u.%u.%u)\n",
        ctx.props.deviceName,
        ctx.props.driverVersion,
        VK_API_VERSION_MAJOR(ctx.props.apiVersion),
        VK_API_VERSION_MINOR(ctx.props.apiVersion),
        VK_API_VERSION_PATCH(ctx.props.apiVersion)
    );
    printf(
        "Descriptor sizes: sampler %llu, image %llu, buffer %llu; alignments %llu/%llu/%llu\n",
        (unsigned long long)hp.samplerDescriptorSize,
        (unsigned long long)hp.imageDescriptorSize,
        (unsigned long long)hp.bufferDescriptorSize,
        (unsigned long long)hp.samplerDescriptorAlignment,
        (unsigned long long)hp.imageDescriptorAlignment,
        (unsigned long long)hp.bufferDescriptorAlignment
    );
    printf(
        "Heaps: max resource %llu, max sampler %llu, reserved resource %llu, reserved sampler %llu; align %llu/%llu; "
        "maxPushData %llu\n",
        (unsigned long long)hp.maxResourceHeapSize,
        (unsigned long long)hp.maxSamplerHeapSize,
        (unsigned long long)hp.minResourceHeapReservedRange,
        (unsigned long long)hp.minSamplerHeapReservedRange,
        (unsigned long long)hp.resourceHeapAlignment,
        (unsigned long long)hp.samplerHeapAlignment,
        (unsigned long long)hp.maxPushDataSize
    );
    if (ctx.vkGetPhysicalDeviceDescriptorSizeEXT)
    {
        const VkDescriptorType types[] = {
            VK_DESCRIPTOR_TYPE_SAMPLER,
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,
            VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER,
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
        };
        const char* names[] =
            {"sampler", "sampled image", "storage image", "uniform texel", "storage texel", "ubo", "ssbo", "accel"};
        printf("Per-type descriptor sizes:");
        for (int i = 0; i < 8; i++)
            printf(
                " %s=%llu",
                names[i],
                (unsigned long long)ctx.vkGetPhysicalDeviceDescriptorSizeEXT(ctx.physicalDevice, types[i])
            );
        printf("\n");
    }
    printf("Validation: %s\n\n", ctx.messenger ? "on" : "off");

    for (HeapPlacement p : {HeapPlacement::Bar, HeapPlacement::SystemMemory, HeapPlacement::DeviceStaged})
        testMapping(p);
    for (HeapPlacement p : {HeapPlacement::Bar, HeapPlacement::SystemMemory, HeapPlacement::DeviceStaged})
        testPerf(p);

    Scene scene;
    if (ctx.hasRayQuery)
    {
        scene.create();
        testAccelerationStructureMapped(scene);
    }
    else
    {
        printf("[SKIP] Q5 - no ray query support\n");
    }
    if (ctx.hasUntypedPointers)
        testDirect(ctx.hasRayQuery ? &scene : nullptr);
    else
        printf("[SKIP] Q6 - no VK_KHR_shader_untyped_pointers\n");
    if (ctx.hasRayQuery)
        scene.destroy();

    vkDeviceWaitIdle(ctx.device);
    vkDestroyCommandPool(ctx.device, ctx.commandPool, nullptr);
    vkDestroyDevice(ctx.device, nullptr);
    if (ctx.messenger)
    {
        auto destroyMessenger =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(ctx.instance, "vkDestroyDebugUtilsMessengerEXT");
        destroyMessenger(ctx.instance, ctx.messenger, nullptr);
    }
    vkDestroyInstance(ctx.instance, nullptr);

    int failed = 0;
    for (auto& e : gResults.entries)
        failed += e.pass ? 0 : 1;
    printf(
        "\nSummary: %d passed, %d failed, %d validation errors, %d validation warnings\n",
        int(gResults.entries.size()) - failed,
        failed,
        gValidationErrors,
        gValidationWarnings
    );
    return failed ? 1 : 0;
}
