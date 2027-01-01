// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The launcher's bug report dialog (data/scfa/modules/lua/ui/launcher/bugreport.lua) with stand-ins for its controls:
// when it can be sent, what goes along, what the player reads when it went, failed or was only saved, and the notice
// after a crash, shown once.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaLauncherBugReport : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      std::ifstream in(std::string(SCFA_LAUNCHER_LUA_DIR) + "/bugreport.lua", std::ios::binary);
      ASSERT_TRUE(in.good());
      const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
      LoadLauncherLang();
      Run(R"(
        function LOG() end
        function WARN() end
        prefs, saved, shown, copied = {}, 0, 0, false
        function CopyToClipboard(text) copied = text return true end
        function IsDestroyed(control) return control.gone == true end
        -- A control: any edge is a lazy variable, any other method does nothing.
        local function Edge()
          return setmetatable({ Set = function() end }, { __call = function() return 0 end })
        end
        function Control(fields)
          fields = fields or {}
          for _, edge in { 'Left', 'Right', 'Top', 'Bottom', 'Width', 'Height', 'Depth' } do fields[edge] = Edge() end
          return setmetatable(fields, { __index = function() return function() end end })
        end
        local function Labelled(text) return Control({ text = text, SetText = function(self, t) self.text = t end }) end
        local Theme = { Colors = {}, Scale = function(n) return n end, Upper = function(t) return t end,
          Low = function() return false end, SizeFromEdges = function() end, SetColor = function() end,
          SetText = function(label, t) label.text = t end,
          Title = function(p, t) return Labelled(t) end, Text = function(p, t) return Labelled(t) end,
          Paragraph = function() return Labelled('') end,
          Button = function(p, label, click) return Control({ label = label, click = click, enabled = true,
            SetEnabled = function(self, on) self.enabled = on end, SetLabel = function(self, t) self.label = t end }) end,
          Checkbox = function(p, label, toggle) return Control({ on = false, toggle = toggle,
            SetOn = function(self, on) self.on = on end }) end,
          TextField = function()
            local field = Control({ OnChange = function(self, fn) self.changed = fn end })
            field.edit = Control({ GetStringAdvance = function() return 0 end,
              SetText = function(self, t) self.text = t end })
            field.Type = function(self, t) self.edit.text = t self.changed(t) end
            return field
          end }
        local modules = {
          ['/scfa/modules/lua/ui/launcher/lang.lua'] = launcherLang,
          ['/scfa/modules/lua/ui/launcher/theme.lua'] = Theme,
          ['/scfa/modules/lua/ui/launcher/downloads.lua'] = { Bytes = function(n) return n .. ' B' end },
          ['/scfa/modules/lua/ui/launcher/widgets.lua'] = { DialogHeight = function(n) return n end,
            Modal = function() cover = Control({ panel = Control(), Destroy = function() closed = true end })
              return cover end },
          ['/lua/maui/layouthelpers.lua'] = Control(),
          ['/lua/maui/group.lua'] = { Group = function() return Control() end },
          ['/lua/user/prefs.lua'] = { GetFromCurrentProfile = function(k) return prefs[k] end,
            SetToCurrentProfile = function(k, v) prefs[k] = v saved = saved + 1 end },
        }
        function import(path) return assert(modules[path], path) end
        info = { files = {}, sends = true, crash = '', offer = false }
        function FafLibrary_BugReportInfo() return info end
        function FafLibrary_SendBugReport(report) sent = report return 7 end
        function FafLibrary_ShowBugReports() shown = shown + 1 return true end
        job = { state = 'working' }
        function FafLibrary_Job(id) assert(id == 7) return job end
        launcher = { root = Control(), lastStatus = { signIn = 'signedin', login = 'Jane' },
          notify = { Add = function(self, kind, title, text, action)
            notice = { kind = kind, title = title, text = text, action = action } end } }
        modules['/scfa/modules/lua/ui/launcher/launcher.lua'] = { Current = function() return launcher end }
        -- One thread, which Step() runs to its next wait.
        function ForkThread(fn) thread = coroutine.create(fn) end
        function WaitSeconds() coroutine.yield() end
        function Step() local ok, why = coroutine.resume(thread) assert(ok, why) end
      )");
      Run(source);
    }
  };

  TEST_F(
    LuaLauncherBugReport,
    AFewWordsAndOnePressSendItWithTheLogs
  )
  {
    Run(R"(
      view = Open(launcher)
      assert(not view.send.enabled, 'nothing to send yet')
      view.send.click() assert(sent == nil)
      view.what:Type('   ') assert(not view.send.enabled)
      view.what:Type(' It hangs ') view.contact:Type('jane#1')
      assert(view.send.enabled and view.send.label == 'Send bug report')
      view.send.click()
      assert(sent.what == 'It hangs' and sent.contact == 'jane#1' and sent.player == 'Jane' and sent.attach == true)
      assert(not view.send.enabled, 'one press, one report')
      cover:OnFrame(0) assert(view.job.id == 7)
      job = { state = 'done', path = 'x.zip', data = { number = '0A1B2C3D', sent = true } }
      cover:OnFrame(0)
      assert(string.find(view.status.text, '0A1B2C3D', 1, true), view.status.text)
      assert(view.send.label == 'Copy number' and view.send.enabled and view.other.label == 'Close')
      view.send.click() assert(copied == '0A1B2C3D')
      view.other.click() assert(closed and not Current())
      assert(Open(launcher).what.edit.text == '', 'a sent text is not offered again')
    )");
  }

  TEST_F(
    LuaLauncherBugReport,
    AFailureKeepsTheTextAndTheFile
  )
  {
    Run(R"(
      view = Open(launcher)
      view.what:Type('It hangs') view.send.click()
      job = { state = 'failed', message = 'HTTP 400', path = 'x.zip' }
      cover:OnFrame(0)
      assert(string.find(view.status.text, 'HTTP 400', 1, true), view.status.text)
      assert(view.send.enabled and view.send.label == 'Send again' and view.other.label == 'Show the file')
      view.other.click() assert(shown == 1 and Current() == view)
      view:Close()
      view = Open(launcher)
      assert(view.what.edit.text == 'It hangs')
      -- Nothing packed: no file to show.
      view.send.click() job = { state = 'failed', message = 'disk full', path = '' } cover:OnFrame(0)
      assert(view.other.label == 'Cancel' and view.send.enabled)
    )");
  }

  TEST_F(
    LuaLauncherBugReport,
    WithSendingOffItIsSavedAndSaysSo
  )
  {
    Run(R"(
      info.sends = false
      view = Open(launcher)
      assert(view.send.label == 'Save report')
      view.what:Type('It hangs') view.send.click()
      job = { state = 'done', path = 'x.zip', data = { number = '1', sent = false } } cover:OnFrame(0)
      assert(string.find(view.status.text, 'not sent', 1, true), view.status.text)
      assert(view.other.label == 'Show the file' and not view.send.enabled)
    )");
  }

  TEST_F(
    LuaLauncherBugReport,
    AClosedDialogStillTellsHowItWent
  )
  {
    Run(R"(
      view = Open(launcher)
      view.what:Type('It hangs') view.send.click()
      view:Close() Step()
      assert(not notice, 'still on its way')
      -- Opened again it is the same report, not a second one.
      view = Open(launcher)
      assert(not view.send.enabled and view.status.text == 'Sending...', view.status.text)
      Step() view:Close() Step()
      job = { state = 'failed', message = 'no answer', path = 'x.zip' } Step()
      assert(notice.title == "The bug report wasn't sent", notice.title)
      notice.action() view = Current()
      assert(view.what.edit.text == 'It hangs' and view.send.enabled, 'the text is still there')

      job = { state = 'working' } notice = nil
      view.send.click() view:Close() Step()
      job = { state = 'done', path = 'x.zip', data = { number = '0A1B2C3D', sent = true } } Step()
      assert(notice.title == 'The bug report is sent' and notice.text == 'Its number is 0A1B2C3D.', notice.text)
      assert(Open(launcher).what.edit.text == '' and Current().job == false)
    )");
  }

  TEST_F(
    LuaLauncherBugReport,
    APhonePointsToNoFile
  )
  {
    Run(R"(
      function ScfaLogs_Share() return true end
      view = Open(launcher)
      view.what:Type('It hangs') view.send.click()
      job = { state = 'failed', message = '', path = 'x.zip' } cover:OnFrame(0)
      assert(view.status.text == 'Not sent: no answer', view.status.text)
      assert(view.send.label == 'Send again' and view.other.label == 'Cancel', view.other.label)
    )");
  }

  TEST_F(
    LuaLauncherBugReport,
    ACrashIsOfferedOnceAndNeedsNoWords
  )
  {
    Run(R"(
      assert(not OfferCrash(launcher) and not notice)
      info.crash, info.offer = '20261221_101908', true
      local onDisk
      function SavePreferences() onDisk = prefs.scfa_bug_crash_offered end
      assert(OfferCrash(launcher) and notice.kind == 'crash')
      assert(onDisk == info.crash, 'this run may crash too')
      assert(not OfferCrash(launcher), 'asked once')
      notice.action()
      view = Current()
      assert(view.send.enabled, 'the crash report says enough')
      view.attach.on = false view.attach.toggle()
      assert(not view.send.enabled, 'without the files there is nothing')
      info.crash = '20261222_101908'
      assert(OfferCrash(launcher), 'another crash')
      assert(CrashTime('20261221_101908') == '2026-12-21 10:19')
      local line = FilesLine({ { name = 'crash/a.txt', size = 10 }, { name = 'crash/a.dmp', size = 20 },
        { name = 'logs/game.log', size = 5 } })
      assert(line == '2 crash files, 2 logs, 35 B', line)
      FafLibrary_SendBugReport = nil
      assert(not OfferCrash(launcher), 'an engine without it')
    )");
  }

  TEST_F(
    LuaLauncherBugReport,
    ACrashGoesAlongWithoutTheDialog
  )
  {
    Run(R"(
      assert(CrashToOffer() == nil, 'no crash')
      info.crash, info.offer = '20261229_101112', true
      local found = CrashToOffer()
      assert(found == info and prefs.scfa_bug_crash_offered == nil, 'looking is not asking')
      assert(SendCrash(launcher, found))
      assert(sent.what == '' and sent.attach == true and sent.player == 'Jane' and not Current())
      assert(not SendCrash(launcher, found), 'one report at a time')
      Step() assert(not notice)
      job = { state = 'done', path = 'x.zip', data = { number = '0A1B2C3D', sent = true } } Step()
      assert(notice.title == 'The bug report is sent' and prefs.scfa_bug_crash_offered == '20261229_101112')
      assert(CrashToOffer() == nil and not OfferCrash(launcher), 'told once')
    )");
  }

  TEST_F(
    LuaLauncherBugReport,
    AReportThatIsThroughOnceTheMatchLoadsPutsUpNoNotice
  )
  {
    Run(R"(
      logged = ''
      function LOG(text) logged = logged .. text end
      info.crash, info.offer = '20261230_084319', true
      assert(SendCrash(launcher, CrashToOffer()))
      Step()
      launcher.root.gone = true -- the match loads: the launcher is off the screen
      job = { state = 'done', path = 'x.zip', data = { number = '0A1B2C3D', sent = true } } Step()
      assert(not notice, 'nothing is left to show it on')
      assert(string.find(logged, 'sent, number 0A1B2C3D', 1, true), logged)
      assert(prefs.scfa_bug_crash_offered == '20261230_084319')
      Step() assert(coroutine.status(thread) == 'dead')
    )");
  }
} // namespace
