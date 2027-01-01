#pragma once

#include "wgpu-base.h"

#include <deque>

namespace rhi::wgpu {

class QueryPoolImpl : public QueryPool
{
public:
    WGPUQuerySet m_querySet = nullptr;
    WGPUBuffer m_resolveBuffer = nullptr;

    struct Readback
    {
        uint32_t index, count;
        uint64_t id;
        InternalRefPtr<BufferImpl> buffer;
        WGPUFuture future;
    };
    std::mutex m_readbackMutex;
    uint64_t m_lastID = 0;
    std::deque<Readback> m_pending;
    InternalRefPtr<BufferImpl> m_freeBuffer;
    std::vector<uint64_t> m_results;

    QueryPoolImpl(Device* device, const QueryPoolDesc& desc);
    ~QueryPoolImpl();

    Result init();
    Result acquireReadback(InternalRefPtr<BufferImpl>& buffer);
    void mapReadback(uint32_t index, uint32_t count, InternalRefPtr<BufferImpl> buffer);
    Result finishReadbacks(uint64_t waitThroughID = 0);

    // IQueryPool implementation
    virtual SLANG_NO_THROW Result SLANG_MCALL getResultState(
        uint32_t queryIndex,
        uint32_t count,
        QueryResultState* outState
    ) override;
    virtual SLANG_NO_THROW Result SLANG_MCALL getResult(
        uint32_t queryIndex,
        uint32_t count,
        uint64_t* outData
    ) override;
};

} // namespace rhi::wgpu
