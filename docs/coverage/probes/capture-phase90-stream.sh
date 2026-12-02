#!/usr/bin/env bash
# Compile the same comparison probe against the supplied checkout on Linux.
# Raw doubles are written to stdout. The temporary build is removed on exit.
set -euo pipefail
if [[ $# != 1 ]]; then
    echo "Usage: $0 SOURCE_CHECKOUT > samples.f64" >&2
    exit 2
fi
target=$(cd "$1" && pwd)
probe_dir=$(cd "$(dirname "$0")" && pwd)
modules="$probe_dir/../../../ThirdParty/JUCE/modules"
build=$(mktemp -d)
trap 'rm -rf -- "$build"' EXIT
compiler=${CXX:-g++}
flags=(-std=c++17 -g0 -ffunction-sections -fdata-sections "-I$target" "-I$target/Source" "-I$modules"
       -DJUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1 -DJUCE_WEB_BROWSER=0 -DJUCE_USE_CURL=0
       -DLUTHIER_PRO=1 -DNDEBUG)

for unit in juce_core juce_core_CompilationTime; do
    "$compiler" "${flags[@]}" -O0 -c "$modules/juce_core/$unit.cpp" -o "$build/$unit.o"
done
"$compiler" "${flags[@]}" -O3 "$probe_dir/phase90-render-stream.cpp" \
    "$target/Source/ReferencePedals/Models/mxr_phase90_script.cpp" \
    "$build/juce_core.o" "$build/juce_core_CompilationTime.o" \
    -Wl,--gc-sections -lpthread -ldl -lrt -o "$build/phase90-stream"
"$build/phase90-stream"
