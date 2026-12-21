#pragma once

#include "common.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <utility>

namespace rhi {

class BlockingTaskPool : public ITaskPool, public ComObject
{
public:
    SLANG_COM_OBJECT_IUNKNOWN_ALL

    ITaskPool* getInterface(const Guid& guid);

public:
    virtual SLANG_NO_THROW uint32_t SLANG_MCALL getWorkerCount() override;

    virtual SLANG_NO_THROW TaskHandle SLANG_MCALL submitTask(
        void (*func)(void*),
        void* payload,
        void (*payloadDeleter)(void*),
        TaskGroupHandle group = nullptr
    ) override;

    virtual SLANG_NO_THROW void SLANG_MCALL releaseTask(TaskHandle task) override;

    virtual SLANG_NO_THROW void SLANG_MCALL waitAndReleaseTask(TaskHandle task) override;

    virtual SLANG_NO_THROW TaskGroupHandle SLANG_MCALL createTaskGroup() override;

    virtual SLANG_NO_THROW void SLANG_MCALL waitAndReleaseTaskGroup(TaskGroupHandle group) override;

private:
    struct Task;
};

class ThreadedTaskPool : public ITaskPool, public ComObject
{
public:
    SLANG_COM_OBJECT_IUNKNOWN_ALL

    ITaskPool* getInterface(const Guid& guid);

public:
    ThreadedTaskPool(int workerCount = -1);
    ~ThreadedTaskPool() override;

    virtual SLANG_NO_THROW uint32_t SLANG_MCALL getWorkerCount() override;

    virtual SLANG_NO_THROW TaskHandle SLANG_MCALL submitTask(
        void (*func)(void*),
        void* payload,
        void (*payloadDeleter)(void*),
        TaskGroupHandle group = nullptr
    ) override;

    virtual SLANG_NO_THROW void SLANG_MCALL releaseTask(TaskHandle task) override;

    virtual SLANG_NO_THROW void SLANG_MCALL waitAndReleaseTask(TaskHandle task) override;

    virtual SLANG_NO_THROW TaskGroupHandle SLANG_MCALL createTaskGroup() override;

    virtual SLANG_NO_THROW void SLANG_MCALL waitAndReleaseTaskGroup(TaskGroupHandle group) override;

private:
    struct Task;
    struct Pool;

    Pool* m_pool;
};

/// Set the global task scheduler.
/// Can be called to replace the current task pool when no devices are alive.
Result setGlobalTaskPool(ITaskPool* taskPool);

/// Initialize the global task pool with the given worker count.
/// A value of 0 creates a BlockingTaskPool.
/// A value of -1 creates a ThreadedTaskPool with std::thread::hardware_concurrency() worker threads.
/// Any positive value creates a ThreadedTaskPool with that many worker threads.
/// Can be called to replace the current task pool when no devices are alive.
Result initGlobalTaskPool(int workerCount);

/// Returns the global task pool.
ITaskPool* globalTaskPool();

/// Run work on the calling thread together with up to `maxHelpers` helper tasks on `taskPool`.
///
/// `maxHelpers` is the largest number of helpers that could be useful to the caller. It is clamped to the task
/// pool's worker count here, so callers do not need to. Without helpers, only `callerWork()` is called.
///
/// Calls `callerWork()` on the calling thread, and `helperWork()` in every helper task that starts before
/// `callerWork()` returned. Both must return once there is no more work they can claim. Returns once
/// `callerWork()` returned and every helper that called `helperWork()` has returned. Helper tasks that start later
/// return without calling `helperWork()`, so the caller never depends on queued helper tasks being run.
///
/// This never waits on the task pool. A task pool's wait functions may execute unrelated queued tasks while
/// waiting (e.g. nanothread or other work-stealing pools). slang-rhi holds internal locks across this call, so an
/// unrelated task that calls back into slang-rhi could deadlock on them. Instead, the calling thread only runs its
/// own work, then blocks until helpers that are already running their work have returned.
///
/// `helperWork` is copied into state shared with the helper tasks; it may reference the caller's stack, since it is
/// only called before this function returns. Neither function may throw.
template<typename CallerWork, typename HelperWork>
void runWorkSharing(ITaskPool* taskPool, uint32_t maxHelpers, CallerWork&& callerWork, HelperWork helperWork)
{
    uint32_t helperCount = maxHelpers > 0 ? std::min(maxHelpers, taskPool->getWorkerCount()) : 0;
    if (helperCount == 0)
    {
        callerWork();
        return;
    }

    struct State
    {
        std::mutex mutex;
        std::condition_variable helpersDone;
        /// Set once the caller's work returned. Helpers that start afterwards skip their work.
        bool closed = false;
        /// Number of helpers currently running `helperWork`.
        uint32_t activeHelpers = 0;
        HelperWork helperWork;

        explicit State(HelperWork&& work)
            : helperWork(std::move(work))
        {
        }
    };
    // Helper tasks may outlive this call, so they share ownership of the state.
    struct Payload
    {
        std::shared_ptr<State> state;
    };
    auto state = std::make_shared<State>(std::move(helperWork));

    for (uint32_t i = 0; i < helperCount; ++i)
    {
        auto* payload = new Payload{state};
        ITaskPool::TaskHandle handle = taskPool->submitTask(
            [](void* data)
            {
                State& s = *static_cast<Payload*>(data)->state;
                {
                    std::lock_guard<std::mutex> lock(s.mutex);
                    if (s.closed)
                        return;
                    s.activeHelpers++;
                }
                s.helperWork();
                {
                    std::lock_guard<std::mutex> lock(s.mutex);
                    if (--s.activeHelpers == 0 && s.closed)
                        s.helpersDone.notify_all();
                }
            },
            payload,
            [](void* data)
            {
                delete static_cast<Payload*>(data);
            },
            nullptr
        );
        if (!handle)
        {
            // Helpers are optional: the calling thread completes the work on its own.
            delete payload;
            break;
        }
        taskPool->releaseTask(handle);
    }

    callerWork();

    std::unique_lock<std::mutex> lock(state->mutex);
    state->closed = true;
    state->helpersDone.wait(
        lock,
        [&]
        {
            return state->activeHelpers == 0;
        }
    );
}

/// Call `func(i)` for every `i` in `[0, count)` and return when all calls completed.
/// The calling thread and up to `count - 1` helper tasks on `taskPool` claim indices in turn. If `parallel` is
/// false, or the task pool has no workers, the calls run on the calling thread in index order.
/// Never waits on the task pool (see runWorkSharing), so it is safe to call while holding locks and from within a
/// task callback. `func` must be thread-safe and must not throw.
template<typename Func>
void parallelFor(ITaskPool* taskPool, size_t count, Func&& func, bool parallel = true)
{
    if (!parallel || count <= 1)
    {
        for (size_t i = 0; i < count; ++i)
            func(i);
        return;
    }

    std::atomic<size_t> nextIndex{0};
    auto work = [&]()
    {
        for (size_t i; (i = nextIndex.fetch_add(1, std::memory_order_relaxed)) < count;)
            func(i);
    };
    runWorkSharing(taskPool, uint32_t(std::min<size_t>(count - 1, UINT32_MAX)), work, work);
}

} // namespace rhi
