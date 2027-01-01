-- The benchmark's battles, in the sim (game option ScfaBenchmark): the UI asks for one of the two scenes
-- (/scfa/modules/lua/ui/game/benchmark.lua, the sim callback ScfaBenchmark {scene=}), and two sides of the same units
-- are set against each other in the middle of the map. The units take no damage and patrol through each other for as
-- long as the scene stands, so each run draws the same number of them, moving, shooting and hit. What was made and
-- where goes back to the UI (Sync.ScfaBenchmarkScene).

local kApart = 30  -- from the scene's middle to each side's first row
local kRow = 10    -- units abreast in a row
local kSpace = 4   -- between two of them

-- Each side's units: { blueprint, how many }, in rows from the front to the back.
kScenes = {
    -- a usual fight: 50 a side of tech 1 and 2
    {
        { { 'uel0201', 14 }, { 'uel0202', 14 }, { 'uel0103', 8 }, { 'uel0111', 6 }, { 'uea0203', 8 } },
        { { 'url0107', 14 }, { 'url0202', 14 }, { 'url0103', 8 }, { 'url0111', 6 }, { 'ura0203', 8 } },
    },
    -- a late one: 120 a side of tech 3, two experimentals among them
    {
        { { 'uel0401', 1 }, { 'ual0401', 1 }, { 'uel0303', 30 }, { 'xel0305', 18 }, { 'uel0202', 20 },
            { 'uel0304', 10 }, { 'uea0203', 20 }, { 'uea0303', 20 } },
        { { 'url0402', 1 }, { 'xsl0401', 1 }, { 'url0303', 30 }, { 'xrl0305', 18 }, { 'url0202', 20 },
            { 'url0304', 10 }, { 'ura0203', 20 }, { 'ura0303', 20 } },
    },
}

--- How many units scene `index` has.
function Size(index)
    local count = 0
    for _, side in kScenes[index] do
        for _, entry in side do
            count = count + entry[2]
        end
    end
    return count
end

--- Dry ground at x, z or as near to it as there is within 60.
local function LandNear(x, z)
    for radius = 0, 60, 6 do
        for step = 0, 7 do
            local angle = step * math.pi / 4
            local px, pz = x + radius * math.cos(angle), z + radius * math.sin(angle)
            if GetSurfaceHeight(px, pz) <= GetTerrainHeight(px, pz) + 0.01 then
                return px, pz
            end
            if radius == 0 then
                break
            end
        end
    end
    return x, z
end

local standing = {} -- the units of the scene there is

local function Clear()
    for _, unit in standing do
        if not unit:BeenDestroyed() then
            unit:Destroy()
        end
    end
    standing = {}
end

--- One side's units in rows, the first `kApart` from the middle on side `sign` (-1 or 1), facing the other.
local function Side(army, entries, cx, cz, sign)
    local units = {}
    local place = 0
    for _, entry in entries do
        for _ = 1, entry[2] do
            local x = cx + sign * (kApart + math.floor(place / kRow) * kSpace)
            local z = cz + (math.mod(place, kRow) - (kRow - 1) / 2) * kSpace
            place = place + 1
            x, z = LandNear(x, z)
            local unit = CreateUnitHPR(entry[1], army, x, GetTerrainHeight(x, z), z, 0, -sign * math.pi / 2, 0)
            if unit then
                unit:SetCanTakeDamage(false)
                unit:SetCanBeKilled(false)
                table.insert(units, unit)
                table.insert(standing, unit)
            end
        end
    end
    return units
end

--- Whether a player takes part: a host could set the benchmark's option for a real game.
local function HasPlayer()
    for _, army in ScenarioInfo.ArmySetup or {} do
        if army.Human then
            return true
        end
    end
    return false
end

--- Scene `index` in place of the one there is, or with 0 none.
function Show(index)
    if HasPlayer() then
        return
    end
    Clear()
    local scene = kScenes[index]
    if not scene then
        return
    end
    local size = ScenarioInfo.size or { 1024, 1024 }
    local cx, cz = LandNear(size[1] / 2, size[2] / 2)
    SetAlliance('ARMY_1', 'ARMY_2', 'Enemy')
    for i, sign in { -1, 1 } do
        local units = Side('ARMY_' .. i, scene[i], cx, cz, sign)
        -- through the other side and back, shooting on the way
        for _, to in { -sign, sign } do
            local x, z = LandNear(cx + to * kApart, cz)
            IssuePatrol(units, { x, GetTerrainHeight(x, z), z })
        end
    end
    local made = table.getn(standing)
    LOG(string.format('BENCHMARK: scene %d stands at %.0f, %.0f: %d of %d units', index, cx, cz, made, Size(index)))
    Sync.ScfaBenchmarkScene = { scene = index, units = made, x = cx, y = GetSurfaceHeight(cx, cz), z = cz }
end
