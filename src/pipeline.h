#pragma once

#include <slang-rhi.h>

#include "core/common.h"

#include "shader.h"

#include "rhi-shared-fwd.h"
#include "device-child.h"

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

    Pipeline(Device* device);
    virtual ~Pipeline();
    Pipeline(const Pipeline&) = delete;
    Pipeline& operator=(const Pipeline&) = delete;

    /// Identifies this pipeline lifetime in specialization caches, even after
    /// destruction allows another pipeline to reuse its memory address.
    uint64_t getSpecializationCacheId() const { return m_specializationCacheId; }

    virtual PipelineType getType() const = 0;
    virtual bool isVirtual() const { return false; }
    virtual Pipeline* getConcretePipeline() const { return nullptr; }
    virtual void setConcretePipeline(Pipeline* pipeline) {}

    /// Get the IPipeline interface of this pipeline.
    virtual IPipeline* getPipelineInterface() = 0;

    /// Convert an IPipeline interface to its implementation. Returns nullptr if `pipeline` is not a Pipeline.
    static Pipeline* fromInterface(IPipeline* pipeline);

    /// Track this virtual pipeline in the device's set of pending pipelines (see IDevice::preparePipelines).
    /// Called by the device after creating a virtual pipeline. Pipelines requiring specialization are not tracked.
    void trackAsPending();

protected:
    /// Implements getNativeHandle for virtual pipelines: forwards to the concrete pipeline once it is created.
    Result getVirtualNativeHandle(NativeHandle* outHandle);

    /// Remove this pipeline from the device's set of pending pipelines once its concrete pipeline is set.
    /// Called with the device's pipeline resolution mutex held, which serializes it with other setters.
    void untrackAsPending();

private:
    const uint64_t m_specializationCacheId;
    bool m_trackedAsPending = false;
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

    RenderPipeline(Device* device, const RenderPipelineDesc& desc);

    virtual PipelineType getType() const override { return PipelineType::Render; }
    virtual IPipeline* getPipelineInterface() override { return static_cast<IRenderPipeline*>(this); }

    // IPipeline interface
    virtual SLANG_NO_THROW const RenderPipelineDesc& SLANG_MCALL getDesc() override { return m_desc; }
    virtual SLANG_NO_THROW IShaderProgram* SLANG_MCALL getProgram() override { return m_program.get(); }
};

class VirtualRenderPipeline : public RenderPipeline
{
public:
    InternalRefPtr<Pipeline> m_concretePipeline;

    VirtualRenderPipeline(Device* device, const RenderPipelineDesc& desc);

    virtual bool isVirtual() const override { return true; }
    virtual Pipeline* getConcretePipeline() const override { return m_concretePipeline.get(); }
    virtual void setConcretePipeline(Pipeline* pipeline) override;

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

    ComputePipeline(Device* device, const ComputePipelineDesc& desc);

    virtual PipelineType getType() const override { return PipelineType::Compute; }
    virtual IPipeline* getPipelineInterface() override { return static_cast<IComputePipeline*>(this); }

    // IPipeline interface
    virtual SLANG_NO_THROW const ComputePipelineDesc& SLANG_MCALL getDesc() override { return m_desc; }
    virtual SLANG_NO_THROW IShaderProgram* SLANG_MCALL getProgram() override { return m_program.get(); }
};

class VirtualComputePipeline : public ComputePipeline
{
public:
    InternalRefPtr<Pipeline> m_concretePipeline;

    VirtualComputePipeline(Device* device, const ComputePipelineDesc& desc);

    virtual bool isVirtual() const override { return true; }
    virtual Pipeline* getConcretePipeline() const override { return m_concretePipeline.get(); }
    virtual void setConcretePipeline(Pipeline* pipeline) override;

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

    RayTracingPipeline(Device* device, const RayTracingPipelineDesc& desc);

    virtual PipelineType getType() const override { return PipelineType::RayTracing; }
    virtual IPipeline* getPipelineInterface() override { return static_cast<IRayTracingPipeline*>(this); }

    // IPipeline interface
    virtual SLANG_NO_THROW const RayTracingPipelineDesc& SLANG_MCALL getDesc() override { return m_desc; }
    virtual SLANG_NO_THROW IShaderProgram* SLANG_MCALL getProgram() override { return m_program.get(); }
};

class VirtualRayTracingPipeline : public RayTracingPipeline
{
public:
    InternalRefPtr<Pipeline> m_concretePipeline;

    VirtualRayTracingPipeline(Device* device, const RayTracingPipelineDesc& desc);

    virtual bool isVirtual() const override { return true; }
    virtual Pipeline* getConcretePipeline() const override { return m_concretePipeline.get(); }
    virtual void setConcretePipeline(Pipeline* pipeline) override;

    // IRayTracingPipeline interface
    virtual SLANG_NO_THROW Result SLANG_MCALL getNativeHandle(NativeHandle* outHandle) override;
};

} // namespace rhi
