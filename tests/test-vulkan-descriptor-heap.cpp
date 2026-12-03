#include "testing.h"
#include "device.h"

#if SLANG_RHI_ENABLE_VULKAN
#include "vulkan/vk-device.h"
#include "vulkan/vk-buffer.h"
#include "vulkan/vk-descriptor-heap.h"
#include "vulkan/vk-texture.h"
#include "vulkan/vk-sampler.h"
#include "vulkan/vk-acceleration-structure.h"
#include "vulkan/vk-shader-object-layout.h"
#include "vulkan/vk-shader-program.h"
#endif

#include <cstring>
#include <string>
#include <vector>

using namespace rhi;
using namespace rhi::testing;

// Descriptor heaps (docs/vulkan-descriptor-heap.md): device setup, the heap allocators and the
// descriptors cached on resources. Binding through heaps is covered by running the whole suite
// with -vk-descriptor-heap and by the binding tests at the end of this file.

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
    // The device's heaps must also fit the bindless descriptors (BindlessDesc defaults).
    const uint32_t kDeviceResourceSlots = 16 * 1024;
    const uint32_t kDeviceSamplerSlots = 2048;
    ComPtr<IDevice> heapDevice = createVulkanDevice(ctx, true, kDeviceResourceSlots, kDeviceSamplerSlots);
    vk::DeviceImpl* vkDevice = getVulkanDevice(heapDevice);
    if (!vkDevice->m_descriptorHeapEnabled)
        SKIP("VK_EXT_descriptor_heap is not available");

    REQUIRE(vkDevice->m_descriptorHeapManager != nullptr);
    const auto& props = vkDevice->m_api.m_descriptorHeapProperties;
    vk::DescriptorHeap* resourceHeap = vkDevice->m_descriptorHeapManager->getResourceHeap();
    vk::DescriptorHeap* samplerHeap = vkDevice->m_descriptorHeapManager->getSamplerHeap();

    // The device's heaps also hold the bindless descriptors, so the allocator and arena checks
    // use a separate heap with the same parameters as the device's resource heap.
    vk::DescriptorHeap::Desc testHeapDesc;
    testHeapDesc.slotCount = kResourceSlots;
    testHeapDesc.slotSize = resourceHeap->getSlotSize();
    testHeapDesc.alignment = props.resourceHeapAlignment;
    testHeapDesc.reservedRangeAlignment = max(props.imageDescriptorAlignment, props.bufferDescriptorAlignment);
    testHeapDesc.reservedRangeSize = props.minResourceHeapReservedRange;
    RefPtr<vk::DescriptorHeap> testHeap;
    REQUIRE_CALL(vk::DescriptorHeap::create(vkDevice, testHeapDesc, testHeap.writeRef()));

    SUBCASE("heap layout")
    {
        CHECK(resourceHeap->getSlotCount() == kDeviceResourceSlots);
        CHECK(samplerHeap->getSlotCount() == kDeviceSamplerSlots);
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
        vk::DescriptorHeap::Allocation a = testHeap->allocate(10);
        vk::DescriptorHeap::Allocation b = testHeap->allocate(20);
        REQUIRE(a.isValid());
        REQUIRE(b.isValid());
        CHECK(a.range.count == 10);
        CHECK(b.range.count == 20);
        // Disjoint ranges.
        CHECK(
            (a.range.firstSlot + a.range.count <= b.range.firstSlot ||
             b.range.firstSlot + b.range.count <= a.range.firstSlot)
        );
        CHECK(a.range.hostAddress == testHeap->getSlotHostAddress(a.range.firstSlot));
        CHECK(a.range.firstSlot + a.range.count <= testHeap->getSlotCount());

        // More than the heap holds fails; freeing makes space available again.
        CHECK(!testHeap->allocate(kResourceSlots).isValid());
        testHeap->free(a);
        testHeap->free(b);
        vk::DescriptorHeap::Allocation all = testHeap->allocate(kResourceSlots);
        CHECK(all.isValid());
        CHECK(!testHeap->allocate(1).isValid());
        testHeap->free(all);
    }

    SUBCASE("arena")
    {
        {
            vk::DescriptorHeapArena arena;
            arena.init(testHeap, 64);
            vk::DescriptorHeapRange r0 = arena.allocate(10);
            vk::DescriptorHeapRange r1 = arena.allocate(10);
            REQUIRE(r0.isValid());
            REQUIRE(r1.isValid());
            // Tables are allocated linearly within a chunk.
            CHECK(r1.firstSlot == r0.firstSlot + 10);
            CHECK(r1.hostAddress == testHeap->getSlotHostAddress(r1.firstSlot));
            // A table that does not fit the rest of the chunk starts a new, large enough chunk.
            vk::DescriptorHeapRange r2 = arena.allocate(100);
            REQUIRE(r2.isValid());
            CHECK(r2.count == 100);
            // A table larger than the heap fails cleanly.
            CHECK(!arena.allocate(kResourceSlots + 1).isValid());

            // Reset returns all chunks to the heap.
            arena.reset();
            vk::DescriptorHeap::Allocation all = testHeap->allocate(kResourceSlots);
            CHECK(all.isValid());
            testHeap->free(all);

            // The destructor also returns the chunks.
            CHECK(arena.allocate(500).isValid());
        }
        vk::DescriptorHeap::Allocation all = testHeap->allocate(kResourceSlots);
        CHECK(all.isValid());
        testHeap->free(all);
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

// Binding through descriptor heaps (Phase 4 of docs/vulkan-descriptor-heap.md).

static vk::RootShaderObjectLayoutImpl* getRootLayout(IShaderProgram* program)
{
    return static_cast<vk::ShaderProgramImpl*>(program)->m_rootShaderObjectLayout;
}

static ComPtr<IBuffer> createUintBuffer(IDevice* heapDevice, const std::vector<uint32_t>& data, bool writable)
{
    BufferDesc desc = {};
    desc.size = data.size() * sizeof(uint32_t);
    desc.elementSize = sizeof(uint32_t);
    desc.usage = BufferUsage::ShaderResource | BufferUsage::CopySource | BufferUsage::CopyDestination;
    if (writable)
        desc.usage |= BufferUsage::UnorderedAccess;
    ComPtr<IBuffer> buffer;
    REQUIRE_CALL(heapDevice->createBuffer(desc, data.data(), buffer.writeRef()));
    return buffer;
}

static std::vector<uint32_t> readUintBuffer(IDevice* heapDevice, IBuffer* buffer, size_t count)
{
    ComPtr<ISlangBlob> blob;
    REQUIRE_CALL(heapDevice->readBuffer(buffer, 0, count * sizeof(uint32_t), blob.writeRef()));
    const uint32_t* data = static_cast<const uint32_t*>(blob->getBufferPointer());
    return std::vector<uint32_t>(data, data + count);
}

// Every kind of binding a compute program can have, bound through heap tables: a texture and a
// sampler and a buffer array in a parameter block (its own set and tables), a combined image
// sampler, the uniform data of the parameter block and of the global scope (uniform buffer
// descriptors written per bind) and entry point uniforms (push constants next to the table
// indices in push data). Several binds per command buffer and several command buffers check
// that tables are allocated per bind and that arenas are reused after a reset.
GPU_TEST_CASE("vulkan-descriptor-heap-binding", Vulkan | DontCreateDevice)
{
    ComPtr<IDevice> heapDevice = createVulkanDevice(ctx, true);
    if (!getVulkanDevice(heapDevice)->m_descriptorHeapEnabled)
        SKIP("VK_EXT_descriptor_heap is not available");

    const char* source = R"(
        struct Params
        {
            Texture2D<float4> tex;
            SamplerState samp;
            StructuredBuffer<uint> inputs[3];
            uint scale;
        };
        ParameterBlock<Params> params;
        Sampler2D combined;
        uniform uint globalValue;
        RWStructuredBuffer<uint> output;

        [shader("compute")]
        [numthreads(1, 1, 1)]
        void computeMain(uniform uint pushValue, uniform uint outputOffset)
        {
            uint base = outputOffset * 6;
            output[base + 0] = params.inputs[0][0] + params.inputs[1][0] * 10 + params.inputs[2][0] * 100;
            output[base + 1] = params.scale;
            output[base + 2] = pushValue;
            output[base + 3] = globalValue;
            output[base + 4] = uint(params.tex.SampleLevel(params.samp, float2(0.5, 0.5), 0).x);
            output[base + 5] = uint(combined.SampleLevel(float2(0.5, 0.5), 0).y);
        }
    )";
    ComPtr<IShaderProgram> program;
    REQUIRE_CALL(loadComputeProgramFromSource(heapDevice, source, program.writeRef()));
    vk::RootShaderObjectLayoutImpl* layout = getRootLayout(program);
    REQUIRE(layout->usesDescriptorHeap());
    CHECK(layout->m_pipelineLayout == VK_NULL_HANDLE);
    CHECK(!layout->m_heapTableIndicesIndirect);

    ComputePipelineDesc pipelineDesc = {};
    pipelineDesc.program = program;
    ComPtr<IComputePipeline> pipeline;
    REQUIRE_CALL(heapDevice->createComputePipeline(pipelineDesc, pipeline.writeRef()));

    TextureDesc textureDesc = {};
    textureDesc.type = TextureType::Texture2D;
    textureDesc.format = Format::RGBA32Float;
    textureDesc.size = {1, 1, 1};
    textureDesc.usage = TextureUsage::ShaderResource | TextureUsage::CopyDestination;
    const float texel[4] = {7.f, 9.f, 0.f, 0.f};
    SubresourceData textureData = {texel, sizeof(texel), 0};
    ComPtr<ITexture> texture;
    REQUIRE_CALL(heapDevice->createTexture(textureDesc, &textureData, texture.writeRef()));
    ComPtr<ISampler> sampler;
    REQUIRE_CALL(heapDevice->createSampler(SamplerDesc{}, sampler.writeRef()));

    ComPtr<IBuffer> inputs[3] = {
        createUintBuffer(heapDevice, {1}, false),
        createUintBuffer(heapDevice, {2}, false),
        createUintBuffer(heapDevice, {3}, false),
    };

    const uint32_t kDispatchCount = 3;
    ComPtr<ICommandQueue> queue = heapDevice->getQueue(QueueType::Graphics);
    for (uint32_t submit = 0; submit < 3; ++submit)
    {
        CAPTURE(submit);
        ComPtr<IBuffer> output = createUintBuffer(heapDevice, std::vector<uint32_t>(6 * kDispatchCount, 0), true);

        ComPtr<ICommandEncoder> encoder = queue->createCommandEncoder();
        IComputePassEncoder* pass = encoder->beginComputePass();
        for (uint32_t i = 0; i < kDispatchCount; ++i)
        {
            IShaderObject* rootObject = pass->bindPipeline(pipeline);
            ShaderCursor cursor(rootObject);
            ShaderCursor params = cursor["params"];
            REQUIRE_CALL(params["tex"].setBinding(texture));
            REQUIRE_CALL(params["samp"].setBinding(sampler));
            for (uint32_t j = 0; j < 3; ++j)
                REQUIRE_CALL(params["inputs"][j].setBinding(inputs[j]));
            REQUIRE_CALL(params["scale"].setData(uint32_t(100 + submit * 10 + i)));
            REQUIRE_CALL(cursor["combined"].setBinding(Binding(texture, sampler)));
            REQUIRE_CALL(cursor["globalValue"].setData(uint32_t(200 + submit * 10 + i)));
            REQUIRE_CALL(cursor["output"].setBinding(output));
            ShaderCursor entryPoint(rootObject->getEntryPoint(0));
            REQUIRE_CALL(entryPoint["pushValue"].setData(uint32_t(300 + submit * 10 + i)));
            REQUIRE_CALL(entryPoint["outputOffset"].setData(i));
            pass->dispatchCompute(1, 1, 1);
        }
        pass->end();
        REQUIRE_CALL(queue->submit(encoder->finish()));
        REQUIRE_CALL(queue->waitOnHost());

        std::vector<uint32_t> result = readUintBuffer(heapDevice, output, 6 * kDispatchCount);
        for (uint32_t i = 0; i < kDispatchCount; ++i)
        {
            CAPTURE(i);
            CHECK_EQ(result[i * 6 + 0], 321u);
            CHECK_EQ(result[i * 6 + 1], 100 + submit * 10 + i);
            CHECK_EQ(result[i * 6 + 2], 300 + submit * 10 + i);
            CHECK_EQ(result[i * 6 + 3], 200 + submit * 10 + i);
            CHECK_EQ(result[i * 6 + 4], 7u);
            CHECK_EQ(result[i * 6 + 5], 9u);
        }
    }
}

// If the push constants leave no room for the table indices in push data, the indices move to
// a transient buffer and push data holds its address (HEAP_WITH_INDIRECT_INDEX, D4).
GPU_TEST_CASE("vulkan-descriptor-heap-push-data-overflow", Vulkan | DontCreateDevice)
{
    ComPtr<IDevice> heapDevice = createVulkanDevice(ctx, true);
    vk::DeviceImpl* vkDevice = getVulkanDevice(heapDevice);
    if (!vkDevice->m_descriptorHeapEnabled)
        SKIP("VK_EXT_descriptor_heap is not available");

    // Five tables (the global set and four parameter blocks) need 20 bytes of table indices;
    // leave 16 bytes after the push constants, enough for the 8-byte address only.
    const uint32_t maxPushDataSize = uint32_t(vkDevice->m_api.m_descriptorHeapProperties.maxPushDataSize);
    const uint32_t pushConstantCount = (maxPushDataSize - 16) / sizeof(uint32_t);
    if (pushConstantCount * sizeof(uint32_t) > vkDevice->m_api.m_deviceProperties.limits.maxPushConstantsSize)
        SKIP("push constants are limited to less than the push data size");

    std::string source = R"(
        struct Block { StructuredBuffer<uint> buffer; };
        ParameterBlock<Block> b0;
        ParameterBlock<Block> b1;
        ParameterBlock<Block> b2;
        ParameterBlock<Block> b3;
        RWStructuredBuffer<uint> output;
        static const uint kCount = )" +
                         std::to_string(pushConstantCount) + R"(;

        [shader("compute")]
        [numthreads(1, 1, 1)]
        void computeMain(uniform uint data[kCount])
        {
            output[0] = b0.buffer[0] + b1.buffer[0] * 10 + b2.buffer[0] * 100 + b3.buffer[0] * 1000;
            output[1] = data[0];
            output[2] = data[kCount - 1];
        }
    )";
    ComPtr<IShaderProgram> program;
    REQUIRE_CALL(loadComputeProgramFromSource(heapDevice, source, program.writeRef()));
    vk::RootShaderObjectLayoutImpl* layout = getRootLayout(program);
    REQUIRE(layout->usesDescriptorHeap());
    CHECK_EQ(layout->m_heapTableIndexCount, 5u);
    CHECK(layout->m_heapTableIndicesIndirect);
    CHECK(layout->m_pushDataSize <= maxPushDataSize);

    ComputePipelineDesc pipelineDesc = {};
    pipelineDesc.program = program;
    ComPtr<IComputePipeline> pipeline;
    REQUIRE_CALL(heapDevice->createComputePipeline(pipelineDesc, pipeline.writeRef()));

    ComPtr<IBuffer> buffers[4] = {
        createUintBuffer(heapDevice, {1}, false),
        createUintBuffer(heapDevice, {2}, false),
        createUintBuffer(heapDevice, {3}, false),
        createUintBuffer(heapDevice, {4}, false),
    };
    ComPtr<IBuffer> output = createUintBuffer(heapDevice, {0, 0, 0}, true);
    std::vector<uint32_t> data(pushConstantCount);
    for (uint32_t i = 0; i < pushConstantCount; ++i)
        data[i] = 1000 + i;

    ComPtr<ICommandQueue> queue = heapDevice->getQueue(QueueType::Graphics);
    ComPtr<ICommandEncoder> encoder = queue->createCommandEncoder();
    IComputePassEncoder* pass = encoder->beginComputePass();
    IShaderObject* rootObject = pass->bindPipeline(pipeline);
    ShaderCursor cursor(rootObject);
    const char* blocks[] = {"b0", "b1", "b2", "b3"};
    for (uint32_t i = 0; i < 4; ++i)
        REQUIRE_CALL(cursor[blocks[i]]["buffer"].setBinding(buffers[i]));
    REQUIRE_CALL(cursor["output"].setBinding(output));
    REQUIRE_CALL(
        ShaderCursor(rootObject->getEntryPoint(0))["data"].setData(data.data(), data.size() * sizeof(uint32_t))
    );
    pass->dispatchCompute(1, 1, 1);
    pass->end();
    REQUIRE_CALL(queue->submit(encoder->finish()));
    REQUIRE_CALL(queue->waitOnHost());

    std::vector<uint32_t> result = readUintBuffer(heapDevice, output, 3);
    CHECK_EQ(result[0], 4321u);
    CHECK_EQ(result[1], 1000u);
    CHECK_EQ(result[2], 1000u + pushConstantCount - 1);
}

// Compute programs bind through heaps while render programs still bind through descriptor sets
// (until Phase 5). Binding either invalidates the other, so a command buffer that alternates
// between them must bind the heaps again after a draw.
GPU_TEST_CASE("vulkan-descriptor-heap-mixed-binding-models", Vulkan | DontCreateDevice)
{
    ComPtr<IDevice> heapDevice = createVulkanDevice(ctx, true);
    if (!getVulkanDevice(heapDevice)->m_descriptorHeapEnabled)
        SKIP("VK_EXT_descriptor_heap is not available");

    const char* computeSource = R"(
        Texture2D<float4> tex;
        RWStructuredBuffer<uint> output;

        [shader("compute")]
        [numthreads(1, 1, 1)]
        void computeMain(uniform uint index, uniform uint value)
        {
            output[index] = value + uint(tex.Load(int3(0, 0, 0)).x * 255.0 + 0.5);
        }
    )";
    const char* renderSource = R"(
        StructuredBuffer<float4> colors;

        [shader("vertex")]
        float4 vertexMain(uint vertexID : SV_VertexID) : SV_Position
        {
            float2 uv = float2((vertexID << 1) & 2, vertexID & 2);
            return float4(uv * 2.0 - 1.0, 0.0, 1.0);
        }

        [shader("fragment")]
        float4 fragmentMain(uniform float scale) : SV_Target
        {
            return colors[0] * scale;
        }
    )";
    ComPtr<IShaderProgram> computeProgram;
    REQUIRE_CALL(loadComputeProgramFromSource(heapDevice, computeSource, computeProgram.writeRef()));
    REQUIRE(getRootLayout(computeProgram)->usesDescriptorHeap());
    ComPtr<IShaderProgram> renderProgram;
    REQUIRE_CALL(
        loadRenderProgramFromSource(heapDevice, renderSource, "vertexMain", "fragmentMain", renderProgram.writeRef())
    );
    REQUIRE(!getRootLayout(renderProgram)->usesDescriptorHeap());

    ComputePipelineDesc computeDesc = {};
    computeDesc.program = computeProgram;
    ComPtr<IComputePipeline> computePipeline;
    REQUIRE_CALL(heapDevice->createComputePipeline(computeDesc, computePipeline.writeRef()));

    ColorTargetDesc target = {};
    target.format = Format::RGBA8Unorm;
    RenderPipelineDesc renderDesc = {};
    renderDesc.program = renderProgram;
    renderDesc.targetCount = 1;
    renderDesc.targets = &target;
    ComPtr<IRenderPipeline> renderPipeline;
    REQUIRE_CALL(heapDevice->createRenderPipeline(renderDesc, renderPipeline.writeRef()));

    TextureDesc textureDesc = {};
    textureDesc.size = {1, 1, 1};
    textureDesc.format = target.format;
    textureDesc.usage = TextureUsage::RenderTarget | TextureUsage::ShaderResource;
    ComPtr<ITexture> colorTarget;
    REQUIRE_CALL(heapDevice->createTexture(textureDesc, nullptr, colorTarget.writeRef()));

    const float color[4] = {1.f, 0.f, 0.f, 1.f};
    BufferDesc colorsDesc = {};
    colorsDesc.size = sizeof(color);
    colorsDesc.elementSize = sizeof(color);
    colorsDesc.usage = BufferUsage::ShaderResource;
    ComPtr<IBuffer> colors;
    REQUIRE_CALL(heapDevice->createBuffer(colorsDesc, color, colors.writeRef()));
    ComPtr<IBuffer> output = createUintBuffer(heapDevice, {0, 0}, true);

    ComPtr<ICommandQueue> queue = heapDevice->getQueue(QueueType::Graphics);
    ComPtr<ICommandEncoder> encoder = queue->createCommandEncoder();

    auto dispatch = [&](uint32_t index, uint32_t value)
    {
        IComputePassEncoder* pass = encoder->beginComputePass();
        IShaderObject* rootObject = pass->bindPipeline(computePipeline);
        ShaderCursor cursor(rootObject);
        REQUIRE_CALL(cursor["tex"].setBinding(colorTarget));
        REQUIRE_CALL(cursor["output"].setBinding(output));
        ShaderCursor entryPoint(rootObject->getEntryPoint(0));
        REQUIRE_CALL(entryPoint["index"].setData(index));
        REQUIRE_CALL(entryPoint["value"].setData(value));
        pass->dispatchCompute(1, 1, 1);
        pass->end();
    };

    // Heaps, then descriptor sets and push constants, then heaps again.
    dispatch(0, 1000);
    {
        RenderPassColorAttachment attachment = {};
        attachment.view = colorTarget->getDefaultView();
        attachment.loadOp = LoadOp::Clear;
        RenderPassDesc passDesc = {};
        passDesc.colorAttachments = &attachment;
        passDesc.colorAttachmentCount = 1;
        IRenderPassEncoder* pass = encoder->beginRenderPass(passDesc);
        IShaderObject* rootObject = pass->bindPipeline(renderPipeline);
        REQUIRE_CALL(ShaderCursor(rootObject)["colors"].setBinding(colors));
        REQUIRE_CALL(ShaderCursor(rootObject->getEntryPoint(1))["scale"].setData(1.f));
        RenderState state = {};
        state.viewports[0] = Viewport::fromSize(1, 1);
        state.viewportCount = 1;
        state.scissorRects[0] = ScissorRect::fromSize(1, 1);
        state.scissorRectCount = 1;
        pass->setRenderState(state);
        DrawArguments draw = {};
        draw.vertexCount = 3;
        pass->draw(draw);
        pass->end();
    }
    dispatch(1, 2000);

    REQUIRE_CALL(queue->submit(encoder->finish()));
    REQUIRE_CALL(queue->waitOnHost());

    std::vector<uint32_t> result = readUintBuffer(heapDevice, output, 2);
    // The first dispatch reads the texture before the draw (its initial content is undefined,
    // so only the second dispatch's value is checked exactly).
    CHECK(result[0] >= 1000u);
    CHECK_EQ(result[1], 2255u);
}

#endif // SLANG_RHI_ENABLE_VULKAN
