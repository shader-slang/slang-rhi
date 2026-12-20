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

// A global resource in an explicit register space leaves space 0 free, and Slang places the next
// ParameterBlock there. On Vulkan the pipeline layout must still put every descriptor set at the
// set number in the SPIR-V, not in traversal order (global sets first, then blocks).
static void testRegisterSpaceGapParameterBlock(
    IDevice* device,
    const char* name,
    const char* source,
    bool entryPointBlock
)
{
    auto slangSession = device->getSlangSession();
    ComPtr<slang::IBlob> diagnostics;
    std::string path = std::string(name) + ".slang";
    slang::IModule* module =
        slangSession->loadModuleFromSourceString(name, path.c_str(), source, diagnostics.writeRef());
    diagnoseIfNeeded(diagnostics);
    REQUIRE(module != nullptr);

    ComPtr<slang::IEntryPoint> entryPoint;
    REQUIRE_CALL(module->findEntryPointByName("computeMain", entryPoint.writeRef()));
    slang::IComponentType* components[] = {module, entryPoint.get()};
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
    ComPtr<IBuffer> bufferA;
    REQUIRE_CALL(device->createBuffer(bufferDesc, &initialData, bufferA.writeRef()));
    ComPtr<IBuffer> bufferB;
    REQUIRE_CALL(device->createBuffer(bufferDesc, &initialData, bufferB.writeRef()));

    {
        auto queue = device->getQueue(QueueType::Graphics);
        auto commandEncoder = queue->createCommandEncoder();
        auto passEncoder = commandEncoder->beginComputePass();
        auto rootObject = passEncoder->bindPipeline(pipeline);
        ShaderCursor rootCursor(rootObject);
        rootCursor["a"].setBinding(bufferA);
        if (entryPointBlock)
            ShaderCursor(rootObject->getEntryPoint(0))["epb"]["b"].setBinding(bufferB);
        else
            rootCursor["gpb"]["b"].setBinding(bufferB);
        passEncoder->dispatchCompute(1, 1, 1);
        passEncoder->end();
        queue->submit(commandEncoder->finish());
        queue->waitOnHost();
    }

    compareComputeResult(device, bufferA, makeArray<uint32_t>(1234u));
    compareComputeResult(device, bufferB, makeArray<uint32_t>(5678u));
}

GPU_TEST_CASE("compute-register-space-gap-entry-point-parameter-block", D3D12 | Vulkan)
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
    testRegisterSpaceGapParameterBlock(device, "compute-register-space-gap-entry-point-parameter-block", source, true);
}

GPU_TEST_CASE("compute-register-space-gap-global-parameter-block", D3D12 | Vulkan)
{
    const char* source = R"(
        struct X { RWStructuredBuffer<uint> b; }
        RWStructuredBuffer<uint> a : register(u0, space1);
        ParameterBlock<X> gpb;
        [shader("compute")]
        [numthreads(1, 1, 1)]
        void computeMain(uint3 tid: SV_DispatchThreadID)
        {
            a[0] = 1234;
            gpb.b[0] = 5678;
        }
    )";
    testRegisterSpaceGapParameterBlock(device, "compute-register-space-gap-global-parameter-block", source, false);
}

// A true hole: the global takes space 2 and the block space 0, so set 1 is unused and gets an empty set.
GPU_TEST_CASE("compute-register-space-hole-global-parameter-block", D3D12 | Vulkan)
{
    const char* source = R"(
        struct X { RWStructuredBuffer<uint> b; }
        RWStructuredBuffer<uint> a : register(u0, space2);
        ParameterBlock<X> gpb;
        [shader("compute")]
        [numthreads(1, 1, 1)]
        void computeMain(uint3 tid: SV_DispatchThreadID)
        {
            a[0] = 1234;
            gpb.b[0] = 5678;
        }
    )";
    testRegisterSpaceGapParameterBlock(device, "compute-register-space-hole-global-parameter-block", source, false);
}
