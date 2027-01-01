-- A map from FAF for a thread that waits for it: a replay's, or the open lobby's (lobby/lobbymap.lua). A map of FAF's
-- map generator is made again from its name, as no vault has it; any other comes from the content server by its
-- folder's name, as the engine gets a match's map before the game (LIBRARY_FetchMap). No sign-in is needed.

local T = import('/scfa/modules/lua/ui/launcher/lang.lua').T
EngineSays = import('/scfa/modules/lua/ui/launcher/lang.lua').EngineSays
local Downloads = import('/scfa/modules/lua/ui/launcher/downloads.lua')
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')

--- A library job (FafLibrary_Job) to its end: its last state, nil for a job that isn't known. `each` (optional) gets
--- every state while it works.
function Wait(id, each)
    local state = FafLibrary_Job(id)
    while state and state.state == 'working' do
        if each then
            each(state)
        end
        WaitSeconds(0.25)
        state = FafLibrary_Job(id)
    end
    return state
end

--- Whether FAF's map generator made the map.
function IsGenerated(folder)
    return string.find(string.lower(folder), '^neroxis_map_generator_') ~= nil
end

--- How far a map's job is, for the player.
local function Progress(folder, state)
    local percent = Downloads.Percent(state.received, state.total)
    local text
    if not IsGenerated(folder) then
        text = percent and T('Downloading the map %s... %d %%', folder, percent) or T('Downloading the map %s...', folder)
    -- The job's step: the generator's download, Java's (once, when this computer has none), the making.
    elseif state.step == 'making' or not percent or percent == 100 then
        return T("Making the generated map %s (FAF's map generator, up to a few minutes)...", folder)
    elseif state.step == 'java' then
        text = T("Downloading Java for FAF's map generator (once)... %d %%", percent)
    else
        text = T("Downloading FAF's map generator... %d %%", percent)
    end
    if state.waiting then
        text = text .. ' ' .. T('No connection (%s): %s; what came is kept.', state.waiting,
            (state.retryIn or 0) > 0 and T('trying again in %d s', state.retryIn) or T('trying again now'))
    end
    return text
end

--- Starts getting the map in the folder `folder`: the job for Finish, or nil and why it can't be had at all.
function Start(folder)
    if IsGenerated(folder) then
        local id, why = FafLibrary_GenerateMap({ name = folder })
        return id, not id and T("the map %s isn't here and can't be made: %s", folder, EngineSays(why)) or nil
    end
    local id, why = FafLibrary_InstallMap({ name = folder, forGame = true })
    return id, not id and T("the map %s didn't download: %s", folder, EngineSays(why)) or nil
end

--- Waits for Start's job: true once the game sees the map, else false and why. `say(text)` hears how far it is.
--- `wanted` (optional) says whether the map still is: the job of one that isn't is stopped.
function Finish(id, folder, say, wanted)
    local state = Wait(id, function(now)
        if wanted and not wanted() then
            FafLibrary_StopJob(id)
        else
            say(Progress(folder, now))
        end
    end)
    Widgets.ForgetScenario(folder)
    local why = state and state.message or T('no answer')
    if state and state.state == 'done' then
        if ScfaLibrary_HasMap(folder) then
            return true
        end
        why = T('the map files are missing')
    end
    if IsGenerated(folder) then
        return false, T("the map %s wasn't made: %s", folder, EngineSays(why))
    elseif string.find(why, 'HTTP 404', 1, true) then
        return false, T("FAF's map vault has no map %s", folder)
    end
    -- The job's own words for a failed download start as this text does.
    return false, T("the map %s didn't download: %s", folder,
        EngineSays((string.gsub(why, "^the map didn't download: ", ''))))
end
