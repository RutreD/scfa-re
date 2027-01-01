// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Memory that goes from C++'s library to the engine and back (https://github.com/Draiget/scfa-re/issues/869). On a Mac
// the library is a file of the system, and it has to find the engine's operator new and delete
// (scfa/core/utils/Global.cpp). ThinLTO decides whether they are still there, so `scfa package game --target
// macos-arm64` runs this in the released build.

#include <gtest/gtest.h>

#include <cstddef>
#include <new>
#include <sstream>
#include <string>
#include <utility>

#include "platform/PlatformDefines.h"

#if SCFA_PLATFORM_MACOS // the library of C++ is a file of the system on macOS only
#include <dlfcn.h>
#endif

namespace
{
  constexpr std::size_t kLong = 4096; // beyond what a string keeps in itself

  /**
   * Beyond the optimizer's sight, so that a call stays a call.
   */
  template <class T>
  void Hide(
    T& value
  )
  {
    __asm__ volatile("" : : "r"(&value) : "memory");
  }

  TEST(
    LibraryMemory,
    TheLibraryGrowsAndFreesWhatTheEngineTook
  )
  {
    for (std::size_t size = 32; size <= kLong; size *= 2) {
      std::string text(size, 'x'); // taken here
      Hide(text);
      for (std::size_t more = 0; more < size; ++more) {
        text.append("abc"); // grown inside the library, which frees the first piece
      }
      EXPECT_EQ(text.size(), 4 * size);
    }
  }

  TEST(
    LibraryMemory,
    TheEngineFreesWhatTheLibraryTook
  )
  {
    for (std::size_t size = 32; size <= kLong; size *= 2) {
      std::ostringstream stream; // its buffer is the library's
      stream << std::string(size, 'y') << size;
      std::string text = std::move(stream).str();
      Hide(text);
      char* const own = static_cast<char*>(::operator new(size));
      Hide(own);
      ::operator delete(own);
      EXPECT_GT(text.size(), size);
    }
  }

  // The library of C++ is a file of the system on macOS only. The sanitizers of addresses and of threads bring
  // operators of their own there.
#if SCFA_PLATFORM_MACOS && !__has_feature(address_sanitizer) && !__has_feature(thread_sanitizer) // a system libc++
  /**
   * By name, as the library asks the loader: each has to lead into this program.
   */
  TEST(
    LibraryMemory,
    EachOperatorIsFoundInThisProgram
  )
  {
    Dl_info self{};
    ASSERT_NE(dladdr(reinterpret_cast<const void*>(&Hide<std::string>), &self), 0);
    for (const char* const name :
         {"_Znwm",
          "_Znam",
          "_ZnwmRKSt9nothrow_t",
          "_ZnamRKSt9nothrow_t",
          "_ZdlPv",
          "_ZdaPv",
          "_ZdlPvm",
          "_ZdaPvm",
          "_ZdlPvRKSt9nothrow_t",
          "_ZdaPvRKSt9nothrow_t"}) {
      void* const found = dlsym(RTLD_DEFAULT, name);
      ASSERT_NE(found, nullptr) << name;
      Dl_info owner{};
      ASSERT_NE(dladdr(found, &owner), 0) << name;
      EXPECT_EQ(owner.dli_fbase, self.dli_fbase) << name << " is that of " << owner.dli_fname;
    }
  }
#endif
} // namespace
