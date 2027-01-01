-- Added in our engine implementation (issue #1412): what a lobby preset holds, as lines a window can show, without a
-- drawing. A preset is FAF's record (/lua/ui/lobby/presets.lua): Name, MapName, MapPath, GameOptions and GameMods.

local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
local T = Lang.T

--- An option value's key: its `key` field (which may be false), else the value itself.
local function KeyOf(value)
    if type(value) == 'table' and value.key ~= nil then
        return value.key
    end
    return value
end

local function Clean(text)
    return (string.gsub(LOC(text or ''), '%s+$', ''))
end

-- The words the lobby shows for `value` of `option`, or nil when the option no longer has it.
local function WordsOf(option, value)
    for _, one in option.values or {} do
        local key = KeyOf(one)
        if key == value or tostring(key) == tostring(value) then
            local text = Clean(type(one) == 'table' and one.text or option.value_text)
            if string.find(text, '%%s') then
                return string.format(text, tostring(key))
            end
            return text ~= '' and text or tostring(key)
        end
    end
    return nil
end

--- The lines of `preset`: { title, value }, the map first, then the mods, the restrictions and the options by name.
--- `lists` are FAF's lists of option definitions, `mods` the installed mods by uid, hasFile(path) whether the map is here.
function Lines(preset, lists, mods, hasFile)
    local map = preset.MapName or '?'
    local lines = { { T('Map'), hasFile(preset.MapPath) and map or T('%s (not installed)', map) } }
    local names = {}
    for uid, on in preset.GameMods or {} do
        if on then
            table.insert(names, mods[uid] and mods[uid].name or T('%s (not installed)', uid))
        end
    end
    table.sort(names)
    for i, name in names do
        table.insert(lines, { i == 1 and T('Mods') or '', name })
    end
    local known = {}
    for _, list in lists do
        for _, option in list or {} do
            known[option.key] = known[option.key] or option
        end
    end
    local options = preset.GameOptions or {}
    local restricted = table.getn(options.RestrictedCategories or {})
    if restricted > 0 then
        table.insert(lines, { T('Restrictions'), tostring(restricted) })
    end
    local rest = {}
    for key, value in options do
        if type(value) ~= 'table' and key ~= 'ScenarioFile' then
            local option = known[key]
            table.insert(rest, option and { Clean(option.label), WordsOf(option, value) or tostring(value) } or
                { key, tostring(value) })
        end
    end
    table.sort(rest, function(a, b)
        if a[1] == b[1] then
            return a[2] < b[2]
        end
        return a[1] < b[1]
    end)
    for _, line in rest do
        table.insert(lines, line)
    end
    return lines
end
