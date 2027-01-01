# Makes the macOS icon, AppIcon.icns with every size macOS asks for, from the project's logo:
#   cmake -DLOGO=<png> -DICON=<icns> -P cmake/ScfaMacosIcon.cmake
# The client's bundle (cmake/ScfaPosixClient.cmake) runs it once a build; the packaged app (cmake/ScfaMacosApp.cmake)
# takes the same file.
set(_iconset "${ICON}.iconset/AppIcon.iconset")
file(REMOVE_RECURSE "${ICON}.iconset")
file(MAKE_DIRECTORY "${_iconset}")
foreach(_size 16 32 128 256 512)
  math(EXPR _double "${_size} * 2")
  foreach(_pair "${_size};icon_${_size}x${_size}.png" "${_double};icon_${_size}x${_size}@2x.png")
    list(GET _pair 0 _pixels)
    list(GET _pair 1 _file)
    execute_process(COMMAND sips -z ${_pixels} ${_pixels} "${LOGO}" --out "${_iconset}/${_file}"
      OUTPUT_QUIET RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
      message(FATAL_ERROR "sips could not make ${_file} from ${LOGO}")
    endif()
  endforeach()
endforeach()
execute_process(COMMAND iconutil -c icns "${_iconset}" -o "${ICON}" RESULT_VARIABLE _rc)
file(REMOVE_RECURSE "${ICON}.iconset")
if(NOT _rc EQUAL 0)
  message(FATAL_ERROR "iconutil could not make ${ICON}")
endif()
