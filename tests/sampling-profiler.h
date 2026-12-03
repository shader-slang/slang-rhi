// Minimal in-process sampling profiler for benchmarks (Windows only).
//
// A sampler thread periodically suspends the profiled thread, captures its call stack using the
// unwind tables and resumes it. Symbols are resolved with DbgHelp when reporting. This does not
// require elevated rights, unlike ETW based profilers.
#pragma once

#include <windows.h>
#include <dbghelp.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#pragma comment(lib, "dbghelp.lib")

namespace sampling {

class Profiler
{
public:
    static constexpr int kMaxDepth = 48;

    void start(uint32_t intervalUs = 50, size_t maxSamples = 200000)
    {
        m_frames.assign(maxSamples * kMaxDepth, 0);
        m_depths.assign(maxSamples, 0);
        m_count = 0;
        m_stop = false;
        HANDLE process = GetCurrentProcess();
        DuplicateHandle(process, GetCurrentThread(), process, &m_target, 0, FALSE, DUPLICATE_SAME_ACCESS);
        m_thread = std::thread(
            [this, intervalUs]()
            {
                SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
                LARGE_INTEGER freq, now, next;
                QueryPerformanceFrequency(&freq);
                QueryPerformanceCounter(&next);
                const LONGLONG step = freq.QuadPart * intervalUs / 1000000;
                while (!m_stop.load(std::memory_order_relaxed))
                {
                    do
                    {
                        QueryPerformanceCounter(&now);
                    }
                    while (now.QuadPart < next.QuadPart && !m_stop.load(std::memory_order_relaxed));
                    next.QuadPart = now.QuadPart + step;
                    sample();
                }
            }
        );
    }

    void stop()
    {
        m_stop = true;
        m_thread.join();
        CloseHandle(m_target);
    }

    /// Print top functions by exclusive and inclusive sample counts.
    void report(const char* title, size_t topN = 40, const char* filter = nullptr)
    {
        HANDLE process = GetCurrentProcess();
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
        static bool initialized = false;
        if (!initialized)
        {
            SymInitialize(process, nullptr, TRUE);
            initialized = true;
        }

        std::unordered_map<DWORD64, std::string> nameCache;
        auto resolve = [&](DWORD64 addr) -> const std::string&
        {
            auto it = nameCache.find(addr);
            if (it != nameCache.end())
                return it->second;
            char buffer[sizeof(SYMBOL_INFO) + 512];
            SYMBOL_INFO* symbol = (SYMBOL_INFO*)buffer;
            symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
            symbol->MaxNameLen = 511;
            DWORD64 displacement = 0;
            std::string name;
            if (SymFromAddr(process, addr, &displacement, symbol))
            {
                name = symbol->Name;
            }
            else
            {
                char tmp[64];
                IMAGEHLP_MODULE64 module = {};
                module.SizeOfStruct = sizeof(module);
                if (SymGetModuleInfo64(process, addr, &module))
                    snprintf(tmp, sizeof(tmp), "[%s]", module.ModuleName);
                else
                    snprintf(tmp, sizeof(tmp), "0x%llx", (unsigned long long)addr);
                name = tmp;
            }
            return nameCache.emplace(addr, name).first->second;
        };

        std::map<std::string, size_t> exclusive;
        std::map<std::string, size_t> inclusive;
        size_t total = 0;
        for (size_t si = 0; si < m_count; ++si)
        {
            std::vector<DWORD64> stack(
                m_frames.begin() + si * kMaxDepth,
                m_frames.begin() + si * kMaxDepth + m_depths[si]
            );
            if (stack.empty())
                continue;
            if (filter)
            {
                bool match = false;
                for (DWORD64 addr : stack)
                    if (resolve(addr).find(filter) != std::string::npos)
                    {
                        match = true;
                        break;
                    }
                if (!match)
                    continue;
            }
            total++;
            exclusive[resolve(stack[0])]++;
            std::set<std::string> seen;
            for (DWORD64 addr : stack)
            {
                const std::string& name = resolve(addr);
                if (seen.insert(name).second)
                    inclusive[name]++;
            }
        }

        auto print = [&](const char* kind, std::map<std::string, size_t>& counts)
        {
            std::vector<std::pair<std::string, size_t>> sorted(counts.begin(), counts.end());
            std::sort(
                sorted.begin(),
                sorted.end(),
                [](auto& a, auto& b)
                {
                    return a.second > b.second;
                }
            );
            fprintf(stderr, "[sample] --- %s %s (%zu samples) ---\n", title, kind, total);
            for (size_t i = 0; i < std::min(topN, sorted.size()); ++i)
                fprintf(
                    stderr,
                    "[sample] %6.2f%%  %s\n",
                    100.0 * sorted[i].second / std::max<size_t>(total, 1),
                    sorted[i].first.substr(0, 150).c_str()
                );
        };
        print("exclusive", exclusive);
        print("inclusive", inclusive);
    }

    /// For samples whose stack contains a function matching `name`, report the immediate
    /// callers of the topmost matching frame (excluding frames that also match).
    void reportCallers(const char* name, size_t topN = 15)
    {
        HANDLE process = GetCurrentProcess();
        std::map<std::string, size_t> callers;
        size_t total = 0;
        for (size_t si = 0; si < m_count; ++si)
        {
            const DWORD64* stack = &m_frames[si * kMaxDepth];
            int depth = m_depths[si];
            for (int i = 0; i < depth; ++i)
            {
                if (symbolName(process, stack[i]).find(name) == std::string::npos)
                    continue;
                int j = i + 1;
                while (j < depth && symbolName(process, stack[j]).find(name) != std::string::npos)
                    ++j;
                std::string caller = "<root>";
                if (j < depth)
                {
                    caller = symbolName(process, stack[j]);
                    IMAGEHLP_LINE64 line = {};
                    line.SizeOfStruct = sizeof(line);
                    DWORD lineDisplacement = 0;
                    if (SymGetLineFromAddr64(process, stack[j] - 1, &lineDisplacement, &line))
                    {
                        const char* file = strrchr(line.FileName, '\\');
                        caller += std::string("  @ ") + (file ? file + 1 : line.FileName) + ":" +
                                  std::to_string(line.LineNumber);
                    }
                }
                callers[caller]++;
                total++;
                break;
            }
        }
        std::vector<std::pair<std::string, size_t>> sorted(callers.begin(), callers.end());
        std::sort(
            sorted.begin(),
            sorted.end(),
            [](auto& a, auto& b)
            {
                return a.second > b.second;
            }
        );
        fprintf(stderr, "[sample] --- callers of %s (%zu samples) ---\n", name, total);
        for (size_t i = 0; i < std::min(topN, sorted.size()); ++i)
            fprintf(stderr, "[sample] %6zu  %s\n", sorted[i].second, sorted[i].first.substr(0, 150).c_str());
    }

private:
    std::unordered_map<DWORD64, std::string> m_symbolCache;
    const std::string& symbolName(HANDLE process, DWORD64 addr)
    {
        auto it = m_symbolCache.find(addr);
        if (it != m_symbolCache.end())
            return it->second;
        char buffer[sizeof(SYMBOL_INFO) + 512];
        SYMBOL_INFO* symbol = (SYMBOL_INFO*)buffer;
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = 511;
        DWORD64 displacement = 0;
        std::string result = SymFromAddr(process, addr, &displacement, symbol) ? symbol->Name : "?";
        return m_symbolCache.emplace(addr, result).first->second;
    }

public:
private:
    void sample()
    {
        if (m_count >= m_depths.size())
            return;
        if (SuspendThread(m_target) == (DWORD)-1)
            return;
        CONTEXT context = {};
        context.ContextFlags = CONTEXT_FULL;
        if (GetThreadContext(m_target, &context))
        {
            DWORD64* stack = &m_frames[m_count * kMaxDepth];
            int count = 0;
            // Walk the stack using the unwind tables (no DbgHelp calls while the target is
            // suspended, since it may hold the loader or heap lock).
            for (int depth = 0; depth < kMaxDepth && context.Rip; ++depth)
            {
                stack[count++] = context.Rip;
                DWORD64 imageBase = 0;
                PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(context.Rip, &imageBase, nullptr);
                if (!function)
                {
                    // Leaf function: return address is at RSP.
                    context.Rip = *(DWORD64*)context.Rsp;
                    context.Rsp += 8;
                }
                else
                {
                    PVOID handlerData = nullptr;
                    DWORD64 establisherFrame = 0;
                    RtlVirtualUnwind(
                        UNW_FLAG_NHANDLER,
                        imageBase,
                        context.Rip,
                        function,
                        &context,
                        &handlerData,
                        &establisherFrame,
                        nullptr
                    );
                }
            }
            m_depths[m_count++] = (uint8_t)count;
        }
        ResumeThread(m_target);
    }

    HANDLE m_target = nullptr;
    std::thread m_thread;
    std::atomic<bool> m_stop{false};
    std::vector<DWORD64> m_frames;
    std::vector<uint8_t> m_depths;
    size_t m_count = 0;
};

} // namespace sampling
