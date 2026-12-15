#pragma once

#include <slang-rhi.h>

#include <span>

namespace rhi {

class CommandList;
class Device;
class Pipeline;

/// Resolves virtual pipelines referenced by a command list.
///
/// Front-end Slang work and cache publication are performed serially. Fully prepared
/// entry-point code generation and supported backend pipeline creation may run concurrently.
Result resolvePipelines(Device* device, CommandList* commandList);

/// Resolves virtual pipelines ahead of their use by a command encoder (see IDevice::preparePipelines).
///
/// Pipelines that are not virtual, are already resolved, or require specialization are ignored.
/// Uses the same serial or parallel strategy as resolvePipelines(). The caller keeps the pipelines alive.
Result preparePipelines(Device* device, std::span<Pipeline* const> pipelines);

} // namespace rhi
