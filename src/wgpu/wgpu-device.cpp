#include "wgpu-device.h"
#include "wgpu-buffer.h"
#include "wgpu-texture.h"
#include "wgpu-shader-program.h"
#include "wgpu-shader-object.h"
#include "wgpu-shader-object-layout.h"
#include "wgpu-utils.h"

#include "core/common.h"
#include "core/deferred.h"

#include <algorithm>
#include <vector>

namespace rhi::wgpu {

Context::~Context()
{
    if (device)
    {
        api.wgpuDeviceRelease(device);
    }
    if (adapter)
    {
        api.wgpuAdapterRelease(adapter);
    }
    if (instance)
    {
        api.wgpuInstanceRelease(instance);
    }
}

DeviceImpl::~DeviceImpl()
{
    m_shaderObjectLayoutCache = decltype(m_shaderObjectLayoutCache)();

    m_shaderCache.free();
    m_uploadHeap.release();
    m_readbackHeap.release();

    m_queue.setNull();
}

Result DeviceImpl::getNativeDeviceHandles(DeviceNativeHandles* outHandles)
{
    return SLANG_E_NOT_IMPLEMENTED;
}

void DeviceImpl::reportError(const char* func, WGPUStringView message)
{
    std::string msg = "WGPU error in " + std::string(func) + ": " + translateString(message);
    m_debugCallback->handleMessage(DebugMessageType::Error, DebugMessageSource::Driver, msg.c_str());
}

void DeviceImpl::reportDeviceLost(WGPUDeviceLostReason reason, WGPUStringView message)
{
    std::string msg = "WGPU device lost: " + translateString(message);
    m_debugCallback->handleMessage(DebugMessageType::Error, DebugMessageSource::Driver, msg.c_str());
}

void DeviceImpl::reportUncapturedError(WGPUErrorType type, WGPUStringView message)
{
    std::string msg = "WGPU uncaptured error: " + translateString(message);
    m_debugCallback->handleMessage(DebugMessageType::Error, DebugMessageSource::Driver, msg.c_str());
    SLANG_UNUSED(type);
}

Result DeviceImpl::initialize(const DeviceDesc& desc, BackendImpl* backend)
{
    SLANG_RETURN_ON_FAIL(Device::initialize(desc));

    SLANG_RETURN_ON_FAIL(m_ctx.api.init());
    API& api = m_ctx.api;

    SLANG_RETURN_ON_FAIL(createWGPUInstance(api, &m_ctx.instance));
    SLANG_RETURN_ON_FAIL(createWGPUAdapter(api, m_ctx.instance, &m_ctx.adapter));

    // Query adapter limits.
    WGPULimits adapterLimits = {};
    api.wgpuAdapterGetLimits(m_ctx.adapter, &adapterLimits);

    // Query adapter features.
    WGPUSupportedFeatures adapterFeatures = {};
    api.wgpuAdapterGetFeatures(m_ctx.adapter, &adapterFeatures);

    // We create a device with all features the adapter supports.
    // However, some features are mutually exclusive with each other, or cause issues on some platforms,
    // so we disable those features here.
    std::vector<WGPUFeatureName> disabledAdapterFeatures{
#if !SLANG_WASM
        WGPUFeatureName_SharedTextureMemoryZirconHandle,
        WGPUFeatureName_SharedFenceSyncFD,
        WGPUFeatureName_SharedFenceVkSemaphoreZirconHandle,
#endif
    };

    std::vector<WGPUFeatureName> enabledFeatures;
    for (uint32_t i = 0; i < adapterFeatures.featureCount; i++)
    {
        WGPUFeatureName feature = adapterFeatures.features[i];
        if (std::find(disabledAdapterFeatures.begin(), disabledAdapterFeatures.end(), feature) !=
            disabledAdapterFeatures.end())
        {
            continue;
        }
        enabledFeatures.push_back(feature);
    }

    // We request a device with the maximum available limits and filtered feature set.
    WGPULimits requiredLimits = adapterLimits;
    WGPUDeviceDescriptor deviceDesc = {};
    deviceDesc.requiredFeatures = enabledFeatures.data();
    deviceDesc.requiredFeatureCount = static_cast<uint32_t>(enabledFeatures.size());
    deviceDesc.requiredLimits = &requiredLimits;
    deviceDesc.uncapturedErrorCallbackInfo.callback =
        [](const WGPUDevice* device, WGPUErrorType type, WGPUStringView message, void* userdata1, void* userdata2)
    {
        DeviceImpl* deviceImpl = static_cast<DeviceImpl*>(userdata1);
        deviceImpl->reportUncapturedError(type, message);
    };
    deviceDesc.uncapturedErrorCallbackInfo.userdata1 = this;
    deviceDesc.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowSpontaneous;
    deviceDesc.deviceLostCallbackInfo.callback = [](const WGPUDevice* device,
                                                    WGPUDeviceLostReason reason,
                                                    WGPUStringView message,
                                                    void* userdata1,
                                                    void* userdata2)
    {
        if (reason != WGPUDeviceLostReason_Destroyed)
        {
            DeviceImpl* deviceImpl = static_cast<DeviceImpl*>(userdata1);
            deviceImpl->reportDeviceLost(reason, message);
        }
    };
    deviceDesc.deviceLostCallbackInfo.userdata1 = this;
#if !SLANG_WASM
    WGPUDawnTogglesDescriptor togglesDesc = getDawnTogglesDescriptor();
    deviceDesc.nextInChain = &togglesDesc.chain;
#endif

    {
        struct DeviceRequestState
        {
            WGPURequestDeviceStatus status = WGPURequestDeviceStatus(0);
            WGPUDevice device = nullptr;
            std::string message;
        };
        DeviceRequestState state;

        WGPURequestDeviceCallbackInfo callbackInfo = {};
#if !SLANG_WASM
        callbackInfo.mode = WGPUCallbackMode_WaitAnyOnly;
#else
        callbackInfo.mode = WGPUCallbackMode_AllowProcessEvents;
#endif
        callbackInfo.callback = [](WGPURequestDeviceStatus status_,
                                   WGPUDevice device,
                                   WGPUStringView message,
                                   void* userdata1,
                                   void* userdata2)
        {
            DeviceRequestState* requestState = (DeviceRequestState*)userdata1;
            requestState->status = status_;
            requestState->device = device;
            requestState->message = translateString(message);
        };
        callbackInfo.userdata1 = &state;
        callbackInfo.userdata2 = nullptr;

        WGPUFuture future = m_ctx.api.wgpuAdapterRequestDevice(m_ctx.adapter, &deviceDesc, callbackInfo);
        WGPUWaitStatus waitStatus = wgpu::wait(m_ctx, future);
        if (waitStatus != WGPUWaitStatus_Success || state.status != WGPURequestDeviceStatus_Success)
        {
            return SLANG_FAIL;
        }
        m_ctx.device = state.device;
    }

    // Query device limits.
    WGPULimits supportedLimits = {};
    api.wgpuDeviceGetLimits(m_ctx.device, &supportedLimits);
    m_ctx.limits = supportedLimits;

    // Query device features.
    WGPUSupportedFeatures supportedFeatures = {};
    api.wgpuDeviceGetFeatures(m_ctx.device, &supportedFeatures);
    m_ctx.features.insert(supportedFeatures.features, supportedFeatures.features + supportedFeatures.featureCount);

    uint32_t subgroupMinSize = 0;
    uint32_t subgroupMaxSize = 0;

    // Initialize device info.
    {
        m_info.deviceType = DeviceType::WGPU;
        m_info.apiName = "WGPU";
        m_info.adapterLUID = {};

        WGPUAdapterInfo wgpuAdapterInfo = {};
        api.wgpuAdapterGetInfo(m_ctx.adapter, &wgpuAdapterInfo);
        SLANG_RHI_DEFERRED({ api.wgpuAdapterInfoFreeMembers(wgpuAdapterInfo); });
        m_adapterName = translateString(wgpuAdapterInfo.device);
        // Browsers may expose only the vendor and architecture instead of a device name.
        if (m_adapterName.empty())
        {
            m_adapterName = translateString(wgpuAdapterInfo.description);
        }
        if (m_adapterName.empty())
        {
            m_adapterName = translateString(wgpuAdapterInfo.vendor);
            const auto architecture = translateString(wgpuAdapterInfo.architecture);
            if (!m_adapterName.empty() && !architecture.empty())
                m_adapterName += " / ";
            m_adapterName += architecture;
        }
        m_info.adapterName = m_adapterName.c_str();
        subgroupMinSize = wgpuAdapterInfo.subgroupMinSize;
        subgroupMaxSize = wgpuAdapterInfo.subgroupMaxSize;
    }

    // Initialize device limits.
    {
        DeviceLimits& limits = m_info.limits;
        limits.maxBufferSize = m_ctx.limits.maxBufferSize;
        limits.maxTextureDimension1D = m_ctx.limits.maxTextureDimension1D;
        limits.maxTextureDimension2D = m_ctx.limits.maxTextureDimension2D;
        limits.maxTextureDimension3D = m_ctx.limits.maxTextureDimension3D;
        limits.maxTextureDimensionCube = m_ctx.limits.maxTextureDimension2D;
        limits.maxTextureLayers = m_ctx.limits.maxTextureArrayLayers;
        limits.maxVertexInputElements = m_ctx.limits.maxVertexAttributes;
        limits.maxVertexInputElementOffset = m_ctx.limits.maxVertexBufferArrayStride;
        limits.maxVertexStreams = m_ctx.limits.maxVertexBuffers;
        limits.maxVertexStreamStride = m_ctx.limits.maxVertexBufferArrayStride;
        limits.maxComputeThreadsPerGroup = m_ctx.limits.maxComputeInvocationsPerWorkgroup;
        limits.maxComputeThreadGroupSize[0] = m_ctx.limits.maxComputeWorkgroupSizeX;
        limits.maxComputeThreadGroupSize[1] = m_ctx.limits.maxComputeWorkgroupSizeY;
        limits.maxComputeThreadGroupSize[2] = m_ctx.limits.maxComputeWorkgroupSizeZ;
        limits.maxComputeDispatchThreadGroups[0] = m_ctx.limits.maxComputeWorkgroupsPerDimension;
        limits.maxComputeDispatchThreadGroups[1] = m_ctx.limits.maxComputeWorkgroupsPerDimension;
        limits.maxComputeDispatchThreadGroups[2] = m_ctx.limits.maxComputeWorkgroupsPerDimension;
        limits.maxViewports = 1;
        limits.maxViewportDimensions[0] = m_ctx.limits.maxTextureDimension2D;
        limits.maxViewportDimensions[1] = m_ctx.limits.maxTextureDimension2D;
        limits.maxFramebufferDimensions[0] = m_ctx.limits.maxTextureDimension2D;
        limits.maxFramebufferDimensions[1] = m_ctx.limits.maxTextureDimension2D;
        limits.maxFramebufferDimensions[2] = m_ctx.limits.maxTextureArrayLayers;
        limits.maxShaderVisibleSamplers = m_ctx.limits.maxSamplersPerShaderStage;

        if (m_ctx.features.count(WGPUFeatureName_Subgroups) && subgroupMinSize > 0 &&
            subgroupMinSize != WGPU_LIMIT_U32_UNDEFINED && subgroupMaxSize > 0 &&
            subgroupMaxSize != WGPU_LIMIT_U32_UNDEFINED)
        {
            limits.minWaveSize = subgroupMinSize;
            limits.maxWaveSize = subgroupMaxSize;
        }
    }

    // Initialize features & capabilities.
    addFeature(Feature::HardwareDevice);
    addFeature(Feature::Surface);
    addFeature(Feature::ParameterBlock);
    addFeature(Feature::Rasterization);
    if (api.wgpuDeviceHasFeature(m_ctx.device, WGPUFeatureName_ShaderF16))
    {
        addFeature(Feature::Half);
    }
    if (api.wgpuDeviceHasFeature(m_ctx.device, WGPUFeatureName_Subgroups))
    {
        addFeature(Feature::WaveOps);
    }
    if (api.wgpuDeviceHasFeature(m_ctx.device, WGPUFeatureName_TextureFormatsTier1) ||
        api.wgpuDeviceHasFeature(m_ctx.device, WGPUFeatureName_TextureFormatsTier2))
    {
        addFeature(Feature::TextureFormatsTier1);
    }
    if (api.wgpuDeviceHasFeature(m_ctx.device, WGPUFeatureName_TextureFormatsTier2))
    {
        addFeature(Feature::TextureFormatsTier2);
    }

    addCapability(Capability::wgsl);

    // Initialize format support table.
    initializeFormatSupport();

    // Initialize slang context.
    SLANG_RETURN_ON_FAIL(m_slangContext.initialize(
        desc.slang,
        SLANG_WGSL,
        nullptr,
        getCapabilities(),
        std::array{slang::PreprocessorMacroDesc{"__WGPU__", "1"}}
    ));

    // Create queue.
    m_queue = new CommandQueueImpl(this, QueueType::Graphics);

    SLANG_RETURN_ON_FAIL(checkRequiredFeatures(desc));

    return SLANG_OK;
}

void DeviceImpl::initializeFormatSupport()
{
    // WebGPU format support table based on the spec:
    // https://www.w3.org/TR/webgpu/#texture-format-caps

    API& api = m_ctx.api;
    bool supportDepth32FloatStencil8 = api.wgpuDeviceHasFeature(m_ctx.device, WGPUFeatureName_Depth32FloatStencil8);
    bool supportBC = api.wgpuDeviceHasFeature(m_ctx.device, WGPUFeatureName_TextureCompressionBC);
    bool supportASTC = api.wgpuDeviceHasFeature(m_ctx.device, WGPUFeatureName_TextureCompressionASTC);
    bool supportBGRA8UnormStorage = api.wgpuDeviceHasFeature(m_ctx.device, WGPUFeatureName_BGRA8UnormStorage);
    bool supportFloat32Filterable = api.wgpuDeviceHasFeature(m_ctx.device, WGPUFeatureName_Float32Filterable);
    bool supportFloat32Blendable = true; // api.wgpuDeviceHasFeature(m_ctx.device, WGPUFeatureName_Float32Blendable);
    bool supportRG11B10UfloatRenderable =
        api.wgpuDeviceHasFeature(m_ctx.device, WGPUFeatureName_RG11B10UfloatRenderable);
    bool supportTextureFormatsTier2 = api.wgpuDeviceHasFeature(m_ctx.device, WGPUFeatureName_TextureFormatsTier2);
    // "texture-formats-tier2" enables "texture-formats-tier1".
    bool supportTextureFormatsTier1 =
        supportTextureFormatsTier2 || api.wgpuDeviceHasFeature(m_ctx.device, WGPUFeatureName_TextureFormatsTier1);

    // clang-format off
#define FLOAT               0x0001 // GPUTextureSampleType "float"
#define UNFILTERABLE_FLOAT  0x0002 // GPUTextureSampleType "unfilterable-float"
#define UINT                0x0004 // GPUTextureSampleType "uint"
#define SINT                0x0008 // GPUTextureSampleType "sint"
#define DEPTH               0x0010 // GPUTextureSampleType "depth"
#define COPY_SRC            0x0020 // "copy-src"
#define COPY_DST            0x0040 // "copy-dst"
#define RENDER              0x0080 // "RENDER_ATTACHMENT"
#define BLENDABLE           0x0100 // "blendable"
#define MULTISAMPLING       0x0200 // "multisampling"
#define RESOLVE             0x0400 // "resolve"
#define STORAGE_WO          0x0800 // "STORAGE_BINDING" write-only
#define STORAGE_RO          0x1000 // "STORAGE_BINDING" read-only
#define STORAGE_RW          0x2000 // "STORAGE_BINDING" read-write
    // clang-format on

    auto set = [&](Format format, int flags, bool supported = true)
    {
        if (flags == 0 || !supported)
        {
            return;
        }

        // Add flags depending on feature support.
        if (format == Format::BGRA8Unorm)
        {
            flags |= supportBGRA8UnormStorage ? STORAGE_WO : 0;
        }
        if (format == Format::R32Float || format == Format::RG32Float || format == Format::RGBA32Float)
        {
            flags |= supportFloat32Filterable ? FLOAT : 0;
            flags |= supportFloat32Blendable ? BLENDABLE : 0;
        }
        if (format == Format::R11G11B10Float)
        {
            flags |= supportRG11B10UfloatRenderable ? (RENDER | BLENDABLE | MULTISAMPLING | RESOLVE) : 0;
        }
        if (supportTextureFormatsTier1)
        {
            // Formats that "texture-formats-tier1" makes usable as read-only and write-only storage textures.
            switch (format)
            {
            case Format::R8Unorm:
            case Format::R8Snorm:
            case Format::R8Uint:
            case Format::R8Sint:
            case Format::RG8Unorm:
            case Format::RG8Snorm:
            case Format::RG8Uint:
            case Format::RG8Sint:
            case Format::R16Uint:
            case Format::R16Sint:
            case Format::R16Float:
            case Format::RG16Uint:
            case Format::RG16Sint:
            case Format::RG16Float:
            case Format::RGB10A2Uint:
            case Format::RGB10A2Unorm:
            case Format::R11G11B10Float:
                flags |= STORAGE_WO | STORAGE_RO;
                break;
            default:
                break;
            }
        }
        if (supportTextureFormatsTier1 &&
            (format == Format::R8Snorm || format == Format::RG8Snorm || format == Format::RGBA8Snorm))
        {
            // "texture-formats-tier1" also makes the 8-bit signed normalized formats renderable.
            flags |= RENDER | BLENDABLE | MULTISAMPLING | RESOLVE;
        }
        if (supportTextureFormatsTier2)
        {
            // Formats that "texture-formats-tier2" makes usable as read-write storage textures.
            switch (format)
            {
            case Format::R8Unorm:
            case Format::R8Uint:
            case Format::R8Sint:
            case Format::R16Uint:
            case Format::R16Sint:
            case Format::R16Float:
            case Format::RGBA8Unorm:
            case Format::RGBA8Uint:
            case Format::RGBA8Sint:
            case Format::RGBA16Uint:
            case Format::RGBA16Sint:
            case Format::RGBA16Float:
            case Format::RGBA32Uint:
            case Format::RGBA32Sint:
            case Format::RGBA32Float:
                flags |= STORAGE_RW;
                break;
            default:
                break;
            }
        }

        FormatSupport support = FormatSupport::None;
        support |= (flags & COPY_SRC) ? FormatSupport::CopySource : FormatSupport::None;
        support |= (flags & COPY_DST) ? FormatSupport::CopyDestination : FormatSupport::None;
        support |= FormatSupport::Texture;
        if (flags & RENDER)
        {
            support |= (flags & DEPTH) ? FormatSupport::DepthStencil : FormatSupport::RenderTarget;
        }
        support |= (flags & MULTISAMPLING) ? FormatSupport::Multisampling : FormatSupport::None;
        support |= (flags & BLENDABLE) ? FormatSupport::Blendable : FormatSupport::None;
        support |= (flags & RESOLVE) ? FormatSupport::Resolvable : FormatSupport::None;

        support |= FormatSupport::ShaderLoad;
        // Sampling with a filtering sampler needs sample type "float" (or "depth" for comparison samplers).
        // "unfilterable-float" formats (32-bit floats without "float32-filterable", the 16-bit normalized
        // formats) and integer formats can only be loaded.
        support |= (flags & (FLOAT | DEPTH)) ? FormatSupport::ShaderSample : FormatSupport::None;
        support |= ((flags & STORAGE_WO) || (flags & STORAGE_RW)) ? FormatSupport::ShaderUavStore : FormatSupport::None;
        support |= ((flags & STORAGE_RO) || (flags & STORAGE_RW)) ? FormatSupport::ShaderUavLoad : FormatSupport::None;

        if (translateVertexFormat(format) != WGPUVertexFormat(0))
        {
            support |= FormatSupport::VertexBuffer;
        }
        if (format == Format::R32Uint || format == Format::R16Uint)
        {
            support |= FormatSupport::IndexBuffer;
        }

        m_formatSupport[size_t(format)] = support;
    };

    // "texture-formats-tier1" adds the 16-bit normalized formats ("unfilterable-float"; render
    // attachment, blendable, multisampling, read-only and write-only storage).
    // The WASM headers have no WebGPU enum for them (see translateTextureFormat).
    const int NORM16 =
        UNFILTERABLE_FLOAT | COPY_SRC | COPY_DST | RENDER | BLENDABLE | MULTISAMPLING | STORAGE_WO | STORAGE_RO;
#if SLANG_WASM
    bool supportNorm16 = false;
#else
    bool supportNorm16 = supportTextureFormatsTier1;
#endif

    // clang-format off
    set(Format::R8Uint,         UINT | COPY_SRC | COPY_DST | RENDER | MULTISAMPLING);
    set(Format::R8Sint,         SINT | COPY_SRC | COPY_DST | RENDER | MULTISAMPLING);
    set(Format::R8Unorm,        FLOAT | UNFILTERABLE_FLOAT | COPY_SRC | COPY_DST | RENDER | BLENDABLE | MULTISAMPLING | RESOLVE);
    set(Format::R8Snorm,        FLOAT | UNFILTERABLE_FLOAT | COPY_SRC | COPY_DST);

    set(Format::RG8Uint,        UINT | COPY_SRC | COPY_DST | RENDER | MULTISAMPLING);
    set(Format::RG8Sint,        SINT | COPY_SRC | COPY_DST | RENDER | MULTISAMPLING);
    set(Format::RG8Unorm,       FLOAT | UNFILTERABLE_FLOAT | COPY_SRC | COPY_DST | RENDER | BLENDABLE | MULTISAMPLING | RESOLVE);
    set(Format::RG8Snorm,       FLOAT | UNFILTERABLE_FLOAT | COPY_SRC | COPY_DST);

    set(Format::RGBA8Uint,      UINT | COPY_SRC | COPY_DST | RENDER | MULTISAMPLING | STORAGE_WO | STORAGE_RO);
    set(Format::RGBA8Sint,      SINT | COPY_SRC | COPY_DST | RENDER | MULTISAMPLING | STORAGE_WO | STORAGE_RO);
    set(Format::RGBA8Unorm,     FLOAT | UNFILTERABLE_FLOAT | COPY_SRC | COPY_DST | RENDER | BLENDABLE | MULTISAMPLING | RESOLVE | STORAGE_WO | STORAGE_RO);
    set(Format::RGBA8UnormSrgb, FLOAT | UNFILTERABLE_FLOAT | COPY_SRC | COPY_DST | RENDER | BLENDABLE | MULTISAMPLING | RESOLVE);
    set(Format::RGBA8Snorm,     FLOAT | UNFILTERABLE_FLOAT | COPY_SRC | COPY_DST | STORAGE_WO | STORAGE_RO);

    set(Format::BGRA8Unorm,     FLOAT | UNFILTERABLE_FLOAT | COPY_SRC | COPY_DST | RENDER | BLENDABLE | MULTISAMPLING | RESOLVE);
    set(Format::BGRA8UnormSrgb, FLOAT | UNFILTERABLE_FLOAT | COPY_SRC | COPY_DST | RENDER | BLENDABLE | MULTISAMPLING | RESOLVE); // STORAGE_WO if supportBGRA8UnormStorage
    set(Format::BGRX8Unorm,     0);
    set(Format::BGRX8UnormSrgb, 0);

    set(Format::R16Uint,        UINT | COPY_SRC | COPY_DST | RENDER | MULTISAMPLING);
    set(Format::R16Sint,        SINT | COPY_SRC | COPY_DST | RENDER | MULTISAMPLING);
    set(Format::R16Unorm,       NORM16, supportNorm16);
    set(Format::R16Snorm,       NORM16, supportNorm16);
    set(Format::R16Float,       FLOAT | UNFILTERABLE_FLOAT | COPY_SRC | COPY_DST | RENDER | BLENDABLE | MULTISAMPLING | RESOLVE);

    set(Format::RG16Uint,       UINT | COPY_SRC | COPY_DST | RENDER | MULTISAMPLING);
    set(Format::RG16Sint,       SINT | COPY_SRC | COPY_DST | RENDER | MULTISAMPLING);
    set(Format::RG16Unorm,      NORM16, supportNorm16);
    set(Format::RG16Snorm,      NORM16, supportNorm16);
    set(Format::RG16Float,      FLOAT | UNFILTERABLE_FLOAT | COPY_SRC | COPY_DST | RENDER | BLENDABLE | MULTISAMPLING | RESOLVE);

    set(Format::RGBA16Uint,     UINT | COPY_SRC | COPY_DST | RENDER | MULTISAMPLING | STORAGE_WO | STORAGE_RO);
    set(Format::RGBA16Sint,     SINT | COPY_SRC | COPY_DST | RENDER | MULTISAMPLING | STORAGE_WO | STORAGE_RO);
    set(Format::RGBA16Unorm,    NORM16, supportNorm16);
    set(Format::RGBA16Snorm,    NORM16, supportNorm16);
    set(Format::RGBA16Float,    FLOAT | UNFILTERABLE_FLOAT | COPY_SRC | COPY_DST | RENDER | BLENDABLE | MULTISAMPLING | RESOLVE | STORAGE_WO | STORAGE_RO);

    set(Format::R32Uint,        UINT | COPY_SRC | COPY_DST | RENDER | STORAGE_WO | STORAGE_RO | STORAGE_RW);
    set(Format::R32Sint,        SINT | COPY_SRC | COPY_DST | RENDER | STORAGE_WO | STORAGE_RO | STORAGE_RW);
    set(Format::R32Float,       UNFILTERABLE_FLOAT | COPY_SRC | COPY_DST | RENDER | MULTISAMPLING | STORAGE_WO | STORAGE_RO | STORAGE_RW); // FLOAT if supportFloat32Filterable, BLENDABLE if supportFloat32Blendable

    set(Format::RG32Uint,       UINT | COPY_SRC | COPY_DST | RENDER | STORAGE_WO | STORAGE_RO);
    set(Format::RG32Sint,       SINT | COPY_SRC | COPY_DST | RENDER | STORAGE_WO | STORAGE_RO);
    set(Format::RG32Float,      UNFILTERABLE_FLOAT | COPY_SRC | COPY_DST | RENDER | STORAGE_WO | STORAGE_RO); // FLOAT if supportFloat32Filterable, BLENDABLE if supportFloat32Blendable

    set(Format::RGB32Uint,      0);
    set(Format::RGB32Sint,      0);
    set(Format::RGB32Float,     0);

    set(Format::RGBA32Uint,     UINT | COPY_SRC | COPY_DST | RENDER | STORAGE_WO | STORAGE_RO);
    set(Format::RGBA32Sint,     SINT | COPY_SRC | COPY_DST | RENDER | STORAGE_WO | STORAGE_RO);
    set(Format::RGBA32Float,    UNFILTERABLE_FLOAT | COPY_SRC | COPY_DST | RENDER | STORAGE_WO | STORAGE_RO); // FLOAT if supportFloat32Filterable, BLENDABLE if supportFloat32Blendable

    set(Format::R64Uint,        0);
    set(Format::R64Sint,        0);

    set(Format::BGRA4Unorm,     0);
    set(Format::B5G6R5Unorm,    0);
    set(Format::BGR5A1Unorm,    0);

    set(Format::RGB9E5Ufloat,   FLOAT | UNFILTERABLE_FLOAT | COPY_SRC | COPY_DST);
    set(Format::RGB10A2Uint,    UINT | COPY_SRC | COPY_DST | RENDER | MULTISAMPLING);
    set(Format::RGB10A2Unorm,   FLOAT | UNFILTERABLE_FLOAT | COPY_SRC | COPY_DST | RENDER | BLENDABLE | MULTISAMPLING | RESOLVE);
    set(Format::R11G11B10Float, FLOAT | UNFILTERABLE_FLOAT | COPY_SRC | COPY_DST); // RENDER | BLENDABLE | MULTISAMPLING | RESOLVE if supportRG11B10UfloatRenderable

    set(Format::D32Float,       DEPTH | COPY_SRC | RENDER | MULTISAMPLING);
    set(Format::D16Unorm,       DEPTH | UNFILTERABLE_FLOAT | COPY_SRC | COPY_DST | RENDER | MULTISAMPLING);
    set(Format::D32FloatS8Uint, DEPTH | UNFILTERABLE_FLOAT | RENDER | MULTISAMPLING, supportDepth32FloatStencil8);

    set(Format::BC1Unorm,       FLOAT | COPY_SRC | COPY_DST, supportBC);
    set(Format::BC1UnormSrgb,   FLOAT | COPY_SRC | COPY_DST, supportBC);
    set(Format::BC2Unorm,       FLOAT | COPY_SRC | COPY_DST, supportBC);
    set(Format::BC2UnormSrgb,   FLOAT | COPY_SRC | COPY_DST, supportBC);
    set(Format::BC3Unorm,       FLOAT | COPY_SRC | COPY_DST, supportBC);
    set(Format::BC3UnormSrgb,   FLOAT | COPY_SRC | COPY_DST, supportBC);
    set(Format::BC4Unorm,       FLOAT | COPY_SRC | COPY_DST, supportBC);
    set(Format::BC4Snorm,       FLOAT | COPY_SRC | COPY_DST, supportBC);
    set(Format::BC5Unorm,       FLOAT | COPY_SRC | COPY_DST, supportBC);
    set(Format::BC5Snorm,       FLOAT | COPY_SRC | COPY_DST, supportBC);
    set(Format::BC6HUfloat,     FLOAT | COPY_SRC | COPY_DST, supportBC);
    set(Format::BC6HSfloat,     FLOAT | COPY_SRC | COPY_DST, supportBC);
    set(Format::BC7Unorm,       FLOAT | COPY_SRC | COPY_DST, supportBC);
    set(Format::BC7UnormSrgb,   FLOAT | COPY_SRC | COPY_DST, supportBC);

    set(Format::ASTC4x4Unorm,     FLOAT | COPY_SRC | COPY_DST, supportASTC);
    set(Format::ASTC4x4UnormSrgb, FLOAT | COPY_SRC | COPY_DST, supportASTC);
    set(Format::ASTC6x6Unorm,     FLOAT | COPY_SRC | COPY_DST, supportASTC);
    set(Format::ASTC6x6UnormSrgb, FLOAT | COPY_SRC | COPY_DST, supportASTC);
    set(Format::ASTC8x8Unorm,     FLOAT | COPY_SRC | COPY_DST, supportASTC);
    set(Format::ASTC8x8UnormSrgb, FLOAT | COPY_SRC | COPY_DST, supportASTC);
    // clang-format on
}

Result DeviceImpl::readBuffer(IBuffer* buffer, Offset offset, Size size, void* outData)
{
    BufferImpl* bufferImpl = checked_cast<BufferImpl*>(buffer);
    if (offset + size > bufferImpl->m_desc.size)
    {
        return SLANG_FAIL;
    }

    // Copy offsets, copy sizes and mappings must be multiples of 4 bytes. Copy the enclosing aligned range,
    // which stays within the buffer as buffer sizes are padded to 4 bytes.
    Offset copyOffset = offset & ~Offset(3);
    Size copySize = math::calcAligned2(offset + size, 4) - copyOffset;

    WGPUBufferDescriptor stagingBufferDesc = {};
    stagingBufferDesc.size = copySize;
    stagingBufferDesc.usage = WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead;
    WGPUBuffer stagingBuffer = m_ctx.api.wgpuDeviceCreateBuffer(m_ctx.device, &stagingBufferDesc);
    if (!stagingBuffer)
    {
        return SLANG_FAIL;
    }
    SLANG_RHI_DEFERRED({ m_ctx.api.wgpuBufferRelease(stagingBuffer); });

    WGPUCommandEncoder encoder = m_ctx.api.wgpuDeviceCreateCommandEncoder(m_ctx.device, nullptr);
    if (!encoder)
    {
        return SLANG_FAIL;
    }
    SLANG_RHI_DEFERRED({ m_ctx.api.wgpuCommandEncoderRelease(encoder); });

    m_ctx.api
        .wgpuCommandEncoderCopyBufferToBuffer(encoder, bufferImpl->m_buffer, copyOffset, stagingBuffer, 0, copySize);
    WGPUCommandBuffer commandBuffer = m_ctx.api.wgpuCommandEncoderFinish(encoder, nullptr);
    if (!commandBuffer)
    {
        return SLANG_FAIL;
    }
    SLANG_RHI_DEFERRED({ m_ctx.api.wgpuCommandBufferRelease(commandBuffer); });

    WGPUQueue queue = m_ctx.api.wgpuDeviceGetQueue(m_ctx.device);
    SLANG_RHI_DEFERRED({ m_ctx.api.wgpuQueueRelease(queue); });
    m_ctx.api.wgpuQueueSubmit(queue, 1, &commandBuffer);

    // Mapping waits for the submitted copy into the staging buffer; no separate
    // queue-wide wait is needed.
    // Map the staging buffer
    {
        WGPUMapAsyncStatus status = WGPUMapAsyncStatus(0);
        WGPUBufferMapCallbackInfo callbackInfo = {};
        callbackInfo.mode = WGPUCallbackMode_WaitAnyOnly;
        callbackInfo.callback = [](WGPUMapAsyncStatus status_, WGPUStringView message, void* userdata1, void* userdata2)
        {
            *(WGPUMapAsyncStatus*)userdata1 = status_;
            if (status_ != WGPUMapAsyncStatus_Success)
            {
                static_cast<DeviceImpl*>(userdata2)->reportError("wgpuBufferMapAsync", message);
            }
        };
        callbackInfo.userdata1 = &status;
        callbackInfo.userdata2 = this;
        WGPUFuture future = m_ctx.api.wgpuBufferMapAsync(stagingBuffer, WGPUMapMode_Read, 0, copySize, callbackInfo);
        WGPUWaitStatus waitStatus = wgpu::wait(m_ctx, future);
        if (waitStatus != WGPUWaitStatus_Success || status != WGPUMapAsyncStatus_Success)
        {
            return SLANG_FAIL;
        }
    }
    SLANG_RHI_DEFERRED({ m_ctx.api.wgpuBufferUnmap(stagingBuffer); });

    const void* data = m_ctx.api.wgpuBufferGetConstMappedRange(stagingBuffer, 0, copySize);
    if (!data)
    {
        return SLANG_FAIL;
    }

    std::memcpy(outData, static_cast<const uint8_t*>(data) + (offset - copyOffset), size);

    return SLANG_OK;
}

Result DeviceImpl::getTextureAllocationInfo(const TextureDesc& desc, Size* outSize, Size* outAlignment)
{
    return SLANG_E_NOT_IMPLEMENTED;
}

Result DeviceImpl::getTextureRowAlignment(Format format, Size* outAlignment)
{
    *outAlignment = 256;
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
    return SLANG_E_NOT_IMPLEMENTED;
}

} // namespace rhi::wgpu
