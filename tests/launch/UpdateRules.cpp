// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// `scfa update` changes what people work on and play with: their checkout, their mods, the game's settings.
// Nothing of theirs is lost by it, whatever goes wrong.
#include "Rules.h"

namespace
{
  using namespace rules;

  constexpr const char* kUpdate = "cmake/launch/commands/update.cmake";

  constexpr const char* kIgnored = "git would write over a file that it ignores here and that the new code has, though "
                                   "it can be somebody's only copy";

  const std::vector<Need> kNeeds{
    {kUpdate, "scfa_update_engine", "set", {"checkout", "--no-overwrite-ignore", "--detach", "${commit}"}, kIgnored},
    {kUpdate, "scfa_update_engine", "set", {"merge", "--ff-only", "--no-overwrite-ignore", "${commit}"}, kIgnored},
    {kUpdate,
     "scfa_find_vault",
     "if",
     {"NOT", "status", "EQUAL", "0"},
     "a vault that the launcher could not name would be passed over without a word"},
    {kUpdate,
     "scfa_find_vault",
     "file",
     {"REAL_PATH", "${vault}/mods"},
     "behind a link to another disk no folder can be renamed into its place, so no mod would ever update"},
    {kUpdate,
     "scfa_update_mods",
     "if",
     {"NOT", "folders"},
     "a vault without a mod that was found would look up to date"},
    {kUpdate,
     "scfa_update_mods",
     "elseif",
     {"version", "NOT", "MATCHES", "^[0-9]+$"},
     "version 1.5 would be taken for 1, and an older mod for a newer one"},
    {kUpdate,
     "scfa_unpack_mod",
     "set",
     {"tar", "LC_ALL=C.UTF-8"},
     "in a plain locale tar cannot name a file outside of ASCII, and such a mod would never update"},
    {kUpdate,
     "scfa_own_work",
     "scfa_ask_git",
     {"status", "changes", "--porcelain", "--untracked-files=no"},
     "changes that are not committed would be carried into another version, or stop git halfway"},
    {kUpdate,
     "scfa_own_work",
     "if",
     {"branch", "STREQUAL", "master", "NOT"},
     "a branch of the person's own would be left, or moved to another commit"},
    {kUpdate,
     "scfa_own_work",
     "scfa_ask_git",
     {"merge-base", "--is-ancestor", "HEAD", "${master}"},
     "commits that upstream does not have would be left without a name, and git deletes such ones in the end"},
    {kUpdate, "scfa_own_work", "foreach", {"MERGE_HEAD", "rebase-merge"}, "a rebase in the middle would be torn apart"},
    {kUpdate,
     "scfa_update_engine",
     "set",
     {"command", "merge", "--ff-only"},
     "another merge would mix the person's commits with upstream's"},
    {kUpdate,
     "scfa_update_engine",
     "scfa_look_at_build",
     {"user"},
     "a build that runs would compile half of one version and half of the other"},
    {kUpdate,
     "scfa_update_mods",
     "if",
     {"IS_SYMLINK", "EXISTS", "${mods}/${folder}/.git"},
     "a mod that somebody works on would be replaced"},
    {kUpdate,
     "scfa_replace_mod",
     "if",
     {"new_name", "new_version", "uid", "STREQUAL", "MATCHES"},
     "another mod, or none, would take the place of the one that was there"},
    {kUpdate,
     "scfa_unpack_mod",
     "if",
     {"MATCHES", "*\\\\.\\\\.?*"},
     "an archive could write files anywhere in the home folder"},
    {kUpdate, "scfa_unpack_mod", "if", {"MATCHES", "*[lh]*"}, "a link in an archive leads out of the folder too"},
    {kUpdate,
     "scfa_change_selection",
     "if",
     {"after", "STREQUAL", "expected"},
     "the game's settings would be written with other bytes than the uid changed"},
    {kUpdate,
     "scfa_ask_for_mod",
     "file",
     {"DOWNLOAD", "TLS_VERIFY", "ON"},
     "mods have no digest to compare, so who answers must be FAF's server"},
    {kUpdate,
     "scfa_replace_mod",
     "file",
     {"DOWNLOAD", "TLS_VERIFY", "ON"},
     "mods have no digest to compare, so who answers must be FAF's server"},
    {kUpdate,
     "scfa_mod_is_edited",
     "file",
     {"DOWNLOAD", "TLS_VERIFY", "ON"},
     "whoever answers says which files are the player's own, so it must be FAF's server"},
  };

  const std::vector<Order> kOrders{
    {kUpdate,
     "scfa_update_engine",
     "^scfa_own_work why",
     "^scfa_try status",
     "whoever has work of their own here would lose sight of it"},
    {kUpdate,
     "scfa_update_engine",
     "^scfa_ask_git .*cat-file -e .*update\\.cmake",
     "^scfa_try status",
     "from a version without `update` the command does not lead back"},
    {kUpdate, "scfa_update_engine", "^if SCFA_DRY_RUN", "^scfa_try status", "--dry-run would switch the checkout"},
    {kUpdate,
     "scfa_replace_mod",
     "^scfa_unpack_mod",
     "^scfa_swap_mod",
     "the old mod would be gone before the new one is known to be good"},
    {kUpdate,
     "scfa_replace_mod",
     "^scfa_change_selection",
     "^scfa_swap_mod",
     "the mod would no longer be selected in the game"},
    {kUpdate,
     "scfa_swap_mod",
     "^scfa_game_in_use",
     "^scfa_move wrong \\$\\{mods\\}/\\$\\{folder\\}",
     "a game that started during the download would read half of each version"},
    {kUpdate,
     "scfa_swap_mod",
     "^scfa_write_file wrong \\$\\{work\\}/plan",
     "^scfa_move wrong \\$\\{mods\\}/\\$\\{folder\\}",
     "after a stop nobody would know where the old mod belongs"},
    {kUpdate,
     "scfa_update_mods",
     "^scfa_lock_settings",
     "^scfa_take_back",
     "it would take back what another update is in the middle of"},
    {kUpdate,
     "scfa_update_mods",
     "^scfa_why_it_stays",
     "^scfa_take_back",
     "a folder that somebody named like one of an update would be deleted"},
    {"cmake/launch/steps.cmake",
     "scfa_start_game",
     "^scfa_lock_settings",
     "^scfa_try status",
     "the game would read the mods while an update changes them"},
    {kUpdate,
     "scfa_update",
     "^scfa_game_in_use",
     "^scfa_update_engine",
     "a game that runs would lose the files it still reads"},
  };

  const std::vector<Never> kNevers{
    {R"(cmake/launch/.*\.cmake)",
     ".*",
     "FETCH_HEAD",
     "",
     "an editor fetches by itself in the same checkout, and then the name leads to a commit of somebody else",
     "Ask `git ls-remote` for the commit, then fetch it",
     "scfa_ask_git(status master rev-parse FETCH_HEAD)"},
    {R"(cmake/launch/commands/update\.cmake)",
     "scfa_ask_git|scfa_try|scfa_run|execute_process|set",
     "(^| )(--force|-f|--hard|--discard-changes|--autostash|clean|push|-D)( |$)|"
     "^\\w+ (git )?(-c \\S+ )*(stash|rebase)( |$)",
     "",
     "it drops or moves work of the person that git could not bring back",
     "Say what is in the way, and how to do it by hand",
     "scfa_ask_git(status text reset --hard HEAD)"},
    {R"(cmake/launch/commands/update\.cmake)",
     "file|execute_process|scfa_run|scfa_try",
     "(^| )(\\$\\{SCFA_ROOT\\}/)?build/",
     "",
     "the build folders, build/macos-client among them, belong to the builds and to games that are played from them",
     "Leave them to the next build",
     "file(REMOVE_RECURSE \"${SCFA_ROOT}/build/macos-client\")"},
    {R"(cmake/launch/commands/update\.cmake)",
     "file",
     "^(WRITE|APPEND|CONFIGURE|REMOVE|REMOVE_RECURSE) .*\\$\\{SCFA_GAME_SETTINGS\\}( |$)",
     "",
     "a stop in the middle would leave the player without settings",
     "Write a new file beside it, and rename that",
     "file(WRITE \"${SCFA_GAME_SETTINGS}\" x)"},
  };

  TEST(
    UpdateRules,
    NothingThatProtectsPeopleIsLeftOut
  )
  {
    ExpectKept([](const Texts& texts) {
      return Missing(texts, kNeeds);
    });
  }

  TEST(
    UpdateRules,
    NothingThatProtectsPeopleIsLeftOut_FindsEachWord
  )
  {
    ExpectEveryWordCounts(kNeeds);
  }

  TEST(
    UpdateRules,
    ItLooksBeforeItChanges
  )
  {
    ExpectKept([](const Texts& texts) {
      return OutOfOrder(texts, kOrders);
    });
  }

  TEST(
    UpdateRules,
    ItLooksBeforeItChanges_FindsEach
  )
  {
    ExpectEveryOrderCounts(kOrders);
  }

  TEST(
    UpdateRules,
    ItNeverDropsAnything
  )
  {
    ExpectKept([](const Texts& texts) {
      return Found(texts, kNevers);
    });
  }

  TEST(
    UpdateRules,
    ItNeverDropsAnything_FindsEach
  )
  {
    ExpectEachIsFound(kNevers, kUpdate);
  }

  /**
   * The help, the refusal and --dry-run speak of the same parts: the words of one list.
   */
  Breaches PartsWithoutHelpOrFunction(
    const Texts& texts
  )
  {
    Breaches breaches;
    const std::string& text = texts.at(kUpdate);
    std::smatch list;
    if (!std::regex_search(text, list, std::regex(R"(\nset\(SCFA_UPDATE_PARTS ([a-z ]+)\))"))) {
      return {{kUpdate, 1, "has no list SCFA_UPDATE_PARTS", "its parts are read there", "Put the list back"}};
    }
    std::istringstream parts(list[1].str());
    for (std::string part; parts >> part;) {
      const std::string head = text.substr(0, text.find("\n\n"));
      const std::regex help("\n#( Runs:)?  +" + part + "  +\\S");
      if (!text.contains("\nfunction(scfa_update_" + part + ' ') || !std::regex_search(head, help)) {
        breaches.push_back(
          {kUpdate,
           LineAt(text, static_cast<std::size_t>(list.position())),
           "the part " + part + " has no function or no line in the help",
           "whoever names it gets an error of CMake, or never learns of it",
           "Add the function scfa_update_" + part + " and its line behind \"Runs:\""}
        );
      }
    }
    return breaches;
  }

  TEST(
    UpdateRules,
    EachPartHasItsHelpAndItsFunction
  )
  {
    ExpectKept(PartsWithoutHelpOrFunction);
  }

  TEST(
    UpdateRules,
    EachPartHasItsHelpAndItsFunction_FindsAnother
  )
  {
    ExpectFound(
      PartsWithoutHelpOrFunction,
      Planted(Checkout(), kUpdate, "SCFA_UPDATE_PARTS engine mods", "SCFA_UPDATE_PARTS engine mods maps"),
      kUpdate,
      "the part maps"
    );
  }
} // namespace
