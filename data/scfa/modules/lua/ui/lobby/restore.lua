-- Restoring a multiplayer save in a lobby (issue #576; open seats #580). The host picks a save; the lobby then takes
-- the save's map and options, puts every saved player back in their slot, puts the saved AIs back, and tells every
-- player which save it is. Each player's game looks for its own copy (ScfaSave_Find) and chooses it for the launch
-- (ScfaSave_Arm); the engine then starts the game from the save instead of a new one and checks that every player sits
-- in their saved seat (SESSIONSAVE_PrepareRestore). FAF's lobby, its messages and its launch stay as they are: the
-- messages here are two more types in FAF's own lobby data ('ScfaRestore', 'ScfaRestoreHave').
--
-- `L` is what the lobby hook hands in: FAF's lobby state and functions, which are locals of FAF's lobby.lua.

local state = false -- host: { path, id, launch, slots = { [slot] = saved army }, have = { [ownerId] = bool } }
local joined = false -- joiner: the id the host restores, whether this game has it, the save's map, time and seats
local fetching = false -- joiner: the id being fetched from the host
local questions = 0 -- joiner: how many times this lobby's host made the question come up
local asked = false -- joiner: { id, answer = 'waiting' | 'yes' | 'no', dialog }, whether to take the host's copy

local langMod
local function Lang()
    if langMod == nil then
        local ok, m = pcall(import, '/scfa/modules/lua/ui/launcher/lang.lua')
        langMod = ok and type(m) == 'table' and type(m.T) == 'function' and m or false
    end
    return langMod or nil
end
local function T(text, ...)
    local m = Lang()
    if m then return m.T(text, unpack(arg)) end
    return arg.n > 0 and string.format(text, unpack(arg)) or text
end
--- What the engine says (enginetext.lua) in the player's language.
local function Said(text)
    local ok, m = pcall(import, '/scfa/modules/lua/ui/launcher/enginetext.lua')
    return ok and type(m) == 'table' and type(m.Say) == 'function' and m.Say(text) or text
end

local function Has(name)
    local kind = type(rawget(_G, name))
    return kind == 'function' or kind == 'cfunction'
end

-- A lobby on a game server (issue #577): the server runs the only sim, so the server restores the save, not the
-- players' games. The host's lobby names the save in the game options (ScfaRestoreSave); the server reads it from the
-- host's save folder (it runs beside the host's game), so nobody else needs a copy.
local function ServerGame()
    return rawget(_G, 'ServerLobbySession') == true
end

function Available()
    return Has('ScfaSave_List') and Has('ScfaSave_Arm')
end

function Active()
    return state and true or false
end

--- The save the host restores, as shown in the lobby.
function Describe()
    if not state then
        return nil
    end
    local launch = state.launch
    return T('Restoring a saved game: %s, %d:%02d game time', launch.map or '?',
        math.floor((launch.gameSeconds or 0) / 60), math.mod(math.floor(launch.gameSeconds or 0), 60))
end

-- The saved army in each slot: StartSpot is the lobby slot the army had. Armies that never had a lobby slot are left
-- out: civilians, and a campaign's scripted armies (not human, no AI personality), which FAF's co-op lobby makes again
-- at every launch from the scenario (issue #578).
local function SlotsOf(launch)
    local slots = {}
    for army, options in launch.armies or {} do
        local scripted = not options.Human and (options.AIPersonality or '') == ''
        if not options.Civilian and not scripted then
            local slot = tonumber(options.StartSpot) or army
            slots[slot] = options
        end
    end
    return slots
end

-- Players of the save who were connected when it was saved keep their seat; the others' seats are open (#580).
local function SeatOpen(launch, options)
    for _, player in launch.players or {} do
        if player.name == options.PlayerName then
            return not player.connected
        end
    end
    return false
end

local function Message(L)
    local slots = {}
    for slot, options in state.slots do
        slots[slot] = {
            Name = options.PlayerName,
            OwnerID = options.OwnerID,
            Human = options.Human and true or false,
            Open = SeatOpen(state.launch, options),
        }
    end
    return { Type = 'ScfaRestore', Id = state.id, Map = state.launch.map, Seconds = state.launch.gameSeconds,
        Slots = slots, Server = ServerGame() }
end

--- Replacements for the engine: saved player name -> the name now in that seat, for open seats someone else took.
local function Replacements(L, slots)
    local out = {}
    local gameInfo = L.GameInfo()
    for slot, saved in slots do
        local now = gameInfo.PlayerOptions[slot]
        if saved.Human and now and now.Human and now.PlayerName ~= saved.Name and saved.Open then
            out[saved.Name] = now.PlayerName
        end
    end
    return out
end

-- Host: map, options, AIs, each saved player's slot and faction, colour and team. Players who joined but aren't
-- in the save stay where they are; Check refuses the launch while one sits in a saved player's seat.
local function Apply(L)
    if not state then
        return
    end
    local gameInfo = L.GameInfo()
    for slot, options in state.slots do
        local now = gameInfo.PlayerOptions[slot]
        if options.Human then
            -- The saved player is in another slot: move them back.
            local at = L.FindSlotForID(options.OwnerID)
            if at and at ~= slot then
                if now then
                    L.HostUtils().SwapPlayers(at, slot)
                else
                    L.HostUtils().MovePlayerToEmptySlot(at, slot)
                end
                now = gameInfo.PlayerOptions[slot]
            end
        elseif not now then
            L.HostUtils().AddAI(options.PlayerName, options.AIPersonality, slot)
            now = gameInfo.PlayerOptions[slot]
        end
        if now then
            local changes = {}
            for _, key in { 'Faction', 'PlayerColor', 'ArmyColor', 'Team', 'StartSpot' } do
                if options[key] ~= nil and now[key] ~= options[key] then
                    changes[key] = options[key]
                end
            end
            if next(changes) then
                L.SetPlayerOptions(slot, changes)
            end
        end
    end
end

--- Host: starts restoring `path`. False and why when the save can't be used here.
function Start(L, path)
    local launch, why = ScfaSave_Launch(path)
    if not launch then
        return false, Said(why)
    end
    if not launch.sameBuild then
        return false, T('The save was made by another version of the game (%s).', tostring(launch.build))
    end
    -- FAF's SetGameOptions sends each option to the client (GpgNetSend takes numbers, strings and booleans). The
    -- tables FAF's launch adds to the options (ratings, clan tags, divisions) are made again at every launch, and
    -- Check doesn't compare tables; only the unit restrictions, which FAF's lobby sends as a flag, go back, and the
    -- income bonuses, which our SetGameOptions keeps from FAF's (lobby.lua, player handicap).
    local options = {}
    for key, value in (launch.scenario and launch.scenario.Options) or {} do
        if type(value) ~= 'table' or key == 'RestrictedCategories' or key == 'ScfaResourceBonus' then
            options[key] = value
        end
    end
    if not options.ScenarioFile and launch.scenario then
        options.ScenarioFile = launch.scenario.file
    end
    if ServerGame() then
        options.ScfaRestoreSave = launch.id
    end
    -- Bonuses given in this lobby before are none of the saved game's.
    if L.GameInfo().GameOptions.ScfaResourceBonus and not options.ScfaResourceBonus then
        options.ScfaResourceBonus = {}
    end
    state = { path = path, id = launch.id, launch = launch, slots = SlotsOf(launch), have = {} }
    L.SetGameOptions(options)
    Apply(L)
    if not ServerGame() then
        local ok, armWhy = ScfaSave_Arm(path, Replacements(L, Message(L).Slots))
        if not ok then
            state = false
            return false, Said(armWhy)
        end
    end
    L.Comm():BroadcastData(Message(L))
    L.AddChatText(Describe())
    LOG('SAVE LOBBY: restoring ' .. launch.id .. ' from ' .. path)
    -- FAF's host doesn't run UpdateGame when a player takes a seat, so the host looks at the seats itself: when
    -- someone joins, leaves or moves, it puts the save's layout back and tells everyone which save it is.
    local watched = state
    ForkThread(function()
        local seen = ''
        while state == watched do
            local key = ''
            for slot, player in L.GameInfo().PlayerOptions:pairs() do
                key = key .. slot .. '=' .. tostring(player.OwnerID) .. ';'
            end
            if key ~= seen then
                seen = key
                local ok, why = pcall(Refresh, L)
                if not ok then
                    WARN('scfa-re lobby restore: ' .. tostring(why))
                end
            end
            WaitSeconds(1)
        end
    end)
    return true
end

--- Host: back to a new game.
function Stop(L)
    if not state then
        return
    end
    state = false
    ScfaSave_Disarm()
    if ServerGame() then
        L.SetGameOptions({ ScfaRestoreSave = false })
    end
    L.Comm():BroadcastData({ Type = 'ScfaRestore', Id = false })
    L.AddChatText(T('Back to a new game.'))
end

--- Host: someone joined or the slots changed: put the save's layout back and tell the newcomer.
function Refresh(L)
    if not state then
        return
    end
    Apply(L)
    L.Comm():BroadcastData(Message(L))
end

--- Host, at the launch: a dropped player's seat nobody took gets a stand-in AI, so the launch keeps every saved army
--- in its slot. The restored sim's armies all come from the save, so the stand-in controls nothing; the engine keeps
--- that seat's saved command source with no player behind it (issue #580), and the army stays idle.
function FillOpenSeats(L)
    if not state then
        return
    end
    local gameInfo = L.GameInfo()
    for slot, saved in Message(L).Slots do
        local now = gameInfo.PlayerOptions[slot]
        if saved.Human and saved.Open and not now then
            L.HostUtils().AddAI(saved.Name, 'adaptive', slot)
            LOG('SAVE LOBBY: ' .. tostring(saved.Name) .. "'s seat stays empty; the army plays on idle")
        end
    end
end

--- Host: nil when every seat and option matches the save, else what's wrong (the lobby screen shows it too).
local function SeatProblem(L, message)
    local gameInfo = L.GameInfo()
    for slot, saved in message.Slots do
        local now = gameInfo.PlayerOptions[slot]
        if saved.Human and saved.Open and (not now or not now.Human) then
            -- A dropped player's seat nobody took: the army plays on idle (FillOpenSeats keeps its slot at the launch).
        elseif saved.Human then
            if not now or not now.Human then
                return T("%s's seat is empty.", saved.Name)
            end
            if now.OwnerID ~= saved.OwnerID and not saved.Open then
                return T("%s sits in %s's seat; only %s can have it.", now.PlayerName, saved.Name, saved.Name)
            end
            if not ServerGame() and now.OwnerID ~= L.LocalPlayerID() and not state.have[now.OwnerID] then
                return T("%s hasn't got the save yet.", now.PlayerName)
            end
        end
    end
    for slot, now in gameInfo.PlayerOptions:pairs() do
        if now.Human and not message.Slots[slot] then
            return T('%s sits in a seat the save has no army for.', now.PlayerName)
        end
    end
    -- The saved game goes on with the options it was started with.
    local saved = (state.launch.scenario and state.launch.scenario.Options) or {}
    for key, value in saved do
        local now = gameInfo.GameOptions[key]
        -- Who simulates is no part of the saved game (lobby.lua keeps the mode off in this lobby), nor is how far behind
        -- it spectators watch, nor how long it waits for a player who dropped out.
        if key == 'ScfaCarriedPlayers' or key == 'ScfaOwnPrograms' or key == 'ScfaSpectatorDelay'
            or key == 'ScfaRejoinWait' then
            now = nil
        end
        if now ~= nil and type(value) ~= 'table' and type(now) ~= 'table' and tostring(now) ~= tostring(value) then
            return T('The option %s is %s, but the save was played with %s.', tostring(key), tostring(now), tostring(value))
        end
    end
    return nil
end

--- Host, before the launch: nil when the lobby matches the save, else what's wrong.
function Check(L)
    if not state then
        return nil
    end
    local message = Message(L)
    local wrong = SeatProblem(L, message)
    if wrong then
        return wrong
    end
    -- The host's own choice, with the seats as they are now (on a game server, the server restores it).
    if ServerGame() then
        return nil
    end
    local ok, why = ScfaSave_Arm(state.path, Replacements(L, message.Slots))
    if not ok then
        return Said(why)
    end
    return nil
end

--- What the lobby screen shows of a restore, for the host and every player, or nil when the lobby is a new game:
--- { map, seconds, seats = { [slot] = { name, human, open } }, status, good }. `status` is what the launch waits for
--- (host) or where this player's copy of the save is (the others); `good` when nothing is missing.
function View(L)
    if state then
        local message = Message(L)
        local seats = {}
        for slot, saved in message.Slots do
            seats[slot] = { name = saved.Name, human = saved.Human, open = saved.Open }
        end
        local wrong = SeatProblem(L, message)
        return { map = message.Map, seconds = message.Seconds, seats = seats,
            status = wrong or T('Every saved player is in their seat.'), good = not wrong }
    end
    if not joined then
        return nil
    end
    local seats = {}
    for slot, saved in joined.slots or {} do
        seats[slot] = { name = saved.Name, human = saved.Human, open = saved.Open }
    end
    local status, good = T('You have the saved game.'), true
    if fetching == joined.id and Has('ScfaSave_FetchState') then
        local fetch = ScfaSave_FetchState()
        good = false
        if fetch.phase == 'fetching' and (fetch.total or 0) > 0 then
            status = T('Getting the saved game from the host: %d%% of %.1f MB',
                math.floor(100 * fetch.received / fetch.total), fetch.total / 1048576)
        else
            status = T('Getting the saved game from the host')
        end
    elseif asked and asked.id == joined.id and asked.answer == 'waiting' then
        good = false
        status = T('Waiting for your answer: take the saved game from the host?')
    elseif not joined.ok then
        good = false
        status = joined.why and T("You haven't got the saved game: %s", joined.why) or T("You haven't got the saved game.")
    end
    return { map = joined.map, seconds = joined.seconds, seats = seats, status = status, good = good }
end

-- Joiner without the save: gets the host's copy over the lobby link (ScfaSave_Fetch), then takes it as its own.

local function Fetch(L, data)
    if fetching == data.Id or not Has('ScfaSave_Fetch') then
        return fetching == data.Id
    end
    local ok, why = ScfaSave_Fetch(tostring(L.HostID()), data.Id)
    if not ok then
        LOG('SAVE LOBBY: the save could not be fetched from the host: ' .. tostring(why))
        L.AddChatText(T('The save could not be fetched from the host: %s', tostring(Said(why))))
        return false
    end
    fetching = data.Id
    L.AddChatText(T('Getting the saved game from the host...'))
    ForkThread(function()
        local shown = 0
        while fetching == data.Id do
            WaitSeconds(0.25)
            local fetch = ScfaSave_FetchState()
            if fetch.id ~= data.Id then
                fetching = false
                return
            end
            if fetch.phase == 'fetching' and fetch.total > 0 then
                local quarter = math.floor(4 * fetch.received / fetch.total)
                if quarter > shown and quarter < 4 then
                    shown = quarter
                    L.AddChatText(T('Saved game: %d%% of %.1f MB', 25 * quarter, fetch.total / 1048576))
                end
            elseif fetch.phase == 'done' then
                fetching = false
                local slots = (joined and joined.slots) or {}
                local armed, why = ScfaSave_Arm(fetch.path, Replacements(L, slots))
                why = Said(why)
                L.AddChatText(armed and T('Got the saved game from the host.') or
                    T('Got the saved game from the host, but %s.', tostring(why)))
                joined = { id = data.Id, ok = armed, slots = slots, map = data.Map, seconds = data.Seconds,
                    why = not armed and why or nil }
                L.Comm():SendData(L.HostID(), { Type = 'ScfaRestoreHave', Id = data.Id, Have = armed and true or false })
                return
            elseif fetch.phase == 'failed' or fetch.phase == 'idle' then
                fetching = false
                LOG('SAVE LOBBY: the save could not be fetched from the host: ' .. tostring(fetch.text))
                L.AddChatText(T('The saved game could not be fetched from the host: %s', tostring(Said(fetch.text))))
                return
            end
        end
    end)
    return true
end

local function ForgetQuestion()
    if asked and asked.dialog and asked.dialog.Destroy then
        pcall(asked.dialog.Destroy, asked.dialog)
    end
    asked = false
end

-- Joiner without the save: a saved game holds the sim's script code, so loading one is running what its sender wrote.
-- Nothing is asked of the host before this player says yes. Returns true once they have.
local function MayFetch(L, data)
    if not Has('ScfaSave_Fetch') then
        return false
    end
    if asked and asked.id == data.Id then
        return asked.answer == 'yes'
    end
    ForgetQuestion()
    if not L.Ask or questions >= 5 then -- a host that keeps changing the save doesn't get to keep asking
        return false
    end
    questions = questions + 1
    local question = { id = data.Id, answer = 'waiting' }
    asked = question
    local seconds = math.floor(tonumber(data.Seconds) or 0)
    local text = T('%s wants to continue a saved game you don\'t have (%s, %d:%02d game time). Get it from them? A saved game can run code on your computer, like a program. Only take one from somebody you trust.',
        string.sub(tostring(data.SenderName or T('The host')), 1, 40), string.sub(tostring(data.Map), 1, 60), math.floor(seconds / 60), math.mod(seconds, 60))
    question.dialog = L.Ask(text, function()
        question.dialog = nil
        -- The host may have gone back to a new game, or to another save, while the question was open.
        if asked ~= question or question.answer ~= 'waiting' then
            return
        end
        question.answer = 'yes'
        LOG('SAVE LOBBY: the player takes the host\'s copy of ' .. tostring(data.Id))
        if joined and joined.id == data.Id and Fetch(L, data) then
            joined.why = T('it is still on its way')
        end
    end, function()
        question.dialog = nil
        if asked ~= question or question.answer ~= 'waiting' then
            return
        end
        question.answer = 'no'
        LOG('SAVE LOBBY: the player doesn\'t take the host\'s copy of ' .. tostring(data.Id))
        L.AddChatText(T('You didn\'t take the saved game, so the host can\'t start it with you.'))
        if joined and joined.id == data.Id then
            joined.why = T('you said no to the host\'s copy')
        end
    end)
    return asked == question and question.answer == 'yes'
end

--- Installs the two message types in FAF's lobby (its MessageHandlers table).
function Install(L, handlers)
    ForgetQuestion()
    questions = 0
    handlers.ScfaRestore = {
        Accept = function(data) return data.SenderID == L.HostID() end,
        Handle = function(data)
            if not data.Id then
                joined = false
                fetching = false
                ForgetQuestion()
                ScfaSave_Disarm()
                return
            end
            if data.Server then
                -- The game server restores it; this game only plays on (issue #577).
                if not joined or joined.id ~= data.Id then
                    L.AddChatText(T('Restoring a saved game on %s.', tostring(data.Map)))
                end
                joined = { id = data.Id, ok = true, slots = data.Slots or {}, map = data.Map, seconds = data.Seconds }
                L.Comm():SendData(L.HostID(), { Type = 'ScfaRestoreHave', Id = data.Id, Have = true })
                return
            end
            local path = ScfaSave_Find(data.Id)
            local ok, why = false, T("you haven't got this save")
            if path then
                ok, why = ScfaSave_Arm(path, Replacements(L, data.Slots or {}))
                why = Said(why)
            elseif MayFetch(L, data) then
                if Fetch(L, data) then
                    why = T('it is still on its way')
                end
            elseif asked and asked.id == data.Id then
                why = asked.answer == 'no' and T('you said no to the host\'s copy') or T('you haven\'t got it')
            end
            if not joined or joined.id ~= data.Id or joined.ok ~= ok then
                LOG('SAVE LOBBY: the host restores ' .. tostring(data.Id) .. '; ' ..
                    (ok and 'this game has it' or tostring(why)))
            end
            if not joined or joined.id ~= data.Id or joined.ok ~= ok then
                if ok then
                    L.AddChatText(T('Restoring a saved game on %s.', tostring(data.Map)))
                elseif not fetching and not (asked and asked.id == data.Id) then
                    L.AddChatText(T('The host restores a saved game, but %s.', tostring(why)))
                end
            end
            joined = { id = data.Id, ok = ok, slots = data.Slots or {}, map = data.Map, seconds = data.Seconds,
                why = not ok and why or nil }
            L.Comm():SendData(L.HostID(), { Type = 'ScfaRestoreHave', Id = data.Id, Have = ok and true or false })
        end,
    }
    handlers.ScfaRestoreHave = {
        Accept = function(data) return L.IsHost() end,
        Handle = function(data)
            if state and data.Id == state.id then
                local before = state.have[data.SenderID]
                state.have[data.SenderID] = data.Have and true or false
                if before ~= state.have[data.SenderID] and not data.Have then
                    L.AddChatText(T("%s hasn't got this save.", tostring(data.SenderName)))
                end
            end
        end,
    }
    -- A lobby starts as a new game, whatever an earlier lobby chose.
    if Has('ScfaSave_Disarm') then
        ScfaSave_Disarm()
    end
end
