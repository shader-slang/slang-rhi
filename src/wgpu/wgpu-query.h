#pragma once

#include "wgpu-base.h"

namespace rhi::wgpu {

class QueryPoolImpl : public QueryPool
{
public:
    WGPUQuerySet m_querySet = nullptr;
    WGPUBuffer m_resolveBuffer = nullptr;
    WGPUBuffer m_readbackBuffer = nullptr;
    uint64_t m_bufferSize = 0;

    QueryPoolImpl(Device* device, const QueryPoolDesc& desc);
    ~QueryPoolImpl();

    Result init();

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

    Result readResults(uint32_t queryIndex, uint32_t count, uint64_t* outData);
};

} // namespace rhi::wgpu
