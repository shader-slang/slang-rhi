#pragma once

#include "vk-base.h"

#include <vector>

namespace rhi::vk {

/// Records descriptor set writes and submits them with a single `vkUpdateDescriptorSets` call.
///
/// The descriptor info for each write is stored by value next to the write. The info pointers
/// in `VkWriteDescriptorSet` are only resolved in `flush()`, so storage can grow while writes
/// are being recorded. The storage is kept between flushes to avoid reallocating it per bind.
class DescriptorSetWriter
{
public:
    using SetHandle = VkDescriptorSet;

    void init(DeviceImpl* device) { m_device = device; }

    void writeBuffer(
        VkDescriptorSet set,
        uint32_t binding,
        uint32_t arrayElement,
        VkDescriptorType type,
        BufferImpl* buffer,
        BufferRange range
    );

    void writeTexelBuffer(
        VkDescriptorSet set,
        uint32_t binding,
        uint32_t arrayElement,
        VkDescriptorType type,
        BufferImpl* buffer,
        Format format,
        BufferRange range
    );

    void writeTexture(
        VkDescriptorSet set,
        uint32_t binding,
        uint32_t arrayElement,
        VkDescriptorType type,
        TextureViewImpl* textureView
    );

    void writeTextureSampler(
        VkDescriptorSet set,
        uint32_t binding,
        uint32_t arrayElement,
        TextureViewImpl* textureView,
        SamplerImpl* sampler
    );

    void writeSampler(VkDescriptorSet set, uint32_t binding, uint32_t arrayElement, SamplerImpl* sampler);

    void writeAccelerationStructure(
        VkDescriptorSet set,
        uint32_t binding,
        uint32_t arrayElement,
        AccelerationStructureImpl* accelerationStructure
    );

    /// Submit all recorded writes and clear them.
    void flush();

    /// Discard all recorded writes without submitting them.
    void reset();

    size_t getPendingWriteCount() const { return m_writes.size(); }

private:
    /// Append the descriptor info for (set, binding, arrayElement) to `infos` and return it.
    /// If the previous write targets the preceding element of the same binding with the same
    /// type, it is extended instead of adding a new write, so array bindings become one write.
    template<typename T>
    T& addDescriptor(
        VkDescriptorSet set,
        uint32_t binding,
        uint32_t arrayElement,
        VkDescriptorType type,
        std::vector<T>& infos
    );

    DeviceImpl* m_device = nullptr;
    std::vector<VkWriteDescriptorSet> m_writes;
    /// For each write, the index of its first element in the info array for its type.
    std::vector<uint32_t> m_firstInfoIndex;
    // Descriptor infos per type. Elements of one write are contiguous.
    std::vector<VkDescriptorBufferInfo> m_bufferInfos;
    std::vector<VkDescriptorImageInfo> m_imageInfos;
    std::vector<VkBufferView> m_texelBufferViews;
    std::vector<VkAccelerationStructureKHR> m_accelerationStructures;
    /// Chained into acceleration structure writes; filled in `flush()`.
    std::vector<VkWriteDescriptorSetAccelerationStructureKHR> m_accelerationStructureWrites;
};

} // namespace rhi::vk
