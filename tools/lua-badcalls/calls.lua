-- The calls of headless --lua-bad-calls (README.md). It runs in the simulation's Lua state of a loaded game; headless
-- (src/headless/ReplayLuaBadCalls.cpp) gives it seed, rand, mark, done, call and the function list badcalls.py wrote.

local seed, rand, mark, done, call =
    __scfa_bad_seed, __scfa_bad_rand, __scfa_bad_mark, __scfa_bad_done, __scfa_bad_call

local PROBES = 16   -- the first calls: 0 to 15 times nil (kProbeCalls in ReplayLuaBadCalls.cpp)
local RANDOM = 160  -- mixed calls for each number of arguments
local GOOD = 12     -- the first of them, with no bad value: their errors say which function never does its work
local huge = 1 / 0
local nan = huge - huge

local pcall, type, tostring, pairs, getn, insert = pcall, type, tostring, pairs, table.getn, table.insert
local find, sub, rep = string.find, string.sub, string.rep
local G = {}
for _, name in {'IsDestroyed', 'CreateUnitHPR', 'GetArmyBrain', 'GetMapSize', 'GetSurfaceHeight', 'CreatePropHPR',
    'CreateRotator', 'CreateAnimator', 'CreateSlider', 'CreateSlaver', 'CreateAimController', 'CreateThrustController',
    'CreateBuilderArmController', 'CreateFootPlantController', 'CreateCollisionDetector', 'CreateStorageManip',
    'CreateEmitterAtEntity', 'CreateEmitterOnEntity', 'CreateAttachedEmitter', 'CreateDecal', 'CreateSplat',
    'CreateEconomyEvent', 'CreatePrefetchSet', 'CreateBeamEmitter', 'CreateAttachedBeam', 'IssueScript', 'IssueMove',
    'IssueStop', 'ForkThread', 'CurrentThread', 'Vector', 'Vector2', 'Rect', 'AITarget', 'Sound', 'categories',
    'ParseEntityCategory', 'GetEntitiesInRect', 'GetReclaimablesInRect', 'IsProp', 'IsProjectile', 'IsUnit',
    '_c_CreateEntity', '_c_CreateShield', 'GetUnitBlueprintByName', 'EndGame', 'setmetatable', 'getmetatable',
    'import', 'coroutine', 'debug', 'unpack', 'Class', 'serialize', 'string', 'PlayLoop'} do
    G[name] = rawget(_G, name)
end

-- ---- objects ------------------------------------------------------------------------------------------------------

local cache = {}
local size = 256
pcall(function() size = G.GetMapSize() end)

local function alive(object)
    if type(object) ~= 'table' or rawget(object, '_c_object') == nil then
        return false
    end
    local ok, gone = pcall(G.IsDestroyed, object)
    return ok and not gone
end

local function place(offset)
    local x, z = size * 0.5 + offset * 6, size * 0.5 + offset * 3
    return x, G.GetSurfaceHeight(x, z), z
end

local function newUnit(id, offset)
    return function()
        local x, y, z = place(offset)
        return G.CreateUnitHPR(id, 1, x, y, z, 0, 0, 0)
    end
end

local get -- get(kind): an object of that kind that is alive, made when there is none
local makers = {
    tank = newUnit('uel0201', 0),
    commander = newUnit('uel0001', 2),
    bot = newUnit('url0106', 3),
    factory = newUnit('ueb0101', 6),
    shieldunit = newUnit('ueb4202', 9),
    silo = newUnit('ueb2305', 12),
    transport = newUnit('uea0107', 15),
    fighter = newUnit('uea0303', 18),
    storage = newUnit('ueb1106', 20),
    enemy = function()
        local x, y, z = place(23)
        return G.CreateUnitHPR('url0106', 2, x, y, z, 0, 0, 0)
    end,
    projectile = function()
        return get('tank'):CreateProjectile('/projectiles/TDFGauss01/TDFGauss01_proj.bp', 0, 3, 0, 0, 1, 0)
    end,
    prop = function()
        local x, y, z = place(26)
        return G.CreatePropHPR('/env/evergreen/props/trees/pine06_s3_prop.bp', x, y, z, 0, 0, 0)
    end,
    weapon = function() return get('tank'):GetWeapon(1) end,
    commanderweapon = function() return get('commander'):GetWeapon(1) end,
    brain = function() return G.GetArmyBrain(1) end,
    brain2 = function() return G.GetArmyBrain(2) end,
    personality = function() return get('brain'):GetPersonality() end,
    platoon = function()
        local platoon = get('brain'):MakePlatoon('', '')
        get('brain'):AssignUnitsToPlatoon(platoon, {get('bot')}, 'Attack', 'None')
        return platoon
    end,
    navigator = function() return get('tank'):GetNavigator() end,
    attacker = function() return get('commander'):GetAttacker() end,
    spotted = function()
        local x, y, z = place(0)
        return G.CreateUnitHPR('uel0105', 2, x + 4, y, z + 4, 0, 0, 0)
    end,
    blip = function() return get('spotted'):GetBlip(1) end, -- there once the army has seen the unit
    rotator = function() return G.CreateRotator(get('tank'), 0, 'y', 90, 10, 10) end,
    animator = function()
        return G.CreateAnimator(get('commander')):PlayAnim('/units/uel0001/uel0001_a001.sca', true)
    end,
    slider = function() return G.CreateSlider(get('tank'), 0, 0, 1, 0, 1) end,
    slaver = function() return G.CreateSlaver(get('tank'), 0, 1) end,
    aim = function()
        return G.CreateAimController(get('weapon'), 'Default', 'Turret', 'Turret_Barrel', 'Turret_Muzzle')
    end,
    thrust = function() return G.CreateThrustController(get('transport'), 'thruster', 0) end,
    arm = function() return G.CreateBuilderArmController(get('commander'), 0, 0, 0) end,
    foot = function() return G.CreateFootPlantController(get('commander'), 2, 1, 0, true, 0) end,
    detector = function() return G.CreateCollisionDetector(get('commander')) end,
    storagemanip = function() return G.CreateStorageManip(get('storage'), 0, 'MASS', 0, 0, -0.3, 0, 0, 0) end,
    emitter = function()
        return G.CreateEmitterAtEntity(get('tank'), 1, '/effects/emitters/sparks_11_emit.bp')
    end,
    beamemitter = function() return G.CreateBeamEmitter('/effects/emitters/zapper_beam_01_emit.bp', 1) end,
    decal = function()
        local x, y, z = place(1)
        return G.CreateDecal({x, y, z}, 0, 'Scorch_generic_002_albedo', '', 'Albedo', 7, 7, 200, 300, 1)
    end,
    event = function() return G.CreateEconomyEvent(get('commander'), 10, 10, 50) end,
    prefetch = function() return G.CreatePrefetchSet() end,
    shield = function() return get('shieldunit').MyShield end,
    entity = function()
        local Entity = G.import('/lua/sim/Entity.lua').Entity
        return Entity({Owner = get('tank')})
    end,
    collisionbeam = function()
        local Beam = G.import('/lua/sim/CollisionBeam.lua').CollisionBeam
        return Beam({Weapon = get('weapon'), OtherBone = 0, CollisionCheckInterval = 5, BeamBone = 0})
    end,
    boneentity = function() return get('commander'):AttachBoneToEntityBone(1, get('silo'), 0, false) end,
    motor = function() return get('prop'):FallDown() end,
    task = function() end, -- set by the task itself, below
}

get = function(kind)
    local object = cache[kind]
    if object ~= nil and (type(object) == 'userdata' or alive(object)) then
        return object
    end
    local ok, made = pcall(makers[kind])
    if ok and (type(made) == 'table' or type(made) == 'userdata') then
        cache[kind] = made
        return made
    end
    return nil
end

-- A script task lives in the order that runs it: it is there some beats after the order.
pcall(function()
    local base = G.import('/lua/sim/ScriptTask.lua')
    local module = {}
    module.BadCallsTask = G.Class(base.ScriptTask) {
        OnCreate = function(self, data)
            base.ScriptTask.OnCreate(self, data)
            cache.task = self
        end,
        TaskTick = function(self)
            return base.TASKSTATUS.Wait
        end,
    }
    __modules['/lua/sim/tasks/badcallstask.lua'] = module
    G.IssueScript({get('commander')}, {TaskName = 'BadCallsTask'})
end)

local OBJECTS = {}
for kind in makers do
    insert(OBJECTS, kind)
end
table.sort(OBJECTS)

local gone = {}
local function destroyed(kind)
    if gone[kind] == nil then
        local ok, made = pcall(makers[kind])
        if ok and type(made) == 'table' then
            pcall(function() made:Destroy() end)
            gone[kind] = made
        else
            gone[kind] = false
        end
    end
    return gone[kind] or nil
end

-- What a class's method is called on: objects of the class, the classes below it included.
local SELVES = {
    unit_methods = {'tank', 'commander', 'factory', 'transport', 'silo', 'fighter', 'shieldunit'},
    entity_methods = {'tank', 'projectile', 'prop', 'entity', 'shield', 'collisionbeam', 'commander'},
    projectile_methods = {'projectile'},
    prop_methods = {'prop'},
    weapon_methods = {'weapon', 'commanderweapon'},
    aibrain_methods = {'brain', 'brain2'},
    aipersonality_methods = {'personality'},
    platoon_methods = {'platoon'},
    navigator_methods = {'navigator'},
    CAiAttackerImpl_methods = {'attacker'},
    blip_methods = {'blip'},
    RotateManipulator = {'rotator'},
    AnimationManipulator = {'animator'},
    SlideManipulator = {'slider'},
    SlaveManipulator = {'slaver'},
    AimManipulator = {'aim'},
    ThrustManipulator = {'thrust'},
    BuilderArmManipulator = {'arm'},
    FootPlantManipulator = {'foot'},
    CollisionManipulator = {'detector'},
    StorageManipulator = {'storagemanip'},
    BoneEntityManipulator = {'boneentity'},
    manipulator_methods = {'rotator', 'animator', 'slider', 'aim', 'thrust', 'arm', 'foot', 'detector'},
    IEffect = {'emitter', 'beamemitter'},
    CDecalHandle = {'decal'},
    EconomyEvent = {'event'},
    CPrefetchSet = {'prefetch'},
    shield_methods = {'shield'},
    CollisionBeamEntity = {'collisionbeam'},
    ScriptTask_Methods = {'task'},
    MotorFallDown = {'motor'},
}
-- Their methods are in the tables of the classes below them too; seen here first, they are called on every kind.
local BASES = {'entity_methods', 'manipulator_methods'}

-- Functions that only work in a script thread: called from a new one, and the ticks after the calls run it.
local THREADED = {
    CurrentThread = true, WaitTicks = true, WaitFor = true, SuspendCurrentThread = true, ResumeThread = true,
    WaitSeconds = true,
}

-- ---- values -------------------------------------------------------------------------------------------------------

local function one(list)
    return list[rand(getn(list))]
end

local FILES = {
    '/effects/emitters/sparks_11_emit.bp', '/effects/emitters/zapper_beam_01_emit.bp',
    '/projectiles/TDFGauss01/TDFGauss01_proj.bp', '/env/evergreen/props/trees/pine06_s3_prop.bp',
    '/units/uel0001/uel0001_a001.sca', '/units/uel0201/uel0201_unit.bp', '/lua/sim/Entity.lua',
    '/meshes/game/arrow_mesh.bp', '/textures/engine/white.dds',
}

local good = {
    num = function() return one({1, 0, 10, 2.5, 100, 3, 0.1}) end,
    bool = function() return rand(2) == 1 end,
    vec = function()
        local x, y, z = place(rand(20))
        return G.Vector and G.Vector(x, y, z) or {x, y, z}
    end,
    quat = function() return {0, 0, 0, 1} end,
    army = function() return rand(2) end,
    str = function() return one({'a', 'Attack', 'AttackFormation', 'uel0001', 'Test'}) end,
    bone = function() return one({0, 0, 1, -1, -2, 'Turret', 'Turret_Muzzle'}) end,
    units = function() return {get('tank'), get('bot'), get('commander')} end,
    unit = function() return get(one({'tank', 'commander', 'factory', 'transport', 'bot'})) end,
    entity = function() return get(one({'tank', 'commander', 'projectile', 'prop', 'entity', 'enemy'})) end,
    proj = function() return get('projectile') end,
    prop = function() return get('prop') end,
    weapon = function() return get('weapon') end,
    shield = function() return get('shield') end,
    blip = function() return get(one({'blip', 'spotted'})) end,
    effect = function() return get('emitter') end,
    platoon = function() return get('platoon') end,
    econ = function() return get('event') end,
    task = function() return get('task') end,
    sound = function() return G.Sound and G.Sound({Cue = 'UEL0201_Move_Start', Bank = 'UEL'}) end,
    cat = function() return G.categories and one({G.categories.ALLUNITS, G.categories.LAND, G.categories.TECH1}) end,
    cats = function() return {G.categories.ALLUNITS, G.categories.LAND} end,
    catstr = function() return one({'LAND MOBILE', 'uel0001', 'ALLUNITS'}) end,
    path = function() return one(FILES) end,
    unitid = function() return one({'uel0201', 'uel0001', 'ueb0101', 'url0106'}) end,
    squad = function() return one({'Attack', 'Guard', 'Support', 'Scout', 'Artillery', 'Unassigned', 'None'}) end,
    alliance = function() return one({'Ally', 'Enemy', 'Neutral'}) end,
    threat = function() return one({'Overall', 'AntiAir', 'Land', 'Structures', 'Economy', 'Commander'}) end,
    intel = function() return one({'Vision', 'Radar', 'Sonar', 'Omni', 'RadarStealth', 'Cloak', 'WaterVision'}) end,
    layer = function() return one({'Land', 'Water', 'Air', 'Seabed'}) end,
    dmg = function() return one({'Normal', 'Fire', 'Reclaimed'}) end,
    vision = function() return one({'Always', 'Never', 'Intel'}) end,
    toggle = function() return one({'RULEUTC_ShieldToggle', 'RULEUTC_WeaponToggle'}) end,
    ccap = function() return one({'RULEUCC_Move', 'RULEUCC_Attack', 'RULEUCC_Transport'}) end,
    stat = function() return one({'Units_Killed', 'Economy_Income_Mass', 'Units_Active', 'Test_Stat'}) end,
    form = function() return one({'AttackFormation', 'GrowthFormation', 'None', 'NoFormation'}) end,
    ustate = function() return one({'Building', 'Moving', 'Attacking', 'Immobile'}) end,
    color = function() return one({'ff00ff00', 'red', 'White'}) end,
    rect = function() return G.Rect and G.Rect(10, 10, 60, 60) end,
    axis = function() return one({'x', 'y', 'z', '-x'}) end,
    deposit = function() return one({'Mass', 'Hydrocarbon'}) end,
    comparator = function() return one({'GREATER_THAN', 'LESS_THAN', 'GREATER_THAN_OR_EQUAL'}) end,
    decaltype = function() return one({'Albedo', 'Normals', 'Water Mask', 'Glow'}) end,
    terrain = function() return one({1, 2, 80}) end,
    numbers = function() return {1, 2, 3, 4} end,
    fn = function() return function() end end,
    thread = function() return G.ForkThread and G.ForkThread(function() WaitSeconds(1) end) end,
    table = function() return {} end,
    beamspec = function()
        return {Weapon = get('weapon'), OtherBone = 0, CollisionCheckInterval = 5, BeamBone = 0}
    end,
    shape = function() return one({'Sphere', 'Box', 'None'}) end,
}
good.proppath = function() return '/env/evergreen/props/trees/pine06_s3_prop.bp' end
good.projpath = function() return '/projectiles/TDFGauss01/TDFGauss01_proj.bp' end
good.beampath = function() return '/effects/emitters/zapper_beam_01_emit.bp' end
good.soundspec = function() return {Cue = 'UEL0201_Move_Start', Bank = 'UEL', LodCutoff = 'UnitMove_LodCutoff'} end
good.loop = function() return G.PlayLoop(good.sound()) end
good.terraintype = function() return {TypeCode = one({1, 80, 220})} end
good.beamparam = function() return one({'BEAM_LENGTH', 'LENGTH', 'THICKNESS', 'POSITION_X'}) end
good.emitterparam = function() return one({'LODCUTOFF', 'EFFECT_LODCUTOFF', 'REPEATTIME', 'POSITION'}) end
good.emittercurve = function() return one({'EMITRATE_CURVE', 'LIFETIME_CURVE', 'X_POSITION_CURVE'}) end
good.armyname = function() return one({'ARMY_1', 'ARMY_2', 1, 2}) end
good.compare = function() return one({'Closest', 'Furthest', 'HighestValue', 'LeastDefended'}) end
good.resource = function() return one({'MASS', 'ENERGY'}) end
good.firestate = function() return one({0, 1, 2}) end
good.command = function() return G.IssueMove({get('tank')}, good.vec()) end
good.platooncommand = function() return get('platoon'):MoveToLocation(good.vec(), false) end
good.brain2 = function() return get('brain2') end
good.strs = function() return {'Attack', 'Guard'} end
good.closure = function()
    local held = {}
    return function(a, b)
        local c = a
        return held, c, b
    end
end
good.routine = function() return G.coroutine.create(function() end) end
good.serialized = function() return G.serialize.tostring({1, 'two', {three = 3, [4] = true}}) end
good.pattern = function()
    return one({'a', '.-', '(.)(.)', '%b()', '[%a_]+', '^t*$', '[', '%', '(', '[^', '%b', '()', '%1', '(a', rep('(a?)', 40)})
end
good.format = function()
    return one({'%s', '%d %s', '%5.2f', '%q', '%c', '%x', '%99.99f', '%999d', '%-+ #0.f', '%', '%y', '%s %s %s %s'})
end
good.less = function()
    return one({
        function(a, b) return a < b end, function() return true end, function() return false end,
        function() return rand(2) == 1 end,
    })
end
good.infokinds = function() return one({'nSluf', 'S', 'l', '>', 'xyz', ''}) end
good.hookmask = function() return one({'c', 'crl', '', 'l'}) end
good.chunk = function() return one({'return 1', G.string.dump(good.closure())}) end
good.blueprint = function()
    return {BlueprintId = one({'bad_calls_1', '/bad/calls_2.bp'}), Source = '/bad/calls.bp', StrategicIconName = 'a'}
end
good.target = function() return one({get('enemy'), good.vec(), get('tank')}) end
good.aitarget = function()
    return one({{Type = 'Position', Position = good.vec()}, {Type = 'Entity', EntityId = get('enemy'):GetEntityId()}})
end
good.boneobj = function() return get(one({'tank', 'commander', 'projectile', 'entity'})) end
good.any = function() return one({1, 'a', true, get('tank'), {}, good.vec()}) end
good['nil'] = function() return nil end

local LONG = rep('x', 70000)
local class = type(rawget(_G, 'moho')) == 'table' and moho or {}

local function deep()
    local at = {}
    for i = 1, 3000 do
        at = {at}
    end
    return at
end

-- A text with some of its bytes changed, or cut off.
local function broken(text, cut)
    local at = rand(string.len(text))
    if cut then
        return sub(text, 1, at)
    end
    for i = 1, rand(3) do
        text = sub(text, 1, at - 1) .. string.char(rand(256) - 1) .. sub(text, at + 1)
        at = rand(string.len(text))
    end
    return text
end

-- Every bad value, made anew for each call. A name for the report, then the value.
local BAD = {
    {'nil', function() return nil end},
    {'false', function() return false end},
    {'true', function() return true end},
    {'0', function() return 0 end},
    {'-1', function() return -1 end},
    {'-2', function() return -2 end},
    {'0.5', function() return 0.5 end},
    {'999', function() return 999 end},
    {'-999', function() return -999 end},
    {'65536', function() return 65536 end},
    {'1e9', function() return 1e9 end},
    {'-1e9', function() return -1e9 end},
    {'2^31', function() return 2147483648 end},
    {'-2^31', function() return -2147483648 end},
    {'2^32', function() return 4294967296 end},
    {'1e38', function() return 1e38 end},
    {'1e-40', function() return 1e-40 end},
    {'inf', function() return huge end},
    {'-inf', function() return -huge end},
    {'nan', function() return nan end},
    {"''", function() return '' end},
    {"'%s%n%s%s'", function() return '%s%n%s%s%s%s%s' end},
    {"' '", function() return ' ' end},
    {"'/'", function() return '/' end},
    {"'12'", function() return '12' end},
    {"'no_such_thing'", function() return 'no_such_thing' end},
    {"'/no/such_file.bp'", function() return '/no/such_file.bp' end},
    {"'a\\0b'", function() return 'a\000b' end},
    {'70000 letters', function() return LONG end},
    {'serialized, changed', function() return broken(good.serialized()) end},
    {'serialized, cut', function() return broken(good.serialized(), true) end},
    {'compiled, cut', function() return broken(G.string.dump(good.closure()), true) end},
    {'function', function() return function() end end},
    {'engine function', function() return G.IsDestroyed end},
    {'coroutine', function() return coroutine and coroutine.create(function() end) end},
    {'{}', function() return {} end},
    {'{0,0,0}', function() return {0, 0, 0} end},
    {'{0,0,0} bare', function() return setmetatable({0, 0, 0}, nil) end},
    {'{} bare', function() return setmetatable({}, nil) end},
    {'{nan,nan,nan}', function() return {nan, nan, nan} end},
    {'{inf,inf,inf}', function() return {huge, huge, huge} end},
    {'{-inf,0,-inf}', function() return {-huge, 0, -huge} end},
    {'{1e9,1e9,1e9}', function() return {1e9, 1e9, 1e9} end},
    {'{-1e9,0,-1e9}', function() return {-1e9, 0, -1e9} end},
    {'{-5,-5,-5}', function() return {-5, -5, -5} end},
    {'{1}', function() return {1} end},
    {"{'a','b','c'}", function() return {'a', 'b', 'c'} end},
    {'{{},{},{}}', function() return {{}, {}, {}} end},
    {'{0,0,0,0}', function() return {0, 0, 0, 0} end},
    {'{nan x4}', function() return {nan, nan, nan, nan} end},
    {'Vector(nan)', function() return G.Vector and G.Vector(nan, nan, nan) end},
    {'Vector(1e30)', function() return G.Vector and G.Vector(1e30, 1e30, 1e30) end},
    {'Rect(nan)', function() return G.Rect and G.Rect(nan, nan, nan, nan) end},
    {'Rect(inf)', function() return G.Rect and G.Rect(-huge, -huge, huge, huge) end},
    {'Rect(1e9)', function() return G.Rect and G.Rect(-1e9, -1e9, 1e9, 1e9) end},
    {'Rect inverted', function() return G.Rect and G.Rect(60, 60, 10, 10) end},
    {'Rect outside', function() return G.Rect and G.Rect(5000, 5000, 9000, 9000) end},
    {'{n=1e6}', function() return {n = 1e6} end},
    {'{n=inf}', function() return {n = huge} end},
    {'{n=-1}', function() return {n = -1} end},
    {'cycle', function() local t = {} t[1] = t t.t = t return t end},
    {'3000 deep', deep},
    {'{_c_object=5}', function() return {_c_object = 5} end},
    {'{_c_object=false}', function() return {_c_object = false} end},
    {'{_c_object={}}', function() return {_c_object = {}} end},
    {'unit class', function() return class.unit_methods end},
    {'unit without object', function() return setmetatable({}, class.unit_methods) end},
    {'the tank\'s _c_object', function() local u = get('tank') return u and rawget(u, '_c_object') end},
    {'{_c_object=the tank\'s}', function() local u = get('tank') return u and {_c_object = rawget(u, '_c_object')} end},
    {'destroyed unit', function() return destroyed('bot') end},
    {'destroyed projectile', function() return destroyed('projectile') end},
    {'destroyed prop', function() return destroyed('prop') end},
    {'destroyed emitter', function() return destroyed('emitter') end},
    {'destroyed rotator', function() return destroyed('rotator') end},
    {'destroyed entity', function() return destroyed('entity') end},
    {'destroyed weapon\'s unit', function()
        local ok, weapon = pcall(function()
            local unit = makers.enemy()
            local weapon = unit:GetWeapon(1)
            unit:Destroy()
            return weapon
        end)
        return ok and weapon or nil
    end},
    {'{destroyed units}', function() return {destroyed('bot'), destroyed('projectile')} end},
    {'{nil,unit}', function() return {[2] = get('tank'), [4] = 5} end},
    {'{unit,5,string}', function() return {get('tank'), 5, 'a', false} end},
    {'empty category', function() return G.categories and G.categories.LAND * G.categories.AIR * G.categories.NAVAL end},
    {'the global table', function() return _G end},
}
for _, kind in OBJECTS do
    local wanted = kind
    insert(BAD, {'a ' .. kind, function() return get(wanted) end})
end

-- ---- functions ----------------------------------------------------------------------------------------------------

local functions = {} -- {name, value, selves or nil, kinds, least, most}
do
    local kinds = {}
    for name, least, text in string.gfind(__scfa_bad_functions, '([^\t\n]*)\t([^\t\n]*)\t([^\t\n]*)\n') do
        local list = {}
        for kind in string.gfind(text, '[^;]+') do
            insert(list, kind)
        end
        kinds[name] = {tonumber(least), list}
    end
    local seen = {}
    local function add(name, value, selves)
        if type(value) == 'cfunction' or (type(value) == 'function' and string.find(tostring(value), 'cfunction')) then
            if not seen[value] and not find(name, '__scfa_bad') then
                seen[value] = true
                local entry = kinds[name] or {0, {}}
                insert(functions, {name, value, selves, entry[2], entry[1], getn(entry[2])})
            end
        end
    end
    local names = {}
    for name, value in pairs(_G) do
        if type(name) == 'string' then
            insert(names, name)
        end
    end
    table.sort(names)
    for _, name in names do
        add(name, rawget(_G, name), nil)
    end
    local LIBRARIES = {'string', 'table', 'math', 'coroutine', 'debug', 'serialize', 'io', 'os'}
    for _, library in LIBRARIES do
        local members = rawget(_G, library)
        if type(members) == 'table' then
            local sorted = {}
            for name in pairs(members) do
                insert(sorted, tostring(name))
            end
            table.sort(sorted)
            for _, name in sorted do
                add(library .. '.' .. name, members[name], nil)
            end
        end
    end
    -- A game script that replaced an engine function keeps the function itself in an upvalue.
    for _, name in names do
        local value = rawget(_G, name)
        if G.debug and type(value) == 'function' then
            for at = 1, 60 do
                local ok, _, held = pcall(G.debug.getupvalue, value, at)
                if not ok or _ == nil then
                    break
                end
                if type(held) == 'cfunction' then
                    add(name, held, nil)
                end
            end
        end
    end
    local classes = {}
    for name, value in pairs(class) do
        if type(value) == 'table' then
            insert(classes, name)
        end
    end
    table.sort(classes)
    for at, name in BASES do
        insert(classes, at, name)
    end
    for _, name in classes do
        local sorted = {}
        for method in pairs(class[name]) do
            if type(method) == 'string' then
                insert(sorted, method)
            end
        end
        table.sort(sorted)
        for _, method in sorted do
            add(name .. '.' .. method, rawget(class[name], method), SELVES[name] or {})
        end
    end
end

-- The numbers of arguments a function takes: those it did not refuse in the first calls, or what the reference says.
local function counts(entry, refused)
    local taken = {}
    local bit = 1
    for n = 0, 15 do
        if math.mod(math.floor(refused / bit), 2) == 0 then
            insert(taken, n)
        end
        bit = bit * 2
    end
    if getn(taken) > 6 then
        local least, most = entry[5], entry[6]
        if entry[3] then
            least, most = least + 1, most + 1
        end
        taken = {}
        if most == 0 then
            most = entry[3] and 3 or 2
            least = 1
        end
        for n = math.max(least, 1), math.min(most, 14) do
            insert(taken, n)
        end
        insert(taken, 0)
        insert(taken, math.min(most + 1, 15))
    end
    return taken
end

-- Calls of a function that takes n arguments: each one in turn bad, all of them bad, and mixed ones.
local function callsWith(n)
    if n == 0 then
        return 0
    end
    return n * getn(BAD) + getn(BAD) + RANDOM
end

local function text(value)
    local kind = type(value)
    if kind == 'string' then
        return '"' .. sub(string.gsub(value, '[%c]', '?'), 1, 30) .. '"'
    end
    if kind == 'table' then
        return 'table'
    end
    return sub(tostring(value), 1, 30)
end

local function goodValue(entry, at)
    if entry[3] then
        if at == 1 then
            local kind = one(getn(entry[3]) > 0 and entry[3] or {'tank'})
            return get(kind), kind
        end
        at = at - 1
    end
    local kind = entry[4][at] or 'any'
    if sub(kind, 1, 4) == 'lit:' then
        return sub(kind, 5), kind
    end
    local ok, value = pcall(good[kind] or good.any)
    if ok then
        return value, kind .. '=' .. text(value)
    end
    return nil, kind .. ' (none)'
end

local function badValue(which)
    local ok, value = pcall(BAD[which][2])
    if not ok then
        value = nil
    end
    return value, BAD[which][1]
end

-- The arguments of call k (after the probes): the values, how many, and their names for the report.
local function arguments(entry, k, refused)
    local at = k - PROBES
    for _, n in counts(entry, refused) do
        local calls = callsWith(n)
        if at < calls then
            local values, names = {}, {}
            local bad = getn(BAD)
            for i = 1, n do
                if at < n * bad then
                    if math.floor(at / bad) + 1 == i then
                        values[i], names[i] = badValue(math.mod(at, bad) + 1)
                    else
                        values[i], names[i] = goodValue(entry, i)
                    end
                elseif at < (n + 1) * bad then
                    if i == 1 and entry[3] then
                        values[i], names[i] = goodValue(entry, i)
                    else
                        values[i], names[i] = badValue(at - n * bad + 1)
                    end
                elseif at >= (n + 1) * bad + GOOD and rand(3) == 1 and not (i == 1 and entry[3]) then
                    values[i], names[i] = badValue(rand(bad))
                else
                    values[i], names[i] = goodValue(entry, i)
                end
            end
            return values, n, names, at >= (n + 1) * bad and at < (n + 1) * bad + GOOD
        end
        at = at - calls
    end
    return nil
end

__scfa_bad_calls = {
    Count = function() return getn(functions) end,

    Name = function(f) return functions[f][1] end,

    Calls = function(f, refused)
        local total = PROBES
        for _, n in counts(functions[f], refused) do
            total = total + callsWith(n)
        end
        return total
    end,

    Run = function(f, from, to, refused)
        local entry = functions[f]
        for k = from, to do
            seed(entry[1], k)
            if k < PROBES then
                mark(k, k .. ' x nil')
                if k == 0 and THREADED[entry[1]] then
                    G.ForkThread(entry[2])
                end
                local ok, message = pcall(call, entry[2], {}, k)
                local refusedCount = -1
                if not ok and type(message) == 'string' then
                    local _, _, got = find(message, 'but got (%d+)')
                    if got and tonumber(got) == k and find(message, 'arg') then
                        refusedCount = k
                    end
                end
                done(ok, ok and '' or tostring(message), refusedCount)
            else
                local values, n, names, allGood = arguments(entry, k, refused)
                if values then
                    mark(k, table.concat(names, ', '))
                    if THREADED[entry[1]] then
                        values.n = n
                        G.ForkThread(function() entry[2](G.unpack(values)) end)
                        done(true, '', -1)
                        continue
                    end
                    local ok, message = pcall(call, entry[2], values, n)
                    done(ok, ok and '' or tostring(message), -1, allGood)
                end
            end
        end
        return 0
    end,
}

for _, kind in OBJECTS do
    if get(kind) == nil then
        local ok, message = pcall(makers[kind])
        LOG('BADCALLS no ' .. kind .. ': ' .. sub(tostring(message), 1, 200))
    end
end
LOG('BADCALLS script loaded, ' .. getn(functions) .. ' functions')
