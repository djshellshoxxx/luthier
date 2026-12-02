#!/bin/bash
# Configure, build, test, validate and stage Luthier on Linux or macOS.
#
# The GitHub Actions workflows (.github/workflows/) call this script step by
# step, and it runs the same way on a developer machine, so a red CI job can be
# reproduced locally with the same command.
#
# Usage: scripts/ci_build.sh [step ...]
#   deps       fetch JUCE and clap-juce-extensions into ThirdParty/ (pinned)
#   configure  CMake configure into $BUILD_DIR (Ninja, compiler cache if present)
#   build      build every plugin format, LuthierTests and LuthierRender
#   build-diagnostic  Standalone/VST3/CLAP/Tests/Render only; normal build retains AU
#   test       run the unit tests (under xvfb on a headless Linux box)
#   collect-failure-evidence  macOS failure diagnostics only (no tests rerun)
#   validate   pluginval on the VST3 (and AU on macOS), clap-validator on the CLAP
#   validate-diagnostic  explicit VST3+CLAP-only diagnostic scope; both required
#   stage      copy the built products into $DIST_DIR/<platform>/ for packaging
#   all        every step above, in order (the default)
#
# Environment (all optional):
#   BUILD_DIR            build tree                       (default: build-ci)
#   DIST_DIR             staged products                  (default: dist)
#   LOG_DIR              test and validator logs          (default: $BUILD_DIR/logs)
#   CONFIG               CMake build type                 (default: Release)
#   LUTHIER_LTO          ON / OFF link-time optimisation  (default: OFF)
#   JOBS                 parallel build jobs              (default: CPU count)
#   TEST_SHARDS          local parallel test processes, 1..8 (default: 1)
#   TEST_SHARD           run just one native shard, e.g. 2/4 (used by release CI)
#   PLUGINVAL_STRICTNESS 1..10                            (default: 5)
#   PLUGINVAL_VERSION    pluginval release tag (macOS)    (default: v1.0.4)
#   PLUGINVAL_COMMIT     pluginval source built on Linux  (default: v1.0.4's commit)
#   CLAP_VALIDATOR_VERSION                                (default: 0.4.1)
#   CLAP_VALIDATOR_ASSET_VERSION                          (default: 0.4.1-127-g152b982)
#   MACOS_ARCHS          CMAKE_OSX_ARCHITECTURES          (default: arm64;x86_64)
#   SKIP_VALIDATORS      1 = skip the validate step (no network, for instance)
set -euo pipefail

cd "$(dirname "$0")/.."

JUCE_TAG="8.0.10"
# clap-juce-extensions has no release tags; pin the commit this build was
# verified against so a new upstream commit cannot break CI without a change here.
CLAP_JUCE_EXT_COMMIT="6bde108329ff9fc24404b79b8b397261a75cf6a8"

BUILD_DIR="${BUILD_DIR:-build-ci}"
DIST_DIR="${DIST_DIR:-dist}"
LOG_DIR="${LOG_DIR:-$BUILD_DIR/logs}"
CONFIG="${CONFIG:-Release}"
LUTHIER_LTO="${LUTHIER_LTO:-OFF}"
LUTHIER_EDITION="${LUTHIER_EDITION:-PAID}"
# Keep in step with cmake/Editions.cmake (product name, plugin code). The
# packaging scripts (package_linux.sh, package_macos.sh, package_windows.ps1)
# derive the same product name from LUTHIER_EDITION to find what stage wrote.
case "$LUTHIER_EDITION" in
    PAID) PRODUCT_NAME="Luthier Pro";  PLUGIN_CODE=Lthr ;;
    FREE) PRODUCT_NAME="Luthier Free"; PLUGIN_CODE=Lthf ;;
    *) echo "ci_build.sh: LUTHIER_EDITION must be PAID or FREE" >&2; exit 1 ;;
esac
PLUGINVAL_STRICTNESS="${PLUGINVAL_STRICTNESS:-5}"
PLUGINVAL_VERSION="${PLUGINVAL_VERSION:-v1.0.4}"
# Linux builds the same pluginval (v1.0.4 and the JUCE 8.0.3 its submodule pins)
# from source with JUCE 04e167d applied (scripts/patch_pluginval_vst3_runloop.py).
# The v1.0.4 release binary frees its VST3 run loop while the event loop still
# holds a callback it copied for that pass, and segfaults on the message thread
# when it releases the last plugin instance (Tracktion/pluginval#185; release run
# 45658630418, after Fuzz parameters). Same tests, same command line.
PLUGINVAL_COMMIT="${PLUGINVAL_COMMIT:-ed19c2c16b57a6d94db391bea3ef4a80b769d5bf}"
PLUGINVAL_JUCE_COMMIT="5179f4e720d8406ebd1b5401c86aea8da6cc83c9"
CLAP_VALIDATOR_VERSION="${CLAP_VALIDATOR_VERSION:-0.4.1}"
CLAP_VALIDATOR_ASSET_VERSION="${CLAP_VALIDATOR_ASSET_VERSION:-0.4.1-127-g152b982}"
# SHA-256 of the pinned clap-validator 0.4.1-127-g152b982 release zips. A
# download is unpacked and run only when it matches; another version needs its
# own digests here. Keep the Windows digest in scripts/ci_build.ps1 in step.
CLAP_VALIDATOR_SHA256_LINUX="49edadcfb407ea0dd946ce418300e853fbd2660fa4b0d00e4f19ff8eef24ad90"  # ubuntu-22.04
CLAP_VALIDATOR_SHA256_MACOS="bbec8cd7d18274e549d5d8c12ece3cec54be966129388dd2e742b9957f2ba9f1"  # macos-universal
MACOS_ARCHS="${MACOS_ARCHS:-arm64;x86_64}"
TOOLS_DIR="${TOOLS_DIR:-$BUILD_DIR/tools}"

case "$(uname -s)" in
    Darwin) PLATFORM=macos ;;
    Linux)  PLATFORM=linux ;;
    *) echo "ci_build.sh: unsupported platform $(uname -s); use scripts/ci_build.ps1 on Windows" >&2; exit 1 ;;
esac

if [ -z "${JOBS:-}" ]; then
    if [ "$PLATFORM" = macos ]; then JOBS="$(sysctl -n hw.ncpu)"; else JOBS="$(nproc)"; fi
fi

ARTEFACTS="$BUILD_DIR/Luthier_artefacts/$CONFIG"

# The first invocation in this CI job establishes the oldest eligible report.
# Reuse it across deps/build/test; local invocations use a fresh process key.
# The marker contains only a timestamp and a hash of public CI job identifiers.
native_start_marker="$LOG_DIR/native-job-start.json"
if [ "$PLATFORM" = macos ]; then
    python3 scripts/collect_native_failure_evidence.py mark --marker "$native_start_marker" --output "$LOG_DIR/native-failure-evidence" \
        --job-key "${GITHUB_RUN_ID:-local-$$}:${GITHUB_RUN_ATTEMPT:-0}:${GITHUB_JOB:-manual}" \
        || echo "warning: native failure evidence start marker unavailable" >&2
fi

# Best effort only: diagnostics must never replace the failing native exit.
# The workflow may call this step under failure() after an early regression
# crash as well; it already uploads LOG_DIR, including this sanitized subset.
do_collect_failure_evidence() {
    [ "$PLATFORM" = macos ] || return 0
    python3 scripts/collect_native_failure_evidence.py collect --marker "$native_start_marker" \
        --output "$LOG_DIR/native-failure-evidence" \
        --log "$LOG_DIR/unit-tests.log" --log "$LOG_DIR/release-regressions.log" --log "$LOG_DIR/render-cli.log" \
        || echo "warning: native failure evidence collection unavailable" >&2
    return 0
}

step() { printf '\n==> %s\n' "$*"; }

#------------------------------------------------------------------------------
do_deps() {
    step "Fetching JUCE $JUCE_TAG and clap-juce-extensions"
    mkdir -p ThirdParty
    if [ ! -f ThirdParty/JUCE/CMakeLists.txt ]; then
        git clone --depth 1 --branch "$JUCE_TAG" https://github.com/juce-framework/JUCE.git ThirdParty/JUCE
    fi
    if [ ! -f ThirdParty/clap-juce-extensions/CMakeLists.txt ]; then
        git clone https://github.com/free-audio/clap-juce-extensions.git ThirdParty/clap-juce-extensions
        git -C ThirdParty/clap-juce-extensions checkout -q "$CLAP_JUCE_EXT_COMMIT"
        git -C ThirdParty/clap-juce-extensions submodule update --init --recursive --depth 1
    fi
}

do_configure() {
    step "Configuring $BUILD_DIR ($CONFIG, LTO $LUTHIER_LTO)"
    local args=(-S . -B "$BUILD_DIR" -G Ninja
                -DCMAKE_BUILD_TYPE="$CONFIG"
                -DLUTHIER_LTO="$LUTHIER_LTO"
                -DLUTHIER_EDITION="$LUTHIER_EDITION"
                -DCMAKE_EXPORT_COMPILE_COMMANDS=ON)

    if command -v ccache >/dev/null; then
        args+=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
    fi

    if [ "$PLATFORM" = macos ]; then
        # One universal binary per format (installer.md 2.2).
        args+=("-DCMAKE_OSX_ARCHITECTURES=$MACOS_ARCHS" -DCMAKE_OSX_DEPLOYMENT_TARGET=10.13)
    else
        # clang is what the Linux setup uses; fall back to the default compiler.
        if command -v clang++ >/dev/null; then
            args+=(-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++)
        fi
    fi

    mkdir -p "$LOG_DIR"
    cmake "${args[@]}" 2>&1 | tee "$LOG_DIR/configure.log"
}

build_targets() {
    local targets=(Luthier_VST3 Luthier_Standalone LuthierTests LuthierRender)
    [ "$PLATFORM" = macos ] && [ "${1:-0}" != 1 ] && targets+=(Luthier_AU)
    # LUTHIER_NO_CLAP=1: release builds that do not ship CLAP skip the target,
    # so neither clap-validator nor packaging sees one.
    [ -d ThirdParty/clap-juce-extensions ] && [ "${LUTHIER_NO_CLAP:-0}" != 1 ] && targets+=(Luthier_CLAP)
    echo "${targets[@]}"
}

do_build() {
    local targets
    read -r -a targets <<< "$(build_targets "${1:-0}")"
    step "Building ${targets[*]} with $JOBS jobs"
    # -k 0: keep going after a failed compile so one CI run surfaces every
    # compiler error, not just the first. A successful build is unaffected.
    mkdir -p "$LOG_DIR"
    cmake --build "$BUILD_DIR" --config "$CONFIG" --parallel "$JOBS" --target "${targets[@]}" -- -k 0 \
        2>&1 | tee "$LOG_DIR/build.log"

    # Configure lays out an empty CLAP bundle (resources, Info.plist) even when
    # its target is not built; remove it so validate/stage/package see no CLAP.
    if [ "${LUTHIER_NO_CLAP:-0}" = 1 ]; then
        rm -rf "$ARTEFACTS/CLAP"
    fi

    if [ "$PLATFORM" = macos ]; then
        # Resources are copied into each bundle after JUCE has signed it, which
        # breaks the seal. An ad-hoc signature keeps the bundles loadable on
        # Apple Silicon for the validators; release packaging re-signs them
        # with the Developer ID (scripts/package_macos.sh).
        for b in "$ARTEFACTS/VST3/${PRODUCT_NAME}.vst3" "$ARTEFACTS/AU/${PRODUCT_NAME}.component" \
                 "$ARTEFACTS/CLAP/${PRODUCT_NAME}.clap" "$ARTEFACTS/Standalone/${PRODUCT_NAME}.app"; do
            [ -e "$b" ] && codesign --force --deep --sign - "$b"
        done
    fi
}

# The test runner interleaves its registration order. Compare the completed
# names in each child, including duplicates, with the same slice of --list.
run_parallel_tests() {
    local n="$1"
    shift
    local base i home expected actual rc=0
    local pids=()
    base="$(mktemp -d "${TMPDIR:-/tmp}/luthier-shards.XXXXXXXX")" || return 1
    if ! "$@" --list > "$LOG_DIR/unit-tests-list.log" 2>&1; then
        cat "$LOG_DIR/unit-tests-list.log" >&2
        rmdir "$base"
        return 1
    fi
    local total
    total=$(awk '/^[0-9]+ tests$/ {print $1}' "$LOG_DIR/unit-tests-list.log")
    if ! [[ "$total" =~ ^[1-9][0-9]*$ ]] || [ "$total" -lt "$n" ]; then
        echo "Unable to partition ${total:-empty} tests into $n nonempty shards" >&2
        rmdir "$base"
        return 1
    fi
    local registry="$base/registry"
    awk '/ :: /' "$LOG_DIR/unit-tests-list.log" > "$registry"
    if [ "$(wc -l < "$registry" | tr -d '[:space:]')" != "$total" ]; then
        echo "Test registry does not contain the $total names its summary reports" >&2
        rm -rf "$base"
        return 1
    fi
    for ((i=1; i<=n; ++i)); do
        home="$base/$i"
        (
            mkdir -p "$home/tmp" "$home/Documents" "$home/.config" "$home/.local/share" \
                     "$home/.local/state" "$home/.cache" || exit 1
            export HOME="$home" CFFIXED_USER_HOME="$home" TMPDIR="$home/tmp"
            export XDG_CONFIG_HOME="$home/.config" XDG_DATA_HOME="$home/.local/share" XDG_CACHE_HOME="$home/.cache"
            export XDG_STATE_HOME="$home/.local/state"
            export LUTHIER_TEST_MANIFEST="$home/completed.list"
            if [ "$1" = xvfb-run ]; then
                shift
                # Concurrent -a probes from the same start can choose the same display.
                xvfb-run -n "$((100 + 10 * i))" "$@" "--shard=$i/$n"
            else
                "$@" "--shard=$i/$n"
            fi
        ) > "$LOG_DIR/unit-tests-shard-$i.log" 2>&1 &
        pids+=("$!")
    done
    for ((i=1; i<=n; ++i)); do
        wait "${pids[i-1]}" || {
            echo "Shard $i/$n exited with status $?" >&2
            rc=1
        }
        cat "$LOG_DIR/unit-tests-shard-$i.log" || rc=1
        awk -v n="$n" -v i="$i" '(NR-1) % n == i-1' "$registry" > "$base/expected.list"
        if ! cmp -s "$base/expected.list" "$base/$i/completed.list"; then
            echo "Shard $i/$n execution did not match its registered tests" >&2
            diff -u "$base/expected.list" "$base/$i/completed.list" | head -40 >&2
            rc=1
        fi
        expected=$(( (total+n-i)/n ))
        actual=$(awk '/^ ALL PASSED$/ {if (getline && $0 ~ /^ [0-9]+ tests, [0-9]+ checks,/) print $1}' "$LOG_DIR/unit-tests-shard-$i.log")
        if [[ "$actual" != "$expected" ]]; then
            echo "Shard $i/$n expected $expected passed tests, found ${actual:-no successful summary}" >&2
            rc=1
        fi
    done
    rm -rf "$base"
    return "$rc"
}

do_test() {
    mkdir -p "$LOG_DIR"
    local runner="$BUILD_DIR/LuthierTests_artefacts/$CONFIG/LuthierTests"
    [ "$PLATFORM" = macos ] && [ -d "$runner.app" ] && runner="$runner.app/Contents/MacOS/LuthierTests"
    step "Running the unit tests ($runner)"

    local wrap=()
    if [ "$PLATFORM" = linux ] && [ -z "${DISPLAY:-}" ]; then
        wrap=(xvfb-run -a -s "-screen 0 1920x1080x24")
    fi

    # TEST_SHARD=i/n runs one interleaved slice of the suite (release.yml
    # spreads the multi-hour suite across parallel jobs).
    local select=()
    [ -z "${TEST_SHARD:-}" ] || select=("--shard=$TEST_SHARD")

    local shards="${TEST_SHARDS:-1}"
    if ! [[ "$shards" =~ ^[1-8]$ ]] || [[ "$shards" != 1 && -n "${TEST_SHARD:-}" ]]; then
        echo "TEST_SHARDS must be 1..8; a parallel run cannot also select TEST_SHARD" >&2
        return 2
    fi
    set +e
    local rc
    if [ "$shards" -gt 1 ]; then
        run_parallel_tests "$shards" ${wrap[@]+"${wrap[@]}"} "$runner" 2>&1 | tee "$LOG_DIR/unit-tests.log"
        rc=$?
    else
        ${wrap[@]+"${wrap[@]}"} "$runner" ${select[@]+"${select[@]}"} 2>&1 | tee "$LOG_DIR/unit-tests.log"
        rc=$?
    fi

    # Failure recap: re-print every [FAIL] row and its indented detail lines,
    # plus the summary, at the very end of the step. The per-test rows print
    # thousands of lines up, above the tail a truncated log viewer shows; this
    # keeps the failing names visible at the bottom so a CI failure can be read
    # without downloading the whole log.
    if [ "$rc" -ne 0 ] && [ -f "$LOG_DIR/unit-tests.log" ]; then
        local recap
        # [FAIL] <test> plus the indented failure lines that follow it (both the
        # "line N:" CHECK details and custom ctx.fail() messages), then the
        # summary. -A8 catches multi-assertion failures and free-form messages.
        recap="$(grep -nE -A8 '\[FAIL\]|[0-9]+ of [0-9]+ tests failed' "$LOG_DIR/unit-tests.log" || true)"
        echo "===== UNIT TEST FAILURE RECAP ====="
        printf '%s\n' "$recap"
        echo "===== END FAILURE RECAP ====="

        # Also surface the recap as a GitHub Actions error annotation. The
        # per-test rows and this recap sit thousands of lines above the end of
        # the job (the validators below run even on a test failure, by design),
        # and the full log is not always downloadable (restricted egress blocks
        # the log/artifact blob host). Annotations are readable from the
        # check-runs API regardless, so the failing names are never lost.
        if [ -n "${GITHUB_ACTIONS:-}" ] && [ -n "$recap" ]; then
            local enc="$recap"
            enc="${enc//'%'/%25}"
            enc="${enc//$'\r'/%0D}"
            enc="${enc//$'\n'/%0A}"
            echo "::error title=Unit tests failed (${LUTHIER_EDITION:-?}/${PLATFORM})::${enc}"
        fi
    fi

    # SPEC-SWEEP (TROUBLESHOOTING TS-1): the documented install paths match the installers.
    cmake -P scripts/check_packaging_paths.cmake || rc=1

    # SPEC-SWEEP (README RM-17): luthier-render's documented flags, end to end.
    local render="$BUILD_DIR/LuthierRender_artefacts/$CONFIG/LuthierRender"
    if [ -x "$render" ]; then
        step "Smoke-testing luthier-render"
        cmake -DRENDER="$render" -DMIDI="$PWD/Tools/testdata/two_bars.mid" \
              -DOUT_DIR="$BUILD_DIR/render-cli-smoke" -P scripts/render_cli_smoke.cmake \
              2>&1 | tee "$LOG_DIR/render-cli.log"
        [ "${PIPESTATUS[0]}" -eq 0 ] || rc=1
    fi
    if [ "$rc" -ne 0 ]; then
        do_collect_failure_evidence
    fi
    set -e
    return "$rc"
}

# Called through fetch_pluginval's $(...): set -e does not apply there, so every
# failure returns, and everything but the path goes to stderr.
build_pluginval_linux() {
    local exe="$1" src="$TOOLS_DIR/pluginval-src" build="$TOOLS_DIR/pluginval-build"
    local launcher=()
    command -v ccache >/dev/null && launcher=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
    rm -rf "$src" && mkdir -p "$src" || return 1
    git -C "$src" init -q && git -C "$src" fetch -q --depth 1 https://github.com/Tracktion/pluginval "$PLUGINVAL_COMMIT" \
        && git -C "$src" checkout -q FETCH_HEAD || return 1
    mkdir -p "$src/modules/juce" && git -C "$src/modules/juce" init -q \
        && git -C "$src/modules/juce" fetch -q --depth 1 https://github.com/juce-framework/JUCE "$PLUGINVAL_JUCE_COMMIT" \
        && git -C "$src/modules/juce" checkout -q FETCH_HEAD || return 1
    python3 scripts/patch_pluginval_vst3_runloop.py "$src/modules/juce" || return 1
    cmake -S "$src" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release ${launcher[@]+"${launcher[@]}"} || return 1
    cmake --build "$build" --target pluginval --parallel "$JOBS" || return 1
    cp "$build/pluginval_artefacts/Release/pluginval" "$exe" && chmod +x "$exe"
}

fetch_pluginval() {
    local exe
    case "$PLATFORM" in
        # Named for the source and the fix, so a cached release binary is never reused.
        linux) exe="$TOOLS_DIR/pluginval-${PLUGINVAL_COMMIT:0:12}-runloop-fix" ;;
        macos) exe="$TOOLS_DIR/pluginval.app/Contents/MacOS/pluginval" ;;
    esac
    if [ ! -x "$exe" ] && [ "$PLATFORM" = linux ]; then
        mkdir -p "$TOOLS_DIR"
        build_pluginval_linux "$exe" >&2 || { echo "pluginval: source build failed" >&2; return 1; }
    elif [ ! -x "$exe" ]; then
        local zip; [ "$PLATFORM" = linux ] && zip=pluginval_Linux.zip || zip=pluginval_macOS.zip
        mkdir -p "$TOOLS_DIR"
        curl -fsSL -o "$TOOLS_DIR/$zip" \
             "https://github.com/Tracktion/pluginval/releases/download/$PLUGINVAL_VERSION/$zip"
        unzip -oq "$TOOLS_DIR/$zip" -d "$TOOLS_DIR"
        chmod +x "$exe"
    fi
    echo "$exe"
}

fetch_clap_validator() {
    local exe="$TOOLS_DIR/clap-validator"
    if [ ! -x "$exe" ]; then
        local platform archive expected actual found
        if [ "$PLATFORM" = linux ]; then
            platform="ubuntu-22.04"; expected="$CLAP_VALIDATOR_SHA256_LINUX"
        else
            platform="macos-universal"; expected="$CLAP_VALIDATOR_SHA256_MACOS"
        fi
        archive="clap-validator-$CLAP_VALIDATOR_ASSET_VERSION-$platform.zip"
        mkdir -p "$TOOLS_DIR"
        curl -fsSL -o "$TOOLS_DIR/$archive" \
             "https://github.com/free-audio/clap-validator/releases/download/$CLAP_VALIDATOR_VERSION/$archive"
        # Nothing from the download is unpacked or run unless it is the pinned zip.
        # Called through $(...), where set -e does not apply: every failure returns.
        if [ "$PLATFORM" = linux ]; then
            actual="$(sha256sum "$TOOLS_DIR/$archive" | cut -d' ' -f1)"
        else
            actual="$(shasum -a 256 "$TOOLS_DIR/$archive" | cut -d' ' -f1)"
        fi
        if [ -z "$expected" ] || [ "$actual" != "$expected" ]; then
            echo "clap-validator: $archive SHA-256 is ${actual:-unavailable}, expected $expected; refusing to unpack it" >&2
            rm -f "$TOOLS_DIR/$archive"
            return 1
        fi
        unzip -oq "$TOOLS_DIR/$archive" -d "$TOOLS_DIR"
        # The Linux/macOS zips wrap a .tar.gz rather than the bare binary.
        local tarball
        while IFS= read -r tarball; do
            tar -xzf "$tarball" -C "$TOOLS_DIR"
        done < <(find "$TOOLS_DIR" -maxdepth 1 -type f -name 'clap-validator-*.tar.gz')
        found="$(find "$TOOLS_DIR" -type f -name clap-validator ! -path "$exe" -print -quit)"
        [ -z "$found" ] || mv -f "$found" "$exe"
        # Called through $(...), so an error here would otherwise be swallowed.
        [ -f "$exe" ] || { echo "clap-validator not found in $archive" >&2; return 1; }
        chmod +x "$exe"
    fi
    echo "$exe"
}

do_validate() {
    # Explicit diagnostic scope only; the normal validate/all paths retain AU.
    local diagnostic="${1:-0}"
    if [ "$diagnostic" = 1 ]; then
        [ "${SKIP_VALIDATORS:-0}" != 1 ] || { echo "Diagnostic validators cannot be skipped" >&2; return 1; }
        [ -e "$ARTEFACTS/VST3/${PRODUCT_NAME}.vst3" ] && [ -e "$ARTEFACTS/CLAP/${PRODUCT_NAME}.clap" ] || {
            echo "Diagnostic validation requires both VST3 and CLAP" >&2; return 1;
        }
    fi
    if [ "${SKIP_VALIDATORS:-0}" = 1 ]; then
        step "Skipping validators (SKIP_VALIDATORS=1)"
        return 0
    fi
    mkdir -p "$LOG_DIR"
    local failed=0 pluginval
    local native_args=()
    if [ "$diagnostic" = 1 ] && [ "$PLATFORM" = macos ]; then
        case "${MACOS_DIAGNOSTIC_ARCH:-}" in arm64|x86_64) ;; *) echo "Verified native architecture required" >&2; return 1 ;; esac
        native_args=(arch "-$MACOS_DIAGNOSTIC_ARCH")
    fi
    pluginval="$(fetch_pluginval)"
    if [ "${#native_args[@]}" != 0 ]; then
        lipo "$pluginval" -verify_arch "$MACOS_DIAGNOSTIC_ARCH" || return 1
    fi

    local wrap=()
    if [ "$PLATFORM" = linux ] && [ -z "${DISPLAY:-}" ]; then
        wrap=(xvfb-run -a -s "-screen 0 1920x1080x24")
    fi

    local plugins=("$ARTEFACTS/VST3/${PRODUCT_NAME}.vst3")
    [ "$PLATFORM" = macos ] && [ "$diagnostic" != 1 ] && plugins+=("$ARTEFACTS/AU/${PRODUCT_NAME}.component")

    for p in "${plugins[@]}"; do
        local name; name="$(basename "$p")"
        step "pluginval strictness $PLUGINVAL_STRICTNESS: $name"
        if [ "$PLATFORM" = macos ] && [ "${name##*.}" = component ]; then
            # auval (and so pluginval's AU scan) only sees components installed
            # where the system looks for them.
            mkdir -p "$HOME/Library/Audio/Plug-Ins/Components"
            rm -rf "$HOME/Library/Audio/Plug-Ins/Components/$name"
            cp -R "$p" "$HOME/Library/Audio/Plug-Ins/Components/"
            p="$HOME/Library/Audio/Plug-Ins/Components/$name"
            killall -9 AudioComponentRegistrar 2>/dev/null || true
            auval -a > "$LOG_DIR/auval-list.log" 2>&1 || true
            # type, subtype (the edition's plugin code), manufacturer.
            auval -strict -v aumu "$PLUGIN_CODE" Ltha 2>&1 | tee "$LOG_DIR/auval.log" || failed=1
        fi
        set +e
        # pluginval's --validate command line always validates in this process
        # (CommandLineValidator uses ValidationType::inProcess); the flag below
        # only changes the GUI's validator, so leaving it off on Linux isolates
        # nothing. A plugin crash fails the run either way. The Linux validator
        # is built with the fix for its own run-loop crash (fetch_pluginval).
        local isolation_args=()
        [ "$PLATFORM" = linux ] || isolation_args+=(--validate-in-process)
        if [ "${#native_args[@]}" != 0 ]; then
            { printf '%q ' "${native_args[@]}" "$pluginval" --strictness-level "$PLUGINVAL_STRICTNESS" "${isolation_args[@]}" --timeout-ms 600000 --output-dir "$LOG_DIR" --validate "$p"; printf '\n'; } >> "$LOG_DIR/native-validator-commands.log"
        fi
        ${wrap[@]+"${wrap[@]}"} ${native_args[@]+"${native_args[@]}"} "$pluginval" --strictness-level "$PLUGINVAL_STRICTNESS" \
            "${isolation_args[@]}" --timeout-ms 600000 \
            --output-dir "$LOG_DIR" --validate "$p" 2>&1 | tee "$LOG_DIR/pluginval-$name.log"
        local pluginval_rc=${PIPESTATUS[0]}
        [ "$pluginval_rc" -eq 0 ] || failed=1
        # Diagnostic only (the failure above stands): pluginval's own signal handler exits
        # without an OS crash report, so a macOS validator crash is re-run once under lldb,
        # which stops at the fault first and records the faulting backtrace. 30 min cap.
        if [ "$pluginval_rc" -ne 0 ] && [ "$PLATFORM" = macos ] && command -v lldb >/dev/null \
           && grep -Eq 'pluginval received|Segmentation fault|Bus error' "$LOG_DIR/pluginval-$name.log"; then
            step "pluginval crashed on $name: re-running under lldb for a backtrace (diagnostic)"
            perl -e 'alarm shift; exec @ARGV' 1800 lldb --batch -o run -k 'thread backtrace' -k 'thread backtrace all' -k 'kill' -- \
                "$pluginval" --strictness-level "$PLUGINVAL_STRICTNESS" "${isolation_args[@]}" --timeout-ms 600000 \
                --validate "$p" > "$LOG_DIR/pluginval-$name-lldb.log" 2>&1 || true
        fi
        set -e
    done

    local clap="$ARTEFACTS/CLAP/${PRODUCT_NAME}.clap"
    if [ -e "$clap" ]; then
        local validator; validator="$(fetch_clap_validator)"
        if [ "${#native_args[@]}" != 0 ]; then
            lipo "$validator" -verify_arch "$MACOS_DIAGNOSTIC_ARCH" || return 1
            { printf '%q ' "${native_args[@]}" "$validator" validate "$clap"; printf '\n'; } >> "$LOG_DIR/native-validator-commands.log"
        fi
        step "clap-validator: $clap"
        set +e
        # Quieten clap-validator's per-call DEBUG trace (thousands of
        # "TODO: Handle request_flush()" lines) so it does not bury the rest of
        # the job log; override with RUST_LOG=debug when a validator hang needs
        # tracing.
        RUST_LOG="${RUST_LOG:-error}" ${wrap[@]+"${wrap[@]}"} ${native_args[@]+"${native_args[@]}"} "$validator" validate "$clap" 2>&1 | tee "$LOG_DIR/clap-validator.log"
        [ "${PIPESTATUS[0]}" -eq 0 ] || failed=1
        set -e
    fi

    return "$failed"
}

do_stage() {
    local out="$DIST_DIR/$PLATFORM"
    step "Staging products into $out"
    rm -rf "$out"
    mkdir -p "$out"
    # PRODUCT_NAME has a space ("Luthier Pro"): every expansion below is quoted,
    # or the word-split names match nothing and the bundles are silently skipped.
    [ -e "$ARTEFACTS/VST3/${PRODUCT_NAME}.vst3" ] || {
        echo "ci_build.sh stage: $ARTEFACTS/VST3/${PRODUCT_NAME}.vst3 is missing (LUTHIER_EDITION=$LUTHIER_EDITION); build it first" >&2
        return 1
    }
    for f in "VST3/${PRODUCT_NAME}.vst3" "CLAP/${PRODUCT_NAME}.clap" "AU/${PRODUCT_NAME}.component"; do
        [ -e "$ARTEFACTS/$f" ] && cp -R "$ARTEFACTS/$f" "$out/"
    done
    if [ "$PLATFORM" = macos ]; then
        cp -R "$ARTEFACTS/Standalone/${PRODUCT_NAME}.app" "$out/"
    else
        cp "$ARTEFACTS/Standalone/$PRODUCT_NAME" "$out/luthier"
    fi
    # The console app's file is named after its target (LuthierRender); it
    # ships as luthier-render, the name its --help and the docs use.
    local render="$BUILD_DIR/LuthierRender_artefacts/$CONFIG/LuthierRender"
    [ -e "$render" ] && cp "$render" "$out/luthier-render"

    # One copy of the factory content, shared by every format; the installers
    # put it where IrLibrary::searchForResources looks.
    cp -R Resources "$out/Resources"
    rm -f "$out"/Resources/icon*.png "$out"/Resources/*.ico

    # Strip the per-bundle copies the build made, keeping JUCE's moduleinfo.json:
    # the installed plugins read the shared copy.
    for b in "$out/${PRODUCT_NAME}.vst3" "$out/${PRODUCT_NAME}.component" "$out/${PRODUCT_NAME}.clap" "$out/${PRODUCT_NAME}.app"; do
        [ -d "$b/Contents/Resources" ] || continue
        for d in BodyIRs CabIRs Examples Fonts Guitars Parts Practice Presets Tunes; do
            rm -rf "$b/Contents/Resources/$d"
        done
        # Our icons came along with the content copy; a bundle's own icon
        # (macOS) is the .icns JUCE generates, which is kept.
        rm -f "$b/Contents/Resources/icon.png" "$b/Contents/Resources/icon_small.png" \
              "$b/Contents/Resources/luthier.ico"
        # Removing files from a signed bundle breaks its seal: re-sign ad hoc.
        # scripts/package_macos.sh signs again with the Developer ID.
        [ "$PLATFORM" = macos ] && codesign --force --deep --sign - "$b"
    done
    echo "$CONFIG" > "$out/BUILD_CONFIG"
}

#------------------------------------------------------------------------------
steps=("$@")
[ ${#steps[@]} -eq 0 ] && steps=(all)

for s in "${steps[@]}"; do
    case "$s" in
        deps)      do_deps ;;
        configure) do_configure ;;
        build)     do_build ;;
        build-diagnostic) do_build 1 ;;
        test)      do_test ;;
        collect-failure-evidence) do_collect_failure_evidence ;;
        validate)  do_validate ;;
        validate-diagnostic) do_validate 1 ;;
        stage)     do_stage ;;
        all)       do_deps; do_configure; do_build; do_test; do_validate; do_stage ;;
        *) echo "ci_build.sh: unknown step '$s'" >&2; exit 2 ;;
    esac
done
