// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include "platform/EnvNames.h"

#include <dbghelp.h>
#include <intrin.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>

#include "scfa/core/utils/BackgroundLogFile.h"
#include "scfa/core/diagnostics/BuildInfo.h"
#include "scfa/core/diagnostics/CommandLineRedact.h"
#include "scfa/core/diagnostics/CrashHooks.h"
#include "scfa/core/diagnostics/CrashReport.h"
#include "scfa/core/diagnostics/FirstUseText.h"
#include "scfa/core/diagnostics/ReportNames.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"

namespace scfa::diag
{
  namespace
  {

    constexpr std::size_t kMaxSections = 8;
    constexpr std::uint32_t kMaxFramesPerThread = 64;

    struct SectionRegistry
    {
      const char* names[kMaxSections] = {};
      CrashSectionWriter writers[kMaxSections] = {};
      int priorities[kMaxSections] = {};
      std::size_t count = 0;
    };

    SectionRegistry& SectionRegistryInstance()
    {
      constinit static SectionRegistry registry;
      return registry;
    }

    /**
     * Re-entry guard: the first fatal path to arrive writes the report; a
     * nested fault inside the writer, and the faults that follow a fatal one
     * (Die's breakpoint after its report), must not write a second one. A
     * failed assertion's report (scfa::TakeAssertFailureReport) frees the
     * writer again when done, as the game goes on, so a later crash still
     * gets its report. A fatal fault on another thread meanwhile waits for
     * either, as it ends the process.
     */
    constexpr LONG kReportIdle = 0;
    constexpr LONG kReportWriting = 1;
    constexpr LONG kReportFatalWritten = 2;
    volatile LONG sReportState = kReportIdle;
    thread_local bool tWritingReport = false; // this thread writes the report now (a nested fault)

    /**
     * The paths that CrashReportPath, CrashDumpPath and CrashLatestReportPath
     * give. Any thread may ask, and so may a crash in the middle of making them.
     */
    constexpr std::size_t kPathBytes = MAX_PATH * 2;
    constinit ReportNames<kPathBytes> gReportNames;
    constinit FirstUseText<kPathBytes> gLatestReportPath;

    /**
     * One fprintf + flush per line. If the process dies mid-report, every completed line is already on disk.
     * Format-checked by the compiler, as a mismatched argument would fault inside the crash handler.
     */
    [[gnu::format(printf, 2, 3)]] void ReportLine(
      std::FILE* const sink,
      const char* const format,
      ...
    )
    {
      if (sink == nullptr) {
        return;
      }
      std::va_list args;
      va_start(args, format);
      (void)std::vfprintf(sink, format, args);
      va_end(args);
      (void)std::fputc('\n', sink);
      (void)std::fflush(sink);
    }

    // ------------------------------------------------------------------
    // Path resolution (beside the executable, like scfa_diag.log)
    // ------------------------------------------------------------------

    void ResolveExeDir(
      char* outDir,
      const std::size_t bytes
    )
    {
      char exePath[MAX_PATH * 2] = {};
      const DWORD written = ::GetModuleFileNameA(nullptr, exePath, static_cast<DWORD>(sizeof(exePath)));
      if (written == 0u || written >= sizeof(exePath)) {
        (void)::strcpy_s(outDir, bytes, ".");
        return;
      }
      char* lastSlash = std::strrchr(exePath, '\\');
      if (lastSlash == nullptr) {
        (void)::strcpy_s(outDir, bytes, ".");
        return;
      }
      *(lastSlash + 1) = '\0';
      (void)::strcpy_s(outDir, bytes, exePath);
    }

    /**
     * `<exe dir>\scfa_crash_YYYYMMDD_HHMMSS.txt`, `_assert.txt` for a failed assertion's report (the game goes on after
     * one, so the crash after it keeps it), and the dump beside it with the same stem.
     */
    void WriteReportNames(
      ReportNames<kPathBytes>::Names& names,
      const bool assertion
    )
    {
      char exeDir[MAX_PATH * 2] = {};
      ResolveExeDir(exeDir, sizeof(exeDir));
      SYSTEMTIME now{};
      ::GetLocalTime(&now);
      const auto name = [&](char* const path, const std::size_t bytes, const char* const extension) {
        (void)::sprintf_s(
          path,
          bytes,
          "%sscfa_crash_%04u%02u%02u_%02u%02u%02u%s%s",
          exeDir,
          now.wYear,
          now.wMonth,
          now.wDay,
          now.wHour,
          now.wMinute,
          now.wSecond,
          assertion ? "_assert" : "",
          extension
        );
      };
      name(names.report, sizeof(names.report), ".txt");
      name(names.dump, sizeof(names.dump), ".dmp");
    }

    const ReportNames<kPathBytes>::Names& NewestReportNames()
    {
      return gReportNames.Newest([](ReportNames<kPathBytes>::Names& names) {
        WriteReportNames(names, false);
      });
    }

  } // namespace

  // The newest report's timestamped path.
  const char* CrashReportPath()
  {
    return NewestReportNames().report;
  }

  /**
   * Dump path pairs with the newest report: same timestamp stem, `.dmp`.
   */
  const char* CrashDumpPath()
  {
    return NewestReportNames().dump;
  }

  const char* CrashLatestReportPath()
  {
    return gLatestReportPath.Get([](char* const out, const std::size_t bytes) {
      char exeDir[MAX_PATH * 2] = {};
      ResolveExeDir(exeDir, sizeof(exeDir));
      (void)::sprintf_s(out, bytes, "%sscfa_crash_latest.txt", exeDir);
    });
  }

  namespace
  {

    // ------------------------------------------------------------------
    // Header sections
    // ------------------------------------------------------------------

    void WriteBuildSection(
      std::FILE* const sink
    )
    {
#if SCFA_ARCH_X86
      ReportLine(sink, "Arch      : x86");
#elif SCFA_ARCH_X64
      ReportLine(sink, "Arch      : x64");
#else
      ReportLine(sink, "Arch      : unknown");
#endif
#ifdef NDEBUG
      ReportLine(sink, "Config    : Release");
#else
      ReportLine(sink, "Config    : Debug");
#endif
      ReportLine(sink, "Built     : %s %s", __DATE__, __TIME__);
      ReportLine(sink, "Commit    : %s", BuildIdentity()); // Added in our engine implementation (issue #215)
#ifdef _MSC_VER
      ReportLine(sink, "Compiler  : MSVC %d", _MSC_VER);
#endif

      // PDB identity read straight from the PE debug directory (deterministic,
      // no symbol machinery): the RSDS record carries the signature GUID and
      // age. With this pair, any module+RVA line in this report and the .dmp
      // resolve against exactly one archived PDB.
      {
        const HMODULE exeModule = ::GetModuleHandleW(nullptr);
        if (exeModule != nullptr) {
          const auto* const base = reinterpret_cast<const unsigned char*>(exeModule);
          const auto* const dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
          if (dos->e_magic == IMAGE_DOS_SIGNATURE) {
            const auto* const nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
            if (nt->Signature == IMAGE_NT_SIGNATURE) {
              const auto& debugDirectory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
              if (debugDirectory.Size != 0) {
                const auto* const debug =
                  reinterpret_cast<const IMAGE_DEBUG_DIRECTORY*>(base + debugDirectory.VirtualAddress);
                const DWORD entries = debugDirectory.Size / sizeof(IMAGE_DEBUG_DIRECTORY);
                for (DWORD e = 0; e < entries; ++e) {
                  if (debug[e].Type != IMAGE_DEBUG_TYPE_CODEVIEW || debug[e].AddressOfRawData == 0) {
                    continue;
                  }
                  // CV_INFO_PDB70: 'RSDS', GUID, age, zero-terminated path.
                  // AddressOfRawData is the mapped RVA (PointerToRawData is a
                  // file offset and does not map into memory).
                  const auto* const cv = base + debug[e].AddressOfRawData;
                  if (cv[0] == 'R' && cv[1] == 'S' && cv[2] == 'D' && cv[3] == 'S') {
                    GUID sig{};
                    DWORD age = 0;
                    std::memcpy(&sig, cv + 4, sizeof(sig));
                    std::memcpy(&age, cv + 20, sizeof(age));
                    const char* const pdbPath = reinterpret_cast<const char*>(cv + 24);
                    ReportLine(
                      sink,
                      "PDB       : {%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X} age=%lu",
                      sig.Data1,
                      sig.Data2,
                      sig.Data3,
                      sig.Data4[0],
                      sig.Data4[1],
                      sig.Data4[2],
                      sig.Data4[3],
                      sig.Data4[4],
                      sig.Data4[5],
                      sig.Data4[6],
                      sig.Data4[7],
                      age
                    );
                    ReportLine(sink, "PDB file  : %s", pdbPath);
                    break;
                  }
                }
              }
            }
          }
        }
      }
    }

    void WriteProcessSection(
      std::FILE* const sink
    )
    {
      ReportLine(sink, "");
      ReportLine(sink, "--- Process ---");
      ReportLine(sink, "pid=%lu faulting tid=%lu", ::GetCurrentProcessId(), ::GetCurrentThreadId());

      char exePath[MAX_PATH * 2] = {};
      const DWORD exeLen = ::GetModuleFileNameA(nullptr, exePath, static_cast<DWORD>(sizeof(exePath)));
      ReportLine(sink, "exe       : %s", (exeLen != 0u) ? exePath : "(unknown)");

      if (exeLen != 0u) {
        HANDLE exeFile =
          ::CreateFileA(exePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (exeFile != INVALID_HANDLE_VALUE) {
          FILETIME mtime{};
          SYSTEMTIME st{};
          if (
            ::GetFileTime(exeFile, nullptr, nullptr, &mtime) != FALSE && ::FileTimeToSystemTime(&mtime, &st) != FALSE
          ) {
            ReportLine(
              sink,
              "exe stamp : %04u-%02u-%02u %02u:%02u:%02u",
              st.wYear,
              st.wMonth,
              st.wDay,
              st.wHour,
              st.wMinute,
              st.wSecond
            );
          }
          LARGE_INTEGER size{};
          if (::GetFileSizeEx(exeFile, &size) != FALSE) {
            ReportLine(sink, "exe bytes : %lld", static_cast<long long>(size.QuadPart));
          }
          (void)::CloseHandle(exeFile);
        }
      }

      // Secret option values (tokens, the launcher's nonce) show as [redact]: players share these reports.
      const char* const cmd = ::GetCommandLineA();
      if (sink != nullptr) {
        (void)std::fputs("cmdline   : ", sink);
        WriteRedactedCommandLine(sink, (cmd != nullptr) ? cmd : "(null)");
      }
      ReportLine(sink, "");
    }

    void WriteSystemSection(
      std::FILE* const sink
    )
    {
      ReportLine(sink, "");
      ReportLine(sink, "--- System ---");

      using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
      const auto rtlGetVersion =
        reinterpret_cast<RtlGetVersionFn>(::GetProcAddress(::GetModuleHandleA("ntdll.dll"), "RtlGetVersion"));
      if (rtlGetVersion != nullptr) {
        RTL_OSVERSIONINFOW info{};
        info.dwOSVersionInfoSize = sizeof(info);
        if (rtlGetVersion(&info) == 0) {
          ReportLine(
            sink, "OS        : Windows %lu.%lu.%lu", info.dwMajorVersion, info.dwMinorVersion, info.dwBuildNumber
          );
        }
      }

      SYSTEM_INFO sysInfo{};
      ::GetNativeSystemInfo(&sysInfo);
      ReportLine(sink, "CPUs      : %lu logical", sysInfo.dwNumberOfProcessors);

      // Added in our engine implementation (issue #216): the CPU model and the instruction-set
      // extensions that can change how a build's floating-point code runs.
      int regs[4] = {};
      __cpuid(regs, static_cast<int>(0x80000000u));
      if (static_cast<unsigned>(regs[0]) >= 0x80000004u) {
        char brand[49] = {};
        for (int i = 0; i < 3; ++i) {
          __cpuid(reinterpret_cast<int*>(brand + 16 * i), static_cast<int>(0x80000002u) + i);
        }
        const char* model = brand;
        while (*model == ' ') {
          ++model;
        }
        ReportLine(sink, "CPU model : %s", model);
      }
      __cpuid(regs, 1);
      const unsigned ecx1 = static_cast<unsigned>(regs[2]);
      const unsigned edx1 = static_cast<unsigned>(regs[3]);
      __cpuidex(regs, 7, 0);
      const unsigned ebx7 = static_cast<unsigned>(regs[1]);
      ReportLine(
        sink,
        "CPU flags :%s%s%s%s%s%s%s%s%s%s",
        (edx1 >> 26) & 1u ? " sse2" : "",
        (ecx1 >> 0) & 1u ? " sse3" : "",
        (ecx1 >> 9) & 1u ? " ssse3" : "",
        (ecx1 >> 19) & 1u ? " sse4.1" : "",
        (ecx1 >> 20) & 1u ? " sse4.2" : "",
        (ecx1 >> 28) & 1u ? " avx" : "",
        (ecx1 >> 12) & 1u ? " fma" : "",
        (ebx7 >> 5) & 1u ? " avx2" : "",
        (ebx7 >> 16) & 1u ? " avx512f" : "",
        (ecx1 >> 29) & 1u ? " f16c" : ""
      );

      MEMORYSTATUSEX mem{};
      mem.dwLength = sizeof(mem);
      if (::GlobalMemoryStatusEx(&mem) != FALSE) {
        ReportLine(
          sink,
          "RAM       : %llu MB total / %llu MB available",
          mem.ullTotalPhys / (1024ULL * 1024ULL),
          mem.ullAvailPhys / (1024ULL * 1024ULL)
        );
      }
    }

    // ------------------------------------------------------------------
    // Exception + registers
    // ------------------------------------------------------------------

    const char* ExceptionName(
      const DWORD code
    )
    {
      switch (code) {
      case EXCEPTION_ACCESS_VIOLATION:
        return "EXCEPTION_ACCESS_VIOLATION";
      case EXCEPTION_DATATYPE_MISALIGNMENT:
        return "EXCEPTION_DATATYPE_MISALIGNMENT";
      case EXCEPTION_BREAKPOINT:
        return "EXCEPTION_BREAKPOINT";
      case EXCEPTION_SINGLE_STEP:
        return "EXCEPTION_SINGLE_STEP";
      case EXCEPTION_IN_PAGE_ERROR:
        return "EXCEPTION_IN_PAGE_ERROR";
      case EXCEPTION_ILLEGAL_INSTRUCTION:
        return "EXCEPTION_ILLEGAL_INSTRUCTION";
      case EXCEPTION_NONCONTINUABLE_EXCEPTION:
        return "EXCEPTION_NONCONTINUABLE_EXCEPTION";
      case EXCEPTION_INVALID_DISPOSITION:
        return "EXCEPTION_INVALID_DISPOSITION";
      case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
        return "EXCEPTION_ARRAY_BOUNDS_EXCEEDED";
      case EXCEPTION_FLT_DENORMAL_OPERAND:
        return "EXCEPTION_FLT_DENORMAL_OPERAND";
      case EXCEPTION_FLT_DIVIDE_BY_ZERO:
        return "EXCEPTION_FLT_DIVIDE_BY_ZERO";
      case EXCEPTION_FLT_INEXACT_RESULT:
        return "EXCEPTION_FLT_INEXACT_RESULT";
      case EXCEPTION_FLT_INVALID_OPERATION:
        return "EXCEPTION_FLT_INVALID_OPERATION";
      case EXCEPTION_FLT_OVERFLOW:
        return "EXCEPTION_FLT_OVERFLOW";
      case EXCEPTION_FLT_STACK_CHECK:
        return "EXCEPTION_FLT_STACK_CHECK";
      case EXCEPTION_FLT_UNDERFLOW:
        return "EXCEPTION_FLT_UNDERFLOW";
      case EXCEPTION_INT_DIVIDE_BY_ZERO:
        return "EXCEPTION_INT_DIVIDE_BY_ZERO";
      case EXCEPTION_INT_OVERFLOW:
        return "EXCEPTION_INT_OVERFLOW";
      case EXCEPTION_PRIV_INSTRUCTION:
        return "EXCEPTION_PRIV_INSTRUCTION";
      case EXCEPTION_STACK_OVERFLOW:
        return "EXCEPTION_STACK_OVERFLOW";
      default:
        return "Unknown";
      }
    }

    void WriteExceptionSection(
      std::FILE* const sink,
      const CrashReportContext& context
    )
    {
      ReportLine(sink, "");
      ReportLine(sink, "--- Exception ---");
      if (context.reason != nullptr) {
        ReportLine(sink, "Reason    : %s", context.reason);
      }
      if (context.exceptionInfo == nullptr || context.exceptionInfo->ExceptionRecord == nullptr) {
        ReportLine(sink, "No SEH record (engine Die path, CRT fatal or abort).");
        return;
      }

      const EXCEPTION_RECORD& record = *context.exceptionInfo->ExceptionRecord;
      const auto faultAddress = reinterpret_cast<std::uintptr_t>(record.ExceptionAddress);
      ReportLine(sink, "Code      : 0x%08lX %s", record.ExceptionCode, ExceptionName(record.ExceptionCode));
      ReportLine(sink, "Address   : 0x%016llX", static_cast<unsigned long long>(faultAddress));

      HMODULE module = nullptr;
      if (
        ::GetModuleHandleExA(
          GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
          static_cast<LPCSTR>(record.ExceptionAddress),
          &module
        ) != FALSE &&
        module != nullptr
      ) {
        char modulePath[MAX_PATH * 2] = {};
        if (::GetModuleFileNameA(module, modulePath, static_cast<DWORD>(sizeof(modulePath))) != 0u) {
          const auto base = reinterpret_cast<std::uintptr_t>(module);
          ReportLine(
            sink,
            "Module    : %s + 0x%llX (base 0x%016llX)",
            modulePath,
            static_cast<unsigned long long>(faultAddress - base),
            static_cast<unsigned long long>(base)
          );
        }
      }

      if (record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record.NumberParameters >= 2) {
        static const char* const kAccessKinds[] = {"read", "write", "execute"};
        const ULONG_PTR kind = record.ExceptionInformation[0];
        ReportLine(
          sink,
          "AV target : 0x%016llX (%s)",
          static_cast<unsigned long long>(record.ExceptionInformation[1]),
          (kind < 3) ? kAccessKinds[kind] : "unknown mode"
        );
      }
    }

    void WriteRegistersSection(
      std::FILE* const sink,
      const CrashReportContext& context
    )
    {
      ReportLine(sink, "");
      ReportLine(sink, "--- Registers (faulting thread) ---");
      if (context.exceptionInfo == nullptr || context.exceptionInfo->ContextRecord == nullptr) {
        ReportLine(sink, "unavailable (no context record)");
        return;
      }
#if SCFA_ARCH_X86
      const CONTEXT* const c = context.exceptionInfo->ContextRecord;
      ReportLine(sink, "EAX=%08lX EBX=%08lX ECX=%08lX EDX=%08lX", c->Eax, c->Ebx, c->Ecx, c->Edx);
      ReportLine(sink, "ESI=%08lX EDI=%08lX EBP=%08lX ESP=%08lX", c->Esi, c->Edi, c->Ebp, c->Esp);
      ReportLine(sink, "EIP=%08lX EFLAGS=%08lX", c->Eip, c->EFlags);
#elif SCFA_ARCH_X64
      const CONTEXT* const c = context.exceptionInfo->ContextRecord;
      ReportLine(sink, "RAX=%016llX RBX=%016llX RCX=%016llX RDX=%016llX", c->Rax, c->Rbx, c->Rcx, c->Rdx);
      ReportLine(sink, "RSI=%016llX RDI=%016llX RBP=%016llX RSP=%016llX", c->Rsi, c->Rdi, c->Rbp, c->Rsp);
      ReportLine(sink, "R8 =%016llX R9 =%016llX R10=%016llX R11=%016llX", c->R8, c->R9, c->R10, c->R11);
      ReportLine(sink, "R12=%016llX R13=%016llX R14=%016llX R15=%016llX", c->R12, c->R13, c->R14, c->R15);
      ReportLine(sink, "RIP=%016llX EFLAGS=%08lX", c->Rip, c->EFlags);
#else
      ReportLine(sink, "unsupported architecture");
#endif
    }

    // ------------------------------------------------------------------
    // Symbolised stacks for every thread
    // ------------------------------------------------------------------

    /**
     * The stack of the other thread that is being walked, from its stack pointer up (one at a time, as the reports).
     * shortcut: a deeper stack loses its outer frames in the report, a larger buffer when a report is cut short.
     */
    unsigned char sStackCopy[256 * 1024];
    std::uintptr_t sStackBegin = 0; // its stack pointer
    std::uintptr_t sStackEnd = 0;   // the end of the used stack
    std::size_t sStackCopied = 0;

    /**
     * Called while the thread is suspended: nothing here may allocate, log or use dbghelp.
     */
    void CopyStack(
      const CONTEXT& context
    )
    {
#if SCFA_ARCH_X86
      sStackBegin = context.Esp;
#else
      sStackBegin = context.Rsp;
#endif
      sStackEnd = sStackBegin;
      sStackCopied = 0;
      MEMORY_BASIC_INFORMATION region{};
      if (::VirtualQuery(reinterpret_cast<const void*>(sStackBegin), &region, sizeof(region)) == 0) {
        return;
      }
      sStackEnd = reinterpret_cast<std::uintptr_t>(region.BaseAddress) + region.RegionSize;
      const std::size_t used = sStackEnd - sStackBegin;
      SIZE_T copied = 0;
      (void)::ReadProcessMemory(
        ::GetCurrentProcess(),
        reinterpret_cast<const void*>(sStackBegin),
        sStackCopy,
        used < sizeof(sStackCopy) ? used : sizeof(sStackCopy),
        &copied
      );
      sStackCopied = copied;
    }

    /**
     * StackWalk64's reads: the stack from the copy (the thread runs again), everything else from the process.
     */
    BOOL CALLBACK ReadStackCopy(
      const HANDLE process,
      const DWORD64 address,
      void* const buffer,
      const DWORD bytes,
      DWORD* const read
    )
    {
      // x86: dbghelp may sign-extend an address above 2 GB.
      const auto at = static_cast<std::uintptr_t>(address);
      if (at >= sStackBegin && at < sStackEnd) {
        const std::size_t offset = at - sStackBegin;
        if (offset + bytes > sStackCopied) {
          *read = 0;
          return FALSE;
        }
        std::memcpy(buffer, sStackCopy + offset, bytes);
        *read = bytes;
        return TRUE;
      }
      SIZE_T done = 0;
      const BOOL ok = ::ReadProcessMemory(process, reinterpret_cast<const void*>(at), buffer, bytes, &done);
      *read = static_cast<DWORD>(done);
      return ok;
    }

    /**
     * How a stack is read and its addresses are named. WithoutLoader takes neither dbghelp's symbols, for
     * which there may be no memory, nor the loader lock, which a frozen thread may hold for good:
     * "module+0x<offset>", for the build's symbols.
     */
    enum class StackNames : std::uint8_t
    {
      Symbols,
      WithoutLoader,
    };

    DWORD64 CALLBACK MappedBase(
      const HANDLE,
      const DWORD64 address
    )
    {
      MEMORY_BASIC_INFORMATION region{};
      const auto* const at = reinterpret_cast<const void*>(static_cast<std::uintptr_t>(address));
      if (::VirtualQuery(at, &region, sizeof(region)) == 0 || region.Type != MEM_IMAGE) {
        return 0;
      }
      return reinterpret_cast<std::uintptr_t>(region.AllocationBase);
    }

    void* CALLBACK MappedFunctionEntry(
      const HANDLE,
      [[maybe_unused]] const DWORD64 address
    )
    {
#if SCFA_ARCH_X64
      DWORD64 imageBase = 0;
      return ::RtlLookupFunctionEntry(address, &imageBase, nullptr);
#else
      return nullptr;
#endif
    }

    void DescribeWithoutLoader(
      const std::uintptr_t address,
      char* const out,
      const std::size_t bytes
    )
    {
      const auto base = static_cast<std::uintptr_t>(MappedBase(nullptr, address));
      char path[MAX_PATH] = {};
      if (
        base == 0 ||
        ::K32GetMappedFileNameA(::GetCurrentProcess(), reinterpret_cast<void*>(base), path, sizeof(path)) == 0u
      ) {
        (void)::strcpy_s(path, "?");
      }
      const char* const slash = std::strrchr(path, '\\');
      (void)::_snprintf_s(
        out,
        bytes,
        _TRUNCATE,
        "%08llX %s+0x%llX",
        static_cast<unsigned long long>(address),
        slash != nullptr ? slash + 1 : path,
        static_cast<unsigned long long>(base != 0 ? address - base : 0)
      );
    }

    std::uint32_t CaptureThreadFrames(
      HANDLE thread,
      CONTEXT& context,
      std::uintptr_t* frames,
      const PREAD_PROCESS_MEMORY_ROUTINE64 readMemory,
      const StackNames names
    )
    {
      std::uint32_t count = 0;
      STACKFRAME64 frame{};
#if SCFA_ARCH_X86
      const DWORD machine = IMAGE_FILE_MACHINE_I386;
      frame.AddrPC.Offset = context.Eip;
      frame.AddrStack.Offset = context.Esp;
      frame.AddrFrame.Offset = context.Ebp;
#elif SCFA_ARCH_X64
      const DWORD machine = IMAGE_FILE_MACHINE_AMD64;
      frame.AddrPC.Offset = context.Rip;
      frame.AddrStack.Offset = context.Rsp;
      frame.AddrFrame.Offset = context.Rbp;
#else
      const DWORD machine = 0;
      (void)frame;
      (void)context;
#endif
      frame.AddrPC.Mode = AddrModeFlat;
      frame.AddrStack.Mode = AddrModeFlat;
      frame.AddrFrame.Mode = AddrModeFlat;

      while (count < kMaxFramesPerThread && machine != 0) {
        if (
          ::StackWalk64(
            machine,
            ::GetCurrentProcess(),
            thread,
            &frame,
            &context,
            readMemory,
            names == StackNames::Symbols ? &::SymFunctionTableAccess64 : &MappedFunctionEntry,
            names == StackNames::Symbols ? &::SymGetModuleBase64 : &MappedBase,
            nullptr
          ) == FALSE
        ) {
          break;
        }
        if (frame.AddrPC.Offset == 0) {
          break;
        }
        frames[count] = static_cast<std::uintptr_t>(frame.AddrPC.Offset) - ((count != 0u) ? 1u : 0u);
        ++count;
      }
      return count;
    }

    void WriteThreadStackLines(
      std::FILE* const sink,
      const char* const tag,
      const std::uint32_t threadId,
      const std::uintptr_t* frames,
      const std::uint32_t frameCount,
      const StackNames names
    )
    {
      ReportLine(sink, "[%s] tid=%u frames=%u", tag, threadId, frameCount);
      for (std::uint32_t i = 0; i < frameCount; ++i) {
        char described[420] = {};
        if (names == StackNames::Symbols) {
          DiagDescribeAddress(reinterpret_cast<void*>(frames[i]), described, sizeof(described));
        } else {
          DescribeWithoutLoader(frames[i], described, sizeof(described));
        }
        ReportLine(sink, "[%s]   #%02u %s", tag, i, described);
      }
    }

    void WriteFaultingThreadStack(
      std::FILE* const sink,
      const CrashReportContext& context,
      const StackNames names
    )
    {
      ReportLine(sink, "");
      ReportLine(sink, "--- Threads ---");
      if (context.exceptionInfo != nullptr && context.exceptionInfo->ContextRecord != nullptr) {
        // Walk the faulting thread first, seeded from the exception context:
        // its frames are the ones that name the bug. No suspension needed -
        // this IS the faulting thread.
        CONTEXT contextCopy = *context.exceptionInfo->ContextRecord;
        std::uintptr_t frames[kMaxFramesPerThread] = {};
        const std::uint32_t frameCount = CaptureThreadFrames(::GetCurrentThread(), contextCopy, frames, nullptr, names);
        WriteThreadStackLines(sink, "fault", ::GetCurrentThreadId(), frames, frameCount, names);
      } else {
        ReportLine(sink, "[fault] no SEH context; see scfa_diag.log [STACK] records");
      }
    }

    /**
     * The stack of a thread that is not the calling one, with the processor time it has used on request.
     */
    void WriteOtherThread(
      std::FILE* const sink,
      const char* const tag,
      const DWORD threadId,
      const bool cpuTime,
      const StackNames names
    )
    {
      const HANDLE thread =
        ::OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, threadId);
      if (thread == nullptr) {
        return;
      }
      // Until ResumeThread, only system calls: the stopped thread may hold the heap lock, the loader lock or ntdll's
      // function table lock, and whatever then takes it (dbghelp, any allocation) waits for ever.
      if (::SuspendThread(thread) == static_cast<DWORD>(-1)) {
        (void)::CloseHandle(thread);
        return;
      }

      CONTEXT context{};
      context.ContextFlags = CONTEXT_FULL;
      const bool stopped = ::GetThreadContext(thread, &context) != FALSE;
      if (stopped) {
        CopyStack(context);
      }
      (void)::ResumeThread(thread);
      FILETIME created{};
      FILETIME ended{};
      FILETIME kernel{};
      FILETIME user{};
      const bool timed = cpuTime && ::GetThreadTimes(thread, &created, &ended, &kernel, &user) != FALSE;
      std::uintptr_t frames[kMaxFramesPerThread];
      const std::uint32_t frameCount =
        stopped ? CaptureThreadFrames(thread, context, frames, &ReadStackCopy, names) : 0;
      (void)::CloseHandle(thread);

      if (timed) {
        const auto seconds = [](const FILETIME& time) {
          return static_cast<double>((static_cast<std::uint64_t>(time.dwHighDateTime) << 32U) | time.dwLowDateTime) *
            1e-7;
        };
        ReportLine(sink, "[%s] tid=%lu processor time %.3f s", tag, threadId, seconds(kernel) + seconds(user));
      }
      WriteThreadStackLines(sink, tag, threadId, frames, frameCount, names);
    }

    /**
     * Every thread but the calling one and `exceptTid`.
     */
    void WriteOtherThreads(
      std::FILE* const sink,
      const DWORD exceptTid,
      const bool cpuTime,
      const StackNames names
    )
    {
      const HANDLE snapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
      if (snapshot == INVALID_HANDLE_VALUE) {
        ReportLine(sink, "snapshot failed: %lu", ::GetLastError());
        return;
      }

      THREADENTRY32 entry{};
      entry.dwSize = sizeof(entry);
      if (::Thread32First(snapshot, &entry) == FALSE) {
        ReportLine(sink, "thread enumeration failed: %lu", ::GetLastError());
        (void)::CloseHandle(snapshot);
        return;
      }

      const DWORD pid = ::GetCurrentProcessId();
      const DWORD currentTid = ::GetCurrentThreadId();
      do {
        if (entry.th32OwnerProcessID != pid) {
          continue;
        }
        if (entry.th32ThreadID == currentTid || entry.th32ThreadID == exceptTid) {
          continue;
        }
        WriteOtherThread(sink, "thread", entry.th32ThreadID, cpuTime, names);
      } while (::Thread32Next(snapshot, &entry) != FALSE);

      (void)::CloseHandle(snapshot);
    }

    void WriteThreadsSection(
      std::FILE* const sink,
      const CrashReportContext& context
    )
    {
      const StackNames names = DiagSymbolsReady() ? StackNames::Symbols : StackNames::WithoutLoader;
      WriteFaultingThreadStack(sink, context, names);
      WriteOtherThreads(sink, 0, false, names);
    }

    // ------------------------------------------------------------------
    // Module list
    // ------------------------------------------------------------------

    void WriteModulesSection(
      std::FILE* const sink
    )
    {
      ReportLine(sink, "");
      ReportLine(sink, "--- Modules ---");
      // A snapshot asks the system for memory, and without any it ended the program here, the report unfinished. These
      // calls only read the loader's list.
      const HANDLE process = ::GetCurrentProcess();
      std::array<HMODULE, 512> modules{};
      DWORD bytes = 0;
      if (::K32EnumProcessModules(process, modules.data(), sizeof(modules), &bytes) == FALSE) {
        ReportLine(sink, "module enumeration failed: %lu", ::GetLastError());
        return;
      }
      const std::size_t count = bytes / sizeof(HMODULE);
      for (const HMODULE module : std::span(modules).first(std::min(count, modules.size()))) {
        MODULEINFO info{};
        std::array<wchar_t, MAX_PATH> name{};
        (void)::K32GetModuleInformation(process, module, &info, sizeof(info));
        (void)::K32GetModuleBaseNameW(process, module, name.data(), static_cast<DWORD>(name.size()));
        ReportLine(
          sink,
          "%016llX %8lu %ls",
          static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(module)),
          info.SizeOfImage,
          name.data()
        );
      }
      if (count > modules.size()) {
        ReportLine(sink, "and %zu more", count - modules.size());
      }
    }

    /**
     * A part of the report that asks for memory. When that is what the program ends for, the rest is written without.
     */
    template <class Part>
    void WriteIfThereIsMemory(
      std::FILE* const sink,
      Part&& part
    )
    {
      try {
        part();
      } catch (const std::bad_alloc&) {
        ReportLine(sink, "(the rest of this part is left out: there is no memory for it)");
      }
    }

    /**
     * Recent log tail: one line per history entry, flushed as we go. The scfa log ring is the engine's own; reading it
     * needs no lock on the crash path (the process is dying; a torn line is acceptable).
     */
    void WriteRecentLogTail(
      std::FILE* const sink
    )
    {
      // scfa::GetRecentLogLines returns one UTF-8 blob; split it into lines so
      // each gets its own flush (the blob can be a few hundred KB).
      const fa::string recent = scfa::GetRecentLogLines();
      const char* text = recent.c_str();
      std::size_t lineStart = 0;
      for (std::size_t i = 0;; ++i) {
        const char ch = text[i];
        if (ch != '\n' && ch != '\0') {
          continue;
        }
        const std::size_t lineLength = i - lineStart;
        if (lineLength != 0 && lineLength < 4096) {
          ReportLine(sink, "%.*s", static_cast<int>(lineLength), text + lineStart);
        }
        if (ch == '\0') {
          break;
        }
        lineStart = i + 1;
      }
    }

  } // namespace

  namespace
  {

    /**
     * Stable copy of the newest report, so "open the crash log" always names
     * one file no matter how many crashes accumulated.
     */
    void MirrorReportToLatest()
    {
      (void)::CopyFileA(CrashReportPath(), CrashLatestReportPath(), FALSE);
    }

    /**
     * Keep the newest kKeepReports timestamped reports (and their .dmp siblings); delete older ones so a long-lived
     * install does not accumulate crash files. Names sort lexicographically by timestamp.
     */
    void PruneOldReports(
      const char* const reportNames
    )
    {
      constexpr int kKeepReports = 5;

      char exeDir[MAX_PATH * 2] = {};
      ResolveExeDir(exeDir, sizeof(exeDir));
      char pattern[MAX_PATH * 2] = {};
      (void)::sprintf_s(pattern, sizeof(pattern), "%s%s", exeDir, reportNames);

      // Fixed buffers: a pathological directory listing beyond this is cut.
      const char* names[64] = {};
      int count = 0;

      WIN32_FIND_DATAA found{};
      HANDLE finder = ::FindFirstFileA(pattern, &found);
      if (finder == INVALID_HANDLE_VALUE) {
        return;
      }
      do {
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 && count < 64) {
          names[count] = _strdup(found.cFileName);
          if (names[count] != nullptr) {
            ++count;
          }
        }
      } while (::FindNextFileA(finder, &found) != FALSE);
      (void)::FindClose(finder);

      if (count <= kKeepReports) {
        for (int i = 0; i < count; ++i) {
          (void)std::free(const_cast<char*>(names[i]));
        }
        return;
      }

      // Oldest first (timestamp names sort correctly).
      for (int i = 1; i < count; ++i) {
        const char* const key = names[i];
        int j = i - 1;
        while (j >= 0 && std::strcmp(names[j], key) > 0) {
          names[j + 1] = names[j];
          --j;
        }
        names[j + 1] = key;
      }

      for (int i = 0; i < count - kKeepReports; ++i) {
        char fullText[MAX_PATH * 2] = {};
        (void)::sprintf_s(fullText, sizeof(fullText), "%s%s", exeDir, names[i]);
        (void)::DeleteFileA(fullText);
        // And the matching dump, if any.
        const std::size_t nameLength = std::strlen(fullText);
        if (nameLength > 4 && std::strcmp(fullText + nameLength - 4, ".txt") == 0) {
          (void)::strcpy_s(fullText + nameLength - 4, 5, ".dmp");
          (void)::DeleteFileA(fullText);
        }
        (void)std::free(const_cast<char*>(names[i]));
      }
      for (int i = count - kKeepReports; i < count; ++i) {
        (void)std::free(const_cast<char*>(names[i]));
      }
    }

  } // namespace

  void AddCrashSection(
    const char* const name,
    const CrashSectionWriter writer,
    const int priority
  )
  {
    SectionRegistry& registry = SectionRegistryInstance();
    if (name == nullptr || writer == nullptr || registry.count >= kMaxSections) {
      return;
    }
    registry.names[registry.count] = name;
    registry.writers[registry.count] = writer;
    registry.priorities[registry.count] = priority;
    ++registry.count;
  }

  void WriteEnvironmentReport(
    std::FILE* const sink
  )
  {
    WriteBuildSection(sink);
    WriteProcessSection(sink);
    WriteSystemSection(sink);
  }

  void WriteModuleList(
    std::FILE* const sink
  )
  {
    WriteModulesSection(sink);
  }

  namespace
  {
    /**
     * Holds what else uses DbgHelp (gCrashReportHook) while a report names functions; after a fatal one, for good.
     */
    class SymbolsAlone
    {
    public:
      SymbolsAlone(
        const bool holds,
        const bool gameGoesOn
      )
        : mHook(holds ? gCrashReportHook.load() : nullptr)
        , mGameGoesOn(gameGoesOn)
      {
        if (mHook != nullptr) {
          mHook(true);
        }
      }

      ~SymbolsAlone()
      {
        if (mHook != nullptr && mGameGoesOn) {
          mHook(false);
        }
      }

      SymbolsAlone(const SymbolsAlone&) = delete;
      SymbolsAlone& operator=(const SymbolsAlone&) = delete;

    private:
      const CrashReportHook mHook;
      const bool mGameGoesOn;
    };
  } // namespace

  bool WriteCrashReport(
    const CrashReportContext& context
  )
  {
    if (::InterlockedCompareExchange(&sReportState, kReportWriting, kReportIdle) != kReportIdle) {
      if (tWritingReport) {
        return false; // a nested fault inside the writer
      }
      // Another thread writes a report: wait for it (up to 5 s), as the caller
      // may end the process. After an assertion's this one follows, after a
      // fatal one none.
      for (int waited = 0; waited < 500 && sReportState == kReportWriting; ++waited) {
        ::Sleep(10);
      }
      if (::InterlockedCompareExchange(&sReportState, kReportWriting, kReportIdle) != kReportIdle) {
        return false;
      }
    }
    // Taken only once this call owns the writer, so a refused report takes
    // nothing.
    const bool assertion = scfa::TakeAssertFailureReport();
    if (!assertion) {
      (void)scfa::BeginTheEnd(); // also of a crash that no other way announced
    }
    tWritingReport = true;
    struct StateOnExit
    {
      LONG next;
      ~StateOnExit()
      {
        tWritingReport = false;
        (void)::InterlockedExchange(&sReportState, next);
      }
    } const stateOnExit{assertion ? kReportIdle : kReportFatalWritten};
    const SymbolsAlone alone(true, assertion);
    const scfa::WithRefusalRule throwing{scfa::RefusalRule()}; // the report goes on without a part, whatever it ends
    const char* const reportPath = gReportNames
                                     .Name([assertion](ReportNames<kPathBytes>::Names& names) {
      WriteReportNames(names, assertion);
    }).report;

    std::FILE* sink = std::fopen(reportPath, "w");
    if (sink == nullptr) {
      return false;
    }

    CrashSectionInfo sectionInfo{};
    if (context.exceptionInfo != nullptr && context.exceptionInfo->ExceptionRecord != nullptr) {
      sectionInfo.faultAddress = context.exceptionInfo->ExceptionRecord->ExceptionAddress;
      if (
        context.exceptionInfo->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION &&
        context.exceptionInfo->ExceptionRecord->NumberParameters >= 2
      ) {
        sectionInfo.accessTarget =
          reinterpret_cast<const void*>(context.exceptionInfo->ExceptionRecord->ExceptionInformation[1]);
      }
    }

    const SectionRegistry& registry = SectionRegistryInstance();
    // Index order sorted by priority (stable for the handful of entries);
    // computed on the stack here, never on the registration path.
    std::size_t order[kMaxSections] = {};
    for (std::size_t i = 0; i < registry.count; ++i) {
      order[i] = i;
    }
    for (std::size_t i = 1; i < registry.count; ++i) {
      const std::size_t key = order[i];
      std::size_t j = i;
      while (j > 0 && registry.priorities[order[j - 1]] > registry.priorities[key]) {
        order[j] = order[j - 1];
        --j;
      }
      order[j] = key;
    }
    const auto runGroup = [&](const bool beforeThreads) {
      for (std::size_t i = 0; i < registry.count; ++i) {
        const std::size_t s = order[i];
        const bool early = registry.priorities[s] < kAfterModulesPriority;
        if (early != beforeThreads) {
          continue;
        }
        ReportLine(sink, "");
        ReportLine(sink, "--- %s ---", registry.names[s]);
        WriteIfThereIsMemory(sink, [&] {
          registry.writers[s](sink, sectionInfo);
        });
        (void)std::fflush(sink);
      }
    };

    ReportLine(sink, "=== FAF crash report ===");
    WriteBuildSection(sink);
    WriteProcessSection(sink);
    WriteSystemSection(sink);
    WriteExceptionSection(sink, context);
    WriteRegistersSection(sink, context);

    // Game-context sections (map/beat/desync) belong before the wall of
    // thread stacks - a report reader wants them at first glance.
    runGroup(true);

    WriteThreadsSection(sink, context);
    WriteModulesSection(sink);

    runGroup(false);

    ReportLine(sink, "");
    ReportLine(sink, "--- Log (recent) ---");
    WriteIfThereIsMemory(sink, [sink] {
      WriteRecentLogTail(sink);
    });

    (void)std::fclose(sink);

    MirrorReportToLatest();
    PruneOldReports("scfa_crash_*.txt");
    return true;
  }

  namespace
  {
    /**
     * Holds the writer, whose buffers are static, for one part of a freeze report. A crash meanwhile waits for it.
     */
    class FreezeReportPart
    {
    public:
      FreezeReportPart(
        const char* const path,
        const char* const mode
      )
        : mOwned(::InterlockedCompareExchange(&sReportState, kReportWriting, kReportIdle) == kReportIdle)
      {
        if (mOwned) {
          tWritingReport = true;
          mSink = std::fopen(path, mode);
        }
      }

      ~FreezeReportPart()
      {
        if (mSink != nullptr) {
          (void)std::fclose(mSink);
        }
        if (mOwned) {
          tWritingReport = false;
          (void)::InterlockedExchange(&sReportState, kReportIdle);
        }
      }

      FreezeReportPart(const FreezeReportPart&) = delete;
      FreezeReportPart& operator=(const FreezeReportPart&) = delete;

      [[nodiscard]] std::FILE* Sink() const noexcept
      {
        return mSink;
      }

    private:
      const bool mOwned;
      std::FILE* mSink = nullptr;
    };
  } // namespace

  bool BeginFreezeReport(
    char* const path,
    const std::size_t bytes,
    const int silentSeconds
  )
  {
    char exeDir[MAX_PATH * 2] = {};
    ResolveExeDir(exeDir, sizeof(exeDir));
    SYSTEMTIME now{};
    ::GetLocalTime(&now);
    (void)::_snprintf_s(
      path,
      bytes,
      _TRUNCATE,
      "%sscfa_freeze_%04u%02u%02u_%02u%02u%02u.txt",
      exeDir,
      now.wYear,
      now.wMonth,
      now.wDay,
      now.wHour,
      now.wMinute,
      now.wSecond
    );
    const FreezeReportPart part(path, "w");
    if (part.Sink() == nullptr) {
      return false;
    }
    ReportLine(part.Sink(), "=== FAF freeze report ===");
    ReportLine(part.Sink(), "The game's window has not responded for %d s. The game was not ended.", silentSeconds);
    WriteEnvironmentReport(part.Sink());
    PruneOldReports("scfa_freeze_*.txt");
    return true;
  }

  void AddFreezeStacks(
    const char* const path,
    const unsigned long windowThread,
    const FreezeLook look
  )
  {
    const FreezeReportPart part(path, "a");
    if (part.Sink() == nullptr) {
      return;
    }
    ReportLine(part.Sink(), "");
    const bool first = look == FreezeLook::First;
    ReportLine(part.Sink(), "--- Threads, %s ---", first ? "first look, without function names" : "2 s later");
    const SymbolsAlone alone(!first, true);
    const StackNames names = first || !DiagSymbolsReady() ? StackNames::WithoutLoader : StackNames::Symbols;
    WriteOtherThread(part.Sink(), "window", windowThread, true, names);
    WriteOtherThreads(part.Sink(), windowThread, true, names);
  }

  void AddFreezeModules(
    const char* const path
  )
  {
    const FreezeReportPart part(path, "a");
    if (part.Sink() != nullptr) {
      WriteModulesSection(part.Sink());
    }
  }

  void EndFreezeReport(
    const char* const path,
    const int silentSeconds
  )
  {
    if (path[0] == '\0') {
      return;
    }
    const FreezeReportPart part(path, "a");
    if (part.Sink() != nullptr) {
      ReportLine(part.Sink(), "");
      ReportLine(part.Sink(), "The window responded again after about %d s.", silentSeconds);
    }
  }

  void HandleFatalPath(
    const CrashReportContext& context
  )
  {
    (void)scfa::BeginTheEnd();
    scfa::FlushBackgroundLog(); // Added in our engine implementation (log_Background): the log's last lines into its
                                // file
    const bool wroteReport = WriteCrashReport(context);
    if (!wroteReport) {
      return; // nested fault while a report is already being written
    }
    (void)WriteCrashMinidump(context.exceptionInfo);
    // The dialog is the client's (CrashReportDialog.cpp); without the client, none.
    if (sCrashReportDialog != nullptr) {
      sCrashReportDialog(CrashLatestReportPath());
    }
  }

  CrashReportDialogHook sCrashReportDialog = nullptr;

  bool WriteCrashMinidump(
    _EXCEPTION_POINTERS* const exceptionInfo
  )
  {
    // SCFA_MINIDUMP=0 disables; anything else (including unset) leaves the
    // dump on. Default-on per operator decision.
    char overrideValue[8]{};
    const DWORD overrideLen = ::GetEnvironmentVariableA(SCFA_ENV("MINIDUMP"), overrideValue, sizeof(overrideValue));
    if (overrideLen != 0u && overrideLen < sizeof(overrideValue) && std::strcmp(overrideValue, "0") == 0) {
      return false;
    }

    HANDLE file =
      ::CreateFileA(CrashDumpPath(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
      return false;
    }

    MINIDUMP_EXCEPTION_INFORMATION dumpInfo{};
    dumpInfo.ThreadId = ::GetCurrentThreadId();
    dumpInfo.ExceptionPointers = exceptionInfo;
    dumpInfo.ClientPointers = FALSE;

    BOOL written = FALSE;
    if (exceptionInfo != nullptr) {
      written = ::MiniDumpWriteDump(
        ::GetCurrentProcess(), ::GetCurrentProcessId(), file, MiniDumpNormal, &dumpInfo, nullptr, nullptr
      );
    } else {
      // Non-SEH fatal path: capture this thread's context so the dump still
      // names the reporting frame.
      CONTEXT context{};
      ::RtlCaptureContext(&context);
      EXCEPTION_RECORD record{};
      record.ExceptionCode = 0xE0000001; // synthetic: engine fatal
#if SCFA_ARCH_X86
      record.ExceptionAddress = reinterpret_cast<PVOID>(context.Eip);
#elif SCFA_ARCH_X64
      record.ExceptionAddress = reinterpret_cast<PVOID>(context.Rip);
#else
      record.ExceptionAddress = nullptr;
#endif
      EXCEPTION_POINTERS pointers{};
      pointers.ExceptionRecord = &record;
      pointers.ContextRecord = &context;
      dumpInfo.ExceptionPointers = &pointers;
      written = ::MiniDumpWriteDump(
        ::GetCurrentProcess(), ::GetCurrentProcessId(), file, MiniDumpNormal, &dumpInfo, nullptr, nullptr
      );
    }

    (void)::CloseHandle(file);
    if (written != FALSE) {
      char latestDump[MAX_PATH * 2] = {};
      const std::size_t length = std::strlen(CrashLatestReportPath());
      (void)::strcpy_s(latestDump, sizeof(latestDump), CrashLatestReportPath());
      if (length > 4) {
        (void)::strcpy_s(latestDump + length - 4, 5, ".dmp");
        (void)::CopyFileA(CrashDumpPath(), latestDump, FALSE);
      }
    }
    return written != FALSE;
  }

  void NoteSimLuaError(
    const char* const message
  )
  {
    struct SDumpOnErrorConfig
    {
      int budget = 0;         // SCFA_DUMP_ON_SIM_LUA_ERROR: dumps left to write
      char ignore[1024] = {}; // SCFA_DUMP_ON_SIM_LUA_ERROR_IGNORE: ';'-separated substrings
    };
    static SDumpOnErrorConfig sConfig = [] {
      SDumpOnErrorConfig config{};
      char value[16] = {};
      const DWORD length = ::GetEnvironmentVariableA(SCFA_ENV("DUMP_ON_SIM_LUA_ERROR"), value, sizeof(value));
      if (length != 0u && length < sizeof(value)) {
        config.budget = std::atoi(value);
      }
      const DWORD ignoreLength =
        ::GetEnvironmentVariableA(SCFA_ENV("DUMP_ON_SIM_LUA_ERROR_IGNORE"), config.ignore, sizeof(config.ignore));
      if (ignoreLength >= sizeof(config.ignore)) {
        config.ignore[0] = '\0';
      }
      return config;
    }();
    static int sWritten = 0;

    if (sConfig.budget <= sWritten || message == nullptr) {
      return;
    }
    for (const char* entry = sConfig.ignore; *entry != '\0';) {
      const char* const separator = std::strchr(entry, ';');
      const std::size_t length =
        separator != nullptr ? static_cast<std::size_t>(separator - entry) : std::strlen(entry);
      if (length != 0u) {
        char needle[256] = {};
        (void)::strncpy_s(needle, sizeof(needle), entry, length < sizeof(needle) ? length : sizeof(needle) - 1u);
        if (std::strstr(message, needle) != nullptr) {
          return;
        }
      }
      entry += length + (separator != nullptr ? 1u : 0u);
    }
    ++sWritten;

    char exeDir[MAX_PATH * 2] = {};
    ResolveExeDir(exeDir, sizeof(exeDir));
    SYSTEMTIME now{};
    ::GetLocalTime(&now);
    char stem[MAX_PATH * 2] = {};
    (void)::sprintf_s(
      stem,
      sizeof(stem),
      "%sscfa_luaerr_%04u%02u%02u_%02u%02u%02u_%d",
      exeDir,
      now.wYear,
      now.wMonth,
      now.wDay,
      now.wHour,
      now.wMinute,
      now.wSecond,
      sWritten
    );

    char path[MAX_PATH * 2 + 8] = {};
    (void)::sprintf_s(path, sizeof(path), "%s.txt", stem);
    std::FILE* text = nullptr;
    if (::fopen_s(&text, path, "w") == 0 && text != nullptr) {
      (void)std::fputs(message, text);
      (void)std::fputc('\n', text);
      (void)std::fclose(text);
    }

    (void)::sprintf_s(path, sizeof(path), "%s.dmp", stem);
    HANDLE file = ::CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
      return;
    }
    const auto type = static_cast<MINIDUMP_TYPE>(
      MiniDumpWithFullMemory | MiniDumpWithHandleData | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules
    );
    const BOOL written =
      ::MiniDumpWriteDump(::GetCurrentProcess(), ::GetCurrentProcessId(), file, type, nullptr, nullptr, nullptr);
    (void)::CloseHandle(file);
    scfa::Warnf("SCFA_DUMP_ON_SIM_LUA_ERROR: %s %s", written != FALSE ? "wrote" : "failed to write", path);
  }
} // namespace scfa::diag