#include "pipeline.h"

#include "rhi-shared.h"

#include <atomic>

namespace rhi {

namespace {
std::atomic<uint64_t> s_nextPipelineCacheId{1};
}

Pipeline::Pipeline(Device* device)
    : DeviceChild(device)
    , m_specializationCacheId(s_nextPipelineCacheId.fetch_add(1, std::memory_order_relaxed))
{
    SLANG_RHI_ASSERT(m_specializationCacheId != 0);
}

Pipeline::~Pipeline()
{
    if (m_trackedAsPending)
        m_device->untrackPendingPipeline(this);
}

Pipeline* Pipeline::fromInterface(IPipeline* pipeline)
{
    if (!pipeline)
        return nullptr;
    ComPtr<IRenderPipeline> renderPipeline;
    if (SLANG_SUCCEEDED(pipeline->queryInterface(IRenderPipeline::getTypeGuid(), (void**)renderPipeline.writeRef())))
        return checked_cast<RenderPipeline*>(renderPipeline.get());
    ComPtr<IComputePipeline> computePipeline;
    if (SLANG_SUCCEEDED(pipeline->queryInterface(IComputePipeline::getTypeGuid(), (void**)computePipeline.writeRef())))
        return checked_cast<ComputePipeline*>(computePipeline.get());
    ComPtr<IRayTracingPipeline> rayTracingPipeline;
    if (SLANG_SUCCEEDED(
            pipeline->queryInterface(IRayTracingPipeline::getTypeGuid(), (void**)rayTracingPipeline.writeRef())
        ))
        return checked_cast<RayTracingPipeline*>(rayTracingPipeline.get());
    return nullptr;
}

void Pipeline::trackAsPending()
{
    // Pipelines requiring specialization cannot be prepared ahead of use.
    if (m_program->isSpecializable())
        return;
    m_device->trackPendingPipeline(this);
    m_trackedAsPending = true;
}

void Pipeline::untrackAsPending()
{
    if (!m_trackedAsPending)
        return;
    m_device->untrackPendingPipeline(this);
    m_trackedAsPending = false;
}

Result Pipeline::getVirtualNativeHandle(NativeHandle* outHandle)
{
    *outHandle = {};
    InternalRefPtr<Pipeline> concretePipeline;
    {
        std::lock_guard<std::mutex> lock(m_device->m_concretePipelineMutex);
        concretePipeline = getConcretePipeline();
    }
    if (!concretePipeline)
        return SLANG_E_NOT_AVAILABLE;
    return concretePipeline->getPipelineInterface()->getNativeHandle(outHandle);
}

// ----------------------------------------------------------------------------
// RenderPipeline
// ----------------------------------------------------------------------------

IPipeline* RenderPipeline::getInterface(const Guid& guid)
{
    if (guid == ISlangUnknown::getTypeGuid() || guid == IPipeline::getTypeGuid() ||
        guid == IRenderPipeline::getTypeGuid())
        return static_cast<IRenderPipeline*>(this);
    return nullptr;
}

RenderPipeline::RenderPipeline(Device* device, const RenderPipelineDesc& desc)
    : Pipeline(device)
    , m_desc(desc)
{
    m_descHolder.holdList(m_desc.targets, m_desc.targetCount);
    m_descHolder.holdString(m_desc.label);
    m_program = checked_cast<ShaderProgram*>(desc.program);
    m_inputLayout = checked_cast<InputLayout*>(desc.inputLayout);
}

// ----------------------------------------------------------------------------
// VirtualRenderPipeline
// ----------------------------------------------------------------------------

VirtualRenderPipeline::VirtualRenderPipeline(Device* device, const RenderPipelineDesc& desc)
    : RenderPipeline(device, desc)
{
}

Result VirtualRenderPipeline::getNativeHandle(NativeHandle* outHandle)
{
    return getVirtualNativeHandle(outHandle);
}

void VirtualRenderPipeline::setConcretePipeline(Pipeline* pipeline)
{
    {
        std::lock_guard<std::mutex> lock(m_device->m_concretePipelineMutex);
        m_concretePipeline = pipeline;
    }
    if (pipeline)
        untrackAsPending();
}

// ----------------------------------------------------------------------------
// ComputePipeline
// ----------------------------------------------------------------------------

IPipeline* ComputePipeline::getInterface(const Guid& guid)
{
    if (guid == ISlangUnknown::getTypeGuid() || guid == IPipeline::getTypeGuid() ||
        guid == IComputePipeline::getTypeGuid())
        return static_cast<IComputePipeline*>(this);
    return nullptr;
}

ComputePipeline::ComputePipeline(Device* device, const ComputePipelineDesc& desc)
    : Pipeline(device)
    , m_desc(desc)
{
    m_descHolder.holdString(m_desc.label);
    m_program = checked_cast<ShaderProgram*>(desc.program);
}


// ----------------------------------------------------------------------------
// VirtualComputePipeline
// ----------------------------------------------------------------------------

VirtualComputePipeline::VirtualComputePipeline(Device* device, const ComputePipelineDesc& desc)
    : ComputePipeline(device, desc)
{
}

Result VirtualComputePipeline::getNativeHandle(NativeHandle* outHandle)
{
    return getVirtualNativeHandle(outHandle);
}

void VirtualComputePipeline::setConcretePipeline(Pipeline* pipeline)
{
    {
        std::lock_guard<std::mutex> lock(m_device->m_concretePipelineMutex);
        m_concretePipeline = pipeline;
    }
    if (pipeline)
        untrackAsPending();
}

// ----------------------------------------------------------------------------
// RayTracingPipeline
// ----------------------------------------------------------------------------

IPipeline* RayTracingPipeline::getInterface(const Guid& guid)
{
    if (guid == ISlangUnknown::getTypeGuid() || guid == IPipeline::getTypeGuid() ||
        guid == IRayTracingPipeline::getTypeGuid())
        return static_cast<IRayTracingPipeline*>(this);
    return nullptr;
}

RayTracingPipeline::RayTracingPipeline(Device* device, const RayTracingPipelineDesc& desc)
    : Pipeline(device)
    , m_desc(desc)
{
    // A deferred or specializable pipeline may compile after the caller's descriptor chain
    // has gone out of scope. Own the recognized extension just like the hit groups below.
    // Unrecognized extensions are ignored; never retain a borrowed tail in the owned copy.
    auto optixDesc = findStructInChain<OptixRayTracingPipelineDesc>(desc.next);
    m_desc.next = nullptr;
    if (optixDesc)
    {
        m_descHolder.holdList(optixDesc, 1);
        const_cast<OptixRayTracingPipelineDesc*>(optixDesc)->next = nullptr;
        m_desc.next = optixDesc;
    }
    m_descHolder.holdList(m_desc.hitGroups, m_desc.hitGroupCount);
    m_descHolder.holdString(m_desc.label);
    for (uint32_t i = 0; i < m_desc.hitGroupCount; i++)
    {
        HitGroupDesc& hitGroup = const_cast<HitGroupDesc&>(m_desc.hitGroups[i]);
        m_descHolder.holdString(hitGroup.hitGroupName);
        m_descHolder.holdString(hitGroup.closestHitEntryPoint);
        m_descHolder.holdString(hitGroup.anyHitEntryPoint);
        m_descHolder.holdString(hitGroup.intersectionEntryPoint);
    }
    m_program = checked_cast<ShaderProgram*>(desc.program);
}

// ----------------------------------------------------------------------------
// VirtualRayTracingPipeline
// ----------------------------------------------------------------------------

VirtualRayTracingPipeline::VirtualRayTracingPipeline(Device* device, const RayTracingPipelineDesc& desc)
    : RayTracingPipeline(device, desc)
{
}

Result VirtualRayTracingPipeline::getNativeHandle(NativeHandle* outHandle)
{
    return getVirtualNativeHandle(outHandle);
}

void VirtualRayTracingPipeline::setConcretePipeline(Pipeline* pipeline)
{
    {
        std::lock_guard<std::mutex> lock(m_device->m_concretePipelineMutex);
        m_concretePipeline = pipeline;
    }
    if (pipeline)
        untrackAsPending();
}

} // namespace rhi
