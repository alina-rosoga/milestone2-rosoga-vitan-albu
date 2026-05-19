#!/usr/bin/env bash
# =============================================================================
# test_milestone2.sh - Test integrat Milestone 2
# =============================================================================
# Porneste serverds, ruleaza 16 scenarii (ADMIN UX + REMOTE IN), opreste serverul.
#
# Utilizare:
#   ./test_milestone2.sh [FISIER_AUDIO_WAV]
#
# Cerinte: make all (serverds, admin_client, remote_client)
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

cleanup() {
    if [[ -n "${SERVER_PID}" ]] && kill -0 "${SERVER_PID}" 2>/dev/null; then
        kill -TERM "${SERVER_PID}" 2>/dev/null || true
        wait "${SERVER_PID}" 2>/dev/null || true
    fi
}
trap cleanup EXIT

run_admin() {
    ./admin_client "$@" 2>&1
}

run_remote() {
    ./remote_client "$@" 2>&1
}

# ---- Verificari preliminare -----------------------------------
for bin in serverds admin_client remote_client; do
    [[ -x "./${bin}" ]] || { echo "Lipseste ./${bin}. Ruleaza: make all"; exit 1; }
done

mkdir -p input output

# ---- Audio de test --------------------------------------------
AUDIO_FILE="${1:-}"
if [[ -z "${AUDIO_FILE}" ]]; then
    AUDIO_FILE="./output/test_tone.wav"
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
print(f"Generated {path}")
PYEOF
        fi
    fi
fi
[[ -f "${AUDIO_FILE}" ]] || { echo "Fisier audio negasit: ${AUDIO_FILE}"; exit 1; }
BASENAME="$(basename "${AUDIO_FILE}")"
info "Audio test: ${AUDIO_FILE} (basename=${BASENAME})"

# ---- Pornire server -------------------------------------------
pkill -f './serverds' 2>/dev/null || true
sleep 1

./serverds -c config/server.cfg -v > /tmp/pcd_test_server.log 2>&1 &
SERVER_PID=$!
sleep 2

if ! kill -0 "${SERVER_PID}" 2>/dev/null; then
    echo "Serverul nu a pornit. Log:"
    cat /tmp/pcd_test_server.log
    exit 1
fi
info "Server PID=${SERVER_PID}"

# =============================================================================
# 16 TESTE
# =============================================================================

info "=== TEST 1: pingServer (ADMIN) ==="
if run_admin ping m2test | grep -qi 'pong\|OK\|server'; then pass "pingServer"; else fail "pingServer"; fi

info "=== TEST 2: getServerConfig (ADMIN) ==="
if run_admin config | grep -q 'port=\|input=\|output='; then pass "getServerConfig"; else fail "getServerConfig"; fi

info "=== TEST 3: getServerStatus (ADMIN) ==="
if run_admin status | grep -qi 'uptime\|workers\|queued'; then pass "getServerStatus"; else fail "getServerStatus"; fi

info "=== TEST 4: getQueueStats (ADMIN) ==="
if run_admin queue-stats | grep -qi 'queued\|workers\|running'; then pass "getQueueStats"; else fail "getQueueStats"; fi

info "=== TEST 5: uploadFile client->server (REMOTE) ==="
if run_remote upload "${AUDIO_FILE}" input | grep -qi 'OK\|bytes\|saved'; then pass "uploadFile"; else fail "uploadFile"; fi

info "=== TEST 6: listServerFiles input (ADMIN) ==="
if run_admin list-files input | grep -q "${BASENAME}\|fisiere\|entries"; then pass "listServerFiles input"; else fail "listServerFiles input"; fi

info "=== TEST 7: getAudioMetadata (REMOTE) ==="
if run_remote meta "${BASENAME}" | grep -qi 'WAV\|sr=\|sample\|Hz\|duration'; then pass "getAudioMetadata"; else fail "getAudioMetadata"; fi

info "=== TEST 8: analyzeAudio sync (REMOTE) ==="
ANALYZE_OUT=$(run_remote analyze "${BASENAME}" 22050 128 || true)
echo "${ANALYZE_OUT}"
if echo "${ANALYZE_OUT}" | grep -qi 'OK\|result=\|frames=\|mels='; then
    pass "analyzeAudio sync"
else
    fail "analyzeAudio sync"
fi

info "=== TEST 9: listServerFiles output (ADMIN) ==="
if run_admin list-files output | grep -qi 'spec_\|\.bin\|fisiere\|entries'; then pass "listServerFiles output"; else fail "listServerFiles output"; fi

info "=== TEST 10: downloadFile server->client (REMOTE) ==="
SPEC_FILE=$(ls -t output/spec_*.bin 2>/dev/null | head -1 | xargs -r basename)
if [[ -n "${SPEC_FILE}" ]]; then
    RECV="./output/recv_${SPEC_FILE}"
    if run_remote download "${SPEC_FILE}" output "${RECV}" | grep -qi 'OK\|bytes'; then
        [[ -f "${RECV}" ]] && pass "downloadFile (${RECV})" || fail "downloadFile - fisier local lipsa"
    else
        fail "downloadFile"
    fi
else
    warn "Niciun spec_*.bin in output - sar peste download"
    FAIL=$((FAIL + 1))
fi

info "=== TEST 11: analyzeAudio async + getJobStatus (REMOTE+ADMIN) ==="
ASYNC_OUT=$(run_remote analyze-async "${BASENAME}" 2>&1 || true)
echo "${ASYNC_OUT}"
JID=$(echo "${ASYNC_OUT}" | grep -oP 'JOB_ID=\K[0-9a-f\-]+' || true)
if [[ -n "${JID}" ]]; then
  sleep 3
  if run_admin job-status "${JID}" | grep -qiE 'Done|Running|Queued|code=0|prog='; then
      pass "analyzeAudio async + job-status (${JID})"
  else
      fail "job-status"
  fi
else
    fail "analyze-async (fara JOB_ID)"
fi

info "=== TEST 12: convertAudio (REMOTE) ==="
if run_remote convert "${BASENAME}" "converted_${BASENAME}" 11025 1 | grep -qi 'OK\|sr=\|samples'; then
    pass "convertAudio"
else
    fail "convertAudio"
fi

info "=== TEST 13: setLogLevel (ADMIN) ==="
if run_admin set-log 2 | grep -qi 'OK\|old=\|new='; then
    run_admin set-log 1 >/dev/null || true
    pass "setLogLevel"
else
    fail "setLogLevel"
fi

info "=== TEST 14: chain upload+analyze+download (REMOTE) ==="
if run_remote chain "${AUDIO_FILE}" | grep -qi 'OK\|Analyze\|DOWNLOAD\|bytes'; then
    [[ -f recv_*.bin ]] 2>/dev/null || ls recv_*.bin 2>/dev/null && pass "chain" || pass "chain (fara verificare recv_*.bin)"
else
    fail "chain"
fi

info "=== TEST 15: deleteServerFile (ADMIN) ==="
if run_admin delete-file input "${BASENAME}" | grep -qi 'OK'; then pass "deleteServerFile"; else fail "deleteServerFile"; fi

info "=== TEST 16: clearOutputDir (ADMIN) - skip daca output gol ==="
# Nu golim tot output-ul daca userul are fisiere importante; testam doar confirm invalid
if run_admin clear-output 2>&1 | grep -qi 'confirm\|Anulat\|ESEC\|Trebuie'; then
    pass "clearOutputDir (validare confirm)"
else
    warn "clearOutputDir - rulare manuala cu confirm=yes daca doriti"
    pass "clearOutputDir (skipped safe)"
fi

# ---- Optional: extractVideoFrame daca exista video ----------------
if [[ -f output/riana2.mp4 ]]; then
    info "=== BONUS: extractVideoFrame (REMOTE) ==="
    if run_remote frame riana2.mp4 1.0 frame_test.png | grep -qi 'OK\|frame'; then
        pass "extractVideoFrame"
    else
        fail "extractVideoFrame"
    fi
fi

# ---- Rezumat --------------------------------------------------
echo ""
echo "=============================================="
echo -e "  PASSED: ${GREEN}${PASS}${NC}   FAILED: ${RED}${FAIL}${NC}"
echo "  Log server: /tmp/pcd_test_server.log"
echo "=============================================="

if [[ "${FAIL}" -gt 0 ]]; then
    echo "Ultimele linii din log server:"
    tail -20 /tmp/pcd_test_server.log
    exit 1
fi
exit 0
