// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa-faf-wrap: which game one start of FAF's client gets (FafWrap.h).

#include "FafWrap.h"

#include <algorithm>
#include <charconv>
#include <system_error>

#include "Setup.h"
#include "update/FafGameFiles.h"
#include "update/Utf8Path.h"

namespace scfa::fafwrap
{
  namespace
  {
    /**
     * The value after `option`, any case; the arguments' end when there is none.
     */
    std::vector<std::string>::iterator ValueOf(
      std::vector<std::string>& args,
      const std::string_view option
    )
    {
      const auto at = std::ranges::find_if(args, [&](const std::string& arg) {
        return scfa::update::Lower(arg) == option;
      });
      return at == args.end() ? at : at + 1;
    }

    /**
     * The FAF game version the client got ready: GameVersion in fa_path.lua above the init file's folder; 0 if none.
     */
    int VersionBeside(
      const std::filesystem::path& init
    )
    {
      const std::string lines = scfa::setup::ReadFile(init.parent_path().parent_path() / "fa_path.lua");
      const std::string text = scfa::update::ReadLuaString(lines, "GameVersion").value_or(std::string());
      int version = 0;
      const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), version);
      return error == std::errc{} && end == text.data() + text.size() ? version : 0;
    }
  } // namespace

  std::string ModOfInit(
    const std::filesystem::path& init,
    const std::string_view mods
  )
  {
    const std::string name = scfa::update::Lower(moho::PathToUtf8(init.filename()));
    const std::string bytes = scfa::setup::ReadFile(init);
    for (std::size_t at = 0; at <= mods.size();) {
      const std::size_t end = std::min(mods.find(',', at), mods.size());
      const std::string mod(mods.substr(at, end - at));
      at = end + 1;
      if (mod.empty()) {
        continue;
      }
      const std::string file = "init_" + mod + ".lua";
      if (name == file || (!bytes.empty() && bytes == scfa::setup::ReadFile(init.parent_path() / file))) {
        return mod;
      }
    }
    return {};
  }

  std::string LogArgs(
    const std::vector<std::string>& args
  )
  {
    std::string text;
    bool hide = false;
    for (const std::string& arg : args) {
      text += (text.empty() ? "" : " ") + (hide ? std::string("<...>") : arg);
      const std::string option = scfa::update::Lower(arg);
      hide = option == "/country" || option == "/clan" || option == "/savereplay" || option == "/replay";
    }
    return text;
  }

  std::expected<Plan, std::string> Decide(
    const std::vector<std::string>& args,
    const std::filesystem::path& engine,
    const ReadEngine& read
  )
  {
    if (args.empty()) {
      return std::unexpected(
        std::string("no game on the command line; the FAF client's setting must be \"<this program>\" %s")
      );
    }
    Plan plan;
    plan.exe = moho::PathFromUtf8(args.front());
    plan.args.assign(args.begin() + 1, args.end());
    const auto keep = [&plan](std::string reason) {
      plan.reason = "FAF's exe, " + std::move(reason);
      return plan;
    };

    const auto value = ValueOf(plan.args, "/init");
    if (value == plan.args.end()) {
      return keep("as the command line has no /init");
    }
    // An absolute path replaces the folder.
    const std::filesystem::path init = plan.exe.parent_path() / moho::PathFromUtf8(*value);
    const std::string engineName = moho::PathToUtf8(engine);
    const auto facts = scfa::setup::FileExists(engine) ? read(engine) : std::nullopt;
    if (!facts) {
      return keep("as there is no engine at " + engineName);
    }
    const std::string mod = ModOfInit(init, facts->mods);
    if (mod.empty()) {
      return keep("as " + engineName + " takes only games of: " + facts->mods);
    }
    // An engine without FAF's newest exe patches would go out of step with the other players, and it can't play a
    // replay from before its oldest version. FAF's exe always has the version the client got ready.
    const int version = VersionBeside(init);
    if (version < facts->oldestVersion || version > facts->latestVersion) {
      return keep(
        "as the game version is " + std::to_string(version) + " and " + engineName + " plays " +
        std::to_string(facts->oldestVersion) + " to " + std::to_string(facts->latestVersion)
      );
    }
    // The engine runs from its own folder, where it would look for a relative init file.
    *value = moho::PathToUtf8(init);
    plan.exe = engine;
    plan.engine = true;
    plan.reason = mod + " " + std::to_string(version);
    return plan;
  }
} // namespace scfa::fafwrap
