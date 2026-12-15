#pragma once

#include <slang-rhi.h>

#include "core/common.h"

#include "shader.h"

#include "rhi-shared-fwd.h"
#include "device-child.h"

#include <atomic>

namespace rhi {

enum class PipelineType
{
    Render,
    Compute,
    RayTracing,
};

class Pipeline : public DeviceChild
{
public:
    InternalRefPtr<ShaderProgram> m_program;

    Pipeline(Device* device, bool isVirtual);
    virtual ~Pipeline() = default;
    Pipeline(const Pipeline&) = delete;
    Pipeline& operator=(const Pipeline&) = delete;

    /// Identifies this pipeline lifetime in specialization caches, even after
    /// destruction allows another pipeline to reuse its memory address.
    uint64_t getSpecializationCacheId() const { return m_specializationCacheId; }

    virtual PipelineType getType() const = 0;

    /// True for a pipeline whose backend resources are created on first use, or once prepared.
    bool isVirtual() const { return m_isVirtual; }

    /// The concrete pipeline created for a virtual pipeline, or null while it has none.
    /// Published atomically, so it can be read without holding the device's pipeline resolution mutex.
    /// The returned pipeline lives as long as this pipeline: it is set once and never cleared.
    Pipeline* getConcretePipeline() const { return m_concretePipeline.load(std::memory_order_acquire); }

    /// Publish the concrete pipeline created for this virtual pipeline. Called with the device's pipeline
    /// resolution mutex held, which serializes it with other writers.
    void setConcretePipeline(Pipeline* pipeline);

    /// Get the IPipeline interface of this pipeline.
    virtual IPipeline* getPipelineInterface() = 0;

    /// Convert an IPipeline interface to its implementation. Returns nullptr if `pipeline` is not a Pipeline.
    static Pipeline* fromInterface(IPipeline* pipeline);

protected:
    /// Implements getNativeHandle for virtual pipelines: forwards to the concrete pipeline once it is created.
    Result getVirtualNativeHandle(NativeHandle* outHandle);

private:
    const uint64_t m_specializationCacheId;
    const bool m_isVirtual;
    /// Owns the concrete pipeline published in m_concretePipeline.
    InternalRefPtr<Pipeline> m_concretePipelineRef;
    std::atomic<Pipeline*> m_concretePipeline{nullptr};
};

class RenderPipeline : public IRenderPipeline, public Pipeline
{
public:
    SLANG_COM_OBJECT_IUNKNOWN_ALL
    IPipeline* getInterface(const Guid& guid);

public:
    RenderPipelineDesc m_desc;
    StructHolder m_descHolder;
    RefPtr<InputLayout> m_inputLayout;

    RenderPipeline(Device* device, const RenderPipelineDesc& desc, bool isVirtual = false);

    virtual PipelineType getType() const override { return PipelineType::Render; }
    virtual IPipeline* getPipelineInterface() override { return static_cast<IRenderPipeline*>(this); }

    // IPipeline interface
    virtual SLANG_NO_THROW const RenderPipelineDesc& SLANG_MCALL getDesc() override { return m_desc; }
    virtual SLANG_NO_THROW IShaderProgram* SLANG_MCALL getProgram() override { return m_program.get(); }
};

class VirtualRenderPipeline : public RenderPipeline
{
public:
    VirtualRenderPipeline(Device* device, const RenderPipelineDesc& desc);

    // IRenderPipeline interface
    virtual SLANG_NO_THROW Result SLANG_MCALL getNativeHandle(NativeHandle* outHandle) override;
};

class ComputePipeline : public IComputePipeline, public Pipeline
{
public:
    SLANG_COM_OBJECT_IUNKNOWN_ALL
    IPipeline* getInterface(const Guid& guid);

public:
    ComputePipelineDesc m_desc;
    StructHolder m_descHolder;

    ComputePipeline(Device* device, const ComputePipelineDesc& desc, bool isVirtual = false);

    virtual PipelineType getType() const override { return PipelineType::Compute; }
    virtual IPipeline* getPipelineInterface() override { return static_cast<IComputePipeline*>(this); }

    // IPipeline interface
    virtual SLANG_NO_THROW const ComputePipelineDesc& SLANG_MCALL getDesc() override { return m_desc; }
    virtual SLANG_NO_THROW IShaderProgram* SLANG_MCALL getProgram() override { return m_program.get(); }
};

class VirtualComputePipeline : public ComputePipeline
{
public:
    VirtualComputePipeline(Device* device, const ComputePipelineDesc& desc);

    // IComputePipeline interface
    virtual SLANG_NO_THROW Result SLANG_MCALL getNativeHandle(NativeHandle* outHandle) override;
};

class RayTracingPipeline : public IRayTracingPipeline, public Pipeline
{
public:
    SLANG_COM_OBJECT_IUNKNOWN_ALL
    IPipeline* getInterface(const Guid& guid);

public:
    RayTracingPipelineDesc m_desc;
    StructHolder m_descHolder;

    RayTracingPipeline(Device* device, const RayTracingPipelineDesc& desc, bool isVirtual = false);

    virtual PipelineType getType() const override { return PipelineType::RayTracing; }
    virtual IPipeline* getPipelineInterface() override { return static_cast<IRayTracingPipeline*>(this); }

    // IPipeline interface
    virtual SLANG_NO_THROW const RayTracingPipelineDesc& SLANG_MCALL getDesc() override { return m_desc; }
    virtual SLANG_NO_THROW IShaderProgram* SLANG_MCALL getProgram() override { return m_program.get(); }
};

class VirtualRayTracingPipeline : public RayTracingPipeline
{
public:
    VirtualRayTracingPipeline(Device* device, const RayTracingPipelineDesc& desc);

    // IRayTracingPipeline interface
    virtual SLANG_NO_THROW Result SLANG_MCALL getNativeHandle(NativeHandle* outHandle) override;
};

} // namespace rhi
