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

// #1430 exordy finding: backtrace_symbols_fd resolves only dynamic symbols,
// so Release test executables printed bare offsets. Resolve each frame with
// dladdr + demangle instead; the gate test executables are linked with
// -Wl,--export-dynamic so executable frames resolve to names too.
#include <cxxabi.h>
#include <dlfcn.h>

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
        for (int i = 0; i < depth; ++i) {
            Dl_info info {};
            if (dladdr(frames[i], &info) && info.dli_sname != nullptr) {
                int status = 0;
                char *pretty = abi::__cxa_demangle(
                    info.dli_sname, nullptr, nullptr, &status);
                const auto *start = static_cast<const char *>(info.dli_saddr);
                const auto *here = static_cast<const char *>(frames[i]);
                const unsigned long offset =
                    (start != nullptr && here >= start)
                        ? static_cast<unsigned long>(here - start) : 0UL;
                std::fprintf(stderr, "#%-2d %p %s+0x%lx (%s)\n", i, frames[i],
                    (status == 0 && pretty != nullptr) ? pretty
                                                       : info.dli_sname,
                    offset,
                    info.dli_fname != nullptr ? info.dli_fname : "?");
                std::free(pretty);
            } else if (dladdr(frames[i], &info) && info.dli_fname != nullptr) {
                const auto *base = static_cast<const char *>(info.dli_fbase);
                const auto *here = static_cast<const char *>(frames[i]);
                const unsigned long modoff =
                    (base != nullptr && here >= base)
                        ? static_cast<unsigned long>(here - base) : 0UL;
                // Module-relative offset: resolvable offline with addr2line.
                std::fprintf(stderr, "#%-2d %p <offset +0x%lx in %s>\n",
                    i, frames[i], modoff, info.dli_fname);
            } else {
                std::fprintf(stderr, "#%-2d %p <unresolved>\n", i, frames[i]);
            }
        }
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
