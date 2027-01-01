-- A room's alerts: the computer voice of the original lobby when a player joins ("Group formed") or leaves ("Group
-- disbanded"), which FAF's lobby plays only when FAF's client started the game; a chime when a player takes the last
-- open seat; and a notice for each, as a toast in the main menu opened over the room (hostbrowser.lua) and as a
-- Windows notification while another application has focus. Options > Menu Settings > Lobby alerts turns them off.
-- The room view's regular refresh calls Poll, also while the main menu covers the room.

local Prefs = import('/lua/user/prefs.lua')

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

local kJoined = { Bank = 'XGG', Cue = 'XGG_Computer__04716' }
local kLeft = { Bank = 'XGG', Cue = 'XGG_Computer__04717' }
-- The original has no sound for a full lobby (it told FAF's client, which showed it): the chime of a match found.
local kFull = { Bank = 'Interface', Cue = 'UI_Announcement_Open' }

function Enabled()
    return not Prefs.GetOption or Prefs.GetOption('scfa_menu_room_alerts') ~= false
end

--- A person's name as the notices show it: another player's computer sent it, so only a string, and not a long one.
local function Name(person)
    local name = person.PlayerName
    if type(name) ~= 'string' or name == '' then
        return nil
    end
    return string.sub(name, 1, 48)
end

--- Who is in a room besides the player ({name = true}, players and observers), how many people have a seat,
--- whether every seat that isn't closed is taken (`info` is FAF's gameInfo), and whether the player is in the room
--- yet. Never full before FAF's first slot update for the map: until then the seats past the map's start spots aren't
--- closed yet.
function People(info, numSlots, localId)
    local names, seated, here = {}, 0, false
    for _, player in info.PlayerOptions:pairs() do
        if player.Human then
            seated = seated + 1
            if player.OwnerID == localId then
                here = true
            elseif Name(player) then
                names[Name(player)] = true
            end
        end
    end
    for _, observer in info.Observers:pairs() do
        if observer.OwnerID == localId then
            here = true
        elseif Name(observer) then
            names[Name(observer)] = true
        end
    end
    local full = info.firstUpdateAvailableSlotsDone and true or false
    for slot = 1, numSlots do
        if not info.PlayerOptions[slot] and not info.ClosedSlots[slot] then
            full = false
        end
    end
    return names, seated, full, here
end

--- The names in `now` that `before` lacks, in alphabetical order.
local function Added(before, now)
    local names = {}
    for name in pairs(now) do
        if not before[name] then
            table.insert(names, name)
        end
    end
    table.sort(names)
    return names
end

--- What changed between two looks: who joined, who left, and whether a person took the last open seat. A seat an AI
--- fills makes the room full without a chime: only the host did that.
function Changes(before, now)
    return Added(before.names, now.names), Added(now.names, before.names),
        now.full and not before.full and now.seated > before.seated
end

local function Notice(view, title, text)
    local browser = view.browser
    local notify = browser and not IsDestroyed(browser) and browser.menu and browser.menu.notify
    if notify then
        -- A click on the toast, or on its line under the bell, goes back to the room.
        notify:Add('room', title, text, function()
            if browser.Back then browser.Back() end
        end)
    elseif rawget(_G, 'FafOnline_DesktopNotice')
        and (not Prefs.GetOption or Prefs.GetOption('scfa_menu_desktop') ~= false) then
        -- The room itself is in front: the engine shows this only while another application has focus.
        FafOnline_DesktopNotice('scfa-re - ' .. title, text)
    end
end

--- Looks at the room once more and says what changed since the last look. The first look with the player in the room
--- only notes who is there: a guest hears nothing about the people who were in the room before them.
function Poll(view)
    local api = view.api
    if api.IsSinglePlayer() then
        return
    end
    local info = api.GameInfo()
    if not info or not info.PlayerOptions or not info.PlayerOptions.pairs or not info.Observers then
        return -- launching: FAF flattened the game info
    end
    local names, seated, full, here = People(info, api.NumSlots(), api.LocalPlayerID())
    if not here then
        view.alertState = nil -- joining: the host has not listed the player yet
        return
    end
    local before = view.alertState
    local now = { names = names, seated = seated, full = full }
    view.alertState = now
    if not before or not Enabled() then
        return
    end
    local joined, left, filled = Changes(before, now)
    if not joined[1] and not left[1] and not filled then
        return
    end
    -- One sound a look, the most telling one. Started by FAF's client, FAF's lobby plays the two voices itself.
    -- Both return the sound they started, or nothing when the engine could not start it (sound off, no such cue).
    local sound = 'FAF lobby voice'
    if filled then
        sound = PlaySound(Sound(kFull)) and 'chime' or 'chime not started'
    elseif not HasCommandLineArg('/gpgnet') then
        sound = PlayVoice(Sound(joined[1] and kJoined or kLeft), true) and 'voice' or 'voice not started'
    end
    local count = T('%d of %d players in the lobby', seated, api.NumSlots())
    for _, name in joined do
        Notice(view, T('%s joined', name), count)
    end
    for _, name in left do
        Notice(view, T('%s left', name), count)
    end
    if filled then
        Notice(view, T('The lobby is full'), api.IsHost() and T('Every open seat is taken: you can start the game.') or
            T('Every open seat is taken.'))
    end
    LOG('scfa-re lobby: alerts: ' .. table.getn(joined) .. ' joined, ' .. table.getn(left) .. ' left' ..
        (filled and ', now full' or '') .. ', ' .. count .. ', ' .. sound)
end
