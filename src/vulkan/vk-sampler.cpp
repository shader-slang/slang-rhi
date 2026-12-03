#include "vk-sampler.h"
#include "vk-device.h"
#include "vk-utils.h"

namespace rhi::vk {

SamplerImpl::SamplerImpl(Device* device, const SamplerDesc& desc)
    : Sampler(device, desc)
{
}

SamplerImpl::~SamplerImpl()
{
    DeviceImpl* device = getDevice<DeviceImpl>();

    if (m_descriptorHandle)
    {
        device->m_bindlessDescriptorSet->freeHandle(m_descriptorHandle);
    }

    if (m_hasRegisteredBorderColor)
    {
        device->m_api.vkUnregisterCustomBorderColorEXT(device->m_device, m_registeredBorderColorIndex);
    }

    device->m_api.vkDestroySampler(device->m_api.m_device, m_sampler, nullptr);
}

void SamplerImpl::deleteThis()
{
    getDevice<DeviceImpl>()->deferDelete(this);
}

Result SamplerImpl::getNativeHandle(NativeHandle* outHandle)
{
    outHandle->type = NativeHandleType::VkSampler;
    outHandle->value = (uint64_t)m_sampler;
    return SLANG_OK;
}

Result SamplerImpl::getDescriptorHandle(DescriptorHandle* outHandle)
{
    if (m_descriptorHandle)
    {
        *outHandle = m_descriptorHandle;
        return SLANG_OK;
    }

    DeviceImpl* device = getDevice<DeviceImpl>();

    if (!device->m_bindlessDescriptorSet)
    {
        return SLANG_E_NOT_AVAILABLE;
    }

    if (!m_descriptorHandle)
    {
        SLANG_RETURN_ON_FAIL(device->m_bindlessDescriptorSet->allocSamplerHandle(this, &m_descriptorHandle));
    }

    *outHandle = m_descriptorHandle;
    return SLANG_OK;
}

const HeapDescriptor* SamplerImpl::getHeapDescriptor()
{
    if (m_hasHeapDescriptor)
        return &m_heapDescriptor;

    DeviceImpl* device = getDevice<DeviceImpl>();
    DescriptorHeapManager* heapManager = device->m_descriptorHeapManager;
    if (!heapManager)
        return nullptr;

    SamplerCreateInfo createInfo(device->m_api, m_desc);

    // Sampler heap descriptors refer to custom border colors by a registered index.
    VkSamplerCustomBorderColorIndexCreateInfoEXT borderColorIndex = {
        VK_STRUCTURE_TYPE_SAMPLER_CUSTOM_BORDER_COLOR_INDEX_CREATE_INFO_EXT
    };
    if (createInfo.hasCustomBorderColor)
    {
        if (!device->m_api.vkRegisterCustomBorderColorEXT)
            return nullptr;
        if (!m_hasRegisteredBorderColor)
        {
            if (device->m_api.vkRegisterCustomBorderColorEXT(
                    device->m_device,
                    &createInfo.customBorderColor,
                    VK_FALSE,
                    &m_registeredBorderColorIndex
                ) != VK_SUCCESS)
                return nullptr;
            m_hasRegisteredBorderColor = true;
        }
        borderColorIndex.index = m_registeredBorderColorIndex;
        borderColorIndex.pNext = createInfo.info.pNext;
        createInfo.info.pNext = &borderColorIndex;
    }

    if (SLANG_FAILED(heapManager->writeSamplerDescriptor(createInfo.info, m_heapDescriptor)))
        return nullptr;
    m_hasHeapDescriptor = true;
    return &m_heapDescriptor;
}

SamplerCreateInfo::SamplerCreateInfo(const VulkanApi& api, const SamplerDesc& desc)
{
    VkSamplerCreateInfo& samplerInfo = info;
    samplerInfo.magFilter = translateFilterMode(desc.magFilter);
    samplerInfo.minFilter = translateFilterMode(desc.minFilter);

    samplerInfo.addressModeU = translateAddressingMode(desc.addressU);
    samplerInfo.addressModeV = translateAddressingMode(desc.addressV);
    samplerInfo.addressModeW = translateAddressingMode(desc.addressW);

    samplerInfo.anisotropyEnable = desc.maxAnisotropy > 1;
    samplerInfo.maxAnisotropy = (float)desc.maxAnisotropy;

    // Determine border color.
    // First, we check for predefined border colors.
    // If no match is found, we use custom border color if supported.
    // If custom border color is not supported, we use transparent black.
    {
        struct BorderColor
        {
            float color[4];
            VkBorderColor borderColor;
        };
        static const BorderColor borderColors[] = {
            {{0.0f, 0.0f, 0.0f, 0.0f}, VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK},
            {{0.0f, 0.0f, 0.0f, 1.0f}, VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK},
            {{1.0f, 1.0f, 1.0f, 1.0f}, VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE},
        };
        const BorderColor* borderColor = nullptr;
        for (const auto& bc : borderColors)
        {
            if (::memcmp(bc.color, desc.borderColor, 4 * sizeof(float)) == 0)
            {
                borderColor = &bc;
                samplerInfo.borderColor = bc.borderColor;
                break;
            }
        }
        if (!borderColor)
        {
            if (api.m_extendedFeatures.customBorderColorFeatures.customBorderColors)
            {
                samplerInfo.borderColor = VK_BORDER_COLOR_FLOAT_CUSTOM_EXT;
                hasCustomBorderColor = true;
                customBorderColor.customBorderColor.float32[0] = desc.borderColor[0];
                customBorderColor.customBorderColor.float32[1] = desc.borderColor[1];
                customBorderColor.customBorderColor.float32[2] = desc.borderColor[2];
                customBorderColor.customBorderColor.float32[3] = desc.borderColor[3];
                customBorderColor.pNext = samplerInfo.pNext;
                samplerInfo.pNext = &customBorderColor;
            }
            else
            {
                samplerInfo.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
            }
        }
    }

    samplerInfo.unnormalizedCoordinates = VK_FALSE;
    samplerInfo.compareEnable = desc.reductionOp == TextureReductionOp::Comparison;
    samplerInfo.compareOp = translateComparisonFunc(desc.comparisonFunc);
    samplerInfo.mipmapMode = translateMipFilterMode(desc.mipFilter);
    samplerInfo.minLod = max(0.0f, desc.minLOD);
    samplerInfo.maxLod = clamp(desc.maxLOD, samplerInfo.minLod, VK_LOD_CLAMP_NONE);

    reduction.reductionMode = translateReductionOp(desc.reductionOp);
    reduction.pNext = samplerInfo.pNext;
    samplerInfo.pNext = &reduction;
}

Result DeviceImpl::createSampler(const SamplerDesc& desc, ISampler** outSampler)
{
    SamplerCreateInfo createInfo(m_api, desc);
    const VkSamplerCreateInfo& samplerInfo = createInfo.info;

    VkSampler sampler;
    SLANG_VK_RETURN_ON_FAIL_REPORT(m_api.vkCreateSampler(m_device, &samplerInfo, nullptr, &sampler), this);

    _labelObject((uint64_t)sampler, VK_OBJECT_TYPE_SAMPLER, desc.label);

    RefPtr<SamplerImpl> samplerImpl = new SamplerImpl(this, desc);
    samplerImpl->m_sampler = sampler;
    returnComPtr(outSampler, samplerImpl);
    return SLANG_OK;
}

} // namespace rhi::vk
