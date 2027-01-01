// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The declarative interface layer (data/scfa/modules/lua/ui/core/ui.lua): what a build does in which order.

#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaUiKit : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        steps = ''
        -- A control notes when each of its edges is set.
        local function Control(name)
          local control = {}
          for _, edge in { 'Left', 'Top', 'Right', 'Bottom', 'Width', 'Height' } do
            local key = edge
            control[key] = setmetatable({ Set = function() steps = steps .. name .. '.' .. key .. ' ' end },
              { __call = function() return 0 end })
          end
          control.SetText = function() steps = steps .. name .. ':text ' end
          control.SetItems = function(self, items) steps = steps .. name .. ':' .. table.getn(items) .. ' items ' end
          return control
        end
        local helpers = {}
        for _, edge in { 'Left', 'Top', 'Right', 'Bottom' } do
          local key = edge
          helpers['At' .. key .. 'In'] = function(control) control[key]:Set() end
        end
        local files = {
          ['/lua/maui/layouthelpers.lua'] = helpers,
          ['/scfa/modules/lua/ui/launcher/theme.lua'] = { Colors = {}, Scale = function(n) return n end,
            Paragraph = function() return Control('question') end,
            Button = function() return Control('yes') end },
          ['/scfa/modules/lua/ui/launcher/widgets.lua'] = { VirtualList = function() return Control('list') end },
        }
        function import(path) return files[path] or {} end
      )");
      LoadModule("kit", std::string(SCFA_LAUNCHER_LUA_DIR) + "/../core/ui.lua");
    }
  };

  /**
   * A list paints as many rows as its height holds: painted while its edges were still open, it failed the whole
   * dialog. It may stand between the text before it and a button made after it.
   */
  TEST_F(
    LuaUiKit,
    AListGetsItsItemsOnceEveryNodeIsPlaced
  )
  {
    Run(R"(kit.Build({}, {
      { 'paragraph', id = 'question', text = 'Get them?', at = { left = 1, right = 1, top = 1 } },
      { 'list', id = 'list', items = { 1, 2 }, at = { left = 1, right = 1, below = 'question', bottomAbove = 'yes' } },
      { 'button', id = 'yes', at = { right = 1, bottom = 1 } },
    }))");
    EXPECT_EQ(
      Str("return steps"),
      "question.Left question.Top question.Right question:text list.Left list.Top list.Right list.Bottom "
      "yes.Right yes.Bottom list:2 items "
    );
  }
} // namespace
