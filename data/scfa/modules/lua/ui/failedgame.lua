-- Added in our engine implementation: a game the engine left because its load or its simulation failed
-- (WldSessionControl.cpp, LeaveFailedGame) says why in the menu that comes after it, the launcher or FAF's.

--- The notice's title and text, once per game that failed; nil without one.
function Take()
    local kind = GetFrontEndData('scfa_failed_game')
    if not kind then
        return nil
    end
    SetFrontEndData('scfa_failed_game', false)
    local T = import('/scfa/modules/lua/ui/launcher/lang.lua').T
    if kind == 'stopped' then
        return T('Game stopped'), T('The simulation ended with an error, so the game could not go on. The log says more.')
    end
    local why = T('Its simulation stopped with an error. The log says more.')
    if kind == 'threads' then
        why = T('The system gave the game too few threads. Close other programs and try again.')
    elseif kind == 'time' then
        why = T('It took too long to load.')
    end
    return T('Game not started'), why
end
