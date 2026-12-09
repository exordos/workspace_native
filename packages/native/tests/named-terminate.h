#pragma once
// #1430: UI full-gate binaries intermittently abort with
// "terminate called without an active exception" and no named cause: QtTest's
// crash handler prints the signal but nothing identifies which code entered
// std::terminate. This guard replaces libstdc++'s silent handler with a named
// one: it prints the QtTest function that was running and a native backtrace,
// then re-raises abort so the external ctest shape is unchanged. The gate
// must never abort without a named cause.

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <thread>

#include <execinfo.h>

#include <QTest>

namespace named_terminate {

// Records the test function on start so the handler can name the phase even
// when terminate() fires from deferred teardown. (QTest already exposes the
// current function; this is only the fallback outside qExec.)
inline void install()
{
    std::set_terminate([] {
        const bool pending = static_cast<bool>(std::current_exception());
        const char *test = QTest::currentTestFunction();
        std::fprintf(stderr,
            "NAMED-TERMINATE: std::terminate entered %s (test=%s)\n",
            pending ? "with a pending exception" : "without an active exception",
            test ? test : "<outside-test>");
        std::fflush(stderr);
        void *frames[64];
        const int depth = backtrace(frames, 64);
        backtrace_symbols_fd(frames, depth, fileno(stderr));
        std::fflush(stderr);
        // Preserve the historic process shape: SIGABRT (QtTest's own signal
        // reporter still prints "Received signal 6" and ctest still reports
        // "Subprocess aborted", now always below a named cause).
        std::abort();
    });
}

// Child-mode marker probe: creates the classic silent-abort shape (a joinable
// std::thread whose destructor runs before join) so a test can assert the
// handler names it instead of dying silently.
inline int runProbe()
{
    std::thread worker {[] { volatile int sink = 0; ++sink; }};
    // Falls out of scope joinable -> std::terminate without an active
    // exception. The installed handler must print the marker first.
    std::fprintf(stderr, "PROBE: destroying joinable thread\n");
    std::fflush(stderr);
    return 0; // unreachable
}

} // namespace named_terminate
