#pragma once

#include "vk-base.h"
#include "vk-descriptor-heap.h"
#include "vk-shader-object-layout.h"

#include <vector>

namespace rhi::vk {

/// The resource and sampler tables of one descriptor set, allocated in the descriptor heaps for
/// one bind (see docs/vulkan-descriptor-heap.md, D3).
struct DescriptorHeapTables
{
    const ShaderObjectLayoutImpl::DescriptorSetInfo* set = nullptr;
    /// Host address of the first slot of the resource table (null if the set has no resources).
    uint8_t* resources = nullptr;
    /// Host address of the first slot of the sampler table (null if the set has no samplers).
    uint8_t* samplers = nullptr;
    /// Base slot indices of the tables in their heaps.
    uint32_t resourceBase = 0;
    uint32_t samplerBase = 0;
};

/// Writes descriptors into descriptor heap tables, with the same interface as
/// `DescriptorSetWriter` so the binding traversal can use either.
///
/// Descriptors of resources are copied from the bytes cached on the resource (D6). Uniform buffer
/// descriptors for transient constant data are recorded and written with a single
/// `vkWriteResourceDescriptorsEXT` call in `flush()` (D5).
class DescriptorHeapWriter
{
public:
    using SetHandle = DescriptorHeapTables;

    void init(DeviceImpl* device, DescriptorHeapArena* resourceArena, DescriptorHeapArena* samplerArena);

    /// Allocate the tables for one descriptor set from the command buffer's arenas.
    Result allocateTables(const ShaderObjectLayoutImpl::DescriptorSetInfo& set, DescriptorHeapTables& outTables);

    void writeBuffer(
        const DescriptorHeapTables& tables,
        uint32_t binding,
        uint32_t arrayElement,
        VkDescriptorType type,
        BufferImpl* buffer,
        BufferRange range
    );

    void writeTexelBuffer(
        const DescriptorHeapTables& tables,
        uint32_t binding,
        uint32_t arrayElement,
        VkDescriptorType type,
        BufferImpl* buffer,
        Format format,
        BufferRange range
    );

    void writeTexture(
        const DescriptorHeapTables& tables,
        uint32_t binding,
        uint32_t arrayElement,
        VkDescriptorType type,
        TextureViewImpl* textureView
    );

    void writeTextureSampler(
        const DescriptorHeapTables& tables,
        uint32_t binding,
        uint32_t arrayElement,
        TextureViewImpl* textureView,
        SamplerImpl* sampler
    );

    void writeSampler(
        const DescriptorHeapTables& tables,
        uint32_t binding,
        uint32_t arrayElement,
        SamplerImpl* sampler
    );

    void writeAccelerationStructure(
        const DescriptorHeapTables& tables,
        uint32_t binding,
        uint32_t arrayElement,
        AccelerationStructureImpl* accelerationStructure
    );

    /// Write all recorded uniform buffer descriptors and clear them.
    Result flush();

    /// Discard all recorded writes without writing them.
    void reset();

private:
    uint8_t* getResourceSlot(const DescriptorHeapTables& tables, uint32_t binding, uint32_t arrayElement) const;
    uint8_t* getSamplerSlot(const DescriptorHeapTables& tables, uint32_t binding, uint32_t arrayElement) const;
    void copyResource(uint8_t* slot, const HeapDescriptor* descriptor, VkDescriptorType type);

    DeviceImpl* m_device = nullptr;
    DescriptorHeapManager* m_heapManager = nullptr;
    DescriptorHeapArena* m_resourceArena = nullptr;
    DescriptorHeapArena* m_samplerArena = nullptr;
    uint32_t m_resourceSlotSize = 0;
    uint32_t m_samplerSlotSize = 0;

    // Pending uniform buffer descriptor writes. The address range pointers in `m_infos` are
    // resolved in `flush()`, so the vectors can grow while writes are recorded.
    std::vector<VkResourceDescriptorInfoEXT> m_infos;
    std::vector<VkDeviceAddressRangeEXT> m_ranges;
    std::vector<VkHostAddressRangeEXT> m_destinations;
};

} // namespace rhi::vk
