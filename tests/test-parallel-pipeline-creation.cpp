#include "testing.h"
#include "shader-cache.h"
#include "device.h"
#include "debug-layer/debug-device.h"

using namespace rhi;
using namespace rhi::testing;

namespace {

enum class PrepareMode
{
    /// Pipelines are resolved when the command encoder is finished.
    None,
    /// A subset of the pipelines is prepared explicitly before recording.
    Explicit,
    /// All pending pipelines are prepared before recording.
    All,
};

/// Backends whose concrete pipelines expose a native handle.
bool hasPipelineNativeHandles(IDevice* device)
{
    DeviceType type = device->getInfo().deviceType;
    return type == DeviceType::D3D12 || type == DeviceType::Vulkan;
}

void checkPipelinePrepared(IDevice* device, IPipeline* pipeline, bool expectPrepared)
{
    if (!hasPipelineNativeHandles(device))
        return;
    NativeHandle nativeHandle = {};
    Result result = pipeline->getNativeHandle(&nativeHandle);
    if (expectPrepared)
    {
        CHECK(SLANG_SUCCEEDED(result));
        CHECK(nativeHandle);
    }
    else
    {
        CHECK(result == SLANG_E_NOT_AVAILABLE);
    }
}

void runDeferredPipelineBatch(
    IDevice* device,
    PipelineCompilationPolicy compilationPolicy = PipelineCompilationPolicy::Default,
    PrepareMode prepareMode = PrepareMode::None
)
{
    const char* entryPointNames[] = {"computeAdd", "computeMul", "computeSub", "computeNeg"};
    ComPtr<IShaderProgram> programs[4];
    ComPtr<IComputePipeline> pipelines[5];

    for (size_t i = 0; i < std::size(programs); ++i)
    {
        REQUIRE_CALL(
            loadProgram(device, "test-parallel-pipeline-creation", entryPointNames[i], programs[i].writeRef())
        );

        ComputePipelineDesc desc = {};
        desc.program = programs[i];
        desc.compilationPolicy = compilationPolicy;
        REQUIRE_CALL(device->createComputePipeline(desc, pipelines[i].writeRef()));

        NativeHandle nativeHandle = {};
        CHECK(pipelines[i]->getNativeHandle(&nativeHandle) == SLANG_E_NOT_AVAILABLE);
    }

    // A second virtual pipeline sharing the add program exercises program-level deduplication.
    ComputePipelineDesc secondAddDesc = {};
    secondAddDesc.program = programs[0];
    secondAddDesc.compilationPolicy = compilationPolicy;
    REQUIRE_CALL(device->createComputePipeline(secondAddDesc, pipelines[4].writeRef()));

    // A two-entry-point graphics program exercises concurrent getEntryPointCode calls on one linked component.
    ComPtr<IShaderProgram> renderProgram;
    ComPtr<IRenderPipeline> renderPipeline;
    ComPtr<ITexture> colorTexture;
    ComPtr<ITextureView> colorView;
    if (device->hasFeature(Feature::Rasterization))
    {
        REQUIRE_CALL(loadProgram(
            device,
            "test-parallel-pipeline-creation-render",
            {"vertexMain", "fragmentMain"},
            renderProgram.writeRef()
        ));
        ColorTargetDesc colorTarget = {};
        colorTarget.format = Format::RGBA8Unorm;
        RenderPipelineDesc renderPipelineDesc = {};
        renderPipelineDesc.program = renderProgram;
        renderPipelineDesc.targets = &colorTarget;
        renderPipelineDesc.targetCount = 1;
        renderPipelineDesc.compilationPolicy = compilationPolicy;

        REQUIRE_CALL(device->createRenderPipeline(renderPipelineDesc, renderPipeline.writeRef()));

        TextureDesc colorTextureDesc = {};
        colorTextureDesc.type = TextureType::Texture2D;
        colorTextureDesc.size = {4, 4, 1};
        colorTextureDesc.format = Format::RGBA8Unorm;
        colorTextureDesc.usage = TextureUsage::RenderTarget | TextureUsage::CopySource;
        colorTextureDesc.defaultState = ResourceState::RenderTarget;
        colorTexture = device->createTexture(colorTextureDesc, nullptr);
        REQUIRE(colorTexture);
        TextureViewDesc colorViewDesc = {};
        colorViewDesc.format = Format::RGBA8Unorm;
        REQUIRE_CALL(device->createTextureView(colorTexture, colorViewDesc, colorView.writeRef()));
    }

    if (prepareMode == PrepareMode::Explicit)
    {
        // Prepare only the add and mul pipelines. The duplicate add pipeline exercises deduplication.
        IPipeline* preparedPipelines[] = {pipelines[0], pipelines[1], pipelines[0]};
        REQUIRE_CALL(device->preparePipelines(SLANG_COUNT_OF(preparedPipelines), preparedPipelines));
        checkPipelinePrepared(device, pipelines[0], true);
        checkPipelinePrepared(device, pipelines[1], true);
        checkPipelinePrepared(device, pipelines[2], false);
        checkPipelinePrepared(device, pipelines[3], false);
        checkPipelinePrepared(device, pipelines[4], false);
        // Preparing an already prepared pipeline is a no-op.
        REQUIRE_CALL(device->preparePipelines(1, preparedPipelines));
    }
    else if (prepareMode == PrepareMode::All)
    {
        REQUIRE_CALL(device->preparePipelines());
        for (auto& pipeline : pipelines)
            checkPipelinePrepared(device, pipeline, true);
        if (renderPipeline)
            checkPipelinePrepared(device, renderPipeline, true);
    }

    float initialData[] = {1.0f, 2.0f, 3.0f, 4.0f};
    BufferDesc bufferDesc = {};
    bufferDesc.size = sizeof(initialData);
    bufferDesc.elementSize = sizeof(float);
    bufferDesc.usage = BufferUsage::ShaderResource | BufferUsage::UnorderedAccess | BufferUsage::CopySource;
    bufferDesc.defaultState = ResourceState::UnorderedAccess;
    bufferDesc.memoryType = MemoryType::DeviceLocal;
    ComPtr<IBuffer> buffer;
    REQUIRE_CALL(device->createBuffer(bufferDesc, initialData, buffer.writeRef()));

    auto queue = device->getQueue(QueueType::Graphics);
    auto encoder = queue->createCommandEncoder();

    // Reusing pipelines[0] exercises pipeline-level deduplication in the resolver.
    IComputePipeline* dispatchPipelines[] = {
        pipelines[0],
        pipelines[4],
        pipelines[0],
        pipelines[1],
        pipelines[2],
        pipelines[3],
    };
    for (IComputePipeline* pipeline : dispatchPipelines)
    {
        auto pass = encoder->beginComputePass();
        auto rootObject = pass->bindPipeline(pipeline);
        ShaderCursor(rootObject)["buffer"].setBinding(buffer);
        pass->dispatchCompute(1, 1, 1);
        pass->end();
    }

    if (renderPipeline)
    {
        RenderPassColorAttachment colorAttachment = {};
        colorAttachment.view = colorView;
        colorAttachment.loadOp = LoadOp::Clear;
        colorAttachment.storeOp = StoreOp::Store;
        RenderPassDesc renderPassDesc = {};
        renderPassDesc.colorAttachments = &colorAttachment;
        renderPassDesc.colorAttachmentCount = 1;
        auto renderPass = encoder->beginRenderPass(renderPassDesc);
        renderPass->bindPipeline(renderPipeline);
        RenderState renderState = {};
        renderState.viewports[0] = Viewport::fromSize(4, 4);
        renderState.viewportCount = 1;
        renderState.scissorRects[0] = ScissorRect::fromSize(4, 4);
        renderState.scissorRectCount = 1;
        renderPass->setRenderState(renderState);
        DrawArguments drawArgs = {};
        drawArgs.vertexCount = 3;
        renderPass->draw(drawArgs);
        renderPass->end();
    }

    ComPtr<ICommandBuffer> commandBuffer;
    REQUIRE_CALL(encoder->finish(commandBuffer.writeRef()));
    REQUIRE_CALL(queue->submit(commandBuffer));
    REQUIRE_CALL(queue->waitOnHost());

    compareComputeResult(device, buffer, makeArray<float>(-7.5f, -9.5f, -11.5f, -13.5f));

    // All pipelines have been resolved by the command encoder.
    for (auto& pipeline : pipelines)
        checkPipelinePrepared(device, pipeline, true);

    if (colorTexture)
    {
        std::array<uint8_t, 4 * 4 * 4> expectedPixels = {};
        for (size_t i = 0; i < expectedPixels.size(); i += 4)
        {
            expectedPixels[i + 0] = 255;
            expectedPixels[i + 3] = 255;
        }
        compareComputeResult(device, colorTexture, 0, 0, expectedPixels);
    }
}

void runDeferredCudaRayTracingPipelineBatch(IDevice* device)
{
    ComPtr<IShaderProgram> program;
    REQUIRE_CALL(loadProgram(device, "test-ray-tracing-raygen-entrypoint", {"rayGenA", "rayGenB"}, program.writeRef()));

    ComPtr<IRayTracingPipeline> pipelines[2];
    for (auto& pipeline : pipelines)
    {
        RayTracingPipelineDesc pipelineDesc = {};
        pipelineDesc.program = program;
        REQUIRE_CALL(device->createRayTracingPipeline(pipelineDesc, pipeline.writeRef()));
    }

    ComPtr<IShaderTable> shaderTable;
    ShaderTableDesc shaderTableDesc = {};
    shaderTableDesc.program = program;
    const char* rayGenNames[] = {"rayGenA", "rayGenB"};
    shaderTableDesc.rayGenShaderCount = SLANG_COUNT_OF(rayGenNames);
    shaderTableDesc.rayGenShaderEntryPointNames = rayGenNames;
    REQUIRE_CALL(device->createShaderTable(shaderTableDesc, shaderTable.writeRef()));

    ComPtr<IBuffer> outputBuffers[2];
    for (auto& outputBuffer : outputBuffers)
    {
        BufferDesc bufferDesc = {};
        bufferDesc.size = 4 * sizeof(uint32_t);
        bufferDesc.usage = BufferUsage::UnorderedAccess | BufferUsage::CopySource;
        REQUIRE_CALL(device->createBuffer(bufferDesc, nullptr, outputBuffer.writeRef()));
    }

    auto queue = device->getQueue(QueueType::Graphics);
    auto encoder = queue->createCommandEncoder();
    for (uint32_t i = 0; i < std::size(pipelines); ++i)
    {
        auto pass = encoder->beginRayTracingPass();
        auto rootObject = pass->bindPipeline(pipelines[i], shaderTable);
        auto entryPoint = ShaderCursor(rootObject->getEntryPoint(i));
        entryPoint["output"].setBinding(outputBuffers[i]);
        entryPoint["value"].setData<uint32_t>(i == 0 ? 1 : 10);
        pass->dispatchRays(i, 2, 2, 1);
        pass->end();
    }

    ComPtr<ICommandBuffer> commandBuffer;
    REQUIRE_CALL(encoder->finish(commandBuffer.writeRef()));
    REQUIRE_CALL(queue->submit(commandBuffer));
    REQUIRE_CALL(queue->waitOnHost());

    compareComputeResult(device, outputBuffers[0], std::array<uint32_t, 4>{1, 2, 3, 4});
    compareComputeResult(device, outputBuffers[1], std::array<uint32_t, 4>{10, 12, 14, 16});
}

void checkImmediateComputePipeline(IDevice* device, PipelineCompilationPolicy compilationPolicy)
{
    ComPtr<IShaderProgram> program;
    REQUIRE_CALL(loadProgram(device, "test-parallel-pipeline-creation", "computeAdd", program.writeRef()));

    ComputePipelineDesc desc = {};
    desc.program = program;
    desc.compilationPolicy = compilationPolicy;
    ComPtr<IComputePipeline> pipeline;
    REQUIRE_CALL(device->createComputePipeline(desc, pipeline.writeRef()));

    NativeHandle nativeHandle = {};
    REQUIRE_CALL(pipeline->getNativeHandle(&nativeHandle));
}

struct TaskPoolReset
{
    ComPtr<IDevice>& device;

    ~TaskPoolReset()
    {
        device.setNull();
        CHECK(SLANG_SUCCEEDED(getRHI()->initTaskPool(-1)));
    }
};

} // namespace

GPU_TEST_CASE("parallel-pipeline-creation", ALL | DontCreateDevice)
{
    DeviceExtraOptions options;
    options.pipelineCompilationMode = PipelineCompilationMode::Parallel;
    device = createTestingDevice(ctx, ctx->deviceType, false, &options);
    REQUIRE(device);
    runDeferredPipelineBatch(device);
}

GPU_TEST_CASE("parallel-pipeline-creation-shared-cache", D3D12 | Vulkan | DontCreateDevice)
{
    rhi::testing::ShaderCache sharedCache;
    DeviceExtraOptions options;
    options.persistentShaderCache = &sharedCache;
    options.persistentPipelineCache = &sharedCache;
    options.pipelineCompilationMode = PipelineCompilationMode::Parallel;
    device = createTestingDevice(ctx, ctx->deviceType, false, &options);
    REQUIRE(device);

    runDeferredPipelineBatch(device);

    // The cache is test-owned, so release the device's cache reference before the cache goes out of scope.
    device.setNull();
}

GPU_TEST_CASE("serial-pipeline-creation", ALL | DontCreateDevice)
{
    DeviceExtraOptions options;
    options.pipelineCompilationMode = PipelineCompilationMode::Serial;
    device = createTestingDevice(ctx, ctx->deviceType, false, &options);
    REQUIRE(device);
    runDeferredPipelineBatch(device, PipelineCompilationPolicy::Deferred);
}

GPU_TEST_CASE("parallel-pipeline-creation-immediate", D3D12 | Vulkan | DontCreateDevice)
{
    DeviceExtraOptions options;
    options.pipelineCompilationMode = PipelineCompilationMode::Parallel;
    device = createTestingDevice(ctx, ctx->deviceType, false, &options);
    REQUIRE(device);

    checkImmediateComputePipeline(device, PipelineCompilationPolicy::Immediate);
}

GPU_TEST_CASE("serial-pipeline-creation-default", D3D12 | Vulkan | DontCreateDevice)
{
    DeviceExtraOptions options;
    options.pipelineCompilationMode = PipelineCompilationMode::Serial;
    device = createTestingDevice(ctx, ctx->deviceType, false, &options);
    REQUIRE(device);

    checkImmediateComputePipeline(device, PipelineCompilationPolicy::Default);
}

GPU_TEST_CASE("parallel-pipeline-creation-cuda-ray-tracing", CUDA | DontCreateDevice)
{
    // Two pipeline tasks saturate the single worker plus the waiting caller.
    // Both then wait on dynamically spawned OptiX task-group work.
    releaseCachedDevices();
    REQUIRE_CALL(getRHI()->initTaskPool(1));
    TaskPoolReset taskPoolReset{device};

    DeviceExtraOptions options;
    options.pipelineCompilationMode = PipelineCompilationMode::Parallel;
    device = createTestingDevice(ctx, ctx->deviceType, false, &options);
    REQUIRE(device);
    if (!device->hasFeature(Feature::RayTracing))
        SKIP("ray tracing not supported");

    runDeferredCudaRayTracingPipelineBatch(device);
}

GPU_TEST_CASE("prepare-pipelines-explicit-parallel", ALL | DontCreateDevice)
{
    DeviceExtraOptions options;
    options.pipelineCompilationMode = PipelineCompilationMode::Parallel;
    device = createTestingDevice(ctx, ctx->deviceType, false, &options);
    REQUIRE(device);
    runDeferredPipelineBatch(device, PipelineCompilationPolicy::Default, PrepareMode::Explicit);
}

GPU_TEST_CASE("prepare-pipelines-all-parallel", ALL | DontCreateDevice)
{
    DeviceExtraOptions options;
    options.pipelineCompilationMode = PipelineCompilationMode::Parallel;
    device = createTestingDevice(ctx, ctx->deviceType, false, &options);
    REQUIRE(device);
    runDeferredPipelineBatch(device, PipelineCompilationPolicy::Default, PrepareMode::All);
}

GPU_TEST_CASE("prepare-pipelines-explicit-serial", ALL | DontCreateDevice)
{
    DeviceExtraOptions options;
    options.pipelineCompilationMode = PipelineCompilationMode::Serial;
    device = createTestingDevice(ctx, ctx->deviceType, false, &options);
    REQUIRE(device);
    runDeferredPipelineBatch(device, PipelineCompilationPolicy::Deferred, PrepareMode::Explicit);
}

GPU_TEST_CASE("prepare-pipelines-all-serial", ALL | DontCreateDevice)
{
    DeviceExtraOptions options;
    options.pipelineCompilationMode = PipelineCompilationMode::Serial;
    device = createTestingDevice(ctx, ctx->deviceType, false, &options);
    REQUIRE(device);
    runDeferredPipelineBatch(device, PipelineCompilationPolicy::Deferred, PrepareMode::All);
}

GPU_TEST_CASE("prepare-pipelines-immediate", D3D12 | Vulkan)
{
    // Preparing a pipeline that was compiled immediately is a no-op.
    ComPtr<IShaderProgram> program;
    REQUIRE_CALL(loadProgram(device, "test-parallel-pipeline-creation", "computeAdd", program.writeRef()));
    ComputePipelineDesc desc = {};
    desc.program = program;
    desc.compilationPolicy = PipelineCompilationPolicy::Immediate;
    ComPtr<IComputePipeline> pipeline;
    REQUIRE_CALL(device->createComputePipeline(desc, pipeline.writeRef()));

    IPipeline* pipelines[] = {pipeline};
    REQUIRE_CALL(device->preparePipelines(1, pipelines));
    REQUIRE_CALL(device->preparePipelines());
    checkPipelinePrepared(device, pipeline, true);
}

GPU_TEST_CASE("prepare-pipelines-released", D3D12 | Vulkan | DontCreateDevice)
{
    // Pipelines released before being prepared must be dropped from the pending set.
    DeviceExtraOptions options;
    options.pipelineCompilationMode = PipelineCompilationMode::Parallel;
    device = createTestingDevice(ctx, ctx->deviceType, false, &options);
    REQUIRE(device);

    ComPtr<IShaderProgram> program;
    REQUIRE_CALL(loadProgram(device, "test-parallel-pipeline-creation", "computeAdd", program.writeRef()));
    ComputePipelineDesc desc = {};
    desc.program = program;
    ComPtr<IComputePipeline> keptPipeline;
    REQUIRE_CALL(device->createComputePipeline(desc, keptPipeline.writeRef()));
    {
        ComPtr<IComputePipeline> releasedPipeline;
        REQUIRE_CALL(device->createComputePipeline(desc, releasedPipeline.writeRef()));
    }

    REQUIRE_CALL(device->preparePipelines());
    checkPipelinePrepared(device, keptPipeline, true);
}

GPU_TEST_CASE("prepare-pipelines-other-device", D3D12 | Vulkan | DontCreateDevice)
{
    // Pipelines created by another device are rejected, with and without the debug layer.
    struct DebugCallback : IDebugCallback
    {
        std::string error;

        void SLANG_MCALL handleMessage(DebugMessageType type, DebugMessageSource source, const char* message) override
        {
            if (type == DebugMessageType::Error)
            {
                CHECK(source == DebugMessageSource::Layer);
                error = message;
            }
        }
    } callback;

    DeviceExtraOptions options;
    options.pipelineCompilationMode = PipelineCompilationMode::Parallel;
    ComPtr<IDevice> otherDevice = createTestingDevice(ctx, ctx->deviceType, false, &options);
    REQUIRE(otherDevice);

    ComPtr<IShaderProgram> program;
    REQUIRE_CALL(loadProgram(otherDevice, "test-parallel-pipeline-creation", "computeAdd", program.writeRef()));
    ComputePipelineDesc desc = {};
    desc.program = program;
    desc.compilationPolicy = PipelineCompilationPolicy::Deferred;
    ComPtr<IComputePipeline> pipeline;
    REQUIRE_CALL(otherDevice->createComputePipeline(desc, pipeline.writeRef()));
    IPipeline* pipelines[] = {pipeline};

    for (bool enableValidation : {false, true})
    {
        callback.error.clear();
        DeviceDesc deviceDesc = {};
        deviceDesc.deviceType = ctx->deviceType;
        deviceDesc.adapter = getSelectedDeviceAdapter(ctx->deviceType);
        deviceDesc.enableValidation = enableValidation;
        deviceDesc.debugCallback = &callback;
        deviceDesc.slang.slangGlobalSession = ctx->slangGlobalSession;
        ComPtr<IDevice> testDevice;
        REQUIRE_CALL(getRHI()->createDevice(deviceDesc, testDevice.writeRef()));

        CHECK(testDevice->preparePipelines(1, pipelines) == SLANG_E_INVALID_ARG);
        CHECK(callback.error.empty() == !enableValidation);
    }

    // The pipeline is still pending on its own device.
    checkPipelinePrepared(otherDevice, pipeline, false);
    REQUIRE_CALL(otherDevice->preparePipelines(1, pipelines));
    checkPipelinePrepared(otherDevice, pipeline, true);
}

GPU_TEST_CASE("prepare-pipelines-prunes-pending", D3D12 | Vulkan | DontCreateDevice)
{
    // Pipelines leave the device's pending set once compiled, so preparing all pending pipelines does not
    // revisit them.
    for (PipelineCompilationMode mode : {PipelineCompilationMode::Parallel, PipelineCompilationMode::Serial})
    {
        DeviceExtraOptions options;
        options.pipelineCompilationMode = mode;
        ComPtr<IDevice> testDevice = createTestingDevice(ctx, ctx->deviceType, false, &options);
        REQUIRE(testDevice);
        IDevice* innerDevice = testDevice;
#if SLANG_RHI_DEBUG
        innerDevice = checked_cast<debug::DebugDevice*>(innerDevice)->baseObject;
#endif
        Device* devicePtr = checked_cast<Device*>(innerDevice);
        auto pendingCount = [&]()
        {
            std::lock_guard<std::mutex> lock(devicePtr->m_pendingPipelinesMutex);
            return devicePtr->m_pendingPipelines.size();
        };

        ComPtr<IShaderProgram> program;
        REQUIRE_CALL(loadProgram(testDevice, "test-parallel-pipeline-creation", "computeAdd", program.writeRef()));
        ComputePipelineDesc desc = {};
        desc.program = program;
        desc.compilationPolicy = PipelineCompilationPolicy::Deferred;
        ComPtr<IComputePipeline> pipelines[3];
        for (auto& pipeline : pipelines)
            REQUIRE_CALL(testDevice->createComputePipeline(desc, pipeline.writeRef()));
        CHECK(pendingCount() == 3);

        IPipeline* first[] = {pipelines[0]};
        REQUIRE_CALL(testDevice->preparePipelines(1, first));
        CHECK(pendingCount() == 2);

        REQUIRE_CALL(testDevice->preparePipelines());
        CHECK(pendingCount() == 0);
        for (auto& pipeline : pipelines)
            checkPipelinePrepared(testDevice, pipeline, true);
    }
}
