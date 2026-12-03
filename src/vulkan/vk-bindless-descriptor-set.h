#pragma once

#include "vk-base.h"
#include "vk-descriptor-heap.h"

#include <vector>

namespace rhi::vk {

class BindlessDescriptorSet : public RefObject
{
public:
    BindlessDescriptorSet(DeviceImpl* device, const BindlessDesc& desc);
    ~BindlessDescriptorSet();

    Result initialize();

    Result allocBufferHandle(
        IBuffer* buffer,
        DescriptorHandleAccess access,
        Format format,
        BufferRange range,
        DescriptorHandle* outHandle
    );
    Result allocTextureHandle(ITextureView* textureView, DescriptorHandleAccess access, DescriptorHandle* outHandle);
    Result allocSamplerHandle(ISampler* sampler, DescriptorHandle* outHandle);
    Result allocCombinedTextureSamplerHandle(ITextureView* textureView, ISampler* sampler, DescriptorHandle* outHandle);
    Result allocAccelerationStructureHandle(IAccelerationStructure* accelerationStructure, DescriptorHandle* outHandle);
    Result freeHandle(const DescriptorHandle& handle);

    /// True if the bindless descriptors are also kept in the descriptor heaps.
    bool hasHeapRegions() const { return m_heapResources.isValid() || m_heapSamplers.isValid(); }

    /// Append the mappings of the bindless descriptor set `set` onto the heap regions, for
    /// programs that bind through descriptor heaps (see docs/vulkan-descriptor-heap.md, D7).
    void addHeapMappings(uint32_t set, std::vector<VkDescriptorSetAndBindingMappingEXT>& outMappings) const;

public:
    DeviceImpl* m_device;
    BindlessDesc m_desc;

    VkDescriptorPool m_descriptorPool = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_descriptorSetLayout = VK_NULL_HANDLE;
    VkDescriptorSet m_descriptorSet = VK_NULL_HANDLE;

    uint32_t m_firstTextureHandle;
    uint32_t m_firstAccelerationStructureHandle;

    struct SlotAllocator
    {
        uint32_t capacity = 0;
        uint32_t count = 0;
        std::vector<uint32_t> freeSlots;

        Result allocate(uint32_t* outSlot)
        {
            if (!freeSlots.empty())
            {
                *outSlot = freeSlots.back();
                freeSlots.pop_back();
                return SLANG_OK;
            }
            if (count < capacity)
            {
                *outSlot = count++;
                return SLANG_OK;
            }
            return SLANG_E_OUT_OF_MEMORY;
        }

        Result free(uint32_t slot)
        {
            if (slot >= capacity)
            {
                return SLANG_E_INVALID_ARG;
            }
            freeSlots.push_back(slot);
            return SLANG_OK;
        }
    };

    SlotAllocator m_bufferAllocator;
    SlotAllocator m_textureAllocator;
    SlotAllocator m_samplerAllocator;
    SlotAllocator m_combinedTextureSamplerAllocator;
    SlotAllocator m_accelerationStructureAllocator;

    // Descriptor heap regions (only on devices with descriptor heaps). Each binding of the
    // bindless set has a persistent region, indexed like the binding's array, so a handle
    // addresses the same descriptor with descriptor sets and with heaps (D7, step A).
    // Descriptors are written to both the descriptor set and the regions, because programs
    // that cannot bind through heaps yet still use the descriptor set.
    DescriptorHeap::Allocation m_heapResources;         // binding 2, resource heap
    DescriptorHeap::Allocation m_heapCombinedResources; // binding 1 (images), resource heap
    DescriptorHeap::Allocation m_heapCombinedSamplers;  // binding 1 (samplers), sampler heap
    DescriptorHeap::Allocation m_heapSamplers;          // binding 0, sampler heap

private:
    Result initHeapRegions();
    void writeHeapResource(const DescriptorHeap::Allocation& region, uint32_t index, const HeapDescriptor* descriptor);
    void writeHeapSampler(const DescriptorHeap::Allocation& region, uint32_t index, const HeapDescriptor* descriptor);
};

} // namespace rhi::vk
