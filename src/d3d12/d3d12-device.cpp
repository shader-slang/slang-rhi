#include "d3d12-device.h"
#include "d3d12-resource-heap.h"
#include "d3d12-backend.h"
#include "d3d12-buffer.h"
#include "d3d12-fence.h"
#include "d3d12-utils.h"
#include "d3d12-pipeline.h"
#include "d3d12-query.h"
#include "d3d12-sampler.h"
#include "d3d12-shader-object.h"
#include "d3d12-shader-object-layout.h"
#include "d3d12-shader-program.h"
#include "d3d12-shader-table.h"
#include "d3d12-surface.h"
#include "d3d12-input-layout.h"
#include "d3d12-acceleration-structure.h"

#include "aftermath.h"
#include "cooperative-vector-utils.h"
#include "enum-strings.h"

#include "core/short_vector.h"
#include "core/string.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>

namespace rhi::d3d12 {

// List of validation messages that are filtered out by default.
static const D3D12_MESSAGE_ID kFilteredValidationMessages[] = {
    D3D12_MESSAGE_ID_CLEARRENDERTARGETVIEW_MISMATCHINGCLEARVALUE,
    D3D12_MESSAGE_ID_CLEARDEPTHSTENCILVIEW_MISMATCHINGCLEARVALUE,
    D3D12_MESSAGE_ID_FENCE_ZERO_WAIT,
};

struct ShaderModelInfo
{
    D3D_SHADER_MODEL shaderModel;
    SlangCompileTarget compileTarget;
    const char* profileName;
    Feature feature;
    Capability capability;
};
// List of shader models. Do not change oldest to newest order.
static ShaderModelInfo kKnownShaderModels[] = {
#define SHADER_MODEL_INFO_DXBC(major, minor)                                                                           \
    {D3D_SHADER_MODEL_##major##_##minor,                                                                               \
     SLANG_DXBC,                                                                                                       \
     "sm_" #major "_" #minor,                                                                                          \
     Feature::SM_##major##_##minor,                                                                                    \
     Capability::_sm_##major##_##minor}
    SHADER_MODEL_INFO_DXBC(5, 1),
#undef SHADER_MODEL_INFO_DXBC
#define SHADER_MODEL_INFO_DXIL(major, minor)                                                                           \
    {(D3D_SHADER_MODEL)((major << 4) | minor),                                                                         \
     SLANG_DXIL,                                                                                                       \
     "sm_" #major "_" #minor,                                                                                          \
     Feature::SM_##major##_##minor,                                                                                    \
     Capability::_sm_##major##_##minor}
    SHADER_MODEL_INFO_DXIL(6, 0),
    SHADER_MODEL_INFO_DXIL(6, 1),
    SHADER_MODEL_INFO_DXIL(6, 2),
    SHADER_MODEL_INFO_DXIL(6, 3),
    SHADER_MODEL_INFO_DXIL(6, 4),
    SHADER_MODEL_INFO_DXIL(6, 5),
    SHADER_MODEL_INFO_DXIL(6, 6),
    SHADER_MODEL_INFO_DXIL(6, 7),
    SHADER_MODEL_INFO_DXIL(6, 8),
    SHADER_MODEL_INFO_DXIL(6, 9),
    SHADER_MODEL_INFO_DXIL(6, 10)
#undef SHADER_MODEL_INFO_DXIL
};

struct D3D12CreateDeviceAttempt
{
    D3D_FEATURE_LEVEL featureLevel;
    HRESULT result;
};

struct D3D12ShaderModelAttempt
{
    D3D_SHADER_MODEL requested;
    D3D_SHADER_MODEL detected;
    HRESULT result;
};

static const char* getAdapterTypeName(AdapterType adapterType)
{
    switch (adapterType)
    {
    case AdapterType::Discrete:
        return "discrete";
    case AdapterType::Integrated:
        return "integrated";
    case AdapterType::Software:
        return "software";
    case AdapterType::Unknown:
        return "unknown";
    }
    return "unknown";
}

static const char* getFeatureLevelName(D3D_FEATURE_LEVEL featureLevel)
{
    switch (featureLevel)
    {
    case D3D_FEATURE_LEVEL_12_2:
        return "D3D_FEATURE_LEVEL_12_2";
    case D3D_FEATURE_LEVEL_12_1:
        return "D3D_FEATURE_LEVEL_12_1";
    case D3D_FEATURE_LEVEL_12_0:
        return "D3D_FEATURE_LEVEL_12_0";
    case D3D_FEATURE_LEVEL_11_1:
        return "D3D_FEATURE_LEVEL_11_1";
    case D3D_FEATURE_LEVEL_11_0:
        return "D3D_FEATURE_LEVEL_11_0";
    default:
        return "D3D_FEATURE_LEVEL_UNKNOWN";
    }
}

static const char* getShaderModelName(D3D_SHADER_MODEL shaderModel)
{
    for (const ShaderModelInfo& info : kKnownShaderModels)
    {
        if (info.shaderModel == shaderModel)
            return info.profileName;
    }
    return "unknown";
}

static std::string formatAdapterLUID(const AdapterLUID& luid)
{
    char buffer[sizeof(AdapterLUID::luid) * 2 + 1];
    for (size_t i = 0; i < sizeof(AdapterLUID::luid); ++i)
    {
        snprintf(buffer + i * 2, 3, "%02x", uint32_t(luid.luid[i]));
    }
    return std::string(buffer);
}

static void appendFormatLine(std::string& message, const char* format, ...)
{
    char buffer[1024];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    message += buffer;
}

static void appendShaderModelAttempts(
    std::string& message,
    const D3D12ShaderModelAttempt* attempts,
    size_t attemptCount
)
{
    for (size_t i = 0; i < attemptCount; ++i)
    {
        const D3D12ShaderModelAttempt& attempt = attempts[i];
        appendFormatLine(
            message,
            "  - requested %s (0x%04x): %s (0x%08x), detected %s (0x%04x)\n",
            getShaderModelName(attempt.requested),
            uint32_t(attempt.requested),
            getHRESULTName(attempt.result),
            uint32_t(attempt.result),
            getShaderModelName(attempt.detected),
            uint32_t(attempt.detected)
        );
    }
}

static void reportD3D12DeviceCreationFailure(
    DeviceImpl* device,
    const AdapterImpl* adapter,
    int64_t adapterIndex,
    const D3D12CreateDeviceAttempt* attempts,
    size_t attemptCount
)
{
    std::string message = "D3D12CreateDevice failed.\n";
    if (adapter)
    {
        const AdapterInfo& info = adapter->m_info;
        appendFormatLine(
            message,
            "Selected adapter: index=%lld, name=\"%s\", type=%s, vendorID=0x%04x, deviceID=0x%04x, LUID=%s\n",
            static_cast<long long>(adapterIndex),
            info.name,
            getAdapterTypeName(info.adapterType),
            info.vendorID,
            info.deviceID,
            formatAdapterLUID(info.luid).c_str()
        );
    }
    else
    {
        message += "Selected adapter: <none>\n";
    }

    message += "Feature-level attempts:\n";
    for (size_t i = 0; i < attemptCount; ++i)
    {
        const D3D12CreateDeviceAttempt& attempt = attempts[i];
        appendFormatLine(
            message,
            "  - %s (0x%04x): %s (0x%08x)\n",
            getFeatureLevelName(attempt.featureLevel),
            uint32_t(attempt.featureLevel),
            getHRESULTName(attempt.result),
            uint32_t(attempt.result)
        );
    }
    message += "Shader model probing: unavailable because no D3D12 device was created.\n";
    device->handleMessage(DebugMessageType::Error, DebugMessageSource::Driver, message.c_str());
}

inline int getShaderModelFromProfileName(const char* name)
{
    if (!name)
    {
        return -1;
    }

    std::string_view nameStr(name);

    for (int i = 0; i < SLANG_COUNT_OF(kKnownShaderModels); ++i)
    {
        std::string_view versionStr(kKnownShaderModels[i].profileName + 3);
        if (string::ends_with(nameStr, versionStr))
        {
            return kKnownShaderModels[i].shaderModel;
        }
    }
    return -1;
}

static void validationMessageCallback(
    D3D12_MESSAGE_CATEGORY Category,
    D3D12_MESSAGE_SEVERITY Severity,
    D3D12_MESSAGE_ID ID,
    LPCSTR pDescription,
    void* pContext
)
{
    for (size_t i = 0; i < SLANG_COUNT_OF(kFilteredValidationMessages); ++i)
        if (ID == kFilteredValidationMessages[i])
            return;

    DeviceImpl* device = static_cast<DeviceImpl*>(pContext);

    DebugMessageType type = DebugMessageType::Info;
    switch (Severity)
    {
    case D3D12_MESSAGE_SEVERITY_CORRUPTION:
    case D3D12_MESSAGE_SEVERITY_ERROR:
        type = DebugMessageType::Error;
        break;
    case D3D12_MESSAGE_SEVERITY_WARNING:
        type = DebugMessageType::Warning;
        break;
    case D3D12_MESSAGE_SEVERITY_INFO:
    case D3D12_MESSAGE_SEVERITY_MESSAGE:
        type = DebugMessageType::Info;
        break;
    }

    device->m_debugCallback->handleMessage(type, DebugMessageSource::Driver, pDescription);
}

#if SLANG_RHI_ENABLE_NVAPI
// Raytracing validation callback
static void __stdcall raytracingValidationMessageCallback(
    void* userData,
    NVAPI_D3D12_RAYTRACING_VALIDATION_MESSAGE_SEVERITY severity,
    const char* messageCode,
    const char* message,
    const char* messageDetails
)
{
    DeviceImpl* device = static_cast<DeviceImpl*>(userData);
    DebugMessageType type = DebugMessageType::Info;
    switch (severity)
    {
    case NVAPI_D3D12_RAYTRACING_VALIDATION_MESSAGE_SEVERITY_ERROR:
        type = DebugMessageType::Error;
        break;
    case NVAPI_D3D12_RAYTRACING_VALIDATION_MESSAGE_SEVERITY_WARNING:
        type = DebugMessageType::Warning;
        break;
    default:
        return;
    }

    char msg[4096];
    int msgSize = snprintf(msg, sizeof(msg), "[%s] %s\n%s", messageCode, message, messageDetails);
    if (msgSize < 0)
        return;
    else if (msgSize >= int(sizeof(msg)))
        msg[sizeof(msg) - 1] = 0;

    device->m_debugCallback->handleMessage(type, DebugMessageSource::Driver, msg);
}
#endif // SLANG_RHI_ENABLE_NVAPI

inline Result DeviceImpl::setupDebugLayer(SharedLibraryHandle d3dModule)
{
    // Tracks the `DebugLayers` state for D3D12 since this
    // state is persistent across devices/factory objects.
    // This state does not mirror `getDebugLayerOptions()` since
    // D3D12 debug layer state is only hinted at by `getDebugLayerOptions()`.
    static DebugLayerOptions activeDebugLayers = {};

    // Only interact with `ID3D12Debug` if we enabled or previously enabled debug layers.
    if (getRHI()->isDebugLayersEnabled() || activeDebugLayers.isDebugLayersEnabled())
    {
        if (!m_D3D12GetDebugInterface)
            m_D3D12GetDebugInterface =
                (PFN_D3D12_GET_DEBUG_INTERFACE)findSymbolAddressByName(d3dModule, "D3D12GetDebugInterface");

        bool debugLayersRequired = getRHI()->getDebugLayerOptions().required;

        // With our vulkan backend we fail to create a valid VkInstance and return SLANG_FAIL.
        // We will keep consistent with this failure.
        if (!m_D3D12GetDebugInterface)
        {
            printMessage(
                debugLayersRequired ? DebugMessageType::Error : DebugMessageType::Warning,
                DebugMessageSource::Layer,
                "Debug layers requested but D3D12GetDebugInterface is not available.\n"
            );
            return debugLayersRequired ? SLANG_FAIL : SLANG_OK;
        }

        if (SLANG_SUCCEEDED(m_D3D12GetDebugInterface(IID_PPV_ARGS(m_dxDebug.writeRef()))))
        {
            // If debug layers are signaled to be disabled we know the debug-layers were previously enabled
            if (getRHI()->isDebugLayersEnabled() == false)
            {
                ComPtr<ID3D12Debug4> debug4;
                if (SLANG_SUCCEEDED(m_dxDebug->QueryInterface(debug4.writeRef())))
                {
                    activeDebugLayers.coreValidation = false;
                    debug4->DisableDebugLayer();
                }
                else
                {
                    printMessage(
                        debugLayersRequired ? DebugMessageType::Error : DebugMessageType::Warning,
                        DebugMessageSource::Layer,
                        "Unable to disable the previously enabled debug layers.\n"
                    );
                    return debugLayersRequired ? SLANG_FAIL : SLANG_OK;
                }
            }
            // If debug layers are signaled to be enabled, enable them if not done already
            else if (!activeDebugLayers.coreValidation)
            {
                activeDebugLayers.coreValidation = true;
                m_dxDebug->EnableDebugLayer();
            }
        }
        else
        {
            printMessage(
                debugLayersRequired ? DebugMessageType::Error : DebugMessageType::Warning,
                DebugMessageSource::Layer,
                "Debug layers requested but not available.\n"
            );
            return debugLayersRequired ? SLANG_FAIL : SLANG_OK;
        }

        auto willGPUAssistedValidationBeEnabled = getRHI()->getDebugLayerOptions().GPUAssistedValidation;
        // If there is a GPUAssistedValidation option mismatch between
        // the last created device and our Slang RHI instance, then
        // change the global state of GPUAssistedValidation.
        if (activeDebugLayers.GPUAssistedValidation != willGPUAssistedValidationBeEnabled)
        {
            ComPtr<ID3D12Debug1> debug1;
            if (SLANG_SUCCEEDED(m_dxDebug->QueryInterface(debug1.writeRef())))
            {
                debug1->SetEnableGPUBasedValidation(willGPUAssistedValidationBeEnabled);
                activeDebugLayers.GPUAssistedValidation = willGPUAssistedValidationBeEnabled;
            }
            else
            {
                printMessage(
                    debugLayersRequired ? DebugMessageType::Error : DebugMessageType::Warning,
                    DebugMessageSource::Layer,
                    "GPU based validation requested but not available.\n"
                );
                return debugLayersRequired ? SLANG_FAIL : SLANG_OK;
            }
        }
    }
    return SLANG_OK;
}

Result DeviceImpl::initialize(const DeviceDesc& desc, BackendImpl* backend)
{
    SLANG_RETURN_ON_FAIL(Device::initialize(desc));

    // Rather than statically link against D3D, we load it dynamically.
    SharedLibraryHandle d3dModule;
#if SLANG_WINDOWS_FAMILY
    const char* libName = "d3d12";
#else
    const char* libName = "libvkd3d-proton-d3d12.so";
#endif
    if (SLANG_FAILED(loadSharedLibrary(libName, d3dModule)))
    {
        printError("Failed to load '%s'\n", libName);
        return SLANG_FAIL;
    }

    // Process chained descs
    const D3D12DeviceExtendedDesc* extendedDesc = nullptr;
    for (const ChainedStructHeader* header = static_cast<const ChainedStructHeader*>(desc.next); header;
         header = static_cast<const ChainedStructHeader*>(header->next))
    {
        switch (header->type)
        {
        case StructType::D3D12DeviceExtendedDesc:
            extendedDesc = reinterpret_cast<const D3D12DeviceExtendedDesc*>(header);
            break;
        case StructType::D3D12ExperimentalFeaturesDesc:
            processExperimentalFeaturesDesc(d3dModule, reinterpret_cast<const D3D12ExperimentalFeaturesDesc*>(header));
            break;
        default:
            break;
        }
    }

    // Copy the root parameter shader attribute name for later use.
    if (extendedDesc && extendedDesc->rootParameterShaderAttributeName)
    {
        m_rootParameterShaderAttributeNameBuffer = extendedDesc->rootParameterShaderAttributeName;
        m_rootParameterShaderAttributeName = m_rootParameterShaderAttributeNameBuffer.c_str();
    }

    if (!SLANG_SUCCEEDED(setupDebugLayer(d3dModule)))
        return SLANG_FAIL;

    // Get D3D12 entry points.
    {
        m_D3D12CreateDevice = (PFN_D3D12_CREATE_DEVICE)loadProc(d3dModule, "D3D12CreateDevice");
        if (!m_D3D12CreateDevice)
        {
            return SLANG_FAIL;
        }
        m_D3D12SerializeRootSignature =
            (PFN_D3D12_SERIALIZE_ROOT_SIGNATURE)loadProc(d3dModule, "D3D12SerializeRootSignature");
        if (!m_D3D12SerializeRootSignature)
        {
            return SLANG_FAIL;
        }

        m_D3D12SerializeVersionedRootSignature =
            (PFN_D3D12_SERIALIZE_VERSIONED_ROOT_SIGNATURE)loadProc(d3dModule, "D3D12SerializeVersionedRootSignature");
        if (!m_D3D12SerializeVersionedRootSignature)
        {
            return SLANG_FAIL;
        }
    }

    // Get PIX entry points.
    {
        HMODULE pixModule = LoadLibraryW(L"WinPixEventRuntime.dll");
        if (pixModule)
        {
            m_BeginEventOnCommandList =
                (PFN_BeginEventOnCommandList)GetProcAddress(pixModule, "PIXBeginEventOnCommandList");
            m_EndEventOnCommandList = (PFN_EndEventOnCommandList)GetProcAddress(pixModule, "PIXEndEventOnCommandList");
            m_SetMarkerOnCommandList =
                (PFN_SetMarkerOnCommandList)GetProcAddress(pixModule, "PIXSetMarkerOnCommandList");
        }
    }

#if SLANG_RHI_ENABLE_AFTERMATH
    // Aftermath crash dump needs to be enabled before device.
    if (desc.enableAftermath)
    {
        AftermathCrashDumper::getOrCreate();
    }
#endif

    m_dxgiFactory = getDXGIFactory(getRHI()->getDebugLayerOptions(), this);
    const AdapterImpl* adapter = nullptr;

    if (!desc.existingDeviceHandles.handles[0])
    {
        SLANG_RETURN_ON_FAIL(selectAdapter(this, backend->getAdapters(), desc, adapter));
        m_dxgiAdapter = adapter->m_dxgiAdapter;

        const D3D_FEATURE_LEVEL featureLevels[] =
            {D3D_FEATURE_LEVEL_12_2, D3D_FEATURE_LEVEL_12_1, D3D_FEATURE_LEVEL_12_0};
        D3D12CreateDeviceAttempt createDeviceAttempts[SLANG_COUNT_OF(featureLevels)] = {};
        size_t createDeviceAttemptCount = 0;
        for (auto featureLevel : featureLevels)
        {
            HRESULT result = m_D3D12CreateDevice(m_dxgiAdapter, featureLevel, IID_PPV_ARGS(m_device.writeRef()));
            createDeviceAttempts[createDeviceAttemptCount++] = {featureLevel, result};
            if (SUCCEEDED(result))
            {
                break;
            }
        }
        if (!m_device)
        {
            auto adapters = backend->getAdapters();
            int64_t adapterIndex = -1;
            if (adapter && adapters.data())
                adapterIndex = adapter - adapters.data();
            reportD3D12DeviceCreationFailure(
                this,
                adapter,
                adapterIndex,
                createDeviceAttempts,
                createDeviceAttemptCount
            );
            return SLANG_FAIL;
        }
    }
    else
    {
        if (desc.existingDeviceHandles.handles[0].type != NativeHandleType::D3D12Device)
        {
            return SLANG_FAIL;
        }
        m_device = (ID3D12Device*)desc.existingDeviceHandles.handles[0].value;
        AdapterLUID luid = getAdapterLUID(m_device->GetAdapterLuid());
        auto it = std::find_if(
            backend->getAdapters().begin(),
            backend->getAdapters().end(),
            [&](const AdapterImpl& a)
            {
                return luid == a.m_info.luid;
            }
        );
        if (it == backend->getAdapters().end())
        {
            return SLANG_FAIL;
        }
        adapter = &*it;
        m_dxgiAdapter = adapter->m_dxgiAdapter;
    }

    // Query for ID3D12Device5 interface.
    m_device->QueryInterface<ID3D12Device5>(m_device5.writeRef());

#if SLANG_RHI_D3D12_HAS_CHECK_FEATURE_SUPPORT1
    // Use CheckFeatureSupport1 for feature queries if the runtime supports it. It fails if the SDK version is newer
    // than the runtime, which the application selects, so pass the older of the two.
    if (SLANG_SUCCEEDED(m_device->QueryInterface<ID3D12Device16>(m_device16.writeRef())))
    {
        m_featureSupportSDKVersion = D3D12_SDK_VERSION;
        ComPtr<ID3D12DeviceConfiguration> deviceConfiguration;
        if (SLANG_SUCCEEDED(m_device->QueryInterface<ID3D12DeviceConfiguration>(deviceConfiguration.writeRef())))
        {
            m_featureSupportSDKVersion =
                std::min<UINT>(m_featureSupportSDKVersion, deviceConfiguration->GetDesc().SDKVersion);
        }
    }
#endif

    if (getRHI()->isDebugLayersEnabled() && m_dxDebug)
    {
        ComPtr<ID3D12InfoQueue> infoQueue;
        if (SLANG_SUCCEEDED(m_device->QueryInterface(infoQueue.writeRef())))
        {
            // Make break
            infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, true);
            if (extendedDesc && extendedDesc->debugBreakOnD3D12Error)
            {
                infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, true);
            }
            D3D12_INFO_QUEUE_FILTER f = {};
            f.DenyList.NumIDs = (UINT)SLANG_COUNT_OF(kFilteredValidationMessages);
            f.DenyList.pIDList = (D3D12_MESSAGE_ID*)kFilteredValidationMessages;
            infoQueue->AddStorageFilterEntries(&f);

            // Apparently there is a problem with sm 6.3 with spurious errors, with debug layer
            // enabled
            D3D12_FEATURE_DATA_SHADER_MODEL featureShaderModel;
            featureShaderModel.HighestShaderModel = D3D_SHADER_MODEL_6_3;
            SLANG_SUCCEEDED(
                checkFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &featureShaderModel, sizeof(featureShaderModel))
            );

            if (featureShaderModel.HighestShaderModel >= D3D_SHADER_MODEL_6_3)
            {
                // Filter out any messages that cause issues
                // TODO: Remove this when the debug layers work properly
                D3D12_MESSAGE_ID messageIds[] = {
                    // When the debug layer is enabled this error is triggered sometimes after a
                    // CopyDescriptorsSimple call The failed check validates that the source and
                    // destination ranges of the copy do not overlap. The check assumes descriptor
                    // handles are pointers to memory, but this is not always the case and the check
                    // fails (even though everything is okay).
                    D3D12_MESSAGE_ID_COPY_DESCRIPTORS_INVALID_RANGES,
                };

                // We filter INFO messages because they are way too many
                D3D12_MESSAGE_SEVERITY severities[] = {D3D12_MESSAGE_SEVERITY_INFO};

                D3D12_INFO_QUEUE_FILTER infoQueueFilter = {};
                infoQueueFilter.DenyList.NumSeverities = SLANG_COUNT_OF(severities);
                infoQueueFilter.DenyList.pSeverityList = severities;
                infoQueueFilter.DenyList.NumIDs = SLANG_COUNT_OF(messageIds);
                infoQueueFilter.DenyList.pIDList = messageIds;

                infoQueue->PushStorageFilter(&infoQueueFilter);
            }
        }
        ComPtr<ID3D12InfoQueue1> infoQueue1;
        if (SLANG_SUCCEEDED(m_device->QueryInterface(infoQueue1.writeRef())))
        {
            if (SLANG_FAILED(infoQueue1->RegisterMessageCallback(
                    validationMessageCallback,
                    D3D12_MESSAGE_CALLBACK_FLAG_NONE,
                    this,
                    &m_validationMessageCallbackCookie
                )))
            {
                printWarning("Failed to register D3D12 validation message callback.");
            }
        }
    }

#if SLANG_RHI_ENABLE_AFTERMATH
    if (desc.enableAftermath)
    {
        if (getRHI()->isDebugLayersEnabled())
        {
            printWarning("Aftermath cannot be used with D3D12 debug layers enabled.");
        }
        else
        {
            // Initialize Aftermath for this device.
            uint32_t aftermathFlags = 0;
            if (is_set(desc.aftermathFlags, AftermathFlags::Minimum))
                aftermathFlags = GFSDK_Aftermath_FeatureFlags_Minimum;
            if (is_set(desc.aftermathFlags, AftermathFlags::EnableMarkers))
                aftermathFlags |= GFSDK_Aftermath_FeatureFlags_EnableMarkers;
            if (is_set(desc.aftermathFlags, AftermathFlags::EnableResourceTracking))
                aftermathFlags |= GFSDK_Aftermath_FeatureFlags_EnableResourceTracking;
            if (is_set(desc.aftermathFlags, AftermathFlags::CallStackCapturing))
                aftermathFlags |= GFSDK_Aftermath_FeatureFlags_CallStackCapturing;
            if (is_set(desc.aftermathFlags, AftermathFlags::GenerateShaderDebugInfo))
                aftermathFlags |= GFSDK_Aftermath_FeatureFlags_GenerateShaderDebugInfo;
            if (is_set(desc.aftermathFlags, AftermathFlags::EnableShaderErrorReporting))
                aftermathFlags |= GFSDK_Aftermath_FeatureFlags_EnableShaderErrorReporting;

            GFSDK_Aftermath_Result initResult =
                GFSDK_Aftermath_DX12_Initialize(GFSDK_Aftermath_Version_API, aftermathFlags, m_device);

            if (GFSDK_Aftermath_SUCCEED(initResult))
            {
                m_aftermathCrashDumper = AftermathCrashDumper::getOrCreate();
            }
            else
            {
                printWarning("Failed to initialize Aftermath: %d\n", int(initResult));
            }
        }
    }
#else
    if (desc.enableAftermath)
    {
        printWarning("Aftermath requested but not enabled in build.\n");
    }
#endif
    // Initialize D3D12 Memory Allocator.
    {
        D3D12MA::ALLOCATOR_DESC allocatorDesc = {};
        allocatorDesc.Flags = D3D12MA::ALLOCATOR_FLAGS(D3D12MA_RECOMMENDED_ALLOCATOR_FLAGS);
        allocatorDesc.pDevice = m_device.get();
        allocatorDesc.pAdapter = m_dxgiAdapter.get();
        SLANG_D3D_RETURN_ON_FAIL_REPORT(D3D12MA::CreateAllocator(&allocatorDesc, m_allocator.writeRef()), this);
    }

    // Initialize descriptor heaps.
    {
        SLANG_RETURN_ON_FAIL(
            CPUDescriptorHeap::create(
                m_device,
                D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                16 * 1024,
                m_cpuCbvSrvUavHeap.writeRef()
            )
        );
        SLANG_RETURN_ON_FAIL(
            CPUDescriptorHeap::create(m_device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 4 * 1024, m_cpuRtvHeap.writeRef())
        );
        SLANG_RETURN_ON_FAIL(
            CPUDescriptorHeap::create(m_device, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 4 * 1024, m_cpuDsvHeap.writeRef())
        );
        SLANG_RETURN_ON_FAIL(
            CPUDescriptorHeap::create(
                m_device,
                D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER,
                4 * 1024,
                m_cpuSamplerHeap.writeRef()
            )
        );

        SLANG_RETURN_ON_FAIL(
            GPUDescriptorHeap::create(
                m_device,
                D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                1000000,
                16 * 1024,
                m_gpuCbvSrvUavHeap.writeRef()
            )
        );
        SLANG_RETURN_ON_FAIL(
            GPUDescriptorHeap::create(
                m_device,
                D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER,
                2048,
                2048,
                m_gpuSamplerHeap.writeRef()
            )
        );
    }

    // Allocate a D3D12 "command signature" object that matches the behavior
    // of a D3D11-style `DrawInstancedIndirect` operation.
    {
        D3D12_INDIRECT_ARGUMENT_DESC args;
        args.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;

        D3D12_COMMAND_SIGNATURE_DESC signatureDesc;
        signatureDesc.ByteStride = sizeof(D3D12_DRAW_ARGUMENTS);
        signatureDesc.NumArgumentDescs = 1;
        signatureDesc.pArgumentDescs = &args;
        signatureDesc.NodeMask = 0;

        SLANG_D3D_RETURN_ON_FAIL_REPORT(
            m_device
                ->CreateCommandSignature(&signatureDesc, nullptr, IID_PPV_ARGS(drawIndirectCmdSignature.writeRef())),
            this
        );
    }

    // Allocate a D3D12 "command signature" object that matches the behavior
    // of a D3D11-style `DrawIndexedInstancedIndirect` operation.
    {
        D3D12_INDIRECT_ARGUMENT_DESC args;
        args.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;

        D3D12_COMMAND_SIGNATURE_DESC signatureDesc;
        signatureDesc.ByteStride = sizeof(D3D12_DRAW_INDEXED_ARGUMENTS);
        signatureDesc.NumArgumentDescs = 1;
        signatureDesc.pArgumentDescs = &args;
        signatureDesc.NodeMask = 0;

        SLANG_D3D_RETURN_ON_FAIL_REPORT(
            m_device->CreateCommandSignature(
                &signatureDesc,
                nullptr,
                IID_PPV_ARGS(drawIndexedIndirectCmdSignature.writeRef())
            ),
            this
        );
    }

    // Allocate a D3D12 "command signature" object that matches the behavior
    // of a D3D11-style `Dispatch` operation.
    {
        D3D12_INDIRECT_ARGUMENT_DESC args;
        args.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;

        D3D12_COMMAND_SIGNATURE_DESC signatureDesc;
        signatureDesc.ByteStride = sizeof(D3D12_DISPATCH_ARGUMENTS);
        signatureDesc.NumArgumentDescs = 1;
        signatureDesc.pArgumentDescs = &args;
        signatureDesc.NodeMask = 0;

        SLANG_D3D_RETURN_ON_FAIL_REPORT(
            m_device->CreateCommandSignature(
                &signatureDesc,
                nullptr,
                IID_PPV_ARGS(dispatchIndirectCmdSignature.writeRef())
            ),
            this
        );
    }

    // Initialize device info.
    {
        m_info.deviceType = DeviceType::D3D12;
        m_info.apiName = "D3D12";
    }

    // Query adapter name & LUID.
    {
        DXGI_ADAPTER_DESC adapterDesc;
        m_dxgiAdapter->GetDesc(&adapterDesc);
        m_adapterName = string::from_wstring(adapterDesc.Description);
        m_info.adapterName = m_adapterName.data();
        m_info.adapterLUID = getAdapterLUID(adapterDesc.AdapterLuid);
    }

    // Query device limits.
    {
        DeviceLimits limits = {};
        limits.maxBufferSize = 0x80000000ull; // Assume 2GB
        limits.maxTextureDimension1D = D3D12_REQ_TEXTURE1D_U_DIMENSION;
        limits.maxTextureDimension2D = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
        limits.maxTextureDimension3D = D3D12_REQ_TEXTURE3D_U_V_OR_W_DIMENSION;
        limits.maxTextureDimensionCube = D3D12_REQ_TEXTURECUBE_DIMENSION;
        limits.maxTextureLayers = D3D12_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION;

        limits.maxVertexInputElements = D3D12_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT;
        limits.maxVertexInputElementOffset = 256; // TODO
        limits.maxVertexStreams = D3D12_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT;
        limits.maxVertexStreamStride = D3D12_REQ_MULTI_ELEMENT_STRUCTURE_SIZE_IN_BYTES;

        limits.maxComputeThreadsPerGroup = D3D12_CS_THREAD_GROUP_MAX_THREADS_PER_GROUP;
        limits.maxComputeThreadGroupSize[0] = D3D12_CS_THREAD_GROUP_MAX_X;
        limits.maxComputeThreadGroupSize[1] = D3D12_CS_THREAD_GROUP_MAX_Y;
        limits.maxComputeThreadGroupSize[2] = D3D12_CS_THREAD_GROUP_MAX_Z;
        limits.maxComputeDispatchThreadGroups[0] = D3D12_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION;
        limits.maxComputeDispatchThreadGroups[1] = D3D12_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION;
        limits.maxComputeDispatchThreadGroups[2] = D3D12_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION;

        limits.maxViewports = D3D12_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
        limits.maxViewportDimensions[0] = D3D12_VIEWPORT_BOUNDS_MAX;
        limits.maxViewportDimensions[1] = D3D12_VIEWPORT_BOUNDS_MAX;
        limits.maxFramebufferDimensions[0] = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
        limits.maxFramebufferDimensions[1] = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
        limits.maxFramebufferDimensions[2] = 1;

        limits.maxShaderVisibleSamplers = D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE;

        m_info.limits = limits;
    }

    // Initialize features & capabilities.
    bool isSoftwareDevice = adapter->m_info.adapterType == AdapterType::Software;
    addFeature(isSoftwareDevice ? Feature::SoftwareDevice : Feature::HardwareDevice);
    addFeature(Feature::ParameterBlock);
    addFeature(Feature::Surface);
    addFeature(Feature::PipelineCache);
    addFeature(Feature::Rasterization);
    addFeature(Feature::ViewportArrayIndex);
    addFeature(Feature::CustomBorderColor);
    addFeature(Feature::TimestampQuery);
    addFeature(Feature::TimestampCalibration);

    addCapability(Capability::hlsl);

    D3D12_FEATURE_DATA_SHADER_MODEL shaderModelData = {};
    D3D12ShaderModelAttempt shaderModelAttempts[SLANG_COUNT_OF(kKnownShaderModels) + 1] = {};
    size_t shaderModelAttemptCount = 0;
    bool shaderModelDetected = false;

    {
        // CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL) can fail if the runtime/driver does not yet know the
        // specified highest shader model. Therefore we assemble a list of shader models to check and
        // walk it from highest to lowest to find the supported shader model.
        short_vector<D3D_SHADER_MODEL> shaderModels;
        if (extendedDesc && extendedDesc->highestShaderModel != 0)
            shaderModels.push_back((D3D_SHADER_MODEL)extendedDesc->highestShaderModel);
        for (int i = SLANG_COUNT_OF(kKnownShaderModels) - 1; i >= 0; --i)
            shaderModels.push_back(kKnownShaderModels[i].shaderModel);
        for (D3D_SHADER_MODEL shaderModel : shaderModels)
        {
            shaderModelData.HighestShaderModel = shaderModel;
            HRESULT result = checkFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shaderModelData, sizeof(shaderModelData));
            shaderModelAttempts[shaderModelAttemptCount++] =
                D3D12ShaderModelAttempt{shaderModel, shaderModelData.HighestShaderModel, result};
            if (SLANG_SUCCEEDED(result))
            {
                shaderModelDetected = true;
                break;
            }
        }
    }
    {
        D3D12_FEATURE_DATA_D3D12_OPTIONS options;
        if (SLANG_SUCCEEDED(checkFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options))))
        {
            // Check double precision support
            if (options.DoublePrecisionFloatShaderOps)
            {
                addFeature(Feature::Double);
            }

            // Check conservative-rasterization support
            auto conservativeRasterTier = options.ConservativeRasterizationTier;
            if (conservativeRasterTier == D3D12_CONSERVATIVE_RASTERIZATION_TIER_3)
            {
                addFeature(Feature::ConservativeRasterization);
                addFeature(Feature::ConservativeRasterization1);
                addFeature(Feature::ConservativeRasterization2);
                addFeature(Feature::ConservativeRasterization3);
            }
            else if (conservativeRasterTier == D3D12_CONSERVATIVE_RASTERIZATION_TIER_2)
            {
                addFeature(Feature::ConservativeRasterization1);
                addFeature(Feature::ConservativeRasterization2);
            }
            else if (conservativeRasterTier == D3D12_CONSERVATIVE_RASTERIZATION_TIER_1)
            {
                addFeature(Feature::ConservativeRasterization1);
            }

            // Check rasterizer ordered views support
            if (options.ROVsSupported)
            {
                addFeature(Feature::RasterizerOrderedViews);
            }

            // Check for bindless resources support
            if (options.ResourceBindingTier == D3D12_RESOURCE_BINDING_TIER_3 &&
                shaderModelData.HighestShaderModel >= D3D_SHADER_MODEL_6_6)
            {
                addFeature(Feature::Bindless);
            }

            m_resourceHeapTier = options.ResourceHeapTier;
        }
        addFeature(Feature::ResourceHeaps);
        addFeature(Feature::ResourceAliasing);
    }
    {
        D3D12_FEATURE_DATA_D3D12_OPTIONS1 options = {};
        if (SLANG_SUCCEEDED(checkFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS1, &options, sizeof(options))))
        {
            // Check wave operations support
            if (options.WaveOps)
            {
                addFeature(Feature::WaveOps);
                m_info.limits.minWaveSize = options.WaveLaneCountMin;
                m_info.limits.maxWaveSize = options.WaveLaneCountMax;
            }
            if (options.Int64ShaderOps)
            {
                addFeature(Feature::Int64);
            }
        }
    }
    {
        D3D12_FEATURE_DATA_D3D12_OPTIONS2 options;
        if (SLANG_SUCCEEDED(checkFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS2, &options, sizeof(options))))
        {
            // Check programmable sample positions support
            switch (options.ProgrammableSamplePositionsTier)
            {
            case D3D12_PROGRAMMABLE_SAMPLE_POSITIONS_TIER_1:
                addFeature(Feature::ProgrammableSamplePositions1);
                break;
            case D3D12_PROGRAMMABLE_SAMPLE_POSITIONS_TIER_2:
                addFeature(Feature::ProgrammableSamplePositions1);
                addFeature(Feature::ProgrammableSamplePositions2);
                break;
            default:
                break;
            }
        }
    }
    {
        D3D12_FEATURE_DATA_D3D12_OPTIONS3 options;
        if (SLANG_SUCCEEDED(checkFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS3, &options, sizeof(options))))
        {
            // Check barycentrics support
            if (options.BarycentricsSupported)
            {
                addFeature(Feature::Barycentrics);
            }
            // Check multi view support
            if (options.ViewInstancingTier >= D3D12_VIEW_INSTANCING_TIER_3)
            {
                addFeature(Feature::MultiView);
            }
        }
    }
    {
        D3D12_FEATURE_DATA_D3D12_OPTIONS4 options;
        if (SLANG_SUCCEEDED(checkFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS4, &options, sizeof(options))))
        {
            if (options.Native16BitShaderOpsSupported)
            {
                addFeature(Feature::Half);
                addFeature(Feature::Int16);
            }
        }
    }
    {
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 options;
        if (SLANG_SUCCEEDED(checkFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options, sizeof(options))))
        {
            // Check ray tracing support
            if (options.RaytracingTier >= D3D12_RAYTRACING_TIER_1_0)
            {
                addFeature(Feature::AccelerationStructure);
                addFeature(Feature::RayTracing);
            }
            // Check ray query support
            if (options.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1)
            {
                addFeature(Feature::RayQuery);
            }
            if (options.RaytracingTier >= D3D12_RAYTRACING_TIER_1_2)
            {
                addFeature(Feature::OpacityMicromap);
            }
        }
    }
    {
        D3D12_FEATURE_DATA_D3D12_OPTIONS6 options;
        if (SLANG_SUCCEEDED(checkFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS6, &options, sizeof(options))))
        {
            // Check fragment shading rate support
            if (options.VariableShadingRateTier >= D3D12_VARIABLE_SHADING_RATE_TIER_2)
            {
                addFeature(Feature::FragmentShadingRate);
            }
        }
    }
    {
        D3D12_FEATURE_DATA_D3D12_OPTIONS7 options;
        if (SLANG_SUCCEEDED(checkFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS7, &options, sizeof(options))))
        {
            // Check mesh shader support
            if (options.MeshShaderTier >= D3D12_MESH_SHADER_TIER_1)
            {
                addFeature(Feature::MeshShader);
            }
            // Check sampler feedback support
            if (options.SamplerFeedbackTier >= D3D12_SAMPLER_FEEDBACK_TIER_1_0)
            {
                addFeature(Feature::SamplerFeedback);
            }
        }
    }

    bool nvapiCooperativeVectorSupported = false;

    // Initialize NVAPI
#if SLANG_RHI_ENABLE_NVAPI
    {
        if (adapter->isNVIDIA() && SLANG_SUCCEEDED(NVAPIUtil::initialize()))
        {
            m_nvapiEnabled = true;
            m_nvapiShaderExtension = NVAPIShaderExtension{desc.nvapiExtUavSlot, desc.nvapiExtRegisterSpace};
            if (m_nvapiShaderExtension)
            {
                addCapability(Capability::hlsl_nvapi);

                if (isSupportedNVAPIOp(m_device, NV_EXTN_OP_UINT64_ATOMIC))
                {
                    addFeature(Feature::AtomicInt64);
                }
                if (isSupportedNVAPIOp(m_device, NV_EXTN_OP_FP16_ATOMIC))
                {
                    addFeature(Feature::AtomicHalf);
                }
                if (isSupportedNVAPIOp(m_device, NV_EXTN_OP_FP32_ATOMIC))
                {
                    addFeature(Feature::AtomicFloat);
                }
                if (isSupportedNVAPIOp(m_device, NV_EXTN_OP_GET_SPECIAL))
                {
                    addFeature(Feature::RealtimeClock);
                }
                NVAPI_D3D12_RAYTRACING_SPHERES_CAPS spheresCaps;
                if (NvAPI_D3D12_GetRaytracingCaps(
                        m_device,
                        NVAPI_D3D12_RAYTRACING_CAPS_TYPE_SPHERES,
                        &spheresCaps,
                        sizeof(spheresCaps)
                    ) == NVAPI_OK &&
                    spheresCaps == NVAPI_D3D12_RAYTRACING_SPHERES_CAP_STANDARD)
                {
                    addFeature(Feature::AccelerationStructureSpheres);
                }
                NVAPI_D3D12_RAYTRACING_LINEAR_SWEPT_SPHERES_CAPS lssCaps;
                if (NvAPI_D3D12_GetRaytracingCaps(
                        m_device,
                        NVAPI_D3D12_RAYTRACING_CAPS_TYPE_LINEAR_SWEPT_SPHERES,
                        &lssCaps,
                        sizeof(lssCaps)
                    ) == NVAPI_OK &&
                    lssCaps == NVAPI_D3D12_RAYTRACING_LINEAR_SWEPT_SPHERES_CAP_STANDARD)
                {
                    addFeature(Feature::AccelerationStructureLinearSweptSpheres);
                }
                NVAPI_D3D12_RAYTRACING_THREAD_REORDERING_CAPS reorderingCaps;
                if (NvAPI_D3D12_GetRaytracingCaps(
                        m_device,
                        NVAPI_D3D12_RAYTRACING_CAPS_TYPE_THREAD_REORDERING,
                        &reorderingCaps,
                        sizeof(reorderingCaps)
                    ) == NVAPI_OK &&
                    reorderingCaps == NVAPI_D3D12_RAYTRACING_THREAD_REORDERING_CAP_STANDARD)
                {
                    addFeature(Feature::ShaderExecutionReordering);
                }
                NVAPI_D3D12_RAYTRACING_CLUSTER_OPERATIONS_CAPS clusterOpsCaps;
                if (NvAPI_D3D12_GetRaytracingCaps(
                        m_device,
                        NVAPI_D3D12_RAYTRACING_CAPS_TYPE_CLUSTER_OPERATIONS,
                        &clusterOpsCaps,
                        sizeof(clusterOpsCaps)
                    ) == NVAPI_OK &&
                    clusterOpsCaps == NVAPI_D3D12_RAYTRACING_CLUSTER_OPERATIONS_CAP_STANDARD)
                {
                    addFeature(Feature::ClusterAccelerationStructure);
                }

                // Check for cooperative vector support. NVAPI doesn't have a direct way to check for this,
                // so we query the number of cooperative vector properties to determine if it is supported.
                // Whether NVAPI is actually used is decided in selectCooperativeVectorMode().
                NvU32 propertyCount = 0;
                if (NvAPI_D3D12_GetPhysicalDeviceCooperativeVectorProperties(m_device, &propertyCount, nullptr) ==
                        NVAPI_OK &&
                    propertyCount > 0)
                {
                    nvapiCooperativeVectorSupported = true;
                }
            }
        }

        // Enable ray tracing validation if requested
        if (desc.enableRayTracingValidation)
        {
            if (m_device5 &&
                NvAPI_D3D12_EnableRaytracingValidation(m_device5, NVAPI_D3D12_RAYTRACING_VALIDATION_FLAG_NONE) ==
                    NVAPI_OK)
            {
                SLANG_RHI_NVAPI_RETURN_ON_FAIL(NvAPI_D3D12_RegisterRaytracingValidationMessageCallback(
                    m_device5,
                    &raytracingValidationMessageCallback,
                    this,
                    &m_raytracingValidationHandle
                ));
            }
            else
            {
                printWarning("Raytracing validation requested but not available.\n");
            }
        }
    }
#endif // SLANG_RHI_ENABLE_NVAPI

    // Initialize format support table
    for (size_t formatIndex = 0; formatIndex < size_t(Format::_Count); ++formatIndex)
    {
        Format format = Format(formatIndex);
        const FormatMapping& formatMapping = getFormatMapping(format);
        FormatSupport formatSupport = FormatSupport::None;

#define UPDATE_FLAGS(d3dFlags, formatSupportFlags)                                                                     \
    formatSupport |= (flags & d3dFlags) ? formatSupportFlags : FormatSupport::None;

        D3D12_FEATURE_DATA_FORMAT_SUPPORT d3dFormatSupport = {formatMapping.srvFormat};
        if (SLANG_SUCCEEDED(
                checkFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &d3dFormatSupport, sizeof(d3dFormatSupport))
            ))
        {
            UINT flags = d3dFormatSupport.Support1;
            UPDATE_FLAGS(D3D12_FORMAT_SUPPORT1_BUFFER, FormatSupport::Buffer);
            UPDATE_FLAGS(D3D12_FORMAT_SUPPORT1_IA_VERTEX_BUFFER, FormatSupport::VertexBuffer);
            UPDATE_FLAGS(D3D12_FORMAT_SUPPORT1_IA_INDEX_BUFFER, FormatSupport::IndexBuffer);
            UPDATE_FLAGS(D3D12_FORMAT_SUPPORT1_TEXTURE1D, FormatSupport::Texture);
            UPDATE_FLAGS(D3D12_FORMAT_SUPPORT1_TEXTURE2D, FormatSupport::Texture);
            UPDATE_FLAGS(D3D12_FORMAT_SUPPORT1_TEXTURE3D, FormatSupport::Texture);
            UPDATE_FLAGS(D3D12_FORMAT_SUPPORT1_TEXTURECUBE, FormatSupport::Texture);
            UPDATE_FLAGS(D3D12_FORMAT_SUPPORT1_SHADER_LOAD, FormatSupport::ShaderLoad);
            UPDATE_FLAGS(D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE, FormatSupport::ShaderSample);
            UPDATE_FLAGS(D3D12_FORMAT_SUPPORT1_RENDER_TARGET, FormatSupport::RenderTarget);
            UPDATE_FLAGS(D3D12_FORMAT_SUPPORT1_BLENDABLE, FormatSupport::Blendable);
            UPDATE_FLAGS(D3D12_FORMAT_SUPPORT1_DEPTH_STENCIL, FormatSupport::DepthStencil);
            UPDATE_FLAGS(D3D12_FORMAT_SUPPORT1_MULTISAMPLE_RESOLVE, FormatSupport::Resolvable);
            UPDATE_FLAGS(D3D12_FORMAT_SUPPORT1_MULTISAMPLE_RENDERTARGET, FormatSupport::Multisampling);

            flags = d3dFormatSupport.Support2;
            UPDATE_FLAGS(D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD, FormatSupport::ShaderUavLoad);
            UPDATE_FLAGS(D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE, FormatSupport::ShaderUavStore);
            if (is_set(formatSupport, FormatSupport::ShaderUavStore))
            {
                UPDATE_FLAGS(
                    (D3D12_FORMAT_SUPPORT2_UAV_ATOMIC_ADD | D3D12_FORMAT_SUPPORT2_UAV_ATOMIC_BITWISE_OPS |
                     D3D12_FORMAT_SUPPORT2_UAV_ATOMIC_COMPARE_STORE_OR_COMPARE_EXCHANGE |
                     D3D12_FORMAT_SUPPORT2_UAV_ATOMIC_EXCHANGE | D3D12_FORMAT_SUPPORT2_UAV_ATOMIC_SIGNED_MIN_OR_MAX |
                     D3D12_FORMAT_SUPPORT2_UAV_ATOMIC_UNSIGNED_MIN_OR_MAX),
                    FormatSupport::ShaderAtomic
                );
            }
        }

#undef UPDATE_FLAGS

        if (formatSupport != FormatSupport::None)
        {
            formatSupport |= FormatSupport::CopySource | FormatSupport::CopyDestination;
        }

        m_formatSupport[formatIndex] = formatSupport;
    }

    // If user specified a higher shader model than what the system supports, return failure.
    int userSpecifiedShaderModel = getShaderModelFromProfileName(desc.slang.targetProfile);
    if (userSpecifiedShaderModel > shaderModelData.HighestShaderModel)
    {
        std::string message;
        appendFormatLine(
            message,
            "The requested shader model is not supported by the system.\n"
            "Requested shader model: %s (0x%04x)\n"
            "Highest detected shader model: %s (0x%04x)\n"
            "Shader model detected successfully: %s\n"
            "Shader model probing attempts:\n",
            getShaderModelName(D3D_SHADER_MODEL(userSpecifiedShaderModel)),
            uint32_t(userSpecifiedShaderModel),
            getShaderModelName(shaderModelData.HighestShaderModel),
            uint32_t(shaderModelData.HighestShaderModel),
            shaderModelDetected ? "yes" : "no"
        );
        appendShaderModelAttempts(message, shaderModelAttempts, shaderModelAttemptCount);
        handleMessage(DebugMessageType::Error, DebugMessageSource::Layer, message.c_str());
        return SLANG_E_NOT_AVAILABLE;
    }

    // Check shader model version.
    SlangCompileTarget compileTarget = SLANG_DXBC;
    const char* profileName = "sm_5_1";
    for (auto& sm : kKnownShaderModels)
    {
        if (sm.shaderModel <= shaderModelData.HighestShaderModel)
        {
            addFeature(sm.feature);
            addCapability(sm.capability);
            profileName = sm.profileName;
            compileTarget = sm.compileTarget;
        }
        else
        {
            break;
        }
    }

    // Shader model 6.9 requires HitObject and MaybeReorderThread support on ray tracing devices.
    // MaybeReorderThread is allowed to be a no-op, so this feature indicates API availability rather than
    // guaranteeing that the implementation actually reorders threads.
    if (hasFeature(Feature::SM_6_9) && hasFeature(Feature::RayTracing))
    {
        addFeature(Feature::ShaderExecutionReordering);
    }

    // The cooperative vector implementation must match the shader model Slang compiles for.
    D3D_SHADER_MODEL compileShaderModel =
        userSpecifiedShaderModel > 0 ? D3D_SHADER_MODEL(userSpecifiedShaderModel) : shaderModelData.HighestShaderModel;
    selectCooperativeVectorMode(compileShaderModel, nvapiCooperativeVectorSupported);

    // Initialize slang context.
    SLANG_RETURN_ON_FAIL(m_slangContext.initialize(
        desc.slang,
        compileTarget,
        profileName,
        getCapabilities(),
        std::array{slang::PreprocessorMacroDesc{"__D3D12__", "1"}}
    ));

    // Create queue.
    m_queue = new CommandQueueImpl(this, QueueType::Graphics);
    SLANG_RETURN_ON_FAIL(m_queue->init(0));

    // Retrieve timestamp frequency.
    m_queue->m_d3dQueue->GetTimestampFrequency(&m_info.timestampFrequency);

    // Initialize bindless descriptor set if supported.
    if (hasFeature(Feature::Bindless))
    {
        m_bindlessDescriptorSet = new BindlessDescriptorSet(this, desc.bindless);
        SLANG_RETURN_ON_FAIL(m_bindlessDescriptorSet->initialize());
    }

    SLANG_RETURN_ON_FAIL(checkRequiredFeatures(desc));

    return SLANG_OK;
}

Result DeviceImpl::getNativeDeviceHandles(DeviceNativeHandles* outHandles)
{
    outHandles->handles[0].type = NativeHandleType::D3D12Device;
    outHandles->handles[0].value = (uint64_t)m_device.get();
    outHandles->handles[1] = {};
    outHandles->handles[2] = {};
    return SLANG_OK;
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

Result DeviceImpl::createSurface(WindowHandle windowHandle, ISurface** outSurface)
{
    RefPtr<SurfaceImpl> surface = new SurfaceImpl();
    SLANG_RETURN_ON_FAIL(surface->init(this, windowHandle));
    returnComPtr(outSurface, surface);
    return SLANG_OK;
}

Result DeviceImpl::createBuffer(
    const D3D12_RESOURCE_DESC& resourceDesc,
    const void* srcData,
    Size srcDataSize,
    D3D12_RESOURCE_STATES finalState,
    D3D12Resource& resourceOut,
    bool isShared,
    MemoryType memoryType
)
{
    const Size bufferSize = Size(resourceDesc.Width);

    D3D12_HEAP_PROPERTIES heapProps = makeHeapProperties(D3D12_HEAP_TYPE_DEFAULT);

    D3D12_HEAP_FLAGS flags = D3D12_HEAP_FLAG_NONE;
    if (isShared)
        flags |= D3D12_HEAP_FLAG_SHARED;

    D3D12_RESOURCE_DESC desc = resourceDesc;

    D3D12_RESOURCE_STATES initialState = finalState;

    switch (memoryType)
    {
    case MemoryType::ReadBack:
        SLANG_RHI_ASSERT(!srcData);

        heapProps.Type = D3D12_HEAP_TYPE_READBACK;
        desc.Flags = D3D12_RESOURCE_FLAG_NONE;
        initialState |= D3D12_RESOURCE_STATE_COPY_DEST;
        break;
    case MemoryType::Upload:

        heapProps.Type = D3D12_HEAP_TYPE_UPLOAD;
        desc.Flags = D3D12_RESOURCE_FLAG_NONE;
        initialState |= D3D12_RESOURCE_STATE_GENERIC_READ;
        break;
    case MemoryType::DeviceLocal:
        heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;
        if (initialState != D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE)
            initialState = D3D12_RESOURCE_STATE_COMMON;
        break;
    default:
        return SLANG_FAIL;
    }

    // Create the resource.
    SLANG_RETURN_ON_FAIL(
        resourceOut.initCommitted(m_device, heapProps, flags, desc, initialState, nullptr, m_allocator)
    );

    if (srcData)
    {
        D3D12Resource uploadResource;

        if (memoryType == MemoryType::DeviceLocal)
        {
            // If the buffer is on the default heap, create upload buffer.
            D3D12_RESOURCE_DESC uploadDesc(resourceDesc);
            uploadDesc.Flags = D3D12_RESOURCE_FLAG_NONE;
            heapProps.Type = D3D12_HEAP_TYPE_UPLOAD;

            SLANG_RETURN_ON_FAIL(uploadResource.initCommitted(
                m_device,
                heapProps,
                D3D12_HEAP_FLAG_NONE,
                uploadDesc,
                D3D12_RESOURCE_STATE_GENERIC_READ,
                nullptr,
                m_allocator
            ));
        }

        // Be careful not to actually copy a resource here.
        D3D12Resource& uploadResourceRef = (memoryType == MemoryType::DeviceLocal) ? uploadResource : resourceOut;

        // Copy data to the intermediate upload heap and then schedule a copy
        // from the upload heap to the vertex buffer.
        UINT8* dstData;
        D3D12_RANGE readRange = {}; // We do not intend to read from this resource on the CPU.

        ID3D12Resource* dxUploadResource = uploadResourceRef.getResource();

        SLANG_D3D_RETURN_ON_FAIL_REPORT(dxUploadResource->Map(0, &readRange, reinterpret_cast<void**>(&dstData)), this);
        ::memcpy(dstData, srcData, srcDataSize);
        dxUploadResource->Unmap(0, nullptr);

        if (memoryType == MemoryType::DeviceLocal)
        {
            ID3D12GraphicsCommandList* commandList = beginImmediateCommandList();
            commandList->CopyBufferRegion(resourceOut, 0, uploadResourceRef, 0, bufferSize);
            endImmediateCommandList();
        }
    }

    return SLANG_OK;
}

static bool shouldCreateTypelessTexture(const TextureDesc& desc)
{
    // Depth formats use different typed formats for shader and depth/stencil views
    // (e.g. R32_FLOAT SRV/UAV versus D32_FLOAT DSV), so the backing resource must
    // be typeless when shader access is requested. This also supports a depth-format
    // descriptor used only as an R32/R16 shader resource, without DepthStencil usage.
    // Keep allocation queries and creation on the same native format-selection path.
    return is_set(desc.usage, TextureUsage::Typeless) ||
           (isDepthFormat(desc.format) &&
            (is_set(desc.usage, TextureUsage::ShaderResource) || is_set(desc.usage, TextureUsage::UnorderedAccess)));
}

Result DeviceImpl::getTextureAllocationInfo(const TextureDesc& desc_, Size* outSize, Size* outAlignment)
{
    TextureDesc desc = fixupTextureDesc(desc_);
    if (desc.memoryType != MemoryType::DeviceLocal)
        return SLANG_E_NOT_AVAILABLE;
    bool isTypeless = shouldCreateTypelessTexture(desc);
    D3D12_RESOURCE_DESC resourceDesc = {};
    SLANG_RETURN_ON_FAIL(initTextureDesc(resourceDesc, desc, isTypeless));
    auto allocInfo = m_device->GetResourceAllocationInfo(0, 1, &resourceDesc);
    if (allocInfo.SizeInBytes == UINT64_MAX)
        return SLANG_FAIL;
    *outSize = (Size)allocInfo.SizeInBytes;
    *outAlignment = (Size)allocInfo.Alignment;
    return SLANG_OK;
}

static D3D12_RESOURCE_STATES getPlacedResourceInitialState(MemoryType memoryType, D3D12_RESOURCE_STATES defaultState)
{
    switch (memoryType)
    {
    case MemoryType::Upload:
        return D3D12_RESOURCE_STATE_GENERIC_READ;
    case MemoryType::ReadBack:
        return D3D12_RESOURCE_STATE_COPY_DEST;
    default:
        return defaultState;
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
    D3D12_RESOURCE_DESC resourceDesc;
    initBufferDesc(desc, resourceDesc);
    auto allocInfo = m_device->GetResourceAllocationInfo(0, 1, &resourceDesc);
    if (allocInfo.SizeInBytes == UINT64_MAX)
        return SLANG_FAIL;

    outRequirements->size = (Size)allocInfo.SizeInBytes;
    outRequirements->alignment = (Size)allocInfo.Alignment;
    outRequirements->heapAlignment = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
    outRequirements->memoryType = desc.memoryType;
    outRequirements->usage = getResourceHeapUsage(desc);
    outRequirements->flags = is_set(desc.usage, BufferUsage::Shared)
                                 ? ResourceMemoryRequirementFlags::RequiresDedicatedAllocation
                                 : ResourceMemoryRequirementFlags::None;
    setResourceHeapCompatibility(*outRequirements, this);
    return SLANG_OK;
}

Result DeviceImpl::getTextureMemoryRequirements(const TextureDesc& desc_, ResourceMemoryRequirements* outRequirements)
{
    resetResourceMemoryRequirements(outRequirements);
    TextureDesc desc = fixupTextureDesc(desc_);
    if (desc.memoryType != MemoryType::DeviceLocal)
        return SLANG_E_NOT_AVAILABLE;
    bool isTypeless = shouldCreateTypelessTexture(desc);
    D3D12_RESOURCE_DESC resourceDesc = {};
    SLANG_RETURN_ON_FAIL(initTextureDesc(resourceDesc, desc, isTypeless));
    auto allocInfo = m_device->GetResourceAllocationInfo(0, 1, &resourceDesc);
    if (allocInfo.SizeInBytes == UINT64_MAX)
        return SLANG_FAIL;

    outRequirements->size = (Size)allocInfo.SizeInBytes;
    outRequirements->alignment = (Size)allocInfo.Alignment;
    outRequirements->heapAlignment = desc.sampleCount > 1 ? D3D12_DEFAULT_MSAA_RESOURCE_PLACEMENT_ALIGNMENT
                                                          : D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
    outRequirements->memoryType = desc.memoryType;
    outRequirements->usage = getResourceHeapUsage(desc);
    outRequirements->flags = is_set(desc.usage, TextureUsage::Shared)
                                 ? ResourceMemoryRequirementFlags::RequiresDedicatedAllocation
                                 : ResourceMemoryRequirementFlags::None;
    setResourceHeapCompatibility(*outRequirements, this);
    return SLANG_OK;
}

Result DeviceImpl::getTextureRowAlignment(Format format, Size* outAlignment)
{
    *outAlignment = D3D12_TEXTURE_DATA_PITCH_ALIGNMENT;
    return SLANG_OK;
}

Result DeviceImpl::getTextureBufferOffsetAlignment(Format format, Size* outAlignment)
{
    SLANG_UNUSED(format);
    *outAlignment = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
    return SLANG_OK;
}

Result DeviceImpl::createTexture(const TextureDesc& desc_, const SubresourceData* initData, ITexture** outTexture)
{
    // Description of uploading on Dx12
    // https://msdn.microsoft.com/en-us/library/windows/desktop/dn899215%28v=vs.85%29.aspx

    TextureDesc desc = fixupTextureDesc(desc_);
    if (desc.memoryType != MemoryType::DeviceLocal)
        return SLANG_E_NOT_AVAILABLE;

    bool isTypeless = shouldCreateTypelessTexture(desc);
    D3D12_RESOURCE_DESC resourceDesc = {};
    SLANG_RETURN_ON_FAIL(initTextureDesc(resourceDesc, desc, isTypeless));

    RefPtr<TextureImpl> texture(new TextureImpl(this, desc));

    texture->m_format = resourceDesc.Format;
    texture->m_isTypeless = isTypeless;
    texture->m_defaultState = translateResourceState(desc.defaultState);

    // Create the target resource
    {
        D3D12_HEAP_PROPERTIES heapProps = makeHeapProperties(D3D12_HEAP_TYPE_DEFAULT);

        D3D12_HEAP_FLAGS flags = D3D12_HEAP_FLAG_NONE;
        if (is_set(desc.usage, TextureUsage::Shared))
            flags |= D3D12_HEAP_FLAG_SHARED;

        D3D12_CLEAR_VALUE clearValue;
        D3D12_CLEAR_VALUE* clearValuePtr = nullptr;
        clearValue.Format = resourceDesc.Format;
        if (desc.optimalClearValue)
        {
            memcpy(clearValue.Color, &desc.optimalClearValue->color, sizeof(clearValue.Color));
            clearValue.DepthStencil.Depth = desc.optimalClearValue->depthStencil.depth;
            clearValue.DepthStencil.Stencil = desc.optimalClearValue->depthStencil.stencil;
            clearValuePtr = &clearValue;
        }
        if ((resourceDesc.Flags &
             (D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)) == 0)
        {
            clearValuePtr = nullptr;
        }
        if (isTypelessDepthFormat(resourceDesc.Format))
        {
            clearValuePtr = nullptr;
        }

        if (desc.heap)
        {
            ResourceMemoryRequirements requirements = {};
            SLANG_RETURN_ON_FAIL(getTextureMemoryRequirements(desc, &requirements));
            SLANG_RETURN_ON_FAIL(validateResourcePlacement(this, desc.heap, desc.heapOffset, requirements));

            ResourceHeapImpl* heap = checked_cast<ResourceHeapImpl*>(desc.heap);
            SLANG_RETURN_ON_FAIL(texture->m_resource.initPlaced(
                m_device,
                heap->m_heap,
                desc.heapOffset,
                resourceDesc,
                getPlacedResourceInitialState(desc.memoryType, texture->m_defaultState),
                clearValuePtr
            ));
            texture->setPlacement(heap, desc.heapOffset, requirements.size);
        }
        else
        {
            SLANG_RETURN_ON_FAIL(texture->m_resource.initCommitted(
                m_device,
                heapProps,
                flags,
                resourceDesc,
                texture->m_defaultState,
                clearValuePtr,
                m_allocator
            ));
        }

        if (desc.label)
        {
            texture->m_resource.setDebugName(desc.label);
#if SLANG_RHI_ENABLE_AFTERMATH
            // The driver keeps track the resource internally so we don't need to keep the handle.
            GFSDK_Aftermath_ResourceHandle resourceHandle = {};
            GFSDK_Aftermath_DX12_RegisterResource(texture->m_resource.getResource(), &resourceHandle);
#endif
        }
    }

    // Upload init data if we have some
    if (initData)
    {
        ComPtr<ICommandQueue> queue;
        SLANG_RETURN_ON_FAIL(getQueue(QueueType::Graphics, queue.writeRef()));

        ComPtr<ICommandEncoder> commandEncoder;
        SLANG_RETURN_ON_FAIL(queue->createCommandEncoder(commandEncoder.writeRef()));

        SubresourceRange range;
        range.layer = 0;
        range.layerCount = desc.getLayerCount();
        range.mip = 0;
        range.mipCount = desc.mipCount;

        commandEncoder->uploadTextureData(
            texture,
            range,
            {0, 0, 0},
            Extent3D::kWholeTexture,
            initData,
            range.layerCount * desc.mipCount
        );

        SLANG_RETURN_ON_FAIL(checked_cast<CommandQueue*>(queue.get())->submitInternal(commandEncoder->finish()));
    }

    returnComPtr(outTexture, texture);
    return SLANG_OK;
}

Result DeviceImpl::createTextureFromNativeHandle(NativeHandle handle, const TextureDesc& desc_, ITexture** outTexture)
{
    if (handle.type != NativeHandleType::D3D12Resource || handle.value == 0)
    {
        *outTexture = nullptr;
        return SLANG_E_INVALID_HANDLE;
    }

    TextureDesc desc = fixupTextureDesc(desc_);

    RefPtr<TextureImpl> texture(new TextureImpl(this, desc));
    ID3D12Resource* nativeResource = (ID3D12Resource*)handle.value;

    bool isTypeless = is_set(desc.usage, TextureUsage::Typeless);
    if (isDepthFormat(desc.format) &&
        (is_set(desc.usage, TextureUsage::ShaderResource) || is_set(desc.usage, TextureUsage::UnorderedAccess)))
    {
        isTypeless = true;
    }

    D3D12_RESOURCE_DESC expectedDesc = {};
    if (SLANG_FAILED(initTextureDesc(expectedDesc, desc, isTypeless)))
    {
        return SLANG_E_INVALID_ARG;
    }

    D3D12_RESOURCE_DESC nativeDesc = nativeResource->GetDesc();
    if (nativeDesc.Dimension != expectedDesc.Dimension || nativeDesc.Format != expectedDesc.Format ||
        nativeDesc.Width != expectedDesc.Width || nativeDesc.Height != expectedDesc.Height ||
        nativeDesc.DepthOrArraySize != expectedDesc.DepthOrArraySize ||
        nativeDesc.MipLevels != expectedDesc.MipLevels ||
        nativeDesc.SampleDesc.Count != expectedDesc.SampleDesc.Count ||
        nativeDesc.SampleDesc.Quality != expectedDesc.SampleDesc.Quality)
    {
        return SLANG_E_INVALID_ARG;
    }

    texture->m_resource.setResource(nativeResource);
    texture->m_format = expectedDesc.Format;
    texture->m_isTypeless = isTypeless;
    texture->m_defaultState = translateResourceState(desc.defaultState);

    returnComPtr(outTexture, texture);
    return SLANG_OK;
}

Result DeviceImpl::createBuffer(const BufferDesc& desc_, const void* initData, IBuffer** outBuffer)
{
    BufferDesc desc = fixupBufferDesc(desc_);

    RefPtr<BufferImpl> buffer(new BufferImpl(this, desc));

    D3D12_RESOURCE_DESC bufferDesc;
    initBufferDesc(desc, bufferDesc);

    const D3D12_RESOURCE_STATES initialState = buffer->m_defaultState;
    if (desc.heap)
    {
        ResourceMemoryRequirements requirements = {};
        SLANG_RETURN_ON_FAIL(getBufferMemoryRequirements(desc, &requirements));
        SLANG_RETURN_ON_FAIL(validateResourcePlacement(this, desc.heap, desc.heapOffset, requirements));

        ResourceHeapImpl* heap = checked_cast<ResourceHeapImpl*>(desc.heap);
        const D3D12_RESOURCE_STATES placedInitialState =
            initData && desc.memoryType == MemoryType::DeviceLocal
                ? D3D12_RESOURCE_STATE_COPY_DEST
                : getPlacedResourceInitialState(desc.memoryType, initialState);
        SLANG_RETURN_ON_FAIL(
            buffer->m_resource
                .initPlaced(m_device, heap->m_heap, desc.heapOffset, bufferDesc, placedInitialState, nullptr)
        );
        buffer->setPlacement(heap, desc.heapOffset, requirements.size);

        if (initData)
        {
            if (desc.memoryType == MemoryType::DeviceLocal)
            {
                D3D12Resource uploadResource;
                D3D12_HEAP_PROPERTIES uploadProps = makeHeapProperties(D3D12_HEAP_TYPE_UPLOAD);
                D3D12_RESOURCE_DESC uploadDesc = bufferDesc;
                uploadDesc.Flags = D3D12_RESOURCE_FLAG_NONE;
                SLANG_RETURN_ON_FAIL(uploadResource.initCommitted(
                    m_device,
                    uploadProps,
                    D3D12_HEAP_FLAG_NONE,
                    uploadDesc,
                    D3D12_RESOURCE_STATE_GENERIC_READ,
                    nullptr,
                    m_allocator
                ));

                UINT8* dstData = nullptr;
                D3D12_RANGE readRange = {};
                SLANG_D3D_RETURN_ON_FAIL_REPORT(
                    uploadResource.getResource()->Map(0, &readRange, reinterpret_cast<void**>(&dstData)),
                    this
                );
                ::memcpy(dstData, initData, desc.size);
                uploadResource.getResource()->Unmap(0, nullptr);

                ID3D12GraphicsCommandList* commandList = beginImmediateCommandList();
                commandList->CopyBufferRegion(buffer->m_resource, 0, uploadResource, 0, desc.size);
                if (initialState != D3D12_RESOURCE_STATE_COPY_DEST)
                {
                    D3D12_RESOURCE_BARRIER barrier = {};
                    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                    barrier.Transition.pResource = buffer->m_resource;
                    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
                    barrier.Transition.StateAfter = initialState;
                    commandList->ResourceBarrier(1, &barrier);
                }
                endImmediateCommandList();
            }
            else
            {
                UINT8* dstData = nullptr;
                D3D12_RANGE readRange = {};
                SLANG_D3D_RETURN_ON_FAIL_REPORT(
                    buffer->m_resource.getResource()->Map(0, &readRange, reinterpret_cast<void**>(&dstData)),
                    this
                );
                ::memcpy(dstData, initData, desc.size);
                buffer->m_resource.getResource()->Unmap(0, nullptr);
            }
        }
    }
    else
    {
        SLANG_RETURN_ON_FAIL(createBuffer(
            bufferDesc,
            initData,
            desc.size,
            initialState,
            buffer->m_resource,
            is_set(desc.usage, BufferUsage::Shared),
            desc.memoryType
        ));
    }

    if (desc.label)
    {
        buffer->m_resource.setDebugName(desc.label);
#if SLANG_RHI_ENABLE_AFTERMATH
        // The driver keeps track the resource internally so we don't need to keep the handle.
        GFSDK_Aftermath_ResourceHandle resourceHandle = {};
        GFSDK_Aftermath_DX12_RegisterResource(buffer->m_resource.getResource(), &resourceHandle);
#endif
    }

    returnComPtr(outBuffer, buffer);
    return SLANG_OK;
}

Result DeviceImpl::createBufferFromNativeHandle(NativeHandle handle, const BufferDesc& desc, IBuffer** outBuffer)
{
    if (handle.type != NativeHandleType::D3D12Resource || handle.value == 0)
    {
        *outBuffer = nullptr;
        return SLANG_E_INVALID_HANDLE;
    }

    RefPtr<BufferImpl> buffer(new BufferImpl(this, fixupBufferDesc(desc)));
    buffer->m_resource.setResource((ID3D12Resource*)handle.value);

    returnComPtr(outBuffer, buffer);
    return SLANG_OK;
}

Result DeviceImpl::createSampler(const SamplerDesc& desc, ISampler** outSampler)
{
    D3D12_FILTER_REDUCTION_TYPE dxReduction = translateFilterReduction(desc.reductionOp);
    D3D12_FILTER dxFilter;
    if (desc.maxAnisotropy > 1)
    {
        if (desc.mipFilter == TextureFilteringMode::Linear)
        {
            dxFilter = D3D12_ENCODE_ANISOTROPIC_FILTER(dxReduction);
        }
        else
        {
            dxFilter = D3D12_ENCODE_MIN_MAG_ANISOTROPIC_MIP_POINT_FILTER(dxReduction);
        }
    }
    else
    {
        D3D12_FILTER_TYPE dxMin = translateFilterMode(desc.minFilter);
        D3D12_FILTER_TYPE dxMag = translateFilterMode(desc.magFilter);
        D3D12_FILTER_TYPE dxMip = translateFilterMode(desc.mipFilter);

        dxFilter = D3D12_ENCODE_BASIC_FILTER(dxMin, dxMag, dxMip, dxReduction);
    }

    D3D12_SAMPLER_DESC dxDesc = {};
    dxDesc.Filter = dxFilter;
    dxDesc.AddressU = translateAddressingMode(desc.addressU);
    dxDesc.AddressV = translateAddressingMode(desc.addressV);
    dxDesc.AddressW = translateAddressingMode(desc.addressW);
    dxDesc.MipLODBias = desc.mipLODBias;
    dxDesc.MaxAnisotropy = desc.maxAnisotropy;
    dxDesc.ComparisonFunc = translateComparisonFunc(desc.comparisonFunc);
    for (int ii = 0; ii < 4; ++ii)
        dxDesc.BorderColor[ii] = desc.borderColor[ii];
    dxDesc.MinLOD = desc.minLOD;
    dxDesc.MaxLOD = desc.maxLOD;

    CPUDescriptorAllocation descriptor = m_cpuSamplerHeap->allocate();
    if (!descriptor)
    {
        return SLANG_FAIL;
    }
    m_device->CreateSampler(&dxDesc, descriptor.cpuHandle);

    // TODO: We really ought to have a free-list of sampler-heap
    // entries that we check before we go to the heap, and then
    // when we are done with a sampler we simply add it to the free list.
    //
    RefPtr<SamplerImpl> samplerImpl = new SamplerImpl(this, desc);
    samplerImpl->m_descriptor = descriptor;
    returnComPtr(outSampler, samplerImpl);
    return SLANG_OK;
}

Result DeviceImpl::createTextureView(ITexture* texture, const TextureViewDesc& desc, ITextureView** outView)
{
    RefPtr<TextureViewImpl> view = new TextureViewImpl(checked_cast<TextureImpl*>(texture), desc);
    if (view->m_desc.format == Format::Undefined)
        view->m_desc.format = view->m_texture->m_desc.format;
    view->m_desc.subresourceRange = view->m_texture->resolveSubresourceRange(desc.subresourceRange);
    returnComPtr(outView, view);
    return SLANG_OK;
}

Result DeviceImpl::createInputLayout(const InputLayoutDesc& desc, IInputLayout** outLayout)
{
    RefPtr<InputLayoutImpl> layout = new InputLayoutImpl();

    // Work out a buffer size to hold all text
    size_t textSize = 0;
    for (uint32_t i = 0; i < desc.inputElementCount; ++i)
    {
        const char* text = desc.inputElements[i].semanticName;
        textSize += text ? (::strlen(text) + 1) : 0;
    }
    layout->m_text.resize(textSize);
    char* textPos = layout->m_text.data();

    layout->m_elements.resize(desc.inputElementCount);

    for (uint32_t i = 0; i < desc.inputElementCount; ++i)
    {
        const InputElementDesc& srcElement = desc.inputElements[i];
        const VertexStreamDesc& srcStream = desc.vertexStreams[srcElement.bufferSlotIndex];
        D3D12_INPUT_ELEMENT_DESC& dstElement = layout->m_elements[i];

        // Add text to the buffer
        const char* semanticName = srcElement.semanticName;
        if (semanticName)
        {
            const int len = int(::strlen(semanticName));
            ::memcpy(textPos, semanticName, len + 1);
            semanticName = textPos;
            textPos += len + 1;
        }

        dstElement.SemanticName = semanticName;
        dstElement.SemanticIndex = (UINT)srcElement.semanticIndex;
        dstElement.Format = getVertexFormat(srcElement.format);
        dstElement.InputSlot = (UINT)srcElement.bufferSlotIndex;
        dstElement.AlignedByteOffset = (UINT)srcElement.offset;
        dstElement.InputSlotClass = translateInputSlotClass(srcStream.slotClass);
        dstElement.InstanceDataStepRate = (UINT)srcStream.instanceDataStepRate;
    }

    layout->m_vertexStreamStrides.resize(desc.vertexStreamCount);
    for (uint32_t i = 0; i < desc.vertexStreamCount; ++i)
    {
        layout->m_vertexStreamStrides[i] = (UINT)desc.vertexStreams[i].stride;
    }

    returnComPtr(outLayout, layout);
    return SLANG_OK;
}

Result DeviceImpl::readBuffer(IBuffer* buffer, Offset offset, Size size, void* outData)
{
    auto bufferImpl = checked_cast<BufferImpl*>(buffer);
    if (offset + size > bufferImpl->m_desc.size)
    {
        return SLANG_FAIL;
    }

    // This will be slow!!! - it blocks CPU on GPU completion
    D3D12Resource& resource = bufferImpl->m_resource;

    D3D12Resource stageBuf;
    if (bufferImpl->m_desc.memoryType != MemoryType::ReadBack)
    {
        ID3D12GraphicsCommandList* commandList = beginImmediateCommandList();

        // Readback heap
        D3D12_HEAP_PROPERTIES heapProps = makeHeapProperties(D3D12_HEAP_TYPE_READBACK);

        // Resource to readback to
        D3D12_RESOURCE_DESC stagingDesc;
        initBufferDesc(size, stagingDesc);

        SLANG_RETURN_ON_FAIL(stageBuf.initCommitted(
            m_device,
            heapProps,
            D3D12_HEAP_FLAG_NONE,
            stagingDesc,
            D3D12_RESOURCE_STATE_COPY_DEST,
            nullptr,
            m_allocator
        ));

        // Do the copy
        commandList->CopyBufferRegion(stageBuf, 0, resource, offset, size);

        // Wait until complete
        endImmediateCommandList();
    }

    D3D12Resource& stageBufRef = bufferImpl->m_desc.memoryType != MemoryType::ReadBack ? stageBuf : resource;

    // Map and copy
    {
        UINT8* data;
        D3D12_RANGE readRange = {0, size};

        SLANG_D3D_RETURN_ON_FAIL_REPORT(
            stageBufRef.getResource()->Map(0, &readRange, reinterpret_cast<void**>(&data)),
            this
        );

        // Copy to memory buffer
        std::memcpy(outData, data, size);

        stageBufRef.getResource()->Unmap(0, nullptr);
    }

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
    if (shaderProgram->getSyntheticResourceBindingState())
        return SLANG_E_NOT_IMPLEMENTED;
    ComPtr<ID3DBlob> d3dDiagnosticBlob;
    auto rootShaderLayoutResult = RootShaderObjectLayoutImpl::create(
        this,
        shaderProgram->linkedProgram,
        shaderProgram->linkedProgram->getLayout(),
        shaderProgram->m_rootObjectLayout.writeRef(),
        d3dDiagnosticBlob.writeRef()
    );
    if (SLANG_FAILED(rootShaderLayoutResult))
    {
        if (outDiagnosticBlob && d3dDiagnosticBlob)
        {
            auto diagnosticBlob =
                OwnedBlob::create(d3dDiagnosticBlob->GetBufferPointer(), d3dDiagnosticBlob->GetBufferSize());
            returnComPtr(outDiagnosticBlob, diagnosticBlob);
        }
        return rootShaderLayoutResult;
    }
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

ID3D12GraphicsCommandList* DeviceImpl::beginImmediateCommandList()
{
    m_immediateCommandList.mutex.lock();
    if (!m_immediateCommandList.commandAllocator)
    {
        SLANG_RETURN_NULL_ON_FAIL(m_device->CreateCommandAllocator(
            D3D12_COMMAND_LIST_TYPE_DIRECT,
            IID_PPV_ARGS(m_immediateCommandList.commandAllocator.writeRef())
        ));
    }
    else
    {
        m_immediateCommandList.commandAllocator->Reset();
    }
    if (!m_immediateCommandList.commandList)
    {
        SLANG_RETURN_NULL_ON_FAIL(m_device->CreateCommandList(
            0,
            D3D12_COMMAND_LIST_TYPE_DIRECT,
            m_immediateCommandList.commandAllocator,
            nullptr,
            IID_PPV_ARGS(m_immediateCommandList.commandList.writeRef())
        ));
    }
    else
    {
        m_immediateCommandList.commandList->Reset(m_immediateCommandList.commandAllocator, nullptr);
    }
    return m_immediateCommandList.commandList;
}

void DeviceImpl::endImmediateCommandList()
{
    m_immediateCommandList.commandList->Close();
    ID3D12CommandList* commandLists[] = {m_immediateCommandList.commandList.get()};
    m_queue->m_d3dQueue->ExecuteCommandLists(1, commandLists);
    m_queue->waitOnHost();
    m_immediateCommandList.mutex.unlock();
}

void DeviceImpl::flushValidationMessages()
{
#if SLANG_RHI_ENABLE_NVAPI
    if (m_raytracingValidationHandle)
    {
        SLANG_RHI_NVAPI_CHECK(NvAPI_D3D12_FlushRaytracingValidationMessages(m_device5));
    }
#endif
}

D3D12_CPU_DESCRIPTOR_HANDLE DeviceImpl::getNullDescriptor(
    slang::BindingType bindingType,
    SlangResourceShape resourceShape
)
{
    std::lock_guard<std::mutex> lock(m_nullDescriptorsMutex);
    NullDescriptorKey key = {bindingType, resourceShape};
    auto it = m_nullDescriptors.find(key);
    if (it != m_nullDescriptors.end())
    {
        return it->second.cpuHandle;
    }
    CPUDescriptorAllocation allocation = m_cpuCbvSrvUavHeap->allocate();
    Result result = createNullDescriptor(m_device, allocation.cpuHandle, bindingType, resourceShape);
    if (SLANG_FAILED(result))
    {
        SLANG_RHI_ASSERT_FAILURE("Failed to create null descriptor");
    }
    m_nullDescriptors[key] = allocation;
    return allocation.cpuHandle;
}

D3D12_CPU_DESCRIPTOR_HANDLE DeviceImpl::getNullSamplerDescriptor()
{
    std::lock_guard<std::mutex> lock(m_nullDescriptorsMutex);
    if (m_nullSamplerDescriptor)
    {
        return m_nullSamplerDescriptor.cpuHandle;
    }
    m_nullSamplerDescriptor = m_cpuSamplerHeap->allocate();
    D3D12_SAMPLER_DESC desc = {};
    desc.AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    desc.AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    desc.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    m_device->CreateSampler(&desc, m_nullSamplerDescriptor.cpuHandle);
    return m_nullSamplerDescriptor.cpuHandle;
}

void DeviceImpl::processExperimentalFeaturesDesc(
    SharedLibraryHandle d3dModule,
    const D3D12ExperimentalFeaturesDesc* desc
)
{
    typedef HRESULT(WINAPI * PFN_D3D12_ENABLE_EXPERIMENTAL_FEATURES)(
        UINT NumFeatures,
        const IID* pIIDs,
        void* pConfigurationStructs,
        UINT* pConfigurationStructSizes
    );

    auto enableExperimentalFeaturesFunc =
        (PFN_D3D12_ENABLE_EXPERIMENTAL_FEATURES)loadProc(d3dModule, "D3D12EnableExperimentalFeatures");
    if (!enableExperimentalFeaturesFunc)
    {
        handleMessage(
            DebugMessageType::Warning,
            DebugMessageSource::Layer,
            "cannot enable D3D12 experimental features, 'D3D12EnableExperimentalFeatures' function "
            "not found."
        );
        return;
    }
    if (SLANG_FAILED(enableExperimentalFeaturesFunc(
            (UINT)desc->featureCount,
            (const IID*)desc->featureIIDs,
            (void*)desc->configurationStructs,
            (UINT*)desc->configurationStructSizes
        )))
    {
        handleMessage(
            DebugMessageType::Warning,
            DebugMessageSource::Layer,
            "cannot enable D3D12 experimental features, 'D3D12EnableExperimentalFeatures' call "
            "failed."
        );
        return;
    }
}

Result DeviceImpl::createQueryPool(const QueryPoolDesc& desc, IQueryPool** outState)
{
    switch (desc.type)
    {
    case QueryType::AccelerationStructureCompactedSize:
    case QueryType::AccelerationStructureCurrentSize:
    {
        RefPtr<PlainBufferProxyQueryPoolImpl> queryPoolImpl = new PlainBufferProxyQueryPoolImpl(this, desc);
        SLANG_RETURN_ON_FAIL(queryPoolImpl->init(8));
        returnComPtr(outState, queryPoolImpl);
        return SLANG_OK;
    }
    default:
    {
        RefPtr<QueryPoolImpl> queryPoolImpl = new QueryPoolImpl(this, desc);
        SLANG_RETURN_ON_FAIL(queryPoolImpl->init());
        returnComPtr(outState, queryPoolImpl);
        return SLANG_OK;
    }
    }
}

Result DeviceImpl::createFence(const FenceDesc& desc, IFence** outFence)
{
    RefPtr<FenceImpl> fence = new FenceImpl(this, desc);
    SLANG_RETURN_ON_FAIL(fence->init());
    returnComPtr(outFence, fence);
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
    short_vector<HANDLE> waitHandles;
    for (uint32_t i = 0; i < fenceCount; ++i)
    {
        auto fenceImpl = checked_cast<FenceImpl*>(fences[i]);
        waitHandles.push_back(fenceImpl->getWaitEvent());
        SLANG_D3D_RETURN_ON_FAIL_REPORT(
            fenceImpl->m_fence->SetEventOnCompletion(fenceValues[i], fenceImpl->getWaitEvent()),
            this
        );
    }
    auto result = WaitForMultipleObjects(
        fenceCount,
        waitHandles.data(),
        waitForAll ? TRUE : FALSE,
        timeout == kTimeoutInfinite ? INFINITE : (DWORD)(timeout / 1000000)
    );
    if (result == WAIT_TIMEOUT)
        return SLANG_E_TIME_OUT;
    return result == WAIT_FAILED ? SLANG_FAIL : SLANG_OK;
}

Result DeviceImpl::getAccelerationStructureSizes(
    const AccelerationStructureBuildDesc& desc,
    AccelerationStructureSizes* outSizes
)
{
    if (!m_device5)
        return SLANG_E_NOT_AVAILABLE;

    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO prebuildInfo = {};

#if SLANG_RHI_ENABLE_NVAPI
    if (m_nvapiEnabled && !usesOpacityMicromaps(desc))
    {
        AccelerationStructureBuildDescConverterNVAPI converter;
        SLANG_RETURN_ON_FAIL(converter.convert(desc, m_debugCallback));

        NVAPI_GET_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO_EX_PARAMS params = {};
        params.version = NVAPI_GET_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO_EX_PARAMS_VER;
        params.pDesc = &converter.desc;
        params.pInfo = &prebuildInfo;
        SLANG_RHI_NVAPI_RETURN_ON_FAIL(
            NvAPI_D3D12_GetRaytracingAccelerationStructurePrebuildInfoEx(m_device5, &params)
        );
    }
    else
#endif // SLANG_RHI_ENABLE_NVAPI
    {
        AccelerationStructureBuildDescConverter converter;
        SLANG_RETURN_ON_FAIL(converter.convert(desc, m_debugCallback));

        m_device5->GetRaytracingAccelerationStructurePrebuildInfo(&converter.desc, &prebuildInfo);
    }

    outSizes->accelerationStructureSize = prebuildInfo.ResultDataMaxSizeInBytes;
    outSizes->scratchSize = prebuildInfo.ScratchDataSizeInBytes;
    outSizes->updateScratchSize = prebuildInfo.UpdateScratchDataSizeInBytes;

    return SLANG_OK;
}

Result DeviceImpl::getMicromapSizes(const MicromapBuildDesc& desc, MicromapSizes* outSizes)
{
    if (!hasFeature(Feature::OpacityMicromap) || !m_device5)
        return SLANG_E_NOT_AVAILABLE;
    MicromapBuildDescConverter converter;
    SLANG_RETURN_ON_FAIL(converter.convert(desc));
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info = {};
    m_device5->GetRaytracingAccelerationStructurePrebuildInfo(&converter.desc, &info);
    outSizes->micromapSize = info.ResultDataMaxSizeInBytes;
    outSizes->scratchSize = info.ScratchDataSizeInBytes;
    return SLANG_OK;
}

Result DeviceImpl::getClusterOperationSizes(const ClusterOperationParams& params, ClusterOperationSizes* outSizes)
{
#if SLANG_RHI_ENABLE_NVAPI
    if (!m_device5)
        return SLANG_E_NOT_AVAILABLE;
    if (!m_nvapiEnabled)
        return SLANG_E_NOT_AVAILABLE;

    NVAPI_D3D12_RAYTRACING_MULTI_INDIRECT_CLUSTER_OPERATION_INPUTS inputs = translateClusterOperationParams(params);
    NVAPI_D3D12_RAYTRACING_MULTI_INDIRECT_CLUSTER_OPERATION_REQUIREMENTS_INFO info = {};
    NVAPI_GET_RAYTRACING_MULTI_INDIRECT_CLUSTER_OPERATION_REQUIREMENTS_INFO_PARAMS infoParams = {};
    infoParams.version = NVAPI_GET_RAYTRACING_MULTI_INDIRECT_CLUSTER_OPERATION_REQUIREMENTS_INFO_PARAMS_VER;
    infoParams.pInput = &inputs;
    infoParams.pInfo = &info;

    SLANG_RHI_NVAPI_RETURN_ON_FAIL(
        NvAPI_D3D12_GetRaytracingMultiIndirectClusterOperationRequirementsInfo(m_device5, &infoParams)
    );

    outSizes->resultSize = info.resultDataMaxSizeInBytes;
    outSizes->scratchSize = info.scratchDataSizeInBytes;

    return SLANG_OK;
#endif
    return SLANG_E_NOT_AVAILABLE;
}

Result DeviceImpl::createAccelerationStructure(
    const AccelerationStructureDesc& desc,
    IAccelerationStructure** outAccelerationStructure
)
{
    RefPtr<AccelerationStructureImpl> result = new AccelerationStructureImpl(this, desc);
    BufferDesc bufferDesc = {};
    bufferDesc.size = desc.size;
    bufferDesc.memoryType = MemoryType::DeviceLocal;
    bufferDesc.usage = BufferUsage::AccelerationStructure;
    bufferDesc.defaultState = ResourceState::AccelerationStructureRead;
    RefPtr<BufferImpl> buffer;
    SLANG_RETURN_ON_FAIL(createBuffer(bufferDesc, nullptr, (IBuffer**)buffer.writeRef()));
    result->m_buffer = buffer;
    result->m_descriptor = m_cpuCbvSrvUavHeap->allocate();
    if (!result->m_descriptor)
        return SLANG_FAIL;
    D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc;
    srvDesc.Format = DXGI_FORMAT_UNKNOWN;
    srvDesc.ViewDimension = D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE;
    srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvDesc.RaytracingAccelerationStructure.Location = result->m_buffer->getDeviceAddress();
    m_device->CreateShaderResourceView(nullptr, &srvDesc, result->m_descriptor.cpuHandle);
    returnComPtr(outAccelerationStructure, result);
    return SLANG_OK;
}

Result DeviceImpl::createMicromap(const MicromapDesc& desc, IMicromap** outMicromap)
{
    if (!hasFeature(Feature::OpacityMicromap))
        return SLANG_E_NOT_AVAILABLE;
    RefPtr<MicromapImpl> result = new MicromapImpl(this, desc);
    BufferDesc bufferDesc = {};
    bufferDesc.size = desc.size;
    bufferDesc.memoryType = MemoryType::DeviceLocal;
    bufferDesc.usage = BufferUsage::AccelerationStructure | BufferUsage::MicromapStorage;
    bufferDesc.defaultState = ResourceState::MicromapRead;
    RefPtr<BufferImpl> buffer;
    SLANG_RETURN_ON_FAIL(createBuffer(bufferDesc, nullptr, (IBuffer**)buffer.writeRef()));
    result->m_buffer = buffer;
    returnComPtr(outMicromap, result);
    return SLANG_OK;
}

HRESULT DeviceImpl::checkFeatureSupport(D3D12_FEATURE feature, void* featureSupportData, UINT featureSupportDataSize)
{
#if SLANG_RHI_D3D12_HAS_CHECK_FEATURE_SUPPORT1
    if (m_device16)
    {
        return m_device16
            ->CheckFeatureSupport1(feature, featureSupportData, featureSupportDataSize, m_featureSupportSDKVersion);
    }
#endif
    return m_device->CheckFeatureSupport(feature, featureSupportData, featureSupportDataSize);
}

void DeviceImpl::selectCooperativeVectorMode(D3D_SHADER_MODEL shaderModel, bool nvapiCooperativeVectorSupported)
{
    m_cooperativeVectorMode = CooperativeVectorMode::None;

    // From Shader Model 6.10 Slang emits the native HLSL linear algebra API (dx::linalg) for cooperative
    // vectors, so the native D3D12 API must be used for everything else as well.
    if (shaderModel >= D3D_SHADER_MODEL(0x6a))
    {
#if SLANG_RHI_D3D12_HAS_LINEAR_ALGEBRA
        D3D12_FEATURE_DATA_LINEAR_ALGEBRA_SUPPORT linearAlgebraSupport = {};
        if (SLANG_SUCCEEDED(checkFeatureSupport(
                D3D12_FEATURE_LINEAR_ALGEBRA_SUPPORT,
                &linearAlgebraSupport,
                sizeof(linearAlgebraSupport)
            )) &&
            linearAlgebraSupport.LinearAlgebraTier >= D3D12_LINEAR_ALGEBRA_TIER_1_0 &&
            SLANG_SUCCEEDED(m_device->QueryInterface(m_device17.writeRef())))
        {
            m_cooperativeVectorMode = CooperativeVectorMode::Native;
            addFeature(Feature::LinearAlgebra1);
        }
#endif
    }
    // Below Shader Model 6.10 cooperative vectors are only available through NVAPI.
    else if (nvapiCooperativeVectorSupported)
    {
        m_cooperativeVectorMode = CooperativeVectorMode::NVAPI;
    }

    if (m_cooperativeVectorMode != CooperativeVectorMode::None)
    {
        addFeature(Feature::CooperativeVector);
    }
}

Result DeviceImpl::getCooperativeVectorProperties(CooperativeVectorProperties* properties, uint32_t* propertiesCount)
{
    if (m_cooperativeVectorProperties.empty())
    {
        switch (m_cooperativeVectorMode)
        {
#if SLANG_RHI_D3D12_HAS_LINEAR_ALGEBRA
        case CooperativeVectorMode::Native:
            SLANG_RETURN_ON_FAIL(getCooperativeVectorPropertiesNative());
            break;
#endif
#if SLANG_RHI_ENABLE_NVAPI
        case CooperativeVectorMode::NVAPI:
            SLANG_RETURN_ON_FAIL(getCooperativeVectorPropertiesNVAPI());
            break;
#endif
        default:
            return SLANG_E_NOT_AVAILABLE;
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
    if (rowColumnStride == 0)
    {
        rowColumnStride = getTightRowColumnStride(rowCount, colCount, componentType, layout);
    }

    switch (m_cooperativeVectorMode)
    {
#if SLANG_RHI_D3D12_HAS_LINEAR_ALGEBRA
    case CooperativeVectorMode::Native:
        return getCooperativeVectorMatrixSizeNative(
            rowCount,
            colCount,
            componentType,
            layout,
            rowColumnStride,
            outSize
        );
#endif
#if SLANG_RHI_ENABLE_NVAPI
    case CooperativeVectorMode::NVAPI:
        return getCooperativeVectorMatrixSizeNVAPI(rowCount, colCount, componentType, layout, rowColumnStride, outSize);
#endif
    default:
        return SLANG_E_NOT_AVAILABLE;
    }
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
    switch (m_cooperativeVectorMode)
    {
#if SLANG_RHI_D3D12_HAS_LINEAR_ALGEBRA
    case CooperativeVectorMode::Native:
        return convertCooperativeVectorMatrixNative(
            dstBuffer,
            dstBufferSize,
            dstDescs,
            srcBuffer,
            srcBufferSize,
            srcDescs,
            matrixCount
        );
#endif
#if SLANG_RHI_ENABLE_NVAPI
    case CooperativeVectorMode::NVAPI:
        return convertCooperativeVectorMatrixNVAPI(dstBuffer, dstDescs, srcBuffer, srcDescs, matrixCount);
#endif
    default:
        SLANG_UNUSED(dstBuffer);
        SLANG_UNUSED(dstBufferSize);
        SLANG_UNUSED(dstDescs);
        SLANG_UNUSED(srcBuffer);
        SLANG_UNUSED(srcBufferSize);
        SLANG_UNUSED(srcDescs);
        SLANG_UNUSED(matrixCount);
        return SLANG_E_NOT_AVAILABLE;
    }
}

#if SLANG_RHI_D3D12_HAS_LINEAR_ALGEBRA

Result DeviceImpl::validateCooperativeVectorMatrixConversionNative(
    const CooperativeVectorMatrixDesc& dstDesc,
    const CooperativeVectorMatrixDesc& srcDesc
)
{
    // ConvertLinearAlgebraMatrix only changes the layout of a matrix, not its component type.
    if (srcDesc.componentType != dstDesc.componentType)
    {
        printError(
            "convertCooperativeVectorMatrix: D3D12 cannot convert between component types (%s -> %s)",
            enumToString(srcDesc.componentType),
            enumToString(dstDesc.componentType)
        );
        return SLANG_E_INVALID_ARG;
    }
    // ConvertLinearAlgebraMatrix takes 32-bit sizes and strides.
    if (dstDesc.size > UINT_MAX || dstDesc.rowColumnStride > UINT_MAX || srcDesc.size > UINT_MAX ||
        srcDesc.rowColumnStride > UINT_MAX)
    {
        printError("convertCooperativeVectorMatrix: D3D12 does not support matrix sizes or strides above 4 GiB");
        return SLANG_E_INVALID_ARG;
    }
    if (translateLinearAlgebraDataType(srcDesc.componentType) == D3D12_LINEAR_ALGEBRA_DATATYPE_NONE)
    {
        printError(
            "convertCooperativeVectorMatrix: component type %s is not supported by D3D12",
            enumToString(srcDesc.componentType)
        );
        return SLANG_E_INVALID_ARG;
    }
    return SLANG_OK;
}

Result DeviceImpl::getCooperativeVectorPropertiesNative()
{
    D3D12_FEATURE_DATA_LINEAR_ALGEBRA_OPERATION_ENUMERATION enumeration = {};
    enumeration.OperationType = D3D12_LINEAR_ALGEBRA_OPERATION_TYPE_THREAD_VECTOR_MATRIX_MULTIPLY;
    SLANG_RETURN_ON_FAIL(
        checkFeatureSupport(D3D12_FEATURE_LINEAR_ALGEBRA_OPERATION_ENUMERATION, &enumeration, sizeof(enumeration))
    );
    std::vector<D3D12_LINEAR_ALGEBRA_THREAD_VECTOR_MATRIX_MULTIPLY_ENUMERATION_ENTRY> entries(enumeration.NumEntries);
    if (entries.empty())
        return SLANG_OK;
    enumeration.ThreadVectorMatrixMultiply = entries.data();
    SLANG_RETURN_ON_FAIL(
        checkFeatureSupport(D3D12_FEATURE_LINEAR_ALGEBRA_OPERATION_ENUMERATION, &enumeration, sizeof(enumeration))
    );
    entries.resize(enumeration.NumEntries);

    for (const auto& entry : entries)
    {
        // VectorInputType is the interpretation of the input vector. Shaders can supply it either as a
        // vector of that type or reinterpret/convert another vector to it, so report it as both the
        // input type and the input interpretation.
        // Entries using types we cannot express (for example BFLOAT16) are skipped.
        CooperativeVectorProperties props = {};
        if (!translateLinearAlgebraDataType(entry.VectorInputType, props.inputType) ||
            !translateLinearAlgebraDataType(entry.MatrixInputType, props.matrixInterpretation) ||
            !translateLinearAlgebraDataType(entry.BiasInputType, props.biasInterpretation) ||
            !translateLinearAlgebraDataType(entry.VectorResultType, props.resultType))
        {
            continue;
        }
        props.inputInterpretation = props.inputType;
        props.transpose = (entry.SupportFlags & D3D12_LINEAR_ALGEBRA_MULTIPLICATION_SUPPORT_FLAG_TRANSPOSE) != 0;
        m_cooperativeVectorProperties.push_back(props);
    }
    return SLANG_OK;
}

Result DeviceImpl::getCooperativeVectorMatrixSizeNative(
    uint32_t rowCount,
    uint32_t colCount,
    CooperativeVectorComponentType componentType,
    CooperativeVectorMatrixLayout layout,
    size_t rowColumnStride,
    size_t* outSize
)
{
    D3D12_LINEAR_ALGEBRA_DATATYPE dataType = translateLinearAlgebraDataType(componentType);
    if (dataType == D3D12_LINEAR_ALGEBRA_DATATYPE_NONE)
        return SLANG_E_INVALID_ARG;

    D3D12_LINEAR_ALGEBRA_MATRIX_CONVERSION_DEST_INFO destInfo = {};
    destInfo.DestLayout = translateLinearAlgebraMatrixLayout(layout);
    destInfo.DestStride = (UINT)rowColumnStride;
    destInfo.NumRows = rowCount;
    destInfo.NumColumns = colCount;
    destInfo.DestDataType = dataType;
    m_device17->GetLinearAlgebraMatrixConversionDestinationInfo(&destInfo);
    if (destInfo.DestSize == 0)
        return SLANG_FAIL;
    *outSize = destInfo.DestSize;
    return SLANG_OK;
}

Result DeviceImpl::convertCooperativeVectorMatrixNative(
    void* dstBuffer,
    size_t dstBufferSize,
    const CooperativeVectorMatrixDesc* dstDescs,
    const void* srcBuffer,
    size_t srcBufferSize,
    const CooperativeVectorMatrixDesc* srcDescs,
    uint32_t matrixCount
)
{
    for (uint32_t i = 0; i < matrixCount; ++i)
    {
        SLANG_RETURN_ON_FAIL(validateCooperativeVectorMatrixConversionNative(dstDescs[i], srcDescs[i]));
    }

    // D3D12 only converts matrices on the GPU, so upload the source, convert on the GPU and read the result back.
    // The destination buffer is uploaded as well, so that bytes outside of the converted matrices are preserved.
    ComPtr<IBuffer> srcGpuBuffer;
    {
        BufferDesc bufferDesc = {};
        bufferDesc.size = srcBufferSize;
        bufferDesc.usage = BufferUsage::ShaderResource | BufferUsage::CopyDestination;
        bufferDesc.defaultState = ResourceState::ShaderResource;
        bufferDesc.label = "cooperative vector matrix conversion source";
        SLANG_RETURN_ON_FAIL(createBuffer(bufferDesc, srcBuffer, srcGpuBuffer.writeRef()));
    }
    ComPtr<IBuffer> dstGpuBuffer;
    {
        BufferDesc bufferDesc = {};
        bufferDesc.size = dstBufferSize;
        bufferDesc.usage = BufferUsage::UnorderedAccess | BufferUsage::ShaderResource | BufferUsage::CopySource |
                           BufferUsage::CopyDestination;
        bufferDesc.defaultState = ResourceState::UnorderedAccess;
        bufferDesc.label = "cooperative vector matrix conversion destination";
        SLANG_RETURN_ON_FAIL(createBuffer(bufferDesc, dstBuffer, dstGpuBuffer.writeRef()));
    }

    ComPtr<ICommandEncoder> commandEncoder;
    SLANG_RETURN_ON_FAIL(m_queue->createCommandEncoder(CommandEncoderDesc{}, commandEncoder.writeRef()));
    commandEncoder->convertCooperativeVectorMatrix(dstGpuBuffer, dstDescs, srcGpuBuffer, srcDescs, matrixCount);
    SLANG_RETURN_ON_FAIL(m_queue->submitInternal(commandEncoder->finish()));
    SLANG_RETURN_ON_FAIL(m_queue->waitOnHost());

    return readBuffer(dstGpuBuffer, 0, dstBufferSize, dstBuffer);
}

#endif // SLANG_RHI_D3D12_HAS_LINEAR_ALGEBRA

#if SLANG_RHI_ENABLE_NVAPI

Result DeviceImpl::getCooperativeVectorPropertiesNVAPI()
{
    NvU32 nvPropertyCount = 0;
    SLANG_RHI_NVAPI_RETURN_ON_FAIL(
        NvAPI_D3D12_GetPhysicalDeviceCooperativeVectorProperties(m_device, &nvPropertyCount, nullptr)
    );
    std::vector<NVAPI_COOPERATIVE_VECTOR_PROPERTIES> nvProperties(nvPropertyCount);
    SLANG_RHI_NVAPI_RETURN_ON_FAIL(
        NvAPI_D3D12_GetPhysicalDeviceCooperativeVectorProperties(m_device, &nvPropertyCount, nvProperties.data())
    );
    for (const auto& nvProps : nvProperties)
    {
        CooperativeVectorProperties props;
        props.inputType = translateCooperativeVectorComponentType(nvProps.inputType);
        props.inputInterpretation = translateCooperativeVectorComponentType(nvProps.inputInterpretation);
        props.matrixInterpretation = translateCooperativeVectorComponentType(nvProps.matrixInterpretation);
        props.biasInterpretation = translateCooperativeVectorComponentType(nvProps.biasInterpretation);
        props.resultType = translateCooperativeVectorComponentType(nvProps.resultType);
        props.transpose = nvProps.transpose;
        m_cooperativeVectorProperties.push_back(props);
    }
    return SLANG_OK;
}

Result DeviceImpl::getCooperativeVectorMatrixSizeNVAPI(
    uint32_t rowCount,
    uint32_t colCount,
    CooperativeVectorComponentType componentType,
    CooperativeVectorMatrixLayout layout,
    size_t rowColumnStride,
    size_t* outSize
)
{
    NVAPI_CONVERT_COOPERATIVE_VECTOR_MATRIX_DESC nvDesc = {};
    nvDesc.version = NVAPI_CONVERT_COOPERATIVE_VECTOR_MATRIX_DESC_VER1;
    nvDesc.pDstSize = outSize;
    nvDesc.srcComponentType = translateCooperativeVectorComponentType(componentType);
    nvDesc.dstComponentType = translateCooperativeVectorComponentType(componentType);
    nvDesc.numRows = rowCount;
    nvDesc.numColumns = colCount;
    nvDesc.srcLayout = translateCooperativeVectorMatrixLayout(layout);
    nvDesc.srcStride = rowColumnStride;
    nvDesc.dstLayout = translateCooperativeVectorMatrixLayout(layout);
    nvDesc.dstStride = rowColumnStride;
    SLANG_RHI_NVAPI_RETURN_ON_FAIL(NvAPI_D3D12_ConvertCooperativeVectorMatrix(m_device, nullptr, &nvDesc));
    return SLANG_OK;
}

Result DeviceImpl::convertCooperativeVectorMatrixNVAPI(
    void* dstBuffer,
    const CooperativeVectorMatrixDesc* dstDescs,
    const void* srcBuffer,
    const CooperativeVectorMatrixDesc* srcDescs,
    uint32_t matrixCount
)
{
    short_vector<NVAPI_CONVERT_COOPERATIVE_VECTOR_MATRIX_DESC> nvDescs;
    for (uint32_t i = 0; i < matrixCount; ++i)
    {
        const CooperativeVectorMatrixDesc& dstDesc = dstDescs[i];
        const CooperativeVectorMatrixDesc& srcDesc = srcDescs[i];
        NVAPI_CONVERT_COOPERATIVE_VECTOR_MATRIX_DESC nvDesc = {};
        nvDesc.version = NVAPI_CONVERT_COOPERATIVE_VECTOR_MATRIX_DESC_VER1;
        nvDesc.srcSize = srcDesc.size;
        nvDesc.srcData.pHostAddress = (uint8_t*)srcBuffer + srcDesc.offset;
        nvDesc.pDstSize = (size_t*)&dstDesc.size;
        nvDesc.dstData.pHostAddress = (uint8_t*)dstBuffer + dstDesc.offset;
        nvDesc.srcComponentType = translateCooperativeVectorComponentType(srcDesc.componentType);
        nvDesc.dstComponentType = translateCooperativeVectorComponentType(dstDesc.componentType);
        nvDesc.numRows = srcDesc.rowCount;
        nvDesc.numColumns = srcDesc.colCount;
        nvDesc.srcLayout = translateCooperativeVectorMatrixLayout(srcDesc.layout);
        nvDesc.srcStride = srcDesc.rowColumnStride;
        nvDesc.dstLayout = translateCooperativeVectorMatrixLayout(dstDesc.layout);
        nvDesc.dstStride = dstDesc.rowColumnStride;
        nvDescs.push_back(nvDesc);
    }
    SLANG_RHI_NVAPI_RETURN_ON_FAIL(
        NvAPI_D3D12_ConvertCooperativeVectorMatrixMultiple(m_device, nullptr, nvDescs.data(), (NvU32)nvDescs.size())
    );
    return SLANG_OK;
}

#endif // SLANG_RHI_ENABLE_NVAPI

void* DeviceImpl::loadProc(SharedLibraryHandle module, const char* name)
{
    void* proc = findSymbolAddressByName(module, name);
    if (!proc)
    {
        fprintf(stderr, "error: failed load symbol '%s'\n", name);
        return nullptr;
    }
    return proc;
}

DeviceImpl::~DeviceImpl()
{
#if SLANG_RHI_ENABLE_NVAPI
    if (m_raytracingValidationHandle)
    {
        SLANG_RHI_NVAPI_CHECK(
            NvAPI_D3D12_UnregisterRaytracingValidationMessageCallback(m_device5, m_raytracingValidationHandle)
        );
    }
#endif

    // Wait and release command-owned allocations while their heaps and device are still valid.
    if (m_queue)
    {
        m_queue->waitAndReleaseCommandBuffers();
    }

    m_shaderCache.free();
    m_shaderObjectLayoutCache = decltype(m_shaderObjectLayoutCache)();

    m_uploadHeap.release();
    m_readbackHeap.release();

    if (m_queue)
    {
        m_queue->shutdown();
        m_queue.setNull();
    }

    m_bindlessDescriptorSet.setNull();

    for (const auto& [_, allocation] : m_nullDescriptors)
    {
        m_cpuCbvSrvUavHeap->free(allocation);
    }
    if (m_nullSamplerDescriptor)
    {
        m_cpuSamplerHeap->free(m_nullSamplerDescriptor);
    }

    if (m_validationMessageCallbackCookie)
    {
        ComPtr<ID3D12InfoQueue1> infoQueue1;
        if (SLANG_SUCCEEDED(m_device->QueryInterface(infoQueue1.writeRef())))
        {
            infoQueue1->UnregisterMessageCallback(m_validationMessageCallbackCookie);
            m_validationMessageCallbackCookie = 0;
        }
    }
}

void DeviceImpl::deferDelete(Resource* resource)
{
    SLANG_RHI_ASSERT(m_queue != nullptr);
    m_queue->deferDelete(resource);
}

} // namespace rhi::d3d12
