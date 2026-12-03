#pragma once

#include "vk-base.h"

#include "core/offset-allocator.h"

#include <memory>
#include <mutex>
#include <vector>

namespace rhi::vk {

// Descriptor heaps (VK_EXT_descriptor_heap), see docs/vulkan-descriptor-heap.md.
//
// A heap is a host-visible buffer divided into fixed-size descriptor slots, followed by the range
// that is reserved for the implementation. Slot indices are absolute (counted from the start of
// the heap), so the same index works for mapped descriptor tables and for direct heap indexing.

/// The bytes of one descriptor, as written to a heap slot (design decision D6).
/// Resources cache these so that binding is a copy into the heap.
struct HeapDescriptor
{
    /// Upper bound of all descriptor sizes in the specification (buffer descriptors, 128 bytes).
    /// DescriptorHeapManager checks that the device's slot sizes fit.
    static constexpr uint32_t kMaxSize = 128;
    uint8_t data[kMaxSize];
};

/// A range of consecutive slots in a descriptor heap.
struct DescriptorHeapRange
{
    /// Index of the first slot, counted from the start of the heap.
    uint32_t firstSlot = 0;
    /// Number of slots in the range.
    uint32_t count = 0;
    /// Host address of the first slot in the mapped heap memory.
    uint8_t* hostAddress = nullptr;

    bool isValid() const { return hostAddress != nullptr; }
};

class DescriptorHeap : public RefObject
{
public:
    struct Desc
    {
        /// Number of slots available to the application.
        uint32_t slotCount = 0;
        /// Size of each slot in bytes.
        uint32_t slotSize = 0;
        /// Required alignment of the heap's device address.
        VkDeviceSize alignment = 1;
        /// Alignment of the reserved range offset.
        VkDeviceSize reservedRangeAlignment = 1;
        /// Size of the range reserved for the implementation.
        VkDeviceSize reservedRangeSize = 0;
        /// Maximum number of live allocations (persistent ranges and arena chunks).
        uint32_t maxAllocations = 16 * 1024;
    };

    /// A range allocated from the heap, released with `free()`.
    struct Allocation
    {
        DescriptorHeapRange range;
        OffsetAllocator::Allocation allocation;

        bool isValid() const { return range.isValid(); }
    };

    static Result create(DeviceImpl* device, const Desc& desc, DescriptorHeap** outHeap);

    ~DescriptorHeap();

    /// Allocate `count` consecutive slots. Returns an invalid allocation if the heap is exhausted.
    /// Thread-safe.
    Allocation allocate(uint32_t count);

    /// Free an allocation. Thread-safe.
    void free(const Allocation& allocation);

    uint32_t getSlotCount() const { return m_slotCount; }
    uint32_t getSlotSize() const { return m_slotSize; }
    VkDeviceAddress getDeviceAddress() const { return m_deviceAddress; }
    uint8_t* getSlotHostAddress(uint32_t slot) const { return m_hostAddress + size_t(slot) * m_slotSize; }

    /// Bind info for vkCmdBindResourceHeapEXT / vkCmdBindSamplerHeapEXT.
    const VkBindHeapInfoEXT& getBindInfo() const { return m_bindInfo; }

private:
    DescriptorHeap(DeviceImpl* device, const Desc& desc);
    Result init(const Desc& desc);

    DeviceImpl* m_device;
    uint32_t m_slotCount;
    uint32_t m_slotSize;
    VkBuffer m_buffer = VK_NULL_HANDLE;
    VmaAllocation m_allocation = VK_NULL_HANDLE;
    uint8_t* m_hostAddress = nullptr;
    VkDeviceAddress m_deviceAddress = 0;
    VkBindHeapInfoEXT m_bindInfo = {VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT};
    std::mutex m_mutex;
    OffsetAllocator m_allocator;
};

/// Linear allocator for the descriptor tables recorded into one command buffer.
/// Allocates chunks from a DescriptorHeap and sub-allocates tables from them. `reset()` returns
/// the chunks to the heap and must only be called once the command buffer has completed.
class DescriptorHeapArena
{
public:
    ~DescriptorHeapArena();

    void init(DescriptorHeap* heap, uint32_t chunkSize);

    bool isInitialized() const { return m_heap != nullptr; }

    /// Allocate `count` consecutive slots. Returns an invalid range if the heap is exhausted.
    DescriptorHeapRange allocate(uint32_t count);

    /// Return all chunks to the heap.
    void reset();

private:
    DescriptorHeap* m_heap = nullptr;
    uint32_t m_chunkSize = 0;
    std::vector<DescriptorHeap::Allocation> m_chunks;
    uint32_t m_currentChunkOffset = 0;
    uint32_t m_currentChunkSpace = 0;
};

/// Owns the resource and sampler descriptor heaps of a device that uses descriptor heaps.
class DescriptorHeapManager : public RefObject
{
public:
    /// Like D3D12's shader-visible heap (1M descriptors). Command buffers keep their tables
    /// until they are retired, so the heap must hold the tables of all command buffers in flight.
    static constexpr uint32_t kDefaultResourceSlotCount = 1024 * 1024;
    static constexpr uint32_t kDefaultSamplerSlotCount = 4096;
    /// Arena chunk sizes (slots) for per-command-buffer descriptor tables.
    static constexpr uint32_t kResourceArenaChunkSize = 1024;
    static constexpr uint32_t kSamplerArenaChunkSize = 64;

    /// `requestedResourceSlotCount` and `requestedSamplerSlotCount` of 0 select the defaults.
    /// Both are clamped to the device limits.
    /// `defaultSamplerInfo` describes the sampler used for empty sampler slots.
    static Result create(
        DeviceImpl* device,
        uint32_t requestedResourceSlotCount,
        uint32_t requestedSamplerSlotCount,
        const VkSamplerCreateInfo& defaultSamplerInfo,
        DescriptorHeapManager** outManager
    );

    DescriptorHeap* getResourceHeap() const { return m_resourceHeap; }
    DescriptorHeap* getSamplerHeap() const { return m_samplerHeap; }

    // Descriptor writing (vkWriteResourceDescriptorsEXT / vkWriteSamplerDescriptorsEXT).
    // Resource descriptors are written with the resource heap's slot size, sampler descriptors
    // with the sampler heap's slot size.

    /// Uniform or storage buffer.
    Result writeBufferDescriptor(
        VkDescriptorType type,
        VkDeviceAddress address,
        VkDeviceSize size,
        HeapDescriptor& outDescriptor
    );
    /// Uniform or storage texel buffer.
    Result writeTexelBufferDescriptor(
        VkDescriptorType type,
        VkFormat format,
        VkDeviceAddress address,
        VkDeviceSize size,
        HeapDescriptor& outDescriptor
    );
    /// Sampled or storage image.
    Result writeImageDescriptor(
        VkDescriptorType type,
        const VkImageViewCreateInfo& viewInfo,
        VkImageLayout layout,
        HeapDescriptor& outDescriptor
    );
    Result writeAccelerationStructureDescriptor(
        VkDeviceAddress address,
        VkDeviceSize size,
        HeapDescriptor& outDescriptor
    );
    Result writeSamplerDescriptor(const VkSamplerCreateInfo& samplerInfo, HeapDescriptor& outDescriptor);

    /// Descriptor for an empty slot of the given type. With the robustness2 nullDescriptor
    /// feature this is a null descriptor; otherwise the bytes are zero and must not be accessed.
    /// For samplers, it is the device's default sampler (as in descriptor set mode).
    const HeapDescriptor& getNullDescriptor(VkDescriptorType type) const;

    /// True if null descriptors are real null descriptors (robustness2 nullDescriptor).
    bool hasNullDescriptors() const { return m_hasNullDescriptors; }

private:
    Result initNullDescriptors(const VkSamplerCreateInfo& defaultSamplerInfo);
    Result writeResourceDescriptor(const VkResourceDescriptorInfoEXT& info, HeapDescriptor& outDescriptor);

    DeviceImpl* m_device = nullptr;
    RefPtr<DescriptorHeap> m_resourceHeap;
    RefPtr<DescriptorHeap> m_samplerHeap;
    bool m_hasNullDescriptors = false;

    enum NullDescriptorIndex
    {
        kNullSampledImage,
        kNullStorageImage,
        kNullUniformTexelBuffer,
        kNullStorageTexelBuffer,
        kNullUniformBuffer,
        kNullStorageBuffer,
        kNullAccelerationStructure,
        kNullSampler,
        kNullDescriptorCount,
    };
    HeapDescriptor m_nullDescriptors[kNullDescriptorCount] = {};
};

} // namespace rhi::vk
