#include "metal-fence.h"
#include "metal-device.h"
#include "metal-utils.h"

#include <chrono>
#include <thread>

namespace rhi::metal {

namespace {
/// One reference to a dispatch semaphore, for capture by a block.
struct SemaphoreRef
{
    dispatch_semaphore_t semaphore;
    explicit SemaphoreRef(dispatch_semaphore_t semaphore_)
        : semaphore(semaphore_)
    {
        dispatch_retain(semaphore);
    }
    SemaphoreRef(const SemaphoreRef& other)
        : semaphore(other.semaphore)
    {
        dispatch_retain(semaphore);
    }
    SemaphoreRef& operator=(const SemaphoreRef&) = delete;
    ~SemaphoreRef() { dispatch_release(semaphore); }
};
} // namespace

FenceImpl::FenceImpl(Device* device, const FenceDesc& desc)
    : Fence(device, desc)
{
}

FenceImpl::~FenceImpl() {}

Result FenceImpl::init()
{
    m_event = NS::TransferPtr(getDevice<DeviceImpl>()->m_device->newSharedEvent());
    if (!m_event)
    {
        return SLANG_FAIL;
    }
    m_event->setSignaledValue(m_desc.initialValue);

    m_eventListener = NS::TransferPtr(MTL::SharedEventListener::alloc()->init());
    if (!m_eventListener)
    {
        return SLANG_FAIL;
    }

    return SLANG_OK;
}

bool FenceImpl::waitForFence(uint64_t value, dispatch_time_t deadline)
{
    // Early out if the fence is already signaled
    if (m_event->signaledValue() >= value)
    {
        return true;
    }

    // Create a semaphore to synchronize the notification
    dispatch_semaphore_t semaphore = dispatch_semaphore_create(0);

    // The block can fire after this call has timed out and released its reference, so it holds its own. The
    // reference is a captured C++ object: copying the block retains the semaphore and destroying the block releases
    // it, whether or not the notification ever fires.
    const SemaphoreRef semaphoreRef(semaphore);
    MTL::SharedEventNotificationBlock block = ^(MTL::SharedEvent* event, uint64_t eventValue) {
      dispatch_semaphore_signal(semaphoreRef.semaphore);
    };

    // Set up notification handler
    m_event->notifyListener(m_eventListener.get(), value, block);

    // Wait for the notification or the deadline
    intptr_t result = dispatch_semaphore_wait(semaphore, deadline);
    dispatch_release(semaphore);

    return result == 0;
}

Result FenceImpl::getCurrentValue(uint64_t* outValue)
{
    *outValue = m_event->signaledValue();
    return SLANG_OK;
}

Result FenceImpl::setCurrentValue(uint64_t value)
{
    m_event->setSignaledValue(value);
    return SLANG_OK;
}

Result FenceImpl::getNativeHandle(NativeHandle* outHandle)
{
    outHandle->type = NativeHandleType::MTLSharedEvent;
    outHandle->value = (uint64_t)m_event.get();
    return SLANG_OK;
}

Result FenceImpl::getSharedHandle(NativeHandle* outHandle)
{
    *outHandle = {};
    return SLANG_E_NOT_AVAILABLE;
}

Result DeviceImpl::createFence(const FenceDesc& desc, IFence** outFence)
{
    AUTORELEASEPOOL

    RefPtr<FenceImpl> fenceImpl = new FenceImpl(this, desc);
    SLANG_RETURN_ON_FAIL(fenceImpl->init());
    returnComPtr(outFence, fenceImpl);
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
    // Nothing to wait for, as on the other backends.
    if (fenceCount == 0)
        return SLANG_OK;

    // One deadline for the whole call, not one timeout per fence.
    bool infinite = (timeout & (1ull << 63)) != 0;
    dispatch_time_t deadline = infinite ? DISPATCH_TIME_FOREVER : dispatch_time(DISPATCH_TIME_NOW, (int64_t)timeout);

    if (waitForAll)
    {
        for (uint32_t i = 0; i < fenceCount; ++i)
        {
            FenceImpl* fenceImpl = checked_cast<FenceImpl*>(fences[i]);
            if (!fenceImpl->waitForFence(fenceValues[i], deadline))
                return SLANG_E_TIME_OUT;
        }
        return SLANG_OK;
    }

    // Wait for any: poll every fence in short slices until one is reached or the deadline passes.
    auto start = std::chrono::steady_clock::now();
    for (;;)
    {
        for (uint32_t i = 0; i < fenceCount; ++i)
        {
            FenceImpl* fenceImpl = checked_cast<FenceImpl*>(fences[i]);
            if (fenceImpl->m_event->signaledValue() >= fenceValues[i])
                return SLANG_OK;
        }
        auto elapsed = std::chrono::steady_clock::now() - start;
        if (!infinite && elapsed >= std::chrono::nanoseconds(timeout))
            return SLANG_E_TIME_OUT;
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
}

} // namespace rhi::metal
