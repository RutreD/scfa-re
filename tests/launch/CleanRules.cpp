// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// `scfa clean` (cmake/launch/disk.cmake) deletes only what the commands made in this checkout and what is in
// the shared cache: never sources, the game, its settings, another build folder, or what somebody uses at this moment.
#include "Rules.h"

namespace
{
  using namespace rules;

  constexpr const char* kDisk = "cmake/launch/disk.cmake";
  constexpr const char* kClean = "cmake/launch/commands/clean.cmake";
  constexpr const char* kReplays = "cmake/launch/replays.cmake";
  constexpr const char* kDelete = "cmake/ScfaDelete.cmake";
  constexpr const char* kCommands =
    R"(cmake/(launch/.*|Scfa(Cache|CacheStore|Delete|Downloads|Lock))\.cmake|tools/release/windows/scfa-launch\.cmake)";
  constexpr const char* kOnePlace = R"(cmake/ScfaDelete\.cmake .*)";
  constexpr const char* kNoProof = "a name proves nothing: the file can be somebody's own, or behind a link";
  constexpr const char* kGoThere = "Delete with scfa_delete (cmake/ScfaDelete.cmake), or in a command with scfa_remove";

  const std::vector<Need> kNeeds{
    // ---- Only what is ours ----
    {kDisk,
     "scfa_configure_presets",
     "if",
     {"name", "MATCHES", "^(${systems})-"},
     "only the folders of the commands' own presets may go. The other folders below build/ are builds that somebody "
     "made by hand, such as build/macos-client"},
    {kDisk,
     "scfa_look_at_build",
     "if",
     {"real", "STREQUAL", "root"},
     "a build folder that belongs to another checkout, through a link, would be deleted under it"},
    {kDisk,
     "scfa_look_at_build",
     "file",
     {"GLOB", "games", "${pattern}.game-*"},
     "a game that has not opened its program yet would lose it"},
    {kDisk,
     "scfa_list_checkout",
     "scfa_keep",
     {"build/${preset}", "${foreign}"},
     "a build folder that belongs to another checkout has to stay, and the list has to say why"},
    {kClean,
     "scfa_clean",
     "scfa_refuse",
     {"clean"},
     "a word that is no mode would delete something else than was meant"},
    {kClean, "scfa_clean", "if", {"foreign"}, "a build folder that belongs to another checkout would be deleted"},
    {kDisk,
     "scfa_list_cache",
     "if",
     {"NOT", "state", "STREQUAL", "cache"},
     "SCFA_CACHE_DIR can name any folder of the user's. Only one that is marked as a shared cache may lose files"},
    {kDisk,
     "scfa_list_compiled",
     "execute_process",
     {"--dry-run", "--evict-namespace", "scfa-re"},
     "the compiler cache also holds what the user's other projects compiled"},
    {kDisk,
     "scfa_clean_listed",
     "scfa_run",
     {"${ccache}", "--evict-namespace", "scfa-re"},
     "the compiler cache also holds what the user's other projects compiled"},

    // ---- Nothing that is in use ----
    {kDisk,
     "scfa_look_at_build",
     "scfa_claim",
     {"${lock}"},
     "without the lock of the folder a build that runs, or one that starts now, loses its files"},
    {kDisk,
     "scfa_look_at_build",
     "scfa_program_in",
     {"${SCFA_ROOT}/${folder}"},
     "a game or a build that was started without the commands has no lock"},
    {kDisk,
     "scfa_list_checkout",
     "scfa_claim",
     {"${lock}"},
     "`check` and `test replays` work in their folders under a lock"},
    {"cmake/launch/steps.cmake",
     "scfa_lock",
     "scfa_lock_closed",
     {"why", "${file}"},
     "after a command with sudo every later one would end with a CMake error that names no remedy"},
    {kDisk, "scfa_list_cache", "scfa_lock_holder", {"${lock}"}, "another checkout may use the entry at this moment"},
    {kDisk, "scfa_delete_entries", "scfa_claim", {"${lock}"}, "another checkout may use the entry at this moment"},
    {kDisk,
     "scfa_delete_entries",
     "scfa_cache_is_noted",
     {"${entry}"},
     "a checkout may have begun to need the entry since it was listed"},
    {kDisk,
     "scfa_delete_entries",
     "scfa_cache_files",
     {"rest", "${entry}"},
     "Windows leaves a file that a program has open, and `clean` would say that it is gone"},
    {kDisk,
     "scfa_delete_entries",
     "scfa_release_locks",
     {"${lock}"},
     "macOS lets a program have 256 files open; with a lock held for each entry `clean` crashed at 250"},
    {kDisk, "scfa_list_file", "elseif", {"who"}, "what somebody uses has to stay"},
    {kDisk,
     "scfa_confirm_list",
     "scfa_program_in",
     {"${SCFA_ROOT}/${folder}"},
     "between the list and the answer minutes may pass, in which a game may have started"},
    {kDisk,
     "scfa_confirm_list",
     "if",
     {"NOT", "state", "STREQUAL", "cache"},
     "between the list and the answer somebody may have put another folder there"},

    {kDisk,
     "scfa_list_file",
     "scfa_why_it_stays",
     {"why", "${SCFA_ROOT}", "${SCFA_ROOT}/${path}"},
     "a folder that somebody else made, or that a link in place of tmp leads to, would be on the list"},
    {kDelete,
     "_scfa_why_elsewhere",
     "elseif",
     {"IS_SYMLINK", "${place}"},
     "through a link on the way, files of another folder would be deleted"},
    {kDelete,
     "scfa_delete",
     "scfa_why_it_stays",
     {"why", "${folder}", "${path}"},
     "a name proves nothing: somebody's own files would be deleted"},
    {kDelete,
     "scfa_replace",
     "scfa_why_it_stays",
     {"why", "${folder}", "${to}"},
     "a name proves nothing: somebody's own file would be replaced"},
    {"tools/release/linux/scfa-launch",
     "",
     "sh",
     {"$old/$0;", "${old##*/}", "*[!0-9-]*)"},
     "a folder of somebody else's beside the init folders would be deleted"},
    {kDelete,
     "scfa_marked",
     "string",
     {"FIND", "*Folder: ${real}*"},
     "a copied folder would be deleted with what somebody keeps in it"},
    {kDelete,
     "_scfa_is_of_checkout",
     "if",
     {"CACHEFILE_DIR", "STREQUAL", "build"},
     "a copied build folder would be deleted with what somebody keeps in it"},
    {kDelete,
     "scfa_make_room",
     "_scfa_why_elsewhere",
     {"elsewhere", "${folder}", "${path}"},
     "through a link, files of another folder would get other names"},
    {kDisk,
     "scfa_list_checkout",
     "set_property",
     {"SCFA_ASIDE"},
     "nobody would know of what was put aside, and it would stay for good"},

    // ---- What nobody can make again ----
    {kDisk,
     "scfa_keep_crash_reports",
     "set",
     {"place", "${folder}/${SCFA_GAME}"},
     "the game writes its crash reports beside itself, on Windows in src/ of the build folder: they would go with it"},

    // ---- The preview is what will be deleted ----
    {kDisk,
     "scfa_clean_listed",
     "get_property",
     {"files", "SCFA_LISTED_FILES"},
     "what is deleted has to be the list that the user saw"},
    {kDisk,
     "scfa_clean_listed",
     "scfa_remove_or_tell",
     {"${files}"},
     "what is deleted has to be the list that the user saw"},
    {kDisk,
     "scfa_delete_entries",
     "get_property",
     {"entries", "SCFA_LISTED_ENTRIES"},
     "what is deleted has to be the list that the user saw"},
    {kDisk, "scfa_clean_listed", "if", {"NOT", "SCFA_DRY_RUN"}, "--dry-run only shows what would go"},
    {kDisk,
     "scfa_clean_listed",
     "set",
     {"ask", "$ENV{SCFA_DOUBLE_CLICK}"},
     "after a double click nobody has seen yet what would be deleted"},
    {"cmake/launch/commands/clean/all.cmake",
     "scfa_clean_all",
     "scfa_list_cache",
     {"unused"},
     "everyday cleaning would delete what the other checkouts use"},
    {"cmake/launch/commands/clean/cache.cmake",
     "scfa_clean_cache",
     "scfa_only_on_purpose",
     {"${given}"},
     "a script or a hand in a hurry would empty the cache of every checkout"},
    {"cmake/launch/commands/clean/cache.cmake",
     "scfa_clean_cache",
     "if",
     {"objects", "IN_LIST", "parts"},
     "one part of the cache would take all compiled code with it"},
  };

  TEST(
    CleanRules,
    NothingThatProtectsFilesIsLeftOut
  )
  {
    ExpectKept([](const Texts& texts) {
      return Missing(texts, kNeeds);
    });
  }

  TEST(
    CleanRules,
    NothingThatProtectsFilesIsLeftOut_FindsEachWord
  )
  {
    ExpectEveryWordCounts(kNeeds);
  }

  const std::vector<Order> kOrders{
    {"cmake/launch/stretch.cmake",
     "scfa_store_points",
     "^scfa_try_lock other",
     "^_scfa_drop_old_points",
     "two checkouts that count the saved points at once would each delete one for the same new point"},
    {"cmake/launch/stretch.cmake",
     "scfa_store_points",
     "^_scfa_drop_old_points",
     R"(^scfa_release_locks \$\{lock\})",
     "another checkout would count the saved points while this one still deletes"},
    {"cmake/launch/commands/test/replays.cmake",
     "scfa_test_replays",
     "^scfa_stretch_fits",
     "^scfa_build_target",
     "somebody would wait for a whole build to learn that the game ends before the stretch"},
    {"cmake/launch/replays.cmake",
     "scfa_play_replays",
     R"(^scfa_run_logged .*--name-points)",
     R"(^scfa_fetch_points)",
     "the points would be looked for by the digests of the run before"},
    {"cmake/launch/commands/check.cmake",
     "scfa_check_part",
     R"(^include \$\{SCFA_CHECKS\}/)",
     "^scfa_unlock",
     "two checks whose parts have another order would wait for each other for good"},
    {"cmake/launch/steps.cmake",
     "scfa_start_game",
     R"(^scfa_try_lock other \$\{playing\})",
     R"(^scfa_release_locks \$\{others\})",
     "`clean` could delete the program between the end of its build and its start"},
    {kDisk,
     "scfa_list_cache",
     "^scfa_lock_holder who",
     "^set_property .*SCFA_LISTED_ENTRIES",
     "an entry that another checkout uses would be on the list"},
    {kDisk,
     "scfa_look_at_build",
     "^scfa_claim who",
     "^scfa_program_in",
     "a build could begin after the look for programs and before the lock"},
    {kDisk, "scfa_clean_listed", "^scfa_confirm_list", "^scfa_remove_or_tell", "it would ask after it has deleted"},
    {kDisk, "scfa_clean_listed", "^scfa_confirm_list", "^scfa_delete_entries", "it would ask after it has deleted"},
    {kDisk,
     "scfa_delete_entries",
     "^scfa_claim who",
     "^scfa_cache_delete",
     "a build that takes the entry at this moment would lose it"},
    {kDisk,
     "scfa_delete_entries",
     "^scfa_cache_is_noted noted",
     "^scfa_cache_delete",
     "a checkout that needs the entry by now would lose it"},
    {kDisk,
     "scfa_clean_listed",
     "^scfa_keep_crash_reports",
     "^scfa_remove_or_tell",
     "the crash reports beside the game would go with its build, and they are all that is known about a crash"},
  };

  TEST(
    CleanRules,
    ItLooksAndAsksBeforeItDeletes
  )
  {
    ExpectKept([](const Texts& texts) {
      return OutOfOrder(texts, kOrders);
    });
  }

  TEST(
    CleanRules,
    ItLooksAndAsksBeforeItDeletes_FindsEachSwap
  )
  {
    ExpectEveryOrderCounts(kOrders);
  }

  const std::vector<Never> kStartFileNevers{
    {R"(cmake/launch/posix-path\.cmake)",
     "file",
     "^(WRITE|CONFIGURE) ",
     R"(cmake/launch/posix-path\.cmake scfa_replace_file)",
     "a stop in the middle would leave the person's shell without its settings",
     "Write it with scfa_replace_file",
     "file(WRITE \"${file}\" \"${rest}\")"},
  };

  const std::vector<Never> kNevers{
    {kCommands, "file", "^(REMOVE|REMOVE_RECURSE) ", kOnePlace, kNoProof, kGoThere, "file(REMOVE \"${SCFA_ROOT}/a\")"},
    {kCommands,
     "file",
     "^RENAME ",
     kOnePlace,
     kNoProof,
     "Use scfa_move, which replaces nothing, or scfa_replace",
     "file(RENAME \"${new}\" \"${SCFA_ROOT}/a\")"},
    {kCommands,
     "scfa_run\\w*|scfa_try\\w*|execute_process",
     R"((^| )(rm|mv|remove|remove_directory|rename|rmdir|unlink|-delete)( |$))",
     "",
     kNoProof,
     kGoThere,
     "scfa_run(\"\" cmake -E rm -rf build)"},
    {R"(launch/.*|scfa(\.cmd)?)",
     "sh",
     "(^| )(rm|rmdir|unlink)( |$)",
     "",
     "the starters only start: `clean` alone deletes",
     "Write it as a command, which can show what it deletes",
     "rm -rf build"},
    {R"(cmake/launch/.*\.cmake)",
     ".*",
     R"((ccache\}? |^)(-C|-c|--clear|--cleanup|--evict-older-than)( |$)|--evict-namespace (?!scfa-re))",
     "",
     "the compiler cache also holds what the user's other projects compiled",
     "Delete with `--evict-namespace scfa-re`",
     "scfa_run(\"\" \"${ccache}\" --clear)"},
    {R"(cmake/launch/.*\.cmake)",
     "set_property",
     "SCFA_LISTED_FILES",
     R"(cmake/launch/disk\.cmake scfa_list_file)",
     "scfa_list_file leaves out what somebody uses and shows what it adds. Anything else would go unseen",
     "Call scfa_list_file",
     "set_property(GLOBAL APPEND PROPERTY SCFA_LISTED_FILES src)"},
    {R"(cmake/launch/.*\.cmake)",
     "set_property",
     "SCFA_LISTED_ENTRIES",
     R"(cmake/launch/disk\.cmake scfa_list_cache)",
     "scfa_list_cache leaves out what another checkout uses and shows what it adds. Anything else would go unseen",
     "Let scfa_list_cache add it",
     "set_property(GLOBAL APPEND PROPERTY SCFA_LISTED_ENTRIES built)"},
    {R"((cmake/launch|launch)/.*)",
     ".*",
     "macos-client",
     "",
     "build/macos-client is a build folder that developers make by hand and play from",
     "Work in the folder of a preset of the commands",
     "scfa_list_file(build/macos-client \"\")"},
  };

  /**
   * It runs without the commands' own files. What it deletes has a name that it has just made up, or that says so
   * itself.
   */
  const std::vector<Never> kLinuxLauncher{
    {"tools/release/linux/scfa-launch",
     "sh",
     R"((^| )(rmdir|rm -rf) (?!(\$new|\$\{init:\?\}/\$\{new##\*/\}|\$old);?( |$)))",
     "",
     kNoProof,
     "Delete only what this start made, or what has the mark",
     "\nrm -rf $folder\n"},
  };

  TEST(
    CleanRules,
    NothingElseDeletes
  )
  {
    ExpectKept([](const Texts& texts) {
      return Found(texts, kNevers);
    });
    ExpectKept([](const Texts& texts) {
      return Found(texts, kLinuxLauncher);
    });
  }

  TEST(
    CleanRules,
    AStartFileIsNeverHalfWritten
  )
  {
    ExpectKept([](const Texts& texts) {
      return Found(texts, kStartFileNevers);
    });
  }

  TEST(
    CleanRules,
    AStartFileIsNeverHalfWritten_FindsOneThatIs
  )
  {
    ExpectEachIsFound(kStartFileNevers, "cmake/launch/posix-path.cmake");
  }

  TEST(
    CleanRules,
    NothingElseDeletes_FindsEachWay
  )
  {
    std::vector<Never> cmake = kNevers;
    std::erase_if(cmake, [](const Never& never) {
      return std::string(never.command) == "sh";
    });
    ExpectEachIsFound(cmake, "cmake/launch/change.cmake");
    ExpectEachIsFound(kLinuxLauncher, "tools/release/linux/scfa-launch");
    ExpectFound([](const Texts& texts) {
      return Found(texts, kNevers);
    }, Planted(Checkout(), "scfa", "", "\nrm -rf build\n"), "scfa", "rm");
  }

  /**
   * A build preset with a name of the commands builds in a folder of the commands, which `clean` deletes.
   */
  Breaches FoldersThatAreNotOurs(
    const Texts& texts
  )
  {
    static const std::regex ours(kOurPresets);
    const Presets presets(texts);
    Breaches breaches;
    const auto* const builds = presets.json.Get("buildPresets");
    if (builds == nullptr) {
      return {{kPresets, 1, "no buildPresets", "`clean` finds the folders by them", "Keep them in this file"}};
    }
    for (const auto& build : builds->items) {
      const std::string name = build.String("name");
      const std::string folder = build.String("configurePreset");
      if (!std::regex_match(name, ours)) {
        continue;
      }
      if (!presets.launch.contains(folder)) {
        breaches.push_back(
          {kPresets,
           presets.LineOf(name),
           name + " builds in the folder of " + folder,
           "`scfa clean` deletes the folder of every preset <system>-<architecture>-<profile>, "
           "and this one is a folder that developers make by hand",
           "Give it a configure preset of its own that inherits launch-base, or another name"}
        );
      }
      for (const std::string& each : presets.MadeOf(folder)) {
        const auto preset = presets.byName.find(each);
        const std::string place = preset == presets.byName.end() ? "" : preset->second.String("binaryDir");
        if (!place.empty() && place != "${sourceDir}/build/${presetName}") {
          breaches.push_back(
            {kPresets,
             presets.LineOf(each),
             each + " builds in " + place,
             "`scfa clean` looks in build/<name of the preset>, so this folder would stay, "
             "and nobody would look who uses it",
             "Leave binaryDir at ${sourceDir}/build/${presetName}"}
          );
        }
      }
    }
    return breaches;
  }

  TEST(
    CleanRules,
    TheCommandsBuildInFoldersOfTheirOwn
  )
  {
    ExpectKept(FoldersThatAreNotOurs);
  }

  TEST(
    CleanRules,
    TheCommandsBuildInFoldersOfTheirOwn_FindsBothMistakes
  )
  {
    const auto plant = [](const std::string& from, const std::string& to, const std::string& part) {
      ExpectFound(FoldersThatAreNotOurs, Planted(Checkout(), kPresets, from, to), kPresets, part);
    };
    plant(
      "\"configurePreset\": \"macos-arm64-debug\"",
      "\"configurePreset\": \"macos-clang-arm64-debug\"",
      "in the folder of macos-clang-arm64-debug"
    );
    plant("\"name\": \"launch-base\",", "\"name\": \"launch-base\", \"binaryDir\": \"/tmp/x\",", "/tmp/x");
  }

  /**
   * `clean` knows each folder below tmp/ that a command or a preset fills.
   */
  Breaches FoldersThatStay(
    const Texts& texts
  )
  {
    std::set<std::string> known{"locks"}; // small, and a lock that is deleted is a lock that two have
    for (const Command& command : CommandsOf(texts, R"(cmake/launch/disk\.cmake)")) {
      if (command.function == "scfa_list_checkout" && command.name == "foreach") {
        for (const Word& word : command.words) {
          known.insert(word.text);
        }
      }
    }
    static const std::regex folder(R"((^|[/ "])tmp/([a-z][a-z0-9-]*))");
    Breaches breaches;
    const auto look =
      [&](const std::string& file, const std::string& text, const std::function<int(std::size_t)>& line) {
      for (std::sregex_iterator it(text.begin(), text.end(), folder), end; it != end; ++it) {
        if (!known.contains((*it)[2].str())) {
          breaches.push_back(
            {file,
             line(static_cast<std::size_t>(it->position())),
             "tmp/" + (*it)[2].str() + " is no folder that `clean` knows",
             "what a command leaves there stays forever and fills the disk",
             "Add its name to the foreach in scfa_list_checkout, cmake/launch/disk.cmake, and lock it "
             "with scfa_lock(tmp/<name>) while the command works in it"}
          );
        }
      }
    };
    for (const Command& command : CommandsOf(texts, R"(cmake/launch/.*\.cmake)")) {
      for (const Word& word : command.words) {
        look(command.file, word.text, [&](std::size_t) {
          return command.line;
        });
      }
    }
    if (const auto presets = texts.find(kPresets); presets != texts.end()) {
      const std::string& all = presets->second;
      const std::regex name("\"name\": \"" + std::string(kOurPresets) + "\"");
      for (std::sregex_iterator it(all.begin(), all.end(), name), end; it != end; ++it) {
        const auto begin = static_cast<std::size_t>(it->position());
        const std::size_t next = all.find("\"name\"", begin + 1);
        look(kPresets, all.substr(begin, next - begin), [&](const std::size_t at) {
          return LineAt(all, begin + at);
        });
      }
    }
    return breaches;
  }

  TEST(
    CleanRules,
    KnowsEveryFolderThatACommandFills
  )
  {
    ExpectKept(FoldersThatStay);
  }

  TEST(
    CleanRules,
    KnowsEveryFolderThatACommandFills_FindsANewOne
  )
  {
    ExpectFound(FoldersThatStay, Planted(Checkout(), kReplays, "", "\nset(more tmp/new)\n"), kReplays, "tmp/new");
    ExpectFound(FoldersThatStay, Planted(Checkout(), kPresets, "tmp/coverage", "tmp/lines"), kPresets, "tmp/lines");
  }
} // namespace
