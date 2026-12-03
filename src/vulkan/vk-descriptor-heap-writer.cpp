#include "vk-descriptor-heap-writer.h"
#include "vk-device.h"
#include "vk-buffer.h"
#include "vk-texture.h"
#include "vk-sampler.h"
#include "vk-acceleration-structure.h"

#include <cstring>

namespace rhi::vk {

void DescriptorHeapWriter::init(
    DeviceImpl* device,
    DescriptorHeapArena* resourceArena,
    DescriptorHeapArena* samplerArena
)
{
    m_device = device;
    m_heapManager = device->m_descriptorHeapManager;
    m_resourceArena = resourceArena;
    m_samplerArena = samplerArena;
    if (m_heapManager)
    {
        m_resourceSlotSize = m_heapManager->getResourceHeap()->getSlotSize();
        m_samplerSlotSize = m_heapManager->getSamplerHeap()->getSlotSize();
    }
}

Result DescriptorHeapWriter::allocateTables(
    const ShaderObjectLayoutImpl::DescriptorSetInfo& set,
    DescriptorHeapTables& outTables
)
{
    outTables = {};
    outTables.set = &set;
    if (set.heapResourceSlotCount)
    {
        DescriptorHeapRange range = m_resourceArena->allocate(set.heapResourceSlotCount);
        if (!range.isValid())
        {
            m_device->printError("Resource descriptor heap is exhausted.");
            return SLANG_E_OUT_OF_MEMORY;
        }
        outTables.resources = range.hostAddress;
        outTables.resourceBase = range.firstSlot;
    }
    if (set.heapSamplerSlotCount)
    {
        DescriptorHeapRange range = m_samplerArena->allocate(set.heapSamplerSlotCount);
        if (!range.isValid())
        {
            m_device->printError("Sampler descriptor heap is exhausted.");
            return SLANG_E_OUT_OF_MEMORY;
        }
        outTables.samplers = range.hostAddress;
        outTables.samplerBase = range.firstSlot;
    }
    return SLANG_OK;
}

uint8_t* DescriptorHeapWriter::getResourceSlot(
    const DescriptorHeapTables& tables,
    uint32_t binding,
    uint32_t arrayElement
) const
{
    uint32_t slot = tables.set->getHeapBinding(binding).resourceSlot;
    SLANG_RHI_ASSERT(slot != ShaderObjectLayoutImpl::DescriptorSetInfo::kNoHeapSlot && tables.resources);
    return tables.resources + size_t(slot + arrayElement) * m_resourceSlotSize;
}

uint8_t* DescriptorHeapWriter::getSamplerSlot(
    const DescriptorHeapTables& tables,
    uint32_t binding,
    uint32_t arrayElement
) const
{
    uint32_t slot = tables.set->getHeapBinding(binding).samplerSlot;
    SLANG_RHI_ASSERT(slot != ShaderObjectLayoutImpl::DescriptorSetInfo::kNoHeapSlot && tables.samplers);
    return tables.samplers + size_t(slot + arrayElement) * m_samplerSlotSize;
}

void DescriptorHeapWriter::copyResource(uint8_t* slot, const HeapDescriptor* descriptor, VkDescriptorType type)
{
    // A missing descriptor means the slot is empty (or that writing the descriptor failed,
    // which the resource reports). Empty slots get the null descriptor of their type.
    if (!descriptor)
        descriptor = &m_heapManager->getNullDescriptor(type);
    std::memcpy(slot, descriptor->data, m_resourceSlotSize);
}

void DescriptorHeapWriter::writeBuffer(
    const DescriptorHeapTables& tables,
    uint32_t binding,
    uint32_t arrayElement,
    VkDescriptorType type,
    BufferImpl* buffer,
    BufferRange range
)
{
    uint8_t* slot = getResourceSlot(tables, binding, arrayElement);

    if (type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER && buffer)
    {
        // Uniform buffers hold transient constant data whose address changes on every bind,
        // so their descriptors are not cached. They are written together in flush().
        m_ranges.push_back({buffer->getDeviceAddress() + range.offset, range.size});
        VkResourceDescriptorInfoEXT& info = m_infos.emplace_back();
        info = {VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT};
        info.type = type;
        m_destinations.push_back({slot, m_resourceSlotSize});
        return;
    }

    copyResource(slot, buffer ? buffer->getHeapDescriptor(type, Format::Undefined, range) : nullptr, type);
}

void DescriptorHeapWriter::writeTexelBuffer(
    const DescriptorHeapTables& tables,
    uint32_t binding,
    uint32_t arrayElement,
    VkDescriptorType type,
    BufferImpl* buffer,
    Format format,
    BufferRange range
)
{
    copyResource(
        getResourceSlot(tables, binding, arrayElement),
        buffer ? buffer->getHeapDescriptor(type, format, range) : nullptr,
        type
    );
}

void DescriptorHeapWriter::writeTexture(
    const DescriptorHeapTables& tables,
    uint32_t binding,
    uint32_t arrayElement,
    VkDescriptorType type,
    TextureViewImpl* textureView
)
{
    copyResource(
        getResourceSlot(tables, binding, arrayElement),
        textureView ? textureView->getHeapDescriptor(type) : nullptr,
        type
    );
}

void DescriptorHeapWriter::writeTextureSampler(
    const DescriptorHeapTables& tables,
    uint32_t binding,
    uint32_t arrayElement,
    TextureViewImpl* textureView,
    SamplerImpl* sampler
)
{
    // The image goes into the resource table and the sampler into the sampler table
    // (the mapping combines them, see D3).
    copyResource(
        getResourceSlot(tables, binding, arrayElement),
        textureView ? textureView->getHeapDescriptor(VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE) : nullptr,
        VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
    );
    writeSampler(tables, binding, arrayElement, sampler);
}

void DescriptorHeapWriter::writeSampler(
    const DescriptorHeapTables& tables,
    uint32_t binding,
    uint32_t arrayElement,
    SamplerImpl* sampler
)
{
    // Empty sampler slots get the default sampler, as in descriptor set mode.
    const HeapDescriptor* descriptor = sampler ? sampler->getHeapDescriptor() : nullptr;
    if (!descriptor)
        descriptor = &m_heapManager->getNullDescriptor(VK_DESCRIPTOR_TYPE_SAMPLER);
    std::memcpy(getSamplerSlot(tables, binding, arrayElement), descriptor->data, m_samplerSlotSize);
}

void DescriptorHeapWriter::writeAccelerationStructure(
    const DescriptorHeapTables& tables,
    uint32_t binding,
    uint32_t arrayElement,
    AccelerationStructureImpl* accelerationStructure
)
{
    copyResource(
        getResourceSlot(tables, binding, arrayElement),
        accelerationStructure ? accelerationStructure->getHeapDescriptor() : nullptr,
        VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR
    );
}

Result DescriptorHeapWriter::flush()
{
    if (m_infos.empty())
        return SLANG_OK;

    for (size_t i = 0; i < m_infos.size(); ++i)
        m_infos[i].data.pAddressRange = &m_ranges[i];

    VkResult result = m_device->m_api.vkWriteResourceDescriptorsEXT(
        m_device->m_device,
        uint32_t(m_infos.size()),
        m_infos.data(),
        m_destinations.data()
    );
    reset();
    return result == VK_SUCCESS ? SLANG_OK : SLANG_FAIL;
}

void DescriptorHeapWriter::reset()
{
    m_infos.clear();
    m_ranges.clear();
    m_destinations.clear();
}

} // namespace rhi::vk
