#include "DefaultPolicy.h"
#include "seccomp/action/ActionAllow.h"
#include "seccomp/action/ActionErrno.h"
#include "seccomp/action/ActionKill.h"
#include "seccomp/action/ActionTrace.h"
#include "seccomp/filter/LibSeccompFilter.h"

#include <cerrno>
#include <cstdint>
#include <fcntl.h>
#include <sys/sysinfo.h>
#include <unistd.h>

namespace s2j {
namespace seccomp {
namespace policy {

namespace {

// Layout of struct sysinfo seen by 32-bit programs on 64-bit kernel.
struct CompatSysinfo {
    int32_t uptime;
    uint32_t loads[3];
    uint32_t totalram;
    uint32_t freeram;
    uint32_t sharedram;
    uint32_t bufferram;
    uint32_t totalswap;
    uint32_t freeswap;
    uint16_t procs;
    uint16_t pad;
    uint32_t totalhigh;
    uint32_t freehigh;
    uint32_t mem_unit;
    char _f[8];
};

/**
 * sysinfo with uptime and load averages zeroed. Memory information is real,
 * libc uses it e.g. in sysconf(_SC_PHYS_PAGES).
 */
tracer::TraceAction emulateSysinfo(tracer::Tracee& tracee) {
    struct sysinfo info {};
    if (sysinfo(&info) != 0) {
        tracee.cancelSyscall(-EFAULT);
        return tracer::TraceAction::CONTINUE;
    }
    info.uptime = 0;
    info.loads[0] = info.loads[1] = info.loads[2] = 0;

    uint64_t address = tracee.getSyscallArgument(0);
    bool written;
    if (sizeof(long) == 8 && tracee.getSyscallArch() == tracer::Arch::X86) {
        // Same scaling as kernel's compat_sys_sysinfo
        if ((info.totalram >> 32) != 0 || (info.totalswap >> 32) != 0) {
            int bitcount = 0;
            const auto pageSize = static_cast<uint64_t>(getpagesize());
            while (info.mem_unit < pageSize) {
                info.mem_unit <<= 1;
                bitcount++;
            }
            info.totalram >>= bitcount;
            info.freeram >>= bitcount;
            info.sharedram >>= bitcount;
            info.bufferram >>= bitcount;
            info.totalswap >>= bitcount;
            info.freeswap >>= bitcount;
            info.totalhigh >>= bitcount;
            info.freehigh >>= bitcount;
        }

        CompatSysinfo compat{};
        compat.totalram = info.totalram;
        compat.freeram = info.freeram;
        compat.sharedram = info.sharedram;
        compat.bufferram = info.bufferram;
        compat.totalswap = info.totalswap;
        compat.freeswap = info.freeswap;
        compat.procs = info.procs;
        compat.totalhigh = info.totalhigh;
        compat.freehigh = info.freehigh;
        compat.mem_unit = info.mem_unit;
        written = tracee.writeMemory(address, &compat, sizeof(compat));
    }
    else {
        written = tracee.writeMemory(address, &info, sizeof(info));
    }

    tracee.cancelSyscall(written ? 0 : -EFAULT);
    return tracer::TraceAction::CONTINUE;
}

} // namespace

DefaultPolicy::DefaultPolicy(bool randomizeTime)
        : BaseSyscallPolicy(std::make_shared<action::ActionKill>())
        , randomizeTime_(randomizeTime) {
    addExecutionControlRules();
    addMemoryManagementRules();
    addSystemInformationRules();
    addFileSystemAccessRules();
    addInputOutputRules();
}

const std::vector<SeccompRule>& DefaultPolicy::getRules() const {
    return rules_;
}

void DefaultPolicy::addExecutionControlRules(bool allowFork) {
    // Some syscalls must be enabled
    allowSyscalls(
            {"restart_syscall",
             "getpriority",
             "setpriority",
             "sigaction",
             "sigaltstack",
             "rt_sigaction",
             "rt_sigprocmask",
             "futex",
             "set_tid_address",
             "set_robust_list",
             "getpid",
             "getrandom",
             "sigaltstack",
             "sigsuspend",
             "clock_nanosleep",
             "open",
             "epoll_create1",
             "openat"});

    rules_.emplace_back(SeccompRule(
            "set_thread_area", action::ActionTrace([](auto& /* tracee */) {
                // Allow syscall, let sio2jail detect syscall architecture
                return tracer::TraceAction::CONTINUE;
            })));

    rules_.emplace_back(SeccompRule(
            "execve",
            action::ActionTrace([executed = false](auto& /* tracee */) mutable {
                if (executed) {
                    return tracer::TraceAction::KILL;
                }
                executed = true;
                return tracer::TraceAction::CONTINUE;
            })));

    for (const auto& syscall: {"kill", "tkill"}) {
        rules_.emplace_back(SeccompRule(
                syscall, action::ActionTrace([](auto& tracee) {
                    if (isSignalValid(tracee.getSyscallArgument(1))) {
                        return tracer::TraceAction::CONTINUE;
                    }
                    return tracer::TraceAction::KILL;
                })));
    }

    rules_.emplace_back(
            SeccompRule("tgkill", action::ActionTrace([](auto& tracee) {
                            if (isSignalValid(tracee.getSyscallArgument(2))) {
                                return tracer::TraceAction::CONTINUE;
                            }
                            return tracer::TraceAction::KILL;
                        })));
    for (const auto& syscall: {
                 "exit",
                 "exit_group",
         }) {
        rules_.emplace_back(SeccompRule(syscall, action::ActionTrace()));
    }

    for (const auto& syscall: {"rseq"}) {
        rules_.emplace_back(SeccompRule(syscall, action::ActionErrno(ENOSYS)));
    }

    if (allowFork) {
        allowSyscalls({"fork"});
    }

    // Others may be always unaccessible
    for (const auto& syscall: {"prlimit64"}) {
        rules_.emplace_back(SeccompRule(syscall, action::ActionErrno(EPERM)));
    }
}

void DefaultPolicy::addMemoryManagementRules() {
    allowSyscalls(
            {"brk",
             "mmap",
             "mmap2",
             "munmap",
             "mremap",
             "mprotect",
             "arch_prctl"});

    rules_.emplace_back(SeccompRule{"madvise", action::ActionErrno{EINVAL}});
}

void DefaultPolicy::addSystemInformationRules() {
    allowSyscalls({"getuid",    "getuid32",      "getgid",       "getgid32",
                   "geteuid",   "geteuid32",     "getegid",      "getegid32",
                   "getrlimit", "ugetrlimit",    "getcpu",       "gettid",
                   "getcwd",    "uname",         "olduname",     "oldolduname",
                   "sched_getaffinity", "sched_yield"});

    if (randomizeTime_) {
        // sysinfo exposes uptime in seconds
        rules_.emplace_back(
                SeccompRule("sysinfo", action::ActionTrace(emulateSysinfo)));
        for (const auto& syscall :
             {"clock_gettime", "clock_gettime64", "clock_getres",
              "clock_getres_time64", "gettimeofday", "time"}) {
            rules_.emplace_back(
                    SeccompRule(syscall, action::ActionErrno(EPERM)));
        }
    }
    else {
        allowSyscalls({"sysinfo", "clock_gettime", "clock_gettime64",
                       "clock_getres", "clock_getres_time64", "gettimeofday",
                       "time"});
    }

    // Allow PR_SET_NAME (15) for thread naming - safe operation
    rules_.emplace_back(SeccompRule(
            "prctl", action::ActionAllow(), filter::SyscallArg(0) == 15));
}

void DefaultPolicy::addInputOutputRules() {
    // Allow writing to stdout and stderr
    for (const auto& syscall: {"write", "writev"}) {
        rules_.emplace_back(SeccompRule(
                syscall, action::ActionAllow(), filter::SyscallArg(0) > 0));
    }

    rules_.emplace_back(SeccompRule(
            "dup2", action::ActionAllow(), filter::SyscallArg(1) >= 3));

    // Allow reading from any file descriptor
    allowSyscalls({"read", "readv", "dup", "fcntl", "fcntl64", "pread64"});

    // Allow socket syscalls (needed for Java NIO internal operations)
    // Safe because: network namespace isolation prevents external communication
    allowSyscalls({"socket", "socketpair", "connect", "bind", "listen",
                   "accept", "accept4", "getsockname", "getpeername",
                   "sendto", "recvfrom", "sendmsg", "recvmsg",
                   "shutdown", "setsockopt", "getsockopt"});

    // Allow monitoring any file descriptor
    allowSyscalls(
            {"poll",
             "ppoll",
             "epoll_create",
             "epoll_create1",
             "epoll_ctl",
             "epoll_pwait",
             "epoll_pwait2",
             "epoll_wait",
             "select",
             "pselect6"});

    rules_.emplace_back(SeccompRule("ioctl", action::ActionErrno(ENOTTY)));

    // Allow seeking any file other than stdin/stdou/stderr
    for (const auto& syscall: {"lseek", "_llseek"}) {
        rules_.emplace_back(SeccompRule(
                syscall,
                action::ActionErrno(ESPIPE),
                filter::SyscallArg(0) <= 2));
        rules_.emplace_back(SeccompRule(
                syscall, action::ActionAllow(), filter::SyscallArg(0) >= 3));
    }
}

void DefaultPolicy::addFileSystemAccessRules(bool readOnly) {
    // Allow any informations about file system
    allowSyscalls({
            "stat",
            "stat64",
            "fstat",
            "fstat64",
            "fstatat64",
            "newfstatat",
            "lstat",
            "lstat64",
            "listxattr",
            "llistxattr",
            "flistxattr",
            "readlink",
            "readlinkat",
            "access",
            "faccessat",
            "getdents",
            "getdents64",
    });

    rules_.emplace_back(SeccompRule(
            "close", action::ActionAllow(), filter::SyscallArg(0) >= 3));

    for (const auto& syscall: {
                 "statfs",
                 "statfs64",
                 "fstatfs",
                 "fstatfs64",
                 "statx",
         }) {
        rules_.emplace_back(SeccompRule(syscall, action::ActionErrno(ENOSYS)));
    }

    if (readOnly) {
        rules_.emplace_back(SeccompRule(
                "open",
                action::ActionAllow(),
                (filter::SyscallArg(1) & (O_RDWR | O_WRONLY)) == 0));

        rules_.emplace_back(SeccompRule(
                "openat",
                action::ActionAllow(),
                (filter::SyscallArg(2) & (O_RDWR | O_WRONLY)) == 0));

        for (const auto& syscall: {
                     "unlink",
                     "unlinkat",
                     "symlink",
                     "symlinkat",
                     "mkdir",
                     "mkdirat",
                     "setxattr",
                     "lsetxattr",
                     "fsetxattr",
             }) {
            rules_.emplace_back(
                    SeccompRule(syscall, action::ActionErrno(EPERM)));
        }
    }
    else {
        allowSyscalls({
                "open",
                "openat",
                "unlink",
                "unlinkat",
                "symlink",
                "symlinkat",
                "mkdir",
                "mkdirat",
                "setxattr",
                "lsetxattr",
                "fsetxattr",
        });
    }
}

void DefaultPolicy::allowSyscalls(std::initializer_list<std::string> syscalls) {
    for (const auto& syscall: syscalls) {
        rules_.emplace_back(SeccompRule(syscall, action::ActionAllow()));
    }
}

} // namespace policy
} // namespace seccomp
} // namespace s2j
