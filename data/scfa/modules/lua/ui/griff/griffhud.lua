-- What the touch scheme Griff shows of its own buttons and words (docs/playing/TOUCH_CONTROLS.md "Griff"), in FAF's own UI and
-- look, at the HUD's factor: the rail's Box, Plus and Groups, in a replay Time, and the undo's button in a row at the
-- top left; under it Keys and the key actions the player put beside it (griffkeys.lua); and the draft's tick and the
-- cross, Griff's Esc, above the construction panel. Each is made as FAF's orders panel makes its buttons (the empty
-- slot's frame, an icon of FAF's own in it, FAF's glow pulsing under a finger and a selected order's edge while lit).
-- The hints stand where FAF prints its own messages (textdisplay.lua, as its PrintText), and the waypoint a resting
-- finger marked for deletion under FAF's own Cancel icon (mousetooltips.lua). The touch layer keeps the fingers: one on
-- Box, Plus, the undo's button, the tick or the cross is its own, as a thumb may hold Plus while another finger taps (it
-- lays a view of its own where this reports each, Griff_HudPlaces), and it says how they look (Griff_Hud). Groups, Time,
-- Keys and the actions are FAF's clicks'. The rail moves beside a window the player keeps open on its place, such as the
-- minimap (Stand). Each piece steps aside while something else the player opened of FAF's lies over it (opened.lua), or
-- a window the rail has no room beside, and all of them while the player hides FAF's UI (gamemain.lua HideGameUI). What Griff shows on the map
-- is griffmap.lua's. griff.lua makes the pieces with the game's UI and runs Frame each frame.

local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local Group = import('/lua/maui/group.lua').Group
local StatusBar = import('/lua/maui/statusbar.lua').StatusBar
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local UIUtil = import('/lua/ui/uiutil.lua')
local WorldView = import('/lua/ui/game/worldview.lua')
local Keys = import('/scfa/modules/lua/ui/griff/griffkeys.lua')
local Opened = import('/scfa/modules/lua/ui/griff/opened.lua')
local Places = import('/scfa/modules/lua/ui/hud/places.lua')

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

local function N(count, one, many, ...)
    local mod = Lang()
    if mod and type(rawget(mod, 'N')) == 'function' then
        return mod.N(count, one, many, unpack(arg))
    end
    return string.format(count == 1 and one or many, count, unpack(arg))
end

--- The row's place in FAF's pixels at the HUD's factor: the top an H under FAF's panels at the left edge (138 of its
--- lines, the multifunction panel's bottom), the left as far in as the multifunction panel's buttons; its buttons as
--- far apart as FAF's orders grid has them (cells of 50 for a bitmap of 48), the undo's button a gap of a quarter
--- button after the rail. The draft's tick and cross that gap above the construction panel and left of the column at
--- the right (FAF's avatars), and as far apart.
local TOP, LEFT, GAP, UNDO_GAP = 145, 10, 2, 12
--- How high FAF's orders and construction panels stand at the screen's bottom, in FAF's pixels, and how high its view of
--- a unit stands over that at most (unitview_mini.lua PositionWindow, a replay's): the rail keeps above them.
local PANELS, UNIT_VIEW = 120, 140
--- How many buttons Keys' rows have side by side: as wide as the multifunction panel above them.
local KEYS_ACROSS = 4
--- A selected order's edge, cut from FAF's art of one (orders/move_btn_up_sel: its frame and its edge, this far in from
--- each side of its 48), laid over the button while it is lit.
local SELECTED = '/textures/ui/common/game/orders/move_btn_up_sel.dds'
local EDGE, SIDE = 7, 48
--- The frame of Griff's own buttons: dark glass in a steel rim with cyan marks on its sides, drawn at 112 pixels a
--- side for the screens of phones and tablets and laid at FAF's order buttons' size, SIDE.
local KEY_FRAME = '/scfa/textures/ui/griff-key.dds'
--- FAF's glow over an order button under the mouse (orders.lua CreateOrderGlow): it pulses up to its brightest and back
--- at this rate a second.
local GLOW, GLOW_RATE = 0.4, 1.2
--- An icon in a button as wide as FAF's order icons are in theirs, in FAF's pixels of its 48.
local ICON_WIDTH = 38
--- The construction panel's icon of the selection (its tabs' 56 x 32), and the part of it that is the glyph: left, top,
--- right and bottom in its pixels.
local SELECT_ICON = '/game/construction-tab_btn/units-select_icon_bmp.dds'
local SELECT_GLYPH = {11, 8, 46, 24}
local ICON_SIZE = {56, 32}
--- Time keeps the replay bar's events view open or lets it go, as its Events button does (replay_timeline.lua
--- TogglePinned; Toggle on a bar without it), and nothing else opens the view: at the screen's bottom, where the mouse
--- rests to open it, a finger only moves the map. Its icon FAF's clock
--- of a unit's build time (unitview's), as large as FAF's order icons. The bar is FAF's own (3841 and later), else the
--- engine's, which the gamemain hook makes where FAF has none.
local TIMELINES = {'/lua/ui/game/replay_timeline.lua', '/scfa/modules/lua/ui/game/replay_timeline.lua'}
local CLOCK_ICON = '/game/unit-over/icon-clock_large_bmp.dds'
--- The draft's tick, FAF's tick of the faction's skin (multifunction.lua's map options), and its cross, FAF's Cancel
--- (mousetooltips.lua), each as large as FAF's order icons; the tick's art is a small one.
local TICK_ICON = '/game/temp_textures/checkmark.dds'
local CROSS_ICON = '/game/orders-panel/no-parking_bmp.dds'
local TICK_SIDE, CROSS_SIDE = 30, 38

--- How the touch layer has Box and Plus (Rail's Look, two bits each): idle, held while a finger is on it, lit for the
--- next action; and its bits for a finger on the tick, the cross, the undo's button and the tick with Plus's +.
local IDLE, HELD, LIT = 0, 1, 2
local TICK_HELD, CROSS_HELD, UNDO_HELD, TICK_PLUS_HELD = 16, 32, 64, 128
--- The undo's button as the touch layer has it (GriffInput.h kHudUndo*): none, offered, waiting for its undo.
local UNDO_NONE, UNDO_WAITING = 0, 2

--- What griff.lua's Hint says, by Griff.cpp's kHint* and the control groups' hook's, with its number where it counts.
local Words = {
    [1] = function() return T('No free resource here') end,
    [2] = function() return T('Taken') end,
    [3] = function() return T('Draft is full') end,
    [4] = function() return T('No plan yet') end,
    [5] = function() return T('No engineer') end,
    [6] = function() return T('All plans are on buildings') end,
    [7] = function(number)
        return N(number, '%d plan was on a building', '%d plans were on buildings')
    end,
    [8] = function() return T('Tick or cross the draft first') end,
    [9] = function(number)
        return N(number, '%d plan was not ordered', '%d plans were not ordered')
    end,
    [10] = function() return T('Empty group: rest to store') end,
    [11] = function() return T('Nothing selected') end,
    [12] = function(number) return T('Group %d stored', number) end,
    [13] = function() return T('Cancelled') end,
    [14] = function() return T('Undone in part') end,
    [15] = function() return T('Not undone') end,
    [16] = function() return T('Not deleted') end,
}
--- How FAF prints its own messages (userInit.lua PrintText): this size, white, in the screen's middle; a hint goes
--- sooner.
local HINT_SIZE, HINT_SECONDS = 14, 2

--- The pieces, once Create made them: the row, its buttons by name, the undo's, the tick and the cross, the mark; and
--- whether Groups shows the group icons (griffgroups.lua).
local pieces = false
local groupsShown = true

--- A hint where FAF prints its own messages (textdisplay.lua PrintToScreen, which userInit.lua's PrintText calls), as a
--- PC player sees the game's own words: in the screen's middle, fading out as they do.
function Say(words)
    import('/lua/ui/game/textdisplay.lua').PrintToScreen({
        text = words,
        size = HINT_SIZE,
        color = 'ffffffff',
        duration = HINT_SECONDS,
        location = 'center',
    })
end

--- The engine's hint `kind`, with its number where it counts.
function Hint(kind, number)
    local words = Words[kind]
    if type(words) == 'function' then
        words = words(number or 0)
    end
    if not words then
        error('no words for hint ' .. tostring(kind))
    end
    Say(words)
end

--- Whether the group icons show (Groups), which griffgroups.lua asks each frame.
function GroupsShown()
    return groupsShown
end

--- A button as FAF's orders panel makes one without an order of its own, in Griff's key frame (KEY_FRAME): the glow FAF
--- lays over an order button under the mouse, and a selected order's edge while lit (cut from its art: the four sides of
--- FAF's _btn_up_sel, its middle left for the icon). Under a finger it takes the press for itself, so that nothing
--- reaches the map beneath.
local function OrderButton(parent, name)
    local button = Bitmap(parent, KEY_FRAME)
    LayoutHelpers.SetDimensions(button, SIDE, SIDE)
    button.name = name
    button.glow = Bitmap(button, UIUtil.UIFile('/game/orders/glow-02_bmp.dds'))
    LayoutHelpers.AtCenterIn(button.glow, button)
    button.glow:DisableHitTest()
    button.glow:SetAlpha(0)
    button.pulse = false
    button.edges = {}
    local cut = EDGE / SIDE
    -- Top, bottom, left and right: the part of the selected art (u0, v0, u1, v1) and where it lies in the button.
    for _, part in {{0, 0, 1, cut}, {0, 1 - cut, 1, 1}, {0, cut, cut, 1 - cut}, {1 - cut, cut, 1, 1 - cut}} do
        -- A local of each side's own for the layout's functions.
        local side = part
        local edge = Bitmap(button, SELECTED)
        edge:SetUV(side[1], side[2], side[3], side[4])
        edge.Left:Set(function() return button.Left() + side[1] * button.Width() end)
        edge.Top:Set(function() return button.Top() + side[2] * button.Height() end)
        edge.Width:Set(function() return (side[3] - side[1]) * button.Width() end)
        edge.Height:Set(function() return (side[4] - side[2]) * button.Height() end)
        edge:DisableHitTest()
        -- By its alpha, as the glow: showing the button shows what it holds.
        edge:SetAlpha(0)
        table.insert(button.edges, edge)
    end
    button.HandleEvent = function(self, event)
        return true
    end
    return button
end

--- How a button looks this frame: a finger that came onto it lights FAF's glow at its brightest at once, which pulses
--- while the finger stays, as FAF's over an order button under the mouse, and fades from where it is when the finger
--- lifted or after a press the button took for itself (Flash), so that a tap shows too; while it is lit the selected
--- order's edge.
local function Look(button, held, lit, delta)
    local pulse = button.pulse
    if held and not (pulse and pulse.held) then
        pulse = {alpha = GLOW, rising = false, held = true}
    elseif held then
        local alpha = pulse.alpha + (pulse.rising and 1 or -1) * delta * GLOW_RATE
        if alpha > GLOW then
            alpha, pulse.rising = GLOW, false
        elseif alpha < 0 then
            alpha, pulse.rising = 0, true
        end
        pulse.alpha = alpha
    elseif pulse then
        pulse.held = false
        pulse.alpha = pulse.alpha - delta * GLOW_RATE
        if pulse.alpha <= 0 then
            pulse = false
        end
    end
    if pulse or button.pulse then
        button.glow:SetAlpha(pulse and pulse.alpha or 0)
    end
    button.pulse = pulse
    if button.lit ~= lit then
        button.lit = lit
        for _, edge in button.edges do
            edge:SetAlpha(lit and 1 or 0)
        end
    end
end

--- A texture of the faction's skin, or where its skin has none (the construction panel's tab icons are UEF's and Aeon's
--- alone), UEF's, as FAF's own mouse tooltips take its Select icon. Lazily, as UIUtil.SkinnableFile: the session sets
--- the player's skin only at its first update (gamemain.lua OnFirstUpdate), after the HUD is made.
local function SkinOrUef(spec)
    return function()
        local file = UIUtil.UIFile(spec)
        if DiskGetFileInfo(file) then
            return file
        end
        return '/textures/ui/uef/game' .. string.sub(spec, string.len('/game') + 1)
    end
end

--- An icon of FAF's own in a button: the glyph of a texture (`glyph`, in its pixels of `size`), as wide as FAF's order
--- icons are in theirs.
local function Icon(button, texture, glyph, size)
    local icon = Bitmap(button, texture)
    local left, top, right, bottom = unpack(glyph)
    icon:SetUV(left / size[1], top / size[2], right / size[1], bottom / size[2])
    LayoutHelpers.SetDimensions(icon, ICON_WIDTH, ICON_WIDTH * (bottom - top) / (right - left))
    LayoutHelpers.AtCenterIn(icon, button)
    icon:DisableHitTest()
    return icon
end

--- A whole texture of FAF's in a button, `side` of FAF's pixels each way.
local function WholeIcon(button, texture, side)
    local icon = Bitmap(button, texture)
    LayoutHelpers.SetDimensions(icon, side, side)
    LayoutHelpers.AtCenterIn(icon, button)
    icon:DisableHitTest()
    return icon
end

--- A label in FAF's font in a button, as FAF writes on its order buttons (orders.lua ButtonTextFunc): white with a
--- shadow.
local function Label(button, text, size)
    local label = UIUtil.CreateText(button, text, size, UIUtil.bodyFont)
    label:SetColor('ffffffff')
    label:SetDropShadow(true)
    LayoutHelpers.AtCenterIn(label, button)
    label:DisableHitTest()
    return label
end

--- A press a button took for itself (OnPress): FAF's glow at its brightest, which fades from there (Look).
local function Flash(button)
    button.pulse = {alpha = GLOW, rising = false, held = false}
    button.glow:SetAlpha(GLOW)
end

--- FAF's press on a button does `act`, with FAF's sound of an order button's press and its glow (Flash).
local function OnPress(button, act)
    button.HandleEvent = function(self, event)
        if event.Type == 'ButtonPress' or event.Type == 'ButtonDClick' then
            PlaySound(Sound({Bank = 'Interface', Cue = 'UI_Action_MouseDown'}))
            Flash(button)
            act()
        end
        return true
    end
end

--- Time, in a replay with a timeline bar; false elsewhere. The bar's function is looked up at each press, as its key
--- binding does.
local function TimelineButton(row)
    if not SessionIsReplay() then
        return false
    end
    local timeline = false
    for _, file in TIMELINES do
        if DiskGetFileInfo(file) then
            timeline = file
            break
        end
    end
    if not timeline then
        return false
    end
    local bar = import(timeline)
    if type(bar.Toggle) ~= 'function' then
        error(timeline .. ' has no Toggle')
    end
    -- The bar asks where the mouse is each frame, and that is where the last finger was: for the bar it is at the top.
    bar.GetMouseScreenPos = function()
        return Griff_Wanted() and {0, 0} or GetMouseScreenPos()
    end
    local button = OrderButton(row, 'timeline')
    button.icon = WholeIcon(button, UIUtil.SkinnableFile(CLOCK_ICON), ICON_WIDTH)
    OnPress(button, function()
        local module = import(timeline)
        local toggle = module.TogglePinned or module.Toggle
        toggle()
    end)
    return button
end

local MadeKeysRows

--- Keys and the key actions the player put beside it, in rows under the rail's `above`, made anew when those change.
local function KeysRows(parent, above)
    local rows = Group(parent)
    rows:DisableHitTest()
    rows.Depth:Set(100)
    LayoutHelpers.Below(rows, above, GAP)
    local buttons = {}
    local function Add(name, first, second, act)
        local button = OrderButton(rows, name)
        local at = table.getn(buttons)
        if at == 0 then
            LayoutHelpers.AtLeftTopIn(button, rows)
        elseif math.mod(at, KEYS_ACROSS) == 0 then
            LayoutHelpers.Below(button, buttons[at + 1 - KEYS_ACROSS], GAP)
        else
            LayoutHelpers.RightOf(button, buttons[at], GAP)
        end
        if second then
            LayoutHelpers.AtVerticalCenterIn(Label(button, first, 11), button, -6)
            LayoutHelpers.AtVerticalCenterIn(Label(button, second, 11), button, 6)
        else
            Label(button, first, 12)
        end
        OnPress(button, act)
        table.insert(buttons, button)
    end
    Add('keys', T('Keys'), false, function()
        Keys.Open(function()
            pieces.keys:Destroy()
            pieces.keys = MadeKeysRows(parent, above)
        end)
    end)
    for _, action in Keys.Pinned() do
        local name = action[1]
        Add(name, action[2], action[3], function() Keys.Run(name) end)
    end
    rows.buttons = buttons
    -- What the rows cover, which the tap help reads of every control.
    local last = table.getn(buttons) - 1
    LayoutHelpers.SetDimensions(rows, (math.min(last, KEYS_ACROSS - 1) + 1) * (SIDE + GAP),
        (math.floor(last / KEYS_ACROSS) + 1) * (SIDE + GAP))
    return rows
end

--- KeysRows, or false when they fail: a failure costs the key actions alone, not the rail, also when they are made
--- anew after the player put an action in or took one out (Frame would show the destroyed rows each frame).
MadeKeysRows = function(parent, above)
    local made, rows = pcall(KeysRows, parent, above)
    if not made then
        WARN('Griff: hud: the key actions: ' .. tostring(rows))
        return false
    end
    return rows
end

--- The rail's own place, at the HUD's scale also after that changes.
local function AtHome(row, parent)
    LayoutHelpers.AtLeftTopIn(row, parent, LEFT, TOP)
end

--- The row (the user's decision of 2026-11-13: at the top left, where FAF's panels leave the map's edge free): Box,
--- with FAF's own icon for selecting (the construction panel's selection tab, FAF's Select of its mouse tooltips);
--- Plus, Shift's +; Groups, with three units in brackets; in a replay Time, with FAF's clock; and after a gap the
--- undo's button, with FAF's avatar bar of the time it has left at its bottom, as the commander's avatar has its
--- health. The draft's tick and cross, placed each frame by the panels.
function Create(parent)
    local row = Group(parent)
    row:DisableHitTest()
    AtHome(row, parent)
    row.Depth:Set(100)

    local box = OrderButton(row, 'box')
    LayoutHelpers.AtLeftTopIn(box, row)
    box.icon = Icon(box, SkinOrUef(SELECT_ICON), SELECT_GLYPH, ICON_SIZE)

    -- Plus is Shift, which FAF's icons have no picture of: its +, as FAF writes on its order buttons.
    local plus = OrderButton(row, 'plus')
    LayoutHelpers.RightOf(plus, box, GAP)
    plus.label = Label(plus, '+', 34)

    local groups = OrderButton(row, 'groups')
    LayoutHelpers.RightOf(groups, plus, GAP)
    -- The map keeps the player's colour. The key shows whether the counts are visible, even without colour.
    local signs = import('/scfa/modules/lua/ui/remaster/signs.lua')
    local shown = signs.Symbol('groups', '72ebff', 72)
    local hidden = signs.Symbol('groupsHidden', 'b4c6cf', 72)
    if shown and hidden then
        groups.icon = WholeIcon(groups, groupsShown and shown or hidden, 36)
    else
        groups.label = Label(groups, groupsShown and T('On') or T('Off'), 14)
    end
    OnPress(groups, function()
        groupsShown = not groupsShown
        if shown and hidden then
            groups.icon:SetTexture(groupsShown and shown or hidden)
        else
            groups.label:SetText(groupsShown and T('On') or T('Off'))
        end
    end)

    -- A failure costs Time alone, not the rail.
    local made, timeline = pcall(TimelineButton, row)
    if not made then
        WARN('Griff: hud: the timeline\'s button: ' .. tostring(timeline))
        timeline = false
    end
    if timeline then
        LayoutHelpers.RightOf(timeline, groups, GAP)
    end

    local undo = OrderButton(row, 'undo')
    LayoutHelpers.RightOf(undo, timeline or groups, UNDO_GAP)
    undo.label = Label(undo, T('Undo'), 12)
    LayoutHelpers.AtVerticalCenterIn(undo.label, undo, -3)
    undo.bar = StatusBar(undo, 0, 1, false, false, UIUtil.SkinnableFile('/game/avatar/health-bar-back_bmp.dds'),
        UIUtil.SkinnableFile('/game/avatar/health-bar.dds'), true, 'Griff undo time')
    LayoutHelpers.AtLeftIn(undo.bar, undo, 9)
    LayoutHelpers.AtRightBottomIn(undo.bar, undo, 9, 9)
    LayoutHelpers.SetHeight(undo.bar, 5)
    undo.bar.Width:Set(function() return undo.bar.Right() - undo.bar.Left() end)
    undo.bar:DisableHitTest(true)
    undo:Hide()

    -- What the row covers, which the tap help reads of every control.
    row.Width:Set(function() return undo.Right() - row.Left() end)
    row.Height:Set(box.Height)

    local keys = MadeKeysRows(parent, row)

    -- The draft's tick and the cross, placed by the panels each frame either shows (PlaceTickAndCross).
    local tick = OrderButton(parent, 'tick')
    tick.Depth:Set(100)
    LayoutHelpers.AtLeftTopIn(tick, parent)
    tick.icon = WholeIcon(tick, UIUtil.SkinnableFile(TICK_ICON), TICK_SIDE)
    tick:Hide()
    -- The tick with Plus's + in its top right corner, as Plus writes it: the tick with Plus lit, in one tap.
    local tickPlus = OrderButton(parent, 'tickplus')
    tickPlus.Depth:Set(100)
    LayoutHelpers.AtLeftTopIn(tickPlus, parent)
    tickPlus.icon = WholeIcon(tickPlus, UIUtil.SkinnableFile(TICK_ICON), TICK_SIDE)
    LayoutHelpers.AtCenterIn(tickPlus.icon, tickPlus, 4, -4)
    tickPlus.label = Label(tickPlus, '+', 24)
    LayoutHelpers.AtCenterIn(tickPlus.label, tickPlus, -10, 11)
    tickPlus:Hide()
    local cross = OrderButton(parent, 'cross')
    cross.Depth:Set(100)
    LayoutHelpers.AtLeftTopIn(cross, parent)
    cross.icon = WholeIcon(cross, UIUtil.SkinnableFile(CROSS_ICON), CROSS_SIDE)
    cross:Hide()

    local mark = Bitmap(parent, UIUtil.SkinnableFile('/game/orders-panel/no-parking_bmp.dds'))
    mark:DisableHitTest()
    mark.Depth:Set(99)
    mark.Left:Set(0)
    mark.Top:Set(0)
    mark:Hide()

    pieces = {parent = parent, row = row, box = box, plus = plus, groups = groups, timeline = timeline, undo = undo, keys = keys,
        tick = tick, cross = cross, tickplus = tickPlus, mark = mark, said = {}, looks = 0}
end

--- Whether a box and one of the boxes the player opened (left, top, right and bottom of each) share more than an edge.
local function Covered(left, top, right, bottom, opened)
    for at = 1, table.getn(opened), 4 do
        if left < opened[at + 2] and opened[at] < right and top < opened[at + 3] and opened[at + 1] < bottom then
            return true
        end
    end
    return false
end

--- Where the rail stands, `width` by `height`, whose place is `left`, `top`: there, or while a window (`windows`: left,
--- top, right and bottom of each) lies over it, a gap under that window, else a gap right of it, where it is clear of
--- all of them and ends before `right` and `bottom`. It keeps off what else FAF shows there: `kept` is lists of boxes,
--- each tried only where the one before leaves no place. Without a place it stays, and its pieces step aside.
function Stand(left, top, width, height, gap, windows, kept, right, bottom)
    if not Covered(left, top, left + width, top + height, windows) then
        return left, top
    end
    local places = {}
    for at = 1, table.getn(windows), 4 do
        table.insert(places, {left, windows[at + 3] + gap})
    end
    for at = 1, table.getn(windows), 4 do
        table.insert(places, {windows[at + 2] + gap, top})
    end
    for _, boxes in kept do
        for _, place in places do
            local x, y = place[1], place[2]
            if x >= left and y >= top and x + width <= right and y + height <= bottom
                    and not Covered(x, y, x + width, y + height, windows)
                    and not Covered(x, y, x + width, y + height, boxes) then
                return x, y
            end
        end
    end
    return left, top
end

--- What the rail keeps off beside a window, as Stand takes it: a mission's speaker with the words while they show, and
--- the view of a unit. That comes and goes with each selection, so the rail first looks for a place that is clear of
--- where it may come, over the panels, and only then for one that is clear of it now.
local function Kept(parent)
    local may, now = {}, {}
    local function Take(list, left, top, right, bottom)
        for _, value in {left, top, right, bottom} do
            table.insert(list, value)
        end
    end
    local function TakeShown(control)
        if control and Opened.Shows(control) then
            for _, list in {may, now} do
                Take(list, Opened.OnScreen(control))
            end
        end
    end
    -- FAF's or a mod's own: one that is made otherwise costs its box alone.
    pcall(function()
        local speaker = import('/lua/ui/game/missiontext.lua').controls
        if speaker.movieBrackets then
            TakeShown(speaker.movieBrackets)
            TakeShown(speaker.movieBrackets.panel)
        end
        for _, line in speaker.subtitles and speaker.subtitles.text or {} do
            TakeShown(line)
        end
    end)
    pcall(function()
        local unit = import('/lua/ui/game/unitview.lua').controls.bg
        TakeShown(unit)
        if Places.PlaceOf('unit') then
            Take(may, Opened.OnScreen(unit)) -- where the player put it
            return
        end
        Take(may, unit.Left(), parent.Bottom() - LayoutHelpers.ScaleNumber(UNIT_VIEW) - unit.Height(), unit.Right(),
            parent.Bottom())
    end)
    return {may, now}
end

--- The controls that the player places together (hud/places.lua): the rail with Keys' rows, or the draft's tick, its cross
--- and the tick with Plus's +.
function Pieces(part)
    local found = {}
    for _, name in pieces and (part == 'rail' and {'row', 'keys'} or {'tick', 'cross', 'tickplus'}) or {} do
        if pieces[name] and not IsDestroyed(pieces[name]) then
            table.insert(found, pieces[name])
        end
    end
    return found
end

--- The rail beside the windows that lie on its place (Stand), and back once none does. Where the player put it, and
--- while it is being put somewhere, it stays.
local function PlaceRail(windows)
    if Places.Fixed('rail') then
        windows = {}
    end
    if not windows[1] and not pieces.moved then
        return
    end
    local parent, row, keys = pieces.parent, pieces.row, pieces.keys
    if not windows[1] then
        AtHome(row, parent)
        pieces.moved = false
        return
    end
    local left, top = parent.Left() + LayoutHelpers.ScaleNumber(LEFT), parent.Top() + LayoutHelpers.ScaleNumber(TOP)
    local width, height = row.Width(), row.Height()
    if keys then
        width, height = math.max(width, keys.Width()), keys.Bottom() - row.Top()
    end
    local x, y = Stand(left, top, width, height, LayoutHelpers.ScaleNumber(GAP), windows, Kept(parent), parent.Right(),
        parent.Bottom() - LayoutHelpers.ScaleNumber(PANELS))
    if x ~= row.Left() or y ~= row.Top() then
        row.Left:Set(x)
        row.Top:Set(y)
        pieces.moved = true
    end
end

--- A piece shows where it is wanted and nothing the player opened lies over it; whether it steps aside.
local function Show(piece, wanted, opened)
    local left, top, right, bottom = Opened.OnScreen(piece)
    local aside = wanted and Covered(left, top, right, bottom, opened)
    if wanted and not aside then
        piece:Show()
    else
        piece:Hide()
    end
    return aside
end

--- The marked waypoint, under FAF's Cancel icon, while FAF's cursor hovers its very command: lifting the finger takes
--- it out.
local function Mark(hidden)
    local mark = pieces.mark
    local x, y, z, hovered = Griff_Marked()
    local view = WorldView.viewLeft
    if hidden or not x or not hovered or not view then
        mark:Hide()
        return
    end
    local at = view:Project(Vector(x, y, z))
    mark.Left:Set(view.Left() + at[1] - mark.Width() / 2)
    mark.Top:Set(view.Top() + at[2] - mark.Height() / 2)
    mark:Show()
end

--- The draft's tick and the cross while either shows: the tick a gap above the construction panel's top (`anchors.top`,
--- the map's bottom where it does not show) and left of the column at the right (`anchors.left`, the map's right), the
--- cross a gap left of it, where it stands also while the tick does not show, and the tick with Plus's + a gap above
--- the tick, where it leaves both in their places.
local function PlaceTickAndCross(anchors)
    if Places.Fixed('draft') then
        anchors = {top = -1, left = -1} -- the player's place for them is measured from the map's corner
    end
    local view = WorldView.viewLeft
    local tick, cross = pieces.tick, pieces.cross
    local gap = LayoutHelpers.ScaleNumber(UNDO_GAP)
    local bottom = anchors.top >= 0 and anchors.top or (view and view.Bottom() or 0)
    local right = anchors.left >= 0 and anchors.left or (view and view.Right() or 0)
    tick.Left:Set(right - gap - tick.Width())
    tick.Top:Set(bottom - gap - tick.Height())
    cross.Left:Set(tick.Left() - gap - cross.Width())
    cross.Top:Set(tick.Top())
    local tickPlus = pieces.tickplus
    tickPlus.Left:Set(tick.Left())
    tickPlus.Top:Set(tick.Top() - gap - tickPlus.Height())
end

--- Each frame of the session's UI: Box and Plus as the touch layer has them, Groups as it is, the undo's button with
--- its time, the draft's tick while the draft is open and the cross while Griff's Esc has something to put away
--- (`anchors`: where the construction panel and the column at the right begin, griff.lua DraftAnchors) and the tick
--- with Plus's + while the plans it queues after the builders' orders get built (`queues`, griff.lua PlansCanFollow),
--- each stepping aside from what the player opened (`opened`, opened.lua's boxes; the rail moves beside the windows among
--- them, `windows`) and all of them while FAF's UI is hidden (`hidden`); where Box, Plus, the
--- undo's button, the tick, the cross and the tick with Plus's + are, for the touch layer's fingers, where that
--- changed; the marked waypoint. `delta`: the frame's seconds, for the glow's pulse.
function Frame(opened, delta, anchors, hidden, queues, windows)
    if not pieces then
        return
    end
    PlaceRail(windows or {})
    local looks, undoShown, undoLeft = Griff_Hud()
    local boxLook, plusLook = math.mod(looks, 4), math.mod(math.floor(looks / 4), 4)
    local function Bit(value)
        return math.mod(math.floor(looks / value), 2) == 1
    end
    -- A finger came onto Box or Plus: FAF's sound of an order button's press.
    local wasBox, wasPlus = math.mod(pieces.looks, 4), math.mod(math.floor(pieces.looks / 4), 4)
    if (boxLook == HELD and wasBox ~= HELD) or (plusLook == HELD and wasPlus ~= HELD) then
        PlaySound(Sound({Bank = 'Interface', Cue = 'UI_Action_MouseDown'}))
    end
    pieces.looks = looks
    Look(pieces.box, boxLook == HELD, boxLook == LIT, delta)
    Look(pieces.plus, plusLook == HELD, plusLook == LIT, delta)
    -- The symbol already shows the state. The selected order's edge puts a black tab over its lower corner.
    Look(pieces.groups, false, false, delta)
    Look(pieces.undo, Bit(UNDO_HELD), false, delta)
    Look(pieces.tick, Bit(TICK_HELD), false, delta)
    Look(pieces.cross, Bit(CROSS_HELD), false, delta)
    Look(pieces.tickplus, Bit(TICK_PLUS_HELD), false, delta)
    local undo = pieces.undo
    undo.label:SetText(undoShown == UNDO_WAITING and T('Undo...') or T('Undo'))
    undo.bar:SetValue(undoShown == UNDO_WAITING and 0 or undoLeft)
    -- shown too while the player gives them a place (hud/editor.lua)
    local arranging = Places.Arranging()
    local drafting = Griff_DraftPlans() >= 0 or arranging
    -- The cross is Griff's Esc: it shows while the draft, an armed command mode or the selection is there to put away.
    local escapes = drafting or Griff_Escapes()
    if escapes then
        PlaceTickAndCross(anchors)
    end
    local shown = not hidden
    if hidden then
        -- A mission's scene began, say: the keys' panel would lie over it.
        Keys.Close()
    end
    local places = {}
    -- Each piece in the touch layer's order, whether it is wanted, and whether only this frame knows that: the touch
    -- layer does not know the builders' orders.
    for _, item in {{'box', true}, {'plus', true}, {'undo', undoShown ~= UNDO_NONE}, {'tick', drafting},
            {'cross', escapes}, {'tickplus', drafting and (queues or arranging), true}} do
        local piece = pieces[item[1]]
        local wanted = shown and item[2]
        local aside = Show(piece, wanted, opened)
        for _, side in {Opened.OnScreen(piece)} do
            table.insert(places, side)
        end
        -- Hidden with FAF's UI, a piece the touch layer knows is aside: its view takes no finger; so is one that only
        -- this frame knows is not wanted.
        table.insert(places, (aside or (hidden and item[2]) or (item[3] and not wanted)) and 1 or 0)
    end
    Show(pieces.groups, shown, opened)
    if pieces.timeline then
        Look(pieces.timeline, false, false, delta)
        Show(pieces.timeline, shown, opened)
    end
    if pieces.keys then
        -- An action that waits for a tap lights its button, or Keys where it has none in the rail.
        local waiting = Keys.Waiting()
        local lit = false
        for _, button in pieces.keys.buttons do
            lit = lit or (waiting and button.name == waiting)
        end
        for _, button in pieces.keys.buttons do
            Look(button, false, waiting and button.name == (lit and waiting or 'keys'), delta)
            Show(button, shown, opened)
        end
    end
    local same = table.getn(places) == table.getn(pieces.said)
    for at, value in places do
        same = same and value == pieces.said[at]
    end
    if not same then
        pieces.said = places
        Griff_HudPlaces(unpack(places))
    end
    Mark(hidden)
end
