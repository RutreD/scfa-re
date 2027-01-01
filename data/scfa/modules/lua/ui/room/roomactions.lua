-- The buttons a room has beside its lists, and where each of them stands. 'start' are those that decide which game is
-- played: at the lower edge beside Launch game, in every size of the window. 'tool' are those that change the set-up or
-- the view: in the upper row, and behind More where the window is small.

-- { name, place, whether a room { skirmish, host, saves } has it }. `saves`: this build restores multiplayer saves.
local kActions = {
    { 'load', 'start', function(room) return room.skirmish or (room.host and room.saves) end },
    { 'presets', 'tool', function(room) return room.host and not room.skirmish end },
    { 'fillAI', 'tool', function(room) return room.host end },
}

--- The places of the buttons this room has, by their names.
function Of(room)
    local places = {}
    for _, action in kActions do
        if action[3](room) then
            places[action[1]] = action[2]
        end
    end
    return places
end

--- How the buttons of a row share `room`, and the size of their labels: the largest of `sizes` at which each label stands
--- in its button, whatever the language. Every button is { width it likes to have, its least width at a size (function) }.
--- Returns the size and the widths in order; at the last size they are what the room allows.
function Share(buttons, room, sizes)
    local size, needs, needed = nil, nil, 0
    for _, try in sizes do
        size, needs, needed = try, {}, 0
        for i, button in buttons do
            needs[i] = button[2](try)
            needed = needed + needs[i]
        end
        if needed <= room then
            break
        end
    end
    local liked = 0
    for i, button in buttons do
        liked = liked + math.max(button[1], needs[i])
    end
    local widths = {}
    for i, button in buttons do
        local like = math.max(button[1], needs[i])
        if liked <= room then
            widths[i] = like
        elseif needed <= room then
            widths[i] = math.floor(needs[i] + (like - needs[i]) * (room - needed) / (liked - needed))
        else
            widths[i] = math.floor(needs[i] * room / needed)
        end
    end
    return size, widths
end
