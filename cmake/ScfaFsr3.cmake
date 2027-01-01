# scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
# Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
# Engine addition: https://github.com/Draiget/scfa-re/issues/1113
#
# scfa_fsr3_shaders: a header with the shaders of dependencies/fsr3, for src/scfa/gal/upscale/Fsr3Sources.cpp. CMake
# writes it, as the oldest compilers of cmake/settings/tools.cmake have no #embed.

include_guard(GLOBAL)

set(_scfa_fsr3_folder "${PROJECT_SOURCE_DIR}/dependencies/fsr3")
set(_scfa_fsr3_files
  ffx_common_types.h
  ffx_core.h
  ffx_core_gpu_common.h
  ffx_core_hlsl.h
  ffx_core_portability.h
  fsr3upscaler/ffx_fsr3upscaler_accumulate.h
  fsr3upscaler/ffx_fsr3upscaler_callbacks_hlsl.h
  fsr3upscaler/ffx_fsr3upscaler_common.h
  fsr3upscaler/ffx_fsr3upscaler_luma_instability.h
  fsr3upscaler/ffx_fsr3upscaler_luma_pyramid.h
  fsr3upscaler/ffx_fsr3upscaler_prepare_inputs.h
  fsr3upscaler/ffx_fsr3upscaler_prepare_reactivity.h
  fsr3upscaler/ffx_fsr3upscaler_reproject.h
  fsr3upscaler/ffx_fsr3upscaler_resources.h
  fsr3upscaler/ffx_fsr3upscaler_sample.h
  fsr3upscaler/ffx_fsr3upscaler_shading_change.h
  fsr3upscaler/ffx_fsr3upscaler_shading_change_pyramid.h
  fsr3upscaler/ffx_fsr3upscaler_upsample.h
  passes/ffx_fsr3upscaler_accumulate_pass.hlsl
  passes/ffx_fsr3upscaler_luma_instability_pass.hlsl
  passes/ffx_fsr3upscaler_luma_pyramid_pass.hlsl
  passes/ffx_fsr3upscaler_prepare_inputs_pass.hlsl
  passes/ffx_fsr3upscaler_prepare_reactivity_pass.hlsl
  passes/ffx_fsr3upscaler_shading_change_pass.hlsl
  passes/ffx_fsr3upscaler_shading_change_pyramid_pass.hlsl
  spd/ffx_spd.h)
set(_scfa_fsr3_text "")
foreach(_file IN LISTS _scfa_fsr3_files)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_scfa_fsr3_folder}/${_file}")
  file(READ "${_scfa_fsr3_folder}/${_file}" _text)
  string(APPEND _scfa_fsr3_text "{\"${_file}\", R\"fsr3(${_text})fsr3\"},\n")
endforeach()
file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/fsr3-generated/fsr3-shaders.inc" CONTENT "@_scfa_fsr3_text@" @ONLY)
add_library(scfa_fsr3_shaders INTERFACE)
target_include_directories(scfa_fsr3_shaders INTERFACE "${CMAKE_BINARY_DIR}/fsr3-generated")
