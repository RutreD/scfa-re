-- Hotbuild sets (the updated look's window, hotbuildglass.lua): one key builds a set's units. Selected engineers take the
-- set's rows press by press; a factory builds the row of its own layer and tech. Each set is a key action of the
-- profile, so its key is in FAF's key map and stands in Key Bindings like any other. The key press itself is handled in
-- the hook of FAF's hotbuild.lua (/scfa/lua/keymap/hotbuild.lua), which has the cycle's state.
--
-- A set is { id, name, action (a key action run with each press, or nil), rows = { [row] = { [faction] = cell } } },
-- a row 'e1' .. 'e4' (engineers, by press), 'Land3' .. 'Naval1' or 'Gate3' (factories, by layer and tech), and a cell a
-- blueprint id or a template { name, icon, data, factory }.

local KeyMapper = import('/lua/keymap/keymapper.lua')
local Prefs = import('/lua/user/prefs.lua')

local kPref = 'scfa_hotbuild_sets'
local kAction = 'scfa_hotbuild_'

--- The factions a set has a column for, in the window's order.
Factions = { 'uef', 'cybran', 'aeon', 'seraphim' }
--- The factory layers and the techs each has a row for, top to bottom.
Layers = { { 'Land', { 3, 2, 1 } }, { 'Air', { 3, 2, 1 } }, { 'Naval', { 3, 2, 1 } }, { 'Gate', { 3 } } }
kPresses = 4

--- The profile's sets, as a copy the window can change.
function Sets()
    return table.deepcopy(Prefs.GetFromCurrentProfile(kPref) or {})
end

function ActionOf(set)
    return kAction .. set.id
end

--- What Key Bindings calls the set.
function Title(set)
    return LOC('<LOC scfa_hot_0001>Hotbuild set') .. ': ' .. set.name
end

--- A set nobody filled yet, with an id no other set of `sets` has.
function New(sets)
    local id = 1
    for _, set in sets do
        id = math.max(id, set.id + 1)
    end
    return { id = id, name = LOC('<LOC scfa_hot_0002>New set'), rows = {} }
end

--- The set's key in FAF's spelling ("Ctrl-M"), or nil.
function KeyOf(set)
    for key, action in KeyMapper.GetCurrentKeyMap() do
        if action == ActionOf(set) then
            return key
        end
    end
    return nil
end

--- Puts the profile's keys into the game's input, with the Shift and Alt versions of the build keys, and in a game on
--- the labels of its buttons.
function ApplyKeys()
    if rawget(_G, 'IN_ClearKeyMap') and rawget(_G, 'IN_AddKeyMapTable') then
        IN_ClearKeyMap()
        IN_AddKeyMapTable(KeyMapper.GetKeyMappings())
        IN_AddKeyMapTable(KeyMapper.GenerateHotbuildModifiers())
        if SessionIsActive() and SessionIsReplay() then
            import('/scfa/modules/lua/ui/game/replay_timeline.lua').AddKey()
        end
        if SessionIsActive() then
            import('/lua/keymap/hotkeylabels.lua').init()
        end
    end
end

-- Notes in the profile which key each set has now.
local function NoteKeys()
    local sets = Prefs.GetFromCurrentProfile(kPref)
    if sets then
        for _, set in sets do
            set.key = KeyOf(set)
        end
        Prefs.SetToCurrentProfile(kPref, sets)
    end
end

--- The key bindings changed outside the sets' window (the Key Bindings page): with `replaced`, another preset took the
--- place of them all, and a set the preset doesn't know keeps the key the player gave it. Then the keys are applied.
function KeysChanged(replaced)
    if replaced then
        for _, set in Prefs.GetFromCurrentProfile(kPref) or {} do
            if set.key and not KeyOf(set) then
                KeyMapper.SetUserKeyMapping(set.key, nil, ActionOf(set))
            end
        end
    end
    NoteKeys()
    ApplyKeys()
end

--- Saves `sets` as the profile's, and `keys` ({ [id] = key or nil }) as their keys; an action a key had loses it.
function Save(sets, keys)
    local names = import('/lua/keymap/keydescriptions.lua').keyDescriptions
    local actions = Prefs.GetFromCurrentProfile('UserKeyActions') or {}
    local kept = {}
    for _, set in sets do
        kept[set.id] = true
    end
    for _, old in Prefs.GetFromCurrentProfile(kPref) or {} do
        if not kept[old.id] then
            KeyMapper.ClearUserKeyMapping(KeyOf(old))
            actions[ActionOf(old)] = nil
            names[ActionOf(old)] = nil
        end
    end
    for _, set in sets do
        actions[ActionOf(set)] = {
            action = 'UI_Lua import("/scfa/modules/lua/ui/game/hotbuildsets.lua").Press(' .. set.id .. ')',
            category = 'hotbuildingExtra',
        }
        names[ActionOf(set)] = Title(set)
    end
    Prefs.SetToCurrentProfile('UserKeyActions', actions)
    Prefs.SetToCurrentProfile(kPref, table.deepcopy(sets))
    for _, set in sets do
        local before, now = KeyOf(set), keys[set.id]
        if before ~= now then
            if now then
                KeyMapper.SetUserKeyMapping(now, before, ActionOf(set))
            else
                KeyMapper.ClearUserKeyMapping(before)
            end
        end
    end
    NoteKeys()
    SavePreferences()
    ApplyKeys()
end

--- The name of what `key` does now besides `set`, or nil.
function TakenBy(key, set)
    local details = key and KeyMapper.GetKeyMappingDetails()[key]
    if details and details.id ~= ActionOf(set) then
        return details.name
    end
    return nil
end

local function Lookup(list)
    local set = {}
    for _, id in list do
        set[id] = true
    end
    return set
end

--- A build template's data with its buildings swapped for the ones `buildable` ({ [id] = true }) has, by FAF's rule (the
--- same number under one of the faction's `prefixes`); nil when one of them can't be built.
function Convert(data, prefixes, buildable)
    local out = {}
    for i, entry in data do
        if type(entry) == 'table' then
            local id = entry[1]
            if not id then
                return nil
            end
            if not buildable[id] then
                local other
                for _, prefix in prefixes or {} do
                    local candidate = string.gsub(id, '(%a+)(%d+)', prefix .. '%2')
                    if buildable[candidate] then
                        other = candidate
                        break
                    end
                end
                if not other then
                    return nil
                end
                id = other
            end
            entry = table.deepcopy(entry)
            entry[1] = id
        end
        out[i] = entry
    end
    return out
end

--- What engineers of `faction` build with the set, one entry a press: { icon, unit, data (a template's) }. Only rows
--- with something `list` (blueprint ids) has are counted; a row without a cell for the faction is one press less.
function Presses(set, faction, list)
    local buildable, presses = Lookup(list), {}
    local info
    for _, data in import('/lua/factions.lua').Factions do
        if data.Key == faction then
            info = data.GAZ_UI_Info
        end
    end
    for press = 1, kPresses do
        local cell = (set.rows['e' .. press] or {})[faction]
        if type(cell) == 'table' then
            local data = Convert(cell.data, info and info.BuildingIdPrefixes, buildable)
            if data and data[3] then
                table.insert(presses, { icon = data[3][1], unit = data[3][1], data = data })
            end
        elseif cell and buildable[cell] then
            table.insert(presses, { icon = cell, unit = cell })
        end
    end
    return presses
end

--- What a factory with `buildable` (blueprint ids) builds from `cell`: a list of { id, count }, empty for nothing.
function Units(cell, buildable, count)
    if type(cell) == 'string' then
        return buildable[cell] and { { id = cell, count = count } } or {}
    end
    local units = {}
    for _, entry in cell and cell.data or {} do
        if type(entry) == 'table' and entry.id then
            if not buildable[entry.id] then
                return {}
            end
            table.insert(units, { id = entry.id, count = (entry.count or 1) * count })
        end
    end
    return units
end

local function FactionOf(unit)
    return string.lower(unit:GetBlueprint().General.FactionName or '')
end

--- The set's row for a factory: its layer and tech; nil for one that has neither (a unit that builds others).
function RowOf(unit)
    if not EntityCategoryContains(categories.FACTORY * categories.STRUCTURE, unit) then
        return nil
    end
    if EntityCategoryContains(categories.GATE, unit) then
        return 'Gate3'
    end
    local tech = EntityCategoryContains(categories.TECH3, unit) and 3 or EntityCategoryContains(categories.TECH2, unit) and 2 or 1
    for _, layer in { 'Land', 'Air', 'Naval' } do
        if EntityCategoryContains(categories[string.upper(layer)], unit) then
            return layer .. tech
        end
    end
    return nil
end

--- What each selected factory builds with one press of the set: { units, items }, the factories that build the same
--- together. `buildableOf(units)` returns the blueprint ids they can build.
function Orders(set, selection, count, buildableOf)
    local groups, order = {}, {}
    for _, unit in selection do
        local faction = FactionOf(unit)
        local key = (RowOf(unit) or 'any') .. ' ' .. faction
        if not groups[key] then
            groups[key] = { row = RowOf(unit), faction = faction, units = {} }
            table.insert(order, groups[key])
        end
        table.insert(groups[key].units, unit)
    end
    local orders = {}
    for _, group in order do
        local buildable = Lookup(buildableOf(group.units))
        local rows = { group.row }
        if not group.row then -- a carrier or a fatboy: the first row with something it can build
            for _, layer in Layers do
                for _, tech in layer[2] do
                    table.insert(rows, layer[1] .. tech)
                end
            end
        end
        for _, row in rows do
            local items = Units((set.rows[row] or {})[group.faction], buildable, count)
            if items[1] then
                table.insert(orders, { units = group.units, items = items })
                break
            end
        end
    end
    return orders
end

--- The set's key was pressed.
function Press(id)
    for _, set in Prefs.GetFromCurrentProfile(kPref) or {} do
        if set.id == id then
            local action = set.action and KeyMapper.GetKeyActions()[set.action]
            if action and set.action ~= ActionOf(set) then
                ConExecute(action.action)
            end
            import('/lua/keymap/hotbuild.lua').ScfaPress(set)
            return
        end
    end
end

-- What the window offers and fills ------------------------------------------------------------------------------------

local function Has(id, category)
    for _, own in __blueprints[id].Categories or {} do
        if own == category then
            return true
        end
    end
    return false
end

function TechOf(id)
    for tech = 1, 3 do
        if Has(id, 'TECH' .. tech) then
            return tech
        end
    end
    return 4 -- the experimentals
end

--- A unit's name, "Mass Extractor".
function NameOf(id)
    local bp = __blueprints[id]
    return bp and LOC(bp.Description or bp.General.UnitName or id) or id
end

--- The blueprint ids `faction` can put into `row`, by tech and number.
function Choices(row, faction)
    local c = categories
    local own = c[string.upper(faction)]
    local all
    if string.sub(row, 1, 1) == 'e' then
        all = (c.BUILTBYTIER1ENGINEER + c.BUILTBYTIER2ENGINEER + c.BUILTBYTIER3ENGINEER + c.BUILTBYCOMMANDER) * own
    elseif row == 'Gate3' then
        all = c.BUILTBYQUANTUMGATE * own
    else
        local tech = tonumber(string.sub(row, -1))
        local layer = c[string.upper(string.sub(row, 1, -2))]
        all = c.BUILTBYTIER1FACTORY
        if tech >= 2 then
            all = all + c.BUILTBYTIER2FACTORY
        end
        if tech >= 3 then
            all = all + c.BUILTBYTIER3FACTORY
        end
        all = all * own * c.MOBILE * (layer + c.CONSTRUCTION)
    end
    local list = {}
    for _, id in EntityCategoryGetUnitList(all) do
        if __blueprints[id] then
            table.insert(list, id)
        end
    end
    table.sort(list, function(a, b)
        local ta, tb = TechOf(a), TechOf(b)
        if ta ~= tb then
            return ta < tb
        end
        local na, nb = string.sub(a, -4), string.sub(b, -4)
        if na ~= nb then
            return na < nb
        end
        return a < b
    end)
    return list
end

-- How many of FAF's own build groups with unit `id` ("Shields", "Mass") have `other` as well, 0 to 1: they are used for
-- the same thing.
local function SharedGroups(groups, id, other)
    local with, both = 0, 0
    for _, group in groups do
        if table.find(group, id) then
            with = with + 1
            if table.find(group, other) then
                both = both + 1
            end
        end
    end
    return with > 0 and both / with or 0
end

-- The section of FAF's construction panel that unit `id` is in ("SORTDEFENSE").
local function SectionOf(id)
    for _, category in __blueprints[id].Categories or {} do
        if string.sub(category, 1, 4) == 'SORT' then
            return category
        end
    end
end

--- The building `id` and FAF's of the same use at the other techs, down from its own and on from the highest: of one of
--- FAF's build `groups`, such as "Shields", the first of each tech that is in `buildable` and in the building's section
--- of the construction panel (one key has the land factory and the quantum gateway). The building alone where it is not
--- the first of its tech in any (a wall, an air staging facility), or is an experimental.
function TechsOf(id, buildable, groups)
    local most, own, section = { id }, TechOf(id), SectionOf(id)
    if own == 4 then
        return most
    end
    local can = {}
    for _, other in buildable do
        can[other] = true
    end
    for _, group in groups do
        local first = {}
        for _, other in group do
            if can[other] and SectionOf(other) == section then
                local tech = TechOf(other)
                first[tech] = first[tech] or other
            end
        end
        if first[own] == id then
            local techs = {}
            for down = 0, 2 do
                local other = first[math.mod(own - down + 2, 3) + 1]
                if other then
                    table.insert(techs, other)
                end
            end
            if table.getn(techs) > table.getn(most) then
                most = techs
            end
        end
    end
    return most
end

--- The one of `candidates` with the role of unit `id`: of its tech, with the most categories in common and the fewest of
--- its own; sharing FAF's build groups, and then the same number, count for it. Nil when none shares its tech.
function Role(id, candidates)
    local mine, count = {}, 0
    for _, category in __blueprints[id].Categories or {} do
        mine[category] = true
        count = count + 1
    end
    local tech, number = TechOf(id), string.sub(id, -4)
    local groups = import('/lua/keymap/hotbuild.lua').getUnitKeyGroups()
    local best, bestScore
    for _, other in candidates do
        if TechOf(other) == tech then
            local common, size = 0, 0
            for _, category in __blueprints[other].Categories or {} do
                size = size + 1
                if mine[category] then
                    common = common + 1
                end
            end
            local score = common / math.max(1, count + size - common) + (string.sub(other, -4) == number and 0.1 or 0) +
                0.3 * SharedGroups(groups, id, other)
            if not best or score > bestScore then
                best, bestScore = other, score
            end
        end
    end
    return best
end

--- Fills the empty cells of the set's `row` from its first filled one: each faction's own unit for the same role, or the
--- same template (which builds the faction's own buildings).
function Fill(set, row)
    local cells = set.rows[row] or {}
    local source
    for _, faction in Factions do
        source = source or cells[faction]
    end
    if not source then
        return
    end
    for _, faction in Factions do
        if not cells[faction] then
            if type(source) == 'table' then
                cells[faction] = table.deepcopy(source)
            else
                cells[faction] = Role(source, Choices(row, faction))
            end
        end
    end
    set.rows[row] = cells
end

--- The player's templates that can stand in `row`, as cells: build templates for engineers, queue templates for
--- factories.
function Templates(row)
    local factory = string.sub(row, 1, 1) ~= 'e'
    local source = factory and '/lua/ui/templates_factory.lua' or '/lua/ui/game/build_templates.lua'
    local cells = {}
    for _, template in import(source).GetTemplates() or {} do
        table.insert(cells, { name = template.name or '', icon = template.icon, data = table.deepcopy(template.templateData),
            factory = factory or nil })
    end
    return cells
end
