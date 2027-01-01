# cmake/ScfaCheckPlanPaths.cmake refuses a build plan that takes something of this computer alone, and lets the others pass:
# with made-up plans of a few lines (https://github.com/Draiget/scfa-re/issues/1256). ctest runs it as `plan_paths`:
#
#   cmake -DWORK=<a folder of its own> -P tests/launch/plan-paths.cmake
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)
get_filename_component(source "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
file(REMOVE_RECURSE "${WORK}")

set(other /opt/homebrew/Cellar/libusb/1.0.30)
set(chosen /mnt/sdk)
set(compiler /opt/llvm)
set(system "-isystem /usr/lib/x86/include")
if(CMAKE_HOST_WIN32)
  set(other C:/vcpkg/installed/libusb)
  set(chosen D:/sdk)
  set(compiler "D:/LLVM 23")
  set(system "\"-imsvc$ENV{ProgramFiles}/Windows Kits/10/Include\"")
endif()

# <says> is what the check has to say about a plan with <line>, "" when it is right.
function(expect says line)
  math(EXPR number "${number} + 1")
  set(number ${number} PARENT_SCOPE)
  set(build "${WORK}/${number}")
  file(WRITE "${build}/CMakeCache.txt" "CMAKE_COMMAND:INTERNAL=${CMAKE_COMMAND}\nSCFA_GIT:FILEPATH=/own/bin/git\n"
    "SCFA_WINSDK_DIR:PATH=${chosen}\nOTHER_DIR:PATH=${other}\n")
  file(WRITE "${build}/CMakeFiles/4.0/CMakeCXXCompiler.cmake" "set(CMAKE_CXX_COMPILER \"${compiler}/bin/clang++\")\n")
  string(REPLACE ":/" "$:/" line "${line}") # as Ninja has it
  file(WRITE "${build}/build.ninja" "build a.o: CXX a.cpp\n  INCLUDES = -I${source}/src\n${line}\n")
  file(WRITE "${build}/CMakeFiles/rules.ninja" "rule CXX\n  command = \"${compiler}/bin/clang++\" $FLAGS -c $in\n")
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DBUILD=${build}" -P "${source}/cmake/ScfaCheckPlanPaths.cmake"
    RESULT_VARIABLE status OUTPUT_VARIABLE said ERROR_VARIABLE said)
  if(says STREQUAL "" AND NOT status EQUAL 0)
    message(SEND_ERROR "It refuses a right plan, ${line}:\n${said}")
  elseif(NOT says STREQUAL "")
    string(TOLOWER "${says}" says)
    string(TOLOWER "${said}" lower)
    string(FIND "${lower}" "  ${says}\n" at)
    if(status EQUAL 0 OR at EQUAL -1)
      message(SEND_ERROR "It does not name ${says} in a plan with ${line}:\n${said}")
    endif()
  endif()
endfunction()

set(number 0)
expect("" "  FLAGS = -O2 ${system} -ffile-prefix-map=${source}/=src/")
expect("" "  LINK_LIBRARIES = lib/a.a ../b.a -lm")
expect("" "  DEFINES = -DNAMED=\"${other}/include\"") # a text in the program, and nothing that is taken
expect("" "  INCLUDES = -I${chosen}/include")
expect("${other}/include" "  INCLUDES = -I${source}/src -isystem ${other}/include")
expect("${other}/include" "  INCLUDES = -I${other}/include -I${source}/src")
expect("${other}/lib/libusb.a" "  LINK_LIBRARIES = lib/a.a ${other}/lib/libusb.a -lm")
expect("${other}/lib" "  LINK_PATH = -L${other}/lib")
expect("${other}/lib" "  LINK_FLAGS = -B/usr/bin -Wl,-rpath,${other}/lib")
expect("${other}/bin/tool" "  COMMAND = cd ${source} && ${other}/bin/tool --all")
# A folder that only begins like one that is allowed.
expect("${source}-other/include" "  INCLUDES = -I${source}-other/include")
if(NOT CMAKE_HOST_WIN32)
  expect("" "  COMMAND = cd ${source} && /own/bin/git status")
  expect("/own/bin/tool" "  COMMAND = cd ${source} && /own/bin/tool status")
endif()
if(CMAKE_HOST_APPLE)
  expect("" "  LINK_FLAGS = -pthread \"-B/usr/bin\" -dead_strip")
  expect("LINK_FLAGS = -pthread" "  LINK_FLAGS = -pthread") # any ld that PATH has first
endif()
if(CMAKE_HOST_LINUX)
  expect("/usr/local/include" "  INCLUDES = -isystem /usr/local/include")
endif()
