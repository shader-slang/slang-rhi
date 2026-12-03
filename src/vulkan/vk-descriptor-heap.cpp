#include "vk-descriptor-heap.h"
#include "vk-device.h"
#include "vk-buffer.h"

namespace rhi::vk {

static VkDeviceSize alignUp(VkDeviceSize value, VkDeviceSize alignment)
{
    return (value + alignment - 1) / alignment * alignment;
}

// DescriptorHeap

Result DescriptorHeap::create(DeviceImpl* device, const Desc& desc, DescriptorHeap** outHeap)
{
    RefPtr<DescriptorHeap> heap = new DescriptorHeap(device, desc);
    SLANG_RETURN_ON_FAIL(heap->init(desc));
    returnRefPtr(outHeap, heap);
    return SLANG_OK;
}

DescriptorHeap::DescriptorHeap(DeviceImpl* device, const Desc& desc)
    : m_device(device)
    , m_slotCount(desc.slotCount)
    , m_slotSize(desc.slotSize)
    , m_allocator(desc.slotCount, desc.maxAllocations)
{
}

Result DescriptorHeap::init(const Desc& desc)
{
    if (desc.slotCount == 0 || desc.slotSize == 0)
        return SLANG_E_INVALID_ARG;

    // Application slots first, then the reserved range, so that slot indices do not depend
    // on the size of the reserved range.
    VkDeviceSize reservedRangeOffset =
        alignUp(VkDeviceSize(desc.slotCount) * desc.slotSize, max<VkDeviceSize>(desc.reservedRangeAlignment, 1));
    VkDeviceSize size = reservedRangeOffset + desc.reservedRangeSize;

    AllocationDesc allocationDesc;
    allocationDesc.memoryType = MemoryType::Upload;
    SLANG_RETURN_ON_FAIL(allocateVkBuffer(
        m_device,
        size,
        VK_BUFFER_USAGE_DESCRIPTOR_HEAP_BIT_EXT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        allocationDesc,
        &m_buffer,
        &m_allocation,
        desc.alignment
    ));

    m_hostAddress = static_cast<uint8_t*>(m_device->m_memoryAllocator.getAllocationInfo(m_allocation).pMappedData);
    if (!m_hostAddress)
        return SLANG_FAIL;

    VkBufferDeviceAddressInfo addressInfo = {VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
    addressInfo.buffer = m_buffer;
    m_deviceAddress = m_device->m_api.vkGetBufferDeviceAddress(m_device->m_device, &addressInfo);
    if (m_deviceAddress % desc.alignment != 0)
        return SLANG_FAIL;

    m_bindInfo.heapRange.address = m_deviceAddress;
    m_bindInfo.heapRange.size = size;
    m_bindInfo.reservedRangeOffset = reservedRangeOffset;
    m_bindInfo.reservedRangeSize = desc.reservedRangeSize;
    return SLANG_OK;
}

DescriptorHeap::~DescriptorHeap()
{
    m_device->m_memoryAllocator.destroyBuffer(m_buffer, m_allocation);
}

DescriptorHeap::Allocation DescriptorHeap::allocate(uint32_t count)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    OffsetAllocator::Allocation allocation = m_allocator.allocate(count);
    if (!allocation)
        return {};
    Allocation result;
    result.allocation = allocation;
    result.range.firstSlot = allocation.offset;
    result.range.count = count;
    result.range.hostAddress = getSlotHostAddress(allocation.offset);
    return result;
}

void DescriptorHeap::free(const Allocation& allocation)
{
    if (!allocation.isValid())
        return;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_allocator.free(allocation.allocation);
}

// DescriptorHeapArena

DescriptorHeapArena::~DescriptorHeapArena()
{
    reset();
}

void DescriptorHeapArena::init(DescriptorHeap* heap, uint32_t chunkSize)
{
    SLANG_RHI_ASSERT(heap && chunkSize > 0);
    m_heap = heap;
    m_chunkSize = chunkSize;
}

DescriptorHeapRange DescriptorHeapArena::allocate(uint32_t count)
{
    SLANG_RHI_ASSERT(m_heap);
    if (count > m_currentChunkSpace)
    {
        DescriptorHeap::Allocation chunk = m_heap->allocate(max(count, m_chunkSize));
        if (!chunk.isValid())
            return {};
        m_chunks.push_back(chunk);
        m_currentChunkOffset = 0;
        m_currentChunkSpace = chunk.range.count;
    }
    const DescriptorHeapRange& chunkRange = m_chunks.back().range;
    DescriptorHeapRange range;
    range.firstSlot = chunkRange.firstSlot + m_currentChunkOffset;
    range.count = count;
    range.hostAddress = m_heap->getSlotHostAddress(range.firstSlot);
    m_currentChunkOffset += count;
    m_currentChunkSpace -= count;
    return range;
}

void DescriptorHeapArena::reset()
{
    if (m_heap)
    {
        for (const auto& chunk : m_chunks)
            m_heap->free(chunk);
    }
    m_chunks.clear();
    m_currentChunkOffset = 0;
    m_currentChunkSpace = 0;
}

// DescriptorHeapManager

Result DescriptorHeapManager::create(
    DeviceImpl* device,
    uint32_t requestedResourceSlotCount,
    uint32_t requestedSamplerSlotCount,
    const VkSamplerCreateInfo& defaultSamplerInfo,
    DescriptorHeapManager** outManager
)
{
    const VkPhysicalDeviceDescriptorHeapPropertiesEXT& props = device->m_api.m_descriptorHeapProperties;

    // One slot size for all resource descriptors (images, buffers, acceleration structures),
    // see design decision D2. All descriptor sizes are powers of two, so the larger size is a
    // multiple of every descriptor alignment.
    VkDeviceSize resourceSlotSize = max(props.imageDescriptorSize, props.bufferDescriptorSize);
    VkDeviceSize samplerSlotSize = props.samplerDescriptorSize;
    if (resourceSlotSize == 0 || samplerSlotSize == 0)
        return SLANG_FAIL;
    // Cached descriptors (HeapDescriptor) hold one slot.
    if (resourceSlotSize > HeapDescriptor::kMaxSize || samplerSlotSize > HeapDescriptor::kMaxSize)
        return SLANG_FAIL;

    auto clampSlotCount = [](uint32_t requested,
                             uint32_t defaultCount,
                             VkDeviceSize maxHeapSize,
                             VkDeviceSize reserved,
                             VkDeviceSize slotSize)
    {
        uint32_t count = requested ? requested : defaultCount;
        VkDeviceSize available = maxHeapSize > reserved ? (maxHeapSize - reserved) / slotSize : 0;
        return uint32_t(min<VkDeviceSize>(count, available));
    };

    DescriptorHeap::Desc resourceDesc;
    resourceDesc.slotSize = uint32_t(resourceSlotSize);
    resourceDesc.alignment = props.resourceHeapAlignment;
    resourceDesc.reservedRangeAlignment = max(props.imageDescriptorAlignment, props.bufferDescriptorAlignment);
    resourceDesc.reservedRangeSize = props.minResourceHeapReservedRange;
    // Leave room for aligning the reserved range offset.
    resourceDesc.slotCount = clampSlotCount(
        requestedResourceSlotCount,
        kDefaultResourceSlotCount,
        props.maxResourceHeapSize,
        props.minResourceHeapReservedRange + resourceDesc.reservedRangeAlignment,
        resourceSlotSize
    );

    DescriptorHeap::Desc samplerDesc;
    samplerDesc.slotSize = uint32_t(samplerSlotSize);
    samplerDesc.alignment = props.samplerHeapAlignment;
    samplerDesc.reservedRangeAlignment = props.samplerDescriptorAlignment;
    samplerDesc.reservedRangeSize = props.minSamplerHeapReservedRange;
    samplerDesc.slotCount = clampSlotCount(
        requestedSamplerSlotCount,
        kDefaultSamplerSlotCount,
        props.maxSamplerHeapSize,
        props.minSamplerHeapReservedRange + samplerDesc.reservedRangeAlignment,
        samplerSlotSize
    );

    RefPtr<DescriptorHeapManager> manager = new DescriptorHeapManager();
    manager->m_device = device;
    SLANG_RETURN_ON_FAIL(DescriptorHeap::create(device, resourceDesc, manager->m_resourceHeap.writeRef()));
    SLANG_RETURN_ON_FAIL(DescriptorHeap::create(device, samplerDesc, manager->m_samplerHeap.writeRef()));
    SLANG_RETURN_ON_FAIL(manager->initNullDescriptors(defaultSamplerInfo));
    returnRefPtr(outManager, manager);
    return SLANG_OK;
}

Result DescriptorHeapManager::writeResourceDescriptor(
    const VkResourceDescriptorInfoEXT& info,
    HeapDescriptor& outDescriptor
)
{
    std::memset(outDescriptor.data, 0, sizeof(outDescriptor.data));
    VkHostAddressRangeEXT destination = {outDescriptor.data, m_resourceHeap->getSlotSize()};
    VkResult result = m_device->m_api.vkWriteResourceDescriptorsEXT(m_device->m_device, 1, &info, &destination);
    return result == VK_SUCCESS ? SLANG_OK : SLANG_FAIL;
}

Result DescriptorHeapManager::writeBufferDescriptor(
    VkDescriptorType type,
    VkDeviceAddress address,
    VkDeviceSize size,
    HeapDescriptor& outDescriptor
)
{
    VkDeviceAddressRangeEXT range = {address, size};
    VkResourceDescriptorInfoEXT info = {VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT};
    info.type = type;
    info.data.pAddressRange = &range;
    return writeResourceDescriptor(info, outDescriptor);
}

Result DescriptorHeapManager::writeTexelBufferDescriptor(
    VkDescriptorType type,
    VkFormat format,
    VkDeviceAddress address,
    VkDeviceSize size,
    HeapDescriptor& outDescriptor
)
{
    VkTexelBufferDescriptorInfoEXT texelBuffer = {VK_STRUCTURE_TYPE_TEXEL_BUFFER_DESCRIPTOR_INFO_EXT};
    texelBuffer.format = format;
    texelBuffer.addressRange = {address, size};
    VkResourceDescriptorInfoEXT info = {VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT};
    info.type = type;
    info.data.pTexelBuffer = &texelBuffer;
    return writeResourceDescriptor(info, outDescriptor);
}

Result DescriptorHeapManager::writeImageDescriptor(
    VkDescriptorType type,
    const VkImageViewCreateInfo& viewInfo,
    VkImageLayout layout,
    HeapDescriptor& outDescriptor
)
{
    VkImageDescriptorInfoEXT image = {VK_STRUCTURE_TYPE_IMAGE_DESCRIPTOR_INFO_EXT};
    image.pView = &viewInfo;
    image.layout = layout;
    VkResourceDescriptorInfoEXT info = {VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT};
    info.type = type;
    info.data.pImage = &image;
    return writeResourceDescriptor(info, outDescriptor);
}

Result DescriptorHeapManager::writeAccelerationStructureDescriptor(
    VkDeviceAddress address,
    VkDeviceSize size,
    HeapDescriptor& outDescriptor
)
{
    return writeBufferDescriptor(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, address, size, outDescriptor);
}

Result DescriptorHeapManager::writeSamplerDescriptor(
    const VkSamplerCreateInfo& samplerInfo,
    HeapDescriptor& outDescriptor
)
{
    std::memset(outDescriptor.data, 0, sizeof(outDescriptor.data));
    VkHostAddressRangeEXT destination = {outDescriptor.data, m_samplerHeap->getSlotSize()};
    VkResult result = m_device->m_api.vkWriteSamplerDescriptorsEXT(m_device->m_device, 1, &samplerInfo, &destination);
    return result == VK_SUCCESS ? SLANG_OK : SLANG_FAIL;
}

Result DescriptorHeapManager::initNullDescriptors(const VkSamplerCreateInfo& defaultSamplerInfo)
{
    // Empty sampler slots use the default sampler, as in descriptor set mode.
    SLANG_RETURN_ON_FAIL(writeSamplerDescriptor(defaultSamplerInfo, m_nullDescriptors[kNullSampler]));

    // Without the nullDescriptor feature there are no null resource descriptors; the zeroed
    // bytes stand in for them and must not be accessed (descriptor set mode has the same rule).
    m_hasNullDescriptors = m_device->m_api.m_extendedFeatures.robustness2Features.nullDescriptor;
    if (!m_hasNullDescriptors)
        return SLANG_OK;

    // A resource descriptor with a null data pointer is a null descriptor.
    static const struct
    {
        VkDescriptorType type;
        NullDescriptorIndex index;
    } kNullTypes[] = {
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kNullSampledImage},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kNullStorageImage},
        {VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, kNullUniformTexelBuffer},
        {VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, kNullStorageTexelBuffer},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kNullUniformBuffer},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kNullStorageBuffer},
        {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, kNullAccelerationStructure},
    };
    const bool hasAccelerationStructures =
        m_device->m_api.m_extendedFeatures.accelerationStructureFeatures.accelerationStructure;
    for (const auto& entry : kNullTypes)
    {
        if (entry.type == VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR && !hasAccelerationStructures)
            continue;
        VkResourceDescriptorInfoEXT info = {VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT};
        info.type = entry.type;
        SLANG_RETURN_ON_FAIL(writeResourceDescriptor(info, m_nullDescriptors[entry.index]));
    }
    return SLANG_OK;
}

const HeapDescriptor& DescriptorHeapManager::getNullDescriptor(VkDescriptorType type) const
{
    switch (type)
    {
    case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
        return m_nullDescriptors[kNullSampledImage];
    case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
        return m_nullDescriptors[kNullStorageImage];
    case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
        return m_nullDescriptors[kNullUniformTexelBuffer];
    case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:
        return m_nullDescriptors[kNullStorageTexelBuffer];
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
        return m_nullDescriptors[kNullUniformBuffer];
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
        return m_nullDescriptors[kNullStorageBuffer];
    case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR:
        return m_nullDescriptors[kNullAccelerationStructure];
    case VK_DESCRIPTOR_TYPE_SAMPLER:
        return m_nullDescriptors[kNullSampler];
    default:
        SLANG_RHI_ASSERT_FAILURE("Unsupported descriptor type");
        return m_nullDescriptors[kNullStorageBuffer];
    }
}

} // namespace rhi::vk
