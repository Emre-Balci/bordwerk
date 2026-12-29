// For tests on Linux: system calls that fail, as they do on file systems that do not know them (FAT, many FUSE ones).
#ifndef BORD_TESTS_REFUSED_CALLS_HPP
#define BORD_TESTS_REFUSED_CALLS_HPP

#if defined(__linux__)

#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

#include "test_framework.hpp"

/// A system call and the error it fails with.
struct RefusedCall final {
    long number;  // NOLINT(google-runtime-int): as syscall() takes it
    int error;
};

/// Runs @p check in a forked child in which @p calls fail. @return its exit code, or 77 when that cannot be arranged.
/// CHECK() in the child only prints: @p check tells its result with the code.
inline int with_refused_calls(const std::vector<RefusedCall>& calls, const std::function<int()>& check) {
    const pid_t child{::fork()};
    if (child == 0) {
        if (::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) {  // NOLINT(cppcoreguidelines-pro-type-vararg,hicpp-vararg)
            ::_exit(77);
        }
        constexpr std::uint32_t kNumber{offsetof(seccomp_data, nr)};
        for (const RefusedCall& call : calls) {
            std::array<sock_filter, 4> filter{
                sock_filter{BPF_LD | BPF_W | BPF_ABS, 0U, 0U, kNumber},
                sock_filter{BPF_JMP | BPF_JEQ | BPF_K, 0U, 1U, static_cast<std::uint32_t>(call.number)},
                sock_filter{BPF_RET | BPF_K, 0U, 0U, SECCOMP_RET_ERRNO | static_cast<std::uint32_t>(call.error)},
                sock_filter{BPF_RET | BPF_K, 0U, 0U, SECCOMP_RET_ALLOW}};
            const sock_fprog program{static_cast<std::uint16_t>(filter.size()), filter.data()};
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg,hicpp-vararg)
            if (::prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program) != 0) {
                ::_exit(77);
            }
        }
        ::_exit(check());
    }
    int status{0};
    CHECK(child > 0);
    CHECK(::waitpid(child, &status, 0) == child);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

#endif
#endif  // BORD_TESTS_REFUSED_CALLS_HPP
