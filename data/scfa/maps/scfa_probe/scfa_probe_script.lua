--------------------------------------------------------------------------------
-- scfa_probe_script.lua: the sim-speed probe of issue #779 (tools/simspeed/README.md).
-- Added in our engine implementation. A probe replay (src/headless/SimProbeReplay.h)
-- holds no commands; this script orders everything, so every PC plays the same beats.
--
-- The probe adds units in steps and holds each step for a while. Per step it logs
--   PROBE STEP <j> units=<n> begin=<tick>        first measured tick
--   PROBE GC <j> tick=<tick>                     a forced Lua collection
--   PROBE END <j> tick=<tick>                    last measured tick
-- and at the end PROBE DONE tick=<tick>. Step 0 is the baseline with no probe units.
--
-- Settings, from ScenarioInfo.Options (the replay header), else the defaults:
--   ProbeSteps    unit counts of the load steps, comma separated   (500,1500,3000,5000,8000)
--   ProbeSettle   ticks between spawning and measuring             (30)
--   ProbeMeasure  measured ticks per step                          (80)
--   ProbeForced   forced collections per step                      (2)
--   ProbeMix      percent moving, firing, idle buildings; moving units
--                 fill whatever the other two leave              (60,15,25)
--   ProbeChunk    units created per tick while spawning            (500)
-- This Lua's numbers are single-precision floats: every count stays below 2^24.
--------------------------------------------------------------------------------

local ScenarioUtils = import('/lua/sim/ScenarioUtilities.lua')

local function Setting(name, default)
    local value = ScenarioInfo.Options and ScenarioInfo.Options[name]
    if value == nil then
        return default
    end
    if type(default) == 'number' then
        return tonumber(value) or default
    end
    return tostring(value)
end

local function Numbers(text)
    local out = {}
    for item in string.gfind(text, '[^,]+') do
        local n = tonumber(item)
        if n then
            table.insert(out, n)
        end
    end
    return out
end

local Steps = Numbers(Setting('ProbeSteps', '500,1500,3000,5000,8000'))
local Settle = Setting('ProbeSettle', 30)
local Measure = Setting('ProbeMeasure', 80)
local Forced = Setting('ProbeForced', 2)
local Mix = Numbers(Setting('ProbeMix', '60,15,25'))
local Chunk = Setting('ProbeChunk', 500)

local EdgeMargin = 24
local WaterTolerance = 0.05

local Moving = { 'uel0201', 'url0107', 'ual0201', 'xsl0201', 'uel0101', 'url0101', 'ual0101', 'xsl0101' }
local Firing = { 'uel0201', 'url0107', 'ual0201', 'xsl0201' }
local Buildings = { 'ueb1101', 'urb1101', 'uab1101', 'xsb1101' }

local Armies = {}

local function Log(fmt, ...)
    LOG('PROBE ' .. string.format(fmt, unpack(arg)))
end

local function Usable(x, z)
    local h = GetTerrainHeight(x, z)
    if GetSurfaceHeight(x, z) > h + WaterTolerance then
        return nil
    end
    return h
end

--- Up to count land positions on a grid over the rectangle, spacing apart, starting at offset.
local function Grid(count, x0, z0, x1, z1, spacing, offset)
    local out = {}
    local z = z0 + offset
    while z < z1 and table.getn(out) < count do
        local x = x0 + offset
        while x < x1 and table.getn(out) < count do
            local h = Usable(x, z)
            if h then
                table.insert(out, { x, h, z })
            end
            x = x + spacing
        end
        z = z + spacing
    end
    return out
end

--- count positions spread over the whole map, shifted each step so new units don't stack on the old ones.
local function Spread(count, step)
    local sizeX, sizeZ = GetMapSize()
    local area = (sizeX - 2 * EdgeMargin) * (sizeZ - 2 * EdgeMargin)
    local spacing = math.max(4, math.floor(math.sqrt(area * 0.6 / math.max(count, 1))))
    local out = {}
    local pass = 0
    while table.getn(out) < count and pass < 6 do
        local offset = math.mod(step * 7 + pass * 3, spacing)
        local more = Grid(count - table.getn(out), EdgeMargin, EdgeMargin, sizeX - EdgeMargin, sizeZ - EdgeMargin,
            spacing, offset)
        for _, p in more do
            table.insert(out, p)
        end
        pass = pass + 1
    end
    return out
end

--- Every probe unit is invulnerable, so the unit count holds through a step.
local function Spawn(armyIndex, ids, p, i)
    local ok, unit = pcall(CreateUnitHPR, ids[math.mod(i - 1, table.getn(ids)) + 1], Armies[armyIndex], p[1], p[2],
        p[3], 0, 0, 0)
    if ok and unit then
        unit:SetCanTakeDamage(false)
        return unit
    end
    return nil
end

local Spawned = 0
local function Tick()
    Spawned = Spawned + 1
    if math.mod(Spawned, Chunk) == 0 then
        WaitTicks(1)
    end
end

local function RandomPoint(cx, cz, radius)
    local sizeX, sizeZ = GetMapSize()
    for _ = 1, 8 do
        local x = math.max(EdgeMargin, math.min(sizeX - EdgeMargin, cx + (Random() * 2 - 1) * radius))
        local z = math.max(EdgeMargin, math.min(sizeZ - EdgeMargin, cz + (Random() * 2 - 1) * radius))
        local h = Usable(x, z)
        if h then
            return { x, h, z }
        end
    end
    return nil
end

local Movers = {}

local function Order(u)
    local p = u:GetPosition()
    local goal = RandomPoint(p[1], p[3], 40)
    if goal then
        IssueToUnitClearCommands(u)
        IssueMove({ u }, goal)
    end
end

--- Every moving unit that stopped gets a new goal within 40 of where it is. A tenth of them is checked every 5 ticks,
--- so each is checked every 50 ticks and the orders don't come in waves.
local function Wander()
    local turn = 0
    while true do
        for i, u in Movers do
            if math.mod(i + turn, 10) == 0 and not u:IsDead() and not u:IsUnitState('Moving') then
                Order(u)
            end
        end
        turn = turn + 1
        WaitTicks(5)
    end
end

--- Two blocks facing each other 14 apart within direct-fire range, one per army, both unable to take damage.
local function FiringBlocks(count, step)
    local sizeX, sizeZ = GetMapSize()
    local half = math.floor(count / 2)
    local side = math.ceil(math.sqrt(half)) * 3
    local cx = EdgeMargin + side + math.mod(step * 211, math.max(1, sizeX - 2 * EdgeMargin - 2 * side - 14))
    local cz = EdgeMargin + side + math.mod(step * 337, math.max(1, sizeZ - 2 * EdgeMargin - 2 * side))
    local made = 0
    for army = 1, 2 do
        local x0 = (army == 1) and (cx - 7 - side) or (cx + 7)
        local points = Grid(army == 1 and half or count - half, x0, cz - side / 2, x0 + side, cz + side / 2 + 3, 3, 1)
        for i, p in points do
            if Spawn(army, Firing, p, i) then
                made = made + 1
            end
            Tick()
        end
    end
    return made
end

local function Count()
    local alive = 0
    for _, brain in ArmyBrains do
        alive = alive + brain:GetCurrentUnits(categories.ALLUNITS)
    end
    return alive
end

local function MeasureStep(j)
    Log('STEP %d units=%d begin=%d', j, Count(), GetGameTick() + 1)
    local forcedAt = {}
    for k = 1, Forced do
        forcedAt[math.floor(Measure * k / (Forced + 1))] = true
    end
    for t = 1, Measure do
        WaitTicks(1)
        if forcedAt[t] then
            Log('GC %d tick=%d', j, GetGameTick())
            collectgarbage()
        end
    end
    Log('END %d tick=%d', j, GetGameTick())
end

function OnPopulate(scenario)
    ScenarioUtils.InitializeArmies()
end

function OnStart(self)
    ForkThread(function()
        for _, name in ListArmies() do
            if name == 'ARMY_1' or name == 'ARMY_2' then
                table.insert(Armies, name)
            end
        end
        for _, name in Armies do
            local index = GetArmyBrain(name):GetArmyIndex()
            SetIgnoreArmyUnitCap(index, true)
            SetArmyUnitCap(index, 1000000)
        end
        if table.getn(Armies) >= 2 then
            SetAlliance(Armies[1], Armies[2], 'Enemy')
        end
        WaitTicks(5)
        MeasureStep(0)
        ForkThread(Wander)
        local placed = Count()
        for j, target in Steps do
            local add = math.max(0, target - placed)
            local firing = math.floor(add * (Mix[2] or 15) / 100)
            local idle = math.floor(add * (Mix[3] or 25) / 100)
            -- moving units and buildings belong to the first army; only the firing blocks face the second
            local made = FiringBlocks(firing, j)
            for i, p in Spread(idle, j + 50) do
                if Spawn(1, Buildings, p, i) then
                    made = made + 1
                end
                Tick()
            end
            -- moving units last: they also make up what water cost the blocks and the buildings
            local round = 0
            while made < add and round < 4 do
                for i, p in Spread(add - made, j + round * 13) do
                    local u = Spawn(1, Moving, p, i)
                    if u then
                        table.insert(Movers, u)
                        Order(u)
                        made = made + 1
                    end
                    Tick()
                end
                round = round + 1
            end
            Log('SPAWN %d firing=%d idle=%d moving=%d', j, firing, idle, table.getn(Movers))
            placed = Count()
            WaitTicks(Settle)
            MeasureStep(j)
        end
        Log('DONE tick=%d', GetGameTick())
    end)
end
