-- The choices behind the lobby room's unit restrictions window (restrictglass.lua). FAF's
-- presets (/lua/ui/lobby/unitsrestrictions.lua) name units by expressions of categories and commander upgrades by
-- name; this works out once which units each preset bans, and from the presets and the single units that are on, what
-- is banned and why. What it hands back is what FAF's window does: preset keys, unit ids and upgrade names.

local Mark = import('/scfa/modules/lua/ui/launcher/lang.lua').Mark -- the English texts, shown with T

--- The groups the units are shown in: FAF's groups (GetUnitsGroups) in this order, with their titles.
Groups = {
    { 'CONSTRUCT', Mark('Factories and engineers') },
    { 'LAND', Mark('Land') },
    { 'AIR', Mark('Air') },
    { 'NAVAL', Mark('Naval') },
    { 'DEFENSES', Mark('Defences and weapons') },
    { 'ECONOMIC', Mark('Economy') },
    { 'SUPPORT', Mark('Shields, radar, walls') },
    { 'ACU', Mark('Commander upgrades') },
    { 'SCU', Mark('Support commander') },
    { 'CIVILIAN', Mark('Civilian') },
}

--- The presets by what they do; one that no group names goes to the last.
PresetGroups = {
    { Mark('Tech level'), { 'T1', 'T2', 'T3', 'T4' } },
    { Mark('Kind of unit'), { 'LAND', 'AIR', 'NAVAL', 'BASE', 'HOVER', 'AMPHIBIOUS', 'SUBS', 'BOTS' } },
    { Mark('One kind at one tech level'), { 'T1_LAND_SPAM', 'T1_AIR_SPAM', 'T1_NAVY_SPAM', 'T1_BASE_SPAM', 'T2_LAND_SPAM',
        'T2_AIR_SPAM', 'T2_NAVY_SPAM', 'T2_BASE_SPAM', 'T3_LAND_SPAM', 'T3_AIR_SPAM', 'T3_NAVY_SPAM', 'T3_BASE_SPAM' }, 4 },
    { Mark('Missiles and nukes'), { 'TMLBASE', 'TMLMOBILE', 'TMLNAVAL', 'TMLDEF', 'NUKET3ML', 'NUKENAVAL', 'NUKET4ML', 'NUKET3DEF' } },
    { Mark('Artillery and satellites'), { 'T1ARTY', 'T2ARTY', 'T3ARTY', 'T4ARTY', 'SATELLITE', 'T3_MOBILE_ARTY' } },
    { Mark('Attack'), { 'DIRECTFIRE_LAND', 'DIRECTFIRE_BOTS', 'DIRECTFIRE_AIR', 'DIRECTFIRE_GUNSHIPS', 'DIRECTFIRE_NAVY',
        'T3_AIR_BOMBERS', 'T3_AIR_GUNSHIPS', 'SNIPES_AIR', 'SNIPES_BOTS', 'SNIPES_LAND', 'SNIPES_BASE', 'TORPEDO_AIR',
        'TORPEDO_BASE', 'TORPEDO_BOATS', 'TORPEDO_LAND' } },
    { Mark('Defence'), { 'DIRECTFIRE_BASE', 'DIRECTFIRE_BASE_T1', 'DIRECTFIRE_BASE_T2', 'DIRECTFIRE_BASE_T3', 'ANTIAIR_BASE',
        'ANTIAIR_LAND', 'ANTIAIR_FIGHTERS', 'ANTIAIR_NAVY', 'T3_MOBILE_AA', 'SHIELD_BASE', 'SHIELD_LAND', 'SHIELD_NAVY',
        'SHIELD_AIR' } },
    { Mark('Radar and stealth'), { 'INTEL_BASE', 'INTEL_AIR', 'INTEL_SONAR', 'INTEL_OPTICS', 'STEALTH_BASE', 'STEALTH_LAND',
        'STEALTH_AIR', 'STEALTH_NAVY' } },
    { Mark('Economy'), { 'MASSINCOME', 'ENGYINCOME', 'FABS', 'PARAGON' } },
    { Mark('Engineers and transport'), { 'ENGINEERS', 'ENGISTATION', 'ENGIDRONES', 'SUPCOMS', 'SUPPFAC', 'AIR_TANSPORTS' } },
    { Mark('Commander upgrades'), { 'TELE', 'RAS', 'TMLPACK', 'BILLY', 'CLOAK' } },
    { Mark('Other'), {} },
}

--- One click for what hosts ask for most.
ReadySets = {
    { Mark('No nukes'), { 'NUKET3ML', 'NUKENAVAL', 'NUKET4ML', 'BILLY' } },
    { Mark('No game enders'), { 'T3ARTY', 'T4ARTY', 'NUKET4ML', 'PARAGON', 'SATELLITE' } },
    { Mark('Tech 1 only'), { 'T2', 'T3', 'T4', 'SUPCOMS' } },
    { Mark('Up to tech 2'), { 'T3', 'T4', 'SUPCOMS' } },
    { Mark('Land war'), { 'AIR', 'NAVAL' } },
    { Mark('No cheap tricks'), { 'TELE', 'BILLY', 'SNIPES_BOTS', 'SNIPES_LAND' } },
}

local kOperators = { ['('] = true, [')'] = true, ['*'] = true, ['+'] = true, ['-'] = true }

--- `expression` ("(TECH3 * NAVAL) - xss0202") as a function that tells whether a blueprint matches it: '*' both, '+'
--- either, '-' and not, from left to right with no order among them, as FAF's Contains (unitsanalyzer.lua) reads it.
--- nil for a text it can't read.
function Compile(expression)
    local tokens, word = {}, ''
    for i = 1, string.len(expression) + 1 do
        local c = string.sub(expression, i, i)
        if c == '' or c == ' ' or kOperators[c] then
            if word ~= '' then
                table.insert(tokens, word)
                word = ''
            end
            if kOperators[c] then
                table.insert(tokens, c)
            end
        else
            word = word .. c
        end
    end
    local at = 1
    local function Read(inside)
        local terms, operator = {}, nil
        while tokens[at] and tokens[at] ~= ')' do
            local token = tokens[at]
            at = at + 1
            local test
            if token == '(' then
                test = Read(true)
                if not test then return nil end
            elseif kOperators[token] then
                return nil
            else
                local id = string.lower(token)
                test = function(bp)
                    return bp.CategoriesHash and bp.CategoriesHash[token] or string.lower(bp.ID or '') == id
                end
            end
            table.insert(terms, { operator, test })
            operator = tokens[at]
            if operator and operator ~= ')' then
                if not kOperators[operator] or operator == '(' then return nil end
                at = at + 1
            end
        end
        if inside then
            if tokens[at] ~= ')' then return nil end
            at = at + 1
        end
        if not terms[1] then return nil end
        return function(bp)
            local result
            for i, term in terms do
                local op = term[1]
                if i == 1 then
                    result = term[2](bp)
                elseif op == '*' then
                    result = result and term[2](bp)
                elseif op == '+' then
                    result = result or term[2](bp)
                else
                    result = result and not term[2](bp)
                end
            end
            return result and true or false
        end
    end
    local test = Read(false)
    if tokens[at] then
        return nil
    end
    return test
end

local function TechOf(bp, group)
    if group == 'ACU' or group == 'SCU' then
        return 0
    end
    local _, _, n = string.find(bp.Tech or '', 'T(%d)')
    return tonumber(n) or 0
end

--- The choices for `factions` ({ { name = 'UEF', units = { LAND = { [key] = blueprint } } } }, in the order shown) with FAF's
--- `presetsData`. `initial` is the list of keys that are on. Returns the model:
---   units     { key, id (what is banned), bp, faction (its place in `factions`), group, tech, upgrade, commander }
---   presets   by key: { key, name, tooltip, icon, ban (places in `units`) }
---   By(i)     the presets that are on and ban unit i, in no order; One(i) whether it is banned by itself
---   Banned(i) nil, or 1 by a preset, 2 by itself
---   Covered(key)  every unit of the preset is banned
---   the changes: TogglePreset, ToggleUnit(i, also), ToggleSet, ToggleUnits(list), Allow(key), Clear
---   Result()  the keys that are on, as the lobby's option holds them
function Model(factions, presetsData, initial)
    local model = { units = {}, presets = {}, factions = factions, on = {}, single = {} }
    local units, presets, on, single = model.units, model.presets, model.on, model.single
    local byId = {} -- upgrades share their name between factions and commanders

    for f, faction in factions do
        for _, def in Groups do
            local group = def[1]
            for key, bp in faction.units[group] or {} do
                local upgrade = bp.Type == 'UPGRADE'
                table.insert(units, {
                    key = key, id = bp.ID, bp = bp, faction = f, group = group, tech = TechOf(bp, group), upgrade = upgrade,
                    commander = group == 'ACU' and not upgrade,
                })
            end
        end
    end
    local place = {}
    for i, def in Groups do
        place[def[1]] = i
    end
    -- matching units of the factions stand at the same height: by tech level, then by the id after its faction's letter
    table.sort(units, function(a, b)
        if a.group ~= b.group then return place[a.group] < place[b.group] end
        if a.commander ~= b.commander then return a.commander end
        if a.upgrade ~= b.upgrade then return b.upgrade end
        local ta, tb = a.tech == 0 and 9 or a.tech, b.tech == 0 and 9 or b.tech
        if ta ~= tb then return ta < tb end
        local ia, ib = a.upgrade and a.id or string.sub(a.id, 3), b.upgrade and b.id or string.sub(b.id, 3)
        if ia ~= ib then return ia < ib end
        return a.key < b.key
    end)
    for i, unit in units do
        byId[unit.id] = byId[unit.id] or {}
        table.insert(byId[unit.id], i)
    end

    for key, data in presetsData do
        if data.name then
            local test = data.categories and Compile(data.categories)
            if data.categories and not test then
                WARN('RESTRICTIONS: the preset ' .. key .. ' has an expression that can\'t be read: ' .. data.categories)
            end
            local names = {}
            for _, name in data.enhancements or {} do
                names[name] = true
            end
            local preset = { key = key, name = data.name, tooltip = data.tooltip, icon = data.Icon, data = data, ban = {}, bans = {} }
            for i, unit in units do
                if unit.upgrade and names[unit.id] or not unit.upgrade and test and test(unit.bp) then
                    table.insert(preset.ban, i)
                    preset.bans[i] = true
                end
            end
            if preset.ban[1] then
                presets[key] = preset
            end
        end
    end
    for _, key in initial or {} do
        if presets[key] then
            on[key] = true
        elseif byId[key] then
            single[key] = true
        end
    end

    local count = {} -- by unit: how many of the presets that are on ban it
    local function Recount()
        count = {}
        for key in on do
            for _, i in presets[key].ban do
                count[i] = (count[i] or 0) + 1
            end
        end
    end
    Recount()

    function model.One(i) return single[units[i].id] or false end
    function model.Banned(i)
        return single[units[i].id] and 2 or count[i] and 1 or nil
    end
    function model.By(i)
        local list = {}
        for key in on do
            if presets[key].bans[i] then
                table.insert(list, key)
            end
        end
        table.sort(list)
        return list
    end
    function model.Covered(key)
        for _, i in presets[key].ban do
            if not model.Banned(i) then return false end
        end
        return true
    end
    function model.IsSet(set)
        local any = false
        for _, key in set do
            if presets[key] then
                if not on[key] then return false end
                any = true
            end
        end
        return any
    end

    function model.TogglePreset(key)
        if presets[key] then
            on[key] = not on[key] and true or nil
            Recount()
        end
    end
    function model.ToggleSet(set)
        local to = not model.IsSet(set) and true or nil
        for _, key in set do
            if presets[key] then on[key] = to end
        end
        Recount()
    end
    -- Allows unit i: the presets that ban it become the single units they ban, without this one.
    local function Free(i)
        local id = units[i].id
        for _, key in model.By(i) do
            on[key] = nil
            for _, j in presets[key].ban do
                single[units[j].id] = true
            end
        end
        single[id] = nil
        Recount()
        -- what is banned twice is named once
        for j, unit in units do
            if count[j] and single[unit.id] then
                local all = true
                for _, k in byId[unit.id] do all = all and count[k] end
                if all then single[unit.id] = nil end
            end
        end
    end
    --- Bans the units of `list`, or allows them when all are banned already.
    function model.ToggleUnits(list)
        local all = list[1] ~= nil
        for _, i in list do
            all = all and model.Banned(i) and true or false
        end
        for _, i in list do
            if all then
                if model.Banned(i) then Free(i) end
            elseif not model.Banned(i) then
                single[units[i].id] = true
            end
        end
    end
    --- Unit i changes its state; `also` are others that follow it.
    function model.ToggleUnit(i, also)
        local ban = not model.Banned(i)
        local list = { i }
        for _, j in also or {} do
            table.insert(list, j)
        end
        for _, j in list do
            if ban then
                if not model.Banned(j) then single[units[j].id] = true end
            elseif model.Banned(j) then
                Free(j)
            end
        end
    end
    --- Takes a key of Chosen() off.
    function model.Allow(key)
        on[key] = nil
        single[key] = nil
        Recount()
    end
    function model.Clear()
        for key in on do on[key] = nil end
        for key in single do single[key] = nil end
        Recount()
    end

    --- What is on, for the list below the units: { { key, preset or false, unit's place or false } }, presets first.
    function model.Chosen()
        local list, ones = {}, {}
        for key in on do
            table.insert(list, { key, presets[key], false })
        end
        table.sort(list, function(a, b) return a[1] < b[1] end)
        for id in single do
            table.insert(ones, { id, false, byId[id][1] })
        end
        table.sort(ones, function(a, b) return a[3] < b[3] end)
        for _, one in ones do
            table.insert(list, one)
        end
        return list
    end
    function model.Result()
        local keys = {}
        for _, one in model.Chosen() do
            table.insert(keys, one[1])
        end
        return keys
    end

    --- The same unit of the other factions: the id after its faction's letter is the same.
    function model.Matches(i)
        local unit, list = units[i], {}
        if unit.upgrade or unit.commander or unit.tech == 4 then
            return list
        end
        local tail = string.sub(unit.id, 3)
        for j, other in units do
            if j ~= i and not other.upgrade and other.faction ~= unit.faction and string.sub(other.id, 3) == tail then
                table.insert(list, j)
            end
        end
        return list
    end

    --- What the choice breaks or makes one-sided, worked out from the banned units: a list of English texts (each with
    --- the faction's place it is about, or nil).
    function model.Notes()
        local function All(key) return presets[key] and model.Covered(key) or false end
        local function Any(key) return presets[key] and not model.Covered(key) or false end
        local notes = {}
        local function Say(text, faction) table.insert(notes, { text, faction }) end
        if Any('NUKET3ML') and All('NUKET3DEF') then
            Say(Mark('Nukes are allowed, but the defence against them is banned.'))
        end
        if Any('TMLBASE') and All('TMLDEF') then
            Say(Mark('Tactical missiles are allowed, but the defence against them is banned.'))
        end
        if All('ENGINEERS') then
            Say(Mark('Engineers are banned: only commanders can build.'))
        end
        if All('MASSINCOME') then
            Say(Mark('Mass extractors are banned: income comes from reclaim and the commander.'))
        end
        if All('ANTIAIR_BASE') and All('ANTIAIR_LAND') and Any('AIR') then
            Say(Mark('Aircraft are allowed, but ground anti-air is banned.'))
        end
        if All('NAVAL') then
            Say(Mark('No ships: check that the map can be crossed by land or air.'))
        end
        for i, unit in units do
            if unit.commander and model.Banned(i) then
                Say(Mark('The commander of %s is banned: the game may fail to start.'), unit.faction)
            end
        end
        for f, faction in factions do
            if All(faction.name) then
                Say(Mark('%s is banned: who picks it has only a commander.'), f)
            end
        end
        return notes
    end

    --- The preset groups with the presets there are: { title, keys, per row or nil }.
    function model.PresetSections()
        local named, sections = {}, {}
        for _, faction in factions do
            named[faction.name] = true -- in the faction's heading
        end
        for _, def in PresetGroups do
            for _, key in def[2] do named[key] = true end
        end
        local count2 = table.getn(PresetGroups)
        for g, def in PresetGroups do
            local keys = {}
            if g < count2 then
                for _, key in def[2] do
                    if presets[key] then table.insert(keys, key) end
                end
            else
                for key in presets do
                    if not named[key] then table.insert(keys, key) end
                end
                table.sort(keys)
            end
            if keys[1] then
                table.insert(sections, { def[1], keys, def[3] })
            end
        end
        return sections
    end

    return model
end
