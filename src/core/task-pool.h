#pragma once

#include "common.h"

#include <type_traits>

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

/// Call `func(i)` for every `i` in `[0, count)` using the given task pool and return when all calls completed.
/// The calling thread participates in the work while waiting. Uses a task group, so it is also safe to call from
/// within a task callback. `func` must be thread-safe and must not throw.
/// Runs serially on the calling thread, in index order, when `count <= 1` or the task pool has no workers.
template<typename Func>
void parallelFor(ITaskPool* taskPool, size_t count, Func&& func)
{
    if (count == 0)
        return;
    if (count == 1 || taskPool->getWorkerCount() == 0)
    {
        for (size_t i = 0; i < count; ++i)
            func(i);
        return;
    }

    using FuncType = std::remove_reference_t<Func>;
    struct Payload
    {
        FuncType* func;
        size_t index;
    };

    ITaskPool::TaskGroupHandle group = taskPool->createTaskGroup();
    for (size_t i = 0; i < count; ++i)
    {
        auto* payload = new Payload{&func, i};
        ITaskPool::TaskHandle handle = taskPool->submitTask(
            [](void* data)
            {
                auto* p = static_cast<Payload*>(data);
                (*p->func)(p->index);
            },
            payload,
            [](void* data)
            {
                delete static_cast<Payload*>(data);
            },
            group
        );
        SLANG_RHI_ASSERT(handle);
        if (handle)
        {
            taskPool->releaseTask(handle);
        }
        else
        {
            func(i);
            delete payload;
        }
    }
    taskPool->waitAndReleaseTaskGroup(group);
}

} // namespace rhi
