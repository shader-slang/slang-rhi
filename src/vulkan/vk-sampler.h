#pragma once

#include "vk-base.h"
#include "vk-descriptor-heap.h"

namespace rhi::vk {

/// The Vulkan create info for a sampler, including its pNext chain.
/// The chain points into this object, so it cannot be copied.
struct SamplerCreateInfo
{
    VkSamplerCreateInfo info = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    VkSamplerCustomBorderColorCreateInfoEXT customBorderColor = {
        VK_STRUCTURE_TYPE_SAMPLER_CUSTOM_BORDER_COLOR_CREATE_INFO_EXT
    };
    VkSamplerReductionModeCreateInfo reduction = {VK_STRUCTURE_TYPE_SAMPLER_REDUCTION_MODE_CREATE_INFO};
    /// True if `customBorderColor` is part of the chain.
    bool hasCustomBorderColor = false;

    SamplerCreateInfo(const VulkanApi& api, const SamplerDesc& desc);
    SamplerCreateInfo(const SamplerCreateInfo&) = delete;
    SamplerCreateInfo& operator=(const SamplerCreateInfo&) = delete;
};

class SamplerImpl : public Sampler
{
public:
    SamplerImpl(Device* device, const SamplerDesc& desc);
    ~SamplerImpl();

    virtual void deleteThis() override;

    // IResource implementation
    virtual SLANG_NO_THROW Result SLANG_MCALL getNativeHandle(NativeHandle* outHandle) override;

    // ISampler implementation
    virtual SLANG_NO_THROW Result SLANG_MCALL getDescriptorHandle(DescriptorHandle* outHandle) override;

    /// Descriptor heap mode: the descriptor bytes for binding this sampler. Cached on first use.
    /// Returns null if the device does not use descriptor heaps.
    const HeapDescriptor* getHeapDescriptor();

public:
    VkSampler m_sampler;
    DescriptorHandle m_descriptorHandle;
    HeapDescriptor m_heapDescriptor;
    bool m_hasHeapDescriptor = false;
    /// Custom border color registered for the heap descriptor (vkRegisterCustomBorderColorEXT).
    bool m_hasRegisteredBorderColor = false;
    uint32_t m_registeredBorderColorIndex = 0;
};

} // namespace rhi::vk
