#!/bin/bash
# Analysis-only compilation: retain release/Pro code paths and all sources.
set -euo pipefail
cd "$(dirname "$0")/.."

# JUCE appends -O3 for CONFIG:Release, after CMAKE_*_FLAGS_RELEASE. Using
# RelWithDebInfo keeps NDEBUG without that optimization override. These flags
# apply only to this CodeQL build; native tests and release builds are separate.
cmake -S . -B build -G Ninja \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo -DLUTHIER_EDITION=PAID \
    -DLUTHIER_LTO=OFF -DCMAKE_INTERPROCEDURAL_OPTIMIZATION=OFF \
    '-DCMAKE_C_FLAGS_RELWITHDEBINFO=-O0 -DNDEBUG' \
    '-DCMAKE_CXX_FLAGS_RELWITHDEBINFO=-O0 -DNDEBUG' \
    -DCMAKE_C_COMPILER_LAUNCHER= -DCMAKE_CXX_COMPILER_LAUNCHER= \
    -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
python3 scripts/check_codeql_build.py build/compile_commands.json .
