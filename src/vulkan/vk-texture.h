#pragma once

#include "vk-base.h"
#include "vk-memory-allocator.h"
#include "vk-descriptor-heap.h"

namespace rhi::vk {

Result getVkImageCreateInfo(const TextureDesc& desc, bool addCopyDestination, VkImageCreateInfo* outImageInfo);

class TextureImpl : public Texture
{
public:
    TextureImpl(Device* device, const TextureDesc& desc);
    ~TextureImpl();

    virtual void deleteThis() override;

    // IResource implementation
    virtual SLANG_NO_THROW Result SLANG_MCALL getNativeHandle(NativeHandle* outHandle) override;

    // ITexture implementation
    virtual SLANG_NO_THROW Result SLANG_MCALL getSharedHandle(NativeHandle* outHandle) override;

public:
    struct View
    {
        VkImageView imageView = VK_NULL_HANDLE;
        VkImageLayout imageLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    };

    View getView(Format format, TextureAspect aspect, const SubresourceRange& range, bool isRenderTarget);

    /// The create info that `getView` uses for the view (also used for descriptor heap descriptors).
    VkImageViewCreateInfo getViewCreateInfo(
        Format format,
        TextureAspect aspect,
        const SubresourceRange& range,
        bool isRenderTarget
    ) const;

    VkImage m_image = VK_NULL_HANDLE;
    VkFormat m_vkformat = VK_FORMAT_UNDEFINED;
    /// Memory backing the image. Empty for placed textures (bound to the resource heap's memory),
    /// swap chain textures and textures created from native handles.
    VmaAllocation m_allocation = VK_NULL_HANDLE;
    // False for swap chain or externally-owned native images.
    bool m_shouldDestroyImage = true;
    // True if this texture is created from a swap chain buffer.
    // Swap chain textures are deleted immediately when deleteThis() is called.
    bool m_isSwapchainTexture = false;
    bool m_isSwapchainInitialState = false;

    struct ViewKey
    {
        Format format;
        TextureAspect aspect;
        SubresourceRange range;
        bool isRenderTarget;
        bool operator==(const ViewKey& other) const
        {
            return format == other.format && aspect == other.aspect && range == other.range &&
                   isRenderTarget == other.isRenderTarget;
        }
    };

    struct ViewKeyHasher
    {
        size_t operator()(const ViewKey& key) const
        {
            size_t hash = 0;
            hash_combine(hash, key.format);
            hash_combine(hash, key.aspect);
            hash_combine(hash, key.range.layer);
            hash_combine(hash, key.range.layerCount);
            hash_combine(hash, key.range.mip);
            hash_combine(hash, key.range.mipCount);
            return hash;
        }
    };

    std::unordered_map<ViewKey, View, ViewKeyHasher> m_views;
};

class TextureViewImpl : public TextureView
{
public:
    TextureViewImpl(TextureImpl* texture, const TextureViewDesc& desc);
    ~TextureViewImpl();

    // IResource implementation
    virtual SLANG_NO_THROW Result SLANG_MCALL getNativeHandle(NativeHandle* outHandle) override;

    // ITextureView implementation
    virtual SLANG_NO_THROW ITexture* SLANG_MCALL getTexture() override { return m_texture; }
    virtual SLANG_NO_THROW Result SLANG_MCALL getDescriptorHandle(
        DescriptorHandleAccess access,
        DescriptorHandle* outHandle
    ) override;
    virtual SLANG_NO_THROW Result SLANG_MCALL getCombinedTextureSamplerDescriptorHandle(
        DescriptorHandle* outHandle
    ) override;

public:
    TextureImpl::View getView();
    TextureImpl::View getRenderTargetView();

    /// Descriptor heap mode: the descriptor bytes for binding this view as a sampled image
    /// (VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE) or storage image (VK_DESCRIPTOR_TYPE_STORAGE_IMAGE).
    /// Cached on first use. Returns null if the device does not use descriptor heaps.
    const HeapDescriptor* getHeapDescriptor(VkDescriptorType type);

    // Immutable borrowed association; TextureView pairs each consumer reference with a texture reference.
    TextureImpl* m_texture;
    /// Descriptor handles (texture read, texture write, combined texture/sampler).
    DescriptorHandle m_descriptorHandle[3];
    /// Cached descriptor heap descriptors (sampled image, storage image).
    HeapDescriptor m_heapDescriptors[2];
    bool m_hasHeapDescriptor[2] = {false, false};
};

} // namespace rhi::vk
