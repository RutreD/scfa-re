// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <tlhelp32.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cinttypes>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string_view>
#include <utility>

#include "scfa/core/diagnostics/CrashHooks.h"
#include "scfa/core/diagnostics/CrashReport.h"
#include "scfa/core/diagnostics/ProbeWatch.h"

namespace scfa::diag
{
  namespace
  {

    /**
     * The Watch section is always registered (it writes nothing when no
     * probe or watch was ever armed).
     */
    void WriteProbeWatchSectionAdapter(
      std::FILE* const sink,
      const CrashSectionInfo& info
    )
    {
      WriteProbeWatchSection(sink, info);
    }

    const bool sProbeWatchSectionRegistered = (AddCrashSection("Watch", &WriteProbeWatchSectionAdapter), true);

  } // namespace

  namespace
  {

    constexpr int kMaxWatches = 4; // DR0-DR3
    constexpr int kMaxProbes = 16;
    constexpr int kMaxLogLines = 512;
    constexpr int kMaxReportsPerWatch = 8;

    /**
     * What one watch covers: the debug register, the rounding of its address and the report go by this width.
     */
    using Watched = std::uint32_t;
    static_assert(sizeof(Watched) <= 4, "DR7 takes the size less one for 1, 2 and 4 bytes, and another value for 8");

    /**
     * The start of what a watch on <address> covers: the debug registers take whole, aligned widths only.
     */
    constexpr std::uintptr_t WatchedStart(
      const std::uintptr_t address
    )
    {
      return address & ~static_cast<std::uintptr_t>(sizeof(Watched) - 1);
    }

    /**
     * Copies the value at <address>; false when it can't be read, also when another thread frees it meanwhile.
     */
    template <class T>
    bool CopyFrom(
      const std::uintptr_t address,
      T& value
    )
    {
      SIZE_T copied = 0;
      const BOOL read = ::ReadProcessMemory(
        ::GetCurrentProcess(), reinterpret_cast<const void*>(address), &value, sizeof(value), &copied
      );
      return read != FALSE && copied == sizeof(value);
    }

    /**
     * All of <text> as a hex number, "0x" or not; false for no digit, anything behind it or a number too large.
     */
    bool ReadHex(
      std::string_view text,
      std::uintptr_t& value
    )
    {
      if (text.starts_with("0x") || text.starts_with("0X")) {
        text.remove_prefix(2);
      }
      const char* const end = text.data() + text.size();
      const auto [rest, error] = std::from_chars(text.data(), end, value, 16);
      return error == std::errc{} && rest == end;
    }

    struct Watch
    {
      std::uintptr_t address = 0; // dword-rounded
      bool armed = false;
      LONG reportCount = 0; // writes seen; threads that write at once count it together
    };
    using Watches = std::array<Watch, kMaxWatches>;

    struct Probe
    {
      std::uintptr_t address = 0; // int3 site
      unsigned char originalByte = 0;
      char watchExpr[64] = {}; // optional "ecx+474", armed on next hit
      bool armed = false;
      int hitCount = 0;
    };

    /**
     * All state lives here. The dormant fast path is one relaxed load of
     * sAnythingArmed inside the debug-exception branch of the vectored
     * handler - zero cost on any non-debug exception.
     */
    struct ProbeWatchState
    {
      Watches watches = {};
      Probe probes[kMaxProbes] = {};

      /**
       * Ring log, mirrored into the crash report and scfa_diag.log.
       */
      char log[kMaxLogLines][160] = {};
      std::uint32_t logLines = 0; // ever written; each takes its place in the ring from this

      volatile LONG anythingArmed = 0;
    };

    /**
     * For a line and for a whole report, in the ring and in scfa_diag.log: DiagLine opens the file for one at a time
     * and dbghelp is not thread-safe. Recursive: a report may itself hit a watch. Outside the state, which is
     * constinit.
     */
    std::recursive_mutex gLogLock;

    ProbeWatchState& PwState()
    {
      constinit static ProbeWatchState state;
      return state;
    }

    void PwLog(
      const char* const format,
      ...
    )
    {
      ProbeWatchState& s = PwState();
      const std::lock_guard lock(gLogLock);
      va_list args;
      va_start(args, format);
      char* const slot = s.log[s.logLines++ % kMaxLogLines];
      (void)::vsnprintf_s(slot, sizeof(s.log[0]), _TRUNCATE, format, args);
      va_end(args);
      DiagLine("[WATCH] %s", slot);
    }

    // ---- DR7 computation ----

    std::uintptr_t ComputeDr7(
      const Watches& watches
    )
    {
      std::uintptr_t dr7 = 0;
      for (int i = 0; i < kMaxWatches; ++i) {
        if (watches[i].armed) {
          dr7 |= (1ull << (2 * i));                          // local enable i
          dr7 |= (0x1ull << (16 + 4 * i));                   // RW=01 (write)
          dr7 |= ((sizeof(Watched) - 1ull) << (18 + 4 * i)); // LEN=11 (dword)
        }
      }
      return dr7;
    }

    /**
     * False when the thread lives on without the registers; one that has ended needs none.
     */
    bool ApplyDebugRegsToThread(
      const DWORD threadId,
      const Watches& watches
    )
    {
      const HANDLE thread =
        ::OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | SYNCHRONIZE, FALSE, threadId);
      if (thread == nullptr) {
        return ::GetLastError() == ERROR_INVALID_PARAMETER; // no such thread any more
      }
      bool applied = false;
      if (::SuspendThread(thread) != static_cast<DWORD>(-1)) {
        CONTEXT context{};
        context.ContextFlags = CONTEXT_DEBUG_REGISTERS;
        if (::GetThreadContext(thread, &context) != FALSE) {
          context.Dr0 = watches[0].armed ? watches[0].address : 0;
          context.Dr1 = watches[1].armed ? watches[1].address : 0;
          context.Dr2 = watches[2].armed ? watches[2].address : 0;
          context.Dr3 = watches[3].armed ? watches[3].address : 0;
          context.Dr6 = 0;
          context.Dr7 = ComputeDr7(watches);
          context.ContextFlags = CONTEXT_DEBUG_REGISTERS;
          applied = ::SetThreadContext(thread, &context) != FALSE;
        }
        (void)::ResumeThread(thread);
      }
      applied = applied || ::WaitForSingleObject(thread, 0) == WAIT_OBJECT_0;
      (void)::CloseHandle(thread);
      return applied;
    }

    /**
     * What the asking thread and its helper share; whoever is done with it last deletes it.
     */
    struct HelperArgs
    {
      enum class State
      {
        Asked,    // the helper has not begun
        Working,  // the helper has it, and the asker waits for its end
        Abandoned // the asker is gone, and the helper changes nothing
      };
      DWORD targetTid;
      Watches watches;
      HANDLE done;
      std::atomic<State> state = State::Asked;
      bool applied = false;
    };

    DWORD WINAPI ArmingHelperThread(
      LPVOID parameter
    )
    {
      auto* const args = static_cast<HelperArgs*>(parameter);
      if (args->state.exchange(HelperArgs::State::Working) == HelperArgs::State::Abandoned) {
        (void)::CloseHandle(args->done);
        delete args;
        return 0;
      }
      args->applied = ApplyDebugRegsToThread(args->targetTid, args->watches);
      (void)::SetEvent(args->done); // the asker deletes <args>
      return 0;
    }

    bool WriteDebugRegsCurrent(
      const Watches& watches
    )
    {
      // `mov drX` is privileged (ring 0); the only user-mode route is
      // SuspendThread + SetThreadContext, and a thread cannot suspend
      // itself. A short-lived helper suspends us, writes the registers and
      // resumes - the standard in-process arming dance.
      const HANDLE done = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
      if (done == nullptr) {
        return false;
      }
      auto* const args = new HelperArgs{::GetCurrentThreadId(), watches, done};
      HANDLE thread = ::CreateThread(nullptr, 0, &ArmingHelperThread, args, 0, nullptr);
      bool applied = false;
      if (thread != nullptr) {
        // No new thread begins while this one holds the loader's lock (a probe in a DLL's start code), so not for ever.
        if (
          ::WaitForSingleObject(done, 2000) != WAIT_OBJECT_0 &&
          args->state.exchange(HelperArgs::State::Abandoned) == HelperArgs::State::Asked
        ) {
          (void)::CloseHandle(thread);
          return false; // the helper deletes <args> when it begins
        }
        (void)::WaitForSingleObject(done, INFINITE); // begun: it ends by itself
        applied = args->applied;
        (void)::WaitForSingleObject(thread, 100); // off the list of threads that ArmWatches walks
        (void)::CloseHandle(thread);
      }
      (void)::CloseHandle(done);
      delete args;
      return applied;
    }

    /**
     * Makes <watches> the set, in the list and in the registers of every thread. False, with both as they were, when
     * this thread's registers can't be written.
     */
    bool ArmWatches(
      const Watches& watches
    )
    {
      ProbeWatchState& s = PwState();
      // Before the registers: a write on another thread reaches the handler at once.
      const Watches before = std::exchange(s.watches, watches);
      ::InterlockedExchange(&s.anythingArmed, 1);
      if (!WriteDebugRegsCurrent(s.watches)) {
        s.watches = before;
        PwLog("watches not set: this thread's debug registers can't be written");
        return false;
      }

      const HANDLE snapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
      if (snapshot == INVALID_HANDLE_VALUE) {
        PwLog("no list of the threads: only thread %lu has the watches", ::GetCurrentThreadId());
        return true;
      }
      THREADENTRY32 entry{};
      entry.dwSize = sizeof(entry);
      const DWORD pid = ::GetCurrentProcessId();
      const DWORD currentTid = ::GetCurrentThreadId();
      if (::Thread32First(snapshot, &entry) != FALSE) {
        do {
          if (entry.th32OwnerProcessID != pid || entry.th32ThreadID == currentTid) {
            continue;
          }
          if (!ApplyDebugRegsToThread(entry.th32ThreadID, s.watches)) {
            PwLog("thread %lu refused the debug registers", entry.th32ThreadID);
          }
        } while (::Thread32Next(snapshot, &entry) != FALSE);
      }
      (void)::CloseHandle(snapshot);
      return true;
    }

    // ---- software breakpoints ----

    bool InstallInt3(
      const std::uintptr_t address,
      unsigned char* const originalByte
    )
    {
      DWORD oldProtect = 0;
      if (::VirtualProtect(reinterpret_cast<void*>(address), 1, PAGE_EXECUTE_READWRITE, &oldProtect) == FALSE) {
        return false;
      }
      *originalByte = *reinterpret_cast<unsigned char*>(address);
      *reinterpret_cast<unsigned char*>(address) = 0xCC;
      (void)::VirtualProtect(reinterpret_cast<void*>(address), 1, oldProtect, &oldProtect);
      FlushInstructionCache(::GetCurrentProcess(), reinterpret_cast<void*>(address), 1);
      return true;
    }

    void RestoreInt3(
      const std::uintptr_t address,
      const unsigned char originalByte
    )
    {
      DWORD oldProtect = 0;
      if (::VirtualProtect(reinterpret_cast<void*>(address), 1, PAGE_EXECUTE_READWRITE, &oldProtect) == FALSE) {
        return;
      }
      *reinterpret_cast<unsigned char*>(address) = originalByte;
      (void)::VirtualProtect(reinterpret_cast<void*>(address), 1, oldProtect, &oldProtect);
      FlushInstructionCache(::GetCurrentProcess(), reinterpret_cast<void*>(address), 1);
    }

    /**
     * The probe this thread is stepping over; DR6 does not say that a step is ours when no watch is armed.
     */
    thread_local const Probe* tSteppingOver = nullptr;

    void StepOverProbe(
      const Probe& probe,
      CONTEXT& context
    )
    {
      // Restore the original byte and trap after its instruction: the program counter is still on it.
      RestoreInt3(probe.address, probe.originalByte);
      context.EFlags |= 0x100; // TF
      tSteppingOver = &probe;
    }

    // ---- expression evaluation in a register context ----
    // Grammar (FADeepProbe subset): reg | reg+hex | [reg+hex]+hex.
    // reg: eax..edi/esp/ebp (x86) or rax..r15 (x64).

    bool EvalWatchExpr(
      const char* const expr,
      const CONTEXT& context,
      std::uintptr_t* const out
    )
    {
      if (expr == nullptr || out == nullptr || expr[0] == '\0') {
        return false;
      }
      char buffer[64] = {};
      (void)::strncpy_s(buffer, expr, _TRUNCATE);

      int length = 0;
      for (char* p = buffer; *p != '\0'; ++p) {
        if (*p != ' ') {
          buffer[length++] = *p;
        }
      }
      buffer[length] = '\0';

      auto regValue = [&](const char* const name, std::uintptr_t& value) -> bool {
#if SCFA_ARCH_X86
        struct
        {
          const char* name;
          std::uintptr_t value;
        } const regs[] = {
          {"eax", context.Eax},
          {"ebx", context.Ebx},
          {"ecx", context.Ecx},
          {"edx", context.Edx},
          {"esi", context.Esi},
          {"edi", context.Edi},
          {"esp", context.Esp},
          {"ebp", context.Ebp},
        };
#elif SCFA_ARCH_X64
        struct
        {
          const char* name;
          std::uintptr_t value;
        } const regs[] = {
          {"rax", context.Rax},
          {"rbx", context.Rbx},
          {"rcx", context.Rcx},
          {"rdx", context.Rdx},
          {"rsi", context.Rsi},
          {"rdi", context.Rdi},
          {"rsp", context.Rsp},
          {"rbp", context.Rbp},
          {"r8", context.R8},
          {"r9", context.R9},
          {"r10", context.R10},
          {"r11", context.R11},
          {"r12", context.R12},
          {"r13", context.R13},
          {"r14", context.R14},
          {"r15", context.R15},
        };
#else
        struct
        {
          const char* name;
          std::uintptr_t value;
        } const regs[] = {};
#endif
        for (const auto& reg : regs) {
          if (::strcmp(name, reg.name) == 0) {
            value = reg.value;
            return true;
          }
        }
        return false;
      };

      std::uintptr_t address = 0;
      int index = 0;

      if (buffer[0] == '[') {
        int close = -1;
        for (int i = 1; buffer[i] != '\0'; ++i) {
          if (buffer[i] == ']') {
            close = i;
            break;
          }
        }
        if (close < 0) {
          return false;
        }
        char inner[48] = {};
        (void)::strncpy_s(inner, sizeof(inner), buffer + 1, close - 1);
        std::uintptr_t base = 0;
        char* const plus = std::strchr(inner, '+');
        if (plus != nullptr) {
          *plus = '\0';
          std::uintptr_t offset = 0;
          if (!regValue(inner, base) || !ReadHex(plus + 1, offset)) {
            return false;
          }
          base += offset;
        } else if (!regValue(inner, base)) {
          return false;
        }
        if (!CopyFrom(base, address)) {
          return false;
        }
        index = close + 1;
      } else {
        char regCopy[16] = {};
        char* const plus = std::strchr(buffer, '+');
        if (plus != nullptr) {
          (void)::strncpy_s(regCopy, sizeof(regCopy), buffer, plus - buffer);
          std::uintptr_t offset = 0;
          if (!regValue(regCopy, address) || !ReadHex(plus + 1, offset)) {
            return false;
          }
          address += offset;
          index = length;
        } else {
          if (!regValue(buffer, address)) {
            return false;
          }
          index = length;
        }
      }

      if (buffer[index] == '+') {
        std::uintptr_t offset = 0;
        if (!ReadHex(buffer + index + 1, offset)) {
          return false;
        }
        address += offset;
      } else if (buffer[index] != '\0') {
        return false;
      }

      *out = WatchedStart(address);
      return true;
    }

    // ---- reports ----

    void EmitWatchReport(
      const std::uintptr_t address,
      const LONG report,
      const CONTEXT& context
    )
    {
      char valueText[24] = "unavailable";
      Watched writtenValue = 0;
      if (CopyFrom(address, writtenValue)) {
        (void)::sprintf_s(valueText, sizeof(valueText), "%llX", static_cast<unsigned long long>(writtenValue));
      }

#if SCFA_ARCH_X86
      const std::uintptr_t pc = context.Eip;
#elif SCFA_ARCH_X64
      const std::uintptr_t pc = context.Rip;
#else
      const std::uintptr_t pc = 0;
#endif

      // The processor reports a watched write when it is done: <pc> is not the instruction that wrote.
      const std::lock_guard lock(gLogLock);
      PwLog(
        "%llX written, next instruction %llX, value %s, report %ld",
        static_cast<unsigned long long>(address),
        static_cast<unsigned long long>(pc),
        valueText,
        report
      );
      DiagLogStack("watch-write");
    }

    // ---- the vectored debug handler ----
    //
    // Handler discipline:
    //  * not armed (fast path): one relaxed load, continue search.
    //  * EXCEPTION_SINGLE_STEP with DR6 B0-B3: hardware watchpoint. Emit the
    //    report, then set RF (resume flag) so the faulting instruction
    //    executes without re-triggering; RF self-clears after one
    //    instruction, which re-arms the watchpoint exactly.
    //  * EXCEPTION_SINGLE_STEP on a thread that steps over a probe (DR6 may
    //    be 0): rewrite the int3, clear TF.
    //  * EXCEPTION_BREAKPOINT whose site is one of ours: count the hit,
    //    evaluate any pending probe watch expression, step over.
    //  * anything else: continue search.

    LONG CALLBACK ProbeWatchVectoredHandler(
      EXCEPTION_POINTERS* const info
    )
    {
      if (PwState().anythingArmed == 0) {
        return EXCEPTION_CONTINUE_SEARCH;
      }
      if (info == nullptr || info->ExceptionRecord == nullptr || info->ContextRecord == nullptr) {
        return EXCEPTION_CONTINUE_SEARCH;
      }

      CONTEXT& context = *info->ContextRecord;
      const DWORD code = info->ExceptionRecord->ExceptionCode;
      ProbeWatchState& s = PwState();

      if (code == EXCEPTION_SINGLE_STEP) {
        const DWORD64 dr6 = context.Dr6;
        bool handled = false;

        // Watchpoint bits first: a stepped instruction may itself write a
        // watched address (the FADeepProbe #3 collision case).
        if ((dr6 & 0xF) != 0) {
          for (int i = 0; i < kMaxWatches; ++i) {
            if ((dr6 & (1ull << i)) == 0 || !s.watches[i].armed) {
              continue;
            }
            const LONG report = ::InterlockedIncrement(&s.watches[i].reportCount);
            if (report <= kMaxReportsPerWatch) {
              EmitWatchReport(s.watches[i].address, report, context);
            }
          }
          context.Dr6 = 0;
          context.EFlags |= 0x10000; // RF: execute without re-trigger
          handled = true;
        }

        // Our step-over trap?
        if (tSteppingOver != nullptr) {
          // The original byte was restored before the step; re-trap. originalByte stays as it was taken when the probe
          // was armed: now the site may already hold another thread's int3.
          unsigned char ignored = 0;
          (void)InstallInt3(tSteppingOver->address, &ignored);
          tSteppingOver = nullptr;
          context.Dr6 = 0;
          context.EFlags &= ~0x100u; // clear TF
          handled = true;
        }

        return handled ? EXCEPTION_CONTINUE_EXECUTION : EXCEPTION_CONTINUE_SEARCH;
      }

      if (code == EXCEPTION_BREAKPOINT) {
#if SCFA_ARCH_X86
        const std::uintptr_t site = context.Eip; // Windows gives the int3's own address
#elif SCFA_ARCH_X64
        const std::uintptr_t site = context.Rip;
#else
        const std::uintptr_t site = 0;
#endif
        for (int i = 0; i < kMaxProbes; ++i) {
          if (!s.probes[i].armed || s.probes[i].address != site) {
            continue;
          }
          Probe& probe = s.probes[i];
          ++probe.hitCount;
          {
            const std::lock_guard lock(gLogLock);
            PwLog("probe %llX hit %d", static_cast<unsigned long long>(site), probe.hitCount);
            DiagLogStack("probe-hit");
          }

          // Arm the probe's watch expression now, in this register context -
          // this reaches objects whose address only exists at this callsite.
          if (probe.watchExpr[0] != '\0') {
            std::uintptr_t watched = 0;
            if (!EvalWatchExpr(probe.watchExpr, context, &watched)) {
              PwLog("probe %llX: no watch, can't read \"%s\"", static_cast<unsigned long long>(site), probe.watchExpr);
            } else {
              // Take the first free watch slot (or 0).
              int slot = -1;
              for (int w = 0; w < kMaxWatches; ++w) {
                if (!s.watches[w].armed) {
                  slot = w;
                  break;
                }
              }
              if (slot < 0) {
                slot = 0;
              }
              Watches watches = s.watches;
              watches[slot] = Watch{watched, true};
              if (ArmWatches(watches)) {
                // Going on would put back the context's debug registers, which are those from before. The low bits
                // alone: the architecture's bit stays.
                context.ContextFlags &= ~(CONTEXT_DEBUG_REGISTERS & 0xFFFF);
                PwLog(
                  "%llX armed by probe %llX (%s)",
                  static_cast<unsigned long long>(watched),
                  static_cast<unsigned long long>(site),
                  probe.watchExpr
                );
              }
            }
            probe.watchExpr[0] = '\0';
          }

          StepOverProbe(probe, context);
          return EXCEPTION_CONTINUE_EXECUTION;
        }
        return EXCEPTION_CONTINUE_SEARCH; // not one of ours
      }

      return EXCEPTION_CONTINUE_SEARCH;
    }

  } // namespace

  void ClearWatches()
  {
    (void)ArmWatches(Watches{});
  }

  bool ParseWatchSpec(
    const char* const spec
  )
  {
    if (spec == nullptr || spec[0] == '\0') {
      return false;
    }
    // A request replaces the whole watch set (FADeepProbe semantics), and only once all of it has been read.
    Watches watches = {};
    int count = 0;
    for (const char* p = spec;; ++count) {
      const std::size_t length = std::strcspn(p, ",");
      const std::string_view one(p, length);
      const std::size_t plus = one.find('+');
      std::uintptr_t address = 0;
      std::uintptr_t offset = 0;
      if (
        count == kMaxWatches || !ReadHex(one.substr(0, plus), address) ||
        (plus != std::string_view::npos && !ReadHex(one.substr(plus + 1), offset))
      ) {
        PwLog("refused watches \"%s\": not 1 to %d of address[+offset] in hex, with commas", spec, kMaxWatches);
        return false;
      }
      watches[count] = Watch{WatchedStart(address + offset), true};
      if (p[length] == '\0') {
        break;
      }
      p += length + 1;
    }

    if (!ArmWatches(watches)) {
      return false;
    }
    for (int i = 0; i <= count; ++i) {
      PwLog("%llX armed (watch %d)", static_cast<unsigned long long>(watches[i].address), i);
    }
    return true;
  }

  bool ParseProbeSpec(
    const char* const spec
  )
  {
    if (spec == nullptr || spec[0] == '\0') {
      return false;
    }
    ProbeWatchState& s = PwState();

    const char* const colon = std::strchr(spec, ':');
    const std::size_t addressLength = (colon != nullptr) ? static_cast<std::size_t>(colon - spec) : std::strlen(spec);
    std::uintptr_t address = 0;
    // A cut expression could still read as another one.
    if (
      !ReadHex(std::string_view(spec, addressLength), address) || address == 0 ||
      (colon != nullptr && std::strlen(colon + 1) >= sizeof(Probe::watchExpr))
    ) {
      PwLog("refused probe \"%s\": not address[:expression] in hex, or the expression is too long", spec);
      return false;
    }

    // No probe is ever taken off, so the first slot that is free or has the address is the one.
    for (int i = 0; i < kMaxProbes; ++i) {
      if (s.probes[i].armed && s.probes[i].address != address) {
        continue;
      }
      const bool inPlace = s.probes[i].armed; // a second int3 would save the first as the original byte
      s.probes[i].armed = true;
      s.probes[i].address = address;
      s.probes[i].hitCount = 0;
      (void)::strncpy_s(
        s.probes[i].watchExpr, sizeof(s.probes[i].watchExpr), (colon != nullptr) ? colon + 1 : "", _TRUNCATE
      );
      if (inPlace || InstallInt3(address, &s.probes[i].originalByte)) {
        ::InterlockedExchange(&s.anythingArmed, 1);
        PwLog(
          "probe %llX armed%s",
          static_cast<unsigned long long>(address),
          (colon != nullptr) ? " with watch expression" : ""
        );
        return true;
      }
      s.probes[i].armed = false;
      return false;
    }
    return false;
  }

  bool ParseFadepProbeRequest(
    const char* const text
  )
  {
    if (text == nullptr) {
      return false;
    }
    if (::strncmp(text, "FADeepProbe watchaddr ", 22) == 0) {
      return ParseWatchSpec(text + 22);
    }
    if (::strncmp(text, "FADeepProbe probe ", 18) == 0) {
      return ParseProbeSpec(text + 18);
    }
    return false;
  }

  void InstallProbeWatchHandler()
  {
    (void)::AddVectoredExceptionHandler(0, &ProbeWatchVectoredHandler); // behind the fault logger
  }

  void WriteProbeWatchSection(
    std::FILE* const sink,
    const CrashSectionInfo& info
  )
  {
    (void)info;
    ProbeWatchState& s = PwState();
    if (s.anythingArmed == 0) {
      return;
    }

    const std::uint32_t lines = s.logLines;
    const std::uint32_t kept = std::min<std::uint32_t>(lines, kMaxLogLines);
    (void)std::fprintf(sink, "probe/watch log (%u events):\n", kept);
    for (std::uint32_t i = lines - kept; i != lines; ++i) {
      (void)std::fprintf(sink, "%s\n", s.log[i % kMaxLogLines]);
    }

    for (int i = 0; i < kMaxProbes; ++i) {
      if (s.probes[i].armed) {
        (void)std::fprintf(
          sink, "probe %llX: %d hit(s)\n", static_cast<unsigned long long>(s.probes[i].address), s.probes[i].hitCount
        );
      }
    }
    for (int i = 0; i < kMaxWatches; ++i) {
      if (s.watches[i].armed) {
        (void)std::fprintf(
          sink,
          "watch %llX: %ld report(s)\n",
          static_cast<unsigned long long>(s.watches[i].address),
          std::min<LONG>(s.watches[i].reportCount, kMaxReportsPerWatch)
        );
      }
    }
    (void)std::fflush(sink);
  }

  void ProbeWatchSelfTest()
  {
    // Arm a watch on a local, write it, and let the handler report. Used by
    // /crashtest watch to verify the whole DR0-DR3 path end to end.
    volatile std::uint32_t scratch = 0;
    char spec[64] = {};
    (void)::sprintf_s(
      spec, sizeof(spec), "%llX", static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(&scratch))
    );
    const Watches before = PwState().watches;
    PwLog("selftest: arming watch on %s", spec);
    if (!ParseWatchSpec(spec)) {
      PwLog("selftest: arm failed");
      return;
    }
    PwLog("selftest: writing 0x42");
    scratch = 0x42; // must produce one watch-write report
    PwLog("selftest: wrote, scratch=%X", static_cast<unsigned>(scratch));
    // the local dies here: a watch left on its stack slot traps later writes and fails system calls that write there
    (void)ArmWatches(before);
  }

} // namespace scfa::diag
