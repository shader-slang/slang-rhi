#include "testing.h"

using namespace rhi;
using namespace rhi::testing;

// Resource-only entry points have no implicit ordinary-data wrapper. Explicit
// parameter groups must still retain their own ordinary data and descriptor sets.
GPU_TEST_CASE("ray-tracing-raygen-entrypoint-resources", ALL)
{
    if (!device->hasFeature(Feature::RayTracing))
        SKIP("ray tracing not supported");
    SKIP_IF_ARM64_WARP(device);

    for (const char* entryPoint : {"rayGenResources", "rayGenConstantBuffer", "rayGenParameterBlock", "rayGenOffsets"})
    {
        CAPTURE(std::string(entryPoint));
        const bool hasGlobals = strcmp(entryPoint, "rayGenOffsets") == 0;
        const bool hasParameterGroup = !hasGlobals && strcmp(entryPoint, "rayGenResources") != 0;

        ComPtr<IShaderProgram> program;
        REQUIRE_CALL(loadProgram(
            device,
            hasGlobals ? "test-ray-tracing-raygen-entrypoint-offsets" : "test-ray-tracing-raygen-entrypoint",
            entryPoint,
            program.writeRef()
        ));

        RayTracingPipelineDesc pipelineDesc = {};
        pipelineDesc.program = program;
        auto pipeline = device->createRayTracingPipeline(pipelineDesc);
        REQUIRE(pipeline != nullptr);

        ShaderTableDesc shaderTableDesc = {};
        shaderTableDesc.program = program;
        shaderTableDesc.rayGenShaderCount = 1;
        shaderTableDesc.rayGenShaderEntryPointNames = &entryPoint;
        ComPtr<IShaderTable> shaderTable;
        REQUIRE_CALL(device->createShaderTable(shaderTableDesc, shaderTable.writeRef()));

        BufferDesc bufferDesc = {};
        bufferDesc.size = (hasGlobals ? 2 : 1) * sizeof(uint32_t);
        bufferDesc.usage = BufferUsage::UnorderedAccess | BufferUsage::CopySource;
        const uint32_t initialValues[] = {99, 99};
        auto outputBuffer = device->createBuffer(bufferDesc, initialValues);
        REQUIRE(outputBuffer != nullptr);

        auto queue = device->getQueue(QueueType::Graphics);
        auto commandEncoder = queue->createCommandEncoder();
        auto passEncoder = commandEncoder->beginRayTracingPass();
        auto rootObject = passEncoder->bindPipeline(pipeline, shaderTable);
        auto cursor = ShaderCursor(rootObject->getEntryPoint(0));
        if (hasGlobals)
        {
            // Global ordinary data and a resource move the entry point's descriptor base.
            REQUIRE_CALL(ShaderCursor(rootObject)["bias"].setData<uint32_t>(45));
            REQUIRE_CALL(ShaderCursor(rootObject)["globalOutput"].setBinding(outputBuffer));
            REQUIRE_CALL(cursor["value"].setData<uint32_t>(12300));
        }
        if (hasParameterGroup)
        {
            cursor = cursor["params"];
            REQUIRE_CALL(cursor["value"].setData<uint32_t>(12345));
        }
        REQUIRE_CALL(cursor["output"].setBinding(outputBuffer));
        passEncoder->dispatchRays(0, 1, 1, 1);
        passEncoder->end();
        queue->submit(commandEncoder->finish());

        if (hasGlobals)
            compareComputeResult(device, outputBuffer, std::array<uint32_t, 2>{12345, 45});
        else
            compareComputeResult(device, outputBuffer, std::array<uint32_t, 1>{12345});
    }
}

// Test verifies that ray generation entry points can be selected correctly
// and entry point parameters are passed correctly.
GPU_TEST_CASE("ray-tracing-raygen-entrypoint", ALL)
{
    if (!device->hasFeature(Feature::RayTracing))
        SKIP("ray tracing not supported");
    SKIP_IF_ARM64_WARP(device);

    ComPtr<IShaderProgram> program;
    REQUIRE_CALL(loadProgram(device, "test-ray-tracing-raygen-entrypoint", {"rayGenA", "rayGenB"}, program.writeRef()));

    ComPtr<IRayTracingPipeline> pipeline;
    RayTracingPipelineDesc pipelineDesc = {};
    pipelineDesc.program = program;
    REQUIRE_CALL(device->createRayTracingPipeline(pipelineDesc, pipeline.writeRef()));

    ComPtr<IShaderTable> shaderTable;
    ShaderTableDesc shaderTableDesc = {};
    shaderTableDesc.program = program;
    const char* rayGenNames[] = {"rayGenA", "rayGenB"};
    shaderTableDesc.rayGenShaderCount = SLANG_COUNT_OF(rayGenNames);
    shaderTableDesc.rayGenShaderEntryPointNames = rayGenNames;
    REQUIRE_CALL(device->createShaderTable(shaderTableDesc, shaderTable.writeRef()));

    const uint32_t width = 2;
    const uint32_t height = 2;

    ComPtr<IBuffer> outputBuffer;
    {
        BufferDesc bufferDesc;
        bufferDesc.size = width * height * sizeof(uint32_t);
        bufferDesc.usage = BufferUsage::UnorderedAccess | BufferUsage::CopySource;
        outputBuffer = device->createBuffer(bufferDesc, nullptr);
        REQUIRE(outputBuffer != nullptr);
    }

    auto queue = device->getQueue(QueueType::Graphics);

    // Dispatch ray generation entry point A
    {
        auto commandEncoder = queue->createCommandEncoder();

        auto passEncoder = commandEncoder->beginRayTracingPass();
        auto rootObject = passEncoder->bindPipeline(pipeline, shaderTable);
        auto cursor = ShaderCursor(rootObject->getEntryPoint(0));
        cursor["output"].setBinding(outputBuffer);
        cursor["value"].setData<uint32_t>(1);
        passEncoder->dispatchRays(0, width, height, 1);
        passEncoder->end();

        queue->submit(commandEncoder->finish());
    }

    compareComputeResult(device, outputBuffer, std::array<uint32_t, 4>{1, 2, 3, 4});

    // Dispatch ray generation entry point B
    {
        auto commandEncoder = queue->createCommandEncoder();

        auto passEncoder = commandEncoder->beginRayTracingPass();
        auto rootObject = passEncoder->bindPipeline(pipeline, shaderTable);
        auto cursor = ShaderCursor(rootObject->getEntryPoint(1));
        cursor["output"].setBinding(outputBuffer);
        cursor["value"].setData<uint32_t>(10);
        passEncoder->dispatchRays(1, width, height, 1);
        passEncoder->end();

        queue->submit(commandEncoder->finish());
    }

    compareComputeResult(device, outputBuffer, std::array<uint32_t, 4>{10, 12, 14, 16});
}

// Same test as above but with different parameter values to verify
// that parameters are updated correctly on subsequent dispatches.
GPU_TEST_CASE("ray-tracing-raygen-entrypoint-2", ALL)
{
    if (!device->hasFeature(Feature::RayTracing))
        SKIP("ray tracing not supported");

    if (device->getDeviceType() == DeviceType::CUDA)
        SKIP("CUDA/OptiX uses __ldg to load entrypoint parameters which uses non-coherent read-only data cache");
    SKIP_IF_ARM64_WARP(device);

    ComPtr<IShaderProgram> program;
    REQUIRE_CALL(loadProgram(device, "test-ray-tracing-raygen-entrypoint", {"rayGenA", "rayGenB"}, program.writeRef()));

    ComPtr<IRayTracingPipeline> pipeline;
    RayTracingPipelineDesc pipelineDesc = {};
    pipelineDesc.program = program;
    REQUIRE_CALL(device->createRayTracingPipeline(pipelineDesc, pipeline.writeRef()));

    ComPtr<IShaderTable> shaderTable;
    ShaderTableDesc shaderTableDesc = {};
    shaderTableDesc.program = program;
    const char* rayGenNames[] = {"rayGenA", "rayGenB"};
    shaderTableDesc.rayGenShaderCount = SLANG_COUNT_OF(rayGenNames);
    shaderTableDesc.rayGenShaderEntryPointNames = rayGenNames;
    REQUIRE_CALL(device->createShaderTable(shaderTableDesc, shaderTable.writeRef()));

    const uint32_t width = 2;
    const uint32_t height = 2;

    ComPtr<IBuffer> outputBuffer;
    {
        BufferDesc bufferDesc;
        bufferDesc.size = width * height * sizeof(uint32_t);
        bufferDesc.usage = BufferUsage::UnorderedAccess | BufferUsage::CopySource;
        outputBuffer = device->createBuffer(bufferDesc, nullptr);
        REQUIRE(outputBuffer != nullptr);
    }

    auto queue = device->getQueue(QueueType::Graphics);

    // Dispatch ray generation entry point A
    {
        auto commandEncoder = queue->createCommandEncoder();

        auto passEncoder = commandEncoder->beginRayTracingPass();
        auto rootObject = passEncoder->bindPipeline(pipeline, shaderTable);
        auto cursor = ShaderCursor(rootObject->getEntryPoint(0));
        cursor["output"].setBinding(outputBuffer);
        cursor["value"].setData<uint32_t>(1);
        passEncoder->dispatchRays(0, width, height, 1);
        passEncoder->end();

        queue->submit(commandEncoder->finish());
    }

    compareComputeResult(device, outputBuffer, std::array<uint32_t, 4>{1, 2, 3, 4});

    // Dispatch ray generation entry point B
    {
        auto commandEncoder = queue->createCommandEncoder();

        auto passEncoder = commandEncoder->beginRayTracingPass();
        auto rootObject = passEncoder->bindPipeline(pipeline, shaderTable);
        auto cursor = ShaderCursor(rootObject->getEntryPoint(1));
        cursor["output"].setBinding(outputBuffer);
        cursor["value"].setData<uint32_t>(10);
        passEncoder->dispatchRays(1, width, height, 1);
        passEncoder->end();

        queue->submit(commandEncoder->finish());
    }

    compareComputeResult(device, outputBuffer, std::array<uint32_t, 4>{10, 12, 14, 16});

    // --- Round 2: dispatch again with different values ---

    // Dispatch ray generation entry point A with value=100
    {
        auto commandEncoder = queue->createCommandEncoder();

        auto passEncoder = commandEncoder->beginRayTracingPass();
        auto rootObject = passEncoder->bindPipeline(pipeline, shaderTable);
        auto cursor = ShaderCursor(rootObject->getEntryPoint(0));
        cursor["output"].setBinding(outputBuffer);
        cursor["value"].setData<uint32_t>(100);
        passEncoder->dispatchRays(0, width, height, 1);
        passEncoder->end();

        queue->submit(commandEncoder->finish());
    }

    // rayGenA: output[i] = value + i = 100 + i
    compareComputeResult(device, outputBuffer, std::array<uint32_t, 4>{100, 101, 102, 103});

    // Dispatch ray generation entry point B with value=200
    {
        auto commandEncoder = queue->createCommandEncoder();

        auto passEncoder = commandEncoder->beginRayTracingPass();
        auto rootObject = passEncoder->bindPipeline(pipeline, shaderTable);
        auto cursor = ShaderCursor(rootObject->getEntryPoint(1));
        cursor["output"].setBinding(outputBuffer);
        cursor["value"].setData<uint32_t>(200);
        passEncoder->dispatchRays(1, width, height, 1);
        passEncoder->end();

        queue->submit(commandEncoder->finish());
    }

    // rayGenB: output[i] = value + i * 2 = 200 + i * 2
    compareComputeResult(device, outputBuffer, std::array<uint32_t, 4>{200, 202, 204, 206});
}

// Test verifies that each raygen record gets the parameters of the entry point it names
// when the shader table does not list the raygen shaders in the order of the program.
GPU_TEST_CASE("ray-tracing-raygen-entrypoint-table-order", ALL)
{
    if (!device->hasFeature(Feature::RayTracing))
        SKIP("ray tracing not supported");
    SKIP_IF_ARM64_WARP(device);

    ComPtr<IShaderProgram> program;
    REQUIRE_CALL(loadProgram(device, "test-ray-tracing-raygen-entrypoint", {"rayGenA", "rayGenC"}, program.writeRef()));

    ComPtr<IRayTracingPipeline> pipeline;
    RayTracingPipelineDesc pipelineDesc = {};
    pipelineDesc.program = program;
    REQUIRE_CALL(device->createRayTracingPipeline(pipelineDesc, pipeline.writeRef()));

    std::vector<const char*> rayGenNames;
    SUBCASE("reversed")
    {
        rayGenNames = {"rayGenC", "rayGenA"};
    }
    SUBCASE("second-only")
    {
        rayGenNames = {"rayGenC"};
    }
    SUBCASE("repeated")
    {
        rayGenNames = {"rayGenC", "rayGenC", "rayGenA"};
    }

    ComPtr<IShaderTable> shaderTable;
    ShaderTableDesc shaderTableDesc = {};
    shaderTableDesc.program = program;
    shaderTableDesc.rayGenShaderCount = (uint32_t)rayGenNames.size();
    shaderTableDesc.rayGenShaderEntryPointNames = rayGenNames.data();
    REQUIRE_CALL(device->createShaderTable(shaderTableDesc, shaderTable.writeRef()));

    const uint32_t width = 2;
    const uint32_t height = 2;

    BufferDesc bufferDesc;
    bufferDesc.size = width * height * sizeof(uint32_t);
    bufferDesc.usage = BufferUsage::UnorderedAccess | BufferUsage::CopySource;
    ComPtr<IBuffer> outputBuffer = device->createBuffer(bufferDesc, nullptr);
    REQUIRE(outputBuffer != nullptr);

    auto queue = device->getQueue(QueueType::Graphics);

    for (uint32_t recordIndex = 0; recordIndex < rayGenNames.size(); recordIndex++)
    {
        CAPTURE(recordIndex);
        const uint32_t valueA = 100 * (recordIndex + 1);
        const uint32_t valueC = 1000 * (recordIndex + 1);
        const uint32_t offsetsC[] = {5, 6, 7, 8};

        auto commandEncoder = queue->createCommandEncoder();

        auto passEncoder = commandEncoder->beginRayTracingPass();
        auto rootObject = passEncoder->bindPipeline(pipeline, shaderTable);
        auto cursorA = ShaderCursor(rootObject->getEntryPoint(0));
        cursorA["output"].setBinding(outputBuffer);
        cursorA["value"].setData<uint32_t>(valueA);
        auto cursorC = ShaderCursor(rootObject->getEntryPoint(1));
        cursorC["output"].setBinding(outputBuffer);
        cursorC["value"].setData<uint32_t>(valueC);
        cursorC["offsets"].setData(offsetsC, sizeof(offsetsC));
        passEncoder->dispatchRays(recordIndex, width, height, 1);
        passEncoder->end();

        queue->submit(commandEncoder->finish());

        std::array<uint32_t, 4> expected = {valueC + 5, valueC + 6, valueC + 7, valueC + 8};
        if (strcmp(rayGenNames[recordIndex], "rayGenA") == 0)
            expected = {valueA, valueA + 1, valueA + 2, valueA + 3};
        compareComputeResult(device, outputBuffer, expected);
    }
}
