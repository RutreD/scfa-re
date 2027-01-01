// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The way back into a match after a crash (data/scfa/modules/lua/ui/launcher/returnmatch.lua) with stand-ins for its
// controls: one question that takes the crash's report along, asked once in a run, the ordinary notice when there is
// nothing to return to, what each stage says, and the words for the seat.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaLauncherReturnMatch : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      std::ifstream in(std::string(SCFA_LAUNCHER_LUA_DIR) + "/returnmatch.lua", std::ios::binary);
      ASSERT_TRUE(in.good());
      const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
      LoadLauncherLang();
      Run(R"(
        function LOG() end
        function WARN(text) error(text) end
        local function Edge()
          return setmetatable({ Set = function() end }, { __call = function() return 0 end })
        end
        function Control(fields)
          fields = fields or {}
          for _, edge in { 'Left', 'Right', 'Top', 'Bottom', 'Width', 'Height', 'Depth' } do fields[edge] = Edge() end
          return setmetatable(fields, { __index = function(_, key) return string.find(key, '^%u') and function() end or nil end })
        end
        local function Labelled() return Control({ text = '', SetText = function(self, t) self.text = t end }) end
        local function Label() return Labelled() end
        Theme = { Colors = { good = 'good', warn = 'warn', bad = 'bad', muted = 'muted', text = 'text' },
          Scale = function(n) return n end, Low = function() return false end,
          SetColor = function(label, c) label.color = c end, SetText = function(label, t) label.text = t end,
          Cell = Label, Text = Label, Paragraph = Label, Panel = function() return Control() end,
          Loader = function() return Control() end,
          Button = function(p, label, click) return Control({ label = label, click = click }) end,
          Checkbox = function(p, label) return Control({ label = label, on = false,
            SetOn = function(self, on) self.on = on end }) end }
        modals = 0
        modules = {
          ['/scfa/modules/lua/ui/launcher/lang.lua'] = launcherLang,
          ['/scfa/modules/lua/ui/launcher/theme.lua'] = Theme,
          ['/scfa/modules/lua/ui/launcher/widgets.lua'] = {
            MapTitle = function(map) return map end, MapPicture = function() end,
            OpenModals = function() return modals end,
            Modal = function()
              modals = modals + 1
              cover = Control({ panel = Control(), Destroy = function(self)
                if not self.gone then self.gone = true modals = modals - 1 end end })
              return cover
            end },
          ['/scfa/modules/lua/ui/launcher/bugreport.lua'] = {
            CrashToOffer = function() return crash end,
            MarkOffered = function(stamp) offered = stamp crash = nil end,
            SendCrash = function(launcher, info) sent = info.crash return true end,
            OfferCrash = function() if crash then noticed = crash.crash crash = nil end end },
          ['/scfa/modules/lua/ui/core/ui.lua'] = { Dialog = function(root, spec)
            dialog = { Destroy = function() end }
            for _, child in spec.children do if child[1] == 'button' then dialog[child.label] = child.onClick end end
            return dialog end },
          ['/lua/maui/layouthelpers.lua'] = Control(),
          ['/lua/maui/group.lua'] = { Group = function() return Control() end },
        }
        launcherLang.EngineSays = function(text) return text end
        function import(path) return assert(modules[path], path) end
        now = 100
        function GetSystemTimeSeconds() return now end
        front = {}
        function SetFrontEndData(k, v) front[k] = v end
        function GetFrontEndData(k) return front[k] end
        function IsDestroyed(control) return control.gone == true end
        status = { login = 'Jane', match = 'idle', matchMessage = '' }
        function FafOnline_Status() return status end
        match = nil
        function FafOnline_RunningMatch() return match end
        function FafOnline_PutRunningMatch() put = true match.ask = false end
        function FafOnline_GiveUpRunningMatch() gaveUp = true match = nil end
        function NewMatch(fields)
          local made = { kind = 'server', key = 'ru-1/5', title = 'Seton', map = 'm', ask = true, stage = 'waiting', why = '',
            secondsLeft = 272, gameSeconds = 872, host = 'ru-1', players = {
              { name = 'Jane', lost = true, gone = false },
              { name = 'Kaz', lost = false, gone = false },
              { name = 'Bob', lost = false, gone = true } } }
          for k, v in fields or {} do made[k] = v end
          return made
        end
        function NewLauncher()
          launcher = { root = Control(), notify = { Add = function(self, kind, title, text) notice = title .. '/' .. text end },
            Refresh = function(self) Follow(self, status) end,
            ReturnToMatch = function() returned = true end, Replays = function() replays = true end }
          Begin(launcher)
          return launcher
        end
      )");
      Run(source);
      Run("NewLauncher()");
    }
  };

  TEST_F(
    LuaLauncherReturnMatch,
    OneQuestionTakesTheCrashReportAlong
  )
  {
    Run(R"(
      crash = { crash = '20261229_101112' }
      match = NewMatch({ stage = 'checking', ask = false, secondsLeft = false })
      now = 110 launcher:Refresh()
      assert(not cover and not noticed, 'nothing is known yet: neither the question nor the notice')
      assert(launcher.leftKey == 'ru-1/5' and not launcher.leftMatch)
      match = NewMatch()
      launcher:Refresh()
      assert(cover.which == 'ask' and cover.report.on and cover.buttons.main.label == 'Return to the game')
      assert(launcher.leftMatch == match and not noticed)
      cover.buttons.main.click()
      assert(returned and offered == '20261229_101112' and sent == '20261229_101112' and cover.gone)
      launcher:Refresh()
      assert(modals == 0 and not noticed, 'asked and reported once')
      -- The front end is built again (the menu battle, a window's size): still not asked again.
      NewLauncher() now = 200 launcher:Refresh()
      assert(modals == 0 and launcher.leftMatch, 'only the bar and the entry')
    )");
  }

  TEST_F(
    LuaLauncherReturnMatch,
    NotNowKeepsTheMatchAndAnUntickedReportStays
  )
  {
    Run(R"(
      crash = { crash = 'x' }
      match = NewMatch() launcher:Refresh()
      cover.report.on = false
      cover.Close()
      assert(put and not returned and not gaveUp and not sent and offered == 'x')
      launcher:Refresh()
      assert(modals == 0 and launcher.leftMatch == match)
    )");
  }

  TEST_F(
    LuaLauncherReturnMatch,
    GivingUpIsAskedAboutFirst
  )
  {
    Run(R"(
      match = NewMatch() launcher:Refresh()
      assert(cover.report == nil, 'no crash record, no report')
      cover.buttons.giveUp.click()
      dialog['Keep it']()
      assert(not gaveUp and modals == 1)
      cover.buttons.giveUp.click()
      dialog['Give up']()
      assert(gaveUp and modals == 0 and not launcher.leftMatch and not launcher.leftKey)
    )");
  }

  TEST_F(
    LuaLauncherReturnMatch,
    ACrashWithoutAMatchIsTheOrdinaryNotice
  )
  {
    Run(R"(
      crash = { crash = 'x' }
      now = 101 launcher:Refresh() assert(not noticed, 'the match may still turn up')
      now = 104 launcher:Refresh() assert(noticed == 'x' and not cover)
      -- Servers that never answer hold the notice back for half a minute at most.
      noticed = nil crash = { crash = 'y' }
      match = NewMatch({ stage = 'checking', ask = false })
      NewLauncher() now = 120 launcher:Refresh() assert(not noticed)
      now = 140 launcher:Refresh() assert(noticed == 'y')
    )");
  }

  TEST_F(
    LuaLauncherReturnMatch,
    AMatchThatWentOnSaysWhyAndIsForgotten
  )
  {
    Run(R"(
      crash = { crash = 'x' }
      match = NewMatch({ stage = 'ended', why = 'It ended while you were away.', secondsLeft = false })
      launcher:Refresh()
      assert(cover.which == 'ended' and cover.buttons.main.label == 'Open replays' and not cover.report)
      assert(not launcher.leftMatch and not launcher.leftKey)
      now = 104 launcher:Refresh() assert(noticed == 'x', 'the crash is still told, on its own')
      cover.buttons.main.click()
      assert(gaveUp and replays and modals == 0)
      gaveUp = false
      match = NewMatch({ kind = 'peers', key = '7', stage = 'refused', why = 'no' })
      launcher:Refresh()
      assert(cover.which == 'refused' and not cover.buttons.main, 'no live stream in this engine')
      local vote = Said(NewMatch({ kind = 'peers', key = '7', stage = 'refused',
        why = 'A player voted to eject you, so you cannot take your seat back.' }))
      assert(vote.note == '', 'a vote is not about the engine')
      local old = Said(NewMatch({ kind = 'peers', key = '7', stage = 'refused',
        why = "You can't come back to this match: a player has the original game or another version, or the match " ..
          "hadn't started for everyone yet." }))
      assert(old.note ~= '', 'the rule for somebody on another engine')
      cover.Close() assert(gaveUp)
    )");
  }

  TEST_F(
    LuaLauncherReturnMatch,
    TheQuestionFollowsTheMatch
  )
  {
    Run(R"(
      match = NewMatch() launcher:Refresh()
      local question = cover
      match = NewMatch({ stage = 'ended', why = 'It ended while you were away.' })
      launcher:Refresh()
      assert(question.gone and cover ~= question and cover.which == 'ended')
      cover.Close()
      match = NewMatch({ stage = 'returning', ask = false })
      launcher:Refresh()
      assert(cover.which == 'returning' and cover.buttons.close.label == 'Hide')
      cover.Close() launcher:Refresh()
      assert(modals == 0 and match, 'hidden, and nothing given up')
      -- The return failed: the seat waits, and the player hears why.
      status.match, status.matchMessage = 'failed', 'timeout'
      match = NewMatch({ ask = false }) launcher:Refresh()
      assert(notice == 'Could not return to the game/timeout', notice)
      assert(modals == 0 and launcher.leftMatch)
    )");
  }

  TEST_F(
    LuaLauncherReturnMatch,
    TheQuestionCountsDownAndIsNoOfferOnceTheTimeRanOut
  )
  {
    Run(R"(
      match = NewMatch() launcher:Refresh()
      local question = cover
      match = NewMatch({ secondsLeft = 0 }) launcher:Refresh()
      assert(question.gone and cover.which == 'late' and not cover.buttons.main and not cover.buttons.giveUp)
      cover.Close()
      assert(gaveUp and not launcher.leftMatch and modals == 0)
    )");
  }

  TEST_F(
    LuaLauncherReturnMatch,
    NothingIsAskedOverAnotherWindowOrOnTheWayElsewhere
  )
  {
    Run(R"(
      match = NewMatch()
      modals = 1 launcher:Refresh() assert(not cover)
      modals = 0 launcher.resume = { kind = 'return' } launcher:Refresh() assert(not cover)
      launcher.resume = false launcher.hosted = true launcher:Refresh() assert(not cover and not launcher.leftMatch)
      launcher.hosted = false launcher:Refresh() assert(cover)
    )");
  }

  TEST_F(
    LuaLauncherReturnMatch,
    TheSeatsWordsAndColours
  )
  {
    Run(R"(
      local function Is(fields, words, color)
        local said, shade = SeatText(NewMatch(fields))
        assert(said == words and shade == color, said .. ' ' .. shade)
      end
      Is({}, 'Waits for you for 4 more minutes', 'good') -- 4:32
      Is({ secondsLeft = 119 }, 'Waits for you for 1 more minute', 'good')
      Is({ secondsLeft = 59.2 }, 'Waits for you for 60 more seconds', 'warn')
      Is({ secondsLeft = 20 }, 'Waits for you for 20 more seconds', 'bad')
      Is({ secondsLeft = 0.4 }, 'Waits for you for 1 more second', 'bad')
      Is({ secondsLeft = 0 }, 'The time to return has run out', 'bad')
      Is({ secondsLeft = false }, 'Still running', 'muted') -- an older server doesn't say
      -- Between players: the others' own limit, before which they can vote the player out.
      Is({ kind = 'peers', secondsLeft = 95 }, 'Waits for you for up to 2 more minutes', 'good')
      Is({ kind = 'peers', secondsLeft = 48 }, 'Waits for you for up to 48 more seconds', 'warn')
      Is({ kind = 'peers', secondsLeft = 0 }, 'The time to return has run out', 'bad')
      assert(CanReturn(NewMatch()) and CanReturn(NewMatch({ secondsLeft = false })))
      assert(not CanReturn(NewMatch({ secondsLeft = 0 })) and not CanReturn(NewMatch({ stage = 'returning' })))
      assert(Clock(4000) == '1:06:40' and Clock(5) == '0:05')
      assert(StillPlaying(NewMatch()) == 1, 'not the player or who left')
      assert(StillPlaying(NewMatch({ players = {} })) == nil)
      local lines = DetailLines(NewMatch())
      assert(lines[1][2] == '14:32' and lines[3][2] == 'You dropped' and lines[5][2] == 'Left the game')
      -- Custom games has the first ones beside the map.
      modules['/scfa/modules/lua/ui/launcher/gamecards.lua'] = { ModName = function(id) return id end }
      lines = DetailLines(NewMatch(), true)
      assert(table.getn(lines) == 3 and lines[1][2] == 'You dropped')
      local facts = Facts(NewMatch())
      assert(facts[1][2] == '14:32' and facts[2][2] == '3' and facts[3][2] == 'faf' and facts[4][2] == 'ru-1')
      facts = Facts(NewMatch({ kind = 'peers', host = false, players = {}, featuredMod = 'coop' }))
      assert(facts[2][2] == '-' and facts[3][2] == 'coop' and facts[4][1] == '' and facts[4][2] == '')
      local item = Item(NewMatch({ title = '' }))
      assert(item.key == 'left:ru-1/5' and item.title == 'm' and item.source == 'server')
    )");
  }
} // namespace
