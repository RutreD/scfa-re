// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <optional>
#include <utility>

#include "TestInputLogTarget.h"
#include "platform/sdl/TestInput.h"

namespace moho
{
  /**
   * @brief Owns one app loop's scripted input and its live log registration.
   * @tparam StopScript Stops input on the app thread and releases it before reporting a failure.
   * @invariant The registration stays live through shutdown of the script.
   * @see [Scripted input](https://github.com/Draiget/scfa-re/blob/master/docs/development/SCRIPTED_INPUT.md#parts)
   */
  template <auto StopScript = &platform::window::test::Stop>
  class TestInputSession
  {
  public:
    TestInputSession() = default;
    TestInputSession(const TestInputSession&) = delete;
    TestInputSession& operator=(const TestInputSession&) = delete;

    ~TestInputSession() noexcept
    {
      CloseWithoutThrowing();
    }

    /**
     * @brief Acquires the script before registering for live logs.
     * @param startScript Calls `platform::window::test::Start` on the app thread and returns its result.
     * @return Whether this call started and registered a script.
     */
    template <typename StartScript>
    bool Start(
      StartScript&& startScript
    )
    {
      if (mOwnsScript) {
        return false;
      }

      const bool wasActive = platform::window::test::IsActive();
      try {
        if (!std::forward<StartScript>(startScript)()) {
          return false;
        }
        mOwnsScript = true;
        mLog.emplace();
      } catch (...) {
        // Start can activate the script before its first log message throws.
        mOwnsScript = mOwnsScript || (!wasActive && platform::window::test::IsActive());
        CloseWithoutThrowing();
        throw;
      }
      return true;
    }

    /**
     * @brief Stops the owned script before detaching its log target. Shutdown errors propagate.
     */
    void Close()
    {
      if (!std::exchange(mOwnsScript, false)) {
        return;
      }

      try {
        StopScript();
      } catch (...) {
        mLog.reset();
        throw;
      }
      mLog.reset();
    }

    /**
     * @brief Closes scripted input before app teardown because the script can still own window input.
     * @param tearDownApp Runs app and platform teardown before any close failure propagates.
     */
    template <typename TearDownApp>
    void CloseThenTearDownApp(
      TearDownApp&& tearDownApp
    )
    {
      try {
        Close();
      } catch (...) {
        try {
          std::forward<TearDownApp>(tearDownApp)();
        } catch (...) {
          // Keep the first error even if the same exhausted logger fails again in teardown.
        }
        throw;
      }
      std::forward<TearDownApp>(tearDownApp)();
    }

  private:
    struct RegisteredLogTarget
    {
      using Target = TestInputLogTarget<&platform::window::test::NoteLogLine>;

      Target target;
      Target::Registration registration{target};
    };

    void CloseWithoutThrowing() noexcept
    {
      try {
        Close();
      } catch (...) {
        // A cleanup logging failure must not replace the exception that triggered shutdown.
      }
    }

    std::optional<RegisteredLogTarget> mLog;
    bool mOwnsScript = false;
  };
} // namespace moho
