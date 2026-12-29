#include "Tracee.h"

#include "common/Assert.h"
#include "common/Exception.h"
#include "common/WithErrnoCheck.h"

#include <sys/ptrace.h>
#include <sys/uio.h>

#include <csignal>
#include <cstdint>

namespace s2j {
namespace tracer {

Tracee::Tracee(std::shared_ptr<ProcessInfo> traceeInfo)
        : traceeInfo_{std::move(traceeInfo)}, syscallArch_{Arch::UNKNOWN} {
    assert(traceeInfo_ != nullptr);

    if (isAlive()) {
        try {
            withErrnoCheck(
                    "ptrace getregs",
                    ptrace,
                    PTRACE_GETREGS,
                    getPid(),
                    nullptr,
                    &regs_);
        }
        catch (const SystemException& e) {
            if (e.getErrno() != ESRCH) {
                throw;
            }
        }
    }
}

bool Tracee::isAlive() {
    return kill(getPid(), 0) == 0;
}

int64_t Tracee::getEventMsg() {
    int64_t code;
    withErrnoCheck(
            "ptrace geteventmsg",
            ptrace,
            PTRACE_GETEVENTMSG,
            getPid(),
            nullptr,
            &code);
    return code;
}

void Tracee::setSyscallArch(Arch arch) {
    syscallArch_ = arch;
}

Arch Tracee::getSyscallArch() const {
    return syscallArch_;
}

reg_t Tracee::getSyscallNumber() {
    if (syscallArch_ == Arch::UNKNOWN) {
        throw Exception("Can't get syscall number, unknown syscall arch");
    }
#if defined(__x86_64__)
    return regs_.orig_rax;
#elif defined(__i386__)
    return regs_.orig_eax;
#else
#error "arch not supported"
#endif
}

reg_t Tracee::getSyscallArgument(uint8_t argumentNumber) {
#if defined(__x86_64__)
    if (syscallArch_ == Arch::X86) {
        switch (argumentNumber) {
        case 0:
            return static_cast<uint32_t>(regs_.rbx);

        case 1:
            return static_cast<uint32_t>(regs_.rcx);

        case 2:
            return static_cast<uint32_t>(regs_.rdx);

        case 3:
            return static_cast<uint32_t>(regs_.rsi);

        case 4:
            return static_cast<uint32_t>(regs_.rdi);

        case 5:
            return static_cast<uint32_t>(regs_.rbp);
        }
    }
    else if (syscallArch_ == Arch::X86_64) {
        switch (argumentNumber) {
        case 0:
            return regs_.rdi;

        case 1:
            return regs_.rsi;

        case 2:
            return regs_.rdx;

        case 3:
            return regs_.r10;

        case 4:
            return regs_.r8;

        case 5:
            return regs_.r9;
        }
    }
#elif defined(__i386__)
    if (syscallArch_ == Arch::X86) {
        switch (argumentNumber) {
        case 0:
            return static_cast<uint32_t>(regs_.ebx);

        case 1:
            return static_cast<uint32_t>(regs_.ecx);

        case 2:
            return static_cast<uint32_t>(regs_.edx);

        case 3:
            return static_cast<uint32_t>(regs_.esi);

        case 4:
            return static_cast<uint32_t>(regs_.edi);

        case 5:
            return static_cast<uint32_t>(regs_.ebp);
        }
    }
    else if (syscallArch_ == Arch::X86_64) {
        throw s2j::AssertionException(
                "Tracing 64bit program from 32bit not implemented");
    }
#else
#error "arch not supported"
#endif
    else {
        throw Exception("Can't get syscall argument, unknown syscall arch");
    }
    throw Exception(
            "No such syscall argument number " +
            std::to_string(argumentNumber));
}

std::string Tracee::getMemoryString(
        uint64_t /*address*/,
        size_t /*sizeLimit*/) {
    NOT_IMPLEMENTED();
    // This code is broken in may ways. Implement using process_vm_readv
    // syscall.
    /*
    for (size_t ptr = address; str.size() < sizeLimit; ptr += sizeof(int)) {
        int word = withErrnoCheck(
                "ptrace peektext",
                ptrace,
                PTRACE_PEEKTEXT,
                traceePid_,
                ptr,
                nullptr);
        for (size_t i = 0; i < sizeof(word); ++i) {
            char byte = (word >> (8 * i));
            if (byte == '\0')
                return str;
            str += byte;
        }
    }
    */
}

reg_t Tracee::getInstructionPointer() const {
#if defined(__x86_64__)
    return regs_.rip;
#elif defined(__i386__)
    return regs_.eip;
#else
#error "arch not supported"
#endif
}

reg_t Tracee::getStackPointer() const {
#if defined(__x86_64__)
    return regs_.rsp;
#elif defined(__i386__)
    return regs_.esp;
#else
#error "arch not supported"
#endif
}

Arch Tracee::getExecutionArch() const {
#if defined(__x86_64__)
    // __USER32_CS, 64-bit code runs with __USER_CS (0x33)
    return regs_.cs == 0x23 ? Arch::X86 : Arch::X86_64;
#elif defined(__i386__)
    return Arch::X86;
#else
#error "arch not supported"
#endif
}

bool Tracee::readMemory(uint64_t address, void* buffer, size_t size) {
    struct iovec local = {buffer, size};
    struct iovec remote = {reinterpret_cast<void*>(address), size};
    return process_vm_readv(getPid(), &local, 1, &remote, 1, 0) ==
           static_cast<ssize_t>(size);
}

bool Tracee::writeMemory(uint64_t address, const void* buffer, size_t size) {
    struct iovec local = {const_cast<void*>(buffer), size};
    struct iovec remote = {reinterpret_cast<void*>(address), size};
    return process_vm_writev(getPid(), &local, 1, &remote, 1, 0) ==
           static_cast<ssize_t>(size);
}

void Tracee::setRegisters(reg_t rip, reg_t rax, reg_t rdx) {
#if defined(__x86_64__)
    regs_.rip = rip;
    regs_.rax = rax;
    regs_.rdx = rdx;
#elif defined(__i386__)
    regs_.eip = rip;
    regs_.eax = rax;
    regs_.edx = rdx;
#else
#error "arch not supported"
#endif
    withErrnoCheck(
            "ptrace setregs",
            ptrace,
            PTRACE_SETREGS,
            getPid(),
            nullptr,
            &regs_);
}

void Tracee::cancelSyscall(reg_t returnValue) {
#if defined(__x86_64__)
    regs_.orig_rax = -1;
    regs_.rax = returnValue;
#elif defined(__i386__)
    regs_.orig_eax = -1;
    regs_.eax = returnValue;
#else
#error "arch not supported"
#endif
    withErrnoCheck(
            "ptrace setregs",
            ptrace,
            PTRACE_SETREGS,
            getPid(),
            nullptr,
            &regs_);
}

} // namespace tracer

std::string to_string(const tracer::Arch arch) {
    switch (arch) {
    case tracer::Arch::X86:
        return "x86";
    case tracer::Arch::X86_64:
        return "x86_64";
    default:
        return "UNKNOWN";
    }
}

} // namespace s2j
