#!/bin/bash
# Mutation check of the four builds of docs/testing.md "S2DEX 1.05, F3DTEX/A 1.23, F3DLX 1.22, F3DEX.Rej 2.07 / 2.08": 711 .. 713 (F3DTEX/A's commands), 714 .. 716 (REJ_T208), 717 (flat_a).
#   TAMA=<dir> REJ=<dir> LL=<a snapshot> LLTEXT=<91d0...text> [LLADDR=0x8ed00] tools/hle/mutcheck_1128b.sh
# TAMA / REJ: captured task starts (ARMLET_HLE_CAPTURE) of 64 de Hakken!! Tamagotchi and of Super Bowling, replayed against their recorded results; LL: one F3DLX 1.22 task of Last Legion UX,
# the base of 120 synthetic triangle tasks (tools/hle/mksyn_ex1.py stage, --oracle; the game's own tasks draw no flat-shaded triangle).
R=$(cd "$(dirname "$0")/../.." && pwd)
fail=0
rp() { find "$2" -name '*.snap' -print0 | xargs -0 systemd-run --user --scope -q -p MemoryMax=2G -p MemorySwapMax=0 timeout -s KILL 300 "$1" --quiet 2>&1 | grep -c 'MISMATCH\|DECLINED'; }
syn() {
    export MKSYN1_A_TEXT="$LLTEXT" MKSYN1_A_DATA="${LLTEXT%.text}.data" MKSYN1_A_ADDR=${LLADDR:-0x8ed00}
    seq 1 120 | xargs -P 6 -I{} bash -c 'env $(python3 '"$R"'/tools/hle/mksyn_ex1.py stage {}) systemd-run --user --scope -q -p MemoryMax=2G -p MemorySwapMax=0 timeout -s KILL 20 '"$1"' --oracle --quiet "'"$LL"'" 2>&1 | tail -1' | grep -vc 'all equal'
}
for n in ${MUTS:-711 712 713 714 715 716 717}; do
    "$R/scripts/build.sh" native --tools --hmut=$n > /dev/null 2>&1 || { echo "mutation $n: build failed"; fail=1; continue; }
    B=$R/out/native-tools-hmut$n/armlet-native-replay
    case $n in 711|712|713) c=$(rp "$B" "$TAMA") ;; 714|715|716) c=$(rp "$B" "$REJ") ;; *) c=$(syn "$B") ;; esac
    if [ "$c" -gt 0 ]; then echo "mutation $n: caught in $c tasks"; else echo "mutation $n: NOT CAUGHT"; fail=1; fi
done
exit $fail
