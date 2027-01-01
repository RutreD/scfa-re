-- Feature on/off capture scene. Not part of the engine: copy as <exe folder>/scfa/lua/test/dynlights_test.lua with a header that
-- defines AB_SCENE ('scan' | 'static' | 'nuke') and AB_TX, AB_TZ (the nuke target / water position for 'scan' output).
--   scan   : logs the start position and the nearest water ("FEATAB: water at x z")
--   static : the census structures of four factions plus idle units, nothing moves (so unpaused frames of different settings are comparable)
--   nuke   : the static scene is skipped; a strategic missile is launched at t = 10 s at (AB_TX, AB_TZ)

local function Say(text)
    LOG(string.format('FEATAB: [%.1f s] %s', GetGameTimeSeconds(), text))
end

local function WaitUntil(seconds)
    while GetGameTimeSeconds() < seconds do
        WaitTicks(5)
    end
end

local FACTIONS = { 'ue', 'ua', 'ur', 'xs' }
local STRUCTURES = { '0101', '0102', '1101', '1102', '1103', '1104', '1201', '1301', '3101', '3201', '2101', '2104', '2301', '2302', '2305' }

ForkThread(function()
    local brainA, brainB = ArmyBrains[1], ArmyBrains[2]
    local x0, z0 = brainA:GetArmyStartPos()
    SetAlliance(1, 2, 'Enemy')
    SetAlliance(2, 1, 'Enemy')
    Say(string.format('start position (%.1f, %.1f)', x0, z0))
    -- The commanders are moved far away and out of view: an ACU at the start position fires at the test units and glows, and its lights and
    -- effects skewed every capture (they are only collected while on screen).
    -- Scene 'acu' keeps them: the underwater commander at a sea start is what it looks at.
    for _, brain in (AB_SCENE == 'acu' and {} or { brainA, brainB }) do
        for _, u in brain:GetListOfUnits(categories.COMMAND, false) do
            local fx, fz = 470, 40
            Warp(u, Vector(fx, GetTerrainHeight(fx, fz), fz))
        end
    end

    if AB_SCENE == 'scan' then
        for r = 10, 250, 4 do
            for i = 0, 23 do
                local a = i * math.pi / 12
                local x, z = x0 + r * math.cos(a), z0 + r * math.sin(a)
                if GetSurfaceHeight(x, z) > GetTerrainHeight(x, z) + 1.5 then
                    Say(string.format('water at %.1f %.1f (ground %.2f, surface %.2f, radius %d)', x, z, GetTerrainHeight(x, z), GetSurfaceHeight(x, z), r))
                    return
                end
            end
        end
        Say('no water found')
        return
    end

    if AB_SCENE == 'deepscan' then
        -- the deepest water within AB_SPAN (150) units of the start position, and the water closest to 6 deep
        local bx, bz, bd = 0, 0, 0
        local sx, sz, sd = 0, 0, 0
        for r = 0, rawget(_G, 'AB_SPAN') or 150, 5 do
            for i = 0, 35 do
                local ang = i * math.pi / 18
                local x, z = x0 + r * math.cos(ang), z0 + r * math.sin(ang)
                local d = GetSurfaceHeight(x, z) - GetTerrainHeight(x, z)
                if d > bd then bx, bz, bd = x, z, d end
                if math.abs(d - 6) < math.abs(sd - 6) then sx, sz, sd = x, z, d end
            end
        end
        Say(string.format('water 6 deep at %.1f %.1f depth %.2f surface %.2f', sx, sz, sd, GetSurfaceHeight(sx, sz)))
        Say(string.format('deepest water at %.1f %.1f depth %.2f surface %.2f', bx, bz, bd, GetSurfaceHeight(bx, bz)))
        return
    end
    if AB_SCENE == 'waterlight' then
        -- a lit lake: hover tanks on the water at (AB_TX, AB_TZ) carry long-lived light particles of three sizes
        WaitUntil(4)
        local sizes = rawget(_G, 'AB_SIZES') or { 6, 14, 30 }
        local anchors = {}
        for i = 1, table.getn(sizes) do
            local ux, uz = AB_TX - 24 + (i - 1) * 24, AB_TZ
            local u = CreateUnitHPR('uel0203', brainA.Name, ux, GetSurfaceHeight(ux, uz), uz, 0, 0, 0)
            table.insert(anchors, u)
            Say(string.format('waterlight unit %d at %.1f %.1f: %s', i, ux, uz, tostring(u ~= nil)))
        end
        for round = 1, 20 do
            for i = 1, table.getn(sizes) do
                if anchors[i] and not anchors[i].Dead then
                    CreateLightParticle(anchors[i], -1, brainA:GetArmyIndex(), sizes[i], 150, 'glow_03', 'ramp_flare_02')
                end
            end
            WaitSeconds(14)
        end
        return
    end

    if AB_SCENE == 'wake' then
        -- hover tanks patrolling a lake: their wakes should show in the water
        WaitUntil(4)
        local tanks = {}
        for i = 1, 4 do
            local ux, uz = AB_TX - 12 + i * 5, AB_TZ
            local u = CreateUnitHPR('uel0203', brainA.Name, ux, GetSurfaceHeight(ux, uz), uz, 0, 0, 0)
            if u then
                u:SetCanTakeDamage(false)
                table.insert(tanks, u)
            end
        end
        Say(string.format('wake scene: %d tanks', table.getn(tanks)))
        for round = 1, 30 do
            for i, u in ipairs(tanks) do
                if u and not u.Dead then
                    IssueClearCommands({ u })
                    local side = math.mod(round + i, 2) == 0 and 1 or -1
                    IssueMove({ u }, { AB_TX + side * 10, GetSurfaceHeight(AB_TX + side * 10, AB_TZ + (i - 2.5) * 3), AB_TZ + (i - 2.5) * 3 })
                end
            end
            WaitSeconds(6)
        end
        return
    end
    if AB_SCENE == 'ships' then
        -- ships sailing a bay: a destroyer, a cruiser, a frigate and the amphibious experimental, back and forth along x
        WaitUntil(4)
        local ids = { 'ues0201', 'ues0202', 'ues0103', 'uel0401' }
        local ships = {}
        for i, id in ipairs(ids) do
            local ux, uz = AB_TX - 60, AB_TZ + (i - 2.5) * 25
            local u = CreateUnitHPR(id, brainA.Name, ux, GetSurfaceHeight(ux, uz), uz, 0, 0, 0)
            if u then
                u:SetCanTakeDamage(false)
                table.insert(ships, { u, uz })
            end
            Say(string.format('ship %s at %.1f %.1f: %s (surface %.2f, ground %.2f)', id, ux, uz, tostring(u ~= nil), GetSurfaceHeight(ux, uz), GetTerrainHeight(ux, uz)))
        end
        for round = 1, 40 do
            for _, entry in ipairs(ships) do
                local u, uz = entry[1], entry[2]
                if u and not u.Dead then
                    IssueClearCommands({ u })
                    local x = AB_TX + (math.mod(round, 2) == 0 and -35 or 65)
                    IssueMove({ u }, { x, GetSurfaceHeight(x, uz), uz })
                end
            end
            WaitSeconds(12)
        end
        return
    end
    if AB_SCENE == 'fleet' then
        -- ships of all four factions sailing the bay, one lane each (a wake, foam and a bow wave should follow every one of them)
        WaitUntil(4)
        local ids = rawget(_G, 'AB_FLEET') or { 'uas0103', 'uas0201', 'uas0202', 'uas0302', 'urs0103', 'urs0201', 'urs0202', 'urs0302', 'xss0103', 'xss0201', 'xss0202', 'xss0302', 'ues0103', 'ues0201', 'ues0202', 'ues0302', 'uas0401' }
        local ships = {}
        -- a lane is a line along x (from AB_TX - 60 to AB_TX + 90) whose water is deep all the way; lanes 14 units apart, searched from AB_TZ outwards
        local function DeepLane(z)
            for x = AB_TX - 60, AB_TX + 90, 15 do
                if GetSurfaceHeight(x, z) - GetTerrainHeight(x, z) < 4 then return false end
            end
            return true
        end
        local lanes = {}
        for off = 0, 400, 14 do
            if table.getn(lanes) < table.getn(ids) and DeepLane(AB_TZ + off) then table.insert(lanes, AB_TZ + off) end
            if off > 0 and table.getn(lanes) < table.getn(ids) and DeepLane(AB_TZ - off) then table.insert(lanes, AB_TZ - off) end
        end
        Say(string.format('fleet: %d lanes for %d ships', table.getn(lanes), table.getn(ids)))
        for i, id in ipairs(ids) do
            local uz = lanes[i] or AB_TZ
            local ux = AB_TX - 60
            local u = CreateUnitHPR(id, brainA.Name, ux, GetSurfaceHeight(ux, uz), uz, 0, 0, 0)
            if u then
                u:SetCanTakeDamage(false)
                table.insert(ships, { u, uz })
            end
            Say(string.format('fleet %s lane %d: %s (depth %.1f)', id, i, tostring(u ~= nil), GetSurfaceHeight(ux, uz) - GetTerrainHeight(ux, uz)))
        end
        for round = 1, 40 do
            for _, entry in ipairs(ships) do
                local u, uz = entry[1], entry[2]
                if u and not u.Dead then
                    IssueClearCommands({ u })
                    local x = AB_TX + (math.mod(round, 2) == 0 and -50 or 90)
                    IssueMove({ u }, { x, GetSurfaceHeight(x, uz), uz })
                end
            end
            WaitSeconds(14)
        end
        return
    end
    if AB_SCENE == 'ship1' then
        -- one destroyer sails a straight line through (AB_TX, AB_TZ) along x, back and forth: the camera looks at the middle of the line
        WaitUntil(4)
        for dx = -90, 90, 15 do
            local x = AB_TX + dx
            Say(string.format('depth at dx %d: %.1f', dx, GetSurfaceHeight(x, AB_TZ) - GetTerrainHeight(x, AB_TZ)))
        end
        local id = rawget(_G, 'AB_SHIP') or 'ues0201'
        local span = rawget(_G, 'AB_SPAN') or 0
        local x0, x1 = AB_TX - 35, AB_TX + 65
        if span > 0 then x0, x1 = AB_TX - span, AB_TX + span end
        local u = CreateUnitHPR(id, brainA.Name, x0, GetSurfaceHeight(x0, AB_TZ), AB_TZ, 0, 0, 0)
        if u then u:SetCanTakeDamage(false) end
        for round = 1, 60 do
            if u and not u.Dead then
                IssueClearCommands({ u })
                local x = (math.mod(round, 2) == 0) and x0 or x1
                IssueMove({ u }, { x, GetSurfaceHeight(x, AB_TZ), AB_TZ })
            end
            WaitSeconds(16)
        end
        return
    end
    if AB_SCENE == 'shipsq' then
        -- one unit after the other sails the bay (the markers say which): a hover tank, a frigate, a destroyer, a cruiser, a battleship, the amphibious experimental
        WaitUntil(4)
        local ids = { 'uel0203', 'ues0103', 'ues0201', 'ues0202', 'ues0302', 'uel0401' }
        for _, id in ipairs(ids) do
            local u = CreateUnitHPR(id, brainA.Name, AB_TX - 35, GetSurfaceHeight(AB_TX - 35, AB_TZ), AB_TZ, 0, 0, 0)
            Say(string.format('SHIPSQ start %s: %s', id, tostring(u ~= nil)))
            if u then
                u:SetCanTakeDamage(false)
                IssueMove({ u }, { AB_TX + 65, GetSurfaceHeight(AB_TX + 65, AB_TZ), AB_TZ })
            end
            WaitSeconds(24)
            Say(string.format('SHIPSQ end %s', id))
            if u and not u.Dead then u:Destroy() end
            WaitSeconds(9)
        end
        return
    end
    if AB_SCENE == 'splash' then
        -- shells of growing damage land in the bay (the markers say which), then ships of growing size sink
        WaitUntil(4)
        local host = CreateUnitHPR('ues0201', brainA.Name, AB_TX + 35, GetSurfaceHeight(AB_TX + 35, AB_TZ), AB_TZ, 0, 0, 0)
        if host then host:SetCanTakeDamage(false) end
        for _, damage in ipairs({ 20, 100, 500, 3000, 20000 }) do
            Say(string.format('SPLASH start damage %d', damage))
            for i = 1, 3 do
                if host and not host.Dead then
                    local proj = host:CreateProjectile('/projectiles/TDFGauss01/TDFGauss01_proj.bp', -40 + i * 12, 6, 0, 0, -1, 0)
                    if proj then
                        proj:PassDamageData({ DamageAmount = damage, DamageRadius = 0, DamageType = 'Normal', DamageFriendly = false, DamageSelf = false })
                    end
                end
                WaitSeconds(1)
            end
            WaitSeconds(7)
        end
        for _, id in ipairs({ 'uel0203', 'ues0103', 'ues0201', 'ues0302' }) do
            local ux, uz = AB_TX - 15, AB_TZ
            Say(string.format('SPLASH death place depth %.1f', GetSurfaceHeight(ux, uz) - GetTerrainHeight(ux, uz)))
            local u = CreateUnitHPR(id, brainA.Name, ux, GetSurfaceHeight(ux, uz), uz, 0, 0, 0)
            Say(string.format('SPLASH death %s: %s', id, tostring(u ~= nil)))
            WaitSeconds(3)
            if u and not u.Dead then u:Kill() end
            WaitSeconds(10)
        end
        return
    end
    if AB_SCENE == 'wrecks' or AB_SCENE == 'wrecksfog' then
        -- tanks, a heavy bot and a factory of each kind blown up together; their wrecks cool down in view
        -- (wrecksfog: the enemy's, where the player's army has never looked, so nothing may show)
        local owner = AB_SCENE == 'wrecksfog' and brainB or brainA
        WaitUntil(4)
        local victims = {}
        for i, id in ipairs({ 'uel0201', 'url0202', 'ual0202', 'uel0303', 'url0303', 'ueb1103', 'uab2101', 'ueb0101' }) do
            local ux, uz = AB_TX + (math.mod(i - 1, 4) - 1.5) * 5, AB_TZ + (i > 4 and 6 or -3) + (i == 8 and 4 or 0)
            table.insert(victims, CreateUnitHPR(id, owner.Name, ux, GetSurfaceHeight(ux, uz), uz, 0, i, 0))
        end
        WaitUntil(16)
        Say('WRECKS now')
        for _, u in victims do
            if u and not u.Dead then u:Kill() end
        end
        return
    end
    if AB_SCENE == 'shelling' or AB_SCENE == 'hurt' or AB_SCENE == 'shellfog' then
        -- artillery and missile launchers shell the ground, tanks fire at each other across it, some of them die
        WaitUntil(4)
        local function Put(id, brain, dx, dz)
            local ux, uz = AB_TX + dx, AB_TZ + dz
            return CreateUnitHPR(id, brain.Name, ux, GetSurfaceHeight(ux, uz), uz, 0, 0, 0)
        end
        local guns = {}
        for i, id in ipairs({ 'uel0103', 'url0103', 'ual0103', 'uel0111', 'uel0304', 'url0304', 'uel0103', 'url0103' }) do
            -- 'shellfog': the enemy's guns, and none of the player's units near: its army sees none of the hits until a
            -- tank of its own arrives at 40 s
            local u = Put(id, AB_SCENE == 'shellfog' and brainB or brainA, -14 + i * 3, 34)
            if u then u:SetCanTakeDamage(false) table.insert(guns, u) end
        end
        local targets = {}
        for i = 1, 5 do table.insert(targets, Put(math.mod(i, 2) == 0 and 'url0202' or 'uel0201', brainB, -12 + i * 4, -4)) end
        Say('SHELLING begins')
        local round = 0
        -- 'hurt': a short shelling, then the standing factory is half destroyed, so its health bar shows
        while GetGameTimeSeconds() < (AB_SCENE == 'hurt' and 16 or 75) do
            for gi, u in guns do
                if not u.Dead then
                    IssueClearCommands({ u })
                    local gx, gz = AB_TX + Random() * 26 - 13, AB_TZ + Random() * 18 - 9
                    -- 'hurt': half of the guns keep to one spot, so craters are dug into one another there
                    if AB_SCENE == 'hurt' and math.mod(gi, 2) == 0 then
                        gx, gz = AB_TX + 9 + Random() * 5, AB_TZ - 9 + Random() * 4
                    end
                    IssueAttack({ u }, { gx, GetSurfaceHeight(gx, gz), gz })
                end
            end
            round = round + 1
            if AB_SCENE == 'shellfog' and round == 13 then
                local scout = Put('uel0201', brainA, 0, 0)
                if scout then scout:SetCanTakeDamage(false) end
                Say('SHELLFOG the player sees the ground from now')
            end
            WaitSeconds(3)
        end
        for _, u in guns do IssueClearCommands({ u }) end
        if AB_SCENE == 'shellfog' then return end
        -- larger units leave another kind of scorch when they die; then tanks and a factory stand on the marks
        for i, id in ipairs({ 'ueb0101', 'uel0303' }) do
            local u = Put(id, brainB, -16 + i * 12, 12)
            if u then u:Kill() end
        end
        for i = 1, 6 do
            -- they stay alive, so the player's army keeps seeing the shelled ground
            local tank = Put('uel0201', brainA, -14 + i * 4, math.mod(i, 2) * 5)
            if tank then tank:SetCanTakeDamage(false) end
        end
        local stands = Put('ueb0101', brainA, 4, -8)
        if AB_SCENE == 'hurt' and stands then stands:SetHealth(stands, stands:GetMaxHealth() * 0.47) end
        Say('SHELLING ends after ' .. round .. ' rounds')
        return
    end
    if AB_SCENE == 'aircrash' then
        -- aircraft shot down over the bay: a fighter, a gunship, a strategic bomber
        WaitUntil(4)
        for _, id in ipairs({ 'uea0102', 'uea0203', 'uea0304' }) do
            local ux, uz = AB_TX - 10, AB_TZ
            local u = CreateUnitHPR(id, brainA.Name, ux, GetSurfaceHeight(ux, uz) + 30, uz, 0, 0, 0)
            Say(string.format('CRASH start %s: %s', id, tostring(u ~= nil)))
            WaitSeconds(2)
            if u and not u.Dead then u:Kill() end
            WaitSeconds(14)
        end
        return
    end
    if AB_SCENE == 'build' then
        -- engineers of four factions build structures near the start position: the build beams (the camera looks at AB_TX, AB_TZ)
        WaitUntil(4)
        local engineers = { 'uel0105', 'ual0105', 'url0105', 'xsl0105' }
        local structures = { 'ueb1101', 'uab1101', 'urb1101', 'xsb1101' }
        for i, id in ipairs(engineers) do
            local ux, uz = AB_TX - 18 + (i - 1) * 12, AB_TZ
            local u = CreateUnitHPR(id, brainA.Name, ux, GetTerrainHeight(ux, uz), uz, 0, 0, 0)
            Say(string.format('BUILD engineer %s: %s', id, tostring(u ~= nil)))
            if u then
                u:SetCanTakeDamage(false)
                local bx, bz = ux, uz + 8
                if AB_SLOWBUILD then u:SetBuildRate(0.01) end -- the beams stay on for the whole run
                IssueBuildMobile({ u }, { bx, GetTerrainHeight(bx, bz), bz }, structures[i], {})
            end
        end
        WaitSeconds(60)
        return
    end
    if AB_SCENE == 'firstunits' then
        -- eight factories of four factions build six kinds of unit each, one every few seconds and none seen before: what the
        -- first unit of a kind costs the frame that draws it (ren_UnitReadAhead)
        WaitUntil(16)
        brainA:GiveStorage('MASS', 1000000)
        brainA:GiveStorage('ENERGY', 10000000)
        brainA:GiveResource('MASS', 1000000)
        brainA:GiveResource('ENERGY', 10000000)
        local land = { ue = { '0103', '0201', '0202', '0205', '0303', '0304' }, ua = { '0103', '0201', '0202', '0205', '0303', '0304' },
            ur = { '0103', '0107', '0202', '0205', '0303', '0304' }, xs = { '0103', '0201', '0202', '0205', '0303', '0304' } }
        local air = { '0101', '0102', '0103', '0204', '0303', '0304' }
        for i, faction in ipairs(FACTIONS) do
            for j, kinds in ipairs({ land[faction], air }) do
                local fx, fz = AB_TX - 42 + (i - 1) * 28, AB_TZ - 14 + (j - 1) * 28
                local factory = CreateUnitHPR(faction .. 'b030' .. j, brainA.Name, fx, GetTerrainHeight(fx, fz), fz, 0, 0, 0)
                Say(string.format('FIRST factory %sb030%d: %s', faction, j, tostring(factory ~= nil)))
                if factory then
                    local queued = 0
                    for k, kind in ipairs(kinds) do
                        local id = faction .. (j == 1 and 'l' or 'a') .. kind
                        local bp = __blueprints[id]
                        if bp then
                            -- every kind takes about as long, so the factories bring a new one every half second
                            if queued == 0 then factory:SetBuildRate(bp.Economy.BuildTime / 4) end
                            IssueBuildFactory({ factory }, id, 1)
                            queued = queued + 1
                        end
                    end
                    ForkThread(function()
                        local seen = 0
                        while seen < queued and not factory.Dead do
                            local unit = factory.UnitBeingBuilt
                            if unit and not unit.FirstSeen then
                                unit.FirstSeen = true
                                seen = seen + 1
                                factory:SetBuildRate(unit:GetBlueprint().Economy.BuildTime / 4)
                                Say(string.format('FIRST unit %s', unit.UnitId or unit:GetUnitId()))
                            end
                            WaitTicks(1)
                        end
                    end)
                end
                WaitTicks(5)
            end
        end
        return
    end
    if AB_SCENE == 'orders' then
        -- slow tanks on patrol, one with an attack order on an immortal building, one assisted by an engineer: with everything selected and
        -- Shift held (orders_input.txt) their order lines cross the ground the camera looks at (AB_TX, AB_TZ)
        WaitUntil(4)
        local function At(dx, dz) return { AB_TX + dx, GetSurfaceHeight(AB_TX + dx, AB_TZ + dz), AB_TZ + dz } end
        local function Unit(id, brain, dx, dz)
            local p = At(dx, dz)
            local u = CreateUnitHPR(id, brain.Name, p[1], p[2], p[3], 0, 0, 0)
            Say(string.format('ORDERS unit %s: %s', id, tostring(u ~= nil)))
            if u then u:SetCanTakeDamage(false) end
            return u
        end
        local target = Unit('ueb1101', brainB, 14, -8)
        Unit('ueb1101', brainA, -6, 4) -- on the gunner's range ring, which has to pass under it
        for i = 1, 3 do
            local u = Unit('uel0201', brainA, -16, -10 + i * 5)
            if u then
                u:SetSpeedMult(0.05)
                for k = 0, 6 do
                    IssuePatrol({ u }, At(-10 + k * 4, -10 + i * 5 + (math.mod(k, 2) == 0 and 3 or -1)))
                end
                if i == 3 then
                    local helper = Unit('uel0105', brainA, -4, 12)
                    if helper then
                        helper:SetSpeedMult(0.05)
                        IssueGuard({ helper }, u)
                    end
                end
            end
        end
        local gunner = Unit('uel0201', brainA, -6, -14)
        if gunner and target then
            gunner:SetSpeedMult(0)
            gunner:SetWeaponEnabledByLabel('MainGun', false)
            IssueAttack({ gunner }, target)
        end
        WaitSeconds(120)
        return
    end
    if AB_SCENE == 'rings' then
        -- ten tanks apart from each other, so their range rings are drawn in one pass (ren_RangeOnePass), with a generator
        -- and a factory where the rings' outer edge passes
        WaitUntil(4)
        local function Place(id, brain, dx, dz)
            local x, z = AB_TX + dx, AB_TZ + dz
            local u = CreateUnitHPR(id, brain.Name, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
            Say(string.format('RINGS unit %s: %s', id, tostring(u ~= nil)))
            if u then u:SetCanTakeDamage(false) end
        end
        for i = 0, 9 do
            Place('uel0201', brainA, -9 + math.mod(i, 5) * 4.5, i < 5 and -4 or 2)
        end
        Place('ueb1101', brainB, 0, 19)
        Place('ueb0101', brainB, 9, -21)
        Place('ueb1101', brainB, -24, 6)
        WaitSeconds(120)
        return
    end
    if AB_SCENE == 'titan' then
        -- two UEF assault bots standing near the start position (the camera looks at AB_TX, AB_TZ): the glow of units against the zoom
        WaitUntil(4)
        for i, id in ipairs({ 'uel0303', 'uel0202' }) do
            local ux, uz = AB_TX + (i - 1.5) * 10, AB_TZ
            local u = CreateUnitHPR(id, brainA.Name, ux, GetTerrainHeight(ux, uz), uz, 0, 0, 0)
            Say(string.format('TITAN unit %s: %s', id, tostring(u ~= nil)))
            if u then u:SetCanTakeDamage(false) end
        end
        WaitSeconds(120)
        return
    end
    if AB_SCENE == 'none' then
        Say(string.format('ground height %.2f', GetTerrainHeight(x0, z0)))
        return
    end
    brainA:GiveResource('Energy', 100000)
    brainA:GiveResource('Mass', 100000)
    if AB_SCENE == 'seabed' then
        -- land units standing on the sea bed at (AB_TX, AB_TZ): their shadows under the water
        WaitUntil(4)
        local ids = { 'uel0001', 'uel0201', 'url0402' }
        for i = 1, 3 do
            local ux, uz = AB_TX - 12 + (i - 1) * 12, AB_TZ
            if __blueprints[ids[i]] then
                CreateUnitHPR(ids[i], brainA.Name, ux, GetTerrainHeight(ux, uz), uz, 0, 0.6 * i, 0)
            end
        end
        Say('seabed scene created')
        return
    end
    if AB_SCENE == 'static' then
        WaitUntil(4)
        for fi, prefix in FACTIONS do
            for si, number in STRUCTURES do
                local id = prefix .. 'b' .. number
                local ux, uz = x0 - 40 + (si - 1) * 5, z0 - 30 + (fi - 1) * 12
                if __blueprints[id] then
                    CreateUnitHPR(id, brainA.Name, ux, GetTerrainHeight(ux, uz), uz, 0, 0, 0)
                end
            end
        end
        local ids = { 'uel0401', 'url0402', 'ual0401', 'xsl0401', 'xel0305', 'url0303', 'ual0303', 'uel0303' }
        for i = 1, 8 do
            local ux, uz = x0 - 35 + i * 9, z0 + 14
            if __blueprints[ids[i]] then
                CreateUnitHPR(ids[i], brainA.Name, ux, GetTerrainHeight(ux, uz), uz, 0, math.pi * 0.25 * i, 0)
            end
        end
        Say('static scene created')
        return
    end
    -- Shields need energy and shut down within seconds when the army has none (the test army has no economy): this keeps the tank full.
    local function KeepPowered()
        ForkThread(function()
            while true do
                brainA:GiveResource('Energy', 100000)
                WaitSeconds(1)
            end
        end)
    end
    if AB_SCENE == 'shield' then
        -- a shield generator with structures and units under its bubble (west), the same group without a shield (east) as the control
        WaitUntil(4)
        KeepPowered()
        local function Group(cx, cz, withShield)
            if withShield then
                local gen = CreateUnitHPR(rawget(_G, 'AB_SHIELDUNIT') or 'ueb4202', brainA.Name, cx, GetTerrainHeight(cx, cz), cz, 0, 0, 0)
                if gen and rawget(_G, 'AB_NOSHIELD') then
                    -- the control for the shield test: the same scene with the shield switched off (FEATAB_NOSHIELD=1)
                    ForkThread(function()
                        WaitSeconds(2)
                        gen:DisableShield()
                    end)
                end
                if gen then
                    -- what the shield is doing, in the log (a shield without energy is down within seconds)
                    ForkThread(function()
                        for i = 1, 12 do
                            WaitSeconds(3)
                            local shield = gen.MyShield
                            Say(string.format('generator: shield %s, up %s, consumed %.2f, energy stock %d, health %s', tostring(shield ~= nil),
                                shield and tostring(shield:IsUp()) or 'n/a', gen:GetResourceConsumed(), brainA:GetEconomyStored('ENERGY'),
                                shield and tostring(shield:GetHealth()) or 'n/a'))
                        end
                    end)
                end
            end
            local ids = { 'ueb1101', 'ueb2101', 'ueb0101', 'ueb2301', 'ueb1103', 'ueb3101' }
            for i = 1, 6 do
                local a = i * math.pi / 3
                local ux, uz = cx + 11 * math.cos(a), cz + 11 * math.sin(a)
                if __blueprints[ids[i]] then
                    CreateUnitHPR(ids[i], brainA.Name, ux, GetTerrainHeight(ux, uz), uz, 0, 0, 0)
                end
            end
            for i = 1, 3 do
                local ux, uz = cx - 6 + i * 6, cz + 3
                CreateUnitHPR('uel0303', brainA.Name, ux, GetTerrainHeight(ux, uz), uz, 0, 0.5 * i, 0)
            end
        end
        Group(x0 - 25, z0, true)
        Group(x0 + 25, z0, false)
        Say(string.format('shield scene created, ground height %.2f', GetTerrainHeight(x0, z0)))
        return
    end
    if AB_SCENE == 'shieldhits' or AB_SCENE == 'shieldsiege' then
        -- shield domes under fire (ren_ShieldRipples); the shooters are an enemy's and can't be hurt, and the domes stay up.
        -- 'shieldhits': two generators whose domes overlap, shelled from the south and the west and shot at from the north,
        -- and one of another faction apart from them. 'shieldsiege': a small base under five overlapping domes of all
        -- four factions, attacked from every side on the ground and from the air.
        WaitUntil(4)
        KeepPowered()
        local function Put(id, brain, dx, dz)
            local ux, uz = AB_TX + dx, AB_TZ + dz
            local unit = CreateUnitHPR(id, brain.Name, ux, GetTerrainHeight(ux, uz), uz, 0, 0, 0)
            if unit then unit:SetCanTakeDamage(false) end
            return unit
        end
        local siege = AB_SCENE == 'shieldsiege'
        local mover = rawget(_G, 'AB_SHOOTER') == 'mover'
        -- 'enemy': the second generator is the shooters' own, so its dome overlaps ours and shares nothing with it.
        -- 'drop': one dome is switched off and on again under fire and another generator dies, with waves running.
        -- 'sizes': a tank, a light artillery piece and a heavy one each shoot at the first dome from its own side.
        local enemy = rawget(_G, 'AB_SHOOTER') == 'enemy'
        local drop = rawget(_G, 'AB_SHOOTER') == 'drop'
        -- 'theirs': the 'sizes' guns are the player's and the dome is the other army's, as an attacker sees a fight.
        -- 'assist': the 'sizes' scene with three engineers guarding the generator, which repair it while it is hit.
        local theirs = rawget(_G, 'AB_SHOOTER') == 'theirs'
        local assist = rawget(_G, 'AB_SHOOTER') == 'assist'
        local sizes = rawget(_G, 'AB_SHOOTER') == 'sizes' or theirs or assist
        local gens
        if siege then
            gens = { Put('ueb4301', brainA, -14, 2), Put('uab4202', brainA, 14, -8), Put('xsb4202', brainA, 12, 14),
                Put('urb4202', brainA, -8, -20), Put('ueb4202', brainA, -8, 22) }
            for _, spot in { { 'ueb1201', -4, -6 }, { 'ueb1201', 4, 4 }, { 'ueb0201', -24, -10 }, { 'ueb2301', 22, 2 },
                { 'ueb2301', -2, 30 }, { 'ueb1105', 2, -14 }, { 'ueb1105', 6, -14 } } do
                Put(spot[1], brainA, spot[2], spot[3])
            end
        else
            gens = { Put('ueb4202', theirs and brainB or brainA, -9, 0),
                Put(mover and 'uel0307' or rawget(_G, 'AB_SHIELDUNIT') or 'ueb4202', enemy and brainB or brainA, 9, 0),
                Put('uab4202', brainA, 46, 0) }
            if mover and gens[2] then
                -- a mobile generator carried up and down beside the fixed one: its waves have to stay on its dome.
                -- Moved by the scene and not by an order, so the path does not depend on what the map lets a unit walk on.
                local walker = gens[2]
                ForkThread(function()
                    local t = 0
                    while not walker.Dead do
                        t = t + 0.1
                        local x, z = AB_TX + 9, AB_TZ + 10 * math.sin(0.35 * t)
                        Warp(walker, Vector(x, GetTerrainHeight(x, z), z))
                        WaitTicks(1)
                    end
                end)
            end
        end
        -- the domes stay up: a dome that lost a tenth of its health is filled again. Not every second: a refill in the tick of a
        -- hit would hide the health the hit took, which the waves read as the hit's damage.
        ForkThread(function()
            while true do
                for _, gen in gens do
                    local shield = gen and gen.MyShield
                    if shield and shield:IsUp() and shield:GetHealth() < 0.9 * shield:GetMaxHealth() then
                        shield:SetHealth(gen, shield:GetMaxHealth())
                    end
                end
                WaitTicks(7) -- not a whole second: many guns fire once a second, and the refill would stay in step with one
            end
        end)
        if theirs then
            -- the other army has nowhere to keep energy in this scene, so its generator gets a power plant and a store of
            -- its own; and the player's army has to see the dome it shoots at
            Put('ueb1301', brainB, -9, 7)
            Put('ueb1105', brainB, -4, -4)
            ForkThread(function()
                while true do
                    brainB:GiveResource('Energy', 100000)
                    WaitSeconds(1)
                end
            end)
            Put('uel0101', brainA, -9, 17)
            Put('uel0101', brainA, -26, -2)
            Put('uel0101', brainA, -9, -17)
        end
        if assist then
            brainA:GiveResource('Mass', 100000)
            local helpers = { Put('uel0309', brainA, -5, 4), Put('uel0309', brainA, -13, 4), Put('uel0309', brainA, -9, -5) }
            IssueGuard(helpers, gens[1])
        end
        WaitSeconds(6)
        local function Fire(ids, dx, dz, stepX, stepZ, target)
            local group = {}
            for i, id in ipairs(ids) do
                local u = Put(id, theirs and brainA or brainB, dx + (i - 1) * stepX, dz + (i - 1) * stepZ)
                if u then table.insert(group, u) end
            end
            if target and table.getn(group) > 0 then IssueAttack(group, target) end
            return table.getn(group)
        end
        local shooters
        if siege then
            shooters = Fire({ 'uel0202', 'url0202', 'uel0202', 'xsl0202', 'ual0202' }, -16, 52, 8, 0, gens[5])
                + Fire({ 'uel0111', 'url0111', 'uel0111' }, -62, -10, 0, 9, gens[1])
                + Fire({ 'uel0103', 'ual0103', 'url0103', 'xsl0103' }, 50, -30, 0, 8, gens[2])
                + Fire({ 'uel0303', 'url0303', 'xsl0303' }, 46, 30, 4, 6, gens[3])
                + Fire({ 'uel0304', 'uel0304' }, -30, -70, 14, 0, gens[4])
                + Fire({ 'uea0203', 'ura0203', 'uea0203', 'xsa0203' }, 4, -46, 7, 0, gens[2])
                + Fire({ 'uea0305', 'uea0305' }, -50, 30, 0, 8, gens[1])
        elseif mover then
            shooters = Fire({ 'uel0103', 'uel0103' }, 4, 36, 8, 0, gens[2]) + Fire({ 'uel0201', 'uel0201' }, 44, -6, 0, 8, gens[2])
        elseif rawget(_G, 'AB_SHOOTER') == 'few' or enemy or drop then
            -- one slow gun on each side, so single waves can be followed and two of them meet
            shooters = Fire({ 'uel0103' }, -9, 36, 5, 0, gens[1]) + Fire({ 'uel0103' }, -44, -3, 6, 0, gens[1])
                + Fire({ 'uel0103' }, 44, 34, 5, 0, gens[3])
        elseif sizes then
            -- a light gun, a medium one and a heavy one on three sides of one dome: a ring of each size
            shooters = Fire({ 'uel0201' }, -9, 30, 5, 0, gens[1]) + Fire({ 'uel0103' }, -44, -3, 6, 0, gens[1])
                + Fire({ 'uel0304' }, -9, -62, 5, 0, gens[1])
        else
            shooters = Fire({ 'uel0103', 'url0103', 'ual0103' }, -14, 36, 5, 0, gens[1])
                + Fire({ 'uel0201', 'url0107' }, -44, -3, 6, 0, gens[1])
                + Fire({ 'uel0202', 'uel0202' }, 6, -34, 6, 0, gens[2])
                + Fire({ 'url0103', 'uel0201' }, 44, 34, 5, 0, gens[3])
        end
        local up = 0
        for _, gen in gens do
            if gen then up = up + 1 end
        end
        Say(string.format('SHIELDHITS: %d shooters, %d of %d generators', shooters, up, table.getn(gens)))
        if drop then
            WaitSeconds(22)
            gens[1]:DisableShield()
            Say('SHIELDHITS: first dome switched off')
            WaitSeconds(8)
            gens[1]:EnableShield()
            Say('SHIELDHITS: first dome switched on')
            WaitSeconds(20)
            gens[2]:SetCanTakeDamage(true)
            gens[2]:Kill()
            Say('SHIELDHITS: second generator killed')
        end
        return
    end
    if AB_SCENE == 'shieldwater' then
        -- a shield generator on the bed of a lake (its bubble is over the water) and a second one on dry ground beside it, as the control
        WaitUntil(4)
        KeepPowered()
        local gx, gz = AB_TX, AB_TZ
        local u = CreateUnitHPR('ueb4202', brainA.Name, gx, GetTerrainHeight(gx, gz), gz, 0, 0, 0)
        if u then u:SetCanTakeDamage(false) end
        Say(string.format('shieldwater: generator at %.1f %.1f, ground %.2f, surface %.2f', gx, gz, GetTerrainHeight(gx, gz), GetSurfaceHeight(gx, gz)))
        if u and rawget(_G, 'AB_SHOOTER') then
            -- gunships over the lake shoot at the dome, which stays up
            ForkThread(function()
                while not u.Dead do
                    local shield = u.MyShield
                    -- filled again after a tenth is lost, out of step with the guns (see the 'shieldhits' scene)
                    if shield and shield:IsUp() and shield:GetHealth() < 0.9 * shield:GetMaxHealth() then
                        shield:SetHealth(u, shield:GetMaxHealth())
                    end
                    WaitTicks(7)
                end
            end)
            local ships = {}
            for i = 1, 3 do
                local sx, sz = gx - 30 + i * 4, gz + 26
                local ship = CreateUnitHPR('uea0203', brainB.Name, sx, GetSurfaceHeight(sx, sz) + 12, sz, 0, 0, 0)
                if ship then table.insert(ships, ship) end
            end
            -- a generator under the surface can't be aimed at: the ships then shoot at the water above it
            local wet = GetSurfaceHeight(gx, gz) > GetTerrainHeight(gx, gz) + 1
            if table.getn(ships) > 0 then IssueAttack(ships, wet and Vector(gx, GetSurfaceHeight(gx, gz), gz) or u) end
            Say(string.format('shieldwater: %d gunships shoot at the dome', table.getn(ships)))
        end
        return
    end
    if AB_SCENE == 'fire' then
        -- weapons of all four factions (tanks, bots, point defence, artillery, the commanders) shoot at tanks of the other army that keep coming back
        local shooters = { 'l0201', 'l0202', 'l0303', 'l0103', 'l0001', 'b2101', 'b2301', 'b2303', 'l0203', 'l0106' }
        local n = 0
        for fi, prefix in FACTIONS do
            for si, sid in shooters do
                local id = prefix .. sid
                if __blueprints[id] then
                    local ux, uz = x0 - 28 + (si - 1) * 4.5, z0 - 24 + (fi - 1) * 9
                    CreateUnitHPR(id, brainA.Name, ux, GetTerrainHeight(ux, uz), uz, 0, math.pi * 0.5, 0)
                    n = n + 1
                end
            end
        end
        Say(string.format('%d shooters created, ground height %.2f', n, GetTerrainHeight(x0, z0)))
        local targets = {}
        while GetGameTimeSeconds() < 120 do
            local alive = 0
            for _, t in targets do
                if t and not t.Dead then alive = alive + 1 end
            end
            if alive < 8 then
                for i = 1, 8 do
                    local ux, uz = x0 + 16 + math.mod(i, 3) * 4, z0 - 24 + i * 6
                    local u = CreateUnitHPR('uel0201', brainB.Name, ux, GetTerrainHeight(ux, uz), uz, 0, -math.pi * 0.5, 0)
                    if u then table.insert(targets, u) end
                end
            end
            local dead = 0
            for _, t in targets do
                if not t or t.Dead then dead = dead + 1 end
            end
            Say(string.format('targets alive %d, dead %d, total %d', alive, dead, table.getn(targets)))
            WaitSeconds(3)
        end
        return
    end
    if AB_SCENE == 'lights' then
        -- Dynamic lights on a meadow: a clump of trees planted at the view's middle with engineers of every faction
        -- reclaiming it (reclaim beams and their glow), and beam and bolt defences firing at tanks that cannot die.
        local function Put(id, brain, dx, dz)
            local ux, uz = AB_TX + dx, AB_TZ + dz
            return CreateUnitHPR(id, brain.Name, ux, GetSurfaceHeight(ux, uz), uz, 0, 0, 0)
        end
        -- the map's own kind of tree, from the nearest one
        local kind, nearest = nil, 1e9
        for _, r in GetReclaimablesInRect(Rect(AB_TX - 80, AB_TZ - 80, AB_TX + 80, AB_TZ + 80)) or {} do
            if IsProp(r) then
                local pos = r:GetPosition()
                local d = VDist2(pos[1], pos[3], AB_TX, AB_TZ)
                local id = r:GetBlueprint().BlueprintId
                local single = string.find(string.lower(id), '/trees/', 1, true) and
                    not string.find(string.lower(id), 'group', 1, true)
                if d < nearest and single then nearest, kind = d, id end
            end
        end
        -- a map whose trees stand in groups only: the single pine of its set
        kind = kind or '/env/evergreen/props/trees/pine06_big_prop.bp'
        local trees = {}
        if kind then
            for i = 1, 420 do
                local tx, tz = AB_TX - 13 + Random() * 26, AB_TZ + 3 + Random() * 11
                local tree = CreatePropHPR(kind, tx, GetSurfaceHeight(tx, tz), tz, Random() * 360, 0, 0)
                if tree then table.insert(trees, tree) end
            end
        end
        local engineers = {}
        for i, id in ipairs({ 'uel0105', 'url0105', 'ual0105', 'xsl0105', 'uel0105', 'url0105', 'ual0105', 'xsl0105',
            'uel0105', 'url0105', 'ual0105', 'xsl0105' }) do
            local u = Put(id, brainA, -13 + i * 2, 1)
            if u then u:SetCanTakeDamage(false) table.insert(engineers, u) end
        end
        -- an engineering station reclaims too: its beams go out to several trees at once
        local station = Put('xrb0304', brainA, 13, 8)
        if station then station:SetCanTakeDamage(false) table.insert(engineers, station) end
        for i, tree in ipairs(trees) do
            IssueReclaim({ engineers[math.mod(i - 1, table.getn(engineers)) + 1] }, tree)
        end
        for i, id in ipairs({ 'urb2101', 'urb2301', 'urb2101' }) do
            local gun = Put(id, brainA, -12 + i * 6, -4)
            if gun then gun:SetCanTakeDamage(false) end
        end
        for i = 1, 3 do
            local t = Put('uel0201', brainB, -8 + i * 4, -16)
            if t then t:SetCanTakeDamage(false) t:SetImmobile(true) end
        end
        Say(string.format('lights scene: %d engineers, %d trees planted of kind %s', table.getn(engineers),
            table.getn(trees), tostring(kind)))
        return
    end
    if AB_SCENE == 'beam1' then
        -- one spider bot firing at one immortal tank: a single beam and its impact, nothing else
        local shooter = CreateUnitHPR('url0402', brainA.Name, x0, GetTerrainHeight(x0, z0), z0, 0, math.pi * 0.5, 0)
        local ux, uz = x0 + 28, z0
        local target = CreateUnitHPR('uel0201', brainB.Name, ux, GetTerrainHeight(ux, uz), uz, 0, -math.pi * 0.5, 0)
        if target then target:SetCanTakeDamage(false) end
        Say(string.format('beam scene: shooter %s target %s ground %.2f', tostring(shooter and shooter:GetBlueprint().BlueprintId), tostring(target ~= nil), GetTerrainHeight(x0, z0)))
        return
    end
    if AB_SCENE == 'battle' or AB_SCENE == 'battlestill' then
        local still = AB_SCENE == 'battlestill'   -- all immortal, nobody moves: the units keep their places, so frames of different settings compare
        local gap = still and 8 or 18
        -- 40 against 40 mobile units, 30 units apart, attack-moving into each other: tanks, T3 units and experimentals of all factions, half of
        -- them immortal so the fight lasts and the wreckage of the other half builds up
        local ids = { 'uel0201', 'url0202', 'ual0201', 'xsl0201', 'uel0303', 'url0303', 'ual0303', 'xsl0303',
                      'uel0202', 'url0107', 'ual0106', 'xsl0202', 'uel0401', 'url0402', 'ual0401', 'xsl0401' }
        local blue, red = {}, {}
        local count = rawget(_G, 'AB_COUNT') or 40
        for i = 1, count do
            local row, col = math.floor((i - 1) / 8), math.mod(i - 1, 8)
            local ax, az = x0 - gap - row * 4, z0 - 16 + col * 4.5
            local bx, bz = x0 + gap + row * 4, z0 - 16 + col * 4.5
            local a = CreateUnitHPR(ids[math.mod(i - 1, 16) + 1], brainA.Name, ax, GetTerrainHeight(ax, az), az, 0, math.pi * 0.5, 0)
            local b = CreateUnitHPR(ids[math.mod(i + 4, 16) + 1], brainB.Name, bx, GetTerrainHeight(bx, bz), bz, 0, -math.pi * 0.5, 0)
            if a then
                if still or math.mod(i, 2) == 0 then a:SetCanTakeDamage(false) end
                table.insert(blue, a)
            end
            if b then
                if still or math.mod(i, 2) == 1 then b:SetCanTakeDamage(false) end
                table.insert(red, b)
            end
        end
        if not still then
            IssueAggressiveMove(blue, Vector(x0 + 30, GetTerrainHeight(x0 + 30, z0), z0))
            IssueAggressiveMove(red, Vector(x0 - 30, GetTerrainHeight(x0 - 30, z0), z0))
        end
        Say(string.format('battle scene: %d against %d', table.getn(blue), table.getn(red)))
        if rawget(_G, 'AB_TREADPROBE') then
            -- Which units lay tread marks while they stand still: moving state, tread threads and their suspension.
            ForkThread(function()
                for pass = 1, 6 do
                    WaitSeconds(4)
                    local laying, moving = 0, 0
                    for _, u in blue do
                        if u and not u.Dead then
                            if u:IsUnitState('Moving') then moving = moving + 1 end
                            if u.TreadThreads and not u.TreadSuspend then
                                laying = laying + 1
                                if pass == 2 then
                                    Say(string.format('treadprobe %s moving %s', u.Blueprint.BlueprintId, tostring(u:IsUnitState('Moving'))))
                                end
                            end
                        end
                    end
                    Say(string.format('treadprobe pass %d: %d of %d blue units laying treads, %d moving', pass, laying, table.getn(blue), moving))
                end
            end)
        end
        return
    end
    if AB_SCENE == 'navalbattle' then
        -- Two fleets of all factions and hover tanks fight over open water, half of each side immortal so the fight lasts;
        -- every 20 s they turn and sail back through each other (wakes, bow waves), and a cruiser shells the water
        -- between them (splashes). For the water's effects: foam, wakes, splashes, explosions on the surface.
        WaitUntil(4)
        local x0, z0 = AB_TX, AB_TZ -- the fight is staged at the camera's target, out on the water
        local blueIds = { 'ues0103', 'ues0201', 'uas0103', 'uas0201', 'ues0202', 'uas0202', 'uel0203', 'ual0201', 'uel0203', 'ual0201' }
        local redIds = { 'urs0103', 'urs0201', 'xss0103', 'xss0201', 'urs0202', 'xss0202', 'xsl0203', 'xsl0203', 'urs0103', 'xss0103' }
        local blue, red = {}, {}
        for i = 1, table.getn(blueIds) do
            local row, col = math.floor((i - 1) / 5), math.mod(i - 1, 5)
            local az = z0 - 28 + col * 14
            local ax, bx = x0 - 40 - row * 10, x0 + 40 + row * 10
            local a = CreateUnitHPR(blueIds[i], brainA.Name, ax, GetSurfaceHeight(ax, az), az, 0, math.pi * 0.5, 0)
            local b = CreateUnitHPR(redIds[i], brainB.Name, bx, GetSurfaceHeight(bx, az), az, 0, -math.pi * 0.5, 0)
            if a then
                if math.mod(i, 2) == 0 then a:SetCanTakeDamage(false) end
                table.insert(blue, a)
            end
            if b then
                if math.mod(i, 2) == 1 then b:SetCanTakeDamage(false) end
                table.insert(red, b)
            end
        end
        Say(string.format('naval battle: %d against %d, depth here %.1f', table.getn(blue), table.getn(red), GetSurfaceHeight(x0, z0) - GetTerrainHeight(x0, z0)))
        local gunner = CreateUnitHPR('ues0202', brainA.Name, x0, GetSurfaceHeight(x0, z0 + 60), z0 + 60, 0, 0, 0)
        if gunner then gunner:SetCanTakeDamage(false) end
        ForkThread(function()
            while true do
                if gunner and not gunner.Dead then
                    for k = 1, 4 do
                        local proj = gunner:CreateProjectile('/projectiles/TDFGauss01/TDFGauss01_proj.bp', -30 + k * 12, 6, -55, 0, -1, 0)
                        if proj then
                            proj:PassDamageData({ DamageAmount = 600, DamageRadius = 2, DamageType = 'Normal', DamageFriendly = false, DamageSelf = false })
                        end
                        WaitSeconds(0.4)
                    end
                end
                WaitSeconds(3)
            end
        end)
        for round = 1, 30 do
            local alive = function(list)
                local out = {}
                for _, u in list do if u and not u.Dead then table.insert(out, u) end end
                return out
            end
            local side = math.mod(round, 2) == 1 and 1 or -1
            IssueClearCommands(alive(blue))
            IssueClearCommands(alive(red))
            IssueAggressiveMove(alive(blue), Vector(x0 + side * 45, GetSurfaceHeight(x0 + side * 45, z0), z0))
            IssueAggressiveMove(alive(red), Vector(x0 - side * 45, GetSurfaceHeight(x0 - side * 45, z0), z0))
            WaitSeconds(20)
        end
        return
    end
    if AB_SCENE == 'acu' then
        Say(string.format('acu scene: commander kept at (%.1f, %.1f), depth %.1f', x0, z0, GetSurfaceHeight(x0, z0) - GetTerrainHeight(x0, z0)))
        return
    end
    if AB_SCENE == 'ring' then
        -- twelve spider bots around one immortal tank, all firing at it: the beams meet in one impact
        local ux, uz = x0, z0
        local target = CreateUnitHPR('uel0201', brainB.Name, ux, GetTerrainHeight(ux, uz), uz, 0, 0, 0)
        if target then target:SetCanTakeDamage(false) end
        for i = 1, 12 do
            local a = i * math.pi / 6
            local sx, sz = ux + 26 * math.cos(a), uz + 26 * math.sin(a)
            CreateUnitHPR('url0402', brainA.Name, sx, GetTerrainHeight(sx, sz), sz, 0, a + math.pi, 0)
        end
        Say('ring scene created')
        return
    end
    if AB_SCENE == 'sources' then
        -- one shooter type at a time on the flat start area, firing at an immortal tank 24 units away; then units of different sizes are killed
        local ids = { 'url0402', 'uel0201', 'xel0305', 'xsl0201', 'xsl0202', 'xsl0303', 'uel0303', 'url0303', 'ual0303', 'xsl0305', 'uel0304', 'ual0202' }
        WaitUntil(6)
        Say('SLOT warm up')
        WaitSeconds(5)
        for i, id in ids do
            if __blueprints[id] then
                local s = CreateUnitHPR(id, brainA.Name, x0 - 12, GetTerrainHeight(x0 - 12, z0), z0, 0, math.pi * 0.5, 0)
                local t = CreateUnitHPR('ueb1103', brainB.Name, x0 + 12, GetTerrainHeight(x0 + 12, z0), z0, 0, 0, 0)
                if t then t:SetCanTakeDamage(false) end
                if s and t then IssueAttack({ s }, t) end
                Say(string.format('SLOT shoot %s', id))
                WaitSeconds(2)
                local w = s and s:GetWeapon(1)
                Say(string.format('weapon %s target %s unitsOK %s', id, tostring(w and w:GetCurrentTarget() ~= nil), tostring(s ~= nil and not s.Dead)))
                WaitSeconds(7)
                if s then s:Destroy() end
                if t then t:Destroy() end
                WaitSeconds(1.5)
            end
        end
        local dying = { 'uel0201', 'url0402', 'xsl0201', 'uel0303', 'uel0401', 'xsl0303', 'xel0305', 'xsb2301', 'uab2305' }
        for i, id in dying do
            if __blueprints[id] then
                local u = CreateUnitHPR(id, brainA.Name, x0, GetTerrainHeight(x0, z0), z0, 0, 0, 0)
                WaitSeconds(1)
                Say(string.format('SLOT dies %s', id))
                if u then u:Kill() end
                WaitSeconds(6)
                if u and not u.Dead then u:Destroy() end
            end
        end
        Say('SLOT end')
        return
    end
    if AB_SCENE == 'colossus' then
        -- one big walker (AB_SHOOTER from FEATAB_SHOOTER, default the Galactic Colossus) shooting at an immortal building 24 units away
        WaitUntil(4)
        local id = rawget(_G, 'AB_SHOOTER') or 'ual0401'
        local s = CreateUnitHPR(id, brainA.Name, x0 - 12, GetTerrainHeight(x0 - 12, z0), z0, 0, math.pi * 0.5, 0)
        local t = CreateUnitHPR('ueb1103', brainB.Name, x0 + 12, GetTerrainHeight(x0 + 12, z0), z0, 0, 0, 0)
        if t then t:SetCanTakeDamage(false) end
        if s and t then IssueAttack({ s }, t) end
        Say(string.format('colossus scene: %s %s ground %.2f', id, tostring(s ~= nil), GetTerrainHeight(x0, z0)))
        WaitSeconds(300)
        return
    end
    if AB_SCENE == 'shadow' then
        -- a steady light 3 units above the ground, with a heavy unit, a building and two tanks around it: what they shade is what the test shows
        WaitUntil(3)
        local lx, lz = x0, z0
        local ly = GetTerrainHeight(lx, lz) + 3
        local others = {
            { 'uel0303', lx + 4, lz + 0.5, 0 }, { 'ueb0101', lx - 6, lz + 1, 0 }, { 'url0402', lx + 1, lz - 5, 0 }, { 'uel0201', lx - 1, lz + 5, 0 },
        }
        for _, o in others do
            if __blueprints[o[1]] then
                CreateUnitHPR(o[1], brainA.Name, o[2], GetTerrainHeight(o[2], o[3]), o[3], 0, o[4], 0)
            end
        end
        Say(string.format('shadow scene: light at %.1f %.1f %.1f', lx, ly, lz))
        -- a Lua light: constant while it lives (the particle flash of the first version faded between the frames that were compared)
        local Light = import('/scfa/lua/dynlights/light.lua')
        local lamp = Light.Create(nil, nil, 1.0, 0.7, 0.4, 24, 6)
        lamp:SetPosition(lx, ly, lz)
        WaitSeconds(300)
        return
    end
    if AB_SCENE == 'lightdisc' then
        -- long-lived light particles of different sizes at known places; the footprint of each should be a smooth disc
        WaitUntil(4)
        local sizes = AB_SIZES or { 6, 14, 30 }
        local anchors = {}
        for i = 1, table.getn(sizes) do
            local ux, uz = x0 - 50 + (i - 1) * 24, z0
            local u = CreateUnitHPR('ueb1101', brainA.Name, ux, GetTerrainHeight(ux, uz), uz, 0, 0, 0)
            table.insert(anchors, u)
        end
        for round = 1, 20 do
            for i = 1, table.getn(sizes) do
                if anchors[i] and not anchors[i].Dead then
                    CreateLightParticle(anchors[i], -1, brainA:GetArmyIndex(), sizes[i], 150, 'glow_03', 'ramp_flare_02')
                end
            end
            WaitSeconds(14)
        end
        return
    end
    if AB_SCENE == 'water' then
        -- hover tanks and a few structures on and around the lake at (AB_TX, AB_TZ): the mirrored pass draws what stands on the water
        WaitUntil(4)
        local ids = { 'uel0203', 'url0203', 'ual0203', 'xsl0203', 'uel0203', 'url0203', 'ual0203', 'xsl0203' }
        for i = 1, 8 do
            local a = i * math.pi / 4
            local r = 6 + 4 * math.mod(i, 2)
            local ux, uz = AB_TX + r * math.cos(a), AB_TZ + r * math.sin(a)
            if __blueprints[ids[i]] then
                CreateUnitHPR(ids[i], brainA.Name, ux, GetSurfaceHeight(ux, uz), uz, 0, a, 0)
            end
        end
        for i = 1, 6 do
            local ux, uz = AB_TX - 30 + i * 10, AB_TZ + 24
            local id = ({ 'ueb2101', 'uab2101', 'urb2101', 'xsb2101', 'ueb1101', 'uab1101' })[i]
            if __blueprints[id] then
                CreateUnitHPR(id, brainA.Name, ux, GetTerrainHeight(ux, uz), uz, 0, 0, 0)
            end
        end
        Say('water scene created')
        return
    end
    if AB_SCENE == 'bigblast' then
        -- The decals of the largest explosions, laid as the game's effects lay them (sizes from their scripts): a strategic
        -- missile's on the camera's target, a commander's death 45 units east of it, a tank shell's 8 units south for scale.
        WaitUntil(12)
        local army = brainA:GetArmyIndex() -- the viewer's own: another army's decals are shown only where it is seen
        local function Lay(x, z, crater, scorch)
            local at = Vector(x, GetTerrainHeight(x, z), z)
            CreateDecal(at, 0.7, 'Crater01_albedo', '', 'Albedo', crater, crater, 1200, 0, army)
            CreateDecal(at, 0.7, 'Crater01_normals', '', 'Normals', crater, crater, 1200, 0, army)
            CreateDecal(at, 0.7, 'nuke_scorch_003_albedo', '', 'Albedo', scorch, scorch, 1200, 0, army)
        end
        Lay(AB_TX, AB_TZ, 50, 60)
        Lay(AB_TX + 45, AB_TZ, 20, 20)
        CreateSplat(Vector(AB_TX, GetTerrainHeight(AB_TX, AB_TZ + 38), AB_TZ + 38), 0, 'scorch_001_albedo', 3, 3, 200, 500, army)
        Say(string.format('bigblast: decals laid at %.1f %.1f and %.1f %.1f', AB_TX, AB_TZ, AB_TX + 45, AB_TZ))
        return
    end
    if AB_SCENE == 'nuke' then
        WaitUntil(10)
        local launcher = CreateUnitHPR('xsb2305', brainB.Name, x0 + 60, GetTerrainHeight(x0 + 60, z0), z0, 0, 0, 0)
        if launcher then
            launcher:GiveNukeSiloAmmo(1)
            IssueNuke({ launcher }, { AB_TX, GetSurfaceHeight(AB_TX, AB_TZ), AB_TZ })
            Say(string.format('nuke launched at %.1f %.1f', AB_TX, AB_TZ))
        end
    end
end)
