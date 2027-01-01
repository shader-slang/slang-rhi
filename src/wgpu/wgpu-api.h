#pragma once

#include <slang-rhi.h>

#include "core/platform.h"

#if !SLANG_WASM
#define WGPU_SKIP_DECLARATIONS
#include <dawn/webgpu.h>
#else
#include <webgpu/webgpu.h>
#include <emscripten.h>
#endif

// clang-format off

#if !SLANG_WASM
#define SLANG_RHI_WGPU_PROCS(x) \
    /* Global procs */ \
    x(CreateInstance) \
    x(GetInstanceFeatures) \
    x(GetInstanceLimits) \
    x(HasInstanceFeature) \
    x(GetProcAddress) \
    /* Procs of Adapter */ \
    x(AdapterCreateDevice) \
    x(AdapterGetFeatures) \
    x(AdapterGetFormatCapabilities) \
    x(AdapterGetInfo) \
    x(AdapterGetInstance) \
    x(AdapterGetLimits) \
    x(AdapterHasFeature) \
    x(AdapterRequestDevice) \
    x(AdapterAddRef) \
    x(AdapterRelease) \
    /* Procs of AdapterInfo */ \
    x(AdapterInfoFreeMembers) \
    /* Procs of AdapterPropertiesMemoryHeaps */ \
    x(AdapterPropertiesMemoryHeapsFreeMembers) \
    /* Procs of AdapterPropertiesSubgroupMatrixConfigs */ \
    x(AdapterPropertiesSubgroupMatrixConfigsFreeMembers) \
    /* Procs of BindGroup */ \
    x(BindGroupSetLabel) \
    x(BindGroupAddRef) \
    x(BindGroupRelease) \
    /* Procs of BindGroupLayout */ \
    x(BindGroupLayoutSetLabel) \
    x(BindGroupLayoutAddRef) \
    x(BindGroupLayoutRelease) \
    /* Procs of Buffer */ \
    x(BufferCreateTexelView) \
    x(BufferDestroy) \
    x(BufferGetConstMappedRange) \
    x(BufferGetMappedRange) \
    x(BufferGetMapState) \
    x(BufferGetSize) \
    x(BufferGetUsage) \
    x(BufferMapAsync) \
    x(BufferReadMappedRange) \
    x(BufferSetLabel) \
    x(BufferUnmap) \
    x(BufferWriteMappedRange) \
    x(BufferAddRef) \
    x(BufferRelease) \
    /* Procs of CommandBuffer */ \
    x(CommandBufferSetLabel) \
    x(CommandBufferAddRef) \
    x(CommandBufferRelease) \
    /* Procs of CommandEncoder */ \
    x(CommandEncoderBeginComputePass) \
    x(CommandEncoderBeginRenderPass) \
    x(CommandEncoderClearBuffer) \
    x(CommandEncoderCopyBufferToBuffer) \
    x(CommandEncoderCopyBufferToTexture) \
    x(CommandEncoderCopyTextureToBuffer) \
    x(CommandEncoderCopyTextureToTexture) \
    x(CommandEncoderFinish) \
    x(CommandEncoderInjectValidationError) \
    x(CommandEncoderInsertDebugMarker) \
    x(CommandEncoderPopDebugGroup) \
    x(CommandEncoderPushDebugGroup) \
    x(CommandEncoderResolveQuerySet) \
    x(CommandEncoderSetLabel) \
    x(CommandEncoderSetResourceUsage) \
    x(CommandEncoderWriteBuffer) \
    x(CommandEncoderWriteTimestamp) \
    x(CommandEncoderAddRef) \
    x(CommandEncoderRelease) \
    /* Procs of ComputePassEncoder */ \
    x(ComputePassEncoderDispatchWorkgroups) \
    x(ComputePassEncoderDispatchWorkgroupsIndirect) \
    x(ComputePassEncoderEnd) \
    x(ComputePassEncoderInsertDebugMarker) \
    x(ComputePassEncoderPopDebugGroup) \
    x(ComputePassEncoderPushDebugGroup) \
    x(ComputePassEncoderSetBindGroup) \
    x(ComputePassEncoderSetImmediates) \
    x(ComputePassEncoderSetLabel) \
    x(ComputePassEncoderSetPipeline) \
    x(ComputePassEncoderSetResourceTable) \
    x(ComputePassEncoderSetResourceUsage) \
    x(ComputePassEncoderWriteTimestamp) \
    x(ComputePassEncoderAddRef) \
    x(ComputePassEncoderRelease) \
    /* Procs of ComputePipeline */ \
    x(ComputePipelineGetBindGroupLayout) \
    x(ComputePipelineSetLabel) \
    x(ComputePipelineAddRef) \
    x(ComputePipelineRelease) \
    /* Procs of DawnDrmFormatCapabilities */ \
    x(DawnDrmFormatCapabilitiesFreeMembers) \
    /* Procs of Device */ \
    x(DeviceCreateBindGroup) \
    x(DeviceCreateBindGroupLayout) \
    x(DeviceCreateBuffer) \
    x(DeviceCreateCommandEncoder) \
    x(DeviceCreateComputePipeline) \
    x(DeviceCreateComputePipelineAsync) \
    x(DeviceCreateErrorBuffer) \
    x(DeviceCreateErrorComputePipeline) \
    x(DeviceCreateErrorExternalTexture) \
    x(DeviceCreateErrorRenderPipeline) \
    x(DeviceCreateErrorShaderModule) \
    x(DeviceCreateErrorTexture) \
    x(DeviceCreateExternalTexture) \
    x(DeviceCreatePipelineLayout) \
    x(DeviceCreateQuerySet) \
    x(DeviceCreateRenderBundleEncoder) \
    x(DeviceCreateRenderPipeline) \
    x(DeviceCreateRenderPipelineAsync) \
    x(DeviceCreateResourceTable) \
    x(DeviceCreateSampler) \
    x(DeviceCreateShaderModule) \
    x(DeviceCreateTexture) \
    x(DeviceDestroy) \
    x(DeviceForceLoss) \
    x(DeviceGetAdapter) \
    x(DeviceGetAdapterInfo) \
    x(DeviceGetAHardwareBufferProperties) \
    x(DeviceGetFeatures) \
    x(DeviceGetLimits) \
    x(DeviceGetLostFuture) \
    x(DeviceGetQueue) \
    x(DeviceHasFeature) \
    x(DeviceImportSharedBufferMemory) \
    x(DeviceImportSharedFence) \
    x(DeviceImportSharedTextureMemory) \
    x(DeviceInjectError) \
    x(DevicePopErrorScope) \
    x(DevicePushErrorScope) \
    x(DeviceSetLabel) \
    x(DeviceSetLoggingCallback) \
    x(DeviceTick) \
    x(DeviceValidateTextureDescriptor) \
    x(DeviceAddRef) \
    x(DeviceRelease) \
    /* Procs of ExternalTexture */ \
    x(ExternalTextureDestroy) \
    x(ExternalTextureExpire) \
    x(ExternalTextureRefresh) \
    x(ExternalTextureSetLabel) \
    x(ExternalTextureAddRef) \
    x(ExternalTextureRelease) \
    /* Procs of Instance */ \
    x(InstanceCreateSurface) \
    x(InstanceGetWGSLLanguageFeatures) \
    x(InstanceHasWGSLLanguageFeature) \
    x(InstanceProcessEvents) \
    x(InstanceRequestAdapter) \
    x(InstanceWaitAny) \
    x(InstanceAddRef) \
    x(InstanceRelease) \
    /* Procs of PipelineLayout */ \
    x(PipelineLayoutSetLabel) \
    x(PipelineLayoutAddRef) \
    x(PipelineLayoutRelease) \
    /* Procs of QuerySet */ \
    x(QuerySetDestroy) \
    x(QuerySetGetCount) \
    x(QuerySetGetType) \
    x(QuerySetSetLabel) \
    x(QuerySetAddRef) \
    x(QuerySetRelease) \
    /* Procs of Queue */ \
    x(QueueCopyExternalTextureForBrowser) \
    x(QueueCopyTextureForBrowser) \
    x(QueueOnSubmittedWorkDone) \
    x(QueueSetLabel) \
    x(QueueSubmit) \
    x(QueueWriteBuffer) \
    x(QueueWriteTexture) \
    x(QueueAddRef) \
    x(QueueRelease) \
    /* Procs of RenderBundle */ \
    x(RenderBundleSetLabel) \
    x(RenderBundleAddRef) \
    x(RenderBundleRelease) \
    /* Procs of RenderBundleEncoder */ \
    x(RenderBundleEncoderDraw) \
    x(RenderBundleEncoderDrawIndexed) \
    x(RenderBundleEncoderDrawIndexedIndirect) \
    x(RenderBundleEncoderDrawIndirect) \
    x(RenderBundleEncoderFinish) \
    x(RenderBundleEncoderInsertDebugMarker) \
    x(RenderBundleEncoderPopDebugGroup) \
    x(RenderBundleEncoderPushDebugGroup) \
    x(RenderBundleEncoderSetBindGroup) \
    x(RenderBundleEncoderSetImmediates) \
    x(RenderBundleEncoderSetIndexBuffer) \
    x(RenderBundleEncoderSetLabel) \
    x(RenderBundleEncoderSetPipeline) \
    x(RenderBundleEncoderSetVertexBuffer) \
    x(RenderBundleEncoderAddRef) \
    x(RenderBundleEncoderRelease) \
    /* Procs of RenderPassEncoder */ \
    x(RenderPassEncoderBeginOcclusionQuery) \
    x(RenderPassEncoderDraw) \
    x(RenderPassEncoderDrawIndexed) \
    x(RenderPassEncoderDrawIndexedIndirect) \
    x(RenderPassEncoderDrawIndirect) \
    x(RenderPassEncoderEnd) \
    x(RenderPassEncoderEndOcclusionQuery) \
    x(RenderPassEncoderExecuteBundles) \
    x(RenderPassEncoderInsertDebugMarker) \
    x(RenderPassEncoderMultiDrawIndexedIndirect) \
    x(RenderPassEncoderMultiDrawIndirect) \
    x(RenderPassEncoderPixelLocalStorageBarrier) \
    x(RenderPassEncoderPopDebugGroup) \
    x(RenderPassEncoderPushDebugGroup) \
    x(RenderPassEncoderSetBindGroup) \
    x(RenderPassEncoderSetBlendConstant) \
    x(RenderPassEncoderSetImmediates) \
    x(RenderPassEncoderSetIndexBuffer) \
    x(RenderPassEncoderSetLabel) \
    x(RenderPassEncoderSetPipeline) \
    x(RenderPassEncoderSetResourceTable) \
    x(RenderPassEncoderSetScissorRect) \
    x(RenderPassEncoderSetStencilReference) \
    x(RenderPassEncoderSetVertexBuffer) \
    x(RenderPassEncoderSetViewport) \
    x(RenderPassEncoderWriteTimestamp) \
    x(RenderPassEncoderAddRef) \
    x(RenderPassEncoderRelease) \
    /* Procs of RenderPipeline */ \
    x(RenderPipelineGetBindGroupLayout) \
    x(RenderPipelineSetLabel) \
    x(RenderPipelineAddRef) \
    x(RenderPipelineRelease) \
    /* Procs of ResourceTable */ \
    x(ResourceTableDestroy) \
    x(ResourceTableGetSize) \
    x(ResourceTableInsert) \
    x(ResourceTableRemove) \
    x(ResourceTableSetLabel) \
    x(ResourceTableSetResourceUsage) \
    x(ResourceTableUpdate) \
    x(ResourceTableAddRef) \
    x(ResourceTableRelease) \
    /* Procs of Sampler */ \
    x(SamplerSetLabel) \
    x(SamplerAddRef) \
    x(SamplerRelease) \
    /* Procs of ShaderModule */ \
    x(ShaderModuleGetCompilationInfo) \
    x(ShaderModuleSetLabel) \
    x(ShaderModuleAddRef) \
    x(ShaderModuleRelease) \
    /* Procs of SharedBufferMemory */ \
    x(SharedBufferMemoryBeginAccess) \
    x(SharedBufferMemoryCreateBuffer) \
    x(SharedBufferMemoryEndAccess) \
    x(SharedBufferMemoryGetProperties) \
    x(SharedBufferMemoryIsDeviceLost) \
    x(SharedBufferMemorySetLabel) \
    x(SharedBufferMemoryAddRef) \
    x(SharedBufferMemoryRelease) \
    /* Procs of SharedBufferMemoryEndAccessState */ \
    x(SharedBufferMemoryEndAccessStateFreeMembers) \
    /* Procs of SharedFence */ \
    x(SharedFenceExportInfo) \
    x(SharedFenceSetLabel) \
    x(SharedFenceAddRef) \
    x(SharedFenceRelease) \
    /* Procs of SharedTextureMemory */ \
    x(SharedTextureMemoryBeginAccess) \
    x(SharedTextureMemoryCreateTexture) \
    x(SharedTextureMemoryEndAccess) \
    x(SharedTextureMemoryGetProperties) \
    x(SharedTextureMemoryIsDeviceLost) \
    x(SharedTextureMemorySetLabel) \
    x(SharedTextureMemoryAddRef) \
    x(SharedTextureMemoryRelease) \
    /* Procs of SharedTextureMemoryEndAccessState */ \
    x(SharedTextureMemoryEndAccessStateFreeMembers) \
    /* Procs of SupportedFeatures */ \
    x(SupportedFeaturesFreeMembers) \
    /* Procs of SupportedInstanceFeatures */ \
    x(SupportedInstanceFeaturesFreeMembers) \
    /* Procs of SupportedWGSLLanguageFeatures */ \
    x(SupportedWGSLLanguageFeaturesFreeMembers) \
    /* Procs of Surface */ \
    x(SurfaceConfigure) \
    x(SurfaceGetCapabilities) \
    x(SurfaceGetCurrentTexture) \
    x(SurfacePresent) \
    x(SurfaceSetLabel) \
    x(SurfaceUnconfigure) \
    x(SurfaceAddRef) \
    x(SurfaceRelease) \
    /* Procs of SurfaceCapabilities */ \
    x(SurfaceCapabilitiesFreeMembers) \
    /* Procs of TexelBufferView */ \
    x(TexelBufferViewSetLabel) \
    x(TexelBufferViewAddRef) \
    x(TexelBufferViewRelease) \
    /* Procs of Texture */ \
    x(TextureCreateErrorView) \
    x(TextureCreateView) \
    x(TextureDestroy) \
    x(TextureGetDepthOrArrayLayers) \
    x(TextureGetDimension) \
    x(TextureGetFormat) \
    x(TextureGetHeight) \
    x(TextureGetMipLevelCount) \
    x(TextureGetSampleCount) \
    x(TextureGetTextureBindingViewDimension) \
    x(TextureGetUsage) \
    x(TextureGetWidth) \
    x(TextureSetLabel) \
    x(TextureSetOwnershipForMemoryDump) \
    x(TextureAddRef) \
    x(TextureRelease) \
    /* Procs of TextureView */ \
    x(TextureViewSetLabel) \
    x(TextureViewAddRef) \
    x(TextureViewRelease)

#else
#define SLANG_RHI_WGPU_PROCS(x) \
    /* Global procs */ \
    x(CreateInstance) \
    x(GetInstanceFeatures) \
    x(GetInstanceLimits) \
    x(HasInstanceFeature) \
    x(GetProcAddress) \
    /* Procs of Adapter */ \
    x(AdapterGetFeatures) \
    x(AdapterGetInfo) \
    x(AdapterGetLimits) \
    x(AdapterHasFeature) \
    x(AdapterRequestDevice) \
    x(AdapterAddRef) \
    x(AdapterRelease) \
    /* Procs of AdapterInfo */ \
    x(AdapterInfoFreeMembers) \
    /* Procs of BindGroup */ \
    x(BindGroupSetLabel) \
    x(BindGroupAddRef) \
    x(BindGroupRelease) \
    /* Procs of BindGroupLayout */ \
    x(BindGroupLayoutSetLabel) \
    x(BindGroupLayoutAddRef) \
    x(BindGroupLayoutRelease) \
    /* Procs of Buffer */ \
    x(BufferDestroy) \
    x(BufferGetConstMappedRange) \
    x(BufferGetMappedRange) \
    x(BufferGetMapState) \
    x(BufferGetSize) \
    x(BufferGetUsage) \
    x(BufferMapAsync) \
    x(BufferReadMappedRange) \
    x(BufferSetLabel) \
    x(BufferUnmap) \
    x(BufferWriteMappedRange) \
    x(BufferAddRef) \
    x(BufferRelease) \
    /* Procs of CommandBuffer */ \
    x(CommandBufferSetLabel) \
    x(CommandBufferAddRef) \
    x(CommandBufferRelease) \
    /* Procs of CommandEncoder */ \
    x(CommandEncoderBeginComputePass) \
    x(CommandEncoderBeginRenderPass) \
    x(CommandEncoderClearBuffer) \
    x(CommandEncoderCopyBufferToBuffer) \
    x(CommandEncoderCopyBufferToTexture) \
    x(CommandEncoderCopyTextureToBuffer) \
    x(CommandEncoderCopyTextureToTexture) \
    x(CommandEncoderFinish) \
    x(CommandEncoderInsertDebugMarker) \
    x(CommandEncoderPopDebugGroup) \
    x(CommandEncoderPushDebugGroup) \
    x(CommandEncoderResolveQuerySet) \
    x(CommandEncoderSetLabel) \
    x(CommandEncoderWriteTimestamp) \
    x(CommandEncoderAddRef) \
    x(CommandEncoderRelease) \
    /* Procs of ComputePassEncoder */ \
    x(ComputePassEncoderDispatchWorkgroups) \
    x(ComputePassEncoderDispatchWorkgroupsIndirect) \
    x(ComputePassEncoderEnd) \
    x(ComputePassEncoderInsertDebugMarker) \
    x(ComputePassEncoderPopDebugGroup) \
    x(ComputePassEncoderPushDebugGroup) \
    x(ComputePassEncoderSetBindGroup) \
    x(ComputePassEncoderSetLabel) \
    x(ComputePassEncoderSetPipeline) \
    x(ComputePassEncoderWriteTimestamp) \
    x(ComputePassEncoderAddRef) \
    x(ComputePassEncoderRelease) \
    /* Procs of ComputePipeline */ \
    x(ComputePipelineGetBindGroupLayout) \
    x(ComputePipelineSetLabel) \
    x(ComputePipelineAddRef) \
    x(ComputePipelineRelease) \
    /* Procs of Device */ \
    x(DeviceCreateBindGroup) \
    x(DeviceCreateBindGroupLayout) \
    x(DeviceCreateBuffer) \
    x(DeviceCreateCommandEncoder) \
    x(DeviceCreateComputePipeline) \
    x(DeviceCreateComputePipelineAsync) \
    x(DeviceCreatePipelineLayout) \
    x(DeviceCreateQuerySet) \
    x(DeviceCreateRenderBundleEncoder) \
    x(DeviceCreateRenderPipeline) \
    x(DeviceCreateRenderPipelineAsync) \
    x(DeviceCreateSampler) \
    x(DeviceCreateShaderModule) \
    x(DeviceCreateTexture) \
    x(DeviceDestroy) \
    x(DeviceGetAdapterInfo) \
    x(DeviceGetFeatures) \
    x(DeviceGetLimits) \
    x(DeviceGetLostFuture) \
    x(DeviceGetQueue) \
    x(DeviceHasFeature) \
    x(DevicePopErrorScope) \
    x(DevicePushErrorScope) \
    x(DeviceSetLabel) \
    x(DeviceAddRef) \
    x(DeviceRelease) \
    /* Procs of Instance */ \
    x(InstanceCreateSurface) \
    x(InstanceGetWGSLLanguageFeatures) \
    x(InstanceHasWGSLLanguageFeature) \
    x(InstanceProcessEvents) \
    x(InstanceRequestAdapter) \
    x(InstanceWaitAny) \
    x(InstanceAddRef) \
    x(InstanceRelease) \
    /* Procs of PipelineLayout */ \
    x(PipelineLayoutSetLabel) \
    x(PipelineLayoutAddRef) \
    x(PipelineLayoutRelease) \
    /* Procs of QuerySet */ \
    x(QuerySetDestroy) \
    x(QuerySetGetCount) \
    x(QuerySetGetType) \
    x(QuerySetSetLabel) \
    x(QuerySetAddRef) \
    x(QuerySetRelease) \
    /* Procs of Queue */ \
    x(QueueOnSubmittedWorkDone) \
    x(QueueSetLabel) \
    x(QueueSubmit) \
    x(QueueWriteBuffer) \
    x(QueueWriteTexture) \
    x(QueueAddRef) \
    x(QueueRelease) \
    /* Procs of RenderBundle */ \
    x(RenderBundleSetLabel) \
    x(RenderBundleAddRef) \
    x(RenderBundleRelease) \
    /* Procs of RenderBundleEncoder */ \
    x(RenderBundleEncoderDraw) \
    x(RenderBundleEncoderDrawIndexed) \
    x(RenderBundleEncoderDrawIndexedIndirect) \
    x(RenderBundleEncoderDrawIndirect) \
    x(RenderBundleEncoderFinish) \
    x(RenderBundleEncoderInsertDebugMarker) \
    x(RenderBundleEncoderPopDebugGroup) \
    x(RenderBundleEncoderPushDebugGroup) \
    x(RenderBundleEncoderSetBindGroup) \
    x(RenderBundleEncoderSetIndexBuffer) \
    x(RenderBundleEncoderSetLabel) \
    x(RenderBundleEncoderSetPipeline) \
    x(RenderBundleEncoderSetVertexBuffer) \
    x(RenderBundleEncoderAddRef) \
    x(RenderBundleEncoderRelease) \
    /* Procs of RenderPassEncoder */ \
    x(RenderPassEncoderBeginOcclusionQuery) \
    x(RenderPassEncoderDraw) \
    x(RenderPassEncoderDrawIndexed) \
    x(RenderPassEncoderDrawIndexedIndirect) \
    x(RenderPassEncoderDrawIndirect) \
    x(RenderPassEncoderEnd) \
    x(RenderPassEncoderEndOcclusionQuery) \
    x(RenderPassEncoderExecuteBundles) \
    x(RenderPassEncoderInsertDebugMarker) \
    x(RenderPassEncoderPopDebugGroup) \
    x(RenderPassEncoderPushDebugGroup) \
    x(RenderPassEncoderSetBindGroup) \
    x(RenderPassEncoderSetBlendConstant) \
    x(RenderPassEncoderSetIndexBuffer) \
    x(RenderPassEncoderSetLabel) \
    x(RenderPassEncoderSetPipeline) \
    x(RenderPassEncoderSetScissorRect) \
    x(RenderPassEncoderSetStencilReference) \
    x(RenderPassEncoderSetVertexBuffer) \
    x(RenderPassEncoderSetViewport) \
    x(RenderPassEncoderWriteTimestamp) \
    x(RenderPassEncoderAddRef) \
    x(RenderPassEncoderRelease) \
    /* Procs of RenderPipeline */ \
    x(RenderPipelineGetBindGroupLayout) \
    x(RenderPipelineSetLabel) \
    x(RenderPipelineAddRef) \
    x(RenderPipelineRelease) \
    /* Procs of Sampler */ \
    x(SamplerSetLabel) \
    x(SamplerAddRef) \
    x(SamplerRelease) \
    /* Procs of ShaderModule */ \
    x(ShaderModuleGetCompilationInfo) \
    x(ShaderModuleSetLabel) \
    x(ShaderModuleAddRef) \
    x(ShaderModuleRelease) \
    /* Procs of SupportedFeatures */ \
    x(SupportedFeaturesFreeMembers) \
    /* Procs of SupportedInstanceFeatures */ \
    x(SupportedInstanceFeaturesFreeMembers) \
    /* Procs of SupportedWGSLLanguageFeatures */ \
    x(SupportedWGSLLanguageFeaturesFreeMembers) \
    /* Procs of Surface */ \
    x(SurfaceConfigure) \
    x(SurfaceGetCapabilities) \
    x(SurfaceGetCurrentTexture) \
    x(SurfacePresent) \
    x(SurfaceSetLabel) \
    x(SurfaceUnconfigure) \
    x(SurfaceAddRef) \
    x(SurfaceRelease) \
    /* Procs of SurfaceCapabilities */ \
    x(SurfaceCapabilitiesFreeMembers) \
    /* Procs of Texture */ \
    x(TextureCreateView) \
    x(TextureDestroy) \
    x(TextureGetDepthOrArrayLayers) \
    x(TextureGetDimension) \
    x(TextureGetFormat) \
    x(TextureGetHeight) \
    x(TextureGetMipLevelCount) \
    x(TextureGetSampleCount) \
    x(TextureGetUsage) \
    x(TextureGetWidth) \
    x(TextureSetLabel) \
    x(TextureAddRef) \
    x(TextureRelease) \
    /* Procs of TextureView */ \
    x(TextureViewSetLabel) \
    x(TextureViewAddRef) \
    x(TextureViewRelease)

#endif

// clang-format on

namespace rhi::wgpu {

struct API
{
#if !SLANG_WASM
    SharedLibraryHandle m_module = nullptr;
#endif

    ~API();

    Result init();

#define WGPU_DECLARE_PROC(name) WGPUProc##name wgpu##name;
    SLANG_RHI_WGPU_PROCS(WGPU_DECLARE_PROC)
#undef WGPU_DECLARE_PROC
};

} // namespace rhi::wgpu
