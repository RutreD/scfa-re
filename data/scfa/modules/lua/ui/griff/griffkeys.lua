-- FAF's key actions for the touch scheme Griff (docs/playing/TOUCH_CONTROLS.md "Keys"), as a touch screen has no keyboard: the
-- rail's button Keys (griffhud.lua) opens this panel of them in FAF's own popup, and a tap runs one as its key does. A
-- rest on one, FAF's right press, puts it in the rail as a button of its own or takes it out, and the profile keeps
-- those. Each shows FAF's own words for it, those of its key list (F1). The panel leaves out what FAF's panels have a
-- button for or Griff a gesture, what acts where the mouse is, and what FAF's developers have keys for, but for the
-- performance panel (docs/playing/PERFORMANCE_PANEL.md), which a phone has no other way to. Griff Enhanced has some of
-- those that act at the mouse too: they wait for the next tap on the map (WaitForTap).

local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local CommandMode = import('/lua/ui/game/commandmode.lua')
local Group = import('/lua/maui/group.lua').Group
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Popup = import('/lua/ui/controls/popups/popup.lua').Popup
local Prefs = import('/lua/user/prefs.lua')
local UIUtil = import('/lua/ui/uiutil.lua')

local langMod
local function Lang()
    if langMod == nil then
        local ok, mod = pcall(import, '/scfa/modules/lua/ui/launcher/lang.lua')
        langMod = (ok and type(mod) == 'table' and type(rawget(mod, 'T')) == 'function') and mod or false
    end
    return langMod or nil
end

local function T(text, ...)
    local mod = Lang()
    if mod then
        return mod.T(text, unpack(arg))
    end
    if arg.n > 0 then
        return string.format(text, unpack(arg))
    end
    return text
end

local function Mark(text)
    return text
end

local function SplitLabel(raw)
    local text = T(raw)
    local nl = string.find(text, '\n', 1, true)
    if nl then
        return string.sub(text, 1, nl - 1), string.sub(text, nl + 1)
    end
    return text, false
end

--- The panel's columns: a heading, then FAF's actions (keyactions.lua), each with the two words its button says.
local COLUMNS = {
    {Mark('Orders'),
        {'spreadattack', Mark('Spread\nattack')},
        {'filter_support_units_and_assist', Mark('Support\nassist')},
        {'filter_highest_engineer_and_assist', Mark('Best\nengineers')},
        {'soft_stop', Mark('Soft\nstop')},
        {'dock_damaged', Mark('Dock\ndamaged')},
        {'load_transports_clear', Mark('Load\nup')},
        {'abort_navigation', Mark('End\npath')},
        {'create_build_template', Mark('Make\ntemplate')},
        {'rename', Mark('Rename\nunit')},
        {'suicide', Mark('Self\ndestruct')},
    },
    {Mark('Select'),
        {'select_all', Mark('All\nunits')},
        {'select_all_onscreen', Mark('On\nscreen')},
        {'select_all_units_of_same_type', Mark('Same\ntype')},
        {'select_land', Mark('Land\nunits')},
        {'select_air', Mark('Air\nunits')},
        {'select_naval', Mark('Naval\nunits')},
        {'select_engineers', Mark('All\nengineers')},
        {'select_all_factory_onscreen', Mark('All\nfactories')},
        {'select_inview_idle_mex', Mark('Idle\nmexes')},
        {'select_all_radars', Mark('All\nradars')},
    },
    {Mark('Factories and parts'),
        {'select_next_land_factory', Mark('Land\nfactory')},
        {'select_next_air_factory', Mark('Air\nfactory')},
        {'select_next_naval_factory', Mark('Naval\nfactory')},
        {'split_major_axis', Mark('Split\nin two')},
        {'split_into_groups_4', Mark('Split\nby four')},
        {'split_tech', Mark('Split\nby tech')},
        {'split_layer', Mark('Split\nby layer')},
        {'split_next', Mark('Next\npart')},
        {'revert_selection_set', Mark('Last\nselected')},
    },
    {Mark('View and game'),
        {'track_unit', Mark('Follow\nunit')},
        {'reset_camera', Mark('Reset\nview')},
        {'cam_free', Mark('Free\nview')},
        {'toggle_lifebars', Mark('Life\nbars')},
        {'show_enemy_life', Mark('Enemy\nlife')},
        {'toggle_reclaim_labels', Mark('Reclaim\nlabels')},
        {'toggle_disconnect_screen', Mark('Network\nstate')},
        {'decrease_game_speed', Mark('Game\nslower')},
        {'increase_game_speed', Mark('Game\nfaster')},
        {'reset_game_speed', Mark('Normal\nspeed')},
        {'show_fps', Mark('Speed\nand load')},
    },
}
--- Griff Enhanced's column: actions that act where the mouse is, each with what the player is told to tap for it.
local AT_TAP = {Mark('At the next tap'),
    {'copy_orders', Mark('Copy\norders'), Mark('Tap the unit whose orders to copy')},
    {'upgrade_structure', Mark('Upgrade\nbuilding'), Mark('Tap the building to upgrade')},
    {'cap', Mark('Cap\nbuilding'), Mark('Tap the building to cap')},
    {'set_target_priority', Mark('Target\nthis kind'), Mark('Tap a unit of the kind to target first')},
    {'split_mouse_axis', Mark('Split\nby a line'), Mark('Tap where the line through the middle goes')},
}
--- The panel in FAF's pixels: a row holds an action's name over FAF's words for it and is as high as a finger needs.
local COLUMN, ROW, GAP, MARGIN = 236, 40, 6, 18
local TITLE, HEADING = 42, 26
--- FAF's colours of its key list's rows (keybindings.lua GetLineColor), by turns, and of its words.
local ROW_COLOURS = {'ff202020', 'ff343333'}
local QUIET = 'ff9a9a9a'

--- The profile's actions in the rail, and those of a profile that chose none yet.
local PINNED = 'scfa_griff_keys'
local FIRST_PINNED = {'spreadattack'}
--- As many as the rail has room for: two rows as wide as FAF's multifunction panel, less Keys itself.
local MOST = 7

--- FAF's Distribute orders takes the orders of the unit nearest the mouse (distribute-queue.lua), and a touch screen's
--- mouse is where the last finger was, on the button here: the unit with the most orders stands where it looks.
local function Distribute()
    local place, most = false, 0
    for _, unit in EntityCategoryFilterOut(categories.FACTORY, GetSelectedUnits() or {}) do
        local orders = table.getn(unit:GetCommandQueue() or {})
        if orders > most then
            place, most = unit:GetPosition(), orders
        end
    end
    local fafs = import('/lua/ui/game/hotkeys/distribute-queue.lua')
    fafs.GetMouseWorldPos = place and function() return place end or nil
    local ok, failure = pcall(fafs.DistributeOrders, true)
    fafs.GetMouseWorldPos = nil
    if not ok then
        error(failure, 0)
    end
end

--- FAF's actions by name (keymapper.lua), the player's own ones among them.
local function Actions()
    return import('/lua/keymap/keymapper.lua').GetKeyActions()
end

--- What the player is told to tap for an action of AT_TAP; nil for any other.
local function WhatToTap(name)
    for at = 2, table.getn(AT_TAP) do
        if AT_TAP[at][1] == name then
            return T(AT_TAP[at][3])
        end
    end
end

--- The action that waits for the next tap on the map, or false.
function Waiting()
    local mode, data = unpack(CommandMode.GetCommandMode())
    return mode == 'ping' and data.griffKey or false
end

--- Runs FAF's action `name` as its key does, here and now.
local function Act(name)
    if name == 'spreadattack' then
        Distribute()
    else
        ConExecute(Actions()[name].action)
    end
end

--- Calls `act` for the action `name`; a failure is told in the log.
local function Guarded(act, name)
    local ok, failure = pcall(act, name)
    if not ok then
        WARN('Griff: the key action ' .. name .. ': ' .. tostring(failure))
    end
end

--- A finger's tap on the map with a command mode armed (the engine's TapByPlace), where the mouse is by now: the action
--- that waits for it runs. Whether one did. Nothing else runs it: FAF's mode ends the same way, not as a cancel, by a
--- right click and by a change of the selection, so its end says nothing of a tap, and puts the action away.
function Tapped()
    local name = Waiting()
    if not name then
        return false
    end
    -- The mode first: what changes the selection ends one again, and FAF's splits start the one they find anew.
    CommandMode.EndCommandMode(true)
    Guarded(Act, name)
    return true
end

--- The action of AT_TAP waits for the next tap on the map (Tapped), or, if it does already, no more. It waits in the
--- command mode of FAF's pings (multifunction.lua), which gives no order: so the camera moves meanwhile, and what puts an
--- armed order away puts it away too.
local function WaitForTap(name)
    if Waiting() == name then
        CommandMode.EndCommandMode(true)
        return
    end
    CommandMode.StartCommandMode('ping', {griffKey = name})
    -- An open draft with plans comes first (griff.lua ModeWhileDrafting).
    if Waiting() then
        import('/scfa/modules/lua/ui/griff/griffhud.lua').Say(WhatToTap(name))
    end
end

--- Runs FAF's action `name` as its key does, or lets it wait for a tap.
function Run(name)
    Guarded(WhatToTap(name) and WaitForTap or Act, name)
end

--- Whether the player's touch scheme is Griff Enhanced.
function Enhanced()
    local options = Prefs.GetFromCurrentProfile('options')
    return options and options.touch_scheme == 'griff_enhanced'
end

--- The panel's columns for the player's touch scheme.
local function Columns()
    local columns = {unpack(COLUMNS)}
    if Enhanced() then
        table.insert(columns, AT_TAP)
    end
    return columns
end

--- The actions in the rail, in the order the player put them there, each with its button's two words, less those that
--- this FAF or the touch scheme doesn't have.
function Pinned()
    local words, actions = {}, Actions()
    for _, column in Columns() do
        for at = 2, table.getn(column) do
            words[column[at][1]] = column[at]
        end
    end
    local pinned = {}
    for _, name in Prefs.GetFromCurrentProfile(PINNED) or FIRST_PINNED do
        local entry = words[name]
        if entry and actions[name] then
            local first, second = SplitLabel(entry[2])
            table.insert(pinned, {entry[1], first, second})
        end
    end
    return pinned
end

--- Puts the action in the rail, or takes it out; whether it is there now. A full rail takes no more.
function Pin(name)
    local pinned, there = {}, false
    for _, entry in Pinned() do
        if entry[1] == name then
            there = true
        else
            table.insert(pinned, entry[1])
        end
    end
    local added = not there and table.getn(pinned) < MOST
    if added then
        table.insert(pinned, name)
    end
    Prefs.SetToCurrentProfile(PINNED, pinned)
    SavePreferences()
    return added
end

--- As many of the words as fit the text's width, and dots where some are left out.
local function Fit(text, words)
    local fitting, cut = words, words
    while text:GetStringAdvance(fitting) > text.Width() and string.find(cut, ' ') do
        cut = string.gsub(cut, '%s+%S*$', '')
        fitting = cut .. ' ...'
    end
    text:SetText(fitting)
end

--- A row of the panel: the action's name over FAF's words for it, lit in the faction's colour while it is in the rail.
local function Row(content, entry, colour, words)
    local row = Bitmap(content)
    LayoutHelpers.SetDimensions(row, COLUMN, ROW)
    local name = UIUtil.CreateText(row, string.gsub(T(entry[2]), '\n', ' '), 14, UIUtil.bodyFont)
    name:DisableHitTest()
    LayoutHelpers.AtLeftTopIn(name, row, 8, 4)
    local told = UIUtil.CreateText(row, '', 11, UIUtil.bodyFont)
    told:SetColor(QUIET)
    told:DisableHitTest()
    LayoutHelpers.AtLeftTopIn(told, row, 8, 22)
    LayoutHelpers.SetWidth(told, COLUMN - 14)
    Fit(told, words)
    row.Light = function(pinned)
        row:SetSolidColor(pinned and UIUtil.factionBackColor or colour)
    end
    return row
end

--- The open panel, or false.
local open = false

--- Puts the panel away where it is open.
function Close()
    if open then
        open:Close()
    end
end

--- Opens the panel over the game. `changed` is called when the player put an action in the rail or took one out.
function Open(changed)
    local actions = Actions()
    local told = import('/lua/keymap/keydescriptions.lua').keyDescriptions
    local pinned = {}
    for _, entry in Pinned() do
        pinned[entry[1]] = true
    end
    local shown = Columns()
    local columns, rows = table.getn(shown), 0
    for _, column in shown do
        rows = math.max(rows, table.getn(column) - 1)
    end
    local width = 2 * MARGIN + columns * COLUMN + (columns - 1) * GAP
    local height = TITLE + HEADING + rows * ROW + MARGIN

    import('/scfa/modules/lua/ui/uiscale.lua').Fitted(width + 2 * MARGIN, height + 2 * MARGIN, function()
        local content = Group(GetFrame(0))
        LayoutHelpers.SetDimensions(content, width, height)
        local popup = Popup(GetFrame(0), content)
        local Closed = popup.OnClosed
        popup.OnClosed = function(self)
            open = false
            Closed(self)
        end
        open = popup

        local title = UIUtil.CreateText(content, T('Keys'), 20, UIUtil.titleFont)
        LayoutHelpers.AtLeftTopIn(title, content, MARGIN + 8, 8)
        local help = UIUtil.CreateText(content, T('Tap: do it.  Hold: a button of its own at the left'), 13, UIUtil.bodyFont)
        help:SetColor(QUIET)
        LayoutHelpers.AtRightTopIn(help, content, MARGIN + 8, 14)

        for index, column in shown do
            local left = MARGIN + (index - 1) * (COLUMN + GAP)
            local heading = UIUtil.CreateText(content, T(column[1]), 15, UIUtil.bodyFont)
            heading:SetColor(UIUtil.factionTextColor)
            LayoutHelpers.AtLeftTopIn(heading, content, left + 8, TITLE + 2)
            local line = 0
            for at = 2, table.getn(column) do
                local entry = column[at]
                local name = entry[1]
                if actions[name] then
                    local row = Row(content, entry, ROW_COLOURS[math.mod(line, 2) + 1], LOC(told[name] or ''))
                    LayoutHelpers.AtLeftTopIn(row, content, left, TITLE + HEADING + line * ROW)
                    row.Light(pinned[name])
                    row.HandleEvent = function(self, event)
                        if event.Type == 'ButtonPress' and event.Modifiers.Right then
                            row.Light(Pin(name))
                            changed()
                        elseif event.Type == 'ButtonPress' then
                            popup:Close()
                            Run(name)
                        end
                        return true
                    end
                    line = line + 1
                end
            end
        end
        return popup
    end)
end
