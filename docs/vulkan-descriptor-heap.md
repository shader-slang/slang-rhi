# Vulkan descriptor heap support — design and implementation plan

Status: **implemented (experimental, opt-in).** Phases 0–7 are done: a device with descriptor heaps enabled binds all programs through the heaps, including bindless handles, and reports `Feature::DescriptorHeap`. User documentation is in [api.md](api.md#vulkan-descriptor-heaps). Open items are listed in section 0.

This document plans opt-in support for `VK_EXT_descriptor_heap` in the Vulkan backend. The existing descriptor set path remains the default and is kept fully functional.

## 0. Current state (2026-12-03)

This section is the starting point for picking the work up again. The rest of the document is the design and the detailed results.

### Where the work is

- **Branch:** `dev/skallweit/vulkan-descriptor-heaps`, rebased on `main` (#1004) and pushed to `origin`. No pull request yet.
- Commits are listed by subject, oldest first, because rebases change the hashes:

| Commit | Content |
|---|---|
| Add Vulkan descriptor heap plan and Phase 0 verification spike | This plan and the Phase 0 spike (`tools/vk-descriptor-heap-spike`). |
| Vulkan: batch descriptor set writes per bind (heap plan Phase 1) | `DescriptorSetWriter` (one `vkUpdateDescriptorSets` per bind, merged array writes), layout lowering split, `benchmark-command-descriptors`. |
| D3D12, Vulkan: allocate binding resource-state arrays on demand | Resource-state arrays allocated on demand instead of 1024 entries per bind. |
| D3D12: fix shader-visible descriptor exhaustion in the command buffer arena | 1024-descriptor arena chunks and a clean failure on heap exhaustion (the new benchmark crashed D3D12 runs). |
| ShaderCursor: cache type information for repeated element and field access | Cached type information for repeated element and field access. |
| Create structured buffer sub-objects on demand | `getObject()` on an empty slot no longer crashes (also in the debug layer). |
| Record the current state of the descriptor heap work in the plan | This "current state" section. |
| Vulkan: opt-in descriptor heap device setup (heap plan Phase 2) | Opt-in device setup, `DescriptorHeap`, `DescriptorHeapArena`, `-vk-descriptor-heap` test option. |
| Vulkan: cache descriptor heap descriptors on resources (heap plan Phase 3) | Descriptor bytes cached on buffers, texture views, samplers and acceleration structures. |
| Update the descriptor heap plan's current state after the branch rename | This section, commits listed by subject. |
| Vulkan: bind compute programs through descriptor heaps (heap plan Phase 4) | Heap lowering of layouts, `DescriptorHeapWriter`, push data, heap pipelines for compute, bindless heap regions, new tests. |
| Vulkan: bind render programs through descriptor heaps (heap plan Phase 5) | Heap render pipelines, `vulkan-descriptor-heap-compute-and-render`. |
| Vulkan: bind ray tracing programs through descriptor heaps (heap plan Phase 5) | Heap ray tracing pipelines; they bypass the pipeline cache. |
| Vulkan: make the descriptor heap binding model device-wide (heap plan Phase 6) | Per-program choice removed; no descriptor sets or set layouts in heap mode. |
| Vulkan: add Feature::DescriptorHeap, heap-mode CI step and docs (heap plan Phase 7) | `Feature::DescriptorHeap`, CI step, benchmarks, `api.md`. |

- **The commits split into two kinds:**
  - The plan, the Phase 1–4 commits and the updates of this section belong to the heap work.
  - The resource-state, D3D12 descriptor exhaustion, `ShaderCursor` and structured buffer sub-object commits are backend-independent CPU and memory fixes found while measuring Phase 1 (section 4, Phase 1, "Consequences for the plan"). They do not depend on the heap work and could go into `main` as separate pull requests.

### Phase status

| Phase | Status |
|---|---|
| 0 — Verification spike | Done on NVIDIA (section 7). Not yet run on RADV, ANV or AMD Windows. |
| 1 — Refactor, no behaviour change | Done. The builder was templated on the writer in Phase 4. |
| 2 — Device plumbing | Done (see the Phase 2 status in section 4). |
| 3 — Descriptor bytes | Done (see the Phase 3 status in section 4). |
| 4 — Compute in heap mode | Done, including the mapping part of bindless step A (see the Phase 4 status in section 4). |
| 5 — Graphics and ray tracing | Done. Ray tracing pipelines in heap mode bypass the pipeline cache (driver issue, see open items). |
| 6 — Bindless, step A | Done (heap regions and mappings in Phase 4, descriptor set removed in heap mode afterwards). |
| 7 — Hardening and documentation | Done: `Feature::DescriptorHeap`, CI step, benchmarks, `api.md` (see the Phase 7 status in section 4). |

### Measured so far (NVIDIA TITAN RTX, driver 617.42)

- **Heap mode will not save much CPU on this driver.** The descriptor work it replaces is under 10% of a descriptor-heavy dispatch; its value is the simpler binding model, D3D12 alignment and direct heap indexing.
- **The shared-code fixes were the larger CPU wins.** `benchmark-command-descriptors` (10 submits of 1,000 dispatches, 65 descriptors each) went from about 275 ms to about 106 ms on Vulkan. Each step was measured with alternating runs against the commit before it; runs on different days are not directly comparable.
- **The resource-state change cut about 600 MB of peak committed memory** on the 20,000-bind benchmarks.
- **Heap mode vs descriptor sets (Phase 4, compute):** `benchmark-command` 48 vs 51 ms (−6%), `benchmark-command-descriptors` 115 vs 109 ms (+5%); medians of 7 alternating runs, Release.
- **Heap mode vs descriptor sets (Phase 7, device-wide heap mode):** `benchmark-command` 52 vs 56 ms (−7%), `benchmark-command-descriptors` 121 vs 117 ms (+3%); medians of 9 alternating runs, Release, same executable with and without `-vk-descriptor-heap`.

### Open items

Not started, roughly in priority order:

1. **Check the CI step on the runners.** The new heap-mode step fails if a runner's NVIDIA driver does not support `VK_EXT_descriptor_heap`; the runners' driver versions are not known yet.
2. **Ray tracing pipeline binaries fail in heap mode.** Creating a heap-mode ray tracing pipeline from pipeline binaries (the persistent pipeline cache) returns `VK_ERROR_INITIALIZATION_FAILED` on NVIDIA 617.42, without a validation error. The same flags at load and capture time do not help. Descriptor set mode and heap-mode compute and render pipelines work. Heap-mode ray tracing pipelines therefore bypass the cache, and `pipeline-cache-ray-tracing*` skip with `-vk-descriptor-heap`. Not reported to NVIDIA yet; needs a standalone repro (the spike could be extended).
3. **Heap-mode binding of descriptor-heavy programs is 3–5% slower** than descriptor sets (see the measurements). A likely cause is the per-descriptor lookup of the cached bytes in `BufferImpl::getHeapDescriptor` (a map keyed by type, format and range), where the descriptor set writer only stores the buffer handle. Not profiled yet.
4. **Run the spike on other drivers:** RADV and ANV (Q2: shared slot stride with their descriptor sizes; Q5c/d: acceleration structures), and AMD Windows if available. Also re-run the Phase 1 benchmarks there.
5. **Acceleration structures with direct heap indexing are blocked** (section 7.1):
   - A comment with the Phase 0 data for shader-slang/slang#10671 was drafted but **not posted**.
   - The NVIDIA driver failure of the descriptor-typed form is **not reported yet**.
6. **Matrix rows through `ShaderCursor`** (`cursor["m"][i]`) all get the same uniform offset, because Slang reports a uniform element stride of 0 for matrices. Writing `m[1]` through a cursor overwrites row 0. Pre-existing, not fixed.
7. **`ShaderObject::finalize()` never sets `m_finalized`**, so `isFinalized()` is always false. Pre-existing, not fixed.
8. **Per-submit descriptor limit (D3D12 and Vulkan heap mode):** finished command buffers release their descriptors only at the next submit or `waitOnHost`, so command buffers recorded in between share the 1M heap (about 15K binds of 66 descriptors). Retiring finished command buffers when the heap runs out would lift it; needs a thread-safety review of queue retirement.
9. **D3D12 vs Vulkan layout difference:** D3D12 layouts have no sub-object ranges for global structured buffers. So `getObject()` returns null there and polymorphic structured buffers via `getObject()` cannot work on D3D12.

### How to reproduce the measurements

- **Benchmarks:** Release build, `slang-rhi-tests -select-devices=vulkan,d3d12 -tc=benchmark-command.vulkan` (or `benchmark-command-descriptors.<device>`).
  - Single runs vary by about ±5%. Compare by alternating runs of an old and a new executable (copy the old `slang-rhi-tests.exe` next to the new one; it shares the DLLs) and take medians.
  - Add `-memory-report` for peak memory.
- **CPU profile:** Superluminal command line on a RelWithDebInfo build. Capturing needs an elevated prompt (`Start-Process -Verb RunAs` triggers a UAC prompt):

  ```powershell
  & "C:\Program Files\Superluminal\Performance\SuperluminalCmd.exe" run windows --resolve --capture-dir C:\temp\slang-rhi-captures `
    --working-dir <build>\RelWithDebInfo <build>\RelWithDebInfo\slang-rhi-tests.exe -select-devices=vulkan -tc=benchmark-command-descriptors.vulkan
  ```

- **Validation:** Debug builds enable the Vulkan validation layer and the D3D12 debug layer in tests.
  - Run `slang-rhi-tests -select-devices=vulkan` and `-select-devices=d3d12` in Debug before committing binding changes.
  - Also run the full Release suite on all devices; the new benchmark initially broke D3D12 and WebGPU because only Vulkan had been run.
- **Phase 0 spike:** `tools/vk-descriptor-heap-spike/build.sh`, then `out/spike --shader-dir out [--as-variant raw|desc-sizeof|desc-unified]`. Needs a Vulkan SDK with headers 1.4.340 or later.

## 1. Goals and non-goals

Goals:

- Add a descriptor heap binding model to the Vulkan backend, selectable per device at creation time.
- Reduce CPU cost per draw/dispatch compared to the current descriptor set path. Phase 1 measurements on NVIDIA put the replaceable descriptor work at about 10% of a descriptor-heavy dispatch (see Phase 1), so the main value is the simpler binding model, alignment with D3D12, and direct heap indexing, more than raw CPU savings.
- Bring the Vulkan binding model in line with the D3D12 backend (one global heap, per-command-buffer linear allocation of descriptor tables).
- Keep the public API unchanged apart from the opt-in switch. Shaders, shader objects and `DescriptorHandle` semantics stay the same from the application's point of view.

Non-goals (for the initial work):

- Removing or deprecating the descriptor set path.
- Mixing both models on one device or per pipeline.
- Per-shader-record bindings for ray tracing (possible later, see D9).
- `VK_EXT_shader_object` (not used by the backend today), secondary command buffers (not used).

## 2. Background

### 2.1 Current Vulkan binding path

- Layouts: [vk-shader-object-layout.cpp](../src/vulkan/vk-shader-object-layout.cpp) builds one `VkDescriptorSetLayout` per set and one `VkPipelineLayout` per program. Push constant ranges are packed back to back. The bindless set layout is appended last (`_init`, around line 795) under the assumption that Slang places it directly after the reflected sets.
- Binding: [vk-shader-object.cpp](../src/vulkan/vk-shader-object.cpp) rebuilds `BindingDataImpl` on every draw/dispatch. It allocates descriptor sets from per-command-buffer pools ([vk-descriptor-allocator.cpp](../src/vulkan/vk-descriptor-allocator.cpp)), writes each descriptor with a separate `vkUpdateDescriptorSets` call (`writeDescriptor`, line 16), and uploads uniform data to transient UBOs.
- Recording: `CommandRecorder::setBindings` ([vk-command.cpp](../src/vulkan/vk-command.cpp), around line 1735) calls `vkCmdPushConstants` per range and `vkCmdBindDescriptorSets` once.
- Bindless: [vk-bindless-descriptor-set.cpp](../src/vulkan/vk-bindless-descriptor-set.cpp) holds one device-wide `UPDATE_AFTER_BIND` set: binding 0 samplers, binding 1 combined image samplers, binding 2 a `MUTABLE_EXT` array of buffers, textures and acceleration structures.
- Synthetic resources ([synthetic-bindings.md](synthetic-bindings.md)) require their own sets and may introduce empty gap sets.

The D3D12 backend already uses the target shape: one shader-visible heap ([d3d12-descriptor-heap.h](../src/d3d12/d3d12-descriptor-heap.h), `GPUDescriptorHeap` + per-command-buffer `GPUDescriptorArena`), descriptors copied from cached CPU descriptors, and descriptor tables set as root parameters.

### 2.2 The extension, as far as this design is concerned

- One resource heap and one sampler heap, each a buffer bound by device address with `vkCmdBindResourceHeapEXT` / `vkCmdBindSamplerHeapEXT`. Rebinding heaps may be expensive on some implementations, so the heaps should be bound once and kept.
- Each heap has an implementation-reserved range that the application must back but never touch.
- Descriptors are opaque bytes written to host memory with `vkWriteResourceDescriptorsEXT` / `vkWriteSamplerDescriptorsEXT` from create-info style structs (no `VkImageView`/`VkSampler` objects needed). The application copies them into heap memory.
- Descriptor size upper bounds: sampler 32, image 64, buffer 128 bytes; all are powers of two, and alignment is `min(base, size)`.
- Pipelines are created with `VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT` and a **NULL** pipeline layout. Set/binding SPIR-V is mapped with `VkShaderDescriptorSetAndBindingMappingInfoEXT` chained to each stage.
- Mapping formula for `HEAP_WITH_PUSH_INDEX`: `offset = heapOffset + pushIndex * heapIndexStride + shaderIndex * heapArrayStride`, where `shaderIndex = (binding - firstBinding) + arrayIndex`. Shader arrays therefore **do not** shift later bindings in a multi-binding mapping entry. Overlapping mapping entries are invalid, and every set/binding declared in the shader must be mapped.
- Push data (`vkCmdPushDataEXT`, at least 256 bytes, at least 512 recommended) replaces push constants. It is visible to shaders through the `PushConstant` storage class.
- `SPV_EXT_descriptor_heap` adds the `ResourceHeapEXT` / `SamplerHeapEXT` built-ins for direct heap indexing (the SM6.6 `ResourceDescriptorHeap` equivalent).
- The proposal notes, after release, that storing arbitrary non-descriptor data in heap memory does not work on some implementations; a KHR version is planned to fix that.

### 2.3 Ecosystem status (as of 2026-12)

- **Headers:** introduced in 1.4.340. We fetch 1.4.347.
- **Validation layers:** supported since SDK 1.4.341; GPU-AV support since about SDK 1.4.357.
- **Drivers:**
  - NVIDIA: shipping (R595 and later; 610 and later per NVIDIA's blog).
  - Mesa: RADV and ANV enabled by default from 26.2; lavapipe also has it.
  - AMD Windows: reportedly supported, not verified.
  - Not available: NVK and Turnip (open MRs), MoltenVK, Arm, Qualcomm proprietary.
- **Slang:** `-capability spvDescriptorHeapEXT` (since v2026.4; we use 2026.22) lowers `DescriptorHandle` / `ResourceDescriptorHeap` to `SPV_EXT_descriptor_heap`.
  - Handles become `uint2`: `.x` is the resource or sampler heap index, `.y` the sampler index for combined handles.
  - Stride options: `-spirv-resource-heap-stride`, `-spirv-sampler-heap-stride`, `-spirv-unified-descriptor-heap-stride`.
  - Open Slang bugs that matter here: #14541 (matrices in heap `ConstantBuffer` on NVIDIA) and #13022 (arrays of structs in heap `ConstantBuffer`).
  - Without the capability, Slang places `__slang_resource_heap` in the set given by `-bindless-space-index` (default: the first free set), which can be queried with `ProgramLayout::getBindlessSpaceIndex()`.

## 3. Key design decisions

### D1. Opt-in per device

The binding model is chosen when the device is created and never changes. Mixing both models on one device would give bindless handles two meanings and require two lowerings for every layout.

```cpp
struct VulkanDeviceExtendedDesc
{
    ...
    /// Use VK_EXT_descriptor_heap for resource binding if supported.
    /// Falls back to descriptor sets if the extension is not available.
    bool enableDescriptorHeap = false;
};
```

- If the extension is requested but unsupported, the device falls back to descriptor sets and logs a warning.
- The model in use is queryable so applications and tests can check it: devices that bind through heaps report `Feature::DescriptorHeap` (added in Phase 7).
- `DeviceImpl` stores `m_bindingModel` and creates only that model's infrastructure:
  - descriptor set mode: `DescriptorSetAllocator`s and the bindless `VkDescriptorSet`;
  - heap mode: a `DescriptorHeapManager`.

### D2. Heap organisation: one uniform slot size, absolute indices

- **Resource heap:** a sequence of fixed-size slots with stride `S = max(imageDescriptorSize, bufferDescriptorSize)` (typically 128 bytes). This mirrors D3D12's single descriptor increment.
  - It wastes some space for image descriptors.
  - It means a slot index is meaningful regardless of descriptor type, which keeps table layouts identical to today's binding indices.
  - It matches Slang's `-spirv-unified-descriptor-heap-stride`.
  - `S` satisfies every per-type alignment requirement because all sizes are powers of two.
- **Sampler heap:** slots of stride `samplerDescriptorSize`.
- **All indices are absolute slot indices from the heap start.** Mappings always use `heapOffset = 0` (plus per-binding slot offsets, see D3), so the same index space works for mapped tables and for direct heap indexing later.
- **Heap layout:** `[ persistent region (bindless) | transient region (per-command-buffer arenas) | reserved range ]`. Putting the reserved range at the end keeps absolute indices independent of the reserved size.
- **Allocation:** reuse the D3D12 structure. A heap-level `OffsetAllocator` ([offset-allocator.h](../src/core/offset-allocator.h)) hands out chunks, and a per-command-buffer arena sub-allocates linearly and frees its chunks in `CommandBufferImpl::reset()` (once the command buffer has completed).
  - We could later move a generic chunked arena into `src/core` and use it from both backends, but that is not required.
- **Memory:** heap memory is host-visible so descriptor bytes can be `memcpy`'d directly.
  - Prefer device-local + host-visible (ReBAR); otherwise use host-visible system memory.
  - Staging through copies is not planned (see open question Q3).
- **Sizes:** configurable through `VulkanDeviceExtendedDesc`, with defaults of 1M resource slots (like D3D12; 256K until Phase 4, which was too small for the command buffers in flight in `benchmark-command-descriptors`) and 4K samplers. Defaults are clamped to `maxResourceHeapSize` / `maxSamplerHeapSize`. These limits can be small: NVIDIA reports 32 MB / 128 KB, which is 1M resource slots at `S = 32` and 4K samplers, minus the reserved ranges.

### D3. Shader mapping: one entry per (set, binding), push-indexed tables

Each descriptor set of today's layout becomes a **resource table** and, if it contains samplers, a **sampler table**, just like D3D12's two descriptor tables per set.

- Each table's base slot index is written into push data per bind.
- One mapping entry per (set, binding), `bindingCount = 1`, source `HEAP_WITH_PUSH_INDEX`:
  - Fields: `heapOffset = slotOffsetInTable(binding) * S`, `pushOffset = <table base index offset in push data>`, `heapIndexStride = S`, `heapArrayStride = S`.
  - Array element `k` of the binding resolves to `(tableBase + slotOffset + k) * S`.
  - Per-binding entries are required because shader arrays do not shift later bindings in a multi-binding entry (see 2.2). Per-binding entries also rule out the overlap error by construction.
- **Sampler bindings:** the base fields refer to the sampler heap; `pushOffset` points at the set's sampler table index and the stride is the sampler size.
- **Combined image samplers:** the image comes from the resource table (base fields) and the sampler from the sampler table (`samplerPushOffset`, `samplerHeapOffset`, `samplerHeapIndexStride`, `samplerHeapArrayStride`).
- **Table layout per set:**
  - Slot offsets follow binding order; array bindings take `descriptorCount` slots.
  - Computed once per `ShaderObjectLayoutImpl` from the same `VkDescriptorSetLayoutBinding` list used by the descriptor set path.
- **Mapping list:** one list per program, chained into every stage. Extra entries for bindings a stage does not use are allowed.
- **Simplifications:** synthetic resources become ordinary mapping entries, so gap sets and the `kMaxDescriptorSets` limit no longer apply. Unspecialized programs no longer need special handling, since there is no pipeline layout.

### D4. Push data layout

```
[ user push constants (exactly as today, offsets unchanged) | pad to 8 | table base indices: u32 per resource/sampler table ]
```

- User push constants keep their current offsets, because the SPIR-V `PushConstant` block offsets are fixed by Slang.
- If the total exceeds `maxPushDataSize`, the table indices move to a small transient buffer. The affected mappings then use `HEAP_WITH_INDIRECT_INDEX`, with that buffer's address in push data. This choice is made once when the root layout is built.
- Later: root and entry-point constant buffers can move to `PUSH_ADDRESS` (D5), which adds 8 bytes each to push data.

### D5. Constant buffers

- **Initially:** each constant buffer remains a UBO descriptor in its table. The transient buffer's address changes on every bind, so its descriptor bytes are generated during binding with `vkWriteResourceDescriptorsEXT`. These calls are batched once per bind, not made per descriptor.
- **Later optimisation:** map the root and entry-point constant buffers with `PUSH_ADDRESS` (device address in push data; no descriptor write at all). Nested constant buffers stay in tables because push data is small and their number is unbounded. Note that `PUSH_ADDRESS` reads are not bounds-checked.

### D6. Descriptor bytes cached on resources

The heap-mode equivalent of D3D12's CPU descriptor handles.

- **What is cached:** `BufferImpl` (per view key, next to the existing `getDescriptorHandle` cache), `TextureViewImpl`, `SamplerImpl` and `AccelerationStructureImpl` lazily cache their descriptor bytes. In descriptor set mode nothing is cached and nothing is paid.
- **`VkImageView` stays:** rendering still needs it.
- **Null descriptors:** written once per descriptor type at device creation and used for empty slots.
  - With robustness2 `nullDescriptor`, use the extension's NULL write path.
  - Otherwise, use the same fallback rules as today ([vk-shader-object.cpp](../src/vulkan/vk-shader-object.cpp) around line 114).

### D7. Bindless in two steps

- **Step A — mapping (no shader codegen change):**
  - Read the bindless set index from `ProgramLayout::getBindlessSpaceIndex()`. This replaces the current "always the last set" assumption and the SPIR-V scan in [vk-shader-program.cpp](../src/vulkan/vk-shader-program.cpp).
  - Map Slang's fixed bindings with `HEAP_WITH_CONSTANT_OFFSET` onto the persistent region:
    - binding 0 → sampler heap bindless region;
    - binding 1 → resource region C plus sampler region C', allocated in parallel so one index addresses both;
    - binding 2 → resource bindless region.
  - `DescriptorHandle` values keep today's meaning (index within the binding's array), so shaders and handles behave the same in both modes.
- **Step B — direct heap indexing:**
  - Compile with `-capability spvDescriptorHeapEXT` and `-spirv-unified-descriptor-heap-stride` (stride `S`, matching D2) when the device is in heap mode.
  - Handles become absolute heap slot indices packed as `uint2` (x = resource or sampler slot, y = sampler slot for combined handles).
  - Depends on the Slang bugs in 2.3 and on acceleration structure support, which is currently broken (see 7.1). It ships only when tests are clean on the supported drivers.
- **Implementation:** `BindlessDescriptorSet` stays for descriptor set mode. A new `BindlessHeapRegion` implements the same internal interface for heap mode, so the `getDescriptorHandle` functions in buffer, texture, sampler and acceleration structure code just forward to whichever exists.

### D8. Code structure: share the traversal, split the lowering

The reflection-driven logic does not depend on the binding model and stays shared: binding ranges, sub-object ranges, ordinary data sizes, resource slots, state tracking and SBT entry-point data. The model is checked at only five places:

| Place | Descriptor set mode | Heap mode |
|---|---|---|
| Device creation | pools, bindless set | `DescriptorHeapManager`, bindless region, null descriptors |
| `ShaderObjectLayoutImpl::_init` / `RootShaderObjectLayoutImpl::_init` | `VkDescriptorSetLayout`s, `VkPipelineLayout`, push constant ranges | table layouts, mapping list, push data layout |
| `CommandEncoderImpl::getBindingData` | `BindingDataBuilderT<SetWriter>` | `BindingDataBuilderT<HeapWriter>` |
| `CommandRecorder::setBindings` | `vkCmdPushConstants` + `vkCmdBindDescriptorSets` | `vkCmdPushDataEXT` |
| Pipeline creation (3 sites in [vk-pipeline.cpp](../src/vulkan/vk-pipeline.cpp)) | `layout = pipelineLayout` | NULL layout, heap flag, mapping info chained to each stage |

- **Layout objects:** hold the lowering for their mode, e.g. `std::variant<SetLowering, HeapLowering>` or two optional members, plus mode-neutral data.
- **Binding builder:** templated on a writer policy, so the per-descriptor hot path has no virtual calls:

```cpp
struct SetWriter  { using SetHandle = VkDescriptorSet; /* allocate, write* (batched), flush */ };
struct HeapWriter { struct SetHandle { uint32_t resourceBase, samplerBase; uint8_t* resourceCpu; uint8_t* samplerCpu; }; /* allocate from arena, write* = memcpy, flush */ };
template<class Writer> class BindingDataBuilderT { /* existing traversal from vk-shader-object.cpp */ };
```

- **`BindingDataImpl`:** keeps the shared parts (resource states, entry-point data) and holds either the sets plus push constant ranges, or a single push data blob.
- **Recording:** heaps are bound once at command buffer begin.
- **Push data order:** `vkCmdPushDataEXT` is issued in `setBindings`, which already runs after every pipeline bind. This avoids depending on whether push data survives a pipeline bind (Q4).

### D9. Ray tracing

- The SBT logic is unchanged. Raygen entry-point uniforms live in the shader record (`ShaderRecordBufferKHR`), which the mapping does not affect.
- Global bindings work through the same mapping and push data as compute.
- `HEAP_WITH_SHADER_RECORD_INDEX` / `SHADER_RECORD_ADDRESS` could later provide per-hit-group shader objects (the equivalent of local root signatures), which neither backend supports today. Out of scope for this plan.

## 4. Implementation phases

Each phase leaves the tree green with descriptor set mode as the default. Sizes are rough (S/M/L).

### Phase 0 — Verification spike (S)

Small standalone test programs, run on NVIDIA and RADV (plus ANV if available), that answer the open questions before we commit to the design:

- Confirm the `HEAP_WITH_PUSH_INDEX` formula with per-binding entries, array bindings, and combined image samplers split across both heaps.
- Confirm the uniform stride `S` works for mixed image and buffer slots (Q2).
- Check whether push data survives `vkCmdBindPipeline` (Q4).
- Check that host-visible heap memory, with and without device-local, works and how much the choice costs (Q3).
- Acceleration structures in the heap: descriptor written via address range in a mapped binding, and Slang's step B lowering, which reads a raw `uint64` from the heap (Q5).
- Slang with `spvDescriptorHeapEXT`: confirm regular parameters still get set/binding decorations alongside the heap built-ins, and confirm the `uint2` handle layout in uniform data.

Exit: answers recorded in this document; design adjusted if needed.

**Status:** done on NVIDIA (results in section 7). Still to run on RADV and ANV with the same spike (`tools/vk-descriptor-heap-spike`).

### Phase 1 — Refactor with no behaviour change (M)

- Split layout lowering out of `ShaderObjectLayoutImpl::_init` / `RootShaderObjectLayoutImpl::_init` into a descriptor set lowering.
- Turn `BindingDataBuilder` into `BindingDataBuilderT<Writer>` and add `SetWriter`.
- `SetWriter` batches `VkWriteDescriptorSet`s and makes one `vkUpdateDescriptorSets` call per set instead of one per descriptor. ~~This is a CPU win on every driver.~~ Measured: a small win on NVIDIA (see below).
- Exit: full test suite passes; `test-benchmark-command` shows equal or better numbers.

**Status:** done, with these changes from the plan:

- **Writer:** `DescriptorSetWriter` (`vk-descriptor-set-writer.{h,cpp}`, owned by the command buffer) records all writes of one bind and submits them in a single `vkUpdateDescriptorSets` call at the end of `bindAsRoot`. Consecutive elements of the same binding are merged into one `VkWriteDescriptorSet` with `descriptorCount > 1`, so a 64-element array is one write. Descriptor infos are stored in typed, contiguous arrays and the pointers are resolved in `flush()`.
- **Not templated yet:** the builder is not turned into `BindingDataBuilderT<Writer>`. That is deferred to Phase 4, when `HeapWriter` exists as a second implementation.
- **Layout split:** two extracted functions, `ShaderObjectLayoutImpl::createDescriptorSetLayouts()` and `RootShaderObjectLayoutImpl::createPipelineLayout()`. Push constant packing stays in the shared path because heap mode needs the same offsets (D4).
- **New benchmark:** `benchmark-command-descriptors` binds 65 descriptors per dispatch (64-element buffer array, result buffer and a uniform), next to the existing 4-descriptor `benchmark-command`. It now records 10 timed submits of 1,000 dispatches (plus a warm-up submit) so it fits the D3D12 descriptor heap (see item 4 under the consequences below); the Phase 1 numbers below were measured with a single submit of 10,000 dispatches, like `benchmark-command`. WebGPU is excluded because WGSL does not support arrays of resources.

#### Phase 1 measurements

All on NVIDIA TITAN RTX, driver 617.42, 2026-12-02.

**End-to-end benchmarks** (Release, alternating runs of the old and new executable):

| Benchmark | Before | First writer (10 runs, mean) | Final writer (15 runs, median) |
|---|---|---|---|
| `benchmark-command` (4 descriptors) | 65–69 ms | 66.0 ms | 72 ms (before: 68) |
| `benchmark-command-descriptors` (65 descriptors) | 302–315 ms | 312.2 ms | 315 ms (before: 314) |

The run-to-run noise (about ±5% here) is larger than any effect of the writer. Skipping `vkUpdateDescriptorSets` entirely (an experiment, not committed) saved only about 1% of the 65-descriptor benchmark, so per-descriptor update calls were never expensive on this driver.

**CPU profile.** Superluminal sampling profile of `benchmark-command-descriptors` (RelWithDebInfo, 20,000 dispatches including the warm-up submit; about 45 µs per dispatch under the profiler):

| Area | µs per dispatch | Details |
|---|---|---|
| Test's `ShaderCursor` use | 19.9 | `ShaderCursor::getElement` 13.5: each `inputs[i]` repeats 4–5 Slang reflection calls (`getKind`, `GetElementTypeLayout`, `GetElementStride`, `GetSpecializedElementCount`). `ShaderObject::setBinding` 2.3. |
| `bindPipeline` | 14.1 | `RootShaderObject::create` 10.0 (shader object and sub-object allocation, refcounting, a mutex in `ShaderObject::operator new`). Releasing the previous root object 4.1. |
| `dispatchCompute` → `getBindingData` | 7.5 | `bindAsRoot` 5.9 and `trackResources` 1.6. |
| ...descriptor set allocation | 2.3 | `vkAllocateDescriptorSets` in the driver ~1.2; page faults ~0.9 (see below). |
| ...descriptor writes (first writer) | 1.9 | Writer bookkeeping 1.0; driver ~0.85. |
| `finish` (command replay) | 2.4 | State tracking 0.75, barriers 0.57. |

**Profile A/B of the final writer** (same setup, unchanged code vs final writer):

| | Unchanged | Final writer |
|---|---|---|
| `getBindingData` | 7.24 µs | 6.85 µs (−5%) |
| Writer bookkeeping (`writeBuffer` + `addDescriptor`) | — | 0.30 µs (first writer: ~1.0 µs) |
| `flush` (driver, 2–3 merged writes) | — | 0.75 µs |

The final writer makes binding about 5% faster than the unchanged code. That is about 1% of a whole dispatch, below what the end-to-end benchmark can resolve.

#### Consequences for the plan

- **Heap mode's CPU gain is small on this driver.** The descriptor work heap mode replaces (set allocation plus descriptor writes) is about 3 µs of a ~32 µs dispatch (unprofiled), under 10%. Heap mode is still worth doing for the simpler binding model, alignment with D3D12 and direct heap indexing, but not mainly for CPU time. The goal in section 1 is adjusted accordingly.
- **The batching stays.** It is a small win on NVIDIA, cuts driver calls from one per descriptor to one per bind (which matters with validation layers and possibly on other drivers), and the writer is where `HeapWriter` plugs in. Re-measure on RADV/ANV.
- **Larger CPU wins are in shared code.** These help every backend and do not depend on the extension. They are separate work, outside this plan:
  1. **`ShaderCursor` element access** (~0.2 µs per element, about 65% of it in Slang's `getKind()`). **Fixed:** the cursor caches its type's kind, element type layout, element stride and element count on first use, and recomputes them if `m_typeLayout` or `m_containerType` changes. Repeated `cursor[i]` and `cursor["field"]` on the same cursor no longer call into Slang reflection. `benchmark-command-descriptors` median: Vulkan 275 → 169 ms (−39%), D3D12 210 → 109 ms (−48%); the 4-descriptor benchmark (no array indexing) is unchanged. A new test, `shader-cursor-element-access`, compares reused cursors with fresh ones. It also showed that indexing a matrix (`cursor["m"][i]`) gives every row the same uniform offset, because Slang reports a uniform element stride of 0 for matrices; that is pre-existing and not fixed here.
  2. **Root shader object create/destroy per `bindPipeline`** (~14 µs). The cause was not the root object itself: `ShaderObject::init` created one sub-object per structured buffer element (65 in the benchmark), and binding never uses them. **Fixed:** sub-objects of structured buffer ranges are now created on demand by `getObject()`; root object creation went from 10 to 3 objects in the new `shader-object-structured-buffer-sub-objects` test. `benchmark-command-descriptors` median on Vulkan: 182 → 106 ms (−42%); `benchmark-command` 58 → 52 ms. D3D12 is unchanged, because its layouts have no sub-object ranges for structured buffers and never created these objects. Related fixes: `getObject()` on an empty slot crashed (`returnComPtrCopy` on null), and the debug layer wrapped an empty slot in a non-null object; both now return null. Not fixed: `ShaderObject::finalize()` never sets `m_finalized`, so `isFinalized()` is always false. Creating the remaining 3 objects (root, parameter block, entry point) per `bindPipeline` is small now; pooling them is not worth the lifetime complexity at this point.
  3. **Resource-state arrays pre-allocated with 1024 entries per bind** (Vulkan and D3D12 `bindAsRoot`). This was 32 KB of arena memory per bind, kept while the command buffer lives, and first touch caused page faults. **Fixed:** the arrays are now allocated on first use (16 entries) and grow by doubling. Measured on the benchmarks (20,000 binds each): peak committed memory drops by about 600 MB (Vulkan 4 descriptors: 1.15 GiB → 551 MiB; Vulkan 65 descriptors: 1.20 GiB → 654 MiB; D3D12 4 descriptors: 1.06 GiB → 459 MiB). The 4-descriptor benchmarks get faster (Vulkan median 71 → 59 ms, D3D12 69 → 56 ms, 15 alternating runs); the 65-descriptor benchmark is unchanged within noise.
  4. **D3D12 shader-visible descriptor exhaustion.** Found when the 65-descriptor benchmark crashed D3D12 runs. The CBV/SRV/UAV arena of each command buffer took 128-descriptor chunks from the global heap (1M descriptors, at most 16K live chunks), so a bind of more than 64 descriptors used a whole chunk; on exhaustion the arena kept the failed chunk and asserted when the command buffer was reset. **Fixed:** chunks are now 1024 descriptors, and an exhausted heap makes binding fail cleanly (`SLANG_E_OUT_OF_MEMORY`) instead of crashing. **Remaining limit:** finished command buffers only release their descriptors at the next submit or `waitOnHost`, so all command buffers recorded since then share the 1M heap (about 15K binds of 66 descriptors). Retiring finished command buffers when the heap runs out would lift this; not done (it changes queue behaviour and needs a thread-safety review).

### Phase 2 — Device plumbing (M)

- Add `enableDescriptorHeap` to `VulkanDeviceExtendedDesc` and the query for which model is active.
- Load the new entry points in `vk-api.h`.
- Feature detection and enabling in [vk-device.cpp](../src/vulkan/vk-device.cpp):
  - `descriptorHeap`;
  - prerequisites: buffer device address and maintenance5 or `VK_KHR_extended_flags`;
  - read the properties.
- `DescriptorHeapManager` (new `vk-descriptor-heap.{h,cpp}`): heap buffers, reserved ranges, persistent and transient allocators, per-command-buffer arena lifetime tied to `CommandBufferImpl::reset()`.
- Test runner option `-vk-descriptor-heap`, following the `-d3d12-shader-model` pattern in [tests/main.cpp](../tests/main.cpp) and [tests/testing.cpp](../tests/testing.cpp). If heap mode was requested but not activated, the runner reports it clearly instead of silently testing descriptor sets.
- Exit: a device can be created in heap mode; nothing binds yet.

**Status:** done, with these changes from the plan:

- **API:** `VulkanDeviceExtendedDesc` has `enableDescriptorHeap`, `descriptorHeapResourceSlotCount` and `descriptorHeapSamplerSlotCount` (0 = defaults of 256K resource and 4K sampler slots, clamped to the device limits).
  - If heaps are not available, the device logs a warning and uses descriptor sets.
  - Existing device handles are not supported.
- **No public query yet:** the query for the active binding model is deferred to Phase 4, when heap mode changes binding. Internally, `DeviceImpl::m_descriptorHeapEnabled` and `m_descriptorHeapManager` tell.
- **Enabling:** `VK_EXT_descriptor_heap` is enabled together with `VK_KHR_maintenance5` and its `maintenance5` feature (needed for pipeline create flags 2 in Phase 4). `VK_KHR_extended_flags` is not used. Buffer device addresses are already enabled through the Vulkan 1.2 features. On Vulkan 1.4 devices, maintenance5 support is read from `VkPhysicalDeviceVulkan14Features`. `descriptorHeapCaptureReplay` is not enabled.
- **Heaps** (`vk-descriptor-heap.{h,cpp}`):
  - `DescriptorHeap` is a host-visible (`MemoryType::Upload`), persistently mapped buffer with `DESCRIPTOR_HEAP | SHADER_DEVICE_ADDRESS` usage: application slots first, then the reserved range.
  - Slot size: `max(imageDescriptorSize, bufferDescriptorSize)` for resources (32 bytes on NVIDIA), `samplerDescriptorSize` for samplers.
  - One thread-safe `OffsetAllocator` per heap serves both persistent ranges (future bindless region) and arena chunks, instead of separate persistent and transient regions; this mirrors D3D12's `GPUDescriptorHeap`.
  - `OffsetAllocator` rounds requests up to its size classes, so heap sizes that are not a size class cannot be allocated in one piece; the arena chunk sizes (1024 resource and 64 sampler slots) are exact.
- **Arenas:** `DescriptorHeapArena` is the per-command-buffer linear allocator, like D3D12's `GPUDescriptorArena`, including the clean failure on exhaustion. Each `CommandBufferImpl` has a resource and a sampler arena, reset in `CommandBufferImpl::reset()`; nothing allocates from them until Phase 4.
- **Test runner:** `-vk-descriptor-heap` enables heaps on all Vulkan test devices (except those created from existing handles) and fails device creation if heaps are not available.
- **Tests:** `vulkan-descriptor-heap-device` covers heap layout, allocation, exhaustion, the arena, and one `vkWriteResourceDescriptorsEXT` call. `vulkan-descriptor-heap-default-sizes` covers the default sizes (on NVIDIA: 262144 × 32-byte resource slots, 4079 × 32-byte sampler slots).
- **Results:** full suite on all devices, and the Vulkan suite with `-vk-descriptor-heap`, pass in Release; the Vulkan suite passes in Debug (validation layer) with and without `-vk-descriptor-heap`.
- **Also fixed:** `src/core/offset-allocator.h` had no `#pragma once`; it is now included twice in one translation unit.

### Phase 3 — Descriptor bytes (S)

- Lazy descriptor byte caches on buffers, texture views, samplers and acceleration structures; null descriptors.
- Unit-level tests that the cache is filled only in heap mode.

**Status:** done.

- **Cached bytes:** `HeapDescriptor` holds one descriptor (128 bytes, the specification's upper bound; device slot sizes are checked against it). `DescriptorHeapManager` writes all descriptors.
- **Per resource**, each cached on first use and only in heap mode:
  - `BufferImpl::getHeapDescriptor(type, format, range)`: keyed by type, format and range; addresses the buffer by device address.
  - `TextureViewImpl::getHeapDescriptor(type)`: sampled image (`SHADER_READ_ONLY_OPTIMAL`) or storage image (`GENERAL`), from the same `VkImageViewCreateInfo` as the view (`TextureImpl::getViewCreateInfo`, split out of `getView`).
  - `SamplerImpl::getHeapDescriptor()`: from the same `VkSamplerCreateInfo` as the sampler (`SamplerCreateInfo`, split out of `createSampler`). Custom border colors are registered with `vkRegisterCustomBorderColorEXT` and unregistered when the sampler is destroyed.
  - `AccelerationStructureImpl::getHeapDescriptor()`: from the device address and size.
- **Null descriptors:** written once when the heaps are created. Sampler slots use the default sampler; resource slots use real null descriptors if robustness2 `nullDescriptor` is enabled, otherwise zero bytes that must not be accessed.
- **Tests:** `vulkan-descriptor-heap-descriptor-cache` checks that nothing is cached without heaps, that each descriptor is cached and byte-identical to a direct driver write, custom border color registration, and the null descriptors. The heap tests' devices now use the test debug callback with validation in Debug builds, so validation errors fail them.
- **Results:** full suite on all devices and the Vulkan suite with `-vk-descriptor-heap` pass in Release; the Vulkan suite passes in Debug (validation layer) with and without `-vk-descriptor-heap`.


### Phase 4 — Compute in heap mode (L)

- Heap lowering in layouts: table layouts, mapping list, push data layout including the overflow fallback.
- `HeapWriter`, `BindingDataImpl` heap variant, `setBindings` heap branch, heap binding at command buffer begin.
- Compute pipeline creation with the heap flag and mapping.
- Constant buffers as heap UBO descriptors (D5, initial form).
- Synthetic resources in heap mode.
- Exit: all compute tests pass with `-vk-descriptor-heap`; validation layers clean.

**Status:** done, with these changes from the plan:

- **The binding model was chosen per program, not per device** (until Phase 6, see its status). Binding data is built when a command is encoded, but pipelines can be compiled later (deferred compilation), so the model must be known from the program alone. `RootShaderObjectLayoutImpl::shouldUseDescriptorHeap()` picks heaps for programs whose entry points are all compute, on devices with heaps; render and ray tracing programs keep descriptor sets until Phase 5.
- **Both models in one command buffer.** Binding heaps invalidates bound descriptor sets and vice versa, and push data and push constants invalidate each other (proposal, section 3.3). The recorder binds the heaps on the first heap-mode bind and again after any descriptor set or push constant bind (`CommandRecorder::m_descriptorHeapsBound`). Changing bind points already rebinds all state. `vulkan-descriptor-heap-mixed-binding-models` covers compute, draw, compute in one command buffer; without the rebind it fails with `VUID-vkCmdDispatch-None-11308`.
- **Bindless (mapping part of step A) moved here from Phase 6.** Slang reserves the bindless set (`getBindlessSpaceIndex()`) in every program, also in programs without descriptor handles, so bindless programs cannot be told apart at layout time and kept on descriptor sets.
  - `BindlessDescriptorSet` keeps allocating the handles. On heap devices it also allocates persistent heap regions, one per binding of the bindless set, and writes each descriptor both to the descriptor set and to the region at the handle's index (programs that still use descriptor sets need the set).
  - Heap-mode programs map the reserved set's three bindings onto the regions with `HEAP_WITH_CONSTANT_OFFSET`.
  - The reservation can name a set that shader parameters use (synthetic-resource programs with entry point parameter blocks). Those programs get no bindless mapping, since mappings must not overlap; they cannot use bindless handles with descriptor sets either.
  - There is no separate `BindlessHeapRegion` class.
- **Layouts.** Each `DescriptorSetInfo` gets its table layout (slot offsets per binding) on heap devices, for every layout, because object layouts are shared between programs of both models. The root layout collects the `DescriptorSetInfo` of every set number (`m_descriptorSets`, both models; the synthetic-resource builder now records set infos instead of `VkDescriptorSetLayout`s) and, in heap mode, builds the table index positions, the push data layout and the mappings instead of a pipeline layout.
- **Binding.** `BindingDataBuilderT<Writer>` with `DescriptorSetWriter` or the new `DescriptorHeapWriter` (`vk-descriptor-heap-writer.{h,cpp}`); the model-specific parts are `if constexpr` branches (set allocation, bindless set, final flush and push data). The heap writer copies the bytes cached on resources into the tables; uniform buffer descriptors for transient constant data are written with one `vkWriteResourceDescriptorsEXT` call per bind.
- **Push data** as in D4: push constants at their offsets, table indices from the next 8-byte boundary. If they do not fit, the indices go into the transient constant buffer and push data holds its address (`HEAP_WITH_INDIRECT_INDEX`).
- **Pipelines:** compute pipelines in heap mode use `VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT`, no layout and the mapping info chained to the stage.
- **Default resource heap size** raised from 256K to 1M slots (see D2). `benchmark-command-descriptors` keeps up to about four command buffers of 66K slots in flight and exhausted the smaller heap in Release builds.
- **No public query of the binding model yet:** it is now per program; deferred to Phase 7 with the documentation.
- **Tests:**
  - `vulkan-descriptor-heap-binding`: every kind of binding of a compute program (parameter block with texture, sampler and buffer array, combined image sampler, uniform data of a parameter block and of the global scope, entry point push constants), several binds per command buffer and several command buffers.
  - `vulkan-descriptor-heap-push-data-overflow`: push constants that leave room only for the indirect address.
  - `vulkan-descriptor-heap-mixed-binding-models`: see above.
  - `vulkan-descriptor-heap-device` now checks the allocator and the arena on a separate heap, because the device's heaps hold the bindless regions.
  - `synthetic-resource-bindings-independent-sets` checks set placement through `m_descriptorSets`, which both models have.
- **Results:** full suite on all devices and the Vulkan suite with `-vk-descriptor-heap` pass in Release; the Vulkan suite passes in Debug (validation layer) with and without `-vk-descriptor-heap`.

### Phase 5 — Graphics and ray tracing pipelines (M)

- Graphics and ray tracing pipeline creation in heap mode.
- Exit: draw, render pass and ray tracing tests pass in heap mode.

**Status:** done.

- Render programs bind through heaps like compute programs: `shouldUseDescriptorHeap()` now excludes only programs with ray tracing stages.
- Render pipelines in heap mode get the heap flag, no layout and the mapping info on every stage. `DescriptorHeapPipelineInfo` in `vk-pipeline.cpp` sets this up for compute and render pipelines.
- `vulkan-descriptor-heap-mixed-binding-models` became `vulkan-descriptor-heap-compute-and-render`: a dispatch, a draw and a dispatch reading the draw's result, all through heaps, in one command buffer.
- Ray tracing programs bind through heaps too, so all programs with entry points do. Ray tracing pipelines merge the heap flag into the 64-bit flags structure they may already use for the ray tracing flags, and chain the mapping info to every stage. The shader binding table is unchanged (D9): raygen entry point uniforms stay in the shader record.
- The application-side fallback key for the ray tracing pipeline cache (used when `vkGetPipelineKeyKHR` returns an all-zero key) now also hashes whether the program uses heaps and its mappings, which include the heap offsets of the bindless regions (key version 2). It is not used in heap mode for now: heap-mode ray tracing pipelines bypass the cache, because creating them from pipeline binaries fails on NVIDIA 617.42 (see open items).
- **Results:** full suite on all devices and the Vulkan suite with `-vk-descriptor-heap` pass in Release; the Vulkan suite passes in Debug (validation layer) with and without `-vk-descriptor-heap`. No render or ray tracing test needed changes apart from skipping `pipeline-cache-ray-tracing*` in heap mode.

### Phase 6 — Bindless, step A (M)

- `BindlessHeapRegion` and the mapping of `__slang_resource_heap` via `getBindlessSpaceIndex()` (D7).
- Exit: `test-bindless*` pass in heap mode.

**Status:** done. The heap regions and mappings were added in Phase 4 (see its status). Once all pipeline types bound through heaps, the binding model became device-wide again, as designed in D1:

- Root layouts on heap devices always use the heap lowering; the per-program choice is gone. Object layouts create either descriptor set layouts or heap table layouts, not both. The descriptor set limit (`kMaxDescriptorSets`) is no longer checked for root layouts in heap mode.
- The recorder binds the heaps once at command buffer begin, and again after an `ExecuteCallback` command, since the callback may change descriptor state. The rebinding after descriptor set binds is gone.
- In heap mode, `BindlessDescriptorSet` creates no descriptor pool, layout or set and writes the descriptors only to the heap regions.
- **Results:** full suite on all devices and the Vulkan suite with `-vk-descriptor-heap` pass in Release; the Vulkan suite passes in Debug (validation layer) with and without `-vk-descriptor-heap`.

### Phase 7 — Hardening and documentation (S)

- CI job running the Vulkan tests in heap mode on at least one runner with a supporting driver.
- Benchmark comparison between the two modes.
- Update [api.md](api.md) and turn this document into the reference description of the feature.

**Status:** done, with these changes from the plan:

- **Query:** devices that bind through descriptor heaps report `Feature::DescriptorHeap` (`"descriptor-heap"`). D3D12 does not report it, although it always binds through heaps: the feature tells which binding model a Vulkan device chose, not a capability other backends share. The test runner and the heap tests use it instead of `vk::DeviceImpl::m_descriptorHeapEnabled`, and `pipeline-cache-ray-tracing*` skip when the device reports it (instead of checking the command line option).
- **CI:** a step on the self-hosted NVIDIA runners (Windows and Linux, Debug and Release) runs the Vulkan tests with `-vk-descriptor-heap`. To save time it excludes tests that bind no shader parameters (copies, clears, uploads, queries, fences, memory heaps, shader cache, device lifetime, texture creation and layout, texture views, sharing, surfaces, benchmarks): 221 of 411 Vulkan tests, 35 s instead of 93 s in Release on a TITAN RTX (44 s in Debug with the validation layer). The exclusion list is in [ci.yml](../.github/workflows/ci.yml); new binding tests are included by default. The lavapipe and GitHub-hosted runners do not run it.
- **Benchmarks:** see "Measured so far" in section 0. Heap mode is faster for the 4-descriptor benchmark and slightly slower for the 65-descriptor benchmark (open item).
- **Documentation:** [api.md](api.md#vulkan-descriptor-heaps) describes the option, the query, the heap sizes and the limitations for users. This document stays the design and implementation record instead of being rewritten as a reference.

### Follow-ups (separate decisions)

- **F1:** `PUSH_ADDRESS` for root and entry-point constant buffers (D5).
- **F2:** bindless step B: direct heap indexing via `spvDescriptorHeapEXT` (D7), gated on the Slang bugs and Q5.
- **F3:** shader-record mappings for per-hit-group bindings (D9).
- **F4:** migrate to the KHR extension when it is released, kept to `DescriptorHeapManager`, the device code and the loaded entry points.
- **F5:** consider sharing the arena and binding traversal code between D3D12 and Vulkan.

## 5. Testing strategy

- Run the whole existing suite in both modes. Heap mode is enabled by the test runner option, so no test needs to be duplicated.
- Tests that inspect Vulkan internals (pipeline layouts, native handles) check the active mode.
- Validation layers on in CI for heap mode; GPU-AV runs periodically.
- Targeted new tests:
  - push data overflow fallback (many tables plus large push constants);
  - large arrays of resources;
  - combined image samplers;
  - synthetic resources;
  - heap arena exhaustion and chunk growth across many dispatches;
  - command buffer reuse after reset.
- Benchmarks: `test-benchmark-command` in both modes on NVIDIA and RADV.

## 6. Risks and open questions

| # | Question / risk | Plan |
|---|---|---|
| Q1 | Driver maturity: NVIDIA forum reports of heap bugs on 610; DXVK reportedly avoids AMD Windows; NVK/Turnip/MoltenVK missing. | Opt-in only; descriptor sets stay default; CI on known-good drivers. |
| Q2 | No explicit spec ruling that images and buffers may share one stride `S`. Only per-type alignment is stated, and `S` satisfies it. | Works on NVIDIA (section 7). Still to confirm on RADV/ANV; fallback is separate image and buffer tables per set. |
| Q3 | Heap memory type: host visibility is not spelled out in the spec; performance without ReBAR is unknown. | All three placements work on NVIDIA with no meaningful GPU-side difference (section 7). Use BAR if available, otherwise system memory. |
| Q4 | Whether push data persists across pipeline binds is not stated. | Persisted on NVIDIA, but not guaranteed by the spec. Always push after pipeline bind (already the case in `setBindings`). |
| Q5 | Acceleration structures through direct heap indexing. | **Broken on NVIDIA 617.42 in every SPIR-V form tried** (section 7.1), including the descriptor-typed form that SPIRV-Tools v2026.5 requires. Mapped AS descriptors work. Needs a Slang change (shader-slang/slang#10671) and a driver fix. Until then, step B stays disabled (see 7.1). |
| Q6 | Slang bugs in heap `ConstantBuffer`s (#14541, #13022). | Affect step B only; track upstream. |
| Q7 | Heap memory footprint (128-byte slots). | Configurable sizes, conservative defaults, arena growth by chunks. |
| Q8 | Rebinding heaps may be expensive. | Bind once per command buffer; never rebind. |
| Q9 | KHR version will change some details. | Keep extension-specific code in `DescriptorHeapManager`, the device code and the loaded entry points. |

## 7. Phase 0 results

The spike lives in `tools/vk-descriptor-heap-spike`. It is a standalone raw-Vulkan program, built with `build.sh` and run as `out/spike --shader-dir out`. It runs with the Khronos validation layer on.

### NVIDIA TITAN RTX, driver 617.42, Vulkan 1.4.351, SDK 1.4.363.1 (2026-12-02)

Device properties:

| Property | Value |
|---|---|
| Descriptor sizes | sampler 32, image 32, buffer 16 (alignments 32/32/8), so `S = 32` |
| Per-type sizes | storage image 32, texel buffers 24, UBO 8, SSBO 16, acceleration structure 8 |
| `maxResourceHeapSize` / `maxSamplerHeapSize` | 32 MB / 128 KB |
| Reserved ranges (resource / sampler) | 96768 / 512 bytes |
| Heap alignments (resource / sampler) | 64 / 32 |
| `maxPushDataSize` | 256 |
| ReBAR | no (214 MB BAR heap) |

Results (0 validation errors, 0 warnings; identical over repeated runs; the Q5b–d variants are selected with `--as-variant` and run in separate processes):

| Question | Result |
|---|---|
| Q1 / D3: `HEAP_WITH_PUSH_INDEX` with one entry per binding | **Pass.** Covers non-zero table bases from push data, a 3-element image array, a 2-element buffer array, a separate sampler in the sampler heap, a combined image sampler split across both heaps (`samplerPushOffset` etc.), a UBO, and a second set with its own table. User push constants at offset 0 and table indices from offset 16 coexist as planned in D4. |
| Q2: uniform stride `S` for images and buffers | **Pass.** Images and buffers interleaved in one table at `S = 32`. |
| D4: overflow fallback via `HEAP_WITH_INDIRECT_INDEX` | **Pass.** Same shader, table indices read from a buffer whose address is in push data. |
| Q3: heap memory placement | **All pass.** Descriptor-heavy kernel (256K threads × 256 non-uniform buffer descriptor fetches), median GPU time: BAR 1.85–1.88 ms, system memory 1.89 ms, device-local via staging copy 1.85 ms. Staging copy followed by a `TRANSFER_WRITE → RESOURCE_HEAP_READ` / `SAMPLER_HEAP_READ` barrier works and validates. |
| Q4: push data across pipeline binds | Push data **persisted** both after rebinding to a different pipeline and when pushed before the first pipeline bind. Not guaranteed by the spec, so the design keeps pushing after every pipeline bind. |
| Q5a: AS as a mapped heap descriptor | **Pass.** Descriptor written with `vkWriteResourceDescriptorsEXT` from the TLAS address range; ray query hits. |
| Q5b: Slang direct-heap AS, Slang 2026.22 form (`uint64` load at `index * 8` + `OpConvertUToAccelerationStructureKHR`, raw TLAS address in the heap) | **Fail.** Ray query consistently misses. On this driver the AS descriptor bytes are identical to the TLAS address, so the heap content is not the problem. SPIRV-Tools v2026.5 rejects this form anyway (a heap load must return a descriptor type; see shader-slang/slang#10671). One exploratory run ended in `VK_ERROR_DEVICE_LOST` (not reproduced). |
| Q5c: descriptor-typed form (`OpLoad` of `OpTypeAccelerationStructureKHR`, stride `OpConstantSizeOfEXT(AS)` = 8, descriptor from `vkWriteResourceDescriptorsEXT`) | **Fail.** Misses; no device loss. SPIR-V hand-edited from Slang's output by `build.sh`; passes `spirv-val`. |
| Q5d: descriptor-typed form, unified stride `S` | **Fail.** Misses; no device loss. Same descriptor at a normal slot index. |
| Q6: Slang `-capability spvDescriptorHeapEXT` | **Pass.** Regular parameters keep `DescriptorSet`/`Binding` decorations and work through our mappings in the same shader. Handles are `uint2` (8 bytes in the uniform block; `.x` = resource or sampler index, `.y` = sampler index for combined). With `-spirv-unified-descriptor-heap-stride`, the stride is `max(sizeof(image), sizeof(buffer))`, matching our `S`, so absolute slot indices work directly as handles. Buffer, texture, separate sampler and combined handles all pass. |

Design consequences:

- D2, D3 and D4 are confirmed as designed on NVIDIA.
- **Heap placement (Q3):** use BAR when available, otherwise host-visible system memory. Staging is not needed for performance on this hardware.
- **Push data (Q4):** keep re-pushing after every pipeline bind.
- **Bindless step B (D7):** blocked for acceleration structures. Every direct-heap AS form fails on this driver, while the same descriptor works through a mapped binding, so this needs both a Slang change (descriptor-typed loads, tracked in shader-slang/slang#10671) and a driver fix. Step A (mapping) is unaffected.

Still open: run the spike on RADV and ANV (Q2 in particular, since their descriptor sizes differ), and on AMD Windows if available.

### 7.1 Known issue: acceleration structures with direct heap indexing

**Summary:** `RaytracingAccelerationStructure.Handle` (`DescriptorHandle<RaytracingAccelerationStructure>`) does not work with direct heap indexing today. Slang currently emits a SPIR-V form that the newest SPIRV-Tools rejects. The valid form also fails on the NVIDIA driver we tested. Acceleration structures bound through normal set/binding parameters work in heap mode.

**Background (Slang):**

- shader-slang/slang#10671: Slang originally loaded `OpTypeAccelerationStructureKHR` directly from the resource heap. The reporter saw `VK_ERROR_DEVICE_LOST` on NVIDIA 595.97.
- #11209 and #11494 changed this to a `uint64` load at `index * 8` followed by `OpConvertUToAccelerationStructureKHR`. AS heap entries also got a fixed 8-byte stride that ignores `-spirv-unified-descriptor-heap-stride`. Slang 2026.22, which we use, emits this form.
- SPIRV-Tools v2026.5 added `VUID-StandaloneSpirv-ResourceHeapEXT-13744`: a load through `ResourceHeapEXT` or `SamplerHeapEXT` must return a single descriptor type, so the `uint64` load is invalid. A Slang maintainer noted this on #10671 on 2026-12-02. They said the descriptor-typed form is the valid one and that it had not been tested on newer drivers. The issue is open.
- `SPV_EXT_descriptor_heap` lists `OpTypeAccelerationStructureKHR` as a valid heap descriptor type.

**What we tested** (NVIDIA TITAN RTX, driver 617.42; variants Q5a–Q5d in the results table above; `--as-variant` in the spike):

| Form | Result |
|---|---|
| Set/binding AS, mapped onto a heap descriptor | hit |
| Slang 2026.22: `uint64` load + convert, raw TLAS address in the heap | miss |
| `OpLoad` of `OpTypeAccelerationStructureKHR`, stride `OpConstantSizeOfEXT(AS)` | miss |
| `OpLoad` of `OpTypeAccelerationStructureKHR`, unified stride `S` | miss |

The heap bytes are the same in every case, because on this driver the 8-byte AS descriptor equals the TLAS device address. Buffer, texture, sampler and combined handles in the same shader and heap work. The spec-valid descriptor-typed form failing while the same descriptor works through a mapped binding points to a driver bug.

**Impact on this plan:**

- Phase 1–7 and bindless step A are not affected. Acceleration structures in shader parameters, and AS bindless handles through the mapped `__slang_resource_heap` binding, use mapped descriptors (Q5a).
- Bindless step B (F2) cannot cover AS handles until two things happen:
  - Slang emits descriptor-typed AS loads, preferably following `-spirv-unified-descriptor-heap-stride` so AS handles share the slot index space of buffers and images.
  - Drivers execute that form correctly.
- **Plan of record:** step B is gated on a test with AS handles passing on the supported drivers. Until then, heap-mode devices use step A for all bindless handles. Enabling step B per program (only for programs without AS handles) is possible but needs a second Slang session configuration, so we will only consider it if step B is needed earlier.

**Follow-up actions:**

- Post the Phase 0 data on shader-slang/slang#10671. Ask for descriptor-typed loads, and for AS entries to follow the unified stride.
- Report the descriptor-typed failure to the NVIDIA Vulkan driver team, with the spike as the repro.
- Run `--as-variant desc-sizeof` and `--as-variant desc-unified` on RADV and ANV to see whether the failure is NVIDIA-specific.
- Re-run all three variants when a new Slang release or driver ships.

## 8. References

- Proposal: https://github.com/KhronosGroup/Vulkan-Docs/blob/main/proposals/VK_EXT_descriptor_heap.adoc
- Spec chapter: https://docs.vulkan.org/spec/latest/chapters/descriptorheaps.html
- SPIR-V: https://github.khronos.org/SPIRV-Registry/extensions/EXT/SPV_EXT_descriptor_heap.html
- Slang user guide, "SPIR-V with spvDescriptorHeapEXT": https://github.com/shader-slang/slang/blob/master/docs/user-guide/03-convenience-features.md
- NVIDIA blog: https://developer.nvidia.com/blog/streamlining-resource-binding-with-end-to-end-support-for-vulkan-descriptor-heaps/
