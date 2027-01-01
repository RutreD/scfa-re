# XZ Utils's liblzma (0BSD, COPYING.0BSD in the tree): the LZMA decoder for Forged Alliance's files as Steam sends
# them (src/steampipe), and the LZMA and LZMA2 decoders a 7z archive needs, for the Android app's import of those
# files (cmake/deps/libarchive, src/update/FaArchiveAndroid.cpp). dependencies/xz is the release archive,
# its row in cmake/settings/tools.cmake. Only the decoders, without threads, and with the sources and
# definitions xz's own CMakeLists.txt gives them; the CRCs take their portable code.

set(SCFA_XZ_DIR "${SCFA_DEPENDENCIES_DIR}/xz" CACHE PATH "Where the XZ Utils release is unpacked")
set(_xz "${SCFA_XZ_DIR}/src")
if(NOT EXISTS "${_xz}/liblzma/api/lzma.h")
  message(FATAL_ERROR "Dependencies: XZ Utils not found in ${SCFA_XZ_DIR} (cmake -P cmake/ScfaDependencies.cmake)")
endif()

set(_xz_filters x86 arm armthumb arm64 powerpc ia64 sparc riscv)
set(_xz_sources
    "${_xz}/common/tuklib_cgroup.c"
    "${_xz}/common/tuklib_physmem.c"
    "${_xz}/liblzma/check/check.c"
    "${_xz}/liblzma/check/crc32_fast.c"
    "${_xz}/liblzma/check/crc64_fast.c"
    "${_xz}/liblzma/check/sha256.c"
    "${_xz}/liblzma/common/alone_decoder.c"
    "${_xz}/liblzma/common/auto_decoder.c"
    "${_xz}/liblzma/common/block_buffer_decoder.c"
    "${_xz}/liblzma/common/block_decoder.c"
    "${_xz}/liblzma/common/block_header_decoder.c"
    "${_xz}/liblzma/common/block_util.c"
    "${_xz}/liblzma/common/common.c"
    "${_xz}/liblzma/common/easy_decoder_memusage.c"
    "${_xz}/liblzma/common/easy_preset.c"
    "${_xz}/liblzma/common/file_info.c"
    "${_xz}/liblzma/common/filter_buffer_decoder.c"
    "${_xz}/liblzma/common/filter_common.c"
    "${_xz}/liblzma/common/filter_decoder.c"
    "${_xz}/liblzma/common/filter_flags_decoder.c"
    "${_xz}/liblzma/common/hardware_physmem.c"
    "${_xz}/liblzma/common/index.c"
    "${_xz}/liblzma/common/index_decoder.c"
    "${_xz}/liblzma/common/index_hash.c"
    "${_xz}/liblzma/common/lzip_decoder.c"
    "${_xz}/liblzma/common/microlzma_decoder.c"
    "${_xz}/liblzma/common/stream_buffer_decoder.c"
    "${_xz}/liblzma/common/stream_decoder.c"
    "${_xz}/liblzma/common/stream_flags_common.c"
    "${_xz}/liblzma/common/stream_flags_decoder.c"
    "${_xz}/liblzma/common/string_conversion.c"
    "${_xz}/liblzma/common/vli_decoder.c"
    "${_xz}/liblzma/common/vli_size.c"
    "${_xz}/liblzma/delta/delta_common.c"
    "${_xz}/liblzma/delta/delta_decoder.c"
    "${_xz}/liblzma/lz/lz_decoder.c"
    "${_xz}/liblzma/lzma/lzma_decoder.c"
    "${_xz}/liblzma/lzma/lzma_encoder_presets.c"
    "${_xz}/liblzma/lzma/lzma2_decoder.c"
    "${_xz}/liblzma/simple/simple_coder.c"
    "${_xz}/liblzma/simple/simple_decoder.c")
foreach(_filter IN LISTS _xz_filters)
  list(APPEND _xz_sources "${_xz}/liblzma/simple/${_filter}.c")
endforeach()

add_library(scfa_lzma STATIC ${_xz_sources})
target_include_directories(scfa_lzma SYSTEM PUBLIC "${_xz}/liblzma/api")
target_include_directories(scfa_lzma PRIVATE
    "${_xz}/common"
    "${_xz}/liblzma/common"
    "${_xz}/liblzma/check"
    "${_xz}/liblzma/delta"
    "${_xz}/liblzma/lz"
    "${_xz}/liblzma/lzma"
    "${_xz}/liblzma/rangecoder"
    "${_xz}/liblzma/simple")
# A static library: callers declare liblzma's functions without dllimport (lzma.h).
target_compile_definitions(scfa_lzma PUBLIC LZMA_API_STATIC)
target_compile_definitions(scfa_lzma PRIVATE
    HAVE_STDBOOL_H HAVE__BOOL HAVE_STDINT_H HAVE_INTTYPES_H
    HAVE_CHECK_CRC32 HAVE_CHECK_CRC64 HAVE_CHECK_SHA256
    HAVE_DECODERS HAVE_DECODER_LZMA1 HAVE_DECODER_LZMA2 HAVE_DECODER_DELTA HAVE_LZIP_DECODER
    TUKLIB_SYMBOL_PREFIX=lzma_ TUKLIB_PHYSMEM_SYSCONF HAVE_VISIBILITY=0
    PACKAGE_NAME="XZ Utils" PACKAGE_BUGREPORT="xz@tukaani.org" PACKAGE_URL="https://tukaani.org/xz/")
foreach(_filter IN LISTS _xz_filters)
  string(TOUPPER "${_filter}" _upper)
  target_compile_definitions(scfa_lzma PRIVATE "HAVE_DECODER_${_upper}")
endforeach()
target_compile_options(scfa_lzma PRIVATE -w)
target_link_libraries(scfa_lzma PRIVATE scfa_codegen)
set_target_properties(scfa_lzma PROPERTIES FOLDER "dependencies")
