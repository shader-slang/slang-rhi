#include "wgpu-shader-object-layout.h"
#include "wgpu-device.h"
#include "wgpu-shader-program.h"

#include <algorithm>

namespace rhi::wgpu {

// The register space that the sub-object offsets of a scope (the global scope or an
// entry point) are relative to. `elementType` is the scope's element type layout
// with any wrapper removed. When the scope has ordinary (uniform) data, Slang wraps
// it in a compiler-generated parameter group (a constant buffer), so the variable's
// type layout differs from `elementType`, and the wrapper's element can reserve
// register spaces of its own, which are added here. For example, with
// `uniform uint k;` beside a `ParameterBlock<X>`, the block's offset is relative to
// the wrapper's element, not to the scope.
static uint64_t getElementSpace(slang::VariableLayoutReflection* variable, slang::TypeLayoutReflection* elementType)
{
    uint64_t space = variable->getOffset(SLANG_PARAMETER_CATEGORY_SUB_ELEMENT_REGISTER_SPACE);
    auto* type = variable->getTypeLayout();
    if (type != elementType)
        space += type->getElementVarLayout()->getOffset(SLANG_PARAMETER_CATEGORY_SUB_ELEMENT_REGISTER_SPACE);
    return space;
}

inline WGPUTextureViewDimension getViewDimension(SlangResourceShape shape)
{
    switch (shape & ~(SLANG_TEXTURE_SHADOW_FLAG | SLANG_TEXTURE_MULTISAMPLE_FLAG))
    {
    case SLANG_TEXTURE_1D:
        return WGPUTextureViewDimension_1D;
    case SLANG_TEXTURE_2D:
        return WGPUTextureViewDimension_2D;
    case SLANG_TEXTURE_2D_ARRAY:
        return WGPUTextureViewDimension_2DArray;
    case SLANG_TEXTURE_CUBE:
        return WGPUTextureViewDimension_Cube;
    case SLANG_TEXTURE_CUBE_ARRAY:
        return WGPUTextureViewDimension_CubeArray;
    case SLANG_TEXTURE_3D:
        return WGPUTextureViewDimension_3D;
    default:
        break;
    }
    return WGPUTextureViewDimension_Undefined;
}

inline WGPUTextureSampleType getSampleType(slang::TypeReflection* type)
{
    slang::TypeReflection::ScalarType scalarType = type->getScalarType();
    if (scalarType == slang::TypeReflection::ScalarType::None)
    {
        scalarType = type->getElementType()->getScalarType();
    }
    switch (scalarType)
    {
    case slang::TypeReflection::ScalarType::None:
        return WGPUTextureSampleType_Float;
    case slang::TypeReflection::ScalarType::Void:
    case slang::TypeReflection::ScalarType::Bool:
        return WGPUTextureSampleType_Undefined;
    case slang::TypeReflection::ScalarType::Int8:
    case slang::TypeReflection::ScalarType::Int16:
    case slang::TypeReflection::ScalarType::Int32:
    case slang::TypeReflection::ScalarType::Int64:
        return WGPUTextureSampleType_Sint;
    case slang::TypeReflection::ScalarType::UInt8:
    case slang::TypeReflection::ScalarType::UInt16:
    case slang::TypeReflection::ScalarType::UInt32:
    case slang::TypeReflection::ScalarType::UInt64:
        return WGPUTextureSampleType_Uint;
    case slang::TypeReflection::ScalarType::Float16:
    case slang::TypeReflection::ScalarType::Float32:
    case slang::TypeReflection::ScalarType::Float64:
        return WGPUTextureSampleType_Float;
    default:
        break;
    }
    return WGPUTextureSampleType_Undefined;
}

// Use an explicit format when present, otherwise match Slang's inferred 32-bit format.
static WGPUTextureFormat getStorageTextureFormat(SlangImageFormat format, slang::TypeReflection* textureType)
{
    switch (format)
    {
#define FORMAT(slangFormat, wgpuFormat)                                                                                \
    case SLANG_IMAGE_FORMAT_##slangFormat:                                                                             \
        return WGPUTextureFormat_##wgpuFormat;
        FORMAT(rgba32f, RGBA32Float)
        FORMAT(rgba32i, RGBA32Sint)
        FORMAT(rgba32ui, RGBA32Uint)
        FORMAT(rgba16f, RGBA16Float)
        FORMAT(rgba16i, RGBA16Sint)
        FORMAT(rgba16ui, RGBA16Uint)
        FORMAT(rgba8, RGBA8Unorm)
        FORMAT(rgba8_snorm, RGBA8Snorm)
        FORMAT(rgba8i, RGBA8Sint)
        FORMAT(rgba8ui, RGBA8Uint)
        FORMAT(bgra8, BGRA8Unorm)
        FORMAT(rg32f, RG32Float)
        FORMAT(rg32i, RG32Sint)
        FORMAT(rg32ui, RG32Uint)
        FORMAT(r32f, R32Float)
        FORMAT(r32i, R32Sint)
        FORMAT(r32ui, R32Uint)
#undef FORMAT
    case SLANG_IMAGE_FORMAT_unknown:
        break;
    default:
        return WGPUTextureFormat_Undefined;
    }

    auto elementType = textureType->getResourceResultType();
    uint32_t componentCount = 1;
    if (elementType->getKind() == slang::TypeReflection::Kind::Vector)
    {
        componentCount = elementType->getElementCount();
        elementType = elementType->getElementType();
    }
    static const WGPUTextureFormat kFloatFormats[] = {
        WGPUTextureFormat_R32Float,
        WGPUTextureFormat_RG32Float,
        WGPUTextureFormat_Undefined,
        WGPUTextureFormat_RGBA32Float,
    };
    static const WGPUTextureFormat kSintFormats[] = {
        WGPUTextureFormat_R32Sint,
        WGPUTextureFormat_RG32Sint,
        WGPUTextureFormat_Undefined,
        WGPUTextureFormat_RGBA32Sint,
    };
    static const WGPUTextureFormat kUintFormats[] = {
        WGPUTextureFormat_R32Uint,
        WGPUTextureFormat_RG32Uint,
        WGPUTextureFormat_Undefined,
        WGPUTextureFormat_RGBA32Uint,
    };
    if (componentCount < 1 || componentCount > 4)
        return WGPUTextureFormat_Undefined;
    switch (elementType->getScalarType())
    {
    case slang::TypeReflection::ScalarType::Float32:
        return kFloatFormats[componentCount - 1];
    case slang::TypeReflection::ScalarType::Int32:
        return kSintFormats[componentCount - 1];
    case slang::TypeReflection::ScalarType::UInt32:
        return kUintFormats[componentCount - 1];
    default:
        return WGPUTextureFormat_Undefined;
    }
}

uint32_t ShaderObjectLayoutImpl::Builder::findOrAddDescriptorSet(uint32_t space)
{
    auto it = m_mapSpaceToDescriptorSetIndex.find(space);
    if (it != m_mapSpaceToDescriptorSetIndex.end())
        return it->second;

    DescriptorSetInfo info = {};
    info.space = space;

    uint32_t index = m_descriptorSetBuildInfos.size();
    m_descriptorSetBuildInfos.push_back(info);

    m_mapSpaceToDescriptorSetIndex.emplace(space, index);
    return index;
}

/// Add any descriptor ranges implied by this object containing a leaf
/// sub-object described by `typeLayout`, at the given `offset`.

void ShaderObjectLayoutImpl::Builder::_addDescriptorRangesAsValue(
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
        uint32_t descriptorSetIndex =
            findOrAddDescriptorSet(offset.bindingSet + typeLayout->getDescriptorSetSpaceOffset(i));
        SLANG_UNUSED(descriptorSetIndex);
    }

    // For actually populating the descriptor sets we prefer to enumerate
    // the binding ranges of the type instead of the descriptor sets.
    //
    SlangInt bindRangeCount = typeLayout->getBindingRangeCount();
    for (SlangInt bindingRangeIndex = 0; bindingRangeIndex < bindRangeCount; ++bindingRangeIndex)
    {
        slang::BindingType bindingRangeType = typeLayout->getBindingRangeType(bindingRangeIndex);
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
        }

        // Given a binding range we are interested in, we will then enumerate
        // its contained descriptor ranges.

        SlangInt descriptorRangeCount = typeLayout->getBindingRangeDescriptorRangeCount(bindingRangeIndex);
        if (descriptorRangeCount == 0)
            continue;
        auto slangDescriptorSetIndex = typeLayout->getBindingRangeDescriptorSetIndex(bindingRangeIndex);
        auto descriptorSetIndex = findOrAddDescriptorSet(
            offset.bindingSet + typeLayout->getDescriptorSetSpaceOffset(slangDescriptorSetIndex)
        );
        auto& descriptorSetInfo = m_descriptorSetBuildInfos[descriptorSetIndex];

        SlangInt firstDescriptorRangeIndex = typeLayout->getBindingRangeFirstDescriptorRangeIndex(bindingRangeIndex);
        for (SlangInt j = 0; j < descriptorRangeCount; ++j)
        {
            SlangInt descriptorRangeIndex = firstDescriptorRangeIndex + j;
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

            WGPUBindGroupLayoutEntry entry = {};
            entry.binding = offset.binding + (uint32_t)typeLayout->getDescriptorSetDescriptorRangeIndexOffset(
                                                 slangDescriptorSetIndex,
                                                 descriptorRangeIndex
                                             );

            slang::TypeReflection* leafType = typeLayout->getBindingRangeLeafTypeLayout(bindingRangeIndex)->getType();

            switch (slangDescriptorType)
            {
            case slang::BindingType::Sampler:
                // Slang exposes both sampler kinds as SamplerState reflection;
                // their built-in type names distinguish comparison samplers.
                entry.sampler.type = leafType->getName() && !std::strcmp(leafType->getName(), "SamplerComparisonState")
                                         ? WGPUSamplerBindingType_Comparison
                                         : WGPUSamplerBindingType_Filtering;
                break;
            case slang::BindingType::CombinedTextureSampler:
                SLANG_RHI_ASSERT_FAILURE("CombinedTextureSampler is not supported");
                break;
            case slang::BindingType::Texture:
                entry.texture.sampleType = (leafType->getResourceShape() & SLANG_TEXTURE_SHADOW_FLAG)
                                               ? WGPUTextureSampleType_Depth
                                               : getSampleType(leafType->getResourceResultType());
                entry.texture.viewDimension = getViewDimension(leafType->getResourceShape());
                entry.texture.multisampled = (leafType->getResourceShape() & SLANG_TEXTURE_MULTISAMPLE_FLAG) ? 1 : 0;
                if (entry.texture.multisampled && entry.texture.sampleType == WGPUTextureSampleType_Float)
                    entry.texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
                break;
            case slang::BindingType::MutableTexture:
                switch (leafType->getResourceAccess())
                {
                case SLANG_RESOURCE_ACCESS_WRITE:
                    entry.storageTexture.access = WGPUStorageTextureAccess_WriteOnly;
                    break;
                case SLANG_RESOURCE_ACCESS_READ:
                    entry.storageTexture.access = WGPUStorageTextureAccess_ReadOnly;
                    break;
                case SLANG_RESOURCE_ACCESS_READ_WRITE:
                    entry.storageTexture.access = WGPUStorageTextureAccess_ReadWrite;
                    break;
                default:
                    break;
                }
                entry.storageTexture.format =
                    getStorageTextureFormat(typeLayout->getBindingRangeImageFormat(bindingRangeIndex), leafType);
                entry.storageTexture.viewDimension = getViewDimension(leafType->getResourceShape());
                break;
            case slang::BindingType::TypedBuffer:
            case slang::BindingType::RawBuffer:
                entry.buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
                break;
            case slang::BindingType::MutableTypedBuffer:
            case slang::BindingType::MutableRawBuffer:
                entry.buffer.type = WGPUBufferBindingType_Storage;
                break;
            case slang::BindingType::InputRenderTarget:
                break;
            case slang::BindingType::InlineUniformData:
                break;
            case slang::BindingType::RayTracingAccelerationStructure:
                break;
            case slang::BindingType::ConstantBuffer:
                entry.buffer.type = WGPUBufferBindingType_Uniform;
                break;
            default:
                break;
            }

            descriptorSetInfo.entries.push_back(entry);
        }
    }

    // We skipped over the sub-object ranges when adding descriptors above,
    // and now we will address that oversight by iterating over just
    // the sub-object ranges.
    //
    SlangInt subObjectRangeCount = typeLayout->getSubObjectRangeCount();
    for (SlangInt subObjectRangeIndex = 0; subObjectRangeIndex < subObjectRangeCount; ++subObjectRangeIndex)
    {
        SlangInt bindingRangeIndex = typeLayout->getSubObjectRangeBindingRangeIndex(subObjectRangeIndex);
        slang::BindingType bindingType = typeLayout->getBindingRangeType(bindingRangeIndex);

        slang::TypeLayoutReflection* subObjectTypeLayout = typeLayout->getBindingRangeLeafTypeLayout(bindingRangeIndex);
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

            _addDescriptorRangesAsConstantBuffer(elementTypeLayout, containerOffset, elementOffset);
        }
        break;
        }
    }
} // namespace rhi::wgpu

/// Add the descriptor ranges implied by a `ConstantBuffer<X>` where `X` is
/// described by `elementTypeLayout`.
///
/// The `containerOffset` and `elementOffset` are the binding offsets that
/// should apply to the buffer itself and the contents of the buffer, respectively.
///
void ShaderObjectLayoutImpl::Builder::_addDescriptorRangesAsConstantBuffer(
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
        auto descriptorSetIndex = findOrAddDescriptorSet(containerOffset.bindingSet);
        auto& descriptorSetInfo = m_descriptorSetBuildInfos[descriptorSetIndex];
        WGPUBindGroupLayoutEntry entry = {};
        entry.binding = containerOffset.binding;
        entry.buffer.type = WGPUBufferBindingType_Uniform;
        entry.buffer.hasDynamicOffset = false;
        entry.buffer.minBindingSize = elementTypeLayout->getSize(SLANG_PARAMETER_CATEGORY_UNIFORM);
        descriptorSetInfo.entries.push_back(entry);
    }

    _addDescriptorRangesAsValue(elementTypeLayout, elementOffset);
}

/// Add binding ranges to this shader object layout, as implied by the given
/// `typeLayout`

void ShaderObjectLayoutImpl::Builder::addBindingRanges(slang::TypeLayoutReflection* typeLayout)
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
            slotIndex = m_slotCount;
            m_slotCount += count;
            break;
        case slang::BindingType::Sampler:
            slotIndex = m_slotCount;
            m_slotCount += count;
            m_totalBindingCount += 1;
            break;
        case slang::BindingType::VaryingInput:
        case slang::BindingType::VaryingOutput:
            break;
        default:
            slotIndex = m_slotCount;
            m_slotCount += count;
            m_totalBindingCount += 1;
            break;
        }

        BindingRangeInfo bindingRangeInfo;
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

            SlangInt set = typeLayout->getDescriptorSetSpaceOffset(descriptorSetIndex);
            SlangInt bindingOffset =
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
        slang::BindingType slangBindingType = typeLayout->getBindingRangeType(bindingRangeIndex);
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
            ShaderObjectLayoutImpl::createForElementType(
                m_device,
                m_session,
                subTypeLayout,
                subObjectLayout.writeRef()
            );
        }
        break;

        case slang::BindingType::ExistentialValue:
            // Interface-type ranges are no longer supported after pending data removal.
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
        // Only a parameter group (block or constant buffer) has an element var
        // layout, and only its element can reserve the spaces of nested blocks;
        // any other leaf keeps `elementSpace` at zero.
        if (auto elementVarLayout = slangLeafTypeLayout->getElementVarLayout())
            subObjectRange.elementSpace =
                elementVarLayout->getOffset(SLANG_PARAMETER_CATEGORY_SUB_ELEMENT_REGISTER_SPACE);

        switch (slangBindingType)
        {
        case slang::BindingType::ParameterBlock:
            m_childDescriptorSetCount += subObjectLayout->getTotalDescriptorSetCount();
            break;

        case slang::BindingType::ConstantBuffer:
            m_childDescriptorSetCount += subObjectLayout->getChildDescriptorSetCount();
            m_totalBindingCount += subObjectLayout->getTotalBindingCount();
            break;

        case slang::BindingType::ExistentialValue:
            if (subObjectLayout)
            {
                m_childDescriptorSetCount += subObjectLayout->getChildDescriptorSetCount();
                m_totalBindingCount += subObjectLayout->getTotalBindingCount();
            }
            break;

        default:
            break;
        }

        m_subObjectRanges.push_back(subObjectRange);
    }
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

    addBindingRanges(typeLayout);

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
    builder.setElementTypeLayout(elementType);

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
    builder._addDescriptorRangesAsConstantBuffer(builder.m_elementTypeLayout, containerOffset, elementOffset);
    return builder.build(outLayout);
}

ShaderObjectLayoutImpl::~ShaderObjectLayoutImpl() = default;

Result ShaderObjectLayoutImpl::_init(const Builder* builder)
{
    auto device = builder->m_device;

    initBase(device, builder->m_session, builder->m_elementTypeLayout);

    m_bindingRanges = builder->m_bindingRanges;

    m_descriptorSetInfos = _Move(builder->m_descriptorSetBuildInfos);
    m_slotCount = builder->m_slotCount;
    m_childDescriptorSetCount = builder->m_childDescriptorSetCount;
    m_totalBindingCount = builder->m_totalBindingCount;
    m_subObjectCount = builder->m_subObjectCount;
    m_subObjectRanges = builder->m_subObjectRanges;
    m_totalOrdinaryDataSize = builder->m_totalOrdinaryDataSize;

    m_containerType = builder->m_containerType;

    // Native layouts are created at the root, where compiled resource usage and
    // shader stage visibility are known for this program.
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

void EntryPointLayout::Builder::addEntryPointParams(slang::EntryPointLayout* entryPointLayout)
{
    m_slangEntryPointLayout = entryPointLayout;
    setElementTypeLayout(entryPointLayout->getTypeLayout());

    // Note: we do not bother adding any descriptor sets/ranges here,
    // because the descriptor ranges of an entry point will simply
    // be allocated as part of the descriptor sets for the root
    // shader object.
}

Result EntryPointLayout::_init(const Builder* builder)
{
    SLANG_RETURN_ON_FAIL(Super::_init(builder));

    m_slangEntryPointLayout = builder->m_slangEntryPointLayout;
    return SLANG_OK;
}

RootShaderObjectLayoutImpl::~RootShaderObjectLayoutImpl()
{
    if (m_pipelineLayout)
    {
        m_device->m_ctx.api.wgpuPipelineLayoutRelease(m_pipelineLayout);
    }
    for (auto layout : m_bindGroupLayouts)
        m_device->m_ctx.api.wgpuBindGroupLayoutRelease(layout);
}

Result RootShaderObjectLayoutImpl::create(
    DeviceImpl* device,
    slang::IComponentType* program,
    slang::ProgramLayout* programLayout,
    RootShaderObjectLayoutImpl** outLayout
)
{
    RootShaderObjectLayoutImpl::Builder builder(device, program, programLayout);
    builder.addGlobalParams(programLayout->getGlobalParamsVarLayout());

    SlangInt entryPointCount = programLayout->getEntryPointCount();
    for (SlangInt e = 0; e < entryPointCount; ++e)
    {
        auto slangEntryPoint = programLayout->getEntryPointByIndex(e);

        EntryPointLayout::Builder entryPointBuilder(device, program->getSession());
        entryPointBuilder.addEntryPointParams(slangEntryPoint);

        RefPtr<EntryPointLayout> entryPointLayout;
        SLANG_RETURN_ON_FAIL(entryPointBuilder.build(entryPointLayout.writeRef()));

        builder.addEntryPoint(entryPointLayout);
    }

    SLANG_RETURN_ON_FAIL(builder.build(outLayout));

    return SLANG_OK;
}

Result RootShaderObjectLayoutImpl::_init(const Builder* builder)
{
    auto device = builder->m_device;

    SLANG_RETURN_ON_FAIL(Super::_init(builder));

    m_program = builder->m_program;
    m_programLayout = builder->m_programLayout;
    m_entryPoints = _Move(builder->m_entryPoints);
    m_globalSpace = builder->m_globalSpace;
    m_device = device;

    // Binding layouts must wait until specialization is complete.
    if (m_program->getSpecializationParamCount() != 0)
        return SLANG_OK;

    // Collect reflected entries now; native layouts are finalized after shader
    // compilation when the first pipeline is created.
    SLANG_RETURN_ON_FAIL(addAllDescriptorSets());

    return SLANG_OK;
}

Result RootShaderObjectLayoutImpl::ensurePipelineLayout(const ShaderProgramImpl* program)
{
    std::call_once(
        m_pipelineLayoutOnce,
        [&]()
        {
            m_pipelineLayoutResult = createPipelineLayout(program);
        }
    );
    return m_pipelineLayoutResult;
}

Result RootShaderObjectLayoutImpl::createPipelineLayout(const ShaderProgramImpl* program)
{
    auto device = m_device;

    // WGSL modules omit unused globals. WebGPU also requires every binding in
    // an explicit layout to be populated, even when the shader does not use it.
    // Usage travels with compiled WGSL, including when loaded from the cache.
    // Requesting Slang metadata here would regenerate code on a cache hit.
    const auto& modules = program->m_modules;
    if (modules.empty())
        return SLANG_FAIL;
    std::vector<WGPUShaderStage> stages(modules.size());
    for (size_t i = 0; i < modules.size(); ++i)
    {
        switch (modules[i].stage)
        {
        case SLANG_STAGE_VERTEX:
            stages[i] = WGPUShaderStage_Vertex;
            break;
        case SLANG_STAGE_FRAGMENT:
            stages[i] = WGPUShaderStage_Fragment;
            break;
        case SLANG_STAGE_COMPUTE:
            stages[i] = WGPUShaderStage_Compute;
            break;
        default:
            return SLANG_E_NOT_AVAILABLE;
        }
    }
    for (size_t set = 0; set < m_bindGroupLayoutEntries.size(); ++set)
    {
        auto& entries = m_bindGroupLayoutEntries[set];
        for (auto& entry : entries)
        {
            entry.visibility = WGPUShaderStage_None;
            for (size_t i = 0; i < modules.size(); ++i)
            {
                const auto& bindings = modules[i].usedBindings;
                if (std::any_of(
                        bindings.begin(),
                        bindings.end(),
                        [&](const auto& binding)
                        {
                            return binding.group == set && binding.binding == entry.binding;
                        }
                    ))
                    entry.visibility |= stages[i];
            }
        }
        entries.erase(
            std::remove_if(
                entries.begin(),
                entries.end(),
                [](const auto& entry)
                {
                    return entry.visibility == WGPUShaderStage_None;
                }
            ),
            entries.end()
        );
        for (const auto& entry : entries)
        {
            if (entry.storageTexture.access != WGPUStorageTextureAccess_BindingNotUsed &&
                entry.storageTexture.format == WGPUTextureFormat_Undefined)
            {
                device->printError("WebGPU storage texture requires a supported explicit or inferred format.");
                return SLANG_E_NOT_AVAILABLE;
            }
        }
        WGPUBindGroupLayoutDescriptor desc = {};
        desc.entries = entries.data();
        desc.entryCount = entries.size();
        auto layout = device->m_ctx.api.wgpuDeviceCreateBindGroupLayout(device->m_ctx.device, &desc);
        if (layout)
            m_bindGroupLayouts.push_back(layout);
        if (!layout)
            return SLANG_FAIL;
    }

    // Create the pipeline layout from the program's finalized bind groups.
    WGPUPipelineLayoutDescriptor pipelineLayoutDesc = {};
    pipelineLayoutDesc.bindGroupLayouts = m_bindGroupLayouts.data();
    pipelineLayoutDesc.bindGroupLayoutCount = (uint32_t)m_bindGroupLayouts.size();
    m_pipelineLayout = m_device->m_ctx.api.wgpuDeviceCreatePipelineLayout(m_device->m_ctx.device, &pipelineLayoutDesc);
    return m_pipelineLayout ? SLANG_OK : SLANG_FAIL;
}

/// Add all the descriptor sets implied by this root object and sub-objects

Result RootShaderObjectLayoutImpl::addAllDescriptorSets()
{
    // The root's own sets were recorded with absolute register spaces, so their
    // base is 0. The offsets of its sub-objects are relative to the global scope's
    // element, so their base is `m_globalSpace` (see `getElementSpace`).
    SLANG_RETURN_ON_FAIL(addOwnDescriptorSets(this, 0));
    SLANG_RETURN_ON_FAIL(addChildDescriptorSetsRec(this, m_globalSpace));

    // Note: the descriptor ranges/sets for direct entry point parameters
    // were already enumerated into the ranges/sets of the root object itself,
    // so we don't wnat to add them again.
    //
    // We do however have to deal with the possibility that an entry
    // point could introduce "child" descriptor sets, e.g., because it
    // has a `ParameterBlock<X>` parameter.
    //
    for (const auto& entryPoint : m_entryPoints)
    {
        SLANG_RETURN_ON_FAIL(addChildDescriptorSetsRec(entryPoint.layout, entryPoint.offset.space));
    }

    return SLANG_OK;
}

/// Add the descriptor sets that `layout` itself owns

Result RootShaderObjectLayoutImpl::addOwnDescriptorSets(ShaderObjectLayoutImpl* layout, uint64_t baseSpace)
{
    // WGSL uses the register space as the `@group` index, so each set of
    // `layout` goes at `baseSpace` (the register space Slang reflects for the
    // object; 0 for the root) plus its own space. A gap in the spaces (e.g. a
    // resource declared in `space1` with nothing in `space0`) leaves an empty
    // bind group, which gets an empty layout. Binding places the sets the same
    // way (see `BindingDataBuilder::allocateDescriptorSets`).
    for (auto& descSetInfo : layout->getOwnDescriptorSets())
    {
        // `space` is only ever assigned from a uint32_t, so it is never negative.
        SLANG_RHI_ASSERT(descSetInfo.space >= 0);
        uint64_t set = baseSpace + uint64_t(descSetInfo.space);
        if (set >= kMaxDescriptorSets)
            return SLANG_E_NOT_AVAILABLE;
        if (m_bindGroupLayoutEntries.size() <= set)
            m_bindGroupLayoutEntries.resize(size_t(set) + 1);
        // A group may be empty padding left by an earlier gap, but must not
        // already hold another object's bindings.
        SLANG_RHI_ASSERT(m_bindGroupLayoutEntries[size_t(set)].empty());
        if (!m_bindGroupLayoutEntries[size_t(set)].empty())
            return SLANG_E_INVALID_ARG;
        m_bindGroupLayoutEntries[size_t(set)] = descSetInfo.entries;
    }

    return SLANG_OK;
}

/// Recursively add the descriptor sets that the sub-objects of `layout` own

Result RootShaderObjectLayoutImpl::addChildDescriptorSetsRec(ShaderObjectLayoutImpl* layout, uint64_t baseSpace)
{
    for (const auto& subObject : layout->m_subObjectRanges)
    {
        const auto& bindingRange = layout->m_bindingRanges[subObject.bindingRangeIndex];
        switch (bindingRange.bindingType)
        {
        case slang::BindingType::ParameterBlock:
            // Each block in an array of blocks gets its own register space(s).
            for (uint32_t i = 0; i < bindingRange.count; ++i)
            {
                uint64_t blockSpace = baseSpace + subObject.offset.space + i * subObject.stride.space;
                if (blockSpace >= kMaxDescriptorSets)
                    return SLANG_E_NOT_AVAILABLE;
                SLANG_RETURN_ON_FAIL(addOwnDescriptorSets(subObject.layout, blockSpace));
                SLANG_RETURN_ON_FAIL(addChildDescriptorSetsRec(subObject.layout, blockSpace + subObject.elementSpace));
            }
            break;

        default:
            if (auto subObjectLayout = subObject.layout)
            {
                SLANG_RETURN_ON_FAIL(addChildDescriptorSetsRec(
                    subObject.layout,
                    baseSpace + subObject.offset.space + subObject.elementSpace
                ));
            }
            break;
        }
    }

    return SLANG_OK;
}

Result RootShaderObjectLayoutImpl::Builder::build(RootShaderObjectLayoutImpl** outLayout)
{
    RefPtr<RootShaderObjectLayoutImpl> layout = new RootShaderObjectLayoutImpl();
    SLANG_RETURN_ON_FAIL(layout->_init(this));
    returnRefPtr(outLayout, layout);
    return SLANG_OK;
}

void RootShaderObjectLayoutImpl::Builder::addGlobalParams(slang::VariableLayoutReflection* globalsLayout)
{
    setElementTypeLayout(globalsLayout->getTypeLayout());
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
    _addDescriptorRangesAsValue(globalsLayout->getTypeLayout(), offset);

    // We want to keep track of the offset that was applied to "pending"
    // data because we will need it again later when it comes time to
    // actually bind things.
    //
}

void RootShaderObjectLayoutImpl::Builder::addEntryPoint(EntryPointLayout* entryPointLayout)
{
    auto slangEntryPointLayout = entryPointLayout->getSlangLayout();
    auto entryPointVarLayout = slangEntryPointLayout->getVarLayout();

    // The offset information for each entry point needs to
    // be handled uniformly now that pending data has been removed.
    // was recorded in the global-scope layout.
    //
    // TODO(tfoley): Double-check that this is correct.

    BindingOffset entryPointOffset(entryPointVarLayout);

    EntryPointInfo info;
    info.layout = entryPointLayout;
    info.offset = entryPointOffset;
    // The constructor's `space` is the entry point's own offset; its sub-objects
    // are relative to its element (as for the global scope), so replace it. The
    // Vulkan backend computes the same constructor value and does not use it either.
    info.offset.space = getElementSpace(entryPointVarLayout, entryPointLayout->getElementTypeLayout());

    // Similar to the case for the global scope, we expect the
    // type layout for the entry point parameters to be either
    // a `struct EntryPointParams` or a `PushConstantBuffer<EntryPointParams>`.
    // Rather than deal with the different cases here, we will
    // trust the `_addDescriptorRangesAsValue` code to handle
    // either case correctly.
    //
    _addDescriptorRangesAsValue(entryPointVarLayout->getTypeLayout(), entryPointOffset);

    m_entryPoints.push_back(info);
}

} // namespace rhi::wgpu
