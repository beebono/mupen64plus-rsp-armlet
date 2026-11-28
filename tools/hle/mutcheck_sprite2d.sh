#!/bin/bash
# Mutation check of the Sprite2D builds of the F3D front-end (src/hle/f3d.c, docs/ucode-sprite2d.md, docs/testing.md "Sprite2D"): builds the offline harness with each deliberate error
# (scripts/build.sh native --tools --hmut=N) and replays the captured task starts with it; every mutation must be reported (a mismatch or a decline the unmutated build does not have).
#   MUTS="570 571 ..." tools/hle/mutcheck_sprite2d.sh DIR...     (directories of task snapshots, ARMLET_HLE_CAPTURE=<dir>; FUZZ=<dir>: perturbed ones, replayed with --oracle, for the guards no game reaches)
R=$(cd "$(dirname "$0")/../.." && pwd)
[ $# -gt 0 ] || { echo "usage: MUTS='570 571 ...' $0 DIR..." >&2; exit 2; }
fail=0
for n in ${MUTS:-$(seq 570 582)}; do
    "$R/scripts/build.sh" native --tools --hmut=$n > /dev/null 2>&1 || { echo "mutation $n: build failed"; fail=1; continue; }
    out=
    for d in "$@"; do
        out+=$(find "$d" -name '*.snap' -print0 | xargs -0 systemd-run --user --scope -q -p MemoryMax=2G -p MemorySwapMax=0 timeout -s KILL ${MUT_TIMEOUT:-300} "$R/out/native-tools-hmut$n/armlet-native-replay" --quiet 2>&1)
        out+=$'\n'
    done
    nbad=$(printf '%s\n' "$out" | grep -c 'MISMATCH native vs JIT' || true)
    ndec=$(printf '%s\n' "$out" | grep -c 'DECLINED' || true)
    if [ "$nbad" -gt 0 ] || [ "$ndec" -gt 0 ]; then echo "mutation $n: caught in $nbad snapshots (+ $ndec declined)"; continue; fi
    if [ -n "$FUZZ" ] && ls "$FUZZ"/*.snap > /dev/null 2>&1; then
        out=$(REPLAY_ARGS="--oracle" REPLAY_TIMEOUT=${FUZZ_TIMEOUT:-20} "$R/tools/rsp2c/replay_each.sh" "$R/out/native-tools-hmut$n/armlet-native-replay" "$FUZZ"/*.snap 2>&1 | tail -1)
        base=$(REPLAY_ARGS="--oracle" REPLAY_TIMEOUT=${FUZZ_TIMEOUT:-20} "$R/tools/rsp2c/replay_each.sh" "$R/out/native-tools/armlet-native-replay" "$FUZZ"/*.snap 2>&1 | tail -1)
        if [ "$out" != "$base" ]; then echo "mutation $n: caught by the perturbed snapshots ($out against $base)"; continue; fi
    fi
    echo "mutation $n: NOT CAUGHT"; fail=1
done
exit $fail
