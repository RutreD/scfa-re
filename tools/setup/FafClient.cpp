// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa-re-setup: FAF's Java client starts the engine (Setup.h). Its setting "Command Line Format for Executable", which
// is forgedAlliance.executableDecorator in its client.prefs, puts scfa-faf-wrap in front of the game's command line
// (FafWrap.h). A command of the player's own there is never touched.

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <system_error>

#include "Setup.h"
#include "online/Json.h"
#include "update/FafGameFiles.h"
#include "update/Utf8Path.h"

namespace scfa::setup
{
  namespace
  {
    using scfa::online::JsonNode;

    constexpr char kSection[] = "forgedAlliance";
    constexpr char kSetting[] = "executableDecorator";
    constexpr char kSettingShown[] = "\"Command Line Format for Executable\"";

    /**
     * How often setup asks to close the client before it goes on without.
     */
    constexpr int kCloseTries = 5;

    JsonNode* Member(
      JsonNode& node,
      const std::string_view key
    )
    {
      const auto at = std::ranges::find(node.members, key, &std::pair<std::string, JsonNode>::first);
      return at == node.members.end() ? nullptr : &at->second;
    }

    std::filesystem::path PrefsFile()
    {
      const Hooks& hooks = CurrentHooks();
      return hooks.fafClientPrefs ? hooks.fafClientPrefs() : FafClientPrefs();
    }

    bool ClientRunning()
    {
      const Hooks& hooks = CurrentHooks();
      return hooks.fafClientRunning ? hooks.fafClientRunning() : FafClientRunning();
    }

    /**
     * The program a command starts, its first word.
     */
    std::string ProgramOf(
      const std::string& command
    )
    {
      const bool quoted = command.starts_with('"');
      const std::size_t from = quoted ? 1 : 0;
      std::string program = command.substr(from, command.find(quoted ? '"' : ' ', from) - from);
      for (std::size_t at = 0; (at = program.find("%%", at)) != std::string::npos; ++at) {
        program.erase(at, 1);
      }
      return program;
    }

    /**
     * Whether a command only starts the game, as an empty setting does.
     */
    bool IsDefault(
      const std::string& command
    )
    {
      return command.empty() || command == "%s" || command == "\"%s\"";
    }

    /**
     * Writes the client's settings beside the old file first, so a failed write leaves that as it was.
     */
    std::expected<void, std::string> WritePrefs(
      const std::filesystem::path& file,
      const std::string& text
    )
    {
      std::filesystem::path fresh = file;
      fresh += ".scfa-new";
      std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
      out << text;
      out.close();
      std::error_code error;
      if (out) {
        std::filesystem::rename(fresh, file, error);
      }
      if (!out || error) {
        std::error_code ignored;
        std::filesystem::remove(fresh, ignored);
        return std::unexpected("can't write " + moho::PathToUtf8(file));
      }
      return {};
    }

    /**
     * The running client would write its own settings over the new ones: asks to close it. False when it stays.
     */
    bool ClientClosed(
      const bool ask
    )
    {
      for (int i = 0; ClientRunning(); ++i) {
        if (
          !ask || i == kCloseTries ||
          !Ask("FAF's client is running and would undo the change. Close it, then press Enter to go on:", true)
        ) {
          return false;
        }
      }
      return true;
    }

    /**
     * Sets the client's command, or clears it when `command` is empty.
     */
    std::expected<void, std::string> ChangeCommand(
      const std::string& command,
      const bool ask
    )
    {
      if (!ClientClosed(ask)) {
        return std::unexpected(std::string("FAF's client is running; close it and run setup again"));
      }
      // Read only now: the client saves its settings as it closes.
      const std::filesystem::path file = PrefsFile();
      const auto text = WithClientCommand(ReadFile(file), command);
      if (!text) {
        return std::unexpected(moho::PathToUtf8(file) + ": " + text.error());
      }
      return WritePrefs(file, *text);
    }
  } // namespace

  std::string WrapCommand(
    const System& s
  )
  {
    // The client puts the game's path in with a format string, where a percent sign is written twice.
    std::string path = moho::PathToUtf8(s.installDir / kWrapName);
    for (std::size_t at = 0; (at = path.find('%', at)) != std::string::npos; at += 2) {
      path.insert(at, 1, '%');
    }
    return "\"" + path + "\" %s";
  }

  std::expected<std::string, std::string> ClientCommand(
    const std::string& prefs
  )
  {
    const auto json = scfa::online::ParseJson(prefs);
    if (!json) {
      return std::unexpected(json.error());
    }
    const JsonNode* const section = json->Get(kSection);
    if (section == nullptr || section->kind != JsonNode::Kind::Object) {
      return std::unexpected(std::string("no settings of the game in it"));
    }
    return section->String(kSetting);
  }

  std::expected<std::string, std::string> WithClientCommand(
    const std::string& prefs,
    const std::string& command
  )
  {
    if (const auto known = ClientCommand(prefs); !known) {
      return known;
    }
    JsonNode json = *scfa::online::ParseJson(prefs);
    JsonNode& section = *Member(json, kSection);
    if (command.empty()) {
      std::erase_if(section.members, [](const auto& member) {
        return member.first == kSetting;
      });
    } else if (JsonNode* const setting = Member(section, kSetting)) {
      *setting = scfa::online::JsonString(command);
    } else {
      section.members.emplace_back(kSetting, scfa::online::JsonString(command));
    }
    return scfa::online::ToJson(json) + "\n";
  }

  bool ClientStartsEngine(
    const System& s
  )
  {
    const auto command = ClientCommand(ReadFile(PrefsFile()));
    if (!command || IsDefault(*command)) {
      return false;
    }
    const auto plain = [](const std::filesystem::path& path) {
      return scfa::update::Lower(moho::PathToUtf8(path.lexically_normal().make_preferred()));
    };
    return plain(moho::PathFromUtf8(ProgramOf(*command))) == plain(s.installDir / kWrapName);
  }

  std::expected<bool, std::string> InstallRunning(
    const System& s
  )
  {
    const auto engine = EngineRunning(s.installDir / s.exeName);
    // The wrapper runs alone while FAF's own exe plays.
    return !engine || *engine ? engine : EngineRunning(s.installDir / kWrapName);
  }

  std::expected<void, std::string> UnlinkFafClient(
    const System& s,
    const bool ask
  )
  {
    if (!ClientStartsEngine(s)) {
      return {};
    }
    if (const auto changed = ChangeCommand({}, ask); !changed) {
      return changed;
    }
    std::printf("FAF's client starts FAF's own game again.\n");
    return {};
  }

  std::expected<void, std::string> FafClientStep(
    const System& s,
    const Options& o
  )
  {
    if (o.noFafClient) {
      return UnlinkFafClient(s, !o.yes);
    }
    // Without the player's word nothing changes in another program's settings.
    if (!o.fafClient && o.yes) {
      return {};
    }
    const std::filesystem::path file = PrefsFile();
    if (!FileExists(s.installDir / kWrapName)) {
      return o.fafClient
        ? std::unexpected(std::string("this engine has no ") + kWrapName + ", which FAF's client starts it with")
        : std::expected<void, std::string>();
    }
    if (file.empty() || !FileExists(file)) {
      return o.fafClient ? std::unexpected(std::string("FAF's client has no settings here; start it once first"))
                         : std::expected<void, std::string>();
    }
    if (ClientStartsEngine(s)) {
      std::printf("FAF's client starts this engine.\n");
      return {};
    }
    const auto command = ClientCommand(ReadFile(file));
    if (!command) {
      return std::unexpected(moho::PathToUtf8(file) + ": " + command.error());
    }
    // Another install's wrapper is ours to replace.
    const std::string program = ProgramOf(*command);
    if (
      !IsDefault(*command) && scfa::update::Lower(moho::PathToUtf8(moho::PathFromUtf8(program).filename())) != kWrapName
    ) {
      const std::string kept = std::string("FAF's client has a command of its own in ") + kSettingShown + " (" +
        *command + "), which setup leaves alone. To play with this engine, put this there: " + WrapCommand(s);
      if (o.fafClient) {
        return std::unexpected(kept);
      }
      std::printf("\n%s\n", kept.c_str());
      return {};
    }
    // An input that ended is no answer, where Ask takes the default.
    if (
      !o.fafClient &&
      (!Ask(
         "\nPlay with this engine from FAF's own client too (FAF, FAF Beta and FAF Develop games and replays)?", true
       ) ||
       !std::cin)
    ) {
      return {};
    }
    if (const auto changed = ChangeCommand(WrapCommand(s), !o.yes); !changed) {
      return changed;
    }
    std::printf("FAF's client starts this engine now. To undo it, clear %s in its settings,\n", kSettingShown);
    std::printf("or run setup with --no-faf-client.\n");
    return {};
  }
} // namespace scfa::setup
