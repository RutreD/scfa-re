# SCFA_LINKER_CACHE: ThinLTO compiles each part of the engine in the linker, and with it takes a part that was compiled
# before from the cache that all checkouts share, instead of compiling all of them again after a change of one file.
#
# The linker names a part by a digest of all that it is compiled from: the code, what the other files give to it, the
# linker's options and its version. So the program has the same bytes with and without the cache, and one folder serves
# every checkout. A build for others has it off, as every preset that is no scfa-re command's.
#
# clean and health know it as an entry of the shared cache (cmake/ScfaCache.cmake). Its name has a digest of LLVM's
# version, since another version takes nothing from it. How large it grows is in cmake/ScfaLinkCached.cmake, which each link runs through.

# Lets every program of this folder and the folders below it be linked with the cache.
function(scfa_use_linker_cache)
  include(ScfaCache)
  string(SHA256 digest "${CMAKE_CXX_COMPILER_VERSION}")
  set(entry "built/thinlto-${digest}")
  scfa_cache_path(folder "${entry}")
  if(NOT folder) # nothing is shared, and scfa_cache_open has said why
    return()
  endif()
  scfa_cache_use(thinlto "${entry}")
  set(size_arg "")
  set(size "${SCFA_LINKER_CACHE_SIZE}")
  if(size STREQUAL "")
    set(size "$ENV{SCFA_LINKER_CACHE_SIZE}")
  endif()
  if(NOT size STREQUAL "")
    if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
      message(STATUS "SCFA_LINKER_CACHE_SIZE=${size} is ignored on macOS (Apple's linker uses a relative limit)")
    elseif(size MATCHES "^[1-9][0-9]*[kmgKMG]?$")
      set(size_arg "-DSCFA_LINK_CACHE_SIZE=${size}")
    else()
      message(NOTICE "NOTE: ignoring invalid SCFA_LINKER_CACHE_SIZE='${size}' (expected positive integer with optional k/m/g suffix)")
    endif()
  endif()
  foreach(language C CXX)
    set(CMAKE_${language}_LINKER_LAUNCHER "${CMAKE_COMMAND}" "-DSCFA_LINK_CACHE=${folder}"
      "-DSCFA_LINK_SYSTEM=${CMAKE_SYSTEM_NAME}" ${size_arg}
      -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ScfaLinkCached.cmake" -- PARENT_SCOPE)
  endforeach()
endfunction()
