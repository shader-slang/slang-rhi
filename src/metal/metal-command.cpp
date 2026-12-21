#include "metal-command.h"
#include "metal-device.h"
#include "metal-buffer.h"
#include "metal-texture.h"
#include "metal-query.h"
#include "metal-fence.h"
#include "metal-pipeline.h"
#include "metal-acceleration-structure.h"
#include "metal-shader-object.h"
#include "metal-utils.h"
#include "../strings.h"

#include <algorithm>
#include <cstdio>

namespace rhi::metal {

static void addErrorHandler(MTL::CommandBuffer* commandBuffer)
{
    commandBuffer->addCompletedHandler(^(MTL::CommandBuffer* cb) {
      if (cb->status() == MTL::CommandBufferStatusError)
      {
          NS::Error* error = cb->error();
          std::fprintf(
              stderr,
              "Metal command buffer error: %s\n",
              error ? error->localizedDescription()->utf8String() : "unknown"
          );
          SLANG_RHI_ASSERT_FAILURE("Metal command buffer error");
      }
    });
}

template<typename T>
inline bool arraysEqual(uint32_t countA, uint32_t countB, const T* a, const T* b)
{
    return (countA == countB) ? std::memcmp(a, b, countA * sizeof(T)) == 0 : false;
}

/// Records rhi commands into a Metal command buffer.
///
/// In Vulkan/D3D12, you record barriers, copies, dispatches, and draws
/// inline into a command buffer in any order. In Metal, commands are grouped
/// into typed "encoders" (render, compute, blit, acceleration structure),
/// and you can only have one active encoder at a time. Switching encoder
/// type ends the current encoder and creates a new one. This is where
/// synchronization is required for untracked resources.
///
/// Each encoder created by get*CommandEncoder() calls
/// waitForFence(m_queueFence) at creation, and endCommandEncoder() calls
/// updateFence(m_queueFence) when ending the encoder. This is analogous to
/// inserting a full pipeline barrier at every encoder transition -- it
/// ensures all writes from the previous encoder are visible to the next.
///
/// The wait is required on EVERY encoder, including non-first encoders
/// within the same command buffer. Unlike Vulkan where commands within a
/// render pass have implicit ordering guarantees, Metal encoder transitions
/// provide no automatic memory visibility for untracked resources -- the
/// fence wait/update pair is the mechanism that provides it.
///
/// Consecutive compute passes are the exception: ending a compute pass keeps
/// its encoder open, and the next compute work in it starts with a
/// memoryBarrier (buffers and textures) instead. The fence round trip costs
/// ~10x more GPU time than the barrier.
class CommandRecorder
{
public:
    DeviceImpl* m_device;

    CommandBufferImpl* m_commandBufferImpl = nullptr;
    NS::SharedPtr<MTL::CommandBuffer> m_commandBuffer;
    NS::SharedPtr<MTL::RenderCommandEncoder> m_renderCommandEncoder;
    NS::SharedPtr<MTL::ComputeCommandEncoder> m_computeCommandEncoder;
    NS::SharedPtr<MTL::AccelerationStructureCommandEncoder> m_accelerationStructureCommandEncoder;
    NS::SharedPtr<MTL::BlitCommandEncoder> m_blitCommandEncoder;

    short_vector<RefPtr<TextureViewImpl>> m_renderTargetViews;
    short_vector<RefPtr<TextureViewImpl>> m_resolveTargetViews;
    RefPtr<TextureViewImpl> m_depthStencilView;

    bool m_renderPassActive = false;
    bool m_renderStateValid = false;
    RenderState m_renderState;
    RefPtr<RenderPipelineImpl> m_renderPipeline;
    bool m_useDepthStencil = false;
    RefPtr<BufferImpl> m_indexBuffer;
    MTL::IndexType m_indexType;
    NS::UInteger m_indexSize;
    NS::UInteger m_indexBufferOffset;

    bool m_computePassActive = false;
    bool m_computeStateValid = false;
    bool m_computeEncoderHasDispatched = false;
    /// The compute pass that used m_computeCommandEncoder has ended, but the encoder is kept open
    /// for the next compute work. getComputeCommandEncoder() puts a memory barrier in front of
    /// that work, which is what ending the encoder (fence update + wait) would have given.
    bool m_computeEncoderPassEnded = false;
    RefPtr<ComputePipelineImpl> m_computePipeline;

    bool m_rayTracingPassActive = false;
    bool m_rayTracingStateValid = false;
    RefPtr<RayTracingPipelineImpl> m_rayTracingPipeline;

    BindingDataImpl* m_bindingData = nullptr;

    CommandList* m_commandList = nullptr;
    const CommandList::CommandSlot* m_currentCommand = nullptr;

    /// Query pools with timestamps sampled in the current Metal command buffer.
    short_vector<QueryPoolImpl*, 4> m_sampledQueryPools;
    /// Names of the debug groups open in the current Metal command buffer.
    std::vector<NS::SharedPtr<NS::String>> m_debugGroups;

    CommandRecorder(DeviceImpl* device)
        : m_device(device)
    {
    }

    Result record(CommandBufferImpl* commandBuffer);

    void cmdCopyBuffer(const commands::CopyBuffer& cmd);
    void cmdCopyTexture(const commands::CopyTexture& cmd);
    void cmdCopyTextureToBuffer(const commands::CopyTextureToBuffer& cmd);
    void cmdClearBuffer(const commands::ClearBuffer& cmd);
    void cmdClearTextureFloat(const commands::ClearTextureFloat& cmd);
    void cmdClearTextureUint(const commands::ClearTextureUint& cmd);
    void cmdClearTextureDepthStencil(const commands::ClearTextureDepthStencil& cmd);
    void cmdUploadTextureData(const commands::UploadTextureData& cmd);
    void cmdResolveQuery(const commands::ResolveQuery& cmd);
    void cmdBeginRenderPass(const commands::BeginRenderPass& cmd);
    void cmdEndRenderPass(const commands::EndRenderPass& cmd);
    void cmdSetRenderState(const commands::SetRenderState& cmd);
    void cmdDraw(const commands::Draw& cmd);
    void cmdDrawIndexed(const commands::DrawIndexed& cmd);
    void cmdDrawIndirect(const commands::DrawIndirect& cmd);
    void cmdDrawIndexedIndirect(const commands::DrawIndexedIndirect& cmd);
    void cmdDrawMeshTasks(const commands::DrawMeshTasks& cmd);
    void cmdBeginComputePass(const commands::BeginComputePass& cmd);
    void cmdEndComputePass(const commands::EndComputePass& cmd);
    void cmdSetComputeState(const commands::SetComputeState& cmd);
    void cmdDispatchCompute(const commands::DispatchCompute& cmd);
    void cmdDispatchComputeIndirect(const commands::DispatchComputeIndirect& cmd);
    void cmdBeginRayTracingPass(const commands::BeginRayTracingPass& cmd);
    void cmdEndRayTracingPass(const commands::EndRayTracingPass& cmd);
    void cmdSetRayTracingState(const commands::SetRayTracingState& cmd);
    void cmdDispatchRays(const commands::DispatchRays& cmd);
    void cmdBuildAccelerationStructure(const commands::BuildAccelerationStructure& cmd);
    void cmdBuildMicromap(const commands::BuildMicromap& cmd);
    void cmdCopyAccelerationStructure(const commands::CopyAccelerationStructure& cmd);
    void cmdQueryAccelerationStructureProperties(const commands::QueryAccelerationStructureProperties& cmd);
    void cmdExecuteClusterOperation(const commands::ExecuteClusterOperation& cmd);
    void cmdConvertCooperativeVectorMatrix(const commands::ConvertCooperativeVectorMatrix& cmd);
    void cmdSetBufferState(const commands::SetBufferState& cmd);
    void cmdSetTextureState(const commands::SetTextureState& cmd);
    void cmdInitializeTexture(const commands::InitializeTexture& cmd);
    void cmdGlobalBarrier(const commands::GlobalBarrier& cmd);
    void cmdAliasResources(const commands::AliasResources& cmd);
    void cmdPushDebugGroup(const commands::PushDebugGroup& cmd);
    void cmdPopDebugGroup(const commands::PopDebugGroup& cmd);
    void cmdInsertDebugMarker(const commands::InsertDebugMarker& cmd);
    void cmdWriteTimestamp(const commands::WriteTimestamp& cmd);
    void cmdExecuteCallback(const commands::ExecuteCallback& cmd);

    MTL::RenderCommandEncoder* getRenderCommandEncoder(MTL::RenderPassDescriptor* renderPassDesc);
    MTL::ComputeCommandEncoder* getComputeCommandEncoder();
    MTL::AccelerationStructureCommandEncoder* getAccelerationStructureCommandEncoder();
    MTL::BlitCommandEncoder* getBlitCommandEncoder();
    void endCommandEncoder();

    void setRenderPassTimestamps(MTL::RenderPassDescriptor* renderPassDesc);
    void addSampledQueryPool(QueryPoolImpl* queryPool);
    Result startNextCommandBuffer();
};

Result CommandRecorder::record(CommandBufferImpl* commandBuffer)
{
    m_commandBufferImpl = commandBuffer;
    m_commandBuffer = commandBuffer->m_commandBuffer;

    CommandList& commandList = commandBuffer->m_commandList;
    m_commandList = &commandList;
    auto command = commandList.getCommands();
    while (command)
    {
        m_currentCommand = command;
#define SLANG_RHI_COMMAND_EXECUTE_X(x)                                                                                 \
    case CommandID::x:                                                                                                 \
        cmd##x(commandList.getCommand<commands::x>(command));                                                          \
        break;

        switch (command->id)
        {
            SLANG_RHI_COMMANDS(SLANG_RHI_COMMAND_EXECUTE_X);
        }

#undef SLANG_RHI_COMMAND_EXECUTE_X

        command = command->next;
    }

    endCommandEncoder();

    return SLANG_OK;
}

#define NOT_SUPPORTED(interface, method) m_device->printWarning(#interface "::" #method " is not supported!")

void CommandRecorder::cmdCopyBuffer(const commands::CopyBuffer& cmd)
{
    BufferImpl* dst = checked_cast<BufferImpl*>(cmd.dst);
    BufferImpl* src = checked_cast<BufferImpl*>(cmd.src);

    auto encoder = getBlitCommandEncoder();
    encoder->copyFromBuffer(src->m_buffer.get(), cmd.srcOffset, dst->m_buffer.get(), cmd.dstOffset, cmd.size);
}

void CommandRecorder::cmdCopyTexture(const commands::CopyTexture& cmd)
{
    TextureImpl* src = checked_cast<TextureImpl*>(cmd.src);
    TextureImpl* dst = checked_cast<TextureImpl*>(cmd.dst);

    SubresourceRange srcSubresource = cmd.srcSubresource;
    SubresourceRange dstSubresource = cmd.dstSubresource;
    const Offset3D& srcOffset = cmd.srcOffset;
    const Offset3D& dstOffset = cmd.dstOffset;
    const Extent3D& extent = cmd.extent;

    auto encoder = getBlitCommandEncoder();

    if (dstSubresource.layerCount == 0 && dstSubresource.mipCount == 0 && srcSubresource.layerCount == 0 &&
        srcSubresource.mipCount == 0)
    {
        encoder->copyFromTexture(src->m_texture.get(), dst->m_texture.get());
    }
    else
    {
        // Fix up sub resource ranges.
        if (dstSubresource.layerCount == 0)
            dstSubresource.layerCount = dst->m_desc.getLayerCount();
        if (dstSubresource.mipCount == 0)
            dstSubresource.mipCount = dst->m_desc.mipCount;
        if (srcSubresource.layerCount == 0)
            srcSubresource.layerCount = src->m_desc.getLayerCount();
        if (srcSubresource.mipCount == 0)
            srcSubresource.mipCount = src->m_desc.mipCount;

        Extent3D srcTextureSize = src->m_desc.size;
        for (uint32_t layer = 0; layer < dstSubresource.layerCount; layer++)
        {
            for (uint32_t mipOffset = 0; mipOffset < dstSubresource.mipCount; mipOffset++)
            {
                uint32_t srcMip = srcSubresource.mip + mipOffset;
                uint32_t dstMip = dstSubresource.mip + mipOffset;

                Extent3D srcMipSize = calcMipSize(srcTextureSize, srcMip);
                Extent3D adjustedExtent = extent;
                if (adjustedExtent.width == kRemainingTextureSize)
                {
                    SLANG_RHI_ASSERT(srcOffset.x == dstOffset.x);
                    adjustedExtent.width = srcMipSize.width - srcOffset.x;
                }
                if (adjustedExtent.height == kRemainingTextureSize)
                {
                    SLANG_RHI_ASSERT(srcOffset.y == dstOffset.y);
                    adjustedExtent.height = srcMipSize.height - srcOffset.y;
                }
                if (adjustedExtent.depth == kRemainingTextureSize)
                {
                    SLANG_RHI_ASSERT(srcOffset.z == dstOffset.z);
                    adjustedExtent.depth = srcMipSize.depth - srcOffset.z;
                }

                encoder->copyFromTexture(
                    src->m_texture.get(),
                    srcSubresource.layer + layer,
                    srcMip,
                    MTL::Origin(srcOffset.x, srcOffset.y, srcOffset.z),
                    MTL::Size(adjustedExtent.width, adjustedExtent.height, adjustedExtent.depth),
                    dst->m_texture.get(),
                    dstSubresource.layer + layer,
                    dstMip,
                    MTL::Origin(dstOffset.x, dstOffset.y, dstOffset.z)
                );
            }
        }
    }
}

void CommandRecorder::cmdCopyTextureToBuffer(const commands::CopyTextureToBuffer& cmd)
{
    TextureImpl* src = checked_cast<TextureImpl*>(cmd.src);
    BufferImpl* dst = checked_cast<BufferImpl*>(cmd.dst);

    const Offset3D& srcOffset = cmd.srcOffset;
    const Extent3D& extent = cmd.extent;

    // Calculate adjusted extents. Note it is required and enforced
    // by debug layer that if 'remaining texture' is used, src and
    // dst offsets are the same.
    Extent3D srcMipSize = calcMipSize(src->m_desc.size, cmd.srcMip);
    Extent3D adjustedExtent = extent;
    if (adjustedExtent.width == kRemainingTextureSize)
    {
        SLANG_RHI_ASSERT(srcMipSize.width >= srcOffset.x);
        adjustedExtent.width = srcMipSize.width - srcOffset.x;
    }
    if (adjustedExtent.height == kRemainingTextureSize)
    {
        SLANG_RHI_ASSERT(srcMipSize.height >= srcOffset.y);
        adjustedExtent.height = srcMipSize.height - srcOffset.y;
    }
    if (adjustedExtent.depth == kRemainingTextureSize)
    {
        SLANG_RHI_ASSERT(srcMipSize.depth >= srcOffset.z);
        adjustedExtent.depth = srcMipSize.depth - srcOffset.z;
    }

    auto encoder = getBlitCommandEncoder();
    encoder->copyFromTexture(
        src->m_texture.get(),
        cmd.srcLayer,
        cmd.srcMip,
        MTL::Origin(srcOffset.x, srcOffset.y, srcOffset.z),
        MTL::Size(adjustedExtent.width, adjustedExtent.height, adjustedExtent.depth),
        dst->m_buffer.get(),
        cmd.dstOffset,
        cmd.dstRowPitch,
        cmd.dstRowPitch * adjustedExtent.height // TODO(row-stride): Should this take into account block?
    );
}

void CommandRecorder::cmdClearBuffer(const commands::ClearBuffer& cmd)
{
    auto encoder = getBlitCommandEncoder();
    encoder->fillBuffer(
        checked_cast<BufferImpl*>(cmd.buffer)->m_buffer.get(),
        NS::Range(cmd.range.offset, cmd.range.size),
        0
    );
}

void CommandRecorder::cmdClearTextureFloat(const commands::ClearTextureFloat& cmd)
{
    auto encoder = getComputeCommandEncoder();
    m_device->m_clearEngine
        .clearTextureFloat(encoder, checked_cast<TextureImpl*>(cmd.texture), cmd.subresourceRange, cmd.clearValue);
}

void CommandRecorder::cmdClearTextureUint(const commands::ClearTextureUint& cmd)
{
    auto encoder = getComputeCommandEncoder();
    m_device->m_clearEngine
        .clearTextureUint(encoder, checked_cast<TextureImpl*>(cmd.texture), cmd.subresourceRange, cmd.clearValue);
}

void CommandRecorder::cmdClearTextureDepthStencil(const commands::ClearTextureDepthStencil& cmd)
{
    TextureImpl* texture = checked_cast<TextureImpl*>(cmd.texture);
    const TextureDesc& desc = texture->m_desc;
    if (!is_set(desc.usage, TextureUsage::DepthStencil))
        return;

    // Create a dummy render pass descriptor
    NS::SharedPtr<MTL::RenderPassDescriptor> renderPassDesc =
        NS::TransferPtr(MTL::RenderPassDescriptor::alloc()->init());

    // Setup depth stencil attachment
    if (isDepthFormat(texture->m_pixelFormat) && cmd.clearDepth)
    {
        MTL::RenderPassDepthAttachmentDescriptor* depthAttachment = renderPassDesc->depthAttachment();
        depthAttachment->setLoadAction(MTL::LoadActionClear);
        depthAttachment->setStoreAction(MTL::StoreActionStore);
        depthAttachment->setClearDepth(cmd.depthValue);
        depthAttachment->setTexture(texture->m_texture.get());
    }
    if (isStencilFormat(texture->m_pixelFormat) && cmd.clearStencil)
    {
        MTL::RenderPassStencilAttachmentDescriptor* stencilAttachment = renderPassDesc->stencilAttachment();
        stencilAttachment->setLoadAction(MTL::LoadActionClear);
        stencilAttachment->setStoreAction(MTL::StoreActionStore);
        stencilAttachment->setClearStencil(cmd.stencilValue);
        stencilAttachment->setTexture(texture->m_texture.get());
    }

    // Loop through all requested mip levels and array layers
    for (uint32_t layerOffset = 0; layerOffset < cmd.subresourceRange.layerCount; layerOffset++)
    {
        uint32_t layerIndex = cmd.subresourceRange.layer + layerOffset;
        for (uint32_t mipOffset = 0; mipOffset < cmd.subresourceRange.mipCount; mipOffset++)
        {
            uint32_t mip = cmd.subresourceRange.mip + mipOffset;

            // Set the level and slice for this iteration
            if (isDepthFormat(texture->m_pixelFormat) && cmd.clearDepth)
            {
                renderPassDesc->depthAttachment()->setLevel(mip);
                renderPassDesc->depthAttachment()->setSlice(layerIndex);
            }
            if (isStencilFormat(texture->m_pixelFormat) && cmd.clearStencil)
            {
                renderPassDesc->stencilAttachment()->setLevel(mip);
                renderPassDesc->stencilAttachment()->setSlice(layerIndex);
            }

            // Set render target size for this mip level
            Extent3D mipSize = calcMipSize(desc.size, mip);
            renderPassDesc->setRenderTargetWidth(mipSize.width);
            renderPassDesc->setRenderTargetHeight(mipSize.height);

            // Create and execute the render pass for this subresource
            getRenderCommandEncoder(renderPassDesc.get());
            endCommandEncoder();
        }
    }
}

void CommandRecorder::cmdUploadTextureData(const commands::UploadTextureData& cmd)
{
    auto dst = checked_cast<TextureImpl*>(cmd.dst);
    SubresourceRange subresourceRange = cmd.subresourceRange;

    SubresourceLayout* srLayout = cmd.layouts;
    Offset bufferOffset = cmd.srcOffset;
    auto buffer = checked_cast<BufferImpl*>(cmd.srcBuffer);

    auto encoder = getBlitCommandEncoder();
    for (uint32_t layerOffset = 0; layerOffset < subresourceRange.layerCount; layerOffset++)
    {
        uint32_t layer = subresourceRange.layer + layerOffset;
        for (uint32_t mipOffset = 0; mipOffset < subresourceRange.mipCount; mipOffset++)
        {
            uint32_t mip = subresourceRange.mip + mipOffset;

            encoder->copyFromBuffer(
                buffer->m_buffer.get(),
                bufferOffset,
                srLayout->rowPitch,
                srLayout->slicePitch,
                MTL::Size(srLayout->size.width, srLayout->size.height, srLayout->size.depth),
                dst->m_texture.get(),
                layer,
                mip,
                MTL::Origin(cmd.offset.x, cmd.offset.y, cmd.offset.z)
            );

            bufferOffset += srLayout->sizeInBytes;
            srLayout++;
        }
    }
}

void CommandRecorder::cmdResolveQuery(const commands::ResolveQuery& cmd)
{
    QueryPoolImpl* queryPool = checked_cast<QueryPoolImpl*>(cmd.queryPool);
    BufferImpl* buffer = checked_cast<BufferImpl*>(cmd.buffer);

    // A counter sample is written to its sample buffer some time after its encoder ends; neither fences nor later
    // encoders of the same Metal command buffer wait for it, and a resolve there can read the previous samples.
    // Samples are complete once their command buffer has completed, so a resolve of samples taken earlier in this
    // command buffer goes to a new Metal command buffer that waits for the current one to complete.
    if (std::find(m_sampledQueryPools.begin(), m_sampledQueryPools.end(), queryPool) != m_sampledQueryPools.end())
    {
        if (SLANG_FAILED(startNextCommandBuffer()))
        {
            m_device->printError("Failed to create a Metal command buffer for a timestamp resolve.");
            return;
        }
    }

    auto encoder = getBlitCommandEncoder();
    encoder->resolveCounters(
        queryPool->m_counterSampleBuffer.get(),
        NS::Range(cmd.index, cmd.count),
        buffer->m_buffer.get(),
        cmd.offset
    );
}

void CommandRecorder::cmdBeginRenderPass(const commands::BeginRenderPass& cmd)
{
    const RenderPassDesc& desc = cmd.desc;

    uint32_t width = 1;
    uint32_t height = 1;

    auto visitView = [&](TextureViewImpl* view)
    {
        const TextureDesc& textureDesc = view->m_texture->m_desc;
        const TextureViewDesc& viewDesc = view->m_desc;
        width = max(1u, uint32_t(textureDesc.size.width >> viewDesc.subresourceRange.mip));
        height = max(1u, uint32_t(textureDesc.size.height >> viewDesc.subresourceRange.mip));
    };

    // Initialize render pass descriptor.
    NS::SharedPtr<MTL::RenderPassDescriptor> renderPassDesc =
        NS::TransferPtr(MTL::RenderPassDescriptor::alloc()->init());

    // Setup color attachments.
    // Note: renderTargetArrayLength is the number of layers for layered rendering, not the number of
    // attachments. Leave it at its default (0, not layered).
    for (uint32_t i = 0; i < desc.colorAttachmentCount; ++i)
    {
        const auto& attachment = desc.colorAttachments[i];
        TextureViewImpl* view = checked_cast<TextureViewImpl*>(attachment.view);
        if (!view)
            return;
        visitView(view);

        MTL::RenderPassColorAttachmentDescriptor* colorAttachment = renderPassDesc->colorAttachments()->object(i);
        colorAttachment->setLoadAction(translateLoadOp(attachment.loadOp));
        colorAttachment->setStoreAction(translateStoreOp(attachment.storeOp, attachment.resolveTarget != nullptr));
        if (attachment.loadOp == LoadOp::Clear)
        {
            colorAttachment->setClearColor(
                MTL::ClearColor(
                    attachment.clearValue[0],
                    attachment.clearValue[1],
                    attachment.clearValue[2],
                    attachment.clearValue[3]
                )
            );
        }
        colorAttachment->setTexture(view->m_textureView.get());
        colorAttachment->setResolveTexture(
            attachment.resolveTarget ? checked_cast<TextureViewImpl*>(attachment.resolveTarget)->m_textureView.get()
                                     : nullptr
        );
        colorAttachment->setLevel(view->m_desc.subresourceRange.mip);
        colorAttachment->setSlice(view->m_desc.subresourceRange.layer);
    }

    // Setup depth stencil attachment.
    if (desc.depthStencilAttachment)
    {
        const auto& attachment = *desc.depthStencilAttachment;
        TextureViewImpl* view = checked_cast<TextureViewImpl*>(attachment.view);
        if (!view)
            return;
        visitView(view);

        MTL::PixelFormat pixelFormat = translatePixelFormat(view->m_desc.format);
        if (isDepthFormat(pixelFormat))
        {
            MTL::RenderPassDepthAttachmentDescriptor* depthAttachment = renderPassDesc->depthAttachment();
            depthAttachment->setLoadAction(translateLoadOp(attachment.depthLoadOp));
            depthAttachment->setStoreAction(translateStoreOp(attachment.depthStoreOp, false));
            if (attachment.depthLoadOp == LoadOp::Clear)
            {
                depthAttachment->setClearDepth(attachment.depthClearValue);
            }
            depthAttachment->setTexture(view->m_textureView.get());
            depthAttachment->setLevel(view->m_desc.subresourceRange.mip);
            depthAttachment->setSlice(view->m_desc.subresourceRange.layer);
        }
        if (isStencilFormat(pixelFormat))
        {
            MTL::RenderPassStencilAttachmentDescriptor* stencilAttachment = renderPassDesc->stencilAttachment();
            stencilAttachment->setLoadAction(translateLoadOp(attachment.stencilLoadOp));
            stencilAttachment->setStoreAction(translateStoreOp(attachment.stencilStoreOp, false));
            if (attachment.stencilLoadOp == LoadOp::Clear)
            {
                stencilAttachment->setClearStencil(attachment.stencilClearValue);
            }
            stencilAttachment->setTexture(view->m_textureView.get());
            stencilAttachment->setLevel(view->m_desc.subresourceRange.mip);
            stencilAttachment->setSlice(view->m_desc.subresourceRange.layer);
        }
    }

    renderPassDesc->setRenderTargetWidth(width);
    renderPassDesc->setRenderTargetHeight(height);

    m_useDepthStencil = desc.depthStencilAttachment != nullptr;

    setRenderPassTimestamps(renderPassDesc.get());

    getRenderCommandEncoder(renderPassDesc.get());

    m_renderPassActive = true;
}

void CommandRecorder::cmdEndRenderPass(const commands::EndRenderPass& cmd)
{
    endCommandEncoder();

    m_renderPassActive = false;
}

void CommandRecorder::cmdSetRenderState(const commands::SetRenderState& cmd)
{
    if (!m_renderPassActive)
        return;

    const RenderState& state = cmd.state;

    bool updatePipeline = !m_renderStateValid || cmd.pipeline != m_renderPipeline;
    bool updateBindings = updatePipeline || cmd.bindingData != m_bindingData;
    bool updateStencilRef = !m_renderStateValid || state.stencilRef != m_renderState.stencilRef;
    bool updateBlendConstant = !m_renderStateValid || !arraysEqual(
                                                          SLANG_COUNT_OF(state.blendConstant),
                                                          SLANG_COUNT_OF(m_renderState.blendConstant),
                                                          state.blendConstant,
                                                          m_renderState.blendConstant
                                                      );
    bool updateVertexBuffers = !m_renderStateValid || !arraysEqual(
                                                          state.vertexBufferCount,
                                                          m_renderState.vertexBufferCount,
                                                          state.vertexBuffers,
                                                          m_renderState.vertexBuffers
                                                      );
    bool updateIndexBuffer = !m_renderStateValid || state.indexFormat != m_renderState.indexFormat ||
                             state.indexBuffer != m_renderState.indexBuffer;
    bool updateViewports =
        !m_renderStateValid ||
        !arraysEqual(state.viewportCount, m_renderState.viewportCount, state.viewports, m_renderState.viewports);
    bool updateScissorRects = !m_renderStateValid || !arraysEqual(
                                                         state.scissorRectCount,
                                                         m_renderState.scissorRectCount,
                                                         state.scissorRects,
                                                         m_renderState.scissorRects
                                                     );

    MTL::RenderCommandEncoder* encoder = m_renderCommandEncoder.get();

    if (updatePipeline)
    {
        m_renderPipeline = checked_cast<RenderPipelineImpl*>(cmd.pipeline);
        encoder->setRenderPipelineState(m_renderPipeline->m_pipelineState.get());
    }

    if (updateBindings)
    {
        m_bindingData = static_cast<BindingDataImpl*>(cmd.bindingData);
        encoder->setVertexBuffers(
            m_bindingData->buffers,
            m_bindingData->bufferOffsets,
            NS::Range(0, m_bindingData->bufferCount)
        );
        encoder->setFragmentBuffers(
            m_bindingData->buffers,
            m_bindingData->bufferOffsets,
            NS::Range(0, m_bindingData->bufferCount)
        );
        encoder->setVertexTextures(m_bindingData->textures, NS::Range(0, m_bindingData->textureCount));
        encoder->setFragmentTextures(m_bindingData->textures, NS::Range(0, m_bindingData->textureCount));
        encoder->setVertexSamplerStates(m_bindingData->samplers, NS::Range(0, m_bindingData->samplerCount));
        encoder->setFragmentSamplerStates(m_bindingData->samplers, NS::Range(0, m_bindingData->samplerCount));

        if (!m_device->m_hasResidencySet)
        {
            if (m_bindingData->usedResourceCount > 0)
            {
                encoder->useResources(
                    (const MTL::Resource* const*)m_bindingData->usedResources,
                    m_bindingData->usedResourceCount,
                    MTL::ResourceUsageRead
                );
            }
            if (m_bindingData->usedRWResourceCount > 0)
            {
                encoder->useResources(
                    (const MTL::Resource* const*)m_bindingData->usedRWResources,
                    m_bindingData->usedRWResourceCount,
                    MTL::ResourceUsageRead | MTL::ResourceUsageWrite
                );
            }
        }
    }

    if (updateVertexBuffers)
    {
        for (uint32_t i = 0; i < state.vertexBufferCount; ++i)
        {
            BufferImpl* buffer = checked_cast<BufferImpl*>(state.vertexBuffers[i].buffer);
            encoder->setVertexBuffer(
                buffer->m_buffer.get(),
                state.vertexBuffers[i].offset,
                m_renderPipeline->m_vertexBufferOffset + i
            );
        }
    }

    if (updateIndexBuffer)
    {
        if (state.indexBuffer)
        {
            m_indexBuffer = checked_cast<BufferImpl*>(state.indexBuffer.buffer);
            m_indexBufferOffset = state.indexBuffer.offset;
            switch (state.indexFormat)
            {
            case IndexFormat::Uint16:
                m_indexType = MTL::IndexTypeUInt16;
                m_indexSize = 2;
                break;
            case IndexFormat::Uint32:
                m_indexType = MTL::IndexTypeUInt32;
                m_indexSize = 4;
                break;
            }
        }
    }

    if (updateViewports)
    {
        MTL::Viewport viewports[SLANG_COUNT_OF(RenderState::viewports)];
        for (uint32_t i = 0; i < state.viewportCount; ++i)
        {
            const Viewport& src = state.viewports[i];
            MTL::Viewport& dst = viewports[i];
            dst.originX = src.originX;
            dst.originY = src.originY;
            dst.width = src.extentX;
            dst.height = src.extentY;
            dst.znear = src.minZ;
            dst.zfar = src.maxZ;
        }
        encoder->setViewports(viewports, state.viewportCount);
    }

    if (updateScissorRects)
    {
        MTL::ScissorRect scissorRects[SLANG_COUNT_OF(RenderState::scissorRects)];
        for (uint32_t i = 0; i < state.scissorRectCount; ++i)
        {
            const ScissorRect& src = state.scissorRects[i];
            MTL::ScissorRect& dst = scissorRects[i];
            dst.x = src.minX;
            dst.y = src.minY;
            dst.width = src.maxX - src.minX;
            dst.height = src.maxY - src.minY;
        }
        encoder->setScissorRects(scissorRects, state.scissorRectCount);
    }

    const RasterizerDesc& rasterizer = m_renderPipeline->m_rasterizerDesc;
    encoder->setFrontFacingWinding(translateWinding(rasterizer.frontFace));
    encoder->setCullMode(translateCullMode(rasterizer.cullMode));
    encoder->setDepthClipMode(
        rasterizer.depthClipEnable ? MTL::DepthClipModeClip : MTL::DepthClipModeClamp
    ); // TODO correct?
    encoder->setDepthBias(rasterizer.depthBias, rasterizer.slopeScaledDepthBias, rasterizer.depthBiasClamp);
    encoder->setTriangleFillMode(translateTriangleFillMode(rasterizer.fillMode));
    if (updateBlendConstant)
    {
        encoder->setBlendColor(
            state.blendConstant[0],
            state.blendConstant[1],
            state.blendConstant[2],
            state.blendConstant[3]
        );
    }
    if (m_useDepthStencil)
    {
        encoder->setDepthStencilState(m_renderPipeline->m_depthStencilState.get());
    }

    if (updateStencilRef)
    {
        encoder->setStencilReferenceValue(state.stencilRef);
    }

    m_renderStateValid = true;
    m_renderState = state;
}

void CommandRecorder::cmdDraw(const commands::Draw& cmd)
{
    if (!m_renderStateValid)
        return;

    m_renderCommandEncoder->drawPrimitives(
        m_renderPipeline->m_primitiveType,
        cmd.args.startVertexLocation,
        cmd.args.vertexCount,
        cmd.args.instanceCount,
        cmd.args.startInstanceLocation
    );
}

void CommandRecorder::cmdDrawIndexed(const commands::DrawIndexed& cmd)
{
    if (!m_renderStateValid)
        return;

    m_renderCommandEncoder->drawIndexedPrimitives(
        m_renderPipeline->m_primitiveType,
        cmd.args.vertexCount,
        m_indexType,
        m_indexBuffer->m_buffer.get(),
        m_indexBufferOffset + cmd.args.startIndexLocation * m_indexSize,
        cmd.args.instanceCount,
        cmd.args.startVertexLocation,
        cmd.args.startInstanceLocation
    );
}

// IndirectDrawArguments and IndirectDrawIndexedArguments match the layout of
// MTLDrawPrimitivesIndirectArguments and MTLDrawIndexedPrimitivesIndirectArguments.
static_assert(sizeof(IndirectDrawArguments) == sizeof(MTL::DrawPrimitivesIndirectArguments));
static_assert(sizeof(IndirectDrawIndexedArguments) == sizeof(MTL::DrawIndexedPrimitivesIndirectArguments));

void CommandRecorder::cmdDrawIndirect(const commands::DrawIndirect& cmd)
{
    if (!m_renderStateValid)
        return;

    // Metal has no native draw count buffer (this would require indirect command buffers).
    if (cmd.countBuffer)
    {
        NOT_SUPPORTED(IRenderPassEncoder, drawIndirect with count buffer);
        return;
    }

    BufferImpl* argBuffer = checked_cast<BufferImpl*>(cmd.argBuffer.buffer);
    for (uint32_t i = 0; i < cmd.maxDrawCount; ++i)
    {
        m_renderCommandEncoder->drawPrimitives(
            m_renderPipeline->m_primitiveType,
            argBuffer->m_buffer.get(),
            cmd.argBuffer.offset + i * sizeof(IndirectDrawArguments)
        );
    }
}

void CommandRecorder::cmdDrawIndexedIndirect(const commands::DrawIndexedIndirect& cmd)
{
    if (!m_renderStateValid)
        return;

    // Metal has no native draw count buffer (this would require indirect command buffers).
    if (cmd.countBuffer)
    {
        NOT_SUPPORTED(IRenderPassEncoder, drawIndexedIndirect with count buffer);
        return;
    }

    BufferImpl* argBuffer = checked_cast<BufferImpl*>(cmd.argBuffer.buffer);
    for (uint32_t i = 0; i < cmd.maxDrawCount; ++i)
    {
        m_renderCommandEncoder->drawIndexedPrimitives(
            m_renderPipeline->m_primitiveType,
            m_indexType,
            m_indexBuffer->m_buffer.get(),
            m_indexBufferOffset,
            argBuffer->m_buffer.get(),
            cmd.argBuffer.offset + i * sizeof(IndirectDrawIndexedArguments)
        );
    }
}

void CommandRecorder::cmdDrawMeshTasks(const commands::DrawMeshTasks& cmd)
{
    SLANG_UNUSED(cmd);
    NOT_SUPPORTED(IRenderPassEncoder, drawMeshTasks);
}

void CommandRecorder::cmdBeginComputePass(const commands::BeginComputePass& cmd)
{
    m_computePassActive = true;
}

void CommandRecorder::cmdEndComputePass(const commands::EndComputePass& cmd)
{
    // Keep the compute encoder open: if the next work is a compute pass too, a memory barrier
    // inside the encoder orders it after this pass, which costs ~2 us of GPU time, while ending
    // the encoder and waiting on the queue fence in a new one costs ~16-30 us (Apple M4). Any
    // other encoder type ends it through endCommandEncoder() as before.
    if (m_computeCommandEncoder)
    {
        m_computeEncoderPassEnded = true;
        // The next pass binds its pipeline and bindings again, as it would on a new encoder.
        m_computeStateValid = false;
        m_computePipeline = nullptr;
    }
    m_computePassActive = false;
}

void CommandRecorder::cmdSetComputeState(const commands::SetComputeState& cmd)
{
    if (!m_computePassActive)
        return;

    bool updatePipeline = !m_computeStateValid || cmd.pipeline != m_computePipeline;
    bool updateBindings = updatePipeline || cmd.bindingData != m_bindingData;

    MTL::ComputeCommandEncoder* encoder = getComputeCommandEncoder();

    if (updatePipeline)
    {
        m_computePipeline = checked_cast<ComputePipelineImpl*>(cmd.pipeline);
        encoder->setComputePipelineState(m_computePipeline->m_pipelineState.get());
    }
    if (updateBindings)
    {
        m_bindingData = static_cast<BindingDataImpl*>(cmd.bindingData);
        encoder->setBuffers(
            m_bindingData->buffers,
            m_bindingData->bufferOffsets,
            NS::Range(0, m_bindingData->bufferCount)
        );
        encoder->setTextures(m_bindingData->textures, NS::Range(0, m_bindingData->textureCount));
        encoder->setSamplerStates(m_bindingData->samplers, NS::Range(0, m_bindingData->samplerCount));

        if (!m_device->m_hasResidencySet)
        {
            if (m_bindingData->usedResourceCount > 0)
            {
                encoder->useResources(
                    (const MTL::Resource* const*)m_bindingData->usedResources,
                    m_bindingData->usedResourceCount,
                    MTL::ResourceUsageRead
                );
            }
            if (m_bindingData->usedRWResourceCount > 0)
            {
                encoder->useResources(
                    (const MTL::Resource* const*)m_bindingData->usedRWResources,
                    m_bindingData->usedRWResourceCount,
                    MTL::ResourceUsageRead | MTL::ResourceUsageWrite
                );
            }

            auto accelerationStructureResources = m_device->getAccelerationStructureResources();
            if (!accelerationStructureResources.empty())
            {
                encoder->useResources(
                    accelerationStructureResources.data(),
                    accelerationStructureResources.size(),
                    MTL::ResourceUsageRead
                );
            }
        }

        // Bind root-level acceleration structures via setAccelerationStructure:atBufferIndex:.
        // Slang emits these as [[buffer(N)]] kernel parameters; setBuffers cannot bind them.
        for (uint32_t i = 0; i < m_bindingData->rootAccelerationStructureCount; ++i)
        {
            encoder->setAccelerationStructure(
                m_bindingData->rootAccelerationStructures[i],
                m_bindingData->rootAccelerationStructureSlots[i]
            );
        }
    }

    if (m_computeEncoderHasDispatched)
    {
        m_computeCommandEncoder->memoryBarrier(MTL::BarrierScope(MTL::BarrierScopeBuffers | MTL::BarrierScopeTextures));
    }

    m_computeStateValid = true;
}

void CommandRecorder::cmdDispatchCompute(const commands::DispatchCompute& cmd)
{
    if (!m_computeStateValid)
        return;

    // No automatic barrier between dispatches within a compute pass,
    // matching Vulkan/D3D12 contract. With untracked hazard mode, Metal
    // does not auto-synchronize even for explicitly bound resources.
    // For dependent dispatches, callers have two options:
    //   1. Re-bind (cmdSetComputeState emits memoryBarrier on rebind)
    //   2. End pass, call globalBarrier(), begin new pass
    m_computeCommandEncoder->dispatchThreadgroups(MTL::Size(cmd.x, cmd.y, cmd.z), m_computePipeline->m_threadGroupSize);
    m_computeEncoderHasDispatched = true;
}

void CommandRecorder::cmdDispatchComputeIndirect(const commands::DispatchComputeIndirect& cmd)
{
    if (!m_computeStateValid)
        return;

    BufferImpl* argBuffer = checked_cast<BufferImpl*>(cmd.argBuffer.buffer);
    m_computeCommandEncoder
        ->dispatchThreadgroups(argBuffer->m_buffer.get(), cmd.argBuffer.offset, m_computePipeline->m_threadGroupSize);
    m_computeEncoderHasDispatched = true;
}

void CommandRecorder::cmdBeginRayTracingPass(const commands::BeginRayTracingPass& cmd)
{
    SLANG_UNUSED(cmd);
    NOT_SUPPORTED(ICommandEncoder, beginRayTracingPass);
}

void CommandRecorder::cmdEndRayTracingPass(const commands::EndRayTracingPass& cmd)
{
    SLANG_UNUSED(cmd);
}

void CommandRecorder::cmdSetRayTracingState(const commands::SetRayTracingState& cmd)
{
    SLANG_UNUSED(cmd);
}

void CommandRecorder::cmdDispatchRays(const commands::DispatchRays& cmd)
{
    SLANG_UNUSED(cmd);
    NOT_SUPPORTED(IRayTracingPassEncoder, dispatchRays);
}

void CommandRecorder::cmdBuildAccelerationStructure(const commands::BuildAccelerationStructure& cmd)
{
    MTL::AccelerationStructureCommandEncoder* encoder = getAccelerationStructureCommandEncoder();

    AccelerationStructureBuildDescConverter converter;
    if (converter.convert(
            cmd.desc,
            m_device->getAccelerationStructureArray(),
            m_device->m_hasRowMajorPreTransform,
            m_device->m_debugCallback
        ) != SLANG_OK)
        return;

    switch (cmd.desc.mode)
    {
    case AccelerationStructureBuildMode::Build:
        encoder->buildAccelerationStructure(
            checked_cast<AccelerationStructureImpl*>(cmd.dst)->m_accelerationStructure.get(),
            converter.descriptor.get(),
            checked_cast<BufferImpl*>(cmd.scratchBuffer.buffer)->m_buffer.get(),
            cmd.scratchBuffer.offset
        );
        break;
    case AccelerationStructureBuildMode::Update:
        encoder->refitAccelerationStructure(
            checked_cast<AccelerationStructureImpl*>(cmd.src)->m_accelerationStructure.get(),
            converter.descriptor.get(),
            checked_cast<AccelerationStructureImpl*>(cmd.dst)->m_accelerationStructure.get(),
            checked_cast<BufferImpl*>(cmd.scratchBuffer.buffer)->m_buffer.get(),
            cmd.scratchBuffer.offset
        );
        break;
    }

    // TODO handle queryDescs
}

void CommandRecorder::cmdBuildMicromap(const commands::BuildMicromap& cmd)
{
    SLANG_UNUSED(cmd);
    NOT_SUPPORTED(ICommandEncoder, buildMicromap);
}

void CommandRecorder::cmdCopyAccelerationStructure(const commands::CopyAccelerationStructure& cmd)
{
    MTL::AccelerationStructureCommandEncoder* encoder = getAccelerationStructureCommandEncoder();

    switch (cmd.mode)
    {
    case AccelerationStructureCopyMode::Clone:
        encoder->copyAccelerationStructure(
            checked_cast<AccelerationStructureImpl*>(cmd.src)->m_accelerationStructure.get(),
            checked_cast<AccelerationStructureImpl*>(cmd.dst)->m_accelerationStructure.get()
        );
        break;
    case AccelerationStructureCopyMode::Compact:
        encoder->copyAndCompactAccelerationStructure(
            checked_cast<AccelerationStructureImpl*>(cmd.src)->m_accelerationStructure.get(),
            checked_cast<AccelerationStructureImpl*>(cmd.dst)->m_accelerationStructure.get()
        );
        break;
    }
}

void CommandRecorder::cmdQueryAccelerationStructureProperties(const commands::QueryAccelerationStructureProperties& cmd)
{
    SLANG_UNUSED(cmd);
    NOT_SUPPORTED(ICommandEncoder, queryAccelerationStructureProperties);
}

void CommandRecorder::cmdExecuteClusterOperation(const commands::ExecuteClusterOperation& cmd)
{
    SLANG_UNUSED(cmd);
    NOT_SUPPORTED(ICommandEncoder, executeClusterOperation);
}

void CommandRecorder::cmdConvertCooperativeVectorMatrix(const commands::ConvertCooperativeVectorMatrix& cmd)
{
    SLANG_UNUSED(cmd);
    NOT_SUPPORTED(ICommandEncoder, convertCooperativeVectorMatrix);
}

void CommandRecorder::cmdSetBufferState(const commands::SetBufferState& cmd)
{
    SLANG_UNUSED(cmd);
}

void CommandRecorder::cmdSetTextureState(const commands::SetTextureState& cmd)
{
    SLANG_UNUSED(cmd);
}

void CommandRecorder::cmdAliasResources(const commands::AliasResources& cmd)
{
    SLANG_UNUSED(cmd);
    cmdGlobalBarrier({});
}

void CommandRecorder::cmdInitializeTexture(const commands::InitializeTexture& cmd)
{
    SLANG_UNUSED(cmd);
}

void CommandRecorder::cmdGlobalBarrier(const commands::GlobalBarrier& cmd)
{
    SLANG_UNUSED(cmd);
    MTL::BarrierScope scope = MTL::BarrierScope(MTL::BarrierScopeBuffers | MTL::BarrierScopeTextures);
    if (m_computeCommandEncoder)
    {
        m_computeCommandEncoder->memoryBarrier(scope);
    }
    else if (m_renderCommandEncoder)
    {
        m_renderCommandEncoder->memoryBarrier(
            scope,
            MTL::RenderStages(MTL::RenderStageVertex | MTL::RenderStageFragment),
            MTL::RenderStages(MTL::RenderStageVertex | MTL::RenderStageFragment)
        );
    }
    // Blit/AS encoders: operations within a single encoder are sequential,
    // so no explicit barrier is needed. Encoder transitions provide
    // inter-encoder visibility via MTL::Fence.
}

void CommandRecorder::cmdPushDebugGroup(const commands::PushDebugGroup& cmd)
{
    NS::SharedPtr<NS::String> string = createString(cmd.name);
    m_commandBuffer->pushDebugGroup(string.get());
    m_debugGroups.push_back(string);
}

void CommandRecorder::cmdPopDebugGroup(const commands::PopDebugGroup& cmd)
{
    m_commandBuffer->popDebugGroup();
    if (!m_debugGroups.empty())
        m_debugGroups.pop_back();
}

void CommandRecorder::cmdInsertDebugMarker(const commands::InsertDebugMarker& cmd)
{
    SLANG_UNUSED(cmd);
    // NS::SharedPtr<NS::String> string = createString(cmd.name);
    // m_commandBuffer->insertDebugSignpost(string.get());
}

void CommandRecorder::cmdWriteTimestamp(const commands::WriteTimestamp& cmd)
{
    // Inside a render pass, the pass's timestamps are sampled through its descriptor (setRenderPassTimestamps).
    if (m_renderPassActive)
        return;

    // Apple GPUs sample counters only at stage boundaries, not between commands of an encoder. A timestamp is the
    // end-of-encoder sample of its own blit encoder, which waits on the queue fence like every other encoder and so
    // follows all the work recorded before it. Metal skips an encoder without commands, and its samples with it, so
    // the encoder fills 4 bytes of a device-owned buffer.
    QueryPoolImpl* queryPool = checked_cast<QueryPoolImpl*>(cmd.queryPool);
    endCommandEncoder();

    NS::SharedPtr<MTL::BlitPassDescriptor> passDesc = NS::TransferPtr(MTL::BlitPassDescriptor::alloc()->init());
    MTL::BlitPassSampleBufferAttachmentDescriptor* attachment = passDesc->sampleBufferAttachments()->object(0);
    attachment->setSampleBuffer(queryPool->m_counterSampleBuffer.get());
    attachment->setStartOfEncoderSampleIndex(MTL::CounterDontSample);
    attachment->setEndOfEncoderSampleIndex(cmd.queryIndex);

    m_blitCommandEncoder = NS::RetainPtr(m_commandBuffer->blitCommandEncoder(passDesc.get()));
    m_blitCommandEncoder->waitForFence(m_commandBufferImpl->m_queue->m_queueFence.get());
    m_blitCommandEncoder->fillBuffer(m_device->m_timestampFillBuffer.get(), NS::Range(0, 4), 0);
    endCommandEncoder();
    addSampledQueryPool(queryPool);
}

void CommandRecorder::addSampledQueryPool(QueryPoolImpl* queryPool)
{
    if (std::find(m_sampledQueryPools.begin(), m_sampledQueryPools.end(), queryPool) == m_sampledQueryPools.end())
        m_sampledQueryPools.push_back(queryPool);
}

Result CommandRecorder::startNextCommandBuffer()
{
    NS::SharedPtr<MTL::CommandBuffer> next =
        NS::RetainPtr(m_commandBufferImpl->m_queue->m_commandQueue->commandBuffer());
    NS::SharedPtr<MTL::SharedEvent> completed = NS::TransferPtr(m_device->m_device->newSharedEvent());
    if (!next || !completed)
        return SLANG_FAIL;

    endCommandEncoder();
    for (size_t i = 0; i < m_debugGroups.size(); ++i)
        m_commandBuffer->popDebugGroup();

    // The completed handler runs once the command buffer has completed, also when it fails, so the next command
    // buffer never waits forever on a committed predecessor. The event is owned by the command buffer object, which
    // is released only after its last Metal command buffer, and so this handler, has completed.
    MTL::SharedEvent* event = completed.get();
    m_commandBuffer->addCompletedHandler(^(MTL::CommandBuffer*) {
      event->setSignaledValue(1);
    });
    next->encodeWait(event, 1);
    if (NS::String* label = m_commandBuffer->label())
        next->setLabel(label);
    for (const auto& name : m_debugGroups)
        next->pushDebugGroup(name.get());

    m_commandBufferImpl->m_precedingCommandBuffers.push_back(m_commandBuffer);
    m_commandBufferImpl->m_completionEvents.push_back(completed);
    m_commandBufferImpl->m_commandBuffer = next;
    m_commandBuffer = next;
    m_sampledQueryPools.clear();
    return SLANG_OK;
}

void CommandRecorder::setRenderPassTimestamps(MTL::RenderPassDescriptor* renderPassDesc)
{
    // A render encoder cannot be split for a timestamp, and Apple GPUs sample counters only at the boundaries of its
    // stages. The pass's timestamps are therefore mapped, in recording order, onto its four sample points (start of
    // vertex, end of vertex, start of fragment, end of fragment): timestamps written before the pass's first draw
    // take points from the front, the others from the back. The first is then exact at the start of the pass, the
    // last at its end, and the order of the timestamps is kept.
    static constexpr uint32_t kSamplePointCount = 4;

    struct PassTimestamp
    {
        QueryPoolImpl* queryPool;
        uint32_t queryIndex;
    };
    short_vector<PassTimestamp, kSamplePointCount> timestamps;
    uint32_t beforeDrawCount = 0;
    bool hasDrawn = false;
    bool dropped = false;

    for (auto command = m_currentCommand->next; command && command->id != CommandID::EndRenderPass;
         command = command->next)
    {
        switch (command->id)
        {
        case CommandID::Draw:
        case CommandID::DrawIndexed:
        case CommandID::DrawIndirect:
        case CommandID::DrawIndexedIndirect:
        case CommandID::DrawMeshTasks:
            hasDrawn = true;
            break;
        case CommandID::WriteTimestamp:
        {
            const auto& cmd = m_commandList->getCommand<commands::WriteTimestamp>(command);
            QueryPoolImpl* queryPool = checked_cast<QueryPoolImpl*>(cmd.queryPool);
            // All samples of a pass go to one sample buffer attachment.
            if (timestamps.size() == kSamplePointCount || (!timestamps.empty() && timestamps[0].queryPool != queryPool))
            {
                dropped = true;
                break;
            }
            timestamps.push_back({queryPool, cmd.queryIndex});
            if (!hasDrawn)
                beforeDrawCount++;
            break;
        }
        default:
            break;
        }
    }

    if (dropped)
    {
        m_device->printWarning(
            "Metal samples at most 4 timestamps per render pass, all from one query pool; extra timestamps are not "
            "written."
        );
    }
    if (timestamps.empty())
        return;

    NS::UInteger sampleIndices[kSamplePointCount] = {
        MTL::CounterDontSample,
        MTL::CounterDontSample,
        MTL::CounterDontSample,
        MTL::CounterDontSample,
    };
    uint32_t timestampCount = uint32_t(timestamps.size());
    for (uint32_t i = 0; i < timestampCount; ++i)
    {
        uint32_t point = i < beforeDrawCount ? i : kSamplePointCount - (timestampCount - i);
        sampleIndices[point] = timestamps[i].queryIndex;
    }

    MTL::RenderPassSampleBufferAttachmentDescriptor* attachment = renderPassDesc->sampleBufferAttachments()->object(0);
    attachment->setSampleBuffer(timestamps[0].queryPool->m_counterSampleBuffer.get());
    addSampledQueryPool(timestamps[0].queryPool);
    attachment->setStartOfVertexSampleIndex(sampleIndices[0]);
    attachment->setEndOfVertexSampleIndex(sampleIndices[1]);
    attachment->setStartOfFragmentSampleIndex(sampleIndices[2]);
    attachment->setEndOfFragmentSampleIndex(sampleIndices[3]);
}

void CommandRecorder::cmdExecuteCallback(const commands::ExecuteCallback& cmd)
{
    endCommandEncoder();
    NativeHandle nativeHandle{
        NativeHandleType::MTLCommandBuffer,
        reinterpret_cast<uint64_t>(m_commandBuffer.get()),
    };
    invokeExecuteCallback(cmd, nativeHandle);
}

MTL::RenderCommandEncoder* CommandRecorder::getRenderCommandEncoder(MTL::RenderPassDescriptor* renderPassDesc)
{
    if (!m_renderCommandEncoder)
    {
        endCommandEncoder();
        m_renderCommandEncoder = NS::RetainPtr(m_commandBuffer->renderCommandEncoder(renderPassDesc));
        m_renderCommandEncoder->waitForFence(
            m_commandBufferImpl->m_queue->m_queueFence.get(),
            MTL::RenderStages(MTL::RenderStageVertex | MTL::RenderStageFragment)
        );
    }
    return m_renderCommandEncoder.get();
}

MTL::ComputeCommandEncoder* CommandRecorder::getComputeCommandEncoder()
{
    if (!m_computeCommandEncoder)
    {
        endCommandEncoder();
        m_computeCommandEncoder = NS::RetainPtr(m_commandBuffer->computeCommandEncoder());
        m_computeCommandEncoder->waitForFence(m_commandBufferImpl->m_queue->m_queueFence.get());
    }
    else if (m_computeEncoderPassEnded)
    {
        // Reusing the encoder of an ended compute pass: make that pass's writes visible to what
        // follows, like the fence would between two encoders.
        m_computeCommandEncoder->memoryBarrier(MTL::BarrierScope(MTL::BarrierScopeBuffers | MTL::BarrierScopeTextures));
        m_computeEncoderHasDispatched = false;
    }
    m_computeEncoderPassEnded = false;
    return m_computeCommandEncoder.get();
}

MTL::AccelerationStructureCommandEncoder* CommandRecorder::getAccelerationStructureCommandEncoder()
{
    if (!m_accelerationStructureCommandEncoder)
    {
        endCommandEncoder();
        m_accelerationStructureCommandEncoder = NS::RetainPtr(m_commandBuffer->accelerationStructureCommandEncoder());
        m_accelerationStructureCommandEncoder->waitForFence(m_commandBufferImpl->m_queue->m_queueFence.get());
    }
    return m_accelerationStructureCommandEncoder.get();
}

MTL::BlitCommandEncoder* CommandRecorder::getBlitCommandEncoder()
{
    if (!m_blitCommandEncoder)
    {
        endCommandEncoder();
        m_blitCommandEncoder = NS::RetainPtr(m_commandBuffer->blitCommandEncoder());
        m_blitCommandEncoder->waitForFence(m_commandBufferImpl->m_queue->m_queueFence.get());
    }
    return m_blitCommandEncoder.get();
}

void CommandRecorder::endCommandEncoder()
{
    MTL::Fence* fence = m_commandBufferImpl->m_queue->m_queueFence.get();

    if (m_renderCommandEncoder)
    {
        m_renderCommandEncoder->updateFence(
            fence,
            MTL::RenderStages(MTL::RenderStageVertex | MTL::RenderStageFragment)
        );
        m_renderCommandEncoder->endEncoding();
        m_renderCommandEncoder.reset();

        m_renderStateValid = false;
        m_renderState = {};
        m_renderPipeline = nullptr;
    }
    if (m_computeCommandEncoder)
    {
        m_computeCommandEncoder->updateFence(fence);
        m_computeCommandEncoder->endEncoding();
        m_computeCommandEncoder.reset();

        m_computeStateValid = false;
        m_computeEncoderHasDispatched = false;
        m_computeEncoderPassEnded = false;
        m_computePipeline = nullptr;
    }
    if (m_accelerationStructureCommandEncoder)
    {
        m_accelerationStructureCommandEncoder->updateFence(fence);
        m_accelerationStructureCommandEncoder->endEncoding();
        m_accelerationStructureCommandEncoder.reset();
    }
    if (m_blitCommandEncoder)
    {
        // Blit encoders don't support useResources - residency for blit
        // operands is handled automatically by Metal.
        m_blitCommandEncoder->updateFence(fence);
        m_blitCommandEncoder->endEncoding();
        m_blitCommandEncoder.reset();
    }
    m_bindingData = nullptr;
}

// CommandQueueImpl

CommandQueueImpl::CommandQueueImpl(Device* device, QueueType type)
    : CommandQueue(device, type)
{
}

CommandQueueImpl::~CommandQueueImpl() {}

void CommandQueueImpl::init(NS::SharedPtr<MTL::CommandQueue> commandQueue)
{
    m_commandQueue = commandQueue;
    m_queueFence = NS::TransferPtr(getDevice<DeviceImpl>()->m_device->newFence());
    m_lastSubmittedID = 1;
    m_lastFinishedID = 1;
    m_trackingEvent = NS::TransferPtr(getDevice<DeviceImpl>()->m_device->newSharedEvent());
    m_trackingEvent->setSignaledValue(m_lastSubmittedID);
    m_trackingEventListener = NS::TransferPtr(MTL::SharedEventListener::alloc()->init());
}

void CommandQueueImpl::waitAndReleaseCommandBuffers()
{
    waitOnHost();
    m_commandBuffersInFlight.clear();
}

void CommandQueueImpl::shutdown()
{
    SLANG_RHI_ASSERT(m_commandBuffersInFlight.empty());
    executeDeferredDeletes();
    SLANG_RHI_ASSERT(m_deferredDeleteQueue.empty());
    m_commandQueue.reset();
    m_queueFence.reset();
    m_trackingEvent.reset();
    m_trackingEventListener.reset();
}

void CommandQueueImpl::retireCommandBuffers()
{
    std::list<InternalRefPtr<CommandBufferImpl>> commandBuffers = std::move(m_commandBuffersInFlight);
    m_commandBuffersInFlight.clear();

    for (auto it = commandBuffers.begin(); it != commandBuffers.end();)
    {
        auto current = it++;
        CommandBufferImpl* commandBuffer = current->get();
        auto status = commandBuffer->m_commandBuffer->status();
        if (status == MTL::CommandBufferStatusCompleted || status == MTL::CommandBufferStatusError)
        {
            commandBuffer->reset();
        }
        else
        {
            m_commandBuffersInFlight.splice(m_commandBuffersInFlight.end(), commandBuffers, current);
        }
    }

    // Delete deferred resources that are no longer in use by the GPU.
    updateLastFinishedID();
    executeDeferredDeletes();

    // Flush all device heaps
    getDevice<DeviceImpl>()->flushHeaps();
}

void CommandQueueImpl::deferDelete(Resource* resource)
{
    std::lock_guard<std::mutex> lock(m_deferredDeleteQueueMutex);
    m_deferredDeleteQueue.push({m_lastSubmittedID, resource});
}

void CommandQueueImpl::executeDeferredDeletes()
{
    uint64_t lastFinishedID = m_lastFinishedID;
    std::lock_guard<std::mutex> lock(m_deferredDeleteQueueMutex);
    while (!m_deferredDeleteQueue.empty() && m_deferredDeleteQueue.front().submissionID <= lastFinishedID)
    {
        // Destructors must not enqueue deferred deletes; release child resources in deleteThis().
        delete m_deferredDeleteQueue.front().resource;
        m_deferredDeleteQueue.pop();
    }
}

uint64_t CommandQueueImpl::updateLastFinishedID()
{
    m_lastFinishedID = m_trackingEvent->signaledValue();
    return m_lastFinishedID;
}

Result CommandQueueImpl::createCommandEncoder(const CommandEncoderDesc& desc, ICommandEncoder** outEncoder)
{
    AUTORELEASEPOOL

    RefPtr<CommandEncoderImpl> encoder = new CommandEncoderImpl(m_device, this, desc);
    SLANG_RETURN_ON_FAIL(encoder->init());
    returnComPtr(outEncoder, encoder);
    return SLANG_OK;
}

Result CommandQueueImpl::waitOnHost()
{
    AUTORELEASEPOOL

    if (updateLastFinishedID() < m_lastSubmittedID)
    {
        // Create a semaphore to synchronize the notification
        dispatch_semaphore_t semaphore = dispatch_semaphore_create(0);

        // Create and store the notification block
        MTL::SharedEventNotificationBlock block = ^(MTL::SharedEvent* event, uint64_t eventValue) {
          dispatch_semaphore_signal(semaphore);
        };

        // Set up notification handler before creating command buffer
        m_trackingEvent->notifyListener(m_trackingEventListener.get(), m_lastSubmittedID, block);

        // Wait for the device with timeout
        dispatch_semaphore_wait(semaphore, DISPATCH_TIME_FOREVER);
        dispatch_release(semaphore);

        updateLastFinishedID();
    }

    for (const auto& commandBuffer : m_commandBuffersInFlight)
    {
        commandBuffer->m_commandBuffer->waitUntilCompleted();
    }

    retireCommandBuffers();

    // Should now have no command buffers in flight and have finished submitting
    SLANG_RHI_ASSERT(m_lastFinishedID == m_lastSubmittedID);
    SLANG_RHI_ASSERT(m_commandBuffersInFlight.size() == 0);

    return SLANG_OK;
}

Result CommandQueueImpl::getNativeHandle(NativeHandle* outHandle)
{
    outHandle->type = NativeHandleType::MTLCommandQueue;
    outHandle->value = (uint64_t)m_commandQueue.get();
    return SLANG_OK;
}

Result CommandQueueImpl::submit(const SubmitDesc& desc)
{
    AUTORELEASEPOOL

    // If there are any wait fences, encode them to a new command buffer.
    // Metal ensures that command buffers are executed in the order they are committed.
    if (desc.waitFenceCount > 0)
    {
        MTL::CommandBuffer* commandBuffer = m_commandQueue->commandBuffer();
        if (!commandBuffer)
        {
            return SLANG_FAIL;
        }
        for (uint32_t i = 0; i < desc.waitFenceCount; ++i)
        {
            FenceImpl* fence = checked_cast<FenceImpl*>(desc.waitFences[i]);
            commandBuffer->encodeWait(fence->m_event.get(), desc.waitFenceValues[i]);
        }
        addErrorHandler(commandBuffer);
        commandBuffer->commit();
    }

    // Commit any pending residency set changes.
    {
        auto* device = getDevice<DeviceImpl>();
        if (device->m_hasResidencySet)
        {
            std::lock_guard<std::mutex> lock(device->m_residencySetMutex);
            if (device->m_residencySetDirty)
            {
                device->m_residencySet->commit();
                device->m_residencySetDirty = false;
            }
        }
    }

    // Increment submission id
    m_lastSubmittedID++;

    // Commit the command buffers.
    for (uint32_t i = 0; i < desc.commandBufferCount; ++i)
    {
        // Get command buffer, assign updated submission id and store in the in-flight list.
        CommandBufferImpl* commandBuffer = checked_cast<CommandBufferImpl*>(desc.commandBuffers[i]);
        commandBuffer->m_submissionID = m_lastSubmittedID;
        for (const auto& queryWrite : commandBuffer->m_commandList.getQueryWrites())
        {
            checked_cast<QueryPool*>(queryWrite.queryPool)
                ->markQueryRangeSubmitted(queryWrite.index, queryWrite.count, m_lastSubmittedID);
        }
        m_commandBuffersInFlight.push_back(commandBuffer);

        // Signal fences if this is the last command buffer.
        if (i == desc.commandBufferCount - 1)
        {
            for (uint32_t j = 0; j < desc.signalFenceCount; ++j)
            {
                FenceImpl* fence = checked_cast<FenceImpl*>(desc.signalFences[j]);
                commandBuffer->m_commandBuffer->encodeSignalEvent(fence->m_event.get(), desc.signalFenceValues[j]);
            }

            // Signal the submission event for tracking finished command buffers.
            commandBuffer->m_commandBuffer->encodeSignalEvent(m_trackingEvent.get(), m_lastSubmittedID);
        }

        for (const auto& preceding : commandBuffer->m_precedingCommandBuffers)
        {
            addErrorHandler(preceding.get());
            preceding->commit();
        }
        addErrorHandler(commandBuffer->m_commandBuffer.get());
        commandBuffer->m_commandBuffer->commit();
    }

    // If no command buffers are passed, we still submit a command buffer to signal the fences and tracking event.
    if (desc.commandBufferCount == 0)
    {
        MTL::CommandBuffer* commandBuffer = m_commandQueue->commandBuffer();
        if (!commandBuffer)
        {
            return SLANG_FAIL;
        }
        for (uint32_t i = 0; i < desc.signalFenceCount; ++i)
        {
            FenceImpl* fence = checked_cast<FenceImpl*>(desc.signalFences[i]);
            commandBuffer->encodeSignalEvent(fence->m_event.get(), desc.signalFenceValues[i]);
        }
        commandBuffer->encodeSignalEvent(m_trackingEvent.get(), m_lastSubmittedID);
        addErrorHandler(commandBuffer);
        commandBuffer->commit();
    }

    // Retire command buffers that are finished
    retireCommandBuffers();

    return SLANG_OK;
}

// CommandEncoderImpl

CommandEncoderImpl::CommandEncoderImpl(Device* device, CommandQueueImpl* queue, const CommandEncoderDesc& desc)
    : CommandEncoder(device, desc)
    , m_queue(queue)
{
}

CommandEncoderImpl::~CommandEncoderImpl() {}

Result CommandEncoderImpl::init()
{
    m_commandBuffer = new CommandBufferImpl(m_device, m_queue);
    SLANG_RETURN_ON_FAIL(m_commandBuffer->init());
    m_commandList = &m_commandBuffer->m_commandList;
    return SLANG_OK;
}

Result CommandEncoderImpl::getBindingData(RootShaderObject* rootObject, BindingData*& outBindingData)
{
    rootObject->trackResources(m_commandBuffer->m_trackedObjects);
    BindingDataBuilder builder;
    builder.m_device = getDevice<DeviceImpl>();
    builder.m_allocator = &m_commandBuffer->m_allocator;
    builder.m_bindingCache = &m_commandBuffer->m_bindingCache;
    ShaderObjectLayout* specializedLayout = nullptr;
    SLANG_RETURN_ON_FAIL(rootObject->getSpecializedLayout(specializedLayout));
    return builder.bindAsRoot(
        rootObject,
        checked_cast<RootShaderObjectLayoutImpl*>(specializedLayout),
        (BindingDataImpl*&)outBindingData
    );
}

Result CommandEncoderImpl::finish(const CommandBufferDesc& desc, ICommandBuffer** outCommandBuffer)
{
    AUTORELEASEPOOL

    DeviceImpl* device = getDevice<DeviceImpl>();
    bool hadLabel = m_commandBuffer->m_desc.label != nullptr;
    m_commandBuffer->setDesc(desc);
    if (hadLabel)
    {
        m_commandBuffer->m_commandBuffer->setLabel(createString(m_commandBuffer->m_desc.label).get());
    }
    SLANG_RETURN_ON_FAIL(resolvePipelines(device));
    CommandRecorder recorder(device);
    SLANG_RETURN_ON_FAIL(recorder.record(m_commandBuffer));
    returnComPtr(outCommandBuffer, m_commandBuffer);
    m_commandList = nullptr;
    return SLANG_OK;
}

Result CommandEncoderImpl::getNativeHandle(NativeHandle* outHandle)
{
    *outHandle = {};
    return SLANG_E_NOT_AVAILABLE;
}

// CommandBufferImpl

CommandBufferImpl::CommandBufferImpl(Device* device, CommandQueueImpl* queue)
    : CommandBuffer(device)
    , m_queue(queue)
{
}

CommandBufferImpl::~CommandBufferImpl() {}

Result CommandBufferImpl::init()
{
    m_commandBuffer = NS::RetainPtr(m_queue->m_commandQueue->commandBuffer());
    if (!m_commandBuffer)
    {
        return SLANG_FAIL;
    }
    return SLANG_OK;
}

Result CommandBufferImpl::reset()
{
    m_bindingCache.reset();
    return CommandBuffer::reset();
}

Result CommandBufferImpl::getNativeHandle(NativeHandle* outHandle)
{
    outHandle->type = NativeHandleType::MTLCommandBuffer;
    outHandle->value = (uint64_t)m_commandBuffer.get();
    return SLANG_OK;
}

} // namespace rhi::metal
