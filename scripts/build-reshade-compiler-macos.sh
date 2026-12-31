#!/bin/sh
# Build the standalone effect compiler from a local upstream checkout. No
# ReShade runtime, hooks or game integration are linked into this host tool.
set -eu
[ "$(uname -s)" = Darwin ] || { echo "macOS only" >&2; exit 1; }
src=$(cd "${1:?pass a ReShade v6.9.1 source directory}" && pwd)
[ "$(git -C "$src" rev-parse HEAD)" = 564c6c1b0c5fe5861ce3adc3ce8573ef9ecd492a ] || {
    echo 'Expected ReShade v6.9.1' >&2; exit 1
}
[ "$(git -C "$src/deps/spirv" rev-parse HEAD)" = 7845730cab6ebbdeb621e7349b7dc1a59c3377be ] || {
    echo 'Initialize the pinned deps/spirv submodule' >&2; exit 1
}
cd "$(dirname "$0")/.."
dest="$PWD/artifacts/reshade"
mkdir -p "$dest"
work=$(mktemp -d "$dest/build.XXXXXX")
cd "$work"
# Mac SDK ships alloca.h rather than malloc.h. ReShade generates version.h
# in its Windows build. The DXBC backend needs d3dcompiler, available only on
# Windows. Fail immediately if a caller requests it from the Mac binary.
printf '#include <alloca.h>\n' > malloc.h
cat > version.h <<'HEADER'
#define VERSION_MAJOR 6
#define VERSION_MINOR 9
#define VERSION_REVISION 1
#define VERSION_STRING_PRODUCT "6.9.1"
HEADER
cat > no-dxbc.cpp <<'CPP'
#include "effect_parser.hpp"
#include <cstdlib>
void reshadefx::parser::set_codegen_dxbc(unsigned, bool, int) { std::abort(); }
CPP
clang++ -std=c++17 -Wno-c++11-narrowing -O1 -DNDEBUG -I. -I"$src/source" \
    -I"$src/deps/spirv/include/spirv/unified1" "$src/tools/fxc.cpp" no-dxbc.cpp \
    "$src/source/effect_codegen_glsl.cpp" "$src/source/effect_codegen_hlsl.cpp" \
    "$src/source/effect_codegen_spirv.cpp" "$src/source/effect_expression.cpp" \
    "$src/source/effect_lexer.cpp" "$src/source/effect_parser_exp.cpp" \
    "$src/source/effect_parser_stmt.cpp" "$src/source/effect_preprocessor.cpp" \
    "$src/source/effect_symbol_table.cpp" -o "$dest/ReShadeFXC"
"$dest/ReShadeFXC" --version
