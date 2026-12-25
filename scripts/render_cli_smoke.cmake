# SPEC-SWEEP (README RM-17, USER_MANUAL UM-53, spec SP-137): a smoke test for
# luthier-render, run by CTest (test LuthierRenderCli) and by ci_build.sh's test step.
#
#   cmake -DRENDER=<path to LuthierRender> -DMIDI=<a .mid> -DOUT_DIR=<scratch dir>
#         -P scripts/render_cli_smoke.cmake
#
# Every documented flag is exercised: --help, --list-presets, --list-guitars,
# --list-phrases, --audition/--guitar/--verbose, --midi/--preset/--out, and an
# unknown option must fail.

foreach(var RENDER MIDI OUT_DIR)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "render_cli_smoke: -D${var}=... is required")
    endif()
endforeach()

file(REMOVE_RECURSE "${OUT_DIR}")
file(MAKE_DIRECTORY "${OUT_DIR}")

function(run_ok name)
    execute_process(COMMAND "${RENDER}" ${ARGN}
                    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "luthier-render ${name} failed (${rc}):\n${out}\n${err}")
    endif()
    set(LAST_OUT "${out}" PARENT_SCOPE)
endfunction()

function(expect_wav file min_bytes)
    if(NOT EXISTS "${file}")
        message(FATAL_ERROR "no file was written at ${file}")
    endif()
    file(SIZE "${file}" size)
    if(size LESS ${min_bytes})
        message(FATAL_ERROR "${file} is only ${size} bytes")
    endif()
    file(READ "${file}" magic LIMIT 4 HEX)
    if(NOT magic STREQUAL "52494646")   # "RIFF"
        message(FATAL_ERROR "${file} is not a WAV file")
    endif()
endfunction()

run_ok(--help --help)
if(NOT LAST_OUT MATCHES "--midi" OR NOT LAST_OUT MATCHES "--list-presets")
    message(FATAL_ERROR "--help does not describe the documented flags:\n${LAST_OUT}")
endif()

run_ok(--list-presets --list-presets)
if(NOT LAST_OUT MATCHES "Modern Metal Chug")
    message(FATAL_ERROR "--list-presets did not list the factory bank:\n${LAST_OUT}")
endif()

run_ok(--list-guitars --list-guitars)
run_ok(--list-phrases --list-phrases)

run_ok(--audition --audition "Single Note" --guitar "Vintage Single-Cut" --tail 0.5 --verbose
       --out "${OUT_DIR}/audition.wav")
expect_wav("${OUT_DIR}/audition.wav" 20000)

# Two bars at 120 bpm plus a one-second tail: about 5 s of 48 kHz stereo 24-bit.
run_ok(--midi --midi "${MIDI}" --preset "Modern Metal Chug" --tail 1 --out "${OUT_DIR}/riff.wav")
expect_wav("${OUT_DIR}/riff.wav" 1000000)

# --tempo reaches the synced effects: this preset's delay repeats every half beat. The
# same command renders the same file, so a different file is the tempo's doing.
run_ok(--tempo --audition "Single Note" --preset "Ambient Swell" --tail 1 --tempo 120 --out "${OUT_DIR}/tempo_a.wav")
run_ok(--tempo --audition "Single Note" --preset "Ambient Swell" --tail 1 --tempo 120 --out "${OUT_DIR}/tempo_b.wav")
run_ok(--tempo --midi "${MIDI}" --preset "Ambient Swell" --tail 1 --out "${OUT_DIR}/tempo_c.wav")
run_ok(--tempo --midi "${MIDI}" --preset "Ambient Swell" --tail 1 --tempo 90 --out "${OUT_DIR}/tempo_d.wav")
foreach(take a b c d)
    file(SHA256 "${OUT_DIR}/tempo_${take}.wav" tempo_${take})
endforeach()
if(NOT tempo_a STREQUAL tempo_b)
    message(FATAL_ERROR "the same render came out different")
endif()
if(tempo_c STREQUAL tempo_d)
    message(FATAL_ERROR "--tempo does not reach the synced effects")
endif()

foreach(bad 0 19 301 -5)
    execute_process(COMMAND "${RENDER}" --audition "Single Note" --tempo ${bad} --out "${OUT_DIR}/bad.wav"
                    RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
    if(rc EQUAL 0 OR EXISTS "${OUT_DIR}/bad.wav")
        message(FATAL_ERROR "--tempo ${bad} was accepted")
    endif()
endforeach()

execute_process(COMMAND "${RENDER}" --no-such-flag RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
if(rc EQUAL 0)
    message(FATAL_ERROR "an unknown option was accepted")
endif()

#-------------------------------------------------------------------------------
# cli-tools.md: the notation converter / inspector, end to end.
run_ok(--list-formats --list-formats)
if(NOT LAST_OUT MATCHES "[.]gp5" OR NOT LAST_OUT MATCHES "[.]mxl" OR NOT LAST_OUT MATCHES "[.]md")
    message(FATAL_ERROR "--list-formats did not list the formats:\n${LAST_OUT}")
endif()

run_ok(--inspect --inspect "${MIDI}")
if(NOT LAST_OUT MATCHES "Notes" OR NOT LAST_OUT MATCHES "Tuning")
    message(FATAL_ERROR "--inspect did not report the file:\n${LAST_OUT}")
endif()

# Convert the sample MIDI to a tab, then convert that tab back to MIDI.
run_ok(--convert-mid-to-tab --convert "${MIDI}" --to tab --out "${OUT_DIR}")
if(NOT EXISTS "${OUT_DIR}/two_bars.tab")
    message(FATAL_ERROR "--convert did not write two_bars.tab")
endif()

run_ok(--convert-tab-to-mid --convert "${OUT_DIR}/two_bars.tab" --to midi --out "${OUT_DIR}/back")
if(NOT EXISTS "${OUT_DIR}/back/two_bars.mid")
    message(FATAL_ERROR "--convert did not round-trip tab back to MIDI")
endif()

# A dotted export directory must survive conversion, even when initially empty.
file(MAKE_DIRECTORY "${OUT_DIR}/exports.v1")
run_ok(--convert-dotted-dir --convert "${MIDI}" --to gp --out "${OUT_DIR}/exports.v1")
run_ok(--inspect-gp --inspect "${OUT_DIR}/exports.v1/two_bars.gp")
if(NOT LAST_OUT MATCHES "Format +Guitar Pro 7/8")
    message(FATAL_ERROR "--inspect reported the wrong Guitar Pro format:\n${LAST_OUT}")
endif()
run_ok(--convert-explicit-dir --convert "${MIDI}" --to tab --out "${OUT_DIR}/new.versions/")
if(NOT EXISTS "${OUT_DIR}/new.versions/two_bars.tab")
    message(FATAL_ERROR "--convert did not honour a trailing directory separator")
endif()

file(MAKE_DIRECTORY "${OUT_DIR}/keep.this")
execute_process(COMMAND "${RENDER}" --audition "Single Note" --out "${OUT_DIR}/keep.this"
                RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
if(rc EQUAL 0 OR NOT IS_DIRECTORY "${OUT_DIR}/keep.this")
    message(FATAL_ERROR "audio rendering accepted a directory as its output file")
endif()

# A failed render must preserve an existing take.
file(WRITE "${OUT_DIR}/previous.wav" "keep the previous take")
execute_process(COMMAND "${RENDER}" --audition "Single Note" --depth 7 --out "${OUT_DIR}/previous.wav"
                RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
file(READ "${OUT_DIR}/previous.wav" existing)
if(rc EQUAL 0 OR NOT existing STREQUAL "keep the previous take")
    message(FATAL_ERROR "failed audio render overwrote its destination")
endif()

# --validate: a good file exits 0, a garbage file exits nonzero.
run_ok(--validate-good --validate "${MIDI}")
file(WRITE "${OUT_DIR}/garbage.tab" "@@@ not a tab @@@\n")
execute_process(COMMAND "${RENDER}" --validate "${OUT_DIR}/garbage.tab"
                RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
if(rc EQUAL 0)
    message(FATAL_ERROR "--validate passed a garbage file")
endif()

file(REMOVE_RECURSE "${OUT_DIR}")
message(STATUS "luthier-render smoke test passed")
