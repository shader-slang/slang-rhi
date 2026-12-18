#include "testing.h"

#include <atomic>
#include <chrono>
#include <thread>

#if SLANG_RHI_ENABLE_WGPU
#include "debug-layer/debug-fence.h"
#include "wgpu/wgpu-fence.h"
#endif

using namespace rhi;
using namespace rhi::testing;

GPU_TEST_CASE("fence-default-value", ALL & ~D3D11)
{
    FenceDesc fenceDesc = {};
    ComPtr<IFence> fence;
    REQUIRE_CALL(device->createFence(fenceDesc, fence.writeRef()));
    uint64_t value;
    REQUIRE_CALL(fence->getCurrentValue(&value));
    CHECK(value == 0);
}

GPU_TEST_CASE("fence-initial-value", ALL & ~D3D11)
{
    FenceDesc fenceDesc = {};
    fenceDesc.initialValue = 10;
    ComPtr<IFence> fence;
    REQUIRE_CALL(device->createFence(fenceDesc, fence.writeRef()));
    uint64_t value;
    REQUIRE_CALL(fence->getCurrentValue(&value));
    CHECK(value == 10);
}

GPU_TEST_CASE("fence-set-value", ALL & ~D3D11)
{
    FenceDesc fenceDesc = {};
    ComPtr<IFence> fence;
    REQUIRE_CALL(device->createFence(fenceDesc, fence.writeRef()));
    REQUIRE_CALL(fence->setCurrentValue(20));
    uint64_t value;
    REQUIRE_CALL(fence->getCurrentValue(&value));
    CHECK(value == 20);
}

GPU_TEST_CASE("fence-wait-without-timeout", ALL & ~D3D11)
{
    FenceDesc fenceDesc = {};
    ComPtr<IFence> fence1;
    ComPtr<IFence> fence2;
    REQUIRE_CALL(device->createFence(fenceDesc, fence1.writeRef()));
    REQUIRE_CALL(device->createFence(fenceDesc, fence2.writeRef()));

    // Wait for single signaled fence
    {
        IFence* fences[] = {fence1.get()};
        uint64_t values[] = {0};
        CHECK(device->waitForFences(1, fences, values, false, 0) == SLANG_OK);
        CHECK(device->waitForFences(1, fences, values, true, 0) == SLANG_OK);
    }

    // Wait for single unsignaled fence
    {
        IFence* fences[] = {fence1.get()};
        uint64_t values[] = {1};
        CHECK(device->waitForFences(1, fences, values, false, 0) == SLANG_E_TIME_OUT);
        CHECK(device->waitForFences(1, fences, values, true, 0) == SLANG_E_TIME_OUT);
    }

    // Wait for two signaled fences
    {
        IFence* fences[] = {fence1.get(), fence2.get()};
        uint64_t values[] = {0, 0};
        CHECK(device->waitForFences(2, fences, values, false, 0) == SLANG_OK);
        CHECK(device->waitForFences(2, fences, values, true, 0) == SLANG_OK);
    }

    // Wait for two unsignaled fences
    {
        IFence* fences[] = {fence1.get(), fence2.get()};
        uint64_t values[] = {1, 1};
        CHECK(device->waitForFences(2, fences, values, false, 0) == SLANG_E_TIME_OUT);
        CHECK(device->waitForFences(2, fences, values, true, 0) == SLANG_E_TIME_OUT);
    }

    // Wait for one signaled and one unsigned fences
    {
        IFence* fences[] = {fence1.get(), fence2.get()};
        uint64_t values[] = {0, 1};
        CHECK(device->waitForFences(2, fences, values, false, 0) == SLANG_OK);
        CHECK(device->waitForFences(2, fences, values, true, 0) == SLANG_E_TIME_OUT);
    }
}

GPU_TEST_CASE("fence-wait-with-timeout", ALL & ~D3D11)
{
    FenceDesc fenceDesc = {};
    ComPtr<IFence> fence1;
    ComPtr<IFence> fence2;
    REQUIRE_CALL(device->createFence(fenceDesc, fence1.writeRef()));
    REQUIRE_CALL(device->createFence(fenceDesc, fence2.writeRef()));

    // Wait for single signaled fence
    {
        IFence* fences[] = {fence1.get()};
        uint64_t values[] = {0};
        CHECK(device->waitForFences(1, fences, values, false, 1000) == SLANG_OK);
        CHECK(device->waitForFences(1, fences, values, true, 1000) == SLANG_OK);
    }

    // Wait for single unsignaled fence
    {
        IFence* fences[] = {fence1.get()};
        uint64_t values[] = {1};
        CHECK(device->waitForFences(1, fences, values, false, 1000) == SLANG_E_TIME_OUT);
        CHECK(device->waitForFences(1, fences, values, true, 1000) == SLANG_E_TIME_OUT);
    }

    // Wait for two signaled fences
    {
        IFence* fences[] = {fence1.get(), fence2.get()};
        uint64_t values[] = {0, 0};
        CHECK(device->waitForFences(2, fences, values, false, 1000) == SLANG_OK);
        CHECK(device->waitForFences(2, fences, values, true, 1000) == SLANG_OK);
    }

    // Wait for two unsignaled fences
    {
        IFence* fences[] = {fence1.get(), fence2.get()};
        uint64_t values[] = {1, 1};
        CHECK(device->waitForFences(2, fences, values, false, 1000) == SLANG_E_TIME_OUT);
        CHECK(device->waitForFences(2, fences, values, true, 1000) == SLANG_E_TIME_OUT);
    }

    // Wait for one signaled and one unsigned fences
    {
        IFence* fences[] = {fence1.get(), fence2.get()};
        uint64_t values[] = {0, 1};
        CHECK(device->waitForFences(2, fences, values, false, 1000) == SLANG_OK);
        CHECK(device->waitForFences(2, fences, values, true, 1000) == SLANG_E_TIME_OUT);
    }
}

GPU_TEST_CASE("fence-queue-signal", ALL & ~D3D11)
{
    FenceDesc fenceDesc = {};
    ComPtr<IFence> fence1;
    ComPtr<IFence> fence2;
    REQUIRE_CALL(device->createFence(fenceDesc, fence1.writeRef()));
    REQUIRE_CALL(device->createFence(fenceDesc, fence2.writeRef()));

    IFence* signalFences[] = {fence1, fence2};
    uint64_t signalFenceValues[] = {10, 20};

    SubmitDesc submitDesc = {};
    submitDesc.signalFenceCount = 2;
    submitDesc.signalFences = signalFences;
    submitDesc.signalFenceValues = signalFenceValues;
    REQUIRE_CALL(device->getQueue(QueueType::Graphics)->submit(submitDesc));

    REQUIRE_CALL(device->waitForFences(2, signalFences, signalFenceValues, true, kTimeoutInfinite));

    uint64_t fence1Value, fence2Value;
    REQUIRE_CALL(fence1->getCurrentValue(&fence1Value));
    REQUIRE_CALL(fence2->getCurrentValue(&fence2Value));
    CHECK(fence1Value == 10);
    CHECK(fence2Value == 20);
}

GPU_TEST_CASE("fence-queue-wait", ALL & ~D3D11)
{
    FenceDesc fenceDesc = {};
    ComPtr<IFence> fence1;
    ComPtr<IFence> fence2;
    REQUIRE_CALL(device->createFence(fenceDesc, fence1.writeRef()));
    REQUIRE_CALL(device->createFence(fenceDesc, fence2.writeRef()));

    fence1->setCurrentValue(10);
    fence2->setCurrentValue(20);

    IFence* waitFences[] = {fence1, fence2};
    uint64_t waitFenceValues[] = {10, 20};

    SubmitDesc submitDesc = {};
    submitDesc.waitFenceCount = 2;
    submitDesc.waitFences = waitFences;
    submitDesc.waitFenceValues = waitFenceValues;
    REQUIRE_CALL(device->getQueue(QueueType::Graphics)->submit(submitDesc));
    REQUIRE_CALL(device->getQueue(QueueType::Graphics)->waitOnHost());
}

// A fence signaled by a submission must keep its old value until the GPU has finished the submitted work.
// The test keeps the GPU busy with a compute dispatch of bounded length, then checks the fence right after
// the submit (old value) and after waiting for it (new value).
// CUDA is left out until its fences stop signaling on the host at submit time (same issue, CUDA side).
GPU_TEST_CASE("fence-queue-signal-after-work-done", ALL & ~(D3D11 | CPU | CUDA))
{
    const char* source = R"(
        RWStructuredBuffer<uint> result;
        uniform uint iterations;
        [shader("compute")]
        [numthreads(64, 1, 1)]
        void computeMain(uint3 tid: SV_DispatchThreadID)
        {
            uint x = tid.x;
            // Hard cap, whatever the host passes.
            uint count = min(iterations, 1u << 22);
            for (uint i = 0; i < count; i++)
            {
                x = x * 1664525u + 1013904223u;
                x ^= x >> 13;
            }
            result[tid.x] = x;
        }
    )";

    auto slangSession = device->getSlangSession();
    ComPtr<slang::IBlob> diagnostics;
    slang::IModule* module = slangSession->loadModuleFromSourceString(
        "fence-queue-signal-after-work-done",
        "fence-queue-signal-after-work-done.slang",
        source,
        diagnostics.writeRef()
    );
    diagnoseIfNeeded(diagnostics);
    REQUIRE(module != nullptr);
    ComPtr<slang::IEntryPoint> entryPoint;
    REQUIRE_CALL(module->findEntryPointByName("computeMain", entryPoint.writeRef()));
    slang::IComponentType* components[] = {module, entryPoint};
    ComPtr<slang::IComponentType> composite;
    REQUIRE_CALL(slangSession->createCompositeComponentType(components, 2, composite.writeRef()));
    ComPtr<slang::IComponentType> linked;
    REQUIRE_CALL(composite->link(linked.writeRef(), diagnostics.writeRef()));
    ShaderProgramDesc programDesc = {};
    programDesc.slangGlobalScope = linked.get();
    ComPtr<IShaderProgram> program;
    REQUIRE_CALL(device->createShaderProgram(programDesc, program.writeRef()));

    ComputePipelineDesc pipelineDesc = {};
    pipelineDesc.program = program.get();
    ComPtr<IComputePipeline> pipeline;
    REQUIRE_CALL(device->createComputePipeline(pipelineDesc, pipeline.writeRef()));

    const uint32_t groupCount = 1024;
    const uint32_t threadCount = groupCount * 64;
    BufferDesc bufferDesc = {};
    bufferDesc.size = threadCount * sizeof(uint32_t);
    bufferDesc.elementSize = sizeof(uint32_t);
    bufferDesc.usage = BufferUsage::UnorderedAccess | BufferUsage::CopySource;
    bufferDesc.defaultState = ResourceState::UnorderedAccess;
    ComPtr<IBuffer> buffer;
    REQUIRE_CALL(device->createBuffer(bufferDesc, nullptr, buffer.writeRef()));

    auto queue = device->getQueue(QueueType::Graphics);
    auto encodeBusyWork = [&](uint32_t iterations)
    {
        auto commandEncoder = queue->createCommandEncoder();
        auto passEncoder = commandEncoder->beginComputePass();
        ShaderCursor cursor(passEncoder->bindPipeline(pipeline));
        cursor["result"].setBinding(buffer);
        cursor["iterations"].setData(iterations);
        passEncoder->dispatchCompute(groupCount, 1, 1);
        passEncoder->end();
        return commandEncoder->finish();
    };

    // Grow the work from a small size until one dispatch takes at least 20 ms, so the check below does not
    // depend on the GPU's speed. The doubling stops at the shader's cap, so no dispatch runs much longer.
    // The first dispatch pays one-time costs (module loading, pipeline creation), so it is not timed.
    uint32_t iterations = 1024;
    std::chrono::steady_clock::duration busyTime{};
    queue->submit(encodeBusyWork(iterations));
    REQUIRE_CALL(queue->waitOnHost());
    for (;;)
    {
        auto start = std::chrono::steady_clock::now();
        queue->submit(encodeBusyWork(iterations));
        REQUIRE_CALL(queue->waitOnHost());
        auto elapsed = std::chrono::steady_clock::now() - start;
        busyTime = elapsed;
        if (elapsed >= std::chrono::milliseconds(20) || iterations >= (1u << 22))
            break;
        iterations *= 2;
    }
    MESSAGE("busy dispatch iterations: ", iterations);

    FenceDesc fenceDesc = {};
    fenceDesc.initialValue = 1;
    ComPtr<IFence> fence;
    REQUIRE_CALL(device->createFence(fenceDesc, fence.writeRef()));

    ComPtr<ICommandBuffer> commandBuffer = encodeBusyWork(iterations);
    ICommandBuffer* commandBuffers[] = {commandBuffer.get()};
    IFence* signalFences[] = {fence.get()};
    uint64_t signalFenceValues[] = {2};
    SubmitDesc submitDesc = {};
    submitDesc.commandBuffers = commandBuffers;
    submitDesc.commandBufferCount = 1;
    submitDesc.signalFences = signalFences;
    submitDesc.signalFenceValues = signalFenceValues;
    submitDesc.signalFenceCount = 1;
    auto submitStart = std::chrono::steady_clock::now();
    REQUIRE_CALL(queue->submit(submitDesc));

    // The fence must not report the signal before the work can have finished. The host thread may be
    // descheduled long enough for the work to finish, so a new value is only wrong if it shows up sooner than
    // half the measured dispatch time after the submit (a fence set at submit time shows it at once).
    auto earliestDone = submitStart + busyTime / 2;
    uint64_t value = 0;
    REQUIRE_CALL(fence->getCurrentValue(&value));
    if (value != 1)
        CHECK(std::chrono::steady_clock::now() >= earliestDone);
    // A short finite wait must time out rather than see the signal, unless the work can have finished.
    Result waitResult = device->waitForFences(1, signalFences, signalFenceValues, true, 1000000);
    if (waitResult != SLANG_E_TIME_OUT)
        CHECK(std::chrono::steady_clock::now() >= earliestDone);

    REQUIRE_CALL(device->waitForFences(1, signalFences, signalFenceValues, true, kTimeoutInfinite));
    REQUIRE_CALL(fence->getCurrentValue(&value));
    CHECK(value == 2);

    // A value set on the host must end a wait-all even while a submitted signal of that value is still
    // pending. The host sets it 1 ms into a 10 ms wait, while the GPU work takes about twice as long.
    uint64_t hostValues[] = {3};
    signalFenceValues[0] = 3;
    commandBuffer = encodeBusyWork(iterations);
    commandBuffers[0] = commandBuffer.get();
    REQUIRE_CALL(queue->submit(submitDesc));
    std::atomic<int64_t> setTimeNs{0};
    std::thread hostSignal(
        [&]()
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            fence->setCurrentValue(3);
            setTimeNs = std::chrono::steady_clock::now().time_since_epoch().count();
        }
    );
    waitResult = device->waitForFences(1, signalFences, hostValues, true, 10000000);
    auto returnTime = std::chrono::steady_clock::now();
    hostSignal.join();
    // A timeout is only correct if the host set the value too late for the wait to see it.
    if (waitResult != SLANG_OK)
    {
        auto setTime = std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(setTimeNs.load()));
        CHECK(setTime + std::chrono::milliseconds(3) >= returnTime);
    }

    REQUIRE_CALL(queue->waitOnHost());
}

#if SLANG_RHI_ENABLE_WGPU
// A fence that is signaled on every submit but never queried must not keep every signal. The app only waits
// with waitOnHost, so all but the newest signal have completed by the next submit and must be dropped then.
GPU_TEST_CASE("fence-wgpu-pending-signals-bounded", WGPU)
{
    FenceDesc fenceDesc = {};
    fenceDesc.initialValue = 0;
    ComPtr<IFence> fence;
    REQUIRE_CALL(device->createFence(fenceDesc, fence.writeRef()));
    IFence* baseFence = fence.get();
    if (auto debugFence = dynamic_cast<debug::DebugFence*>(baseFence))
        baseFence = debugFence->baseObject.get();
    wgpu::FenceImpl* fenceImpl = checked_cast<wgpu::FenceImpl*>(baseFence);
    auto pendingCount = [&]()
    {
        std::lock_guard<std::mutex> lock(fenceImpl->m_mutex);
        return fenceImpl->m_pendingSignals.size();
    };

    auto queue = device->getQueue(QueueType::Graphics);
    const uint64_t signalCount = 64;
    for (uint64_t i = 1; i <= signalCount; ++i)
    {
        auto commandEncoder = queue->createCommandEncoder();
        ComPtr<ICommandBuffer> commandBuffer = commandEncoder->finish();
        ICommandBuffer* commandBuffers[] = {commandBuffer.get()};
        IFence* signalFences[] = {fence.get()};
        uint64_t signalFenceValues[] = {i};
        SubmitDesc submitDesc = {};
        submitDesc.commandBuffers = commandBuffers;
        submitDesc.commandBufferCount = 1;
        submitDesc.signalFences = signalFences;
        submitDesc.signalFenceValues = signalFenceValues;
        submitDesc.signalFenceCount = 1;
        REQUIRE_CALL(queue->submit(submitDesc));
        REQUIRE_CALL(queue->waitOnHost());
        // Only the signal just submitted may still be pending.
        CHECK(pendingCount() <= 1);
    }
    CHECK(pendingCount() <= 1);

    // Dropping the completed signals must not lose their values.
    uint64_t value = 0;
    REQUIRE_CALL(fence->getCurrentValue(&value));
    CHECK(value == signalCount);
    CHECK(pendingCount() == 0);
}
#endif
