#include "testing.h"

#include <atomic>
#include <chrono>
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

GPU_TEST_CASE("fence-wait-no-fences", ALL & ~D3D11)
{
    // There is nothing to wait for: both wait-all and wait-any return at once.
    CHECK(device->waitForFences(0, nullptr, nullptr, true, kTimeoutInfinite) == SLANG_OK);
    CHECK(device->waitForFences(0, nullptr, nullptr, false, 0) == SLANG_OK);
}

// Two host threads wait on the same fence for different values while the host signals it one step at a time.
// Neither waiter may return before its value is reached, and each must return once it is. Every wait has a timeout,
// so a lost wake-up fails the test instead of hanging it.
GPU_TEST_CASE("fence-wait-two-threads", ALL & ~D3D11)
{
    FenceDesc fenceDesc = {};
    ComPtr<IFence> fence;
    REQUIRE_CALL(device->createFence(fenceDesc, fence.writeRef()));

    struct Waiter
    {
        uint64_t value = 0;
        std::atomic<bool> done{false};
        Result result = SLANG_OK;
        uint64_t valueAtWake = 0;
    };
    auto wait = [&](Waiter& waiter)
    {
        IFence* fences[] = {fence.get()};
        uint64_t values[] = {waiter.value};
        waiter.result = device->waitForFences(1, fences, values, true, 2000000000ull); // 2 s
        fence->getCurrentValue(&waiter.valueAtWake);
        waiter.done = true;
    };
    auto waitUntilDone = [](Waiter& waiter)
    {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!waiter.done && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return waiter.done.load();
    };
    auto pause = []()
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    };

    for (uint64_t round = 0; round < 10; ++round)
    {
        CAPTURE(round);
        // The waiter for the later value starts first, so it is the first in line for any shared wake-up.
        Waiter late, early;
        late.value = 2 * round + 2;
        early.value = 2 * round + 1;
        // Join the workers on every exit path (a failed REQUIRE throws) before `late` and `early` go away.
        struct JoinGuard
        {
            std::thread& thread;
            ~JoinGuard()
            {
                if (thread.joinable())
                    thread.join();
            }
        };
        std::thread lateThread(wait, std::ref(late));
        JoinGuard lateGuard{lateThread};
        pause();
        std::thread earlyThread(wait, std::ref(early));
        JoinGuard earlyGuard{earlyThread};
        pause();
        bool noneEarly = !late.done && !early.done;

        REQUIRE_CALL(fence->setCurrentValue(early.value));
        bool earlyWoke = waitUntilDone(early);
        pause();
        bool lateStillWaiting = !late.done;

        REQUIRE_CALL(fence->setCurrentValue(late.value));
        bool lateWoke = waitUntilDone(late);
        earlyThread.join();
        lateThread.join();

        CHECK(noneEarly);
        CHECK(earlyWoke);
        CHECK(lateStillWaiting);
        CHECK(lateWoke);
        CHECK(early.result == SLANG_OK);
        CHECK(late.result == SLANG_OK);
        CHECK(early.valueAtWake >= early.value);
        CHECK(late.valueAtWake >= late.value);
        if (!(noneEarly && earlyWoke && lateStillWaiting && lateWoke && early.result == SLANG_OK &&
              late.result == SLANG_OK && early.valueAtWake >= early.value && late.valueAtWake >= late.value))
            break;
    }
}

// A finite timeout close to UINT64_MAX must still wait, not wrap around to an immediate timeout.
GPU_TEST_CASE("fence-wait-huge-timeout", ALL & ~D3D11)
{
    FenceDesc fenceDesc = {};
    ComPtr<IFence> fence;
    REQUIRE_CALL(device->createFence(fenceDesc, fence.writeRef()));

    std::thread signaller(
        [&]()
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            fence->setCurrentValue(1);
        }
    );
    IFence* fences[] = {fence.get()};
    uint64_t values[] = {1};
    Result result = device->waitForFences(1, fences, values, true, ~0ull - 1);
    signaller.join();
    CHECK(result == SLANG_OK);
    uint64_t value = 0;
    REQUIRE_CALL(fence->getCurrentValue(&value));
    CHECK(value >= 1);
}

// A wait that timed out leaves its registration pending. When the fence later reaches that value, the late signal
// must not wake a different wait (on Linux the closed event's descriptor could be reused by the next wait's event).
GPU_TEST_CASE("fence-wait-after-timeout", ALL & ~D3D11)
{
    FenceDesc fenceDesc = {};
    ComPtr<IFence> fence;
    REQUIRE_CALL(device->createFence(fenceDesc, fence.writeRef()));
    IFence* fences[] = {fence.get()};

    for (uint64_t round = 0; round < 3; ++round)
    {
        CAPTURE(round);
        uint64_t base = 2 * round;
        uint64_t first[] = {base + 1};
        CHECK(device->waitForFences(1, fences, first, true, 10000000ull) == SLANG_E_TIME_OUT); // 10 ms

        Result secondResult = SLANG_OK;
        std::thread waiter(
            [&]()
            {
                uint64_t second[] = {base + 2};
                secondResult = device->waitForFences(1, fences, second, true, 300000000ull); // 300 ms
            }
        );
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        Result setResult = fence->setCurrentValue(base + 1); // reaches the timed-out wait's value only
        waiter.join();
        REQUIRE_CALL(setResult);
        // The second wait's value is never reached, so it can only time out, however the threads are scheduled.
        CHECK(secondResult == SLANG_E_TIME_OUT);
        uint64_t value = 0;
        REQUIRE_CALL(fence->getCurrentValue(&value));
        CHECK(value == base + 1);
        REQUIRE_CALL(fence->setCurrentValue(base + 2));
    }
}
