#pragma once

#include "vk-base.h"
#include "vk-shader-object-layout.h"
#include "../transient-buffer-heap.h"

#include "core/short_vector.h"

#include <type_traits>
#include <vector>

namespace rhi::vk {

/// Builds the binding data for one bind of a root shader object.
///
/// The traversal of the shader object is shared between the two binding models; `Writer`
/// writes the descriptors: `DescriptorSetWriter` into descriptor sets, `DescriptorHeapWriter`
/// into descriptor heap tables (see docs/vulkan-descriptor-heap.md, D8).
template<typename Writer>
struct BindingDataBuilderT
{
    using SetHandle = typename Writer::SetHandle;
    static constexpr bool kUseDescriptorHeap = std::is_same_v<Writer, DescriptorHeapWriter>;

    DeviceImpl* m_device;
    ArenaAllocator* m_allocator;
    BindingCache* m_bindingCache;
    BindingDataImpl* m_bindingData;
    TransientBufferArena* m_constantBufferArena;
    /// Only used with descriptor sets.
    DescriptorSetAllocator* m_descriptorSetAllocator = nullptr;
    Writer* m_writer;
    bool m_useExplicitDescriptorSets = false;

    /// The sets (descriptor sets or heap tables) of this bind, indexed by set number.
    SetHandle* m_sets = nullptr;
    uint32_t m_setCount = 0;

    /// Heap mode: the root layout and the table index array of this bind.
    RootShaderObjectLayoutImpl* m_rootLayout = nullptr;
    uint32_t* m_tableIndices = nullptr;

    // TODO remove
    std::span<const VkPushConstantRange> m_pushConstantRanges;


    /// Bind this object as a root shader object
    Result bindAsRoot(
        RootShaderObject* shaderObject,
        RootShaderObjectLayoutImpl* specializedLayout,
        BindingDataImpl*& outBindingData
    );

    /// Bind this shader object as an entry point
    Result bindAsEntryPoint(
        ShaderObject* shaderObject,
        const BindingOffset& inOffset,
        EntryPointLayout* specializedLayout,
        uint32_t entryPointIndex
    );

    /// Bind this object as a `PushConstantBuffer<X>`.
    Result bindAsPushConstantBuffer(
        ShaderObject* shaderObject,
        const BindingOffset& inOffset,
        ShaderObjectLayoutImpl* specializedLayout
    );

    /// Bind the ordinary data buffer if needed.
    Result bindOrdinaryDataBufferIfNeeded(
        ShaderObject* shaderObject,
        BindingOffset& ioOffset,
        ShaderObjectLayoutImpl* specializedLayout
    );

    /// Bind this shader object as a "value"
    ///
    /// This is the mode used for binding sub-objects for existential-type
    /// fields, and is also used as part of the implementation of the
    /// parameter-block and constant-buffer cases.
    ///
    Result bindAsValue(
        ShaderObject* shaderObject,
        const BindingOffset& offset,
        ShaderObjectLayoutImpl* specializedLayout
    );

    /// Allocate the descriptor sets needed for binding this object (but not nested parameter
    /// blocks)
    Result allocateDescriptorSets(
        ShaderObject* shaderObject,
        const BindingOffset& offset,
        ShaderObjectLayoutImpl* specializedLayout
    );

    /// Bind this object as a `ParameterBlock<X>`.
    Result bindAsParameterBlock(
        ShaderObject* shaderObject,
        const BindingOffset& inOffset,
        ShaderObjectLayoutImpl* specializedLayout
    );

    /// Bind this object as a `ConstantBuffer<X>`.
    Result bindAsConstantBuffer(
        ShaderObject* shaderObject,
        const BindingOffset& inOffset,
        ShaderObjectLayoutImpl* specializedLayout
    );

    /// Heap mode: assemble the push data from the push constants and the table indices.
    Result writePushData();
};

using DescriptorSetBindingDataBuilder = BindingDataBuilderT<DescriptorSetWriter>;
using DescriptorHeapBindingDataBuilder = BindingDataBuilderT<DescriptorHeapWriter>;

struct BindingDataImpl : BindingData
{
public:
    struct BufferState
    {
        BufferImpl* buffer;
        ResourceState state;
    };
    struct TextureState
    {
        TextureViewImpl* textureView;
        ResourceState state;
    };
    /// Entry point data for copying to shader binding table (ray tracing)
    struct EntryPointData
    {
        // Host memory pointer to entry point uniform data
        void* data;
        // Size of the data in bytess
        size_t size;
    };

    /// Required buffer states.
    BufferState* bufferStates;
    uint32_t bufferStateCapacity;
    uint32_t bufferStateCount;
    /// Required texture states.
    TextureState* textureStates;
    uint32_t textureStateCapacity;
    uint32_t textureStateCount;

    /// Pipeline layout.
    VkPipelineLayout pipelineLayout;

    /// Descriptor sets.
    VkDescriptorSet* descriptorSets;
    uint32_t descriptorSetCount;

    /// Push constants.
    VkPushConstantRange* pushConstantRanges;
    void** pushConstantData;
    uint32_t pushConstantCount;

    /// True if the program binds through descriptor heaps. Then `descriptorSetCount` and
    /// `pushConstantCount` are 0 and everything is in `pushData`: the push constants followed
    /// by the descriptor table indices (or their address), see docs/vulkan-descriptor-heap.md, D4.
    bool useDescriptorHeap;
    void* pushData;
    uint32_t pushDataSize;

    /// Entry point data (for ray tracing SBT).
    EntryPointData* entryPointData;
    uint32_t entryPointCount;
};

struct BindingCache
{
    std::vector<BindingDataImpl*> bindingData;

    void reset() { bindingData.clear(); }
};

} // namespace rhi::vk
