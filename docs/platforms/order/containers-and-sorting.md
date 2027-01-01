# Containers and sorting

> A walk and a sort give one order everywhere.

## Standard

- **Use:** [`fa::sort`](../../../src/legacy/algorithms/Sort.h) and the `fa::` containers.
- **Never:** `std::sort` where the order of equal items can be seen, a walk over a `std::unordered_map` whose order can be seen, or an order that follows from addresses. To look something up, any map will do.
- **Why:** the standard leaves the order open, and each library and each system's memory gives its own.
- **Check:** [`platforms.py check`](../../../tools/docs/platforms.py) refuses a new `std::sort`, `std::nth_element` or `std::hash` without a mark. Nothing looks at a walk over a map.

<!-- Below: made by tools/docs/platforms.py from the marks in the code. Change a mark and run `render`, don't edit. -->

## Places

### Equal items

Items that compare equal come out in one order.

| | |
|---|---|
| **Place** | [`Sort.h`](../../../src/legacy/algorithms/Sort.h) |
| **Differs** | each C++ library sorts them in its own. |
| **Right** | the order of the original game's library. |
| **Use** | fa::sort |
| **Never** | std::sort in the simulation, unless no two items can be equal. |
| **Test** | [`FaSort.KeyedSortIsAPermutationInKeyOrder`](../../../tests/containers/LegacyAlgorithmTests.cpp); which equal item comes first only recorded games show. GitHub runs it on Linux x64, Windows x64, macOS ARM64 |

### Pointers as keys of a map

A map with pointers as keys is walked in an order that no address decides.

| | |
|---|---|
| **Place** | [`CArmyStats.cpp`](../../../src/moho/sim/CArmyStats.cpp) |
| **Differs** | each system's memory gives other addresses. |
| **Right** | the order of the blueprints' numbers. |
| **Use** | a copy sorted by the number, as here. |
| **Never** | a walk over a std::map or fa::set of pointers whose order can be seen. |
| **Test** | [`ArmyStats.ASumDoesNotDependOnAddresses`](../../../tests/sim/ArmyStatsTests.cpp). GitHub runs it on Linux x64, Android x64, ARM64 with Android's C library, Windows x64 |

### Pointers as keys of a script

An object of a script has the same 32 bits on each system.

| | |
|---|---|
| **Place** | [`LuaArena.h`](../../../src/lua/LuaArena.h), [`LuaArena.cpp`](../../../src/lua/LuaArena.cpp), [`LuaGcIncremental.inl`](../../../src/lua/LuaGcIncremental.inl), [`LuaObjectPlusRefs.inl`](../../../src/lua/LuaObjectPlusRefs.inl), [`LuaPrimitives.h`](../../../src/lua/LuaPrimitives.h), [`LuaRuntimeTypes.h`](../../../src/lua/LuaRuntimeTypes.h) |
| **Differs** | macOS maps nothing below 4 GB, so an address there is another number, and a table with objects as keys would have another order. |
| **Right** | the bits of the other systems. |
| **Use** | lua::PointerBits, lua::PointerFromBits |
| **Never** | a cast of the pointer. |
| **Test** | [`LuaGc.APointerIsTheSame32BitsBothWays`](../../../tests/lua/LuaGcTests.cpp). GitHub runs it on Linux x64, Android x64, Windows x64, macOS ARM64 |

### Start of static objects

Static objects are made in the order of the link.

| | |
|---|---|
| **Place** | [`ScfaStartOrder.cmake`](../../../cmake/ScfaStartOrder.cmake) |
| **Differs** | each linker has its own when a file is optimized by itself. |
| **Right** | the order in which the files stand in the link. |
| **Use** | scfa\_check\_start\_order for each program. |
| **Never** | a program with the simulation that nobody looks at. |
| **Test** | [`EffectRules.EachGameIsLookedAt`](../../../tests/launch/EffectRules.cpp). GitHub runs it on Linux x64, Windows x64 |

### Walk of a hash map

A walk over a hash map visits the same items in the same order.

| | |
|---|---|
| **Place** | [`HashMap.h`](../../../src/legacy/containers/HashMap.h) |
| **Differs** | each C++ library has its own hash and its own number of buckets. |
| **Right** | the original game's library. |
| **Use** | fa::hash\_map and fa::hash\_set |
| **Never** | std::unordered\_map where the simulation walks it. |
| **Test** | [`FaHashValue.IsTheParkMillerStep`](../../../tests/containers/LegacyHashMapTests.cpp), [`FaHashValue.CompareHashesIntegersAndPointersWithTheSeed`](../../../tests/containers/LegacyHashMapTests.cpp). GitHub runs each on Linux x64, Windows x64, macOS ARM64 |

## Gaps

None known.
