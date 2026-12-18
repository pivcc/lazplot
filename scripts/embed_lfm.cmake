# Generates a C++17 byte-array header from a pure-text .lfm file
# (avoids MSVC C2026 16,380-byte string literal limit and requires no Python/xxd).
# Usage: cmake -DINPUT_LFM=forms/MainForm.lfm -DOUTPUT_HDR=build/generated/EmbeddedMainFormLfm.hpp -P scripts/embed_lfm.cmake

if(NOT DEFINED INPUT_LFM OR NOT DEFINED OUTPUT_HDR)
    message(FATAL_ERROR "embed_lfm.cmake requires -DINPUT_LFM=... and -DOUTPUT_HDR=...")
endif()

file(READ "${INPUT_LFM}" HEX_CONTENT HEX)
string(LENGTH "${HEX_CONTENT}" HEX_LEN)
math(EXPR BYTE_COUNT "${HEX_LEN} / 2")
if(BYTE_COUNT EQUAL 0)
    message(FATAL_ERROR "embed_lfm.cmake: input file '${INPUT_LFM}' is empty")
endif()

# Convert contiguous hex string into "0xAA, 0xBB, ..." lines (16 bytes per line)
string(REGEX REPLACE "([0-9a-fA-F][0-9a-fA-F])" "0x\\1," FORMATTED "${HEX_CONTENT}")
string(REGEX REPLACE "((0x[0-9a-fA-F][0-9a-fA-F],){16})" "    \\1\n" FORMATTED "${FORMATTED}")

get_filename_component(OUT_DIR "${OUTPUT_HDR}" DIRECTORY)
file(MAKE_DIRECTORY "${OUT_DIR}")

file(WRITE "${OUTPUT_HDR}"
"// Auto-generated from ${INPUT_LFM} by scripts/embed_lfm.cmake — DO NOT EDIT
#pragma once

#include <cstddef>

namespace lazplot {

inline constexpr unsigned char kMainFormLfm[] = {
${FORMATTED}
};

inline constexpr std::size_t kMainFormLfmLen = ${BYTE_COUNT}u;

} // namespace lazplot
")
