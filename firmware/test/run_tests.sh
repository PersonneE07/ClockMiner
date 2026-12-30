#!/bin/bash
# Every check before a release, in one go:
#   1. host tests (hashing, stratum vectors, pile, gestures, block clock)
#   2. firmware builds (ball and emulator)
#   3. emulator run against the fake pool: self-tests, valid shares, status,
#      settings page (French and English), live screen, update over Wi-Fi
# Usage: test/run_tests.sh [--host-only]      Exit code 0 only if everything passed.

FW="$(cd "$(dirname "$0")/.." && pwd)"
T="$FW/test"
WORK=/tmp/mineur_tests
QEMU=/root/.espressif/tools/qemu-xtensa/esp_develop_9.2.2_20250817/qemu/bin/qemu-system-xtensa
CJSON=/home/claude/esp/esp-idf/components/json/cJSON
PORT=8080
SYSPY=$(command -v python3)   # before the ESP-IDF environment: the one with Playwright
mkdir -p "$WORK"
fails=0
ok()   { echo "  ok    $1"; }
bad()  { echo "  ÉCHEC $1"; fails=$((fails + 1)); }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }

echo "== 1. tests sur l'ordinateur"
cd "$T" || exit 1
gcc -O2 -I../main -I$CJSON -o "$WORK/test_core" test_core.c ../main/sha256_sw.c ../main/stratum_job.c $CJSON/cJSON.c -lm \
    && "$WORK/test_core" > "$WORK/core.txt" 2>&1; check "calculs SHA-256 et travaux stratum" "grep -q ' 0 failures' $WORK/core.txt"
gcc -O2 -I../main -o "$WORK/test_pile" test_pile.c ../main/ui.c ../main/gfx.c ../main/fonts.c -lm \
    && "$WORK/test_pile" > "$WORK/pile.txt" 2>&1; check "pile synchronisée sur le bloc" "grep -q ' 0 failures' $WORK/pile.txt"
gcc -O2 -I../main -o "$WORK/test_gesture" test_gesture.c ../main/gesture.c \
    && "$WORK/test_gesture" > "$WORK/gesture.txt" 2>&1; check "gestes tactiles" "grep -q ' 0 failures' $WORK/gesture.txt"
gcc -O2 -I../main -o "$WORK/test_blockclock" test_blockclock.c ../main/blockclock.c \
    && "$WORK/test_blockclock" > "$WORK/bc.txt" 2>&1; check "suivi des blocs" "grep -q ' 0 failures' $WORK/bc.txt"
gcc -O2 -I../main -o "$WORK/test_alarm" test_alarm.c ../main/clockcal.c \
    && "$WORK/test_alarm" > "$WORK/alarm.txt" 2>&1; check "heure, nuit, réveil et lever de soleil" "grep -q ' 0 failures' $WORK/alarm.txt"
[ "$1" = "--host-only" ] && { echo; [ $fails -eq 0 ] && echo "TOUT EST BON" || echo "$fails ÉCHEC(S)"; exit $fails; }

echo "== 2. compilation"
. /home/claude/esp/env.sh > /dev/null 2>&1
cd "$FW" || exit 1
(unset MINEUR_QEMU; idf build > "$WORK/build.log" 2>&1); check "firmware de la boule" "[ \$? -eq 0 ] && ! grep -q 'error:' $WORK/build.log"
(export MINEUR_QEMU=1; idf -B build_qemu -D SDKCONFIG=build_qemu/sdkconfig -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.qemu" build \
    > "$WORK/build_qemu.log" 2>&1); check "firmware de l'émulateur" "[ \$? -eq 0 ] && ! grep -q 'error:' $WORK/build_qemu.log"
check "pas d'avertissement du compilateur" "! grep -h 'warning:' $WORK/build.log $WORK/build_qemu.log | grep -q main/"
(cd build_qemu && python -m esptool --chip esp32s3 merge_bin --fill-flash-size 16MB -o "$WORK/flash.bin" @flash_args > /dev/null 2>&1)

echo "== 3. émulateur"
pkill -f fake_pool.py; pkill -f qemu-system-xtensa; sleep 1
rm -f "$WORK/pool.json"
(BLOCK_S=45 python3 "$T/fake_pool.py" 3333 0.0005 "$WORK/pool.json" > "$WORK/pool.log" 2>&1 &)
start_qemu() {
    (timeout 900 $QEMU -machine esp32s3 -drive file="$WORK/flash.bin",if=mtd,format=raw -nographic -serial mon:stdio \
        -nic user,model=open_eth,hostfwd=tcp::$PORT-:80 < /dev/null > "$WORK/qemu.log" 2>&1 &)
}
start_qemu
for i in $(seq 1 40); do sleep 3; curl -s -m 2 http://127.0.0.1:$PORT/status > "$WORK/st.json" && break; done
sleep 90
S="http://127.0.0.1:$PORT"
code() { grep -a "settings code" "$WORK/qemu.log" | tail -1 | tr -d '\r' | grep -o '[0-9]\{4\}$'; }
C=$(code)
st() { curl -s -m 3 $S/status | python3 -c "import sys,json; d=json.load(sys.stdin); print(d$1)"; }
check "autotests du circuit SHA (dont assembleur)" "grep -aq 'assembly loop: [0-9]* candidates compared, identical' $WORK/qemu.log"
check "aucun plantage" "! grep -aq 'Guru Meditation\|abort()' $WORK/qemu.log"
check "partages trouvés et tous valides" "python3 -c \"import json;d=json.load(open('$WORK/pool.json'));exit(0 if d['valid']>0 and d['invalid']==0 else 1)\""
check "aucun partage refusé par la boule" "[ \"\$(st \"['rejected']\")\" = 0 ]"
check "aucune erreur du circuit" "[ \"\$(st \"['hw_errors']\")\" = 0 ]"
check "blocs repérés" "[ \"\$(st \"['blocks_seen']\")\" -ge 1 ]"
curl -s --compressed -m 5 "$S/?code=$C" > "$WORK/page.html"
check "page de réglages servie" "grep -q 'Mini' $WORK/page.html"
check "API des réglages (avec code)" "curl -s -m 5 '$S/api/settings?code=$C' | python3 -c 'import sys,json;d=json.load(sys.stdin);exit(0 if \"city\" in d else 1)'"
check "API des réglages refusée sans code" "[ \"\$(curl -s -m 5 -o /dev/null -w '%{http_code}' $S/api/settings)\" = 403 ]"
python3 - "$WORK/page.html" > "$WORK/page.js" <<'EOF'
import re, sys
h = open(sys.argv[1], encoding='utf-8').read()
print('\n'.join(re.findall(r'<script>(.*?)</script>', h, re.S)))
EOF
check "script de la page valide" "node --check $WORK/page.js"
check "écran en direct (115 200 octets)" "[ \"\$(curl -s -m 10 -o /dev/null -w '%{size_download}' '$S/screen?code=$C')\" = 115200 ]"
"$SYSPY" "$T/page_test.py" "$S" "$C" > "$WORK/page_test.txt" 2>&1; cat "$WORK/page_test.txt" | grep -E '^\s+(ok|ÉCHEC)'
fails=$((fails + $(grep -c 'ÉCHEC' "$WORK/page_test.txt")))
grep -q '  ok    page : aucune erreur JavaScript' "$WORK/page_test.txt" || { grep -q Traceback "$WORK/page_test.txt" && bad "test de la page dans le navigateur (voir $WORK/page_test.txt)"; }
curl -s -m 5 -H 'Content-Type: application/json' -d '{"lang":0}' "$S/api/settings?code=$C" > /dev/null
check "passage en français sans redémarrage" "[ \"\$(curl -s -m 5 '$S/api/settings?code=$C' | python3 -c 'import sys,json;print(json.load(sys.stdin)[\"lang\"])')\" = 0 ] && [ \"\$(st \"['uptime_s']\")\" -gt 60 ]"
curl -s -m 5 -H 'Content-Type: application/json' -d '{"lang":1}' "$S/api/settings?code=$C" > /dev/null

B="$FW/build_qemu/minimineur.bin"
head -c 200000 /dev/urandom > "$WORK/rand.bin"
head -c 500000 "$B" > "$WORK/trunc.bin"
check "mise à jour : mauvais code refusé" "[ \"\$(curl -s -m 20 -o /dev/null -w '%{http_code}' --data-binary @$B '$S/update?code=0000')\" = 403 ]"
check "mise à jour : fichier quelconque refusé" "[ \"\$(curl -s -m 30 -o /dev/null -w '%{http_code}' --data-binary @$WORK/rand.bin '$S/update?code=$C')\" = 400 ]"
check "mise à jour : fichier tronqué refusé" "[ \"\$(curl -s -m 120 -o /dev/null -w '%{http_code}' --data-binary @$WORK/trunc.bin '$S/update?code=$C')\" = 400 ]"
SLOT=$(st "['slot']")
check "mise à jour : vrai fichier accepté" "[ \"\$(curl -s -m 300 -o /dev/null -w '%{http_code}' --data-binary @$B '$S/update?code=$C')\" = 200 ]"
sleep 8
for i in $(seq 1 40); do sleep 3; curl -s -m 2 $S/status > /dev/null && break; done
sleep 25
check "redémarrage sur l'autre emplacement" "[ \"\$(st \"['slot']\")\" != \"$SLOT\" ]"
check "nouvelle version gardée" "grep -aq 'kept' $WORK/qemu.log"
check "même code après redémarrage" "[ \"\$(curl -s -m 5 -o /dev/null -w '%{http_code}' '$S/api/settings?code=$C')\" = 200 ]"

pkill -f qemu-system-xtensa; pkill -f fake_pool.py

echo "== pool de secours (émulateur)"
"$FW/test/failover_test.sh" | tee "$WORK/failover.txt" | grep "ok\|ÉCHEC"
fails=$((fails + $(grep -c 'ÉCHEC' "$WORK/failover.txt")))
echo
if [ $fails -eq 0 ]; then echo "TOUT EST BON"; else echo "$fails ÉCHEC(S) — journaux dans $WORK"; fi
exit $fails
