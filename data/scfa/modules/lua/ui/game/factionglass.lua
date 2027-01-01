-- Remastered UI look (Options > Interface): the choice of a side in a mission (FAF's /lua/ui/game/factionselect.lua) as
-- the design draws it (windows.js factionPick()): a card for each side in its own light, and Continue. The mission waits
-- for it, so nothing but a choice closes the window.

local Glass = import('/scfa/modules/lua/ui/remaster/glass.lua')
local GlassWin = import('/scfa/modules/lua/ui/game/glasswin.lua')
local Vector = import('/scfa/modules/lua/ui/remaster/vector.lua')

local P = Vector.Parts
local Argb = Glass.Argb

local kWidth, kHeight = 900, 440
local kCard, kCardHeight, kStep = 264, 210, 278
local current = false

--- The window on screen (tests), or false.
function Current()
    return current
end

--- Takes down a window that failed while it was filled, so FAF's own can stand in for it.
function Abandon()
    if current then
        current.Abandon()
        current = false
    end
end

--- Opens it with the sides `factions`, a list of { key, name, sound }; `onChosen(key)` runs once as it closes.
function Open(factions, onChosen)
    local win
    win = GlassWin.Open(GetFrame(0), kWidth, kHeight, '<LOC sel_faction_0000>Select Your Faction', {
        name = 'glass faction choice',
        stay = true,
        onEnter = function() win.Go() end,
    })
    current = win
    local root, canvas, fixed = win.root, win.canvas, win.fixed
    local OnDestroy = root.OnDestroy
    root.OnDestroy = function(self)
        if current == win then
            current = false
        end
        OnDestroy(self)
    end
    local cards = {}
    win.chosen = 1

    local function Show()
        for i, card in cards do
            local on = i == win.chosen
            card.on:SetHidden(not on)
            card.off:SetHidden(on)
            card.lit:SetHidden(on or not card.over)
            card.name:SetColor(on and 'ffffffff' or Argb(card.light.text))
        end
    end
    --- Marks side `i`.
    function win.Pick(i)
        if factions[i] and i ~= win.chosen then
            win.chosen = i
            Show()
        end
    end
    --- Closes the window with the marked side.
    function win.Go()
        if not win.closed then
            local key = factions[win.chosen].key
            win.Close(function() onChosen(key) end)
        end
    end

    win.Later(function()
        local x0 = (kWidth - (table.getn(factions) - 1) * kStep - kCard) / 2
        for i, faction in factions do
            -- For the mouse, which comes after the loop: its own variables are nil by then.
            local index, light, sound = i, Vector.Palette(faction.key), faction.sound
            local x, y = x0 + (i - 1) * kStep, 92
            local card = { light = light, over = false }
            cards[i] = card
            local function Look(name, body)
                return canvas.Picture(fixed, x - 12, y - 12, kCard + 24, kCardHeight + 24, 5, name .. faction.key, function()
                    return body(P.Box(x, y, kCard, kCardHeight, 10))
                end)
            end
            card.off = Look('fcard', function(d)
                return '<path d="' .. d .. '" fill="#04080a" fill-opacity=".7" stroke="#' .. light.dim .. '"/>'
            end)
            card.lit = Look('fcardlit', function(d)
                return '<path d="' .. d .. '" fill="#' .. light.glow .. '" fill-opacity=".14" stroke="#' .. light.glow .. '"/>'
            end)
            card.on = Look('fcardon', function(d)
                return '<path d="' .. d .. '" fill="#04080a" fill-opacity=".7"/>' .. P.Wash(light, d, 26, 0.5) ..
                    P.Tube(light, d, 1.5, 1)
            end)
            local map = import('/lua/factions.lua').FactionIndexMap
            canvas.Sign(fixed, map[faction.key] - 1, Argb(light.glow), x + kCard / 2 - 50, y + 26, 100, 7)
            card.name = canvas.Text(fixed, x + kCard / 2, y + 176, LOC(faction.name), 24, 'ffffffff', 'title', 'middle')
            canvas.Area(fixed, x, y, kCard, kCardHeight, 20, function(event)
                if event.Type == 'MouseEnter' then
                    card.over = true
                    Show()
                    PlaySound(Sound({ Bank = 'Interface', Cue = sound }))
                elseif event.Type == 'MouseExit' then
                    card.over = false
                    Show()
                elseif event.Type == 'ButtonPress' and event.Modifiers.Left then
                    win.Pick(index)
                    return true
                elseif event.Type == 'ButtonDClick' then
                    win.Pick(index)
                    win.Go()
                    return true
                end
            end)._scfaLabel = faction.key
        end
        Show()
        canvas.Button(fixed, kWidth / 2 - 130, kHeight - 90, 260, 52, LOC('<LOC _Continue>Continue'), 20, function() win.Go() end,
            { inset = 6 })
    end)
    LOG('FACTION CHOICE: open (updated visuals)')
    return win
end
