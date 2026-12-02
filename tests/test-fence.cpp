#include "testing.h"

#include <atomic>
#include <thread>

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

GPU_TEST_CASE("fence-queue-wait-on-queue-signal", ALL & ~D3D11)
{
    // A queue wait on a value signaled by an earlier submission to the same queue
    // must succeed even if the GPU has not finished the signaling submission yet.
    ComPtr<IFence> fence;
    REQUIRE_CALL(device->createFence({}, fence.writeRef()));
    ComPtr<ICommandQueue> queue = device->getQueue(QueueType::Graphics);

    IFence* fences[] = {fence};
    uint64_t values[] = {1};

    {
        auto encoder = queue->createCommandEncoder();
        ComPtr<ICommandBuffer> commandBuffer = encoder->finish();
        ICommandBuffer* commandBuffers[] = {commandBuffer};
        SubmitDesc submitDesc = {};
        submitDesc.commandBuffers = commandBuffers;
        submitDesc.commandBufferCount = 1;
        submitDesc.signalFences = fences;
        submitDesc.signalFenceValues = values;
        submitDesc.signalFenceCount = 1;
        REQUIRE_CALL(queue->submit(submitDesc));
    }
    {
        auto encoder = queue->createCommandEncoder();
        ComPtr<ICommandBuffer> commandBuffer = encoder->finish();
        ICommandBuffer* commandBuffers[] = {commandBuffer};
        SubmitDesc submitDesc = {};
        submitDesc.commandBuffers = commandBuffers;
        submitDesc.commandBufferCount = 1;
        submitDesc.waitFences = fences;
        submitDesc.waitFenceValues = values;
        submitDesc.waitFenceCount = 1;
        REQUIRE_CALL(queue->submit(submitDesc));
    }

    REQUIRE_CALL(queue->waitOnHost());
    uint64_t value;
    REQUIRE_CALL(fence->getCurrentValue(&value));
    CHECK(value == 1);
}

GPU_TEST_CASE("fence-queue-signal-concurrent-query", ALL & ~D3D11)
{
    // Submit many command buffers signaling increasing values while another thread queries the fence.
    // The observed value must never decrease and never exceed the last submitted value.
    ComPtr<IFence> fence;
    REQUIRE_CALL(device->createFence({}, fence.writeRef()));
    ComPtr<ICommandQueue> queue = device->getQueue(QueueType::Graphics);

    BufferDesc bufferDesc = {};
    bufferDesc.size = 64 * 1024;
    bufferDesc.usage = BufferUsage::CopySource | BufferUsage::CopyDestination;
    ComPtr<IBuffer> src = device->createBuffer(bufferDesc);
    ComPtr<IBuffer> dst = device->createBuffer(bufferDesc);
    REQUIRE(src);
    REQUIRE(dst);

    const uint64_t kSubmitCount = 500;
    std::atomic<uint64_t> lastSubmitted{0};
    std::atomic<bool> done{false};
    std::atomic<bool> monotonic{true};
    std::atomic<bool> bounded{true};
    std::atomic<bool> queryFailed{false};

    std::thread queryThread(
        [&]()
        {
            uint64_t previous = 0;
            while (!done)
            {
                uint64_t value;
                if (SLANG_FAILED(fence->getCurrentValue(&value)))
                {
                    queryFailed = true;
                    break;
                }
                if (value < previous)
                    monotonic = false;
                // The submission in progress may already have been signaled and completed.
                if (value > lastSubmitted + 1)
                    bounded = false;
                previous = value;
            }
        }
    );

    for (uint64_t i = 1; i <= kSubmitCount; ++i)
    {
        auto encoder = queue->createCommandEncoder();
        encoder->copyBuffer(dst, 0, src, 0, bufferDesc.size);
        ComPtr<ICommandBuffer> commandBuffer = encoder->finish();
        ICommandBuffer* commandBuffers[] = {commandBuffer};
        IFence* fences[] = {fence};
        uint64_t values[] = {i};
        SubmitDesc submitDesc = {};
        submitDesc.commandBuffers = commandBuffers;
        submitDesc.commandBufferCount = 1;
        submitDesc.signalFences = fences;
        submitDesc.signalFenceValues = values;
        submitDesc.signalFenceCount = 1;
        REQUIRE_CALL(queue->submit(submitDesc));
        lastSubmitted = i;
    }

    IFence* fences[] = {fence};
    uint64_t values[] = {kSubmitCount};
    REQUIRE_CALL(device->waitForFences(1, fences, values, true, kTimeoutInfinite));
    done = true;
    queryThread.join();

    CHECK(!queryFailed);
    CHECK(monotonic);
    CHECK(bounded);
    uint64_t value;
    REQUIRE_CALL(fence->getCurrentValue(&value));
    CHECK(value == kSubmitCount);
    REQUIRE_CALL(queue->waitOnHost());
}

#if SLANG_RHI_ENABLE_CUDA

#include "../src/cuda/cuda-device.h"
#include "../src/cuda/cuda-api.h"
#include "../src/cuda/cuda-utils.h"
#include "debug-layer/debug-device.h"

#include <condition_variable>

namespace {

rhi::cuda::DeviceImpl* getCUDADeviceImpl(IDevice* device)
{
    if (auto debugDevice = dynamic_cast<debug::DebugDevice*>(device))
        return (rhi::cuda::DeviceImpl*)debugDevice->baseObject.get();
    return (rhi::cuda::DeviceImpl*)device;
}

/// Blocks a CUDA stream on the host until released, so tests can observe work that is
/// submitted but not yet executed. Released on destruction so a failing test cannot hang.
struct StreamGate
{
    std::mutex mutex;
    std::condition_variable cv;
    bool open = false;

    static void callback(void* userData)
    {
        StreamGate* gate = static_cast<StreamGate*>(userData);
        std::unique_lock<std::mutex> lock(gate->mutex);
        gate->cv.wait(
            lock,
            [gate]
            {
                return gate->open;
            }
        );
    }

    void release()
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            open = true;
        }
        cv.notify_all();
    }

    ~StreamGate() { release(); }
};

} // namespace

GPU_TEST_CASE("fence-cuda-signal-waits-for-gpu", CUDA)
{
    rhi::cuda::DeviceImpl* cudaDevice = getCUDADeviceImpl(device);
    ComPtr<ICommandQueue> queue = device->getQueue(QueueType::Graphics);
    NativeHandle queueHandle;
    REQUIRE_CALL(queue->getNativeHandle(&queueHandle));
    CUstream stream = (CUstream)queueHandle.value;

    ComPtr<IFence> fence;
    REQUIRE_CALL(device->createFence({}, fence.writeRef()));

    StreamGate gate;
    {
        SLANG_CUDA_CTX_SCOPE(cudaDevice);
        REQUIRE(cuLaunchHostFunc(stream, StreamGate::callback, &gate) == CUDA_SUCCESS);
    }

    // Submit more than kMaxSubmitsWithoutEvent submissions, each signaling the fence.
    const uint64_t kSubmitCount = 300;
    for (uint64_t i = 1; i <= kSubmitCount; ++i)
    {
        auto encoder = queue->createCommandEncoder();
        ComPtr<ICommandBuffer> commandBuffer = encoder->finish();
        ICommandBuffer* commandBuffers[] = {commandBuffer};
        IFence* fences[] = {fence};
        uint64_t values[] = {i};
        SubmitDesc submitDesc = {};
        submitDesc.commandBuffers = commandBuffers;
        submitDesc.commandBufferCount = 1;
        submitDesc.signalFences = fences;
        submitDesc.signalFenceValues = values;
        submitDesc.signalFenceCount = 1;
        REQUIRE_CALL(queue->submit(submitDesc));

        // Querying in between must not report work that is blocked behind the gate.
        if (i % 50 == 0)
        {
            uint64_t value;
            REQUIRE_CALL(fence->getCurrentValue(&value));
            CHECK(value == 0);
        }
    }

    IFence* fences[] = {fence};
    uint64_t values[] = {1};
    CHECK(device->waitForFences(1, fences, values, true, 0) == SLANG_E_TIME_OUT);
    CHECK(device->waitForFences(1, fences, values, true, 1000000) == SLANG_E_TIME_OUT);

    gate.release();

    uint64_t value;

    values[0] = kSubmitCount;
    REQUIRE_CALL(device->waitForFences(1, fences, values, true, kTimeoutInfinite));
    REQUIRE_CALL(fence->getCurrentValue(&value));
    CHECK(value == kSubmitCount);
}

#endif // SLANG_RHI_ENABLE_CUDA
