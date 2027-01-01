# Shows which lines of src/ the tests of a build with counters ran. `scfa test coverage` runs the tests, then this:
#
#   cmake -DBUILD=<build folder> -P tools/coverage/Report.cmake
#     -DOUT=<folder>    has the counters in raw/ and gets the report; without it tmp/coverage
#     -DEXTRA=<folder>  more counters (*.profraw) from runs that CTest doesn't make, as of the game client while it plays
#                       a recorded game (tests/README.md). The client then counts as a program too.
#     -DDEPTH=<number>  sums up by that many folders, without it 3, as in src/moho/sim
#
# It writes summary.txt (by file), folders.txt (by folder of src/), coverage.json (what llvm-cov counted) and html/ (line
# by line). Only a file that some program linked is in them: a folder that no test links is missing, and isn't 0 %.
#
# llvm-profdata and llvm-cov come from LLVM_ROOT when it is set, else from the folder of the build's compiler, whose
# counters another release may not read, else from PATH.

# Engine addition: https://github.com/Draiget/scfa-re/issues/940
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)

get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
if(NOT OUT)
  set(OUT "${root}/tmp/coverage")
endif()
if(NOT DEPTH)
  set(DEPTH 3)
endif()
get_filename_component(BUILD "${BUILD}" ABSOLUTE)
get_filename_component(OUT "${OUT}" ABSOLUTE)

file(GLOB compiler "${BUILD}/CMakeFiles/*/CMakeCXXCompiler.cmake")
if(NOT compiler)
  message(FATAL_ERROR "${BUILD} isn't a build folder: cmake -DBUILD=<build folder> -P tools/coverage/Report.cmake")
endif()
list(GET compiler -1 compiler)
file(STRINGS "${compiler}" compiler REGEX "^set\\(CMAKE_CXX_COMPILER \"")
string(REGEX REPLACE "^set\\(CMAKE_CXX_COMPILER \"(.*)\"\\)$" "\\1" compiler "${compiler}")
get_filename_component(compiler "${compiler}" DIRECTORY)
find_program(PROFDATA llvm-profdata HINTS "$ENV{LLVM_ROOT}/bin" "${compiler}" REQUIRED)
find_program(COV llvm-cov HINTS "$ENV{LLVM_ROOT}/bin" "${compiler}" REQUIRED)

# Runs one of the two. The words of execute_process that say where its output goes can come last.
function(run_llvm)
  execute_process(COMMAND ${ARGV} RESULT_VARIABLE status)
  if(NOT status EQUAL 0)
    message(FATAL_ERROR "${ARGV0} ended with ${status}")
  endif()
endfunction()

# ---- The counters ----

file(GLOB profiles "${OUT}/raw/*.profraw")
list(LENGTH profiles own)
if(own EQUAL 0)
  message(FATAL_ERROR "There are no counters in ${OUT}/raw. Is ${BUILD} a build with SCFA_COVERAGE, and did its tests run?")
endif()
set(extra "")
if(EXTRA)
  get_filename_component(EXTRA "${EXTRA}" ABSOLUTE)
  file(GLOB extra "${EXTRA}/*.profraw")
endif()
# This list and the one of the programs grow with the tests, and Windows takes no command line of more than 32,767
# characters: LLVM reads them from files. "1," is a weight: without one, a comma in a folder's name would end it.
set(profiles ${profiles} ${extra})
list(TRANSFORM profiles PREPEND "1,")
list(JOIN profiles "\n" profiles)
file(CONFIGURE OUTPUT "${OUT}/profiles.txt" CONTENT "${profiles}\n" @ONLY NEWLINE_STYLE LF) # Windows' line ends spoil the names
run_llvm("${PROFDATA}" merge -sparse "-input-files=${OUT}/profiles.txt" -o "${OUT}/merged.profdata")

# ---- The programs ----

# What CTest starts, as far as the build made it; scfa_test_end starts the program that comes after it
# (tools/testwatch/TestEnd.cpp). Some tests start another program, such as python3. It has no counters, and at Apple's,
# which holds the code for two kinds of processors, llvm-cov ends with an error.
get_filename_component(bin "${CMAKE_COMMAND}" DIRECTORY)
execute_process(COMMAND "${bin}/ctest" --test-dir "${BUILD}" --show-only=json-v1 OUTPUT_VARIABLE tests
                COMMAND_ERROR_IS_FATAL ANY)
string(REPLACE "[" "" tests "${tests}") # an open one would keep CMake from parting a list
set(blank "[ \r\n]*")
string(REGEX REPLACE "(\"command\"${blank}:${blank})\"[^\"]*/scfa_test_end(\\.exe)?\"${blank},${blank}" "\\1" tests "${tests}")
string(REGEX MATCHALL "\"command\"${blank}:${blank}\"[^\"]*\"" tests "${tests}")
list(TRANSFORM tests REPLACE "^.*\"([^\"]*)\"$" "\\1")
list(REMOVE_DUPLICATES tests)
file(REAL_PATH "${BUILD}" inside)
set(programs "")
foreach(program IN LISTS tests)
  if(EXISTS "${program}")
    file(REAL_PATH "${program}" real)
    cmake_path(IS_PREFIX inside "${real}" ours)
    if(ours)
      list(APPEND programs "${program}")
    endif()
  endif()
endforeach()
if(NOT programs)
  message(FATAL_ERROR "CTest starts no program of ${BUILD}")
endif()
# The test of recorded games starts headless, which counts by itself.
file(GLOB more "${BUILD}/src/headless*.exe" "${BUILD}/headless")
list(APPEND programs ${more})
if(extra)
  file(GLOB more "${BUILD}/src/main*.exe")
  list(APPEND programs ${more})
endif()
list(TRANSFORM programs REPLACE "^(.*)$" "\"-object\"\n\"\\1\"")
list(JOIN programs "\n" programs)
file(WRITE "${OUT}/objects.txt" "${programs}\n")

# ---- The report ----

# Only the engine's own code: no dependencies, tests or generated files. The last are folders of the build folder. A
# program that checkouts share names its files without the checkout (cmake/ScfaCompilerCache.cmake): -compilation-dir puts
# this one before them, so that those folders seem to be in it.
string(REGEX REPLACE "([][\\.*^$+?(){}|])" "\\\\\\1" here "${root}")
string(CONCAT ignored [[([\\/](dependencies|tests|build|_deps|tools)[\\/])|([\\/]gtest[\\/])|([\\/]deps-[^\\/]+[\\/])]]
              "|(^${here}" [[[\\/](deps|generated|online|win32-alias|x87-generated|CMakeFiles)[\\/])]])
set(words "-compilation-dir=${root}" -instr-profile "${OUT}/merged.profdata" "@${OUT}/objects.txt"
    "-ignore-filename-regex=${ignored}")
run_llvm("${COV}" report ${words} OUTPUT_FILE "${OUT}/summary.txt")
run_llvm("${COV}" export -summary-only ${words} OUTPUT_FILE "${OUT}/coverage.json")
run_llvm("${COV}" show -format=html "-output-dir=${OUT}/html" ${words} OUTPUT_QUIET)

# ---- By folder ----

# excluded.txt names files that no measured run can reach, each with its reason. Only the last row leaves them out.
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/excluded.txt" excluded REGEX "^[^#]")
list(TRANSFORM excluded REPLACE "\t.*" "")
list(TRANSFORM excluded TOLOWER)

string(TOLOWER "${root}/src/" source)
string(LENGTH "${source}" skipped)
math(EXPR deeper "${DEPTH} - 1")
set(folders "")
set(hit 0)
set(all 0)
set(hit_excluded 0)
set(all_excluded 0)
set(files_excluded 0)
set(path "")
file(READ "${OUT}/coverage.json" text)
# A row of a file has its name first and then its counts; the sum of all at the end has no name.
string(REGEX MATCHALL "\"filename\":\"[^\"]*\"|\"lines\":{[^}]*}" text "${text}")
foreach(part IN LISTS text)
  if(part MATCHES "^\"filename\":\"(.*)\"$")
    string(REGEX REPLACE "[\\/]+" "/" path "${CMAKE_MATCH_1}")
    continue()
  endif()
  string(TOLOWER "${path}" lower)
  string(FIND "${lower}" "${source}" at)
  if(path STREQUAL "" OR NOT at EQUAL 0)
    continue()
  endif()
  string(SUBSTRING "${path}" ${skipped} -1 path)
  string(REGEX MATCH "\"count\": *([0-9]+)" count "${part}")
  set(count "${CMAKE_MATCH_1}")
  string(REGEX MATCH "\"covered\": *([0-9]+)" covered "${part}")
  set(covered "${CMAKE_MATCH_1}")
  string(REPLACE "/" ";" folder "${path}")
  list(POP_BACK folder)
  list(SUBLIST folder 0 ${deeper} folder)
  list(PREPEND folder src)
  list(JOIN folder "/" folder)
  if(NOT folder IN_LIST folders)
    list(APPEND folders "${folder}")
    set("hit_${folder}" 0)
    set("all_${folder}" 0)
    set("files_${folder}" 0)
  endif()
  math(EXPR "hit_${folder}" "${hit_${folder}} + ${covered}")
  math(EXPR "all_${folder}" "${all_${folder}} + ${count}")
  math(EXPR "files_${folder}" "${files_${folder}} + 1")
  math(EXPR hit "${hit} + ${covered}")
  math(EXPR all "${all} + ${count}")
  string(SUBSTRING "${lower}" ${skipped} -1 lower)
  if("src/${lower}" IN_LIST excluded)
    math(EXPR hit_excluded "${hit_excluded} + ${covered}")
    math(EXPR all_excluded "${all_excluded} + ${count}")
    math(EXPR files_excluded "${files_excluded} + 1")
  endif()
  set(path "")
endforeach()

# Sets <out> to the text with spaces on its left, <width> characters in all.
function(right out width text)
  string(LENGTH "${text}" length)
  math(EXPR spaces "${width} - ${length}")
  if(spaces GREATER 0)
    string(REPEAT " " ${spaces} spaces)
    string(PREPEND text "${spaces}")
  endif()
  set(${out} "${text}" PARENT_SCOPE)
endfunction()

# Adds a row to <table>.
function(add_row name hit all files)
  string(LENGTH "${name}" length)
  math(EXPR spaces "40 - ${length}")
  if(spaces GREATER 0)
    string(REPEAT " " ${spaces} spaces)
    string(APPEND name "${spaces}")
  endif()
  if(all MATCHES "^[0-9]+$")
    set(tenths 0)
    if(all GREATER 0)
      math(EXPR tenths "(${hit} * 1000 + ${all} / 2) / ${all}")
    endif()
    math(EXPR whole "${tenths} / 10")
    math(EXPR tenths "${tenths} % 10")
    set(share "${whole}.${tenths}%")
  else()
    set(share cover)
  endif()
  right(hit 10 "${hit}")
  right(all 10 "${all}")
  right(share 7 "${share}")
  right(files 6 "${files}")
  string(STRIP "x${name} ${hit} ${all} ${share} ${files}" row)
  string(SUBSTRING "${row}" 1 -1 row)
  set(table "${table}${row}\n" PARENT_SCOPE)
endfunction()

if(all EQUAL 0)
  message(FATAL_ERROR "None of the programs in ${OUT}/objects.txt has a line of src/ that can be counted.")
endif()

# The folder with the most lines that ran comes first; of two with as many, the first by name.
set(order "")
foreach(folder IN LISTS folders)
  math(EXPR rank "10000000000 - ${hit_${folder}}")
  right(rank 12 "${rank}")
  list(APPEND order "${rank} ${folder}")
endforeach()
list(SORT order)
set(table "")
add_row(folder covered lines files)
foreach(folder IN LISTS order)
  string(SUBSTRING "${folder}" 13 -1 folder)
  add_row("${folder}" "${hit_${folder}}" "${all_${folder}}" "${files_${folder}}")
endforeach()
add_row("total (linked files only)" ${hit} ${all} "")
math(EXPR hit "${hit} - ${hit_excluded}")
math(EXPR all "${all} - ${all_excluded}")
add_row("total without excluded files" ${hit} ${all} "-${files_excluded}")
file(WRITE "${OUT}/folders.txt" "${table}")

file(STRINGS "${OUT}/summary.txt" total REGEX "^TOTAL")
message("${total}")
string(REPLACE "\n" ";" table "${table}")
list(SUBLIST table 0 25 table)
list(JOIN table "\n" table)
message("${table}")
list(LENGTH extra extra)
message("RESULT coverage written to ${OUT} (${own} counter files, ${extra} extra)")
