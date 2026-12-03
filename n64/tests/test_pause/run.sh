#!/usr/bin/env bash
# The pause test (README.md): builds this project with the editor's CLI, runs it in ares and prints what it
# printed: one line per test, the RDP's busy times (zero in ares, which does not time the RDP) and DONE.
#   n64/tests/test_pause/run.sh [path/to/pyrite64]
# N64_INST must point at the libdragon toolchain, and ares must be on the PATH. Exits 1 if a test failed.
set -u

HERE="$(cd "$(dirname "$0")" && pwd)"
EDITOR="${1:-$HERE/../../../pyrite64}"
EDITOR="$(cd "$(dirname "$EDITOR")" && pwd)/$(basename "$EDITOR")"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

if ! (cd "$(dirname "$EDITOR")" && "$EDITOR" --cli --cmd build "$HERE/project.p64proj") > "$WORK/editor.log" 2>&1; then
  echo "FAIL build"
  grep -E 'error|ERR' "$WORK/editor.log" | head -5
  exit 1
fi

log="$WORK/ares.log"
# a private copy of the settings: ares writes its settings file back on exit
settings="$WORK/ares-settings.bml"
cp "${XDG_DATA_HOME:-$HOME/.local/share}/ares/settings.bml" "$settings" 2>/dev/null || : > "$settings"
timeout 120 ares --no-file-prompt --settings-file "$settings" --setting Audio/Mute=true --setting Input/Defocus=Allow \
  --setting DebugServer/Enabled=false --system "Nintendo 64" "$HERE/test_pause.z64" > "$log" 2>&1 &
pid=$!
for _ in $(seq 1 60); do
  grep -q '\[pause test\] DONE' "$log" 2>/dev/null && break
  sleep 1
done
# only this run's emulator: timeout passes the signal on (the emulator runs as ares-simd)
kill "$pid" 2>/dev/null
wait "$pid" 2>/dev/null

grep '\[pause test\]' "$log"
grep -qE '\[pause test\] DONE: ([0-9]+) of \1 passed' "$log"
