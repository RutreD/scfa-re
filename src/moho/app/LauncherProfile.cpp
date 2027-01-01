// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the launcher's Export and Import of a profile (ScfaProfile_...), through the
// system's file dialog. The file's text is moho/app/ProfileFile.h's.

#include <functional>
#include <mutex>
#include <optional>
#include <utility>

#include "scfa/core/utils/Logging.h"
#include "lua/LuaObject.h"
#include "moho/app/ProfileFile.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "platform/PlatformDefines.h"
#include "platform/Window.h"

namespace
{
  // The file dialog's answer, from a thread of the window system's to the launcher's Lua, which asks each frame.

  struct Answer
  {
    bool chosen = false; ///< a file was chosen, and written or read
    std::string why;     ///< why it wasn't written or read
    std::string text;    ///< the import's
  };

  std::mutex gAnswerLock;
  std::optional<Answer> gAnswer;
  bool gAsking = false; ///< a dialog is open: one at a time

  void Take(
    Answer answer
  )
  {
    const std::lock_guard<std::mutex> guard(gAnswerLock);
    gAnswer = std::move(answer);
    gAsking = false;
  }

  /**
   * Opens the dialog; `use` does with the chosen file what it is for, into the answer.
   */
  int Ask(
    lua_State* const L,
    const platform::window::FileDialog dialog,
    const std::string& name,
    std::function<void(const std::string& file, Answer& answer)> use
  )
  {
    {
      const std::lock_guard<std::mutex> guard(gAnswerLock);
      if (gAsking) {
        lua_pushboolean(L, 0);
        lua_pushstring(L, "a file dialog is open already");
        return 2;
      }
      gAsking = true;
      gAnswer.reset();
    }
    const bool asked = platform::window::PickFile(
      dialog,
      name.c_str(),
      "JSON",
      "json",
      [use = std::move(use)](const std::expected<std::string, std::string>& file) {
      Answer answer;
      if (!file) {
        answer.why = file.error();
      } else if (!file->empty()) {
        use(*file, answer);
      }
      Take(std::move(answer));
    }
    );
    if (!asked) {
      const std::lock_guard<std::mutex> guard(gAnswerLock);
      gAsking = false;
    }
    lua_pushboolean(L, asked ? 1 : 0);
    if (asked) {
      return 1;
    }
    lua_pushstring(L, "the system has no file dialog");
    return 2;
  }

  /**
   * ok, why = ScfaProfile_Export(name, table): asks where to save the table, as a file that starts out as `name`.
   */
  int ExportBody(
    lua_State* const L
  )
  {
    if (lua_type(L, 1) != LUA_TSTRING || lua_type(L, 2) != LUA_TTABLE) {
      lua_pushboolean(L, 0);
      lua_pushstring(L, "ScfaProfile_Export takes a file name and a table");
      return 2;
    }
    auto text = moho::profile_file::TableText(L, 2);
    if (!text) {
      lua_pushboolean(L, 0);
      lua_pushstring(L, text.error().c_str());
      return 2;
    }
    return Ask(
      L,
      platform::window::FileDialog::kSave,
      lua_tostring(L, 1),
      [text = std::move(*text)](const std::string& file, Answer& answer) {
      const auto written = platform::window::WritePickedFile(file, text);
      answer.chosen = written.has_value();
      if (!written) {
        answer.why = written.error();
      }
    }
    );
  }

  /**
   * ok, why = ScfaProfile_Import(): asks for a file ScfaProfile_Export saved.
   */
  int ImportBody(
    lua_State* const L
  )
  {
    return Ask(L, platform::window::FileDialog::kOpen, "", [](const std::string& file, Answer& answer) {
      auto text = platform::window::ReadPickedFile(file, moho::profile_file::kLargestFile);
      answer.chosen = text.has_value();
      (text ? answer.text : answer.why) = text ? std::move(*text) : text.error();
    });
  }

  /**
   * answer = ScfaProfile_Answer(): nil while the player chooses; then once {chosen=, why=, data=}: whether a file was
   * chosen and saved or read, else why not (no why: the player cancelled), and the import's table.
   */
  int AnswerBody(
    lua_State* const L
  )
  {
    std::optional<Answer> answer;
    {
      const std::lock_guard<std::mutex> guard(gAnswerLock);
      answer = std::exchange(gAnswer, std::nullopt);
    }
    if (!answer) {
      lua_pushnil(L);
      return 1;
    }
    lua_newtable(L);
    if (!answer->text.empty()) {
      lua_pushstring(L, "data");
      if (const auto pushed = moho::profile_file::PushTable(L, answer->text); pushed) {
        lua_rawset(L, -3);
      } else {
        lua_pop(L, 1);
        answer->chosen = false;
        answer->why = pushed.error();
      }
    }
    lua_pushstring(L, "chosen");
    lua_pushboolean(L, answer->chosen ? 1 : 0);
    lua_rawset(L, -3);
    if (!answer->why.empty()) {
      scfa::Warnf("PROFILE: %s", answer->why.c_str());
      lua_pushstring(L, "why");
      lua_pushstring(L, answer->why.c_str());
      lua_rawset(L, -3);
    }
    return 1;
  }

  /**
   * text ScfaProfile_Platform(): the system the game runs on, by which an import tells its own device's file.
   */
  int PlatformBody(
    lua_State* const L
  )
  {
    lua_pushstring(
      L,
      SCFA_PLATFORM_WINDOWS     ? "windows"
        : SCFA_PLATFORM_ANDROID ? "android"
        : SCFA_PLATFORM_MACOS   ? "macos"
                                : "linux"
    );
    return 1;
  }

  template <int (*Body)(lua_State*)>
  int Binding(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    return state != nullptr && state->m_state != nullptr ? Body(state->m_state) : 0;
  }

  moho::CScrLuaBinder gExportBinder(
    moho::SCR_UserLuaInitSet(),
    "ScfaProfile_Export",
    &Binding<&ExportBody>,
    nullptr,
    "<global>",
    "bool, string ScfaProfile_Export(name, table) - asks where to save a profile; ScfaProfile_Answer() says when it is."
  );

  moho::CScrLuaBinder gImportBinder(
    moho::SCR_UserLuaInitSet(),
    "ScfaProfile_Import",
    &Binding<&ImportBody>,
    nullptr,
    "<global>",
    "bool, string ScfaProfile_Import() - asks for a saved profile; ScfaProfile_Answer() has it then."
  );

  moho::CScrLuaBinder gAnswerBinder(
    moho::SCR_UserLuaInitSet(),
    "ScfaProfile_Answer",
    &Binding<&AnswerBody>,
    nullptr,
    "<global>",
    "table ScfaProfile_Answer() - what became of the last file dialog, once: {chosen=, why=, data=}; nil until then."
  );

  moho::CScrLuaBinder gPlatformBinder(
    moho::SCR_UserLuaInitSet(),
    "ScfaProfile_Platform",
    &Binding<&PlatformBody>,
    nullptr,
    "<global>",
    "string ScfaProfile_Platform() - 'windows', 'linux', 'macos' or 'android'."
  );
} // namespace
