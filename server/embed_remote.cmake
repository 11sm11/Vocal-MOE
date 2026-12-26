# Embed server/remote.html as a C++ byte array so MSVC never hits its 16,380-byte string literal
# limit (C2026) and no Python dependency is required at build time.
#
# Invoked as: cmake -DINPUT=<remote.html> -DOUTPUT=<remote_page_data.cpp> -P embed_remote.cmake

if(NOT INPUT OR NOT OUTPUT)
    message(FATAL_ERROR "embed_remote.cmake requires -DINPUT=... and -DOUTPUT=...")
endif()

file(READ "${INPUT}" _hex HEX)
string(LENGTH "${_hex}" _hex_len)
math(EXPR _byte_count "${_hex_len} / 2")

if(_byte_count EQUAL 0)
    message(FATAL_ERROR "embed_remote.cmake: input file is empty: ${INPUT}")
endif()

string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1, " _bytes "${_hex}")
string(REGEX REPLACE ", $" "" _bytes "${_bytes}")
# CMake's regex engine has no {N} quantifier, so match 16 bytes explicitly to keep lines short on MSVC.
set(_b "0x[0-9a-f][0-9a-f], ")
set(_row "${_b}${_b}${_b}${_b}${_b}${_b}${_b}${_b}${_b}${_b}${_b}${_b}${_b}${_b}${_b}${_b}")
string(REGEX REPLACE "(${_row})" "\\1\n    " _bytes "${_bytes}")

get_filename_component(_out_dir "${OUTPUT}" DIRECTORY)
file(MAKE_DIRECTORY "${_out_dir}")

file(WRITE "${OUTPUT}" "// Generated from server/remote.html by server/embed_remote.cmake. Do not edit.
#include <cstddef>

namespace bmoe::server::detail {

extern const unsigned char k_remote_page_html[] = {
    ${_bytes}
};
extern const std::size_t k_remote_page_html_size = ${_byte_count}u;

} // namespace bmoe::server::detail
")
