// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The Graphics API entry of Options > Video (data/scfa/lua/options/options.lua, issue #1184): it shows the renderers
// the build has, and is not there when there is one. The hook runs after a stand-in for FAF's options.lua.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaRendererOption : public scfa_lua_tests::LuaFixture
  {
  protected:
    /**
     * Runs the hook on a Video tab with `items`, in a build whose renderers are `renderers` (Lua tables).
     */
    void Load(
      const std::string& renderers,
      const std::string& items
    )
    {
      std::ifstream in(std::string(SCFA_HOOK_LUA_DIR) + "/options/options.lua", std::ios::binary);
      ASSERT_TRUE(in.good());
      const std::string hook{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
      Run(
        "function import() return setmetatable({}, { __index = function() return function() end end }) end\n"
        "function ConExecute() end\n"
        "function GetPreference() end\n" // no profile
        "function ScfaRenderers() return " +
        renderers + " end\noptions = { video = { items = " + items +
        " }, gameplay = { items = {} }, ui = { items = {} } }\n" + hook + R"(
        function Find(key)
          for index, item in options.video.items do
            if item.key == key then return item, index end
          end
        end
        function States()
          local item, text = Find('graphics_api'), ''
          for _, state in item and item.custom.states or {} do text = text .. state.key .. ' ' end
          return text
        end)"
      );
    }
  };

  constexpr const char* kFafs = R"({ { key = 'vsync' }, { key = 'graphics_api', custom = { states = {
    { text = 'a', key = 'auto' }, { text = 'b', key = 'd3d9' }, { text = 'c', key = 'd3d12' } } } } })";

  TEST_F(
    LuaRendererOption,
    WindowsOffersAllOfItsRenderers
  )
  {
    Load("{ 'd3d9', 'd3d11', 'd3d12', 'vulkan' }", "{ { key = 'vsync' } }");
    EXPECT_EQ(Str("return States()"), "auto d3d9 d3d11 d3d12 vulkan ");
  }

  TEST_F(
    LuaRendererOption,
    ASystemWithOneRendererHasNoEntryAndKeepsTheCard
  )
  {
    Load("{ 'vulkan' }", "{ { key = 'vsync' } }");
    EXPECT_EQ(Str("return States()"), "");
    EXPECT_TRUE(
      Bool("local _, vsync = Find('vsync') local _, card = Find('graphics_adapter') return card == vsync + 1")
    );
  }

  TEST_F(
    LuaRendererOption,
    FafsOwnEntryIsCutTheSameWay
  )
  {
    Load("{ 'd3d9', 'vulkan' }", kFafs);
    EXPECT_EQ(Str("return States()"), "auto d3d9 ");
  }

  TEST_F(
    LuaRendererOption,
    FafsOwnEntryIsLeftOutToo
  )
  {
    Load("{ 'vulkan' }", kFafs);
    EXPECT_FALSE(Bool("return Find('graphics_api') ~= nil"));
  }
} // namespace
