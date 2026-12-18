#pragma once

#include "wgpu-base.h"

#include <mutex>
#include <vector>

namespace rhi::wgpu {

class FenceImpl : public Fence
{
public:
    /// A signal that was submitted to the queue but may not have finished on the GPU yet.
    /// The future completes when the work submitted before the signal is done.
    struct PendingSignal
    {
        WGPUFuture future;
        uint64_t value;
    };

    uint64_t m_currentValue;
    std::vector<PendingSignal> m_pendingSignals;
    std::mutex m_mutex;

    FenceImpl(Device* device, const FenceDesc& desc);
    ~FenceImpl();

    /// Record a signal of `value` that happens once `future` completes.
    /// Signals that have already completed are applied and dropped first, so the list stays bounded
    /// by the signals still in flight even if the fence is never queried.
    void addPendingSignal(WGPUFuture future, uint64_t value);

    /// Poll the pending signals without blocking and advance the current value.
    /// Caller must hold m_mutex.
    void updateLocked();

    /// True if the fence has reached `value` or a pending signal will reach it. Both are checked under one
    /// lock, so a signal that completes on another thread in between is not missed.
    bool isReachedOrPending(uint64_t value);

    /// Find the first pending signal that reaches `value`. Returns false if there is none.
    bool findPendingSignal(uint64_t value, WGPUFuture& outFuture);

    // IFence implementation
    virtual SLANG_NO_THROW Result SLANG_MCALL getCurrentValue(uint64_t* outValue) override;
    virtual SLANG_NO_THROW Result SLANG_MCALL setCurrentValue(uint64_t value) override;
    virtual SLANG_NO_THROW Result SLANG_MCALL getNativeHandle(NativeHandle* outHandle) override;
    virtual SLANG_NO_THROW Result SLANG_MCALL getSharedHandle(NativeHandle* outHandle) override;
};

} // namespace rhi::wgpu
