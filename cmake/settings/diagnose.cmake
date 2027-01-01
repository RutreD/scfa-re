# Diagnose: builds that look for faults, and what a report needs. None of it is in a released game but the first row. The
# form of a row is explained in docs/development/BUILDING.md, "Settings".

scfa_setting(crash-names link "a crash report can name functions" FOR everything WHEN OPTIMIZED
  WINDOWS /DEBUG # writes the .pdb beside the program
  LINUX "-- the names are in the program"
  MACOS "-- the names are in the program"
  ANDROID "-- the names are in the library, until the app's build takes them out")

scfa_setting(line-tables compile "names files and lines, enough for a report, and no variables" FOR everything
  WHEN LINE_TABLES
  WINDOWS -gline-tables-only # in the .obj, from which the linker makes the .pdb (crash-names)
  LINUX -gline-tables-only
  MACOS -gline-tables-only
  ANDROID -gline-tables-only)

# In each optimized build, whatever the others get. The code is the same byte for byte.
scfa_setting(x87-lines compile "a profiler tells apart the kernels that are inlined into a routine of the software x87" FOR x87 WHEN OPTIMIZED
  WINDOWS "-- it computes on the x87 unit (https://github.com/Draiget/scfa-re/blob/master/docs/development/X87_MATH.md#compiler-settings)"
  LINUX -gline-tables-only
  MACOS -gline-tables-only
  ANDROID -gline-tables-only)

scfa_setting(address compile "stops at memory that is not the program's" FOR everything WHEN ASAN
  WINDOWS -fsanitize=address /clang:-fno-omit-frame-pointer /clang:-fno-optimize-sibling-calls
  LINUX -fsanitize=address -fno-omit-frame-pointer -fno-optimize-sibling-calls
  MACOS -fsanitize=address -fno-omit-frame-pointer -fno-optimize-sibling-calls
  ANDROID -fsanitize=address -fno-omit-frame-pointer -fno-optimize-sibling-calls)
# lld-link gets the runtime by name (cmake/ScfaAddressSanitizer.cmake), and names lines from the .pdb.
scfa_setting(address-link link "the same" FOR everything WHEN ASAN
  WINDOWS /DEBUG /INCREMENTAL:NO
  LINUX -fsanitize=address
  MACOS -fsanitize=address
  ANDROID -fsanitize=address)

# On Windows AddressSanitizer leaves the heap functions of the system alone, and the engine takes its blocks there:
# without this row no fault in one of them would be seen, and the tests would pass.
scfa_setting(engine-blocks compile "the engine takes its blocks from malloc, which AddressSanitizer watches" FOR engine
  WHEN ASAN
  WINDOWS /DSCFA_BLOCKS_FROM_MALLOC
  LINUX "-- HeapAlloc is malloc there (src/platform/posix/Win32Shim.cpp)"
  MACOS "-- as on Linux"
  ANDROID "-- as on Linux")

# A function's locals can lie in memory that AddressSanitizer keeps after the return, so that a pointer to one is found.
# With clang on Windows this code breaks C++ exceptions: a caught one is reported though nothing is wrong with it, and one
# that leaves a catch block crashes the program (https://github.com/llvm/llvm-project/issues/215376). ASAN_OPTIONS alone do
# not cure the crash. Not seen there for as long: a local that is used after its function has returned, and a read past a
# local whose function was running when an exception was thrown further down; Linux and macOS see both. This row goes when
# the release of LLVM in tools.cmake has that issue solved.
scfa_setting(address-returned compile "leaves exceptions whole under AddressSanitizer" FOR everything WHEN ASAN
  WINDOWS -fsanitize-address-use-after-return=never
  LINUX "-- exceptions work with the check, and its preset switches it on"
  MACOS "-- as on Linux"
  ANDROID "-- as on Linux, and no preset runs the tests there")

scfa_setting(address-known compile "passes over the known faults that memory-ignored.txt names" FOR everything WHEN ASAN
  WINDOWS "-- the known one is in the order of the initializers, at which AddressSanitizer looks on Linux only"
  LINUX -fsanitize-ignorelist=<source>/cmake/settings/memory-ignored.txt
  MACOS "-- the known one is in the order of the initializers, at which AddressSanitizer looks on Linux only"
  ANDROID "-- as on macOS")

# For each file with global data AddressSanitizer writes a function that takes the data back at the end of the program. On
# macOS that one is registered with a function of the C++ runtime, which the software x87 must not call
# (scfa_x87_soft_calls_gate in cmake/ScfaPosix.cmake), so the memory tests' game was not built at all. Without it a
# library's global data stays known after the library was unloaded, and the tests unload none that is compiled here.
# https://github.com/Draiget/scfa-re/issues/1455
scfa_setting(address-globals compile "the software x87 calls nothing but the compiler's own support, here too" FOR everything
  WHEN ASAN
  WINDOWS "-- it computes on the x87 unit"
  LINUX "-- the linker makes a table of the data there, and nothing is registered"
  MACOS -fsanitize-address-destructor=none
  ANDROID "-- as on Linux")

scfa_setting(races compile "reports two threads that touch the same memory without order" FOR everything WHEN TSAN
  WINDOWS "-- clang-cl has no ThreadSanitizer"
  LINUX -fsanitize=thread -fno-omit-frame-pointer
  MACOS -fsanitize=thread -fno-omit-frame-pointer
  ANDROID -fsanitize=thread -fno-omit-frame-pointer)
scfa_setting(races-link link "the same" FOR everything WHEN TSAN
  WINDOWS "-- as above"
  LINUX -fsanitize=thread
  MACOS -fsanitize=thread
  ANDROID -fsanitize=thread)

# A definition and no option, so that a game for people has none of it: src/moho/sim/SimWorkerOrder.h.
scfa_setting(order-check compile "the sim's parallel phases can run their pieces in another order" FOR engine WHEN ORDER_CHECK
  WINDOWS /DSCFA_WORKER_ORDER_CHECK
  LINUX -DSCFA_WORKER_ORDER_CHECK
  MACOS -DSCFA_WORKER_ORDER_CHECK
  ANDROID -DSCFA_WORKER_ORDER_CHECK)

scfa_setting(coverage compile "counts which lines the tests reach" FOR everything WHEN LINE_COUNTS
  WINDOWS -fprofile-instr-generate -fcoverage-mapping
  LINUX -fprofile-instr-generate -fcoverage-mapping
  MACOS -fprofile-instr-generate -fcoverage-mapping
  ANDROID -fprofile-instr-generate -fcoverage-mapping)
# On Windows the linker keeps functions that nothing calls: their records sit in sections of their own, and a record
# without its function makes llvm-cov refuse the program.
scfa_setting(coverage-link link "the same" FOR everything WHEN LINE_COUNTS
  WINDOWS /INCLUDE:__llvm_profile_runtime /OPT:NOREF /OPT:NOICF
  LINUX -fprofile-instr-generate
  MACOS -fprofile-instr-generate
  ANDROID -fprofile-instr-generate)

# For tests/replay_sets (tools/retail-recorder/README.md): no inlining and no folding, so each function has its own
# entry, and 8 bytes of nops there for the recorder's hook. -finstrument-functions (src/headless/CallHashHooks.cpp) keeps
# each internal function's calling convention and parameters as its PDB signature says.
scfa_setting(call-hash compile "each function has its own entry and reports its call" FOR everything
  LANGUAGES CXX WHEN CALL_HASH
  WINDOWS /Ob0 /clang:-fpatchable-function-entry=8 /clang:-finstrument-functions
  LINUX "-- compared with the shipped game, which is a Windows program"
  MACOS "-- as Linux"
  ANDROID "-- as Linux")
scfa_setting(call-hash-link link "the same" FOR everything WHEN CALL_HASH
  WINDOWS /OPT:NOICF
  LINUX "-- as above"
  MACOS "-- as above"
  ANDROID "-- as above")

scfa_setting(relocations link "keeps what llvm-bolt needs, for a trial" FOR everything WHEN BOLT
  WINDOWS "-- llvm-bolt takes ELF programs only"
  LINUX -Wl,--emit-relocs
  MACOS "-- llvm-bolt takes ELF programs only"
  ANDROID "-- nobody tried it")
