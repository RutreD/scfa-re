-- Target priority, built in from the Advanced target priorities mod (Strogo, WTFPL), drawn as the design draws it
-- (screens.js prioPanel(), prioBadge()): beside FAF's fire-state choices, the whole presets (Default, Snipe) and the
-- mod's 18 in three columns, the selection's own lit; a badge on the orders panel names it. A click sets it on the
-- selected units through FAF's SetWeaponPriorities; FAF's sim keeps it and syncs it back (UnitData WepPriority).
-- Options > Interface "Target priority panel" turns it off; with the mod itself on, the mod's panel is the one shown.

local Group = import('/lua/maui/group.lua').Group
local UIUtil = import('/lua/ui/uiutil.lua')
local Frame = import('/scfa/modules/lua/ui/remaster/frame.lua')
local Vector = import('/scfa/modules/lua/ui/remaster/vector.lua')
local Glass = import('/scfa/modules/lua/ui/remaster/glass.lua')

local langMod
local function Lang()
    if langMod == nil then
        local ok, m = pcall(import, '/scfa/modules/lua/ui/launcher/lang.lua')
        langMod = ok and type(m) == 'table' and type(m.T) == 'function' and m or false
    end
    return langMod or nil
end
local LangUI = {
    T = function(text, ...)
        local m = Lang()
        if m then return m.T(text, unpack(arg)) end
        return arg.n > 0 and string.format(text, unpack(arg)) or text
    end,
    Mark = function(text) return text end,
}

local P = Vector.Parts
local N = P.N
local Argb = Glass.Argb

local kModUid = '20dec73e-d4b2-11e5-ab30-625662811111'

-- The mod's presets: the sim's category lists, keyed by the name the sim syncs back.
Presets = {
    ACU = '{categories.COMMAND}',
    Power = '{categories.ENERGYPRODUCTION * categories.STRUCTURE}',
    PD = '{categories.DEFENSE * categories.DIRECTFIRE * categories.STRUCTURE}',
    Units = '{categories.MOBILE - categories.COMMAND - categories.EXPERIMENTAL - categories.ENGINEER}',
    Shields = '{categories.SHIELD}',
    EXP = '{categories.EXPERIMENTAL}',
    Engies = '{categories.ENGINEER * categories.RECLAIMABLE}',
    Arty = '{categories.ARTILLERY}',
    Fighters = '{categories.AIR * categories.ANTIAIR - categories.EXPERIMENTAL}',
    SMD = '{categories.TECH3 * categories.STRUCTURE * categories.ANTIMISSILE}',
    Gunship = '{categories.AIR * categories.GROUNDATTACK}',
    Mex = '{categories.MASSEXTRACTION}',
    Snipe = '{categories.COMMAND, categories.STRATEGIC, categories.ANTIMISSILE * categories.TECH3, ' ..
        'categories.MASSEXTRACTION * categories.STRUCTURE * categories.TECH3, categories.MASSEXTRACTION * categories.STRUCTURE * ' ..
        'categories.TECH2, categories.ENERGYPRODUCTION * categories.STRUCTURE * categories.TECH3, categories.ENERGYPRODUCTION * ' ..
        'categories.STRUCTURE * categories.TECH2, categories.MASSFABRICATION * categories.STRUCTURE, categories.SHIELD,}',
    Naval = '{categories.MOBILE * categories.NAVAL * categories.TECH3, categories.MOBILE * categories.NAVAL * categories.TECH2, ' ..
        'categories.MOBILE * categories.NAVAL * categories.TECH1}',
    Bships = '{categories.BATTLESHIP}',
    Destros = '{categories.DESTROYER}',
    Cruiser = '{categories.CRUISER}',
    SACU = '{categories.SUBCOMMANDER}',
    Factory = '{categories.TECH3 * categories.STRUCTURE * categories.FACTORY, categories.TECH2 * categories.STRUCTURE * ' ..
        'categories.FACTORY, categories.TECH1 * categories.STRUCTURE * categories.FACTORY}',
}

-- The columns top to bottom (the mod lists them bottom to top) and the words the design shows for each.
local kColumns = {
    { 'EXP', 'Shields', 'Engies', 'PD', 'Units', 'ACU' },
    { 'Fighters', 'Gunship', 'Arty', 'SMD', 'Power', 'Mex' },
    { 'Naval', 'Bships', 'Destros', 'Cruiser', 'SACU', 'Factory' },
}
local kLabels = {
    Engies = '<LOC scfa_prio_0003>Engineers', Gunship = '<LOC scfa_prio_0004>Gunships', Arty = '<LOC scfa_prio_0005>Artillery',
    Bships = '<LOC scfa_prio_0006>Battleships', Destros = '<LOC scfa_prio_0007>Destroyers', Cruiser = '<LOC scfa_prio_0008>Cruisers',
    Factory = '<LOC scfa_prio_0009>Factories', Default = '<LOC scfa_prio_0010>Default', Snipe = '<LOC scfa_prio_0011>Snipe',
}

local kPlainLabels = {
    EXP = LangUI.Mark('EXP'), Shields = LangUI.Mark('Shields'), PD = LangUI.Mark('PD'),
    Units = LangUI.Mark('Units'), ACU = LangUI.Mark('ACU'), Fighters = LangUI.Mark('Fighters'),
    SMD = LangUI.Mark('SMD'), Power = LangUI.Mark('Power'), Mex = LangUI.Mark('Mex'),
    Naval = LangUI.Mark('Naval'), SACU = LangUI.Mark('SACU'),
}

local function Label(name)
    if kLabels[name] then
        return LOC(kLabels[name])
    end
    return LangUI.T(kPlainLabels[name] or name)
end

--- Whether the built-in panel is wanted: the option on (Auto: not in a game FAF's client started) and the mod itself not
--- running.
function Wanted()
    if not import('/scfa/modules/lua/ui/fafstart.lua').On('scfa_target_priority') then
        return false
    end
    for _, mod in rawget(_G, '__active_mods') or {} do
        if mod.uid == kModUid then
            return false
        end
    end
    return true
end

--- The preset the selected units hold: its name, 'Default', or 'Mixed' when two hold different ones. A unit the sim
--- keeps none for (one without weapons, WeaponPriorities.lua, or one never set) doesn't count.
function Current(units)
    local name = nil
    for _, unit in units or {} do
        local data = UnitData and UnitData[unit:GetEntityId()]
        local own = data and data.WepPriority
        if not own then
            continue
        end
        if name and name ~= own then
            return 'Mixed'
        end
        name = own
    end
    return name or 'Default'
end

--- Sets `name` on the selected units, as the mod's buttons do.
function Choose(name)
    local Keys = import('/lua/keymap/misckeyactions.lua')
    if name == 'Default' then
        Keys.SetWeaponPriorities(0, 'Default', false)
    else
        Keys.SetWeaponPriorities(Presets[name], name, false)
    end
end

local function Chip(canvas, list, x, y, w, h, name, on, size, onClick)
    local T = canvas.T
    canvas.Picture(list, x - 2, y - 2, w + 4, h + 4, 4, 'prchip' .. (on and 'on' or '') .. N(w) .. 'x' .. N(h), function()
        return '<path d="' .. P.Box(x, y, w, h, 5) .. '" fill="#' .. (on and T.glow or '04080a') .. '" fill-opacity="' ..
            (on and '.24' or '.55') .. '" stroke="#' .. (on and T.core or T.dim) .. '" stroke-opacity="' ..
            (on and '.95' or '.6') .. '"/>'
    end)
    local lit = canvas.Picture(list, x - 2, y - 2, w + 4, h + 4, 5, 'prlit' .. N(w) .. 'x' .. N(h), function()
        return '<path d="' .. P.Box(x, y, w, h, 5) .. '" fill="#' .. T.glow .. '" fill-opacity=".18"/>'
    end)
    local Light = Glass.Lights(nil, lit)
    canvas.Text(list, x + w / 2, y + h / 2 + size * 0.36, Label(name), size, on and 'ffffffff' or Argb(T.text), true, 'middle')
    canvas.Area(list, x, y, w, h, 20, function(event)
        if event.Type == 'MouseEnter' then
            Light(true)
        elseif event.Type == 'MouseExit' then
            Light(false)
        elseif event.Type == 'ButtonPress' and event.Modifiers.Left then
            onClick()
            return true
        end
        return event.Type == 'ButtonPress'
    end)
end

local kWidth, kHeight = 344, 288

--- The panel beside `popup` (FAF's fire-state choices), its child, so it goes with it: its right edge a little left of
--- the choices, its bottom above the orders panel `base` and its Target tab (else the choices' bottom); `units` the selection.
function Attach(popup, units, base)
    local px = Glass.Px()
    local panel = Group(popup)
    -- 10 design pixels left of the fire-state choices, its bottom 20 above the orders panel: clear of the Target tab
    panel.Left:Set(function() return popup.Left() - math.floor((kWidth + 10) * px) end)
    panel.Top:Set(function() return (base and base.Top() or popup.Bottom()) - math.floor((kHeight + 20) * px) end)
    panel.Width:Set(math.floor(kWidth * px))
    panel.Height:Set(math.floor(kHeight * px))
    panel.Depth:Set(function() return popup.Depth() + 5 end)
    panel:DisableHitTest()
    local skin = Frame.Faction(UIUtil.GetCurrentSkinName and UIUtil.GetCurrentSkinName() or 'uef')
    local canvas = Glass.Canvas(panel, skin)
    local T = canvas.T
    local list = {}
    local W, H, L = kWidth, kHeight, 14
    local on = Current(units)
    canvas.Glass(W, H, 10)
    canvas.Picture(list, -12, -12, W + 24, H + 24, 1, 'prframe', function()
        local d = P.Box(0, 0, W, H, 10)
        return P.Glass(d, 0.92) .. P.Coat(d, 0.42) .. P.Wash(T, d, 18, 0.18) ..
            P.Tube(T, d, 1.3, 0.8) .. P.Hair(T, 12, 92, W - 12, 92, 0.45)
    end)
    canvas.Area(list, 0, 0, W, H, 2, function(event) return event.Type == 'ButtonPress' end)
    local title = LOC('<LOC scfa_prio_0001>Target priority')
    canvas.Text(list, W / 2, 30, title, 17, 'fff4fbfc', 'title', 'middle')
    canvas.Picture(list, 18, 16, W - 36, 16, 5, 'prtitle', function()
        return P.HoloTitle(T, W / 2, 30 - 17 * 0.34, W - 40, Glass.WidthChars(title) * 17 * 0.3 + 30)
    end)
    local function Pick(name)
        return function()
            Choose(name)
            if popup._scfaClose then
                popup._scfaClose()
            end
        end
    end
    local bw = (W - 28 - 10) / 2
    Chip(canvas, list, L, 48, bw, 34, 'Default', on == 'Default', 16, Pick('Default'))
    Chip(canvas, list, L + bw + 10, 48, bw, 34, 'Snipe', on == 'Snipe', 16, Pick('Snipe'))
    for c, column in kColumns do
        for r, name in column do
            Chip(canvas, list, L + (c - 1) * 108, 100 + (r - 1) * 30, 100, 26, name, on == name, 13, Pick(name))
        end
    end
    import('/scfa/modules/lua/ui/launcher/anim.lua').PanelIn(panel)
    return panel
end

--- The orders panel's badge for `units` under `parent` at the design's place (a tab on the panel's top edge, left, where
--- it covers no button), or nil when they hold the default; the caller destroys the one before.
function Badge(parent, units)
    local name = Current(units)
    if name == 'Default' or not units or table.empty(units) then
        return nil
    end
    local px = Glass.Px()
    local badge = Group(parent)
    badge.Left:Set(function() return parent.Left() + math.floor(26 * px) end)
    badge.Top:Set(function() return parent.Top() - math.floor(12 * px) end)
    badge.Width:Set(math.floor(150 * px))
    badge.Height:Set(math.floor(24 * px))
    -- over the orders panel's glass and buttons, which sit well above the panel's own depth
    badge.Depth:Set(function() return parent.Depth() + 400 end)
    badge:DisableHitTest()
    local skin = Frame.Faction(UIUtil.GetCurrentSkinName and UIUtil.GetCurrentSkinName() or 'uef')
    local canvas = Glass.Canvas(badge, skin)
    local T = canvas.T
    local list = {}
    canvas.Picture(list, -2, -2, 154, 28, 1, 'prbadge', function()
        return '<path d="' .. P.Box(0, 0, 150, 24, 5) .. '" fill="#05090b" fill-opacity=".85"/><path d="' ..
            P.Box(0, 0, 150, 24, 5) .. '" fill="#' .. T.glow .. '" fill-opacity=".2" stroke="#' .. T.core ..
            '" stroke-opacity=".8"/>'
    end)
    canvas.Text(list, 12, 16.5, LOC('<LOC scfa_prio_0002>Target'), 12.5, Argb(T.soft), false)
    canvas.Text(list, 60, 16.5, name == 'Mixed' and LOC('<LOC scfa_prio_0012>Mixed') or Label(name), 13, 'ffffffff', true)
    return badge
end
