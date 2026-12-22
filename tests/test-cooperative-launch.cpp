#include "testing.h"
#include "debug-layer/debug-device.h"

#include <algorithm>
#include <string>
#include <vector>

#if SLANG_RHI_ENABLE_CUDA
#include "../src/cuda/cuda-device.h"
#include "../src/cuda/cuda-utils.h"
#include "cuda/cuda-nvrtc.h"
#include "core/platform.h"
#endif

using namespace rhi;
using namespace rhi::testing;

namespace {

struct ErrorCapture : IDebugCallback
{
    std::string errors;

    virtual SLANG_NO_THROW void SLANG_MCALL handleMessage(
        DebugMessageType type,
        DebugMessageSource source,
        const char* message
    ) override
    {
        SLANG_UNUSED(source);
        if (type == DebugMessageType::Error)
            errors += message;
    }
};

// Kernels of test-cooperative-launch.slang. GridSum needs a grid-wide barrier (and <cooperative_groups.h>); GroupSum
// computes the same sum with an atomic add, so it compiles with any CUDA toolkit and tests the launch path itself.
enum class Kernel
{
    GridSum,
    GroupSum,
};

ComPtr<IComputePipeline> createCooperativePipeline(
    IDevice* device,
    Kernel kernel,
    PipelineCompilationPolicy compilationPolicy = PipelineCompilationPolicy::Default
)
{
    const char* entryPointName = kernel == Kernel::GridSum ? "computeMain" : "computeGroupSum";
    ComPtr<IShaderProgram> shaderProgram;
    REQUIRE_CALL(loadProgram(device, "test-cooperative-launch", entryPointName, shaderProgram.writeRef()));
    ComputePipelineDesc pipelineDesc = {};
    pipelineDesc.program = shaderProgram.get();
    pipelineDesc.flags = ComputePipelineFlags::CooperativeLaunch;
    pipelineDesc.compilationPolicy = compilationPolicy;
    ComPtr<IComputePipeline> pipeline;
    REQUIRE_CALL(device->createComputePipeline(pipelineDesc, pipeline.writeRef()));
    return pipeline;
}

ComPtr<IBuffer> createGroupBuffer(IDevice* device, uint32_t elementCount)
{
    std::vector<uint32_t> initialData(elementCount, 0);
    BufferDesc bufferDesc = {};
    bufferDesc.size = elementCount * sizeof(uint32_t);
    bufferDesc.elementSize = sizeof(uint32_t);
    bufferDesc.usage = BufferUsage::ShaderResource | BufferUsage::UnorderedAccess | BufferUsage::CopyDestination |
                       BufferUsage::CopySource;
    bufferDesc.defaultState = ResourceState::UnorderedAccess;
    bufferDesc.memoryType = MemoryType::DeviceLocal;
    ComPtr<IBuffer> buffer;
    REQUIRE_CALL(device->createBuffer(bufferDesc, initialData.data(), buffer.writeRef()));
    return buffer;
}

ComPtr<ICommandBuffer> recordSum(IDevice* device, IComputePipeline* pipeline, IBuffer* buffer, uint32_t groupCount)
{
    auto queue = device->getQueue(QueueType::Graphics);
    auto commandEncoder = queue->createCommandEncoder();
    auto passEncoder = commandEncoder->beginComputePass();
    auto rootObject = passEncoder->bindPipeline(pipeline);
    ShaderCursor cursor(rootObject);
    cursor["buffer"].setBinding(buffer);
    cursor["groupCount"].setData(groupCount);
    passEncoder->dispatchCompute(groupCount, 1, 1);
    passEncoder->end();
    return commandEncoder->finish();
}

ComPtr<IComputePipeline> createEntryPointParamsPipeline(IDevice* device)
{
    ComPtr<IShaderProgram> shaderProgram;
    REQUIRE_CALL(loadProgram(device, "test-cooperative-launch", "computeEntryPointParams", shaderProgram.writeRef()));
    ComputePipelineDesc pipelineDesc = {};
    pipelineDesc.program = shaderProgram.get();
    pipelineDesc.flags = ComputePipelineFlags::CooperativeLaunch;
    ComPtr<IComputePipeline> pipeline;
    REQUIRE_CALL(device->createComputePipeline(pipelineDesc, pipeline.writeRef()));
    return pipeline;
}

// Records the group sum of computeEntryPointParams, whose inputs are all entry-point parameters.
void encodeEntryPointParamsSum(
    IComputePassEncoder* passEncoder,
    IComputePipeline* pipeline,
    IBuffer* buffer,
    uint32_t groupCount,
    uint32_t scale
)
{
    auto rootObject = passEncoder->bindPipeline(pipeline);
    ShaderCursor entryPointCursor(rootObject->getEntryPoint(0));
    entryPointCursor["scale"].setData(scale);
    entryPointCursor["groupBuffer"].setBinding(buffer);
    entryPointCursor["count"].setData(groupCount);
    passEncoder->dispatchCompute(groupCount, 1, 1);
}

void dispatchSum(IDevice* device, IComputePipeline* pipeline, IBuffer* buffer, uint32_t groupCount)
{
    auto queue = device->getQueue(QueueType::Graphics);
    REQUIRE_CALL(queue->submit(recordSum(device, pipeline, buffer, groupCount)));
    REQUIRE_CALL(queue->waitOnHost());
}

uint32_t readUint(IDevice* device, IBuffer* buffer, uint32_t index)
{
    uint32_t value = 0;
    REQUIRE_CALL(device->readBuffer(buffer, index * sizeof(uint32_t), sizeof(uint32_t), &value));
    return value;
}

ComPtr<IDevice> createDeviceWithCallback(GpuTestContext* ctx, ErrorCapture& callback, bool enableValidation)
{
    DeviceExtraOptions extraOptions;
    extraOptions.debugCallback = &callback;
    extraOptions.enableValidation = enableValidation;
    ComPtr<IDevice> device = createTestingDevice(ctx, ctx->deviceType, false, &extraOptions);
    REQUIRE(device);
    return device;
}

// The grid-sum kernel includes <cooperative_groups.h>, which Slang's NVRTC compiles cannot use with a CUDA 13+
// toolkit yet: NVRTC does not search the toolkit's CCCL directory
// (https://github.com/shader-slang/slang/issues/15369), and the CUDA prelude's intptr_t/uintptr_t clash with
// CCCL's on Linux (https://github.com/shader-slang/slang/pull/15358). Returns true when the grid-sync tests must skip.
bool gridSyncUnsupportedByToolkit()
{
#if SLANG_RHI_ENABLE_CUDA
    rhi::cuda::NVRTC nvrtc;
    if (SLANG_FAILED(nvrtc.initialize()))
        return false;
    int major = 0;
    int minor = 0;
    if (nvrtc.nvrtcVersion(&major, &minor) != rhi::cuda::NVRTC_SUCCESS)
        return false;
    return major >= 13;
#else
    return false;
#endif
}

#define SKIP_IF_NO_COOPERATIVE_LAUNCH(device)                                                                          \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(device)->hasFeature(Feature::CooperativeLaunch))                                                         \
            SKIP("cooperative launch not supported");                                                                  \
    }                                                                                                                  \
    while (false)

#define SKIP_IF_NO_GRID_SYNC(device)                                                                                   \
    do                                                                                                                 \
    {                                                                                                                  \
        SKIP_IF_NO_COOPERATIVE_LAUNCH(device);                                                                         \
        if (gridSyncUnsupportedByToolkit())                                                                            \
            SKIP("grid sync needs Slang fixes on CUDA 13+ toolkits (slang#15369, slang#15358)");                       \
    }                                                                                                                  \
    while (false)

} // namespace

// A grid-wide barrier gives the exact sum at 1 group, half and the maximum co-resident group count.
GPU_TEST_CASE("cooperative-launch-grid-sum", CUDA)
{
    SKIP_IF_NO_GRID_SYNC(device);

    ComPtr<IComputePipeline> pipeline = createCooperativePipeline(device, Kernel::GridSum);
    uint32_t maxGroupCount = 0;
    REQUIRE_CALL(pipeline->getMaxCooperativeThreadGroupCount(&maxGroupCount));
    REQUIRE(maxGroupCount > 0);

    ComPtr<IBuffer> buffer = createGroupBuffer(device, maxGroupCount + 1);
    uint32_t groupCounts[] = {1, std::max(maxGroupCount / 2, 1u), maxGroupCount};
    for (uint32_t groupCount : groupCounts)
    {
        CAPTURE(groupCount);
        dispatchSum(device, pipeline, buffer, groupCount);
        uint32_t expected = groupCount * (groupCount + 1) / 2;
        CHECK_EQ(readUint(device, buffer, groupCount), expected);
    }
}

// A cooperative launch without a grid barrier runs every group, at 1 group, half and the maximum co-resident count.
GPU_TEST_CASE("cooperative-launch-group-sum", CUDA)
{
    SKIP_IF_NO_COOPERATIVE_LAUNCH(device);

    ComPtr<IComputePipeline> pipeline = createCooperativePipeline(device, Kernel::GroupSum);
    uint32_t maxGroupCount = 0;
    REQUIRE_CALL(pipeline->getMaxCooperativeThreadGroupCount(&maxGroupCount));
    REQUIRE(maxGroupCount > 0);

    uint32_t groupCounts[] = {1, std::max(maxGroupCount / 2, 1u), maxGroupCount};
    for (uint32_t groupCount : groupCounts)
    {
        CAPTURE(groupCount);
        ComPtr<IBuffer> buffer = createGroupBuffer(device, groupCount + 1);
        dispatchSum(device, pipeline, buffer, groupCount);
        CHECK_EQ(readUint(device, buffer, 0), 1);
        CHECK_EQ(readUint(device, buffer, groupCount - 1), groupCount);
        CHECK_EQ(readUint(device, buffer, groupCount), groupCount * (groupCount + 1) / 2);
    }
}

// A deferred pipeline reports its limit on the first query, before anything has been dispatched,
// and the dispatch reuses the concrete pipeline the query created.
GPU_TEST_CASE("cooperative-launch-deferred", CUDA)
{
    SKIP_IF_NO_COOPERATIVE_LAUNCH(device);

    ComPtr<IComputePipeline> immediate =
        createCooperativePipeline(device, Kernel::GroupSum, PipelineCompilationPolicy::Immediate);
    uint32_t immediateMaxGroupCount = 0;
    REQUIRE_CALL(immediate->getMaxCooperativeThreadGroupCount(&immediateMaxGroupCount));

    ComPtr<IComputePipeline> pipeline =
        createCooperativePipeline(device, Kernel::GroupSum, PipelineCompilationPolicy::Deferred);
    NativeHandle nativeHandle = {};
    CHECK_EQ(pipeline->getNativeHandle(&nativeHandle), SLANG_E_NOT_AVAILABLE);
    uint32_t maxGroupCount = 0;
    REQUIRE_CALL(pipeline->getMaxCooperativeThreadGroupCount(&maxGroupCount));
    CHECK_EQ(maxGroupCount, immediateMaxGroupCount);

    ComPtr<IBuffer> buffer = createGroupBuffer(device, maxGroupCount + 1);
    dispatchSum(device, pipeline, buffer, maxGroupCount);
    CHECK_EQ(readUint(device, buffer, maxGroupCount), maxGroupCount * (maxGroupCount + 1) / 2);
}

// Entry-point parameters of mixed size reach a cooperative kernel intact.
GPU_TEST_CASE("cooperative-launch-entry-point-params", CUDA)
{
    SKIP_IF_NO_COOPERATIVE_LAUNCH(device);
    ComPtr<IComputePipeline> pipeline = createEntryPointParamsPipeline(device);
    uint32_t maxGroupCount = 0;
    REQUIRE_CALL(pipeline->getMaxCooperativeThreadGroupCount(&maxGroupCount));
    for (uint32_t groupCount : {1u, maxGroupCount})
    {
        CAPTURE(groupCount);
        ComPtr<IBuffer> buffer = createGroupBuffer(device, groupCount + 1);
        auto queue = device->getQueue(QueueType::Graphics);
        auto commandEncoder = queue->createCommandEncoder();
        auto passEncoder = commandEncoder->beginComputePass();
        encodeEntryPointParamsSum(passEncoder, pipeline, buffer, groupCount, 5);
        passEncoder->end();
        REQUIRE_CALL(queue->submit(commandEncoder->finish()));
        REQUIRE_CALL(queue->waitOnHost());
        CHECK_EQ(readUint(device, buffer, groupCount), 5 * groupCount * (groupCount + 1) / 2);
    }
}

// A specializable program is refused at pipeline creation.
GPU_TEST_CASE("cooperative-launch-specializable", CUDA | DontCreateDevice)
{
    ErrorCapture callback;
    ComPtr<IDevice> testDevice = createDeviceWithCallback(ctx, callback, false);
    if (!testDevice->hasFeature(Feature::CooperativeLaunch))
        SKIP("cooperative launch not supported");
    ComPtr<IShaderProgram> shaderProgram;
    REQUIRE_CALL(loadProgram(testDevice, "test-cooperative-launch", "computeSpecialized", shaderProgram.writeRef()));
    ComputePipelineDesc pipelineDesc = {};
    pipelineDesc.program = shaderProgram.get();
    pipelineDesc.flags = ComputePipelineFlags::CooperativeLaunch;
    ComPtr<IComputePipeline> pipeline;
    CHECK_EQ(testDevice->createComputePipeline(pipelineDesc, pipeline.writeRef()), SLANG_E_INVALID_ARG);
    CHECK_FALSE(pipeline);
    CHECK(callback.errors.find("specializable") != std::string::npos);
}

// A pipeline without the flag reports no cooperative group limit, and a deferred one is not compiled for it.
GPU_TEST_CASE("cooperative-launch-limit-without-flag", CUDA)
{
    ComPtr<IShaderProgram> shaderProgram;
    REQUIRE_CALL(loadProgram(device, "test-compute-trivial", "computeMain", shaderProgram.writeRef()));
    for (bool deferred : {false, true})
    {
        CAPTURE(deferred);
        ComputePipelineDesc pipelineDesc = {};
        pipelineDesc.program = shaderProgram.get();
        pipelineDesc.compilationPolicy =
            deferred ? PipelineCompilationPolicy::Deferred : PipelineCompilationPolicy::Immediate;
        ComPtr<IComputePipeline> pipeline;
        REQUIRE_CALL(device->createComputePipeline(pipelineDesc, pipeline.writeRef()));
        uint32_t maxGroupCount = 1;
        CHECK_EQ(pipeline->getMaxCooperativeThreadGroupCount(&maxGroupCount), SLANG_E_NOT_AVAILABLE);
        CHECK_EQ(maxGroupCount, 0);
    }
}

// A null outCount is rejected by every pipeline, with and without the debug layer, and reports nothing.
GPU_TEST_CASE("cooperative-launch-null-count", CUDA | DontCreateDevice)
{
    for (bool enableValidation : {false, true})
    {
        CAPTURE(enableValidation);
        ErrorCapture callback;
        ComPtr<IDevice> testDevice = createDeviceWithCallback(ctx, callback, enableValidation);
        SKIP_IF_NO_COOPERATIVE_LAUNCH(testDevice);

        ComPtr<IShaderProgram> trivialProgram;
        REQUIRE_CALL(loadProgram(testDevice, "test-compute-trivial", "computeMain", trivialProgram.writeRef()));
        ComputePipelineDesc pipelineDesc = {};
        pipelineDesc.program = trivialProgram.get();
        ComPtr<IComputePipeline> withoutFlag;
        REQUIRE_CALL(testDevice->createComputePipeline(pipelineDesc, withoutFlag.writeRef()));

        ComPtr<IComputePipeline> pipelines[] = {
            createCooperativePipeline(testDevice, Kernel::GroupSum, PipelineCompilationPolicy::Immediate),
            createCooperativePipeline(testDevice, Kernel::GroupSum, PipelineCompilationPolicy::Deferred),
            withoutFlag,
        };
        for (IComputePipeline* pipeline : pipelines)
        {
            CHECK_EQ(pipeline->getMaxCooperativeThreadGroupCount(nullptr), SLANG_E_INVALID_ARG);
        }
        CAPTURE(callback.errors);
        CHECK(callback.errors.empty());
    }
}

// A dispatch with more groups than can be co-resident reports an error and is not launched.
GPU_TEST_CASE("cooperative-launch-over-limit", CUDA | DontCreateDevice)
{
    for (bool enableValidation : {false, true})
    {
        CAPTURE(enableValidation);
        ErrorCapture callback;
        ComPtr<IDevice> testDevice = createDeviceWithCallback(ctx, callback, enableValidation);
        SKIP_IF_NO_COOPERATIVE_LAUNCH(testDevice);

        ComPtr<IComputePipeline> pipeline = createCooperativePipeline(testDevice, Kernel::GroupSum);
        uint32_t maxGroupCount = 0;
        REQUIRE_CALL(pipeline->getMaxCooperativeThreadGroupCount(&maxGroupCount));

        uint32_t groupCount = maxGroupCount + 1;
        ComPtr<IBuffer> buffer = createGroupBuffer(testDevice, groupCount + 1);
        CAPTURE(callback.errors);
        REQUIRE(callback.errors.empty());
        ComPtr<ICommandBuffer> commandBuffer = recordSum(testDevice, pipeline, buffer, groupCount);

        auto queue = testDevice->getQueue(QueueType::Graphics);
        REQUIRE_CALL(queue->submit(commandBuffer));
        REQUIRE_CALL(queue->waitOnHost());
        CHECK(callback.errors.find("exceeds the limit") != std::string::npos);
        CHECK_EQ(readUint(testDevice, buffer, 0), 0);
        CHECK_EQ(readUint(testDevice, buffer, groupCount), 0);
    }
}

#if SLANG_RHI_ENABLE_CUDA

namespace {

rhi::cuda::DeviceImpl* getCudaDeviceImpl(IDevice* device)
{
    if (auto debugDevice = dynamic_cast<debug::DebugDevice*>(device))
        return checked_cast<rhi::cuda::DeviceImpl*>(debugDevice->baseObject.get());
    return checked_cast<rhi::cuda::DeviceImpl*>(device);
}

// CUDA graph entry points, which slang-rhi itself does not use.
typedef struct CUgraph_st* CUgraph;
typedef struct CUgraphExec_st* CUgraphExec;

struct CudaGraphApi
{
    SharedLibraryHandle library = nullptr;
    CUresult (*cuStreamBeginCapture)(CUstream, CUstreamCaptureMode) = nullptr;
    CUresult (*cuStreamEndCapture)(CUstream, CUgraph*) = nullptr;
    CUresult (*cuGraphInstantiateWithFlags)(CUgraphExec*, CUgraph, unsigned long long) = nullptr;
    CUresult (*cuGraphLaunch)(CUgraphExec, CUstream) = nullptr;
    CUresult (*cuGraphExecDestroy)(CUgraphExec) = nullptr;
    CUresult (*cuGraphDestroy)(CUgraph) = nullptr;

    bool load()
    {
#if SLANG_WINDOWS_FAMILY
        const char* path = "nvcuda.dll";
#else
        const char* path = "libcuda.so.1";
#endif
        if (SLANG_FAILED(loadSharedLibrary(path, library)))
            return false;
#define LOAD(name, symbol) name = decltype(name)(findSymbolAddressByName(library, symbol))
        LOAD(cuStreamBeginCapture, "cuStreamBeginCapture_v2");
        LOAD(cuStreamEndCapture, "cuStreamEndCapture");
        LOAD(cuGraphInstantiateWithFlags, "cuGraphInstantiateWithFlags");
        LOAD(cuGraphLaunch, "cuGraphLaunch");
        LOAD(cuGraphExecDestroy, "cuGraphExecDestroy");
        LOAD(cuGraphDestroy, "cuGraphDestroy");
#undef LOAD
        return cuStreamBeginCapture && cuStreamEndCapture && cuGraphInstantiateWithFlags && cuGraphLaunch &&
               cuGraphExecDestroy && cuGraphDestroy;
    }

    ~CudaGraphApi()
    {
        if (library)
            unloadSharedLibrary(library);
    }
};

} // namespace

// A cooperative dispatch submitted to a stream that is being captured into a CUDA graph is not supported: the
// driver rejects the packed parameter buffer (CU_LAUNCH_PARAM_BUFFER_POINTER) on a cooperative launch under capture.
// The dispatch reports an error and is skipped, so launching the graph writes nothing.
GPU_TEST_CASE("cooperative-launch-graph-capture", CUDA | DontCreateDevice)
{
    ErrorCapture callback;
    ComPtr<IDevice> testDevice = createDeviceWithCallback(ctx, callback, false);
    SKIP_IF_NO_COOPERATIVE_LAUNCH(testDevice);
    CudaGraphApi graphApi;
    if (!graphApi.load())
        SKIP("CUDA graph entry points not available");

    ComPtr<IComputePipeline> pipeline = createCooperativePipeline(testDevice, Kernel::GroupSum);
    uint32_t groupCount = 1;
    ComPtr<IBuffer> buffer = createGroupBuffer(testDevice, groupCount + 1);
    auto queue = testDevice->getQueue(QueueType::Graphics);
    // The command buffer must outlive the graph.
    ComPtr<ICommandBuffer> commandBuffer = recordSum(testDevice, pipeline, buffer, groupCount);

    rhi::cuda::DeviceImpl* cudaDevice = getCudaDeviceImpl(testDevice);
    SLANG_CUDA_CTX_SCOPE(cudaDevice);
    CUstream stream = nullptr;
    REQUIRE_EQ(cuStreamCreate(&stream, CU_STREAM_NON_BLOCKING), CUDA_SUCCESS);

    REQUIRE_EQ(graphApi.cuStreamBeginCapture(stream, CU_STREAM_CAPTURE_MODE_RELAXED), CUDA_SUCCESS);
    ICommandBuffer* commandBuffers[] = {commandBuffer};
    SubmitDesc submitDesc = {};
    submitDesc.commandBuffers = commandBuffers;
    submitDesc.commandBufferCount = 1;
    submitDesc.cudaStream = stream;
    Result submitResult = queue->submit(submitDesc);
    CUgraph graph = nullptr;
    CUresult endResult = graphApi.cuStreamEndCapture(stream, &graph);
    REQUIRE_CALL(submitResult);
    REQUIRE_EQ(endResult, CUDA_SUCCESS);
    REQUIRE(graph);
    CAPTURE(callback.errors);
    CHECK(callback.errors.find("captured into a CUDA graph") != std::string::npos);

    CUgraphExec graphExec = nullptr;
    REQUIRE_EQ(graphApi.cuGraphInstantiateWithFlags(&graphExec, graph, 0), CUDA_SUCCESS);
    REQUIRE_EQ(graphApi.cuGraphLaunch(graphExec, stream), CUDA_SUCCESS);
    REQUIRE_EQ(cuStreamSynchronize(stream), CUDA_SUCCESS);
    CHECK_EQ(readUint(testDevice, buffer, 0), 0);
    CHECK_EQ(readUint(testDevice, buffer, groupCount), 0);

    CHECK_EQ(graphApi.cuGraphExecDestroy(graphExec), CUDA_SUCCESS);
    CHECK_EQ(graphApi.cuGraphDestroy(graph), CUDA_SUCCESS);
    CHECK_EQ(cuStreamDestroy(stream), CUDA_SUCCESS);
}

#endif // SLANG_RHI_ENABLE_CUDA

// Backends without a forward-progress guarantee across groups do not report the feature and refuse the flag.
GPU_TEST_CASE("cooperative-launch-not-supported", D3D11 | D3D12 | Vulkan | Metal | CPU | WGPU | DontCreateDevice)
{
    ErrorCapture callback;
    ComPtr<IDevice> testDevice = createDeviceWithCallback(ctx, callback, false);
    CHECK_FALSE(testDevice->hasFeature(Feature::CooperativeLaunch));

    ComPtr<IShaderProgram> shaderProgram;
    REQUIRE_CALL(loadProgram(testDevice, "test-compute-trivial", "computeMain", shaderProgram.writeRef()));
    ComputePipelineDesc pipelineDesc = {};
    pipelineDesc.program = shaderProgram.get();
    pipelineDesc.flags = ComputePipelineFlags::CooperativeLaunch;
    ComPtr<IComputePipeline> pipeline;
    CHECK_EQ(testDevice->createComputePipeline(pipelineDesc, pipeline.writeRef()), SLANG_E_NOT_AVAILABLE);
    CHECK_FALSE(pipeline);
    CHECK(callback.errors.find("Cooperative launch is not supported") != std::string::npos);
}
