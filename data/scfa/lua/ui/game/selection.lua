-- Engine hook (data/scfa, appended to FAF's /lua/ui/game/selection.lua): the player's unit groups come back with a saved
-- game (#1381). The engine calls ResetSelectionSets on the loaded game's first beat with a list of units for each group's
-- name. FAF's file has no such function since its groups are tables with the units as keys; if it gets one, that is used.
if not rawget(getfenv(1), 'ResetSelectionSets') then
    ---@param newSets table<string, UserUnit[]>
    function ResetSelectionSets(newSets)
        selectionSets = {}
        for name, units in newSets do
            local set = {}
            for _, unit in units do
                set[unit] = true
            end
            selectionSets[name] = set
        end
        -- Whoever listens already hears of a group as if it was just made. The column of groups on the screen is
        -- built after this beat and asks for each group by itself (controlgroups.lua, CreateUI).
        for name, units in newSets do
            for _, callback in selectionSetCallbacks do
                callback(name, units, false)
            end
        end
    end
end
