#include "testing.h"
#include "device.h"

#if SLANG_RHI_ENABLE_VULKAN
#include "vulkan/vk-device.h"
#include "vulkan/vk-buffer.h"
#include "vulkan/vk-descriptor-heap.h"
#endif

#include <vector>

using namespace rhi;
using namespace rhi::testing;

// Phase 2 of docs/vulkan-descriptor-heap.md: device setup and the descriptor heap allocators.
// Binding does not use the heaps yet.

#if SLANG_RHI_ENABLE_VULKAN

static ComPtr<IDevice> createVulkanDevice(
    GpuTestContext* ctx,
    bool enableDescriptorHeap,
    uint32_t resourceSlotCount = 0,
    uint32_t samplerSlotCount = 0
)
{
    VulkanDeviceExtendedDesc extDesc = {};
    extDesc.enableDescriptorHeap = enableDescriptorHeap;
    extDesc.descriptorHeapResourceSlotCount = resourceSlotCount;
    extDesc.descriptorHeapSamplerSlotCount = samplerSlotCount;

    DeviceDesc deviceDesc = {};
    deviceDesc.deviceType = ctx->deviceType;
    deviceDesc.adapter = getSelectedDeviceAdapter(ctx->deviceType);
    deviceDesc.next = &extDesc;
    ComPtr<IDevice> device;
    REQUIRE_CALL(getRHI()->createDevice(deviceDesc, device.writeRef()));
    return device;
}

static vk::DeviceImpl* getVulkanDevice(IDevice* device)
{
    return checked_cast<vk::DeviceImpl*>(getUnderlyingDevice(device));
}

GPU_TEST_CASE("vulkan-descriptor-heap-device", Vulkan | DontCreateDevice)
{
    // Without the option, the device does not use descriptor heaps.
    {
        ComPtr<IDevice> plainDevice = createVulkanDevice(ctx, false);
        CHECK(!getVulkanDevice(plainDevice)->m_descriptorHeapEnabled);
        CHECK(getVulkanDevice(plainDevice)->m_descriptorHeapManager == nullptr);
    }

    // The heap's allocator (OffsetAllocator) rounds requests up to its size classes, so a single
    // allocation of the whole heap only succeeds if the heap size is such a size class (as powers
    // of two are). The checks below allocate the whole heap at once.
    const uint32_t kResourceSlots = 1024;
    const uint32_t kSamplerSlots = 128;
    ComPtr<IDevice> heapDevice = createVulkanDevice(ctx, true, kResourceSlots, kSamplerSlots);
    vk::DeviceImpl* vkDevice = getVulkanDevice(heapDevice);
    if (!vkDevice->m_descriptorHeapEnabled)
        SKIP("VK_EXT_descriptor_heap is not available");

    REQUIRE(vkDevice->m_descriptorHeapManager != nullptr);
    const auto& props = vkDevice->m_api.m_descriptorHeapProperties;
    vk::DescriptorHeap* resourceHeap = vkDevice->m_descriptorHeapManager->getResourceHeap();
    vk::DescriptorHeap* samplerHeap = vkDevice->m_descriptorHeapManager->getSamplerHeap();

    SUBCASE("heap layout")
    {
        CHECK(resourceHeap->getSlotCount() == kResourceSlots);
        CHECK(samplerHeap->getSlotCount() == kSamplerSlots);
        CHECK(resourceHeap->getSlotSize() == max(props.imageDescriptorSize, props.bufferDescriptorSize));
        CHECK(samplerHeap->getSlotSize() == props.samplerDescriptorSize);

        for (vk::DescriptorHeap* heap : {resourceHeap, samplerHeap})
        {
            const VkBindHeapInfoEXT& bindInfo = heap->getBindInfo();
            CHECK(bindInfo.heapRange.address == heap->getDeviceAddress());
            // Application slots come first, followed by the reserved range.
            CHECK(bindInfo.reservedRangeOffset >= VkDeviceSize(heap->getSlotCount()) * heap->getSlotSize());
            CHECK(bindInfo.reservedRangeOffset + bindInfo.reservedRangeSize <= bindInfo.heapRange.size);
        }
        CHECK(resourceHeap->getDeviceAddress() % props.resourceHeapAlignment == 0);
        CHECK(samplerHeap->getDeviceAddress() % props.samplerHeapAlignment == 0);
        CHECK(resourceHeap->getBindInfo().reservedRangeSize >= props.minResourceHeapReservedRange);
        CHECK(samplerHeap->getBindInfo().reservedRangeSize >= props.minSamplerHeapReservedRange);
        CHECK(resourceHeap->getBindInfo().heapRange.size <= props.maxResourceHeapSize);
        CHECK(samplerHeap->getBindInfo().heapRange.size <= props.maxSamplerHeapSize);
    }

    SUBCASE("heap allocation")
    {
        vk::DescriptorHeap::Allocation a = resourceHeap->allocate(10);
        vk::DescriptorHeap::Allocation b = resourceHeap->allocate(20);
        REQUIRE(a.isValid());
        REQUIRE(b.isValid());
        CHECK(a.range.count == 10);
        CHECK(b.range.count == 20);
        // Disjoint ranges.
        CHECK(
            (a.range.firstSlot + a.range.count <= b.range.firstSlot ||
             b.range.firstSlot + b.range.count <= a.range.firstSlot)
        );
        CHECK(a.range.hostAddress == resourceHeap->getSlotHostAddress(a.range.firstSlot));
        CHECK(a.range.firstSlot + a.range.count <= resourceHeap->getSlotCount());

        // More than the heap holds fails; freeing makes space available again.
        CHECK(!resourceHeap->allocate(kResourceSlots).isValid());
        resourceHeap->free(a);
        resourceHeap->free(b);
        vk::DescriptorHeap::Allocation all = resourceHeap->allocate(kResourceSlots);
        CHECK(all.isValid());
        CHECK(!resourceHeap->allocate(1).isValid());
        resourceHeap->free(all);
    }

    SUBCASE("arena")
    {
        {
            vk::DescriptorHeapArena arena;
            arena.init(resourceHeap, 64);
            vk::DescriptorHeapRange r0 = arena.allocate(10);
            vk::DescriptorHeapRange r1 = arena.allocate(10);
            REQUIRE(r0.isValid());
            REQUIRE(r1.isValid());
            // Tables are allocated linearly within a chunk.
            CHECK(r1.firstSlot == r0.firstSlot + 10);
            CHECK(r1.hostAddress == resourceHeap->getSlotHostAddress(r1.firstSlot));
            // A table that does not fit the rest of the chunk starts a new, large enough chunk.
            vk::DescriptorHeapRange r2 = arena.allocate(100);
            REQUIRE(r2.isValid());
            CHECK(r2.count == 100);
            // A table larger than the heap fails cleanly.
            CHECK(!arena.allocate(kResourceSlots + 1).isValid());

            // Reset returns all chunks to the heap.
            arena.reset();
            vk::DescriptorHeap::Allocation all = resourceHeap->allocate(kResourceSlots);
            CHECK(all.isValid());
            resourceHeap->free(all);

            // The destructor also returns the chunks.
            CHECK(arena.allocate(500).isValid());
        }
        vk::DescriptorHeap::Allocation all = resourceHeap->allocate(kResourceSlots);
        CHECK(all.isValid());
        resourceHeap->free(all);
    }

    SUBCASE("write descriptor")
    {
        // The extension's functions are loaded and usable: write a storage buffer descriptor
        // into a heap slot.
        BufferDesc bufferDesc = {};
        bufferDesc.size = 256;
        bufferDesc.usage = BufferUsage::UnorderedAccess;
        ComPtr<IBuffer> buffer;
        REQUIRE_CALL(heapDevice->createBuffer(bufferDesc, nullptr, buffer.writeRef()));

        REQUIRE(vkDevice->m_api.vkWriteResourceDescriptorsEXT != nullptr);
        REQUIRE(vkDevice->m_api.vkCmdBindResourceHeapEXT != nullptr);
        REQUIRE(vkDevice->m_api.vkCmdPushDataEXT != nullptr);

        vk::DescriptorHeap::Allocation slot = resourceHeap->allocate(1);
        REQUIRE(slot.isValid());
        VkDeviceAddressRangeEXT addressRange = {buffer->getDeviceAddress(), bufferDesc.size};
        VkResourceDescriptorInfoEXT info = {VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT};
        info.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        info.data.pAddressRange = &addressRange;
        VkHostAddressRangeEXT destination = {slot.range.hostAddress, resourceHeap->getSlotSize()};
        CHECK(vkDevice->m_api.vkWriteResourceDescriptorsEXT(vkDevice->m_device, 1, &info, &destination) == VK_SUCCESS);
        resourceHeap->free(slot);
    }
}

GPU_TEST_CASE("vulkan-descriptor-heap-default-sizes", Vulkan | DontCreateDevice)
{
    ComPtr<IDevice> heapDevice = createVulkanDevice(ctx, true);
    vk::DeviceImpl* vkDevice = getVulkanDevice(heapDevice);
    if (!vkDevice->m_descriptorHeapEnabled)
        SKIP("VK_EXT_descriptor_heap is not available");

    const auto& props = vkDevice->m_api.m_descriptorHeapProperties;
    vk::DescriptorHeap* resourceHeap = vkDevice->m_descriptorHeapManager->getResourceHeap();
    vk::DescriptorHeap* samplerHeap = vkDevice->m_descriptorHeapManager->getSamplerHeap();
    CHECK(resourceHeap->getSlotCount() > 0);
    CHECK(resourceHeap->getSlotCount() <= vk::DescriptorHeapManager::kDefaultResourceSlotCount);
    CHECK(samplerHeap->getSlotCount() > 0);
    CHECK(samplerHeap->getSlotCount() <= vk::DescriptorHeapManager::kDefaultSamplerSlotCount);
    CHECK(resourceHeap->getBindInfo().heapRange.size <= props.maxResourceHeapSize);
    CHECK(samplerHeap->getBindInfo().heapRange.size <= props.maxSamplerHeapSize);
    MESSAGE(
        "default heaps: ",
        resourceHeap->getSlotCount(),
        " resource slots x ",
        resourceHeap->getSlotSize(),
        " bytes, ",
        samplerHeap->getSlotCount(),
        " sampler slots x ",
        samplerHeap->getSlotSize(),
        " bytes"
    );
}

#endif // SLANG_RHI_ENABLE_VULKAN
