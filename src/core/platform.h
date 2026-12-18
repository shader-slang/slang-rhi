#pragma once

#include <slang-rhi.h>

namespace rhi {

using SharedLibraryHandle = void*;

Result loadSharedLibrary(const char* path, SharedLibraryHandle& handleOut);
void unloadSharedLibrary(SharedLibraryHandle handle);

/// Given a shared library handle and a name, return the associated object.
/// Return nullptr if object is not found.
void* findSymbolAddressByName(SharedLibraryHandle handle, const char* name);

/// Given a symbol from a loaded shared library, return the library's path.
const char* findSharedLibraryPath(void* symbolAddress);

static constexpr uint64_t kNanosecondsPerSecond = 1000000000ull;

/// Return a timestamp value from the CPU's high-resolution timer, if available.
/// The frequency of the timer can be obtained via `getCpuTimestampFrequency()`.
/// If a high-resolution timer is not available, this function will return 0.
uint64_t getCpuTimestamp();

/// Return the frequency of the CPU's high-resolution timer, if available.
/// If a high-resolution timer is not available, this function will return 0.
uint64_t getCpuTimestampFrequency();

/// Return the domain of the CPU timestamp, if available.
/// If a high-resolution timer is not available, this function will return `CpuTimestampDomain::Unknown`.
CpuTimestampDomain getCpuTimestampDomain();

uint64_t ticksToNanoseconds(uint64_t ticks, uint64_t frequency);

/// Return the current time of a monotonic clock in nanoseconds (arbitrary epoch).
/// Use this for measuring timeouts and intervals.
uint64_t getMonotonicTimeNs();

/// Suspend the calling thread for at least the given number of milliseconds.
void sleepMilliseconds(uint32_t milliseconds);

/// Suspend the calling thread for at least the given number of nanoseconds.
/// Unlike `sleepMilliseconds()`, this is not bound to the resolution of the system timer where the platform
/// allows it (on Windows the default resolution is 15.6 ms), so it can be used for short sleeps.
/// A duration of 0 yields the thread.
void sleepNanoseconds(uint64_t nanoseconds);

/// Backoff for loops that poll for completion of asynchronous work.
/// Yields for a short time, so that short waits return quickly, then sleeps between polls
/// with increasing duration.
struct PollBackoff
{
    /// Time to poll using yields before starting to sleep.
    static constexpr uint64_t kYieldDurationNs = 200 * 1000;
    /// Duration of the first sleep. Doubles with every sleep up to `kMaxSleepNs`.
    static constexpr uint64_t kMinSleepNs = 50 * 1000;
    static constexpr uint64_t kMaxSleepNs = 1000 * 1000;

    uint64_t startTimeNs = getMonotonicTimeNs();
    uint64_t sleepNs = kMinSleepNs;

    /// Wait before polling again.
    /// `maxWaitNs` limits the wait: pass the time remaining until the timeout of the polling loop,
    /// so that the loop does not overshoot it.
    void wait(uint64_t maxWaitNs = UINT64_MAX)
    {
        if (getMonotonicTimeNs() - startTimeNs < kYieldDurationNs)
        {
            sleepNanoseconds(0); // yields
            return;
        }
        sleepNanoseconds(sleepNs < maxWaitNs ? sleepNs : maxWaitNs);
        sleepNs = sleepNs * 2 < kMaxSleepNs ? sleepNs * 2 : kMaxSleepNs;
    }
};

/// Poll until `poll` reports completion or `timeout` (in nanoseconds, can be `kTimeoutInfinite`) expires,
/// using `PollBackoff` between polls.
/// `poll` has the signature `Result(bool& done)`: it sets `done` once the condition is met, and a failure
/// it returns is returned from `pollUntil()`. `poll` is always called at least once, also with a timeout of 0.
/// Returns SLANG_OK once done, or SLANG_E_TIME_OUT if the timeout expired first.
template<typename F>
Result pollUntil(uint64_t timeout, F&& poll)
{
    uint64_t startTime = getMonotonicTimeNs();
    PollBackoff backoff;
    while (true)
    {
        bool done = false;
        SLANG_RETURN_ON_FAIL(poll(done));
        if (done)
            return SLANG_OK;
        uint64_t maxWait = UINT64_MAX;
        if (timeout != kTimeoutInfinite)
        {
            uint64_t elapsed = getMonotonicTimeNs() - startTime;
            if (elapsed >= timeout)
                return SLANG_E_TIME_OUT;
            maxWait = timeout - elapsed;
        }
        backoff.wait(maxWait);
    }
}

} // namespace rhi
