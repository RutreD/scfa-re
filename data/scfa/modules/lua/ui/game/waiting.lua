-- How long a match waits for a player who fell out of it, and what the others are told meanwhile (connglass.lua). The
-- clients are GetSessionClients' entries: `rejoinStage`, `rejoinProgress`, `rejoinSilent` and `awaySeconds` are there
-- only in a game that every player's engine lets a player come back to.
--
-- The lobby option ScfaRejoinWait says how long one player may be away in the whole match, in seconds: every absence
-- counts from the last contact until they play again, and the next one goes on with what is left. '0' leaves it to
-- FAF's disconnection delay, as does a game that can't take a player back.

-- Without the option: a match from the matchmaker, or from a host whose lobby doesn't have it.
local kDefaultWait = 300
-- A player who is on the way back when the time runs out still gets this long.
local kLastStretch = 60

--- The player has a new connection and takes their seat back.
function IsReturning(client)
    local stage = client.rejoinStage
    return client.connected and not client['local'] and
        (stage == 'transfer' or stage == 'loading' or stage == 'catchingUp') or false
end

--- The match waits for this player.
function IsAway(client)
    return client.connected and (client.quiet > 5000 or IsReturning(client)) or false
end

--- A player on the way back reports every second; loading a map can go quiet by itself.
function IsSilent(client)
    return IsReturning(client) and (client.rejoinSilent or 0) > (client.rejoinStage == 'loading' and 30 or 5)
end

--- For `client`, away in a game with `options`: the seconds that count, from when on a vote can eject the player, and
--- when the game does it itself. `open` is how long the window has been open, which FAF's rule counts from.
function Times(client, options, open)
    local delay = tonumber(options and options.DisconnectionDelay02 or 90) - 5
    local force = math.max(delay * 2, 85)
    if not client.awaySeconds then
        return open, delay, force
    end
    local wait = tonumber(options and options.ScfaRejoinWait or kDefaultWait) or kDefaultWait
    -- The window opens 5 s into the silence.
    force = wait > 0 and wait or force + 5
    return client.awaySeconds, math.min(delay + 5, force), force
end

--- Whether the game goes on without the player: `away` and `force` are Times' first and last.
function IsOver(client, away, force)
    if IsReturning(client) and not IsSilent(client) and client.awaySeconds then
        force = force + kLastStretch
    end
    return away > force
end

--- Whether the player `me` of the match only watches: defeated, or an observer, who has no army among `armies` at all.
function OnlyWatches(me, armies)
    if not me or not next(armies) then
        return false -- nobody's army is known
    end
    return not armies[me] or armies[me].outOfGame == true
end

--- Whether the game of somebody who only watches votes against `client`, the entry `index` of `clients`; `away` and
--- `unlock` are Times' first two, `armies` each client's army. FAF lets a watching player's game vote by itself once it
--- can, so that nobody has to ask them. Where players come back one vote takes the seat away for good: there it only
--- joins the players once each of them has voted.
function WatcherVotes(client, index, clients, armies, away, unlock)
    if away <= unlock then
        return false
    end
    if not client.awaySeconds then
        return true
    end
    local voted = 0
    for other, player in clients do
        if other ~= index and player.connected and not IsAway(player) and armies[other] and
            not armies[other].outOfGame then
            local found = false
            for _, by in client.ejectedBy or {} do
                found = found or by == other
            end
            if not found then
                return false
            end
            voted = voted + 1
        end
    end
    return voted > 0
end

--- What a player on the way back does now, in the player's language; `since` is how long this stage has lasted.
function StageText(client, since, T, Clock)
    local percent = client.rejoinProgress and math.floor(client.rejoinProgress * 100)
    if IsSilent(client) then
        return T('No answer for %s', Clock(client.rejoinSilent))
    elseif client.rejoinStage == 'transfer' then
        return percent and T('Step 1 of 2: receiving the game, %d%%', percent) or T('Step 1 of 2: receiving the game')
    elseif client.rejoinStage == 'loading' then
        return T('Step 2 of 2: loading the map, %s', Clock(since))
    end
    return percent and T('Catching up, %d%%', percent) or T('Catching up')
end

--- How far a player is on the way back, 0 to 1, over both steps; the map's loading has no measure. Only
--- a game that got no save, or can't load it, plays the recording after that.
function Share(client)
    local progress = math.max(0, math.min(1, client.rejoinProgress or 0))
    if client.rejoinStage == 'transfer' then
        return progress / 2
    elseif client.rejoinStage == 'loading' then
        return 1 / 2
    end
    return (1 + progress) / 2
end
