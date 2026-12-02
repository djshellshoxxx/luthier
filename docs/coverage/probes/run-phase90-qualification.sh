#!/usr/bin/env bash
# Build and run the production phaser's CPU and numerical soak probes on Linux.
# Usage: bash docs/coverage/probes/run-phase90-qualification.sh OUTPUT_DIRECTORY
set -euo pipefail

if [[ $# != 1 ]]; then
    echo "Usage: $0 OUTPUT_DIRECTORY" >&2
    exit 2
fi
mkdir -p "$1"
output=$(cd "$1" && pwd)
cd "$(dirname "$0")/../../.."
modules=ThirdParty/JUCE/modules
flags=(-std=c++17 -g0 -ffunction-sections -fdata-sections -I. -ISource "-I$modules"
       -DJUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1 -DJUCE_WEB_BROWSER=0 -DJUCE_USE_CURL=0
       -DLUTHIER_PRO=1 -DNDEBUG)
compiler=${CXX:-g++}

# Use the native suite's real thread-local new/delete instrumentation. Its
# containing file also registers unrelated full-processor tests.
python3 - "$output/allocation-hook.cpp" <<'PY'
from pathlib import Path
import sys

text = Path("Source/Tests/CircuitTests.cpp").read_text()
start = text.index("namespace\n{\n    thread_local long threadAllocationCount")
end = text.index("namespace\n{\n    /** The spec's reference guitar", start)
Path(sys.argv[1]).write_text("#include <cstdlib>\n#include <new>\n#include <cstddef>\n" + text[start:end])
PY

for unit in juce_core juce_core_CompilationTime; do
    "$compiler" "${flags[@]}" -O0 -c "$modules/juce_core/$unit.cpp" -o "$output/$unit.o"
done
"$compiler" -std=c++17 -O3 -g0 -c "$output/allocation-hook.cpp" -o "$output/alloc.o"
"$compiler" "${flags[@]}" -O3 -c Source/ReferencePedals/Models/mxr_phase90_script.cpp -o "$output/phaser.o"

for probe in actual soak; do
    "$compiler" "${flags[@]}" -O3 -c "docs/coverage/probes/phase90-e58-$probe.cpp" -o "$output/$probe.o"
    "$compiler" -Wl,--gc-sections "$output/$probe.o" "$output/phaser.o" "$output/alloc.o" \
        "$output/juce_core.o" "$output/juce_core_CompilationTime.o" -lpthread -ldl -lrt -o "$output/$probe"
    "$output/$probe" | tee "$output/$probe.log"
done

# The original CPU reporter intentionally returns success after printing its
# timings. Apply the actual acceptance threshold only after both probes finish.
python3 - "$output/actual.log" <<'PY'
import re
import sys
from pathlib import Path

log = Path(sys.argv[1]).read_text()
trials = [float(p) for p in re.findall(r"^CPU trial\d+ stereo_phase\d+ (\d+\.\d+)%", log, re.M)]
passed = sum(p < 0.4 for p in trials)
print(f"CPU trials below 0.4% of one core: {passed}/{len(trials)}")
sys.exit(0 if len(trials) == 10 and passed == 10 else 1)
PY
