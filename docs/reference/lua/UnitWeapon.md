<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->

# Lua: UnitWeapon

1 function this engine adds or changes. [All of them](../lua-added.md) · [the reference](../README.md)

## UnitWeapon:SetWeaponBusy

```lua
UnitWeapon:SetWeaponBusy( boolean busy )
```

*Simulation · since 2026.12.005 · [source](../../../src/moho/unit/core/UnitWeapon.cpp)*

A weapon's own fire lock. With the fix for per-weapon busy on (`sim_FixPerWeaponBusy`, FA-Binary-Patches #179) a weapon fires unless this lock is set, instead of holding fire while its whole unit is busy.

**Arguments**

1. `boolean` **busy**: true stops this weapon from firing, false lets it fire again
