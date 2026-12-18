#include "wgpu-fence.h"
#include "wgpu-device.h"
#include "wgpu-utils.h"

#include <algorithm>
#include <chrono>
#include <thread>

namespace {
// Slice for blocking waits when any one of several fences may finish first.
constexpr uint64_t kWaitAnySliceNs = 1000000;
} // namespace

namespace rhi::wgpu {

FenceImpl::FenceImpl(Device* device, const FenceDesc& desc)
    : Fence(device, desc)
{
}

FenceImpl::~FenceImpl() {}

void FenceImpl::addPendingSignal(WGPUFuture future, uint64_t value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    // Drop the signals that have already completed first, so that a fence signaled every frame but never
    // queried (e.g. the app only uses waitOnHost) keeps at most the signals still in flight, and Dawn can
    // release their futures. Keeping every signal (rather than only the newest) lets getCurrentValue and
    // waitForFences see each value as soon as its own work is done, and every future gets waited on.
    updateLocked();
    m_pendingSignals.push_back({future, value});
}

void FenceImpl::updateLocked()
{
    if (m_pendingSignals.empty())
        return;
    DeviceImpl* device = getDevice<DeviceImpl>();
    // The queue executes in order, so signals complete in submission order.
    size_t doneCount = 0;
    // TODO: this polls with wgpuInstanceWaitAny and a zero timeout while m_mutex is held. That is fine on
    // native Dawn, but on WASM (JSPI) a zero-timeout poll may never see the work finish unless the browser
    // event loop gets to run, so a getCurrentValue() spin loop could stall. Unverified on WASM.
    for (const PendingSignal& signal : m_pendingSignals)
    {
        if (wait(device->m_ctx, signal.future, 0) != WGPUWaitStatus_Success)
            break;
        // Like the other backends, a signal never moves the value backwards.
        if (signal.value > m_currentValue)
            m_currentValue = signal.value;
        doneCount++;
    }
    m_pendingSignals.erase(m_pendingSignals.begin(), m_pendingSignals.begin() + doneCount);
}

bool FenceImpl::findPendingSignal(uint64_t value, WGPUFuture& outFuture)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const PendingSignal& signal : m_pendingSignals)
    {
        if (signal.value >= value)
        {
            outFuture = signal.future;
            return true;
        }
    }
    return false;
}

Result FenceImpl::getCurrentValue(uint64_t* outValue)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    updateLocked();
    *outValue = m_currentValue;
    return SLANG_OK;
}

Result FenceImpl::setCurrentValue(uint64_t value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_currentValue = value;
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
    fence->m_currentValue = desc.initialValue;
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

    // Wait for all fences to be signaled.
    size_t waitCount = waitFences.size();
    uint64_t startTime = getMonotonicTimeNs();
    uint64_t endTime = timeout > UINT64_MAX - startTime ? UINT64_MAX : startTime + timeout;
    uint64_t currentTime = startTime;
    while (currentTime <= endTime || timeout == kTimeoutInfinite)
    {
        for (uint32_t i = 0; i < fenceCount; ++i)
        {
            FenceImpl* fence = waitFences[i];
            if (!fence)
            {
                // Already signaled.
                continue;
            }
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

        // Block on the GPU work behind an unsignaled fence instead of spinning. A wait-any blocks in
        // short slices so that the other fences are polled too. If no submitted signal reaches the
        // value, only a host setCurrentValue can, so poll with a short sleep.
        currentTime = getMonotonicTimeNs();
        uint64_t remaining =
            timeout == kTimeoutInfinite ? UINT64_MAX : (endTime > currentTime ? endTime - currentTime : 0);
        uint64_t slice = waitForAll ? remaining : std::min<uint64_t>(remaining, kWaitAnySliceNs);
        bool blocked = false;
        for (uint32_t i = 0; i < fenceCount && !blocked; ++i)
        {
            WGPUFuture future;
            if (waitFences[i] && waitFences[i]->findPendingSignal(fenceValues[i], future))
            {
                WGPUWaitStatus status = wait(m_ctx, future, slice);
                if (status != WGPUWaitStatus_Success && status != WGPUWaitStatus_TimedOut)
                    return SLANG_FAIL;
                blocked = true;
            }
        }
        if (!blocked)
        {
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
        currentTime = getMonotonicTimeNs();
    }

    return SLANG_E_TIME_OUT;
}

} // namespace rhi::wgpu
