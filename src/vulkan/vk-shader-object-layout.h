#pragma once

#include "vk-base.h"
#include "core/static_vector.h"

#include <atomic>
#include <map>
#include <vector>

namespace rhi {
struct SyntheticResourceBindingRecord;
struct SyntheticBindingLocation;
class SyntheticResourceBindingState;
} // namespace rhi

namespace rhi::vk {

enum
{
    kMaxDescriptorSets = 32,
};

// In order to bind shader parameters to the correct locations, we need to
// be able to describe those locations. Most shader parameters in Vulkan
// simply consume a single `binding`, but we also need to deal with
// parameters that represent push-constant ranges.
//
// In more complex cases we might be binding an entire "sub-object" like
// a parameter block, an entry point, etc. For the general case, we need
// to be able to represent a composite offset that includes offsets for
// each of the cases that Vulkan supports.

/// A "simple" binding offset that records `binding`, `set`, etc. offsets
struct SimpleBindingOffset
{
    /// An offset in GLSL/SPIR-V `binding`s
    uint32_t binding = 0;

    /// The descriptor `set` that the `binding` field should be understood as an index into
    uint32_t bindingSet = 0;

    /// Register-space offset for nested parameter blocks, independent of descriptor bindings.
    uint64_t space = 0;

    /// The offset in push-constant ranges (not bytes)
    uint32_t pushConstantRange = 0;

    /// Create a default (zero) offset
    SimpleBindingOffset() {}

    /// Create an offset based on offset information in the given Slang `varLayout`
    SimpleBindingOffset(slang::VariableLayoutReflection* varLayout)
    {
        if (varLayout)
        {
            space = varLayout->getOffset(SLANG_PARAMETER_CATEGORY_SUB_ELEMENT_REGISTER_SPACE);
            bindingSet = (uint32_t)varLayout->getBindingSpace(SLANG_PARAMETER_CATEGORY_DESCRIPTOR_TABLE_SLOT);
            binding = (uint32_t)varLayout->getOffset(SLANG_PARAMETER_CATEGORY_DESCRIPTOR_TABLE_SLOT);
            pushConstantRange = (uint32_t)varLayout->getOffset(SLANG_PARAMETER_CATEGORY_PUSH_CONSTANT_BUFFER);
        }
    }

    /// Add any values in the given `offset`
    void operator+=(const SimpleBindingOffset& offset)
    {
        space += offset.space;
        binding += offset.binding;
        bindingSet += offset.bindingSet;
        pushConstantRange += offset.pushConstantRange;
    }
};

// While a "simple" binding offset representation will work in many cases,
// once we need to deal with layout for programs with interface-type parameters
// that have been statically specialized.

/// A representation of the offset at which to bind a shader parameter or sub-object
struct BindingOffset : SimpleBindingOffset
{


    /// Create a default (zero) offset
    BindingOffset() {}

    /// Create an offset from a simple offset
    explicit BindingOffset(const SimpleBindingOffset& offset)
        : SimpleBindingOffset(offset)
    {
    }

    /// Create an offset based on offset information in the given Slang `varLayout`
    BindingOffset(slang::VariableLayoutReflection* varLayout)
        : SimpleBindingOffset(varLayout)
    {
    }

    /// Add any values in the given `offset`
    void operator+=(const SimpleBindingOffset& offset) { SimpleBindingOffset::operator+=(offset); }

    /// Add any values in the given `offset`
    void operator+=(const BindingOffset& offset) { SimpleBindingOffset::operator+=(offset); }
};

class ShaderObjectLayoutImpl : public ShaderObjectLayout
{
    using Super = ShaderObjectLayout;

public:
    // A shader object comprises three main kinds of state:
    //
    // * Zero or more bytes of ordinary ("uniform") data
    // * Zero or more *bindings* for textures, buffers, and samplers
    // * Zero or more *sub-objects* representing nested parameter blocks, etc.
    //
    // A shader object *layout* stores information that can be used to
    // organize these different kinds of state and optimize access to them.
    //
    // For example, both texture/buffer/sampler bindings and sub-objects
    // are organized into logical *binding ranges* by the Slang reflection
    // API, and a shader object layout will store information about those
    // ranges in a form that is usable for the Vulkan API:

    struct BindingRangeInfo : Super::BindingRangeInfo
    {
        /// The `binding` offset to apply for this range
        uint32_t bindingOffset;

        /// The `set` offset to apply for this range
        uint32_t setOffset;
    };

    // Sometimes we just want to iterate over the ranges that represent
    // sub-objects while skipping over the others, because sub-object
    // ranges often require extra handling or more state.
    //
    // For that reason we also store pre-computed information about each
    // sub-object range.

    /// Offset information for a sub-object range
    struct SubObjectRangeOffset : BindingOffset
    {
        SubObjectRangeOffset() {}

        SubObjectRangeOffset(slang::VariableLayoutReflection* varLayout)
            : BindingOffset(varLayout)
        {
        }
    };

    /// Stride information for a sub-object range
    struct SubObjectRangeStride : BindingOffset
    {
        SubObjectRangeStride() {}

        SubObjectRangeStride(slang::TypeLayoutReflection* typeLayout)
        {
            space = typeLayout->getSize(SLANG_PARAMETER_CATEGORY_SUB_ELEMENT_REGISTER_SPACE);
        }
    };

    /// Information about a logical binding range as reported by Slang reflection
    struct SubObjectRangeInfo : Super::SubObjectRangeInfo
    {
        /// The layout expected for objects bound to this range (if known)
        RefPtr<ShaderObjectLayoutImpl> layout;

        /// The offset to use when binding the first object in this range
        SubObjectRangeOffset offset;

        /// Stride between consecutive objects in this range
        SubObjectRangeStride stride;

        /// Spaces reserved by the container before nested blocks in its element.
        uint64_t elementSpace = 0;
    };

    struct DescriptorSetInfo
    {
        std::vector<VkDescriptorSetLayoutBinding> vkBindings;
        int32_t space = -1;
        VkDescriptorSetLayout descriptorSetLayout = VK_NULL_HANDLE;
    };

    uint32_t m_slotCount = 0;
    uint32_t m_subObjectCount = 0;

    std::vector<DescriptorSetInfo> m_descriptorSetInfos;
    std::vector<BindingRangeInfo> m_bindingRanges;
    std::vector<SubObjectRangeInfo> m_subObjectRanges;
    std::vector<VkPushConstantRange> m_ownPushConstantRanges;
    uint32_t m_childPushConstantRangeCount = 0;

    uint32_t m_childDescriptorSetCount = 0;
    uint32_t m_totalBindingCount = 0;
    uint32_t m_totalOrdinaryDataSize = 0;

    static Result createForElementType(
        DeviceImpl* device,
        slang::ISession* session,
        slang::TypeLayoutReflection* elementType,
        ShaderObjectLayoutImpl** outLayout
    );

    ~ShaderObjectLayoutImpl();

    /// Get the number of descriptor sets that are allocated for this object itself
    /// (if it needed to be bound as a parameter block).
    ///
    uint32_t getOwnDescriptorSetCount() { return uint32_t(m_descriptorSetInfos.size()); }

    /// Get information about the descriptor sets that would be allocated to
    /// represent this object itself as a parameter block.
    ///
    const std::vector<DescriptorSetInfo>& getOwnDescriptorSets() { return m_descriptorSetInfos; }

    /// Get the number of descriptor sets that would need to be allocated and bound
    /// to represent the children of this object if it were bound as a parameter
    /// block.
    ///
    /// To a first approximation, this is the number of (transitive) children
    /// that are declared as `ParameterBlock<X>`.
    ///
    uint32_t getChildDescriptorSetCount() { return m_childDescriptorSetCount; }

    /// Get the total number of descriptor sets that would need to be allocated and bound
    /// to represent this object and its children (transitively) as a parameter block.
    ///
    virtual uint32_t getTotalDescriptorSetCount() { return getOwnDescriptorSetCount() + getChildDescriptorSetCount(); }

    /// Get the total number of `binding`s required to represent this type and its
    /// (transitive) children.
    ///
    /// Note that this count does *not* include bindings that would be part of child
    /// parameter blocks, nor does it include the binding for an ordinary data buffer,
    /// if one is needed.
    ///
    uint32_t getTotalBindingCount() { return m_totalBindingCount; }

    /// Get the list of push constant ranges required to bind the state of this object itself.
    const std::vector<VkPushConstantRange>& getOwnPushConstantRanges() const { return m_ownPushConstantRanges; }

    /// Get the number of push constant ranges required to bind the state of this object itself.
    uint32_t getOwnPushConstantRangeCount() { return (uint32_t)m_ownPushConstantRanges.size(); }

    /// Get the number of push constant ranges required to bind the state of the (transitive)
    /// children of this object.
    uint32_t getChildPushConstantRangeCount() { return m_childPushConstantRangeCount; }

    /// Get the total number of push constant ranges required to bind the state of this object
    /// and its (transitive) children.
    uint32_t getTotalPushConstantRangeCount()
    {
        return getOwnPushConstantRangeCount() + getChildPushConstantRangeCount();
    }

    uint32_t getTotalOrdinaryDataSize() const { return m_totalOrdinaryDataSize; }

    const std::vector<BindingRangeInfo>& getBindingRanges() { return m_bindingRanges; }

    uint32_t getBindingRangeCount() { return m_bindingRanges.size(); }

    const BindingRangeInfo& getBindingRange(uint32_t index) { return m_bindingRanges[index]; }

    uint32_t getSlotCount() { return m_slotCount; }
    uint32_t getSubObjectCount() { return m_subObjectCount; }

    const SubObjectRangeInfo& getSubObjectRange(uint32_t index) { return m_subObjectRanges[index]; }
    const std::vector<SubObjectRangeInfo>& getSubObjectRanges() { return m_subObjectRanges; }

    DeviceImpl* getDevice();

    slang::TypeReflection* getType() { return m_elementTypeLayout->getType(); }

    // ShaderObjectLayout interface
    virtual uint32_t getSlotCount() const override { return m_slotCount; }
    virtual uint32_t getSubObjectCount() const override { return m_subObjectCount; }

    virtual uint32_t getBindingRangeCount() const override { return m_bindingRanges.size(); }
    virtual const BindingRangeInfo& getBindingRange(uint32_t index) const override { return m_bindingRanges[index]; }

    virtual uint32_t getSubObjectRangeCount() const override { return m_subObjectRanges.size(); }
    virtual const SubObjectRangeInfo& getSubObjectRange(uint32_t index) const override
    {
        return m_subObjectRanges[index];
    }
    virtual ShaderObjectLayout* getSubObjectRangeLayout(uint32_t index) const override
    {
        return m_subObjectRanges[index].layout;
    }

protected:
    struct Builder
    {
    public:
        Builder(DeviceImpl* device, slang::ISession* session)
            : m_device(device)
            , m_session(session)
        {
        }

        DeviceImpl* m_device;
        slang::ISession* m_session;
        slang::TypeLayoutReflection* m_elementTypeLayout;

        /// The container type of this shader object. When `m_containerType` is
        /// `StructuredBuffer` or `UnsizedArray`, this shader object represents a collection
        /// instead of a single object.
        ShaderObjectContainerType m_containerType = ShaderObjectContainerType::None;

        std::vector<BindingRangeInfo> m_bindingRanges;
        std::vector<SubObjectRangeInfo> m_subObjectRanges;

        uint32_t m_slotCount = 0;
        uint32_t m_subObjectCount = 0;
        std::vector<DescriptorSetInfo> m_descriptorSetBuildInfos;
        std::map<uint32_t, uint32_t> m_mapSpaceToDescriptorSetIndex;

        /// The number of descriptor sets allocated by child/descendent objects
        uint32_t m_childDescriptorSetCount = 0;

        /// The total number of `binding`s consumed by this object and its children/descendents
        uint32_t m_totalBindingCount = 0;

        /// The push-constant ranges that belong to this object itself (if any)
        std::vector<VkPushConstantRange> m_ownPushConstantRanges;

        /// The number of push-constant ranges owned by child/descendent objects
        uint32_t m_childPushConstantRangeCount = 0;

        uint32_t m_totalOrdinaryDataSize = 0;

        Result findOrAddDescriptorSet(uint32_t space, uint32_t* outDescriptorSetIndex);
        static VkDescriptorType _mapDescriptorType(slang::BindingType slangBindingType);

        /// Add any descriptor ranges implied by this object containing a leaf
        /// sub-object described by `typeLayout`, at the given `offset`.
        Result _addDescriptorRangesAsValue(slang::TypeLayoutReflection* typeLayout, const BindingOffset& offset);

        /// Add the descriptor ranges implied by a `ConstantBuffer<X>` where `X` is
        /// described by `elementTypeLayout`.
        ///
        /// The `containerOffset` and `elementOffset` are the binding offsets that
        /// should apply to the buffer itself and the contents of the buffer, respectively.
        ///
        Result _addDescriptorRangesAsConstantBuffer(
            slang::TypeLayoutReflection* elementTypeLayout,
            const BindingOffset& containerOffset,
            const BindingOffset& elementOffset
        );

        /// Add the descriptor ranges implied by a `PushConstantBuffer<X>` where `X` is
        /// described by `elementTypeLayout`.
        ///
        /// The `containerOffset` and `elementOffset` are the binding offsets that
        /// should apply to the buffer itself and the contents of the buffer, respectively.
        ///
        Result _addDescriptorRangesAsPushConstantBuffer(
            slang::TypeLayoutReflection* elementTypeLayout,
            const BindingOffset& containerOffset,
            const BindingOffset& elementOffset
        );

        /// Add binding ranges to this shader object layout, as implied by the given
        /// `typeLayout`
        Result addBindingRanges(slang::TypeLayoutReflection* typeLayout);

        /// Allocate resource slots and account for a reflected or added resource range.
        uint32_t addResourceSlots(slang::BindingType bindingType, uint32_t count);

        Result setElementTypeLayout(slang::TypeLayoutReflection* typeLayout);

        Result build(ShaderObjectLayoutImpl** outLayout);
    };

    Result _init(const Builder* builder);
};

class EntryPointLayout : public ShaderObjectLayoutImpl
{
    using Super = ShaderObjectLayoutImpl;

public:
    struct Builder : Super::Builder
    {
        Builder(DeviceImpl* device, slang::ISession* session)
            : Super::Builder(device, session)
        {
        }

        Result build(EntryPointLayout** outLayout);

        Result addEntryPointParams(slang::EntryPointLayout* entryPointLayout);

        slang::EntryPointLayout* m_slangEntryPointLayout = nullptr;

        VkShaderStageFlags m_shaderStageFlag;
    };

    Result _init(const Builder* builder);

    VkShaderStageFlags getShaderStageFlag() const { return m_shaderStageFlag; }

    slang::EntryPointLayout* getSlangLayout() const { return m_slangEntryPointLayout; };

    slang::EntryPointLayout* m_slangEntryPointLayout;
    VkShaderStageFlags m_shaderStageFlag;
};

class RootShaderObjectLayoutImpl : public ShaderObjectLayoutImpl
{
    using Super = ShaderObjectLayoutImpl;

public:
    ~RootShaderObjectLayoutImpl();

    /// Information stored for each entry point of the program
    struct EntryPointInfo : Super::EntryPointInfo
    {
        /// Layout of the entry point
        RefPtr<EntryPointLayout> layout;

        /// Offset for binding the entry point, relative to the start of the program
        BindingOffset offset;

        /// Size of the entry point parameters (for ray tracing SBT data)
        size_t paramsSize = 0;
    };

    struct Builder : Super::Builder
    {
        Builder(
            DeviceImpl* device,
            slang::IComponentType* program,
            slang::ProgramLayout* programLayout,
            SyntheticResourceBindingState* syntheticResources
        )
            : Super::Builder(device, program->getSession())
            , m_program(program)
            , m_programLayout(programLayout)
            , m_syntheticResources(syntheticResources)
        {
        }

        Result build(RootShaderObjectLayoutImpl** outLayout);

        Result addGlobalParams(slang::VariableLayoutReflection* globalsLayout);

        Result addEntryPoint(EntryPointLayout* entryPointLayout);
        Result addSyntheticResources();
        Result placeDescriptorSetsBySpaceIfNeeded();
        // Checks the root-owned set spaces, grows m_descriptorSetLayouts to the
        // highest used set and registers a root-owned set (an empty one if nothing
        // else uses that space) for every entry that holds no borrowed child layout.
        // It only adds build records: the handles of root-owned sets are created and
        // installed later, during initialization, so null entries remain on return.
        // Afterwards every set number below the vector's size has an owner, so its
        // size is the explicit set count.
        Result fillDescriptorSetGaps();
        Result collectChildDescriptorSets(
            const std::vector<SubObjectRangeInfo>& subObjects,
            const std::vector<BindingRangeInfo>& ranges,
            uint64_t space
        );
        Result _addSyntheticResource(const SyntheticResourceBindingRecord& resource);
        Result _validateSyntheticResource(
            const SyntheticResourceBindingRecord& resource,
            VkDescriptorType* outDescriptorType
        );

        slang::IComponentType* m_program;
        slang::ProgramLayout* m_programLayout;
        SyntheticResourceBindingState* m_syntheticResources = nullptr;
        // Borrowed child layouts at their absolute set numbers. Null entries
        // are filled by root-owned reflected, synthetic, or empty sets.
        std::vector<VkDescriptorSetLayout> m_descriptorSetLayouts;
        // Absolute set numbers of borrowed child sets, in traversal order. Only
        // placeDescriptorSetsBySpaceIfNeeded() reads it, to compare against
        // 0, 1, 2, ...; it is cleared when the order matches.
        std::vector<uint32_t> m_childDescriptorSetOrder;
        // True when sets are placed at their reflected numbers (m_descriptorSetLayouts)
        // rather than appended in traversal order. Both places that set it call
        // fillDescriptorSetGaps() right away, so build() can take the vector's size as
        // the set count and _init can copy it as it is.
        bool m_placeSetsBySpace = false;
        uint64_t m_globalSpace = 0;
        std::vector<SyntheticBindingLocation> m_syntheticLocations;
        std::vector<EntryPointInfo> m_entryPoints;
    };

    uint32_t findEntryPointIndex(VkShaderStageFlags stage);

    const std::vector<EntryPointInfo>& getEntryPoints() const { return m_entryPoints; }

    static Result create(
        DeviceImpl* device,
        slang::IComponentType* program,
        slang::ProgramLayout* programLayout,
        SyntheticResourceBindingState* syntheticResources,
        RootShaderObjectLayoutImpl** outLayout
    );


    slang::IComponentType* getSlangProgram() const { return m_program; }
    slang::ProgramLayout* getSlangProgramLayout() const { return m_programLayout; }

    /// Get all of the push constant ranges that will be bound for this object and all
    /// (transitive) sub-objects
    const std::vector<VkPushConstantRange>& getAllPushConstantRanges() { return m_allPushConstantRanges; }

    /// Programs that place sets by number (synthetic-resource programs, and programs whose
    /// traversal order does not match their set numbers) bind sets at explicit locations,
    /// so the count includes gaps and every set below the highest used location.
    virtual uint32_t getTotalDescriptorSetCount() override
    {
        return m_explicitDescriptorSetCount ? m_explicitDescriptorSetCount : Super::getTotalDescriptorSetCount();
    }

    // ShaderObjectLayout interface
    virtual uint32_t getEntryPointCount() const override { return m_entryPoints.size(); }
    virtual const EntryPointInfo& getEntryPoint(uint32_t index) const override { return m_entryPoints[index]; }
    virtual ShaderObjectLayout* getEntryPointLayout(uint32_t index) const override
    {
        return m_entryPoints[index].layout;
    }


protected:
    Result _init(Builder* builder);

    /// Add all the descriptor sets implied by this root object and sub-objects
    Result addAllDescriptorSets();

    /// Recurisvely add descriptor sets defined by `layout` and sub-objects
    Result addAllDescriptorSetsRec(ShaderObjectLayoutImpl* layout);

    /// Recurisvely add descriptor sets defined by sub-objects of `layout`
    Result addChildDescriptorSetsRec(ShaderObjectLayoutImpl* layout);

    /// Add all the push-constant ranges implied by this root object and sub-objects
    Result addAllPushConstantRanges();

    /// Recurisvely add push-constant ranges defined by `layout` and sub-objects
    Result addAllPushConstantRangesRec(ShaderObjectLayoutImpl* layout);

    /// Recurisvely add push-constant ranges defined by sub-objects of `layout`
    Result addChildPushConstantRangesRec(ShaderObjectLayoutImpl* layout);

public:
    ComPtr<slang::IComponentType> m_program;
    slang::ProgramLayout* m_programLayout = nullptr;
    std::vector<EntryPointInfo> m_entryPoints;
    // Nonzero for programs that place sets by number: synthetic-resource programs, and
    // programs whose traversal order does not match their set numbers.
    uint32_t m_explicitDescriptorSetCount = 0;
    uint64_t m_globalSpace = 0;
    VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
    static_vector<VkDescriptorSetLayout, kMaxDescriptorSets> m_vkDescriptorSetLayouts;
    std::vector<VkPushConstantRange> m_allPushConstantRanges;
    uint32_t m_totalPushConstantSize = 0;

    // Number of buffer/texture states written by the most recent bind with this layout.
    // Used as the initial capacity of the resource state arrays of the next bind, so they
    // usually don't need to grow. These are only hints, accessed with relaxed ordering.
    std::atomic<uint32_t> m_bufferStateCountHint{0};
    std::atomic<uint32_t> m_textureStateCountHint{0};

    /// Update the resource state count hints. Only stores on change to avoid
    /// cache line contention between threads binding with the same layout.
    void updateResourceStateCountHints(uint32_t bufferStateCount, uint32_t textureStateCount)
    {
        if (m_bufferStateCountHint.load(std::memory_order_relaxed) != bufferStateCount)
            m_bufferStateCountHint.store(bufferStateCount, std::memory_order_relaxed);
        if (m_textureStateCountHint.load(std::memory_order_relaxed) != textureStateCount)
            m_textureStateCountHint.store(textureStateCount, std::memory_order_relaxed);
    }

    DeviceImpl* m_device = nullptr;
};

} // namespace rhi::vk
