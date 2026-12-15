#include "pipeline-resolver.h"

#include "command-list.h"
#include "core/task-pool.h"
#include "device.h"
#include "pipeline.h"
#include "shader.h"
#include "shader-object.h"

#include <cstdint>
#include <unordered_map>

namespace rhi {

namespace {

struct PipelineKeyHasher
{
    size_t operator()(const PipelineKey& key) const { return key.hash; }
};

struct PipelineRequest
{
    PipelineKey key = {};
    RefPtr<Pipeline> pipeline;
    ExtendedShaderObjectTypeListObject* specializationArgs = nullptr;
    std::vector<const CommandList::CommandSlot*> commands;

    RefPtr<ShaderProgram> program;
    /// Index into PipelineResolver::m_programs, or SIZE_MAX if no program needs to be compiled.
    size_t programIndex = SIZE_MAX;
    RefPtr<Pipeline> concretePipeline;
    Result result = SLANG_OK;
    bool created = false;
};

struct ProgramWork
{
    RefPtr<ShaderProgram> program;
    std::unique_lock<std::mutex> compileLock;
    std::vector<CompiledEntryPoint> entryPoints;
    Result result = SLANG_OK;

    explicit ProgramWork(ShaderProgram* program_)
        : program(program_)
        , compileLock(program_->m_compileMutex)
    {
    }

    ProgramWork(ProgramWork&&) = default;
    ProgramWork& operator=(ProgramWork&&) = default;
    ProgramWork(const ProgramWork&) = delete;
    ProgramWork& operator=(const ProgramWork&) = delete;
};

class PipelineResolver
{
public:
    /// Resolve the virtual pipelines referenced by a command list and patch its commands.
    PipelineResolver(Device* device, CommandList* commandList)
        : m_device(device)
        , m_commandList(commandList)
    {
    }

    /// Resolve a list of pipelines ahead of use. Pipelines that are not virtual or that
    /// require specialization are ignored.
    PipelineResolver(Device* device, std::span<Pipeline* const> pipelines)
        : m_device(device)
        , m_pipelines(pipelines)
    {
    }

    Result resolve()
    {
        std::lock_guard<std::mutex> resolutionLock(m_device->m_pipelineResolutionMutex);

        // In serial mode everything runs on the calling thread, in the order it was collected. The CPU backend
        // needs no special case: it has no entry points to compile and does not support parallel pipeline creation.
        m_parallel = m_device->m_pipelineCompilationMode == PipelineCompilationMode::Parallel;

        SLANG_RETURN_ON_FAIL(collectRequests());

        // A failure only affects the requests that depend on the failing program or pipeline. All other
        // requests are still compiled and published, then the first failure is returned.
        preparePrograms();
        compilePrograms();
        createPipelines();
        finalize();

        for (const auto& request : m_requests)
            SLANG_RETURN_ON_FAIL(request.result);
        return SLANG_OK;
    }

private:
    static void getCommandPipeline(
        CommandList* commandList,
        const CommandList::CommandSlot* command,
        Pipeline*& outPipeline,
        ExtendedShaderObjectTypeListObject*& outSpecializationArgs
    )
    {
        outPipeline = nullptr;
        outSpecializationArgs = nullptr;
        switch (command->id)
        {
        case CommandID::SetRenderState:
        {
            auto& cmd = commandList->getCommand<commands::SetRenderState>(command);
            outPipeline = checked_cast<RenderPipeline*>(cmd.pipeline);
            outSpecializationArgs = static_cast<ExtendedShaderObjectTypeListObject*>(cmd.specializationArgs);
            break;
        }
        case CommandID::SetComputeState:
        {
            auto& cmd = commandList->getCommand<commands::SetComputeState>(command);
            outPipeline = checked_cast<ComputePipeline*>(cmd.pipeline);
            outSpecializationArgs = static_cast<ExtendedShaderObjectTypeListObject*>(cmd.specializationArgs);
            break;
        }
        case CommandID::SetRayTracingState:
        {
            auto& cmd = commandList->getCommand<commands::SetRayTracingState>(command);
            outPipeline = checked_cast<RayTracingPipeline*>(cmd.pipeline);
            outSpecializationArgs = static_cast<ExtendedShaderObjectTypeListObject*>(cmd.specializationArgs);
            break;
        }
        default:
            break;
        }
    }

    static void patchCommand(
        CommandList* commandList,
        const CommandList::CommandSlot* command,
        Pipeline* concretePipeline
    )
    {
        switch (command->id)
        {
        case CommandID::SetRenderState:
        {
            auto& cmd = commandList->getCommand<commands::SetRenderState>(command);
            cmd.pipeline = checked_cast<RenderPipeline*>(concretePipeline);
            cmd.specializationArgs = nullptr;
            break;
        }
        case CommandID::SetComputeState:
        {
            auto& cmd = commandList->getCommand<commands::SetComputeState>(command);
            cmd.pipeline = checked_cast<ComputePipeline*>(concretePipeline);
            cmd.specializationArgs = nullptr;
            break;
        }
        case CommandID::SetRayTracingState:
        {
            auto& cmd = commandList->getCommand<commands::SetRayTracingState>(command);
            cmd.pipeline = checked_cast<RayTracingPipeline*>(concretePipeline);
            cmd.specializationArgs = nullptr;
            break;
        }
        default:
            break;
        }
    }

    /// Collect the deduplicated requests for the virtual pipelines to resolve, patching commands that already
    /// reference a concrete pipeline. Prepared pipelines are only resolved when they are virtual and do not
    /// require specialization.
    Result collectRequests()
    {
        if (m_commandList)
        {
            for (auto command = m_commandList->getCommands(); command; command = command->next)
            {
                Pipeline* pipeline;
                ExtendedShaderObjectTypeListObject* specializationArgs;
                getCommandPipeline(m_commandList, command, pipeline, specializationArgs);
                if (!pipeline)
                    continue;
                if (!pipeline->isVirtual())
                {
                    patchCommand(m_commandList, command, pipeline);
                    continue;
                }
                SLANG_RETURN_ON_FAIL(addRequest(pipeline, specializationArgs, command));
            }
        }
        else
        {
            for (Pipeline* pipeline : m_pipelines)
            {
                if (!pipeline->isVirtual() || pipeline->m_program->isSpecializable())
                    continue;
                SLANG_RETURN_ON_FAIL(addRequest(pipeline, nullptr, nullptr));
            }
        }
        return SLANG_OK;
    }

    /// Add a virtual pipeline to resolve, keyed by pipeline and specialization arguments. `command` is the
    /// command to patch with the concrete pipeline, or null for a pipeline prepared ahead of use.
    Result addRequest(
        Pipeline* pipeline,
        ExtendedShaderObjectTypeListObject* specializationArgs,
        const CommandList::CommandSlot* command
    )
    {
        PipelineKey key(pipeline);
        bool isSpecializable = pipeline->m_program->isSpecializable();
        if (isSpecializable)
        {
            if (!specializationArgs)
                return SLANG_FAIL;
            for (ShaderComponentID componentID : specializationArgs->componentIDs)
                key.specializationArgs.push_back(componentID);
        }
        key.updateHash();

        auto [it, inserted] = m_requestMap.emplace(key, m_requests.size());
        if (inserted)
        {
            PipelineRequest request;
            request.key = key;
            request.pipeline = pipeline;
            request.specializationArgs = specializationArgs;
            if (isSpecializable)
                request.concretePipeline = m_device->m_shaderCache.getSpecializedPipeline(key);
            else
                request.concretePipeline = pipeline->getConcretePipeline();
            m_requests.push_back(std::move(request));
        }
        if (command)
            m_requests[it->second].commands.push_back(command);
        return SLANG_OK;
    }

    /// Collect the programs to compile. Failures are recorded in the affected requests and programs.
    void preparePrograms()
    {
        std::unordered_map<ShaderProgram*, size_t> programMap;

        for (auto& request : m_requests)
        {
            if (request.concretePipeline)
                continue;

            request.program = request.pipeline->m_program;
            if (request.program->isSpecializable())
            {
                RefPtr<ShaderProgram> specializedProgram;
                request.result = m_device->getSpecializedProgram(
                    request.program,
                    *request.specializationArgs,
                    specializedProgram.writeRef()
                );
                if (SLANG_FAILED(request.result))
                    continue;
                request.program = specializedProgram;
            }

            auto [it, inserted] = programMap.emplace(request.program, m_programs.size());
            if (inserted)
            {
                m_programs.emplace_back(request.program);
                ProgramWork& programWork = m_programs.back();
                if (!programWork.program->m_compiledShaders)
                {
                    programWork.result =
                        programWork.program->prepareEntryPointCompilation(m_device, programWork.entryPoints);
                    if (SLANG_FAILED(programWork.result))
                        programWork.entryPoints.clear();
                }
            }
            request.programIndex = it->second;
        }
    }

    /// Compile the collected programs. Failures are recorded in the affected programs and requests.
    void compilePrograms()
    {
        std::vector<ShaderProgram::EntryPointCompilation> work;
        for (auto& program : m_programs)
            if (SLANG_SUCCEEDED(program.result))
                for (auto& entryPoint : program.entryPoints)
                    work.push_back({program.program, &entryPoint});

        ShaderProgram::compileEntryPoints(m_device, work, m_parallel);

        for (auto& program : m_programs)
        {
            if (SLANG_FAILED(program.result))
                continue;
            for (const auto& entryPoint : program.entryPoints)
            {
                if (SLANG_FAILED(entryPoint.result))
                {
                    program.result = entryPoint.result;
                    break;
                }
            }
        }

        // Backend module containers are populated serially. Pipeline workers only read them afterwards.
        // Programs with a failed entry point are not installed, so they are compiled again on their next use.
        // Installing an empty list is how a program with no entry points to generate (the CPU device) and an
        // already compiled program are marked as compiled.
        for (auto& program : m_programs)
        {
            if (SLANG_SUCCEEDED(program.result))
                program.result = program.program->installCompiledEntryPoints(program.entryPoints);
            program.compileLock.unlock();
        }

        for (auto& request : m_requests)
        {
            if (request.programIndex != SIZE_MAX && SLANG_FAILED(m_programs[request.programIndex].result))
                request.result = m_programs[request.programIndex].result;
        }
    }

    static void createPipeline(Device* device, PipelineRequest* request)
    {
        request->created = true;
        request->result = device->pushCudaContext();
        if (SLANG_FAILED(request->result))
            return;

        request->result =
            device->createConcretePipeline(request->pipeline, request->program, request->concretePipeline);
        Result popResult = device->popCudaContext();
        if (SLANG_SUCCEEDED(request->result))
            request->result = popResult;
    }

    /// Create the concrete pipelines. Failures are recorded in the affected requests.
    void createPipelines()
    {
        std::vector<PipelineRequest*> requests;
        for (auto& request : m_requests)
            if (!request.concretePipeline && SLANG_SUCCEEDED(request.result))
                requests.push_back(&request);

        // Only backends that can create backend pipeline objects concurrently use helpers here.
        parallelFor(
            globalTaskPool(),
            requests.size(),
            [&](size_t i)
            {
                createPipeline(m_device, requests[i]);
            },
            m_parallel && m_device->m_supportsParallelPipelineCreation
        );
    }

    void finalize()
    {
        for (auto& request : m_requests)
        {
            if (SLANG_FAILED(request.result) || !request.concretePipeline)
                continue;

            if (request.created)
            {
                if (request.pipeline->m_program->isSpecializable())
                    m_device->m_shaderCache.addSpecializedPipeline(request.key, request.concretePipeline);
                else
                    request.pipeline->setConcretePipeline(request.concretePipeline);
            }

            for (const auto* command : request.commands)
                patchCommand(m_commandList, command, request.concretePipeline);
        }
    }

    Device* m_device;
    CommandList* m_commandList = nullptr;
    std::span<Pipeline* const> m_pipelines;
    /// Whether compilation and pipeline creation use the task pool. Otherwise everything resolves serially.
    bool m_parallel = false;
    std::vector<PipelineRequest> m_requests;
    /// Maps a pipeline key to its index in m_requests.
    std::unordered_map<PipelineKey, size_t, PipelineKeyHasher> m_requestMap;
    std::vector<ProgramWork> m_programs;
};

} // namespace

Result resolvePipelines(Device* device, CommandList* commandList)
{
    PipelineResolver resolver(device, commandList);
    return resolver.resolve();
}

Result preparePipelines(Device* device, std::span<Pipeline* const> pipelines)
{
    PipelineResolver resolver(device, pipelines);
    return resolver.resolve();
}

} // namespace rhi
