#include "testing.h"

#include <chrono>
#include <cinttypes>
#include <functional>

using namespace rhi;
using namespace rhi::testing;

struct Shader
{
    ComPtr<IShaderProgram> program;
    slang::ProgramLayout* reflection = nullptr;
    ComputePipelineDesc pipelineDesc = {};
    ComPtr<IComputePipeline> pipeline;
};

// Records `DISPATCH_COUNT_PER_SUBMIT` dispatches that each bind the shader parameters through
// `bindParameters`, and reports the CPU time spent recording and submitting them.
static void runCommandBenchmark(
    IDevice* device,
    const char* moduleName,
    const char* entryPointName,
    const std::function<void(ShaderCursor&)>& bindParameters
)
{
    Shader shader;
    REQUIRE_CALL(loadAndLinkProgram(device, moduleName, entryPointName, shader.program.writeRef(), &shader.reflection));
    shader.pipelineDesc.program = shader.program.get();
    REQUIRE_CALL(device->createComputePipeline(shader.pipelineDesc, shader.pipeline.writeRef()));

    uint32_t DISPATCH_COUNT_PER_SUBMIT = 10000;
    uint32_t SUBMIT_COUNT = 1;
    // uint32_t DISPATCH_COUNT_PER_SUBMIT = 1;
    // uint32_t SUBMIT_COUNT = 100000;

    auto queue = device->getQueue(QueueType::Graphics);

    std::chrono::time_point<std::chrono::high_resolution_clock> start, end;

    {
        auto commandEncoder = queue->createCommandEncoder();

        for (uint32_t submitIndex = 0; submitIndex < SUBMIT_COUNT + 1; ++submitIndex)
        {
            if (submitIndex == 1)
            {
                start = std::chrono::high_resolution_clock::now();
            }

            for (uint32_t dispatchIndex = 0; dispatchIndex < DISPATCH_COUNT_PER_SUBMIT; ++dispatchIndex)
            {
                auto computePass = commandEncoder->beginComputePass();
                auto shaderObject = computePass->bindPipeline(shader.pipeline);

                ShaderCursor cursor(shaderObject);
                bindParameters(cursor);

                computePass->dispatchCompute(1, 1, 1);
                computePass->end();
            }

            queue->submit(commandEncoder->finish());
            commandEncoder = queue->createCommandEncoder();
        }
    }

    end = std::chrono::high_resolution_clock::now();
    int64_t duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
    fprintf(stderr, ": Duration: %" PRIi64 " ms)", duration);

    queue->waitOnHost();
}

static ComPtr<IBuffer> createBenchmarkBuffer(IDevice* device, BufferUsage usage, const float* initialData)
{
    BufferDesc bufferDesc = {};
    bufferDesc.size = 32 * sizeof(float);
    bufferDesc.format = Format::Undefined;
    bufferDesc.elementSize = sizeof(float);
    bufferDesc.memoryType = MemoryType::DeviceLocal;
    bufferDesc.usage = usage;
    ComPtr<IBuffer> buffer;
    REQUIRE_CALL(device->createBuffer(bufferDesc, initialData, buffer.writeRef()));
    return buffer;
}

GPU_TEST_CASE("benchmark-command", ALL)
{
    if (!device->hasFeature(Feature::ParameterBlock))
        SKIP("no support for parameter blocks");

    float initialData[32];
    for (int i = 0; i < 32; ++i)
    {
        initialData[i] = (float)i;
    }
    BufferUsage inputUsage = BufferUsage::ShaderResource | BufferUsage::CopyDestination;
    ComPtr<IBuffer> bufA = createBenchmarkBuffer(device, inputUsage, initialData);
    ComPtr<IBuffer> bufB = createBenchmarkBuffer(device, inputUsage, nullptr);
    ComPtr<IBuffer> bufC =
        createBenchmarkBuffer(device, BufferUsage::UnorderedAccess | BufferUsage::CopySource, nullptr);

    runCommandBenchmark(
        device,
        "test-benchmark-command",
        "addkernel",
        [&](ShaderCursor& cursor)
        {
            ShaderCursor block = cursor["addKernelData"];
            block["a"].setBinding(bufA);
            block["b"].setBinding(bufB);
            block["res"].setBinding(bufC);
            int count = 32;
            block["count"].setData(&count);
        }
    );
}

// Same as "benchmark-command", but binds 65 descriptors per dispatch to measure
// per-descriptor binding cost.
GPU_TEST_CASE("benchmark-command-descriptors", ALL)
{
    if (!device->hasFeature(Feature::ParameterBlock))
        SKIP("no support for parameter blocks");

    float initialData[32];
    for (int i = 0; i < 32; ++i)
    {
        initialData[i] = (float)i;
    }
    BufferUsage inputUsage = BufferUsage::ShaderResource | BufferUsage::CopyDestination;
    std::vector<ComPtr<IBuffer>> inputs;
    for (int i = 0; i < 64; ++i)
        inputs.push_back(createBenchmarkBuffer(device, inputUsage, initialData));
    ComPtr<IBuffer> result =
        createBenchmarkBuffer(device, BufferUsage::UnorderedAccess | BufferUsage::CopySource, nullptr);

    runCommandBenchmark(
        device,
        "test-benchmark-command-descriptors",
        "sumKernel",
        [&](ShaderCursor& cursor)
        {
            ShaderCursor block = cursor["data"];
            ShaderCursor inputsCursor = block["inputs"];
            for (uint32_t i = 0; i < 64; ++i)
                inputsCursor[i].setBinding(inputs[i]);
            block["res"].setBinding(result);
            int count = 32;
            block["count"].setData(&count);
        }
    );
}
