#include "testing.h"

#include "core/task-pool.h"

#include <algorithm>
#include <atomic>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

using namespace rhi;

// Create a number of tasks and wait for each of them individually.
void testSimple(ITaskPool* pool)
{
    REQUIRE(pool != nullptr);

    static constexpr size_t N = 1000;
    static size_t result[N];
    static bool deleted[N];
    ITaskPool::TaskHandle tasks[N];

    ::memset(result, 0, sizeof(result));
    ::memset(deleted, 0, sizeof(deleted));

    for (size_t i = 0; i < N; ++i)
    {
        size_t* payload = new size_t{i};
        tasks[i] = pool->submitTask(
            [](void* payload)
            {
                size_t j = *static_cast<size_t*>(payload);
                result[j] = j;
            },
            payload,
            [](void* payload)
            {
                size_t j = *static_cast<size_t*>(payload);
                deleted[j] = true;
                delete static_cast<size_t*>(payload);
            }
        );
    }

    for (size_t i = 0; i < N; ++i)
    {
        CAPTURE(i);
        pool->waitAndReleaseTask(tasks[i]);
        CHECK(result[i] == (size_t)i);
        CHECK(deleted[i]);
    }
}

// Basic group lifecycle: create, submit tasks, wait, release.
void testGroupBasic(ITaskPool* pool)
{
    REQUIRE(pool != nullptr);

    static constexpr size_t N = 100;
    static std::atomic<size_t> counter;
    static std::atomic<size_t> deleted;
    counter = 0;
    deleted = 0;

    auto group = pool->createTaskGroup();

    for (size_t i = 0; i < N; ++i)
    {
        ITaskPool::TaskHandle task = pool->submitTask(
            [](void*)
            {
                counter.fetch_add(1, std::memory_order_relaxed);
            },
            nullptr,
            [](void*)
            {
                deleted.fetch_add(1, std::memory_order_relaxed);
            },
            group
        );
        pool->releaseTask(task);
    }

    pool->waitAndReleaseTaskGroup(group);
    CHECK(counter.load() == N);
    CHECK(deleted.load() == N);
}

// Sub-tasks spawned from callbacks are tracked by the group.
void testGroupSubTasks(ITaskPool* pool)
{
    REQUIRE(pool != nullptr);

    static std::atomic<size_t> counter;
    counter = 0;

    struct SubTaskPayload
    {
        ITaskPool* pool;
        ITaskPool::TaskGroupHandle group;
        int depth;
    };

    auto group = pool->createTaskGroup();

    auto func = [](void* p)
    {
        SubTaskPayload* payload = static_cast<SubTaskPayload*>(p);
        counter.fetch_add(1, std::memory_order_relaxed);
        if (payload->depth > 0)
        {
            // Spawn two sub-tasks in the same group.
            for (int i = 0; i < 2; ++i)
            {
                SubTaskPayload* sub = new SubTaskPayload{payload->pool, payload->group, payload->depth - 1};
                ITaskPool::TaskHandle task = payload->pool->submitTask(
                    [](void* p2)
                    {
                        SubTaskPayload* sp = static_cast<SubTaskPayload*>(p2);
                        counter.fetch_add(1, std::memory_order_relaxed);
                        if (sp->depth > 0)
                        {
                            for (int j = 0; j < 2; ++j)
                            {
                                SubTaskPayload* sub2 = new SubTaskPayload{sp->pool, sp->group, sp->depth - 1};
                                ITaskPool::TaskHandle t = sp->pool->submitTask(
                                    [](void* p3)
                                    {
                                        SubTaskPayload* sp2 = static_cast<SubTaskPayload*>(p3);
                                        counter.fetch_add(1, std::memory_order_relaxed);
                                        SLANG_UNUSED(sp2);
                                    },
                                    sub2,
                                    [](void* p3)
                                    {
                                        delete static_cast<SubTaskPayload*>(p3);
                                    },
                                    sp->group
                                );
                                sp->pool->releaseTask(t);
                            }
                        }
                    },
                    sub,
                    [](void* p2)
                    {
                        delete static_cast<SubTaskPayload*>(p2);
                    },
                    payload->group
                );
                payload->pool->releaseTask(task);
            }
        }
    };

    SubTaskPayload* payload = new SubTaskPayload{pool, group, 2};
    ITaskPool::TaskHandle task = pool->submitTask(
        func,
        payload,
        [](void* p)
        {
            delete static_cast<SubTaskPayload*>(p);
        },
        group
    );
    pool->releaseTask(task);

    pool->waitAndReleaseTaskGroup(group);
    // 1 root (depth 2) + 2 children (depth 1) + 4 leaves (depth 0) = 7
    CHECK(counter.load() == 7);
}

// Empty group: wait immediately after create.
void testGroupEmpty(ITaskPool* pool)
{
    REQUIRE(pool != nullptr);

    auto group = pool->createTaskGroup();
    pool->waitAndReleaseTaskGroup(group);
}

void testTaskPool(ITaskPool* pool, int iterations)
{
    SUBCASE("simple")
    {
        for (int i = 0; i < iterations; ++i)
        {
            testSimple(pool);
        }
    }
    SUBCASE("group-basic")
    {
        for (int i = 0; i < iterations; ++i)
        {
            testGroupBasic(pool);
        }
    }
    SUBCASE("group-sub-tasks")
    {
        for (int i = 0; i < iterations; ++i)
        {
            testGroupSubTasks(pool);
        }
    }
    SUBCASE("group-empty")
    {
        for (int i = 0; i < iterations; ++i)
        {
            testGroupEmpty(pool);
        }
    }
}

TEST_CASE("task-pool-blocking")
{
    ComPtr<ITaskPool> pool(new BlockingTaskPool());
    testTaskPool(pool, 1);
}

TEST_CASE("task-pool-threaded")
{
    ComPtr<ITaskPool> pool(new ThreadedTaskPool());
    testTaskPool(pool, 10);
}

TEST_CASE("task-pool-threaded-single-worker")
{
    ComPtr<ITaskPool> pool(new ThreadedTaskPool(1));
    testTaskPool(pool, 1);
}

// A BlockingTaskPool runs tasks inline (0 workers); a ThreadedTaskPool reports its thread count.
TEST_CASE("task-pool-worker-count")
{
    CHECK_EQ(ComPtr<ITaskPool>(new BlockingTaskPool())->getWorkerCount(), 0u);
    CHECK_EQ(ComPtr<ITaskPool>(new ThreadedTaskPool(1))->getWorkerCount(), 1u);
    CHECK_EQ(ComPtr<ITaskPool>(new ThreadedTaskPool(3))->getWorkerCount(), 3u);
    uint32_t defaultWorkerCount = std::max(1u, std::thread::hardware_concurrency());
    CHECK_EQ(ComPtr<ITaskPool>(new ThreadedTaskPool())->getWorkerCount(), defaultWorkerCount);
}

// Work-stealing tests use a single worker thread so the waiting caller also
// participates in task execution.

void testExternalWaitStealsReadyTask(ITaskPool* pool)
{
    REQUIRE(pool != nullptr);

    std::atomic<bool> blockerStarted{false};
    std::atomic<bool> releaseBlocker{false};
    std::atomic<bool> targetExecuted{false};
    struct BlockerState
    {
        std::atomic<bool>* started;
        std::atomic<bool>* release;
    } blockerState{&blockerStarted, &releaseBlocker};

    auto blocker = pool->submitTask(
        [](void* data)
        {
            auto* state = static_cast<BlockerState*>(data);
            state->started->store(true, std::memory_order_release);
            while (!state->release->load(std::memory_order_acquire))
                std::this_thread::yield();
        },
        &blockerState,
        nullptr
    );

    while (!blockerStarted.load(std::memory_order_acquire))
        std::this_thread::yield();

    auto target = pool->submitTask(
        [](void* data)
        {
            static_cast<std::atomic<bool>*>(data)->store(true, std::memory_order_relaxed);
        },
        &targetExecuted,
        nullptr
    );

    // The only worker is blocked, so the waiting thread must execute the target here.
    pool->waitAndReleaseTask(target);
    CHECK(targetExecuted.load(std::memory_order_relaxed));

    releaseBlocker.store(true, std::memory_order_release);
    pool->waitAndReleaseTask(blocker);
}

// A task callback waits on another task that was submitted first.
// The earlier task can therefore make progress on another executor.
void testWorkStealingWaitTaskFromCallback(ITaskPool* pool)
{
    REQUIRE(pool != nullptr);

    std::atomic<int> result{0};

    // Task A: sets result to 1.
    auto taskA = pool->submitTask(
        [](void* p)
        {
            static_cast<std::atomic<int>*>(p)->store(1, std::memory_order_relaxed);
        },
        &result,
        nullptr
    );

    // Task B: waits on A from inside its callback, then sets result to 2.
    struct Payload
    {
        ITaskPool* pool;
        ITaskPool::TaskHandle taskA;
        std::atomic<int>* result;
    };
    Payload payload{pool, taskA, &result};

    auto taskB = pool->submitTask(
        [](void* p)
        {
            auto* ctx = static_cast<Payload*>(p);
            ctx->pool->waitAndReleaseTask(ctx->taskA);
            CHECK(ctx->result->load(std::memory_order_relaxed) == 1);
            ctx->result->store(2, std::memory_order_relaxed);
        },
        &payload,
        nullptr
    );

    pool->waitAndReleaseTask(taskB);
    CHECK(result.load() == 2);
}

// Nested wait chain: task C waits on B, B waits on A. Each waited-on task was
// submitted first and can therefore make progress on another executor.
void testWorkStealingNestedWait(ITaskPool* pool)
{
    REQUIRE(pool != nullptr);

    std::atomic<int> order{0};

    auto taskA = pool->submitTask(
        [](void* p)
        {
            static_cast<std::atomic<int>*>(p)->fetch_add(1, std::memory_order_relaxed);
        },
        &order,
        nullptr
    );

    struct WaitPayload
    {
        ITaskPool* pool;
        ITaskPool::TaskHandle dep;
        std::atomic<int>* order;
    };
    WaitPayload payloadB{pool, taskA, &order};

    auto taskB = pool->submitTask(
        [](void* p)
        {
            auto* ctx = static_cast<WaitPayload*>(p);
            ctx->pool->waitAndReleaseTask(ctx->dep);
            ctx->order->fetch_add(1, std::memory_order_relaxed);
        },
        &payloadB,
        nullptr
    );

    WaitPayload payloadC{pool, taskB, &order};

    auto taskC = pool->submitTask(
        [](void* p)
        {
            auto* ctx = static_cast<WaitPayload*>(p);
            ctx->pool->waitAndReleaseTask(ctx->dep);
            ctx->order->fetch_add(1, std::memory_order_relaxed);
        },
        &payloadC,
        nullptr
    );

    pool->waitAndReleaseTask(taskC);
    CHECK(order.load() == 3);
}

// A task callback waits on a group of sub-tasks it spawns.
// With 1 worker, the callback's thread must steal sub-tasks to make progress.
void testWorkStealingWaitGroupFromCallback(ITaskPool* pool)
{
    REQUIRE(pool != nullptr);

    std::atomic<int> sum{0};

    struct Payload
    {
        ITaskPool* pool;
        std::atomic<int>* sum;
    };
    Payload payload{pool, &sum};

    auto task = pool->submitTask(
        [](void* p)
        {
            auto* ctx = static_cast<Payload*>(p);
            auto group = ctx->pool->createTaskGroup();

            static constexpr int N = 10;
            ITaskPool::TaskHandle subtasks[N];
            for (int i = 0; i < N; ++i)
            {
                subtasks[i] = ctx->pool->submitTask(
                    [](void* p2)
                    {
                        static_cast<std::atomic<int>*>(p2)->fetch_add(1, std::memory_order_relaxed);
                    },
                    ctx->sum,
                    nullptr,
                    group
                );
            }

            ctx->pool->waitAndReleaseTaskGroup(group);

            for (int i = 0; i < N; ++i)
                ctx->pool->releaseTask(subtasks[i]);
        },
        &payload,
        nullptr
    );

    pool->waitAndReleaseTask(task);
    CHECK(sum.load() == 10);
}

struct NestedGroupState
{
    std::atomic<int> executed{0};
};

static thread_local NestedGroupState* tls_expectedNestedGroupState = nullptr;

struct NestedGroupTaskPayload
{
    ITaskPool* pool;
    ITaskPool::TaskGroupHandle group;
    NestedGroupState* state;
    std::atomic<int>* crossGroupExecutions;
    int depth;
};

void runNestedGroupTask(void* data)
{
    auto* payload = static_cast<NestedGroupTaskPayload*>(data);
    payload->state->executed.fetch_add(1, std::memory_order_relaxed);
    if (tls_expectedNestedGroupState && tls_expectedNestedGroupState != payload->state)
        payload->crossGroupExecutions->fetch_add(1, std::memory_order_relaxed);

    if (payload->depth == 0)
        return;

    for (int i = 0; i < 2; ++i)
    {
        auto* child = new NestedGroupTaskPayload{
            payload->pool,
            payload->group,
            payload->state,
            payload->crossGroupExecutions,
            payload->depth - 1,
        };
        auto task = payload->pool->submitTask(
            runNestedGroupTask,
            child,
            [](void* childData)
            {
                delete static_cast<NestedGroupTaskPayload*>(childData);
            },
            payload->group
        );
        payload->pool->releaseTask(task);
    }
}

// Saturate a single-worker pool with two callbacks that each wait on a
// dynamically growing task group. The thread waiting on a task becomes the
// second executor, so both executors are inside callbacks when the group work
// is queued. Nested group-specific stealing is required to make progress.
void testNestedGroupWaitWithSaturatedWorkers()
{
    ComPtr<ITaskPool> pool(new ThreadedTaskPool(1));
    std::atomic<int> parentsStarted{0};
    std::atomic<int> submissionTurn{1};
    std::atomic<int> crossGroupExecutions{0};
    NestedGroupState groupStates[2];

    struct ParentPayload
    {
        ITaskPool* pool;
        std::atomic<int>* parentsStarted;
        std::atomic<int>* submissionTurn;
        int index;
        NestedGroupState* groupState;
        NestedGroupState* firstGroupState;
        std::atomic<int>* crossGroupExecutions;
    };
    ParentPayload payloads[] = {
        {pool, &parentsStarted, &submissionTurn, 0, &groupStates[0], &groupStates[0], &crossGroupExecutions},
        {pool, &parentsStarted, &submissionTurn, 1, &groupStates[1], &groupStates[0], &crossGroupExecutions},
    };

    ITaskPool::TaskHandle parents[2];
    for (size_t i = 0; i < std::size(parents); ++i)
    {
        parents[i] = pool->submitTask(
            [](void* data)
            {
                auto* payload = static_cast<ParentPayload*>(data);
                payload->parentsStarted->fetch_add(1, std::memory_order_release);
                while (payload->parentsStarted->load(std::memory_order_acquire) != 2)
                    std::this_thread::yield();

                NestedGroupState* previousExpectedState = tls_expectedNestedGroupState;
                tls_expectedNestedGroupState = payload->groupState;

                auto group = payload->pool->createTaskGroup();
                // Queue group 1 first, then let group 0 enter its nested wait first. An
                // unfiltered nested wait will deterministically execute the wrong root task.
                while (payload->submissionTurn->load(std::memory_order_acquire) != payload->index)
                    std::this_thread::yield();
                auto* root = new NestedGroupTaskPayload{
                    payload->pool,
                    group,
                    payload->groupState,
                    payload->crossGroupExecutions,
                    4,
                };
                auto rootTask = payload->pool->submitTask(
                    runNestedGroupTask,
                    root,
                    [](void* rootData)
                    {
                        delete static_cast<NestedGroupTaskPayload*>(rootData);
                    },
                    group
                );
                payload->pool->releaseTask(rootTask);

                if (payload->index == 1)
                {
                    payload->submissionTurn->store(0, std::memory_order_release);
                    while (payload->firstGroupState->executed.load(std::memory_order_acquire) == 0)
                        std::this_thread::yield();
                }

                payload->pool->waitAndReleaseTaskGroup(group);
                tls_expectedNestedGroupState = previousExpectedState;
            },
            &payloads[i],
            nullptr
        );
    }

    for (auto parent : parents)
        pool->waitAndReleaseTask(parent);

    // Each group contains a complete binary tree with depth 4: 2^5 - 1 tasks.
    CHECK(groupStates[0].executed.load(std::memory_order_relaxed) == 31);
    CHECK(groupStates[1].executed.load(std::memory_order_relaxed) == 31);
    CHECK(crossGroupExecutions.load(std::memory_order_relaxed) == 0);
}

TEST_CASE("task-pool-work-stealing")
{
    // Use a single worker thread so the waiting caller participates in execution.
    ComPtr<ITaskPool> pool(new ThreadedTaskPool(1));

    SUBCASE("external-wait-steals-ready-task")
    {
        testExternalWaitStealsReadyTask(pool);
    }

    SUBCASE("wait-task-from-callback")
    {
        for (int i = 0; i < 10000; ++i)
        {
            testWorkStealingWaitTaskFromCallback(pool);
        }
    }
    SUBCASE("nested-wait")
    {
        for (int i = 0; i < 10000; ++i)
        {
            testWorkStealingNestedWait(pool);
        }
    }
    SUBCASE("wait-group-from-callback")
    {
        for (int i = 0; i < 10000; ++i)
        {
            testWorkStealingWaitGroupFromCallback(pool);
        }
    }
}

TEST_CASE("task-pool-nested-group-wait-saturated-workers")
{
    testNestedGroupWaitWithSaturatedWorkers();
}

// ----------------------------------------------------------------------------
// Work sharing
// ----------------------------------------------------------------------------

/// A task pool whose waits execute any queued task, on any thread, like nanothread and other
/// work-stealing pools. slang-rhi must not rely on its group waits being restricted to the group.
class StealingTaskPool : public ITaskPool
{
public:
    explicit StealingTaskPool(uint32_t workerCount)
    {
        for (uint32_t i = 0; i < workerCount; ++i)
            m_workers.emplace_back(
                [this]
                {
                    while (true)
                    {
                        if (runOne())
                            continue;
                        if (m_stop.load(std::memory_order_acquire))
                            break;
                        std::this_thread::yield();
                    }
                }
            );
    }

    ~StealingTaskPool()
    {
        // Workers drain the queue before they exit.
        m_stop.store(true, std::memory_order_release);
        for (auto& worker : m_workers)
            worker.join();
    }

    // The pool is owned by the test and not reference counted.
    SLANG_NO_THROW SlangResult SLANG_MCALL queryInterface(const SlangUUID& uuid, void** outObject) override
    {
        if (uuid == ISlangUnknown::getTypeGuid() || uuid == ITaskPool::getTypeGuid())
        {
            *outObject = static_cast<ITaskPool*>(this);
            return SLANG_OK;
        }
        *outObject = nullptr;
        return SLANG_E_NO_INTERFACE;
    }
    SLANG_NO_THROW uint32_t SLANG_MCALL addRef() override { return 2; }
    SLANG_NO_THROW uint32_t SLANG_MCALL release() override { return 2; }

    SLANG_NO_THROW TaskHandle SLANG_MCALL submitTask(
        void (*func)(void*),
        void* payload,
        void (*payloadDeleter)(void*),
        TaskGroupHandle group
    ) override
    {
        // One reference for the queue and one for the returned handle.
        Task* task = new Task{func, payload, payloadDeleter};
        task->refs.store(2);
        if (group)
        {
            task->refs.fetch_add(1);
            Group* g = static_cast<Group*>(group);
            std::lock_guard<std::mutex> lock(g->mutex);
            g->tasks.push_back(task);
        }
        std::lock_guard<std::mutex> lock(m_mutex);
        m_queue.push_back(task);
        return task;
    }

    SLANG_NO_THROW void SLANG_MCALL releaseTask(TaskHandle task) override { unref(static_cast<Task*>(task)); }

    SLANG_NO_THROW void SLANG_MCALL waitAndReleaseTask(TaskHandle task) override
    {
        Task* t = static_cast<Task*>(task);
        // Execute any queued task while waiting.
        while (!t->done.load(std::memory_order_acquire))
        {
            if (!runOne())
                std::this_thread::yield();
        }
        unref(t);
    }

    SLANG_NO_THROW TaskGroupHandle SLANG_MCALL createTaskGroup() override { return new Group(); }

    SLANG_NO_THROW void SLANG_MCALL waitAndReleaseTaskGroup(TaskGroupHandle group) override
    {
        Group* g = static_cast<Group*>(group);
        std::vector<Task*> tasks;
        while (true)
        {
            {
                std::lock_guard<std::mutex> lock(g->mutex);
                if (g->tasks.empty())
                    break;
                tasks.swap(g->tasks);
            }
            for (Task* task : tasks)
                waitAndReleaseTask(task);
            tasks.clear();
        }
        delete g;
    }

    SLANG_NO_THROW uint32_t SLANG_MCALL getWorkerCount() override { return uint32_t(m_workers.size()); }

private:
    struct Task
    {
        void (*func)(void*);
        void* payload;
        void (*payloadDeleter)(void*);
        std::atomic<bool> done{false};
        std::atomic<int> refs{0};
    };

    struct Group
    {
        std::mutex mutex;
        std::vector<Task*> tasks;
    };

    static void unref(Task* task)
    {
        if (task->refs.fetch_sub(1, std::memory_order_acq_rel) == 1)
            delete task;
    }

    bool runOne()
    {
        Task* task = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_queue.empty())
                return false;
            task = m_queue.front();
            m_queue.pop_front();
        }
        task->func(task->payload);
        if (task->payloadDeleter)
            task->payloadDeleter(task->payload);
        task->done.store(true, std::memory_order_release);
        unref(task);
        return true;
    }

    std::mutex m_mutex;
    std::deque<Task*> m_queue;
    std::atomic<bool> m_stop{false};
    std::vector<std::thread> m_workers;
};

/// Submit a task that occupies one worker until `release` is set. Returns once the task started.
ITaskPool::TaskHandle submitBlocker(ITaskPool* pool, std::atomic<bool>& started, std::atomic<bool>& release)
{
    struct State
    {
        std::atomic<bool>* started;
        std::atomic<bool>* release;
    };
    ITaskPool::TaskHandle handle = pool->submitTask(
        [](void* data)
        {
            auto* state = static_cast<State*>(data);
            state->started->store(true, std::memory_order_release);
            while (!state->release->load(std::memory_order_acquire))
                std::this_thread::yield();
        },
        new State{&started, &release},
        [](void* data)
        {
            delete static_cast<State*>(data);
        },
        nullptr
    );
    while (!started.load(std::memory_order_acquire))
        std::this_thread::yield();
    return handle;
}

TEST_CASE("task-pool-work-sharing")
{
    auto setFlag = [](void* data)
    {
        static_cast<std::atomic<bool>*>(data)->store(true, std::memory_order_release);
    };

    SUBCASE("parallel-for-does-not-run-unrelated-tasks")
    {
        // The caller of parallelFor may hold locks, so it must not execute unrelated tasks, which a
        // work-stealing pool's own waits would do. With the only worker blocked, the caller runs every
        // item itself and returns without waiting for the queued helper tasks.
        StealingTaskPool pool(1);
        std::atomic<bool> blockerStarted{false};
        std::atomic<bool> releaseBlocker{false};
        ITaskPool::TaskHandle blocker = submitBlocker(&pool, blockerStarted, releaseBlocker);

        std::atomic<bool> unrelatedExecuted{false};
        ITaskPool::TaskHandle unrelated = pool.submitTask(setFlag, &unrelatedExecuted, nullptr, nullptr);

        std::thread::id caller = std::this_thread::get_id();
        std::atomic<int> sum{0};
        std::atomic<int> itemsOnOtherThreads{0};
        parallelFor(
            &pool,
            8,
            [&](size_t i)
            {
                sum.fetch_add(int(i));
                if (std::this_thread::get_id() != caller)
                    itemsOnOtherThreads.fetch_add(1);
            }
        );
        CHECK_EQ(sum.load(), 28);
        CHECK_EQ(itemsOnOtherThreads.load(), 0);
        CHECK_FALSE(unrelatedExecuted.load(std::memory_order_acquire));

        releaseBlocker.store(true, std::memory_order_release);
        pool.waitAndReleaseTask(blocker);
        pool.waitAndReleaseTask(unrelated);
        CHECK(unrelatedExecuted.load(std::memory_order_acquire));
    }

    SUBCASE("late-helpers-skip-work")
    {
        // Helpers that start after the caller's work returned do not call the helper work, which may
        // reference the caller's stack.
        std::atomic<int> helperCalls{0};
        bool callerCalled = false;
        {
            StealingTaskPool pool(1);
            std::atomic<bool> blockerStarted{false};
            std::atomic<bool> releaseBlocker{false};
            ITaskPool::TaskHandle blocker = submitBlocker(&pool, blockerStarted, releaseBlocker);

            runWorkSharing(
                &pool,
                2,
                [&]()
                {
                    callerCalled = true;
                },
                [&helperCalls]()
                {
                    helperCalls.fetch_add(1);
                }
            );

            releaseBlocker.store(true, std::memory_order_release);
            pool.waitAndReleaseTask(blocker);
            // The pool's destructor runs the queued helper tasks.
        }
        CHECK(callerCalled);
        CHECK_EQ(helperCalls.load(), 0);
    }

    SUBCASE("parallel-for-stress")
    {
        // Nested parallelFor calls with running helpers, on both the built-in and a stealing pool.
        ComPtr<ITaskPool> threadedPool(new ThreadedTaskPool(4));
        StealingTaskPool stealingPool(4);
        for (ITaskPool* pool : {static_cast<ITaskPool*>(threadedPool.get()), static_cast<ITaskPool*>(&stealingPool)})
        {
            for (int iteration = 0; iteration < 200; ++iteration)
            {
                std::atomic<int> count{0};
                parallelFor(
                    pool,
                    16,
                    [&](size_t)
                    {
                        parallelFor(
                            pool,
                            16,
                            [&](size_t)
                            {
                                count.fetch_add(1, std::memory_order_relaxed);
                            }
                        );
                    }
                );
                CHECK_EQ(count.load(), 256);
            }
        }
    }
}
