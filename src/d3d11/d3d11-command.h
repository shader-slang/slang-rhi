#pragma once

#include "d3d11-base.h"
#include "d3d11-constant-buffer-pool.h"
#include "d3d11-shader-object.h"

#include <atomic>
#include <deque>
#include <mutex>
#include <vector>

namespace rhi::d3d11 {

class CommandQueueImpl : public CommandQueue
{
public:
    ComPtr<ID3D11Query> m_waitQuery;

    // Submission tracking.
    // Commands are executed on the immediate context in submit(), but the GPU processes them asynchronously.
    // Completion is detected using event queries ("markers"), which are created lazily when completion
    // is queried. A marker covers all submissions made before it was issued.
    struct SubmissionMarker
    {
        uint64_t submissionID;
        ComPtr<ID3D11Query> query;
    };
    /// Guards use of the immediate context in submit() and the submission tracking state.
    std::mutex m_mutex;
    std::atomic<uint64_t> m_lastSubmittedID{0};
    std::atomic<uint64_t> m_lastFinishedID{0};
    std::deque<SubmissionMarker> m_submissionMarkers;
    std::vector<ComPtr<ID3D11Query>> m_markerQueryPool;

    /// Poll markers and advance m_lastFinishedID. If there is unfinished work not covered by a marker,
    /// a new marker is issued. Caller must hold m_mutex.
    Result updateLastFinishedID();

    CommandQueueImpl(Device* device, QueueType type);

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
    virtual SLANG_NO_THROW Result SLANG_MCALL getTimestampCalibration(TimestampCalibration* outCalibration) override;
};

class CommandEncoderImpl : public CommandEncoder
{
public:
    RefPtr<CommandBufferImpl> m_commandBuffer;

    CommandEncoderImpl(Device* device, const CommandEncoderDesc& desc);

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
    ConstantBufferPool m_constantBufferPool;
    BindingCache m_bindingCache;
    ComPtr<ID3D11Query> m_disjointQuery;

    CommandBufferImpl(Device* device);

    virtual Result reset() override;

    // ICommandBuffer implementation
    virtual SLANG_NO_THROW Result SLANG_MCALL getNativeHandle(NativeHandle* outHandle) override;
};

} // namespace rhi::d3d11
