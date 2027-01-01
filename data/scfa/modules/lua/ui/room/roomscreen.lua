-- Which screen a room shows: ours (roomview.lua) or FAF's own lobby, the "Classic view". Only a player's click on one
-- of the two buttons is a choice, and it is kept for the kind of room it was made in: a skirmish, or a lobby with other
-- players. A screen that failed to update shows FAF's for as long as its room lasts, and stores nothing.

--- The profile's table of choices: for each kind of room, whether the player wants FAF's screen there.
kPreference = 'scfa_lobby_classic_rooms'

-- Before it there was one choice for every room, which a failed update set too: nobody can tell which it was.
local kOldPreference = 'scfa_lobby_classic'

--- The profile's choices; the old one leaves the profile.
function Stored(prefs)
    if prefs.GetFromCurrentProfile(kOldPreference) ~= nil then
        prefs.SetToCurrentProfile(kOldPreference, nil)
    end
    return prefs.GetFromCurrentProfile(kPreference)
end

function KindOf(singlePlayer)
    return singlePlayer and 'skirmish' or 'shared'
end

--- Whether a room of this kind shows FAF's screen. Anything in `stored` that no click has put there is no choice.
function ShowsClassic(stored, kind, failed)
    if failed then
        return true
    end
    return type(stored) == 'table' and stored[kind] == true
end

--- What to store after a click in a room of this kind; the other kind keeps its choice.
function Chosen(stored, kind, classic)
    local choices = {}
    for _, known in { 'skirmish', 'shared' } do
        choices[known] = ShowsClassic(stored, known, false)
    end
    choices[kind] = classic and true or false
    return choices
end
