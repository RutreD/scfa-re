-- Per UI state. The option setter may run before the session's UI state exists.
-- Leave the native scheme alone when changing only Griff's button layout.
local radial

-- Only an actually constructed wheel takes over the rollover. If creation
-- fails, the original panels keep working, including outside a match.
running = false
info = false
preview = false
enhancement = false

function CloseInfo()
    info = false
    preview = false
    enhancement = false
end

function Set(value)
    if value ~= 'griff_radial' then
        CloseInfo()
        running = false
    end
    radial = value == 'griff_radial'
    return radial and 'griff' or value
end

function Active()
    if not rawget(_G, 'Griff_Wanted') or not Griff_Wanted() then
        return false
    end
    if radial == nil then
        radial = GetOptions('touch_scheme') == 'griff_radial'
    end
    return radial
end
