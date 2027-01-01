// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The launcher's Share to phone page (data/scfa/modules/lua/ui/launcher/phonepage.lua) without the launcher: how far
// it says a transfer is.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaLauncherPhonePage : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      const std::string path = std::string(SCFA_LAUNCHER_LUA_DIR) + "/phonepage.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
      LoadLauncherLang();
      Run(
        R"(
        function import(path)
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          if path == '/scfa/modules/lua/ui/launcher/theme.lua' then
            return { Colors = {}, Scale = function(n) return n end }
          end
          if path == '/scfa/modules/lua/ui/launcher/downloads.lua' then return { Bytes = tostring } end
          return {}
        end
        function Shown(state) local moved, total, text = Progress(state) return moved .. ' ' .. total .. ' ' .. text end)"
      );
      Run(source);
    }
  };

  TEST_F(
    LuaLauncherPhonePage,
    AResumedTransferShowsOnlyWhatWasLeftOfIt
  )
  {
    // The first try sent 700 of 1000; the second one has the other 300 to bring and sent 60 of them.
    EXPECT_EQ(
      Str("return Shown({ hasPlan = true, plannedTotal = 300, plannedSent = 60, sent = 760, total = 1000 })"),
      "60 300 60 / 300"
    );
    // A piece sent twice doesn't bring it past its end.
    EXPECT_EQ(
      Str("return Shown({ hasPlan = true, plannedTotal = 300, plannedSent = 310, sent = 1010, total = 1000 })"),
      "310 300 300 / 300"
    );
  }

  TEST_F(
    LuaLauncherPhonePage,
    WithoutAPlanAllFilesAndAllBytesCount
  )
  {
    EXPECT_EQ(Str("return Shown({ hasPlan = false, plannedTotal = 0, sent = 5, total = 1000 })"), "5 1000 5 / 1000");
    EXPECT_EQ(Str("return Shown({})"), "0 0 0");
  }
} // namespace
