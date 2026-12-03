#pragma once

#include "../rhi-shared.h"
#include "vk-api.h"
#include "vk-descriptor-allocator.h"
#include "vk-device-queue.h"

#include "aftermath.h"

#include "core/common.h"

namespace rhi::vk {

class BackendImpl;
class AdapterImpl;
class DeviceImpl;
class InputLayoutImpl;
class BufferImpl;
class FenceImpl;
class TextureImpl;
class TextureViewImpl;
class SamplerImpl;
class AccelerationStructureImpl;
class MicromapImpl;
class RenderPipelineImpl;
class ComputePipelineImpl;
class RayTracingPipelineImpl;
class ShaderObjectLayoutImpl;
class EntryPointLayout;
class RootShaderObjectLayoutImpl;
class ShaderProgramImpl;
class ShaderTableImpl;
class CommandEncoderImpl;
class CommandBufferImpl;
class CommandQueueImpl;
class QueryPoolImpl;
class ResourceHeapImpl;
struct BindingDataImpl;
struct BindingCache;
class DescriptorSetWriter;
class DescriptorHeapWriter;
class DescriptorHeapManager;
class DescriptorHeapArena;

} // namespace rhi::vk
