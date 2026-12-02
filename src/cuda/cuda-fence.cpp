#include "cuda-fence.h"
#include "cuda-command.h"
#include "cuda-device.h"
#include "cuda-utils.h"

#include <thread>
#include <chrono>

namespace rhi::cuda {

FenceImpl::FenceImpl(Device* device, const FenceDesc& desc)
    : Fence(device, desc)
{
}

FenceImpl::~FenceImpl() {}

void FenceImpl::addPendingSignal(uint64_t submitID, uint64_t value, uint64_t lastFinishedID)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    // Retire finished signals first, so the list stays short even if the fence is never queried.
    retirePendingSignals(lastFinishedID);
    if (submitID <= lastFinishedID)
    {
        if (value > m_completedValue)
            m_completedValue = value;
        return;
    }
    // Signals are added in submission order. Merge signals of the same submission.
    if (!m_pendingSignals.empty() && m_pendingSignals.back().submitID == submitID)
    {
        if (value > m_pendingSignals.back().value)
            m_pendingSignals.back().value = value;
        return;
    }
    m_pendingSignals.push_back({submitID, value});
}

uint64_t FenceImpl::getSignaledValue()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    uint64_t value = getValueLocked();
    for (const PendingSignal& signal : m_pendingSignals)
    {
        if (signal.value > value)
            value = signal.value;
    }
    return value;
}

bool FenceImpl::getSubmitIDForValue(uint64_t value, uint64_t* outSubmitID)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const PendingSignal& signal : m_pendingSignals)
    {
        if (signal.value >= value)
        {
            *outSubmitID = signal.submitID;
            return true;
        }
    }
    return false;
}

void FenceImpl::retirePendingSignals(uint64_t lastFinishedID)
{
    while (!m_pendingSignals.empty() && m_pendingSignals.front().submitID <= lastFinishedID)
    {
        if (m_pendingSignals.front().value > m_completedValue)
            m_completedValue = m_pendingSignals.front().value;
        m_pendingSignals.pop_front();
    }
}

Result FenceImpl::getCurrentValue(uint64_t* outValue)
{
    uint64_t submitID;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_pendingSignals.empty())
        {
            *outValue = getValueLocked();
            return SLANG_OK;
        }
        submitID = m_pendingSignals.back().submitID;
    }

    // Resolve pending signals against the queue. The fence lock is not held here,
    // the queue takes its own lock (lock order is queue, then fence).
    uint64_t lastFinishedID = ~uint64_t(0);
    CommandQueueImpl* queue = getDevice<DeviceImpl>()->m_queue.get();
    if (queue)
    {
        SLANG_RETURN_ON_FAIL(queue->trackSubmission(submitID));
        lastFinishedID = queue->m_lastFinishedID;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    retirePendingSignals(lastFinishedID);
    *outValue = getValueLocked();
    return SLANG_OK;
}

Result FenceImpl::setCurrentValue(uint64_t value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_hostValue = value;
    return SLANG_OK;
}

Result FenceImpl::getNativeHandle(NativeHandle* outHandle)
{
    return SLANG_E_NOT_AVAILABLE;
}

Result FenceImpl::getSharedHandle(NativeHandle* outHandle)
{
    return SLANG_E_NOT_AVAILABLE;
}

Result DeviceImpl::createFence(const FenceDesc& desc, IFence** outFence)
{
    RefPtr<FenceImpl> fence = new FenceImpl(this, desc);
    fence->m_hostValue = desc.initialValue;
    returnComPtr(outFence, fence);
    return SLANG_OK;
}

Result DeviceImpl::waitForFences(
    uint32_t fenceCount,
    IFence** fences,
    const uint64_t* fenceValues,
    bool waitForAll,
    uint64_t timeout
)
{
    // List of fences we still wait on.
    short_vector<FenceImpl*> waitFences;
    waitFences.resize(fenceCount);
    for (uint32_t i = 0; i < fenceCount; ++i)
    {
        waitFences[i] = checked_cast<FenceImpl*>(fences[i]);
    }

    // Blocking on a single CUDA event is only possible if all fences have to be reached.
    bool canBlock = timeout == kTimeoutInfinite && (waitForAll || fenceCount == 1) && m_queue;

    uint32_t waitCount = fenceCount;
    auto startTime = std::chrono::high_resolution_clock::now();
    auto endTime = startTime + std::chrono::nanoseconds(timeout);
    while (true)
    {
        for (uint32_t i = 0; i < fenceCount; ++i)
        {
            FenceImpl* fence = waitFences[i];
            if (!fence)
                continue;
            uint64_t value;
            SLANG_RETURN_ON_FAIL(fence->getCurrentValue(&value));
            if (value >= fenceValues[i])
            {
                waitFences[i] = nullptr;
                waitCount--;
            }
        }

        // Return immediately if wait condition is already met.
        if (waitCount == 0 || (!waitForAll && waitCount < fenceCount))
        {
            return SLANG_OK;
        }

        if (timeout != kTimeoutInfinite && std::chrono::high_resolution_clock::now() >= endTime)
        {
            return SLANG_E_TIME_OUT;
        }

        // Block on the event that covers the submission signaling the first unreached fence.
        // If the value can only be reached by a host signal, fall back to polling.
        if (canBlock)
        {
            for (uint32_t i = 0; i < fenceCount; ++i)
            {
                FenceImpl* fence = waitFences[i];
                if (!fence)
                    continue;
                uint64_t submitID;
                if (fence->getSubmitIDForValue(fenceValues[i], &submitID))
                {
                    SLANG_CUDA_CTX_SCOPE(this);
                    CUevent event = nullptr;
                    SLANG_RETURN_ON_FAIL(m_queue->trackSubmission(submitID, &event));
                    if (event)
                    {
                        // The event is never destroyed while the queue is alive. If it got reused
                        // in the meantime, this waits for later work, which is safe.
                        SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuEventSynchronize(event), this);
                    }
                    break;
                }
            }
        }

        std::this_thread::yield();
    }
}

} // namespace rhi::cuda
