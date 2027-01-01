# What only a real Windows shows about the commands of scfa-re: names that cmd and PowerShell read in their own
# way, programs that hold a folder, the registry, junctions, lld-link. The tests beside this file give the commands
# made-up answers of Windows; here Windows itself answers. .github/workflows/windows-commands.yml runs it:
#
#   cmake -P tests/launch/on-windows.cmake
#
# It needs LLVM (LLVM_ROOT), Visual Studio's libraries, Git and Ninja, and puts a few MB into <TEMP>\scfa-re-on-windows.
# It says for each line below whether it holds, and fails after the last one when any does not.
#
# It is for a machine of its own, not for a developer's: it starts and ends programs. on-each-system.cmake beside it types
# the command itself, after `path`.
cmake_minimum_required(VERSION 3.29) # an older one cannot hand on the exit status of the game

get_filename_component(SOURCE "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
if(NOT CMAKE_HOST_WIN32)
  message(FATAL_ERROR "This runs on Windows only.")
endif()
file(TO_CMAKE_PATH "$ENV{TEMP}/scfa-re-on-windows" WORK)
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")
file(TO_CMAKE_PATH "$ENV{LLVM_ROOT}/bin" LLVM)
set(WRONG 0)

# Says whether <what> holds: <text> has to match <pattern>.
function(expect what text pattern)
  if("${text}" MATCHES "${pattern}")
    message("ok: ${what}")
  else()
    message("WRONG: ${what}\n  expected: ${pattern}\n  got: ${text}")
    math(EXPR number "${WRONG} + 1")
    set(WRONG ${number} PARENT_SCOPE)
  endif()
endfunction()

# ---- A checkout in a folder with every character that a shell reads ----
# The user's own name brings the space and the letters of another alphabet; the others are in names that people give.

set(name "a b & Co! 100% ^x (1) [1] Иван")
set(CHECKOUT "${WORK}/${name}/re")
execute_process(COMMAND git clone --quiet --shared --no-checkout "${SOURCE}" "${CHECKOUT}" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND git -C "${CHECKOUT}" checkout --quiet HEAD -- launch cmake scfa scfa.cmd CMakePresets.json
  tools/release/windows README.md .gitattributes .github COMMAND_ERROR_IS_FATAL ANY)

file(TO_NATIVE_PATH "${CHECKOUT}/scfa.cmd" file)
set(ENV{SCFA_TRIAL} "${file}")
foreach(shell powershell pwsh)
  foreach(words "help" "--dry-run build release" "clean --dry-run")
    execute_process(COMMAND ${shell} -NoProfile -NonInteractive -Command
      "& $env:SCFA_TRIAL ${words}; exit $LASTEXITCODE" RESULT_VARIABLE status OUTPUT_VARIABLE text ERROR_VARIABLE text)
    expect("${shell} runs `${words}` in ${name}" "${status} ${text}" "^0 ")
  endforeach()
endforeach()
foreach(page 437 866 932 1251 65001)
  execute_process(COMMAND cmd /d /c "chcp ${page} > nul & launch\\windows\\clean.cmd < nul"
    WORKING_DIRECTORY "${CHECKOUT}" RESULT_VARIABLE status OUTPUT_VARIABLE text ERROR_VARIABLE text)
  expect("clean.cmd in cmd, code page ${page}" "${status} ${text}" "^0 ")
endforeach()

# Only what the commands made goes, and never through a junction.
function(junction link target)
  file(TO_NATIVE_PATH "${link}" link)
  file(TO_NATIVE_PATH "${target}" target)
  set(ENV{SCFA_TRIAL_LINK} "${link}")
  set(ENV{SCFA_TRIAL_TARGET} "${target}")
  execute_process(COMMAND powershell -NoProfile -NonInteractive -Command
    "New-Item -ItemType Junction -Path $env:SCFA_TRIAL_LINK -Target $env:SCFA_TRIAL_TARGET"
    OUTPUT_QUIET COMMAND_ERROR_IS_FATAL ANY)
endfunction()
file(WRITE "${WORK}/else/logs/mine" "mine")
file(COPY "${WORK}/else/logs" DESTINATION "${WORK}/else/marked")
file(WRITE "${WORK}/else/logs/.scfa-re-made" "of another checkout")
file(WRITE "${CHECKOUT}/tmp/perf/mine" "mine")
set(SCFA_ROOT "${CHECKOUT}")
include("${SOURCE}/cmake/ScfaDelete.cmake")
file(WRITE "${CHECKOUT}/tmp/release/made" "by a command")
scfa_mark(failed "${CHECKOUT}/tmp/release")
file(COPY "${CHECKOUT}/tmp/release/" DESTINATION "${CHECKOUT}/tmp/coverage")
file(WRITE "${CHECKOUT}/tmp/replays.kept-abcd1234/mine" "mine")
junction("${CHECKOUT}/tmp/release/link" "${WORK}/else/marked")
execute_process(COMMAND cmd /d /c "scfa.cmd clean" WORKING_DIRECTORY "${CHECKOUT}"
  RESULT_VARIABLE status OUTPUT_VARIABLE text ERROR_VARIABLE text)
expect("clean keeps what it did not make, and says so" "${status} ${text}" "^1 .*tmp/perf: nothing in it says")
expect("clean keeps a copy of what it made" "${text}" "tmp/coverage: its mark is of another folder")
expect("clean tells of what was put aside" "${text}" "tmp/replays.kept-abcd1234: .*If nobody needs them: cmake -E rm")
set(there "")
foreach(file "${CHECKOUT}/tmp/perf/mine" "${CHECKOUT}/tmp/coverage/made"
    "${WORK}/else/marked/logs/mine" "${CHECKOUT}/tmp/release")
  if(EXISTS "${file}")
    list(APPEND there ON)
  else()
    list(APPEND there OFF)
  endif()
endforeach()
expect("clean deletes its own folder, and no file behind a junction in it" "${there}" "^ON;ON;ON;OFF$")
file(REMOVE_RECURSE "${CHECKOUT}/tmp")
junction("${CHECKOUT}/tmp" "${WORK}/else")
execute_process(COMMAND cmd /d /c "scfa.cmd clean" WORKING_DIRECTORY "${CHECKOUT}"
  RESULT_VARIABLE status OUTPUT_VARIABLE text ERROR_VARIABLE text)
expect("clean stops at a junction in place of tmp" "${status} ${text}" "^1 .*tmp/logs: it is behind the link")
if(EXISTS "${WORK}/else/logs/mine")
  set(text "there")
endif()
expect("and the files behind it stay" "${text}" "^there$")
file(REMOVE "${CHECKOUT}/tmp")

file(MAKE_DIRECTORY "${WORK}/a;b")
file(READ "${SOURCE}/scfa.cmd" script)
string(REPLACE "\n" "\r\n" script "${script}")
file(WRITE "${WORK}/a;b/scfa.cmd" "${script}")
execute_process(COMMAND cmd /d /c "scfa.cmd help" WORKING_DIRECTORY "${WORK}/a;b"
  RESULT_VARIABLE status OUTPUT_VARIABLE text ERROR_VARIABLE text)
expect("a folder with a semicolon gets its reason" "${status} ${text}" "^1 .*semicolon")

# ---- health ----

function(health out)
  execute_process(COMMAND cmd /d /c "scfa.cmd health --verbose" WORKING_DIRECTORY "${SOURCE}"
    RESULT_VARIABLE status OUTPUT_VARIABLE text ERROR_VARIABLE text)
  set(${out} "${text}" PARENT_SCOPE)
endfunction()
health(text)
expect("health finds that the shared cache can be written" "${text}" "ok: the cache that all checkouts share")
file(MAKE_DIRECTORY "${WORK}/100% b")
file(TO_NATIVE_PATH "${WORK}/100% b" folder)
set(temp "$ENV{TEMP}")
set(ENV{TEMP} "${folder}")
health(text)
set(ENV{TEMP} "${temp}")
expect("health names a TEMP that LLVM cannot use" "${text}" "ERROR: the compiler cannot use a folder with a %")

# ---- Programs that run ----

set(SCFA_ROOT "${SOURCE}")
set(SCFA_HOST windows-x64)
include("${SOURCE}/cmake/launch/steps.cmake")
include("${SOURCE}/cmake/launch/systems/windows.cmake")
include("${SOURCE}/cmake/launch/commands/update.cmake")

# Starts <command>, PowerShell's words for Start-Process, and sets <out> to the number of the process.
function(start out command)
  execute_process(COMMAND powershell -NoProfile -NonInteractive -Command
    "(Start-Process -PassThru -WindowStyle Hidden ${command}).Id" OUTPUT_VARIABLE id OUTPUT_STRIP_TRAILING_WHITESPACE
    COMMAND_ERROR_IS_FATAL ANY)
  set(${out} "${id}" PARENT_SCOPE)
endfunction()
function(stop id)
  execute_process(COMMAND powershell -NoProfile -NonInteractive -Command
    "Stop-Process -Force -Id ${id}; Wait-Process -Id ${id} -ErrorAction SilentlyContinue" OUTPUT_QUIET ERROR_QUIET)
endfunction()

set(folder "${WORK}/${name}/build")
file(MAKE_DIRECTORY "${folder}")
file(TO_NATIVE_PATH "${folder}" native)
set(ENV{SCFA_TRIAL} "${native}")
scfa_program_in("${folder}" who)
expect("nobody works in a free folder" "[${who}]" "^\\[\\]$")
start(id "ping -ArgumentList '-t','127.0.0.1' -WorkingDirectory ([WildcardPattern]::Escape($env:SCFA_TRIAL))")
scfa_program_in("${folder}" who)
expect("a program that works in the folder is seen" "[${who}]" "a program that works in it")
stop(${id})
scfa_program_in("${folder}" who)
expect("and is seen no longer after its end" "[${who}]" "^\\[\\]$")

scfa_game_in_use(who)
expect("neither the game nor FAF's client runs" "[${who}]" "^\\[\\]$")
start(id "powershell -ArgumentList '-NoProfile','-Command','Start-Sleep 100000 # com.faforever.client.Main'")
scfa_game_in_use(who)
expect("FAF's client is seen by its command line" "${who}" "^FAF's client runs$")
stop(${id})

# ---- The game's launcher ----

file(WRITE "${WORK}/words.c" "#include <stdio.h>
int main(int c, char** v) { for (int i = 1; i < c; ++i) printf(\"<%s>\", v[i]); return 5; }
")
file(MAKE_DIRECTORY "${WORK}/${name}/game")
execute_process(COMMAND "${LLVM}/clang-cl.exe" /nologo words.c /Fewords.exe WORKING_DIRECTORY "${WORK}"
  OUTPUT_QUIET COMMAND_ERROR_IS_FATAL ANY)
file(COPY_FILE "${WORK}/words.exe" "${WORK}/${name}/game/words.exe")
set(data "${WORK}/faf [1] & 100% !")
file(WRITE "${data}/bin/init_faf.lua" "-- made up\n")
file(WRITE "${data}/gamedata/lua.nx2" "made up")
file(MAKE_DIRECTORY "${data}/fa/gamedata")
file(TO_NATIVE_PATH "${data}/fa" folder)
string(REPLACE "\\" "\\\\" folder "${folder}")
file(WRITE "${data}/fa_path.lua" "fa_path = \"${folder}\"\n")
file(TO_NATIVE_PATH "${data}" folder)
set(ENV{SCFA_DATA_DIR} "${folder}")
set(local "$ENV{LOCALAPPDATA}")
file(TO_NATIVE_PATH "${WORK}/${name}/local" folder)
set(ENV{LOCALAPPDATA} "${folder}")
set(launcher "${SOURCE}/tools/release/windows/scfa-launch.cmake")
execute_process(COMMAND "${CMAKE_COMMAND}" -P "${launcher}" -- --program "${WORK}/${name}/game/words.exe" --
  /windowed "a b" "" "y;z" "c\\d\\" "q\"q" "100%PATH%" RESULT_VARIABLE status OUTPUT_VARIABLE text ERROR_VARIABLE text)
expect("the game gets every option as it was typed, and its status comes back" "${status} ${text}"
  "^5 </init><.*/bin/init_faf\\.lua></windowed><a b><><y;z><c\\\\d\\\\><q\"q><100%PATH%>$")
file(GLOB_RECURSE linked "${WORK}/${name}/local/scfa-re/init/lua.nx2")
string(REGEX REPLACE "[[*?]" "[\\0]" pattern "${WORK}/${name}/local")
file(GLOB linked "${pattern}/scfa-re/init/*/gamedata/lua.nx2")
expect("the game data of a folder with such a name is linked" "${linked}" "lua\\.nx2$")

# The same folder as another computer would name it.
string(REGEX REPLACE "^([A-Za-z]):/" "//localhost/\\1$/" shared "${data}/fa")
string(REPLACE "/" "\\\\" folder "${shared}")
file(WRITE "${data}/fa_path.lua" "fa_path = \"${folder}\"\n")
execute_process(COMMAND "${CMAKE_COMMAND}" -P "${launcher}" -- --show OUTPUT_VARIABLE text ERROR_VARIABLE text)
expect("Forged Alliance on another computer is found" "${text}" "Forged Alliance: //localhost/")
set(ENV{LOCALAPPDATA} "${local}")

# ---- The linker's cache ----
# ThinLTO in the small: whatever is in the cache, the program is the one of a link without it, and nothing stops the link.

set(folder "${WORK}/lto")
file(WRITE "${folder}/one.cpp" "int two(int); int one(int n) { int s = 0; for (int i = 0; i < n; ++i) s += two(i); return s; }\n")
file(WRITE "${folder}/two.cpp" "int two(int n) { return n * n + 7; }\n")
file(WRITE "${folder}/main.cpp" "int one(int); volatile int in = 9; extern \"C\" int start() { return one(in); }\n")
execute_process(COMMAND "${LLVM}/clang-cl.exe" /nologo /O2 -flto=thin /c one.cpp two.cpp main.cpp
  WORKING_DIRECTORY "${folder}" OUTPUT_QUIET COMMAND_ERROR_IS_FATAL ANY)
set(link "${LLVM}/lld-link.exe" /nologo /Brepro /nodefaultlib /entry:start /subsystem:console /out:game.exe
  one.obj two.obj main.obj)
execute_process(COMMAND ${link} WORKING_DIRECTORY "${folder}" COMMAND_ERROR_IS_FATAL ANY)
file(SHA256 "${folder}/game.exe" plain)
set(cache "${folder}/the cache")
function(link_cached what pattern)
  file(REMOVE "${folder}/game.exe")
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DSCFA_LINK_CACHE=${cache}" -DSCFA_LINK_SYSTEM=Windows -P "${SOURCE}/cmake/ScfaLinkCached.cmake" --
    ${link} ${ARGN} WORKING_DIRECTORY "${folder}" RESULT_VARIABLE status OUTPUT_VARIABLE text ERROR_VARIABLE text)
  set(game "no program")
  if(EXISTS "${folder}/game.exe")
    file(SHA256 "${folder}/game.exe" game)
  endif()
  string(REPLACE "${plain}" "the same" game "${game}")
  expect("${what}" "${status}, ${game}, ${text}" "${pattern}")
  set(WRONG ${WRONG} PARENT_SCOPE)
endfunction()
link_cached("the program is the same with an empty cache" "^0, the same, $")
file(GLOB parts "${cache}/llvmcache-*")
expect("the parts are in the cache" "${parts}" "llvmcache-")
link_cached("and with a full one" "^0, the same, $")
foreach(part IN LISTS parts)
  file(WRITE "${part}" "damaged")
endforeach()
link_cached("damaged parts do not stop a link" "^0, the same, Linked without ")
link_cached("and are gone after it" "^0, the same, $")
file(REMOVE_RECURSE "${cache}")
file(WRITE "${cache}" "a file where the cache should be")
link_cached("a cache that cannot be made does not stop a link" "^0, the same, Linked without ")
file(REMOVE "${cache}")
link_cached("a mistake in the source does, with the linker's words" "^1, no program, .*nowhere\\.obj" nowhere.obj)

# ---- The sampler ----

file(WRITE "${WORK}/busy.c" [=[
#include <stdio.h>
#include <windows.h>
__declspec(noinline) void Work(void) {
  ULONGLONG end = GetTickCount64() + 3000; volatile int n = 0; while (GetTickCount64() < end) ++n; }
int main(int argc, char** argv) {
  for (int at = 1; at < argc; ++at) printf("[%s]", argv[at]);
  fflush(stdout); Work(); return 7; }
]=])
execute_process(COMMAND "${LLVM}/clang-cl.exe" /nologo /Zi busy.c /Febusy.exe WORKING_DIRECTORY "${WORK}"
  OUTPUT_QUIET COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" -P "${SOURCE}/tools/sampler/Build.cmake" COMMAND_ERROR_IS_FATAL ANY)
set(sampler "${SOURCE}/build/sampler-tool/scfa_sampler")
execute_process(COMMAND "${sampler}" run "${WORK}/report.txt" "${WORK}/busy.exe" "a b" "" "c\\"
  RESULT_VARIABLE status OUTPUT_VARIABLE text ERROR_VARIABLE text)
file(READ "${WORK}/report.txt" report)
expect("the sampler ends with the program, with its status and its samples" "${status} ${report}"
  "^7 .*\n== main: [0-9]+ samples.*% Work\n")
expect("the program gets its options as they are" "${text}" "^\\[a b\\]\\[\\]\\[c\\\\\\]")
execute_process(COMMAND "${sampler}" callers "${WORK}/report.folded" main Work OUTPUT_VARIABLE text)
expect("and it says who calls a function" "${text}" "^Work: .* % of it: main\n$")

if(WRONG GREATER 0)
  message(FATAL_ERROR "${WRONG} of these do not hold.")
endif()
