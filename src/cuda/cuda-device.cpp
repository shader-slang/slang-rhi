#include "cuda-device.h"
#include "cuda-resource-heap.h"
#include "cuda-backend.h"
#include "cuda-command.h"
#include "cuda-buffer.h"
#include "cuda-pipeline.h"
#include "cuda-query.h"
#include "cuda-sampler.h"
#include "cuda-shader-object-layout.h"
#include "cuda-shader-object.h"
#include "cuda-shader-program.h"
#include "cuda-texture.h"
#include "cuda-acceleration-structure.h"
#include "cuda-shader-table.h"
#include "cuda-utils.h"
#include "cuda-heap.h"
#include "cuda-nvrtc.h"
#include "synthetic-resource-bindings.h"

#include "core/deferred.h"
#include "core/platform.h"

#include <filesystem>

namespace rhi::cuda {

struct ComputeCapabilityInfo
{
    int major;
    int minor;
    Capability capability;
};

// List of compute capabilities. This is in order from lowest to highest.
// These are driver-reported hardware tiers and do not imply downstream compiler support.
static ComputeCapabilityInfo kKnownComputeCapabilities[] = {
#define COMPUTE_CAPABILITY(major, minor) {major, minor, Capability::_cuda_sm_##major##_##minor}
    COMPUTE_CAPABILITY(1, 0),  COMPUTE_CAPABILITY(1, 1),  COMPUTE_CAPABILITY(1, 2),  COMPUTE_CAPABILITY(1, 3),
    COMPUTE_CAPABILITY(2, 0),  COMPUTE_CAPABILITY(2, 1),  COMPUTE_CAPABILITY(3, 0),  COMPUTE_CAPABILITY(3, 2),
    COMPUTE_CAPABILITY(3, 5),  COMPUTE_CAPABILITY(3, 7),  COMPUTE_CAPABILITY(4, 0),  COMPUTE_CAPABILITY(5, 0),
    COMPUTE_CAPABILITY(5, 2),  COMPUTE_CAPABILITY(5, 3),  COMPUTE_CAPABILITY(6, 0),  COMPUTE_CAPABILITY(6, 1),
    COMPUTE_CAPABILITY(6, 2),  COMPUTE_CAPABILITY(7, 0),  COMPUTE_CAPABILITY(7, 2),  COMPUTE_CAPABILITY(7, 5),
    COMPUTE_CAPABILITY(8, 0),  COMPUTE_CAPABILITY(8, 6),  COMPUTE_CAPABILITY(8, 7),  COMPUTE_CAPABILITY(8, 8),
    COMPUTE_CAPABILITY(8, 9),  COMPUTE_CAPABILITY(9, 0),  COMPUTE_CAPABILITY(10, 0), COMPUTE_CAPABILITY(10, 1),
    COMPUTE_CAPABILITY(10, 3), COMPUTE_CAPABILITY(11, 0), COMPUTE_CAPABILITY(12, 0), COMPUTE_CAPABILITY(12, 1),
#undef COMPUTE_CAPABILITY
};

DeviceImpl::DeviceImpl() {}

DeviceImpl::~DeviceImpl()
{
    if (m_ctx.context)
    {
        SLANG_CUDA_CTX_SCOPE(this);

        // Wait and release command-owned allocations while their heaps and device are still valid.
        if (m_queue)
        {
            m_queue->waitAndReleaseCommandBuffers();
        }

        m_shaderCache.free();
        m_uploadHeap.release();
        m_readbackHeap.release();
        m_clearEngine.release();

        if (m_queue)
        {
            m_queue->shutdown();
            m_queue.setNull();
        }
        m_deviceMemHeap.setNull();
        m_hostMemHeap.setNull();

        m_ctx.optixContext.setNull();
    }

    if (m_ownsContext && m_ctx.context)
    {
        SLANG_CUDA_ASSERT_ON_FAIL(cuDevicePrimaryCtxRelease(m_ctx.device));
    }
}

Result DeviceImpl::initialize(const DeviceDesc& desc, BackendImpl* backend)
{
    SLANG_RETURN_ON_FAIL(Device::initialize(desc));

    if (!rhiCudaDriverApiInit())
    {
        printError("Failed to initialize CUDA driver API.");
        return SLANG_FAIL;
    }

    SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuInit(0), this);

    void* existingOptixDeviceContext = nullptr;

    for (const auto& handle : desc.existingDeviceHandles.handles)
    {
        if (handle.type == NativeHandleType::CUdevice)
        {
            m_ctx.device = (CUdevice)handle.value;
        }
        else if (handle.type == NativeHandleType::CUcontext)
        {
            m_ctx.context = (CUcontext)handle.value;
        }
        else if (handle.type == NativeHandleType::OptixDeviceContext)
        {
            existingOptixDeviceContext = (void*)handle.value;
        }
    }

    if (m_ctx.context)
    {
        // User provided context. Get the device from it to be sure it matches.
        SLANG_CUDA_CTX_SCOPE(this);
        SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuCtxGetDevice(&m_ctx.device), this);
    }
    else if (m_ctx.device >= 0)
    {
        // User provided device. Create a context for it.
        SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuDevicePrimaryCtxRetain(&m_ctx.context, m_ctx.device), this);
        m_ownsContext = true;
    }
    else
    {
        // User provided no external handles, so we need to create a device and context.
        const AdapterImpl* adapter = nullptr;
        SLANG_RETURN_ON_FAIL(selectAdapter(this, backend->getAdapters(), desc, adapter));
        SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuDeviceGet(&m_ctx.device, adapter->m_deviceIndex), this);
        SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuDevicePrimaryCtxRetain(&m_ctx.context, m_ctx.device), this);
        m_ownsContext = true;
    }

    // If no CUDA context is current, set ours so it persists after initialization.
    // If another context is already current, leave it alone - callers should use
    // setCudaContextCurrent() to explicitly manage the active context.
    {
        CUcontext currentContext = nullptr;
        cuCtxGetCurrent(&currentContext);
        if (currentContext == nullptr)
        {
            SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuCtxSetCurrent(m_ctx.context), this);
        }
    }

    // Push/pop our context for the remainder of initialization.
    SLANG_CUDA_CTX_SCOPE(this);

    // Initialize device info
    {
        m_info.deviceType = DeviceType::CUDA;
        m_info.apiName = "CUDA";
        char deviceName[256];
        SLANG_CUDA_ASSERT_ON_FAIL(cuDeviceGetName(deviceName, sizeof(deviceName), m_ctx.device));
        m_adapterName = deviceName;
        m_info.adapterName = m_adapterName.data();
        m_info.adapterLUID = getAdapterLUID(m_ctx.device);
        m_info.timestampFrequency = 1000000;
    }

    // Query device limits
    {
        auto getAttribute = [&](CUdevice_attribute attribute) -> int
        {
            int value = 0;
            cuDeviceGetAttribute(&value, attribute, m_ctx.device);
            return value;
        };

        DeviceLimits limits = {};

        size_t totalMem = 0;
        SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuDeviceTotalMem(&totalMem, m_ctx.device), this);
        limits.maxBufferSize = totalMem;

        limits.maxTextureDimension1D = getAttribute(CU_DEVICE_ATTRIBUTE_MAXIMUM_SURFACE1D_WIDTH);
        limits.maxTextureDimension2D = min({
            getAttribute(CU_DEVICE_ATTRIBUTE_MAXIMUM_SURFACE2D_WIDTH),
            getAttribute(CU_DEVICE_ATTRIBUTE_MAXIMUM_SURFACE2D_HEIGHT),
        });
        limits.maxTextureDimension3D = min({
            getAttribute(CU_DEVICE_ATTRIBUTE_MAXIMUM_SURFACE3D_WIDTH),
            getAttribute(CU_DEVICE_ATTRIBUTE_MAXIMUM_SURFACE3D_HEIGHT),
            getAttribute(CU_DEVICE_ATTRIBUTE_MAXIMUM_SURFACE3D_DEPTH),
        });
        limits.maxTextureDimensionCube = getAttribute(CU_DEVICE_ATTRIBUTE_MAXIMUM_SURFACECUBEMAP_WIDTH);
        limits.maxTextureLayers = min({
            getAttribute(CU_DEVICE_ATTRIBUTE_MAXIMUM_SURFACE1D_LAYERED_LAYERS),
            getAttribute(CU_DEVICE_ATTRIBUTE_MAXIMUM_SURFACE2D_LAYERED_LAYERS),
        });

        limits.maxComputeThreadsPerGroup = getAttribute(CU_DEVICE_ATTRIBUTE_MAX_THREADS_PER_BLOCK);
        limits.maxComputeThreadGroupSize[0] = getAttribute(CU_DEVICE_ATTRIBUTE_MAX_BLOCK_DIM_X);
        limits.maxComputeThreadGroupSize[1] = getAttribute(CU_DEVICE_ATTRIBUTE_MAX_BLOCK_DIM_Y);
        limits.maxComputeThreadGroupSize[2] = getAttribute(CU_DEVICE_ATTRIBUTE_MAX_BLOCK_DIM_Z);
        limits.maxComputeDispatchThreadGroups[0] = getAttribute(CU_DEVICE_ATTRIBUTE_MAX_GRID_DIM_X);
        limits.maxComputeDispatchThreadGroups[1] = getAttribute(CU_DEVICE_ATTRIBUTE_MAX_GRID_DIM_Y);
        limits.maxComputeDispatchThreadGroups[2] = getAttribute(CU_DEVICE_ATTRIBUTE_MAX_GRID_DIM_Z);

        int warpSize = getAttribute(CU_DEVICE_ATTRIBUTE_WARP_SIZE);
        if (warpSize > 0)
        {
            limits.minWaveSize = uint32_t(warpSize);
            limits.maxWaveSize = uint32_t(warpSize);
        }

        m_info.limits = limits;
    }

    // Initialize features & capabilities
    addFeature(Feature::HardwareDevice);
    addFeature(Feature::ResourceHeaps);
    addFeature(Feature::ResourceAliasing);
    addFeature(Feature::ParameterBlock);
    addFeature(Feature::Bindless);
#if SLANG_RHI_ENABLE_VULKAN
    // Supports surface/swapchain (implemented in Vulkan).
    addFeature(Feature::Surface);
#endif
    addFeature(Feature::CustomBorderColor);
    addFeature(Feature::CombinedTextureSampler);
    addFeature(Feature::TimestampQuery);
    addFeature(Feature::TimestampCalibration);
    addFeature(Feature::Pointer);

    {
        int cooperativeLaunch = 0;
        cuDeviceGetAttribute(&cooperativeLaunch, CU_DEVICE_ATTRIBUTE_COOPERATIVE_LAUNCH, m_ctx.device);
        if (cooperativeLaunch && cuLaunchKernelEx && cuOccupancyMaxActiveBlocksPerMultiprocessor)
            addFeature(Feature::CooperativeLaunch);
    }

    int computeCapabilityMajor = 0;
    int computeCapabilityMinor = 0;
    SLANG_CUDA_RETURN_ON_FAIL_REPORT(
        cuDeviceGetAttribute(&computeCapabilityMajor, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR, m_ctx.device),
        this
    );
    SLANG_CUDA_RETURN_ON_FAIL_REPORT(
        cuDeviceGetAttribute(&computeCapabilityMinor, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR, m_ctx.device),
        this
    );

    auto hasComputeCapability = [&](int major, int minor = 0) -> bool
    {
        return (computeCapabilityMajor > major) || (computeCapabilityMajor == major && computeCapabilityMinor >= minor);
    };

    // Conservative thresholds to avoid false positive feature advertisement.
    if (hasComputeCapability(2, 0))
    {
        addFeature(Feature::Double);
        addFeature(Feature::Int16);
        addFeature(Feature::Int64);
        addFeature(Feature::AtomicFloat);
        addFeature(Feature::AtomicInt64);
        addFeature(Feature::RealtimeClock);
    }
    if (hasComputeCapability(3, 0))
    {
        addFeature(Feature::WaveOps);
    }
    if (hasComputeCapability(6, 0))
    {
        addFeature(Feature::Half);
    }
    if (hasComputeCapability(7, 0))
    {
        addFeature(Feature::AtomicHalf);
    }
    if (hasComputeCapability(8, 0))
    {
        addFeature(Feature::Bfloat16);
    }
    if (hasComputeCapability(8, 9))
    {
        addFeature(Feature::Float8);
    }
    if (hasComputeCapability(9, 0))
    {
        addFeature(Feature::AtomicBfloat16);
    }

    addCapability(Capability::cuda);

    // Detect supported compute capabilities
    for (const auto& cc : kKnownComputeCapabilities)
    {
        if (hasComputeCapability(cc.major, cc.minor))
        {
            addCapability(cc.capability);
        }
    }

    optix::ContextDesc optixContextDesc = {};
    optixContextDesc.device = this;
    optixContextDesc.requiredOptixVersion = desc.requiredOptixVersion;
    optixContextDesc.existingOptixDeviceContext = existingOptixDeviceContext;
    optixContextDesc.enableRayTracingValidation = desc.enableRayTracingValidation;
    if (SLANG_SUCCEEDED(optix::createContext(optixContextDesc, m_ctx.optixContext.writeRef())))
    {
        addFeature(Feature::AccelerationStructure);
        addFeature(Feature::RayTracing);
        addFeature(Feature::OpacityMicromap);
        uint32_t optixVersion = m_ctx.optixContext->getOptixVersion();
        m_info.optixVersion = optixVersion;
        if (optixVersion >= 80100)
        {
            addFeature(Feature::ShaderExecutionReordering);
        }
        if (optixVersion >= 90000)
        {
            addFeature(Feature::AccelerationStructureSpheres);
            addFeature(Feature::AccelerationStructureLinearSweptSpheres);
            if (m_ctx.optixContext->getClusterAccelerationSupport())
            {
                addFeature(Feature::ClusterAccelerationStructure);
            }
            if (m_ctx.optixContext->getCooperativeVectorSupport())
            {
                addFeature(Feature::CooperativeVector);
                // Slang's optix_coopvec capability implies _cuda_sm_9_0. Keep exposing the
                // API feature on every device supported by OptiX, but only enable the native
                // OptiX shader path when the device also supports the implied architecture.
                if (hasComputeCapability(9, 0))
                {
                    addCapability(Capability::optix_coopvec);
                }
            }
        }
    }

    // Configure headers only after the OptiX runtime (including fallback) has been selected.
    std::string optixIncludeArg;
    std::vector<slang::CompilerOptionEntry> compilerOptions;
    if (desc.optixDeviceHeaderRoot && m_info.optixVersion != 0)
    {
        uint32_t version = m_info.optixVersion;
        std::string tag = std::to_string(version / 10000) + "_" + std::to_string((version % 10000) / 100);
        auto path = std::filesystem::path(desc.optixDeviceHeaderRoot) / tag;
        std::error_code error;
        if (!std::filesystem::is_regular_file(path / "optix.h", error))
        {
            printError("OptiX %u device header not found: %s", version, (path / "optix.h").string().c_str());
            return SLANG_E_INVALID_ARG;
        }

        // DownstreamArgs separates arguments with newlines, so spaces need no shell quoting.
        optixIncludeArg = "-I" + path.string();
        slang::CompilerOptionEntry option = {};
        option.name = slang::CompilerOptionName::DownstreamArgs;
        option.value.kind = slang::CompilerOptionValueKind::String;
        option.value.stringValue0 = "nvrtc";
        option.value.stringValue1 = optixIncludeArg.c_str();
        compilerOptions.push_back(option);
    }

    // Slang compiles shaders with NVRTC, which, unlike nvcc, doesn't search the CCCL headers directory
    // of CUDA 13.0 and later. Add it, so shaders can include CUDA headers that need CCCL, such as
    // <cooperative_groups.h>. Slang adds the toolkit's include directory itself.
    NVRTC nvrtc;
    SLANG_RETURN_ON_FAIL(nvrtc.initialize(m_debugCallback));
    std::string ccclIncludeArg;
    if (!nvrtc.getCCCLIncludePath().empty())
    {
        ccclIncludeArg = "-I" + nvrtc.getCCCLIncludePath();
        slang::CompilerOptionEntry option = {};
        option.name = slang::CompilerOptionName::DownstreamArgs;
        option.value.kind = slang::CompilerOptionValueKind::String;
        option.value.stringValue0 = "nvrtc";
        option.value.stringValue1 = ccclIncludeArg.c_str();
        compilerOptions.push_back(option);
    }

    // Initialize slang context
    SLANG_RETURN_ON_FAIL(m_slangContext.initialize(
        desc.slang,
        SLANG_PTX,
        nullptr,
        getCapabilities(),
        std::array{slang::PreprocessorMacroDesc{"__CUDA__", "1"}},
        compilerOptions
    ));

    // Initialize format support table
    for (size_t formatIndex = 0; formatIndex < size_t(Format::_Count); ++formatIndex)
    {
        Format format = Format(formatIndex);
        FormatSupport formatSupport = FormatSupport::None;
        if (isFormatSupported(format))
        {
            formatSupport |= FormatSupport::CopySource;
            formatSupport |= FormatSupport::CopyDestination;
            formatSupport |= FormatSupport::Texture;
            formatSupport |= FormatSupport::ShaderLoad;
            formatSupport |= FormatSupport::ShaderSample;
            formatSupport |= FormatSupport::ShaderUavLoad;
            formatSupport |= FormatSupport::ShaderUavStore;
            formatSupport |= FormatSupport::ShaderAtomic;
        }
        m_formatSupport[formatIndex] = formatSupport;
    }

    m_queue = new CommandQueueImpl(this, QueueType::Graphics);
    SLANG_RETURN_ON_FAIL(m_queue->init());

    // Create 2 heaps. On CUDA both Upload and ReadBack just use host memory,
    // so we only need one for DeviceLocal and one for Upload/ReadBack.
    ComPtr<IHeap> heapPtr;
    HeapDesc heapDesc = {};

    heapDesc.memoryType = MemoryType::Upload;
    heapDesc.label = "Device upload heap";
    SLANG_RETURN_ON_FAIL(createHeap(heapDesc, heapPtr.writeRef()));
    m_hostMemHeap = checked_cast<HeapImpl*>(heapPtr.get());

    heapDesc.memoryType = MemoryType::DeviceLocal;
    heapDesc.label = "Device local heap";
    SLANG_RETURN_ON_FAIL(createHeap(heapDesc, heapPtr.writeRef()));
    m_deviceMemHeap = checked_cast<HeapImpl*>(heapPtr.get());

    // Register heaps with the base Device class for reporting
    m_globalHeaps.push_back(m_hostMemHeap);
    m_globalHeaps.push_back(m_deviceMemHeap);

    SLANG_RETURN_ON_FAIL(m_clearEngine.initialize(this, nvrtc));

    SLANG_RETURN_ON_FAIL(checkRequiredFeatures(desc));

    return SLANG_OK;
}

void DeviceImpl::deferDelete(Resource* resource)
{
    SLANG_RHI_ASSERT(m_queue != nullptr);
    m_queue->deferDelete(resource);
}

Result DeviceImpl::getNativeDeviceHandles(DeviceNativeHandles* outHandles)
{
    outHandles->handles[0].type = NativeHandleType::CUdevice;
    outHandles->handles[0].value = m_ctx.device;
    outHandles->handles[1] = {};
    if (m_ctx.optixContext)
    {
        outHandles->handles[1].type = NativeHandleType::OptixDeviceContext;
        outHandles->handles[1].value = (uint64_t)m_ctx.optixContext->getOptixDeviceContext();
    }
    outHandles->handles[2].type = NativeHandleType::CUcontext;
    outHandles->handles[2].value = (uint64_t)m_ctx.context;
    return SLANG_OK;
}

Result DeviceImpl::createQueryPool(const QueryPoolDesc& desc, IQueryPool** outPool)
{
    switch (desc.type)
    {
    case QueryType::Timestamp:
    {
        RefPtr<QueryPoolImpl> pool = new QueryPoolImpl(this, desc);
        SLANG_RETURN_ON_FAIL(pool->init());
        returnComPtr(outPool, pool);
        return SLANG_OK;
    }
    case QueryType::AccelerationStructureCompactedSize:
    {
        RefPtr<PlainBufferProxyQueryPoolImpl> pool = new PlainBufferProxyQueryPoolImpl(this, desc);
        SLANG_RETURN_ON_FAIL(pool->init());
        returnComPtr(outPool, pool);
        return SLANG_OK;
        break;
    }
    default:
        return SLANG_FAIL;
    }
}

Result DeviceImpl::createShaderObjectLayout(
    slang::ISession* session,
    slang::TypeLayoutReflection* typeLayout,
    ShaderObjectLayout** outLayout
)
{
    RefPtr<ShaderObjectLayoutImpl> cudaLayout;
    cudaLayout = new ShaderObjectLayoutImpl(this, session, typeLayout);
    returnRefPtr(outLayout, cudaLayout);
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
    if (!m_ctx.optixContext)
    {
        return SLANG_E_NOT_AVAILABLE;
    }
    RefPtr<ShaderTableImpl> result = new ShaderTableImpl(this, desc);
    returnComPtr(outShaderTable, result);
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
            shaderProgram->linkedProgram->getLayout(),
            shaderProgram->getSyntheticResourceBindingState(),
            shaderProgram->m_rootObjectLayout.writeRef()
        )
    );
    returnComPtr(outProgram, shaderProgram);
    return SLANG_OK;
}

void* DeviceImpl::map(IBuffer* buffer)
{
    return checked_cast<BufferImpl*>(buffer)->m_cudaMemory;
}

void DeviceImpl::unmap(IBuffer* buffer)
{
    SLANG_UNUSED(buffer);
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

Result DeviceImpl::createSampler(const SamplerDesc& desc, ISampler** outSampler)
{
    RefPtr<SamplerImpl> samplerImpl = new SamplerImpl(this, desc);
    returnComPtr(outSampler, samplerImpl);
    return SLANG_OK;
}

Result DeviceImpl::createInputLayout(const InputLayoutDesc& desc, IInputLayout** outLayout)
{
    SLANG_UNUSED(desc);
    SLANG_UNUSED(outLayout);
    return SLANG_E_NOT_AVAILABLE;
}

Result DeviceImpl::readTexture(
    ITexture* texture,
    uint32_t layer,
    uint32_t mip,
    const SubresourceLayout& layout,
    void* outData
)
{
    auto textureImpl = checked_cast<TextureImpl*>(texture);

    CUarray srcArray = textureImpl->m_cudaArray;
    if (textureImpl->m_cudaMipMappedArray)
    {
        SLANG_CUDA_RETURN_ON_FAIL_REPORT(
            cuMipmappedArrayGetLevel(&srcArray, textureImpl->m_cudaMipMappedArray, mip),
            this
        );
    }

    CUDA_MEMCPY3D copyParam = {};
    copyParam.dstMemoryType = CU_MEMORYTYPE_HOST;
    copyParam.dstHost = outData;
    copyParam.dstPitch = layout.rowPitch;
    copyParam.srcMemoryType = CU_MEMORYTYPE_ARRAY;
    copyParam.srcArray = srcArray;
    copyParam.srcZ = layer;
    copyParam.WidthInBytes = layout.rowPitch;
    copyParam.Height = (layout.size.height + layout.blockHeight - 1) / layout.blockHeight;
    copyParam.Depth = layout.size.depth;
    SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuMemcpy3D(&copyParam), this);

    return SLANG_OK;
}

Result DeviceImpl::readBuffer(IBuffer* buffer, size_t offset, size_t size, void* outData)
{
    auto bufferImpl = checked_cast<BufferImpl*>(buffer);
    if (offset + size > bufferImpl->m_desc.size)
    {
        return SLANG_FAIL;
    }
    SLANG_CUDA_RETURN_ON_FAIL_REPORT(
        cuMemcpy((CUdeviceptr)outData, (CUdeviceptr)((uint8_t*)bufferImpl->m_cudaMemory + offset), size),
        this
    );
    return SLANG_OK;
}

Result DeviceImpl::getAccelerationStructureSizes(
    const AccelerationStructureBuildDesc& desc,
    AccelerationStructureSizes* outSizes
)
{
    if (!m_ctx.optixContext)
    {
        return SLANG_E_NOT_AVAILABLE;
    }
    return m_ctx.optixContext->getAccelerationStructureSizes(desc, outSizes);
}

Result DeviceImpl::getMicromapSizes(const MicromapBuildDesc& desc, MicromapSizes* outSizes)
{
    if (!m_ctx.optixContext)
        return SLANG_E_NOT_AVAILABLE;
    return m_ctx.optixContext->getMicromapSizes(desc, outSizes);
}

Result DeviceImpl::getClusterOperationSizes(const ClusterOperationParams& params, ClusterOperationSizes* outSizes)
{
    if (!m_ctx.optixContext)
    {
        return SLANG_E_NOT_AVAILABLE;
    }
    return m_ctx.optixContext->getClusterOperationSizes(params, outSizes);
}

Result DeviceImpl::createAccelerationStructure(
    const AccelerationStructureDesc& desc,
    IAccelerationStructure** outAccelerationStructure
)
{
    if (!m_ctx.optixContext)
    {
        return SLANG_E_NOT_AVAILABLE;
    }
    RefPtr<AccelerationStructureImpl> result = new AccelerationStructureImpl(this, desc);
    SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuMemAlloc(&result->m_buffer, desc.size), this);
    returnComPtr(outAccelerationStructure, result);
    return SLANG_OK;
}

Result DeviceImpl::createMicromap(const MicromapDesc& desc, IMicromap** outMicromap)
{
    if (!m_ctx.optixContext)
        return SLANG_E_NOT_AVAILABLE;
    RefPtr<MicromapImpl> result = new MicromapImpl(this, desc);
    SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuMemAlloc(&result->m_buffer, desc.size), this);
    returnComPtr(outMicromap, result);
    return SLANG_OK;
}

Result DeviceImpl::getCooperativeVectorProperties(CooperativeVectorProperties* properties, uint32_t* propertiesCount)
{
    if (!hasFeature(Feature::CooperativeVector))
    {
        return SLANG_E_NOT_AVAILABLE;
    }
    if (m_cooperativeVectorProperties.empty())
    {
#define ADD_PROPERTIES(inputType, inputInterpretation, matrixInterpretation, biasInterpretation, resultType)           \
    m_cooperativeVectorProperties.push_back({                                                                          \
        CooperativeVectorComponentType::inputType,                                                                     \
        CooperativeVectorComponentType::inputInterpretation,                                                           \
        CooperativeVectorComponentType::matrixInterpretation,                                                          \
        CooperativeVectorComponentType::biasInterpretation,                                                            \
        CooperativeVectorComponentType::resultType,                                                                    \
        false /* transpose */                                                                                          \
    })
        // OptiX has hardcoded support for these cooperative vector types.
        ADD_PROPERTIES(Float16, Float16, Float16, Float16, Float16);
        ADD_PROPERTIES(Float16, FloatE4M3, FloatE4M3, Float16, Float16);
        ADD_PROPERTIES(Float16, FloatE5M2, FloatE5M2, Float16, Float16);
#undef ADD_PROPERTIES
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
    if (m_ctx.optixContext)
    {
        return m_ctx.optixContext
            ->getCooperativeVectorMatrixSize(rowCount, colCount, componentType, layout, rowColumnStride, outSize);
    }
    return SLANG_E_NOT_AVAILABLE;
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
    if (m_ctx.optixContext)
    {
        CUdeviceptr dstPtr = 0;
        CUdeviceptr srcPtr = 0;
        // Free the temporary device allocations on every exit path.
        SLANG_RHI_DEFERRED({
            if (srcPtr)
                SLANG_CUDA_ASSERT_ON_FAIL(cuMemFree(srcPtr));
            if (dstPtr)
                SLANG_CUDA_ASSERT_ON_FAIL(cuMemFree(dstPtr));
        });
        SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuMemAlloc(&dstPtr, dstBufferSize), this);
        SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuMemAlloc(&srcPtr, srcBufferSize), this);
        SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuMemcpyHtoD(srcPtr, srcBuffer, srcBufferSize), this);

        SLANG_RETURN_ON_FAIL(
            m_ctx.optixContext->convertCooperativeVectorMatrix(0, dstPtr, dstDescs, srcPtr, srcDescs, matrixCount)
        );

        SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuMemcpyDtoH(dstBuffer, dstPtr, dstBufferSize), this);

        return SLANG_OK;
    }
    return SLANG_E_NOT_AVAILABLE;
}

void DeviceImpl::customizeShaderObject(ShaderObject* shaderObject)
{
    shaderObject->m_setBindingHook = shaderObjectSetBinding;
}

Result DeviceImpl::createResourceHeap(const ResourceHeapDesc& desc, IResourceHeap** outHeap)
{
    SLANG_RETURN_ON_FAIL(validateResourceHeapDesc(this, desc));
    ResourceHeapUsage usage = desc.usage;
    if (usage == ResourceHeapUsage::None)
    {
        for (uint32_t i = 0; i < desc.requirementCount; ++i)
            usage |= desc.requirements[i].usage;
    }
    if (!isResourceHeapUsageCompatible(ResourceHeapUsage::Buffers, usage))
        return SLANG_E_NOT_AVAILABLE;

    RefPtr<ResourceHeapImpl> heap = new ResourceHeapImpl(this, desc);
    SLANG_RETURN_ON_FAIL(heap->init());
    returnComPtr(outHeap, heap);
    return SLANG_OK;
}

Result DeviceImpl::getBufferMemoryRequirements(const BufferDesc& desc_, ResourceMemoryRequirements* outRequirements)
{
    resetResourceMemoryRequirements(outRequirements);
    BufferDesc desc = fixupBufferDesc(desc_);
    outRequirements->size = desc.size;
    outRequirements->alignment = 256;
    outRequirements->heapAlignment = 1;
    outRequirements->memoryType = desc.memoryType;
    outRequirements->usage = ResourceHeapUsage::Buffers;
    outRequirements->flags = is_set(desc.usage, BufferUsage::Shared)
                                 ? ResourceMemoryRequirementFlags::RequiresDedicatedAllocation
                                 : ResourceMemoryRequirementFlags::None;
    setResourceHeapCompatibility(*outRequirements, this);
    return SLANG_OK;
}

Result DeviceImpl::getTextureMemoryRequirements(const TextureDesc& desc_, ResourceMemoryRequirements* outRequirements)
{
    SLANG_UNUSED(desc_);
    resetResourceMemoryRequirements(outRequirements);
    return SLANG_E_NOT_AVAILABLE;
}

Result DeviceImpl::getTextureAllocationInfo(const TextureDesc& desc_, Size* outSize, Size* outAlignment)
{
    TextureDesc desc = fixupTextureDesc(desc_);
    const FormatInfo& formatInfo = getFormatInfo(desc.format);

    // Query texture base address alignment from CUDA device
    int textureAlignment = 0;
    SLANG_CUDA_RETURN_ON_FAIL_REPORT(
        cuDeviceGetAttribute(&textureAlignment, CU_DEVICE_ATTRIBUTE_TEXTURE_ALIGNMENT, m_ctx.device),
        this
    );
    Size alignment = static_cast<Size>(textureAlignment);

    // Query texture pitch (row) alignment from CUDA device
    int texturePitchAlignment = 0;
    SLANG_CUDA_RETURN_ON_FAIL_REPORT(
        cuDeviceGetAttribute(&texturePitchAlignment, CU_DEVICE_ATTRIBUTE_TEXTURE_PITCH_ALIGNMENT, m_ctx.device),
        this
    );
    Size rowAlignment = static_cast<Size>(texturePitchAlignment);

    auto alignTo = [](Size size, Size align) -> Size
    {
        return ((size + align - 1) / align) * align;
    };

    Size size = 0;
    Extent3D extent = desc.size;

    for (uint32_t mip = 0; mip < desc.mipCount; ++mip)
    {
        Size rowSize =
            ((extent.width + formatInfo.blockWidth - 1) / formatInfo.blockWidth) * formatInfo.blockSizeInBytes;
        rowSize = alignTo(rowSize, rowAlignment);
        Size sliceSize = rowSize * ((extent.height + formatInfo.blockHeight - 1) / formatInfo.blockHeight);
        size += sliceSize * extent.depth;
        extent.width = max(1u, extent.width >> 1);
        extent.height = max(1u, extent.height >> 1);
        extent.depth = max(1u, extent.depth >> 1);
    }
    size = alignTo(size, alignment);
    size *= desc.getLayerCount();

    *outSize = size;
    *outAlignment = alignment;

    return SLANG_OK;
}

Result DeviceImpl::getTextureRowAlignment(Format format, Size* outAlignment)
{
    *outAlignment = 1;
    return SLANG_OK;
}

Result DeviceImpl::setCudaContextCurrent()
{
    SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuCtxSetCurrent(m_ctx.context), this);
    return SLANG_OK;
}

Result DeviceImpl::pushCudaContext()
{
    SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuCtxPushCurrent(m_ctx.context), this);
    return SLANG_OK;
}

Result DeviceImpl::popCudaContext()
{
    CUcontext ctx;
    SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuCtxPopCurrent(&ctx), this);
    return SLANG_OK;
}

Result installOptixPreLaunchCallback(IDevice* device, const OptixPreLaunchCallbackDesc& desc)
{
    auto deviceImpl = dynamic_cast<DeviceImpl*>(device);
    if (!deviceImpl || !deviceImpl->m_ctx.optixContext)
        return SLANG_E_NOT_AVAILABLE;
    deviceImpl->m_preLaunchCallbackDesc = desc;
    return SLANG_OK;
}

} // namespace rhi::cuda
