// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T136 Crash diagnostics. Two halves:
//   * guardCallback — wraps a consumer callback, logs an uncaught exception
//     through the app-channel logger, and RE-THROWS so the OS crash report is
//     unchanged (here we only assert the re-throw + the opt-out gate; the log
//     content lands on stderr in the test runner).
//   * installCrashHandlers — a fatal-signal last-gasp. Verified with a fork
//     death-test: the child installs the handlers and raises SIGABRT; we assert
//     it both reported the signal to stderr AND still died of SIGABRT (the
//     handler re-raised the default, preserving the OS crash report).

#include <ge/Signal.h>

#include <doctest.h>

#include <spdlog/spdlog.h>

#include <stdexcept>
#include <string>

TEST_CASE("🎯T136 guardCallback runs fn and returns when it doesn't throw") {
    ge::setCrashDiagnosticsEnabled(true);
    int n = 0;
    ge::guardCallback("noThrow", [&] { n = 42; });
    CHECK(n == 42);
}

TEST_CASE("🎯T136 guardCallback re-throws the original exception after reporting") {
    ge::setCrashDiagnosticsEnabled(true);
    bool caught = false;
    try {
        ge::guardCallback("throws", [] { throw std::runtime_error("boom"); });
    } catch (const std::runtime_error& e) {
        caught = true;
        CHECK(std::string(e.what()) == "boom");  // propagated unchanged
    }
    CHECK(caught);
}

TEST_CASE("🎯T136 opt-out: disabled diagnostics still run fn and propagate raw") {
    ge::setCrashDiagnosticsEnabled(false);
    bool ran = false, caught = false;
    try {
        ge::guardCallback("disabled", [&] { ran = true; throw std::runtime_error("x"); });
    } catch (...) {
        caught = true;
    }
    CHECK(ran);
    CHECK(caught);
    ge::setCrashDiagnosticsEnabled(true);  // restore the default for later tests
}

TEST_CASE("🎯T136 crashDiagnosticsEnabled round-trips") {
    ge::setCrashDiagnosticsEnabled(false);
    CHECK_FALSE(ge::crashDiagnosticsEnabled());
    ge::setCrashDiagnosticsEnabled(true);
    CHECK(ge::crashDiagnosticsEnabled());
}

// An app may shut its logging down, leaving spdlog with no default logger.
TEST_CASE("reportCallbackException survives an app with no default logger") {
    auto saved = spdlog::default_logger();
    spdlog::set_default_logger(nullptr);
    ge::reportCallbackException("noLogger", "boom");
    spdlog::set_default_logger(saved);
    CHECK(spdlog::default_logger() == saved);
}

#if !defined(_WIN32)

#include <csignal>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <mach/mach.h>

#include <cstring>
#include <thread>

namespace {

// The child's SIGABRT is real, so the kernel raises EXC_CRASH for it. When no
// handler answers that, the kernel makes a corpse and ReportCrash writes a
// ge-test .ips and shows the owner a "quit unexpectedly" dialog on every
// `make unit-test`. The child instead inherits a task-level EXC_CRASH port
// whose receive right the parent holds; the parent answers KERN_SUCCESS, so
// the crash stops there. The child still dies of SIGABRT.
struct CrashCatcher {
    mach_port_t port = MACH_PORT_NULL;
    // The parent's own EXC_CRASH ports, restored right after fork.
    exception_mask_t masks[EXC_TYPES_COUNT] = {};
    mach_port_t handlers[EXC_TYPES_COUNT] = {};
    exception_behavior_t behaviors[EXC_TYPES_COUNT] = {};
    thread_state_flavor_t flavors[EXC_TYPES_COUNT] = {};
    mach_msg_type_number_t count = 0;

    // Before fork: point this task's EXC_CRASH at a fresh port. fork() copies
    // task exception ports into the child.
    bool arm() {
        const task_t self = mach_task_self();
        if (mach_port_allocate(self, MACH_PORT_RIGHT_RECEIVE, &port) != KERN_SUCCESS) return false;
        if (mach_port_insert_right(self, port, port, MACH_MSG_TYPE_MAKE_SEND) != KERN_SUCCESS)
            return false;
        count = EXC_TYPES_COUNT;
        if (task_get_exception_ports(self, EXC_MASK_CRASH, masks, &count, handlers, behaviors,
                                     flavors) != KERN_SUCCESS)
            count = 0;
        return task_set_exception_ports(self, EXC_MASK_CRASH, port, EXCEPTION_DEFAULT,
                                        THREAD_STATE_NONE) == KERN_SUCCESS;
    }

    // After fork, in the parent: give this task its own EXC_CRASH ports back.
    void restore() {
        const task_t self = mach_task_self();
        task_set_exception_ports(self, EXC_MASK_CRASH, MACH_PORT_NULL, EXCEPTION_DEFAULT,
                                 THREAD_STATE_NONE);
        for (mach_msg_type_number_t k = 0; k < count; ++k)
            task_set_exception_ports(self, masks[k], handlers[k], behaviors[k], flavors[k]);
    }

    // In the parent: receive the child's EXC_CRASH and answer KERN_SUCCESS.
    // Returns false if none arrived within timeoutMs; the port is then
    // destroyed so a late EXC_CRASH cannot leave the child waiting forever.
    bool answerOne(mach_msg_timeout_t timeoutMs) {
        union {
            mach_msg_header_t head;
            char bytes[1024];
        } req{};
        if (mach_msg(&req.head, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof req, port,
                     timeoutMs, MACH_PORT_NULL) != MACH_MSG_SUCCESS) {
            mach_port_destruct(mach_task_self(), port, -1, 0);  // receive + our send
            port = MACH_PORT_NULL;
            return false;
        }
        mig_reply_error_t reply{};
        reply.Head.msgh_bits = MACH_MSGH_BITS(MACH_MSGH_BITS_REMOTE(req.head.msgh_bits), 0);
        reply.Head.msgh_size = sizeof reply;
        reply.Head.msgh_remote_port = req.head.msgh_remote_port;
        reply.Head.msgh_local_port = MACH_PORT_NULL;
        reply.Head.msgh_id = req.head.msgh_id + 100;  // MIG reply id
        reply.NDR = NDR_record;
        reply.RetCode = KERN_SUCCESS;
        const bool sent = mach_msg(&reply.Head, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof reply,
                                   0, MACH_PORT_NULL, timeoutMs,
                                   MACH_PORT_NULL) == MACH_MSG_SUCCESS;
        // The reply consumed the send-once right; free the thread and task
        // rights the request carried.
        req.head.msgh_remote_port = MACH_PORT_NULL;
        mach_msg_destroy(&req.head);
        return sent;
    }

    ~CrashCatcher() {
        if (port != MACH_PORT_NULL)
            mach_port_destruct(mach_task_self(), port, -1, 0);  // receive + our send
        for (mach_msg_type_number_t k = 0; k < count; ++k)
            if (MACH_PORT_VALID(handlers[k])) mach_port_deallocate(mach_task_self(), handlers[k]);
    }
};

}  // namespace
#endif  // __APPLE__

// Fork a child that installs the crash handlers and aborts; assert it reported
// the signal to stderr and that the default handler still fired (the process
// died of SIGABRT, so the OS crash report would be preserved). On Apple the
// parent catches the child's EXC_CRASH so this deliberate abort writes no .ips.
TEST_CASE("🎯T136 installCrashHandlers reports the signal then re-raises the default") {
    bool removeLogger = false;
    SUBCASE("with the default logger") {}
    SUBCASE("after the app removed the default logger") { removeLogger = true; }

    int pipefd[2];
    REQUIRE(pipe(pipefd) == 0);

#if defined(__APPLE__)
    CrashCatcher catcher;
    REQUIRE(catcher.arm());
#endif
    pid_t pid = fork();
#if defined(__APPLE__)
    if (pid != 0) catcher.restore();
#endif
    REQUIRE(pid >= 0);

    if (pid == 0) {
        // Child: redirect stderr into the pipe, install the handlers, crash.
        dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[0]);
        close(pipefd[1]);
        ge::setCrashDiagnosticsEnabled(true);
        ge::installCrashHandlers();
        if (removeLogger) spdlog::set_default_logger(nullptr);
        std::raise(SIGABRT);
        _exit(0);  // unreachable: the handler re-raises SIGABRT
    }

    close(pipefd[1]);
#if defined(__APPLE__)
    // The backtrace can fill a small pipe before the child raises EXC_CRASH.
    // Drain it now, but answer concurrently: EOF itself needs the Mach reply.
    bool answered = false;
    std::thread responder([&] { answered = catcher.answerOne(10000); });
#endif
    std::string out;
    char buf[512];
    ssize_t r;
    while ((r = read(pipefd[0], buf, sizeof buf)) > 0) {
        out.append(buf, static_cast<size_t>(r));
    }
    close(pipefd[0]);
#if defined(__APPLE__)
    responder.join();
    CHECK(answered);
#endif

    int status = 0;
    REQUIRE(waitpid(pid, &status, 0) == pid);

    CHECK(WIFSIGNALED(status));                 // died of a signal, not exit()
    CHECK(WTERMSIG(status) == SIGABRT);         // the default handler re-fired
    CHECK(out.find("fatal signal SIGABRT") != std::string::npos);  // and it reported first
}

#endif  // !_WIN32
