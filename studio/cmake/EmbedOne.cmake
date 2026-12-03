# Invoked by lb_embed_files() in script mode: converts IN into a C++ byte array.
file(READ "${IN}" hex HEX)
string(LENGTH "${hex}" hex_len)
math(EXPR size "${hex_len} / 2")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
# Break into lines so compilers and editors stay happy.
string(REGEX REPLACE "((0x..,){32})" "\\1\n" bytes "${bytes}")
file(WRITE "${OUT}" "// Generated from ${IN}. Do not edit.\n#include <span>\nnamespace ${NS} {\nstatic const unsigned char k_${SYM}[${size} + 1] = {\n${bytes}0x00};\nstd::span<const unsigned char> ${SYM}() { return {k_${SYM}, ${size}}; }\n}\n")
