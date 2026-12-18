#pragma once

#include "metal-base.h"

#include <dispatch/dispatch.h>

namespace rhi::metal {

class FenceImpl : public Fence
{
public:
    NS::SharedPtr<MTL::SharedEvent> m_event;
    NS::SharedPtr<MTL::SharedEventListener> m_eventListener;

    FenceImpl(Device* device, const FenceDesc& desc);
    ~FenceImpl();

    Result init();

    /// Wait until the fence reaches `value` or `deadline` passes. Returns true if the value was reached.
    bool waitForFence(uint64_t value, dispatch_time_t deadline);

    virtual SLANG_NO_THROW Result SLANG_MCALL getCurrentValue(uint64_t* outValue) override;

    virtual SLANG_NO_THROW Result SLANG_MCALL setCurrentValue(uint64_t value) override;

    virtual SLANG_NO_THROW Result SLANG_MCALL getNativeHandle(NativeHandle* outHandle) override;

    virtual SLANG_NO_THROW Result SLANG_MCALL getSharedHandle(NativeHandle* outHandle) override;
};

} // namespace rhi::metal
