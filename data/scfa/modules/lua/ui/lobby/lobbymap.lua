-- The open lobby's map comes by itself when this player lacks it, as a match's does before the join (mapfetch.lua); in
-- a LAN game from the host's computer first, which has the very map (lanshare.lua).
-- FAF's lobby only tells the host that the map is missing. The lobby hook (/scfa/lua/ui/lobby/lobby.lua) calls Follow
-- after each of FAF's UpdateGame; our lobby screen shows State where the map's picture is, FAF's gets the text by Show.
--
-- The host decides which maps come, so there is one fetch at a time: another map stops it (what came of a download is
-- kept for when the host goes back), and so do the launch and leaving the lobby.

local MapFetch = import('/scfa/modules/lua/ui/launcher/mapfetch.lua')
local T = import('/scfa/modules/lua/ui/launcher/lang.lua').T

-- A host looking through maps sets one after the other: only one that stays this long is fetched.
local kSettleSeconds = 1

-- The lobby's map now: { of, file, key (the file, lower case) }, and while the game lacks it { text, working }.
local current = false
local fetching = false -- a map's job hasn't ended yet, this one's or a stopped one's

--- `file` is the map of the lobby `of` now: fetches it unless the game has it, once for each time the host sets it.
--- `of` has Open() -> whether that lobby still is, Say(text) for its chat on this computer, Show(text) for how far the
--- map is (or why it doesn't come), and Arrived() for when it is here; and, where the host gives files, FromHost(file,
--- folder, show, wanted), which waits for the map: true, or false and why.
function Follow(of, file)
    local key = string.lower(file)
    if current and current.of == of and current.key == key then
        return
    end
    local map = { of = of, file = file, key = key }
    current = map
    local _, _, folder, scenario = string.find(key, '^/maps/([^/]+)/([^/]+_scenario%.lua)$')
    if not folder or DiskGetFileInfo(file) or not rawget(_G, 'FafLibrary_InstallMap') then
        return
    end
    local function Wanted()
        return current == map and of.Open()
    end
    local function Show(text)
        map.text = text
        of.Show(text)
    end
    map.working = true
    Show(T('Getting the map %s', folder))
    ForkThread(function()
        WaitSeconds(kSettleSeconds)
        while fetching and Wanted() do
            WaitSeconds(0.25)
        end
        if not Wanted() then
            return
        end
        -- The host names the file: a map that is here isn't fetched over for a file it doesn't have.
        local here, why = ScfaLibrary_HasMap(folder), nil
        if not here and of.FromHost then
            LOG('scfa-re lobby: the map ' .. file .. ' is not on this computer; getting it from the host')
            of.Say(T('The map %s is not on this computer; getting it from the host.', folder))
            fetching = true
            here, why = of.FromHost(file, folder, Show, Wanted)
            fetching = false
            if not here and Wanted() then
                LOG('scfa-re lobby: the map ' .. folder .. ' did not come from the host: ' .. tostring(why))
            end
        end
        if not here and Wanted() then
            LOG('scfa-re lobby: the map ' .. file .. ' is not on this computer; getting it from FAF')
            of.Say(T('The map %s is not on this computer; getting it from FAF.', folder))
            local id
            id, why = MapFetch.Start(folder)
            if id then
                fetching = true
                here, why = MapFetch.Finish(id, folder, Show, Wanted)
                fetching = false
            end
        end
        if not Wanted() then
            LOG('scfa-re lobby: the map ' .. folder .. ' is no longer wanted' .. (here and '; it is here' or ''))
            return
        end
        map.working = false
        if here and DiskGetFileInfo(file) then
            LOG('scfa-re lobby: the map ' .. folder .. ' is here')
            map.text = nil
            of.Say(T('The map %s is here.', folder))
            of.Arrived()
        else
            why = why or T('the map %s has no file %s', folder, scenario)
            WARN('scfa-re lobby: ' .. why)
            Show(why)
            of.Say(why)
        end
    end)
end

--- The map `file` while this computer lacks it, once Follow has seen it: how far it is, or why it doesn't come, and
--- whether it still may. Nil when there is nothing to say.
function State(file)
    if current and current.key == string.lower(file or '') and current.of.Open() then
        return current.text, current.working
    end
end

--- Another try, by the player, for a map that didn't come.
function Again()
    local map = current
    if map and map.text and not map.working then
        current = false
        Follow(map.of, map.file)
    end
end
