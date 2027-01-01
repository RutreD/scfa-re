-- Added in our engine implementation (issue #1412): which drawing one of the game's own windows gets. A window has the
-- look of the screen that opens it: the menus' (the launcher and the lobby room), the battle's, or the game's original
-- one. It is decided here and nowhere else; the hooks of the original windows ask Now, and draw what it says. No control
-- is known here.
--
-- The new menus open every original window through Open, which says who asks. A window nobody opened that way belongs to
-- a battle, or to the original menus.

--- The windows the menus open, by whether the menus have a drawing of their own for it. One that has none is behind a
--- button that asks for the original one by name, or stands in for a page that this build could not make.
Windows = {
    saves = true, -- saved skirmishes and missions
    replays = true,
    restrictions = true,
    presets = true,
    profiles = true,
    advanced = false, -- "FAF's dialog" on the room's page of options
    mods = false, -- "FAF's manager" on the room's page of mods, and for the launcher's page of them
    options = false, -- for the launcher's page of options
    lan = false, -- for the launcher's page of the local network
}

local menusAsk = false -- while the menus open a window

--- Runs open(...), which opens `window` from the new menus, and returns what it returns.
function Open(window, open, ...)
    if Windows[window] == nil then
        error('windowlook.lua: no window "' .. tostring(window) .. '"', 2)
    end
    local before = menusAsk
    menusAsk = window
    local result = { pcall(open, unpack(arg)) }
    menusAsk = before
    if not result[1] then
        error(result[2], 0)
    end
    return result[2]
end

--- 'menus', 'battle' or 'original' for `window`, opened by `screen` ('menus', 'battle' or 'classic'). `updated`: the
--- battle's updated visuals are on, which say nothing about the menus.
function Decide(window, screen, updated)
    if screen == 'menus' and Windows[window] then
        return 'menus'
    elseif screen == 'battle' and updated then
        return 'battle'
    end
    return 'original'
end

--- The look of `window`, which opens now. inMenu(): the menus show, not a battle; updated(): as in Decide.
function Of(window, inMenu, updated)
    -- the launcher's page of options also stands over a battle, whose windows are the battle's
    local screen = not inMenu() and 'battle' or menusAsk == window and 'menus' or 'classic'
    return Decide(window, screen, screen == 'battle' and updated())
end

--- Of with what this game shows.
function Now(window)
    return Of(window, import('/scfa/modules/lua/ui/uiscale.lua').InMenu, import('/scfa/modules/lua/ui/game/glasswin.lua').Available)
end
