#include "TimeRandomizerListener.h"

#include "common/Exception.h"
#include "common/WithErrnoCheck.h"
#include "logger/Logger.h"

#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <elf.h>
#include <sys/prctl.h>
#include <sys/ptrace.h>

namespace s2j {
namespace seccomp {

const Feature TimeRandomizerListener::feature = Feature::FAKE_TIME;

TimeRandomizerListener::TimeRandomizerListener(bool returnZero)
        : returnZero_(returnZero) {}

void TimeRandomizerListener::onPostForkChild() {
    TRACE();

    // PR_SET_TSC with PR_TSC_SIGSEGV causes RDTSC/RDTSCP instructions
    // to deliver SIGSEGV instead of executing. The tracer intercepts
    // these SIGSEGVs and emulates the instructions with random values.
    // This setting is inherited across execve.
    withErrnoCheck(
            "prctl set tsc sigsegv",
            prctl,
            PR_SET_TSC,
            PR_TSC_SIGSEGV,
            0,
            0,
            0);

    logger::debug("Disabled RDTSC/RDTSCP via PR_SET_TSC");
}

tracer::TraceAction TimeRandomizerListener::onPostExec(
        const tracer::TraceEvent& /* traceEvent */,
        tracer::Tracee& tracee) {
    TRACE();

    // vDSO clock_gettime/gettimeofday/time read the time from the vvar page
    // without a syscall (and *_COARSE clocks and time() without RDTSC), which
    // bypasses both seccomp and RDTSC emulation. libc locates vDSO through
    // AT_SYSINFO_EHDR in the auxiliary vector, so we replace that entry with
    // AT_IGNORE right after execve, before any code of the new program runs.
    // libc then falls back to real syscalls, which are blocked by seccomp.
    // The vDSO itself stays mapped, so this does not stop a program that
    // looks for it deliberately.
    const size_t wordSize =
            tracee.getExecutionArch() == tracer::Arch::X86 ? 4 : 8;

    uint64_t address = tracee.getStackPointer();
    auto readWord = [&tracee, wordSize](uint64_t addr, uint64_t& word) {
        word = 0;
        return tracee.readMemory(addr, &word, wordSize);
    };

    // Stack after execve: argc, argv..., NULL, envp..., NULL, auxv...
    uint64_t word;
    if (!readWord(address, word)) {
        throw Exception("Failed to read tracee stack");
    }
    address += (word + 2) * wordSize;
    do {
        if (!readWord(address, word)) {
            throw Exception("Failed to read tracee environment");
        }
        address += wordSize;
    } while (word != 0);

    for (;; address += 2 * wordSize) {
        if (!readWord(address, word)) {
            throw Exception("Failed to read tracee auxiliary vector");
        }
        if (word == AT_NULL) {
            break;
        }
        if (word == AT_SYSINFO_EHDR) {
            uint64_t ignore = AT_IGNORE;
            if (!tracee.writeMemory(address, &ignore, wordSize)) {
                throw Exception("Failed to hide vDSO from tracee");
            }
            logger::debug("Hid vDSO from tracee auxiliary vector");
        }
    }

    return tracer::TraceAction::CONTINUE;
}

tracer::TraceAction TimeRandomizerListener::onTraceEvent(
        const tracer::TraceEvent& traceEvent,
        tracer::Tracee& tracee) {
    int signal = traceEvent.executeEvent.signal & 0xff;
    if (signal != SIGSEGV) {
        return tracer::TraceAction::CONTINUE;
    }

    reg_t rip = tracee.getInstructionPointer();

    // Read instruction bytes at RIP using PTRACE_PEEKTEXT.
    // PEEKTEXT returns -1 on error but -1 can also be valid data,
    // so we must check errno explicitly.
    errno = 0;
    long word = ptrace(PTRACE_PEEKTEXT, tracee.getPid(), rip, nullptr);
    if (errno != 0) {
        // Cannot read memory at RIP, let normal signal handling proceed
        return tracer::TraceAction::CONTINUE;
    }

    auto byte0 = static_cast<uint8_t>(word & 0xff);
    auto byte1 = static_cast<uint8_t>((word >> 8) & 0xff);
    auto byte2 = static_cast<uint8_t>((word >> 16) & 0xff);

    size_t instrSize = 0;
    if (byte0 == 0x0F && byte1 == 0x31) {
        // RDTSC: 0F 31
        instrSize = 2;
    }
    else if (byte0 == 0x0F && byte1 == 0x01 && byte2 == 0xF9) {
        // RDTSCP: 0F 01 F9
        instrSize = 3;
    }
    else {
        // Not RDTSC/RDTSCP, let normal SIGSEGV handling proceed
        return tracer::TraceAction::CONTINUE;
    }

    // Emulate RDTSC with fake values
    reg_t fakeRax = returnZero_ ? 0 : static_cast<reg_t>(rand());
    reg_t fakeRdx = returnZero_ ? 0 : static_cast<reg_t>(rand());

    tracee.setRegisters(rip + instrSize, fakeRax, fakeRdx);
    tracee.suppressSignal();

    logger::debug(
            "Emulated RDTSC at RIP=",
            rip,
            " with fake values RAX=",
            fakeRax,
            " RDX=",
            fakeRdx);

    return tracer::TraceAction::CONTINUE;
}

} // namespace seccomp
} // namespace s2j
