#!/bin/bash
# vxcheck_all.sh REPLAY OUTDIR SNAP...: tools/indy/vxcheck.py for every task snapshot (the native run's carried lanes against the interpreter's registers at every triangle);
# prints the snapshots with a wrong lane and the totals. REPLAY = out/native-tools/armlet-native-replay. ROM-derived logs: OUTDIR belongs in test-output/.
R=$1; O=$2; shift 2
D=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$O"
one() {
    n=$(basename "$1" .snap)
    HLE_INDY_VXLOG=1 "$R" "$1" 2>&1 | grep -a '^VXL' > "$O/$n.nat"
    ARMLET_HLE_INTERP=1 HLE_RSP_VDUMP=1d8 "$R" "$1" 2>&1 | grep -a '^VD 1d8' > "$O/$n.int"
    echo "$n $(python3 "$D/vxcheck.py" "$O/$n.nat" "$O/$n.int" | tr '\n' ' ')" > "$O/$n.res"
    rm -f "$O/$n.nat" "$O/$n.int"
}
export -f one; export R O D
printf '%s\n' "$@" | xargs -P 6 -I{} bash -c 'one "$1"' _ {}
cat "$O"/*.res | awk '{t++; if ($0 !~ /wrong known lane: 0 /) {b++; print}} END {print t " snapshots, " b+0 " with a wrong known lane"}'
