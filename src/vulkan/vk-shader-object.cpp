#include "vk-shader-object.h"
#include "vk-device.h"
#include "vk-buffer.h"
#include "vk-texture.h"
#include "vk-sampler.h"
#include "vk-acceleration-structure.h"
#include "vk-shader-object-layout.h"
#include "vk-bindless-descriptor-set.h"
#include "vk-descriptor-set-writer.h"
#include "vk-descriptor-heap-writer.h"
#include "vk-descriptor-allocator.h"

#include "../state-tracking.h"

#include <string>

namespace rhi::vk {

/// Initial capacity of the resource state arrays in `BindingDataImpl`, which are
/// allocated on first use and then grow by doubling.
static constexpr uint32_t kMinResourceStateCapacity = 16;

inline void writeBufferState(
    BindingDataImpl* bindingData,
    ArenaAllocator* allocator,
    BufferImpl* buffer,
    ResourceState state
)
{
    if (bindingData->bufferStateCount >= bindingData->bufferStateCapacity)
    {
        bindingData->bufferStateCapacity = max(kMinResourceStateCapacity, bindingData->bufferStateCapacity * 2);
        BindingDataImpl::BufferState* newBufferStates =
            allocator->allocate<BindingDataImpl::BufferState>(bindingData->bufferStateCapacity);
        if (bindingData->bufferStateCount > 0)
        {
            std::memcpy(
                newBufferStates,
                bindingData->bufferStates,
                bindingData->bufferStateCount * sizeof(BindingDataImpl::BufferState)
            );
        }
        bindingData->bufferStates = newBufferStates;
    }
    bindingData->bufferStates[bindingData->bufferStateCount++] = {buffer, state};
}

inline void writeTextureState(
    BindingDataImpl* bindingData,
    ArenaAllocator* allocator,
    TextureViewImpl* textureView,
    ResourceState state
)
{
    if (bindingData->textureStateCount >= bindingData->textureStateCapacity)
    {
        bindingData->textureStateCapacity = max(kMinResourceStateCapacity, bindingData->textureStateCapacity * 2);
        BindingDataImpl::TextureState* newTextureStates =
            allocator->allocate<BindingDataImpl::TextureState>(bindingData->textureStateCapacity);
        if (bindingData->textureStateCount > 0)
        {
            std::memcpy(
                newTextureStates,
                bindingData->textureStates,
                bindingData->textureStateCount * sizeof(BindingDataImpl::TextureState)
            );
        }
        bindingData->textureStates = newTextureStates;
    }
    bindingData->textureStates[bindingData->textureStateCount++] = {textureView, state};
}


template<typename Writer>
Result BindingDataBuilderT<Writer>::bindAsRoot(
    RootShaderObject* shaderObject,
    RootShaderObjectLayoutImpl* specializedLayout,
    BindingDataImpl*& outBindingData
)
{
    // Create a new set of binding data to populate.
    // TODO: In the future we should lookup the cache for existing
    // binding data and reuse that if possible.
    m_bindingData = m_allocator->allocate<BindingDataImpl>();
    m_bindingCache->bindingData.push_back(m_bindingData);

    // Discard writes left over from a previous bind that failed part way.
    m_writer->reset();

    // The resource state arrays are allocated on first use and grow as needed
    // (see writeBufferState / writeTextureState), so binds without resources
    // allocate nothing and others only allocate what they use.
    m_bindingData->bufferStateCapacity = 0;
    m_bindingData->bufferStates = nullptr;
    m_bindingData->bufferStateCount = 0;
    m_bindingData->textureStateCapacity = 0;
    m_bindingData->textureStates = nullptr;
    m_bindingData->textureStateCount = 0;

    m_bindingData->pipelineLayout = specializedLayout->m_pipelineLayout;
    m_bindingData->descriptorSets = nullptr;
    m_bindingData->descriptorSetCount = 0;
    m_bindingData->useDescriptorHeap = kUseDescriptorHeap;
    m_bindingData->pushData = nullptr;
    m_bindingData->pushDataSize = 0;
    m_rootLayout = specializedLayout;

    uint32_t totalDescriptorSetCount = specializedLayout->getTotalDescriptorSetCount();
    if constexpr (!kUseDescriptorHeap)
    {
        if (m_device->m_bindlessDescriptorSet)
        {
            // The bindless descriptor set is always the last descriptor set in the pipeline layout.
            // We need to add one more descriptor set to the count to account for it.
            totalDescriptorSetCount++;
        }
    }
    else
    {
        // Base slot indices of the descriptor tables, filled as the tables are allocated.
        m_tableIndices = m_allocator->allocate<uint32_t>(specializedLayout->m_heapTableIndexCount);
        std::memset(m_tableIndices, 0, specializedLayout->m_heapTableIndexCount * sizeof(uint32_t));
    }
    m_sets = m_allocator->allocate<SetHandle>(totalDescriptorSetCount);
    m_useExplicitDescriptorSets = specializedLayout->m_explicitDescriptorSetCount != 0;
    m_setCount = specializedLayout->m_explicitDescriptorSetCount;

    m_pushConstantRanges = specializedLayout->getAllPushConstantRanges();

    m_bindingData->pushConstantRanges = m_allocator->allocate<VkPushConstantRange>(m_pushConstantRanges.size());
    m_bindingData->pushConstantData = m_allocator->allocate<void*>(m_pushConstantRanges.size());
    m_bindingData->pushConstantCount = 0;

    // Allocate entry point data storage for ray tracing SBT.
    size_t entryPointCount = specializedLayout->m_entryPoints.size();
    m_bindingData->entryPointCount = (uint32_t)entryPointCount;
    if (specializedLayout->findEntryPointIndex(VK_SHADER_STAGE_RAYGEN_BIT_KHR) != -1)
    {
        m_bindingData->entryPointData = m_allocator->allocate<BindingDataImpl::EntryPointData>(entryPointCount);
        for (size_t i = 0; i < entryPointCount; ++i)
        {
            m_bindingData->entryPointData[i].data = nullptr;
            m_bindingData->entryPointData[i].size = 0;
        }
    }
    else
    {
        m_bindingData->entryPointData = nullptr;
    }

    BindingOffset offset = {};
    offset.space = specializedLayout->m_globalSpace;

    // Note: the operations here are quite similar to what `bindAsParameterBlock` does.
    // The key difference in practice is that we do *not* make use of the adjustment
    // that `bindOrdinaryDataBufferIfNeeded` applied to the offset passed into it.
    //
    // The reason for this difference in behavior is that the layout information
    // for root shader parameters is in practice *already* offset appropriately
    // (so that it ends up using absolute offsets).
    //
    // TODO: One more wrinkle here is that the `ordinaryDataBufferOffset` below
    // might not be correct if `binding=0,set=0` was already claimed via explicit
    // binding information. We should really be getting the offset information for
    // the ordinary data buffer directly from the reflection information for
    // the global scope.

    SLANG_RETURN_ON_FAIL(allocateDescriptorSets(shaderObject, offset, specializedLayout));

    BindingOffset ordinaryDataBufferOffset = offset;
    SLANG_RETURN_ON_FAIL(bindOrdinaryDataBufferIfNeeded(shaderObject, ordinaryDataBufferOffset, specializedLayout));

    SLANG_RETURN_ON_FAIL(bindAsValue(shaderObject, offset, specializedLayout));

    for (size_t i = 0; i < entryPointCount; ++i)
    {
        auto entryPoint = shaderObject->m_entryPoints[i];
        const auto& entryPointInfo = specializedLayout->m_entryPoints[i];
        EntryPointLayout* entryPointLayout = entryPointInfo.layout;

        // Note: we do *not* need to add the entry point offset
        // information to the global `offset` because the
        // `RootShaderObjectLayout` has already baked any offsets
        // from the global layout into the `entryPointInfo`.

        SLANG_RETURN_ON_FAIL(bindAsEntryPoint(entryPoint, entryPointInfo.offset, entryPointLayout, (uint32_t)i));
    }

    if constexpr (!kUseDescriptorHeap)
    {
        // Assign bindless descriptor set to the last slot if available.
        if (m_device->m_bindlessDescriptorSet)
        {
            m_sets[m_setCount++] = m_device->m_bindlessDescriptorSet->m_descriptorSet;
        }

        // Write all descriptors recorded above with a single vkUpdateDescriptorSets call.
        m_writer->flush();

        m_bindingData->descriptorSets = m_sets;
        m_bindingData->descriptorSetCount = m_setCount;
    }
    else
    {
        // Write the uniform buffer descriptors recorded above with a single call.
        SLANG_RETURN_ON_FAIL(m_writer->flush());
        SLANG_RETURN_ON_FAIL(writePushData());
    }

    outBindingData = m_bindingData;

    return SLANG_OK;
}

template<typename Writer>
Result BindingDataBuilderT<Writer>::bindAsEntryPoint(
    ShaderObject* shaderObject,
    const BindingOffset& inOffset,
    EntryPointLayout* layout,
    uint32_t entryPointIndex
)
{
    if (layout->getSlangLayout()->getStage() != SLANG_STAGE_RAY_GENERATION)
    {
        // For non-raygen entry points, ordinary data goes into push constants.
        return bindAsPushConstantBuffer(shaderObject, inOffset, layout);
    }

    // For raygen entry points, ordinary data is stored in the SBT instead.
    if (shaderObject->m_data.size())
    {
        SLANG_RHI_ASSERT(m_bindingData->entryPointData && entryPointIndex < m_bindingData->entryPointCount);
        BindingDataImpl::EntryPointData& epData = m_bindingData->entryPointData[entryPointIndex];
        epData.size = shaderObject->m_data.size();
        epData.data = m_allocator->allocate(epData.size);
        ::memcpy(epData.data, shaderObject->m_data.data(), epData.size);
    }

    SLANG_RETURN_ON_FAIL(bindAsValue(shaderObject, inOffset, layout));

    return SLANG_OK;
}

template<typename Writer>
Result BindingDataBuilderT<Writer>::bindAsPushConstantBuffer(
    ShaderObject* shaderObject,
    const BindingOffset& inOffset,
    ShaderObjectLayoutImpl* specializedLayout
)
{
    BindingOffset offset = inOffset;

    if (shaderObject->m_data.size())
    {
        // The offset identifies a range in the flattened pipeline layout. Increment it
        // before recursing so any push constants nested in this object's contents use
        // the following ranges.
        const auto pushConstantRangeIndex = offset.pushConstantRange++;
        SLANG_RHI_ASSERT(pushConstantRangeIndex < m_pushConstantRanges.size());
        const auto& pushConstantRange = m_pushConstantRanges[pushConstantRangeIndex];
        SLANG_RHI_ASSERT(pushConstantRange.size == shaderObject->m_data.size());

        const uint32_t index = m_bindingData->pushConstantCount++;
        SLANG_RHI_ASSERT(index < m_pushConstantRanges.size());
        m_bindingData->pushConstantRanges[index] = pushConstantRange;
        m_bindingData->pushConstantData[index] = m_allocator->allocate(pushConstantRange.size);
        SLANG_RETURN_ON_FAIL(shaderObject->writeOrdinaryData(
            m_bindingData->pushConstantData[index],
            pushConstantRange.size,
            specializedLayout
        ));
    }

    // Resources and nested parameter blocks in the push-constant element type still
    // need their normal recursive binding treatment.
    SLANG_RETURN_ON_FAIL(bindAsValue(shaderObject, offset, specializedLayout));

    return SLANG_OK;
}


template<typename Writer>
Result BindingDataBuilderT<Writer>::bindOrdinaryDataBufferIfNeeded(
    ShaderObject* shaderObject,
    BindingOffset& ioOffset,
    ShaderObjectLayoutImpl* specializedLayout
)
{
    uint32_t size = specializedLayout->getTotalOrdinaryDataSize();
    if (size == 0)
    {
        return SLANG_OK;
    }

    TransientBufferArena::Allocation allocation;
    SLANG_RETURN_ON_FAIL(m_constantBufferArena->allocate(size, &allocation));
    SLANG_RETURN_ON_FAIL(shaderObject->writeOrdinaryData(allocation.mappedData, size, specializedLayout));

    // If we did indeed need/create a buffer, then we must bind it into
    // the given `descriptorSet` and update the base range index for
    // subsequent binding operations to account for it.
    //
    m_writer->writeBuffer(
        m_sets[ioOffset.bindingSet],
        ioOffset.binding,
        0,
        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        checked_cast<BufferImpl*>(allocation.buffer),
        {allocation.offset, size}
    );
    ioOffset.binding++;

    return SLANG_OK;
}

template<typename Writer>
Result BindingDataBuilderT<Writer>::bindAsValue(
    ShaderObject* shaderObject,
    const BindingOffset& offset,
    ShaderObjectLayoutImpl* specializedLayout
)
{
    // We start by iterating over the "simple" (non-sub-object) binding
    // ranges and writing them to the descriptor sets that are being
    // passed down.
    //
    for (auto bindingRangeInfo : specializedLayout->getBindingRanges())
    {
        BindingOffset rangeOffset = offset;
        rangeOffset.bindingSet += bindingRangeInfo.setOffset;
        rangeOffset.binding += bindingRangeInfo.bindingOffset;

        uint32_t binding = rangeOffset.binding;

        uint32_t slotIndex = bindingRangeInfo.slotIndex;
        uint32_t count = bindingRangeInfo.count;

        switch (bindingRangeInfo.bindingType)
        {
        case slang::BindingType::ConstantBuffer:
        case slang::BindingType::ParameterBlock:
        case slang::BindingType::ExistentialValue:
        case slang::BindingType::PushConstant:
            break;

        case slang::BindingType::Texture:
        case slang::BindingType::MutableTexture:
        {
            const SetHandle& descriptorSet = m_sets[rangeOffset.bindingSet];
            VkDescriptorType descriptorType = bindingRangeInfo.bindingType == slang::BindingType::Texture
                                                  ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
                                                  : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            ResourceState requiredState = bindingRangeInfo.bindingType == slang::BindingType::Texture
                                              ? ResourceState::ShaderResource
                                              : ResourceState::UnorderedAccess;
            for (uint32_t i = 0; i < count; ++i)
            {
                const ResourceSlot& slot = shaderObject->m_slots[slotIndex + i];
                TextureViewImpl* textureView = checked_cast<TextureViewImpl*>(slot.resource.get());
                m_writer->writeTexture(descriptorSet, binding, i, descriptorType, textureView);
                if (textureView)
                {
                    writeTextureState(m_bindingData, m_allocator, textureView, requiredState);
                }
            }
            break;
        }
        case slang::BindingType::CombinedTextureSampler:
        {
            const SetHandle& descriptorSet = m_sets[rangeOffset.bindingSet];
            ResourceState requiredState = ResourceState::ShaderResource;
            for (uint32_t i = 0; i < count; ++i)
            {
                const ResourceSlot& slot = shaderObject->m_slots[slotIndex + i];
                TextureViewImpl* textureView = checked_cast<TextureViewImpl*>(slot.resource.get());
                SamplerImpl* sampler = checked_cast<SamplerImpl*>(slot.resource2.get());
                m_writer->writeTextureSampler(descriptorSet, binding, i, textureView, sampler);
                if (textureView)
                {
                    writeTextureState(m_bindingData, m_allocator, textureView, requiredState);
                }
            }
            break;
        }
        case slang::BindingType::Sampler:
        {
            const SetHandle& descriptorSet = m_sets[rangeOffset.bindingSet];
            for (uint32_t i = 0; i < count; ++i)
            {
                const ResourceSlot& slot = shaderObject->m_slots[slotIndex + i];
                SamplerImpl* sampler = checked_cast<SamplerImpl*>(slot.resource.get());
                m_writer->writeSampler(descriptorSet, binding, i, sampler);
            }
            break;
        }
        case slang::BindingType::RawBuffer:
        case slang::BindingType::MutableRawBuffer:
        {
            const SetHandle& descriptorSet = m_sets[rangeOffset.bindingSet];
            // TODO: should RawBuffer map to VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER?
            VkDescriptorType descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            ResourceState requiredState = bindingRangeInfo.bindingType == slang::BindingType::RawBuffer
                                              ? ResourceState::ShaderResource
                                              : ResourceState::UnorderedAccess;
            for (uint32_t i = 0; i < count; ++i)
            {
                const ResourceSlot& slot = shaderObject->m_slots[slotIndex + i];
                BufferImpl* buffer = checked_cast<BufferImpl*>(slot.resource.get());
                m_writer->writeBuffer(descriptorSet, binding, i, descriptorType, buffer, slot.bufferRange);
                if (buffer)
                {
                    writeBufferState(m_bindingData, m_allocator, buffer, requiredState);
                }
            }
            break;
        }
        case slang::BindingType::TypedBuffer:
        case slang::BindingType::MutableTypedBuffer:
        {
            const SetHandle& descriptorSet = m_sets[rangeOffset.bindingSet];
            VkDescriptorType descriptorType = bindingRangeInfo.bindingType == slang::BindingType::TypedBuffer
                                                  ? VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER
                                                  : VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER;
            ResourceState requiredState = bindingRangeInfo.bindingType == slang::BindingType::TypedBuffer
                                              ? ResourceState::ShaderResource
                                              : ResourceState::UnorderedAccess;
            for (uint32_t i = 0; i < count; ++i)
            {
                const ResourceSlot& slot = shaderObject->m_slots[slotIndex + i];
                BufferImpl* buffer = checked_cast<BufferImpl*>(slot.resource.get());
                m_writer->writeTexelBuffer(
                    descriptorSet,
                    binding,
                    i,
                    descriptorType,
                    buffer,
                    slot.format,
                    slot.bufferRange
                );
                if (buffer)
                {
                    writeBufferState(m_bindingData, m_allocator, buffer, requiredState);
                }
            }
            break;
        }
        case slang::BindingType::RayTracingAccelerationStructure:
        {
            const SetHandle& descriptorSet = m_sets[rangeOffset.bindingSet];
            for (uint32_t i = 0; i < count; ++i)
            {
                const ResourceSlot& slot = shaderObject->m_slots[slotIndex + i];
                AccelerationStructureImpl* as = checked_cast<AccelerationStructureImpl*>(slot.resource.get());
                m_writer->writeAccelerationStructure(descriptorSet, binding, i, as);
                if (as)
                {
                    writeBufferState(
                        m_bindingData,
                        m_allocator,
                        as->m_buffer,
                        ResourceState::AccelerationStructureRead
                    );
                }
            }
            break;
        }

        case slang::BindingType::VaryingInput:
        case slang::BindingType::VaryingOutput:
            break;

        default:
        {
            std::string message = "Unsupported binding type: " + std::to_string((int)bindingRangeInfo.bindingType);
            SLANG_RHI_ASSERT_FAILURE(message.c_str());
            return SLANG_FAIL;
        }
        }
    }

    // Once we've handled the simple binding ranges, we move on to the
    // sub-object ranges, which are generally more involved.
    //
    for (const auto& subObjectRange : specializedLayout->getSubObjectRanges())
    {
        const auto& bindingRangeInfo = specializedLayout->getBindingRange(subObjectRange.bindingRangeIndex);
        auto count = bindingRangeInfo.count;
        auto subObjectIndex = bindingRangeInfo.subObjectIndex;

        auto subObjectLayout = subObjectRange.layout;

        // The starting offset to use for the sub-object
        // has already been computed and stored as part
        // of the layout, so we can get to the starting
        // offset for the range easily.
        //
        BindingOffset rangeOffset = offset;
        rangeOffset += subObjectRange.offset;

        BindingOffset rangeStride = subObjectRange.stride;
        // Separate the block's own set from the base of its nested blocks.
        uint64_t blockSpace = rangeOffset.space;
        rangeOffset.space += subObjectRange.elementSpace;

        switch (bindingRangeInfo.bindingType)
        {
        case slang::BindingType::ConstantBuffer:
        {
            BindingOffset objOffset = rangeOffset;
            for (uint32_t i = 0; i < count; ++i)
            {
                // Binding a constant buffer sub-object is simple enough:
                // we just call `bindAsConstantBuffer` on it to bind
                // the ordinary data buffer (if needed) and any other
                // bindings it recursively contains.
                //
                ShaderObject* subObject = shaderObject->m_objects[subObjectIndex + i];
                SLANG_RETURN_ON_FAIL(bindAsConstantBuffer(subObject, objOffset, subObjectLayout));

                // When dealing with arrays of sub-objects, we need to make
                // sure to increment the offset for each subsequent object
                // by the appropriate stride.
                //
                objOffset += rangeStride;
            }
        }
        break;
        case slang::BindingType::ParameterBlock:
        {
            BindingOffset objOffset = rangeOffset;
            for (uint32_t i = 0; i < count; ++i)
            {
                // The case for `ParameterBlock<X>` is not that different
                // from `ConstantBuffer<X>`, except that we call `bindAsParameterBlock`
                // instead (understandably).
                //
                ShaderObject* subObject = shaderObject->m_objects[subObjectIndex + i];
                if (m_useExplicitDescriptorSets)
                    objOffset.bindingSet = uint32_t(blockSpace + i * rangeStride.space);
                SLANG_RETURN_ON_FAIL(bindAsParameterBlock(subObject, objOffset, subObjectLayout));
                objOffset += rangeStride;
            }
        }
        break;

        case slang::BindingType::PushConstant:
        {
            BindingOffset objOffset = rangeOffset;
            for (uint32_t i = 0; i < count; ++i)
            {
                ShaderObject* subObject = shaderObject->m_objects[subObjectIndex + i];
                SLANG_RETURN_ON_FAIL(bindAsPushConstantBuffer(subObject, objOffset, subObjectLayout));
                objOffset += rangeStride;
            }
        }
        break;

        case slang::BindingType::ExistentialValue:
            // Interface/existential-type sub-object ranges are the most complicated case.
            //
            // First, we can only bind things if we have static specialization information
            // to work with, which is exactly the case where `subObjectLayout` will be
            // non-null.
            //
            if (subObjectLayout)
            {
                // Interface-typed sub-object ranges are no longer supported
                // after pending data layout APIs have been removed.
            }
            break;
        case slang::BindingType::RawBuffer:
        case slang::BindingType::MutableRawBuffer:
            // No action needed for sub-objects bound though a `StructuredBuffer`.
            break;
        default:
            SLANG_RHI_ASSERT_FAILURE("Unsupported sub-object type");
            return SLANG_FAIL;
            break;
        }
    }

    return SLANG_OK;
}

template<typename Writer>
Result BindingDataBuilderT<Writer>::allocateDescriptorSets(
    ShaderObject* shaderObject,
    const BindingOffset& offset,
    ShaderObjectLayoutImpl* specializedLayout
)
{
    // The number of sets to allocate and their layouts was already pre-computed
    // as part of the shader object layout, so we use that information here.
    //
    // A shader object can own multiple descriptor sets. This is expected for
    // layouts that preserve explicit Vulkan set numbers, such as programs with
    // synthetic resources whose compiler metadata reports a non-zero set.
    for (const auto& descriptorSetInfo : specializedLayout->getOwnDescriptorSets())
    {
        // For each set, we need to write it into the set of descriptor sets
        // being used for binding. This is done both so that other steps
        // in binding can find the set to fill it in, but also so that
        // we can bind all the descriptor sets to the pipeline when the
        // time comes.
        //
        uint32_t setIndex =
            m_useExplicitDescriptorSets ? offset.bindingSet + uint32_t(descriptorSetInfo.space) : m_setCount++;
        SLANG_RHI_ASSERT(setIndex < m_setCount);

        if constexpr (!kUseDescriptorHeap)
        {
            m_sets[setIndex] = m_descriptorSetAllocator->allocate(descriptorSetInfo.descriptorSetLayout).handle;
        }
        else
        {
            // A set becomes a resource and a sampler table, whose base slot indices are
            // passed to the shader through push data.
            DescriptorHeapTables& tables = m_sets[setIndex];
            SLANG_RETURN_ON_FAIL(m_writer->allocateTables(descriptorSetInfo, tables));
            SLANG_RHI_ASSERT(setIndex < m_rootLayout->m_heapTableIndices.size());
            const auto& tableIndices = m_rootLayout->m_heapTableIndices[setIndex];
            if (tableIndices.resource != RootShaderObjectLayoutImpl::kNoTableIndex)
                m_tableIndices[tableIndices.resource] = tables.resourceBase;
            if (tableIndices.sampler != RootShaderObjectLayoutImpl::kNoTableIndex)
                m_tableIndices[tableIndices.sampler] = tables.samplerBase;
        }
    }

    return SLANG_OK;
}

template<typename Writer>
Result BindingDataBuilderT<Writer>::bindAsParameterBlock(
    ShaderObject* shaderObject,
    const BindingOffset& inOffset,
    ShaderObjectLayoutImpl* specializedLayout
)
{
    // Because we are binding into a nested parameter block,
    // any texture/buffer/sampler bindings will now want to
    // write into the sets we allocate for this object and
    // not the sets for any parent object(s).
    //
    BindingOffset offset = inOffset;
    if (!m_useExplicitDescriptorSets)
        offset.bindingSet = m_setCount;
    offset.binding = 0;

    // Note: Interface-type binding handling has been simplified
    // now that pending data layout APIs have been removed.

    // Each parameter block owns and allocates its sets, even when its absolute
    // placement is explicit. Synthetic sets never contribute bindings to them.
    SLANG_RETURN_ON_FAIL(allocateDescriptorSets(shaderObject, offset, specializedLayout));

    SLANG_RHI_ASSERT(offset.bindingSet <= m_setCount);
    SLANG_RETURN_ON_FAIL(bindAsConstantBuffer(shaderObject, offset, specializedLayout));

    return SLANG_OK;
}

template<typename Writer>
Result BindingDataBuilderT<Writer>::bindAsConstantBuffer(
    ShaderObject* shaderObject,
    const BindingOffset& inOffset,
    ShaderObjectLayoutImpl* specializedLayout
)
{
    // To bind an object as a constant buffer, we first
    // need to bind its ordinary data (if any) into an
    // ordinary data buffer, and then bind it as a "value"
    // which handles any of its recursively-contained bindings.
    //
    // The one detail is taht when binding the ordinary data
    // buffer we need to adjust the `binding` index used for
    // subsequent operations based on whether or not an ordinary
    // data buffer was used (and thus consumed a `binding`).
    //
    BindingOffset offset = inOffset;
    SLANG_RETURN_ON_FAIL(bindOrdinaryDataBufferIfNeeded(shaderObject, /*inout*/ offset, specializedLayout));
    SLANG_RETURN_ON_FAIL(bindAsValue(shaderObject, offset, specializedLayout));
    return SLANG_OK;
}

template<typename Writer>
Result BindingDataBuilderT<Writer>::writePushData()
{
    // Heap mode: push data holds the push constants at their offsets, followed by the
    // descriptor table indices or the address of a buffer holding them (see D4).
    RootShaderObjectLayoutImpl* layout = m_rootLayout;
    const uint32_t size = layout->m_pushDataSize;
    if (size == 0)
        return SLANG_OK;

    uint8_t* pushData = static_cast<uint8_t*>(m_allocator->allocate(size));
    std::memset(pushData, 0, size);
    for (uint32_t i = 0; i < m_bindingData->pushConstantCount; ++i)
    {
        const VkPushConstantRange& range = m_bindingData->pushConstantRanges[i];
        SLANG_RHI_ASSERT(range.offset + range.size <= size);
        std::memcpy(pushData + range.offset, m_bindingData->pushConstantData[i], range.size);
    }
    m_bindingData->pushConstantCount = 0;

    const uint32_t tableIndexSize = layout->m_heapTableIndexCount * sizeof(uint32_t);
    if (tableIndexSize)
    {
        if (!layout->m_heapTableIndicesIndirect)
        {
            std::memcpy(pushData + layout->m_heapTableIndexOffset, m_tableIndices, tableIndexSize);
        }
        else
        {
            TransientBufferArena::Allocation allocation;
            SLANG_RETURN_ON_FAIL(m_constantBufferArena->allocate(tableIndexSize, &allocation));
            std::memcpy(allocation.mappedData, m_tableIndices, tableIndexSize);
            uint64_t address = allocation.buffer->getDeviceAddress() + allocation.offset;
            std::memcpy(pushData + layout->m_heapTableIndexOffset, &address, sizeof(address));
        }
    }

    m_bindingData->pushData = pushData;
    m_bindingData->pushDataSize = size;
    return SLANG_OK;
}

template struct BindingDataBuilderT<DescriptorSetWriter>;
template struct BindingDataBuilderT<DescriptorHeapWriter>;

} // namespace rhi::vk
