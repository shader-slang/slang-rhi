#include "testing.h"

#if SLANG_WINDOWS_FAMILY
#include "sampling-profiler.h"
#endif

#include <chrono>
#include <cstdlib>
#include <string>

using namespace rhi;
using namespace rhi::testing;

static const char* kShaderSource = R"(
struct Params
{
    float values[256];
    StructuredBuffer<float> a;
    RWStructuredBuffer<float> res;
}
ParameterBlock<Params> params;

[shader("compute")]
[numthreads(32, 1, 1)]
void computeMain(uint3 tid: SV_DispatchThreadID)
{
    params.res[tid.x] = params.a[tid.x] + params.values[tid.x];
}
)";

using Clock = std::chrono::high_resolution_clock;

static double elapsedUs(Clock::time_point start, Clock::time_point end, uint32_t count)
{
    return std::chrono::duration<double, std::micro>(end - start).count() / count;
}

static double elapsedUs(Clock::time_point start, uint32_t count)
{
    return elapsedUs(start, Clock::now(), count);
}

static uint32_t getEnvUInt(const char* name, uint32_t defaultValue)
{
#if SLANG_WINDOWS_FAMILY
    char* value = nullptr;
    size_t len = 0;
    uint32_t result = defaultValue;
    if (_dupenv_s(&value, &len, name) == 0 && value)
    {
        result = (uint32_t)std::strtoul(value, nullptr, 10);
        free(value);
    }
    return result;
#else
    const char* value = std::getenv(name);
    return value ? (uint32_t)std::strtoul(value, nullptr, 10) : defaultValue;
#endif
}

// ShaderCursor::getField() relies on findFieldIndexByName() returning -1 for non-struct type layouts.
GPU_TEST_CASE("shader-cursor-find-field-non-struct", D3D12 | Vulkan)
{
    ComPtr<IShaderProgram> program;
    REQUIRE_CALL(loadComputeProgramFromSource(device, kShaderSource, program.writeRef()));
    ComPtr<IShaderObject> rootObject;
    REQUIRE_CALL(device->createRootShaderObject(program, rootObject.writeRef()));

    ShaderCursor root(rootObject);
    ShaderCursor params = root["params"];
    REQUIRE(params.isValid());
    CHECK_EQ(params.getTypeLayout()->getKind(), slang::TypeReflection::Kind::ParameterBlock);
    CHECK_EQ(params.getTypeLayout()->findFieldIndexByName("values"), -1);
    CHECK_EQ(params.getTypeLayout()->findFieldIndexByName("a"), -1);

    ShaderCursor values = params["values"];
    REQUIRE(values.isValid());
    CHECK_EQ(values.getTypeLayout()->findFieldIndexByName("a"), -1);
    CHECK_EQ(values[0].getTypeLayout()->findFieldIndexByName("a"), -1);
    CHECK_EQ(params["a"].getTypeLayout()->findFieldIndexByName("a"), -1);

    CHECK_EQ(params.getDereferenced().getTypeLayout()->findFieldIndexByName("a"), 1);
}

// CPU overhead micro-benchmarks for binding and dispatch recording.
// Set BENCH_N to change the number of iterations (default 10000).
// On Windows, set BENCH_SAMPLE=1 to print a sampling profile of recording and finish,
// and BENCH_CALLERS=func1,func2 to print the callers of the given functions.
GPU_TEST_CASE("benchmark-shader-cursor", D3D12 | Vulkan)
{
    ComPtr<IShaderProgram> program;
    REQUIRE_CALL(loadComputeProgramFromSource(device, kShaderSource, program.writeRef()));
    ComputePipelineDesc pipelineDesc = {};
    pipelineDesc.program = program;
    ComPtr<IComputePipeline> pipeline;
    REQUIRE_CALL(device->createComputePipeline(pipelineDesc, pipeline.writeRef()));

    BufferDesc bufferDesc = {};
    bufferDesc.size = 256 * sizeof(float);
    bufferDesc.elementSize = sizeof(float);
    bufferDesc.usage = BufferUsage::ShaderResource | BufferUsage::UnorderedAccess;
    ComPtr<IBuffer> bufA, bufRes;
    REQUIRE_CALL(device->createBuffer(bufferDesc, nullptr, bufA.writeRef()));
    REQUIRE_CALL(device->createBuffer(bufferDesc, nullptr, bufRes.writeRef()));

    auto queue = device->getQueue(QueueType::Graphics);
    const uint32_t N = getEnvUInt("BENCH_N", 10000);

    auto recordDispatch = [&](ICommandEncoder* encoder)
    {
        auto pass = encoder->beginComputePass();
        ShaderCursor c(pass->bindPipeline(pipeline));
        ShaderCursor p = c["params"];
        p["a"].setBinding(bufA);
        p["res"].setBinding(bufRes);
        pass->dispatchCompute(1, 1, 1);
        pass->end();
    };

    // Warmup
    for (int w = 0; w < 2; ++w)
    {
        auto encoder = queue->createCommandEncoder();
        for (uint32_t i = 0; i < 100; ++i)
            recordDispatch(encoder);
        queue->submit(encoder->finish());
        queue->waitOnHost();
    }

    fprintf(stderr, "\n");

    // Root shader object creation.
    {
        auto encoder = queue->createCommandEncoder();
        auto start = Clock::now();
        for (uint32_t i = 0; i < N; ++i)
        {
            auto pass = encoder->beginComputePass();
            pass->end();
        }
        fprintf(stderr, "[bench] beginComputePass+end: %.3f us\n", elapsedUs(start, N));
        start = Clock::now();
        for (uint32_t i = 0; i < N; ++i)
        {
            auto pass = encoder->beginComputePass();
            pass->bindPipeline(pipeline);
            pass->end();
        }
        fprintf(stderr, "[bench] beginComputePass+bindPipeline+end: %.3f us\n", elapsedUs(start, N));
        queue->submit(encoder->finish());
        queue->waitOnHost();

        start = Clock::now();
        for (uint32_t i = 0; i < N; ++i)
        {
            ComPtr<IShaderObject> obj;
            device->createRootShaderObject(program, obj.writeRef());
        }
        fprintf(stderr, "[bench] createRootShaderObject+release: %.3f us\n", elapsedUs(start, N));
    }

    // ShaderCursor access.
    {
        auto encoder = queue->createCommandEncoder();
        auto pass = encoder->beginComputePass();
        ShaderCursor c(pass->bindPipeline(pipeline));
        ShaderCursor p = c["params"];
        ShaderCursor values = p["values"];
        const uint32_t iters = 400;
        const uint32_t K = iters * 256;

        float v = 1.f;
        auto start = Clock::now();
        for (uint32_t it = 0; it < iters; ++it)
            for (uint32_t i = 0; i < 256; ++i)
                values[i].setData(v);
        fprintf(stderr, "[bench] values[i].setData: %.4f us/element\n", elapsedUs(start, K));

        ShaderCursor sink;
        start = Clock::now();
        for (uint32_t i = 0; i < K; ++i)
            sink = p["a"];
        fprintf(stderr, "[bench] params[\"a\"] (parameter block field): %.4f us\n", elapsedUs(start, K));

        ShaderCursor pd = p.getDereferenced();
        start = Clock::now();
        for (uint32_t i = 0; i < K; ++i)
            sink = pd["a"];
        fprintf(stderr, "[bench] params.getDereferenced()[\"a\"] (struct field): %.4f us\n", elapsedUs(start, K));

        ShaderCursor pa = p["a"];
        Binding binding(bufA);
        start = Clock::now();
        for (uint32_t i = 0; i < K; ++i)
            pa.setBinding(binding);
        fprintf(stderr, "[bench] setBinding: %.4f us\n", elapsedUs(start, K));

        pass->end();
        queue->submit(encoder->finish());
        queue->waitOnHost();
    }

    // Full dispatch recording with a per-phase breakdown.
    {
        enum
        {
            kBegin,
            kBind,
            kCursor,
            kSetBinding,
            kDispatch,
            kEnd,
            kCount
        };
        const char* names[] = {
            "beginComputePass",
            "bindPipeline",
            "cursor [\"params\"]",
            "2x setBinding",
            "dispatchCompute",
            "end",
        };
        double t[kCount] = {};
        auto encoder = queue->createCommandEncoder();
        auto start = Clock::now();
        for (uint32_t i = 0; i < N; ++i)
        {
            auto t0 = Clock::now();
            auto pass = encoder->beginComputePass();
            auto t1 = Clock::now();
            IShaderObject* rootObject = pass->bindPipeline(pipeline);
            auto t2 = Clock::now();
            ShaderCursor c(rootObject);
            ShaderCursor p = c["params"];
            auto t3 = Clock::now();
            p["a"].setBinding(bufA);
            p["res"].setBinding(bufRes);
            auto t4 = Clock::now();
            pass->dispatchCompute(1, 1, 1);
            auto t5 = Clock::now();
            pass->end();
            auto t6 = Clock::now();
            t[kBegin] += elapsedUs(t0, t1, N);
            t[kBind] += elapsedUs(t1, t2, N);
            t[kCursor] += elapsedUs(t2, t3, N);
            t[kSetBinding] += elapsedUs(t3, t4, N);
            t[kDispatch] += elapsedUs(t4, t5, N);
            t[kEnd] += elapsedUs(t5, t6, N);
        }
        auto recorded = Clock::now();
        auto commandBuffer = encoder->finish();
        auto finished = Clock::now();
        fprintf(
            stderr,
            "[bench] full dispatch: %.3f us (finish %.3f us)\n",
            elapsedUs(start, recorded, N),
            elapsedUs(recorded, finished, N)
        );
        for (int k = 0; k < kCount; ++k)
            fprintf(stderr, "[bench]   %-20s %.3f us\n", names[k], t[k]);
        queue->submit(commandBuffer);
        queue->waitOnHost();
    }

#if SLANG_WINDOWS_FAMILY
    // Sampling profile of recording and finish.
    if (getEnvUInt("BENCH_SAMPLE", 0))
    {
        const uint32_t rounds = 10;
        sampling::Profiler recordProfiler, finishProfiler;
        for (uint32_t r = 0; r < rounds; ++r)
        {
            auto encoder = queue->createCommandEncoder();
            if (r == 0)
                recordProfiler.start(40);
            for (uint32_t i = 0; i < N; ++i)
                recordDispatch(encoder);
            if (r == rounds - 1)
                recordProfiler.stop();
            if (r == 0)
                finishProfiler.start(40);
            queue->submit(encoder->finish());
            queue->waitOnHost();
        }
        finishProfiler.stop();
        recordProfiler.report("recording", 45);
        finishProfiler.report("finish", 30, "finish");

        char* callers = nullptr;
        size_t len = 0;
        if (_dupenv_s(&callers, &len, "BENCH_CALLERS") == 0 && callers)
        {
            std::string list = callers;
            free(callers);
            size_t pos = 0;
            while (pos <= list.size())
            {
                size_t end = list.find(',', pos);
                if (end == std::string::npos)
                    end = list.size();
                recordProfiler.reportCallers(list.substr(pos, end - pos).c_str());
                pos = end + 1;
            }
        }
    }
#endif
}
