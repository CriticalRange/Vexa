//
// Created by critical on 12.03.2026.
//

#include <FEXCore/HLE/SyscallHandler.h>
#include <FEXCore/Core/CoreState.h>
#include <FEXCore/Core/CodeCache.h>
#include <FEXCore/Utils/SignalScopeGuards.h>
#include <Tools/LinuxEmulation/LinuxSyscalls/GdbServer.h>
#include <Tools/LinuxEmulation/LinuxSyscalls/LinuxAllocator.h>
#include <Tools/LinuxEmulation/LinuxSyscalls/Syscalls.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

#include "syscalls.h"
#include "resources.h"
#include "allocator.h"
#include "../../logging/native_log.h"

namespace FEX::HLE::x64 {
    fextl::unique_ptr<FEX::HLE::SyscallHandler> CreateHandler(
            FEXCore::Context::Context *ctx,
            FEX::HLE::SignalDelegator *signalDelegator,
            FEX::HLE::ThunkHandler *thunkHandler
    );
}

namespace FEX::HLE::x32 {
    fextl::unique_ptr<FEX::HLE::SyscallHandler> CreateHandler(
            FEXCore::Context::Context *ctx,
            FEX::HLE::SignalDelegator *signalDelegator,
            FEX::HLE::ThunkHandler *thunkHandler,
            fextl::unique_ptr<FEX::HLE::MemAllocator> allocator
    );
}

namespace {
std::atomic<bool> wineDirectSyscallsEnabled{false};
}

namespace Vexa::Runtime::Init {
    Vexa::Common::Result SetupSyscalls(JNIEnv *env, Resources &state) {
        const char* wineDirect = std::getenv("VEXA_WINE_DIRECT_SYSCALLS");
        wineDirectSyscallsEnabled.store(wineDirect && !std::strcmp(wineDirect, "1"), std::memory_order_relaxed);
        auto sysHandler = state.is64BitMode
                          ? FEX::HLE::x64::CreateHandler(
                                state.ctx.get(),
                                state.signalDelegator.get(),
                                state.thunkHandler.get()
                        )
                          : FEX::HLE::x32::CreateHandler(
                                state.ctx.get(),
                                state.signalDelegator.get(),
                                state.thunkHandler.get(),
                                TakeGuestAllocator()
                        );
        if (!sysHandler) {
            return {Vexa::Common::Code::CreateSyscallHandlerFailed, Vexa::Common::Phase::Init,
                    "Failed to create Syscall Handler"};
        }
        auto *linuxSyscallHandler = dynamic_cast<FEX::HLE::SyscallHandler *>(sysHandler.get());
        if (!linuxSyscallHandler) {
            return {Vexa::Common::Code::UnexpectedSyscallHandlerType, Vexa::Common::Phase::Init,
                    "Unexpected Syscall Handler Type; expected: Linux"};
        }
        state.linuxSyscallHandler = linuxSyscallHandler;
        state.syscallHandler = std::move(sysHandler);
        state.ctx->SetSyscallHandler(state.syscallHandler.get());

        // FEX refuses guest MAP_FIXED over host memory. The wrap.sh preload
        // (reserve/vexa_reserve_low.c) holds low VA for ET_EXEC guests such as
        // Brotato; tell FEX those PROT_NONE ranges may be replaced by the guest.
        if (FILE *maps = ::fopen("/proc/self/maps", "re")) {
            char line[512];
            while (::fgets(line, sizeof(line), maps)) {
                unsigned long long begin = 0, end = 0;
                if (::strstr(line, "[anon:vexa-guest-va]") &&
                    ::sscanf(line, "%llx-%llx", &begin, &end) == 2 && end > begin) {
                    state.linuxSyscallHandler->AddGuestClaimableRange(begin, end - begin);
                }
            }
            ::fclose(maps);
        }

        // Optional in-process gdb server for guest-level backtraces. The FEX
        // gdb stub serves guest threads/registers over a unix socket — the only
        // way to see where an x86 guest thread is actually parked. Enable by
        // creating <files>/fex_gdb.flag in the app data dir.
        {
            const char *flagEnv = ::getenv("VEXA_FEX_GDB");
            const bool enabled =
                    ::access("/data/data/com.critical.vexaemulator/files/fex_gdb.flag", F_OK) == 0 ||
                    (flagEnv && flagEnv[0] && flagEnv[0] != '0');
            if (enabled) {
                state.gdbServer = new FEX::GdbServer(
                        state.ctx.get(), state.signalDelegator.get(), state.linuxSyscallHandler);
                VEXA_LOGI(env, "FEX", "GdbServer started", "{}");
            }
        }

        VEXA_LOGI(env, "FEX",
                  "Syscall ABI",
                  Vexa::Log::AddFields({
                                               Vexa::Log::F("is64",
                                                            static_cast<int>(state.linuxSyscallHandler->Is64BitMode()))
                                       }).c_str()
        );
        return {Vexa::Common::Code::Ok, Vexa::Common::Phase::Init,
                "Syscall Handler initialized OK"};
    }

    Vexa::Common::Result SetupParentThread(Resources &state) {
        if (!state.linuxSyscallHandler) {
            return {Vexa::Common::Code::MissingSyscallHandler, Vexa::Common::Phase::Init,
                    "Missing Syscall Handler!"};
        }
        if (!state.signalDelegator) {
            return {Vexa::Common::Code::MissingSignalDelegator, Vexa::Common::Phase::Init,
                    "Missing Signal Delegator!"};
        }
        if (!state.thunkHandler) {
            return {Vexa::Common::Code::MissingThunkHandler, Vexa::Common::Phase::Init,
                    "Missing Thunk Handler!"};
        }
        state.parentThread = state.linuxSyscallHandler->TM.CreateThread(0, 0);
        if (!state.parentThread) {
            return {Vexa::Common::Code::CreateParentThreadFailed, Vexa::Common::Phase::Init,
                    "Error creating Parent Thread."};
        }

        state.linuxSyscallHandler->TM.TrackThread(state.parentThread);
        state.linuxSyscallHandler->RegisterTLSState(state.parentThread);
        return {Vexa::Common::Code::Ok, Vexa::Common::Phase::Init,
                "Syscall Handler initialized"};
    }

    void StopGuestThreads(Resources &state) {
        if (!state.linuxSyscallHandler) return;
        state.linuxSyscallHandler->TM.Stop(true);
        while (!state.linuxSyscallHandler->TM.WaitForOtherThreadsToExit(
                state.parentThread, std::chrono::milliseconds(1000))) {
            VEXA_LOGW(nullptr, "FEX", "Waiting for guest threads before teardown", "{}");
        }
    }

    void TeardownParentThread(Resources &state) {
        if (!state.linuxSyscallHandler || !state.parentThread) return;
        state.linuxSyscallHandler->UninstallTLSState(state.parentThread);
        state.linuxSyscallHandler->TM.DestroyThread(state.parentThread);
        state.parentThread = nullptr;
    }
}

// Opt-in Wine direct NT syscall compatibility for low-address Android mappings.
// Ordinary Linux ELF code always retains the Linux syscall ABI.
extern "C" bool Vexa_TryWineDirectSyscall(FEXCore::Core::CpuStateFrame* frame) {
    if (!wineDirectSyscallsEnabled.load(std::memory_order_relaxed)) return false;
    auto* handler = FEX::HLE::_SyscallHandler;
    if (!handler) return false;
    auto& tracking = handler->VMATracking;
    auto lock = FEXCore::GuardSignalDeferringSection(tracking.Mutex, frame->Thread);
    auto find = [&](uint64_t address, uint64_t length) {
        auto it = tracking.FindVMAEntry(address);
        return it != tracking.VMAs.end() && length <= it->second.Length &&
            address - it->second.Base <= it->second.Length - length ? &it->second : nullptr;
    };
    auto isElf = [](const FEX::HLE::VMATracking::MappedResource* resource) {
        if (!resource) return false;
        for (auto* mapping = resource->FirstVMA; mapping; mapping = mapping->ResourceNextVMA) {
            if (!mapping->Offset && mapping->Prot.Readable && mapping->Length >= 4) {
                const auto* bytes = reinterpret_cast<const unsigned char*>(mapping->Base);
                return bytes[0] == 0x7f && bytes[1] == 'E' && bytes[2] == 'L' && bytes[3] == 'F';
            }
        }
        return false;
    };
    auto* code = find(frame->State.rip, 2);
    if (!code || !code->Prot.Executable || !code->Prot.Readable) return false;
    // Inspect the mapped ELF header; code-cache metadata is optional.
    if (isElf(code->Resource)) {
        // Optional bounded diagnostics for Wine hard-error messages. Observe
        // the existing stderr write without changing the call or its result.
        if (frame->State.gregs[FEXCore::X86State::REG_RAX] == 1 &&
            frame->State.gregs[FEXCore::X86State::REG_RDI] == 2 &&
            std::getenv("VEXA_WINE_HARDERROR_DIAGNOSTICS")) {
            const auto address = frame->State.gregs[FEXCore::X86State::REG_RSI];
            const auto length = frame->State.gregs[FEXCore::X86State::REG_RDX];
            auto* buffer = find(address, length);
            if (length && length < 2048 && buffer && buffer->Prot.Readable) {
                char message[2048]{};
                std::memcpy(message, reinterpret_cast<const void*>(address), length);
                const char* marker = std::strstr(message, ":NtRaiseHardError ");
                unsigned status = 0, count = 0, mask = 0;
                unsigned long long params = 0;
                if (marker && std::sscanf(marker, ":NtRaiseHardError %x %u %x %llx", &status, &count, &mask, &params) == 4 && count <= 8) {
                    auto* array = find(params, count * 8);
                    if (array && array->Prot.Readable) for (unsigned i = 0; i < count; ++i) {
                        const auto value = reinterpret_cast<const uint64_t*>(params)[i];
                        std::fprintf(stderr, "[VEXA][HARDERROR] status=%x param=%u value=%llx\n", status, i, static_cast<unsigned long long>(value));
                        auto* descriptor = find(value, 16);
                        if (!(mask & (1u << i)) || !descriptor || !descriptor->Prot.Readable) continue;
                        const auto bytes = *reinterpret_cast<const uint16_t*>(value);
                        const auto text = *reinterpret_cast<const uint64_t*>(value + 8);
                        auto* string = find(text, bytes);
                        if (!bytes || bytes > 2048 || !string || !string->Prot.Readable) continue;
                        char ascii[1025]{};
                        for (unsigned j = 0; j < bytes / 2; ++j) {
                            auto ch = reinterpret_cast<const uint16_t*>(text)[j];
                            ascii[j] = ch >= 32 && ch < 127 ? char(ch) : '?';
                        }
                        std::fprintf(stderr, "[VEXA][HARDERROR] text=%s\n", ascii);
                    }
                }
            }
        }
        return false;
    }
    if (code->Resource) {
        bool pe = false;
        for (auto* mapping = code->Resource->FirstVMA; mapping; mapping = mapping->ResourceNextVMA) {
            if (!mapping->Offset && mapping->Prot.Readable && mapping->Length >= 2) {
                const auto* bytes = reinterpret_cast<const unsigned char*>(mapping->Base);
                pe = bytes[0] == 'M' && bytes[1] == 'Z';
                break;
            }
        }
        // Unknown file-backed executable regions keep their original ABI.
        if (!pe) return false;
    }
    auto* shared = find(0x7ffe1000, sizeof(uint64_t));
    if (!shared || !shared->Prot.Readable) return false;
    const uint64_t dispatcher = *reinterpret_cast<const uint64_t*>(0x7ffe1000);
    auto* target = find(dispatcher, 256);
    if (!target || !target->Prot.Executable || !target->Prot.Readable || !isElf(target->Resource)) return false;
    // Pinned Proton dispatcher rewinds the normal stub CALL return by 11 bytes.
    // Require that exact prolog before applying the corresponding adjustment.
    const auto* prolog = reinterpret_cast<const unsigned char*>(dispatcher);
    bool rewind = false;
    const unsigned char adjustment[] = {0x48, 0x83, 0x69, 0x70, 0x0b};
    for (unsigned n = 0; n + sizeof(adjustment) <= 256; ++n)
        if (!std::memcmp(prolog + n, adjustment, sizeof(adjustment))) { rewind = true; break; }
    if (!rewind) return false;
    const uint64_t sp = frame->State.gregs[FEXCore::X86State::REG_RSP];
    if (sp < 8) return false;
    auto* stack = find(sp - 8, 8);
    if (!stack || !stack->Prot.Writable) return false;
    const auto* opcode = reinterpret_cast<const unsigned char*>(frame->State.rip);
    if (opcode[0] != 0x0f || opcode[1] != 0x05) return false;
    // Wine's published dispatcher entry has a CALL ABI and restores R10 as
    // Windows' first argument. Supply the return address expected by its prolog.
    *reinterpret_cast<uint64_t*>(sp - 8) = frame->State.rip + 2 + 11;
    frame->State.gregs[FEXCore::X86State::REG_RSP] = sp - 8;
    frame->State.rip = dispatcher;
    std::fprintf(stderr, "[VEXA][WINE] direct NT syscall redirected nr=%llu\n",
        static_cast<unsigned long long>(frame->State.gregs[FEXCore::X86State::REG_RAX]));
    return true;
}
