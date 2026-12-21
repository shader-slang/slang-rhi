#pragma once

#include "d3d11-base.h"
#include "d3d11-constant-buffer-pool.h"
#include "d3d11-shader-object.h"

namespace rhi::d3d11 {

class CommandQueueImpl : public CommandQueue
{
public:
    ComPtr<ID3D11Query> m_waitQuery;

    // Submission tracking.
    // Commands are executed on the immediate context in submit(), but the GPU processes them asynchronously.
    // Completion is detected using an event query (the "marker"), which is issued lazily when completion
    // is queried and covers all submissions made before it was issued. Only one marker is pending at a time.
    // All of this uses the immediate context, so it is externally synchronized like the rest of the device.
    uint64_t m_lastFinishedID = 0;
    ComPtr<ID3D11Query> m_markerQuery;
    /// Last submission covered by the pending marker, 0 if no marker is pending.
    uint64_t m_markerID = 0;

    /// Poll the marker and advance m_lastFinishedID. Issues a marker if none is pending
    /// and there is unfinished work.
    Result updateLastFinishedID();

    CommandQueueImpl(Device* device, QueueType type);

    // ICommandQueue implementation
    virtual SLANG_NO_THROW Result SLANG_MCALL createCommandEncoder(
        const CommandEncoderDesc& desc,
        ICommandEncoder** outEncoder
    ) override;
    virtual SLANG_NO_THROW Result SLANG_MCALL submit(const SubmitDesc& desc, uint64_t* outSubmissionID) override;
    virtual SLANG_NO_THROW Result SLANG_MCALL getCompletedSubmissionID(uint64_t* outID) override;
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
