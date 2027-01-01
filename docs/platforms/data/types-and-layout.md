# Types and layout

> What is stored, sent, hashed or counted has the same size everywhere.

## Standard

- **Use:** types with their size in the name, such as `std::int32_t`, and the [names of our own](../../../src/platform/PlatformDefines.h) for systems and processors.
- **Never:** `long`, `size_t` or a pointer in what is stored, sent or hashed; a macro of one compiler.
- **Why:** `long` has 4 bytes on Windows and 8 elsewhere, and a pointer 4 or 8. `char` has a sign everywhere by [a setting](../../../cmake/settings/exact.cmake).
- **Check:** [`PlatformMacros.h`](../../../cmake/gates/PlatformMacros.h) refuses a compiler's macro, and [`platforms.py check`](../../../tools/docs/platforms.py) a new `long` without a mark.

<!-- Below: made by tools/docs/platforms.py from the marks in the code. Change a mark and run `render`, don't edit. -->

## Places

### Hash of a whole number

A key gets the hash of a 32-bit long.

| | |
|---|---|
| **Place** | [`HashMap.h`](../../../src/legacy/containers/HashMap.h) |
| **Differs** | long has 64 bits on Linux, macOS and Android, so a whole number would get another hash there, and a walk another order. |
| **Right** | the hash of 32 bits. |
| **Use** | fa::hash\_value, which takes a std::int32\_t. |
| **Never** | a hash of a long or of std::size\_t. |
| **Test** | [`FaHashValue.AWholeNumberHasTheHashOf32Bits`](../../../tests/containers/LegacyHashMapTests.cpp). GitHub runs it on Linux x64, Windows x64, macOS ARM64 |

### Long in a file

A long takes four bytes in a file.

| | |
|---|---|
| **Place** | [`ReadArchive.cpp`](../../../src/scfa/core/containers/ReadArchive.cpp) |
| **Differs** | long has 8 bytes on 64-bit Linux, macOS and Android, 4 on Windows. |
| **Right** | 4 bytes, as the original game's files. |
| **Use** | ReadLong, ReadULong, WriteLong and WriteULong. |
| **Never** | as many bytes as sizeof(long) says. |
| **Test** | [`ScfaBinaryArchive.PrimitivesHaveTheirDocumentedBytes`](../../../tests/core/ArchiveTests.cpp), [`ScfaBinaryArchive.PrimitivesReadBack`](../../../tests/core/ArchiveTests.cpp). GitHub runs each on Linux x64, Windows x64, macOS ARM64 |

### Names of systems and processors

One set of names says for which system and processor the engine is built.

| | |
|---|---|
| **Place** | [`PlatformDefines.h`](../../../src/platform/PlatformDefines.h) |
| **Simulation** | it cannot reach it |
| **Differs** | each compiler has its own macros, and \_WIN32 is there for 64 bits too. |
| **Right** | the names of this file. |
| **Use** | SCFA\_PLATFORM\_WINDOWS, SCFA\_ARCH\_ARM64 and their neighbours. |
| **Never** | \_WIN32, \_\_linux\_\_, \_\_APPLE\_\_ or \_\_aarch64\_\_ elsewhere. |
| **Test** | [`PlatformMacros.TheCompilersMacrosAreRefused`](../../../tests/launch/SourceGateTests.cpp). GitHub runs it on Linux x64, Windows x64 |

### Size of a scripts object

The memory of the scripts is counted in the sizes of the 32-bit game.

| | |
|---|---|
| **Place** | [`LuaMemAccounting.h`](../../../src/lua/LuaMemAccounting.h), [`LuaMemAccounting.cpp`](../../../src/lua/LuaMemAccounting.cpp) |
| **Differs** | an object with a pointer is larger with 64 bits, so a collection would start at another moment, and weak tables would lose their entries at another beat. |
| **Right** | the 32-bit sizes. |
| **Use** | the luaM\_ functions, with both sizes. |
| **Never** | an allocation of the scripts that is counted by its real size. |
| **Test** | [`LuaGc.MemoryIsCountedInTheSizesOf32Bits`](../../../tests/lua/LuaGcTests.cpp). GitHub runs it on Linux x64, Android x64, Windows x64, macOS ARM64 |

## Gaps

None known.
