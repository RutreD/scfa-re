// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The launcher's notice that the processor draws the picture (data/scfa/modules/lua/ui/launcher/softwarerenderer.lua),
// without the launcher: when it comes, that it comes once, and what it says.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaLauncherSoftwareRenderer : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      const std::string path = std::string(SCFA_LAUNCHER_LUA_DIR) + "/softwarerenderer.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
      LoadLauncherLang();
      Run(R"(
        profile, saves = {}, 0
        function SavePreferences() saves = saves + 1 end
        local modules = {
          ['/scfa/modules/lua/ui/launcher/lang.lua'] = launcherLang,
          ['/lua/user/prefs.lua'] = {
            GetFromCurrentProfile = function(key) return profile[key] end,
            SetToCurrentProfile = function(key, value) profile[key] = value end,
          },
          ['/scfa/modules/lua/ui/launcher/widgets.lua'] = {
            Message = function(root, title, text) message = { root = root, title = title, text = text } end,
          },
        }
        function import(path) return modules[path] end
        api, gpu = 'vulkan', { software = true }
        function GetRenderFeatures() return { api = api, gpu = gpu, features = {} } end
        launcher = { root = 'root', notify = {} }
        function launcher.notify:Add(kind, title, text, action)
          notices = (notices or 0) + 1
          notice = { kind = kind, title = title, text = text, action = action }
        end)");
      Run(source);
    }
  };
} // namespace

TEST_F(
  LuaLauncherSoftwareRenderer,
  SaysItOnceAndExplainsItOnAClick
)
{
  EXPECT_TRUE(Bool("return Tell(launcher)"));
  EXPECT_EQ(Str("return notice.title"), "The processor draws the picture");
  EXPECT_EQ(Num("return saves"), 1.0); // kept at once: a player may end so slow a game the hard way
  EXPECT_TRUE(Bool("return message == nil"));
  Run("notice.action()");
  EXPECT_EQ(Str("return message.root .. message.title"), "rootThe processor draws the picture");
  EXPECT_TRUE(Bool("return string.find(message.text, 'no graphics card with a Vulkan driver', 1, true) ~= nil"));
  // The launcher is built again after a game, and the game started again.
  EXPECT_FALSE(Bool("return Tell(launcher)"));
  EXPECT_EQ(Num("return notices"), 1.0);
  EXPECT_EQ(Num("return saves"), 1.0);
}

TEST_F(
  LuaLauncherSoftwareRenderer,
  SaysItAgainWhenADriverIsLost
)
{
  Run("Tell(launcher) gpu = { software = false }");
  EXPECT_FALSE(Bool("return Tell(launcher)"));
  Run("gpu = { software = true } api = 'd3d11'");
  EXPECT_TRUE(Bool("return Tell(launcher)"));
  Run("notice.action()");
  EXPECT_TRUE(Bool("return string.find(message.text, 'no graphics card with a Direct3D driver', 1, true) ~= nil"));
}

TEST_F(
  LuaLauncherSoftwareRenderer,
  IsQuietOnAGraphicsCardAndBeforeThereIsADevice
)
{
  Run("gpu = { software = false }");
  EXPECT_FALSE(Bool("return Tell(launcher)"));
  Run("gpu = nil");
  EXPECT_FALSE(Bool("return Tell(launcher)"));
  Run("GetRenderFeatures = nil");
  EXPECT_FALSE(Bool("return Tell(launcher)"));
  EXPECT_TRUE(Bool("return notices == nil and saves == 0 and next(profile) == nil"));
}
