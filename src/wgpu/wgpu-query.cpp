#include "wgpu-query.h"
#include "wgpu-command.h"
#include "wgpu-device.h"
#include "wgpu-utils.h"

#include "core/common.h"

#include <cstdint>
#include <cstring>

namespace rhi::wgpu {

QueryPoolImpl::QueryPoolImpl(Device* device, const QueryPoolDesc& desc)
    : QueryPool(device, desc)
{
}

QueryPoolImpl::~QueryPoolImpl()
{
    DeviceImpl* device = getDevice<DeviceImpl>();
    if (m_querySet)
    {
        device->m_ctx.api.wgpuQuerySetRelease(m_querySet);
    }
    if (m_resolveBuffer)
    {
        device->m_ctx.api.wgpuBufferRelease(m_resolveBuffer);
    }
    if (m_readbackBuffer)
    {
        device->m_ctx.api.wgpuBufferRelease(m_readbackBuffer);
    }
}

Result QueryPoolImpl::init()
{
    if (m_desc.type != QueryType::Timestamp || m_desc.count == 0)
    {
        return SLANG_E_INVALID_ARG;
    }

    DeviceImpl* device = getDevice<DeviceImpl>();
    API& api = device->m_ctx.api;

    WGPUQuerySetDescriptor querySetDesc = {};
    querySetDesc.label = translateString(m_desc.label);
    // Browser timestampWrites must name both indices, and Emscripten's glue
    // forwards WGPU_QUERY_SET_INDEX_UNDEFINED as a real index. Keep one hidden
    // slot so a pass can write a deferred timestamp at the beginning and dump
    // the unused end write into this scratch index.
#if SLANG_WASM
    if (m_desc.count == UINT32_MAX)
    {
        return SLANG_E_INVALID_ARG;
    }
    querySetDesc.count = m_desc.count + 1;
#else
    querySetDesc.count = m_desc.count;
#endif
    querySetDesc.type = WGPUQueryType_Timestamp;
    m_querySet = api.wgpuDeviceCreateQuerySet(device->m_ctx.device, &querySetDesc);
    if (!m_querySet)
    {
        return SLANG_FAIL;
    }

    m_bufferSize = math::calcAligned2(uint64_t(m_desc.count) * sizeof(uint64_t), 4);

    WGPUBufferDescriptor resolveDesc = {};
    resolveDesc.size = m_bufferSize;
    resolveDesc.usage = WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc;
    m_resolveBuffer = api.wgpuDeviceCreateBuffer(device->m_ctx.device, &resolveDesc);
    if (!m_resolveBuffer)
    {
        return SLANG_FAIL;
    }

    WGPUBufferDescriptor readbackDesc = {};
    readbackDesc.size = m_bufferSize;
    readbackDesc.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst;
    m_readbackBuffer = api.wgpuDeviceCreateBuffer(device->m_ctx.device, &readbackDesc);
    if (!m_readbackBuffer)
    {
        return SLANG_FAIL;
    }

    return SLANG_OK;
}

Result QueryPoolImpl::getResultState(uint32_t queryIndex, uint32_t count, QueryResultState* outState)
{
    if (!outState || !isValidQueryRange(queryIndex, count))
    {
        return SLANG_E_INVALID_ARG;
    }

    if (count == 0)
    {
        *outState = QueryResultState::Resolved;
        return SLANG_OK;
    }

    QueryRangeInfo queryInfo = getQueryRangeInfo(queryIndex, count);
    if (queryInfo.state == QueryResultState::Reset)
    {
        *outState = QueryResultState::Reset;
        return SLANG_OK;
    }
    if (queryInfo.state == QueryResultState::Resolved)
    {
        *outState = QueryResultState::Resolved;
        return SLANG_OK;
    }

    CommandQueueImpl* queue = getDevice<DeviceImpl>()->m_queue.get();
    queue->updateLastFinishedID();
    if (queue->m_lastFinishedID >= queryInfo.submissionID)
    {
        markQueryRangeResolved(queryIndex, count, queryInfo.submissionID);
        *outState = QueryResultState::Resolved;
        return SLANG_OK;
    }
    if (queue->m_submissionsFailed)
    {
        *outState = QueryResultState::Pending;
        return SLANG_FAIL;
    }

    *outState = QueryResultState::Pending;
    return SLANG_OK;
}

Result QueryPoolImpl::readResults(uint32_t queryIndex, uint32_t count, uint64_t* outData)
{
    DeviceImpl* device = getDevice<DeviceImpl>();
    API& api = device->m_ctx.api;

    WGPUMapAsyncStatus status = WGPUMapAsyncStatus(0);
    WGPUBufferMapCallbackInfo callbackInfo = {};
    callbackInfo.mode = WGPUCallbackMode_WaitAnyOnly;
    callbackInfo.callback = [](WGPUMapAsyncStatus status_, WGPUStringView message, void* userdata1, void* userdata2)
    {
        *(WGPUMapAsyncStatus*)userdata1 = status_;
        if (status_ != WGPUMapAsyncStatus_Success)
        {
            static_cast<DeviceImpl*>(userdata2)->reportError("wgpuBufferMapAsync", message);
        }
    };
    callbackInfo.userdata1 = &status;
    callbackInfo.userdata2 = device;

    WGPUFuture future = api.wgpuBufferMapAsync(m_readbackBuffer, WGPUMapMode_Read, 0, m_bufferSize, callbackInfo);
    WGPUWaitStatus waitStatus = wgpu::wait(device->m_ctx, future);
    if (waitStatus != WGPUWaitStatus_Success || status != WGPUMapAsyncStatus_Success)
    {
        return SLANG_FAIL;
    }

    const void* mapped = api.wgpuBufferGetConstMappedRange(m_readbackBuffer, 0, m_bufferSize);
    if (!mapped)
    {
        api.wgpuBufferUnmap(m_readbackBuffer);
        return SLANG_FAIL;
    }

    std::memcpy(
        outData,
        static_cast<const uint8_t*>(mapped) + uint64_t(queryIndex) * sizeof(uint64_t),
        count * sizeof(uint64_t)
    );
    api.wgpuBufferUnmap(m_readbackBuffer);
    return SLANG_OK;
}

Result QueryPoolImpl::getResult(uint32_t queryIndex, uint32_t count, uint64_t* outData)
{
    if (!outData || !isValidQueryRange(queryIndex, count))
    {
        return SLANG_E_INVALID_ARG;
    }

    if (count == 0)
    {
        return SLANG_OK;
    }

    QueryRangeInfo queryInfo = getQueryRangeInfo(queryIndex, count);
    if (queryInfo.state == QueryResultState::Reset)
    {
        return SLANG_FAIL;
    }

    CommandQueueImpl* queue = getDevice<DeviceImpl>()->m_queue.get();
    queue->updateLastFinishedID();
    if (queue->m_lastFinishedID < queryInfo.submissionID)
    {
        if (queue->m_submissionsFailed)
        {
            return SLANG_FAIL;
        }
        Result waitResult = queue->waitOnHost();
        queue->updateLastFinishedID();
        if (queue->m_lastFinishedID < queryInfo.submissionID)
        {
            return SLANG_FAILED(waitResult) ? waitResult : SLANG_FAIL;
        }
    }

    SLANG_RETURN_ON_FAIL(readResults(queryIndex, count, outData));
    markQueryRangeResolved(queryIndex, count, queryInfo.submissionID);
    return SLANG_OK;
}

Result DeviceImpl::createQueryPool(const QueryPoolDesc& desc, IQueryPool** outPool)
{
    RefPtr<QueryPoolImpl> pool = new QueryPoolImpl(this, desc);
    SLANG_RETURN_ON_FAIL(pool->init());
    returnComPtr(outPool, pool);
    return SLANG_OK;
}

} // namespace rhi::wgpu
