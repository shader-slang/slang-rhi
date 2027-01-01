#include "wgpu-query.h"
#include "wgpu-buffer.h"
#include "wgpu-command.h"
#include "wgpu-device.h"
#include "wgpu-utils.h"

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
#if SLANG_WASM
    // Emscripten forwards undefined timestamp indices to JS. Reserve a scratch slot for one-sided writes.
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

    WGPUBufferDescriptor resolveDesc = {};
    resolveDesc.size = uint64_t(m_desc.count) * sizeof(uint64_t);
    resolveDesc.usage = WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc;
    m_resolveBuffer = api.wgpuDeviceCreateBuffer(device->m_ctx.device, &resolveDesc);
    if (!m_resolveBuffer)
    {
        return SLANG_FAIL;
    }

    BufferDesc readbackDesc = {};
    readbackDesc.size = resolveDesc.size;
    readbackDesc.memoryType = MemoryType::ReadBack;
    readbackDesc.usage = BufferUsage::CopyDestination;
    ComPtr<IBuffer> buffer;
    SLANG_RETURN_ON_FAIL(device->createBuffer(readbackDesc, nullptr, buffer.writeRef()));
    m_readbackBuffer = checked_cast<BufferImpl*>(buffer.get());
    return SLANG_OK;
}

Result QueryPoolImpl::getResultState(uint32_t queryIndex, uint32_t count, QueryResultState* outState)
{
    if (!outState || !isValidQueryRange(queryIndex, count))
    {
        return SLANG_E_INVALID_ARG;
    }

    QueryRangeInfo info = getQueryRangeInfo(queryIndex, count);
    *outState = info.state;
    if (info.state != QueryResultState::Pending)
        return SLANG_OK;

    CommandQueueImpl* queue = getDevice<DeviceImpl>()->m_queue.get();
    if (queue->updateLastFinishedID() < info.submissionID)
        return queue->m_submissionsFailed ? SLANG_FAIL : SLANG_OK;

    markQueryRangeResolved(queryIndex, count, info.submissionID);
    *outState = QueryResultState::Resolved;
    return SLANG_OK;
}

Result QueryPoolImpl::getResult(uint32_t queryIndex, uint32_t count, uint64_t* outData)
{
    if (!outData || !isValidQueryRange(queryIndex, count))
    {
        return SLANG_E_INVALID_ARG;
    }
    if (!count)
        return SLANG_OK;

    QueryRangeInfo info = getQueryRangeInfo(queryIndex, count);
    if (info.state == QueryResultState::Reset)
        return SLANG_FAIL;

    DeviceImpl* device = getDevice<DeviceImpl>();
    if (info.state == QueryResultState::Pending &&
        device->m_queue->updateLastFinishedID(info.submissionID) < info.submissionID)
        return SLANG_FAIL;

    void* mapped = nullptr;
    SLANG_RETURN_ON_FAIL(device->mapBuffer(m_readbackBuffer, CpuAccessMode::Read, &mapped));
    if (!mapped)
    {
        device->unmapBuffer(m_readbackBuffer);
        return SLANG_FAIL;
    }
    std::memcpy(outData, static_cast<const uint64_t*>(mapped) + queryIndex, count * sizeof(uint64_t));
    SLANG_RETURN_ON_FAIL(device->unmapBuffer(m_readbackBuffer));

    markQueryRangeResolved(queryIndex, count, info.submissionID);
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
