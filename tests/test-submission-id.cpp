#include "testing.h"

#if SLANG_RHI_ENABLE_CUDA
#include "../src/cuda/cuda-api.h"
#include "../src/cuda/cuda-utils.h"
#endif

#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>
#include <vector>

using namespace rhi;
using namespace rhi::testing;

namespace {

ComPtr<IBuffer> createTestBuffer(IDevice* device, size_t size = 256)
{
    std::vector<uint8_t> initialData(size, 0xff);
    BufferDesc bufferDesc = {};
    bufferDesc.size = size;
    bufferDesc.usage = BufferUsage::UnorderedAccess | BufferUsage::CopyDestination | BufferUsage::CopySource;
    ComPtr<IBuffer> buffer;
    REQUIRE_CALL(device->createBuffer(bufferDesc, initialData.data(), buffer.writeRef()));
    return buffer;
}

/// Submit a command buffer that clears the buffer and return the submission ID.
uint64_t submitClear(ICommandQueue* queue, IBuffer* buffer)
{
    auto encoder = queue->createCommandEncoder();
    encoder->clearBuffer(buffer, kEntireBuffer);
    uint64_t submissionId = 0;
    REQUIRE_CALL(queue->submit(encoder->finish(), &submissionId));
    return submissionId;
}

} // namespace

GPU_TEST_CASE("submission-id-increasing", ALL)
{
    auto queue = device->getQueue(QueueType::Graphics);
    ComPtr<IBuffer> buffer = createTestBuffer(device);

    uint64_t lastId = 0;
    for (int i = 0; i < 8; ++i)
    {
        uint64_t id = submitClear(queue, buffer);
        CHECK(id > lastId);
        lastId = id;
    }

    // The ID is optional.
    {
        auto encoder = queue->createCommandEncoder();
        encoder->clearBuffer(buffer, kEntireBuffer);
        REQUIRE_CALL(queue->submit(encoder->finish()));
    }

    // A submission without command buffers gets an ID as well.
    {
        SubmitDesc desc = {};
        uint64_t id = 0;
        REQUIRE_CALL(queue->submit(desc, &id));
        CHECK(id > lastId + 1);
        lastId = id;
    }

    uint64_t id = submitClear(queue, buffer);
    CHECK(id > lastId);

    REQUIRE_CALL(queue->waitOnHost());
}

GPU_TEST_CASE("submission-id-initial-state", ALL)
{
    auto queue = device->getQueue(QueueType::Graphics);

    // ID 0 is never used for a submission and is always complete.
    CHECK(queue->waitForSubmission(0, 0) == SLANG_OK);
    CHECK(queue->waitForSubmission(0, kTimeoutInfinite) == SLANG_OK);

    uint64_t completedId = ~uint64_t(0);
    REQUIRE_CALL(queue->getCompletedSubmissionId(&completedId));

    ComPtr<IBuffer> buffer = createTestBuffer(device);
    uint64_t id = submitClear(queue, buffer);
    CHECK(id > 0);
    // Completion is never reported for a submission that was not made yet.
    CHECK(completedId < id);

    REQUIRE_CALL(queue->waitOnHost());
}

GPU_TEST_CASE("submission-id-wait", ALL)
{
    auto queue = device->getQueue(QueueType::Graphics);
    ComPtr<IBuffer> buffer = createTestBuffer(device);

    uint64_t id1 = submitClear(queue, buffer);
    uint64_t id2 = submitClear(queue, buffer);
    CHECK(id2 > id1);

    // Wait for the later submission, which implies completion of the earlier one.
    REQUIRE_CALL(queue->waitForSubmission(id2, kTimeoutInfinite));

    uint64_t completedId = 0;
    REQUIRE_CALL(queue->getCompletedSubmissionId(&completedId));
    CHECK(completedId >= id2);

    // Waiting for completed submissions returns immediately, with any timeout.
    CHECK(queue->waitForSubmission(id1, 0) == SLANG_OK);
    CHECK(queue->waitForSubmission(id2, 0) == SLANG_OK);
    CHECK(queue->waitForSubmission(id1, 1000) == SLANG_OK);
    CHECK(queue->waitForSubmission(id2, kTimeoutInfinite) == SLANG_OK);

    // The work is done, so the result is visible.
    ComPtr<ISlangBlob> blob;
    REQUIRE_CALL(device->readBuffer(buffer, 0, 256, blob.writeRef()));
    auto data = (const uint8_t*)blob->getBufferPointer();
    for (size_t i = 0; i < 256; ++i)
    {
        CAPTURE(i);
        CHECK_EQ(data[i], 0);
    }
}

GPU_TEST_CASE("submission-id-wait-with-timeout", ALL)
{
    auto queue = device->getQueue(QueueType::Graphics);
    ComPtr<IBuffer> buffer = createTestBuffer(device);

    uint64_t id = submitClear(queue, buffer);

    // Clearing a small buffer finishes well within the timeout.
    // A timed out wait is retried, as the only thing checked here is that the wait eventually succeeds.
    Result result = SLANG_E_TIME_OUT;
    for (int i = 0; i < 100 && result == SLANG_E_TIME_OUT; ++i)
    {
        result = queue->waitForSubmission(id, 100 * 1000 * 1000);
    }
    CHECK(result == SLANG_OK);

    uint64_t completedId = 0;
    REQUIRE_CALL(queue->getCompletedSubmissionId(&completedId));
    CHECK(completedId >= id);
}

GPU_TEST_CASE("submission-id-poll", ALL)
{
    auto queue = device->getQueue(QueueType::Graphics);
    ComPtr<IBuffer> buffer = createTestBuffer(device);

    uint64_t id = submitClear(queue, buffer);

    // Polling alone has to make progress, without any further submissions or waits.
    uint64_t completedId = 0;
    for (int i = 0; i < 10000 && completedId < id; ++i)
    {
        REQUIRE_CALL(queue->getCompletedSubmissionId(&completedId));
        if (completedId < id)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(completedId >= id);
    CHECK(queue->waitForSubmission(id, 0) == SLANG_OK);
}

GPU_TEST_CASE("submission-id-wait-on-host", ALL)
{
    auto queue = device->getQueue(QueueType::Graphics);
    ComPtr<IBuffer> buffer = createTestBuffer(device);

    uint64_t lastId = 0;
    for (int i = 0; i < 4; ++i)
        lastId = submitClear(queue, buffer);

    REQUIRE_CALL(queue->waitOnHost());

    uint64_t completedId = 0;
    REQUIRE_CALL(queue->getCompletedSubmissionId(&completedId));
    CHECK(completedId >= lastId);
    CHECK(queue->waitForSubmission(lastId, 0) == SLANG_OK);
}

// Waiting for a submission that was not made is an error, not a hang.
GPU_TEST_CASE("submission-id-wait-invalid", ALL)
{
    auto queue = device->getQueue(QueueType::Graphics);
    ComPtr<IBuffer> buffer = createTestBuffer(device);

    uint64_t id = submitClear(queue, buffer);
    REQUIRE_CALL(queue->waitOnHost());

    // IDs are not consecutive, so use an ID far beyond what was submitted.
    CHECK(queue->waitForSubmission(id + 1000000, 0) == SLANG_E_INVALID_ARG);
    CHECK(queue->waitForSubmission(id + 1000000, kTimeoutInfinite) == SLANG_E_INVALID_ARG);
    CHECK(queue->waitForSubmission(~uint64_t(0), kTimeoutInfinite) == SLANG_E_INVALID_ARG);
}

// Completion can be queried and waited for from another thread while the main thread submits.
// On D3D11 and WebGPU this must not run concurrently with any other use of the device (here: creating
// command encoders and resources on the main thread), so these are excluded.
GPU_TEST_CASE("submission-id-concurrent-query", ALL & ~D3D11 & ~WGPU)
{
    auto queue = device->getQueue(QueueType::Graphics);
    ComPtr<IBuffer> buffer = createTestBuffer(device);

    std::atomic<uint64_t> lastSubmittedId{0};
    std::atomic<bool> done{false};
    std::atomic<bool> failed{false};

    uint64_t baseId = submitClear(queue, buffer);
    lastSubmittedId = baseId;

    std::thread thread(
        [&]()
        {
            uint64_t lastCompletedId = 0;
            while (!done)
            {
                uint64_t completedId = 0;
                if (SLANG_FAILED(queue->getCompletedSubmissionId(&completedId)))
                    failed = true;
                // Completion never goes backwards.
                if (completedId < lastCompletedId)
                    failed = true;
                lastCompletedId = completedId;

                uint64_t id = lastSubmittedId;
                Result result = queue->waitForSubmission(id, 1000 * 1000);
                if (result != SLANG_OK && result != SLANG_E_TIME_OUT)
                    failed = true;
                if (result == SLANG_OK)
                {
                    if (SLANG_FAILED(queue->getCompletedSubmissionId(&completedId)))
                        failed = true;
                    if (completedId < id)
                        failed = true;
                    lastCompletedId = completedId;
                }
            }
        }
    );

    // Stop and join the thread also if an assertion below fails (which throws).
    struct ThreadJoiner
    {
        std::thread& thread;
        std::atomic<bool>& done;
        ~ThreadJoiner()
        {
            done = true;
            if (thread.joinable())
                thread.join();
        }
    };
    {
        ThreadJoiner joiner{thread, done};

        for (int i = 0; i < 200; ++i)
        {
            uint64_t id = submitClear(queue, buffer);
            lastSubmittedId = id;
        }
        REQUIRE_CALL(queue->waitForSubmission(lastSubmittedId, kTimeoutInfinite));
    }
    uint64_t finalId = lastSubmittedId;

    CHECK(!failed);

    uint64_t completedId = 0;
    REQUIRE_CALL(queue->getCompletedSubmissionId(&completedId));
    CHECK(completedId >= finalId);
}

namespace {

/// Compute workload that keeps the GPU busy for a noticeable time.
struct BusyWork
{
    static constexpr uint32_t kGroupCount = 4096;
    static constexpr uint32_t kMaxIterations = 1u << 26;

    ComPtr<IDevice> device;
    ComPtr<ICommandQueue> queue;
    ComPtr<IComputePipeline> pipeline;
    ComPtr<IBuffer> result;
    /// Iteration count that keeps the GPU busy for at least 100 ms.
    uint32_t iterations = 0;

    void init(IDevice* device_)
    {
        device = device_;
        queue = device->getQueue(QueueType::Graphics);

        ComPtr<IShaderProgram> program;
        REQUIRE_CALL(loadComputeProgramFromSource(
            device,
            R"(
            RWStructuredBuffer<uint> result;
            uniform uint iterations;
            [shader("compute")]
            [numthreads(64, 1, 1)]
            void computeMain(uint3 tid : SV_DispatchThreadID)
            {
                uint x = tid.x;
                // Hard cap, whatever the host passes.
                uint count = min(iterations, 1u << 26);
                for (uint i = 0; i < count; i++)
                {
                    x = x * 1664525u + 1013904223u;
                    x ^= x >> 13;
                }
                result[tid.x] = x;
            }
        )",
            program.writeRef()
        ));

        ComputePipelineDesc pipelineDesc = {};
        pipelineDesc.program = program;
        pipeline = device->createComputePipeline(pipelineDesc);
        REQUIRE(pipeline);

        BufferDesc resultDesc = {};
        resultDesc.size = kGroupCount * 64 * sizeof(uint32_t);
        resultDesc.elementSize = sizeof(uint32_t);
        resultDesc.usage = BufferUsage::UnorderedAccess | BufferUsage::CopySource;
        resultDesc.defaultState = ResourceState::UnorderedAccess;
        result = device->createBuffer(resultDesc);
        REQUIRE(result);
    }

    uint64_t submit(uint32_t iterations_, void* cudaStream = kInvalidCUDAStream)
    {
        auto encoder = queue->createCommandEncoder();
        auto pass = encoder->beginComputePass();
        auto root = pass->bindPipeline(pipeline);
        ShaderCursor cursor(root);
        REQUIRE_CALL(cursor["result"].setBinding(result));
        REQUIRE_CALL(cursor["iterations"].setData(iterations_));
        pass->dispatchCompute(kGroupCount, 1, 1);
        pass->end();
        ComPtr<ICommandBuffer> commandBuffer = encoder->finish();
        ICommandBuffer* commandBuffers[] = {commandBuffer.get()};
        SubmitDesc desc = {};
        desc.commandBuffers = commandBuffers;
        desc.commandBufferCount = 1;
        desc.cudaStream = cudaStream;
        uint64_t id = 0;
        REQUIRE_CALL(queue->submit(desc, &id));
        return id;
    }

    /// Find an iteration count that keeps the GPU busy for at least 100 ms.
    /// This is well above the overhead and granularity of waiting for a submission.
    /// Returns false if the device cannot be kept busy for that long.
    bool calibrate()
    {
        // The first dispatch includes one-time costs (e.g. loading the kernel), so it is not measured.
        REQUIRE_CALL(queue->waitForSubmission(submit(1), kTimeoutInfinite));

        for (iterations = 16;; iterations *= 2)
        {
            auto start = std::chrono::steady_clock::now();
            uint64_t id = submit(iterations);
            REQUIRE_CALL(queue->waitForSubmission(id, kTimeoutInfinite));
            auto elapsed = std::chrono::steady_clock::now() - start;
            if (elapsed >= std::chrono::milliseconds(100))
                return true;
            if (iterations >= kMaxIterations)
                return false;
        }
    }
};

} // namespace

// A submission must not be reported as completed while the GPU is still executing it.
// The test keeps the GPU busy with a compute dispatch, sized so that it runs for a noticeable time,
// and checks for completion right after the submit.
// The CPU backend executes commands synchronously in submit.
GPU_TEST_CASE("submission-id-not-completed-early", ALL & ~CPU)
{
    BusyWork work;
    work.init(device);
    if (!work.calibrate())
        SKIP("Cannot keep the device busy for long enough");

    auto queue = work.queue;
    int checkedCount = 0;
    for (int i = 0; i < 4; ++i)
    {
        auto start = std::chrono::steady_clock::now();
        uint64_t id = work.submit(work.iterations);

        // Right after the submit, the work cannot have completed.
        uint64_t completedId = 0;
        REQUIRE_CALL(queue->getCompletedSubmissionId(&completedId));
        Result pollResult = queue->waitForSubmission(id, 0);
        Result waitResult = queue->waitForSubmission(id, 1000);
        auto elapsed = std::chrono::steady_clock::now() - start;

        // The work takes at least 100 ms. If this thread got delayed (e.g. descheduled) for a good part of that,
        // the work can be finished by now, so the results are only checked if the queries were made in time.
        if (elapsed < std::chrono::milliseconds(50))
        {
            ++checkedCount;
            CHECK(completedId < id);
            CHECK(pollResult == SLANG_E_TIME_OUT);
            CHECK(waitResult == SLANG_E_TIME_OUT);
        }

        REQUIRE_CALL(queue->waitForSubmission(id, kTimeoutInfinite));
        REQUIRE_CALL(queue->getCompletedSubmissionId(&completedId));
        CHECK(completedId >= id);
    }

    if (checkedCount == 0)
        MESSAGE("Queries were delayed, early completion was not checked");
}

#if SLANG_RHI_ENABLE_CUDA

// Submissions to different CUDA streams are not ordered. A submission on another stream that completes
// first must not make earlier, still running submissions on the queue's stream be reported as completed.
GPU_TEST_CASE("submission-id-cuda-multi-stream", CUDA)
{
    BusyWork work;
    work.init(device);
    if (!work.calibrate())
        SKIP("Cannot keep the device busy for long enough");

    auto queue = work.queue;

    // The stream must be non-blocking: other streams implicitly synchronize with the default (NULL) stream,
    // which is the queue's stream.
    const unsigned int kStreamNonBlocking = 1; // CU_STREAM_NON_BLOCKING
    CUstream stream = nullptr;
    SLANG_CUDA_ASSERT_ON_FAIL(cuStreamCreate(&stream, kStreamNonBlocking));

    int checkedCount = 0;
    for (int i = 0; i < 4; ++i)
    {
        // Long running work on the queue's stream, followed by short work on another stream.
        uint64_t slowId = work.submit(work.iterations);
        uint64_t fastId = work.submit(1, stream);
        CHECK(fastId > slowId);

        // Wait for the short work to finish. The long running work is still executing.
        SLANG_CUDA_ASSERT_ON_FAIL(cuStreamSynchronize(stream));

        uint64_t completedId = 0;
        REQUIRE_CALL(queue->getCompletedSubmissionId(&completedId));
        Result slowWaitResult = queue->waitForSubmission(slowId, 0);
        Result fastWaitResult = queue->waitForSubmission(fastId, 0);

        // Streams are not guaranteed to execute concurrently (e.g. when other processes use the GPU),
        // so the long running work can be finished by now. Only check if it is still running after the queries.
        // The queue's stream is the default (NULL) stream.
        if (cuStreamQuery(nullptr) == CUDA_ERROR_NOT_READY)
        {
            ++checkedCount;
            CHECK(completedId < slowId);
            CHECK(slowWaitResult == SLANG_E_TIME_OUT);
            // Completion is reported in order, so the later submission is not complete either.
            CHECK(fastWaitResult == SLANG_E_TIME_OUT);
        }

        REQUIRE_CALL(queue->waitForSubmission(fastId, kTimeoutInfinite));
        REQUIRE_CALL(queue->getCompletedSubmissionId(&completedId));
        CHECK(completedId >= fastId);
    }

    REQUIRE_CALL(queue->waitOnHost());
    SLANG_CUDA_ASSERT_ON_FAIL(cuStreamDestroy(stream));

    if (checkedCount == 0)
        MESSAGE("Streams did not execute concurrently, ordering was not checked");
}

#endif // SLANG_RHI_ENABLE_CUDA
