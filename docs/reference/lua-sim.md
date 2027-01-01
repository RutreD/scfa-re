<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->

# Lua functions: simulation

Simulation: the game's rules: units, armies, AI. Mods that change gameplay call these. 709 functions, 11 of them added by this engine ([only those](lua-added.md)). The text beside a function is the engine's own help line, the one the console command `LUADOC` prints, without the call it starts with. The small line under it has the arguments and what the function returns, with types where they are known: for the game's functions from FAF's annotated engine Lua, for the others from the help line's call or the notes kept for them. A method is called on its object (`unit:GetArmy()`), which is not listed as an argument. The name of a function this engine added or changed leads to its own section: its call with types, each argument and return value, and an example where one is written.

## Global functions

| Function | Help | Added |
|---|---|---|
| `AddBuildRestriction` | Add a category to the restricted list<br><sub>Arguments: `army: Army`, `category: EntityCategory`</sub> |  |
| `ArmyGetHandicap` | Army<br><sub>Arguments: `army: Army`</sub> |  |
| `ArmyInitializePrebuiltUnits` | Army<br><sub>Arguments: `army: Army`</sub> |  |
| `ArmyIsCivilian` | Arguments: `army: Army` · Returns: `boolean` |  |
| `ArmyIsOutOfGame` | Return true iff the indicated army has been defeated.<br><sub>Arguments: `army: Army` · Returns: `boolean`</sub> |  |
| `AttachBeamEntityToEntity` | Arguments: `entityA: BoneObject`, `boneA: Bone`, `entityB: BoneObject`, `boneB: Bone`, `army: Army`, `texture: string` · Returns: `moho.IEffect` |  |
| `AttachBeamToEntity` | Arguments: `emitter: moho.IEffect`, `entity: BoneObject`, `bone: Bone`, `army: Army` · Returns: `moho.IEffect` |  |
| `AudioSetLanguage` | Arguments: `language: Language` |  |
| `ChangeUnitArmy` | Change a unit's army<br><sub>Arguments: `unit: Unit`, `army: Army`, `allowCommanders: boolean` (optional) · Returns: `Unit \| nil`</sub> |  |
| `CheatsEnabled` | Return true iff cheats are enabled. Logs the cheat attempt no matter what.<br><sub>Returns: `boolean`</sub> |  |
| `CoordinateAttacks` | CoordinateAttacks |  |
| `CreateAimController` | Arguments: `weapon: Weapon`, `label: string`, `yawBone: Bone` (optional), `pitchBone: Bone` (optional), `muzzleBone: Bone` (optional) · Returns: `moho.AimManipulator` |  |
| `CreateAnimator` | Create a manipulator for playing animations<br><sub>Arguments: `object: BoneObject`, `alignWithSpeed: boolean` (optional) · Returns: `moho.AnimationManipulator`</sub> |  |
| `CreateAttachedBeam` | Arguments: `object: BoneObject`, `bone: Bone`, `army: Army`, `length: number`, `thickness: number`, `blueprint: FileName` · Returns: `moho.IEffect` |  |
| `CreateAttachedEmitter` | Arguments: `object: BoneObject`, `bone: Bone`, `army: Army`, `blueprint: FileName` · Returns: `moho.IEffect` |  |
| `CreateBeamEmitter` | Arguments: `blueprint: FileName`, `army: Army` · Returns: `moho.IEffect` |  |
| `CreateBeamEmitterOnEntity` | Arguments: `object: BoneObject`, `tobone: Bone`, `army: Army`, `blueprint: FileName` · Returns: `moho.IEffect` |  |
| `CreateBeamEntityToEntity` | Arguments: `object: BoneObject`, `bone: Bone`, `other: BoneObject`, `otherBone: Bone`, `army: Army`, `blueprint: FileName` · Returns: `moho.CollisionBeamEntity` |  |
| `CreateBeamToEntityBone` | Arguments: `object: BoneObject`, `bone: Bone`, `other: BoneObject`, `otherBone: Bone`, `army: Army`, `thickness: number`, `texture: string` · Returns: `moho.CollisionBeamEntity` |  |
| `CreateBuilderArmController` | Arguments: `unit: Unit`, `turretBone: Bone`, `barrelBone: Bone`, `aimBone: Bone` · Returns: `moho.BuilderArmManipulator` |  |
| `CreateCollisionDetector` | Create a collision detection manipulator<br><sub>Arguments: `unit: Unit` · Returns: `moho.CollisionManipulator`</sub> |  |
| `CreateDecal` | Arguments: `position: Vector`, `heading: number`, `textureName1: FileName`, `textureName2: FileName`, `type: DecalType`, `sizeX: number`, `sizeZ: number`, `lodParam: number`, `duration: number`, `army: Army`, `fidelity: number` (optional) · Returns: `moho.CDecalHandle` |  |
| `CreateEconomyEvent` | Arguments: `unit: Unit`, `totalEnergy: number`, `totalMass: number`, `timeInSeconds: number`, `callback: fun(unit: Unit, economyEventProgress: number)` (optional) · Returns: `EconomyEvent` |  |
| `CreateEmitterAtBone` | Arguments: `object: BoneObject`, `bone`, `army: Army`, `blueprint: FileName` · Returns: `moho.IEffect` |  |
| `CreateEmitterAtEntity` | Arguments: `object: BoneObject`, `army: Army`, `blueprint: FileName` · Returns: `moho.IEffect` |  |
| `CreateEmitterOnEntity` | Arguments: `object: BoneObject`, `army: Army`, `blueprint: FileName` · Returns: `moho.IEffect` |  |
| `CreateFootPlantController` | Arguments: `unit: Unit`, `footBone: Bone`, `kneeBone: Bone`, `hipBone: Bone`, `straightLegs: boolean` (optional), `maxFootFall: number` (optional) · Returns: `moho.FootPlantManipulator` |  |
| `CreateInitialArmyUnit` | CreateInitialArmyUnit(armyName, initialUnitName<br><sub>Arguments: `army: Army`, `unitId: UnitId` · Returns: `Unit`</sub> |  |
| [`CreateLight`](lua/globals-simulation.md#createlight) | Arguments: `entity: Entity \| nil`, `bone: string \| number \| nil`, `r: number`, `g: number`, `b: number`, `radius: number`, `intensity: number` · Returns: `id: number` | 2026.12.001 |
| `CreateLightParticle` | Arguments: `object: BoneObject`, `bone: Bone`, `army: Army`, `size: number`, `lifetime: number`, `texture: string`, `rampName: string` · Returns: `moho.IEffect` |  |
| `CreateLightParticleIntel` | CreateLightParticle(entity, bone, army, size, lifetime, textureName, rampName)<br><sub>Arguments: `object: BoneObject`, `bone: Bone`, `army: Army`, `size: number`, `lifetime: number`, `texture: string`, `rampName: string` · Returns: `moho.IEffect`</sub> |  |
| `CreateProp` | Arguments: `location: Vector`, `blueprintId: string` · Returns: `Prop` |  |
| `CreatePropHPR` | Arguments: `blueprintPath: string`, `x: number`, `y: number`, `z: number`, `heading: number`, `pitch: number`, `roll: number` · Returns: `Prop` |  |
| `CreateResourceDeposit` | Type, x, y, z, size<br><sub>Arguments: `type: ResourceDepositType`, `x: number`, `y: number`, `z: number`, `size: number`</sub> |  |
| `CreateRotator` | Arguments: `object: BoneObject`, `bone: Bone`, `axis: "x" \| "y" \| "z" \| "-x" \| "-y" \| "-z"`, `goal: unknown` (optional), `speed: number` (optional), `accel: number` (optional), `goalspeed: number` (optional) · Returns: `moho.RotateManipulator` |  |
| `CreateSlaver` | Create a manipulator which copies the motion of src_bone onto dst_bone. Priority matters! Only manipulators which come before the slave manipulator will be copied.<br><sub>Arguments: `object: BoneObject`, `destBone: Bone`, `srcBone: Bone` · Returns: `moho.SlaveManipulator`</sub> |  |
| `CreateSlider` | Arguments: `object: BoneObject`, `bone: Bone`, `goalX: number` (optional), `goalY: number` (optional), `goalZ: number` (optional), `speed: number` (optional), `worldSpace: boolean` (optional) · Returns: `moho.SlideManipulator` |  |
| `CreateSplat` | Arguments: `position: Vector`, `heading: number`, `texture: string`, `sizeX: number`, `sizeZ: number`, `lodParam: number`, `duration: number`, `army: Army`, `fidelity: number` (optional) |  |
| `CreateSplatOnBone` | Add a splat to the game at an entity bone position and heading.<br><sub>Arguments: `object: BoneObject`, `offset: Vector`, `bone: Bone`, `texture: string`, `sizeX: number`, `sizeZ: number`, `lodParam: number`, `duration: number`, `army: Army`</sub> |  |
| `CreateStorageManip` | Arguments: `object: BoneObject`, `bone: Bone`, `resource: any`, `minX: number`, `minY: number`, `minZ: number`, `maxX: number`, `maxY: number`, `maxZ: number` · Returns: `moho.StorageManipulator` |  |
| `CreateThrustController` | Arguments: `unit: Unit`, `label: string`, `thrustBone: Bone` · Returns: `moho.ThrustManipulator` |  |
| `CreateTrail` | Arguments: `object: BoneObject`, `bone: Bone`, `army: Army`, `trailBlueprint: FileName` · Returns: `moho.IEffect` |  |
| `CreateUnit` | Blueprint, army, tx, ty, tz, qx, qy, qz, qw, [layer]<br><sub>Arguments: `blueprintId: string`, `army: Army`, `x: number`, `y: number`, `z: number`, `qx: number`, `qy: number`, `qz: number`, `qw: number`, `layer: number` (optional) · Returns: `Unit`</sub> |  |
| `CreateUnit2` | Blueprint, army, layer, x, z, heading<br><sub>Arguments: `blueprintId: string`, `army: Army`, `layer: Layer`, `x: number`, `z: number`, `heading: number` · Returns: `Unit`</sub> |  |
| `CreateUnitHPR` | Blueprint, army, x, y, z, pitch, yaw, roll<br><sub>Arguments: `blueprint: UnitId`, `army: Army`, `x: number`, `y: number`, `z: number`, `heading: number`, `pitch: number`, `roll: number` · Returns: `Unit`</sub> |  |
| `Damage` | Arguments: `instigator: TargetObject \| nil`, `location: Vector`, `target: Unit \| Projectile \| Prop`, `amount: number`, `damageType: DamageType` |  |
| `DamageArea` | Arguments: `instigator: TargetObject \| nil`, `location: Vector`, `radius: number`, `damage: number`, `damageType: DamageType`, `damageFriendly: boolean`, `damageSelf: boolean` (optional) |  |
| `DamageRing` | Arguments: `instigator: TargetObject \| nil`, `location: Vector`, `minRadius: number`, `maxRadius: number`, `damage: number`, `damageType: DamageType`, `damageFriendly: boolean`, `damageSelf: boolean` (optional) |  |
| `DebugGetSelection` | Get DEBUG info for UI selection<br><sub>Returns: `Unit[]`</sub> |  |
| [`DestroyLight`](lua/globals-simulation.md#destroylight) | Arguments: `id: number` · Returns: `ok: boolean` | 2026.12.001 |
| `DrawCircle` | Draw a 3d circle at a with size s and color c<br><sub>Arguments: `center: Vector`, `diameter: number`, `color: Color`</sub> |  |
| `DrawLine` | Draw a 3d line from a to b with color c<br><sub>Arguments: `pointA: Vector`, `pointB: Vector`, `color: Color`</sub> |  |
| `DrawLinePop` | Draw a 3d line from a to b with color c with a circle at the end of the target line<br><sub>Arguments: `start: Vector`, `finish: Vector`, `color: Color`</sub> |  |
| [`DrawScreenTable`](lua/globals-simulation.md#drawscreentable) | Debug lines pinned at screen pixels x, y, drawn this tick; each row a string or { label, value }<br><sub>Arguments: `x: number`, `y: number`, `rows: table`, `color: Color` (optional), `size: number` (optional)</sub> | 2026.12.005 |
| [`DrawWorldText`](lua/globals-simulation.md#drawworldtext) | A debug label at a point on the map, drawn this tick<br><sub>Arguments: `position: Vector`, `text: string \| number \| boolean`, `color: Color`, `size: number` (optional)</sub> | 2026.12.005 |
| `EconomyEventIsDone` | Arguments: `event: EconomyEvent` · Returns: `boolean` |  |
| `EndGame` | Signal the end of the game. Acts like a permanent pause. |  |
| `EntityCategoryContains` | See if a unit category contains this unit<br><sub>Arguments: `category: EntityCategory`, `unit: Unit` · Returns: `boolean`</sub> |  |
| `EntityCategoryCount` | Count how many units fit the specified category<br><sub>Arguments: `category: EntityCategory`, `tblUnits: Unit[]` · Returns: `number`</sub> |  |
| `EntityCategoryCountAroundPosition` | Count how many units fit the specified category around a position<br><sub>Arguments: `category: EntityCategory`, `position: Vector` · Returns: `number`</sub> |  |
| `EntityCategoryFilterDown` | Filter a list of units to only those found in the category<br><sub>Arguments: `category: EntityCategory`, `units: Unit[]` · Returns: `Unit[]`</sub> |  |
| `FlattenMapRect` | FlattenRect(x, z, sizex, sizez, elevation)<br><sub>Arguments: `x: number`, `z: number`, `sizeX: number`, `sizeZ: number`, `elevation: number`</sub> |  |
| `FlushIntelInRect` | Arguments: `minX: number`, `minZ: number`, `maxX: number`, `maxZ: number` |  |
| `GenerateArmyStart` | Army<br><sub>Arguments: `armyName: string`</sub> |  |
| `GenerateRandomOrientation` | Returns: `Quaternion` |  |
| `GetArmyBrain` | Army<br><sub>Arguments: `army: Army` · Returns: `AIBrain`</sub> |  |
| `GetArmyUnitCap` | Army<br><sub>Arguments: `army: Army` · Returns: `number`</sub> |  |
| `GetArmyUnitCostTotal` | Army<br><sub>Arguments: `army: Army` · Returns: `number`</sub> |  |
| `GetBlueprint` | Arguments: `object: Object` · Returns: `Blueprint` |  |
| `GetCurrentCommandSource` | Return the (1 based) index of the current command source.<br><sub>Returns: `integer`</sub> |  |
| `GetDepositsAroundPoint` | (X, Z, Radius, Type)<br><sub>Arguments: `x: number`, `z: number`, `radius: number`, `type: PatchedDepositType` · Returns: `PatchedDepositResult[]`</sub> |  |
| `GetEntitiesInRect` | Return the enitities inside the given rectangle<br><sub>Arguments: `rectangle: Rectangle`</sub> |  |
| `GetEntityById` | Get entity by entity id<br><sub>Arguments: `id: EntityId` · Returns: `Entity`</sub> |  |
| `GetFocusArmy` | Returns: `integer` |  |
| `GetGameTick` | Get the current game time in ticks. The game time is the simulation time, that stops when the game is paused.<br><sub>Returns: `integer`</sub> |  |
| `GetGameTimeSeconds` | Get the current game time in seconds. The game time is the simulation time, that stops when the game is paused.<br><sub>Returns: `number`</sub> |  |
| `GetMapSize` | Returns: `sizeX: number`, `sizeZ: number` |  |
| `GetMouseWorldPos` | Returns: `vector` |  |
| `GetReclaimablesInRect` | Return the reclamable things inside the given rectangle<br><sub>Arguments: `rectangle: Rectangle` · Returns: `ReclaimObject[] \| nil`</sub> |  |
| `GetSurfaceHeight` | Arguments: `x: number`, `z: number` · Returns: `number` |  |
| `GetSystemTimeSecondsOnlyForProfileUse` | Returns System time in seconds<br><sub>Returns: `number`</sub> |  |
| `GetTerrainHeight` | Arguments: `x: number`, `z: number` · Returns: `number` |  |
| `GetTerrainType` | Arguments: `x: number`, `z: number` · Returns: `TerrainType` |  |
| `GetTerrainTypeOffset` | Arguments: `x`, `z` · Returns: `number` |  |
| `GetTimeForProfile` | (OriginTime) |  |
| `GetUnitBlueprintByName` | Arguments: `bpName: string` · Returns: `UnitBlueprint` |  |
| `GetUnitById` | Get entity by entity id<br><sub>Arguments: `id: EntityId` · Returns: `UserUnit \| Unit`</sub> |  |
| `GetUnitsInRect` | Return the units inside the given rectangle<br><sub>Arguments: `rectangle: Rectangle` · Returns: `Unit[] \| nil`</sub> |  |
| `HasLocalizedVO` | Arguments: `language: Language` |  |
| `InitializeArmyAI` | Army<br><sub>Arguments: `army: string`</sub> |  |
| `IsAlly` | Arguments: `army1: Army`, `army2: Army` · Returns: `boolean` |  |
| `IsBlip` | Arguments: `object: Object` · Returns: `boolean` |  |
| `IsCollisionBeam` | Arguments: `object: Object` · Returns: `boolean` |  |
| `IsCommandDone` | IsCommandDone<br><sub>Arguments: `cmd: SimCommand` · Returns: `boolean`</sub> |  |
| `IsEnemy` | Arguments: `army1: Army`, `army2: Army` · Returns: `boolean` |  |
| `IsEntity` | Arguments: `object: Object` · Returns: `boolean` |  |
| `IsGameOver` | Return true if the game is over (i.e. EndGame() has been called).<br><sub>Returns: `boolean`</sub> |  |
| `IsNeutral` | Arguments: `army1: Army`, `army2: Army` · Returns: `boolean` |  |
| `IsProjectile` | Arguments: `object: Object` · Returns: `boolean` |  |
| `IsProp` | Arguments: `object: Object` · Returns: `boolean` |  |
| `IssueAggressiveMove` | IssueAggressiveMove<br><sub>Arguments: `units: Unit[]`, `target: Unit \| Vector \| Prop \| Blip` · Returns: `SimCommand`</sub> |  |
| `IssueAttack` | IssueAttack<br><sub>Arguments: `units: Unit[]`, `target: Unit \| Vector \| Prop \| Blip` · Returns: `SimCommand`</sub> |  |
| `IssueBuildFactory` | IssueBuildFactory<br><sub>Arguments: `units: Unit[]`, `blueprintID: string`, `count: number` · Returns: `SimCommand`</sub> |  |
| `IssueBuildMobile` | IssueBuildMobile<br><sub>Arguments: `units: Unit[]`, `position: Vector`, `blueprintID: string`, `table: number[]`</sub> |  |
| `IssueCapture` | IssueCapture<br><sub>Arguments: `units: Unit[]`, `target: Unit` · Returns: `SimCommand`</sub> |  |
| `IssueClearCommands` | IssueClearCommands<br><sub>Arguments: `units: Unit[]` · Returns: `SimCommand`</sub> |  |
| `IssueClearFactoryCommands` | IssueClearFactoryCommands<br><sub>Arguments: `factories: Unit[]` · Returns: `SimCommand`</sub> |  |
| `IssueDestroySelf` | IssueDestroySelf<br><sub>Arguments: `units: Unit[]` · Returns: `SimCommand`</sub> |  |
| `IssueDive` | IssueDive<br><sub>Arguments: `units: Unit[]` · Returns: `SimCommand`</sub> |  |
| `IssueFactoryAssist` | IssueFactoryAssist<br><sub>Arguments: `units: Unit[]`, `target: Unit` · Returns: `SimCommand`</sub> |  |
| `IssueFactoryRallyPoint` | IssueFactoryRallyPoint<br><sub>Arguments: `units: Unit[]`, `position: Vector` · Returns: `SimCommand`</sub> |  |
| `IssueFerry` | IssueFerry<br><sub>Arguments: `units: Unit[]`, `position: Vector` · Returns: `SimCommand`</sub> |  |
| `IssueFormAggressiveMove` | IssueFormAggressiveMove<br><sub>Arguments: `units`, `position`, `formation`, `degrees`</sub> |  |
| `IssueFormAttack` | IssueFormAttack<br><sub>Arguments: `units`, `target`, `formation`, `degrees`</sub> |  |
| `IssueFormMove` | IssueFormMove<br><sub>Arguments: `units`, `position`, `formation`, `degrees`</sub> |  |
| `IssueFormPatrol` | IssueFormPatrol<br><sub>Arguments: `units`, `position`, `formation`, `degrees`</sub> |  |
| `IssueGuard` | IssueGuard<br><sub>Arguments: `units: Unit[]`, `target: Unit \| Vector` · Returns: `SimCommand`</sub> |  |
| `IssueKillSelf` | IssueKillSelf<br><sub>Arguments: `units: Unit[]` · Returns: `SimCommand`</sub> |  |
| `IssueMove` | IssueMove<br><sub>Arguments: `units: Unit[]`, `position: Vector` · Returns: `SimCommand`</sub> |  |
| `IssueMoveOffFactory` | IssueMoveOffFactory<br><sub>Arguments: `units: Unit[]`, `position: Vector` · Returns: `SimCommand`</sub> |  |
| `IssueNuke` | IssueNuke<br><sub>Arguments: `units: Unit[]`, `position: Vector` · Returns: `SimCommand`</sub> |  |
| `IssueOverCharge` | IssueOverCharge<br><sub>Arguments: `units: Unit[]`, `target: Unit` · Returns: `SimCommand`</sub> |  |
| `IssuePatrol` | IssuePatrol<br><sub>Arguments: `units: Unit[]`, `position: Vector` · Returns: `SimCommand`</sub> |  |
| `IssuePause` | IssuePause<br><sub>Arguments: `units: Unit[]`</sub> |  |
| `IssueReclaim` | IssueReclaim<br><sub>Arguments: `units: Unit[]`, `target: ReclaimObject` · Returns: `SimCommand`</sub> |  |
| `IssueRepair` | IssueRepair<br><sub>Arguments: `units: Unit[]`, `target: Unit` · Returns: `SimCommand`</sub> |  |
| `IssueSacrifice` | IssueSacrifice<br><sub>Arguments: `tblUnits: Unit[]`, `target: Unit` · Returns: `SimCommand`</sub> |  |
| `IssueScript` | IssueScript<br><sub>Arguments: `tblUnits: Unit[]`, `order: Task` · Returns: `ScriptTask`</sub> |  |
| `IssueSiloBuildNuke` | IssueSiloBuildNuke<br><sub>Arguments: `units: Unit[]` · Returns: `SimCommand`</sub> |  |
| `IssueSiloBuildTactical` | IssueSiloBuildTactical<br><sub>Arguments: `units: Unit[]` · Returns: `SimCommand`</sub> |  |
| `IssueStop` | IssueStop<br><sub>Arguments: `units: Unit[]`</sub> |  |
| `IssueTactical` | IssueTactical<br><sub>Arguments: `units: Unit[]`, `target: Unit \| Vector` · Returns: `SimCommand`</sub> |  |
| `IssueTeleport` | IssueTeleport<br><sub>Arguments: `units: Unit[]`, `position: Vector` · Returns: `SimCommand`</sub> |  |
| `IssueTeleportToBeacon` | IssueTeleportToBeacon<br><sub>Arguments: `units: Unit[]`, `beacon: unknown` · Returns: `SimCommand`</sub> |  |
| `IssueTransportLoad` | IssueTransportLoad<br><sub>Arguments: `units: Unit[]`, `transport: Unit` · Returns: `SimCommand`</sub> |  |
| `IssueTransportUnload` | IssueTransportUnload<br><sub>Arguments: `units: Unit[]`, `position: Vector` · Returns: `SimCommand`</sub> |  |
| `IssueTransportUnloadSpecific` | IssueTransportUnloadSpecific<br><sub>Arguments: `units: Unit[]`, `category: EntityCategory`, `position: Vector` · Returns: `SimCommand`</sub> |  |
| `IssueUpgrade` | IssueUpgrade<br><sub>Arguments: `units: Unit[]`, `blueprintID: string` · Returns: `SimCommand`</sub> |  |
| `IsUnit` | Arguments: `object: Object` · Returns: `boolean` |  |
| `ListArmies` | Returns: `string[]` |  |
| `LUnitMove` | Arguments: `unit: Unit`, `target: Vector` |  |
| `LUnitMoveNear` | Arguments: `unit: Unit`, `target: Vector`, `range: number` |  |
| `MetaImpact` | Arguments: `instigator: Unit`, `location: Vector`, `maxRadius: number`, `amount: number`, `affectsCategory: EntityCategory` (optional), `damageFriendly: boolean` (optional) |  |
| `NotifyUpgrade` | Arguments: `from: Unit`, `to: Unit` |  |
| `OkayToMessWithArmy` | Return true if the current command source is authorized to mess with the given army. Or if cheats are enabled.<br><sub>Arguments: `army: Army` · Returns: `boolean`</sub> |  |
| `ParseEntityCategory` | Parse a string to generate a new entity category<br><sub>Arguments: `cat: UnparsedCategory` · Returns: `EntityCategory`</sub> |  |
| `PlayLoop` | Arguments: `manager: CSimSoundManager`, `sound: SoundHandle` · Returns: `SoundHandle` |  |
| `print` | Print a log message |  |
| `Random` | Arguments: `min: number`, `max: number` · Returns: `number` |  |
| `RemoveBuildRestriction` | Remove a category from the restricted list<br><sub>Arguments: `army: Army`, `category: EntityCategory`</sub> |  |
| `RemoveEconomyEvent` | Arguments: `unit: Unit`, `event: EconomyEvent` |  |
| [`ResetEnvironment`](lua/globals-simulation.md#resetenvironment) | Takes back everything SetEnvironment asked on this side. | 2026.12.005 |
| `SelectedUnit` | Returns the currently selected unit. For use at the lua console, so you can call Lua methods on a unit.<br><sub>Returns: `Unit`</sub> |  |
| `SessionIsReplay` | Return true iff the active session is a replay session.<br><sub>Returns: `boolean`</sub> |  |
| `SetAlliance` | SetAlliance(army1,army2,&lt;Neutral\|Enemy\|Ally&gt;<br><sub>Arguments: `army1: Army`, `army2: Army`, `alliance: AllianceType`</sub> |  |
| `SetAllianceOneWay` | SetAllianceOneWay(army1,army2,&lt;Neutral\|Enemy\|Ally&gt;<br><sub>Arguments: `army1: Army`, `army2: Army`, `alliance: AllianceType`</sub> |  |
| `SetAlliedVictory` | Arguments: `state: boolean` |  |
| `SetArmyAIPersonality` | Arguments: `army: Army`, `personality: AIPersonality` |  |
| `SetArmyColor` | Arguments: `army: Army`, `r: number`, `g: number`, `b: number` |  |
| `SetArmyColorIndex` | Arguments: `army: Army`, `color: number` |  |
| `SetArmyEconomy` | Army, mass, energy<br><sub>Arguments: `army: Army`, `mass: number`, `energy: number`</sub> |  |
| `SetArmyFactionIndex` | Arguments: `army: Army`, `index: Faction` |  |
| `SetArmyOutOfGame` | Indicate that the supplied army has been defeated.<br><sub>Arguments: `army: Army`</sub> |  |
| `SetArmyPlans` | Army, plans<br><sub>Arguments: `army: Army`, `plans: ArmyPlans`</sub> |  |
| `SetArmyShowScore` | SetArmyColor(army, bool) - determines if the user should be able to see the army score<br><sub>Arguments: `army: Army`, `show: boolean`</sub> |  |
| `SetArmyStart` | Army, x, z<br><sub>Arguments: `army: Army`, `x: number`, `z: number`</sub> |  |
| `SetArmyStatsSyncArmy` | Set the army index for which to sync army stats (-1 for none)<br><sub>Arguments: `army: Army`</sub> |  |
| `SetArmyUnitCap` | Army, unitCap<br><sub>Arguments: `army: Army`, `unitCap: number`</sub> |  |
| `SetCommandSource` | (targetArmyIndex, sourceHumanIndex, Set or Unset)<br><sub>Arguments: `targetArmyIndex: number`, `sourceHumanIndex: number`, `enable: boolean`</sub> |  |
| [`SetEnvironment`](lua/globals-simulation.md#setenvironment) | Asks for a time of day, weather, fog and exposure, laid over what was asked before: { time = { cycle, hour, dayMinutes, dayShare, nightLight, nightColor, duskColor }, weather = { kind, amount, ramp, programme, loopMinutes }, fog = { density, height, color, dawn, haze }, exposure = { bias, key } }. Visual only; the player's options decide what of it shows.<br><sub>Arguments: `environment: table`</sub> | 2026.12.005 |
| `SetFocusArmy` | Arguments: `armyIndex: number` |  |
| `SetIgnoreArmyUnitCap` | Army, flag<br><sub>Arguments: `army: Army`, `ignore: boolean`</sub> |  |
| `SetIgnorePlayableRect` | Army, flag<br><sub>Arguments: `army: Army`, `ignore: boolean`</sub> |  |
| [`SetLight`](lua/globals-simulation.md#setlight) | Arguments: `id: number`, `r: number`, `g: number`, `b: number`, `radius: number`, `intensity: number` · Returns: `ok: boolean` | 2026.12.001 |
| [`SetLightOffset`](lua/globals-simulation.md#setlightoffset) | Arguments: `id: number`, `x: number`, `y: number`, `z: number` · Returns: `ok: boolean` | 2026.12.001 |
| [`SetLightPosition`](lua/globals-simulation.md#setlightposition) | Arguments: `id: number`, `x: number`, `y: number`, `z: number` · Returns: `ok: boolean` | 2026.12.001 |
| [`SetLightSpot`](lua/globals-simulation.md#setlightspot) | Arguments: `id: number`, `dx: number`, `dy: number`, `dz: number`, `coneDegrees: number` · Returns: `ok: boolean` | 2026.12.001 |
| `SetNavigatorPersonalPosMaxDistance` |  |  |
| `SetPlayableRect` | Arguments: `minX: number`, `minZ: number`, `maxX: number`, `maxZ: number` |  |
| `SetTerrainType` | Arguments: `x: number`, `z: number`, `type: TerrainType` |  |
| `SetTerrainTypeRect` | SetTerrainType(rect,type)<br><sub>Arguments: `rect: Rectangle`, `type: TerrainType`</sub> |  |
| `ShouldCreateInitialArmyUnits` | Returns: `createInitial: boolean` |  |
| `SimConExecute` | Perform a console command<br><sub>Arguments: `command: string`</sub> |  |
| `SplitProp` | Split a prop into multiple child props, one per bone; returns all the created props<br><sub>Arguments: `original: Prop`, `blueprintId: string` · Returns: `Prop[]`</sub> |  |
| `StopLoop` | Arguments: `manager: CSimSoundManager`, `handle: SoundHandle` |  |
| `SubmitXMLArmyStats` | Request that we submit xml army stats to gpg.net. |  |
| `TryCopyPose` | Arguments: `unitFrom: Unit`, `entityTo: Prop`, `copyWorldTransform: boolean` |  |
| `Warp` | Arguments: `object: Object`, `location: Vector`, `orientation: Quaternion` (optional) |  |

## `_` functions

| Function | Help | Added |
|---|---|---|
| `_c_CreateEntity` | Arguments: `entity: Entity`, `spec: EntitySpec` |  |
| `_c_CreateShield` | Arguments: `shield: Shield`, `spec: UnitBlueprintDefenseShield` |  |

## CAiAttackerImpl

| Function | Help | Added |
|---|---|---|
| `CAiAttackerImpl:AttackerWeaponsBusy` | Returns if the attacker has any weapon that is currently attacking any enemies<br><sub>Returns: `boolean`</sub> |  |
| `CAiAttackerImpl:CanAttackTarget` | Loop through the weapons to see if the target can be attacked<br><sub>Arguments: `target: AITarget` · Returns: `boolean`</sub> |  |
| `CAiAttackerImpl:FindBestEnemy` | Find the best enemy target for a weapon<br><sub>Arguments: `range: number` · Returns: `Entity \| Unit`</sub> |  |
| `CAiAttackerImpl:ForceEngage` | Force to engage enemy target |  |
| `CAiAttackerImpl:GetDesiredTarget` | Get the desired target<br><sub>Returns: `AITarget`</sub> |  |
| `CAiAttackerImpl:GetMaxWeaponRange` | Loop through the weapons to find the weapon with the longest range that is not manual fire<br><sub>Returns: `number`</sub> |  |
| `CAiAttackerImpl:GetPrimaryWeapon` | Loop through the weapons to find our primary weapon<br><sub>Returns: `number`</sub> |  |
| `CAiAttackerImpl:GetTargetWeapon` | Loop through the weapons to find one that we can use to attack target<br><sub>Arguments: `target: AITarget` · Returns: `Unit`</sub> |  |
| `CAiAttackerImpl:GetUnit` | Returns the unit this attacker is bound to.<br><sub>Returns: `Unit`</sub> |  |
| `CAiAttackerImpl:GetWeaponCount` | Return the count of weapons<br><sub>Returns: `number`</sub> |  |
| `CAiAttackerImpl:HasSlavedTarget` | Check if the attack has a slaved weapon that currently has a target<br><sub>Returns: `boolean`</sub> |  |
| `CAiAttackerImpl:IsTargetExempt` | Check if the target is exempt from being attacked<br><sub>Returns: `boolean`</sub> |  |
| `CAiAttackerImpl:IsTooClose` | Check if the target is too close to our weapons<br><sub>Returns: `boolean`</sub> |  |
| `CAiAttackerImpl:IsWithinAttackRange` | Check if the target is within any weapon range<br><sub>Arguments: `weaponIndex: number`, `target: AITarget \| Vector` · Returns: `boolean`</sub> |  |
| `CAiAttackerImpl:ResetReportingState` | Reset reporting state |  |
| `CAiAttackerImpl:SetDesiredTarget` | Set the desired target<br><sub>Arguments: `target: AITarget`</sub> |  |
| `CAiAttackerImpl:Stop` | Stop the attacker |  |

## CAiBrain

| Function | Help | Added |
|---|---|---|
| `CAiBrain:AddArmyStat` | Arguments: `statname`, `val` |  |
| `CAiBrain:AssignThreatAtPosition` | Adds `threatValue` to the influence cell containing `position`, then re-derives the matching decay lane. `decayRate` is clamped to `[0, 1]` and defaults to `-1` (binary substitutes 0.01)<br><sub>Arguments: `position: Vector`, `threat: number`, `decay: number`, `threatType: BrainThreatType`</sub> |  |
| `CAiBrain:AssignUnitsToPlatoon` | Moves every unit from `unitTable` into the named platoon's `squadClass` squad (creating the squad if it doesn't exist), removing them from any other platoon they currently belong to<br><sub>Arguments: `platoon: moho.platoon_methods \| string`, `unit: Unit`, `squad: PlatoonSquads`, `formation: UnitFormations`</sub> |  |
| `CAiBrain:BuildPlatoon` | Issues build commands for each `(blueprintId, ?, baseCount)` row, multiplied by `countMultiplier`, rotating across `builderTable` builders<br><sub>Arguments: `template: table`, `factories: Unit[]`, `count: number`</sub> |  |
| `CAiBrain:BuildStructure` | Arguments: `builder: Unit`, `blueprintID: UnitId`, `buildLocation: Vector`, `buildRelative: boolean` (optional) |  |
| `CAiBrain:BuildUnit` | Arguments: `builder: Unit`, `unitToBuild: UnitId`, `count: number` |  |
| `CAiBrain:CanBuildPlatoon` | Returns either nil (cannot build) or a table of concrete factory units that can collectively build every row of the template; optionally restricted to `suggestedFactories`<br><sub>Arguments: `template: table`, `factories: table` · Returns: `tblUnits: table`</sub> |  |
| `CAiBrain:CanBuildStructureAt` | Arguments: `blueprintID: string`, `location: Vector` · Returns: `boolean` |  |
| `CAiBrain:CheckBlockingTerrain` | Arguments: `attackPosition: Vector`, `targetPosition: Vector`, `arcType: BrainArcType` |  |
| `CAiBrain:CreateResourceBuildingNearest` | Arguments: `blueprintID: string`, `posX: number`, `posY: number` · Returns: `Unit?` |  |
| `CAiBrain:CreateUnitNearSpot` | Arguments: `blueprintID: string`, `posX: number`, `posY: number` · Returns: `Unit?` |  |
| `CAiBrain:DecideWhatToBuild` | Arguments: `builder: Unit`, `buildingType: string`, `buildingTemplate: table` |  |
| `CAiBrain:DisbandPlatoon` | Arguments: `platoon: Platoon` |  |
| `CAiBrain:DisbandPlatoonUniquelyNamed` | Arguments: `name: string` |  |
| `CAiBrain:FindClosestArmyWithBase` | Returns the brain of the closest army (filtered by alliance with this brain) that owns at least one structure, or nil |  |
| `CAiBrain:FindPlaceToBuild` | Arguments: `type: string`, `structureName: FileName`, `buildingTypes: BuildingTemplate[]`, `relative: boolean`, `builder: Unit`, `optIgnoreAlliance: AllianceType` (optional), `optOverridePosX: number` (optional), `optOverridePosZ: number` (optional), `optIgnoreThreatOver: integer` (optional) · Returns: `location: Vector2` |  |
| `CAiBrain:FindUnit` | Return an unit that matches the unit name (can specify idle or not)<br><sub>Arguments: `category: EntityCategory`, `needToBeIdle: boolean` · Returns: `Unit?`</sub> |  |
| `CAiBrain:FindUnitToUpgrade` | Return a unit and it's upgrade blueprint<br><sub>Arguments: `upgradeList: UnitUpgradeTemplates` · Returns: `any`</sub> |  |
| `CAiBrain:FindUpgradeBP` | Return an upgrade blueprint for the unit passed in<br><sub>Arguments: `unitName: UnitId`, `upgradeList: table` · Returns: `UnitId`</sub> |  |
| `CAiBrain:GetArmyIndex` | Returns the ArmyIndex of the army represented by this brain<br><sub>Returns: `integer`</sub> |  |
| `CAiBrain:GetArmyStartPos` | Returns: `Xcoordinate: number`, `Zcoordinate: number` |  |
| `CAiBrain:GetArmyStat` | Arguments: `statName: AIBrainBlueprintStatEconomy`, `defaultValue: number \| string \| table` |  |
| `CAiBrain:GetAttackVectors` | Takes no arguments |  |
| `CAiBrain:GetAvailableFactories` | Returns a Lua table of live non-busy factory units owned by this brain, optionally filtered by XZ distance to a reference world position<br><sub>Arguments: `location: table` (optional), `radius: number` (optional) · Returns: `FactoryUnit[]`</sub> |  |
| `CAiBrain:GetBlueprintStat` | Return a blueprint stat filtered by category<br><sub>Arguments: `statName: AIBrainBlueprintStatUnits \| AIBrainBlueprintStatEnemies \| AIBrainBlueprintStatEconomy \| AIBrainBlueprintStatDamage`, `category: EntityCategory` · Returns: `number`</sub> |  |
| `CAiBrain:GetCurrentEnemy` | Return this brain's current enemy<br><sub>Returns: `number`</sub> |  |
| `CAiBrain:GetCurrentUnits` | Return how many units of the given categories exist<br><sub>Arguments: `category: EntityCategory` · Returns: `number`</sub> |  |
| `CAiBrain:GetEconomyIncome` | Arguments: `resource: 'ENERGY' \| 'MASS'` · Returns: `number` |  |
| `CAiBrain:GetEconomyRequested` | Arguments: `resource: 'ENERGY' \| 'MASS'` · Returns: `number` |  |
| `CAiBrain:GetEconomyStored` | Arguments: `resource: 'ENERGY' \| 'MASS'` · Returns: `number` |  |
| `CAiBrain:GetEconomyStoredRatio` | Arguments: `resource: 'ENERGY' \| 'MASS'` · Returns: `number` |  |
| `CAiBrain:GetEconomyTrend` | Arguments: `resource: 'ENERGY' \| 'MASS'` · Returns: `number` |  |
| `CAiBrain:GetEconomyUsage` | Arguments: `resource: 'ENERGY' \| 'MASS'` · Returns: `number` |  |
| `CAiBrain:GetFactionIndex` | Returns the faction of the army represented by this brain<br><sub>Returns: `number`</sub> |  |
| `CAiBrain:GetHighestThreatPosition` | Returns `(position, threat)` for the cell with the highest threat across this brain's influence map. Ties are broken by closeness to the army start position<br><sub>Arguments: `ring`, `restriction: boolean`, `threatType: BrainThreatType` (optional), `armyIndex: number` (optional) · Returns: `Vector`, `number`</sub> |  |
| `CAiBrain:GetListOfUnits` | Arguments: `category: EntityCategory`, `needToBeIdle: boolean`, `requireBuilt: boolean` · Returns: `Unit[]` |  |
| `CAiBrain:GetMapWaterRatio` | Returns: `number` |  |
| `CAiBrain:GetNoRushTicks` | Returns: `number` |  |
| `CAiBrain:GetNumPlatoonsTemplateNamed` | GetNumPlatoonsTemplateNamed<br><sub>Returns: `number`</sub> |  |
| `CAiBrain:GetNumPlatoonsWithAI` | GetNumPlatoonsWithAI<br><sub>Returns: `number`</sub> |  |
| `CAiBrain:GetNumUnitsAroundPoint` | Arguments: `category: EntityCategory`, `position: Vector`, `radius: number`, `alliance: AllianceStatus` · Returns: `number` |  |
| `CAiBrain:GetPersonality` | Return the personality for this brain to use<br><sub>Returns: `AIPersonality`</sub> |  |
| `CAiBrain:GetPlatoonsList` | Returns: `Platoon[]` |  |
| `CAiBrain:GetPlatoonUniquelyNamed` | Arguments: `name: string` · Returns: `Platoon` |  |
| `CAiBrain:GetThreatAtPosition` | Samples the army influence map around `position` (as cell coordinates) and returns the aggregate threat value for the given threat type, optionally filtered to one army<br><sub>Arguments: `position: Vector`, `radius: number`, `restriction: boolean`, `threatType: BrainThreatType` (optional), `armyIndex: number` (optional) · Returns: `number`</sub> |  |
| `CAiBrain:GetThreatBetweenPositions` | Samples threat along a grid-aligned path between two world positions and returns the aggregated value<br><sub>Arguments: `position: Vector`, `position2: Vector`, `restriction: boolean`, `threatType: BrainThreatType`, `armyIndex: number` (optional) · Returns: `number`</sub> |  |
| `CAiBrain:GetThreatsAroundPosition` | Arguments: `position: Vector`, `radius: number`, `restriction: boolean`, `threatType: BrainThreatType`, `armyIndex: number` (optional) · Returns: `BrainPositionThreat[]` |  |
| `CAiBrain:GetUnitBlueprint` | Arguments: `bpName: string` · Returns: `UnitBlueprint` |  |
| `CAiBrain:GetUnitsAroundPoint` | Arguments: `category: EntityCategory`, `position: Vector`, `radius: number`, `alliance: AllianceType` (optional) · Returns: `Unit[]` |  |
| `CAiBrain:GiveResource` | Arguments: `type: 'ENERGY' \| 'MASS'`, `amount: number` |  |
| `CAiBrain:GiveStorage` | Arguments: `type: 'ENERGY' \| 'MASS'`, `amount: number` |  |
| `CAiBrain:IsAnyEngineerBuilding` | Arguments: `category: EntityCategory` · Returns: `boolean` |  |
| `CAiBrain:IsOpponentAIRunning` | Returns true if opponent AI should be running<br><sub>Returns: `boolean`</sub> |  |
| `CAiBrain:MakePlatoon` | Creates a platoon from a (name, plan) pair of strings, or builds a multi-squad platoon from a table of {platoonName, planName, [bp, ?, count, squadClass, squadName]...} entries<br><sub>Arguments: `name: string`, `aiPlan: string` · Returns: `Platoon`</sub> |  |
| `CAiBrain:NumCurrentlyBuilding` | Arguments: `entityCategoryOfBuildee: EntityCategory`, `entityCategoryOfBuilder: EntityCategory` · Returns: `number` |  |
| `CAiBrain:PickBestAttackVector` | Arguments: `platoon: Platoon`, `squad: PlatoonSquads`, `alliance: AllianceType`, `category: EntityCategory`, `compareType: any` · Returns: `Vector` |  |
| `CAiBrain:PlatoonExists` | Arguments: `platoon: Platoon` · Returns: `boolean` |  |
| `CAiBrain:RemoveArmyStatsTrigger` | Remove an army stats trigger<br><sub>Arguments: `statName: AIBrainBlueprintStatUnits \| AIBrainBlueprintStatEnemies \| AIBrainBlueprintStatEconomy \| AIBrainBlueprintStatDamage`, `triggerName: string`</sub> |  |
| `CAiBrain:SetArmyStat` | Arguments: `statName: AIBrainBlueprintStatUnits \| AIBrainBlueprintStatEnemies \| AIBrainBlueprintStatEconomy \| AIBrainBlueprintStatDamage`, `value: number` |  |
| `CAiBrain:SetArmyStatsTrigger` | Sets an army stat trigger<br><sub>Arguments: `statName: AIBrainBlueprintStatUnits \| AIBrainBlueprintStatEnemies \| AIBrainBlueprintStatEconomy \| AIBrainBlueprintStatDamage`, `triggerName: string`, `compareType: ComparatorString`, `value: number`, `category: EntityCategory` (optional)</sub> |  |
| `CAiBrain:SetCurrentEnemy` | Set the current enemy for this brain to attack<br><sub>Arguments: `armyIndex: Army`</sub> |  |
| `CAiBrain:SetCurrentPlan` | Set the current plan for this brain to run |  |
| `CAiBrain:SetGreaterOf` | Arguments: `statname`, `val` |  |
| `CAiBrain:SetResourceSharing` | Arguments: `bool: boolean` |  |
| `CAiBrain:SetUpAttackVectorsToArmy` | Arguments: `category` |  |
| `CAiBrain:TakeResource` | Arguments: `type: 'ENERGY' \| 'MASS'`, `amount: number` · Returns: `number` |  |

## CAimManipulator

| Function | Help | Added |
|---|---|---|
| `CAimManipulator:GetHeadingPitch` | Returns: `number`, `number` |  |
| `CAimManipulator:OnTarget` | Takes no arguments |  |
| `CAimManipulator:SetAimHeadingOffset` | Arguments: `offset: Vector` |  |
| `CAimManipulator:SetEnabled` | Arguments: `enabled: boolean` |  |
| `CAimManipulator:SetFiringArc` | Arguments: `minHeading: number`, `maxHeading: number`, `headingMaxSlew: number`, `minPitch: number`, `maxPitch: number`, `pitchMaxSlew: number` |  |
| `CAimManipulator:SetHeadingPitch` | Arguments: `heading: number`, `pitch: number` |  |
| `CAimManipulator:SetResetPoseTime` | Arguments: `resetTime: number` |  |

## CAiNavigatorImpl

| Function | Help | Added |
|---|---|---|
| `CAiNavigatorImpl:AbortMove` | Abort the current move and put the navigator back to an idle state |  |
| `CAiNavigatorImpl:AtGoal` |  |  |
| `CAiNavigatorImpl:BroadcastResumeTaskEvent` | Broadcast event to resume any listening task that is currently suspended |  |
| `CAiNavigatorImpl:CanPathToGoal` |  |  |
| `CAiNavigatorImpl:FollowingLeader` |  |  |
| `CAiNavigatorImpl:GetCurrentTargetPos` | This returns the current navigator target position for the unit |  |
| `CAiNavigatorImpl:GetGoalPos` | This returns the current goal position of our navigator |  |
| `CAiNavigatorImpl:GetStatus` |  |  |
| `CAiNavigatorImpl:HasGoodPath` |  |  |
| `CAiNavigatorImpl:IgnoreFormation` |  |  |
| `CAiNavigatorImpl:IsIgnorningFormation` |  |  |
| `CAiNavigatorImpl:SetDestUnit` | Set the navigator's destination as another unit (chase/follow) |  |
| `CAiNavigatorImpl:SetGoal` | Set the navigator's destination as a particular position |  |
| `CAiNavigatorImpl:SetSpeedThroughGoal` | Set flag in navigator so the unit will know whether to stop at final goal or speed through it. This would be set to True during a patrol or a series of waypoints in a complex path. |  |

## CAiPersonality

| Function | Help | Added |
|---|---|---|
| `CAiPersonality:AdjustDelay` | Arguments: `a: number`, `b: number` |  |
| `CAiPersonality:GetAirUnitsEmphasis` | Takes no arguments |  |
| `CAiPersonality:GetArmySize` | Takes no arguments |  |
| `CAiPersonality:GetAttackFrequency` | Takes no arguments |  |
| `CAiPersonality:GetBotUnitsEmphasis` | Takes no arguments |  |
| `CAiPersonality:GetChatFrequency` | Takes no arguments |  |
| `CAiPersonality:GetChatPersonality` | Takes no arguments |  |
| `CAiPersonality:GetCoordinatedAttacks` | Takes no arguments |  |
| `CAiPersonality:GetCounterForces` | Takes no arguments |  |
| `CAiPersonality:GetDefenseDriven` | Takes no arguments |  |
| `CAiPersonality:GetDifficulty` | Takes no arguments |  |
| `CAiPersonality:GetDirectDamageEmphasis` | Takes no arguments |  |
| `CAiPersonality:GetEconomyDriven` | Takes no arguments |  |
| `CAiPersonality:GetExpansionDriven` | Takes no arguments |  |
| `CAiPersonality:GetFactoryTycoon` | Takes no arguments |  |
| `CAiPersonality:GetFavouriteStructures` | Takes no arguments |  |
| `CAiPersonality:GetFavouriteUnits` | Takes no arguments |  |
| `CAiPersonality:GetFormationUse` | Takes no arguments |  |
| `CAiPersonality:GetInDirectDamageEmphasis` | Takes no arguments |  |
| `CAiPersonality:GetIntelBuildingTycoon` | Takes no arguments |  |
| `CAiPersonality:GetIntelGathering` | Takes no arguments |  |
| `CAiPersonality:GetPersonalityName` | Takes no arguments |  |
| `CAiPersonality:GetPlatoonSize` | Returns: `integer` |  |
| `CAiPersonality:GetQuittingTendency` | Takes no arguments |  |
| `CAiPersonality:GetRepeatAttackFrequency` | Takes no arguments |  |
| `CAiPersonality:GetSeaUnitsEmphasis` | Takes no arguments |  |
| `CAiPersonality:GetSpecialtyForcesEmphasis` | Takes no arguments |  |
| `CAiPersonality:GetSuperWeaponTendency` | Takes no arguments |  |
| `CAiPersonality:GetSupportUnitsEmphasis` | Takes no arguments |  |
| `CAiPersonality:GetSurvivalEmphasis` | Takes no arguments |  |
| `CAiPersonality:GetTankUnitsEmphasis` | Takes no arguments |  |
| `CAiPersonality:GetTargetSpread` | Takes no arguments |  |
| `CAiPersonality:GetTeamSupport` | Takes no arguments |  |
| `CAiPersonality:GetTechAdvancement` | Takes no arguments |  |
| `CAiPersonality:GetUpgradesDriven` | Takes no arguments |  |

## CAnimationManipulator

| Function | Help | Added |
|---|---|---|
| `CAnimationManipulator:GetAnimationDuration` | Returns: `number` |  |
| `CAnimationManipulator:GetAnimationFraction` | Takes no arguments |  |
| `CAnimationManipulator:GetAnimationTime` | Takes no arguments |  |
| `CAnimationManipulator:GetRate` | Takes no arguments |  |
| `CAnimationManipulator:PlayAnim` | Arguments: `animName: FileName`, `looping: boolean` (optional) |  |
| `CAnimationManipulator:SetAnimationFraction` | Arguments: `fraction` |  |
| `CAnimationManipulator:SetAnimationTime` | Arguments: `fraction` |  |
| `CAnimationManipulator:SetBoneEnabled` | Arguments: `bone`, `value`, `include_decscendants` |  |
| `CAnimationManipulator:SetDirectionalAnim` | Arguments: `bool` |  |
| `CAnimationManipulator:SetDisableOnSignal` | Arguments: `bool` |  |
| `CAnimationManipulator:SetOverwriteMode` | Arguments: `bool` |  |
| `CAnimationManipulator:SetRate` | Set the relative rate at which this anim plays; 1.0 is normal speed. Rate can be negative to play backwards or 0 to pause.<br><sub>Arguments: `rate`</sub> |  |

## CBoneEntityManipulator

| Function | Help | Added |
|---|---|---|
| `CBoneEntityManipulator:SetPivot` | Set the pivot point of the attached bone<br><sub>Arguments: `x: number`, `y: number`, `z: number`</sub> |  |

## CBuilderArmManipulator

| Function | Help | Added |
|---|---|---|
| `CBuilderArmManipulator:GetHeadingPitch` | CBuilderArmManipulator:GetHeading()<br><sub>Returns: `number`</sub> |  |
| `CBuilderArmManipulator:SetAimingArc` | Arguments: `minHeading: number`, `maxHeading: number`, `headingMaxSlew: number`, `minPitch: number`, `maxPitch: number`, `pitchMaxSlew: number` |  |
| `CBuilderArmManipulator:SetHeadingPitch` | Arguments: `heading: number`, `pitch: number` |  |

## CCollisionManipulator

| Function | Help | Added |
|---|---|---|
| `CCollisionManipulator:Disable` | Fixme: this should just use base manipulator enable/disable |  |
| `CCollisionManipulator:Enable` | Fixme: this should just use base manipulator enable/disable |  |
| `CCollisionManipulator:EnableTerrainCheck` | Make manipulator check for terrain height intersection |  |
| `CCollisionManipulator:WatchBone` | Add the given bone to those watched by this manipulator<br><sub>Arguments: `bone`</sub> |  |

## CDamage

| Function | Help | Added |
|---|---|---|
| `CDamage:GetInstigator` | Returns: `Entity \| Projectile \| Prop \| Unit` |  |
| `CDamage:GetTarget` | Takes no arguments |  |
| `CDamage:SetInstigator` | Arguments: `instigator: Unit` |  |
| `CDamage:SetTarget` | Arguments: `target: Entity \| Projectile \| Prop \| Unit` |  |

## CDecalHandle

| Function | Help | Added |
|---|---|---|
| `CDecalHandle:Destroy` | Takes no arguments |  |

## CollisionBeamEntity

| Function | Help | Added |
|---|---|---|
| `CollisionBeamEntity:__init` | Beam = CreateCollisionBeam(spec) spec is a table with the following fields defined: spec.Weapon = &lt;weapon to attach to&gt; spec.OtherBone = &lt;bone of weapon's unit to attach to&gt; spec.CollisionCheckInterval = &lt;interval in ticks&gt; spec.BeamBone = &lt;which end of beam to attach&gt;<br><sub>Arguments: `spec: CollisionBeamSpec` · Returns: `moho.CollisionBeamEntity`</sub> |  |
| `CollisionBeamEntity:Disable` | Takes no arguments |  |
| `CollisionBeamEntity:Enable` | Takes no arguments |  |
| `CollisionBeamEntity:GetLauncher` | Returns: `Unit` |  |
| `CollisionBeamEntity:IsEnabled` | Returns: `boolean` |  |
| `CollisionBeamEntity:SetBeamFx` | Set an emitter to be controlled by this beam. Its length parameter will be set from the beam entity's collision distance.<br><sub>Arguments: `beamEmitter: moho.IEffect`, `checkCollision: boolean`</sub> |  |

## CPlatoon

| Function | Help | Added |
|---|---|---|
| `CPlatoon:AggressiveMoveToLocation` | Arguments: `position: Vector`, `squad: PlatoonSquadType` (optional) · Returns: `PlatoonCommand` |  |
| `CPlatoon:AttackTarget` | Arguments: `target: Unit`, `squad: PlatoonSquadType` (optional) · Returns: `PlatoonCommand` |  |
| `CPlatoon:CalculatePlatoonThreat` | Arguments: `threatType: BrainThreatType`, `category: EntityCategory` · Returns: `number` |  |
| `CPlatoon:CalculatePlatoonThreatAroundPosition` | Arguments: `threatType: BrainThreatType`, `category: EntityCategory`, `position: Vector`, `radius: number` · Returns: `number` |  |
| `CPlatoon:CanAttackTarget` | Arguments: `squad: PlatoonSquadType`, `target: Unit` · Returns: `boolean` |  |
| `CPlatoon:CanConsiderFormingPlatoon` | Returns: `boolean` |  |
| `CPlatoon:CanFormPlatoon` | Arguments: `template: table`, `multiplier: integer`, `location: Vector` (optional), `radius: number` (optional) · Returns: `boolean` |  |
| `CPlatoon:Destroy` | Takes no arguments |  |
| `CPlatoon:DisbandOnIdle` | Returns: `PlatoonCommand` |  |
| `CPlatoon:FerryToLocation` | Arguments: `position: Vector` |  |
| `CPlatoon:FindClosestUnit` | Arguments: `squad: PlatoonSquadType`, `alliance: AllianceType`, `canAttack: boolean`, `category: EntityCategory` · Returns: `Unit` |  |
| `CPlatoon:FindClosestUnitToBase` | Takes no arguments |  |
| `CPlatoon:FindFurthestUnit` | Arguments: `squad: PlatoonSquadType`, `alliance: AllianceType`, `canAttack: boolean`, `category: EntityCategory` · Returns: `Unit` |  |
| `CPlatoon:FindHighestValueUnit` | Takes no arguments |  |
| `CPlatoon:FindPrioritizedUnit` | Arguments: `squad: PlatoonSquadType`, `alliance: AllianceType`, `canAttack: boolean`, `position: Vector`, `radius: number` · Returns: `Unit` |  |
| `CPlatoon:FormPlatoon` | Arguments: `template: table`, `multiplier: number`, `position: Vector` (optional), `radius: number` (optional) · Returns: `Platoon` |  |
| `CPlatoon:GetAIPlan` | Returns: `string` |  |
| `CPlatoon:GetBrain` | Returns: `AIBrain` |  |
| `CPlatoon:GetFactionIndex` | Returns: `number` |  |
| `CPlatoon:GetFerryBeacons` | Takes no arguments |  |
| `CPlatoon:GetPersonality` | Takes no arguments |  |
| `CPlatoon:GetPlatoonLifetimeStats` | Takes no arguments |  |
| `CPlatoon:GetPlatoonPosition` | Returns: `Vector?` |  |
| `CPlatoon:GetPlatoonUniqueName` | Takes no arguments |  |
| `CPlatoon:GetPlatoonUnits` | Returns: `Unit[]` |  |
| `CPlatoon:GetSquadPosition` | Arguments: `squad: PlatoonSquadType` · Returns: `Vector` |  |
| `CPlatoon:GetSquadUnits` | Arguments: `squad: PlatoonSquadType` · Returns: `Unit[]` |  |
| `CPlatoon:GuardTarget` | Arguments: `target: Unit`, `squad: PlatoonSquadType` (optional) · Returns: `PlatoonCommand` |  |
| `CPlatoon:IsAttacking` | Arguments: `squad: PlatoonSquadType` · Returns: `boolean` |  |
| `CPlatoon:IsCommandsActive` | Arguments: `command: PlatoonCommand` · Returns: `boolean` |  |
| `CPlatoon:IsFerrying` | Arguments: `squad: PlatoonSquadType` · Returns: `boolean` |  |
| `CPlatoon:IsMoving` | Arguments: `squad: PlatoonSquadType` · Returns: `boolean` |  |
| `CPlatoon:IsOpponentAIRunning` | Returns: `boolean` |  |
| `CPlatoon:IsPatrolling` | Arguments: `squad: PlatoonSquadType` · Returns: `boolean` |  |
| `CPlatoon:LoadUnits` | Arguments: `category: EntityCategory` · Returns: `PlatoonCommand` |  |
| `CPlatoon:MoveToLocation` | Arguments: `position: Vector`, `useTransports: boolean`, `squad: PlatoonSquadType` (optional) · Returns: `PlatoonCommand` |  |
| `CPlatoon:MoveToTarget` | Arguments: `target: Unit`, `useTransports: boolean`, `squad: PlatoonSquadType` (optional) · Returns: `PlatoonCommand` |  |
| `CPlatoon:Patrol` | Arguments: `position: Vector`, `squad: PlatoonSquadType` (optional) · Returns: `PlatoonCommand` |  |
| `CPlatoon:PlatoonCategoryCount` | Count how many units fit the specified category<br><sub>Arguments: `category: EntityCategory` · Returns: `number`</sub> |  |
| `CPlatoon:PlatoonCategoryCountAroundPosition` | Count how many units fit the specified category around a position<br><sub>Arguments: `category: EntityCategory`, `position: Vector`, `radius: number` · Returns: `number`</sub> |  |
| `CPlatoon:SetPlatoonFormationOverride` | Arguments: `formation: string` |  |
| `CPlatoon:SetPrioritizedTargetList` | Arguments: `squad: PlatoonSquadType`, `tblCategory: EntityCategory[]` |  |
| `CPlatoon:Stop` | Arguments: `squad: PlatoonSquadType` (optional) |  |
| `CPlatoon:SwitchAIPlan` | Takes no arguments |  |
| `CPlatoon:UniquelyNamePlatoon` | Arguments: `name: string` |  |
| `CPlatoon:UnloadAllAtLocation` | Arguments: `position: Vector` · Returns: `PlatoonCommand` |  |
| `CPlatoon:UnloadUnitsAtLocation` | Arguments: `category: EntityCategory`, `position: Vector` · Returns: `PlatoonCommand` |  |
| `CPlatoon:UseFerryBeacon` | Arguments: `category: EntityCategory`, `beacon: any` · Returns: `PlatoonCommand` |  |
| `CPlatoon:UseTeleporter` | Arguments: `gameObject: any`, `squad: PlatoonSquadType` |  |

## CRotateManipulator

| Function | Help | Added |
|---|---|---|
| `CRotateManipulator:ClearFollowBone` | Takes no arguments |  |
| `CRotateManipulator:ClearGoal` | Takes no arguments |  |
| `CRotateManipulator:GetCurrentAngle` | Returns: `number` |  |
| `CRotateManipulator:SetAccel` | Arguments: `degreesPerSecondSquared: number` |  |
| `CRotateManipulator:SetCurrentAngle` | Arguments: `angle: number` |  |
| `CRotateManipulator:SetFollowBone` | Arguments: `bone: Bone` |  |
| `CRotateManipulator:SetGoal` | Arguments: `degrees: number` |  |
| `CRotateManipulator:SetSpeed` | Arguments: `degreesPerSecond: number` |  |
| `CRotateManipulator:SetSpinDown` | Arguments: `spinDown: boolean` |  |
| `CRotateManipulator:SetTargetSpeed` | Arguments: `degreesPerSecond: number` |  |

## CSlaveManipulator

| Function | Help | Added |
|---|---|---|
| `CSlaveManipulator:SetMaxRate` | Takes no arguments |  |

## CSlideManipulator

| Function | Help | Added |
|---|---|---|
| `CSlideManipulator:BeenDestroyed` | Returns: `boolean` |  |
| `CSlideManipulator:SetAcceleration` | Arguments: `acc` |  |
| `CSlideManipulator:SetDeceleration` | Arguments: `dec` |  |
| `CSlideManipulator:SetGoal` | Arguments: `goal_x`, `goal_y`, `goal_z` |  |
| `CSlideManipulator:SetSpeed` | Arguments: `speed` |  |
| `CSlideManipulator:SetWorldUnits` | Arguments: `bool` |  |

## CThrustManipulator

| Function | Help | Added |
|---|---|---|
| `CThrustManipulator:SetThrustingParam` | Arguments: `xmax: number`, `xmin: number`, `ymax: number`, `ymin: number`, `zmax: number`, `zmin: number`, `turnMultiplier: number`, `turnSpeed: number` |  |

## CUnitScriptTask

| Function | Help | Added |
|---|---|---|
| `CUnitScriptTask:GetUnit` | Get the unit performing the task<br><sub>Returns: `Unit`</sub> |  |
| `CUnitScriptTask:SetAIResult` | Set the AI result, success or fail<br><sub>Arguments: `result`</sub> |  |

## Entity

| Function | Help | Added |
|---|---|---|
| `Entity:AddLocalImpulse` | Arguments: `Ix`, `Iy`, `Iz`, `Px`, `Py`, `Pz` |  |
| `Entity:AddManualScroller` | Arguments: `scrollSpeed1: number`, `scrollSpeed2: number` |  |
| `Entity:AddPingPongScroller` | Arguments: `ping1: any`, `pingSpeed1: any`, `pong1: any`, `pongSpeed1: any`, `ping2: any`, `pingSpeed2: any`, `pong2: any`, `pongSpeed2: any` |  |
| `Entity:AddShooter` | Arguments: `shooter: any` |  |
| `Entity:AddThreadScroller` | Arguments: `sideDist: number`, `scrollMult: number` |  |
| `Entity:AddWorldImpulse` | Arguments: `Ix: number`, `Iy: number`, `Iz: number`, `Px: number`, `Py: number`, `Pz: number` |  |
| `Entity:AdjustHealth` | Arguments: `instigator: Unit`, `delta: number` |  |
| `Entity:AttachBoneTo` | Arguments: `selfbone: Bone`, `entity: moho.entity_methods`, `bone: Bone` |  |
| `Entity:AttachBoneToEntityBone` | Attach a unit bone position to an entity bone position<br><sub>Arguments: `selfBone: Bone`, `other: moho.entity_methods`, `otherBone: Bone`, `flag: any`</sub> |  |
| `Entity:AttachTo` | Arguments: `entity: moho.entity_methods`, `bone: Bone` |  |
| `Entity:BeenDestroyed` | Returns: `boolean` |  |
| `Entity:CreateProjectile` | Entity:CreateProjectile(proj_bp, [ox, oy, oz], [dx, dy, dz]<br><sub>Arguments: `projectileBp: FileName`, `offX: number` (optional), `offY: number` (optional), `offZ: number` (optional), `dirX: number` (optional), `dirY: number` (optional), `dirZ: number` (optional) · Returns: `Projectile`</sub> |  |
| `Entity:CreateProjectileAtBone` | Arguments: `projectileBp: FileName`, `bone: Bone` · Returns: `Projectile` |  |
| `Entity:CreatePropAtBone` | Arguments: `bone: Bone`, `propid: string` · Returns: `Prop` |  |
| `Entity:Destroy` | Takes no arguments |  |
| `Entity:DetachAll` | Arguments: `bone: Bone`, `skipBallistic: boolean` (optional) |  |
| `Entity:DetachFrom` | Arguments: `skipBallistic: boolean` (optional) |  |
| `Entity:DisableIntel` | Arguments: `type: IntelType` |  |
| `Entity:EnableIntel` | Arguments: `type: IntelType` |  |
| `Entity:FallDown` | Start falling down<br><sub>Returns: `moho.MotorFallDown`</sub> |  |
| `Entity:GetAIBrain` | Returns: `AIBrain` |  |
| `Entity:GetArmy` | Returns: `Army` |  |
| `Entity:GetBlueprint` | Returns: `EntityBlueprint` |  |
| `Entity:GetBoneCount` | Returns number of bones in this entity's skeleton<br><sub>Returns: `number`</sub> |  |
| `Entity:GetBoneDirection` | Arguments: `bone: Bone` · Returns: `x: number`, `y: number`, `z: number` |  |
| `Entity:GetBoneName` | Return the name of the i'th bone of this entity (counting from 0)<br><sub>Arguments: `index: number` · Returns: `string`</sub> |  |
| `Entity:GetCollisionExtents` | Returns: `CollisionExtents` |  |
| `Entity:GetEntityId` | Returns: `EntityId` |  |
| `Entity:GetFractionComplete` | Returns: `number` |  |
| `Entity:GetHeading` | Returns: `number` |  |
| `Entity:GetHealth` | Returns: `number` |  |
| `Entity:GetIntelRadius` | Arguments: `type: IntelType` · Returns: `number \| nil` |  |
| `Entity:GetMaxHealth` | Returns: `number` |  |
| `Entity:GetOrientation` | Returns: `Quaternion` |  |
| `Entity:GetParent` | Returns: `moho.entity_methods \| nil` |  |
| `Entity:GetPosition` | Arguments: `bone: Bone` (optional) · Returns: `Vector` |  |
| `Entity:GetPositionXYZ` | Arguments: `bone: Bone` (optional) · Returns: `x: number`, `y: number`, `z: number` |  |
| `Entity:GetScale` | &gt; sx,sy,sz -- return current draw scale of this entity<br><sub>Returns: `sx: number`, `sy: number`, `sz: number`</sub> |  |
| `Entity:InitIntel` | Arguments: `army: Army`, `type: IntelType`, `radius: number` (optional) |  |
| `Entity:IsIntelEnabled` | Arguments: `type: IntelType` · Returns: `boolean` |  |
| `Entity:IsValidBone` | Arguments: `bone: Bone \| nil`, `allowNil: boolean` (optional) · Returns: `boolean` |  |
| `Entity:Kill` | Arguments: `instigator: Unit`, `damageType: DamageType`, `excessDamageRatio: number` |  |
| `Entity:PlaySound` | Arguments: `params: SoundHandle` |  |
| `Entity:PushOver` | Arguments: `nx: number`, `ny: number`, `nz: number`, `depth: number` |  |
| `Entity:ReachedMaxShooters` | Returns: `boolean` |  |
| `Entity:RemoveScroller` | Takes no arguments |  |
| `Entity:RemoveShooter` | Arguments: `shooter: moho.entity_methods` |  |
| `Entity:RequestRefreshUI` | Takes no arguments |  |
| `Entity:SetAmbientSound` | Arguments: `paramTableDetail: SoundHandle \| nil`, `paramTableRumble: any` |  |
| `Entity:SetCollisionShape` | Size is radius for sphere, x,y,z extent for box<br><sub>Arguments: `type: CollisionShape`, `centerX: number` (optional), `centerY: number` (optional), `centerZ: number` (optional), `sizeX: number` (optional), `sizeY: number` (optional), `sizeZ: number` (optional)</sub> |  |
| `Entity:SetDrawScale` | Change mesh scale on the fly<br><sub>Arguments: `size: number`</sub> |  |
| `Entity:SetHealth` | Arguments: `instigator: moho.entity_methods` (optional), `health: number` |  |
| `Entity:SetIntelRadius` | SetRadius(type,radius)<br><sub>Arguments: `type: IntelType`, `radius: number`</sub> |  |
| `Entity:SetMaxHealth` | Arguments: `maxhealth: number` |  |
| `Entity:SetMesh` | Change mesh on the fly<br><sub>Arguments: `meshBp: FileName`, `keepActor: boolean` (optional)</sub> |  |
| `Entity:SetOrientation` | Arguments: `orientation: Quaternion`, `immediately: boolean` |  |
| `Entity:SetParentOffset` | Arguments: `vector: Vector` |  |
| `Entity:SetPosition` | Arguments: `vector: Vector`, `immediate: boolean` (optional) |  |
| `Entity:SetScale` | Or Entity:SetScale(sx,sy,sz)<br><sub>Arguments: `sx: number`, `sy: number`, `sz: number`</sub> |  |
| `Entity:SetVizToAllies` | Arguments: `type: VisionMode` |  |
| `Entity:SetVizToEnemies` | Arguments: `type: VisionMode` |  |
| `Entity:SetVizToFocusPlayer` | Arguments: `type: VisionMode` |  |
| `Entity:SetVizToNeutrals` | Arguments: `type: VisionMode` |  |
| `Entity:ShakeCamera` | Shake the camera. This is a method of entities rather than a global function because it takes the position of the entity as the epicenter where it shakes more. radius - distance from epicenter at which shaking falls off to 'min' max - size of shaking in world units, when looking at epicenter min - size of shaking in world units, when at 'radius' distance or farther duration - length of time to shake for, in seconds<br><sub>Arguments: `radius: number`, `max: number`, `min: number`, `duration: number`</sub> |  |
| `Entity:SinkAway` | Sink into the ground<br><sub>Arguments: `dy: number`</sub> |  |

## IAniManipulator

| Function | Help | Added |
|---|---|---|
| `IAniManipulator:Destroy` | Destroy a manipulator. |  |
| `IAniManipulator:Disable` | Disable a manipulator. This immediately removes it from the bone computation, which may result in the bone's position snapping. |  |
| `IAniManipulator:Enable` | Enable a manipulator. Manipulators start out enabled so you only need this after calling Disable(). |  |
| `IAniManipulator:SetPrecedence` | Change the precedence of this manipulator. Manipulators with higher precedence run first.<br><sub>Arguments: `precedence: number`</sub> |  |

## IEffect

| Function | Help | Added |
|---|---|---|
| `IEffect:Destroy` | Takes no arguments |  |
| `IEffect:OffsetEmitter` | Arguments: `x: number`, `y: number`, `z: number` · Returns: `moho.IEffect` |  |
| `IEffect:ResizeEmitterCurve` | Resize the emitter curve to the number of ticks passed in. This is so if we change the lifetime of the emitter we can rescale some of the curves to match if needed. Arguably this should happen automatically to all curves but the original design was screwed up. returns the effect so you can chain calls like: effect:SetEmitterParam('x',1):ScaleEmitter(3.7)<br><sub>Arguments: `param: IEffectCurveParameters`, `timeInTicks: number` · Returns: `moho.IEffect`</sub> |  |
| `IEffect:ScaleEmitter` | Returns the effect so you can chain calls like: effect:SetEmitterParam('x',1):ScaleEmitter(3.7)<br><sub>Arguments: `scale: number` · Returns: `moho.IEffect`</sub> |  |
| `IEffect:SetBeamParam` | Arguments: `name: IEffectBeamParameters`, `value: number` · Returns: `moho.IEffect` |  |
| `IEffect:SetEmitterCurveParam` | Arguments: `param: IEffectCurveParameters`, `height: number`, `size: number` |  |
| `IEffect:SetEmitterParam` | Returns the effect so you can chain calls like: effect:SetEmitterParam('x',1):ScaleEmitter(3.7)<br><sub>Arguments: `param: IEffectParameters`, `value: number` · Returns: `moho.IEffect`</sub> |  |

## MotorFallDown

| Function | Help | Added |
|---|---|---|
| `MotorFallDown:Whack` | Arguments: `x`, `y`, `z`, `depth`, `flag` |  |

## Projectile

| Function | Help | Added |
|---|---|---|
| `Projectile:ChangeDetonateAboveHeight` | Change the detonate above height for the projectile<br><sub>Arguments: `height: number`</sub> |  |
| `Projectile:ChangeDetonateBelowHeight` | Change the detonate below height for the projectile<br><sub>Arguments: `height: number`</sub> |  |
| `Projectile:ChangeMaxZigZag` | Change the amount of zig zag<br><sub>Arguments: `max: number`</sub> |  |
| `Projectile:ChangeZigZagFrequency` | Change the frequency of the zig zag<br><sub>Arguments: `freq: number`</sub> |  |
| `Projectile:CreateChildProjectile` | Arguments: `blueprint: BlueprintId` · Returns: `Projectile` |  |
| `Projectile:GetCurrentSpeed` | &gt; val<br><sub>Returns: `number`</sub> |  |
| `Projectile:GetCurrentTargetPosition` | Returns: `Vector` |  |
| `Projectile:GetCurrentTargetPositionXYZ` | X, y, z = Projectile:GetCurrentTargetPositionXYZ<br><sub>Returns: `number`, `number`, `number`</sub> |  |
| `Projectile:GetLauncher` | Get who launched this projectile<br><sub>Returns: `Entity \| Unit \| nil`</sub> |  |
| `Projectile:GetMaxZigZag` | Returns: `number` |  |
| `Projectile:GetTrackingTarget` | Returns: `Entity \| Unit \| nil` |  |
| `Projectile:GetVelocity` | &gt; x,y,z<br><sub>Returns: `number`, `number`, `number`</sub> |  |
| `Projectile:GetZigZagFrequency` | Returns: `number` |  |
| `Projectile:SetAcceleration` | Arguments: `accel: number` · Returns: `T` |  |
| `Projectile:SetBallisticAcceleration` | Invalid number of arguments to Projectile:SetAccelerationVector(), wanted 1, 2, or 4 but got %d<br><sub>Arguments: `accel: number` · Returns: `T`</sub> |  |
| `Projectile:SetCollideEntity` | Arguments: `collide: boolean` · Returns: `T` |  |
| `Projectile:SetCollideSurface` | Arguments: `collide: boolean` · Returns: `T` |  |
| `Projectile:SetCollision` | Arguments: `collide: boolean` · Returns: `Projectile`, `T` |  |
| `Projectile:SetDamage` | Change how much damage this projectile will do. Either amount or radius can be nil to leave unchanged.<br><sub>Arguments: `amount: number \| nil`, `radius: number \| nil`</sub> |  |
| `Projectile:SetDestroyOnWater` | Arguments: `flag: boolean` |  |
| `Projectile:SetLifetime` | Arguments: `seconds: number` · Returns: `T` |  |
| `Projectile:SetLocalAngularVelocity` | Arguments: `x: number`, `y: number`, `z: number` · Returns: `T` |  |
| `Projectile:SetMaxSpeed` | Arguments: `speed: number` · Returns: `T` |  |
| `Projectile:SetNewTarget` | Arguments: `object: Blip \| Entity \| Unit \| Projectile` |  |
| `Projectile:SetNewTargetGround` | Arguments: `location: Vector` |  |
| `Projectile:SetNewTargetGroundXYZ` | Arguments: `x: number`, `y: number`, `z: number` |  |
| `Projectile:SetScaleVelocity` | Or Projectile:SetScaleVelocity(vsx, vsy, vsz)<br><sub>Arguments: `svx: number`, `svy: number`, `svz: number` · Returns: `T`</sub> |  |
| `Projectile:SetStayUpright` | Arguments: `upright: boolean` |  |
| `Projectile:SetTurnRate` | Arguments: `degreesPerSecond: number` · Returns: `T` |  |
| `Projectile:SetVelocity` | Or Projectile:SetVelocity(vx,vy,vz)<br><sub>Arguments: `velX: number`, `velY: number` (optional), `velZ: number` (optional) · Returns: `T`</sub> |  |
| `Projectile:SetVelocityAlign` | Arguments: `align: boolean` |  |
| `Projectile:SetVelocityRandomUpVector` | Takes no arguments |  |
| `Projectile:StayUnderwater` | Arguments: `stay: boolean` · Returns: `T` |  |
| `Projectile:TrackTarget` | Arguments: `track: boolean` · Returns: `T` |  |

## Prop

| Function | Help | Added |
|---|---|---|
| `Prop:AddBoundedProp` | Takes no arguments |  |

## ReconBlip

| Function | Help | Added |
|---|---|---|
| `ReconBlip:GetBlueprint` | Returns: `UnitBlueprint` |  |
| `ReconBlip:GetSource` | Returns: `Unit` |  |
| `ReconBlip:IsKnownFake` | Arguments: `army` · Returns: `boolean` |  |
| `ReconBlip:IsMaybeDead` | Arguments: `army: number` · Returns: `boolean` |  |
| `ReconBlip:IsOnOmni` | Arguments: `army: number` · Returns: `boolean` |  |
| `ReconBlip:IsOnRadar` | Arguments: `army: number` · Returns: `boolean` |  |
| `ReconBlip:IsOnSonar` | Arguments: `army: number` · Returns: `boolean` |  |
| `ReconBlip:IsSeenEver` | Arguments: `army: number` · Returns: `boolean` |  |
| `ReconBlip:IsSeenNow` | Arguments: `army: number` · Returns: `boolean` |  |

## Unit

| Function | Help | Added |
|---|---|---|
| `Unit:AddBuildRestriction` | Disallow building of these categories for this unit<br><sub>Arguments: `category: moho.EntityCategory`</sub> |  |
| `Unit:AddCommandCap` | Add a command cap to a unit.<br><sub>Arguments: `capName: CommandCap`</sub> |  |
| `Unit:AddToggleCap` | Add a toggle cap to a unit.<br><sub>Arguments: `capName: ToggleCap`</sub> |  |
| `Unit:AddUnitToStorage` | Arguments: `unit: Unit` |  |
| `Unit:AlterArmor` | Arguments: `damageTypeName: DamageType`, `multiplier: number` |  |
| `Unit:CalculateWorldPositionFromRelative` | Calculate the desired world position from the supplied relative vector from the center of the unit<br><sub>Arguments: `vector: Vector` · Returns: `Vector`</sub> |  |
| `Unit:CanBuild` | CanBuild(self, blueprint<br><sub>Arguments: `blueprintID: string` · Returns: `boolean`</sub> |  |
| `Unit:CanPathTo` | See if the unit can path to the goal<br><sub>Arguments: `position: Vector` · Returns: `result: boolean`, `bestGoal: Vector`</sub> |  |
| `Unit:CanPathToRect` | See if the unit can path to the goal rectangle<br><sub>Arguments: `rectangle: Rectangle` · Returns: `boolean`</sub> |  |
| `Unit:ClearFocusEntity` | Takes no arguments |  |
| `Unit:EnableManipulators` | Arguments: `bone: Bone`, `Enable: boolean` |  |
| `Unit:ForceAltFootprint` | Arguments: `state: boolean` |  |
| `Unit:GetArmorMult` | Arguments: `damageTypeName: DamageType` · Returns: `number` |  |
| `Unit:GetAttacker` | Get the tactical attack manager object of this unit<br><sub>Returns: `Attacker`</sub> |  |
| `Unit:GetBlip` | Returns a blip (if any) that the given army has for the unit<br><sub>Arguments: `armyIndex` · Returns: `Blip?`</sub> |  |
| `Unit:GetBuildRate` | Returns the build rate of a unit: what fraction of target unit it builds per second. |  |
| `Unit:GetCargo` | Returns: `Unit[]` |  |
| `Unit:GetCommandQueue` | Returns: `UnitCommand[]` |  |
| `Unit:GetConsumptionPerSecondEnergy` | Get the consumption of energy of the unit<br><sub>Returns: `number`</sub> |  |
| `Unit:GetConsumptionPerSecondMass` | Get the consumption of mass of the unit<br><sub>Returns: `number`</sub> |  |
| `Unit:GetCurrentLayer` | GetUnitId(self)<br><sub>Returns: `Layer`</sub> |  |
| `Unit:GetCurrentMoveLocation` | Returns: `Vector` |  |
| `Unit:GetFireState` | Get the fire state for the unit<br><sub>Returns: `FireState`</sub> |  |
| `Unit:GetFocusUnit` | Returns: `Unit` |  |
| `Unit:GetFuelRatio` | Get the fuel ratio<br><sub>Returns: `number`</sub> |  |
| `Unit:GetFuelUseTime` | Get the fuel use time<br><sub>Returns: `number`</sub> |  |
| `Unit:GetGuardedUnit` | Returns: `Unit \| nil` |  |
| `Unit:GetGuards` | Returns: `Unit[]` |  |
| `Unit:GetHealth` | Returns: `number` |  |
| `Unit:GetNavigator` | Get the navigator object of this unit<br><sub>Returns: `Navigator`</sub> |  |
| `Unit:GetNukeSiloAmmoCount` | Returns: `number` |  |
| `Unit:GetNumBuildOrders` | Get number of factory/engineer build orders that fit in the specified category<br><sub>Arguments: `category: EntityCategory`</sub> |  |
| `Unit:GetProductionPerSecondEnergy` | Get the production of energy of the unit<br><sub>Returns: `number`</sub> |  |
| `Unit:GetProductionPerSecondMass` | Get the production of mass of the unit<br><sub>Returns: `number`</sub> |  |
| `Unit:GetRallyPoint` | Get the rally point for the factory<br><sub>Returns: `Vector`</sub> |  |
| `Unit:GetResourceConsumed` | Return the fraction of requested resources this unit consumed last tick. Normally 1, but can be fractional if economy is struggling.<br><sub>Returns: `number`</sub> |  |
| `Unit:GetScriptBit` | Get the current toggle state of the script bit that matches the string<br><sub>Arguments: `bit: number` · Returns: `boolean`</sub> |  |
| `Unit:GetShieldRatio` | Get the shield ratio<br><sub>Returns: `number`</sub> |  |
| `Unit:GetStat` | Arguments: `statName: string`, `defaultVal: number` (optional) · Returns: `number` |  |
| `Unit:GetTacticalSiloAmmoCount` | Returns: `number` |  |
| `Unit:GetTargetEntity` | Return our target unit if we have one<br><sub>Returns: `Entity \| Unit \| nil`</sub> |  |
| `Unit:GetTransportFerryBeacon` | Takes no arguments |  |
| `Unit:GetUnitId` | Returns: `EntityId` |  |
| `Unit:GetVelocity` | &gt; x,y,z<br><sub>Returns: `x: number`, `y: number`, `z: number`</sub> |  |
| `Unit:GetWeapon` | Return the index'th weapon of this unit. Index must be between 1 and self:GetWeaponCount(), inclusive.<br><sub>Arguments: `index` · Returns: `Weapon`</sub> |  |
| `Unit:GetWeaponCount` | Return the number of weapons on this unit. Note that dummy weapons are not included in the count, so this may differ from the number of weapons defined in the unit's blueprint.<br><sub>Returns: `number`</sub> |  |
| `Unit:GetWorkProgress` | Returns: `number` |  |
| `Unit:GiveNukeSiloAmmo` | Arguments: `amount: number`, `inBlocks: boolean` (optional) |  |
| `Unit:GiveTacticalSiloAmmo` | Arguments: `amount: number` |  |
| `Unit:HasMeleeSpaceAroundTarget` | Arguments: `target: Entity \| Unit` · Returns: `boolean` |  |
| `Unit:HasValidTeleportDest` | Returns: `boolean` |  |
| `Unit:HideBone` | Arguments: `bone: Bone`, `affectChildren: boolean` (optional) |  |
| `Unit:IsBeingBuilt` | Returns: `boolean` |  |
| `Unit:IsCapturable` | Returns if this unit can be captured or not<br><sub>Returns: `boolean`</sub> |  |
| `Unit:IsIdleState` | Returns: `boolean` |  |
| `Unit:IsMobile` | Is this a mobile unit?<br><sub>Returns: `boolean`</sub> |  |
| `Unit:IsMoving` | Is this unit moving?<br><sub>Returns: `boolean`</sub> |  |
| `Unit:IsOverchargePaused` | Returns if this unit has its overcharge paused<br><sub>Returns: `boolean`</sub> |  |
| `Unit:IsPaused` | Returns: `boolean` |  |
| `Unit:IsStunned` | Returns: `boolean` |  |
| `Unit:IsUnitState` | Arguments: `stateName: UnitState` · Returns: `boolean` |  |
| `Unit:IsValidTarget` | Returns: `boolean` |  |
| `Unit:KillManipulator` | Kill a specific manipulator held by a script object |  |
| `Unit:KillManipulators` | Arguments: `bone: Bone` |  |
| `Unit:MeleeWarpAdjacentToTarget` | Arguments: `target: Unit` |  |
| `Unit:PrintCommandQueue` | Takes no arguments |  |
| `Unit:RecoilImpulse` | Arguments: `x: number`, `y: number`, `z: number` |  |
| `Unit:RemoveBuildRestriction` | Allow building of categories for this unit<br><sub>Arguments: `category: EntityCategory`</sub> |  |
| `Unit:RemoveCommandCap` | Remove a command cap to a unit.<br><sub>Arguments: `capName: CommandCap`</sub> |  |
| `Unit:RemoveNukeSiloAmmo` | Arguments: `amount: number` |  |
| `Unit:RemoveTacticalSiloAmmo` | Arguments: `amount: number` |  |
| `Unit:RemoveToggleCap` | Remove a toggle cap to a unit.<br><sub>Arguments: `capName: ToggleCap`</sub> |  |
| `Unit:RestoreBuildRestrictions` | Restore buildable categories to that as defined in the blueprint |  |
| `Unit:RestoreCommandCaps` | Restore the command caps of the unit back to blueprint spec. |  |
| `Unit:RestoreToggleCaps` | Restore the toggle caps of the unit back to blueprint spec. |  |
| `Unit:RevertCollisionShape` | Revert the collision shape to the blueprint spec |  |
| `Unit:RevertElevation` | Revert the elevation of the unit back to the blueperint spec |  |
| `Unit:RevertRegenRate` | Restore regen rate of the unit back to blueprint spec. |  |
| `Unit:ScaleGetBuiltEmitter` | Arguments: `emitter: moho.IEffect` |  |
| `Unit:SetAccMult` | Set the acceleration multiplier of the unit<br><sub>Arguments: `accelMult: number`</sub> |  |
| `Unit:SetAutoMode` | Set auto silo build mode to on/off<br><sub>Arguments: `mode: boolean`</sub> |  |
| `Unit:SetBlockCommandQueue` | Arguments: `block: boolean` |  |
| `Unit:SetBreakOffDistanceMult` | Set the break off distance multiplier of the unit<br><sub>Arguments: `mult: number`</sub> |  |
| `Unit:SetBreakOffTriggerMult` | Set the break off trigger multiplier of the unit<br><sub>Arguments: `mult: number`</sub> |  |
| `Unit:SetBuildRate` | Set the build rate of a unit: what fraction of target unit it builds per second.<br><sub>Arguments: `rate: number`</sub> |  |
| `Unit:SetBusy` | Arguments: `busy: boolean` |  |
| `Unit:SetCapturable` | Set if this unit can be captured or not.<br><sub>Arguments: `capturable: boolean`</sub> |  |
| `Unit:SetConsumptionActive` | Arguments: `active: boolean` |  |
| `Unit:SetConsumptionPerSecondEnergy` | Set the consumption of energy of a unit<br><sub>Arguments: `amount: number`</sub> |  |
| `Unit:SetConsumptionPerSecondMass` | Set the consumption of mass of the unit<br><sub>Arguments: `amount: number`</sub> |  |
| `Unit:SetCreator` | Set the creator for this unit<br><sub>Arguments: `unit: Unit`</sub> |  |
| `Unit:SetCustomName` | Arguments: `name: string` |  |
| `Unit:SetDoNotTarget` | Arguments: `dontTarget: boolean` |  |
| `Unit:SetElevation` | Set the elevation of the unit<br><sub>Arguments: `elevation: number`</sub> |  |
| `Unit:SetFireState` | Set a specific fire state for the retaliation state of the unit<br><sub>Arguments: `fireState: FireState`</sub> |  |
| `Unit:SetFocusEntity` | SetFocusUnit(self, focus)<br><sub>Arguments: `focus: FocusObject`</sub> |  |
| `Unit:SetFuelRatio` | Set the fuel ratio<br><sub>Arguments: `ratio: number`</sub> |  |
| `Unit:SetFuelUseTime` | Set the fuel use time<br><sub>Arguments: `time: number`</sub> |  |
| `Unit:SetImmobile` | Arguments: `immobile: boolean` |  |
| `Unit:SetIsValidTarget` | Arguments: `valid: boolean` |  |
| `Unit:SetOverchargePaused` | Set if this unit has an overcharge pasued.<br><sub>Arguments: `paused: boolean`</sub> |  |
| `Unit:SetPaused` | Arguments: `paused: boolean` |  |
| `Unit:SetProductionActive` | Arguments: `active: boolean` |  |
| `Unit:SetProductionPerSecondEnergy` | Set the production of energy of the unit<br><sub>Arguments: `amount: number`</sub> |  |
| `Unit:SetProductionPerSecondMass` | Set the production of mass of the unit<br><sub>Arguments: `amount: number`</sub> |  |
| `Unit:SetReclaimable` | Set if this unit can be reclaimed or not.<br><sub>Arguments: `reclaimable: boolean`</sub> |  |
| `Unit:SetRegenRate` | Set the regen rate of a unit.<br><sub>Arguments: `rate: number`</sub> |  |
| `Unit:SetScriptBit` | Set the script bit that matches the string to the desired state<br><sub>Arguments: `bit: ToggleCap`, `state: boolean`</sub> |  |
| `Unit:SetShieldRatio` | Set the shield ratio<br><sub>Arguments: `ratio: number`</sub> |  |
| `Unit:SetSpeedMult` | Set the speed multiplier of the unit<br><sub>Arguments: `mult: number`</sub> |  |
| `Unit:SetStat` | Arguments: `name: string`, `value: number` |  |
| `Unit:SetStrategicUnderlay` | Arguments: `icon: 'icon_objective_primary' \| 'icon_objective_secondary' \| 'icon_objective_bonus' \| string` |  |
| `Unit:SetStunned` | Arguments: `time: number` |  |
| `Unit:SetTurnMult` | Set the turn multiplier of the unit<br><sub>Arguments: `mult: number`</sub> |  |
| `Unit:SetUnitState` | Arguments: `stateName: UnitState`, `bool: boolean` |  |
| `Unit:SetUnSelectable` | Arguments: `unselectable: boolean` |  |
| `Unit:SetWorkProgress` | Arguments: `progress: number` |  |
| `Unit:ShowBone` | Arguments: `bone: Bone`, `affectChildren: boolean` (optional) |  |
| `Unit:StopSiloBuild` | Takes no arguments |  |
| `Unit:TestCommandCaps` | Test if a unit has this specified set to true in the blueprint spec.<br><sub>Arguments: `capName: CommandCap`</sub> |  |
| `Unit:TestToggleCaps` | Test if a unit has this specified set to true in the blueprint spec.<br><sub>Arguments: `capName: ToggleCap` · Returns: `boolean`</sub> |  |
| `Unit:ToggleFireState` | Toggle the fire state for the retaliation state of the unit |  |
| `Unit:ToggleScriptBit` | Toggle the script bit that matches the string<br><sub>Arguments: `bit: number`</sub> |  |
| `Unit:TransportDetachAllUnits` | DetachAllUnits(self,destroySomeUnits)<br><sub>Arguments: `destroySomeUnits: unknown`</sub> |  |
| `Unit:TransportHasAvailableStorage` | Returns: `boolean` |  |
| `Unit:TransportHasSpaceFor` | Arguments: `target: Unit` · Returns: `boolean` |  |

## UnitWeapon

| Function | Help | Added |
|---|---|---|
| `UnitWeapon:BeenDestroyed` | Returns: `boolean` |  |
| `UnitWeapon:CanFire` | Returns: `boolean` |  |
| `UnitWeapon:ChangeDamage` | Arguments: `damage: number` |  |
| `UnitWeapon:ChangeDamageRadius` | Arguments: `radius: number` |  |
| `UnitWeapon:ChangeDamageType` | Arguments: `typeName: DamageType` |  |
| `UnitWeapon:ChangeFiringTolerance` | Arguments: `tolerance: number` |  |
| `UnitWeapon:ChangeMaxHeightDiff` | Arguments: `max: number` |  |
| `UnitWeapon:ChangeMaxRadius` | Arguments: `maxRadius: number` |  |
| `UnitWeapon:ChangeMinRadius` | Arguments: `minRadius: number` |  |
| `UnitWeapon:ChangeProjectileBlueprint` | Change the projectile blueprint of a weapon<br><sub>Arguments: `projBp: BlueprintId`</sub> |  |
| `UnitWeapon:ChangeRateOfFire` | Arguments: `value: number` |  |
| `UnitWeapon:CreateProjectile` | Arguments: `muzzlebone: Bone` · Returns: `Projectile` |  |
| `UnitWeapon:DoInstaHit` | Arguments: `bone: Bone`, `r: number`, `g: number`, `b: number`, `glow: number`, `width: number`, `texture: string`, `lifetime: number` |  |
| `UnitWeapon:FireWeapon` | Returns: `boolean` |  |
| `UnitWeapon:GetBlueprint` | Returns: `WeaponBlueprint` |  |
| `UnitWeapon:GetCurrentTarget` | Returns: `Blip \| Unit \| nil` |  |
| `UnitWeapon:GetCurrentTargetPos` | Returns: `Vector` |  |
| `UnitWeapon:GetFireClockPct` | Get the firing clock percent (0 - 1)<br><sub>Returns: `number`</sub> |  |
| `UnitWeapon:GetFiringRandomness` | Get the firing randomness<br><sub>Returns: `number`</sub> |  |
| `UnitWeapon:GetProjectileBlueprint` | Returns: `ProjectileBlueprint` |  |
| `UnitWeapon:IsFireControl` | Arguments: `label: string` · Returns: `boolean` |  |
| `UnitWeapon:PlaySound` | Arguments: `params: SoundHandle` |  |
| `UnitWeapon:ResetTarget` | Takes no arguments |  |
| `UnitWeapon:SetEnabled` | Arguments: `enabled: boolean` |  |
| `UnitWeapon:SetFireControl` | Arguments: `label: string` |  |
| `UnitWeapon:SetFireTargetLayerCaps` | Arguments: `mask: string` |  |
| `UnitWeapon:SetFiringRandomness` | Set the firing randomness<br><sub>Arguments: `randomness: number`</sub> |  |
| `UnitWeapon:SetTargetEntity` | UnitWeapon:SetTarget(entity)<br><sub>Arguments: `entity: Entity \| Unit`</sub> |  |
| `UnitWeapon:SetTargetGround` | UnitWeapon:SetTarget(location)<br><sub>Arguments: `location: Vector`</sub> |  |
| `UnitWeapon:SetTargetingPriorities` | Set the targeting priorities for the unit<br><sub>Arguments: `priorities: EntityCategory[]`</sub> |  |
| [`UnitWeapon:SetWeaponBusy`](lua/UnitWeapon.md#unitweaponsetweaponbusy) | Arguments: `busy: boolean` | 2026.12.005 |
| `UnitWeapon:TransferTarget` | Transfer target from 1 weapon to another<br><sub>Arguments: `otherWeapon: Weapon`</sub> |  |
| `UnitWeapon:WeaponHasTarget` | Bool = UnitWeapon:HasTarget()<br><sub>Returns: `boolean`</sub> |  |
