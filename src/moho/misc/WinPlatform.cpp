// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// GUARDED(platform): all of this file:
// https://github.com/Draiget/scfa-re/blob/master/docs/platforms/system/threads-and-programs.md#call-stack

// Added in our engine implementation (dedicated-server plan WPL.4, WPL.5, WPR.11): the
// Windows platform services the simulation uses - symbol-handler init, crash-report
// attachment paths, call stacks and their formatting, the last Win32 error as text, and
// the OK message box - moved unchanged out of moho/app/WinApp.cpp, which keeps the
// window-library application shell, the crash dialog and the structured exception
// filter. A POSIX build implements the same functions elsewhere.

#include "moho/app/WinApp.h"
#include "moho/misc/WideStringRange.h"
#include "platform/Platform.h"
#include <DbgHelp.h>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <print>
#include <sstream>
#include <string>
#include <vector>
#include <mutex>
#include "scfa/core/diagnostics/CrashReport.h"
#include "scfa/core/utils/Logging.h"
#include "legacy/containers/Vector.h"

/**
 * Added in our engine implementation: helpers shared with the file these
 * functions came from.
 */
using moho::AppendWideRangePreservingOverlap;
using moho::AppendWideSubstringRangeClamped;
using moho::AssignWideStringFromNullTerminatedInput;
using moho::CompareWideStringPrefixRange;
using moho::CompareWideStringWithNullTerminatedInput;

namespace
{
  struct StackWalkSeedRegisters
  {
    std::uint32_t programCounter = 0;
    std::uint32_t stackPointer = 0;
    std::uint32_t framePointer = 0;
  };
  [[maybe_unused]] void CaptureStackWalkSeedRegisters(
    StackWalkSeedRegisters* const outRegisters
  )
  {
#if SCFA_ARCH_X86
    if (outRegisters == nullptr) {
      return;
    }

    const auto returnAddressValue = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const auto returnAddressSlot = reinterpret_cast<std::uintptr_t>(_AddressOfReturnAddress());
    const auto callerFramePointerSlot = returnAddressSlot - sizeof(std::uint32_t);

    outRegisters->programCounter = static_cast<std::uint32_t>(returnAddressValue - 5u);
    outRegisters->stackPointer = static_cast<std::uint32_t>(returnAddressSlot + sizeof(std::uint32_t));
    outRegisters->framePointer = *reinterpret_cast<const std::uint32_t*>(callerFramePointerSlot);
#else
    (void)outRegisters;
#endif
  }

  std::wstring sLegacyErrorReportOutputDir{};

  constexpr wchar_t kPathSeparator = L'\\';

  /**
   * Returns the process-global error-report output directory wide string.
   */
  std::wstring* GetLegacyErrorReportOutputDirStorage() noexcept
  {
    return &sLegacyErrorReportOutputDir;
  }
  /**
   * Initializes one local wide string into empty SSO state, then assigns from
   * one zero-terminated wide source.
   */
  std::wstring* InitializeAndAssignWideStringFromNullTerminatedInput(
    std::wstring* const destination,
    const wchar_t* const source
  )
  {
    if (destination == nullptr) {
      return nullptr;
    }
    destination->clear();
    return AssignWideStringFromNullTerminatedInput(destination, source);
  }
  /**
   * Returns whether the global error-report output directory is empty.
   */
  bool IsLegacyErrorReportOutputDirEmpty() noexcept
  {
    return GetLegacyErrorReportOutputDirStorage()->empty();
  }

  /**
   * Appends one zero-terminated wide source to the destination string.
   */
  std::wstring* AppendWideStringFromNullTerminatedInputA(
    std::wstring* const destination,
    const wchar_t* const source
  )
  {
    const wchar_t* const safeSource = (source != nullptr) ? source : L"";
    return AppendWideRangePreservingOverlap(destination, safeSource, std::wcslen(safeSource));
  }
  /**
   * Assigns the global error-report output directory from one zero-terminated
   * wide source.
   */
  std::wstring* AssignErrorReportOutputDirFromNullTerminatedInput(
    const wchar_t* const source
  )
  {
    return AssignWideStringFromNullTerminatedInput(GetLegacyErrorReportOutputDirStorage(), source);
  }
  class CrashReportAttachmentRegistry
  {
  public:
    void SetOutputDir(
      const wchar_t* const outputDir
    )
    {
      std::lock_guard<std::mutex> lock(mutex_);
      AssignErrorReportOutputDirFromNullTerminatedInput(outputDir);
      if (!IsLegacyErrorReportOutputDirEmpty() && sLegacyErrorReportOutputDir.back() != kPathSeparator) {
        (void)AppendWideStringFromNullTerminatedInputA(&sLegacyErrorReportOutputDir, L"\\");
      }
      outputDir_ = sLegacyErrorReportOutputDir;
    }

    [[nodiscard]]
    std::wstring GetOutputDirSnapshot() const
    {
      std::lock_guard<std::mutex> lock(mutex_);
      return outputDir_;
    }

    void RegisterFile(
      const wchar_t* const file
    )
    {
      if (file == nullptr || file[0] == L'\0') {
        return;
      }

      std::lock_guard<std::mutex> lock(mutex_);
      for (const std::wstring& existing : files_) {
        if (CompareWideStringWithNullTerminatedInput(&existing, file) == 0) {
          return;
        }
      }

      std::wstring candidate{};
      (void)InitializeAndAssignWideStringFromNullTerminatedInput(&candidate, file);
      files_.push_back(candidate);
    }

    [[nodiscard]]
    std::size_t GetFileCount() const
    {
      std::lock_guard<std::mutex> lock(mutex_);
      return files_.size();
    }

    [[nodiscard]]
    bool GetFileByOneBasedIndex(
      const std::uint32_t oneBasedIndex,
      std::wstring* const outFile
    ) const
    {
      if (oneBasedIndex == 0 || outFile == nullptr) {
        return false;
      }

      std::lock_guard<std::mutex> lock(mutex_);
      const std::size_t zeroBasedIndex = static_cast<std::size_t>(oneBasedIndex - 1);
      if (zeroBasedIndex >= files_.size()) {
        return false;
      }

      *outFile = files_[zeroBasedIndex];
      return true;
    }

  private:
    mutable std::mutex mutex_;
    std::wstring outputDir_;
    std::vector<std::wstring> files_;
  };

  CrashReportAttachmentRegistry sCrashReportAttachments;

  std::recursive_mutex* sMutexSymHandler = nullptr;

  /**
   * Constructs the process-global symbol-handler mutex once and publishes it
   * through `sMutexSymHandler`.
   */
  void InitSymHandlerMutex()
  {
    static std::recursive_mutex sMutex;
    sMutexSymHandler = &sMutex;
  }
  std::once_flag sSymHandlerMutexInitOnce;

  [[nodiscard]]
  std::recursive_mutex& GetSymHandlerMutex()
  {
    std::call_once(sSymHandlerMutexInitOnce, &InitSymHandlerMutex);
    return *sMutexSymHandler;
  }
  constexpr DWORD kPlatformSymbolHandlerOptions =
    SYMOPT_FAIL_CRITICAL_ERRORS | // suppress critical-error UI while probing symbols.
    SYMOPT_LOAD_LINES |           // include source line records for resolved addresses.
    SYMOPT_DEFERRED_LOADS |       // lazily load module symbols as needed.
    SYMOPT_UNDNAME;               // undecorate C++ names in symbol output.
  bool sMohoEngineMuexInitialized = false;
  bool sSymbolHandlerInitialized = false;
} // namespace

// Added in our engine implementation (dedicated-server plan WPL.4), declared in
// WinApp.h.
moho::OkBoxPresenterHook moho::sOkBoxPresenter = nullptr;
moho::AppExitMainLoopHook moho::sAppExitMainLoop = nullptr;
moho::AppPumpStepHook moho::sAppPumpStep = nullptr;

/**
 * Initializes symbol-handler state and process-wide platform mutex. Uses symbol options: `SYMOPT_FAIL_CRITICAL_ERRORS |
 * SYMOPT_LOAD_LINES | SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME` (`0x216`).
 */
void moho::PLAT_Init()
{
  std::lock_guard<std::recursive_mutex> lock(GetSymHandlerMutex());

  if (sMohoEngineMuexInitialized) {
    return;
  }

  sSymbolHandlerInitialized = false;
  (void)::SymSetOptions(kPlatformSymbolHandlerOptions);
  if (::SymInitialize(::GetCurrentProcess(), nullptr, TRUE) != FALSE) {
    sSymbolHandlerInitialized = true;
  }

  (void)::CreateMutexA(nullptr, FALSE, "GPG_MohoEngine_Mutex");
  sMohoEngineMuexInitialized = true;
}

/**
 * Tears down symbol-handler state initialized by `PLAT_Init`.
 */
void moho::PLAT_Exit()
{
  std::lock_guard<std::recursive_mutex> lock(GetSymHandlerMutex());

  if (!sMohoEngineMuexInitialized) {
    return;
  }

  if (sSymbolHandlerInitialized) {
    (void)::SymCleanup(::GetCurrentProcess());
    sSymbolHandlerInitialized = false;
  }

  sMohoEngineMuexInitialized = false;
}

/**
 * Sets the root path used by crash-report attachments and ensures the path
 * ends with one trailing `\\`.
 */
void moho::PLAT_InitErrorReportOutputDir(
  const wchar_t* const outputDir
)
{
  sCrashReportAttachments.SetOutputDir(outputDir);
}

/**
 * Adds a crash-report attachment path if it is non-empty and not already
 * present in the report file list.
 */
void moho::PLAT_RegisterFileForErrorReport(
  const wchar_t* const file
)
{
  sCrashReportAttachments.RegisterFile(file);
}

/**
 * Captures up to `maxFrames` return addresses from the supplied CPU context
 * (or current thread context when null).
 */
std::uint32_t moho::PLAT_GetCallStack(
  void* const contextRecord,
  const std::uint32_t maxFrames,
  std::uintptr_t* const outFrames
)
{
  if (outFrames == nullptr || maxFrames == 0) {
    return 0;
  }

  std::lock_guard<std::recursive_mutex> lock(GetSymHandlerMutex());
  if (!sSymbolHandlerInitialized) {
    return 0;
  }

#if SCFA_ARCH_X86
  STACKFRAME stackFrame{};
  stackFrame.AddrFrame.Mode = AddrModeFlat;
  stackFrame.AddrPC.Mode = AddrModeFlat;
  stackFrame.AddrStack.Mode = AddrModeFlat;

  DWORD instructionPointer = 0;
  DWORD stackPointer = 0;
  DWORD framePointer = 0;
  if (contextRecord != nullptr) {
    const auto* const activeContext = static_cast<const CONTEXT*>(contextRecord);
    instructionPointer = activeContext->Eip;
    stackPointer = activeContext->Esp;
    framePointer = activeContext->Ebp;
  } else {
    StackWalkSeedRegisters stackWalkSeed{};
    CaptureStackWalkSeedRegisters(&stackWalkSeed);
    instructionPointer = stackWalkSeed.programCounter;
    stackPointer = stackWalkSeed.stackPointer;
    framePointer = stackWalkSeed.framePointer;
  }

  stackFrame.AddrPC.Offset = instructionPointer;
  stackFrame.AddrStack.Offset = stackPointer;
  stackFrame.AddrFrame.Offset = framePointer;

  std::uint32_t frameCount = 0;
  while (frameCount < maxFrames) {
    if (
      ::StackWalk(
        IMAGE_FILE_MACHINE_I386,
        ::GetCurrentProcess(),
        ::GetCurrentThread(),
        &stackFrame,
        nullptr,
        nullptr,
        ::SymFunctionTableAccess,
        ::SymGetModuleBase,
        nullptr
      ) == FALSE
    ) {
      break;
    }

    DWORD frameAddress = stackFrame.AddrPC.Offset;
    if (frameAddress == 0) {
      continue;
    }

    if (frameCount != 0) {
      frameAddress -= 5;
      stackFrame.AddrPC.Offset -= 5;
    }

    outFrames[frameCount] = frameAddress;
    ++frameCount;
  }

  return frameCount;
#elif SCFA_ARCH_X64
  CONTEXT context{};
  if (contextRecord != nullptr) {
    context = *static_cast<const CONTEXT*>(contextRecord);
  } else {
    ::RtlCaptureContext(&context);
  }

  STACKFRAME64 stackFrame{};
  stackFrame.AddrPC.Mode = AddrModeFlat;
  stackFrame.AddrPC.Offset = context.Rip;
  stackFrame.AddrStack.Mode = AddrModeFlat;
  stackFrame.AddrStack.Offset = context.Rsp;
  stackFrame.AddrFrame.Mode = AddrModeFlat;
  stackFrame.AddrFrame.Offset = context.Rbp;

  std::uint32_t frameCount = 0;
  while (frameCount < maxFrames) {
    if (
      ::StackWalk64(
        IMAGE_FILE_MACHINE_AMD64,
        ::GetCurrentProcess(),
        ::GetCurrentThread(),
        &stackFrame,
        &context,
        nullptr,
        ::SymFunctionTableAccess64,
        ::SymGetModuleBase64,
        nullptr
      ) == FALSE
    ) {
      break;
    }

    DWORD64 frameAddress = stackFrame.AddrPC.Offset;
    if (frameAddress == 0) {
      break;
    }

    // A return address points past its call; step back into the call itself.
    if (frameCount != 0) {
      frameAddress -= 1;
    }

    outFrames[frameCount] = static_cast<std::uintptr_t>(frameAddress);
    ++frameCount;
  }

  return frameCount;
#else
  (void)contextRecord;
  (void)maxFrames;
  (void)outFrames;
  return 0;
#endif
}

/**
 * Resolves one callstack address into symbol/file/line metadata when available.
 */
bool moho::PLAT_GetSymbolInfo(
  const std::uintptr_t address,
  SPlatSymbolInfo* const outInfo
)
{
  if (outInfo == nullptr) {
    return false;
  }

  std::lock_guard<std::recursive_mutex> lock(GetSymHandlerMutex());
  if (!sSymbolHandlerInitialized) {
    return false;
  }

  struct SymbolStorage
  {
    IMAGEHLP_SYMBOL symbol{};
    char nameBuffer[255]{};
  };

  SymbolStorage symbolStorage{};
  symbolStorage.symbol.SizeOfStruct = sizeof(IMAGEHLP_SYMBOL);
  symbolStorage.symbol.MaxNameLength = 233;

  // DWORD on x86; dbghelp maps SymGetSymFromAddr to the 64-bit form on x64.
  DWORD_PTR symbolDisplacement = 0;
  if (::SymGetSymFromAddr(::GetCurrentProcess(), address, &symbolDisplacement, &symbolStorage.symbol) == FALSE) {
    return false;
  }

  outInfo->addr = address;
  outInfo->symbol.assign_owned(symbolStorage.symbol.Name);
  outInfo->symDis = symbolDisplacement;

  IMAGEHLP_LINE lineInfo{};
  lineInfo.SizeOfStruct = sizeof(IMAGEHLP_LINE);
  DWORD lineDisplacement = 0;
  if (::SymGetLineFromAddr(::GetCurrentProcess(), address, &lineDisplacement, &lineInfo) != FALSE) {
    outInfo->filename.assign_owned(lineInfo.FileName);
    outInfo->lineNum = lineInfo.LineNumber;
    outInfo->lineDis = lineDisplacement;
  } else {
    outInfo->filename.assign_owned("(Unknown)");
    outInfo->lineNum = 0;
    outInfo->lineDis = 0;
  }

  return true;
}

fa::string moho::SPlatSymbolInfo::FormatResolvedLine() const
{
  return scfa::STR_Printf(
    "%s + %zu bytes (%s(%u) + %u bytes)", symbol.c_str(), symDis, filename.c_str(), lineNum, lineDis
  );
}

/**
 * Formats callstack entries from `[firstFrame, endFrame)` into text lines.
 */
fa::string moho::PLAT_FormatCallstack(
  std::int32_t firstFrame,
  const std::int32_t endFrame,
  const std::uintptr_t* const frames
)
{
  fa::string formatted;
  formatted.assign_owned("");
  if (frames == nullptr || firstFrame >= endFrame) {
    return formatted;
  }
  if (firstFrame < 0) {
    firstFrame = 0;
  }

  std::string assembled;
  for (std::int32_t frameIndex = firstFrame; frameIndex < endFrame; ++frameIndex) {
    SPlatSymbolInfo symbolInfo{};
    if (PLAT_GetSymbolInfo(frames[frameIndex], &symbolInfo)) {
      assembled.append("\t");
      assembled.append(symbolInfo.FormatResolvedLine().c_str());
      assembled.append("\r\n");
    } else {
      const fa::string line =
        scfa::STR_Printf("\tUnknown symbol (address %p)\r\n", reinterpret_cast<const void*>(frames[frameIndex]));
      assembled.append(line.c_str());
    }
  }

  formatted.assign_owned(assembled);
  return formatted;
}

/**
 * Converts current `GetLastError()` value into readable UTF-8 text.
 */
fa::string moho::WIN_GetLastError()
{
  const DWORD errorCode = ::GetLastError();

  LPWSTR messageBuffer = nullptr;
  const DWORD formatResult = ::FormatMessageW(
    FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_ALLOCATE_BUFFER,
    nullptr,
    errorCode,
    0x400u,
    reinterpret_cast<LPWSTR>(&messageBuffer),
    0,
    nullptr
  );

  if (formatResult == 0 || messageBuffer == nullptr) {
    return scfa::STR_Printf("Unnamed error 0x%08x", errorCode);
  }

  const fa::string message = scfa::STR_WideToUtf8(messageBuffer);
  (void)::LocalFree(messageBuffer);
  return message;
}

/**
 * Displays a UTF-8 message box using the active engine main window as owner
 * when available.
 */
void moho::WIN_OkBox(
  const scfa::StrArg caption,
  const scfa::StrArg text
)
{
  // Added in our engine implementation (dedicated-server plan WPL.4, WPR.12): the
  // box itself is the client's (sOkBoxPresenter). Without the client there is no
  // window: the text goes to stderr, as on Linux
  // (moho/misc/posix/PlatformPosix.cpp).
  if (sOkBoxPresenter != nullptr) {
    sOkBoxPresenter(caption, text);
    return;
  }
  std::println(stderr, "[{}] {}", caption != nullptr ? caption : "", text != nullptr ? text : "");
  std::fflush(stderr);
}

/**
 * Added in our engine implementation (dedicated-server plan WPL.4), declared in
 * WinApp.h.
 */
std::wstring moho::PLAT_GetErrorReportOutputDir()
{
  return sCrashReportAttachments.GetOutputDirSnapshot();
}
