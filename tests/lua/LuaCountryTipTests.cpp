// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A country flag says its country while the mouse is on it (data/scfa/modules/lua/ui/launcher/widgets.lua FlagTip), and
// the mouse does there what it did before: in a player's tag, in a list's row and in a row of the lobby. The launcher's
// own theme.lua, widgets.lua and roomview.lua run on a small MAUI, whose mouse finds the control with the largest Depth
// and hands its events up the parents, as the engine's does (CMauiEventMapper::OnMouseMove, CMauiControl::PostEvent).

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  constexpr const char* kMaui = R"LUA(
    function LOG() end
    function WARN(text) error(text) end
    function LOC(text) return (string.gsub(text, '^<LOC [%w_]+>', '')) end
    function HasCommandLineArg() return false end
    function GetSystemTimeSeconds() return 0 end
    function PlaySound() end
    function Sound() end

    -- A layout value: a number, a function of others or another value, read by calling it.
    function Var(value)
      local var = { value = value }
      function var:Set(v) self.value = v end
      return setmetatable(var, { __call = function(self)
        if type(self.value) == 'number' then return self.value end
        return self.value()
      end })
    end

    -- What every control has. A setter not listed here draws something, which no test asks after.
    local Plain = {}
    local controlMeta = { __index = function(_, name)
      return Plain[name] or (type(name) == 'string' and string.find(name, '^Set%u') and function() end) or nil
    end }
    function Plain:HandleEvent() return false end
    function Plain:OnHide() end
    function Plain:OnFrame() end
    function Plain:OnDestroy() end
    function Plain:GetParent() return self.parent end
    function Plain:GetRootFrame() return frame end
    function Plain:GetAlpha() return 1 end
    function Plain:DisableHitTest(children)
      self.noHits = true
      if children then
        for _, child in self.children do child:DisableHitTest(true) end
      end
    end
    function Plain:EnableHitTest() self.noHits = false end
    function Plain:SetNeedsFrameUpdate(needs) self.needsFrame = needs end
    function Plain:IsHidden()
      assert(not self.destroyed, 'a destroyed control')
      return self.hidden
    end
    -- A Show or a Hide goes down to every child whose OnHide doesn't refuse it.
    local function Hide(control, hidden)
      if control:OnHide(hidden) then return end
      control.hidden = hidden
      for _, child in control.children do Hide(child, hidden) end
    end
    function Plain:SetHidden(hidden) Hide(self, hidden) end
    function Plain:Show() Hide(self, false) end
    function Plain:Hide() Hide(self, true) end
    local function Destroy(control)
      control:OnDestroy()
      control.destroyed = true
      for _, child in control.children do Destroy(child) end
      control.children = {}
    end
    function Plain:Destroy()
      for i, child in self.parent.children do
        if child == self then
          table.remove(self.parent.children, i)
          break
        end
      end
      Destroy(self)
    end
    function IsDestroyed(control) return control.destroyed == true end

    function Control(parent)
      local control = setmetatable({ parent = parent, children = {}, hidden = false }, controlMeta)
      control.Left = Var(function() return control.Right() - control.Width() end)
      control.Right = Var(function() return control.Left() + control.Width() end)
      control.Width = Var(function() return control.Right() - control.Left() end)
      control.Top = Var(function() return control.Bottom() - control.Height() end)
      control.Bottom = Var(function() return control.Top() + control.Height() end)
      control.Height = Var(function() return control.Bottom() - control.Top() end)
      control.Depth = Var(function() return parent.Depth() + 1 end)
      if parent then table.insert(parent.children, control) end
      return control
    end
    function Bitmap(parent, texture)
      local bitmap = Control(parent)
      bitmap.texture = texture
      function bitmap:SetTexture(path) self.texture = path end
      return bitmap
    end
    function Text(parent, text)
      local label = Control(parent)
      label.text = text
      function label:SetText(text) self.text = text end
      function label:GetText() return self.text end
      function label:GetStringAdvance(text) return 7.5 * string.len(text) end
      label.Width:Set(function() return label:GetStringAdvance(label.text) end)
      label.Height:Set(14)
      return label
    end

    local function Scale(units) return math.floor(units * 1.25) end
    local At = {}
    function At.AtLeftIn(control, of, by) control.Left:Set(function() return of.Left() + Scale(by or 0) end) end
    function At.AtRightIn(control, of, by) control.Right:Set(function() return of.Right() - Scale(by or 0) end) end
    function At.AtTopIn(control, of, by) control.Top:Set(function() return of.Top() + Scale(by or 0) end) end
    function At.AtBottomIn(control, of, by) control.Bottom:Set(function() return of.Bottom() - Scale(by or 0) end) end
    function At.AtLeftTopIn(control, of, x, y) At.AtLeftIn(control, of, x) At.AtTopIn(control, of, y) end
    function At.AtRightTopIn(control, of, x, y) At.AtRightIn(control, of, x) At.AtTopIn(control, of, y) end
    function At.AtHorizontalCenterIn(control, of)
      control.Left:Set(function() return math.floor(of.Left() + (of.Width() - control.Width()) / 2) end)
    end
    function At.AtVerticalCenterIn(control, of, by)
      control.Top:Set(function() return math.floor(of.Top() + (of.Height() - control.Height()) / 2) + Scale(by or 0) end)
    end
    function At.AtCenterIn(control, of) At.AtHorizontalCenterIn(control, of) At.AtVerticalCenterIn(control, of) end
    function At.FillParent(control, of)
      control.Left:Set(of.Left) control.Top:Set(of.Top) control.Right:Set(of.Right) control.Bottom:Set(of.Bottom)
    end
    function At.SetWidth(control, width) control.Width:Set(Scale(width)) end
    function At.SetHeight(control, height) control.Height:Set(Scale(height)) end
    function At.SetDimensions(control, width, height) At.SetWidth(control, width) At.SetHeight(control, height) end
    At.ScaleNumber = Scale
    function At.InvScaleNumber(pixels) return pixels / 1.25 end

    function Place(control, left, top, width, height)
      control.Left:Set(left) control.Top:Set(top) control.Width:Set(width) control.Height:Set(height)
      return control
    end
    frame = Place(Control(), 0, 0, 1920, 1080)
    frame.Depth:Set(0)
    function GetFrame() return frame end

    -- FAF's (lua/maui/text.lua): words on lines shorter than `width`.
    local function WrapText(text, width, advance)
      local lines, line = {}, ''
      for word in string.gfind(text, '%S+') do
        local longer = line == '' and word or line .. ' ' .. word
        if line ~= '' and advance(longer) >= width then
          table.insert(lines, line)
          longer = word
        end
        line = longer
      end
      table.insert(lines, line)
      return lines
    end

    countries = { de = 'Germany', fr = 'France', tc = '<LOC x_1>Turks and Caicos Islands',
      world = '<LOC x_2>Country not found.' }
    flags = { de = true, fr = true, tc = true, world = true, zz = true }
    function DiskGetFileInfo(path)
      local _, _, code = string.find(path, '^/countries/(%w+)%.dds$')
      return code and flags[code] and {} or false
    end

    modules = {
      ['/lua/maui/bitmap.lua'] = { Bitmap = Bitmap },
      ['/lua/maui/group.lua'] = { Group = Control },
      ['/lua/maui/text.lua'] = { WrapText = WrapText },
      ['/lua/maui/layouthelpers.lua'] = At,
      ['/lua/lazyvar.lua'] = { Create = Var },
      ['/lua/user/prefs.lua'] = { GetOption = function() end, GetFromCurrentProfile = function() end },
      ['/lua/ui/uiutil.lua'] = { UIFile = function(path) return path end, CreateText = Text },
      ['/lua/ui/help/tooltips-country.lua'] = { tooltip = countries },
      ['/lua/gamecolors.lua'] = { GameColors = { PlayerColors = { 'ff0000ff' } } },
      ['/lua/factions.lua'] = { Factions = {} },
      -- No player here has a picture from FAF.
      ['/scfa/modules/lua/ui/launcher/avatars.lua'] = { Width = 40, Height = 20, Of = function() end, Get = function() end },
    }
    function import(path) return modules[path] or {} end
    function Module(path, source)
      local module = setmetatable({}, { __index = _G })
      local chunk = assert(loadstring(source, path))
      setfenv(chunk, module)
      chunk()
      modules[path] = module
      return module
    end

    -- The mouse. `more`: what a kind of event says besides its place.
    local mouse = { x = 0, y = 0, over = false }
    local function Post(control, kind, more)
      local event = { Type = kind, MouseX = mouse.x, MouseY = mouse.y, Modifiers = {}, Control = control }
      for key, value in more or {} do event[key] = value end
      while control and not control:HandleEvent(event) do control = control:GetParent() end
    end
    local function Topmost(control, best)
      if not control.hidden and not control.noHits and mouse.x >= control.Left() and mouse.x < control.Right() and
        mouse.y >= control.Top() and mouse.y < control.Bottom() and (not best or control.Depth() > best.Depth()) then
        best = control
      end
      for _, child in control.children do best = Topmost(child, best) end
      return best
    end
    local function Send(kind, more)
      local under = Topmost(frame)
      if under ~= mouse.over then
        if mouse.over and not mouse.over.destroyed then Post(mouse.over, 'MouseExit') end
        Post(under, 'MouseEnter')
        mouse.over = under
      end
      Post(under, kind, more)
    end
    function MoveTo(x, y)
      mouse.x, mouse.y = x, y
      Send('MouseMotion')
    end
    function MoveOnto(control)
      MoveTo(control.Left() + control.Width() / 2, control.Top() + control.Height() / 2)
    end
    function Click(button) Send('ButtonPress', { Modifiers = { [button or 'Left'] = true } }) Send('ButtonRelease') end
    function Wheel(rotation) Send('WheelRotation', { WheelRotation = rotation, WheelDelta = 120 }) end

    -- A frame of the engine's: hidden controls get none.
    function Frame()
      local wanting = {}
      local function Ask(control)
        if control.needsFrame and not control.hidden then table.insert(wanting, control) end
        for _, child in control.children do Ask(child) end
      end
      Ask(frame)
      for _, control in wanting do control:OnFrame(0.016) end
    end

    -- What the tips on screen say, line by line. No other text of these tests has a word of theirs.
    function Tips()
      local lines = {}
      local function Look(control)
        if control.GetStringAdvance and not control.hidden then
          for _, word in { 'Germany', 'France', 'Turks', 'Islands', 'ZZ', 'Country' } do
            if string.find(control.text, word, 1, true) then
              table.insert(lines, control.text)
              break
            end
          end
        end
        for _, child in control.children do Look(child) end
      end
      Look(frame)
      return table.concat(lines, '; ')
    end
  )LUA";

  class LuaCountryTip : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(kMaui);
      for (const char* const name : {"lang", "look", "icons", "anim", "theme", "widgets"}) {
        Module("launcher/" + std::string(name) + ".lua");
      }
      Module("core/touchtips.lua");
      Run(R"(
        Widgets = modules['/scfa/modules/lua/ui/launcher/widgets.lua']
        Theme = modules['/scfa/modules/lua/ui/launcher/theme.lua']
        -- A screen of the launcher's with a page on it.
        screen = Place(Control(frame), 0, 0, 1920, 1080)
        page = Place(Control(screen), 100, 100, 1000, 800)
        screen.noHits, page.noHits = true, true
      )");
    }

    /**
     * Runs a module of data/scfa/modules/lua/ui, with `more` after its last line, where its locals can be reached.
     */
    void Module(
      const std::string& path,
      const std::string& more = {}
    )
    {
      const std::string file = std::string(SCFA_LAUNCHER_LUA_DIR) + "/../" + path;
      std::ifstream in(file, std::ios::binary);
      ASSERT_TRUE(in.good()) << file;
      const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
      state.GetGlobals().SetString("source", (source + "\n" + more).c_str());
      Run("Module('/scfa/modules/lua/ui/" + path + "', source)");
    }

    std::string Tips()
    {
      return Str("return Tips()");
    }
  };

  TEST_F(
    LuaCountryTip,
    ACodeHasFafsNameForIt
  )
  {
    EXPECT_EQ(Str("return Widgets.CountryName('de')"), "Germany");
    EXPECT_EQ(Str("return Widgets.CountryName('DE')"), "Germany");
    EXPECT_EQ(Str("return Widgets.CountryName('TC')"), "Turks and Caicos Islands");
    // A flag FAF has no name for yet says its code.
    EXPECT_EQ(Str("return Widgets.CountryName('zz')"), "ZZ");
    for (const char* const none : {"'world'", "'World'", "''", "nil"}) {
      EXPECT_TRUE(Bool("return Widgets.CountryName(" + std::string(none) + ") == nil")) << none;
    }
  }

  /**
   * A page with room for some lines shows a longer text elsewhere in full: the options' help beside its row (#1074).
   */
  TEST_F(
    LuaCountryTip,
    AParagraphSaysWhetherItsTextFitted
  )
  {
    Run(R"(
      words = Theme.Paragraph(page, 13)
      words.Left:Set(100) words.Top:Set(700) words.Width:Set(300)
      words.maxLines = 3
      long = string.rep('refresh rate ', 20)
      function Shown()
        local count = 0
        for _, line in words.lines do count = count + (line:GetText() ~= '' and 1 or 0) end
        return count
      end
      words:SetText(long)
    )");
    EXPECT_TRUE(Bool("return words.cut and Shown() == 3"));
    EXPECT_TRUE(Bool("return words.Height() == math.floor(3 * 17 * 1.25)"));
    EXPECT_EQ(Str("return string.sub(words.lines[3]:GetText(), -3)"), "...");
    EXPECT_TRUE(Bool("return words.text == long")); // all of it, for the tip
    Run("words:SetText('Off or on')");
    EXPECT_TRUE(Bool("return words.cut == false and Shown() == 1"));
    Run("words.maxLines = nil words:SetText(long)");
    EXPECT_TRUE(Bool("return words.cut == false and Shown() > 3"));
  }

  TEST_F(
    LuaCountryTip,
    ATagsFlagSaysItsCountryAndAClickThereOpensTheProfile
  )
  {
    Run(R"(
      tag = Widgets.PlayerTag(page, 13, function(login) opened = login end)
      tag.Left:Set(200) tag.Top:Set(200)
      tag:Set({ login = 'Ann', country = 'DE', clan = '' })
      MoveTo(10, 10)
    )");
    EXPECT_EQ(Tips(), "");
    Run("MoveOnto(tag.flag)");
    EXPECT_EQ(Tips(), "Germany");
    // The tag is lit there as on the name, and stays so from one to the other.
    EXPECT_TRUE(Bool("return tag.name.shownColor == Theme.Colors.accent"));
    Run("MoveOnto(tag.name)");
    EXPECT_EQ(Tips(), "");
    EXPECT_TRUE(Bool("return tag.name.shownColor == Theme.Colors.accent"));
    Run("MoveOnto(tag.flag) Click()");
    EXPECT_EQ(Str("return opened"), "Ann");
    EXPECT_EQ(Tips(), "") << "the tip would lie over the profile";
    Run("MoveTo(10, 10)");
    EXPECT_TRUE(Bool("return tag.name.shownColor == tag.color"));

    Run("tag:Set({ login = 'Bob', country = 'zz', clan = '' }) MoveOnto(tag.flag)");
    EXPECT_EQ(Tips(), "ZZ");
    Run("tag:Set({ login = 'Bob', country = 'world', clan = '' }) MoveOnto(tag.name) MoveTo(tag.Left() + 2, 210)");
    EXPECT_EQ(Tips(), "") << "no flag shows for it";
  }

  TEST_F(
    LuaCountryTip,
    TheTipIsAsWideAsTheNameAboveTheFlagAndInsideTheScreen
  )
  {
    Run(R"(
      tag = Widgets.PlayerTag(page, 13)
      tag.Left:Set(200) tag.Top:Set(200)
      tag:Set({ login = 'Ann', country = 'tc', clan = '' })
      MoveOnto(tag.flag)
      tip = screen.countryTip
    )");
    // On one line.
    EXPECT_EQ(Tips(), "Turks and Caicos Islands");
    EXPECT_EQ(Num("return tip.Width()"), 7.5 * 24 + 1 + 24);
    // Above the flag, where the mouse's arrow is not.
    EXPECT_TRUE(Bool("return tip.Left() == tag.flag.Left() and tip.Bottom() < tag.flag.Top()"));
    Run("MoveTo(10, 10) tag.Left:Set(1890) tag.Top:Set(5) MoveOnto(tag.flag)");
    EXPECT_EQ(Tips(), "Turks and Caicos Islands");
    EXPECT_TRUE(Bool("return tip.Right() <= 1920 and tip.Top() > tag.flag.Bottom()"));
    // A shorter name after a longer one.
    Run("MoveTo(10, 10) tag:Set({ login = 'Ann', country = 'fr', clan = '' }) MoveOnto(tag.flag)");
    EXPECT_EQ(Num("return tip.Width()"), 7.5 * 6 + 1 + 24);
  }

  TEST_F(
    LuaCountryTip,
    AListsRowKeepsItsHoverItsClickAndItsWheelOnTheFlag
  )
  {
    Run(R"(
      hovered = {}
      list = Widgets.VirtualList(page, {
        { 'Player', 0.5, function(item) return { login = item.key, country = item.country, clan = '' } end, kind = 'player' },
        { 'Rating', 0.5, function(item) return '1000' end } },
        function(item, double) picked, watched = item.key, double end,
        { onHover = function(item) table.insert(hovered, item and item.key or '-') end,
          onContext = function(item) menu = item.key end })
      Place(list, 100, 100, 600, 27 + 5 + 4 * 35) -- four rows
      items = {}
      for i = 1, 20 do
        items[i] = { key = 'player' .. i, country = math.mod(i, 2) == 1 and 'de' or 'fr' }
      end
      list:SetItems(items)
      first = list.rows[1]
      MoveOnto(first.cells[2])
      MoveOnto(first.cells[1].flag)
    )");
    EXPECT_EQ(Tips(), "Germany");
    EXPECT_TRUE(Bool("return list.hoverRow == first and first.rowColor == Theme.HoverFill()"));
    EXPECT_EQ(Str("return hovered[table.getn(hovered)]"), "player1");
    Run("Click()");
    EXPECT_EQ(Str("return picked"), "player1");
    EXPECT_EQ(Str("return list.selectedKey"), "player1");
    Run("MoveOnto(list.rows[2].cells[1].flag) Click('Right')");
    EXPECT_EQ(Str("return menu"), "player2");
    EXPECT_EQ(Tips(), "") << "the tip would lie over the menu";

    // The wheel: other players come under the mouse, which stays where it is.
    Run("MoveOnto(first.cells[1].flag)");
    EXPECT_EQ(Tips(), "Germany");
    Run("Wheel(-120) Wheel(-120)");
    EXPECT_EQ(Num("return list.top"), 6.0);
    EXPECT_EQ(Tips(), "");
    Run("Frame() MoveOnto(first.cells[1].flag)");
    EXPECT_EQ(Tips(), "France");
    Run("MoveTo(10, 10)");
    EXPECT_EQ(Tips(), "");
    EXPECT_FALSE(Bool("return list.hoverRow and true or false"));
  }

  TEST_F(
    LuaCountryTip,
    TheTipGoesWhenWhatIsUnderAStillMouseChanges
  )
  {
    Run(R"(
      tag = Widgets.PlayerTag(page, 13)
      tag.Left:Set(200) tag.Top:Set(200)
      function Player(country) tag:Set(country and { login = 'Ann', country = country, clan = '' }) end
      Player('de')
      MoveOnto(tag.flag)
      tip, said = screen.countryTip, 0
      local say = tip.Say
      tip.Say = function(...) said = said + 1 return say(unpack(arg)) end
      MoveTo(tag.flag.Left() + 3, tag.flag.Top() + 3)
      Frame()
    )");
    EXPECT_EQ(Tips(), "Germany") << "nothing changed";
    EXPECT_EQ(Num("return said"), 0.0) << "laid out again for every step of the mouse";
    Run("Player('de') Frame()");
    EXPECT_EQ(Tips(), "Germany") << "a refresh with the same";
    Run("Player('fr') Frame()");
    EXPECT_EQ(Tips(), "") << "another player in the same row";
    Run("MoveOnto(tag.flag)");
    EXPECT_EQ(Tips(), "France");
    Run("Player(nil) Frame()");
    EXPECT_EQ(Tips(), "") << "nobody in the row";
    Run("Player('de') MoveOnto(tag.flag) tag.Top:Set(180) Frame()");
    EXPECT_EQ(Tips(), "") << "the list scrolled";
    Run("MoveOnto(tag.flag) tag.Left:Set(230) Frame()");
    EXPECT_EQ(Tips(), "") << "the names moved aside";
    Run("MoveOnto(tag.flag) page:Hide() Frame()");
    EXPECT_EQ(Tips(), "") << "another page";
    Run("page:Show() MoveTo(10, 10) MoveOnto(tag.flag)");
    EXPECT_EQ(Tips(), "Germany");
    Run("page:Destroy() Frame()");
    EXPECT_EQ(Tips(), "") << "the dialog closed";
  }

  TEST_F(
    LuaCountryTip,
    AFlagInADialogSaysItOverTheDialog
  )
  {
    Run(R"(
      cover = Place(Control(screen), 0, 0, 1920, 1080)
      cover.Depth:Set(function() return screen.Depth() + 600 end)
      flag = Place(Bitmap(cover), 300, 300, 24, 16)
      flag.country = 'fr'
      Widgets.FlagTip(flag)
      MoveOnto(flag)
    )");
    EXPECT_EQ(Tips(), "France");
    EXPECT_TRUE(Bool("return screen.countryTip.Depth() > flag.Depth()"));
    // One tip for every flag of a screen, and it goes with the screen.
    Run(R"(
      tag = Widgets.PlayerTag(page, 13)
      tag.Left:Set(200) tag.Top:Set(200)
      tag:Set({ login = 'Ann', country = 'de', clan = '' })
      tip = screen.countryTip
      cover:Destroy()
      MoveOnto(tag.flag)
    )");
    EXPECT_EQ(Tips(), "Germany");
    EXPECT_TRUE(Bool("return screen.countryTip == tip"));
    Run("screen:Destroy()");
    EXPECT_TRUE(Bool("return tip.destroyed"));
  }

  /**
   * A game with carried players (lobby.lua's ScfaLobbyApi.CarryPart and CarryNote): the row of a carried player says
   * so in its sim speed cell, and the cell's tip begins with the player's part in the game.
   */
  TEST_F(
    LuaCountryTip,
    ACarriedPlayersRowSaysCarriedAndItsSimSpeedTipSaysWhoCarriesIt
  )
  {
    Module("lobby/simspeed.lua");
    Module("room/roomview.lua", "NewRow, View = MakeSlotRow, LobbyView");
    Run(R"(
      Room = modules['/scfa/modules/lua/ui/room/roomview.lua']
      local SimSpeed = modules['/scfa/modules/lua/ui/lobby/simspeed.lua']
      local tip = SimSpeed.Tip
      SimSpeed.Tip = function(entry, all, measuring, extra)
        extras = extras or {}
        table.insert(extras, extra or '')
        return tip(entry, all, measuring, extra)
      end
      function Seat(name, id)
        return { Human = true, PlayerName = name, OwnerID = id, Team = 2, Faction = 1, PlayerColor = 1 }
      end
      info = { PlayerOptions = { Seat('Ann', '1'), Seat('Bob', '2') }, ClosedSlots = {} }
      parts = { 'simulates', 'carried' }
      view = setmetatable({ root = page, api = {
        GameInfo = function() return info end, GUI = function() return {} end, LocalPlayerID = function() return '1' end,
        HostID = function() return '1' end, IsSinglePlayer = function() return false end,
        SlotMenu = function() return { 'open' }, { 'Open' } end, Ping = function() return 20 end,
        SimSpeed = function(slot) return { known = false }, false, nil end,
        CarryPart = function(slot) return parts[slot] end,
        CarryNote = function(slot) return parts[slot] == 'carried' and 'Carried by Ann.' or 'Simulates and carries Bob.' end,
      } }, Room.View)
      rows = {}
      view.rows = rows
      for slot = 1, 2 do
        rows[slot] = Place(Room.NewRow(view, page, slot, 'wide'), 100, 60 + 40 * slot, 900, 38)
        view:PaintSlot(rows[slot])
      end
    )");
    EXPECT_EQ(Str("return rows[2].parts.cpuText.text"), "carried");
    EXPECT_TRUE(Bool("return rows[2].parts.cpuText.shownColor == Theme.Colors.accent"));
    EXPECT_EQ(Str("return rows[1].parts.cpuText.text"), "?") << "a simulating player's cell keeps its speed";
    EXPECT_TRUE(Bool("return rows[1].parts.cpuText.shownColor ~= Theme.Colors.accent"));

    Run("view:SimSpeedTip(rows[2], rows[2].parts.cpu)");
    EXPECT_EQ(Str("return extras[1]"), "Carried by Ann.");
    Run("view:SimSpeedTip(rows[1], rows[1].parts.cpu)");
    EXPECT_EQ(
      Str("return extras[2]"),
      "Simulates and carries Bob.\n\nClick to measure this PC again (20 to 60 seconds, in the background)."
    ) << "the player's own row: its part, then the click hint";

    // The plan changes: Bob simulates too, and his cell shows his speed again.
    Run("parts[2] = 'simulates' view:PaintSlot(rows[2])");
    EXPECT_EQ(Str("return rows[2].parts.cpuText.text"), "?");
    EXPECT_TRUE(Bool("return rows[2].parts.cpuText.shownColor ~= Theme.Colors.accent"));
  }

  /**
   * UpdateBenchmark in lobby.lua sends a PC's curve only with a score beside it, and both come from the engine.
   */
  TEST_F(
    LuaCountryTip,
    TheLobbysCpuScoreIsTheEnginesForItsCurve
  )
  {
    Module("lobby/simspeed.lua");
    Run(R"(
      SimSpeed = modules['/scfa/modules/lua/ui/lobby/simspeed.lua']
      function ScfaSimSpeed_Predict() end
      state = { running = false, curve = 'text', cpuScore = 224 }
      function ScfaSimProbe_State() return state end
      function GetPreference() return 449 end
    )");
    EXPECT_EQ(Str("return tostring(SimSpeed.LocalValue())"), "224");
    EXPECT_EQ(Str("return SimSpeed.LocalCurve()"), "text");
    Run("state = { running = false }");
    EXPECT_EQ(Str("return tostring(SimSpeed.LocalValue())"), "nil");
  }

  /**
   * The lowest speed is one held for 10 seconds, so a game that swings around its middle speed can hold none below it.
   */
  TEST_F(
    LuaCountryTip,
    TheSimSpeedTextNeverSaysAGameDropsToASpeedAboveItsMiddleOne
  )
  {
    Module("lobby/simspeed.lua");
    Run(R"(
      SimSpeed = modules['/scfa/modules/lua/ui/lobby/simspeed.lua']
      function Estimate(speed, lowest)
        return { known = true, speed = speed, lowest = lowest, share = 0.5, from = 2, to = 5, slowAt = 0.5, below = 0.6,
          throughput = 0.8, p99 = 150 }
      end
      function First(p) return string.gsub(SimSpeed.Describe(p, 10), '\n.*', '') end
    )");
    EXPECT_EQ(
      Str("return (First(Estimate(0, -3)))"),
      "Estimate: +0, dropping as low as -3; below +0 for about 60% of the game, starting in the middle of the game "
      "(first slowdown in minute 2 to 5)."
    );
    EXPECT_EQ(Str("return SimSpeed.Short(Estimate(0, -3))"), "-3..+0");
    EXPECT_EQ(
      Str("return (First(Estimate(-3, -1)))"),
      "Estimate: -3; below +0 for about 60% of the game, starting in the middle of the game (first slowdown in minute "
      "2 "
      "to 5)."
    );
    EXPECT_EQ(Str("return SimSpeed.Short(Estimate(-3, -1))"), "-3");
    EXPECT_EQ(Str("return SimSpeed.Headline(Estimate(-3, -1))"), "Sim speed estimate: -3");
  }

  /**
   * The first answer's estimates can be a tenth off, so they aren't shown; the lobby asks again for the exact figures.
   */
  TEST_F(
    LuaCountryTip,
    TheSimSpeedTextLeavesEstimatesOutUntilTheyAreExact
  )
  {
    Module("lobby/simspeed.lua");
    Run(R"(
      SimSpeed = modules['/scfa/modules/lua/ui/lobby/simspeed.lua']
      function One()
        return { known = true, speed = 0, lowest = 0, share = 0, from = -1, to = -1, slowAt = -1, below = 0,
          throughput = 0.8, p99 = 150 }
      end
      function ScfaSimSpeed_Predict(ask)
        asked = ask
        return { references = 10, games = 10, estimates = quick, finishing = quick, game = One(), players = { One(), One() } }
      end
      function ScfaSimProbe_State() return {} end
      function ScfaSimSpeed_Busy() return false, quick end
      info = { GameOptions = {}, PlayerOptions = { [1] = { Human = true, PlayerName = 'Ann' }, [3] = { Human = true, PlayerName = 'Bob' } } }
      function Shown(p) return string.find(SimSpeed.Describe(p, 10), 'the slowest 1 in 100', 1, true) ~= nil end
      quick = true
      first = SimSpeed.Predict(info, 16)
      waits, finishes = SimSpeed.Busy(), SimSpeed.Busy(first.finishing)
      quick = false
      second = SimSpeed.Predict(info, 16)
    )");
    EXPECT_TRUE(Bool("return first.finishing and not Shown(first.bySlot[1]) and not Shown(first.bySlot[3])"));
    EXPECT_TRUE(Bool("return not Shown(first.game)"));
    EXPECT_TRUE(Bool("return waits == false and finishes == true"));
    EXPECT_TRUE(Bool("return Shown(second.bySlot[1]) and Shown(second.bySlot[3]) and Shown(second.game)"));
    EXPECT_TRUE(Bool("return not second.finishing and SimSpeed.Busy(second.finishing) == false"));
  }

  TEST_F(
    LuaCountryTip,
    ALobbyRowsFlagSaysItAndKeepsTheRowsMouse
  )
  {
    Module("room/roomview.lua", "NewRow, View = MakeSlotRow, LobbyView");
    Run(R"(
      Room = modules['/scfa/modules/lua/ui/room/roomview.lua']
      function Seat(name, id, country)
        return { Human = true, PlayerName = name, OwnerID = id, Country = country, Team = 2, Faction = 1, PlayerColor = 1 }
      end
      info = { PlayerOptions = { Seat('Ann', '1', 'de'), Seat('Bob', '2', 'FR') }, ClosedSlots = {} }
      view = setmetatable({ api = {
        GameInfo = function() return info end, GUI = function() return {} end, LocalPlayerID = function() return '1' end,
        HostID = function() return '1' end, IsSinglePlayer = function() return false end,
        SlotMenu = function() return { 'open' }, { 'Open' } end, Ping = function() return 20 end,
      } }, Room.View)
      function view:OpenSlotMenu(slot) menu = slot end
      rows = {}
      view.rows = rows
      for slot = 1, 2 do
        rows[slot] = Place(Room.NewRow(view, page, slot, 'wide'), 100, 60 + 40 * slot, 900, 38)
        view:PaintSlot(rows[slot])
      end
      MoveOnto(rows[1].parts.name)
      MoveOnto(rows[1].parts.flag)
    )");
    EXPECT_EQ(Tips(), "Germany");
    // The row stays lit, which also keeps the rows' order while the mouse is there (LobbyView:RowOrder).
    EXPECT_TRUE(Bool("return view.pointedSlot == 1 and rows[1].fill == Theme.HoverOn(Theme.Colors.selected)"));
    Run("Click('Right')");
    EXPECT_EQ(Num("return menu"), 1.0);
    EXPECT_EQ(Tips(), "") << "the tip would lie over the menu";
    Run("MoveOnto(rows[2].parts.flag)");
    EXPECT_EQ(Tips(), "France");
    EXPECT_TRUE(Bool("return view.pointedSlot == 2 and rows[1].fill == Theme.Colors.selected"));

    Run("info.PlayerOptions[2] = Seat('Cid', '3', 'zz') view:PaintSlot(rows[2]) Frame()");
    EXPECT_EQ(Tips(), "") << "another player in the same row";
    Run("MoveOnto(rows[2].parts.flag)");
    EXPECT_EQ(Tips(), "ZZ");
    Run("info.PlayerOptions[2] = nil view:PaintSlot(rows[2]) Frame()");
    EXPECT_EQ(Tips(), "") << "the player left";
    // Where the flag was is the open slot now, and a click there opens its menu as before.
    Run("MoveOnto(rows[2].parts.flag) Click()");
    EXPECT_EQ(Num("return menu"), 2.0);
    EXPECT_EQ(Tips(), "");
  }
} // namespace
