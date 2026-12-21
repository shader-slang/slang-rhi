#pragma once

#include "wgpu-base.h"
#include "wgpu-shader-object.h"
#include "wgpu-constant-buffer-pool.h"

#include <memory>

namespace rhi::wgpu {

class CommandQueueImpl : public CommandQueue
{
public:
    WGPUQueue m_queue = nullptr;

    // Submission tracking.
    // WebGPU only reports when all work submitted so far is done (wgpuQueueOnSubmittedWorkDone).
    // Such a future (the "marker") is requested lazily when completion is queried, and covers all
    // submissions made before it was requested. Only one marker is pending at a time.
    // All of this uses the WebGPU queue and instance. Dawn devices are not thread-safe, so it is externally
    // synchronized like the rest of the device.
    uint64_t m_lastFinishedID = 0;
    WGPUFuture m_markerFuture = {};
    /// Work-done status reported for the marker, written by its callback.
    std::shared_ptr<WGPUQueueWorkDoneStatus> m_markerStatus;
    /// Last submission covered by the pending marker, 0 if no marker is pending.
    uint64_t m_markerID = 0;

    /// Wait up to `timeoutNS` for the marker and advance m_lastFinishedID. Requests a marker if none
    /// is pending and there is unfinished work. Fails if the marker reports that the work was not done.
    Result updateLastFinishedID(uint64_t timeoutNS = 0);

    CommandQueueImpl(Device* device, QueueType type);
    ~CommandQueueImpl();

    // ICommandQueue implementation
    virtual SLANG_NO_THROW Result SLANG_MCALL createCommandEncoder(
        const CommandEncoderDesc& desc,
        ICommandEncoder** outEncoder
    ) override;
    virtual SLANG_NO_THROW Result SLANG_MCALL submit(const SubmitDesc& desc, uint64_t* outSubmissionID) override;
    virtual SLANG_NO_THROW Result SLANG_MCALL getCompletedSubmissionID(uint64_t* outID) override;
    virtual Result waitForSubmissionImpl(uint64_t id, uint64_t timeout) override;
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
