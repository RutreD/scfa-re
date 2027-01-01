-- The player's own arrangement of the match's interface: which parts of FAF's HUD and of the touch buttons have a place
-- and a size of their own (made in editor.lua, Options > Interface > Arrange the interface), kept in the profile and
-- given to the parts' controls. The engine draws a part elsewhere and larger or smaller and finds the mouse there
-- (Control:SetPlacement); FAF's own layout of it stays, so its scripts and mods, which slide panels by it, go on as they
-- are.
--
-- A place is kept for each of FAF's layouts (the layout key), as they put the parts at other edges. It says how far from
-- FAF's place a part is, in units of the interface's scale, and is measured from the edge or corner that the part belongs
-- to: a smaller window or another interface size keeps it there. Parts are made anew now and then (a layout pass, the key
-- actions beside Griff's rail) and grow (a list that opens beside a button, one more player in the score), so a watch
-- gives the controls their place again: a part is always drawn inside the window, with all that hangs on it.
--
-- In the menus there is no HUD to measure: the parts are then where FAF's layouts put them (`Usual`), and only their
-- places are kept.
--
-- Engine functions are looked up with rawget: FAF's Lua errors on reading a global that doesn't exist.

local Group = import('/lua/maui/group.lua').Group
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Chrome = import('/scfa/modules/lua/ui/remaster/chrome.lua')
local Prefs = import('/lua/user/prefs.lua')
local UIUtil = import('/lua/ui/uiutil.lua')
local UiScale = import('/scfa/modules/lua/ui/uiscale.lua')
local Mark = import('/scfa/modules/lua/ui/launcher/lang.lua').Mark

local KEY = 'scfa_hud_places'

--- The smallest and the largest size of a part, times the interface's.
Least, Most = 0.5, 2.5

--- How often the watch looks, in seconds; each frame at a part whose lists open `beside` it, as they would show at FAF's
--- place first.
local WATCH = 0.25

--- A file of the match's interface that is loaded, or nil: importing one here would build parts of it.
local function Loaded(file)
    local modules = rawget(_G, '__modules')
    return modules and modules[file] or nil
end

--- The controls named by `names` in the table `group` of a file of FAF's; those it has not made are left out. Some of
--- FAF's panels keep their pictures beside them, as fields of theirs with the same parent (the multifunction panel's):
--- they belong to it too.
local function From(file, group, names)
    return function()
        local module = Loaded(file)
        local controls = module and rawget(module, group)
        local found = {}
        for _, name in controls and names or {} do
            local control = rawget(controls, name)
            if control and not IsDestroyed(control) then
                table.insert(found, control)
                local parent = control:GetParent()
                for _, beside in control do
                    if type(beside) == 'table' and rawget(beside, '_c_object') and not IsDestroyed(beside)
                        and beside.GetParent and beside:GetParent() == parent then
                        table.insert(found, beside)
                    end
                end
            end
        end
        return found
    end
end

--- The touch buttons of Griff (griffhud.lua), `part` of them.
local function Touch(part)
    return function()
        local hud = Loaded('/scfa/modules/lua/ui/griff/griffhud.lua')
        return hud and hud.Pieces(part) or {}
    end
end

--- The parts: `id` in the profile, the name the player reads, `controls` (all that belong to it) and `arrow`, FAF's mark
--- of a panel that is slid out while it is checked. The first control says how large an empty part is. `beside`: lists
--- open beside it. `touch`: a touch screen's alone.
Parts = {
    { id = 'economy', title = Mark('Economy'), arrow = 'collapseArrow',
        controls = From('/lua/ui/game/economy.lua', 'GUI', { 'bg', 'collapseArrow' }) },
    { id = 'filters', title = Mark('Map buttons'), arrow = 'collapseArrow', beside = true,
        controls = From('/lua/ui/game/multifunction.lua', 'controls', { 'bg', 'collapseArrow' }) },
    { id = 'tabs', title = Mark('Menu'),
        controls = From('/lua/ui/game/tabs.lua', 'controls', { 'parent', 'collapseArrow' }) },
    { id = 'score', title = Mark('Players'), arrow = 'collapseArrow',
        -- scoreBoard: 4z0t's ScoreBoard, a UI mod that many play with, makes it in place of FAF's
        controls = From('/lua/ui/game/score.lua', 'controls', { 'bg', 'collapseArrow', 'scoreBoard' }) },
    { id = 'avatars', title = Mark('Commander and idle units'), arrow = 'collapseArrow',
        controls = From('/lua/ui/game/avatars.lua', 'controls', { 'avatarGroup', 'collapseArrow' }) },
    { id = 'groups', title = Mark('Control groups'), arrow = 'collapseArrow',
        controls = From('/lua/ui/game/controlgroups.lua', 'controls', { 'container', 'collapseArrow' }) },
    { id = 'orders', title = Mark('Orders'),
        controls = From('/lua/ui/game/orders.lua', 'controls', { 'bg' }) },
    { id = 'construction', title = Mark('Construction'),
        controls = From('/lua/ui/game/construction.lua', 'controls', { 'constructionGroup' }) },
    { id = 'unit', title = Mark('Unit view'),
        controls = From('/lua/ui/game/unitview.lua', 'controls', { 'bg', 'queue' }) },
    { id = 'objectives', title = Mark('Objectives'), arrow = 'collapseArrow',
        controls = From('/lua/ui/game/objectives2.lua', 'controls', { 'bg', 'collapseArrow' }) },
    { id = 'rail', title = Mark('Touch buttons'), touch = true, controls = Touch('rail') },
    { id = 'draft', title = Mark('Tick and cross'), touch = true, controls = Touch('draft') },
}

--- The places of FAF's present layout, by the part's id: { scale, x, y, h, v }. `h` and `v` say where in the window the
--- part is measured from, 0 the left or top edge, 0.5 the middle, 1 the right or bottom one.
local places = false
local placesOf = false

local function Layout()
    return UIUtil.currentLayout or 'bottom'
end

--- A place as the profile, a file the player can edit, may hold it; nil for anything else.
local function Sound(place)
    if type(place) ~= 'table' then
        return nil
    end
    local sound = {}
    for key, range in { scale = { Least, Most }, x = { -10000, 10000 }, y = { -10000, 10000 }, h = { 0, 1 }, v = { 0, 1 } } do
        local value = place[key]
        if type(value) ~= 'number' or not (value >= range[1] and value <= range[2]) then
            return nil
        end
        sound[key] = value
    end
    return sound
end

local function Places()
    local layout = Layout()
    if not places or placesOf ~= layout then
        placesOf = layout
        places = {}
        local saved = Prefs.GetCurrentProfile() and Prefs.GetFromCurrentProfile(KEY)
        local own = type(saved) == 'table' and type(saved[layout]) == 'table' and saved[layout] or {}
        for _, part in Parts do
            places[part.id] = Sound(own[part.id])
        end
    end
    return places
end

--- The part's own place, or nil while it stands where FAF puts it.
function PlaceOf(id)
    return Places()[id]
end

--- All places of the present layout, a copy, and that layout: the editor's Cancel gives them back (Restore).
function Copy()
    local copy = {}
    for id, place in Places() do
        copy[id] = place -- a place is never changed, only another put there
    end
    return copy, Layout()
end

local function Window()
    local frame = GetFrame(0)
    return frame.Width(), frame.Height()
end

--- Whether a match's HUD is there, which the launcher's battle and the menus don't have.
function InMatch()
    return SessionIsActive() and not UiScale.InMenu()
end

--- What the sizes of the match's interface are multiplied by in the frame's own count, as the match has them.
local function Unit()
    return InMatch() and LayoutHelpers.GetPixelScaleFactor() or UiScale.OfMatch()
end

local arranging = false

--- Whether the interface is being arranged (editor.lua): the touch buttons that come and go show meanwhile.
function Arranging()
    return arranging
end

function SetArranging(on)
    arranging = on
end

--- Whether a part keeps its place, so that nothing else may move it: the player gave it one, or is about to.
function Fixed(id)
    return arranging or PlaceOf(id) ~= nil
end

--- What Control:SetPlacement takes for a place: the scale, and how far right and down, by whole pixels, as FAF's pictures
--- blur between two.
function Transform(place)
    local width, height = Window()
    local unit = Unit()
    local x = place.h * width * (1 - place.scale) + place.x * unit
    local y = place.v * height * (1 - place.scale) + place.y * unit
    local pixels = UiScale.PixelsPerUnit()
    return place.scale, math.floor(x * pixels + 0.5) / pixels, math.floor(y * pixels + 0.5) / pixels
end

--- Whether the panel is slid out of the window by its arrow.
function SlidOut(part)
    if not part.arrow then
        return false
    end
    for _, control in part.controls() do
        if control.IsChecked and control:IsChecked() then
            return true
        end
    end
    return false
end

--- What the part covers in the match: all of it that shows, or its first control while none does; nil where nothing
--- has a size.
local function Measured(part)
    local left, top, right, bottom
    local width, height = Window()
    local function Take(control)
        local ok, l, t, r, b = pcall(function()
            return control.Left(), control.Top(), control.Right(), control.Bottom()
        end)
        l, t, r, b = ok and math.max(l, 0), ok and math.max(t, 0), ok and math.min(r, width), ok and math.min(b, height)
        -- a line or a cover as long as the window says nothing of the part's size
        if ok and r - l >= 1 and b - t >= 1 and r - l < width * 0.95 and b - t < height * 0.95 then
            left = left and math.min(left, l) or l
            top = top and math.min(top, t) or t
            right = right and math.max(right, r) or r
            bottom = bottom and math.max(bottom, b) or b
        end
    end
    -- a tooltip hangs in what it is of, but the part doesn't move for it
    local tips = {}
    local tooltip = Loaded('/lua/ui/game/tooltip.lua')
    local tip = tooltip and tooltip.ScfaTip()
    if tip then
        tip:ApplyFunction(function(control) tips[control] = true end)
    end
    local controls = part.controls()
    for _, control in controls do
        if not control:IsHidden() then
            Take(control)
            control:ApplyFunction(function(child)
                if child ~= control and not tips[child] and not child:IsHidden() and child:GetAlpha() > 0 then
                    Take(child)
                end
            end)
        end
    end
    if not left and controls[1] then
        Take(controls[1])
    end
    if not left then
        return nil
    end
    return left, top, right, bottom
end

--- Where the parts are in FAF's layouts, for the menus and for a part that shows nothing yet: which third of the window
--- each is measured from (`h` and `v` as in a place), and its left, top, right and bottom from there, in units.
local Usual = {}
do
    -- those that all three layouts put at one place
    local function Of(own)
        own.economy = { 0, 0, 355, 88, h = 0, v = 0 }
        own.filters = { 0, 66, 211, 162, h = 0, v = 0 }
        own.tabs = { -90, 0, 90, 67, h = 0.5, v = 0 }
        own.score = { -359, 0, 0, 195, h = 1, v = 0 }
        own.avatars = { -72, 178, 0, 286, h = 1, v = 0 }
        own.groups = { -61, 4, 0, 111, h = 1, v = 0.5 }
        own.rail = { 10, 145, 218, 295, h = 0, v = 0 }
        own.draft = { -120, -120, -12, -12, h = 1, v = 1 }
        return own
    end
    Usual.bottom = Of {
        orders = { 0, -129, 424, 0, h = 0, v = 1 },
        construction = { -240, -153, 640, 0, h = 0.5, v = 1 },
        unit = { 0, -271, 566, -104, h = 0, v = 1 },
    }
    Usual.left = Of {
        orders = { 0, -221, 202, 72, h = 0, v = 0.5 },
        construction = { 0, -287, 193, -2, h = 0, v = 1 },
        unit = { -440, -133, 118, 0, h = 0.5, v = 1 },
    }
    Usual.right = Of {
        orders = { -406, -129, 0, 0, h = 1, v = 1 },
        construction = { -640, -153, 233, 0, h = 0.5, v = 1 },
        unit = { 0, -273, 569, -124, h = 0, v = 1 },
    }
end

--- What the part covers where FAF puts it: left, top, right and bottom in pixels; nil for one that isn't there.
function Home(part)
    if InMatch() then
        local left, top, right, bottom = Measured(part)
        if left then
            return left, top, right, bottom
        end
    end
    local usual = (Usual[Layout()] or Usual.bottom)[part.id]
    local touch = rawget(_G, 'Touch_Screen')
    if not usual or part.touch and not (touch and touch()) then
        return nil
    end
    local width, height = Window()
    local unit = Unit()
    local x, y = usual.h * width, usual.v * height
    return x + usual[1] * unit, y + usual[2] * unit, x + usual[3] * unit, y + usual[4] * unit
end

--- The place that brings what stands at FAF's place `left`, `top`, `right`, `bottom` to `x`, `y` (its left and top on the
--- screen) at `scale`, kept inside the window as far as it fits; nil when that is FAF's own.
function To(left, top, right, bottom, x, y, scale)
    local width, height = Window()
    local unit = Unit()
    scale = math.max(Least, math.min(Most, scale))
    x = math.max(0, math.min(x, width - (right - left) * scale))
    y = math.max(0, math.min(y, height - (bottom - top) * scale))
    -- the third of the window that the part stands in at home
    local function Edge(first, last, size)
        local middle = (first + last) / 2 / size
        return middle < 1 / 3 and 0 or middle > 2 / 3 and 1 or 0.5
    end
    local h, v = Edge(left, right, width), Edge(top, bottom, height)
    local place = {
        scale = scale,
        x = (x - left * scale - h * width * (1 - scale)) / unit,
        y = (y - top * scale - v * height * (1 - scale)) / unit,
        h = h,
        v = v,
    }
    if scale == 1 and math.abs(place.x * unit) < 0.5 and math.abs(place.y * unit) < 0.5 then
        return nil
    end
    return place
end

--- Whether any part has a place of its own.
local function Any()
    for _, place in Places() do
        return true
    end
    return false
end

-- What each control was last given, as text; one that is not here stands where FAF puts it.
local given = setmetatable({}, { __mode = 'k' })

--- Gives the part's controls its place, or FAF's back, unless they have it.
function Give(part)
    if not InMatch() then
        return
    end
    local place = Places()[part.id]
    local scale, x, y = 1, 0, 0
    if place then
        scale, x, y = Transform(place)
        local left, top, right, bottom = Home(part)
        if left and not SlidOut(part) then
            local kept = To(left, top, right, bottom, left * scale + x, top * scale + y, scale)
            if kept then
                scale, x, y = Transform(kept)
            else
                scale, x, y = 1, 0, 0
            end
        end
    end
    local now = (scale ~= 1 or x ~= 0 or y ~= 0) and scale .. ' ' .. x .. ' ' .. y or nil
    for _, control in part.controls() do
        if given[control] ~= now then
            control:SetPlacement(scale, x, y)
            Chrome.Follow(control, part.id)
            given[control] = now
        end
    end
end

--- Gives every part its place.
function GiveAll()
    for _, part in Parts do
        Give(part)
    end
end

--- Sets the part's place (nil: FAF's own) and gives it to its controls. Save keeps it.
function Set(part, place)
    Places()[part.id] = place
    Give(part)
end

--- The places as they were in `layout` (Copy). After the layout key those are another layout's, and the profile has this
--- one's.
function Restore(before, layout)
    places, placesOf = layout == Layout() and before, layout
    GiveAll()
end

--- Writes the places of the present layout into the profile.
function Save()
    if not Prefs.GetCurrentProfile() then
        return
    end
    local saved = Prefs.GetFromCurrentProfile(KEY)
    saved = type(saved) == 'table' and saved or {}
    saved[Layout()] = Any() and Places() or nil
    Prefs.SetToCurrentProfile(KEY, saved)
    -- at once, as the options are saved, so that a crash doesn't lose it
    local save = rawget(_G, 'SavePreferences')
    if save then
        save()
    end
end

--- The match's interface is made: the parts get their places, and the watch starts.
function Start(parent)
    if not rawget(moho.control_methods, 'SetPlacement') or not InMatch() then
        return -- an engine without it, or the launcher's battle
    end
    places = false
    GiveAll()
    local watch = Group(parent, 'hud places')
    watch:DisableHitTest()
    LayoutHelpers.AtLeftTopIn(watch, parent)
    LayoutHelpers.SetDimensions(watch, 1, 1)
    local since, laid = 0, Layout()
    watch.OnFrame = function(self, delta)
        if laid ~= Layout() then
            laid = Layout()
            GiveAll() -- the layout key: a part without a place in this layout goes back to FAF's
        end
        since = since + delta
        local all = since >= WATCH
        if all then
            since = 0
        end
        for _, part in Parts do
            if (all or part.beside) and Places()[part.id] then
                Give(part)
            end
        end
    end
    watch:SetNeedsFrameUpdate(true)
end
