#include "wgpu-query.h"
#include "wgpu-buffer.h"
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

    m_results.resize(m_desc.count);
    return SLANG_OK;
}

Result QueryPoolImpl::acquireReadback(InternalRefPtr<BufferImpl>& buffer)
{
    std::lock_guard<std::mutex> lock(m_readbackMutex);
    SLANG_RETURN_ON_FAIL(finishReadbacks());
    buffer = std::move(m_freeBuffer);
    if (buffer)
        return SLANG_OK;

    BufferDesc desc = {};
    desc.size = uint64_t(m_desc.count) * sizeof(uint64_t);
    desc.memoryType = MemoryType::ReadBack;
    desc.usage = BufferUsage::CopyDestination;
    ComPtr<IBuffer> readback;
    SLANG_RETURN_ON_FAIL(getDevice<DeviceImpl>()->createBuffer(desc, nullptr, readback.writeRef()));
    buffer = checked_cast<BufferImpl*>(readback.get());
    return SLANG_OK;
}

void QueryPoolImpl::mapReadback(uint32_t index, uint32_t count, InternalRefPtr<BufferImpl> buffer)
{
    std::lock_guard<std::mutex> lock(m_readbackMutex);
    // Start mapping at submit so the browser need not wait for later frames.
    // Check the buffer's map state on completion so the callback can outlive the pool.
    WGPUBufferMapCallbackInfo callback = {};
    callback.mode = WGPUCallbackMode_AllowSpontaneous;
    callback.callback = [](WGPUMapAsyncStatus, WGPUStringView, void*, void*)
    {
    };
    auto& api = getDevice<DeviceImpl>()->m_ctx.api;
    WGPUFuture future =
        api.wgpuBufferMapAsync(buffer->m_buffer, WGPUMapMode_Read, 0, count * sizeof(uint64_t), callback);
    m_pending.push_back({index, count, ++m_lastID, std::move(buffer), future});
    markQueryRangeSubmitted(index, count, m_lastID);
}

Result QueryPoolImpl::finishReadbacks(uint64_t waitThroughID)
{
    auto& ctx = getDevice<DeviceImpl>()->m_ctx;
    // Consume in submission order so the newest write to each slot wins.
    while (!m_pending.empty())
    {
        auto& readback = m_pending.front();
        uint64_t timeout = readback.id <= waitThroughID ? UINT64_MAX : 0;
        auto status = wgpu::wait(ctx, readback.future, timeout);
        if (status == WGPUWaitStatus_TimedOut && !timeout)
            break;
        WGPUBuffer buffer = readback.buffer->m_buffer;
        if (status != WGPUWaitStatus_Success || ctx.api.wgpuBufferGetMapState(buffer) != WGPUBufferMapState_Mapped)
            return SLANG_FAIL;

        size_t size = readback.count * sizeof(uint64_t);
        const void* data = ctx.api.wgpuBufferGetConstMappedRange(buffer, 0, size);
        if (!data)
            return SLANG_FAIL;
        std::memcpy(m_results.data() + readback.index, data, size);
        ctx.api.wgpuBufferUnmap(buffer);
        markQueryRangeResolved(readback.index, readback.count, readback.id);
        m_freeBuffer = std::move(readback.buffer);
        m_pending.pop_front();
    }
    return SLANG_OK;
}

Result QueryPoolImpl::getResultState(uint32_t queryIndex, uint32_t count, QueryResultState* outState)
{
    std::lock_guard<std::mutex> lock(m_readbackMutex);
    SLANG_RETURN_ON_FAIL(finishReadbacks());
    return QueryPool::getResultState(queryIndex, count, outState);
}

Result QueryPoolImpl::getResult(uint32_t queryIndex, uint32_t count, uint64_t* outData)
{
    if (!outData || !isValidQueryRange(queryIndex, count))
    {
        return SLANG_E_INVALID_ARG;
    }
    if (!count)
        return SLANG_OK;

    std::lock_guard<std::mutex> lock(m_readbackMutex);
    QueryRangeInfo info = getQueryRangeInfo(queryIndex, count);
    if (info.state == QueryResultState::Reset)
        return SLANG_FAIL;

    if (info.state == QueryResultState::Pending)
        SLANG_RETURN_ON_FAIL(finishReadbacks(info.submissionID));
    std::memcpy(outData, m_results.data() + queryIndex, count * sizeof(uint64_t));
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
