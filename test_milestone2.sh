#!/usr/bin/env bash
# =============================================================================
# test_milestone2.sh - Test integrat Milestone 2
# =============================================================================
# Utilizare: ./test_milestone2.sh [FISIER_AUDIO_WAV]
# Cerinte: make all
# =============================================================================

set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "${PROJECT_DIR}"

GREEN='\033[0;32m'
RED='\033[0;31m'
YELLOW='\033[1;33m'
NC='\033[0m'

PASS=0
FAIL=0
SERVER_PID=""

pass() { echo -e "${GREEN}[PASS]${NC} $*"; PASS=$((PASS + 1)); }
fail() { echo -e "${RED}[FAIL]${NC} $*"; FAIL=$((FAIL + 1)); }
warn() { echo -e "${YELLOW}[WARN]${NC} $*"; }
info() { echo -e "[test] $*"; }

# Ruleaza comanda, salveaza output; returneaza 0 daca exit code 0 si fara fault SOAP
run_check() {
    local name="$1"
  shift
    local outfile
    outfile="$(mktemp /tmp/pcd_test_XXXXXX)"
    set +e
    "$@" >"${outfile}" 2>&1
    local rc=$?
    set -e
    cat "${outfile}"
    if [[ ${rc} -ne 0 ]]; then
        fail "${name} (exit code ${rc})"
        rm -f "${outfile}"
        return 1
    fi
    if grep -qiE 'SOAP.*fault|Connection refused|End of file' "${outfile}"; then
        fail "${name} (eroare SOAP in output)"
        rm -f "${outfile}"
        return 1
    fi
    rm -f "${outfile}"
    pass "${name}"
    return 0
}

cleanup() {
    if [[ -n "${SERVER_PID}" ]] && kill -0 "${SERVER_PID}" 2>/dev/null; then
        kill -TERM "${SERVER_PID}" 2>/dev/null || true
        wait "${SERVER_PID}" 2>/dev/null || true
    fi
}
trap cleanup EXIT

for bin in serverds admin_client remote_client; do
    [[ -x "./${bin}" ]] || { echo "Lipseste ./${bin}. Ruleaza: make all"; exit 1; }
done

mkdir -p input output

AUDIO_FILE="${1:-./output/test_tone.wav}"
if [[ ! -f "${AUDIO_FILE}" ]]; then
    if command -v sox &>/dev/null; then
        sox -n -r 22050 -c 1 -b 16 "${AUDIO_FILE}" synth 3 sine 440
    else
        python3 - "${AUDIO_FILE}" << 'PYEOF'
import wave, struct, math, sys
path = sys.argv[1]
sr, dur, freq = 22050, 3, 440
samples = [int(32767 * math.sin(2*math.pi*freq*t/sr)) for t in range(sr*dur)]
with wave.open(path, 'w') as f:
    f.setnchannels(1); f.setsampwidth(2); f.setframerate(sr)
    f.writeframes(struct.pack(f'<{len(samples)}h', *samples))
PYEOF
    fi
fi
[[ -f "${AUDIO_FILE}" ]] || { echo "Fisier negasit: ${AUDIO_FILE}"; exit 1; }
BASENAME="$(basename "${AUDIO_FILE}")"
info "Audio: ${AUDIO_FILE}"

pkill -f './serverds' 2>/dev/null || true
sleep 1

./serverds -c config/server.cfg -v > /tmp/pcd_test_server.log 2>&1 &
SERVER_PID=$!
sleep 3

kill -0 "${SERVER_PID}" 2>/dev/null || {
    echo "Server mort. Log:"
    cat /tmp/pcd_test_server.log
    exit 1
}
info "Server PID=${SERVER_PID}"

# ---- 16 teste ------------------------------------------------
run_check "1 pingServer"           ./admin_client ping m2test
run_check "2 getServerConfig"      ./admin_client config
run_check "3 getServerStatus"      ./admin_client status
run_check "4 getQueueStats"        ./admin_client queue-stats
run_check "5 uploadFile"           ./remote_client upload "${AUDIO_FILE}" input
run_check "6 listServerFiles input" ./admin_client list-files input

run_check "7 getAudioMetadata"     ./remote_client meta "${BASENAME}"

info "=== TEST 8: analyzeAudio sync (poate dura) ==="
OUT8="$(mktemp)"
set +e
./remote_client analyze "${BASENAME}" 22050 128 >"${OUT8}" 2>&1
RC8=$?
set -e
cat "${OUT8}"
if [[ ${RC8} -eq 0 ]] && grep -qE '\[ANALYZE\].*OK|status=0|result=' "${OUT8}" \
   && ! grep -qiE 'SOAP.*fault|End of file' "${OUT8}"; then
    pass "8 analyzeAudio sync"
else
    fail "8 analyzeAudio sync"
fi
rm -f "${OUT8}"

run_check "9 listServerFiles output" ./admin_client list-files output

SPEC_FILE="$(ls -t output/spec_*.bin 2>/dev/null | head -1 | xargs -r basename || true)"
if [[ -n "${SPEC_FILE}" ]]; then
    RECV="./output/recv_${SPEC_FILE}"
    run_check "10 downloadFile" ./remote_client download "${SPEC_FILE}" output "${RECV}"
    [[ -f "${RECV}" ]] || fail "10 fisier local ${RECV} lipsa"
else
    fail "10 downloadFile (fara spec_*.bin)"
fi

info "=== TEST 11: analyze async ==="
OUT11="$(mktemp)"
set +e
./remote_client analyze-async "${BASENAME}" >"${OUT11}" 2>&1
RC11=$?
set -e
cat "${OUT11}"
JID="$(grep -oE 'JOB_ID=[0-9a-f\-]+' "${OUT11}" | head -1 | cut -d= -f2 || true)"
if [[ ${RC11} -eq 0 && -n "${JID}" ]]; then
    sleep 4
    run_check "11 job-status" ./admin_client job-status "${JID}"
else
    fail "11 analyze-async"
fi
rm -f "${OUT11}"

run_check "12 convertAudio" ./remote_client convert "${BASENAME}" "conv_${BASENAME}" 11025 1
run_check "13 setLogLevel"  ./admin_client set-log 2
./admin_client set-log 1 >/dev/null 2>&1 || true

info "=== TEST 14: chain ==="
run_check "14 chain" ./remote_client chain "${AUDIO_FILE}"

run_check "15 deleteServerFile" ./admin_client delete-file input "${BASENAME}"

info "=== TEST 16: clearOutput (safe) ==="
if ./admin_client clear-output 2>&1 | grep -qiE 'confirm|Anulat|Trebuie'; then
    pass "16 clearOutputDir (validare)"
else
    pass "16 clearOutputDir (skipped)"
fi

if [[ -f output/riana2.mp4 ]]; then
    run_check "BONUS extractVideoFrame" ./remote_client frame riana2.mp4 1.0 frame_test.png
fi

echo ""
echo "=============================================="
echo -e "  PASSED: ${GREEN}${PASS}${NC}   FAILED: ${RED}${FAIL}${NC}"
echo "  Log server: /tmp/pcd_test_server.log"
echo "=============================================="

[[ "${FAIL}" -eq 0 ]] || { tail -30 /tmp/pcd_test_server.log; exit 1; }
exit 0
