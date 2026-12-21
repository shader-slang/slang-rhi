#include "testing.h"

using namespace rhi;
using namespace rhi::testing;

GPU_TEST_CASE("compute-trivial", ALL)
{
    ComPtr<IShaderProgram> shaderProgram;
    REQUIRE_CALL(loadProgram(device, "test-compute-trivial", "computeMain", shaderProgram.writeRef()));

    ComputePipelineDesc pipelineDesc = {};
    pipelineDesc.program = shaderProgram.get();
    ComPtr<IComputePipeline> pipeline;
    REQUIRE_CALL(device->createComputePipeline(pipelineDesc, pipeline.writeRef()));

    const int numberCount = 4;
    float initialData[] = {0.0f, 1.0f, 2.0f, 3.0f};
    BufferDesc bufferDesc = {};
    bufferDesc.size = numberCount * sizeof(float);
    bufferDesc.format = Format::Undefined;
    bufferDesc.elementSize = sizeof(float);
    bufferDesc.usage = BufferUsage::ShaderResource | BufferUsage::UnorderedAccess | BufferUsage::CopyDestination |
                       BufferUsage::CopySource;
    bufferDesc.defaultState = ResourceState::UnorderedAccess;
    bufferDesc.memoryType = MemoryType::DeviceLocal;

    ComPtr<IBuffer> buffer;
    REQUIRE_CALL(device->createBuffer(bufferDesc, (void*)initialData, buffer.writeRef()));

    // We have done all the set up work, now it is time to start recording a command buffer for
    // GPU execution.
    {
        auto queue = device->getQueue(QueueType::Graphics);
        auto commandEncoder = queue->createCommandEncoder();

        auto passEncoder = commandEncoder->beginComputePass();
        auto rootObject = passEncoder->bindPipeline(pipeline);
        ShaderCursor shaderCursor(rootObject);
        shaderCursor["buffer"].setBinding(buffer);
        float value = 10.f;
        shaderCursor["value"].setData(value);
        passEncoder->dispatchCompute(1, 1, 1);
        passEncoder->end();

        queue->submit(commandEncoder->finish());
        queue->waitOnHost();
    }

    compareComputeResult(device, buffer, makeArray<float>(11.0f, 12.0f, 13.0f, 14.0f));
}

// A program whose entry point was renamed with IEntryPoint::renameEntryPoint must run like any other.
// The compiled kernel is emitted under the new name, while reflection's getName() still reports the
// name in the source.
GPU_TEST_CASE("compute-renamed-entry-point", ALL)
{
    const char* source = R"(
        RWStructuredBuffer<uint> result;
        [shader("compute")]
        [numthreads(1, 1, 1)]
        void computeMain(uint3 tid: SV_DispatchThreadID)
        {
            result[0] = 1234;
        }
    )";

    auto slangSession = device->getSlangSession();
    ComPtr<slang::IBlob> diagnostics;
    slang::IModule* module = slangSession->loadModuleFromSourceString(
        "compute-renamed-entry-point",
        "compute-renamed-entry-point.slang",
        source,
        diagnostics.writeRef()
    );
    diagnoseIfNeeded(diagnostics);
    REQUIRE(module != nullptr);

    ComPtr<slang::IEntryPoint> entryPoint;
    REQUIRE_CALL(module->findEntryPointByName("computeMain", entryPoint.writeRef()));
    ComPtr<slang::IComponentType> renamedEntryPoint;
    REQUIRE_CALL(entryPoint->renameEntryPoint("renamedMain", renamedEntryPoint.writeRef()));

    slang::IComponentType* components[] = {module, renamedEntryPoint.get()};
    ComPtr<slang::IComponentType> composedProgram;
    REQUIRE_CALL(
        slangSession->createCompositeComponentType(components, 2, composedProgram.writeRef(), diagnostics.writeRef())
    );
    diagnoseIfNeeded(diagnostics);
    ComPtr<slang::IComponentType> linkedProgram;
    REQUIRE_CALL(composedProgram->link(linkedProgram.writeRef(), diagnostics.writeRef()));
    diagnoseIfNeeded(diagnostics);

    ShaderProgramDesc programDesc = {};
    programDesc.slangGlobalScope = linkedProgram;
    ComPtr<IShaderProgram> shaderProgram;
    REQUIRE_CALL(device->createShaderProgram(programDesc, shaderProgram.writeRef(), diagnostics.writeRef()));
    diagnoseIfNeeded(diagnostics);

    ComputePipelineDesc pipelineDesc = {};
    pipelineDesc.program = shaderProgram.get();
    ComPtr<IComputePipeline> pipeline;
    REQUIRE_CALL(device->createComputePipeline(pipelineDesc, pipeline.writeRef()));

    BufferDesc bufferDesc = {};
    bufferDesc.size = sizeof(uint32_t);
    bufferDesc.elementSize = sizeof(uint32_t);
    bufferDesc.usage = BufferUsage::ShaderResource | BufferUsage::UnorderedAccess | BufferUsage::CopySource;
    bufferDesc.defaultState = ResourceState::UnorderedAccess;
    bufferDesc.memoryType = MemoryType::DeviceLocal;
    uint32_t initialData = 0;
    ComPtr<IBuffer> buffer;
    REQUIRE_CALL(device->createBuffer(bufferDesc, &initialData, buffer.writeRef()));

    {
        auto queue = device->getQueue(QueueType::Graphics);
        auto commandEncoder = queue->createCommandEncoder();
        auto passEncoder = commandEncoder->beginComputePass();
        auto rootObject = passEncoder->bindPipeline(pipeline);
        ShaderCursor(rootObject)["result"].setBinding(buffer);
        passEncoder->dispatchCompute(1, 1, 1);
        passEncoder->end();
        queue->submit(commandEncoder->finish());
        queue->waitOnHost();
    }

    compareComputeResult(device, buffer, makeArray<uint32_t>(1234u));
}

namespace {

/// A buffer the shader writes `value` to, bound at `path` in the global scope or,
/// with `entryPoint`, in the entry point's parameters.
struct RegisterSpaceBinding
{
    const char* path;
    bool entryPoint;
    uint32_t value;
};

/// Bind one buffer per entry through a ShaderCursor, dispatch once and check that
/// every buffer holds its value.
void testRegisterSpaces(IDevice* device, const char* source, std::vector<RegisterSpaceBinding> bindings)
{
    ComPtr<IShaderProgram> shaderProgram;
    REQUIRE_CALL(loadComputeProgramFromSource(device, source, shaderProgram.writeRef()));

    ComputePipelineDesc pipelineDesc = {};
    pipelineDesc.program = shaderProgram.get();
    ComPtr<IComputePipeline> pipeline;
    REQUIRE_CALL(device->createComputePipeline(pipelineDesc, pipeline.writeRef()));

    BufferDesc bufferDesc = {};
    bufferDesc.size = sizeof(uint32_t);
    bufferDesc.elementSize = sizeof(uint32_t);
    bufferDesc.usage = BufferUsage::UnorderedAccess | BufferUsage::CopySource;
    bufferDesc.defaultState = ResourceState::UnorderedAccess;
    uint32_t zero = 0;
    std::vector<ComPtr<IBuffer>> buffers(bindings.size());
    for (auto& buffer : buffers)
        REQUIRE_CALL(device->createBuffer(bufferDesc, &zero, buffer.writeRef()));

    {
        auto queue = device->getQueue(QueueType::Graphics);
        auto commandEncoder = queue->createCommandEncoder();
        auto passEncoder = commandEncoder->beginComputePass();
        auto rootObject = passEncoder->bindPipeline(pipeline);
        for (size_t i = 0; i < bindings.size(); ++i)
        {
            ShaderCursor cursor(bindings[i].entryPoint ? rootObject->getEntryPoint(0) : rootObject);
            REQUIRE_CALL(cursor.getPath(bindings[i].path).setBinding(buffers[i]));
        }
        passEncoder->dispatchCompute(1, 1, 1);
        passEncoder->end();
        REQUIRE_CALL(queue->submit(commandEncoder->finish()));
        REQUIRE_CALL(queue->waitOnHost());
    }

    for (size_t i = 0; i < bindings.size(); ++i)
    {
        CAPTURE(bindings[i].path);
        compareComputeResult(device, buffers[i], makeArray<uint32_t>(bindings[i].value));
    }
}

} // namespace

// Resources declared in an explicit register space that leaves lower spaces empty.
// The shader uses bind group 1 (and 3) with nothing in groups 0 and 2, so the pipeline
// layout and bind groups must keep the empty groups in place.
GPU_TEST_CASE("compute-explicit-register-space", WGPU | D3D12)
{
    const char* source = R"(
        RWStructuredBuffer<uint> result : register(u0, space1);
        RWStructuredBuffer<uint> other : register(u0, space3);
        [shader("compute")]
        [numthreads(1, 1, 1)]
        void computeMain(uint3 tid: SV_DispatchThreadID)
        {
            result[0] = 1234;
            other[0] = 5678;
        }
    )";
    testRegisterSpaces(device, source, {{"result", false, 1234}, {"other", false, 5678}});
}

// A parameter block declared after a register-space gap gets the lowest free space from
// Slang (here space 0, below the global `a` in space 1), not the next group after the
// ones already placed. The block's bindings must go to that group.
GPU_TEST_CASE("compute-explicit-register-space-parameter-block", WGPU | D3D12)
{
    const char* source = R"(
        struct X { RWStructuredBuffer<uint> b; }
        RWStructuredBuffer<uint> a : register(u0, space1);
        ParameterBlock<X> pb;
        [shader("compute")]
        [numthreads(1, 1, 1)]
        void computeMain(uint3 tid: SV_DispatchThreadID)
        {
            a[0] = 1234;
            pb.b[0] = 5678;
        }
    )";
    testRegisterSpaces(device, source, {{"a", false, 1234}, {"pb.b", false, 5678}});
}

// As above, with spaces 0 and 1 taken, so the parameter block lands in space 2.
GPU_TEST_CASE("compute-explicit-register-space-parameter-block-space2", WGPU | D3D12)
{
    const char* source = R"(
        struct X { RWStructuredBuffer<uint> b; }
        RWStructuredBuffer<uint> a : register(u0, space1);
        RWStructuredBuffer<uint> c : register(u0, space0);
        ParameterBlock<X> pb;
        [shader("compute")]
        [numthreads(1, 1, 1)]
        void computeMain(uint3 tid: SV_DispatchThreadID)
        {
            a[0] = 1234;
            c[0] = 4321;
            pb.b[0] = 5678;
        }
    )";
    testRegisterSpaces(device, source, {{"a", false, 1234}, {"c", false, 4321}, {"pb.b", false, 5678}});
}

// An entry-point parameter block after a register-space gap takes the same path.
GPU_TEST_CASE("compute-explicit-register-space-entry-point-parameter-block", WGPU | D3D12)
{
    const char* source = R"(
        struct X { RWStructuredBuffer<uint> b; }
        RWStructuredBuffer<uint> a : register(u0, space1);
        [shader("compute")]
        [numthreads(1, 1, 1)]
        void computeMain(uint3 tid: SV_DispatchThreadID, uniform ParameterBlock<X> epb)
        {
            a[0] = 1234;
            epb.b[0] = 5678;
        }
    )";
    testRegisterSpaces(device, source, {{"a", false, 1234}, {"epb.b", true, 5678}});
}

// A parameter block nested in another, after a register-space gap: the inner block's
// space is the outer block's plus the outer element's own space.
GPU_TEST_CASE("compute-explicit-register-space-nested-parameter-block", WGPU | D3D12)
{
    const char* source = R"(
        struct X { RWStructuredBuffer<uint> b; }
        struct Outer { RWStructuredBuffer<uint> o; ParameterBlock<X> inner; }
        RWStructuredBuffer<uint> a : register(u0, space1);
        ParameterBlock<Outer> pb;
        [shader("compute")]
        [numthreads(1, 1, 1)]
        void computeMain(uint3 tid: SV_DispatchThreadID)
        {
            a[0] = 1234;
            pb.o[0] = 4321;
            pb.inner.b[0] = 5678;
        }
    )";
    testRegisterSpaces(device, source, {{"a", false, 1234}, {"pb.o", false, 4321}, {"pb.inner.b", false, 5678}});
}

// An ordinary global makes Slang wrap the global scope in a constant buffer with its
// own register space; a parameter block after a register-space gap must still land
// in the group Slang gives it.
GPU_TEST_CASE("compute-explicit-register-space-ordinary-global", WGPU | D3D12)
{
    const char* source = R"(
        struct X { RWStructuredBuffer<uint> b; }
        uniform uint k;
        RWStructuredBuffer<uint> a : register(u0, space1);
        ParameterBlock<X> pb;
        [shader("compute")]
        [numthreads(1, 1, 1)]
        void computeMain(uint3 tid: SV_DispatchThreadID)
        {
            a[0] = 1234 + k;
            pb.b[0] = 5678 + k;
        }
    )";
    testRegisterSpaces(device, source, {{"a", false, 1234}, {"pb.b", false, 5678}});
}
