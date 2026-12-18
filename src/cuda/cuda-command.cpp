#include "cuda-command.h"
#include "cuda-device.h"
#include "cuda-heap.h"
#include "cuda-pipeline.h"
#include "cuda-buffer.h"
#include "cuda-query.h"
#include "cuda-shader-object-layout.h"
#include "cuda-acceleration-structure.h"
#include "cuda-shader-table.h"
#include "cuda-shader-object.h"
#include "cuda-utils.h"
#include "../command-list.h"
#include "../strings.h"

#include "core/deferred.h"
#include "core/platform.h"


namespace rhi::cuda {

/// Puts the calling thread in CUDA's relaxed stream capture mode for the lifetime of the scope.
/// Normally CUDA fails if ANY stream is being captured into a CUDA graph when sync or query
/// ops happen. This disables that behaviour on the current thread for the duration of the scope.
struct RelaxedStreamCaptureScope
{
    CUstreamCaptureMode m_mode = CU_STREAM_CAPTURE_MODE_RELAXED;
    bool m_exchanged = false;

    RelaxedStreamCaptureScope()
    {
        // On success m_mode receives the thread's previous mode.
        m_exchanged = cuThreadExchangeStreamCaptureMode(&m_mode) == CUDA_SUCCESS;
    }
    ~RelaxedStreamCaptureScope()
    {
        if (m_exchanged)
        {
            cuThreadExchangeStreamCaptureMode(&m_mode);
        }
    }
    RelaxedStreamCaptureScope(const RelaxedStreamCaptureScope&) = delete;
    RelaxedStreamCaptureScope& operator=(const RelaxedStreamCaptureScope&) = delete;
};

// CUDA only exposes elapsed time between events, reported as float milliseconds. To present stable
// query timestamps, the queue records periodic timestamp anchors on its default stream. Each timestamp
// query stores the anchor generation that was current when the command buffer was submitted, and queue
// retirement computes:
//
//     query timestamp = resolved anchor offset + elapsed(anchor event, query event)
//
// Anchors live in a generation-tagged ring. Query results are cached when their command buffer retires,
// so old host reads do not need old anchor events. CUDA host callbacks are intentionally not used here
// because timestamp resolution calls CUDA APIs.

/// The maximum age of a timestamp anchor before it gets rolled.
static constexpr uint64_t kCudaTimestampAnchorMaxAgeNs = 4ull * 1000ull * 1000ull * 1000ull;

static uint64_t getTimestampAnchorTimeNs()
{
    return getMonotonicTimeNs();
}

static void destroyTimestampAnchor(TimestampAnchor& anchor)
{
    if (anchor.event)
    {
        SLANG_CUDA_ASSERT_ON_FAIL(cuEventSynchronize(anchor.event));
        SLANG_CUDA_ASSERT_ON_FAIL(cuEventDestroy(anchor.event));
    }
    anchor = {};
}

static size_t getTimestampAnchorSlot(uint64_t generation)
{
    return size_t(generation % CommandQueueImpl::kTimestampAnchorRingSize);
}

static TimestampAnchor* findTimestampAnchor(CommandQueueImpl* queue, uint64_t generation)
{
    if (generation == kInvalidTimestampAnchorGeneration)
    {
        return nullptr;
    }

    TimestampAnchor& anchor = queue->m_timestampAnchors[getTimestampAnchorSlot(generation)];
    return anchor.generation == generation ? &anchor : nullptr;
}

static Result resolveTimestampAnchor(CommandQueueImpl* queue, uint64_t generation);

static bool isTimestampAnchorInUse(CommandQueueImpl* queue, uint64_t generation)
{
    for (const InternalRefPtr<CommandBufferImpl>& commandBuffer : queue->m_commandBuffersInFlight)
    {
        if (commandBuffer->m_timestampAnchorGeneration == generation)
        {
            return true;
        }
    }
    return false;
}

static Result prepareTimestampAnchorSlotForReuse(CommandQueueImpl* queue, TimestampAnchor& anchor)
{
    if (!anchor.event)
    {
        return SLANG_OK;
    }

    // Resolve the current cumulative offset while the old ring slot is still available.
    if (anchor.generation != kInvalidTimestampAnchorGeneration)
    {
        SLANG_RETURN_ON_FAIL(resolveTimestampAnchor(queue, queue->m_currentAnchorGeneration));
    }

    SLANG_RETURN_ON_FAIL(queue->retireCommandBuffers());
    if (anchor.generation != kInvalidTimestampAnchorGeneration && isTimestampAnchorInUse(queue, anchor.generation))
    {
        SLANG_RETURN_ON_FAIL(queue->waitOnHost());
    }
    if (anchor.generation != kInvalidTimestampAnchorGeneration && isTimestampAnchorInUse(queue, anchor.generation))
    {
        return SLANG_FAIL;
    }

    destroyTimestampAnchor(anchor);
    return SLANG_OK;
}

static Result recordTimestampAnchor(CommandQueueImpl* queue, uint64_t generation)
{
    TimestampAnchor anchor = {};
    anchor.generation = generation;
    const uint64_t anchorTimeNs = getTimestampAnchorTimeNs();

    TimestampAnchor& slot = queue->m_timestampAnchors[getTimestampAnchorSlot(generation)];
    SLANG_RETURN_ON_FAIL(prepareTimestampAnchorSlotForReuse(queue, slot));

    SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuEventCreate(&anchor.event, 0), queue);
    SLANG_RHI_DEFERRED({ destroyTimestampAnchor(anchor); });

    SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuEventRecord(anchor.event, queue->m_stream), queue);

    slot = anchor;
    anchor.event = nullptr;
    queue->m_currentAnchorGeneration = generation;
    queue->m_timestampAnchorTimeNs = anchorTimeNs;
    return SLANG_OK;
}

static Result maybeRollTimestampAnchor(CommandQueueImpl* queue)
{
    const uint64_t now = getTimestampAnchorTimeNs();
    const uint64_t ageNs = now - queue->m_timestampAnchorTimeNs;
    if (ageNs < kCudaTimestampAnchorMaxAgeNs)
    {
        return SLANG_OK;
    }

    return recordTimestampAnchor(queue, queue->m_currentAnchorGeneration + 1);
}

static Result getTimestampAnchorGeneration(CommandQueueImpl* queue, uint64_t* outGeneration)
{
    SLANG_RETURN_ON_FAIL(maybeRollTimestampAnchor(queue));
    if (!findTimestampAnchor(queue, queue->m_currentAnchorGeneration))
    {
        return SLANG_FAIL;
    }
    *outGeneration = queue->m_currentAnchorGeneration;
    return SLANG_OK;
}

static Result resolveTimestampAnchor(CommandQueueImpl* queue, uint64_t generation)
{
    TimestampAnchor* anchor = findTimestampAnchor(queue, generation);
    if (!anchor)
    {
        return SLANG_FAIL;
    }

    if (anchor->resolved)
    {
        return SLANG_OK;
    }
    if (generation == 0)
    {
        anchor->offsetUs = 0;
        anchor->resolved = true;
        return SLANG_OK;
    }

    SLANG_RETURN_ON_FAIL(resolveTimestampAnchor(queue, generation - 1));

    TimestampAnchor* previous = findTimestampAnchor(queue, generation - 1);
    if (!previous)
    {
        return SLANG_FAIL;
    }
    SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuEventSynchronize(previous->event), queue);
    SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuEventSynchronize(anchor->event), queue);

    float elapsedMs = 0.0f;
    SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuEventElapsedTime(&elapsedMs, previous->event, anchor->event), queue);

    anchor->offsetUs = previous->offsetUs + cudaEventMillisecondsToMicroseconds(elapsedMs);
    anchor->resolved = true;
    return SLANG_OK;
}

static Result resolveTimestampEvent(
    CommandQueueImpl* queue,
    CUevent event,
    uint64_t anchorGeneration,
    uint64_t* outTimestampUs
)
{
    if (anchorGeneration == kInvalidTimestampAnchorGeneration)
    {
        return SLANG_FAIL;
    }

    SLANG_RETURN_ON_FAIL(resolveTimestampAnchor(queue, anchorGeneration));
    TimestampAnchor* anchor = findTimestampAnchor(queue, anchorGeneration);
    if (!anchor)
    {
        return SLANG_FAIL;
    }

    float elapsedMs = 0.0f;
    SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuEventElapsedTime(&elapsedMs, anchor->event, event), queue);
    *outTimestampUs = anchor->offsetUs + cudaEventMillisecondsToMicroseconds(elapsedMs);
    return SLANG_OK;
}


class CommandExecutor
{
public:
    DeviceImpl* m_device;
    CUstream m_stream;
    uint64_t m_timestampAnchorGeneration;

    bool m_computePassActive = false;
    bool m_computeStateValid = false;
    RefPtr<ComputePipelineImpl> m_computePipeline;

    bool m_rayTracingPassActive = false;
    bool m_rayTracingStateValid = false;
    RefPtr<RayTracingPipelineImpl> m_rayTracingPipeline;
    RefPtr<ShaderTableImpl> m_shaderTable;
    optix::ShaderBindingTable* m_shaderBindingTable = nullptr;

    BindingDataImpl* m_bindingData = nullptr;

    CommandExecutor(DeviceImpl* device, CUstream stream, uint64_t timestampAnchorGeneration)
        : m_device(device)
        , m_stream(stream)
        , m_timestampAnchorGeneration(timestampAnchorGeneration)
    {
    }

    Result execute(CommandBufferImpl* commandBuffer);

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
};

Result CommandExecutor::execute(CommandBufferImpl* commandBuffer)
{
#define NOT_IMPLEMENTED(cmd)                                                                                           \
    m_device->handleMessage(DebugMessageType::Warning, DebugMessageSource::Layer, cmd " command not implemented");

    // Upload constant buffer data
    commandBuffer->m_constantBufferPool.upload(m_stream);

    const CommandList& commandList = commandBuffer->m_commandList;
    auto command = commandList.getCommands();
    while (command)
    {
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

    return SLANG_OK;
}

#define NOT_SUPPORTED(interface, method) m_device->printWarning(#interface "::" #method " is not supported!")

void CommandExecutor::cmdCopyBuffer(const commands::CopyBuffer& cmd)
{
    BufferImpl* dst = checked_cast<BufferImpl*>(cmd.dst);
    BufferImpl* src = checked_cast<BufferImpl*>(cmd.src);
    SLANG_CUDA_ASSERT_ON_FAIL(cuMemcpy(
        (CUdeviceptr)((uint8_t*)dst->m_cudaMemory + cmd.dstOffset),
        (CUdeviceptr)((uint8_t*)src->m_cudaMemory + cmd.srcOffset),
        cmd.size
    ));
}

void CommandExecutor::cmdCopyTexture(const commands::CopyTexture& cmd)
{
    TextureImpl* dst = checked_cast<TextureImpl*>(cmd.dst);
    TextureImpl* src = checked_cast<TextureImpl*>(cmd.src);

    SubresourceRange dstSubresource = cmd.dstSubresource;
    const Offset3D& dstOffset = cmd.dstOffset;
    SubresourceRange srcSubresource = cmd.srcSubresource;
    const Offset3D& srcOffset = cmd.srcOffset;
    const Extent3D& extent = cmd.extent;

    // Fix up sub resource ranges if they are 0 (meaning use entire range)
    if (dstSubresource.layerCount == 0)
        dstSubresource.layerCount = dst->m_desc.getLayerCount();
    if (dstSubresource.mipCount == 0)
        dstSubresource.mipCount = dst->m_desc.mipCount;
    if (srcSubresource.layerCount == 0)
        srcSubresource.layerCount = src->m_desc.getLayerCount();
    if (srcSubresource.mipCount == 0)
        srcSubresource.mipCount = src->m_desc.mipCount;

    const FormatInfo& formatInfo = getFormatInfo(src->m_desc.format);
    Extent3D srcTextureSize = src->m_desc.size;

    // Copy each layer and mip level
    for (uint32_t layerOffset = 0; layerOffset < srcSubresource.layerCount; layerOffset++)
    {
        uint32_t srcLayer = srcSubresource.layer + layerOffset;
        uint32_t dstLayer = dstSubresource.layer + layerOffset;

        for (uint32_t mipOffset = 0; mipOffset < srcSubresource.mipCount; mipOffset++)
        {
            uint32_t srcMip = srcSubresource.mip + mipOffset;
            uint32_t dstMip = dstSubresource.mip + mipOffset;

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

            CUarray srcArray = src->m_cudaArray;
            CUarray dstArray = dst->m_cudaArray;

            // Get the appropriate mip level if using mipmapped arrays
            if (src->m_cudaMipMappedArray)
            {
                SLANG_CUDA_ASSERT_ON_FAIL(cuMipmappedArrayGetLevel(&srcArray, src->m_cudaMipMappedArray, srcMip));
            }
            if (dst->m_cudaMipMappedArray)
            {
                SLANG_CUDA_ASSERT_ON_FAIL(cuMipmappedArrayGetLevel(&dstArray, dst->m_cudaMipMappedArray, dstMip));
            }

            CUDA_MEMCPY3D copyParam = {};
            copyParam.srcMemoryType = CU_MEMORYTYPE_ARRAY;
            copyParam.srcArray = srcArray;
            copyParam.srcXInBytes = widthInBlocks(formatInfo, srcOffset.x) * formatInfo.blockSizeInBytes;
            copyParam.srcY = heightInBlocks(formatInfo, srcOffset.y);
            copyParam.srcZ = srcOffset.z + srcLayer;

            copyParam.dstMemoryType = CU_MEMORYTYPE_ARRAY;
            copyParam.dstArray = dstArray;
            copyParam.dstXInBytes = widthInBlocks(formatInfo, dstOffset.x) * formatInfo.blockSizeInBytes;
            copyParam.dstY = heightInBlocks(formatInfo, dstOffset.y);
            copyParam.dstZ = dstOffset.z + dstLayer;

            copyParam.WidthInBytes = widthInBlocks(formatInfo, adjustedExtent.width) * formatInfo.blockSizeInBytes;
            copyParam.Height = heightInBlocks(formatInfo, adjustedExtent.height);
            copyParam.Depth = adjustedExtent.depth;

            SLANG_CUDA_ASSERT_ON_FAIL(cuMemcpy3D(&copyParam));
        }
    }
}

void CommandExecutor::cmdCopyTextureToBuffer(const commands::CopyTextureToBuffer& cmd)
{
    BufferImpl* dst = checked_cast<BufferImpl*>(cmd.dst);
    TextureImpl* src = checked_cast<TextureImpl*>(cmd.src);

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

    CUarray srcArray = src->m_cudaArray;

    // Get the appropriate mip level if using mipmapped arrays
    if (src->m_cudaMipMappedArray)
    {
        SLANG_CUDA_ASSERT_ON_FAIL(cuMipmappedArrayGetLevel(&srcArray, src->m_cudaMipMappedArray, srcMip));
    }

    CUDA_MEMCPY3D copyParam = {};
    copyParam.srcMemoryType = CU_MEMORYTYPE_ARRAY;
    copyParam.srcArray = srcArray;
    copyParam.srcXInBytes = widthInBlocks(formatInfo, srcOffset.x) * formatInfo.blockSizeInBytes;
    copyParam.srcY = heightInBlocks(formatInfo, srcOffset.y);
    copyParam.srcZ = z;

    copyParam.dstMemoryType = CU_MEMORYTYPE_DEVICE;
    copyParam.dstDevice = (CUdeviceptr)((uint8_t*)dst->m_cudaMemory + dstOffset);
    copyParam.dstPitch = dstRowPitch;

    copyParam.WidthInBytes = widthInBlocks(formatInfo, adjustedExtent.width) * formatInfo.blockSizeInBytes;
    copyParam.Height = heightInBlocks(formatInfo, adjustedExtent.height);
    copyParam.Depth = adjustedExtent.depth;

    SLANG_CUDA_ASSERT_ON_FAIL(cuMemcpy3D(&copyParam));
}

void CommandExecutor::cmdClearBuffer(const commands::ClearBuffer& cmd)
{
    BufferImpl* buffer = checked_cast<BufferImpl*>(cmd.buffer);
    SLANG_CUDA_ASSERT_ON_FAIL(cuMemsetD32((CUdeviceptr)buffer->m_cudaMemory + cmd.range.offset, 0, cmd.range.size / 4));
}

void CommandExecutor::cmdClearTextureFloat(const commands::ClearTextureFloat& cmd)
{
    m_device->m_clearEngine
        .clearTextureFloat(m_stream, checked_cast<TextureImpl*>(cmd.texture), cmd.subresourceRange, cmd.clearValue);
}

void CommandExecutor::cmdClearTextureUint(const commands::ClearTextureUint& cmd)
{
    m_device->m_clearEngine
        .clearTextureUint(m_stream, checked_cast<TextureImpl*>(cmd.texture), cmd.subresourceRange, cmd.clearValue);
}

void CommandExecutor::cmdClearTextureDepthStencil(const commands::ClearTextureDepthStencil& cmd)
{
    SLANG_UNUSED(cmd);
    NOT_SUPPORTED(ICommandEncoder, clearTextureDepthStencil);
}

void CommandExecutor::cmdUploadTextureData(const commands::UploadTextureData& cmd)
{
    auto dst = checked_cast<TextureImpl*>(cmd.dst);
    SubresourceRange subresourceRange = cmd.subresourceRange;

    SubresourceLayout* srLayout = cmd.layouts;
    Offset bufferOffset = cmd.srcOffset;
    auto buffer = checked_cast<BufferImpl*>(cmd.srcBuffer);

    const FormatInfo& formatInfo = getFormatInfo(dst->m_desc.format);

    for (uint32_t layerOffset = 0; layerOffset < subresourceRange.layerCount; layerOffset++)
    {
        uint32_t layer = subresourceRange.layer + layerOffset;
        for (uint32_t mipOffset = 0; mipOffset < subresourceRange.mipCount; mipOffset++)
        {
            uint32_t mip = subresourceRange.mip + mipOffset;

            CUarray dstArray = dst->m_cudaArray;
            if (dst->m_cudaMipMappedArray)
            {
                SLANG_CUDA_ASSERT_ON_FAIL(cuMipmappedArrayGetLevel(&dstArray, dst->m_cudaMipMappedArray, mip));
            }

            CUDA_MEMCPY3D copyParam = {};
            copyParam.dstMemoryType = CU_MEMORYTYPE_ARRAY;
            copyParam.dstArray = dstArray;
            copyParam.dstXInBytes = widthInBlocks(formatInfo, cmd.offset.x) * formatInfo.blockSizeInBytes;
            copyParam.dstY = heightInBlocks(formatInfo, cmd.offset.y);
            copyParam.dstZ = cmd.offset.z + layer;
            copyParam.srcMemoryType = CU_MEMORYTYPE_DEVICE;
            copyParam.srcDevice = (CUdeviceptr)((uint8_t*)buffer->m_cudaMemory + bufferOffset);
            copyParam.srcPitch = srLayout->rowPitch;
            copyParam.WidthInBytes = widthInBlocks(formatInfo, srLayout->size.width) * formatInfo.blockSizeInBytes;
            copyParam.Height = heightInBlocks(formatInfo, srLayout->size.height);
            copyParam.Depth = srLayout->size.depth;
            // The staging buffer is retained by the command buffer until it completes,
            // so the copy can be issued asynchronously on the queue's stream.
            SLANG_CUDA_ASSERT_ON_FAIL(cuMemcpy3DAsync(&copyParam, m_stream));

            bufferOffset += srLayout->sizeInBytes;
            srLayout++;
        }
    }
}

void CommandExecutor::cmdResolveQuery(const commands::ResolveQuery& cmd)
{
    if (cmd.queryPool->getDesc().type == QueryType::AccelerationStructureCompactedSize)
    {
        auto pool = checked_cast<PlainBufferProxyQueryPoolImpl*>(cmd.queryPool);
        SLANG_CUDA_ASSERT_ON_FAIL(cuMemcpyDtoDAsync(
            cmd.buffer->getDeviceAddress() + cmd.offset,
            pool->m_buffer + size_t(cmd.index) * sizeof(uint64_t),
            size_t(cmd.count) * sizeof(uint64_t),
            m_stream
        ));
        return;
    }
    NOT_SUPPORTED(ICommandEncoder, resolveQuery);
}

void CommandExecutor::cmdBeginRenderPass(const commands::BeginRenderPass& cmd)
{
    SLANG_UNUSED(cmd);
    NOT_SUPPORTED(ICommandEncoder, beginRenderPass);
}

void CommandExecutor::cmdEndRenderPass(const commands::EndRenderPass& cmd)
{
    SLANG_UNUSED(cmd);
}

void CommandExecutor::cmdSetRenderState(const commands::SetRenderState& cmd)
{
    SLANG_UNUSED(cmd);
}

void CommandExecutor::cmdDraw(const commands::Draw& cmd)
{
    SLANG_UNUSED(cmd);
    NOT_SUPPORTED(IRenderPassEncoder, draw);
}

void CommandExecutor::cmdDrawIndexed(const commands::DrawIndexed& cmd)
{
    SLANG_UNUSED(cmd);
    NOT_SUPPORTED(IRenderPassEncoder, drawIndexed);
}

void CommandExecutor::cmdDrawIndirect(const commands::DrawIndirect& cmd)
{
    SLANG_UNUSED(cmd);
    NOT_SUPPORTED(IRenderPassEncoder, drawIndirect);
}

void CommandExecutor::cmdDrawIndexedIndirect(const commands::DrawIndexedIndirect& cmd)
{
    SLANG_UNUSED(cmd);
    NOT_SUPPORTED(IRenderPassEncoder, drawIndexedIndirect);
}

void CommandExecutor::cmdDrawMeshTasks(const commands::DrawMeshTasks& cmd)
{
    SLANG_UNUSED(cmd);
    NOT_SUPPORTED(IRenderPassEncoder, drawMeshTasks);
}

void CommandExecutor::cmdBeginComputePass(const commands::BeginComputePass& cmd)
{
    m_computePassActive = true;
}

void CommandExecutor::cmdEndComputePass(const commands::EndComputePass& cmd)
{
    m_computePassActive = false;
}

void CommandExecutor::cmdSetComputeState(const commands::SetComputeState& cmd)
{
    if (!m_computePassActive)
        return;

    m_computePipeline = checked_cast<ComputePipelineImpl*>(cmd.pipeline);
    m_bindingData = static_cast<BindingDataImpl*>(cmd.bindingData);
    m_computeStateValid = m_computePipeline && m_bindingData;
}

void CommandExecutor::cmdDispatchCompute(const commands::DispatchCompute& cmd)
{
    if (!m_computeStateValid)
        return;

    ComputePipelineImpl* computePipeline = m_computePipeline;
    BindingDataImpl* bindingData = m_bindingData;

    SLANG_RHI_ASSERT(computePipeline->m_entryPointIndex < bindingData->entryPointCount);
    const auto& entryPointData = bindingData->entryPoints[computePipeline->m_entryPointIndex];

    // Copy global parameter data to the `SLANG_globalParams` symbol.
    if (computePipeline->m_globalParams)
    {
        // TODO: Slang sometimes computes the size of the global parameters layout incorrectly.
        // Instead of the assert, we currently warn about this mismatch once.
        // SLANG_RHI_ASSERT(computePipeline->m_globalParamsSize == bindingData->globalParamsSize);
        if (computePipeline->m_globalParamsSize != bindingData->globalParamsSize &&
            !computePipeline->m_warnedAboutGlobalParamsSizeMismatch)
        {
            m_device->printWarning(
                "Warning: Incorrect global parameter size (expected %llu, got %llu) for pipeline %s",
                computePipeline->m_globalParamsSize,
                bindingData->globalParamsSize,
                computePipeline->m_entryPointName.c_str()
            );
            computePipeline->m_warnedAboutGlobalParamsSizeMismatch = true;
        }
        SLANG_CUDA_ASSERT_ON_FAIL(cuMemcpyAsync(
            computePipeline->m_globalParams,
            bindingData->globalParams,
            min(bindingData->globalParamsSize, computePipeline->m_globalParamsSize),
            m_stream
        ));
    }

    // The argument data for the entry-point parameters are already
    // stored in host memory, as expected by cuLaunchKernel.
    void* extraOptions[] = {
        CU_LAUNCH_PARAM_BUFFER_POINTER,
        (void*)entryPointData.data,
        CU_LAUNCH_PARAM_BUFFER_SIZE,
        (void*)&entryPointData.size,
        CU_LAUNCH_PARAM_END,
    };

    // Once we have all the necessary data extracted and/or set up, we can launch the kernel.
    SLANG_CUDA_ASSERT_ON_FAIL(cuLaunchKernel(
        computePipeline->m_function,
        cmd.x,
        cmd.y,
        cmd.z,
        computePipeline->m_threadGroupSize[0],
        computePipeline->m_threadGroupSize[1],
        computePipeline->m_threadGroupSize[2],
        0,
        m_stream,
        nullptr,
        extraOptions
    ));
}

void CommandExecutor::cmdDispatchComputeIndirect(const commands::DispatchComputeIndirect& cmd)
{
    if (!m_computeStateValid)
        return;

    // Emulate indirect dispatch by reading the dispatch arguments from the buffer on the host.
    // This requires a GPU->CPU synchronization and stalls the GPU pipeline, but CUDA does not provide
    // a way to perform indirect dispatches natively.
    // In the future, we might consider using CUDA dynamic parallelism to launch a helper kernel
    // that performs the actual dispatch, but that would require more setup and complexity.
    BufferImpl* argBuffer = checked_cast<BufferImpl*>(cmd.argBuffer.buffer);
    CUdeviceptr srcPtr = (CUdeviceptr)argBuffer->m_cudaMemory + cmd.argBuffer.offset;

    IndirectDispatchArguments args;
    SLANG_CUDA_ASSERT_ON_FAIL(cuMemcpyDtoH(&args, srcPtr, sizeof(IndirectDispatchArguments)));

    // Skip dispatch if any dimension is zero (CUDA doesn't allow zero-sized dispatches).
    if (args.threadGroupCountX == 0 || args.threadGroupCountY == 0 || args.threadGroupCountZ == 0)
        return;

    // Dispatch with the retrieved arguments.
    commands::DispatchCompute dispatchCmd;
    dispatchCmd.x = args.threadGroupCountX;
    dispatchCmd.y = args.threadGroupCountY;
    dispatchCmd.z = args.threadGroupCountZ;
    cmdDispatchCompute(dispatchCmd);
}

void CommandExecutor::cmdBeginRayTracingPass(const commands::BeginRayTracingPass& cmd)
{
    SLANG_UNUSED(cmd);
    m_rayTracingPassActive = true;
}

void CommandExecutor::cmdEndRayTracingPass(const commands::EndRayTracingPass& cmd)
{
    SLANG_UNUSED(cmd);
    m_rayTracingPassActive = false;
}

void CommandExecutor::cmdSetRayTracingState(const commands::SetRayTracingState& cmd)
{
    if (!m_rayTracingPassActive)
        return;

    m_rayTracingPipeline = checked_cast<RayTracingPipelineImpl*>(cmd.pipeline);
    m_bindingData = static_cast<BindingDataImpl*>(cmd.bindingData);
    m_shaderTable = checked_cast<ShaderTableImpl*>(cmd.shaderTable);
    m_shaderBindingTable = m_shaderTable ? m_shaderTable->getShaderBindingTable(m_rayTracingPipeline) : nullptr;
    m_rayTracingStateValid = m_rayTracingPipeline && m_bindingData && m_shaderTable;
}

void CommandExecutor::cmdDispatchRays(const commands::DispatchRays& cmd)
{
    if (!m_rayTracingStateValid)
        return;

    if (!m_device->m_ctx.optixContext)
        return;

    BindingDataImpl* bindingData = m_bindingData;
    m_device->m_ctx.optixContext->dispatchRays(
        m_stream,
        m_rayTracingPipeline->m_optixPipeline,
        bindingData,
        m_shaderBindingTable,
        cmd.rayGenShaderIndex,
        cmd.width,
        cmd.height,
        cmd.depth
    );
}

void CommandExecutor::cmdBuildAccelerationStructure(const commands::BuildAccelerationStructure& cmd)
{
    if (!m_device->m_ctx.optixContext)
        return;

    m_device->m_ctx.optixContext->buildAccelerationStructure(
        m_stream,
        cmd.desc,
        checked_cast<AccelerationStructureImpl*>(cmd.dst),
        checked_cast<AccelerationStructureImpl*>(cmd.src),
        cmd.scratchBuffer,
        cmd.propertyQueryCount,
        cmd.queryDescs
    );
}

void CommandExecutor::cmdBuildMicromap(const commands::BuildMicromap& cmd)
{
    if (!m_device->m_ctx.optixContext)
        return;
    m_device->m_ctx.optixContext
        ->buildMicromap(m_stream, cmd.desc, checked_cast<MicromapImpl*>(cmd.dst), cmd.scratchBuffer);
}

void CommandExecutor::cmdCopyAccelerationStructure(const commands::CopyAccelerationStructure& cmd)
{
    if (!m_device->m_ctx.optixContext)
        return;

    m_device->m_ctx.optixContext->copyAccelerationStructure(
        m_stream,
        checked_cast<AccelerationStructureImpl*>(cmd.dst),
        checked_cast<AccelerationStructureImpl*>(cmd.src),
        cmd.mode
    );
}

void CommandExecutor::cmdQueryAccelerationStructureProperties(const commands::QueryAccelerationStructureProperties& cmd)
{
    if (m_device->m_ctx.optixContext)
        m_device->m_ctx.optixContext->queryAccelerationStructureProperties(
            m_stream,
            cmd.accelerationStructureCount,
            cmd.accelerationStructures,
            cmd.queryCount,
            cmd.queryDescs
        );
}

void CommandExecutor::cmdExecuteClusterOperation(const commands::ExecuteClusterOperation& cmd)
{
    if (!m_device->m_ctx.optixContext)
        return;

    m_device->m_ctx.optixContext->executeClusterOperation(m_stream, cmd.desc);
}

void CommandExecutor::cmdConvertCooperativeVectorMatrix(const commands::ConvertCooperativeVectorMatrix& cmd)
{
    if (!m_device->m_ctx.optixContext)
        return;

    m_device->m_ctx.optixContext->convertCooperativeVectorMatrix(
        m_stream,
        cmd.dstBuffer->getDeviceAddress(),
        cmd.dstDescs,
        cmd.srcBuffer->getDeviceAddress(),
        cmd.srcDescs,
        cmd.matrixCount
    );
}

void CommandExecutor::cmdSetBufferState(const commands::SetBufferState& cmd)
{
    SLANG_UNUSED(cmd);
}

void CommandExecutor::cmdSetTextureState(const commands::SetTextureState& cmd)
{
    SLANG_UNUSED(cmd);
}

void CommandExecutor::cmdInitializeTexture(const commands::InitializeTexture& cmd)
{
    SLANG_UNUSED(cmd);
}

void CommandExecutor::cmdGlobalBarrier(const commands::GlobalBarrier& cmd)
{
    SLANG_UNUSED(cmd);
}

void CommandExecutor::cmdAliasResources(const commands::AliasResources& cmd)
{
    SLANG_UNUSED(cmd);
}

void CommandExecutor::cmdPushDebugGroup(const commands::PushDebugGroup& cmd)
{
    SLANG_UNUSED(cmd);
}

void CommandExecutor::cmdPopDebugGroup(const commands::PopDebugGroup& cmd)
{
    SLANG_UNUSED(cmd);
}

void CommandExecutor::cmdInsertDebugMarker(const commands::InsertDebugMarker& cmd)
{
    SLANG_UNUSED(cmd);
}

void CommandExecutor::cmdWriteTimestamp(const commands::WriteTimestamp& cmd)
{
    SLANG_RHI_ASSERT(m_timestampAnchorGeneration != kInvalidTimestampAnchorGeneration);
    auto queryPool = checked_cast<QueryPoolImpl*>(cmd.queryPool);
    QueryPoolImpl::Query& query = queryPool->m_queries[cmd.queryIndex];
    query.anchorGeneration = m_timestampAnchorGeneration;
    query.resultData = 0;
    SLANG_CUDA_ASSERT_ON_FAIL(cuEventRecord(query.event, m_stream));
}

void CommandExecutor::cmdExecuteCallback(const commands::ExecuteCallback& cmd)
{
    NativeHandle nativeHandle{
        NativeHandleType::CUstream,
        reinterpret_cast<uint64_t>(m_stream),
    };
    invokeExecuteCallback(cmd, nativeHandle);

    m_computeStateValid = false;
    m_rayTracingStateValid = false;
    m_bindingData = nullptr;
}

// CommandQueueImpl

CommandQueueImpl::CommandQueueImpl(Device* device, QueueType type)
    : CommandQueue(device, type)
{
}

CommandQueueImpl::~CommandQueueImpl() {}

Result CommandQueueImpl::init()
{
    // On CUDA, treat the graphics stream as the default stream, identified
    // by a NULL ptr. When we support async compute queues on D3D/Vulkan,
    // they will be equivalent to secondary, non-default streams in CUDA.
    if (m_type == QueueType::Graphics)
    {
        m_stream = nullptr;
    }
    else
    {
        SLANG_RETURN_ON_FAIL(cuStreamCreate(&m_stream, 0));
    }

    SLANG_RETURN_ON_FAIL(recordTimestampAnchor(this, 0));
    TimestampAnchor* initialAnchor = findTimestampAnchor(this, 0);
    if (!initialAnchor)
    {
        return SLANG_FAIL;
    }
    initialAnchor->offsetUs = 0;
    initialAnchor->resolved = true;

    return SLANG_OK;
}

void CommandQueueImpl::waitAndReleaseCommandBuffers()
{
    SLANG_CUDA_CTX_SCOPE(getDevice<DeviceImpl>());

    // Block on and destroy all events (multi-stream case)
    // We must destroy events explicitly - cuEventDestroy does NOT happen automatically
    // when the context is destroyed, and leaking handles can exhaust per-process limits.
    for (const auto& ev : m_submitEvents)
    {
        SLANG_CUDA_ASSERT_ON_FAIL(cuEventSynchronize(ev.event));
        SLANG_CUDA_ASSERT_ON_FAIL(cuEventDestroy(ev.event));
    }
    m_submitEvents.clear();
    for (CUevent event : m_eventPool)
    {
        SLANG_CUDA_ASSERT_ON_FAIL(cuEventDestroy(event));
    }
    m_eventPool.clear();

    // Always synchronize the CUDA context before destruction.
    // This is critical for single-stream workloads using the default stream (m_stream == nullptr)
    // where lazy events optimization means m_submitEvents is empty.
    // Without this, heap destruction could call cuMemFree while GPU is still using memory!
    SLANG_CUDA_ASSERT_ON_FAIL(cuCtxSynchronize());
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        advanceFinishedSubmissionID(m_lastFinishedID, m_lastSubmittedID);
    }

    // Retire finished command buffers, which should be all of them now
    SLANG_RHI_ASSERT(retireCommandBuffers() == SLANG_OK);
    SLANG_RHI_ASSERT(m_commandBuffersInFlight.empty());

    // Release command-owned allocations before the device releases its staging heaps.
    m_commandBuffersInFlight.clear();
    m_commandBuffersPool.clear();
}

void CommandQueueImpl::shutdown()
{
    SLANG_CUDA_CTX_SCOPE(getDevice<DeviceImpl>());
    SLANG_RHI_ASSERT(m_commandBuffersInFlight.empty() && m_commandBuffersPool.empty());

    for (TimestampAnchor& anchor : m_timestampAnchors)
    {
        destroyTimestampAnchor(anchor);
    }

    // Execute remaining deferred deletes.
    executeDeferredDeletes();
    SLANG_RHI_ASSERT(m_deferredDeleteQueue.empty());

    // Destroy non-default streams (default stream uses nullptr, nothing to destroy)
    if (m_stream)
    {
        SLANG_CUDA_ASSERT_ON_FAIL(cuStreamDestroy(m_stream));
    }
}

Result CommandQueueImpl::createCommandBuffer(CommandBufferImpl** outCommandBuffer)
{
    RefPtr<CommandBufferImpl> commandBuffer = new CommandBufferImpl(m_device);
    returnRefPtr(outCommandBuffer, commandBuffer);
    return SLANG_OK;
}

Result CommandQueueImpl::getOrCreateCommandBuffer(CommandBufferImpl** outCommandBuffer)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    RefPtr<CommandBufferImpl> commandBuffer;
    if (m_commandBuffersPool.empty())
    {
        // Pool exhausted - try lazy retirement to reclaim completed buffers
        // Use locked version since we already hold m_mutex
        SLANG_RETURN_ON_FAIL(retireCommandBuffersLocked());

        // If retirement freed up buffers, use them instead of allocating new
        if (!m_commandBuffersPool.empty())
        {
            commandBuffer = m_commandBuffersPool.front();
            m_commandBuffersPool.pop_front();
        }
        else
        {
            // Still empty after retirement - must create new
            SLANG_RETURN_ON_FAIL(createCommandBuffer(commandBuffer.writeRef()));
        }
    }
    else
    {
        commandBuffer = m_commandBuffersPool.front();
        m_commandBuffersPool.pop_front();
    }
    returnRefPtr(outCommandBuffer, commandBuffer);
    return SLANG_OK;
}

void CommandQueueImpl::retireCommandBuffer(CommandBufferImpl* commandBuffer)
{
    commandBuffer->reset();
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_commandBuffersPool.push_back(commandBuffer);
    }
}

Result CommandQueueImpl::retireCommandBuffers()
{
    // Public API - acquires lock, then calls locked version
    std::lock_guard<std::mutex> lock(m_mutex);
    return retireCommandBuffersLocked();
}

Result CommandQueueImpl::retireCommandBuffersLocked()
{
    // NOTE: Caller must hold m_mutex!
    //
    // Retirement queries the queue's stream and its events, and frees memory. If any stream
    // is capturing (even if not the default stream), these functions fail. Relaxed capture
    // mode still allows them to be called.
    RelaxedStreamCaptureScope relaxedCaptureScope;

    // Use event-based tracking if events exist, otherwise use cuStreamQuery (non-blocking).
    // Single-stream workloads skip event creation entirely for better performance.
    SLANG_RETURN_ON_FAIL(updateLastFinishedID());

    // Retire command buffers that have passed the submission ID
    while (!m_commandBuffersInFlight.empty())
    {
        auto current = m_commandBuffersInFlight.begin();
        CommandBufferImpl* commandBuffer = current->get();
        if (commandBuffer->m_submissionID > m_lastFinishedID)
            break;

        SLANG_RETURN_ON_FAIL(resolveTimestampQueries(commandBuffer));
        commandBuffer->reset();
        m_commandBuffersPool.splice(m_commandBuffersPool.end(), m_commandBuffersInFlight, current);
    }

    // Delete deferred resources that are no longer in use by the GPU.
    executeDeferredDeletes();

    // Flush device heaps to process any pending frees
    // Note: With same-stream immediate reuse, most allocations are retired immediately
    // and never enter the pending list. This flush now only processes the rare
    // cross-stream allocations that were deferred. Much cheaper than before!
    SLANG_RETURN_ON_FAIL(getDevice<DeviceImpl>()->flushHeaps());

    return SLANG_OK;
}

Result CommandQueueImpl::resolveTimestampQueries(CommandBufferImpl* commandBuffer)
{
    for (const auto& queryWrite : commandBuffer->m_commandList.getQueryWrites())
    {
        if (!queryWrite.queryPool || queryWrite.queryPool->getDesc().type != QueryType::Timestamp)
        {
            continue;
        }

        auto pool = checked_cast<QueryPoolImpl*>(queryWrite.queryPool);
        for (uint32_t i = 0; i < queryWrite.count; ++i)
        {
            uint32_t queryIndex = queryWrite.index + i;
            QueryPool::QueryRangeInfo queryInfo = pool->getQueryRangeInfo(queryIndex, 1);
            if (queryInfo.state != QueryResultState::Pending || queryInfo.submissionID != commandBuffer->m_submissionID)
            {
                continue;
            }

            QueryPoolImpl::Query& query = pool->m_queries[queryIndex];
            SLANG_RETURN_ON_FAIL(resolveTimestampEvent(this, query.event, query.anchorGeneration, &query.resultData));
        }

        pool->markQueryRangeResolved(queryWrite.index, queryWrite.count, commandBuffer->m_submissionID);
    }

    return SLANG_OK;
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

Result CommandQueueImpl::createCommandEncoder(const CommandEncoderDesc& desc, ICommandEncoder** outEncoder)
{
    RefPtr<CommandEncoderImpl> encoder = new CommandEncoderImpl(m_device, this, desc);
    SLANG_RETURN_ON_FAIL(encoder->init());
    returnComPtr(outEncoder, encoder);
    return SLANG_OK;
}

Result CommandQueueImpl::getTimestampCalibration(TimestampCalibration* outCalibration)
{
    if (!outCalibration)
    {
        return SLANG_E_INVALID_ARG;
    }

    uint64_t anchorGeneration = kInvalidTimestampAnchorGeneration;
    SLANG_RETURN_ON_FAIL(getTimestampAnchorGeneration(this, &anchorGeneration));

    CUevent event = nullptr;
    SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuEventCreate(&event, 0), this);
    SLANG_RHI_DEFERRED({ SLANG_CUDA_ASSERT_ON_FAIL(cuEventDestroy(event)); });

    uint64_t before = 0;
    uint64_t after = 0;
    uint64_t gpuTimestampUs = 0;

    before = getCpuTimestamp();
    SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuEventRecord(event, m_stream), this);
    SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuEventSynchronize(event), this);
    after = getCpuTimestamp();
    SLANG_RETURN_ON_FAIL(resolveTimestampEvent(this, event, anchorGeneration, &gpuTimestampUs));

    const uint64_t cpuFrequency = getCpuTimestampFrequency();
    const uint64_t cpuDelta = after - before;

    outCalibration->cpuDomain = getCpuTimestampDomain();
    outCalibration->cpuTimestamp = before + cpuDelta / 2;
    outCalibration->cpuFrequency = cpuFrequency;
    outCalibration->gpuTimestamp = gpuTimestampUs;
    outCalibration->gpuFrequency = getDevice<DeviceImpl>()->getInfo().timestampFrequency;
    outCalibration->maxDeviationNs = ticksToNanoseconds(cpuDelta, cpuFrequency) / 2 + 1;

    return SLANG_OK;
}

Result CommandQueueImpl::recordSubmitEvent(CUstream stream, uint64_t submitID)
{
    // NOTE: Caller must hold m_mutex!
    SubmitEvent ev;
    ev.submitID = submitID;
    if (!m_eventPool.empty())
    {
        ev.event = m_eventPool.back();
        m_eventPool.pop_back();
    }
    else
    {
        SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuEventCreate(&ev.event, CU_EVENT_DISABLE_TIMING), this);
    }
    CUresult result = cuEventRecord(ev.event, stream);
    if (result != CUDA_SUCCESS)
    {
        m_eventPool.push_back(ev.event);
        SLANG_CUDA_RETURN_ON_FAIL_REPORT(result, this);
    }
    m_submitEvents.push_back(ev);
    m_submitsSinceEvent = 0;
    return SLANG_OK;
}

Result CommandQueueImpl::updateLastFinishedID()
{
    // NOTE: Caller must hold m_mutex!

    // Iterate the submit events to update the last finished ID
    auto submitIt = m_submitEvents.begin();
    while (submitIt != m_submitEvents.end())
    {
        CUresult result = cuEventQuery(submitIt->event);
        if (result == CUDA_SUCCESS)
        {
            // Event is complete, return it to the pool for reuse.
            m_eventPool.push_back(submitIt->event);
            advanceFinishedSubmissionID(m_lastFinishedID, submitIt->submitID);

            // Remove the event from the list.
            submitIt = m_submitEvents.erase(submitIt);
        }
        else if (result == CUDA_ERROR_NOT_READY)
        {
            // Not ready means the event hasn't been triggered yet, so it's still in-flight.
            // Events on different streams can complete out of order. Completion is reported in order
            // of submission ID, so stop at the first event that is still in-flight.
            break;
        }
        else
        {
            SLANG_CUDA_RETURN_ON_FAIL_REPORT(result, this);
        }
    }

    // If no events are in-flight, all remaining submissions are on the queue's stream
    // (submissions to other streams always record an event). Use cuStreamQuery (non-blocking):
    // an idle stream means all submitted work is complete.
    if (m_submitEvents.empty() && m_lastFinishedID < m_lastSubmittedID)
    {
        CUresult result = cuStreamQuery(m_stream);
        if (result == CUDA_SUCCESS)
        {
            advanceFinishedSubmissionID(m_lastFinishedID, m_lastSubmittedID);
        }
        else if (result != CUDA_ERROR_NOT_READY)
        {
            // Unexpected error - assert in debug builds to catch bugs
            // Don't fail in release to avoid deadlocks during cleanup
            SLANG_RHI_ASSERT_FAILURE("Unexpected cuStreamQuery error");
        }
        // CUDA_ERROR_NOT_READY means work is still pending - that's fine, we're async
    }

    return SLANG_OK;
}

Result CommandQueueImpl::trackSubmission(uint64_t submitID)
{
    // NOTE: Caller must hold m_mutex!
    SLANG_RETURN_ON_FAIL(updateLastFinishedID());
    if (m_lastFinishedID >= submitID)
        return SLANG_OK;

    // Submissions on the queue's stream only record an event every kMaxSubmitsWithoutEvent submissions.
    // If no recorded event covers the submission, record one now. The stream executes in order, so the
    // new event covers all submissions made so far. This bounds the cost to one event per query of a
    // submission that is not yet covered.
    if (m_submitEvents.empty() || m_submitEvents.back().submitID < submitID)
    {
        SLANG_RETURN_ON_FAIL(recordSubmitEvent(m_stream, m_lastSubmittedID));
    }
    return SLANG_OK;
}


Result CommandQueueImpl::submit(const SubmitDesc& desc, uint64_t* outSubmissionId)
{
    // Lazy retirement: don't retire on every submit - only on pool exhaustion,
    // explicit sync, or memory pressure. Eliminates per-submit overhead.

    // Select either the queue's default stream or the stream
    // specified in the descriptor,and switch to it for the scope
    // of this submission.
    CUstream requestedStream = desc.cudaStream == kInvalidCUDAStream ? m_stream : (CUstream)desc.cudaStream;

    if (requestedStream != m_stream)
    {
        for (uint32_t i = 0; i < desc.commandBufferCount; i++)
        {
            CommandBufferImpl* commandBuffer = checked_cast<CommandBufferImpl*>(desc.commandBuffers[i]);
            if (commandBuffer->m_commandList.writesTimestamp())
            {
                getDevice<DeviceImpl>()->printError(
                    "CUDA timestamp queries are only supported on the queue's default stream."
                );
                return SLANG_E_NOT_AVAILABLE;
            }
        }
    }

    // Ask CUDA whether the stream is being captured into a graph. The legacy default stream (null)
    // cannot be captured.
    bool streamIsCapturing = false;
    if (requestedStream)
    {
        CUstreamCaptureStatus captureStatus = CU_STREAM_CAPTURE_STATUS_NONE;
        SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuStreamIsCapturing(requestedStream, &captureStatus), this);
        streamIsCapturing = captureStatus != CU_STREAM_CAPTURE_STATUS_NONE;
    }

    // Fences are not supported, use submission IDs to track completion.
    if (desc.waitFenceCount > 0 || desc.signalFenceCount > 0)
    {
        return SLANG_E_NOT_AVAILABLE;
    }

    // Submissions to the queue's stream do not record an event each. Before submitting to a different
    // stream, record an event for them, so that the event recorded for this submission (which can complete
    // before earlier work on the queue's stream) is not mistaken to cover them.
    if (!streamIsCapturing && requestedStream != m_stream && desc.commandBufferCount > 0)
    {
        // Another stream can be capturing, which fails calls on the queue's stream unless relaxed
        // capture mode is used.
        RelaxedStreamCaptureScope relaxedCaptureScope;
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_submitsSinceEvent > 0)
        {
            SLANG_RETURN_ON_FAIL(recordSubmitEvent(m_stream, m_lastSubmittedID));
        }
    }

    // The ID of this submission. Calls to submit() are externally synchronized, so the ID is known up front.
    // It is only published (in m_lastSubmittedID) after the work is enqueued, so any event recorded while
    // holding the lock covers all submissions with an ID up to the event's ID.
    const uint64_t submissionID = m_lastSubmittedID + 1;

    // Timestamps of all command buffers of the submission use the same anchor. The anchor is rolled before
    // anything is executed, as rolling can retire command buffers and wait for the queue.
    bool writesTimestamps = false;
    for (uint32_t i = 0; i < desc.commandBufferCount; i++)
    {
        writesTimestamps |= checked_cast<CommandBufferImpl*>(desc.commandBuffers[i])->m_commandList.writesTimestamp();
    }
    uint64_t submitAnchorGeneration = kInvalidTimestampAnchorGeneration;
    if (writesTimestamps)
    {
        SLANG_RETURN_ON_FAIL(getTimestampAnchorGeneration(this, &submitAnchorGeneration));
    }

    // Number of command buffers handed to CUDA.
    uint32_t executedCount = 0;

    // Publish the submission ID and track the executed command buffers.
    // This also runs if only some command buffers could be executed, as those are in-flight then.
    auto trackExecuted = [&]() -> Result
    {
        std::lock_guard<std::mutex> lock(m_mutex);

        // If the stream is being captured, nothing is executed until the graph is launched.
        // The submission gets an ID, but no completion event, and its command buffers are not recorded
        // as in-flight. It is the users responsibility to manage the lifetime of the command buffers
        // while the graph can be launched.
        // Completion of such a submission says nothing about execution of the graph.
        if (streamIsCapturing || executedCount == 0)
        {
            m_lastSubmittedID = submissionID;
            m_submitsSinceEvent++;
            return SLANG_OK;
        }

        // The command buffers were added to m_commandBuffersInFlight when they were executed.
        for (uint32_t i = 0; i < executedCount; i++)
        {
            CommandBufferImpl* commandBuffer = checked_cast<CommandBufferImpl*>(desc.commandBuffers[i]);
            for (const auto& queryWrite : commandBuffer->m_commandList.getQueryWrites())
            {
                checked_cast<QueryPool*>(queryWrite.queryPool)
                    ->markQueryRangeSubmitted(queryWrite.index, queryWrite.count, submissionID);
            }
        }
        m_lastSubmittedID = submissionID;

        // Lazy events: timestamp writes need per-submission completion so getResultState can make
        // progress without waiting for unrelated later work to drain the whole stream.
        // Submissions to other streams always need an event, as they are not ordered with the queue's stream.
        bool needsEvent =
            writesTimestamps || (requestedStream != m_stream) || m_submitsSinceEvent >= kMaxSubmitsWithoutEvent;
        if (needsEvent && SLANG_FAILED(recordSubmitEvent(requestedStream, submissionID)))
        {
            // The work is enqueued, but there is no event to detect its completion with. Without an event, the
            // submission would be considered complete as soon as the queue's stream is idle, which is wrong for
            // work on another stream. Wait for the work to finish instead, so it is safe to track it without.
            SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuStreamSynchronize(requestedStream), this);
            needsEvent = false;
        }
        if (!needsEvent)
        {
            m_submitsSinceEvent++;
        }
        return SLANG_OK;
    };

    // Execute command buffers.
    for (uint32_t i = 0; i < desc.commandBufferCount; i++)
    {
        // Get/execute the buffer.
        CommandBufferImpl* commandBuffer = checked_cast<CommandBufferImpl*>(desc.commandBuffers[i]);
        uint64_t timestampAnchorGeneration =
            commandBuffer->m_commandList.writesTimestamp() ? submitAnchorGeneration : kInvalidTimestampAnchorGeneration;
        commandBuffer->m_timestampAnchorGeneration = timestampAnchorGeneration;
        CommandExecutor executor(getDevice<DeviceImpl>(), requestedStream, timestampAnchorGeneration);
        Result result = executor.execute(commandBuffer);
        if (SLANG_FAILED(result))
        {
            // Track the command buffers that were executed before the failure.
            if (executedCount > 0)
                trackExecuted();
            return result;
        }
        executedCount++;

        // Record the command buffer as in-flight right away (unless the stream is capturing, see above).
        // It cannot be retired before the submission ID is published.
        if (!streamIsCapturing)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            commandBuffer->m_submissionID = submissionID;
            m_commandBuffersInFlight.push_back(commandBuffer);
        }
    }

    SLANG_RETURN_ON_FAIL(trackExecuted());

    if (outSubmissionId)
        *outSubmissionId = submissionID;
    return SLANG_OK;
}

Result CommandQueueImpl::getCompletedSubmissionId(uint64_t* outId)
{
    if (!outId)
        return SLANG_E_INVALID_ARG;

    SLANG_CUDA_CTX_SCOPE(getDevice<DeviceImpl>());
    // Queries the queue's stream and events. If any stream is capturing, these functions fail
    // unless relaxed capture mode is used.
    RelaxedStreamCaptureScope relaxedCaptureScope;

    std::lock_guard<std::mutex> lock(m_mutex);
    // Make sure an event covers the last submission, so that polling makes progress
    // even if the queue's stream never becomes idle.
    SLANG_RETURN_ON_FAIL(trackSubmission(m_lastSubmittedID));
    *outId = m_lastFinishedID;
    return SLANG_OK;
}

Result CommandQueueImpl::waitForSubmission(uint64_t id, uint64_t timeout)
{
    if (id > m_lastSubmittedID)
        return SLANG_E_INVALID_ARG;
    if (id <= m_lastFinishedID)
        return SLANG_OK;

    SLANG_CUDA_CTX_SCOPE(getDevice<DeviceImpl>());
    RelaxedStreamCaptureScope relaxedCaptureScope;

    // Poll instead of blocking on an event: events are reused once completed, so blocking on one
    // outside of the lock could end up waiting for a later recording of it.
    return pollUntil(
        timeout,
        [&](bool& done)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            SLANG_RETURN_ON_FAIL(trackSubmission(id));
            done = m_lastFinishedID >= id;
            return SLANG_OK;
        }
    );
}

Result CommandQueueImpl::waitOnHost()
{
    // Only work submitted before the synchronization is known to be finished.
    uint64_t lastSubmittedID = m_lastSubmittedID;
    SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuStreamSynchronize(m_stream), this);
    SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuCtxSynchronize(), this);
    std::lock_guard<std::mutex> lock(m_mutex);
    advanceFinishedSubmissionID(m_lastFinishedID, lastSubmittedID);

    // Retire command buffers that have completed.
    SLANG_RETURN_ON_FAIL(retireCommandBuffersLocked());

    // If there's any left, it represents a bug in slang-rhi
    SLANG_RHI_ASSERT(m_commandBuffersInFlight.empty());

    return SLANG_OK;
}

Result CommandQueueImpl::getNativeHandle(NativeHandle* outHandle)
{
    outHandle->type = NativeHandleType::CUstream;
    outHandle->value = (uint64_t)m_stream;
    return SLANG_OK;
}

// CommandEncoderImpl

CommandEncoderImpl::CommandEncoderImpl(Device* device, CommandQueueImpl* queue, const CommandEncoderDesc& desc)
    : CommandEncoder(device, desc)
    , m_queue(queue)
{
}

CommandEncoderImpl::~CommandEncoderImpl()
{
    SLANG_CUDA_CTX_SCOPE(getDevice<DeviceImpl>());

    // If the command buffer was not used, return it to the pool.
    if (m_commandBuffer)
    {
        m_queue->retireCommandBuffer(m_commandBuffer);
    }
}

Result CommandEncoderImpl::init()
{
    SLANG_RETURN_ON_FAIL(m_queue->getOrCreateCommandBuffer(m_commandBuffer.writeRef()));
    m_commandList = &m_commandBuffer->m_commandList;
    return SLANG_OK;
}

/// Track resources for CUDA backend, skipping device-local buffers.
/// Device-local buffers rely on CUDA stream FIFO ordering for safe reuse.
/// We still track textures, upload/readback buffers, and other resources.
static void trackResourcesForCUDA(ShaderObject* shaderObject, std::set<InternalRefPtr<RefObject>>& resources)
{
    // Track slot resources, but skip device-local buffers
    for (const auto& slot : shaderObject->m_slots)
    {
        if (slot.resource)
        {
            // Check if this is a device-local buffer we can skip
            if (Buffer* buffer = dynamic_cast<Buffer*>(slot.resource.get()))
            {
                // Only skip DeviceLocal buffers - these benefit from same-stream reuse
                // Keep tracking Upload/ReadBack buffers as CPU may access them
                // Keep tracking placed buffers: their heap memory is not freed in stream order
                if (buffer->m_desc.memoryType == MemoryType::DeviceLocal && !buffer->isPlaced())
                {
                    continue; // Skip tracking - CUDA stream ordering provides safety
                }
            }
            resources.insert(slot.resource);
        }
        if (slot.resource2)
        {
            // resource2 is typically a sampler or counter buffer, always track
            resources.insert(slot.resource2);
        }
    }

    // Recursively track sub-objects
    for (const auto& object : shaderObject->m_objects)
    {
        if (object)
        {
            trackResourcesForCUDA(object, resources);
        }
    }
}

static void trackResourcesForCUDARoot(RootShaderObject* rootObject, std::set<InternalRefPtr<RefObject>>& resources)
{
    trackResourcesForCUDA(rootObject, resources);
    for (const auto& entryPoint : rootObject->m_entryPoints)
    {
        if (entryPoint)
        {
            trackResourcesForCUDA(entryPoint, resources);
        }
    }
}

Result CommandEncoderImpl::getBindingData(RootShaderObject* rootObject, BindingData*& outBindingData)
{
    // Skip tracking device-local buffers - CUDA stream ordering guarantees safety
    trackResourcesForCUDARoot(rootObject, m_commandBuffer->m_trackedObjects);

    BindingDataBuilder builder;
    builder.m_device = getDevice<DeviceImpl>();
    builder.m_bindingCache = &m_commandBuffer->m_bindingCache;
    builder.m_allocator = &m_commandBuffer->m_allocator;
    builder.m_constantBufferPool = &m_commandBuffer->m_constantBufferPool;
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
    m_commandBuffer->setDesc(desc);
    SLANG_RETURN_ON_FAIL(resolvePipelines(m_device));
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

CommandBufferImpl::CommandBufferImpl(Device* device)
    : CommandBuffer(device)
{
    m_constantBufferPool.init(checked_cast<DeviceImpl*>(device));
}

Result CommandBufferImpl::reset()
{
    m_bindingCache.reset();
    m_constantBufferPool.reset();
    m_submissionID = 0;
    m_timestampAnchorGeneration = kInvalidTimestampAnchorGeneration;
    return CommandBuffer::reset();
}

Result CommandBufferImpl::getNativeHandle(NativeHandle* outHandle)
{
    *outHandle = {};
    return SLANG_E_NOT_AVAILABLE;
}

} // namespace rhi::cuda
