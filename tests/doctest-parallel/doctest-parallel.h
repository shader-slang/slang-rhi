// doctest-parallel: a process-based parallel runner for doctest.
// Requires C++17, native OS processes/threads, and an unmodified doctest.h.
// This header has no Slang or RHI dependencies.
//
// Integration
// -----------
// Copy this file alongside doctest.h. In exactly one translation unit, define
// DOCTEST_PARALLEL_IMPLEMENT before including it. Define DOCTEST_CONFIG_IMPLEMENT
// there too if that translation unit also provides doctest's implementation:
//
//   #define DOCTEST_CONFIG_IMPLEMENT
//   #define DOCTEST_PARALLEL_IMPLEMENT
//   #include "doctest-parallel.h"
//   int main(int argc, char** argv) {
//       if (auto result = doctest::parallel::run(argc, argv)) return *result;
//       return doctest::Context(argc, argv).run();
//   }
//
// Use a custom main instead of DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN. Other test
// files can include doctest.h normally. With CMake, enable cxx_std_17 and link
// Threads::Threads. No additional runtime library is required.
//
// If the extension is implemented in a shared library, define
// DOCTEST_PARALLEL_CONFIG_IMPLEMENTATION_IN_DLL in its implementation and consumers.
// This uses doctest's export/import macros independently of doctest's DLL setting.
//
// Command line
// ------------
//   ./my-tests -jobs=4
//   ./my-tests -jobs=2 -test-timeout=60 -tc="buffer-*"
//
// -jobs=N enables N persistent workers; -test-timeout=SECONDS limits each test
// assignment, worker startup, and worker shutdown. Both require positive integers;
// there is no timeout by default. Like doctest, options accept one or two leading
// dashes and use '=' before a value. The last occurrence of an option wins;
// when enabled, unprefixed options take precedence over prefixed options.
// DOCTEST_CONFIG_OPTIONS_PREFIX and DOCTEST_CONFIG_NO_UNPREFIXED_OPTIONS apply to
// these options as well as doctest's own options. Configuration macros must match
// across translation units; DOCTEST_CONFIG_NO_SHORT_MACRO_NAMES is also supported.
//
// Without -jobs, or for queries such as -list-test-cases, run() returns nullopt:
// the caller should execute its normal sequential path. Otherwise the returned
// integer is the overall exit code. Empty selections and -out file output also
// use the sequential path, preserving caller validation and complete reports.
// Filters, subcases, skip decorators, and -first/-last ranges remain under
// doctest's control. Tests are ordered by name
// for stable assignment. Discovery uses doctest's public query/reporter APIs.
//
// Adapting an existing harness
// ---------------------------
// Pass an Options object (documented below) for project-specific behavior. Parse
// project-wide options before calling run(). Put expensive resource initialization
// in workerStart so discovery does not initialize devices or compiler sessions.
// Workers relaunch the same executable with its original arguments and an internal
// worker option. Each assignment uses a fresh doctest context, while process-wide
// caches survive between assignments. run() preserves a previously installed context.
//
// configureContext must select matching tests in discovery and execution; scheduling
// and reporter options are applied afterward. Worker reporters receive a complete
// doctest run for each assignment. Select a reporter that emits only per-test output
// if the harness should omit per-assignment banners and summaries. Use workerStart
// and workerStop for operations whose lifetime spans the entire worker process.
//
// collectData/onResult transport optional per-assignment metadata, up to 64 KiB of
// arbitrary binary data. Metadata is valid only for completed assignments. onResult
// calls are serialized in completion order. coordinatorStop can validate aggregated
// results. Startup and cleanup failures affect the overall exit code independently
// of assignment results. Callbacks must not throw; calls to run() must be sequential.
//
// Process and output behavior
// ---------------------------
// Each worker talks to the coordinator over two dedicated pipes (inherited
// handles on Windows, descriptors 3 and 4 on POSIX); standard input is the null
// device. Standard output/error go to a per-worker log file from process creation
// onward, so early output cannot corrupt the protocol and verbose diagnostics
// cannot deadlock a pipe. The coordinator replays each log after every assignment
// and writes all of its own output to stdout, so failure messages stay next to the
// log they refer to. The run ends with a list of every failed test and worker.
// Default logs use a unique system temporary directory removed when the
// coordinator finishes. A supplied logDirectory belongs to the caller and must
// be isolated per run; the extension does not remove it. Aggregate XML/JUnit output
// is not provided.
//
// Assertion failures leave a worker available for the next test. Crashes/timeouts
// fail the assigned test without retrying it; a replacement worker continues the
// queue. Final process exit codes are checked even after workerStop succeeds.
// A forcibly terminated worker may leave project-owned temporary files behind.
// Assignments validate test identity (name, suite, file, line) against discovery.
//
// Tests must tolerate independent processes and varying execution order. Shared
// files, GPU adapters, and other external resources still need project coordination;
// there is no exclusive-resource scheduling API. Each worker consumes additional
// CPU/GPU memory. Start with two or four workers.

#ifndef DOCTEST_PARALLEL_INCLUDED
#define DOCTEST_PARALLEL_INCLUDED

#include <doctest.h>
#include <functional>
#include <optional>
#include <string>

#ifdef DOCTEST_PARALLEL_CONFIG_IMPLEMENTATION_IN_DLL
#ifdef DOCTEST_PARALLEL_IMPLEMENT
#define DOCTEST_PARALLEL_INTERFACE DOCTEST_SYMBOL_EXPORT
#else
#define DOCTEST_PARALLEL_INTERFACE DOCTEST_SYMBOL_IMPORT
#endif
#else
#define DOCTEST_PARALLEL_INTERFACE
#endif

namespace doctest {
namespace parallel {

struct Result
{
    std::string name;
    int exitCode = 1;
    unsigned executed = 0;
    unsigned skipped = 0;
    bool workerFailed = false;
    double seconds = 0;
    std::string data;
};

struct Options
{
    std::string reporters = "console";
    // Called in each worker, after output redirection. Return nonzero to fail.
    // workerStop runs before returning to main; final process exit also matters.
    std::function<int(const std::string& logPath)> workerStart;
    std::function<int()> workerStop;
    // Applied to fresh contexts before the runner sets scheduling/reporting options.
    std::function<void(doctest::Context&)> configureContext;
    // Optional custom runtime skip detection; doctest skip decorators work normally.
    std::function<bool(const doctest::TestCaseData&)> isSkipped;
    // Collect per-assignment metadata (up to 64 KiB, including binary data).
    std::function<std::string()> collectData;
    // Coordinator callbacks. onResult calls are serialized, in completion order.
    std::function<void(const Result&)> onResult;
    std::function<void()> coordinatorStart;
    std::function<int()> coordinatorStop;
    // Optional caller-owned log directory. Otherwise a temporary directory is
    // created and removed automatically. Supply an isolated directory per run.
    std::function<std::string()> logDirectory;
};

// No value means a query or sequential invocation: run the existing main path.
// Initialize process-wide project options before calling this function. Worker
// hooks should initialize test resources; the coordinator never executes tests.
// Calls must be sequential within a process. Callback exceptions are not caught.
DOCTEST_PARALLEL_INTERFACE std::optional<int> run(int argc, const char* const* argv, const Options& options = {});

} // namespace parallel
} // namespace doctest

#endif // DOCTEST_PARALLEL_INCLUDED

#if defined(DOCTEST_PARALLEL_IMPLEMENT) && !defined(DOCTEST_PARALLEL_IMPLEMENTED)
#define DOCTEST_PARALLEL_IMPLEMENTED

#ifndef DOCTEST_CONFIG_OPTIONS_PREFIX
#define DOCTEST_CONFIG_OPTIONS_PREFIX "dt-"
#endif

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>
#include <string_view>

#ifdef DOCTEST_PLATFORM_WINDOWS
#ifndef NOMINMAX
#define DOCTEST_PARALLEL_UNDEF_NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifdef DOCTEST_PARALLEL_UNDEF_NOMINMAX
#undef NOMINMAX
#undef DOCTEST_PARALLEL_UNDEF_NOMINMAX
#endif
#include <io.h>
#include <fcntl.h>
#else
#include <fcntl.h>
#include <spawn.h>
#include <poll.h>
#include <signal.h>
#include <pthread.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace doctest {
namespace parallel {
namespace detail {

// Query and execution results come exclusively from doctest's public reporter API.
struct Assignment
{
    unsigned ordinal;
    std::string name;
    uint64_t identity;
};
static std::vector<Assignment> sAssignments;
static unsigned sExecuted = 0;
static unsigned sSkipped = 0;
static uint64_t sIdentity = 0;
static bool sSequential = false;
static const Options* sOptions = nullptr;

// Fixed hashing keeps assignment validation independent of process address layout
// and distinguishes same-named tests in different suites or source locations.
static uint64_t identity(const doctest::TestCaseData& test)
{
    uint64_t hash = UINT64_C(14695981039346656037);
    std::string key = std::string(test.m_name) + '\n' + test.m_test_suite + '\n' + test.m_file.c_str() + '\n' +
                      std::to_string(test.m_line);
    for (unsigned char c : key)
        hash = (hash ^ c) * UINT64_C(1099511628211);
    return hash;
}

static std::string encode(const std::string& data)
{
    static const char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(data.size() * 2);
    for (unsigned char c : data)
    {
        result += digits[c >> 4];
        result += digits[c & 15];
    }
    return result;
}

static bool decode(const std::string& encoded, std::string& result)
{
    if (encoded.size() % 2)
        return false;
    auto digit = [](char c)
    {
        return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    };
    for (size_t i = 0; i < encoded.size(); i += 2)
    {
        int high = digit(encoded[i]), low = digit(encoded[i + 1]);
        if (high < 0 || low < 0)
            return false;
        result += char((high << 4) | low);
    }
    return true;
}

// Mirror doctest's option spelling and precedence without depending on its
// implementation-private parser. Keep strict integer validation for our options.
static std::optional<std::string_view> readOption(int argc, const char* const* argv, std::string_view name)
{
    auto find = [&](std::string_view qualifiedName) -> std::optional<std::string_view>
    {
        for (int i = argc - 1; i > 0; --i)
        {
            std::string_view argument = argv[i];
            if (argument.empty() || argument.front() != '-')
                continue;
            while (!argument.empty() && argument.front() == '-')
                argument.remove_prefix(1);
            if (argument == qualifiedName)
                return std::string_view(); // Missing value, diagnosed by the caller.
            if (argument.size() > qualifiedName.size() && argument.substr(0, qualifiedName.size()) == qualifiedName &&
                argument[qualifiedName.size()] == '=')
                return argument.substr(qualifiedName.size() + 1);
        }
        return std::nullopt;
    };
#ifndef DOCTEST_CONFIG_NO_UNPREFIXED_OPTIONS
    if (auto value = find(name))
        return value;
#endif
    return find(std::string(DOCTEST_CONFIG_OPTIONS_PREFIX) + std::string(name));
}

struct QueueReporter : doctest::IReporter
{
    const doctest::TestCaseData* current = nullptr;
    unsigned first = 1;
    explicit QueueReporter(const doctest::ContextOptions& options)
        : first(options.first ? options.first : 1)
    {
        sSequential = options.no_run || options.out.size() != 0;
    }
    void report_query(const doctest::QueryData& query) override
    {
        for (unsigned i = 0; i < query.num_data; ++i)
            sAssignments.push_back({i + first, query.data[i]->m_name, identity(*query.data[i])});
    }
    void test_case_end(const doctest::CurrentTestCaseStats&) override
    {
        ++sExecuted;
        sIdentity = identity(*current);
        if (sOptions && sOptions->isSkipped && sOptions->isSkipped(*current))
            ++sSkipped;
    }
    void test_run_start() override {}
    void test_run_end(const doctest::TestRunStats&) override {}
    void test_case_start(const doctest::TestCaseData& test) override { current = &test; }
    void test_case_reenter(const doctest::TestCaseData&) override {}
    void test_case_exception(const doctest::TestCaseException&) override {}
    void subcase_start(const doctest::SubcaseSignature&) override {}
    void subcase_end() override {}
    void log_assert(const doctest::AssertData&) override {}
    void log_message(const doctest::MessageData&) override {}
    void test_case_skipped(const doctest::TestCaseData&) override {}
};
DOCTEST_REGISTER_REPORTER("doctest-parallel-queue", 0, QueueReporter);

// One parent thread owns each process and its blocking pipes. Only the work queue
// and console output are shared between these threads.
struct Worker
{
    FILE* input = nullptr;
    FILE* output = nullptr;
#ifdef DOCTEST_PLATFORM_WINDOWS
    HANDLE process = nullptr;

    static std::string quote(const std::string& value)
    {
        std::string result = "\"";
        size_t slashes = 0;
        for (char c : value)
        {
            if (c == '\\')
            {
                ++slashes;
                continue;
            }
            result.append(slashes * (c == '"' ? 2 : 1), '\\');
            slashes = 0;
            if (c == '"')
                result += '\\';
            result += c;
        }
        result.append(slashes * 2, '\\');
        return result + '"';
    }
#else
    pid_t process = -1;
#endif

    // The protocol uses two dedicated pipes. Standard output and error go directly
    // to the worker's log file from process creation onward, so nothing the
    // executable prints (static initializers, early diagnostics, drivers) can be
    // mistaken for a protocol message. Standard input is the null device.
    bool start(std::vector<std::string> arguments, const std::filesystem::path& logPath)
    {
        // Serialize pipe creation and spawning so no child inherits another
        // spawn's transient, inheritable pipe ends.
        static std::mutex spawnMutex;
        std::lock_guard<std::mutex> lock(spawnMutex);
#ifdef DOCTEST_PLATFORM_WINDOWS
        SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        HANDLE childInput = nullptr, parentInput = nullptr, parentOutput = nullptr, childOutput = nullptr;
        HANDLE log = INVALID_HANDLE_VALUE, null = INVALID_HANDLE_VALUE;
        auto closeAll = [&]()
        {
            for (HANDLE handle : {childInput, parentInput, parentOutput, childOutput, log, null})
                if (handle && handle != INVALID_HANDLE_VALUE)
                    CloseHandle(handle);
        };
        bool success = CreatePipe(&childInput, &parentInput, &security, 0) &&
                       CreatePipe(&parentOutput, &childOutput, &security, 0);
        if (success)
        {
            SetHandleInformation(parentInput, HANDLE_FLAG_INHERIT, 0);
            SetHandleInformation(parentOutput, HANDLE_FLAG_INHERIT, 0);
            // Append-only access keeps replacement workers from overwriting
            // earlier output; sharing lets the coordinator replay the log.
            log = CreateFileW(
                logPath.c_str(),
                FILE_APPEND_DATA | SYNCHRONIZE,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                &security,
                OPEN_ALWAYS,
                FILE_ATTRIBUTE_NORMAL,
                nullptr
            );
            null = CreateFileA(
                "NUL",
                GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE,
                &security,
                OPEN_EXISTING,
                0,
                nullptr
            );
            success = log != INVALID_HANDLE_VALUE && null != INVALID_HANDLE_VALUE;
        }
        // Restrict inheritance to exactly the handles this worker needs.
        HANDLE inherited[] = {null, log, childInput, childOutput};
        SIZE_T attributeSize = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeSize);
        std::vector<char> attributeStorage(attributeSize);
        auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributeStorage.data());
        bool attributesInitialized = false;
        if (success)
        {
            attributesInitialized = InitializeProcThreadAttributeList(attributes, 1, 0, &attributeSize) != FALSE;
            success = attributesInitialized && UpdateProcThreadAttribute(
                                                   attributes,
                                                   0,
                                                   PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                                   inherited,
                                                   sizeof(inherited),
                                                   nullptr,
                                                   nullptr
                                               ) != FALSE;
        }
        PROCESS_INFORMATION info{};
        if (success)
        {
            STARTUPINFOEXA startup{};
            startup.StartupInfo.cb = sizeof(startup);
            startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
            startup.StartupInfo.hStdInput = null;
            startup.StartupInfo.hStdOutput = log;
            startup.StartupInfo.hStdError = log;
            startup.lpAttributeList = attributes;
            arguments.push_back(
                "--parallel-worker-pipes=" + std::to_string(reinterpret_cast<uintptr_t>(childInput)) + "," +
                std::to_string(reinterpret_cast<uintptr_t>(childOutput))
            );
            std::string command;
            for (const auto& argument : arguments)
                command += quote(argument) + " ";
            success = CreateProcessA(
                          nullptr,
                          command.data(),
                          nullptr,
                          nullptr,
                          TRUE,
                          CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                          nullptr,
                          nullptr,
                          &startup.StartupInfo,
                          &info
                      ) != FALSE;
        }
        if (attributesInitialized)
            DeleteProcThreadAttributeList(attributes);
        if (!success)
        {
            closeAll();
            return false;
        }
        for (HANDLE handle : {childInput, childOutput, log, null})
            CloseHandle(handle);
        process = info.hProcess;
        CloseHandle(info.hThread);
        input = _fdopen(_open_osfhandle(reinterpret_cast<intptr_t>(parentInput), _O_WRONLY | _O_BINARY), "wb");
        output = _fdopen(_open_osfhandle(reinterpret_cast<intptr_t>(parentOutput), _O_RDONLY | _O_BINARY), "rb");
#else
        // Child protocol descriptors are fixed at 3 (commands) and 4 (responses).
        // Moving the pipe ends to descriptors >= 10 first guarantees the dup2
        // actions neither collide with each other nor become no-ops that would
        // leave FD_CLOEXEC set.
        int toChild[2] = {-1, -1}, fromChild[2] = {-1, -1};
        int childInput = -1, childOutput = -1;
        auto closeAll = [&]()
        {
            for (int fd : {toChild[0], toChild[1], fromChild[0], fromChild[1], childInput, childOutput})
                if (fd >= 0)
                    close(fd);
        };
        if (pipe(toChild) != 0 || pipe(fromChild) != 0)
        {
            closeAll();
            return false;
        }
        // Prevent concurrently spawned workers from inheriting other workers' pipes.
        for (int fd : {toChild[0], toChild[1], fromChild[0], fromChild[1]})
            fcntl(fd, F_SETFD, FD_CLOEXEC);
        childInput = fcntl(toChild[0], F_DUPFD_CLOEXEC, 10);
        childOutput = fcntl(fromChild[1], F_DUPFD_CLOEXEC, 10);
        close(toChild[0]);
        close(fromChild[1]);
        toChild[0] = fromChild[1] = -1;
        if (childInput < 0 || childOutput < 0)
        {
            closeAll();
            return false;
        }
        std::string logFile = logPath.string();
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
        posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, logFile.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
        posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
        posix_spawn_file_actions_adddup2(&actions, childInput, 3);
        posix_spawn_file_actions_adddup2(&actions, childOutput, 4);
        arguments.push_back("--parallel-worker-pipes=3,4");
        std::vector<char*> args;
        for (const auto& argument : arguments)
            args.push_back(const_cast<char*>(argument.c_str()));
        args.push_back(nullptr);
        int error = posix_spawnp(&process, args[0], &actions, nullptr, args.data(), environ);
        posix_spawn_file_actions_destroy(&actions);
        close(childInput);
        close(childOutput);
        childInput = childOutput = -1;
        if (error != 0)
        {
            process = -1;
            closeAll();
            return false;
        }
        input = fdopen(toChild[1], "w");
        output = fdopen(fromChild[0], "r");
#endif
        if (output)
            setvbuf(output, nullptr, _IONBF, 0);
        return input && output;
    }

    // Set when the last receive() failed because its deadline expired, as
    // opposed to the worker closing its pipe or sending a malformed record.
    bool timedOut = false;

    // Messages are short newline-terminated records. Read bytewise so partial
    // records and EOF are handled without stdio read-ahead hiding pipe data.
    bool receive(std::string& message, int timeoutSeconds)
    {
        message.clear();
        timedOut = false;
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeoutSeconds);
        while (message.size() < 132096)
        {
            if (timeoutSeconds && std::chrono::steady_clock::now() >= deadline)
            {
                timedOut = true;
                return false;
            }
#ifdef DOCTEST_PLATFORM_WINDOWS
            DWORD available = 0;
            HANDLE pipe = reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(output)));
            if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr))
                return false;
            if (!available)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
#else
            pollfd descriptor{fileno(output), POLLIN, 0};
            int ready = poll(&descriptor, 1, 100);
            if (ready < 0 && errno == EINTR)
                continue;
            if (ready < 0)
                return false;
            if (!ready)
                continue;
#endif
            char c = 0;
#ifdef DOCTEST_PLATFORM_WINDOWS
            DWORD received = 0;
            if (!ReadFile(pipe, &c, 1, &received, nullptr) || received != 1)
#else
            if (read(fileno(output), &c, 1) != 1)
#endif
                return false;
            if (c == '\n')
                return true;
            if (c == '\r')
                continue;
            message += char(c);
        }
        return false;
    }

    void terminate()
    {
#ifdef DOCTEST_PLATFORM_WINDOWS
        if (process)
            TerminateProcess(process, 1);
#else
        if (process > 0)
            kill(process, SIGKILL);
#endif
    }

    int finish(int timeoutSeconds = 0)
    {
        if (input)
            fclose(input);
        if (output)
            fclose(output);
        input = output = nullptr;
#ifdef DOCTEST_PLATFORM_WINDOWS
        if (!process)
            return 1;
        DWORD timeout =
            timeoutSeconds ? DWORD((std::min<int64_t>)(int64_t(timeoutSeconds) * 1000, INFINITE - 1)) : INFINITE;
        if (WaitForSingleObject(process, timeout) == WAIT_TIMEOUT)
        {
            terminate();
            WaitForSingleObject(process, INFINITE);
        }
        DWORD code = 1;
        GetExitCodeProcess(process, &code);
        CloseHandle(process);
        process = nullptr;
        return int(code);
#else
        if (process < 0)
            return 1;
        int status = 0;
        pid_t waited;
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeoutSeconds);
        while (true)
        {
            waited = waitpid(process, &status, timeoutSeconds ? WNOHANG : 0);
            if (waited > 0 || (waited < 0 && errno != EINTR))
                break;
            if (timeoutSeconds && std::chrono::steady_clock::now() >= deadline)
            {
                terminate();
                timeoutSeconds = 0;
            }
            else if (waited == 0)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        process = -1;
        return waited >= 0 && WIFEXITED(status) ? WEXITSTATUS(status) : 1;
#endif
    }
    ~Worker()
    {
        if (input || output)
            finish();
    }
};

// Opens one end of a protocol pipe passed by the coordinator. The descriptor is
// made non-inheritable so processes started by tests cannot keep it open, which
// would otherwise hide this worker's exit from the coordinator.
static FILE* openProtocolPipe(uintmax_t value, bool write)
{
#ifdef DOCTEST_PLATFORM_WINDOWS
    HANDLE handle = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(value));
    if (!SetHandleInformation(handle, HANDLE_FLAG_INHERIT, 0))
        return nullptr;
    int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), (write ? _O_WRONLY : _O_RDONLY) | _O_BINARY);
    return fd < 0 ? nullptr : _fdopen(fd, write ? "wb" : "rb");
#else
    int fd = int(value);
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) != 0)
        return nullptr;
    return fdopen(fd, write ? "w" : "r");
#endif
}

static bool parseUnsigned(std::string_view value, uintmax_t& result)
{
    auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result);
    return !value.empty() && error == std::errc() && end == value.data() + value.size();
}

int runWorker(
    int argc,
    const char* const* argv,
    const std::string& logPath,
    std::string_view pipes,
    const Options& options
)
{
    // The coordinator already directed stdout/stderr to the log file. A file
    // cannot fill up and deadlock a worker producing verbose diagnostics.
    size_t comma = pipes.find(',');
    uintmax_t commandValue = 0, responseValue = 0;
    if (comma == std::string_view::npos || !parseUnsigned(pipes.substr(0, comma), commandValue) ||
        !parseUnsigned(pipes.substr(comma + 1), responseValue))
    {
        fprintf(stderr, "doctest-parallel: invalid worker pipes '%.*s'\n", int(pipes.size()), pipes.data());
        return 1;
    }
    FILE* commands = openProtocolPipe(commandValue, false);
    FILE* protocol = openProtocolPipe(responseValue, true);
    if (!commands || !protocol)
    {
        fprintf(stderr, "doctest-parallel: cannot open worker pipes (errno %d)\n", errno);
        return 1;
    }
    // Unbuffered output keeps diagnostics up to the point of a crash. Flushing
    // first makes the switch safe even if the caller printed before run().
    fflush(stdout);
    fflush(stderr);
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
    sOptions = &options;
    if (options.workerStart && options.workerStart(logPath) != 0)
    {
        fclose(protocol);
        fclose(commands);
        return 1;
    }
    fprintf(protocol, "ready\n");
    fflush(protocol);
    char line[32];
    uintmax_t ordinal = 0;
    while (fgets(line, sizeof(line), commands))
    {
        std::string_view command = line;
        while (!command.empty() && (command.back() == '\n' || command.back() == '\r'))
            command.remove_suffix(1);
        if (!parseUnsigned(command, ordinal) || ordinal == 0 || ordinal > INT_MAX)
        {
            fprintf(stderr, "doctest-parallel: invalid command '%.*s'\n", int(command.size()), command.data());
            break;
        }
        sExecuted = sSkipped = 0;
        sIdentity = 0;
        doctest::Context context(argc, argv);
        if (options.configureContext)
            options.configureContext(context);
        context.setOption(
            DOCTEST_CONFIG_OPTIONS_PREFIX "reporters",
            (options.reporters + ",doctest-parallel-queue").c_str()
        );
        context.setOption(DOCTEST_CONFIG_OPTIONS_PREFIX "order-by", "name");
        context.setOption(DOCTEST_CONFIG_OPTIONS_PREFIX "first", int(ordinal));
        context.setOption(DOCTEST_CONFIG_OPTIONS_PREFIX "last", int(ordinal));
        int result = context.run();
        std::cout.flush();
        std::cerr.flush();
        fflush(nullptr);
        std::string data = options.collectData ? options.collectData() : std::string();
        if (data.size() > 65536)
        {
            fprintf(stderr, "doctest-parallel: result metadata exceeds 64 KiB\n");
            data.clear();
            result = 1;
        }
        // Hex encoding permits arbitrary binary metadata without corrupting framing.
        std::string response = "done " + std::to_string(result) + " " + std::to_string(sExecuted) + " " +
                               std::to_string(sSkipped) + " " + std::to_string(sIdentity) + " \"" + encode(data) +
                               "\"\n";
        fputs(response.c_str(), protocol);
        fflush(protocol);
    }
    int result = options.workerStop ? options.workerStop() : 0;
    fclose(protocol);
    fclose(commands);
    sOptions = nullptr;
    return result;
}

// Only remove directories created by the extension itself. A supplied directory
// belongs to the caller and may contain other artifacts.
struct LogDirectory
{
    std::filesystem::path path;
    bool owned = false;
    ~LogDirectory()
    {
        if (owned)
        {
            std::error_code error;
            std::filesystem::remove_all(path, error);
        }
    }
};

} // namespace detail

std::optional<int> run(int argc, const char* const* argv, const Options& options)
{
    using namespace detail;
    int jobs = 0;
    int timeoutSeconds = 0;
    std::string workerLog;
    std::string_view workerPipes;
    for (int i = 1; i < argc; ++i)
    {
        std::string_view argument = argv[i];
        if (argument.substr(0, 18) == "--parallel-worker=")
            workerLog = argument.substr(18);
        else if (argument.substr(0, 24) == "--parallel-worker-pipes=")
            workerPipes = argument.substr(24);
    }
    auto parsePositive = [](std::string_view value, int& result)
    {
        if (value.empty())
            return false;
        auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result);
        return error == std::errc() && end == value.data() + value.size() && result > 0;
    };
    if (auto value = readOption(argc, argv, "test-timeout"))
    {
        if (!parsePositive(*value, timeoutSeconds))
        {
            fprintf(stderr, "-test-timeout requires a positive number of seconds\n");
            return 1;
        }
    }
    auto jobsValue = readOption(argc, argv, "jobs");
    if (jobsValue && !parsePositive(*jobsValue, jobs))
    {
        fprintf(stderr, "-jobs requires a positive integer\n");
        return 1;
    }
    if (!workerLog.empty())
        return runWorker(argc, argv, workerLog, workerPipes, options);
    if (!jobsValue)
        return std::nullopt;

    doctest::Context discovery(argc, argv);
    if (options.configureContext)
        options.configureContext(discovery);
    // Explicit query flags retain the caller's sequential reporting path. The
    // query reporter reads first/last options without changing the active context.
    if (discovery.shouldExit())
        return std::nullopt;
    discovery.setOption(DOCTEST_CONFIG_OPTIONS_PREFIX "order-by", "name");
    discovery.setOption(DOCTEST_CONFIG_OPTIONS_PREFIX "reporters", "doctest-parallel-queue");
    const char* queryFlag = "--" DOCTEST_CONFIG_OPTIONS_PREFIX "list-test-cases";
    discovery.applyCommandLine(1, &queryFlag);
    // Discovery must not truncate a caller's -out file. File output uses the
    // sequential path because separate contexts would otherwise overwrite it.
    std::ostringstream queryOutput;
    discovery.setCout(&queryOutput);
    sAssignments.clear();
    if (discovery.run() != 0)
        return 1;
    if (sSequential)
        return std::nullopt;
    if (sAssignments.empty())
    {
        printf("No tests matched.\n");
        // Preserve the caller's validation even when no workers are launched.
        return std::nullopt;
    }

    if (options.coordinatorStart)
        options.coordinatorStart();
    LogDirectory directory;
    if (options.logDirectory)
        directory.path = options.logDirectory();
    else
    {
#ifdef DOCTEST_PLATFORM_WINDOWS
        auto processId = GetCurrentProcessId();
#else
        auto processId = getpid();
#endif
        auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        directory.path = std::filesystem::temp_directory_path() /
                         ("doctest-parallel-" + std::to_string(processId) + "-" + std::to_string(stamp));
        directory.owned = true;
    }
    std::filesystem::create_directories(directory.path);
    std::atomic<size_t> next{0};
    std::atomic<unsigned> skipped{0};
    // Guarded by consoleMutex. Every failure is recorded here so the final
    // summary names it, even when its log scrolled past among other workers.
    std::vector<std::string> failures;
    std::mutex consoleMutex;
    // All coordinator output goes to stdout and is flushed under consoleMutex,
    // keeping failure messages next to the replayed log they refer to.
    auto print = [](const std::string& text)
    {
        fwrite(text.data(), 1, text.size(), stdout);
        fflush(stdout);
    };
    std::vector<std::thread> threads;
    auto start = std::chrono::steady_clock::now();
    jobs = (std::min)(jobs, int(sAssignments.size()));
    fflush(stdout);
    print("Running " + std::to_string(sAssignments.size()) + " tests with " + std::to_string(jobs) + " workers\n");
    for (int workerIndex = 0; workerIndex < jobs; ++workerIndex)
    {
        threads.emplace_back(
            [&, workerIndex]()
            {
                std::string workerName = "worker " + std::to_string(workerIndex);
                auto logPath = directory.path / ("worker-" + std::to_string(workerIndex) + ".log");
                uintmax_t logOffset = 0;
                auto printLog = [&]()
                {
                    std::ifstream log(logPath, std::ios::binary);
                    if (log)
                    {
                        log.seekg(std::streamoff(logOffset));
                        std::string contents((std::istreambuf_iterator<char>(log)), {});
                        logOffset += contents.size();
                        print(contents);
                    }
                };
                auto fail = [&](const std::string& failure)
                {
                    print("FAILED: " + failure + "\n");
                    failures.push_back(failure);
                };
                std::vector<std::string> arguments;
                for (int i = 0; i < argc; ++i)
                    arguments.emplace_back(argv[i]);
                arguments.push_back("--parallel-worker=" + logPath.string());
                Worker worker;
#ifndef DOCTEST_PLATFORM_WINDOWS
                // A crashed worker must yield EPIPE instead of terminating the parent.
                sigset_t signals;
                sigemptyset(&signals);
                sigaddset(&signals, SIGPIPE);
                pthread_sigmask(SIG_BLOCK, &signals, nullptr);
#endif
                bool running = false;
                std::string message;
                while (true)
                {
                    size_t index = next.fetch_add(1);
                    if (index >= sAssignments.size())
                        break;
                    const auto& assignment = sAssignments[index];
                    if (!running)
                    {
                        running = worker.start(arguments, logPath) && worker.receive(message, timeoutSeconds) &&
                                  message == "ready";
                        if (!running)
                        {
                            bool timedOut = worker.timedOut;
                            worker.terminate();
                            worker.finish();
                            std::lock_guard<std::mutex> lock(consoleMutex);
                            printLog();
                            fail(
                                assignment.name + " (not run: " + workerName +
                                (timedOut ? " timed out during startup)" : " failed to start)")
                            );
                            // Do not repeatedly spawn workers when initialization is broken.
                            break;
                        }
                    }
                    Result result;
                    result.name = assignment.name;
                    auto assignmentStart = std::chrono::steady_clock::now();
                    bool sent = fprintf(worker.input, "%u\n", assignment.ordinal) > 0 && fflush(worker.input) == 0;
                    bool received = sent && worker.receive(message, timeoutSeconds);
                    bool timedOut = worker.timedOut;
                    std::istringstream response(message);
                    std::string tag, encoded;
                    uint64_t actualIdentity = 0;
                    bool completed = received &&
                                     bool(
                                         response >> tag >> result.exitCode >> result.executed >> result.skipped >>
                                         actualIdentity >> std::quoted(encoded)
                                     ) &&
                                     tag == "done" && actualIdentity == assignment.identity &&
                                     decode(encoded, result.data);
                    result.workerFailed = !completed;
                    result.seconds =
                        std::chrono::duration<double>(std::chrono::steady_clock::now() - assignmentStart).count();
                    int exitCode = 0;
                    if (!completed)
                    {
                        worker.terminate();
                        exitCode = worker.finish();
                        running = false;
                    }
                    std::lock_guard<std::mutex> lock(consoleMutex);
                    printLog();
                    if (options.onResult)
                        options.onResult(result);
                    if (timedOut)
                        fail(assignment.name + " (timed out after " + std::to_string(timeoutSeconds) + "s)");
                    else if (!received)
                        fail(
                            assignment.name + " (" + workerName + " exited with code " + std::to_string(exitCode) + ")"
                        );
                    else if (!completed)
                        fail(assignment.name + " (invalid response from " + workerName + ": " + message + ")");
                    else if (result.executed != 1)
                        fail(assignment.name + " (not executed by " + workerName + ")");
                    else if (result.exitCode)
                        failures.push_back(assignment.name); // The replayed log already shows the details.
                    if (completed)
                        skipped += result.skipped;
                    // A failed assignment is not retried. A fresh worker takes the next test.
                }
                int exitCode = 0;
                if (running)
                {
                    // EOF requests normal cleanup; keep the output pipe until exit.
                    fclose(worker.input);
                    worker.input = nullptr;
                    // The worker closes the protocol before main performs leak checks.
                    // finish() waits for the final process exit code as well.
                    exitCode = worker.finish(timeoutSeconds);
                }
                std::lock_guard<std::mutex> lock(consoleMutex);
                printLog();
                if (exitCode)
                    fail(workerName + " (cleanup failed with exit code " + std::to_string(exitCode) + ")");
            }
        );
    }
    for (auto& thread : threads)
        thread.join();
    size_t assigned = (std::min)(next.load(), sAssignments.size());
    if (assigned != sAssignments.size())
        failures.push_back(
            std::to_string(sAssignments.size() - assigned) + " tests not assigned because workers failed to start"
        );
    if (options.coordinatorStop && options.coordinatorStop() != 0)
        failures.push_back("coordinatorStop reported a failure");
    double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::string summary;
    if (!failures.empty())
    {
        summary += "Failures (" + std::to_string(failures.size()) + "):\n";
        for (const auto& failure : failures)
            summary += "  " + failure + "\n";
    }
    char totals[160];
    snprintf(
        totals,
        sizeof(totals),
        "Parallel run: %zu assigned, %u skipped, %zu failures (including worker failures), %.2fs\n",
        assigned,
        skipped.load(),
        failures.size(),
        seconds
    );
    print(summary + totals);
    return failures.empty() ? 0 : 1;
}

} // namespace parallel
} // namespace doctest

#endif // DOCTEST_PARALLEL_IMPLEMENT
