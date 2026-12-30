#!/bin/bash
# Backup pool in the emulator: main pool down at start, main pool coming back,
# main pool going down again. Needs build_qemu built with MINEUR_QEMU=1.
cd "$(dirname "$0")/.."
Q=$(ls -d /root/.espressif/tools/qemu-xtensa/*/qemu/bin/qemu-system-xtensa | head -1)
. /home/claude/esp/env.sh >/dev/null 2>&1
(cd build_qemu && python -m esptool --chip esp32s3 merge_bin --fill-flash-size 16MB -o /tmp/flash_fo.bin @flash_args >/dev/null 2>&1)
pkill -f fake_pool.py; pkill -f qemu-system-xtensa; sleep 1
fails=0
check() { if eval "$2"; then echo "  ok    $1"; else echo "  ÉCHEC $1"; fails=$((fails+1)); fi; }
st() { curl -s -m 3 http://127.0.0.1:8080/status | python3 -c "import sys,json;d=json.load(sys.stdin);print(d['pool_in_use'], d['pool_connected'], d['pool_switches'])" 2>/dev/null; }
wait_for() { for i in $(seq 1 $2); do [ "$(st | cut -d' ' -f1-2)" = "$1" ] && return 0; sleep 2; done; return 1; }

python3 test/fake_pool.py 3334 1 /tmp/pool_backup.json > /tmp/fp_b.log 2>&1 &
(timeout 400 $Q -machine esp32s3 -drive file=/tmp/flash_fo.bin,if=mtd,format=raw -nographic -serial mon:stdio \
   -nic user,model=open_eth,hostfwd=tcp::8080-:80 < /dev/null > /tmp/q_fo.log 2>&1 &)
check "pool principal absent : passe sur le pool de secours" "wait_for 'backup True' 75"
python3 test/fake_pool.py 3333 1 /tmp/pool_main.json > /tmp/fp_m.log 2>&1 &
MAIN=$!
check "pool principal revenu : y retourne" "wait_for 'main True' 45"
kill $MAIN; sleep 1
check "pool principal coupé : repasse sur le secours" "wait_for 'backup True' 60"
echo "  état final : $(st)"
grep -a "switching\|going back" /tmp/q_fo.log | sed 's/^/  log : /' | tail -4
pkill -f qemu-system-xtensa; pkill -f fake_pool.py
exit $fails
