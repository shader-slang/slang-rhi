#include "vk-shader-object-layout.h"
#include "vk-device.h"
#include "vk-bindless-descriptor-set.h"
#include "vk-descriptor-heap.h"
#include "shader.h"
#include "synthetic-resource-bindings.h"
#include "vk-utils.h"

namespace rhi::vk {

// Include spaces reserved by a compiler-generated parameter-group wrapper.
static uint64_t getElementSpace(slang::VariableLayoutReflection* variable, slang::TypeLayoutReflection* elementType)
{
    uint64_t space = variable->getOffset(SLANG_PARAMETER_CATEGORY_SUB_ELEMENT_REGISTER_SPACE);
    auto* type = variable->getTypeLayout();
    if (type != elementType)
        space += type->getElementVarLayout()->getOffset(SLANG_PARAMETER_CATEGORY_SUB_ELEMENT_REGISTER_SPACE);
    return space;
}

Result ShaderObjectLayoutImpl::Builder::findOrAddDescriptorSet(uint32_t space, uint32_t* outDescriptorSetIndex)
{
    if (!outDescriptorSetIndex)
        return SLANG_E_INVALID_ARG;

    auto it = m_mapSpaceToDescriptorSetIndex.find(space);
    if (it != m_mapSpaceToDescriptorSetIndex.end())
    {
        *outDescriptorSetIndex = it->second;
        return SLANG_OK;
    }

    if (m_descriptorSetBuildInfos.size() >= kMaxDescriptorSets)
    {
        m_device->handleMessage(
            DebugMessageType::Error,
            DebugMessageSource::Layer,
            "Descriptor set count exceeds Vulkan layout limit"
        );
        return SLANG_E_INVALID_ARG;
    }

    DescriptorSetInfo info = {};
    info.space = (int32_t)space;
    *outDescriptorSetIndex = (uint32_t)m_descriptorSetBuildInfos.size();
    m_descriptorSetBuildInfos.push_back(info);
    m_mapSpaceToDescriptorSetIndex.emplace(space, *outDescriptorSetIndex);
    return SLANG_OK;
}

VkDescriptorType ShaderObjectLayoutImpl::Builder::_mapDescriptorType(slang::BindingType slangBindingType)
{
    switch (slangBindingType)
    {
    case slang::BindingType::PushConstant:
    default:
        SLANG_RHI_ASSERT_FAILURE("Unsupported binding type");
        return VK_DESCRIPTOR_TYPE_MAX_ENUM;

    case slang::BindingType::Sampler:
        return VK_DESCRIPTOR_TYPE_SAMPLER;
    case slang::BindingType::CombinedTextureSampler:
        return VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    case slang::BindingType::Texture:
        return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    case slang::BindingType::MutableTexture:
        return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    case slang::BindingType::TypedBuffer:
        return VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
    case slang::BindingType::MutableTypedBuffer:
        return VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER;
    case slang::BindingType::RawBuffer:
    case slang::BindingType::MutableRawBuffer:
        return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    case slang::BindingType::InputRenderTarget:
        return VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT;
    case slang::BindingType::InlineUniformData:
        return VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK_EXT;
    case slang::BindingType::RayTracingAccelerationStructure:
        return VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    case slang::BindingType::ConstantBuffer:
        return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    }
}

/// Add any descriptor ranges implied by this object containing a leaf
/// sub-object described by `typeLayout`, at the given `offset`.

Result ShaderObjectLayoutImpl::Builder::_addDescriptorRangesAsValue(
    slang::TypeLayoutReflection* typeLayout,
    const BindingOffset& offset
)
{
    // First we will scan through all the descriptor sets that the Slang reflection
    // information believes go into making up the given type.
    //
    // Note: We are initializing the sets in order so that their order in our
    // internal data structures should be deterministically based on the order
    // in which they are listed in Slang's reflection information.
    //
    uint32_t descriptorSetCount = typeLayout->getDescriptorSetCount();
    for (uint32_t i = 0; i < descriptorSetCount; ++i)
    {
        SlangInt descriptorRangeCount = typeLayout->getDescriptorSetDescriptorRangeCount(i);
        if (descriptorRangeCount == 0)
            continue;
        uint32_t descriptorSetIndex = 0;
        SLANG_RETURN_ON_FAIL(
            findOrAddDescriptorSet(offset.bindingSet + typeLayout->getDescriptorSetSpaceOffset(i), &descriptorSetIndex)
        );
        SLANG_UNUSED(descriptorSetIndex);
    }

    // For actually populating the descriptor sets we prefer to enumerate
    // the binding ranges of the type instead of the descriptor sets.
    //
    uint32_t bindRangeCount = typeLayout->getBindingRangeCount();
    for (uint32_t i = 0; i < bindRangeCount; ++i)
    {
        auto bindingRangeIndex = i;
        auto bindingRangeType = typeLayout->getBindingRangeType(bindingRangeIndex);
        switch (bindingRangeType)
        {
        default:
            break;

        // We will skip over ranges that represent sub-objects for now, and handle
        // them in a separate pass.
        //
        case slang::BindingType::ParameterBlock:
        case slang::BindingType::ConstantBuffer:
        case slang::BindingType::ExistentialValue:
        case slang::BindingType::PushConstant:
            continue;

        case slang::BindingType::VaryingInput:
        case slang::BindingType::VaryingOutput:
            continue;
        }

        // Given a binding range we are interested in, we will then enumerate
        // its contained descriptor ranges.

        uint32_t descriptorRangeCount = typeLayout->getBindingRangeDescriptorRangeCount(bindingRangeIndex);
        if (descriptorRangeCount == 0)
            continue;
        auto slangDescriptorSetIndex = typeLayout->getBindingRangeDescriptorSetIndex(bindingRangeIndex);
        uint32_t descriptorSetIndex = 0;
        SLANG_RETURN_ON_FAIL(findOrAddDescriptorSet(
            offset.bindingSet + typeLayout->getDescriptorSetSpaceOffset(slangDescriptorSetIndex),
            &descriptorSetIndex
        ));

        uint32_t firstDescriptorRangeIndex = typeLayout->getBindingRangeFirstDescriptorRangeIndex(bindingRangeIndex);
        for (uint32_t j = 0; j < descriptorRangeCount; ++j)
        {
            uint32_t descriptorRangeIndex = firstDescriptorRangeIndex + j;
            auto slangDescriptorType =
                typeLayout->getDescriptorSetDescriptorRangeType(slangDescriptorSetIndex, descriptorRangeIndex);

            // Certain kinds of descriptor ranges reflected by Slang do not
            // manifest as descriptors at the Vulkan level, so we will skip those.
            //
            switch (slangDescriptorType)
            {
            case slang::BindingType::ExistentialValue:
            case slang::BindingType::InlineUniformData:
            case slang::BindingType::PushConstant:
                continue;
            default:
                break;
            }

            auto vkDescriptorType = _mapDescriptorType(slangDescriptorType);
            VkDescriptorSetLayoutBinding vkBindingRangeDesc = {};
            vkBindingRangeDesc.binding =
                offset.binding + uint32_t(typeLayout->getDescriptorSetDescriptorRangeIndexOffset(
                                     slangDescriptorSetIndex,
                                     descriptorRangeIndex
                                 ));
            vkBindingRangeDesc.descriptorCount = uint32_t(typeLayout->getDescriptorSetDescriptorRangeDescriptorCount(
                slangDescriptorSetIndex,
                descriptorRangeIndex
            ));
            vkBindingRangeDesc.descriptorType = vkDescriptorType;
            vkBindingRangeDesc.stageFlags = VK_SHADER_STAGE_ALL;

            m_descriptorSetBuildInfos[descriptorSetIndex].vkBindings.push_back(vkBindingRangeDesc);
        }
    }

    // We skipped over the sub-object ranges when adding descriptors above,
    // and now we will address that oversight by iterating over just
    // the sub-object ranges.
    //
    uint32_t subObjectRangeCount = typeLayout->getSubObjectRangeCount();
    for (uint32_t subObjectRangeIndex = 0; subObjectRangeIndex < subObjectRangeCount; ++subObjectRangeIndex)
    {
        auto bindingRangeIndex = typeLayout->getSubObjectRangeBindingRangeIndex(subObjectRangeIndex);
        auto bindingType = typeLayout->getBindingRangeType(bindingRangeIndex);

        auto subObjectTypeLayout = typeLayout->getBindingRangeLeafTypeLayout(bindingRangeIndex);
        SLANG_RHI_ASSERT(subObjectTypeLayout);

        BindingOffset subObjectRangeOffset = offset;
        subObjectRangeOffset += BindingOffset(typeLayout->getSubObjectRangeOffset(subObjectRangeIndex));

        switch (bindingType)
        {
        // A `ParameterBlock<X>` never contributes descripto ranges to the
        // decriptor sets of a parent object.
        //
        case slang::BindingType::ParameterBlock:
        default:
            break;

        case slang::BindingType::ExistentialValue:
            // Interface-type ranges are no longer supported after pending data removal.
            break;

        case slang::BindingType::ConstantBuffer:
        {
            // A `ConstantBuffer<X>` range will contribute any nested descriptor
            // ranges in `X`, along with a leading descriptor range for a
            // uniform buffer to hold ordinary/uniform data, if there is any.

            SLANG_RHI_ASSERT(subObjectTypeLayout);

            auto containerVarLayout = subObjectTypeLayout->getContainerVarLayout();
            SLANG_RHI_ASSERT(containerVarLayout);

            auto elementVarLayout = subObjectTypeLayout->getElementVarLayout();
            SLANG_RHI_ASSERT(elementVarLayout);

            auto elementTypeLayout = elementVarLayout->getTypeLayout();
            SLANG_RHI_ASSERT(elementTypeLayout);

            BindingOffset containerOffset = subObjectRangeOffset;
            containerOffset += BindingOffset(subObjectTypeLayout->getContainerVarLayout());

            BindingOffset elementOffset = subObjectRangeOffset;
            elementOffset += BindingOffset(elementVarLayout);

            SLANG_RETURN_ON_FAIL(
                _addDescriptorRangesAsConstantBuffer(elementTypeLayout, containerOffset, elementOffset)
            );
        }
        break;

        case slang::BindingType::PushConstant:
        {
            // This case indicates a `ConstantBuffer<X>` that was marked as being
            // used for push constants.
            //
            // Much of the handling is the same as for an ordinary
            // `ConstantBuffer<X>`, but of course we need to handle the ordinary
            // data part differently.

            SLANG_RHI_ASSERT(subObjectTypeLayout);

            auto containerVarLayout = subObjectTypeLayout->getContainerVarLayout();
            SLANG_RHI_ASSERT(containerVarLayout);

            auto elementVarLayout = subObjectTypeLayout->getElementVarLayout();
            SLANG_RHI_ASSERT(elementVarLayout);

            auto elementTypeLayout = elementVarLayout->getTypeLayout();
            SLANG_RHI_ASSERT(elementTypeLayout);

            BindingOffset containerOffset = subObjectRangeOffset;
            containerOffset += BindingOffset(subObjectTypeLayout->getContainerVarLayout());

            BindingOffset elementOffset = subObjectRangeOffset;
            elementOffset += BindingOffset(elementVarLayout);

            SLANG_RETURN_ON_FAIL(
                _addDescriptorRangesAsPushConstantBuffer(elementTypeLayout, containerOffset, elementOffset)
            );
        }
        break;
        }
    }

    return SLANG_OK;
}

/// Add the descriptor ranges implied by a `ConstantBuffer<X>` where `X` is
/// described by `elementTypeLayout`.
///
/// The `containerOffset` and `elementOffset` are the binding offsets that
/// should apply to the buffer itself and the contents of the buffer, respectively.
///

Result ShaderObjectLayoutImpl::Builder::_addDescriptorRangesAsConstantBuffer(
    slang::TypeLayoutReflection* elementTypeLayout,
    const BindingOffset& containerOffset,
    const BindingOffset& elementOffset
)
{
    // If the type has ordinary uniform data fields, we need to make sure to create
    // a descriptor set with a constant buffer binding in the case that the shader
    // object is bound as a stand alone parameter block.
    if (elementTypeLayout->getSize(SLANG_PARAMETER_CATEGORY_UNIFORM) != 0)
    {
        uint32_t descriptorSetIndex = 0;
        SLANG_RETURN_ON_FAIL(findOrAddDescriptorSet(containerOffset.bindingSet, &descriptorSetIndex));
        VkDescriptorSetLayoutBinding vkBindingRangeDesc = {};
        vkBindingRangeDesc.binding = containerOffset.binding;
        vkBindingRangeDesc.descriptorCount = 1;
        vkBindingRangeDesc.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        vkBindingRangeDesc.stageFlags = VK_SHADER_STAGE_ALL;
        m_descriptorSetBuildInfos[descriptorSetIndex].vkBindings.push_back(vkBindingRangeDesc);
    }

    return _addDescriptorRangesAsValue(elementTypeLayout, elementOffset);
}

/// Add the descriptor ranges implied by a `PushConstantBuffer<X>` where `X` is
/// described by `elementTypeLayout`.
///
/// The `containerOffset` and `elementOffset` are the binding offsets that
/// should apply to the buffer itself and the contents of the buffer, respectively.
///

Result ShaderObjectLayoutImpl::Builder::_addDescriptorRangesAsPushConstantBuffer(
    slang::TypeLayoutReflection* elementTypeLayout,
    const BindingOffset& containerOffset,
    const BindingOffset& elementOffset
)
{
    // If the type has ordinary uniform data fields, we need to make sure to create
    // a descriptor set with a constant buffer binding in the case that the shader
    // object is bound as a stand alone parameter block.
    auto ordinaryDataSize = (uint32_t)elementTypeLayout->getSize(SLANG_PARAMETER_CATEGORY_UNIFORM);
    if (ordinaryDataSize != 0)
    {
        auto pushConstantRangeIndex = containerOffset.pushConstantRange;

        VkPushConstantRange vkPushConstantRange = {};
        vkPushConstantRange.size = ordinaryDataSize;
        vkPushConstantRange.stageFlags = VK_SHADER_STAGE_ALL; // TODO: be more clever

        while ((uint32_t)m_ownPushConstantRanges.size() <= pushConstantRangeIndex)
        {
            VkPushConstantRange emptyRange = {0};
            m_ownPushConstantRanges.push_back(emptyRange);
        }

        m_ownPushConstantRanges[pushConstantRangeIndex] = vkPushConstantRange;
    }

    return _addDescriptorRangesAsValue(elementTypeLayout, elementOffset);
}

uint32_t ShaderObjectLayoutImpl::Builder::addResourceSlots(slang::BindingType bindingType, uint32_t count)
{
    uint32_t slotIndex = m_slotCount;
    m_slotCount += count;
    // Raw and structured buffers use resource slots but do not contribute to the
    // ordinary builder's binding count. Keep this accounting shared with added ranges.
    if (bindingType != slang::BindingType::RawBuffer && bindingType != slang::BindingType::MutableRawBuffer)
        m_totalBindingCount += 1;
    return slotIndex;
}

/// Add binding ranges implied by the reflected type layout.
Result ShaderObjectLayoutImpl::Builder::addBindingRanges(slang::TypeLayoutReflection* typeLayout)
{
    SlangInt bindingRangeCount = typeLayout->getBindingRangeCount();
    for (SlangInt r = 0; r < bindingRangeCount; ++r)
    {
        slang::BindingType slangBindingType = typeLayout->getBindingRangeType(r);
        uint32_t count = (uint32_t)typeLayout->getBindingRangeBindingCount(r);
        slang::TypeLayoutReflection* slangLeafTypeLayout = typeLayout->getBindingRangeLeafTypeLayout(r);

        uint32_t slotIndex = 0;
        uint32_t subObjectIndex = 0;

        switch (slangBindingType)
        {
        case slang::BindingType::ConstantBuffer:
        case slang::BindingType::ParameterBlock:
        case slang::BindingType::ExistentialValue:
        case slang::BindingType::PushConstant:
            subObjectIndex = m_subObjectCount;
            m_subObjectCount += count;
            break;
        case slang::BindingType::RawBuffer:
        case slang::BindingType::MutableRawBuffer:
            if (slangLeafTypeLayout->getType()->getElementType() != nullptr)
            {
                // A structured buffer occupies both a resource slot and
                // a sub-object slot.
                subObjectIndex = m_subObjectCount;
                m_subObjectCount += count;
            }
            slotIndex = addResourceSlots(slangBindingType, count);
            break;
        case slang::BindingType::VaryingInput:
        case slang::BindingType::VaryingOutput:
            break;

        default:
            slotIndex = addResourceSlots(slangBindingType, count);
            break;
        }

        BindingRangeInfo bindingRangeInfo = {};
        bindingRangeInfo.bindingType = slangBindingType;
        bindingRangeInfo.count = count;
        bindingRangeInfo.slotIndex = slotIndex;
        bindingRangeInfo.subObjectIndex = subObjectIndex;
        bindingRangeInfo.isSpecializable = typeLayout->isBindingRangeSpecializable(r);
        // We'd like to extract the information on the GLSL/SPIR-V
        // `binding` that this range should bind into (or whatever
        // other specific kind of offset/index is appropriate to it).
        //
        // A binding range represents a logical member of the shader
        // object type, and it may encompass zero or more *descriptor
        // ranges* that describe how it is physically bound to pipeline
        // state.
        //
        // If the current bindign range is backed by at least one descriptor
        // range then we can query the binding offset of that descriptor
        // range. We expect that in the common case there will be exactly
        // one descriptor range, and we can extract the information easily.
        //
        if (typeLayout->getBindingRangeDescriptorRangeCount(r) != 0)
        {
            SlangInt descriptorSetIndex = typeLayout->getBindingRangeDescriptorSetIndex(r);
            SlangInt descriptorRangeIndex = typeLayout->getBindingRangeFirstDescriptorRangeIndex(r);

            auto set = typeLayout->getDescriptorSetSpaceOffset(descriptorSetIndex);
            auto bindingOffset =
                typeLayout->getDescriptorSetDescriptorRangeIndexOffset(descriptorSetIndex, descriptorRangeIndex);

            bindingRangeInfo.setOffset = uint32_t(set);
            bindingRangeInfo.bindingOffset = uint32_t(bindingOffset);
        }

        m_bindingRanges.push_back(bindingRangeInfo);
    }

    SlangInt subObjectRangeCount = typeLayout->getSubObjectRangeCount();
    for (SlangInt r = 0; r < subObjectRangeCount; ++r)
    {
        SlangInt bindingRangeIndex = typeLayout->getSubObjectRangeBindingRangeIndex(r);
        auto slangBindingType = typeLayout->getBindingRangeType(bindingRangeIndex);
        slang::TypeLayoutReflection* slangLeafTypeLayout = typeLayout->getBindingRangeLeafTypeLayout(bindingRangeIndex);

        // A sub-object range can either represent a sub-object of a known
        // type, like a `ConstantBuffer<Foo>` or `ParameterBlock<Foo>`
        // (in which case we can pre-compute a layout to use, based on
        // the type `Foo`) *or* it can represent a sub-object of some
        // existential type (e.g., `IBar`) in which case we cannot
        // know the appropraite type/layout of sub-object to allocate.
        //
        RefPtr<ShaderObjectLayoutImpl> subObjectLayout;
        switch (slangBindingType)
        {
        default:
        {
            // Parameter groups expose the relative element layout through their element
            // variable. Other containers, such as structured buffers, only expose an
            // element type layout.
            auto subTypeLayout = slangLeafTypeLayout->getElementTypeLayout();
            if (auto elementVarLayout = slangLeafTypeLayout->getElementVarLayout())
                subTypeLayout = elementVarLayout->getTypeLayout();
            SLANG_RHI_ASSERT(subTypeLayout);
            SLANG_RETURN_ON_FAIL(
                ShaderObjectLayoutImpl::createForElementType(
                    m_device,
                    m_session,
                    subTypeLayout,
                    subObjectLayout.writeRef()
                )
            );
        }
        break;

        case slang::BindingType::ExistentialValue:
            break;
        }

        SubObjectRangeInfo subObjectRange;
        subObjectRange.bindingRangeIndex = bindingRangeIndex;
        subObjectRange.layout = subObjectLayout;

        // We will use Slang reflection infromation to extract the offset information
        // for each sub-object range.
        //
        // TODO: We should also be extracting the uniform offset here.
        //
        subObjectRange.offset = SubObjectRangeOffset(typeLayout->getSubObjectRangeOffset(r));
        subObjectRange.stride = SubObjectRangeStride(slangLeafTypeLayout);
        if (auto element = slangLeafTypeLayout->getElementVarLayout())
            subObjectRange.elementSpace = element->getOffset(SLANG_PARAMETER_CATEGORY_SUB_ELEMENT_REGISTER_SPACE);

        switch (slangBindingType)
        {
        case slang::BindingType::ParameterBlock:
            m_childDescriptorSetCount += subObjectLayout->getTotalDescriptorSetCount();
            m_childPushConstantRangeCount += subObjectLayout->getTotalPushConstantRangeCount();
            break;

        case slang::BindingType::ConstantBuffer:
            m_childDescriptorSetCount += subObjectLayout->getChildDescriptorSetCount();
            m_totalBindingCount += subObjectLayout->getTotalBindingCount();
            m_childPushConstantRangeCount += subObjectLayout->getTotalPushConstantRangeCount();
            break;

        case slang::BindingType::PushConstant:
            m_childDescriptorSetCount += subObjectLayout->getChildDescriptorSetCount();
            m_totalBindingCount += subObjectLayout->getTotalBindingCount();
            break;

        case slang::BindingType::ExistentialValue:
            if (subObjectLayout)
            {
                m_childDescriptorSetCount += subObjectLayout->getChildDescriptorSetCount();
                m_totalBindingCount += subObjectLayout->getTotalBindingCount();
                m_childPushConstantRangeCount += subObjectLayout->getTotalPushConstantRangeCount();

                // Interface-type ranges are no longer supported after pending data removal.
            }
            break;

        default:
            break;
        }

        m_subObjectRanges.push_back(subObjectRange);
    }

    return SLANG_OK;
}

Result ShaderObjectLayoutImpl::Builder::setElementTypeLayout(slang::TypeLayoutReflection* typeLayout)
{
    typeLayout = _unwrapParameterGroups(typeLayout, m_containerType);
    m_elementTypeLayout = typeLayout;

    m_totalOrdinaryDataSize = (uint32_t)typeLayout->getSize();

    // Next we will compute the binding ranges that are used to store
    // the logical contents of the object in memory. These will relate
    // to the descriptor ranges in the various sets, but not always
    // in a one-to-one fashion.

    SLANG_RETURN_ON_FAIL(addBindingRanges(typeLayout));

    // Note: This routine does not take responsibility for
    // adding descriptor ranges at all, because the exact way
    // that descriptor ranges need to be added varies between
    // ordinary shader objects, root shader objects, and entry points.

    return SLANG_OK;
}

Result ShaderObjectLayoutImpl::Builder::build(ShaderObjectLayoutImpl** outLayout)
{
    auto layout = RefPtr<ShaderObjectLayoutImpl>(new ShaderObjectLayoutImpl());
    SLANG_RETURN_ON_FAIL(layout->_init(this));

    returnRefPtr(outLayout, layout);
    return SLANG_OK;
}

Result ShaderObjectLayoutImpl::createForElementType(
    DeviceImpl* device,
    slang::ISession* session,
    slang::TypeLayoutReflection* elementType,
    ShaderObjectLayoutImpl** outLayout
)
{
    Builder builder(device, session);
    SLANG_RETURN_ON_FAIL(builder.setElementTypeLayout(elementType));

    // When constructing a shader object layout directly from a reflected
    // type in Slang, we want to compute the descriptor sets and ranges
    // that would be used if this object were bound as a parameter block.
    //
    // It might seem like we need to deal with the other cases for how
    // the shader object might be bound, but the descriptor ranges we
    // compute here will only ever be used in parameter-block case.
    //
    // One important wrinkle is that we know that the parameter block
    // allocated for `elementType` will potentially need a buffer `binding`
    // for any ordinary data it contains.

    bool needsOrdinaryDataBuffer = builder.m_elementTypeLayout->getSize(SLANG_PARAMETER_CATEGORY_UNIFORM) != 0;
    uint32_t ordinaryDataBufferCount = needsOrdinaryDataBuffer ? 1 : 0;

    // When binding the object, we know that the ordinary data buffer will
    // always use a the first available `binding`, so its offset will be
    // all zeroes.
    //
    BindingOffset containerOffset;

    // In contrast, the `binding`s used by all the other entries in the
    // parameter block will need to be offset by one if there was
    // an ordinary data buffer.
    //
    BindingOffset elementOffset;
    elementOffset.binding = ordinaryDataBufferCount;

    // Once we've computed the offset information, we simply add the
    // descriptor ranges as if things were declared as a `ConstantBuffer<X>`,
    // since that is how things will be laid out inside the parameter block.
    //
    SLANG_RETURN_ON_FAIL(
        builder._addDescriptorRangesAsConstantBuffer(builder.m_elementTypeLayout, containerOffset, elementOffset)
    );
    return builder.build(outLayout);
}

ShaderObjectLayoutImpl::~ShaderObjectLayoutImpl()
{
    for (auto& descSetInfo : m_descriptorSetInfos)
    {
        getDevice()
            ->m_api.vkDestroyDescriptorSetLayout(getDevice()->m_api.m_device, descSetInfo.descriptorSetLayout, nullptr);
    }
}

Result ShaderObjectLayoutImpl::_init(const Builder* builder)
{
    auto device = builder->m_device;

    initBase(device, builder->m_session, builder->m_elementTypeLayout);

    m_bindingRanges = builder->m_bindingRanges;

    m_descriptorSetInfos = _Move(builder->m_descriptorSetBuildInfos);
    m_ownPushConstantRanges = builder->m_ownPushConstantRanges;
    m_slotCount = builder->m_slotCount;
    m_childDescriptorSetCount = builder->m_childDescriptorSetCount;
    m_totalBindingCount = builder->m_totalBindingCount;
    m_subObjectCount = builder->m_subObjectCount;
    m_subObjectRanges = builder->m_subObjectRanges;
    m_totalOrdinaryDataSize = builder->m_totalOrdinaryDataSize;

    m_containerType = builder->m_containerType;

    // Everything above is independent of how descriptors are bound. What follows
    // lowers the descriptor sets for binding through descriptor sets and, on devices
    // with descriptor heaps, through heaps. Both are needed there, because programs
    // that cannot use heaps yet (see RootShaderObjectLayoutImpl::shouldUseDescriptorHeap)
    // still bind through descriptor sets.
    SLANG_RETURN_ON_FAIL(createDescriptorSetLayouts());
    if (device->m_descriptorHeapManager)
        createHeapTableLayouts();
    return SLANG_OK;
}

void ShaderObjectLayoutImpl::createHeapTableLayouts()
{
    for (auto& set : m_descriptorSetInfos)
    {
        uint32_t maxBinding = 0;
        for (const auto& binding : set.vkBindings)
            maxBinding = max(maxBinding, binding.binding);
        set.heapBindings.assign(set.vkBindings.empty() ? 0 : maxBinding + 1, {});
        set.heapResourceSlotCount = 0;
        set.heapSamplerSlotCount = 0;

        // Slots follow binding order; an array binding takes `descriptorCount` slots.
        // Samplers live in the sampler heap; combined image samplers take a slot in both.
        for (const auto& binding : set.vkBindings)
        {
            DescriptorSetInfo::HeapBinding& heapBinding = set.heapBindings[binding.binding];
            const bool hasSampler = binding.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER ||
                                    binding.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            const bool hasResource = binding.descriptorType != VK_DESCRIPTOR_TYPE_SAMPLER;
            if (hasResource)
            {
                heapBinding.resourceSlot = set.heapResourceSlotCount;
                set.heapResourceSlotCount += binding.descriptorCount;
            }
            if (hasSampler)
            {
                heapBinding.samplerSlot = set.heapSamplerSlotCount;
                set.heapSamplerSlotCount += binding.descriptorCount;
            }
        }
    }
}

Result ShaderObjectLayoutImpl::createDescriptorSetLayouts()
{
    DeviceImpl* device = getDevice();
    for (auto& descriptorSetInfo : m_descriptorSetInfos)
    {
        VkDescriptorSetLayoutCreateInfo createInfo = {};
        createInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        createInfo.pBindings = descriptorSetInfo.vkBindings.data();
        createInfo.bindingCount = (uint32_t)descriptorSetInfo.vkBindings.size();
        VkDescriptorSetLayout vkDescSetLayout;
        SLANG_RETURN_ON_FAIL(
            device->m_api.vkCreateDescriptorSetLayout(device->m_api.m_device, &createInfo, nullptr, &vkDescSetLayout)
        );
        descriptorSetInfo.descriptorSetLayout = vkDescSetLayout;
    }
    return SLANG_OK;
}

DeviceImpl* ShaderObjectLayoutImpl::getDevice()
{
    return checked_cast<DeviceImpl*>(m_device);
}

Result EntryPointLayout::Builder::build(EntryPointLayout** outLayout)
{
    RefPtr<EntryPointLayout> layout = new EntryPointLayout();
    SLANG_RETURN_ON_FAIL(layout->_init(this));

    returnRefPtr(outLayout, layout);
    return SLANG_OK;
}

Result EntryPointLayout::Builder::addEntryPointParams(slang::EntryPointLayout* entryPointLayout)
{
    m_slangEntryPointLayout = entryPointLayout;
    SLANG_RETURN_ON_FAIL(setElementTypeLayout(entryPointLayout->getTypeLayout()));
    m_shaderStageFlag = translateShaderStage(entryPointLayout->getStage());

    // Note: we do not bother adding any descriptor sets/ranges here,
    // because the descriptor ranges of an entry point will simply
    // be allocated as part of the descriptor sets for the root
    // shader object.
    return SLANG_OK;
}

Result EntryPointLayout::_init(const Builder* builder)
{
    SLANG_RETURN_ON_FAIL(Super::_init(builder));

    m_slangEntryPointLayout = builder->m_slangEntryPointLayout;
    m_shaderStageFlag = builder->m_shaderStageFlag;
    return SLANG_OK;
}

RootShaderObjectLayoutImpl::~RootShaderObjectLayoutImpl()
{
    if (m_pipelineLayout)
    {
        m_device->m_api.vkDestroyPipelineLayout(m_device->m_api.m_device, m_pipelineLayout, nullptr);
    }
}

uint32_t RootShaderObjectLayoutImpl::findEntryPointIndex(VkShaderStageFlags stage)
{
    auto entryPointCount = m_entryPoints.size();
    for (uint32_t i = 0; i < entryPointCount; ++i)
    {
        auto entryPoint = m_entryPoints[i];
        if (entryPoint.layout->getShaderStageFlag() == stage)
            return i;
    }
    return -1;
}

Result RootShaderObjectLayoutImpl::create(
    DeviceImpl* device,
    slang::IComponentType* program,
    slang::ProgramLayout* programLayout,
    SyntheticResourceBindingState* syntheticResources,
    RootShaderObjectLayoutImpl** outLayout
)
{
    RootShaderObjectLayoutImpl::Builder builder(device, program, programLayout, syntheticResources);
    SLANG_RETURN_ON_FAIL(builder.addGlobalParams(programLayout->getGlobalParamsVarLayout()));

    SlangInt entryPointCount = programLayout->getEntryPointCount();
    for (SlangInt e = 0; e < entryPointCount; ++e)
    {
        auto slangEntryPoint = programLayout->getEntryPointByIndex(e);

        EntryPointLayout::Builder entryPointBuilder(device, program->getSession());
        SLANG_RETURN_ON_FAIL(entryPointBuilder.addEntryPointParams(slangEntryPoint));

        RefPtr<EntryPointLayout> entryPointLayout;
        SLANG_RETURN_ON_FAIL(entryPointBuilder.build(entryPointLayout.writeRef()));

        SLANG_RETURN_ON_FAIL(builder.addEntryPoint(entryPointLayout));
    }

    if (syntheticResources)
        SLANG_RETURN_ON_FAIL(builder.addSyntheticResources());

    SLANG_RETURN_ON_FAIL(builder.build(outLayout));
    if (syntheticResources)
        SLANG_RETURN_ON_FAIL(syntheticResources->setResolvedLocations(builder.m_syntheticLocations));

    return SLANG_OK;
}

Result RootShaderObjectLayoutImpl::_init(Builder* builder)
{
    auto device = builder->m_device;

    SLANG_RETURN_ON_FAIL(Super::_init(builder));

    m_globalSpace = builder->m_globalSpace;
    m_explicitDescriptorSetCount = uint32_t(builder->m_explicitDescriptorSets.size());
    m_descriptorSets = builder->m_explicitDescriptorSets;
    m_program = builder->m_program;
    m_programLayout = builder->m_programLayout;
    m_entryPoints = _Move(builder->m_entryPoints);
    m_device = device;

    // If the program has unbound specialization parameters,
    // then we will avoid creating a final Vulkan pipeline layout.
    //
    // TODO: We should really create the information necessary
    // for binding as part of a separate object, so that we have
    // a clean seperation between what is needed for writing into
    // a shader object vs. what is needed for binding it to the
    // pipeline. We eventually need to be able to create bindable
    // state objects from unspecialized programs, in order to
    // support dynamic dispatch.
    //
    if (m_program->getSpecializationParamCount() != 0)
        return SLANG_OK;

    // Otherwise, we need to create a final (bindable) layout.
    //
    // We use a recursive walk to collect all the push-constant ranges needed
    // for this object, sub-objects, and entry points. Their packing does not
    // depend on how descriptors are bound.
    //
    SLANG_RETURN_ON_FAIL(addAllPushConstantRanges());

    // We use a recursive walk to collect all the descriptor sets that are
    // required for the global scope, sub-objects, and entry points.
    //
    SLANG_RETURN_ON_FAIL(addAllDescriptorSets());

    m_useDescriptorHeap = shouldUseDescriptorHeap();
    if (m_useDescriptorHeap)
        return createHeapLowering();
    return createPipelineLayout();
}

bool RootShaderObjectLayoutImpl::shouldUseDescriptorHeap() const
{
    if (!m_device->m_descriptorHeapManager)
        return false;

    // Compute and graphics programs bind through heaps. Ray tracing pipelines are not created
    // in heap mode yet (Phase 5 of docs/vulkan-descriptor-heap.md).
    if (m_entryPoints.empty())
        return false;
    constexpr VkShaderStageFlags kRayTracingStages =
        VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR |
        VK_SHADER_STAGE_MISS_BIT_KHR | VK_SHADER_STAGE_INTERSECTION_BIT_KHR | VK_SHADER_STAGE_CALLABLE_BIT_KHR;
    for (const auto& entryPoint : m_entryPoints)
    {
        if (entryPoint.layout->getShaderStageFlag() & kRayTracingStages)
            return false;
    }

    return true;
}

Result RootShaderObjectLayoutImpl::createPipelineLayout()
{
    for (const DescriptorSetInfo* set : m_descriptorSets)
    {
        if (m_vkDescriptorSetLayouts.size() >= kMaxDescriptorSets)
            return SLANG_E_INVALID_ARG;
        m_vkDescriptorSetLayouts.push_back(set ? set->descriptorSetLayout : VK_NULL_HANDLE);
    }

    // Add bindless descriptor set layout if needed.
    // We currently assume that the bindless descriptor set is always the last,
    // following all other descriptor sets, without any gaps.
    if (m_device->m_bindlessDescriptorSet)
    {
        m_vkDescriptorSetLayouts.push_back(m_device->m_bindlessDescriptorSet->m_descriptorSetLayout);
    }

    // Now call Vulkan API to create a pipeline layout.
    VkPipelineLayoutCreateInfo pipelineLayoutCreateInfo = {};
    pipelineLayoutCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipelineLayoutCreateInfo.setLayoutCount = (uint32_t)m_vkDescriptorSetLayouts.size();
    pipelineLayoutCreateInfo.pSetLayouts = m_vkDescriptorSetLayouts.data();
    if (m_allPushConstantRanges.size())
    {
        uint32_t totalPushConstantSize = 0;
        for (const auto& range : m_allPushConstantRanges)
        {
            totalPushConstantSize = std::max(totalPushConstantSize, range.offset + range.size);
        }
        if (totalPushConstantSize > m_device->m_api.m_deviceProperties.limits.maxPushConstantsSize)
        {
            m_device->printError(
                "Total push constant size (%u) exceeds the maximum allowed (%u).",
                totalPushConstantSize,
                m_device->m_api.m_deviceProperties.limits.maxPushConstantsSize
            );
            return SLANG_FAIL;
        }
        pipelineLayoutCreateInfo.pushConstantRangeCount = (uint32_t)m_allPushConstantRanges.size();
        pipelineLayoutCreateInfo.pPushConstantRanges = m_allPushConstantRanges.data();
    }
    SLANG_RETURN_ON_FAIL(
        m_device->m_api
            .vkCreatePipelineLayout(m_device->m_api.m_device, &pipelineLayoutCreateInfo, nullptr, &m_pipelineLayout)
    );
    return SLANG_OK;
}

Result RootShaderObjectLayoutImpl::createHeapLowering()
{
    const VkPhysicalDeviceDescriptorHeapPropertiesEXT& props = m_device->m_api.m_descriptorHeapProperties;
    DescriptorHeapManager* heapManager = m_device->m_descriptorHeapManager;
    const uint32_t resourceSlotSize = heapManager->getResourceHeap()->getSlotSize();
    const uint32_t samplerSlotSize = heapManager->getSamplerHeap()->getSlotSize();
    const uint32_t maxPushDataSize = uint32_t(min<VkDeviceSize>(props.maxPushDataSize, ~0u));

    // Assign each non-empty table a position in the table index array.
    m_heapTableIndices.assign(m_descriptorSets.size(), {});
    m_heapTableIndexCount = 0;
    for (size_t set = 0; set < m_descriptorSets.size(); ++set)
    {
        const DescriptorSetInfo* info = m_descriptorSets[set];
        if (!info)
            continue;
        if (info->heapResourceSlotCount)
            m_heapTableIndices[set].resource = m_heapTableIndexCount++;
        if (info->heapSamplerSlotCount)
            m_heapTableIndices[set].sampler = m_heapTableIndexCount++;
    }

    // Push data layout (D4): the push constants keep their offsets, because Slang fixes them in
    // the SPIR-V push constant block. The table indices follow, 8-byte aligned. If they do not
    // fit, they move to a transient buffer and push data holds its address instead.
    if (m_totalPushConstantSize > maxPushDataSize)
    {
        m_device->printError(
            "Total push constant size (%u) exceeds the maximum push data size (%u).",
            m_totalPushConstantSize,
            maxPushDataSize
        );
        return SLANG_FAIL;
    }
    m_pushDataSize = m_totalPushConstantSize;
    m_heapTableIndexOffset = 0;
    m_heapTableIndicesIndirect = false;
    if (m_heapTableIndexCount)
    {
        const uint32_t tableIndexOffset = (m_totalPushConstantSize + 7) & ~7u;
        if (tableIndexOffset + m_heapTableIndexCount * sizeof(uint32_t) <= maxPushDataSize)
        {
            m_heapTableIndexOffset = tableIndexOffset;
            m_pushDataSize = tableIndexOffset + m_heapTableIndexCount * sizeof(uint32_t);
        }
        else if (tableIndexOffset + sizeof(uint64_t) <= maxPushDataSize)
        {
            m_heapTableIndexOffset = tableIndexOffset;
            m_heapTableIndicesIndirect = true;
            m_pushDataSize = tableIndexOffset + sizeof(uint64_t);
        }
        else
        {
            m_device->printError(
                "Push constants (%u bytes) leave no room for descriptor table indices in push data (%u bytes).",
                m_totalPushConstantSize,
                maxPushDataSize
            );
            return SLANG_FAIL;
        }
    }

    // One mapping per (set, binding), see D3. A binding's slot `k` in a table with base index
    // `b` is at heap offset `(b + slot + k) * slotSize`.
    m_heapMappings.clear();
    for (size_t set = 0; set < m_descriptorSets.size(); ++set)
    {
        const DescriptorSetInfo* info = m_descriptorSets[set];
        if (!info)
            continue;
        const HeapTableIndices& tables = m_heapTableIndices[set];
        for (const auto& binding : info->vkBindings)
        {
            const DescriptorSetInfo::HeapBinding& heapBinding = info->getHeapBinding(binding.binding);

            // The base fields address the resource heap, or the sampler heap for samplers.
            // Combined image samplers take their sampler from the sampler table.
            const bool isSampler = binding.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER;
            const bool isCombined = binding.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            const uint32_t baseSlot = isSampler ? heapBinding.samplerSlot : heapBinding.resourceSlot;
            const uint32_t baseTable = isSampler ? tables.sampler : tables.resource;
            const uint32_t baseStride = isSampler ? samplerSlotSize : resourceSlotSize;
            SLANG_RHI_ASSERT(baseSlot != DescriptorSetInfo::kNoHeapSlot && baseTable != kNoTableIndex);

            VkDescriptorSetAndBindingMappingEXT mapping = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_AND_BINDING_MAPPING_EXT};
            mapping.descriptorSet = uint32_t(set);
            mapping.firstBinding = binding.binding;
            mapping.bindingCount = 1;
            mapping.resourceMask = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
            if (!m_heapTableIndicesIndirect)
            {
                mapping.source = VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_PUSH_INDEX_EXT;
                VkDescriptorMappingSourcePushIndexEXT& source = mapping.sourceData.pushIndex;
                source.heapOffset = baseSlot * baseStride;
                source.pushOffset = m_heapTableIndexOffset + baseTable * sizeof(uint32_t);
                source.heapIndexStride = baseStride;
                source.heapArrayStride = baseStride;
                if (isCombined)
                {
                    source.samplerHeapOffset = heapBinding.samplerSlot * samplerSlotSize;
                    source.samplerPushOffset = m_heapTableIndexOffset + tables.sampler * sizeof(uint32_t);
                    source.samplerHeapIndexStride = samplerSlotSize;
                    source.samplerHeapArrayStride = samplerSlotSize;
                }
            }
            else
            {
                mapping.source = VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_INDIRECT_INDEX_EXT;
                VkDescriptorMappingSourceIndirectIndexEXT& source = mapping.sourceData.indirectIndex;
                source.heapOffset = baseSlot * baseStride;
                source.pushOffset = m_heapTableIndexOffset;
                source.addressOffset = baseTable * sizeof(uint32_t);
                source.heapIndexStride = baseStride;
                source.heapArrayStride = baseStride;
                if (isCombined)
                {
                    source.samplerHeapOffset = heapBinding.samplerSlot * samplerSlotSize;
                    source.samplerPushOffset = m_heapTableIndexOffset;
                    source.samplerAddressOffset = tables.sampler * sizeof(uint32_t);
                    source.samplerHeapIndexStride = samplerSlotSize;
                    source.samplerHeapArrayStride = samplerSlotSize;
                }
            }
            m_heapMappings.push_back(mapping);
        }
    }

    // Slang reserves a descriptor set for bindless resources (`__slang_resource_heap`) in every
    // program. Map it onto the bindless heap regions; mappings for bindings a shader does not
    // use are allowed. See D7, step A.
    //
    // The reservation is made before some sets are placed (e.g. entry point parameter blocks
    // in synthetic-resource programs), so it can name a set that shader parameters use. Such a
    // program cannot use bindless handles in descriptor set mode either, which binds the
    // bindless set after all other sets; it gets no bindless mapping, since mappings must not
    // overlap.
    SlangInt bindlessSet = m_programLayout->getBindlessSpaceIndex();
    if (bindlessSet >= 0 && m_device->m_bindlessDescriptorSet && m_device->m_bindlessDescriptorSet->hasHeapRegions())
    {
        bool setInUse = size_t(bindlessSet) < m_descriptorSets.size() && m_descriptorSets[bindlessSet];
        if (!setInUse)
            m_device->m_bindlessDescriptorSet->addHeapMappings(uint32_t(bindlessSet), m_heapMappings);
    }

    return SLANG_OK;
}

/// Add all the descriptor sets implied by this root object and sub-objects

Result RootShaderObjectLayoutImpl::addAllDescriptorSets()
{
    if (m_explicitDescriptorSetCount)
    {
        // Child layouts are borrowed unchanged; the root owns reflected,
        // synthetic, and empty sets at the remaining explicit locations.
        for (const auto& set : getOwnDescriptorSets())
            m_descriptorSets[set.space] = &set;
        return SLANG_OK;
    }

    SLANG_RETURN_ON_FAIL(addAllDescriptorSetsRec(this));

    // Note: the descriptor ranges/sets for direct entry point parameters
    // were already enumerated into the ranges/sets of the root object itself,
    // so we don't wnat to add them again.
    //
    // We do however have to deal with the possibility that an entry
    // point could introduce "child" descriptor sets, e.g., because it
    // has a `ParameterBlock<X>` parameter.
    //
    for (auto& entryPoint : getEntryPoints())
    {
        SLANG_RETURN_ON_FAIL(addChildDescriptorSetsRec(entryPoint.layout));
    }

    return SLANG_OK;
}

/// Recurisvely add descriptor sets defined by `layout` and sub-objects

Result RootShaderObjectLayoutImpl::addAllDescriptorSetsRec(ShaderObjectLayoutImpl* layout)
{
    // Ordinary programs use contiguous sets in traversal order. Synthetic
    // programs assemble their explicit set locations in addAllDescriptorSets.
    for (auto& descSetInfo : layout->getOwnDescriptorSets())
    {
        m_descriptorSets.push_back(&descSetInfo);
    }

    SLANG_RETURN_ON_FAIL(addChildDescriptorSetsRec(layout));
    return SLANG_OK;
}

/// Recurisvely add descriptor sets defined by sub-objects of `layout`

Result RootShaderObjectLayoutImpl::addChildDescriptorSetsRec(ShaderObjectLayoutImpl* layout)
{
    for (auto& subObject : layout->getSubObjectRanges())
    {
        const auto& bindingRange = layout->getBindingRange(subObject.bindingRangeIndex);
        switch (bindingRange.bindingType)
        {
        case slang::BindingType::ParameterBlock:
            SLANG_RETURN_ON_FAIL(addAllDescriptorSetsRec(subObject.layout));
            break;

        default:
            if (auto subObjectLayout = subObject.layout)
            {
                SLANG_RETURN_ON_FAIL(addChildDescriptorSetsRec(subObject.layout));
            }
            break;
        }
    }

    return SLANG_OK;
}

/// Add all the push-constant ranges implied by this root object and sub-objects

Result RootShaderObjectLayoutImpl::addAllPushConstantRanges()
{
    SLANG_RETURN_ON_FAIL(addAllPushConstantRangesRec(this));

    for (auto& entryPoint : getEntryPoints())
    {
        SLANG_RETURN_ON_FAIL(addChildPushConstantRangesRec(entryPoint.layout));
    }

    return SLANG_OK;
}

/// Recurisvely add push-constant ranges defined by `layout` and sub-objects

Result RootShaderObjectLayoutImpl::addAllPushConstantRangesRec(ShaderObjectLayoutImpl* layout)
{
    // TODO: This logic assumes that push-constant ranges are all contiguous
    // and have been allocated in a global order that matches the order
    // of enumeration here.

    for (auto pushConstantRange : layout->getOwnPushConstantRanges())
    {
        pushConstantRange.offset = m_totalPushConstantSize;
        m_totalPushConstantSize += pushConstantRange.size;

        m_allPushConstantRanges.push_back(pushConstantRange);
    }

    SLANG_RETURN_ON_FAIL(addChildPushConstantRangesRec(layout));
    return SLANG_OK;
}

/// Recurisvely add push-constant ranges defined by sub-objects of `layout`

Result RootShaderObjectLayoutImpl::addChildPushConstantRangesRec(ShaderObjectLayoutImpl* layout)
{
    for (auto& subObject : layout->getSubObjectRanges())
    {
        if (auto subObjectLayout = subObject.layout)
        {
            SLANG_RETURN_ON_FAIL(addAllPushConstantRangesRec(subObject.layout));
        }
    }

    return SLANG_OK;
}

Result RootShaderObjectLayoutImpl::Builder::build(RootShaderObjectLayoutImpl** outLayout)
{
    if (m_program->getSpecializationParamCount() == 0)
    {
        size_t totalDescriptorSetCount = m_syntheticResources
                                             ? m_explicitDescriptorSets.size()
                                             : m_descriptorSetBuildInfos.size() + m_childDescriptorSetCount;
        if (m_device->m_bindlessDescriptorSet)
            totalDescriptorSetCount++;
        if (totalDescriptorSetCount > kMaxDescriptorSets)
        {
            m_device->handleMessage(
                DebugMessageType::Error,
                DebugMessageSource::Layer,
                "Descriptor set count exceeds Vulkan layout limit"
            );
            return SLANG_E_INVALID_ARG;
        }
    }

    RefPtr<RootShaderObjectLayoutImpl> layout = new RootShaderObjectLayoutImpl();
    SLANG_RETURN_ON_FAIL(layout->_init(this));
    returnRefPtr(outLayout, layout);
    return SLANG_OK;
}

Result RootShaderObjectLayoutImpl::Builder::addGlobalParams(slang::VariableLayoutReflection* globalsLayout)
{
    SLANG_RETURN_ON_FAIL(setElementTypeLayout(globalsLayout->getTypeLayout()));
    m_globalSpace = getElementSpace(globalsLayout, m_elementTypeLayout);

    // We need to populate our descriptor sets/ranges with information
    // from the layout of the global scope.
    //
    // While we expect that the parameter in the global scope start
    // at an offset of zero, it is also worth querying the offset
    // information because it could impact the locations assigned
    // for handling static specialization cases.
    //
    BindingOffset offset(globalsLayout);

    // Note: We are adding descriptor ranges here based directly on
    // the type of the global-scope layout. The type layout for the
    // global scope will either be something like a `struct GlobalParams`
    // that contains all the global-scope parameters or a `ConstantBuffer<GlobalParams>`
    // and in either case the `_addDescriptorRangesAsValue` can properly
    // add all the ranges implied.
    //
    // As a result we don't require any special-case logic here to
    // deal with the possibility of a "default" constant buffer allocated
    // for global-scope parameters of uniform/ordinary type.
    //
    return _addDescriptorRangesAsValue(globalsLayout->getTypeLayout(), offset);
}

Result RootShaderObjectLayoutImpl::Builder::addEntryPoint(EntryPointLayout* entryPointLayout)
{
    auto slangEntryPointLayout = entryPointLayout->getSlangLayout();
    auto entryPointVarLayout = slangEntryPointLayout->getVarLayout();

    // Get the base offset from Slang's reflection for this entry point.
    BindingOffset entryPointOffset(entryPointVarLayout);

    EntryPointInfo info;
    info.layout = entryPointLayout;
    info.offset = entryPointOffset;
    info.offset.space = getElementSpace(entryPointVarLayout, entryPointLayout->getElementTypeLayout());
    info.paramsSize = entryPointLayout->getTotalOrdinaryDataSize();

    auto entryPointTypeLayout = entryPointVarLayout->getTypeLayout();

    if (slangEntryPointLayout->getStage() == SLANG_STAGE_RAY_GENERATION &&
        entryPointTypeLayout->getKind() == slang::TypeReflection::Kind::ConstantBuffer)
    {
        // For raygen entry points, ordinary data is stored in the shader binding table (SBT),
        // not in push constants or a constant buffer.

        // Slang wraps entry point parameters in ConstantBuffer<T> or PushConstantBuffer<T>.
        // We unwrap the wrapper and process only the inner descriptor ranges, without adding
        // a constant buffer descriptor or push constant range.
        uint32_t subObjectRangeCount = entryPointTypeLayout->getSubObjectRangeCount();
        for (uint32_t r = 0; r < subObjectRangeCount; ++r)
        {
            auto bindingRangeIndex = entryPointTypeLayout->getSubObjectRangeBindingRangeIndex(r);
            auto bindingType = entryPointTypeLayout->getBindingRangeType(bindingRangeIndex);

            if (bindingType == slang::BindingType::ConstantBuffer || bindingType == slang::BindingType::PushConstant)
            {
                auto wrapperLayout = entryPointTypeLayout->getBindingRangeLeafTypeLayout(bindingRangeIndex);
                auto elementVarLayout = wrapperLayout->getElementVarLayout();

                BindingOffset elementOffset = entryPointOffset;
                elementOffset += BindingOffset(elementVarLayout);

                SLANG_RETURN_ON_FAIL(_addDescriptorRangesAsValue(elementVarLayout->getTypeLayout(), elementOffset));
            }
        }
    }
    else
    {
        // For unwrapped raygen parameters and non-raygen entry points, process normally.
        // ConstantBuffer/PushConstant handling will set up push constants and descriptors.
        SLANG_RETURN_ON_FAIL(_addDescriptorRangesAsValue(entryPointTypeLayout, entryPointOffset));
    }

    m_entryPoints.push_back(info);

    m_childDescriptorSetCount += entryPointLayout->getTotalDescriptorSetCount();
    return SLANG_OK;
}

} // namespace rhi::vk
