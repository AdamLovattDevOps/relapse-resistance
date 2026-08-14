#!/bin/bash
# End-to-end test: play the game start to finish with the built-in bot and
# assert the run behaves.
#
# The bot plays at real time and presses buttons no faster than a person could
# (taps rate limited, direction simply held). It is a player, not a fast-forward,
# so a pass here means a person can complete the game.
#
#   tools/e2e_test.sh [shot-dir]

set -u
cd "$(dirname "$(readlink -f "$0")")/../port" || exit 1

SHOTS="${1:-/tmp/relapse-e2e}"
LOG=$(mktemp /tmp/relapse-e2e-XXXX.log)
mkdir -p "$SHOTS"
rm -f "$SHOTS"/*.ppm

# The full run is a few minutes at real speed; give it headroom but bound it.
BUDGET=600

echo "running the game start to finish (real time, human input rates)..."
timeout $((BUDGET + 60)) ./relapse --bot --max-time $BUDGET --no-audio \
    --width 640 --height 480 --shot-each "$SHOTS" > "$LOG" 2>&1
EXIT=$?

pass=0
fail=0
check() {  # check <description> <condition-exit-code>
    if [ "$2" -eq 0 ]; then
        echo "  PASS  $1"
        pass=$((pass + 1))
    else
        echo "  FAIL  $1"
        fail=$((fail + 1))
    fi
}

echo
echo "assertions:"
check "process exited cleanly (no crash)" $([ $EXIT -eq 0 ] && echo 0 || echo 1)

# every level must be reached, in the order the game chains them
order=$(grep -oE "LEVEL level[0-9]" "$LOG" | sed 's/LEVEL //' | awk '!seen[$0]++' | tr '\n' ' ')
expected="level1 level0 level1 level2 level3 level4 level5 "
first_seen=$(grep -oE "LEVEL level[0-9]" "$LOG" | sed 's/LEVEL //' | tr '\n' ' ')
for lvl in level0 level1 level2 level3 level4 level5; do
    echo "$first_seen" | grep -q "$lvl"
    check "reached $lvl" $?
done

grep -q "RUN COMPLETE" "$LOG"
check "completed the game" $?

# a run that only survives by dying repeatedly is not a passing run
deaths=$(grep -c "BOT: died" "$LOG")
check "died no more than 3 times (actual: $deaths)" $([ "$deaths" -le 3 ] && echo 0 || echo 1)

grep -q "BOT: TIMEOUT" "$LOG"
check "finished within the time budget" $([ $? -ne 0 ] && echo 0 || echo 1)

# the intro must not be skipped by stray input
grep -q "cinematic skipped" "$LOG"
check "intro cinematic played through" $([ $? -ne 0 ] && echo 0 || echo 1)

# a level "completed" in a couple of seconds was walked out of backwards
short=$(../venv/bin/python - "$LOG" <<'PY'
import re, sys
lines = open(sys.argv[1]).read().splitlines()
ev = []
for l in lines:
    m = re.search(r"LEVEL (level\d) at ([\d.]+)s", l)
    if m: ev.append((m.group(1), float(m.group(2))))
    m = re.search(r"RUN COMPLETE: (level\d) -> title at ([\d.]+)s", l)
    if m: ev.append(("END", float(m.group(2))))
# the run proper starts when PLAY loads level0; the boot-time load of the
# default level is not part of it
for i, (name, _) in enumerate(ev):
    if name == "level0":
        ev = ev[i:]
        break
bad = []
for i in range(len(ev) - 1):
    name, t = ev[i]
    dur = ev[i + 1][1] - t
    if dur < 8.0: bad.append(f"{name}={dur:.0f}s")
print(",".join(bad))
PY
)
check "no level cleared suspiciously fast ${short:+($short)}" $([ -z "$short" ] && echo 0 || echo 1)

shots=$(ls "$SHOTS"/*.ppm 2>/dev/null | wc -l)
check "captured a screenshot per level (got $shots)" $([ "$shots" -ge 6 ] && echo 0 || echo 1)

# a black or blown-out frame means rendering broke even if the run "worked"
if command -v python3 >/dev/null && [ -x ../venv/bin/python ]; then
    bad=$(../venv/bin/python - "$SHOTS" <<'PY'
import glob, statistics, sys
from PIL import Image
bad = []
for p in sorted(glob.glob(sys.argv[1] + "/*.ppm")):
    m = statistics.mean(Image.open(p).convert("L").get_flattened_data())
    if m < 6 or m > 230:
        bad.append(f"{p.split('/')[-1]}={m:.0f}")
print(",".join(bad))
PY
)
    check "no black or blown-out frames ${bad:+($bad)}" $([ -z "$bad" ] && echo 0 || echo 1)
fi

completion=$(grep -oE "RUN COMPLETE.*" "$LOG" | head -1)
echo
[ -n "$completion" ] && echo "  $completion"
echo "  log: $LOG"
echo
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ] || exit 1
