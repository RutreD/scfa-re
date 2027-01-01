# scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
# Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
# Added in our engine implementation (https://github.com/Draiget/scfa-re/issues/1256): the parts of SDL3 that the game has.
#
#   scfa_choose_sdl_parts()          before add_subdirectory(<SDL3>)
#   scfa_check_sdl_parts(<folder>)   after it, with the folder of its sources
#
# SDL leaves out in silence what it has no headers for, and takes what it happens to find: the same commit gave another
# program on another computer. So each part that depends on the computer is switched here, for all systems alike, and one
# that is on and was not found stops the configure.

include_guard(GLOBAL)

function(_scfa_sdl value)
  foreach(name IN LISTS ARGN)
    set(SDL_${name} ${value} CACHE BOOL "" FORCE) # in a build folder made before the change too
  endforeach()
endfunction()

function(scfa_choose_sdl_parts)
  _scfa_sdl(ON STATIC)
  _scfa_sdl(OFF SHARED TEST_LIBRARY TESTS EXAMPLES INSTALL)
  # The game has no controllers, cameras and sensors; with HIDAPI SDL would look for libusb. The power subsystem stays on: a
  # computer with a battery starts on the Balanced visual preset (src/platform/Power.h).
  _scfa_sdl(OFF CAMERA JOYSTICK HAPTIC SENSOR HIDAPI)
  # Sound is XACT and DirectSound on Windows, and FAudio over SDL elsewhere.
  if(SCFA_PLATFORM_WINDOWS)
    _scfa_sdl(OFF AUDIO)
  else()
    _scfa_sdl(ON AUDIO)
  endif()
  # Of Linux: what tools/linux/toolchain.sh does not install, and so no package of the game has.
  _scfa_sdl(OFF JACK SNDIO FRIBIDI LIBTHAI IBUS LIBURING)
endfunction()

function(scfa_check_sdl_parts folder)
  # Elsewhere, and on Android, all of them are in the system's SDK, without which nothing builds.
  if(NOT SCFA_PLATFORM_LINUX OR SCFA_PLATFORM_ANDROID)
    return()
  endif()
  set(missing "")
  foreach(part ALSA PULSEAUDIO PIPEWIRE DBUS LIBUDEV KMSDRM WAYLAND WAYLAND_LIBDECOR X11 X11_XCURSOR X11_XDBE X11_XFIXES
               X11_XINPUT X11_XRANDR X11_XSCRNSAVER X11_XSHAPE X11_XSYNC X11_XTEST)
    get_directory_property(found DIRECTORY "${folder}" DEFINITION HAVE_${part})
    if(NOT found)
      list(APPEND missing ${part})
    endif()
  endforeach()
  if(missing)
    list(JOIN missing ", " missing)
    message(FATAL_ERROR "SDL3 found no headers for ${missing} on this computer, and the game would do without. "
      "`tools/linux/toolchain.sh --client` installs them where there is apt. Elsewhere install the packages of your system "
      "for those in the list of that script. Then configure with --fresh.")
  endif()
endfunction()
