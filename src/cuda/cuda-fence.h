#pragma once

#include "cuda-base.h"

#include <deque>
#include <mutex>

namespace rhi::cuda {

/// CUDA fence.
///
/// CUDA has no native timeline fence, so fence values signaled by the queue are tracked on the host.
/// A queue signal does not update the fence value directly. Instead, it adds a pending signal that
/// records the submission ID the signal belongs to. The pending signal completes once the queue
/// has finished that submission (see CommandQueueImpl::trackSubmission), which is resolved lazily
/// when the fence value is queried or waited on.
///
/// The reported value is the maximum of the value set on the host and the largest completed signal.
class FenceImpl : public Fence
{
public:
    struct PendingSignal
    {
        uint64_t submitID;
        uint64_t value;
    };

    std::mutex m_mutex;
    /// Value set on the host (initial value or setCurrentValue).
    uint64_t m_hostValue = 0;
    /// Largest value of completed queue signals.
    uint64_t m_completedValue = 0;
    /// Queue signals that have not been observed to complete, ordered by submission ID.
    std::deque<PendingSignal> m_pendingSignals;

    FenceImpl(Device* device, const FenceDesc& desc);
    ~FenceImpl();

    /// Add a signal that completes once the queue finished the given submission.
    /// Called by the queue while holding the queue lock (lock order: queue, then fence).
    void addPendingSignal(uint64_t submitID, uint64_t value, uint64_t lastFinishedID);

    /// Returns the value the fence will reach once all submitted work has finished.
    /// Used to validate queue waits, which are ordered after the signal on the same queue.
    uint64_t getSignaledValue();

    /// Returns the submission ID that has to finish for the fence to reach the given value.
    /// Returns false if no pending signal reaches the value.
    bool getSubmitIDForValue(uint64_t value, uint64_t* outSubmitID);

    // IFence implementation
    virtual SLANG_NO_THROW Result SLANG_MCALL getCurrentValue(uint64_t* outValue) override;
    virtual SLANG_NO_THROW Result SLANG_MCALL setCurrentValue(uint64_t value) override;
    virtual SLANG_NO_THROW Result SLANG_MCALL getNativeHandle(NativeHandle* outHandle) override;
    virtual SLANG_NO_THROW Result SLANG_MCALL getSharedHandle(NativeHandle* outHandle) override;

private:
    /// Move pending signals that finished into m_completedValue. Caller must hold m_mutex.
    void retirePendingSignals(uint64_t lastFinishedID);
    uint64_t getValueLocked() const { return m_hostValue > m_completedValue ? m_hostValue : m_completedValue; }
};

} // namespace rhi::cuda
