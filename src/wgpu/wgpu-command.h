#pragma once

#include "wgpu-base.h"
#include "wgpu-shader-object.h"
#include "wgpu-constant-buffer-pool.h"

#include <atomic>
#include <deque>
#include <memory>
#include <mutex>

namespace rhi::wgpu {

class CommandQueueImpl : public CommandQueue
{
public:
    WGPUQueue m_queue = nullptr;

    // Submission tracking.
    // WebGPU only reports when all work submitted so far is done (wgpuQueueOnSubmittedWorkDone).
    // Such a future ("marker") is requested lazily when completion is queried, and covers all
    // submissions made before it was requested.
    struct SubmissionMarker
    {
        uint64_t submissionID;
        WGPUFuture future;
        /// Work-done status reported for the future, written by its callback.
        std::shared_ptr<WGPUQueueWorkDoneStatus> status;
    };
    /// Guards use of the WebGPU queue (Dawn devices are not thread-safe) and the submission tracking state.
    std::mutex m_mutex;
    std::atomic<uint64_t> m_lastSubmittedID{0};
    std::atomic<uint64_t> m_lastFinishedID{0};
    std::deque<SubmissionMarker> m_submissionMarkers;

    /// Poll markers and advance m_lastFinishedID. If there is unfinished work not covered by a marker,
    /// a new marker is requested. Waits up to `timeoutNS` for the oldest marker to complete.
    /// Fails if a marker reports that the work was not done. Caller must hold m_mutex.
    Result updateLastFinishedID(uint64_t timeoutNS = 0);

    CommandQueueImpl(Device* device, QueueType type);
    ~CommandQueueImpl();

    // ICommandQueue implementation
    virtual SLANG_NO_THROW Result SLANG_MCALL createCommandEncoder(
        const CommandEncoderDesc& desc,
        ICommandEncoder** outEncoder
    ) override;
    virtual SLANG_NO_THROW Result SLANG_MCALL submit(const SubmitDesc& desc, uint64_t* outSubmissionId) override;
    virtual SLANG_NO_THROW Result SLANG_MCALL getCompletedSubmissionId(uint64_t* outId) override;
    virtual SLANG_NO_THROW Result SLANG_MCALL waitForSubmission(uint64_t id, uint64_t timeout) override;
    virtual SLANG_NO_THROW Result SLANG_MCALL waitOnHost() override;
    virtual SLANG_NO_THROW Result SLANG_MCALL getNativeHandle(NativeHandle* outHandle) override;
};

class CommandEncoderImpl : public CommandEncoder
{
public:
    CommandQueueImpl* m_queue;
    RefPtr<CommandBufferImpl> m_commandBuffer;

    CommandEncoderImpl(Device* device, CommandQueueImpl* queue, const CommandEncoderDesc& desc);
    ~CommandEncoderImpl();

    Result init();

    virtual Result getBindingData(RootShaderObject* rootObject, BindingData*& outBindingData) override;

    // ICommandEncoder implementation
    virtual SLANG_NO_THROW Result SLANG_MCALL finish(
        const CommandBufferDesc& desc,
        ICommandBuffer** outCommandBuffer
    ) override;
    virtual SLANG_NO_THROW Result SLANG_MCALL getNativeHandle(NativeHandle* outHandle) override;
};

class CommandBufferImpl : public CommandBuffer
{
public:
    CommandQueueImpl* m_queue;
    WGPUCommandBuffer m_commandBuffer = nullptr;
    ConstantBufferPool m_constantBufferPool;
    BindingCache m_bindingCache;

    CommandBufferImpl(Device* device, CommandQueueImpl* queue);
    ~CommandBufferImpl();

    virtual Result reset() override;

    // ICommandBuffer implementation
    virtual SLANG_NO_THROW Result SLANG_MCALL getNativeHandle(NativeHandle* outHandle) override;
};

} // namespace rhi::wgpu
