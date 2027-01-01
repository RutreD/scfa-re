// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <mutex>

#include "scfa/core/utils/Logging.h"

namespace moho
{
  /**
   * @brief Forwards live log lines to the scripted input observer while registered.
   * @tparam NoteLogLine The observer, callable on any logging thread.
   */
  template <void (*NoteLogLine)(const char*)>
  class TestInputLogTarget final : public scfa::LogTarget
  {
  public:
    TestInputLogTarget()
      : scfa::LogTarget(false)
    {}

    TestInputLogTarget(const TestInputLogTarget&) = delete;
    TestInputLogTarget& operator=(const TestInputLogTarget&) = delete;

    /**
     * @brief Registers a fully constructed target and removes it before its destructor starts.
     * @pre The target starts detached and outlives this scope. Enter and leave it outside log callbacks.
     * @note Removal takes the dispatch lock so any running callback finishes before teardown.
     */
    class Registration
    {
    public:
      explicit Registration(
        TestInputLogTarget& target
      )
        : mTarget(target)
      {
        std::call_once(scfa::g_LogOnce, &scfa::InitLogSingleton);
        if (scfa::g_LogCtx != nullptr) {
          scfa::g_LogCtx->AddTarget(&mTarget);
        }
      }

      ~Registration()
      {
        if (scfa::g_LogCtx != nullptr) {
          scfa::g_LogCtx->RemoveTarget(&mTarget);
        }
      }

      Registration(const Registration&) = delete;
      Registration& operator=(const Registration&) = delete;

    private:
      TestInputLogTarget& mTarget;
    };

    void OnMessage(
      scfa::LogSeverity,
      const fa::string& message,
      const fa::vector<fa::string>&,
      int
    ) override
    {
      NoteLogLine(message.c_str());
    }
  };
} // namespace moho
