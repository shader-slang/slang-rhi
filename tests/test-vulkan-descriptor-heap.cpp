#include "testing.h"
#include "device.h"

#if SLANG_RHI_ENABLE_VULKAN
#include "vulkan/vk-device.h"
#include "vulkan/vk-buffer.h"
#include "vulkan/vk-descriptor-heap.h"
#include "vulkan/vk-texture.h"
#include "vulkan/vk-sampler.h"
#include "vulkan/vk-acceleration-structure.h"
#endif

#include <cstring>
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
    // Report validation errors as test failures, like testing devices do.
    deviceDesc.debugCallback = getTestingDebugCallback();
#if SLANG_RHI_DEBUG
    deviceDesc.enableValidation = true;
#endif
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

// Phase 3: descriptor bytes cached on resources.

struct CacheTestResources
{
    ComPtr<IBuffer> buffer;
    ComPtr<IBuffer> typedBuffer;
    ComPtr<ITexture> texture;
    ComPtr<ITextureView> textureView;
    ComPtr<ISampler> sampler;
    ComPtr<IAccelerationStructure> accelerationStructure;

    void create(IDevice* device)
    {
        BufferDesc bufferDesc = {};
        bufferDesc.size = 1024;
        bufferDesc.usage = BufferUsage::ShaderResource | BufferUsage::UnorderedAccess;
        REQUIRE_CALL(device->createBuffer(bufferDesc, nullptr, buffer.writeRef()));

        bufferDesc.format = Format::R32Float;
        REQUIRE_CALL(device->createBuffer(bufferDesc, nullptr, typedBuffer.writeRef()));

        TextureDesc textureDesc = {};
        textureDesc.type = TextureType::Texture2D;
        textureDesc.size = {4, 4, 1};
        textureDesc.format = Format::RGBA8Unorm;
        textureDesc.usage = TextureUsage::ShaderResource | TextureUsage::UnorderedAccess;
        REQUIRE_CALL(device->createTexture(textureDesc, nullptr, texture.writeRef()));
        REQUIRE_CALL(device->createTextureView(texture, {}, textureView.writeRef()));

        REQUIRE_CALL(device->createSampler({}, sampler.writeRef()));

        if (device->hasFeature(Feature::AccelerationStructure))
        {
            AccelerationStructureDesc asDesc = {};
            asDesc.size = 4096;
            REQUIRE_CALL(device->createAccelerationStructure(asDesc, accelerationStructure.writeRef()));
        }
    }
};

GPU_TEST_CASE("vulkan-descriptor-heap-descriptor-cache", Vulkan | DontCreateDevice)
{
    const BufferRange fullRange = {0, 1024};
    const BufferRange partialRange = {256, 512};

    // Without descriptor heaps, nothing is cached.
    {
        ComPtr<IDevice> plainDevice = createVulkanDevice(ctx, false);
        CacheTestResources r;
        r.create(plainDevice);
        auto buffer = checked_cast<vk::BufferImpl*>(r.buffer.get());
        CHECK(buffer->getHeapDescriptor(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, Format::Undefined, fullRange) == nullptr);
        CHECK(buffer->m_heapDescriptors.empty());
        auto view = checked_cast<vk::TextureViewImpl*>(r.textureView.get());
        CHECK(view->getHeapDescriptor(VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE) == nullptr);
        CHECK(checked_cast<vk::SamplerImpl*>(r.sampler.get())->getHeapDescriptor() == nullptr);
        if (r.accelerationStructure)
        {
            auto as = checked_cast<vk::AccelerationStructureImpl*>(r.accelerationStructure.get());
            CHECK(as->getHeapDescriptor() == nullptr);
        }
    }

    ComPtr<IDevice> heapDevice = createVulkanDevice(ctx, true);
    vk::DeviceImpl* vkDevice = getVulkanDevice(heapDevice);
    if (!vkDevice->m_descriptorHeapEnabled)
        SKIP("VK_EXT_descriptor_heap is not available");
    vk::DescriptorHeapManager* heapManager = vkDevice->m_descriptorHeapManager;
    const uint32_t resourceSlotSize = heapManager->getResourceHeap()->getSlotSize();
    const uint32_t samplerSlotSize = heapManager->getSamplerHeap()->getSlotSize();

    CacheTestResources r;
    r.create(heapDevice);

    SUBCASE("buffer")
    {
        auto buffer = checked_cast<vk::BufferImpl*>(r.buffer.get());
        const vk::HeapDescriptor* full =
            buffer->getHeapDescriptor(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, Format::Undefined, fullRange);
        REQUIRE(full != nullptr);
        // Cached: the same descriptor is returned again.
        CHECK(buffer->getHeapDescriptor(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, Format::Undefined, fullRange) == full);

        // The bytes match a direct write for the same address range.
        vk::HeapDescriptor expected;
        REQUIRE_CALL(heapManager->writeBufferDescriptor(
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            buffer->getDeviceAddress(),
            fullRange.size,
            expected
        ));
        CHECK(std::memcmp(full->data, expected.data, resourceSlotSize) == 0);

        // A different range is a different descriptor.
        const vk::HeapDescriptor* partial =
            buffer->getHeapDescriptor(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, Format::Undefined, partialRange);
        REQUIRE(partial != nullptr);
        CHECK(partial != full);
        CHECK(std::memcmp(partial->data, full->data, resourceSlotSize) != 0);
        REQUIRE_CALL(heapManager->writeBufferDescriptor(
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            buffer->getDeviceAddress() + partialRange.offset,
            partialRange.size,
            expected
        ));
        CHECK(std::memcmp(partial->data, expected.data, resourceSlotSize) == 0);
        CHECK(buffer->m_heapDescriptors.size() == 2);
    }

    SUBCASE("typed buffer")
    {
        auto buffer = checked_cast<vk::BufferImpl*>(r.typedBuffer.get());
        for (VkDescriptorType type : {VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER})
        {
            const vk::HeapDescriptor* descriptor = buffer->getHeapDescriptor(type, Format::R32Float, fullRange);
            REQUIRE(descriptor != nullptr);
            CHECK(buffer->getHeapDescriptor(type, Format::R32Float, fullRange) == descriptor);
            vk::HeapDescriptor expected;
            REQUIRE_CALL(heapManager->writeTexelBufferDescriptor(
                type,
                VK_FORMAT_R32_SFLOAT,
                buffer->getDeviceAddress(),
                fullRange.size,
                expected
            ));
            CHECK(std::memcmp(descriptor->data, expected.data, resourceSlotSize) == 0);
        }
    }

    SUBCASE("texture view")
    {
        auto view = checked_cast<vk::TextureViewImpl*>(r.textureView.get());
        auto texture = checked_cast<vk::TextureImpl*>(r.texture.get());
        VkImageViewCreateInfo viewInfo =
            texture->getViewCreateInfo(view->m_desc.format, view->m_desc.aspect, view->m_desc.subresourceRange, false);
        const struct
        {
            VkDescriptorType type;
            VkImageLayout layout;
        } cases[] = {
            {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_IMAGE_LAYOUT_GENERAL},
        };
        for (const auto& c : cases)
        {
            const vk::HeapDescriptor* descriptor = view->getHeapDescriptor(c.type);
            REQUIRE(descriptor != nullptr);
            CHECK(view->getHeapDescriptor(c.type) == descriptor);
            vk::HeapDescriptor expected;
            REQUIRE_CALL(heapManager->writeImageDescriptor(c.type, viewInfo, c.layout, expected));
            CHECK(std::memcmp(descriptor->data, expected.data, resourceSlotSize) == 0);
        }
        CHECK(
            view->getHeapDescriptor(VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE) !=
            view->getHeapDescriptor(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
        );
    }

    SUBCASE("sampler")
    {
        auto sampler = checked_cast<vk::SamplerImpl*>(r.sampler.get());
        const vk::HeapDescriptor* descriptor = sampler->getHeapDescriptor();
        REQUIRE(descriptor != nullptr);
        CHECK(sampler->getHeapDescriptor() == descriptor);
        vk::SamplerCreateInfo createInfo(vkDevice->m_api, sampler->m_desc);
        vk::HeapDescriptor expected;
        REQUIRE_CALL(heapManager->writeSamplerDescriptor(createInfo.info, expected));
        CHECK(std::memcmp(descriptor->data, expected.data, samplerSlotSize) == 0);
        CHECK(!sampler->m_hasRegisteredBorderColor);
    }

    SUBCASE("sampler with custom border color")
    {
        if (!vkDevice->m_api.m_extendedFeatures.customBorderColorFeatures.customBorderColors)
            return;
        SamplerDesc samplerDesc = {};
        samplerDesc.addressU = TextureAddressingMode::ClampToBorder;
        samplerDesc.addressV = TextureAddressingMode::ClampToBorder;
        samplerDesc.addressW = TextureAddressingMode::ClampToBorder;
        samplerDesc.borderColor[0] = 0.25f;
        samplerDesc.borderColor[1] = 0.5f;
        samplerDesc.borderColor[2] = 0.75f;
        samplerDesc.borderColor[3] = 1.0f;
        ComPtr<ISampler> borderSampler;
        REQUIRE_CALL(heapDevice->createSampler(samplerDesc, borderSampler.writeRef()));
        auto sampler = checked_cast<vk::SamplerImpl*>(borderSampler.get());
        const vk::HeapDescriptor* descriptor = sampler->getHeapDescriptor();
        REQUIRE(descriptor != nullptr);
        CHECK(sampler->m_hasRegisteredBorderColor);
        CHECK(sampler->getHeapDescriptor() == descriptor);
    }

    SUBCASE("acceleration structure")
    {
        if (!r.accelerationStructure)
            return;
        auto as = checked_cast<vk::AccelerationStructureImpl*>(r.accelerationStructure.get());
        const vk::HeapDescriptor* descriptor = as->getHeapDescriptor();
        REQUIRE(descriptor != nullptr);
        CHECK(as->getHeapDescriptor() == descriptor);
        vk::HeapDescriptor expected;
        REQUIRE_CALL(heapManager->writeAccelerationStructureDescriptor(
            as->getAccelerationStructureDeviceAddress(),
            as->m_desc.size,
            expected
        ));
        CHECK(std::memcmp(descriptor->data, expected.data, resourceSlotSize) == 0);
    }

    SUBCASE("null descriptors")
    {
        // Empty sampler slots use a sampler with the device's default sampler parameters
        // (nearest filtering, clamp to an opaque black border).
        VkSamplerCreateInfo defaultSamplerInfo = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        defaultSamplerInfo.magFilter = VK_FILTER_NEAREST;
        defaultSamplerInfo.minFilter = VK_FILTER_NEAREST;
        defaultSamplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        defaultSamplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        defaultSamplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        defaultSamplerInfo.maxAnisotropy = 1;
        defaultSamplerInfo.borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK;
        defaultSamplerInfo.compareOp = VK_COMPARE_OP_NEVER;
        defaultSamplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        vk::HeapDescriptor expectedSampler;
        REQUIRE_CALL(heapManager->writeSamplerDescriptor(defaultSamplerInfo, expectedSampler));
        CHECK(
            std::memcmp(
                heapManager->getNullDescriptor(VK_DESCRIPTOR_TYPE_SAMPLER).data,
                expectedSampler.data,
                samplerSlotSize
            ) == 0
        );

        if (!heapManager->hasNullDescriptors())
            return;
        // Null resource descriptors match a direct write with a null data pointer.
        for (VkDescriptorType type :
             {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
              VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
              VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,
              VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER,
              VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
              VK_DESCRIPTOR_TYPE_STORAGE_BUFFER})
        {
            vk::HeapDescriptor expected = {};
            VkResourceDescriptorInfoEXT info = {VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT};
            info.type = type;
            VkHostAddressRangeEXT destination = {expected.data, resourceSlotSize};
            REQUIRE(
                vkDevice->m_api.vkWriteResourceDescriptorsEXT(vkDevice->m_device, 1, &info, &destination) == VK_SUCCESS
            );
            CHECK(std::memcmp(heapManager->getNullDescriptor(type).data, expected.data, resourceSlotSize) == 0);
        }
    }
}

#endif // SLANG_RHI_ENABLE_VULKAN
