# Compile the actual allocator in isolation, not scfa_engine; these are host tests.
# Each filter runs in a fresh process because the allocator owns global state.
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  # The engine build has gtest_main; the standalone lua_arena/ project fetches the same release, LIBRARY googletest of
  # cmake/settings/tools.cmake.
  if(NOT TARGET gtest_main)
    include(FetchContent)
    include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaTools.cmake")
    scfa_library_of(_library googletest)
    set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    set(gtest_force_shared_crt OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(googletest
      URL ${_library_URLS}
      URL_HASH SHA256=${_library_SHA256})
    FetchContent_MakeAvailable(googletest)
    if(MSVC)
      target_compile_options(gtest PRIVATE /EHsc)
      target_compile_options(gtest_main PRIVATE /EHsc)
    endif()
  endif()
  find_package(Threads REQUIRED)

  # scfa_lua_arena_host_test(<target> <source> <suite> <case>...): one executable, one CTest per case.
  function(scfa_lua_arena_host_test target source suite)
    add_executable(${target} EXCLUDE_FROM_ALL ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/${source})
    target_compile_features(${target} PRIVATE cxx_std_20)
    if(WIN32)
      # LuaArena.cpp defines WIN32_LEAN_AND_MEAN before Windows.h itself.
      target_compile_definitions(${target} PRIVATE NOMINMAX)
    endif()
    if(MSVC)
      target_compile_options(${target} PRIVATE /EHsc)
    endif()
    target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../src)
    target_link_libraries(${target} PRIVATE gtest_main Threads::Threads)
    set_target_properties(${target} PROPERTIES FOLDER "Tests/Memory")
    foreach(_case IN LISTS ARGN)
      add_test(NAME ${suite}_${_case} COMMAND ${target} --gtest_filter=${suite}.${_case})
      set_tests_properties(${suite}_${_case} PROPERTIES LABELS "LuaArenaHost" TIMEOUT 120)
    endforeach()
  endfunction()

  scfa_lua_arena_host_test(scfa_lua_arena_large_run_tests LuaArenaLargeRunTests.cpp LuaArenaLargeRun
    FullCapacity FailedRequestOrder HostHeapFailure Oversize CrossThreadFree)
  scfa_lua_arena_host_test(scfa_lua_arena_pressure_tests LuaArenaPressureTests.cpp LuaArenaPressure
    RandomizedOccupancyOracle)
  scfa_lua_arena_host_test(scfa_lua_arena_reuse_tests LuaArenaReuseTests.cpp LuaArenaReuse
    FullCapacity MixedSizes OversizedRejected ConcurrentReuse GatheredFreesKeepTheOrder)
endif()
