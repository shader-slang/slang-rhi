#include "wgpu-command.h"
#include "wgpu-device.h"
#include "wgpu-buffer.h"
#include "wgpu-query.h"
#include "wgpu-texture.h"
#include "wgpu-pipeline.h"
#include "wgpu-shader-object.h"
#include "wgpu-shader-program.h"
#include "wgpu-utils.h"

#include "../strings.h"
#include "../format-conversion.h"

#include "core/deferred.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace rhi::wgpu {

template<typename T>
inline bool arraysEqual(uint32_t countA, uint32_t countB, const T* a, const T* b)
{
    return (countA == countB) ? std::memcmp(a, b, countA * sizeof(T)) == 0 : false;
}

class CommandRecorder
{
public:
    DeviceImpl* m_device;
    Context& m_ctx;

    WGPUCommandEncoder m_commandEncoder = nullptr;
    WGPURenderPassEncoder m_renderPassEncoder = nullptr;
    WGPUComputePassEncoder m_computePassEncoder = nullptr;

    short_vector<RefPtr<TextureViewImpl>> m_renderTargetViews;
    short_vector<RefPtr<TextureViewImpl>> m_resolveTargetViews;
    RefPtr<TextureViewImpl> m_depthStencilView;

    bool m_renderPassActive = false;
    bool m_renderStateValid = false;
    RenderState m_renderState;
    RefPtr<RenderPipelineImpl> m_renderPipeline;

    bool m_computePassActive = false;
    bool m_computeStateValid = false;
    RefPtr<ComputePipelineImpl> m_computePipeline;

    BindingDataImpl* m_bindingData = nullptr;
    CommandBufferImpl* m_commandBuffer = nullptr;

#if SLANG_WASM
    struct PendingTimestampWrite
    {
        QueryPoolImpl* queryPool = nullptr;
        uint32_t queryIndex = 0;
    };
    short_vector<PendingTimestampWrite> m_pendingTimestampWrites;
    /// Timestamp commands written by the current pass at its beginning and end, without splitting it.
    const commands::WriteTimestamp* m_passBeginTimestamp = nullptr;
    const commands::WriteTimestamp* m_passEndTimestamp = nullptr;
    short_vector<RenderPassColorAttachment, 8> m_renderPassColorAttachments;
    RenderPassDepthStencilAttachment m_renderPassDepthStencil = {};
    bool m_hasRenderPassDepthStencil = false;
    std::vector<std::string> m_passDebugGroups;
#endif

    CommandRecorder(DeviceImpl* device)
        : m_device(device)
        , m_ctx(device->m_ctx)
    {
    }

    Result record(CommandBufferImpl* commandBuffer, const char* encoderLabel = nullptr);
    void resolveTimestampQueryResults(const CommandList::QueryWriteRangeList& queryWrites);
#if SLANG_WASM
    bool hasTimestampQuery() const;
    bool usesTimestampPassEmulation() const;
    void storeRenderPassDesc(const RenderPassDesc& desc);
    void beginStoredRenderPass(bool loadExistingContents, const PendingTimestampWrite* timestampWrite);
    void beginStoredComputePass(const PendingTimestampWrite* timestampWrite);
    void restorePassStateAfterSplit();
    void replayPassDebugGroups();
    void closePassDebugGroups();
    void splitActivePassForTimestamp(QueryPoolImpl* queryPool, uint32_t queryIndex);
    void emitDummyTimestampPass(const PendingTimestampWrite& pending);
    void findPassTimestamps(const CommandList& commandList, const CommandList::CommandSlot* beginPass);
    bool takePassTimestampWrites(WGPUPassTimestampWrites& writes);
    bool takePendingTimestampWrite(WGPUPassTimestampWrites& writes);
    void flushRemainingPendingTimestampWrites();
    void fillPassTimestampWrites(WGPUPassTimestampWrites& writes, const PendingTimestampWrite& pending);
#endif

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

    void endPassEncoder(bool keepPassState = false);

    void clearTextureWithRenderPass(
        TextureImpl* texture,
        const SubresourceRange& range,
        const WGPUColor& color,
        bool clearDepth,
        float depthValue,
        bool clearStencil,
        uint8_t stencilValue
    );
    void clearTextureWithCopy(TextureImpl* texture, const SubresourceRange& range, const uint8_t* texel);
};

Result CommandRecorder::record(CommandBufferImpl* commandBuffer, const char* encoderLabel)
{
    m_commandBuffer = commandBuffer;
    WGPUCommandEncoderDescriptor encoderDesc = {};
    encoderDesc.label = translateString(encoderLabel);
    m_commandEncoder = m_ctx.api.wgpuDeviceCreateCommandEncoder(m_ctx.device, &encoderDesc);
    SLANG_RHI_DEFERRED({ m_ctx.api.wgpuCommandEncoderRelease(m_commandEncoder); });
    if (!m_commandEncoder)
    {
        return SLANG_FAIL;
    }

    const CommandList& commandList = commandBuffer->m_commandList;
    auto command = commandList.getCommands();
    while (command)
    {
#if SLANG_WASM
        if (command->id == CommandID::BeginRenderPass || command->id == CommandID::BeginComputePass)
        {
            findPassTimestamps(commandList, command);
        }
#endif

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

    endPassEncoder();
#if SLANG_WASM
    flushRemainingPendingTimestampWrites();
#endif

    if (commandList.writesTimestamp())
    {
        resolveTimestampQueryResults(commandList.getQueryWrites());
    }

    WGPUCommandBufferDescriptor commandBufferDesc = {};
    commandBufferDesc.label = translateString(commandBuffer->m_desc.label);
    commandBuffer->m_commandBuffer = m_ctx.api.wgpuCommandEncoderFinish(m_commandEncoder, &commandBufferDesc);
    if (!commandBuffer->m_commandBuffer)
    {
        return SLANG_FAIL;
    }

    return SLANG_OK;
}

#define NOT_SUPPORTED(interface, method) m_device->printWarning(#interface "::" #method " is not supported!")

void CommandRecorder::cmdCopyBuffer(const commands::CopyBuffer& cmd)
{
    BufferImpl* dst = checked_cast<BufferImpl*>(cmd.dst);
    BufferImpl* src = checked_cast<BufferImpl*>(cmd.src);
    if (dst->m_uploadData)
        dst->m_uploadDataStale = true;
    m_ctx.api.wgpuCommandEncoderCopyBufferToBuffer(
        m_commandEncoder,
        src->m_buffer,
        cmd.srcOffset,
        dst->m_buffer,
        cmd.dstOffset,
        cmd.size
    );
}

void CommandRecorder::cmdCopyTexture(const commands::CopyTexture& cmd)
{
    TextureImpl* dst = checked_cast<TextureImpl*>(cmd.dst);
    TextureImpl* src = checked_cast<TextureImpl*>(cmd.src);

    SubresourceRange dstSubresource = cmd.dstSubresource;
    const Offset3D& dstOffset = cmd.dstOffset;
    SubresourceRange srcSubresource = cmd.srcSubresource;
    const Offset3D& srcOffset = cmd.srcOffset;
    const Extent3D& extent = cmd.extent;

    // Fix up sub resource ranges.
    if (dstSubresource.layerCount == 0)
        dstSubresource.layerCount = dst->m_desc.getLayerCount();
    if (dstSubresource.mipCount == 0)
        dstSubresource.mipCount = dst->m_desc.mipCount;
    if (srcSubresource.layerCount == 0)
        srcSubresource.layerCount = src->m_desc.getLayerCount();
    if (srcSubresource.mipCount == 0)
        srcSubresource.mipCount = src->m_desc.mipCount;

    // Validate subresource ranges
    SLANG_RHI_ASSERT(srcSubresource.layer + srcSubresource.layerCount <= src->m_desc.getLayerCount());
    SLANG_RHI_ASSERT(dstSubresource.layer + dstSubresource.layerCount <= dst->m_desc.getLayerCount());
    SLANG_RHI_ASSERT(srcSubresource.mip + srcSubresource.mipCount <= src->m_desc.mipCount);
    SLANG_RHI_ASSERT(dstSubresource.mip + dstSubresource.mipCount <= dst->m_desc.mipCount);

    // Validate matching dimensions between source and destination
    SLANG_RHI_ASSERT(srcSubresource.layerCount == dstSubresource.layerCount);
    SLANG_RHI_ASSERT(srcSubresource.mipCount == dstSubresource.mipCount);

    Extent3D srcTextureSize = src->m_desc.size;
    const FormatInfo& srcFormatInfo = getFormatInfo(src->m_desc.format);
    const FormatInfo& dstFormatInfo = getFormatInfo(dst->m_desc.format);

    for (uint32_t layer = 0; layer < dstSubresource.layerCount; layer++)
    {
        for (uint32_t mip = 0; mip < dstSubresource.mipCount; mip++)
        {
            uint32_t srcMip = srcSubresource.mip + mip;
            uint32_t dstMip = dstSubresource.mip + mip;

            // Calculate adjusted extents. Note it is required and enforced
            // by debug layer that if 'remaining texture' is used, src and
            // dst offsets are the same.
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

            // Validate source and destination parameters
            SLANG_RHI_ASSERT(srcOffset.x + adjustedExtent.width <= srcMipSize.width);
            SLANG_RHI_ASSERT(srcOffset.y + adjustedExtent.height <= srcMipSize.height);
            SLANG_RHI_ASSERT(srcOffset.z + adjustedExtent.depth <= srcMipSize.depth);

            // z is either base array layer or z offset depending on whether this is 3D or array texture
            SLANG_RHI_ASSERT(cmd.srcSubresource.layer == 0 || cmd.srcOffset.z == 0);
            SLANG_RHI_ASSERT(cmd.dstSubresource.layer == 0 || cmd.dstOffset.z == 0);
            uint32_t srcZ = cmd.srcOffset.z + cmd.srcSubresource.layer + layer;
            uint32_t dstZ = cmd.dstOffset.z + cmd.dstSubresource.layer + layer;

            WGPUTexelCopyTextureInfo source = {};
            source.texture = src->m_texture;
            source.origin = {cmd.srcOffset.x, cmd.srcOffset.y, srcZ};
            source.mipLevel = srcMip;
            source.aspect = WGPUTextureAspect_All;

            WGPUTexelCopyTextureInfo destination = {};
            destination.texture = dst->m_texture;
            destination.origin = {cmd.dstOffset.x, cmd.dstOffset.y, dstZ};
            destination.mipLevel = dstMip;
            destination.aspect = WGPUTextureAspect_All;

            WGPUExtent3D copySize = {adjustedExtent.width, adjustedExtent.height, adjustedExtent.depth};

            // Align copy sizes to format block dimensions
            copySize.width = math::calcAligned(copySize.width, srcFormatInfo.blockWidth);
            copySize.height = math::calcAligned(copySize.height, srcFormatInfo.blockHeight);
            copySize.width = math::calcAligned(copySize.width, dstFormatInfo.blockWidth);
            copySize.height = math::calcAligned(copySize.height, dstFormatInfo.blockHeight);

            m_ctx.api.wgpuCommandEncoderCopyTextureToTexture(m_commandEncoder, &source, &destination, &copySize);
        }
    }
}

void CommandRecorder::cmdCopyTextureToBuffer(const commands::CopyTextureToBuffer& cmd)
{
    BufferImpl* dst = checked_cast<BufferImpl*>(cmd.dst);
    TextureImpl* src = checked_cast<TextureImpl*>(cmd.src);
    if (dst->m_uploadData)
        dst->m_uploadDataStale = true;

    const TextureDesc& srcDesc = src->getDesc();
    Extent3D textureSize = srcDesc.size;
    const FormatInfo& formatInfo = getFormatInfo(srcDesc.format);

    const uint64_t dstOffset = cmd.dstOffset;
    const Size dstRowPitch = cmd.dstRowPitch;
    uint32_t srcLayer = cmd.srcLayer;
    uint32_t srcMip = cmd.srcMip;
    const Offset3D& srcOffset = cmd.srcOffset;
    const Extent3D& extent = cmd.extent;

    // Calculate adjusted extents. Note it is required and enforced
    // by debug layer that if 'remaining texture' is used, src and
    // dst offsets are the same.
    Extent3D srcMipSize = calcMipSize(textureSize, srcMip);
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

    // Align extents to block size
    adjustedExtent.width = math::calcAligned(adjustedExtent.width, formatInfo.blockWidth);
    adjustedExtent.height = math::calcAligned(adjustedExtent.height, formatInfo.blockHeight);

    // z is either base array layer or z offset depending on whether this is 3D or array texture
    SLANG_RHI_ASSERT(srcLayer == 0 || srcOffset.z == 0);
    uint32_t z = srcOffset.z + srcLayer;

    WGPUTexelCopyTextureInfo source = {};
    source.texture = src->m_texture;
    source.origin = {srcOffset.x, srcOffset.y, z};
    source.mipLevel = srcMip;
    source.aspect = WGPUTextureAspect_All;

    WGPUTexelCopyBufferInfo destination = {};
    destination.buffer = dst->m_buffer;
    destination.layout.offset = dstOffset;
    destination.layout.bytesPerRow = dstRowPitch;

    // This is the DESTINATION rows per image, so is calculated
    // based on the extent being copied, not the the height of the image.
    destination.layout.rowsPerImage = math::divideRoundedUp(adjustedExtent.height, formatInfo.blockHeight);

    // Store copy size.
    WGPUExtent3D copySize = {adjustedExtent.width, adjustedExtent.height, adjustedExtent.depth};

    m_ctx.api.wgpuCommandEncoderCopyTextureToBuffer(m_commandEncoder, &source, &destination, &copySize);
}

void CommandRecorder::cmdClearBuffer(const commands::ClearBuffer& cmd)
{
    BufferImpl* buffer = checked_cast<BufferImpl*>(cmd.buffer);
    if (buffer->m_uploadData)
        buffer->m_uploadDataStale = true;
    m_ctx.api.wgpuCommandEncoderClearBuffer(m_commandEncoder, buffer->m_buffer, cmd.range.offset, cmd.range.size);
}

/// Returns whether the texture can be cleared as a render attachment. WebGPU has no texture-clear command.
static bool canClearWithRenderPass(const TextureDesc& desc)
{
    return desc.type != TextureType::Texture1D &&
           (is_set(desc.usage, TextureUsage::RenderTarget) || is_set(desc.usage, TextureUsage::DepthStencil));
}

/// Clears float/normalized textures, clamping normalized copy-clear values before packing texels.
void CommandRecorder::cmdClearTextureFloat(const commands::ClearTextureFloat& cmd)
{
    TextureImpl* texture = checked_cast<TextureImpl*>(cmd.texture);
    if (canClearWithRenderPass(texture->m_desc))
    {
        WGPUColor color = {cmd.clearValue[0], cmd.clearValue[1], cmd.clearValue[2], cmd.clearValue[3]};
        clearTextureWithRenderPass(texture, cmd.subresourceRange, color, false, 0.f, false, 0);
        return;
    }
    PackFloatFunc packFloat = getFormatConversionFuncs(texture->m_desc.format).packFloatFunc;
    if (!packFloat)
    {
        NOT_SUPPORTED(ICommandEncoder, clearTextureFloat);
        return;
    }
    float clearValue[4] = {cmd.clearValue[0], cmd.clearValue[1], cmd.clearValue[2], cmd.clearValue[3]};
    const FormatInfo& formatInfo = getFormatInfo(texture->m_desc.format);
    if (formatInfo.kind == FormatKind::Normalized)
    {
        // The pack functions do not clamp, unlike render attachment clears.
        float minValue = formatInfo.isSigned ? -1.f : 0.f;
        for (float& value : clearValue)
            value = clamp(value, minValue, 1.f);
    }
    uint8_t texel[16] = {};
    packFloat(clearValue, texel);
    clearTextureWithCopy(texture, cmd.subresourceRange, texel);
}

/// Clears integer textures, interpreting the recorded bits according to the format's signedness.
void CommandRecorder::cmdClearTextureUint(const commands::ClearTextureUint& cmd)
{
    TextureImpl* texture = checked_cast<TextureImpl*>(cmd.texture);
    if (canClearWithRenderPass(texture->m_desc))
    {
        // Signed integer clear values are stored as the bits of int32_t.
        bool isSigned = getFormatInfo(texture->m_desc.format).isSigned;
        auto toDouble = [&](uint32_t value)
        {
            return isSigned ? double(int32_t(value)) : double(value);
        };
        WGPUColor color = {
            toDouble(cmd.clearValue[0]),
            toDouble(cmd.clearValue[1]),
            toDouble(cmd.clearValue[2]),
            toDouble(cmd.clearValue[3]),
        };
        clearTextureWithRenderPass(texture, cmd.subresourceRange, color, false, 0.f, false, 0);
        return;
    }
    PackIntFunc packInt = getFormatConversionFuncs(texture->m_desc.format).packIntFunc;
    if (!packInt)
    {
        NOT_SUPPORTED(ICommandEncoder, clearTextureUint);
        return;
    }
    uint8_t texel[16] = {};
    packInt(cmd.clearValue, texel);
    clearTextureWithCopy(texture, cmd.subresourceRange, texel);
}

/// Clears selected depth/stencil aspects of textures created with attachment usage.
void CommandRecorder::cmdClearTextureDepthStencil(const commands::ClearTextureDepthStencil& cmd)
{
    TextureImpl* texture = checked_cast<TextureImpl*>(cmd.texture);
    if (!canClearWithRenderPass(texture->m_desc))
    {
        // Depth and stencil textures can only be cleared as attachments.
        NOT_SUPPORTED(ICommandEncoder, clearTextureDepthStencil);
        return;
    }
    clearTextureWithRenderPass(
        texture,
        cmd.subresourceRange,
        {},
        cmd.clearDepth,
        cmd.depthValue,
        cmd.clearStencil,
        cmd.stencilValue
    );
}

/// Clears each selected mip/layer and 3D slice with an empty render pass, preserving uncleared aspects.
void CommandRecorder::clearTextureWithRenderPass(
    TextureImpl* texture,
    const SubresourceRange& range,
    const WGPUColor& color,
    bool clearDepth,
    float depthValue,
    bool clearStencil,
    uint8_t stencilValue
)
{
    const TextureDesc& desc = texture->m_desc;
    const FormatInfo& formatInfo = getFormatInfo(desc.format);
    bool is3D = desc.type == TextureType::Texture3D;

    for (uint32_t mip = range.mip; mip < range.mip + range.mipCount; ++mip)
    {
        uint32_t sliceCount = is3D ? calcMipSize(desc.size, mip).depth : 1;
        for (uint32_t layer = range.layer; layer < range.layer + range.layerCount; ++layer)
        {
            WGPUTextureViewDescriptor viewDesc = {};
            viewDesc.format = translateTextureFormat(desc.format);
            viewDesc.dimension = is3D ? WGPUTextureViewDimension_3D : WGPUTextureViewDimension_2D;
            viewDesc.baseMipLevel = mip;
            viewDesc.mipLevelCount = 1;
            viewDesc.baseArrayLayer = is3D ? 0 : layer;
            viewDesc.arrayLayerCount = 1;
            viewDesc.aspect = WGPUTextureAspect_All;
            WGPUTextureView view = m_ctx.api.wgpuTextureCreateView(texture->m_texture, &viewDesc);
            SLANG_RHI_DEFERRED({ m_ctx.api.wgpuTextureViewRelease(view); });

            for (uint32_t slice = 0; slice < sliceCount; ++slice)
            {
                WGPURenderPassColorAttachment colorAttachment = {};
                WGPURenderPassDepthStencilAttachment depthStencilAttachment = {};
                WGPURenderPassDescriptor passDesc = {};
                if (formatInfo.hasDepth || formatInfo.hasStencil)
                {
                    depthStencilAttachment.view = view;
                    if (formatInfo.hasDepth)
                    {
                        depthStencilAttachment.depthLoadOp = clearDepth ? WGPULoadOp_Clear : WGPULoadOp_Load;
                        depthStencilAttachment.depthStoreOp = WGPUStoreOp_Store;
                        depthStencilAttachment.depthClearValue = depthValue;
                    }
                    if (formatInfo.hasStencil)
                    {
                        depthStencilAttachment.stencilLoadOp = clearStencil ? WGPULoadOp_Clear : WGPULoadOp_Load;
                        depthStencilAttachment.stencilStoreOp = WGPUStoreOp_Store;
                        depthStencilAttachment.stencilClearValue = stencilValue;
                    }
                    passDesc.depthStencilAttachment = &depthStencilAttachment;
                }
                else
                {
                    colorAttachment.view = view;
                    colorAttachment.depthSlice = is3D ? slice : WGPU_DEPTH_SLICE_UNDEFINED;
                    colorAttachment.loadOp = WGPULoadOp_Clear;
                    colorAttachment.storeOp = WGPUStoreOp_Store;
                    colorAttachment.clearValue = color;
                    passDesc.colorAttachmentCount = 1;
                    passDesc.colorAttachments = &colorAttachment;
                }
                WGPURenderPassEncoder pass = m_ctx.api.wgpuCommandEncoderBeginRenderPass(m_commandEncoder, &passDesc);
                m_ctx.api.wgpuRenderPassEncoderEnd(pass);
                m_ctx.api.wgpuRenderPassEncoderRelease(pass);
            }
        }
    }
}

/// Copies a repeated packed texel into the selected subresources using a staging buffer capped at about 4 MiB.
/// Requires CopyDestination usage; each 3D slice is copied in row chunks from the same staging buffer.
void CommandRecorder::clearTextureWithCopy(TextureImpl* texture, const SubresourceRange& range, const uint8_t* texel)
{
    const TextureDesc& desc = texture->m_desc;
    // Like transfer clears on Vulkan, copying into the texture requires copy destination usage.
    if (!is_set(desc.usage, TextureUsage::CopyDestination))
    {
        m_device->printError(
            "Clearing a texture without RenderTarget or DepthStencil usage requires TextureUsage::CopyDestination\n"
        );
        return;
    }
    const FormatInfo& formatInfo = getFormatInfo(desc.format);
    bool is3D = desc.type == TextureType::Texture3D;
    uint32_t texelSize = formatInfo.blockSizeInBytes;

    // Fill a buffer with rows of the largest mip level in the range, limited to about 4 MB.
    Extent3D size = calcMipSize(desc.size, range.mip);
    uint32_t bytesPerRow = math::calcAligned2(size.width * texelSize, 256);
    uint32_t chunkRows = std::max<uint32_t>(1, std::min<uint32_t>(size.height, (4 * 1024 * 1024) / bytesPerRow));

    WGPUBufferDescriptor bufferDesc = {};
    bufferDesc.usage = WGPUBufferUsage_CopySrc;
    bufferDesc.size = uint64_t(bytesPerRow) * chunkRows;
    bufferDesc.mappedAtCreation = true;
    WGPUBuffer buffer = m_ctx.api.wgpuDeviceCreateBuffer(m_ctx.device, &bufferDesc);
    if (!buffer)
    {
        m_device->printError("Failed to create staging buffer for texture clear\n");
        return;
    }
    // Releasing the buffer after recording the copies is fine, as the command buffer references it.
    SLANG_RHI_DEFERRED({ m_ctx.api.wgpuBufferRelease(buffer); });

    uint8_t* data = static_cast<uint8_t*>(m_ctx.api.wgpuBufferGetMappedRange(buffer, 0, bufferDesc.size));
    if (!data)
    {
        m_device->printError("Failed to get mapped staging buffer for texture clear\n");
        m_ctx.api.wgpuBufferUnmap(buffer);
        return;
    }
    for (uint32_t row = 0; row < chunkRows; ++row)
    {
        for (uint32_t x = 0; x < size.width; ++x)
        {
            std::memcpy(data + row * bytesPerRow + x * texelSize, texel, texelSize);
        }
    }
    m_ctx.api.wgpuBufferUnmap(buffer);

    for (uint32_t mip = range.mip; mip < range.mip + range.mipCount; ++mip)
    {
        Extent3D mipSize = calcMipSize(desc.size, mip);
        for (uint32_t layer = range.layer; layer < range.layer + range.layerCount; ++layer)
        {
            uint32_t sliceCount = is3D ? mipSize.depth : 1;
            for (uint32_t slice = 0; slice < sliceCount; ++slice)
            {
                for (uint32_t y = 0; y < mipSize.height; y += chunkRows)
                {
                    WGPUTexelCopyBufferInfo src = {};
                    src.buffer = buffer;
                    src.layout.offset = 0;
                    src.layout.bytesPerRow = bytesPerRow;
                    src.layout.rowsPerImage = chunkRows;

                    WGPUTexelCopyTextureInfo dst = {};
                    dst.texture = texture->m_texture;
                    dst.mipLevel = mip;
                    dst.origin = {0, y, is3D ? slice : layer};
                    dst.aspect = WGPUTextureAspect_All;

                    WGPUExtent3D extent = {mipSize.width, std::min(chunkRows, mipSize.height - y), 1};
                    m_ctx.api.wgpuCommandEncoderCopyBufferToTexture(m_commandEncoder, &src, &dst, &extent);
                }
            }
        }
    }
}

void CommandRecorder::cmdUploadTextureData(const commands::UploadTextureData& cmd)
{
    auto dst = checked_cast<TextureImpl*>(cmd.dst);

    // WebGPU does not allow copies into some formats (e.g. Depth32Float).
    FormatSupport formatSupport = FormatSupport::None;
    m_device->getFormatSupport(dst->m_desc.format, &formatSupport);
    if (!is_set(formatSupport, FormatSupport::CopyDestination))
    {
        m_device->printError(
            "uploadTextureData: format %s does not support copies into it on WebGPU\n",
            getFormatInfo(dst->m_desc.format).name
        );
        return;
    }

    SubresourceRange subresourceRange = cmd.subresourceRange;

    SubresourceLayout* srLayout = cmd.layouts;
    Offset bufferOffset = cmd.srcOffset;
    auto buffer = checked_cast<BufferImpl*>(cmd.srcBuffer);

    for (uint32_t layerOffset = 0; layerOffset < subresourceRange.layerCount; layerOffset++)
    {
        uint32_t layer = subresourceRange.layer + layerOffset;
        for (uint32_t mipOffset = 0; mipOffset < subresourceRange.mipCount; mipOffset++)
        {
            uint32_t mip = subresourceRange.mip + mipOffset;

            WGPUTexelCopyBufferInfo srcRegion;
            srcRegion.buffer = buffer->m_buffer;
            srcRegion.layout.bytesPerRow = srLayout->rowPitch;
            srcRegion.layout.rowsPerImage = srLayout->rowCount;

            srcRegion.layout.offset = bufferOffset;

            // Can't be copying multiple layers from a volume texture
            SLANG_RHI_ASSERT(layer == 0 || cmd.offset.z == 0);
            uint32_t z = cmd.offset.z + layer;

            WGPUTexelCopyTextureInfo dstRegion;
            dstRegion.aspect = WGPUTextureAspect_All;
            dstRegion.mipLevel = mip;
            dstRegion.origin = {(uint32_t)cmd.offset.x, (uint32_t)cmd.offset.y, z};
            dstRegion.texture = dst->m_texture;

            WGPUExtent3D copySize;
            copySize.width = math::calcAligned(srLayout->size.width, srLayout->blockWidth);
            copySize.height = math::calcAligned(srLayout->size.height, srLayout->blockHeight);
            copySize.depthOrArrayLayers = srLayout->size.depth;

            m_ctx.api.wgpuCommandEncoderCopyBufferToTexture(m_commandEncoder, &srcRegion, &dstRegion, &copySize);

            bufferOffset += srLayout->sizeInBytes;
            srLayout++;
        }
    }
}

void CommandRecorder::cmdResolveQuery(const commands::ResolveQuery& cmd)
{
    if (cmd.count == 0)
    {
        return;
    }

    endPassEncoder();
#if SLANG_WASM
    // Deferred encoder timestamps must be written before an explicit resolve
    // copies those query results to the destination buffer.
    flushRemainingPendingTimestampWrites();
#endif

    QueryPoolImpl* queryPool = checked_cast<QueryPoolImpl*>(cmd.queryPool);
    BufferImpl* buffer = checked_cast<BufferImpl*>(cmd.buffer);
    if (buffer->m_uploadData)
        buffer->m_uploadDataStale = true;
    const uint64_t resolveSize = math::calcAligned2(uint64_t(cmd.count) * sizeof(uint64_t), 4);

    WGPUBufferDescriptor scratchDesc = {};
    scratchDesc.size = resolveSize;
    scratchDesc.usage = WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc;
    WGPUBuffer scratch = m_ctx.api.wgpuDeviceCreateBuffer(m_ctx.device, &scratchDesc);
    if (!scratch)
    {
        return;
    }
    m_commandBuffer->m_queryResolveScratch.push_back(scratch);

    m_ctx.api
        .wgpuCommandEncoderResolveQuerySet(m_commandEncoder, queryPool->m_querySet, cmd.index, cmd.count, scratch, 0);
    m_ctx.api.wgpuCommandEncoderCopyBufferToBuffer(
        m_commandEncoder,
        scratch,
        0,
        buffer->m_buffer,
        cmd.offset,
        uint64_t(cmd.count) * sizeof(uint64_t)
    );
}

void CommandRecorder::resolveTimestampQueryResults(const CommandList::QueryWriteRangeList& queryWrites)
{
    for (const auto& queryWrite : queryWrites)
    {
        if (queryWrite.queryPool->getDesc().type != QueryType::Timestamp || queryWrite.count == 0)
        {
            continue;
        }

        QueryPoolImpl* queryPool = checked_cast<QueryPoolImpl*>(queryWrite.queryPool);
        m_ctx.api.wgpuCommandEncoderResolveQuerySet(
            m_commandEncoder,
            queryPool->m_querySet,
            queryWrite.index,
            queryWrite.count,
            queryPool->m_resolveBuffer,
            0
        );
        m_ctx.api.wgpuCommandEncoderCopyBufferToBuffer(
            m_commandEncoder,
            queryPool->m_resolveBuffer,
            0,
            queryPool->m_readbackBuffer,
            uint64_t(queryWrite.index) * sizeof(uint64_t),
            uint64_t(queryWrite.count) * sizeof(uint64_t)
        );
    }
}

void CommandRecorder::cmdBeginRenderPass(const commands::BeginRenderPass& cmd)
{
    const RenderPassDesc& desc = cmd.desc;

#if SLANG_WASM
    if (usesTimestampPassEmulation())
    {
        storeRenderPassDesc(desc);
        m_passDebugGroups.clear();
        endPassEncoder();
        beginStoredRenderPass(false, nullptr);
        m_renderPassActive = true;
        return;
    }
#endif
    short_vector<WGPURenderPassColorAttachment, 8> colorAttachments(desc.colorAttachmentCount, {});
    for (uint32_t i = 0; i < desc.colorAttachmentCount; ++i)
    {
        const RenderPassColorAttachment& attachmentIn = desc.colorAttachments[i];
        WGPURenderPassColorAttachment& attachment = colorAttachments[i];
        attachment.view = checked_cast<TextureViewImpl*>(attachmentIn.view)->m_textureView;
        attachment.resolveTarget = attachmentIn.resolveTarget
                                       ? checked_cast<TextureViewImpl*>(attachmentIn.resolveTarget)->m_textureView
                                       : nullptr;
        attachment.depthSlice = -1; // TODO not provided
        attachment.loadOp = translateLoadOp(attachmentIn.loadOp);
        attachment.storeOp = translateStoreOp(attachmentIn.storeOp);
        attachment.clearValue.r = attachmentIn.clearValue[0];
        attachment.clearValue.g = attachmentIn.clearValue[1];
        attachment.clearValue.b = attachmentIn.clearValue[2];
        attachment.clearValue.a = attachmentIn.clearValue[3];
    }

    WGPURenderPassDepthStencilAttachment depthStencilAttachment = {};
    if (desc.depthStencilAttachment)
    {
        const RenderPassDepthStencilAttachment& attachmentIn = *desc.depthStencilAttachment;
        WGPURenderPassDepthStencilAttachment& attachment = depthStencilAttachment;
        TextureViewImpl* view = checked_cast<TextureViewImpl*>(attachmentIn.view);
        attachment.view = view->m_textureView;
        Format format = view->m_desc.format == Format::Undefined ? view->m_texture->m_desc.format : view->m_desc.format;
        // WebGPU requires undefined load/store ops on read-only aspects.
        if (!attachmentIn.depthReadOnly)
        {
            attachment.depthLoadOp = translateLoadOp(attachmentIn.depthLoadOp);
            attachment.depthStoreOp = translateStoreOp(attachmentIn.depthStoreOp);
        }
        attachment.depthClearValue = attachmentIn.depthClearValue;
        attachment.depthReadOnly = attachmentIn.depthReadOnly;
        if (getFormatInfo(format).hasStencil)
        {
            if (!attachmentIn.stencilReadOnly)
            {
                attachment.stencilLoadOp = translateLoadOp(attachmentIn.stencilLoadOp);
                attachment.stencilStoreOp = translateStoreOp(attachmentIn.stencilStoreOp);
            }
            attachment.stencilClearValue = attachmentIn.stencilClearValue;
            attachment.stencilReadOnly = attachmentIn.stencilReadOnly;
        }
    }

    WGPURenderPassDescriptor passDesc = {};
    passDesc.colorAttachmentCount = desc.colorAttachmentCount;
    passDesc.colorAttachments = colorAttachments.data();
    passDesc.depthStencilAttachment = desc.depthStencilAttachment ? &depthStencilAttachment : nullptr;
    // passDesc.occlusionQuerySet not supported

    endPassEncoder();
    m_renderPassEncoder = m_ctx.api.wgpuCommandEncoderBeginRenderPass(m_commandEncoder, &passDesc);
    m_renderPassActive = true;
}

void CommandRecorder::cmdEndRenderPass(const commands::EndRenderPass& cmd)
{
    endPassEncoder();
    m_renderPassActive = false;
#if SLANG_WASM
    if (usesTimestampPassEmulation())
    {
        m_passDebugGroups.clear();
    }
#endif
}

void CommandRecorder::cmdSetRenderState(const commands::SetRenderState& cmd)
{
    if (!m_renderPassEncoder)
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

    WGPURenderPassEncoder encoder = m_renderPassEncoder;

    if (updatePipeline)
    {
        m_renderPipeline = checked_cast<RenderPipelineImpl*>(cmd.pipeline);
        m_ctx.api.wgpuRenderPassEncoderSetPipeline(encoder, m_renderPipeline->m_renderPipeline);
    }

    if (updateBindings)
    {
        m_bindingData = static_cast<BindingDataImpl*>(cmd.bindingData);
        for (uint32_t groupIndex = 0; groupIndex < m_bindingData->bindGroupCount; groupIndex++)
        {
            m_ctx.api.wgpuRenderPassEncoderSetBindGroup(
                m_renderPassEncoder,
                groupIndex,
                m_bindingData->bindGroups[groupIndex],
                0,
                nullptr
            );
        }
    }

    if (updateStencilRef)
    {
        m_ctx.api.wgpuRenderPassEncoderSetStencilReference(m_renderPassEncoder, state.stencilRef);
    }

    if (updateBlendConstant)
    {
        WGPUColor color = {
            state.blendConstant[0],
            state.blendConstant[1],
            state.blendConstant[2],
            state.blendConstant[3],
        };
        m_ctx.api.wgpuRenderPassEncoderSetBlendConstant(m_renderPassEncoder, &color);
    }

    if (updateVertexBuffers)
    {
        for (uint32_t i = 0; i < state.vertexBufferCount; ++i)
        {
            BufferImpl* buffer = checked_cast<BufferImpl*>(state.vertexBuffers[i].buffer);
            uint64_t offset = state.vertexBuffers[i].offset;
            m_ctx.api.wgpuRenderPassEncoderSetVertexBuffer(
                m_renderPassEncoder,
                i,
                buffer->m_buffer,
                offset,
                buffer->m_desc.size - offset
            );
        }
    }

    if (updateIndexBuffer)
    {
        if (state.indexBuffer.buffer)
        {
            BufferImpl* buffer = checked_cast<BufferImpl*>(state.indexBuffer.buffer);
            uint64_t offset = state.indexBuffer.offset;
            m_ctx.api.wgpuRenderPassEncoderSetIndexBuffer(
                m_renderPassEncoder,
                buffer->m_buffer,
                state.indexFormat == IndexFormat::Uint32 ? WGPUIndexFormat_Uint32 : WGPUIndexFormat_Uint16,
                offset,
                buffer->m_desc.size - offset
            );
        }
    }

    if (updateViewports && state.viewportCount > 0)
    {
        const Viewport& viewport = state.viewports[0];
        m_ctx.api.wgpuRenderPassEncoderSetViewport(
            m_renderPassEncoder,
            viewport.originX,
            viewport.originY,
            viewport.extentX,
            viewport.extentY,
            viewport.minZ,
            viewport.maxZ
        );
    }

    if (updateScissorRects && state.scissorRectCount > 0)
    {
        const ScissorRect& scissorRect = state.scissorRects[0];
        m_ctx.api.wgpuRenderPassEncoderSetScissorRect(
            m_renderPassEncoder,
            scissorRect.minX,
            scissorRect.minY,
            scissorRect.maxX - scissorRect.minX,
            scissorRect.maxY - scissorRect.minY
        );
    }

    m_renderStateValid = true;
    m_renderState = state;

    m_computeStateValid = false;
    m_computePipeline = nullptr;
}

void CommandRecorder::cmdDraw(const commands::Draw& cmd)
{
    if (!m_renderStateValid)
        return;

    m_ctx.api.wgpuRenderPassEncoderDraw(
        m_renderPassEncoder,
        cmd.args.vertexCount,
        cmd.args.instanceCount,
        cmd.args.startVertexLocation,
        cmd.args.startInstanceLocation
    );
}

void CommandRecorder::cmdDrawIndexed(const commands::DrawIndexed& cmd)
{
    if (!m_renderStateValid)
        return;

    m_ctx.api.wgpuRenderPassEncoderDrawIndexed(
        m_renderPassEncoder,
        cmd.args.vertexCount,
        cmd.args.instanceCount,
        cmd.args.startIndexLocation,
        cmd.args.startVertexLocation,
        cmd.args.startInstanceLocation
    );
}

void CommandRecorder::cmdDrawIndirect(const commands::DrawIndirect& cmd)
{
    if (!m_renderStateValid)
        return;

    // A single draw uses core WebGPU and does not require Dawn's optional
    // MultiDrawIndirect feature (which may not be enabled on this device).
    if (cmd.maxDrawCount == 1 && !cmd.countBuffer)
    {
        m_ctx.api.wgpuRenderPassEncoderDrawIndirect(
            m_renderPassEncoder,
            checked_cast<BufferImpl*>(cmd.argBuffer.buffer)->m_buffer,
            cmd.argBuffer.offset
        );
        return;
    }

#if !SLANG_WASM
    m_ctx.api.wgpuRenderPassEncoderMultiDrawIndirect(
        m_renderPassEncoder,
        checked_cast<BufferImpl*>(cmd.argBuffer.buffer)->m_buffer,
        cmd.argBuffer.offset,
        cmd.maxDrawCount,
        cmd.countBuffer ? checked_cast<BufferImpl*>(cmd.countBuffer.buffer)->m_buffer : nullptr,
        cmd.countBuffer.offset
    );
#else
    SLANG_UNUSED(cmd);
    NOT_SUPPORTED(IRenderPassEncoder, drawIndirect);
#endif
}

void CommandRecorder::cmdDrawIndexedIndirect(const commands::DrawIndexedIndirect& cmd)
{
    if (!m_renderStateValid)
        return;

    if (cmd.maxDrawCount == 1 && !cmd.countBuffer)
    {
        m_ctx.api.wgpuRenderPassEncoderDrawIndexedIndirect(
            m_renderPassEncoder,
            checked_cast<BufferImpl*>(cmd.argBuffer.buffer)->m_buffer,
            cmd.argBuffer.offset
        );
        return;
    }

#if !SLANG_WASM
    m_ctx.api.wgpuRenderPassEncoderMultiDrawIndexedIndirect(
        m_renderPassEncoder,
        checked_cast<BufferImpl*>(cmd.argBuffer.buffer)->m_buffer,
        cmd.argBuffer.offset,
        cmd.maxDrawCount,
        cmd.countBuffer ? checked_cast<BufferImpl*>(cmd.countBuffer.buffer)->m_buffer : nullptr,
        cmd.countBuffer.offset
    );
#else
    SLANG_UNUSED(cmd);
    NOT_SUPPORTED(IRenderPassEncoder, drawIndexedIndirect);
#endif
}

void CommandRecorder::cmdDrawMeshTasks(const commands::DrawMeshTasks& cmd)
{
    SLANG_UNUSED(cmd);
    NOT_SUPPORTED(IRenderPassEncoder, drawMeshTasks);
}

void CommandRecorder::cmdBeginComputePass(const commands::BeginComputePass& cmd)
{
    SLANG_UNUSED(cmd);
    endPassEncoder();
#if SLANG_WASM
    if (usesTimestampPassEmulation())
    {
        m_passDebugGroups.clear();
        beginStoredComputePass(nullptr);
        m_computePassActive = true;
        return;
    }
#endif
    m_computePassEncoder = m_ctx.api.wgpuCommandEncoderBeginComputePass(m_commandEncoder, nullptr);
    m_computePassActive = true;
}

void CommandRecorder::cmdEndComputePass(const commands::EndComputePass& cmd)
{
    endPassEncoder();
    m_computePassActive = false;
#if SLANG_WASM
    if (usesTimestampPassEmulation())
    {
        m_passDebugGroups.clear();
    }
#endif
}

void CommandRecorder::cmdSetComputeState(const commands::SetComputeState& cmd)
{
    if (!m_computePassActive)
        return;

    bool updatePipeline = !m_computeStateValid || cmd.pipeline != m_computePipeline;
    bool updateBindings = updatePipeline || cmd.bindingData != m_bindingData;

    WGPUComputePassEncoder encoder = m_computePassEncoder;

    if (updatePipeline)
    {
        m_computePipeline = checked_cast<ComputePipelineImpl*>(cmd.pipeline);
        m_ctx.api.wgpuComputePassEncoderSetPipeline(encoder, m_computePipeline->m_computePipeline);
    }

    if (updateBindings)
    {
        m_bindingData = static_cast<BindingDataImpl*>(cmd.bindingData);
        for (uint32_t groupIndex = 0; groupIndex < m_bindingData->bindGroupCount; groupIndex++)
        {
            m_ctx.api.wgpuComputePassEncoderSetBindGroup(
                m_computePassEncoder,
                groupIndex,
                m_bindingData->bindGroups[groupIndex],
                0,
                nullptr
            );
        }
    }

    m_computeStateValid = true;
}

void CommandRecorder::cmdDispatchCompute(const commands::DispatchCompute& cmd)
{
    if (!m_computeStateValid)
        return;

    m_ctx.api.wgpuComputePassEncoderDispatchWorkgroups(m_computePassEncoder, cmd.x, cmd.y, cmd.z);
}

void CommandRecorder::cmdDispatchComputeIndirect(const commands::DispatchComputeIndirect& cmd)
{
    if (!m_computeStateValid)
        return;

    m_ctx.api.wgpuComputePassEncoderDispatchWorkgroupsIndirect(
        m_computePassEncoder,
        checked_cast<BufferImpl*>(cmd.argBuffer.buffer)->m_buffer,
        cmd.argBuffer.offset
    );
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
    SLANG_UNUSED(cmd);
    NOT_SUPPORTED(ICommandEncoder, buildAccelerationStructure);
}

void CommandRecorder::cmdBuildMicromap(const commands::BuildMicromap& cmd)
{
    SLANG_UNUSED(cmd);
    NOT_SUPPORTED(ICommandEncoder, buildMicromap);
}

void CommandRecorder::cmdCopyAccelerationStructure(const commands::CopyAccelerationStructure& cmd)
{
    SLANG_UNUSED(cmd);
    NOT_SUPPORTED(ICommandEncoder, copyAccelerationStructure);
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

void CommandRecorder::cmdInitializeTexture(const commands::InitializeTexture& cmd)
{
    SLANG_UNUSED(cmd);
}

void CommandRecorder::cmdGlobalBarrier(const commands::GlobalBarrier& cmd)
{
    SLANG_UNUSED(cmd);
}

void CommandRecorder::cmdAliasResources(const commands::AliasResources& cmd)
{
    SLANG_UNUSED(cmd);
}

void CommandRecorder::cmdPushDebugGroup(const commands::PushDebugGroup& cmd)
{
    if (m_renderPassActive)
    {
        m_ctx.api.wgpuRenderPassEncoderPushDebugGroup(m_renderPassEncoder, translateString(cmd.name));
#if SLANG_WASM
        if (usesTimestampPassEmulation())
        {
            m_passDebugGroups.emplace_back(cmd.name ? cmd.name : "");
        }
#endif
    }
    else if (m_computePassActive)
    {
        m_ctx.api.wgpuComputePassEncoderPushDebugGroup(m_computePassEncoder, translateString(cmd.name));
#if SLANG_WASM
        if (usesTimestampPassEmulation())
        {
            m_passDebugGroups.emplace_back(cmd.name ? cmd.name : "");
        }
#endif
    }
    else
    {
        m_ctx.api.wgpuCommandEncoderPushDebugGroup(m_commandEncoder, translateString(cmd.name));
    }
}

void CommandRecorder::cmdPopDebugGroup(const commands::PopDebugGroup& cmd)
{
    if (m_renderPassActive)
    {
        m_ctx.api.wgpuRenderPassEncoderPopDebugGroup(m_renderPassEncoder);
#if SLANG_WASM
        if (usesTimestampPassEmulation() && !m_passDebugGroups.empty())
        {
            m_passDebugGroups.pop_back();
        }
#endif
    }
    else if (m_computePassActive)
    {
        m_ctx.api.wgpuComputePassEncoderPopDebugGroup(m_computePassEncoder);
#if SLANG_WASM
        if (usesTimestampPassEmulation() && !m_passDebugGroups.empty())
        {
            m_passDebugGroups.pop_back();
        }
#endif
    }
    else
    {
        m_ctx.api.wgpuCommandEncoderPopDebugGroup(m_commandEncoder);
    }
}

void CommandRecorder::cmdInsertDebugMarker(const commands::InsertDebugMarker& cmd)
{
    if (m_renderPassActive)
    {
        m_ctx.api.wgpuRenderPassEncoderInsertDebugMarker(m_renderPassEncoder, translateString(cmd.name));
    }
    else if (m_computePassActive)
    {
        m_ctx.api.wgpuComputePassEncoderInsertDebugMarker(m_computePassEncoder, translateString(cmd.name));
    }
    else
    {
        m_ctx.api.wgpuCommandEncoderInsertDebugMarker(m_commandEncoder, translateString(cmd.name));
    }
}

void CommandRecorder::cmdWriteTimestamp(const commands::WriteTimestamp& cmd)
{
    QueryPoolImpl* queryPool = checked_cast<QueryPoolImpl*>(cmd.queryPool);
#if SLANG_WASM
    // Browser WebGPU has no stable inside-pass writeTimestamp feature. Record the
    // timestamp with pass timestampWrites, splitting an active pass when needed.
    if (!hasTimestampQuery())
    {
        return;
    }
    if (&cmd == m_passBeginTimestamp || &cmd == m_passEndTimestamp)
    {
        // Already written by the pass itself.
        return;
    }
    if (m_renderPassActive || m_computePassActive)
    {
        splitActivePassForTimestamp(queryPool, cmd.queryIndex);
        return;
    }
    // Browser WebGPU removed GPUCommandEncoder.writeTimestamp. Hold the write
    // until the next beginPass, even if copies or debug commands come first.
    // A timestamp with no later pass is flushed as a dummy compute pass. Avoid
    // dummy passes where possible, as Metal on iOS may not record their timestamps.
    m_pendingTimestampWrites.push_back({queryPool, cmd.queryIndex});
#else
    if (m_renderPassActive)
    {
        m_ctx.api.wgpuRenderPassEncoderWriteTimestamp(m_renderPassEncoder, queryPool->m_querySet, cmd.queryIndex);
    }
    else if (m_computePassActive)
    {
        m_ctx.api.wgpuComputePassEncoderWriteTimestamp(m_computePassEncoder, queryPool->m_querySet, cmd.queryIndex);
    }
    else
    {
        m_ctx.api.wgpuCommandEncoderWriteTimestamp(m_commandEncoder, queryPool->m_querySet, cmd.queryIndex);
    }
#endif
}

#if SLANG_WASM
bool CommandRecorder::hasTimestampQuery() const
{
    return m_device->hasFeature(Feature::TimestampQuery);
}

bool CommandRecorder::usesTimestampPassEmulation() const
{
    return m_commandBuffer && m_commandBuffer->m_commandList.writesTimestamp() && hasTimestampQuery();
}

void CommandRecorder::fillPassTimestampWrites(WGPUPassTimestampWrites& writes, const PendingTimestampWrite& pending)
{
    writes.querySet = pending.queryPool->m_querySet;
    writes.beginningOfPassWriteIndex = pending.queryIndex;
    writes.endOfPassWriteIndex = pending.queryPool->getDesc().count;
}

void CommandRecorder::storeRenderPassDesc(const RenderPassDesc& desc)
{
    m_renderPassColorAttachments.clear();
    for (uint32_t i = 0; i < desc.colorAttachmentCount; ++i)
    {
        m_renderPassColorAttachments.push_back(desc.colorAttachments[i]);
    }
    m_hasRenderPassDepthStencil = desc.depthStencilAttachment != nullptr;
    if (m_hasRenderPassDepthStencil)
    {
        m_renderPassDepthStencil = *desc.depthStencilAttachment;
    }
}

void CommandRecorder::beginStoredRenderPass(bool loadExistingContents, const PendingTimestampWrite* timestampWrite)
{
    short_vector<WGPURenderPassColorAttachment, 8> colorAttachments(m_renderPassColorAttachments.size(), {});
    for (uint32_t i = 0; i < m_renderPassColorAttachments.size(); ++i)
    {
        const RenderPassColorAttachment& attachmentIn = m_renderPassColorAttachments[i];
        WGPURenderPassColorAttachment& attachment = colorAttachments[i];
        attachment.view = checked_cast<TextureViewImpl*>(attachmentIn.view)->m_textureView;
        attachment.resolveTarget = attachmentIn.resolveTarget
                                       ? checked_cast<TextureViewImpl*>(attachmentIn.resolveTarget)->m_textureView
                                       : nullptr;
        attachment.depthSlice = -1; // TODO not provided
        attachment.loadOp = loadExistingContents ? WGPULoadOp_Load : translateLoadOp(attachmentIn.loadOp);
        attachment.storeOp = loadExistingContents ? WGPUStoreOp_Store : translateStoreOp(attachmentIn.storeOp);
        attachment.clearValue.r = attachmentIn.clearValue[0];
        attachment.clearValue.g = attachmentIn.clearValue[1];
        attachment.clearValue.b = attachmentIn.clearValue[2];
        attachment.clearValue.a = attachmentIn.clearValue[3];
    }

    WGPURenderPassDepthStencilAttachment depthStencilAttachment = {};
    if (m_hasRenderPassDepthStencil)
    {
        const RenderPassDepthStencilAttachment& attachmentIn = m_renderPassDepthStencil;
        WGPURenderPassDepthStencilAttachment& attachment = depthStencilAttachment;
        TextureViewImpl* view = checked_cast<TextureViewImpl*>(attachmentIn.view);
        attachment.view = view->m_textureView;
        Format format = view->m_desc.format == Format::Undefined ? view->m_texture->m_desc.format : view->m_desc.format;
        // WebGPU requires undefined load/store ops on read-only aspects.
        if (!attachmentIn.depthReadOnly)
        {
            attachment.depthLoadOp = loadExistingContents ? WGPULoadOp_Load : translateLoadOp(attachmentIn.depthLoadOp);
            attachment.depthStoreOp =
                loadExistingContents ? WGPUStoreOp_Store : translateStoreOp(attachmentIn.depthStoreOp);
        }
        attachment.depthClearValue = attachmentIn.depthClearValue;
        attachment.depthReadOnly = attachmentIn.depthReadOnly;
        if (getFormatInfo(format).hasStencil)
        {
            if (!attachmentIn.stencilReadOnly)
            {
                attachment.stencilLoadOp =
                    loadExistingContents ? WGPULoadOp_Load : translateLoadOp(attachmentIn.stencilLoadOp);
                attachment.stencilStoreOp =
                    loadExistingContents ? WGPUStoreOp_Store : translateStoreOp(attachmentIn.stencilStoreOp);
            }
            attachment.stencilClearValue = attachmentIn.stencilClearValue;
            attachment.stencilReadOnly = attachmentIn.stencilReadOnly;
        }
    }

    WGPURenderPassDescriptor passDesc = {};
    passDesc.colorAttachmentCount = m_renderPassColorAttachments.size();
    passDesc.colorAttachments = colorAttachments.data();
    passDesc.depthStencilAttachment = m_hasRenderPassDepthStencil ? &depthStencilAttachment : nullptr;

    WGPUPassTimestampWrites timestampWrites = WGPU_PASS_TIMESTAMP_WRITES_INIT;
    if (timestampWrite && hasTimestampQuery())
    {
        fillPassTimestampWrites(timestampWrites, *timestampWrite);
        passDesc.timestampWrites = &timestampWrites;
    }
    else if (takePassTimestampWrites(timestampWrites))
    {
        passDesc.timestampWrites = &timestampWrites;
    }

    m_renderPassEncoder = m_ctx.api.wgpuCommandEncoderBeginRenderPass(m_commandEncoder, &passDesc);
    replayPassDebugGroups();
}

void CommandRecorder::beginStoredComputePass(const PendingTimestampWrite* timestampWrite)
{
    WGPUPassTimestampWrites timestampWrites = WGPU_PASS_TIMESTAMP_WRITES_INIT;
    WGPUComputePassDescriptor passDesc = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
    if (timestampWrite && hasTimestampQuery())
    {
        fillPassTimestampWrites(timestampWrites, *timestampWrite);
        passDesc.timestampWrites = &timestampWrites;
        m_computePassEncoder = m_ctx.api.wgpuCommandEncoderBeginComputePass(m_commandEncoder, &passDesc);
    }
    else if (takePassTimestampWrites(timestampWrites))
    {
        passDesc.timestampWrites = &timestampWrites;
        m_computePassEncoder = m_ctx.api.wgpuCommandEncoderBeginComputePass(m_commandEncoder, &passDesc);
    }
    else
    {
        m_computePassEncoder = m_ctx.api.wgpuCommandEncoderBeginComputePass(m_commandEncoder, nullptr);
    }
    replayPassDebugGroups();
}

void CommandRecorder::replayPassDebugGroups()
{
    for (const std::string& name : m_passDebugGroups)
    {
        if (m_renderPassEncoder)
        {
            m_ctx.api.wgpuRenderPassEncoderPushDebugGroup(m_renderPassEncoder, translateString(name.c_str()));
        }
        else if (m_computePassEncoder)
        {
            m_ctx.api.wgpuComputePassEncoderPushDebugGroup(m_computePassEncoder, translateString(name.c_str()));
        }
    }
}

void CommandRecorder::closePassDebugGroups()
{
    // Keep m_passDebugGroups so the continuation pass can replay the same stack.
    for (size_t i = m_passDebugGroups.size(); i > 0; --i)
    {
        if (m_renderPassEncoder)
        {
            m_ctx.api.wgpuRenderPassEncoderPopDebugGroup(m_renderPassEncoder);
        }
        else if (m_computePassEncoder)
        {
            m_ctx.api.wgpuComputePassEncoderPopDebugGroup(m_computePassEncoder);
        }
    }
}

void CommandRecorder::restorePassStateAfterSplit()
{
    if (m_renderPassActive && m_renderStateValid && m_renderPassEncoder)
    {
        commands::SetRenderState cmd = {};
        cmd.state = m_renderState;
        cmd.pipeline = m_renderPipeline;
        cmd.bindingData = m_bindingData;
        m_renderStateValid = false;
        cmdSetRenderState(cmd);
    }
    else if (m_computePassActive && m_computeStateValid && m_computePassEncoder)
    {
        commands::SetComputeState cmd = {};
        cmd.pipeline = m_computePipeline;
        cmd.bindingData = m_bindingData;
        m_computeStateValid = false;
        cmdSetComputeState(cmd);
    }
}

void CommandRecorder::splitActivePassForTimestamp(QueryPoolImpl* queryPool, uint32_t queryIndex)
{
    PendingTimestampWrite pending{queryPool, queryIndex};

    // WebGPU rejects ending a pass with an open debug group stack. Close the
    // groups on this encoder; the continuation pass replays m_passDebugGroups.
    closePassDebugGroups();
    // Keep pipeline, bindings, and pass state so the continuation can rebind them.
    endPassEncoder(true);
    if (m_renderPassActive)
    {
        beginStoredRenderPass(true, &pending);
    }
    else if (m_computePassActive)
    {
        beginStoredComputePass(&pending);
    }

    restorePassStateAfterSplit();
}

void CommandRecorder::emitDummyTimestampPass(const PendingTimestampWrite& pending)
{
    if (!hasTimestampQuery())
    {
        return;
    }

    WGPUPassTimestampWrites timestampWrites = WGPU_PASS_TIMESTAMP_WRITES_INIT;
    fillPassTimestampWrites(timestampWrites, pending);

    WGPUComputePassDescriptor passDesc = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
    passDesc.timestampWrites = &timestampWrites;
    WGPUComputePassEncoder pass = m_ctx.api.wgpuCommandEncoderBeginComputePass(m_commandEncoder, &passDesc);
    if (!pass)
    {
        return;
    }
    m_ctx.api.wgpuComputePassEncoderEnd(pass);
    m_ctx.api.wgpuComputePassEncoderRelease(pass);
}

void CommandRecorder::findPassTimestamps(const CommandList& commandList, const CommandList::CommandSlot* beginPass)
{
    m_passBeginTimestamp = nullptr;
    m_passEndTimestamp = nullptr;
    bool hasWork = false;
    bool splitsPass = false;
    for (auto slot = beginPass->next; slot; slot = slot->next)
    {
        switch (slot->id)
        {
        case CommandID::WriteTimestamp:
        {
            const auto& cmd = commandList.getCommand<commands::WriteTimestamp>(slot);
            if (!hasWork && !m_passBeginTimestamp && m_pendingTimestampWrites.empty())
            {
                // Nothing has executed yet, so this is the beginning of the pass.
                m_passBeginTimestamp = &cmd;
                m_pendingTimestampWrites.push_back({checked_cast<QueryPoolImpl*>(cmd.queryPool), cmd.queryIndex});
            }
            else
            {
                splitsPass |= m_passEndTimestamp != nullptr;
                m_passEndTimestamp = &cmd;
            }
            break;
        }
        case CommandID::EndRenderPass:
        case CommandID::EndComputePass:
            if (splitsPass)
            {
                // The end of the first segment is not the end of the pass.
                m_passEndTimestamp = nullptr;
            }
            else if (!m_passEndTimestamp && slot->next && slot->next->id == CommandID::WriteTimestamp)
            {
                m_passEndTimestamp = &commandList.getCommand<commands::WriteTimestamp>(slot->next);
            }
            return;
        case CommandID::SetRenderState:
        case CommandID::SetComputeState:
        case CommandID::PushDebugGroup:
        case CommandID::PopDebugGroup:
        case CommandID::InsertDebugMarker:
            break;
        default:
            // Work after a timestamp puts that timestamp in the middle of the pass.
            hasWork = true;
            splitsPass |= m_passEndTimestamp != nullptr;
            break;
        }
    }
}

bool CommandRecorder::takePassTimestampWrites(WGPUPassTimestampWrites& writes)
{
    bool hasBeginWrite = takePendingTimestampWrite(writes);
    if (!m_passEndTimestamp)
    {
        return hasBeginWrite;
    }

    QueryPoolImpl* queryPool = checked_cast<QueryPoolImpl*>(m_passEndTimestamp->queryPool);
    if (!hasBeginWrite)
    {
        writes.querySet = queryPool->m_querySet;
        writes.beginningOfPassWriteIndex = queryPool->getDesc().count;
    }
    else if (
        writes.querySet != queryPool->m_querySet || writes.beginningOfPassWriteIndex == m_passEndTimestamp->queryIndex
    )
    {
        // A pass writes two distinct queries of a single query set. Defer or split for the end timestamp instead.
        m_passEndTimestamp = nullptr;
        return true;
    }
    writes.endOfPassWriteIndex = m_passEndTimestamp->queryIndex;
    return true;
}

bool CommandRecorder::takePendingTimestampWrite(WGPUPassTimestampWrites& writes)
{
    if (m_pendingTimestampWrites.empty())
    {
        return false;
    }
    if (!hasTimestampQuery())
    {
        m_pendingTimestampWrites.clear();
        return false;
    }

    // A pass can take only one beginning timestamp. Earlier pending writes keep
    // their recorded order by flushing through dummy passes first.
    while (m_pendingTimestampWrites.size() > 1)
    {
        emitDummyTimestampPass(m_pendingTimestampWrites.front());
        m_pendingTimestampWrites.erase(m_pendingTimestampWrites.begin());
    }

    const PendingTimestampWrite pending = m_pendingTimestampWrites.front();
    m_pendingTimestampWrites.clear();
    fillPassTimestampWrites(writes, pending);
    return true;
}

void CommandRecorder::flushRemainingPendingTimestampWrites()
{
    for (const PendingTimestampWrite& pending : m_pendingTimestampWrites)
    {
        emitDummyTimestampPass(pending);
    }
    m_pendingTimestampWrites.clear();
}
#endif

void CommandRecorder::cmdExecuteCallback(const commands::ExecuteCallback& cmd)
{
    NativeHandle nativeHandle{
        NativeHandleType::WGPUCommandEncoder,
        reinterpret_cast<uint64_t>(m_commandEncoder),
    };
    invokeExecuteCallback(cmd, nativeHandle);
}

void CommandRecorder::endPassEncoder(bool keepPassState)
{
    if (m_renderPassEncoder)
    {
        m_device->m_ctx.api.wgpuRenderPassEncoderEnd(m_renderPassEncoder);
        m_device->m_ctx.api.wgpuRenderPassEncoderRelease(m_renderPassEncoder);
        m_renderPassEncoder = nullptr;

        if (!keepPassState)
        {
            m_renderStateValid = false;
            m_renderState = {};
            m_renderPipeline = nullptr;
        }
    }
    if (m_computePassEncoder)
    {
        m_device->m_ctx.api.wgpuComputePassEncoderEnd(m_computePassEncoder);
        m_device->m_ctx.api.wgpuComputePassEncoderRelease(m_computePassEncoder);
        m_computePassEncoder = nullptr;

        if (!keepPassState)
        {
            m_computeStateValid = false;
            m_computePipeline = nullptr;
        }
    }

    if (!keepPassState)
    {
        m_bindingData = nullptr;
    }
}

// CommandQueueImpl

CommandQueueImpl::CommandQueueImpl(Device* device_, QueueType type)
    : CommandQueue(device_, type)
{
    DeviceImpl* device = getDevice<DeviceImpl>();
    m_queue = device->m_ctx.api.wgpuDeviceGetQueue(device->m_ctx.device);
}

CommandQueueImpl::~CommandQueueImpl()
{
    DeviceImpl* device = getDevice<DeviceImpl>();
    if (m_queue)
    {
        device->m_ctx.api.wgpuQueueRelease(m_queue);
    }
}

Result CommandQueueImpl::createCommandEncoder(const CommandEncoderDesc& desc, ICommandEncoder** outEncoder)
{
    RefPtr<CommandEncoderImpl> encoder = new CommandEncoderImpl(m_device, this, desc);
    returnComPtr(outEncoder, encoder);
    return SLANG_OK;
}

Result CommandQueueImpl::submit(const SubmitDesc& desc)
{
    DeviceImpl* device = getDevice<DeviceImpl>();

    // Retire completed work-done futures so the pending list tracks outstanding
    // submissions rather than the queue's lifetime submission count.
    updateLastFinishedID();

    // Wait for fences.
    for (uint32_t i = 0; i < desc.waitFenceCount; ++i)
    {
        // TODO: wait for fence
        uint64_t fenceValue;
        SLANG_RETURN_ON_FAIL(desc.waitFences[i]->getCurrentValue(&fenceValue));
        if (fenceValue < desc.waitFenceValues[i])
        {
            return SLANG_FAIL;
        }
    }

    ++m_lastSubmittedID;

    // Submit command buffers.
    short_vector<WGPUCommandBuffer, 16> commandBuffers;
    for (uint32_t i = 0; i < desc.commandBufferCount; i++)
    {
        CommandBufferImpl* commandBuffer = checked_cast<CommandBufferImpl*>(desc.commandBuffers[i]);
        for (const auto& queryWrite : commandBuffer->m_commandList.getQueryWrites())
        {
            checked_cast<QueryPool*>(queryWrite.queryPool)
                ->markQueryRangeSubmitted(queryWrite.index, queryWrite.count, m_lastSubmittedID);
        }
        commandBuffers.push_back(commandBuffer->m_commandBuffer);
    }
    device->m_ctx.api.wgpuQueueSubmit(m_queue, commandBuffers.size(), commandBuffers.data());

    m_pendingSubmissions.emplace_back();
    PendingSubmission& pending = m_pendingSubmissions.back();
    pending.submissionID = m_lastSubmittedID;

    WGPUQueueWorkDoneCallbackInfo callbackInfo = {};
    callbackInfo.mode = WGPUCallbackMode_WaitAnyOnly;
    callbackInfo.callback = [](WGPUQueueWorkDoneStatus status, WGPUStringView, void* userdata1, void*)
    {
        *static_cast<WGPUQueueWorkDoneStatus*>(userdata1) = status;
    };
    callbackInfo.userdata1 = &pending.status;
    pending.future = device->m_ctx.api.wgpuQueueOnSubmittedWorkDone(m_queue, callbackInfo);

    // Signal fences.
    for (uint32_t i = 0; i < desc.signalFenceCount; ++i)
    {
        SLANG_RETURN_ON_FAIL(desc.signalFences[i]->setCurrentValue(desc.signalFenceValues[i]));
    }

    return SLANG_OK;
}

uint64_t CommandQueueImpl::updateLastFinishedID()
{
    DeviceImpl* device = getDevice<DeviceImpl>();
    while (!m_pendingSubmissions.empty())
    {
        WGPUFutureWaitInfo waitInfo = {};
        waitInfo.future = m_pendingSubmissions.front().future;
        WGPUWaitStatus waitStatus = device->m_ctx.api.wgpuInstanceWaitAny(device->m_ctx.instance, 1, &waitInfo, 0);
        if (waitStatus != WGPUWaitStatus_Success || !waitInfo.completed)
        {
            break;
        }
        const PendingSubmission& pending = m_pendingSubmissions.front();
        if (pending.status != WGPUQueueWorkDoneStatus_Success)
        {
            // Work-done failure is queue-wide (device lost, destroyed queue, or
            // a cancelled callback). Later unresolved queries should fail too.
            m_submissionsFailed = true;
        }
        else if (!m_submissionsFailed)
        {
            // Never advance past a failed submission, or it would look finished.
            m_lastFinishedID = pending.submissionID;
        }
        m_pendingSubmissions.pop_front();
    }
    return m_lastFinishedID;
}

Result CommandQueueImpl::waitOnHost()
{
    DeviceImpl* device = getDevice<DeviceImpl>();

    // Wait for the command buffer to finish executing
    WGPUQueueWorkDoneStatus status = WGPUQueueWorkDoneStatus(0);
    WGPUWaitStatus waitStatus = WGPUWaitStatus_Error;
    {
        WGPUQueueWorkDoneCallbackInfo callbackInfo = {};
        callbackInfo.mode = WGPUCallbackMode_WaitAnyOnly;
        callbackInfo.callback = [](WGPUQueueWorkDoneStatus status_, WGPUStringView, void* userdata1, void* userdata2)
        {
            *(WGPUQueueWorkDoneStatus*)userdata1 = status_;
        };
        callbackInfo.userdata1 = &status;
        WGPUFuture future = device->m_ctx.api.wgpuQueueOnSubmittedWorkDone(m_queue, callbackInfo);
        waitStatus = wgpu::wait(device->m_ctx, future);
    }

    // Dawn keeps WaitAnyOnly futures tracked until they are waited on. Retire
    // each pending submission event before dropping the handle, including when
    // the queue wait itself fails.
    bool failed = waitStatus != WGPUWaitStatus_Success || status != WGPUQueueWorkDoneStatus_Success;
    while (!m_pendingSubmissions.empty())
    {
        PendingSubmission& pending = m_pendingSubmissions.front();
        WGPUWaitStatus pendingWaitStatus = wgpu::wait(device->m_ctx, pending.future);
        if (pendingWaitStatus != WGPUWaitStatus_Success || pending.status != WGPUQueueWorkDoneStatus_Success)
        {
            m_submissionsFailed = true;
            failed = true;
        }
        else if (!m_submissionsFailed)
        {
            m_lastFinishedID = pending.submissionID;
        }
        m_pendingSubmissions.pop_front();
    }
    if (failed)
    {
        m_submissionsFailed = true;
        return SLANG_FAIL;
    }
    return SLANG_OK;
}

Result CommandQueueImpl::getNativeHandle(NativeHandle* outHandle)
{
    outHandle->type = NativeHandleType::WGPUQueue;
    outHandle->value = (uint64_t)m_queue;
    return SLANG_OK;
}

Result DeviceImpl::getQueue(QueueType type, ICommandQueue** outQueue)
{
    if (type != QueueType::Graphics)
    {
        return SLANG_E_INVALID_ARG;
    }
    returnComPtrCopy(outQueue, m_queue);
    return SLANG_OK;
}

// CommandEncoderImpl

CommandEncoderImpl::CommandEncoderImpl(Device* device, CommandQueueImpl* queue, const CommandEncoderDesc& desc)
    : CommandEncoder(device, desc)
    , m_queue(queue)
{
    m_commandBuffer = new CommandBufferImpl(device, queue);
    m_commandList = &m_commandBuffer->m_commandList;
}

CommandEncoderImpl::~CommandEncoderImpl() {}

Result CommandEncoderImpl::getBindingData(RootShaderObject* rootObject, BindingData*& outBindingData)
{
    DeviceImpl* device = getDevice<DeviceImpl>();

    rootObject->trackResources(m_commandBuffer->m_trackedObjects);
    BindingDataBuilder builder;
    builder.m_device = device;
    builder.m_commandList = m_commandList;
    builder.m_constantBufferPool = &m_commandBuffer->m_constantBufferPool;
    builder.m_allocator = &m_commandBuffer->m_allocator;
    builder.m_bindingCache = &m_commandBuffer->m_bindingCache;
    RefPtr<ShaderProgram> program = rootObject->m_shaderProgram;
    if (program->isSpecializable())
    {
        ExtendedShaderObjectTypeList args;
        SLANG_RETURN_ON_FAIL(rootObject->collectSpecializationArgs(args));
        if (args.getCount() > 0)
        {
            RefPtr<ShaderProgram> specializedProgram;
            SLANG_RETURN_ON_FAIL(device->getSpecializedProgram(program, args, specializedProgram.writeRef()));
            program = specializedProgram;
        }
    }
    // TODO: Binding creation needs compiled resource-usage metadata, so deferred
    // shaders are currently compiled synchronously during draw/dispatch recording.
    // To let the pipeline resolver batch compilation at finish(), capture parameter
    // values during recording and defer native bind-group creation until resolution.
    SLANG_RETURN_ON_FAIL(program->compileShaders(device));
    auto specializedLayout = checked_cast<RootShaderObjectLayoutImpl*>(program->getRootShaderObjectLayout());
    SLANG_RETURN_ON_FAIL(specializedLayout->ensurePipelineLayout(checked_cast<ShaderProgramImpl*>(program.get())));
    return builder.bindAsRoot(rootObject, specializedLayout, (BindingDataImpl*&)outBindingData);
}

Result CommandEncoderImpl::finish(const CommandBufferDesc& desc, ICommandBuffer** outCommandBuffer)
{
    m_commandBuffer->setDesc(desc);
    {
        PipelineResolutionScope scope;
        SLANG_RETURN_ON_FAIL(resolvePipelines(m_device));
    }
    m_commandBuffer->m_constantBufferPool.finish();
    CommandRecorder recorder(getDevice<DeviceImpl>());
    SLANG_RETURN_ON_FAIL(recorder.record(m_commandBuffer, m_desc.label));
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

CommandBufferImpl::CommandBufferImpl(Device* device_, CommandQueueImpl* queue)
    : CommandBuffer(device_)
    , m_queue(queue)
{
    DeviceImpl* device = getDevice<DeviceImpl>();
    m_constantBufferPool.init(device);
}

CommandBufferImpl::~CommandBufferImpl()
{
    DeviceImpl* device = getDevice<DeviceImpl>();
    reset();
    if (m_commandBuffer)
    {
        device->m_ctx.api.wgpuCommandBufferRelease(m_commandBuffer);
    }
}

Result CommandBufferImpl::reset()
{
    DeviceImpl* device = getDevice<DeviceImpl>();
    m_constantBufferPool.reset();
    m_bindingCache.reset(device);
    for (WGPUBuffer scratch : m_queryResolveScratch)
    {
        device->m_ctx.api.wgpuBufferRelease(scratch);
    }
    m_queryResolveScratch.clear();
    return CommandBuffer::reset();
}

Result CommandBufferImpl::getNativeHandle(NativeHandle* outHandle)
{
    outHandle->type = NativeHandleType::WGPUCommandBuffer;
    outHandle->value = (uint64_t)m_commandBuffer;
    return SLANG_OK;
}

} // namespace rhi::wgpu
