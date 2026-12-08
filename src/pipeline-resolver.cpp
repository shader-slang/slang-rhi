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

        if (m_device->m_pipelineCompilationMode == PipelineCompilationMode::Serial ||
            m_device->getInfo().deviceType == DeviceType::CPU)
        {
            return m_commandList ? resolveSerial() : resolveListSerial();
        }

        SLANG_RETURN_ON_FAIL(m_commandList ? collectRequests() : collectListRequests());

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

    Result resolveSerial()
    {
        for (auto command = m_commandList->getCommands(); command; command = command->next)
        {
            Pipeline* pipeline;
            ExtendedShaderObjectTypeListObject* specializationArgs;
            getCommandPipeline(m_commandList, command, pipeline, specializationArgs);
            if (!pipeline)
                continue;

            Pipeline* concretePipeline = nullptr;
            SLANG_RETURN_ON_FAIL(m_device->getConcretePipeline(pipeline, specializationArgs, concretePipeline));
            patchCommand(m_commandList, command, concretePipeline);
        }
        return SLANG_OK;
    }

    /// Prepared pipelines are only resolved when they are virtual and do not require specialization.
    static bool isPreparable(Pipeline* pipeline)
    {
        return pipeline && pipeline->isVirtual() && !pipeline->m_program->isSpecializable();
    }

    Result resolveListSerial()
    {
        // Keep preparing the remaining pipelines after a failure, then return the first failure.
        Result firstFailure = SLANG_OK;
        for (Pipeline* pipeline : m_pipelines)
        {
            if (!isPreparable(pipeline))
                continue;
            Pipeline* concretePipeline = nullptr;
            Result result = m_device->getConcretePipeline(pipeline, nullptr, concretePipeline);
            if (SLANG_FAILED(result) && SLANG_SUCCEEDED(firstFailure))
                firstFailure = result;
        }
        return firstFailure;
    }

    /// Add a request for a virtual pipeline, deduplicating by pipeline key.
    /// `command` is the command to patch once resolved, or nullptr when preparing pipelines ahead of use.
    Result addRequest(
        std::unordered_map<PipelineKey, size_t, PipelineKeyHasher>& requestMap,
        Pipeline* pipeline,
        ExtendedShaderObjectTypeListObject* specializationArgs,
        const CommandList::CommandSlot* command
    )
    {
        PipelineKey key(pipeline);
        if (pipeline->m_program->isSpecializable())
        {
            if (!specializationArgs)
                return SLANG_FAIL;
            for (ShaderComponentID componentID : specializationArgs->componentIDs)
                key.specializationArgs.push_back(componentID);
        }
        key.updateHash();

        auto [it, inserted] = requestMap.emplace(key, m_requests.size());
        if (inserted)
        {
            PipelineRequest request;
            request.key = key;
            request.pipeline = pipeline;
            request.specializationArgs = specializationArgs;
            if (command)
                request.commands.push_back(command);

            if (pipeline->m_program->isSpecializable())
                request.concretePipeline = m_device->m_shaderCache.getSpecializedPipeline(key);
            else
                request.concretePipeline = pipeline->getConcretePipeline();

            m_requests.push_back(std::move(request));
        }
        else if (command)
        {
            m_requests[it->second].commands.push_back(command);
        }
        return SLANG_OK;
    }

    Result collectRequests()
    {
        std::unordered_map<PipelineKey, size_t, PipelineKeyHasher> requestMap;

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

            SLANG_RETURN_ON_FAIL(addRequest(requestMap, pipeline, specializationArgs, command));
        }
        return SLANG_OK;
    }

    Result collectListRequests()
    {
        std::unordered_map<PipelineKey, size_t, PipelineKeyHasher> requestMap;

        for (Pipeline* pipeline : m_pipelines)
        {
            if (!isPreparable(pipeline))
                continue;
            SLANG_RETURN_ON_FAIL(addRequest(requestMap, pipeline, nullptr, nullptr));
        }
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
        struct EntryPointWork
        {
            ShaderProgram* program;
            CompiledEntryPoint* entryPoint;
        };
        std::vector<EntryPointWork> work;
        for (auto& program : m_programs)
            if (SLANG_SUCCEEDED(program.result))
                for (auto& entryPoint : program.entryPoints)
                    work.push_back({program.program, &entryPoint});

        // TODO: Slang exposes only cumulative global compiler timing, so compiler time can only be attributed
        // to individual compilation reports when entry points compile serially, which parallelFor does for a
        // single entry point or a task pool without workers.
        ITaskPool* taskPool = globalTaskPool();
        bool measureCompilerTime = work.size() <= 1 || taskPool->getWorkerCount() == 0;
        parallelFor(
            taskPool,
            work.size(),
            [&](size_t i)
            {
                work[i].entryPoint->result =
                    work[i].program->compileEntryPoint(m_device, *work[i].entryPoint, measureCompilerTime);
            }
        );

        for (auto& program : m_programs)
        {
            if (SLANG_FAILED(program.result))
                continue;
            for (const auto& entryPoint : program.entryPoints)
            {
                program.program->reportEntryPointCompilation(m_device, entryPoint);
                if (SLANG_FAILED(entryPoint.result) && SLANG_SUCCEEDED(program.result))
                    program.result = entryPoint.result;
            }
        }

        // Backend module containers are populated serially. Pipeline workers only read them afterwards.
        // Programs with a failed entry point are not installed, so they are compiled again on their next use.
        for (auto& program : m_programs)
        {
            if (SLANG_SUCCEEDED(program.result) && !program.entryPoints.empty())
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
        std::vector<PipelineRequest*> workerRequests;
        std::vector<PipelineRequest*> callerRequests;
        for (auto& request : m_requests)
        {
            if (!request.concretePipeline && SLANG_SUCCEEDED(request.result))
            {
                if (m_device->canCreatePipelineOnTaskPool(request.pipeline))
                    workerRequests.push_back(&request);
                else
                    callerRequests.push_back(&request);
            }
        }

        parallelFor(
            globalTaskPool(),
            workerRequests.size(),
            [&](size_t i)
            {
                createPipeline(m_device, workerRequests[i]);
            }
        );

        // Caller-only requests run on the calling thread after task-pool work completes.
        for (PipelineRequest* request : callerRequests)
            createPipeline(m_device, request);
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
                {
                    m_device->m_shaderCache.addSpecializedPipeline(request.key, request.concretePipeline);
                }
                else
                {
                    request.pipeline->setConcretePipeline(request.concretePipeline);
                }
            }

            for (const auto* command : request.commands)
                patchCommand(m_commandList, command, request.concretePipeline);
        }
    }

    Device* m_device;
    CommandList* m_commandList = nullptr;
    std::span<Pipeline* const> m_pipelines;
    std::vector<PipelineRequest> m_requests;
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
