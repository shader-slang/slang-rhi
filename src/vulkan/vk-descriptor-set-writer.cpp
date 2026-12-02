#include "vk-descriptor-set-writer.h"
#include "vk-device.h"
#include "vk-buffer.h"
#include "vk-texture.h"
#include "vk-sampler.h"
#include "vk-acceleration-structure.h"

namespace rhi::vk {

template<typename T>
T& DescriptorSetWriter::addDescriptor(
    VkDescriptorSet set,
    uint32_t binding,
    uint32_t arrayElement,
    VkDescriptorType type,
    std::vector<T>& infos
)
{
    // Infos of the same type are appended in order, so if the last write has this type,
    // its elements are at the end of `infos` and the new element continues them.
    if (!m_writes.empty())
    {
        VkWriteDescriptorSet& last = m_writes.back();
        if (last.dstSet == set && last.dstBinding == binding && last.descriptorType == type &&
            last.dstArrayElement + last.descriptorCount == arrayElement)
        {
            last.descriptorCount++;
            return infos.emplace_back();
        }
    }

    VkWriteDescriptorSet& write = m_writes.emplace_back();
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = set;
    write.dstBinding = binding;
    write.dstArrayElement = arrayElement;
    write.descriptorCount = 1;
    write.descriptorType = type;
    m_firstInfoIndex.push_back(uint32_t(infos.size()));
    return infos.emplace_back();
}

void DescriptorSetWriter::writeBuffer(
    VkDescriptorSet set,
    uint32_t binding,
    uint32_t arrayElement,
    VkDescriptorType type,
    BufferImpl* buffer,
    BufferRange range
)
{
    VkDescriptorBufferInfo& bufferInfo = addDescriptor(set, binding, arrayElement, type, m_bufferInfos);
    if (buffer)
    {
        bufferInfo.buffer = buffer->m_buffer;
        bufferInfo.offset = range.offset;
        bufferInfo.range = range.size;
    }
    else
    {
        bufferInfo.range = VK_WHOLE_SIZE;
    }
}

void DescriptorSetWriter::writeTexelBuffer(
    VkDescriptorSet set,
    uint32_t binding,
    uint32_t arrayElement,
    VkDescriptorType type,
    BufferImpl* buffer,
    Format format,
    BufferRange range
)
{
    addDescriptor(set, binding, arrayElement, type, m_texelBufferViews) =
        buffer ? buffer->getView(format, range) : VK_NULL_HANDLE;
}

void DescriptorSetWriter::writeTexture(
    VkDescriptorSet set,
    uint32_t binding,
    uint32_t arrayElement,
    VkDescriptorType type,
    TextureViewImpl* textureView
)
{
    VkDescriptorImageInfo& imageInfo = addDescriptor(set, binding, arrayElement, type, m_imageInfos);
    if (textureView)
    {
        imageInfo.imageView = textureView->getView().imageView;
        imageInfo.imageLayout = type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE ? VK_IMAGE_LAYOUT_GENERAL
                                                                         : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
}

void DescriptorSetWriter::writeTextureSampler(
    VkDescriptorSet set,
    uint32_t binding,
    uint32_t arrayElement,
    TextureViewImpl* textureView,
    SamplerImpl* sampler
)
{
    VkDescriptorImageInfo& imageInfo =
        addDescriptor(set, binding, arrayElement, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, m_imageInfos);
    if (textureView && sampler)
    {
        imageInfo.imageView = textureView->getView().imageView;
        imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        imageInfo.sampler = sampler->m_sampler;
    }
}

void DescriptorSetWriter::writeSampler(
    VkDescriptorSet set,
    uint32_t binding,
    uint32_t arrayElement,
    SamplerImpl* sampler
)
{
    VkDescriptorImageInfo& imageInfo =
        addDescriptor(set, binding, arrayElement, VK_DESCRIPTOR_TYPE_SAMPLER, m_imageInfos);
    imageInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    imageInfo.sampler = sampler ? sampler->m_sampler : m_device->m_defaultSampler;
}

void DescriptorSetWriter::writeAccelerationStructure(
    VkDescriptorSet set,
    uint32_t binding,
    uint32_t arrayElement,
    AccelerationStructureImpl* accelerationStructure
)
{
    // The Vulkan spec states: If the nullDescriptor feature is not enabled, each element of
    // pAccelerationStructures must not be VK_NULL_HANDLE
    if (!accelerationStructure && !m_device->m_api.m_extendedFeatures.robustness2Features.nullDescriptor)
    {
        SLANG_RHI_ASSERT_FAILURE("nullDescriptor feature is not available on the device");
        return;
    }

    addDescriptor(set, binding, arrayElement, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, m_accelerationStructures) =
        accelerationStructure ? accelerationStructure->m_vkHandle : VK_NULL_HANDLE;
}

void DescriptorSetWriter::flush()
{
    if (m_writes.empty())
        return;

    // Reserve so that pointers into this vector stay valid while it is filled.
    m_accelerationStructureWrites.clear();
    m_accelerationStructureWrites.reserve(m_writes.size());

    // Resolve the info pointers now that the storage no longer moves.
    for (size_t i = 0; i < m_writes.size(); ++i)
    {
        VkWriteDescriptorSet& write = m_writes[i];
        uint32_t firstInfoIndex = m_firstInfoIndex[i];
        switch (write.descriptorType)
        {
        case VK_DESCRIPTOR_TYPE_SAMPLER:
        case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
        case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
        case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
            write.pImageInfo = &m_imageInfos[firstInfoIndex];
            break;
        case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
        case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:
            write.pTexelBufferView = &m_texelBufferViews[firstInfoIndex];
            break;
        case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
        case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
            write.pBufferInfo = &m_bufferInfos[firstInfoIndex];
            break;
        case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR:
        {
            VkWriteDescriptorSetAccelerationStructureKHR& asWrite = m_accelerationStructureWrites.emplace_back();
            asWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
            asWrite.accelerationStructureCount = write.descriptorCount;
            asWrite.pAccelerationStructures = &m_accelerationStructures[firstInfoIndex];
            write.pNext = &asWrite;
            break;
        }
        default:
            SLANG_RHI_ASSERT_FAILURE("Unsupported descriptor type");
            break;
        }
    }

    m_device->m_api.vkUpdateDescriptorSets(m_device->m_device, uint32_t(m_writes.size()), m_writes.data(), 0, nullptr);
    reset();
}

void DescriptorSetWriter::reset()
{
    m_writes.clear();
    m_firstInfoIndex.clear();
    m_bufferInfos.clear();
    m_imageInfos.clear();
    m_texelBufferViews.clear();
    m_accelerationStructures.clear();
}

} // namespace rhi::vk
