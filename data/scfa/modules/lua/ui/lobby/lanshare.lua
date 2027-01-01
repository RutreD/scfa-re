-- The map and the sim mods of a LAN game from the computer of its host (docs/playing/LAN_FILES.md). A player who joins
-- asks the host for the map the game lacks here, before FAF, and for the sim mods after a yes, as a mod is code. FAF's
-- lobby turns a player away who lacks a sim mod; the host waits instead for one who can get it here. The lobby hook
-- (/scfa/lua/ui/lobby/lobby.lua) has the lobby `of` for all this; the engine packs, gives and gets the files
-- (ScfaLanShare_Give, CLobby.FetchFromPeer). Players say what they need in lobby messages of one type, kMessage:
--   to the host: { ask = 'map', nr }, { ask = 'mods', nr }, or { ask = 'no' } for mods that aren't taken;
--   from it: { give = 'map', nr, file, port, key, kib, why } and { give = 'mods', nr, port, key, why, mods = { { uid,
--   name, kib, why } } }, `nr` being the question's and `kib` the KiB its files take: a number is a float, which holds no
--   larger size in bytes exactly.
-- What comes in one is another player's word: of the wrong kind it is no word at all.

local Mods = import('/lua/mods.lua')
local Prefs = import('/lua/user/prefs.lua')
local MapFetch = import('/scfa/modules/lua/ui/launcher/mapfetch.lua')
local Downloads = import('/scfa/modules/lua/ui/launcher/downloads.lua')
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
local T = Lang.T
local Mark = Lang.Mark

kMessage = 'ScfaLanFiles1'

-- The host packs a large map before it answers.
local kAnswerSeconds = 90
local kMostMods = 100
-- How many mods the question names, and how long a name is there.
local kNamed, kNameLength = 6, 60
-- Maps come unasked, and stay: this many KiB of them from one host, each counting for some at least.
local kMostMapsKib, kLeastMapKib = 1048576, 10240

local given = {}   -- what the host gives, by kind: { key (the map's file, or the mods' uids), at }
local watched = false -- the lobby the host gives for
local players = {} -- the host's players who lacked a sim mod, by id: { name, joining, lent, refused }, both sets of uids
local answering = {} -- the questions of the players that the host still answers, and the number of each one's last
local answers = {} -- the host's last word on each kind
local questions = 0 -- the number of this player's last question
local taken = 0 -- the KiB of maps that this lobby's host has given
-- The sim mods this computer lacks: { of, key (all of the game's), missing, text, working }.
local mods = false
local told = false -- the game's sim mods, as this player's last word on them was sent for: { of, key }

local function Text(value)
    return type(value) == 'string' and value ~= '' and string.sub(value, 1, 200) or nil
end

--- Another player's name for a mod, for one line of a question.
local function Name(value)
    local text = Text(value)
    if text and string.len(text) > kNameLength then
        -- No part of a letter at the end.
        text = string.gsub(string.sub(text, 1, kNameLength), '[\192-\255]?[\128-\191]*$', '')
    end
    return text and (string.gsub(text, '%c', ' ')) or nil
end

--- The size in another player's word, or nil for what is none (the engine has the upper limit, LanBytes).
local function Kib(value)
    return type(value) == 'number' and value >= 1 and value or nil
end

local function Size(kib)
    return string.format('%.1f MB', math.max(0.1, kib / 1024))
end

--- Whether this lobby passes files at all: a LAN game with the option on. In a FAF game the players' links end at a
--- program on this computer, and a game server has its own files.
function On(of)
    return rawget(_G, 'ScfaLanShare_Give') ~= nil and of.Lan() and Prefs.GetOption('scfa_lan_files') ~= false
end

--- That player as the lobby has them, if their engine knows the messages of this file.
local function Peer(of, id)
    local peer = id and of.comm:GetPeer(id)
    return type(peer) == 'table' and type(peer.features) == 'table' and peer.features.LanFiles == true and peer or nil
end

--- Whether files can go between this computer and that player's: both on one network, both with this engine. The two
--- need not agree: who joins by the router's outer address sees the host there, and the host sees them beside it.
local function With(of, id)
    local peer = Peer(of, id)
    return peer ~= nil and peer.lan == true
end

-- ---------------------------------------------------------------------------------------------------------------
-- The host.

--- Ends what is given, and forgets who waited for it.
function Stop()
    if rawget(_G, 'ScfaLanShare_Stop') then
        ScfaLanShare_Stop()
    end
    given, players, answering, answers, taken = {}, {}, {}, {}, 0
    mods, told, watched = false, false, false
end

--- Gives `files` of the kind `kind` under the name `key`, unless they are given already, and calls answer(state, nr)
--- once they can be had, or can't: once for the player `id`, to their last question, however often they ask meanwhile.
local function Give(of, id, nr, kind, key, files, answer)
    local question, open = kind .. ' ' .. tostring(id) .. ' ' .. key, answering
    local answered = open[question]
    open[question] = nr
    if answered then
        return
    end
    local state, before = ScfaLanShare_State(kind), given[kind]
    -- One that ended by itself is given again, but what can't be given isn't packed again for each question.
    if not before or before.key ~= key or not state or
        (state.state == 'stopped' and GetSystemTimeSeconds() - before.at > 30) then
        given[kind] = { key = key, at = GetSystemTimeSeconds() }
        ScfaLanShare_Give(kind, files)
    end
    if watched ~= of then
        watched = of
        ForkThread(function()
            while of.Open() do
                WaitSeconds(1)
            end
            if watched == of then
                Stop()
            end
        end)
    end
    ForkThread(function()
        local state = ScfaLanShare_State(kind)
        while state and state.state == 'packing' and given[kind] and given[kind].key == key and of.Open() do
            WaitSeconds(0.25)
            state = ScfaLanShare_State(kind)
        end
        local last = open[question]
        open[question] = nil
        if state and given[kind] and given[kind].key == key and of.Open() then
            answer(state, last)
        end
    end)
end

local function GiveMap(of, id, nr)
    local file = of.Scenario()
    if not file or file == '' then
        return
    end
    Give(of, id, nr, 'map', file, { map = file }, function(state, nr)
        of.Send(id, { give = 'map', nr = nr, file = file, port = state.port, key = state.key, kib = state.kib.map,
            why = state.refused.map or (state.state ~= 'ready' and (Text(state.why) or Mark('it could not be packed'))) or nil })
    end)
end

local function GiveMods(of, id, nr)
    local all, uids, files = Mods.AllMods(), {}, {}
    for uid in of.SimMods() do
        if all[uid] then
            table.insert(uids, uid)
            files[uid] = all[uid].location .. '/mod_info.lua'
        end
    end
    table.sort(uids)
    Give(of, id, nr, 'mods', table.concat(uids, ' '), files, function(state, nr)
        local list = {}
        for _, uid in uids do
            table.insert(list, { uid = uid, name = state.names[uid] or tostring(all[uid].name), kib = state.kib[uid],
                why = state.refused[uid] })
        end
        of.Send(id, { give = 'mods', nr = nr, port = state.port, key = state.key, mods = list,
            why = state.state ~= 'ready' and (Text(state.why) or Mark('they could not be packed')) or nil })
    end)
end

--- The player `id` who has the mods `had` lacks some of `wanted`: true when they get them here. They then count as
--- having them, so that FAF's lobby neither turns them away nor leaves the mods out; `lent` holds which. What they said
--- no to they aren't asked for again. `quiet`: the chat has said so already.
local function Holds(of, id, name, had, wanted, joining, quiet)
    local player = players[id] or { lent = {}, refused = {} }
    local missing = {}
    for uid in wanted do
        if not had[uid] and not player.refused[uid] then
            missing[uid] = true
        end
    end
    if not next(missing) or not On(of) or not With(of, id) then
        return false
    end
    players[id] = player
    player.name = tostring(name)
    player.joining = player.joining or joining
    for uid in missing do
        player.lent[uid] = true
        had[uid] = true
    end
    if not quiet then
        of.Say(T('%s gets the sim mods of this game from this computer.', player.name))
    end
    return true
end

--- A player's word on which mods they have (FAF's SetAvailableMods), before FAF's lobby reads it; `first`: they come in
--- with it. True while they do: FAF's lobby then turns them away when a mod of the game is missing. In a LAN game more
--- such words follow, and in those the game's mods go by the player's and not the player by the game's.
function PlayerHas(of, data, wanted, first)
    local player = players[data.SenderID]
    local comes = first or player and player.joining or not of.Lan()
    local waited = player and next(player.lent)
    if player then
        player.lent = {}
    end
    if not Holds(of, data.SenderID, data.Name, data.Mods, wanted, first, waited) and waited then
        player.joining = false
        of.Say(T('%s has the sim mods of this game now.', player.name))
    end
    return comes
end

--- The players' sets of mods `available` for the host's choice: one who can get mods here counts as having each that
--- they didn't say no to.
function CanHave(of, available)
    local sets = {}
    for id, had in available do
        local theirs, refused = had, players[id] and players[id].refused or {} -- a loop's variable is one for all rounds
        if On(of) and With(of, id) then
            sets[id] = setmetatable({}, { __index = function(_, uid) return theirs[uid] or not refused[uid] end })
        else
            sets[id] = theirs
        end
    end
    return sets
end

--- The host's choice of mods changes: the players who lack one can get it. `available` is each player's set.
function ModsChange(of, available, wanted)
    if wanted and On(of) then
        for id, had in available do
            Holds(of, id, of.Name(id), had, wanted, false)
        end
    end
end

--- A player doesn't take the mods: one who came in without them goes, as in FAF's lobby. For one who was here before,
--- the mods stay off, also as there.
local function Refused(of, id)
    local player = players[id]
    local lent = player and player.lent
    if not lent or not next(lent) then
        return
    end
    player.lent = {}
    for uid in lent do
        player.refused[uid] = true
    end
    if not player.joining then
        of.Say(T("%s doesn't take the sim mods: they stay off.", player.name))
    end
    of.Lacks(id, lent, player.joining and player.name or nil)
end

--- The player is gone.
function PlayerLeft(id)
    players[id] = nil
end

--- The names of the players who still get one of the mods `wanted`, the game's own: it can't start with them yet. (The
--- host may have chosen more, which stay off while somebody lacks them; nobody is asked for those.) One without a seat
--- isn't in the game, and there the host has nobody to turn away.
function Waiting(of, wanted)
    local names = {}
    for id, player in players do
        local name = of.Name(id)
        for uid in player.lent do
            if name and wanted[uid] then
                table.insert(names, tostring(name))
                break
            end
        end
    end
    table.sort(names)
    return names
end

--- A message of the type kMessage.
function Receive(of, data)
    if of.IsHost() then
        local id, ask, nr = data.SenderID, data.ask, tonumber(data.nr) or 0
        if ask == 'no' then
            Refused(of, id)
        elseif ask ~= 'map' and ask ~= 'mods' then
            return
        elseif not On(of) or not With(of, id) then
            -- Said at once, as the player waits for an answer.
            of.Send(id, { give = ask, nr = nr, file = of.Scenario(), why = Mark('the host gives no files') })
        elseif ask == 'map' then
            GiveMap(of, id, nr)
        else
            GiveMods(of, id, nr)
        end
    elseif data.SenderID == of.HostID() and (data.give == 'map' or data.give == 'mods') then
        answers[data.give] = data
    end
end

-- ---------------------------------------------------------------------------------------------------------------
-- The other players.

--- Asks the host for `kind` and waits for its answer, which is about `file` if one is named (the host may have gone on to
--- another map); nil when none comes, or nobody wants it any more.
local function Ask(of, kind, wanted, file)
    questions = questions + 1
    local nr = questions
    of.Send(of.HostID(), { ask = kind, nr = nr })
    local since = GetSystemTimeSeconds()
    while wanted() and GetSystemTimeSeconds() - since < kAnswerSeconds do
        local answer = answers[kind]
        if answer and answer.nr == nr and (not file or
            type(answer.file) == 'string' and string.lower(answer.file) == string.lower(file)) then
            return answer
        end
        WaitSeconds(0.25)
    end
end

--- Gets `asked` ({ kind, file, name, title, kib }) from the host, whose `answer` names the port and the key: true, or
--- false and why. show(percent) hears how far it is.
local function Get(of, answer, asked, wanted, show)
    asked.port, asked.key = tonumber(answer.port), Text(answer.key)
    if not asked.port or not asked.key then
        return false, T("the host's answer can't be read")
    end
    local id, why = of.comm:FetchFromPeer(of.HostID(), asked)
    if not id then
        return false, Lang.EngineSays(why)
    end
    local state = MapFetch.Wait(id, function(now)
        if not wanted() then
            FafLibrary_StopJob(id)
        else
            show(Downloads.Percent(now.received, now.total) or 0)
        end
    end)
    if state and state.state == 'done' then
        return true
    end
    WARN('scfa-re lobby: the host\'s ' .. asked.kind .. ' didn\'t come: ' .. tostring(state and state.message))
    return false, state and Text(state.message) and Lang.EngineSays(Text(state.message)) or T('no answer')
end

--- Whether this player's host gives files.
function HostGives(of)
    return not of.IsHost() and On(of) and With(of, of.HostID())
end

--- The map `file` in the folder `folder` from the host, for lobbymap.lua's thread: true once the game has it, else false
--- and why.
function GetMap(of, file, folder, show, wanted)
    show(T('Asking the host for the map %s', folder))
    local answer = Ask(of, 'map', wanted, file)
    if not answer then
        return false, T("the host didn't answer")
    elseif answer.why then
        local reason = Text(answer.why)
        return false, (reason and Lang.EngineSays(T(reason))) or T("the host can't give it")
    end
    local kib = Kib(answer.kib)
    if not kib then
        return false, T("the host's answer can't be read")
    end
    local counts = math.max(kib, kLeastMapKib)
    if taken + counts > kMostMapsKib then
        return false, T('this host has given maps of %s already', Size(taken))
    end
    local got, why = Get(of, answer, { kind = 'map', file = 'map', name = folder, title = folder, kib = kib }, wanted,
        function(percent)
            show(T('Getting the map %s from the host... %d %%', folder, percent))
        end)
    if got then
        taken = taken + counts
    end
    Widgets.ForgetScenario(folder)
    if got and not ScfaLibrary_HasMap(folder) then
        return false, T('the map files are missing')
    end
    return got, why
end

--- The mods in the host's word that this computer lacks, or nil and why the host can't give them all.
local function Listed(answer, missing)
    local byUid, count = {}, 0
    for _, mod in type(answer.mods) == 'table' and answer.mods or {} do
        count = count + 1
        if count > kMostMods then
            break
        end
        if type(mod) == 'table' and Text(mod.uid) then
            byUid[mod.uid] = mod
        end
    end
    local list = {}
    for _, uid in missing do
        local mod = byUid[uid]
        local name = mod and Name(mod.name) or Name(uid)
        if not mod or mod.why or not Kib(mod.kib) then
            return nil, T("the host can't give %s: %s", name, mod and Text(mod.why) and Lang.EngineSays(Text(mod.why)) or T('no answer'))
        end
        table.insert(list, { uid = uid, name = name, title = Text(mod.name) or '', kib = mod.kib })
    end
    -- The largest first: the question names those.
    table.sort(list, function(a, b)
        return a.kib > b.kib
    end)
    return list
end

--- 'A (12.0 MB), B (1.0 MB), 3 more (1.5 MB)' for a question: a few by name, the others as a number with their size.
local function Names(list)
    local lines, others = {}, 0
    for index, mod in list do
        if index <= kNamed then
            table.insert(lines, mod.name .. ' (' .. Size(mod.kib) .. ')')
        else
            others = others + mod.kib
        end
    end
    if others > 0 then
        table.insert(lines, T('%d more', table.getn(list) - kNamed) .. ' (' .. Size(others) .. ')')
    end
    return table.concat(lines, ', ')
end

local GetMods

--- The player doesn't take what is still missing; what came meanwhile the host hears of first.
local function No(this)
    this.of.Have()
    this.of.Send(this.of.HostID(), { ask = 'no' })
end

--- The mods didn't come: another try, or the lobby goes on without this player, or without the mods.
local function Failed(this, why)
    this.working, this.text = false, T("The sim mods of this game didn't come: %s", Lang.EngineSays(why))
    WARN('scfa-re lobby: ' .. this.text)
    this.of.Refresh()
    this.of.Ask(this.text, T('Try again'), function()
        if mods == this and this.of.Open() then
            GetMods(this)
        end
    end, T('Not now'), function()
        if mods == this and this.of.Open() then
            No(this)
        end
    end)
end

local function Done(this)
    mods = false
    this.of.Say(T('The sim mods of this game are here.'))
    this.of.ModsHere()
end

local function Load(this, answer, list)
    ForkThread(function()
        local function Wanted()
            return mods == this and this.of.Open()
        end
        for index, mod in list do
            local asked = { kind = 'mod', file = mod.uid, name = mod.uid, title = mod.title, kib = mod.kib }
            local got, why = Get(this.of, answer, asked, Wanted, function(percent)
                    this.text = T('Getting the sim mod %s from the host (%d of %d)... %d %%', mod.name, index,
                        table.getn(list), percent)
                    this.of.Refresh()
                end)
            pcall(Mods.ClearCache)
            if got and not Mods.AllMods()[mod.uid] then
                got, why = false, T('the mod files are missing')
            end
            if not Wanted() then
                return
            elseif not got then
                return Failed(this, mod.name .. ': ' .. Lang.EngineSays(why))
            end
            LOG('scfa-re lobby: the sim mod ' .. mod.name .. ' is here')
        end
        Done(this)
    end)
end

GetMods = function(this)
    -- Some came before the last try failed, or by another way.
    local all, missing = Mods.AllMods(), {}
    for _, uid in this.missing do
        if not all[uid] then
            table.insert(missing, uid)
        end
    end
    if table.getn(missing) == 0 then
        return Done(this)
    end
    this.working, this.text = true, T('Asking the host for the sim mods of this game')
    this.of.Refresh()
    ForkThread(function()
        local function Wanted()
            return mods == this and this.of.Open()
        end
        local answer = Ask(this.of, 'mods', Wanted)
        if not Wanted() then
            return
        end
        local list, why = nil, T("the host didn't answer")
        if answer and answer.why then
            local reason = Text(answer.why)
            why = (reason and Lang.EngineSays(T(reason))) or T("the host can't give it")
        elseif answer then
            list, why = Listed(answer, missing)
        end
        if not list then
            return Failed(this, why)
        end
        local names = Names(list)
        this.text = T('Sim mods missing: %s', names)
        this.of.Refresh()
        this.of.Ask(T('This game runs sim mods that you lack: %s. Get them from the host? A mod is code that runs in ' ..
            'your game.', names), T('Get them'), function()
            if Wanted() then
                Load(this, answer, list)
            end
        end, T('No'), function()
            if Wanted() then
                No(this)
            end
        end)
    end)
end

--- `uids` are the sim mods of the game this player is in: asks for the ones that aren't here, once for each choice of
--- the host.
function FollowMods(of, uids)
    local all, game, missing = Mods.AllMods(), {}, {}
    for uid in uids or {} do
        if type(uid) == 'string' and table.getn(game) < kMostMods then
            table.insert(game, uid)
            if not all[uid] then
                table.insert(missing, uid)
            end
        end
    end
    table.sort(game)
    table.sort(missing)
    local key = table.concat(game, ' ')
    if mods and mods.of == of and mods.key == key then
        return -- they are coming, one after the other, or didn't
    end
    if mods then
        mods.of.Unask() -- the host's choice before this one
    end
    mods = false
    if of.IsHost() or not of.Lan() or not Peer(of, of.HostID()) or (told and told.of == of and told.key == key) then
        return
    end
    -- This host may count the player as getting a mod: it hears anew what is here with each choice of its own, and also
    -- when the player gets none from it.
    told = { of = of, key = key }
    if table.getn(missing) == 0 then
        of.Have()
    elseif HostGives(of) then
        mods = { of = of, key = key, missing = missing }
        GetMods(mods)
    else
        of.Send(of.HostID(), { ask = 'no' })
    end
end

--- While this computer lacks sim mods of the game: how far they are, and whether they still may come.
function State(of)
    if mods and mods.of == of then
        return mods.text, mods.working or false
    end
end

--- Another try, by the player, for mods that didn't come.
function Again(of)
    if mods and mods.of == of and not mods.working then
        GetMods(mods)
    end
end
