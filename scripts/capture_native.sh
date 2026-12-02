#!/usr/bin/env bash
# Capture the released Beta 3 Pro Linux editor at its default UI scale.
# Use a disposable Linux test profile with default preferences and a clean X display.
# Example:
# xvfb-run -a -s "-screen 0 1920x1080x24" bash scripts/capture_native.sh /path/to/luthier
# Dependencies: xdotool, ImageMagick (import, identify, convert) and Tesseract with English data.
set -euo pipefail

if [[ $# -lt 1 || $# -gt 2 || ! -x "$1" ]]; then
    echo "Usage: $0 /path/to/Beta-3-Pro/luthier [output-directory]" >&2
    exit 2
fi
: "${DISPLAY:?Run this script inside a dedicated Xvfb display}"
binary=$(realpath "$1")
root=$(cd "$(dirname "$0")/.." && pwd)
output=${2:-"$root/docs/assets"}
stage=$(mktemp -d)
app_pid=
cleanup() {
    local status=$?
    if [[ -n $app_pid ]]; then
        kill "$app_pid" 2>/dev/null || true
        wait "$app_pid" 2>/dev/null || true
    fi
    if (( status == 0 )); then rm -rf "$stage"; else echo "Capture diagnostics: $stage" >&2; fi
}
trap cleanup EXIT
mkdir -p "$stage/config" "$stage/data"
(cd "$(dirname "$binary")" && exec env XDG_CONFIG_HOME="$stage/config" XDG_DATA_HOME="$stage/data" "$binary") >"$stage/app.log" 2>&1 &
app_pid=$!
window=
for ((attempt=0; attempt<100; attempt++)); do
    window=$(xdotool search --onlyvisible --name '^Luthier Pro$' 2>/dev/null | head -n1 || true)
    if [[ -n "$window" ]] && xdotool getwindowgeometry "$window" | grep -q 'Geometry: 1208x754'; then break; fi
    if ! kill -0 "$app_pid" 2>/dev/null; then cat "$stage/app.log" >&2; exit 1; fi
    sleep 0.1
done
[[ -n "$window" ]] || { cat "$stage/app.log" >&2; exit 1; }
xdotool windowmove "$window" 0 0
if ! xdotool getwindowgeometry "$window" | grep -q 'Geometry: 1208x754'; then
    xdotool getwindowgeometry "$window" >&2
    echo 'Capture requires the Beta 3 Pro editor at its default 1208x754 window size.' >&2
    exit 1
fi
click() {
    xdotool mousemove "$1" "$2"
    sleep 0.15
    xdotool mousedown 1
    sleep 0.15
    xdotool mouseup 1
    sleep 0.5
}
capture() {
    xdotool mousemove 0 0
    import -silent -window "$window" "$stage/instrument-$1.png"
    [[ $(identify -format '%wx%h' "$stage/instrument-$1.png") == 1208x754 ]]
}
read_screen() {
    convert "$1" -colorspace gray -resize 180% -contrast-stretch 2%x2% png:- |
        tesseract stdin stdout -l eng --psm 11 2>/dev/null
}
sleep 2
capture easy
for attempt in 1 2 3; do
    if ! read_screen "$stage/instrument-easy.png" | grep -iE 'Welcome to Luthier|minute tour' >/dev/null; then break; fi
    click 1137 95      # Dismiss the first-run tour prompt.
    capture easy
done
click 982 55       # Open Workshop.
click 1118 165     # Dismiss the Workshop hint.
click 596 326      # Inspect the guitar's pickguard.
capture workshop
click 1140 65      # Close Workshop.
click 1159 54      # Switch to Advanced.
# Advanced can lay out two or three columns. Switching from Easy may cause a
# delayed reflow, moving the Rhythm tab between these two positions.
for x in 495 755 495; do
    click "$x" 337
    capture rhythm
    if read_screen "$stage/instrument-rhythm.png" | grep -i 'RHYTHM ENGINE' >/dev/null; then break; fi
done
easy_text=$(read_screen "$stage/instrument-easy.png")
if grep -iE 'Welcome to Luthier|minute tour' <<<"$easy_text" >/dev/null; then
    echo 'The tour prompt is still visible.' >&2; exit 1
fi
read_screen "$stage/instrument-workshop.png" | grep -i 'Pickguard:' >/dev/null || { echo 'Workshop inspector was not captured.' >&2; exit 1; }
read_screen "$stage/instrument-rhythm.png" | grep -i 'RHYTHM ENGINE' >/dev/null || { echo 'Rhythm tab was not captured.' >&2; exit 1; }
mkdir -p "$output"
cp "$stage"/instrument-*.png "$output/"
